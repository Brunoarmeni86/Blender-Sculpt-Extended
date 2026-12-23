/* SPDX-FileCopyrightText: 2005 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup modifiers
 */

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include "BLI_time.h"
#include <cmath>
#include <atomic>
#include <string>
#include <new>
#include <memory>
#include <algorithm>
#include <vector>

#include "MEM_guardedalloc.h"

#include "BLI_listbase.h"
#include "BLI_color.hh"
#include "BLI_task.hh"
#include "BLI_utildefines.h"
#include "BLI_memory_utils.hh"

#include "BLO_read_write.hh"

#include "BLT_translation.hh"

#include "DNA_mesh_types.h"
#include "DNA_object_types.h"
#include "DNA_scene_types.h"
#include "DNA_screen_types.h"
#include "DNA_texture_types.h"

#include "BKE_context.hh"
#include "BKE_global.hh"
#include <cstring>
#include <limits>
#include "MOD_util.hh"
#include "BKE_customdata.hh"
#include "BKE_attribute.hh"
#include "BKE_mesh.hh"
#include "BKE_lib_id.hh"
#include "BKE_modifier.hh"
#include "BKE_multires.hh"
#include "BKE_sculpt_cold_start_profile.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BKE_multires_sparse_owned_exchange.hh"
#include "BKE_multires_carry_transfer_stable01.hh"
#include <fstream>
#include <unordered_set>
#include "BKE_multires_transaction.hh"
#include "BKE_multires_reader_census_stable01.hh"
#include "BKE_subdiv_eval.hh"
#include "BKE_multires_layer_smooth_reference.hh"
#include "BKE_paint.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_ccg.hh"
#include "BKE_subdiv_deform.hh"
#include "BKE_subdiv_mesh.hh"
#include "BKE_subdiv_foreach.hh"
#include "BKE_texture.h"

#include "UI_interface.hh"
#include "UI_interface_layout.hh"
#include "UI_resources.hh"

#include "RNA_access.hh"
#include "RNA_prototypes.hh"

#include "WM_types.hh" /* For subdivide operator UI. */

#include "DEG_depsgraph_build.hh"
#include "DEG_depsgraph_query.hh"

#include "MOD_ui_common.hh"

namespace blender {

struct MultiresRuntimeData {
  /* Cached subdivision surface descriptor, with topology and settings. */
  bke::subdiv::Subdiv *subdiv;
  /* S02-C: one topology-only entry, never a dense CCG or numeric evaluator. */
  bke::subdiv::Subdiv *retained_cpu_topology;
};

static void init_data(ModifierData *md)
{
  MultiresModifierData *mmd = reinterpret_cast<MultiresModifierData *>(md);
  INIT_DEFAULT_STRUCT_AFTER(mmd, modifier);

  /* Open subdivision panels by default. */
  md->ui_expand_flag = UI_PANEL_DATA_EXPAND_ROOT | UI_SUBPANEL_DATA_EXPAND_1;
}

/* Count owned allocations on the completed destination, not process RSS
 * (other Copy-on-Eval operations can run concurrently). Descriptor bytes
 * are separate from sample payloads. Allocator lengths exclude allocator
 * metadata and do not imply physical residency. Diagnostic only. */
static void trace_modifier_payload_copy(const MultiresModifierData &dst,
                                        const int flag,
                                        const double elapsed_ms)
{
  const auto bytes = [](const void *p) -> uint64_t {
    return p ? uint64_t(MEM_allocN_len(p)) : 0;
  };
  uint64_t descriptors=bytes(dst.sculpt_corner_ids), layer_base=0, layer_disp=0,
           layer_hidden=0, color=0, facesets=0;
  for (const MultiresSculptLayer &layer : dst.sculpt_layers) {
    descriptors+=bytes(&layer)+bytes(layer.disps);
    layer_base+=bytes(layer.base_deltas);
    if (layer.disps) {
      for (int i=0;i<layer.grids_num;++i) {
        layer_disp+=bytes(layer.disps[i].disps);
        layer_hidden+=bytes(layer.disps[i].hidden);
      }
    }
  }
  const auto add_colors = [&](const MultiresColorGrid *grids,const int n) {
    descriptors+=bytes(grids);
    if (grids) {
      for (int i=0;i<n;++i) {
        color+=bytes(grids[i].colors);
      }
    }
  };
  add_colors(dst.sculpt_color_grids,dst.sculpt_color_grids_num);
  for (const MultiresColorAttribute &attribute : dst.sculpt_color_attributes) {
    descriptors+=bytes(&attribute);
    add_colors(attribute.grids,attribute.grids_num);
  }
  descriptors+=bytes(dst.sculpt_face_set_grids);
  if (dst.sculpt_face_set_grids) {
    for (int i=0;i<dst.sculpt_face_set_grids_num;++i) {
      facesets+=bytes(dst.sculpt_face_set_grids[i].ids);
    }
  }
  std::printf("[AUDIT14_MODIFIER_COPY] coe=%d descriptors=%llu layer_base=%llu "
              "layer_disp=%llu layer_hidden=%llu color=%llu facesets=%llu ms=%.6f authority=0\n",
              int(bool(flag & LIB_ID_COPY_SET_COPIED_ON_WRITE)),
              static_cast<unsigned long long>(descriptors),
              static_cast<unsigned long long>(layer_base),
              static_cast<unsigned long long>(layer_disp),
              static_cast<unsigned long long>(layer_hidden),
              static_cast<unsigned long long>(color),
              static_cast<unsigned long long>(facesets),elapsed_ms);
  std::fflush(stdout);
}

/* M04: independent, observational inventory. Counts descriptor-referenced
 * allocation lengths, not unique process residency or allocator overhead. */
static bool memory_audit_m04_enabled()
{
  static const bool enabled = [] {
    const char *value = std::getenv("BLENDER_MULTIRES_MEMORY_AUDIT_M04");
    return value && std::strcmp(value, "1") == 0;
  }();
  return enabled;
}

static void memory_audit_m04(const MultiresModifierData &mmd,
                             const char *event,
                             const int copy_flag)
{
  const auto bytes = [](const void *p) -> uint64_t {
    return p ? uint64_t(MEM_allocN_len(p)) : 0;
  };
  uint64_t total = 0;
  int index = 0;
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    const uint64_t directory = bytes(layer.disps);
    uint64_t high = 0, hidden = 0;
    int pages = 0;
    if (layer.disps && layer.grids_num > 0 &&
        size_t(layer.grids_num) <= directory / sizeof(MDisps))
    {
      for (int i = 0; i < layer.grids_num; ++i) {
        high += bytes(layer.disps[i].disps);
        hidden += bytes(layer.disps[i].hidden);
        pages += layer.disps[i].disps != nullptr;
      }
    }
    const uint64_t base = bytes(layer.base_deltas);
    const uint64_t residual = bytes(layer.residual_stage);
    const uint64_t axis = bytes(layer.axis_stage);
    total += bytes(&layer) + directory + high + hidden + base + residual + axis;
    std::printf("[M04_LAYER] event=%s owner=%p index=%d uid=%d visible=%d level=%d "
                "pages=%d descriptor=%llu directory=%llu high=%llu hidden=%llu "
                "base=%llu residual=%llu axis=%llu\n",
                event, static_cast<const void *>(&mmd), index++, layer.sculpt_uid,
                int(bool(layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE)), layer.level, pages,
                (unsigned long long)bytes(&layer), (unsigned long long)directory,
                (unsigned long long)high, (unsigned long long)hidden,
                (unsigned long long)base, (unsigned long long)residual,
                (unsigned long long)axis);
  }
  std::printf("[M04_OWNER] event=%s owner=%p flags=%d layers=%d bytes=%llu time=%.9f\n",
              event, static_cast<const void *>(&mmd), copy_flag, index,
              (unsigned long long)total, BLI_time_now_seconds());
  std::fflush(stdout);
}

static void copy_data(const ModifierData *md_src, ModifierData *md_dst, const int flag)
{
  const auto fixture_read = bke::subdiv::displacement_lock_multires_fixture_read();
  blender::bke::sculpt_cold_v01::Scope cold_trace("multires.copy_modifier_payload", md_src);
  const bool trace_copy=bke::multires_journal::native_lifetime_probe_enabled();
  const double copy_start=trace_copy?BLI_time_now_seconds():0.0;
  const MultiresModifierData *src = reinterpret_cast<const MultiresModifierData *>(md_src);
  MultiresModifierData *dst = reinterpret_cast<MultiresModifierData *>(md_dst);
  static const bool reuse_high = [] {
    const char *value = std::getenv("BLENDER_MULTIRES_HIGH_REUSE_EXCLUSIVE_H02");
    return value && std::strcmp(value, "1") == 0;
  }();
  static const bool share_managed_high = [] {
    const char *value = std::getenv("BLENDER_MULTIRES_HIGH_SHARE_FINAL_A");
    return value && std::strcmp(value, "1") == 0;
  }();
  const bool evaluated_copy = bool(flag & LIB_ID_COPY_SET_COPIED_ON_WRITE);
  bke::multires_layers::copy_after_generic(
      *dst, *src, reuse_high && evaluated_copy, [&]() {
        BKE_modifier_copydata_generic(md_src, md_dst, flag);
      }, share_managed_high && evaluated_copy);
  /* HIGH-COW01 H02: measure actual High duplication on evaluated copies.
   * Observation only: no pointer aliasing, ownership change or allocation. */
  static const bool high_copy_probe = [] {
    const char *value = std::getenv("BLENDER_MULTIRES_HIGH_COPY_PROBE_H01");
    return value && std::strcmp(value, "1") == 0;
  }();
  if (high_copy_probe) {
    uint64_t bytes = 0, pages = 0;
    for (const MultiresSculptLayer &layer : dst->sculpt_layers) {
      if (!layer.disps || layer.grids_num <= 0 ||
          size_t(layer.grids_num) > MEM_allocN_len(layer.disps) / sizeof(MDisps)) {
        continue;
      }
      for (int i = 0; i < layer.grids_num; ++i) {
        if (layer.disps[i].disps) {
          bytes += MEM_allocN_len(layer.disps[i].disps);
          ++pages;
        }
      }
    }
    std::printf("[HIGH_COW01_COPY] coe=%d source=%p destination=%p pages=%llu bytes=%llu time=%.9f\n",
                int(bool(flag & LIB_ID_COPY_SET_COPIED_ON_WRITE)),
                static_cast<const void *>(src), static_cast<const void *>(dst),
                static_cast<unsigned long long>(pages),
                static_cast<unsigned long long>(bytes), BLI_time_now_seconds());
    std::fflush(stdout);
  }
  if (memory_audit_m04_enabled()) {
    memory_audit_m04(*dst, "COPY", flag);
  }
  if (trace_copy) {
    trace_modifier_payload_copy(*dst,flag,(BLI_time_now_seconds()-copy_start)*1000.0);
  }
}

static void free_runtime_data(void *runtime_data_v)
{
  if (runtime_data_v == nullptr) {
    return;
  }
  MultiresRuntimeData *runtime_data = static_cast<MultiresRuntimeData *>(runtime_data_v);
  if (runtime_data->subdiv != nullptr) {
    bke::subdiv::free(runtime_data->subdiv);
  }
  if (runtime_data->retained_cpu_topology) {
    bke::subdiv::free(runtime_data->retained_cpu_topology);
  }
  MEM_delete(runtime_data);
}

static void free_data(ModifierData *md)
{
  MultiresModifierData *mmd = reinterpret_cast<MultiresModifierData *>(md);
  /* Runtime Subdiv bindings may borrow the modifier's layer descriptors.
   * Retire the runtime-owned readers before freeing their payload owners.
   * This is not a barrier for separately owned evaluated CCGs. */
  void *runtime = mmd->modifier.runtime;
  mmd->modifier.runtime = nullptr;
  free_runtime_data(runtime);
  if (memory_audit_m04_enabled()) {
    memory_audit_m04(*mmd, "FREE_BEFORE", 0);
  }
  bke::multires_layers::clear(*mmd);
}


static bool depends_on_time(Scene * /*scene*/, ModifierData *md)
{
  MultiresModifierData *mmd = reinterpret_cast<MultiresModifierData *>(md);
  return mmd->sculpt_displacement_texture != nullptr &&
         BKE_texture_dependsOnTime(mmd->sculpt_displacement_texture);
}

static void foreach_ID_link(ModifierData *md, Object *ob, IDWalkFunc walk, void *user_data)
{
  MultiresModifierData *mmd = reinterpret_cast<MultiresModifierData *>(md);
  walk(user_data,
       ob,
       reinterpret_cast<ID **>(&mmd->sculpt_displacement_texture),
       IDWALK_CB_USER);
  walk(user_data, ob, reinterpret_cast<ID **>(&mmd->sculpt_shrinkwrap_target), IDWALK_CB_NOP);
  walk(user_data, ob, reinterpret_cast<ID **>(&mmd->sculpt_shrinkwrap_aux_target), IDWALK_CB_NOP);
  walk(user_data, ob, reinterpret_cast<ID **>(&mmd->sculpt_displacement_map_object),
       IDWALK_CB_NOP);
}

static void required_data_mask(ModifierData *md, CustomData_MeshMasks *r_masks)
{
  const auto *mmd = reinterpret_cast<const MultiresModifierData *>(md);
  if (mmd->sculpt_shrinkwrap_vgroup[0]) {
    r_masks->vmask |= CD_MASK_MDEFORMVERT;
  }
}

static void foreach_tex_link(ModifierData *md, Object *ob, TexWalkFunc walk, void *user_data)
{
  PointerRNA ptr = RNA_pointer_create_discrete(&ob->id, RNA_Modifier, md);
  PropertyRNA *prop = RNA_struct_find_property(&ptr, "sculpt_displacement_texture");
  walk(user_data, ob, md, &ptr, prop);
}

static void update_depsgraph(ModifierData *md, const ModifierUpdateDepsgraphContext *ctx)
{
  MultiresModifierData *mmd = reinterpret_cast<MultiresModifierData *>(md);
  if (mmd->sculpt_displacement_map_object && mmd->sculpt_displacement_mapping == 3) {
    MOD_depsgraph_update_object_bone_relation(ctx->node, mmd->sculpt_displacement_map_object,
        mmd->sculpt_displacement_map_bone, "Multires Texture Coordinates");
  }
  if (ELEM(mmd->sculpt_displacement_mapping, 2, 3)) {
    DEG_add_depends_on_transform_relation(ctx->node, "Multires Texture Coordinates");
  }
  if (mmd->sculpt_displacement_texture != nullptr) {
    DEG_add_generic_id_relation(
        ctx->node, &mmd->sculpt_displacement_texture->id, "Multires Texture Displacement");
  }
  for (Object *target : {mmd->sculpt_shrinkwrap_target, mmd->sculpt_shrinkwrap_aux_target}) {
    if (target && target != ctx->object) {
      DEG_add_object_relation(ctx->node, target, DEG_OB_COMP_TRANSFORM, "Multires Shrinkwrap");
      DEG_add_object_relation(ctx->node, target, DEG_OB_COMP_GEOMETRY, "Multires Shrinkwrap");
      if (mmd->sculpt_shrinkwrap_method == MOD_SHRINKWRAP_TARGET_PROJECT) {
        DEG_add_special_eval_flag(ctx->node, &target->id, DAG_EVAL_NEED_SHRINKWRAP_BOUNDARY);
      }
    }
  }
  DEG_add_depends_on_transform_relation(ctx->node, "Multires Shrinkwrap");
}

/* Q07E3d disposable native IO witness. No ordinary load/save mutation:
 * only a background process explicitly opted in by the dedicated runner,
 * and only its exact marker modifier and marker layer. Never enabled in
 * the geometry campaign. This staging does not participate in evaluation. */
static bool q09_fixture_name(const MultiresModifierData &mmd)
{
  return std::strcmp(mmd.modifier.name, "RC2_Q09_CORRECTED_FIXTURE") == 0;
}

static bool residual_io_marker(const MultiresModifierData &mmd)
{
  const char *mode = std::getenv("BSE_RC2_RESIDUAL_IO");
  return G.background && mode && mode[0] &&
         (std::strcmp(mmd.modifier.name, "RC2_RESIDUAL_IO_FIXTURE") == 0 ||
          q09_fixture_name(mmd));
}

/* Q09 pilot is restricted to the disposable background fixture, with
 * an explicit process opt-in. It is not a production feature flag. */
static bool q09_corrected_fixture(const MultiresModifierData &mmd)
{
  const char *value = std::getenv("BSE_RC2_CORRECTED_EVAL");
  return G.background && value && std::strcmp(value, "1") == 0 && q09_fixture_name(mmd);
}

/* Original decoded modifier storage, before evaluated readers exist.
 * Only materialize a previously implicit page; never replace/free an
 * existing file-reader allocation here. This is a one-shot synthetic
 * native master transaction, NOT a sculpt stroke or live Undo. */
static void q09_seed_master(MultiresModifierData &mmd)
{
  if (!q09_corrected_fixture(mmd)) return;
  const char *phase = std::getenv("BSE_RC2_IO_PHASE");
  if (!phase || std::strcmp(phase, "q09_seed") != 0 ||
      bke::multires_layers::correction_stage_present(mmd) ||
      mmd.totlvl < 3 || mmd.totlvl > 9 || mmd.sculptlvl != mmd.totlvl) return;
  MultiresSculptLayer *target = nullptr;
  for (auto &entry : mmd.sculpt_layers) {
    if (std::strcmp(entry.name, "RC2_RESIDUAL_IO_LAYER") != 0) continue;
    if (target) return;
    target = &entry;
  }
  if (!target || target->sculpt_uid <= 0 ||
      !bke::multires_layers::is_effective(*target) ||
      target->level != mmd.totlvl || !target->disps || target->grids_num <= 0 ||
      !mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num != target->grids_num ||
      MEM_allocN_len(mmd.sculpt_corner_ids) < size_t(target->grids_num) * sizeof(int) ||
      MEM_allocN_len(target->disps) < size_t(target->grids_num) * sizeof(MDisps)) return;
  const int side = bke::subdiv::grid_size_from_level(mmd.totlvl);
  const int area = side * side;
  if (int64_t(target->grids_num) * area > 131072) return;
  int g = -1;
  for (int i = 0; i < target->grids_num; ++i) {
    const auto &page = target->disps[i];
    if (!page.disps && !page.hidden && page.level == target->level && page.totdisp == area) {
      g = i;
      break;
    }
  }
  if (g < 0 || mmd.sculpt_corner_ids[g] <= 0) return;
  const int corner = mmd.sculpt_corner_ids[g];
  for (int i = 0; i < target->grids_num; ++i)
    if (i != g && mmd.sculpt_corner_ids[i] == corner) return;
  using Grid = float[3];
  struct PageRelease { void operator()(Grid *p) const noexcept { MEM_delete(p); } };
  struct AxisRelease {
    void operator()(MultiresLayerAxisStage *p) const noexcept { MEM_delete(p); }
  };
  struct LowRelease {
    void operator()(MultiresLayerResidualStage *p) const noexcept { MEM_delete(p); }
  };
  using namespace bke::multires_transaction;
  using PageSwap = SparseOwnedExchange<Grid, PageRelease>;
  using AxisSwap = SparseOwnedExchange<MultiresLayerAxisStage, AxisRelease>;
  using LowSwap = SparseOwnedExchange<MultiresLayerResidualStage, LowRelease>;
  Plan budget(1024 * 1024);
  if (!budget.reserve(area, sizeof(Grid)) ||
      !budget.reserve(1, sizeof(MultiresLayerAxisStage)) ||
      !budget.reserve(1, sizeof(MultiresLayerResidualStage))) return;
  PageSwap::Pointer page(MEM_new_array_zeroed<Grid>(area, "Q09 original master page"));
  AxisSwap::Pointer axis(MEM_new_array<MultiresLayerAxisStage>(1, "Q09 original Axis"));
  LowSwap::Pointer low(MEM_new_array<MultiresLayerResidualStage>(1, "Q09 original Low"));
  if (!page || !axis || !low) return;
  /* Distinct interior samples make Axis and Low independently observable. */
  page.get()[side + 1][2] = 0x1p-5f;
  axis.get()[0] = {};
  axis.get()[0].corner_id = corner;
  axis.get()[0].sample = side + 1;
  std::memcpy(axis.get()[0].high, page.get()[side+1], sizeof(float[3]));
  axis.get()[0].tangent_z = 0x1p-6f;
  low.get()[0] = {};
  low.get()[0].corner_id = corner;
  low.get()[0].sample = side + 2;
  std::memcpy(low.get()[0].high, page.get()[side+2], sizeof(float[3]));
  low.get()[0].low[2] = 0x1p-7f;
  PageSwap pages;
  AxisSwap axes;
  LowSwap lows;
  if (!pages.add(uint64_t(corner), target->disps[g].disps, page) ||
      !axes.add(target->axis_stage, axis) || !lows.add(target->residual_stage, low) ||
      !pages.seal() || !axes.seal() || !lows.seal() ||
      !budget.seal(pages.ready() && axes.ready() && lows.ready())) return;
  /* No live evaluator exists at this read callback. No old allocation is
   * retired: all three previous slots are null. No allocations or callbacks
   * between the first pointer store and publication of both counts. */
  bke::multires_layers::payload_index_invalidate(target);
  bke::multires_layers::weight_hot_delta_cache_invalidate(target);
  pages.exchange_unchecked();
  axes.exchange_unchecked();
  lows.exchange_unchecked();
  target->axis_stage_num = target->residual_stage_num = 1;
  budget.mark_published();
  pages.release_binding();
  axes.release_binding();
  lows.release_binding();
  std::printf("[RC2_Q09_MASTER] result=COMMITTED pages=1 axis=1 low=1 corner=%d "
              "uid=%d level=%d high_sample=%d low_sample=%d live_readers=0 scope=FILE_LOAD\n",
              corner, target->sculpt_uid, target->level, side+1, side+2);
  std::fflush(stdout);
}

/* SYM01 native qualification: explicit disposable L3 symmetric cage.
 * Seed every active High page (including the reciprocal destination).
 * Do not change the original Q09 fixture or seed during memfile loading. */
