/* SPDX-FileCopyrightText: 2007 by Nicholas Bishop. All rights reserved.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 */

#include "MEM_guardedalloc.h"

#include <cstdio>
#include <atomic>

/* for reading old multires */
#define DNA_DEPRECATED_ALLOW

#include "DNA_key_types.h"
#include "DNA_mesh_types.h"
#include "DNA_meshdata_types.h"
#include "DNA_object_types.h"
#include "DNA_scene_types.h"
#include "DNA_texture_types.h"

#include "BLI_bitmap.h"
#include "BLI_bit_span.hh"
#include "BLI_index_mask.hh"
#include "BLI_listbase.h"
#include "BLI_math_geom.h"
#include "BLI_math_matrix.h"
#include "BLI_math_vector.h"
#include "BLI_math_vector.hh"
#include "BLI_bounds.hh"
#include "BLI_path_utils.hh"
#include "BLI_string.h"
#include "BLI_task.h"
#include "BLI_task.hh"
#include "BLI_threads.h"
#include "BLI_time.h"
#include "BLI_system.h"
#include "BLI_vector_set.hh"
#include "BLI_vector.hh"
#include "BLI_memory_utils.hh"
#include "BKE_lib_id.hh"

#include "BKE_ccg.hh"
#include "BKE_editmesh.hh"
#include "BKE_mesh.h"
#include "BKE_mesh_runtime.hh"
#include "BKE_mesh_types.hh"
#include "BKE_modifier.hh"
#include "BKE_multires.hh"
#include "BKE_multires_mask_preflight.hh"
#include "BKE_multires_fine_mask_delta.hh"
#include "BKE_shape_key_value_transaction.hh"
#include "BKE_key.hh"
#include "BKE_multires_writer_scope.hh"
#include "BKE_sculpt_cold_start_profile.hh"
#include "multires_layer_cache_budget.hh"
#include "multires_weight_multi_cache_v01.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BKE_sculpt_facesets_visibility_rc2.hh"
#include "BKE_paint.hh"
#include "BKE_paint_bvh.hh"
#include "BKE_scene.hh"
#include "BKE_subdiv_ccg.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_eval.hh"
#include "BKE_texture.h"
#include "multires_reshape.hh"

#include "BKE_object.hh"
#include "BKE_action.hh"
#include "DNA_action_types.h"
#include "BLI_math_matrix.hh"

#include "DEG_depsgraph.hh"
#include "DEG_depsgraph_query.hh"

#include "RE_texture.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>
#include <utility>
#include "BKE_multires_grid_fingerprint.hh"
#include "BKE_multires_reconstruction_audit.hh"
#include "BKE_multires_xperf_normal_band.hh"
#include "BKE_multires_xperf_native_normals.hh"
#include "BKE_multires_xperf_normal_hybrid.hh"
#include "BKE_multires_xperf_normal_tile.hh"
#include "BKE_multires_canonical_seam_perf06.hh"
#include "BKE_multires_seam_quantized_stable01.hh"
#include "BKE_multires_correction_registry_stable01.hh"
#include "BKE_multires_weighted_low_stable01.hh"
#include "BKE_multires_tangent_low_stable01.hh"
#include "BKE_multires_layer_residual_stable01.hh"
#include "BKE_multires_carry_transfer_stable01.hh"
#include "BKE_global.hh"
#include <fstream>
#include "BKE_multires_seam_solver_stable01.hh"
#include "BKE_multires_region_closure.hh"
#include "BKE_multires_region_payload.hh"
#include "BKE_multires_region_transaction.hh"
#include "BKE_multires_transaction.hh"
#include "BKE_multires_sparse_owned_exchange.hh"
#include "BKE_multires_immutable_page_store.hh"
#include "BKE_multires_layer_stage.hh"
#include <vector>
#include "BKE_multires_recovery_sidecar.hh"
#include "BKE_multires_sparse_coverage.hh"
#include "BKE_multires_xperf_journal.hh"
#include "BLI_implicit_sharing.hh"
#include <array>
#include <limits>
#include <cstdlib>
#include <cstdint>
#include <mutex>

namespace blender {

float4x4 multires_texture_mapping_matrix(const MultiresModifierData &mmd,
                                        const Object &object,
                                        const Object *map_object)
{
  if (mmd.sculpt_displacement_mapping == 2) {
    return object.object_to_world();
  }
  if (mmd.sculpt_displacement_mapping == 3) {
    const Object *reference = map_object ? map_object : mmd.sculpt_displacement_map_object;
    if (reference) {
      float4x4 reference_world = reference->object_to_world();
      if (mmd.sculpt_displacement_map_bone[0]) {
        const bPoseChannel *pchan = BKE_pose_channel_find_name(
            reference->pose, mmd.sculpt_displacement_map_bone);
        if (pchan) {
          reference_world = reference_world * float4x4(pchan->pose_mat);
        }
      }
      return math::invert(reference_world) * object.object_to_world();
    }
  }
  return float4x4::identity();
}

MultiresTextureEvaluation multires_texture_evaluation(const Mesh &mesh,
                                                       const MultiresModifierData &mmd)
{
  MultiresTextureEvaluation binding;
  binding.texture = mmd.sculpt_displacement_texture;
  binding.strength = mmd.sculpt_displacement_strength;
  binding.midlevel = mmd.sculpt_displacement_midlevel;
  binding.mapping = mmd.sculpt_displacement_mapping;
  binding.active = mmd.sculpt_displacement_enabled != 0 && binding.texture != nullptr &&
                   binding.strength != 0.0f;
  if (binding.active && binding.mapping == 0) {
    const VectorSet<StringRefNull> uv_names = mesh.uv_map_names();
    if (uv_names.is_empty()) {
      binding.active = false;
      return binding;
    }
    StringRefNull uv_name = mmd.sculpt_displacement_uv_layer[0] != '\0' ?
                               StringRefNull(mmd.sculpt_displacement_uv_layer) :
                               mesh.active_uv_map_name();
    if (uv_name.is_empty()) {
      uv_name = uv_names[0];
    }
    binding.uv_channel = uv_names.index_of(uv_name);
    binding.active = binding.uv_channel >= 0;
  }
  return binding;
}

float multires_texture_displacement_sample(const MultiresTextureEvaluation &binding,
                                           bke::subdiv::Subdiv &subdiv,
                                           const int ptex_face_index,
                                           const float u,
                                           const float v,
                                           const float4x4 *mapping_matrix)
{
  if (!binding.active || !binding.texture || binding.strength == 0.0f ||
      (binding.mapping == 0 && binding.uv_channel < 0)) {
    return 0.0f;
  }
  float3 tex_co;
  if (binding.mapping == 0) {
    float2 uv;
    bke::subdiv::eval_face_varying(&subdiv, binding.uv_channel, ptex_face_index, u, v, uv);
    tex_co = float3(uv.x, uv.y, 0.0f);
  }
  else {
    /* Same undisplaced limit surface and mapping as the native bake path. */
    tex_co = bke::subdiv::eval_limit_point(&subdiv, ptex_face_index, u, v);
    const float4x4 *matrix = mapping_matrix ? mapping_matrix :
        bke::subdiv::displacement_multires_texture_matrix(subdiv);
    if (matrix) {
      tex_co = math::transform_point(*matrix, tex_co);
    }
  }
  TexResult texres{};
  BKE_texture_get_value(binding.texture, tex_co, &texres, false);
  const float delta = (texres.tin - binding.midlevel) * binding.strength;
  return std::clamp(delta, -10000.0f, 10000.0f);
}

float multires_texture_displacement_sample(const Mesh &mesh,
                                           bke::subdiv::Subdiv &subdiv,
                                           const MultiresModifierData &mmd,
                                           const int ptex_face_index,
                                           const float u,
                                           const float v,
                                           const float4x4 *mapping_matrix)
{
  return multires_texture_displacement_sample(
      multires_texture_evaluation(mesh, mmd), subdiv, ptex_face_index, u, v, mapping_matrix);
}


/* MULTIRES MODIFIER */
static const int multires_grid_tot[] = {
    0, 4, 9, 25, 81, 289, 1089, 4225, 16641, 66049, 263169, 1050625, 4198401, 16785409};
static const int multires_side_tot[] = {
    0, 2, 3, 5, 9, 17, 33, 65, 129, 257, 513, 1025, 2049, 4097};

/** Custom-data. */

void multires_customdata_delete(Mesh *mesh)
{
  mesh->runtime->multires_master_writes.before_layout_change();
  if (BMEditMesh *em = mesh->runtime->edit_mesh.get()) {
    /* CustomData_external_remove is used here only to mark layer
     * as non-external for further freeing, so zero element count
     * looks safer than `em->bm->totface`. */
    CustomData_external_remove(&em->bm->ldata, &mesh->id, CD_MDISPS, 0);

    if (CustomData_has_layer(&em->bm->ldata, CD_MDISPS)) {
      BM_data_layer_free(em->bm, &em->bm->ldata, CD_MDISPS);
    }

    if (CustomData_has_layer(&em->bm->ldata, CD_GRID_PAINT_MASK)) {
      BM_data_layer_free(em->bm, &em->bm->ldata, CD_GRID_PAINT_MASK);
    }
  }
  else {
    CustomData_external_remove(&mesh->corner_data, &mesh->id, CD_MDISPS, mesh->corners_num);
    CustomData_free_layer_active(&mesh->corner_data, CD_MDISPS);

    CustomData_free_layer_active(&mesh->corner_data, CD_GRID_PAINT_MASK);
  }
}

static BLI_bitmap *multires_mdisps_downsample_hidden(const BLI_bitmap *old_hidden,
                                                     const int old_level,
                                                     const int new_level)
{
  const int new_gridsize = CCG_grid_size(new_level);
  const int old_gridsize = CCG_grid_size(old_level);

  BLI_assert(new_level <= old_level);
  const int factor = CCG_grid_factor(new_level, old_level);
  BLI_bitmap *new_hidden = BLI_BITMAP_NEW(square_i(new_gridsize), "downsample hidden");

  for (int y = 0; y < new_gridsize; y++) {
    for (int x = 0; x < new_gridsize; x++) {
      const int old_value = BLI_BITMAP_TEST(old_hidden, factor * y * old_gridsize + x * factor);

      BLI_BITMAP_SET(new_hidden, y * new_gridsize + x, old_value);
    }
  }

  return new_hidden;
}

Mesh *BKE_multires_create_mesh(Depsgraph *depsgraph, Object *object, MultiresModifierData *mmd)
{
  Object *object_eval = DEG_get_evaluated(depsgraph, object);
  Scene *scene_eval = DEG_get_evaluated_scene(depsgraph);
  Mesh *deformed_mesh = bke::mesh_get_eval_deform(
      depsgraph, scene_eval, object_eval, &CD_MASK_BAREMESH);
  ModifierEvalContext modifier_ctx{};
  modifier_ctx.depsgraph = depsgraph;
  modifier_ctx.object = object_eval;
  modifier_ctx.flag = MOD_APPLY_USECACHE | MOD_APPLY_IGNORE_SIMPLIFY;

  const ModifierTypeInfo *mti = BKE_modifier_get_info(mmd->modifier.type);
  Mesh *result = mti->modify_mesh(&mmd->modifier, &modifier_ctx, deformed_mesh);

  if (result == deformed_mesh) {
    result = BKE_mesh_copy_for_eval(*deformed_mesh);
  }
  return result;
}

Array<float3> BKE_multires_create_deformed_base_mesh_vert_coords(Depsgraph *depsgraph,
                                                                 Object *object,
                                                                 MultiresModifierData *mmd)
{
  Scene *scene_eval = DEG_get_evaluated_scene(depsgraph);
  Object *object_eval = DEG_get_evaluated(depsgraph, object);

  Object object_for_eval = dna::shallow_copy(*object_eval);
  bke::ObjectRuntime runtime = *object_eval->runtime;
  object_for_eval.runtime = &runtime;

  object_for_eval.data = object->data;
  object_for_eval.runtime->sculpt_session = nullptr;

  const bool use_render = (DEG_get_mode(depsgraph) == DAG_EVAL_RENDER);
  ModifierEvalContext mesh_eval_context = {depsgraph, &object_for_eval, ModifierApplyFlag(0)};
  if (use_render) {
    mesh_eval_context.flag |= MOD_APPLY_RENDER;
  }
  const int required_mode = use_render ? eModifierMode_Render : eModifierMode_Realtime;

  VirtualModifierData virtual_modifier_data;
  ModifierData *first_md = BKE_modifiers_get_virtual_modifierlist(&object_for_eval,
                                                                  &virtual_modifier_data);

  Mesh *base_mesh = id_cast<Mesh *>(object->data);

  Array<float3> deformed_verts(base_mesh->vert_positions());

  for (ModifierData *md = first_md; md != nullptr; md = md->next) {
    const ModifierTypeInfo *mti = BKE_modifier_get_info(md->type);
    if (md == &mmd->modifier) {
      break;
    }
    if (!BKE_modifier_is_enabled(scene_eval, md, required_mode)) {
      continue;
    }
    if (mti->type != ModifierTypeType::OnlyDeform) {
      break;
    }
    BKE_modifier_deform_verts(md, &mesh_eval_context, base_mesh, deformed_verts);
  }

  return deformed_verts;
}

MultiresModifierData *find_multires_modifier_before(Scene *scene, ModifierData *lastmd)
{

  for (ModifierData *md = lastmd; md; md = md->prev) {
    if (md->type == eModifierType_Multires) {
      if (BKE_modifier_is_enabled(scene, md, eModifierMode_Realtime)) {
        return reinterpret_cast<MultiresModifierData *>(md);
      }
    }
  }

  return nullptr;
}

MultiresModifierData *get_multires_modifier(Scene *scene, Object *ob, const bool use_first)
{
  MultiresModifierData *mmd = nullptr, *firstmmd = nullptr;

  /* find first active multires modifier */
  for (ModifierData &md : ob->modifiers) {
    if (md.type == eModifierType_Multires) {
      if (!firstmmd) {
        firstmmd = reinterpret_cast<MultiresModifierData *>(&md);
      }

      if (BKE_modifier_is_enabled(scene, &md, eModifierMode_Realtime)) {
        mmd = reinterpret_cast<MultiresModifierData *>(&md);
        break;
      }
    }
  }

  if (!mmd && use_first) {
    /* active multires have not been found
     * try to use first one */
    return firstmmd;
  }

  return mmd;
}

int multires_get_level(const Scene *scene,
                       const Object *ob,
                       const MultiresModifierData *mmd,
                       const bool render,
                       const bool ignore_simplify)
{
  if (render) {
    return (scene != nullptr) ? get_render_subsurf_level(&scene->r, mmd->renderlvl, true) :
                                mmd->renderlvl;
  }
  if (ob->mode == OB_MODE_SCULPT) {
    return mmd->sculptlvl;
  }
  if (ignore_simplify) {
    return mmd->lvl;
  }

  return (scene != nullptr) ? get_render_subsurf_level(&scene->r, mmd->lvl, false) : mmd->lvl;
}

void multires_set_tot_level(Object *ob, MultiresModifierData *mmd, const int lvl)
{
  mmd->totlvl = lvl;

  if (ob->mode != OB_MODE_SCULPT) {
    mmd->lvl = std::clamp<char>(std::max<char>(mmd->lvl, lvl), 0, mmd->totlvl);
  }

  mmd->sculptlvl = std::clamp<char>(std::max<char>(mmd->sculptlvl, lvl), 0, mmd->totlvl);
  mmd->renderlvl = std::clamp<char>(std::max<char>(mmd->renderlvl, lvl), 0, mmd->totlvl);
}

static void multires_ccg_mark_as_modified(SubdivCCG *subdiv_ccg, const MultiresModifiedFlags flags)
{
  if (flags & MULTIRES_COORDS_MODIFIED) {
    subdiv_ccg->dirty.coords = true;
  }
  if (flags & MULTIRES_HIDDEN_MODIFIED) {
    subdiv_ccg->dirty.hidden = true;
  }
  if (flags & MULTIRES_MASK_MODIFIED) {
    subdiv_ccg->dirty.masks = true;
  }
}

void multires_mark_as_modified(Depsgraph *depsgraph,
                               Object *object,
                               const MultiresModifiedFlags flags)
{
  if (object == nullptr) {
    return;
  }
  /* NOTE: CCG live inside of evaluated object.
   *
   * While this is a bit weird to tag the only one, this is how other areas were built
   * historically: they are tagging multires for update and then rely on object re-evaluation to
   * do an actual update.
   *
   * In a longer term maybe special dependency graph tag can help sanitizing this a bit. */
  Object *object_eval = DEG_get_evaluated(depsgraph, object);
  Mesh *mesh = id_cast<Mesh *>(object_eval->data);
  SubdivCCG *subdiv_ccg = mesh->runtime->subdiv_ccg.get();
  if (subdiv_ccg == nullptr) {
    return;
  }
  multires_ccg_mark_as_modified(subdiv_ccg, flags);
}

static bool multires_flush_mask_updates_impl(const SubdivCCG &ccg,
                                               Mesh &mesh,
                                               const int level,
                                               const BitVector<> *dirty_grids,
                                               const bool preserve_detail = false,
                                               bke::multires_payload::WriterScope *writer = nullptr,
                                               const bool reject_after_preflight = false)
{
  if (ccg.masks.is_empty()) {
    /* A10.15: an absent clean channel needs no publication. A dirty Mask
     * without a live payload is an inconsistent view, not a successful write.
     * Callers must retain its dirty obligation on refusal. */
    return !ccg.dirty.masks;
  }
  if (level < 1 || level > 13 || ccg.grids_num != mesh.corners_num ||
      ccg.grids_num < 0 || (dirty_grids && dirty_grids->size() != ccg.grids_num))
  {
    return false;
  }
  const int side = bke::subdiv::grid_size_from_level(level);
  if (side < 2 || ccg.level < 1 || ccg.level > level ||
      ccg.grid_size != bke::subdiv::grid_size_from_level(ccg.level)) {
    return false;
  }
  /* Preflight every selected source grid before materializing or mutating
   * original descriptors. A late non-finite value must not partially flush. */
  BitVector<> signed_zero_grids(ccg.grids_num, false);
  if (!bke::multires_mask_preflight::validate(
          ccg.masks.data(), ccg.masks.size(), ccg.grids_num, ccg.grid_size, ccg.grid_area,
          [&](int grid) { return !dirty_grids || bool((*dirty_grids)[grid]); },
          [&](int grid, bool negative_zero) { if (negative_zero) { signed_zero_grids[grid].set(); } }))
  {
    return false;
  }
  /* Existing fine masks have independent authority, regardless of which flush
   * route is used. Validate all selected destination extents before any COW.
   * Scratch is allocated once, at the edited CCG resolution. */
  const auto *old = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  if (old && MEM_allocN_len(old) < size_t(mesh.corners_num) * sizeof(GridPaintMask)) {
    return false;
  }
  bool needs_delta = false;
  bool needs_replacements = old == nullptr;
  for (int grid = 0; old && grid < ccg.grids_num; ++grid) {
    if (dirty_grids && !(*dirty_grids)[grid]) {
      continue;
    }
    const GridPaintMask &mask = old[grid];
    if (!mask.data) {
      needs_replacements = true;
      continue;
    }
    if (mask.level < 1 || mask.level > 13) {
      return false;
    }
    const int old_side = bke::subdiv::grid_size_from_level(mask.level);
    if (MEM_allocN_len(mask.data) < size_t(old_side) * old_side * sizeof(float)) {
      return false;
    }
    /* Finer descriptors are retained; only lower-level or absent
     * payloads need a replacement under ccg.level <= level. */
    needs_replacements |= mask.level < level;
    const bool retain_detail = (mask.level >= level && mask.level > ccg.level) ||
                               (preserve_detail && ccg.level < level);
    if (!retain_detail) {
      continue;
    }
    needs_delta = true;
    const float *source = ccg.masks.data() + int64_t(grid) * ccg.grid_area;
    for (int i = 0; i < ccg.grid_area; ++i) {
      if (source[i] < 0.0f || source[i] > 1.0f) {
        return false;
      }
    }
    for (int i = 0; i < old_side * old_side; ++i) {
      const float value = mask.data[i];
      if (!std::isfinite(value) || value < 0.0f || value > 1.0f) {
        return false;
      }
    }
  }
  Array<float> delta;
  if (needs_delta) {
    delta.reinitialize(ccg.grid_area);
  }
  /* Diagnostic fault boundary: no writable descriptor has been acquired. */
  if (reject_after_preflight) { return false; }

  /* Allocate only grids which need a different payload. Existing exact-level
   * buffers and retained fine grids keep their allocation-free write path.
   * Finish every replacement allocation before COW or any sample write. */
  const int area = side * side;
  const auto needs_promotion = [&](const GridPaintMask &mask) {
    return preserve_detail && mask.data && ccg.level < level && mask.level < level;
  };
  const auto needs_replacement = [&](const GridPaintMask &mask) {
    return needs_promotion(mask) || !mask.data || mask.level < level ||
           (mask.level != level && mask.level <= ccg.level);
  };
  Array<float *> replacements;
  const auto free_replacements = [&]() {
    for (float *buffer : replacements) {
      MEM_SAFE_DELETE(buffer);
    }
  };
  BLI_SCOPED_DEFER(free_replacements);
  for (int grid = 0; needs_replacements && grid < ccg.grids_num; ++grid) {
    if (dirty_grids && !(*dirty_grids)[grid]) {
      continue;
    }
    const GridPaintMask empty{};
    const GridPaintMask &mask = old ? old[grid] : empty;
    if (!needs_replacement(mask)) {
      continue;
    }
    if (replacements.is_empty()) {
      replacements = Array<float *>(ccg.grids_num, nullptr);
    }
    float *buffer = MEM_new_array_uninitialized<float>(area, "staged multires mask replacement");
    if (!buffer) { return false; }
    replacements[grid] = buffer;
    if (needs_promotion(mask)) {
      const int old_side = bke::subdiv::grid_size_from_level(mask.level);
      for (int y = 0; y < side; ++y) {
        const int my = int(std::round(float(y) * float(old_side - 1) / float(side - 1)));
        for (int x = 0; x < side; ++x) {
          const int mx = int(std::round(float(x) * float(old_side - 1) / float(side - 1)));
          buffer[y * side + x] = mask.data[my * old_side + mx];
        }
      }
    }
  }

  const void *previous_layer = writer ?
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK) : nullptr;
  if (writer && !writer->enter()) { return false; }
  mesh.runtime->multires_master_writes.before_grid_mask_write();
  GridPaintMask *dst = static_cast<GridPaintMask *>(CustomData_get_layer_for_write(
      &mesh.corner_data, CD_GRID_PAINT_MASK, mesh.corners_num));
  /* Some mask tools can materialize CCG masks before the persistent corner
   * layer exists (notably after level changes and scripted operations). The
   * evaluated CCG is authoritative here, so create the backing layer instead
   * of silently losing the edit during the flush. */
  if (!dst) {
    dst = static_cast<GridPaintMask *>(CustomData_add_layer(
        &mesh.corner_data, CD_GRID_PAINT_MASK, CD_SET_DEFAULT, mesh.corners_num));
  }
  if (!dst) {
    return false;
  }

  if (writer && previous_layer != dst) {
    writer->note(bke::multires_payload::Storage);
    if (!previous_layer) { writer->note(bke::multires_payload::Content); }
  }
  /* Replacement allocations are complete. No new per-grid allocation below. */
  for (int grid = 0; grid < ccg.grids_num; grid++) {
    if (dirty_grids && !(*dirty_grids)[grid]) {
      continue;
    }

    const float *src = ccg.masks.data() + int64_t(grid) * ccg.grid_area;
    /* At an exact level the bilinear weights are 0 or 1. Copy finite
     * values directly, except signed zero which can differ from interpolation. */
    const bool exact_level = ccg.grid_size == side && ccg.grid_area == area &&
                             !(preserve_detail && ccg.level < level);
    const bool signed_zero = exact_level && signed_zero_grids[grid];

    GridPaintMask &mask = dst[grid];
    bool replaced = false;
    if (needs_promotion(mask)) {
      /* Prepared from the original independent lattice before COW. */
      BLI_assert(!replacements.is_empty() && replacements[grid]);
      std::swap(mask.data, replacements[grid]);
      mask.level = level;
      replaced = true;
    }
    if (mask.data && mask.level >= level && mask.level > ccg.level) {
      /* Same kernel as CCG reshape. Never reduce a finer descriptor to the
       * geometric level. The exact edited anchors and untouched detail survive. */
      const int fine_side = bke::subdiv::grid_size_from_level(mask.level);
      const bool changed = bke::multires_journal::apply_fine_mask_delta(
          mask.data, fine_side, src, ccg.grid_size, delta.data());
      if (writer && (changed || replaced)) {
        writer->note(bke::multires_payload::Content);
        if (replaced) {
          writer->note(bke::multires_payload::Storage);
        }
      }
      continue;
    }
    if (!mask.data || mask.level != level) {
      BLI_assert(!replacements.is_empty() && replacements[grid]);
      std::swap(mask.data, replacements[grid]);
      mask.level = level;
      replaced = true;
    }
    if (writer && replaced) {
      /* Logical equivalence across resolution/materialization is unproven. */
      writer->note(bke::multires_payload::Content | bke::multires_payload::Storage);
    }
    if (exact_level && !signed_zero) {
      if (writer && !replaced && std::memcmp(src, mask.data, size_t(area)*sizeof(float))) {
        writer->note(bke::multires_payload::Content);
      }
      std::copy_n(src, area, mask.data);
      continue;
    }
    for (int y = 0; y < side; y++) {
      const float v = float(y) * float(ccg.grid_size - 1) / float(side - 1);
      const int y0 = int(v), y1 = std::min(y0 + 1, ccg.grid_size - 1);
      const float fy = v - float(y0);
      for (int x = 0; x < side; x++) {
        const float u = float(x) * float(ccg.grid_size - 1) / float(side - 1);
        const int x0 = int(u), x1 = std::min(x0 + 1, ccg.grid_size - 1);
        const float fx = u - float(x0);
        const float a = src[y0 * ccg.grid_size + x0] * (1.0f - fx) +
                        src[y0 * ccg.grid_size + x1] * fx;
        const float b = src[y1 * ccg.grid_size + x0] * (1.0f - fx) +
                        src[y1 * ccg.grid_size + x1] * fx;
        const float value = a * (1.0f - fy) + b * fy;
        float &destination = mask.data[y * side + x];
        const float result = value;
        if (writer && !replaced && std::memcmp(&destination, &result, sizeof(float))) {
          writer->note(bke::multires_payload::Content);
        }
        destination = result;
      }
    }
  }
  return true;
}

bool multires_flush_mask_updates(const SubdivCCG &ccg, Mesh &mesh, const int level)
{
  return !multires_publication_recovery_required(mesh) &&
         multires_flush_mask_updates_impl(ccg, mesh, level, nullptr);
}

bool multires_mask_sync_from_base_preflight(const Mesh &mesh, const int level)
{
  if (level < 1 || level > 13 || mesh.corners_num <= 0 || mesh.verts_num <= 0) {
    return false;
  }
  const VArraySpan<float> values(mesh.attributes().lookup_or_default<float>(
      ".sculpt_mask", bke::AttrDomain::Point, 0.0f).varray);
  if (values.size() != mesh.verts_num) {
    return false;
  }
  for (const float value : values) {
    if (!std::isfinite(value) || value < 0.0f || value > 1.0f) {
      return false;
    }
  }
  const Span<int> corners = mesh.corner_verts();
  if (corners.size() != mesh.corners_num) {
    return false;
  }
  for (const int vertex : corners) {
    if (vertex < 0 || vertex >= mesh.verts_num) {
      return false;
    }
  }
  const auto *old = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  if (old) {
    if (MEM_allocN_len(old) < size_t(mesh.corners_num) * sizeof(GridPaintMask)) {
      return false;
    }
    for (const int corner : corners.index_range()) {
      const auto &grid = old[corner];
      if (!grid.data) {
        continue;
      }
      if (grid.level < 1 || grid.level > 13) {
        return false;
      }
      const int side = bke::subdiv::grid_size_from_level(grid.level);
      if (MEM_allocN_len(grid.data) < size_t(side) * side * sizeof(float) ||
          !std::isfinite(grid.data[side * side - 1]) ||
          grid.data[side * side - 1] < 0.0f || grid.data[side * side - 1] > 1.0f) {
        return false;
      }
    }
  }
  return true;
}

bool multires_mask_sync_from_base(Mesh &mesh, const int level)
{
  if (!multires_mask_sync_from_base_preflight(mesh, level)) { return false; }
  const VArraySpan<float> values(mesh.attributes().lookup_or_default<float>(
      ".sculpt_mask", bke::AttrDomain::Point, 0.0f).varray);
  const auto *old = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  Array<float> original(mesh.verts_num, 0.0f);
  Array<int> counts(mesh.verts_num, 0);
  const Span<int> corner_verts = mesh.corner_verts();
  if (old) {
    for (const int corner : IndexRange(mesh.corners_num)) {
      const auto &grid = old[corner];
      if (!grid.data || grid.level < 1 || grid.level > 13) { continue; }
      const int side = bke::subdiv::grid_size_from_level(grid.level);
      const int vertex = corner_verts[corner];
      original[vertex] += grid.data[side * side - 1];
      counts[vertex]++;
    }
  }
  Array<float> delta(mesh.verts_num);
  bool changed = false;
  for (const int vertex : delta.index_range()) {
    if (counts[vertex] > 0) { original[vertex] /= float(counts[vertex]); }
    delta[vertex] = values[vertex] - original[vertex];
    changed |= delta[vertex] != 0.0f;
  }
  /* A roundtrip through L0 must not replace unsampled high-resolution detail. */
  if (!changed) { return true; }
  /* A retained lower-level mask may still contain detail that is absent
   * from the cage. Validate every source that actually needs promotion
   * before acquiring any writable destination. Ordinary no-op transitions
   * and equal/finer masters do not incur an extra dense scan. */
  if (old) {
    for (const int corner : corner_verts.index_range()) {
      const GridPaintMask &grid = old[corner];
      if (!grid.data || grid.level >= level) {
        continue;
      }
      const int side = bke::subdiv::grid_size_from_level(grid.level);
      for (const float sample : Span<float>(grid.data, side * side)) {
        if (!std::isfinite(sample) || sample < 0.0f || sample > 1.0f) {
          return false;
        }
      }
    }
  }
  mesh.runtime->multires_master_writes.before_grid_mask_write();
  auto *grids = static_cast<GridPaintMask *>(CustomData_get_layer_for_write(
      &mesh.corner_data, CD_GRID_PAINT_MASK, mesh.corners_num));
  if (!grids) {
    grids = static_cast<GridPaintMask *>(CustomData_add_layer(
        &mesh.corner_data, CD_GRID_PAINT_MASK, CD_SET_DEFAULT, mesh.corners_num));
  }
  if (!grids) { return false; }
  const OffsetIndices<int> faces = mesh.faces();
  for (const int face_i : faces.index_range()) {
    const IndexRange face = faces[face_i];
    float center_delta = 0.0f, center_value = 0.0f;
    for (const int corner : face) {
      center_delta += delta[corner_verts[corner]];
      center_value += values[corner_verts[corner]];
    }
    center_delta /= float(face.size());center_value /= float(face.size());
    for (const int corner : face) {
      auto &grid = grids[corner];
      /* A lower geometry level is not permission to discard an independent
       * finer mask master. Apply the coarse delta in its own grid coordinates. */
      const bool preserve = grid.data != nullptr;
      const int target = preserve ? std::max(int(grid.level), level) : level;
      const int side = bke::subdiv::grid_size_from_level(target);
      const int area = side * side;
      if (preserve && grid.level < target) {
        /* Refine from the mask's own lattice before applying the cage delta.
         * Do not substitute a bilinear interpolation of only cage vertices. */
        const int old_side = bke::subdiv::grid_size_from_level(grid.level);
        float *refined = MEM_new_array_uninitialized<float>(area, "multires mask refinement");
        bke::multires_journal::refine_mask_from_own_lattice(
            grid.data, old_side, refined, side);
        MEM_SAFE_DELETE(grid.data);
        grid.data = refined;
        grid.level = target;
      }
      else if (!preserve) {
        grid.data = MEM_new_array_uninitialized<float>(area, "multires mask from base");
        grid.level = target;
      }
      const auto sample = [&](const int vertex) { return preserve ? delta[vertex] : values[vertex]; };
      const int vertex_i = corner_verts[corner];
      const float vertex = sample(vertex_i);
      const float edge_next = 0.5f * (vertex + sample(corner_verts[bke::mesh::face_corner_next(face, corner)]));
      const float edge_prev = 0.5f * (vertex + sample(corner_verts[bke::mesh::face_corner_prev(face, corner)]));
      const float center = preserve ? center_delta : center_value;
      for (int y = 0; y < side; y++) {
        const float v = float(y) / float(side - 1);
        for (int x = 0; x < side; x++) {
          const float u = float(x) / float(side - 1);
          const float a = center * (1.0f - u) + edge_next * u;
          const float b = edge_prev * (1.0f - u) + vertex * u;
          const float change = a * (1.0f - v) + b * v;
          const int index = y * side + x;
          if (!preserve) {
            grid.data[index] = change;
          }
          else if (change != 0.0f) {
            grid.data[index] = std::clamp(grid.data[index] + change, 0.0f, 1.0f);
          }
        }
      }
    }
  }
  return true;
}

bool multires_mask_fill_base(Object &object, const float value, const bool invert)
{
  auto *mmd = bke::multires_layers::base_modifier(object);
  if (!mmd) { return true; }
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  const auto *existing = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  if (!existing) {
    return mmd->totlvl == 0 || multires_mask_sync_from_base(mesh, mmd->totlvl);
  }
  /* Validate all existing allocation extents before requesting writable storage.
   * In particular, do not allow a malformed legacy grid to turn Fill/Invert
   * into a partial write or an out-of-bounds dense traversal. */
  if (MEM_allocN_len(existing) < size_t(mesh.corners_num) * sizeof(GridPaintMask)) {
    return false;
  }
  for (const int corner : IndexRange(mesh.corners_num)) {
    const GridPaintMask &grid = existing[corner];
    if (!grid.data) { continue; }
    if (grid.level < 1 || grid.level > 13) { return false; }
    const int side = bke::subdiv::grid_size_from_level(grid.level);
    if (MEM_allocN_len(grid.data) < size_t(side) * side * sizeof(float)) {
      return false;
    }
  }
  mesh.runtime->multires_master_writes.before_grid_mask_write();
  auto *grids = static_cast<GridPaintMask *>(CustomData_get_layer_for_write(
      &mesh.corner_data, CD_GRID_PAINT_MASK, mesh.corners_num));
  if (!grids) { return false; }
  const auto hidden_faces = *mesh.attributes().lookup<bool>(".hide_poly", bke::AttrDomain::Face);
  const auto hidden_verts = *mesh.attributes().lookup<bool>(".hide_vert", bke::AttrDomain::Point);
  const auto corner_verts = mesh.corner_verts();
  for (const int face_i : mesh.faces().index_range()) {
    if (hidden_faces && hidden_faces[face_i]) { continue; }
    for (const int corner : mesh.faces()[face_i]) {
      if (hidden_verts && hidden_verts[corner_verts[corner]]) { continue; }
      auto &grid = grids[corner];
      if (grid.data && grid.level >= 1 && grid.level <= 13) {
        const int side = bke::subdiv::grid_size_from_level(grid.level);
        for (float &mask : MutableSpan<float>(grid.data, side * side)) {
          mask = invert ? 1.0f - mask : value;
        }
      }
    }
  }
  return true;
}

bool multires_mask_sync_to_base(Mesh &mesh)
{
  const GridPaintMask *grids = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  if (!grids) {
    return true;
  }
  /* The same extent/anchor validation is required in the reverse direction
   * before reading any corner sample or acquiring the base attribute writer. */
  if (!multires_mask_sync_from_base_preflight(mesh, 1)) {
    return false;
  }
  Array<float> sums(mesh.verts_num, 0.0f);
  Array<int> counts(mesh.verts_num, 0);
  const Span<int> corner_verts = mesh.corner_verts();
  for (const int corner : IndexRange(mesh.corners_num)) {
    const GridPaintMask &grid = grids[corner];
    if (!grid.data || grid.level < 1 || grid.level > 13) {
      continue;
    }
    const int side = bke::subdiv::grid_size_from_level(grid.level);
    const int vert = corner_verts[corner];
    sums[vert] += grid.data[side * side - 1];
    counts[vert]++;
  }
  mesh.runtime->multires_master_writes.before_base_mask_write();
  bke::MutableAttributeAccessor attributes = mesh.attributes_for_write();
  bke::SpanAttributeWriter<float> mask = attributes.lookup_or_add_for_write_span<float>(
      ".sculpt_mask", bke::AttrDomain::Point);
  if (!mask) {
    return false;
  }
  for (const int vert : mask.span.index_range()) {
    if (counts[vert] > 0) {
      mask.span[vert] = sums[vert] / float(counts[vert]);
    }
  }
  mask.finish();
  return true;
}

static void sculpt_change_bits_reset(BitVector<> &bits, const int size)
{
  bits.resize(size, false);
  bits.fill(false);
}

/* V4.4b sparse position journal.
 * Walk only PBVH nodes that actually changed and keep a compact list of touched grids.
 * Sorting/deduplication keeps the path correct even if a grid is ever referenced by more
 * than one changed PBVH node. */
static void sculpt_change_mark_grid_indices(const IndexMask &nodes,
                                            const Span<bke::pbvh::GridsNode> pbvh_nodes,
                                            const int grids_num,
                                            Vector<int> &grids)
{
  grids.clear();
  nodes.foreach_index([&](const int node_i) {
    if (node_i < 0 || node_i >= pbvh_nodes.size()) {
      return;
    }
    for (const int grid : pbvh_nodes[node_i].grids()) {
      if (grid >= 0 && grid < grids_num) {
        grids.append(grid);
      }
    }
  });

  if (grids.size() > 1) {
    std::sort(grids.begin(), grids.end());
    const auto new_end = std::unique(grids.begin(), grids.end());
    grids.resize(int64_t(new_end - grids.begin()));
  }
}
static void sculpt_change_mark_grids(const IndexMask &nodes,
                                     const Span<bke::pbvh::GridsNode> pbvh_nodes,
                                     BitVector<> &grids)
{
  nodes.foreach_index([&](const int node_i) {
    if (node_i < 0 || node_i >= pbvh_nodes.size()) {
      return;
    }
    for (const int grid : pbvh_nodes[node_i].grids()) {
      if (grid >= 0 && grid < grids.size()) {
        grids[grid].set();
      }
    }
  });
}

static int sculpt_change_count(const Vector<int> &grids)
{
  return int(grids.size());
}
static int sculpt_change_count(const BitVector<> &bits)
{
  int count = 0;
  for (const bool value : bits) {
    count += int(value);
  }
  return count;
}

/* T15 comparison uses raw PBVH candidates, not the consumer's potentially
 * narrowed ChangeSet. Flush synchronization is already a quiescent boundary;
 * the journal mutex alone is not a lock for arbitrary coordinate writers. */
static void multires_journal_compare_baseline(const SculptSession &ss,
                                              const SubdivCCG &ccg,
                                              const IndexMask &position_nodes,
                                              const Span<bke::pbvh::GridsNode> nodes,
                                              const bool owner_observed)
{
  using namespace bke::multires_journal;
  std::lock_guard<std::mutex> lock(ccg.sculpt_dirty_position_grids_mutex);
  auto &baseline = ccg.sculpt_journal_baseline;
  ccg.sculpt_region_covered_window = 0;
  ccg.sculpt_region_changed_samples = 0;
  if (!baseline.active()) {
    return;
  }
  if (!baseline_enabled() || !owner_observed || ccg.sculpt_seam_footprint_invalid) {
    std::printf("[T15_JOURNAL_COVERAGE] result=INCONCLUSIVE reason=owner_topology_or_seam_footprint authority=0\n");
    baseline.retire();
    return;
  }
  const Scope scope{ss.multires_owner.epoch(), ss.multires_owner.view(),
                    baseline.scope().publication, ccg.level, ccg.grids_num, ccg.grid_area};
  if (!(scope == baseline.scope())) {
    std::printf("[T15_JOURNAL_COVERAGE] result=INCONCLUSIVE reason=scope authority=0\n");
    baseline.retire();
    return;
  }
  BitVector<> journal(ccg.grids_num, false);
  bool valid = true;
  for (const int grid : ccg.sculpt_dirty_position_grids) {
    if (grid < 0 || grid >= ccg.grids_num || journal[grid]) {
      valid = false;
      break;
    }
    journal[grid].set();
  }
  const auto &flags = ccg.sculpt_dirty_position_grid_flags;
  if (flags.size() == ccg.grids_num) {
    for (int grid = 0; grid < ccg.grids_num; ++grid) {
      if (bool(journal[grid]) != flags[grid]) {
        valid = false;
        break;
      }
    }
  }
  else if (!flags.is_empty() || !ccg.sculpt_dirty_position_grids.is_empty()) {
    valid = false;
  }
  if (!valid) {
    std::printf("[T15_JOURNAL_COVERAGE] result=INCONCLUSIVE reason=journal_layout authority=0\n");
    baseline.retire();
    return;
  }
  BitVector<> candidates(ccg.grids_num, false);
  sculpt_change_mark_grids(position_nodes, nodes, candidates);
  const bool samples_available = ccg.sculpt_dirty_position_sample_flags.size() ==
                                 ccg.positions.size();
  uint64_t missing_seam = 0, missing_boundary = 0, missing_zero_only = 0;
  uint64_t missing_numeric = 0, missing_invalid = 0;
  double missing_max_squared = 0.0;
  const auto missing_observer = [&](uint64_t i, int grid, int offset,
                                    bool finite, double squared) {
    if (!seam_trace_enabled()) {
      return;
    }
    const int x = offset % ccg.grid_size;
    const int y = offset / ccg.grid_size;
    const bool boundary = x == 0 || y == 0 || x == ccg.grid_size - 1 ||
                          y == ccg.grid_size - 1;
    const bool seam = baseline.seam_written(i);
    missing_seam += seam;
    missing_boundary += boundary;
    missing_invalid += !finite;
    missing_zero_only += finite && squared == 0.0;
    missing_numeric += finite && squared > 0.0;
    if (finite && squared > missing_max_squared) {
      missing_max_squared = squared;
    }
    /* Aggregate all misses; only print a bounded number of exact addresses. */
    if (missing_invalid + missing_zero_only + missing_numeric <= 128) {
      std::printf("[T153_MISSING_SAMPLE] window=%llu index=%llu grid=%d x=%d y=%d "
                  "boundary=%d seam_written=%d finite=%d distance=%.12g authority=0\n",
                  static_cast<unsigned long long>(scope.publication),
                  static_cast<unsigned long long>(i), grid, x, y, int(boundary),
                  int(seam), int(finite), finite ? std::sqrt(squared) : 0.0);
    }
  };
  const char *fast_env = BLI_getenv("BLENDER_MULTIRES_COVERAGE_AUDIT_T1539");
  const bool fast_audit = fast_env && std::strcmp(fast_env, "1") == 0;
  static_assert(sizeof(float3) == sizeof(Baseline::Position));
  const auto grid_equal = [&](int grid) {
    return fast_audit && baseline.finite_grid_equal(
        grid, ccg.positions.data() + int64_t(grid) * ccg.grid_area,
        size_t(ccg.grid_area) * sizeof(float3));
  };
  const double compare_start = fast_audit ? BLI_time_now_seconds() : 0.0;
  const auto result = compare_coverage(
      baseline.scope(), scope, baseline.count(), uint64_t(ccg.positions.size()),
      [&](uint64_t i) -> const Baseline::Position & { return baseline.position(i); },
      [&](uint64_t i) -> const float3 & { return ccg.positions[int64_t(i)]; },
      [&](int g) { return bool(journal[g]); },
      [&](int g) { return bool(candidates[g]); },
      [&](uint64_t i) { return bool(ccg.sculpt_dirty_position_sample_flags[int64_t(i)]); },
      samples_available, baseline_budget, missing_observer, grid_equal);
  if (fast_audit) {
    const double fast_ms = (BLI_time_now_seconds() - compare_start) * 1000.0;
    const double reference_start = BLI_time_now_seconds();
    const auto reference = compare_coverage(
        baseline.scope(), scope, baseline.count(), uint64_t(ccg.positions.size()),
        [&](uint64_t i) -> const Baseline::Position & { return baseline.position(i); },
        [&](uint64_t i) -> const float3 & { return ccg.positions[int64_t(i)]; },
        [&](int g) { return bool(journal[g]); },
        [&](int g) { return bool(candidates[g]); },
        [&](uint64_t i) { return bool(ccg.sculpt_dirty_position_sample_flags[int64_t(i)]); },
        samples_available);
    const double reference_ms = (BLI_time_now_seconds() - reference_start) * 1000.0;
    const bool match = result.status == reference.status && result.reason == reference.reason &&
        result.samples == reference.samples && result.changed_samples == reference.changed_samples &&
        result.changed_grids == reference.changed_grids && result.missing_grids == reference.missing_grids &&
        result.missing_pbvh == reference.missing_pbvh && result.missing_samples == reference.missing_samples &&
        result.journal_outside_pbvh == reference.journal_outside_pbvh &&
        result.extra_grids == reference.extra_grids && result.nonfinite == reference.nonfinite &&
        result.sample_checked == reference.sample_checked && result.max_distance == reference.max_distance &&
        result.rms_distance == reference.rms_distance;
    std::printf("[T1539_COVERAGE_AUDIT] result=%s window=%llu skipped=%llu total_grids=%d "
                "fast_ms=%.3f reference_ms=%.3f authority=0\n",
                match ? "MATCH" : "MISMATCH",
                static_cast<unsigned long long>(scope.publication),
                static_cast<unsigned long long>(result.skipped_equal_grids),
                ccg.grids_num, fast_ms, reference_ms);
    std::fflush(stdout);
    if (!match) {
      baseline.retire();
      return;
    }
  }
  if (sparse_prewrite_shadow_enabled()) {
    auto &sparse = ccg.sculpt_sparse_prewrite;
    const double shadow_start = BLI_time_now_seconds();
    uint64_t wrong_originals = 0;
    for (uint64_t j = 0; j < sparse.captured_count(); ++j) {
      const int g = sparse.captured_grid(j);
      const auto *old = sparse.original(g);
      if (!(sparse.scope() == scope) || g < 0 || g >= scope.grids || !old) {
        ++wrong_originals;
        continue;
      }
      for (int k = 0; k < scope.area; ++k) {
        const auto &reference = baseline.position(uint64_t(g) * scope.area + k);
        wrong_originals += std::memcmp(&old[k][0], &reference[0],
                                       sizeof(PrewritePosition)) != 0;
      }
    }
    const auto delta = sparse.compare_captured(
        scope,
        [&](int grid) { return ccg.positions.data() + int64_t(grid) * scope.area; },
        [](int, int) {});
    const bool independent_scan = result.samples == baseline.count() &&
                                  result.nonfinite == 0 &&
                                  result.reason == CompareReason::None;
    const bool match = independent_scan && delta.valid && !wrong_originals &&
                       delta.changed_samples == result.changed_samples &&
                       delta.changed_grids == result.changed_grids;
    std::printf("[T1539_PREWRITE_SHADOW] result=%s window=%llu state=%d reason=%d "
                "captured=%llu changed_grids=%llu reference_grids=%llu "
                "changed_samples=%llu reference_samples=%llu original_mismatch=%llu "
                "bytes=%llu ms=%.3f parallel=%d authority=0\n",
                match ? "MATCH_NET_SHADOW" : (!delta.valid || !independent_scan ?
                                                  "REFUSED" : "MISMATCH"),
                static_cast<unsigned long long>(scope.publication), int(sparse.state()),
                int(sparse.failure()), static_cast<unsigned long long>(delta.captured_grids),
                static_cast<unsigned long long>(delta.changed_grids),
                static_cast<unsigned long long>(result.changed_grids),
                static_cast<unsigned long long>(delta.changed_samples),
                static_cast<unsigned long long>(result.changed_samples),
                static_cast<unsigned long long>(wrong_originals),
                static_cast<unsigned long long>(delta.bytes),
                (BLI_time_now_seconds() - shadow_start) * 1000.0,
                int(sparse_shadow_parallel_enabled()));
    std::fflush(stdout);
    const char *candidate_env = BLI_getenv("BLENDER_MULTIRES_SPARSE_COVERAGE_SHADOW_T1539");
    if (candidate_env && std::strcmp(candidate_env, "1") == 0) {
      const double candidate_start = BLI_time_now_seconds();
      /* The complete raw journal list was checked against its bitmap above.
       * Keep the independent full baseline; optimize only the shadow candidate. */
      const auto candidate = compare_sparse_candidate_indexed(
          sparse, scope, uint64_t(ccg.positions.size()),
          [&](int g) { return ccg.positions.data() + int64_t(g) * scope.area; },
          ccg.sculpt_dirty_position_grids,
          [&](int g) { return bool(candidates[g]); },
          [&](uint64_t i) { return bool(ccg.sculpt_dirty_position_sample_flags[int64_t(i)]); },
          samples_available);
      const bool parity = match && sparse_candidate_matches(candidate, result);
      std::printf("[T1539_SPARSE_COVERAGE_CANDIDATE] result=%s window=%llu "
                  "captured=%llu changed=%llu missing_grids=%llu missing_pbvh=%llu "
                  "missing_samples=%llu extra_grids=%llu ms=%.3f visited=%llu authority=0\n",
                  parity ? "MATCH" : (candidate.valid && match ? "MISMATCH" : "REFUSED"),
                  static_cast<unsigned long long>(scope.publication),
                  static_cast<unsigned long long>(candidate.captured_grids),
                  static_cast<unsigned long long>(candidate.assumed.changed_samples),
                  static_cast<unsigned long long>(candidate.assumed.missing_grids),
                  static_cast<unsigned long long>(candidate.assumed.missing_pbvh),
                  static_cast<unsigned long long>(candidate.assumed.missing_samples),
                  static_cast<unsigned long long>(candidate.assumed.extra_grids),
                  (BLI_time_now_seconds() - candidate_start) * 1000.0,
                  static_cast<unsigned long long>(candidate.visited_grids));
      std::fflush(stdout);
      if (!parity) {
        sparse.unknown_before_write();
      }
    }
    if (!match) {
      sparse.unknown_before_write();
    }
    /* The existing independent coverage gate remains authoritative for this
     * experiment. Sparse parity is diagnostic only; it cannot grant writes. */
  }
  if (result.status == CompareStatus::Covered && result.sample_checked &&
      result.changed_samples && ccg.dirty.coords && !ccg.sculpt_layer_observation.window) {
    ccg.sculpt_region_covered_window = scope.publication;
    ccg.sculpt_region_changed_samples = result.changed_samples;
  }
  if (seam_trace_enabled()) {
    std::printf("[T153_SEAM_ORACLE] window=%llu trace_available=%d "
                "seam_position_events=%llu seam_mask_events=%llu "
                "missing_samples=%llu missing_seam_written=%llu missing_boundary=%llu "
                "missing_zero_only=%llu missing_numeric=%llu missing_invalid=%llu "
                "missing_max=%.12g authority=0\n",
                static_cast<unsigned long long>(scope.publication),
                int(baseline.seam_trace_available()),
                static_cast<unsigned long long>(baseline.seam_write_events()),
                static_cast<unsigned long long>(baseline.seam_mask_events()),
                static_cast<unsigned long long>(result.missing_samples),
                static_cast<unsigned long long>(missing_seam),
                static_cast<unsigned long long>(missing_boundary),
                static_cast<unsigned long long>(missing_zero_only),
                static_cast<unsigned long long>(missing_numeric),
                static_cast<unsigned long long>(missing_invalid),
                std::sqrt(missing_max_squared));
  }
  std::printf("[T15_JOURNAL_COVERAGE] window=%llu status=%d reason=%d "
              "samples=%llu changed_samples=%llu changed_grids=%llu missing_grids=%llu "
              "missing_pbvh=%llu missing_samples=%llu outside_pbvh=%llu extra_grids=%llu "
              "nonfinite=%llu sample_checked=%d max=%.12g rms=%.12g coords_pending=%d authority=0\n",
              static_cast<unsigned long long>(scope.publication), int(result.status),
              int(result.reason), static_cast<unsigned long long>(result.samples),
              static_cast<unsigned long long>(result.changed_samples),
              static_cast<unsigned long long>(result.changed_grids),
              static_cast<unsigned long long>(result.missing_grids),
              static_cast<unsigned long long>(result.missing_pbvh),
              static_cast<unsigned long long>(result.missing_samples),
              static_cast<unsigned long long>(result.journal_outside_pbvh),
              static_cast<unsigned long long>(result.extra_grids),
              static_cast<unsigned long long>(result.nonfinite), int(result.sample_checked),
              result.max_distance, result.rms_distance, int(ccg.dirty.coords));
  std::fflush(stdout);
}

static void multires_journal_capture_baseline(const SculptSession &ss, const SubdivCCG &ccg)
{
  using namespace bke::multires_journal;
  if (!baseline_enabled()) {
    return;
  }
  std::lock_guard<std::mutex> lock(ccg.sculpt_dirty_position_grids_mutex);
  if (ss.multires_owner.notifications().exhausted || !ss.multires_owner.epoch() ||
      !ss.multires_owner.view() || ccg.dirty.coords || ccg.dirty.masks ||
      ccg.dirty.hidden || !ccg.sculpt_dirty_position_grids.is_empty())
  {
    return;
  }
  /* Unique observation window, not a persistent storage revision. */
  const Scope scope{ss.multires_owner.epoch(), ss.multires_owner.view(),
                    bke::multires_owner::allocate_epoch(), ccg.level, ccg.grids_num, ccg.grid_area};
  const char *fast_env = BLI_getenv("BLENDER_MULTIRES_COVERAGE_AUDIT_T1539");
  const bool fast_audit = fast_env && std::strcmp(fast_env, "1") == 0;
  const double capture_start = fast_audit ? BLI_time_now_seconds() : 0.0;
  const auto result = ccg.sculpt_journal_baseline.capture(
      scope, uint64_t(ccg.positions.size()),
      [&](uint64_t i) -> const float3 & { return ccg.positions[int64_t(i)]; },
      seam_trace_enabled(), fast_audit);
  if (fast_audit) {
    std::printf("[T1539_CAPTURE] window=%llu status=%d ms=%.3f authority=0\n",
                static_cast<unsigned long long>(scope.publication), int(result),
                (BLI_time_now_seconds() - capture_start) * 1000.0);
    std::fflush(stdout);
  }
  if (sparse_prewrite_shadow_enabled()) {
    const bool armed = result == CaptureStatus::Captured &&
                       ccg.sculpt_sparse_prewrite.arm_clean(scope);
    std::printf("[T1539_PREWRITE_ARM] result=%s window=%llu authority=0\n",
                armed ? "ARMED" : "REFUSED",
                static_cast<unsigned long long>(scope.publication));
    std::fflush(stdout);
  }
  std::printf("[T15_JOURNAL_BASELINE] window=%llu status=%d samples=%llu authority=0\n",
              static_cast<unsigned long long>(scope.publication), int(result),
              static_cast<unsigned long long>(ccg.sculpt_journal_baseline.count()));
  std::fflush(stdout);
}

/* PERF02-B2: measure sparse capture without allocating a dense baseline.
 * Only arm after the existing native BASE retained-view publication below.
 * No comparison here proves that unobserved grids were unchanged. */
static bool multires_perf02_independent_shadow_enabled()
{
  using namespace bke::multires_journal;
  return sparse_prewrite_independent_requested() && !baseline_enabled();
}

static void multires_perf02_sparse_arm(const SculptSession &ss, const SubdivCCG &ccg)
{
  using namespace bke::multires_journal;
  if (!multires_perf02_independent_shadow_enabled()) {
    return;
  }
  std::lock_guard lock(ccg.sculpt_dirty_position_grids_mutex);
  if (ss.multires_owner.notifications().exhausted || !ss.multires_owner.epoch() ||
      !ss.multires_owner.view() || ccg.dirty.coords || ccg.dirty.masks ||
      ccg.dirty.hidden || ccg.sculpt_seam_footprint_invalid ||
      !ccg.sculpt_dirty_position_grids.is_empty() || ccg.grid_area <= 0 ||
      ccg.grids_num <= 0 || ccg.positions.size() != int64_t(ccg.grids_num) * ccg.grid_area)
  {
    return;
  }
  const Scope scope{ss.multires_owner.epoch(), ss.multires_owner.view(),
                    bke::multires_owner::allocate_epoch(), ccg.level, ccg.grids_num, ccg.grid_area};
  const bool armed = ccg.sculpt_sparse_prewrite.arm_clean(scope);
  std::printf("[PERF02_SPARSE_ARM] result=%s window=%llu dense_baseline=0 authority=0\n",
              armed ? "ARMED" : "REFUSED",
              static_cast<unsigned long long>(scope.publication));
  std::fflush(stdout);
}

static void multires_perf02_sparse_observe(const SculptSession &ss,
                                              const SubdivCCG &ccg,
                                              const bool binding_observed)
{
  using namespace bke::multires_journal;
  if (!multires_perf02_independent_shadow_enabled()) {
    return;
  }
  std::lock_guard lock(ccg.sculpt_dirty_position_grids_mutex);
  auto &sparse = ccg.sculpt_sparse_prewrite;
  if (sparse.state() == PrewriteState::Idle) {
    return;
  }
  const Scope scope{ss.multires_owner.epoch(), ss.multires_owner.view(),
                    sparse.scope().publication, ccg.level, ccg.grids_num, ccg.grid_area};
  const bool layout_valid = binding_observed && !ccg.dirty.masks && !ccg.dirty.hidden &&
      ccg.grid_area > 0 && ccg.grids_num > 0 &&
      ccg.positions.size() == int64_t(ccg.grids_num) * ccg.grid_area &&
      !ss.multires_owner.notifications().exhausted && !ccg.sculpt_seam_footprint_invalid;
  if (!layout_valid) {
    sparse.unknown_before_write();
  }
  const auto delta = sparse.compare_captured(
      scope,
      [&](int grid) -> const float3 * {
        return layout_valid && grid >= 0 && grid < ccg.grids_num ?
                   ccg.positions.data() + int64_t(grid) * ccg.grid_area : nullptr;
      },
      [](int, int) {});
  std::printf("[PERF02_SPARSE_OBSERVE] result=%s window=%llu captured=%llu "
              "changed_grids=%llu changed_samples=%llu bytes=%llu metadata=%llu "
              "reason=%d dense_baseline=0 authority=0\n",
              delta.valid ? "OBSERVED_UNVERIFIED" : "REFUSED",
              static_cast<unsigned long long>(scope.publication),
              static_cast<unsigned long long>(delta.captured_grids),
              static_cast<unsigned long long>(delta.changed_grids),
              static_cast<unsigned long long>(delta.changed_samples),
              static_cast<unsigned long long>(delta.bytes),
              static_cast<unsigned long long>(sparse.metadata_bytes()),
              int(sparse.failure()));
  std::fflush(stdout);
}

/* PERF03 observation only: metadata and observed writer epochs revoke a
 * diagnostic window. Equality is not a storage/lifetime guarantee. */
static uint64_t multires_perf03_layer_recipe(const MultiresModifierData &mmd)
{
  uint64_t hash = UINT64_C(14695981039346656037);
  const auto word = [&](uint64_t value) { hash = (hash ^ value) * UINT64_C(1099511628211); };
  word(uint64_t(mmd.modifier.persistent_uid));
  word(uint64_t(mmd.sculpt_layer_active));
  word(uint64_t(mmd.sculpt_layer_recording));
  word(uint64_t(mmd.sculpt_layer_uid_high_water));
  word(uint64_t(mmd.sculptlvl));
  word(uint64_t(mmd.totlvl));
  word(uint64_t(mmd.flags));
  word(uint64_t(mmd.sculpt_displacement_enabled));
  word(uint64_t(mmd.sculpt_shrinkwrap_enabled));
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    uint32_t strength_bits;
    std::memcpy(&strength_bits, &layer.strength, sizeof(strength_bits));
    word(uintptr_t(&layer));
    word(uintptr_t(layer.disps));
    word(uintptr_t(layer.base_deltas));
    word(uint64_t(layer.flag));
    word(uint64_t(layer.sculpt_uid));
    word(uint64_t(layer.level));
    word(uint64_t(layer.grids_num));
    word(uint64_t(layer.base_verts_num));
    word(strength_bits);
  }
  return hash;
}

static void multires_perf03_bind_layer_observation(const Mesh &mesh,
                                                   const MultiresModifierData &mmd,
                                                   SubdivCCG &ccg)
{
  std::lock_guard lock(ccg.sculpt_dirty_position_grids_mutex);
  const auto &epochs = mesh.runtime->multires_master_writes;
  const uint64_t window = ccg.sculpt_journal_baseline.active() ?
                              ccg.sculpt_journal_baseline.scope().publication :
                              ccg.sculpt_sparse_prewrite.state() ==
                                      bke::multires_journal::PrewriteState::Armed ?
                                  ccg.sculpt_sparse_prewrite.scope().publication : 0;
  if (!window || !epochs.layer_payload.read()) {
    ccg.sculpt_journal_baseline.retire();
    ccg.sculpt_sparse_prewrite.unknown_before_write();
    return;
  }
  ccg.sculpt_layer_observation = {window, multires_perf03_layer_recipe(mmd),
                                  epochs.layout.read(), epochs.displacement.read(),
                                  epochs.layer_payload.read()};
}

static void multires_perf03_validate_layer_observation(const Object &object,
                                                       const SculptSession &ss,
                                                       SubdivCCG &ccg)
{
  std::lock_guard lock(ccg.sculpt_dirty_position_grids_mutex);
  const auto &witness = ccg.sculpt_layer_observation;
  if (!witness.window) {
    return;
  }
  const MultiresModifierData *mmd = nullptr;
  for (const ModifierData &md : object.modifiers) {
    if (md.type == eModifierType_Multires &&
        reinterpret_cast<const MultiresModifierData *>(&md) == ss.multires_modifier)
    {
      mmd = reinterpret_cast<const MultiresModifierData *>(&md);
      break;
    }
  }
  const Mesh *mesh = id_cast<const Mesh *>(object.data);
  const auto &epochs = mesh->runtime->multires_master_writes;
  if (!mmd || ccg.dirty.masks || ccg.dirty.hidden ||
      !(ss.multires_owner.key() == bke::multires_owner::Key{
            object.id.session_uid, mesh->id.session_uid, mmd->modifier.persistent_uid}) ||
      witness.recipe != multires_perf03_layer_recipe(*mmd) ||
      witness.layout != epochs.layout.read() ||
      witness.displacement != epochs.displacement.read() ||
      witness.layer_payload != epochs.layer_payload.read())
  {
    std::printf("[PERF03_LAYER_OBSERVATION] result=REFUSED reason=recipe_or_master_changed authority=0\n");
    std::fflush(stdout);
    ccg.sculpt_journal_baseline.retire();
    ccg.sculpt_sparse_prewrite.unknown_before_write();
    ccg.sculpt_region_covered_window = 0;
    ccg.sculpt_region_changed_samples = 0;
    /* Keep the marker until clear; never turn a layer oracle into base evidence. */
  }
}

static void multires_sculpt_changes_sync(SculptSession &ss,
                                         bke::pbvh::Tree &pbvh,
                                         const SubdivCCG &ccg)
{
  SculptChangeSet &changes = ss.change_set;
  changes.position_grids.clear();
  sculpt_change_bits_reset(changes.mask_grids, ccg.grids_num);
  sculpt_change_bits_reset(changes.visibility_grids, ccg.grids_num);
  sculpt_change_bits_reset(changes.face_set_grids, ccg.grids_num);
  sculpt_change_bits_reset(changes.color_grids, ccg.grids_num);
  changes.positions_full = false;
  changes.masks_full = false;
  changes.visibility_full = false;
  changes.face_sets_full = false;
  changes.topology_changed = false;

  IndexMaskMemory position_memory;
  IndexMaskMemory mask_memory;
  IndexMaskMemory visibility_memory;
  IndexMaskMemory face_set_memory;
  IndexMaskMemory color_memory;
  IndexMaskMemory topology_memory;
  const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();

  const IndexMask position_nodes = pbvh.changed_nodes(bke::pbvh::ChangeType::Positions,
                                                       position_memory);
  const IndexMask mask_nodes = pbvh.changed_nodes(bke::pbvh::ChangeType::Masks, mask_memory);
  const IndexMask visibility_nodes = pbvh.changed_nodes(bke::pbvh::ChangeType::Visibility,
                                                         visibility_memory);
  const IndexMask face_set_nodes = pbvh.changed_nodes(bke::pbvh::ChangeType::FaceSets,
                                                       face_set_memory);
  const IndexMask color_nodes = pbvh.changed_color_nodes(color_memory);
  const IndexMask topology_nodes = pbvh.changed_nodes(bke::pbvh::ChangeType::Topology,
                                                       topology_memory);

  /* SCULPT_EXACT_DIRTY_GRIDS_CONSUMER_V1_2
   *
   * PBVH position tags are conservative: brush code commonly tags the full
   * node_mask although some grids inside those nodes received zero translation.
   *
   * Validate the exact writer journal as a SUBSET of the PBVH candidate region.
   * If valid, use only exact grids. If the writer did not participate, retain
   * the old PBVH node->grid expansion. */
  const char *exact_env = BLI_getenv("BLENDER_SCULPT_EXACT_GRID_JOURNAL");
  const bool exact_enabled =
      exact_env == nullptr || exact_env[0] == '\0' || exact_env[0] != '0';

  bool used_exact_position_grids = false;
  int exact_candidate_grids = 0;
  int pbvh_candidate_grids = 0;

  if (exact_enabled && !position_nodes.is_empty()) {
    BitVector<> pbvh_position_grids(ccg.grids_num, false);
    sculpt_change_mark_grids(position_nodes, nodes, pbvh_position_grids);
    pbvh_candidate_grids = sculpt_change_count(pbvh_position_grids);

    std::lock_guard<std::mutex> lock(ccg.sculpt_dirty_position_grids_mutex);
    exact_candidate_grids = int(ccg.sculpt_dirty_position_grids.size());

    bool exact_is_valid =
        !ccg.sculpt_seam_footprint_invalid &&
        ccg.sculpt_dirty_position_grid_flags.size() == ccg.grids_num &&
        !ccg.sculpt_dirty_position_grids.is_empty();

    if (exact_is_valid) {
      for (const int grid : ccg.sculpt_dirty_position_grids) {
        if (grid < 0 || grid >= ccg.grids_num || !pbvh_position_grids[grid]) {
          exact_is_valid = false;
          break;
        }
      }
    }

    if (exact_is_valid) {
      changes.position_grids.extend(ccg.sculpt_dirty_position_grids.as_span());
      used_exact_position_grids = true;
    }
    else {
      changes.position_grids.reserve(pbvh_candidate_grids);
      for (const int grid : pbvh_position_grids.index_range()) {
        if (pbvh_position_grids[grid]) {
          changes.position_grids.append(grid);
        }
      }
    }
  }
  else if (!position_nodes.is_empty()) {
    sculpt_change_mark_grid_indices(position_nodes, nodes, ccg.grids_num, changes.position_grids);
    pbvh_candidate_grids = int(changes.position_grids.size());
  }

  if (const char *trace = BLI_getenv("BLENDER_SCULPT_PERF_LOG");
      trace != nullptr && trace[0] != '\0' && trace[0] != '0')
  {
    std::fprintf(stderr,
                 "[SCULPT_EXACT_GRIDS] mode=%s exact=%d pbvh=%d committed=%d nodes=%lld total=%d\n",
                 used_exact_position_grids ? "EXACT" : "PBVH_FALLBACK",
                 exact_candidate_grids,
                 pbvh_candidate_grids,
                 int(changes.position_grids.size()),
                 static_cast<long long>(position_nodes.size()),
                 ccg.grids_num);
  }
  sculpt_change_mark_grids(mask_nodes, nodes, changes.mask_grids);
  sculpt_change_mark_grids(visibility_nodes, nodes, changes.visibility_grids);
  sculpt_change_mark_grids(face_set_nodes, nodes, changes.face_set_grids);
  sculpt_change_mark_grids(color_nodes, nodes, changes.color_grids);
  changes.channel_revisions = pbvh.channel_revisions();
  const bool owner_observed = ss.multires_owner.observe(ss.multires_owner.view(), changes.channel_revisions);
  if (bke::multires_journal::baseline_enabled()) {
    multires_journal_compare_baseline(
        ss, ccg, position_nodes, nodes, owner_observed && topology_nodes.is_empty());
  }
  if (ccg.dirty.coords) {
    multires_perf02_sparse_observe(ss, ccg, owner_observed && topology_nodes.is_empty());
  }
  if (bke::multires_journal::runtime_enabled()) {
    std::lock_guard<std::mutex> lock(ccg.sculpt_dirty_position_grids_mutex);
    /* The actual publication epoch has not been wired yet; 1 is an
     * initial observation interval, never a proof of publication. */
    const bke::multires_journal::Scope scope{ss.multires_owner.epoch(),
                                            ss.multires_owner.view(),
                                            1, ccg.level, ccg.grids_num, ccg.grid_area};
    auto &audit = ccg.sculpt_journal_observation;
    if (owner_observed) {
      audit.bind_unknown(scope);
    }
    else {
      audit.invalidate();
    }
    std::printf("[T15_JOURNAL_OBSERVATION] owner=%llu view=%llu interval=unbound "
                "coverage=%d tracked=%llu untracked=%llu invalidations=%llu "
                "coords_pending=%d exact_grids=%d pbvh_grids=%d authority=0\n",
                static_cast<unsigned long long>(scope.owner),
                static_cast<unsigned long long>(scope.view), int(audit.observation.coverage()),
                static_cast<unsigned long long>(audit.tracked),
                static_cast<unsigned long long>(audit.untracked),
                static_cast<unsigned long long>(audit.invalidations), int(ccg.dirty.coords),
                exact_candidate_grids, pbvh_candidate_grids);
  }
  if (const char *audit = BLI_getenv("BLENDER_MULTIRES_SHARED_AUDIT");
      audit && audit[0] == '1' && audit[1] == '\0') {
    const auto &r = changes.channel_revisions.channel;
    using bke::multires_changes::Channel;
    std::printf("[MULTIRES_SHARED_T12] tree=%p level=%d grids=%d "
                "positions=%d colors=%d masks=%d facesets=%d visibility=%d "
                "rev_pos=%llu rev_color=%llu rev_mask=%llu rev_faceset=%llu "
                "rev_visibility=%llu rev_topology=%llu exhausted=%d\n",
                static_cast<const void *>(&pbvh), ccg.level, ccg.grids_num,
                int(changes.position_grids.size()), sculpt_change_count(changes.color_grids),
                sculpt_change_count(changes.mask_grids), sculpt_change_count(changes.face_set_grids),
                sculpt_change_count(changes.visibility_grids),
                static_cast<unsigned long long>(r[size_t(Channel::Positions)]),
                static_cast<unsigned long long>(r[size_t(Channel::Colors)]),
                static_cast<unsigned long long>(r[size_t(Channel::Masks)]),
                static_cast<unsigned long long>(r[size_t(Channel::FaceSets)]),
                static_cast<unsigned long long>(r[size_t(Channel::Visibility)]),
                static_cast<unsigned long long>(r[size_t(Channel::Topology)]),
                int(changes.channel_revisions.exhausted));
    const auto &owner = ss.multires_owner;
    const auto &observed = owner.notifications();
    std::printf("[MULTIRES_OWNER_T12] epoch=%llu view=%llu object=%llu mesh=%llu modifier=%d "
                "notifications=%llu,%llu,%llu,%llu,%llu,%llu exhausted=%d authoritative=0\n",
                static_cast<unsigned long long>(owner.epoch()),
                static_cast<unsigned long long>(owner.view()),
                static_cast<unsigned long long>(owner.key().object),
                static_cast<unsigned long long>(owner.key().mesh), owner.key().modifier,
                static_cast<unsigned long long>(observed.channel[0]),
                static_cast<unsigned long long>(observed.channel[1]),
                static_cast<unsigned long long>(observed.channel[2]),
                static_cast<unsigned long long>(observed.channel[3]),
                static_cast<unsigned long long>(observed.channel[4]),
                static_cast<unsigned long long>(observed.channel[5]), int(observed.exhausted));
  }

  /* A dirty CCG domain without a PBVH subset is legal (scripts, rebuilds, non-brush tools).
   * Preserve correctness by explicitly promoting only that domain to a full update. */
  using bke::multires_changes::Footprint;
  using bke::multires_changes::footprint;
  changes.positions_full = (ccg.dirty.coords && ccg.sculpt_seam_footprint_invalid) ||
                           footprint(ccg.dirty.coords, position_nodes.size()) == Footprint::Full;
  changes.masks_full = (ccg.dirty.masks && ccg.sculpt_seam_footprint_invalid) ||
                       footprint(ccg.dirty.masks, mask_nodes.size()) == Footprint::Full;
  changes.visibility_full = footprint(ccg.dirty.hidden, visibility_nodes.size()) == Footprint::Full;
  changes.topology_changed = !topology_nodes.is_empty();
  if (ccg.sculpt_seam_footprint_invalid) {
    std::printf("[T1532_FALLBACK_SYNC] positions_full=%d masks_full=%d "
                "coords_pending=%d masks_pending=%d authority=0\n",
                int(changes.positions_full), int(changes.masks_full),
                int(ccg.dirty.coords), int(ccg.dirty.masks));
    std::fflush(stdout);
  }
  changes.revision++;
}

/* XP01-B5b0: bounded representation replay, not an independent writer
 * observer. Run only on a quiescent snapshot under the existing journal
 * mutex. Full word parity also detects set bits outside listed grids.
 * Never changes the native footprint, publication, or clear decision. */
static void multires_xperf_shadow_replay(const SculptSession &ss, const SubdivCCG &ccg)
{
  using namespace bke::xperf;
  static const bool enabled = [] {
    const char *v = std::getenv("BLENDER_MULTIRES_XPERF_JOURNAL_REPLAY");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  if (!enabled) {
    return;
  }
  const int64_t samples = ccg.positions.size();
  const auto &bits = ccg.sculpt_dirty_position_sample_flags;
  if (ccg.dirty.coords || ccg.sculpt_seam_footprint_invalid || samples <= 0 ||
      ccg.grids_num <= 0 || ccg.grid_area <= 0 ||
      samples != int64_t(ccg.grids_num) * ccg.grid_area ||
      bits.size() != samples || ss.multires_owner.notifications().exhausted ||
      !ss.multires_owner.epoch() || !ss.multires_owner.view())
  {
    std::printf("[XPERF_JOURNAL_REPLAY] result=SKIP_LAYOUT authority=0\n");
    return;
  }
  /* A local snapshot ticket, not a native publication epoch. The object
   * never escapes this locked call, so no persistent ticket is allocated. */
  const Ticket ticket{ss.multires_owner.epoch(), ss.multires_owner.view(), 1,
                      ccg.level, ccg.grids_num, ccg.grid_area};
  const uint64_t n = uint64_t(samples);
  /* Bounded work as well as requested page storage. This shadow may
   * scan the complete native bitmap but never the dense positions. */
  constexpr uint64_t word_budget = 8 * 1024 * 1024;
  if ((n - 1) / 64 + 1 > word_budget) {
    std::printf("[XPERF_JOURNAL_REPLAY] result=SKIP_WORK_BUDGET authority=0\n");
    return;
  }
  const uint64_t pages = (n - 1) / 4096 + 1;
  Journal replay;
  if (!replay.bind(ticket, 2 * 1024 * 1024, std::min<uint64_t>(pages, 2048))) {
    std::printf("[XPERF_JOURNAL_REPLAY] result=SKIP_BUDGET authority=0\n");
    return;
  }
  const auto low = [](uint64_t count) -> uint64_t {
    return count == 64 ? ~uint64_t(0) : (uint64_t(1) << count) - 1;
  };
  const auto *words = bits.data();
  bool ok = true;
  uint64_t visited_words = 0;
  const auto &flags = ccg.sculpt_dirty_position_grid_flags;
  for (const int grid : ccg.sculpt_dirty_position_grids) {
    if (grid < 0 || grid >= ccg.grids_num || flags.size() != ccg.grids_num || !flags[grid]) {
      ok = false;
      break;
    }
    uint64_t begin = uint64_t(grid) * uint64_t(ccg.grid_area);
    const uint64_t end = begin + uint64_t(ccg.grid_area);
    while (begin < end) {
      if (++visited_words > word_budget) {
        std::printf("[XPERF_JOURNAL_REPLAY] result=SKIP_WORK_BUDGET authority=0\n");
        return;
      }
      const uint64_t offset = begin % 64;
      const uint64_t count = std::min<uint64_t>(end - begin, 64 - offset);
      const uint64_t mask = words[begin / 64] & (low(count) << offset);
      if (!replay.mark_word(ticket, begin / 64, mask)) {
        ok = false;
        break;
      }
      begin += count;
    }
    if (!ok) {
      break;
    }
  }
  uint64_t mismatch_words = 0;
  if (ok) {
    for (uint64_t i = 0; i < replay.word_count(); ++i) {
      uint64_t expected = words[i];
      if (i == replay.word_count() - 1 && n % 64) {
        expected &= low(n % 64);
      }
      mismatch_words += replay.word(i) != expected;
    }
  }
  std::printf("[XPERF_JOURNAL_REPLAY] result=%s words=%llu mismatch_words=%llu "
              "pages=%llu reserved_bytes=%llu authority=0\n",
              !ok ? "REFUSED" : mismatch_words ? "MISMATCH" : "MATCH",
              static_cast<unsigned long long>(ok ? replay.word_count() : 0),
              static_cast<unsigned long long>(mismatch_words),
              static_cast<unsigned long long>(replay.active_pages()),
              static_cast<unsigned long long>(replay.bytes()));
}

static void multires_sculpt_changes_clear(SculptSession &ss, bke::pbvh::Tree &pbvh)
{
  SculptChangeSet &changes = ss.change_set;
  changes.position_grids.clear();
  changes.mask_grids.fill(false);
  changes.visibility_grids.fill(false);
  changes.face_set_grids.fill(false);
  changes.color_grids.fill(false);
  /* Keep the last observed generation; clearing footprints is not mutation. */
  changes.positions_full = false;
  changes.masks_full = false;
  changes.visibility_full = false;
  changes.face_sets_full = false;
  changes.topology_changed = false;

  /* Clear only the recorded exact footprint after a successful flush. */
  if (SubdivCCG *ccg = ss.subdiv_ccg) {
    std::lock_guard<std::mutex> lock(ccg->sculpt_dirty_position_grids_mutex);
    multires_xperf_shadow_replay(ss, *ccg);
    /* Any native journal clear ends this diagnostic window, even attribute-only.
     * Sparse arming still requires a subsequent independent clean baseline. */
    ccg->sculpt_journal_baseline.retire();
    ccg->sculpt_layer_observation = {};
    if (bke::multires_journal::sparse_prewrite_shadow_enabled()) {
      if (ccg->dirty.coords) {
        ccg->sculpt_sparse_prewrite.unknown_before_write();
      }
      else {
        ccg->sculpt_sparse_prewrite.retire_after_verified_boundary();
      }
    }
    ccg->sculpt_region_covered_window = 0;
    ccg->sculpt_region_changed_samples = 0;
    ccg->sculpt_region_publication.reset();
    if (ccg->sculpt_seam_footprint_invalid) {
      /* Successful conservative publication consumes the entire suspect
       * footprint, including any flags outside the recorded grid vector. */
      ccg->sculpt_dirty_position_sample_flags.resize(0);
      ccg->sculpt_dirty_position_grid_flags = {};
    }
    ccg->sculpt_seam_footprint_invalid = false;
    /* SCULPT_EXACT_DIRTY_SAMPLES_CLEAR_V1_1
     * Clear only samples belonging to exact dirty grids. This keeps successful
     * tiny commits O(dirty grids * grid area), not O(total Multires samples). */
    if (ccg->sculpt_dirty_position_sample_flags.size() == ccg->positions.size() &&
        ccg->grid_area > 0)
    {
      /* XPERF: only change the representation-level clearing operation.
       * Keep the existing successful-publication boundary, mutex, recorded
       * grid set and conservative invalid-footprint path. Partial words may
       * contain samples from neighboring grids and must not be erased. */
      const char *word_env = BLI_getenv("BLENDER_MULTIRES_XPERF_WORD_CLEAR");
      /* Operational A/B candidate only: an unset override selects the guarded
       * word route. Explicit 0 or an invalid override keeps the legacy loop.
       * The publication boundary, extent checks and fallback remain unchanged. */
      const bool word_clear = !word_env || (word_env[0] == '1' && word_env[1] == '\0');
      MutableBitSpan sample_flags = ccg->sculpt_dirty_position_sample_flags;
      const bool use_words = word_clear && !ccg->dirty.coords &&
          ccg->grids_num >= 0 &&
          int64_t(ccg->grids_num) * int64_t(ccg->grid_area) == sample_flags.size();
      uint64_t cleared_grids = 0;
      for (const int grid : ccg->sculpt_dirty_position_grids) {
        if (grid < 0 || grid >= ccg->grids_num) {
          continue;
        }
        const int64_t sample_base = int64_t(grid) * int64_t(ccg->grid_area);
        if (use_words) {
          sample_flags.slice(IndexRange(sample_base, ccg->grid_area)).reset_all();
        }
        else {
          for (int i = 0; i < ccg->grid_area; i++) {
            sample_flags[sample_base + i].reset();
          }
        }
        ++cleared_grids;
      }
      const char *word_trace = BLI_getenv("BLENDER_MULTIRES_XPERF_TRACE");
      if (word_clear && word_trace && word_trace[0] == '1' && word_trace[1] == '\0') {
        std::printf("[XPERF_WORD_CLEAR] route=%s grids=%llu slots=%llu authority=0\n",
                    use_words ? "WORD" : "LEGACY",
                    static_cast<unsigned long long>(cleared_grids),
                    static_cast<unsigned long long>(cleared_grids * uint64_t(ccg->grid_area)));
      }
    }
    else {
      ccg->sculpt_dirty_position_sample_flags.resize(0);
    }
    if (ccg->sculpt_dirty_position_grid_flags.size() == ccg->grids_num) {
      for (const int grid : ccg->sculpt_dirty_position_grids) {
        if (grid >= 0 && grid < ccg->grids_num) {
          ccg->sculpt_dirty_position_grid_flags[grid] = false;
        }
      }
    }
    else {
      ccg->sculpt_dirty_position_grid_flags = {};
    }
    ccg->sculpt_dirty_position_grids.clear();
  }
  pbvh.clear_changes();
}


enum class MultiresLocalCommitResult {
  NotApplicable,
  Success,
  Failure,
};

/* SCULPT_LOCAL_COMMIT_DEFAULT_ON_V1
 *
 * The local top-level commit path is now the normal path. It already has
 * conservative fallbacks for unsupported cases, uses the compact ChangeSet
 * dirty-grid list and preserves sparse Sculpt Layer payloads.
 *
 * Set BLENDER_SCULPT_LOCAL_COMMIT=0 to force the legacy/global path for A/B
 * testing or emergency fallback. Any other value, or an unset variable,
 * keeps the local path enabled. */
static bool multires_sculpt_local_commit_enabled()
{
  static const bool enabled = []() {
    const char *value = BLI_getenv("BLENDER_SCULPT_LOCAL_COMMIT");
    if (value == nullptr || value[0] == '\0') {
      return true;
    }
    return value[0] != '0';
  }();
  return enabled;
}

/* Conservative V4 fast path: only top-level coordinate-only edits with a known
 * local region. Everything else keeps using the established global V3.1 path. */
/* LAYER_COMMIT_LOCAL_PROFILE_V2C
 * Diagnostic timing only. Does not change local-commit behavior. */
static bool multires_layer_commit_trace_enabled()
{
  const char *value = BLI_getenv("BLENDER_LAYER_RESP_TRACE");
  return value != nullptr && value[0] != '\0' && value[0] != '0';
}

/* LAYER_COMMIT_FAST_TANGENT_SOLVE_V1
 *
 * The Multires tangent frame has normalized X/Y axes and a normalized Z axis
 * built from cross(X,Y). Z is therefore orthogonal to the tangent plane while
 * X and Y are not required to be mutually orthogonal.
 *
 * Solve D = X*x + Y*y + Z*z as a 2x2 Gram solve for x/y plus dot(D,Z),
 * avoiding a generic 3x3 matrix inverse for the normal well-conditioned case.
 * Near-degenerate tangent frames keep the established math::invert fallback.
 *
 * Opt-in for the first runtime A/B pass:
 *   BLENDER_SCULPT_FAST_TANGENT_SOLVE=1
 */
static bool multires_sculpt_fast_tangent_solve_enabled()
{
  const char *value = BLI_getenv("BLENDER_SCULPT_FAST_TANGENT_SOLVE");
  return value != nullptr && value[0] != '\0' && value[0] != '0';
}

static float3 multires_sculpt_tangent_solve_fast(const float3x3 &tangent,
                                                 const float3 &object_delta)
{
  const float3 tx = tangent.x_axis();
  const float3 ty = tangent.y_axis();
  const float3 tz = tangent.z_axis();

  const float xy = math::dot(tx, ty);
  const float denom = 1.0f - xy * xy;

  /* Keep the legacy solve for strongly skewed / nearly degenerate frames.
   * The threshold is deliberately conservative for the first A/B build. */
  if (!std::isfinite(denom) || denom <= 1.0e-3f) {
    return math::invert(tangent) * object_delta;
  }

  const float dx = math::dot(object_delta, tx);
  const float dy = math::dot(object_delta, ty);
  const float inv_denom = 1.0f / denom;

  return float3((dx - xy * dy) * inv_denom,
                (dy - xy * dx) * inv_denom,
                math::dot(object_delta, tz));
}

/* LAYER_COMMIT_BASE_FRAME_CACHE_V1
 * LAYER_COMMIT_BASE_FRAME_CACHE_V1_1
 * LAYER_COMMIT_BASE_FRAME_CACHE_V2_RING
 * LAYER_COMMIT_BASE_FRAME_CACHE_V2_1_LINEAR
 * LAYER_COMMIT_BASE_FRAME_CACHE_V3_PRESOLVED
 *
 * V3: cached frames store the already-solved tangent dual basis instead of the
 * original tangent matrix. Cache hits therefore avoid Gram construction/division
 * and execute only three dot products for object->tangent conversion.
 *
 * V2.1: replacement candidates are collected once per Commit. This makes cache
 * lookup O(dirty_grids + cache_capacity), avoiding repeated full-cache scans when
 * a Commit contains more dirty grids than the bounded cache can hold.
 *
 * V2: bounded moving working-set cache. Once full, stale slots not referenced by
 * the current Commit are replaced in ring order. Slots already used by the current
 * Commit are pinned until the solve finishes, so parallel grid solving never aliases
 * two dirty grids to the same cache storage.
 *
 * V1.1: do not key cache validity on MultiresReshapeContext::subdiv pointer.
 * The evaluation context may recreate an equivalent Subdiv evaluator for every Commit,
 * making that pointer transient and forcing a false cache reset. Exact evaluated-cage
 * fingerprint + object/modifier identity + level/layout remain the validity key.
 *
 * Bounded cache for the expensive base-limit evaluation used by local Sculpt Layer Commit.
 * A frame is immutable while the evaluated base cage/topology and Multires level are unchanged.
 * The cache is deliberately single-object/single-layout and bounded by grid count so it cannot
 * silently grow to the size of an entire very-high-resolution Multires surface.
 *
 * First A/B build is opt-in:
 *   BLENDER_SCULPT_COMMIT_FRAME_CACHE=1
 * Optional capacity (grids, default 8192):
 *   BLENDER_SCULPT_COMMIT_FRAME_CACHE_GRIDS=8192
 */
struct MultiresCommitBaseFrame {
  float3 P;
  float3 dual_x;
  float3 dual_y;
  float3 dual_z;
};

/* Pre-solved tangent dual basis for cached Commit frames.
 *
 * For the normal FAST_GRAM case this is algebraically identical to
 * multires_sculpt_tangent_solve_fast(), but moves the tangent-only work out of
 * every later Commit hit. Near-degenerate frames preserve the established
 * generic-inverse fallback exactly. */
static bool multires_sculpt_tangent_dual_fast(const float3x3 &tangent,
                                              float3 &r_dual_x,
                                              float3 &r_dual_y,
                                              float3 &r_dual_z)
{
  const float3 tx = tangent.x_axis();
  const float3 ty = tangent.y_axis();
  const float3 tz = tangent.z_axis();

  const float xy = math::dot(tx, ty);
  const float denom = 1.0f - xy * xy;

  if (std::isfinite(denom) && denom > 1.0e-3f) {
    const float inv_denom = 1.0f / denom;
    r_dual_x = (tx - ty * xy) * inv_denom;
    r_dual_y = (ty - tx * xy) * inv_denom;
    r_dual_z = tz;
    return true;
  }

  const float determinant = math::determinant(tangent);
  if (!std::isfinite(determinant) || std::abs(determinant) < 1.0e-12f) {
    return false;
  }

  /* Build rows of the inverse without relying on matrix storage order. */
  const float3x3 inv = math::invert(tangent);
  const float3 c0 = inv * float3(1.0f, 0.0f, 0.0f);
  const float3 c1 = inv * float3(0.0f, 1.0f, 0.0f);
  const float3 c2 = inv * float3(0.0f, 0.0f, 1.0f);
  r_dual_x = float3(c0.x, c1.x, c2.x);
  r_dual_y = float3(c0.y, c1.y, c2.y);
  r_dual_z = float3(c0.z, c1.z, c2.z);
  return true;
}

static float3 multires_sculpt_tangent_solve_dual(const MultiresCommitBaseFrame &frame,
                                                 const float3 &object_delta)
{
  return float3(math::dot(object_delta, frame.dual_x),
                math::dot(object_delta, frame.dual_y),
                math::dot(object_delta, frame.dual_z));
}

/* LAYER_COMMIT_FRAME_CACHE_V4_GRID_BATCH_BUILD
 *
 * Build one complete cached base-frame grid while hoisting all metadata which
 * is invariant across its samples. V4.3a made a single sample evaluation
 * cheaper; V4 resolves face/corner/PTex metadata only once per grid instead of
 * once per 17x17 sample.
 *
 * The actual OpenSubdiv limit evaluation and tangent construction are the same
 * operations as multires_reshape_evaluate_base_mesh_limit_at_grid(), so the
 * resulting cached P + dual basis has the same semantics as V3. */
static bool multires_sculpt_commit_build_base_frame_grid_fast(
    const MultiresReshapeContext &context,
    const int grid,
    const int side,
    const float inv_side,
    MultiresCommitBaseFrame *frames)
{
  if (frames == nullptr || side < 2 || grid < 0 || grid >= context.num_grids ||
      context.grid_to_face_index.size() != context.num_grids)
  {
    return false;
  }

  const int face_index = context.grid_to_face_index[grid];
  if (face_index < 0 || face_index >= context.base_faces.size()) {
    return false;
  }

  const int face_start_grid = context.face_start_grid_index[face_index];
  const int corner = grid - face_start_grid;
  const int face_corners = int(context.base_faces[face_index].size());
  if (corner < 0 || corner >= face_corners) {
    return false;
  }

  const bool is_quad = face_corners == 4;
  const int ptex_face_index =
      context.face_ptex_offset[face_index] + (is_quad ? 0 : corner);
  const int tangent_corner = is_quad ? corner : 0;

  for (int y = 0; y < side; y++) {
    const float grid_v = float(y) * inv_side;
    for (int x = 0; x < side; x++) {
      const int i = y * side + x;
      const float grid_u = float(x) * inv_side;

      float ptex_u;
      float ptex_v;
      if (is_quad) {
        bke::subdiv::rotate_grid_to_quad(
            corner, grid_u, grid_v, &ptex_u, &ptex_v);
      }
      else {
        bke::subdiv::grid_uv_to_ptex_face_uv(
            grid_u, grid_v, &ptex_u, &ptex_v);
      }

      MultiresCommitBaseFrame &frame = frames[i];
      float3 dPdu;
      float3 dPdv;
      bke::subdiv::eval_limit_point_and_derivatives(context.subdiv,
                                                     ptex_face_index,
                                                     ptex_u,
                                                     ptex_v,
                                                     frame.P,
                                                     dPdu,
                                                     dPdv);

      float3x3 tangent;
      BKE_multires_construct_tangent_matrix(
          tangent, dPdu, dPdv, tangent_corner);

      if (!multires_sculpt_tangent_dual_fast(
              tangent, frame.dual_x, frame.dual_y, frame.dual_z))
      {
        return false;
      }
    }
  }
  return true;
}


struct MultiresCommitBaseFrameCache {
  const Mesh *mesh = nullptr;
  const MultiresModifierData *mmd = nullptr;
  uint64_t fingerprint = 0;
  int level = -1;
  int side = 0;
  int area = 0;
  int grids_num = 0;
  int capacity_grids = 0;
  int cached_grids = 0;
  int next_replace_slot = 0;
  std::unique_ptr<int[]> grid_slots;
  std::unique_ptr<int[]> slot_grids;
  std::unique_ptr<uint8_t[]> slot_ready;
  std::unique_ptr<MultiresCommitBaseFrame[]> frames;

  void configure(const Mesh &new_mesh,
                 const MultiresModifierData &new_mmd,
                 const uint64_t new_fingerprint,
                 const int new_level,
                 const int new_side,
                 const int new_area,
                 const int new_grids_num,
                 const int new_capacity_grids)
  {
    const bool same_layout = area == new_area && grids_num == new_grids_num &&
                             capacity_grids == new_capacity_grids && grid_slots &&
                             (new_capacity_grids == 0 || slot_grids) &&
                             slot_ready && (new_capacity_grids == 0 || frames);

    if (!same_layout) {
      grid_slots.reset(new_capacity_grids > 0 ? new int[new_grids_num] : nullptr);
      slot_grids.reset(new_capacity_grids > 0 ? new int[new_capacity_grids] : nullptr);
      slot_ready.reset(new_capacity_grids > 0 ? new uint8_t[new_capacity_grids] : nullptr);
      frames.reset(new_capacity_grids > 0 ?
                       new MultiresCommitBaseFrame[int64_t(new_capacity_grids) * new_area] :
                       nullptr);
    }

    if (new_capacity_grids > 0) {
      std::fill_n(grid_slots.get(), new_grids_num, -1);
    }
    if (new_capacity_grids > 0) {
      std::fill_n(slot_grids.get(), new_capacity_grids, -1);
      std::fill_n(slot_ready.get(), new_capacity_grids, uint8_t(0));
    }

    mesh = &new_mesh;
    mmd = &new_mmd;
    fingerprint = new_fingerprint;
    level = new_level;
    side = new_side;
    area = new_area;
    grids_num = new_grids_num;
    capacity_grids = new_capacity_grids;
    cached_grids = 0;
    next_replace_slot = 0;
  }

  MultiresCommitBaseFrame *slot_frames(const int slot)
  {
    return frames.get() + int64_t(slot) * int64_t(area);
  }
};

static MultiresCommitBaseFrameCache &multires_sculpt_commit_base_frame_cache()
{
  static MultiresCommitBaseFrameCache cache;
  return cache;
}

static std::mutex &multires_sculpt_commit_base_frame_cache_mutex()
{
  static std::mutex mutex;
  return mutex;
}

static bool multires_sculpt_commit_base_frame_cache_enabled()
{
  const char *value = BLI_getenv("BLENDER_SCULPT_COMMIT_FRAME_CACHE");
  return value != nullptr && value[0] != '\0' && value[0] != '0';
}

/* Total budget shared by the frame and layer-delta caches. An explicit setting wins.
 * The automatic budget also observes currently available RAM, so a large scene does not retain
 * workstation-sized rebuildable caches while the operating system is under pressure. */
static int64_t multires_layer_cache_budget_bytes()
{
  constexpr int64_t mib = int64_t(1024) * 1024;
  const char *value = BLI_getenv("BLENDER_SCULPT_LAYER_CACHE_MB");
  if (value != nullptr && value[0] != '\0') {
    char *end = nullptr;
    const long parsed = std::strtol(value, &end, 10);
    if (end == value || *end != '\0' || parsed < 0) {
      return -1;
    }
    return int64_t(std::min<long>(parsed, 32768)) * mib;
  }

  const uint64_t physical = BLI_system_memory_physical_total_bytes();
  int64_t budget = physical == 0 ? 256 * mib :
      std::clamp<int64_t>(int64_t(physical / 50), 128 * mib, 1024 * mib);
  const char *adaptive = BLI_getenv("BLENDER_SCULPT_LAYER_CACHE_ADAPTIVE");
  if (adaptive != nullptr && adaptive[0] == '0' && adaptive[1] == '\0') {
    return budget;
  }
  const uint64_t available = BLI_system_memory_physical_available_bytes();
  if (available == 0) {
    return budget;
  }
  const int64_t available_mib = int64_t(available / uint64_t(mib));
  const int64_t desired_cap = available_mib < 2048 ? 0 :
                              available_mib < 4096 ? 64 * mib :
                              available_mib < 8192 ? 128 * mib :
                              available_mib < 16384 ? 256 * mib : budget;

  /* Drop cache capacity immediately under pressure, but require extra headroom
   * before growing again. This prevents repeated cache rebuilds when the OS
   * reports memory close to a tier boundary. */
  static std::mutex tier_mutex;
  static int64_t retained_cap = -1;
  std::lock_guard<std::mutex> lock(tier_mutex);
  if (retained_cap < 0 || desired_cap < retained_cap) {
    retained_cap = desired_cap;
  }
  else if (desired_cap > retained_cap) {
    const int64_t grow_threshold_mib = retained_cap < 64 * mib ? 3072 :
                                       retained_cap < 128 * mib ? 6144 :
                                       retained_cap < 256 * mib ? 10240 : 18432;
    if (available_mib >= grow_threshold_mib) {
      retained_cap = desired_cap;
    }
  }
  const int64_t result = std::min(budget, retained_cap);
  if (BLI_getenv("BLENDER_LAYER_RESP_TRACE")) {
    std::printf("[LAYER_CACHE_ADAPTIVE] available=%.1fMiB desired=%.1fMiB retained=%.1fMiB base=%.1fMiB result=%.1fMiB\n",
                double(available) / double(mib),
                double(desired_cap) / double(mib),
                double(retained_cap) / double(mib),
                double(budget) / double(mib),
                double(result) / double(mib));
  }
  return result;
}

static int multires_sculpt_commit_base_frame_cache_capacity()
{
  constexpr int default_capacity = 8192;
  constexpr int max_capacity = 32768;
  const char *value = BLI_getenv("BLENDER_SCULPT_COMMIT_FRAME_CACHE_GRIDS");
  if (value == nullptr || value[0] == '\0') {
    return default_capacity;
  }
  char *end = nullptr;
  const long parsed = std::strtol(value, &end, 10);
  if (end == value) {
    return default_capacity;
  }
  return std::clamp(int(parsed), 0, max_capacity);
}

static void multires_commit_hash_u32(uint64_t &hash, const uint32_t value)
{
  hash ^= uint64_t(value);
  hash *= UINT64_C(1099511628211);
}

static void multires_commit_hash_int(uint64_t &hash, const int value)
{
  multires_commit_hash_u32(hash, uint32_t(value));
}

static void multires_commit_hash_float(uint64_t &hash, const float value)
{
  uint32_t bits = 0;
  static_assert(sizeof(bits) == sizeof(value));
  std::memcpy(&bits, &value, sizeof(bits));
  multires_commit_hash_u32(hash, bits);
}

static uint64_t multires_sculpt_commit_base_fingerprint(const MultiresReshapeContext &context,
                                                         const int level)
{
  uint64_t hash = UINT64_C(1469598103934665603);
  multires_commit_hash_int(hash, level);
  multires_commit_hash_int(hash, int(context.base_positions.size()));
  multires_commit_hash_int(hash, int(context.base_edges.size()));
  multires_commit_hash_int(hash, int(context.base_faces.size()));
  multires_commit_hash_int(hash, int(context.base_corner_verts.size()));
  multires_commit_hash_int(hash, int(context.base_corner_edges.size()));

  /* Hash the exact evaluated cage used to build the limit surface. This catches Edit Mode,
   * shape/deform changes before Multires and Conform Base without depending on a fragile
   * external revision counter. */
  for (const float3 &P : context.base_positions) {
    multires_commit_hash_float(hash, P.x);
    multires_commit_hash_float(hash, P.y);
    multires_commit_hash_float(hash, P.z);
  }
  for (const int2 &edge : context.base_edges) {
    multires_commit_hash_int(hash, edge.x);
    multires_commit_hash_int(hash, edge.y);
  }
  for (const int v : context.base_corner_verts) {
    multires_commit_hash_int(hash, v);
  }
  for (const int e : context.base_corner_edges) {
    multires_commit_hash_int(hash, e);
  }
  for (const int face : context.base_faces.index_range()) {
    const IndexRange range = context.base_faces[face];
    multires_commit_hash_int(hash, int(range.start()));
    multires_commit_hash_int(hash, int(range.size()));
  }
  return hash;
}


/* LAYER_VISIBLE_DIRECT_DELTA_V2_1_BKE */
/* LAYER_WEIGHT_INCREMENTAL_V2_2
 * One engine for Visible and Strength. The layer payload is tangent-space;
 * weight_delta is simply new_weight-old_weight.
 *
 * Cache hits reuse the Commit V3 pre-solved dual basis. The primal tangent
 * basis is reconstructed from the reciprocal basis with cross products, which
 * is far cheaper than another OpenSubdiv limit/derivative evaluation.
 */

/* LAYER_WEIGHT_HOT_OBJECT_DELTA_CACHE_V1 */
struct MultiresWeightHotDeltaCache {
  const Mesh *mesh=nullptr;
  const MultiresModifierData *mmd=nullptr;
  const MultiresSculptLayer *layer=nullptr;
  const MDisps *layer_disps=nullptr;
  uint64_t fingerprint=0;
  int level=-1, side=0, area=0, grids_num=0;
  Array<int> grids;
  Array<int> grid_offsets;
  Array<float3> deltas;
  void clear()
  {
    mesh=nullptr; mmd=nullptr; layer=nullptr; layer_disps=nullptr;
    fingerprint=0; level=-1; side=area=grids_num=0;
    grids={}; grid_offsets={}; deltas={};
  }
};
static MultiresWeightHotDeltaCache &multires_weight_hot_delta_cache()
{
  static MultiresWeightHotDeltaCache cache;
  return cache;
}
/* LAYER_WEIGHT_MULTI_CACHE_V01: bounded, opt-in; legacy engine remains available. */
static bool multires_weight_multi_cache_enabled()
{
  static const bool enabled = []() {
    const char *v = BLI_getenv("BLENDER_SCULPT_WEIGHT_MULTI_CACHE");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  return enabled;
}

static int64_t multires_weight_multi_cache_budget()
{
  static const int64_t bytes = []() -> int64_t {
    const char *v = BLI_getenv("BLENDER_SCULPT_WEIGHT_MULTI_CACHE_MB");
    if (!v || !v[0]) return std::max<int64_t>(0, multires_layer_cache_budget_bytes() / 2);
    char *end = nullptr;
    const long mb = std::strtol(v, &end, 10);
    /* Invalid settings disable the new cache rather than request unbounded RAM. */
    if (end == v || *end != '\0' || mb < 0 || mb > 8192) return 0;
    return int64_t(mb) * 1024 * 1024;
  }();
  return bytes;
}

using MultiresWeightMultiCache =
    bke::multires_layers::weight_multi_v01::BoundedLRU<MultiresWeightHotDeltaCache>;
static MultiresWeightMultiCache &multires_weight_multi_cache()
{
  static MultiresWeightMultiCache cache;
  return cache;
}

static std::mutex &multires_weight_hot_delta_cache_mutex()
{
  static std::mutex mutex;
  return mutex;
}

void bke::multires_layers::weight_hot_delta_cache_invalidate(
    const MultiresSculptLayer *layer)
{
  blender::bke::sculpt_cold_v01::Scope cold_trace("layer.invalidate_weight_cache", layer);
  payload_index_invalidate(layer);
  std::unique_lock<std::mutex> lock(multires_weight_hot_delta_cache_mutex());
  MultiresWeightHotDeltaCache &hot = multires_weight_hot_delta_cache();
  const int removed = multires_weight_multi_cache().invalidate(
      [&](const MultiresWeightHotDeltaCache &entry) {
        return layer == nullptr || entry.layer == layer;
      });
  const bool clear_legacy = layer == nullptr || hot.layer == layer;
  const bool had_cache = removed > 0 || (clear_legacy && hot.layer != nullptr);
  if (clear_legacy) hot.clear();
  if (blender::bke::sculpt_cold_v01::path()) {
    blender::bke::sculpt_cold_v01::event("WEIGHT_CACHE_INVALIDATE", "scope=%s layer=%p removed=%d legacy=%d entries_left=%d",
      layer ? "LAYER" : "ALL", static_cast<const void *>(layer), removed, int(clear_legacy),
      multires_weight_multi_cache().size());
  }
  if (had_cache && BLI_getenv("BLENDER_LAYER_RESP_TRACE")) {
    std::printf("[LAYER_WEIGHT_HOT_DELTA] mode=INVALIDATE scope=%s\n",
                layer != nullptr ? "LAYER" : "ALL");
  }
}

static bool multires_weight_hot_delta_cache_enabled()
{
  const char *v=BLI_getenv("BLENDER_SCULPT_WEIGHT_HOT_DELTA_CACHE");
  return v==nullptr || v[0]=='\0' || v[0]!='0';
}

bool bke::multires_layers::weight_direct_delta(Object &object,
                                               MultiresModifierData &mmd,
                                               const MultiresSculptLayer &layer,
                                               const float weight_delta,
                                               BitVector<> *r_affected_faces,
                                               bool *r_hot_cache_hit,
                                               const Span<int> *validated_payload_grids,
                                               const bool require_readonly_context)
{
  if (r_hot_cache_hit != nullptr) {
    *r_hot_cache_hit = false;
  }
  /* Q08B3a: the legacy direct delta is not a corrected composition
   * evaluator. Reject before reading support, cache or CCG positions.
   * Check the entire stack: Axis is added after layer composition. */
  if (bke::multires_layers::correction_stage_present(mmd)) return false;
  const char *env=BLI_getenv("BLENDER_SCULPT_VISIBLE_DIRECT_DELTA");
  if (env!=nullptr && env[0]!='\0' && env[0]=='0') return false;
  if (!std::isfinite(weight_delta) || !std::isfinite(layer.strength) ||
      object.runtime==nullptr || object.runtime->sculpt_session==nullptr ||
      mmd.sculptlvl!=mmd.totlvl || layer.level!=mmd.totlvl || layer.disps==nullptr)
    return false;

  SculptSession &ss=*object.runtime->sculpt_session;
  SubdivCCG *ccg=ss.subdiv_ccg;
  Mesh *mesh=BKE_mesh_from_object(&object);
  if (ccg==nullptr || mesh==nullptr || ccg->subdiv==nullptr ||
      ccg->level!=mmd.totlvl || layer.grids_num!=ccg->grids_num ||
      ccg->grids_num!=mesh->corners_num)
    return false;

  const int side=ccg->grid_size, area=ccg->grid_area;
  if (side<2 || area!=side*side) return false;

  /* RNA already validated support while constructing the surface update region.
   * Borrow it only for this transaction; never retain pointers across edits/Undo. */
  Vector<int> owned_payload_grids;
  if (validated_payload_grids == nullptr &&
      !bke::multires_layers::payload_grids(layer, ccg->grids_num, owned_payload_grids))
  {
    return false;
  }
  const Span<int> payload_grids = validated_payload_grids ? *validated_payload_grids :
                                                          owned_payload_grids.as_span();
  if (r_affected_faces != nullptr) {
    r_affected_faces->resize(mesh->faces_num);
    r_affected_faces->fill(false);
    const OffsetIndices faces = mesh->faces();
    for (const int grid : payload_grids) {
      (*r_affected_faces)[int(std::upper_bound(faces.data().begin(), faces.data().end(), grid) -
                             faces.data().begin() - 1)].set();
    }
  }
  if (payload_grids.is_empty() || std::abs(weight_delta)<1.0e-12f) return true;

  MultiresReshapeContext context{};
  const char *readonly_env = BLI_getenv("BLENDER_SCULPT_LAYER_READONLY_WEIGHT");
  const bool readonly_weight = require_readonly_context ||
      (readonly_env && readonly_env[0] == '1' && readonly_env[1] == '\0');
  const double context_start = BLI_time_now_seconds();
  /* Weight updates evaluate tangents and read topology, never write native
   * displacement/mask storage. Reuse the read-only CCG initializer already
   * used by local Commit instead of requesting writable CustomData layers. */
  const bool context_ok = readonly_weight ?
      (CustomData_get_layer(&mesh->corner_data, CD_MDISPS) != nullptr &&
       multires_reshape_context_create_from_ccg_evaluation(&context, ccg, mesh, mmd.totlvl)) :
      multires_reshape_context_create_from_subdiv(&context, &object, &mmd, ccg->subdiv, mmd.totlvl);
  if (BLI_getenv("BLENDER_LAYER_RESP_TRACE")) {
    std::printf("[LAYER_WEIGHT_CONTEXT] mode=%s ok=%d init=%.3fms\n",
                readonly_weight ? "READ_ONLY" : "LEGACY_WRITABLE", int(context_ok),
                (BLI_time_now_seconds() - context_start) * 1000.0);
    std::fflush(stdout);
  }
  if (!context_ok)
    return false;
  BLI_SCOPED_DEFER([&](){ multires_reshape_context_free(&context); });

  const uint64_t fingerprint=multires_sculpt_commit_base_fingerprint(context,mmd.totlvl);
  const int64_t budget = multires_layer_cache_budget_bytes();
  const bool budget_fits = bke::multires_layers::cache_budget::weight_fits(
      int(payload_grids.size()), area, ccg->grids_num, budget);
  bool hot_enabled = multires_weight_hot_delta_cache_enabled() && budget_fits;
  std::unique_lock<std::mutex> hot_lock(multires_weight_hot_delta_cache_mutex());
  MultiresWeightHotDeltaCache *selected = &multires_weight_hot_delta_cache();
  const bool multi = multires_weight_multi_cache_enabled();
  int multi_evicted = 0;
  int multi_invalidated = 0;
  if (multi) {
    /* Never retain the old singleton in addition to the new budget. */
    selected->clear();
    MultiresWeightMultiCache &pool = multires_weight_multi_cache();
    /* Conservative single-object/base/layout scope. Fingerprints read the exact
     * evaluated cage, not the temporary evaluator pointer. Layer mutations still
     * use all existing explicit invalidation hooks (including Undo/Redo). */
    multi_invalidated = pool.invalidate([&](const MultiresWeightHotDeltaCache &entry) {
      return entry.mesh != mesh || entry.mmd != &mmd || entry.fingerprint != fingerprint ||
             entry.level != mmd.totlvl || entry.side != side || entry.area != area ||
             entry.grids_num != ccg->grids_num ||
             (entry.layer == &layer &&
              (entry.layer_disps != layer.disps || entry.grids.size() != payload_grids.size()));
    });
    hot_enabled = multires_weight_hot_delta_cache_enabled();
    if (hot_enabled) {
      MultiresWeightHotDeltaCache *entry = pool.find(
          [&](const MultiresWeightHotDeltaCache &candidate) { return candidate.layer == &layer; });
      if (!entry) {
        const int64_t charge = int64_t(sizeof(MultiresWeightHotDeltaCache)) + 128 +
            int64_t(payload_grids.size()) * sizeof(int) +
            int64_t(ccg->grids_num) * sizeof(int) +
            int64_t(payload_grids.size()) * int64_t(area) * sizeof(float3);
        entry = pool.insert(charge, multires_weight_multi_cache_budget(), multi_evicted);
      }
      if (entry) selected = entry;
      else hot_enabled = false;
    }
    else {
      pool.invalidate([](const MultiresWeightHotDeltaCache &) { return true; });
    }
  }
  MultiresWeightHotDeltaCache &hot = *selected;

  bool exact_hit=hot_enabled && hot.mesh==mesh && hot.mmd==&mmd &&
      hot.layer==&layer && hot.layer_disps==layer.disps && hot.fingerprint==fingerprint &&
      hot.level==mmd.totlvl && hot.side==side && hot.area==area &&
      hot.grids_num==ccg->grids_num && hot.grids.size()==payload_grids.size() &&
      hot.grid_offsets.size()==ccg->grids_num;
  if (exact_hit) {
    for (const int grid: payload_grids) {
      if (hot.grid_offsets[grid]<0) { exact_hit=false; break; }
    }
  }
  if (r_hot_cache_hit != nullptr) {
    *r_hot_cache_hit = exact_hit;
  }

  if (!hot_enabled && !multi && budget >= 0) {
    hot.clear();
    if (BLI_getenv("BLENDER_LAYER_RESP_TRACE")) {
      std::printf("[LAYER_CACHE_BUDGET] weight=BYPASS budget=%.1fMiB grids=%d\n",
                  double(budget) / (1024.0 * 1024.0), int(payload_grids.size()));
    }
  }
  const double hot_start=BLI_time_now_seconds();
  if (!exact_hit && hot_enabled) {
    hot.clear();
    hot.mesh=mesh; hot.mmd=&mmd; hot.layer=&layer; hot.layer_disps=layer.disps;
    hot.fingerprint=fingerprint; hot.level=mmd.totlvl; hot.side=side;
    hot.area=area; hot.grids_num=ccg->grids_num; hot.grids=Array<int>(payload_grids);
    hot.grid_offsets=Array<int>(ccg->grids_num); hot.grid_offsets.fill(-1);
    hot.deltas=Array<float3>(int64_t(payload_grids.size())*int64_t(area));
    for (const int j: payload_grids.index_range()) hot.grid_offsets[payload_grids[j]]=j*area;

    const float inv=1.0f/float(side-1);
    threading::parallel_for(payload_grids.index_range(),1,[&](const IndexRange range){
      for (const int j: range) {
        const int grid=payload_grids[j];
        const MDisps &lg=layer.disps[grid];
        MutableSpan<float3> dst=hot.deltas.as_mutable_span().slice(int64_t(j)*area,area);
        for (int y=0;y<side;y++) for (int x=0;x<side;x++) {
          const int i=y*side+x;
          const GridCoord coord{grid,float(x)*inv,float(y)*inv};
          float3 P; float3x3 tangent;
          multires_reshape_evaluate_base_mesh_limit_at_grid(&context,&coord,P,tangent);
          dst[i]=tangent*float3(lg.disps[i]);
        }
      }
    });
  }

  if (!payload_grids.is_empty()) {
    BKE_subdiv_ccg_invalidate_sculpt_publication(*ccg);
  }
  if (hot_enabled) {
    threading::parallel_for(payload_grids.index_range(),1,[&](const IndexRange range){
      for (const int j: range) {
        const int grid=payload_grids[j];
        const int off=hot.grid_offsets[grid];
        MutableSpan<float3> pos=ccg->positions.as_mutable_span().slice(int64_t(grid)*area,area);
        Span<float3> d=hot.deltas.as_span().slice(off,area);
        for (const int i: IndexRange(area)) pos[i]+=d[i]*weight_delta;
      }
    });
    if (BLI_getenv("BLENDER_LAYER_RESP_TRACE")) {
      std::printf("[LAYER_WEIGHT_HOT_DELTA] mode=%s grids=%d samples=%lld bytes=%.1fMiB ms=%.3f\n",
                  exact_hit ? "HIT" : "BUILD", int(payload_grids.size()),
                  (long long)payload_grids.size()*area,
                  double(payload_grids.size())*double(area)*sizeof(float3)/(1024.0*1024.0),
                  (BLI_time_now_seconds()-hot_start)*1000.0);
    }
    if (multi && BLI_getenv("BLENDER_LAYER_RESP_TRACE")) {
      const MultiresWeightMultiCache &pool = multires_weight_multi_cache();
      std::printf("[LAYER_WEIGHT_MULTI_V01] mode=%s entries=%d used_mib=%.3f budget_mib=%.1f evicted=%d invalidated=%d\n",
                  exact_hit ? "HIT" : "BUILD", pool.size(),
                  double(pool.bytes()) / (1024.0 * 1024.0),
                  double(multires_weight_multi_cache_budget()) / (1024.0 * 1024.0),
                  multi_evicted, multi_invalidated);
    }
    return true;
  }

  if (multi && BLI_getenv("BLENDER_LAYER_RESP_TRACE")) {
    const MultiresWeightMultiCache &pool = multires_weight_multi_cache();
    std::printf("[LAYER_WEIGHT_MULTI_V01] mode=BYPASS entries=%d used_mib=%.3f budget_mib=%.1f\n",
                pool.size(), double(pool.bytes()) / (1024.0 * 1024.0),
                double(multires_weight_multi_cache_budget()) / (1024.0 * 1024.0));
  }
  const float inv=1.0f/float(side-1);
  threading::parallel_for(payload_grids.index_range(),1,[&](const IndexRange range){
    for (const int j: range) {
      const int grid=payload_grids[j];
      const MDisps &lg=layer.disps[grid];
      MutableSpan<float3> pos=ccg->positions.as_mutable_span().slice(int64_t(grid)*area,area);
      for (int y=0;y<side;y++) for (int x=0;x<side;x++) {
        const int i=y*side+x;
        const GridCoord coord{grid,float(x)*inv,float(y)*inv};
        float3 P; float3x3 tangent;
        multires_reshape_evaluate_base_mesh_limit_at_grid(&context,&coord,P,tangent);
        pos[i]+=(tangent*float3(lg.disps[i]))*weight_delta;
      }
    }
  });
  return true;
}


bool bke::multires_layers::visible_direct_delta(Object &object,
                                                MultiresModifierData &mmd,
                                                const MultiresSculptLayer &layer,
                                                const bool make_visible,
                                                BitVector<> &r_affected_faces)
{
  return weight_direct_delta(object,
                             mmd,
                             layer,
                             (make_visible ? 1.0f : -1.0f)*layer.strength,
                             &r_affected_faces);
}

static std::unique_ptr<SubdivCCG> multires_perf06_full_reference(
    const Mesh &mesh,
    const MultiresModifierData &mmd,
    const SubdivCCG &ccg,
    const MultiresSculptLayer *axis_layer = nullptr,
    Span<bke::subdiv::MultiresAxisCorrection> axis_shadow = {},
    Span<bke::subdiv::MultiresRawPositionCorrection> raw_shadow = {},
    Span<bke::subdiv::MultiresTangentLowCorrection> tangent_low = {},
    bool bind_staged_residuals = false);

/* Independent full stage enumeration shared by PERF06 and RC2B.
 * This intentionally does not use the local reverse-index lookup. It is
 * diagnostic only and never grants writer, evaluator or publication authority. */
template<typename Add>
static bool multires_perf06_enumerate_seam_stage(const SubdivCCG &ccg,
                                                const OffsetIndices<int> faces,
                                                const int stage,
                                                const Add &add)
{
  using namespace bke::multires_canonical_seam;
  const int side=ccg.grid_size, area=ccg.grid_area;
  if (stage<0 || stage>=6 || side<2 || area!=int64_t(side)*side ||
      ccg.positions.size()!=int64_t(ccg.grids_num)*area) return false;
  const auto slot = [&](int grid,int x,int y) -> Slot {
    if (grid<0 || grid>=ccg.grids_num || x<0 || x>=side || y<0 || y>=side)
      return uint64_t(ccg.positions.size());
    return uint64_t(grid)*area+uint64_t(y)*side+x;
  };
  const auto inner = [&](const auto &add) {
    for (const int face_i : faces.index_range()) {
      const IndexRange face = faces[face_i];
      if (face.is_empty() || face.size() > 64) {
        return false;
      }
      int prev = int(face.last());
      std::vector<Slot> center;
      for (int grid : face) {
        for (int i = 1; i < side; ++i) {
          if (!add(Kind::Pair, {slot(prev, i, 0), slot(grid, 0, i)})) {
            return false;
          }
        }
        center.push_back(slot(grid, 0, 0));
        prev = grid;
      }
      if (!add(Kind::Accumulate, center)) {
        return false;
      }
    }
    return true;
  };
  const auto edges = [&](const auto &add) {
    for (const auto &edge : ccg.adjacent_edges) {
      const auto &rows = edge.boundary_coords;
      if (rows.size() <= 1) {
        continue;
      }
      if (rows.size() > 64) {
        return false;
      }
      for (const auto &row : rows) {
        if (row.size() != int64_t(side) * 2) {
          return false;
        }
      }
      for (int i = 1; i < side * 2 - 1; ++i) {
        std::vector<Slot> group;
        for (const auto &row : rows) {
          const auto &c = row[i];
          group.push_back(slot(c.grid_index, c.x, c.y));
        }
        if (!add(Kind::Accumulate, group)) {
          return false;
        }
      }
    }
    return true;
  };
  const auto verts = [&](const auto &add) {
    for (const auto &vert : ccg.adjacent_verts) {
      const auto &coords = vert.corner_coords;
      if (coords.size() <= 1) {
        continue;
      }
      if (coords.size() > 64) {
        return false;
      }
      std::vector<Slot> group;
      for (const auto &c : coords) {
        group.push_back(slot(c.grid_index, c.x, c.y));
      }
      if (!add(Kind::Accumulate, group)) {
        return false;
      }
    }
    return true;
  };
  return stage<=1 ? inner(add) :
         (stage==2 || stage==4) ? edges(add) : verts(add);
}

/* Common raw coordinate mapping for the PERF06 canonical replay and the
 * STABLE01 private solver. No evaluator, cache or write ownership here. */
static bool multires_perf06_raw_coordinates(const SubdivCCG &ccg,
                                           const OffsetIndices<int> faces,
                                           const Span<int> offsets,
                                           const uint64_t id,
                                           int &ptex,
                                           float &u,
                                           float &v)
{
  const int side = ccg.grid_size, area = ccg.grid_area;
  if (side < 2 || area != int64_t(side)*side ||
      id >= uint64_t(ccg.positions.size()) ||
      offsets.size() != faces.size()+1 ||
      ccg.grid_to_face_map.size() != ccg.grids_num) return false;
  const int grid = int(id/area), local = int(id%area);
  if (grid < 0 || grid >= ccg.grids_num) return false;
  const int face_i = ccg.grid_to_face_map[grid];
  if (!faces.index_range().contains(face_i) || !ccg.faces.index_range().contains(face_i) ||
      !faces[face_i].contains(grid) || faces[face_i].start() != ccg.faces[face_i].start() ||
      faces[face_i].size() != ccg.faces[face_i].size()) return false;
  const IndexRange face = faces[face_i];
  const bool regular = face.size() == 4;
  if (offsets[face_i] < 0 ||
      int64_t(offsets[face_i+1])-offsets[face_i] != (regular ? 1 : face.size())) return false;
  const int corner = int(grid-face.start());
  const float inv = 1.0f/float(side-1);
  const float gu = (local%side)*inv, gv = (local/side)*inv;
  if (regular) bke::subdiv::rotate_grid_to_quad(corner,gu,gv,&u,&v);
  else {
    u = 1.0f-gv;
    v = 1.0f-gu;
  }
  ptex = offsets[face_i]+(regular ? 0 : corner);
  return true;
}


static MultiresLocalCommitResult multires_sculpt_layer_commit_top_level_local(
    Mesh &mesh,
    MultiresModifierData &mmd,
    MultiresSculptLayer &layer,
    SubdivCCG &ccg,
    const SculptChangeSet &changes,
    const SculptSession &session,
    const bke::pbvh::Tree &live_pbvh,
    const char **r_route_reason)
{
  if (r_route_reason) {
    *r_route_reason = "local_internal_failure";
  }
  const auto not_applicable = [&](const char *reason) {
    if (r_route_reason) {
      *r_route_reason = reason;
    }
    return MultiresLocalCommitResult::NotApplicable;
  };
  const auto failure = [&](const char *reason) {
    if (r_route_reason) {
      *r_route_reason = reason;
    }
    return MultiresLocalCommitResult::Failure;
  };
  const bool commit_trace = multires_layer_commit_trace_enabled();
  const bool use_fast_tangent_solve = multires_sculpt_fast_tangent_solve_enabled();
  const double commit_total_start = commit_trace ? BLI_time_now_seconds() : 0.0;

  if (!multires_sculpt_local_commit_enabled()) {
    return not_applicable("local_disabled");
  }
  if (changes.positions_full) {
    return not_applicable("positions_full");
  }
  if (changes.topology_changed) {
    return not_applicable("topology_changed");
  }
  if (ccg.dirty.hidden) {
    return not_applicable("hidden_dirty");
  }
  if (ccg.dirty.masks) {
    return not_applicable("mask_dirty");
  }
  if (ccg.level != mmd.sculptlvl) {
    return not_applicable("sculpt_level_mismatch");
  }
  if (mmd.totlvl <= 0) {
    return not_applicable("no_multires_levels");
  }

  const int dirty_grids = sculpt_change_count(changes.position_grids);
  if (dirty_grids == 0) {
    return not_applicable("no_dirty_grids");
  }
  if (dirty_grids * 2 > ccg.grids_num) {
    return not_applicable("dirty_grids_over_half");
  }

  const int side = bke::subdiv::grid_size_from_level(ccg.level);
  const int area = side * side;
  const int storage_side = bke::subdiv::grid_size_from_level(mmd.totlvl);
  const int storage_area = storage_side * storage_side;
  const bool lower_level_commit = ccg.level < mmd.totlvl;
  const char *staged_env = BLI_getenv("BLENDER_MULTIRES_LAYER_STAGED_PUBLISH_PERF02");
  const bool staged_publish = staged_env && std::strcmp(staged_env, "1") == 0;
  if (staged_publish && (ccg.level != mmd.totlvl || !std::isfinite(layer.strength) ||
                         (mmd.sculpt_displacement_enabled && mmd.sculpt_displacement_texture)))
  {
    return not_applicable("perf02_exact_scope");
  }
  const int storage_factor = lower_level_commit ? (storage_side - 1) / (side - 1) : 1;
  if (side < 2 || ccg.grid_size != side || ccg.grid_area != area ||
      storage_side < side || (storage_side - 1) % (side - 1) != 0 ||
      ccg.grids_num != mesh.corners_num ||
      ccg.positions.size() != int64_t(ccg.grids_num) * int64_t(area) ||
      changes.position_grids.size() > ccg.grids_num || !bke::multires_layers::is_effective(layer))
  {
    return failure("ccg_shape_mismatch");
  }

  const MDisps *base = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  if (!base || !layer.disps || layer.grids_num != ccg.grids_num || layer.level != mmd.totlvl) {
    return failure("layer_storage_mismatch");
  }

  Vector<const MultiresSculptLayer *> other_layers;
  other_layers.reserve(std::max(0, mmd.sculpt_layers.count() - 1));
  for (const MultiresSculptLayer &candidate : mmd.sculpt_layers) {
    if (&candidate != &layer && bke::multires_layers::is_effective(candidate)) {
      other_layers.append(&candidate);
    }
  }
  /* V4.4b: ChangeSet already contains the compact dirty-grid list.
   * Never scan 0..ccg.grids_num for a local sculpt transaction. */
  const Span<int> grids = changes.position_grids.as_span();
  std::vector<int> perf02_sorted;
  if (staged_publish) {
    perf02_sorted.assign(grids.begin(), grids.end());
    std::sort(perf02_sorted.begin(), perf02_sorted.end());
    if (std::adjacent_find(perf02_sorted.begin(), perf02_sorted.end()) != perf02_sorted.end()) {
      return failure("perf02_duplicate_grid");
    }
  }
  for (const int grid : grids) {
    if (grid < 0 || grid >= ccg.grids_num) {
      return failure("dirty_grid_out_of_range");
    }
  }


  /* SCULPT_EXACT_DIRTY_SAMPLES_CONSUMER_V1_1
   *
   * The Exact Dirty Grid journal tells us which grids really moved. The sample
   * journal narrows that footprint again to the positions that received a non-zero
   * translation. If the journals do not match exactly, fall back to solving every
   * sample of every dirty grid. This keeps unsupported/direct writers conservative. */
  const char *sample_env = BLI_getenv("BLENDER_SCULPT_EXACT_SAMPLE_JOURNAL");
  const bool sample_journal_enabled =
      sample_env == nullptr || sample_env[0] == '\0' || sample_env[0] != '0';
  const char *grid_env = BLI_getenv("BLENDER_SCULPT_EXACT_GRID_JOURNAL");
  const bool grid_journal_enabled =
      grid_env == nullptr || grid_env[0] == '\0' || grid_env[0] != '0';

  const int64_t full_sample_count = int64_t(grids.size()) * int64_t(area);
  int64_t solved_sample_count = full_sample_count;
  bool use_exact_samples = false;

  /* LAYER_COMMIT_DENSE_SAMPLE_BYPASS_V1
   *
   * Cached V3 grids with an almost-full exact footprint can solve the whole
   * grid faster than checking one BitVector flag per sample. We keep exact
   * publishing, so untouched samples are never written back by this fast path.
   *
   * 97.5% is intentionally conservative: uncached/general evaluator grids
   * always keep exact skipping, and sparse strokes keep the existing journal. */
  const char *dense_sample_env = BLI_getenv("BLENDER_SCULPT_DENSE_SAMPLE_BYPASS");
  const bool dense_sample_bypass_enabled =
      dense_sample_env == nullptr || dense_sample_env[0] == '\0' || dense_sample_env[0] != '0';
  const int dense_sample_threshold = int((int64_t(area) * 975 + 999) / 1000);
  Array<int> exact_sample_counts(grids.size(), area);

  std::unique_lock<std::mutex> exact_sample_lock;

  /* The sample journal is expressed in the currently evaluated CCG layout,
   * not in top-level storage coordinates. It is therefore valid at lower
   * sculpt levels as well. Lower-level publication expands the sparse coarse
   * correction into fine storage; samples outside this support must remain
   * explicit zero corrections (see staging initialization below). */
  if (sample_journal_enabled && grid_journal_enabled) {
    exact_sample_lock = std::unique_lock<std::mutex>(ccg.sculpt_dirty_position_grids_mutex);

    bool journals_match =
        !ccg.sculpt_seam_footprint_invalid &&
        ccg.sculpt_dirty_position_sample_flags.size() == ccg.positions.size() &&
        ccg.sculpt_dirty_position_grid_flags.size() == ccg.grids_num &&
        ccg.sculpt_dirty_position_grids.size() == grids.size();

    if (journals_match) {
      for (const int i : grids.index_range()) {
        if (ccg.sculpt_dirty_position_grids[i] != grids[i] ||
            !ccg.sculpt_dirty_position_grid_flags[grids[i]])
        {
          journals_match = false;
          break;
        }
      }
    }

    int64_t exact_samples = 0;
    if (journals_match) {
      for (const int dirty_i : grids.index_range()) {
        const int grid = grids[dirty_i];
        const int64_t sample_base = int64_t(grid) * int64_t(area);
        int grid_exact_samples = 0;
        for (int i = 0; i < area; i++) {
          if (ccg.sculpt_dirty_position_sample_flags[sample_base + i]) {
            exact_samples++;
            grid_exact_samples++;
          }
        }
        exact_sample_counts[dirty_i] = grid_exact_samples;
        if (grid_exact_samples == 0) {
          journals_match = false;
          break;
        }
      }
    }

    if (journals_match && exact_samples > 0 && exact_samples <= full_sample_count) {
      use_exact_samples = true;
      solved_sample_count = exact_samples;
    }
    else {
      exact_sample_lock.unlock();
    }
  }

  if (commit_trace) {
    const double reduction = full_sample_count > 0 ?
                                 100.0 * (1.0 - double(solved_sample_count) /
                                                   double(full_sample_count)) :
                                 0.0;
    std::printf("[SCULPT_EXACT_SAMPLES] mode=%s solved=%lld/%lld reduction=%.1f%%\n",
                use_exact_samples ? "EXACT" : "GRID_FALLBACK",
                static_cast<long long>(solved_sample_count),
                static_cast<long long>(full_sample_count),
                reduction);
  }

  /* Validate all persistent inputs before staging output. */
  for (const int grid : grids) {
    if (/* V4.5a sparse Sculpt Layer foundation: null layer payload == implicit zero grid. */
        !base[grid].disps || base[grid].level != mmd.totlvl ||
        base[grid].totdisp != storage_area || layer.disps[grid].level != mmd.totlvl ||
        layer.disps[grid].totdisp != storage_area)
    {
      return MultiresLocalCommitResult::Failure;
    }
    for (const MultiresSculptLayer *other : other_layers) {
      if (!other->disps || grid >= other->grids_num ||
          other->disps[grid].level != mmd.totlvl ||
          other->disps[grid].totdisp != storage_area)
      {
        return MultiresLocalCommitResult::Failure;
      }
    }
  }
  const double commit_context_start = commit_trace ? BLI_time_now_seconds() : 0.0;
  MultiresReshapeContext context{};
  if (!multires_reshape_context_create_from_ccg_evaluation(&context, &ccg, &mesh, mmd.totlvl)) {
    return MultiresLocalCommitResult::Failure;
  }
  BLI_SCOPED_DEFER([&]() { multires_reshape_context_free(&context); });

  const bool commit_frame_cache_enabled = multires_sculpt_commit_base_frame_cache_enabled() && use_fast_tangent_solve;

  const char *commit_frame_batch_env = BLI_getenv("BLENDER_SCULPT_COMMIT_BATCHED_FRAME_BUILD");

  const bool commit_frame_batch_build_enabled =

      commit_frame_cache_enabled &&

      (commit_frame_batch_env == nullptr || commit_frame_batch_env[0] == '\0' ||

       commit_frame_batch_env[0] != '0');
  const double commit_frame_cache_start = commit_trace ? BLI_time_now_seconds() : 0.0;
  std::unique_lock<std::mutex> commit_frame_cache_lock;
  Array<MultiresCommitBaseFrame *> commit_frame_grids(grids.size(), nullptr);
  Array<uint8_t *> commit_frame_ready(grids.size(), nullptr);
  Array<int> commit_frame_build(grids.size(), 0);
  int commit_frame_hit_grids = 0;
  int commit_frame_build_grids = 0;
  int commit_frame_bypass_grids = int(grids.size());
  int commit_frame_replace_grids = 0;
  int commit_frame_cached_grids = 0;
  int commit_frame_capacity = 0;
  bool commit_frame_cache_reset = false;

  if (commit_frame_cache_enabled) {
    commit_frame_cache_lock =
        std::unique_lock<std::mutex>(multires_sculpt_commit_base_frame_cache_mutex());
    MultiresCommitBaseFrameCache &frame_cache = multires_sculpt_commit_base_frame_cache();
    const uint64_t fingerprint = multires_sculpt_commit_base_fingerprint(context, ccg.level);
    commit_frame_capacity = bke::multires_layers::cache_budget::frame_capacity(
        multires_sculpt_commit_base_frame_cache_capacity(),
        area,
        ccg.grids_num,
        multires_layer_cache_budget_bytes(),
        sizeof(MultiresCommitBaseFrame));
    if (BLI_getenv("BLENDER_LAYER_RESP_TRACE")) {
      std::printf("[LAYER_CACHE_BUDGET] frame_capacity=%d budget=%.1fMiB available=%.1fMiB\n",
                  commit_frame_capacity,
                  double(multires_layer_cache_budget_bytes()) / (1024.0 * 1024.0),
                  double(BLI_system_memory_physical_available_bytes()) / (1024.0 * 1024.0));
    }

    const bool cache_matches = frame_cache.mesh == &mesh && frame_cache.mmd == &mmd &&
                               frame_cache.fingerprint == fingerprint &&
                               frame_cache.level == ccg.level && frame_cache.side == side &&
                               frame_cache.area == area && frame_cache.grids_num == ccg.grids_num &&
                               frame_cache.capacity_grids == commit_frame_capacity;
    if (!cache_matches) {
      if (BLI_getenv("BLENDER_LAYER_RESP_TRACE")) {
        const char *reason = frame_cache.mesh != &mesh ? "MESH" :
                             frame_cache.mmd != &mmd ? "MODIFIER" :
                             frame_cache.fingerprint != fingerprint ? "FINGERPRINT" :
                             frame_cache.level != ccg.level ? "LEVEL" :
                             frame_cache.side != side ? "SIDE" :
                             frame_cache.area != area ? "AREA" :
                             frame_cache.grids_num != ccg.grids_num ? "GRID_COUNT" :
                             frame_cache.capacity_grids != commit_frame_capacity ? "CAPACITY" :
                             "UNKNOWN";
        std::printf("[LAYER_COMMIT_FRAME_CACHE_RESET] reason=%s old_level=%d new_level=%d "
                    "old_grids=%d new_grids=%d old_capacity=%d new_capacity=%d\n",
                    reason,
                    frame_cache.level,
                    ccg.level,
                    frame_cache.grids_num,
                    ccg.grids_num,
                    frame_cache.capacity_grids,
                    commit_frame_capacity);
      }
      frame_cache.configure(mesh,
                            mmd,
                            fingerprint,
                            ccg.level,
                            side,
                            area,
                            ccg.grids_num,
                            commit_frame_capacity);
      commit_frame_cache_reset = true;
    }

    /* V2.1 bounded moving working set.
     *
     * Pass 1 resolves every cache hit first and pins those slots for the duration
     * of this Commit. This guarantees a later miss can never evict storage that
     * another dirty grid in the same parallel solve will read.
     *
     * Pass 2 builds the replacement pool once: unused slots first, then stale
     * unpinned slots in ring order. Each cache slot is inspected at most once.
     * Remaining misses simply bypass when the Commit footprint is larger than
     * the configured cache capacity. */
    Array<uint8_t> commit_frame_slot_pinned(commit_frame_capacity);
    commit_frame_slot_pinned.fill(uint8_t(0));

    Vector<int> commit_frame_misses;
    commit_frame_misses.reserve(grids.size());

    /* Experimental cold-start limiter. Building the entire bounded cache on
     * the first transaction makes that transaction pay for future edits. Grow
     * the working set in small steps instead; already cached grids are always
     * available and correctness continues through the uncached general path. */
    const char *progressive_env = BLI_getenv("BLENDER_SCULPT_COMMIT_PROGRESSIVE_CACHE");
    const bool progressive_cache = progressive_env && progressive_env[0] != '\0' &&
                                   progressive_env[0] != '0';
    const int progressive_build_limit = progressive_cache ? 2048 : commit_frame_capacity;

    commit_frame_bypass_grids = 0;

    /* Pass 1: resolve and pin all hits before any eviction is allowed. */
    for (const int dirty_i : grids.index_range()) {
      const int grid = grids[dirty_i];
      const int slot = frame_cache.capacity_grids > 0 ? frame_cache.grid_slots[grid] : -1;

      if (slot < 0) {
        commit_frame_misses.append(dirty_i);
        continue;
      }

      commit_frame_slot_pinned[slot] = 1;
      commit_frame_grids[dirty_i] = frame_cache.slot_frames(slot);
      commit_frame_ready[dirty_i] = &frame_cache.slot_ready[slot];

      if (frame_cache.slot_ready[slot]) {
        commit_frame_hit_grids++;
      }
      else {
        commit_frame_build[dirty_i] = 1;
        commit_frame_build_grids++;
      }
    }

    /* Build an O(capacity) pool of slots available to current misses. */
    Vector<int> commit_frame_available_slots;
    commit_frame_available_slots.reserve(
        std::min<int64_t>(
            std::min<int64_t>(commit_frame_misses.size(), commit_frame_capacity),
            progressive_build_limit));

    const int cached_before = frame_cache.cached_grids;

    /* Never-used capacity costs no eviction. */
    while (frame_cache.cached_grids < frame_cache.capacity_grids &&
           commit_frame_available_slots.size() < commit_frame_misses.size() &&
           commit_frame_available_slots.size() < progressive_build_limit)
    {
      const int slot = frame_cache.cached_grids++;
      frame_cache.slot_grids[slot] = -1;
      frame_cache.slot_ready[slot] = 0;
      commit_frame_available_slots.append(slot);
    }

    /* Existing stale slots are scanned only once, in ring order. */
    int ring_scanned = 0;
    if (frame_cache.capacity_grids > 0 &&
        commit_frame_available_slots.size() < commit_frame_misses.size() &&
        commit_frame_available_slots.size() < progressive_build_limit)
    {
      for (int scan = 0; scan < frame_cache.capacity_grids; scan++) {
        const int candidate =
            (frame_cache.next_replace_slot + scan) % frame_cache.capacity_grids;
        ring_scanned = scan + 1;

        /* Slots >= cached_before were just added above and are already in the pool. */
        if (candidate >= cached_before) {
          continue;
        }
        if (commit_frame_slot_pinned[candidate]) {
          continue;
        }
        if (frame_cache.slot_grids[candidate] < 0) {
          continue;
        }

        commit_frame_available_slots.append(candidate);
        if (commit_frame_available_slots.size() >= commit_frame_misses.size() ||
            commit_frame_available_slots.size() >= progressive_build_limit)
        {
          break;
        }
      }

      frame_cache.next_replace_slot =
          (frame_cache.next_replace_slot + ring_scanned) %
          std::max(frame_cache.capacity_grids, 1);
    }

    /* Pass 2: miss assignment is now O(1) per grid. */
    int available_i = 0;
    for (const int dirty_i : commit_frame_misses) {
      if (available_i >= commit_frame_available_slots.size()) {
        commit_frame_bypass_grids++;
        continue;
      }

      const int grid = grids[dirty_i];
      const int slot = commit_frame_available_slots[available_i++];
      const int old_grid = frame_cache.slot_grids[slot];

      if (old_grid >= 0 && old_grid < frame_cache.grids_num) {
        frame_cache.grid_slots[old_grid] = -1;
        commit_frame_replace_grids++;
      }

      frame_cache.slot_grids[slot] = grid;
      frame_cache.grid_slots[grid] = slot;
      frame_cache.slot_ready[slot] = 0;
      commit_frame_slot_pinned[slot] = 1;

      commit_frame_grids[dirty_i] = frame_cache.slot_frames(slot);
      commit_frame_ready[dirty_i] = &frame_cache.slot_ready[slot];
      commit_frame_build[dirty_i] = 1;
      commit_frame_build_grids++;
    }

    commit_frame_cached_grids = frame_cache.cached_grids;
    if (commit_trace && progressive_cache) {
      std::printf("[LAYER_COMMIT_PROGRESSIVE_CACHE] build_limit=%d cached=%d/%d "
                  "misses=%d assigned=%d bypass=%d\n",
                  progressive_build_limit,
                  commit_frame_cached_grids,
                  commit_frame_capacity,
                  int(commit_frame_misses.size()),
                  int(commit_frame_available_slots.size()),
                  commit_frame_bypass_grids);
    }
  }

  const double commit_frame_cache_ms =
      commit_trace ? (BLI_time_now_seconds() - commit_frame_cache_start) * 1000.0 : 0.0;

  const double commit_context_ms =
      commit_trace ? (BLI_time_now_seconds() - commit_context_start) * 1000.0 : 0.0;

  const bool live_displacement_active = mmd.sculpt_displacement_enabled != 0 &&
                                        mmd.sculpt_displacement_texture != nullptr &&
                                        mmd.sculpt_displacement_strength != 0.0f;
  /* Keep the established branch/parallelism admission even when the UV
   * channel is absent. Only hoist invariant sampling configuration. */
  const MultiresTextureEvaluation live_texture = live_displacement_active ?
      multires_texture_evaluation(mesh, mmd) : MultiresTextureEvaluation{};
  int commit_cached_hot_grids = 0;
  int commit_dense_sample_hot_grids = 0;
  int64_t commit_dense_sample_extra = 0;
  if (!live_displacement_active && commit_frame_cache_enabled) {
    for (const int dirty_i : commit_frame_grids.index_range()) {
      MultiresCommitBaseFrame *cached_grid = commit_frame_grids[dirty_i];
      commit_cached_hot_grids += int(cached_grid != nullptr);
      if (cached_grid != nullptr && use_exact_samples && dense_sample_bypass_enabled &&
          exact_sample_counts[dirty_i] >= dense_sample_threshold)
      {
        commit_dense_sample_hot_grids++;
        commit_dense_sample_extra += int64_t(area - exact_sample_counts[dirty_i]);
      }
    }
  }

  const float inv_side = 1.0f / float(side - 1);
  const double commit_alloc_start = commit_trace ? BLI_time_now_seconds() : 0.0;
  /* LAYER_COMMIT_COMPACT_STAGING_EXPERIMENT_V1
   * Keep only changed samples when the validated, locked journal saves at
   * least one eighth of the dense staging buffer. The solve order and float3
   * arithmetic are unchanged. All output is still staged before publication.
   * Never use this layout with an incomplete or mismatched sample journal. */
  const char *compact_env = BLI_getenv("BLENDER_SCULPT_COMPACT_COMMIT_STAGING");
  /* The packed layout is now the default when the exact, locked sample journal
   * proves that it saves meaningful memory. It preserves the same solve and
   * publication order; set the variable to 0 only for emergency A/B fallback. */
  const bool compact_staging_enabled = compact_env == nullptr || compact_env[0] == '\0' ||
                                       compact_env[0] != '0';
  const int64_t full_staging_bytes = full_sample_count * int64_t(sizeof(float3));
  const int64_t compact_metadata_bytes = (int64_t(grids.size()) + 1) * int64_t(sizeof(int64_t));
  const int64_t compact_saved_bytes =
      (full_sample_count - solved_sample_count) * int64_t(sizeof(float3)) - compact_metadata_bytes;
  /* Lower-level publication needs random access to the complete coarse grid
   * while bilinearly lifting it into top-level storage. Keep its staging dense;
   * untouched journal samples are initialized to zero corrections below. */
  const bool compact_staging = compact_staging_enabled && use_exact_samples &&
                               !lower_level_commit &&
                               commit_dense_sample_hot_grids == 0 &&
                               compact_saved_bytes > 0 &&
                               compact_saved_bytes >= full_staging_bytes / 8;
  Array<int64_t> staged_offsets(compact_staging ? grids.size() + 1 : 0);
  if (compact_staging) {
    staged_offsets[0] = 0;
    for (const int dirty_i : grids.index_range()) {
      staged_offsets[dirty_i + 1] = staged_offsets[dirty_i] + exact_sample_counts[dirty_i];
    }
    BLI_assert(staged_offsets[grids.size()] == solved_sample_count);
  }
  constexpr size_t perf02_budget = size_t(64) * 1024 * 1024;
  bke::multires_transaction::Plan perf02_plan(perf02_budget);
  if (staged_publish &&
      (!perf02_plan.reserve(size_t(compact_staging ? solved_sample_count : full_sample_count),
                            sizeof(float3)) ||
       !perf02_plan.reserve(size_t(grids.size()), sizeof(int) + 2 * sizeof(void *) +
                                                     2 * sizeof(uintptr_t)) ||
       !perf02_plan.reserve(size_t(staged_offsets.size()), sizeof(int64_t))))
  {
    return not_applicable("perf02_stage_budget");
  }
  Array<float3> staged(compact_staging ? solved_sample_count : full_sample_count);
  if (lower_level_commit && use_exact_samples) {
    /* Array<T> storage is intentionally uninitialized. Sparse lower-level
     * solving skips untouched samples, and the lifting pass must see those as
     * a zero correction rather than stale memory. */
    staged.fill(float3(0.0f));
  }
  const double commit_alloc_ms =
      commit_trace ? (BLI_time_now_seconds() - commit_alloc_start) * 1000.0 : 0.0;
  if (commit_trace && compact_staging_enabled) {
    const int64_t metadata_bytes = staged_offsets.size() * sizeof(int64_t);
    std::printf("[LAYER_COMMIT_STAGING] mode=%s samples=%lld/%lld bytes=%lld "
                "metadata_bytes=%lld saved_bytes=%lld\n",
                compact_staging ? "EXACT_PACKED" : "FULL_GRID",
                static_cast<long long>(staged.size()),
                static_cast<long long>(full_sample_count),
                static_cast<long long>(staged.size() * sizeof(float3)),
                static_cast<long long>(metadata_bytes),
                static_cast<long long>((full_sample_count - staged.size()) * int64_t(sizeof(float3)) -
                                       metadata_bytes));
    std::fflush(stdout);
  }

  /* V4.3b parallel dirty-grid solve.
   *
   * Each dirty grid writes to its own staging slice and only reads persistent
   * Multires/CCG data. The shared Subdiv evaluator is already used from
   * parallel CCG evaluation elsewhere in Blender.
   *
   * Keep procedural texture displacement on the serial path for now: texture
   * evaluation may have state outside this local solve and will be handled in
   * a separate optimization pass. */
  Array<int> solve_ok(grids.size(), 0);

  const auto solve_grid = [&](const int dirty_i) -> bool {
    const int grid = grids[dirty_i];
    MutableSpan<float3> staged_grid = staged.as_mutable_span().slice(
        compact_staging ? staged_offsets[dirty_i] : int64_t(dirty_i) * area,
        compact_staging ? exact_sample_counts[dirty_i] : area);
    int staged_sample = 0;
    const Span<float3> ccg_grid = ccg.positions.as_span().slice(
        int64_t(grid) * area, area);

    MultiresCommitBaseFrame *commit_cached_frames = commit_frame_grids[dirty_i];
    uint8_t *commit_cached_ready = commit_frame_ready[dirty_i];
    if (commit_cached_frames != nullptr && commit_frame_build[dirty_i]) {
      if (commit_frame_batch_build_enabled) {
        if (!multires_sculpt_commit_build_base_frame_grid_fast(
                context, grid, side, inv_side, commit_cached_frames))
        {
          return false;
        }
        *commit_cached_ready = 1;
      }
      else {
        /* Populate a whole grid once. Dirty Multires grids are nearly dense for Grab/Elastic Grab,
         * and whole-grid construction avoids per-sample validity bookkeeping on later commits. */
        for (int cache_y = 0; cache_y < side; cache_y++) {
          for (int cache_x = 0; cache_x < side; cache_x++) {
            const int cache_i = cache_y * side + cache_x;
            const GridCoord cache_coord{
                grid, float(cache_x) * inv_side, float(cache_y) * inv_side};
            MultiresCommitBaseFrame &base_frame = commit_cached_frames[cache_i];
            float3x3 cache_tangent;
            multires_reshape_evaluate_base_mesh_limit_at_grid(
                &context, &cache_coord, base_frame.P, cache_tangent);
            if (!multires_sculpt_tangent_dual_fast(
                    cache_tangent, base_frame.dual_x, base_frame.dual_y, base_frame.dual_z))
            {
              return false;
            }
          }
        }
        *commit_cached_ready = 1;
    
      }
    }

    /* LAYER_COMMIT_CACHED_GRID_HOT_LOOP_V1
     *
     * A ready V3 cache slot already contains P + pre-solved dual tangent basis
     * for every sample of this grid. Keep that common hot path completely
     * separate from the general evaluator path:
     *   - no GridCoord construction;
     *   - no temporary tangent matrix;
     *   - no cached/uncached branch per sample;
     *   - no tangent determinant check or Gram solve.
     *
     * Live procedural displacement still uses the established general path
     * because it needs PTex coordinates for texture sampling. */
    const bool use_cached_grid_hot_loop =
        !live_displacement_active && commit_cached_frames != nullptr &&
        commit_cached_ready != nullptr && *commit_cached_ready;

    if (use_cached_grid_hot_loop) {
      const int64_t exact_sample_base = int64_t(grid) * int64_t(area);
      const bool dense_sample_grid =
          !compact_staging && use_exact_samples && dense_sample_bypass_enabled &&
          exact_sample_counts[dirty_i] >= dense_sample_threshold;

      for (int i = 0; i < area; i++) {
        if (use_exact_samples && !dense_sample_grid &&
            !ccg.sculpt_dirty_position_sample_flags[exact_sample_base + i])
        {
          continue;
        }

        const MultiresCommitBaseFrame &base_frame = commit_cached_frames[i];
        const float3 object_delta = ccg_grid[i] - base_frame.P;
        float3 delta = multires_sculpt_tangent_solve_dual(base_frame, object_delta);

        const int storage_i = (i / side) * storage_factor * storage_side +
                              (i % side) * storage_factor;
        delta -= float3(base[grid].disps[storage_i]);
        for (const MultiresSculptLayer *other : other_layers) {
          if (other->disps[grid].disps != nullptr) {
            delta -= float3(other->disps[grid].disps[storage_i]) * other->strength;
          }
        }

        /* Keep division, validation and staging identical to the established
         * path so this optimization does not intentionally change arithmetic
         * semantics outside removal of redundant frame work. */
        delta /= layer.strength;
        if (!std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z)) {
          return false;
        }

        const float3 active_old = layer.disps[grid].disps ?
                                      float3(layer.disps[grid].disps[storage_i]) :
                                      float3(0.0f);
        staged_grid[compact_staging ? staged_sample++ : i] =
            lower_level_commit ? delta - active_old : delta;
      }

      return !compact_staging || staged_sample == staged_grid.size();
    }

    for (int y = 0; y < side; y++) {
      for (int x = 0; x < side; x++) {
        const int i = y * side + x;
        if (use_exact_samples &&
            !ccg.sculpt_dirty_position_sample_flags[int64_t(grid) * int64_t(area) + i])
        {
          continue;
        }
        const GridCoord coord{grid, float(x) * inv_side, float(y) * inv_side};

        float3 P;
        float3x3 tangent;
        const MultiresCommitBaseFrame *cached_base_frame = nullptr;
        if (commit_cached_frames != nullptr && commit_cached_ready != nullptr &&
            *commit_cached_ready)
        {
          cached_base_frame = &commit_cached_frames[i];
          P = cached_base_frame->P;
        }
        else {
          multires_reshape_evaluate_base_mesh_limit_at_grid(&context, &coord, P, tangent);
          const float determinant = math::determinant(tangent);
          if (!std::isfinite(determinant) || std::abs(determinant) < 1e-12f) {
            return false;
          }
        }

        const float3 object_delta = ccg_grid[i] - P;
        float3 delta;
        if (cached_base_frame != nullptr) {
          delta = multires_sculpt_tangent_solve_dual(*cached_base_frame, object_delta);
        }
        else {
          delta = use_fast_tangent_solve ?
                      multires_sculpt_tangent_solve_fast(tangent, object_delta) :
                      math::invert(tangent) * object_delta;
        }
        const int storage_i = y * storage_factor * storage_side + x * storage_factor;
        delta -= float3(base[grid].disps[storage_i]);
        for (const MultiresSculptLayer *other : other_layers) {
          if (other->disps[grid].disps != nullptr) {
          delta -= float3(other->disps[grid].disps[storage_i]) * other->strength;
        }
        }

        if (live_displacement_active) {
          const PTexCoord ptex = multires_reshape_grid_coord_to_ptex(&context, &coord);
          delta.z -= multires_texture_displacement_sample(
              live_texture, *ccg.subdiv, ptex.ptex_face_index, ptex.u, ptex.v);
        }

        delta /= layer.strength;
        if (!std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z)) {
          return false;
        }

        const float3 active_old = layer.disps[grid].disps ?
                                      float3(layer.disps[grid].disps[storage_i]) :
                                      float3(0.0f);
        staged_grid[compact_staging ? staged_sample++ : i] =
            lower_level_commit ? delta - active_old : delta;
      }
    }

    return !compact_staging || staged_sample == staged_grid.size();
  };

  const auto solve_range = [&](const IndexRange range) {
    for (const int dirty_i : range) {
      solve_ok[dirty_i] = solve_grid(dirty_i) ? 1 : 0;
    }
  };

  /* The legacy gate excludes small grids even when millions of samples
   * need solving. Opt in to a total-work threshold and batch small grids,
   * without changing per-sample arithmetic or the publication phase. */
  const char *work_parallel_env = BLI_getenv("BLENDER_SCULPT_COMMIT_WORK_PARALLEL");
  const bool work_parallel_enabled = work_parallel_env != nullptr &&
                                     work_parallel_env[0] == '1' &&
                                     work_parallel_env[1] == '\0';
  const int64_t solve_work_samples = int64_t(grids.size()) * int64_t(area);
  const bool use_parallel_solve =
      !live_displacement_active && grids.size() >= 8 &&
      (work_parallel_enabled ? solve_work_samples >= 65536 : area >= 64);
  const int solve_grain = work_parallel_enabled ? std::max(1, 4096 / area) : 1;

  const double commit_solve_start = commit_trace ? BLI_time_now_seconds() : 0.0;
  if (use_parallel_solve) {
    threading::parallel_for(grids.index_range(), solve_grain, solve_range);
  }
  else {
    solve_range(grids.index_range());
  }
  const double commit_solve_ms =
      commit_trace ? (BLI_time_now_seconds() - commit_solve_start) * 1000.0 : 0.0;
  if (commit_trace && work_parallel_enabled) {
    std::printf("[LAYER_COMMIT_WORK_PARALLEL] parallel=%d grain=%d work_samples=%lld "
                "exact_samples=%lld live=%d solve=%.3fms\n",
                int(use_parallel_solve),
                solve_grain,
                static_cast<long long>(solve_work_samples),
                static_cast<long long>(solved_sample_count),
                int(live_displacement_active),
                commit_solve_ms);
    std::fflush(stdout);
  }

  for (const int ok : solve_ok) {
    if (ok == 0) {
      return MultiresLocalCommitResult::Failure;
    }
  }
  /* Publish only after every dirty grid has been solved and validated.
   * V4.5a sparse Sculpt Layer foundation: only dirty active grids need payload allocation. */
  /* LAYER_COMMIT_PARALLEL_PUBLISH_V1
   *
   * Each dirty grid owns an independent sparse payload and an independent
   * staging slice, so materialization/copy can be published in parallel.
   * Keep a serial fallback for A/B testing and tiny commits. */
  const double commit_publish_start = commit_trace ? BLI_time_now_seconds() : 0.0;
  bool use_parallel_publish = false;
  if (staged_publish) {
    /* PERF02-A1: exact-level diagnostic only. All destination validation,
     * missing-page allocation and sample checks precede the first master
     * store. The caller retains the native quiescent owner; this does not
     * confer journal coverage authority. */
    using Grid = float[3];
    using AddressRange = std::pair<uintptr_t, uintptr_t>;
    const size_t grid_bytes = size_t(area) * sizeof(Grid);
    Array<Grid *> destinations(grids.size(), nullptr);
    Array<Grid *> replacements(grids.size(), nullptr);
    BLI_SCOPED_DEFER([&]() {
      for (Grid *p : replacements) {
        MEM_SAFE_DELETE(p);
      }
    });
    std::vector<AddressRange> ranges;
    ranges.reserve(grids.size());
    const auto address_range = [&](const Grid *p, AddressRange &out) {
      const uintptr_t first = reinterpret_cast<uintptr_t>(p);
      if (!p || first % alignof(float) ||
          grid_bytes > std::numeric_limits<uintptr_t>::max() - first ||
          MEM_allocN_len(p) < grid_bytes)
      {
        return false;
      }
      out = {first, first + grid_bytes};
      return true;
    };
    for (const int dirty_i : grids.index_range()) {
      const int g = grids[dirty_i];
      MDisps &dst = layer.disps[g];
      destinations[dirty_i] = dst.disps;
      if (dst.disps) {
        AddressRange range;
        if (!address_range(dst.disps, range)) {
          return failure("perf02_destination_extent");
        }
        ranges.push_back(range);
      }
      else if (!perf02_plan.reserve(size_t(area), sizeof(Grid))) {
        return not_applicable("perf02_replacement_budget");
      }
    }
    std::sort(ranges.begin(), ranges.end());
    for (size_t i = 1; i < ranges.size(); ++i) {
      if (ranges[i - 1].second > ranges[i].first) {
        return failure("perf02_selected_alias");
      }
    }
    /* Reject overlapping displacement pages in excluded grids and other
     * layers too. This is a coarse descriptor pass, not an HR sample scan.
     * Valid native allocations are a precondition (compatible() upstream). */
    const auto directory_disjoint = [&](const MDisps *directory, bool active_directory) {
      if (!directory || (!active_directory && directory == layer.disps)) {
        return false;
      }
      if (ranges.empty()) {
        return true;
      }
      for (int g = 0; g < ccg.grids_num; ++g) {
        if (active_directory &&
            std::binary_search(perf02_sorted.begin(), perf02_sorted.end(), g))
        {
          continue;
        }
        const Grid *p = directory[g].disps;
        if (!p) {
          continue;
        }
        AddressRange range;
        if (!address_range(p, range)) {
          return false;
        }
        const auto it = std::lower_bound(
            ranges.begin(), ranges.end(), range.first,
            [](const AddressRange &r, uintptr_t value) { return r.second <= value; });
        if (it != ranges.end() && it->first < range.second) {
          return false;
        }
      }
      return true;
    };
    if (!directory_disjoint(base, false)) {
      return failure("perf02_base_alias");
    }
    for (const MultiresSculptLayer &candidate : mmd.sculpt_layers) {
      if (candidate.grids_num != ccg.grids_num ||
          !directory_disjoint(candidate.disps, &candidate == &layer))
      {
        return failure("perf02_layer_alias");
      }
    }

    const auto selected = [&](int grid, int i) {
      return !use_exact_samples ||
             bool(ccg.sculpt_dirty_position_sample_flags[int64_t(grid) * area + i]);
    };
    const auto offset = [&](int dirty_i) -> uint64_t {
      return compact_staging ? uint64_t(staged_offsets[dirty_i]) :
                               uint64_t(dirty_i) * uint64_t(area);
    };
    const auto count = [&](int dirty_i) -> uint64_t {
      return compact_staging ? uint64_t(exact_sample_counts[dirty_i]) : uint64_t(area);
    };
    uint64_t cursor = 0;
    for (const int dirty_i : grids.index_range()) {
      const int g = grids[dirty_i];
      if (offset(dirty_i) != cursor ||
          !bke::multires_layers::exact_stage_slice_valid(
              area, uint64_t(staged.size()), offset(dirty_i), count(dirty_i), compact_staging,
              [&](int i) { return selected(g, i); },
              [&](uint64_t i, int axis) { return staged[int64_t(i)][axis]; }))
      {
        return failure("perf02_stage_layout");
      }
      cursor += count(dirty_i);
    }
    if (cursor != uint64_t(staged.size())) {
      return failure("perf02_stage_extent");
    }

    /* S02b: bounded candidate witnesses, never a writable stage alias.
     * Only the independent private-page comparison consumes these values. */
    struct DetachedCorrection {
      int dirty_i, sample;
      float3 value;
      unsigned route;
    };
    std::array<DetachedCorrection, 128> corrections{};
    size_t correction_count = 0;
    const char *preview_env = BLI_getenv("BLENDER_MULTIRES_LAYER_PREPUBLICATION_STABLE01");
    const bool preview_requested = preview_env && std::strcmp(preview_env, "1") == 0;
    const char *axis_env = BLI_getenv("BLENDER_MULTIRES_LAYER_AXIS_SHADOW_STABLE01");
    const bool axis_requested = preview_requested && axis_env && std::strcmp(axis_env, "1") == 0;
    Vector<bke::subdiv::MultiresAxisCorrection> axis_corrections;
    const bool correction_channels_valid =
        preview_requested &&
        (ccg.masks.is_empty() || ccg.masks.size() == ccg.positions.size()) &&
        (ccg.grid_hidden.is_empty() ||
         (ccg.grid_hidden.size() == ccg.grids_num && ccg.grid_hidden.group_size() == area));

    /* F18-B2: compare the actual validated packed/dense stage with the
     * arithmetic used by the equal-level native reshape. No replacement of
     * staged values, no extra persistent allocation, no publication authority.
     * Both use the current evaluator; this is not an independent cage oracle. */
    const char *f18_env = BLI_getenv("BLENDER_MULTIRES_LAYER_F18_COMPARE");
    if (f18_env && std::strcmp(f18_env, "1") == 0) {
      using bke::multires_reconstruction_audit::Metrics;
      constexpr int64_t sample_budget = 131072;
      if (full_sample_count > sample_budget || live_displacement_active) {
        std::printf("[PERF06_F18_TANGENT] result=SKIP_SCOPE authority=0\n");
      }
      else {
        Metrics interior, boundary, forward;
        uint64_t reported = 0, invalid_frame = 0;
        uint64_t forward_skipped = 0, neighbor_tested = 0, neighbor_exact = 0;
        const char *trace_env = BLI_getenv("BLENDER_MULTIRES_LAYER_F22_FLOAT_TRACE");
        const bool trace_float = trace_env && std::strcmp(trace_env, "1") == 0;
        uint64_t traced = 0;
        const auto float_bits = [](const float value) {
          uint32_t bits;
          std::memcpy(&bits, &value, sizeof(bits));
          return unsigned(bits);
        };
        const auto trace_vector = [&](const char *name, const float3 &value) {
          std::printf(" %s=%08x,%08x,%08x",
                      name, float_bits(value.x), float_bits(value.y), float_bits(value.z));
        };
        struct ForwardTrace {
          float3 composed;
          float3 displacement;
        };
        /* F22-E1: the inverse witness above is not a roundtrip proof.
         * On strict interior equal-resolution samples, replay the active
         * staged value in the actual stack order before any master store.
         * This uses the local frame, not an independent evaluator. */
        for (const int dirty_i : grids.index_range()) {
          const int g = grids[dirty_i];
          uint64_t packed = offset(dirty_i);
          for (int i = 0; i < area; ++i) {
            if (!selected(g, i)) {
              continue;
            }
            const uint64_t source = compact_staging ? packed++ : offset(dirty_i) + i;
            const int x = i % side, y = i / side;
            const bool edge = x == 0 || y == 0 || x == side - 1 || y == side - 1;
            const GridCoord coord{g, float(x) * inv_side, float(y) * inv_side};
            float3 P;
            float3x3 tangent;
            multires_reshape_evaluate_base_mesh_limit_at_grid(&context, &coord, P, tangent);
            const float determinant = math::determinant(tangent);
            if (!std::isfinite(determinant) || std::abs(determinant) < 1e-12f) {
              ++invalid_frame;
              continue;
            }
            const float3 D = ccg.positions[int64_t(g) * area + i] - P;
            float3 native = math::transform_direction(math::invert(tangent), D);
            native -= float3(base[g].disps[i]);
            for (const MultiresSculptLayer *other : other_layers) {
              if (other->disps[g].disps) {
                native -= float3(other->disps[g].disps[i]) * other->strength;
              }
            }
            native /= layer.strength;
            const float3 &candidate = staged[int64_t(source)];
            if (!edge) {
              const auto replay = [&](const float3 &active,
                                      float3 &position,
                                      ForwardTrace *trace = nullptr) {
                if (!base[g].disps || base[g].level != mmd.totlvl || base[g].totdisp != area) {
                  return false;
                }
                float3 composed(base[g].disps[i]);
                for (const MultiresSculptLayer &entry : mmd.sculpt_layers) {
                  if (!bke::multires_layers::is_effective(entry) || !entry.disps || entry.level <= 0) {
                    continue;
                  }
                  if (g >= entry.grids_num) return false;
                  const MDisps &grid = entry.disps[g];
                  if (&entry == &layer) {
                    composed += active * entry.strength;
                  }
                  else if (grid.disps) {
                    if (grid.level != mmd.totlvl || grid.totdisp != area) return false;
                    composed += float3(grid.disps[i]) * entry.strength;
                  }
                }
                const float3 displacement = math::transform_direction(tangent, composed);
                position = P;
                position += displacement;
                if (trace) {
                  *trace = {composed, displacement};
                }
                return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z);
              };
              const float3 &target = ccg.positions[int64_t(g) * area + i];
              float3 reconstructed;
              ForwardTrace trace;
              if (replay(candidate, reconstructed, (trace_float || axis_requested) ? &trace : nullptr)) {
                const uint64_t old_changed = forward.bit_changed;
                forward.add(target, reconstructed);
                if (forward.bit_changed != old_changed && neighbor_tested < 128) {
                  ++neighbor_tested;
                  /* F22-E2: compare alternative inverse arithmetic with the
                   * same float32 forward replay. No staged value changes. */
                  float3 prefix(base[g].disps[i]);
                  int prefix_count = 0;
                  for (const MultiresSculptLayer &entry : mmd.sculpt_layers) {
                    if (&entry == &layer) break;
                    if (!bke::multires_layers::is_effective(entry)) continue;
                    ++prefix_count;
                    if (entry.disps[g].disps) {
                      prefix += float3(entry.disps[g].disps[i]) * entry.strength;
                    }
                  }
                  const auto exact_replay = [&](const float3 &value) {
                    float3 result;
                    if (!replay(value, result)) return false;
                    Metrics exact;
                    exact.add(target, result);
                    return exact.comparable() && exact.bit_changed == 0;
                  };
                  float3 reverse = math::transform_direction(math::invert(tangent), D);
                  for (int j = int(other_layers.size()) - 1; j >= prefix_count; --j) {
                    const auto *other = other_layers[j];
                    if (other->disps[g].disps) {
                      reverse -= float3(other->disps[g].disps[i]) * other->strength;
                    }
                  }
                  reverse -= prefix;
                  reverse /= layer.strength;
                  const bool reverse_hit = exact_replay(reverse);
                  bke::multires_layers::ExactCandidateChoice<float3> choice;
                  choice.offer(reverse, 1, reverse_hit);
                  using D3 = std::array<double, 3>;
                  const auto to_double = [](const float3 &v) { return D3{v.x, v.y, v.z}; };
                  const auto det = [](const D3 &a, const D3 &b, const D3 &c) {
                    return a[0] * (b[1] * c[2] - b[2] * c[1]) -
                           b[0] * (a[1] * c[2] - a[2] * c[1]) +
                           c[0] * (a[1] * b[2] - a[2] * b[1]);
                  };
                  const D3 tx = to_double(tangent.x_axis()), ty = to_double(tangent.y_axis()),
                           tz = to_double(tangent.z_axis());
                  const D3 object_delta{double(target.x) - P.x, double(target.y) - P.y,
                                        double(target.z) - P.z};
                  const double determinant64 = det(tx, ty, tz);
                  int double_hit = -1, double_reverse_hit = -1;
                  if (std::isfinite(determinant64) && std::abs(determinant64) >= 1e-12) {
                    const D3 total{det(object_delta, ty, tz) / determinant64,
                                   det(tx, object_delta, tz) / determinant64,
                                   det(tx, ty, object_delta) / determinant64};
                    D3 legacy = total, ordered = total;
                    for (int axis = 0; axis < 3; ++axis) {
                      legacy[axis] -= double(base[g].disps[i][axis]);
                      for (const auto *other : other_layers) {
                        if (other->disps[g].disps) {
                          legacy[axis] -= double(other->disps[g].disps[i][axis]) * double(other->strength);
                        }
                      }
                      for (int j = int(other_layers.size()) - 1; j >= prefix_count; --j) {
                        const auto *other = other_layers[j];
                        if (other->disps[g].disps) {
                          const float3 contribution = float3(other->disps[g].disps[i]) * other->strength;
                          ordered[axis] -= double(contribution[axis]);
                        }
                      }
                      ordered[axis] -= double(prefix[axis]);
                      legacy[axis] /= double(layer.strength);
                      ordered[axis] /= double(layer.strength);
                    }
                    const auto test_double = [&](const D3 &v, unsigned route) -> int {
                      for (double value : v) {
                        if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max()) return -1;
                      }
                      const float3 value{float(v[0]), float(v[1]), float(v[2])};
                      const bool hit = exact_replay(value);
                      choice.offer(value, route, hit);
                      return int(hit);
                    };
                    double_hit = test_double(legacy, 2);
                    double_reverse_hit = test_double(ordered, 3);
                  }
                  /* B2a: same bounded search, sharing the standalone testable
                   * witness helper. The native oracle remains exact_replay.
                   * Never replace staged payload on this diagnostic path. */
                  const auto witness = bke::multires_layers::find_adjacent_float_witness(
                      std::array<float, 3>{candidate.x, candidate.y, candidate.z},
                      [&](const std::array<float, 3> &v) {
                        return exact_replay(float3(v[0], v[1], v[2]));
                      });
                  const bool found = witness.found;
                  neighbor_exact += uint64_t(found);
                  if (found) {
                    choice.offer(float3(witness.value[0], witness.value[1], witness.value[2]), 4, true);
                  }
                  if (axis_requested && !choice.found && correction_channels_valid &&
                      axis_corrections.size() < 128 && tangent.x_axis().z == 0.0f &&
                      tangent.y_axis().z == 0.0f &&
                      tangent.z_axis() == float3(0.0f, 0.0f, 1.0f) && P.z == 0.0f)
                  {
                    using bke::multires_reconstruction_audit::finite_exact;
                    const int64_t slot = int64_t(g) * area + i;
                    const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
                    const bool hidden = !ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
                    const float correction = (target.z - trace.composed.z) / layer.strength;
                    float3 composed = trace.composed;
                    composed.z += correction * layer.strength;
                    if (bke::multires_seam_solver::writable(true, true, hidden, mask) &&
                        std::isfinite(correction) && correction != 0.0f &&
                        finite_exact(target, P + math::transform_direction(tangent, composed)))
                    {
                      axis_corrections.append({slot, correction});
                    }
                  }
                  if (trace_float && !choice.found) {
                    ++traced;
                    std::printf("[PERF06_F22_FLOAT_SAMPLE] grid=%d offset=%d", g, i);
                    trace_vector("target", target);
                    trace_vector("limit", P);
                    trace_vector("tx", tangent.x_axis());
                    trace_vector("ty", tangent.y_axis());
                    trace_vector("tz", tangent.z_axis());
                    trace_vector("base", float3(base[g].disps[i]));
                    trace_vector("stage", candidate);
                    trace_vector("reference_inverse", native);
                    trace_vector("composed", trace.composed);
                    trace_vector("displacement", trace.displacement);
                    trace_vector("reconstructed", reconstructed);
                    std::printf(" authority=0\n");
                    unsigned index = 0;
                    for (const MultiresSculptLayer &entry : mmd.sculpt_layers) {
                      const unsigned layer_index = index++;
                      if (!bke::multires_layers::is_effective(entry) || !entry.disps ||
                          entry.level <= 0)
                      {
                        continue;
                      }
                      const bool active = &entry == &layer;
                      const MDisps &grid = entry.disps[g];
                      if (!active && !grid.disps) {
                        continue;
                      }
                      std::printf("[PERF06_F22_FLOAT_LAYER] index=%u active=%d strength=%08x",
                                  layer_index, int(active), float_bits(entry.strength));
                      trace_vector("payload", active ? candidate : float3(grid.disps[i]));
                      std::printf(" authority=0\n");
                    }
                    std::printf("[PERF06_F22_FLOAT_END] grid=%d offset=%d authority=0\n", g, i);
                  }
                  if (choice.found && correction_channels_valid &&
                      correction_count < corrections.size())
                  {
                    const int64_t slot = int64_t(g) * area + i;
                    const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
                    const bool hidden = !ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
                    if (!hidden && std::isfinite(mask) && mask >= 0.0f && mask < 1.0f) {
                      corrections[correction_count++] = {dirty_i, i, choice.value, choice.route};
                    }
                  }
                  std::printf("[PERF06_F22_FORWARD_SAMPLE] grid=%d offset=%d neighbor_exact=%d "
                              "reverse_exact=%d double_exact=%d double_reverse_exact=%d authority=0\n",
                              g, i, int(found), int(reverse_hit), double_hit, double_reverse_hit);
                }
              }
              else {
                ++forward_skipped;
              }
            }
            Metrics &metric = edge ? boundary : interior;
            const uint64_t previous = metric.bit_changed;
            metric.add(candidate, native);
            if (metric.bit_changed != previous && reported < 128) {
              uint32_t a[3], b[3];
              for (int axis = 0; axis < 3; ++axis) {
                std::memcpy(&a[axis], &candidate[axis], sizeof(float));
                std::memcpy(&b[axis], &native[axis], sizeof(float));
              }
              std::printf("[PERF06_F18_TANGENT_SAMPLE] grid=%d offset=%d boundary=%d "
                          "stage=%08x,%08x,%08x native=%08x,%08x,%08x authority=0\n",
                          g, i, int(edge), unsigned(a[0]), unsigned(a[1]), unsigned(a[2]),
                          unsigned(b[0]), unsigned(b[1]), unsigned(b[2]));
              ++reported;
            }
          }
        }
        const uint64_t changed = interior.bit_changed + boundary.bit_changed;
        const uint64_t nonfinite = interior.nonfinite + boundary.nonfinite;
        const uint64_t samples = interior.samples + boundary.samples;
        std::printf("[PERF06_F18_TANGENT] result=%s samples=%llu interior=%llu boundary=%llu "
                    "interior_changed=%llu boundary_changed=%llu nonfinite=%llu invalid_frame=%llu "
                    "omitted=%llu fast=%d frame_cache=%d compact=%d authority=0\n",
                    samples != uint64_t(solved_sample_count) || nonfinite || invalid_frame ?
                        "INCONCLUSIVE" : changed ? "MISMATCH" : "EXACT",
                    static_cast<unsigned long long>(samples),
                    static_cast<unsigned long long>(interior.samples),
                    static_cast<unsigned long long>(boundary.samples),
                    static_cast<unsigned long long>(interior.bit_changed),
                    static_cast<unsigned long long>(boundary.bit_changed),
                    static_cast<unsigned long long>(nonfinite),
                    static_cast<unsigned long long>(invalid_frame),
                    static_cast<unsigned long long>(changed - reported),
                    int(use_fast_tangent_solve), int(commit_frame_cache_enabled),
                    int(compact_staging));
        std::printf("[PERF06_F22_FORWARD] result=%s samples=%llu changed=%llu skipped=%llu "
                    "nonfinite=%llu neighbor_tested=%llu neighbor_exact=%llu "
                    "neighbor_omitted=%llu authority=0\n",
                    !forward.comparable() || forward_skipped || invalid_frame ? "INCONCLUSIVE" :
                        forward.bit_changed ? "MISMATCH" : "EXACT",
                    static_cast<unsigned long long>(forward.samples),
                    static_cast<unsigned long long>(forward.bit_changed),
                    static_cast<unsigned long long>(forward_skipped),
                    static_cast<unsigned long long>(forward.nonfinite),
                    static_cast<unsigned long long>(neighbor_tested),
                    static_cast<unsigned long long>(neighbor_exact),
                    static_cast<unsigned long long>(forward.bit_changed - neighbor_tested));
        if (trace_float) {
          std::printf("[PERF06_F22_FLOAT_SUMMARY] traced=%llu untested=%llu authority=0\n",
                      static_cast<unsigned long long>(traced),
                      static_cast<unsigned long long>(forward.bit_changed - neighbor_tested));
        }
      }
      std::fflush(stdout);
    }

    /* STABLE01-S02: validate a detached candidate BEFORE any persistent
     * store. The existing native reference evaluator reads the same ordered
     * layer stack, with only the selected active pages replaced. Never
     * temporarily swap live pointers, even for this bounded CHECK probe.
     * This observation is not permission to publish or retain the live CCG. */
    /* Q09D1/D2: single private candidate spanning review and the ordinary
     * PERF02 pre-store boundary. Never a publication permit. */
    struct HandoffPageRelease {
      void operator()(Grid *p) const noexcept { MEM_delete(p); }
    };
    using HandoffPage = std::unique_ptr<Grid, HandoffPageRelease>;
    struct RetainedCandidate {
      std::vector<std::pair<int, HandoffPage>> pages;
      std::vector<bke::multires_corrections::Record> high;
      std::vector<bke::multires_layer_residual::AxisRecord> axis;
      std::vector<bke::multires_layer_residual::Record> low;
      std::vector<int> corner_ids;
      std::vector<float3> cage_positions;
      std::vector<int2> cage_edges;
      std::vector<int> cage_corner_edges, cage_corner_verts, cage_offsets;
      Array<float3> target_positions;
      std::vector<std::pair<int, Grid *>> master_pages;
      bke::multires_corrections::Scope scope;
      decltype(mesh.runtime->multires_master_writes.correction_observations()) observations;
      const MDisps *directory = nullptr;
      const float3 *positions = nullptr;
      uint64_t recipe = 0;
      int uid = 0;
      int64_t samples = 0;
      bool historical = false;
    };
    std::unique_ptr<RetainedCandidate> retained_correction_candidate;
    if (preview_requested) {
      using bke::multires_reconstruction_audit::Metrics;
      const auto review = [&]() -> bool {
        const int64_t n = ccg.positions.size();
        if (n <= 0 || n > 1048576 || mmd.sculpt_layers.count() > 16 ||
            !BLI_thread_is_main() || ccg.level != mmd.totlvl ||
            (!ccg.masks.is_empty() && ccg.masks.size() != n) ||
            (!ccg.grid_hidden.is_empty() &&
             (ccg.grid_hidden.size() != ccg.grids_num ||
              ccg.grid_hidden.group_size() != area)) ||
            !bke::multires_reconstruction_audit::rebuild_payload_fits(
                uint64_t(n), uint64_t(full_sample_count), sizeof(float3), 64ULL * 1024 * 1024))
        {
          return false;
        }
        auto before = multires_perf06_full_reference(mesh, mmd, ccg);
        if (!before) return false;
        Array<float3> old_positions = std::move(before->positions);
        before.reset();

        /* Copy descriptors, never ownership. The temporary evaluator is
         * destroyed before the borrowed stack and replacement pages. */
        Array<Grid *> pages(grids.size(), nullptr);
        BLI_SCOPED_DEFER([&]() {
          for (Grid *page : pages) MEM_SAFE_DELETE(page);
        });
        Array<MDisps> directory(layer.grids_num);
        for (const int g : directory.index_range()) directory[g] = layer.disps[g];
        for (const int dirty_i : grids.index_range()) {
          const int g = grids[dirty_i];
          Grid *page = MEM_new_array_zeroed<Grid>(area, "STABLE01 detached candidate");
          if (!page) return false;
          pages[dirty_i] = page;
          if (directory[g].disps) {
            std::memcpy(page, directory[g].disps, grid_bytes);
          }
          bke::multires_layers::exact_stage_slice_store(
              area, offset(dirty_i), compact_staging,
              [&](int i) { return selected(g, i); },
              [&](int i, uint64_t src) { copy_v3_v3(page[i], staged[int64_t(src)]); });
          directory[g].disps = page;
        }
        /* DNA disables owning copies. This temporary borrows the original
         * immutable descriptor fields and owns no modifier resources.
         * Replace only its layer-list links; the detached evaluator dies
         * before stack and directory storage. Never call modifier free. */
        MultiresModifierData candidate_mmd = dna::shallow_copy(mmd);
        Array<MultiresSculptLayer> stack(mmd.sculpt_layers.count());
        int k = 0, active_count = 0;
        const MultiresSculptLayer *axis_layer = nullptr;
        for (const MultiresSculptLayer &entry : mmd.sculpt_layers) {
          stack[k] = entry;
          stack[k].prev = k ? &stack[k - 1] : nullptr;
          stack[k].next = k + 1 < stack.size() ? &stack[k + 1] : nullptr;
          if (&entry == &layer) {
            stack[k].disps = directory.data();
            axis_layer = &stack[k];
            ++active_count;
          }
          ++k;
        }
        if (active_count != 1 || k != stack.size()) return false;
        candidate_mmd.sculpt_layers.first = &stack.first();
        candidate_mmd.sculpt_layers.last = &stack.last();
        /* S02d chooses actual independent-reconstruction misses rather than
         * only misses of the local forward witness. Keep the two A/B lanes
         * independent. No extra full positions array is retained. */
        struct ResidualSlot { int dirty_i, sample; };
        std::array<ResidualSlot, 128> residual_slots{};
        size_t residual_count = 0;
        uint64_t residual_eligible = 0;
        struct SeamReplay {
          uint64_t slot;
          int dirty_i, sample;
          float3 original, proposed;
        };
        constexpr size_t seam_group_budget = 3;
        constexpr size_t mapped_group_budget = 24;
        std::array<SeamReplay,seam_group_budget*bke::multires_seam_solver::max_writes> seam_replay{};
        size_t seam_replay_count = 0;
        std::unordered_set<uint64_t> seam_replay_impact;
        Array<float3> axis_baseline;
        std::array<float3, 128> correction_originals{};
        const auto measure_candidate = [&](int variant) -> bool {
        const bool combined_seam = variant == 3;
        const auto rebuild = [&]() {
          return combined_seam ?
                     multires_perf06_full_reference(
                         mesh, candidate_mmd, ccg, axis_layer, axis_corrections.as_span()) :
                     multires_perf06_full_reference(mesh, candidate_mmd, ccg);
        };
        std::vector<uint64_t> seam_targets;
        auto candidate_view = rebuild();
        if (!candidate_view || candidate_view->positions.size() != n) return false;
        Metrics target, unchanged, protected_slots;
        uint64_t edited = 0, invalid_masks = 0, interior = 0, boundary = 0;
        for (int64_t slot = 0; slot < n; ++slot) {
          const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
          const bool hidden = !ccg.grid_hidden.is_empty() &&
                              bool(ccg.grid_hidden[slot / area][slot % area]);
          invalid_masks += !std::isfinite(mask) || mask < 0.0f || mask > 1.0f;
          const float3 &old = old_positions[slot];
          const float3 &live = ccg.positions[slot];
          const float3 &next = candidate_view->positions[slot];
          Metrics old_live;
          old_live.add(old, live);
          if (!old_live.comparable()) return false;
          const uint64_t changed_before = target.bit_changed;
          target.add(live, next);
          if (target.bit_changed != changed_before) {
            const int i = int(slot % area);
            const int x = i % side, y = i / side;
            const bool edge = x == 0 || y == 0 || x == side - 1 || y == side - 1;
            boundary += edge;
            interior += !edge;
            if ((variant == 0 || combined_seam) && edge && seam_targets.size() < 128) {
              seam_targets.push_back(uint64_t(slot));
            }
          }
          edited += old_live.bit_changed != 0;
          if (old_live.bit_changed == 0) unchanged.add(old, next);
          if (hidden || mask == 1.0f) protected_slots.add(old, next);
        }
        const bool finite = target.comparable() && !unchanged.nonfinite &&
                            !protected_slots.nonfinite && !invalid_masks;
        const bool exact = finite && !target.bit_changed && !unchanged.bit_changed &&
                           !protected_slots.bit_changed;
        std::printf("[%s] result=%s samples=%llu edited=%llu "
                    "target_changed=%llu unchanged_samples=%llu unchanged_changed=%llu "
                    "protected_samples=%llu protected_changed=%llu interior=%llu boundary=%llu "
                    "nonfinite=%llu invalid_masks=%llu master_stores=0 authority=0\n",
                    combined_seam ? "STABLE01_RC2_SEAM_BASELINE" :
                        variant == 2 ? "STABLE01_S02_ANCHORED" :
                        variant == 1 ? "STABLE01_S02_CORRECTED" : "STABLE01_S02_PREPUBLICATION",
                    !finite ? "INCONCLUSIVE" : exact ? "EXACT" : "MISMATCH",
                    static_cast<unsigned long long>(target.samples),
                    static_cast<unsigned long long>(edited),
                    static_cast<unsigned long long>(target.bit_changed),
                    static_cast<unsigned long long>(unchanged.samples),
                    static_cast<unsigned long long>(unchanged.bit_changed),
                    static_cast<unsigned long long>(protected_slots.samples),
                    static_cast<unsigned long long>(protected_slots.bit_changed),
                    static_cast<unsigned long long>(interior),
                    static_cast<unsigned long long>(boundary),
                    static_cast<unsigned long long>(target.nonfinite),
                    static_cast<unsigned long long>(invalid_masks));
        if (combined_seam &&
            (!finite || interior || unchanged.bit_changed || protected_slots.bit_changed))
        {
          std::printf("[STABLE01_RC2_SEAM_SHADOW] result=REFUSED_BASELINE "
                      "master_stores=0 authority=0\n");
          return true;
        }
        if ((variant == 0 || combined_seam) && finite) {
          Array<SeamReplay> combined_replay(
              combined_seam ? mapped_group_budget * bke::multires_seam_solver::max_writes : 0);
          size_t combined_replay_count = 0;
          std::unordered_set<uint64_t> combined_replay_impact;
          const MutableSpan<SeamReplay> trial_replay = combined_seam ?
              combined_replay.as_mutable_span() : MutableSpan(seam_replay.data(), seam_replay.size());
          auto &trial_replay_count = combined_seam ? combined_replay_count : seam_replay_count;
          auto &trial_replay_impact = combined_seam ? combined_replay_impact : seam_replay_impact;
          /* S02c.1: reuse the native six-stage seam index and PERF06
           * closure. Raw displacement may read other grids on a coarse
           * face, so expand its entire perimeter conservatively before
           * forward closure. This is a read/write-scope census, not a
           * solver and not an independent proof of writer coverage. */
          using namespace bke::multires_canonical_seam;
          std::vector<Slot> raw;
          std::unordered_set<Slot> affected;
          uint64_t excluded = 0, protected_outputs = 0, available = 0;
          const auto lookup = [&](int stage, Slot id, Group &group) {
            Vector<uint64_t> members;
            bool pair = false;
            if (!BKE_subdiv_ccg_canonical_seam_group_perf06(ccg,stage,id,members,pair)) return false;
            group.kind = pair ? Kind::Pair : Kind::Accumulate;
            group.slots.assign(members.begin(),members.end());
            return true;
          };
          /* The same conservative coarse-face closure is used for the
           * census and the narrower actual-writer footprint. */
          const auto close_raw = [&](const std::vector<Slot> &seed,
                                     std::unordered_set<Slot> &output,
                                     std::unordered_set<Slot> *raw_seed=nullptr) -> bool {
            output.clear();
            const auto faces = mesh.faces();
            if (ccg.grid_to_face_map.size() != ccg.grids_num) return false;
            std::unordered_set<int> touched_faces;
            for (Slot slot : seed) {
              if (slot >= uint64_t(n)) return false;
              const int g = int(slot / area);
              if (g < 0 || g >= ccg.grids_num) return false;
              const int face = ccg.grid_to_face_map[g];
              if (!faces.index_range().contains(face) || !faces[face].contains(g) ||
                  faces[face].size() > 64) return false;
              touched_faces.insert(face);
            }
            for (int face : touched_faces) {
              for (int g : faces[face]) {
                if (g < 0 || g >= ccg.grids_num) return false;
                for (int i = 0; i < side; ++i) {
                  output.insert(uint64_t(g)*area+i);
                  output.insert(uint64_t(g)*area+(side-1)*side+i);
                  output.insert(uint64_t(g)*area+i*side);
                  output.insert(uint64_t(g)*area+i*side+side-1);
                  if (output.size() > 65536) return false;
                }
              }
            }
            output.insert(seed.begin(),seed.end());
            if (raw_seed) *raw_seed=output;
            return Plan::forward_closure(uint64_t(n),output,lookup);
          };
          const auto seam_scope = [&]() -> bool {
            if (seam_targets.empty()) return boundary == 0;
            Plan plan{uint64_t(n)};
            for (Slot slot : seam_targets) {
              if (!plan.target(slot)) return false;
            }
            for (int stage = 5; stage >= 0; --stage) {
              if (!plan.reverse_stage_local(stage,lookup)) return false;
            }
            if (!plan.raw_members(raw) || !close_raw(raw,affected)) return false;
            std::unordered_set<int> staged_grids(grids.begin(),grids.end());
            for (Slot slot : affected) {
              const int g = int(slot/area), i = int(slot%area);
              const bool in_stage = staged_grids.count(g) && selected(g,i);
              const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[int64_t(slot)];
              const bool hidden = !ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
              const bool protect = hidden || mask == 1.0f;
              excluded += !in_stage;
              protected_outputs += protect;
              available += in_stage && !protect;
            }
            return true;
          };
          const bool scope_ok = seam_scope();
          /* G: census transitive overlap of conservative target footprints.
           * Do not interpret disjoint observed components as write authority.
           * This is opt-in diagnostics only; no change to the solver groups. */
          const char *component_env =
              BLI_getenv("BLENDER_MULTIRES_LAYER_COMPONENT_CENSUS_STABLE01");
          if (component_env && std::strcmp(component_env,"1")==0) {
            bke::multires_seam_solver::ComponentCensus census;
            if (scope_ok && boundary==seam_targets.size() && n<=262144) {
              try {
                census=bke::multires_seam_solver::overlap_components(
                    seam_targets.size(),65536,262144,
                    [&](size_t i,std::vector<uint64_t> &slots) {
                      Plan p{uint64_t(n)};
                      if (!p.target(seam_targets[i])) return false;
                      for (int stage=5;stage>=0;--stage) {
                        if (!p.reverse_stage_local(stage,lookup)) return false;
                      }
                      std::vector<Slot> seeds;
                      std::unordered_set<Slot> impact;
                      if (!p.raw_members(seeds) || !close_raw(seeds,impact)) return false;
                      if (impact.size()>65536) return false;
                      slots.assign(impact.begin(),impact.end());
                      return true;
                    });
              }
              catch (const std::bad_alloc &) {
                census={};
              }
            }
            std::printf("[STABLE01_S02_COMPONENT_CENSUS] result=%s targets=%llu components=%llu "
                        "largest=%llu unique_slots=%llu visits=%llu authority=0 master_stores=0\n",
                        census.complete?"COMPLETE_CONSERVATIVE":"REFUSED",
                        static_cast<unsigned long long>(seam_targets.size()),
                        static_cast<unsigned long long>(census.components),
                        static_cast<unsigned long long>(census.largest),
                        static_cast<unsigned long long>(census.unique_slots),
                        static_cast<unsigned long long>(census.visits));
          }
          std::printf("[STABLE01_S02_SEAM_SCOPE] result=%s boundary=%llu targets=%llu "
                      "raw_reads=%llu affected_outputs=%llu excluded_outputs=%llu "
                      "protected_outputs=%llu available_slots=%llu authority=0\n",
                      !scope_ok ? "INCONCLUSIVE" : boundary > seam_targets.size() ?
                          "PARTIAL" : "OBSERVED",
                      static_cast<unsigned long long>(boundary),
                      static_cast<unsigned long long>(seam_targets.size()),
                      static_cast<unsigned long long>(raw.size()),
                      static_cast<unsigned long long>(affected.size()),
                      static_cast<unsigned long long>(excluded),
                      static_cast<unsigned long long>(protected_outputs),
                      static_cast<unsigned long long>(available));
          /* S02c.2-c.4: an explicitly bounded coupled trial. Reverse seam
           * members are only read candidates; write eligibility additionally
           * requires an owned detached page, the exact stage selection and
           * an unprotected sample. The independent full evaluator measures
           * raw cross-grid reads as well as all six stitching stages.
           * Even accepted proposals are restored: no release authority. */
          /* S02m: try distinct bounded native writer groups. No claim
           * that different groups are independent or can run in parallel.
           * Each failed trial restores its pages before the next group. */
          const size_t census_impact = affected.size();
          std::vector<std::vector<Slot>> attempted_groups;
          std::unordered_set<Slot> probed_writers;
          std::vector<std::unordered_set<Slot>> responding_writers(
              combined_seam ? seam_targets.size() : 0);
          size_t first_group_count=0,accepted_groups=0;
          std::unordered_set<Slot> first_group_impact;
          uint64_t full_probes_total=0,regional_probes_total=0,full_trials_total=0;
          BLI_SCOPED_DEFER([&]() {
            std::printf("[STABLE01_S02_SOLVER_WORK] full_probes=%llu regional_probes=%llu "
                        "full_trials=%llu master_stores=0 authority=0\n",
                        static_cast<unsigned long long>(full_probes_total),
                        static_cast<unsigned long long>(regional_probes_total),
                        static_cast<unsigned long long>(full_trials_total));
          });
          std::unordered_map<int, int> private_indices;
          bool distinct_grids = true;
          for (const int dirty_i : grids.index_range()) {
            distinct_grids &= private_indices.emplace(grids[dirty_i], dirty_i).second;
          }
          const auto admitted = [&](Slot slot) -> bool {
            if (slot >= uint64_t(n)) return false;
            const int g = int(slot / area), i = int(slot % area);
            const auto it = private_indices.find(g);
            if (it == private_indices.end()) return false;
            const int dirty_i = it->second;
            const bool owned = pages[dirty_i] && directory[g].disps == pages[dirty_i] &&
                               directory[g].disps != layer.disps[g].disps;
            const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[int64_t(slot)];
            const bool hidden = !ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
            return bke::multires_seam_solver::writable(owned, selected(g, i), hidden, mask);
          };
          struct ReadSet {
            bool complete = false;
            std::unordered_set<Slot> slots;
          };
          std::vector<ReadSet> read_sets(combined_seam ? seam_targets.size() : 0);
          std::vector<std::vector<Slot>> mapped_groups;
          if (combined_seam && candidate_view->subdiv && distinct_grids && scope_ok &&
              boundary == seam_targets.size())
          {
            auto *subdiv = candidate_view->subdiv;
            const auto faces = mesh.faces();
            const Span<int> offsets = bke::subdiv::face_ptex_offset_get(subdiv);
            constexpr size_t max_raw_queries = 16384;
            size_t raw_queries = 0;
            for (size_t j = 0; j < seam_targets.size(); ++j) {
              const Slot target_slot = seam_targets[j];
              Plan dependency{uint64_t(n)};
              bool complete = dependency.target(target_slot);
              for (int stage = 5; complete && stage >= 0; --stage) {
                complete = dependency.reverse_stage_local(stage, lookup);
              }
              std::vector<Slot> inputs;
              complete = complete && dependency.raw_members(inputs) &&
                         inputs.size() <= max_raw_queries - raw_queries;
              std::unordered_set<Slot> readable;
              if (complete) {
                raw_queries += inputs.size();
                for (Slot input : inputs) {
                  int ptex;
                  float u, v;
                  std::array<Slot, 4> reads;
                  int count;
                  if (!multires_perf06_raw_coordinates(ccg, faces, offsets, input, ptex, u, v) ||
                      !bke::subdiv::displacement_raw_read_slots_rc2(
                          *subdiv, directory.data(), ptex, u, v, reads, count))
                  {
                    complete = false;
                    break;
                  }
                  readable.insert(reads.begin(), reads.begin() + count);
                }
              }
              if (!complete) continue;
              std::vector<Slot> writers;
              for (Slot writer : readable) {
                if (admitted(writer)) writers.push_back(writer);
              }
              read_sets[j] = {true, std::move(readable)};
              if (writers.empty() || writers.size() > bke::multires_seam_solver::max_writes) {
                continue;
              }
              std::sort(writers.begin(), writers.end());
              mapped_groups.push_back(std::move(writers));
            }
            std::sort(mapped_groups.begin(), mapped_groups.end(), [](const auto &a, const auto &b) {
              if (a.size() != b.size()) return a.size() < b.size();
              return a < b;
            });
            mapped_groups.erase(std::unique(mapped_groups.begin(), mapped_groups.end()),
                                mapped_groups.end());
          }
          size_t next_mapped_group = 0;
          uint64_t quantized_groups = 0, quantized_replays = 0;
          uint64_t quantized_full_checks = 0, quantized_hits = 0;
          uint64_t quantized_extended_visits = 0, quantized_extended_replays = 0;
          uint64_t quantized_extended_hits = 0;
          const auto seam_trial = [&]() -> const char * {
            namespace solver = bke::multires_seam_solver;
            using bke::multires_reconstruction_audit::finite_exact;
            using bke::multires_reconstruction_audit::residual_progress;
            using bke::multires_reconstruction_audit::ResidualProgress;
            constexpr uint64_t budget = 64ULL * 1024 * 1024;
            /* old positions plus the baseline CCG positions and normals. */
            const uint64_t retained_bytes = uint64_t(n) * sizeof(float3) * 3;
            if (!scope_ok || boundary != seam_targets.size()) return "INCOMPLETE_SCOPE";
            if (seam_targets.empty()) return "NO_RESIDUAL";
            /* Monotonic progress against an already damaged baseline is
             * not a protected result. This lane cannot repair protected
             * bytes; use the existing independent protection repair lane. */
            if (protected_slots.bit_changed) return "PROTECTED_BASELINE_MISMATCH";
            if (n > 262144 || retained_bytes >= budget ||
                !bke::multires_reconstruction_audit::rebuild_payload_fits(
                    uint64_t(n), uint64_t(full_sample_count), sizeof(float3),
                    budget - retained_bytes))
            {
              return "SKIP_BUDGET";
            }
            if (!distinct_grids) return "DUPLICATE_GRID";
            struct Write {
              Slot slot;
              int dirty_i, sample;
              float3 original;
            };
            std::array<Write,solver::max_writes> writes{};
            size_t count = 0;
            const char *coupled_env = BLI_getenv("BLENDER_MULTIRES_LAYER_COUPLED_RC2A");
            const bool coupled = coupled_env && std::strcmp(coupled_env,"1")==0;
            const size_t writer_limit = coupled ? solver::max_writes : solver::legacy_max_writes;
            /* Pick a single seed and its native reverse dependency group.
             * This is a bounded group, not a proof of disjoint components:
             * coarse-face cross-grid reads may couple separate groups. */
            std::vector<Slot> group_raw;
            bool seeded = false;
            /* Deterministic largest object-space residual first; tie by
             * native slot id. A seed is a heuristic, not write authority. */
            auto ranked_targets = seam_targets;
            const auto error2 = [&](Slot slot) {
              Metrics m;
              m.add(ccg.positions[int64_t(slot)],candidate_view->positions[int64_t(slot)]);
              return m.squared_sum;
            };
            std::sort(ranked_targets.begin(),ranked_targets.end(),[&](Slot a,Slot b) {
              const double ea = error2(a),eb = error2(b);
              return ea == eb ? a < b : ea > eb;
            });
            size_t expansion_target_visits=0, expansion_writer_checks=0;
            if (combined_seam) {
              while (next_mapped_group < mapped_groups.size()) {
                group_raw = mapped_groups[next_mapped_group++];
                group_raw.erase(std::remove_if(group_raw.begin(), group_raw.end(), [&](Slot slot) {
                  return std::any_of(trial_replay.begin(), trial_replay.begin() + trial_replay_count,
                                     [&](const SeamReplay &entry) { return entry.slot == slot; });
                }), group_raw.end());
                if (group_raw.empty() ||
                    std::find(attempted_groups.begin(), attempted_groups.end(), group_raw) !=
                        attempted_groups.end())
                {
                  continue;
                }
                attempted_groups.push_back(group_raw);
                seeded = true;
                break;
              }
            }
            else {
              for (Slot target_slot : ranked_targets) {
                if (!admitted(target_slot)) continue;
                Plan group_plan{uint64_t(n)};
                if (!group_plan.target(target_slot)) return "GROUP_FAILED";
                for (int stage = 5; stage >= 0; --stage) {
                  if (!group_plan.reverse_stage_local(stage,lookup)) return "GROUP_FAILED";
                }
                if (!group_plan.raw_members(group_raw)) return "GROUP_FAILED";
                std::vector<Slot> eligible;
                for (Slot slot : group_raw) {
                  if (!admitted(slot)) continue;
                  bool already_retained=false;
                  for (size_t j=0;j<trial_replay_count;++j) {
                    already_retained |= trial_replay[j].slot==slot;
                  }
                  if (!already_retained) eligible.push_back(slot);
                }
                /* raw_members is sorted; canonicalize the actual write subset
                 * rather than counting equivalent target aliases as retries. */
                if (eligible.size() > writer_limit) eligible.resize(writer_limit);
                /* Expand only across intersecting conservative output footprints.
                 * Every added writer is independently admitted on a detached page.
                 * Bounded candidate scans; reuse the native reverse/forward plan. */
                if (coupled && !eligible.empty() && eligible.size() < writer_limit) {
                  std::unordered_set<Slot> footprint;
                  if (!close_raw(eligible,footprint) || footprint.size()>4096)
                    return "COUPLED_SCOPE_REFUSED";
                  for (Slot other : ranked_targets) {
                    if (other==target_slot || !admitted(other)) continue;
                    if (expansion_target_visits>=16 || eligible.size()==writer_limit) break;
                    ++expansion_target_visits;
                    Plan other_plan{uint64_t(n)};
                    if (!other_plan.target(other)) return "COUPLED_SCOPE_REFUSED";
                    for (int stage=5;stage>=0;--stage) {
                      if (!other_plan.reverse_stage_local(stage,lookup))
                        return "COUPLED_SCOPE_REFUSED";
                    }
                    std::vector<Slot> members, next;
                    if (!other_plan.raw_members(members)) return "COUPLED_SCOPE_REFUSED";
                    for (Slot slot : members) {
                      if (!admitted(slot)) continue;
                      bool retained_writer=false;
                      for (size_t j=0;j<trial_replay_count;++j)
                        retained_writer |= trial_replay[j].slot==slot;
                      if (!retained_writer) next.push_back(slot);
                    }
                    if (next.empty()) continue;
                    /* Check the actual added writer, not the footprint of
                     * an entire candidate group that may be truncated.
                     * A discarded connecting writer must not justify admission. */
                    for (Slot slot : next) {
                      if (eligible.size()==writer_limit) break;
                      if (std::binary_search(eligible.begin(),eligible.end(),slot)) continue;
                      if (expansion_writer_checks>=64) break;
                      ++expansion_writer_checks;
                      const std::vector<Slot> single{slot};
                      std::unordered_set<Slot> impact;
                      if (!close_raw(single,impact) || impact.size()>4096)
                        return "COUPLED_SCOPE_REFUSED";
                      bool overlaps=false;
                      for (Slot output : impact) {
                        if (footprint.count(output)) { overlaps=true; break; }
                      }
                      if (solver::append_connected_writers(eligible,single,overlaps,writer_limit)) {
                        if (!close_raw(eligible,footprint) || footprint.size()>4096)
                          return "COUPLED_SCOPE_REFUSED";
                      }
                    }
                    if (expansion_writer_checks>=64) break;
                  }
                }
                if (eligible.empty() ||
                    std::find(attempted_groups.begin(),attempted_groups.end(),eligible) !=
                        attempted_groups.end()) continue;
                attempted_groups.push_back(eligible);
                group_raw = std::move(eligible);
                seeded = true;
                break;
              }
            }
            if (!seeded) return attempted_groups.empty() ? "NO_ADMITTED_TARGET" :
                                                               "GROUPS_EXHAUSTED";
            for (Slot slot : group_raw) {
              if (!admitted(slot)) continue;
              const int g = int(slot / area), i = int(slot % area);
              const int dirty_i = private_indices.at(g);
              const float3 original(pages[dirty_i][i]);
              if (!std::isfinite(original.x) || !std::isfinite(original.y) ||
                  !std::isfinite(original.z)) return "NONFINITE_PAYLOAD";
              writes[count++] = {slot,dirty_i,i,original};
              if (count == writes.size()) break;
            }
            if (!count) return "NO_WRITABLE_SAMPLE";
            if (coupled) {
              std::printf("[STABLE01_RC2A_COUPLED] writes=%llu limit=%llu authority=0 master_stores=0\n",
                          static_cast<unsigned long long>(count),
                          static_cast<unsigned long long>(writer_limit));
            }
            std::vector<Slot> writer_seed;
            for (size_t j=0;j<count;++j) writer_seed.push_back(writes[j].slot);
            if (!close_raw(writer_seed,affected) || (coupled && affected.size()>4096))
              return "WRITER_CLOSURE_FAILED";
            std::printf("[STABLE01_S02_WRITER_CLOSURE] census=%llu actual=%llu writes=%llu authority=0\n",
                        static_cast<unsigned long long>(census_impact),
                        static_cast<unsigned long long>(affected.size()),
                        static_cast<unsigned long long>(count));
            std::vector<Slot> targets;
            for (Slot slot : seam_targets) {
              if (admitted(slot) && affected.count(slot)) targets.push_back(slot);
            }
            if (targets.empty()) return "NO_ADMITTED_TARGET";
            solver::System system;
            system.rows = targets.size() * 3;
            system.columns = count * 3;
            if (system.rows > solver::max_rows) return "SKIP_BUDGET";
            for (size_t t = 0; t < targets.size(); ++t) {
              const int64_t slot = int64_t(targets[t]);
              for (int axis = 0; axis < 3; ++axis) {
                system.residual[t*3+axis] = double(ccg.positions[slot][axis]) -
                                           double(candidate_view->positions[slot][axis]);
              }
            }
            solver::System analytic_system=system;
            size_t analytic_columns=0;
            /* A fixed output is protected/excluded or already exact.
             * Keep only changed fixed outputs, cap sparse response storage.
             * All other outputs still participate in the final global gate. */
            std::unordered_map<Slot,std::array<solver::Step,3>> fixed_response;
            constexpr size_t max_fixed = 128;

            /* S02j: reuse the existing PERF06 six-stage replay and S02
             * topology assets on the same detached descriptor environment.
             * Each probe gets a fresh numeric/displacement binding. Baseline
             * parity is mandatory; the final independent full CCG gate is
             * unchanged and catches escapes invisible to regional probes. */
            using SubdivOwner = std::unique_ptr<bke::subdiv::Subdiv,
                                               decltype(&bke::subdiv::free)>;
            SubdivOwner retained(nullptr,bke::subdiv::free);
            const char *retain_env = BLI_getenv("BLENDER_MULTIRES_LAYER_RETAINED_ASSETS_PERF06");
            const bool regional_requested = !combined_seam && retain_env &&
                                            std::strcmp(retain_env, "1") == 0;
            Plan regional_plan{uint64_t(n)};
            std::vector<Slot> regional_ids;
            uint64_t regional_probes = 0, full_probes = 0, regional_raw = 0;
            bool perturbation_checked = false;
            /* Analytic witness only: evaluate using the same native raw
             * displacement address/averaging functions and seam plan.
             * The measured numeric matrix remains the proposal authority. */
            const auto analytic_query = [&](int writer_grid,int writer_sample,int axis,
                                            std::vector<Position> &result) -> bool {
              auto *subdiv=candidate_view->subdiv;
              if (!subdiv) return false;
              const auto faces=mesh.faces();
              const Span<int> offsets=bke::subdiv::face_ptex_offset_get(subdiv);
              result.clear();
              result.reserve(regional_ids.size());
              return regional_plan.replay([&](Slot slot,Position &out) {
                int ptex;
                float u,v;
                if (!multires_perf06_raw_coordinates(ccg,faces,offsets,slot,ptex,u,v)) return false;
                float3 response;
                if (!bke::subdiv::displacement_raw_layer_response_stable01(
                    *subdiv,directory.data(),ptex,u,v,writer_grid,writer_sample,axis,response))
                  return false;
                out={response.x,response.y,response.z};
                return true;
              },[&](const auto &values) {
                for (Slot slot : regional_ids) result.push_back(values.at(slot));
                return result.size()==regional_ids.size();
              });
            };
            const auto regional_query = [&](std::vector<Position> &result) -> bool {
              if (!retained) return false;
              using namespace bke::subdiv;
              Settings settings;
              BKE_multires_subdiv_settings_init(&settings,&candidate_mmd);
              SubdivOwner owner(new_from_retained_cpu_topology_s02(*retained,settings,mesh),
                                bke::subdiv::free);
              if (!owner) return false;
              displacement_attach_from_multires(owner.get(),&mesh,&candidate_mmd,
                                                 float4x4::identity());
              if (!owner->displacement_evaluator ||
                  !eval_begin_from_mesh(owner.get(),&mesh,SUBDIV_EVALUATOR_TYPE_CPU) ||
                  !uses_retained_cpu_assets_perf06(*owner,*retained)) return false;
              const auto faces = mesh.faces();
              const Span<int> offsets = face_ptex_offset_get(owner.get());
              result.clear();
              result.reserve(regional_ids.size());
              return regional_plan.replay([&](Slot slot,Position &out) {
                int ptex;
                float u,v;
                if (!multires_perf06_raw_coordinates(ccg,faces,offsets,slot,ptex,u,v)) return false;
                const float3 p = eval_final_point(owner.get(),ptex,u,v);
                out = {p.x,p.y,p.z};
                return true;
              },[&](const auto &values) {
                for (Slot slot : regional_ids) result.push_back(values.at(slot));
                return result.size() == regional_ids.size();
              });
            };
            const auto prepare_regional = [&]() -> bool {
              if (!regional_requested || !candidate_view->subdiv ||
                  affected.empty() || affected.size() > 4096) return false;
              regional_ids.assign(affected.begin(),affected.end());
              std::sort(regional_ids.begin(),regional_ids.end());
              for (Slot slot : regional_ids) {
                if (!regional_plan.target(slot)) return false;
              }
              for (int stage = 5; stage >= 0; --stage) {
                if (!regional_plan.reverse_stage_local(stage,lookup)) return false;
              }
              regional_raw = regional_plan.raw_slots();
              if (regional_raw > 16384) return false;
              retained.reset(bke::subdiv::retain_cpu_topology_s02(*candidate_view->subdiv));
              std::vector<Position> baseline;
              if (!regional_query(baseline)) return false;
              for (size_t j = 0; j < regional_ids.size(); ++j) {
                if (!finite_exact(baseline[j],candidate_view->positions[int64_t(regional_ids[j])]))
                  return false;
              }
              return true;
            };
            bool regional_enabled = false;
            try {
              regional_enabled = prepare_regional();
            }
            catch (const std::bad_alloc &) {
              regional_enabled = false;
            }
            if (!regional_enabled) retained.reset();
            std::printf("[STABLE01_S02_REGIONAL_BASELINE] result=%s targets=%llu raw=%llu authority=0\n",
                        regional_enabled ? "EXACT" : regional_requested ? "FALLBACK" : "DISABLED",
                        static_cast<unsigned long long>(regional_ids.size()),
                        static_cast<unsigned long long>(regional_raw));
            BLI_SCOPED_DEFER([&]() {
              full_probes_total+=full_probes;
              regional_probes_total+=regional_probes;
              std::printf("[STABLE01_S02_REGIONAL_WORK] regional_probes=%llu full_probes=%llu "
                          "master_stores=0 authority=0\n",
                          static_cast<unsigned long long>(regional_probes),
                          static_cast<unsigned long long>(full_probes));
            });
            const auto assess = [&](int64_t slot, const float3 &next,
                                    uint64_t &improved,uint64_t &rejected) {
              const bool allowed = affected.count(Slot(slot)) && admitted(Slot(slot));
              const auto progress = residual_progress(ccg.positions[slot],
                  candidate_view->positions[slot],next,allowed);
              improved += progress == ResidualProgress::Improved;
              const int g=int(slot/area),i=int(slot%area);
              const float mask=ccg.masks.is_empty()?0.0f:ccg.masks[slot];
              const bool hidden=!ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
              const bool protected_ok=!(hidden || mask==1.0f) ||
                  (finite_exact(old_positions[slot],ccg.positions[slot]) &&
                   finite_exact(old_positions[slot],next));
              rejected += progress == ResidualProgress::Rejected || !protected_ok;
            };
            const auto retain_group = [&]() -> const char * {
              if (count>trial_replay.size()-trial_replay_count) return "REPLAY_BUDGET";
              if (!accepted_groups) {
                first_group_count=count;
                first_group_impact=affected;
              }
              trial_replay_impact.insert(affected.begin(),affected.end());
              for (size_t j=0;j<count;++j) {
                const Write &w=writes[j];
                trial_replay[trial_replay_count+j]={w.slot,w.dirty_i,w.sample,w.original,
                                                float3(pages[w.dirty_i][w.sample])};
              }
              trial_replay_count+=count;
              ++accepted_groups;
              return "ACCEPTED_PRIVATE_ROLLBACK";
            };
            const char *sparse_env=BLI_getenv("BLENDER_MULTIRES_LAYER_SPARSE_RC2C");
            const bool sparse_requested=sparse_env && std::strcmp(sparse_env,"1")==0;
            solver::SparseFactor sparse_factor;
            const auto propose=[&](const solver::System &sys,const solver::Constraints &fixed,
                                    solver::Step &step) {
              if (sparse_requested) {
                bool reused=false,ok=false;
                try {
                  ok=sparse_factor.solve_proposal(sys,fixed,step,reused);
                }
                catch (const std::bad_alloc &) {
                  ok=false;
                }
                std::printf("[STABLE01_RC2C_SPARSE] result=%s rows=%llu columns=%llu "
                            "nonzeros=%llu reused=%d authority=0 master_stores=0\n",
                            ok?"PROPOSED":"FALLBACK",
                            static_cast<unsigned long long>(sys.rows),
                            static_cast<unsigned long long>(sys.columns),
                            static_cast<unsigned long long>(sparse_factor.nonzeros()),
                            int(reused));
                if (ok) return true;
              }
              return solver::solve_constrained(sys,fixed,step);
            };
            /* Optional analytic-first proposal: derive fixed-output rows
             * from the same raw analytic response, then try one rounded
             * step against the independent full oracle. No finite differences
             * are needed on success; a numerical refusal falls back to the
             * existing measured system. Never authorize publication here. */
            const char *analytic_first_env =
                BLI_getenv("BLENDER_MULTIRES_LAYER_ANALYTIC_FIRST_STABLE01");
            if (regional_enabled && analytic_first_env &&
                std::strcmp(analytic_first_env,"1")==0) {
              std::array<float,solver::max_columns> proposed_values{};
              const auto make_analytic_proposal = [&]() -> bool {
                solver::System proposal=system;
                solver::Constraints fixed;
                fixed.columns=system.columns;
                std::vector<std::array<solver::Step,3>> response(regional_ids.size());
                for (size_t col=0;col<system.columns;++col) {
                  const Write &w=writes[col/3];
                  const int axis=int(col%3);
                  const double saved=double(w.original[axis]);
                  const double h=std::max(1.0e-5,std::abs(saved)*1.0e-4);
                  const double probe=saved+h;
                  if (!std::isfinite(probe) ||
                      std::abs(probe)>std::numeric_limits<float>::max()) return false;
                  const double actual=double(float(probe))-saved;
                  if (!std::isfinite(actual) || actual==0.0) return false;
                  proposal.limits[col]=4.0*std::abs(actual);
                  std::vector<Position> values;
                  if (!analytic_query(grids[w.dirty_i],w.sample,axis,values) ||
                      values.size()!=regional_ids.size()) return false;
                  for (size_t j=0;j<values.size();++j) {
                    for (int a=0;a<3;++a) {
                      if (!std::isfinite(values[j][a])) return false;
                      response[j][a][col]=double(values[j][a]);
                    }
                  }
                }
                size_t fixed_count=0;
                for (size_t j=0;j<regional_ids.size();++j) {
                  const Slot slot=regional_ids[j];
                  if (admitted(slot) &&
                      !finite_exact(ccg.positions[int64_t(slot)],
                                    candidate_view->positions[int64_t(slot)])) continue;
                  bool nonzero=false;
                  for (const auto &row : response[j]) {
                    for (size_t col=0;col<system.columns;++col) nonzero |= row[col]!=0.0;
                  }
                  if (!nonzero) continue;
                  if (++fixed_count>max_fixed) return false;
                  for (const auto &row : response[j]) {
                    if (!fixed.add(row)) return false;
                  }
                }
                for (size_t t=0;t<targets.size();++t) {
                  const auto it=std::lower_bound(regional_ids.begin(),regional_ids.end(),targets[t]);
                  if (it==regional_ids.end() || *it!=targets[t]) return false;
                  for (int a=0;a<3;++a)
                    proposal.jacobian[t*3+a]=response[size_t(it-regional_ids.begin())][a];
                }
                solver::Step step{},rounded{};
                if (!propose(proposal,fixed,step)) return false;
                bool changed=false;
                for (size_t col=0;col<system.columns;++col) {
                  const Write &w=writes[col/3];
                  const float saved=w.original[int(col%3)];
                  const double value=double(saved)+step[col];
                  if (!std::isfinite(value) ||
                      std::abs(value)>std::numeric_limits<float>::max()) return false;
                  proposed_values[col]=step[col]==0.0?saved:float(value);
                  rounded[col]=double(proposed_values[col])-double(saved);
                  changed |= std::memcmp(&saved,&proposed_values[col],sizeof(float))!=0;
                }
                return changed && solver::predicted_error_squared(proposal,rounded) <
                                  solver::predicted_error_squared(proposal,solver::Step{});
              };
              bool proposal_ready=false;
              try {
                proposal_ready=make_analytic_proposal();
              }
              catch (const std::bad_alloc &) {
                proposal_ready=false;
              }
              if (proposal_ready) {
                for (size_t j=0;j<count;++j) {
                  if (!admitted(writes[j].slot) ||
                      !finite_exact(float3(pages[writes[j].dirty_i][writes[j].sample]),
                                    writes[j].original)) return "STALE_PAYLOAD";
                }
                BLI_SCOPED_DEFER([&]() {
                  for (size_t j=0;j<count;++j) {
                    const Write &w=writes[j];
                    copy_v3_v3(pages[w.dirty_i][w.sample],w.original);
                  }
                });
                for (size_t col=0;col<system.columns;++col) {
                  const Write &w=writes[col/3];
                  pages[w.dirty_i][w.sample][int(col%3)]=proposed_values[col];
                }
                /* RC2B shadow witness: compare the regional acceptance
                 * decision against the already mandatory full analytic trial.
                 * Do not turn observed closure into publication authority. */
                const char *certificate_env =
                    BLI_getenv("BLENDER_MULTIRES_LAYER_RC2_CERTIFICATE_SHADOW");
                const bool certificate = certificate_env &&
                    std::strcmp(certificate_env,"1")==0;
                std::vector<Position> regional_acceptance;
                bool regional_available=false, closure_exact=false;
                bool raw_complete=false;
                const auto observed_revisions=live_pbvh.channel_revisions();
                const auto observed_key=session.multires_owner.key();
                const uint64_t observed_epoch=session.multires_owner.epoch();
                const uint64_t observed_view=session.multires_owner.view();
                const bool owner_at_start=session.subdiv_ccg==&ccg && session.multires_ccg_view_valid() &&
                    observed_key.valid() && observed_epoch && observed_view;
                const auto *observed_directory=directory.data();
                const auto *observed_positions=ccg.positions.data();
                uint64_t raw_scanned=0, raw_hits=0, raw_escapes=0;
                uint32_t seen_writers=0;
                const uint32_t expected_writers=(uint32_t(1)<<count)-1;
                if (certificate) {
                  try {
                    std::unordered_set<Slot> local_closure,global_closure;
                    const bool seeded=close_raw(writer_seed,local_closure,&global_closure);
                    /* Independent address census over the bounded reference
                     * fixture. The conservative raw seed may overestimate,
                     * but must contain every structurally observed read. */
                    if (seeded && candidate_view->subdiv && n<=262144) {
                      const auto faces=mesh.faces();
                      const Span<int> offsets=bke::subdiv::face_ptex_offset_get(candidate_view->subdiv);
                      raw_complete=true;
                      for (int64_t slot=0;slot<n;++slot) {
                        int ptex; float u,v; uint32_t hit=0;
                        if (!multires_perf06_raw_coordinates(ccg,faces,offsets,Slot(slot),ptex,u,v) ||
                            !bke::subdiv::displacement_raw_writer_reads_rc2(
                                *candidate_view->subdiv,directory.data(),ptex,u,v,
                                Span<uint64_t>(writer_seed.data(),writer_seed.size()),hit)) {
                          raw_complete=false;
                          break;
                        }
                        ++raw_scanned;
                        seen_writers|=hit;
                        raw_hits+=hit!=0;
                        raw_escapes+=hit && !global_closure.count(Slot(slot));
                      }
                    }
                    closure_exact=seeded && local_closure==affected &&
                        Plan::forward_closure_global(uint64_t(n),global_closure,
                            [&](int stage,const auto &add) {
                              return multires_perf06_enumerate_seam_stage(ccg,mesh.faces(),stage,add);
                            }) && global_closure==affected;
                    regional_available=regional_ids.size()==affected.size() &&
                        regional_query(regional_acceptance) &&
                        regional_acceptance.size()==regional_ids.size();
                  }
                  catch (const std::bad_alloc &) {
                    regional_available=false;
                    closure_exact=false;
                    raw_complete=false;
                  }
                  std::printf("[STABLE01_RC2C_RAW_COVERAGE] result=%s scanned=%llu extent=%llu "
                              "hits=%llu escapes=%llu writer_mask=%u expected_mask=%u authority=0 master_stores=0\n",
                              !raw_complete?"REFUSED":(raw_escapes || seen_writers!=expected_writers)?"MISMATCH":"COVERED",
                              static_cast<unsigned long long>(raw_scanned),
                              static_cast<unsigned long long>(n),
                              static_cast<unsigned long long>(raw_hits),
                              static_cast<unsigned long long>(raw_escapes),
                              unsigned(seen_writers),unsigned(expected_writers));
                }
                ++full_trials_total;
                auto trial=rebuild();
                if (!trial || trial->positions.size()!=n) {
                  std::printf("[STABLE01_S02_ANALYTIC_FIRST] result=REBUILD_FAILED skipped_probes=0 authority=0 master_stores=0\n");
                  return "TRIAL_FAILED";
                }
                uint64_t improved=0,rejected=0;
                for (int64_t slot=0;slot<n;++slot) assess(slot,trial->positions[slot],improved,rejected);
                if (certificate) {
                  uint64_t inside_mismatch=0,outside_changed=0,local_improved=0,local_rejected=0;
                  if (regional_available) {
                    for (size_t j=0;j<regional_ids.size();++j) {
                      const Slot slot=regional_ids[j];
                      const auto &p=regional_acceptance[j];
                      const float3 value(p[0],p[1],p[2]);
                      inside_mismatch += !affected.count(slot) ||
                          !finite_exact(value,trial->positions[int64_t(slot)]);
                      assess(int64_t(slot),value,local_improved,local_rejected);
                    }
                    for (int64_t slot=0;slot<n;++slot) {
                      if (!affected.count(Slot(slot))) {
                        outside_changed += !finite_exact(candidate_view->positions[slot],
                                                         trial->positions[slot]);
                      }
                    }
                  }
                  /* Compare actual live owner/view and PBVH channel clocks
                   * at the serialized private boundary. This observation is
                   * not a lifetime reservation or a master generation lease. */
                  const auto &now=live_pbvh.channel_revisions();
                  bool scope_matches=owner_at_start && session.subdiv_ccg==&ccg &&
                      session.multires_ccg_view_valid() &&
                      session.multires_owner.key()==observed_key &&
                      session.multires_owner.epoch()==observed_epoch &&
                      session.multires_owner.view()==observed_view &&
                      !observed_revisions.exhausted && !now.exhausted &&
                      changes.channel_revisions.channel==observed_revisions.channel &&
                      now.channel==observed_revisions.channel && !changes.channel_revisions.exhausted &&
                      observed_directory==directory.data() && observed_positions==ccg.positions.data() &&
                      ccg.positions.size()==n && ccg.grid_area==area && ccg.level==mmd.totlvl;
                  for (size_t j=0;j<count;++j) {
                    const Write &w=writes[j];
                    scope_matches &= admitted(w.slot) && directory[grids[w.dirty_i]].disps==pages[w.dirty_i];
                    for (int axis=0;axis<3;++axis) {
                      const float expected=proposed_values[j*3+axis];
                      scope_matches &= std::memcmp(&pages[w.dirty_i][w.sample][axis],&expected,sizeof(float))==0;
                    }
                  }
                  std::printf("[STABLE01_RC2C_SCOPE] result=%s revisions_exhausted=%d "
                              "owner=%llu view=%llu writes=%llu authority=0 master_stores=0\n",
                              scope_matches?"LOCAL_MATCH":"REFUSED",
                              int(observed_revisions.exhausted),
                              static_cast<unsigned long long>(observed_epoch),
                              static_cast<unsigned long long>(observed_view),
                              static_cast<unsigned long long>(count));
                  const bool exact=regional_available && closure_exact && !inside_mismatch && !outside_changed &&
                      local_improved==improved && local_rejected==rejected;
                  const bool joint_exact=exact && raw_complete && !raw_escapes &&
                      seen_writers==expected_writers && scope_matches;
                  std::printf("[STABLE01_RC2B_ACCEPTANCE_SHADOW] result=%s slots=%llu "
                              "closure_exact=%d joint_exact=%d inside_mismatch=%llu outside_changed=%llu local_improved=%llu "
                              "local_rejected=%llu full_improved=%llu full_rejected=%llu "
                              "authority=0 master_stores=0\n",
                              !regional_available?"REFUSED":exact?"EXACT":"MISMATCH",
                              static_cast<unsigned long long>(regional_ids.size()),
                              int(closure_exact),int(joint_exact),
                              static_cast<unsigned long long>(inside_mismatch),
                              static_cast<unsigned long long>(outside_changed),
                              static_cast<unsigned long long>(local_improved),
                              static_cast<unsigned long long>(local_rejected),
                              static_cast<unsigned long long>(improved),
                              static_cast<unsigned long long>(rejected));
                }
                std::printf("[STABLE01_S02_SEAM_TRIAL] writes=%llu targets=%llu probes=0 "
                            "attempt=0 improved=%llu rejected=%llu model=ANALYTIC master_stores=0 authority=0\n",
                            static_cast<unsigned long long>(count),
                            static_cast<unsigned long long>(targets.size()),
                            static_cast<unsigned long long>(improved),
                            static_cast<unsigned long long>(rejected));
                if (improved && !rejected) {
                  const char *result=retain_group();
                  const bool accepted=std::strcmp(result,"ACCEPTED_PRIVATE_ROLLBACK")==0;
                  std::printf("[STABLE01_S02_ANALYTIC_FIRST] result=%s skipped_probes=%llu authority=0 master_stores=0\n",
                              accepted?"ACCEPTED":"REFUSED",
                              static_cast<unsigned long long>(accepted?system.columns:0));
                  return result;
                }
                std::printf("[STABLE01_S02_ANALYTIC_FIRST] result=REJECTED skipped_probes=0 authority=0 master_stores=0\n");
              }
              else {
                std::printf("[STABLE01_S02_ANALYTIC_FIRST] result=NO_PROPOSAL skipped_probes=0 authority=0 master_stores=0\n");
              }
            }
            for (size_t col = 0; col < system.columns; ++col) {
              const Write &w = writes[col/3];
              const int axis = int(col%3);
              std::vector<Position> analytic_values;
              bool analytic_ok=false;
              if (regional_enabled) {
                try {
                  analytic_ok=analytic_query(grids[w.dirty_i],w.sample,axis,analytic_values);
                }
                catch (const std::bad_alloc &) {
                  analytic_ok=false;
                }
              }
              float &value = pages[w.dirty_i][w.sample][axis];
              const float saved = value;
              const double h = std::max(1.0e-5,std::abs(double(saved))*1.0e-4);
              const double proposed = double(saved)+h;
              if (!std::isfinite(proposed) ||
                  std::abs(proposed) > std::numeric_limits<float>::max()) return "PROBE_RANGE";
              value = float(proposed);
              BLI_SCOPED_DEFER([&]() { value = saved; });
              const double actual = double(value)-double(saved);
              if (!std::isfinite(actual) || actual == 0.0) return "PROBE_RANGE";
              system.limits[col] = 4.0*std::abs(actual);
              std::vector<Position> regional_values;
              bool used_regional = false;
              if (regional_enabled) {
                try {
                  used_regional = regional_query(regional_values);
                }
                catch (const std::bad_alloc &) {
                  used_regional = false;
                }
                if (!used_regional) {
                  regional_enabled = false;
                  retained.reset();
                }
              }
              std::unique_ptr<SubdivCCG> probe;
              if (used_regional && !perturbation_checked) {
                /* Baseline parity alone does not establish a correct
                 * displacement response. Cross-check the first nonzero
                 * perturbation, including its whole-surface footprint. */
                ++full_probes;
                probe = rebuild();
                if (!probe || probe->positions.size() != n) return "PROBE_FAILED";
                bool parity = true;
                for (size_t j=0;j<regional_ids.size();++j) {
                  parity &= finite_exact(regional_values[j],
                                         probe->positions[int64_t(regional_ids[j])]);
                }
                for (int64_t slot=0;slot<n;++slot) {
                  if (!affected.count(Slot(slot)) &&
                      !finite_exact(candidate_view->positions[slot],probe->positions[slot]))
                    return "IMPACT_ESCAPE";
                }
                perturbation_checked = true;
                std::printf("[STABLE01_S02_REGIONAL_PERTURBATION] result=%s authority=0\n",
                            parity ? "EXACT" : "FALLBACK");
                if (!parity) {
                  used_regional = false;
                  regional_enabled = false;
                  retained.reset();
                }
              }
              if (used_regional) ++regional_probes;
              else if (!probe) {
                ++full_probes;
                probe = rebuild();
                if (!probe || probe->positions.size() != n) return "PROBE_FAILED";
              }
              if (combined_seam && probe) {
                probed_writers.insert(w.slot);
                for (size_t j = 0; j < seam_targets.size(); ++j) {
                  const int64_t slot = int64_t(seam_targets[j]);
                  if (!finite_exact(candidate_view->positions[slot], probe->positions[slot])) {
                    responding_writers[j].insert(w.slot);
                  }
                }
              }
              if (analytic_ok) {
                solver::ResponseError error;
                for (size_t j=0;j<regional_ids.size();++j) {
                  const int64_t slot=int64_t(regional_ids[j]);
                  for (int a=0;a<3;++a) {
                    const float after=used_regional?regional_values[j][a]:probe->positions[slot][a];
                    error.add(analytic_values[j][a],
                              (double(after)-double(candidate_view->positions[slot][a]))/actual);
                  }
                }
                if (error.valid) {
                  bool complete=true;
                  for (size_t t=0;t<targets.size();++t) {
                    const auto it=std::lower_bound(regional_ids.begin(),regional_ids.end(),targets[t]);
                    if (it==regional_ids.end() || *it!=targets[t]) {
                      complete=false;
                      break;
                    }
                    const auto &response=analytic_values[size_t(it-regional_ids.begin())];
                    for (int a=0;a<3;++a) analytic_system.jacobian[t*3+a][col]=response[a];
                  }
                  analytic_columns+=complete;
                }
                std::printf("[STABLE01_S02_ANALYTIC_RESPONSE] result=%s col=%llu samples=%llu "
                            "max_abs=%.12g squared_error=%.12g numeric_squared=%.12g authority=0\n",
                            error.valid?"OBSERVED":"NONFINITE",
                            static_cast<unsigned long long>(col),
                            static_cast<unsigned long long>(error.samples),
                            error.max_abs,error.sum_squared,error.numeric_squared);
              }
              else if (regional_requested) {
                std::printf("[STABLE01_S02_ANALYTIC_RESPONSE] result=REFUSED col=%llu authority=0\n",
                            static_cast<unsigned long long>(col));
              }
              const auto accumulate = [&](Slot slot,const auto &after_pos) -> bool {
                const float3 &before_pos = candidate_view->positions[int64_t(slot)];
                for (int a = 0; a < 3; ++a) {
                  if (!std::isfinite(after_pos[a])) return false;
                }
                if (finite_exact(before_pos,after_pos)) return true;
                if (!affected.count(slot)) return false;
                if (admitted(slot) && !finite_exact(ccg.positions[int64_t(slot)],before_pos)) return true;
                auto it = fixed_response.find(slot);
                if (it == fixed_response.end()) {
                  if (fixed_response.size() == max_fixed) return false;
                  it = fixed_response.emplace(slot,std::array<solver::Step,3>{}).first;
                }
                for (int a = 0; a < 3; ++a) {
                  it->second[a][col] = (double(after_pos[a])-double(before_pos[a])) / actual;
                }
                return true;
              };
              if (used_regional) {
                for (size_t j = 0; j < regional_ids.size(); ++j) {
                  if (!accumulate(regional_ids[j],regional_values[j])) return "REGIONAL_RESPONSE_REFUSED";
                }
              }
              else {
                for (int64_t slot = 0; slot < n; ++slot) {
                  if (!accumulate(Slot(slot),probe->positions[slot])) return "FULL_RESPONSE_REFUSED";
                }
              }
              for (size_t t = 0; t < targets.size(); ++t) {
                const Slot slot = targets[t];
                size_t index = 0;
                if (used_regional) {
                  const auto it = std::lower_bound(regional_ids.begin(),regional_ids.end(),slot);
                  if (it == regional_ids.end() || *it != slot) return "REGIONAL_TARGET_MISSING";
                  index = size_t(it-regional_ids.begin());
                }
                for (int a = 0; a < 3; ++a) {
                  const float value_after = used_regional ? regional_values[index][a] :
                                                            probe->positions[int64_t(slot)][a];
                  system.jacobian[t*3+a][col] =
                      (double(value_after)-double(candidate_view->positions[int64_t(slot)][a])) / actual;
                }
              }
            }
            const char *trial_prefilter_env =
                BLI_getenv("BLENDER_MULTIRES_LAYER_REGIONAL_TRIAL_PREFILTER_STABLE01");
            bool trial_prefilter_enabled = regional_enabled && perturbation_checked &&
                trial_prefilter_env && std::strcmp(trial_prefilter_env,"1") == 0;
            bool trial_prefilter_verified = false;
            if (!trial_prefilter_enabled) retained.reset();
            solver::Constraints constraints;
            constraints.columns = system.columns;
            std::vector<Slot> fixed_ids;
            for (const auto &entry : fixed_response) fixed_ids.push_back(entry.first);
            std::sort(fixed_ids.begin(),fixed_ids.end());
            for (Slot slot : fixed_ids) {
              for (const auto &row : fixed_response.at(slot)) {
                if (!constraints.add(row)) return "CONSTRAINT_INVALID";
              }
            }
            std::printf("[STABLE01_S02_SEAM_CONSTRAINT] fixed=%llu rank=%llu columns=%llu authority=0\n",
                        static_cast<unsigned long long>(fixed_ids.size()),
                        static_cast<unsigned long long>(constraints.rank),
                        static_cast<unsigned long long>(system.columns));
            solver::Step numeric_step{},analytic_step{};
            const bool numeric_valid=propose(system,constraints,numeric_step);
            analytic_system.limits=system.limits;
            const bool analytic_valid=analytic_columns==system.columns && perturbation_checked &&
                propose(analytic_system,constraints,analytic_step);
            if (!numeric_valid && !analytic_valid) return "DEGENERATE";
            const double numeric_score=numeric_valid?solver::predicted_error_squared(system,numeric_step):
                std::numeric_limits<double>::infinity();
            const double analytic_score=analytic_valid?solver::predicted_error_squared(system,analytic_step):
                std::numeric_limits<double>::infinity();
            const bool analytic_first=analytic_valid && (!numeric_valid || analytic_score<numeric_score);
            std::printf("[STABLE01_S02_ADAPTIVE_MODEL] numeric=%d analytic=%d first=%s "
                        "numeric_score=%.12g analytic_score=%.12g authority=0\n",
                        int(numeric_valid),int(analytic_valid),analytic_first?"ANALYTIC":"NUMERIC",
                        numeric_score,analytic_score);
            BLI_SCOPED_DEFER([&]() {
              for (size_t j = 0; j < count; ++j) {
                const Write &w = writes[j];
                copy_v3_v3(pages[w.dirty_i][w.sample],w.original);
              }
            });
            /* The borrowed displacement binding reads these detached pages. Establish
             * local parity with the full baseline before testing any rounded proposal. */
            Plan quantized_plan{uint64_t(n)};
            std::vector<Slot> quantized_targets;
            struct RawPoint {
              int ptex;
              float u, v;
            };
            std::unordered_map<Slot, RawPoint> quantized_inputs;
            auto *quantized_subdiv = combined_seam ? candidate_view->subdiv : nullptr;
            const auto replay_quantized = [&](const auto &consume) {
              return quantized_plan.replay(
                  [&](Slot slot, Position &result) {
                    const RawPoint &raw = quantized_inputs.at(slot);
                    const float3 p = bke::subdiv::eval_final_point(
                        quantized_subdiv, raw.ptex, raw.u, raw.v);
                    result = {p.x, p.y, p.z};
                    return true;
                  },
                  [&](const auto &values) {
                    return std::all_of(quantized_targets.begin(), quantized_targets.end(),
                                       [&](Slot slot) { return consume(slot, values.at(slot)); });
                  });
            };
            const auto prepare_quantized = [&]() {
              if (!quantized_subdiv) return false;
              for (size_t j = 0; j < seam_targets.size(); ++j) {
                if (!read_sets[j].complete || !admitted(seam_targets[j])) continue;
                const bool affected_target = std::any_of(
                    writer_seed.begin(), writer_seed.end(),
                    [&](Slot writer) { return read_sets[j].slots.count(writer) != 0; });
                if (!affected_target) continue;
                if (!quantized_plan.target(seam_targets[j])) return false;
                quantized_targets.push_back(seam_targets[j]);
              }
              if (quantized_targets.empty()) return false;
              for (int stage = 5; stage >= 0; --stage) {
                if (!quantized_plan.reverse_stage_local(stage, lookup)) return false;
              }
              std::vector<Slot> inputs;
              if (!quantized_plan.raw_members(inputs) || inputs.size() > 128) return false;
              const Span<int> offsets = bke::subdiv::face_ptex_offset_get(quantized_subdiv);
              for (Slot slot : inputs) {
                RawPoint raw;
                if (!multires_perf06_raw_coordinates(
                        ccg, mesh.faces(), offsets, slot, raw.ptex, raw.u, raw.v))
                {
                  return false;
                }
                quantized_inputs.emplace(slot, raw);
              }
              return replay_quantized([&](Slot slot, const Position &position) {
                return finite_exact(candidate_view->positions[slot], position);
              });
            };
            const bool quantized_ready = prepare_quantized();
            quantized_groups += quantized_ready;
            int quantized_group_checks = 0;
            constexpr int max_quantized_group_checks = 4;
            constexpr size_t max_extended_group_visits = 8192;
            size_t group_extended_visits = 0;
            const auto install_payload = [&](const solver::QuantizedPayload &values) {
              for (size_t col = 0; col < system.columns; ++col) {
                const Write &w = writes[col / 3];
                pages[w.dirty_i][w.sample][col % 3] = values[col];
              }
            };
            const auto try_quantized = [&](const solver::QuantizedPayload &center) {
              if (!quantized_ready || quantized_group_checks >= max_quantized_group_checks) {
                return false;
              }
              bool extended_phase = false;
              const auto accept_quantized = [&](const solver::QuantizedPayload &values) {
                    if (quantized_group_checks >= max_quantized_group_checks) return false;
                    for (size_t col = 0; col < system.columns; ++col) {
                      const Write &w = writes[col / 3];
                      const double delta = double(values[col]) - w.original[col % 3];
                      if (!std::isfinite(values[col]) || std::abs(delta) > system.limits[col]) {
                        return false;
                      }
                    }
                    install_payload(values);
                    ++quantized_replays;
                    quantized_extended_replays += extended_phase;
                    if (!replay_quantized([&](Slot slot, const Position &position) {
                          return finite_exact(ccg.positions[slot], position);
                        }))
                    {
                      return false;
                    }
                    ++quantized_group_checks;
                    ++quantized_full_checks;
                    ++full_trials_total;
                    auto verified = rebuild();
                    if (!verified || verified->positions.size() != n) return false;
                    for (Slot slot : quantized_targets) {
                      if (!finite_exact(ccg.positions[slot], verified->positions[slot])) return false;
                    }
                    uint64_t improved = 0, rejected = 0;
                    for (int64_t slot = 0; slot < n; ++slot) {
                      assess(slot, verified->positions[slot], improved, rejected);
                    }
                    return improved && !rejected;
                  };
              bool found = solver::visit_quantized_neighbors(
                  center, system.columns, accept_quantized);
              if (!found && quantized_group_checks < max_quantized_group_checks &&
                  group_extended_visits < max_extended_group_visits)
              {
                extended_phase = true;
                found = solver::visit_quantized_extended_neighbors(
                    center, system.columns, max_extended_group_visits - group_extended_visits,
                    [&](const solver::QuantizedPayload &values) {
                      ++group_extended_visits;
                      ++quantized_extended_visits;
                      return accept_quantized(values);
                    });
                quantized_extended_hits += found;
              }
              if (found) {
                ++quantized_hits;
                return true;
              }
              install_payload(center);
              return false;
            };
            /* Reuse the same measured Jacobian for a bounded line search.
             * Every representable trial is independently reconstructed. */
            bool any_representable=false;
            for (int model=0;model<2;++model) {
              const bool use_analytic=model==0?analytic_first:!analytic_first;
              if (use_analytic?!analytic_valid:!numeric_valid) continue;
              if (model==1 && numeric_valid && analytic_valid && numeric_step==analytic_step) continue;
              const auto &step=use_analytic?analytic_step:numeric_step;
            for (int attempt=0;attempt<3;++attempt) {
              const double factor = std::ldexp(1.0,-attempt);
              bool changed = false;
              solver::QuantizedPayload rounded{};
              for (size_t col=0;col<system.columns;++col) {
                const Write &w = writes[col/3];
                const int axis = int(col%3);
                const double delta = step[col]*factor;
                const double proposed = double(w.original[axis])+delta;
                if (!admitted(w.slot) || !std::isfinite(proposed) ||
                    std::abs(proposed)>std::numeric_limits<float>::max()) return "TRIAL_RANGE";
                const float next = delta == 0.0 ? w.original[axis] : float(proposed);
                changed |= std::memcmp(&next,&w.original[axis],sizeof(float)) != 0;
                pages[w.dirty_i][w.sample][axis] = next;
                rounded[col] = next;
              }
              if (try_quantized(rounded)) return retain_group();
              if (!changed) break;
              any_representable=true;
              /* Regional replay is a rejection-only prefilter, never a
               * certificate of external invariance or publication authority.
               * Every potentially accepted trial still uses the full oracle. */
              std::vector<Position> regional_trial;
              bool trial_local = false;
              uint64_t local_improved=0,local_rejected=0;
              if (trial_prefilter_enabled) {
                try {
                  trial_local=regional_query(regional_trial);
                }
                catch (const std::bad_alloc &) {
                  trial_local=false;
                }
                if (!trial_local || regional_trial.size()!=regional_ids.size()) {
                  trial_local=false;
                  trial_prefilter_enabled=false;
                  retained.reset();
                  std::printf("[STABLE01_S02_REGIONAL_TRIAL] result=FALLBACK authority=0 master_stores=0\n");
                }
              }
              if (trial_local) {
                for (size_t j=0;j<regional_ids.size();++j) {
                  const auto &p=regional_trial[j];
                  assess(int64_t(regional_ids[j]),float3(p[0],p[1],p[2]),
                         local_improved,local_rejected);
                }
                if (trial_prefilter_verified && (local_rejected || !local_improved)) {
                  std::printf("[STABLE01_S02_REGIONAL_TRIAL] result=REJECT_ONLY improved=%llu rejected=%llu authority=0 master_stores=0\n",
                              static_cast<unsigned long long>(local_improved),
                              static_cast<unsigned long long>(local_rejected));
                  continue;
                }
              }
              ++full_trials_total;
              auto trial = rebuild();
              if (!trial || trial->positions.size()!=n) return "TRIAL_FAILED";
              uint64_t improved=0,rejected=0;
              for (int64_t slot=0;slot<n;++slot) {
                assess(slot,trial->positions[slot],improved,rejected);
              }
              if (trial_local) {
                bool exact=true;
                for (size_t j=0;j<regional_ids.size();++j) {
                  exact &= finite_exact(regional_trial[j],trial->positions[int64_t(regional_ids[j])]);
                }
                for (int64_t slot=0;slot<n;++slot) {
                  if (!affected.count(Slot(slot)) &&
                      !finite_exact(candidate_view->positions[slot],trial->positions[slot])) exact=false;
                }
                exact &= improved==local_improved && rejected==local_rejected;
                std::printf("[STABLE01_S02_REGIONAL_TRIAL] result=%s authority=0 master_stores=0\n",
                            exact?"FULL_MATCH":"FULL_MISMATCH");
                if (!exact) {
                  trial_prefilter_enabled=false;
                  trial_prefilter_verified=false;
                  retained.reset();
                }
                else trial_prefilter_verified=true;
              }
              std::printf("[STABLE01_S02_SEAM_TRIAL] writes=%llu targets=%llu probes=%llu "
                          "attempt=%d improved=%llu rejected=%llu model=%s master_stores=0 authority=0\n",
                          static_cast<unsigned long long>(count),
                          static_cast<unsigned long long>(targets.size()),
                          static_cast<unsigned long long>(system.columns),attempt,
                          static_cast<unsigned long long>(improved),
                          static_cast<unsigned long long>(rejected),use_analytic?"ANALYTIC":"NUMERIC");
              if (!improved || rejected) continue;
              return retain_group();
            }
            }
            return any_representable?"REJECTED_ROLLBACK":"QUANTIZED_ZERO";
          };
          /* Distinct writers need not have disjoint output effects.
           * Independently reconstruct the union from the original stage. */
          std::vector<float3> retained_targets;
          if (combined_seam) {
            for (Slot slot : seam_targets) retained_targets.push_back(candidate_view->positions[slot]);
          }
          const auto union_trial = [&](bool report = false, bool adding = false) -> const char * {
            if (!accepted_groups || (!report && !adding && accepted_groups < 2)) {
              return "SINGLE_OR_EMPTY";
            }
            using bke::multires_reconstruction_audit::finite_exact;
            using bke::multires_reconstruction_audit::residual_progress;
            using bke::multires_reconstruction_audit::ResidualProgress;
            for (size_t j=0;j<trial_replay_count;++j) {
              const auto &w=trial_replay[j];
              const int g=grids[w.dirty_i];
              if (!pages[w.dirty_i] || directory[g].disps!=pages[w.dirty_i] ||
                  directory[g].disps==layer.disps[g].disps ||
                  !selected(g,w.sample) ||
                  !finite_exact(float3(pages[w.dirty_i][w.sample]),w.original))
                return "STALE_PAYLOAD";
            }
            using SeamStages = std::array<Position, 7>;
            Plan trace_plan{uint64_t(n)};
            Array<SeamStages> baseline_trace;
            const auto trace = [&](const SubdivCCG &view, MutableSpan<SeamStages> stages) {
              if (!view.subdiv || stages.size() != int64_t(seam_targets.size())) return false;
              const Span<int> offsets = bke::subdiv::face_ptex_offset_get(view.subdiv);
              return trace_plan.replay_stages(
                  [&](Slot slot, Position &value) {
                    int ptex;
                    float u, v;
                    if (!multires_perf06_raw_coordinates(ccg, mesh.faces(), offsets, slot, ptex, u, v))
                    {
                      return false;
                    }
                    const float3 p = bke::subdiv::eval_final_point(view.subdiv, ptex, u, v);
                    value = {p.x, p.y, p.z};
                    return true;
                  },
                  [&](const auto &values) {
                    return std::all_of(seam_targets.begin(), seam_targets.end(), [&](Slot slot) {
                      return finite_exact(view.positions[int64_t(slot)], values.at(slot));
                    });
                  },
                  [&](int step, const auto &values) {
                    for (int64_t j : stages.index_range()) {
                      stages[j][step] = values.at(seam_targets[j]);
                    }
                  });
            };
            bool baseline_traced = false;
            if (report && boundary == seam_targets.size() && !seam_targets.empty()) {
              bool plan_ok = true;
              for (Slot slot : seam_targets) {
                plan_ok &= trace_plan.target(slot);
              }
              for (int stage = 5; plan_ok && stage >= 0; --stage) {
                plan_ok = trace_plan.reverse_stage_local(stage, lookup);
              }
              if (plan_ok) {
                baseline_trace.reinitialize(seam_targets.size());
                /* The evaluator borrows the private pages. Capture its raw values before
                 * installing trial payloads, while it still reads the baseline. */
                baseline_traced = trace(*candidate_view, baseline_trace.as_mutable_span());
              }
            }
            BLI_SCOPED_DEFER([&]() {
              for (size_t j=0;j<trial_replay_count;++j) {
                const auto &w=trial_replay[j];
                copy_v3_v3(pages[w.dirty_i][w.sample],w.original);
              }
            });
            for (size_t j=0;j<trial_replay_count;++j) {
              const auto &w=trial_replay[j];
              copy_v3_v3(pages[w.dirty_i][w.sample],w.proposed);
            }
            ++full_trials_total;
            auto union_view=rebuild();
            if (!union_view || union_view->positions.size()!=n) return "REBUILD_FAILED";
            const std::unordered_set<int> staged_grids(grids.begin(),grids.end());
            uint64_t improved=0,rejected=0;
            Metrics after_boundary, after_interior;
            uint64_t protected_changed = 0, unchanged_changed = 0, outside_changed = 0;
            for (int64_t slot=0;slot<n;++slot) {
              const int g=int(slot/area),i=int(slot%area);
              const float mask=ccg.masks.is_empty()?0.0f:ccg.masks[slot];
              const bool hidden=!ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
              const bool allowed=trial_replay_impact.count(Slot(slot)) &&
                  staged_grids.count(g) && selected(g,i) &&
                  bke::multires_seam_solver::writable(true,true,hidden,mask);
              const auto progress=residual_progress(ccg.positions[slot],
                  candidate_view->positions[slot],union_view->positions[slot],allowed);
              improved+=progress==ResidualProgress::Improved;
              const bool protected_ok=!(hidden || mask==1.0f) ||
                  (finite_exact(old_positions[slot],ccg.positions[slot]) &&
                   finite_exact(old_positions[slot],union_view->positions[slot]));
              rejected+=progress==ResidualProgress::Rejected || !protected_ok;
              if (report) {
                const bool edge = i % side == 0 || i % side == side - 1 ||
                                  i / side == 0 || i / side == side - 1;
                (edge ? after_boundary : after_interior).add(
                    ccg.positions[slot], union_view->positions[slot]);
                protected_changed += !protected_ok;
                unchanged_changed += finite_exact(old_positions[slot], ccg.positions[slot]) &&
                                     !finite_exact(old_positions[slot], union_view->positions[slot]);
                outside_changed += !allowed &&
                                   !finite_exact(candidate_view->positions[slot],
                                                 union_view->positions[slot]);
              }
            }
            if (report) {
              Array<SeamStages> trial_trace(baseline_trace.size());
              const bool traced = baseline_traced &&
                                  trace(*union_view, trial_trace.as_mutable_span());
              if (traced) {
                const auto print_bits = [](const Position &p) {
                  std::array<uint32_t, 3> bits;
                  std::memcpy(bits.data(), p.data(), sizeof(bits));
                  std::printf("%08x,%08x,%08x", unsigned(bits[0]), unsigned(bits[1]), unsigned(bits[2]));
                };
                for (int64_t j : baseline_trace.index_range()) {
                  const Slot slot = seam_targets[j];
                  const float3 &target = ccg.positions[int64_t(slot)];
                  std::printf("[STABLE01_RC2_SEAM_STAGE] grid=%d offset=%d target=",
                              int(slot / area),
                              int(slot % area));
                  print_bits({target.x, target.y, target.z});
                  const auto print_stages = [&](const char *name, const SeamStages &stages) {
                    std::printf(" %s=", name);
                    for (size_t step = 0; step < stages.size(); ++step) {
                      if (step) std::printf("/");
                      print_bits(stages[step]);
                    }
                  };
                  print_stages("baseline", baseline_trace[j]);
                  print_stages("trial", trial_trace[j]);
                  std::printf(" authority=0\n");
                }
              }
              const bool safe = improved && !rejected && !after_boundary.nonfinite &&
                                !after_interior.nonfinite && !after_interior.bit_changed &&
                                !protected_changed && !unchanged_changed && !outside_changed;
              /* Q05A: isolate the last float32 addition from the tangent payload
               * representation. This is a fixed-state raw-position witness,
               * not a proposed persistent layer format or a strength model.
               * Every admitted slot and every other output are checked by a
               * fresh full CCG. No target is written directly into that CCG. */
              using RawCorrection = bke::subdiv::MultiresRawPositionCorrection;
              std::vector<RawCorrection> raw_corrections;
              std::unordered_set<Slot> raw_allowed;
              uint64_t blocked = 0, unstable = 0, unreachable = 0;
              bool raw_conflict = false;
              const bool raw_scope = safe && traced && union_view->subdiv &&
                  n <= 131072 && full_sample_count <= 131072 &&
                  bke::multires_reconstruction_audit::rebuild_payload_fits(
                      uint64_t(n), uint64_t(full_sample_count), sizeof(float3), 16ULL * 1024 * 1024);
              if (raw_scope) {
                const Span<int> offsets = bke::subdiv::face_ptex_offset_get(union_view->subdiv);
                for (size_t j = 0; j < seam_targets.size(); ++j) {
                  const Slot slot = seam_targets[j];
                  const float3 &target = ccg.positions[int64_t(slot)];
                  const float3 &actual = union_view->positions[int64_t(slot)];
                  if (finite_exact(target, actual)) continue;
                  const auto &reads = read_sets[j];
                  if (!admitted(slot) || !reads.complete || reads.slots.empty() ||
                      !std::all_of(reads.slots.begin(), reads.slots.end(), admitted) ||
                      finite_exact(old_positions[int64_t(slot)], target))
                  {
                    ++blocked;
                    continue;
                  }
                  const auto &stages = trial_trace[j];
                  const float3 expected(stages[0][0], stages[0][1], stages[0][2]);
                  if (!finite_exact(actual, expected) ||
                      !std::all_of(stages.begin(), stages.end(), [&](const Position &p) {
                        return finite_exact(expected, p);
                      }))
                  {
                    ++unstable;
                    continue;
                  }
                  RawCorrection item{};
                  if (!multires_perf06_raw_coordinates(
                          ccg, mesh.faces(), offsets, slot, item.ptex, item.u, item.v))
                  {
                    ++unstable;
                    continue;
                  }
                  item.expected = expected;
                  item.delta = target - expected;
                  float3 replay = expected;
                  for (int axis = 0; axis < 3; ++axis) {
                    if (item.delta[axis] != 0.0f) replay[axis] += item.delta[axis];
                  }
                  if (!finite_exact(target, replay)) {
                    ++unreachable;
                    continue;
                  }
                  const auto same_key = std::find_if(
                      raw_corrections.begin(), raw_corrections.end(), [&](const auto &a) {
                        return !a.key_less(item) && !item.key_less(a);
                      });
                  if (same_key != raw_corrections.end()) {
                    if (!finite_exact(same_key->expected, item.expected) ||
                        !finite_exact(same_key->delta, item.delta))
                    {
                      raw_conflict = true;
                    }
                  }
                  else {
                    raw_corrections.push_back(item);
                  }
                  raw_allowed.insert(slot);
                }
              }
              uint64_t raw_exact = 0, raw_boundary_after = after_boundary.bit_changed;
              uint64_t raw_interior = after_interior.bit_changed, raw_outside = 0;
              uint64_t raw_protected = 0, raw_unchanged = 0;
              const char *raw_result = !raw_scope ? "INCONCLUSIVE" :
                  raw_conflict ? "REFUSED_ALIAS_CONFLICT" :
                  raw_corrections.empty() ? "NO_ADMITTED" : "REBUILD_FAILED";
              if (raw_scope && !raw_conflict && !raw_corrections.empty()) {
                std::sort(raw_corrections.begin(), raw_corrections.end(),
                          [](const auto &a, const auto &b) { return a.key_less(b); });
                auto raw_view = multires_perf06_full_reference(
                    mesh, candidate_mmd, ccg, axis_layer, axis_corrections.as_span(),
                    Span<RawCorrection>(raw_corrections.data(), raw_corrections.size()));
                if (raw_view && raw_view->positions.size() == n) {
                  Metrics rb, ri;
                  for (int64_t slot = 0; slot < n; ++slot) {
                    const int g = int(slot / area), i = int(slot % area);
                    const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
                    const bool hidden = !ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
                    const auto &target = ccg.positions[slot];
                    const auto &next = raw_view->positions[slot];
                    const bool allowed = raw_allowed.count(Slot(slot)) != 0;
                    const bool exact = finite_exact(target, next);
                    raw_exact += allowed && exact;
                    raw_outside += !allowed && !finite_exact(union_view->positions[slot], next);
                    raw_unchanged += finite_exact(old_positions[slot], target) &&
                                     !finite_exact(old_positions[slot], next);
                    raw_protected += (hidden || mask == 1.0f) &&
                                     !finite_exact(old_positions[slot], next);
                    const bool edge = i % side == 0 || i % side == side - 1 ||
                                      i / side == 0 || i / side == side - 1;
                    (edge ? rb : ri).add(target, next);
                  }
                  raw_boundary_after = rb.bit_changed;
                  raw_interior = ri.bit_changed;
                  const bool accepted = rb.comparable() && ri.comparable() &&
                      raw_exact == raw_allowed.size() && !raw_interior && !raw_outside &&
                      !raw_protected && !raw_unchanged &&
                      raw_exact + raw_boundary_after == after_boundary.bit_changed;
                  raw_result = !accepted ? "REJECTED" :
                      raw_boundary_after ? "IMPROVED_PRIVATE" : "EXACT_PRIVATE";
                }
              }
              std::printf("[STABLE01_RC2_RAW_POSITION_SHADOW] result=%s boundary_before=%llu "
                          "boundary_after=%llu eligible=%llu exact=%llu keys=%llu blocked=%llu "
                          "unstable=%llu unreachable=%llu interior_after=%llu outside_changed=%llu "
                          "protected_changed=%llu unchanged_changed=%llu master_stores=0 authority=0\n",
                          raw_result,
                          static_cast<unsigned long long>(after_boundary.bit_changed),
                          static_cast<unsigned long long>(raw_boundary_after),
                          static_cast<unsigned long long>(raw_allowed.size()),
                          static_cast<unsigned long long>(raw_exact),
                          static_cast<unsigned long long>(raw_corrections.size()),
                          static_cast<unsigned long long>(blocked),
                          static_cast<unsigned long long>(unstable),
                          static_cast<unsigned long long>(unreachable),
                          static_cast<unsigned long long>(raw_interior),
                          static_cast<unsigned long long>(raw_outside),
                          static_cast<unsigned long long>(raw_protected),
                          static_cast<unsigned long long>(raw_unchanged));

              /* Q06C: a bounded, single-call binding of the sparse evidence registry.
               * No new persistent ID: the active layer and snapshot epochs below
               * are unique ONLY to this detached review. The existing session
               * owner/view is observational and is never a publication lease.
               * All payload pages stay private. Reconstruct the tangent/raw
               * evaluator inputs FROM the sorted registry, not from the source
               * vectors, then compare every output with the accepted native witness.
               * Q06E: build another private directory from master + immutable stage,
               * apply registry payload replacements exactly once, compare its bytes,
               * and rebuild with the registry's tangent/raw terms.
               */
              const auto review_registry = [&](const char *lane,
                                               const bool historical,
                                               const Slot historical_slot,
                                               const float3 &historical_expected,
                                               const float3 &historical_proposed,
                                               const Grid *historical_before_page,
                                               const SubdivCCG *exact_view) {
                namespace corr = bke::multires_corrections;
                using bke::multires_reconstruction_audit::finite_exact;
                uint64_t payload_count = 0, tangent_count = 0, raw_count = 0, mismatch = 0;
                uint64_t payload_replayed = 0, replay_page_count = 0, page_mismatch = 0;
                uint64_t semantic_states = 0, semantic_failures = 0;
                std::array<uint64_t, 4> semantic_changed{};
                uint64_t low_keys = 0, low_solved = 0, low_mismatch = 0;
                uint64_t tangent_low_writers = 0, tangent_low_mismatch = 0;
                uint64_t tangent_low_outside = 0, tangent_low_protected = 0;
                const char *tangent_low_result = "NOT_RUN";
                const char *tangent_controls_result = "NOT_RUN";
                uint64_t tangent_controls_states = 0, tangent_controls_changed = 0;
                uint64_t tangent_controls_outside = 0, tangent_controls_protected = 0;
                uint64_t tangent_controls_inactive = 0, tangent_controls_restore = 0;
                uint64_t tangent_controls_nonfinite = 0, tangent_closure = 0;
                uint64_t tangent_overlap_changed = 0;
                uint64_t sparse_roundtrip = 0, sparse_owned_roundtrip = 0;
                uint64_t bound_states = 0, bound_mismatch = 0, bound_faces = 0;
                uint64_t bound_multi_changed = 0, bound_multi_outside = 0, bound_multi_protected = 0;
                uint64_t bound_multi_hidden_mismatch = 0, bound_multi_rejected = 0;
                const char *bound_result = "NOT_RUN";
                const char *sparse_identity = "NOT_RUN";
                const char *low_result = "NOT_RUN";
                uint64_t private_exchange = 0, stale_refused = 0;
                uint64_t joint_high_axis = 0, joint_low = 0;
                uint64_t joint_exchange = 0, joint_abort = 0;
                uint64_t joint_axis = 0, axis_rejected = 0, carry_private = 0;
                uint64_t geometry_abort = 0, geometry_exchange = 0, geometry_restore = 0;
                uint64_t geometry_changed = 0, geometry_mismatch = 0;
                uint64_t multi_oracle_samples = 0, multi_oracle_mismatch = 0;
                uint64_t multi_oracle_overlap = 0, undo_clone_pages = 0;
                uint64_t undo_clone_states = 0, undo_clone_mismatch = 0;
                uint64_t typed_pages = 0, typed_exchange = 0, typed_restore = 0;
                uint64_t typed_abort = 0, typed_rejected = 0, typed_mismatch = 0;
                uint64_t owned_pages = 0, owned_states = 0, owned_mismatch = 0;
                uint64_t handoff_pages = 0, handoff_samples = 0, handoff_mismatch = 0;
                const char *status = "REFUSED_SCOPE";
                const char *detail = "scope";
                uint64_t master_unobserved = 0, master_observed = 0, master_exhausted = 0;
                const auto run = [&]() -> const char * {
                  if (!exact_view && std::strcmp(raw_result, "EXACT_PRIVATE") != 0 &&
                      std::strcmp(raw_result, "IMPROVED_PRIVATE") != 0) return "REFUSED_BASELINE";
                  if (!axis_layer || !layer.disps || !mmd.sculpt_corner_ids ||
                      mmd.sculpt_corner_ids_num != layer.grids_num ||
                      n > 131072 || !session.multires_ccg_view_valid() ||
                      session.subdiv_ccg != &ccg || !BLI_thread_is_main())
                  {
                    return "REFUSED_SCOPE";
                  }
                  const auto owner_key = session.multires_owner.key();
                  if (!owner_key.valid() || owner_key.mesh != mesh.id.session_uid ||
                      owner_key.modifier != mmd.modifier.persistent_uid ||
                      !session.multires_owner.epoch() || !session.multires_owner.view())
                  {
                    return "REFUSED_OWNER";
                  }
                  const auto inventory = bke::multires_layers::inspect_storage(mmd, mesh, true);
                  if (inventory.binding != bke::multires_owner::Binding::Matched || inventory.rejected) {
                    return "REFUSED_BINDING";
                  }
                  const auto layer_epoch = bke::multires_owner::allocate_epoch();
                  corr::Scope captured;
                  captured.ticket = {session.multires_owner.epoch(), session.multires_owner.view(),
                                     bke::multires_owner::allocate_epoch(), ccg.level,
                                     ccg.grids_num, area};
                  captured.stack_epoch = bke::multires_owner::allocate_epoch();
                  captured.cage_epoch = bke::multires_owner::allocate_epoch();
                  captured.revisions = live_pbvh.channel_revisions();
                  if (!layer_epoch || !captured.valid() || changes.channel_revisions.exhausted ||
                      changes.channel_revisions.channel != captured.revisions.channel)
                  {
                    return "REFUSED_SCOPE";
                  }
                  const auto *positions = ccg.positions.data();
                  const auto *native_directory = layer.disps;
                  const auto &master_writes = mesh.runtime->multires_master_writes;
                  detail = "master_observations";
                  if (!bke::multires_owner::master_generation_probe_enabled()) return "REFUSED_MASTER_DISABLED";
                  const auto master_snapshot = master_writes.correction_observations();
                  using bke::multires_owner::WriteObservationState;
                  for (const auto &observation : master_snapshot) {
                    switch (observation.state()) {
                      case WriteObservationState::Unobserved: ++master_unobserved; break;
                      case WriteObservationState::Observed: ++master_observed; break;
                      case WriteObservationState::Exhausted: ++master_exhausted; break;
                    }
                  }
                  if (master_exhausted) return "REFUSED_MASTER_EXHAUSTED";
                  /* Unobserved is allowed ONLY in this quiescent private
                   * oracle. No fake initialization/advance, and no authority.
                   * Re-read raw observations, including zero->nonzero and
                   * exhaustion, before and after the independent replay. */
                  const uint64_t recipe = multires_perf03_layer_recipe(mmd);
                  detail = "coarse_snapshot";
                  /* Recheck the actual coarse geometry and ordered topology, not
                   * only a hash or the locally allocated cage epoch. */
                  const auto cage_pos = mesh.vert_positions();
                  const auto cage_edges = mesh.edges();
                  const auto cage_ce = mesh.corner_edges();
                  const auto cage_cv = mesh.corner_verts();
                  const auto cage_faces = mesh.faces();
                  const uint64_t coarse_bytes = uint64_t(cage_pos.size()) * sizeof(float3) +
                      uint64_t(cage_edges.size()) * sizeof(int2) +
                      (uint64_t(cage_ce.size()) + uint64_t(cage_cv.size()) +
                       uint64_t(cage_faces.size()) + 1) * sizeof(int);
                  if (coarse_bytes > 16ULL * 1024 * 1024 || cage_faces.is_empty()) return "REFUSED_SCOPE";
                  std::vector<float3> saved_pos(cage_pos.begin(), cage_pos.end());
                  std::vector<int2> saved_edges(cage_edges.begin(), cage_edges.end());
                  std::vector<int> saved_ce(cage_ce.begin(), cage_ce.end());
                  std::vector<int> saved_cv(cage_cv.begin(), cage_cv.end());
                  std::vector<int> saved_offsets;
                  for (const int f : cage_faces.index_range()) saved_offsets.push_back(int(cage_faces[f].start()));
                  saved_offsets.push_back(mesh.corners_num);
                  std::vector<int> saved_ids(mmd.sculpt_corner_ids,
                      mmd.sculpt_corner_ids + mmd.sculpt_corner_ids_num);
                  const auto same_coarse = [&]() {
                    const auto p = mesh.vert_positions();
                    const auto e = mesh.edges();
                    const auto ce = mesh.corner_edges(), cv = mesh.corner_verts();
                    const auto f = mesh.faces();
                    if (size_t(p.size()) != saved_pos.size() || size_t(e.size()) != saved_edges.size() ||
                        size_t(ce.size()) != saved_ce.size() || size_t(cv.size()) != saved_cv.size() ||
                        size_t(f.size()) + 1 != saved_offsets.size() ||
                        saved_offsets.back() != mesh.corners_num ||
                        !std::equal(ce.begin(), ce.end(), saved_ce.begin()) ||
                        !std::equal(cv.begin(), cv.end(), saved_cv.begin())) return false;
                    for (const int i : p.index_range()) if (!finite_exact(p[i], saved_pos[i])) return false;
                    for (const int i : e.index_range()) {
                      if (e[i][0] != saved_edges[i][0] || e[i][1] != saved_edges[i][1]) return false;
                    }
                    for (const int i : f.index_range()) {
                      if (f[i].start() != saved_offsets[i] || f[i].one_after_last() != saved_offsets[i + 1]) return false;
                    }
                    return true;
                  };
                  uint32_t strength_bits;
                  std::memcpy(&strength_bits, &layer.strength, sizeof(strength_bits));
                  const auto current_scope = [&]() -> corr::Scope {
                    uint32_t current_strength;
                    std::memcpy(&current_strength, &layer.strength, sizeof(current_strength));
                    if (!session.multires_ccg_view_valid() || session.subdiv_ccg != &ccg ||
                        !(session.multires_owner.key() == owner_key) ||
                        session.multires_owner.epoch() != captured.ticket.owner ||
                        session.multires_owner.view() != captured.ticket.view ||
                        ccg.positions.data() != positions || ccg.positions.size() != n ||
                        ccg.level != captured.ticket.level || ccg.grids_num != captured.ticket.grids ||
                        ccg.grid_area != area || mmd.totlvl != captured.ticket.level ||
                        layer.disps != native_directory || current_strength != strength_bits ||
                        !bke::multires_layers::is_effective(layer) ||
                        master_writes.correction_observations() != master_snapshot ||
                        multires_perf03_layer_recipe(mmd) != recipe ||
                        !mmd.sculpt_corner_ids || size_t(mmd.sculpt_corner_ids_num) != saved_ids.size() ||
                        !std::equal(saved_ids.begin(), saved_ids.end(), mmd.sculpt_corner_ids) ||
                        !same_coarse())
                    {
                      return {};
                    }
                    corr::Scope now = captured;
                    now.revisions = live_pbvh.channel_revisions();
                    return now;
                  };
                  detail = "corner_binding";
                  /* Q06K: Q04B temporarily installs a different PRIVATE
                   * page for the historical grid. Preserve the original
                   * current-selection admission on that grid only when the
                   * pre-swap page was the actual owned dirty page. Never
                   * admit the historical writer through this exception. */
                  const auto registry_admitted = [&](Slot slot) {
                    if (admitted(slot)) return true;
                    if (!historical || !historical_before_page || slot == historical_slot ||
                        slot >= uint64_t(n) || slot / area != historical_slot / area) return false;
                    const int g = int(slot / area), i = int(slot % area);
                    const auto found = private_indices.find(g);
                    if (found == private_indices.end() ||
                        pages[found->second] != historical_before_page ||
                        !directory[g].disps || directory[g].disps == layer.disps[g].disps ||
                        directory[g].disps == historical_before_page) return false;
                    const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[int64_t(slot)];
                    const bool hidden = !ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
                    return bke::multires_seam_solver::writable(true, selected(g, i), hidden, mask);
                  };
                  std::unordered_map<uint64_t, int> corner_grid;
                  for (int g = 0; g < layer.grids_num; ++g) {
                    const int id = mmd.sculpt_corner_ids[g];
                    if (id <= 0 || !corner_grid.emplace(uint64_t(id), g).second) {
                      return "REFUSED_BINDING";
                    }
                  }
                  const auto bits = [](const float3 &v) {
                    corr::Bits out{};
                    for (int axis = 0; axis < 3; ++axis) {
                      const float component = v[axis];
                      std::memcpy(&out[axis], &component, sizeof(component));
                    }
                    return out;
                  };
                  const auto value = [](const corr::Bits &b) {
                    float3 out;
                    for (int axis = 0; axis < 3; ++axis) {
                      float component;
                      std::memcpy(&component, &b[axis], sizeof(component));
                      out[axis] = component;
                    }
                    return out;
                  };
                  detail = "records";
                  std::vector<corr::Record> records;
                  bool records_valid = true;
                  const auto add = [&](Slot slot, corr::Domain domain,
                                       const float3 &expected, const float3 &proposed) {
                    if (slot >= uint64_t(n)) {
                      records_valid = false;
                      return;
                    }
                    const int g = int(slot / area), i = int(slot % area);
                    if (g >= layer.grids_num) {
                      records_valid = false;
                      return;
                    }
                    if (finite_exact(expected, proposed)) return;
                    /* Group 1 is the entire verified union, not an assertion
                     * that the individual seam components are independent. */
                    const corr::Key key{layer_epoch, uint64_t(mmd.sculpt_corner_ids[g]),
                                        uint32_t(i), domain};
                    const auto prior = std::find_if(records.begin(), records.end(),
                        [&](const auto &row) { return row.key == key; });
                    if (prior != records.end()) {
                      if (domain != corr::Domain::Payload || prior->proposed != bits(expected)) {
                        records_valid = false;
                        return;
                      }
                      prior->proposed = bits(proposed);
                      if (prior->expected == prior->proposed) {
                        records.erase(prior);
                        --payload_count;
                      }
                      return;
                    }
                    records.push_back({key, 1, bits(expected), bits(proposed), strength_bits});
                    payload_count += domain == corr::Domain::Payload;
                    tangent_count += domain == corr::Domain::Tangent;
                    raw_count += domain == corr::Domain::RawPosition;
                  };
                  for (size_t j = 0; j < correction_count; ++j) {
                    const auto &c = corrections[j];
                    add(Slot(grids[c.dirty_i]) * area + c.sample, corr::Domain::Payload,
                        correction_originals[j], c.value);
                  }
                  for (size_t j = 0; j < trial_replay_count; ++j) {
                    const auto &w = trial_replay[j];
                    add(w.slot, corr::Domain::Payload, w.original, w.proposed);
                  }
                  if (historical) {
                    add(historical_slot, corr::Domain::Payload,
                        historical_expected, historical_proposed);
                  }
                  for (const auto &axis : axis_corrections) {
                    /* Tangent domain stores an unweighted additional term,
                     * not the composed tangent vector or final position. */
                    add(Slot(axis.slot), corr::Domain::Tangent,
                        float3(0.0f), float3(0.0f, 0.0f, axis.tangent_z));
                  }
                  for (size_t j = 0; j < seam_targets.size(); ++j) {
                    const Slot slot = seam_targets[j];
                    if (!raw_allowed.count(slot)) continue;
                    const Position &before = trial_trace[j][0];
                    add(slot, corr::Domain::RawPosition,
                        float3(before[0], before[1], before[2]), ccg.positions[int64_t(slot)]);
                  }
                  if (!records_valid || records.empty()) return "REFUSED_RECORDS";
                  corr::Registry registry;
                  /* Q07F private evidence only. The low records carry persistent
                   * identity, while the Q06 high/axis keys remain scope-local.
                   * Never treat this bundle as a persistent layer or a live lease. */
                  std::vector<bke::multires_layer_residual::Record> joint_candidate_low;
                  std::vector<bke::multires_layer_residual::AxisRecord> joint_candidate_axis;
                  /* Q09D0: retain accepted native pages across verifier teardown
                   * with stable corner keys, not borrowed descriptor slots. */
                  std::vector<std::pair<int, HandoffPage>> candidate_pages;
                  const auto verify = [&](const corr::Scope &scope,
                                          const std::vector<corr::Record> &rows) {
                    detail = "verify_scope";
                    if (!scope.matches(current_scope()) || rows.size() != records.size() ||
                        !union_view->subdiv) return false;
                    detail = "replay_pages";
                    /* No dependence on the corrected private pages as a source.
                     * Only original layer descriptors and the validated stage
                     * are used to initialize a second owned page set. Borrowed
                     * clean master pages remain read-only. Bound all new page
                     * allocations before the first copy. */
                    constexpr uint64_t replay_page_budget = 16ULL * 1024 * 1024;
                    if (!grid_bytes || uint64_t(grids.size()) + uint64_t(historical) >
                                           replay_page_budget / grid_bytes)
                      return false;
                    Array<MDisps> replay_directory(layer.grids_num);
                    Array<Grid *> replay_pages(layer.grids_num, nullptr);
                    BLI_SCOPED_DEFER([&]() {
                      for (Grid *page : replay_pages) MEM_SAFE_DELETE(page);
                    });
                    for (int g = 0; g < layer.grids_num; ++g) {
                      replay_directory[g] = layer.disps[g];
                    }
                    const auto make_page = [&](const int g) {
                      if (g < 0 || g >= layer.grids_num) return false;
                      if (replay_pages[g]) return true;
                      const MDisps &master = layer.disps[g];
                      if (master.disps && (master.level != mmd.totlvl || master.totdisp != area))
                        return false;
                      Grid *page = MEM_new_array_zeroed<Grid>(area, "RC2 registry independent replay");
                      if (!page) return false;
                      replay_pages[g] = page;
                      if (master.disps) std::memcpy(page, master.disps, grid_bytes);
                      replay_directory[g].disps = page;
                      ++replay_page_count;
                      return true;
                    };
                    for (const int dirty_i : grids.index_range()) {
                      const int g = grids[dirty_i];
                      if (!make_page(g)) return false;
                      bke::multires_layers::exact_stage_slice_store(
                          area, offset(dirty_i), compact_staging,
                          [&](int i) { return selected(g, i); },
                          [&](int i, uint64_t src) {
                            copy_v3_v3(replay_pages[g][i], staged[int64_t(src)]);
                          });
                    }
                    if (historical && (historical_slot >= uint64_t(n) ||
                                       !make_page(int(historical_slot / area)))) return false;
                    MultiresModifierData replay_mmd = dna::shallow_copy(mmd);
                    Array<MultiresSculptLayer> replay_stack(mmd.sculpt_layers.count());
                    MultiresSculptLayer *replay_layer = nullptr;
                    int stack_i = 0;
                    for (const MultiresSculptLayer &entry : mmd.sculpt_layers) {
                      if (stack_i >= replay_stack.size()) return false;
                      replay_stack[stack_i] = entry;
                      replay_stack[stack_i].prev = stack_i ? &replay_stack[stack_i - 1] : nullptr;
                      replay_stack[stack_i].next = stack_i + 1 < replay_stack.size() ?
                                                         &replay_stack[stack_i + 1] : nullptr;
                      if (&entry == &layer) {
                        if (replay_layer) return false;
                        replay_layer = &replay_stack[stack_i];
                        replay_layer->disps = replay_directory.data();
                      }
                      ++stack_i;
                    }
                    if (!replay_layer || stack_i != replay_stack.size()) return false;
                    replay_mmd.sculpt_layers.first = &replay_stack.first();
                    replay_mmd.sculpt_layers.last = &replay_stack.last();

                    Vector<bke::subdiv::MultiresAxisCorrection> replay_axis;
                    std::vector<RawCorrection> replay_raw;
                    const Span<int> offsets = bke::subdiv::face_ptex_offset_get(union_view->subdiv);
                    detail = "replay_records";
                    for (const auto &row : rows) {
                      const auto found = corner_grid.find(row.key.corner);
                      if (found == corner_grid.end() || row.key.layer != layer_epoch ||
                          row.strength_bits != strength_bits || row.group != 1) return false;
                      const int g = found->second, i = int(row.key.sample);
                      const Slot slot = Slot(g) * area + i;
                      const float3 expected = value(row.expected), proposed = value(row.proposed);
                      if (row.key.domain == corr::Domain::Payload) {
                        const bool historical_writer = historical && slot == historical_slot;
                        if ((!historical_writer && !registry_admitted(slot)) ||
                            (historical_writer && (!finite_exact(expected, historical_expected) ||
                                                   !finite_exact(proposed, historical_proposed))) ||
                            !replay_pages[g] || replay_directory[g].disps != replay_pages[g] ||
                            !finite_exact(float3(replay_pages[g][i]), expected) ||
                            !directory[g].disps ||
                            !finite_exact(float3(directory[g].disps[i]), proposed)) return false;
                        copy_v3_v3(replay_pages[g][i], proposed);
                        ++payload_replayed;
                      }
                      else if (row.key.domain == corr::Domain::Tangent) {
                        if (!finite_exact(expected, float3(0.0f)) ||
                            proposed.x != 0.0f || proposed.y != 0.0f ||
                            proposed.z == 0.0f || !registry_admitted(slot)) return false;
                        replay_axis.append({int64_t(slot), proposed.z});
                      }
                      else {
                        if (!raw_allowed.count(slot) || !registry_admitted(slot) ||
                            !finite_exact(ccg.positions[int64_t(slot)], proposed)) return false;
                        RawCorrection item{};
                        if (!multires_perf06_raw_coordinates(
                                ccg, mesh.faces(), offsets, slot, item.ptex, item.u, item.v))
                          return false;
                        item.expected = expected;
                        item.delta = proposed - expected;
                        const auto it = std::find_if(replay_raw.begin(), replay_raw.end(),
                            [&](const auto &a) { return !a.key_less(item) && !item.key_less(a); });
                        if (it != replay_raw.end()) {
                          if (!finite_exact(it->expected, item.expected) ||
                              !finite_exact(it->delta, item.delta)) return false;
                        }
                        else {
                          replay_raw.push_back(item);
                        }
                      }
                    }
                    std::sort(replay_axis.begin(), replay_axis.end(),
                              [](const auto &a, const auto &b) { return a.slot < b.slot; });
                    std::sort(replay_raw.begin(), replay_raw.end(),
                              [](const auto &a, const auto &b) { return a.key_less(b); });
                    if (replay_axis.size() != axis_corrections.size() ||
                        replay_raw.size() != raw_corrections.size()) return false;
                    detail = "page_parity";
                    for (int g = 0; g < layer.grids_num; ++g) {
                      const MDisps &a = replay_directory[g], &b = directory[g];
                      bool same = a.level == b.level && a.totdisp == b.totdisp &&
                                  a.hidden == b.hidden && bool(a.disps) == bool(b.disps);
                      if (same && a.disps) {
                        same = a.level == mmd.totlvl && a.totdisp == area &&
                               std::memcmp(a.disps, b.disps, grid_bytes) == 0;
                      }
                      page_mismatch += !same;
                    }
                    if (page_mismatch || payload_replayed != payload_count) return false;
                    detail = "surface_parity";
                    auto replay_view = multires_perf06_full_reference(
                        mesh, replay_mmd, ccg, replay_layer, replay_axis.as_span(),
                        Span<RawCorrection>(replay_raw.data(), replay_raw.size()));
                    if (!replay_view || replay_view->positions.size() != n) return false;
                    for (int64_t slot = 0; slot < n; ++slot) {
                      const float3 &expected = exact_view ? exact_view->positions[slot] :
                          raw_allowed.count(Slot(slot)) ? ccg.positions[slot] :
                                                          union_view->positions[slot];
                      mismatch += !finite_exact(expected, replay_view->positions[slot]);
                    }
                    if (mismatch) return false;
                    /* Release the borrowed evaluator BEFORE changing its
                     * private layer stack or pages. Raw-position records are
                     * fixed-state evidence: no raw override is attached to
                     * ANY changed-weight/visibility reconstruction below.
                     * Compare equal-state surfaces with/without corrections.
                     * For an ineffective layer the effect must be exactly zero;
                     * for a negative active weight only measure finite influence,
                     * not equality with the old sculpt target. */
                    replay_view.reset();
                    /* Q06F/G: a separate post-transform low-term candidate.
                     * Capture L and D from a fresh uncorrected raw evaluator.
                     * Do not derive the low term by subtracting two rounded
                     * final positions alone. Independent full CCG parity is
                     * mandatory before calling this alternative equivalent.
                     * Refusal leaves the already validated raw lane intact. */
                    low_keys = replay_raw.size();
                    low_result = low_keys ? "REBUILD_FAILED" : "NOT_NEEDED";
                    if (low_keys) {
                      auto plain = multires_perf06_full_reference(
                          mesh, replay_mmd, ccg, replay_layer, replay_axis.as_span());
                      std::vector<RawCorrection> low;
                      if (plain && plain->subdiv) {
                        low_result = "UNREACHABLE";
                        for (const auto &raw : replay_raw) {
                          float3 limit, du, dv, displacement;
                          bke::subdiv::eval_limit_point_and_derivatives(
                              plain->subdiv, raw.ptex, raw.u, raw.v, limit, du, dv);
                          bke::subdiv::eval_displacement(
                              plain->subdiv, raw.ptex, raw.u, raw.v, du, dv, displacement);
                          if (!finite_exact(limit + displacement, raw.expected)) {
                            low_result = "BASELINE_MISMATCH";
                            break;
                          }
                          RawCorrection item = raw;
                          item.weighted_low_strength = replay_layer->strength;
                          bool solved = true;
                          for (int axis = 0; axis < 3; ++axis) {
                            const float target = raw.delta[axis] == 0.0f ?
                                                     raw.expected[axis] :
                                                     raw.expected[axis] + raw.delta[axis];
                            solved &= corr::solve_weighted_low(
                                limit[axis], displacement[axis], target,
                                item.weighted_low_strength, item.delta[axis]);
                          }
                          if (!solved) break;
                          low.push_back(item);
                        }
                      }
                      plain.reset();
                      low_solved = low.size();
                      if (low_solved == low_keys && low_keys) {
                        low_result = "REBUILD_FAILED";
                        auto alternative = multires_perf06_full_reference(
                            mesh, replay_mmd, ccg, replay_layer, replay_axis.as_span(),
                            Span<RawCorrection>(low.data(), low.size()));
                        if (alternative && alternative->positions.size() == n) {
                          for (int64_t slot = 0; slot < n; ++slot) {
                            const float3 &expected = exact_view ? exact_view->positions[slot] :
                                raw_allowed.count(Slot(slot)) ? ccg.positions[slot] :
                                                                union_view->positions[slot];
                            low_mismatch += !finite_exact(expected, alternative->positions[slot]);
                          }
                          low_result = low_mismatch ? "MISMATCH" : "MATCH_PRIVATE";
                        }
                      }
                    }
                    /* Q07A/B: derive one shared tangent-low proposal for
                     * the actual raw read sets. A raw PTEX target is used to
                     * form equations only, never stored in the new evaluator.
                     * Coupled aliases share writer columns. The system uses
                     * the same native tangent transform / seam response for
                     * proposal and low evaluation; the full reconstructed CCG
                     * is the independent acceptance boundary. No claim that
                     * failure proves mathematical unreachability. */
                    tangent_low_result = replay_raw.empty() ? "NOT_NEEDED" : "REFUSED_SCOPE";
                    if (!replay_raw.empty()) {
                      auto plain = multires_perf06_full_reference(
                          mesh, replay_mmd, ccg, replay_layer, replay_axis.as_span());
                      using Low = bke::subdiv::MultiresTangentLowCorrection;
                      const auto solve = [&]() -> const char * {
                        if (!plain || !plain->subdiv) return "REBUILD_FAILED";
                        std::vector<uint64_t> writers;
                        for (const auto &raw : replay_raw) {
                          std::array<uint64_t, 4> reads{};
                          int count = 0;
                          if (!bke::subdiv::displacement_raw_read_slots_rc2(
                                  *plain->subdiv, replay_directory.data(), raw.ptex, raw.u, raw.v,
                                  reads, count) || !count) return "REFUSED_DEPENDENCY";
                          for (int j = 0; j < count; ++j) {
                            if (!registry_admitted(reads[j])) return "REFUSED_DEPENDENCY";
                            writers.push_back(reads[j]);
                          }
                        }
                        std::sort(writers.begin(), writers.end());
                        writers.erase(std::unique(writers.begin(), writers.end()), writers.end());
                        if (writers.empty() || writers.size() > 128) return "REFUSED_SCOPE";
                        std::vector<std::vector<double>> matrix(
                            replay_raw.size() * 3, std::vector<double>(writers.size() * 3, 0.0));
                        std::vector<double> rhs(replay_raw.size() * 3, 0.0);
                        for (size_t j = 0; j < replay_raw.size(); ++j) {
                          const auto &raw = replay_raw[j];
                          float3 limit, du, dv, displacement;
                          bke::subdiv::eval_limit_point_and_derivatives(
                              plain->subdiv, raw.ptex, raw.u, raw.v, limit, du, dv);
                          bke::subdiv::eval_displacement(
                              plain->subdiv, raw.ptex, raw.u, raw.v, du, dv, displacement);
                          if (!finite_exact(limit + displacement, raw.expected))
                            return "BASELINE_MISMATCH";
                          for (int a = 0; a < 3; ++a) {
                            /* Leave an already exact axis at the native high
                             * path (zero low), rather than moving to its center. */
                            rhs[j * 3 + a] = raw.delta[a] == 0.0f ? 0.0 :
                                double(raw.expected[a] + raw.delta[a]) -
                                (double(limit[a]) + double(displacement[a]));
                          }
                          for (size_t c = 0; c < writers.size(); ++c) {
                            for (int axis = 0; axis < 3; ++axis) {
                              float3 response;
                              if (!bke::subdiv::displacement_raw_layer_response_stable01(
                                      *plain->subdiv, replay_directory.data(), raw.ptex, raw.u, raw.v,
                                      int(writers[c] / area), int(writers[c] % area), axis, response))
                                return "REFUSED_DEPENDENCY";
                              for (int a = 0; a < 3; ++a)
                                matrix[j * 3 + a][c * 3 + axis] = double(response[a]);
                            }
                          }
                        }
                        std::vector<float> values;
                        if (!corr::solve_tangent_low(matrix, rhs, values)) return "NO_CANDIDATE";
                        std::vector<Low> low;
                        for (size_t c = 0; c < writers.size(); ++c) {
                          const float3 v(values[c * 3], values[c * 3 + 1], values[c * 3 + 2]);
                          if (v.x != 0.0f || v.y != 0.0f || v.z != 0.0f)
                            low.push_back({writers[c], v});
                        }
                        if (low.empty()) return "NO_CANDIDATE";
                        tangent_low_writers = low.size();
                        /* Q07E2: encode only layer/corner/level/sample identity
                         * and float32 high/low bits. Rebuild the native writer
                         * list from those records, NOT from the proposal's
                         * runtime slots. Legacy ID is a private trial only. */
                        namespace storage = bke::multires_layer_residual;
                        std::vector<int> ids;
                        for (const auto &entry : mmd.sculpt_layers) ids.push_back(entry.sculpt_uid);
                        const auto identity = storage::inspect_ids(
                            std::move(ids), mmd.sculpt_layer_uid_high_water);
                        const int uid = layer.sculpt_uid ? layer.sculpt_uid : storage::next_id(identity);
                        if (!identity.valid || uid <= 0) {
                          sparse_identity = "REFUSED";
                          return "REFUSED_IDENTITY";
                        }
                        sparse_identity = layer.sculpt_uid ? "PERSISTENT_ID" : "LEGACY_PRIVATE";
                        std::vector<storage::Record> stored;
                        for (const Low &entry : low) {
                          const int g = int(entry.slot / area), i = int(entry.slot % area);
                          if (!replay_directory[g].disps) return "REFUSED_STORAGE";
                          stored.push_back({uid, mmd.sculpt_corner_ids[g], ccg.level, uint32_t(i),
                                            bits(float3(replay_directory[g].disps[i])), bits(entry.low)});
                        }
                        std::sort(stored.begin(), stored.end(), storage::key_less);
                        /* Q07F3b: exercise the carry reconciler on the actual
                         * candidate keys and High pages. Two private record
                         * updates, not two sculpt commits. Retain the first
                         * subset unchanged during the second insertion. */
                        const auto resolve_high = [&](const storage::Record &r) {
                          const auto it = corner_grid.find(r.corner_id);
                          if (it == corner_grid.end()) return false;
                          const auto &grid = replay_directory[it->second];
                          return grid.disps && grid.level == ccg.level && grid.totdisp == area &&
                                 bits(float3(grid.disps[r.sample])) == r.expected_high;
                        };
                        const size_t split = (stored.size() + 1) / 2;
                        std::vector<storage::Record> previous, reconciled;
                        for (int step = 0; step < 2; ++step) {
                          std::vector<storage::ResidualKey> affected;
                          std::vector<storage::ResidualEdit> edits;
                          for (size_t j = step == 0 ? 0 : split;
                               j < (step == 0 ? split : stored.size()); ++j) {
                            affected.push_back(storage::record_key(stored[j]));
                            edits.push_back({std::nullopt, stored[j]});
                          }
                          if (!storage::reconcile_records(previous, affected, edits, uid, ccg.level,
                                  uint32_t(area), resolve_high, resolve_high, reconciled))
                            return "REFUSED_STORAGE";
                          previous.swap(reconciled);
                          ++carry_private;
                        }
                        if (previous.size() != stored.size() ||
                            !std::equal(previous.begin(), previous.end(), stored.begin(),
                                        storage::same_record)) return "REFUSED_STORAGE";
                        stored.swap(previous);
                        /* Use the actual DNA storage owner and existing focused
                         * Undo clone/free implementation, without attaching
                         * staging to any real modifier. Decode the CLONE,
                         * after destroying the original independent owner. */
                        Vector<MultiresLayerResidualStage> dna_records;
                        for (const auto &record : stored) {
                          MultiresLayerResidualStage item;
                          item.corner_id = record.corner_id;
                          item.sample = int(record.sample);
                          const float3 high = value(record.expected_high), residual = value(record.low);
                          copy_v3_v3(item.high, high);
                          copy_v3_v3(item.low, residual);
                          dna_records.append(item);
                        }
                        auto *owner = MEM_new<MultiresSculptLayer>("RC2 staging owner");
                        if (!owner) return "REFUSED_STORAGE";
                        BLI_SCOPED_DEFER([&]() {
                          if (owner) bke::multires_layers::destroy_detached(*owner);
                        });
                        owner->sculpt_uid = uid;
                        owner->level = ccg.level;
                        if (!bke::multires_layers::residual_stage_set_detached(
                                *owner, dna_records.as_span()) ||
                            !bke::multires_layers::residual_stage_valid(*owner))
                          return "REFUSED_STORAGE";
                        auto *clone = bke::multires_layers::clone_detached(*owner);
                        if (!clone) return "REFUSED_STORAGE";
                        BLI_SCOPED_DEFER([&]() { bke::multires_layers::destroy_detached(*clone); });
                        if (clone->residual_stage == owner->residual_stage ||
                            clone->sculpt_uid != uid || clone->level != ccg.level ||
                            clone->residual_stage_num != owner->residual_stage_num ||
                            !bke::multires_layers::residual_stage_valid(*clone) ||
                            std::memcmp(clone->residual_stage, owner->residual_stage,
                                        stored.size() * sizeof(MultiresLayerResidualStage)) != 0)
                          return "REFUSED_STORAGE";
                        bke::multires_layers::destroy_detached(*owner);
                        owner = nullptr;
                        stored.clear();
                        for (int j = 0; j < clone->residual_stage_num; ++j) {
                          const auto &item = clone->residual_stage[j];
                          stored.push_back({clone->sculpt_uid, item.corner_id, clone->level,
                                            uint32_t(item.sample), bits(float3(item.high)),
                                            bits(float3(item.low))});
                        }
                        sparse_owned_roundtrip = stored.size();
                        std::vector<Low> decoded;
                        if (!storage::validate_records(stored, uid, ccg.level, uint32_t(area),
                            [&](const storage::Record &record) {
                              const auto found = corner_grid.find(record.corner_id);
                              if (found == corner_grid.end()) return false;
                              const int g = found->second;
                              const MDisps &grid = replay_directory[g];
                              if (!grid.disps || grid.level != ccg.level || grid.totdisp != area ||
                                  bits(float3(grid.disps[record.sample])) != record.expected_high)
                                return false;
                              const Slot slot = Slot(g) * area + record.sample;
                              if (!registry_admitted(slot)) return false;
                              decoded.push_back({slot, value(record.low)});
                              return true;
                            })) return "REFUSED_STORAGE";
                        std::sort(decoded.begin(), decoded.end(),
                                  [](const Low &a, const Low &b) { return a.slot < b.slot; });
                        if (decoded.size() != low.size()) return "REFUSED_STORAGE";
                        for (size_t j = 0; j < low.size(); ++j) {
                          if (low[j].slot != decoded[j].slot ||
                              !finite_exact(low[j].low, decoded[j].low)) return "REFUSED_STORAGE";
                        }
                        sparse_roundtrip = decoded.size();
                        low.swap(decoded);
                        plain.reset();
                        auto alternative = multires_perf06_full_reference(
                            mesh, replay_mmd, ccg, replay_layer, replay_axis.as_span(), {},
                            Span<Low>(low.data(), low.size()));
                        if (!alternative || alternative->positions.size() != n) return "REBUILD_FAILED";
                        for (int64_t slot = 0; slot < n; ++slot) {
                          const float3 &expected = exact_view ? exact_view->positions[slot] :
                              raw_allowed.count(Slot(slot)) ? ccg.positions[slot] :
                                                              union_view->positions[slot];
                          const auto &next = alternative->positions[slot];
                          const bool different = !finite_exact(expected, next);
                          tangent_low_mismatch += different;
                          tangent_low_outside += different && !raw_allowed.count(Slot(slot));
                          const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
                          const bool hidden = !ccg.grid_hidden.is_empty() &&
                                               bool(ccg.grid_hidden[slot / area][slot % area]);
                          tangent_low_protected += (hidden || mask == 1.0f) &&
                                                  !finite_exact(old_positions[slot], next);
                        }
                        if (tangent_low_mismatch || tangent_low_protected) return "MISMATCH";
                        /* Attach the clone's staging ONLY to the detached replay
                         * stack. Both owners outlive every reference evaluator.
                         * The active UID is provisional when the fixture is legacy. */
                        if (bke::multires_layers::residual_stage_present(*replay_layer))
                          return "REFUSED_STORAGE";
                        const int saved_uid = replay_layer->sculpt_uid;
                        const int saved_high_water = replay_mmd.sculpt_layer_uid_high_water;
                        replay_layer->sculpt_uid = uid;
                        replay_mmd.sculpt_layer_uid_high_water = std::max(saved_high_water, uid);
                        replay_layer->residual_stage = clone->residual_stage;
                        replay_layer->residual_stage_num = clone->residual_stage_num;
                        BLI_SCOPED_DEFER([&]() {
                          replay_layer->residual_stage = nullptr;
                          replay_layer->residual_stage_num = 0;
                          replay_layer->sculpt_uid = saved_uid;
                          replay_mmd.sculpt_layer_uid_high_water = saved_high_water;
                        });
                        /* Q07F2b: capture Axis with the same stable identity and
                         * post-High bits as Low, but retain its original float32
                         * arithmetic. The bound lane receives only these keys,
                         * never the original Axis slot list or layer pointer. */
                        std::vector<storage::AxisRecord> stored_axis;
                        for (const auto &axis : replay_axis) {
                          if (axis.slot < 0 || axis.slot >= n) return "REFUSED_STORAGE";
                          const int g = int(axis.slot / area), i = int(axis.slot % area);
                          if (!replay_directory[g].disps) return "REFUSED_STORAGE";
                          uint32_t z;
                          std::memcpy(&z, &axis.tangent_z, sizeof(z));
                          stored_axis.push_back({uid, mmd.sculpt_corner_ids[g], ccg.level,
                              uint32_t(i), bits(float3(replay_directory[g].disps[i])), z});
                        }
                        std::sort(stored_axis.begin(), stored_axis.end(),
                            [](const auto &a, const auto &b) {
                              return storage::axis_key(a) < storage::axis_key(b);
                            });
                        const auto bound_reference = [&]() -> std::unique_ptr<SubdivCCG> {
                          /* Resolve fresh against the private stack at each
                           * control state, including inactive owners. Do not
                           * consume cached ordinal, slot or old directory. */
                          std::vector<int> live_ids;
                          const MultiresSculptLayer *owner = nullptr;
                          for (const auto &entry : replay_mmd.sculpt_layers) {
                            live_ids.push_back(entry.sculpt_uid);
                            if (entry.sculpt_uid == uid) owner = &entry;
                          }
                          if (!storage::inspect_ids(std::move(live_ids),
                                  replay_mmd.sculpt_layer_uid_high_water).valid ||
                              !owner || owner->level != ccg.level ||
                              owner->grids_num != mesh.corners_num || !owner->disps ||
                              !std::isfinite(owner->strength) ||
                              !replay_mmd.sculpt_corner_ids ||
                              replay_mmd.sculpt_corner_ids_num != mesh.corners_num ||
                              MEM_allocN_len(replay_mmd.sculpt_corner_ids) <
                                  size_t(mesh.corners_num) * sizeof(int) ||
                              MEM_allocN_len(owner->disps) <
                                  size_t(owner->grids_num) * sizeof(MDisps))
                            return {};
                          const auto inventory = bke::multires_layers::inspect_storage(replay_mmd, mesh);
                          if (inventory.binding != bke::multires_owner::Binding::Matched ||
                              inventory.rejected) return {};
                          std::unordered_map<int, int> axis_grids;
                          for (int g = 0; g < mesh.corners_num; ++g) {
                            const int id = replay_mmd.sculpt_corner_ids[g];
                            if (id <= 0 || !axis_grids.emplace(id, g).second) return {};
                          }
                          Vector<bke::subdiv::MultiresAxisCorrection> resolved;
                          if (!storage::validate_axis_records(stored_axis, uid, ccg.level,
                                  uint32_t(area), [&](const storage::AxisRecord &r) {
                                const auto it = axis_grids.find(r.corner_id);
                                if (it == axis_grids.end()) return false;
                                const int g = it->second;
                                const auto &grid = owner->disps[g];
                                if (!grid.disps || grid.level != ccg.level || grid.totdisp != area ||
                                    MEM_allocN_len(grid.disps) < size_t(area) * sizeof(float[3]) ||
                                    bits(float3(grid.disps[r.sample])) != r.expected_high)
                                  return false;
                                float z;
                                std::memcpy(&z, &r.tangent_z, sizeof(z));
                                resolved.append({int64_t(g) * area + r.sample, z});
                                return true;
                              })) return {};
                          std::sort(resolved.begin(), resolved.end(),
                              [](const auto &a, const auto &b) { return a.slot < b.slot; });
                          if (!bke::multires_layers::is_effective(*owner)) resolved.clear();
                          return multires_perf06_full_reference(
                              mesh, replay_mmd, ccg, owner, resolved.as_span(), {}, {}, true);
                        };
                        const auto compare_bound = [&](const SubdivCCG &oracle) {
                          auto indexed = bound_reference();
                          if (!indexed || !indexed->subdiv || indexed->positions.size() != n)
                            return false;
                          for (int64_t slot = 0; slot < n; ++slot)
                            bound_mismatch += !finite_exact(oracle.positions[slot], indexed->positions[slot]);
                          int last_face = -1;
                          uint64_t faces = 0;
                          for (const auto &r : indexed->subdiv->rc2_bound_residuals) {
                            if (r.ptex != last_face) { ++faces; last_face = r.ptex; }
                          }
                          bound_faces = std::max(bound_faces, faces);
                          ++bound_states;
                          return true;
                        };
                        bound_result = compare_bound(*alternative) ?
                            (bound_mismatch ? "MISMATCH" : "MATCH_PRIVATE") : "REFUSED_BINDING";
                        alternative.reset();
                        if (std::strcmp(bound_result, "MATCH_PRIVATE") == 0) {
                          /* Independent Axis admission negatives, including
                           * corruption with Low still valid. */
                          auto &r = stored_axis.front();
                          const auto saved = r;
                          r.expected_high[0] ^= 1u;
                          const bool stale_rejected = !bound_reference();
                          r = saved;
                          r.layer_uid = 0;
                          const bool uid_rejected = !bound_reference();
                          r = saved;
                          r.sample = 0;
                          const bool edge_rejected = !bound_reference();
                          r = saved;
                          axis_rejected = uint64_t(stale_rejected) + uint64_t(uid_rejected) +
                                          uint64_t(edge_rejected);
                          if (axis_rejected != 3) bound_result = "REFUSED_BINDING";
                        }
                        /* Q07F5a: a real descriptor exchange on a DETACHED
                         * stack. The before directory is borrowed read-only
                         * from the master; the candidate pages and residual
                         * array remain owned by their existing private owners.
                         * No live pointer, revision or dirty flag is changed. */
                        const auto geometry_probe = [&]() -> bool {
                          using namespace bke::multires_changes;
                          using bke::multires_transaction::ChannelPlan;
                          constexpr ChannelMask writes = bit(Channel::Positions);
                          constexpr ChannelMask reads = corr::dependencies;
                          constexpr size_t budget = 32 * 1024 * 1024;
                          if (!captured.matches(current_scope()) ||
                              replay_layer->disps != replay_directory.data() ||
                              replay_layer->residual_stage != clone->residual_stage ||
                              replay_layer->residual_stage_num != clone->residual_stage_num ||
                              stored_axis.empty() || !layer.disps ||
                              bke::multires_layers::residual_stage_present(layer))
                            return false;
                          MDisps *other_directory = layer.disps;
                          MultiresLayerResidualStage *other_stage = nullptr;
                          int other_count = 0;
                          std::vector<storage::AxisRecord> other_axis;
                          bool candidate_installed = true;
                          const auto exchange = [&]() noexcept {
                            std::swap(replay_layer->disps, other_directory);
                            std::swap(replay_layer->residual_stage, other_stage);
                            std::swap(replay_layer->residual_stage_num, other_count);
                            stored_axis.swap(other_axis);
                            candidate_installed = !candidate_installed;
                          };
                          /* Establish the before state on this isolated stack.
                           * Every evaluator using these pointers is destroyed
                           * before another exchange. On exit restore the exact
                           * candidate fields for the existing control matrix. */
                          exchange();
                          BLI_SCOPED_DEFER([&]() {
                            if (!candidate_installed) exchange();
                          });
                          auto before = multires_perf06_full_reference(mesh, replay_mmd, ccg);
                          if (!before || before->positions.size() != n) return false;
                          Array<float3> before_positions = std::move(before->positions);
                          before.reset();
                          for (const auto &p : before_positions)
                            if (!finite_exact(p, p)) return false;
                          auto revisions = captured.revisions;
                          const auto prepare = [&](ChannelPlan &plan) {
                            return plan.reserve(Channel::Positions, replay_page_count, grid_bytes) &&
                                   plan.reserve(Channel::Positions, axis_corrections.size(),
                                                sizeof(storage::AxisRecord)) &&
                                   plan.reserve(Channel::Positions, stored.size(),
                                                sizeof(MultiresLayerResidualStage)) &&
                                   plan.prepared(Channel::Positions, true) &&
                                   plan.seal(captured.ticket.owner, revisions,
                                             captured.matches(current_scope()));
                          };
                          const auto make_before = [&]() {
                            return !candidate_installed && replay_layer->disps == layer.disps &&
                                   !replay_layer->residual_stage && !replay_layer->residual_stage_num &&
                                   stored_axis.empty() && other_directory == replay_directory.data() &&
                                   other_stage == clone->residual_stage &&
                                   other_count == clone->residual_stage_num &&
                                   size_t(other_axis.size()) == tangent_count;
                          };
                          if (!make_before()) return false;
                          ChannelPlan abort_plan(budget, captured.ticket.owner, revisions, writes, reads);
                          if (!prepare(abort_plan) || !abort_plan.abort() ||
                              abort_plan.publish(captured.ticket.owner, revisions, exchange) ||
                              !make_before() ||
                              !captured.revisions.matches(revisions, reads | writes)) return false;
                          ++geometry_abort;
                          ChannelPlan forward(budget, captured.ticket.owner, revisions, writes, reads);
                          if (!prepare(forward) ||
                              !forward.publish(captured.ticket.owner, revisions, exchange) ||
                              !candidate_installed || replay_layer->disps != replay_directory.data() ||
                              replay_layer->residual_stage != clone->residual_stage ||
                              replay_layer->residual_stage_num != clone->residual_stage_num ||
                              size_t(stored_axis.size()) != tangent_count) return false;
                          auto candidate = bound_reference();
                          if (!candidate || candidate->positions.size() != n) return false;
                          for (int64_t slot = 0; slot < n; ++slot) {
                            const auto &p = candidate->positions[slot];
                            const float3 &expected = exact_view ? exact_view->positions[slot] :
                                raw_allowed.count(Slot(slot)) ? ccg.positions[slot] :
                                                                union_view->positions[slot];
                            geometry_mismatch += !finite_exact(p, expected);
                            geometry_changed += !finite_exact(p, before_positions[slot]);
                          }
                          candidate.reset();
                          if (geometry_mismatch || !geometry_changed) return false;
                          ++geometry_exchange;
                          /* Reverse via the same no-fail exchange and a fresh
                           * revision lease. This proves detached geometry
                           * roundtrip, not rollback of the operational master. */
                          ChannelPlan reverse(budget, captured.ticket.owner, revisions, writes, reads);
                          if (!prepare(reverse) ||
                              !reverse.publish(captured.ticket.owner, revisions, exchange) ||
                              !make_before()) return false;
                          auto restored = multires_perf06_full_reference(mesh, replay_mmd, ccg);
                          if (!restored || restored->positions.size() != n) return false;
                          for (int64_t slot = 0; slot < n; ++slot)
                            geometry_mismatch += !finite_exact(before_positions[slot],
                                                               restored->positions[slot]);
                          restored.reset();
                          if (geometry_mismatch || !captured.matches(current_scope())) return false;
                          ++geometry_restore;
                          return true;
                        };
                        if (std::strcmp(bound_result, "MATCH_PRIVATE") == 0 && !geometry_probe())
                          bound_result = "REFUSED_GEOMETRY";
                        /* Q07F7a: exercise the same detached clone primitive
                         * used by focused layer Undo, including materialized
                         * High pages and owned Low storage. Axis is still a
                         * separate private array, not serialized Undo data. */
                        const auto undo_clone_probe = [&]() -> bool {
                          constexpr size_t budget = 32 * 1024 * 1024;
                          size_t bytes = 0;
                          const auto charge = [&](size_t count) {
                            if (count > budget - bytes) return false;
                            bytes += count;
                            return true;
                          };
                          if (replay_layer->base_deltas || replay_layer->base_verts_num ||
                              !replay_layer->disps || replay_layer->grids_num != mesh.corners_num ||
                              !charge(size_t(replay_layer->grids_num) * sizeof(MDisps)) ||
                              !charge(size_t(replay_layer->residual_stage_num) *
                                      sizeof(MultiresLayerResidualStage)) ||
                              !charge(stored_axis.size() * sizeof(storage::AxisRecord)))
                            return false;
                          for (int g = 0; g < replay_layer->grids_num; ++g) {
                            const auto &page = replay_layer->disps[g];
                            if (page.disps && (page.level != ccg.level || page.totdisp != area ||
                                MEM_allocN_len(page.disps) < grid_bytes ||
                                !charge(MEM_allocN_len(page.disps)))) return false;
                            if (page.hidden && !charge(MEM_allocN_len(page.hidden))) return false;
                          }
                          auto *snapshot = bke::multires_layers::clone_detached(*replay_layer);
                          if (!snapshot) return false;
                          BLI_SCOPED_DEFER([&]() { bke::multires_layers::destroy_detached(*snapshot); });
                          if (snapshot->sculpt_uid != uid || snapshot->level != ccg.level ||
                              snapshot->grids_num != replay_layer->grids_num ||
                              snapshot->disps == replay_layer->disps || !snapshot->disps ||
                              snapshot->residual_stage == replay_layer->residual_stage ||
                              !bke::multires_layers::residual_stage_valid(*snapshot) ||
                              snapshot->residual_stage_num != replay_layer->residual_stage_num ||
                              std::memcmp(snapshot->residual_stage, replay_layer->residual_stage,
                                  size_t(snapshot->residual_stage_num) *
                                  sizeof(MultiresLayerResidualStage)) != 0) return false;
                          for (int g = 0; g < snapshot->grids_num; ++g) {
                            const auto &src = replay_layer->disps[g], &dst = snapshot->disps[g];
                            if (src.level != dst.level || src.totdisp != dst.totdisp ||
                                bool(src.disps) != bool(dst.disps) ||
                                bool(src.hidden) != bool(dst.hidden)) return false;
                            if (src.disps) {
                              if (src.disps == dst.disps ||
                                  MEM_allocN_len(src.disps) != MEM_allocN_len(dst.disps) ||
                                  std::memcmp(src.disps, dst.disps, MEM_allocN_len(src.disps)) != 0)
                                return false;
                              ++undo_clone_pages;
                            }
                            if (src.hidden && (src.hidden == dst.hidden ||
                                MEM_allocN_len(src.hidden) != MEM_allocN_len(dst.hidden) ||
                                std::memcmp(src.hidden, dst.hidden, MEM_allocN_len(src.hidden)) != 0))
                              return false;
                          }
                          std::vector<storage::AxisRecord> axis_snapshot(stored_axis);
                          /* Resolve the cloned High/Low and copied Axis through
                           * the same UID, without changing the stack links. */
                          const auto exchange_snapshot = [&]() noexcept {
                            std::swap(replay_layer->disps, snapshot->disps);
                            std::swap(replay_layer->residual_stage, snapshot->residual_stage);
                            std::swap(replay_layer->residual_stage_num, snapshot->residual_stage_num);
                            stored_axis.swap(axis_snapshot);
                          };
                          exchange_snapshot();
                          BLI_SCOPED_DEFER([&]() { exchange_snapshot(); });
                          auto restored = bound_reference();
                          if (!restored || restored->positions.size() != n) return false;
                          for (int64_t slot = 0; slot < n; ++slot) {
                            const float3 &expected = exact_view ? exact_view->positions[slot] :
                                raw_allowed.count(Slot(slot)) ? ccg.positions[slot] :
                                                                union_view->positions[slot];
                            undo_clone_mismatch += !finite_exact(restored->positions[slot], expected);
                          }
                          restored.reset();
                          if (undo_clone_mismatch || !undo_clone_pages ||
                              !captured.matches(current_scope())) return false;
                          ++undo_clone_states;
                          return true;
                        };
                        if (std::strcmp(bound_result, "MATCH_PRIVATE") == 0 && !undo_clone_probe())
                          bound_result = "REFUSED_UNDO_CLONE";
                        /* Q08B1a: exercise sparse page-pointer exchange with
                         * actual typed Axis AND Low descriptors. The private
                         * directory keeps its address throughout; only changed
                         * page pointers are exchanged. Existing owners retain
                         * the allocations, so this is not live ownership transfer. */
                        const auto typed_probe = [&]() -> bool {
                          using namespace bke::multires_changes;
                          using bke::multires_transaction::ChannelPlan;
                          constexpr ChannelMask writes = bit(Channel::Positions);
                          constexpr ChannelMask reads = corr::dependencies;
                          constexpr size_t budget = 32 * 1024 * 1024;
                          if (!captured.matches(current_scope()) ||
                              replay_layer->disps != replay_directory.data() ||
                              replay_layer->residual_stage != clone->residual_stage ||
                              bke::multires_layers::axis_stage_present(*replay_layer) ||
                              bke::multires_layers::correction_stage_present(layer))
                            return false;
                          Vector<MultiresLayerAxisStage> dna_axis;
                          for (const auto &r : stored_axis) {
                            MultiresLayerAxisStage item;
                            item.corner_id = r.corner_id;
                            item.sample = int(r.sample);
                            copy_v3_v3(item.high, value(r.expected_high));
                            std::memcpy(&item.tangent_z, &r.tangent_z, sizeof(item.tangent_z));
                            dna_axis.append(item);
                          }
                          auto *axis_owner = MEM_new<MultiresSculptLayer>("RC2 typed Axis owner");
                          if (!axis_owner) return false;
                          BLI_SCOPED_DEFER([&]() { bke::multires_layers::destroy_detached(*axis_owner); });
                          axis_owner->sculpt_uid = uid;
                          axis_owner->level = ccg.level;
                          if (!bke::multires_layers::axis_stage_set_detached(*axis_owner, dna_axis.as_span()) ||
                              !bke::multires_layers::axis_stage_valid(*axis_owner)) return false;
                          std::vector<std::pair<int, Grid *>> pages_to_exchange;
                          for (int g = 0; g < layer.grids_num; ++g) {
                            if (!replay_pages[g]) {
                              if (replay_directory[g].disps != layer.disps[g].disps) return false;
                              continue;
                            }
                            if (replay_directory[g].disps != replay_pages[g] ||
                                replay_directory[g].disps == layer.disps[g].disps ||
                                replay_directory[g].level != layer.disps[g].level ||
                                replay_directory[g].totdisp != layer.disps[g].totdisp) return false;
                            pages_to_exchange.emplace_back(g, layer.disps[g].disps);
                          }
                          if (pages_to_exchange.empty() || pages_to_exchange.size() != replay_page_count)
                            return false;
                          MultiresLayerResidualStage *other_low = nullptr;
                          int other_low_num = 0;
                          bool candidate_installed = true;
                          const auto exchange_pages = [&]() noexcept {
                            for (auto &page : pages_to_exchange)
                              std::swap(replay_directory[page.first].disps, page.second);
                            std::swap(replay_layer->residual_stage, other_low);
                            std::swap(replay_layer->residual_stage_num, other_low_num);
                            candidate_installed = !candidate_installed;
                          };
                          /* The candidate starts with Low attached but Axis is
                           * still in the separate private owner. Swap High and
                           * Low back to before, then install all three together. */
                          exchange_pages();
                          BLI_SCOPED_DEFER([&]() {
                            if (bke::multires_layers::axis_stage_present(*replay_layer)) {
                              std::swap(replay_layer->axis_stage, axis_owner->axis_stage);
                              std::swap(replay_layer->axis_stage_num, axis_owner->axis_stage_num);
                            }
                            if (!candidate_installed) exchange_pages();
                          });
                          const auto exchange = [&]() noexcept {
                            exchange_pages();
                            std::swap(replay_layer->axis_stage, axis_owner->axis_stage);
                            std::swap(replay_layer->axis_stage_num, axis_owner->axis_stage_num);
                          };
                          const auto before_valid = [&]() {
                            if (candidate_installed || replay_layer->disps != replay_directory.data() ||
                                bke::multires_layers::correction_stage_present(*replay_layer) ||
                                other_low != clone->residual_stage ||
                                other_low_num != clone->residual_stage_num ||
                                !bke::multires_layers::axis_stage_valid(*axis_owner) ||
                                axis_owner->axis_stage_num != int(stored_axis.size())) return false;
                            for (const auto &page : pages_to_exchange)
                              if (replay_directory[page.first].disps != layer.disps[page.first].disps ||
                                  page.second != replay_pages[page.first]) return false;
                            return true;
                          };
                          if (!before_valid()) return false;
                          auto before = multires_perf06_full_reference(mesh, replay_mmd, ccg);
                          if (!before || before->positions.size() != n) return false;
                          Array<float3> before_positions = std::move(before->positions);
                          before.reset();
                          auto revisions = captured.revisions;
                          const auto prepare = [&](ChannelPlan &plan) {
                            return plan.reserve(Channel::Positions, pages_to_exchange.size(), grid_bytes) &&
                                   plan.reserve(Channel::Positions, stored_axis.size(),
                                                sizeof(MultiresLayerAxisStage)) &&
                                   plan.reserve(Channel::Positions, stored.size(),
                                                sizeof(MultiresLayerResidualStage)) &&
                                   plan.prepared(Channel::Positions, true) &&
                                   plan.seal(captured.ticket.owner, revisions,
                                             captured.matches(current_scope()));
                          };
                          ChannelPlan abort(budget, captured.ticket.owner, revisions, writes, reads);
                          if (!prepare(abort) || !abort.abort() ||
                              abort.publish(captured.ticket.owner, revisions, exchange) ||
                              !before_valid() || !captured.revisions.matches(revisions, writes | reads))
                            return false;
                          ++typed_abort;
                          ChannelPlan forward(budget, captured.ticket.owner, revisions, writes, reads);
                          if (!prepare(forward) ||
                              !forward.publish(captured.ticket.owner, revisions, exchange) ||
                              !candidate_installed || axis_owner->axis_stage ||
                              replay_layer->axis_stage_num != int(stored_axis.size()) ||
                              replay_layer->residual_stage != clone->residual_stage) return false;
                          for (const auto &page : pages_to_exchange) {
                            if (replay_directory[page.first].disps != replay_pages[page.first] ||
                                page.second != layer.disps[page.first].disps) return false;
                          }
                          auto candidate = multires_perf06_full_reference(
                              mesh, replay_mmd, ccg, nullptr, {}, {}, {}, true);
                          if (!candidate || candidate->positions.size() != n) return false;
                          for (int64_t slot = 0; slot < n; ++slot) {
                            const float3 &expected = exact_view ? exact_view->positions[slot] :
                                raw_allowed.count(Slot(slot)) ? ccg.positions[slot] :
                                                                union_view->positions[slot];
                            typed_mismatch += !finite_exact(candidate->positions[slot], expected);
                          }
                          candidate.reset();
                          if (typed_mismatch) return false;
                          /* Typed resolver must refuse a stale High witness
                           * and the non-explicit path must refuse Axis entirely. */
                          auto &first = replay_layer->axis_stage[0];
                          const float saved_high = first.high[0];
                          first.high[0] = saved_high == 0.0f ? 1.0f : 0.0f;
                          const bool stale = !multires_perf06_full_reference(
                              mesh, replay_mmd, ccg, nullptr, {}, {}, {}, true);
                          first.high[0] = saved_high;
                          typed_rejected += stale;
                          typed_rejected += !multires_perf06_full_reference(mesh, replay_mmd, ccg);
                          if (typed_rejected != 2) return false;
                          ++typed_exchange;
                          typed_pages = pages_to_exchange.size();
                          ChannelPlan reverse(budget, captured.ticket.owner, revisions, writes, reads);
                          if (!prepare(reverse) ||
                              !reverse.publish(captured.ticket.owner, revisions, exchange) ||
                              !before_valid()) return false;
                          auto restored = multires_perf06_full_reference(mesh, replay_mmd, ccg);
                          if (!restored || restored->positions.size() != n) return false;
                          for (int64_t slot = 0; slot < n; ++slot)
                            typed_mismatch += !finite_exact(before_positions[slot], restored->positions[slot]);
                          restored.reset();
                          if (typed_mismatch || !captured.matches(current_scope())) return false;
                          ++typed_restore;
                          /* Q08B2/D1b: create a genuinely owned sparse before
                           * frame and candidate. Only affected pages are
                           * duplicated, and the clean directory remains
                           * borrowed read-only. This exercises the reusable
                           * alternate owner, including redo and destruction,
                           * without touching the actual master. */
                          const auto ownership_probe = [&]() -> bool {
                            if (!before_valid() || !grid_bytes ||
                                layer.grids_num <= 0 ||
                                axis_owner->axis_stage_num <= 0 || other_low_num <= 0)
                              return false;
                            /* Account for the new native scratch directory,
                             * both affected page sets and both correction
                             * arrays BEFORE the first allocation. The later
                             * ChannelPlan still independently reserves the
                             * payload exchanged. Existing reference CCGs
                             * and allocator overhead are not this budget. */
                            bke::multires_transaction::Plan allocation_plan(budget);
                            if (!allocation_plan.reserve(size_t(layer.grids_num), sizeof(MDisps)) ||
                                !allocation_plan.reserve(pages_to_exchange.size(), grid_bytes) ||
                                !allocation_plan.reserve(pages_to_exchange.size(), grid_bytes) ||
                                !allocation_plan.reserve(size_t(axis_owner->axis_stage_num),
                                                         sizeof(MultiresLayerAxisStage)) ||
                                !allocation_plan.reserve(size_t(other_low_num),
                                                         sizeof(MultiresLayerResidualStage)) ||
                                !allocation_plan.seal(true))
                              return false;
                            struct PageRelease {
                              void operator()(Grid *p) const noexcept { MEM_delete(p); }
                            };
                            struct AxisRelease {
                              void operator()(MultiresLayerAxisStage *p) const noexcept { MEM_delete(p); }
                            };
                            struct LowRelease {
                              void operator()(MultiresLayerResidualStage *p) const noexcept { MEM_delete(p); }
                            };
                            using bke::multires_transaction::SparseOwnedExchange;
                            using PageSwap = SparseOwnedExchange<Grid, PageRelease>;
                            using AxisSwap = SparseOwnedExchange<MultiresLayerAxisStage, AxisRelease>;
                            using LowSwap = SparseOwnedExchange<MultiresLayerResidualStage, LowRelease>;
                            Array<MDisps> directory(layer.grids_num);
                            std::copy(replay_directory.begin(), replay_directory.end(), directory.begin());
                            /* Null all affected descriptors before any allocation
                             * so cleanup cannot free a borrowed master page. */
                            for (const auto &page : pages_to_exchange)
                              directory[page.first].disps = nullptr;
                            replay_layer->disps = directory.data();
                            BLI_SCOPED_DEFER([&]() {
                              replay_layer->disps = replay_directory.data();
                              for (const auto &page : pages_to_exchange)
                                MEM_SAFE_DELETE(directory[page.first].disps);
                              MEM_SAFE_DELETE(replay_layer->axis_stage);
                              MEM_SAFE_DELETE(replay_layer->residual_stage);
                              replay_layer->axis_stage_num = replay_layer->residual_stage_num = 0;
                            });
                            PageSwap page_swap;
                            AxisSwap axis_swap;
                            LowSwap low_swap;
                            for (const auto &page : pages_to_exchange) {
                              const int g = page.first;
                              if (layer.disps[g].disps) {
                                if (MEM_allocN_len(layer.disps[g].disps) < grid_bytes) return false;
                                auto *copy = MEM_new_array<Grid>(area, "RC2 owned before page");
                                if (!copy) return false;
                                std::memcpy(copy, layer.disps[g].disps, grid_bytes);
                                directory[g].disps = copy;
                              }
                              PageSwap::Pointer next(MEM_new_array<Grid>(area, "RC2 owned next page"));
                              if (!next || !replay_pages[g]) return false;
                              std::memcpy(next.get(), replay_pages[g], grid_bytes);
                              if (!page_swap.add(uint64_t(mmd.sculpt_corner_ids[g]),
                                                 directory[g].disps, next)) return false;
                            }
                            int axis_count = axis_owner->axis_stage_num;
                            int low_count = other_low_num;
                            if (axis_count <= 0 || low_count <= 0) return false;
                            AxisSwap::Pointer next_axis(MEM_new_array<MultiresLayerAxisStage>(
                                axis_count, "RC2 owned next Axis"));
                            LowSwap::Pointer next_low(MEM_new_array<MultiresLayerResidualStage>(
                                low_count, "RC2 owned next Low"));
                            if (!next_axis || !next_low) return false;
                            std::memcpy(next_axis.get(), axis_owner->axis_stage,
                                        size_t(axis_count) * sizeof(MultiresLayerAxisStage));
                            std::memcpy(next_low.get(), other_low,
                                        size_t(low_count) * sizeof(MultiresLayerResidualStage));
                            if (!axis_swap.add(replay_layer->axis_stage, next_axis) ||
                                !low_swap.add(replay_layer->residual_stage, next_low) ||
                                !page_swap.seal() || !axis_swap.seal() || !low_swap.seal()) return false;
                            auto owned_revisions = captured.revisions;
                            const auto publish = [&]() {
                              ChannelPlan plan(budget, captured.ticket.owner, owned_revisions, writes, reads);
                              return plan.reserve(Channel::Positions, page_swap.size() * 2, grid_bytes) &&
                                     plan.reserve(Channel::Positions, stored_axis.size(),
                                                  sizeof(MultiresLayerAxisStage)) &&
                                     plan.reserve(Channel::Positions, stored.size(),
                                                  sizeof(MultiresLayerResidualStage)) &&
                                     plan.prepared(Channel::Positions, page_swap.ready() &&
                                                   axis_swap.ready() && low_swap.ready()) &&
                                     plan.seal(captured.ticket.owner, owned_revisions,
                                               captured.matches(current_scope())) &&
                                     plan.publish(captured.ticket.owner, owned_revisions, [&]() noexcept {
                                       page_swap.exchange_unchecked();
                                       axis_swap.exchange_unchecked();
                                       low_swap.exchange_unchecked();
                                       std::swap(replay_layer->axis_stage_num, axis_count);
                                       std::swap(replay_layer->residual_stage_num, low_count);
                                     });
                            };
                            for (int step = 0; step < 3; ++step) {
                              if (step) {
                                /* Reacquire slots only after checking the real
                                 * master scope. Never carry the previous raw
                                 * slot binding across a reconstructed view. */
                                if (!captured.matches(current_scope()) ||
                                    !page_swap.rebind([&](uint64_t key) -> Grid ** {
                                      if (key > uint64_t(std::numeric_limits<int>::max())) return nullptr;
                                      const auto it = corner_grid.find(int(key));
                                      if (it == corner_grid.end()) return nullptr;
                                      return &directory[it->second].disps;
                                    }) ||
                                    !axis_swap.rebind([&](uint64_t key) -> MultiresLayerAxisStage ** {
                                      return key == 0 ? &replay_layer->axis_stage : nullptr;
                                    }) ||
                                    !low_swap.rebind([&](uint64_t key) -> MultiresLayerResidualStage ** {
                                      return key == 0 ? &replay_layer->residual_stage : nullptr;
                                    })) return false;
                              }
                              if (!publish()) return false;
                              const bool forward_state = step != 1;
                              auto view = multires_perf06_full_reference(
                                  mesh, replay_mmd, ccg, nullptr, {}, {}, {}, forward_state);
                              if (!view || view->positions.size() != n) return false;
                              for (int64_t slot = 0; slot < n; ++slot) {
                                const float3 &expected = !forward_state ? before_positions[slot] :
                                    exact_view ? exact_view->positions[slot] :
                                    raw_allowed.count(Slot(slot)) ? ccg.positions[slot] :
                                                                    union_view->positions[slot];
                                owned_mismatch += !finite_exact(expected, view->positions[slot]);
                              }
                              view.reset();
                              page_swap.release_binding();
                              axis_swap.release_binding();
                              low_swap.release_binding();
                              if (owned_mismatch || page_swap.ready() ||
                                  axis_swap.ready() || low_swap.ready()) return false;
                              ++owned_states;
                            }
                            owned_pages = page_swap.size();
                            return captured.matches(current_scope());
                          };
                          return ownership_probe();
                        };
                        if (std::strcmp(bound_result, "MATCH_PRIVATE") == 0 && !typed_probe())
                          bound_result = "REFUSED_TYPED_EXCHANGE";
                        /* Q07C/D: an accepted original-state tangent-low candidate
                         * is necessary but not sufficient for layer semantics.
                         * Probe only CURRENT here; historical still exercises
                         * the independent original-state reconstruction above.
                         * All descriptors and pages mutated below are private.
                         * No raw target override or re-solving at new weights. */
                        if (historical) {
                          tangent_controls_result = "HISTORICAL_ONLY";
                          if (std::strcmp(bound_result, "MATCH_PRIVATE") == 0) {
                            joint_candidate_low = std::move(stored);
                            joint_candidate_axis = std::move(stored_axis);
                          }
                          return "MATCH_PRIVATE";
                        }
                        const auto controls = [&]() -> const char * {
                          const float original_strength = replay_layer->strength;
                          const int original_flag = replay_layer->flag;
                          const auto restore_order = [&]() {
                            for (int j = 0; j < replay_stack.size(); ++j) {
                              replay_stack[j].prev = j ? &replay_stack[j - 1] : nullptr;
                              replay_stack[j].next = j + 1 < replay_stack.size() ?
                                                         &replay_stack[j + 1] : nullptr;
                            }
                            replay_mmd.sculpt_layers.first = &replay_stack.first();
                            replay_mmd.sculpt_layers.last = &replay_stack.last();
                          };
                          BLI_SCOPED_DEFER([&]() {
                            replay_layer->strength = original_strength;
                            replay_layer->flag = original_flag;
                            restore_order();
                          });
                          /* Independently census ALL raw readers, then use
                           * global six-stage forward propagation. A raw seed
                           * is not a final output footprint. */
                          std::unordered_set<Slot> closure;
                          auto census = multires_perf06_full_reference(
                              mesh, replay_mmd, ccg, replay_layer, replay_axis.as_span());
                          if (!census || !census->subdiv) return "REBUILD_FAILED";
                          const Span<int> offsets = bke::subdiv::face_ptex_offset_get(census->subdiv);
                          for (int64_t slot = 0; slot < n; ++slot) {
                            int ptex;
                            float u, v;
                            std::array<uint64_t, 4> reads{};
                            int count = 0;
                            if (!multires_perf06_raw_coordinates(
                                    ccg, mesh.faces(), offsets, Slot(slot), ptex, u, v) ||
                                !bke::subdiv::displacement_raw_read_slots_rc2(
                                    *census->subdiv, replay_directory.data(), ptex, u, v,
                                    reads, count)) return "REFUSED_DEPENDENCY";
                            for (int j = 0; j < count; ++j) {
                              const auto found = std::lower_bound(low.begin(), low.end(), reads[j],
                                  [](const Low &a, uint64_t key) { return a.slot < key; });
                              if (found != low.end() && found->slot == reads[j]) closure.insert(Slot(slot));
                            }
                          }
                          census.reset();
                          if (closure.empty() || !Plan::forward_closure_global(
                                  uint64_t(n), closure,
                                  [&](int stage, const auto &add) {
                                    return multires_perf06_enumerate_seam_stage(
                                        ccg, mesh.faces(), stage, add);
                                  })) return "REFUSED_DEPENDENCY";
                          tangent_closure = closure.size();
                          /* All comparisons are against the high path at the
                           * SAME altered state, not the original sculpt target.
                           * Inactive layers suppress both axis and low terms.
                           * This tests policy as well as native active weighting,
                           * not an ability to reuse a fixed-state raw override. */
                          const auto compare_state = [&](bool effective) {
                            if (bke::multires_layers::is_effective(*replay_layer) != effective)
                              return false;
                            const Span<bke::subdiv::MultiresAxisCorrection> axis =
                                effective ? replay_axis.as_span() :
                                            Span<bke::subdiv::MultiresAxisCorrection>();
                            const Span<Low> terms = effective ? Span<Low>(low.data(), low.size()) :
                                                              Span<Low>();
                            auto high = multires_perf06_full_reference(
                                mesh, replay_mmd, ccg, replay_layer, axis);
                            if (!high || high->positions.size() != n) return false;
                            Array<float3> high_positions = std::move(high->positions);
                            high.reset();
                            auto compensated = multires_perf06_full_reference(
                                mesh, replay_mmd, ccg, replay_layer, axis, {}, terms);
                            if (!compensated || compensated->positions.size() != n) return false;
                            /* Independent original single-layer oracle at this
                             * exact control state; bound records remain attached
                             * even when the owner is ineffective. */
                            if (!compare_bound(*compensated)) bound_result = "REFUSED_BINDING";
                            else if (bound_mismatch) bound_result = "MISMATCH";
                            for (int64_t slot = 0; slot < n; ++slot) {
                              const auto &a = high_positions[slot], &b = compensated->positions[slot];
                              if (!finite_exact(a, a) || !finite_exact(b, b)) {
                                ++tangent_controls_nonfinite;
                                continue;
                              }
                              if (finite_exact(a, b)) continue;
                              ++tangent_controls_changed;
                              tangent_controls_inactive += !effective;
                              tangent_controls_outside += !closure.count(Slot(slot));
                              const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
                              const bool hidden = !ccg.grid_hidden.is_empty() &&
                                                   bool(ccg.grid_hidden[slot / area][slot % area]);
                              tangent_controls_protected += hidden || mask == 1.0f;
                            }
                            ++tangent_controls_states;
                            return true;
                          };
                          const std::array<float, 5> weights{
                              0.0f, 5.0e-7f, original_strength,
                              -std::abs(original_strength), original_strength * 0.5f};
                          for (size_t j = 0; j < weights.size(); ++j) {
                            replay_layer->strength = weights[j];
                            replay_layer->flag = j == 2 ? original_flag & ~MULTIRES_SCULPT_LAYER_VISIBLE :
                                                          original_flag;
                            if (!compare_state(j >= 3)) return "REBUILD_FAILED";
                          }
                          replay_layer->strength = original_strength;
                          replay_layer->flag = original_flag;
                          /* Select an effective non-active layer with actual
                           * materialized data at one low writer. No invented
                           * overlap or newly materialized persistent storage. */
                          MultiresSculptLayer *other = nullptr;
                          Slot overlap_slot = 0;
                          for (auto &entry : replay_stack) {
                            if (&entry == replay_layer || !bke::multires_layers::is_effective(entry) ||
                                !entry.disps || entry.level != mmd.totlvl ||
                                entry.grids_num != layer.grids_num) continue;
                            for (const auto &term : low) {
                              const auto &grid = entry.disps[term.slot / area];
                              if (grid.disps && grid.level == mmd.totlvl && grid.totdisp == area &&
                                  finite_exact(float3(grid.disps[term.slot % area]),
                                               float3(grid.disps[term.slot % area]))) {
                                other = &entry;
                                overlap_slot = term.slot;
                                break;
                              }
                            }
                            if (other) break;
                          }
                          if (!other) return "NO_OVERLAP_LAYER";
                          /* Second layer witness: actual materialized sample in
                           * the same reader closure. Independently validate the
                           * second owner's high bits and identity; exercise group
                           * suppression against the original explicit lane.
                           * Synthetic low is deliberately larger than rounding
                           * noise, so a no-op cannot pass as multi-layer coverage. */
                          const auto multi = [&]() -> bool {
                            if (bke::multires_layers::residual_stage_present(*other)) return false;
                            const int g = int(overlap_slot / area), i = int(overlap_slot % area);
                            const int other_uid = other->sculpt_uid;
                            const int high_water = replay_mmd.sculpt_layer_uid_high_water;
                            std::vector<int> live_ids;
                            for (const auto &item : replay_mmd.sculpt_layers)
                              live_ids.push_back(item.sculpt_uid);
                            const auto id_audit = storage::inspect_ids(std::move(live_ids), high_water);
                            const int fresh = other_uid ? other_uid : storage::next_id(id_audit);
                            if (!id_audit.valid || fresh <= 0) return false;
                            MultiresLayerResidualStage record;
                            record.corner_id = mmd.sculpt_corner_ids[g];
                            record.sample = i;
                            std::memcpy(record.high, other->disps[g].disps[i], sizeof(record.high));
                            record.low[2] = 1.0e-5f;
                            auto *stage = MEM_new<MultiresSculptLayer>("RC2 bound second stage");
                            if (!stage) return false;
                            BLI_SCOPED_DEFER([&]() { bke::multires_layers::destroy_detached(*stage); });
                            stage->sculpt_uid = fresh;
                            stage->level = ccg.level;
                            if (!bke::multires_layers::residual_stage_set_detached(
                                    *stage, Span<MultiresLayerResidualStage>(&record, 1))) return false;
                            auto single = multires_perf06_full_reference(
                                mesh, replay_mmd, ccg, replay_layer, replay_axis.as_span(), {},
                                Span<Low>(low.data(), low.size()));
                            if (!single || single->positions.size() != n) return false;
                            Array<float3> single_positions = std::move(single->positions);
                            single.reset();
                            const int original_group_flag = other->group_flag;
                            const int original_group_id = other->group_id;
                            const int original_flag = other->flag;
                            const int original_recording = replay_mmd.sculpt_layer_recording;
                            other->sculpt_uid = fresh;
                            replay_mmd.sculpt_layer_uid_high_water = std::max(high_water, fresh);
                            other->residual_stage = stage->residual_stage;
                            other->residual_stage_num = stage->residual_stage_num;
                            BLI_SCOPED_DEFER([&]() {
                              other->residual_stage = nullptr;
                              other->residual_stage_num = 0;
                              other->sculpt_uid = other_uid;
                              other->group_flag = original_group_flag;
                              other->group_id = original_group_id;
                              other->flag = original_flag;
                              replay_mmd.sculpt_layer_recording = original_recording;
                              replay_mmd.sculpt_layer_uid_high_water = high_water;
                            });
                            auto combined = bound_reference();
                            if (!combined || !combined->subdiv || combined->positions.size() != n)
                              return false;
                            bool second_bound = false;
                            for (const auto &r : combined->subdiv->rc2_bound_residuals)
                              second_bound |= r.directory == other->disps;
                            if (!second_bound) return false;
                            /* Q07F6a: unindexed raw numerical oracle. Enumerate
                             * the original input terms, not bound records or
                             * PTEX ranges. Native reader order and linear
                             * response are shared primitives; accumulation and
                             * final rounding are independent of eval_final_point.
                             * Compare all raw CCG coordinates before stitching. */
                            const auto oracle_offsets = bke::subdiv::face_ptex_offset_get(combined->subdiv);
                            for (int64_t slot = 0; slot < n; ++slot) {
                              int ptex;
                              float u, v;
                              if (!multires_perf06_raw_coordinates(ccg, mesh.faces(), oracle_offsets,
                                      Slot(slot), ptex, u, v)) return false;
                              float3 limit, du, dv, displacement;
                              bke::subdiv::eval_limit_point_and_derivatives(
                                  combined->subdiv, ptex, u, v, limit, du, dv);
                              bke::subdiv::eval_displacement(
                                  combined->subdiv, ptex, u, v, du, dv, displacement);
                              std::array<double, 3> sum{};
                              bool first_read = false, second_read = false;
                              for (const auto &entry : replay_mmd.sculpt_layers) {
                                if (&entry != replay_layer && &entry != other) continue;
                                std::array<uint64_t, 4> readers{};
                                int count = 0;
                                if (!bke::subdiv::displacement_raw_read_slots_rc2(
                                        *combined->subdiv, entry.disps, ptex, u, v, readers, count))
                                  return false;
                                for (int j = 0; j < count; ++j) {
                                  const uint64_t writer = readers[j];
                                  float3 term(0.0f);
                                  if (&entry == replay_layer) {
                                    for (const auto &input : low) {
                                      if (input.slot == writer) {
                                        term = input.low;
                                        first_read = true;
                                        break;
                                      }
                                    }
                                  }
                                  else if (writer == overlap_slot) {
                                    term = float3(record.low);
                                    second_read = true;
                                  }
                                  for (int axis = 0; axis < 3; ++axis) {
                                    if (term[axis] == 0.0f) continue;
                                    float3 response;
                                    if (!bke::subdiv::displacement_raw_layer_response_stable01(
                                            *combined->subdiv, entry.disps, ptex, u, v,
                                            int(writer / area), int(writer % area), axis, response))
                                      return false;
                                    for (int a = 0; a < 3; ++a)
                                      sum[a] += double(term[axis]) * double(response[a]);
                                  }
                                }
                              }
                              float3 expected = limit + displacement;
                              for (int a = 0; a < 3; ++a) {
                                if (sum[a] != 0.0)
                                  expected[a] = float((double(limit[a]) + double(displacement[a])) + sum[a]);
                              }
                              const auto actual = bke::subdiv::eval_final_point(
                                  combined->subdiv, ptex, u, v);
                              ++multi_oracle_samples;
                              multi_oracle_overlap += first_read && second_read;
                              multi_oracle_mismatch += !finite_exact(expected, actual);
                            }
                            if (multi_oracle_mismatch || !multi_oracle_overlap ||
                                multi_oracle_samples != uint64_t(n)) return false;
                            for (int64_t slot = 0; slot < n; ++slot) {
                              const auto &a = single_positions[slot], &b = combined->positions[slot];
                              if (!finite_exact(b, b)) return false;
                              if (finite_exact(a, b)) continue;
                              ++bound_multi_changed;
                              bound_multi_outside += !closure.count(Slot(slot));
                              const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
                              const bool hidden = !ccg.grid_hidden.is_empty() &&
                                                   bool(ccg.grid_hidden[slot / area][slot % area]);
                              bound_multi_protected += hidden || mask == 1.0f;
                            }
                            combined.reset();
                            single_positions = {};
                            /* Reject a stale high witness, a duplicate UID and
                             * an invalid corner without making any geometry. */
                            auto &probe = stage->residual_stage[0];
                            const float saved_high = probe.high[0];
                            probe.high[0] = saved_high == 0.0f ? 1.0f : 0.0f;
                            bound_multi_rejected += !bound_reference();
                            probe.high[0] = saved_high;
                            other->sculpt_uid = uid;
                            bound_multi_rejected += !bound_reference();
                            other->sculpt_uid = fresh;
                            const int corner = probe.corner_id;
                            probe.corner_id = 0;
                            bound_multi_rejected += !bound_reference();
                            probe.corner_id = corner;
                            /* Exercise the actual group toggle on a private,
                             * isolated temporary group, not just its UI flag:
                             * the native evaluator consults layer visibility. */
                            int group_id = 1;
                            for (const auto &entry : replay_mmd.sculpt_layers) {
                              if (entry.group_id == std::numeric_limits<int>::max()) return false;
                              group_id = std::max(group_id, entry.group_id + 1);
                            }
                            other->group_id = group_id;
                            other->group_flag &= ~MULTIRES_SCULPT_LAYER_GROUP_HIDDEN;
                            if (!bke::multires_layers::group_toggle_visibility(replay_mmd, group_id) ||
                                bke::multires_layers::is_effective(*other)) return false;
                            auto hidden_single = multires_perf06_full_reference(
                                mesh, replay_mmd, ccg, replay_layer, replay_axis.as_span(), {},
                                Span<Low>(low.data(), low.size()));
                            auto hidden_bound = bound_reference();
                            if (!hidden_single || !hidden_bound || !hidden_bound->subdiv ||
                                hidden_single->positions.size() != n || hidden_bound->positions.size() != n)
                              return false;
                            for (const auto &r : hidden_bound->subdiv->rc2_bound_residuals)
                              if (r.directory == other->disps) return false;
                            for (int64_t slot = 0; slot < n; ++slot)
                              bound_multi_hidden_mismatch += !finite_exact(
                                  hidden_single->positions[slot], hidden_bound->positions[slot]);
                            return true;
                          };
                          if (std::strcmp(bound_result, "MATCH_PRIVATE") == 0) {
                            if (!multi()) bound_result = "REFUSED_MULTI";
                            else if (!bound_multi_changed || bound_multi_outside ||
                                     bound_multi_protected || bound_multi_hidden_mismatch ||
                                     bound_multi_rejected != 3) bound_result = "MULTI_MISMATCH";
                          }
                          {
                            const float other_strength = other->strength;
                            BLI_SCOPED_DEFER([&]() { other->strength = other_strength; });
                            other->strength = 0.0f;
                            if (!compare_state(true)) return "REBUILD_FAILED";
                          }
                          /* Reorder the private stack without moving any
                           * descriptors or changing the active pointer. */
                          for (int j = 0; j < replay_stack.size(); ++j) {
                            replay_stack[j].prev = j + 1 < replay_stack.size() ?
                                                       &replay_stack[j + 1] : nullptr;
                            replay_stack[j].next = j ? &replay_stack[j - 1] : nullptr;
                          }
                          replay_mmd.sculpt_layers.first = &replay_stack.last();
                          replay_mmd.sculpt_layers.last = &replay_stack.first();
                          /* Active ordinal is part of the private recipe. */
                          const int original_active = replay_mmd.sculpt_layer_active;
                          {
                            BLI_SCOPED_DEFER([&]() {
                              replay_mmd.sculpt_layer_active = original_active;
                              restore_order();
                            });
                            replay_mmd.sculpt_layer_active =
                                int(replay_stack.size()) - 1 - int(replay_layer - replay_stack.data());
                            if (!compare_state(true)) return "REBUILD_FAILED";
                          }
                          /* Overlap: one independent private page in another
                           * layer, at an existing low writer. Prove actual
                           * exercise by measuring the high path before/after.
                           * Never write to the original layer directory. */
                          {
                            const int g = int(overlap_slot / area), i = int(overlap_slot % area);
                            if (grid_bytes > 16ULL * 1024 * 1024) return "REFUSED_SCOPE";
                            auto before_overlap = multires_perf06_full_reference(
                                mesh, replay_mmd, ccg, replay_layer, replay_axis.as_span());
                            if (!before_overlap || before_overlap->positions.size() != n)
                              return "REBUILD_FAILED";
                            Array<float3> before_positions = std::move(before_overlap->positions);
                            before_overlap.reset();
                            Array<MDisps> other_directory(other->grids_num);
                            std::copy(other->disps, other->disps + other->grids_num, other_directory.begin());
                            Grid *page = MEM_new_array_zeroed<Grid>(area, "Q07 private overlap");
                            if (!page) return "REBUILD_FAILED";
                            MDisps *previous = other->disps;
                            BLI_SCOPED_DEFER([&]() {
                              other->disps = previous;
                              MEM_SAFE_DELETE(page);
                            });
                            std::memcpy(page, previous[g].disps, grid_bytes);
                            const float old = page[i][2];
                            const float next = old + 1.0e-4f;
                            if (!std::isfinite(next) || next == old) return "NO_OVERLAP_EFFECT";
                            page[i][2] = next;
                            other_directory[g].disps = page;
                            other->disps = other_directory.data();
                            auto changed = multires_perf06_full_reference(
                                mesh, replay_mmd, ccg, replay_layer, replay_axis.as_span());
                            if (!changed || changed->positions.size() != n) return "REBUILD_FAILED";
                            for (Slot slot : closure) {
                              if (!finite_exact(before_positions[int64_t(slot)],
                                                changed->positions[int64_t(slot)]))
                                ++tangent_overlap_changed;
                            }
                            changed.reset();
                            before_positions = {};
                            if (!tangent_overlap_changed) return "NO_OVERLAP_EFFECT";
                            if (!compare_state(true)) return "REBUILD_FAILED";
                          }
                          auto restored = multires_perf06_full_reference(
                              mesh, replay_mmd, ccg, replay_layer, replay_axis.as_span(), {},
                              Span<Low>(low.data(), low.size()));
                          if (!restored || restored->positions.size() != n) return "REBUILD_FAILED";
                          for (int64_t slot = 0; slot < n; ++slot) {
                            const float3 &expected = raw_allowed.count(Slot(slot)) ?
                                ccg.positions[slot] : union_view->positions[slot];
                            tangent_controls_restore += !finite_exact(expected, restored->positions[slot]);
                          }
                          return tangent_controls_outside || tangent_controls_protected ||
                                         tangent_controls_inactive || tangent_controls_nonfinite ||
                                         tangent_controls_restore ?
                                     "MISMATCH" : "MATCH_PRIVATE";
                        };
                        tangent_controls_result = controls();
                        if (std::strcmp(tangent_controls_result, "MATCH_PRIVATE") == 0 &&
                            std::strcmp(bound_result, "MATCH_PRIVATE") == 0 &&
                            bound_states == 9) {
                          joint_candidate_low = std::move(stored);
                            joint_candidate_axis = std::move(stored_axis);
                        }
                        return "MATCH_PRIVATE";
                      };
                      tangent_low_result = solve();
                    }
                    if (std::strcmp(tangent_low_result, "MATCH_PRIVATE") != 0) {
                      tangent_controls_result = "NOT_ADMITTED";
                    }
                    detail = "weight_semantics";
                    if (!historical) {
                      const float original_strength = replay_layer->strength;
                      const int original_flag = replay_layer->flag;
                      const std::array<float, 4> weights{
                          0.0f, 5.0e-7f, original_strength, -std::abs(original_strength)};
                      const auto set_payload = [&](bool proposed) {
                        /* Resolve and check all records before writing any
                         * bytes, even though all destinations are private. */
                        for (const auto &row : rows) {
                          if (row.key.domain != corr::Domain::Payload) continue;
                          const int g = corner_grid.at(row.key.corner);
                          const int i = int(row.key.sample);
                          if (!replay_pages[g] ||
                              !finite_exact(float3(replay_pages[g][i]),
                                            value(proposed ? row.expected : row.proposed)))
                            return false;
                        }
                        for (const auto &row : rows) {
                          if (row.key.domain != corr::Domain::Payload) continue;
                          const int g = corner_grid.at(row.key.corner);
                          copy_v3_v3(replay_pages[g][int(row.key.sample)],
                                     value(proposed ? row.proposed : row.expected));
                        }
                        return true;
                      };
                      for (size_t j = 0; j < weights.size(); ++j) {
                        replay_layer->strength = weights[j];
                        replay_layer->flag = j == 2 ? original_flag & ~MULTIRES_SCULPT_LAYER_VISIBLE :
                                                      original_flag;
                        const bool effective = bke::multires_layers::is_effective(*replay_layer);
                        if (effective != (j == 3)) {
                          ++semantic_failures;
                          return false;
                        }
                        const Span<bke::subdiv::MultiresAxisCorrection> weight_axis =
                            effective ? replay_axis.as_span() :
                                        Span<bke::subdiv::MultiresAxisCorrection>();
                        auto weighted = multires_perf06_full_reference(
                            mesh, replay_mmd, ccg, replay_layer, weight_axis);
                        if (!weighted || weighted->positions.size() != n) {
                          ++semantic_failures;
                          return false;
                        }
                        /* Retain numeric positions only, not the evaluator. */
                        Array<float3> weighted_positions = std::move(weighted->positions);
                        weighted.reset();
                        if (!set_payload(false)) {
                          ++semantic_failures;
                          return false;
                        }
                        auto baseline = multires_perf06_full_reference(mesh, replay_mmd, ccg);
                        if (!baseline || baseline->positions.size() != n) {
                          ++semantic_failures;
                          return false;
                        }
                        Metrics weight_delta;
                        for (int64_t slot = 0; slot < n; ++slot) {
                          weight_delta.add(baseline->positions[slot], weighted_positions[slot]);
                        }
                        baseline.reset();
                        if (!set_payload(true)) {
                          ++semantic_failures;
                          return false;
                        }
                        ++semantic_states;
                        semantic_changed[j] = weight_delta.bit_changed;
                        if (!weight_delta.comparable() || (!effective && weight_delta.bit_changed)) {
                          ++semantic_failures;
                          return false;
                        }
                      }
                      detail = "restore_semantics";
                      replay_layer->strength = original_strength;
                      replay_layer->flag = original_flag;
                      /* Restoration must recover the previously accepted
                       * full result with the original fixed-state raw terms. */
                      auto restored = multires_perf06_full_reference(
                          mesh, replay_mmd, ccg, replay_layer, replay_axis.as_span(),
                          Span<RawCorrection>(replay_raw.data(), replay_raw.size()));
                      if (!restored || restored->positions.size() != n) {
                        ++semantic_failures;
                        return false;
                      }
                      for (int64_t slot = 0; slot < n; ++slot) {
                        const float3 &expected = raw_allowed.count(Slot(slot)) ?
                            ccg.positions[slot] : union_view->positions[slot];
                        mismatch += !finite_exact(expected, restored->positions[slot]);
                      }
                      if (mismatch) {
                        ++semantic_failures;
                        return false;
                      }
                    }
                    if (!joint_candidate_low.empty()) {
                      if (!candidate_pages.empty() || !captured.matches(current_scope()) ||
                          joint_candidate_axis.empty() || !replay_page_count) return false;
                      candidate_pages.reserve(replay_page_count);
                      for (int g = 0; g < layer.grids_num; ++g) {
                        if (!replay_pages[g]) continue;
                        if (replay_directory[g].disps != replay_pages[g] ||
                            replay_pages[g] == layer.disps[g].disps) return false;
                        HandoffPage page(replay_pages[g]);
                        replay_pages[g] = nullptr;
                        candidate_pages.emplace_back(mmd.sculpt_corner_ids[g], std::move(page));
                      }
                      if (candidate_pages.size() != replay_page_count) return false;
                      std::sort(candidate_pages.begin(), candidate_pages.end(),
                                [](const auto &a, const auto &b) { return a.first < b.first; });
                    }
                    return true;
                  };
                  const auto result = registry.prepare(captured, records, corr::Registry::default_budget,
                                                       verify, current_scope);
                  if (result != corr::Result::Prepared) {
                    return result == corr::Result::Stale ? "STALE" :
                           result == corr::Result::Unverified ? "UNVERIFIED" : "REFUSED_REGISTRY";
                  }
                  detail = "copy_evidence";
                  std::vector<corr::Record> copy;
                  if (!registry.copy_evidence(current_scope(), copy) ||
                      copy.size() != records.size()) return "STALE";
                  /* Q06I: exercise the existing channel transaction contract
                   * with an owned evidence buffer and a private revision copy.
                   * Never touch the real master revisions or native pointers.
                   * A stale plan must refuse before its exchange callback. */
                  using namespace bke::multires_changes;
                  using bke::multires_transaction::ChannelPlan;
                  constexpr ChannelMask writes = bit(Channel::Positions);
                  constexpr ChannelMask reads = corr::dependencies;
                  detail = "private_transaction";
                  auto private_revisions = captured.revisions;
                  std::vector<corr::Record> exchanged;
                  ChannelPlan plan(corr::Registry::default_budget, captured.ticket.owner,
                                   private_revisions, writes, reads);
                  if (!plan.reserve(Channel::Positions, copy.size(), sizeof(corr::Record)) ||
                      !plan.prepared(Channel::Positions, true) ||
                      !plan.seal(captured.ticket.owner, private_revisions,
                                 captured.matches(current_scope()))) return "REFUSED_TRANSACTION";
                  if (!plan.publish(captured.ticket.owner, private_revisions, [&]() noexcept {
                        exchanged.swap(copy);
                      }) || exchanged.size() != records.size() || !copy.empty())
                    return "REFUSED_TRANSACTION";
                  ++private_exchange;
                  ChannelPlan stale(corr::Registry::default_budget, captured.ticket.owner,
                                    private_revisions, writes, reads);
                  if (!stale.reserve(Channel::Positions, 0, sizeof(corr::Record)) ||
                      !stale.prepared(Channel::Positions, true) ||
                      !stale.seal(captured.ticket.owner, private_revisions, true) ||
                      !private_revisions.notify(bit(Channel::Masks))) return "REFUSED_TRANSACTION";
                  bool called = false;
                  if (stale.publish(captured.ticket.owner, private_revisions,
                                    [&]() noexcept { called = true; }) || called)
                    return "REFUSED_TRANSACTION";
                  ++stale_refused;
                  /* Q07F: exercise a single private Positions transaction for
                   * the already verified high/axis evidence and owned low
                   * records. RawPosition is an oracle, never a layer term.
                   * This is a record exchange, NOT native page publication. */
                  if (!joint_candidate_low.empty()) {
                    std::vector<corr::Record> high;
                    for (const auto &row : exchanged) {
                      if (row.key.domain == corr::Domain::Payload) high.push_back(row);
                    }
                    if (high.size() != payload_count ||
                        joint_candidate_axis.size() != tangent_count || axis_rejected != 3 ||
                        carry_private != 2 ||
                        joint_candidate_low.size() != tangent_low_writers ||
                        !captured.matches(current_scope())) return "REFUSED_TRANSACTION";
                    auto joint_revisions = captured.revisions;
                    const auto prepare_joint = [&](ChannelPlan &joint) {
                      return joint.reserve(Channel::Positions, high.size(), sizeof(corr::Record)) &&
                             joint.reserve(Channel::Positions, joint_candidate_axis.size(),
                                 sizeof(bke::multires_layer_residual::AxisRecord)) &&
                             joint.reserve(Channel::Positions, joint_candidate_low.size(),
                                 sizeof(bke::multires_layer_residual::Record)) &&
                             joint.prepared(Channel::Positions, true) &&
                             joint.seal(captured.ticket.owner, joint_revisions,
                                        captured.matches(current_scope()));
                    };
                    ChannelPlan aborted(corr::Registry::default_budget, captured.ticket.owner,
                                        joint_revisions, writes, reads);
                    if (!prepare_joint(aborted) || !aborted.abort()) return "REFUSED_TRANSACTION";
                    bool joint_called = false;
                    if (aborted.publish(captured.ticket.owner, joint_revisions,
                                        [&]() noexcept { joint_called = true; }) || joint_called ||
                        !captured.revisions.matches(joint_revisions, reads | writes))
                      return "REFUSED_TRANSACTION";
                    ++joint_abort;
                    ChannelPlan joint(corr::Registry::default_budget, captured.ticket.owner,
                                      joint_revisions, writes, reads);
                    if (!prepare_joint(joint)) return "REFUSED_TRANSACTION";
                    std::vector<corr::Record> owned_high;
                    std::vector<bke::multires_layer_residual::AxisRecord> owned_axis;
                    std::vector<bke::multires_layer_residual::Record> owned_low;
                    if (!joint.publish(captured.ticket.owner, joint_revisions, [&]() noexcept {
                          owned_high.swap(high);
                          owned_axis.swap(joint_candidate_axis);
                          owned_low.swap(joint_candidate_low);
                        }) || !high.empty() || !joint_candidate_axis.empty() ||
                        !joint_candidate_low.empty() || owned_high.size() != payload_count ||
                        owned_axis.size() != tangent_count || owned_low.size() != tangent_low_writers)
                      return "REFUSED_TRANSACTION";
                    joint_axis = owned_axis.size();
                    joint_high_axis = owned_high.size() + joint_axis;
                    joint_low = owned_low.size();
                    ++joint_exchange;
                    /* Reconstruct after the verifier's directory and staging
                     * owners have died. No additional High page copies.
                     * Private candidate only, never a master publication. */
                    detail = "owned_candidate_handoff";
                    if (!captured.matches(current_scope()) ||
                        candidate_pages.size() != replay_page_count ||
                        owned_axis.empty() || owned_low.empty()) return "REFUSED_TRANSACTION";
                    namespace storage = bke::multires_layer_residual;
                    const int uid = owned_low.front().layer_uid;
                    if (uid <= 0 || (layer.sculpt_uid && uid != layer.sculpt_uid) ||
                        bke::multires_layers::correction_stage_present(layer))
                      return "REFUSED_TRANSACTION";
                    Array<MDisps> handoff_directory(layer.grids_num);
                    std::copy(layer.disps, layer.disps + layer.grids_num, handoff_directory.begin());
                    int last_corner = 0;
                    for (const auto &entry : candidate_pages) {
                      const auto found = corner_grid.find(uint64_t(entry.first));
                      if (entry.first <= last_corner || found == corner_grid.end() ||
                          !entry.second || MEM_allocN_len(entry.second.get()) < grid_bytes)
                        return "REFUSED_TRANSACTION";
                      last_corner = entry.first;
                      auto &dst = handoff_directory[found->second];
                      if (dst.level != ccg.level || dst.totdisp != area ||
                          dst.disps == entry.second.get()) return "REFUSED_TRANSACTION";
                      dst.disps = entry.second.get();
                    }
                    const auto resolve_high = [&](const auto &record) {
                      const auto found = corner_grid.find(uint64_t(record.corner_id));
                      if (found == corner_grid.end() || record.sample >= uint32_t(area)) return false;
                      const auto &grid = handoff_directory[found->second];
                      return grid.disps && grid.level == ccg.level && grid.totdisp == area &&
                             bits(float3(grid.disps[record.sample])) == record.expected_high;
                    };
                    if (!storage::validate_axis_records(owned_axis, uid, ccg.level,
                                                       uint32_t(area), resolve_high) ||
                        !storage::validate_records(owned_low, uid, ccg.level,
                                                  uint32_t(area), resolve_high))
                      return "REFUSED_TRANSACTION";
                    for (const auto &record : owned_high) {
                      const auto found = corner_grid.find(record.key.corner);
                      if (found == corner_grid.end() || record.key.sample >= uint32_t(area) ||
                          !handoff_directory[found->second].disps ||
                          bits(float3(handoff_directory[found->second].disps[record.key.sample])) !=
                              record.proposed) return "REFUSED_TRANSACTION";
                    }
                    Vector<MultiresLayerAxisStage> dna_axis;
                    Vector<MultiresLayerResidualStage> dna_low;
                    for (const auto &record : owned_axis) {
                      MultiresLayerAxisStage item;
                      item.corner_id = record.corner_id;
                      item.sample = int(record.sample);
                      copy_v3_v3(item.high, value(record.expected_high));
                      std::memcpy(&item.tangent_z, &record.tangent_z, sizeof(item.tangent_z));
                      dna_axis.append(item);
                    }
                    for (const auto &record : owned_low) {
                      MultiresLayerResidualStage item;
                      item.corner_id = record.corner_id;
                      item.sample = int(record.sample);
                      copy_v3_v3(item.high, value(record.expected_high));
                      copy_v3_v3(item.low, value(record.low));
                      dna_low.append(item);
                    }
                    auto *stage_owner = MEM_new<MultiresSculptLayer>("Q09 candidate handoff");
                    if (!stage_owner) return "REFUSED_TRANSACTION";
                    BLI_SCOPED_DEFER([&]() { bke::multires_layers::destroy_detached(*stage_owner); });
                    stage_owner->sculpt_uid = uid;
                    stage_owner->level = ccg.level;
                    if (!bke::multires_layers::axis_stage_set_detached(*stage_owner, dna_axis.as_span()) ||
                        !bke::multires_layers::residual_stage_set_detached(*stage_owner, dna_low.as_span()))
                      return "REFUSED_TRANSACTION";
                    MultiresModifierData handoff_mmd = dna::shallow_copy(mmd);
                    Array<MultiresSculptLayer> handoff_stack(mmd.sculpt_layers.count());
                    MultiresSculptLayer *handoff_layer = nullptr;
                    int j = 0;
                    for (const auto &entry : mmd.sculpt_layers) {
                      if (j >= handoff_stack.size()) return "REFUSED_TRANSACTION";
                      auto &dst = handoff_stack[j];
                      dst = entry;
                      dst.prev = j ? &handoff_stack[j - 1] : nullptr;
                      dst.next = j + 1 < handoff_stack.size() ? &handoff_stack[j + 1] : nullptr;
                      if (&entry == &layer) {
                        if (handoff_layer) return "REFUSED_TRANSACTION";
                        handoff_layer = &dst;
                        dst.sculpt_uid = uid;
                        dst.disps = handoff_directory.data();
                        dst.axis_stage = stage_owner->axis_stage;
                        dst.axis_stage_num = stage_owner->axis_stage_num;
                        dst.residual_stage = stage_owner->residual_stage;
                        dst.residual_stage_num = stage_owner->residual_stage_num;
                      }
                      ++j;
                    }
                    if (!handoff_layer || j != handoff_stack.size()) return "REFUSED_TRANSACTION";
                    handoff_mmd.sculpt_layers.first = &handoff_stack.first();
                    handoff_mmd.sculpt_layers.last = &handoff_stack.last();
                    handoff_mmd.sculpt_layer_uid_high_water =
                        std::max(handoff_mmd.sculpt_layer_uid_high_water, uid);
                    auto handoff = multires_perf06_full_reference(
                        mesh, handoff_mmd, ccg, nullptr, {}, {}, {}, true);
                    if (!handoff || handoff->positions.size() != n) return "REFUSED_TRANSACTION";
                    uint64_t target_mismatch = 0, protected_mismatch = 0;
                    for (int64_t slot = 0; slot < n; ++slot) {
                      const float3 &expected = exact_view ? exact_view->positions[slot] :
                          raw_allowed.count(Slot(slot)) ? ccg.positions[slot] :
                                                          union_view->positions[slot];
                      const float3 &actual = handoff->positions[slot];
                      handoff_mismatch += !finite_exact(expected, actual);
                      target_mismatch += !finite_exact(ccg.positions[slot], actual);
                      const bool hidden = !ccg.grid_hidden.is_empty() &&
                                          bool(ccg.grid_hidden[slot / area][slot % area]);
                      const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
                      protected_mismatch +=
                          !bke::multires_seam_solver::writable(true, true, hidden, mask) &&
                          !finite_exact(old_positions[slot], actual);
                    }
                    handoff_samples = n;
                    handoff_pages = candidate_pages.size();
                    if (handoff_mismatch || !captured.matches(current_scope()))
                      return "REFUSED_TRANSACTION";
                    /* CURRENT runs first. HISTORICAL can fill an empty slot,
                     * but must independently pass the same full target gate. */
                    const bool eligible = !target_mismatch && !protected_mismatch;
                    const bool choose = eligible && !retained_correction_candidate;
                    if (choose) {
                      auto next = std::make_unique<RetainedCandidate>();
                      next->master_pages.reserve(candidate_pages.size());
                      for (const auto &entry : candidate_pages) {
                        const int g = corner_grid.at(uint64_t(entry.first));
                        next->master_pages.emplace_back(g, layer.disps[g].disps);
                      }
                      next->scope = captured;
                      next->observations = master_snapshot;
                      next->directory = native_directory;
                      next->positions = positions;
                      next->recipe = recipe;
                      next->uid = layer.sculpt_uid;
                      next->samples = n;
                      next->historical = historical;
                      if (!captured.matches(current_scope())) return "STALE";
                      next->target_positions = std::move(handoff->positions);
                      handoff.reset();
                      next->corner_ids.swap(saved_ids);
                      next->cage_positions.swap(saved_pos);
                      next->cage_edges.swap(saved_edges);
                      next->cage_corner_edges.swap(saved_ce);
                      next->cage_corner_verts.swap(saved_cv);
                      next->cage_offsets.swap(saved_offsets);
                      next->pages.swap(candidate_pages);
                      next->high.swap(owned_high);
                      next->axis.swap(owned_axis);
                      next->low.swap(owned_low);
                      retained_correction_candidate.swap(next);
                    }
                    std::printf("[STABLE01_RC2_CANDIDATE_SELECT] lane=%s eligible=%d selected=%d "
                                "target_mismatch=%llu protected_mismatch=%llu master_stores=0 authority=0\n",
                                lane, int(eligible), int(choose),
                                static_cast<unsigned long long>(target_mismatch),
                                static_cast<unsigned long long>(protected_mismatch));
                    /* The selected witness owns the snapshots now. Do not
                     * query the moved-from locals or a destroyed evaluator. */
                    if (choose) {
                      registry.invalidate();
                      detail = "complete";
                      return "MATCH_PRIVATE";
                    }
                  }
                  if (!captured.matches(current_scope())) return "STALE";
                  registry.invalidate();
                  detail = "complete";
                  return "MATCH_PRIVATE";
                };
                try {
                  status = run();
                }
                catch (...) {
                  status = "REFUSED_ALLOCATION";
                }
                std::printf("[STABLE01_RC2_CORRECTION_REGISTRY] lane=%s result=%s detail=%s "
                            "master_unobserved=%llu master_observed=%llu master_exhausted=%llu payload=%llu "
                            "tangent=%llu raw=%llu mismatch=%llu payload_replayed=%llu "
                            "replay_pages=%llu page_mismatch=%llu semantic_states=%llu "
                            "semantic_failures=%llu zero_changed=%llu tiny_changed=%llu "
                            "hidden_changed=%llu negative_changed=%llu low_result=%s low_keys=%llu "
                            "low_solved=%llu low_mismatch=%llu private_exchange=%llu stale_refused=%llu "
                            "tangent_low_result=%s tangent_low_writers=%llu tangent_low_mismatch=%llu "
                            "tangent_low_outside=%llu tangent_low_protected=%llu "
                            "tangent_controls_result=%s tangent_controls_states=%llu "
                            "tangent_controls_changed=%llu tangent_controls_outside=%llu "
                            "tangent_controls_protected=%llu tangent_controls_inactive=%llu "
                            "tangent_controls_nonfinite=%llu tangent_controls_restore=%llu "
                            "tangent_closure=%llu tangent_overlap_changed=%llu "
                            "sparse_identity=%s sparse_roundtrip=%llu sparse_owned_roundtrip=%llu "
                            "bound_result=%s bound_states=%llu bound_mismatch=%llu bound_faces=%llu "
                            "bound_multi_changed=%llu bound_multi_outside=%llu bound_multi_protected=%llu "
                            "bound_multi_hidden_mismatch=%llu bound_multi_rejected=%llu "
                            "joint_high_axis=%llu joint_low=%llu joint_exchange=%llu joint_abort=%llu "
                            "joint_axis=%llu axis_rejected=%llu carry_private=%llu "
                            "geometry_abort=%llu geometry_exchange=%llu geometry_restore=%llu "
                            "geometry_changed=%llu geometry_mismatch=%llu "
                            "multi_oracle_samples=%llu multi_oracle_mismatch=%llu multi_oracle_overlap=%llu "
                            "undo_clone_pages=%llu undo_clone_states=%llu undo_clone_mismatch=%llu "
                            "typed_pages=%llu typed_exchange=%llu typed_restore=%llu "
                            "typed_abort=%llu typed_rejected=%llu typed_mismatch=%llu "
                            "owned_pages=%llu owned_states=%llu owned_mismatch=%llu "
                            "handoff_pages=%llu handoff_samples=%llu handoff_mismatch=%llu "
                            "master_stores=0 authority=0\n",
                            lane, status, detail,
                            static_cast<unsigned long long>(master_unobserved),
                            static_cast<unsigned long long>(master_observed),
                            static_cast<unsigned long long>(master_exhausted),
                            static_cast<unsigned long long>(payload_count),
                            static_cast<unsigned long long>(tangent_count),
                            static_cast<unsigned long long>(raw_count),
                            static_cast<unsigned long long>(mismatch),
                            static_cast<unsigned long long>(payload_replayed),
                            static_cast<unsigned long long>(replay_page_count),
                            static_cast<unsigned long long>(page_mismatch),
                            static_cast<unsigned long long>(semantic_states),
                            static_cast<unsigned long long>(semantic_failures),
                            static_cast<unsigned long long>(semantic_changed[0]),
                            static_cast<unsigned long long>(semantic_changed[1]),
                            static_cast<unsigned long long>(semantic_changed[2]),
                            static_cast<unsigned long long>(semantic_changed[3]), low_result,
                            static_cast<unsigned long long>(low_keys),
                            static_cast<unsigned long long>(low_solved),
                            static_cast<unsigned long long>(low_mismatch),
                            static_cast<unsigned long long>(private_exchange),
                            static_cast<unsigned long long>(stale_refused), tangent_low_result,
                            static_cast<unsigned long long>(tangent_low_writers),
                            static_cast<unsigned long long>(tangent_low_mismatch),
                            static_cast<unsigned long long>(tangent_low_outside),
                            static_cast<unsigned long long>(tangent_low_protected), tangent_controls_result,
                            static_cast<unsigned long long>(tangent_controls_states),
                            static_cast<unsigned long long>(tangent_controls_changed),
                            static_cast<unsigned long long>(tangent_controls_outside),
                            static_cast<unsigned long long>(tangent_controls_protected),
                            static_cast<unsigned long long>(tangent_controls_inactive),
                            static_cast<unsigned long long>(tangent_controls_nonfinite),
                            static_cast<unsigned long long>(tangent_controls_restore),
                            static_cast<unsigned long long>(tangent_closure),
                            static_cast<unsigned long long>(tangent_overlap_changed), sparse_identity,
                            static_cast<unsigned long long>(sparse_roundtrip),
                            static_cast<unsigned long long>(sparse_owned_roundtrip), bound_result,
                            static_cast<unsigned long long>(bound_states),
                            static_cast<unsigned long long>(bound_mismatch),
                            static_cast<unsigned long long>(bound_faces),
                            static_cast<unsigned long long>(bound_multi_changed),
                            static_cast<unsigned long long>(bound_multi_outside),
                            static_cast<unsigned long long>(bound_multi_protected),
                            static_cast<unsigned long long>(bound_multi_hidden_mismatch),
                            static_cast<unsigned long long>(bound_multi_rejected),
                            static_cast<unsigned long long>(joint_high_axis),
                            static_cast<unsigned long long>(joint_low),
                            static_cast<unsigned long long>(joint_exchange),
                            static_cast<unsigned long long>(joint_abort),
                            static_cast<unsigned long long>(joint_axis),
                            static_cast<unsigned long long>(axis_rejected),
                            static_cast<unsigned long long>(carry_private),
                            static_cast<unsigned long long>(geometry_abort),
                            static_cast<unsigned long long>(geometry_exchange),
                            static_cast<unsigned long long>(geometry_restore),
                            static_cast<unsigned long long>(geometry_changed),
                            static_cast<unsigned long long>(geometry_mismatch),
                            static_cast<unsigned long long>(multi_oracle_samples),
                            static_cast<unsigned long long>(multi_oracle_mismatch),
                            static_cast<unsigned long long>(multi_oracle_overlap),
                            static_cast<unsigned long long>(undo_clone_pages),
                            static_cast<unsigned long long>(undo_clone_states),
                            static_cast<unsigned long long>(undo_clone_mismatch),
                            static_cast<unsigned long long>(typed_pages),
                            static_cast<unsigned long long>(typed_exchange),
                            static_cast<unsigned long long>(typed_restore),
                            static_cast<unsigned long long>(typed_abort),
                            static_cast<unsigned long long>(typed_rejected),
                            static_cast<unsigned long long>(typed_mismatch),
                            static_cast<unsigned long long>(owned_pages),
                            static_cast<unsigned long long>(owned_states),
                            static_cast<unsigned long long>(owned_mismatch),
                            static_cast<unsigned long long>(handoff_pages),
                            static_cast<unsigned long long>(handoff_samples),
                            static_cast<unsigned long long>(handoff_mismatch));
              };
              review_registry("CURRENT", false, 0, float3(0.0f), float3(0.0f), nullptr, nullptr);

              /* Q04B: replay ONE earlier independently verified writer in a fresh
               * private page, after the current seam and raw trials. The external
               * fixture witness has no durable identity or publication authority.
               * The current transaction must NOT be selecting either old alias.
               * The two slots are the only exceptions to comparison with the
               * already validated raw witness; all other positions must match it. */
              const char *carry_env = BLI_getenv("BLENDER_MULTIRES_LAYER_CARRY_PAIR_RC2");
              const bool carry_requested = carry_env && carry_env[0];
              uint64_t carry_exact = 0, carry_outside = 0, carry_protected = 0;
              uint64_t carry_interior = raw_interior, carry_boundary = raw_boundary_after;
              const char *carry_result = !carry_requested ? "NOT_REQUESTED" : "NOT_APPLICABLE";
              if (carry_requested && raw_boundary_after != 0) {
                carry_result = "REFUSED_PROVENANCE";
                const auto run_carry_pair = [&]() -> const char * {
                  if (std::strcmp(raw_result, "IMPROVED_PRIVATE") != 0 ||
                      raw_boundary_after != 2 || blocked != 2 || unstable || unreachable ||
                      !axis_layer || !layer.disps || !mmd.sculpt_corner_ids ||
                      mmd.sculpt_corner_ids_num != layer.grids_num)
                  {
                    return "REFUSED_SCOPE";
                  }
                  /* Fixed width hexadecimal words, parsed without unbounded
                   * allocation, locale conversion, or signed integer overflow. */
                  std::array<uint32_t, 28> words{};
                  if (std::strlen(carry_env) != words.size() * 9 - 1) {
                    return "REFUSED_INPUT";
                  }
                  for (size_t j = 0; j < words.size(); ++j) {
                    for (int digit = 0; digit < 8; ++digit) {
                      const char c = carry_env[j * 9 + digit];
                      uint32_t v;
                      if (c >= '0' && c <= '9') v = uint32_t(c - '0');
                      else if (c >= 'a' && c <= 'f') v = uint32_t(c - 'a' + 10);
                      else return "REFUSED_INPUT";
                      words[j] = (words[j] << 4) | v;
                    }
                    if (j + 1 < words.size() && carry_env[j * 9 + 8] != ',') {
                      return "REFUSED_INPUT";
                    }
                  }
                  uint32_t strength_bits;
                  std::memcpy(&strength_bits, &layer.strength, sizeof(strength_bits));
                  if (words[0] != 1 || words[1] != uint32_t(axis_layer - stack.data()) ||
                      words[2] != strength_bits || words[3] != uint32_t(mmd.totlvl) ||
                      words[4] != uint32_t(side) || words[5] != uint32_t(layer.grids_num) ||
                      words[12] > 1)
                  {
                    return "REFUSED_IDENTITY";
                  }
                  const auto vector_at = [&](size_t offset) {
                    float3 v;
                    for (int axis = 0; axis < 3; ++axis) {
                      float x;
                      std::memcpy(&x, &words[offset + axis], sizeof(x));
                      v[axis] = x;
                    }
                    return v;
                  };
                  const std::array<float3, 2> expected_payload{vector_at(13), vector_at(16)};
                  const float3 proposal = vector_at(19);
                  const float3 target = vector_at(22);
                  const float3 previous_raw = vector_at(25);
                  const int writer = int(words[12]);
                  if (!finite_exact(proposal, proposal) || !finite_exact(target, target) ||
                      !finite_exact(previous_raw, previous_raw) ||
                      finite_exact(expected_payload[writer], proposal) ||
                      finite_exact(target, previous_raw))
                  {
                    return "REFUSED_INPUT";
                  }
                  std::array<Slot, 2> aliases{};
                  std::array<int, 2> gs{}, samples{};
                  for (int j = 0; j < 2; ++j) {
                    const size_t field = 6 + 3 * j;
                    if (words[field] >= uint32_t(layer.grids_num) ||
                        words[field + 1] >= uint32_t(area) ||
                        words[field + 2] == 0 ||
                        words[field + 2] > uint32_t(std::numeric_limits<int>::max()))
                    {
                      return "REFUSED_IDENTITY";
                    }
                    const int g = gs[j] = int(words[field]);
                    const int i = samples[j] = int(words[field + 1]);
                    const int cid = int(words[field + 2]);
                    const Slot slot = aliases[j] = Slot(g) * area + i;
                    if (slot >= uint64_t(n) || mmd.sculpt_corner_ids[g] != cid ||
                        std::count(mmd.sculpt_corner_ids,
                                   mmd.sculpt_corner_ids + mmd.sculpt_corner_ids_num, cid) != 1)
                    {
                      return "REFUSED_IDENTITY";
                    }
                    const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[int64_t(slot)];
                    const bool hidden = !ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
                    const MDisps &master = layer.disps[g];
                    const MDisps &staged_grid = directory[g];
                    if (admitted(slot) || (staged_grids.count(g) && selected(g, i)) ||
                        !bke::multires_seam_solver::writable(true, true, hidden, mask) ||
                        !master.disps || !staged_grid.disps ||
                        master.level != mmd.totlvl || staged_grid.level != master.level ||
                        master.totdisp != area || staged_grid.totdisp != area ||
                        !finite_exact(expected_payload[j], float3(master.disps[i])) ||
                        !finite_exact(expected_payload[j], float3(staged_grid.disps[i])) ||
                        !finite_exact(target, ccg.positions[int64_t(slot)]) ||
                        !finite_exact(previous_raw, union_view->positions[int64_t(slot)]) ||
                        raw_allowed.count(slot))
                    {
                      return "REFUSED_PROVENANCE";
                    }
                  }
                  if (aliases[0] == aliases[1]) return "REFUSED_IDENTITY";
                  for (Slot slot : aliases) {
                    const auto it = std::find(seam_targets.begin(), seam_targets.end(), slot);
                    if (it == seam_targets.end()) return "REFUSED_DEPENDENCY";
                    const size_t j = size_t(it - seam_targets.begin());
                    const auto &reads = read_sets[j];
                    if (!reads.complete || reads.slots.size() != 2 ||
                        !reads.slots.count(aliases[0]) || !reads.slots.count(aliases[1]) ||
                        !std::all_of(trial_trace[j].begin(), trial_trace[j].end(),
                            [&](const Position &v) { return finite_exact(previous_raw, v); }))
                    {
                      return "REFUSED_DEPENDENCY";
                    }
                  }
                  const int g = gs[writer], i = samples[writer];
                  Grid *original = directory[g].disps;
                  Grid *private_page = MEM_new_array_zeroed<Grid>(area, "RC2 private carry pair");
                  if (!private_page) return "REBUILD_FAILED";
                  std::memcpy(private_page, original, grid_bytes);
                  copy_v3_v3(private_page[i], proposal);
                  directory[g].disps = private_page;
                  BLI_SCOPED_DEFER([&]() {
                    directory[g].disps = original;
                    MEM_SAFE_DELETE(private_page);
                  });
                  /* Existing borrowed evaluators are not queried while their
                   * directory points at the private page. Only their immutable
                   * position buffers are used as comparison values. */
                  auto carry_view = multires_perf06_full_reference(
                      mesh, candidate_mmd, ccg, axis_layer, axis_corrections.as_span(),
                      Span<RawCorrection>(raw_corrections.data(), raw_corrections.size()));
                  if (!carry_view || carry_view->positions.size() != n) {
                    return "REBUILD_FAILED";
                  }
                  Metrics cb, ci;
                  for (int64_t slot = 0; slot < n; ++slot) {
                    const int grid = int(slot / area), sample = int(slot % area);
                    const bool alias = Slot(slot) == aliases[0] || Slot(slot) == aliases[1];
                    const auto &live = ccg.positions[slot];
                    const auto &next = carry_view->positions[slot];
                    const auto &expected = raw_allowed.count(Slot(slot)) ? live :
                                                                         union_view->positions[slot];
                    carry_exact += alias && finite_exact(live, next);
                    carry_outside += !alias && !finite_exact(expected, next);
                    const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
                    const bool hidden = !ccg.grid_hidden.is_empty() &&
                                        bool(ccg.grid_hidden[grid][sample]);
                    carry_protected += (hidden || mask == 1.0f) &&
                                       !finite_exact(old_positions[slot], next);
                    const bool edge = sample % side == 0 || sample % side == side - 1 ||
                                      sample / side == 0 || sample / side == side - 1;
                    (edge ? cb : ci).add(live, next);
                  }
                  carry_boundary = cb.bit_changed;
                  carry_interior = ci.bit_changed;
                  const bool exact = cb.comparable() && ci.comparable() && carry_exact == 2 &&
                                     !carry_boundary && !carry_interior && !carry_outside &&
                                     !carry_protected;
                  if (exact) {
                    review_registry("HISTORICAL", true, aliases[writer], expected_payload[writer],
                                    proposal, original, carry_view.get());
                  }
                  return exact ? "EXACT_PRIVATE" : "REJECTED_ROLLBACK";
                };
                carry_result = run_carry_pair();
              }
              std::printf("[STABLE01_RC2_CARRY_PAIR] result=%s boundary_before=%llu "
                          "boundary_after=%llu exact_aliases=%llu interior_after=%llu "
                          "outside_changed=%llu protected_changed=%llu master_stores=0 authority=0\n",
                          carry_result,
                          static_cast<unsigned long long>(raw_boundary_after),
                          static_cast<unsigned long long>(carry_boundary),
                          static_cast<unsigned long long>(carry_exact),
                          static_cast<unsigned long long>(carry_interior),
                          static_cast<unsigned long long>(carry_outside),
                          static_cast<unsigned long long>(carry_protected));

              /* Q04A: capture actual master, uncorrected staged and private
               * proposed bits for every mapped reader, including non-writable
               * aliases. An ordinal/corner ID is evidence, not a durable lease.
               * Do not replay or publish anything in this checkpoint. */
              std::vector<Slot> journal_slots;
              bool journal_ok = safe && traced && layer.disps;
              for (const auto &reads : read_sets) {
                journal_ok &= reads.complete && !reads.slots.empty();
                journal_slots.insert(journal_slots.end(), reads.slots.begin(), reads.slots.end());
              }
              std::sort(journal_slots.begin(), journal_slots.end());
              journal_slots.erase(std::unique(journal_slots.begin(), journal_slots.end()),
                                  journal_slots.end());
              journal_ok &= !journal_slots.empty() && journal_slots.size() <= 512;
              const auto layout_ok = [&](const MDisps &grid) {
                return !grid.disps || (grid.level == mmd.totlvl && grid.totdisp == area);
              };
              for (Slot slot : journal_slots) {
                if (!journal_ok) break;
                const int g = int(slot / area), i = int(slot % area);
                if (slot >= uint64_t(n) || g >= layer.grids_num ||
                    !layout_ok(layer.disps[g]) || !layout_ok(directory[g]))
                {
                  journal_ok = false;
                  break;
                }
                const auto *w = std::find_if(trial_replay.begin(),
                    trial_replay.begin() + trial_replay_count,
                    [&](const SeamReplay &entry) { return entry.slot == slot; });
                if (w != trial_replay.begin() + trial_replay_count &&
                    (!directory[g].disps ||
                     !finite_exact(float3(directory[g].disps[i]), w->proposed)))
                {
                  journal_ok = false;
                  break;
                }
              }
              if (journal_ok) {
                const auto print_payload = [](const float *value) {
                  if (!value) {
                    std::printf("-");
                    return;
                  }
                  std::array<uint32_t, 3> bits;
                  std::memcpy(bits.data(), value, sizeof(bits));
                  std::printf("%08x,%08x,%08x", unsigned(bits[0]), unsigned(bits[1]),
                              unsigned(bits[2]));
                };
                uint32_t strength_bits;
                std::memcpy(&strength_bits, &layer.strength, sizeof(strength_bits));
                for (Slot slot : journal_slots) {
                  const int g = int(slot / area), i = int(slot % area);
                  const auto end = trial_replay.begin() + trial_replay_count;
                  const auto *w = std::find_if(trial_replay.begin(), end,
                      [&](const SeamReplay &entry) { return entry.slot == slot; });
                  const bool retained = w != end;
                  const int corner_id = mmd.sculpt_corner_ids &&
                      mmd.sculpt_corner_ids_num == layer.grids_num ?
                      mmd.sculpt_corner_ids[g] : -1;
                  std::printf("[STABLE01_RC2_CARRY_PAYLOAD] grid=%d offset=%d corner_id=%d "
                              "layer=%d strength=%08x level=%d side=%d grids=%d admitted=%d "
                              "retained=%d master=",
                              g, i, corner_id, int(axis_layer - stack.data()),
                              unsigned(strength_bits), int(mmd.totlvl), side, layer.grids_num,
                              int(admitted(slot)), int(retained));
                  print_payload(layer.disps[g].disps ? layer.disps[g].disps[i] : nullptr);
                  std::printf(" stage=");
                  print_payload(retained ? &w->original.x :
                                directory[g].disps ? directory[g].disps[i] : nullptr);
                  std::printf(" proposal=");
                  print_payload(directory[g].disps ? directory[g].disps[i] : nullptr);
                  std::printf(" authority=0\n");
                }
              }
              std::printf("[STABLE01_RC2_CARRY_PAYLOAD_SUMMARY] result=%s rows=%llu "
                          "master_stores=0 authority=0\n",
                          journal_ok ? "CAPTURED" : "INCONCLUSIVE",
                          static_cast<unsigned long long>(journal_ok ? journal_slots.size() : 0));
              std::printf("[STABLE01_RC2_SEAM_SHADOW] result=%s boundary_before=%llu "
                          "boundary_after=%llu interior_after=%llu writes=%llu "
                          "improved=%llu rejected=%llu protected_changed=%llu "
                          "unchanged_changed=%llu outside_changed=%llu stage_trace=%s "
                          "master_stores=0 authority=0\n",
                          !safe ? "REJECTED" : after_boundary.bit_changed ? "IMPROVED" : "EXACT",
                          static_cast<unsigned long long>(boundary),
                          static_cast<unsigned long long>(after_boundary.bit_changed),
                          static_cast<unsigned long long>(after_interior.bit_changed),
                          static_cast<unsigned long long>(trial_replay_count),
                          static_cast<unsigned long long>(improved),
                          static_cast<unsigned long long>(rejected),
                          static_cast<unsigned long long>(protected_changed),
                          static_cast<unsigned long long>(unchanged_changed),
                          static_cast<unsigned long long>(outside_changed),
                          traced ? "MATCH_NATIVE" : "INCONCLUSIVE");
              return "REPORTED";
            }
            if (adding) {
              uint64_t addition_improved = 0;
              for (size_t j = 0; j < seam_targets.size(); ++j) {
                const Slot slot = seam_targets[j];
                const auto progress = residual_progress(ccg.positions[slot],
                    retained_targets[j], union_view->positions[slot], true);
                addition_improved += progress == ResidualProgress::Improved;
                rejected += progress == ResidualProgress::Rejected;
              }
              if (!addition_improved || rejected) return "REJECTED_ROLLBACK";
              for (size_t j = 0; j < seam_targets.size(); ++j) {
                retained_targets[j] = union_view->positions[seam_targets[j]];
              }
            }
            std::printf("[STABLE01_S02_GROUP_UNION_METRICS] groups=%llu writes=%llu "
                        "improved=%llu rejected=%llu authority=0\n",
                        static_cast<unsigned long long>(accepted_groups),
                        static_cast<unsigned long long>(trial_replay_count),
                        static_cast<unsigned long long>(improved),
                        static_cast<unsigned long long>(rejected));
            return improved && !rejected?"ACCEPTED_PRIVATE_ROLLBACK":"REJECTED_ROLLBACK";
          };
          const char *seam_result = "NO_TRIAL";
          size_t rejected_additions = 0;
          const size_t group_budget = combined_seam ? mapped_group_budget : seam_group_budget;
          for (size_t group_attempt = 0; group_attempt < group_budget; ++group_attempt) {
            const size_t previous_count = trial_replay_count;
            const size_t previous_groups = accepted_groups;
            std::unordered_set<Slot> previous_impact;
            if (combined_seam && previous_groups) {
              previous_impact = trial_replay_impact;
            }
            seam_result = seam_trial();
            if (combined_seam && std::strcmp(seam_result, "ACCEPTED_PRIVATE_ROLLBACK") == 0) {
              const char *addition = union_trial(false, true);
              if (std::strcmp(addition, "REJECTED_ROLLBACK") == 0) {
                trial_replay_count = previous_count;
                accepted_groups = previous_groups;
                trial_replay_impact = std::move(previous_impact);
                ++rejected_additions;
                seam_result = addition;
              }
              else if (std::strcmp(addition, "ACCEPTED_PRIVATE_ROLLBACK") != 0) {
                seam_result = addition;
              }
            }
            std::printf("[STABLE01_S02_GROUP_TRIAL] group=%llu distinct=%llu result=%s "
                        "master_stores=0 authority=0\n",
                        static_cast<unsigned long long>(group_attempt),
                        static_cast<unsigned long long>(attempted_groups.size()),
                        seam_result);
            if (std::strcmp(seam_result, "ACCEPTED_PRIVATE_ROLLBACK") == 0 ||
                std::strcmp(seam_result, "DEGENERATE") == 0 ||
                std::strcmp(seam_result, "REJECTED_ROLLBACK") == 0 ||
                std::strcmp(seam_result, "QUANTIZED_ZERO") == 0)
            {
              continue;
            }
            /* A numerical refusal keeps previous proposals. Invalidate the union
             * after a scope, ownership or evaluation failure. */
            if (std::strcmp(seam_result, "GROUPS_EXHAUSTED") != 0) {
              trial_replay_count = accepted_groups = 0;
              trial_replay_impact.clear();
            }
            break;
          }
          if (combined_seam) {
            std::printf("[STABLE01_RC2_MAPPED_GROUPS] available=%llu visited=%llu attempted=%llu "
                        "retained=%llu rejected_additions=%llu budget=%llu quantized_groups=%llu "
                        "quantized_replays=%llu quantized_full_checks=%llu quantized_hits=%llu "
                        "quantized_extended_visits=%llu quantized_extended_replays=%llu "
                        "quantized_extended_hits=%llu authority=0\n",
                        static_cast<unsigned long long>(mapped_groups.size()),
                        static_cast<unsigned long long>(next_mapped_group),
                        static_cast<unsigned long long>(attempted_groups.size()),
                        static_cast<unsigned long long>(accepted_groups),
                        static_cast<unsigned long long>(rejected_additions),
                        static_cast<unsigned long long>(group_budget),
                        static_cast<unsigned long long>(quantized_groups),
                        static_cast<unsigned long long>(quantized_replays),
                        static_cast<unsigned long long>(quantized_full_checks),
                        static_cast<unsigned long long>(quantized_hits),
                        static_cast<unsigned long long>(quantized_extended_visits),
                        static_cast<unsigned long long>(quantized_extended_replays),
                        static_cast<unsigned long long>(quantized_extended_hits));
          }
          const char *union_result=union_trial();
          if (accepted_groups>1 && std::strcmp(union_result,"ACCEPTED_PRIVATE_ROLLBACK")!=0) {
            if (std::strcmp(union_result,"REJECTED_ROLLBACK")==0) {
              trial_replay_count=first_group_count;
              trial_replay_impact=std::move(first_group_impact);
              accepted_groups=1;
            }
            else {
              trial_replay_count=accepted_groups=0;
              trial_replay_impact.clear();
            }
          }
          std::printf("[STABLE01_S02_GROUP_UNION] result=%s retained_groups=%llu "
                      "retained_writes=%llu master_stores=0 authority=0\n",union_result,
                      static_cast<unsigned long long>(accepted_groups),
                      static_cast<unsigned long long>(trial_replay_count));
          std::printf("[STABLE01_S02_SEAM_SOLVER] result=%s master_stores=0 authority=0\n",
                      trial_replay_count?"ACCEPTED_PRIVATE_ROLLBACK":seam_result);
          if (combined_seam) {
            const auto report_writers = [&]() {
              std::unordered_set<Slot> chosen;
              for (const auto &group : attempted_groups) {
                chosen.insert(group.begin(), group.end());
              }
              std::unordered_set<Slot> retained;
              for (size_t j = 0; j < trial_replay_count; ++j) {
                retained.insert(trial_replay[j].slot);
              }
              const auto print_slots = [area](const char *name, const std::unordered_set<Slot> &ids) {
                std::printf(" %s=", name);
                if (ids.empty()) {
                  std::printf("-");
                  return;
                }
                std::vector<Slot> sorted(ids.begin(), ids.end());
                std::sort(sorted.begin(), sorted.end());
                for (size_t j = 0; j < sorted.size(); ++j) {
                  std::printf("%s%d:%d", j ? "," : "", int(sorted[j] / area), int(sorted[j] % area));
                }
              };
              for (size_t j = 0; j < seam_targets.size(); ++j) {
                const Slot target_slot = seam_targets[j];
                const auto &read_set = read_sets[j];
                const bool complete = read_set.complete;
                const auto &readable = read_set.slots;
                std::unordered_set<Slot> writable, selected_writers, probed, retained_writers;
                if (complete) {
                  for (Slot writer : readable) {
                    if (admitted(writer)) writable.insert(writer);
                    if (chosen.count(writer)) selected_writers.insert(writer);
                    if (probed_writers.count(writer)) probed.insert(writer);
                    if (retained.count(writer)) retained_writers.insert(writer);
                  }
                }
                std::printf("[STABLE01_RC2_SEAM_WRITERS] grid=%d offset=%d status=%s seed=%d",
                            int(target_slot / area),
                            int(target_slot % area),
                            complete ? "COMPLETE" : "INCONCLUSIVE",
                            int(admitted(target_slot)));
                print_slots("read", readable);
                print_slots("writable", writable);
                print_slots("selected", selected_writers);
                print_slots("probed", probed);
                print_slots("responded", responding_writers[j]);
                print_slots("retained", retained_writers);
                std::printf(" authority=0\n");
              }
            };
            report_writers();
            const char *result = union_trial(true);
            if (std::strcmp(result, "REPORTED") != 0) {
              std::printf("[STABLE01_RC2_SEAM_SHADOW] result=%s reason=%s boundary_before=%llu "
                          "master_stores=0 authority=0\n",
                          boundary == 0 ? "EXACT_BASELINE" :
                              trial_replay_count ? "INCONCLUSIVE" : "NO_RETAINED_WRITES",
                          trial_replay_count ? result : seam_result,
                          static_cast<unsigned long long>(boundary));
            }
            return true;
          }
          using bke::multires_reconstruction_audit::finite_exact;
          for (const int dirty_i : grids.index_range()) {
            const int g = grids[dirty_i];
            for (int i = 0; i < area; ++i) {
              const int x = i % side, y = i / side;
              if (!selected(g,i) || x == 0 || y == 0 || x == side-1 || y == side-1) continue;
              const int64_t slot = int64_t(g)*area+i;
              const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
              const bool hidden = !ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
              if (finite_exact(ccg.positions[slot], candidate_view->positions[slot])) continue;
              if (!bke::multires_seam_solver::writable(true,selected(g,i),hidden,mask))
                continue;
              ++residual_eligible;
              if (residual_count < residual_slots.size()) {
                residual_slots[residual_count++] = {dirty_i,i};
              }
            }
          }
        }
        if (variant == 0 && finite && !axis_corrections.is_empty()) {
          axis_baseline = std::move(candidate_view->positions);
        }
        return true;
        };
        if (!measure_candidate(0)) return false;
        const auto measure_axis = [&](const char *tag, const Span<int64_t> payload_slots) {
          using bke::multires_reconstruction_audit::finite_exact;
          std::sort(axis_corrections.begin(), axis_corrections.end(), [](const auto &a, const auto &b) {
            return a.slot < b.slot;
          });
          constexpr uint64_t budget = 64ULL * 1024 * 1024;
          const uint64_t baseline_bytes = uint64_t(axis_baseline.size()) * sizeof(float3);
          std::unique_ptr<SubdivCCG> corrected;
          if (!axis_baseline.is_empty() && baseline_bytes < budget &&
              bke::multires_reconstruction_audit::rebuild_payload_fits(
                  uint64_t(n), uint64_t(full_sample_count), sizeof(float3), budget - baseline_bytes))
          {
            corrected = multires_perf06_full_reference(
                mesh, candidate_mmd, ccg, axis_layer, axis_corrections.as_span());
          }
          if (corrected) {
            Metrics before_target, after_target, outside, unchanged, protected_slots;
            uint64_t exact_selected = 0, exact_payload = 0, boundary = 0, overlap = 0;
            int64_t cursor = 0, payload_cursor = 0;
            for (int64_t slot = 0; slot < n; ++slot) {
              const int i = int(slot % area);
              const float3 &target = ccg.positions[slot];
              const float3 &next = corrected->positions[slot];
              const bool selected_axis = cursor < axis_corrections.size() &&
                                         axis_corrections[cursor].slot == slot;
              const bool selected_payload = payload_cursor < payload_slots.size() &&
                                            payload_slots[payload_cursor] == slot;
              overlap += selected_axis && selected_payload;
              before_target.add(target, axis_baseline[slot]);
              const uint64_t changed_before = after_target.bit_changed;
              after_target.add(target, next);
              const bool edge = i % side == 0 || i % side == side - 1 ||
                                i / side == 0 || i / side == side - 1;
              boundary += edge && after_target.bit_changed != changed_before;
              if (selected_axis) {
                ++cursor;
                exact_selected += finite_exact(target, next);
              }
              if (selected_payload) {
                ++payload_cursor;
                exact_payload += finite_exact(target, next);
              }
              if (!selected_axis && !selected_payload) {
                outside.add(axis_baseline[slot], next);
              }
              if (finite_exact(old_positions[slot], target)) {
                unchanged.add(old_positions[slot], next);
              }
              const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
              const bool hidden = !ccg.grid_hidden.is_empty() &&
                                  bool(ccg.grid_hidden[slot / area][i]);
              if (hidden || mask == 1.0f) {
                protected_slots.add(old_positions[slot], next);
              }
            }
            const bool valid = after_target.comparable() && !outside.nonfinite &&
                               !unchanged.nonfinite && !protected_slots.nonfinite &&
                               cursor == axis_corrections.size() &&
                               payload_cursor == payload_slots.size() && overlap == 0;
            const bool exact = valid && !after_target.bit_changed && !outside.bit_changed &&
                               !unchanged.bit_changed && !protected_slots.bit_changed;
            std::printf("[%s] result=%s selected=%llu selected_exact=%llu "
                        "payload_selected=%llu payload_exact=%llu overlap=%llu "
                        "target_before=%llu target_after=%llu interior_after=%llu boundary_after=%llu "
                        "outside_changed=%llu unchanged_changed=%llu protected_changed=%llu "
                        "master_stores=0 authority=0\n",
                        tag,
                        !valid ? "INCONCLUSIVE" : exact ? "EXACT" : "MISMATCH",
                        static_cast<unsigned long long>(axis_corrections.size()),
                        static_cast<unsigned long long>(exact_selected),
                        static_cast<unsigned long long>(payload_slots.size()),
                        static_cast<unsigned long long>(exact_payload),
                        static_cast<unsigned long long>(overlap),
                        static_cast<unsigned long long>(before_target.bit_changed),
                        static_cast<unsigned long long>(after_target.bit_changed),
                        static_cast<unsigned long long>(after_target.bit_changed - boundary),
                        static_cast<unsigned long long>(boundary),
                        static_cast<unsigned long long>(outside.bit_changed),
                        static_cast<unsigned long long>(unchanged.bit_changed),
                        static_cast<unsigned long long>(protected_slots.bit_changed));
          }
          else {
            std::printf("[%s] result=%s selected=%llu "
                        "master_stores=0 authority=0\n",
                        tag,
                        axis_corrections.is_empty() ? "SKIP_NO_CANDIDATES" : "INCONCLUSIVE",
                        static_cast<unsigned long long>(axis_corrections.size()));
          }
        };
        if (axis_requested) {
          measure_axis("STABLE01_RC2_AXIS_SHADOW", {});
        }
        /* First evaluator has been destroyed. Reuse exactly the same private
         * pages for the corrected variant; persistent stage is untouched. */
        std::array<unsigned, 5> choices{};
        for (size_t j = 0; j < correction_count; ++j) {
          const DetachedCorrection &c = corrections[j];
          correction_originals[j] = float3(pages[c.dirty_i][c.sample]);
          copy_v3_v3(pages[c.dirty_i][c.sample], c.value);
          ++choices[c.route];
        }
        std::printf("[STABLE01_S02_CORRECTIONS] selected=%llu reverse=%u double=%u "
                    "double_reverse=%u neighbor=%u authority=0\n",
                    static_cast<unsigned long long>(correction_count),
                    choices[1], choices[2], choices[3], choices[4]);
        if (axis_requested) {
          Vector<int64_t> payload_slots;
          for (size_t j = 0; j < correction_count; ++j) {
            const DetachedCorrection &c = corrections[j];
            payload_slots.append(int64_t(grids[c.dirty_i]) * area + c.sample);
          }
          std::sort(payload_slots.begin(), payload_slots.end());
          measure_axis("STABLE01_RC2_AXIS_PAYLOAD_SHADOW", payload_slots.as_span());
          axis_baseline = {};
          const char *seam_env = BLI_getenv("BLENDER_MULTIRES_LAYER_COMBINED_SEAM_STABLE01");
          if (seam_env && std::strcmp(seam_env, "1") == 0 && !measure_candidate(3)) {
            std::printf("[STABLE01_RC2_SEAM_SHADOW] result=INCONCLUSIVE "
                        "master_stores=0 authority=0\n");
          }
        }
        if (correction_count && !measure_candidate(1)) {
          std::printf("[STABLE01_S02_CORRECTED] result=INCONCLUSIVE authority=0\n");
        }
        /* Restore S02b edits before the anchored A/B. The original staging
         * remains immutable and each private page already owns its layout. */
        for (const int dirty_i : grids.index_range()) {
          const int g = grids[dirty_i];
          bke::multires_layers::exact_stage_slice_store(
              area, offset(dirty_i), compact_staging,
              [&](int i) { return selected(g,i); },
              [&](int i, uint64_t src) {
                copy_v3_v3(pages[dirty_i][i], staged[int64_t(src)]);
              });
        }
        /* Reuse the already leased commit Frame Cache when available.
         * Otherwise memoize the exact tangent columns for this detached
         * review only, shared by anchored and iterative routes. */
        struct ReviewFrame {
          bool ready=false;
          float3x3 tangent{};
        };
        std::array<ReviewFrame,128> review_frames{};
        uint64_t shared_frame_hits=0,local_frame_hits=0,frame_builds=0;
        BLI_SCOPED_DEFER([&]() {
          std::printf("[STABLE01_S02_SHARED_FRAMES] shared=%llu local=%llu builds=%llu authority=0\n",
                      static_cast<unsigned long long>(shared_frame_hits),
                      static_cast<unsigned long long>(local_frame_hits),
                      static_cast<unsigned long long>(frame_builds));
        });
        const auto anchored_candidate = [&](size_t j,const float3 &old,
                                            const std::array<double,3> &change,
                                            std::array<float,3> &value,bool nudge) {
          const auto r=residual_slots[j];
          const int g=grids[r.dirty_i],i=r.sample;
          const auto to_double=[](const float3 &v) {
            return std::array<double,3>{v.x,v.y,v.z};
          };
          if (commit_frame_cache_lock.owns_lock() && !live_displacement_active &&
              commit_frame_grids[r.dirty_i] && commit_frame_ready[r.dirty_i] &&
              *commit_frame_ready[r.dirty_i]) {
            const auto &f=commit_frame_grids[r.dirty_i][i];
            ++shared_frame_hits;
            if (bke::multires_layers::anchored_displacement_candidate_dual(
                {old.x,old.y,old.z},change,to_double(f.dual_x),to_double(f.dual_y),
                to_double(f.dual_z),layer.strength,value,nudge)) return true;
          }
          ReviewFrame &frame=review_frames[j];
          if (!frame.ready) {
            const GridCoord coord{g,float(i%side)*inv_side,float(i/side)*inv_side};
            float3 P;
            multires_reshape_evaluate_base_mesh_limit_at_grid(&context,&coord,P,frame.tangent);
            frame.ready=true;
            ++frame_builds;
          }
          else ++local_frame_hits;
          return bke::multires_layers::anchored_displacement_candidate(
              {old.x,old.y,old.z},change,to_double(frame.tangent.x_axis()),
              to_double(frame.tangent.y_axis()),to_double(frame.tangent.z_axis()),
              layer.strength,value,nudge);
        };
        size_t anchored = 0, unchanged = 0;
        for (size_t j = 0; j < residual_count; ++j) {
          const auto r = residual_slots[j];
          const int g = grids[r.dirty_i], i = r.sample;
          const int64_t slot = int64_t(g)*area+i;
          const float3 old = layer.disps[g].disps ?
                                 float3(layer.disps[g].disps[i]) : float3(0.0f);
          const float3 &target = ccg.positions[slot], &previous = old_positions[slot];
          const std::array<double,3> change{double(target.x)-previous.x,
                                           double(target.y)-previous.y,
                                           double(target.z)-previous.z};
          const float mask=ccg.masks.is_empty()?0.0f:ccg.masks[slot];
          const bool hidden=!ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
          if (!bke::multires_seam_solver::writable(true,selected(g,i),hidden,mask)) continue;
          std::array<float,3> value{};
          if (!anchored_candidate(j,old,change,value,false)) continue;
          copy_v3_v3(pages[r.dirty_i][i], value.data());
          ++anchored;
          unchanged += change[0] == 0 && change[1] == 0 && change[2] == 0;
        }
        std::printf("[STABLE01_S02_ANCHORED_COUNTS] eligible=%llu attempted=%llu "
                    "candidates=%llu unchanged=%llu authority=0\n",
                    static_cast<unsigned long long>(residual_eligible),
                    static_cast<unsigned long long>(residual_count),
                    static_cast<unsigned long long>(anchored),
                    static_cast<unsigned long long>(unchanged));
        if (anchored && !measure_candidate(2)) {
          std::printf("[STABLE01_S02_ANCHORED] result=INCONCLUSIVE authority=0\n");
        }
        /* S02e: independent fourth A/B. Hold one previous positions array
         * across a fresh rebuild, so account for an additional full array.
         * Numeric estimate only; topology and allocator overhead are separate. */
        constexpr uint64_t iterative_budget = 64ULL * 1024 * 1024;
        const uint64_t old_bytes = uint64_t(n) * sizeof(float3);
        if (!residual_count || old_bytes >= iterative_budget ||
            !bke::multires_reconstruction_audit::rebuild_payload_fits(
                uint64_t(n), uint64_t(full_sample_count), sizeof(float3),
                iterative_budget - old_bytes))
        {
          std::printf("[STABLE01_S02_ITERATION] result=SKIP_SCOPE authority=0\n");
          std::printf("[STABLE01_S02_COMBINED] result=NO_COMPATIBLE_LANES master_stores=0 authority=0\n");
          return true;
        }
        for (const int dirty_i : grids.index_range()) {
          const int g = grids[dirty_i];
          bke::multires_layers::exact_stage_slice_store(
              area, offset(dirty_i), compact_staging,
              [&](int i) { return selected(g,i); },
              [&](int i, uint64_t src) {
                copy_v3_v3(pages[dirty_i][i], staged[int64_t(src)]);
              });
        }
        auto initial_view = multires_perf06_full_reference(mesh, candidate_mmd, ccg);
        if (!initial_view || initial_view->positions.size() != n) {
          std::printf("[STABLE01_S02_ITERATION] result=INCONCLUSIVE authority=0\n");
          std::printf("[STABLE01_S02_COMBINED] result=REBUILD_FAILED master_stores=0 authority=0\n");
          return true;
        }
        Array<float3> previous_positions = std::move(initial_view->positions);
        initial_view.reset();
        using bke::multires_reconstruction_audit::finite_exact;
        using bke::multires_reconstruction_audit::residual_progress;
        using bke::multires_reconstruction_audit::ResidualProgress;
        struct IterationChange {
          int64_t slot;
          int dirty_i, sample;
          float3 old, next;
        };
        bool interior_accepted = false;
        for (int iteration = 0; iteration < 3; ++iteration) {
          std::array<IterationChange,128> proposals{};
          size_t proposal_count = 0;
          for (size_t j = 0; j < residual_count; ++j) {
            const auto r = residual_slots[j];
            const int g = grids[r.dirty_i], i = r.sample;
            const int64_t slot = int64_t(g)*area+i;
            const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
            const bool hidden = !ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
            const float3 &target = ccg.positions[slot], &reconstructed = previous_positions[slot];
            if (hidden || !std::isfinite(mask) || mask < 0.0f || mask >= 1.0f ||
                finite_exact(target,reconstructed)) continue;
            const float3 value(pages[r.dirty_i][i]);
            const std::array<double,3> residual{double(target.x)-reconstructed.x,
                                               double(target.y)-reconstructed.y,
                                               double(target.z)-reconstructed.z};
            std::array<float,3> next{};
            if (!anchored_candidate(j,value,residual,next,true)) continue;
            const float3 proposed(next[0],next[1],next[2]);
            if (finite_exact(value,proposed)) continue;
            proposals[proposal_count++] = {slot,r.dirty_i,i,value,proposed};
          }
          if (!proposal_count) {
            std::printf("[STABLE01_S02_ITERATION] result=STALLED step=%d authority=0\n", iteration);
            break;
          }
          std::sort(proposals.begin(), proposals.begin()+proposal_count,
                    [](const IterationChange &a,const IterationChange &b) { return a.slot < b.slot; });
          bool duplicate = false;
          for (size_t j = 1; j < proposal_count; ++j) {
            duplicate |= proposals[j-1].slot == proposals[j].slot;
          }
          if (duplicate) {
            std::printf("[STABLE01_S02_ITERATION] result=INCONCLUSIVE reason=duplicate authority=0\n");
            break;
          }
          /* S02g: collect improving individual output slots from the failed
           * full trial. A witness is not acceptance: replay the filtered
           * payload set independently, with all other output slots fixed. */
          std::array<uint8_t,128> improving{};
          bool full_trial_measured = false;
          const auto try_group = [&](size_t first, size_t last, const char *group,
                                     bool collect = false) -> bool {
          bool accepted = false;
          BLI_SCOPED_DEFER([&]() {
            if (!accepted) {
              for (size_t j = first; j < last; ++j) {
                const auto &p = proposals[j];
                copy_v3_v3(pages[p.dirty_i][p.sample],p.old);
              }
            }
          });
          for (size_t j = first; j < last; ++j) {
            const auto &p = proposals[j];
            copy_v3_v3(pages[p.dirty_i][p.sample],p.next);
          }
          auto next_view = multires_perf06_full_reference(mesh,candidate_mmd,ccg);
          if (!next_view || next_view->positions.size() != n) {
            std::printf("[STABLE01_S02_ITERATION] result=INCONCLUSIVE step=%d authority=0\n",iteration);
            return false;
          }
          size_t cursor = first;
          uint64_t improved = 0, rejected = 0;
          Metrics before_error, after_error;
          for (int64_t slot = 0; slot < n; ++slot) {
            const size_t candidate_index = cursor;
            const bool changed_slot = cursor < last && proposals[cursor].slot == slot;
            cursor += changed_slot;
            const float3 &target = ccg.positions[slot];
            const float3 &prev = previous_positions[slot];
            const float3 &next = next_view->positions[slot];
            before_error.add(target,prev);
            after_error.add(target,next);
            const auto progress = residual_progress(target,prev,next,changed_slot);
            improved += progress == ResidualProgress::Improved;
            const int g=int(slot/area),i=int(slot%area);
            const float mask=ccg.masks.is_empty()?0.0f:ccg.masks[slot];
            const bool hidden=!ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
            const bool protected_ok=!(hidden || mask==1.0f) ||
                (finite_exact(old_positions[slot],target) && finite_exact(old_positions[slot],next));
            rejected += progress == ResidualProgress::Rejected || !protected_ok;
            if (collect && changed_slot) {
              improving[candidate_index] = progress == ResidualProgress::Improved;
            }
          }
          const bool comparable = cursor == last &&
                                  before_error.comparable() && after_error.comparable();
          if (collect) full_trial_measured = comparable;
          accepted = comparable && improved > 0 && !rejected;
          std::printf("[STABLE01_S02_ITERATION] result=%s step=%d group=%s proposals=%llu improved=%llu "
                      "rejected=%llu before_changed=%llu after_changed=%llu master_stores=0 authority=0\n",
                      accepted ? "ACCEPTED_PRIVATE" : "ROLLED_BACK", iteration, group,
                      static_cast<unsigned long long>(last-first),
                      static_cast<unsigned long long>(improved),
                      static_cast<unsigned long long>(rejected),
                      static_cast<unsigned long long>(before_error.bit_changed),
                      static_cast<unsigned long long>(after_error.bit_changed));
          if (accepted) previous_positions = std::move(next_view->positions);
          return accepted;
          };
          bool accepted = try_group(0,proposal_count,"ALL",true);
          if (!accepted && full_trial_measured) {
            const size_t original_count = proposal_count;
            size_t retained = 0;
            for (size_t j = 0; j < original_count; ++j) {
              if (improving[j]) proposals[retained++] = proposals[j];
            }
            proposal_count = retained;
            std::printf("[STABLE01_S02_SELECTIVE] step=%d original=%llu retained=%llu "
                        "authority=0\n", iteration,
                        static_cast<unsigned long long>(original_count),
                        static_cast<unsigned long long>(retained));
            if (retained && retained < original_count) {
              accepted = try_group(0,retained,"SELECTIVE");
            }
          }
          if (!accepted && proposal_count > 1 && full_trial_measured) {
            /* If filtered proposals still interact, retain the bounded
             * disjoint-half fallback; each half has a fresh full oracle. */
            const size_t middle = proposal_count/2;
            const bool left = try_group(0,middle,"LEFT");
            const bool right = try_group(middle,proposal_count,"RIGHT");
            accepted = left || right;
          }
          if (!accepted) break;
          interior_accepted = true;
        }
        /* S02h: replay independently accepted seam proposals on the
         * accepted interior trial, only if every source payload is still
         * bit-identical. This is composition evidence, never publication. */
        const auto combined = [&]() -> const char * {
          if (!interior_accepted || !seam_replay_count) return "NO_COMPATIBLE_LANES";
          for (size_t j = 0; j < seam_replay_count; ++j) {
            const auto &w = seam_replay[j];
            const int g=grids[w.dirty_i];
            const float mask=ccg.masks.is_empty()?0.0f:ccg.masks[int64_t(w.slot)];
            const bool hidden=!ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][w.sample]);
            const bool owned=pages[w.dirty_i] && directory[g].disps==pages[w.dirty_i] &&
                             directory[g].disps!=layer.disps[g].disps;
            if (!bke::multires_seam_solver::writable(owned,selected(g,w.sample),hidden,mask) ||
                !finite_exact(float3(pages[w.dirty_i][w.sample]),w.original)) {
              return "STALE_PAYLOAD";
            }
          }
          BLI_SCOPED_DEFER([&]() {
            for (size_t j = 0; j < seam_replay_count; ++j) {
              const auto &w = seam_replay[j];
              copy_v3_v3(pages[w.dirty_i][w.sample],w.original);
            }
          });
          for (size_t j = 0; j < seam_replay_count; ++j) {
            const auto &w = seam_replay[j];
            copy_v3_v3(pages[w.dirty_i][w.sample],w.proposed);
          }
          auto combined_view = multires_perf06_full_reference(mesh,candidate_mmd,ccg);
          if (!combined_view || combined_view->positions.size() != n) return "REBUILD_FAILED";
          std::unordered_set<int> staged_grids(grids.begin(),grids.end());
          uint64_t improved = 0,rejected = 0,protected_old_changed = 0;
          Metrics before_error,after_error;
          for (int64_t slot = 0; slot < n; ++slot) {
            const int g = int(slot/area),i = int(slot%area);
            const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
            const bool hidden = !ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
            const bool allowed = seam_replay_impact.count(uint64_t(slot)) &&
                                 staged_grids.count(g) && selected(g,i) &&
                                 std::isfinite(mask) && mask >= 0.0f && mask < 1.0f && !hidden;
            const float3 &target = ccg.positions[slot];
            const float3 &next = combined_view->positions[slot];
            before_error.add(target,previous_positions[slot]);
            after_error.add(target,next);
            const auto progress = residual_progress(target,previous_positions[slot],next,allowed);
            improved += progress == ResidualProgress::Improved;
            rejected += progress == ResidualProgress::Rejected;
            if (hidden || mask == 1.0f) {
              protected_old_changed += !finite_exact(old_positions[slot],target) ||
                                       !finite_exact(old_positions[slot],next);
            }
          }
          std::printf("[STABLE01_S02_COMBINED_METRICS] improved=%llu rejected=%llu "
                      "before_changed=%llu after_changed=%llu protected_old_changed=%llu authority=0\n",
                      static_cast<unsigned long long>(improved),
                      static_cast<unsigned long long>(rejected),
                      static_cast<unsigned long long>(before_error.bit_changed),
                      static_cast<unsigned long long>(after_error.bit_changed),
                      static_cast<unsigned long long>(protected_old_changed));
          return improved && !rejected && !protected_old_changed &&
                         before_error.comparable() && after_error.comparable() ?
                     "ACCEPTED_PRIVATE_ROLLBACK" : "REJECTED_ROLLBACK";
        };
        std::printf("[STABLE01_S02_COMBINED] result=%s master_stores=0 authority=0\n",combined());
        return true;
      };
      bool observed = false;
      try {
        observed = review();
      }
      catch (const std::bad_alloc &) {
        /* No stores yet. Existing route and fallback remain authoritative. */
      }
      if (!observed) {
        retained_correction_candidate.reset();
        std::printf("[STABLE01_S02_PREPUBLICATION] result=INCONCLUSIVE reason=scope_or_allocation "
                    "master_stores=0 authority=0\n");
      }
      std::fflush(stdout);
    }

    int allocated = 0;
    for (const int dirty_i : grids.index_range()) {
      if (destinations[dirty_i]) {
        continue;
      }
      Grid *p = MEM_new_array_zeroed<Grid>(area, "PERF02 detached layer grid");
      if (!p) {
        return failure("perf02_replacement_allocation");
      }
      replacements[dirty_i] = p;
      ++allocated;
      const int g = grids[dirty_i];
      bke::multires_layers::exact_stage_slice_store(
          area, offset(dirty_i), compact_staging,
          [&](int i) { return selected(g, i); },
          [&](int i, uint64_t src) { copy_v3_v3(p[i], staged[int64_t(src)]); });
    }
    for (const int dirty_i : grids.index_range()) {
      const MDisps &dst = layer.disps[grids[dirty_i]];
      if (dst.disps != destinations[dirty_i] || dst.level != mmd.totlvl ||
          dst.totdisp != area || (!dst.disps && !replacements[dirty_i]))
      {
        return failure("perf02_destination_changed");
      }
    }
    const char *reject = BLI_getenv("BLENDER_MULTIRES_LAYER_REJECT_STAGE_PERF02");
    if (reject && std::strcmp(reject, "1") == 0) {
      std::printf("[PERF02_LAYER_PUBLISH] result=REFUSED prepared=%d master_stores=0 authority=0\n",
                  allocated);
      std::fflush(stdout);
      return failure("perf02_injected_before_publish");
    }
    if (!perf02_plan.seal(true)) {
      return failure("perf02_plan");
    }
    /* Q09D2: observe retained ownership at the sealed boundary and
     * destroy before ordinary stores. This is not a reader-retirement proof. */
    if (retained_correction_candidate) {
      const auto &c = *retained_correction_candidate;
      const auto &ticket = c.scope.ticket;
      const auto owner = session.multires_owner.key();
      const auto now = live_pbvh.channel_revisions();
      bool valid = BLI_thread_is_main() && session.multires_ccg_view_valid() &&
                   session.subdiv_ccg == &ccg && owner.valid() &&
                   owner.mesh == mesh.id.session_uid &&
                   owner.modifier == mmd.modifier.persistent_uid &&
                   session.multires_owner.epoch() == ticket.owner &&
                   session.multires_owner.view() == ticket.view &&
                   ccg.level == ticket.level && ccg.grids_num == ticket.grids &&
                   ccg.grid_area == area && mmd.totlvl == ticket.level &&
                   ccg.positions.data() == c.positions && ccg.positions.size() == c.samples &&
                   !now.exhausted && now.channel == c.scope.revisions.channel &&
                   mesh.runtime->multires_master_writes.correction_observations() == c.observations &&
                   multires_perf03_layer_recipe(mmd) == c.recipe &&
                   layer.disps == c.directory && layer.sculpt_uid == c.uid &&
                   bke::multires_layers::is_effective(layer) &&
                   !bke::multires_layers::correction_stage_present(mmd) &&
                   mmd.sculpt_corner_ids &&
                   layer.grids_num == mmd.sculpt_corner_ids_num &&
                   MEM_allocN_len(mmd.sculpt_corner_ids) >= c.corner_ids.size() * sizeof(int) &&
                   size_t(mmd.sculpt_corner_ids_num) == c.corner_ids.size() &&
                   std::equal(c.corner_ids.begin(), c.corner_ids.end(), mmd.sculpt_corner_ids) &&
                   c.pages.size() == c.master_pages.size() && !c.pages.empty() &&
                   !c.axis.empty() && !c.low.empty();
      using bke::multires_reconstruction_audit::finite_exact;
      const auto p = mesh.vert_positions();
      const auto e = mesh.edges();
      const auto ce = mesh.corner_edges(), cv = mesh.corner_verts();
      const auto f = mesh.faces();
      valid = valid && size_t(p.size()) == c.cage_positions.size() &&
              size_t(e.size()) == c.cage_edges.size() &&
              size_t(ce.size()) == c.cage_corner_edges.size() &&
              size_t(cv.size()) == c.cage_corner_verts.size() &&
              size_t(f.size()) + 1 == c.cage_offsets.size() &&
              c.cage_offsets.back() == mesh.corners_num &&
              c.target_positions.size() == ccg.positions.size() &&
              std::equal(ce.begin(), ce.end(), c.cage_corner_edges.begin()) &&
              std::equal(cv.begin(), cv.end(), c.cage_corner_verts.begin());
      for (int64_t j = 0; valid && j < p.size(); ++j)
        valid = finite_exact(p[j], c.cage_positions[j]);
      for (int64_t j = 0; valid && j < e.size(); ++j)
        valid = e[j][0] == c.cage_edges[j][0] && e[j][1] == c.cage_edges[j][1];
      for (int64_t j = 0; valid && j < f.size(); ++j)
        valid = f[j].start() == c.cage_offsets[j] &&
                f[j].one_after_last() == c.cage_offsets[j+1];
      for (int64_t j = 0; valid && j < c.target_positions.size(); ++j)
        valid = finite_exact(ccg.positions[j], c.target_positions[j]);
      for (size_t j = 0; valid && j < c.pages.size(); ++j) {
        const auto &entry = c.pages[j];
        const int g = c.master_pages[j].first;
        if (g < 0 || g >= layer.grids_num || c.corner_ids[g] != entry.first ||
            !entry.second || (j && c.pages[j - 1].first >= entry.first) ||
            MEM_allocN_len(entry.second.get()) < grid_bytes) {
          valid = false;
          break;
        }
        const auto &dst = layer.disps[g];
        valid = dst.disps == c.master_pages[j].second && dst.disps != entry.second.get() &&
                dst.level == mmd.totlvl && dst.totdisp == area &&
                (!dst.disps || MEM_allocN_len(dst.disps) >= grid_bytes);
      }
      std::printf("[STABLE01_RC2_CANDIDATE_BOUNDARY] result=%s lane=%s pages=%llu "
                  "samples=%lld master_stores=0 authority=0\n",
                  valid ? "OBSERVED_PRIVATE" : "STALE_PRIVATE",
                  c.historical ? "HISTORICAL" : "CURRENT",
                  static_cast<unsigned long long>(c.pages.size()),
                  static_cast<long long>(c.samples));
      retained_correction_candidate.reset();
    }
    /* Finish invalidation before the first store. No reader may observe
     * the transaction until the caller's existing boundary completes. */
    mesh.runtime->multires_master_writes.before_layer_payload_write();
    bke::multires_layers::weight_hot_delta_cache_invalidate(&layer);
    for (const int dirty_i : grids.index_range()) {
      const int g = grids[dirty_i];
      if (replacements[dirty_i]) {
        layer.disps[g].disps = replacements[dirty_i];
        replacements[dirty_i] = nullptr;
      }
      else {
        Grid *p = destinations[dirty_i];
        bke::multires_layers::exact_stage_slice_store(
            area, offset(dirty_i), compact_staging,
            [&](int i) { return selected(g, i); },
            [&](int i, uint64_t src) { copy_v3_v3(p[i], staged[int64_t(src)]); });
      }
    }
    perf02_plan.mark_published();
    std::printf("[PERF02_LAYER_PUBLISH] result=COMMITTED grids=%lld allocated=%d "
                "reserved_bytes=%llu authority=0\n",
                static_cast<long long>(grids.size()), allocated,
                static_cast<unsigned long long>(perf02_plan.bytes()));
    std::fflush(stdout);
  }
  else {
  /* Historical diagnostic comparison only; not a production permit. */
  Array<int> publish_ok(grids.size(), 0);
  mesh.runtime->multires_master_writes.before_layer_payload_write();

  const auto publish_range = [&](const IndexRange range) {
    for (const int dirty_i : range) {
      const int grid = grids[dirty_i];
      const Span<float3> staged_grid = staged.as_span().slice(
          compact_staging ? staged_offsets[dirty_i] : int64_t(dirty_i) * area,
          compact_staging ? exact_sample_counts[dirty_i] : area);
      int staged_sample = 0;
      float (*layer_grid)[3] =
          bke::multires_layers::grid_ensure_deferred_cache_invalidation(layer, grid);
      if (layer_grid == nullptr) {
        continue;
      }
      const int64_t sample_base = int64_t(grid) * int64_t(area);
      if (lower_level_commit) {
        /* Preserve the layer's existing fine detail and lift only the newly
         * recorded coarse correction.
         *
         * The stored values are tangent-space vectors. Interpolating their
         * components directly is only valid while the tangent frame is
         * effectively constant. A coarse Pose/Rotate deformation can cross
         * strongly changing frames; direct component interpolation then
         * reconstructs a different object-space vector at fine samples and
         * creates spikes when returning to the highest Multires level.
         *
         * Decode the coarse correction to object space, interpolate there,
         * then encode it in every fine sample's own tangent frame. This is the
         * same frame-transport rule used by stable detail preservation: the
         * deformation is continuous in object space while existing fine
         * layer detail remains untouched. */
        Array<float3> object_correction(area);
        for (int cy = 0; cy < side; cy++) {
          for (int cx = 0; cx < side; cx++) {
            const int coarse_i = cy * side + cx;
            const GridCoord coarse_coord{
                grid, float(cx) * inv_side, float(cy) * inv_side};
            float3 coarse_P;
            float3x3 coarse_tangent;
            multires_reshape_evaluate_base_mesh_limit_at_grid(
                &context, &coarse_coord, coarse_P, coarse_tangent);
            object_correction[coarse_i] = coarse_tangent * staged_grid[coarse_i];
          }
        }

        const float fine_inv_side = 1.0f / float(storage_side - 1);
        for (int fy = 0; fy < storage_side; fy++) {
          const int cy = std::min(fy / storage_factor, side - 2);
          const float ty = float(fy - cy * storage_factor) / float(storage_factor);
          for (int fx = 0; fx < storage_side; fx++) {
            const int cx = std::min(fx / storage_factor, side - 2);
            const float tx = float(fx - cx * storage_factor) / float(storage_factor);
            const float3 c00 = object_correction[cy * side + cx];
            const float3 c10 = object_correction[cy * side + cx + 1];
            const float3 c01 = object_correction[(cy + 1) * side + cx];
            const float3 c11 = object_correction[(cy + 1) * side + cx + 1];
            const float3 object_delta = math::interpolate(
                math::interpolate(c00, c10, tx), math::interpolate(c01, c11, tx), ty);

            const GridCoord fine_coord{
                grid, float(fx) * fine_inv_side, float(fy) * fine_inv_side};
            float3 fine_P;
            float3x3 fine_tangent;
            multires_reshape_evaluate_base_mesh_limit_at_grid(
                &context, &fine_coord, fine_P, fine_tangent);
            const float3 tangent_delta = use_fast_tangent_solve ?
                                             multires_sculpt_tangent_solve_fast(
                                                 fine_tangent, object_delta) :
                                             math::invert(fine_tangent) * object_delta;
            add_v3_v3(layer_grid[fy * storage_side + fx], tangent_delta);
          }
        }
      }
      else {
        for (int i = 0; i < area; i++) {
          if (use_exact_samples &&
              !ccg.sculpt_dirty_position_sample_flags[sample_base + i])
          {
            continue;
          }
          copy_v3_v3(layer_grid[i], staged_grid[compact_staging ? staged_sample++ : i]);
        }
      }
      BLI_assert(!compact_staging || staged_sample == staged_grid.size());
      publish_ok[dirty_i] = 1;
    }
  };

  const char *parallel_publish_env = BLI_getenv("BLENDER_SCULPT_PARALLEL_PUBLISH");
  const bool parallel_publish_enabled =
      parallel_publish_env == nullptr || parallel_publish_env[0] == '\0' ||
      parallel_publish_env[0] != '0';
  /* LAYER_COMMIT_SMALL_GRID_PUBLISH_V1: the same independent payload writes
   * also benefit from batching when low-level grids are numerous. All solves
   * and journal validation still finish before publication starts. */
  const char *small_publish_env = BLI_getenv("BLENDER_SCULPT_COMMIT_PUBLISH_SMALL_GRIDS");
  const bool small_publish_enabled = small_publish_env != nullptr &&
                                     small_publish_env[0] == '1' &&
                                     small_publish_env[1] == '\0';
  const int64_t publish_work_samples = int64_t(grids.size()) * int64_t(area);
  use_parallel_publish =
      parallel_publish_enabled && grids.size() >= 8 &&
      (area >= 64 || (small_publish_enabled && publish_work_samples >= 65536));
  const int publish_grain = area >= 64 ? 32 : std::max(32, 4096 / area);
  if (commit_trace && small_publish_enabled) {
    std::printf("[LAYER_COMMIT_PUBLISH_POLICY] parallel=%d grain=%d grids=%lld "
                "area=%d work_samples=%lld\n",
                int(use_parallel_publish), publish_grain,
                static_cast<long long>(grids.size()), area,
                static_cast<long long>(publish_work_samples));
  }

  if (use_parallel_publish) {
    threading::parallel_for(grids.index_range(), publish_grain, publish_range);
  }
  else {
    publish_range(grids.index_range());
  }

  /* All payload writes above belong to one atomic commit publication. Cache
   * contents are not observed until this operation returns, so invalidate once
   * instead of taking the global cache mutex once per newly allocated grid. */
  bke::multires_layers::weight_hot_delta_cache_invalidate(&layer);

  for (const int ok : publish_ok) {
    if (ok == 0) {
      return MultiresLocalCommitResult::Failure;
    }
  }

  }

  const double commit_publish_ms =
      commit_trace ? (BLI_time_now_seconds() - commit_publish_start) * 1000.0 : 0.0;

  if (commit_trace) {
    const double commit_total_ms = (BLI_time_now_seconds() - commit_total_start) * 1000.0;
    std::printf(
        "[LAYER_COMMIT_LOCAL] grids=%d/%d samples=%lld/%lld area=%d sample_mode=%s "
        "parallel=%d publish_parallel=%d "
        "context=%.3fms alloc=%.3fms solve=%.3fms publish=%.3fms total=%.3fms\n",
        int(grids.size()),
        ccg.grids_num,
        static_cast<long long>(solved_sample_count),
        static_cast<long long>(full_sample_count),
        area,
        use_exact_samples ? "EXACT" : "GRID_FALLBACK",
        use_parallel_solve ? 1 : 0,
        use_parallel_publish ? 1 : 0,
        commit_context_ms,
        commit_alloc_ms,
        commit_solve_ms,
        commit_publish_ms,
        commit_total_ms);
  }

  if (commit_trace) {
    const double used_mib = double(commit_frame_cached_grids) * double(area) *
                            double(sizeof(MultiresCommitBaseFrame)) /
                            (1024.0 * 1024.0);
    const double capacity_mib = double(commit_frame_capacity) * double(area) *
                                double(sizeof(MultiresCommitBaseFrame)) /
                                (1024.0 * 1024.0);
    std::printf(
        "[LAYER_COMMIT_FRAME_CACHE] v=4 mode=%s reset=%d hit=%d build=%d replace=%d bypass=%d "
        "cached=%d/%d used=%.1fMiB capacity=%.1fMiB lookup=%.3fms\n",
        commit_frame_cache_enabled ? "ON" : "OFF",
        commit_frame_cache_reset ? 1 : 0,
        commit_frame_hit_grids,
        commit_frame_build_grids,
        commit_frame_replace_grids,
        commit_frame_bypass_grids,
        commit_frame_cached_grids,
        commit_frame_capacity,
        used_mib,
        capacity_mib,
        commit_frame_cache_ms);
  }

  if (commit_trace) {
    std::printf("[LAYER_COMMIT_TANGENT] mode=%s\n",
                use_fast_tangent_solve ? "FAST_GRAM" : "LEGACY_INVERSE");
    if (commit_frame_cache_enabled) {
      std::printf("[LAYER_COMMIT_CACHE_SOLVE] mode=DUAL_FAST\n");
      std::printf("[LAYER_COMMIT_FRAME_BUILD] mode=%s\n",
                  commit_frame_batch_build_enabled ? "GRID_BATCH_FAST" : "LEGACY_SAMPLE");
      std::printf("[LAYER_COMMIT_HOT_LOOP] cached=%d general=%d\n",
                  commit_cached_hot_grids,
                  int(grids.size()) - commit_cached_hot_grids);
      std::printf(
          "[LAYER_COMMIT_DENSE_SAMPLES] mode=%s threshold=97.5%% hot_grids=%d extra=%lld\n",
          dense_sample_bypass_enabled ? "ON" : "OFF",
          commit_dense_sample_hot_grids,
          static_cast<long long>(commit_dense_sample_extra));
    }
  }

  if (r_route_reason) {
    *r_route_reason = "local_success";
  }
  return MultiresLocalCommitResult::Success;
}

/* B01-A: detached, bounded native reference. A pre-publication snapshot
 * retains numeric arrays only, not borrowed master/evaluator pointers. */
struct Perf06CanonicalBefore {
  Array<float3> positions, normals;
  Array<float> live_masks;
  Array<uint8_t> live_hidden;
  bool channels_captured = false;
  /* Only detached pre-reference topology and immutable Far assets survive.
   * No displacement binding, numeric evaluator or borrowed master arrays. */
  std::unique_ptr<bke::subdiv::Subdiv, decltype(&bke::subdiv::free)> retained_topology{
      nullptr, bke::subdiv::free};
};

/* Snapshot the independent protection channels before any master store.
 * A missing channel represents zero, not missing diagnostic evidence. */
static bool multires_perf06_capture_protection(const SubdivCCG &ccg,
                                              Perf06CanonicalBefore &before)
{
  const int64_t count = ccg.positions.size();
  if (count <= 0 || count > 1048576 || ccg.grid_area <= 0 ||
      count != int64_t(ccg.grids_num) * ccg.grid_area ||
      (!ccg.masks.is_empty() && ccg.masks.size() != count) ||
      (!ccg.grid_hidden.is_empty() &&
       (ccg.grid_hidden.size() != ccg.grids_num ||
        ccg.grid_hidden.group_size() != ccg.grid_area)))
  {
    return false;
  }
  before.live_masks = Array<float>(count, 0.0f);
  before.live_hidden = Array<uint8_t>(count, uint8_t(0));
  for (const int64_t i : ccg.positions.index_range()) {
    if (!ccg.masks.is_empty()) before.live_masks[i] = ccg.masks[i];
    if (!ccg.grid_hidden.is_empty()) {
      before.live_hidden[i] = uint8_t(bool(ccg.grid_hidden[i / ccg.grid_area][i % ccg.grid_area]));
    }
    if (!std::isfinite(before.live_masks[i]) ||
        before.live_masks[i] < 0.0f || before.live_masks[i] > 1.0f) return false;
  }
  return true;
}

static std::unique_ptr<SubdivCCG> multires_perf06_full_reference(
    const Mesh &mesh,
    const MultiresModifierData &mmd,
    const SubdivCCG &ccg,
    const MultiresSculptLayer *axis_layer,
    const Span<bke::subdiv::MultiresAxisCorrection> axis_shadow,
    const Span<bke::subdiv::MultiresRawPositionCorrection> raw_shadow,
    const Span<bke::subdiv::MultiresTangentLowCorrection> tangent_low,
    const bool bind_staged_residuals)
{
  using namespace bke::subdiv;
  const int side = ccg.grid_size;
  if (ccg.level != mmd.totlvl || side < 3 || side > 257 ||
      ccg.positions.is_empty() || ccg.positions.size() > 1048576 ||
      ccg.normals.size() != ccg.positions.size() ||
      ccg.grid_area != int64_t(side) * side ||
      ccg.grids_num != mesh.corners_num || ccg.faces.size() != mesh.faces_num ||
      ccg.positions.size() != int64_t(ccg.grids_num) * ccg.grid_area ||
      mmd.sculpt_displacement_enabled || mmd.sculpt_shrinkwrap_enabled ||
      CustomData_external_test(const_cast<CustomData *>(&mesh.corner_data), CD_MDISPS))
  {
    return {};
  }
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.base_deltas || layer.base_verts_num != 0) return {};
  }
  Settings settings;
  BKE_multires_subdiv_settings_init(&settings, &mmd);
  std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)> subdiv(
      new_from_mesh(&settings, &mesh), bke::subdiv::free);
  if (!subdiv) return {};
  displacement_attach_from_multires(subdiv.get(), &mesh, &mmd, float4x4::identity());
  if (!subdiv->displacement_evaluator ||
      (bind_staged_residuals &&
       (!raw_shadow.is_empty() || !tangent_low.is_empty() ||
        !displacement_bind_staged_corrections(*subdiv, mesh, mmd, axis_layer != nullptr))) ||
      (!bind_staged_residuals && [&]() {
        for (const auto &entry : mmd.sculpt_layers)
          if (bke::multires_layers::axis_stage_present(entry)) return true;
        return false;
      }()) ||
      (!axis_shadow.is_empty() &&
       (!axis_layer || !displacement_set_multires_axis_shadow(*subdiv, *axis_layer, axis_shadow))) ||
      !eval_begin_from_mesh(subdiv.get(), &mesh, SUBDIV_EVALUATOR_TYPE_CPU))
  {
    return {};
  }
  if (!raw_shadow.is_empty()) {
    if (!axis_layer || raw_shadow.size() > 128) return {};
    const Span<int> offsets = face_ptex_offset_get(subdiv.get());
    if (offsets.is_empty()) return {};
    for (const int64_t i : raw_shadow.index_range()) {
      const auto &item = raw_shadow[i];
      if (item.ptex < 0 || item.ptex >= offsets.last() ||
          !std::isfinite(item.u) || !std::isfinite(item.v) ||
          item.u < 0.0f || item.u > 1.0f || item.v < 0.0f || item.v > 1.0f ||
          (i && !raw_shadow[i - 1].key_less(item))) return {};
      if (!std::isfinite(item.weighted_low_strength) ||
          (item.weighted_low_strength != 0.0f &&
           (!bke::multires_layers::is_effective(*axis_layer) ||
            item.weighted_low_strength != axis_layer->strength))) return {};
      bool changed = false;
      for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(item.expected[axis]) || !std::isfinite(item.delta[axis])) return {};
        changed |= item.delta[axis] != 0.0f;
      }
      if (!changed) return {};
    }
    subdiv->rc2_raw_position_shadow.reinitialize(raw_shadow.size());
    std::copy(raw_shadow.begin(), raw_shadow.end(), subdiv->rc2_raw_position_shadow.begin());
  }
  if (!tangent_low.is_empty()) {
    if (!raw_shadow.is_empty() || !axis_layer || !axis_layer->disps ||
        !bke::multires_layers::is_effective(*axis_layer) ||
        axis_layer->level != mmd.totlvl || axis_layer->grids_num != ccg.grids_num ||
        tangent_low.size() > 128) return {};
    for (const int64_t i : tangent_low.index_range()) {
      const auto &item = tangent_low[i];
      if (item.slot >= uint64_t(ccg.positions.size()) ||
          (i && tangent_low[i - 1].slot >= item.slot)) return {};
      const MDisps &grid = axis_layer->disps[item.slot / ccg.grid_area];
      if (!grid.disps || grid.level != mmd.totlvl || grid.totdisp != ccg.grid_area) return {};
      bool changed = false;
      for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(item.low[axis])) return {};
        changed |= item.low[axis] != 0.0f;
      }
      if (!changed) return {};
    }
    subdiv->rc2_tangent_low_shadow.reinitialize(tangent_low.size());
    std::copy(tangent_low.begin(), tangent_low.end(), subdiv->rc2_tangent_low_shadow.begin());
    subdiv->rc2_tangent_low_directory = axis_layer->disps;
    subdiv->rc2_tangent_low_area = ccg.grid_area;
  }
  /* eval_begin_from_mesh already initializes the displacement binding. */
  const SubdivToCCGSettings settings_ccg{2 * side - 1, true, false};
  auto ref = BKE_subdiv_to_ccg(*subdiv.release(), settings_ccg, mesh, nullptr, false);
  if (!ref || ref->level != ccg.level || ref->grid_size != side ||
      ref->grids_num != ccg.grids_num || ref->positions.size() != ccg.positions.size() ||
      ref->normals.size() != ccg.normals.size() ||
      ref->faces.size() != ccg.faces.size() ||
      ref->grid_to_face_map.size() != ccg.grid_to_face_map.size())
  {
    return {};
  }
  for (int f : ccg.faces.index_range()) {
    if (ref->faces[f].start() != ccg.faces[f].start() ||
        ref->faces[f].size() != ccg.faces[f].size()) return {};
  }
  for (int g : ccg.grid_to_face_map.index_range()) {
    if (ref->grid_to_face_map[g] != ccg.grid_to_face_map[g]) return {};
  }
  return ref;
}

using Perf06PositionPreview = std::unordered_map<
    bke::multires_canonical_seam::Slot, bke::multires_canonical_seam::Position>;

/* AUDIT02: independent protected coordinates, channel equality and
 * actual exercise. Compare candidate against live edited view AND old
 * canonical master; these are distinct baselines. */
static void multires_perf06_review_protection(
    const SubdivCCG &ccg, const SubdivCCG &after,
    const Perf06CanonicalBefore &before, const Perf06PositionPreview &preview)
{
  using bke::multires_reconstruction_audit::Metrics;
  const int64_t n = ccg.positions.size();
  if (!before.channels_captured || before.live_masks.size() != n ||
      before.live_hidden.size() != n || before.positions.size() != n ||
      after.positions.size() != n ||
      (!ccg.masks.is_empty() && ccg.masks.size() != n) ||
      (!ccg.grid_hidden.is_empty() &&
       (ccg.grid_hidden.size() != ccg.grids_num ||
        ccg.grid_hidden.group_size() != ccg.grid_area)))
  {
    std::printf("[PERF06_CANONICAL_PROTECTION] result=INCONCLUSIVE reason=layout authority=0\n");
    return;
  }
  Metrics live, master;
  uint64_t hidden_changed = 0, mask_changed = 0, invalid_masks = 0, selected_protected = 0;
  uint64_t fully_masked = 0, hidden_count = 0, partially_masked = 0;
  uint64_t selected_full = 0, selected_hidden = 0, selected_partial = 0;
  for (int64_t i = 0; i < n; ++i) {
    const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[i];
    const bool hidden = !ccg.grid_hidden.is_empty() &&
                        bool(ccg.grid_hidden[i / ccg.grid_area][i % ccg.grid_area]);
    const float old_mask = before.live_masks[i];
    const bool old_hidden = before.live_hidden[i] != 0;
    mask_changed += std::memcmp(&old_mask, &mask, sizeof(float)) != 0;
    hidden_changed += old_hidden != hidden;
    invalid_masks += !std::isfinite(mask) || mask < 0.0f || mask > 1.0f;
    fully_masked += old_mask >= 1.0f;
    hidden_count += old_hidden;
    partially_masked += old_mask > 0.0f && old_mask < 1.0f;
    const auto it = preview.find(uint64_t(i));
    if (it != preview.end()) {
      selected_full += old_mask >= 1.0f && !old_hidden;
      selected_hidden += old_hidden;
      selected_partial += old_mask > 0.0f && old_mask < 1.0f && !old_hidden;
    }
    if (old_mask < 1.0f && !old_hidden) continue;
    if (it != preview.end()) {
      ++selected_protected;
      live.add(ccg.positions[i], it->second);
    }
    else {
      live.add(ccg.positions[i], ccg.positions[i]);
    }
    master.add(before.positions[i], after.positions[i]);
  }
  const bool exact = live.bit_changed == 0 && master.bit_changed == 0 &&
                     live.nonfinite == 0 && master.nonfinite == 0 &&
                     mask_changed == 0 && hidden_changed == 0 && invalid_masks == 0;
  std::printf("[PERF06_CANONICAL_PROTECTION] result=%s protected=%llu selected_protected=%llu "
              "fully_masked=%llu hidden=%llu partial=%llu live_changed=%llu master_changed=%llu "
              "mask_changed=%llu hidden_changed=%llu nonfinite=%llu invalid_masks=%llu "
              "selected_full=%llu selected_hidden=%llu selected_partial=%llu authority=0\n",
              !exact ? "MISMATCH_OR_INCOMPLETE" :
                  selected_protected ? "EXACT_EXERCISED" : "NOT_EXERCISED",
              static_cast<unsigned long long>(live.samples),
              static_cast<unsigned long long>(selected_protected),
              static_cast<unsigned long long>(fully_masked),
              static_cast<unsigned long long>(hidden_count),
              static_cast<unsigned long long>(partially_masked),
              static_cast<unsigned long long>(live.bit_changed),
              static_cast<unsigned long long>(master.bit_changed),
              static_cast<unsigned long long>(mask_changed),
              static_cast<unsigned long long>(hidden_changed),
              static_cast<unsigned long long>(live.nonfinite + master.nonfinite),
              static_cast<unsigned long long>(invalid_masks),
              static_cast<unsigned long long>(selected_full),
              static_cast<unsigned long long>(selected_hidden),
              static_cast<unsigned long long>(selected_partial));
}

/* No stores to the live view: simulate the entire post-commit coordinate
 * array with a sparse overlay. Distinguish missing master-change coverage
 * from existing live drift. Normals are separate, not ready for publication. */
static void multires_perf06_review_preview(
    const SubdivCCG &ccg,
    const SubdivCCG &after,
    const Perf06CanonicalBefore &before,
    const Perf06PositionPreview &preview)
{
  using bke::multires_reconstruction_audit::Metrics;
  if (before.positions.size() != after.positions.size() ||
      before.normals.size() != after.normals.size() || preview.empty())
  {
    std::printf("[PERF06_CANONICAL_COVERAGE_ORACLE] result=INCONCLUSIVE samples=0 bit_changed=0 nonfinite=0 authority=0\n");
    return;
  }
  Metrics excluded, included, simulated, normals;
  /* XPERF-N2 distinguishes the two outer rings from strict interior.
   * Reuse the existing independent pre/post snapshot and traversal, not
   * another normal producer or a second queue implementation. */
  const char *history_env = BLI_getenv("BLENDER_MULTIRES_LAYER_F18_COMPARE");
  const bool history = history_env && std::strcmp(history_env, "1") == 0 &&
                       ccg.grid_size >= 2 && ccg.grid_area == ccg.grid_size * ccg.grid_size &&
                       ccg.normals.size() == ccg.positions.size() &&
                       after.positions.size() == ccg.positions.size() &&
                       after.normals.size() == ccg.normals.size();
  Metrics live_positions[3], live_normals[3], master_positions[3], master_normals[3];
  uint64_t changed_normals_outside_position_grids = 0;
  std::unordered_set<int> position_grids;
  for (const auto &entry : preview) {
    position_grids.insert(int(entry.first / ccg.grid_area));
  }
  for (const int64_t i : ccg.positions.index_range()) {
    const auto it = preview.find(uint64_t(i));
    if (it == preview.end()) {
      excluded.add(before.positions[i], after.positions[i]);
      simulated.add(ccg.positions[i], after.positions[i]);
    }
    else {
      included.add(before.positions[i], after.positions[i]);
      simulated.add(it->second, after.positions[i]);
    }
    if (history) {
      const int side = ccg.grid_size;
      const int local = int(i % ccg.grid_area);
      const int x = local % side, y = local / side;
      const int ring = std::min({x, y, side - 1 - x, side - 1 - y, 2});
      live_positions[ring].add(ccg.positions[i], after.positions[i]);
      live_normals[ring].add(ccg.normals[i], after.normals[i]);
      master_positions[ring].add(before.positions[i], after.positions[i]);
      master_normals[ring].add(before.normals[i], after.normals[i]);
    }
    const uint64_t previous = normals.bit_changed;
    normals.add(before.normals[i], after.normals[i]);
    if (normals.bit_changed != previous && !position_grids.count(int(i / ccg.grid_area))) {
      ++changed_normals_outside_position_grids;
    }
  }
  if (history) {
    for (int ring = 0; ring < 3; ++ring) {
      std::printf("[PERF06_F18_HISTORY] ring=%d samples=%llu live_position_changed=%llu "
                  "live_normal_changed=%llu master_position_changed=%llu master_normal_changed=%llu "
                  "nonfinite=%llu authority=0\n",
                  ring, static_cast<unsigned long long>(live_positions[ring].samples),
                  static_cast<unsigned long long>(live_positions[ring].bit_changed),
                  static_cast<unsigned long long>(live_normals[ring].bit_changed),
                  static_cast<unsigned long long>(master_positions[ring].bit_changed),
                  static_cast<unsigned long long>(master_normals[ring].bit_changed),
                  static_cast<unsigned long long>(live_positions[ring].nonfinite +
                      live_normals[ring].nonfinite + master_positions[ring].nonfinite +
                      master_normals[ring].nonfinite));
    }
  }
  const bool covered = excluded.samples > 0 && included.samples == preview.size() &&
                       excluded.bit_changed == 0 && excluded.nonfinite == 0 &&
                       included.nonfinite == 0;
  std::printf("[PERF06_CANONICAL_COVERAGE_ORACLE] result=%s samples=%llu bit_changed=%llu "
              "nonfinite=%llu changed_inside=%llu authority=0\n",
              covered ? "EXACT" : "MISMATCH_OR_INCOMPLETE",
              static_cast<unsigned long long>(excluded.samples),
              static_cast<unsigned long long>(excluded.bit_changed),
              static_cast<unsigned long long>(excluded.nonfinite + included.nonfinite),
              static_cast<unsigned long long>(included.bit_changed));
  std::printf("[PERF06_CANONICAL_PREVIEW] result=%s targets=%llu samples=%llu "
              "bit_changed=%llu nonfinite=%llu live_stores=0 authority=0\n",
              simulated.comparable() && simulated.bit_changed == 0 ?
                  "EXACT" : "MISMATCH_OR_INCOMPLETE",
              static_cast<unsigned long long>(preview.size()),
              static_cast<unsigned long long>(simulated.samples),
              static_cast<unsigned long long>(simulated.bit_changed),
              static_cast<unsigned long long>(simulated.nonfinite));
  std::printf("[PERF06_CANONICAL_NORMAL_HALO] samples=%llu changed=%llu outside_position_grids=%llu "
              "nonfinite=%llu authority=0\n",
              static_cast<unsigned long long>(normals.samples),
              static_cast<unsigned long long>(normals.bit_changed),
              static_cast<unsigned long long>(changed_normals_outside_position_grids),
              static_cast<unsigned long long>(normals.nonfinite));
  std::fflush(stdout);
}

/* B02: compute normals from RAW evaluator positions, not from already
 * stitched positions. Reproduce native quad input and accumulator order.
 * The same six-stage stitch schedule applies to the resulting normals.
 * Bounded diagnostic; not a hot-path cache and no live stores. */
template<typename RawQuery, typename Lookup>
static bool multires_perf06_normal_preview(
    const SubdivCCG &ccg,
    const std::vector<int> &seed_grids,
    const RawQuery &raw_query,
    const Lookup &lookup,
    Perf06PositionPreview &normal_preview,
    const bool shared_raw,
    const bool force_tile_check = false)
{
  using namespace bke::multires_canonical_seam;
  const int side = ccg.grid_size, area = ccg.grid_area;
  const Slot extent = uint64_t(ccg.positions.size());
  std::unordered_set<Slot> targets;
  if (seed_grids.empty() || uint64_t(seed_grids.size()) * uint64_t(area) > 65536) {
    return false;
  }
  for (int grid : seed_grids) {
    if (grid < 0 || grid >= ccg.grids_num) return false;
    for (int i = 0; i < area; ++i) targets.insert(uint64_t(grid) * area + i);
  }
  if (!Plan::forward_closure(extent, targets, lookup)) return false;
  Plan plan(extent);
  for (Slot slot : targets) if (!plan.target(slot)) return false;
  for (int stage = 5; stage >= 0; --stage) {
    if (!plan.reverse_stage_local(stage, lookup)) return false;
  }
  Perf06PositionPreview raw;
  const auto read = [&](Slot slot, Position &value) {
    /* The upstream per-commit cache already stores the same raw coordinates.
     * Retain the old bounded independent path when that cache is disabled. */
    if (shared_raw) {
      if (slot >= extent || !raw_query(slot, value)) return false;
      for (float v : value) if (!std::isfinite(v)) return false;
      return true;
    }
    const auto it = raw.find(slot);
    if (it != raw.end()) {
      value = it->second;
      return true;
    }
    if (slot >= extent || raw.size() >= 131072 || !raw_query(slot, value)) return false;
    for (float v : value) if (!std::isfinite(v)) return false;
    raw.emplace(slot, value);
    return true;
  };
  Perf06PositionPreview quads;
  const auto quad = [&](Slot base, int x, int y, Position &out) {
    const Slot id = base + uint64_t(y) * side + x;
    const auto it = quads.find(id);
    if (it != quads.end()) {
      out = it->second;
      return true;
    }
    Position a, b, c, d;
    if (quads.size() >= 131072 ||
        !read(id + side, a) || !read(id + side + 1, b) ||
        !read(id + 1, c) || !read(id, d)) return false;
    normal_quad_v3(out.data(), a.data(), b.data(), c.data(), d.data());
    for (float v : out) if (!std::isfinite(v)) return false;
    quads.emplace(id, out);
    return true;
  };
  const auto query_normal = [&](Slot slot, Position &value) {
    const Slot base = (slot / area) * area;
    const int local = int(slot % area), x = local % side, y = local / side;
    const int width = side - 1;
    float acc[3] = {0.0f, 0.0f, 0.0f};
    int count = 0;
    const auto add = [&](int a, int b) {
      Position n;
      if (!quad(base, a, b, n)) return false;
      add_v3_v3(acc, n.data());
      ++count;
      return true;
    };
    if (x < width && y < width && !add(x, y)) return false;
    if (x >= 1) {
      if (y < width && !add(x - 1, y)) return false;
      if (y >= 1 && !add(x - 1, y - 1)) return false;
    }
    if (y >= 1 && x < width && !add(x, y - 1)) return false;
    if (count == 0) return false;
    mul_v3_v3fl(value.data(), acc, 1.0f / count);
    return true;
  };
  const bool complete = plan.replay(query_normal, [&](const auto &values) {
    for (Slot slot : targets) {
      if (!normal_preview.emplace(slot, values.at(slot)).second) return false;
    }
    return normal_preview.size() == targets.size();
  });
  /* F19-A1: XPERF's actual tile kernel, compared to the existing scalar
   * RAW normal query. Same raw coordinates/quad provider, no seam replay
   * substitution and no extra live stores. Bound work independently. */
  const char *tile_env = BLI_getenv("BLENDER_MULTIRES_LAYER_F18_COMPARE");
  if (complete && (force_tile_check || (tile_env && std::strcmp(tile_env, "1") == 0)) &&
      side >= 5) {
    try {
      using bke::multires_reconstruction_audit::Metrics;
      using bke::xperf::normal_tile;
      using bke::xperf::normal_tile_side;
      Metrics metrics, stitched;
      int tiles = 0, failed = 0;
      uint64_t missing_stitched = 0;
      /* F19-A2: the enclosing normal preview admits at most 65536 seed
       * samples. Verify all strict-interior slots of unique seed grids,
       * not just a prefix. Coverage is explicit and never inferred from
       * a matching subset. The post-stitch overlay is a separate comparison. */
      std::vector<int> ordered(seed_grids.begin(), seed_grids.end());
      std::sort(ordered.begin(), ordered.end());
      const bool unique = std::adjacent_find(ordered.begin(), ordered.end()) == ordered.end();
      const uint64_t expected = uint64_t(ordered.size()) * uint64_t(side - 4) *
                                uint64_t(side - 4);
      if (!unique || expected == 0 || expected > 65536) {
        std::printf("[PERF06_F19_RAW_TILE] result=INCONCLUSIVE reason=coverage authority=0\n");
        std::fflush(stdout);
        return complete;
      }
      for (int grid : ordered) {
        const Slot base = uint64_t(grid) * area;
        for (int y = 2; y < side - 2; y += normal_tile_side) {
          for (int x = 2; x < side - 2; x += normal_tile_side) {
            const int w = std::min(normal_tile_side, side - 2 - x);
            const int h = std::min(normal_tile_side, side - 2 - y);
            bool valid = true;
            const auto tile_quad = [&](int qx, int qy) {
              Position n{};
              if (valid && !quad(base, qx, qy, n)) valid = false;
              return n;
            };
            const auto combine = [](const Position &a, const Position &b,
                                    const Position &c, const Position &d) {
              Position n{};
              add_v3_v3(n.data(), a.data());
              add_v3_v3(n.data(), b.data());
              add_v3_v3(n.data(), c.data());
              add_v3_v3(n.data(), d.data());
              mul_v3_fl(n.data(), 0.25f);
              return n;
            };
            const bool accepted = normal_tile<Position>(side, x, y, w, h, tile_quad, combine,
                [&](int sx, int sy, const Position &v) {
                  if (!valid) return;
                  Position scalar;
                  if (!query_normal(base + uint64_t(sy) * side + sx, scalar)) {
                    valid = false;
                    return;
                  }
                  metrics.add(scalar, v);
                  const auto post = normal_preview.find(base + uint64_t(sy) * side + sx);
                  if (post == normal_preview.end()) ++missing_stitched;
                  else stitched.add(post->second, v);
                });
            ++tiles;
            failed += !accepted || !valid;
          }
        }
      }
      const bool full = !failed && metrics.comparable() && metrics.samples == expected;
      std::printf("[PERF06_F19_RAW_TILE] result=%s tiles=%d failed=%d samples=%llu "
                  "expected=%llu bit_changed=%llu nonfinite=%llu authority=0\n",
                  !full ? "INCONCLUSIVE" : metrics.bit_changed ? "MISMATCH" : "MATCH_FULL_SEEDS",
                  tiles, failed, static_cast<unsigned long long>(metrics.samples),
                  static_cast<unsigned long long>(expected),
                  static_cast<unsigned long long>(metrics.bit_changed),
                  static_cast<unsigned long long>(metrics.nonfinite));
      std::printf("[PERF06_F19_STITCHED_INTERIOR] result=%s samples=%llu expected=%llu "
                  "missing=%llu bit_changed=%llu nonfinite=%llu authority=0\n",
                  !full || missing_stitched || !stitched.comparable() ||
                          stitched.samples != expected ? "INCONCLUSIVE" :
                      stitched.bit_changed ? "MISMATCH" : "MATCH_FULL_SEEDS",
                  static_cast<unsigned long long>(stitched.samples),
                  static_cast<unsigned long long>(expected),
                  static_cast<unsigned long long>(missing_stitched),
                  static_cast<unsigned long long>(stitched.bit_changed),
                  static_cast<unsigned long long>(stitched.nonfinite));
    }
    catch (const std::bad_alloc &) {
      std::printf("[PERF06_F19_RAW_TILE] result=INCONCLUSIVE reason=allocation authority=0\n");
    }
    std::fflush(stdout);
  }
  return complete;
}

/* F18-D2: detached packed representation of CURRENT live normal bands.
 * This is not a cache across strokes: pending normal work may still affect
 * the band. Compare retained and canonically patched copies independently.
 * No dense retirement, no mutation or consumption of operational queues. */
static void multires_perf06_review_normal_band(
    const SubdivCCG &ccg,
    const SubdivCCG &reference,
    const Perf06PositionPreview &normals)
{
  using bke::multires_reconstruction_audit::Metrics;
  using bke::xperf::NormalBandLayout;
  using bke::xperf::NormalBits;
  const char *env = BLI_getenv("BLENDER_MULTIRES_LAYER_F18_COMPARE");
  if (!env || std::strcmp(env, "1") != 0) return;
  NormalBandLayout layout;
  uint64_t count = 0;
  constexpr uint64_t budget = 8 * 1024 * 1024;
  if (ccg.grid_size <= 0 || ccg.grid_area <= 0 || ccg.grids_num <= 0 ||
      !layout.init(uint64_t(ccg.grid_size)) || layout.area != uint64_t(ccg.grid_area) ||
      ccg.normals.size() != int64_t(ccg.grids_num) * ccg.grid_area ||
      reference.normals.size() != ccg.normals.size() ||
      !layout.payload_count(uint64_t(ccg.grids_num), budget, count))
  {
    std::printf("[PERF06_F18_NORMAL_BAND] result=INCONCLUSIVE reason=layout_or_budget authority=0\n");
    return;
  }
  std::unique_ptr<NormalBits[]> band(new (std::nothrow) NormalBits[size_t(count)]);
  if (!band) {
    std::printf("[PERF06_F18_NORMAL_BAND] result=INCONCLUSIVE reason=allocation authority=0\n");
    return;
  }
  for (int g = 0; g < ccg.grids_num; ++g) {
    if (!layout.visit([&](uint64_t x, uint64_t y, uint64_t i) {
          NormalBits &dst = band[uint64_t(g) * layout.band + i];
          const float3 &v = ccg.normals[int64_t(g) * ccg.grid_area + y * layout.side + x];
          for (int axis = 0; axis < 3; ++axis) {
            std::memcpy(&dst[axis], &v[axis], sizeof(float));
          }
        }))
    {
      std::printf("[PERF06_F18_NORMAL_BAND] result=INCONCLUSIVE reason=pack authority=0\n");
      return;
    }
  }
  Metrics copy, retained, patched, interior;
  uint64_t band_overlay = 0, interior_overlay = 0;
  for (int64_t slot : ccg.normals.index_range()) {
    const uint64_t g = uint64_t(slot) / layout.area, local = uint64_t(slot) % layout.area;
    uint64_t i = 0;
    const auto it = normals.find(uint64_t(slot));
    const auto &live = ccg.normals[slot];
    const auto &ref = reference.normals[slot];
    if (layout.index(local % layout.side, local / layout.side, i)) {
      NormalBits &bits = band[g * layout.band + i];
      std::array<float, 3> v;
      for (int axis = 0; axis < 3; ++axis) {
        std::memcpy(&v[axis], &bits[axis], sizeof(float));
      }
      copy.add(live, v);
      retained.add(ref, v);
      if (it != normals.end()) {
        ++band_overlay;
        for (int axis = 0; axis < 3; ++axis) {
          std::memcpy(&bits[axis], &it->second[axis], sizeof(float));
          std::memcpy(&v[axis], &bits[axis], sizeof(float));
        }
      }
      patched.add(ref, v);
    }
    else if (it != normals.end()) {
      ++interior_overlay;
      interior.add(ref, it->second);
    }
    else {
      interior.add(ref, live);
    }
  }
  const uint64_t nonfinite = copy.nonfinite + retained.nonfinite + patched.nonfinite +
                             interior.nonfinite;
  const bool complete = copy.samples == count && retained.samples == count &&
                        patched.samples == count &&
                        count + interior.samples == uint64_t(ccg.normals.size()) &&
                        band_overlay + interior_overlay == uint64_t(normals.size());
  std::printf("[PERF06_F18_NORMAL_BAND] result=%s band=%llu interior=%llu bytes=%llu "
              "copy_changed=%llu retained_changed=%llu patched_changed=%llu "
              "interior_changed=%llu band_overlay=%llu interior_overlay=%llu "
              "nonfinite=%llu live_stores=0 authority=0\n",
              !complete || nonfinite || copy.bit_changed ? "INCONCLUSIVE" :
                  patched.bit_changed || interior.bit_changed ? "MISMATCH" : "EXACT_SHADOW",
              static_cast<unsigned long long>(count),
              static_cast<unsigned long long>(interior.samples),
              static_cast<unsigned long long>(count * sizeof(NormalBits)),
              static_cast<unsigned long long>(copy.bit_changed),
              static_cast<unsigned long long>(retained.bit_changed),
              static_cast<unsigned long long>(patched.bit_changed),
              static_cast<unsigned long long>(interior.bit_changed),
              static_cast<unsigned long long>(band_overlay),
              static_cast<unsigned long long>(interior_overlay),
              static_cast<unsigned long long>(nonfinite));
  std::fflush(stdout);
}

/* B02-C: simulate leaf bounds and ancestors without consuming existing
 * operational queues. A dirty normal node is only a possible retirement
 * candidate if every one of its slots is in the prepared normal overlay.
 * Even that is not permission to consume it: unrelated dirty nodes can
 * still stitch into a prepared region, and baseline authority is separate. */
static bool multires_perf06_review_derived_queues(
    const bke::pbvh::Tree &pbvh,
    const SubdivCCG &ccg,
    const SubdivCCG &reference,
    const Perf06PositionPreview &positions,
    const Perf06PositionPreview &normals,
    const std::unordered_set<int> &selected_nodes)
{
  using bke::multires_reconstruction_audit::Metrics;
  const auto nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  if (nodes.is_empty() || nodes.size() > 262144 ||
      ccg.positions.size() != reference.positions.size()) return false;
  IndexMaskMemory normal_memory, bounds_memory;
  const IndexMask normal_pending = pbvh.pending_normal_nodes_perf06(normal_memory);
  const IndexMask bounds_pending = pbvh.pending_bounds_nodes_perf06(bounds_memory);
  const auto leaf_valid = [&](int64_t id) {
    return id >= 0 && id < nodes.size() &&
           (nodes[id].flag_ & bke::pbvh::Node::Leaf) &&
           !nodes[id].grids().is_empty();
  };
  uint64_t covered = 0, partial = 0, outside = 0;
  bool valid = true;
  normal_pending.foreach_index([&](const int64_t i) {
    if (!leaf_valid(i)) {
      valid = false;
      return;
    }
    uint64_t count = 0, hits = 0;
    for (int grid : nodes[i].grids()) {
      if (grid < 0 || grid >= ccg.grids_num) {
        valid = false;
        return;
      }
      for (int j = 0; j < ccg.grid_area; ++j) {
        hits += normals.count(uint64_t(grid) * ccg.grid_area + j);
        ++count;
      }
    }
    if (hits == count && count != 0) ++covered;
    else if (hits != 0) ++partial;
    else ++outside;
  });
  std::unordered_set<int> refresh = selected_nodes;
  bounds_pending.foreach_index([&](const int64_t i) {
    if (!leaf_valid(i)) valid = false;
    else refresh.insert(int(i));
  });
  for (int i : refresh) if (!leaf_valid(i)) valid = false;
  if (!valid) return false;
  std::printf("[PERF06_CANONICAL_QUEUE_PLAN] result=OBSERVED normal_pending=%lld "
              "fully_covered=%llu partial=%llu outside=%llu bounds_pending=%lld "
              "planned_bounds=%llu consumed=0 authority=0\n",
              static_cast<long long>(normal_pending.size()),
              static_cast<unsigned long long>(covered),
              static_cast<unsigned long long>(partial),
              static_cast<unsigned long long>(outside),
              static_cast<long long>(bounds_pending.size()),
              static_cast<unsigned long long>(refresh.size()));
  /* A complete small-fixture oracle checks untouched live leaf bounds too.
   * Recompute planned leaves using the simulated coordinate overlay, and
   * compute reference leaves in native grid/sample order. Validate tree
   * ordering before reverse traversal; reject malformed partitions. */
  Array<Bounds<float3>> candidate(nodes.size()), oracle(nodes.size());
  Array<uint8_t> affected(nodes.size(), uint8_t(0));
  Array<int> owner(ccg.grids_num, -1);
  uint64_t refreshed_leaves = 0, ancestors = 0;
  Metrics leaf, parent, untouched;
  const auto empty_bounds = []() -> Bounds<float3> {
    return {float3(std::numeric_limits<float>::max()),
            float3(std::numeric_limits<float>::lowest())};
  };
  for (int64_t i = nodes.size(); i-- > 0;) {
    const auto &node = nodes[i];
    if (node.flag_ & bke::pbvh::Node::Leaf) {
      if (!leaf_valid(i)) return false;
      auto a = empty_bounds(), b = empty_bounds();
      const bool update = refresh.count(int(i)) != 0;
      for (int grid : node.grids()) {
        if (grid < 0 || grid >= ccg.grids_num || owner[grid] != -1) return false;
        owner[grid] = int(i);
        const uint64_t start = uint64_t(grid) * ccg.grid_area;
        for (int j = 0; j < ccg.grid_area; ++j) {
          const uint64_t slot = start + j;
          const float3 ref = reference.positions[int64_t(slot)];
          if (!std::isfinite(ref.x) || !std::isfinite(ref.y) || !std::isfinite(ref.z)) return false;
          math::min_max(ref, b.min, b.max);
          if (update) {
            const auto it = positions.find(slot);
            const float3 v = it == positions.end() ? ccg.positions[int64_t(slot)] :
                float3(it->second[0], it->second[1], it->second[2]);
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) return false;
            math::min_max(v, a.min, a.max);
          }
        }
      }
      candidate[i] = update ? a : node.bounds();
      oracle[i] = b;
      affected[i] = uint8_t(update);
      refreshed_leaves += update;
      Metrics &m = update ? leaf : untouched;
      m.add(candidate[i].min, b.min);
      m.add(candidate[i].max, b.max);
    }
    else {
      const int64_t l = node.children_offset_, r = l + 1;
      if (l <= i || r >= nodes.size() || nodes[l].parent_ != i || nodes[r].parent_ != i) {
        return false;
      }
      affected[i] = uint8_t(affected[l] || affected[r]);
      ancestors += affected[i] != 0;
      oracle[i] = bounds::merge(oracle[l], oracle[r]);
      candidate[i] = affected[i] ? bounds::merge(candidate[l], candidate[r]) : node.bounds();
      Metrics &m = affected[i] ? parent : untouched;
      m.add(candidate[i].min, oracle[i].min);
      m.add(candidate[i].max, oracle[i].max);
    }
    if ((i == 0 && node.parent_ != -1) ||
        (i != 0 && (node.parent_ < 0 || node.parent_ >= i ||
                    (nodes[node.parent_].flag_ & bke::pbvh::Node::Leaf) ||
                    (nodes[node.parent_].children_offset_ != i &&
                     int64_t(nodes[node.parent_].children_offset_) + 1 != i)))) return false;
  }
  for (int i : owner) if (i == -1) return false;
  const uint64_t changes = leaf.bit_changed + parent.bit_changed + untouched.bit_changed;
  const uint64_t nonfinite = leaf.nonfinite + parent.nonfinite + untouched.nonfinite;
  const bool exact = refreshed_leaves > 0 && changes == 0 && nonfinite == 0;
  std::printf("[PERF06_CANONICAL_BOUNDS_PREVIEW] result=%s leaves=%llu ancestors=%llu "
              "samples=%llu bit_changed=%llu nonfinite=%llu untouched_changed=%llu "
              "live_stores=0 authority=0\n",
              exact ? "EXACT" : "MISMATCH_OR_INCOMPLETE",
              static_cast<unsigned long long>(refreshed_leaves),
              static_cast<unsigned long long>(ancestors),
              static_cast<unsigned long long>(leaf.samples + parent.samples + untouched.samples),
              static_cast<unsigned long long>(changes),
              static_cast<unsigned long long>(nonfinite),
              static_cast<unsigned long long>(untouched.bit_changed));
  return exact;
}

/* B01-C preparation only: build a PBVH node footprint for sparse positions
 * AND normals; do not mutate any live node, tag or journal. Compare grid
 * ownership with native node ranges, including missing/duplicate ownership.
 * Full scan is restricted to diagnostic small meshes. */
static bool multires_perf06_preview_nodes(
    const bke::pbvh::Tree &pbvh,
    const SubdivCCG &ccg,
    const Perf06PositionPreview &positions,
    const Perf06PositionPreview &normals,
    SubdivCCG &reference,
    Perf06CanonicalBefore &retired_before)
{
  if (pbvh.type() != bke::pbvh::Type::Grids || ccg.grid_area <= 0) return false;
  const auto nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  if (nodes.is_empty() || ccg.grids_num <= 0) return false;
  std::unordered_set<int> grids;
  for (const auto *preview : {&positions, &normals}) {
    for (const auto &entry : *preview) {
      if (entry.first >= uint64_t(ccg.positions.size())) return false;
      grids.insert(int(entry.first / ccg.grid_area));
    }
  }
  std::unordered_set<int> seen, selected_nodes;
  for (int i : nodes.index_range()) {
    for (int grid : nodes[i].grids()) {
      if (grid < 0 || grid >= ccg.grids_num) return false;
      if (grids.count(grid)) {
        if (!seen.insert(grid).second) return false;
        selected_nodes.insert(i);
      }
    }
  }
  const bool exact = !grids.empty() && seen.size() == grids.size();
  if (exact) {
    if (!multires_perf06_review_derived_queues(
            pbvh, ccg, reference, positions, normals, selected_nodes))
    {
      std::printf("[PERF06_CANONICAL_DERIVED_QUEUE_REVIEW] result=NOT_READY authority=0\n");
    }
    /* Simulate the geometry/normal dirtiness caused by tag_positions_changed.
     * Native update_normals maps the tagged nodes to whole coarse faces and
     * re-stitches positions as well as normals. Run on disposable reference
     * only, after all other reference comparisons have completed.
     * PERF06-F05: simulate the union with the actual outstanding normal
     * queue, not merely the new selection. No queue is consumed here. */
    std::unordered_set<int> refresh_nodes = selected_nodes;
    IndexMaskMemory pending_memory;
    const IndexMask pending = pbvh.pending_normal_nodes_perf06(pending_memory);
    bool union_valid = true;
    pending.foreach_index([&](const int64_t i) {
      if (i < 0 || i >= nodes.size() || !(nodes[i].flag_ & bke::pbvh::Node::Leaf) ||
          nodes[i].grids().is_empty())
      {
        union_valid = false;
        return;
      }
      refresh_nodes.insert(int(i));
    });
    if (!union_valid) {
      std::printf("[PERF06_CANONICAL_PBVH_RESTITCH] result=INCONCLUSIVE scope=QUEUE_UNION authority=0\n");
      return false;
    }
    Vector<int> selected;
    for (int i : refresh_nodes) selected.append(i);
    std::sort(selected.begin(), selected.end());
    IndexMaskMemory node_memory, face_memory;
    const IndexMask node_mask = IndexMask::from_indices(selected.as_span(), node_memory);
    const IndexMask face_mask = bke::pbvh::nodes_to_face_selection_grids(
        reference, nodes, node_mask, face_memory);
    if (!face_mask.is_empty()) {
      /* F08: this is the terminal consumer of the independent precommit
       * snapshot. Its numeric arrays are exclusively owned and no longer
       * needed for the pre/post oracle. Refill them from the disposable
       * postcommit reference instead of allocating two additional arrays.
       * Keep the exact full-array comparison, including excluded samples.
       * Never use live CCG storage as scratch. */
      if (retired_before.positions.size() != reference.positions.size() ||
          retired_before.normals.size() != reference.normals.size() ||
          reference.positions.size() != reference.normals.size() ||
          reference.positions.is_empty())
      {
        std::printf("[PERF06_CANONICAL_PBVH_RESTITCH] result=INCONCLUSIVE reason=scratch_layout authority=0\n");
        return false;
      }
      std::copy(reference.positions.begin(), reference.positions.end(),
                retired_before.positions.begin());
      std::copy(reference.normals.begin(), reference.normals.end(),
                retired_before.normals.begin());
      bke::sculpt_cold_v01::event(
          "PERF06_RESTITCH_SCRATCH_REUSE",
          "pos_bytes=%llu normal_bytes=%llu authority=0",
          static_cast<unsigned long long>(retired_before.positions.size()) * sizeof(float3),
          static_cast<unsigned long long>(retired_before.normals.size()) * sizeof(float3));
      BKE_subdiv_ccg_update_normals(reference, face_mask, nullptr, false);
      bke::multires_reconstruction_audit::Metrics pos, no;
      for (const int64_t i : retired_before.positions.index_range()) {
        pos.add(retired_before.positions[i], reference.positions[i]);
        no.add(retired_before.normals[i], reference.normals[i]);
      }
      std::printf("[PERF06_CANONICAL_PBVH_RESTITCH] result=%s faces=%lld samples=%llu "
                  "position_changed=%llu normal_changed=%llu nonfinite=%llu "
                  "scope=QUEUE_UNION pending=%lld planned=%lld consumed=0 authority=0\n",
                  pos.comparable() && no.comparable() &&
                          pos.bit_changed == 0 && no.bit_changed == 0 ?
                      "EXACT" : "MISMATCH_OR_INCOMPLETE",
                  static_cast<long long>(face_mask.size()),
                  static_cast<unsigned long long>(pos.samples),
                  static_cast<unsigned long long>(pos.bit_changed),
                  static_cast<unsigned long long>(no.bit_changed),
                  static_cast<unsigned long long>(pos.nonfinite + no.nonfinite),
                  static_cast<long long>(pending.size()),
                  static_cast<long long>(selected.size()));
    }
  }
  std::printf("[PERF06_CANONICAL_PBVH_PREVIEW] result=%s grids=%llu nodes=%llu "
              "total_nodes=%lld live_stores=0 authority=0\n",
              exact ? "EXACT" : "MISMATCH_OR_INCOMPLETE",
              static_cast<unsigned long long>(grids.size()),
              static_cast<unsigned long long>(selected_nodes.size()),
              static_cast<long long>(nodes.size()));
  return exact;
}

/* D02: compare the existing evaluator to the fresh detached evaluator.
 * The detached values remain authoritative for the preview. No refine,
 * rebind, evaluator exchange, live stores or retained borrowed pointers.
 * Compare limit position and derivatives independently of composed D. */
struct Perf06LiveEvaluatorAudit {
  bke::subdiv::Subdiv *live = nullptr;
  bke::multires_reconstruction_audit::Metrics final, limit, du, dv;
  uint64_t omitted = 0;
  double query_seconds = 0.0;

  void observe(bke::subdiv::Subdiv &fresh, int ptex, float u, float v,
               const float3 &canonical)
  {
    if (!live) return;
    if (final.samples >= 262144) {
      ++omitted;
      return;
    }
    using namespace bke::subdiv;
    float3 a, au, av, b, bu, bv;
    const double start = BLI_time_now_seconds();
    const float3 current = eval_final_point(live, ptex, u, v);
    eval_limit_point_and_derivatives(&fresh, ptex, u, v, a, au, av);
    eval_limit_point_and_derivatives(live, ptex, u, v, b, bu, bv);
    query_seconds += BLI_time_now_seconds() - start;
    final.add(canonical, current);
    limit.add(a, b);
    du.add(au, bu);
    dv.add(av, bv);
  }

  void report() const
  {
    const uint64_t nonfinite = final.nonfinite + limit.nonfinite + du.nonfinite + dv.nonfinite;
    const bool exact = live && final.samples > 0 && omitted == 0 &&
                       final.samples == limit.samples && final.samples == du.samples &&
                       final.samples == dv.samples && nonfinite == 0 &&
                       final.bit_changed == 0 && limit.bit_changed == 0 &&
                       du.bit_changed == 0 && dv.bit_changed == 0;
    std::printf("[PERF06_CANONICAL_LIVE_EVALUATOR] result=%s samples=%llu "
                "final_changed=%llu limit_changed=%llu du_changed=%llu dv_changed=%llu "
                "nonfinite=%llu omitted=%llu query_ms=%.3f authority=0\n",
                exact ? "EXACT_OBSERVED" : live ? "MISMATCH_OR_INCOMPLETE" : "NOT_ADMITTED",
                static_cast<unsigned long long>(final.samples),
                static_cast<unsigned long long>(final.bit_changed),
                static_cast<unsigned long long>(limit.bit_changed),
                static_cast<unsigned long long>(du.bit_changed),
                static_cast<unsigned long long>(dv.bit_changed),
                static_cast<unsigned long long>(nonfinite),
                static_cast<unsigned long long>(omitted), query_seconds * 1000.0);
    std::fflush(stdout);
  }
};

/* A03/A04: bounded sparse replay of the full position stitch schedule.
 * Whole topology seam enumeration is a diagnostic cost, not the future
 * regional index. Refuse ambiguous membership and do not write live data. */
static void multires_perf06_canonical_seam_probe(
    const SubdivCCG &ccg,
    const Span<int> grids,
    bke::subdiv::Subdiv &subdiv,
    const OffsetIndices<int> faces,
    const Span<int> offsets,
    SubdivCCG *reference,
    Perf06CanonicalBefore &before,
    Perf06PositionPreview &preview,
    Perf06PositionPreview &raw_cache,
    const bool shared_raw,
    Perf06LiveEvaluatorAudit &live_audit,
    const bke::pbvh::Tree &pbvh)
{
  using namespace bke::multires_canonical_seam;
  const auto reject = [](const char *reason) {
    std::printf("[PERF06_CANONICAL_SEAM] result=INCONCLUSIVE reason=%s authority=0\n", reason);
    std::fflush(stdout);
  };
  if (ccg.normals.size() != ccg.positions.size()) {
    reject("normal_layout");
    return;
  }
  const int side = ccg.grid_size, area = ccg.grid_area;
  const auto slot = [&](int grid, int x, int y) -> Slot {
    if (grid < 0 || grid >= ccg.grids_num || x < 0 || x >= side || y < 0 || y >= side) {
      return uint64_t(ccg.positions.size());
    }
    return uint64_t(grid) * area + uint64_t(y) * side + x;
  };
  const char *local_env = BLI_getenv("BLENDER_MULTIRES_LAYER_LOCAL_SEAM_PERF06");
  const bool local = local_env && std::strcmp(local_env, "1") == 0;
  const auto lookup = [&](int stage, Slot id, Group &group) {
    Vector<uint64_t> members;
    bool pair = false;
    if (!BKE_subdiv_ccg_canonical_seam_group_perf06(ccg, stage, id, members, pair)) {
      return false;
    }
    group.kind = pair ? Kind::Pair : Kind::Accumulate;
    group.slots.assign(members.begin(), members.end());
    return true;
  };
  Plan plan(uint64_t(ccg.positions.size()));
  std::vector<Slot> targets;
  std::unordered_set<Slot> raw_boundary;
  const auto target = [&](int grid, int x, int y) {
    const Slot id = slot(grid, x, y);
    if (local) {
      raw_boundary.insert(id);
      return raw_boundary.size() <= 65536;
    }
    if (!plan.target(id)) {
      return false;
    }
    targets.push_back(id);
    return true;
  };
  /* Native raw displacement at inner boundaries can read other grids
   * within the same coarse face. Seed all perimeters of touched faces. */
  std::vector<int> seed_grids(grids.begin(), grids.end());
  if (local) {
    std::unordered_set<int> face_grids;
    for (int grid : grids) {
      if (grid < 0 || grid >= ccg.grids_num) {
        reject("seed_grid");
        return;
      }
      const int f = ccg.grid_to_face_map[grid];
      if (!faces.index_range().contains(f) || !faces[f].contains(grid) ||
          faces[f].size() > 64) {
        reject("seed_face");
        return;
      }
      for (int g : faces[f]) face_grids.insert(g);
    }
    seed_grids.assign(face_grids.begin(), face_grids.end());
  }
  for (int grid : seed_grids) {
    for (int x = 0; x < side; ++x) {
      if (!target(grid, x, 0) || !target(grid, x, side - 1)) {
        reject("target_budget");
        return;
      }
    }
    for (int y = 1; y < side - 1; ++y) {
      if (!target(grid, 0, y) || !target(grid, side - 1, y)) {
        reject("target_budget");
        return;
      }
    }
  }
  const size_t seed_count = raw_boundary.size();
  /* Only full-oracle CHECK keeps a second seed set for the independent
   * global enumerator. No global scan in the local-only route. */
  std::unordered_set<Slot> global_boundary;
  if (local && reference) {
    global_boundary = raw_boundary;
  }
  if (local) {
    if (!Plan::forward_closure(uint64_t(ccg.positions.size()), raw_boundary, lookup)) {
      reject("forward_closure");
      return;
    }
    targets.assign(raw_boundary.begin(), raw_boundary.end());
    std::sort(targets.begin(), targets.end());
    for (Slot id : targets) {
      if (!plan.target(id)) {
        reject("closure_target");
        return;
      }
    }
  }
  const auto inner = [&](const auto &add) {
    return multires_perf06_enumerate_seam_stage(ccg,faces,0,add);
  };
  const auto edges = [&](const auto &add) {
    return multires_perf06_enumerate_seam_stage(ccg,faces,2,add);
  };
  const auto verts = [&](const auto &add) {
    return multires_perf06_enumerate_seam_stage(ccg,faces,3,add);
  };
  /* Native full: inner (normal recalculation), inner, edges, verts,
   * edges, verts. Backward liveness then forward replay. */
  if (local && reference) {
    const bool closure_ok = Plan::forward_closure_global(
        uint64_t(ccg.positions.size()), global_boundary, [&](int stage, const auto &add) {
          return stage <= 1 ? inner(add) :
                 (stage == 2 || stage == 4) ? edges(add) : verts(add);
        });
    const bool exact = closure_ok && raw_boundary == global_boundary;
    std::printf("[PERF06_CANONICAL_CLOSURE_ORACLE] result=%s local=%llu global=%llu authority=0\n",
                exact ? "EXACT" : "MISMATCH_OR_INCOMPLETE",
                static_cast<unsigned long long>(raw_boundary.size()),
                static_cast<unsigned long long>(global_boundary.size()));
    if (!exact) {
      reject("closure_oracle");
      return;
    }
  }
  if (local) {
    for (int stage = 5; stage >= 0; --stage) {
      if (!plan.reverse_stage_local(stage, lookup)) {
        reject("local_dependency_layout_or_budget");
        return;
      }
    }
  }
  else if (!plan.reverse_stage(verts) || !plan.reverse_stage(edges) ||
           !plan.reverse_stage(verts) || !plan.reverse_stage(edges) ||
           !plan.reverse_stage(inner) || !plan.reverse_stage(inner))
  {
    reject("dependency_layout_or_budget");
    return;
  }
  std::printf("[PERF06_CANONICAL_CLOSURE] route=%s seed=%llu destinations=%llu raw=%llu authority=0\n",
              local ? "LOCAL_TOPOLOGY" : "GLOBAL_SCAN",
              static_cast<unsigned long long>(local ? seed_count : targets.size()),
              static_cast<unsigned long long>(targets.size()),
              static_cast<unsigned long long>(plan.raw_slots()));
  uint64_t raw_hits = 0, raw_evaluations = 0;
  const auto query = [&](Slot id, Position &out) {
    if (id >= uint64_t(ccg.positions.size())) return false;
    if (shared_raw) {
      const auto it = raw_cache.find(id);
      if (it != raw_cache.end()) {
        out = it->second;
        ++raw_hits;
        return true;
      }
    }
    int ptex;
    float u,v;
    if (!multires_perf06_raw_coordinates(ccg,faces,offsets,id,ptex,u,v)) return false;
    const float3 p = bke::subdiv::eval_final_point(&subdiv, ptex, u, v);
    live_audit.observe(subdiv, ptex, u, v, p);
    out = {p.x, p.y, p.z};
    ++raw_evaluations;
    /* Cache saturation changes work only, never the numerical result. */
    if (shared_raw && raw_cache.size() < 131072 &&
        std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z)) {
      raw_cache.emplace(id, out);
    }
    return true;
  };
  bke::multires_reconstruction_audit::Metrics metrics, reference_metrics;
  if (!plan.replay(query, [&](const auto &values) {
        for (Slot id : targets) {
          metrics.add(ccg.positions[int64_t(id)], values.at(id));
          if (reference) {
            reference_metrics.add(reference->positions[int64_t(id)], values.at(id));
            if (local && (!preview.emplace(id, values.at(id)).second ||
                          preview.size() > 131072))
            {
              return false;
            }
          }
        }
        return true;
      }))
  {
    reject("query_or_nonfinite");
    return;
  }
  std::printf("[PERF06_CANONICAL_SEAM] result=%s targets=%llu raw_slots=%llu "
              "visits=%llu bit_changed=%llu nonfinite=%llu max=%.12g rms=%.12g authority=0\n",
              metrics.comparable() ? "OBSERVED" : "INCONCLUSIVE",
              static_cast<unsigned long long>(metrics.samples),
              static_cast<unsigned long long>(plan.raw_slots()),
              static_cast<unsigned long long>(plan.visits()),
              static_cast<unsigned long long>(metrics.bit_changed),
              static_cast<unsigned long long>(metrics.nonfinite),
              metrics.maximum(), metrics.rms());
  if (local && reference) {
    /* Diagnostic: an excluded live mismatch can predate this commit. This
     * is not a pre/post master-change oracle or an authorization to write. */
    const std::unordered_set<int> edited_grids(grids.begin(), grids.end());
    bke::multires_reconstruction_audit::Metrics excluded;
    for (const int64_t i : ccg.positions.index_range()) {
      if (!edited_grids.count(int(i / area)) && !raw_boundary.count(uint64_t(i))) {
        excluded.add(ccg.positions[i], reference->positions[i]);
      }
    }
    std::printf("[PERF06_CANONICAL_EXCLUDED_LIVE] samples=%llu bit_changed=%llu "
                "nonfinite=%llu max=%.12g authority=0\n",
                static_cast<unsigned long long>(excluded.samples),
                static_cast<unsigned long long>(excluded.bit_changed),
                static_cast<unsigned long long>(excluded.nonfinite), excluded.maximum());
  }
  if (reference) {
    std::printf("[PERF06_CANONICAL_SEAM_ORACLE] result=%s samples=%llu bit_changed=%llu "
                "nonfinite=%llu authority=0\n",
                reference_metrics.comparable() && reference_metrics.bit_changed == 0 ?
                    "EXACT" : "MISMATCH_OR_INCOMPLETE",
                static_cast<unsigned long long>(reference_metrics.samples),
                static_cast<unsigned long long>(reference_metrics.bit_changed),
                static_cast<unsigned long long>(reference_metrics.nonfinite));
  }
  if (local && reference) {
    multires_perf06_review_preview(ccg, *reference, before, preview);
    multires_perf06_review_protection(ccg, *reference, before, preview);
    Perf06PositionPreview normals;
    if (!multires_perf06_normal_preview(ccg, seed_grids, query, lookup, normals, shared_raw) ||
        before.normals.size() != reference->normals.size())
    {
      std::printf("[PERF06_CANONICAL_NORMAL_ORACLE] result=INCONCLUSIVE samples=0 bit_changed=0 nonfinite=0 authority=0\n");
    }
    else {
      using bke::multires_reconstruction_audit::Metrics;
      Metrics direct, excluded, simulated;
      for (const int64_t i : ccg.normals.index_range()) {
        const auto it = normals.find(uint64_t(i));
        if (it == normals.end()) {
          excluded.add(before.normals[i], reference->normals[i]);
          simulated.add(ccg.normals[i], reference->normals[i]);
        }
        else {
          direct.add(it->second, reference->normals[i]);
          simulated.add(it->second, reference->normals[i]);
        }
      }
      const bool exact = direct.comparable() && direct.samples == normals.size() &&
                         direct.bit_changed == 0 && excluded.samples > 0 &&
                         excluded.bit_changed == 0 && excluded.nonfinite == 0;
      std::printf("[PERF06_CANONICAL_NORMAL_ORACLE] result=%s samples=%llu bit_changed=%llu "
                  "nonfinite=%llu excluded=%llu authority=0\n",
                  exact ? "EXACT" : "MISMATCH_OR_INCOMPLETE",
                  static_cast<unsigned long long>(direct.samples),
                  static_cast<unsigned long long>(direct.bit_changed + excluded.bit_changed),
                  static_cast<unsigned long long>(direct.nonfinite + excluded.nonfinite),
                  static_cast<unsigned long long>(excluded.samples));
      std::printf("[PERF06_CANONICAL_NORMAL_PREVIEW] result=%s targets=%llu samples=%llu "
                  "bit_changed=%llu nonfinite=%llu live_stores=0 authority=0\n",
                  simulated.comparable() && simulated.bit_changed == 0 ?
                      "EXACT" : "MISMATCH_OR_INCOMPLETE",
                  static_cast<unsigned long long>(normals.size()),
                  static_cast<unsigned long long>(simulated.samples),
                  static_cast<unsigned long long>(simulated.bit_changed),
                  static_cast<unsigned long long>(simulated.nonfinite));
      multires_perf06_review_normal_band(ccg, *reference, normals);
      /* Terminal consumer: all precommit position, protection and normal
       * comparisons above are complete before the snapshot is reused. */
      multires_perf06_preview_nodes(pbvh, ccg, preview, normals, *reference, before);
    }
  }
  std::printf("[PERF06_CANONICAL_RAW_CACHE] enabled=%d hits=%llu evaluator_queries=%llu "
              "entries=%llu authority=0\n",
              int(shared_raw), static_cast<unsigned long long>(raw_hits),
              static_cast<unsigned long long>(raw_evaluations),
              static_cast<unsigned long long>(raw_cache.size()));
  std::fflush(stdout);
}

/* F22-I1: replay previous bounded candidates against the current live
 * dense normal reference at an existing local commit boundary. This is
 * not a new native read lease. No output is passed to PBVH or sculpt. */
static void multires_perf06_shadow_normal_history(SubdivCCG &ccg,
                                                   const Span<int> dirty_grids,
                                                   bool observed_boundary)
{
  const char *env = BLI_getenv("BLENDER_MULTIRES_LAYER_F22_SHADOW_NORMALS");
  if (!env || std::strcmp(env, "1") != 0) return;
  using namespace bke::xperf;
  using History = BorrowedNormalHistory<float3>;
  const auto witness = ccg.sculpt_lifetime_witness.observe().lock();
  const int side = ccg.grid_size, area = ccg.grid_area;
  if (!observed_boundary || !witness || !witness->alive.load(std::memory_order_acquire) ||
      !witness->generation || side < 5 || side > 257 || area != int64_t(side) * side ||
      ccg.grids_num <= 0 || ccg.positions.size() != int64_t(ccg.grids_num) * area ||
      ccg.normals.size() != ccg.positions.size())
  {
    ccg.xperf_normal_history.reset();
    std::printf("[PERF06_F22_SHADOW_NORMALS] result=REFUSED reason=scope authority=0\n");
    return;
  }
  for (int g : dirty_grids) {
    if (g < 0 || g >= ccg.grids_num) {
      ccg.xperf_normal_history.reset();
      std::printf("[PERF06_F22_SHADOW_NORMALS] result=REFUSED reason=grid authority=0\n");
      return;
    }
  }
  if (!ccg.xperf_normal_history) {
    ccg.xperf_normal_history.reset(new (std::nothrow) History());
  }
  if (!ccg.xperf_normal_history ||
      !ccg.xperf_normal_history->begin(witness->generation, ccg.grids_num, side))
  {
    std::printf("[PERF06_F22_SHADOW_NORMALS] result=REFUSED reason=allocation_or_layout authority=0\n");
    return;
  }
  History &history = *ccg.xperf_normal_history;
  const auto dirty = [&](int g) {
    return std::find(dirty_grids.begin(), dirty_grids.end(), g) != dirty_grids.end();
  };
  std::array<int, History::capacity> previous;
  for (size_t i = 0; i < previous.size(); ++i) previous[i] = history.grid_at(i);
  uint64_t replayed = 0, exact = 0, retried_count = 0, failed = 0, primed = 0;
  const auto observe = [&](int g, bool replay) {
    const auto index = [&](int x, int y) { return int64_t(g) * area + y * side + x; };
    const auto quad = [&](int x, int y) {
      return native_quad_normal(ccg.positions[index(x,y+1)],ccg.positions[index(x+1,y+1)],
                                ccg.positions[index(x+1,y)],ccg.positions[index(x,y)]);
    };
    const auto combine = [](const float3 &a, const float3 &b, const float3 &c, const float3 &d) {
      return native_average_four(a,b,c,d);
    };
    HybridReadStats stats;
    bool retried = false;
    const bool ok = history.observe(g, [&](VerifiedBorrowedNormalGrid<float3> &candidate) {
      return candidate.read(side, [&](int x,int y) { return ccg.normals[index(x,y)]; },
                            quad, combine, [](int,int,const float3 &) {}, stats, retried);
    });
    replayed += uint64_t(replay);
    primed += uint64_t(!replay);
    exact += uint64_t(ok);
    failed += uint64_t(!ok);
    retried_count += uint64_t(retried);
    std::printf("[PERF06_F22_SHADOW_GRID] phase=%s grid=%d dirty=%d result=%s "
                "retried=%d hits=%llu misses=%llu samples=%llu authority=0\n",
                replay ? "REPLAY" : "PRIME", g, int(dirty(g)), ok ? "EXACT" : "FALLBACK",
                int(retried), static_cast<unsigned long long>(stats.hits),
                static_cast<unsigned long long>(stats.misses),
                static_cast<unsigned long long>(stats.band + stats.interior));
  };
  /* Replay every old slot before any replacement. Prime up to four dirty
   * grids and two clean controls, skipping previous IDs already observed. */
  for (int g : previous) if (g >= 0) observe(g, true);
  std::array<int,6> selected;
  selected.fill(-1);
  int count = 0;
  for (int g : dirty_grids) {
    if (count == 4) break;
    if (std::find(selected.begin(),selected.end(),g) == selected.end()) selected[count++] = g;
  }
  for (int g = 0, clean = 0; g < ccg.grids_num && clean < 2; ++g) {
    if (!dirty(g)) { selected[count++] = g; ++clean; }
  }
  for (int g : selected) {
    if (g >= 0 && std::find(previous.begin(),previous.end(),g) == previous.end()) observe(g,false);
  }
  std::printf("[PERF06_F22_SHADOW_NORMALS] result=OBSERVED generation=%llu replayed=%llu "
              "primed=%llu exact=%llu failed=%llu retried=%llu cache_bytes=%llu dense_stores=0 authority=0\n",
              static_cast<unsigned long long>(witness->generation),
              static_cast<unsigned long long>(replayed), static_cast<unsigned long long>(primed),
              static_cast<unsigned long long>(exact), static_cast<unsigned long long>(failed),
              static_cast<unsigned long long>(retried_count),
              static_cast<unsigned long long>(history.bytes()));
  std::fflush(stdout);
}

/* F20-A1: terminal experiment on an exclusively owned disposable reference.
 * All existing canonical consumers must have finished. The live CCG is not
 * passed in. Snapshot scope is local to this object, never a native revision.
 * Full exact comparison is mandatory before releasing its dense normals. */
static void multires_perf06_detached_hybrid_normals(SubdivCCG &reference,
                                                     const Span<int> dirty_grids)
{
  using namespace bke::xperf;
  using Position = std::array<float, 3>;
  using bke::multires_reconstruction_audit::Metrics;
  const char *env = BLI_getenv("BLENDER_MULTIRES_LAYER_F18_COMPARE");
  if (!env || std::strcmp(env, "1") != 0) return;
  const int side = reference.grid_size, area = reference.grid_area;
  const int grids = reference.grids_num;
  const int64_t samples = reference.normals.size();
  if (side < 5 || area <= 0 || int64_t(side) * side != area || grids <= 0 ||
      samples != int64_t(grids) * area || samples != reference.positions.size() ||
      samples > 1048576)
  {
    std::printf("[PERF06_F20_HYBRID] result=SKIP_SCOPE authority=0\n");
    return;
  }
  const uint64_t dense_bytes = uint64_t(samples) * sizeof(float3);
  const uint64_t budget = std::min<uint64_t>(8 * 1024 * 1024, dense_bytes - 1);
  HybridNormalView view;
  const NormalCacheScope snapshot{1,1,1,1,1}; /* Local immutable instance only. */
  const auto slot = [&](uint64_t g, int x, int y) {
    return int64_t(g) * area + int64_t(y) * side + x;
  };
  const auto dense = [&](uint64_t g,int x,int y) {
    NormalBits bits{};
    const float3 &v=reference.normals[slot(g,x,y)];
    for (int axis=0;axis<3;++axis) std::memcpy(&bits[axis],&v[axis],sizeof(float));
    return bits;
  };
  const auto quad = [&](uint64_t g, int x, int y) {
    Position n;
    normal_quad_v3(n.data(), reference.positions[slot(g,x,y+1)],
                  reference.positions[slot(g,x+1,y+1)],
                  reference.positions[slot(g,x+1,y)],
                  reference.positions[slot(g,x,y)]);
    return n;
  };
  const auto combine = [](const Position &a, const Position &b,
                          const Position &c, const Position &d) {
    Position n{};
    add_v3_v3(n.data(), a.data());
    add_v3_v3(n.data(), b.data());
    add_v3_v3(n.data(), c.data());
    add_v3_v3(n.data(), d.data());
    mul_v3_fl(n.data(), 0.25f);
    return n;
  };
  const char *adaptive_env=BLI_getenv("BLENDER_MULTIRES_XPERF_ADAPTIVE_NORMALS");
  const bool adaptive=adaptive_env && std::strcmp(adaptive_env,"1")==0;
  const double classify_start = BLI_time_now_seconds();
  const bool bound=adaptive ?
      view.bind_adaptive<Position>(snapshot,uint64_t(grids),side,17,budget,dense,quad,combine) :
      view.bind(snapshot,uint64_t(grids),side,17,budget,dense);
  const double classify_ms = (BLI_time_now_seconds() - classify_start) * 1000.0;
  if (!bound) {
    std::printf("[PERF06_F20_HYBRID] result=SKIP_BUDGET_OR_ALLOCATION adaptive=%d authority=0\n",
                int(adaptive));
    return;
  }
  /* Hash only checks consistency of the later read AFTER the exact oracle
   * was consumed. It is not a substitute for the full initial comparison. */
  const auto mix = [](uint64_t &hash, const NormalBits &bits) {
    for (uint32_t v : bits) hash = (hash ^ v) * UINT64_C(1099511628211);
  };
  uint64_t first_hash = UINT64_C(14695981039346656037);
  Metrics exact;
  HybridReadStats initial;
  const double verify_start = BLI_time_now_seconds();
  for (int g = 0; g < grids; ++g) {
    if (!view.read_grid<Position>(snapshot, uint64_t(g), quad, combine,
          [&](int x, int y, const NormalBits &bits) {
            Position value;
            for (int axis = 0; axis < 3; ++axis) {
              std::memcpy(&value[axis], &bits[axis], sizeof(float));
            }
            exact.add(reference.normals[slot(g,x,y)], value);
            mix(first_hash, bits);
          }, initial, false))
    {
      std::printf("[PERF06_F20_HYBRID] result=INCONCLUSIVE reason=initial_read authority=0\n");
      return;
    }
  }
  if (!exact.comparable() || exact.samples != uint64_t(samples) || exact.bit_changed ||
      initial.band + initial.interior != uint64_t(samples))
  {
    std::printf("[PERF06_F20_HYBRID] result=REFUSED_PARITY samples=%llu "
                "changed=%llu nonfinite=%llu dense_released=0 authority=0\n",
                static_cast<unsigned long long>(exact.samples),
                static_cast<unsigned long long>(exact.bit_changed),
                static_cast<unsigned long long>(exact.nonfinite));
    return;
  }
  /* Terminal-only: reference is disposable and no subsequent consumer
   * expects this array. Free its actual allocation, not a second copy.
   * Positions stay immutable. Never perform this on the live CCG. */
  const double verify_ms = (BLI_time_now_seconds() - verify_start) * 1000.0;
  /* F21-D: test the actual dirty footprint separately from sequential
   * full scans. Never prime the cache with unrelated grids. A bounded
   * subset is explicitly identified; this is not cross-stroke reuse. */
  std::vector<int> hot(dirty_grids.begin(), dirty_grids.end());
  std::sort(hot.begin(),hot.end());
  hot.erase(std::unique(hot.begin(),hot.end()),hot.end());
  const size_t requested_hot=hot.size();
  if (hot.size()>8) hot.resize(8);
  bool hot_ok=!hot.empty();
  uint64_t hot_hash=UINT64_C(14695981039346656037);
  HybridReadStats hot_first;
  Metrics hot_exact;
  for (int g:hot) {
    if (g<0 || g>=grids) { hot_ok=false; break; }
    hot_ok &= view.read_grid<Position>(snapshot,uint64_t(g),quad,combine,
        [&](int x,int y,const NormalBits &bits) {
          Position v;
          for (int k=0;k<3;++k) std::memcpy(&v[k],&bits[k],sizeof(float));
          hot_exact.add(reference.normals[slot(g,x,y)],v);
          mix(hot_hash,bits);
        },hot_first);
    if (!hot_ok) break;
  }
  hot_ok &= hot_exact.comparable() && !hot_exact.bit_changed &&
            hot_exact.samples==uint64_t(hot.size())*uint64_t(area);
  reference.normals = Array<float3>();
  const double replay_start = BLI_time_now_seconds();
  HybridReadStats repeat;
  uint64_t repeat_hash = UINT64_C(14695981039346656037);
  bool ok = reference.normals.is_empty();
  for (int g = 0; ok && g < grids; ++g) {
    ok = view.read_grid<Position>(snapshot, uint64_t(g), quad, combine,
           [&](int, int, const NormalBits &bits) { mix(repeat_hash, bits); }, repeat, false);
  }
  const bool complete = ok && repeat.band + repeat.interior == uint64_t(samples) &&
                        first_hash == repeat_hash;
  std::printf("[PERF06_F20_HYBRID] result=%s samples=%llu dense_bytes=%llu "
              "hybrid_bytes=%llu dense_released=%d repeat_hits=%llu repeat_misses=%llu "
              "digest_match=%d adaptive=%d explicit_samples=%llu explicit_tiles=%llu "
              "classify_ms=%.6f verify_ms=%.6f replay_ms=%.6f streamed_tiles=%llu "
              "live_stores=0 authority=0\n",
              complete ? "EXACT_PRECHECK_REPLAY" : "INCOMPLETE_REPLAY",
              static_cast<unsigned long long>(samples),
              static_cast<unsigned long long>(dense_bytes),
              static_cast<unsigned long long>(view.bytes()),
              int(reference.normals.is_empty()),
              static_cast<unsigned long long>(repeat.hits),
              static_cast<unsigned long long>(repeat.misses),
              int(first_hash == repeat_hash), int(adaptive),
              static_cast<unsigned long long>(repeat.explicit_samples),
              static_cast<unsigned long long>(repeat.explicit_tiles),
              classify_ms, verify_ms, (BLI_time_now_seconds() - replay_start) * 1000.0,
              static_cast<unsigned long long>(repeat.streamed_tiles));
  HybridReadStats hot_repeat;
  uint64_t hot_repeat_hash=UINT64_C(14695981039346656037);
  const double hot_start=BLI_time_now_seconds();
  if (complete && hot_ok) {
    for (int g:hot) {
      hot_ok &= view.read_grid<Position>(snapshot,uint64_t(g),quad,combine,
          [&](int,int,const NormalBits &bits){mix(hot_repeat_hash,bits);},hot_repeat);
      if (!hot_ok) break;
    }
  }
  const bool hot_complete=complete && hot_ok &&
      hot_repeat.band+hot_repeat.interior==uint64_t(hot.size())*uint64_t(area) &&
      hot_hash==hot_repeat_hash;
  std::printf("[PERF06_F21_HOT_NORMALS] result=%s requested_grids=%llu tested_grids=%llu "
              "samples=%llu warm_misses=%llu repeat_hits=%llu repeat_misses=%llu "
              "streamed_tiles=%llu digest_match=%d ms=%.6f authority=0\n",
              hot_complete ? "EXACT_PRECHECK_REPLAY" : "INCOMPLETE_OR_EMPTY",
              static_cast<unsigned long long>(requested_hot),
              static_cast<unsigned long long>(hot.size()),
              static_cast<unsigned long long>(hot_repeat.band+hot_repeat.interior),
              static_cast<unsigned long long>(hot_first.misses),
              static_cast<unsigned long long>(hot_repeat.hits),
              static_cast<unsigned long long>(hot_repeat.misses),
              static_cast<unsigned long long>(repeat.streamed_tiles),
              int(hot_hash==hot_repeat_hash),(BLI_time_now_seconds()-hot_start)*1000.0);
  std::fflush(stdout);
}

/* PERF06-A02: independent scalar interior evaluation from the published
 * original master. No live evaluator rebinding, CCG allocation or geometry
 * writes. This is diagnostic only; boundaries need ordered seam replay. */
static void multires_perf06_canonical_interior_probe(const Mesh &mesh,
                                                     const MultiresModifierData &mmd,
                                                     const SubdivCCG &ccg,
                                                     const Span<int> grids,
                                                     const bool admitted,
                                                     Perf06CanonicalBefore &before,
                                                     const bke::pbvh::Tree &pbvh,
                                                     const bool live_scope,
                                                     const float4x4 &texture_matrix)
{
  const char *env = BLI_getenv("BLENDER_MULTIRES_LAYER_CANONICAL_INTERIOR_PERF06");
  if (!env || std::strcmp(env, "1") != 0) {
    return;
  }
  const auto reject = [](const char *reason) {
    std::printf("[PERF06_CANONICAL_INTERIOR] result=INCONCLUSIVE reason=%s authority=0\n", reason);
    std::fflush(stdout);
  };
  using namespace bke::subdiv;
  constexpr int64_t sample_budget = 65536;
  const int side = ccg.grid_size;
  const int64_t inner = int64_t(side) - 2;
  if (!admitted || ccg.level != mmd.totlvl || side < 3 || side > 257 ||
      ccg.grid_area != int64_t(side) * side || ccg.grids_num != mesh.corners_num ||
      ccg.grid_to_face_map.size() != ccg.grids_num ||
      ccg.positions.size() != int64_t(ccg.grids_num) * ccg.grid_area ||
      ccg.faces.size() != mesh.faces_num || grids.is_empty() ||
      grids.size() > sample_budget / (inner * inner) ||
      mesh.corners_num > 65536 || mmd.sculpt_displacement_enabled ||
      mmd.sculpt_shrinkwrap_enabled)
  {
    reject("scope_or_budget");
    return;
  }
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.base_deltas || layer.base_verts_num != 0) {
      reject("base_delta_cage");
      return;
    }
  }
  const OffsetIndices faces = mesh.faces();
  for (const int grid : grids) {
    if (grid < 0 || grid >= ccg.grids_num) {
      reject("grid");
      return;
    }
    const int face = ccg.grid_to_face_map[grid];
    if (!faces.index_range().contains(face) || !faces[face].contains(grid) ||
        faces[face].start() != ccg.faces[face].start() ||
        faces[face].size() != ccg.faces[face].size())
    {
      reject("face_layout");
      return;
    }
  }
  const double start = BLI_time_now_seconds();
  Settings settings;
  BKE_multires_subdiv_settings_init(&settings, &mmd);
  const char *retain_env = BLI_getenv("BLENDER_MULTIRES_LAYER_RETAINED_ASSETS_PERF06");
  const bool retain_requested = retain_env && std::strcmp(retain_env, "1") == 0;
  using SubdivOwner = std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)>;
  const auto initialize = [&](SubdivOwner &owner) {
    if (!owner) return false;
    displacement_attach_from_multires(owner.get(), &mesh, &mmd, float4x4::identity());
    if (!owner->displacement_evaluator ||
        !eval_begin_from_mesh(owner.get(), &mesh, SUBDIV_EVALUATOR_TYPE_CPU))
    {
      return false;
    }
    return true; /* eval_begin initializes the displacement binding. */
  };
  SubdivOwner owner(nullptr, bke::subdiv::free);
  bool reused = false;
  const char *reason = "disabled";
  if (retain_requested) {
    reason = "no_retained_assets";
    if (before.retained_topology) {
      try {
        reason = "topology_or_factory";
        owner.reset(new_from_retained_cpu_topology_s02(
            *before.retained_topology, settings, mesh));
        if (initialize(owner)) {
          reused = uses_retained_cpu_assets_perf06(*owner, *before.retained_topology);
          reason = reused ? "asset_identity" : "asset_identity_mismatch";
        }
      }
      catch (const std::bad_alloc &) {
        /* Retention is optional. Release any partially prepared candidate
         * before attempting the established independent reconstruction. */
        reused = false;
        reason = "retained_allocation_failure";
      }
      if (!reused) owner.reset();
    }
  }
  if (!owner) {
    owner.reset(new_from_mesh(&settings, &mesh));
    if (!initialize(owner)) {
      reject("evaluator");
      return;
    }
  }
  Subdiv *subdiv = owner.get();
  if (retain_requested) {
    std::printf("[PERF06_CANONICAL_RETAINED_ASSETS] result=%s reason=%s prepare_ms=%.3f authority=0\n",
                reused ? "REUSED" : "FRESH_FALLBACK", reason,
                (BLI_time_now_seconds() - start) * 1000.0);
    std::fflush(stdout);
  }
  const Span<int> offsets = face_ptex_offset_get(subdiv);
  if (offsets.size() != faces.size() + 1) {
    reject("ptex_layout");
    return;
  }
  for (const int grid : grids) {
    const int face_i = ccg.grid_to_face_map[grid];
    const IndexRange face = faces[face_i];
    const int expected = face.size() == 4 ? 1 : int(face.size());
    if (offsets[face_i] < 0 || offsets[face_i + 1] - offsets[face_i] != expected) {
      reject("ptex_range");
      return;
    }
  }
  /* An independent complete native CCG is the oracle, not the retained
   * sculpt view. Cap the extra coordinate/normal payload at 24 MiB.
   * Evaluator, topology, allocator and temporary buffers are additional. */
  std::unique_ptr<SubdivCCG> reference;
  const char *oracle_env = BLI_getenv("BLENDER_MULTIRES_LAYER_CANONICAL_FULL_ORACLE_PERF06");
  if (oracle_env && std::strcmp(oracle_env, "1") == 0) {
    reference = multires_perf06_full_reference(mesh, mmd, ccg);
    if (!reference) {
      std::printf("[PERF06_CANONICAL_FULL_ORACLE] result=INCONCLUSIVE reason=budget_or_layout authority=0\n");
    }
  }
  Perf06LiveEvaluatorAudit live_audit;
  const char *live_env = BLI_getenv("BLENDER_MULTIRES_LAYER_LIVE_COMPARE_PERF06");
  const bool live_requested = live_env && std::strcmp(live_env, "1") == 0;
  if (live_requested) {
    /* F06: preserve the detached numeric oracle even when every structural
     * prerequisite matches. Binding identity alone is not cage parity. */
    const char *live_reason = "mutation_owner_scope";
    if (live_scope) {
      live_reason = "missing_evaluator";
      if (ccg.subdiv && ccg.subdiv->evaluator) {
        live_reason = "topology";
        if (topology_matches_mesh(*ccg.subdiv, settings, mesh)) {
          live_reason = "displacement_binding";
          const char *binding_detail = "unknown";
          const bool binding_match = displacement_matches_shape_key_binding(
              *ccg.subdiv, mesh, mmd, texture_matrix, &binding_detail);
          std::printf("[PERF06_CANONICAL_LIVE_BINDING_DETAIL] result=%s reason=%s authority=0\n",
                      binding_match ? "MATCH" : "REFUSED", binding_detail);
          if (binding_match) {
            /* Never lazily populate the borrowed descriptor's offsets. */
            live_reason = "ptex_mapping";
            const Span<int> live_offsets = ccg.subdiv->cache_.face_ptex_offset;
            if (live_offsets.size() == offsets.size() &&
                std::equal(live_offsets.begin(), live_offsets.end(), offsets.begin()))
            {
              live_audit.live = ccg.subdiv;
              live_reason = "read_only_comparison";
            }
          }
        }
      }
    }
    std::printf("[PERF06_CANONICAL_LIVE_ADMISSION] result=%s reason=%s authority=0\n",
                live_audit.live ? "ADMITTED" : "REFUSED", live_reason);
    std::fflush(stdout);
  }
  const double ready = BLI_time_now_seconds();
  Perf06PositionPreview preview, raw_cache;
  const char *raw_env = BLI_getenv("BLENDER_MULTIRES_LAYER_SHARED_RAW_PERF06");
  const bool shared_raw = raw_env && std::strcmp(raw_env, "1") == 0;
  bke::multires_reconstruction_audit::Metrics metrics, reference_metrics;
  const float inv = 1.0f / float(side - 1);
  for (const int grid : grids) {
    const int face_i = ccg.grid_to_face_map[grid];
    const IndexRange face = faces[face_i];
    const int corner = int(grid - face.start());
    const bool regular = face.size() == 4;
    const int ptex = offsets[face_i] + (regular ? 0 : corner);
    for (int y = 1; y < side - 1; ++y) {
      for (int x = 1; x < side - 1; ++x) {
        const float gu = x * inv, gv = y * inv;
        float u, v;
        if (regular) {
          rotate_grid_to_quad(corner, gu, gv, &u, &v);
        }
        else {
          u = 1.0f - gv;
          v = 1.0f - gu;
        }
        const int64_t index = int64_t(grid) * ccg.grid_area + y * side + x;
        const float3 canonical = eval_final_point(subdiv, ptex, u, v);
        live_audit.observe(*subdiv, ptex, u, v, canonical);
        if (shared_raw && raw_cache.size() < 131072 &&
            std::isfinite(canonical.x) && std::isfinite(canonical.y) && std::isfinite(canonical.z))
        {
          raw_cache.emplace(uint64_t(index), bke::multires_canonical_seam::Position{
              canonical.x, canonical.y, canonical.z});
        }
        metrics.add(ccg.positions[index], canonical);
        if (reference) {
          reference_metrics.add(reference->positions[index], canonical);
          if (!preview.emplace(uint64_t(index),
                               bke::multires_canonical_seam::Position{
                                   canonical.x, canonical.y, canonical.z}).second)
          {
            reject("duplicate_interior");
            return;
          }
        }
      }
    }
  }
  std::printf("[PERF06_CANONICAL_INTERIOR] result=%s grids=%lld samples=%llu "
              "bit_changed=%llu nonfinite=%llu max=%.12g rms=%.12g "
              "prepare_ms=%.3f query_ms=%.3f seam=excluded authority=0\n",
              metrics.comparable() ? "OBSERVED" : "INCONCLUSIVE",
              static_cast<long long>(grids.size()),
              static_cast<unsigned long long>(metrics.samples),
              static_cast<unsigned long long>(metrics.bit_changed),
              static_cast<unsigned long long>(metrics.nonfinite),
              metrics.maximum(), metrics.rms(), (ready - start) * 1000.0,
              (BLI_time_now_seconds() - ready) * 1000.0);
  std::fflush(stdout);
  if (reference) {
    std::printf("[PERF06_CANONICAL_INTERIOR_ORACLE] result=%s samples=%llu bit_changed=%llu "
                "nonfinite=%llu authority=0\n",
                reference_metrics.comparable() && reference_metrics.bit_changed == 0 ?
                    "EXACT" : "MISMATCH_OR_INCOMPLETE",
                static_cast<unsigned long long>(reference_metrics.samples),
                static_cast<unsigned long long>(reference_metrics.bit_changed),
                static_cast<unsigned long long>(reference_metrics.nonfinite));
  }
  std::fflush(stdout);
  multires_perf06_canonical_seam_probe(
      ccg, grids, *subdiv, faces, offsets, reference.get(), before, preview,
      raw_cache, shared_raw, live_audit, pbvh);
  if (live_requested) {
    live_audit.report();
  }
  /* All existing reference consumers are finished, including the optional
   * queue-union restitch. The detached experiment must remain terminal. */
  if (reference) {
    multires_perf06_detached_hybrid_normals(*reference, grids);
  }
}

/* T15 shadow only. Compare the staged candidate to the actual full native
 * writer on the selected grids. This tests tangent arithmetic, not journal
 * completeness or the unchanged-grid storage policy. */
/* T15 storage audit: excluded means outside the candidate, NOT proven clean.
 * Fingerprints are compact observational evidence; no original data is changed. */
static bool multires_journal_storage_fingerprints(
    const Mesh &mesh,
    const SubdivCCG &ccg,
    const MutableSpan<bke::multires_grid_audit::Fingerprint> fingerprints)
{
  const auto *mdisps = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  if (!mdisps || fingerprints.size() != mesh.corners_num ||
      mesh.corners_num != ccg.grids_num || ccg.grid_area <= 0)
  {
    return false;
  }
  for (int grid = 0; grid < ccg.grids_num; ++grid) {
    if (!mdisps[grid].disps || mdisps[grid].level != ccg.level ||
        mdisps[grid].totdisp != ccg.grid_area)
    {
      return false;
    }
    auto &fingerprint = fingerprints[grid];
    fingerprint = {};
    for (int offset = 0; offset < ccg.grid_area; ++offset) {
      const float *p = mdisps[grid].disps[offset];
      fingerprint.add(p[0], p[1], p[2]);
    }
  }
  return true;
}

/* T153.2: stage complete selected grids, inspect changed tangent boundary
 * slots, and expand their native seam groups. No writable CustomData access.
 * Round/visit/payload limits are conservative refusal, never partial approval. */
static bool multires_journal_plan_shadow_impl(Mesh &mesh,
                                         SubdivCCG &ccg,
                                         const int level,
                                         const Span<int> direct,
                                         Vector<int> &r_grids,
                                         std::unique_ptr<float3[]> &r_stage,
                                         int64_t &r_count,
                                         bool indexed,
                                         const uint64_t owner,
                                         const uint64_t view)
{
  using namespace bke::multires_journal;
  r_grids.clear();
  r_stage.reset();
  r_count = 0;
  RegionClosure plan(ccg.grids_num, ccg.grid_area);
  int rounds = 0;
  const auto reject = [&](const char *why) {
    std::printf("[T1532_PLAN] result=FALLBACK reason=%s direct=%lld attempted=%llu "
                "rounds=%d visits=%llu authority=0\n",
                why, static_cast<long long>(direct.size()),
                static_cast<unsigned long long>(plan.grids().size()), rounds,
                static_cast<unsigned long long>(plan.visits()));
    std::fflush(stdout);
    return false;
  };
  const int side = ccg.grid_size;
  if (!plan.valid() || direct.is_empty() || side < 2 ||
      side > std::numeric_limits<short>::max() || ccg.level != level ||
      int64_t(side) * side != ccg.grid_area ||
      ccg.positions.size() != int64_t(ccg.grids_num) * ccg.grid_area ||
      ccg.grids_num != mesh.corners_num || ccg.faces.size() != mesh.faces().size() ||
      ccg.adjacent_edges.size() != mesh.edges_num ||
      ccg.adjacent_verts.size() != mesh.verts_num) {
    return reject("layout");
  }
  for (const int face : ccg.faces.index_range()) {
    const IndexRange a = ccg.faces[face], b = mesh.faces()[face];
    if (a.start() != b.start() || a.size() != 4 || b.size() != 4 ||
        a.start() < 0 || a.one_after_last() > ccg.grids_num) {
      return reject("face_layout");
    }
  }
  const auto *mdisps = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  if (!mdisps) {
    return reject("storage");
  }
  for (int g = 0; g < ccg.grids_num; ++g) {
    if (!mdisps[g].disps || mdisps[g].level != level || mdisps[g].totdisp != ccg.grid_area) {
      return reject("storage_layout");
    }
  }
  /* Cache only validated, immutable incidence. No displacement or stage data
   * is retained. The noncached path remains independently selectable. */
  using Index = SubdivCCG::SculptRegionIndex;
  std::unique_ptr<Index> local_index;
  const Index *index = nullptr;
  std::unique_lock<std::mutex> index_lock(ccg.sculpt_region_index_mutex, std::defer_lock);
  const char *cache_env = BLI_getenv("BLENDER_MULTIRES_REGION_CACHE_T1533C");
  const bool cache_enabled = indexed && owner && view && cache_env &&
                             std::strcmp(cache_env, "1") == 0;
  const double index_start = BLI_time_now_seconds();
  if (cache_enabled) {
    index_lock.lock();
    const auto *old = ccg.sculpt_region_index.get();
    const Span<int> edges = mesh.corner_edges(), verts = mesh.corner_verts();
    if (old && old->owner == owner && old->view == view && old->mesh == &mesh &&
        old->subdiv == ccg.subdiv && old->level == level && old->side == side &&
        old->grids == ccg.grids_num && old->edges == mesh.edges_num &&
        old->verts == mesh.verts_num && old->corner_edges.size() == edges.size() &&
        old->corner_verts.size() == verts.size() &&
        std::equal(edges.begin(), edges.end(), old->corner_edges.begin()) &&
        std::equal(verts.begin(), verts.end(), old->corner_verts.begin()))
    {
      index = old;
      std::printf("[T1533C_CACHE] result=HIT owner=%llu view=%llu ms=%.3f authority=0\n",
                  static_cast<unsigned long long>(owner), static_cast<unsigned long long>(view),
                  (BLI_time_now_seconds() - index_start) * 1000.0);
    }
    else {
      ccg.sculpt_region_index.reset();
    }
  }
  if (indexed && !index) {
    constexpr int64_t index_budget = int64_t(16) * 1024 * 1024;
    const int64_t ints_per_grid = cache_enabled ? 6 : 4;
    if (int64_t(ccg.grids_num) * ints_per_grid * sizeof(int) +
            mesh.faces().size() + int64_t(mesh.edges_num) + mesh.verts_num >
        index_budget) {
      return reject("index_budget");
    }
    local_index = std::make_unique<Index>();
    auto &grid_face = local_index->grid_face;
    auto &grid_edge = local_index->grid_edge;
    auto &grid_vertex = local_index->grid_vertex;
    grid_face = Array<int>(ccg.grids_num, -1);
    grid_edge = Array<int>(int64_t(ccg.grids_num) * 2, -1);
    grid_vertex = Array<int>(ccg.grids_num, -1);
    for (const int face : ccg.faces.index_range()) {
      for (const int g : ccg.faces[face]) {
        if (grid_face[g] != -1) {
          return reject("index_face_duplicate");
        }
        grid_face[g] = face;
      }
    }
    const auto add_edge = [&](int g, int edge) {
      int &a = grid_edge[int64_t(g) * 2];
      int &b = grid_edge[int64_t(g) * 2 + 1];
      if (a == edge || b == edge) {
        return false;
      }
      if (a == -1) {
        a = edge;
        return true;
      }
      if (b == -1) {
        b = edge;
        return true;
      }
      return false;
    };
    uint64_t index_slots = 0;
    for (const int edge_i : ccg.adjacent_edges.index_range()) {
      const auto &edge = ccg.adjacent_edges[edge_i];
      if (edge.boundary_coords.size() > RegionClosure::max_members) {
        return reject("index_edge_members");
      }
      for (const auto &row : edge.boundary_coords) {
        if (row.size() != 2 * side ||
            uint64_t(row.size()) > RegionClosure::visit_limit - index_slots) {
          return reject("index_edge_layout_or_budget");
        }
        index_slots += row.size();
        const int a = row[0].grid_index, b = row[side].grid_index;
        if (a < 0 || b < 0 || a >= ccg.grids_num || b >= ccg.grids_num || a == b ||
            grid_face[a] < 0 || grid_face[a] != grid_face[b] ||
            !add_edge(a, edge_i) || !add_edge(b, edge_i)) {
          return reject("index_edge_incidence");
        }
        /* Match the exact native edge construction, including orientation. */
        const bool flipped = row[0].y == side - 1 && row[side - 1].x == 0;
        for (int k = 0; k < side; ++k) {
          const auto &p = row[k];
          const auto &q = row[side + k];
          const bool layout = flipped ?
              (p.x == side - k - 1 && p.y == side - 1 && q.x == side - 1 && q.y == k) :
              (p.x == side - 1 && p.y == side - k - 1 && q.x == k && q.y == side - 1);
          if (!layout || p.grid_index != a || q.grid_index != b) {
            return reject("index_edge_coordinates");
          }
        }
      }
    }
    for (const int vertex_i : ccg.adjacent_verts.index_range()) {
      const auto &vertex = ccg.adjacent_verts[vertex_i];
      if (vertex.corner_coords.size() > RegionClosure::max_members ||
          uint64_t(vertex.corner_coords.size()) > RegionClosure::visit_limit - index_slots) {
        return reject("index_vertex_members");
      }
      index_slots += vertex.corner_coords.size();
      for (const SubdivCCGCoord &p : vertex.corner_coords) {
        if (p.grid_index < 0 || p.grid_index >= ccg.grids_num ||
            p.x != side - 1 || p.y != side - 1 || grid_vertex[p.grid_index] != -1) {
          return reject("index_vertex_coordinates");
        }
        grid_vertex[p.grid_index] = vertex_i;
      }
    }
    for (int g = 0; g < ccg.grids_num; ++g) {
      if (grid_face[g] < 0 || grid_vertex[g] < 0 ||
          grid_edge[int64_t(g) * 2] < 0 || grid_edge[int64_t(g) * 2 + 1] < 0) {
        return reject("index_missing_incidence");
      }
    }
    std::printf("[T1533_INDEX] result=BUILT grids=%d slots=%llu authority=0\n",
                ccg.grids_num, static_cast<unsigned long long>(index_slots));
    index = local_index.get();
    if (cache_enabled) {
      const Span<int> edges = mesh.corner_edges(), verts = mesh.corner_verts();
      if (edges.size() != ccg.grids_num || verts.size() != ccg.grids_num) {
        return reject("cache_topology_layout");
      }
      local_index->corner_edges = Array<int>(edges.size());
      local_index->corner_verts = Array<int>(verts.size());
      std::copy(edges.begin(), edges.end(), local_index->corner_edges.begin());
      std::copy(verts.begin(), verts.end(), local_index->corner_verts.begin());
      local_index->owner = owner;
      local_index->view = view;
      local_index->mesh = &mesh;
      local_index->subdiv = ccg.subdiv;
      local_index->level = level;
      local_index->side = side;
      local_index->grids = ccg.grids_num;
      local_index->edges = mesh.edges_num;
      local_index->verts = mesh.verts_num;
      ccg.sculpt_region_index = std::move(local_index);
      std::printf("[T1533C_CACHE] result=BUILT owner=%llu view=%llu ms=%.3f authority=0\n",
                  static_cast<unsigned long long>(owner), static_cast<unsigned long long>(view),
                  (BLI_time_now_seconds() - index_start) * 1000.0);
    }
  }
  for (const int g : direct) {
    if (!plan.seed(g)) {
      return reject(plan.reason());
    }
  }
  for (rounds = 1; rounds <= RegionClosure::max_rounds; ++rounds) {
    const Span<int> grids(plan.grids().data(), int64_t(plan.grids().size()));
    const int64_t count = grids.size() * ccg.grid_area;
    std::unique_ptr<float3[]> staged(new (std::nothrow) float3[count]);
    if (!staged || !multires_reshape_stage_native_grids(
                       mesh, ccg, level, grids, MutableSpan<float3>(staged.get(), count))) {
      return reject("stage_rejected");
    }
    const auto inspect = [&](int g, int offset, int staged_index) {
      const float *stored = mdisps[g].disps[offset];
      bool changed = false;
      for (int axis = 0; axis < 3; ++axis) {
        const float old = stored[axis];
        if (!std::isfinite(old)) {
          return BoundaryDelta::Invalid;
        }
        if (staged_index >= 0) {
          const float value = staged[int64_t(staged_index) * ccg.grid_area + offset][axis];
          if (!std::isfinite(value)) {
            return BoundaryDelta::Invalid;
          }
          changed |= std::memcmp(&old, &value, sizeof(float)) != 0;
        }
      }
      return changed ? BoundaryDelta::Changed : BoundaryDelta::Unchanged;
    };
    const auto coord = [](int g, int x, int y) {
      return SubdivCCGCoord{g, short(x), short(y)};
    };
    const auto group = [&](int64_t n, const auto &read) {
      if (n < 0 || n > RegionClosure::max_members) {
        return false;
      }
      std::array<int64_t, RegionClosure::max_members> slots{};
      for (int j = 0; j < n; ++j) {
        const SubdivCCGCoord p = read(j);
        if (p.grid_index < 0 || p.grid_index >= ccg.grids_num ||
            p.x < 0 || p.y < 0 || p.x >= side || p.y >= side) {
          return false;
        }
        slots[j] = int64_t(p.grid_index) * ccg.grid_area + p.y * side + p.x;
      }
      return plan.group(slots.data(), int(n), inspect);
    };
    BitVector<> selected_faces, selected_edges, selected_vertices;
    if (indexed) {
      selected_faces.resize(ccg.faces.size(), false);
      selected_edges.resize(ccg.adjacent_edges.size(), false);
      selected_vertices.resize(ccg.adjacent_verts.size(), false);
      for (const int g : grids) {
        selected_faces[index->grid_face[g]].set();
        selected_edges[index->grid_edge[int64_t(g) * 2]].set();
        selected_edges[index->grid_edge[int64_t(g) * 2 + 1]].set();
        selected_vertices[index->grid_vertex[g]].set();
      }
    }
    for (const int face : ccg.faces.index_range()) {
      if (indexed && !selected_faces[face]) {
        continue;
      }
      const IndexRange face_grids = ccg.faces[face];
      int prev = int(face_grids.one_after_last() - 1);
      for (const int g : face_grids) {
        for (int i = 1; i < side; ++i) {
          if (!group(2, [&](int j) { return j == 0 ? coord(prev, i, 0) : coord(g, 0, i); })) {
            return reject(plan.valid() ? "face_group" : plan.reason());
          }
        }
        prev = g;
      }
      if (!group(face_grids.size(), [&](int j) {
            return coord(int(face_grids.start()) + j, 0, 0);
          })) {
        return reject(plan.valid() ? "face_center" : plan.reason());
      }
    }
    for (const int edge_i : ccg.adjacent_edges.index_range()) {
      if (indexed && !selected_edges[edge_i]) {
        continue;
      }
      const auto &edge = ccg.adjacent_edges[edge_i];
      const int64_t n = edge.boundary_coords.size();
      for (const auto &row : edge.boundary_coords) {
        if (row.size() != 2 * side) {
          return reject("edge_layout");
        }
      }
      if (n < 2) {
        continue;
      }
      for (int i = 1; i < 2 * side - 1; ++i) {
        if (!group(n, [&](int j) { return edge.boundary_coords[j][i]; })) {
          return reject(plan.valid() ? "edge_group" : plan.reason());
        }
      }
    }
    for (const int vertex_i : ccg.adjacent_verts.index_range()) {
      if (indexed && !selected_vertices[vertex_i]) {
        continue;
      }
      const auto &vertex = ccg.adjacent_verts[vertex_i];
      if (!group(vertex.corner_coords.size(), [&](int j) { return vertex.corner_coords[j]; })) {
        return reject(plan.valid() ? "vertex_group" : plan.reason());
      }
    }
    if (!plan.advance()) {
      if (!plan.valid()) {
        return reject(plan.reason());
      }
      r_grids.extend(grids);
      r_count = count;
      r_stage = std::move(staged);
      std::printf("[T1532_PLAN] result=CANDIDATE direct=%lld selected=%lld rounds=%d "
                  "visits=%llu payload_bytes=%llu indexed=%d coverage=unverified authority=0\n",
                  static_cast<long long>(direct.size()), static_cast<long long>(grids.size()),
                  rounds, static_cast<unsigned long long>(plan.visits()),
                  static_cast<unsigned long long>(count) * sizeof(float3), int(indexed));
      std::fflush(stdout);
      return true;
    }
  }
  rounds = RegionClosure::max_rounds;
  return reject("round_budget");
}

static bool multires_journal_plan_shadow(Mesh &mesh,
                                         SubdivCCG &ccg,
                                         const int level,
                                         const Span<int> direct,
                                         Vector<int> &r_grids,
                                         std::unique_ptr<float3[]> &r_stage,
                                         int64_t &r_count,
                                         const uint64_t owner,
                                         const uint64_t view,
                                         bool *r_audit_mismatch = nullptr)
{
  if (r_audit_mismatch) {
    *r_audit_mismatch = false;
  }
  const auto enabled = [](const char *name) {
    const char *v = BLI_getenv(name);
    return v && std::strcmp(v, "1") == 0;
  };
  const bool indexed = enabled("BLENDER_MULTIRES_REGION_INDEX_T1533");
  const bool audit = indexed && enabled("BLENDER_MULTIRES_REGION_INDEX_AUDIT_T1533");
  const double start = BLI_time_now_seconds();
  const bool ok = multires_journal_plan_shadow_impl(
      mesh, ccg, level, direct, r_grids, r_stage, r_count, indexed, owner, view);
  const double indexed_ms = (BLI_time_now_seconds() - start) * 1000.0;
  if (!audit) {
    return ok;
  }
  Vector<int> reference_grids;
  std::unique_ptr<float3[]> reference_stage;
  int64_t reference_count = 0;
  const double ref_start = BLI_time_now_seconds();
  const bool ref_ok = multires_journal_plan_shadow_impl(
      mesh, ccg, level, direct, reference_grids, reference_stage, reference_count, false, 0, 0);
  const double reference_ms = (BLI_time_now_seconds() - ref_start) * 1000.0;
  bool match = ok && ref_ok && r_count == reference_count &&
               r_grids.size() == reference_grids.size();
  if (match) {
    Array<int> reference_index(ccg.grids_num, -1);
    for (const int i : reference_grids.index_range()) {
      reference_index[reference_grids[i]] = i;
    }
    for (const int i : r_grids.index_range()) {
      const int j = reference_index[r_grids[i]];
      if (j < 0) {
        match = false;
        break;
      }
      for (int k = 0; k < ccg.grid_area && match; ++k) {
        const float3 &a = r_stage[int64_t(i) * ccg.grid_area + k];
        const float3 &b = reference_stage[int64_t(j) * ccg.grid_area + k];
        for (int axis = 0; axis < 3; ++axis) {
          match &= std::memcmp(&a[axis], &b[axis], sizeof(float)) == 0;
        }
      }
    }
  }
  std::printf("[T1533_INDEX_AUDIT] result=%s indexed_ok=%d reference_ok=%d "
              "indexed_grids=%lld reference_grids=%lld indexed_ms=%.3f reference_ms=%.3f "
              "authority=0\n",
              match ? "MATCH" : (!ok && !ref_ok) ? "BOTH_REFUSED" : "MISMATCH",
              int(ok), int(ref_ok), static_cast<long long>(r_grids.size()),
              static_cast<long long>(reference_grids.size()), indexed_ms, reference_ms);
  if (r_audit_mismatch) {
    *r_audit_mismatch = !match && (ok || ref_ok);
  }
  std::fflush(stdout);
  if (!match) {
    r_grids.clear();
    r_stage.reset();
    r_count = 0;
  }
  return match;
}

bool multires_region_expansion_probe_t1533(Object &object, int seed_grid, int expected_grid)
{
  const char *enabled = BLI_getenv("BLENDER_MULTIRES_REGION_EXPANSION_T1533");
  SculptSession *ss = object.runtime->sculpt_session;
  bke::pbvh::Tree *pbvh = bke::object::pbvh_get(object);
  if (!enabled || std::strcmp(enabled, "1") != 0 || !ss || !pbvh ||
      !bke::pbvh::multires_seam_producer_supported(object, *pbvh) ||
      !ss->subdiv_ccg || ss->cache || ss->filter_cache || ss->expand_cache) {
    return false;
  }
  SubdivCCG &ccg = *ss->subdiv_ccg;
  if (!ccg.dirty.coords || ccg.dirty.masks || ccg.dirty.hidden ||
      ccg.sculpt_seam_footprint_invalid || seed_grid == expected_grid ||
      seed_grid < 0 || expected_grid < 0 || seed_grid >= ccg.grids_num ||
      expected_grid >= ccg.grids_num) {
    return false;
  }
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  Vector<int> grids;
  std::unique_ptr<float3[]> stage;
  int64_t count = 0;
  /* Deliberately omit the other changed grid. This input is not the actual
   * journal, and must never reach the persistent route or ordinary stage. */
  bool audit_mismatch = false;
  const bool ok = multires_journal_plan_shadow(
      mesh, ccg, ccg.level, Span<int>(&seed_grid, 1), grids, stage, count,
      ss->multires_owner.epoch(), ss->multires_owner.view(), &audit_mismatch);
  const bool reached = ok && std::find(grids.begin(), grids.end(), expected_grid) != grids.end();
  std::printf("[T1533_EXPANSION] result=%s seed=%d expected=%d selected=%lld "
              "reached=%d synthetic_underseed=1 authority=0\n",
              reached ? "EXPANDED" : (ok || audit_mismatch) ? "MISMATCH" : "REFUSED",
              seed_grid, expected_grid, static_cast<long long>(grids.size()), int(reached));
  std::fflush(stdout);
  /* A safe refusal is logged distinctly; never claim it proves expansion. */
  return !audit_mismatch && (!ok || reached);
}

/* T153.3C: read-only observation of the original native publication.
 * Addresses are recorded as integers, never dereferenced after publication.
 * The optional numerical snapshot is bounded and does not become a writer. */
struct T1533CStorageAudit {
  struct LayerState {
    uintptr_t data = 0, sharing = 0;
    int64_t version = 0;
    bool valid = false, unique = false;
  };
  static LayerState state(const Mesh &mesh)
  {
    const int i = CustomData_get_active_layer_index(&mesh.corner_data, CD_MDISPS);
    if (i < 0 || i >= mesh.corner_data.totlayer) {
      return {};
    }
    const CustomDataLayer &layer = mesh.corner_data.layers[i];
    if (!layer.data || !layer.sharing_info || layer.sharing_info->is_expired()) {
      return {};
    }
    return {reinterpret_cast<uintptr_t>(layer.data),
            reinterpret_cast<uintptr_t>(layer.sharing_info),
            layer.sharing_info->version(), true, layer.sharing_info->is_mutable()};
  }
  LayerState before;
  std::unique_ptr<uintptr_t[]> addresses;
  std::unique_ptr<float3[]> values;
  int grids = 0, area = 0, level = 0;
  bool active = false;

  static const MDisps *storage(const Mesh &mesh, const SubdivCCG &ccg)
  {
    const auto *data = static_cast<const MDisps *>(
        CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
    if (!data || ccg.grids_num <= 0 || ccg.grid_area <= 0 || ccg.grid_size < 2 ||
        int64_t(ccg.grid_size) * ccg.grid_size != ccg.grid_area ||
        mesh.corners_num != ccg.grids_num) {
      return nullptr;
    }
    for (int g = 0; g < ccg.grids_num; ++g) {
      if (!data[g].disps || data[g].level != ccg.level ||
          data[g].totdisp != ccg.grid_area) {
        return nullptr;
      }
    }
    return data;
  }

  void capture(const Mesh &mesh, const SubdivCCG &ccg, bool has_stage)
  {
    const char *sharing_env = BLI_getenv("BLENDER_MULTIRES_REGION_SHARING_T1533C");
    /* BLI_getenv reuses a static buffer on MSVC. Consume before the next read. */
    const bool sharing = sharing_env && std::strcmp(sharing_env, "1") == 0;
    const char *numeric_env = BLI_getenv("BLENDER_MULTIRES_REGION_NUMERIC_T1533C");
    const bool numeric = numeric_env && (std::strcmp(numeric_env, "1") == 0 ||
                                         std::strcmp(numeric_env, "2") == 0);
    if (!sharing && !numeric) {
      return;
    }
    before = state(mesh);
    const MDisps *data = storage(mesh, ccg);
    if (!has_stage || !before.valid || !data ||
        int64_t(ccg.grids_num) * sizeof(uintptr_t) > 4 * 1024 * 1024) {
      std::printf("[T1533C_STORAGE] result=INCONCLUSIVE reason=preflight authority=0\n");
      return;
    }
    grids = ccg.grids_num;
    area = ccg.grid_area;
    level = ccg.level;
    addresses.reset(new (std::nothrow) uintptr_t[grids]);
    if (!addresses) {
      std::printf("[T1533C_STORAGE] result=INCONCLUSIVE reason=addresses authority=0\n");
      return;
    }
    for (int g = 0; g < grids; ++g) {
      addresses[g] = reinterpret_cast<uintptr_t>(data[g].disps);
    }
    active = true;
    /* Mode 1 isolates shared-layer publication, mode 2 audits all eligible ones.
     * Budget covers only the additional snapshot, not total process RSS. */
    if (numeric && (!before.unique || std::strcmp(numeric_env, "2") == 0)) {
      constexpr int64_t budget = int64_t(384) * 1024 * 1024;
      const int64_t count = int64_t(grids) * area;
      if (count <= budget / int64_t(sizeof(float3))) {
        values.reset(new (std::nothrow) float3[count]);
      }
      if (!values) {
        std::printf("[T1533C_NUMERIC] result=INCONCLUSIVE reason=budget_or_alloc authority=0\n");
      }
      else {
        for (int g = 0; g < grids; ++g) {
          for (int k = 0; k < area; ++k) {
            for (int axis = 0; axis < 3; ++axis) {
              std::memcpy(&values[int64_t(g) * area + k][axis],
                          &data[g].disps[k][axis], sizeof(float));
            }
          }
        }
      }
    }
  }

  void finish(const Mesh &mesh, const SubdivCCG &ccg, const Span<int> selected,
              const double native_ms)
  {
    if (!active) {
      return;
    }
    const LayerState after = state(mesh);
    const MDisps *data = storage(mesh, ccg);
    if (!after.valid || !data || grids != ccg.grids_num || area != ccg.grid_area ||
        level != ccg.level) {
      std::printf("[T1533C_STORAGE] result=INCONCLUSIVE reason=post_layout authority=0\n");
      return;
    }
    uint64_t moved = 0;
    for (int g = 0; g < grids; ++g) {
      moved += addresses[g] != reinterpret_cast<uintptr_t>(data[g].disps);
    }
    std::printf("[T1533C_STORAGE] result=OBSERVED unique_before=%d unique_after=%d "
                "layer_moved=%d sharing_moved=%d version_before=%lld version_after=%lld "
                "grid_addresses_changed=%llu logical_moved_bytes=%llu native_ms=%.3f authority=0\n",
                int(before.unique), int(after.unique), int(before.data != after.data),
                int(before.sharing != after.sharing), static_cast<long long>(before.version),
                static_cast<long long>(after.version), static_cast<unsigned long long>(moved),
                static_cast<unsigned long long>(moved) * area * 3 * sizeof(float), native_ms);
    if (!values) {
      return;
    }
    BitVector<> included(grids, false);
    for (const int g : selected) {
      if (g < 0 || g >= grids) {
        std::printf("[T1533C_NUMERIC] result=INCONCLUSIVE reason=selection authority=0\n");
        return;
      }
      included[g].set();
    }
    uint64_t changed_grids = 0, changed_samples = 0, changed_components = 0;
    uint64_t finite_components = 0, changed_finite = 0, nonfinite = 0, boundary = 0, interior = 0;
    uint64_t above_1e7 = 0, above_1e5 = 0, signed_zero_only = 0;
    double max_abs = 0.0, sum_sq = 0.0;
    for (int g = 0; g < grids; ++g) {
      if (included[g]) {
        continue;
      }
      bool grid_changed = false;
      for (int k = 0; k < area; ++k) {
        bool sample_changed = false;
        for (int axis = 0; axis < 3; ++axis) {
          const float &a = values[int64_t(g) * area + k][axis];
          const float &b = data[g].disps[k][axis];
          const bool changed = std::memcmp(&a, &b, sizeof(float)) != 0;
          changed_components += changed;
          sample_changed |= changed;
          if (!std::isfinite(a) || !std::isfinite(b)) {
            ++nonfinite;
            continue;
          }
          ++finite_components;
          changed_finite += changed;
          const double delta = std::abs(double(a) - double(b));
          signed_zero_only += changed && delta == 0.0;
          above_1e7 += delta > 1e-7;
          above_1e5 += delta > 1e-5;
          max_abs = std::max(max_abs, delta);
          sum_sq += delta * delta;
        }
        changed_samples += sample_changed;
        grid_changed |= sample_changed;
        if (sample_changed) {
          const int x = k % ccg.grid_size, y = k / ccg.grid_size;
          const bool seam = x == 0 || y == 0 || x == ccg.grid_size - 1 ||
                            y == ccg.grid_size - 1;
          boundary += seam;
          interior += !seam;
        }
      }
      changed_grids += grid_changed;
    }
    const double rms = finite_components ? std::sqrt(sum_sq / double(finite_components)) : 0.0;
    const double rms_changed = changed_finite ? std::sqrt(sum_sq / double(changed_finite)) : 0.0;
    std::printf("[T1533C_NUMERIC] result=%s excluded_changed=%llu changed_samples=%llu "
                "changed_components=%llu boundary_samples=%llu interior_samples=%llu "
                "signed_zero_only=%llu above_1e-7=%llu above_1e-5=%llu max_abs=%.9g "
                "rms_all_finite=%.9g rms_changed_finite=%.9g nonfinite=%llu space=tangent authority=0\n",
                nonfinite ? "INCONCLUSIVE" : "OBSERVED",
                static_cast<unsigned long long>(changed_grids),
                static_cast<unsigned long long>(changed_samples),
                static_cast<unsigned long long>(changed_components),
                static_cast<unsigned long long>(boundary),
                static_cast<unsigned long long>(interior),
                static_cast<unsigned long long>(signed_zero_only),
                static_cast<unsigned long long>(above_1e7),
                static_cast<unsigned long long>(above_1e5), max_abs, rms, rms_changed,
                static_cast<unsigned long long>(nonfinite));
    std::fflush(stdout);
  }
};

/* T15.3I-A: prepare exact native payload and exercise a scratch copy.
 * No writable CustomData acquisition, live copy or publication authority. */
static void multires_region_payload_probe(const Object &object,
                                           const Mesh &mesh,
                                           const MultiresModifierData &mmd,
                                           const SculptSession &ss,
                                           const SubdivCCG &ccg,
                                           const Span<int> grids,
                                           const Span<float3> staged)
{
  using namespace bke::multires_journal;
  const auto reject = [](const char *why) {
    std::printf("[T1533_PAYLOAD] result=REFUSED reason=%s live_write=0 authority=0\n", why);
    std::fflush(stdout);
  };
  if (ss.subdiv_ccg != &ccg || ss.multires_modifier != &mmd ||
      ss.multires_owner.epoch() == 0 || ss.multires_owner.view() == 0 ||
      !(ss.multires_owner.key() == bke::multires_owner::Key{
          object.id.session_uid, mesh.id.session_uid, mmd.modifier.persistent_uid}) ||
      ccg.sculpt_seam_footprint_invalid || !ccg.dirty.coords ||
      ccg.dirty.masks || ccg.dirty.hidden) {
    return reject("scope");
  }
  const int index = CustomData_get_active_layer_index(&mesh.corner_data, CD_MDISPS);
  if (index < 0 || index >= mesh.corner_data.totlayer) {
    return reject("layer");
  }
  const CustomDataLayer &layer = mesh.corner_data.layers[index];
  const auto *mdisps = static_cast<const MDisps *>(layer.data);
  if (!mdisps || !layer.sharing_info || layer.sharing_info->is_expired()) {
    return reject("sharing");
  }
  const bool unique = layer.sharing_info->is_mutable();
  const int64_t version = layer.sharing_info->version();
  const uint64_t owner_before = ss.multires_owner.epoch();
  const uint64_t view_before = ss.multires_owner.view();
  const auto layer_before = T1533CStorageAudit::state(mesh);
  PreparedRegionPayload payload;
  if (!payload.prepare(ccg.grids_num, ccg.level, ccg.grid_area, grids.data(),
                       grids.size(), staged.size(),
                       [&](int g) {
                         return GridPayloadView{mdisps[g].disps, mdisps[g].level,
                                                mdisps[g].totdisp};
                       },
                       [&](uint64_t i, int axis) { return staged[i][axis]; })) {
    return reject(payload.reason());
  }
  /* Independently allocated scratch; reverse grid order to exercise the
   * selected-ID scatter rather than merely copying a contiguous stage. */
  std::unique_ptr<GridTriple[]> scratch(new (std::nothrow) GridTriple[payload.samples()]);
  if (!scratch) {
    return reject("scratch_allocation");
  }
  Array<int> destination_index(ccg.grids_num, -1);
  for (const int i : grids.index_range()) {
    destination_index[grids[i]] = int(grids.size() - 1 - i);
  }
  for (uint64_t i = 0; i < payload.samples(); ++i) {
    for (int axis = 0; axis < 3; ++axis) {
      scratch[i][axis] = std::numeric_limits<float>::quiet_NaN();
    }
  }
  if (!payload.scatter_to_scratch([&](int g) -> GridTriple * {
        return scratch.get() + int64_t(destination_index[g]) * ccg.grid_area;
      })) {
    return reject("scratch_scatter");
  }
  uint64_t different = 0;
  for (const int i : grids.index_range()) {
    for (int k = 0; k < ccg.grid_area; ++k) {
      const auto &dst = scratch[int64_t(destination_index[grids[i]]) * ccg.grid_area + k];
      const float3 &src = staged[int64_t(i) * ccg.grid_area + k];
      for (int axis = 0; axis < 3; ++axis) {
        different += std::memcmp(&dst[axis], &src[axis], sizeof(float)) != 0;
      }
    }
  }
  const bool stable = layer.data == mdisps && layer.sharing_info->version() == version &&
                      layer.sharing_info->is_mutable() == unique;
  const char *preflight_env = BLI_getenv("BLENDER_MULTIRES_REGION_PREFLIGHT_T1533C");
  if (preflight_env && std::strcmp(preflight_env, "1") == 0) {
    const auto layer_after = T1533CStorageAudit::state(mesh);
    const bool identity_stable = layer_before.valid && layer_after.valid &&
                                 layer_before.data == layer_after.data &&
                                 layer_before.sharing == layer_after.sharing &&
                                 layer_before.version == layer_after.version &&
                                 layer_before.unique == layer_after.unique;
    const bool scope_stable = ss.subdiv_ccg == &ccg && ss.multires_modifier == &mmd &&
                              ss.multires_owner.epoch() == owner_before &&
                              ss.multires_owner.view() == view_before &&
                              ss.multires_owner.key() == bke::multires_owner::Key{
                                  object.id.session_uid, mesh.id.session_uid,
                                  mmd.modifier.persistent_uid} &&
                              ccg.dirty.coords && !ccg.dirty.masks && !ccg.dirty.hidden &&
                              !ccg.sculpt_seam_footprint_invalid;
    std::printf("[T1533C_PREFLIGHT] result=%s scope_stable=%d sharing_stable=%d unique=%d "
                "scratch_diff=%llu coverage=unverified live_write=0 authority=0\n",
                stable && identity_stable && scope_stable && !different ? "SHADOW_READY" : "REFUSED",
                int(scope_stable), int(stable && identity_stable), int(unique),
                static_cast<unsigned long long>(different));
  }
  std::printf("[T1533_PAYLOAD] result=%s grids=%lld samples=%llu component_diff=%llu "
              "unique_layer=%d sharing_stable=%d owner=%llu view=%llu "
              "live_write=0 authority=0\n",
              stable && !different ? "SCRATCH_MATCH" : "MISMATCH",
              static_cast<long long>(grids.size()),
              static_cast<unsigned long long>(payload.samples()),
              static_cast<unsigned long long>(different), int(unique), int(stable),
              static_cast<unsigned long long>(ss.multires_owner.epoch()),
              static_cast<unsigned long long>(ss.multires_owner.view()));
  std::fflush(stdout);
}

static void multires_journal_compare_native_stage(const Mesh &mesh,
                                                   const SubdivCCG &ccg,
                                                   const Span<int> grids,
                                                   const Span<float3> staged)
{
  const auto *mdisps = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  if (!mdisps || staged.size() != grids.size() * int64_t(ccg.grid_area)) {
    std::printf("[T15_NATIVE_STAGE] result=INCONCLUSIVE reason=storage authority=0\n");
    return;
  }
  int64_t changed = 0, nonfinite = 0;
  double maximum = 0.0, sum = 0.0;
  for (const int i : grids.index_range()) {
    const int grid = grids[i];
    if (grid < 0 || grid >= mesh.corners_num || !mdisps[grid].disps ||
        mdisps[grid].level != ccg.level || mdisps[grid].totdisp != ccg.grid_area)
    {
      std::printf("[T15_NATIVE_STAGE] result=INCONCLUSIVE reason=layout authority=0\n");
      return;
    }
    for (int offset = 0; offset < ccg.grid_area; ++offset) {
      const float3 &a = staged[int64_t(i) * ccg.grid_area + offset];
      const float *b = mdisps[grid].disps[offset];
      bool different = false, finite = true;
      double squared = 0.0;
      for (int axis = 0; axis < 3; ++axis) {
        const float x = a[axis], y = b[axis];
        different |= std::memcmp(&x, &y, sizeof(float)) != 0;
        finite &= std::isfinite(x) && std::isfinite(y);
        const double delta = double(x) - double(y);
        squared += delta * delta;
      }
      changed += different;
      if (!finite) {
        ++nonfinite;
        continue;
      }
      maximum = std::max(maximum, squared);
      sum += squared;
    }
  }
  std::printf("[T15_NATIVE_STAGE] result=%s grids=%d samples=%lld bit_changed=%lld "
              "nonfinite=%lld tangent_max=%.12g tangent_rms=%.12g "
              "coverage=unverified authority=0\n",
              nonfinite ? "INCONCLUSIVE" : changed ? "MISMATCH" : "MATCH",
              int(grids.size()), static_cast<long long>(staged.size()),
              static_cast<long long>(changed), static_cast<long long>(nonfinite),
              nonfinite ? 0.0 : std::sqrt(maximum),
              nonfinite ? 0.0 : std::sqrt(sum / double(staged.size())));
  std::fflush(stdout);
}

/* Detached rebuild: descriptors borrow persistent storage only during the
 * synchronous evaluation. Selected data is copied into real float[3] arrays,
 * not type-punned from float3. The original mesh/CCG/PBVH is never rebound. */
static bool multires_journal_rebuild_shadow(const Mesh &mesh,
                                             const MultiresModifierData &mmd,
                                             const SubdivCCG &live,
                                             const Span<int> grids,
                                             const Span<float3> stage,
                                             const bool hybrid,
                                             Array<float3> &positions)
{
  using namespace bke::subdiv;
  if (live.grids_num <= 0 || live.grids_num != mesh.corners_num ||
      live.grid_area <= 0 || live.grid_size < 2 ||
      live.level < 1 || live.level > 13 ||
      live.grid_size != grid_size_from_level(live.level) ||
      int64_t(live.grid_area) != int64_t(live.grid_size) * live.grid_size ||
      mesh.faces_num <= 0 ||
      live.level != mmd.totlvl || live.positions.size() !=
          int64_t(live.grids_num) * live.grid_area ||
      grids.is_empty() || grids.size() > live.grids_num ||
      (hybrid && stage.size() != grids.size() * int64_t(live.grid_area)))
  {
    return false;
  }
  /* Peak modeled coordinate payload: retained hybrid positions, new CCG
   * positions + normals, plus stage and its selected-slot descriptor overlay.
   * OpenSubdiv internal buffers, topology, allocator overhead and other
   * diagnostics are additional; this is not a total process memory guarantee. */
  const uint64_t samples = uint64_t(live.positions.size());
  const uint64_t selected_samples = uint64_t(grids.size()) * uint64_t(live.grid_area);
  if (!bke::multires_reconstruction_audit::rebuild_payload_fits(
          samples, selected_samples, sizeof(float3)))
  {
    return false;
  }
  const auto *original = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  /* Legacy external-test API only reads the layer flag. */
  if (!original || CustomData_external_test(const_cast<CustomData *>(&mesh.corner_data),
                                            CD_MDISPS)) {
    return false;
  }
  using Triple = float[3];
  std::unique_ptr<MDisps[]> descriptors;
  std::unique_ptr<Triple[]> selected;
  const MDisps *read_grids = original;
  if (hybrid) {
    descriptors.reset(new (std::nothrow) MDisps[live.grids_num]);
    selected.reset(new (std::nothrow) Triple[selected_samples]);
    if (!descriptors || !selected) {
      return false;
    }
    for (int g = 0; g < live.grids_num; ++g) {
      descriptors[g] = original[g];
    }
    BitVector<> seen(live.grids_num, false);
    for (const int i : grids.index_range()) {
      const int g = grids[i];
      if (g < 0 || g >= live.grids_num || seen[g]) {
        return false;
      }
      seen[g].set();
      const int64_t start = int64_t(i) * live.grid_area;
      for (int j = 0; j < live.grid_area; ++j) {
        for (int axis = 0; axis < 3; ++axis) {
          selected[start + j][axis] = stage[start + j][axis];
        }
      }
      descriptors[g].disps = selected.get() + start;
    }
    read_grids = descriptors.get();
  }
  Settings settings;
  BKE_multires_subdiv_settings_init(&settings, &mmd);
  Subdiv *subdiv = new_from_mesh(&settings, &mesh);
  if (!subdiv) {
    return false;
  }
  if (!displacement_attach_native_shadow(subdiv, &mesh, &mmd, read_grids, live.grids_num) ||
      !eval_begin_from_mesh(subdiv, &mesh, SUBDIV_EVALUATOR_TYPE_CPU))
  {
    free(subdiv);
    return false;
  }
  const SubdivToCCGSettings ccg_settings{2 * live.grid_size - 1, true, false};
  /* With a successfully initialized CPU evaluator, BKE_subdiv_to_ccg takes
   * ownership of subdiv (including its internal failure path). */
  auto rebuilt = BKE_subdiv_to_ccg(*subdiv, ccg_settings, mesh);
  if (!rebuilt || rebuilt->level != live.level || rebuilt->grids_num != live.grids_num ||
      rebuilt->grid_area != live.grid_area || rebuilt->positions.size() != live.positions.size())
  {
    return false;
  }
  positions = std::move(rebuilt->positions);
  /* Destroy evaluator before the borrowed descriptors/selected buffers. */
  rebuilt.reset();
  return true;
}

static void multires_journal_report_rebuild(const char *route,
                                            const Span<float3> target,
                                            const Span<float3> reconstructed)
{
  bke::multires_reconstruction_audit::Metrics metrics;
  if (target.size() != reconstructed.size()) {
    std::printf("[T15_NATIVE_REBUILD] route=%s result=INCONCLUSIVE reason=layout authority=0\n",
                route);
    return;
  }
  for (const int64_t i : target.index_range()) {
    metrics.add(target[i], reconstructed[i]);
  }
  std::printf("[T15_NATIVE_REBUILD] route=%s result=%s samples=%llu bit_changed=%llu "
              "nonfinite=%llu max=%.12g rms=%.12g seam_average=1 authority=0\n",
              route, metrics.comparable() ? "OBSERVED" : "INCONCLUSIVE",
              static_cast<unsigned long long>(metrics.samples),
              static_cast<unsigned long long>(metrics.bit_changed),
              static_cast<unsigned long long>(metrics.nonfinite),
              metrics.maximum(), metrics.rms());
  std::fflush(stdout);
}

/* T153.4-7: explicitly opted-in fixture experiment. Default route unchanged.
 * VERIFY compares a detached global reference on every eligible publication.
 * BENCH verifies the first publication in each uninterrupted owner/view
 * interval, then measures guarded commits. ROLLBACK injects a failure after
 * the first grid copy and always returns to the legacy writer on success. */
enum class T1534Mode { Off, Verify, Rollback, Bench };
static T1534Mode t1534_mode()
{
  const char *v = BLI_getenv("BLENDER_MULTIRES_REGION_WRITER_T1534");
  if (v && std::strcmp(v, "VERIFY") == 0) { return T1534Mode::Verify; }
  if (v && std::strcmp(v, "ROLLBACK") == 0) { return T1534Mode::Rollback; }
  if (v && std::strcmp(v, "BENCH") == 0) { return T1534Mode::Bench; }
  return T1534Mode::Off;
}

static void t1534_forget_verified(SubdivCCG &ccg)
{
  ccg.sculpt_region_verified_owner = 0;
  ccg.sculpt_region_verified_view = 0;
}

/* Capture after the same successful retained-view publication and journal
 * baseline. Store the identity of the persistent layer, not a mutable pointer.
 * All comparisons are performed again before the first live displacement copy. */
static void t1534_capture_publication(const Mesh &mesh, SubdivCCG &ccg)
{
  ccg.sculpt_region_publication.reset();
  if (t1534_mode() == T1534Mode::Off || !ccg.sculpt_journal_baseline.active()) {
    return;
  }
  const auto layer = T1533CStorageAudit::state(mesh);
  if (!layer.valid || !layer.unique || !ccg.subdiv) {
    t1534_forget_verified(ccg);
    return;
  }
  const auto positions = mesh.vert_positions();
  const auto edges = mesh.edges();
  const auto corner_edges = mesh.corner_edges();
  const auto corner_verts = mesh.corner_verts();
  const auto faces = mesh.faces();
  const int64_t bytes = positions.size() * int64_t(sizeof(float3)) +
                        edges.size() * int64_t(sizeof(int2)) +
                        (corner_edges.size() + corner_verts.size() +
                         faces.size() + 1) * int64_t(sizeof(int));
  if (bytes > 16 * 1024 * 1024 || faces.is_empty()) {
    t1534_forget_verified(ccg);
    return;
  }
  auto p = std::make_unique<SubdivCCG::SculptRegionPublication>();
  p->window = ccg.sculpt_journal_baseline.scope().publication;
  p->layer_data = layer.data;
  p->sharing = layer.sharing;
  p->version = layer.version;
  p->mesh = &mesh;
  p->subdiv = ccg.subdiv;
  p->coarse_positions = Array<float3>(positions.size());
  p->coarse_edges = Array<int2>(edges.size());
  p->corner_edges = Array<int>(corner_edges.size());
  p->corner_verts = Array<int>(corner_verts.size());
  p->face_offsets = Array<int>(faces.size() + 1);
  std::copy(positions.begin(), positions.end(), p->coarse_positions.begin());
  std::copy(edges.begin(), edges.end(), p->coarse_edges.begin());
  std::copy(corner_edges.begin(), corner_edges.end(), p->corner_edges.begin());
  std::copy(corner_verts.begin(), corner_verts.end(), p->corner_verts.begin());
  for (const int f : faces.index_range()) {
    p->face_offsets[f] = int(faces[f].start());
  }
  p->face_offsets[faces.size()] = mesh.corners_num;
  ccg.sculpt_region_publication = std::move(p);
}

/* No hash collision can hide a changed coarse vertex/corner/edge here.
 * Owner/view invalidation must still cover modifier/evaluator state. */
static bool t1534_same_coarse(const Mesh &mesh, const SubdivCCG::SculptRegionPublication &p)
{
  const auto pos = mesh.vert_positions();
  const auto edges = mesh.edges();
  const auto ce = mesh.corner_edges(), cv = mesh.corner_verts();
  const auto faces = mesh.faces();
  if (pos.size() != p.coarse_positions.size() || edges.size() != p.coarse_edges.size() ||
      ce.size() != p.corner_edges.size() || cv.size() != p.corner_verts.size() ||
      faces.size() + 1 != p.face_offsets.size() ||
      !std::equal(ce.begin(), ce.end(), p.corner_edges.begin()) ||
      !std::equal(cv.begin(), cv.end(), p.corner_verts.begin()) ||
      p.face_offsets[faces.size()] != mesh.corners_num) {
    return false;
  }
  for (const int i : pos.index_range()) {
    for (int a = 0; a < 3; ++a) {
      if (!std::isfinite(pos[i][a]) ||
          std::memcmp(&pos[i][a], &p.coarse_positions[i][a], sizeof(float)) != 0) {
        return false;
      }
    }
  }
  for (const int i : edges.index_range()) {
    if (edges[i][0] != p.coarse_edges[i][0] || edges[i][1] != p.coarse_edges[i][1]) {
      return false;
    }
  }
  for (const int f : faces.index_range()) {
    if (faces[f].start() != p.face_offsets[f] ||
        faces[f].one_after_last() != p.face_offsets[f + 1]) {
      return false;
    }
  }
  return true;
}

/* Independent oracle: run the existing writer on a detached copy of the
 * original coarse mesh, compare selected tangent payload bitwise, then
 * reconstruct the hybrid and full storage through separate CPU evaluators.
 * It deliberately does not require the global writer's excluded tangent
 * re-encoding to be bit-identical, only the reconstructed geometry.
 * No write to the original mesh is performed by this oracle. */
static bool t1534_verify_reference(Mesh &mesh, MultiresModifierData &mmd,
                                  SubdivCCG &ccg, Span<int> grids, Span<float3> stage)
{
  const double start = BLI_time_now_seconds();
  /* Extra detached storage is bounded independently of evaluator/baseline
   * buffers. This is a modeled allocation, not a process RSS guarantee. */
  constexpr uint64_t reference_budget = uint64_t(384) * 1024 * 1024;
  if (ccg.grids_num <= 0 || ccg.grid_area <= 0 ||
      uint64_t(ccg.grids_num) * uint64_t(ccg.grid_area) >
          reference_budget / sizeof(float[3])) {
    return false;
  }
  Mesh *reference = BKE_mesh_copy_for_eval(mesh);
  if (!reference) {
    return false;
  }
  BLI_SCOPED_DEFER([&]() { BKE_id_free(nullptr, reference); });
  if (!multiresModifier_reshapeFromCCG(mmd.totlvl, reference, &ccg)) {
    return false;
  }
  const MDisps *r = T1533CStorageAudit::storage(*reference, ccg);
  if (!r) {
    return false;
  }
  uint64_t tangent_diff = 0, geometry_diff = 0, nonfinite = 0;
  for (const int i : grids.index_range()) {
    for (int k = 0; k < ccg.grid_area; ++k) {
      for (int a = 0; a < 3; ++a) {
        tangent_diff += std::memcmp(&stage[int64_t(i) * ccg.grid_area + k][a],
                                    &r[grids[i]].disps[k][a], sizeof(float)) != 0;
      }
    }
  }
  Array<float3> hybrid, full;
  const bool rebuilt = !tangent_diff &&
      multires_journal_rebuild_shadow(mesh, mmd, ccg, grids, stage, true, hybrid) &&
      multires_journal_rebuild_shadow(*reference, mmd, ccg, grids, {}, false, full) &&
      hybrid.size() == full.size() && full.size() == ccg.positions.size();
  if (rebuilt) {
    for (const int64_t i : full.index_range()) {
      bool changed = false;
      for (int a = 0; a < 3; ++a) {
        nonfinite += !std::isfinite(full[i][a]) || !std::isfinite(hybrid[i][a]);
        changed |= std::memcmp(&full[i][a], &hybrid[i][a], sizeof(float)) != 0;
      }
      geometry_diff += changed;
    }
  }
  const bool ok = rebuilt && !tangent_diff && !geometry_diff && !nonfinite;
  std::printf("[T1534_REFERENCE] result=%s selected_diff=%llu rebuilt_diff=%llu "
              "nonfinite=%llu rebuilt=%d ms=%.3f\n", ok ? "MATCH" : "REFUSED",
              static_cast<unsigned long long>(tangent_diff),
              static_cast<unsigned long long>(geometry_diff),
              static_cast<unsigned long long>(nonfinite), int(rebuilt),
              (BLI_time_now_seconds() - start) * 1000.0);
  std::fflush(stdout);
  return ok;
}

/* Recovery evidence is separate from view/session lifetime. First fatal
 * record retains at most two bounded regional arrays until process exit. */
static bke::multires_journal::PublicationRecoveryEvidenceStore multires_recovery_evidence;
static bke::multires_journal::PublicationRecoveryRegistry multires_recovery_registry;

/* Partial provenance, captured before the first displacement store.
 * Coarse geometry and a subset of evaluator settings only; no protected
 * domain proof and no complete evaluator recipe. */
static void multires_recovery_provenance(
    const SubdivCCG::SculptRegionPublication &p,
    const MultiresModifierData &mmd,
    bke::multires_journal::RecoveryEvidenceIdentity &id)
{
  using bke::multires_journal::RecoveryDigest;
  RecoveryDigest coarse, settings;
  coarse.u64(p.coarse_positions.size());
  for (const float3 &v : p.coarse_positions) {
    for (int a = 0; a < 3; ++a) coarse.f32(v[a]);
  }
  coarse.u64(p.coarse_edges.size());
  for (const int2 &e : p.coarse_edges) {
    coarse.u64(uint64_t(e[0]));
    coarse.u64(uint64_t(e[1]));
  }
  for (const auto *array : {&p.corner_edges, &p.corner_verts, &p.face_offsets}) {
    coarse.u64(array->size());
    for (const int v : *array) coarse.u64(uint64_t(v));
  }
  for (const int v : {int(mmd.lvl), int(mmd.sculptlvl), int(mmd.renderlvl), int(mmd.totlvl),
                      int(mmd.flags), int(mmd.quality), int(mmd.uv_smooth), int(mmd.boundary_smooth),
                      mmd.sculpt_displacement_enabled, mmd.sculpt_displacement_mapping,
                      mmd.sculpt_shrinkwrap_enabled, mmd.sculpt_layer_recording}) {
    settings.u64(uint64_t(v));
  }
  settings.f32(mmd.sculpt_displacement_strength);
  settings.f32(mmd.sculpt_displacement_midlevel);
  settings.f32(mmd.sculpt_shrinkwrap_strength);
  settings.f32(mmd.sculpt_shrinkwrap_offset);
  id.coarse_digest = coarse.value();
  id.settings_digest = settings.value();
  id.proof_flags = 3; /* coarse hash and partial settings hash; NOT exact proof. */
}

struct T1534Decision {
  bool committed = false, fatal = false, oracle = false, evaluator_rebound = false;
  const char *reason = "disabled";
  double copy_ms = 0.0;
};

static T1534Decision t1534_publish(Mesh &mesh, Object &object, MultiresModifierData &mmd,
                                  SculptSession &ss, SubdivCCG &ccg, bool allowed,
                                  Span<int> grids, Span<float3> stage, T1534Mode mode)
{
  using namespace bke::multires_journal;
  T1534Decision out;
  if (mode == T1534Mode::Off) {
    return out;
  }
  const auto refuse = [&](const char *why) {
    t1534_forget_verified(ccg);
    out.reason = why;
    return out;
  };
  const auto layer = T1533CStorageAudit::state(mesh);
  if (!layer.valid || !layer.unique) {
    return refuse("shared_or_invalid_storage");
  }
  if (!allowed || !baseline_enabled() || grids.is_empty() || stage.is_empty() ||
      ss.subdiv_ccg != &ccg ||
      ss.multires_modifier != &mmd || ss.cache || ss.filter_cache || ss.expand_cache ||
      ss.multires_owner.notifications().exhausted ||
      !(ss.multires_owner.key() == bke::multires_owner::Key{
          object.id.session_uid, mesh.id.session_uid, mmd.modifier.persistent_uid}) ||
      !ccg.dirty.coords || ccg.dirty.masks || ccg.dirty.hidden ||
      ccg.sculpt_seam_footprint_invalid || stage.size() != grids.size() * int64_t(ccg.grid_area)) {
    return refuse("scope");
  }
  const auto *p = ccg.sculpt_region_publication.get();
  const uint64_t owner = ss.multires_owner.epoch(), view = ss.multires_owner.view();
  const auto &baseline = ccg.sculpt_journal_baseline;
  if (!p || !baseline.active() || !owner || !view ||
      !(baseline.scope() == Scope{owner, view, p->window, ccg.level, ccg.grids_num, ccg.grid_area}) ||
      p->window != ccg.sculpt_region_covered_window || !ccg.sculpt_region_changed_samples ||
      p->layer_data != layer.data || p->sharing != layer.sharing || p->version != layer.version ||
      p->mesh != &mesh || p->subdiv != ccg.subdiv || !t1534_same_coarse(mesh, *p)) {
    return refuse("coverage_or_revision");
  }
  /* The independent net-coordinate comparison already checked every sample
   * against the raw journal AND PBVH. Require all journal grids in the FINAL
   * closure, not just the input seed. The flush caller must be quiescent. */
  BitVector<> included(ccg.grids_num, false);
  for (const int g : grids) {
    if (g < 0 || g >= ccg.grids_num || included[g]) {
      return refuse("region_layout");
    }
    included[g].set();
  }
  for (const int g : ccg.sculpt_dirty_position_grids) {
    if (g < 0 || g >= ccg.grids_num || !included[g]) {
      return refuse("missing_journal_grid");
    }
  }
  if (ccg.sculpt_dirty_position_grids.is_empty()) {
    return refuse("empty_journal");
  }
  const MDisps *old = T1533CStorageAudit::storage(mesh, ccg);
  if (!old || layer.version == std::numeric_limits<int64_t>::max()) {
    return refuse("descriptors");
  }
  RegionTransaction tx;
  if (!tx.prepare(ccg.grids_num, ccg.level, ccg.grid_area, grids.data(), grids.size(),
                  stage.size(),
                  [&](int g) { return GridPayloadView{old[g].disps, old[g].level, old[g].totdisp}; },
                  [&](uint64_t i, int a) { return stage[int64_t(i)][a]; })) {
    return refuse("prepare");
  }
  const bool need_oracle = mode == T1534Mode::Verify ||
      (mode == T1534Mode::Bench &&
       (ccg.sculpt_region_verified_owner != owner || ccg.sculpt_region_verified_view != view));
  if (need_oracle) {
    out.oracle = true;
    if (!t1534_verify_reference(mesh, mmd, ccg, grids, stage)) {
      return refuse("reference");
    }
  }
  /* The detached oracle can temporarily share the original layer. Check
   * identity, uniqueness and version again after its destruction. */
  const auto current = T1533CStorageAudit::state(mesh);
  if (!current.valid || !current.unique || current.data != layer.data ||
      current.sharing != layer.sharing || current.version != layer.version ||
      ss.multires_owner.epoch() != owner || ss.multires_owner.view() != view ||
      ss.subdiv_ccg != &ccg || ccg.sculpt_seam_footprint_invalid ||
      ccg.sculpt_region_covered_window != p->window || !t1534_same_coarse(mesh, *p)) {
    return refuse("pre_acquire_revision");
  }
  const char *publication_env = BLI_getenv("BLENDER_MULTIRES_PUBLICATION_T1538");
  const bool extended = publication_env && std::strcmp(publication_env, "1") == 0;
  auto *subdiv = ccg.subdiv;
  auto *previous_evaluator = subdiv->displacement_evaluator;
  using PreparedEvaluator = std::unique_ptr<bke::subdiv::Displacement,
                                            decltype(&bke::subdiv::displacement_free_prepared)>;
  PreparedEvaluator prepared(nullptr, bke::subdiv::displacement_free_prepared);
  if (extended) {
    prepared.reset(bke::subdiv::displacement_prepare_native_publication(
        *subdiv, mesh, mmd, multires_texture_mapping_matrix(mmd, object)));
    if (!prepared) {
      return refuse("evaluator_prepare");
    }
  }
  /* Native mutable acquisition increments the implicit-sharing revision.
   * A COW or unexpected descriptor/revision is not eligible. No original
   * displacement bytes have been written yet in that case. */
  const double start = BLI_time_now_seconds();
  mesh.runtime->multires_master_writes.before_displacement_write();
  MDisps *dst = static_cast<MDisps *>(
      CustomData_get_layer_for_write(&mesh.corner_data, CD_MDISPS, mesh.corners_num));
  const auto writable = T1533CStorageAudit::state(mesh);
  if (!dst || !writable.valid || !writable.unique || writable.data != layer.data ||
      writable.sharing != layer.sharing || writable.version != layer.version + 1) {
    return refuse("mutable_acquire");
  }
  const auto resolve = [&](int g) -> GridTriple * {
    const auto now = T1533CStorageAudit::state(mesh);
    if (!now.valid || !now.unique || now.data != writable.data ||
        now.sharing != writable.sharing || now.version != writable.version) {
      return nullptr;
    }
    return dst[g].level == ccg.level && dst[g].totdisp == ccg.grid_area ? dst[g].disps : nullptr;
  };
  const auto read_env = [](const char *name) { return BLI_getenv(name); };
  const RecoveryFaultSelection fault = select_recovery_fault(
      read_env, extended && mode == T1534Mode::Verify);
  const bool inject_fatal = fault.fatal;
  const bool inject_rebind = fault.rebind;
  if (fault.requested) {
    std::printf("[T1539_RECOVERY_ARM] requested=1 fatal=%d rebind=%d authority=0\n",
                int(inject_fatal), int(inject_rebind));
    std::fflush(stdout);
  }
  bool installed = false;
  const auto binding_valid = [&]() {
    return ss.subdiv_ccg == &ccg && ccg.subdiv == subdiv &&
           ss.multires_owner.epoch() == owner && ss.multires_owner.view() == view &&
           bke::subdiv::displacement_matches_native_publication(
               subdiv->displacement_evaluator, *subdiv, mesh, mmd);
  };
  /* Capture scalar provenance before publication: never consult an old
   * publication record merely to build recovery evidence after failure. */
  RecoveryEvidenceIdentity recovery_identity{
      object.id.session_uid, mesh.id.session_uid, owner, view, p->window,
      mmd.modifier.persistent_uid, layer.version, writable.version};
  const std::string recovery_dir = recovery_directory(read_env);
  if (!recovery_dir.empty()) {
    multires_recovery_provenance(*p, mmd, recovery_identity);
  }
  const auto result = extended ?
      tx.commit_with_publication(
          resolve,
          [&]() {
            if (subdiv->displacement_evaluator != previous_evaluator || !binding_valid()) {
              return false;
            }
            subdiv->displacement_evaluator = prepared.get();
            installed = true;
            return !inject_rebind && binding_valid();
          },
          [&]() {
            if (installed) {
              if (subdiv->displacement_evaluator != prepared.get()) {
                return false;
              }
              subdiv->displacement_evaluator = previous_evaluator;
              installed = false;
            }
            const bool restored = subdiv->displacement_evaluator == previous_evaluator &&
                                  binding_valid();
            /* Fixture only: synthesize an unverified postcondition AFTER
             * byte restoration and actual evaluator restoration. */
            if (inject_fatal && restored) {
              std::printf("[T1539_RECOVERY_FIXTURE] postcondition_refused=1 authority=0\n");
              std::fflush(stdout);
              return false;
            }
            return restored;
          },
          mode == T1534Mode::Rollback) :
      tx.commit(resolve, mode == T1534Mode::Rollback);
  if (extended && installed) {
    /* On success the active Subdiv owns the prepared evaluator. On a
     * fatal failure do not free an evaluator that may still be attached. */
    if (subdiv->displacement_evaluator == prepared.get()) {
      prepared.release();
    }
    if (result == RegionCommitResult::Committed) {
      bke::subdiv::displacement_free_prepared(previous_evaluator);
      out.evaluator_rebound = true;
    }
  }
  if (extended) {
    std::printf("[T1538_PUBLICATION] result=%d rebound=%d injected=%d restored=%d\n",
                int(result), int(out.evaluator_rebound), int(inject_rebind),
                int(result == RegionCommitResult::RolledBack &&
                    subdiv->displacement_evaluator == previous_evaluator && binding_valid()));
    std::fflush(stdout);
  }
  out.copy_ms = (BLI_time_now_seconds() - start) * 1000.0;
  if (result == RegionCommitResult::Fatal) {
    /* Quarantine BEFORE evidence I/O; no serialization retry in between. */
    multires_recovery_registry.require_recovery(recovery_identity.mesh_uid);
    ss.multires_publication_recovery.require_recovery();
    auto evidence = tx.take_fatal_evidence();
    const uint64_t bytes = evidence.payload_bytes();
    const size_t count = evidence.grids.size();
    const bool retained = multires_recovery_evidence.retain(recovery_identity, std::move(evidence));
    std::printf("[T1539_RECOVERY_EVIDENCE] retained=%d grids=%llu payload_bytes=%llu authority=0\n",
                int(retained), static_cast<unsigned long long>(count),
                static_cast<unsigned long long>(bytes));
    std::fflush(stdout);
    if (retained && !recovery_dir.empty()) {
      bool exported = false;
      try {
        multires_recovery_evidence.inspect([&](const auto &identity, const auto &snapshot) {
          exported = write_recovery_sidecar(std::filesystem::u8path(recovery_dir), identity, snapshot);
        });
      }
      catch (...) {
        /* Evidence failure must not clear quarantine or enable fallback. */
      }
      std::printf("[T1539_RECOVERY_SIDECAR] exported=%d authority=0\n", int(exported));
      std::fflush(stdout);
    }
    out.fatal = true;
    out.reason = "rollback_failed";
    return out;
  }
  if (result == RegionCommitResult::RolledBack) {
    std::printf("[T1535_ROLLBACK] result=RESTORED grids=%lld revision_advanced=1\n",
                static_cast<long long>(grids.size()));
    std::fflush(stdout);
    return refuse(inject_rebind ? "evaluator_rollback" : "injected_rollback");
  }
  if (result != RegionCommitResult::Committed) {
    return refuse("destination_changed");
  }
  out.committed = true;
  out.reason = "verified_coverage";
  ccg.sculpt_region_verified_owner = owner;
  ccg.sculpt_region_verified_view = view;
  std::printf("[T1534_COVERAGE] result=COVERED window=%llu changed_samples=%llu grids=%lld\n",
              static_cast<unsigned long long>(p->window),
              static_cast<unsigned long long>(ccg.sculpt_region_changed_samples),
              static_cast<long long>(grids.size()));
  return out;
}

/* D4.3A: use the same unbound session gate across an entire native
 * boundary. Session lookup still depends on Blender's existing lifetime
 * contract; this is NOT a lifetime pin on the evaluated CCG or PBVH. */
static bke::multires_journal::MutationBatchGate *multires_native_boundary_gate(Object *object)
{
  if (!bke::multires_journal::native_batch_probe_enabled() || !object) {
    return nullptr;
  }
  SculptSession *ss = object->runtime->sculpt_session;
  return ss ? &ss->multires_mutation_probe : nullptr;
}

/* This is a stale-borrow diagnostic, not a check/use lifetime guarantee.
 * Never dereference the borrowed pointer just to validate the witness.
 * The session itself still has to be alive under native caller ownership. */
/* Process-owned registry survives SculptSession/CCG/PBVH replacement. */
bool multires_publication_recovery_required(const Mesh &mesh)
{
  return multires_recovery_registry.required(mesh.id.session_uid);
}

bool multires_publication_recovery_required(const Object &object)
{
  const SculptSession *ss = object.runtime->sculpt_session;
  if (ss && ss->multires_publication_recovery.required()) {
    return true;
  }
  if (object.type != OB_MESH || !object.data) {
    return false;
  }
  const Mesh *mesh = id_cast<const Mesh *>(object.data);
  return multires_publication_recovery_required(*mesh);
}

bool multires_publication_serialization_blocked()
{
  return multires_recovery_registry.serialization_blocked();
}

/* Resolve modifier membership before reporting. */
static bool multires_publication_recovery_admitted(Object *object)
{
  if (!object || !multires_publication_recovery_required(*object)) {
    return true;
  }
  for (ModifierData &md : object->modifiers) {
    if (md.type == eModifierType_Multires) {
      BKE_modifier_set_error(object, &md,
                             "Multires recovery required after failed rollback; publication blocked");
    }
  }
  std::printf("[T1539_RECOVERY] result=REFUSED reason=rollback_quarantine authority=0\n");
  std::fflush(stdout);
  return false;
}

static bool multires_native_ccg_witness_valid(Object *object)
{
  if (!multires_publication_recovery_admitted(object)) {
    return false;
  }
  if (!bke::multires_journal::native_lifetime_probe_enabled() || !object) {
    return true;
  }
  const SculptSession *ss = object->runtime->sculpt_session;
  if (!ss || !ss->subdiv_ccg) {
    return true;
  }
  if (!ss->multires_ccg_view_valid()) {
    bke::multires_journal::native_batch_record("CCG_WITNESS_INVALID", true);
    return false;
  }
  /* Positive observation in the structured stream; not a lifetime pin. */
  bke::multires_journal::native_batch_record("CCG_WITNESS_VALID", false);
  return true;
}

static bool multires_flush_visibility_for_extract_impl(Object &object);

/* Q09D3a: snapshot the actual persisted correction terms under the
 * existing refusal guard. The no-edit reconciliation checks the before
 * witness only; it does not claim that a second stroke is reconciled. */
static bool multires_rc2_prior_correction_preflight(const Mesh &mesh,
                                                   const MultiresModifierData &mmd,
                                                   const SubdivCCG &ccg,
                                                   int &r_layers,
                                                   int &r_axis,
                                                   int &r_low,
                                                   bke::multires_layer_residual::CorrectionState *r_active = nullptr)
{
  namespace storage = bke::multires_layer_residual;
  const int level = mmd.totlvl;
  if (!BLI_thread_is_main() || level < 1 || level > 13 || ccg.level != level ||
      mesh.corners_num <= 0 || mesh.corners_num > 131072 ||
      ccg.grids_num != mesh.corners_num || mmd.sculpt_layers.count() > 16 ||
      !mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num != mesh.corners_num ||
      MEM_allocN_len(mmd.sculpt_corner_ids) < size_t(mesh.corners_num) * sizeof(int))
    return false;
  const int side = (1 << (level - 1)) + 1;
  const int area = side * side;
  if (ccg.grid_size != side || ccg.grid_area != area ||
      ccg.positions.size() != int64_t(ccg.grids_num) * area) return false;
  const auto inventory = bke::multires_layers::inspect_storage(mmd, mesh, true);
  if (inventory.binding != bke::multires_owner::Binding::Matched || inventory.rejected)
    return false;
  std::unordered_map<int, int> corner_grid;
  corner_grid.reserve(mesh.corners_num);
  for (int g = 0; g < mesh.corners_num; ++g) {
    const int id = mmd.sculpt_corner_ids[g];
    if (id <= 0 || !corner_grid.emplace(id, g).second) return false;
  }
  std::vector<int> uids;
  for (const auto &layer : mmd.sculpt_layers) uids.push_back(layer.sculpt_uid);
  if (!storage::inspect_ids(uids, mmd.sculpt_layer_uid_high_water).valid) return false;
  const auto bits = [](const float *v) {
    storage::Bits b{};
    std::memcpy(b.data(), v, sizeof(float) * 3);
    return b;
  };
  int layers = 0, axis = 0, low = 0, axis_owners = 0;
  storage::CorrectionState active_snapshot;
  for (const auto &layer : mmd.sculpt_layers) {
    if (!bke::multires_layers::correction_stage_present(layer)) continue;
    if (layer.sculpt_uid <= 0 || layer.level != level || !layer.disps ||
        layer.grids_num != mesh.corners_num || !std::isfinite(layer.strength) ||
        MEM_allocN_len(layer.disps) < size_t(layer.grids_num) * sizeof(MDisps) ||
        !bke::multires_layers::axis_stage_valid(layer) ||
        !bke::multires_layers::residual_stage_valid(layer))
      return false;
    axis_owners += bke::multires_layers::axis_stage_present(layer);
    if (axis_owners > 1 || low + layer.residual_stage_num > 512) return false;
    storage::CorrectionState prior, checked;
    prior.axis.reserve(layer.axis_stage_num);
    prior.low.reserve(layer.residual_stage_num);
    for (int j = 0; j < layer.axis_stage_num; ++j) {
      const auto &r = layer.axis_stage[j];
      uint32_t tangent;
      std::memcpy(&tangent, &r.tangent_z, sizeof(tangent));
      prior.axis.push_back({layer.sculpt_uid, r.corner_id, level, uint32_t(r.sample),
                            bits(r.high), tangent});
    }
    for (int j = 0; j < layer.residual_stage_num; ++j) {
      const auto &r = layer.residual_stage[j];
      prior.low.push_back({layer.sculpt_uid, r.corner_id, level, uint32_t(r.sample),
                           bits(r.high), bits(r.low)});
    }
    const auto resolve = [&](const auto &record) {
      const auto found = corner_grid.find(record.corner_id);
      if (found == corner_grid.end() || record.sample >= uint32_t(area)) return false;
      const auto &grid = layer.disps[found->second];
      return grid.level == level && grid.totdisp == area && grid.disps &&
             MEM_allocN_len(grid.disps) >= size_t(area) * sizeof(float[3]) &&
             bits(grid.disps[record.sample]) == record.expected_high;
    };
    if (!storage::reconcile_corrections(prior, {}, {}, {}, layer.sculpt_uid, level,
                                       uint32_t(area), resolve, resolve, checked) ||
        checked.axis.size() != prior.axis.size() || checked.low.size() != prior.low.size() ||
        !std::equal(checked.axis.begin(), checked.axis.end(), prior.axis.begin(),
                    storage::same_axis_record) ||
        !std::equal(checked.low.begin(), checked.low.end(), prior.low.begin(), storage::same_record))
      return false;
    ++layers;
    axis += int(checked.axis.size());
    low += int(checked.low.size());
    if (r_active && &layer == bke::multires_layers::active(mmd)) {
      active_snapshot.axis.swap(checked.axis);
      active_snapshot.low.swap(checked.low);
    }
  }
  if (!layers) return false;
  if (r_active) {
    r_active->axis.swap(active_snapshot.axis);
    r_active->low.swap(active_snapshot.low);
  }
  r_layers = layers;
  r_axis = axis;
  r_low = low;
  return true;
}

/* Q09D3b: bounded second-stroke trial on private pages. Reuse the
 * anchored tangent solver against the corrected before surface. Retain
 * old terms with identical High and explicitly revoke stale terms in this
 * trial only. The independent whole-surface oracle can reject either.
 * This is not a general affected-term re-solver or publication permission. */
/* D3e5: compare the non-active stack through a fresh evaluator before
 * and after the candidate. Never mute a descriptor borrowed by an existing
 * evaluator. This qualifies storage/composition isolation, not brush policy. */
static bool multires_rc2_other_layers_match(
    const Mesh &mesh,
    const MultiresModifierData &source,
    const MultiresModifierData &candidate,
    const SubdivCCG &ccg,
    const int active_uid)
{
  using bke::multires_reconstruction_audit::finite_exact;
  if (active_uid<=0 || source.sculpt_layers.count()!=candidate.sculpt_layers.count() ||
      source.sculpt_layers.count()<2 || source.sculpt_layers.count()>16)
    return false;
  /* The helper must not return a view borrowing a dead stack. Instead keep
   * the two full reconstructions strictly local and move only coordinates. */
  const auto positions=[&](const MultiresModifierData &input,Array<float3> &out) {
    MultiresModifierData muted=dna::shallow_copy(input);
    Array<MultiresSculptLayer> stack(input.sculpt_layers.count());
    int index=0, matched=0, corrected_others=0;
    for (const auto &entry:input.sculpt_layers) {
      auto &dst=stack[index++];
      dst=entry;
      if (entry.sculpt_uid==active_uid) {
        ++matched;
        dst.strength=0.0f;
        dst.axis_stage=nullptr;
        dst.axis_stage_num=0;
        dst.residual_stage=nullptr;
        dst.residual_stage_num=0;
      }
      else if (bke::multires_layers::is_effective(entry) &&
               bke::multires_layers::residual_stage_present(entry)) ++corrected_others;
    }
    if (matched!=1 || !corrected_others) return false;
    for (int j=0;j<stack.size();++j) {
      stack[j].prev=j?&stack[j-1]:nullptr;
      stack[j].next=j+1<stack.size()?&stack[j+1]:nullptr;
    }
    muted.sculpt_layers.first=&stack.first();
    muted.sculpt_layers.last=&stack.last();
    auto view=multires_perf06_full_reference(mesh,muted,ccg,nullptr,{},{},{},true);
    if (!view) return false;
    out=std::move(view->positions);
    view.reset();
    return true;
  };
  Array<float3> before,after;
  if (!positions(source,before) || !positions(candidate,after) ||
      before.size()!=ccg.positions.size() || after.size()!=before.size())
    return false;
  uint64_t mismatch=0;
  for (int64_t j=0;j<before.size();++j)
    mismatch+=!finite_exact(before[j],after[j]);
  std::printf("[STABLE01_RC2_OTHER_SURFACE] result=%s samples=%lld mismatch=%llu "
              "master_stores=0 authority=0\n",mismatch?"MISMATCH":"MATCH",
              static_cast<long long>(before.size()),static_cast<unsigned long long>(mismatch));
  return mismatch==0;
}

/* D4B1: sparse owned handoff, deliberately private. Master directory and
 * page addresses are witnesses only; never dereferenced after a lifetime
 * boundary. Detached DNA owner uses Blender allocations for final terms. */
struct RC2OwnedCarryProposal {
  using Grid = float[3];
  struct Page {
    int grid, corner;
    Grid *original, *replacement;
  };
  int uid = 0, level = 0, grids = 0, area = 0;
  float strength = 0.0f;
  const MDisps *original_directory = nullptr;
  std::vector<Page> pages;
  MultiresSculptLayer *terms = nullptr;
  RC2OwnedCarryProposal() = default;
  RC2OwnedCarryProposal(const RC2OwnedCarryProposal &) = delete;
  RC2OwnedCarryProposal &operator=(const RC2OwnedCarryProposal &) = delete;
  ~RC2OwnedCarryProposal()
  {
    if (terms) bke::multires_layers::destroy_detached(*terms);
    for (auto &page : pages) MEM_SAFE_DELETE(page.replacement);
  }
};

static const char *multires_rc2_second_stroke_trial_impl(
    Mesh &mesh,
    const MultiresModifierData &mmd,
    const SubdivCCG &ccg,
    const bke::multires_layer_residual::CorrectionState &prior,
    uint64_t &r_changed, uint64_t &r_pages, uint64_t &r_revoked,
    uint64_t &r_mismatch, uint64_t &r_protected,
    const bool verify_other_layers,
    std::unique_ptr<RC2OwnedCarryProposal> &r_owned)
{
  namespace storage = bke::multires_layer_residual;
  using bke::multires_reconstruction_audit::finite_exact;
  using Grid = float[3];
  const auto *layer = bke::multires_layers::active(mmd);
  const int level = ccg.level, side = ccg.grid_size, area = ccg.grid_area;
  const int64_t n = ccg.positions.size();
  if (!layer || !bke::multires_layers::correction_stage_present(*layer) ||
      !bke::multires_layers::is_effective(*layer) || !std::isfinite(layer->strength) ||
      std::abs(layer->strength) < 1e-6f || layer->sculpt_uid <= 0 ||
      level != mmd.totlvl || level != mmd.sculptlvl || n <= 0 || n > 131072 ||
      ccg.dirty.masks || ccg.dirty.hidden ||
      (mmd.flags & eMultiresModifierFlag_UseSculptBaseMesh) ||
      (!ccg.masks.is_empty() && ccg.masks.size() != n) ||
      (!ccg.grid_hidden.is_empty() && (ccg.grid_hidden.size() != ccg.grids_num ||
                                       ccg.grid_hidden.group_size() != area)))
    return "REFUSED_SCOPE";
  auto before = multires_perf06_full_reference(mesh, mmd, ccg, nullptr, {}, {}, {}, true);
  if (!before) return "REFUSED_REFERENCE";
  std::vector<int64_t> changed;
  for (int64_t slot = 0; slot < n; ++slot) {
    const auto &old = before->positions[slot];
    const auto &target = ccg.positions[slot];
    if (!finite_exact(old, old) || !finite_exact(target, target)) return "REFUSED_NONFINITE";
    if (finite_exact(old, target)) continue;
    const bool hidden = !ccg.grid_hidden.is_empty() &&
                        bool(ccg.grid_hidden[slot / area][slot % area]);
    const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
    if (!bke::multires_seam_solver::writable(true, true, hidden, mask))
      return "REFUSED_PROTECTED";
    changed.push_back(slot);
    if (changed.size() > 128) return "REFUSED_BUDGET";
  }
  r_changed = changed.size();
  if (changed.empty()) return "NO_CHANGE";
  const size_t grid_bytes = size_t(area) * sizeof(Grid);
  Array<MDisps> directory(layer->grids_num);
  std::copy(layer->disps, layer->disps + layer->grids_num, directory.begin());
  Array<Grid *> pages(layer->grids_num, nullptr);
  BLI_SCOPED_DEFER([&]() { for (Grid *page : pages) MEM_SAFE_DELETE(page); });
  {
    MultiresReshapeContext context{};
    if (!multires_reshape_context_create_from_ccg_evaluation(&context, before.get(), &mesh, level))
      return "REFUSED_CONTEXT";
    BLI_SCOPED_DEFER([&]() { multires_reshape_context_free(&context); });
    const float inv_side = 1.0f / float(side - 1);
    const auto to_double = [](const float3 &v) {
      return std::array<double,3>{v.x, v.y, v.z};
    };
    for (const int64_t slot : changed) {
      const int g = int(slot / area), i = int(slot % area);
      const auto &original = layer->disps[g];
      if (original.level != level || original.totdisp != area ||
          (original.disps && MEM_allocN_len(original.disps) < grid_bytes))
        return "REFUSED_LAYOUT";
      if (!pages[g]) {
        if (r_pages >= (16ULL * 1024 * 1024) / grid_bytes) return "REFUSED_BUDGET";
        pages[g] = MEM_new_array_zeroed<Grid>(area, "RC2 second stroke private page");
        if (!pages[g]) return "REFUSED_ALLOCATION";
        if (original.disps) std::memcpy(pages[g], original.disps, grid_bytes);
        directory[g].disps = pages[g];
        ++r_pages;
      }
      const float3 old = original.disps ? float3(original.disps[i]) : float3(0.0f);
      const float3 &p = before->positions[slot], &q = ccg.positions[slot];
      const std::array<double,3> delta{double(q.x)-p.x, double(q.y)-p.y, double(q.z)-p.z};
      const GridCoord coord{g, float(i % side) * inv_side, float(i / side) * inv_side};
      float3 limit;
      float3x3 tangent;
      multires_reshape_evaluate_base_mesh_limit_at_grid(&context, &coord, limit, tangent);
      std::array<float,3> next{};
      if (!bke::multires_layers::anchored_displacement_candidate(
              {old.x,old.y,old.z}, delta, to_double(tangent.x_axis()),
              to_double(tangent.y_axis()), to_double(tangent.z_axis()),
              layer->strength, next, false))
        return "REFUSED_SOLVE";
      copy_v3_v3(pages[g][i], next.data());
    }
  }
  std::unordered_map<int,int> by_corner;
  for (int g = 0; g < layer->grids_num; ++g)
    if (!by_corner.emplace(mmd.sculpt_corner_ids[g], g).second) return "REFUSED_IDENTITY";
  const auto resolve = [&](const auto &record, const MDisps *dirs) {
    const auto it = by_corner.find(record.corner_id);
    if (it == by_corner.end() || record.sample >= uint32_t(area)) return false;
    const auto &grid = dirs[it->second];
    storage::Bits b{};
    if (!grid.disps || grid.level != level || grid.totdisp != area ||
        MEM_allocN_len(grid.disps) < grid_bytes) return false;
    std::memcpy(b.data(), grid.disps[record.sample], sizeof(float) * 3);
    return b == record.expected_high;
  };
  const auto old_high = [&](const auto &r) { return resolve(r, layer->disps); };
  const auto next_high = [&](const auto &r) { return resolve(r, directory.data()); };
  /* Without a qualified regional dependency proof, enumerate EVERY old
   * active-layer key as affected, including keys outside changed output
   * positions. Explicit retention is still subject to the global oracle. */
  std::vector<storage::ResidualKey> affected;
  std::vector<storage::AxisEdit> axis_edits;
  std::vector<storage::ResidualEdit> low_edits;
  for (const auto &r : prior.axis) {
    affected.push_back(storage::axis_key(r));
    if (next_high(r)) axis_edits.push_back({r, r});
    else { axis_edits.push_back({r, std::nullopt}); ++r_revoked; }
  }
  for (const auto &r : prior.low) {
    affected.push_back(storage::record_key(r));
    if (next_high(r)) low_edits.push_back({r, r});
    else { low_edits.push_back({r, std::nullopt}); ++r_revoked; }
  }
  std::sort(affected.begin(), affected.end());
  affected.erase(std::unique(affected.begin(), affected.end()), affected.end());
  storage::CorrectionState candidate;
  if (!storage::reconcile_corrections(prior, affected, axis_edits, low_edits,
          layer->sculpt_uid, level, uint32_t(area), old_high, next_high, candidate))
    return "REFUSED_RECONCILE";
  auto *owner = MEM_new<MultiresSculptLayer>("RC2 second stroke terms");
  if (!owner) return "REFUSED_ALLOCATION";
  BLI_SCOPED_DEFER([&]() { bke::multires_layers::destroy_detached(*owner); });
  owner->sculpt_uid = layer->sculpt_uid;
  owner->level = level;
  Vector<MultiresLayerAxisStage> axis;
  Vector<MultiresLayerResidualStage> low;
  for (const auto &r : candidate.axis) {
    MultiresLayerAxisStage item{};
    item.corner_id = r.corner_id; item.sample = int(r.sample);
    std::memcpy(item.high, r.expected_high.data(), sizeof(item.high));
    std::memcpy(&item.tangent_z, &r.tangent_z, sizeof(item.tangent_z));
    axis.append(item);
  }
  for (const auto &r : candidate.low) {
    MultiresLayerResidualStage item{};
    item.corner_id = r.corner_id; item.sample = int(r.sample);
    std::memcpy(item.high, r.expected_high.data(), sizeof(item.high));
    std::memcpy(item.low, r.low.data(), sizeof(item.low));
    low.append(item);
  }
  if ((!axis.is_empty() && !bke::multires_layers::axis_stage_set_detached(*owner, axis.as_span())) ||
      (!low.is_empty() && !bke::multires_layers::residual_stage_set_detached(*owner, low.as_span())))
    return "REFUSED_TERMS";
  MultiresModifierData shadow = dna::shallow_copy(mmd);
  Array<MultiresSculptLayer> stack(mmd.sculpt_layers.count());
  int index = 0, active_count = 0;
  MultiresSculptLayer *active_shadow = nullptr;
  for (const auto &entry : mmd.sculpt_layers) {
    if (index >= stack.size()) return "REFUSED_STACK";
    auto &dst = stack[index];
    dst = entry;
    dst.prev = index ? &stack[index-1] : nullptr;
    dst.next = index+1 < stack.size() ? &stack[index+1] : nullptr;
    if (&entry == layer) {
      ++active_count;
      active_shadow = &dst;
      dst.disps = directory.data();
      dst.axis_stage = owner->axis_stage; dst.axis_stage_num = owner->axis_stage_num;
      dst.residual_stage = owner->residual_stage; dst.residual_stage_num = owner->residual_stage_num;
    }
    ++index;
  }
  if (index != stack.size() || active_count != 1) return "REFUSED_STACK";
  shadow.sculpt_layers.first = &stack.first();
  shadow.sculpt_layers.last = &stack.last();
  /* All potentially throwing allocations precede ownership transfer.
   * In particular use the actual accepted Axis descriptor (which can
   * differ from the original owner after Axis regeneration). */
  const auto retain = [&]() {
    if (r_owned || !active_shadow || active_shadow->axis_stage_num < 0 ||
        active_shadow->residual_stage_num < 0 ||
        (active_shadow->axis_stage_num && !active_shadow->axis_stage) ||
        (active_shadow->residual_stage_num && !active_shadow->residual_stage))
      return false;
    auto next = std::make_unique<RC2OwnedCarryProposal>();
    next->uid = layer->sculpt_uid;
    next->level = level;
    next->grids = layer->grids_num;
    next->area = area;
    next->strength = layer->strength;
    next->original_directory = layer->disps;
    next->pages.reserve(size_t(r_pages));
    next->terms = MEM_new<MultiresSculptLayer>("RC2 owned carry terms");
    if (!next->terms) return false;
    next->terms->sculpt_uid = next->uid;
    next->terms->level = level;
    if ((active_shadow->axis_stage_num &&
         !bke::multires_layers::axis_stage_set_detached(
             *next->terms, Span<MultiresLayerAxisStage>(active_shadow->axis_stage,
                                                       active_shadow->axis_stage_num))) ||
        (active_shadow->residual_stage_num &&
         !bke::multires_layers::residual_stage_set_detached(
             *next->terms, Span<MultiresLayerResidualStage>(active_shadow->residual_stage,
                                                          active_shadow->residual_stage_num))))
      return false;
    for (int g = 0; g < pages.size(); ++g) {
      if (pages[g]) {
        if (directory[g].disps != pages[g] || pages[g] == layer->disps[g].disps ||
            MEM_allocN_len(pages[g]) < grid_bytes)
          return false;
        next->pages.push_back({g, mmd.sculpt_corner_ids[g], layer->disps[g].disps, nullptr});
      }
    }
    if (next->pages.empty() || next->pages.size() != r_pages) return false;
    for (auto &page : next->pages) {
      page.replacement = pages[page.grid];
      pages[page.grid] = nullptr;
    }
    r_owned = std::move(next);
    return true;
  };
  auto after = multires_perf06_full_reference(mesh, shadow, ccg, nullptr, {}, {}, {}, true);
  if (!after) return "REFUSED_REBUILD";
  for (int64_t slot = 0; slot < n; ++slot) {
    const auto &p = after->positions[slot];
    r_mismatch += !finite_exact(ccg.positions[slot], p);
    const bool hidden = !ccg.grid_hidden.is_empty() &&
                        bool(ccg.grid_hidden[slot / area][slot % area]);
    const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
    r_protected += !bke::multires_seam_solver::writable(true, true, hidden, mask) &&
                   !finite_exact(before->positions[slot], p);
  }
  if (!r_mismatch && !r_protected) {
    if (verify_other_layers &&
        !multires_rc2_other_layers_match(mesh,mmd,shadow,ccg,layer->sculpt_uid))
      return "MULTI_REJECTED_OTHER_SURFACE";
    after.reset();
    if (!retain()) return "REFUSED_OWNED_HANDOFF";
    return "EXACT_PRIVATE";
  }
  if (r_protected || !active_shadow) return "REJECTED_ORACLE";
  /* Q09D3d2/d3: remove only active Low, preserving all other layer
   * contributions and their native accumulation order. */
  after.reset();
  active_shadow->residual_stage = nullptr;
  active_shadow->residual_stage_num = 0;
  MultiresSculptLayer *axis_owner = nullptr;
  BLI_SCOPED_DEFER([&]() {
    if (axis_owner) bke::multires_layers::destroy_detached(*axis_owner);
  });
  auto plain = multires_perf06_full_reference(mesh, shadow, ccg, nullptr, {}, {}, {}, true);
  if (!plain || !plain->subdiv) return "LOW_REFUSED_REFERENCE";
  /* Regenerate stale previous Axis terms only on their certified interior
   * writer, when the native response is strictly planar. Keep surviving
   * terms and test the proposed replacement as one detached stack. */
  auto trial_axis_edits = axis_edits;
  size_t regenerated = 0;
  {
    const auto offsets = bke::subdiv::face_ptex_offset_get(plain->subdiv);
    for (auto &edit : trial_axis_edits) {
      if (!edit.expected || edit.proposed) continue;
      const auto &old = *edit.expected;
      const auto found = by_corner.find(old.corner_id);
      if (found == by_corner.end() || old.sample >= uint32_t(area)) continue;
      const int g = found->second, i = int(old.sample);
      const uint64_t slot = uint64_t(g)*area+i;
      const auto &p = plain->positions[int64_t(slot)];
      const auto &target = ccg.positions[int64_t(slot)];
      const bool hidden = !ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
      const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[int64_t(slot)];
      if (i%side==0 || i%side==side-1 || i/side==0 || i/side==side-1 ||
          !directory[g].disps || !bke::multires_seam_solver::writable(true,true,hidden,mask) ||
          p.x!=target.x || p.y!=target.y || p.z==target.z) continue;
      int ptex;
      float u,v;
      std::array<uint64_t,4> reads{};
      int count=0;
      float3 response;
      if (!multires_perf06_raw_coordinates(ccg,mesh.faces(),offsets,slot,ptex,u,v) ||
          !bke::subdiv::displacement_raw_read_slots_rc2(
              *plain->subdiv,directory.data(),ptex,u,v,reads,count) ||
          count!=1 || reads[0]!=slot ||
          !bke::subdiv::displacement_raw_layer_response_stable01(
              *plain->subdiv,directory.data(),ptex,u,v,g,i,2,response) ||
          response.x!=0.0f || response.y!=0.0f || response.z!=layer->strength) continue;
      float3 limit,du,dv,disp;
      bke::subdiv::eval_limit_point_and_derivatives(plain->subdiv,ptex,u,v,limit,du,dv);
      bke::subdiv::eval_displacement(plain->subdiv,ptex,u,v,du,dv,disp);
      std::array<double,3> other{};
      if (!bke::subdiv::eval_bound_multires_residual_rc2(plain->subdiv,ptex,u,v,other) ||
          other[2]!=0.0 || limit.z!=0.0f || !finite_exact(limit+disp,p)) continue;
      const float correction=(target.z-disp.z)/layer->strength;
      if (!std::isfinite(correction) || correction==0.0f) continue;
      auto term=old;
      std::memcpy(term.expected_high.data(),directory[g].disps[i],sizeof(float)*3);
      std::memcpy(&term.tangent_z,&correction,sizeof(correction));
      edit.proposed=term;
      ++regenerated;
    }
  }
  if (regenerated) {
    storage::CorrectionState axis_trial;
    if (!storage::reconcile_corrections(prior,affected,trial_axis_edits,low_edits,
          layer->sculpt_uid,level,uint32_t(area),old_high,next_high,axis_trial))
      return "AXIS_REFUSED_RECONCILE";
    axis_owner=MEM_new<MultiresSculptLayer>("RC2 second stroke regenerated Axis");
    if (!axis_owner) return "AXIS_REFUSED_ALLOCATION";
    axis_owner->sculpt_uid=layer->sculpt_uid;
    axis_owner->level=level;
    Vector<MultiresLayerAxisStage> terms;
    for (const auto &r:axis_trial.axis) {
      MultiresLayerAxisStage item{};
      item.corner_id=r.corner_id; item.sample=int(r.sample);
      std::memcpy(item.high,r.expected_high.data(),sizeof(item.high));
      std::memcpy(&item.tangent_z,&r.tangent_z,sizeof(item.tangent_z));
      terms.append(item);
    }
    if (!bke::multires_layers::axis_stage_set_detached(*axis_owner,terms.as_span()))
      return "AXIS_REFUSED_TERMS";
    /* Do not mutate a descriptor still borrowed by an evaluator. */
    Array<float3> baseline=std::move(plain->positions);
    plain.reset();
    active_shadow->axis_stage=axis_owner->axis_stage;
    active_shadow->axis_stage_num=axis_owner->axis_stage_num;
    auto trial=multires_perf06_full_reference(mesh,shadow,ccg,nullptr,{},{},{},true);
    uint64_t improved=0, rejected=0;
    if (trial) {
      for (int64_t slot=0;slot<n;++slot) {
        const auto &p=trial->positions[slot], &target=ccg.positions[slot];
        const bool changed=!finite_exact(baseline[slot],p);
        improved+=changed && finite_exact(target,p);
        rejected+=changed && !finite_exact(target,p);
        const bool hidden=!ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[slot/area][slot%area]);
        const float mask=ccg.masks.is_empty()?0.0f:ccg.masks[slot];
        rejected+=changed && !bke::multires_seam_solver::writable(true,true,hidden,mask);
      }
    }
    if (trial && improved && !rejected) {
      plain=std::move(trial);
      axis_edits.swap(trial_axis_edits);
    }
    else {
      trial.reset();
      active_shadow->axis_stage=owner->axis_stage;
      active_shadow->axis_stage_num=owner->axis_stage_num;
      plain=multires_perf06_full_reference(mesh,shadow,ccg,nullptr,{},{},{},true);
      if (!plain || !plain->subdiv) return "AXIS_REFUSED_RESTORE";
    }
    std::printf("[STABLE01_RC2_SECOND_STROKE_AXIS] proposed=%llu improved=%llu "
                "rejected=%llu retained=%d master_stores=0 authority=0\n",
                static_cast<unsigned long long>(regenerated),
                static_cast<unsigned long long>(improved),
                static_cast<unsigned long long>(rejected),int(improved && !rejected));
  }
  const auto offsets = bke::subdiv::face_ptex_offset_get(plain->subdiv);
  /* Q09D3d1: build one bounded native-reader system for the residual
   * outputs and every raw dependency of their canonical seam groups.
   * Raw targets are only proposals: require a stable raw baseline and
   * independently replay the exact native stages before using them.
   * General inverse seam reconstruction is deliberately not inferred. */
  using namespace bke::multires_canonical_seam;
  std::vector<Slot> targets;
  bool seam = false;
  for (int64_t slot = 0; slot < n; ++slot) {
    const auto &p = plain->positions[slot], &target = ccg.positions[slot];
    if (!finite_exact(p,p) || !finite_exact(target,target)) return "LOW_REFUSED_NONFINITE";
    if (finite_exact(p,target)) continue;
    if (targets.size() == 128) return "LOW_REFUSED_BUDGET";
    targets.push_back(Slot(slot));
    const int i = int(slot % area);
    seam |= i % side == 0 || i % side == side-1 || i / side == 0 || i / side == side-1;
  }
  std::vector<Slot> raw_slots = targets;
  Plan plan{uint64_t(n)};
  if (seam) {
    for (Slot slot : targets) if (!plan.target(slot)) return "LOW_REFUSED_DEPENDENCY";
    for (int stage = 5; stage >= 0; --stage) {
      if (!plan.reverse_stage([&](const auto &add) {
            return multires_perf06_enumerate_seam_stage(ccg, mesh.faces(), stage, add);
          })) return "LOW_REFUSED_DEPENDENCY";
    }
    if (!plan.raw_members(raw_slots) || raw_slots.size() > 128)
      return "LOW_REFUSED_BUDGET";
    const auto replay = [&](bool proposed) {
      return plan.replay(
          [&](Slot slot, Position &value) {
            int ptex;
            float u,v;
            if (!multires_perf06_raw_coordinates(ccg, mesh.faces(), offsets, slot,ptex,u,v))
              return false;
            const float3 p = bke::subdiv::eval_final_point(plain->subdiv,ptex,u,v);
            if (!finite_exact(p,plain->positions[int64_t(slot)])) return false;
            const auto &q = proposed ? ccg.positions[int64_t(slot)] : p;
            value = {q.x,q.y,q.z};
            return true;
          },
          [&](const auto &values) {
            /* The raw-target proposal must reproduce both residual outputs
             * and every member's final target in the reverse dependency set. */
            for (Slot slot : raw_slots) {
              const auto &expected = proposed ? ccg.positions[int64_t(slot)] :
                                                plain->positions[int64_t(slot)];
              if (!finite_exact(expected,values.at(slot))) return false;
            }
            return true;
          });
    };
    if (!replay(false) || !replay(true)) return "LOW_REFUSED_SEAM_TARGET";
  }
  struct RawEquation {
    int ptex;
    float u,v;
    Slot slot;
    float3 limit, displacement;
    std::array<double,3> other_low{};
    std::array<uint64_t,4> reads{};
    int count = 0;
  };
  std::vector<RawEquation> equations;
  std::vector<Slot> writers;
  const auto writable_slot = [&](Slot slot) {
    if (slot >= uint64_t(n)) return false;
    const int g = int(slot / area), i = int(slot % area);
    const bool hidden = !ccg.grid_hidden.is_empty() && bool(ccg.grid_hidden[g][i]);
    const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[int64_t(slot)];
    const auto &grid = directory[g];
    return bke::multires_seam_solver::writable(true,true,hidden,mask) &&
           grid.disps && grid.level == level && grid.totdisp == area &&
           MEM_allocN_len(grid.disps) >= grid_bytes;
  };
  for (Slot slot : raw_slots) {
    RawEquation eq{};
    eq.slot = slot;
    if (!multires_perf06_raw_coordinates(ccg,mesh.faces(),offsets,slot,eq.ptex,eq.u,eq.v) ||
        !bke::subdiv::displacement_raw_read_slots_rc2(
            *plain->subdiv,directory.data(),eq.ptex,eq.u,eq.v,eq.reads,eq.count) ||
        eq.count <= 0 || eq.count > int(eq.reads.size()))
      return "LOW_REFUSED_DEPENDENCY";
    if (!seam && (eq.count != 1 || eq.reads[0] != slot))
      return "LOW_REFUSED_DEPENDENCY";
    float3 du,dv;
    bke::subdiv::eval_limit_point_and_derivatives(
        plain->subdiv,eq.ptex,eq.u,eq.v,eq.limit,du,dv);
    bke::subdiv::eval_displacement(
        plain->subdiv,eq.ptex,eq.u,eq.v,du,dv,eq.displacement);
    if (!bke::subdiv::eval_bound_multires_residual_rc2(
            plain->subdiv,eq.ptex,eq.u,eq.v,eq.other_low))
      return "LOW_REFUSED_OTHER_LAYER";
    float3 raw=eq.limit+eq.displacement;
    for (int a=0;a<3;++a) {
      if (eq.other_low[a]!=0.0)
        raw[a]=float((double(eq.limit[a])+double(eq.displacement[a]))+eq.other_low[a]);
    }
    if (!finite_exact(raw,plain->positions[int64_t(slot)]))
      return "LOW_REFUSED_RAW_BASELINE";
    for (int j = 0; j < eq.count; ++j) {
      if (!writable_slot(eq.reads[j])) return "LOW_REFUSED_WRITER";
      writers.push_back(eq.reads[j]);
    }
    equations.push_back(eq);
  }
  const size_t reader_visits=writers.size();
  std::sort(writers.begin(),writers.end());
  writers.erase(std::unique(writers.begin(),writers.end()),writers.end());
  if (writers.size() > 128) return "LOW_REFUSED_BUDGET";
  std::printf("[STABLE01_RC2_SECOND_STROKE_LOW_READERS] seam=%d equations=%llu "
              "visits=%llu unique=%llu shared=%llu master_stores=0 authority=0\n",int(seam),
              static_cast<unsigned long long>(equations.size()),
              static_cast<unsigned long long>(reader_visits),
              static_cast<unsigned long long>(writers.size()),
              static_cast<unsigned long long>(reader_visits-writers.size()));
  std::vector<storage::Record> solved;
  if (!equations.empty()) {
    std::vector<std::vector<double>> matrix(
        equations.size()*3,std::vector<double>(writers.size()*3,0.0));
    std::vector<double> rhs(equations.size()*3,0.0);
    for (size_t j=0; j<equations.size(); ++j) {
      const auto &eq=equations[j];
      const auto &target=ccg.positions[int64_t(eq.slot)];
      const auto &p=plain->positions[int64_t(eq.slot)];
      for (int a=0;a<3;++a)
        rhs[j*3+a] = target[a]==p[a] ? 0.0 :
            double(target[a])-((double(eq.limit[a])+double(eq.displacement[a]))+eq.other_low[a]);
      for (int k=0;k<eq.count;++k) {
        const Slot writer=eq.reads[k];
        /* Ambiguous multiplicity is not covered by this proposal system. */
        if (std::find(eq.reads.begin(),eq.reads.begin()+k,writer)!=eq.reads.begin()+k)
          return "LOW_REFUSED_DUPLICATE_READER";
        const size_t col=size_t(std::lower_bound(writers.begin(),writers.end(),writer)-writers.begin());
        const int g=int(writer/area), i=int(writer%area);
        for (int a=0;a<3;++a) {
          float3 response;
          if (!bke::subdiv::displacement_raw_layer_response_stable01(
                  *plain->subdiv,directory.data(),eq.ptex,eq.u,eq.v,g,i,a,response))
            return "LOW_REFUSED_DEPENDENCY";
          for (int row=0;row<3;++row) matrix[j*3+row][col*3+a]=double(response[row]);
        }
      }
    }
    std::vector<float> values;
    if (!bke::multires_corrections::solve_tangent_low(matrix,rhs,values) ||
        values.size()!=writers.size()*3) return "LOW_REFUSED_SOLVE";
    for (size_t j=0;j<writers.size();++j) {
      const float *low=values.data()+j*3;
      if (low[0]==0.0f && low[1]==0.0f && low[2]==0.0f) continue;
      const int g=int(writers[j]/area), i=int(writers[j]%area);
      storage::Record term{layer->sculpt_uid,mmd.sculpt_corner_ids[g],level,uint32_t(i)};
      std::memcpy(term.expected_high.data(),directory[g].disps[i],sizeof(float)*3);
      std::memcpy(term.low.data(),low,sizeof(float)*3);
      solved.push_back(term);
    }
  }
  std::printf("[STABLE01_RC2_SECOND_STROKE_LOW_SYSTEM] seam=%d targets=%llu raw=%llu writers=%llu "
              "terms=%llu master_stores=0 authority=0\n",int(seam),
              static_cast<unsigned long long>(targets.size()),
              static_cast<unsigned long long>(raw_slots.size()),
              static_cast<unsigned long long>(writers.size()),
              static_cast<unsigned long long>(solved.size()));
  plain.reset();
  std::sort(solved.begin(), solved.end(), storage::key_less);
  /* Reconcile against the original persisted state, not the first trial's
   * provisional records. Every original Low key has an explicit edit;
   * every new key requires its actual High bits. No implicit carry. */
  std::vector<storage::ResidualKey> low_keys;
  for (const auto &r : prior.low) low_keys.push_back(storage::record_key(r));
  for (const auto &r : solved) low_keys.push_back(storage::record_key(r));
  std::sort(low_keys.begin(), low_keys.end());
  low_keys.erase(std::unique(low_keys.begin(), low_keys.end()), low_keys.end());
  std::vector<storage::ResidualEdit> replacement;
  for (const auto &key : low_keys) {
    const auto find = [&](const auto &rows) -> std::optional<storage::Record> {
      const auto it = std::lower_bound(rows.begin(), rows.end(), key,
          [](const storage::Record &r, const storage::ResidualKey &k) {
            return storage::record_key(r) < k;
          });
      if (it != rows.end() && storage::record_key(*it) == key) return *it;
      return std::nullopt;
    };
    replacement.push_back({find(prior.low), find(solved)});
  }
  affected.insert(affected.end(), low_keys.begin(), low_keys.end());
  std::sort(affected.begin(), affected.end());
  affected.erase(std::unique(affected.begin(), affected.end()), affected.end());
  storage::CorrectionState corrected;
  if (!storage::reconcile_corrections(prior, affected, axis_edits, replacement,
          layer->sculpt_uid, level, uint32_t(area), old_high, next_high, corrected))
    return "LOW_REFUSED_RECONCILE";
  auto *low_owner = MEM_new<MultiresSculptLayer>("RC2 second stroke solved low");
  if (!low_owner) return "LOW_REFUSED_ALLOCATION";
  BLI_SCOPED_DEFER([&]() { bke::multires_layers::destroy_detached(*low_owner); });
  low_owner->sculpt_uid = layer->sculpt_uid;
  low_owner->level = level;
  Vector<MultiresLayerResidualStage> corrected_low;
  for (const auto &r : corrected.low) {
    MultiresLayerResidualStage item{};
    item.corner_id = r.corner_id; item.sample = int(r.sample);
    std::memcpy(item.high, r.expected_high.data(), sizeof(item.high));
    std::memcpy(item.low, r.low.data(), sizeof(item.low));
    corrected_low.append(item);
  }
  if (!corrected_low.is_empty() &&
      !bke::multires_layers::residual_stage_set_detached(*low_owner, corrected_low.as_span()))
    return "LOW_REFUSED_TERMS";
  active_shadow->residual_stage = low_owner->residual_stage;
  active_shadow->residual_stage_num = low_owner->residual_stage_num;
  auto final_view = multires_perf06_full_reference(mesh, shadow, ccg, nullptr, {}, {}, {}, true);
  if (!final_view) return "LOW_REFUSED_REBUILD";
  uint64_t final_mismatch = 0, final_protected = 0;
  for (int64_t slot = 0; slot < n; ++slot) {
    const auto &p = final_view->positions[slot];
    final_mismatch += !finite_exact(ccg.positions[slot], p);
    const bool hidden = !ccg.grid_hidden.is_empty() &&
                        bool(ccg.grid_hidden[slot / area][slot % area]);
    const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[slot];
    final_protected += !bke::multires_seam_solver::writable(true, true, hidden, mask) &&
                       !finite_exact(before->positions[slot], p);
  }
  std::printf("[STABLE01_RC2_SECOND_STROKE_LOW] terms=%llu before_mismatch=%llu "
              "after_mismatch=%llu protected_mismatch=%llu master_stores=0 authority=0\n",
              static_cast<unsigned long long>(corrected.low.size()),
              static_cast<unsigned long long>(r_mismatch),
              static_cast<unsigned long long>(final_mismatch),
              static_cast<unsigned long long>(final_protected));
  r_mismatch = final_mismatch;
  r_protected = final_protected;
  if (final_mismatch || final_protected) return "LOW_REJECTED_ORACLE";
  if (verify_other_layers &&
      !multires_rc2_other_layers_match(mesh,mmd,shadow,ccg,layer->sculpt_uid))
    return "MULTI_REJECTED_OTHER_SURFACE";
  final_view.reset();
  if (!retain()) return "LOW_REFUSED_OWNED_HANDOFF";
  return "EXACT_PRIVATE_LOW";
}

/* Rebuild after the producer and every private descriptor/evaluator
 * have left scope. This is a private lifetime test, not a live reader
 * lease or publication ticket. Detached multilayer stays detached. */
static bool multires_rc2_owned_carry_verify(
    Mesh &mesh,
    const MultiresModifierData &mmd,
    const SubdivCCG &ccg,
    RC2OwnedCarryProposal &proposal)
{
  using bke::multires_reconstruction_audit::finite_exact;
  const auto *layer = bke::multires_layers::active(mmd);
  if (!layer || layer->sculpt_uid != proposal.uid ||
      !layer->disps || layer->disps != proposal.original_directory ||
      proposal.grids <= 0 || proposal.grids != mesh.corners_num ||
      MEM_allocN_len(layer->disps) < size_t(proposal.grids) * sizeof(MDisps) ||
      layer->grids_num != proposal.grids || ccg.grids_num != proposal.grids ||
      ccg.level != proposal.level || ccg.grid_area != proposal.area ||
      mmd.totlvl != proposal.level || !mmd.sculpt_corner_ids ||
      mmd.sculpt_corner_ids_num != proposal.grids ||
      MEM_allocN_len(mmd.sculpt_corner_ids) < size_t(proposal.grids) * sizeof(int) ||
      !bke::multires_layers::is_effective(*layer) ||
      std::memcmp(&layer->strength, &proposal.strength, sizeof(float)) != 0 ||
      proposal.pages.empty() || proposal.area <= 0 || !proposal.terms ||
      proposal.terms->sculpt_uid != proposal.uid || proposal.terms->level != proposal.level ||
      proposal.terms->axis_stage_num < 0 || proposal.terms->residual_stage_num < 0 ||
      (proposal.terms->axis_stage_num && !bke::multires_layers::axis_stage_valid(*proposal.terms)) ||
      (proposal.terms->residual_stage_num &&
       !bke::multires_layers::residual_stage_valid(*proposal.terms)))
    return false;
  const size_t bytes = size_t(proposal.area) * sizeof(RC2OwnedCarryProposal::Grid);
  Array<MDisps> directory(proposal.grids);
  std::copy(layer->disps, layer->disps + proposal.grids, directory.begin());
  std::unordered_map<int,int> by_corner;
  for (int g = 0; g < proposal.grids; ++g)
    if (mmd.sculpt_corner_ids[g] <= 0 ||
        !by_corner.emplace(mmd.sculpt_corner_ids[g],g).second) return false;
  int previous_grid = -1;
  for (const auto &page : proposal.pages) {
    if (page.grid <= previous_grid || page.grid >= proposal.grids ||
        mmd.sculpt_corner_ids[page.grid] != page.corner ||
        !page.replacement || page.replacement == page.original ||
        directory[page.grid].disps != page.original ||
        directory[page.grid].level != proposal.level ||
        directory[page.grid].totdisp != proposal.area ||
        MEM_allocN_len(page.replacement) < bytes)
      return false;
    previous_grid = page.grid;
    directory[page.grid].disps = page.replacement;
  }
  const auto terms_valid = [&](const auto &terms) {
    for (const auto &term : terms) {
      const auto it = by_corner.find(term.corner_id);
      if (it == by_corner.end() || term.sample < 0 || term.sample >= proposal.area)
        return false;
      const auto &grid = directory[it->second];
      if (!grid.disps || grid.level != proposal.level || grid.totdisp != proposal.area ||
          MEM_allocN_len(grid.disps) < bytes ||
          std::memcmp(grid.disps[term.sample], term.high, sizeof(term.high)) != 0)
        return false;
    }
    return true;
  };
  if ((proposal.terms->axis_stage_num &&
       !terms_valid(Span<MultiresLayerAxisStage>(proposal.terms->axis_stage,
                                                proposal.terms->axis_stage_num))) ||
      (proposal.terms->residual_stage_num &&
       !terms_valid(Span<MultiresLayerResidualStage>(proposal.terms->residual_stage,
                                                    proposal.terms->residual_stage_num))))
    return false;
  MultiresModifierData shadow = dna::shallow_copy(mmd);
  Array<MultiresSculptLayer> stack(mmd.sculpt_layers.count());
  int index = 0, active_count = 0;
  for (const auto &entry : mmd.sculpt_layers) {
    if (index >= stack.size()) return false;
    auto &dst = stack[index];
    dst = entry;
    dst.prev = index ? &stack[index-1] : nullptr;
    dst.next = index+1 < stack.size() ? &stack[index+1] : nullptr;
    if (&entry == layer) {
      ++active_count;
      dst.disps = directory.data();
      dst.axis_stage = proposal.terms->axis_stage;
      dst.axis_stage_num = proposal.terms->axis_stage_num;
      dst.residual_stage = proposal.terms->residual_stage;
      dst.residual_stage_num = proposal.terms->residual_stage_num;
    }
    ++index;
  }
  if (index != stack.size() || active_count != 1) return false;
  shadow.sculpt_layers.first = &stack.first();
  shadow.sculpt_layers.last = &stack.last();
  /* D4D4b: prepare a second descriptor stack with distinct directories
   * and the SAME immutable payload allocations. Declare it before the
   * views so both evaluator generations are retired before its storage. */
  MultiresModifierData target_mmd=dna::shallow_copy(shadow);
  Array<MultiresSculptLayer> target_stack(stack.size());
  std::vector<Array<MDisps>> target_dirs;
  target_dirs.reserve(size_t(stack.size()));
  int target_active=-1, directory_count=0;
  bke::multires_transaction::Plan descriptors(32ULL*1024*1024);
  if (!descriptors.reserve(size_t(stack.size()),sizeof(MultiresSculptLayer)))
    return false;
  for (int j=0;j<stack.size();++j) {
    if (stack[j].disps &&
        (stack[j].grids_num!=mesh.corners_num ||
         !descriptors.reserve(size_t(stack[j].grids_num),sizeof(MDisps)))) return false;
  }
  if (!descriptors.seal(true)) return false;
  for (int j=0;j<stack.size();++j) {
    auto &dst=target_stack[j];
    dst=stack[j];
    dst.prev=j ? &target_stack[j-1] : nullptr;
    dst.next=j+1<stack.size() ? &target_stack[j+1] : nullptr;
    target_dirs.emplace_back();
    if (dst.disps) {
      auto &d=target_dirs.back();
      d.reinitialize(dst.grids_num);
      std::copy(dst.disps,dst.disps+dst.grids_num,d.begin());
      if (d.data()==dst.disps) return false;
      dst.disps=d.data();
      ++directory_count;
    }
    if (stack[j].disps==directory.data()) target_active=j;
  }
  if (target_active<0 || !directory_count) return false;
  target_mmd.sculpt_layers.first=&target_stack.first();
  target_mmd.sculpt_layers.last=&target_stack.last();

  /* D4D3a: two genuinely independent evaluator generations. The old
   * reader keeps the unchanged original descriptors; the next reader
   * borrows the private proposal descriptors. Never mutate either while
   * it is in use. Re-evaluate raw points, not cached CCG coordinates. */
  auto previous_reader = multires_perf06_full_reference(mesh,mmd,ccg,nullptr,{},{},{},true);
  if (!previous_reader || !previous_reader->subdiv || previous_reader->positions.size()!=ccg.positions.size())
    return false;
  struct ReaderSample {
    uint64_t slot;
    float3 before, next;
  };
  std::vector<ReaderSample> reads;
  const auto raw = [&](const SubdivCCG &reader,uint64_t slot,float3 &out) {
    if (!reader.subdiv) return false;
    int ptex;
    float u,v;
    if (!multires_perf06_raw_coordinates(
            reader,mesh.faces(),bke::subdiv::face_ptex_offset_get(reader.subdiv),
            slot,ptex,u,v)) return false;
    out=bke::subdiv::eval_final_point(reader.subdiv,ptex,u,v);
    return finite_exact(out,out);
  };
  for (int64_t slot=0;slot<ccg.positions.size();++slot) {
    if (finite_exact(previous_reader->positions[slot],ccg.positions[slot])) continue;
    if (reads.size()>=128) return false;
    ReaderSample sample{};
    sample.slot=uint64_t(slot);
    if (!raw(*previous_reader,sample.slot,sample.before)) return false;
    reads.push_back(sample);
  }
  if (reads.empty()) return false;
  auto view = multires_perf06_full_reference(mesh, shadow, ccg, nullptr, {}, {}, {}, true);
  if (!view || !view->subdiv || view->subdiv==previous_reader->subdiv ||
      !view->subdiv->displacement_evaluator ||
      view->subdiv->displacement_evaluator==previous_reader->subdiv->displacement_evaluator ||
      view->positions.size() != ccg.positions.size()) return false;
  for (int64_t slot = 0; slot < ccg.positions.size(); ++slot)
    if (!finite_exact(view->positions[slot], ccg.positions[slot])) return false;
  for (auto &sample:reads) {
    float3 old;
    if (!raw(*previous_reader,sample.slot,old) || !finite_exact(old,sample.before) ||
        !raw(*view,sample.slot,sample.next)) return false;
  }
  /* Destroy the old independent reader before evaluating the new reader
   * again. The original owner is not retired by this diagnostic. */
  previous_reader.reset();
  for (const auto &sample:reads) {
    float3 next;
    if (!raw(*view,sample.slot,next) || !finite_exact(next,sample.next)) return false;
  }
  std::printf("[STABLE01_RC2_READER_GENERATIONS] result=MATCH readers=2 "
              "raw_samples=%llu old_stable=1 next_after_retire=1 master_stores=0 authority=0\n",
              static_cast<unsigned long long>(reads.size()));

  /* Negative controls alter only the prospective descriptors. The current
   * prepared evaluator must remain readable after every refused retarget. */
  using bke::subdiv::displacement_retarget_staged_corrections;
  auto &next_layer=target_stack[target_active];
  const float strength=next_layer.strength;
  next_layer.strength=-strength;
  const bool recipe_refused=!displacement_retarget_staged_corrections(
      *view->subdiv,mesh,shadow,target_mmd);
  next_layer.strength=strength;
  if (!recipe_refused) return false;
  const auto &changed_page=proposal.pages.front();
  auto &slot=next_layer.disps[changed_page.grid].disps;
  auto *replacement=slot;
  slot=changed_page.original;
  const bool page_refused=!displacement_retarget_staged_corrections(
      *view->subdiv,mesh,shadow,target_mmd);
  slot=replacement;
  if (!page_refused) return false;
  /* Shared detached metadata can change without altering either directory.
   * Check against the values already bound in the evaluator, not merely
   * equality of the two prospective descriptor stacks. */
  float *term=nullptr;
  if (proposal.terms->axis_stage_num)
    term=&proposal.terms->axis_stage[0].tangent_z;
  else if (proposal.terms->residual_stage_num) {
    auto &low=proposal.terms->residual_stage[0];
    for (int a=0;a<3;++a) if (low.low[a]!=0.0f) {term=&low.low[a];break;}
  }
  if (!term) return false; /* This fixture must exercise a bound term. */
  const float saved_term=*term;
  *term=-saved_term;
  const bool term_refused=!displacement_retarget_staged_corrections(
      *view->subdiv,mesh,shadow,target_mmd);
  *term=saved_term;
  if (!term_refused) return false;
  for (const auto &sample:reads) {
    float3 next;
    if (!raw(*view,sample.slot,next) || !finite_exact(next,sample.next)) return false;
  }
  if (!displacement_retarget_staged_corrections(*view->subdiv,mesh,shadow,target_mmd) ||
      displacement_retarget_staged_corrections(*view->subdiv,mesh,shadow,target_mmd))
    return false;

  /* Retire the producer descriptor arrays for real. Payload pages remain
   * owned by the proposal/original master; no scratch descriptor address
   * may still be read. Then rebuild all canonical samples and normals
   * with the RETARGETED evaluator, rather than a fresh independent one. */
  shadow.sculpt_layers.first=shadow.sculpt_layers.last=nullptr;
  stack.reinitialize(0);
  directory.reinitialize(0);
  for (const auto &sample:reads) {
    float3 next;
    if (!raw(*view,sample.slot,next) || !finite_exact(next,sample.next)) return false;
  }
  if (view->owned_l0_evaluation_cage || view->normals.size()!=ccg.positions.size())
    return false;
  Array<float3> expected_normals=std::move(view->normals);
  auto *prepared_subdiv=view->subdiv;
  view->subdiv=nullptr;
  view.reset();
  const SubdivToCCGSettings settings{2*ccg.grid_size-1,true,false};
  auto rebound=BKE_subdiv_to_ccg(*prepared_subdiv,settings,mesh,nullptr,false);
  if (!rebound || rebound->positions.size()!=ccg.positions.size() ||
      rebound->normals.size()!=expected_normals.size() ||
      rebound->grid_to_face_map.size()!=ccg.grid_to_face_map.size() ||
      rebound->faces.size()!=ccg.faces.size()) return false;
  for (int f:ccg.faces.index_range())
    if (rebound->faces[f].start()!=ccg.faces[f].start() ||
        rebound->faces[f].size()!=ccg.faces[f].size()) return false;
  for (int g:ccg.grid_to_face_map.index_range())
    if (rebound->grid_to_face_map[g]!=ccg.grid_to_face_map[g]) return false;
  for (int64_t j=0;j<ccg.positions.size();++j)
    if (!finite_exact(rebound->positions[j],ccg.positions[j]) ||
        !finite_exact(rebound->normals[j],expected_normals[j])) return false;
  std::printf("[STABLE01_RC2_READER_RETARGET] result=MATCH directories=%d "
              "samples=%llu raw_samples=%llu recipe_refused=1 page_refused=1 "
              "term_refused=1 stale_refused=1 source_retired=1 master_stores=0 authority=0\n",
              directory_count,static_cast<unsigned long long>(rebound->positions.size()),
              static_cast<unsigned long long>(reads.size()));
  return true;
}

/* D4D1: private exchange rehearsal, reusing the Q07 sparse ownership
 * primitive. Never attach a scratch descriptor to an existing Subdiv.
 * Destroy each reconstructed view before changing any descriptor. The
 * original master and its readers remain untouched throughout. */
static bool multires_rc2_private_exchange_trial(
    Mesh &mesh,
    const MultiresModifierData &mmd,
    const SubdivCCG &ccg,
    const RC2OwnedCarryProposal &proposal)
{
  using namespace bke::multires_transaction;
  using bke::multires_reconstruction_audit::finite_exact;
  using Grid = RC2OwnedCarryProposal::Grid;
  struct PageRelease { void operator()(Grid *p) const noexcept { MEM_delete(p); } };
  struct AxisRelease {
    void operator()(MultiresLayerAxisStage *p) const noexcept { MEM_delete(p); }
  };
  struct LowRelease {
    void operator()(MultiresLayerResidualStage *p) const noexcept { MEM_delete(p); }
  };
  using PageSwap = SparseOwnedExchange<Grid, PageRelease>;
  using AxisSwap = SparseOwnedExchange<MultiresLayerAxisStage, AxisRelease>;
  using LowSwap = SparseOwnedExchange<MultiresLayerResidualStage, LowRelease>;
  const auto *layer = bke::multires_layers::active(mmd);
  if (!layer || !proposal.terms || proposal.pages.empty() || proposal.area <= 0 ||
      !layer->disps || layer->grids_num != proposal.grids ||
      !bke::multires_layers::axis_stage_valid(*layer) ||
      !bke::multires_layers::residual_stage_valid(*layer))
    return false;
  constexpr size_t budget = 32ULL * 1024 * 1024;
  const size_t page_bytes = size_t(proposal.area)*sizeof(Grid);
  Plan allocation(budget);
  if (!allocation.reserve(size_t(proposal.grids),sizeof(MDisps)) ||
      !allocation.reserve(size_t(proposal.grids),sizeof(MDisps)) ||
      !allocation.reserve(size_t(mmd.sculpt_layers.count()),sizeof(MultiresSculptLayer)) ||
      !allocation.reserve(size_t(mmd.sculpt_layers.count()),sizeof(MultiresSculptLayer)) ||
      !allocation.reserve(proposal.pages.size(),page_bytes) ||
      !allocation.reserve(proposal.pages.size(),page_bytes) ||
      !allocation.reserve(size_t(layer->axis_stage_num),sizeof(MultiresLayerAxisStage)) ||
      !allocation.reserve(size_t(proposal.terms->axis_stage_num),sizeof(MultiresLayerAxisStage)) ||
      !allocation.reserve(size_t(layer->residual_stage_num),sizeof(MultiresLayerResidualStage)) ||
      !allocation.reserve(size_t(proposal.terms->residual_stage_num),sizeof(MultiresLayerResidualStage)) ||
      !allocation.seal(true))
    return false;
  auto original = multires_perf06_full_reference(mesh,mmd,ccg,nullptr,{},{},{},true);
  if (!original || original->positions.size()!=ccg.positions.size()) return false;
  Array<float3> original_positions = std::move(original->positions);
  original.reset();

  Array<MDisps> directory(proposal.grids);
  std::copy(layer->disps,layer->disps+proposal.grids,directory.begin());
  for (const auto &p : proposal.pages) directory[p.grid].disps = nullptr;
  MultiresModifierData shadow = dna::shallow_copy(mmd);
  Array<MultiresSculptLayer> stack(mmd.sculpt_layers.count());
  MultiresSculptLayer *active = nullptr;
  int i=0;
  for (const auto &entry : mmd.sculpt_layers) {
    if (i>=stack.size()) return false;
    auto &dst=stack[i];
    dst=entry;
    dst.prev=i ? &stack[i-1] : nullptr;
    dst.next=i+1<stack.size() ? &stack[i+1] : nullptr;
    if (&entry==layer) active=&dst;
    ++i;
  }
  if (!active || i!=stack.size()) return false;
  shadow.sculpt_layers.first=&stack.first();
  shadow.sculpt_layers.last=&stack.last();
  active->disps=directory.data();
  active->axis_stage=nullptr;
  active->residual_stage=nullptr;
  active->axis_stage_num=layer->axis_stage_num;
  active->residual_stage_num=layer->residual_stage_num;
  BLI_SCOPED_DEFER([&]() {
    for (const auto &p : proposal.pages) MEM_SAFE_DELETE(directory[p.grid].disps);
    MEM_SAFE_DELETE(active->axis_stage);
    MEM_SAFE_DELETE(active->residual_stage);
  });
  PageSwap pages;
  AxisSwap axis;
  LowSwap low;
  for (const auto &p : proposal.pages) {
    if (p.original) {
      if (MEM_allocN_len(p.original)<page_bytes) return false;
      auto *copy=MEM_new_array<Grid>(proposal.area,"RC2 D4 private old High");
      if (!copy) return false;
      std::memcpy(copy,p.original,page_bytes);
      directory[p.grid].disps=copy;
    }
    PageSwap::Pointer next(MEM_new_array<Grid>(proposal.area,"RC2 D4 private next High"));
    if (!next) return false;
    std::memcpy(next.get(),p.replacement,page_bytes);
    if (!pages.add(uint64_t(p.corner),directory[p.grid].disps,next)) return false;
  }
  const auto copy_terms = [](const auto *src, const int count, const char *name) {
    using T = std::remove_const_t<std::remove_pointer_t<decltype(src)>>;
    if (!count) return static_cast<T *>(nullptr);
    auto *dst=MEM_new_array<T>(count,name);
    if (dst) std::memcpy(dst,src,size_t(count)*sizeof(T));
    return dst;
  };
  active->axis_stage=copy_terms(layer->axis_stage,layer->axis_stage_num,"RC2 D4 private old Axis");
  active->residual_stage=copy_terms(layer->residual_stage,layer->residual_stage_num,
                                    "RC2 D4 private old Low");
  int next_axis_count=proposal.terms->axis_stage_num;
  int next_low_count=proposal.terms->residual_stage_num;
  AxisSwap::Pointer next_axis(copy_terms(proposal.terms->axis_stage,next_axis_count,
                                         "RC2 D4 private next Axis"));
  LowSwap::Pointer next_low(copy_terms(proposal.terms->residual_stage,next_low_count,
                                      "RC2 D4 private next Low"));
  if ((active->axis_stage_num && !active->axis_stage) ||
      (active->residual_stage_num && !active->residual_stage) ||
      (next_axis_count && !next_axis) || (next_low_count && !next_low))
    return false;
  const bool axis_used=active->axis_stage || next_axis;
  const bool low_used=active->residual_stage || next_low;
  if (!pages.seal() ||
      (axis_used && (!axis.add(active->axis_stage,next_axis) || !axis.seal())) ||
      (low_used && (!low.add(active->residual_stage,next_low) || !low.seal())))
    return false;
  using namespace bke::multires_changes;
  Revisions revisions;
  constexpr auto writes=bit(Channel::Positions);
  const auto ready=[&]() {
    return pages.ready() && (!axis_used || axis.ready()) && (!low_used || low.ready());
  };
  const auto exchange=[&](uint64_t ticket) {
    ChannelPlan plan(budget,1,revisions,writes,writes);
    return plan.reserve(Channel::Positions,pages.size(),page_bytes) &&
           plan.reserve(Channel::Positions,size_t(next_axis_count),sizeof(MultiresLayerAxisStage)) &&
           plan.reserve(Channel::Positions,size_t(next_low_count),sizeof(MultiresLayerResidualStage)) &&
           plan.prepared(Channel::Positions,ready()) && plan.seal(ticket,revisions,true) &&
           plan.publish(ticket,revisions,[&]() noexcept {
             pages.exchange_unchecked();
             if (axis_used) axis.exchange_unchecked();
             if (low_used) low.exchange_unchecked();
             std::swap(active->axis_stage_num,next_axis_count);
             std::swap(active->residual_stage_num,next_low_count);
           });
  };
  const auto exact_payload=[&](bool forward) {
    for (const auto &p : proposal.pages) {
      const auto *installed=directory[p.grid].disps;
      const auto *expected=forward ? p.replacement : p.original;
      if (bool(installed)!=bool(expected) ||
          (installed && (installed==expected ||
                         MEM_allocN_len(installed)<page_bytes ||
                         std::memcmp(installed,expected,page_bytes)!=0))) return false;
    }
    const auto *expected=forward ? proposal.terms : layer;
    const auto same_terms=[](const auto *a,int na,const auto *b,int nb) {
      if (na!=nb || na<0 || bool(a)!=bool(b)) return false;
      return na==0 ? !a : a && a!=b &&
          MEM_allocN_len(a)>=size_t(na)*sizeof(*a) &&
          std::memcmp(a,b,size_t(na)*sizeof(*a))==0;
    };
    return same_terms(active->axis_stage,active->axis_stage_num,
                      expected->axis_stage,expected->axis_stage_num) &&
           same_terms(active->residual_stage,active->residual_stage_num,
                      expected->residual_stage,expected->residual_stage_num);
  };
  const auto exact_view=[&](bool forward, bool *r_opposite_rejected=nullptr) {
    auto view=multires_perf06_full_reference(mesh,shadow,ccg,nullptr,{},{},{},true);
    if (!view || view->positions.size()!=ccg.positions.size()) return false;
    bool opposite_rejected=false;
    for (int64_t slot=0;slot<ccg.positions.size();++slot) {
      if (!finite_exact(view->positions[slot],
                        forward ? ccg.positions[slot] : original_positions[slot])) return false;
      opposite_rejected |= !finite_exact(view->positions[slot],
                        forward ? original_positions[slot] : ccg.positions[slot]);
    }
    if (r_opposite_rejected) *r_opposite_rejected=opposite_rejected;
    return true;
  };
  /* Synthetic epoch mismatch must not exchange any pointer. Then exercise
   * forward / reverse (simulated rollback) / forward on private storage.
   * Each view is destroyed inside exact_view before the next exchange. */
  const auto initial_revisions=revisions;
  if (exchange(2) || revisions.channel!=initial_revisions.channel || !ready() ||
      !exact_payload(false) || !exact_view(false))
    return false;
  /* D4D4c: the old generation has its own immutable descriptors, but
   * reads the actual old private allocations subsequently adopted by
   * SparseOwnedExchange. Keep the reader below the exchanges in lifetime
   * order so even an exceptional return destroys it BEFORE those pages.
   * The mutable destination slots themselves have no active reader. */
  Array<MDisps> retired_directory(proposal.grids);
  std::copy(directory.begin(),directory.end(),retired_directory.begin());
  MultiresModifierData retired_mmd=dna::shallow_copy(shadow);
  Array<MultiresSculptLayer> retired_stack(stack.size());
  MultiresSculptLayer *retired_active=nullptr;
  for (int j=0;j<stack.size();++j) {
    auto &dst=retired_stack[j];
    dst=stack[j];
    dst.prev=j ? &retired_stack[j-1] : nullptr;
    dst.next=j+1<stack.size() ? &retired_stack[j+1] : nullptr;
    if (&stack[j]==active) {
      dst.disps=retired_directory.data();
      retired_active=&dst;
    }
  }
  if (!retired_active) return false;
  retired_mmd.sculpt_layers.first=&retired_stack.first();
  retired_mmd.sculpt_layers.last=&retired_stack.last();
  auto old_reader=multires_perf06_full_reference(mesh,retired_mmd,ccg,nullptr,{},{},{},true);
  if (!old_reader || !old_reader->subdiv ||
      old_reader->positions.size()!=original_positions.size()) return false;
  struct RetainedRead {
    int ptex;
    float u,v;
    float3 before;
  };
  std::vector<RetainedRead> retained_reads;
  for (int64_t j=0;j<ccg.positions.size();++j) {
    if (!finite_exact(old_reader->positions[j],original_positions[j])) return false;
    if (finite_exact(original_positions[j],ccg.positions[j])) continue;
    if (retained_reads.size()>=128) return false;
    RetainedRead sample{};
    if (!multires_perf06_raw_coordinates(
            *old_reader,mesh.faces(),bke::subdiv::face_ptex_offset_get(old_reader->subdiv),
            uint64_t(j),sample.ptex,sample.u,sample.v)) return false;
    sample.before=bke::subdiv::eval_final_point(
        old_reader->subdiv,sample.ptex,sample.u,sample.v);
    if (!finite_exact(sample.before,sample.before)) return false;
    retained_reads.push_back(sample);
  }
  if (retained_reads.empty()) return false;
  const char *census_env=std::getenv("BLENDER_MULTIRES_READER_CENSUS_RC2");
  const bool census_enabled=census_env && std::strcmp(census_env,"1")==0;
  bke::subdiv::MultiresReaderObservation retained_observation;
  using bke::subdiv::displacement_observe_multires_readers_rc2;
  if (census_enabled &&
      (!ccg.subdiv ||
       !displacement_observe_multires_readers_rc2(
           *old_reader->subdiv,mesh,retired_mmd,*retired_active,retained_observation) ||
       !retained_observation.registered || !retained_observation.self_matches ||
       !retained_observation.same_mesh || !retained_observation.same_modifier ||
       !retained_observation.generation)) return false;
  bool census_retired=false;
  const auto retained_ok=[&]() {
    const auto same_terms=[](const auto *a,int na,const auto *b,int nb) {
      return na==nb && na>=0 && (na==0 ? !a && !b :
          a && b && MEM_allocN_len(a)>=size_t(na)*sizeof(*a) &&
          std::memcmp(a,b,size_t(na)*sizeof(*a))==0);
    };
    if (!same_terms(retired_active->axis_stage,retired_active->axis_stage_num,
                    layer->axis_stage,layer->axis_stage_num) ||
        !same_terms(retired_active->residual_stage,retired_active->residual_stage_num,
                    layer->residual_stage,layer->residual_stage_num) ||
        (retired_active->axis_stage && retired_active->axis_stage==active->axis_stage) ||
        (retired_active->residual_stage &&
         retired_active->residual_stage==active->residual_stage)) return false;
    for (const auto &p:proposal.pages) {
      const auto *old=retired_directory[p.grid].disps;
      if (old==directory[p.grid].disps || bool(old)!=bool(p.original) ||
          (old && (old==p.original || MEM_allocN_len(old)<page_bytes ||
                   std::memcmp(old,p.original,page_bytes)!=0))) return false;
    }
    for (const auto &sample:retained_reads) {
      const auto value=bke::subdiv::eval_final_point(
          old_reader->subdiv,sample.ptex,sample.u,sample.v);
      if (!finite_exact(value,sample.before)) return false;
    }
    return true;
  };

  bool wrong_postcondition_refused=false;
  for (int step=0;step<3;++step) {
    if (step) {
      if (!pages.rebind([&](uint64_t key) -> Grid ** {
            for (const auto &p : proposal.pages)
              if (uint64_t(p.corner)==key) return &directory[p.grid].disps;
            return nullptr;
          }) ||
          (axis_used && !axis.rebind([&](uint64_t key) -> MultiresLayerAxisStage ** {
            return key==0 ? &active->axis_stage : nullptr;
          })) ||
          (low_used && !low.rebind([&](uint64_t key) -> MultiresLayerResidualStage ** {
            return key==0 ? &active->residual_stage : nullptr;
          }))) return false;
    }
    const auto previous=revisions;
    if (!exchange(1) || revisions.exhausted || revisions.channel==previous.channel ||
        !exact_payload(step!=1) ||
        !exact_view(step!=1,step==0 ? &wrong_postcondition_refused : nullptr)) return false;
    /* First forward state is deliberately tested against the old surface
     * as a negative postcondition. Reverse on the next step only after
     * the private reader was retired. This is a simulated failure, not
     * an injected failure of the production evaluator or live writer. */
    if (step==0) {
      if (!wrong_postcondition_refused || !retained_ok()) return false;
      /* Old pages are still held by the alternate slots. Only now retire
       * this reader, before reversing the private exchange. */
      if (census_enabled) {
        bke::subdiv::MultiresReaderObservation current;
        if (!displacement_observe_multires_readers_rc2(
                *old_reader->subdiv,mesh,retired_mmd,*retired_active,current) ||
            current.generation!=retained_observation.generation ||
            !current.self_matches) return false;
      }
      old_reader.reset();
      if (census_enabled) {
        /* Inspect the old dependencies through the STILL alive caller
         * evaluator, not through the destroyed reader or its address.
         * The alternate payloads and private descriptors remain valid. */
        bke::subdiv::MultiresReaderObservation remaining;
        if (!displacement_observe_multires_readers_rc2(
                *ccg.subdiv,mesh,mmd,*retired_active,remaining) ||
            std::find(remaining.matching.begin(),remaining.matching.end(),
                      retained_observation.generation)!=remaining.matching.end())
          return false;
        census_retired=true;
      }
      retired_mmd.sculpt_layers.first=retired_mmd.sculpt_layers.last=nullptr;
      retired_stack.reinitialize(0);
      retired_directory.reinitialize(0);
    }
    pages.release_binding();
    if (axis_used) axis.release_binding();
    if (low_used) low.release_binding();
    const auto retired_revisions=revisions;
    if (ready() || exchange(1) || revisions.channel!=retired_revisions.channel ||
        !exact_payload(step!=1)) return false;
  }
  std::printf("[STABLE01_RC2_RETAINED_READER] result=MATCH pages=%llu raw_samples=%llu "
              "old_after_swap=1 reader_retired_before_reverse=1 census_retired=%d "
              "master_stores=0 authority=0\n",
              static_cast<unsigned long long>(pages.size()),
              static_cast<unsigned long long>(retained_reads.size()),int(census_retired));
  std::printf("[STABLE01_RC2_PRIVATE_ROLLBACK] result=MATCH wrong_surface_refused=1 "
              "payload_states=3 retired_refusals=3 master_stores=0 authority=0\n");
  std::printf("[STABLE01_RC2_PRIVATE_EXCHANGE] result=MATCH states=3 stale_refused=1 "
              "pages=%llu master_stores=0 authority=0\n",
              static_cast<unsigned long long>(pages.size()));
  return true;
}

/* D4D3b: transfer only stable identities and owned binary32 values.
 * The outer caller must finish its native boundary check before emitting
 * the packet. No address or runtime generation enters the wire format. */
static bool multires_rc2_make_carry_packet(
    const MultiresModifierData &mmd,
    const SubdivCCG &ccg,
    const RC2OwnedCarryProposal &proposal,
    const bke::multires_layer_residual::CorrectionState &prior,
    std::vector<uint32_t> &words)
{
  namespace storage = bke::multires_layer_residual;
  namespace wire = storage::carry_transfer;
  wire::Packet p;
  p.modifier_uid=mmd.modifier.persistent_uid;
  p.layer_uid=proposal.uid;
  p.level=proposal.level;
  std::memcpy(&p.strength_bits,&proposal.strength,sizeof(float));
  p.corners.assign(mmd.sculpt_corner_ids,mmd.sculpt_corner_ids+mmd.sculpt_corner_ids_num);
  p.before=prior;
  const auto bits=[](const float *v) {
    storage::Bits b{};
    std::memcpy(b.data(),v,sizeof(float)*3);
    return b;
  };
  const auto page_bits=[&](const RC2OwnedCarryProposal::Grid *page) {
    std::vector<storage::Bits> out;
    if (page) {
      out.resize(proposal.area);
      for (int i=0;i<proposal.area;++i) out[i]=bits(page[i]);
    }
    return out;
  };
  for (const auto &page:proposal.pages) {
    p.pages.push_back({page.corner,page_bits(page.original),page_bits(page.replacement)});
  }
  std::sort(p.pages.begin(),p.pages.end(),[](const auto &a,const auto &b) {
    return a.corner<b.corner;
  });
  for (int i=0;i<proposal.terms->axis_stage_num;++i) {
    const auto &r=proposal.terms->axis_stage[i];
    uint32_t tangent=0;
    std::memcpy(&tangent,&r.tangent_z,sizeof(float));
    p.after.axis.push_back({p.layer_uid,r.corner_id,p.level,uint32_t(r.sample),
                            bits(r.high),tangent});
  }
  for (int i=0;i<proposal.terms->residual_stage_num;++i) {
    const auto &r=proposal.terms->residual_stage[i];
    p.after.low.push_back({p.layer_uid,r.corner_id,p.level,uint32_t(r.sample),
                           bits(r.high),bits(r.low)});
  }
  p.target.reserve(ccg.positions.size());
  for (const auto &v:ccg.positions) {
    storage::Bits b{};
    for (int a=0;a<3;++a) std::memcpy(&b[a],&v[a],sizeof(float));
    p.target.push_back(b);
  }
  std::vector<uint32_t> encoded,roundtrip;
  wire::Packet decoded;
  if (!wire::encode(p,encoded) || !wire::decode(encoded,decoded) ||
      !wire::encode(decoded,roundtrip) || roundtrip!=encoded) return false;
  words.swap(encoded);
  return true;
}

/* Explicit little-endian bytes. The disposable runner owns the output
 * directory and only accepts a file accompanied by matching telemetry.
 * A failed write is never publication authority. */
static bool multires_rc2_write_carry_packet(const char *path,
                                            const std::vector<uint32_t> &words)
{
  if (!path || !*path || words.empty()) return false;
  std::ofstream out(path,std::ios::binary|std::ios::trunc);
  if (!out) return false;
  for (uint32_t word:words) {
    unsigned char bytes[4]={static_cast<unsigned char>(word),
                            static_cast<unsigned char>(word>>8),
                            static_cast<unsigned char>(word>>16),
                            static_cast<unsigned char>(word>>24)};
    out.write(reinterpret_cast<const char *>(bytes),sizeof(bytes));
  }
  out.close();
  return bool(out);
}

/* D4D8A0: retain alternate original payloads without retaining native slot
 * addresses across depsgraph evaluation. This is diagnostic escrow, not
 * shared page ownership or authority to resume after a failed rebuild. */
struct RC2OriginalExchange {
  using Grid=RC2OwnedCarryProposal::Grid;
  struct PageRelease { void operator()(Grid *p) const noexcept { MEM_delete(p); } };
  struct AxisRelease { void operator()(MultiresLayerAxisStage *p) const noexcept { MEM_delete(p); } };
  struct LowRelease { void operator()(MultiresLayerResidualStage *p) const noexcept { MEM_delete(p); } };
  using PageSwap=bke::multires_transaction::SparseOwnedExchange<Grid,PageRelease>;
  using AxisSwap=bke::multires_transaction::SparseOwnedExchange<MultiresLayerAxisStage,AxisRelease>;
  using LowSwap=bke::multires_transaction::SparseOwnedExchange<MultiresLayerResidualStage,LowRelease>;
  PageSwap pages;
  AxisSwap axis;
  LowSwap low;
  int next_axis_count=0, next_low_count=0;
  int old_axis_count=0, old_low_count=0;
};

/* D4D8B3-shadow: project actual native High pages into the already
 * existing detached immutable store. No DNA allocator or evaluator borrows
 * this storage. Separate byte reads are witnesses, not a second solver. */
struct RC2HighPageShadow {
  using Store=bke::multires_journal::ImmutablePageStore;
  using Image=bke::multires_journal::PageImage;
  using Key=bke::multires_journal::RecoveryPageKey;
  using Edit=bke::multires_journal::ImmutablePageEdit;
  using Status=bke::multires_journal::PagePublishResult;
  Store store;
  Store::Snapshot before, after;
  int level, area, grids, uid;
  uint64_t copied=0, nodes=0, shared=0, changed=0;
  RC2HighPageShadow(const RC2OwnedCarryProposal &p)
      :store({1,uint64_t(p.uid),uint64_t(p.grids),uint64_t(p.level)}),
       level(p.level),area(p.area),grids(p.grids),uid(p.uid) {}
  Key key(int corner) const {
    return {bke::multires_journal::RecoveryDomain::SculptLayer,uint64_t(uid),uint64_t(corner)};
  }
  bool read(const RC2OwnedCarryProposal::Grid *ptr, Image &image) const {
    using namespace bke::multires_journal;
    image={};
    image.level=level;
    image.samples=area;
    if (!ptr) return image.valid(RecoveryDomain::SculptLayer);
    const size_t n=size_t(area)*sizeof(float[3]);
    if (MEM_allocN_len(ptr)<n) return false;
    image.encoding=PageEncoding::Dense;
    const auto *raw=reinterpret_cast<const unsigned char *>(ptr);
    image.bytes.assign(raw,raw+n);
    return image.valid(RecoveryDomain::SculptLayer);
  }
  bool matches(const MultiresModifierData &mmd,const Store::Snapshot &snap) const {
    const auto *layer=bke::multires_layers::active(mmd);
    if (!layer || layer->sculpt_uid!=uid || layer->level!=level ||
        layer->grids_num!=grids || !layer->disps || !mmd.sculpt_corner_ids ||
        mmd.sculpt_corner_ids_num!=grids) return false;
    for (int g=0;g<grids;++g) {
      const auto image=snap.page(key(mmd.sculpt_corner_ids[g]));
      const auto &native=layer->disps[g];
      if (!image || (native.disps && (native.level!=level || native.totdisp!=area)))
        return false;
      Image witness;
      if (!read(native.disps,witness) || !image->exact(witness)) return false;
    }
    return true;
  }
  static std::unique_ptr<RC2HighPageShadow> prepare(
      const MultiresModifierData &mmd,const RC2OwnedCarryProposal &p)
  {
    if (p.uid<=0 || p.level<2 || p.level>9 || p.area<=0 || p.grids<=0 ||
        p.grids>65536 || int64_t(p.area)*p.grids>131072 ||
        p.pages.empty() || p.pages.size()>128) return {};
    try {
      auto shadow=std::make_unique<RC2HighPageShadow>(p);
      const auto *layer=bke::multires_layers::active(mmd);
      if (!layer || layer->sculpt_uid!=p.uid || layer->level!=p.level ||
          layer->grids_num!=p.grids || layer->disps!=p.original_directory ||
          !layer->disps || !mmd.sculpt_corner_ids ||
          mmd.sculpt_corner_ids_num!=p.grids) return {};
      std::vector<Image> seed(p.grids), oracle(p.grids);
      std::vector<Edit> edits;
      edits.reserve(p.grids);
      for (int g=0;g<p.grids;++g) {
        const auto &native=layer->disps[g];
        if (mmd.sculpt_corner_ids[g]<=0 ||
            (native.disps && (native.level!=p.level || native.totdisp!=p.area)) ||
            !shadow->read(native.disps,seed[g]) ||
            !shadow->read(native.disps,oracle[g])) return {};
        edits.push_back({shadow->key(mmd.sculpt_corner_ids[g]),&seed[g],&oracle[g]});
      }
      if (shadow->store.publish(shadow->store.snapshot(),edits).status!=Status::Published)
        return {};
      shadow->before=shadow->store.snapshot();
      if (!shadow->matches(mmd,shadow->before)) return {};
      edits.clear();
      seed.clear(); oracle.clear();
      seed.resize(p.pages.size()); oracle.resize(p.pages.size());
      for (size_t j=0;j<p.pages.size();++j) {
        const auto &page=p.pages[j];
        if (page.grid<0 || page.grid>=p.grids ||
            mmd.sculpt_corner_ids[page.grid]!=page.corner ||
            !page.replacement || !shadow->read(page.replacement,seed[j]) ||
            !shadow->read(page.replacement,oracle[j])) return {};
        edits.push_back({shadow->key(page.corner),&seed[j],&oracle[j]});
      }
      const auto result=shadow->store.publish(shadow->before,edits);
      if (result.status!=Status::Published && result.status!=Status::Unchanged) return {};
      shadow->after=shadow->store.snapshot();
      shadow->copied=result.copied_bytes;
      shadow->nodes=result.allocated_nodes;
      for (int g=0;g<p.grids;++g) {
        const auto k=shadow->key(mmd.sculpt_corner_ids[g]);
        const auto a=shadow->before.page(k),b=shadow->after.page(k);
        if (!a || !b) return {};
        const bool changed_page=!a->exact(*b);
        if (changed_page) {
          if (a==b || std::none_of(p.pages.begin(),p.pages.end(),
              [&](const auto &page) {return page.grid==g;})) return {};
          ++shadow->changed;
        }
        else {
          if (a!=b) return {};
          ++shadow->shared;
        }
      }
      if (shadow->copied!=shadow->changed*uint64_t(p.area)*sizeof(float[3])) return {};
      return shadow;
    }
    catch (...) { return {}; }
  }
};

/* D4D8C/D/E: compare an independently initialized numeric evaluator
 * using existing D03 Far assets, then replay the existing six-stage
 * seam/normal closure on an actual corrected fixture. The full native
 * view remains authoritative; all candidate work is detached. */
struct RC2RegionalPatch {
  Perf06PositionPreview positions, normals;
  /* The actual raw inputs queried by the independently checked position
   * and normal plans. This is diagnostic intermediate-check coverage,
   * NOT a claim that arbitrary evaluator changes are confined here. */
  std::vector<uint64_t> raw_slots;
  bool ready=false;
};

static void multires_rc2_perf_shadow(const Mesh &mesh,
                                      const MultiresModifierData &mmd,
                                      const SubdivCCG &ccg,
                                      const bke::pbvh::Tree &pbvh,
                                      const RC2OwnedCarryProposal &proposal,
                                      const std::vector<int> &old_term_corners,
                                      const std::vector<float3> &old_pos,
                                      const std::vector<float3> &old_norm,
                                      RC2RegionalPatch &patch)
{
  using namespace bke::subdiv;
  using namespace bke::multires_canonical_seam;
  using bke::multires_reconstruction_audit::finite_exact;
  const double start=BLI_time_now_seconds();
  const char *d03="REFUSED", *region="NOT_ADMITTED", *normal="NOT_ADMITTED";
  const char *node_preview="NOT_ADMITTED", *s08="NOT_ADMITTED";
  const char *d03_reason="not_reached", *route="NONE", *stage="scope";
  bool full_exact=false;
  double fresh_ms=0, prepare_ms=0, build_ms=0, regional_ms=0;
  uint64_t targets=0, raw_slots=0, normal_targets=0, excluded_pos=0, excluded_norm=0;
  uint64_t selected_nodes=0, seed_grids=0, direct_pos_diff=0, direct_norm_diff=0;
  uint64_t raw_hits=0, raw_queries=0;
  try {
    const auto run=[&]() {
      if (old_pos.size()!=size_t(ccg.positions.size()) ||
          old_norm.size()!=size_t(ccg.normals.size()) || ccg.positions.size()>131072)
        return;
      stage="fresh_reference";
      const double fresh_start=BLI_time_now_seconds();
      auto reference=multires_perf06_full_reference(mesh,mmd,ccg,nullptr,{},{},{},true);
      fresh_ms=(BLI_time_now_seconds()-fresh_start)*1000.0;
      if (!reference || !reference->subdiv) return;
      stage="fresh_parity";
      for (int64_t j=0;j<ccg.positions.size();++j)
        if (!finite_exact(reference->positions[j],ccg.positions[j]) ||
            !finite_exact(reference->normals[j],ccg.normals[j])) return;
      using Owner=std::unique_ptr<Subdiv,decltype(&bke::subdiv::free)>;
      stage="candidate_prepare";
      const double prepare_start=BLI_time_now_seconds();
      Owner retained(nullptr,bke::subdiv::free),candidate(nullptr,bke::subdiv::free);
      Settings settings;
      BKE_multires_subdiv_settings_init(&settings,&mmd);
      const auto initialize=[&](Owner &owner,const char **reason) {
        if (!owner) {*reason="descriptor";return false;}
        displacement_attach_from_multires(owner.get(),&mesh,&mmd,float4x4::identity());
        if (!owner->displacement_evaluator) {*reason="displacement";return false;}
        if (!displacement_bind_staged_corrections(*owner,mesh,mmd)) {
          *reason="correction_binding";return false;
        }
        if (!eval_begin_from_mesh(owner.get(),&mesh,SUBDIV_EVALUATOR_TYPE_CPU)) {
          *reason="numeric_evaluator";return false;
        }
        return true;
      };
      try {
        retained.reset(retain_cpu_topology_s02(*reference->subdiv,&d03_reason));
        if (retained) {
          candidate.reset(new_from_retained_cpu_topology_s02(*retained,settings,mesh));
          if (initialize(candidate,&d03_reason)) {
            if (uses_retained_cpu_assets_perf06(*candidate,*retained)) {
              route="RETAINED";d03_reason="asset_match";
            }
            else d03_reason="asset_identity";
          }
        }
      }
      catch (...) { d03_reason="retention_exception"; }
      if (std::strcmp(route,"RETAINED")!=0) {
        /* Do not hide a D03 refusal or block the regional solver on it.
         * Prepare a distinct fresh candidate using the same scalar binder. */
        candidate.reset();
        retained.reset();
        candidate.reset(new_from_mesh(&settings,&mesh));
        const char *fresh_reason="not_reached";
        if (!initialize(candidate,&fresh_reason)) {
          stage="fresh_candidate";return;
        }
        route="FRESH";
      }
      prepare_ms=(BLI_time_now_seconds()-prepare_start)*1000.0;
      /* S08 batch caching is intentionally excluded for corrected scalar
       * bindings. Report the actual exclusion; never force cache admission. */
      s08=(candidate->rc2_force_scalar || !candidate->rc2_bound_residuals.is_empty()) ?
          "SCALAR_GUARD" : "NOT_ADMITTED";
      stage="regional_seed";
      const double regional_start=BLI_time_now_seconds();
      const auto faces=mesh.faces();
      const Span<int> offsets=face_ptex_offset_get(candidate.get());
      const Slot extent=uint64_t(ccg.positions.size());
      std::unordered_set<int> face_grids;
      for (const auto &page:proposal.pages) {
        if (page.grid<0 || page.grid>=ccg.grids_num) return;
        const int f=ccg.grid_to_face_map[page.grid];
        if (!faces.index_range().contains(f) || !faces[f].contains(page.grid)) return;
        for (int grid:faces[f]) face_grids.insert(grid);
      }
      /* Cover both removed and introduced correction terms, including
       * correction-only changes that do not replace a High page. */
      const auto *active=bke::multires_layers::active(mmd);
      if (!active || active->sculpt_uid!=proposal.uid ||
          !bke::multires_layers::axis_stage_valid(*active) ||
          !bke::multires_layers::residual_stage_valid(*active) ||
          !mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num!=ccg.grids_num)
        return;
      std::unordered_set<int> terms(old_term_corners.begin(),old_term_corners.end());
      for (int j=0;j<active->axis_stage_num;++j) terms.insert(active->axis_stage[j].corner_id);
      for (int j=0;j<active->residual_stage_num;++j) terms.insert(active->residual_stage[j].corner_id);
      if (terms.size()>128) return;
      for (int g=0;g<ccg.grids_num;++g) {
        if (!terms.erase(mmd.sculpt_corner_ids[g])) continue;
        const int f=ccg.grid_to_face_map[g];
        if (!faces.index_range().contains(f) || !faces[f].contains(g)) return;
        for (int grid:faces[f]) face_grids.insert(grid);
      }
      if (!terms.empty() || face_grids.empty() ||
          uint64_t(face_grids.size())*uint64_t(ccg.grid_area)>65536) return;
      std::vector<int> seeds(face_grids.begin(),face_grids.end());
      std::sort(seeds.begin(),seeds.end());
      seed_grids=seeds.size();
      std::unordered_set<Slot> slots;
      for (int grid:seeds)
        for (int j=0;j<ccg.grid_area;++j) slots.insert(Slot(grid)*ccg.grid_area+j);
      auto global=slots;
      const auto lookup=[&](int stage,Slot id,Group &group) {
        Vector<uint64_t> members;
        bool pair=false;
        if (!BKE_subdiv_ccg_canonical_seam_group_perf06(ccg,stage,id,members,pair))
          return false;
        group.kind=pair?Kind::Pair:Kind::Accumulate;
        group.slots.assign(members.begin(),members.end());
        return true;
      };
      Perf06PositionPreview positions,normals,raw;
      const auto query=[&](Slot id,Position &p) {
        const auto found=raw.find(id);
        if (found!=raw.end()) {p=found->second;++raw_hits;return true;}
        int ptex;
        float u,v;
        if (!multires_perf06_raw_coordinates(ccg,faces,offsets,id,ptex,u,v)) return false;
        const float3 q=eval_final_point(candidate.get(),ptex,u,v);
        ++raw_queries;
        if (!finite_exact(q,q)) return false;
        p={q.x,q.y,q.z};
        if (raw.size()<131072) raw.emplace(id,p);
        return true;
      };
      const auto regional=[&]() {
        if (!Plan::forward_closure(extent,slots,lookup) ||
            !Plan::forward_closure_global(extent,global,[&](int stage,const auto &add) {
              return multires_perf06_enumerate_seam_stage(ccg,faces,stage,add);
            }) || slots!=global) return false;
        Plan plan(extent);
        for (Slot slot:slots) if (!plan.target(slot)) return false;
        for (int stage=5;stage>=0;--stage)
          if (!plan.reverse_stage_local(stage,lookup)) return false;
        targets=slots.size();raw_slots=plan.raw_slots();
        if (!plan.replay(query,[&](const auto &values) {
              for (Slot slot:slots) positions.emplace(slot,values.at(slot));
              return positions.size()==slots.size();
            })) return false;
        bool exact=true;
        for (int64_t j=0;j<ccg.positions.size();++j) {
          const auto it=positions.find(uint64_t(j));
          if (it==positions.end()) {
            const bool same=finite_exact(old_pos[j],reference->positions[j]);
            excluded_pos+=!same;exact &= same;
          }
          else {
            const auto &p=it->second;
            const bool same=finite_exact(float3(p[0],p[1],p[2]),reference->positions[j]);
            direct_pos_diff+=!same;exact &= same;
          }
        }
        return exact;
      };
      region=regional()?"EXACT":"FALLBACK";
      if (std::strcmp(region,"EXACT")==0) {
        bool exact=multires_perf06_normal_preview(ccg,seeds,query,lookup,normals,true,true);
        normal_targets=normals.size();
        if (exact) for (int64_t j=0;j<ccg.normals.size();++j) {
          const auto it=normals.find(uint64_t(j));
          if (it==normals.end()) {
            const bool same=finite_exact(old_norm[j],reference->normals[j]);
            excluded_norm+=!same;exact &= same;
          }
          else {
            const auto &p=it->second;
            const bool same=finite_exact(float3(p[0],p[1],p[2]),reference->normals[j]);
            direct_norm_diff+=!same;exact &= same;
          }
        }
        normal=exact?"EXACT":"FALLBACK";
      }
      regional_ms=(BLI_time_now_seconds()-regional_start)*1000.0;
      /* Full candidate parity is independent of the local replay.
       * Keep its time separate from preparation and regional work. */
      stage="candidate_full";
      const double build_start=BLI_time_now_seconds();
      const SubdivToCCGSettings ccg_settings{2*ccg.grid_size-1,true,false};
      auto rebuilt=BKE_subdiv_to_ccg(*candidate.release(),ccg_settings,mesh,nullptr,false);
      build_ms=(BLI_time_now_seconds()-build_start)*1000.0;
      if (!rebuilt || rebuilt->positions.size()!=reference->positions.size() ||
          rebuilt->normals.size()!=reference->normals.size()) return;
      for (int64_t j=0;j<reference->positions.size();++j)
        if (!finite_exact(rebuilt->positions[j],reference->positions[j]) ||
            !finite_exact(rebuilt->normals[j],reference->normals[j])) return;
      full_exact=true;
      if (std::strcmp(route,"RETAINED")==0) d03="EXACT";
      stage="pbvh_preview";
      if (std::strcmp(region,"EXACT")==0 && std::strcmp(normal,"EXACT")==0) {
        std::unordered_set<int> grids,seen;
        for (const auto *preview:{&positions,&normals})
          for (const auto &entry:*preview) grids.insert(int(entry.first/ccg.grid_area));
        const auto nodes=pbvh.nodes<bke::pbvh::GridsNode>();
        bool exact=!grids.empty();
        for (int i:nodes.index_range()) {
          bool selected=false;
          for (int grid:nodes[i].grids()) if (grids.count(grid)) {
            exact &= seen.insert(grid).second;
            selected=true;
          }
          selected_nodes+=selected;
        }
        node_preview=exact && seen.size()==grids.size()?"MAPPED":"FALLBACK";
        if (std::strcmp(node_preview,"MAPPED")==0) {
          /* Existing PERF06 bounds and queue-union restitch simulation.
           * Only the detached reference is modified; no native queue consumed. */
          Perf06CanonicalBefore scratch;
          scratch.positions.reinitialize(reference->positions.size());
          scratch.normals.reinitialize(reference->normals.size());
          if (!multires_perf06_preview_nodes(pbvh,ccg,positions,normals,*reference,scratch))
            node_preview="FALLBACK";
        }
      }
      if (full_exact && std::strcmp(region,"EXACT")==0 &&
          std::strcmp(normal,"EXACT")==0 && std::strcmp(node_preview,"MAPPED")==0) {
        patch.positions=std::move(positions);
        patch.normals=std::move(normals);
        patch.raw_slots.reserve(raw.size());
        for (const auto &entry:raw) patch.raw_slots.push_back(entry.first);
        std::sort(patch.raw_slots.begin(),patch.raw_slots.end());
        patch.ready=true;
      }
      stage="complete";
    };
    run();
  }
  catch (...) { stage="exception";patch.ready=false; }
  if (!full_exact) {
    d03="REFUSED";region="NOT_ADMITTED";normal="NOT_ADMITTED";node_preview="NOT_ADMITTED";
  }
  const char *prepared=std::getenv("BLENDER_OPENSUBDIV_PREPARED_ASSETS_S02");
  std::printf("[STABLE01_RC2_PERF_DETAIL] prepared_flag=%d route=%s reason=%s stage=%s "
              "full_exact=%d seed_grids=%llu direct_pos_diff=%llu direct_norm_diff=%llu "
              "raw_hits=%llu raw_queries=%llu fresh_ms=%.6f prepare_ms=%.6f "
              "build_ms=%.6f regional_ms=%.6f authority=0\n",
              int(prepared && std::strcmp(prepared,"1")==0),route,d03_reason,stage,int(full_exact),
              static_cast<unsigned long long>(seed_grids),
              static_cast<unsigned long long>(direct_pos_diff),
              static_cast<unsigned long long>(direct_norm_diff),
              static_cast<unsigned long long>(raw_hits),
              static_cast<unsigned long long>(raw_queries),
              fresh_ms,prepare_ms,build_ms,regional_ms);
  std::fflush(stdout);
  std::printf("[STABLE01_RC2_PERF_SHADOW] d03=%s s08=%s region=%s normals=%s pbvh=%s "
              "targets=%llu raw=%llu normal_targets=%llu excluded_pos=%llu excluded_norm=%llu "
              "nodes=%llu elapsed_ms=%.6f authority=0\n",
              d03,s08,region,normal,node_preview,
              static_cast<unsigned long long>(targets),static_cast<unsigned long long>(raw_slots),
              static_cast<unsigned long long>(normal_targets),
              static_cast<unsigned long long>(excluded_pos),
              static_cast<unsigned long long>(excluded_norm),
              static_cast<unsigned long long>(selected_nodes),
              (BLI_time_now_seconds()-start)*1000.0);
  std::fflush(stdout);
}

/* D4D9A-C: actual regional CCG stores during the existing disposable
 * master reversal/reinstall, before the old reader is retired. Do not
 * evaluate displacement, refine topology or invoke depsgraph evaluation
 * while its binding still describes the former master. This is a staged
 * publication rehearsal, not authority to retain that reader afterwards.
 * Preflight all arrays and the native partition; after the first write a
 * mismatch is fatal to the disposable fixture, never a partial success. */
static bool multires_rc2_regional_apply(
    Object &object,Depsgraph &depsgraph,SubdivCCG &ccg,bke::pbvh::Tree &pbvh,
    const RC2RegionalPatch &patch,const std::vector<float3> &wanted_pos,
    const std::vector<float3> &wanted_norm,const bool redo,bool &r_applied)
{
  r_applied=false;
  using bke::multires_reconstruction_audit::finite_exact;
  const char *phase=redo?"REINSTALL":"REVERSE";
  const auto refused=[&]() {
    std::printf("[STABLE01_RC2_REGIONAL_APPLY] phase=%s result=FALLBACK positions=0 normals=0 "
                "nodes=0 extra_pending=0 queue_union=0 bounds_exact=0 gpu_upload=0 elapsed_ms=0.000000 authority=0\n",phase);
    std::fflush(stdout);
    return true; /* caller follows the established full reconstruction */
  };
  if (!patch.ready || patch.positions.empty() || patch.normals.empty() ||
      ccg.positions.size()!=int64_t(wanted_pos.size()) ||
      ccg.normals.size()!=int64_t(wanted_norm.size()) ||
      ccg.grid_area<=0 || ccg.grids_num<=0 ||
      ccg.positions.size()!=int64_t(ccg.grids_num)*ccg.grid_area ||
      ccg.normals.size()!=ccg.positions.size() ||
      pbvh.type()!=bke::pbvh::Type::Grids ||
      ccg.dirty.coords || ccg.dirty.masks || ccg.dirty.hidden)
    return refused();
  bool started=false;
  try {
    const double start=BLI_time_now_seconds();
    const auto nodes=pbvh.nodes<bke::pbvh::GridsNode>();
    if (nodes.is_empty() || nodes.size()>262144) return refused();
    Array<int> owners(ccg.grids_num,-1);
    Array<Bounds<float3>> bounds_expected(nodes.size());
    const auto leaf=[&](int64_t i) {
      return i>=0 && i<nodes.size() && (nodes[i].flag_ & bke::pbvh::Node::Leaf) &&
             !nodes[i].grids().is_empty();
    };
    for (int64_t i=nodes.size();i-- >0;) {
      const auto &node=nodes[i];
      if (leaf(i)) {
        Bounds<float3> box{float3(std::numeric_limits<float>::max()),
                           float3(std::numeric_limits<float>::lowest())};
        for (int grid:node.grids()) {
          if (grid<0 || grid>=ccg.grids_num || owners[grid]!=-1) return refused();
          owners[grid]=int(i);
          for (int j=0;j<ccg.grid_area;++j) {
            const auto &p=wanted_pos[int64_t(grid)*ccg.grid_area+j];
            if (!finite_exact(p,p)) return refused();
            math::min_max(p,box.min,box.max);
          }
        }
        bounds_expected[i]=box;
      }
      else {
        const int64_t l=node.children_offset_,r=l+1;
        if (l<=i || r>=nodes.size() || nodes[l].parent_!=i || nodes[r].parent_!=i)
          return refused();
        bounds_expected[i]=bounds::merge(bounds_expected[l],bounds_expected[r]);
      }
    }
    for (int i:owners) if (i<0) return refused();
    std::unordered_set<int> selected_set;
    for (const auto *map:{&patch.positions,&patch.normals}) {
      for (const auto &entry:*map) {
        if (entry.first>=uint64_t(ccg.positions.size())) return refused();
        selected_set.insert(owners[int(entry.first/ccg.grid_area)]);
      }
    }
    if (selected_set.empty()) return refused();
    /* The old and new full oracles prove the excluded slots are already
     * correct. For forward, verify the planned numerical output itself. */
    for (int64_t j=0;j<ccg.positions.size();++j) {
      const auto pos=patch.positions.find(uint64_t(j));
      const auto no=patch.normals.find(uint64_t(j));
      if ((pos==patch.positions.end() && !finite_exact(ccg.positions[j],wanted_pos[j])) ||
          (no==patch.normals.end() && !finite_exact(ccg.normals[j],wanted_norm[j])) ||
          !finite_exact(wanted_norm[j],wanted_norm[j])) return refused();
      if (redo && pos!=patch.positions.end()) {
        const auto &p=pos->second;
        if (!finite_exact(float3(p[0],p[1],p[2]),wanted_pos[j])) return refused();
      }
      if (redo && no!=patch.normals.end()) {
        const auto &p=no->second;
        if (!finite_exact(float3(p[0],p[1],p[2]),wanted_norm[j])) return refused();
      }
    }
    using bke::pbvh::ChangeType;
    for (const auto type:{ChangeType::Positions,ChangeType::Masks,ChangeType::Visibility,
                         ChangeType::FaceSets,ChangeType::Topology}) {
      IndexMaskMemory mem;
      if (!pbvh.changed_nodes(type,mem).is_empty()) return refused();
    }
    IndexMaskMemory color_mem;
    if (!pbvh.changed_color_nodes(color_mem).is_empty()) return refused();
    std::unordered_set<int> expected_union=selected_set;
    IndexMaskMemory pending_norm_mem,pending_bounds_mem;
    const auto pending_norm=pbvh.pending_normal_nodes_perf06(pending_norm_mem);
    const auto pending_bounds=pbvh.pending_bounds_nodes_perf06(pending_bounds_mem);
    bool valid=true;
    pending_norm.foreach_index([&](int64_t i){if (!leaf(i)) valid=false;else expected_union.insert(int(i));});
    pending_bounds.foreach_index([&](int64_t i){if (!leaf(i)) valid=false;else expected_union.insert(int(i));});
    if (!valid) return refused();
    /* Exercise a genuinely nonempty operational queue, with an unrelated
     * leaf when the partition permits it. This is an explicit diagnostic
     * notification, not evidence of an artist stroke or a GPU upload. */
    int extra=-1;
    for (int i:nodes.index_range())
      if (leaf(i) && !expected_union.count(i)) {extra=i;break;}
    if (extra>=0) expected_union.insert(extra);
    Vector<int> selected;
    for (int i:selected_set) selected.append(i);
    std::sort(selected.begin(),selected.end());
    IndexMaskMemory selected_mem,extra_mem;
    const IndexMask selected_mask=IndexMask::from_indices(selected.as_span(),selected_mem);
    Vector<int> extra_ids;
    if (extra>=0) extra_ids.append(extra);
    const IndexMask extra_mask=IndexMask::from_indices(extra_ids.as_span(),extra_mem);
    auto *evaluated=DEG_get_evaluated(&depsgraph,&object);
    if (!evaluated || !object.runtime->sculpt_session ||
        object.runtime->sculpt_session->subdiv_ccg!=&ccg ||
        bke::object::pbvh_get(object)!=&pbvh) return refused();
    const auto revisions=pbvh.channel_revisions().channel;
    const auto partition=pbvh.partition_generation();
    const auto union_valid=[&](const IndexMask &mask) {
      bool exact=mask.size()==int64_t(expected_union.size());
      mask.foreach_index([&](int64_t i){exact &= expected_union.count(int(i))!=0;});
      return exact;
    };
    /* Include pre-existing operational work in BOTH queues; no pending
     * position/attribute transaction journal existed at admission. */
    Vector<int> union_ids;
    for (int i:expected_union) union_ids.append(i);
    std::sort(union_ids.begin(),union_ids.end());
    IndexMaskMemory union_mem;
    const auto union_mask=IndexMask::from_indices(union_ids.as_span(),union_mem);
    started=true;
    if (extra>=0) pbvh.tag_positions_changed(extra_mask);
    for (const auto &entry:patch.positions) {
      const auto &p=entry.second;
      ccg.positions[int64_t(entry.first)]=redo?float3(p[0],p[1],p[2]):wanted_pos[entry.first];
    }
    for (const auto &entry:patch.normals) {
      const auto &p=entry.second;
      ccg.normals[int64_t(entry.first)]=redo?float3(p[0],p[1],p[2]):wanted_norm[entry.first];
    }
    pbvh.tag_positions_changed(selected_mask);
    /* If a prior operational normal-only or bounds-only queue existed,
     * retain its work in the union. Tagging is the existing draw hook. */
    pbvh.tag_positions_changed(union_mask);
    IndexMaskMemory nm,bm;
    if (!union_valid(pbvh.pending_normal_nodes_perf06(nm)) ||
        !union_valid(pbvh.pending_bounds_nodes_perf06(bm))) return false;
    pbvh.update_normals(object,*evaluated);
    pbvh.update_bounds_grids(ccg.positions,ccg.grid_area);
    IndexMaskMemory done_norm,done_bounds;
    if (!pbvh.pending_normal_nodes_perf06(done_norm).is_empty() ||
        !pbvh.pending_bounds_nodes_perf06(done_bounds).is_empty() ||
        pbvh.partition_generation()!=partition) return false;
    for (int64_t j=0;j<ccg.positions.size();++j)
      if (!finite_exact(ccg.positions[j],wanted_pos[j]) ||
          !finite_exact(ccg.normals[j],wanted_norm[j])) return false;
    for (int64_t i:nodes.index_range())
      if (!finite_exact(nodes[i].bounds().min,bounds_expected[i].min) ||
          !finite_exact(nodes[i].bounds().max,bounds_expected[i].max)) return false;
    const auto &after=pbvh.channel_revisions().channel;
    /* Position is the sole channel this rehearsal is allowed to notify.
     * Its numeric enum is not assumed: compare other journals directly. */
    for (const auto type:{ChangeType::Masks,ChangeType::Visibility,ChangeType::FaceSets,ChangeType::Topology}) {
      IndexMaskMemory mem;
      if (!pbvh.changed_nodes(type,mem).is_empty()) return false;
    }
    IndexMaskMemory after_color;
    if (!pbvh.changed_color_nodes(after_color).is_empty() || after==revisions) return false;
    pbvh.clear_changes();
    std::printf("[STABLE01_RC2_REGIONAL_APPLY] phase=%s result=EXACT positions=%llu normals=%llu "
                "nodes=%llu extra_pending=%d queue_union=%llu bounds_exact=1 gpu_upload=0 elapsed_ms=%.6f authority=0\n",
                phase,static_cast<unsigned long long>(patch.positions.size()),
                static_cast<unsigned long long>(patch.normals.size()),
                static_cast<unsigned long long>(selected.size()),int(extra>=0),
                static_cast<unsigned long long>(expected_union.size()),
                (BLI_time_now_seconds()-start)*1000.0);
    std::fflush(stdout);
    r_applied=true;
    return true;
  }
  catch (...) { return started?false:refused(); }
}

/* C1-C3 rehearsal: retain the CCG, PBVH and existing numeric evaluator
 * through a corrected binding generation exchange. A detached donor owns
 * its snapshot independently. The old binding remains alive in the donor
 * until raw parity and a reversible exchange have been checked. The
 * enclosing fixture still performs its full independent depsgraph rebuild.
 * No claim that an evaluated CoE graph can yet stay published across edits. */
static bool multires_rc2_preserve_view(
    const Mesh &mesh, const MultiresModifierData &mmd,
    Object &object, SubdivCCG &ccg, bke::pbvh::Tree &pbvh,
    const RC2RegionalPatch &patch,
    std::vector<float3> &raw_scratch,
    const bool applied,const bool redo,uint64_t &generation)
{
  using namespace bke::subdiv;
  using bke::multires_reconstruction_audit::finite_exact;
  const char *phase=redo?"REINSTALL":"REVERSE";
  const double start=BLI_time_now_seconds();
  const char *reason="regional_not_applied";
  const auto refused=[&]() {
    std::printf("[STABLE01_RC2_VIEW_REBIND] phase=%s result=FALLBACK reason=%s route=NONE "
                "samples=0 old_generation=0 new_generation=0 ccg_same=0 pbvh_same=0 "
                "numeric_same=0 old_retired=0 reverse_checked=0 elapsed_ms=%.6f authority=0\n",
                phase,reason,(BLI_time_now_seconds()-start)*1000.0);
    std::fflush(stdout);
    return true;
  };
  if (!applied) return refused();
  bool started=false;
  try {
    reason="scope";
    auto *session=object.runtime->sculpt_session;
    auto *live=ccg.subdiv;
    const auto *layer=bke::multires_layers::active(mmd);
    if (!session || session->subdiv_ccg!=&ccg || session->multires_modifier!=&mmd ||
        !session->multires_ccg_view_valid() || bke::object::pbvh_get(object)!=&pbvh ||
        !live || !live->evaluator || !layer || ccg.positions.is_empty() ||
        ccg.positions.size()>131072 || ccg.normals.size()!=ccg.positions.size() ||
        ccg.dirty.coords || ccg.dirty.masks || ccg.dirty.hidden) return refused();
    MultiresReaderObservation old;
    reason="old_reader";
    if (!displacement_observe_multires_readers_rc2(*live,mesh,mmd,*layer,old,true) ||
        old.generation!=generation || !old.registered || !old.complete ||
        old.bindings!=1 || !old.matching.empty() || old.same_mesh ||
        old.same_modifier || old.self_matches) return refused();
    const auto *numeric=live->evaluator;
    const auto *positions=ccg.positions.data();
    const auto *normals=ccg.normals.data();
    const auto partition=pbvh.partition_generation();
    const auto revisions=pbvh.channel_revisions().channel;
    Settings settings;
    BKE_multires_subdiv_settings_init(&settings,&mmd);
    reason="topology";
    if (!topology_matches_mesh(*live,settings,mesh)) return refused();
    using Owner=std::unique_ptr<Subdiv,decltype(&bke::subdiv::free)>;
    Owner retained(nullptr,bke::subdiv::free), donor(nullptr,bke::subdiv::free);
    const char *route="FRESH";
    const char *share_env=std::getenv("BSE_RC2_SHARED_HIGH");
    const bool shared=share_env && std::strcmp(share_env,"1")==0;
    double donor_ms=0;
    const double donor_start=BLI_time_now_seconds();
    const auto initialize=[&](Owner &candidate) {
      return candidate && displacement_attach_owned_corrected_rc2(*candidate,mesh,mmd,
                                                                  shared?live:nullptr) &&
             eval_begin_from_mesh(candidate.get(),&mesh,SUBDIV_EVALUATOR_TYPE_CPU);
    };
    try {
      retained.reset(retain_cpu_topology_s02(*live));
      if (retained) {
        donor.reset(new_from_retained_cpu_topology_s02(*retained,settings,mesh));
        if (initialize(donor) && uses_retained_cpu_assets_perf06(*donor,*retained))
          route="RETAINED";
      }
    }
    catch (...) { donor.reset(); }
    reason="donor_prepare";
    if (std::strcmp(route,"RETAINED")!=0) {
      donor.reset();
      retained.reset();
      donor.reset(new_from_mesh(&settings,&mesh));
      if (!initialize(donor)) return refused();
    }
    donor_ms=(BLI_time_now_seconds()-donor_start)*1000.0;
    MultiresOwnedHighStatsRC2 high_stats;
    if (shared && !displacement_owned_high_stats_rc2(*donor,high_stats)) {
      reason="shared_high_stats";return refused();
    }
    MultiresReaderObservation next;
    reason="donor_reader";
    if (!displacement_observe_multires_readers_rc2(*donor,mesh,mmd,*layer,next,true) ||
        !next.registered || !next.complete || next.generation==old.generation ||
        next.bindings!=2 || !next.matching.empty() || next.same_mesh ||
        next.same_modifier || next.self_matches) return refused();
    const auto faces=mesh.faces();
    const Span<int> offsets=face_ptex_offset_get(donor.get());
    reason="raw_witness";
    const char *reduced_env=std::getenv("BSE_RC2_REGIONAL_INTERIM_WITNESS");
    const char *lean_env_gate=std::getenv("BSE_RC2_LEAN_READER");
    const bool requested=reduced_env && std::strcmp(reduced_env,"1")==0 &&
                         shared && lean_env_gate && std::strcmp(lean_env_gate,"1")==0;
    const bool regional=requested && patch.ready && !patch.raw_slots.empty() &&
                        patch.raw_slots.size()<size_t(ccg.positions.size()) &&
                        patch.raw_slots.back()<uint64_t(ccg.positions.size()) &&
                        std::is_sorted(patch.raw_slots.begin(),patch.raw_slots.end()) &&
                        std::adjacent_find(patch.raw_slots.begin(),patch.raw_slots.end())==
                            patch.raw_slots.end();
    uint64_t captured=0,interim_queries=0,retired_queries=0;
    double capture_ms=0,interim_ms=0,retired_ms=0,exchange_ms=0;
    const double capture_start=BLI_time_now_seconds();
    /* F2d: retain only allocation capacity across the serialized private
     * reverse/reinstall pair. Never retain or reuse witness values. */
    auto &raw=raw_scratch;
    raw.clear();
    const size_t scratch_before=raw.capacity();
    raw.reserve(ccg.positions.size());
    for (int64_t j=0;j<ccg.positions.size();++j) {
      int ptex;
      float u,v;
      if (!multires_perf06_raw_coordinates(ccg,faces,offsets,uint64_t(j),ptex,u,v))
        return refused();
      const float3 p=eval_final_point(donor.get(),ptex,u,v);
      if (!finite_exact(p,p)) return refused();
      raw.push_back(p);
      ++captured;
    }
    capture_ms=(BLI_time_now_seconds()-capture_start)*1000.0;
    const auto same_view=[&]() {
      return object.runtime->sculpt_session==session && session->subdiv_ccg==&ccg &&
             session->multires_modifier==&mmd && session->multires_ccg_view_valid() &&
             bke::object::pbvh_get(object)==&pbvh && ccg.subdiv==live &&
             live->evaluator==numeric && ccg.positions.data()==positions &&
             ccg.normals.data()==normals && pbvh.partition_generation()==partition &&
             pbvh.channel_revisions().channel==revisions;
    };
    const auto readers=[&](uint64_t live_generation,uint64_t donor_generation) {
      MultiresReaderObservation a,b;
      return displacement_observe_multires_readers_rc2(*live,mesh,mmd,*layer,a,true) &&
             displacement_observe_multires_readers_rc2(*donor,mesh,mmd,*layer,b,true) &&
             a.generation==live_generation && b.generation==donor_generation &&
             a.registered && b.registered && a.complete && b.complete &&
             a.bindings==2 && b.bindings==2 && a.matching.empty() && b.matching.empty() &&
             !a.self_matches && !b.self_matches && !a.same_mesh && !b.same_mesh &&
             !a.same_modifier && !b.same_modifier && same_view();
    };
    const auto raw_exact=[&](const bool after_retirement) {
      const double tick=BLI_time_now_seconds();
      const auto live_offsets=face_ptex_offset_get(live);
      const auto check=[&](uint64_t j) {
        int ptex;
        float u,v;
        if (j>=raw.size() ||
            !multires_perf06_raw_coordinates(ccg,faces,live_offsets,j,ptex,u,v))
          return false;
        if (after_retirement) ++retired_queries; else ++interim_queries;
        return finite_exact(eval_final_point(live,ptex,u,v),raw[j]);
      };
      /* Keep the same full donor capture and mandatory full post-retire
       * witness in BOTH lanes. Only the two intermediate forward checks
       * may use the qualified regional raw input set. No external consumer
       * can observe the intermediate swaps. */
      if (regional && !after_retirement) {
        for (const uint64_t j:patch.raw_slots) if (!check(j)) return false;
      }
      else {
        for (uint64_t j=0;j<raw.size();++j) if (!check(j)) return false;
      }
      const double ms=(BLI_time_now_seconds()-tick)*1000.0;
      if (after_retirement) retired_ms+=ms; else interim_ms+=ms;
      return true;
    };
    const auto exchange=[&]() {
      const double tick=BLI_time_now_seconds();
      const bool ok=displacement_swap_owned_corrected_rc2(*live,*donor);
      exchange_ms+=(BLI_time_now_seconds()-tick)*1000.0;
      return ok;
    };
    reason="swap_preflight";
    if (!same_view()) return refused();
    /* A false return from the swap is strictly pre-store. An exception
     * during exchange is conservatively fatal in this disposable process. */
    started=true;
    if (!exchange()) {
      started=false;return refused();
    }
    if (!readers(next.generation,old.generation) || !raw_exact(false)) return false;
    if (!exchange() || !readers(old.generation,next.generation)) return false;
    if (!exchange() || !readers(next.generation,old.generation) || !raw_exact(false)) return false;
    donor.reset();
    retained.reset();
    bool registered=false,complete=false;
    MultiresReaderObservation final;
    if (!displacement_reader_generation_rc2(old.generation,registered,complete) ||
        registered || !complete ||
        !displacement_observe_multires_readers_rc2(*live,mesh,mmd,*layer,final,true) ||
        final.generation!=next.generation || !final.registered || !final.complete ||
        final.bindings!=1 || !final.matching.empty() || final.self_matches ||
        final.same_mesh || final.same_modifier || !same_view() || !raw_exact(true)) return false;
    /* Exercise the same post-retirement raw witness in both lanes. The
     * shared lane additionally checks live lease slots after the former
     * owner was destroyed; no read relies on its directory lifetime. */
    if (shared) {
      MultiresOwnedHighStatsRC2 observed;
      if (!displacement_owned_high_stats_rc2(*live,observed) ||
          observed.copied_pages!=high_stats.copied_pages ||
          observed.shared_pages!=high_stats.shared_pages ||
          observed.copied_bytes!=high_stats.copied_bytes ||
          observed.shared_bytes!=high_stats.shared_bytes ||
          observed.legacy_shared_pages!=high_stats.legacy_shared_pages ||
          observed.legacy_shared_bytes!=high_stats.legacy_shared_bytes ||
          observed.omitted_companion_bytes!=high_stats.omitted_companion_bytes) return false;
      const char *lean_env=std::getenv("BSE_RC2_LEAN_READER");
      if (lean_env && std::strcmp(lean_env,"1")==0) {
        std::printf("[STABLE01_RC2_LEAN_READER] phase=%s legacy_pages=%llu legacy_bytes=%llu "
                    "omitted_companion_bytes=%llu cage_shared=0 post_retire_exact=1 authority=0\n",
                    phase,static_cast<unsigned long long>(observed.legacy_shared_pages),
                    static_cast<unsigned long long>(observed.legacy_shared_bytes),
                    static_cast<unsigned long long>(observed.omitted_companion_bytes));
        std::fflush(stdout);
      }
      std::printf("[STABLE01_RC2_SHARED_HIGH] phase=%s copied_pages=%llu shared_pages=%llu "
                  "copied_bytes=%llu shared_bytes=%llu donor_ms=%.6f post_retire_exact=1 "
                  "master_alias=0 authority=0\n",phase,
                  static_cast<unsigned long long>(observed.copied_pages),
                  static_cast<unsigned long long>(observed.shared_pages),
                  static_cast<unsigned long long>(observed.copied_bytes),
                  static_cast<unsigned long long>(observed.shared_bytes),donor_ms);
      std::fflush(stdout);
    }
    /* Revoke all regional proof that belonged to the old binding.
     * Mirror the existing full retirement boundary, but keep the native
     * arrays and partition. No token resurrection or journal consumption. */
    {
      std::lock_guard<std::mutex> lock(ccg.sculpt_region_index_mutex);
      ccg.sculpt_region_index.reset();
    }
    {
      std::lock_guard<std::mutex> lock(ccg.sculpt_dirty_position_grids_mutex);
      ccg.sculpt_journal_observation.invalidate();
      ccg.sculpt_journal_baseline.retire();
      ccg.sculpt_region_publication.reset();
      ccg.sculpt_region_covered_window=0;
      ccg.sculpt_region_changed_samples=0;
      ccg.sculpt_region_verified_owner=0;
      ccg.sculpt_region_verified_view=0;
      ccg.sculpt_layer_observation={};
      if (bke::multires_journal::sparse_prewrite_shadow_enabled()) {
        ccg.sculpt_sparse_prewrite.unknown_before_write();
      }
    }
    generation=next.generation;
    std::printf("[STABLE01_RC2_RAW_SCRATCH] phase=%s before=%llu after=%llu fresh=%llu authority=0\n",
                phase,static_cast<unsigned long long>(scratch_before),
                static_cast<unsigned long long>(raw.capacity()),
                static_cast<unsigned long long>(captured));
    std::printf("[STABLE01_RC2_WITNESS_COST] phase=%s requested=%d route=%s "
                "capture=%llu interim=%llu retired=%llu capture_ms=%.6f interim_ms=%.6f "
                "retired_ms=%.6f exchange_ms=%.6f final_full_exact=1 authority=0\n",
                phase,int(requested),regional?"REGIONAL_INTERIM":"FULL",
                static_cast<unsigned long long>(captured),
                static_cast<unsigned long long>(interim_queries),
                static_cast<unsigned long long>(retired_queries),
                capture_ms,interim_ms,retired_ms,exchange_ms);
    std::fflush(stdout);
    std::printf("[STABLE01_RC2_BINDING_PREPARE] phase=%s donor_ms=%.6f shared=%d "
                "post_retire_exact=1 authority=0\n",phase,donor_ms,int(shared));
    std::fflush(stdout);
    std::printf("[STABLE01_RC2_VIEW_REBIND] phase=%s result=EXACT reason=verified route=%s "
                "samples=%llu old_generation=%llu new_generation=%llu ccg_same=1 pbvh_same=1 "
                "numeric_same=1 old_retired=1 reverse_checked=1 elapsed_ms=%.6f authority=0\n",
                phase,route,static_cast<unsigned long long>(raw.size()),
                static_cast<unsigned long long>(old.generation),
                static_cast<unsigned long long>(generation),
                (BLI_time_now_seconds()-start)*1000.0);
    std::fflush(stdout);
    return true;
  }
  catch (...) {return started?false:refused();}
}

/* D4D5B2: bind the actual original master slots without publishing.
 * The proposal is consumed only after all private readers and the wire
 * encoder have finished. The exchange owns only NEW allocations, and
 * its destruction discards them. No exchange_unchecked call is allowed
 * here. The outer caller independently checks unchanged master bytes.
 * This synchronous diagnostic is not a lifetime lease or commit ticket. */
static bool multires_rc2_prepare_original_slots(
    MultiresModifierData &mmd, RC2OwnedCarryProposal &proposal,
    Mesh *rehearsal_mesh = nullptr, const SubdivCCG *rehearsal_ccg = nullptr,
    std::vector<float3> *publish_normals = nullptr,
    RC2OriginalExchange *retained = nullptr)
{
  const bool rehearse=rehearsal_mesh && rehearsal_ccg;
  const auto fail=[&](const char *reason) {
    if (rehearse) {
      std::printf("[STABLE01_RC2_ORIGINAL_REHEARSAL_REFUSED] reason=%s authority=0\n",reason);
      std::fflush(stdout);
    }
    return false;
  };
  if (bool(rehearsal_mesh)!=bool(rehearsal_ccg) ||
      bool(publish_normals)!=bool(retained) || (retained && !rehearse))
    return fail("scope");
  using Grid=RC2OriginalExchange::Grid;
  using PageSwap=RC2OriginalExchange::PageSwap;
  using AxisSwap=RC2OriginalExchange::AxisSwap;
  using LowSwap=RC2OriginalExchange::LowSwap;
  auto *layer=bke::multires_layers::active(mmd);
  if (!layer || !proposal.terms || proposal.pages.empty() ||
      layer->sculpt_uid!=proposal.uid || layer->disps!=proposal.original_directory ||
      !layer->disps || !mmd.sculpt_corner_ids || proposal.grids<=0 ||
      layer->grids_num!=proposal.grids || mmd.sculpt_corner_ids_num!=proposal.grids ||
      layer->level!=proposal.level || mmd.totlvl!=proposal.level ||
      proposal.terms->axis_stage_num<0 || proposal.terms->residual_stage_num<0 ||
      std::memcmp(&layer->strength,&proposal.strength,sizeof(float))!=0)
    return fail("proposal_identity");
  const auto resolve_page=[&](uint64_t key) -> Grid ** {
    if (bke::multires_layers::active(mmd)!=layer ||
        layer->disps!=proposal.original_directory) return nullptr;
    for (const auto &page:proposal.pages) {
      if (uint64_t(page.corner)!=key) continue;
      if (page.grid<0 || page.grid>=proposal.grids ||
          mmd.sculpt_corner_ids[page.grid]!=page.corner ||
          layer->disps[page.grid].disps!=page.original) return nullptr;
      return &layer->disps[page.grid].disps;
    }
    return nullptr;
  };
  const int next_axis_count=proposal.terms->axis_stage_num;
  const int next_low_count=proposal.terms->residual_stage_num;
  const int old_axis_count=layer->axis_stage_num;
  const int old_low_count=layer->residual_stage_num;
  auto *const old_axis=layer->axis_stage;
  auto *const old_low=layer->residual_stage;
  if (bool(old_axis)!=bool(old_axis_count) || bool(old_low)!=bool(old_low_count) ||
      bool(proposal.terms->axis_stage)!=bool(next_axis_count) ||
      bool(proposal.terms->residual_stage)!=bool(next_low_count)) return fail("term_identity");
  for (const auto &page:proposal.pages)
    if (!resolve_page(uint64_t(page.corner)) || !page.replacement ||
        page.replacement==page.original) return fail("page_identity");

  /* Preserve non-owning identities of the candidate while transferring its
   * ownership to the existing exchanges. No duplicate page allocation. */
  std::vector<Grid *> next_pages;
  if (rehearse) {
    next_pages.reserve(proposal.pages.size());
    for (const auto &page:proposal.pages) next_pages.push_back(page.replacement);
  }
  auto *const next_axis_ptr=proposal.terms->axis_stage;
  auto *const next_low_ptr=proposal.terms->residual_stage;
  RC2OriginalExchange local;
  RC2OriginalExchange &exchange_owner=retained ? *retained : local;
  auto &pages=exchange_owner.pages;
  auto &axis=exchange_owner.axis;
  auto &low=exchange_owner.low;
  if (pages.size() || axis.size() || low.size()) return fail("exchange_not_empty");
  for (auto &page:proposal.pages) {
    auto *slot=resolve_page(uint64_t(page.corner));
    if (!slot) return fail("page_resolve");
    PageSwap::Pointer next(page.replacement);
    page.replacement=nullptr;
    if (!pages.add(uint64_t(page.corner),*slot,next)) return fail("page_adopt");
  }
  AxisSwap::Pointer next_axis(proposal.terms->axis_stage);
  proposal.terms->axis_stage=nullptr;
  proposal.terms->axis_stage_num=0;
  LowSwap::Pointer next_low(proposal.terms->residual_stage);
  proposal.terms->residual_stage=nullptr;
  proposal.terms->residual_stage_num=0;
  const bool axis_used=old_axis || next_axis;
  const bool low_used=old_low || next_low;
  if (!pages.seal() ||
      (axis_used && (!axis.add(layer->axis_stage,next_axis) || !axis.seal())) ||
      (low_used && (!low.add(layer->residual_stage,next_low) || !low.seal())))
    return fail("exchange_seal");
  const auto resolve_axis=[&](uint64_t key) -> MultiresLayerAxisStage ** {
    return key==0 && bke::multires_layers::active(mmd)==layer &&
        layer->axis_stage==old_axis && layer->axis_stage_num==old_axis_count ?
        &layer->axis_stage : nullptr;
  };
  const auto resolve_low=[&](uint64_t key) -> MultiresLayerResidualStage ** {
    return key==0 && bke::multires_layers::active(mmd)==layer &&
        layer->residual_stage==old_low && layer->residual_stage_num==old_low_count ?
        &layer->residual_stage : nullptr;
  };
  /* Exercise stale-key refusal without altering the installed slots.
   * Rebind only while the same synchronous original scope is alive. */
  const auto cycle=[](auto &exchange,const auto &resolve) {
    if (!exchange.ready()) return false;
    exchange.release_binding();
    if (exchange.ready() ||
        exchange.rebind([&](uint64_t key) -> decltype(resolve(key)) { return nullptr; }) ||
        exchange.ready() || !exchange.rebind(resolve) || !exchange.ready()) return false;
    exchange.release_binding();
    return !exchange.ready();
  };
  if (!cycle(pages,resolve_page)) return fail("page_cycle");
  if (axis_used && !cycle(axis,resolve_axis)) return fail("axis_cycle");
  if (low_used && !cycle(low,resolve_low)) return fail("low_cycle");
  if (layer->axis_stage!=old_axis || layer->residual_stage!=old_low ||
      layer->axis_stage_num!=old_axis_count || layer->residual_stage_num!=old_low_count)
    return fail("term_changed");
  for (const auto &page:proposal.pages)
    if (!resolve_page(uint64_t(page.corner))) return fail("page_changed");
  if (rehearse) {
    /* D4D6A-D: actual original allocation stores, deliberately reversible
     * only, on a dedicated disposable background pending fixture. All old
     * allocations stay owned by the exchanges until restored. Never enter
     * this from the ordinary flush, or while any registered reader overlaps
     * the original stack. The outer caller independently checks scope,
     * master bytes and evaluated state. This is not a live commit ticket. */
    Mesh &mesh=*rehearsal_mesh;
    const SubdivCCG &ccg=*rehearsal_ccg;
    using bke::multires_reconstruction_audit::finite_exact;
    const auto observe=[&](const char *stage,bke::subdiv::MultiresReaderObservation &r) {
      const bool valid=ccg.subdiv && bke::subdiv::displacement_observe_multires_readers_rc2(
          *ccg.subdiv,mesh,mmd,*layer,r,true);
      std::printf("[STABLE01_RC2_REHEARSAL_CENSUS] stage=%s valid=%d registered=%d generation=%llu "
                  "bindings=%llu matches=%llu complete=%d same_mesh=%d same_modifier=%d self_matches=%d authority=0\n",
                  stage,int(valid),int(r.registered),static_cast<unsigned long long>(r.generation),
                  static_cast<unsigned long long>(r.bindings),
                  static_cast<unsigned long long>(r.matching.size()),
                  int(r.complete),int(r.same_mesh),int(r.same_modifier),int(r.self_matches));
      std::fflush(stdout);
      return valid;
    };
    bke::subdiv::MultiresReaderObservation reader;
    if (!observe("INITIAL",reader) || !reader.registered || !reader.generation ||
        !reader.complete || reader.bindings!=1 || !reader.matching.empty() ||
        reader.same_mesh || reader.same_modifier || reader.self_matches)
      return fail("initial_reader_census");
    struct Read { int ptex; float u,v; float3 old; };
    std::vector<Read> reads;
    auto reference=multires_perf06_full_reference(mesh,mmd,ccg,nullptr,{},{},{},true);
    if (!reference || reference->positions.size()!=ccg.positions.size())
      return fail("baseline_reference");
    for (int64_t j=0;j<ccg.positions.size();++j) {
      if (finite_exact(reference->positions[j],ccg.positions[j])) continue;
      if (reads.size()>=128) return fail("raw_sample_budget");
      Read r{};
      if (!multires_perf06_raw_coordinates(
              ccg,mesh.faces(),bke::subdiv::face_ptex_offset_get(ccg.subdiv),
              uint64_t(j),r.ptex,r.u,r.v)) return fail("raw_coordinates");
      r.old=bke::subdiv::eval_final_point(ccg.subdiv,r.ptex,r.u,r.v);
      int ref_ptex;
      float ref_u,ref_v;
      if (!reference->subdiv ||
          !multires_perf06_raw_coordinates(
              *reference,mesh.faces(),bke::subdiv::face_ptex_offset_get(reference->subdiv),
              uint64_t(j),ref_ptex,ref_u,ref_v) ||
          ref_ptex!=r.ptex || ref_u!=r.u || ref_v!=r.v)
        return fail("raw_reference_coordinates");
      const float3 expected=bke::subdiv::eval_final_point(
          reference->subdiv,ref_ptex,ref_u,ref_v);
      if (!finite_exact(r.old,expected)) {
        std::printf("[STABLE01_RC2_REHEARSAL_RAW] slot=%lld ptex=%d u=%a v=%a "
                    "old=(%a,%a,%a) reference=(%a,%a,%a) authority=0\n",
                    static_cast<long long>(j),r.ptex,double(r.u),double(r.v),
                    double(r.old.x),double(r.old.y),double(r.old.z),
                    double(expected.x),double(expected.y),double(expected.z));
        std::fflush(stdout);
        return fail(finite_exact(r.old,r.old) ? "raw_reference_mismatch" : "raw_nonfinite");
      }
      reads.push_back(r);
    }
    reference.reset();
    if (reads.empty()) return fail("no_raw_samples");
    std::printf("[STABLE01_RC2_REHEARSAL_STAGE] stage=RAW_CAPTURE samples=%llu reference_exact=1 authority=0\n",
                static_cast<unsigned long long>(reads.size()));
    std::fflush(stdout);
    const auto old_reads_match=[&]() {
      for (const auto &r:reads)
        if (!finite_exact(r.old,bke::subdiv::eval_final_point(ccg.subdiv,r.ptex,r.u,r.v)))
          return false;
      return true;
    };
    const auto disjoint=[&](const char *stage) {
      bke::subdiv::MultiresReaderObservation now;
      return observe(stage,now) && now.registered &&
          now.generation==reader.generation && now.complete && now.bindings==1 &&
          now.matching.empty() && !now.same_mesh && !now.same_modifier && !now.self_matches;
    };
    if (!old_reads_match()) return fail("old_raw_before");
    if (!disjoint("BEFORE_STORE")) return fail("reader_before_store");
    if (!pages.rebind(resolve_page)) return fail("page_rebind");
    if (axis_used && !axis.rebind(resolve_axis)) return fail("axis_rebind");
    if (low_used && !low.rebind(resolve_low)) return fail("low_rebind");
    const auto ready=[&]() noexcept {
      return pages.ready() && (!axis_used || axis.ready()) && (!low_used || low.ready());
    };
    const auto original=[&]() {
      if (layer->axis_stage!=old_axis || layer->axis_stage_num!=old_axis_count ||
          layer->residual_stage!=old_low || layer->residual_stage_num!=old_low_count)
        return false;
      for (const auto &page:proposal.pages)
        if (!resolve_page(uint64_t(page.corner))) return false;
      return true;
    };
    const auto fatal=[]() {
      /* No fallback, no save, no destructor over an unverified binding in
       * this disposable process. Production quarantine remains separate. */
      std::fprintf(stderr,"[STABLE01_RC2_ORIGINAL_REHEARSAL_FATAL] authority=0\n");
      std::fflush(stderr);
      std::abort();
    };
    if (!ready() || !original()) return fail("original_before_store");
    std::printf("[STABLE01_RC2_REHEARSAL_STAGE] stage=STORE_ADMITTED authority=0\n");
    std::fflush(stdout);
    /* Fault immediately after High stores, before any term/count stores.
     * No evaluator or callback is invoked in this inconsistent interval. */
    pages.exchange_unchecked();
    if (!pages.ready()) fatal();
    pages.exchange_unchecked();
    if (!ready() || !original()) fatal();
    std::printf("[STABLE01_RC2_REHEARSAL_STAGE] stage=HIGH_RESTORED authority=0\n");
    std::fflush(stdout);
    int na=next_axis_count,nl=next_low_count;
    const auto exchange=[&]() noexcept {
      pages.exchange_unchecked();
      if (axis_used) axis.exchange_unchecked();
      if (low_used) low.exchange_unchecked();
      std::swap(layer->axis_stage_num,na);
      std::swap(layer->residual_stage_num,nl);
    };
    bke::multires_layers::payload_index_invalidate(layer);
    bke::multires_layers::weight_hot_delta_cache_invalidate(layer);
    /* Revocation observation is not a committed revision or a lease.
     * Keep the reversible D4D6 lane's unchanged observation contract. */
    if (publish_normals) mesh.runtime->multires_master_writes.before_layer_payload_write();
    exchange();
    bool forward=false;
    const char *forward_reason="forward_payload";
    try {
      forward=ready() && layer->axis_stage==next_axis_ptr &&
          layer->residual_stage==next_low_ptr &&
          layer->axis_stage_num==next_axis_count && layer->residual_stage_num==next_low_count &&
          bke::multires_layers::axis_stage_valid(*layer) &&
          bke::multires_layers::residual_stage_valid(*layer);
      for (size_t j=0;j<proposal.pages.size();++j)
        forward &= layer->disps[proposal.pages[j].grid].disps==next_pages[j];
      if (forward) {
        forward_reason="old_raw_forward";
        forward=old_reads_match();
      }
      if (forward) {
        forward_reason="reader_forward";
        forward=disjoint("FORWARD");
      }
      if (forward) {
        /* Reconstruct from the actual exchanged original master, while
         * the real evaluated old reader continues to use its old copy.
         * Destroy this temporary new reader before reversing ownership. */
        forward_reason="forward_reference";
        auto next=multires_perf06_full_reference(mesh,mmd,ccg,nullptr,{},{},{},true);
        forward=next && next->positions.size()==ccg.positions.size();
        if (forward) {
          forward_reason="forward_geometry";
          uint64_t differences=0;
          int64_t first=-1;
          for (int64_t j=0;j<ccg.positions.size();++j)
            if (!finite_exact(next->positions[j],ccg.positions[j])) {
              if (first<0) first=j;
              ++differences;
            }
          std::printf("[STABLE01_RC2_REHEARSAL_GEOMETRY] mismatches=%llu first=%lld authority=0\n",
                      static_cast<unsigned long long>(differences),static_cast<long long>(first));
          std::fflush(stdout);
          forward=differences==0;
          if (forward && publish_normals) {
            forward_reason="forward_normals";
            if (next->normals.size()!=ccg.positions.size()) forward=false;
            else publish_normals->assign(next->normals.begin(),next->normals.end());
          }
        }
      }
    }
    catch (...) { forward=false; forward_reason="forward_exception"; }
    if (forward && publish_normals) {
      /* Only the dedicated D4D7 fixture requests this route. The previous
       * real evaluator owns its independent snapshot, the reference has
       * already been destroyed, and the original slots have no observed
       * reader aliases. Release bindings before retirement but keep OLD
       * original allocations in the outer escrow until the rebuilt view
       * is independently qualified. Failure still terminates the fixture. */
      if (!ready() || !retained) fatal();
      retained->next_axis_count=next_axis_count;
      retained->next_low_count=next_low_count;
      retained->old_axis_count=old_axis_count;
      retained->old_low_count=old_low_count;
      pages.release_binding();
      axis.release_binding();
      low.release_binding();
      std::printf("[STABLE01_RC2_LIVE_EXCHANGE] result=INSTALLED pages=%llu raw_samples=%llu "
                  "target_exact=1 old_reader_stable=1 fault_after_high=1 authority=0\n",
                  static_cast<unsigned long long>(pages.size()),
                  static_cast<unsigned long long>(reads.size()));
      std::fflush(stdout);
      return true;
    }
    /* Restore even after numerical/refused/exceptional forward checks.
     * If binding became invalid, do not dereference it or resume Blender. */
    if (!ready()) fatal();
    exchange();
    if (!ready() || !original()) fatal();
    bke::multires_layers::payload_index_invalidate(layer);
    bke::multires_layers::weight_hot_delta_cache_invalidate(layer);
    if (!old_reads_match()) return fail("old_raw_restored");
    if (!disjoint("RESTORED")) return fail("reader_restored");
    pages.release_binding();
    axis.release_binding();
    low.release_binding();
    if (!forward) return fail(forward_reason);
    std::printf("[STABLE01_RC2_ORIGINAL_REHEARSAL] result=RESTORED pages=%llu raw_samples=%llu "
                "fault_after_high=1 target_exact=1 old_reader_stable=1 restored=1 "
                "master_stores=1 live_commit=0 authority=0\n",
                static_cast<unsigned long long>(pages.size()),
                static_cast<unsigned long long>(reads.size()));
    std::fflush(stdout);
    return true;
  }
  std::printf("[STABLE01_RC2_ORIGINAL_PREPARE] result=PREPARED pages=%llu axis=%d low=%d "
              "stale_refused=1 released=1 copied_payloads=0 master_stores=0 authority=0\n",
              static_cast<unsigned long long>(pages.size()),next_axis_count,next_low_count);
  return true;
}

static const char *multires_rc2_second_stroke_trial(
    Mesh &mesh,
    const MultiresModifierData &mmd,
    const SubdivCCG &ccg,
    const bke::multires_layer_residual::CorrectionState &prior,
    uint64_t &r_changed, uint64_t &r_pages, uint64_t &r_revoked,
    uint64_t &r_mismatch, uint64_t &r_protected,
    const bool verify_other_layers = false,
    std::vector<uint32_t> *r_packet = nullptr,
    MultiresModifierData *prepare_master = nullptr,
    const bool prepare_allowed = false)
{
  if (r_packet) r_packet->clear();
  std::unique_ptr<RC2OwnedCarryProposal> owned;
  const char *result = multires_rc2_second_stroke_trial_impl(
      mesh,mmd,ccg,prior,r_changed,r_pages,r_revoked,r_mismatch,r_protected,
      verify_other_layers,owned);
  const bool exact = std::strcmp(result,"EXACT_PRIVATE")==0 ||
                     std::strcmp(result,"EXACT_PRIVATE_LOW")==0;
  const bool valid = exact ? owned && multires_rc2_owned_carry_verify(mesh,mmd,ccg,*owned) &&
                                       multires_rc2_private_exchange_trial(mesh,mmd,ccg,*owned) :
                             !owned;
  std::printf("[STABLE01_RC2_OWNED_CARRY] result=%s proposal=%d pages=%llu "
              "axis=%llu low=%llu master_stores=0 authority=0\n",
              valid ? (exact ? "MATCH" : "EMPTY") : "MISMATCH", int(bool(owned)),
              static_cast<unsigned long long>(owned ? owned->pages.size() : 0),
              static_cast<unsigned long long>(owned && owned->terms ? owned->terms->axis_stage_num : 0),
              static_cast<unsigned long long>(owned && owned->terms ? owned->terms->residual_stage_num : 0));
  if (valid && exact && r_packet &&
      !multires_rc2_make_carry_packet(mmd,ccg,*owned,prior,*r_packet))
    return "REFUSED_TRANSFER_CODEC";
  if (valid && exact && prepare_master) {
    if (prepare_master!=&mmd || !r_packet) return "REFUSED_MASTER_PREPARE_SCOPE";
    if (!prepare_allowed) {
      std::printf("[STABLE01_RC2_ORIGINAL_PREPARE] result=REFUSED_ALIAS pages=0 axis=0 low=0 "
                  "stale_refused=0 released=0 copied_payloads=0 master_stores=0 authority=0\n");
    }
    else if (!multires_rc2_prepare_original_slots(*prepare_master,*owned))
      return "REFUSED_MASTER_PREPARE";
  }
  return valid ? result : "REFUSED_OWNED_ORACLE";
}

/* Q09D3e3/e4: independent, detached two-owner Low fixture. The original
 * modifier remains the single-owner file-load pilot. Only synthetic case
 * processes enter here; no persistent UID allocation or storage exchange. */
static const char *multires_rc2_multilayer_trial(
    Mesh &mesh,
    const MultiresModifierData &mmd,
    const SubdivCCG &ccg,
    const bke::multires_layer_residual::CorrectionState &prior,
    const float weight,
    uint64_t &changed, uint64_t &pages, uint64_t &revoked,
    uint64_t &mismatch, uint64_t &protected_mismatch)
{
  using namespace bke::subdiv;
  using bke::multires_reconstruction_audit::finite_exact;
  using Grid = float[3];
  const auto *active = bke::multires_layers::active(mmd);
  const int level = ccg.level, side = ccg.grid_size, area = ccg.grid_area;
  const int64_t n = ccg.positions.size();
  if (!active || prior.axis.size()!=1 || prior.low.size()!=1 ||
      active->residual_stage_num!=1 || active->axis_stage_num!=1 ||
      mmd.sculpt_layers.count()>=16 || mmd.sculpt_layer_uid_high_water<=0 ||
      mmd.sculpt_layer_uid_high_water==std::numeric_limits<int>::max() ||
      side<5 || n<=0 || n>131072 ||
      (weight!=0.5f && weight!=-0.5f))
    return "MULTI_REFUSED_SCOPE";
  for (const auto &entry:mmd.sculpt_layers) {
    if (&entry!=active && bke::multires_layers::correction_stage_present(entry))
      return "MULTI_REFUSED_OWNERS";
  }
  const auto &term=active->residual_stage[0];
  const int i=term.sample;
  int g=-1;
  for (int j=0;j<mmd.sculpt_corner_ids_num;++j)
    if (mmd.sculpt_corner_ids[j]==term.corner_id) {
      if (g>=0) return "MULTI_REFUSED_IDENTITY";
      g=j;
    }
  if (g<0 || i<=0 || i>=area || i%side==0 || i%side==side-1 ||
      i/side==0 || i/side==side-1)
    return "MULTI_REFUSED_SAMPLE";
  const uint64_t slot=uint64_t(g)*area+i;
  if (slot>=uint64_t(n) ||
      (!ccg.grid_hidden.is_empty() && ccg.grid_hidden[g][i]) ||
      (!ccg.masks.is_empty() && ccg.masks[int64_t(slot)]!=0.0f))
    return "MULTI_REFUSED_PROTECTION";

  Array<MDisps> directory(mesh.corners_num);
  for (auto &grid:directory) {
    grid={};
    grid.level=level;
    grid.totdisp=area;
  }
  Grid *page=MEM_new_array_zeroed<Grid>(area,"RC2 detached second Low page");
  if (!page) return "MULTI_REFUSED_ALLOCATION";
  BLI_SCOPED_DEFER([&]() { MEM_SAFE_DELETE(page); });
  directory[g].disps=page;
  /* Nonzero unrelated High on the other owner, distinct from its Low key.
   * The original fixture has Axis at side+1, Low at side+2. */
  const int other_high_sample=side+3;
  if (other_high_sample>=area || other_high_sample%side==side-1 ||
      other_high_sample==i) return "MULTI_REFUSED_OTHER_HIGH";
  page[other_high_sample][2]=0x1p-6f;
  auto *metadata=MEM_new<MultiresSculptLayer>("RC2 detached second Low metadata");
  if (!metadata) return "MULTI_REFUSED_ALLOCATION";
  BLI_SCOPED_DEFER([&]() { bke::multires_layers::destroy_detached(*metadata); });
  metadata->sculpt_uid=mmd.sculpt_layer_uid_high_water+1;
  metadata->level=level;
  MultiresLayerResidualStage extra_term{};
  extra_term.corner_id=term.corner_id;
  extra_term.sample=i;
  extra_term.low[2]=0x1p-7f;
  if (!bke::multires_layers::residual_stage_set_detached(
          *metadata,Span<MultiresLayerResidualStage>(&extra_term,1)))
    return "MULTI_REFUSED_TERMS";

  MultiresModifierData shadow=dna::shallow_copy(mmd);
  Array<MultiresSculptLayer> stack(mmd.sculpt_layers.count()+1);
  int index=0;
  MultiresSculptLayer *active_shadow=nullptr;
  for (const auto &entry:mmd.sculpt_layers) {
    if (index>=stack.size()-1) return "MULTI_REFUSED_STACK";
    auto &dst=stack[index++];
    dst=entry;
    if (&entry==active) active_shadow=&dst;
  }
  if (!active_shadow || index!=stack.size()-1) return "MULTI_REFUSED_STACK";
  auto &extra=stack.last();
  extra.sculpt_uid=metadata->sculpt_uid;
  extra.level=level;
  extra.grids_num=mesh.corners_num;
  extra.disps=directory.data();
  extra.flag=MULTIRES_SCULPT_LAYER_VISIBLE;
  extra.strength=weight;
  for (int j=0;j<stack.size();++j) {
    stack[j].prev=j ? &stack[j-1] : nullptr;
    stack[j].next=j+1<stack.size() ? &stack[j+1] : nullptr;
  }
  shadow.sculpt_layers.first=&stack.first();
  shadow.sculpt_layers.last=&stack.last();
  shadow.sculpt_layer_uid_high_water=extra.sculpt_uid;

  /* Independent numerical witness: no bound Low terms in the baseline.
   * Evaluate the two native linear responses explicitly, in stack order,
   * without invoking the bound-Low accumulation routine under test. */
  active_shadow->residual_stage=nullptr;
  active_shadow->residual_stage_num=0;
  auto plain=multires_perf06_full_reference(mesh,shadow,ccg,nullptr,{},{},{},true);
  if (!plain || !plain->subdiv || plain->positions.size()!=n)
    return "MULTI_REFUSED_REFERENCE";
  int ptex;
  float u,v;
  if (!multires_perf06_raw_coordinates(ccg,mesh.faces(),
          face_ptex_offset_get(plain->subdiv),slot,ptex,u,v))
    return "MULTI_REFUSED_RAW";
  float3 limit,du,dv,disp;
  eval_limit_point_and_derivatives(plain->subdiv,ptex,u,v,limit,du,dv);
  eval_displacement(plain->subdiv,ptex,u,v,du,dv,disp);
  if (!finite_exact(limit+disp,plain->positions[int64_t(slot)]))
    return "MULTI_REFUSED_RAW";
  const auto contribution=[&](const MultiresSculptLayer &owner,const float *low,
                               std::array<double,3> &sum) {
    std::array<uint64_t,4> reads{};
    int count=0;
    if (!displacement_raw_read_slots_rc2(*plain->subdiv,owner.disps,ptex,u,v,reads,count) ||
        count!=1 || reads[0]!=slot)
      return false;
    for (int a=0;a<3;++a) {
      if (low[a]==0.0f) continue;
      float3 response;
      if (!displacement_raw_layer_response_stable01(
              *plain->subdiv,owner.disps,ptex,u,v,g,i,a,response))
        return false;
      for (int k=0;k<3;++k) sum[k]+=double(response[k])*double(low[a]);
    }
    return true;
  };
  std::array<double,3> first{},second{};
  if (!contribution(*active_shadow,term.low,first) ||
      !contribution(extra,extra_term.low,second))
    return "MULTI_REFUSED_RESPONSE";
  const auto round=[&](bool a,bool b) {
    float3 result=limit+disp;
    for (int k=0;k<3;++k) {
      const double sum=(a?first[k]:0.0)+(b?second[k]:0.0);
      if (sum!=0.0) result[k]=float((double(limit[k])+double(disp[k]))+sum);
    }
    return result;
  };
  const float3 expected=round(true,true);
  const bool active_effect=!finite_exact(expected,round(false,true));
  const bool other_effect=!finite_exact(expected,round(true,false));
  if (!active_effect || !other_effect || !finite_exact(expected,expected))
    return "MULTI_REFUSED_VACUOUS";
  Array<float3> baseline=std::move(plain->positions);
  plain.reset();
  active_shadow->residual_stage=active->residual_stage;
  active_shadow->residual_stage_num=active->residual_stage_num;
  extra.residual_stage=metadata->residual_stage;
  extra.residual_stage_num=metadata->residual_stage_num;
  auto combined=multires_perf06_full_reference(mesh,shadow,ccg,nullptr,{},{},{},true);
  if (!combined || combined->positions.size()!=n)
    return "MULTI_REFUSED_REBUILD";
  uint64_t oracle_diff=0,outside=0;
  for (int64_t j=0;j<n;++j) {
    const auto &want=uint64_t(j)==slot?expected:baseline[j];
    oracle_diff+=!finite_exact(want,combined->positions[j]);
    outside+=uint64_t(j)!=slot && !finite_exact(baseline[j],combined->positions[j]);
  }
  if (oracle_diff || outside) {
    std::printf("[STABLE01_RC2_MULTILAYER_ORACLE] result=MISMATCH weight=%.1f owners=2 "
                "samples=%lld mismatch=%llu outside=%llu active_effect=%d other_effect=%d "
                "master_stores=0 authority=0\n",double(weight),static_cast<long long>(n),
                static_cast<unsigned long long>(oracle_diff),static_cast<unsigned long long>(outside),
                int(active_effect),int(other_effect));
    return "MULTI_REJECTED_ORACLE";
  }
  std::printf("[STABLE01_RC2_MULTILAYER_ORACLE] result=MATCH weight=%.1f owners=2 "
              "samples=%lld mismatch=0 outside=0 active_effect=1 other_effect=1 "
              "master_stores=0 authority=0\n",double(weight),static_cast<long long>(n));
  /* Reuse the same second-stroke trial on the corrected detached CCG.
   * The original live pending input is untouched. Its outer guard and
   * all-layer byte/address witnesses remain independently exercised. */
  combined->positions[int64_t(slot)].z+=0x1p-10f;
  if (finite_exact(expected,combined->positions[int64_t(slot)]))
    return "MULTI_REFUSED_EDIT";
  const char *result=multires_rc2_second_stroke_trial(
      mesh,shadow,*combined,prior,changed,pages,revoked,mismatch,protected_mismatch,true);
  bool other_unchanged=extra.disps==directory.data() && directory[g].disps==page &&
      extra.residual_stage==metadata->residual_stage && extra.residual_stage_num==1 &&
      extra.strength==weight &&
      std::memcmp(extra.residual_stage,&extra_term,sizeof(extra_term))==0;
  for (int j=0;j<area;++j)
    for (int a=0;a<3;++a)
      other_unchanged &= page[j][a]==(j==other_high_sample && a==2 ? 0x1p-6f : 0.0f) &&
                         !std::signbit(page[j][a]);
  std::printf("[STABLE01_RC2_MULTILAYER_CARRY] result=%s other_unchanged=%d "
              "master_stores=0 authority=0\n",result,int(other_unchanged));
  return other_unchanged?result:"MULTI_REJECTED_OTHER";
}

/* D4C2: exact bounded geometry witness of the ORIGINAL master. Observation
 * epochs are incomplete; equality alone does not establish payload equality.
 * This diagnostic requires the existing synchronous caller lifetime, and
 * compares current storage through current pointers, never saved addresses. */
struct RC2MasterAllocationCensus {
  size_t occurrences = 0, duplicates = 0;
  bool complete = true;
};

static bool multires_rc2_carry_geometry_witness(const Mesh &mesh,
                                                const MultiresModifierData &mmd,
                                                const SubdivCCG &ccg,
                                                std::vector<unsigned char> &bytes,
                                                const bool compare,
                                                size_t *r_payload_offset = nullptr,
                                                RC2MasterAllocationCensus *r_allocations = nullptr,
                                                const bool channels_only = false,
                                                const bool omit_positions = false)
{
  if (r_payload_offset) *r_payload_offset = 0;
  if (r_allocations) *r_allocations = {};
  std::vector<uintptr_t> allocation_keys;
  /* D4D5B: record owning allocation identities during the existing byte
   * witness traversal. This covers the explicit persistent allocations
   * visited below, not all Blender memory or interior/range aliasing.
   * Never treat an empty duplicate set as exclusive access. */
  const auto record_owner = [&](const void *ptr) {
    if (!r_allocations || !ptr || !r_allocations->complete) return;
    if (allocation_keys.size()>=262144) {
      r_allocations->complete=false;
      return;
    }
    allocation_keys.push_back(uintptr_t(ptr));
  };
  constexpr size_t budget = 32ULL * 1024 * 1024;
  size_t cursor = 0;
  if (!compare) bytes.clear();
  const auto append = [&](const void *ptr, size_t count) {
    if (count > budget - cursor || (count && !ptr)) return false;
    if (compare) {
      if (cursor > bytes.size() || count > bytes.size() - cursor ||
          (count && std::memcmp(bytes.data()+cursor,ptr,count) != 0)) return false;
    }
    else if (count) {
      const auto *first = static_cast<const unsigned char *>(ptr);
      bytes.insert(bytes.end(), first, first+count);
    }
    cursor += count;
    return true;
  };
  const auto value = [&](const auto &v) { return append(&v,sizeof(v)); };
  const auto identity = [&](const void *p) {
    const uintptr_t address = channels_only ? uintptr_t(p!=nullptr) : uintptr_t(p);
    return value(address);
  };
  const auto block = [&](const void *p, size_t count) {
    record_owner(p);
    return identity(p) && value(count) && append(p,count);
  };
  const auto span = [&](const auto &v) {
    const auto count = v.size();
    return value(count) && append(v.data(),size_t(count)*sizeof(*v.data()));
  };
  if (ccg.positions.is_empty() || ccg.positions.size() > 131072 ||
      ccg.grids_num != mesh.corners_num || mesh.corners_num <= 0 ||
      !mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num != mesh.corners_num ||
      MEM_allocN_len(mmd.sculpt_corner_ids) < size_t(mesh.corners_num)*sizeof(int))
    return false;
  const auto inventory = bke::multires_layers::inspect_storage(mmd,mesh,true);
  if (inventory.binding != bke::multires_owner::Binding::Matched || inventory.rejected)
    return false;
  const auto grids = [&](const MDisps *directory, int count) {
    record_owner(directory);
    if (!identity(directory) || !value(count) || count < 0 ||
        count > mesh.corners_num ||
        (count && (!directory || MEM_allocN_len(directory) < size_t(count)*sizeof(MDisps))))
      return false;
    for (int g=0; g<count; ++g) {
      const auto &grid = directory[g];
      if (!value(grid.level) || !value(grid.totdisp) || !identity(grid.hidden) ||
          grid.totdisp < 0 || size_t(grid.totdisp) > budget/sizeof(float[3]))
        return false;
      const size_t n = grid.disps ? size_t(grid.totdisp)*sizeof(float[3]) : 0;
      if (!channels_only) {
        if ((grid.disps && MEM_allocN_len(grid.disps)<n) || !block(grid.disps,n))
          return false;
        if (r_payload_offset && n && !*r_payload_offset)
          *r_payload_offset = cursor-n;
      }
      /* Visibility was previously represented only by its address. */
      const size_t hidden_bytes=grid.hidden ? BLI_BITMAP_SIZE(grid.totdisp) : 0;
      if (grid.hidden && (!hidden_bytes || MEM_allocN_len(grid.hidden)<hidden_bytes))
        return false;
      if (channels_only) {
        /* Serialize logical bits only; bitmap padding is not a channel. */
        if (grid.hidden) for (int i=0;i<grid.totdisp;++i)
          if (!value(static_cast<unsigned char>(BLI_BITMAP_TEST_BOOL(grid.hidden,i)))) return false;
      }
      else if (!block(grid.hidden,hidden_bytes)) return false;
    }
    return true;
  };
  const auto *base = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data,CD_MDISPS));
  if (!grids(base,base ? mesh.corners_num : 0)) return false;
  if (!channels_only) {
  if (!block(mmd.sculpt_corner_ids,size_t(mesh.corners_num)*sizeof(int)) ||
      !span(mesh.vert_positions()) || !span(mesh.edges()) ||
      !span(mesh.corner_edges()) || !span(mesh.corner_verts()) ||
      (!omit_positions && !span(ccg.positions)) || !span(ccg.masks))
    return false;
  const auto faces = mesh.faces();
  if (!value(faces.size())) return false;
  for (const int f : faces.index_range()) {
    if (!value(faces[f].start()) || !value(faces[f].size())) return false;
  }
  if (!value(ccg.grid_hidden.size())) return false;
  if (!ccg.grid_hidden.is_empty()) {
    if (ccg.grid_hidden.size()!=ccg.grids_num ||
        ccg.grid_hidden.group_size()!=ccg.grid_area) return false;
    for (int g=0;g<ccg.grids_num;++g)
      for (int i=0;i<ccg.grid_area;++i)
        if (!value(static_cast<unsigned char>(bool(ccg.grid_hidden[g][i])))) return false;
  }
  }
  /* Preserve layer identity/order and hidden channels even when High
   * pages and correction arrays are deliberately changed by a carry. */
  if (!value(mmd.sculpt_layers.count())) return false;
  for (const auto &layer : mmd.sculpt_layers) {
    record_owner(&layer);
    if (layer.base_deltas || layer.base_verts_num ||
        !identity(&layer) || !value(layer.sculpt_uid) || !value(layer.level) ||
        !value(layer.flag) || !value(layer.strength) ||
        !grids(layer.disps,layer.grids_num))
      return false;
    if (!channels_only && (
        !bke::multires_layers::axis_stage_valid(layer) ||
        !bke::multires_layers::residual_stage_valid(layer) ||
        !block(layer.axis_stage,size_t(layer.axis_stage_num)*sizeof(MultiresLayerAxisStage)) ||
        !block(layer.residual_stage,size_t(layer.residual_stage_num)*sizeof(MultiresLayerResidualStage))))
      return false;
  }
  /* D4D4g: persistent non-position payloads are independent of High,
   * Axis and Low. Include native Mask, HR Face Sets, active/inactive
   * Polypaint, and coarse sculpt attributes. Strict extent checks before
   * comparing logical bytes; absence is distinct from a materialized zero. */
  const auto *masks=static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data,CD_GRID_PAINT_MASK));
  record_owner(masks);
  if (!identity(masks)) return false;
  if (masks) {
    if (MEM_allocN_len(masks)<size_t(mesh.corners_num)*sizeof(GridPaintMask)) return false;
    for (int g=0;g<mesh.corners_num;++g) {
      const auto &mask=masks[g];
      if (!value(mask.level)) return false;
      size_t n=0;
      if (mask.data) {
        if (mask.level<1 || mask.level>13) return false;
        const size_t side=(size_t(1)<<(mask.level-1))+1;
        n=side*side*sizeof(float);
        if (MEM_allocN_len(mask.data)<n) return false;
      }
      if (!block(mask.data,n)) return false;
    }
  }
  const auto colors=[&](const MultiresColorGrid *grids,int count,int level) {
    record_owner(grids);
    if (!identity(grids) || !value(count) || !value(level)) return false;
    if (!grids) return count==0;
    if (count!=mesh.corners_num ||
        MEM_allocN_len(grids)<size_t(count)*sizeof(MultiresColorGrid)) return false;
    for (int g=0;g<count;++g) {
      const auto &grid=grids[g];
      if (!value(grid.level) || !value(grid.totcolor) || grid.totcolor<0 ||
          size_t(grid.totcolor)>budget/sizeof(float[4])) return false;
      const size_t n=grid.colors?size_t(grid.totcolor)*sizeof(float[4]):0;
      if ((grid.colors && (!n || MEM_allocN_len(grid.colors)<n)) ||
          !block(grid.colors,n)) return false;
    }
    return true;
  };
  if (!append(mmd.sculpt_color_attribute,sizeof(mmd.sculpt_color_attribute)) ||
      !colors(mmd.sculpt_color_grids,mmd.sculpt_color_grids_num,mmd.sculpt_color_level) ||
      !value(mmd.sculpt_color_attributes.count())) return false;
  for (const auto &attribute:mmd.sculpt_color_attributes) {
    record_owner(&attribute);
    if (!identity(&attribute) || !append(attribute.name,sizeof(attribute.name)) ||
        !colors(attribute.grids,attribute.grids_num,attribute.level)) return false;
  }
  const auto *face_sets=mmd.sculpt_face_set_grids;
  record_owner(face_sets);
  if (!identity(face_sets) || !value(mmd.sculpt_face_set_grids_num) ||
      !value(mmd.sculpt_face_set_level)) return false;
  if (face_sets) {
    if (mmd.sculpt_face_set_grids_num!=mesh.corners_num ||
        MEM_allocN_len(face_sets)<size_t(mesh.corners_num)*sizeof(MultiresFaceSetGrid))
      return false;
    for (int g=0;g<mesh.corners_num;++g) {
      const auto &grid=face_sets[g];
      if (!value(grid.level) || !value(grid.uniform_id) || !value(grid.storage_version) ||
          !value(grid.totid) || grid.totid<0 || size_t(grid.totid)>budget/sizeof(int))
        return false;
      const size_t n=grid.ids?size_t(grid.totid)*sizeof(int):0;
      if ((grid.ids && (!n || MEM_allocN_len(grid.ids)<n)) || !block(grid.ids,n))
        return false;
    }
  }
  else if (mmd.sculpt_face_set_grids_num) return false;
  const auto attributes=mesh.attributes();
  const auto attribute=[&](const auto &reader,int64_t count) {
    if (!value(bool(reader))) return false;
    if (!reader) return true;
    if (reader.varray.size()!=count || !value(count)) return false;
    for (int64_t j=0;j<count;++j) {
      const auto item=reader.varray[j];
      if (!value(item)) return false;
    }
    return true;
  };
  if (!attribute(attributes.lookup<float>(".sculpt_mask",bke::AttrDomain::Point),mesh.verts_num) ||
      !attribute(attributes.lookup<bool>(".hide_vert",bke::AttrDomain::Point),mesh.verts_num) ||
      !attribute(attributes.lookup<bool>(".hide_poly",bke::AttrDomain::Face),mesh.faces_num) ||
      !attribute(attributes.lookup<int>(".sculpt_face_set",bke::AttrDomain::Face),mesh.faces_num))
    return false;
  if (r_allocations) {
    std::sort(allocation_keys.begin(),allocation_keys.end());
    r_allocations->occurrences=allocation_keys.size();
    for (size_t j=1;j<allocation_keys.size();++j)
      r_allocations->duplicates+=allocation_keys[j]==allocation_keys[j-1];
  }
  return !compare || cursor == bytes.size();
}

/* Only the verified original install may switch the disposable modifier
 * from the seed oracle to the carry target. Worker threads can observe
 * this flag, but it never grants ownership of any allocation. */
static std::atomic<bool> rc2_live_target_active{false};

bool multires_rc2_live_target_active()
{
  return rc2_live_target_active.load(std::memory_order_acquire);
}

/* D4D6A-D native original exchange rehearsal, plus the explicitly
 * separate D4D7 disposable committed lane. Normal Q08B0 still refuses.
 * A committed fixture can be saved only after the actual rebuild succeeds. */
bool multires_rc2_original_rehearsal(Object &object, Depsgraph *depsgraph, Main *bmain)
{
  const bool publish=depsgraph && bmain;
  const char *publication=std::getenv("BSE_RC2_LIVE_PUBLISH");
  if (bool(depsgraph)!=bool(bmain) ||
      (publish && (!publication || std::strcmp(publication,"1")!=0 ||
                   multires_rc2_live_target_active()))) return false;
  const double start=publish ? BLI_time_now_seconds() : 0.0;
  bool installed=false;
  const auto fatal=[](const char *reason) {
    std::fprintf(stderr,"[STABLE01_RC2_LIVE_FATAL] reason=%s authority=0\n",reason);
    std::fflush(stderr);
    std::abort();
  };
  const auto fail=[](const char *reason) {
    std::printf("[STABLE01_RC2_ORIGINAL_REHEARSAL_OUTER_REFUSED] reason=%s authority=0\n",reason);
    std::fflush(stdout);
    return false;
  };
  const char *phase=std::getenv("BSE_RC2_IO_PHASE");
  const char *enable=std::getenv("BSE_RC2_ORIGINAL_REHEARSAL");
  const char *case_env=std::getenv("BSE_RC2_PENDING_CASE");
  if (!G.background || !BLI_thread_is_main() || !phase || std::strcmp(phase,"q09_pending")!=0 ||
      !enable || std::strcmp(enable,"1")!=0 || !case_env ||
      (std::strcmp(case_env,"0")!=0 && std::strcmp(case_env,"1")!=0 &&
       std::strcmp(case_env,"3")!=0 && std::strcmp(case_env,"4")!=0) ||
      object.type!=OB_MESH || object.mode!=OB_MODE_SCULPT || !object.data ||
      DEG_is_evaluated_id(&object.id) || object.id.lib || object.id.override_library ||
      std::strcmp(object.id.name+2,"RC2_RESIDUAL_IO_SOURCE")!=0 ||
      !object.modifiers.is_single() || multires_publication_recovery_required(object))
    return fail("scope");
  using namespace bke::multires_journal;
  /* This diagnostic must not hold a session-owned gate across depsgraph
   * replacement. The publication lane only admits the default unbound
   * background gate, not a real production lease. */
  auto *gate=multires_native_boundary_gate(&object);
  if (publish && gate) return fail("publication_gate_lifetime");
  UnboundNativeBoundary boundary(gate);
  if (!boundary) return fail("mutation_gate");
  Mesh *mesh=id_cast<Mesh *>(object.data);
  if (!mesh || DEG_is_evaluated_id(&mesh->id) || ID_REAL_USERS(&mesh->id)!=1 ||
      mesh->id.lib || mesh->id.override_library || mesh->key ||
      CustomData_external_test(&mesh->corner_data,CD_MDISPS)) return fail("owner");
  MultiresModifierData *mmd=nullptr;
  for (ModifierData &md:object.modifiers)
    if (md.type==eModifierType_Multires) mmd=reinterpret_cast<MultiresModifierData *>(&md);
  SculptSession *ss=object.runtime->sculpt_session;
  auto *pbvh=bke::object::pbvh_get(object);
  if (!mmd || !ss || !pbvh || pbvh->type()!=bke::pbvh::Type::Grids ||
      std::strcmp(mmd->modifier.name,"RC2_Q09_CORRECTED_FIXTURE")!=0 ||
      ss->multires_modifier!=mmd || !ss->multires_ccg_view_valid() ||
      ss->cache || ss->filter_cache || ss->expand_cache || !ss->needs_flush_to_id ||
      !ss->subdiv_ccg) return fail("session");
  SubdivCCG &ccg=*ss->subdiv_ccg;
  if (!ccg.dirty.coords || ccg.dirty.masks || ccg.dirty.hidden || !ccg.subdiv)
    return fail("pending");
  const auto owner=ss->multires_owner.key();
  if (!owner.valid() || owner.mesh!=mesh->id.session_uid ||
      owner.modifier!=mmd->modifier.persistent_uid) return fail("owner_key");
  const auto epoch=ss->multires_owner.epoch(),view=ss->multires_owner.view();
  const auto revisions=pbvh->channel_revisions();
  const auto observations=mesh->runtime->multires_master_writes.correction_observations();
  if (revisions.exhausted) return fail("revisions");
  try {
    int layers=0,axis=0,low=0;
    bke::multires_layer_residual::CorrectionState prior;
    if (!multires_rc2_prior_correction_preflight(*mesh,*mmd,ccg,layers,axis,low,&prior))
      return fail("prior");
    std::vector<unsigned char> bytes;
    RC2MasterAllocationCensus allocations;
    if (!multires_rc2_carry_geometry_witness(*mesh,*mmd,ccg,bytes,false,nullptr,&allocations) ||
        !allocations.complete || allocations.duplicates || !allocations.occurrences)
      return fail("master_witness");
    uint64_t changed=0,pages=0,revoked=0,mismatch=0,protected_mismatch=0;
    std::unique_ptr<RC2OwnedCarryProposal> proposal;
    const char *result=multires_rc2_second_stroke_trial_impl(
        *mesh,*mmd,ccg,prior,changed,pages,revoked,mismatch,protected_mismatch,false,proposal);
    if ((std::strcmp(result,"EXACT_PRIVATE")!=0 && std::strcmp(result,"EXACT_PRIVATE_LOW")!=0) ||
        !proposal || mismatch || protected_mismatch)
      return fail("solver");
    if (!multires_rc2_owned_carry_verify(*mesh,*mmd,ccg,*proposal))
      return fail("owned_verify");
    std::printf("[STABLE01_RC2_REHEARSAL_STAGE] stage=OWNED_VERIFIED authority=0\n");
    std::fflush(stdout);
    /* The Q09 producer intentionally writes raw pending positions without
     * a brush journal. Reject a nonempty footprint here; do not pretend
     * to restore an arbitrary journal or a previously armed coverage proof. */
    const auto empty_footprint=[](const SculptSession &session,const SubdivCCG &grid) {
      const auto all_clear=[](const auto &flags) {
        for (int64_t j=0;j<flags.size();++j) if (flags[j]) return false;
        return true;
      };
      const auto &cs=session.change_set;
      return grid.sculpt_dirty_position_grids.is_empty() &&
          !grid.sculpt_seam_footprint_invalid &&
          all_clear(grid.sculpt_dirty_position_grid_flags) &&
          all_clear(grid.sculpt_dirty_position_sample_flags) &&
          cs.position_grids.is_empty() && !cs.positions_full && !cs.masks_full &&
          !cs.visibility_full && !cs.face_sets_full && !cs.topology_changed &&
          all_clear(cs.mask_grids) && all_clear(cs.visibility_grids) &&
          all_clear(cs.face_set_grids) && all_clear(cs.color_grids);
    };
    std::vector<float3> target, expected_normals, baseline_positions, baseline_normals;
    std::vector<int> perf_old_term_corners;
    std::vector<unsigned char> companion, forward_bytes, reverse_bytes;
    bke::subdiv::MultiresReaderObservation old_reader;
    if (publish) {
      const auto *active=bke::multires_layers::active(*mmd);
      if (!active || !bke::subdiv::displacement_observe_multires_readers_rc2(
              *ccg.subdiv,*mesh,*mmd,*active,old_reader,true) ||
          !old_reader.registered || !old_reader.complete || !old_reader.generation ||
          !multires_rc2_carry_geometry_witness(*mesh,*mmd,ccg,companion,false,nullptr,nullptr,true))
        return fail("publication_preflight");
      if (!empty_footprint(*ss,ccg)) return fail("pending_footprint_not_empty");
      if (!bke::multires_layers::axis_stage_valid(*active) ||
          !bke::multires_layers::residual_stage_valid(*active)) return fail("old_term_extent");
      for (int j=0;j<active->axis_stage_num;++j)
        perf_old_term_corners.push_back(active->axis_stage[j].corner_id);
      for (int j=0;j<active->residual_stage_num;++j)
        perf_old_term_corners.push_back(active->residual_stage[j].corner_id);
      target.assign(ccg.positions.begin(),ccg.positions.end());
      /* The original pending view contains edited positions, not the
       * clean old master surface. Capture a separate reference and the
       * unchanged master/view witness excluding only pending positions.
       * Keep mask/visibility and allocation identities in that witness. */
      if (!multires_rc2_carry_geometry_witness(
              *mesh,*mmd,ccg,reverse_bytes,false,nullptr,nullptr,false,true))
        return fail("reverse_witness");
      {
        auto baseline=multires_perf06_full_reference(*mesh,*mmd,ccg,nullptr,{},{},{},true);
        if (!baseline || baseline->positions.size()!=ccg.positions.size() ||
            baseline->normals.size()!=baseline->positions.size())
          return fail("reverse_reference");
        baseline_positions.assign(baseline->positions.begin(),baseline->positions.end());
        baseline_normals.assign(baseline->normals.begin(),baseline->normals.end());
        if (ccg.normals.size()!=baseline->normals.size()) return fail("pending_normal_extent");
        for (int64_t j=0;j<ccg.normals.size();++j)
          if (!bke::multires_reconstruction_audit::finite_exact(ccg.normals[j],baseline_normals[j]))
            return fail("pending_normal_reference");
      }
      /* The committed proposal must be identical to the already emitted
       * candidate, not a separately accepted numerical solution. */
      std::vector<uint32_t> words;
      const char *packet_path=std::getenv("BSE_RC2_CARRY_EXPORT");
      if (!packet_path || !*packet_path ||
          !multires_rc2_make_carry_packet(*mmd,ccg,*proposal,prior,words))
        return fail("publication_packet");
      std::ifstream in(packet_path,std::ios::binary);
      if (!in) return fail("publication_packet_open");
      for (uint32_t word:words) {
        unsigned char b[4];
        if (!in.read(reinterpret_cast<char *>(b),4) ||
            (uint32_t(b[0])|(uint32_t(b[1])<<8)|(uint32_t(b[2])<<16)|(uint32_t(b[3])<<24))!=word)
          return fail("publication_packet_mismatch");
      }
      if (in.peek()!=std::char_traits<char>::eof()) return fail("publication_packet_extent");
    }
    const auto owner_uid=mmd->modifier.persistent_uid;
    const auto layer_uid=proposal->uid;
    const double shadow_start=publish?BLI_time_now_seconds():0.0;
    auto cow=publish?RC2HighPageShadow::prepare(*mmd,*proposal):nullptr;
    double cow_ms=publish?(BLI_time_now_seconds()-shadow_start)*1000.0:0.0;
    bool cow_ok=bool(cow);
    RC2OriginalExchange retained;
    const bool restored=multires_rc2_prepare_original_slots(
        *mmd,*proposal,mesh,&ccg,publish?&expected_normals:nullptr,publish?&retained:nullptr);
    installed=publish && restored;
    const bool boundary_ok=object.data==&mesh->id && object.runtime->sculpt_session==ss &&
        ss->subdiv_ccg==&ccg && ss->multires_ccg_view_valid() && ss->multires_modifier==mmd &&
        ss->multires_owner.key()==owner && ss->multires_owner.epoch()==epoch &&
        ss->multires_owner.view()==view && bke::object::pbvh_get(object)==pbvh &&
        ss->needs_flush_to_id && ccg.dirty.coords && !ccg.dirty.masks && !ccg.dirty.hidden;
    if (installed) {
      const auto after_observations=mesh->runtime->multires_master_writes.correction_observations();
      bool observed=after_observations[2].token!=observations[2].token &&
                    after_observations[2].usable_private();
      for (size_t j=0;j<observations.size();++j)
        if (j!=2) observed &= after_observations[j]==observations[j];
      if (!observed || !boundary_ok || pbvh->channel_revisions().channel!=revisions.channel ||
          expected_normals.size()!=target.size() ||
          !multires_rc2_carry_geometry_witness(*mesh,*mmd,ccg,companion,true,nullptr,nullptr,true) ||
          !multires_rc2_carry_geometry_witness(*mesh,*mmd,ccg,forward_bytes,false))
        fatal("installed_witness");
      /* No geometry writer has consumed the native pending footprint yet.
       * The original master now reconstructs the exact target. Consume the
       * journal through its existing successful-publication clear helper.
       * Leave the memfile dirty flag to the normal save/Undo lifecycle. */
      const double prepared_ms=std::max(0.0,(BLI_time_now_seconds()-start)*1000.0-cow_ms);
      const uint64_t changed_high_bytes=pages*uint64_t(ccg.grid_area)*sizeof(float[3]);
      const double rebuild_start=BLI_time_now_seconds();
      ccg.dirty.coords=false;
      multires_sculpt_changes_clear(*ss,*pbvh);
      if (ccg.dirty.coords || ccg.dirty.masks || ccg.dirty.hidden ||
          !ccg.sculpt_dirty_position_grids.is_empty() ||
          !ss->change_set.position_grids.is_empty() || ss->change_set.positions_full)
        fatal("journal_clear");
      bool still_registered=false,complete=false;
      if (!multires_force_sculpt_rebuild(&object) ||
          !object.runtime->sculpt_session || object.runtime->sculpt_session->pbvh ||
          !bke::subdiv::displacement_reader_generation_rc2(
              old_reader.generation,still_registered,complete) || !still_registered || !complete)
        fatal("retire_pbvh");
      /* Never use the old ss, pbvh, ccg or layer pointers beyond this
       * point. Reacquire from the original owner after graph evaluation. */
      if (rc2_live_target_active.exchange(true,std::memory_order_acq_rel))
        fatal("target_already_active");
      DEG_id_tag_update(&object.id,ID_RECALC_GEOMETRY);
      BKE_scene_graph_evaluated_ensure(depsgraph,bmain);
      BKE_sculpt_update_object_for_edit(depsgraph,&object,false);
      if (object.data!=&mesh->id || !object.modifiers.is_single()) fatal("owner_replaced");
      MultiresModifierData *next_mmd=nullptr;
      for (ModifierData &md:object.modifiers)
        if (md.type==eModifierType_Multires) next_mmd=reinterpret_cast<MultiresModifierData *>(&md);
      auto *next_ss=object.runtime->sculpt_session;
      auto *next_pbvh=bke::object::pbvh_get(object);
      if (!next_mmd || next_mmd->modifier.persistent_uid!=owner_uid ||
          !next_ss || !next_pbvh || next_pbvh->type()!=bke::pbvh::Type::Grids ||
          !next_ss->multires_ccg_view_valid() || next_ss->multires_modifier!=next_mmd ||
          !next_ss->subdiv_ccg) fatal("rebuilt_session");
      auto &next=*next_ss->subdiv_ccg;
      auto *next_layer=bke::multires_layers::active(*next_mmd);
      bke::subdiv::MultiresReaderObservation next_reader;
      if (!next_layer || next_layer->sculpt_uid!=layer_uid || !next.subdiv ||
          next.dirty.coords || next.dirty.masks || next.dirty.hidden ||
          next.positions.size()!=int64_t(target.size()) || next.normals.size()!=next.positions.size() ||
          !bke::subdiv::displacement_observe_multires_readers_rc2(
              *next.subdiv,*mesh,*next_mmd,*next_layer,next_reader,true) ||
          !next_reader.registered || !next_reader.complete ||
          next_reader.generation==old_reader.generation ||
          !bke::subdiv::displacement_reader_generation_rc2(
              old_reader.generation,still_registered,complete) || still_registered || !complete)
        fatal("rebuilt_reader");
      using bke::multires_reconstruction_audit::finite_exact;
      uint64_t position_diff=0,normal_diff=0;
      for (int64_t j=0;j<next.positions.size();++j) {
        position_diff+=!finite_exact(next.positions[j],target[j]);
        normal_diff+=!finite_exact(next.normals[j],expected_normals[j]);
      }
      if (position_diff || normal_diff ||
          !multires_rc2_carry_geometry_witness(*mesh,*next_mmd,next,companion,true,nullptr,nullptr,true) ||
          !multires_rc2_carry_geometry_witness(*mesh,*next_mmd,next,forward_bytes,true))
        fatal("rebuilt_exactness");
      /* Resolve only fresh original slots after retirement. The escrow's
       * expected identities refer to the installed NEW allocations; its
       * alternate allocations are still the OLD payloads. Do not write. */
      if (!next_layer->disps || !next_mmd->sculpt_corner_ids ||
          next_mmd->sculpt_corner_ids_num!=proposal->grids ||
          next_layer->grids_num!=proposal->grids || next_layer->level!=proposal->level ||
          next_mmd->totlvl!=proposal->level ||
          next_layer->axis_stage_num!=retained.next_axis_count ||
          next_layer->residual_stage_num!=retained.next_low_count ||
          next_reader.bindings!=1 || !next_reader.matching.empty() ||
          next_reader.same_mesh || next_reader.same_modifier || next_reader.self_matches ||
          retained.pages.size()!=pages || retained.pages.ready() ||
          retained.axis.ready() || retained.low.ready())
        fatal("escrow_admission");
      const auto resolve_page=[&](uint64_t key) -> RC2OriginalExchange::Grid ** {
        for (const auto &page:proposal->pages) {
          if (uint64_t(page.corner)==key && page.grid>=0 && page.grid<proposal->grids &&
              next_mmd->sculpt_corner_ids[page.grid]==page.corner)
            return &next_layer->disps[page.grid].disps;
        }
        return nullptr;
      };
      const auto resolve_axis=[&](uint64_t key) -> MultiresLayerAxisStage ** {
        return key==0 ? &next_layer->axis_stage : nullptr;
      };
      const auto resolve_low=[&](uint64_t key) -> MultiresLayerResidualStage ** {
        return key==0 ? &next_layer->residual_stage : nullptr;
      };
      const auto rebind_without_store=[](auto &exchange,const auto &resolve) {
        if (!exchange.size()) return true;
        if (exchange.ready() ||
            exchange.rebind([&](uint64_t key) -> decltype(resolve(key)) { return nullptr; }) ||
            exchange.ready() || !exchange.rebind(resolve) || !exchange.ready())
          return false;
        exchange.release_binding();
        return !exchange.ready();
      };
      if (!rebind_without_store(retained.pages,resolve_page) ||
          !rebind_without_store(retained.axis,resolve_axis) ||
          !rebind_without_store(retained.low,resolve_low) ||
          !multires_rc2_carry_geometry_witness(*mesh,*next_mmd,next,forward_bytes,true))
        fatal("escrow_rebind");
      std::printf("[STABLE01_RC2_LIVE_ESCROW] result=REBOUND_NO_STORE pages=%llu "
                  "stale_refused=1 released=1 master_diff=0 authority=0\n",
                  static_cast<unsigned long long>(retained.pages.size()));
      /* D4D8A1/A2/A4-clean: deliberately reverse a fully qualified
       * publication and rebuild the clean prior master, then install
       * exactly the same allocations again. Between them restore only
       * the synthetic input with an originally empty footprint. No real
       * brush journal or arbitrary failure recovery; abort on mismatch. */
      const double first_rebuild_ms=(BLI_time_now_seconds()-rebuild_start)*1000.0;
      if (cow_ok) {
        const double tick=BLI_time_now_seconds();
        try {cow_ok=cow->matches(*next_mmd,cow->after);}
        catch (...) {cow_ok=false;}
        cow_ms+=(BLI_time_now_seconds()-tick)*1000.0;
      }
      RC2RegionalPatch regional_patch;
      multires_rc2_perf_shadow(*mesh,*next_mmd,next,*next_pbvh,
                              *proposal,perf_old_term_corners,baseline_positions,baseline_normals,
                              regional_patch);
      if (!multires_rc2_carry_geometry_witness(*mesh,*next_mmd,next,forward_bytes,true))
        fatal("perf_shadow_master");
      const double cycle_start=BLI_time_now_seconds();
      const double cycle_cow_ms=cow_ms;
      uint64_t generation=next_reader.generation;
      int alternate_axis=retained.old_axis_count;
      int alternate_low=retained.old_low_count;
      const char *keep_env=std::getenv("BSE_RC2_KEEP_REVERSE_VIEW");
      const bool keep_reverse=keep_env && std::strcmp(keep_env,"1")==0;
      std::vector<float3> raw_witness_scratch;
      for (const bool redo : {false,true}) {
        const double transition_start=BLI_time_now_seconds();
        if (object.data!=&mesh->id || !object.modifiers.is_single())
          fatal("reverse_owner");
        MultiresModifierData *current_mmd=nullptr;
        for (ModifierData &md:object.modifiers)
          if (md.type==eModifierType_Multires) current_mmd=reinterpret_cast<MultiresModifierData *>(&md);
        auto *current_ss=object.runtime->sculpt_session;
        auto *current_pbvh=bke::object::pbvh_get(object);
        if (!current_mmd || current_mmd->modifier.persistent_uid!=owner_uid ||
            !current_ss || !current_pbvh || current_pbvh->type()!=bke::pbvh::Type::Grids ||
            !current_ss->multires_ccg_view_valid() || current_ss->multires_modifier!=current_mmd ||
            !current_ss->subdiv_ccg || current_ss->cache || current_ss->filter_cache ||
            current_ss->expand_cache)
          fatal("reverse_session");
        auto &current=*current_ss->subdiv_ccg;
        auto *current_layer=bke::multires_layers::active(*current_mmd);
        const int expected_axis=redo ? retained.old_axis_count : retained.next_axis_count;
        const int expected_low=redo ? retained.old_low_count : retained.next_low_count;
        bke::subdiv::MultiresReaderObservation before;
        if (!current_layer || current_layer->sculpt_uid!=layer_uid ||
            !current_layer->disps || !current_mmd->sculpt_corner_ids ||
            current_mmd->sculpt_corner_ids_num!=proposal->grids ||
            current_layer->grids_num!=proposal->grids || current_layer->level!=proposal->level ||
            current_mmd->totlvl!=proposal->level || current_layer->axis_stage_num!=expected_axis ||
            current_layer->residual_stage_num!=expected_low ||
            current.dirty.coords!=redo || (redo && !current_ss->needs_flush_to_id) ||
            current.dirty.masks || current.dirty.hidden || !empty_footprint(*current_ss,current) ||
            !current.subdiv ||
            !bke::subdiv::displacement_observe_multires_readers_rc2(
                *current.subdiv,*mesh,*current_mmd,*current_layer,before,true) ||
            !before.registered || !before.complete || before.generation!=generation ||
            before.bindings!=1 || !before.matching.empty() || before.same_mesh ||
            before.same_modifier || before.self_matches ||
            !multires_rc2_carry_geometry_witness(*mesh,*current_mmd,current,
                redo?bytes:forward_bytes,true))
          fatal("reverse_admission");
        const auto page_slot=[&](uint64_t key) -> RC2OriginalExchange::Grid ** {
          for (const auto &page:proposal->pages)
            if (uint64_t(page.corner)==key && page.grid>=0 && page.grid<proposal->grids &&
                current_mmd->sculpt_corner_ids[page.grid]==page.corner)
              return &current_layer->disps[page.grid].disps;
          return nullptr;
        };
        const auto axis_slot=[&](uint64_t key) -> MultiresLayerAxisStage ** {
          return key==0 ? &current_layer->axis_stage : nullptr;
        };
        const auto low_slot=[&](uint64_t key) -> MultiresLayerResidualStage ** {
          return key==0 ? &current_layer->residual_stage : nullptr;
        };
        if (!retained.pages.rebind(page_slot) ||
            (retained.axis.size() && !retained.axis.rebind(axis_slot)) ||
            (retained.low.size() && !retained.low.rebind(low_slot)) ||
            !retained.pages.ready() || (retained.axis.size() && !retained.axis.ready()) ||
            (retained.low.size() && !retained.low.ready()))
          fatal("reverse_bind");
        const auto prior_writes=mesh->runtime->multires_master_writes.correction_observations();
        mesh->runtime->multires_master_writes.before_layer_payload_write();
        retained.pages.exchange_unchecked();
        if (retained.axis.size()) retained.axis.exchange_unchecked();
        if (retained.low.size()) retained.low.exchange_unchecked();
        std::swap(current_layer->axis_stage_num,alternate_axis);
        std::swap(current_layer->residual_stage_num,alternate_low);
        bke::multires_layers::payload_index_invalidate(current_layer);
        bke::multires_layers::weight_hot_delta_cache_invalidate(current_layer);
        const auto after_writes=mesh->runtime->multires_master_writes.correction_observations();
        bool observed_write=after_writes[2].token!=prior_writes[2].token &&
                            after_writes[2].usable_private();
        for (size_t j=0;j<prior_writes.size();++j)
          if (j!=2) observed_write &= after_writes[j]==prior_writes[j];
        if (!observed_write || !retained.pages.ready() ||
            (retained.axis.size() && !retained.axis.ready()) ||
            (retained.low.size() && !retained.low.ready()) ||
            !bke::multires_layers::axis_stage_valid(*current_layer) ||
            !bke::multires_layers::residual_stage_valid(*current_layer))
          fatal("reverse_store");
        retained.pages.release_binding();
        retained.axis.release_binding();
        retained.low.release_binding();
        if (redo) {
          if (!multires_rc2_carry_geometry_witness(*mesh,*current_mmd,current,forward_bytes,true))
            fatal("pending_reinstall_witness");
          current.dirty.coords=false;
          multires_sculpt_changes_clear(*current_ss,*current_pbvh);
          if (!empty_footprint(*current_ss,current) || current.dirty.coords ||
              current.dirty.masks || current.dirty.hidden)
            fatal("pending_reinstall_clear");
        }
        bool applied=false;
        if (!multires_rc2_regional_apply(object,*depsgraph,current,*current_pbvh,regional_patch,
                                        redo?target:baseline_positions,
                                        redo?expected_normals:baseline_normals,redo,applied))
          fatal("regional_apply");
        if (!empty_footprint(*current_ss,current) ||
            !multires_rc2_carry_geometry_witness(*mesh,*current_mmd,current,
                redo?forward_bytes:reverse_bytes,true,nullptr,nullptr,false,!redo))
          fatal("regional_apply_witness");
        if (!multires_rc2_preserve_view(*mesh,*current_mmd,object,current,*current_pbvh,
                                        regional_patch,raw_witness_scratch,applied,redo,generation))
          fatal("view_rebind");
        if (!multires_rc2_carry_geometry_witness(*mesh,*current_mmd,current,
                redo?forward_bytes:reverse_bytes,true,nullptr,nullptr,false,!redo))
          fatal("view_rebind_witness");
        /* C4: only the intermediate reverse can stay in the same view.
         * The enclosing background fixture owns the serialized interval,
         * and the next step replays its synthetic pending input in-place.
         * No graph evaluation, save, mode switch or external consumer
         * may intervene. Final reinstall ALWAYS synchronizes the graph.
         * An unadmitted rebind keeps the established full path. */
        const bool kept=keep_reverse && !redo && applied && generation!=before.generation;
        raw_witness_scratch.clear();
        /* Do not retain capacity across a depsgraph rebuild or outside
         * this disposable pair, even on a conservative fallback. */
        if (!kept) std::vector<float3>().swap(raw_witness_scratch);
        double retire_ms=0, graph_ms=0, sculpt_ms=0;
        const double retire_start=BLI_time_now_seconds();
        if (kept) {
          if (!bke::subdiv::displacement_reader_generation_rc2(
                  before.generation,still_registered,complete) || still_registered || !complete ||
              !bke::subdiv::displacement_reader_generation_rc2(
                  generation,still_registered,complete) || !still_registered || !complete ||
              object.runtime->sculpt_session!=current_ss ||
              current_ss->subdiv_ccg!=&current ||
              bke::object::pbvh_get(object)!=current_pbvh ||
              !current_ss->multires_ccg_view_valid() || !empty_footprint(*current_ss,current))
            fatal("keep_reverse_admission");
        }
        else if (!multires_force_sculpt_rebuild(&object) ||
                 !object.runtime->sculpt_session || object.runtime->sculpt_session->pbvh ||
                 !bke::subdiv::displacement_reader_generation_rc2(
                     generation,still_registered,complete) || !still_registered || !complete)
          fatal("reverse_retire");
        if (!kept) retire_ms=(BLI_time_now_seconds()-retire_start)*1000.0;
        if (rc2_live_target_active.exchange(redo,std::memory_order_acq_rel)==redo)
          fatal("reverse_target_state");
        if (!kept) {
          const double graph_start=BLI_time_now_seconds();
          DEG_id_tag_update(&object.id,ID_RECALC_GEOMETRY);
          BKE_scene_graph_evaluated_ensure(depsgraph,bmain);
          const double sculpt_start=BLI_time_now_seconds();
          graph_ms=(sculpt_start-graph_start)*1000.0;
          BKE_sculpt_update_object_for_edit(depsgraph,&object,false);
          sculpt_ms=(BLI_time_now_seconds()-sculpt_start)*1000.0;
        }
        const double verify_start=BLI_time_now_seconds();
        /* No dereference of retired current pointers on the full route. */
        if (object.data!=&mesh->id || !object.modifiers.is_single())
          fatal("reverse_rebuilt_owner");
        MultiresModifierData *rebuilt_mmd=nullptr;
        for (ModifierData &md:object.modifiers)
          if (md.type==eModifierType_Multires) rebuilt_mmd=reinterpret_cast<MultiresModifierData *>(&md);
        auto *rebuilt_ss=object.runtime->sculpt_session;
        auto *rebuilt_pbvh=bke::object::pbvh_get(object);
        if (!rebuilt_mmd || rebuilt_mmd->modifier.persistent_uid!=owner_uid ||
            !rebuilt_ss || !rebuilt_pbvh || rebuilt_pbvh->type()!=bke::pbvh::Type::Grids ||
            !rebuilt_ss->multires_ccg_view_valid() || rebuilt_ss->multires_modifier!=rebuilt_mmd ||
            !rebuilt_ss->subdiv_ccg)
          fatal("reverse_rebuilt_session");
        auto &rebuilt=*rebuilt_ss->subdiv_ccg;
        const auto *rebuilt_layer=bke::multires_layers::active(*rebuilt_mmd);
        bke::subdiv::MultiresReaderObservation reader;
        const auto &wanted_positions=redo ? target : baseline_positions;
        const auto &wanted_normals=redo ? expected_normals : baseline_normals;
        if (!rebuilt_layer || rebuilt_layer->sculpt_uid!=layer_uid ||
            !rebuilt.subdiv || rebuilt.dirty.coords || rebuilt.dirty.masks || rebuilt.dirty.hidden ||
            !rebuilt.sculpt_dirty_position_grids.is_empty() ||
            !rebuilt_ss->change_set.position_grids.is_empty() || rebuilt_ss->change_set.positions_full ||
            rebuilt.positions.size()!=int64_t(wanted_positions.size()) ||
            rebuilt.normals.size()!=int64_t(wanted_normals.size()) ||
            !bke::subdiv::displacement_observe_multires_readers_rc2(
                *rebuilt.subdiv,*mesh,*rebuilt_mmd,*rebuilt_layer,reader,true) ||
            !reader.registered || !reader.complete || !reader.generation ||
            reader.bindings!=1 || !reader.matching.empty() || reader.self_matches ||
            reader.same_mesh || reader.same_modifier ||
            (kept ? reader.generation!=generation : reader.generation==generation) ||
            !bke::subdiv::displacement_reader_generation_rc2(
                generation,still_registered,complete) || still_registered!=kept || !complete)
          fatal("reverse_rebuilt_reader");
        if (kept && (rebuilt_ss!=current_ss || rebuilt_pbvh!=current_pbvh ||
                     &rebuilt!=&current || rebuilt_mmd!=current_mmd))
          fatal("keep_reverse_identity");
        for (int64_t j=0;j<rebuilt.positions.size();++j)
          if (!finite_exact(rebuilt.positions[j],wanted_positions[j]) ||
              !finite_exact(rebuilt.normals[j],wanted_normals[j]))
            fatal("reverse_surface");
        if (!multires_rc2_carry_geometry_witness(*mesh,*rebuilt_mmd,rebuilt,
                redo?forward_bytes:reverse_bytes,true,nullptr,nullptr,false,!redo) ||
            !multires_rc2_carry_geometry_witness(*mesh,*rebuilt_mmd,rebuilt,companion,
                true,nullptr,nullptr,true))
          fatal("reverse_master");
        if (cow_ok) {
          const double tick=BLI_time_now_seconds();
          try {cow_ok=cow->matches(*rebuilt_mmd,redo?cow->after:cow->before);}
          catch (...) {cow_ok=false;}
          cow_ms+=(BLI_time_now_seconds()-tick)*1000.0;
        }
        const double verify_ms=(BLI_time_now_seconds()-verify_start)*1000.0;
        generation=reader.generation;
        std::printf("[STABLE01_RC2_REBUILD_COST] phase=%s route=%s retire_ms=%.6f "
                    "graph_ms=%.6f sculpt_ms=%.6f verify_ms=%.6f authority=0\n",
                    redo?"REINSTALL":"REVERSE",kept?"SAME_VIEW":"FULL_REBUILD",
                    retire_ms,graph_ms,sculpt_ms,verify_ms);
        std::printf("[STABLE01_RC2_LIVE_REVERSAL] result=%s pages=%llu samples=%llu "
                    "old_retired=1 pbvh_rebuilt=%d positions_diff=0 normals_diff=0 "
                    "master_diff=0 companions_diff=0 journal_clean=1 authority=0\n",
                    redo?"REINSTALLED":"RESTORED",
                    static_cast<unsigned long long>(retained.pages.size()),
                    static_cast<unsigned long long>(wanted_positions.size()),int(!kept));
        std::printf("[STABLE01_RC2_TRANSITION] phase=%s requested_keep=%d route=%s "
                    "reader_generation=%llu elapsed_ms=%.6f authority=0\n",
                    redo?"REINSTALL":"REVERSE",int(keep_reverse && !redo),
                    kept?"SAME_VIEW":"FULL_REBUILD",
                    static_cast<unsigned long long>(generation),
                    (BLI_time_now_seconds()-transition_start)*1000.0);
        std::fflush(stdout);
        if (!redo) {
          if (!empty_footprint(*rebuilt_ss,rebuilt)) fatal("pending_replay_footprint");
          uint64_t changed_again=0;
          for (int64_t j=0;j<rebuilt.positions.size();++j) {
            if (!finite_exact(rebuilt.positions[j],target[j])) {
              rebuilt.positions[j]=target[j];
              ++changed_again;
            }
          }
          rebuilt.dirty.coords=true;
          rebuilt_ss->needs_flush_to_id=true;
          if (!changed_again || changed_again!=changed ||
              !empty_footprint(*rebuilt_ss,rebuilt) ||
              !multires_rc2_carry_geometry_witness(*mesh,*rebuilt_mmd,rebuilt,bytes,true))
            fatal("pending_replay_exactness");
          std::printf("[STABLE01_RC2_LIVE_PENDING_REPLAY] result=MATCH samples=%llu changed=%llu "
                      "master_diff=0 pending=1 journal_empty=1 scope=SYNTHETIC_NO_BRUSH authority=0\n",
                      static_cast<unsigned long long>(target.size()),
                      static_cast<unsigned long long>(changed_again));
          std::fflush(stdout);
        }
      }
      std::printf("[STABLE01_RC2_LIVE_REVERSAL_METRICS] cycle_ms=%.6f scope=DIAGNOSTIC authority=0\n",
                  std::max(0.0,(BLI_time_now_seconds()-cycle_start)*1000.0-
                      (cow_ms-cycle_cow_ms)));
      std::printf("[STABLE01_RC2_COW_SHADOW] result=%s grids=%llu changed=%llu shared=%llu "
                  "copied_bytes=%llu allocated_nodes=%llu shadow_ms=%.6f authority=0\n",
                  cow_ok?"MATCH":"REFUSED",
                  static_cast<unsigned long long>(cow?cow->grids:0),
                  static_cast<unsigned long long>(cow?cow->changed:0),
                  static_cast<unsigned long long>(cow?cow->shared:0),
                  static_cast<unsigned long long>(cow?cow->copied:0),
                  static_cast<unsigned long long>(cow?cow->nodes:0),cow_ms);
      cow.reset();
      /* Reacquire the final native view; all former generation pointers
       * are invalid. The detached optimization cannot affect publication. */
      MultiresModifierData *final_mmd=nullptr;
      for (ModifierData &md:object.modifiers)
        if (md.type==eModifierType_Multires) final_mmd=reinterpret_cast<MultiresModifierData *>(&md);
      auto *final_ss=object.runtime->sculpt_session;
      auto *final_pbvh=bke::object::pbvh_get(object);
      if (!final_mmd || final_mmd->modifier.persistent_uid!=owner_uid ||
          !final_ss || !final_pbvh || !final_ss->subdiv_ccg ||
          !final_ss->multires_ccg_view_valid() ||
          final_ss->multires_modifier!=final_mmd ||
          final_pbvh->type()!=bke::pbvh::Type::Grids)
        fatal("perf_shadow_owner");
      if (!multires_rc2_carry_geometry_witness(*mesh,*final_mmd,*final_ss->subdiv_ccg,
                                              forward_bytes,true))
        fatal("final_master_witness");
      std::printf("[STABLE01_RC2_LIVE_METRICS] prepared_ms=%.6f rebuild_ms=%.6f "
                  "changed_high_bytes=%llu layer_write_observed=1 scope=DIAGNOSTIC authority=0\n",
                  prepared_ms,first_rebuild_ms,
                  static_cast<unsigned long long>(changed_high_bytes));
      std::printf("[STABLE01_RC2_LIVE_PUBLISH] result=COMMITTED pages=%llu samples=%llu "
                  "packet_exact=1 old_retired=1 pbvh_rebuilt=1 journal_cleared=1 "
                  "positions_diff=0 normals_diff=0 master_diff=0 companions_diff=0 "
                  "scope=DISPOSABLE_SYNTHETIC authority=0\n",
                  static_cast<unsigned long long>(pages),static_cast<unsigned long long>(target.size()));
      std::fflush(stdout);
      return true;
    }
    if (!boundary_ok || pbvh->channel_revisions().channel!=revisions.channel ||
        mesh->runtime->multires_master_writes.correction_observations()!=observations ||
        !multires_rc2_carry_geometry_witness(*mesh,*mmd,ccg,bytes,true)) {
      std::fprintf(stderr,"[STABLE01_RC2_ORIGINAL_REHEARSAL_FATAL] reason=outer_witness authority=0\n");
      std::fflush(stderr);
      std::abort();
    }
    if (!restored) return fail("exchange_refused");
    std::printf("[STABLE01_RC2_ORIGINAL_REHEARSAL_END] result=MATCH pending=1 "
                "master_diff=0 live_diff=0 pbvh_same=1 revisions_same=1 authority=0\n");
    std::fflush(stdout);
    return true;
  }
  catch (...) {
    if (installed) fatal("post_install_exception");
    return fail("exception");
  }
}

/* D4D6F: explicitly disposable materialized companion fixture. Seed
 * before any corrected master exists, in Object mode, then use logical
 * (pointer-free) bytes across independent native processes. No corrected
 * geometry writer is enabled by this experiment. */
bool multires_rc2_channels_probe(Object &object, const bool seed)
{
  const char *enable=std::getenv("BSE_RC2_CHANNELS");
  const char *phase=std::getenv("BSE_RC2_IO_PHASE");
  const char *root=std::getenv("BSE_RC2_IO_ROOT");
  if (!G.background || !BLI_thread_is_main() || !enable || std::strcmp(enable,"1")!=0 ||
      !phase || !root || !*root || object.type!=OB_MESH || !object.data ||
      DEG_is_evaluated_id(&object.id) || object.id.lib || object.id.override_library ||
      std::strcmp(object.id.name+2,"RC2_RESIDUAL_IO_SOURCE")!=0 ||
      !object.modifiers.is_single() || multires_publication_recovery_required(object))
    return false;
  Mesh *mesh=id_cast<Mesh *>(object.data);
  if (!mesh || DEG_is_evaluated_id(&mesh->id) || ID_REAL_USERS(&mesh->id)!=1 ||
      mesh->id.lib || mesh->id.override_library || mesh->key ||
      CustomData_external_test(&mesh->corner_data,CD_MDISPS)) return false;
  MultiresModifierData *mmd=nullptr;
  for (ModifierData &md:object.modifiers)
    if (md.type==eModifierType_Multires) mmd=reinterpret_cast<MultiresModifierData *>(&md);
  if (!mmd || std::strcmp(mmd->modifier.name,"RC2_Q09_CORRECTED_FIXTURE")!=0 ||
      mmd->totlvl<3 || mmd->totlvl>9 || mmd->sculptlvl!=mmd->totlvl ||
      mesh->corners_num<8 || !mmd->sculpt_corner_ids ||
      mmd->sculpt_corner_ids_num!=mesh->corners_num) return false;
  const int level=mmd->totlvl, side=bke::subdiv::grid_size_from_level(level), area=side*side;
  const int g=mesh->corners_num-1, sample=side+1;
  if (int64_t(mesh->corners_num)*area>131072) return false;
  try {
    using namespace bke::multires_layers;
    if (seed) {
      if (std::strcmp(phase,"q09_prepare")!=0 || object.mode!=OB_MODE_OBJECT ||
          object.runtime->sculpt_session || correction_stage_present(*mmd) ||
          CustomData_has_layer(&mesh->corner_data,CD_GRID_PAINT_MASK) ||
          mmd->sculpt_color_grids || mmd->sculpt_color_attribute[0] ||
          !mmd->sculpt_color_attributes.is_empty() || mmd->sculpt_face_set_grids)
        return false;
      auto *base=static_cast<MDisps *>(CustomData_get_layer_for_write(
          &mesh->corner_data,CD_MDISPS,mesh->corners_num));
      if (!base || MEM_allocN_len(base)<size_t(mesh->corners_num)*sizeof(MDisps) ||
          base[g].level!=level || base[g].totdisp!=area || base[g].hidden) return false;
      auto *masks=static_cast<GridPaintMask *>(CustomData_add_layer(
          &mesh->corner_data,CD_GRID_PAINT_MASK,CD_SET_DEFAULT,mesh->corners_num));
      if (!masks) return false;
      for (int j=0;j<mesh->corners_num;++j) {
        masks[j].level=level;
        masks[j].data=MEM_new_array_zeroed<float>(area,"RC2 fixture Mask");
      }
      masks[g].data[sample]=0.5f;
      base[g].hidden=BLI_BITMAP_NEW(area,"RC2 fixture Visibility");
      if (!base[g].hidden) return false;
      BLI_BITMAP_ENABLE(base[g].hidden,sample+1);
      if (!polypaint_attribute_activate(*mmd,"RC2_CHANNEL_A") ||
          !polypaint_ensure(*mmd,level,mesh->corners_num)) return false;
      auto *a=polypaint_grid_ensure_master(*mmd,g);
      if (!a) return false;
      a[sample][0]=0.25f;
      if (!polypaint_attribute_activate(*mmd,"RC2_CHANNEL_B") ||
          !polypaint_ensure(*mmd,level,mesh->corners_num)) return false;
      auto *b=polypaint_grid_ensure_master(*mmd,g);
      if (!b) return false;
      b[sample][1]=0.75f;
      if (!faceset_ensure_from_mesh(*mmd,*mesh,level)) return false;
      int *ids=faceset_grid_ensure_dense(*mmd,g);
      if (!ids) return false;
      ids[sample]=7;
      /* The fixture exits on any partial setup failure, without saving.
       * This is not a general-purpose artist-facing editing operator. */
      DEG_id_tag_update(&mesh->id,ID_RECALC_GEOMETRY);
      DEG_id_tag_update(&object.id,ID_RECALC_GEOMETRY);
      std::printf("[STABLE01_RC2_CHANNEL_SEED] result=SEEDED mask=1 visibility=1 colors=2 faceset=1 authority=0\n");
      std::fflush(stdout);
      return true;
    }
    if (std::strcmp(phase,"q09_seed")!=0 && std::strcmp(phase,"q09_reopen")!=0 &&
        std::strcmp(phase,"q09_pending")!=0 && std::strcmp(phase,"q09_import")!=0 &&
        std::strcmp(phase,"q09_import_rollback")!=0 && std::strcmp(phase,"q09_import_reopen")!=0)
      return false;
    SculptSession *ss=object.runtime->sculpt_session;
    if (object.mode!=OB_MODE_SCULPT || !ss || !ss->subdiv_ccg ||
        !ss->multires_ccg_view_valid() || ss->multires_modifier!=mmd ||
        ss->cache || ss->filter_cache || ss->expand_cache) return false;
    std::vector<unsigned char> bytes;
    if (!multires_rc2_carry_geometry_witness(
            *mesh,*mmd,*ss->subdiv_ccg,bytes,false,nullptr,nullptr,true)) return false;
    const auto inventory=inspect_storage(*mmd,*mesh,true);
    using bke::multires_changes::Channel;
    const auto count=[&](Channel c){return inventory.materialized[size_t(c)];};
    const auto *mask=static_cast<const GridPaintMask *>(
        CustomData_get_layer(&mesh->corner_data,CD_GRID_PAINT_MASK));
    const auto *base=static_cast<const MDisps *>(CustomData_get_layer(&mesh->corner_data,CD_MDISPS));
    MultiresModifierData inactive{};
    const auto *b=polypaint_grid(*mmd,g);
    const auto *ids=faceset_grid(*mmd,g);
    if (inventory.rejected || count(Channel::Masks)==0 || count(Channel::Visibility)==0 ||
        count(Channel::Colors)<2 || count(Channel::FaceSets)==0 ||
        !mask || !mask[g].data || mask[g].level!=level || mask[g].data[sample]!=0.5f ||
        !base || !base[g].hidden || !BLI_BITMAP_TEST_BOOL(base[g].hidden,sample+1) ||
        std::strcmp(mmd->sculpt_color_attribute,"RC2_CHANNEL_B")!=0 ||
        !b || b[sample][1]!=0.75f || !polypaint_attribute_view(*mmd,"RC2_CHANNEL_A",inactive) ||
        !ids || ids[sample]!=7) return false;
    const auto *a=polypaint_grid(inactive,g);
    if (!a || a[sample][0]!=0.25f || bytes.empty()) return false;
    const std::string path=std::string(root)+"/"+phase+".channels.bin";
    std::ofstream out(path,std::ios::binary|std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char *>(bytes.data()),std::streamsize(bytes.size()));
    out.close();
    if (!out) return false;
    std::printf("[STABLE01_RC2_CHANNEL_SNAPSHOT] result=MATCH bytes=%llu mask=%llu "
                "visibility=%llu colors=%llu faceset=%llu sentinels=1 authority=0\n",
                static_cast<unsigned long long>(bytes.size()),
                static_cast<unsigned long long>(count(Channel::Masks)),
                static_cast<unsigned long long>(count(Channel::Visibility)),
                static_cast<unsigned long long>(count(Channel::Colors)),
                static_cast<unsigned long long>(count(Channel::FaceSets)));
    std::fflush(stdout);
    return true;
  }
  catch (...) { return false; }
}

/* Caller holds the outer boundary if the native probe is enabled. */
static bool multires_flush_sculpt_updates_impl(Object *object, bool *r_local_surface_preserved)
{
  blender::bke::sculpt_cold_v01::Scope t15_trace("t15.flush_sculpt_updates", object);
  const auto region_mode = t1534_mode();
  const char *bench_env = BLI_getenv("BLENDER_MULTIRES_REGION_BENCHMARK_T1537");
  const bool region_timing = region_mode != T1534Mode::Off ||
                             (bench_env && std::strcmp(bench_env, "1") == 0);
  const double region_flush_start = region_timing ? BLI_time_now_seconds() : 0.0;
  bool timed_native = false, region_committed = false, region_oracle = false;
  int64_t region_grid_count = 0;
  double region_writer_ms = 0.0, region_copy_ms = 0.0;
  const char *region_reason = "disabled";
  if (r_local_surface_preserved) {
    *r_local_surface_preserved = false;
  }
  /* Check before the clean/no-view/no-session fast path, including
   * objects sharing the poisoned original mesh. */
  if (!multires_publication_recovery_admitted(object)) {
    return false;
  }
  if (object == nullptr || object->runtime->sculpt_session == nullptr) {
    return true;
  }
  SculptSession &ss = *object->runtime->sculpt_session;
  SubdivCCG *ccg = ss.subdiv_ccg;
  if (ccg == nullptr || (!ccg->dirty.coords && !ccg->dirty.hidden && !ccg->dirty.masks)) {
    return true;
  }
  /* Fixture-only fault before any publication work. Reuse the explicit
   * diagnostic surface opt-in; never enabled by normal artist settings.
   * Environment is read on each invocation so a test can retry the same
   * dirty CCG after clearing the fault. */
  const char *fault = BLI_getenv("BLENDER_MULTIRES_FLUSH_REFUSE_AUDIT04");
  const bool fault_enabled = fault && std::strcmp(fault, "1") == 0;
  const char *diagnostic = BLI_getenv("BLENDER_MULTIRES_SURFACE_AUDIT03");
  if (fault_enabled && diagnostic && std::strcmp(diagnostic, "1") == 0) {
    std::printf("[AUDIT04_FLUSH_REFUSAL] pending_retained=1 before_sync=1 authority=0\n");
    std::fflush(stdout);
    return false;
  }
  bke::pbvh::Tree *pbvh = bke::object::pbvh_get(*object);
  if (!pbvh || pbvh->type() != bke::pbvh::Type::Grids || !ss.multires_modifier) {
    return false;
  }
  /* Resolve the modifier which produced this session, not another Multires entry. */
  MultiresModifierData *mmd = nullptr;
  for (ModifierData &md : object->modifiers) {
    if (md.type == eModifierType_Multires &&
        reinterpret_cast<MultiresModifierData *>(&md) == ss.multires_modifier)
    {
      mmd = reinterpret_cast<MultiresModifierData *>(&md);
      break;
    }
  }
  if (!mmd) {
    return false;
  }
  /* Q08B0: dormant corrections cannot accompany a legacy geometric
   * writeback. Reject before footprint synchronization, any channel
   * publication or cache invalidation; retain the pending CCG and journals.
   * Pure Mask/Visibility flushes remain independent of this guard. */
  if (ccg->dirty.coords && bke::multires_layers::correction_stage_present(*mmd)) {
    const char *prior_probe = std::getenv("BLENDER_MULTIRES_LAYER_PRIOR_CARRY_RC2");
    if (prior_probe && std::strcmp(prior_probe, "1") == 0) {
      int layers = 0, axis = 0, low = 0;
      bool verified = false;
      try {
        Mesh *prior_mesh = id_cast<Mesh *>(object->data);
        bke::multires_layer_residual::CorrectionState prior;
        const char *trial_env = std::getenv("BLENDER_MULTIRES_LAYER_SECOND_STROKE_RC2");
        const bool trial = trial_env && std::strcmp(trial_env, "1") == 0;
        const auto owner = ss.multires_owner.key();
        verified = prior_mesh && BLI_thread_is_main() && ss.multires_ccg_view_valid() &&
                   owner.valid() && owner.mesh == prior_mesh->id.session_uid &&
                   owner.modifier == mmd->modifier.persistent_uid &&
                   multires_rc2_prior_correction_preflight(
                       *prior_mesh, *mmd, *ccg, layers, axis, low, trial ? &prior : nullptr);
        const bool trial_scope = verified && trial && !ss.cache && !ss.filter_cache &&
            !ss.expand_cache && !DEG_is_evaluated_id(&object->id) &&
            !DEG_is_evaluated_id(&prior_mesh->id) && ID_REAL_USERS(&prior_mesh->id) == 1 &&
            !object->id.lib && !object->id.override_library && !prior_mesh->id.lib &&
            !prior_mesh->id.override_library && !prior_mesh->key &&
            object->modifiers.is_single();
        if (trial_scope) {
          /* D4C: observe the original session boundary, even for the
           * detached multilayer trial. These are synchronous witnesses,
           * not a lease on the CCG, PBVH or displacement evaluator. */
          const ID *original_mesh_id = object->data;
          const auto epoch = ss.multires_owner.epoch();
          const auto view = ss.multires_owner.view();
          const auto revisions = pbvh->channel_revisions();
          const auto observations = prior_mesh->runtime->multires_master_writes.correction_observations();
          const auto recipe = multires_perf03_layer_recipe(*mmd);
          const auto *positions = ccg->positions.data();
          const auto samples = ccg->positions.size();
          const bool coords_dirty = ccg->dirty.coords;
          const bool mask_dirty = ccg->dirty.masks;
          const bool hidden_dirty = ccg->dirty.hidden;
          const auto *active_layer = bke::multires_layers::active(*mmd);
          const char *census_env=std::getenv("BLENDER_MULTIRES_READER_CENSUS_RC2");
          const bool census_requested=census_env && std::strcmp(census_env,"1")==0;
          const auto *observed_subdiv=ccg->subdiv;
          bke::subdiv::MultiresReaderObservation readers_before,readers_after;
          bke::subdiv::MultiresReaderObservation stack_before,stack_after;
          const bool reader_captured=census_requested && observed_subdiv && active_layer &&
              bke::subdiv::displacement_observe_multires_readers_rc2(
                  *observed_subdiv,*prior_mesh,*mmd,*active_layer,readers_before);
          const bool stack_captured=reader_captured &&
              bke::subdiv::displacement_observe_multires_readers_rc2(
                  *observed_subdiv,*prior_mesh,*mmd,*active_layer,stack_before,true);
          const auto *axis_address = active_layer ? active_layer->axis_stage : nullptr;
          const auto *low_address = active_layer ? active_layer->residual_stage : nullptr;
          const auto axis_count = active_layer ? active_layer->axis_stage_num : 0;
          const auto low_count = active_layer ? active_layer->residual_stage_num : 0;
          const bool exhausted = revisions.exhausted ||
              std::any_of(observations.begin(), observations.end(), [](const auto &entry) {
                return entry.state() == bke::multires_owner::WriteObservationState::Exhausted;
              });
          uint64_t changed = 0, pages = 0, revoked = 0, mismatch = 0, protected_mismatch = 0;
          const char *phase=std::getenv("BSE_RC2_IO_PHASE");
          const char *case_env=std::getenv("BSE_RC2_PENDING_CASE");
          const bool multi=phase && std::strcmp(phase,"q09_pending")==0 && case_env &&
              (std::strcmp(case_env,"6")==0 || std::strcmp(case_env,"7")==0) &&
              std::strcmp(mmd->modifier.name,"RC2_Q09_CORRECTED_FIXTURE")==0;
          const char *packet_path=std::getenv("BSE_RC2_CARRY_EXPORT");
          const char *corrected_env=std::getenv("BSE_RC2_CORRECTED_EVAL");
          const bool export_requested=G.background && !multi && phase &&
              std::strcmp(phase,"q09_pending")==0 && case_env &&
              (std::strcmp(case_env,"0")==0 || std::strcmp(case_env,"1")==0 ||
               std::strcmp(case_env,"3")==0 || std::strcmp(case_env,"4")==0) &&
              corrected_env && std::strcmp(corrected_env,"1")==0 &&
              packet_path && *packet_path &&
              std::strcmp(object->id.name+2,"RC2_RESIDUAL_IO_SOURCE")==0 &&
              std::strcmp(mmd->modifier.name,"RC2_Q09_CORRECTED_FIXTURE")==0;
          std::vector<uint32_t> packet_words;
          std::vector<unsigned char> geometry_witness;
          size_t payload_offset = 0;
          RC2MasterAllocationCensus allocations_before,allocations_after;
          const bool captured = !exhausted &&
              multires_rc2_carry_geometry_witness(
                  *prior_mesh,*mmd,*ccg,geometry_witness,false,&payload_offset,&allocations_before) &&
              payload_offset > 0 && payload_offset < geometry_witness.size();
          const char *result = exhausted ? "REFUSED_EXHAUSTED_BOUNDARY" :
              !captured ? "REFUSED_GEOMETRY_WITNESS" : multi ?
              multires_rc2_multilayer_trial(*prior_mesh,*mmd,*ccg,prior,
                  std::strcmp(case_env,"6")==0?0.5f:-0.5f,
                  changed,pages,revoked,mismatch,protected_mismatch) :
              multires_rc2_second_stroke_trial(
                  *prior_mesh,*mmd,*ccg,prior,changed,pages,revoked,mismatch,protected_mismatch,
                  false,export_requested ? &packet_words : nullptr,
                  export_requested ? mmd : nullptr,
                  allocations_before.complete && allocations_before.duplicates==0);
          const auto boundary_matches = [&]() {
            if (exhausted || !BLI_thread_is_main() ||
                object->runtime->sculpt_session != &ss ||
                object->data != original_mesh_id ||
                ss.subdiv_ccg != ccg || !ss.multires_ccg_view_valid() ||
                !(ss.multires_owner.key() == owner) ||
                ss.multires_owner.epoch() != epoch || ss.multires_owner.view() != view ||
                ss.multires_modifier != mmd || bke::object::pbvh_get(*object) != pbvh)
              return false;
            bool modifier_member = false;
            for (const ModifierData &md : object->modifiers)
              modifier_member |= md.type == eModifierType_Multires &&
                  reinterpret_cast<const MultiresModifierData *>(&md) == mmd;
            if (!modifier_member || !object->modifiers.is_single()) return false;
            const auto now = pbvh->channel_revisions();
            if (now.exhausted || now.channel != revisions.channel ||
                prior_mesh->runtime->multires_master_writes.correction_observations() != observations ||
                multires_perf03_layer_recipe(*mmd) != recipe ||
                ccg->positions.data() != positions || ccg->positions.size() != samples ||
                ccg->dirty.coords != coords_dirty || ccg->dirty.masks != mask_dirty ||
                ccg->dirty.hidden != hidden_dirty ||
                bke::multires_layers::active(*mmd) != active_layer || !active_layer ||
                active_layer->axis_stage != axis_address || active_layer->axis_stage_num != axis_count ||
                active_layer->residual_stage != low_address || active_layer->residual_stage_num != low_count)
              return false;
            return true;
          };
          const bool boundary_ok = boundary_matches();
          const bool geometry_ok = boundary_ok && captured &&
              multires_rc2_carry_geometry_witness(
                  *prior_mesh,*mmd,*ccg,geometry_witness,true,nullptr,&allocations_after);
          const bool allocations_stable=geometry_ok && allocations_before.occurrences>0 &&
              allocations_before.occurrences==allocations_after.occurrences &&
              allocations_before.duplicates==allocations_after.duplicates &&
              allocations_before.complete==allocations_after.complete;
          std::printf("[STABLE01_RC2_MASTER_ALLOCATION_CENSUS] result=%s occurrences=%llu "
                      "duplicates=%llu complete=%d master_stores=0 authority=0\n",
                      allocations_stable?"STABLE":"REFUSED",
                      static_cast<unsigned long long>(allocations_after.occurrences),
                      static_cast<unsigned long long>(allocations_after.duplicates),
                      int(allocations_after.complete));
          if (!allocations_stable) result="REFUSED_MASTER_ALLOCATION_CENSUS";
          if (census_requested) {
            const bool observed=boundary_ok && reader_captured &&
                ccg->subdiv==observed_subdiv &&
                bke::subdiv::displacement_observe_multires_readers_rc2(
                    *observed_subdiv,*prior_mesh,*mmd,*active_layer,readers_after);
            const bool same=observed &&
                readers_before.generation==readers_after.generation &&
                readers_before.bindings==readers_after.bindings &&
                readers_before.matching==readers_after.matching &&
                readers_before.self_matches==readers_after.self_matches &&
                readers_before.same_mesh==readers_after.same_mesh &&
                readers_before.same_modifier==readers_after.same_modifier &&
                readers_before.complete==readers_after.complete;
            std::printf("[STABLE01_RC2_LIVE_READER_CENSUS] result=%s bindings=%llu "
                        "matches=%llu self_matches=%d same_mesh=%d same_modifier=%d "
                        "complete=%d master_stores=0 authority=0\n",
                        same?"STABLE":"REFUSED",
                        static_cast<unsigned long long>(readers_after.bindings),
                        static_cast<unsigned long long>(readers_after.matching.size()),
                        int(readers_after.self_matches),int(readers_after.same_mesh),
                        int(readers_after.same_modifier),int(readers_after.complete));
            if (!same) result="REFUSED_READER_CENSUS";
            const bool stack_observed=observed && stack_captured &&
                bke::subdiv::displacement_observe_multires_readers_rc2(
                    *observed_subdiv,*prior_mesh,*mmd,*active_layer,stack_after,true);
            const bool stack_same=stack_observed &&
                stack_before.generation==stack_after.generation &&
                stack_before.bindings==stack_after.bindings &&
                stack_before.matching==stack_after.matching &&
                stack_before.self_matches==stack_after.self_matches &&
                stack_before.same_mesh==stack_after.same_mesh &&
                stack_before.same_modifier==stack_after.same_modifier &&
                stack_before.complete==stack_after.complete &&
                stack_after.generation==readers_after.generation &&
                stack_after.bindings==readers_after.bindings &&
                stack_after.same_mesh==readers_after.same_mesh &&
                stack_after.same_modifier==readers_after.same_modifier &&
                std::includes(stack_after.matching.begin(),stack_after.matching.end(),
                              readers_after.matching.begin(),readers_after.matching.end()) &&
                (!readers_after.self_matches || stack_after.self_matches);
            std::printf("[STABLE01_RC2_STACK_READER_CENSUS] result=%s bindings=%llu "
                        "matches=%llu self_matches=%d same_mesh=%d same_modifier=%d "
                        "complete=%d master_stores=0 authority=0\n",
                        stack_same?"STABLE":"REFUSED",
                        static_cast<unsigned long long>(stack_after.bindings),
                        static_cast<unsigned long long>(stack_after.matching.size()),
                        int(stack_after.self_matches),int(stack_after.same_mesh),
                        int(stack_after.same_modifier),int(stack_after.complete));
            if (!stack_same) result="REFUSED_STACK_READER_CENSUS";
          }
          /* Negative control: invalidate only the saved evidence, not the
           * master or live view. A stale snapshot must be rejected. */
          bool stale_refused = false;
          if (geometry_ok) {
            geometry_witness[payload_offset] ^= 1;
            stale_refused = !multires_rc2_carry_geometry_witness(
                *prior_mesh,*mmd,*ccg,geometry_witness,true);
            geometry_witness[payload_offset] ^= 1;
          }
          std::printf("[STABLE01_RC2_CARRY_BYTES] result=%s bytes=%llu stale_refused=%d "
                      "master_stores=0 authority=0\n",
                      geometry_ok && stale_refused ? "MATCH" : "REFUSED",
                      static_cast<unsigned long long>(geometry_witness.size()),int(stale_refused));
          if (!geometry_ok || !stale_refused) result = "REFUSED_GEOMETRY_WITNESS";
          std::printf("[STABLE01_RC2_CARRY_BOUNDARY] result=%s exhausted=%d "
                      "detached=%d master_stores=0 authority=0\n",
                      boundary_ok ? "MATCH" : "REFUSED", int(exhausted), int(multi));
          if (!boundary_ok) result = "REFUSED_STALE_BOUNDARY";
          if (export_requested) {
            const bool exact=std::strcmp(result,"EXACT_PRIVATE")==0 ||
                             std::strcmp(result,"EXACT_PRIVATE_LOW")==0;
            const bool written=exact && geometry_ok && stale_refused && boundary_ok &&
                multires_rc2_write_carry_packet(packet_path,packet_words);
            std::printf("[STABLE01_RC2_CARRY_EXPORT] result=%s words=%llu "
                        "master_stores=0 authority=0\n",written?"MATCH":"REFUSED",
                        static_cast<unsigned long long>(packet_words.size()));
            if (!written) result="REFUSED_TRANSFER_EXPORT";
          }
          std::printf("[STABLE01_RC2_SECOND_STROKE] result=%s changed=%llu pages=%llu "
                      "revoked=%llu mismatch=%llu protected_mismatch=%llu pending=1 "
                      "master_stores=0 authority=0\n", result,
                      static_cast<unsigned long long>(changed),
                      static_cast<unsigned long long>(pages),
                      static_cast<unsigned long long>(revoked),
                      static_cast<unsigned long long>(mismatch),
                      static_cast<unsigned long long>(protected_mismatch));
        }
        else if (trial) {
          std::printf("[STABLE01_RC2_SECOND_STROKE] result=REFUSED_OUTER_SCOPE changed=0 pages=0 "
                      "revoked=0 mismatch=0 protected_mismatch=0 pending=1 "
                      "master_stores=0 authority=0\n");
        }
      }
      catch (...) {
        /* The legacy refusal is unchanged even on allocation failure. */
        std::printf("[STABLE01_RC2_SECOND_STROKE_EXCEPTION] pending=1 master_stores=0 authority=0\n");
      }
      std::printf("[STABLE01_RC2_PRIOR_CARRY] result=%s layers=%d axis=%d low=%d "
                  "pending=1 master_stores=0 authority=0\n",
                  verified ? "VERIFIED_BASELINE" : "REFUSED_BASELINE",
                  layers, axis, low);
    }
    BKE_modifier_set_error(object, &mmd->modifier,
                           "Unresolved Multires corrections; pending geometry retained");
    std::fprintf(stderr, "[RC2_CORRECTION_WRITE_GUARD] refused=1 pending=1 authority=0\n");
    return false;
  }
  if (ccg->sculpt_layer_observation.window) {
    multires_perf03_validate_layer_observation(*object, ss, *ccg);
  }
  multires_sculpt_changes_sync(ss, *pbvh, *ccg);
  t15_trace.mark("sync_footprints");
  SculptChangeSet &changes = ss.change_set;
  const bool t1532_geometry_only = ccg->dirty.coords && !ccg->dirty.masks && !ccg->dirty.hidden;

  Mesh *mesh = id_cast<Mesh *>(object->data);
  /* A10.10: publish supported Visibility independently, even when coordinates
   * are pending. A geometric reshape does not persist live hidden bitmaps.
   * Keep the existing opt-in legacy/RC2 policy and the RC2 coarse semantics;
   * never infer a coarse legacy writer from the top-level implementation. */
  const bool rc2_visibility = bke::facesets_visibility_rc2::enabled();
  const char *legacy_visibility = BLI_getenv("BLENDER_MULTIRES_FACESETS_VISIBILITY_V02");
  const bool legacy_exact = !rc2_visibility && legacy_visibility &&
                            std::strcmp(legacy_visibility, "1") == 0 &&
                            ccg->level == mmd->totlvl;
  bool visibility_committed = false;
  if (ccg->dirty.hidden && (rc2_visibility || legacy_exact)) {
    if (changes.topology_changed || ccg->level != mmd->sculptlvl ||
        !bke::facesets_visibility_rc2::publication_input_valid(*mesh, *mmd, *ccg, rc2_visibility))
    {
      return false;
    }
    if (ccg->dirty.masks) {
      const BitVector<> *subset = changes.masks_full ? nullptr : &changes.mask_grids;
      if (!multires_flush_mask_updates_impl(*ccg, *mesh, mmd->totlvl, subset)) {
        return false;
      }
      /* Mask has committed even if the later Visibility writer refuses.
       * Never replay this already published channel on retry. */
      ccg->dirty.masks = false;
      changes.mask_grids.fill(false);
      changes.masks_full = false;
    }
    const bool imported = legacy_exact ?
        bke::facesets_visibility_rc2::import_legacy_exact(*mesh, *mmd, *ccg) :
        bke::facesets_visibility_rc2::import_native(*mesh, *mmd, ccg, 0);
    if (!imported) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "HR visibility publication failed; pending data retained");
      return false;
    }
    ccg->dirty.hidden = false;
    visibility_committed = true;
    changes.visibility_grids.fill(false);
    changes.visibility_full = false;
    const bool coords_pending = ccg->dirty.coords;
    const char *fixture = std::getenv("T1539_AUDIT11_FIXTURE");
    if (fixture && std::strcmp(fixture, "1") == 0) {
      std::printf("[AUDIT17_VISIBILITY_COMMIT] coords_pending=%d legacy=%d authority=0\n",
                  int(coords_pending), int(legacy_exact));
      std::fflush(stdout);
    }
    if (!coords_pending) {
      multires_sculpt_changes_clear(ss, *pbvh);
      if (r_local_surface_preserved) { *r_local_surface_preserved = true; }
      /* Preserve existing diagnostic consumers for attribute-only commits. */
      if (legacy_exact) {
        std::printf("[HR_VISIBILITY_COMMIT_V17] geometry=0 reshape=0\n");
      }
      else {
        std::printf("[POLYPAINT_BLUR_VISIBILITY_FIX_B] visibility_only=1 layer_reshape=0\n");
      }
      std::fflush(stdout);
      return true;
    }
    /* Leave position journal, dirty.coords and PBVH tags intact. Continue
     * through the established geometry writer; no regional admission is
     * inferred from clearing the two attribute flags. */
  }
  /* Masks are an independent persistent domain. Publish them before coordinate
   * commit routing so a pending local layer edit cannot turn a mask stroke into
   * a full geometric reshape. Keep position tracking intact. */
  if (ccg->dirty.masks && !ccg->dirty.hidden) {
    const BitVector<> *mask_subset = changes.masks_full ? nullptr : &changes.mask_grids;
    if (!multires_flush_mask_updates_impl(*ccg, *mesh, mmd->totlvl, mask_subset)) {
      return false;
    }
    ccg->dirty.masks = false;
    /* Preserve the grid-domain extent while coordinates remain pending. */
    changes.mask_grids.fill(false);
    changes.masks_full = false;
    if (!ccg->dirty.coords) {
      multires_sculpt_changes_clear(ss, *pbvh);
      return true;
    }
    if (multires_layer_commit_trace_enabled()) {
      std::printf("[LAYER_MASK_DOMAIN_SPLIT] mask_published=1 coords_pending=1 reshape=0\n");
      std::fflush(stdout);
    }
  }
  MultiresSculptLayer *layer = bke::multires_layers::active(*mmd);
  if (ccg->dirty.coords && layer != nullptr) {
    bke::multires_layers::weight_hot_delta_cache_invalidate(layer);
  }
  bool t15_capture_candidate = false;
  bool perf02_sparse_capture_candidate = false;
  /* Hidden layers contribute neither grid nor L0 deltas to the CCG. Use native
   * reshape for that base surface without touching any stored layer payload. */
  if (!bke::multires_layers::base_has_visible_layers(*mmd)) {
    /* Experimental exact native-base publication. Reshape consumes positions
     * through a const Span and writes tangent displacement, not live positions.
     * Keep the existing sculpt view only for a simple original native base
     * with a clean, independent mask/visibility domain. This is not a proof
     * of bitwise equivalence after a later rebuild or reload. */
    const char *keep_native = BLI_getenv("BLENDER_MULTIRES_NATIVE_BASE_KEEP_CCG_T12");
    bool keep_view = r_local_surface_preserved && keep_native &&
        std::strcmp(keep_native,"1") == 0 && ccg->dirty.coords && !visibility_committed &&
        !ccg->dirty.hidden && !ccg->dirty.masks && !changes.topology_changed &&
        ccg->level >= 1 && ccg->level == mmd->totlvl &&
        ccg->level == mmd->sculptlvl && ccg->subdiv &&
        ccg->grids_num == mesh->corners_num &&
        ccg->grid_size == bke::subdiv::grid_size_from_level(mmd->totlvl) &&
        ccg->grid_area == ccg->grid_size * ccg->grid_size &&
        ccg->positions.size() == int64_t(ccg->grids_num) * ccg->grid_area &&
        object->modifiers.is_single() && mesh->id.us == 1 &&
        !object->id.lib && !object->id.override_library &&
        !mesh->id.lib && !mesh->id.override_library && !mesh->key &&
        mmd->sculpt_layers.is_empty() &&
        !(mmd->flags & eMultiresModifierFlag_UseSculptBaseMesh) &&
        !mmd->sculpt_displacement_enabled && !mmd->sculpt_shrinkwrap_enabled &&
        !CustomData_external_test(&mesh->corner_data,CD_MDISPS);
    if (keep_view) {
      const auto *mask = static_cast<const GridPaintMask *>(
          CustomData_get_layer(&mesh->corner_data,CD_GRID_PAINT_MASK));
      if (mask) {
        for (int c=0; c<mesh->corners_num; ++c) {
          if (!mask[c].data || mask[c].level != unsigned(mmd->totlvl)) {
            keep_view = false;
            break;
          }
        }
      }
    }
    t15_trace.mark("native_base_preflight");
    const char *stage_env = BLI_getenv("BLENDER_MULTIRES_NATIVE_STAGE_T15");
    const bool stage_enabled = region_mode != T1534Mode::Off ||
                               (stage_env && std::strcmp(stage_env, "1") == 0);
    Span<int> stage_grids = changes.position_grids.as_span();
    Vector<int> planned_grids;
    const char *plan_env = BLI_getenv("BLENDER_MULTIRES_REGION_PLAN_T1532");
    const bool plan_enabled = region_mode != T1534Mode::Off ||
                              (plan_env && std::strcmp(plan_env, "1") == 0);
    constexpr int64_t stage_budget = int64_t(64) * 1024 * 1024;
    int64_t stage_count = 0;
    std::unique_ptr<float3[]> stage;
    if (stage_enabled && plan_enabled) {
      if (keep_view && t1532_geometry_only && !changes.positions_full &&
          !ccg->sculpt_seam_footprint_invalid) {
        if (multires_journal_plan_shadow(*mesh, *ccg, mmd->totlvl, stage_grids,
                                         planned_grids, stage, stage_count,
                                         ss.multires_owner.epoch(), ss.multires_owner.view())) {
          stage_grids = planned_grids.as_span();
        }
      }
      else {
        std::printf("[T1532_PLAN] result=FALLBACK reason=scope authority=0\n");
      }
      if (!stage) {
        stage_grids = {};
        std::printf("[T15_NATIVE_STAGE] result=INCONCLUSIVE reason=region_plan authority=0\n");
      }
      t15_trace.mark("shadow_region_plan");
    }
    else if (stage_enabled) {
      if (keep_view && !changes.positions_full && !stage_grids.is_empty() &&
          stage_grids.size() <= ccg->grids_num && ccg->grid_area > 0 &&
          stage_grids.size() <= stage_budget / int64_t(sizeof(float3)) / ccg->grid_area)
      {
        stage_count = stage_grids.size() * int64_t(ccg->grid_area);
        stage.reset(new (std::nothrow) float3[stage_count]);
        if (!stage || !multires_reshape_stage_native_grids(
                          *mesh, *ccg, mmd->totlvl, stage_grids,
                          MutableSpan<float3>(stage.get(), stage_count)))
        {
          stage.reset();
          std::printf("[T15_NATIVE_STAGE] result=INCONCLUSIVE reason=stage_rejected authority=0\n");
        }
      }
      else {
        std::printf("[T15_NATIVE_STAGE] result=INCONCLUSIVE reason=scope_or_budget authority=0\n");
      }
      t15_trace.mark("shadow_stage");
    }
    const char *payload_env = BLI_getenv("BLENDER_MULTIRES_REGION_PAYLOAD_T1533");
    if (payload_env && std::strcmp(payload_env, "1") == 0 && stage) {
      multires_region_payload_probe(*object, *mesh, *mmd, ss, *ccg, stage_grids,
                                     Span<float3>(stage.get(), stage_count));
      t15_trace.mark("shadow_payload_prepare");
    }
    const char *reconstruction_env = BLI_getenv("BLENDER_MULTIRES_NATIVE_RECONSTRUCTION_T15");
    const bool reconstruction = reconstruction_env && std::strcmp(reconstruction_env, "1") == 0;
    bool hybrid_observed = false;
    if (reconstruction) {
      if (stage) {
        hybrid_observed = multires_reshape_audit_reconstruction(
            *mesh, *ccg, mmd->totlvl, stage_grids, Span<float3>(stage.get(), stage_count), true);
      }
      if (!hybrid_observed) {
        std::printf("[T15_NATIVE_RECONSTRUCTION] route=HYBRID result=INCONCLUSIVE "
                    "reason=scope_or_data authority=0\n");
      }
      t15_trace.mark("shadow_reconstruct_hybrid");
    }
    const char *rebuild_env = BLI_getenv("BLENDER_MULTIRES_NATIVE_REBUILD_T15");
    const bool rebuild_audit = rebuild_env && std::strcmp(rebuild_env, "1") == 0;
    Array<float3> hybrid_positions;
    if (rebuild_audit) {
      if (stage && multires_journal_rebuild_shadow(
                       *mesh, *mmd, *ccg, stage_grids,
                       Span<float3>(stage.get(), stage_count), true, hybrid_positions))
      {
        multires_journal_report_rebuild("HYBRID_VS_LIVE", ccg->positions, hybrid_positions);
      }
      else {
        std::printf("[T15_NATIVE_REBUILD] route=HYBRID result=INCONCLUSIVE "
                    "reason=scope_budget_or_eval authority=0\n");
      }
      t15_trace.mark("shadow_rebuild_hybrid");
    }
    using GridFingerprint = bke::multires_grid_audit::Fingerprint;
    const char *clean_audit_env = BLI_getenv("BLENDER_MULTIRES_NATIVE_CLEAN_AUDIT_T15");
    const bool clean_audit = clean_audit_env && std::strcmp(clean_audit_env, "1") == 0;
    std::unique_ptr<GridFingerprint[]> before_storage, after_storage;
    /* Bound both fingerprint arrays; their payload is proportional to grids,
     * not to the total number of high-resolution samples. */
    constexpr int64_t storage_audit_budget = int64_t(4) * 1024 * 1024;
    if (clean_audit) {
      if (stage && ccg->grids_num > 0 &&
          ccg->grids_num <= storage_audit_budget / (2 * int64_t(sizeof(GridFingerprint))))
      {
        before_storage.reset(new (std::nothrow) GridFingerprint[ccg->grids_num]);
        after_storage.reset(new (std::nothrow) GridFingerprint[ccg->grids_num]);
        if (!before_storage || !after_storage ||
            !multires_journal_storage_fingerprints(
                *mesh, *ccg, MutableSpan<GridFingerprint>(before_storage.get(), ccg->grids_num)))
        {
          before_storage.reset();
          after_storage.reset();
        }
      }
      if (!before_storage) {
        std::printf("[T15_NATIVE_CLEAN_AUDIT] result=INCONCLUSIVE reason=preflight authority=0\n");
      }
      t15_trace.mark("shadow_storage_before");
    }
    T1533CStorageAudit storage_c;
    storage_c.capture(*mesh, *ccg, bool(stage));
    if (storage_c.active) {
      t15_trace.mark("shadow_storage_c_before");
    }
    const double native_start_c = (storage_c.active || region_timing) ? BLI_time_now_seconds() : 0.0;
    const auto decision = t1534_publish(
        *mesh, *object, *mmd, ss, *ccg,
        keep_view && t1532_geometry_only && !changes.positions_full &&
            !rebuild_audit && !reconstruction && !storage_c.active,
        stage_grids, stage ? Span<float3>(stage.get(), stage_count) : Span<float3>(),
        region_mode);
    if (decision.fatal) {
      /* Never authorize a later full fallback merely because the regional
       * route/diagnostics were disabled or the evaluated view was replaced.
       * Keep pending footprint and diagnostic evidence untouched. */
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Multires rollback failed; recovery required, do not overwrite saved file");
      std::printf("[T1534_ROUTE] result=FATAL reason=%s\n", decision.reason);
      std::fflush(stdout);
      return false;
    }
    if (!decision.committed && !multiresModifier_reshapeFromCCG(mmd->totlvl, mesh, ccg)) {
      t15_trace.mark("native_reshape_failed");
      return false;
    }
    const double native_ms_c = (storage_c.active || region_timing) ?
                                  (BLI_time_now_seconds() - native_start_c) * 1000.0 : 0.0;
    timed_native = region_timing;
    region_committed = decision.committed;
    region_oracle = decision.oracle;
    region_reason = decision.reason;
    region_grid_count = decision.committed ? stage_grids.size() : ccg->grids_num;
    region_writer_ms = native_ms_c;
    region_copy_ms = decision.copy_ms;
    if (region_timing) {
      std::printf("[T1534_ROUTE] result=%s reason=%s grids=%lld oracle=%d copy_ms=%.3f\n",
                  region_committed ? "REGIONAL" : "GLOBAL", region_reason,
                  static_cast<long long>(region_grid_count), int(region_oracle), region_copy_ms);
      std::fflush(stdout);
    }
    t15_trace.mark(decision.committed ? "regional_reshape" : "native_reshape");
    if (storage_c.active) {
      storage_c.finish(*mesh, *ccg, stage_grids, native_ms_c);
      storage_c.values.reset();
      storage_c.addresses.reset();
      t15_trace.mark("shadow_storage_c_after");
    }
    if (rebuild_audit && !hybrid_positions.is_empty()) {
      Array<float3> full_positions;
      if (multires_journal_rebuild_shadow(
              *mesh, *mmd, *ccg, stage_grids, {}, false, full_positions))
      {
        multires_journal_report_rebuild("FULL_VS_LIVE", ccg->positions, full_positions);
        multires_journal_report_rebuild("HYBRID_VS_FULL", full_positions, hybrid_positions);
      }
      else {
        std::printf("[T15_NATIVE_REBUILD] route=FULL result=INCONCLUSIVE "
                    "reason=scope_budget_or_eval authority=0\n");
      }
      hybrid_positions = Array<float3>();
      t15_trace.mark("shadow_rebuild_full");
    }
    if (reconstruction && stage) {
      if (!multires_reshape_audit_reconstruction(
              *mesh, *ccg, mmd->totlvl, stage_grids, {}, false))
      {
        std::printf("[T15_NATIVE_RECONSTRUCTION] route=FULL result=INCONCLUSIVE "
                    "reason=scope_or_data authority=0\n");
      }
      t15_trace.mark("shadow_reconstruct_full");
    }
    if (stage) {
      multires_journal_compare_native_stage(
          *mesh, *ccg, stage_grids, Span<float3>(stage.get(), stage_count));
      stage.reset();
      t15_trace.mark("shadow_compare");
    }
    if (before_storage) {
      if (multires_journal_storage_fingerprints(
              *mesh, *ccg, MutableSpan<GridFingerprint>(after_storage.get(), ccg->grids_num)))
      {
        BitVector<> selected(ccg->grids_num, false);
        for (const int grid : stage_grids) {
          selected[grid].set(); /* Validated by the staging solver. */
        }
        bke::multires_grid_audit::Summary audit;
        for (int grid = 0; grid < ccg->grids_num; ++grid) {
          audit.observe(before_storage[grid], after_storage[grid], bool(selected[grid]));
        }
        std::printf("[T15_NATIVE_CLEAN_AUDIT] result=%s selected=%llu excluded=%llu "
                    "selected_changed=%llu excluded_changed=%llu nonfinite_before=%llu "
                    "nonfinite_after=%llu evidence=fingerprint coverage=unverified authority=0\n",
                    audit.comparable() ? "OBSERVED" : "INCONCLUSIVE",
                    static_cast<unsigned long long>(audit.selected),
                    static_cast<unsigned long long>(audit.excluded),
                    static_cast<unsigned long long>(audit.selected_changed),
                    static_cast<unsigned long long>(audit.excluded_changed),
                    static_cast<unsigned long long>(audit.nonfinite_before),
                    static_cast<unsigned long long>(audit.nonfinite_after));
      }
      else {
        std::printf("[T15_NATIVE_CLEAN_AUDIT] result=INCONCLUSIVE reason=post_layout authority=0\n");
      }
      std::fflush(stdout);
      t15_trace.mark("shadow_storage_after");
    }
    /* Cached layer evaluation was built against the previous native base. */
    bke::multires_layers::weight_hot_delta_cache_invalidate();
    t15_trace.mark("invalidate_weight_cache");
    if (keep_view) {
      /* Refresh evaluator ownership, not the live arrays/PBVH. */
      if (!decision.evaluator_rebound) {
        bke::subdiv::displacement_attach_from_multires(
            ccg->subdiv, mesh, mmd, multires_texture_mapping_matrix(*mmd, *object));
      }
      t15_trace.mark("rebind_evaluator");
      *r_local_surface_preserved = true;
      t15_capture_candidate = bke::multires_journal::baseline_enabled() &&
          ss.multires_owner.key() == bke::multires_owner::Key{
              object->id.session_uid, mesh->id.session_uid, mmd->modifier.persistent_uid};
      perf02_sparse_capture_candidate = multires_perf02_independent_shadow_enabled() &&
          ss.multires_owner.key() == bke::multires_owner::Key{
              object->id.session_uid, mesh->id.session_uid, mmd->modifier.persistent_uid};
      std::printf("[T12_NATIVE_BASE_KEEP_CCG] level=%d grids=%d authority=0\n",
                  ccg->level,ccg->grids_num);
      std::fflush(stdout);
    }
  }
  else {
    const auto fail = [&]() {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Sculpt layer commit failed; pending sculpt data retained");
      return false;
    };
    if (!layer || !bke::multires_layers::compatible(*mmd, *mesh) ||
        !(layer->flag & MULTIRES_SCULPT_LAYER_VISIBLE) ||
        std::abs(layer->strength) < 1e-6f || ccg->level != mmd->sculptlvl ||
        ccg->level < 1 || ccg->level > mmd->totlvl ||
        ccg->grids_num != mesh->corners_num)
    {
      return fail();
    }
    const bool commit_route_trace = multires_layer_commit_trace_enabled();
    const double commit_route_start = commit_route_trace ? BLI_time_now_seconds() : 0.0;
    const char *commit_route_reason = "independent_layer_coverage_required";
    /* AUDIT04: neither the native-base baseline nor the legacy PBVH/journal
     * subset check authorizes local active-layer publication. The layer-specific
     * proof is not implemented yet; use the full staged layer solver. Only an
     * explicitly named diagnostic control can exercise the old local route. */
    const char *legacy_control_env = BLI_getenv("BLENDER_MULTIRES_LAYER_LEGACY_CONTROL_AUDIT04");
    const bool legacy_control = legacy_control_env && std::strcmp(legacy_control_env, "1") == 0;
    const char *perf02_env = BLI_getenv("BLENDER_MULTIRES_LAYER_STAGED_PUBLISH_PERF02");
    const bool perf02_requested = perf02_env && std::strcmp(perf02_env, "1") == 0;
    const bool perf02_scope = !perf02_requested ||
        (t1532_geometry_only && BLI_thread_is_main() && !ss.cache && !ss.filter_cache &&
         !ss.expand_cache && !DEG_is_evaluated_id(&object->id) &&
         !DEG_is_evaluated_id(&mesh->id) && ID_REAL_USERS(&mesh->id) == 1 &&
         !object->id.lib && !object->id.override_library &&
         !mesh->id.lib && !mesh->id.override_library && !mesh->key &&
         object->modifiers.is_single() && ccg->level == mmd->totlvl &&
         !(mmd->flags & eMultiresModifierFlag_UseSculptBaseMesh) &&
         !mmd->sculpt_shrinkwrap_enabled &&
         !CustomData_external_test(&mesh->corner_data, CD_MDISPS));
    const auto layer_route = bke::multires_journal::layer_local_route(
        multires_sculpt_local_commit_enabled(), false,
        perf02_scope && legacy_control);
    if (layer_route == bke::multires_journal::LayerLocalRoute::LegacyControl) {
      std::printf("[AUDIT04_LAYER_GUARD] route=LEGACY_CONTROL authority=0\n");
    }
    else {
      std::printf("[AUDIT04_LAYER_GUARD] route=GLOBAL reason=%s authority=0\n",
                  commit_route_reason);
    }
    std::fflush(stdout);
    Perf06CanonicalBefore canonical_before;
    const char *before_env = BLI_getenv("BLENDER_MULTIRES_LAYER_CANONICAL_FULL_ORACLE_PERF06");
    /* BLI_getenv may reuse its storage on Windows. The scalar must survive
     * master publication and all subsequent diagnostic environment reads. */
    const bool canonical_oracle_requested = before_env && std::strcmp(before_env, "1") == 0;
    if (perf02_requested && perf02_scope &&
        layer_route != bke::multires_journal::LayerLocalRoute::Full &&
        canonical_oracle_requested)
    {
      try {
        auto before = multires_perf06_full_reference(*mesh, *mmd, *ccg);
        if (before) {
          /* Transfer the exclusively owned numeric arrays of this disposable
           * CCG. No live view or borrowed evaluator escapes this scope. */
          canonical_before.positions = std::move(before->positions);
          canonical_before.normals = std::move(before->normals);
          bke::sculpt_cold_v01::event(
              "PERF06_CANONICAL_SNAPSHOT_MOVE",
              "ccg=%p pos_bytes=%llu normal_bytes=%llu authority=0",
              static_cast<const void *>(before.get()),
              static_cast<unsigned long long>(canonical_before.positions.size()) * sizeof(float3),
              static_cast<unsigned long long>(canonical_before.normals.size()) * sizeof(float3));
          canonical_before.channels_captured = multires_perf06_capture_protection(
              *ccg, canonical_before);
          const char *retain_env = BLI_getenv("BLENDER_MULTIRES_LAYER_RETAINED_ASSETS_PERF06");
          if (retain_env && std::strcmp(retain_env, "1") == 0 && before->subdiv) {
            /* Ownership conversion affects this disposable reference only.
             * Its numeric and displacement evaluators die before the writer. */
            try {
              canonical_before.retained_topology.reset(
                  bke::subdiv::retain_cpu_topology_s02(*before->subdiv));
            }
            catch (const std::bad_alloc &) {
              /* The already captured independent numeric/protection evidence
               * remains valid when optional topology retention fails. */
              canonical_before.retained_topology.reset();
            }
          }
        }
      }
      catch (const std::bad_alloc &) {
        canonical_before = {};
      }
    }
    const MultiresLocalCommitResult local_result =
        layer_route == bke::multires_journal::LayerLocalRoute::Full ?
            MultiresLocalCommitResult::NotApplicable :
            multires_sculpt_layer_commit_top_level_local(
                *mesh, *mmd, *layer, *ccg, changes, ss, *pbvh, &commit_route_reason);
    if (local_result == MultiresLocalCommitResult::Success) {
      if (commit_route_trace) {
        std::printf(
            "[LAYER_COMMIT_ROUTE] route=LOCAL reason=%s level=%d top=%d dirty_grids=%d/%d "
            "ccg_cpu_mib=%.3f total_ms=%.3f\n",
            commit_route_reason,
            ccg->level,
            mmd->totlvl,
            int(changes.position_grids.size()),
            ccg->grids_num,
            double(ccg->positions.size()) * double(sizeof(float3)) / (1024.0 * 1024.0),
            (BLI_time_now_seconds() - commit_route_start) * 1000.0);
        std::fflush(stdout);
      }
      /* Optional post-publication diagnostics must not turn a successfully
       * published master into a retryable commit on STL allocation failure. */
      try {
        if (canonical_oracle_requested) {
          /* Pointer/stack binding observation only. Does not prove cage,
           * evaluator numeric refinement, concurrency or reusable ownership. */
          const bool bound = ccg->subdiv &&
              bke::subdiv::displacement_matches_shape_key_binding(
                  *ccg->subdiv, *mesh, *mmd, multires_texture_mapping_matrix(*mmd, *object));
          std::printf("[PERF06_CANONICAL_LIVE_BINDING] result=%s authority=0\n",
                      bound ? "OBSERVED_MATCH" : "NOT_ADMITTED");
        }
        multires_perf06_canonical_interior_probe(
            *mesh, *mmd, *ccg, changes.position_grids.as_span(),
            perf02_requested && perf02_scope, canonical_before, *pbvh,
            perf02_requested && perf02_scope &&
                bke::multires_journal::native_batch_probe_enabled() &&
                ss.multires_ccg_view_valid() &&
                ss.multires_owner.key() == bke::multires_owner::Key{
                    object->id.session_uid, mesh->id.session_uid, mmd->modifier.persistent_uid},
            multires_texture_mapping_matrix(*mmd, *object));
        multires_perf06_shadow_normal_history(*ccg, changes.position_grids.as_span(),
            perf02_requested && perf02_scope && ss.multires_mutation_probe.exclusive_active() &&
            ss.multires_ccg_view_valid() &&
            ss.multires_owner.key() == bke::multires_owner::Key{
                object->id.session_uid, mesh->id.session_uid, mmd->modifier.persistent_uid});
      }
      catch (const std::bad_alloc &) {
        ccg->xperf_normal_history.reset();
        std::printf("[PERF06_CANONICAL_FULL_ORACLE] result=INCONCLUSIVE reason=allocation authority=0\n");
        std::fflush(stdout);
      }
      /* All canonical probes finished. Do not retain diagnostic arrays or
       * topology while arming the next (potentially dense) baseline. */
      canonical_before = {};
      ccg->dirty.coords = false;
      ccg->dirty.hidden = false;
      ccg->dirty.masks = false;
      multires_sculpt_changes_clear(ss, *pbvh);
      /* PERF03-A: start a diagnostic layer observation window after successful
       * staged publication, not from a dirty flag or a legacy coarse write.
       * The first commit is still the existing explicit legacy control.
       * Dense oracle and independent sparse modes are mutually exclusive.
       * Neither mode grants native layer authority or a native-base permit. */
      const char *layer_coverage = BLI_getenv("BLENDER_MULTIRES_LAYER_COVERAGE_PERF03");
      if (perf02_requested && layer_coverage && std::strcmp(layer_coverage, "1") == 0 &&
          r_local_surface_preserved &&
          bke::multires_owner::master_generation_probe_enabled() &&
          ss.multires_owner.key() == bke::multires_owner::Key{
              object->id.session_uid, mesh->id.session_uid, mmd->modifier.persistent_uid})
      {
        /* The persistent layer is already committed. Failure to arm a new
         * diagnostic window must not return a retryable master failure. */
        try {
          if (bke::multires_journal::baseline_enabled()) {
            multires_journal_capture_baseline(ss, *ccg);
          }
          else {
            multires_perf02_sparse_arm(ss, *ccg);
          }
          multires_perf03_bind_layer_observation(*mesh, *mmd, *ccg);
          std::printf("[PERF03_LAYER_COVERAGE_BOUNDARY] dense=%d sparse=%d authority=0\n",
                      int(bke::multires_journal::baseline_enabled()),
                      int(multires_perf02_independent_shadow_enabled()));
        }
        catch (const std::bad_alloc &) {
          /* Retire partial diagnostic evidence, not the committed master or
           * any unrelated live channels. The next stroke has no coverage
           * authority from this failed observation. */
          std::lock_guard lock(ccg->sculpt_dirty_position_grids_mutex);
          ccg->sculpt_journal_baseline.retire();
          ccg->sculpt_sparse_prewrite.unknown_before_write();
          ccg->sculpt_layer_observation = {};
          std::printf("[PERF03_LAYER_COVERAGE_BOUNDARY] result=REFUSED reason=allocation master_committed=1 authority=0\n");
        }
        std::fflush(stdout);
      }
      /* COMMIT_KEEP_CCG_V1: the local solver only publishes persistent layer
       * deltas. Positions, normals, masks and topology in the live CCG are
       * already the current sculpt result. Certify this path explicitly;
       * never infer it from clean dirty flags after a global/native reshape. */
      if (r_local_surface_preserved) {
        *r_local_surface_preserved = true;
      }
      return true;
    }
    /* The independent precommit reference is normally retired here.
     * F22-F1: keep only old canonical positions in a separately requested
     * bounded fallback observation. No publication permission. */
    Array<float3> global_before;
    const char *global_env = BLI_getenv("BLENDER_MULTIRES_LAYER_F22_GLOBAL_PROTECTION");
    const bool global_probe = global_env && std::strcmp(global_env, "1") == 0;
    const char *repair_env = BLI_getenv("BLENDER_MULTIRES_LAYER_PROTECTED_REPAIR_STABLE01");
    const bool repair_requested = repair_env && std::strcmp(repair_env, "1") == 0;
    const int64_t global_count = ccg->positions.size();
    const bool global_layout = ccg->grid_size > 1 &&
        int64_t(ccg->grid_size) * ccg->grid_size == ccg->grid_area &&
        ccg->grid_area > 0 && global_count > 0 && global_count <= 1048576 &&
        global_count == int64_t(ccg->grids_num) * ccg->grid_area &&
        ccg->level == mmd->totlvl && !ccg->dirty.masks && !ccg->dirty.hidden &&
        (ccg->masks.is_empty() || ccg->masks.size() == global_count) &&
        (ccg->grid_hidden.is_empty() || (ccg->grid_hidden.size() == ccg->grids_num &&
                                       ccg->grid_hidden.group_size() == ccg->grid_area));
    if ((global_probe || repair_requested) && global_layout) {
      try {
        if (canonical_before.positions.size() == global_count) {
          global_before = std::move(canonical_before.positions);
        }
        else if (auto old = multires_perf06_full_reference(*mesh, *mmd, *ccg)) {
          global_before = std::move(old->positions);
        }
      }
      catch (const std::bad_alloc &) {
        global_before = {};
      }
    }
    canonical_before = {};
    if (commit_route_trace) {
      std::printf(
          "[LAYER_COMMIT_ROUTE] route=GLOBAL reason=%s local_result=%s level=%d top=%d "
          "dirty_grids=%d/%d full=%d mask_dirty=%d hidden_dirty=%d ccg_cpu_mib=%.3f\n",
          commit_route_reason,
          local_result == MultiresLocalCommitResult::Failure ? "FAILURE" : "NOT_APPLICABLE",
          ccg->level,
          mmd->totlvl,
          int(changes.position_grids.size()),
          ccg->grids_num,
          int(changes.positions_full),
          int(ccg->dirty.masks),
          int(ccg->dirty.hidden),
          double(ccg->positions.size()) * double(sizeof(float3)) / (1024.0 * 1024.0));
      std::fflush(stdout);
    }

    const bool live_displacement_active = mmd->sculpt_displacement_enabled != 0 &&
                                          mmd->sculpt_displacement_texture != nullptr &&
                                          mmd->sculpt_displacement_strength != 0.0f;
    const char *compose_env = BLI_getenv("BLENDER_SCULPT_COMMIT_SKIP_COMPOSE");
    /* Equal-level reshape overwrites every displacement from CCG before
     * converting to tangent space. Lower-level propagation still needs the
     * composed reference. Keep live procedural displacement on its legacy path. */
    const bool ordinary_compose_skip = !ccg->dirty.masks && !ccg->dirty.hidden &&
        !bke::multires_layers::correction_stage_present(*mmd) &&
        !CustomData_external_test(&mesh->corner_data, CD_MDISPS);
    const bool compose_skip_requested = compose_env ?
        (compose_env[0] == '1' && compose_env[1] == '\0') : ordinary_compose_skip;
    const bool skip_reference_compose = compose_skip_requested &&
                                        ccg->level == mmd->totlvl &&
                                        !live_displacement_active;
    const bool compose_trace = multires_layer_commit_trace_enabled();
    const double compose_start = compose_trace ? BLI_time_now_seconds() : 0.0;
    double phase_start = compose_start;
    const auto trace_phase = [&](const char *phase) {
      if (!compose_trace) {
        return;
      }
      const double now = BLI_time_now_seconds();
      std::printf("[LAYER_COMMIT_PHASE] phase=%s level=%d top=%d dirty_grids=%d full=%d ms=%.3f\n",
                  phase, ccg->level, mmd->totlvl, int(changes.position_grids.size()),
                  int(changes.positions_full), (now - phase_start) * 1000.0);
      std::fflush(stdout);
      phase_start = now;
    };
    int64_t skipped_reference_samples = 0;

    /* Validate an independently retained Mask directory before the scratch
     * copy/reshape can acquire writable CustomData. No additional checks for
     * geometry-only edits. */
    if (ccg->dirty.masks) {
      const auto *old = static_cast<const GridPaintMask *>(
          CustomData_get_layer(&mesh->corner_data, CD_GRID_PAINT_MASK));
      if (!old || MEM_allocN_len(old) < size_t(mesh->corners_num) * sizeof(GridPaintMask) ||
          ccg->masks.is_empty() || ccg->masks.size() != ccg->positions.size()) {
        return fail();
      }
      for (int corner = 0; corner < mesh->corners_num; ++corner) {
        const GridPaintMask &grid = old[corner];
        if (!grid.data) {
          continue;
        }
        if (grid.level < 1 || grid.level > 13) {
          return fail();
        }
        const int side = bke::subdiv::grid_size_from_level(grid.level);
        if (MEM_allocN_len(grid.data) < size_t(side) * side * sizeof(float)) {
          return fail();
        }
      }
    }

    /* Reshape writes displacement AND masks. Isolate both on a temporary mesh;
     * never use the live base as conversion scratch storage. The CCG being
     * reshaped already contains the visible layer stack, so make that same
     * composed stack the reshape reference. Starting from the unlayered base
     * makes the detail-preserving reshape reinterpret layer edits against the
     * wrong reference surface and can introduce grid-like artifacts. */
    Mesh *scratch = BKE_mesh_copy_for_eval(*mesh);
    if (!scratch) {
      return fail();
    }
    BLI_SCOPED_DEFER([&]() { BKE_id_free(nullptr, scratch); });
    trace_phase("scratch_copy");
    Vector<const MultiresSculptLayer *> effective_layers;
    Vector<const MultiresSculptLayer *> effective_other_layers;
    effective_layers.reserve(mmd->sculpt_layers.count());
    effective_other_layers.reserve(std::max(0, mmd->sculpt_layers.count() - 1));
    for (const MultiresSculptLayer &candidate : mmd->sculpt_layers) {
      if (!bke::multires_layers::is_effective(candidate)) {
        continue;
      }
      effective_layers.append(&candidate);
      if (&candidate != layer) {
        effective_other_layers.append(&candidate);
      }
    }
    if (!bke::multires_layers::base_deltas_apply(*mmd, scratch->vert_positions_for_write())) {
      return fail();
    }
    scratch->tag_positions_changed();
    MDisps *scratch_base = static_cast<MDisps *>(CustomData_get_layer_for_write(
        &scratch->corner_data, CD_MDISPS, scratch->corners_num));
    if (!scratch_base) {
      return fail();
    }
    /* Validate descriptors once before parallel work. Publication remains transactional. */
    for (const MultiresSculptLayer *visible_layer : effective_layers) {
      for (int corner = 0; corner < mesh->corners_num; corner++) {
        if (!scratch_base[corner].disps || !visible_layer->disps ||
            corner >= visible_layer->grids_num ||
            visible_layer->disps[corner].level != mmd->totlvl ||
            scratch_base[corner].totdisp != visible_layer->disps[corner].totdisp) {
          return fail();
        }

        /* V4.5 sparse Sculpt Layers: a null per-grid payload is an implicit
         * all-zero contribution, not an invalid layer. */
        const float (*layer_grid)[3] = visible_layer->disps[corner].disps;
        if (layer_grid == nullptr) {
          continue;
        }
        if (skip_reference_compose) {
          skipped_reference_samples += scratch_base[corner].totdisp;
        }
      }
    }
    if (!skip_reference_compose) {
      /* Each corner owns an independent displacement grid. Compose all effective layers in one
       * parallel pass to improve locality and avoid a layer-major full-grid traversal. */
      threading::parallel_for(IndexRange(mesh->corners_num), 1, [&](const IndexRange range) {
        for (const int corner : range) {
          MDisps &base_grid = scratch_base[corner];
          for (const MultiresSculptLayer *visible_layer : effective_layers) {
            const float (*layer_grid)[3] = visible_layer->disps[corner].disps;
            if (layer_grid == nullptr) {
              continue;
            }
            const float strength = visible_layer->strength;
            for (int i = 0; i < base_grid.totdisp; i++) {
              for (int axis = 0; axis < 3; axis++) {
                base_grid.disps[i][axis] += layer_grid[i][axis] * strength;
              }
            }
          }
        }
      });
    }
    /* Live procedural displacement belongs to the evaluated reference, not to
     * recorded layer offsets. Include it during reshape and remove it below. */
    if (compose_trace) {
      std::fprintf(stdout,
                   "[LAYER_COMMIT_REFERENCE] mode=%s reshape=%d top=%d live=%d "
                   "skipped_samples=%lld prepare=%.3fms\n",
                   skip_reference_compose ? "SKIP_EQUAL_LEVEL" : "COMPOSE",
                   ccg->level,
                   mmd->totlvl,
                   int(live_displacement_active),
                   static_cast<long long>(skipped_reference_samples),
                   (BLI_time_now_seconds() - compose_start) * 1000.0);
      std::fflush(stdout);
    }
    MultiresReshapeContext live_context{};
    bool live_context_created = false;
    if (live_displacement_active) {
      if (!multires_reshape_context_create_from_ccg(&live_context, ccg, scratch, mmd->totlvl)) {
        return fail();
      }
      live_context_created = true;
    }
    BLI_SCOPED_DEFER([&]() {
      if (live_context_created) {
        multires_reshape_context_free(&live_context);
      }
    });
    const int live_side = live_context_created ? live_context.top.grid_size : 0;
    const MultiresTextureEvaluation live_texture = live_context_created ?
        multires_texture_evaluation(*mesh, *mmd) : MultiresTextureEvaluation{};
    const auto live_delta = [&](const int corner, const int i) {
      if (!live_context_created) {
        return 0.0f;
      }
      const GridCoord coord{corner,
                            float(i % live_side) / float(live_side - 1),
                            float(i / live_side) / float(live_side - 1)};
      const PTexCoord ptex = multires_reshape_grid_coord_to_ptex(&live_context, &coord);
      return multires_texture_displacement_sample(
          live_texture, *ccg->subdiv, ptex.ptex_face_index, ptex.u, ptex.v);
    };
    if (live_context_created) {
      for (int corner = 0; corner < mesh->corners_num; corner++) {
        for (int i = 0; i < scratch_base[corner].totdisp; i++) {
          scratch_base[corner].disps[i][2] += live_delta(corner, i);
        }
      }
    }
    trace_phase("reference_compose");
    if (!multiresModifier_reshapeFromCCG_disposable(mmd->totlvl, *scratch, *ccg)) {
      return fail();
    }
    trace_phase("native_reshape");
    const MDisps *base = static_cast<const MDisps *>(
        CustomData_get_layer(&mesh->corner_data, CD_MDISPS));
    MDisps *result = static_cast<MDisps *>(CustomData_get_layer_for_write(
        &scratch->corner_data, CD_MDISPS, scratch->corners_num));
    if (!result) {
      return fail();
    }
    /* Stage all candidate deltas in the isolated result. Any invalid grid or
     * non-finite component aborts before a single live layer value is changed. */
    for (int corner = 0; corner < mesh->corners_num; corner++) {
      if (!result[corner].disps || result[corner].level != mmd->totlvl ||
          result[corner].totdisp != base[corner].totdisp) {
        return fail();
      }
    }
    Array<int> extract_ok(mesh->corners_num, 1);
    /* PERF06-C02: do not materialize previously implicit grids when the
     * complete extracted candidate is bit-equivalent to implicit +0.
     * Preserve negative zero and every nonzero value. Default only in the
     * ordinary exact-level candidate; never compact an existing allocation
     * or change descriptor metadata. Keep historic diagnostic controls. */
    const char *zero_env = BLI_getenv("BLENDER_MULTIRES_LAYER_KEEP_IMPLICIT_ZERO_PERF06");
    const bool ordinary_sparse = !perf02_requested && !global_probe && !repair_requested &&
        ccg->level == mmd->totlvl && !ccg->dirty.masks && !ccg->dirty.hidden &&
        !live_displacement_active && std::isfinite(layer->strength) && layer->strength > 0.0f &&
        !bke::multires_layers::correction_stage_present(*mmd) &&
        !CustomData_external_test(&mesh->corner_data, CD_MDISPS);
    const bool keep_implicit_zero = zero_env ? std::strcmp(zero_env, "1") == 0 : ordinary_sparse;
    Array<uint8_t> keep_null(keep_implicit_zero ? mesh->corners_num : 0, uint8_t(0));
    const auto extract_range = [&](const IndexRange range) {
      for (const int corner : range) {
        bool implicit_zero = keep_implicit_zero && layer->disps[corner].disps == nullptr &&
                             base[corner].level == mmd->totlvl &&
                             base[corner].totdisp == result[corner].totdisp;
        for (int i = 0; i < result[corner].totdisp; i++) {
          float3 delta = float3(result[corner].disps[i]) - float3(base[corner].disps[i]);
          for (const MultiresSculptLayer *other : effective_other_layers) {
            /* Sparse null payloads represent zero displacement. Descriptor
             * metadata was validated above while composing scratch_base. */
            if (other->disps[corner].disps != nullptr) {
              delta -= float3(other->disps[corner].disps[i]) * other->strength;
            }
          }
          if (live_context_created) {
            delta.z -= live_delta(corner, i);
          }
          delta /= layer->strength;
          if (!std::isfinite(delta.x) || !std::isfinite(delta.y) ||
              !std::isfinite(delta.z))
          {
            extract_ok[corner] = 0;
            break;
          }
          copy_v3_v3(result[corner].disps[i], delta);
          if (implicit_zero) {
            for (int axis = 0; axis < 3; ++axis) {
              if (delta[axis] != 0.0f || std::signbit(delta[axis])) {
                implicit_zero = false;
                break;
              }
            }
            if (implicit_zero) {
              /* Null skips the addition in read_displacement_grid(). An
               * allocated +0 page does not: -0 + +0 may change sign bits.
               * Replay the prefix in native stack order, using the same
               * vector expression. Reject an unproven omission. */
              float3 prefix(base[corner].disps[i]);
              for (const MultiresSculptLayer *prior : effective_layers) {
                if (prior == layer) {
                  break;
                }
                if (prior->disps[corner].disps) {
                  prefix += float3(prior->disps[corner].disps[i]) * prior->strength;
                }
              }
              float3 added = prefix;
              added += delta * layer->strength;
              implicit_zero = bke::multires_layers::implicit_zero_sample_equivalent(
                  delta, prefix, added);
            }
          }
        }
        if (keep_implicit_zero) {
          keep_null[corner] = uint8_t(implicit_zero && extract_ok[corner]);
        }
      }
    };
    if (live_context_created) {
      /* Procedural texture evaluation may own shared state. Preserve its serial behavior. */
      extract_range(IndexRange(mesh->corners_num));
    }
    else {
      threading::parallel_for(IndexRange(mesh->corners_num), 1, extract_range);
    }
    for (const int corner : IndexRange(mesh->corners_num)) {
      if (!extract_ok[corner]) {
        return fail();
      }
    }
    trace_phase("extract_active_layer");
    /* S03a: bounded exact protection repair in the existing isolated scratch.
     * The candidate is accepted ONLY after independent whole-surface replay.
     * Legacy candidate and C02 omission decisions remain untouched on refusal.
     * This is an explicit experimental route, not a production permit. */
    if (repair_requested) {
      using bke::multires_reconstruction_audit::finite_exact;
      using bke::multires_reconstruction_audit::protected_repair_slot_valid;
      struct RepairEntry {
        int grid, offset;
        float3 previous, restored;
      };
      constexpr size_t repair_limit = 4096;
      std::vector<RepairEntry> repair_entries;
      bool applied = false;
      uint64_t protected_count = 0, legacy_changed = 0, repaired_changed = 0;
      uint64_t other_changed = 0;
      const auto try_repair = [&]() -> bool {
        if (!global_layout || global_before.size() != global_count ||
            !layer->disps || !result || layer->grids_num != ccg->grids_num ||
            layer->grids_num != mesh->corners_num ||
            MEM_allocN_len(layer->disps) < size_t(layer->grids_num)*sizeof(MDisps) ||
            MEM_allocN_len(result) < size_t(layer->grids_num)*sizeof(MDisps) ||
            (keep_implicit_zero && keep_null.size()!=layer->grids_num) ||
            !t1532_geometry_only || !BLI_thread_is_main() || ss.cache || ss.filter_cache ||
            ss.expand_cache || DEG_is_evaluated_id(&object->id) || DEG_is_evaluated_id(&mesh->id) ||
            ID_REAL_USERS(&mesh->id) != 1 || object->id.lib || object->id.override_library ||
            mesh->id.lib || mesh->id.override_library || mesh->key || !object->modifiers.is_single() ||
            (mmd->flags & eMultiresModifierFlag_UseSculptBaseMesh) ||
            mmd->sculpt_layers.count() > 16 || live_displacement_active ||
            !bke::multires_reconstruction_audit::rebuild_payload_fits(
                uint64_t(global_count), uint64_t(global_count), sizeof(float3),
                64ULL * 1024 * 1024))
        {
          return false;
        }
        const int area = ccg->grid_area;
        const size_t bytes = size_t(area) * sizeof(float3);
        Array<MDisps> directory(layer->grids_num);
        for (const int g : directory.index_range()) {
          const MDisps &old = layer->disps[g];
          const MDisps &candidate = result[g];
          if (old.level != mmd->totlvl || old.totdisp != area ||
              candidate.level != mmd->totlvl || candidate.totdisp != area ||
              (old.disps && MEM_allocN_len(old.disps) < bytes) ||
              !candidate.disps || candidate.disps==old.disps ||
              MEM_allocN_len(candidate.disps) < bytes)
          {
            return false;
          }
          directory[g] = candidate;
          if (keep_implicit_zero && keep_null[g]) directory[g].disps = nullptr;
        }
        const auto protected_slot = [&](int64_t slot) {
          return (!ccg->masks.is_empty() && ccg->masks[slot] == 1.0f) ||
                 (!ccg->grid_hidden.is_empty() &&
                  bool(ccg->grid_hidden[slot / area][slot % area]));
        };
        for (int64_t slot = 0; slot < global_count; ++slot) {
          const float mask = ccg->masks.is_empty() ? 0.0f : ccg->masks[slot];
          if (!std::isfinite(mask) || mask < 0.0f || mask > 1.0f) return false;
          if (!protected_slot(slot)) continue;
          ++protected_count;
          if (!finite_exact(global_before[slot], ccg->positions[slot])) return false;
          const int g = int(slot / area), i = int(slot % area);
          if (!directory[g].disps) continue;
          const float3 old = layer->disps[g].disps ?
                                 float3(layer->disps[g].disps[i]) : float3(0.0f);
          const float3 proposed(directory[g].disps[i]);
          if (finite_exact(old, proposed)) continue;
          if (!std::isfinite(old.x) || !std::isfinite(old.y) || !std::isfinite(old.z) ||
              repair_entries.size() == repair_limit) return false;
          repair_entries.push_back({g, i, proposed, old});
        }
        if (!protected_count || repair_entries.empty()) return false;
        /* Same non-owning DNA descriptor contract as S02's preview. */
        MultiresModifierData candidate_mmd = dna::shallow_copy(*mmd);
        Array<MultiresSculptLayer> stack(mmd->sculpt_layers.count());
        int k = 0, active_count = 0;
        for (const MultiresSculptLayer &entry : mmd->sculpt_layers) {
          stack[k] = entry;
          stack[k].prev = k ? &stack[k - 1] : nullptr;
          stack[k].next = k + 1 < stack.size() ? &stack[k + 1] : nullptr;
          if (&entry == layer) {
            stack[k].disps = directory.data();
            ++active_count;
          }
          ++k;
        }
        if (active_count != 1 || k != stack.size()) return false;
        candidate_mmd.sculpt_layers.first = &stack.first();
        candidate_mmd.sculpt_layers.last = &stack.last();
        auto baseline = multires_perf06_full_reference(*mesh, candidate_mmd, *ccg);
        if (!baseline || baseline->positions.size() != global_count) return false;
        Array<float3> baseline_positions = std::move(baseline->positions);
        baseline.reset();
        /* All allocations and selected entries were prepared above. Roll back
         * only scratch pages on every refusal or allocation exception. */
        BLI_SCOPED_DEFER([&]() {
          if (!applied) {
            for (const RepairEntry &entry : repair_entries) {
              copy_v3_v3(result[entry.grid].disps[entry.offset], entry.previous);
            }
          }
        });
        for (const RepairEntry &entry : repair_entries) {
          copy_v3_v3(result[entry.grid].disps[entry.offset], entry.restored);
        }
        auto repaired = multires_perf06_full_reference(*mesh, candidate_mmd, *ccg);
        if (!repaired || repaired->positions.size() != global_count) return false;
        bool exact_repair = true;
        for (int64_t slot = 0; slot < global_count; ++slot) {
          const bool protect = protected_slot(slot);
          const float3 &old = global_before[slot];
          const float3 &live = ccg->positions[slot];
          const float3 &baseline = baseline_positions[slot];
          const float3 &next = repaired->positions[slot];
          if (protect) {
            legacy_changed += !finite_exact(old, baseline);
            repaired_changed += !finite_exact(old, next);
          }
          else {
            other_changed += !finite_exact(baseline, next);
          }
          exact_repair &= protected_repair_slot_valid(old, live, baseline, next, protect);
        }
        if (!exact_repair) return false;
        /* Retain proven original payloads in the existing scratch candidate.
         * The normal global pointer-exchange transaction still owns stores. */
        applied = true;
        return true;
      };
      try {
        try_repair();
      }
      catch (const std::bad_alloc &) {
        /* Scope rollback already restored all scratch stores. */
      }
      std::printf("[STABLE01_S03_REPAIR] result=%s selected=%llu protected=%llu "
                  "legacy_changed=%llu repaired_changed=%llu other_changed=%llu "
                  "master_stores=0 authority=0\n",
                  applied ? "ACCEPTED_SCRATCH" : "REFUSED_LEGACY",
                  static_cast<unsigned long long>(repair_entries.size()),
                  static_cast<unsigned long long>(protected_count),
                  static_cast<unsigned long long>(legacy_changed),
                  static_cast<unsigned long long>(repaired_changed),
                  static_cast<unsigned long long>(other_changed));
      std::fflush(stdout);
    }
    GridPaintMask *masks = ccg->dirty.masks ? static_cast<GridPaintMask *>(
        CustomData_get_layer_for_write(&scratch->corner_data, CD_GRID_PAINT_MASK,
                                      scratch->corners_num)) : nullptr;
    GridPaintMask *dst = nullptr;
    if (ccg->dirty.masks) {
      /* A10.6: a missing target is not a successful Mask publication.
       * The independent Mask writer handles materialization; this mixed
       * reshape route must refuse before exchanging any persistent layer. */
      const auto *old = static_cast<const GridPaintMask *>(
          CustomData_get_layer(&mesh->corner_data, CD_GRID_PAINT_MASK));
      const size_t directory_bytes = size_t(mesh->corners_num) * sizeof(GridPaintMask);
      if (!old || !masks || MEM_allocN_len(old) < directory_bytes ||
          MEM_allocN_len(masks) < directory_bytes) {
        return fail();
      }
      for (int corner = 0; corner < mesh->corners_num; corner++) {
        const GridPaintMask &staged = masks[corner];
        const GridPaintMask &previous = old[corner];
        /* The Mask master may own a finer lattice than geometry. Validate
         * its own allocation and never downgrade a retained descriptor. */
        if (!staged.data || staged.level < mmd->totlvl || staged.level > 13 ||
            (previous.data && (previous.level < 1 || previous.level > 13 ||
                              staged.level < previous.level))) {
          return fail();
        }
        const int mask_side = bke::subdiv::grid_size_from_level(staged.level);
        const size_t mask_area = size_t(mask_side) * mask_side;
        if (MEM_allocN_len(staged.data) < mask_area * sizeof(float)) {
          return fail();
        }
        for (size_t i = 0; i < mask_area; i++) {
          if (!std::isfinite(staged.data[i]) || staged.data[i] < 0.0f ||
              staged.data[i] > 1.0f) {
            return fail();
          }
        }
      }
      /* Writable acquisition can detach CustomData. Complete it before
       * swapping any layer payload; a refused acquisition cannot leave a
       * half-published active layer. Clean Mask paths do not acquire it. */
      mesh->runtime->multires_master_writes.before_grid_mask_write();
      dst = static_cast<GridPaintMask *>(CustomData_get_layer_for_write(
          &mesh->corner_data, CD_GRID_PAINT_MASK, mesh->corners_num));
      if (!dst || MEM_allocN_len(dst) < directory_bytes) {
        return fail();
      }
    }
    trace_phase("validate_masks");
    /* Compare protected extracted payload bits before swapping pointers.
     * An implicit descriptor and a zero allocation are distinct; count
     * payload components only here, not descriptor equivalence. */
    uint64_t protected_payload_changed = 0;
    bool global_observed = global_probe && global_layout && global_before.size() == global_count;
    /* STABLE01-A1: diagnostic indexing must independently establish the
     * active payload extent. Refusal does not alter the legacy transaction. */
    if (global_observed) {
      for (int g = 0; g < ccg->grids_num; ++g) {
        const MDisps &old = layer->disps[g];
        const MDisps &candidate = result[g];
        if (old.level != mmd->totlvl || old.totdisp != ccg->grid_area ||
            candidate.level != mmd->totlvl || candidate.totdisp != ccg->grid_area ||
            (old.disps && MEM_allocN_len(old.disps) < size_t(ccg->grid_area) * sizeof(float3)) ||
            !candidate.disps ||
            MEM_allocN_len(candidate.disps) < size_t(ccg->grid_area) * sizeof(float3))
        {
          global_observed = false;
          break;
        }
      }
    }
    if (global_observed) {
      for (int g = 0; g < ccg->grids_num; ++g) {
        for (int i = 0; i < ccg->grid_area; ++i) {
          const int64_t slot = int64_t(g) * ccg->grid_area + i;
          const float mask = ccg->masks.is_empty() ? 0.0f : ccg->masks[slot];
          const bool hidden = !ccg->grid_hidden.is_empty() && bool(ccg->grid_hidden[g][i]);
          if (mask != 1.0f && !hidden) continue;
          const float3 old = layer->disps[g].disps ? float3(layer->disps[g].disps[i]) : float3(0.0f);
          const float3 candidate = keep_implicit_zero && keep_null[g] ? old : float3(result[g].disps[i]);
          bool changed = false;
          for (int axis = 0; axis < 3; ++axis) {
            changed |= std::memcmp(&old[axis], &candidate[axis], sizeof(float)) != 0;
          }
          protected_payload_changed += uint64_t(changed);
        }
      }
    }
    /* All participating storage was acquired and validated above. */
    mesh->runtime->multires_master_writes.before_layer_payload_write();
    int kept_implicit_grids = 0;
    for (int corner = 0; corner < mesh->corners_num; corner++) {
      if (keep_implicit_zero && keep_null[corner]) {
        /* Scratch retains ownership of its full candidate; no pointer exchange. */
        ++kept_implicit_grids;
        continue;
      }
      /* Both buffers are exclusively owned and have identical dimensions.
       * Transfer the validated result; scratch destruction releases the old
       * layer buffer. Keep each grid's hidden bitmap and metadata in place. */
      std::swap(layer->disps[corner].disps, result[corner].disps);
    }
    if (dst) {
      for (int corner = 0; corner < mesh->corners_num; corner++) {
        std::swap(dst[corner].data, masks[corner].data);
        std::swap(dst[corner].level, masks[corner].level);
      }
    }
    if (keep_implicit_zero && commit_route_trace) {
      std::printf("[PERF06_KEEP_IMPLICIT_ZERO] grids=%d authority=0\n", kept_implicit_grids);
      std::fflush(stdout);
    }
    trace_phase("publish");
    if (global_probe) {
      /* A failed post-store diagnostic must not turn a committed master into
       * a retryable failure. The detached reference cannot alter live CCG. */
      try {
        std::unique_ptr<SubdivCCG> fresh;
        if (global_observed) fresh = multires_perf06_full_reference(*mesh, *mmd, *ccg);
        if (!fresh || fresh->positions.size() != global_count ||
            fresh->grid_size != ccg->grid_size || fresh->grids_num != ccg->grids_num) {
          std::printf("[PERF06_F22_GLOBAL_PROTECTION] result=INCONCLUSIVE reason=scope authority=0\n");
        }
        else {
          using bke::multires_reconstruction_audit::Metrics;
          Metrics old_live, old_new, live_new;
          using bke::multires_reconstruction_audit::ProtectionTransition;
          std::array<uint64_t, size_t(ProtectionTransition::Count)> transitions{};
          uint64_t invalid_masks = 0, reported = 0, transition_reported = 0;
          uint64_t changed_boundary = 0, changed_interior = 0;
          for (int64_t slot = 0; slot < global_count; ++slot) {
            const int g = int(slot / ccg->grid_area), i = int(slot % ccg->grid_area);
            const float mask = ccg->masks.is_empty() ? 0.0f : ccg->masks[slot];
            const bool hidden = !ccg->grid_hidden.is_empty() && bool(ccg->grid_hidden[g][i]);
            if (!std::isfinite(mask) || mask < 0.0f || mask > 1.0f) ++invalid_masks;
            if (mask != 1.0f && !hidden) continue;
            const uint64_t previous_old_live = old_live.bit_changed;
            const uint64_t previous_old_new = old_new.bit_changed;
            const uint64_t previous_nonfinite = old_live.nonfinite + old_new.nonfinite + live_new.nonfinite;
            old_live.add(global_before[slot], ccg->positions[slot]);
            old_new.add(global_before[slot], fresh->positions[slot]);
            const uint64_t previous = live_new.bit_changed;
            live_new.add(ccg->positions[slot], fresh->positions[slot]);
            const auto transition = bke::multires_reconstruction_audit::protection_transition(
                old_live.bit_changed != previous_old_live,
                old_new.bit_changed != previous_old_new,
                live_new.bit_changed != previous,
                previous_nonfinite == old_live.nonfinite + old_new.nonfinite + live_new.nonfinite);
            ++transitions[size_t(transition)];
            if (transition != ProtectionTransition::Unchanged) {
              const int x = i % ccg->grid_size, y = i / ccg->grid_size;
              const bool boundary = x == 0 || y == 0 ||
                                    x == ccg->grid_size - 1 || y == ccg->grid_size - 1;
              changed_boundary += uint64_t(boundary);
              changed_interior += uint64_t(!boundary);
              if (transition_reported < 128) {
                ++transition_reported;
                std::printf("[STABLE01_B3_PROTECTED_SLOT] grid=%d offset=%d transition=%u "
                            "boundary=%d hidden=%d mask=%.9g authority=0\n",
                            g, i, unsigned(transition), int(boundary), int(hidden), double(mask));
              }
            }
            if (live_new.bit_changed != previous && reported < 128) {
              ++reported;
              std::printf("[PERF06_F22_GLOBAL_PROTECTION_SAMPLE] grid=%d offset=%d hidden=%d mask=%.9g authority=0\n",
                          g, i, int(hidden), double(mask));
            }
          }
          const bool valid = old_live.comparable() && old_new.comparable() && live_new.comparable() && !invalid_masks;
          std::printf("[STABLE01_B3_PROTECTION] samples=%llu unchanged=%llu before_publication=%llu "
                      "publication_only=%llu restored=%llu all_distinct=%llu invalid=%llu "
                      "boundary=%llu interior=%llu omitted=%llu authority=0\n",
                      static_cast<unsigned long long>(live_new.samples),
                      static_cast<unsigned long long>(transitions[size_t(ProtectionTransition::Unchanged)]),
                      static_cast<unsigned long long>(transitions[size_t(ProtectionTransition::BeforePublication)]),
                      static_cast<unsigned long long>(transitions[size_t(ProtectionTransition::PublicationOnly)]),
                      static_cast<unsigned long long>(transitions[size_t(ProtectionTransition::Restored)]),
                      static_cast<unsigned long long>(transitions[size_t(ProtectionTransition::AllDistinct)]),
                      static_cast<unsigned long long>(transitions[size_t(ProtectionTransition::Invalid)]),
                      static_cast<unsigned long long>(changed_boundary),
                      static_cast<unsigned long long>(changed_interior),
                      static_cast<unsigned long long>(changed_boundary + changed_interior - transition_reported));
          std::printf("[PERF06_F22_GLOBAL_PROTECTION] result=%s samples=%llu old_live_changed=%llu "
                      "old_new_changed=%llu live_new_changed=%llu payload_changed=%llu omitted=%llu authority=0\n",
                      !valid ? "INCONCLUSIVE" : (old_live.bit_changed || old_new.bit_changed || live_new.bit_changed) ? "MISMATCH" : "EXACT",
                      static_cast<unsigned long long>(live_new.samples),
                      static_cast<unsigned long long>(old_live.bit_changed),
                      static_cast<unsigned long long>(old_new.bit_changed),
                      static_cast<unsigned long long>(live_new.bit_changed),
                      static_cast<unsigned long long>(protected_payload_changed),
                      static_cast<unsigned long long>(live_new.bit_changed - reported));
        }
      }
      catch (const std::bad_alloc &) {
        std::printf("[PERF06_F22_GLOBAL_PROTECTION] result=INCONCLUSIVE reason=allocation authority=0\n");
      }
      std::fflush(stdout);
    }
    if (commit_route_trace) {
      std::printf("[LAYER_COMMIT_GLOBAL_TOTAL] reason=%s level=%d top=%d total_ms=%.3f\n",
                  commit_route_reason,
                  ccg->level,
                  mmd->totlvl,
                  (BLI_time_now_seconds() - commit_route_start) * 1000.0);
      std::fflush(stdout);
    }
  }
  ccg->dirty.coords = false;
  ccg->dirty.hidden = false;
  ccg->dirty.masks = false;
  multires_sculpt_changes_clear(ss, *pbvh);
  if (perf02_sparse_capture_candidate) {
    multires_perf02_sparse_arm(ss, *ccg);
  }
  if (t15_capture_candidate) {
    multires_journal_capture_baseline(ss, *ccg);
    t1534_capture_publication(*mesh, *ccg);
  }
  else if (region_mode != T1534Mode::Off) {
    t1534_forget_verified(*ccg);
  }
  if (timed_native) {
    std::printf("[T1537_TIMING] route=%s reason=%s grids=%lld oracle=%d "
                "writer_ms=%.3f copy_ms=%.3f flush_ms=%.3f\n",
                region_committed ? "REGIONAL" : "GLOBAL", region_reason,
                static_cast<long long>(region_grid_count), int(region_oracle),
                region_writer_ms, region_copy_ms,
                (BLI_time_now_seconds() - region_flush_start) * 1000.0);
    std::fflush(stdout);
  }
  return true;
}

bool multires_flush_sculpt_updates(Object *object, bool *r_local_surface_preserved)
{
  using namespace bke::multires_journal;
  UnboundNativeBoundary boundary(multires_native_boundary_gate(object));
  if (!boundary) {
    if (r_local_surface_preserved) {
      *r_local_surface_preserved = false;
    }
    native_batch_record("FLUSH_BUSY", true);
    return false;
  }
  if (!multires_native_ccg_witness_valid(object)) {
    if (r_local_surface_preserved) {
      *r_local_surface_preserved = false;
    }
    return false;
  }
  return multires_flush_sculpt_updates_impl(object, r_local_surface_preserved);
}

static bool multires_flush_visibility_for_extract_impl(Object &object)
{
  SculptSession *ss = object.runtime->sculpt_session;
  if (!ss || !ss->subdiv_ccg) { return false; }
  SubdivCCG &ccg = *ss->subdiv_ccg;
  if (!ccg.dirty.hidden) { return true; }
  auto *pbvh = bke::object::pbvh_get(object);
  if (ccg.dirty.coords || !ss->multires_modifier || !pbvh ||
      pbvh->type() != bke::pbvh::Type::Grids) { return false; }
  MultiresModifierData *mmd = nullptr;
  for (ModifierData &md : object.modifiers) {
    if (md.type == eModifierType_Multires &&
        reinterpret_cast<MultiresModifierData *>(&md) == ss->multires_modifier)
    {
      mmd = reinterpret_cast<MultiresModifierData *>(&md);
      break;
    }
  }
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  if (!mmd || ccg.level != mmd->sculptlvl ||
      !bke::facesets_visibility_rc2::publication_input_valid(
          mesh, *mmd, ccg, bke::facesets_visibility_rc2::enabled())) {
    return false;
  }
  multires_sculpt_changes_sync(*ss, *pbvh, ccg);
  if (ss->change_set.topology_changed) { return false; }
  if (ccg.dirty.masks) {
    const BitVector<> *subset = ss->change_set.masks_full ? nullptr : &ss->change_set.mask_grids;
    if (!multires_flush_mask_updates_impl(ccg, mesh, mmd->totlvl, subset)) { return false; }
    ccg.dirty.masks = false;
    /* This domain committed even if the following visibility import refuses.
     * Preserve the independent pending visibility footprint for retry. */
    ss->change_set.mask_grids.fill(false);
    ss->change_set.masks_full = false;
  }
  const bool imported = !bke::facesets_visibility_rc2::enabled() && ccg.level == mmd->totlvl ?
      bke::facesets_visibility_rc2::import_legacy_exact(mesh, *mmd, ccg) :
      bke::facesets_visibility_rc2::import_native(mesh, *mmd, &ccg, 0);
  if (!imported) { return false; }
  ccg.dirty.hidden = false;
  multires_sculpt_changes_clear(*ss, *pbvh);
  std::printf("[HR_EXTRACT_VISIBILITY_FLUSH] level=%d top=%d reshape=0\n", ccg.level, mmd->totlvl);
  std::fflush(stdout);
  return true;
}

bool multires_flush_visibility_for_extract(Object &object)
{
  using namespace bke::multires_journal;
  UnboundNativeBoundary boundary(multires_native_boundary_gate(&object));
  if (!boundary) {
    native_batch_record("VISIBILITY_BUSY", true);
    return false;
  }
  return multires_native_ccg_witness_valid(&object) &&
         multires_flush_visibility_for_extract_impl(object);
}

/* Mask brushes publish their own domain before a later level/geometry change.
 * Native fill/invert tools keep the absolute replacement path. */
bool multires_flush_mask_brush_updates(Object &object)
{
  using namespace bke::multires_journal;
  UnboundNativeBoundary boundary(multires_native_boundary_gate(&object));
  if (!boundary) {
    native_batch_record("MASK_BUSY", true);
    return false;
  }
  if (!multires_native_ccg_witness_valid(&object)) {
    return false;
  }
  SculptSession *ss = object.runtime->sculpt_session;
  if (!ss) { return true; }
  if (!ss->subdiv_ccg) {
    const auto *mmd = bke::multires_layers::base_modifier(object);
    return !mmd || mmd->totlvl == 0 || multires_mask_sync_from_base(*id_cast<Mesh *>(object.data), mmd->totlvl);
  }
  if (!ss->subdiv_ccg->dirty.masks) { return true; }
  SubdivCCG &ccg = *ss->subdiv_ccg;
  bke::pbvh::Tree *pbvh = bke::object::pbvh_get(object);
  if (!ss->multires_modifier || !pbvh || pbvh->type() != bke::pbvh::Type::Grids) {
    return false;
  }
  /* Resolve original stack membership before dereferencing a cached modifier.
   * Exact-level masks have independent storage even if coordinates/visibility
   * are pending. Coarse delta semantics remain unchanged and conservative. */
  const MultiresModifierData *original_mmd = nullptr;
  for (const ModifierData &md : object.modifiers) {
    if (md.type == eModifierType_Multires &&
        reinterpret_cast<const MultiresModifierData *>(&md) == ss->multires_modifier) {
      original_mmd = reinterpret_cast<const MultiresModifierData *>(&md);
      break;
    }
  }
  if (!original_mmd || ccg.level != original_mmd->sculptlvl) { return false; }
  const bool other_pending = ccg.dirty.coords || ccg.dirty.hidden;
  if (other_pending && ccg.level != original_mmd->totlvl) { return false; }
  multires_sculpt_changes_sync(*ss, *pbvh, ccg);
  if (ss->change_set.topology_changed) { return false; }
  const BitVector<> *subset = ss->change_set.masks_full ? nullptr : &ss->change_set.mask_grids;
  /* Diagnostic pilot only, scoped to this verified original-object route.
   * Other native writers are not covered, so do not retain the payload ID
   * across calls or authorize cache reuse. */
  namespace mp = bke::multires_payload;
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  const char *audit = BLI_getenv("BLENDER_MULTIRES_MASK_WRITER_T12");
  const bool requested = audit && audit[0] == '1' && audit[1] == '\0';
  bool owner_valid = false;
  if (requested) {
    for (const ModifierData &md : object.modifiers) {
      if (md.type == eModifierType_Multires &&
          reinterpret_cast<const MultiresModifierData *>(&md) == ss->multires_modifier) {
        owner_valid = ss->multires_owner.key() ==
            bke::multires_owner::Key{object.id.session_uid, mesh.id.session_uid, md.persistent_uid};
        break;
      }
    }
  }
  mp::MutationLedger diagnostic(owner_valid ? ss->multires_owner.epoch() : 0);
  const mp::Stamp stamp = owner_valid ?
      diagnostic.register_payload(bke::multires_changes::Channel::Masks) : mp::Stamp{};
  /* Synthetic failure after source preflight, before writable acquisition.
   * Check selected persistent descriptor/value fingerprints and the stamp.
   * This intentionally adds work only in the opt-in native test, never in
   * the benchmark or ordinary Sculpt path. No simulated rollback. */
  const char *fault = requested ? BLI_getenv("BLENDER_MULTIRES_MASK_PREFLIGHT_FAULT_T12") : nullptr;
  if (stamp.payload && fault && std::strcmp(fault,"1") == 0) {
    auto fingerprint = [&](uint64_t &hash, int &selected) {
      hash = 1469598103934665603ULL;
      selected = 0;
      const auto *grids = static_cast<const GridPaintMask *>(
          CustomData_get_layer(&mesh.corner_data,CD_GRID_PAINT_MASK));
      multires_commit_hash_int(hash, grids != nullptr);
      if (subset && subset->size() != ccg.grids_num) { return false; }
      if (ccg.grids_num != mesh.corners_num) { return false; }
      for (int i=0; i<ccg.grids_num; ++i) {
        if (subset && !(*subset)[i]) { continue; }
        ++selected;
        multires_commit_hash_int(hash,i);
        if (!grids) { continue; }
        const GridPaintMask &grid=grids[i];
        multires_commit_hash_int(hash,grid.level);
        multires_commit_hash_int(hash,grid.data != nullptr);
        if (!grid.data) { continue; }
        if (grid.level<1 || grid.level>13) { return false; }
        const int side=bke::subdiv::grid_size_from_level(grid.level);
        for (int j=0; j<side*side; ++j) {
          multires_commit_hash_float(hash,grid.data[j]);
        }
      }
      return selected>0;
    };
    uint64_t before=0,after=0;
    int count_before=0,count_after=0;
    mp::WriterScope refused(diagnostic,stamp);
    const bool captured=fingerprint(before,count_before);
    const bool rejected=captured && !multires_flush_mask_updates_impl(
        ccg,mesh,ss->multires_modifier->totlvl,subset,true,&refused,true);
    const auto refusal=refused.finish(false);
    const bool unchanged=captured && fingerprint(after,count_after) &&
        before==after && count_before==count_after && diagnostic.current(stamp);
    const bool passed=rejected && unchanged && refusal==mp::WriterOutcome::Rejected;
    std::printf("[T12_MASK_PREFLIGHT_FAULT] result=%s selected=%d authoritative=0\n",
                passed ? "PASS" : "FAIL", count_before);
    std::fflush(stdout);
    if (!passed) { return false; }
  }
  mp::WriterScope writer(diagnostic, stamp);
  const bool ticket_probe = bke::multires_owner::mask_publication_ticket_probe_enabled();
  auto &master_writes = mesh.runtime->multires_master_writes;
  const uint64_t before_mask_write = ticket_probe ? master_writes.grid_mask.read() : 0;
  const bool ok = multires_flush_mask_updates_impl(ccg, mesh,
      ss->multires_modifier->totlvl, subset, true, stamp.payload ? &writer : nullptr);
  if (requested) {
    const auto outcome = stamp.payload ? writer.finish(ok) : mp::WriterOutcome::Invalid;
    std::printf("[T12_MASK_WRITER] outcome=%s axes=%u owner=%llu scope_payload=%llu "
                "content=%llu storage=%llu authoritative=0\n",
                mp::outcome_name(outcome), unsigned(writer.axes()),
                static_cast<unsigned long long>(stamp.owner),
                static_cast<unsigned long long>(stamp.payload),
                static_cast<unsigned long long>(diagnostic.lookup(stamp.payload).generation),
                static_cast<unsigned long long>(diagnostic.lookup(stamp.payload).storage));
    std::fflush(stdout);
  }
  if (!ok) { return false; }
  if (ticket_probe && ccg.level == original_mmd->totlvl) {
    const uint64_t after = master_writes.grid_mask.read();
    const bool published = master_writes.mask_publication_ticket.publish(before_mask_write, after);
    std::printf("[AUDIT17_MASK_TICKET] event=COMMIT observed=%llu accepted=%d authority=0\n",
                static_cast<unsigned long long>(after), int(published));
    std::fflush(stdout);
  }
  /* A10 storage lineage: successful master publication, not a proof of
   * evaluated-copy synchronization. No additional payload read or write. */
  const char *mask_fixture = BLI_getenv("T1539_AUDIT11_FIXTURE");
  const bool fixture_enabled = mask_fixture && std::strcmp(mask_fixture, "1") == 0;
  const char *mask_trace = BLI_getenv("BLENDER_MULTIRES_MASK_INPUT_TRACE_AUDIT17");
  if (fixture_enabled && mask_trace && std::strcmp(mask_trace, "1") == 0)
  {
    std::printf("[AUDIT17_MASK_MASTER] mesh=%p storage=%p corners=%d level=%d authority=0\n",
                static_cast<const void *>(&mesh),
                CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK),
                mesh.corners_num, ccg.level);
    std::fflush(stdout);
  }
  ccg.dirty.masks = false;
  if (other_pending) {
    /* PBVH tags are shared. Do not clear exact position journals or Hide
     * footprints when only Mask was published. A later sync can conservatively
     * revisit old mask tags; the dirty flag prevents duplicate publication. */
    ss->change_set.mask_grids.fill(false);
    ss->change_set.masks_full = false;
    std::printf("[T12_MASK_INDEPENDENT] exact=1 coords_pending=%d hidden_pending=%d\n",
                int(ccg.dirty.coords), int(ccg.dirty.hidden));
    std::fflush(stdout);
  }
  else {
    multires_sculpt_changes_clear(*ss, *pbvh);
  }
  /* A10.19: exercise the actual owner publication boundary rather than
   * only the Undo operator or next Shape Key setter. Tag after success and
   * dirty bookkeeping, never from the generic worker/scratch writer.
   * This narrow exact-level pilot cannot cover other master writers. */
  const char *owner_fixture = std::getenv("T1539_AUDIT11_FIXTURE");
  const char *owner_sync = std::getenv("BLENDER_MULTIRES_MASK_OWNER_SYNC_AUDIT17");
  if (owner_fixture && std::strcmp(owner_fixture, "1") == 0 &&
      owner_sync && std::strcmp(owner_sync, "1") == 0 &&
      BLI_thread_is_main() && !DEG_is_evaluated_id(&object.id) &&
      !DEG_is_evaluated_id(&mesh.id) && ID_REAL_USERS(&mesh.id) == 1 &&
      !object.id.lib && !mesh.id.lib && ccg.level == original_mmd->totlvl &&
      !other_pending)
  {
    DEG_id_tag_update(&mesh.id, ID_RECALC_SYNC_TO_EVAL);
    std::printf("[AUDIT17_MASK_OWNER_SYNC] mode=SYNC authority=0\n");
    std::fflush(stdout);
  }
  return true;
}

bool multires_refresh_sculpt_ccg(Object *object, MultiresModifierData *mmd)
{
  blender::bke::sculpt_cold_v01::Scope t15_trace("t15.refresh_sculpt_ccg", object);
  /* A legacy in-place refresh would detach the typed correction binding.
   * Require a new admitted modifier view instead of silently losing Low. */
  if (mmd && bke::multires_layers::correction_stage_present(*mmd)) return false;
  if (object == nullptr || mmd == nullptr || object->runtime->sculpt_session == nullptr) {
    return false;
  }

  using namespace bke::multires_journal;
  UnboundNativeBoundary boundary(multires_native_boundary_gate(object));
  if (!boundary) {
    native_batch_record("REFRESH_BUSY", true);
    return false;
  }
  if (!multires_native_ccg_witness_valid(object)) {
    return false;
  }
  SculptSession &ss = *object->runtime->sculpt_session;
  SubdivCCG *ccg = ss.subdiv_ccg;

  if (ccg == nullptr || ccg->subdiv == nullptr || ss.pbvh == nullptr) {
    return false;
  }

  Mesh *mesh = id_cast<Mesh *>(object->data);
  if (mesh == nullptr) {
    return false;
  }

  bke::subdiv::Subdiv *subdiv = ccg->subdiv;

  /* The existing evaluator contains a snapshot of the effective Sculpt
   * Layers. Re-attach it after a stack change so deleted layers are no
   * longer sampled. displacement_attach_from_multires() detaches the old
   * evaluator first. */
  bke::subdiv::displacement_attach_from_multires(
      subdiv, mesh, mmd, multires_texture_mapping_matrix(*mmd, *object));
  t15_trace.mark("rebind_evaluator");

  if (bke::multires_journal::runtime_enabled()) {
    std::lock_guard<std::mutex> lock(ccg->sculpt_dirty_position_grids_mutex);
    ccg->sculpt_journal_observation.invalidate();
    ccg->sculpt_journal_baseline.retire();
  }

  /* Geometry-only refresh of an existing CCG. A null Mask evaluator
   * with default mask updates would zero live samples and stitch zeros.
   * Keep the independent Mask channel intact, including on Layer Undo. */
  if (!BKE_subdiv_ccg_evaluate_existing(*ccg, *subdiv, nullptr, false)) {
    t15_trace.mark("evaluate_failed");
    return false;
  }
  t15_trace.mark("evaluate_existing");

  bke::pbvh::Tree &pbvh = *ss.pbvh;
  const IndexRange all_nodes(pbvh.nodes_num());

  /* Position tagging also invalidates PBVH bounds, normals and draw data. */
  pbvh.tag_positions_changed(all_nodes);
  /* update_bounds_grids also propagates and consumes the bounds journal. */
  pbvh.update_bounds_grids(ccg->positions, ccg->grid_area);
  t15_trace.mark("pbvh_bounds_invalidation");

  /* This was an evaluation refresh caused by a layer-stack operation,
   * not a Sculpt stroke. Do not feed the whole mesh into the V3 persistent
   * sculpt-change journal. */
  pbvh.clear_changes();

  ccg->dirty.coords = false;

  return true;
}
/* Caller has successfully published pending edits under the same outer
 * reservation. Retire evaluated proof before persistent storage changes;
 * PBVH retirement alone is not destruction of the MeshRuntime-owned CCG.
 * Keep the existing dirty journal; only a verified flush consumes it. */
static void multires_retire_sculpt_view_after_flush(Object *object)
{
  if (!object || !object->runtime->sculpt_session) {
    return;
  }
  SculptSession &ss = *object->runtime->sculpt_session;
  /* Do not introduce a new CCG dereference on a session whose PBVH has
   * already been retired. The old view's proof cannot be reused without
   * a new owner/view binding. */
  if (SubdivCCG *ccg = ss.pbvh ? ss.subdiv_ccg : nullptr) {
    {
      std::lock_guard lock(ccg->sculpt_region_index_mutex);
      ccg->sculpt_region_index.reset();
    }
    {
      std::lock_guard lock(ccg->sculpt_dirty_position_grids_mutex);
      ccg->sculpt_journal_baseline.retire();
      ccg->sculpt_layer_observation = {};
      ccg->sculpt_region_publication.reset();
      ccg->sculpt_region_covered_window = 0;
      ccg->sculpt_region_changed_samples = 0;
      ccg->sculpt_region_verified_owner = 0;
      ccg->sculpt_region_verified_view = 0;
      if (bke::multires_journal::sparse_prewrite_shadow_enabled()) {
        ccg->sculpt_sparse_prewrite.unknown_before_write();
      }
    }
  }
  BKE_sculptsession_free_pbvh(*object);
}

static bool multires_force_sculpt_rebuild_impl(Object *object)
{
  if (!multires_native_ccg_witness_valid(object) ||
      !multires_flush_sculpt_updates_impl(object, nullptr)) {
    return false;
  }
  multires_retire_sculpt_view_after_flush(object);
  return true;
}

bool multires_force_sculpt_rebuild(Object *object)
{
  using namespace bke::multires_journal;
  UnboundNativeBoundary boundary(multires_native_boundary_gate(object));
  if (!boundary) {
    native_batch_record("REBUILD_BUSY", true);
    return false;
  }
  return multires_force_sculpt_rebuild_impl(object);
}

/* A separately constructed PBVH must still refer to the current CCG.
 * Probe-only admission; neither witness grants a pin across destruction. */
static bool multires_shape_key_view_witness_valid(Object &object)
{
  if (!multires_native_ccg_witness_valid(&object)) {
    return false;
  }
  const SculptSession *ss = object.runtime->sculpt_session;
  if (bke::multires_journal::native_lifetime_probe_enabled() && ss && ss->pbvh &&
      ss->pbvh->type() == bke::pbvh::Type::Grids &&
      (!ss->subdiv_ccg || !ss->multires_pbvh_ccg_lifetime.matches(ss->subdiv_ccg)))
  {
    bke::multires_journal::native_batch_record("SHAPEKEY_PBVH_WITNESS_INVALID", true);
    return false;
  }
  return true;
}

bke::shape_key_value_transaction::Outcome multires_try_set_shape_key_value(
    Object &object, Key &key, KeyBlock &key_block, const float target, const bool allow_local)
{
  using namespace bke::multires_journal;
  using bke::shape_key_value_transaction::Outcome;
  if (!BLI_thread_is_main() || DEG_is_evaluated_id(&object.id) || !object.runtime ||
      (object.mode & OB_MODE_SCULPT) == 0 || BKE_key_from_object(&object) != &key ||
      BLI_findindex(&key.block, &key_block) < 0 ||
      !std::isfinite(key_block.curval) || !std::isfinite(target))
  {
    return Outcome::Refused;
  }

  /* Same optional native batch gate used by level/rebuild/external writers.
   * It excludes participating diagnostic writers, not session destruction. */
  UnboundNativeBoundary boundary(multires_native_boundary_gate(&object));
  if (!boundary) {
    native_batch_record("SHAPEKEY_BUSY", true);
    return Outcome::Refused;
  }
  if (!multires_shape_key_view_witness_valid(object)) {
    return Outcome::Refused;
  }
  const SculptSession *ss = object.runtime->sculpt_session;
  if (ss && (ss->cache || ss->filter_cache || ss->expand_cache)) {
    return Outcome::Refused;
  }

  /* Use the internal operations under this outer boundary, never reacquire
   * the non-reentrant gate from commit() or force_sculpt_rebuild(). */
  /* Revalidate both witnesses after flush; the existing fallback must also
   * refuse if an intervening operation invalidated the borrowed view. */
  /* Observational only: reacquire the live session on each call, and do
   * not hold a borrowed native view across the transaction. */
  const auto trace_shape_lifetime = [&](const char *phase, const char *route) {
    if (!native_lifetime_probe_enabled()) {
      return;
    }
    const SculptSession *live = object.runtime ? object.runtime->sculpt_session : nullptr;
    const auto witness = live && live->subdiv_ccg ?
                             live->subdiv_ccg->sculpt_lifetime_witness.observe().lock() :
                             nullptr;
    std::printf("[AUDIT12_SHAPE_LIFETIME] phase=%s route=%s generation=%llu\n",
                phase, route,
                static_cast<unsigned long long>(witness ? witness->generation : 0));
    std::fflush(stdout);
  };
  trace_shape_lifetime("BEFORE", "PENDING");
  const auto outcome = bke::shape_key_value_transaction::apply(
      key_block.curval,
      target,
      true,
      [&]() {
        return multires_flush_sculpt_updates_impl(&object, nullptr) &&
               multires_shape_key_view_witness_valid(object);
      },
      [&]() {
        return allow_local && bke::multires_layers::shape_key_fast_update(object, key, key_block);
      },
      [&]() {
        return multires_shape_key_view_witness_valid(object) &&
               multires_force_sculpt_rebuild_impl(&object);
      });
  trace_shape_lifetime("AFTER", outcome == Outcome::Local ? "LOCAL" :
                                outcome == Outcome::Global ? "GLOBAL" :
                                outcome == Outcome::Refused ? "REFUSED" : "UNCHANGED");
  if (native_batch_probe_enabled()) {
    native_batch_record("SHAPEKEY_TRANSACTION", outcome == Outcome::Refused);
  }
  return outcome;
}

/* D4D5C0/E/F/G: exercise the REAL clean SculptSession/CCG/PBVH
 * retirement and depsgraph rebuild in a disposable process. The previous
 * evaluator is identified only by its non-reused census generation, never
 * by a pointer retained across graph evaluation. This tests view lifecycle
 * and exact preservation of the visited channels; not live publication. */
bool multires_rc2_clean_rebuild_probe(Object &object, Depsgraph &depsgraph, Main &bmain)
{
  const auto enabled=[](const char *key) {
    const char *v=std::getenv(key);
    return v && std::strcmp(v,"1")==0;
  };
  const char *phase=std::getenv("BSE_RC2_IO_PHASE");
  const auto fail=[](const char *reason) {
    std::printf("[STABLE01_RC2_CLEAN_REBUILD_FAILURE] reason=%s authority=0\n",reason);
    std::fflush(stdout);
    return false;
  };
  if (!G.background || !BLI_thread_is_main() || !phase ||
      (std::strcmp(phase,"q09_reopen")!=0 && std::strcmp(phase,"q09_import_reopen")!=0) ||
      !enabled("BSE_RC2_CORRECTED_EVAL") || !enabled("BSE_RC2_CLEAN_REBUILD") ||
      !enabled("BLENDER_MULTIRES_READER_CENSUS_RC2") ||
      object.type!=OB_MESH || object.mode!=OB_MODE_SCULPT ||
      std::strcmp(object.id.name+2,"RC2_RESIDUAL_IO_SOURCE")!=0 ||
      DEG_is_evaluated_id(&object.id) || object.id.lib || object.id.override_library ||
      !object.data || !object.modifiers.is_single() ||
      multires_publication_recovery_required(object))
    return fail("scope");
  Mesh *mesh=id_cast<Mesh *>(object.data);
  if (!mesh || DEG_is_evaluated_id(&mesh->id) || ID_REAL_USERS(&mesh->id)!=1 ||
      mesh->id.lib || mesh->id.override_library || mesh->key ||
      CustomData_external_test(&mesh->corner_data,CD_MDISPS))
    return fail("owner");
  const auto modifier=[&]() -> MultiresModifierData * {
    if (!object.modifiers.is_single()) return nullptr;
    for (ModifierData &md : object.modifiers) {
      if (md.type==eModifierType_Multires)
        return reinterpret_cast<MultiresModifierData *>(&md);
    }
    return nullptr;
  };
  const auto clean_view=[&](MultiresModifierData *mmd) -> SubdivCCG * {
    SculptSession *ss=object.runtime->sculpt_session;
    auto *pbvh=bke::object::pbvh_get(object);
    if (!mmd || !ss || !pbvh || pbvh->type()!=bke::pbvh::Type::Grids ||
        ss->multires_modifier!=mmd || ss->cache || ss->filter_cache || ss->expand_cache ||
        !ss->multires_ccg_view_valid() || !ss->subdiv_ccg) return nullptr;
    auto *ccg=ss->subdiv_ccg;
    if (!ccg->subdiv || ccg->dirty.coords || ccg->dirty.masks || ccg->dirty.hidden ||
        ccg->level!=mmd->totlvl || ccg->level!=mmd->sculptlvl ||
        ccg->positions.is_empty() || ccg->positions.size()>131072 ||
        ccg->normals.size()!=ccg->positions.size()) return nullptr;
    return ccg;
  };
  try {
    MultiresModifierData *mmd=modifier();
    SculptSession *ss=object.runtime->sculpt_session;
    /* Ensure the same real editor preparation as the pending probe, but
     * only while the original CCG is clean. Never seed dirty coordinates. */
    if (!mmd || !ss || !ss->subdiv_ccg || !ss->multires_ccg_view_valid() ||
        ss->subdiv_ccg->dirty.coords || ss->subdiv_ccg->dirty.masks ||
        ss->subdiv_ccg->dirty.hidden || ss->cache || ss->filter_cache || ss->expand_cache ||
        std::strcmp(mmd->modifier.name,"RC2_Q09_CORRECTED_FIXTURE")!=0 ||
        !bke::multires_layers::correction_stage_present(*mmd))
      return fail("initial_view");
    if (!bke::object::pbvh_get(object))
      BKE_sculpt_update_object_for_edit(&depsgraph,&object,false);
    mmd=modifier();
    if (object.data!=&mesh->id) return fail("mesh_replaced");
    SubdivCCG *ccg=clean_view(mmd);
    const auto *layer=mmd ? bke::multires_layers::active(*mmd) : nullptr;
    if (!ccg || !layer) return fail("clean_view");
    bke::subdiv::MultiresReaderObservation before;
    if (!bke::subdiv::displacement_observe_multires_readers_rc2(
            *ccg->subdiv,*mesh,*mmd,*layer,before,true) ||
        !before.registered || !before.generation) return fail("reader_before");
    const auto owner_uid=mmd->modifier.persistent_uid;
    const auto layer_uid=layer->sculpt_uid;
    const auto samples=ccg->positions.size();
    std::vector<unsigned char> bytes;
    if (!multires_rc2_carry_geometry_witness(*mesh,*mmd,*ccg,bytes,false))
      return fail("before_bytes");
    const auto inventory=bke::multires_layers::inspect_storage(*mmd,*mesh,true);
    if (inventory.rejected || inventory.binding!=bke::multires_owner::Binding::Matched)
      return fail("before_inventory");
    std::vector<float3> normals(ccg->normals.begin(),ccg->normals.end());
    bool old_after_pbvh=false,complete_after_pbvh=false;
    if (!multires_force_sculpt_rebuild(&object) ||
        !object.runtime->sculpt_session || object.runtime->sculpt_session->pbvh ||
        !bke::subdiv::displacement_reader_generation_rc2(
            before.generation,old_after_pbvh,complete_after_pbvh))
      return fail("pbvh_retirement");
    /* No further use of ccg, layer, ss or mmd borrowed above. */
    DEG_id_tag_update(&object.id,ID_RECALC_GEOMETRY);
    BKE_scene_graph_evaluated_ensure(&depsgraph,&bmain);
    BKE_sculpt_update_object_for_edit(&depsgraph,&object,false);
    if (object.data!=&mesh->id) return fail("original_replaced");
    mmd=modifier();
    ccg=clean_view(mmd);
    layer=mmd ? bke::multires_layers::active(*mmd) : nullptr;
    if (!ccg || !layer || mmd->modifier.persistent_uid!=owner_uid ||
        layer->sculpt_uid!=layer_uid || ccg->positions.size()!=samples)
      return fail("new_view");
    bke::subdiv::MultiresReaderObservation after;
    bool old_after_rebuild=false,complete_after_rebuild=false;
    if (!bke::subdiv::displacement_observe_multires_readers_rc2(
            *ccg->subdiv,*mesh,*mmd,*layer,after,true) ||
        !after.registered || !after.generation || after.generation==before.generation ||
        !bke::subdiv::displacement_reader_generation_rc2(
            before.generation,old_after_rebuild,complete_after_rebuild) ||
        (!old_after_pbvh && old_after_rebuild))
      return fail("new_reader");
    if (!multires_rc2_carry_geometry_witness(*mesh,*mmd,*ccg,bytes,true))
      return fail("master_or_view_bytes");
    uint64_t normal_diff=0;
    for (int64_t j=0;j<samples;++j)
      normal_diff+=!bke::multires_reconstruction_audit::finite_exact(normals[j],ccg->normals[j]);
    if (normal_diff) return fail("normals");
    const auto next_inventory=bke::multires_layers::inspect_storage(*mmd,*mesh,true);
    if (next_inventory.rejected || next_inventory.binding!=inventory.binding ||
        next_inventory.bytes!=inventory.bytes ||
        next_inventory.descriptors!=inventory.descriptors ||
        next_inventory.materialized!=inventory.materialized)
      return fail("channel_inventory");
    using bke::multires_changes::Channel;
    std::printf("[STABLE01_RC2_CLEAN_REBUILD] result=MATCH uid=%d samples=%lld "
                "old_after_pbvh=%d old_after_rebuild=%d generation_changed=1 "
                "registry_complete=%d pbvh_rebuilt=1 positions_diff=0 normals_diff=0 "
                "master_diff=0 mask_grids=%llu visibility_grids=%llu color_grids=%llu "
                "faceset_grids=%llu master_stores=0 authority=0\n",
                layer_uid,static_cast<long long>(samples),int(old_after_pbvh),int(old_after_rebuild),
                int(before.complete && after.complete && complete_after_pbvh && complete_after_rebuild),
                static_cast<unsigned long long>(inventory.materialized[size_t(Channel::Masks)]),
                static_cast<unsigned long long>(inventory.materialized[size_t(Channel::Visibility)]),
                static_cast<unsigned long long>(inventory.materialized[size_t(Channel::Colors)]),
                static_cast<unsigned long long>(inventory.materialized[size_t(Channel::FaceSets)]));
    std::fflush(stdout);
    return true;
  }
  catch (...) { return fail("exception"); }
}

bool multires_try_set_sculpt_level(Object &object, MultiresModifierData &mmd, const int level)
{
  if (!BLI_thread_is_main() || DEG_is_evaluated_id(&object.id) || level < 0 ||
      level > mmd.totlvl || !object.runtime)
  {
    return false;
  }
  bool member = false;
  for (ModifierData &md : object.modifiers) {
    if (&md == &mmd.modifier && md.type == eModifierType_Multires) {
      member = true;
      break;
    }
  }
  Mesh *mesh = BKE_mesh_from_object(&object);
  if (!member || !mesh || !multires_publication_recovery_admitted(&object)) {
    return false;
  }
  if (level == mmd.sculptlvl) {
    return true;
  }
  const SculptSession *ss = object.runtime->sculpt_session;
  if (ss && (ss->cache || ss->filter_cache || ss->expand_cache)) {
    return false;
  }
  const bool to_base = mmd.sculptlvl > 0 && level == 0;
  const bool from_base = mmd.sculptlvl == 0 && level > 0;
  /* L0 transitions can write the shared persistent mask. Until a
   * shared-owner storage protocol exists, refuse that case. */
  if ((to_base || from_base) && ID_REAL_USERS(&mesh->id) > 1) {
    return false;
  }
  using namespace bke::multires_journal;
  UnboundNativeBoundary boundary(multires_native_boundary_gate(&object));
  if (!boundary) {
    native_batch_record("REBUILD_BUSY", true);
    return false;
  }
  /* Commit old-level pending edits and retire the PBVH before any mask
   * synchronization. Keep the same diagnostic boundary through the
   * transition rather than reacquiring it after the first write. */
  if (!multires_force_sculpt_rebuild_impl(&object)) {
    return false;
  }
  const bool mask_ok = to_base ? multires_mask_sync_to_base(*mesh) :
                       from_base ? multires_mask_sync_from_base(*mesh, mmd.totlvl) : true;
  if (!mask_ok) {
    /* The old level stays selected. A clean retired view may be rebuilt
     * later. Allocation-level rollback is a separate native test gate. */
    return false;
  }
  mmd.sculptlvl = level;
  return true;
}

bool multires_force_external_reload(Object *object, const char *filepath)
{
  if (!BLI_thread_is_main() || !object || !filepath || DEG_is_evaluated_id(&object->id)) {
    return false;
  }
  Mesh *mesh = BKE_mesh_from_object(object);
  if (!mesh || ID_REAL_USERS(&mesh->id) > 1 || !mesh->corner_data.external ||
      !CustomData_external_test(&mesh->corner_data, CD_MDISPS))
  {
    return false;
  }
  const SculptSession *ss = object->runtime->sculpt_session;
  /* Retiring resident external storage while a live SculptSession borrows
   * it requires a native lifetime protocol, even for an idle sculpt tool. */
  if (ss && (ss->subdiv_ccg || ss->cache || ss->filter_cache || ss->expand_cache)) {
    return false;
  }
  using namespace bke::multires_journal;
  UnboundNativeBoundary boundary(multires_native_boundary_gate(object));
  if (!boundary) {
    native_batch_record("EXTERNAL_RELOAD_BUSY", true);
    return false;
  }
  for (ModifierData &md : object->modifiers) {
    if (md.type == eModifierType_Multires &&
        !reinterpret_cast<MultiresModifierData *>(&md)->sculpt_layers.is_empty()) {
      BKE_modifier_set_error(object, &md, "External reload cannot migrate Sculpt Layers yet");
      return false;
    }
  }
  if (!multires_native_ccg_witness_valid(object) ||
      !multires_flush_sculpt_updates_impl(object, nullptr)) {
    return false;
  }

  if (!CustomData_external_path_has_layers(mesh->corner_data, mesh->id, filepath, CD_MASK_MDISPS)) {
    return false;
  }

  /* Keep the old path through publication and all refusal paths. */
  multires_retire_sculpt_view_after_flush(object);
  mesh->runtime->multires_master_writes.before_layout_change();
  STRNCPY(mesh->corner_data.external->filepath, filepath);
  CustomData_external_reload(&mesh->corner_data, &mesh->id, CD_MASK_MDISPS, mesh->corners_num);
  return true;
}

/* reset the multires levels to match the number of mdisps */
static int get_levels_from_disps(Object *ob)
{
  Mesh *mesh = id_cast<Mesh *>(ob->data);
  const OffsetIndices faces = mesh->faces();
  int totlvl = 0;

  const MDisps *mdisp = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh->corner_data, CD_MDISPS));

  for (const int i : faces.index_range()) {
    for (const int corner : faces[i]) {
      const MDisps *md = &mdisp[corner];
      if (md->totdisp == 0) {
        continue;
      }

      while (true) {
        const int side = (1 << (totlvl - 1)) + 1;
        const int lvl_totdisp = side * side;
        if (md->totdisp == lvl_totdisp) {
          break;
        }
        if (md->totdisp < lvl_totdisp) {
          totlvl--;
        }
        else {
          totlvl++;
        }
      }

      break;
    }
  }

  return totlvl;
}

void multiresModifier_set_levels_from_disps(MultiresModifierData *mmd, Object *ob)
{
  Mesh *mesh = id_cast<Mesh *>(ob->data);
  const MDisps *mdisp;

  if (BMEditMesh *em = mesh->runtime->edit_mesh.get()) {
    mdisp = static_cast<const MDisps *>(CustomData_get_layer(&em->bm->ldata, CD_MDISPS));
  }
  else {
    mdisp = static_cast<const MDisps *>(CustomData_get_layer(&mesh->corner_data, CD_MDISPS));
  }

  if (mdisp) {
    mmd->totlvl = get_levels_from_disps(ob);
    mmd->lvl = std::min(mmd->lvl, mmd->totlvl);
    mmd->sculptlvl = std::min(mmd->sculptlvl, mmd->totlvl);
    mmd->renderlvl = std::min(mmd->renderlvl, mmd->totlvl);
  }
}

static void multires_set_tot_mdisps(Mesh *mesh, const int lvl)
{
  mesh->runtime->multires_master_writes.before_layout_change();
  MDisps *mdisps = static_cast<MDisps *>(
      CustomData_get_layer_for_write(&mesh->corner_data, CD_MDISPS, mesh->corners_num));

  if (mdisps) {
    for (int i = 0; i < mesh->corners_num; i++, mdisps++) {
      mdisps->totdisp = multires_grid_tot[lvl];
      mdisps->level = lvl;
    }
  }
}

static void multires_copy_grid(float (*gridA)[3],
                               float (*gridB)[3],
                               const int sizeA,
                               const int sizeB)
{
  int x, y, j, skip;

  if (sizeA > sizeB) {
    skip = (sizeA - 1) / (sizeB - 1);

    for (j = 0, y = 0; y < sizeB; y++) {
      for (x = 0; x < sizeB; x++, j++) {
        copy_v3_v3(gridA[y * skip * sizeA + x * skip], gridB[j]);
      }
    }
  }
  else {
    skip = (sizeB - 1) / (sizeA - 1);

    for (j = 0, y = 0; y < sizeA; y++) {
      for (x = 0; x < sizeA; x++, j++) {
        copy_v3_v3(gridA[j], gridB[y * skip * sizeB + x * skip]);
      }
    }
  }
}

/* Reallocate gpm->data at a lower resolution and copy values over
 * from the original high-resolution data */
static void multires_grid_paint_mask_downsample(GridPaintMask *gpm, const int level)
{
  if (level < gpm->level) {
    const int gridsize = CCG_grid_size(level);
    float *data = MEM_new_array_zeroed<float>(size_t(square_i(gridsize)), __func__);

    for (int y = 0; y < gridsize; y++) {
      for (int x = 0; x < gridsize; x++) {
        data[y * gridsize + x] = paint_grid_paint_mask(gpm, level, x, y);
      }
    }

    MEM_delete(gpm->data);
    gpm->data = data;
    gpm->level = level;
  }
}

/* Caller has flushed and retired the sculpt view under its outer
 * reservation. No second fallible publication after layer truncation. */
static void multires_del_higher_impl(MultiresModifierData *mmd, Object *ob, const int lvl)
{
  Mesh *mesh = id_cast<Mesh *>(ob->data);
  const OffsetIndices faces = mesh->faces();
  const int levels = mmd->totlvl - lvl;
  mesh->runtime->multires_master_writes.before_layout_change();
  MDisps *mdisps;
  GridPaintMask *gpm;

  multires_set_tot_mdisps(mesh, mmd->totlvl);
  multiresModifier_ensure_external_read(mesh, mmd);
  mdisps = static_cast<MDisps *>(
      CustomData_get_layer_for_write(&mesh->corner_data, CD_MDISPS, mesh->corners_num));
  gpm = static_cast<GridPaintMask *>(
      CustomData_get_layer_for_write(&mesh->corner_data, CD_GRID_PAINT_MASK, mesh->corners_num));

  if (mdisps && levels > 0) {
    if (lvl > 0) {
      const int nsize = multires_side_tot[lvl];
      const int hsize = multires_side_tot[mmd->totlvl];

      for (const int i : faces.index_range()) {
        for (const int corner : faces[i]) {
          MDisps *mdisp = &mdisps[corner];
          const int totdisp = multires_grid_tot[lvl];

          float (*disps)[3] = MEM_new_array_zeroed<float[3]>(totdisp, "multires disps");

          if (mdisp->disps != nullptr) {
            float (*ndisps)[3] = disps;
            float (*hdisps)[3] = mdisp->disps;
            multires_copy_grid(ndisps, hdisps, nsize, hsize);
            MEM_delete(mdisp->disps);
          }
          /* FACESETS_RC7_HIDDEN_FIX_A: visibility also exists on zero-displacement grids. */
          if (mdisp->hidden) {
            BLI_bitmap *gh = multires_mdisps_downsample_hidden(mdisp->hidden, mdisp->level, lvl);
            MEM_delete(mdisp->hidden);
            mdisp->hidden = gh;
          }

          mdisp->disps = disps;
          mdisp->totdisp = totdisp;
          mdisp->level = lvl;

          if (gpm) {
            multires_grid_paint_mask_downsample(&gpm[corner], lvl);
          }
        }
      }
    }
    else {
      multires_customdata_delete(mesh);
    }
  }

  multires_set_tot_level(ob, mmd, lvl);
}

/* Level synchronization has its own entry point, so keep its existing
 * preflight while holding the reservation across native grid truncation. */
static void multires_del_higher(MultiresModifierData *mmd, Object *ob, const int lvl)
{
  using namespace bke::multires_journal;
  UnboundNativeBoundary boundary(multires_native_boundary_gate(ob));
  if (!boundary) {
    native_batch_record("DELETE_HIGHER_BUSY", true);
    BKE_modifier_set_error(ob, &mmd->modifier, "Multires mutation batch is active");
    return;
  }
  if (!multires_force_sculpt_rebuild_impl(ob)) {
    BKE_modifier_set_error(ob, &mmd->modifier,
                           "Cannot truncate Multires levels while sculpt publication failed");
    return;
  }
  multires_del_higher_impl(mmd, ob, lvl);
}

/* Validate every descriptor and every surviving sample before freeing any grid.
 * Deleted detail does not need a high-resolution scan. Null layer payloads are
 * implicit zero grids and must remain sparse after truncation. */
static bool multires_delete_higher_validate(const MultiresModifierData &mmd,
                                           const Mesh &mesh,
                                           const int level)
{
  if (mmd.totlvl < 1 || mmd.totlvl > 13 || level < 0 || level >= mmd.totlvl ||
      !bke::multires_layers::compatible(mmd, mesh))
  {
    return false;
  }
  if (mmd.sculpt_color_grids) {
    if (mmd.sculpt_color_grids_num != mesh.corners_num || mmd.sculpt_color_level < 1 ||
        mmd.sculpt_color_level > 13)
    {
      return false;
    }
    const int area = multires_grid_tot[mmd.sculpt_color_level];
    for (int corner = 0; corner < mesh.corners_num; corner++) {
      const MultiresColorGrid &grid = mmd.sculpt_color_grids[corner];
      if (grid.colors && (grid.level != mmd.sculpt_color_level || grid.totcolor != area)) {
        return false;
      }
    }
  }
  for (const MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
    if (!attribute.grids) continue;
    if (attribute.grids_num != mesh.corners_num || attribute.level < 1 || attribute.level > 13) {
      return false;
    }
    const int area = multires_grid_tot[attribute.level];
    for (int corner = 0; corner < mesh.corners_num; corner++) {
      const MultiresColorGrid &grid = attribute.grids[corner];
      if (grid.colors && (grid.level != attribute.level || grid.totcolor != area)) {
        return false;
      }
    }
  }
  if (mmd.sculpt_face_set_grids) {
    if (mmd.sculpt_face_set_grids_num != mesh.corners_num || mmd.sculpt_face_set_level < 1 ||
        mmd.sculpt_face_set_level > 13)
    {
      return false;
    }
    const int area = multires_grid_tot[mmd.sculpt_face_set_level];
    for (int corner = 0; corner < mesh.corners_num; corner++) {
      const MultiresFaceSetGrid &grid = mmd.sculpt_face_set_grids[corner];
      if (grid.ids && (grid.level != mmd.sculpt_face_set_level || grid.totid != area)) {
        return false;
      }
    }
  }
  if (level == 0) {
    return true;
  }
  const int old_side = multires_side_tot[mmd.totlvl];
  const int new_side = multires_side_tot[level];
  const int step = (old_side - 1) / (new_side - 1);
  const auto finite_samples = [&](const MDisps &grid) {
    if (!grid.disps) {
      return true;
    }
    for (int y = 0; y < new_side; y++) {
      for (int x = 0; x < new_side; x++) {
        const float *sample = grid.disps[y * step * old_side + x * step];
        if (!std::isfinite(sample[0]) || !std::isfinite(sample[1]) ||
            !std::isfinite(sample[2]))
        {
          return false;
        }
      }
    }
    return true;
  };
  const MDisps *base = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  for (int corner = 0; corner < mesh.corners_num; corner++) {
    if (!finite_samples(base[corner])) {
      return false;
    }
    for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
      if (!finite_samples(layer.disps[corner])) {
        return false;
      }
    }
  }
  return true;
}

static void multires_sculpt_layers_delete_higher(MultiresModifierData &mmd, const int level)
{
  bke::multires_layers::weight_hot_delta_cache_invalidate();
  const int old_side = multires_side_tot[mmd.totlvl];
  const int new_side = level > 0 ? multires_side_tot[level] : 0;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    for (int corner = 0; corner < layer.grids_num; corner++) {
      MDisps &grid = layer.disps[corner];
      float (*disps)[3] = nullptr;
      BLI_bitmap *hidden = nullptr;
      if (level > 0) {
        if (grid.disps) {
          disps = MEM_new_array_uninitialized<float[3]>(multires_grid_tot[level],
                                                      "truncated sculpt layer grid");
          multires_copy_grid(disps, grid.disps, new_side, old_side);
        }
        if (grid.hidden) {
          hidden = multires_mdisps_downsample_hidden(grid.hidden, grid.level, level);
        }
      }
      MEM_SAFE_DELETE(grid.disps);
      MEM_SAFE_DELETE(grid.hidden);
      grid.disps = disps;
      grid.hidden = hidden;
      grid.level = level;
      grid.totdisp = level > 0 ? multires_grid_tot[level] : 0;
    }
    if (level == 0) {
      MEM_SAFE_DELETE(layer.disps);
      layer.grids_num = 0;
    }
    layer.level = level;
    /* Keep L0 deltas, identity, Strength, visibility, groups and REC. Polypaint
     * and Face Set master grids retain their own stored resolution: the base
     * topology and its corner indices have not changed. */
  }
}

void multiresModifier_del_levels(MultiresModifierData *mmd,
                                 Scene *scene,
                                 Object *ob,
                                 const int direction)
{
  Mesh *mesh = BKE_mesh_from_object(ob);
  const int lvl = multires_get_level(scene, ob, mmd, false, true);
  if (direction != 1 || lvl < 0 || lvl >= mmd->totlvl) {
    BKE_modifier_set_error(ob, &mmd->modifier, "No higher Multires levels to delete");
    return;
  }
  /* Do not truncate a lattice that still owns unresolved correction keys.
   * Refuse even a clean or absent sculpt CCG, before flushing or retirement. */
  if (bke::multires_layers::correction_stage_present(*mmd)) {
    BKE_modifier_set_error(ob, &mmd->modifier,
                           "Unresolved Multires corrections; higher levels retained");
    return;
  }
  /* Layer stacks belong to objects while native displacement belongs to the
   * mesh. Avoid truncating another object's stack through a shared mesh. */
  if (ID_REAL_USERS(&mesh->id) > 1) {
    BKE_modifier_set_error(ob, &mmd->modifier,
                           "Make the mesh single-user before deleting higher levels");
    return;
  }
  int multires_modifiers = 0;
  for (const ModifierData &md : ob->modifiers) {
    multires_modifiers += md.type == eModifierType_Multires;
  }
  if (multires_modifiers != 1) {
    BKE_modifier_set_error(ob, &mmd->modifier,
                           "Deleting higher levels requires a single Multires modifier");
    return;
  }
  using namespace bke::multires_journal;
  UnboundNativeBoundary boundary(multires_native_boundary_gate(ob));
  if (!boundary) {
    native_batch_record("DELETE_HIGHER_BUSY", true);
    BKE_modifier_set_error(ob, &mmd->modifier, "Multires mutation batch is active");
    return;
  }
  if (!multires_native_ccg_witness_valid(ob) ||
      !multires_flush_sculpt_updates_impl(ob, nullptr)) {
    BKE_modifier_set_error(ob, &mmd->modifier,
                           "Cannot delete higher levels while sculpt edits cannot be committed");
    return;
  }
  /* L0 topology edits currently do not remap companion masters. Refuse this
   * transition explicitly until a separate base-attribute migration exists.
   * Check after the commit, which may materialize companion storage. */
  if (lvl == 0 && (mmd->sculpt_color_grids || mmd->sculpt_face_set_grids ||
                   !mmd->sculpt_color_attributes.is_empty())) {
    BKE_modifier_set_error(ob, &mmd->modifier,
                           "Keep at least level 1 while Multires Polypaint or Face Sets are stored");
    return;
  }
  multiresModifier_ensure_external_read(mesh, mmd);
  if (!multires_delete_higher_validate(*mmd, *mesh, lvl)) {
    BKE_modifier_set_error(ob, &mmd->modifier,
                           "Invalid Multires or Sculpt Layer grids; higher levels retained");
    return;
  }
  /* Publication and validation succeeded while the outer gate was held.
   * Retire the view before the first layer/master storage mutation. */
  multires_retire_sculpt_view_after_flush(ob);
  multires_sculpt_layers_delete_higher(*mmd, lvl);
  multires_del_higher_impl(mmd, ob, lvl);
  /* The native helper leaves viewport level unchanged in Sculpt Mode. It must
   * not refer to a deleted level when the object returns to Object Mode. */
  mmd->lvl = std::min<int>(mmd->lvl, lvl);
}

void multires_stitch_grids(Object *ob)
{
  if (ob == nullptr) {
    return;
  }
  SculptSession *sculpt_session = ob->runtime->sculpt_session;
  if (sculpt_session == nullptr) {
    return;
  }
  SubdivCCG *subdiv_ccg = sculpt_session->subdiv_ccg;
  if (subdiv_ccg == nullptr) {
    return;
  }
  BLI_assert(bke::object::pbvh_get(*ob) &&
             bke::object::pbvh_get(*ob)->type() == bke::pbvh::Type::Grids);
  bke::pbvh::Tree *pbvh = bke::object::pbvh_get(*ob);
  if (pbvh && bke::pbvh::multires_seam_producer_supported(*ob, *pbvh)) {
    bke::multires_journal::SeamWrites writes;
    BKE_subdiv_ccg_average_stitch_faces(
        *subdiv_ccg, IndexMask(subdiv_ccg->faces.size()), &writes);
    pbvh->record_multires_seam_writes(*subdiv_ccg, writes);
    return;
  }
  if (bke::multires_journal::runtime_enabled()) {
    std::lock_guard<std::mutex> lock(subdiv_ccg->sculpt_dirty_position_grids_mutex);
    subdiv_ccg->sculpt_journal_observation.record(bke::multires_journal::Writer::Untracked);
  }
  BKE_subdiv_ccg_average_stitch_faces(*subdiv_ccg, IndexMask(subdiv_ccg->faces.size()));
}

void old_mdisps_bilinear(float out[3], float (*disps)[3], const int st, float u, float v)
{
  const int st_max = st - 1;
  float d[4][3], d2[2][3];

  if (!disps || isnan(u) || isnan(v)) {
    return;
  }

  if (u < 0) {
    u = 0;
  }
  else if (u >= st) {
    u = st_max;
  }
  if (v < 0) {
    v = 0;
  }
  else if (v >= st) {
    v = st_max;
  }

  const int x = floor(u);
  const int y = floor(v);
  int x2 = x + 1;
  int y2 = y + 1;

  if (x2 >= st) {
    x2 = st_max;
  }
  if (y2 >= st) {
    y2 = st_max;
  }

  const float urat = u - x;
  const float vrat = v - y;
  const float uopp = 1 - urat;

  mul_v3_v3fl(d[0], disps[y * st + x], uopp);
  mul_v3_v3fl(d[1], disps[y * st + x2], urat);
  mul_v3_v3fl(d[2], disps[y2 * st + x], uopp);
  mul_v3_v3fl(d[3], disps[y2 * st + x2], urat);

  add_v3_v3v3(d2[0], d[0], d[1]);
  add_v3_v3v3(d2[1], d[2], d[3]);
  mul_v3_fl(d2[0], 1 - vrat);
  mul_v3_fl(d2[1], vrat);

  add_v3_v3v3(out, d2[0], d2[1]);
}

void multiresModifier_sync_levels_ex(Object *ob_dst,
                                     const MultiresModifierData *mmd_src,
                                     MultiresModifierData *mmd_dst)
{
  if (mmd_src->totlvl == mmd_dst->totlvl) {
    return;
  }

  if (mmd_src->totlvl > mmd_dst->totlvl) {
    multiresModifier_subdivide_to_level(
        ob_dst, mmd_dst, mmd_src->totlvl, MultiresSubdivideModeType::CatmullClark);
  }
  else {
    multires_del_higher(mmd_dst, ob_dst, mmd_src->totlvl);
  }
}

static void multires_sync_levels(Scene *scene, Object *ob_src, Object *ob_dst)
{
  MultiresModifierData *mmd_src = get_multires_modifier(scene, ob_src, true);
  MultiresModifierData *mmd_dst = get_multires_modifier(scene, ob_dst, true);

  if (!mmd_src) {
    /* NOTE(@sergey): object could have MDISP even when there is no multires modifier
     * this could lead to troubles due to I've got no idea how mdisp could be
     * up-sampled correct without modifier data. Just remove mdisps if no multires present. */
    multires_customdata_delete(id_cast<Mesh *>(ob_src->data));
  }

  if (mmd_src && mmd_dst) {
    multiresModifier_sync_levels_ex(ob_dst, mmd_src, mmd_dst);
  }
}

static void multires_apply_uniform_scale(Object *object, const float scale)
{
  Mesh *mesh = id_cast<Mesh *>(object->data);
  mesh->runtime->multires_master_writes.before_displacement_write();
  MDisps *mdisps = static_cast<MDisps *>(
      CustomData_get_layer_for_write(&mesh->corner_data, CD_MDISPS, mesh->corners_num));
  for (int i = 0; i < mesh->corners_num; i++) {
    MDisps *grid = &mdisps[i];
    for (int j = 0; j < grid->totdisp; j++) {
      mul_v3_fl(grid->disps[j], scale);
    }
  }
}

static void multires_apply_smat(Depsgraph * /*depsgraph*/,
                                Scene *scene,
                                Object *object,
                                const float smat[3][3])
{
  const MultiresModifierData *mmd = get_multires_modifier(scene, object, true);
  if (mmd == nullptr || mmd->totlvl == 0) {
    return;
  }
  /* Make sure layer present. */
  Mesh *mesh = id_cast<Mesh *>(object->data);
  multiresModifier_ensure_external_read(mesh, mmd);
  if (!CustomData_get_layer(&mesh->corner_data, CD_MDISPS)) {
    return;
  }
  if (is_uniform_scaled_m3(smat)) {
    const float scale = mat3_to_scale(smat);
    multires_apply_uniform_scale(object, scale);
  }
  else {
    /* TODO(@sergey): This branch of code actually requires more work to
     * preserve all the details. */
    const float scale = mat3_to_scale(smat);
    multires_apply_uniform_scale(object, scale);
  }
}

int multires_mdisp_corners(const MDisps *s)
{
  int lvl = 13;

  while (lvl > 0) {
    const int side = (1 << (lvl - 1)) + 1;
    if ((s->totdisp % (side * side)) == 0) {
      return s->totdisp / (side * side);
    }
    lvl--;
  }

  return 0;
}

void multiresModifier_scale_disp(Depsgraph *depsgraph, Scene *scene, Object *ob)
{
  float smat[3][3];

  /* object's scale matrix */
  BKE_object_scale_to_mat3(ob, smat);

  multires_apply_smat(depsgraph, scene, ob, smat);
}

void multiresModifier_prepare_join(Depsgraph *depsgraph, Scene *scene, Object *ob, Object *to_ob)
{
  float smat[3][3], tmat[3][3], mat[3][3];
  multires_sync_levels(scene, to_ob, ob);

  /* construct scale matrix for displacement */
  BKE_object_scale_to_mat3(to_ob, tmat);
  invert_m3(tmat);
  BKE_object_scale_to_mat3(ob, smat);
  mul_m3_m3m3(mat, smat, tmat);

  multires_apply_smat(depsgraph, scene, ob, mat);
}

void multires_topology_changed(Mesh *mesh)
{
  mesh->runtime->multires_master_writes.before_layout_change();
  CustomData_external_read(&mesh->corner_data, "", &mesh->id, CD_MASK_MDISPS, mesh->corners_num);
  MDisps *mdisp = static_cast<MDisps *>(
      CustomData_get_layer_for_write(&mesh->corner_data, CD_MDISPS, mesh->corners_num));

  if (!mdisp) {
    return;
  }

  MDisps *cur = mdisp;
  int grid = 0;
  for (int i = 0; i < mesh->corners_num; i++, cur++) {
    if (cur->totdisp) {
      grid = mdisp->totdisp;

      break;
    }
  }

  for (int i = 0; i < mesh->corners_num; i++, mdisp++) {
    /* allocate memory for mdisp, the whole disp layer would be erased otherwise */
    if (!mdisp->totdisp || !mdisp->disps) {
      if (grid) {
        mdisp->totdisp = grid;
        mdisp->disps = MEM_new_array_zeroed<float[3]>(mdisp->totdisp, "mdisp topology");
      }

      continue;
    }
  }
}

void multires_ensure_external_read(Mesh *mesh, const int top_level)
{
  if (!CustomData_external_test(&mesh->corner_data, CD_MDISPS)) {
    return;
  }

  /* Modify the data array from the original mesh, not the evaluated mesh.
   * When multiple objects share the same mesh, this can lead to memory leaks. */
  MDisps *mdisps = const_cast<MDisps *>(
      static_cast<const MDisps *>(CustomData_get_layer(&mesh->corner_data, CD_MDISPS)));
  if (mdisps == nullptr) {
    mdisps = static_cast<MDisps *>(
        CustomData_add_layer(&mesh->corner_data, CD_MDISPS, CD_SET_DEFAULT, mesh->corners_num));
  }

  const int totloop = mesh->corners_num;

  for (int i = 0; i < totloop; ++i) {
    if (mdisps[i].level != top_level) {
      MEM_SAFE_DELETE(mdisps[i].disps);
    }

    /* NOTE: CustomData_external_read will take care of allocation of displacement vectors if
     * they are missing. */

    const int totdisp = multires_grid_tot[top_level];
    mdisps[i].totdisp = totdisp;
    mdisps[i].level = top_level;
  }

  CustomData_external_read(&mesh->corner_data, "", &mesh->id, CD_MASK_MDISPS, mesh->corners_num);
}
void multiresModifier_ensure_external_read(Mesh *mesh, const MultiresModifierData *mmd)
{
  multires_ensure_external_read(mesh, mmd->totlvl);
}

}  // namespace blender
