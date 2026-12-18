/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include "BKE_multires_polypaint_l0_v04d.hh"
#include "BKE_multires_grid_fingerprint.hh"
#include <chrono>
#include <set>
#include "MEM_guardedalloc.h"
namespace blender::ed::sculpt_paint::color {
inline bool color_v04_export(bContext *C,wmOperator *op){
 Object &ob=*CTX_data_active_object(C);const auto &ss=*ob.runtime->sculpt_session;
 auto *mmd=color_v04_modifier(ob);if(!mmd)return false;
 const auto &mesh=*id_cast<const Mesh*>(ob.data);const bool summary=RNA_enum_get(op->ptr,"action")==4;
 const int level=std::max(1,int(mmd->sculpt_color_level?mmd->sculpt_color_level:mmd->totlvl));
 if(level<1||level>13||(mmd->sculpt_color_grids&&mmd->sculpt_color_grids_num!=mesh.corners_num))return false;
 const int side=bke::subdiv::grid_size_from_level(level),area=side*side;
 const int64_t total=int64_t(mesh.corners_num)*area;if(total>INT_MAX||(!summary&&total>1048576))return false;
 char path[FILE_MAX];RNA_string_get(op->ptr,"filepath",path);FILE *out=std::fopen(path,"wb");if(!out)return false;
 uint64_t colors_hash=1469598103934665603ULL,positions_hash=colors_hash,mask_hash=colors_hash,face_hash=colors_hash,layer_hash=colors_hash,base_color_hash=colors_hash,protection_hash=colors_hash;
 auto hash=[](uint64_t &h,const void *bytes,size_t size){const auto *b=static_cast<const unsigned char*>(bytes);for(size_t i=0;i<size;i++){h^=b[i];h*=1099511628211ULL;}};
 std::fprintf(out,"{\"wet_samples\":%llu,\"wet_fallbacks\":%llu,\"wet_reuses\":%llu,",(unsigned long long)color_v04_wet_samples,(unsigned long long)color_v04_wet_fallbacks,(unsigned long long)color_v04_wet_reuses);
 std::fprintf(out,"\"pp07_compact_dabs\":%llu,\"pp07_parallel_dabs\":%llu,\"pp07_direct_grids\":%llu,\"pp07_topology_hits\":%llu,\"pp07_topology_misses\":%llu,",
   (unsigned long long)pp07_compact_dabs,(unsigned long long)pp07_parallel_dabs,
   (unsigned long long)pp07_direct_grids,(unsigned long long)pp07_topology_hits,(unsigned long long)pp07_topology_misses);
 std::fprintf(out,"\"pp07b_grid_dabs\":%llu,\"pp07b_factor_dabs\":%llu,\"pp07b_stage_grids\":%llu,\"pp07b_undo_indices\":%llu,\"pp07b_sparse_publish_grids\":%llu,",
   (unsigned long long)pp07b_grid_dabs,(unsigned long long)pp07b_factor_dabs,
   (unsigned long long)pp07b_stage_grids,(unsigned long long)pp07b_undo_indices,
   (unsigned long long)pp07b_sparse_publish_grids);
 std::fprintf(out,"\"pp07b_dirty_nodes\":%llu,",(unsigned long long)pp07b_dirty_nodes);
 std::fprintf(out,"\"pp07c_direct_grids\":%llu,\"pp07c_direct_pixels\":%llu,\"pp07c_adaptive_small_dabs\":%llu,\"pp07c_factor_blocked\":[",
   (unsigned long long)pp07c_direct_grids,(unsigned long long)pp07c_direct_pixels,
   (unsigned long long)pp07c_adaptive_small_dabs);
 for(int i=0;i<8;++i)std::fprintf(out,"%s%llu",i?",":"",(unsigned long long)pp07c_factor_blocked[i]);
 std::fprintf(out,"],");
 std::fprintf(out,"\"pp07d_fused_dabs\":%llu,\"pp07d_interior_samples\":%llu,\"pp07d_serial_factors\":%llu,\"pp07d_scratch_reused\":%llu,\"pp07d_scratch_bytes\":%llu,",
   (unsigned long long)pp07d_fused_dabs,(unsigned long long)pp07d_interior_samples,
   (unsigned long long)pp07d_serial_factors,(unsigned long long)pp07d_scratch_reused,
   (unsigned long long)pp07d_scratch_bytes);
 std::fprintf(out,"\"pp07audit_graph_dabs\":%llu,\"pp07audit_graph_pixels\":%llu,\"pp07audit_parallel_batches\":%llu,\"pp07audit_graph_stage_grids\":%llu,",
   (unsigned long long)pp07audit_graph_dabs,(unsigned long long)pp07audit_graph_pixels,
   (unsigned long long)pp07audit_parallel_batches,(unsigned long long)pp07audit_graph_stage_grids);
 std::fprintf(out,"\"pp08_dabs\":%llu,\"pp08_roots\":%llu,\"pp08_residual\":%llu,\"pp08_support_bound\":%llu,\"pp08_batches\":%llu,\"pp08_fallbacks\":%llu,\"pp08_retained_bytes\":%llu,",
   (unsigned long long)pp08_dabs,(unsigned long long)pp08_roots,(unsigned long long)pp08_residual,
   (unsigned long long)pp08_support_bound,(unsigned long long)pp08_batches,
   (unsigned long long)pp08_fallbacks,(unsigned long long)pp08_retained_bytes);
 std::fprintf(out,"\"pp08_factor_stream_dabs\":%llu,\"pp08_factor_stream_samples\":%llu,\"pp08_factor_map_fallbacks\":%llu,",
   (unsigned long long)pp08_factor_stream_dabs,(unsigned long long)pp08_factor_stream_samples,(unsigned long long)pp08_factor_map_fallbacks);
 std::fprintf(out,"\"pp08_blur_dabs\":%llu,\"pp08_smear_dabs\":%llu,",
   (unsigned long long)pp08_blur_dabs,(unsigned long long)pp08_smear_dabs);
 std::fprintf(out,"\"pp08g_seam_delta_samples\":%llu,",(unsigned long long)pp08g_seam_delta_samples);
 std::fprintf(out,"\"pp08gi_dabs\":%llu,\"pp08h_hits\":%llu,\"pp08h_misses\":%llu,\"pp08i_work_peak\":%llu,\"pp08i_waves\":%llu,\"pp08i_released_bytes\":%llu,",
   (unsigned long long)pp08gi_dabs,(unsigned long long)pp08h_hits,(unsigned long long)pp08h_misses,
   (unsigned long long)pp08i_work_peak,(unsigned long long)pp08i_waves,(unsigned long long)pp08i_released_bytes);
 std::fprintf(out,"\"pp10_stable_reuses\":%llu,\"pp10_stable_grows\":%llu,\"pp10_stable_evictions\":%llu,\"pp10_prepared_smear_dabs\":%llu,",
   (unsigned long long)pp10_stable_reuses,(unsigned long long)pp10_stable_grows,
   (unsigned long long)pp10_stable_evictions,(unsigned long long)pp10_prepared_smear_dabs);
 const char *mem_env=std::getenv("BLENDER_PP09_MEMORY_AUDIT");
 if(mem_env&&std::strcmp(mem_env,"1")==0){
  const auto undo_mem=undo::pp09_undo_memory();
  std::fprintf(out,"\"pp09_guarded_allocator_live_bytes\":%llu,\"pp09_guarded_allocator_live_blocks\":%llu,",
     (unsigned long long)MEM_get_memory_in_use(),
     (unsigned long long)MEM_get_memory_blocks_in_use());
  const auto phase_ms=std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
  std::fprintf(out,"\"pp09_phase_unix_ms\":%lld,\"pp09_memory_dabs\":%llu,\"pp09_stage_peak_bytes\":%llu,\"pp09_grid_delta_peak_bytes\":%llu,\"pp09_factor_capacity_preundo_peak_bytes\":%llu,\"pp09_stage_pool_retained_bytes\":%llu,\"pp09_undo_stack_accounted_bytes\":%llu,\"pp09_undo_sculpt_accounted_bytes\":%llu,\"pp09_undo_color_master_accounted_bytes\":%llu,\"pp09_undo_steps\":%llu,",
    (long long)phase_ms,(unsigned long long)pp09_memory_dabs,
    (unsigned long long)pp09_stage_peak,(unsigned long long)pp09_delta_peak,
    (unsigned long long)pp09_factor_peak,(unsigned long long)color_v04_scratch.retained_bytes,
    (unsigned long long)undo_mem.stack_bytes,(unsigned long long)undo_mem.sculpt_bytes,
    (unsigned long long)undo_mem.color_master_bytes,(unsigned long long)undo_mem.steps);
 }
 std::fprintf(out,"\"blur_backend\":4,\"blur_dabs\":%llu,\"smear_dabs\":%llu,\"paint_dabs\":%llu,\"budget_aborts\":%llu,\"level\":%d,\"master_level\":%d,\"master_side\":%d,\"present\":[",(unsigned long long)color_v04_blur_dabs,(unsigned long long)color_v04_smear_dabs,(unsigned long long)color_v04_paint_dabs,(unsigned long long)color_v04_aborts,int(mmd->sculptlvl),int(mmd->sculpt_color_level),side);
 for(int g=0;g<mesh.corners_num;g++)std::fprintf(out,"%s%d",g?",":"",int(mmd->sculpt_color_grids&&mmd->sculpt_color_grids[g].colors));
 std::fprintf(out,"],\"colors\":[");float first[4]={};bool nonuniform=false;
 const bool has_color=mesh.active_color_attribute&&mesh.active_color_attribute[0];
 const char *protect_env=std::getenv("BLENDER_PP08_PROTECTION_PROBE");
 const bool protection_probe=protect_env&&std::strcmp(protect_env,"1")==0&&ss.subdiv_ccg&&
     mmd->sculptlvl==level&&ss.subdiv_ccg->grid_area==area&&ss.subdiv_ccg->grids_num==mesh.corners_num&&
     (ss.subdiv_ccg->masks.is_empty()||ss.subdiv_ccg->masks.size()==total)&&
     (ss.subdiv_ccg->grid_hidden.is_empty()||(ss.subdiv_ccg->grid_hidden.size()==mesh.corners_num&&
       ss.subdiv_ccg->grid_hidden.group_size()==area));
 uint64_t protected_color_hash=1469598103934665603ULL;
 uint64_t full_mask_samples=0,partial_mask_samples=0,protected_samples=0;
 uint64_t master_bytes=0;
 if(mmd->sculpt_color_grids)for(int g=0;g<mesh.corners_num;g++){
  const auto &grid=mmd->sculpt_color_grids[g];
  if(grid.colors&&grid.totcolor>0)master_bytes+=uint64_t(grid.totcolor)*sizeof(float[4]);
 }
 const uint64_t ccg_positions_bytes=ss.subdiv_ccg?uint64_t(ss.subdiv_ccg->positions.size())*sizeof(float3):0;
 const uint64_t ccg_normals_bytes=ss.subdiv_ccg?uint64_t(ss.subdiv_ccg->normals.size())*sizeof(float3):0;
 const uint64_t ccg_masks_bytes=ss.subdiv_ccg?uint64_t(ss.subdiv_ccg->masks.size())*sizeof(float):0;
 for(int g=0;has_color&&g<mesh.corners_num;g++)for(int j=0;j<area;j++){
  float v[4];if(!bke::multires_layers::polypaint_sample_with_base(*mmd,mesh,mesh.active_color_attribute,g,float(j%side)/(side-1),float(j/side)/(side-1),v)){std::fclose(out);return false;}
  for(float c:v)if(!std::isfinite(c)){std::fclose(out);return false;}
  if(protection_probe){
   const auto &ccg=*ss.subdiv_ccg;
   const int i=g*area+j;
   const float mask=ccg.masks.is_empty()?0.f:ccg.masks[i];
   const bool hide=!ccg.grid_hidden.is_empty()&&bool(ccg.grid_hidden[g][j]);
   full_mask_samples+=mask>=1.f;partial_mask_samples+=mask>0.f&&mask<1.f;
   if(hide||mask>=1.f){++protected_samples;hash(protected_color_hash,&i,sizeof(i));hash(protected_color_hash,v,sizeof(v));}
  }
  hash(colors_hash,v,sizeof(v));if(g==0&&j==0)std::memcpy(first,v,sizeof(v));else nonuniform|=std::memcmp(first,v,sizeof(v))!=0;
  if(!summary)std::fprintf(out,"%s[%.9g,%.9g,%.9g,%.9g]",g||j?",":"",v[0],v[1],v[2],v[3]);
 }
 std::fprintf(out,"],\"protection_probe\":%s,\"protected_color_hash\":\"%llu\",\"full_mask_samples\":%llu,\"partial_mask_samples\":%llu,\"protected_samples\":%llu,",
   protection_probe?"true":"false",(unsigned long long)protected_color_hash,(unsigned long long)full_mask_samples,
   (unsigned long long)partial_mask_samples,(unsigned long long)protected_samples);
 std::fprintf(out,"\"master_payload_bytes\":%llu,\"ccg_positions_payload_bytes\":%llu,\"ccg_normals_payload_bytes\":%llu,\"ccg_masks_payload_bytes\":%llu,\"l0_preview\":[",
   (unsigned long long)master_bytes,(unsigned long long)ccg_positions_bytes,
   (unsigned long long)ccg_normals_bytes,(unsigned long long)ccg_masks_bytes);
 if(has_color&&!summary){
  MultiresModifierData implicit{};
  for(int corner=0;corner<mesh.corners_num;corner++){
   float fallback[4],value[4];
   if(!bke::multires_layers::polypaint_sample_with_base(implicit,mesh,mesh.active_color_attribute,corner,.5f,.5f,fallback)){std::fclose(out);return false;}
   const auto *grid=mmd->sculpt_color_grids?&mmd->sculpt_color_grids[corner]:nullptr;
   bke::multires_polypaint_l0_v04d::restrict_grid(grid?grid->colors:nullptr,grid?grid->level:0,grid?grid->totcolor:0,fallback,value);
   std::fprintf(out,"%s[%.9g,%.9g,%.9g,%.9g]",corner?",":"",value[0],value[1],value[2],value[3]);
  }
 }
 std::fprintf(out,"],\"positions\":[");
 const auto positions=ss.subdiv_ccg?ss.subdiv_ccg->positions.as_span():mesh.vert_positions();
 for(int i=0;i<positions.size();i++){const auto &v=positions[i];hash(positions_hash,&v.x,sizeof(float)*3);if(!summary)std::fprintf(out,"%s[%.9g,%.9g,%.9g]",i?",":"",v.x,v.y,v.z);}
 std::fprintf(out,"],\"hidden\":[");bool first_hidden=true;
 /* Count exactly the indices emitted below, even without the optional color protection probe. */
 uint64_t hidden_samples=0;
 if(ss.subdiv_ccg&&!ss.subdiv_ccg->grid_hidden.is_empty())for(int g=0;g<ss.subdiv_ccg->grids_num;g++)for(int j=0;j<ss.subdiv_ccg->grid_area;j++)if(ss.subdiv_ccg->grid_hidden[g][j]){std::fprintf(out,"%s%d",first_hidden?"":",",g*ss.subdiv_ccg->grid_area+j);first_hidden=false;++hidden_samples;}
 if(!ss.subdiv_ccg){const auto hide=*mesh.attributes().lookup_or_default<bool>(".hide_vert",bke::AttrDomain::Point,false);for(int i=0;i<mesh.verts_num;i++)if(hide[i]){std::fprintf(out,"%s%d",first_hidden?"":",",i);first_hidden=false;++hidden_samples;}}
 const auto ids=*mesh.attributes().lookup_or_default<int>(".sculpt_face_set",bke::AttrDomain::Face,1);
 const char *fs_audit_env=std::getenv("BLENDER_MULTIRES_FACESETS_ORACLE_T09");
 const bool fs_audit=fs_audit_env&&std::strcmp(fs_audit_env,"1")==0;
 const bool fs_valid=bke::multires_layers::faceset_master_valid(*mmd,mesh.corners_num);
 const bool fs_present=mmd->sculpt_face_set_grids!=nullptr;
 if(fs_audit&&fs_present&&!fs_valid){std::fclose(out);return false;}
 uint64_t base_fs_hash=face_hash,retained_fs_hash=face_hash;
 std::set<int> fs_categories;
 bool fs_categories_truncated=false;
 constexpr size_t fs_category_limit=4096;
 const auto add_category=[&](const int id){
  if(fs_categories.size()<fs_category_limit){fs_categories.insert(id);}
  else if(fs_categories.find(id)==fs_categories.end()){fs_categories_truncated=true;}
 };
 for(int f=0;f<mesh.faces_num;f++){int id=ids[f];hash(face_hash,&id,sizeof(id));if(fs_audit)hash(base_fs_hash,&id,sizeof(id));}
 if(fs_audit)std::fprintf(out,"],\"base_face_sets_hash\":\"%llu\",\"retained_face_sets_grid_hashes\":[",(unsigned long long)base_fs_hash);
 uint64_t fs_samples=0,fs_dense_grids=0,fs_invalid_ids=0;
 uint64_t fs_protected_hash=1469598103934665603ULL,fs_protected_samples=0;
 const bool fs_protection_probe=fs_audit&&fs_valid&&ss.subdiv_ccg&&
   ss.subdiv_ccg->level==mmd->sculpt_face_set_level&&ss.subdiv_ccg->grids_num==mesh.corners_num;
 if(fs_valid){
  const int fs=bke::subdiv::grid_size_from_level(mmd->sculpt_face_set_level);
  if(fs_protection_probe&&(
     ss.subdiv_ccg->grid_area!=fs*fs||
     (!ss.subdiv_ccg->masks.is_empty()&&ss.subdiv_ccg->masks.size()!=int64_t(mesh.corners_num)*fs*fs)||
     (!ss.subdiv_ccg->grid_hidden.is_empty()&&
      (ss.subdiv_ccg->grid_hidden.size()!=mesh.corners_num||ss.subdiv_ccg->grid_hidden.group_size()!=fs*fs)))){
   std::fclose(out);return false;
  }
  for(int g=0;g<mesh.corners_num;g++){
   const auto &grid=mmd->sculpt_face_set_grids[g];
   uint64_t grid_hash=1469598103934665603ULL;
   if(fs_audit){fs_dense_grids+=grid.ids!=nullptr;fs_samples+=uint64_t(fs)*fs;}
   for(int j=0;j<fs*fs;j++){
    int id=grid.ids?grid.ids[j]:grid.uniform_id;hash(face_hash,&id,sizeof(id));
    if(fs_audit){
     hash(retained_fs_hash,&id,sizeof(id));hash(grid_hash,&id,sizeof(id));
     fs_invalid_ids+=id<=0;if(grid.ids||j==0)add_category(id);
     if(fs_protection_probe){
      const auto &ccg=*ss.subdiv_ccg;
      const int64_t index=int64_t(g)*fs*fs+j;
      if((!ccg.masks.is_empty()&&ccg.masks[index]!=0.0f)||
         (!ccg.grid_hidden.is_empty()&&bool(ccg.grid_hidden[g][j]))){
       ++fs_protected_samples;hash(fs_protected_hash,&index,sizeof(index));hash(fs_protected_hash,&id,sizeof(id));
      }
     }
    }
   }
   if(fs_audit)std::fprintf(out,"%s\"%llu\"",g?",":"",(unsigned long long)grid_hash);
  }
 }
 if(fs_audit){
  std::fprintf(out,"],\"retained_face_sets_hash\":\"%llu\",\"retained_face_sets_present\":%s,\"retained_face_sets_level\":%d,\"retained_face_sets_samples\":%llu,\"retained_face_sets_dense_grids\":%llu,\"retained_face_sets_invalid_ids\":%llu,\"retained_face_sets_categories_truncated\":%s,\"retained_face_sets_categories\":[",
   (unsigned long long)retained_fs_hash,fs_present?"true":"false",int(mmd->sculpt_face_set_level),
   (unsigned long long)fs_samples,(unsigned long long)fs_dense_grids,(unsigned long long)fs_invalid_ids,fs_categories_truncated?"true":"false");
  bool first_id=true;for(const int id:fs_categories){std::fprintf(out,"%s%d",first_id?"":",",id);first_id=false;}
  std::fprintf(out,"],\"face_sets_live_protection_probe\":%s,\"face_sets_protected_samples\":%llu,\"face_sets_protected_hash\":\"%llu\"",
   fs_protection_probe?"true":"false",(unsigned long long)fs_protected_samples,(unsigned long long)fs_protected_hash);
 }
 for(const MultiresSculptLayer &layer:mmd->sculpt_layers){hash(layer_hash,layer.name,sizeof(layer.name));hash(layer_hash,&layer.strength,sizeof(layer.strength));if(layer.base_deltas&&layer.base_verts_num>0)hash(layer_hash,layer.base_deltas,size_t(layer.base_verts_num)*sizeof(float[3]));if(layer.disps)for(int g=0;g<layer.grids_num;g++)if(layer.disps[g].disps&&layer.disps[g].totdisp>0)hash(layer_hash,layer.disps[g].disps,size_t(layer.disps[g].totdisp)*sizeof(float[3]));}
 const auto *hidden=static_cast<const MDisps*>(CustomData_get_layer(&mesh.corner_data,CD_MDISPS));const auto *masks=static_cast<const GridPaintMask*>(CustomData_get_layer(&mesh.corner_data,CD_GRID_PAINT_MASK));
 /* Independent retained-grid protection oracle. Read the stored arrays
  * directly, not the native write guard or the current coarse projection.
  * A coarse edit must leave every ID in each protected grid unchanged. */
 if(fs_audit){
  bool retained_protection_valid=fs_valid&&hidden&&mmd->sculpt_face_set_level==mmd->totlvl;
  const int fs=fs_valid?bke::subdiv::grid_size_from_level(mmd->sculpt_face_set_level):0;
  if(retained_protection_valid){
   for(int g=0;g<mesh.corners_num;g++){
    if(hidden[g].level!=mmd->totlvl||hidden[g].totdisp!=fs*fs){
     retained_protection_valid=false;break;
    }
   }
  }
  std::fprintf(out,",\"retained_face_sets_protection_valid\":%s,\"retained_face_sets_protected_grids\":[",
               retained_protection_valid?"true":"false");
  bool first_grid=true;
  if(retained_protection_valid){
   for(int g=0;g<mesh.corners_num;g++){
    bool blocked=false;
    if(hidden[g].hidden){
     for(int j=0;j<fs*fs;j++){
      if(BLI_BITMAP_TEST(hidden[g].hidden,j)){blocked=true;break;}
     }
    }
    if(!blocked&&masks){
     const auto &mask=masks[g];
     if(!mask.data||mask.level<1||mask.level>unsigned(mmd->totlvl)){blocked=true;}
     else{
      const int ms=bke::subdiv::grid_size_from_level(mask.level);
      for(int j=0;j<ms*ms;j++){
       if(mask.data[j]!=0.0f){blocked=true;break;}
      }
     }
    }
    if(blocked){std::fprintf(out,"%s%d",first_grid?"":",",g);first_grid=false;}
   }
  }
  std::fprintf(out,"]");
 }
 int full_mask_corners=0;
 uint64_t displacement_payload=0,persistent_mask_payload=0,hidden_logical_bytes=0;
 for(int g=0;g<mesh.corners_num;g++){
  if(hidden&&hidden[g].disps&&hidden[g].totdisp>0)displacement_payload+=uint64_t(hidden[g].totdisp)*sizeof(float[3]);
  if(masks&&masks[g].data&&masks[g].level>=1&&masks[g].level<=13){
   const int ms=bke::subdiv::grid_size_from_level(masks[g].level);persistent_mask_payload+=uint64_t(ms)*ms*sizeof(float);
  }
  if(hidden&&hidden[g].hidden&&hidden[g].level>=1&&hidden[g].level<=13){
   const int hs=bke::subdiv::grid_size_from_level(hidden[g].level);hidden_logical_bytes+=(uint64_t(hs)*hs+7)/8;
  }
  if(masks&&masks[g].data&&masks[g].level>=1&&masks[g].level<=13){const int ms=bke::subdiv::grid_size_from_level(masks[g].level);full_mask_corners+=masks[g].data[ms*ms-1]>=1.f;}
  if(hidden&&hidden[g].hidden){const int hs=bke::subdiv::grid_size_from_level(hidden[g].level);for(int j=0;j<hs*hs;j++){const unsigned char bit=BLI_BITMAP_TEST(hidden[g].hidden,j)?1:0;hash(protection_hash,&bit,1);}}
  if(masks&&masks[g].data){const int ms=bke::subdiv::grid_size_from_level(masks[g].level);hash(protection_hash,masks[g].data,size_t(ms)*ms*sizeof(float));}
 }
 if(has_color){const auto base=*mesh.attributes().lookup<ColorGeometry4f>(mesh.active_color_attribute,bke::AttrDomain::Corner);for(int c=0;c<base.size();c++){const auto v=base[c];hash(base_color_hash,&v.r,sizeof(float)*4);}}
 if(!fs_audit)std::fprintf(out,"]");
 if(const char *audit=std::getenv("BLENDER_MULTIRES_SHARED_AUDIT");audit&&std::strcmp(audit,"1")==0){
  const auto inventory=bke::multires_layers::inspect_storage(*mmd,mesh);
  const auto &owner=ss.multires_owner;
  std::fprintf(out,",\"shared_owner_epoch\":\"%llu\",\"shared_view_epoch\":\"%llu\",\"shared_binding\":%d,\"shared_descriptor_rejected\":\"%llu\",",
   (unsigned long long)owner.epoch(),(unsigned long long)owner.view(),int(inventory.binding),
   (unsigned long long)inventory.rejected);
  const auto emit=[&](const char *name,const auto &values){
   std::fprintf(out,"\"%s\":[",name);
   for(size_t i=0;i<values.size();++i)std::fprintf(out,"%s\"%llu\"",i?",":"",(unsigned long long)values[i]);
   std::fprintf(out,"]");
  };
  emit("shared_payload_bytes",inventory.bytes);std::fprintf(out,",");
  emit("shared_descriptor_counts",inventory.descriptors);std::fprintf(out,",");
  emit("shared_materialized_counts",inventory.materialized);std::fprintf(out,",");
  emit("shared_owner_notifications",owner.notifications().channel);
  std::fprintf(out,",\"shared_owner_exhausted\":%s",owner.notifications().exhausted?"true":"false");
 }
 /* REDO-CORR01 B2: read-only regional observation, independent of T11. */
 const char *redo_audit=std::getenv("BLENDER_SCULPT_REDO_GRID_AUDIT_V01");
 if(summary&&redo_audit&&std::strcmp(redo_audit,"1")==0){
  const auto *ccg=ss.subdiv_ccg;
  const bool valid=ccg&&ccg->grids_num>0&&ccg->grid_area>0&&
      ccg->grids_num==mesh.corners_num&&
      ccg->positions.size()==int64_t(ccg->grids_num)*ccg->grid_area&&
      ccg->normals.size()==ccg->positions.size();
  std::fprintf(out,",\"redo_grid_audit_valid\":%s,\"redo_grid_area\":%d,\"redo_grid_fingerprints\":[",
               valid?"true":"false",valid?ccg->grid_area:0);
  if(valid){
   for(int g=0;g<ccg->grids_num;++g){
    bke::multires_grid_audit::Fingerprint p,n;
    for(int j=0;j<ccg->grid_area;++j){
     const int64_t i=int64_t(g)*ccg->grid_area+j;
     const auto &v=ccg->positions[i];
     const auto &w=ccg->normals[i];
     p.add(v.x,v.y,v.z);
     n.add(w.x,w.y,w.z);
    }
    std::fprintf(out,"%s[\"%llu\",\"%llu\",%llu,%llu]",g?",":"",
                 (unsigned long long)p.hash,(unsigned long long)n.hash,
                 (unsigned long long)p.nonfinite,(unsigned long long)n.nonfinite);
   }
  }
  std::fprintf(out,"]");
 }
 /* B3: optional raw XYZ stream, one file per SUMMARY snapshot.
  * Native float32 byte order; Windows qualification reader uses little endian. */
 const char *redo_dump=std::getenv("BLENDER_SCULPT_REDO_COORD_DUMP_V01");
 if(summary&&redo_dump&&std::strcmp(redo_dump,"1")==0){
  const auto *ccg=ss.subdiv_ccg;
  bool ok=ccg&&ccg->grids_num>0&&ccg->grid_area>0&&
      ccg->grids_num==mesh.corners_num&&
      ccg->positions.size()==int64_t(ccg->grids_num)*ccg->grid_area;
  char dump_path[FILE_MAX];
  const int length=std::snprintf(dump_path,sizeof(dump_path),"%s.xyz.f32",path);
  ok=ok&&length>0&&size_t(length)<sizeof(dump_path);
  uint64_t written=0;
  if(ok){
   FILE *dump=std::fopen(dump_path,"wb");
   if(!dump){ok=false;}
   else{
    static_assert(sizeof(float3)==3*sizeof(float));
    const auto positions=ccg->positions.as_span();
    written=std::fwrite(positions.data(),sizeof(float3),size_t(positions.size()),dump);
    const bool io_error=std::ferror(dump)!=0;
    const int close_result=std::fclose(dump);
    ok=!io_error&&close_result==0&&written==uint64_t(positions.size());
    if(!ok){std::remove(dump_path);}
   }
  }
  std::fprintf(out,",\"redo_coord_dump_valid\":%s,\"redo_coord_dump_samples\":%llu,\"redo_coord_dump_grids\":%d,\"redo_coord_dump_area\":%d",
               ok?"true":"false",(unsigned long long)written,ok?ccg->grids_num:0,ok?ccg->grid_area:0);
 }
 const char *ccg_oracle_env=std::getenv("BLENDER_MULTIRES_CCG_ORACLE_T11");
 if(ccg_oracle_env&&std::strcmp(ccg_oracle_env,"1")==0){
  uint64_t normals_hash=1469598103934665603ULL,disps_hash=normals_hash;
  uint64_t normal_count=0,disps_count=0;
  bool layout_valid=ss.subdiv_ccg&&hidden;
  if(ss.subdiv_ccg){
   const auto &ccg=*ss.subdiv_ccg;
   normal_count=uint64_t(ccg.normals.size());
   if(ccg.positions.size()!=int64_t(ccg.grids_num)*ccg.grid_area||
      ccg.normals.size()!=ccg.positions.size()||ccg.grids_num!=mesh.corners_num){layout_valid=false;}
   for(const auto &n:ccg.normals){hash(normals_hash,&n.x,sizeof(float)*3);}
  }
  if(hidden){
   for(int g=0;g<mesh.corners_num;g++){
    const auto &disp=hidden[g];
    const int level=disp.level,count=disp.totdisp;
    const unsigned char present=disp.disps?1:0;
    hash(disps_hash,&level,sizeof(level));hash(disps_hash,&count,sizeof(count));
    hash(disps_hash,&present,sizeof(present));
    if(level<1||level>13){layout_valid=false;continue;}
    const int ds=bke::subdiv::grid_size_from_level(level);
    if(count!=ds*ds){layout_valid=false;continue;}
    if(present){hash(disps_hash,disp.disps,size_t(count)*sizeof(float[3]));disps_count+=count;}
   }
  }
  std::fprintf(out,",\"ccg_oracle_valid\":%s,\"ccg_normals_hash\":\"%llu\",\"ccg_normal_count\":%llu,\"retained_displacement_hash\":\"%llu\",\"retained_displacement_count\":%llu",
   layout_valid?"true":"false",(unsigned long long)normals_hash,(unsigned long long)normal_count,
   (unsigned long long)disps_hash,(unsigned long long)disps_count);
 }
 std::fprintf(out,",\"hidden_samples\":%llu,\"hr_mask_full_corners\":%d,\"multires_displacement_payload_bytes\":%llu,\"multires_mask_payload_bytes\":%llu,\"multires_hidden_logical_bytes\":%llu,",
   (unsigned long long)hidden_samples,full_mask_corners,(unsigned long long)displacement_payload,(unsigned long long)persistent_mask_payload,
   (unsigned long long)hidden_logical_bytes);
 std::fprintf(out,"\"face_sets_hash\":\"%llu\",\"layer_hash\":\"%llu\",\"protection_hash\":\"%llu\",\"base_color_hash\":\"%llu\",\"mask\":[",(unsigned long long)face_hash,(unsigned long long)layer_hash,(unsigned long long)protection_hash,(unsigned long long)base_color_hash);
 if(!ss.subdiv_ccg){const auto mask=*mesh.attributes().lookup_or_default<float>(".sculpt_mask",bke::AttrDomain::Point,0.f);for(int i=0;i<mesh.verts_num;i++){const float v=mask[i];hash(mask_hash,&v,sizeof(v));if(!summary)std::fprintf(out,"%s%.9g",i?",":"",v);}}
 if(ss.subdiv_ccg)for(int i=0;i<ss.subdiv_ccg->masks.size();i++){const float v=ss.subdiv_ccg->masks[i];hash(mask_hash,&v,sizeof(v));if(!summary)std::fprintf(out,"%s%.9g",i?",":"",v);}
 std::fprintf(out,"],\"sample_count\":%lld,\"colors_hash\":\"%llu\",\"positions_hash\":\"%llu\",\"mask_hash\":\"%llu\",\"nonuniform\":%s}\n",(long long)total,(unsigned long long)colors_hash,(unsigned long long)positions_hash,(unsigned long long)mask_hash,nonuniform?"true":"false");
 bool failed=std::ferror(out);int closed=std::fclose(out);return !failed&&!closed;
}
}