static void sym01_seed_master(MultiresModifierData &mmd)
{
  const char *seed=std::getenv("BSE_SYM01_CORRECTED_SEED");
  const char *fixture=std::getenv("T1539_AUDIT11_FIXTURE");
  const bool high_only = seed && std::strcmp(seed,"HIGH_ONLY")==0;
  if (!q09_corrected_fixture(mmd) || !seed || (std::strcmp(seed,"1")!=0 && !high_only) ||
      !fixture || std::strcmp(fixture,"1")!=0 ||
      mmd.totlvl!=3 || mmd.sculptlvl!=3 || mmd.sculpt_layers.count()!=2 ||
      bke::multires_layers::correction_stage_present(mmd) ||
      !mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num!=40 ||
      MEM_allocN_len(mmd.sculpt_corner_ids)<40*sizeof(int)) return;
  auto *layer=bke::multires_layers::active(mmd);
  if (!layer || std::strcmp(layer->name,"SYM01_ACTIVE")!=0 ||
      !bke::multires_layers::is_effective(*layer)) return;
  MultiresSculptLayer *other=nullptr;
  for (auto &entry : mmd.sculpt_layers) {
    if (&entry!=layer) other=&entry;
  }
  if (!other || std::strcmp(other->name,"SYM01_OTHER")!=0 ||
      !bke::multires_layers::is_effective(*other)) return;
  const int side=bke::subdiv::grid_size_from_level(3), area=side*side;
  std::unordered_set<int> ids;
  for (int g=0;g<40;++g)
    if (mmd.sculpt_corner_ids[g]<=0 || !ids.insert(mmd.sculpt_corner_ids[g]).second)
      return;
  for (const auto *entry : {layer,other}) {
    if (entry->sculpt_uid<=0 || entry->level!=3 || entry->base_deltas ||
        entry->base_verts_num || !entry->disps || entry->grids_num!=40 ||
        MEM_allocN_len(entry->disps)<40*sizeof(MDisps)) return;
    for (int g=0;g<40;++g) {
      const auto &p=entry->disps[g];
      if (p.disps || p.hidden || p.level!=3 || p.totdisp!=area) return;
    }
  }
  using Grid=float[3];
  struct PageRelease { void operator()(Grid *p) const noexcept { if (p) MEM_delete(p); } };
  struct AxisRelease { void operator()(MultiresLayerAxisStage *p) const noexcept { if (p) MEM_delete(p); } };
  struct LowRelease { void operator()(MultiresLayerResidualStage *p) const noexcept { if (p) MEM_delete(p); } };
  using namespace bke::multires_transaction;
  using PageSwap=SparseOwnedExchange<Grid,PageRelease>;
  using AxisSwap=SparseOwnedExchange<MultiresLayerAxisStage,AxisRelease>;
  using LowSwap=SparseOwnedExchange<MultiresLayerResidualStage,LowRelease>;
  PageSwap pages;
  AxisSwap axes;
  LowSwap lows;
  AxisSwap::Pointer axis(MEM_new_array<MultiresLayerAxisStage>(1,"SYM01 seed Axis"));
  LowSwap::Pointer low(MEM_new_array<MultiresLayerResidualStage>(1,"SYM01 seed Low"));
  if (!axis || !low) return;
  axis.get()[0]={};
  low.get()[0]={};
  axis.get()[0].corner_id=low.get()[0].corner_id=mmd.sculpt_corner_ids[0];
  axis.get()[0].sample=side+1;
  low.get()[0].sample=side+2;
  axis.get()[0].tangent_z=0x1p-10f;
  low.get()[0].low[2]=0x1p-12f;
  /* Face zero is the negative-X cap of the runner's symmetric quad box.
   * Nonzero retained layer on the same grid tests a nonvacuous other lane. */
  const char *extra_mode=std::getenv("BSE_SYM01_SUPPORT_EXTRA");
  const bool sparse=!high_only && extra_mode && std::strcmp(extra_mode,"SPARSE")==0;
  for (int g=0;g<40;++g) {
    if (sparse && g!=0) continue;
    PageSwap::Pointer page(MEM_new_array_zeroed<Grid>(area,"SYM01 seed active High"));
    if (!page) return;
    if (g==0) {
      page.get()[side+1][2]=0x1p-6f;
      std::memcpy(axis.get()[0].high,page.get()[side+1],sizeof(float[3]));
      const char *extra=std::getenv("BSE_SYM01_SUPPORT_EXTRA");
      if (!high_only && extra && std::strcmp(extra,"INTERIOR")==0)
        page.get()[side+3][2]=0x1p-9f;
      else if (!high_only && extra && std::strcmp(extra,"BOUNDARY")==0)
        page.get()[2*side][2]=0x1p-9f;
    }
    if (!pages.add(uint64_t(g),layer->disps[g].disps,page)) return;
  }
  PageSwap::Pointer retained(MEM_new_array_zeroed<Grid>(area,"SYM01 seed retained High"));
  if (!retained) return;
  retained.get()[side+1][2]=0x1p-7f;
  if (!pages.add(40,other->disps[0].disps,retained) || !pages.seal()) return;
  if (!high_only &&
      (!axes.add(layer->axis_stage,axis) || !lows.add(layer->residual_stage,low) ||
       !axes.seal() || !lows.seal())) return;
  bke::multires_layers::payload_index_invalidate(layer);
  bke::multires_layers::weight_hot_delta_cache_invalidate(layer);
  pages.exchange_unchecked();
  if (!high_only) {
    axes.exchange_unchecked();
    lows.exchange_unchecked();
    layer->axis_stage_num=layer->residual_stage_num=1;
    axes.release_binding();
    lows.release_binding();
  }
  pages.release_binding();
  if (high_only) {
    std::printf("[BSE_SYM01_HIGH_ONLY_SEED] result=SEEDED active_pages=40 other_pages=1 axis=0 low=0 level=3 scope=FILE_LOAD\n");
  }
  else {
    std::printf("[BSE_SYM01_SEED] result=SEEDED active_pages=%d other_pages=1 axis=1 low=1 level=3 scope=FILE_LOAD\n",
                sparse?1:40);
  }
  std::fflush(stdout);
}

/* D4D3c: restricted decoded-DNA replacement, before any evaluated
 * readers exist. The runner pins the whole source .blend and packet by
 * SHA256. This callback cannot certify cage/other channels on its own;
 * the independent reconstructed target is required before saving. */
namespace carry_wire = bke::multires_layer_residual::carry_transfer;
namespace carry_storage = bke::multires_layer_residual;

static bool q09_carry_phase(const char *name)
{
  const char *phase=std::getenv("BSE_RC2_IO_PHASE");
  return phase && std::strcmp(phase,name)==0;
}

static bool q09_read_carry(carry_wire::Packet &packet)
{
  const char *path=std::getenv("BSE_RC2_CARRY_IMPORT");
  if (!path || !*path) return false;
  std::ifstream in(path,std::ios::binary|std::ios::ate);
  if (!in) return false;
  const auto end=in.tellg();
  if (end < std::streamoff(32) || end > std::streamoff(carry_wire::byte_limit) ||
      std::streamoff(end)%4) return false;
  const size_t count=size_t(std::streamoff(end)/4);
  std::vector<uint32_t> words(count);
  in.seekg(0);
  for (auto &word:words) {
    unsigned char b[4];
    if (!in.read(reinterpret_cast<char *>(b),4)) return false;
    word=uint32_t(b[0])|(uint32_t(b[1])<<8)|(uint32_t(b[2])<<16)|(uint32_t(b[3])<<24);
  }
  return in.peek()==std::char_traits<char>::eof() && carry_wire::decode(words,packet);
}

static bool q09_carry_replace(MultiresModifierData &mmd,
                              const carry_wire::Packet &p,
                              const bool rollback,
                              const bool reopen)
{
  using namespace bke::multires_transaction;
  using Grid=float[3];
  struct PageRelease { void operator()(Grid *p) const noexcept { MEM_delete(p); } };
  struct AxisRelease { void operator()(MultiresLayerAxisStage *p) const noexcept { MEM_delete(p); } };
  struct LowRelease { void operator()(MultiresLayerResidualStage *p) const noexcept { MEM_delete(p); } };
  using PageSwap=SparseOwnedExchange<Grid,PageRelease>;
  using AxisSwap=SparseOwnedExchange<MultiresLayerAxisStage,AxisRelease>;
  using LowSwap=SparseOwnedExchange<MultiresLayerResidualStage,LowRelease>;
  if (mmd.modifier.runtime || mmd.modifier.persistent_uid!=p.modifier_uid ||
      mmd.totlvl!=p.level || mmd.sculptlvl!=p.level ||
      mmd.sculpt_displacement_enabled || mmd.sculpt_shrinkwrap_enabled ||
      !mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num<=0 ||
      size_t(mmd.sculpt_corner_ids_num)!=p.corners.size() ||
      MEM_allocN_len(mmd.sculpt_corner_ids)<p.corners.size()*sizeof(int) ||
      !std::equal(p.corners.begin(),p.corners.end(),mmd.sculpt_corner_ids)) return false;
  auto *target=bke::multires_layers::active(mmd);
  if (!target || target->sculpt_uid!=p.layer_uid ||
      std::strcmp(target->name,"RC2_RESIDUAL_IO_LAYER")!=0 ||
      !bke::multires_layers::is_effective(*target) ||
      std::memcmp(&target->strength,&p.strength_bits,sizeof(float))!=0) return false;
  const int side=(1<<(p.level-1))+1,area=side*side;
  const size_t page_bytes=size_t(area)*sizeof(Grid);
  const auto bits=[](const float *v) {
    carry_storage::Bits b{};
    std::memcpy(b.data(),v,sizeof(Grid));
    return b;
  };
  /* Census every layer before taking ownership of any allocation.
   * File-load uniqueness is required; shared or aliased payloads refuse. */
  std::unordered_set<const void *> allocations;
  std::unordered_set<int> uids;
  const auto unique=[&](const void *ptr) {
    return !ptr || allocations.insert(ptr).second;
  };
  if (!unique(mmd.sculpt_corner_ids)) return false;
  for (const auto &layer:mmd.sculpt_layers) {
    if (layer.sculpt_uid<0 ||
        (layer.sculpt_uid>0 && !uids.insert(layer.sculpt_uid).second) ||
        layer.base_deltas || layer.base_verts_num ||
        !bke::multires_layers::axis_stage_valid(layer) ||
        !bke::multires_layers::residual_stage_valid(layer) ||
        (&layer!=target && bke::multires_layers::correction_stage_present(layer)) ||
        !unique(layer.axis_stage) || !unique(layer.residual_stage)) return false;
    if (!layer.disps) {
      if (layer.grids_num) return false;
      continue;
    }
    if (layer.grids_num!=mmd.sculpt_corner_ids_num || layer.level!=p.level ||
        !unique(layer.disps) ||
        MEM_allocN_len(layer.disps)<p.corners.size()*sizeof(MDisps)) return false;
    for (int g=0;g<layer.grids_num;++g) {
      const auto &page=layer.disps[g];
      if (page.level!=p.level || page.totdisp!=area ||
          !unique(page.disps) || !unique(page.hidden) ||
          (page.disps && MEM_allocN_len(page.disps)<page_bytes)) return false;
    }
  }
  if (!target->disps || target->grids_num!=mmd.sculpt_corner_ids_num) return false;
  std::vector<std::pair<int,int>> by_corner;
  for (int g=0;g<target->grids_num;++g) by_corner.emplace_back(p.corners[g],g);
  std::sort(by_corner.begin(),by_corner.end());
  const auto resolve=[&](int corner) {
    auto it=std::lower_bound(by_corner.begin(),by_corner.end(),std::make_pair(corner,-1));
    return it!=by_corner.end() && it->first==corner ? it->second : -1;
  };
  const auto state_matches=[&](const carry_storage::CorrectionState &state) {
    if (size_t(target->axis_stage_num)!=state.axis.size() ||
        size_t(target->residual_stage_num)!=state.low.size()) return false;
    for (size_t j=0;j<state.axis.size();++j) {
      const auto &a=target->axis_stage[j]; const auto &r=state.axis[j];
      uint32_t tangent; std::memcpy(&tangent,&a.tangent_z,sizeof(float));
      if (a.corner_id!=r.corner_id || uint32_t(a.sample)!=r.sample ||
          bits(a.high)!=r.expected_high || tangent!=r.tangent_z) return false;
    }
    for (size_t j=0;j<state.low.size();++j) {
      const auto &a=target->residual_stage[j]; const auto &r=state.low[j];
      if (a.corner_id!=r.corner_id || uint32_t(a.sample)!=r.sample ||
          bits(a.high)!=r.expected_high || bits(a.low)!=r.low) return false;
    }
    const auto bound=[&](const auto &r) {
      const int g=resolve(r.corner_id);
      return g>=0 && r.sample<uint32_t(area) && target->disps[g].disps &&
             bits(target->disps[g].disps[r.sample])==r.expected_high;
    };
    return std::all_of(state.axis.begin(),state.axis.end(),bound) &&
           std::all_of(state.low.begin(),state.low.end(),bound);
  };
  const auto pages_match=[&](bool next) {
    for (const auto &page:p.pages) {
      const int g=resolve(page.corner);
      if (g<0 || target->disps[g].hidden) return false;
      const auto &v=next?page.next_high:page.old_high;
      const auto *installed=target->disps[g].disps;
      if (bool(installed)!=!v.empty()) return false;
      if (installed) for (int i=0;i<area;++i)
        if (bits(installed[i])!=v[i]) return false;
    }
    return true;
  };
  if (reopen) {
    if (!pages_match(true) || !state_matches(p.after)) return false;
    std::printf("[RC2_Q09_CARRY_IMPORT] result=VERIFIED pages=%llu scope=FILE_LOAD live_readers=0\n",
                static_cast<unsigned long long>(p.pages.size()));
    return true;
  }
  if (!pages_match(false) || !state_matches(p.before)) return false;
  /* Validate retained correction keys against the actual unchanged High
   * pages, not only the records covered by the packet. */
  const auto next_bound=[&](const auto &r) {
    auto it=std::lower_bound(p.pages.begin(),p.pages.end(),r.corner_id,
                            [](const auto &page,int corner){return page.corner<corner;});
    if (it!=p.pages.end() && it->corner==r.corner_id)
      return it->next_high[r.sample]==r.expected_high;
    const int g=resolve(r.corner_id);
    return g>=0 && target->disps[g].disps &&
           bits(target->disps[g].disps[r.sample])==r.expected_high;
  };
  if (!std::all_of(p.after.axis.begin(),p.after.axis.end(),next_bound) ||
      !std::all_of(p.after.low.begin(),p.after.low.end(),next_bound)) return false;
  Plan budget(carry_wire::byte_limit);
  if (!budget.reserve(p.pages.size(),page_bytes) ||
      !budget.reserve(p.after.axis.size(),sizeof(MultiresLayerAxisStage)) ||
      !budget.reserve(p.after.low.size(),sizeof(MultiresLayerResidualStage))) return false;
  PageSwap pages; AxisSwap axes; LowSwap lows;
  for (const auto &page:p.pages) {
    const int g=resolve(page.corner);
    PageSwap::Pointer next(MEM_new_array<Grid>(area,"RC2 carry imported High"));
    if (!next) return false;
    for (int i=0;i<area;++i) std::memcpy(next.get()[i],page.next_high[i].data(),sizeof(Grid));
    if (!pages.add(uint64_t(page.corner),target->disps[g].disps,next)) return false;
  }
  int na=int(p.after.axis.size()),nl=int(p.after.low.size());
  AxisSwap::Pointer axis(na?MEM_new_array<MultiresLayerAxisStage>(na,"RC2 carry Axis"):nullptr);
  LowSwap::Pointer low(nl?MEM_new_array<MultiresLayerResidualStage>(nl,"RC2 carry Low"):nullptr);
  if ((na && !axis) || (nl && !low)) return false;
  for (int i=0;i<na;++i) {
    const auto &r=p.after.axis[i]; auto &a=axis.get()[i]; a={};
    a.corner_id=r.corner_id; a.sample=int(r.sample);
    std::memcpy(a.high,r.expected_high.data(),sizeof(Grid));
    std::memcpy(&a.tangent_z,&r.tangent_z,sizeof(float));
  }
  for (int i=0;i<nl;++i) {
    const auto &r=p.after.low[i]; auto &a=low.get()[i]; a={};
    a.corner_id=r.corner_id; a.sample=int(r.sample);
    std::memcpy(a.high,r.expected_high.data(),sizeof(Grid));
    std::memcpy(a.low,r.low.data(),sizeof(Grid));
  }
  const bool use_axis=target->axis_stage || axis, use_low=target->residual_stage || low;
  if (!pages.seal() ||
      (use_axis && (!axes.add(target->axis_stage,axis) || !axes.seal())) ||
      (use_low && (!lows.add(target->residual_stage,low) || !lows.seal())) ||
      !budget.seal(pages.ready() && (!use_axis || axes.ready()) && (!use_low || lows.ready())))
    return false;
  bke::multires_layers::payload_index_invalidate(target);
  bke::multires_layers::weight_hot_delta_cache_invalidate(target);
  const auto exchange=[&]() noexcept {
    pages.exchange_unchecked();
    if (use_axis) axes.exchange_unchecked();
    if (use_low) lows.exchange_unchecked();
    std::swap(target->axis_stage_num,na);
    std::swap(target->residual_stage_num,nl);
  };
  exchange();
  const bool next_ok=pages_match(true) && state_matches(p.after);
  if (!next_ok || rollback) {
    exchange();
    const bool restored=pages_match(false) && state_matches(p.before);
    std::printf("[RC2_Q09_CARRY_IMPORT] result=%s pages=%llu scope=FILE_LOAD live_readers=0\n",
                restored && next_ok && rollback ? "ROLLED_BACK" : restored ? "REFUSED" : "FATAL",
                static_cast<unsigned long long>(p.pages.size()));
    if (!restored) {
      /* A failed restoration cannot escape this disposable file reader
       * into normal evaluation or saving. No production path enters here. */
      std::fflush(stdout);
      std::abort();
    }
    return next_ok && rollback;
  }
  budget.mark_published();
  pages.release_binding();
  axes.release_binding();
  lows.release_binding();
  std::printf("[RC2_Q09_CARRY_IMPORT] result=COMMITTED pages=%llu scope=FILE_LOAD live_readers=0\n",
              static_cast<unsigned long long>(p.pages.size()));
  return true;
}

static void q09_import_master(MultiresModifierData &mmd)
{
  if (!q09_corrected_fixture(mmd) ||
      (!q09_carry_phase("q09_import") && !q09_carry_phase("q09_import_rollback") &&
       !q09_carry_phase("q09_import_reopen"))) return;
  try {
    carry_wire::Packet packet;
    if (q09_read_carry(packet) &&
        q09_carry_replace(mmd,packet,q09_carry_phase("q09_import_rollback"),
                          q09_carry_phase("q09_import_reopen")))
      return;
  }
  catch (...) {}
  std::printf("[RC2_Q09_CARRY_IMPORT] result=REFUSED scope=FILE_LOAD\n");
}

static void residual_io_trace(const MultiresModifierData &mmd, const char *phase)
{
  if (!residual_io_marker(mmd)) return;
  for (const auto &layer : mmd.sculpt_layers) {
    if (std::strcmp(layer.name, "RC2_RESIDUAL_IO_LAYER") != 0) continue;
    const bool axis_valid = bke::multires_layers::axis_stage_valid(layer);
    std::printf("[RC2_AXIS_IO] phase=%s uid=%d level=%d count=%d valid=%d\n",
                phase, layer.sculpt_uid, layer.level, layer.axis_stage_num, int(axis_valid));
    if (axis_valid && layer.axis_stage_num > 0) {
      for (int j = 0; j < layer.axis_stage_num; ++j) {
        const auto &r = layer.axis_stage[j];
        unsigned int words[4];
        static_assert(sizeof(unsigned int) == sizeof(float));
        std::memcpy(words, r.high, sizeof(r.high));
        std::memcpy(words + 3, &r.tangent_z, sizeof(r.tangent_z));
        std::printf("[RC2_AXIS_IO_RECORD] phase=%s uid=%d corner=%d sample=%d "
                    "high=%08x,%08x,%08x axis=%08x\n",
                    phase, layer.sculpt_uid, r.corner_id, r.sample,
                    words[0], words[1], words[2], words[3]);
      }
    }
    const bool valid = bke::multires_layers::residual_stage_valid(layer);
    std::printf("[RC2_RESIDUAL_IO] phase=%s uid=%d level=%d count=%d valid=%d\n",
                phase, layer.sculpt_uid, layer.level, layer.residual_stage_num, int(valid));
    if (valid && layer.residual_stage_num > 0) {
      for (int j = 0; j < layer.residual_stage_num; ++j) {
        const auto &r = layer.residual_stage[j];
        unsigned int words[6];
        static_assert(sizeof(unsigned int) == sizeof(float));
        std::memcpy(words, r.high, sizeof(r.high));
        std::memcpy(words + 3, r.low, sizeof(r.low));
        std::printf("[RC2_RESIDUAL_IO_RECORD] phase=%s uid=%d corner=%d sample=%d "
                    "high=%08x,%08x,%08x low=%08x,%08x,%08x\n",
                    phase, layer.sculpt_uid, r.corner_id, r.sample,
                    words[0], words[1], words[2], words[3], words[4], words[5]);
      }
    }
  }
  std::fflush(stdout);
}

