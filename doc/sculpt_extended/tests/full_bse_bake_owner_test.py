"""Compile the actual owner storage with a minimal Array mock; not a native bake."""
import pathlib
import subprocess
import tempfile

root=pathlib.Path(__file__).resolve().parents[3]
source=(root/"source/blender/render/intern/multires_bake.cc").read_text()
owner=source.split("struct QualityPixelOwners {",1)[1].split("struct ExtraBuffers {",1)[0]
cpp=r'''
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <limits>
#include <vector>
#include <random>
#include <cstdio>
template<class T> struct Array {
  std::vector<T> v;
  bool is_empty() const { return v.empty(); }
  size_t size() const { return v.size(); }
  void reinitialize(int64_t n) { v.resize(n); }
  void fill(T x) { std::fill(v.begin(),v.end(),x); }
  T &operator[](int64_t i) { return v.at(i); }
  const T &operator[](int64_t i) const { return v.at(i); }
};
'''+"struct QualityPixelOwners {"+owner+r'''
int main(){
  constexpr int64_t limit=int64_t(1)<<30;
  assert(!QualityPixelOwners::compact_admitted(0));
  assert(QualityPixelOwners::compact_admitted(limit-1));
  assert(!QualityPixelOwners::compact_admitted(limit));
  assert(!QualityPixelOwners::compact_admitted(limit+1));
  QualityPixelOwners a,b;
  a.initialize(64,true); b.initialize(64,false);
  assert(a.bytes()==256 && b.bytes()==512);
  std::mt19937 rng(20261212);
  for(int pass=0;pass<100;++pass){
    for(int i=0;i<10000;++i){
      const int pixel=rng()%64;
      const uint32_t id=rng()%uint32_t(2*(limit-1));
      const uint64_t key=(uint64_t(rng()&1)<<32)|id;
      bool x=a.better(pixel,key),y=b.better(pixel,key);
      assert(x==y);
      if(x && i%5!=0){a.publish(pixel,key);b.publish(pixel,key);}
    }
    for(int p=0;p<64;++p)assert(a.compact[p]==QualityPixelOwners::compact_key(b.wide[p]));
    a.initialize(64,true);b.initialize(64,false);
  }
  const uint64_t edge=(uint64_t(1)<<32)|uint32_t(2*(limit-1)-1);
  assert(a.better(0,edge) && b.better(0,edge));
  a.publish(0,edge); b.publish(0,edge);
  assert(!a.better(0,edge) && !b.better(0,edge));
  assert(a.better(0,123) && b.better(0,123));
  b.initialize(64,false);
  assert(b.better(0,(uint64_t(1)<<32)|uint64_t(UINT32_MAX-1)));
  auto *ptr=a.compact.v.data();
  a.initialize(64,true,true);
  assert(a.compact.v.data()==ptr && a.better(0,edge));
  for(int p=0;p<64;++p)assert(a.compact[p]==UINT32_MAX);
  a.initialize(128,true,true);
  assert(a.bytes()==512 && a.better(127,edge));
  a.initialize(128,false,true);
  assert(a.compact.is_empty() && a.bytes()==1024);
  auto *wide_ptr=a.wide.v.data();
  a.publish(0,0);a.initialize(128,false,true);
  assert(a.wide.v.data()==wide_ptr && a.better(0,edge));
  std::puts("PASS: compact/wide owner parity, 1000000 candidates, boundary and sentinel.");
}
'''
with tempfile.TemporaryDirectory() as d:
    p=pathlib.Path(d)
    (p/"owner.cc").write_text(cpp)
    subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror","-O2",str(p/"owner.cc"),"-o",str(p/"owner")],check=True)
    subprocess.run([str(p/"owner")],check=True)
