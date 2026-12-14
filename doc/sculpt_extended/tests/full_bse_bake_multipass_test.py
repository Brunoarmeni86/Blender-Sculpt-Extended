"""Test actual multipass orchestration with mocked Blender geometry and image services.
Does not validate native image output, subdivision math, or editor lifetime exclusion.
"""
import os
import pathlib
import subprocess
import tempfile

root=pathlib.Path(__file__).resolve().parents[3]
src=(root/"source/blender/render/intern/multires_bake.cc").read_text()
section="static bool bake_passes_impl("+src.split("static bool bake_passes_impl(",1)[1].split(
    "}  // namespace blender",1)[0]
source_guard="bool RE_multires_bake_source_supported("+src.split(
    "bool RE_multires_bake_source_supported(",1)[1].split("\nnamespace render {",1)[0]
mocks=r'''
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <set>
#include <string>
#include <vector>
namespace blender {
struct float3 { float x,y,z; };
struct float4x4 {float data[4][4]={{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}; const float*operator[](int i)const{return data[i];}};
template<class T> struct Set:std::set<T>{
  void add(T v){this->insert(v);}
  bool contains(T v)const{return this->count(v)!=0;}
  bool is_empty()const{return this->empty();}
};
struct IndexRange {
  int64_t n;
  struct It{int64_t i;int64_t operator*()const{return i;}
    It&operator++(){++i;return *this;}bool operator!=(It b)const{return i!=b.i;}};
  It begin()const{return {0};} It end()const{return {n};}
};
template<class T>struct MutableSpan {
  T *p;int64_t n;
  MutableSpan(T *ptr,int64_t size):p(ptr),n(size){}
  bool is_empty()const{return n==0;}
  int64_t size()const{return n;}
  T &operator[](int64_t i)const{return p[i];}
  T *begin()const{return p;}T *end()const{return p+n;}
  IndexRange index_range()const{return {n};}
};
struct Mesh {
  int id;
  float position=0;
  int corner_data=0;
  float &vert_positions_for_write(){return position;}
  void tag_positions_changed(){}
};
struct MultiresSculptLayer{bool base_deltas=false;int base_verts_num=0;bool effective=false;float weight=0;};
struct Object{};struct Depsgraph{};
struct MultiresModifierData {
  int lvl=1,totlvl=4;
  std::vector<MultiresSculptLayer> sculpt_layers;
  bool sculpt_shrinkwrap_enabled=false;
  Object *sculpt_shrinkwrap_target=nullptr;
  float sculpt_shrinkwrap_strength=1;
  bool sculpt_displacement_enabled=false;
  bool has_correction=false;
};
struct {bool background=false;} G;
bool BLI_thread_is_main(){return true;}
namespace bke::multires_layers {
bool correction_stage_present(const MultiresModifierData &mmd){return mmd.has_correction;}
bool is_effective(const MultiresSculptLayer &layer){return layer.effective;}
bool base_deltas_apply(const MultiresModifierData &mmd,float &position){
  for(const auto &layer:mmd.sculpt_layers)if(layer.effective){
    if(!layer.base_deltas)return false;
    position+=layer.weight;
  }
  return true;
}
}
struct Image {int id;};
enum Type{R_BAKE_NORMALS,R_BAKE_DISPLACEMENT,R_BAKE_VECTOR_DISPLACEMENT,R_BAKE_AO};
template<class T,class... A>bool ELEM(T a,A... b){return ((a==b)||...);}
enum Space {R_BAKE_SPACE_OBJECT,R_BAKE_SPACE_TANGENT};
struct MultiresBakeRender {
  Space displacement_space=R_BAKE_SPACE_OBJECT;bool use_low_resolution_mesh=false;
  Mesh*base_mesh=nullptr;MultiresModifierData*multires_modifier=nullptr;
  Type type=R_BAKE_NORMALS;std::vector<Image*> ob_image;float4x4 texture_mapping_matrix;
  Depsgraph *shrinkwrap_depsgraph=nullptr;Object *shrinkwrap_object=nullptr;
  const MultiresModifierData *shrinkwrap_modifier=nullptr;
  bool stop=false,fail=false,stop_after=false,high_reference=false;
};
namespace render {
int ccg_create=0,level_create=0,ccg_destroy=0,mesh_destroy=0;
int cage_copies=0,detach_calls=0;
bool detach_enabled=false;
float ccg_source_position=0,level_source_position=0;
int completed=0,normal_calls=0,reference_builds=0;bool release_high_normals=true,reference_reuse_enabled=true;
Mesh *shared_mesh=nullptr;const void *shared_ccg=nullptr;
namespace subdiv {struct Settings {};struct Subdiv {};void displacement_detach(Subdiv *s){assert(s);++detach_calls;}}
struct SubdivCCG{
  subdiv::Subdiv descriptor;
  subdiv::Subdiv *subdiv=&descriptor;
  std::vector<float> positions{1,2,3},normals{1,2,3},masks;
  ~SubdivCCG(){++ccg_destroy;}
};
struct BakeStageTimer{explicit BakeStageTimer(const char*){}};
bool multiresbake_test_break(const MultiresBakeRender &p){return p.stop;}
bool bake_vse_flag(const char *n){
  return (std::string(n)=="BLENDER_MULTIRES_BAKE_DETACH_EVALUATOR_V01"&&detach_enabled)||
         (std::string(n)=="BLENDER_MULTIRES_BAKE_RELEASE_HIGH_NORMALS_VSE03"&&release_high_normals)||
         (std::string(n)=="BLENDER_MULTIRES_BAKE_REUSE_REFERENCE_V01"&&reference_reuse_enabled);
}
struct BakeGeometrySettings {int level;int top_level;subdiv::Settings subdivision;};
void BKE_multires_subdiv_settings_init(subdiv::Settings*,const MultiresModifierData*){}
bool bake_uses_highres_reference(const MultiresBakeRender &p,const BakeGeometrySettings &){return p.high_reference;}
struct BakeReferenceCache{bool ready=false;bool high=false;void clear(){ready=false;}};
Mesh*BKE_mesh_copy_for_eval(const Mesh &mesh){++cage_copies;return new Mesh(mesh);}
std::unique_ptr<SubdivCCG>create_subdiv_ccg(const Mesh &mesh,const MultiresModifierData &,const float4x4 &,bool){++ccg_create;ccg_source_position=mesh.position;return std::make_unique<SubdivCCG>();}
Mesh*create_bake_level_mesh(const Mesh &mesh,const MultiresModifierData &,const float4x4 &,const MultiresBakeRender &,subdiv::Subdiv *){++level_create;level_source_position=mesh.position;return new Mesh{99,mesh.position};}
void BKE_id_free(void*,Mesh *m){++mesh_destroy;delete m;}
}
namespace bke::multires_layers {
bool shrinkwrap_ccg(Depsgraph*,Object&,const MultiresModifierData&,const Mesh&,render::SubdivCCG&,bool){return true;}
bool shrinkwrap_mesh(Depsgraph*,Object&,const MultiresModifierData&,Mesh&){return true;}
}
using namespace render;
struct MockSamples {
  std::vector<float> positions,normals;
  void take(SubdivCCG &c){positions=std::move(c.positions);normals=std::move(c.normals);}
  MockSamples &view(){return *this;}
  void clear(){positions.clear();normals.clear();}
};
struct MultiresBakePrepared {
  struct Release {void operator()(Mesh *m)const{if(m)BKE_id_free(nullptr,m);}};
  BakeGeometrySettings geometry{};
  std::unique_ptr<Mesh,Release> level_mesh;
  BakeReferenceCache reference;
  MockSamples samples;
  Type type=R_BAKE_NORMALS;Space space=R_BAKE_SPACE_OBJECT;
  bool use_low_resolution_mesh=false,consumed=false;
};
enum {CD_MDISPS,CD_GRID_PAINT_MASK};
void CustomData_free_layers(int*,int){}
bool prepare_bake_reference(const MultiresBakeRender &p,const BakeGeometrySettings&,const SubdivCCG&,const Mesh&,const Mesh&,BakeReferenceCache &r){r.ready=true;r.high=p.high_reference;return !p.fail;}
bool sampled_surface_valid(const SubdivCCG&,Type){return true;}
const SubdivCCG &sampled_surface_view(const SubdivCCG &c){return c;}
template<class ReleaseFn>bool raster_prepared_pass(MultiresBakeRender &p,const BakeGeometrySettings&,MockSamples &s,Mesh *mesh,BakeReferenceCache &r,bool,bool,bool,ReleaseFn release){
  assert(mesh&&r.ready&&!s.positions.empty());++completed;release();return !p.fail;
}
void BKE_subdiv_ccg_average_grids(SubdivCCG&,bool){}
void BKE_subdiv_ccg_recalc_normals(SubdivCCG&,bool){}
bool bake_prepared_pass(MultiresBakeRender &p,const BakeGeometrySettings &geometry,std::unique_ptr<SubdivCCG>& ccg,const Mesh &source,Mesh *mesh,
                        BakeReferenceCache &reference,bool keep,bool last){
  assert(ccg&&mesh&&source.position==ccg_source_position);
  assert(geometry.level==p.multires_modifier->lvl&&geometry.top_level==p.multires_modifier->totlvl);
  if(reference.ready)assert(reference.high==p.high_reference);
  else {++reference_builds;reference.ready=true;reference.high=p.high_reference;}
  if(!keep)reference.ready=false;
  if(!shared_mesh){shared_mesh=mesh;shared_ccg=ccg.get();}
  assert(shared_mesh==mesh&&shared_ccg==ccg.get());
  if(p.type==R_BAKE_NORMALS){assert(!ccg->normals.empty());++normal_calls;}
  if(p.fail)return false;
  ++completed;
  if(p.stop_after)p.stop=true;
  if(last)ccg.reset();
  return true;
}
void reset(){
  ccg_create=level_create=ccg_destroy=mesh_destroy=completed=normal_calls=reference_builds=cage_copies=0;
  ccg_source_position=level_source_position=0;
  detach_calls=0;detach_enabled=false;
  shared_mesh=nullptr;shared_ccg=nullptr;release_high_normals=true;reference_reuse_enabled=true;
}
'''
tests=r'''
} // namespace blender
int main(){
  using namespace blender;
  Mesh base{1},other{2};MultiresModifierData m{},other_m{};
  Image a{1},b{2},c{3};
  auto make=[&](Type type,Image* image){
    MultiresBakeRender p;p.base_mesh=&base;p.multires_modifier=&m;
    p.type=type;p.ob_image={image,image};return p;
  };
  auto normal=make(R_BAKE_NORMALS,&a),scalar=make(R_BAKE_DISPLACEMENT,&b),
       vector=make(R_BAKE_VECTOR_DISPLACEMENT,&c);
  auto run=[](std::vector<MultiresBakeRender>& v){
    return RE_multires_bake_passes(MutableSpan<MultiresBakeRender>(v.data(),int64_t(v.size())));
  };
  for(int mode=0;mode<9;++mode){
    reset();std::vector<MultiresBakeRender> p{scalar,normal,vector};
    if(mode==0)p[1].base_mesh=&other;
    if(mode==1)p[1].multires_modifier=&other_m;
    if(mode==2)p[1].ob_image={&b};
    if(mode==3)p[1].type=R_BAKE_AO;
    if(mode==4)p[1].stop=true;
    if(mode==5)p[1].ob_image={nullptr};
    if(mode==6)p.resize(9,normal);
    if(mode==7)p[1].texture_mapping_matrix.data[3][0]=2;
    if(mode==8)p[1].texture_mapping_matrix.data[3][0]=NAN;
    assert(!run(p));assert(ccg_create==0&&level_create==0&&completed==0);
  }
  reset();m.has_correction=true;
  std::vector<MultiresBakeRender> corrected{normal};
  assert(!run(corrected) && !RE_multires_bake_prepare(normal) && ccg_create==0);
  G.background=true;m.lvl=0;
  assert(RE_multires_bake_source_supported(m));
  // Even the admitted background L0 source must not enter detached prepare.
  assert(!RE_multires_bake_prepare(normal) && ccg_create==0);
  m.sculpt_displacement_enabled=true;
  assert(!RE_multires_bake_source_supported(m) && !run(corrected) && ccg_create==0);
  G.background=false;m.sculpt_displacement_enabled=false;m.has_correction=false;m.lvl=1;
  reset();std::vector<MultiresBakeRender> p{scalar,normal,vector};
  assert(run(p));assert(ccg_create==1&&level_create==1&&completed==3&&normal_calls==1);
  assert(ccg_destroy==1&&mesh_destroy==1);
  reset();detach_enabled=true;p={scalar,vector};assert(run(p));assert(detach_calls==1);
  assert(ccg_create==1&&completed==2&&normal_calls==0&&ccg_destroy==1&&mesh_destroy==1);
  reset();p={normal,scalar,vector};p[1].fail=true;assert(!run(p));
  assert(completed==1&&ccg_destroy==1&&mesh_destroy==1);
  reset();p={normal,scalar,vector};p[1].stop_after=true;assert(!run(p));
  assert(completed==2&&ccg_destroy==1&&mesh_destroy==1);
  reset();scalar.high_reference=vector.high_reference=true;
  p={normal,scalar,vector};assert(run(p));assert(reference_builds==2);
  reset();p={scalar,normal,vector};assert(run(p));assert(reference_builds==3);
  reset();reference_reuse_enabled=false;p={normal,scalar,vector};assert(run(p));assert(reference_builds==3);
  reset();m.lvl=0;assert(RE_multires_bake_images(normal));
  assert(ccg_create==1&&level_create==0&&mesh_destroy==0&&ccg_destroy==1);
  reset();m.lvl=5;assert(!RE_multires_bake_images(normal));assert(ccg_create==0);
  reset();m.lvl=1;m.sculpt_layers={{true,1,true,2},{true,1,false,10},{true,1,true,-.5f}};
  p={normal,scalar,vector};assert(run(p));
  assert(cage_copies==1&&ccg_source_position==1.5f&&level_source_position==1.5f);
  assert(base.position==0&&mesh_destroy==2);
  reset();m.lvl=0;assert(RE_multires_bake_images(normal));
  assert(cage_copies==1&&ccg_source_position==1.5f&&mesh_destroy==1&&base.position==0);
  reset();m.sculpt_layers={{false,1,true,1}};assert(!RE_multires_bake_images(normal));
  assert(cage_copies==1&&ccg_create==0&&mesh_destroy==1&&base.position==0);
  reset();m.sculpt_layers.clear();m.lvl=1;
  auto *prepared=RE_multires_bake_prepare(normal);
  assert(prepared&&ccg_destroy==1&&mesh_destroy==0&&completed==0);
  assert(!RE_multires_bake_prepared(normal,*prepared));
  auto output=normal;output.base_mesh=nullptr;output.multires_modifier=nullptr;
  output.type=R_BAKE_DISPLACEMENT;assert(!RE_multires_bake_prepared(output,*prepared));
  output.type=R_BAKE_NORMALS;assert(RE_multires_bake_prepared(output,*prepared));
  assert(completed==1&&mesh_destroy==1);
  assert(!RE_multires_bake_prepared(output,*prepared));
  RE_multires_bake_prepared_free(prepared);assert(mesh_destroy==1);
  reset();m.lvl=0;assert(!RE_multires_bake_prepare(normal));assert(ccg_create==0);
  reset();m.lvl=1;prepared=RE_multires_bake_prepare(normal);
  assert(prepared);RE_multires_bake_prepared_free(prepared);assert(mesh_destroy==1&&completed==0);
  std::puts("PASS: multipass and detached single-use geometry handoff.");
}
'''
with tempfile.TemporaryDirectory() as d:
    p=pathlib.Path(d)
    (p/"batch.cc").write_text(mocks+source_guard+section+tests)
    subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror","-O2",
                    str(p/"batch.cc"),"-o",str(p/"batch")],check=True)
    subprocess.run([str(p/"batch")],check=True,
                   env=dict(os.environ, BLENDER_MULTIRES_BAKE_CORRECTED_L0_R05="1"))