static void residual_io_seed(MultiresModifierData &mmd)
{
  if (!residual_io_marker(mmd)) return;
  const char *mode = std::getenv("BSE_RC2_RESIDUAL_IO");
  if (!mode || std::strcmp(mode, "SEED") != 0) return;
  const char *phase = std::getenv("BSE_RC2_IO_PHASE");
  if (!phase || std::strcmp(phase, "seed") != 0) return;
  MultiresSculptLayer *target = nullptr;
  for (auto &layer : mmd.sculpt_layers) {
    if (std::strcmp(layer.name, "RC2_RESIDUAL_IO_LAYER") != 0) continue;
    if (target) return;
    target = &layer;
  }
  if (!target || target->sculpt_uid <= 0 ||
      bke::multires_layers::correction_stage_present(*target) ||
      target->level < 1 || target->level > 13 || !target->disps ||
      target->grids_num <= 0 || !mmd.sculpt_corner_ids ||
      mmd.sculpt_corner_ids_num != target->grids_num ||
      MEM_allocN_len(mmd.sculpt_corner_ids) < size_t(target->grids_num) * sizeof(int) ||
      MEM_allocN_len(target->disps) < size_t(target->grids_num) * sizeof(MDisps)) return;
  const int side = bke::subdiv::grid_size_from_level(target->level);
  const int area = side * side;
  if (side < 3) return;
  const int corner = mmd.sculpt_corner_ids[0];
  const MDisps &grid = target->disps[0];
  if (corner <= 0 || grid.level != target->level || grid.totdisp != area ||
      (grid.disps && MEM_allocN_len(grid.disps) < size_t(area) * sizeof(float[3]))) return;
  for (int g = 1; g < target->grids_num; ++g) {
    if (mmd.sculpt_corner_ids[g] == corner) return;
  }
  MultiresLayerResidualStage record;
  record.corner_id = corner;
  record.sample = 0;
  if (grid.disps) std::memcpy(record.high, grid.disps[0], sizeof(record.high));
  record.low[0] = 0x1p-25f;
  record.low[1] = -0x1p-26f;
  /* Exercise structural refusals on a genuinely detached owner first. */
  auto *owner = MEM_new<MultiresSculptLayer>("RC2 IO detached staging");
  owner->sculpt_uid = target->sculpt_uid;
  owner->level = target->level;
  const auto destroy = [&]() { bke::multires_layers::destroy_detached(*owner); };
  const auto set = [&](Span<MultiresLayerResidualStage> records) {
    return bke::multires_layers::residual_stage_set_detached(*owner, records);
  };
  auto bad = record;
  bad.sample = area;
  if (set(Span<MultiresLayerResidualStage>(&bad, 1))) { destroy(); return; }
  bad = record;
  bad.low[0] = std::numeric_limits<float>::quiet_NaN();
  if (set(Span<MultiresLayerResidualStage>(&bad, 1))) { destroy(); return; }
  MultiresLayerResidualStage duplicate[2] = {record, record};
  if (set(Span<MultiresLayerResidualStage>(duplicate, 2))) { destroy(); return; }
  bad = record;
  bad.low[0] = bad.low[1] = bad.low[2] = 0.0f;
  if (set(Span<MultiresLayerResidualStage>(&bad, 1))) { destroy(); return; }
  if (!set(Span<MultiresLayerResidualStage>(&record, 1)) ||
      !bke::multires_layers::residual_stage_valid(*owner)) { destroy(); return; }
  /* Q08A2: seed Axis on the same detached owner, at an interior sample.
   * Keep the two arrays independent and attach neither unless both pass. */
  MultiresLayerAxisStage axis;
  axis.corner_id = corner;
  axis.sample = side + 1;
  if (grid.disps) std::memcpy(axis.high, grid.disps[axis.sample], sizeof(axis.high));
  axis.tangent_z = -0x1p-24f;
  const auto set_axis = [&](Span<MultiresLayerAxisStage> records) {
    return bke::multires_layers::axis_stage_set_detached(*owner, records);
  };
  auto bad_axis = axis;
  bad_axis.sample = 0;
  if (set_axis(Span<MultiresLayerAxisStage>(&bad_axis, 1))) { destroy(); return; }
  bad_axis = axis;
  bad_axis.tangent_z = 0.0f;
  if (set_axis(Span<MultiresLayerAxisStage>(&bad_axis, 1))) { destroy(); return; }
  bad_axis = axis;
  bad_axis.high[0] = std::numeric_limits<float>::quiet_NaN();
  if (set_axis(Span<MultiresLayerAxisStage>(&bad_axis, 1))) { destroy(); return; }
  MultiresLayerAxisStage duplicate_axis[2] = {axis, axis};
  if (set_axis(Span<MultiresLayerAxisStage>(duplicate_axis, 2))) { destroy(); return; }
  if (!set_axis(Span<MultiresLayerAxisStage>(&axis, 1)) ||
      !bke::multires_layers::axis_stage_valid(*owner)) { destroy(); return; }
  /* The only attachment is to this disposable, explicitly named file
   * loaded in the seed process. Transfer both independent allocations. */
  target->residual_stage = owner->residual_stage;
  target->residual_stage_num = owner->residual_stage_num;
  owner->residual_stage = nullptr;
  owner->residual_stage_num = 0;
  target->axis_stage = owner->axis_stage;
  target->axis_stage_num = owner->axis_stage_num;
  owner->axis_stage = nullptr;
  owner->axis_stage_num = 0;
  destroy();
  std::printf("[RC2_AXIS_IO_SEED] rejected=4 attached=1 authority=0\n");
  std::printf("[RC2_RESIDUAL_IO_SEED] rejected=4 attached=1 authority=0\n");
  std::fflush(stdout);
}

/* SEP13A: disposable two-island test fixture only, read before any live
 * evaluator exists. Reuse the native detached record validators. No changes
 * to High, no global corrected evaluation and no live publication authority. */
static void separate_fixture_corrections(MultiresModifierData &mmd)
{
  const char *mode = std::getenv("BLENDER_MULTIRES_SEPARATE_FIXTURE_SEED_V01");
  if (!G.background || !mode ||
      std::strcmp(mmd.modifier.name, "BSE_SEPARATE_CORRECTED_FIXTURE") != 0)
  {
    return;
  }
  const bool seed = std::strncmp(mode, "seed_", 5) == 0;
  const bool verify = std::strncmp(mode, "verify_", 7) == 0;
  if (!seed && !verify) return;
  const char *kind = mode + (seed ? 5 : 7);
  const bool seam = std::strcmp(kind, "seam_numeric") == 0 ||
                    std::strcmp(kind, "seam_carry") == 0;
  const bool edge = std::strcmp(kind, "edge_numeric") == 0 ||
                    std::strcmp(kind, "edge_carry") == 0;
  const bool vertex = std::strcmp(kind, "vertex_numeric") == 0 ||
                      std::strcmp(kind, "vertex_carry") == 0;
  const bool carry = std::strcmp(kind, "carry") == 0 ||
                     std::strcmp(kind, "seam_carry") == 0 ||
                     std::strcmp(kind, "edge_carry") == 0 ||
                     std::strcmp(kind, "vertex_carry") == 0;
  if ((!seam && !edge && !vertex && !carry && std::strcmp(kind, "numeric") != 0) ||
      mmd.totlvl != 3 || mmd.sculptlvl != 3 || !mmd.sculpt_layers.is_single() ||
      !mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num != 32 ||
      MEM_allocN_len(mmd.sculpt_corner_ids) < 32 * sizeof(int))
  {
    return;
  }
  auto &layer = *static_cast<MultiresSculptLayer *>(mmd.sculpt_layers.first);
  if (std::strcmp(layer.name, "BSE_SEPARATE_CORRECTED_LAYER") != 0 ||
      layer.level != 3 || layer.sculpt_uid <= 0 ||
      !bke::multires_layers::is_effective(layer) || layer.base_deltas ||
      layer.base_verts_num || !layer.disps || layer.grids_num != 32 ||
      MEM_allocN_len(layer.disps) < 32 * sizeof(MDisps))
  {
    return;
  }
  std::unordered_set<int> ids;
  for (int i = 0; i < 32; ++i) {
    if (mmd.sculpt_corner_ids[i] <= 0 || !ids.insert(mmd.sculpt_corner_ids[i]).second) {
      return;
    }
  }
  const int side = bke::subdiv::grid_size_from_level(3);
  const int area = side * side;
  /* In the pinned 2x2 quad islands, corner 1 lies on the shared right
   * coarse edge and corner 2 is the four-face center vertex. */
  const int g0 = vertex ? 2 : edge ? 1 : 0;
  const int g1 = g0 + 16;
  const bool ascending = mmd.sculpt_corner_ids[g0] < mmd.sculpt_corner_ids[g1];
  const int grids[2] = {ascending ? g0 : g1, ascending ? g1 : g0};
  MultiresLayerResidualStage low[2]{};
  MultiresLayerAxisStage axis[2]{};
  for (int i = 0; i < 2; ++i) {
    const int g = grids[i];
    const MDisps &page = layer.disps[g];
    if (page.level != 3 || page.totdisp != area ||
        (page.disps && MEM_allocN_len(page.disps) < size_t(area) * sizeof(float[3])))
    {
      return;
    }
    low[i].corner_id = axis[i].corner_id = mmd.sculpt_corner_ids[g];
    /* x=0, 0<y<side-1 lies on an intra-face grid seam, not a coarse edge. */
    low[i].sample = vertex ? area - 1 : edge ? 3 * side - 1 :
                    seam ? 2 * side : side + 2;
    /* Axis storage and its evaluator deliberately admit interior samples only.
     * Carry seam tests combine Low on the seam with Axis in the interior. */
    axis[i].sample = side + 1;
    if (page.disps) {
      std::memcpy(low[i].high, page.disps[low[i].sample], sizeof(low[i].high));
      std::memcpy(axis[i].high, page.disps[axis[i].sample], sizeof(axis[i].high));
    }
    /* Synthetic, nonzero binary fractions at distinct sample identities. */
    low[i].low[2] = i == 0 ? 0x1p-10f : -0x1p-10f;
    axis[i].tangent_z = i == 0 ? -0x1p-11f : 0x1p-11f;
  }
  using namespace bke::multires_layers;
  if (seed) {
    if (correction_stage_present(layer)) return;
    auto *owner = MEM_new<MultiresSculptLayer>("Separate fixture detached correction records");
    owner->sculpt_uid = layer.sculpt_uid;
    owner->level = layer.level;
    if ((seam || edge || vertex) && carry) {
      MultiresLayerAxisStage forbidden[2] = {axis[0], axis[1]};
      for (int i = 0; i < 2; ++i) {
        forbidden[i].sample = low[i].sample;
        const MDisps &page = layer.disps[grids[i]];
        if (page.disps) {
          std::memcpy(forbidden[i].high, page.disps[forbidden[i].sample], sizeof(forbidden[i].high));
        }
      }
      if (axis_stage_set_detached(*owner, Span<MultiresLayerAxisStage>(forbidden, 2)) ||
          axis_stage_present(*owner)) {
        destroy_detached(*owner);
        return;
      }
      std::printf("[BSE_SEPARATE_AXIS_SEAM_REJECT] rejected=1 publish=0\n");
    }
    const bool ready = residual_stage_set_detached(*owner, Span<MultiresLayerResidualStage>(low, 2)) &&
                       (!carry || axis_stage_set_detached(*owner, Span<MultiresLayerAxisStage>(axis, 2)));
    if (!ready) {
      destroy_detached(*owner);
      return;
    }
    layer.residual_stage = owner->residual_stage;
    layer.residual_stage_num = owner->residual_stage_num;
    owner->residual_stage = nullptr;
    owner->residual_stage_num = 0;
    layer.axis_stage = owner->axis_stage;
    layer.axis_stage_num = owner->axis_stage_num;
    owner->axis_stage = nullptr;
    owner->axis_stage_num = 0;
    destroy_detached(*owner);
  }
  /* Reopen uses exactly the same expected records, reconstructed from the
   * persisted High arrays. Compare fields, never padding or pointers. */
  if (!residual_stage_valid(layer) || !axis_stage_valid(layer) ||
      layer.residual_stage_num != 2 || layer.axis_stage_num != (carry ? 2 : 0))
  {
    return;
  }
  for (int i = 0; i < 2; ++i) {
    const auto &r = layer.residual_stage[i];
    if (r.corner_id != low[i].corner_id || r.sample != low[i].sample ||
        std::memcmp(r.high, low[i].high, sizeof(r.high)) != 0 ||
        std::memcmp(r.low, low[i].low, sizeof(r.low)) != 0)
    {
      return;
    }
    if (carry) {
      const auto &a = layer.axis_stage[i];
      if (a.corner_id != axis[i].corner_id || a.sample != axis[i].sample ||
          std::memcmp(a.high, axis[i].high, sizeof(a.high)) != 0 ||
          std::memcmp(&a.tangent_z, &axis[i].tangent_z, sizeof(a.tangent_z)) != 0)
      {
        return;
      }
    }
  }
  std::printf("[BSE_SEPARATE_FIXTURE] mode=%s low=2 axis=%d high_exact=1 corners=%d,%d level=3 publish=0\n",
              mode, layer.axis_stage_num, low[0].corner_id, low[1].corner_id);
  std::fflush(stdout);
}

static void blend_write(BlendWriter *writer, const ID * /*id_owner*/, const ModifierData *md)
{
  const auto fixture_read = bke::subdiv::displacement_lock_multires_fixture_read();
  const MultiresModifierData *mmd = reinterpret_cast<const MultiresModifierData *>(md);
  residual_io_trace(*mmd, "WRITE");
  writer->write_struct(mmd);
  /* CORNER_STORAGE_IO_B10_V02: same owner and memfile lifetime as payloads. */
  if (mmd->sculpt_corner_ids && mmd->sculpt_corner_ids_num > 0) {
    writer->write_int32_array(mmd->sculpt_corner_ids_num, mmd->sculpt_corner_ids);
  }
  for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
    /* Keep native list addresses, but never serialize the binding.
     * Earlier files have no runtime state (additive DNA field). */
    if (layer.high_owner_runtime) {
      MultiresSculptLayer layer_for_write = layer;
      layer_for_write.high_owner_runtime = nullptr;
      writer->write_struct_at_address(&layer, &layer_for_write);
    }
    else {
      writer->write_struct(&layer);
    }
  }
  for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
    /* Preserve structurally readable staging even if content validation
     * fails; it has no geometric authority. Do not dereference bad counts. */
    if (layer.residual_stage && layer.residual_stage_num > 0 &&
        layer.residual_stage_num <= bke::multires_layers::residual_stage_limit &&
        MEM_allocN_len(layer.residual_stage) >=
            size_t(layer.residual_stage_num) * sizeof(MultiresLayerResidualStage)) {
      writer->write_struct_array(layer.residual_stage_num, layer.residual_stage);
    }
    if (layer.axis_stage && layer.axis_stage_num > 0 &&
        layer.axis_stage_num <= bke::multires_layers::residual_stage_limit &&
        MEM_allocN_len(layer.axis_stage) >=
            size_t(layer.axis_stage_num) * sizeof(MultiresLayerAxisStage)) {
      writer->write_struct_array(layer.axis_stage_num, layer.axis_stage);
    }
    if (layer.base_deltas && layer.base_verts_num > 0) {
      writer->write_raw(sizeof(float) * size_t(layer.base_verts_num) * 3, layer.base_deltas);
    }
    if (layer.disps == nullptr || layer.grids_num <= 0) {
      continue;
    }
    writer->write_struct_array(layer.grids_num, layer.disps);
    for (int i = 0; i < layer.grids_num; i++) {
      const MDisps &grid = layer.disps[i];
      if (grid.disps != nullptr && grid.totdisp > 0) {
        writer->write_raw(sizeof(float) * size_t(grid.totdisp) * 3, grid.disps);
      }
    }
  }
  if (mmd->sculpt_color_grids && mmd->sculpt_color_grids_num > 0) {
    writer->write_struct_array(mmd->sculpt_color_grids_num, mmd->sculpt_color_grids);
    for (int i = 0; i < mmd->sculpt_color_grids_num; i++) {
      const MultiresColorGrid &grid = mmd->sculpt_color_grids[i];
      if (grid.colors && grid.totcolor > 0) {
        writer->write_raw(sizeof(float) * size_t(grid.totcolor) * 4, grid.colors);
      }
    }
  }
  writer->write_struct_list(&mmd->sculpt_color_attributes);
  for (const MultiresColorAttribute &attribute : mmd->sculpt_color_attributes) {
    if (attribute.grids && attribute.grids_num > 0) {
      writer->write_struct_array(attribute.grids_num, attribute.grids);
      for (int i = 0; i < attribute.grids_num; i++) {
        const MultiresColorGrid &grid = attribute.grids[i];
        if (grid.colors && grid.totcolor > 0) {
          writer->write_raw(sizeof(float) * size_t(grid.totcolor) * 4, grid.colors);
        }
      }
    }
  }
  if (mmd->sculpt_face_set_grids && mmd->sculpt_face_set_grids_num > 0) {
    writer->write_struct_array(mmd->sculpt_face_set_grids_num, mmd->sculpt_face_set_grids);
    for (int i = 0; i < mmd->sculpt_face_set_grids_num; i++) {
      const MultiresFaceSetGrid &grid = mmd->sculpt_face_set_grids[i];
      if (grid.ids && grid.totid > 0) {
        writer->write_raw(sizeof(int) * size_t(grid.totid), grid.ids);
      }
    }
  }
}

static void blend_read(BlendDataReader *reader, ModifierData *md)
{
  MultiresModifierData *mmd = reinterpret_cast<MultiresModifierData *>(md);
  /* Old DNA defaults to null/zero. Invalid new storage must not silently
   * become legacy canonical order after a failed array read. */
  if (mmd->sculpt_corner_ids_num > 0 && mmd->sculpt_corner_ids) {
    if (!BLO_read_array(reader, &mmd->sculpt_corner_ids, mmd->sculpt_corner_ids_num)) {
      mmd->sculpt_corner_ids = nullptr;
      mmd->sculpt_corner_ids_num = -1;
    }
  }
  else if (mmd->sculpt_corner_ids_num != 0 || mmd->sculpt_corner_ids) {
    mmd->sculpt_corner_ids = nullptr;
    mmd->sculpt_corner_ids_num = -1;
  }
  BLO_read_struct_list(reader, MultiresSculptLayer, &mmd->sculpt_layers);
  for (MultiresSculptLayer &layer : mmd->sculpt_layers) {
    /* Disk and MemFile loads never restore runtime ownership. */
    layer.high_owner_runtime = nullptr;
    if (layer.residual_stage && layer.residual_stage_num > 0 &&
        layer.residual_stage_num <= bke::multires_layers::residual_stage_limit) {
      if (!BLO_read_array(reader, &layer.residual_stage, layer.residual_stage_num)) {
        layer.residual_stage = nullptr;
        layer.residual_stage_num = -1;
      }
    }
    else if (layer.residual_stage || layer.residual_stage_num != 0) {
      layer.residual_stage = nullptr;
      layer.residual_stage_num = -1;
    }
    if (layer.axis_stage && layer.axis_stage_num > 0 &&
        layer.axis_stage_num <= bke::multires_layers::residual_stage_limit) {
      if (!BLO_read_array(reader, &layer.axis_stage, layer.axis_stage_num)) {
        layer.axis_stage = nullptr;
        layer.axis_stage_num = -1;
      }
    }
    else if (layer.axis_stage || layer.axis_stage_num != 0) {
      layer.axis_stage = nullptr;
      layer.axis_stage_num = -1;
    }
    if (layer.base_deltas && layer.base_verts_num > 0) {
      if (!BLO_read_array(reader, reinterpret_cast<float **>(&layer.base_deltas),
                          layer.base_verts_num, 3)) {
        layer.base_deltas = nullptr;
        layer.base_verts_num = 0;
      }
    }
    else {
      layer.base_deltas = nullptr;
      layer.base_verts_num = 0;
    }
    if (layer.grids_num <= 0 || layer.disps == nullptr) {
      continue;
    }
    if (!BLO_read_array(reader, &layer.disps, layer.grids_num)) {
      layer.disps = nullptr;
      layer.grids_num = 0;
      continue;
    }
    for (int i = 0; i < layer.grids_num; i++) {
      MDisps &grid = layer.disps[i];
      if (grid.totdisp <= 0 || grid.disps == nullptr) {
        continue;
      }
      if (!BLO_read_array(reader, reinterpret_cast<float **>(&grid.disps), grid.totdisp, 3)) {
        grid.disps = nullptr;
        grid.totdisp = 0;
      }
    }
  }
  residual_io_seed(*mmd);
  if (!BLO_read_data_is_undo(reader)) {
    separate_fixture_corrections(*mmd);
    q09_seed_master(*mmd);
    sym01_seed_master(*mmd);
    q09_import_master(*mmd);
  }
  residual_io_trace(*mmd, "READ");
  /* Loading is not a sculpt write. Preserve the stored allocation and exact
   * float bits, including signed zeros. The historical zero-grid compactor
   * does not prove equivalence of the complete weighted stack and must not
   * silently change file or Undo payloads. Keep it as a file-load A/B control
   * on disposable fixtures, never on a memfile Undo read. */
  const char *legacy_load = std::getenv("BLENDER_SCULPT_LAYER_LEGACY_COMPACT_FILE_LOAD");
  const bool compact_load = !BLO_read_data_is_undo(reader) &&
                            legacy_load && std::strcmp(legacy_load, "1") == 0;
  if (compact_load) {
    bke::multires_layers::compact_legacy_zero_payloads(*mmd);
  }
  const char *load_trace = std::getenv("BLENDER_LAYER_RESP_TRACE");
  if (load_trace && std::strcmp(load_trace, "1") == 0) {
    std::printf("[STABLE01_LAYER_LOAD] route=%s undo=%d authority=0\n",
                compact_load ? "LEGACY_COMPACT" : "PRESERVE",
                int(BLO_read_data_is_undo(reader)));
  }
  if (mmd->sculpt_color_grids_num > 0 && mmd->sculpt_color_grids) {
    if (!BLO_read_array(reader, &mmd->sculpt_color_grids, mmd->sculpt_color_grids_num)) {
      mmd->sculpt_color_grids = nullptr;
      mmd->sculpt_color_grids_num = 0;
      mmd->sculpt_color_level = 0;
    }
    else {
      for (int i = 0; i < mmd->sculpt_color_grids_num; i++) {
        MultiresColorGrid &grid = mmd->sculpt_color_grids[i];
        if (grid.totcolor > 0 && grid.colors &&
            !BLO_read_array(reader, reinterpret_cast<float **>(&grid.colors), grid.totcolor, 4))
        {
          grid.colors = nullptr;
          grid.totcolor = 0;
        }
      }
    }
  }
  BLO_read_struct_list(reader, MultiresColorAttribute, &mmd->sculpt_color_attributes);
  mmd->sculpt_color_attribute[sizeof(mmd->sculpt_color_attribute) - 1] = '\0';
  for (MultiresColorAttribute &attribute : mmd->sculpt_color_attributes) {
    attribute.name[sizeof(attribute.name) - 1] = '\0';
    if (attribute.grids_num <= 0 || !attribute.grids ||
        !BLO_read_array(reader, &attribute.grids, attribute.grids_num)) {
      attribute.grids = nullptr;
      attribute.grids_num = 0;
      attribute.level = 0;
      continue;
    }
    for (int i = 0; i < attribute.grids_num; i++) {
      MultiresColorGrid &grid = attribute.grids[i];
      if (grid.totcolor > 0 && grid.colors &&
          !BLO_read_array(reader, reinterpret_cast<float **>(&grid.colors), grid.totcolor, 4)) {
        grid.colors = nullptr;
        grid.totcolor = 0;
      }
    }
  }
  if (mmd->sculpt_face_set_grids_num > 0 && mmd->sculpt_face_set_grids) {
    if (!BLO_read_array(reader, &mmd->sculpt_face_set_grids, mmd->sculpt_face_set_grids_num)) {
      mmd->sculpt_face_set_grids = nullptr;
      mmd->sculpt_face_set_grids_num = 0;
      mmd->sculpt_face_set_level = 0;
    }
    else {
      for (int i = 0; i < mmd->sculpt_face_set_grids_num; i++) {
        MultiresFaceSetGrid &grid = mmd->sculpt_face_set_grids[i];
        /* Validate the serialized descriptor before reading its payload.
         * A failed dense read must not masquerade as a valid uniform grid.
         * Keep unknown schemas opaque to the legacy kernel. */
        const bool known_schema = grid.storage_version == 0 || grid.storage_version == 1;
        const int max_schema_level = grid.storage_version == 1 ? 8 : 13;
        const bool valid_level = grid.level >= 1 && grid.level <= max_schema_level &&
                                 grid.level == mmd->sculpt_face_set_level;
        const int cells = valid_level ? (1 << (grid.level - 1)) : 0;
        const int expected = grid.storage_version == 1 ? cells * cells :
                                                        (cells + 1) * (cells + 1);
        const bool valid_descriptor = known_schema && valid_level &&
                                      (grid.ids ? grid.totid == expected :
                                                  grid.totid == 0 && grid.uniform_id > 0);
        /* Unknown positive versions may still use the same integer payload
         * envelope. Preserve bounded opaque data for round trips, but do
         * not expose it to legacy operators. */
        const bool opaque_descriptor = grid.storage_version > 1 &&
                                       grid.level >= 1 && grid.level <= 13 &&
                                       (grid.ids ? grid.totid > 0 &&
                                                       grid.totid <= 4097 * 4097 :
                                                   grid.totid == 0);
        if ((!valid_descriptor && !opaque_descriptor) ||
            (grid.ids && !BLO_read_array(reader, &grid.ids, grid.totid)))
        {
          grid.ids = nullptr;
          grid.totid = 0;
          grid.storage_version = -1;
        }
      }
    }
  }
  /* C02.6-A: disposable diagnostic fixtures only. Never admit MemFile Undo
   * here: its allocation provenance and reader lifetime are not qualified. */
  const char *admit_high = std::getenv("BLENDER_MULTIRES_HIGH_SEPARATE_ADOPT_C025");
  if (admit_high && std::strcmp(admit_high, "1") == 0 &&
      !BLO_read_data_is_undo(reader)) {
    size_t masters = 0;
    const bool admitted = !compact_load &&
                          bke::multires_layers::adopt_high_stack_for_native(*mmd, masters);
    std::fprintf(stderr, "[BSE_HIGH_C025_LOAD] admitted=%d masters=%zu undo=0\\n",
                 int(admitted), masters);
  }
  if (memory_audit_m04_enabled()) {
    memory_audit_m04(*mmd, BLO_read_data_is_undo(reader) ? "UNDO_READ" : "FILE_READ", 0);
  }
}


