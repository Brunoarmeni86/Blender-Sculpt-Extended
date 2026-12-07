/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "sculpt_polypaint_v04_api.hh"
#include "sculpt_undo.hh"
#include "sculpt_polypaint_local_v04.hh"
#include "sculpt_polypaint_pp08_stencil.hh"
#include "sculpt_polypaint_factor_stream_v01.hh"
#include "sculpt_polypaint_smear_v03_math.hh"
#include "BLI_bitmap.h"
#include "BKE_customdata.hh"
#include "BLI_time.h"
#include "DNA_meshdata_types.h"
#include "DNA_color_types.h"
#include <atomic>
#include <array>
#include <cstdlib>
#include <set>
#include "sculpt_polypaint_v04_wet.hh"
#include "sculpt_polypaint_v04_project.hh"
#include "sculpt_polypaint_pp07_topology.hh"
namespace blender::ed::sculpt_paint::color {
static uint64_t color_v04_wet_samples=0,color_v04_wet_fallbacks=0,color_v04_wet_reuses=0;
static uint64_t color_v04_dabs=0,color_v04_aborts=0,color_v04_paint_dabs=0,color_v04_blur_dabs=0,color_v04_smear_dabs=0;
static uint64_t pp07_compact_dabs=0,pp07_parallel_dabs=0,pp07_direct_grids=0;
static uint64_t pp07_topology_hits=0,pp07_topology_misses=0;
static uint64_t pp07b_grid_dabs=0,pp07b_factor_dabs=0,pp07b_stage_grids=0;
static uint64_t pp07b_undo_indices=0,pp07b_sparse_publish_grids=0,pp07b_dirty_nodes=0;
static uint64_t pp07c_direct_grids=0,pp07c_direct_pixels=0,pp07c_adaptive_small_dabs=0;
static uint64_t pp07c_factor_blocked[8]={};
static uint64_t pp07d_fused_dabs=0,pp07d_interior_samples=0,pp07d_serial_factors=0,pp07d_scratch_reused=0,pp07d_scratch_bytes=0;
static uint64_t pp07audit_graph_dabs=0,pp07audit_graph_pixels=0,pp07audit_parallel_batches=0,pp07audit_graph_stage_grids=0;
static uint64_t pp08_dabs=0,pp08_roots=0,pp08_residual=0,pp08_support_bound=0,pp08_batches=0,pp08_fallbacks=0,pp08_retained_bytes=0;
static uint64_t pp08_factor_stream_dabs=0,pp08_factor_stream_samples=0,pp08_factor_map_fallbacks=0;
static uint64_t pp08_blur_dabs=0,pp08_smear_dabs=0;
static uint64_t pp08gi_dabs=0,pp08h_hits=0,pp08h_misses=0,pp08i_work_peak=0,pp08i_waves=0,pp08i_released_bytes=0;
static uint64_t pp08g_seam_delta_samples=0;
static uint64_t pp09_stage_peak=0,pp09_delta_peak=0,pp09_factor_peak=0;
static uint64_t pp09_memory_dabs=0;
static uint64_t pp10_stable_reuses=0,pp10_stable_grows=0,pp10_stable_evictions=0,pp10_prepared_smear_dabs=0;

inline MultiresModifierData *color_v04_modifier(Object &ob){
 MultiresModifierData *result=nullptr;
 for(ModifierData &md:ob.modifiers)if(md.type==eModifierType_Multires){if(result)return nullptr;result=reinterpret_cast<MultiresModifierData*>(&md);}
 return result;
}
static void color_v04_abort(const char *reason){color_v04_aborts++;std::printf("[POLYPAINT_V04] abort=%s published=0\n",reason);std::fflush(stdout);}
using V04RGBA=color_local_v04::RGBA;
struct ColorV04ScratchPool {
 struct Block { float (*colors)[4]=nullptr;size_t capacity=0; };
 std::vector<Block> blocks;
 size_t retained_bytes=0;
 static constexpr size_t max_retained_bytes=32ull*1024*1024;
 ~ColorV04ScratchPool(){clear();}
 void clear(){for(Block &block:blocks)MEM_SAFE_DELETE(block.colors);blocks.clear();retained_bytes=0;}
 float (*acquire(const size_t pixels))[4]{
  size_t best=blocks.size();
  for(size_t i=0;i<blocks.size();i++)if(blocks[i].capacity==pixels){best=i;break;}
  if(best==blocks.size())return MEM_new_array_uninitialized<float[4]>(pixels,"Polypaint V04 staged master");
  Block block=blocks[best];retained_bytes-=block.capacity*sizeof(float[4]);
  /* Order is not part of the pool contract; avoid shifting retained blocks. */
  blocks[best]=blocks.back();blocks.pop_back();return block.colors;
 }
 void release(float (*colors)[4],const size_t capacity){
  if(!colors)return;
  const size_t bytes=capacity*sizeof(float[4]);
  if(bytes>max_retained_bytes||retained_bytes>max_retained_bytes-bytes||blocks.size()>=2048){MEM_SAFE_DELETE(colors);return;}
  blocks.push_back({colors,capacity});retained_bytes+=bytes;
 }
};
static thread_local ColorV04ScratchPool color_v04_scratch;
struct ColorV04GridStage {
 int index=0,side=0,x0=0,y0=0,width=0,height=0;
 bool full_grid=false,reusable=false,direct_values=false;
 size_t capacity=0;
 float (*colors)[4]=nullptr;
 ~ColorV04GridStage(){if(reusable)color_v04_scratch.release(colors,capacity);else MEM_SAFE_DELETE(colors);}
};
struct ColorV04GridDelta : std::vector<std::pair<int,V04RGBA>> {
 using std::vector<std::pair<int,V04RGBA>>::vector;
 const_iterator find(const int index) const {
  const auto it=std::lower_bound(begin(),end(),index,
    [](const auto &entry,int key){return entry.first<key;});
  return it!=end()&&it->first==index?it:end();
 }
};
static void do_polypaint_all_v04(const Depsgraph &depsgraph,const Sculpt &sd,Object &ob,const IndexMask &node_mask){
 auto &ss=*ob.runtime->sculpt_session;auto *mmd=color_v04_modifier(ob);
 if(!polypaint_v04_enabled()||!ss.cache||ss.filter_cache||!mmd)return;
 const bool diagnostics=polypaint_v04_diagnostics_enabled();
 const double profile_start=diagnostics?BLI_time_now_seconds():0.0;
 /* Keep the bounded scratch pool across strokes. Clearing it on every first
  * dab defeated reuse exactly where large Multires color masters need it most.
  * The pool already has a strict 32 MiB cap and releases oversized blocks. */
 auto &mesh=*id_cast<Mesh*>(ob.data);auto &tree=*bke::object::pbvh_get(ob);
 const bool cage=tree.type()==bke::pbvh::Type::Mesh&&mmd->sculptlvl==0;
 if(!cage&&tree.type()!=bke::pbvh::Type::Grids)return;
 auto *ccg=ss.subdiv_ccg;
 if(!cage&&!ccg)return;
 const char *name=mesh.active_color_attribute;
 const int master_level=mmd->sculpt_color_level;
 if(!name||!name[0]||!mmd->sculpt_color_grids||mmd->sculpt_color_grids_num!=mesh.corners_num||
    master_level<std::max(1,int(mmd->sculptlvl))||master_level>13||std::strcmp(name,mmd->sculpt_color_attribute)!=0)return;
 color_v04_dabs++;
 const int low_side=cage?2:ccg->grid_size;
 if(low_side<2||low_side>4097)return;
 const int low_area=low_side*low_side;
 const int high_side=bke::subdiv::grid_size_from_level(master_level),high_area=high_side*high_side;
 if(high_side<low_side||(high_side-1)%(low_side-1))return;
 const auto &brush=*BKE_paint_brush_for_read(&sd.paint);
 const bool paint=brush.sculpt_brush_type==SCULPT_BRUSH_TYPE_PAINT;
 const bool smear=brush.sculpt_brush_type==SCULPT_BRUSH_TYPE_SMEAR;
 if(smear&&stroke_is_first_brush_step_of_symmetry_pass(*ss.cache))return;
 if(paint)color_v04_paint_dabs++;else if(smear)color_v04_smear_dabs++;else color_v04_blur_dabs++;
 const size_t budget=color_v03_work_bytes();
 /* Paint is independent per sample apart from small CCG seam groups. Do not
  * reject a valid broad stroke solely because it crosses a fixed sample
  * count. Blur and Smear still keep the conservative bounded graph path. */
 const size_t sample_work_bytes=paint?160:640;
 const size_t limit=paint?std::numeric_limits<size_t>::max():budget/sample_work_bytes;
 const float strength=std::clamp(std::abs(ss.cache->bstrength),0.f,1.f);
 if(!std::isfinite(strength)||strength<=0)return;
 if(paint&&(!std::isfinite(ss.cache->paint_brush.flow)||ss.cache->paint_brush.flow<=0||BKE_brush_alpha_get(&sd.paint,&brush)<=0))return;
 if(!cage&&(ccg->grids_num!=mesh.corners_num||ccg->positions.size()!=int64_t(ccg->grids_num)*low_area||ccg->normal_count_for_read()!=ccg->positions.size()))return;
 if(!cage&&(ccg->grid_area!=low_area||(!ccg->grid_hidden.is_empty()&&
     (ccg->grid_hidden.size()!=ccg->grids_num||ccg->grid_hidden.group_size()!=low_area)))){
  color_v04_abort("invalid_grid_layout");return;
 }
 /* Every current Paint/Blur/Smear kernel uses signed int physical indices. */
 if(!cage&&ccg->positions.size()>std::numeric_limits<int>::max()){
  color_v04_abort("physical_index_range");return;
 }
 const auto enabled=[](const char *name){const char *v=std::getenv(name);return v&&std::strcmp(v,"1")==0;};
 const bool pp09=enabled("BLENDER_PP09_V01");
 const bool memory_audit=enabled("BLENDER_PP09_MEMORY_AUDIT");
 const bool legacy_gi=enabled("BLENDER_PP08_GI_V01");
 const bool pp09_release=pp09?enabled("BLENDER_PP09_RELEASE"):legacy_gi;
 pp08::Options pp09_options;
 if(pp09){
  pp09_options.cache=enabled("BLENDER_PP09_CACHE");
  pp09_options.incremental_delta_allocation=enabled("BLENDER_PP09_DELTA_ALLOC");
  const char *wave=std::getenv("BLENDER_PP09_WAVE_ROOTS");
  if(wave){
   if(std::strcmp(wave,"8192")==0)pp09_options.wave_roots=8192;
   else if(std::strcmp(wave,"32768")==0)pp09_options.wave_roots=32768;
   else if(std::strcmp(wave,"131072")==0)pp09_options.wave_roots=131072;
   else if(std::strcmp(wave,"ADAPTIVE")==0)pp09_options.adaptive_wave=true;
   else if(std::strcmp(wave,"ADAPTIVE_REUSE")==0){
    pp09_options.adaptive_wave=true;
    pp09_options.stable_wave_capacity=true;
   }
  }
 }

 bool pp08_requested=!paint&&!cage&&high_side==low_side&&low_side>=17&&
     enabled("BLENDER_PP_INTERIOR_NEIGHBORS_V01")&&enabled("BLENDER_PP_DENSE_GRAPH_V01")&&
     enabled("BLENDER_PP_CONTIGUOUS_SOURCE_V01")&&enabled("BLENDER_PP_GRAPH_DELTA_STREAM_V01")&&
     enabled("BLENDER_PP07_AUDIT_COMPACT_GRAPH_V01")&&enabled("BLENDER_PP08_LOCAL_STENCIL_V01");
 bool pp08_stream=pp08_requested;
 if(pp08_stream){
  /* Each PBVH grid has a unique owner in this route. If this contract is
   * not met, preserve the original first-insertion map behavior. */
  std::unordered_set<int> owners;
  bool bad_grid=false,has_resident=false;
  const auto nodes=tree.nodes<bke::pbvh::GridsNode>();
  node_mask.foreach_index([&](int n){for(const int g:nodes[n].grids()){
   if(g<0||g>=ccg->grids_num){bad_grid=true;continue;}
   if(!owners.insert(g).second)pp08_stream=false;
   const auto &master=mmd->sculpt_color_grids[g];
   has_resident|=master.colors&&master.level==master_level&&master.totcolor==high_area;
  }});
  if(bad_grid){color_v04_abort("invalid_grid_owner");return;}
  if(!has_resident){pp08_requested=false;pp08_stream=false;}
 }
 const char *pp01_env=std::getenv("BLENDER_PP_FACTOR_STREAM_V01");
 const bool pp01=paint&&!cage&&ss.cache->paint_brush.wet_mix<=0.f&&pp01_env&&std::strcmp(pp01_env,"1")==0;
 const char *pp02_env=std::getenv("BLENDER_PP_DIRECT_GRID_V01");
 const bool adjusted_positions=!cage&&layer_detail_positions_adjusted(*ccg);
 const bool pp02=paint&&!cage&&!adjusted_positions&&pp02_env&&std::strcmp(pp02_env,"1")==0;
 size_t pp02_direct_nodes=0,pp02_copied_nodes=0;
 const char *pp04_env=std::getenv("BLENDER_PP_FACTOR_CACHE_V01");
 const bool pp04=(pp01||pp08_stream)&&pp04_env&&std::strcmp(pp04_env,"1")==0;
 static thread_local PP01FactorStream retained_stream;
 PP01FactorStream factor_stream;
 if(pp04)factor_stream.swap(retained_stream);
 factor_stream.clear();
 struct PP04Return {
  PP01FactorStream &stream,&retained;
  bool enabled;
  ~PP04Return(){
   if(!enabled)return;
   stream.clear();
   if(stream.capacity()<= (8ull*1024*1024)/sizeof(PP01FactorStream::value_type))
    stream.swap(retained);
  }
 } pp04_return{factor_stream,retained_stream,pp04};
 std::unordered_map<int,float> factors_by_index;
 factors_by_index.max_load_factor(0.7f);
 double reserve_seconds=0.0,gather_seconds=0.0,factor_seconds=0.0,index_seconds=0.0;
 Vector<float3> co_buffer;Vector<float> factors,distances;
 bool refused=false;
 const Span<float3> mesh_positions=cage?bke::pbvh::vert_positions_eval(depsgraph,ob):Span<float3>{};
 const Span<float3> mesh_normals=cage?bke::pbvh::vert_normals_eval(depsgraph,ob):Span<float3>{};
 const auto faces=mesh.faces();const auto corner_verts=mesh.corner_verts();
 const GroupedSpan<int> vert_faces=cage?mesh.vert_to_face_map():GroupedSpan<int>{};
 std::unique_ptr<MeshAttributeData> mesh_attributes;
 if(cage)mesh_attributes=std::make_unique<MeshAttributeData>(mesh);
 const auto *hidden_grids=static_cast<const MDisps*>(CustomData_get_layer(&mesh.corner_data,CD_MDISPS));
 const auto *mask_grids=static_cast<const GridPaintMask*>(CustomData_get_layer(&mesh.corner_data,CD_GRID_PAINT_MASK));

 auto position=[&](int i)->float3{return cage?mesh_positions[i]:ccg->positions[i];};
 auto normal=[&](int i)->float3{return cage?mesh_normals[i]:ccg->normal_sample_for_read(i);};
 const float density=std::clamp(ss.cache->paint_brush.density,0.f,1.f);
 float3 primary=ss.cache->toggle_settings.invert?BKE_brush_secondary_color_get(&sd.paint,&brush):BKE_brush_color_get(&sd.paint,&brush);
 const float paint_alpha=BKE_brush_alpha_get(&sd.paint,&brush)*ss.cache->paint_brush.flow;
 const IMB_BlendMode paint_blend=IMB_BlendMode(brush.blend);
 const auto paint_transform=[&](int,const V04RGBA &before,float factor,V04RGBA &after){
  const float alpha=std::clamp(factor*paint_alpha,0.f,1.f);
  const float source[4]={primary.x*alpha,primary.y*alpha,primary.z*alpha,alpha};
  if(paint_blend==IMB_BLEND_MIX)blend_color_mix_float(after.data(),before.data(),source);
  else IMB_blend_color_float(after.data(),before.data(),source,paint_blend);
  for(float &value:after)value=std::clamp(value,0.f,1.f);
  return true;
 };
 color_local_v04::GridPaintResult grid_paint_result;
 bool fused_grid_paint=false;
 auto collect=[&](int i,float factor){
  float f=std::clamp(factor*strength,0.f,1.f);
  if(cage&&f>0){
   float high_mask=0;bool high_hidden=false;
   for(int face:vert_faces[i])for(int c:faces[face])if(corner_verts[c]==i){
    if(mask_grids&&mask_grids[c].data){
     if(mask_grids[c].level<1||mask_grids[c].level>13){refused=true;return;}
     const int side=bke::subdiv::grid_size_from_level(mask_grids[c].level);
     high_mask=std::max(high_mask,mask_grids[c].data[side*side-1]);
    }
    if(hidden_grids&&hidden_grids[c].hidden){
     if(hidden_grids[c].level<1||hidden_grids[c].level>13){refused=true;return;}
     const int side=bke::subdiv::grid_size_from_level(hidden_grids[c].level);
     high_hidden|=bool(BLI_BITMAP_TEST(hidden_grids[c].hidden,side*side-1));
    }
   }
   const float base_mask=mesh_attributes->mask.is_empty()?0.f:mesh_attributes->mask[i];
   f=wet_v04c::cage_factor(f,base_mask,high_mask,high_hidden);
  }
  if(paint){
   if(density<=0)f=0;
   else if(density<1){
    const auto p=position(i);uint32_t bits[3];std::memcpy(bits,&p.x,sizeof(bits));const uint32_t h=bits[0]*73856093u^bits[1]*19349663u^bits[2]*83492791u;
    const float noise=BLI_hash_int_01(h);if(noise>density)f*=density*noise;
   }
  }
  if(std::isfinite(f)&&f>0){
   if(pp01||pp08_stream){if(factor_stream.size()>=limit){refused=true;return;}factor_stream.emplace_back(i,f);}
   else{if(factors_by_index.size()>=limit){refused=true;return;}factors_by_index.emplace(i,f);}
  }
 };
 if(cage){
  const auto nodes=tree.nodes<bke::pbvh::MeshNode>();
  size_t reserve_hint=0;node_mask.foreach_index([&](int n){reserve_hint+=nodes[n].verts().size();});
  factors_by_index.reserve(std::min(limit,reserve_hint));
  node_mask.foreach_index([&](int n){
   if(refused)return;
   calc_factors_common_mesh_indexed(depsgraph,brush,ob,*mesh_attributes,mesh_positions,mesh_normals,nodes[n],factors,distances);
   const auto verts=nodes[n].verts();for(int j=0;j<verts.size();j++)collect(verts[j],factors[j]);
  });

 }else{
  const auto nodes=tree.nodes<bke::pbvh::GridsNode>();
  size_t reserve_hint=0;node_mask.foreach_index([&](int n){reserve_hint+=size_t(nodes[n].grids().size())*low_area;});
  const double reserve_start=diagnostics?BLI_time_now_seconds():0.0;
  /* PBVH nodes at high Multires levels can contain far more samples than a
   * normal Paint dab reaches. Start with a bounded table and let broad dabs
   * grow it, instead of clearing tens of thousands of empty buckets each dab. */
  const size_t initial_factor_capacity=(paint||pp08_stream)&&low_area>=1024 ?
      std::min<size_t>(reserve_hint,4096) : reserve_hint;
  if(pp01||pp08_stream)factor_stream.reserve(std::min(limit,initial_factor_capacity));
  else factors_by_index.reserve(std::min(limit,initial_factor_capacity));
  if(diagnostics)reserve_seconds+=BLI_time_now_seconds()-reserve_start;
  const char *parallel_factor_env=std::getenv("BLENDER_PP07B_PARALLEL_FACTORS_V01");
  const char *factor_guard_env=std::getenv("BLENDER_PP07C_FACTOR_GUARD_V01");
  const bool factor_guard=factor_guard_env&&std::strcmp(factor_guard_env,"1")==0;
  const bool factor_requested=paint&&parallel_factor_env&&std::strcmp(parallel_factor_env,"1")==0;
  /* BKE_curvemapping_evaluateF only reads an initialized curve table and
   * extension parameters. No curve initialization occurs in the workers. */
  const bool curve_ready=brush.curve_distance_falloff_preset!=BRUSH_CURVE_CUSTOM||
       (factor_guard&&brush.curve_distance_falloff&&brush.curve_distance_falloff->cm[0].table);
  unsigned blocked=0;
  if(!pp01)blocked|=1u<<0;
  if(density!=1.0f)blocked|=1u<<1;
  if(node_mask.size()<(factor_guard?2:4))blocked|=1u<<2;
  if(reserve_hint<32768)blocked|=1u<<3;
  if(ss.cache->automasking)blocked|=1u<<4;
  if(!curve_ready)blocked|=1u<<5;
  if(BKE_brush_mask_texture_get(&brush,OB_MODE_SCULPT)->tex)blocked|=1u<<6;
  if(ccg->positions.size()>std::numeric_limits<int>::max())blocked|=1u<<7;
  if(factor_requested){
   for(int i=0;i<8;++i)if(blocked&(1u<<i))++pp07c_factor_blocked[i];
   if(diagnostics)std::printf("[PP07C_FACTOR_GUARD] blocked=%u nodes=%lld candidates=%llu density=%.6g curve=%d\\n",
       blocked,(long long)node_mask.size(),(unsigned long long)reserve_hint,double(density),int(brush.curve_distance_falloff_preset));
  }
  const bool parallel_factors=factor_requested&&blocked==0&&!adjusted_positions;
  const char *fused_env=std::getenv("BLENDER_PP07D_FUSED_V01");
  const char *scratch_env=std::getenv("BLENDER_PP07D_WORKER_SCRATCH_V01");
  const char *compact_env=std::getenv("BLENDER_PP07_PAINT_DELTA_V01");
  fused_grid_paint=parallel_factors&&high_side==low_side&&paint_blend==IMB_BLEND_MIX&&
     compact_env&&std::strcmp(compact_env,"1")==0&&fused_env&&std::strcmp(fused_env,"1")==0;
  if(fused_grid_paint){
   std::unordered_set<int> owners;
   node_mask.foreach_index([&](int n){for(const int g:nodes[n].grids()){
    if(g<0||g>=ccg->grids_num){refused=true;continue;}
    if(!owners.insert(g).second)fused_grid_paint=false;
   }});
   if(refused){color_v04_abort("invalid_grid_owner");return;}
  }
  if(parallel_factors){
   const double start=diagnostics?BLI_time_now_seconds():0.0;
   std::vector<int> work;
   work.reserve(node_mask.size());
   node_mask.foreach_index([&](int n){work.push_back(n);});
   struct FactorScratch { Vector<float3> co;Vector<float> factors,distances; };
   static thread_local std::array<FactorScratch,8> retained_scratch;
   std::array<FactorScratch,8> temporary_scratch;
   const bool reuse_scratch=scratch_env&&std::strcmp(scratch_env,"1")==0;
   auto &scratch=reuse_scratch?retained_scratch:temporary_scratch;
   if(reuse_scratch&&!scratch[0].factors.is_empty())++pp07d_scratch_reused;
   /* Keep at most eight node scratch sets live; preserve node and sample order
    * on merge, including first-insertion semantics of factor_stream.finalize. */
   for(size_t begin=0;begin<work.size();){
    size_t end=begin,bytes=0;
    while(end<work.size()&&end-begin<8){
     const size_t count=size_t(nodes[work[end]].grids().size())*low_area;
     if(count>budget/64){refused=true;break;}
     const size_t cost=count*64;
     if(end>begin&&cost>budget-bytes)break;
     bytes+=cost;++end;
    }
    if(refused)break;
    struct Partial { PP01FactorStream serial;std::vector<color_local_v04::GridPaintResult::Grid> grids;bool ok=true; };
    std::vector<Partial> local(end-begin);
    threading::parallel_for(IndexRange(int64_t(local.size())),1,[&](const IndexRange range){
     for(const int64_t k:range){
      const int n=work[begin+size_t(k)];const auto grids=nodes[n].grids();
      auto &buf=scratch[size_t(k)];
      auto &local_co=buf.co;auto &local_factors=buf.factors;auto &local_distances=buf.distances;
      bool contiguous=pp02&&!grids.is_empty();
      if(contiguous){
       const int64_t first=grids[0];
       contiguous=first>=0&&first+grids.size()<=ccg->grids_num;
       for(int64_t j=1;contiguous&&j<grids.size();++j)contiguous=int64_t(grids[j])==first+j;
      }
      Span<float3> co;
      if(contiguous)co=Span<float3>(ccg->positions).slice(int64_t(grids[0])*low_area,int64_t(grids.size())*low_area);
      else co=gather_grids_positions(*ccg,grids,local_co);
      calc_factors_common_grids(depsgraph,brush,ob,co,nodes[n],local_factors,local_distances);
      auto &partial=local[size_t(k)];auto &stream=partial.serial;
      stream.reserve(std::min<size_t>(size_t(co.size()),4096));
      int offset=0;
      for(const int grid:grids){
       const int base=grid*low_area;
       if(fused_grid_paint){
        const auto &master=mmd->sculpt_color_grids[grid];
        const bool resident=master.colors&&master.level==master_level&&master.totcolor==high_area;
        color_local_v04::GridPaintResult::Grid output;
        auto get_factor=[&](int pixel){return local_factors[offset+pixel];};
        auto get_color=[&](int pixel,V04RGBA &rgba){std::memcpy(rgba.data(),master.colors[pixel],sizeof(float[4]));return true;};
        auto is_hidden=[&](int pixel){return !ccg->grid_hidden.is_empty()&&bool(ccg->grid_hidden[grid][pixel]);};
        if(!color_local_v04::collect_paint_grid(grid,low_side,strength,resident,get_factor,get_color,is_hidden,paint_transform,output,stream)){
         partial.ok=false;break;
        }
        if(output.samples)partial.grids.push_back(std::move(output));
       }
       else for(int pixel=0;pixel<low_area;++pixel){
        const float factor=local_factors[offset+pixel];
        if(factor<=0.f)continue;
        const float f=std::clamp(factor*strength,0.f,1.f);
        if(std::isfinite(f)&&f>0.f)stream.emplace_back(base+pixel,f);
       }
       offset+=low_area;
      }
     }
    });
    for(auto &partial:local){
     if(!partial.ok){refused=true;break;}
     factor_stream.insert(factor_stream.end(),partial.serial.begin(),partial.serial.end());
     for(auto &g:partial.grids){
      grid_paint_result.samples+=g.samples;grid_paint_result.groups+=g.samples;
      grid_paint_result.changed+=g.deltas.size();
      if(!g.deltas.empty())grid_paint_result.grids.push_back(std::move(g));
     }
    }
    if(refused)break;
    begin=end;
   }
   if(reuse_scratch){
    uint64_t retained=0;
    for(auto &buf:scratch){
     const uint64_t bytes=uint64_t(buf.co.capacity())*sizeof(float3)+(uint64_t(buf.factors.capacity())+uint64_t(buf.distances.capacity()))*sizeof(float);
     if(bytes>2ull*1024*1024){buf.co.clear_and_shrink();buf.factors.clear_and_shrink();buf.distances.clear_and_shrink();}
     else retained+=bytes;
    }
    pp07d_scratch_bytes=retained;
   }
   if(!refused)++pp07b_factor_dabs;
   if(diagnostics)factor_seconds+=BLI_time_now_seconds()-start;
  }
  else node_mask.foreach_index([&](int n){
   if(refused)return;const auto grids=nodes[n].grids();
   if(uint64_t(grids.size())*low_area>budget/64){refused=true;return;}
   const double gather_start=diagnostics?BLI_time_now_seconds():0.0;
   bool contiguous=pp02&&!grids.is_empty();
   if(contiguous){
    const int64_t first=grids[0];
    contiguous=first>=0&&first+grids.size()<=ccg->grids_num;
    for(int64_t j=1;contiguous&&j<grids.size();++j)contiguous=int64_t(grids[j])==first+j;
   }
   Span<float3> co;
   if(contiguous){
    co=Span<float3>(ccg->positions).slice(int64_t(grids[0])*low_area,int64_t(grids.size())*low_area);
    ++pp02_direct_nodes;
   }else{
    co=gather_grids_positions(*ccg,grids,co_buffer);
    ++pp02_copied_nodes;
   }
   if(diagnostics)gather_seconds+=BLI_time_now_seconds()-gather_start;
   const double factor_start=diagnostics?BLI_time_now_seconds():0.0;
   calc_factors_common_grids(depsgraph,brush,ob,co,nodes[n],factors,distances);
   if(diagnostics)factor_seconds+=BLI_time_now_seconds()-factor_start;
   const double index_start=diagnostics?BLI_time_now_seconds():0.0;
   int offset=0;
   for(const int grid:grids){
    const int base=grid*low_area;
    for(int pixel=0;pixel<low_area;++pixel){
     const float factor=factors[offset+pixel];
     if(factor<=0.f)continue;
     collect(base+pixel,factor);
    }
    offset+=low_area;
   }
   if(diagnostics)index_seconds+=BLI_time_now_seconds()-index_start;
  });
 }
 if(refused){color_v04_abort("local_budget");return;}
 if(diagnostics&&pp02)std::printf("[PP02_DIRECT_GRID] direct=%llu copied=%llu\n",(unsigned long long)pp02_direct_nodes,(unsigned long long)pp02_copied_nodes);
 if(pp01||pp08_stream)factor_stream.finalize();
 if((pp01||pp08_stream)?(factor_stream.empty()&&grid_paint_result.samples==0):factors_by_index.empty())return;
 if(pp08_stream){++pp08_factor_stream_dabs;pp08_factor_stream_samples+=factor_stream.size();}
 if(diagnostics&&pp01)std::printf("[PP01_FACTOR_STREAM] samples=%llu\n",(unsigned long long)factor_stream.size());
 const double collect_end=diagnostics?BLI_time_now_seconds():0.0;
 const CCGKey key=cage?CCGKey{}:BKE_subdiv_ccg_key_top_level(*ccg);
 using TopologyCache=PP07TopologyCache<Vector<int,8>>;
 const char *topology_env=std::getenv("BLENDER_PP07_TOPOLOGY_V01");
 const bool cache_topology=!cage&&topology_env&&std::strcmp(topology_env,"1")==0;
 std::shared_ptr<TopologyCache> topology;
 if(cache_topology){
  if(!ss.cache->pp07_topology)ss.cache->pp07_topology=std::make_shared<TopologyCache>();
  topology=std::static_pointer_cast<TopologyCache>(ss.cache->pp07_topology);
  topology->bind(ccg,low_side,ccg->grids_num);
 }
 const uint64_t topology_hits_before=topology?topology->hits():0;
 const uint64_t topology_misses_before=topology?topology->misses():0;
 auto query_topology=[&](int i){
  TopologyCache::Entry out;
  SubdivCCGNeighbors adj;
  BKE_subdiv_ccg_neighbor_coords_get(*ccg,SubdivCCGCoord::from_index(key,i),true,adj);
  for(const auto &v:adj.duplicates())out.duplicates.append(v.to_index(key));
  for(const auto &v:adj.unique())out.neighbors.append(v.to_index(key));
  return out;
 };
 auto hidden=[&](int i){return cage?(!mesh_attributes->hide_vert.is_empty()&&mesh_attributes->hide_vert[i]):(!ccg->grid_hidden.is_empty()&&ccg->grid_hidden[i/low_area][i%low_area]);};
 auto sample=[&](int i,V04RGBA &rgba){
  if(i<0||int64_t(i)>=(cage?int64_t(mesh.verts_num):ccg->positions.size()))return false;
  if(!cage){
   const auto c=SubdivCCGCoord::from_index(key,i);
   /* Every displayed CCG sample maps to an exact integer sample in the
    * higher-resolution master. Avoid a generic bilinear lookup and repeated
    * attribute validation for every painted point on warm grids. */
   const MultiresColorGrid &grid=mmd->sculpt_color_grids[c.grid_index];
   if(grid.colors&&grid.level==master_level&&grid.totcolor==high_area){
    const int ratio=(high_side-1)/(low_side-1);
    const float *value=grid.colors[(c.y*ratio)*high_side+c.x*ratio];
    std::memcpy(rgba.data(),value,sizeof(float[4]));
    return true;
   }
   return bke::multires_layers::polypaint_sample_with_base(
     *mmd,mesh,name,c.grid_index,float(c.x)/(low_side-1),float(c.y)/(low_side-1),rgba.data());
  }
  rgba={0,0,0,0};int count=0;
  for(int face:vert_faces[i])for(int c:faces[face])if(corner_verts[c]==i){float v[4];if(!bke::multires_layers::polypaint_sample_with_base(*mmd,mesh,name,c,1,1,v))return false;for(int k=0;k<4;k++)rgba[k]+=v[k];count++;}
  if(!count)return false;for(float &v:rgba)v/=float(count);return true;
 };
 /* Most CCG seam groups fit in a handful of indices. Keep their temporary
  * duplicate list inline instead of allocating for each boundary sample. */
 auto duplicates=[&](int i){Vector<int,8> out;if(cage)return out;
  const int local=i%low_area,x=local%low_side,y=local/low_side;
  if(x!=0&&y!=0&&x!=low_side-1&&y!=low_side-1)return out;
  if(topology)return topology->get_duplicates(i,query_topology);
  const auto c=SubdivCCGCoord::from_index(key,i);
  SubdivCCGNeighbors adj;BKE_subdiv_ccg_neighbor_coords_get(*ccg,c,true,adj);
  for(const auto &v:adj.duplicates())out.append(v.to_index(key));return out;};
 const char *pp05_env=std::getenv("BLENDER_PP_INTERIOR_NEIGHBORS_V01");
 const bool pp05=!paint&&!cage&&pp05_env&&std::strcmp(pp05_env,"1")==0;
 auto neighbors=[&](int i){Vector<int,8> out;
 if(pp05){
  const int local=i%low_area,x=local%low_side,y=local/low_side;
  if(x>0&&y>0&&x<low_side-1&&y<low_side-1){
   out.append(i-low_side);out.append(i+low_side);out.append(i-1);out.append(i+1);return out;
  }
 }if(cage){Vector<int> ns;for(int v:vert_neighbors_get_mesh(faces,corner_verts,vert_faces,mesh_attributes->hide_poly,i,ns))out.append(v);}else{if(topology)return topology->get_neighbors(i,query_topology);SubdivCCGNeighbors adj;BKE_subdiv_ccg_neighbor_coords_get(*ccg,SubdivCCGCoord::from_index(key,i),true,adj);for(const auto &v:adj.unique())out.append(v.to_index(key));}return out;};
 const bool prepared_root_weight=smear&&enabled("BLENDER_PP10_SMEAR_PREPARED");
 const bool cached_root_weight=smear&&(prepared_root_weight||enabled("BLENDER_PP07_AUDIT_SMEAR_V01"));
 const float3 drag=brush.stroke_method==BRUSH_STROKE_ANCHORED?ss.cache->grab_delta_symm:ss.cache->location_symm-ss.cache->last_location_symm;
 auto weight=[&,previous_root=-1,root_position=float3(0),root_motion=float3(0),root_normal=float3(0),prepared=smear_v03_math::PreparedWeight{}](int i,int j) mutable {
  if(!smear)return 1.;
  auto motion_at=[&](const float3 &p){
   float3 motion=drag;
   if(brush.smear_deform_type==BRUSH_SMEAR_DEFORM_PINCH)motion=ss.cache->location_symm-p;
   else if(brush.smear_deform_type==BRUSH_SMEAR_DEFORM_EXPAND)motion=p-ss.cache->location_symm;
   if(ss.cache->toggle_settings.invert)motion=-motion;
   return motion;
  };
  if(cached_root_weight){
   if(previous_root!=i){
    root_position=position(i);root_motion=motion_at(root_position);root_normal=normal(i);previous_root=i;
    if(prepared_root_weight)prepared=smear_v03_math::PreparedWeight(
        {root_motion.x,root_motion.y,root_motion.z},{root_normal.x,root_normal.y,root_normal.z});
   }
   const auto edge=position(j)-root_position;
   if(prepared_root_weight)return prepared({edge.x,edge.y,edge.z});
   return smear_v03_math::weight({root_motion.x,root_motion.y,root_motion.z},
       {edge.x,edge.y,edge.z},{root_normal.x,root_normal.y,root_normal.z});
  }
  const auto p=position(i),motion=motion_at(p),edge=position(j)-p,no=normal(i);
  return smear_v03_math::weight({motion.x,motion.y,motion.z},{edge.x,edge.y,edge.z},{no.x,no.y,no.z});
 };
 float4 wet_next=ss.cache->paint_brush.wet_mix_prev_color;

 const float wet_mix=std::clamp(ss.cache->paint_brush.wet_mix,0.f,1.f);
 if(paint&&wet_mix>0){
  wet_v04c::Sample wet_sample;
  const double radius=double(ss.cache->radius)*std::max(0.f,brush.wet_paint_radius_factor);
  const auto distance=[&](int i){return double(math::length_squared(position(i)-ss.cache->location_symm));};
  if(!wet_v04c::sample(factors_by_index,distance,hidden,sample,radius,wet_sample)){
   color_v04_abort("invalid_wet_source");return;
  }
  if(wet_sample.count){
   const V04RGBA previous={wet_next.x,wet_next.y,wet_next.z,wet_next.w};
   V04RGBA next;std::array<float,3> mixed;
   const float persistence=ss.cache->paint_brush.wet_persistence;
   if(!wet_v04c::mix(wet_sample,previous,ss.cache->first_time,persistence,wet_mix,
        {primary.x,primary.y,primary.z},next,mixed))return;
   for(int c=0;c<4;c++)wet_next[c]=next[c];
   for(int c=0;c<3;c++)primary[c]=mixed[c];
   color_v04_wet_samples+=wet_sample.count;
   color_v04_wet_fallbacks+=wet_sample.nearest_fallback;
   color_v04_wet_reuses+=!ss.cache->first_time&&previous[3]!=0&&persistence>0;
   if(polypaint_v04_diagnostics_enabled()){
    std::printf("[POLYPAINT_V04_WET] samples=%llu fallback=%d persistence=%.6g history=%d radius=%.6g\n",
      (unsigned long long)wet_sample.count,int(wet_sample.nearest_fallback),double(persistence),
      int(!ss.cache->first_time&&previous[3]!=0),radius);std::fflush(stdout);
   }
  }
 }

 const char *stream_env=std::getenv("BLENDER_PP_GRAPH_DELTA_STREAM_V01");
 const char *contiguous_env=std::getenv("BLENDER_PP_CONTIGUOUS_SOURCE_V01");
 const bool graph_stream=!paint&&!cage&&stream_env&&std::strcmp(stream_env,"1")==0&&
     contiguous_env&&std::strcmp(contiguous_env,"1")==0;
 const bool compact_graph=graph_stream&&enabled("BLENDER_PP07_AUDIT_COMPACT_GRAPH_V01");
 const bool graph_stage=graph_stream&&high_side==low_side&&enabled("BLENDER_PP07_AUDIT_GRAPH_STAGE_V01");
 const char *direct_project_env=std::getenv("BLENDER_PP07_DIRECT_PROJECT_V01");
 const bool direct_project=paint&&!cage&&high_side==low_side&&direct_project_env&&std::strcmp(direct_project_env,"1")==0;
 const char *paint_delta_env=std::getenv("BLENDER_PP07_PAINT_DELTA_V01");
 const bool compact_paint=paint&&!cage&&paint_delta_env&&std::strcmp(paint_delta_env,"1")==0;
 color_local_v04::Result result;
 color_local_v04::PaintResult paint_result;
 bool grid_paint=false;
 bool calculated=false;
 if(paint){
  const char *parallel_env=std::getenv("BLENDER_PP07_PARALLEL_PAINT_V01");
  bool parallel_paint=!fused_grid_paint&&compact_paint&&pp01&&paint_blend==IMB_BLEND_MIX&&
      high_side==low_side&&factor_stream.size()>=16384&&parallel_env&&std::strcmp(parallel_env,"1")==0;
  if(parallel_paint){
   /* Only immutable, resident master sources may be read by worker threads.
    * Cold grids use the normal serial path (base sampling may have side effects). */
   int last_grid=-1;
   for(const auto &entry:factor_stream){
    const int g=entry.first/low_area;
    if(g==last_grid)continue;
    if(g<0||g>=ccg->grids_num){parallel_paint=false;break;}
    const auto &grid=mmd->sculpt_color_grids[g];
    if(!grid.colors||grid.level!=master_level||grid.totcolor!=high_area){parallel_paint=false;break;}
    last_grid=g;
   }
  }
  const char *grid_env=std::getenv("BLENDER_PP07B_GRID_PAINT_V01");
  grid_paint=fused_grid_paint||(parallel_paint&&grid_env&&std::strcmp(grid_env,"1")==0);
  if(fused_grid_paint){
   const size_t interior=grid_paint_result.samples;
   calculated=interior<=limit&&color_local_v04::calculate_paint(factor_stream,sample,duplicates,hidden,
       grid_paint_result.boundary,limit-interior,paint_transform,true);
   if(calculated){
    grid_paint_result.samples+=grid_paint_result.boundary.samples;
    grid_paint_result.groups+=grid_paint_result.boundary.groups;
    grid_paint_result.changed+=grid_paint_result.boundary.deltas.size();
    ++pp07d_fused_dabs;pp07d_interior_samples+=interior;pp07d_serial_factors+=factor_stream.size();
    ++pp07_parallel_dabs;++pp07b_grid_dabs;
   }
  }
  else if(grid_paint){
   const auto grid_sample=[&](int g,int local,V04RGBA &rgba){
    std::memcpy(rgba.data(),mmd->sculpt_color_grids[g].colors[local],sizeof(float[4]));return true;
   };
   const auto grid_hidden=[&](int g,int local){
    return !ccg->grid_hidden.is_empty()&&bool(ccg->grid_hidden[g][local]);
   };
   const auto execute=[](size_t count,const auto &fn){
    threading::parallel_for(IndexRange(int64_t(count)),1,[&](const IndexRange range){
     for(const int64_t k:range)fn(size_t(k));
    });
   };
   calculated=color_local_v04::calculate_paint_grids(factor_stream,low_side,sample,duplicates,
       hidden,paint_transform,grid_sample,grid_hidden,grid_paint_result,limit,execute);
   if(calculated){++pp07_parallel_dabs;++pp07b_grid_dabs;}
  }
  else if(parallel_paint){
   const auto interior=[&](int i){
    const int local=i%low_area,x=local%low_side,y=local/low_side;
    return x>0&&y>0&&x<low_side-1&&y<low_side-1;
   };
   const auto execute=[](size_t count,const auto &fn){
    threading::parallel_for(IndexRange(int64_t(count)),1,[&](const IndexRange range){
     for(const int64_t k:range)fn(size_t(k));
    });
   };
   calculated=color_local_v04::calculate_paint_partitioned(
       factor_stream,sample,duplicates,hidden,paint_result,limit,paint_transform,interior,execute);
   if(calculated)++pp07_parallel_dabs;
   if(diagnostics)std::printf("[PP07_PARALLEL_PAINT] active=%llu\\n",(unsigned long long)factor_stream.size());
  }
  else if(pp01)calculated=color_local_v04::calculate_paint(
    factor_stream,sample,duplicates,hidden,paint_result,limit,paint_transform,compact_paint);
  else calculated=color_local_v04::calculate_paint(
    factors_by_index,sample,duplicates,hidden,paint_result,limit,paint_transform,compact_paint);
 }
 else{
  color_local_v04::GraphExecute execute;
  if(smear&&graph_stream&&enabled("BLENDER_PP07_AUDIT_GRAPH_PARALLEL_V01")){
   execute=[](size_t count,const std::function<void(size_t)> &fn){
    threading::parallel_for(IndexRange(int64_t(count)),128,[&](const IndexRange range){
     for(const int64_t k:range)fn(size_t(k));
    });
   };
  }
  const bool gi=legacy_gi;
  const bool stencil=pp08_requested&&pp05&&compact_graph&&
      (pp08_stream?factor_stream.size():factors_by_index.size())>=4096;
  if(stencil){
   const auto resident=[&](int g){
    const auto &grid=mmd->sculpt_color_grids[g];
    return grid.colors&&grid.level==master_level&&grid.totcolor==high_area;
   };
   const auto direct_sample=[&](int i,V04RGBA &rgba){
    const int g=i/low_area;
    if(!resident(g))return false;
    std::memcpy(rgba.data(),mmd->sculpt_color_grids[g].colors[i%low_area],sizeof(float[4]));
    return true;
   };
   const color_local_v04::GraphExecute stencil_execute=[](size_t count,const std::function<void(size_t)> &fn){
    threading::parallel_for(IndexRange(int64_t(count)),1,[&](const IndexRange range){
     for(const int64_t k:range)fn(size_t(k));
    });
   };
   pp08::Stats stats;
   const auto calculate_stencil=[&](const auto &influence){
    return pp08::calculate(influence,low_side,ccg->grids_num,
        resident,direct_sample,sample,duplicates,neighbors,hidden,weight,smear,limit,result,stats,
        stencil_execute,true,execute,gi,pp09?&pp09_options:nullptr);
   };
   calculated=pp08_stream?calculate_stencil(factor_stream):calculate_stencil(factors_by_index);
   /* Conservative support accounting must not turn a valid V11 dab into a
    * stage-budget rejection. Bound staged pixels by full changed grids,
    * and retry the original entire dab if the bound is too large. */
   if(calculated){
    const size_t remaining=budget-result.sampled_count*sample_work_bytes;
    const size_t max_grids=remaining/sizeof(float[4])/size_t(high_area);
    if(max_grids<size_t(ccg->grids_num)){
     std::unordered_set<int> grids;
     int last=-1;
     for(const auto &point:result.compact_deltas){
      const int g=point.first/low_area;
      if(g==last)continue;
      last=g;grids.insert(g);
      if(grids.size()>max_grids){calculated=false;break;}
     }
    }
   }
   if(calculated){
    ++pp08_dabs;if(smear)++pp08_smear_dabs;else ++pp08_blur_dabs;
    pp08_roots+=stats.roots;pp08_residual+=stats.residual;
    pp08_support_bound+=stats.support_bound;pp08_batches+=stats.batches;
    pp08_retained_bytes=stats.retained_bytes;
    pp10_stable_reuses+=stats.stable_reuses;pp10_stable_grows+=stats.stable_grows;
    pp10_stable_evictions+=stats.stable_evictions;
    if(prepared_root_weight)++pp10_prepared_smear_dabs;
    if(gi||pp09){
     ++pp08gi_dabs;pp08h_hits+=result.pp08h_neighbor_hits;pp08h_misses+=result.pp08h_neighbor_misses;
     pp08i_work_peak=std::max(pp08i_work_peak,uint64_t(stats.work_peak_bytes));pp08i_waves+=stats.work_waves;
    }
   }else{
    ++pp08_fallbacks;result=color_local_v04::Result{};
   }
  }
  if(!calculated){
   if(pp08_stream){
    ++pp08_factor_map_fallbacks;
    factors_by_index.reserve(factor_stream.size());
    for(const auto &entry:factor_stream)factors_by_index.emplace(entry.first,entry.second);
   }
   calculated=color_local_v04::calculate(
    factors_by_index,sample,duplicates,neighbors,hidden,result,weight,smear,limit,{},true,graph_stream,compact_graph,execute);
  }
  if(calculated){
   if(compact_graph){++pp07audit_graph_dabs;pp07audit_graph_pixels+=result.compact_deltas.size();}
   pp07audit_parallel_batches+=result.parallel_batches;
  }
 }
 if(!calculated){color_v04_abort("source_or_budget");return;}
 if(compact_paint)++pp07_compact_dabs;
 if(topology){pp07_topology_hits+=topology->hits()-topology_hits_before;pp07_topology_misses+=topology->misses()-topology_misses_before;}
  if(cage&&paint){
   std::sort(paint_result.writes.begin(),paint_result.writes.end(),
             [](const auto &a,const auto &b){return a.first<b.first;});
  }
 const size_t changed_count=paint?(grid_paint?grid_paint_result.changed:
     (compact_paint?paint_result.deltas.size():paint_result.writes.size())):
     (compact_graph?result.compact_deltas.size():(graph_stream?result.delta_stream.size():result.writes.size()));
 const size_t sampled_count=paint?(grid_paint?grid_paint_result.samples:paint_result.samples):result.sampled_count;
 if(changed_count==0)return;
 const double calculate_end=diagnostics?BLI_time_now_seconds():0.0;
 const char *adaptive_env=std::getenv("BLENDER_PP07C_ADAPTIVE_V01");
 const bool adaptive=paint&&!cage&&adaptive_env&&std::strcmp(adaptive_env,"1")==0;
 const bool small_dab=adaptive&&changed_count<16384;
 if(small_dab)++pp07c_adaptive_small_dabs;
 const char *undo_env=std::getenv("BLENDER_PP07B_SPARSE_UNDO_V01");
 const bool sparse_undo=(paint||graph_stage)&&!cage&&high_side==low_side&&!small_dab&&undo_env&&std::strcmp(undo_env,"1")==0;
 std::unordered_map<int,ColorV04GridDelta> delta;
 delta.reserve(std::min({changed_count,size_t(mesh.corners_num),size_t(node_mask.size())*8+8}));
 if(!cage){
   if(grid_paint){
    for(auto &g:grid_paint_result.grids)if(!g.deltas.empty()){
     static_cast<std::vector<std::pair<int,V04RGBA>>&>(delta[g.index])=std::move(g.deltas);
    }
    for(const auto &entry:grid_paint_result.boundary.deltas)
     delta[entry.first/low_area].emplace_back(entry.first%low_area,entry.second);
   }
   else if(compact_paint){
    int last_grid=-1;
    ColorV04GridDelta *last_delta=nullptr;
    for(const auto &entry:paint_result.deltas){
     const int grid=entry.first/low_area;
     if(grid!=last_grid||!last_delta){last_delta=&delta[grid];last_grid=grid;}
     last_delta->emplace_back(entry.first%low_area,entry.second);
    }
   }
   else if(compact_graph){
    int last_grid=-1;ColorV04GridDelta *last_delta=nullptr;
    for(const auto &entry:result.compact_deltas){
     const int grid=entry.first/low_area;
     if(grid!=last_grid||!last_delta){last_grid=grid;last_delta=&delta[grid];}
     last_delta->emplace_back(entry.first%low_area,entry.second);
    }
   }
   else if(paint||graph_stream){
    const auto &writes=paint?paint_result.writes:result.delta_stream;
    const char *pp03_env=std::getenv("BLENDER_PP_DELTA_RUN_V01");
    const bool pp03=pp03_env&&std::strcmp(pp03_env,"1")==0;
    int last_grid=-1;
    ColorV04GridDelta *last_delta=nullptr;
    for(const auto &entry:writes){
     V04RGBA d;for(int c=0;c<4;c++)d[c]=entry.second.after[c]-entry.second.before[c];
     const int grid=entry.first/low_area;
     if(!pp03||grid!=last_grid||!last_delta){
      last_delta=&delta[grid];last_grid=grid;
     }
     last_delta->emplace_back(entry.first%low_area,d);
    }
   }
   else for(const auto &entry:result.writes){V04RGBA d;const auto &before=result.source.at(entry.first);for(int c=0;c<4;c++)d[c]=entry.second[c]-before[c];delta[entry.first/low_area].emplace_back(entry.first%low_area,d);}
 }else{
  std::set<int> affected;
  if(paint)for(const auto &entry:paint_result.writes)for(int f:vert_faces[entry.first])affected.insert(f);
  else for(const auto &entry:result.writes)for(int f:vert_faces[entry.first])affected.insert(f);
   auto vertex_delta=[&](int v){V04RGBA d{};
    if(paint){const auto it=std::lower_bound(
      paint_result.writes.begin(),paint_result.writes.end(),v,
      [](const auto &entry,int key){return entry.first<key;});
     if(it!=paint_result.writes.end()&&it->first==v)for(int c=0;c<4;c++)d[c]=it->second.after[c]-it->second.before[c];}
   else{const auto it=result.writes.find(v);if(it!=result.writes.end())for(int c=0;c<4;c++)d[c]=it->second[c]-result.source.at(v)[c];}
   return d;};
  for(int f:affected){const auto face=faces[f];V04RGBA center{};for(int c:face){auto d=vertex_delta(corner_verts[c]);for(int k=0;k<4;k++)center[k]+=d[k]/float(face.size());}
    for(int j=0;j<face.size();j++){const int c=face[j];auto a=vertex_delta(corner_verts[c]),b=vertex_delta(corner_verts[face[(j+1)%face.size()]]),d=vertex_delta(corner_verts[face[(j+face.size()-1)%face.size()]]);V04RGBA next,prev;for(int k=0;k<4;k++){next[k]=(a[k]+b[k])*.5f;prev[k]=(a[k]+d[k])*.5f;}auto &points=delta[c];points.clear();points.emplace_back(0,center);points.emplace_back(1,next);points.emplace_back(2,prev);points.emplace_back(3,a);}
  }
 }
  if(!cage&&enabled("BLENDER_PP08_PROTECTION_PROBE")){
   /* Evidence that the actual replay reaches CCG patch boundaries, not only
    * isolated stencil interiors. Diagnostic-only; no changes to publication. */
   for(const auto &entry:delta)for(const auto &point:entry.second){
    const int x=point.first%low_side,y=point.first/low_side;
    if(x==0||y==0||x==low_side-1||y==low_side-1)++pp08g_seam_delta_samples;
   }
  }
  if(!paint&&!cage&&compact_graph&&pp09_release){
   /* All compact graph deltas now belong to per-grid staging. Drop the
    * redundant global stream and factor map before allocating stages/Undo. */
   pp08i_released_bytes+=uint64_t(result.compact_deltas.capacity())*sizeof(decltype(result.compact_deltas)::value_type);
   decltype(result.compact_deltas)().swap(result.compact_deltas);
   if(!factors_by_index.empty())decltype(factors_by_index)().swap(factors_by_index);
   if(factor_stream.capacity()>8ull*1024*1024/sizeof(PP01FactorStream::value_type)){
    pp08i_released_bytes+=uint64_t(factor_stream.capacity())*sizeof(PP01FactorStream::value_type);
    PP01FactorStream().swap(factor_stream);
   }
  }
  if(high_side>low_side){
   for(auto &entry:delta)std::sort(entry.second.begin(),entry.second.end(),
       [](const auto &a,const auto &b){return a.first<b.first;});
  }
 const double delta_end=diagnostics?BLI_time_now_seconds():0.0;
 std::map<int,std::unique_ptr<ColorV04GridStage>> staged;
 size_t staged_pixel_total=0;
 size_t full_grid_count=0,patch_grid_count=0;
 double stage_init_seconds=0.0,project_seconds=0.0;
 const char *stage_env=std::getenv("BLENDER_PP07B_PARALLEL_STAGE_V01");
 const char *tight_env=std::getenv("BLENDER_PP07B_TIGHT_STAGE_V01");
 const bool parallel_stage=paint&&!cage&&high_side==low_side&&changed_count>=16384&&
     stage_env&&std::strcmp(stage_env,"1")==0;
 const bool tight_stage=(paint||graph_stage)&&!cage&&high_side==low_side&&!small_dab&&tight_env&&std::strcmp(tight_env,"1")==0;
 const char *values_env=std::getenv("BLENDER_PP07C_DIRECT_VALUES_V01");
 const char *simd_env=std::getenv("BLENDER_PP07C_SIMD_V01");
 const bool direct_values=sparse_undo&&values_env&&std::strcmp(values_env,"1")==0;
 const bool simd=simd_env&&std::strcmp(simd_env,"1")==0;
 struct StageTask {
  const float (*source)[4];
  ColorV04GridDelta *points;
  color_project_v04::Bounds bounds;
  ColorV04GridStage *stage;
 };
 std::vector<StageTask> stage_tasks;
 for(auto &entry:delta){
  const double stage_init_start=diagnostics?BLI_time_now_seconds():0.0;
  const int g=entry.first;
  if(g<0||g>=mesh.corners_num){color_v04_abort("invalid_delta_grid");return;}
  color_project_v04::Bounds bounds;
  const auto &original=mmd->sculpt_color_grids[g];
  const bool unhidden=(!hidden_grids||!hidden_grids[g].hidden);
  if(!color_project_v04::affected_bounds(high_side,low_side,entry.second,bounds,
       tight_stage&&original.colors&&unhidden))return;
  if(original.colors&&(original.level!=master_level||original.totcolor!=high_area)){
   color_v04_abort("invalid_grid");return;
  }
  const int patch_width=bounds.x1-bounds.x0+1,patch_height=bounds.y1-bounds.y0+1;
  const bool full_grid=!original.colors;
  full_grid_count+=size_t(full_grid);patch_grid_count+=size_t(!full_grid);
  const size_t staged_pixels=full_grid?size_t(high_area):size_t(patch_width)*patch_height;
  if(!paint&&(sampled_count>budget/sample_work_bytes||
      staged_pixel_total>(budget-sampled_count*sample_work_bytes)/sizeof(float[4])||
      staged_pixels>(budget-sampled_count*sample_work_bytes)/sizeof(float[4])-staged_pixel_total)){
   color_v04_abort("stage_budget");return;
  }
  staged_pixel_total+=staged_pixels;
  auto stage=std::make_unique<ColorV04GridStage>();stage->index=g;stage->side=high_side;
  stage->x0=bounds.x0;stage->y0=bounds.y0;stage->width=patch_width;stage->height=patch_height;
  stage->full_grid=full_grid;stage->reusable=!full_grid;stage->capacity=staged_pixels;
  if(direct_values&&original.colors&&unhidden){
   stage->direct_values=true;stage->reusable=false;stage->capacity=0;
   stage_tasks.push_back({original.colors,&entry.second,bounds,stage.get()});
   staged.emplace(g,std::move(stage));
   if(diagnostics)stage_init_seconds+=BLI_time_now_seconds()-stage_init_start;
   continue;
  }
  stage->colors=full_grid?MEM_new_array_uninitialized<float[4]>(staged_pixels,"Polypaint V04 staged master"):
                          color_v04_scratch.acquire(staged_pixels);
  if(parallel_stage&&original.colors&&unhidden){
   stage_tasks.push_back({original.colors,&entry.second,bounds,stage.get()});
   staged.emplace(g,std::move(stage));
   if(diagnostics)stage_init_seconds+=BLI_time_now_seconds()-stage_init_start;
   continue;
  }
  /* Preserve atomic publication and source validation. Dense grids need
   * only a copy of the affected rectangle. A grid without a color master is
   * initialized densely once, because publication must still be atomic. */
  if(original.colors)for(int y=bounds.y0;y<=bounds.y1;y++){
   std::memcpy(stage->colors+size_t(y-bounds.y0)*patch_width,
               original.colors+size_t(y)*high_side+bounds.x0,
               size_t(patch_width)*sizeof(float[4]));
  }
  else if(!bke::multires_layers::polypaint_fill_grid_from_base(
              mesh,name,g,master_level,stage->colors))return;
  for(size_t i=0;i<staged_pixels;i++)for(float value:stage->colors[i])if(!std::isfinite(value))return;
  if(diagnostics)stage_init_seconds+=BLI_time_now_seconds()-stage_init_start;
  const double project_start=diagnostics?BLI_time_now_seconds():0.0;
  auto project_pixel=[&](int x,int y,const V04RGBA *direct)->bool{
   const size_t i=full_grid?size_t(y)*high_side+x:
      size_t(y-bounds.y0)*patch_width+(x-bounds.x0);
   const float u=float(x)/(high_side-1),v=float(y)/(high_side-1);
   float before[4];
   std::memcpy(before,stage->colors[i],sizeof(before));
   double protection=0;
   if(hidden_grids&&hidden_grids[g].hidden&&hidden_grids[g].level>=1&&hidden_grids[g].level<=13){const int side=bke::subdiv::grid_size_from_level(hidden_grids[g].level);const int hx=int(std::round(u*(side-1))),hy=int(std::round(v*(side-1)));if(BLI_BITMAP_TEST(hidden_grids[g].hidden,hy*side+hx))protection=1;}
   if(high_side>low_side&&mask_grids&&mask_grids[g].data&&mask_grids[g].level>=1&&mask_grids[g].level<=13){const int side=bke::subdiv::grid_size_from_level(mask_grids[g].level);const int mx=int(std::round(u*(side-1))),my=int(std::round(v*(side-1)));protection=std::max(protection,double(std::clamp(mask_grids[g].data[my*side+mx],0.f,1.f)));}
   if(direct){
    const double change[4]={double((*direct)[0]),double((*direct)[1]),double((*direct)[2]),double((*direct)[3])};
    return color_project_v04::apply_delta(before,change,protection,paint?4:3,stage->colors[i]);
   }
   return color_project_v04::sample(before,high_side,low_side,x,y,entry.second,
        protection,paint?4:3,stage->colors[i]);
  };
  if(high_side==low_side){
   /* At the master level, interpolation is exactly an indexed delta write. */
   if(direct_project&&(!hidden_grids||!hidden_grids[g].hidden)){
    ++pp07_direct_grids;
    /* The staged source was already validated; no UV/protection lookup is
     * needed for direct, unhidden master-level writes. Keep delta arithmetic. */
    for(const auto &point:entry.second){
     const int x=point.first%low_side,y=point.first/low_side;
     const size_t i=full_grid?size_t(point.first):size_t(y-bounds.y0)*patch_width+(x-bounds.x0);
     float *pixel=stage->colors[i];
     const double change[4]={double(point.second[0]),double(point.second[1]),double(point.second[2]),double(point.second[3])};
     if(!color_project_v04::apply_delta(pixel,change,0.0,4,pixel))return;
    }
   }
   else for(const auto &point:entry.second)if(!project_pixel(point.first%low_side,point.first/low_side,&point.second))return;
  }else{
   std::atomic_bool projection_failed=false;
   threading::parallel_for(IndexRange(bounds.y0,patch_height),8,[&](const IndexRange rows){
    for(const int y:rows){
     if(projection_failed.load(std::memory_order_relaxed))return;
     for(int x=bounds.x0;x<=bounds.x1;x++)if(!project_pixel(x,y,nullptr)){
      projection_failed.store(true,std::memory_order_relaxed);return;
     }
    }
   });
   if(projection_failed.load(std::memory_order_relaxed))return;
  }
  if(diagnostics)project_seconds+=BLI_time_now_seconds()-project_start;
  staged.emplace(g,std::move(stage));
 }
 if(!stage_tasks.empty()){
  const double start=diagnostics?BLI_time_now_seconds():0.0;
  std::atomic_bool failed=false;
  threading::parallel_for(IndexRange(int64_t(stage_tasks.size())),1,[&](const IndexRange range){
   for(const int64_t k:range){
    const auto &task=stage_tasks[size_t(k)];
    const bool ok=task.stage->direct_values?
       color_project_v04::prepare_direct_values(task.source,high_side,task.bounds,*task.points,simd):
       color_project_v04::stage_direct_patch(task.source,high_side,task.bounds,*task.points,task.stage->colors);
    if(!ok){
     failed.store(true,std::memory_order_relaxed);return;
    }
   }
  });
  if(failed.load(std::memory_order_relaxed)){color_v04_abort("parallel_stage");return;}
  for(const auto &task:stage_tasks){
   if(task.stage->direct_values){++pp07c_direct_grids;pp07c_direct_pixels+=task.points->size();if(graph_stage)++pp07audit_graph_stage_grids;}
   else ++pp07b_stage_grids;
  }
  if(diagnostics)project_seconds+=BLI_time_now_seconds()-start;
 }
 if(memory_audit){
  uint64_t stage_bytes=0,delta_bytes=0;
  for(const auto &entry:staged){
   const auto &stage=*entry.second;
   if(stage.colors)stage_bytes+=uint64_t(stage.capacity)*sizeof(float[4]);
  }
  for(const auto &entry:delta)delta_bytes+=uint64_t(entry.second.capacity())*sizeof(ColorV04GridDelta::value_type);
  pp09_stage_peak=std::max(pp09_stage_peak,stage_bytes);
  pp09_delta_peak=std::max(pp09_delta_peak,delta_bytes);
  pp09_factor_peak=std::max(pp09_factor_peak,uint64_t(factor_stream.capacity())*sizeof(PP01FactorStream::value_type));
  ++pp09_memory_dabs;
 }
 const double undo_start=diagnostics?BLI_time_now_seconds():0.0;
  if(!cage){
   std::vector<int> undo_indices;
   /* Capture every projected rectangle while the live master still contains
    * the pre-dab colors. Repeated dabs only add pixels not yet in the step. */
   for(const auto &entry:staged){const auto &stage=*entry.second;
    if(sparse_undo&&!stage.full_grid){
     const auto &points=delta.at(entry.first);
     undo_indices.clear();undo_indices.reserve(points.size());
     for(const auto &point:points)undo_indices.push_back(point.first);
     if(!undo::capture_color_master_indices_v04(ob,entry.first,undo_indices.data(),undo_indices.size())){
      color_v04_abort("grid_undo_indices");return;
     }
     pp07b_undo_indices+=undo_indices.size();
     continue;
    }
    if(!undo::capture_color_master_region_v04(
           ob,entry.first,stage.x0,stage.y0,stage.width,stage.height)){
     color_v04_abort("grid_undo_capture");return;
    }
   }
  }
 if(cage){
  /* Corner colors at a vertex span neighboring PBVH nodes. Capture every
   * affected face before changing the base attribute, even outside the brush
   * nodes. Do not silently prune boundary vertices to fit an Undo footprint. */
  std::set<int> changed_faces;
  if(paint)for(const auto &entry:paint_result.writes)for(int f:vert_faces[entry.first])changed_faces.insert(f);
  else for(const auto &entry:result.writes)for(int f:vert_faces[entry.first])changed_faces.insert(f);
  IndexMaskMemory memory;
  const auto all_nodes=bke::pbvh::all_leaf_nodes(tree,memory);
  const auto nodes=tree.nodes<bke::pbvh::MeshNode>();
  const auto support_nodes=IndexMask::from_predicate(all_nodes,memory,[&](int n){
   for(int f:nodes[n].faces())if(changed_faces.find(f)!=changed_faces.end())return true;
   return false;
  },exec_mode::grain_size(1));
  undo::push_nodes(depsgraph,ob,support_nodes,undo::Type::Color);
  for(const auto &entry:staged){const auto &stage=*entry.second;
   if(!undo::capture_color_master_region_v04(
          ob,entry.first,stage.x0,stage.y0,stage.width,stage.height)){
    color_v04_abort("L0_undo_capture");return;
   }
  }
  /* L0: observe the combined base/master color write before writable attribute acquisition. */
  mesh.runtime->multires_master_writes.before_color_write();
  auto attribute=active_color_attribute_for_write(mesh);if(!attribute)return;
  if(paint)for(const auto &entry:paint_result.writes){const auto &v=entry.second.after;color_vert_set(faces,corner_verts,vert_faces,attribute.domain,entry.first,float4(v[0],v[1],v[2],v[3]),attribute.span);}
  else for(const auto &entry:result.writes){const auto &v=entry.second;color_vert_set(faces,corner_verts,vert_faces,attribute.domain,entry.first,float4(v[0],v[1],v[2],v[3]),attribute.span);}
  attribute.finish();
  tree.tag_colors_changed(support_nodes,name);
 }
 const double publish_start=diagnostics?BLI_time_now_seconds():0.0;
 /* HR: one observation for the entire publication, including descriptor replacement.
  * The L0 path has already observed this batch above. */
 if(!cage&&!staged.empty())mesh.runtime->multires_master_writes.before_color_write();
 for(auto &entry:staged){
  auto &live=mmd->sculpt_color_grids[entry.first];auto &stage=*entry.second;
  if(stage.full_grid){MEM_SAFE_DELETE(live.colors);live.colors=stage.colors;stage.colors=nullptr;live.level=master_level;live.totcolor=high_area;}
  else if(stage.direct_values){
   for(const auto &point:delta.at(entry.first))
    std::memcpy(live.colors[point.first],point.second.data(),sizeof(float[4]));
  }
  else if(sparse_undo&&delta.at(entry.first).size()<size_t(stage.width)*stage.height/2){
   /* Sparse direct writes need not republish unchanged patch pixels. */
   for(const auto &point:delta.at(entry.first)){
    const int x=point.first%low_side,y=point.first/low_side;
    std::memcpy(live.colors[point.first],stage.colors[size_t(y-stage.y0)*stage.width+x-stage.x0],sizeof(float[4]));
   }
   ++pp07b_sparse_publish_grids;
  }
  else for(int y=0;y<stage.height;y++){
   std::memcpy(live.colors+size_t(stage.y0+y)*high_side+stage.x0,
               stage.colors+size_t(y)*stage.width,size_t(stage.width)*sizeof(float[4]));
  }
 }
 const double publish_end=diagnostics?BLI_time_now_seconds():0.0;
 if(paint&&wet_mix>0)ss.cache->paint_brush.wet_mix_prev_color=wet_next;
 const double redraw_start=diagnostics?BLI_time_now_seconds():0.0;
 if(!cage){
  /* Delta projection can publish duplicate edge samples into grids owned by a
   * PBVH node just outside the brush mask. Tag every owner of a staged grid,
   * otherwise the persistent master is correct while the draw cache can show
   * rectangular node/grid boundaries until a later global refresh. Avoid the
   * all-node lookup for the common case where the brush mask owns every grid. */
  std::unordered_set<int> external_grids;
  external_grids.reserve(staged.size());
  for(const auto &entry:staged)external_grids.insert(entry.first);
  const auto grid_nodes=tree.nodes<bke::pbvh::GridsNode>();
  node_mask.foreach_index([&](const int n){
   for(const int grid:grid_nodes[n].grids())external_grids.erase(grid);
  });
  const char *dirty_env=std::getenv("BLENDER_PP07B_DIRTY_NODES_V01");
  const bool selective_dirty=paint&&!small_dab&&dirty_env&&std::strcmp(dirty_env,"1")==0;
  if(external_grids.empty()&&!selective_dirty)tree.tag_colors_changed(node_mask,name);
  else{
   IndexMaskMemory redraw_memory;
   const IndexMask candidates=external_grids.empty()?node_mask:bke::pbvh::all_leaf_nodes(tree,redraw_memory);
   const IndexMask redraw=IndexMask::from_predicate(candidates,redraw_memory,[&](const int n){
    for(const int grid:grid_nodes[n].grids())if(staged.contains(grid))return true;
    return false;
   },exec_mode::grain_size(1));
   tree.tag_colors_changed(redraw,name);
   if(selective_dirty)pp07b_dirty_nodes+=redraw.size();
   if(polypaint_v04_diagnostics_enabled()){
    std::printf("[POLYPAINT_V04_REDRAW] mode=BOUNDARY nodes=%lld external_grids=%llu\n",
      (long long)redraw.size(),(unsigned long long)external_grids.size());std::fflush(stdout);
   }
  }
 }
 else tree.tag_colors_changed(node_mask,name);
 const double redraw_end=diagnostics?BLI_time_now_seconds():0.0;
 if(polypaint_v04_diagnostics_enabled()){
  std::printf("[POLYPAINT_V04] level=%d master=%d brush=%d grids=%llu changed=%llu\n",int(mmd->sculptlvl),master_level,int(brush.sculpt_brush_type),(unsigned long long)staged.size(),(unsigned long long)changed_count);std::fflush(stdout);
  std::printf("[POLYPAINT_V04_PROFILE] collect=%.3fms calculate=%.3fms "
              "stage_init=%.3fms project=%.3fms publish=%.3fms redraw=%.3fms delta_group=%.3fms undo=%.3fms "
              "total=%.3fms full_grids=%llu patch_grids=%llu staged_pixels=%llu\n",
    (collect_end-profile_start)*1000.0,(calculate_end-collect_end)*1000.0,
    stage_init_seconds*1000.0,project_seconds*1000.0,
    (publish_end-publish_start)*1000.0,(redraw_end-redraw_start)*1000.0,
    (delta_end-calculate_end)*1000.0,(publish_start-undo_start)*1000.0,
    (redraw_end-profile_start)*1000.0,(unsigned long long)full_grid_count,
    (unsigned long long)patch_grid_count,(unsigned long long)staged_pixel_total);
  if(!cage){
   const double collect_seconds=collect_end-profile_start;
   const double accounted=reserve_seconds+gather_seconds+factor_seconds+index_seconds;
   std::printf("[POLYPAINT_V04_COLLECT] reserve=%.3fms gather=%.3fms factors=%.3fms "
               "index=%.3fms other=%.3fms\n",
     reserve_seconds*1000.0,gather_seconds*1000.0,factor_seconds*1000.0,
     index_seconds*1000.0,std::max(0.0,collect_seconds-accounted)*1000.0);
  }
  std::fflush(stdout);
 }
}
}

#include "sculpt_polypaint_v04_probe.hh"
