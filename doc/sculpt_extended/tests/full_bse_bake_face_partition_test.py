"""Exercise the actual face grouping and range reduction with portable services.
No Blender, image rendering or native worker scheduler is mocked as a pass claim.
"""
import pathlib
import subprocess
import tempfile

root=pathlib.Path(__file__).resolve().parents[3]
src=(root/"source/blender/render/intern/multires_bake.cc").read_text()
section="using BakeImageFaces ="+src.split("using BakeImageFaces =",1)[1].split(
    "static void bake_single_image_to_base_mesh(",1)[0]
mocks=r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>
template<class T> struct Vector : std::vector<T> {
  using std::vector<T>::vector;
  int64_t size() const { return int64_t(std::vector<T>::size()); }
  void append(const T &v) { this->push_back(v); }
};
template<class K,class V> struct Map {
  std::unordered_map<K,V> v;
  V &lookup_or_add_default(const K &k) { return v[k]; }
  const V *lookup_ptr(const K &k) const { auto it=v.find(k); return it==v.end()?nullptr:&it->second; }
};
struct IndexRange {
  int64_t first,n;
  explicit IndexRange(int64_t size=0):first(0),n(size){}
  IndexRange(int64_t start,int64_t size):first(start),n(size){}
  struct It {
    int64_t i;
    int64_t operator*()const{return i;}
    It &operator++(){++i;return *this;}
    bool operator!=(It other)const{return i!=other.i;}
  };
  It begin()const{return {first};}
  It end()const{return {first+n};}
  int64_t size()const{return n;}
  bool is_empty()const{return n==0;}
  IndexRange index_range()const{return *this;}
};
struct Image {int id;};
struct MeshArrays { IndexRange faces; Vector<int> material_indices; };
struct MultiresBakeRender {
  Vector<Image*> ob_image;
  std::atomic<bool> stop{false};
  bool *do_update=nullptr;
  float *progress=nullptr;
  int num_baked_objects=0,num_total_objects=1;
};
struct RasterizeResult {float height_min=FLT_MAX,height_max=-FLT_MAX;};
struct MultiresBakeResult {float height_min=FLT_MAX,height_max=-FLT_MAX;};
using SpinLock=std::mutex;
void BLI_spin_init(SpinLock*){}
void BLI_spin_end(SpinLock*){}
void BLI_spin_lock(SpinLock *s){s->lock();}
void BLI_spin_unlock(SpinLock *s){s->unlock();}
bool batched=false, concurrent=true;
bool bake_vse_flag(const char*){return batched;}
bool multiresbake_test_break(const MultiresBakeRender &b){return b.stop.load();}
namespace threading {
template<class F> void parallel_for(IndexRange r,int grain,const F &f) {
  // Fixed chunk partition with at most eight worker threads.
  const int64_t chunks=(r.size()+grain-1)/grain;
  auto visit=[&](int64_t c){
    const int64_t start=c*grain;
    f(IndexRange(start,std::min<int64_t>(grain,r.size()-start)));
  };
  if(!concurrent){for(int64_t c=0;c<chunks;++c)visit(c);return;}
  std::atomic<int64_t> next{0};
  std::vector<std::thread> workers;
  for(int i=0;i<8;++i) workers.emplace_back([&]{
    for(;;){auto c=next.fetch_add(1);if(c>=chunks)break;visit(c);}
  });
  for(auto &worker:workers)worker.join();
}
}
'''
tests=r'''
int main(){
  Image a{0},b{1},unused{2};
  MultiresBakeRender bake;
  bake.ob_image={&a,&b,&a,nullptr,&unused};
  MeshArrays mesh;
  mesh.faces=IndexRange(4096);
  for(int i=0;i<4096;++i)mesh.material_indices.append((i%8)-1);
  const auto groups=build_bake_image_faces(bake,mesh);
  const Vector<int> empty;
  for(Image *image:{&a,&b,&unused}){
    auto *faces=groups.lookup_ptr(image);
    assert(faces!=nullptr);
    int prev=-1;
    for(int id:*faces){assert(id>prev && bake_face_image(bake,mesh,id)==image);prev=id;}
    float expected_min=FLT_MAX,expected_max=-FLT_MAX;
    for(int64_t i:mesh.faces)if(bake_face_image(bake,mesh,i)==image){
      expected_min=std::min(expected_min,float(i-2048));
      expected_max=std::max(expected_max,float(i+5));
    }
    for(bool indexed:{false,true})for(bool batch:{false,true}){
      batched=batch;
      std::vector<std::atomic<int>> visits(4096);
      for(auto &v:visits)v.store(0);
      bool update=false;float progress=-1;
      bake.do_update=&update;bake.progress=&progress;
      MultiresBakeResult out;
      rasterize_image_faces(bake,mesh,*image,indexed?faces:nullptr,out,
        [&](int64_t i,RasterizeResult &r){
          ++visits[i];r.height_min=float(i-2048);r.height_max=float(i+5);
        });
      for(int64_t i:mesh.faces)
        assert(visits[i].load()==int(bake_face_image(bake,mesh,i)==image));
      assert(out.height_min==expected_min&&out.height_max==expected_max&&update);
      assert(progress==float(faces->size())/mesh.faces.size());
    }
  }
  // An explicit empty indexed group must not fall through to full scanning.
  MultiresBakeResult out;
  bake.do_update=nullptr;bake.progress=nullptr;
  rasterize_image_faces(bake,mesh,a,&empty,out,[](int64_t,RasterizeResult&){assert(false);});
  assert(out.height_min==FLT_MAX&&out.height_max==-FLT_MAX);
  // A stopped partial range still publishes every completed face.
  concurrent=false;batched=true;int calls=0;float progress=-1;
  bake.progress=&progress;
  rasterize_image_faces(bake,mesh,a,groups.lookup_ptr(&a),out,
    [&](int64_t i,RasterizeResult &r){
      r.height_min=float(i);r.height_max=float(i);
      if(++calls==7)bake.stop.store(true);
    });
  assert(calls==7&&progress==7.0f/4096.0f);
  assert(out.height_min==float((*groups.lookup_ptr(&a))[0]));
  assert(out.height_max==float((*groups.lookup_ptr(&a))[6]));
  std::puts("PASS: actual image grouping, 12 parallel path combinations, empty group, partial cancellation.");
}
'''
with tempfile.TemporaryDirectory() as d:
    p=pathlib.Path(d)
    (p/"partition.cc").write_text(mocks+section+tests)
    subprocess.run(["g++","-std=c++17","-pthread","-Wall","-Wextra","-Werror","-O2",
                    str(p/"partition.cc"),"-o",str(p/"partition")],check=True)
    subprocess.run([str(p/"partition")],check=True)