static MultiresRuntimeData *multires_ensure_runtime(MultiresModifierData *mmd)
{
  MultiresRuntimeData *runtime_data = static_cast<MultiresRuntimeData *>(mmd->modifier.runtime);
  if (runtime_data == nullptr) {
    runtime_data = MEM_new_zeroed<MultiresRuntimeData>(__func__);
    mmd->modifier.runtime = runtime_data;
  }
  return runtime_data;
}

static bool m05_release_idle_caches_enabled()
{
  static const bool enabled = [] {
    const char *value = std::getenv("BLENDER_MULTIRES_MEM05_RELEASE_IDLE_CACHES");
    return value && value[0] == '1' && value[1] == '\0';
  }();
  return enabled;
}

static bool multires_topology_cache_s02_enabled()
{
  const char *cache = std::getenv("BLENDER_MULTIRES_CCG_TOPOLOGY_CACHE_S02");
  const char *assets = std::getenv("BLENDER_OPENSUBDIV_PREPARED_ASSETS_S02");
  /* Preserve explicit historical A/B controls. The new unset default is
   * consumed only by the ordinary Sculpt CCG descriptor path. */
  return (!cache && !assets) ||
         (cache && cache[0] == '1' && cache[1] == '\0' &&
          assets && assets[0] == '1' && assets[1] == '\0');
}

/* Main goal of this function is to give usable subdivision surface descriptor
 * which matches settings and topology. */
static bke::subdiv::Subdiv *subdiv_descriptor_ensure(MultiresModifierData *mmd,
                                                     const bke::subdiv::Settings *subdiv_settings,
                                                     const Mesh *mesh,
                                                     const bool for_cpu_ccg = false)
{
  MultiresRuntimeData *runtime_data = static_cast<MultiresRuntimeData *>(mmd->modifier.runtime);
  /* Never feed a retained CPU descriptor to mesh/render/deform paths. */
  const bool corrected = q09_fixture_name(*mmd) &&
                         bke::multires_layers::correction_stage_present(*mmd);
  const bool ordinary_sculpt_ccg = !corrected && for_cpu_ccg &&
                                   !bke::multires_layers::correction_stage_present(*mmd);
  const bool use_cache = ordinary_sculpt_ccg && multires_topology_cache_s02_enabled();
  if (!use_cache && runtime_data->retained_cpu_topology) {
    bke::subdiv::free(runtime_data->retained_cpu_topology);
    runtime_data->retained_cpu_topology = nullptr;
  }
  if (!use_cache && runtime_data->subdiv &&
      runtime_data->subdiv->shared_cpu_topology_s02) {
    /* A prior CCG request may have stopped before transferring the slot.
     * Never carry that CPU-only descriptor into a later mesh evaluation. */
    bke::subdiv::free(runtime_data->subdiv);
    runtime_data->subdiv = nullptr;
  }
  if (use_cache && !runtime_data->subdiv && runtime_data->retained_cpu_topology) {
    bke::subdiv::Subdiv *candidate = nullptr;
    try {
      candidate = bke::subdiv::new_from_retained_cpu_topology_s02(
          *runtime_data->retained_cpu_topology, *subdiv_settings, *mesh);
    }
    catch (const std::bad_alloc &) {
      /* Optional retention must not replace the ordinary creation path. */
    }
    if (candidate) {
      candidate->request_prepared_cpu_assets_s02 = true;
      candidate->operational_sculpt_ccg = ordinary_sculpt_ccg;
      runtime_data->subdiv = candidate;
      bke::sculpt_cold_v01::event("CCG_TOPOLOGY_CACHE_S02", "result=HIT runtime=%p",
                                 static_cast<void *>(runtime_data));
      return candidate;
    }
    bke::subdiv::free(runtime_data->retained_cpu_topology);
    runtime_data->retained_cpu_topology = nullptr;
    bke::sculpt_cold_v01::event("CCG_TOPOLOGY_CACHE_S02", "result=INVALIDATE runtime=%p",
                               static_cast<void *>(runtime_data));
  }
  bke::subdiv::Subdiv *subdiv = bke::subdiv::update_from_mesh(
      runtime_data->subdiv, subdiv_settings, mesh);
  if (subdiv) {
    subdiv->request_prepared_cpu_assets_s02 = use_cache;
    subdiv->operational_sculpt_ccg = ordinary_sculpt_ccg;
  }
  runtime_data->subdiv = subdiv;
  return subdiv;
}

/* Subdivide into fully qualified mesh. */

/* POLYPAINT_EVALUATED_MESH_COLOR_V1: persistent colors stay in the original
 * Multires modifier. Object Mode / render consume a read-only projection into
 * the named color attribute of the evaluated mesh, independently of PBVH. */
static const MultiresModifierData *polypaint_mesh_color_source(
    const MultiresModifierData &mmd, const ModifierEvalContext &ctx, const Mesh &base_mesh)
{
  const char *enabled = std::getenv("BLENDER_SCULPT_POLYPAINT_MESH_COLOR");
  if (!enabled || enabled[0] != '1' || enabled[1] != '\0' ||
      (ctx.flag & MOD_APPLY_ORCO) ||
      !base_mesh.active_color_attribute || !base_mesh.active_color_attribute[0])
  {
    return nullptr;
  }
  const MultiresModifierData *source = &mmd;
  ModifierData *original = BKE_modifier_get_original(
      ctx.object, const_cast<ModifierData *>(&mmd.modifier));
  if (original && original->type == eModifierType_Multires) {
    source = reinterpret_cast<const MultiresModifierData *>(original);
  }
  if (!source->sculpt_color_attributes.is_empty()) {
    return source;
  }
  return source->sculpt_color_grids && source->sculpt_color_level >= 1 &&
                 source->sculpt_color_level <= 13 &&
                 source->sculpt_color_grids_num == base_mesh.corners_num ?
             source : nullptr;
}

static bke::SpanAttributeWriter<ColorGeometry4f> polypaint_mesh_color_writer(
    Mesh &mesh, const std::string &name)
{
  bke::MutableAttributeAccessor attributes = mesh.attributes_for_write();
  const std::optional<bke::AttributeMetaData> meta = attributes.lookup_meta_data(name);
  if (!bke::mesh::is_color_attribute(meta)) {
    return {};
  }
  if (meta->domain == bke::AttrDomain::Corner && meta->data_type == bke::AttrType::ColorFloat) {
    return attributes.lookup_for_write_span<ColorGeometry4f>(name);
  }
  /* Preserve subdivision's own interpolation on all unpainted corners. A
   * temporary attribute converts BYTE/POINT to float CORNER directly, without
   * a second full-size staging color array. Attribute names on the mesh remain
   * valid because only the storage entry is replaced, after materialization. */
  const VArray<ColorGeometry4f> inherited =
      *attributes.lookup<ColorGeometry4f>(name, bke::AttrDomain::Corner);
  if (!inherited || inherited.size() != mesh.corners_num) {
    return {};
  }
  std::string temporary = ".polypaint_eval_color";
  while (attributes.contains(temporary)) {
    temporary += "_";
  }
  bke::SpanAttributeWriter<ColorGeometry4f> converted =
      attributes.lookup_or_add_for_write_only_span<ColorGeometry4f>(temporary,
                                                                   bke::AttrDomain::Corner);
  if (!converted) {
    return {};
  }
  inherited.materialize(converted.span);
  converted.finish();
  if (!attributes.rename(temporary, name, true)) {
    attributes.remove(temporary);
    return {};
  }
  return attributes.lookup_for_write_span<ColorGeometry4f>(name);
}

static bool polypaint_mesh_sample(const MultiresModifierData &source,
                                 const OffsetIndices<int> faces,
                                 const int face_index,
                                 const int coarse_corner,
                                 const float u,
                                 const float v,
                                 float rgba[4])
{
  if (face_index < 0 || face_index >= faces.size() || !std::isfinite(u) || !std::isfinite(v)) {
    return false;
  }
  const IndexRange face = faces[face_index];
  if (face.size() < 3) {
    return false;
  }
  float corner_u = std::clamp(u, 0.0f, 1.0f);
  float corner_v = std::clamp(v, 0.0f, 1.0f);
  int corner = coarse_corner;
  if (face.size() == 4) {
    corner = bke::subdiv::rotate_quad_to_corner(corner_u, corner_v, &corner_u, &corner_v);
  }
  if (corner < 0 || corner >= face.size()) {
    return false;
  }
  float grid_u, grid_v;
  bke::subdiv::ptex_face_uv_to_grid_uv(corner_u, corner_v, &grid_u, &grid_v);
  if (!bke::multires_layers::polypaint_sample(
          source, face.start() + corner, grid_u, grid_v, rgba))
  {
    return false;
  }
  for (int c = 0; c < 4; c++) {
    if (!std::isfinite(rgba[c])) {
      return false;
    }
  }
  return true;
}

static void polypaint_evaluated_mesh_attribute(const MultiresModifierData &source,
                                         const char *attribute_name,
                                         const Mesh &base_mesh,
                                         Mesh &evaluated_mesh,
                                         bke::subdiv::Subdiv *subdiv,
                                         const bke::subdiv::ToMeshSettings *settings)
{
  const char *trace_env = std::getenv("BLENDER_LAYER_RESP_TRACE");
  const bool trace = trace_env && trace_env[0] && trace_env[0] != '0';
  const double start = trace ? BLI_time_now_seconds() : 0.0;
  const std::string name(attribute_name);
  bke::SpanAttributeWriter<ColorGeometry4f> colors =
      polypaint_mesh_color_writer(evaluated_mesh, name);
  if (!colors) {
    if (trace) {
      std::printf("[POLYPAINT_MESH_COLOR] mode=SKIP attribute=%s reason=ATTRIBUTE_MISSING_OR_INVALID\n",
                  name.c_str());
    }
    return;
  }
  struct UserData {
    const MultiresModifierData *source;
    OffsetIndices<int> faces;
    MutableSpan<ColorGeometry4f> colors;
    std::atomic<int64_t> samples{0};
  } data{&source, base_mesh.faces(), colors.span};
  bool traversed = true;
  if (subdiv && settings) {
    bke::subdiv::ForeachContext context{};
    context.user_data = &data;
    context.loop = [](const bke::subdiv::ForeachContext *ctx, void *, int,
                      const float u, const float v, int, const int face,
                      const int coarse_corner, const int loop, int, int) {
      auto &data = *static_cast<UserData *>(ctx->user_data);
      if (loop < 0 || loop >= data.colors.size()) {
        return;
      }
      float rgba[4];
      if (polypaint_mesh_sample(*data.source, data.faces, face, coarse_corner, u, v, rgba)) {
        ColorGeometry4f &color = data.colors[loop];
        color.r = rgba[0]; color.g = rgba[1]; color.b = rgba[2]; color.a = rgba[3];
        data.samples.fetch_add(1, std::memory_order_relaxed);
      }
    };
    traversed = bke::subdiv::foreach_subdiv_geometry(subdiv, &context, settings, &base_mesh);
  }
  else {
    /* Viewport/Render level 0 has one result corner per coarse corner. Sample
     * the corresponding original-corner endpoint of the preserved master. */
    threading::parallel_for(IndexRange(base_mesh.corners_num), 4096, [&](const IndexRange range) {
      int64_t samples = 0;
      for (const int corner : range) {
        float rgba[4];
        if (bke::multires_layers::polypaint_sample(source, corner, 1.0f, 1.0f, rgba) &&
            std::isfinite(rgba[0]) && std::isfinite(rgba[1]) &&
            std::isfinite(rgba[2]) && std::isfinite(rgba[3]))
        {
          ColorGeometry4f &color = data.colors[corner];
          color.r = rgba[0]; color.g = rgba[1]; color.b = rgba[2]; color.a = rgba[3];
          samples++;
        }
      }
      data.samples.fetch_add(samples, std::memory_order_relaxed);
    });
  }
  colors.finish();
  if (trace) {
    std::printf("[POLYPAINT_MESH_COLOR] mode=%s attribute=%s corners=%d sampled=%lld "
                "complete=%d total=%.3fms\n",
                subdiv ? "SUBDIV" : "BASE", name.c_str(), evaluated_mesh.corners_num,
                static_cast<long long>(data.samples.load(std::memory_order_relaxed)),
                int(traversed), (BLI_time_now_seconds() - start) * 1000.0);
  }
}

static void polypaint_evaluated_mesh_color(const MultiresModifierData &source,
                                         const Mesh &base_mesh, Mesh &evaluated_mesh,
                                         bke::subdiv::Subdiv *subdiv,
                                         const bke::subdiv::ToMeshSettings *settings)
{
  const char *active_name = source.sculpt_color_attribute[0] ?
      source.sculpt_color_attribute : base_mesh.active_color_attribute;
  if (active_name && active_name[0] && source.sculpt_color_grids) {
    polypaint_evaluated_mesh_attribute(source, active_name, base_mesh, evaluated_mesh, subdiv, settings);
  }
  for (const MultiresColorAttribute &attribute : source.sculpt_color_attributes) {
    MultiresModifierData view{};
    if (attribute.grids && bke::multires_layers::polypaint_attribute_view(source, attribute.name, view)) {
      polypaint_evaluated_mesh_attribute(view, attribute.name, base_mesh, evaluated_mesh, subdiv, settings);
    }
  }
}


/* Use the same mask evaluator and subdivision vertex indexing as CCG. This keeps
 * Object/Render evaluation and Bake consistent with the live Sculpt preview. */
static Mesh *multires_as_mesh(const MultiresModifierData *mmd,
                              const ModifierEvalContext *ctx,
                              Mesh *mesh,
                              bke::subdiv::Subdiv *subdiv)
{
  Mesh *result = mesh;
  const bool use_render_params = (ctx->flag & MOD_APPLY_RENDER);
  const bool ignore_simplify = (ctx->flag & MOD_APPLY_IGNORE_SIMPLIFY);
  const bool ignore_control_edges = (ctx->flag & MOD_APPLY_TO_ORIGINAL);
  const Scene *scene = DEG_get_evaluated_scene(ctx->depsgraph);
  Object *object = ctx->object;
  bke::subdiv::ToMeshSettings mesh_settings;
  BKE_multires_subdiv_mesh_settings_init(&mesh_settings,
                                         scene,
                                         object,
                                         mmd,
                                         use_render_params,
                                         ignore_simplify,
                                         ignore_control_edges);
  if (mesh_settings.resolution < 3) {
    return result;
  }
  bke::subdiv::displacement_attach_from_multires(
      subdiv, mesh, mmd, multires_texture_mapping_matrix(*mmd, *ctx->object));
  /* A fully materialized mesh does not borrow this per-evaluation binding.
   * Retain topology/evaluator reuse but release the displacement reader after
   * all synchronous polypaint and Shrinkwrap sampling, before a private input
   * cage can be discarded. Never apply this to a live Sculpt CCG. */
  BLI_SCOPED_DEFER([&]() {
    if (m05_release_idle_caches_enabled()) {
      bke::subdiv::displacement_detach(subdiv);
    }
  });
  result = bke::subdiv::subdiv_to_mesh(subdiv, &mesh_settings, mesh);
  if (result != nullptr && result != mesh) {
    if (const MultiresModifierData *source = polypaint_mesh_color_source(*mmd, *ctx, *mesh)) {
      polypaint_evaluated_mesh_color(*source, *mesh, *result, subdiv, &mesh_settings);
    }
    if (mmd->sculpt_shrinkwrap_enabled) {
      Array<float> masks;
      if (bke::multires_layers::shrinkwrap_mesh_masks(
              *subdiv, mesh_settings, *mesh, result->verts_num, masks))
      {
        bke::multires_layers::shrinkwrap_mesh(
            ctx->depsgraph, *ctx->object, *mmd, *result, true, masks);
      }
      else {
        BKE_modifier_set_error(ctx->object, const_cast<ModifierData *>(&mmd->modifier),
                               "Cannot evaluate Multires Shrinkwrap masks");
      }
    }
  }
  return result;
}

/* Subdivide into CCG. */

static void multires_ccg_settings_init(SubdivToCCGSettings *settings,
                                       const MultiresModifierData *mmd,
                                       const ModifierEvalContext *ctx,
                                       const Mesh *mesh)
{
  const bool has_mask = CustomData_has_layer(&mesh->corner_data, CD_GRID_PAINT_MASK);
  const bool use_render_params = (ctx->flag & MOD_APPLY_RENDER);
  const bool ignore_simplify = (ctx->flag & MOD_APPLY_IGNORE_SIMPLIFY);
  const Scene *scene = DEG_get_evaluated_scene(ctx->depsgraph);
  Object *object = ctx->object;
  const int level = multires_get_level(scene, object, mmd, use_render_params, ignore_simplify);
  settings->resolution = (1 << level) + 1;
  settings->need_normal = true;
  settings->need_mask = has_mask;
}

/* SEP13E4A: the Q09 seed oracle below requires exactly one Axis and one
 * Low on the same grid. Separate has two independent Low records, with
 * optional two interior Axis records, and stitched boundary aliases.
 * Keep the Q09 oracle intact. Independently rebuild a borrowed native
 * reference for the owned reader, plus High-only and explicit Axis-only
 * references to prove non-vacuous response at the declared sites. */
static bool separate_session_ccg_oracle(const MultiresModifierData &mmd,
                                       const Mesh &mesh,
                                       const SubdivCCG &ccg,
                                       const SubdivToCCGSettings &ccg_settings,
                                       const int region)
