/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <vector>
#include <memory>
#include <string>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include "BLI_bitmap.h"
#include "BLI_bit_span_ops.hh"
#include "BKE_customdata.hh"
#include "BKE_attribute.hh"
#include "BKE_mesh.hh"
#include "BKE_mesh_types.hh"
#include "BKE_sculpt_facesets_rc1.hh"
#include "BKE_subdiv_ccg.hh"
#include "BKE_multires_domain.hh"
#include "DNA_meshdata_types.h"
#include "DNA_object_types.h"
#include "MEM_guardedalloc.h"
namespace blender::bke::facesets_visibility_rc2 {
inline bool enabled()
{
  const char *v=std::getenv("BLENDER_FACESETS_VISIBILITY_RC2");
  return facesets_rc1::enabled() && v && std::strcmp(v,"1")==0;
}
inline const MultiresModifierData *modifier(const Object &ob)
{
  if (!ob.modifiers.is_single()) { return nullptr; }
  const auto *md=static_cast<const ModifierData *>(ob.modifiers.first);
  if (md->type!=eModifierType_Multires || !(md->mode&eModifierMode_Realtime) ||
      (md->mode&eModifierMode_DisableTemporary)) { return nullptr; }
  return reinterpret_cast<const MultiresModifierData *>(md);
}
inline bool layout(const Mesh &mesh,const MultiresModifierData &mmd)
{
  if (mmd.totlvl<1 || mmd.totlvl>8 || mesh.corners_num<=0) { return false; }
  const MDisps *grids=static_cast<const MDisps *>(CustomData_get_layer(&mesh.corner_data,CD_MDISPS));
  if (!grids || MEM_allocN_len(grids)<size_t(mesh.corners_num)*sizeof(MDisps)) {
    return false;
  }
  const int side=(1<<(mmd.totlvl-1))+1;
  const size_t bitmap_bytes=(size_t(side)*side+sizeof(BLI_bitmap)*8-1)/
                            (sizeof(BLI_bitmap)*8)*sizeof(BLI_bitmap);
  for (int c=0;c<mesh.corners_num;c++) {
    if (grids[c].level!=mmd.totlvl || grids[c].totdisp!=side*side ||
        (grids[c].hidden && MEM_allocN_len(grids[c].hidden)<bitmap_bytes)) {
      return false;
    }
  }
  return true;
}
/* L0 bridge uses the existing legacy point master, never creates a new
 * one inside an edit and never silently falls back when validation fails. */
inline bool legacy_l0_bridge_enabled()
{
  const char *value = std::getenv("BLENDER_MULTIRES_FACESETS_L0_MASTER_V18");
  return value && std::strcmp(value, "1") == 0 && !facesets_rc1::enabled();
}
inline bool legacy_l0_bridge_valid(const Object &object,
                                   const Mesh &mesh,
                                   const MultiresModifierData &mmd)
{
  return object.type == OB_MESH && !object.id.lib && !object.id.override_library &&
         !mesh.id.lib && !mesh.id.override_library && mesh.id.us == 1 && !mesh.key &&
         mmd.sculptlvl == 0 && mmd.totlvl >= 1 && mmd.totlvl <= 8 &&
         !(mmd.flags & eMultiresModifierFlag_UseSculptBaseMesh) &&
         !mmd.sculpt_displacement_enabled && !mmd.sculpt_shrinkwrap_enabled &&
         mmd.sculpt_face_set_level == mmd.totlvl &&
         mesh.attributes().contains(".sculpt_face_set") &&
         multires_layers::faceset_master_valid(mmd, mesh.corners_num) && layout(mesh,mmd);
}

/* Return true only if every valid source bit equals value. Padding is ignored. */
inline bool bitmap_all_value(const BLI_bitmap *bitmap, const int area, const bool value)
{
  const int word_bits = int(sizeof(BLI_bitmap) * 8);
  const int full_words = area / word_bits;
  const BLI_bitmap expected = value ? ~BLI_bitmap(0) : BLI_bitmap(0);
  for (int w = 0; w < full_words; ++w) {
    if (bitmap[w] != expected) { return false; }
  }
  for (int i = full_words * word_bits; i < area; ++i) {
    if (BLI_BITMAP_TEST_BOOL(bitmap, i) != value) { return false; }
  }
  return true;
}
/* Shared conservative retained protection for lower-level categorical edits.
 * A coarse footprint cannot distinguish fine protected samples. */
inline bool retained_grid_protected(const MDisps &disps,
                                    const GridPaintMask *mask,
                                    const int top)
{
  if (top < 1 || top > 8 || disps.level != top ||
      disps.totdisp != ((1 << (top - 1)) + 1) * ((1 << (top - 1)) + 1)) {
    return true;
  }
  if (disps.hidden) {
    if (!bitmap_all_value(disps.hidden, disps.totdisp, false)) { return true; }
  }
  if (mask) {
    if (!mask->data || mask->level < 1 || mask->level > unsigned(top)) { return true; }
    const int side = (1 << (mask->level - 1)) + 1;
    for (int i = 0; i < side * side; ++i) {
      if (!std::isfinite(mask->data[i]) || mask->data[i] != 0.0f) { return true; }
    }
  }
  return false;
}
/* Validate the source before ensure() can acquire writable storage.
 * Legacy exact and RC2 delta import share the same ordered grid layout. */
inline bool publication_input_valid(const Mesh &mesh,const MultiresModifierData &mmd,
                                    const SubdivCCG &ccg,bool allow_coarse)
{
  if (!layout(mesh,mmd) || ccg.level<1 || ccg.level>mmd.totlvl ||
      ccg.level!=mmd.sculptlvl || ccg.grids_num!=mesh.corners_num ||
      (!allow_coarse && ccg.level!=mmd.totlvl)) {
    return false;
  }
  const int low=(1<<(ccg.level-1))+1,high=(1<<(mmd.totlvl-1))+1;
  return ccg.grid_size==low && ccg.grid_area==low*low &&
         multires_domain::point_projection_stride(low,high)!=0 &&
         (ccg.grid_hidden.is_empty() ||
          (ccg.grid_hidden.size()==ccg.grids_num && ccg.grid_hidden.group_size()==ccg.grid_area));
}
/* Existing MDisps::hidden is serialized natively. No second Face Set ID master. */
inline bool ensure(Mesh &mesh,const MultiresModifierData &mmd)
{
  if (!layout(mesh,mmd)) { return false; }
  mesh.runtime->multires_master_writes.before_visibility_write();
  auto *grids=static_cast<MDisps *>(CustomData_get_layer_for_write(&mesh.corner_data,CD_MDISPS,mesh.corners_num));
  if (!grids) { return false; }
  const auto hidden=*mesh.attributes().lookup_or_default<bool>(".hide_poly",AttrDomain::Face,false);
  const auto faces=mesh.faces();
  for (const int f:faces.index_range()) {
    for (const int c:faces[f]) {
      if (grids[c].hidden) { continue; }
      grids[c].hidden=BLI_BITMAP_NEW(grids[c].totdisp,"Face Sets persistent HR visibility");
      if (hidden[f]) {
        for (int i=0;i<grids[c].totdisp;i++) { BLI_BITMAP_ENABLE(grids[c].hidden,i); }
      }
    }
  }
  return true;
}
inline bool project(const Mesh &mesh,const MultiresModifierData &mmd,SubdivCCG &ccg,
                    std::vector<unsigned char> *changed = nullptr)
{
  if (!layout(mesh,mmd) || ccg.grids_num!=mesh.corners_num) { return false; }
  const auto *grids=static_cast<const MDisps *>(CustomData_get_layer(&mesh.corner_data,CD_MDISPS));
  /* FACESETS_RC9_MIXED_HIDDEN_FIX_B: new corners may have implicit visibility.
   * A missing bitmap must not discard persistent visibility on all retained grids. */
  const auto coarse_hidden=*mesh.attributes().lookup_or_default<bool>(".hide_poly",AttrDomain::Face,false);
  const auto corner_faces=mesh.corner_to_face_map();
  const int high=(1<<(mmd.totlvl-1))+1,low=ccg.grid_size;
  const int stride=multires_domain::point_projection_stride(low,high);
  if (!stride) { return false; }
  const bool had_bits = !ccg.grid_hidden.is_empty();
  auto &bits=BKE_subdiv_ccg_grid_hidden_ensure(ccg);
  if (changed) { changed->assign(mesh.corners_num, !had_bits); }
  for (int c=0;c<mesh.corners_num;c++) {
    auto dst = bits[c];
    const auto *src = grids[c].hidden;
    /* At exact level a word scan is cheaper than testing each projected point.
     * At lower levels avoid scanning a large retained bitmap just to classify it. */
    const bool uniform_value = src ? BLI_BITMAP_TEST_BOOL(src, 0) :
                                     coarse_hidden[corner_faces[c]];
    if (!src || (stride == 1 && bitmap_all_value(src, grids[c].totdisp, uniform_value))) {
      const BoundedBitSpan current = dst;
      const bool differs = uniform_value ? blender::bits::any_bit_unset(current) :
                                          blender::bits::any_bit_set(current);
      if (differs) {
        dst.set_all(uniform_value);
        if (changed) { (*changed)[c] = 1; }
      }
      continue;
    }
    for (int y=0;y<low;y++) {
      for (int x=0;x<low;x++) {
        const bool value = BLI_BITMAP_TEST_BOOL(src,(y*stride)*high+x*stride);
        if (bool(dst[y*low+x]) != value) {
          dst[y*low+x].set(value);
          if (changed) { (*changed)[c] = 1; }
        }
      }
    }
  }
  return true;
}
/* Bulk update complete bitmap words, preserving unused tail bits exactly. */
inline void set_valid_bits(BLI_bitmap *bitmap, const int area, const bool value)
{
  const int word_bits = int(sizeof(BLI_bitmap) * 8);
  const int full_bits = area - area % word_bits;
  if (full_bits) {
    BLI_bitmap_set_all(bitmap, value, full_bits);
  }
  for (int i = full_bits; i < area; ++i) {
    BLI_BITMAP_SET(bitmap, i, value);
  }
}
inline bool change(Mesh &mesh,const MultiresModifierData &mmd,const int mode,
                   const int id,const bool show_all)
{
  /* Point IDs can be retained above the displacement level after Delete
   * Higher. Never index a differently sized or cell-domain master as
   * though it shared the MDisps point domain. Reject before allocating. */
  if (mmd.sculpt_face_set_level != mmd.totlvl ||
      !multires_layers::faceset_master_valid(mmd, mesh.corners_num) ||
      !layout(mesh,mmd) || (!show_all && (id <= 0 || mode < 0 || mode > 2))) {
    return false;
  }
  if (!ensure(mesh,mmd)) { return false; }
  mesh.runtime->multires_master_writes.before_visibility_write();
  auto *grids=static_cast<MDisps *>(CustomData_get_layer_for_write(&mesh.corner_data,CD_MDISPS,mesh.corners_num));
  for (int c=0;c<mesh.corners_num;c++) {
    const auto &ids=mmd.sculpt_face_set_grids[c];
    /* Whole-grid decisions require no per-point ID lookup or bitmap RMW.
     * Preserve the existing allocated bitmap and its Undo ownership. */
    if (show_all) {
      set_valid_bits(grids[c].hidden,grids[c].totdisp,false);
      continue;
    }
    if (!ids.ids) {
      const bool matches=ids.uniform_id==id;
      if (mode==0 || matches) {
        set_valid_bits(grids[c].hidden,grids[c].totdisp,mode==0 ? !matches : mode==2);
      }
      continue;
    }
    for (int i=0;i<grids[c].totdisp;i++) {
      const bool matches=ids.ids[i]==id;
      if (mode==0 || matches) {
        BLI_BITMAP_SET(grids[c].hidden,i,mode==0 ? !matches : mode==2);
      }
    }
  }
  return true;
}
inline bool any_hidden(const Mesh &mesh,const MultiresModifierData &mmd)
{
  if (!layout(mesh,mmd)) { return false; }
  const auto *grids=static_cast<const MDisps *>(CustomData_get_layer(&mesh.corner_data,CD_MDISPS));
  for (int c=0;c<mesh.corners_num;c++) {
    if (!grids[c].hidden) { continue; }
    if (!bitmap_all_value(grids[c].hidden, grids[c].totdisp, false)) { return true; }
  }
  return false;
}
inline int face_id(const Mesh &mesh,const MultiresModifierData &mmd,const int face)
{
  const auto &grid=mmd.sculpt_face_set_grids[mesh.faces()[face].start()];
  return grid.ids?grid.ids[0]:grid.uniform_id;
}
inline bool project_faces(Mesh &mesh,const MultiresModifierData &mmd)
{
  if (!layout(mesh,mmd)) { return false; }
  const auto *grids=static_cast<const MDisps *>(CustomData_get_layer(&mesh.corner_data,CD_MDISPS));

  mesh.runtime->multires_master_writes.before_visibility_write();
  auto hidden=mesh.attributes_for_write().lookup_or_add_for_write_span<bool>(".hide_poly",AttrDomain::Face);
  for (const int f:mesh.faces().index_range()) {
    const auto *bitmap=grids[mesh.faces()[f].start()].hidden;
    if (bitmap) { hidden.span[f]=BLI_BITMAP_TEST_BOOL(bitmap,0); }
  }
  hidden.finish();
  mesh_hide_face_flush(mesh);
  return true;
}
/* Import only cells whose native visibility changed. Unaffected fine bits
 * survive an edit made at a lower level. mode: 0=delta, 1=show all, 2=hide all, 3=invert. */
/* Exact top-level legacy import. Keep implicit visible corners sparse.
 * Do not change the RC2 snapshot/ensure contract or lower-level delta rules. */
inline bool import_legacy_exact(Mesh &mesh,const MultiresModifierData &mmd,const SubdivCCG &ccg)
{
  if (!layout(mesh,mmd) || ccg.level!=mmd.totlvl || ccg.grids_num!=mesh.corners_num ||
      ccg.grid_size!=((1<<(mmd.totlvl-1))+1) || ccg.grid_area!=ccg.grid_size*ccg.grid_size ||
      (!ccg.grid_hidden.is_empty() &&
       (ccg.grid_hidden.size()!=ccg.grids_num || ccg.grid_hidden.group_size()!=ccg.grid_area))) {
    return false;
  }
  mesh.runtime->multires_master_writes.before_visibility_write();
  auto *grids=static_cast<MDisps *>(CustomData_get_layer_for_write(
      &mesh.corner_data,CD_MDISPS,mesh.corners_num));
  if (!grids) { return false; }
  const auto coarse=*mesh.attributes().lookup_or_default<bool>(".hide_poly",AttrDomain::Face,false);
  const auto corner_faces=mesh.corner_to_face_map();
  for (int c=0;c<mesh.corners_num;c++) {
    const BoundedBitSpan live = ccg.grid_hidden.is_empty() ? BoundedBitSpan() :
                                                            ccg.grid_hidden[c];
    const bool any = !live.is_empty() && bits::any_bit_set(live);
    if (!any && !coarse[corner_faces[c]]) {
      MEM_SAFE_DELETE(grids[c].hidden);
      continue;
    }
    if (!grids[c].hidden) {
      grids[c].hidden=BLI_BITMAP_NEW(ccg.grid_area,"Legacy HR visibility");
    }
    /* Preserve exact import even when PBVH tags are incomplete. Uniform
     * live grids need only word-level comparison and tail-safe bulk writes. */
    if (!any || !bits::any_bit_unset(live)) {
      if (!bitmap_all_value(grids[c].hidden, ccg.grid_area, any)) {
        set_valid_bits(grids[c].hidden, ccg.grid_area, any);
      }
      continue;
    }
    for (int i=0;i<ccg.grid_area;i++) {
      const bool value=bool(live[i]);
      if (BLI_BITMAP_TEST_BOOL(grids[c].hidden,i)!=value) {
        BLI_BITMAP_SET(grids[c].hidden,i,value);
      }
    }
  }
  return true;
}

inline bool import_native(Mesh &mesh,const MultiresModifierData &mmd,const SubdivCCG *ccg,
                          const int mode)
{
  if (mode<0 || mode>3 ||
      (mode==0 && ccg && !publication_input_valid(mesh,mmd,*ccg,true))) {
    return false;
  }
  if (!ensure(mesh,mmd)) { return false; }
  mesh.runtime->multires_master_writes.before_visibility_write();
  auto *grids=static_cast<MDisps *>(CustomData_get_layer_for_write(&mesh.corner_data,CD_MDISPS,mesh.corners_num));
  if (!grids) { return false; }
  if (mode!=0) {
    for (int c=0;c<mesh.corners_num;c++) {
      if (mode==1 || mode==2) {
        set_valid_bits(grids[c].hidden,grids[c].totdisp,mode==2);
        continue;
      }
      for (int i=0;i<grids[c].totdisp;i++) {
        const bool value=mode==3 && !BLI_BITMAP_TEST_BOOL(grids[c].hidden,i);
        BLI_BITMAP_SET(grids[c].hidden,i,value);
      }
    }
    return true;
  }
  if (!ccg) {
    const auto hidden=*mesh.attributes().lookup_or_default<bool>(".hide_poly",AttrDomain::Face,false);
    for (const int f:mesh.faces().index_range()) {
      const int first=mesh.faces()[f].start();
      if (BLI_BITMAP_TEST_BOOL(grids[first].hidden,0)==hidden[f]) { continue; }
      for (const int c:mesh.faces()[f]) {
        for (int i=0;i<grids[c].totdisp;i++) { BLI_BITMAP_SET(grids[c].hidden,i,hidden[f]); }
      }
    }
    return true;
  }
  const int high=(1<<(mmd.totlvl-1))+1,low=ccg->grid_size;
  const int stride=multires_domain::point_projection_stride(low,high);
  if (ccg->grids_num!=mesh.corners_num || !stride) { return false; }
  std::vector<unsigned char> old(low*low);
  for (int c=0;c<mesh.corners_num;c++) {
    for (int y=0;y<low;y++) {
      for (int x=0;x<low;x++) { old[y*low+x]=BLI_BITMAP_TEST_BOOL(grids[c].hidden,y*stride*high+x*stride); }
    }
    /* If no projected sample changed, the retained fine visibility must
     * remain untouched. This also avoids a full high-resolution scan for
     * unaffected grids when publishing a coarse edit. */
    bool differs = false;
    for (int i=0;i<low*low;i++) {
      const bool value = !ccg->grid_hidden.is_empty() && ccg->grid_hidden[c][i];
      if (value != bool(old[i])) { differs = true; break; }
    }
    if (!differs) { continue; }
    for (int y=0;y<high;y++) {
      const int ly=(y+(stride-1)/2)/stride;
      for (int x=0;x<high;x++) {
        const int lx=(x+(stride-1)/2)/stride,index=ly*low+lx;
        const bool value=!ccg->grid_hidden.is_empty() && ccg->grid_hidden[c][index];
        if (value!=bool(old[index])) { BLI_BITMAP_SET(grids[c].hidden,y*high+x,value); }
      }
    }
  }
  return true;
}
struct Snapshot {
  std::vector<BLI_bitmap *> saved;
  std::vector<int> corners;
  std::string modifier_name;
  int level=0,area=0,corner_count=0;
  bool sparse=false;
  ~Snapshot() { for (auto *p:saved) { MEM_SAFE_DELETE(p); } }
  bool prepare(Mesh &mesh,const MultiresModifierData &mmd,
               const int mode=-1,const int id=0)
  {
    if (!ensure(mesh,mmd)) { return false; }
    modifier_name=mmd.modifier.name;level=mmd.totlvl;area=((1<<(level-1))+1)*((1<<(level-1))+1);
    corner_count=mesh.corners_num;
    const auto *grids=static_cast<const MDisps *>(CustomData_get_layer(&mesh.corner_data,CD_MDISPS));
    const char *flag=std::getenv("BLENDER_MULTIRES_FACESETS_VISIBILITY_UNDO_T09");
    /* Only active-only operations have a stable exclusion rule independent
     * of live visibility, Toggle state and coarse projection. Mixed grids
     * remain conservative candidates. Keep the existing full path otherwise. */
    sparse=flag && std::strcmp(flag,"1")==0 && (mode==1 || mode==2) && id>0 &&
           mmd.sculpt_face_set_level==mmd.totlvl &&
           multires_layers::faceset_master_valid(mmd,mesh.corners_num);
    if (sparse) {
      for (int c=0;c<corner_count;c++) {
        const auto &ids=mmd.sculpt_face_set_grids[c];
        if (ids.ids || ids.uniform_id==id) { corners.push_back(c); }
      }
      /* An empty candidate set retains the previous full snapshot semantics. */
      if (corners.empty()) { sparse=false; }
    }
    if (sparse) {
      saved.reserve(corners.size());
      for (const int c:corners) { saved.push_back(MEM_dupalloc(grids[c].hidden)); }
    }
    else {
      saved.reserve(corner_count);
      for (int c=0;c<corner_count;c++) { saved.push_back(MEM_dupalloc(grids[c].hidden)); }
    }
    return true;
  }
  bool valid(const Mesh &mesh,const MultiresModifierData &mmd) const
  {
    if (modifier_name!=mmd.modifier.name || level!=mmd.totlvl ||
        corner_count!=mesh.corners_num || !layout(mesh,mmd)) { return false; }
    if (!sparse) { return corners.empty() && int(saved.size())==corner_count; }
    if (saved.size()!=corners.size() || corners.empty()) { return false; }
    int previous=-1;
    for (const int c:corners) {
      if (c<=previous || c>=corner_count) { return false; }
      previous=c;
    }
    return true;
  }
  bool exchange(Mesh &mesh,const MultiresModifierData &mmd)
  {
    if (!valid(mesh,mmd)) { return false; }
    mesh.runtime->multires_master_writes.before_visibility_write();
    auto *grids=static_cast<MDisps *>(CustomData_get_layer_for_write(&mesh.corner_data,CD_MDISPS,mesh.corners_num));
    for (size_t i=0;i<saved.size();i++) {
      const int c=sparse ? corners[i] : int(i);
      std::swap(saved[i],grids[c].hidden);
    }
    return true;
  }
  size_t memory_bytes() const { return sizeof(*this)+modifier_name.capacity()+corners.capacity()*sizeof(int)+saved.capacity()*sizeof(BLI_bitmap *)+saved.size()*((area+7)/8+sizeof(BLI_bitmap)); }
};
}