try
{
  using namespace bke::subdiv;
  using namespace bke::multires_layers;
  const char *child_flag = std::getenv("BLENDER_MULTIRES_SEPARATE_CHILD_SESSION_V01");
  const bool child = child_flag && std::strcmp(child_flag, "1") == 0 &&
                     mesh.faces_num == 4 && mesh.corners_num == 16;
  const int corners = child ? 16 : 32;
  const int samples = corners * 25;
  const int records = child ? 1 : 2;
  if (!G.background || !q09_corrected_fixture(mmd) ||
      region < 1 || region > 4 || mmd.totlvl != 3 || mmd.sculptlvl != 3 ||
      mesh.verts_num != (child ? 9 : 18) || mesh.faces_num != (child ? 4 : 8) ||
      mesh.corners_num != corners ||
      !mmd.sculpt_layers.is_single() || mmd.sculpt_displacement_enabled ||
      mmd.sculpt_shrinkwrap_enabled || ccg_settings.resolution != 9 ||
      !ccg_settings.need_normal || ccg.positions.size() != samples ||
      ccg.normals.size() != samples || ccg.level != 3)
    return false;
  const auto faces = mesh.faces();
  for (const int f : faces.index_range()) {
    if (faces[f].size() != 4) return false;
  }
  const auto &layer = *static_cast<const MultiresSculptLayer *>(mmd.sculpt_layers.first);
  const auto inventory = inspect_storage(mmd, mesh, true);
  if (inventory.rejected || inventory.binding != bke::multires_owner::Binding::Matched ||
      !is_effective(layer) || layer.base_deltas || layer.base_verts_num ||
      !axis_stage_valid(layer) || !residual_stage_valid(layer) ||
      layer.residual_stage_num != records || (layer.axis_stage_num != 0 && layer.axis_stage_num != records) ||
      !mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num != corners)
    return false;

  constexpr int side = 5, area = 25;
  std::vector<int> axis_slots, low_slots;
  std::vector<MultiresAxisCorrection> explicit_axis;
  const auto slot = [&](const auto &record, const bool axis) {
    if (record.sample < 0 || record.sample >= area) return -1;
    const int x = record.sample % side, y = record.sample / side;
    const bool interior = x > 0 && x < 4 && y > 0 && y < 4;
    const bool seam = x == 0 && y > 0 && y < 4;
    const bool edge = x == 4 && y > 0 && y < 4;
    const bool vertex = x == 4 && y == 4;
    if (!(axis || region == 1 ? interior : region == 2 ? seam : region == 3 ? edge : vertex))
      return -1;
    for (int g = 0; g < corners; ++g)
      if (mmd.sculpt_corner_ids[g] == record.corner_id) return g * area + record.sample;
    return -1;
  };
  for (int i = 0; i < layer.axis_stage_num; ++i) {
    const auto &record = layer.axis_stage[i];
    const int index = slot(record, true);
    if (index < 0) return false;
    axis_slots.push_back(index);
    explicit_axis.push_back({int64_t(index), record.tangent_z});
  }
  for (int i = 0; i < layer.residual_stage_num; ++i) {
    const int index = slot(layer.residual_stage[i], false);
    if (index < 0) return false;
    low_slots.push_back(index);
  }
  std::sort(axis_slots.begin(), axis_slots.end());
  std::sort(low_slots.begin(), low_slots.end());
  if (std::adjacent_find(axis_slots.begin(), axis_slots.end()) != axis_slots.end() ||
      std::adjacent_find(low_slots.begin(), low_slots.end()) != low_slots.end()) return false;
  for (const int index : axis_slots)
    if (std::binary_search(low_slots.begin(), low_slots.end(), index)) return false;
  std::sort(explicit_axis.begin(), explicit_axis.end(),
            [](const auto &a, const auto &b) { return a.slot < b.slot; });

  Settings settings{};
  BKE_multires_subdiv_settings_init(&settings, &mmd);
  const auto reference = [&](const int kind) -> std::unique_ptr<SubdivCCG> {
    std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)> ref(
        new_from_mesh(&settings, &mesh), bke::subdiv::free);
    if (!ref) return {};
    displacement_attach_from_multires(ref.get(), &mesh, &mmd, float4x4::identity());
    if (!ref->displacement_evaluator) return {};
    if (kind == 2) {
      if (!displacement_bind_staged_corrections(*ref, mesh, mmd)) return {};
    }
    else {
      if (kind == 1 && !explicit_axis.empty() &&
          !displacement_set_multires_axis_shadow(
              *ref, layer, Span<MultiresAxisCorrection>(explicit_axis.data(), explicit_axis.size())))
        return {};
      ref->rc2_force_scalar = true;
    }
    if (!eval_begin_from_mesh(ref.get(), &mesh, SUBDIV_EVALUATOR_TYPE_CPU)) return {};
    auto local = ccg_settings;
    local.need_mask = false;
    return BKE_subdiv_to_ccg(*ref.release(), local, mesh, nullptr, false);
  };
  const auto equal = [](const float3 &a, const float3 &b) {
    for (int i = 0; i < 3; ++i) {
      if (!std::isfinite(a[i]) || !std::isfinite(b[i]) ||
          std::memcmp(&a[i], &b[i], sizeof(float)) != 0) return false;
    }
    return true;
  };
  auto full = reference(2);
  auto high = reference(0);
  auto axis = explicit_axis.empty() ? std::unique_ptr<SubdivCCG>{} : reference(1);
  if (!full || !high || (!explicit_axis.empty() && !axis) ||
      full->positions.size() != samples || full->normals.size() != samples ||
      high->positions.size() != samples || (axis && axis->positions.size() != samples)) return false;
  const auto &axis_positions = axis ? axis->positions : high->positions;
  int mismatch = 0, normal_mismatch = 0, axis_changed = 0, low_changed = 0, axis_outside = 0;
  bool targets_changed = true;
  for (int i = 0; i < samples; ++i) {
    mismatch += !equal(ccg.positions[i], full->positions[i]);
    normal_mismatch += !equal(ccg.normals[i], full->normals[i]);
    const bool a = !equal(axis_positions[i], high->positions[i]);
    const bool l = !equal(full->positions[i], axis_positions[i]);
    const bool axis_target = std::binary_search(axis_slots.begin(), axis_slots.end(), i);
    const bool low_target = std::binary_search(low_slots.begin(), low_slots.end(), i);
    axis_changed += a;
    low_changed += l;
    axis_outside += a && !axis_target;
    targets_changed &= (!axis_target || a) && (!low_target || l);
  }
  const int aliases = region == 1 ? 1 : region == 4 ? 4 : 2;
  const bool valid = mismatch == 0 && normal_mismatch == 0 &&
                     axis_changed == layer.axis_stage_num && axis_outside == 0 &&
                     low_changed == records * aliases && targets_changed;
  std::printf("[BSE_SEPARATE_SESSION_ORACLE] result=%s region=%d samples=%d positions_diff=%d normals_diff=%d axis_changed=%d low_changed=%d axis_outside=%d targets=%d publish=0\n",
              valid ? "MATCH" : "FAIL", region, samples, mismatch, normal_mismatch,
              axis_changed, low_changed, axis_outside, int(targets_changed));
  /* The modifier oracle runs before Sculpt's initial PBVH normal update.
   * For children, independently predict that second stage using the
   * private already-stitched reference. Never mutate the live CCG here. */
  if (valid && child) {
    const auto emit = [](const char *label, const SubdivCCG &ref) {
      std::printf("%s ", label);
      for (const auto *values : {&ref.positions, &ref.normals}) {
        for (const float3 &v : *values) {
          for (int a = 0; a < 3; ++a) {
            uint32_t bits;
            std::memcpy(&bits, &v[a], sizeof(bits));
            std::printf("%08x", unsigned(bits));
          }
        }
      }
      std::printf("\n");
    };
    emit("[BSE_SEPARATE_SESSION_PRE_WORDS]", *full);
    BKE_subdiv_ccg_update_normals(*full, full->faces.index_range(), nullptr, false);
    emit("[BSE_SEPARATE_SESSION_POST_WORDS]", *full);
  }
  std::fflush(stdout);
  return valid;
}
catch (...) {
  return false;
}

static Mesh *multires_as_ccg(MultiresModifierData *mmd,
                             const ModifierEvalContext *ctx,
                             Mesh *mesh,
                             bke::subdiv::Subdiv *subdiv)
{
  blender::bke::sculpt_cold_v01::Scope cold_trace("multires.build_ccg", ctx->object);
  Mesh *result = mesh;
  SubdivToCCGSettings ccg_settings;
  multires_ccg_settings_init(&ccg_settings, mmd, ctx, mesh);
  if (ccg_settings.resolution < 3) {
    return result;
  }
  const char *trace_env = std::getenv("BLENDER_LAYER_RESP_TRACE");
  const bool trace = trace_env && trace_env[0] && trace_env[0] != '0';
  const double attach_start = trace ? BLI_time_now_seconds() : 0.0;
  const bool corrected = q09_corrected_fixture(*mmd) &&
                         bke::multires_layers::correction_stage_present(*mmd);
  if (!corrected) {
    bke::subdiv::displacement_attach_from_multires(
        subdiv, mesh, mmd, multires_texture_mapping_matrix(*mmd, *ctx->object));
  }
  if (corrected && (mmd->totlvl < 2 || mmd->totlvl > 9 ||
                    ccg_settings.resolution != (1 << mmd->totlvl) + 1 ||
                    !bke::subdiv::displacement_attach_owned_corrected_rc2(*subdiv, *mesh, *mmd))) {
    /* Descriptor has not yet been consumed by BKE_subdiv_to_ccg_mesh. */
    auto *runtime = static_cast<MultiresRuntimeData *>(mmd->modifier.runtime);
    if (runtime->subdiv == subdiv) runtime->subdiv = nullptr;
    bke::subdiv::free(subdiv);
    BKE_modifier_set_error(ctx->object, &mmd->modifier,
                           "Q09 corrected CCG binding refused");
    std::printf("[RC2_Q09_CCG] result=REFUSED reason=binding\n");
    return nullptr;
  }
  if (trace) {
    std::printf("[MULTIRES_DISPLACEMENT_ATTACH] total=%.3fms\n",
                (BLI_time_now_seconds() - attach_start) * 1000.0);
  }
  const double ccg_start = trace ? BLI_time_now_seconds() : 0.0;
  cold_trace.mark("settings_and_displacement_attach");
  /* Transfer the cached descriptor before calling the consuming API.
   * A failed build must never leave the cache pointing at freed storage. */
  MultiresRuntimeData *runtime_data = static_cast<MultiresRuntimeData *>(mmd->modifier.runtime);
  BLI_assert(runtime_data->subdiv == subdiv);
  runtime_data->subdiv = nullptr;
  result = BKE_subdiv_to_ccg_mesh(*subdiv, ccg_settings, *mesh);
  cold_trace.mark("evaluate_and_copy_ccg_mesh");
  if (trace) {
    std::printf("[MULTIRES_TO_CCG] faces=%d corners=%d total=%.3fms\n",
                mesh->faces_num, mesh->corners_num,
                (BLI_time_now_seconds() - ccg_start) * 1000.0);
  }
  if (result && result->runtime->subdiv_ccg) {
    SubdivCCG &ccg = *result->runtime->subdiv_ccg;
    /* The pending guard's packet is not publication permission. Activate
     * the target oracle only after the actual verified original install.
     * The process-local diagnostic switch survives subsequent save calls. */
    const char *live=std::getenv("BSE_RC2_LIVE_PUBLISH");
    const char *packet_path=std::getenv("BSE_RC2_CARRY_IMPORT");
    const bool live_target=corrected && q09_carry_phase("q09_pending") &&
        live && std::strcmp(live,"1")==0 && packet_path && *packet_path &&
        multires_rc2_live_target_active();
    if (corrected && (q09_carry_phase("q09_import") || q09_carry_phase("q09_import_reopen") ||
                      live_target)) {
      carry_wire::Packet packet;
      bool valid=false;
      uint64_t mismatch=0;
      try {
        const auto *active=bke::multires_layers::active(*mmd);
        valid=q09_read_carry(packet) && active &&
              mmd->modifier.persistent_uid==packet.modifier_uid &&
              active->sculpt_uid==packet.layer_uid &&
              ccg.level==packet.level &&
              size_t(ccg.positions.size())==packet.target.size() &&
              size_t(active->axis_stage_num)==packet.after.axis.size() &&
              size_t(active->residual_stage_num)==packet.after.low.size();
        if (valid) {
          for (int64_t slot=0;slot<ccg.positions.size();++slot) {
            carry_storage::Bits b{};
            for (int a=0;a<3;++a) {
              const float v=ccg.positions[slot][a];
              std::memcpy(&b[a],&v,sizeof(v));
            }
            mismatch+=b!=packet.target[slot];
          }
          valid=mismatch==0;
        }
      }
      catch (...) { valid=false; }
      std::printf("[RC2_Q09_CARRY_CCG] result=%s samples=%lld mismatch=%llu scope=MODIFIER_CCG\n",
                  valid?"MATCH":"FAIL",static_cast<long long>(ccg.positions.size()),
                  static_cast<unsigned long long>(mismatch));
      std::fflush(stdout);
      if (!valid) {
        BKE_id_free(nullptr,result);
        return nullptr;
      }
    }
    else if (corrected && G.background &&
             std::getenv("BLENDER_MULTIRES_SEPARATE_SESSION_V01") &&
             std::strcmp(std::getenv("BLENDER_MULTIRES_SEPARATE_SESSION_V01"), "1") == 0) {
      const char *region = std::getenv("BLENDER_MULTIRES_SEPARATE_SESSION_REGION");
      if (!region || region[0] < '1' || region[0] > '4' || region[1] != '\0' ||
          !separate_session_ccg_oracle(*mmd, *mesh, ccg, ccg_settings, region[0] - '0')) {
        std::printf("[BSE_SEPARATE_SESSION_ORACLE] result=REFUSED publish=0\n");
        std::fflush(stdout);
        BKE_id_free(nullptr, result);
        return nullptr;
      }
    }
    else if (corrected) {
      /* Compare the actual modifier CCG to a fresh evaluator using the
       * prior explicit single-owner shadow (no typed binder). Axis-only
       * and High-only references additionally require non-vacuous terms. */
      const MultiresSculptLayer *owner = nullptr;
      bool valid = true;
      for (const auto &entry : mmd->sculpt_layers) {
        if (!bke::multires_layers::correction_stage_present(entry)) continue;
        if (owner || entry.axis_stage_num != 1 || entry.residual_stage_num != 1 ||
            !bke::multires_layers::is_effective(entry)) { valid = false; break; }
        owner = &entry;
      }
      int grid = -1;
      if (valid && owner) {
        for (int g = 0; g < mmd->sculpt_corner_ids_num; ++g)
          if (mmd->sculpt_corner_ids[g] == owner->axis_stage[0].corner_id) grid = g;
        valid = grid >= 0 && owner->axis_stage[0].corner_id == owner->residual_stage[0].corner_id;
      }
      else valid = false;
      uint64_t mismatch = 0, axis_changed = 0, low_changed = 0, outside = 0;
      if (valid) {
        using namespace bke::subdiv;
        Settings settings;
        BKE_multires_subdiv_settings_init(&settings, mmd);
        const int area = ccg.grid_area;
        const auto &a = owner->axis_stage[0];
        const auto &l = owner->residual_stage[0];
        const int64_t axis_slot = int64_t(grid) * area + a.sample;
        const int64_t low_slot = int64_t(grid) * area + l.sample;
        const auto reference = [&](const bool use_axis, const bool use_low) {
          std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)> ref(
              new_from_mesh(&settings, mesh), bke::subdiv::free);
          if (!ref) return std::unique_ptr<SubdivCCG>{};
          displacement_attach_from_multires(ref.get(), mesh, mmd,
                                            multires_texture_mapping_matrix(*mmd, *ctx->object));
          const MultiresAxisCorrection axis{axis_slot, a.tangent_z};
          if (use_axis && !displacement_set_multires_axis_shadow(
                              *ref, *owner, Span<MultiresAxisCorrection>(&axis, 1)))
            return std::unique_ptr<SubdivCCG>{};
          ref->rc2_force_scalar = true;
          if (use_low) {
            ref->rc2_tangent_low_shadow.reinitialize(1);
            ref->rc2_tangent_low_shadow[0] = {uint64_t(low_slot), float3(l.low)};
            ref->rc2_tangent_low_directory = owner->disps;
            ref->rc2_tangent_low_area = area;
          }
          if (!eval_begin_from_mesh(ref.get(), mesh, SUBDIV_EVALUATOR_TYPE_CPU))
            return std::unique_ptr<SubdivCCG>{};
          SubdivToCCGSettings reference_settings = ccg_settings;
          reference_settings.need_mask = false;
          return BKE_subdiv_to_ccg(*ref.release(), reference_settings, *mesh, nullptr, false);
        };
        const auto equal = [](const float3 &a, const float3 &b) {
          for (int i = 0; i < 3; ++i) {
            const float x = a[i], y = b[i];
            if (!std::isfinite(x) || !std::isfinite(y) ||
                std::memcmp(&x, &y, sizeof(float)) != 0) return false;
          }
          return true;
        };
        auto combined = reference(true, true);
        auto axis_only = reference(true, false);
        auto high_only = reference(false, false);
        valid = combined && axis_only && high_only &&
                combined->positions.size() == ccg.positions.size() &&
                axis_only->positions.size() == ccg.positions.size() &&
                high_only->positions.size() == ccg.positions.size();
        if (valid) {
          for (int64_t slot = 0; slot < ccg.positions.size(); ++slot) {
            mismatch += !equal(ccg.positions[slot], combined->positions[slot]);
            const bool da = !equal(axis_only->positions[slot], high_only->positions[slot]);
            const bool dl = !equal(combined->positions[slot], axis_only->positions[slot]);
            axis_changed += da;
            low_changed += dl;
            outside += (da && slot != axis_slot) || (dl && slot != low_slot);
          }
          valid = mismatch == 0 && axis_changed == 1 && low_changed == 1 && outside == 0;
        }
      }
      uint64_t geometry_hash = 14695981039346656037ULL;
      for (const float3 &p : ccg.positions) {
        for (int a = 0; a < 3; ++a) {
          const float v = p[a];
          uint32_t bits;
          std::memcpy(&bits, &v, sizeof(bits));
          geometry_hash ^= bits;
          geometry_hash *= 1099511628211ULL;
        }
      }
      std::printf("[RC2_Q09_CCG] result=%s samples=%lld mismatch=%llu axis_changed=%llu "
                  "low_changed=%llu outside=%llu hash=%016llx scope=MODIFIER_CCG\n",
                  valid ? "MATCH" : "FAIL",
                  static_cast<long long>(ccg.positions.size()),
                  static_cast<unsigned long long>(mismatch),
                  static_cast<unsigned long long>(axis_changed),
                  static_cast<unsigned long long>(low_changed),
                  static_cast<unsigned long long>(outside),
                  static_cast<unsigned long long>(geometry_hash));
      std::fflush(stdout);
      if (!valid) {
        BKE_id_free(nullptr, result);
        return nullptr;
      }
    }
    if (!corrected && ccg.subdiv && ccg.subdiv->request_prepared_cpu_assets_s02) {
      if (runtime_data->retained_cpu_topology && bke::sculpt_cold_v01::path()) {
        const bool same_assets = bke::subdiv::uses_retained_cpu_assets_perf06(
            *ccg.subdiv, *runtime_data->retained_cpu_topology);
        bke::sculpt_cold_v01::event("CCG_TOPOLOGY_ASSETS_S02", "result=%s",
                                   same_assets ? "REUSE" : "NOT_REUSED");
      }
      /* Publish only after a successful CCG build. Retention is optional;
       * failure to allocate a cache entry cannot fail the completed build. */
      bke::subdiv::Subdiv *replacement = nullptr;
      try {
        replacement = bke::subdiv::retain_cpu_topology_s02(*ccg.subdiv);
      }
      catch (const std::bad_alloc &) {
        replacement = nullptr;
      }
      if (runtime_data->retained_cpu_topology) {
        bke::subdiv::free(runtime_data->retained_cpu_topology);
      }
      runtime_data->retained_cpu_topology = replacement;
      /* Retention moves samples into the topology-only descriptor. If it
       * declined, do not pin the experimental payload in the live CCG. */
      ccg.subdiv->limit_samples_s08.reset();
      bke::sculpt_cold_v01::event("CCG_TOPOLOGY_CACHE_S02", "result=%s runtime=%p",
                                 replacement ? "STORE" : "DECLINE",
                                 static_cast<void *>(runtime_data));
    }
    blender::bke::sculpt_cold_v01::event("CCG_BUILD", "object=%p modifier=%p mesh_in=%p mesh_out=%p ccg=%p subdiv=%p level=%d grids=%d area=%d",
      static_cast<void *>(ctx->object), static_cast<void *>(mmd), static_cast<void *>(mesh),
      static_cast<void *>(result), static_cast<void *>(&ccg), static_cast<void *>(subdiv),
      ccg.level, ccg.grids_num, ccg.grid_area);
    if (bke::multires_layers::shrinkwrap_ccg(
            ctx->depsgraph, *ctx->object, *mmd, *mesh, ccg))
    {
      /* Shrinkwrap changes positions only, not the evaluated Mask lattice. */
      BKE_subdiv_ccg_average_grids(ccg, false);
      BKE_subdiv_ccg_recalc_normals(ccg, false);
    }
  }

  return result;
}

/* SEP13C: qualify the real Object-mode mesh evaluator before allowing
 * corrected topology publication. Mesh shared-edge accumulation differs
 * from the CCG scalar final-point path. Restrict the probe to the existing
 * small, all-quad fixture and strictly interior correction samples.
 * No retained evaluator, no SculptSession binding, no writes to the master. */
static Mesh *separate_corrected_mesh_eval_probe(MultiresModifierData &mmd,
                                              const ModifierEvalContext &ctx,
                                              Mesh &mesh,
                                              const int region,
                                              const bool child = false)
try
{
  using namespace bke::subdiv;
  using namespace bke::multires_layers;
  const int coarse_faces = child ? 4 : 8;
  const int coarse_corners = child ? 16 : 32;
  const int coarse_verts = child ? 9 : 18;
  const int records = child ? 1 : 2;
  const int evaluated_verts = child ? 289 : 578;
  const int evaluated_faces = child ? 256 : 512;
  const int grid_samples = coarse_corners * 25;
  const bool seam = region != 1;
  const bool shared = region == 3 || region == 4;
  if (ctx.object->mode != OB_MODE_OBJECT ||
      (ctx.flag & (MOD_APPLY_RENDER | MOD_APPLY_ORCO | MOD_APPLY_TO_ORIGINAL)) ||
      mmd.totlvl != 3 || mmd.lvl != 3 || mmd.sculptlvl != 3 ||
      mesh.faces_num != coarse_faces || mesh.corners_num != coarse_corners ||
      mesh.verts_num != coarse_verts ||
      !mmd.sculpt_layers.is_single() || mmd.sculpt_displacement_enabled ||
      mmd.sculpt_shrinkwrap_enabled || (mmd.flags & eMultiresModifierFlag_UseCustomNormals))
  {
    return nullptr;
  }
  const OffsetIndices faces = mesh.faces();
  for (const int face_i : IndexRange(mesh.faces_num)) {
    if (faces[face_i].size() != 4) {
      return nullptr;
    }
  }
  const auto &layer = *static_cast<const MultiresSculptLayer *>(mmd.sculpt_layers.first);
  if (!is_effective(layer) || layer.base_deltas || layer.base_verts_num ||
      !axis_stage_valid(layer) || !residual_stage_valid(layer) ||
      layer.residual_stage_num != records ||
      (layer.axis_stage_num != 0 && layer.axis_stage_num != records))
  {
    return nullptr;
  }
  const auto inventory = inspect_storage(mmd, mesh, true);
  if (inventory.rejected || inventory.binding != bke::multires_owner::Binding::Matched ||
      !mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num != coarse_corners)
  {
    return nullptr;
  }
  constexpr int side = 5, area = side * side;
  std::vector<int> corrected_slots;
  const auto collect = [&](const auto &record, const bool on_seam) {
    if (record.sample <= 0 || record.sample >= area) return false;
    const bool internal_seam = record.sample % side == 0 &&
                               record.sample / side > 0 && record.sample / side < side - 1;
    const bool interior = record.sample % side != 0 && record.sample % side != side - 1 &&
                          record.sample / side != 0 && record.sample / side != side - 1;
    const bool coarse_edge = record.sample % side == side - 1 &&
                             record.sample / side > 0 && record.sample / side < side - 1;
    const bool coarse_vertex = record.sample == area - 1;
    if (on_seam ? !(region == 2 ? internal_seam :
                    region == 3 ? coarse_edge : coarse_vertex) : !interior) return false;
    for (int g = 0; g < coarse_corners; ++g) {
      if (mmd.sculpt_corner_ids[g] == record.corner_id) {
        corrected_slots.push_back(g * area + record.sample);
        return true;
      }
    }
    return false;
  };
  for (int i = 0; i < layer.axis_stage_num; ++i)
    if (!collect(layer.axis_stage[i], false)) return nullptr;
  for (int i = 0; i < layer.residual_stage_num; ++i)
    if (!collect(layer.residual_stage[i], seam)) return nullptr;
  std::sort(corrected_slots.begin(), corrected_slots.end());
  if (std::adjacent_find(corrected_slots.begin(), corrected_slots.end()) != corrected_slots.end())
    return nullptr;
  Settings settings;
  BKE_multires_subdiv_settings_init(&settings, &mmd);
  ToMeshSettings mesh_settings;
  BKE_multires_subdiv_mesh_settings_init(&mesh_settings, DEG_get_evaluated_scene(ctx.depsgraph),
                                       ctx.object, &mmd, false,
                                       bool(ctx.flag & MOD_APPLY_IGNORE_SIMPLIFY), false);
  if (mesh_settings.resolution != 9) return nullptr;
  using Descriptor = std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)>;
  const auto make_descriptor = [&](bool corrected) {
    Descriptor descriptor(new_from_mesh(&settings, &mesh), bke::subdiv::free);
    if (descriptor) {
      displacement_attach_from_multires(descriptor.get(), &mesh, &mmd, float4x4::identity());
      if (!descriptor->displacement_evaluator ||
          (corrected && !displacement_bind_staged_corrections(*descriptor, mesh, mmd)))
        descriptor.reset();
    }
    return descriptor;
  };
  const auto free_mesh = [](Mesh *value) { if (value) BKE_id_free(nullptr, value); };
  using MeshOwner = std::unique_ptr<Mesh, decltype(free_mesh)>;
  const auto make_mesh = [&](bool corrected) {
    auto descriptor = make_descriptor(corrected);
    ToMeshSettings local = mesh_settings;
    local.apply_bound_shared_residuals = corrected && shared;
    return MeshOwner(descriptor ? subdiv_to_mesh(descriptor.get(), &local, &mesh) : nullptr,
                     free_mesh);
  };
  const auto make_ccg = [&](bool corrected) {
    auto descriptor = make_descriptor(corrected);
    if (!descriptor || !eval_begin_from_mesh(descriptor.get(), &mesh, SUBDIV_EVALUATOR_TYPE_CPU))
      return std::unique_ptr<SubdivCCG>{};
    SubdivToCCGSettings ccg_settings{};
    ccg_settings.resolution = 9;
    /* A position-only CCG does NOT stitch shared coarse boundaries:
     * BKE_subdiv_ccg_recalc_normals returns early without normals.
     * Compare the native stitched Sculpt representation in shared cases,
     * not the independent raw per-PTEX samples. Preserve the earlier
     * interior and intra-face regression paths exactly. */
    ccg_settings.need_normal = shared;
    return BKE_subdiv_to_ccg(*descriptor.release(), ccg_settings, mesh, nullptr, false);
  };
  auto plain = make_mesh(false);
  auto corrected = make_mesh(true);
  auto plain_ccg = make_ccg(false);
  auto corrected_ccg = make_ccg(true);
  if (!plain || !corrected || !plain_ccg || !corrected_ccg ||
      plain->verts_num != evaluated_verts || corrected->verts_num != plain->verts_num ||
      plain->faces_num != evaluated_faces || corrected->faces_num != plain->faces_num ||
      plain_ccg->positions.size() != grid_samples || corrected_ccg->positions.size() != grid_samples ||
      (shared && (plain_ccg->normals.size() != grid_samples || corrected_ccg->normals.size() != grid_samples))) {
    std::printf("[BSE_SEPARATE_MESH_EVAL_DETAIL] region=%d reason=build_or_layout plain=%d full=%d high_ccg=%d full_ccg=%d publish=0\n",
                region, int(bool(plain)), int(bool(corrected)), int(bool(plain_ccg)),
                int(bool(corrected_ccg)));
    return nullptr;
  }
  if (shared) {
    std::printf("[BSE_SEPARATE_SHARED_REFERENCE] region=%d native_normals=1 samples=%d publish=0\n",
                region, grid_samples);
  }
  const auto distance_squared = [](const float3 &a, const float3 &b) {
    double sum = 0.0;
    for (int i = 0; i < 3; ++i) {
      if (!std::isfinite(a[i]) || !std::isfinite(b[i])) return std::numeric_limits<double>::infinity();
      const double d = double(a[i]) - double(b[i]);
      sum += d*d;
    }
    return sum;
  };
  const auto equal_bits = [](const float3 &a, const float3 &b) {
    for (int i = 0; i < 3; ++i) {
      const float x = a[i], y = b[i];
      if (std::memcmp(&x, &y, sizeof(float)) != 0) return false;
    }
    return true;
  };
  /* SEP13D1: use the subdivision topology's own loop indices rather than
   * nearest positions. Each coarse face is traversed by one worker, so
   * its PTEX lattice row has a single writer, including repeated loops. */
  constexpr int resolution = 2 * side - 1;
  constexpr int lattice_area = resolution * resolution;
  struct Mapping {
    Span<int> high_corners;
    Span<int> full_corners;
    std::vector<int> vertex_by_ptex;
    std::atomic<bool> valid{true};
  };
  Mapping mapping{plain->corner_verts(),
                  corrected->corner_verts(),
                  std::vector<int>(mesh.faces_num * lattice_area, -1)};
  ForeachContext traversal{};
  traversal.user_data = &mapping;
  traversal.loop = [](const ForeachContext *context,
                      void *,
                      int ptex,
                      float u,
                      float v,
                      int,
                      int face_i,
                      int,
                      int loop_i,
                      int vertex_i,
                      int) {
    auto &map = *static_cast<Mapping *>(context->user_data);
    if (ptex != face_i || ptex < 0 ||
        ptex >= int(map.vertex_by_ptex.size()) / lattice_area ||
        !std::isfinite(u) || !std::isfinite(v) || u < 0 || u > 1 || v < 0 || v > 1 ||
        !map.high_corners.index_range().contains(loop_i) ||
        !map.full_corners.index_range().contains(loop_i) ||
        map.high_corners[loop_i] != vertex_i || map.full_corners[loop_i] != vertex_i) {
      map.valid.store(false, std::memory_order_relaxed);
      return;
    }
    const int x = int(std::lround(u * (resolution - 1)));
    const int y = int(std::lround(v * (resolution - 1)));
    if (x < 0 || x >= resolution || y < 0 || y >= resolution ||
        u != float(x) / (resolution - 1) || v != float(y) / (resolution - 1)) {
      map.valid.store(false, std::memory_order_relaxed);
      return;
    }
    int &entry = map.vertex_by_ptex[ptex * lattice_area + y * resolution + x];
    if (entry != -1 && entry != vertex_i) {
      map.valid.store(false, std::memory_order_relaxed);
      return;
    }
    entry = vertex_i;
  };
  Descriptor topology(new_from_mesh(&settings, &mesh), bke::subdiv::free);
  if (!topology ||
      !foreach_subdiv_geometry(topology.get(), &traversal, &mesh_settings, &mesh) ||
      !mapping.valid.load(std::memory_order_relaxed)) {
    return nullptr;
  }
  const auto high = plain->vert_positions();
  const auto full = corrected->vert_positions();
  for (const int index : mapping.vertex_by_ptex) {
    if (!full.index_range().contains(index)) return nullptr;
  }
  std::vector<int> grid_to_vertex(plain_ccg->positions.size(), -1);
  std::vector<int> covered(full.size(), 0);
  double max_squared = 0.0;
  for (const int face_i : IndexRange(mesh.faces_num)) {
    const IndexRange face = faces[face_i];
    for (int corner = 0; corner < 4; ++corner) {
      const int grid = face[corner];
      for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
          float u, v;
          rotate_grid_to_quad(corner, float(x) / (side - 1), float(y) / (side - 1), &u, &v);
          const int px = int(std::lround(u * (resolution - 1)));
          const int py = int(std::lround(v * (resolution - 1)));
          if (px < 0 || px >= resolution || py < 0 || py >= resolution) return nullptr;
          const int slot = grid * area + y * side + x;
          const int i = mapping.vertex_by_ptex[face_i * lattice_area + py * resolution + px];
          grid_to_vertex[slot] = i;
          ++covered[i];
          const double dh = distance_squared(high[i], plain_ccg->positions[slot]);
          const double df = distance_squared(full[i], corrected_ccg->positions[slot]);
          if (dh > 1e-10 || df > 1e-10) {
            std::printf("[BSE_SEPARATE_MESH_EVAL_DETAIL] region=%d reason=surface_parity grid=%d sample=%d vertex=%d high_error=%.9g full_error=%.9g publish=0\n",
                        region, grid, y * side + x, i, std::sqrt(dh), std::sqrt(df));
            return nullptr;
          }
          max_squared = std::max(max_squared, std::max(dh, df));
        }
      }
    }
  }
  if (std::find(covered.begin(), covered.end(), 0) != covered.end()) return nullptr;
  /* Independent CCG sample identity: exact float words at every corrected
   * interior sample, with no change at any other output vertex. */
  std::vector<unsigned char> changed_vertices(full.size(), 0);
  for (const int slot : corrected_slots) {
    const int i = grid_to_vertex[slot];
    const int sample = slot % area;
    const bool on_seam = seam && (sample % side == 0 || sample % side == side - 1);
    const int aliases = on_seam ? (region == 4 ? 4 : 2) : 1;
    if (!full.index_range().contains(i)) return nullptr;
    if (changed_vertices[i] || covered[i] != aliases) {
      std::printf("[BSE_SEPARATE_MESH_EVAL_DETAIL] region=%d reason=alias_identity slot=%d vertex=%d observed=%d expected=%d duplicate=%d publish=0\n",
                  region, slot, i, covered[i], aliases, int(changed_vertices[i]));
      return nullptr;
    }
    const auto &a = plain_ccg->positions[slot];
    const auto &b = corrected_ccg->positions[slot];
    const double ccg_response = distance_squared(a, b);
    const double mesh_response = distance_squared(high[i], full[i]);
    if (ccg_response <= 1e-12 || mesh_response <= 1e-12) {
      std::printf("[BSE_SEPARATE_MESH_EVAL_DETAIL] region=%d reason=missing_response slot=%d vertex=%d ccg_delta=%.9g mesh_delta=%.9g publish=0\n",
                  region, slot, i, std::sqrt(ccg_response), std::sqrt(mesh_response));
      return nullptr;
    }
    if (!on_seam && !(equal_bits(high[i], a) && equal_bits(full[i], b))) return nullptr;
    changed_vertices[i] = 1;
  }
  for (const int i : full.index_range()) {
    const bool expected = changed_vertices[i] != 0;
    if (equal_bits(high[i], full[i]) == expected) {
      std::printf("[BSE_SEPARATE_MESH_EVAL_DETAIL] region=%d reason=mesh_change_set vertex=%d expected_change=%d publish=0\n",
                  region, i, int(expected));
      return nullptr;
    }
  }
  if (seam) {
    /* Both CCG aliases of each changed vertex must respond; no other slot
     * may change. The topology comparison above bounds seam error at 1e-5. */
    for (const int slot : plain_ccg->positions.index_range()) {
      const bool expected = changed_vertices[grid_to_vertex[slot]] != 0;
      const auto &a = plain_ccg->positions[slot];
      const auto &b = corrected_ccg->positions[slot];
      if (expected ? distance_squared(a, b) <= 1e-12 : !equal_bits(a, b)) {
        std::printf("[BSE_SEPARATE_MESH_EVAL_DETAIL] region=%d reason=ccg_change_set slot=%d vertex=%d expected_change=%d delta=%.9g publish=0\n",
                    region, slot, grid_to_vertex[slot], int(expected),
                    std::sqrt(distance_squared(a, b)));
        return nullptr;
      }
    }
    const char *label = region == 2 ? "SEAM" : region == 3 ? "EDGE" : "VERTEX";
    std::printf("[BSE_SEPARATE_MESH_%s_EVAL] vertices=%d faces=%d records=%zu low_seam=%d axis_interior=%d aliases=%d untouched_exact=1 max_surface_error=%.9g publish=0\n",
                label, corrected->verts_num, corrected->faces_num, corrected_slots.size(),
                layer.residual_stage_num, layer.axis_stage_num, region == 4 ? 4 : 2,
                std::sqrt(max_squared));
  }
  else {
    std::printf("[BSE_SEPARATE_MESH_EVAL] vertices=%d faces=%d records=%zu exact_interior=1 untouched_exact=1 max_surface_error=%.9g publish=0\n",
                corrected->verts_num, corrected->faces_num, corrected_slots.size(), std::sqrt(max_squared));
  }
  if (child) {
    std::printf("[BSE_SEPARATE_CHILD_MESH] region=%d vertices=%d faces=%d grids=%d low=%d axis=%d max_surface_error=%.9g publish=0\n",
                region, corrected->verts_num, corrected->faces_num, coarse_corners,
                layer.residual_stage_num, layer.axis_stage_num, std::sqrt(max_squared));
  }
  std::fflush(stdout);
  return corrected.release();
}
catch (...) {
  return nullptr;
}

/* SYMFINAL02 B1: compare the independent CPU Mesh and CCG consumers
 * of the SAME corrected stack. This bounded diagnostic does not return a
 * Mesh to the depsgraph, alter a SculptSession, or admit any artist file.
 * Preserve the Q09 coarse fallback until the numerical and domain
 * contracts of the Object/Render/Bake routes have been demonstrated. */
static void sym02_corrected_object_oracle(MultiresModifierData &mmd,
                                          const ModifierEvalContext &ctx,
                                          Mesh &mesh,
                                          const bool render)
try
{
  using namespace bke::subdiv;
  using namespace bke::multires_layers;
  const auto refuse=[](const char *reason) {
    std::printf("[BSE_SYM02_OBJECT_ORACLE] result=REFUSED reason=%s publish=0 authority=0\n",reason);
    std::fflush(stdout);
  };
  const char *fixture=std::getenv("T1539_AUDIT11_FIXTURE");
  if (!G.background || !q09_corrected_fixture(mmd) || !fixture || std::strcmp(fixture,"1") ||
      std::strcmp(ctx.object->id.name+2,"SYM01_CORRECTED_DISPOSABLE") ||
      ctx.object->mode!=OB_MODE_OBJECT ||
      (ctx.flag & (MOD_APPLY_ORCO | MOD_APPLY_TO_ORIGINAL)) ||
      bool(ctx.flag & MOD_APPLY_RENDER)!=render ||
      mmd.totlvl!=3 || (render ? mmd.renderlvl : mmd.lvl)!=3 || mmd.sculptlvl!=3 ||
      mesh.verts_num!=12 || mesh.faces_num!=10 || mesh.corners_num!=40 ||
      mmd.sculpt_layers.count()!=2 || !correction_stage_present(mmd) ||
      mmd.sculpt_displacement_enabled || mmd.sculpt_shrinkwrap_enabled ||
      (mmd.flags & (eMultiresModifierFlag_UseCustomNormals | eMultiresModifierFlag_UseSculptBaseMesh)))
    return refuse("scope");
  constexpr int side=5, area=side*side, resolution=9, lattice=resolution*resolution;
  const auto faces=mesh.faces();
  for (const int face : faces.index_range()) {
    if (faces[face].size()!=4) return refuse("non_quad");
  }
  for (const auto &layer : mmd.sculpt_layers) {
    if (layer.base_deltas || layer.base_verts_num) return refuse("base_delta");
  }
  const auto inventory=inspect_storage(mmd,mesh,true);
  if (inventory.rejected || inventory.binding!=bke::multires_owner::Binding::Matched)
    return refuse("storage");
  const auto fixture_read_batch=displacement_multires_fixture_batch_read();
  Settings settings;
  BKE_multires_subdiv_settings_init(&settings,&mmd);
  ToMeshSettings mesh_settings{};
  BKE_multires_subdiv_mesh_settings_init(&mesh_settings,DEG_get_evaluated_scene(ctx.depsgraph),
                                       ctx.object,&mmd,render,
                                       bool(ctx.flag & MOD_APPLY_IGNORE_SIMPLIFY),false);
  if (mesh_settings.resolution!=resolution) return refuse("resolution");
  using Descriptor=std::unique_ptr<Subdiv,decltype(&bke::subdiv::free)>;
  const auto make_descriptor=[&](bool corrected) {
    Descriptor lane(new_from_mesh(&settings,&mesh),bke::subdiv::free);
    if (!lane) return lane;
    displacement_attach_from_multires(lane.get(),&mesh,&mmd,float4x4::identity());
    if (!lane->displacement_evaluator ||
        (corrected && !displacement_bind_staged_corrections(*lane,mesh,mmd))) {
      lane.reset();
    }
    else if (!corrected) {
      /* Compare correction response, not scalar versus batched evaluation. */
      lane->rc2_force_scalar=true;
    }
    return lane;
  };
  const auto free_mesh=[](Mesh *value) { if (value) BKE_id_free(nullptr,value); };
  using MeshOwner=std::unique_ptr<Mesh,decltype(free_mesh)>;
  const auto make_mesh=[&](bool corrected) {
    auto lane=make_descriptor(corrected);
    ToMeshSettings local=mesh_settings;
    local.apply_bound_shared_residuals=corrected && lane &&
                                       !lane->rc2_bound_residuals.is_empty();
    return MeshOwner(lane ? subdiv_to_mesh(lane.get(),&local,&mesh) : nullptr,free_mesh);
  };
  auto high=make_mesh(false);
  auto full=make_mesh(true);
  auto reference_lane=make_descriptor(true);
  if (!high || !full || !reference_lane ||
      !eval_begin_from_mesh(reference_lane.get(),&mesh,SUBDIV_EVALUATOR_TYPE_CPU))
    return refuse("evaluator");
  const SubdivToCCGSettings ccg_settings{resolution,true,false};
  auto reference=BKE_subdiv_to_ccg(*reference_lane.release(),ccg_settings,mesh,nullptr,false);
  if (!reference || reference->level!=3 || reference->grid_size!=side ||
      reference->grids_num!=40 || reference->positions.size()!=40*area ||
      reference->normals.size()!=reference->positions.size() ||
      full->verts_num<=0 || full->verts_num>40*area ||
      full->faces_num!=mesh.faces_num*64 || full->verts_num!=high->verts_num ||
      full->edges_num!=high->edges_num || full->faces_num!=high->faces_num ||
      full->corners_num!=high->corners_num)
    return refuse("layout");

  const auto exact=[](const float3 &a,const float3 &b) {
    for (int k=0;k<3;++k) {
      if (!std::isfinite(a[k]) || !std::isfinite(b[k]) ||
          std::memcmp(&a[k],&b[k],sizeof(float))!=0) return false;
    }
    return true;
  };
  /* NATIVE05's Sculpt-stage convention: no hidden coordinate restitch
   * can be used to manufacture a successful mesh parity witness. */
  Array<float3> raw=reference->positions;
  BKE_subdiv_ccg_update_normals(*reference,reference->faces.index_range(),nullptr,false);
  for (const int64_t i : raw.index_range()) {
    if (!exact(raw[i],reference->positions[i])) return refuse("ccg_stage_coordinates");
  }

  /* Same PTEX loop identity used by Separate, not nearest-neighbour
   * position matching. Whole coarse faces are independent writers. */
  struct Mapping {
    Span<int> high_corners, full_corners;
    std::vector<int> by_ptex;
    std::atomic<bool> valid{true};
  };
  Mapping mapping{high->corner_verts(),full->corner_verts(),
                  std::vector<int>(mesh.faces_num*lattice,-1)};
  ForeachContext traversal{};
  traversal.user_data=&mapping;
  traversal.loop=[](const ForeachContext *context,void *,int ptex,float u,float v,
                    int,int face_i,int,int loop_i,int vertex_i,int) {
    auto &map=*static_cast<Mapping *>(context->user_data);
    if (ptex!=face_i || ptex<0 || ptex>=int(map.by_ptex.size())/lattice ||
        !std::isfinite(u) || !std::isfinite(v) || u<0 || u>1 || v<0 || v>1 ||
        !map.high_corners.index_range().contains(loop_i) ||
        !map.full_corners.index_range().contains(loop_i) ||
        map.high_corners[loop_i]!=vertex_i || map.full_corners[loop_i]!=vertex_i) {
      map.valid.store(false,std::memory_order_relaxed);
      return;
    }
    const int x=int(std::lround(u*(resolution-1))), y=int(std::lround(v*(resolution-1)));
    if (x<0 || x>=resolution || y<0 || y>=resolution ||
        u!=float(x)/(resolution-1) || v!=float(y)/(resolution-1)) {
      map.valid.store(false,std::memory_order_relaxed);
      return;
    }
    int &entry=map.by_ptex[ptex*lattice+y*resolution+x];
    if (entry!=-1 && entry!=vertex_i) map.valid.store(false,std::memory_order_relaxed);
    entry=vertex_i;
  };
  Descriptor topology(new_from_mesh(&settings,&mesh),bke::subdiv::free);
  if (!topology || !foreach_subdiv_geometry(topology.get(),&traversal,&mesh_settings,&mesh) ||
      !mapping.valid.load(std::memory_order_relaxed))
    return refuse("topology");
  /* Keep the same ordered topology as well as positions. No geometric
   * nearest-neighbour matching can conceal a changed loop or edge. */
  for (const int i : high->edges().index_range())
    if (high->edges()[i]!=full->edges()[i]) return refuse("edge_topology");
  for (const int i : high->faces().index_range())
    if (high->faces()[i].start()!=full->faces()[i].start() ||
        high->faces()[i].size()!=full->faces()[i].size()) return refuse("face_topology");
  for (const int i : high->corner_edges().index_range())
    if (high->corner_edges()[i]!=full->corner_edges()[i] ||
        high->corner_verts()[i]!=full->corner_verts()[i]) return refuse("corner_topology");
  const auto hp=high->vert_positions(), fp=full->vert_positions();
  std::vector<int> vertex_by_slot(40*area,-1), aliases(fp.size(),0);
  for (const int face : faces.index_range()) {
    for (int corner=0;corner<4;++corner) {
      const int grid=faces[face][corner];
      for (int y=0;y<side;++y) for (int x=0;x<side;++x) {
        float u,v;
        rotate_grid_to_quad(corner,float(x)/(side-1),float(y)/(side-1),&u,&v);
        const int px=int(std::lround(u*(resolution-1))), py=int(std::lround(v*(resolution-1)));
        if (px<0 || px>=resolution || py<0 || py>=resolution) return refuse("ptex_sample");
        const int vertex=mapping.by_ptex[face*lattice+py*resolution+px];
        if (!fp.index_range().contains(vertex)) return refuse("ptex_vertex");
        vertex_by_slot[grid*area+y*side+x]=vertex;
        ++aliases[vertex];
      }
    }
  }
  if (std::find(aliases.begin(),aliases.end(),0)!=aliases.end()) return refuse("uncovered_vertex");
  int changed_vertices=0;
  for (const int i : fp.index_range()) {
    for (int k=0;k<3;++k)
      if (!std::isfinite(hp[i][k]) || !std::isfinite(fp[i][k])) return refuse("nonfinite_mesh");
    changed_vertices+=!exact(hp[i],fp[i]);
  }
  /* B4: a second independent High-only CCG isolates pre-existing
   * shared-boundary rounding from the Axis/Low response. This is diagnostic
   * attribution only; the strict absolute comparison below still decides. */
  auto high_reference_lane=make_descriptor(false);
  if (!high_reference_lane ||
      !eval_begin_from_mesh(high_reference_lane.get(),&mesh,SUBDIV_EVALUATOR_TYPE_CPU))
    return refuse("high_reference_evaluator");
  auto high_reference=BKE_subdiv_to_ccg(
      *high_reference_lane.release(),ccg_settings,mesh,nullptr,false);
  if (!high_reference || high_reference->level!=3 || high_reference->grid_size!=side ||
      high_reference->grids_num!=40 ||
      high_reference->positions.size()!=reference->positions.size() ||
      high_reference->normals.size()!=reference->normals.size())
    return refuse("high_reference_layout");
  Array<float3> high_raw=high_reference->positions;
  BKE_subdiv_ccg_update_normals(*high_reference,high_reference->faces.index_range(),nullptr,false);
  for (const int64_t i : high_raw.index_range()) {
    if (!exact(high_raw[i],high_reference->positions[i]))
      return refuse("high_reference_stage_coordinates");
  }
  int mismatched_slots=0, shared_mismatches=0, first_slot=-1;
  int baseline_mismatches=0, response_mismatches=0, unchanged_mismatches=0;
  int changed_ccg_slots=0, changed_mesh_slots=0;
  std::vector<uint8_t> mismatch_vertices(fp.size(),0);
  double max_abs=0.0, max_baseline_abs=0.0, max_response_abs=0.0;
  for (int slot=0;slot<int(vertex_by_slot.size());++slot) {
    const int vertex=vertex_by_slot[slot];
    if (!fp.index_range().contains(vertex)) return refuse("uncovered_grid");
    const auto &a=reference->positions[slot], &b=fp[vertex];
    const auto &ha=high_reference->positions[slot], &hb=hp[vertex];
    const bool ccg_changed=!exact(a,ha), mesh_changed=!exact(b,hb);
    changed_ccg_slots+=ccg_changed;
    changed_mesh_slots+=mesh_changed;
    baseline_mismatches+=!exact(ha,hb);
    bool response_mismatch=false;
    for (int k=0;k<3;++k) {
      if (!std::isfinite(a[k]) || !std::isfinite(ha[k]))
        return refuse("nonfinite_reference");
      max_abs=std::max(max_abs,std::abs(double(a[k])-double(b[k])));
      max_baseline_abs=std::max(max_baseline_abs,std::abs(double(ha[k])-double(hb[k])));
      const double delta_ccg=double(a[k])-double(ha[k]);
      const double delta_mesh=double(b[k])-double(hb[k]);
      response_mismatch|=delta_ccg!=delta_mesh;
      max_response_abs=std::max(max_response_abs,std::abs(delta_ccg-delta_mesh));
    }
    response_mismatches+=response_mismatch;
    if (!exact(a,b)) {
      ++mismatched_slots;
      mismatch_vertices[vertex]=1;
      unchanged_mismatches+=!ccg_changed && !mesh_changed;
      shared_mismatches+=aliases[vertex]>1;
      if (first_slot<0) first_slot=slot;
    }
  }
  std::printf("[BSE_SYM02_B4_ATTRIBUTION] route=%s baseline_mismatch_slots=%d response_mismatch_slots=%d unchanged_mismatch_slots=%d mismatch_vertices=%d changed_ccg_slots=%d changed_mesh_slots=%d max_baseline_abs=%.17g max_response_abs=%.17g publish=0 authority=0\n",
              render?"RENDER":"OBJECT",baseline_mismatches,response_mismatches,
              unchanged_mismatches,int(std::count(mismatch_vertices.begin(),mismatch_vertices.end(),uint8_t(1))),
              changed_ccg_slots,changed_mesh_slots,max_baseline_abs,max_response_abs);
  std::printf("[BSE_SYM02_EVAL_CONTEXT] route=%s render_flag=%d level=3 topology_exact=1 publish=0 authority=0\n",
              render?"RENDER":"OBJECT",int(bool(ctx.flag & MOD_APPLY_RENDER)));
  std::printf("[BSE_SYM02_OBJECT_ORACLE] result=%s vertices=%d faces=%d samples=%d changed_vertices=%d mismatch_slots=%d shared_mismatch_slots=%d first_slot=%d max_abs=%.17g publish=0 authority=0\n",
              !changed_vertices?"VACUOUS":mismatched_slots?"MISMATCH":"EXACT",
              full->verts_num,full->faces_num,40*area,changed_vertices,mismatched_slots,
              shared_mismatches,first_slot,max_abs);
  std::fflush(stdout);
}
catch (...) {
  std::printf("[BSE_SYM02_OBJECT_ORACLE] result=REFUSED reason=exception publish=0 authority=0\n");
  std::fflush(stdout);
}

static Mesh *modify_mesh(ModifierData *md, const ModifierEvalContext *ctx, Mesh *mesh)
{
  blender::bke::sculpt_cold_v01::Scope cold_trace("multires.modify_mesh", ctx->object);
  /* LAYER_VISIBLE_EVAL_TRACE_V2 */
  const char *layer_trace_env = std::getenv("BLENDER_LAYER_RESP_TRACE");
  const bool layer_trace = layer_trace_env && layer_trace_env[0] && layer_trace_env[0] != '0';
  const double layer_eval_start = layer_trace ? BLI_time_now_seconds() : 0.0;
  BLI_SCOPED_DEFER([&]() {
    if (layer_trace) {
      std::printf("[MULTIRES_MODIFIER_EVAL] sculpt=%d total=%.3fms\n",
                  int((ctx->object->mode & OB_MODE_SCULPT) != 0),
                  (BLI_time_now_seconds() - layer_eval_start) * 1000.0);
    }
  });
  if (blender::bke::sculpt_cold_v01::path()) {
    blender::bke::sculpt_cold_v01::event("MODIFIER_INPUT", "object=%p modifier=%p mesh=%p mode=%d flags=%d recalc=%u",
      static_cast<void *>(ctx->object), static_cast<void *>(md), static_cast<void *>(mesh),
      int(ctx->object->mode), int(ctx->flag), unsigned(ctx->object->id.recalc));
  }
  Mesh *result = mesh;
#if !defined(WITH_OPENSUBDIV)
  BKE_modifier_set_error(ctx->object, md, "Disabled, built without OpenSubdiv");
  return result;
#endif
  MultiresModifierData *mmd = reinterpret_cast<MultiresModifierData *>(md);
  /* Explicit disposable evaluation only. Keep the existing corrected
   * Separate refusal and all production modifier paths unchanged. */
  const char *mesh_probe = std::getenv("BLENDER_MULTIRES_SEPARATE_MESH_EVAL_V01");
  if (G.background && mesh_probe &&
      mesh_probe[0] >= '1' && mesh_probe[0] <= '4' && mesh_probe[1] == '\0' &&
      std::strcmp(mmd->modifier.name, "BSE_SEPARATE_CORRECTED_FIXTURE") == 0 &&
      bke::multires_layers::correction_stage_present(*mmd))
  {
    /* E5F2A: only admit the exact separated child layout with its own
     * independent opt-in. The original D5 source path is unchanged. */
    const char *child_probe = std::getenv("BLENDER_MULTIRES_SEPARATE_CHILD_MESH_V01");
    const bool child = child_probe && child_probe[0] == '1' && child_probe[1] == '\0' &&
                       mesh->faces_num == 4 && mesh->corners_num == 16;
    if (Mesh *evaluated = separate_corrected_mesh_eval_probe(
            *mmd, *ctx, *mesh, int(mesh_probe[0] - '0'), child)) {
      return evaluated;
    }
    BKE_modifier_set_error(ctx->object, md, "Separate corrected Object mesh parity probe refused");
    std::printf("[BSE_SEPARATE_MESH_EVAL] result=REFUSED publish=0\n");
    std::fflush(stdout);
    return result;
  }
  /* A saved pilot file must not silently display High-only geometry in
   * an unadmitted process. Q08 dormant IO markers remain unchanged. */
  if (q09_fixture_name(*mmd) && bke::multires_layers::correction_stage_present(*mmd) &&
      !q09_corrected_fixture(*mmd)) {
    BKE_modifier_set_error(ctx->object, md, "Q09 corrected fixture requires its isolated pilot");
    return result;
  }
  Mesh *cage_copy = nullptr;
  bool use_base_deltas = false;
  for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
    /* Match base_deltas_apply's admission exactly. A visible layer with
     * ineffective strength does not require a private evaluated cage.
     * Keep malformed effective descriptors in the validation path instead
     * of silently treating them as absent. */
    if ((layer.base_deltas || layer.base_verts_num != 0) &&
        bke::multires_layers::is_effective(layer)) {
      use_base_deltas = true;
      break;
    }
  }
  if (use_base_deltas && !((ctx->object->mode & OB_MODE_SCULPT) &&
                          (mmd->flags & eMultiresModifierFlag_UseSculptBaseMesh))) {
    cage_copy = BKE_mesh_copy_for_eval(*mesh);
    if (!bke::multires_layers::base_deltas_apply(*mmd, cage_copy->vert_positions_for_write())) {
      BKE_id_free(nullptr, cage_copy);
      BKE_modifier_set_error(ctx->object, md, "Invalid L0 layer data; base mesh retained");
      return result;
    }
    cage_copy->tag_positions_changed();
    mesh = cage_copy;
    result = mesh;
  }
  BLI_SCOPED_DEFER([&]() {
    if (cage_copy && result != cage_copy) {
      BKE_id_free(nullptr, cage_copy);
    }
  });
  bke::subdiv::Settings subdiv_settings;
  BKE_multires_subdiv_settings_init(&subdiv_settings, mmd);
  const Scene *scene = DEG_get_evaluated_scene(ctx->depsgraph);
  const bool use_render = ctx->flag & MOD_APPLY_RENDER;
  const bool ignore_simplify = ctx->flag & MOD_APPLY_IGNORE_SIMPLIFY;
  if (subdiv_settings.level == 0 ||
      multires_get_level(scene, ctx->object, mmd, use_render, ignore_simplify) == 0) {
    /* This early return bypasses subdiv_descriptor_ensure, which normally
     * evicts the topology-only Sculpt cache on a non-CCG evaluation. */
    if (m05_release_idle_caches_enabled()) {
      auto *runtime = static_cast<MultiresRuntimeData *>(mmd->modifier.runtime);
      if (runtime && runtime->retained_cpu_topology) {
        bke::subdiv::free(runtime->retained_cpu_topology);
        runtime->retained_cpu_topology = nullptr;
      }
    }
    if (const MultiresModifierData *source = polypaint_mesh_color_source(*mmd, *ctx, *mesh)) {
      if (!cage_copy) {
        cage_copy = BKE_mesh_copy_for_eval(*mesh);
        result = cage_copy;
      }
      polypaint_evaluated_mesh_color(*source, *mesh, *result, nullptr, nullptr);
    }
    if (mmd->sculpt_shrinkwrap_enabled && mmd->sculpt_shrinkwrap_target &&
        !((ctx->object->mode & OB_MODE_SCULPT) &&
          (mmd->flags & eMultiresModifierFlag_UseSculptBaseMesh))) {
      if (!cage_copy) {
        cage_copy = BKE_mesh_copy_for_eval(*mesh);
        result = cage_copy;
      }
      bke::multires_layers::shrinkwrap_mesh(ctx->depsgraph, *ctx->object, *mmd, *result);
    }
    return result;
  }
  MultiresRuntimeData *runtime_data = multires_ensure_runtime(mmd);
  const double descriptor_start = layer_trace ? BLI_time_now_seconds() : 0.0;
  blender::bke::sculpt_cold_v01::event("SUBDIV_DESCRIPTOR", "modifier=%p cached=%p", static_cast<void *>(md),
    static_cast<void *>(runtime_data->subdiv));
  const bool for_cpu_ccg = (ctx->object->mode & OB_MODE_SCULPT) &&
                           !(ctx->flag & (MOD_APPLY_ORCO | MOD_APPLY_RENDER)) &&
                           !(mmd->flags & eMultiresModifierFlag_UseSculptBaseMesh);
  bke::subdiv::Subdiv *subdiv = subdiv_descriptor_ensure(
      mmd, &subdiv_settings, mesh, for_cpu_ccg);
  cold_trace.mark("descriptor_and_input_setup");
  if (layer_trace) {
    std::printf("[MULTIRES_DESCRIPTOR] faces=%d corners=%d total=%.3fms\n",
                mesh->faces_num, mesh->corners_num,
                (BLI_time_now_seconds() - descriptor_start) * 1000.0);
  }
  if (subdiv == nullptr) {
    /* Happens on bad topology, also on empty input mesh. */
    return result;
  }
  const bool use_clnors = mmd->flags & eMultiresModifierFlag_UseCustomNormals &&
                          mesh->normals_domain() == bke::MeshNormalDomain::Corner;
  /* NOTE: Orco needs final coordinates on CPU side, which are expected to be
   * accessible via mesh vertices. For this reason we do not evaluate multires to
   * grids when orco is requested. */
  const bool for_orco = (ctx->flag & MOD_APPLY_ORCO) != 0;
  /* Needed when rendering or baking will in sculpt mode. */
  const bool for_render = (ctx->flag & MOD_APPLY_RENDER) != 0;

  const bool sculpt_base_mesh = mmd->flags & eMultiresModifierFlag_UseSculptBaseMesh;

  if (q09_corrected_fixture(*mmd) && bke::multires_layers::correction_stage_present(*mmd) &&
      (!(ctx->object->mode & OB_MODE_SCULPT) || for_orco || for_render || sculpt_base_mesh)) {
    const char *object_oracle=std::getenv("BSE_SYM02_OBJECT_ORACLE");
    if (object_oracle && std::strcmp(object_oracle,"1")==0 && !for_render && !for_orco) {
      sym02_corrected_object_oracle(*mmd,*ctx,*mesh,false);
    }
    else if (object_oracle && std::strcmp(object_oracle,"RENDER")==0 && for_render && !for_orco) {
      sym02_corrected_object_oracle(*mmd,*ctx,*mesh,true);
    }
    BKE_modifier_set_error(ctx->object, md, "Q09 corrected fixture supports exact Sculpt CCG only");
    return result;
  }

  if ((ctx->object->mode & OB_MODE_SCULPT) && !for_orco && !for_render && !sculpt_base_mesh) {
    /* NOTE: CCG takes ownership over Subdiv. */
    result = multires_as_ccg(mmd, ctx, mesh, subdiv);
    if (!result) {
      BKE_modifier_set_error(ctx->object, md, "Multires grid evaluation failed; coarse mesh retained");
      /* Keep the fallback in result for the cage_copy scope guard. No new
       * SculptSession view is published on this failure path. */
      result = mesh;
      return result;
    }
    if (!result->runtime->subdiv_ccg) {
      return result;
    }
    /* A visible L0 layer can make the evaluator borrow from a private
     * cage_copy instead of the persistent input Mesh. Do not let the
     * scope guard free that Mesh while the CCG still references it. */
    if (cage_copy && result != cage_copy) {
      BLI_assert(mesh == cage_copy);
      BLI_assert(!cage_copy->runtime->subdiv_ccg);
      BLI_assert(!result->runtime->subdiv_ccg->owned_l0_evaluation_cage);
      result->runtime->subdiv_ccg->owned_l0_evaluation_cage = cage_copy;
      cage_copy = nullptr;
    }
    result->runtime->subdiv_ccg_tot_level = mmd->totlvl;
    /* Prepare L0 propagation for the active layer as part of CCG creation
     * (Subdivide, level change, file load), not at every Smooth stroke. */
    if (const MultiresSculptLayer *layer = bke::multires_layers::active(*mmd)) {
      if (bke::multires_layers::is_effective(*layer) && layer->base_deltas) {
        const bke::multires_layers::SmoothL0Reference *reference = nullptr;
        bke::multires_layers::smooth_l0_reference_prepare(
            *layer, *mesh, *result->runtime->subdiv_ccg, reference);
      }
    }
    /* TODO(sergey): Usually it is sculpt stroke's update variants which
     * takes care of this, but is possible that we need this before the
     * stroke: i.e. when exiting blender right after stroke is done.
     * Annoying and not so much black-boxed as far as sculpting goes, and
     * surely there is a better way of solving this. */
    if (ctx->object->runtime->sculpt_session != nullptr) {
      SculptSession *sculpt_session = ctx->object->runtime->sculpt_session;
      sculpt_session->multires_bind_ccg_view(result->runtime->subdiv_ccg.get());
      sculpt_session->multires_modifier = mmd;
    }
    if (q09_corrected_fixture(*mmd) && bke::multires_layers::correction_stage_present(*mmd)) {
      const auto &published = *result->runtime->subdiv_ccg;
      const SculptSession *session = ctx->object->runtime->sculpt_session;
      const bool bound = session && session->subdiv_ccg == &published &&
                         session->multires_ccg_view_valid() &&
                         session->multires_modifier == mmd;
      std::printf("[RC2_Q09_VIEW] samples=%lld level=%d session_bound=%d scalar=%d\n",
                  static_cast<long long>(published.positions.size()), published.level,
                  int(bound), int(published.subdiv && published.subdiv->rc2_force_scalar));
      std::fflush(stdout);
    }
    // bke::subdiv::stats_print(&subdiv->stats);
  }
  else {
    if (use_clnors) {
      void *data = CustomData_add_layer(
          &mesh->corner_data, CD_NORMAL, CD_CONSTRUCT, mesh->corners_num);
      memcpy(data, mesh->corner_normals().data(), mesh->corner_normals().size_in_bytes());
    }

    result = multires_as_mesh(mmd, ctx, mesh, subdiv);

    if (use_clnors) {
      bke::mesh_set_custom_normals_normalized(
          *result,
          {static_cast<float3 *>(CustomData_get_layer_for_write(
               &result->corner_data, CD_NORMAL, result->corners_num)),
           result->corners_num});
      CustomData_free_layers(&result->corner_data, CD_NORMAL);
    }
    // bke::subdiv::stats_print(&subdiv->stats);
    if (subdiv != runtime_data->subdiv) {
      bke::subdiv::free(subdiv);
    }
  }
  return result;
}

static void deform_matrices(ModifierData *md,
                            const ModifierEvalContext *ctx,
                            Mesh *mesh,
                            MutableSpan<float3> positions,
                            MutableSpan<float3x3> /*matrices*/)

{
#if !defined(WITH_OPENSUBDIV)
  BKE_modifier_set_error(ctx->object, md, "Disabled, built without OpenSubdiv");
  return;
#endif

  MultiresModifierData *mmd = reinterpret_cast<MultiresModifierData *>(md);

  if (q09_fixture_name(*mmd) && bke::multires_layers::correction_stage_present(*mmd)) {
    BKE_modifier_set_error(ctx->object, md, "Q09 corrected fixture does not admit deform matrices");
    return;
  }
  bke::subdiv::Settings subdiv_settings;
  BKE_multires_subdiv_settings_init(&subdiv_settings, mmd);
  if (subdiv_settings.level == 0) {
    return;
  }

  SubdivToCCGSettings ccg_settings;
  multires_ccg_settings_init(&ccg_settings, mmd, ctx, mesh);
  if (ccg_settings.resolution < 3) {
    return;
  }

  MultiresRuntimeData *runtime_data = multires_ensure_runtime(mmd);
  bke::subdiv::Subdiv *subdiv = subdiv_descriptor_ensure(mmd, &subdiv_settings, mesh);
  if (subdiv == nullptr) {
    /* Happens on bad topology, also on empty input mesh. */
    return;
  }
  bke::subdiv::displacement_attach_from_multires(
      subdiv, mesh, mmd, multires_texture_mapping_matrix(*mmd, *ctx->object));
  bke::subdiv::deform_coarse_vertices(subdiv, mesh, positions);
  if (m05_release_idle_caches_enabled()) {
    bke::subdiv::displacement_detach(subdiv);
  }
  if (subdiv != runtime_data->subdiv) {
    bke::subdiv::free(subdiv);
  }
}

static void panel_draw(const bContext *C, Panel *panel)
{
  ui::Layout &layout = *panel->layout;

  PointerRNA *ptr = modifier_panel_get_property_pointers(panel, nullptr);
  MultiresModifierData *mmd = static_cast<MultiresModifierData *>(ptr->data);

  layout.use_property_split_set(true);

  ui::Layout &col = layout.column(true);
  col.prop(ptr, "levels", UI_ITEM_NONE, IFACE_("Levels Viewport"), ICON_NONE);
  col.prop(ptr, "sculpt_levels", UI_ITEM_NONE, IFACE_("Sculpt"), ICON_NONE);
  col.prop(ptr, "render_levels", UI_ITEM_NONE, IFACE_("Render"), ICON_NONE);

  const bool is_sculpt_mode = CTX_data_active_object(C)->mode & OB_MODE_SCULPT;
  ui::Block *block = layout.block();
  block_lock_set(block, !is_sculpt_mode, N_("Sculpt Base Mesh"));
  col.prop(ptr, "use_sculpt_base_mesh", UI_ITEM_NONE, IFACE_("Sculpt Base Mesh"), ICON_NONE);
  block_lock_clear(block);

  layout.prop(ptr, "show_only_control_edges", UI_ITEM_NONE, std::nullopt, ICON_NONE);

  /* Persistent sculpt layers. Keep this compact in the modifier panel; the same data is also
   * exposed through RNA for scripts and for a future dedicated Sculpt Layers editor. */
  {
    layout.separator();
    layout.label(IFACE_("Sculpt Layers"), ICON_MOD_MULTIRES);

    /* Shape Key style: one framed stack with a compact vertical tool strip. */
    ui::Layout &list_row = layout.row(false);
    ui::Layout &list_box = list_row.box().column(true);
    ui::Layout &layer_tools = list_row.column(true);
    layer_tools.op("SCULPT_OT_multires_layer_add", "", ICON_ADD);
    layer_tools.op("SCULPT_OT_multires_layer_delete", "", ICON_REMOVE);
    layer_tools.separator();
    layer_tools.op("SCULPT_OT_multires_layer_duplicate", "", ICON_DUPLICATE);
    layer_tools.separator();
    PointerRNA move_up = layer_tools.op("SCULPT_OT_multires_layer_move", "", ICON_TRIA_UP);
    RNA_enum_set(&move_up, "direction", -1);
    PointerRNA move_down = layer_tools.op("SCULPT_OT_multires_layer_move", "", ICON_TRIA_DOWN);
    RNA_enum_set(&move_down, "direction", 1);
    layer_tools.separator();
    layer_tools.op("SCULPT_OT_multires_layer_group_create", "", ICON_FILE_FOLDER);
    layer_tools.op("SCULPT_OT_multires_layer_group_remove", "", ICON_REMOVE);

    int last_sculpt_group_id = 0;
    for (int i = 0; i < mmd->sculpt_layers.count(); i++) {
      MultiresSculptLayer *layer = static_cast<MultiresSculptLayer *>(
          BLI_findlink(&mmd->sculpt_layers, i));
      if (layer == nullptr) {
        continue;
      }
      if (layer->group_id != 0 && layer->group_id != last_sculpt_group_id) {
        const bool group_hidden =
            (layer->group_flag & MULTIRES_SCULPT_LAYER_GROUP_HIDDEN) != 0;
        const bool group_collapsed =
            (layer->group_flag & MULTIRES_SCULPT_LAYER_GROUP_COLLAPSED) != 0;

        ui::Layout &group_row = list_box.row(true);
        PointerRNA collapse_ptr = group_row.op(
            "SCULPT_OT_multires_layer_group_collapse",
            "",
            group_collapsed ? ICON_TRIA_RIGHT : ICON_TRIA_DOWN);
        RNA_int_set(&collapse_ptr, "group_id", layer->group_id);

        PointerRNA rename_ptr = group_row.op(
            "SCULPT_OT_multires_layer_group_rename",
            layer->group_name[0] ? layer->group_name : IFACE_("Group"),
            ICON_FILE_FOLDER);
        RNA_int_set(&rename_ptr, "group_id", layer->group_id);
        RNA_string_set(&rename_ptr,
                       "name",
                       layer->group_name[0] ? layer->group_name : IFACE_("Group"));

        PointerRNA group_up_ptr = group_row.op(
            "SCULPT_OT_multires_layer_group_move", "", ICON_TRIA_UP);
        RNA_int_set(&group_up_ptr, "group_id", layer->group_id);
        RNA_enum_set(&group_up_ptr, "direction", -1);
        PointerRNA group_down_ptr = group_row.op(
            "SCULPT_OT_multires_layer_group_move", "", ICON_TRIA_DOWN);
        RNA_int_set(&group_down_ptr, "group_id", layer->group_id);
        RNA_enum_set(&group_down_ptr, "direction", 1);

        PointerRNA visibility_ptr = group_row.op(
            "SCULPT_OT_multires_layer_group_visibility",
            "",
            group_hidden ? ICON_RESTRICT_VIEW_ON : ICON_RESTRICT_VIEW_OFF);
        RNA_int_set(&visibility_ptr, "group_id", layer->group_id);

        PointerRNA add_active_ptr = group_row.op(
            "SCULPT_OT_multires_layer_group_add_active",
            "",
            ICON_ADD);
        RNA_int_set(&add_active_ptr, "group_id", layer->group_id);

        PointerRNA dissolve_group_ptr = group_row.op(
            "SCULPT_OT_multires_layer_group_dissolve", "", ICON_X);
        RNA_int_set(&dissolve_group_ptr, "group_id", layer->group_id);
        PointerRNA delete_group_ptr = group_row.op(
            "SCULPT_OT_multires_layer_group_delete", "", ICON_TRASH);
        RNA_int_set(&delete_group_ptr, "group_id", layer->group_id);
      }

      last_sculpt_group_id = layer->group_id;
      if (layer->group_id != 0 &&
          (layer->group_flag & MULTIRES_SCULPT_LAYER_GROUP_COLLAPSED))
      {
        continue;
      }
      PointerRNA layer_ptr = RNA_pointer_create_discrete(
          &CTX_data_active_object(C)->id, RNA_MultiresSculptLayer, layer);
      ui::Layout &row = list_box.row(true);
      if (layer->group_id != 0) {
        row.separator_spacer();
      }
      PointerRNA op_ptr = row.op("SCULPT_OT_multires_layer_set_active",
                                 "",
                                 i == mmd->sculpt_layer_active ? ICON_RADIOBUT_ON :
                                                                  ICON_RADIOBUT_OFF);
      RNA_int_set(&op_ptr, "index", i);
      row.prop(&layer_ptr, "visible", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      row.prop(&layer_ptr, "name", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      row.prop(&layer_ptr, "strength", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      if (layer->group_id != 0) {
        PointerRNA remove_group_ptr = row.op(
            "SCULPT_OT_multires_layer_group_remove", "", ICON_X);
        RNA_int_set(&remove_group_ptr, "index", i);
      }
      PointerRNA solo_ptr = row.op("SCULPT_OT_multires_layer_solo",
                                   "",
                                   ICON_RESTRICT_VIEW_OFF);
      RNA_int_set(&solo_ptr, "index", i);
    }

    ui::Layout &actions = layout.column(true);
    actions.op("SCULPT_OT_multires_layer_commit", IFACE_("Commit Pending Changes"), ICON_NONE);
    actions.op("SCULPT_OT_multires_layer_snapshot", IFACE_("Create Hidden Copy"), ICON_DUPLICATE);
    ui::Layout &merge_row = actions.row(true);
    merge_row.op("SCULPT_OT_multires_layer_merge", IFACE_("Merge Down"), ICON_TRIA_DOWN);
    merge_row.op("SCULPT_OT_multires_layer_flatten", IFACE_("Flatten"), ICON_NONE);
    actions.op("SCULPT_OT_multires_base_capture", IFACE_("Bake Visible into Base..."), ICON_NONE);

    if (const MultiresSculptLayer *active = bke::multires_layers::active(*mmd)) {
      const bool editing_base =
          (mmd->flags & eMultiresModifierFlag_UseSculptBaseMesh) != 0 ||
          !bke::multires_layers::base_has_visible_layers(*mmd);
      if (!editing_base && (!(active->flag & MULTIRES_SCULPT_LAYER_VISIBLE) ||
                            !std::isfinite(active->strength) ||
                            std::abs(active->strength) < 1e-6f ||
                            mmd->sculptlvl > mmd->totlvl))
      {
        layout.label(IFACE_("Active layer needs visibility, non-zero strength and a valid level"),
                     ICON_ERROR);
      }
    }
  }

  modifier_error_message_draw(layout, ptr);
}

static void subdivisions_panel_draw(const bContext * /*C*/, Panel *panel)
{
  ui::Layout &layout = *panel->layout;

  PointerRNA ob_ptr;
  PointerRNA *ptr = modifier_panel_get_property_pointers(panel, &ob_ptr);

  layout.enabled_set(RNA_enum_get(&ob_ptr, "mode") != OB_MODE_EDIT);

  MultiresModifierData *mmd = static_cast<MultiresModifierData *>(ptr->data);

  /**
   * Changing some of the properties can not be done once there is an
   * actual displacement stored for this multi-resolution modifier.
   * This check will disallow changes for those properties.
   * This check is a bit stupid but it should be sufficient for the usual
   * multi-resolution usage. It might become less strict and only disallow
   * modifications if there is CD_MDISPS layer, or if there is actual
   * non-zero displacement, but such checks will be too slow to be done
   * on every redraw.
   */

  PointerRNA op_ptr;
  op_ptr = layout.op("OBJECT_OT_multires_subdivide",
                     IFACE_("Subdivide"),
                     ICON_NONE,
                     wm::OpCallContext::ExecDefault,
                     UI_ITEM_NONE);
  RNA_enum_set(&op_ptr, "mode", int8_t(MultiresSubdivideModeType::CatmullClark));
  RNA_string_set(&op_ptr, "modifier", reinterpret_cast<ModifierData *>(mmd)->name);

  ui::Layout &row = layout.row(false);
  op_ptr = row.op("OBJECT_OT_multires_subdivide",
                  IFACE_("Simple"),
                  ICON_NONE,
                  wm::OpCallContext::ExecDefault,
                  UI_ITEM_NONE);
  RNA_enum_set(&op_ptr, "mode", int8_t(MultiresSubdivideModeType::Simple));
  RNA_string_set(&op_ptr, "modifier", reinterpret_cast<ModifierData *>(mmd)->name);
  op_ptr = row.op("OBJECT_OT_multires_subdivide",
                  IFACE_("Linear"),
                  ICON_NONE,
                  wm::OpCallContext::ExecDefault,
                  UI_ITEM_NONE);
  RNA_enum_set(&op_ptr, "mode", int8_t(MultiresSubdivideModeType::Linear));
  RNA_string_set(&op_ptr, "modifier", reinterpret_cast<ModifierData *>(mmd)->name);

  layout.separator();

  layout.op("OBJECT_OT_multires_unsubdivide", IFACE_("Unsubdivide"), ICON_NONE);
  layout.op("OBJECT_OT_multires_higher_levels_delete", IFACE_("Delete Higher"), ICON_NONE);
}

static void shape_panel_draw(const bContext * /*C*/, Panel *panel)
{
  ui::Layout &layout = *panel->layout;

  PointerRNA ob_ptr;
  PointerRNA *ptr = modifier_panel_get_property_pointers(panel, &ob_ptr);
  const auto *mmd = static_cast<const MultiresModifierData *>(ptr->data);

  layout.enabled_set(RNA_enum_get(&ob_ptr, "mode") != OB_MODE_EDIT);

  PointerRNA op_ptr;
  ui::Layout *row = &layout.row(false);
  row->op("OBJECT_OT_multires_reshape", IFACE_("Reshape"), ICON_NONE);

  row = &layout.row(false);
  op_ptr = row->op("OBJECT_OT_multires_base_apply", IFACE_("Apply Base"), ICON_NONE);
  RNA_boolean_set(&op_ptr, "apply_heuristic", true);
  if (mmd->sculpt_layers.is_empty()) {
    op_ptr = row->op("OBJECT_OT_multires_base_apply", IFACE_("Conform Base"), ICON_NONE);
    RNA_boolean_set(&op_ptr, "apply_heuristic", false);
  }
  else {
    /* Both targets share the layer-preserving rebase. Keep their fitting choices explicit,
     * and route Base through that rebase instead of the layer-rejecting legacy operator. */
    ui::Layout &col = layout.column(false);
    col.enabled_set(RNA_enum_get(&ob_ptr, "mode") == OB_MODE_OBJECT);
    col.label(IFACE_("Conform — Preserve Layers (Experimental)"), ICON_NONE);
    op_ptr = col.op("OBJECT_OT_multires_conform_layers", IFACE_("Conform Base"), ICON_NONE);
    if (op_ptr.type != nullptr && op_ptr.data != nullptr) {
      RNA_boolean_set(&op_ptr, "include_visible_layers", false);
    }
    op_ptr = col.op(
        "OBJECT_OT_multires_conform_layers", IFACE_("Conform Layer-Aware"), ICON_NONE);
    if (op_ptr.type != nullptr && op_ptr.data != nullptr) {
      RNA_boolean_set(&op_ptr, "include_visible_layers", true);
    }
  }
}

static void generate_panel_draw(const bContext * /*C*/, Panel *panel)
{
  ui::Layout &layout = *panel->layout;

  PointerRNA *ptr = modifier_panel_get_property_pointers(panel, nullptr);
  MultiresModifierData *mmd = static_cast<MultiresModifierData *>(ptr->data);

  bool is_external = RNA_boolean_get(ptr, "is_external");

  if (mmd->totlvl == 0) {
    layout.op("OBJECT_OT_multires_rebuild_subdiv", IFACE_("Rebuild Subdivisions"), ICON_NONE);
  }

  ui::Layout &col = layout.column(false);
  ui::Layout *row = &col.row(false);
  if (is_external) {
    row->op("OBJECT_OT_multires_external_pack", IFACE_("Pack External"), ICON_NONE);
    col.use_property_split_set(true);
    row = &col.row(false);
    row->prop(ptr, "filepath", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  }
  else {
    col.op("OBJECT_OT_multires_external_save", IFACE_("Save External..."), ICON_NONE);
  }
}


static void displacement_panel_draw(const bContext * /*C*/, Panel *panel)
{
  ui::Layout &layout = *panel->layout;
  PointerRNA *ptr = modifier_panel_get_property_pointers(panel, nullptr);

  layout.use_property_split_set(true);
  layout.prop(ptr, "use_sculpt_displacement", UI_ITEM_NONE, std::nullopt, ICON_NONE);

  ui::Layout &col = layout.column(false);
  col.active_set(RNA_boolean_get(ptr, "use_sculpt_displacement"));
  col.prop(ptr, "sculpt_displacement_texture", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  col.prop(ptr, "sculpt_displacement_coords", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  const int mapping = RNA_enum_get(ptr, "sculpt_displacement_coords");
  if (mapping == 0) {
    col.prop(ptr, "sculpt_displacement_uv_layer", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  }
  else if (mapping == 3) {
    col.prop(ptr, "sculpt_displacement_coords_object", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    col.prop(ptr, "sculpt_displacement_coords_bone", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  }
  col.prop(ptr, "sculpt_displacement_strength", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  col.prop(ptr, "sculpt_displacement_midlevel", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  col.op("SCULPT_OT_multires_texture_displacement_bake",
         IFACE_("Bake to Active Sculpt Layer"),
         ICON_NONE);
}

static void advanced_panel_draw(const bContext * /*C*/, Panel *panel)
{
  ui::Layout &layout = *panel->layout;

  PointerRNA *ptr = modifier_panel_get_property_pointers(panel, nullptr);

  bool has_displacement = RNA_int_get(ptr, "total_levels") != 0;

  layout.use_property_split_set(true);

  layout.active_set(!has_displacement);

  layout.prop(ptr, "quality", UI_ITEM_NONE, std::nullopt, ICON_NONE);

  ui::Layout &col = layout.column(false);
  col.active_set(true);
  col.prop(ptr, "uv_smooth", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  col.prop(ptr, "boundary_smooth", UI_ITEM_NONE, std::nullopt, ICON_NONE);

  layout.prop(ptr, "use_creases", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  layout.prop(ptr, "use_custom_normals", UI_ITEM_NONE, std::nullopt, ICON_NONE);
}

static void polypaint_bake_panel_draw(const bContext *C, Panel *panel)
{
  ui::Layout &layout = *panel->layout;
  Scene *scene = CTX_data_scene(C);
  Object *object = CTX_data_active_object(C);
  if (scene == nullptr || object == nullptr || object->data == nullptr) {
    return;
  }

  PointerRNA scene_ptr = RNA_id_pointer_create(&scene->id);
  PointerRNA settings = RNA_pointer_get(&scene_ptr, "multires_polypaint_bake_internal");
  if (settings.data == nullptr) {
    layout.label(IFACE_("Polypaint bake controls unavailable"), ICON_INFO);
    return;
  }
  PointerRNA mesh_ptr = RNA_id_pointer_create(static_cast<ID *>(object->data));
  layout.use_property_split_set(true);
  layout.prop_search(&settings, "attribute", &mesh_ptr, "color_attributes", std::nullopt, ICON_NONE);
  layout.prop_search(&settings, "uv_map", &mesh_ptr, "uv_layers", std::nullopt, ICON_NONE);
  layout.prop(&settings, "resolution", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  layout.prop(&settings, "samples", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  layout.prop(&settings, "bake_mode", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  const bool all_tiles = RNA_enum_get(&settings, "bake_mode") == 1;
  if (all_tiles) {
    layout.prop(&settings, "save_series", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    if (RNA_boolean_get(&settings, "save_series")) {
      layout.prop(&settings, "output_dir", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      layout.prop(&settings, "output_name", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      layout.prop(&settings, "release_saved", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    }
    layout.op("MULTIRES_POLYPAINT_INTERNAL_OT_series", IFACE_("Bake UV Tiles"), ICON_RENDER_STILL);
  }
  else {
    layout.prop(&settings, "tile", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    layout.op("MULTIRES_POLYPAINT_INTERNAL_OT_bake", IFACE_("Bake Color to UV"), ICON_RENDER_STILL);
  }
  layout.prop(&settings, "margin", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  layout.separator();
  layout.prop(&settings, "image", UI_ITEM_NONE, IFACE_("Result"), ICON_IMAGE_DATA);
  ui::Layout &result = layout.row(true);
  result.op("MULTIRES_POLYPAINT_INTERNAL_OT_show", IFACE_("Show"), ICON_IMAGE_DATA);
  result.op("MULTIRES_POLYPAINT_INTERNAL_OT_save", IFACE_("Save PNG"), ICON_FILE_TICK);
}

static void shrinkwrap_panel_draw(const bContext * /*C*/, Panel *panel)
{
  ui::Layout &layout = *panel->layout;
  PointerRNA ob_ptr;
  PointerRNA *ptr = modifier_panel_get_property_pointers(panel, &ob_ptr);
  const ui::eUI_Item_Flag toggles_flag = ui::ITEM_R_TOGGLE | ui::ITEM_R_FORCE_BLANK_DECORATE;
  layout.use_property_split_set(true);
  layout.prop(ptr, "use_sculpt_shrinkwrap", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  ui::Layout &controls = layout.column(false);
  controls.active_set(RNA_boolean_get(ptr, "use_sculpt_shrinkwrap"));
  int wrap_method = RNA_enum_get(ptr, "sculpt_shrinkwrap_wrap_method");

  controls.prop(ptr, "sculpt_shrinkwrap_wrap_method", UI_ITEM_NONE, std::nullopt, ICON_NONE);

  if (ELEM(wrap_method,
           MOD_SHRINKWRAP_PROJECT,
           MOD_SHRINKWRAP_NEAREST_SURFACE,
           MOD_SHRINKWRAP_TARGET_PROJECT))
  {
    controls.prop(ptr, "sculpt_shrinkwrap_wrap_mode", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  }

  if (wrap_method == MOD_SHRINKWRAP_PROJECT) {
    controls.prop(ptr, "sculpt_shrinkwrap_project_limit", UI_ITEM_NONE, IFACE_("Limit"), ICON_NONE);
    controls.prop(ptr, "sculpt_shrinkwrap_subsurf_levels", UI_ITEM_NONE, std::nullopt, ICON_NONE);

    ui::Layout *col = &controls.column(false);
    ui::Layout &row = col->row(true, IFACE_("Axis"));
    row.prop(ptr, "sculpt_shrinkwrap_use_project_x", toggles_flag, std::nullopt, ICON_NONE);
    row.prop(ptr, "sculpt_shrinkwrap_use_project_y", toggles_flag, std::nullopt, ICON_NONE);
    row.prop(ptr, "sculpt_shrinkwrap_use_project_z", toggles_flag, std::nullopt, ICON_NONE);

    col->prop(ptr, "sculpt_shrinkwrap_use_negative_direction", UI_ITEM_NONE, std::nullopt, ICON_NONE);
    col->prop(ptr, "sculpt_shrinkwrap_use_positive_direction", UI_ITEM_NONE, std::nullopt, ICON_NONE);

    controls.prop(ptr, "sculpt_shrinkwrap_cull_face", ui::ITEM_R_EXPAND, std::nullopt, ICON_NONE);
    col = &controls.column(false);
    col->active_set(RNA_boolean_get(ptr, "sculpt_shrinkwrap_use_negative_direction") &&
                    RNA_enum_get(ptr, "sculpt_shrinkwrap_cull_face") != 0);
    col->prop(ptr, "sculpt_shrinkwrap_use_invert_cull", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  }

  controls.prop(ptr, "sculpt_shrinkwrap_target", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  if (wrap_method == MOD_SHRINKWRAP_PROJECT) {
    controls.prop(ptr, "sculpt_shrinkwrap_auxiliary_target", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  }
  controls.prop(ptr, "sculpt_shrinkwrap_offset", UI_ITEM_NONE, std::nullopt, ICON_NONE);

  modifier_vgroup_ui(controls, ptr, &ob_ptr, "sculpt_shrinkwrap_vertex_group", "sculpt_shrinkwrap_invert_vertex_group", std::nullopt);

  controls.prop(ptr, "sculpt_shrinkwrap_strength", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  controls.op("SCULPT_OT_multires_shrinkwrap_bake", IFACE_("Bake to Active Sculpt Layer"), ICON_NONE);
}

static void panel_register(ARegionType *region_type)
{
  PanelType *panel_type = modifier_panel_register(region_type, eModifierType_Multires, panel_draw);
  modifier_subpanel_register(
      region_type, "subdivide", "Subdivision", nullptr, subdivisions_panel_draw, panel_type);
  modifier_subpanel_register(region_type, "shape", "Shape", nullptr, shape_panel_draw, panel_type);
  modifier_subpanel_register(
      region_type, "generate", "Generate", nullptr, generate_panel_draw, panel_type);
  modifier_subpanel_register(region_type,
                             "texture_displacement",
                             "Texture Displacement",
                             nullptr,
                             displacement_panel_draw,
                             panel_type);
  modifier_subpanel_register(
      region_type, "advanced", "Advanced", nullptr, advanced_panel_draw, panel_type);
  modifier_subpanel_register(region_type,
                             "polypaint_bake",
                             "Polypaint Bake",
                             nullptr,
                             polypaint_bake_panel_draw,
                             panel_type);
  modifier_subpanel_register(
      region_type, "shrinkwrap", "Shrinkwrap", nullptr, shrinkwrap_panel_draw, panel_type);
}

ModifierTypeInfo modifierType_Multires = {
    /*idname*/ "Multires",
    /*name*/ N_("Multires"),
    /*struct_name*/ "MultiresModifierData",
    /*struct_size*/ sizeof(MultiresModifierData),
    /*srna*/ &RNA_MultiresModifier,
    /*type*/ ModifierTypeType::Constructive,
    /*flags*/ eModifierTypeFlag_AcceptsMesh | eModifierTypeFlag_SupportsMapping |
        eModifierTypeFlag_RequiresOriginalData,
    /*icon*/ ICON_MOD_MULTIRES,

    /*copy_data*/ copy_data,

    /*deform_verts*/ nullptr,
    /*deform_matrices*/ deform_matrices,
    /*deform_verts_EM*/ nullptr,
    /*deform_matrices_EM*/ nullptr,
    /*modify_mesh*/ modify_mesh,
    /*modify_geometry_set*/ nullptr,

    /*init_data*/ init_data,
    /*required_data_mask*/ required_data_mask,
    /*free_data*/ free_data,
    /*is_disabled*/ nullptr,
    /*update_depsgraph*/ update_depsgraph,
    /*depends_on_time*/ depends_on_time,
    /*depends_on_normals*/ nullptr,
    /*foreach_ID_link*/ foreach_ID_link,
    /*foreach_tex_link*/ foreach_tex_link,
    /*free_runtime_data*/ free_runtime_data,
    /*panel_register*/ panel_register,
    /*blend_write*/ blend_write,
    /*blend_read*/ blend_read,
    /*foreach_cache*/ nullptr,
    /*foreach_working_space_color*/ nullptr,
};

}  // namespace blender
