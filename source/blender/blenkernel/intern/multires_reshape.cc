/* SPDX-FileCopyrightText: 2020 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 */

#include "DNA_mesh_types.h"
#include "DNA_meshdata_types.h"
#include "DNA_modifier_types.h"

#include "BKE_customdata.hh"
#include "BKE_ccg.hh"
#include "BKE_multires_fine_mask_delta.hh"
#include "BKE_multires_faceset_subdivision_map.hh"
#include "BKE_lib_id.hh"
#include "BKE_mesh.h"
#include "BKE_modifier.hh"
#include "BKE_multires.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BKE_multires_separate_correction_plan.hh"
#include "BKE_multires_separate_low_response.hh"
#include "BKE_multires_hybrid_response.hh"
#include "BKE_multires_canonical_seam_perf06.hh"
#include "BKE_multires_canonical_seam_native.hh"
#include "BKE_multires_hybrid_subdivide.hh"
#include "BKE_subdiv_eval.hh"
#include "BKE_object.hh"
#include "BKE_sculpt_cold_start_profile.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_ccg.hh"

#include <array>
#include <vector>
#include <string>
#include <new>
#include <stdexcept>
#include <limits>
#include <cerrno>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <cstring>
#include <algorithm>
#include <cmath>
#include "BLI_bitmap.h"
#include "BLI_path_utils.hh"
#include "BLI_time.h"
#include <cstdio>
#include "BLI_listbase.h"
#include "MEM_guardedalloc.h"

#include "DEG_depsgraph_query.hh"

#include "multires_reshape.hh"
#include "multires_conform_rebase.hh"
#include "BLI_memory_utils.hh"
#include "BLI_task.hh"
#include "BLI_system.h"
#include <atomic>
#include <cstdlib>
#include <type_traits>
#include "multires_subdivide_work_v01.hh"
#include "multires_subdivide_scratch_v04.hh"
#include "BKE_mesh.hh"
#include "BKE_mesh_types.hh"
#include "BKE_object_types.hh"
#include "DNA_object_types.h"

namespace blender {

/* SUBDIVIDE_COMPACT_PHASES_V1: diagnostic only, no geometry changes. */
struct MultiresSubdivisionPhaseTimer {
  const char *phase;
  const char *role;
  int level;
  int corners;
  /* BLI_getenv can return reused storage on Windows. Own the log path
   * before checking another variable or entering the timed phase. */
  std::string path;
  bool enabled;
  double start;
  static std::string log_path()
  {
    const char *value = BLI_getenv("BLENDER_SUBDIV_PROFILE_LOG");
    return value ? std::string(value) : std::string();
  }
  MultiresSubdivisionPhaseTimer(const char *phase, const char *role, int level, int corners)
      : phase(phase), role(role), level(level), corners(corners),
        path(log_path()),
        enabled(!path.empty() || BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_PROFILE")),
        start(enabled ? BLI_time_now_seconds() : 0.0)
  {
  }
  ~MultiresSubdivisionPhaseTimer()
  {
    if (!enabled) {
      return;
    }
    const double ms = (BLI_time_now_seconds() - start) * 1000.0;
    FILE *out = !path.empty() ? std::fopen(path.c_str(), "a") : nullptr;
    FILE *stream = out ? out : stdout;
    std::fprintf(stream,
                 "[SUBDIV_PHASE] phase=%s role=%s level=%d corners=%d ms=%.3f\n",
                 phase, role, level, corners, ms);
    std::fflush(stream);
    if (out) {
      std::fclose(out);
    }
  }
};


/* SUBDIVIDE_WORK_V01: independent grid work only. Never run complete native
 * subdivision/evaluator/mesh copies for multiple layers concurrently. */
static bool multires_subdivide_flag_v01(const char *name)
{
  const char *value = BLI_getenv(name);
  return value && value[0] == '1' && value[1] == '\0';
}

static int multires_subdivide_lanes_v01(const int grids, const int area)
{
  if (!multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_PARALLEL_V01")) {
    return 1;
  }
  const char *setting = BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_WORKERS_V01");
  int workers = 4;
  if (setting && setting[0]) {
    char *end = nullptr;
    const long parsed = std::strtol(setting, &end, 10);
    if (end != setting && *end == '\0' && parsed >= 1 && parsed <= 8) {
      workers = int(parsed);
    }
  }
  return bke::multires_layers::subdivide_work_v01::lanes(
      grids, area, workers, int64_t(16) * 1024 * 1024);
}

template<typename Fn>
static void multires_subdivide_grids_v01(const int grids, const int area, Fn &&fn)
{
  const int lanes = multires_subdivide_lanes_v01(grids, area);
  if (lanes == 1) {
    for (int grid = 0; grid < grids; grid++) {
      fn(grid);
    }
    return;
  }
  threading::parallel_for(IndexRange(lanes), 1, [&](const IndexRange range) {
    for (const int lane : range) {
      for (int grid = lane; grid < grids; grid += lanes) {
        fn(grid);
      }
    }
  });
}

/* -------------------------------------------------------------------- */
/** \name Reshape from object
 * \{ */

/* Original displacement/Mask snapshots already exist for lower-level detail
 * propagation. Reuse them as rollback storage without another dense copy.
 * The native caller serializes access to the Mesh and its CustomData. */
static bool multires_reshape_snapshot_valid(const MultiresReshapeContext &r,
                                            bool *r_displacements_ready = nullptr)
{
  bool displacements_ready = true;
  if (r.num_grids <= 0 || r.num_grids != r.base_mesh->corners_num ||
      r.reshape.level < 1 || r.top.level < r.reshape.level || r.top.level > 13 ||
      !r.mdisps || MEM_allocN_len(r.mdisps) < size_t(r.num_grids) * sizeof(MDisps) ||
      (r.grid_paint_masks &&
       MEM_allocN_len(r.grid_paint_masks) < size_t(r.num_grids) * sizeof(GridPaintMask))) {
    return false;
  }
  for (int i = 0; i < r.num_grids; ++i) {
    const MDisps &grid = r.mdisps[i];
    displacements_ready &= grid.disps != nullptr && grid.level == r.top.level;
    if (grid.disps || grid.hidden) {
      if (grid.level < 1 || grid.level > r.top.level) { return false; }
      const int side = bke::subdiv::grid_size_from_level(grid.level);
      if (grid.totdisp != side * side ||
          (grid.disps && MEM_allocN_len(grid.disps) < size_t(grid.totdisp) * sizeof(float[3])) ||
          (grid.hidden && (grid.level != r.top.level ||
           MEM_allocN_len(grid.hidden) <
               ((size_t(grid.totdisp) + sizeof(BLI_bitmap) * 8 - 1) /
                (sizeof(BLI_bitmap) * 8)) * sizeof(BLI_bitmap)))) {
        return false;
      }
    }
    if (r.grid_paint_masks && r.grid_paint_masks[i].data) {
      const auto &mask = r.grid_paint_masks[i];
      if (mask.level < 1 || mask.level > 13) { return false; }
      const int side = bke::subdiv::grid_size_from_level(mask.level);
      if (MEM_allocN_len(mask.data) < size_t(side) * side * sizeof(float)) { return false; }
    }
  }
  if (r_displacements_ready) { *r_displacements_ready = displacements_ready; }
  return true;
}

/* Allocation-free rollback, while the writable directories are still owned
 * by this context. Keep the existing payload address when its extent permits.
 * Hidden bitmaps are not written by this reshape and remain untouched. */
static void multires_reshape_restore_snapshot(MultiresReshapeContext &r)
{
  BLI_assert(r.orig.mdisps);
  for (int i = 0; i < r.num_grids; ++i) {
    MDisps &live = r.mdisps[i], &old = r.orig.mdisps[i];
    if (live.disps && old.disps && live.level == old.level &&
        live.totdisp == old.totdisp &&
        MEM_allocN_len(live.disps) == MEM_allocN_len(old.disps)) {
      std::memcpy(live.disps, old.disps, MEM_allocN_len(old.disps));
    }
    else {
      std::swap(live.disps, old.disps);
    }
    live.totdisp = old.totdisp;
    live.level = old.level;
    if (r.orig.grid_paint_masks) {
      GridPaintMask &mask = r.grid_paint_masks[i], &saved = r.orig.grid_paint_masks[i];
      if (mask.data && saved.data && mask.level == saved.level &&
          MEM_allocN_len(mask.data) == MEM_allocN_len(saved.data)) {
        std::memcpy(mask.data, saved.data, MEM_allocN_len(saved.data));
      }
      else {
        std::swap(mask.data, saved.data);
      }
      mask.level = saved.level;
    }
  }
  std::fprintf(stderr, "[RESHAPE_RECOVERY] original displacement and participating masks restored\n");
}

static bool multires_reshape_reject_after_assign()
{
  const char *flag = BLI_getenv("BLENDER_SCULPT_RESHAPE_REJECT_AFTER_ASSIGN");
  return flag && flag[0] == '1' && flag[1] == '\0';
}

static bool multiresModifier_reshapeFromVertcos(Depsgraph *depsgraph,
                                                Object *object,
                                                MultiresModifierData *mmd,
                                                Span<float3> positions)
try
{
  MultiresReshapeContext reshape_context;
  if (!multires_reshape_context_create_from_object(&reshape_context, depsgraph, object, mmd)) {
    return false;
  }
  BLI_SCOPED_DEFER([&]() { multires_reshape_context_free(&reshape_context); });
  if (!multires_reshape_snapshot_valid(reshape_context)) { return false; }
  for (const float3 &p : positions) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) { return false; }
  }
  multires_reshape_store_original_grids(&reshape_context);
  bool published = false;
  BLI_SCOPED_DEFER([&]() { if (!published) { multires_reshape_restore_snapshot(reshape_context); } });
  multires_reshape_ensure_grids(id_cast<Mesh *>(object->data), reshape_context.top.level);
  if (!multires_reshape_assign_final_coords_from_vertcos(&reshape_context, positions) ||
      multires_reshape_reject_after_assign()) {
    return false;
  }
  multires_reshape_smooth_object_grids_with_details(&reshape_context);
  multires_reshape_object_grids_to_tangent_displacement(&reshape_context);
  published = true;
  return true;
}
catch (const std::bad_alloc &)
{
  return false;
}
catch (const std::length_error &)
{
  return false;
}
catch (const MultiresReshapeEvaluatorFailure &)
{
  return false;
}

bool multiresModifier_reshapeFromObject(Depsgraph *depsgraph,
                                        MultiresModifierData *mmd,
                                        Object *dst,
                                        Object *src)
{
  const Object *ob_eval = DEG_get_evaluated(depsgraph, src);
  if (!ob_eval) {
    return false;
  }
  const Mesh *src_mesh_eval = BKE_object_get_evaluated_mesh(ob_eval);
  if (!src_mesh_eval) {
    return false;
  }

  return multiresModifier_reshapeFromVertcos(depsgraph, dst, mmd, src_mesh_eval->vert_positions());
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Reshape from modifier
 * \{ */

bool multiresModifier_reshapeFromDeformModifier(Depsgraph *depsgraph,
                                                Object *object,
                                                MultiresModifierData *mmd,
                                                ModifierData *deform_md)
{
  MultiresModifierData highest_mmd = dna::shallow_copy(*mmd);
  highest_mmd.sculptlvl = highest_mmd.totlvl;
  highest_mmd.lvl = highest_mmd.totlvl;
  highest_mmd.renderlvl = highest_mmd.totlvl;

  /* Create mesh for the multires, ignoring any further modifiers (leading
   * deformation modifiers will be applied though). */
  Mesh *multires_mesh = BKE_multires_create_mesh(depsgraph, object, &highest_mmd);
  Array<float3> deformed_verts(multires_mesh->vert_positions());

  /* Apply deformation modifier on the multires, */
  ModifierEvalContext modifier_ctx{};
  modifier_ctx.depsgraph = depsgraph;
  modifier_ctx.object = object;
  modifier_ctx.flag = MOD_APPLY_USECACHE | MOD_APPLY_IGNORE_SIMPLIFY;

  const bool deform_success = BKE_modifier_deform_verts(
      deform_md, &modifier_ctx, multires_mesh, deformed_verts);
  BKE_id_free(nullptr, multires_mesh);
  if (!deform_success) {
    return false;
  }

  /* Reshaping */
  bool result = multiresModifier_reshapeFromVertcos(
      depsgraph, object, &highest_mmd, deformed_verts);

  return result;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Reshape from grids
 * \{ */

/* Fine masks are updated independently of the geometry traversal. Validate
 * every involved allocation before changing geometry. Two scratch arrays
 * at the CCG edit level are reused per grid, not a second fine master.
 * Existing native caller must serialize CCG, Mesh and CustomData writers. */
struct MultiresFineMaskUpdate {
  Array<float> source, delta;
  bool active = false;
  bool prepare(const MultiresReshapeContext &context, const SubdivCCG &ccg)
  {
    if (!context.grid_paint_masks) {
      return true;
    }
    if (context.num_grids <= 0 ||
        MEM_allocN_len(context.grid_paint_masks) <
            size_t(context.num_grids) * sizeof(GridPaintMask)) {
      return false;
    }
    bool has_finer = false;
    for (int g=0;g<context.num_grids;++g) {
      const auto &mask=context.grid_paint_masks[g];
      if (!mask.data) {
        continue;
      }
      if (mask.level<1 || mask.level>13) {
        return false;
      }
      const int side=bke::subdiv::grid_size_from_level(mask.level);
      if (MEM_allocN_len(mask.data)<size_t(side)*side*sizeof(float)) {
        return false;
      }
      has_finer|=mask.level>context.top.level;
    }
    if (!has_finer || !ccg.dirty.masks) {
      return true;
    }
    const int side=context.reshape.grid_size;
    if (context.reshape.level<1 || context.reshape.level>context.top.level ||
        context.reshape.level!=ccg.level || context.num_grids!=ccg.grids_num ||
        side!=bke::subdiv::grid_size_from_level(ccg.level) ||
        ccg.masks.size()!=int64_t(context.num_grids)*side*side) {
      return false;
    }
    const CCGKey key=BKE_subdiv_ccg_key(ccg,context.reshape.level);
    for (int g=0;g<context.num_grids;++g) {
      const auto &mask=context.grid_paint_masks[g];
      if (!mask.data || mask.level<=context.top.level) {
        continue;
      }
      const int fine_side=bke::subdiv::grid_size_from_level(mask.level);
      const int stride=(fine_side-1)/(side-1);
      bool changed=false;
      for (int y=0;y<side;++y) for (int x=0;x<side;++x) {
        const int vert=bke::ccg::grid_xy_to_vert(key,g,x,y);
        const float value=ccg.masks[vert];
        const float old=mask.data[y*stride*fine_side+x*stride];
        if (!std::isfinite(value) || value<0.0f || value>1.0f ||
            !std::isfinite(old) || old<0.0f || old>1.0f) {
          return false;
        }
        changed|=old!=value;
      }
      if (changed) {
        for (int i=0;i<fine_side*fine_side;++i) {
          const float value=mask.data[i];
          if (!std::isfinite(value) || value<0.0f || value>1.0f) {
            return false;
          }
        }
        active=true;
      }
    }
    if (active) {
      source.reinitialize(side*side);
      delta.reinitialize(side*side);
    }
    return true;
  }
  void publish(const MultiresReshapeContext &context,const SubdivCCG &ccg)
  {
    if (!active) {
      return;
    }
    const int side=context.reshape.grid_size;
    const CCGKey key=BKE_subdiv_ccg_key(ccg,context.reshape.level);
    for (int g=0;g<context.num_grids;++g) {
      auto &mask=context.grid_paint_masks[g];
      if (!mask.data || mask.level<=context.top.level) {
        continue;
      }
      for (int y=0;y<side;++y) for (int x=0;x<side;++x) {
        source[y*side+x]=ccg.masks[bke::ccg::grid_xy_to_vert(key,g,x,y)];
      }
      bke::multires_journal::apply_fine_mask_delta(
          mask.data,bke::subdiv::grid_size_from_level(mask.level),
          source.data(),side,delta.data());
    }
  }
};

static bool multires_reshape_ccg_input_valid(const int top, const Mesh &mesh, const SubdivCCG &ccg)
{
  if (!ccg.subdiv || ccg.level < 1 || top < ccg.level || top > 13 ||
      ccg.grids_num <= 0 || ccg.grids_num != mesh.corners_num) {
    return false;
  }
  const int side = bke::subdiv::grid_size_from_level(ccg.level);
  const int64_t count = int64_t(ccg.grids_num) * side * side;
  return ccg.grid_size == side && ccg.grid_area == side * side &&
         count <= std::numeric_limits<int>::max() && ccg.positions.size() == count &&
         (ccg.masks.is_empty() || ccg.masks.size() == count);
}

/* The equal-level lattice is dyadic: u=x/(side-1), v=y/(side-1).
 * Native rounding maps it exactly to y*side+x. CCG uses the same
 * contiguous grid-major order. This fast path is private scratch only. */
static bool multires_reshape_assign_disposable_equal_level(
    const MultiresReshapeContext &r, const SubdivCCG &ccg)
{
  const int64_t area = ccg.grid_area;
  if (!r.preserve_paint_mask || r.reshape.level != r.top.level ||
      ccg.level != r.top.level || ccg.grid_size != r.top.grid_size ||
      area <= 0 || area != int64_t(ccg.grid_size) * ccg.grid_size ||
      r.num_grids != ccg.grids_num || ccg.positions.size() != area * r.num_grids ||
      !r.mdisps || MEM_allocN_len(r.mdisps) < size_t(r.num_grids) * sizeof(MDisps)) {
    return false;
  }
  static_assert(sizeof(float3) == sizeof(float[3]));
  const size_t bytes = size_t(area) * sizeof(float3);
  /* Descriptor validation before workers. Scratch CustomData already has
   * writable ownership from context creation; grids are never shared writers. */
  for (int g = 0; g < r.num_grids; ++g) {
    const MDisps &grid = r.mdisps[g];
    if (!grid.disps || grid.level != r.top.level || grid.totdisp != area ||
        MEM_allocN_len(grid.disps) < bytes) {
      return false;
    }
  }
  std::atomic<bool> valid{true};
  threading::parallel_for(IndexRange(r.num_grids), 8, [&](const IndexRange range) {
    for (const int g : range) {
      const auto src = ccg.positions.as_span().slice(int64_t(g) * area, area);
      for (const float3 &p : src) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
          valid.store(false, std::memory_order_relaxed);
          return;
        }
      }
      /* Object coordinates only, no arithmetic change and no mask stores. */
      std::memcpy(r.mdisps[g].disps, src.data(), bytes);
    }
  });
  return valid.load(std::memory_order_relaxed);
}

static bool multires_reshape_from_ccg_impl(const int tot_level,
                                          Mesh *coarse_mesh,
                                          SubdivCCG *subdiv_ccg,
                                          const bool detached,
                                          const bool disposable_assignment = false)
try
{
  if (!coarse_mesh || multires_publication_recovery_required(*coarse_mesh)) {
    return false;
  }
  /* Context creation can acquire writable CustomData before later checks.
   * Conservative attempt epochs are not successful publication counters. */
  coarse_mesh->runtime->multires_master_writes.before_displacement_write();
  blender::bke::sculpt_cold_v01::Scope t15_trace("t15.reshape_from_ccg", coarse_mesh);
  MultiresReshapeContext reshape_context;
  if (!multires_reshape_context_create_from_ccg(
          &reshape_context, subdiv_ccg, coarse_mesh, tot_level))
  {
    return false;
  }

  BLI_SCOPED_DEFER([&]() { multires_reshape_context_free(&reshape_context); });
  t15_trace.mark("create_context");
  multires_ensure_external_read(coarse_mesh, reshape_context.top.level);
  t15_trace.mark("external_read");
  bool displacements_ready = false;
  if (!multires_reshape_snapshot_valid(reshape_context, &displacements_ready)) { return false; }

  /* The CCG context fixes Mask participation before obtaining writable
   * CustomData. A clean mask never needs promotion on a geometry commit. */
  t15_trace.mark("mask_preservation_check");
  MultiresFineMaskUpdate fine_masks;
  if (!fine_masks.prepare(reshape_context,*subdiv_ccg)) {
    return false;
  }
  if (reshape_context.grid_paint_masks && !reshape_context.preserve_paint_mask) {
    coarse_mesh->runtime->multires_master_writes.before_grid_mask_write();
  }

  /* A live writer requires rollback storage even at equal levels.
   * Only a detached stage can safely omit the original snapshot. */
  const bool skip_originals = detached &&
                              reshape_context.reshape.level == reshape_context.top.level;
  if (!skip_originals) {
    multires_reshape_store_original_grids(&reshape_context);
  }
  bool published = false;
  BLI_SCOPED_DEFER([&]() {
    if (!detached && !published) { multires_reshape_restore_snapshot(reshape_context); }
  });
  t15_trace.mark(skip_originals ? "skip_original_grids" : "copy_original_grids");
  if (BLI_getenv("BLENDER_LAYER_RESP_TRACE")) {
    std::printf("[LAYER_COMMIT_ORIGINAL_GRIDS] mode=%s reshape=%d top=%d\n",
                skip_originals ? "SKIP_EQUAL_LEVEL" : "COPY",
                reshape_context.reshape.level, reshape_context.top.level);
  }
  /* Validated exact top-level displacement payloads require no ensure.
   * No writable Mask acquisition is skipped if it participates. */
  if (!displacements_ready || !reshape_context.preserve_paint_mask) {
    multires_reshape_ensure_grids(
        coarse_mesh, reshape_context.top.level, reshape_context.preserve_paint_mask);
  }
  t15_trace.mark("ensure_grids");
  const char *assign_env = BLI_getenv("BLENDER_SCULPT_COMMIT_DIRECT_ASSIGN");
  const bool request_direct = !assign_env || (assign_env[0] == '1' && assign_env[1] == '\0');
  const bool direct = disposable_assignment && skip_originals && displacements_ready &&
                      reshape_context.preserve_paint_mask && request_direct;
  const bool assigned = direct ?
      multires_reshape_assign_disposable_equal_level(reshape_context, *subdiv_ccg) :
      multires_reshape_assign_final_coords_from_ccg(&reshape_context, subdiv_ccg);
  if (disposable_assignment) {
    const char *trace = BLI_getenv("BLENDER_LAYER_RESP_TRACE");
    if (trace && trace[0] == '1' && trace[1] == '\0') {
      std::printf("[STABLE01_DIRECT_ASSIGN] route=%s result=%s samples=%lld\n",
                  direct ? "DIRECT" : "LEGACY", assigned ? "OK" : "REFUSED",
                  static_cast<long long>(subdiv_ccg->positions.size()));
    }
  }
  if (!assigned || multires_reshape_reject_after_assign()) {
    return false;
  }
  t15_trace.mark("assign_ccg_coords");
  multires_reshape_smooth_object_grids_with_details(&reshape_context);
  t15_trace.mark("smooth_with_details");
  const char *tangent_env = BLI_getenv("BLENDER_SCULPT_COMMIT_DIRECT_TANGENT");
  const bool request_tangent = !tangent_env ||
                               (tangent_env[0] == '1' && tangent_env[1] == '\0');
  const bool direct_tangent = disposable_assignment && skip_originals && displacements_ready &&
                              reshape_context.preserve_paint_mask && request_tangent;
  if (direct_tangent) {
    multires_reshape_disposable_tangent(&reshape_context);
  }
  else {
    multires_reshape_object_grids_to_tangent_displacement(&reshape_context);
  }
  if (disposable_assignment) {
    const char *trace = BLI_getenv("BLENDER_LAYER_RESP_TRACE");
    if (trace && trace[0] == '1' && trace[1] == '\0') {
      std::printf("[STABLE01_DIRECT_TANGENT] route=%s samples=%lld\n",
                  direct_tangent ? "DIRECT" : "LEGACY",
                  static_cast<long long>(subdiv_ccg->positions.size()));
    }
  }
  t15_trace.mark("object_to_tangent");
  fine_masks.publish(reshape_context,*subdiv_ccg);
  t15_trace.mark("fine_mask_publication");
  published = true;
  return true;
}
catch (const std::bad_alloc &)
{
  return false;
}
catch (const std::length_error &)
{
  return false;
}
catch (const MultiresReshapeEvaluatorFailure &)
{
  return false;
}

/* Experimental detached full CCG commit. This is separate from the regional
 * journal transaction and only publishes geometry and an existing dirty Mask
 * after all staged computations and writable target acquisitions succeed. */
static bool multires_reshape_ccg_detached(const int top, Mesh &mesh, SubdivCCG &ccg)
try
{
  if (CustomData_external_test(&mesh.corner_data, CD_MDISPS)) {
    return false; /* Do not silently redirect external storage ownership. */
  }
  const int side = bke::subdiv::grid_size_from_level(top);
  const size_t area = size_t(side) * side;
  const uint64_t count = uint64_t(mesh.corners_num) * area;
  if (count > uint64_t(std::numeric_limits<int>::max())) {
    return false;
  }
  const auto *old = static_cast<const MDisps *>(CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  const auto *old_masks = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  const bool write_mask = ccg.dirty.masks && old_masks;
  if (!old || MEM_allocN_len(old) < size_t(mesh.corners_num) * sizeof(MDisps) ||
      (write_mask && (ccg.masks.is_empty() ||
       MEM_allocN_len(old_masks) < size_t(mesh.corners_num) * sizeof(GridPaintMask)))) {
    return false;
  }
  uint64_t old_bytes = 0, mask_bytes = 0;
  for (int g = 0; g < mesh.corners_num; ++g) {
    const MDisps &grid = old[g];
    /* The detached publication leaves the hidden bitmap with the original
     * master. It is only valid if its existing lattice matches the target. */
    if (grid.hidden && (grid.level != top || grid.totdisp != int(area) ||
        MEM_allocN_len(grid.hidden) < ((area + 31) / 32) * sizeof(BLI_bitmap))) {
      return false;
    }
    if (grid.disps) {
      if (grid.level < 1 || grid.level > top) { return false; }
      const int stored = bke::subdiv::grid_size_from_level(grid.level);
      if (grid.totdisp != stored * stored ||
          MEM_allocN_len(grid.disps) < size_t(grid.totdisp) * sizeof(float[3])) {
        return false;
      }
      old_bytes += uint64_t(grid.totdisp) * sizeof(float[3]);
    }
    if (write_mask && old_masks[g].data) {
      const auto &mask = old_masks[g];
      if (mask.level < 1 || mask.level > 13) { return false; }
      const int stored = bke::subdiv::grid_size_from_level(mask.level);
      if (MEM_allocN_len(mask.data) < size_t(stored) * stored * sizeof(float)) { return false; }
      mask_bytes += uint64_t(stored) * stored * sizeof(float);
    }
  }
  /* Lower bound only: full staged geometry, original snapshot for lower
   * levels, and existing dirty mask payload. No claim about OSD peak. */
  const uint64_t minimum = count * sizeof(float[3]) +
                           (ccg.level < top ? old_bytes : 0) + mask_bytes;
  uint64_t available = 0;
  if (BLI_system_memory_commit_available_bytes(&available) && minimum > available) {
    std::fprintf(stderr, "[RESHAPE_ADMISSION] refused known_min=%llu available=%llu\n",
                 static_cast<unsigned long long>(minimum),
                 static_cast<unsigned long long>(available));
    return false;
  }
  Mesh *work = BKE_mesh_copy_for_eval(mesh);
  if (!work) { return false; }
  BLI_SCOPED_DEFER([&]() { BKE_id_free(nullptr, work); });
  if (!multires_reshape_from_ccg_impl(top, work, &ccg, true)) { return false; }
  auto *staged = static_cast<MDisps *>(CustomData_get_layer_for_write(
      &work->corner_data, CD_MDISPS, mesh.corners_num));
  auto *staged_masks = write_mask ? static_cast<GridPaintMask *>(CustomData_get_layer_for_write(
      &work->corner_data, CD_GRID_PAINT_MASK, mesh.corners_num)) : nullptr;
  if (!staged || MEM_allocN_len(staged) < size_t(mesh.corners_num) * sizeof(MDisps) ||
      (write_mask && (!staged_masks ||
       MEM_allocN_len(staged_masks) < size_t(mesh.corners_num) * sizeof(GridPaintMask)))) {
    return false;
  }
  for (int g = 0; g < mesh.corners_num; ++g) {
    const MDisps &grid = staged[g];
    if (!grid.disps || grid.level != top || grid.totdisp != int(area) ||
        MEM_allocN_len(grid.disps) < area * sizeof(float[3])) { return false; }
    for (int i = 0; i < grid.totdisp; ++i) {
      if (!std::isfinite(grid.disps[i][0]) || !std::isfinite(grid.disps[i][1]) ||
          !std::isfinite(grid.disps[i][2])) { return false; }
    }
    if (write_mask && old_masks[g].data &&
        (!staged_masks[g].data || staged_masks[g].level < old_masks[g].level)) { return false; }
    if (write_mask && staged_masks[g].data) {
      const auto &mask = staged_masks[g];
      if (mask.level < 1 || mask.level > 13) { return false; }
      const int stored = bke::subdiv::grid_size_from_level(mask.level);
      if (MEM_allocN_len(mask.data) < size_t(stored) * stored * sizeof(float)) { return false; }
      for (int i = 0; i < stored * stored; ++i) {
        if (!std::isfinite(mask.data[i]) || mask.data[i] < 0 || mask.data[i] > 1) { return false; }
      }
    }
  }
  const char *reject = BLI_getenv("BLENDER_SCULPT_COMMIT_REJECT_STAGED");
  if (reject && reject[0] == '1' && reject[1] == '\0') { return false; }
  mesh.runtime->multires_master_writes.before_displacement_write();
  if (write_mask) { mesh.runtime->multires_master_writes.before_grid_mask_write(); }
  auto *dest = static_cast<MDisps *>(CustomData_get_layer_for_write(
      &mesh.corner_data, CD_MDISPS, mesh.corners_num));
  auto *dest_masks = write_mask ? static_cast<GridPaintMask *>(CustomData_get_layer_for_write(
      &mesh.corner_data, CD_GRID_PAINT_MASK, mesh.corners_num)) : nullptr;
  if (!dest || MEM_allocN_len(dest) < size_t(mesh.corners_num) * sizeof(MDisps) ||
      (write_mask && (!dest_masks ||
       MEM_allocN_len(dest_masks) < size_t(mesh.corners_num) * sizeof(GridPaintMask)))) {
    return false;
  }
  /* No allocation in this publication loop. Hidden bitmaps stay with the
   * live owner; clean masks never obtain writable access. */
  for (int g = 0; g < mesh.corners_num; ++g) {
    std::swap(dest[g].disps, staged[g].disps);
    std::swap(dest[g].totdisp, staged[g].totdisp);
    std::swap(dest[g].level, staged[g].level);
    if (write_mask) { std::swap(dest_masks[g], staged_masks[g]); }
  }
  return true;
}
catch (const std::bad_alloc &)
{
  return false;
}
catch (const std::length_error &)
{
  return false;
}
catch (const MultiresReshapeEvaluatorFailure &)
{
  return false;
}

bool multiresModifier_reshapeFromCCG(const int tot_level, Mesh *coarse_mesh, SubdivCCG *subdiv_ccg)
{
  if (!coarse_mesh || !subdiv_ccg || multires_publication_recovery_required(*coarse_mesh) ||
      !multires_reshape_ccg_input_valid(tot_level, *coarse_mesh, *subdiv_ccg)) {
    return false;
  }
  const char *detached = BLI_getenv("BLENDER_SCULPT_COMMIT_DETACHED_V01");
  if (detached && detached[0] == '1' && detached[1] == '\0') {
    /* Failure is authoritative: do not retry an in-place writer. */
    return multires_reshape_ccg_detached(tot_level, *coarse_mesh, *subdiv_ccg);
  }
  return multires_reshape_from_ccg_impl(tot_level, coarse_mesh, subdiv_ccg, false);
}

bool multiresModifier_reshapeFromCCG_disposable(const int tot_level,
                                                Mesh &scratch,
                                                SubdivCCG &ccg)
{
  /* This entry is for the global layer commit's private scratch copy only.
   * Equal-level assign overwrites every displacement; smoothing returns
   * before reading originals. No live rollback snapshot is needed here. */
  const char *snapshot_env = BLI_getenv("BLENDER_SCULPT_COMMIT_SCRATCH_NO_SNAPSHOT");
  const bool skip = !snapshot_env || (snapshot_env[0] == '1' && snapshot_env[1] == '\0');
  const char *detached = BLI_getenv("BLENDER_SCULPT_COMMIT_DETACHED_V01");
  const bool explicit_detached = detached && detached[0] == '1' && detached[1] == '\0';
  const bool eligible = skip && !explicit_detached && ccg.level == tot_level &&
                        !ccg.dirty.masks && !ccg.dirty.hidden &&
                        !CustomData_external_test(&scratch.corner_data, CD_MDISPS);
  const char *trace_env = BLI_getenv("BLENDER_LAYER_RESP_TRACE");
  const bool trace = trace_env && trace_env[0] == '1' && trace_env[1] == '\0';
  const auto receipt = [&](const bool ok) {
    if (trace) {
      std::printf("[STABLE01_SCRATCH_RESHAPE] route=%s result=%s level=%d top=%d samples=%lld\n",
                  eligible ? "NO_SNAPSHOT" : "LEGACY", ok ? "OK" : "REFUSED",
                  ccg.level, tot_level, static_cast<long long>(ccg.positions.size()));
    }
    return ok;
  };
  if (!eligible) {
    return receipt(multiresModifier_reshapeFromCCG(tot_level, &scratch, &ccg));
  }
  if (multires_publication_recovery_required(scratch) ||
      !multires_reshape_ccg_input_valid(tot_level, scratch, ccg)) {
    return false;
  }
  /* Preserve all validation and the original reshape arithmetic. A failure
   * after assignment is authoritative: caller discards the scratch. */
  return receipt(multires_reshape_from_ccg_impl(tot_level, &scratch, &ccg, true, true));
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Subdivision
 * \{ */

void multiresModifier_subdivide(Object *object,
                                MultiresModifierData *mmd,
                                const MultiresSubdivideModeType mode)
{
  const int top_level = mmd->totlvl + 1;
  multiresModifier_subdivide_to_level(object, mmd, top_level, mode);
}

static bool multires_subdivide_base_staged(Object *object,
                                           MultiresModifierData *mmd,
                                           int top_level,
                                           MultiresSubdivideModeType mode);

static bool multires_subdivide_initial_staged(Object *object,
                                              MultiresModifierData *mmd,
                                              int top_level,
                                              MultiresSubdivideModeType mode,
                                              MultiresModifierData *staged_binding);

static void multiresModifier_subdivide_to_level_base(Object *object,
                                                     MultiresModifierData *mmd,
                                                     const int top_level,
                                                     const MultiresSubdivideModeType mode,
                                                     MultiresModifierData *staged_binding = nullptr)
{
  if (top_level <= mmd->totlvl) {
    return;
  }

  Mesh *coarse_mesh = id_cast<Mesh *>(object->data);
  MultiresSubdivisionPhaseTimer native_timer("native_subdivide_total", "native", top_level, coarse_mesh->corners_num);
  if (coarse_mesh->corners_num == 0) {
    /* If there are no loops in the mesh implies there is no CD_MDISPS as well. So can early output
     * from here as there is nothing to subdivide. */
    return;
  }

  const bool has_mdisps = CustomData_has_layer(&coarse_mesh->corner_data, CD_MDISPS);
  if (!has_mdisps || mmd->totlvl == 0) {
    if (!multires_subdivide_initial_staged(object, mmd, top_level, mode, staged_binding)) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot initialize Multires: invalid or ambiguous base storage");
    }
    return;
  }

  if (!multires_subdivide_base_staged(object, mmd, top_level, mode)) {
    BKE_modifier_set_error(object, &mmd->modifier,
                           "Base Multires subdivision failed; original grids retained");
  }
}

/* Apply the same object-space subdivision to the base and to base + each unit
 * layer. Their difference is the layer at the new resolution. Interpolating
 * tangent offsets directly bypasses Catmull-Clark smoothing and its frame
 * conversion, and leaves visible differences compared with a baked surface. */
/* Experimental retained-sample constraint. This changes only old sample locations;
 * newly inserted samples retain the existing Catmull-Clark result. Scratch-only:
 * invalid metadata or non-finite input never publishes to the live layer. */
static bool multires_preserve_retained_samples(const MDisps &base,
                                               const MDisps *layer,
                                               MDisps &result)
{
  if (base.level < 1 || base.level > 13 || result.level <= base.level ||
      result.level > 13 || !base.disps || !result.disps)
  {
    return false;
  }
  const int old_side = bke::subdiv::grid_size_from_level(base.level);
  const int new_side = bke::subdiv::grid_size_from_level(result.level);
  if (base.totdisp != old_side * old_side || result.totdisp != new_side * new_side ||
      (new_side - 1) % (old_side - 1) != 0 ||
      (layer && (layer->level != base.level || layer->totdisp != base.totdisp)))
  {
    return false;
  }
  const int stride = (new_side - 1) / (old_side - 1);
  for (int y = 0; y < old_side; y++) {
    for (int x = 0; x < old_side; x++) {
      const int src = y * old_side + x;
      const int dst = y * stride * new_side + x * stride;
      for (int axis = 0; axis < 3; axis++) {
        const float delta = layer && layer->disps ? layer->disps[src][axis] : 0.0f;
        const float value = base.disps[src][axis] + delta;
        if (!std::isfinite(base.disps[src][axis]) || !std::isfinite(delta) ||
            !std::isfinite(value))
        {
          return false;
        }
        result.disps[dst][axis] = value;
      }
    }
  }
  return true;
}

/* V02: scoped strictly to one synchronous compact subdivision transaction.
 * Only the unchanged coarse-cage evaluator is shared. Each surface retains
 * its own mutable high-resolution smoothing evaluator and scratch grids. */
struct MultiresSubdivideCoarseV02 {
  bke::subdiv::Subdiv *subdiv = nullptr;
  int uses = 0;
  MultiresSubdivideSmoothCacheV03 *smooth_cache_v03 = nullptr;
  ~MultiresSubdivideCoarseV02()
  {
    multires_subdivide_smooth_cache_free_v03(smooth_cache_v03);
    if (subdiv) {
      bke::subdiv::free(subdiv);
    }
  }
  MultiresSubdivideCoarseV02() = default;
  MultiresSubdivideCoarseV02(const MultiresSubdivideCoarseV02 &) = delete;
  MultiresSubdivideCoarseV02 &operator=(const MultiresSubdivideCoarseV02 &) = delete;
};

/* Work Mesh grid storage is already private after CustomData_get_layer_for_write.
 * Transfer its OLD displacement arrays instead of duplicating them immediately
 * before ensure_grids discards the originals. Mask copying remains unchanged.
 * Orig hidden pointers are borrowed, as in store_original_grids; its native
 * destructor only owns displacement/mask arrays, never the hidden bitmaps. */
static bool multires_subdivide_move_original_v02(MultiresReshapeContext &context)
{
  if (!multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_MOVE_SCRATCH_V02") ||
      !context.mdisps || context.orig.mdisps || context.orig.grid_paint_masks ||
      context.num_grids <= 0) {
    return false;
  }
  for (int grid = 0; grid < context.num_grids; grid++) {
    if (context.mdisps[grid].level >= context.top.level) {
      return false;
    }
  }
  /* Complete descriptor/mask allocations before transferring any ownership. */
  MDisps *original = MEM_dupalloc(context.mdisps);
  GridPaintMask *masks = nullptr;
  try {
    if (context.grid_paint_masks) {
      masks = MEM_new_array_zeroed<GridPaintMask>(context.num_grids, "subdivide original masks");
      for (int grid = 0; grid < context.num_grids; grid++) {
        const GridPaintMask &source = context.grid_paint_masks[grid];
        masks[grid].level = source.level;
        if (source.data) {
          masks[grid].data = MEM_dupalloc(source.data);
        }
      }
    }
  }
  catch (...) {
    /* original still borrows live displacements; only its directory is owned. */
    MEM_SAFE_DELETE(original);
    if (masks) {
      for (int grid = 0; grid < context.num_grids; grid++) {
        MEM_SAFE_DELETE(masks[grid].data);
      }
      MEM_delete(masks);
    }
    throw;
  }
  int64_t samples = 0;
  for (int grid = 0; grid < context.num_grids; grid++) {
    if (context.mdisps[grid].disps) {
      samples += context.mdisps[grid].totdisp;
    }
    context.mdisps[grid].disps = nullptr;
  }
  context.orig.mdisps = original;
  context.orig.grid_paint_masks = masks;
  if (BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
    std::printf("[SUBDIVIDE_MOVE_V02] grids=%d avoided_copy_mib=%.3f\n",
                context.num_grids, double(samples) * sizeof(float[3]) / (1024.0 * 1024.0));
  }
  return true;
}

/* Bounded opt-in fingerprints for comparing the same detached surface
 * and extracted layer delta across independent Legacy/Compact runs.
 * Raw bytes deliberately distinguish signed zero. No sample is mutated. */
static void multires_subdivide_trace_grids_audit17(const char *phase,
                                                  const char *role,
                                                  const MDisps *grids,
                                                  const int count,
                                                  const int level)
{
  const char *flag = std::getenv("BLENDER_SCULPT_SUBDIVIDE_TRACE_AUDIT17");
  if (!flag || std::strcmp(flag, "1") != 0 || !grids || count <= 0 ||
      count > 128 || level < 1 || level > 13 ||
      MEM_allocN_len(grids) < size_t(count) * sizeof(MDisps)) {
    return;
  }
  const int64_t side = bke::subdiv::grid_size_from_level(level);
  const int64_t area = side * side;
  if (area * count > 1048576) {
    return;
  }
  for (int corner = 0; corner < count; ++corner) {
    const MDisps &grid = grids[corner];
    const bool valid = grid.level == level && grid.totdisp == area &&
                       (!grid.disps || MEM_allocN_len(grid.disps) >=
                                           size_t(area) * sizeof(float[3]));
    uint64_t hash = 1469598103934665603ULL;
    int64_t negative_zero = 0, nonfinite = 0;
    float maximum = 0.0f;
    if (valid && grid.disps) {
      for (int i = 0; i < grid.totdisp; ++i) {
        for (int axis = 0; axis < 3; ++axis) {
          const float value = grid.disps[i][axis];
          const auto *bytes = reinterpret_cast<const unsigned char *>(&value);
          for (size_t byte = 0; byte < sizeof(float); ++byte) {
            hash ^= bytes[byte];
            hash *= 1099511628211ULL;
          }
          negative_zero += value == 0.0f && std::signbit(value);
          nonfinite += !std::isfinite(value);
          if (std::isfinite(value)) {
            maximum = std::max(maximum, std::abs(value));
          }
        }
      }
    }
    std::printf("[AUDIT17_SUBDIV_GRID] phase=%s role=%s level=%d grid=%d "
                "valid=%d present=%d hash=%llu negzero=%lld nonfinite=%lld max=%.9g\n",
                phase, role, level, corner, int(valid), int(grid.disps != nullptr),
                static_cast<unsigned long long>(hash), static_cast<long long>(negative_zero),
                static_cast<long long>(nonfinite), double(maximum));
  }
  std::fflush(stdout);
}

static Mesh *multires_subdivide_layer_surface(Object *object,
                                              const MultiresModifierData &mmd,
                                              const MultiresSculptLayer *layer,
                                              const int top_level,
                                              const MultiresSubdivideModeType mode,
                                              MultiresSubdivideCoarseV02 *coarse = nullptr,
                                              MutableSpan<int8_t> regional_grids = {},
                                              const bool legacy_zero_add = false)
try
{
  const Mesh &source = *id_cast<Mesh *>(object->data);
  const char *profile_role = layer ? "layer" : "base";
  MultiresSubdivisionPhaseTimer surface_timer("surface_total", profile_role, top_level, source.corners_num);
  Mesh *work;
  {
    MultiresSubdivisionPhaseTimer timer("mesh_copy", profile_role, top_level, source.corners_num);
    work = BKE_mesh_copy_for_eval(source);
  }
  if (!work) {
    return nullptr;
  }
  bool keep_work = false;
  BLI_SCOPED_DEFER([&]() { if (!keep_work) { BKE_id_free(nullptr, work); } });
  /* A unit-layer surface publishes only displacement/hidden grids. Its mask
   * copy is discarded; retain mask propagation only on the base surface.
   * Remove the shared layer before any get_layer_for_write/context/ensure_grids
   * can make a deep copy or refine it. CustomData releases this Mesh's user,
   * leaving the source mask and the separately evaluated base untouched. */
  if (layer && multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_MASK_SCRATCH_V04")) {
    MultiresSubdivisionPhaseTimer timer("drop_layer_mask_scratch_v04", profile_role,
                                        top_level, source.corners_num);
    const bool removed = CustomData_free_layers(&work->corner_data, CD_GRID_PAINT_MASK);
    if (BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
      std::printf("[SUBDIVIDE_MASK_SCRATCH_V04] layer_mask_removed=%d grids=%d\n",
                  int(removed), source.corners_num);
    }
  }
  MDisps *grids = static_cast<MDisps *>(
      CustomData_get_layer_for_write(&work->corner_data, CD_MDISPS, work->corners_num));
  if (!grids) {
    return nullptr;
  }
  {
  MultiresSubdivisionPhaseTimer timer("prepare_displacements", profile_role, top_level, source.corners_num);
  if (multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_PREPARE_PARALLEL_V04")) {
    std::atomic<bool> valid{true};
    const int area = work->corners_num > 0 ? grids[0].totdisp : 0;
    multires_subdivide_grids_v01(work->corners_num, area, [&](const int corner) {
      const MDisps *layer_grid = layer && layer->disps && corner < layer->grids_num ?
                                    &layer->disps[corner] : nullptr;
      if (!bke::multires_layers::subdivide_scratch_v04::prepare_grid(grids[corner], layer_grid, legacy_zero_add)) {
        valid.store(false, std::memory_order_relaxed);
      }
    });
    if (!valid.load(std::memory_order_relaxed)) {
      return nullptr;
    }
    if (BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
      std::printf("[SUBDIVIDE_PREPARE_V04] grids=%d lanes=%d valid=1\n",
                  work->corners_num, multires_subdivide_lanes_v01(work->corners_num, area));
    }
  }
  else {
  for (int corner = 0; corner < work->corners_num; corner++) {
    for (int i = 0; i < grids[corner].totdisp; i++) {
      for (int axis = 0; axis < 3; axis++) {
        if (layer && layer->disps && corner < layer->grids_num &&
            layer->disps[corner].disps != nullptr)
        {
          grids[corner].disps[i][axis] += layer->disps[corner].disps[i][axis];
        }
        else if (layer && legacy_zero_add) {
          grids[corner].disps[i][axis] += 0.0f;
        }
        if (!std::isfinite(grids[corner].disps[i][axis])) {
          return nullptr;
        }
      }
    }
  }
  }
  }
  Object work_object = dna::shallow_copy(*object);
  work_object.data = &work->id;
  MultiresModifierData work_mmd = dna::shallow_copy(mmd);
  work_mmd.sculpt_layers = {};
  MultiresReshapeContext context;
  {
  MultiresSubdivisionPhaseTimer timer("context_create", profile_role, top_level, source.corners_num);
  bool created;
  if (coarse && multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_COARSE_REUSE_V02")) {
    if (!coarse->subdiv) {
      coarse->subdiv = multires_reshape_create_subdiv(nullptr, &work_object, &work_mmd);
    }
    created = coarse->subdiv && multires_reshape_context_create_from_subdiv(
        &context, &work_object, &work_mmd, coarse->subdiv, top_level);
    if (created) {
      coarse->uses++;
    }
    if (BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
      std::printf("[SUBDIVIDE_COARSE_V02] uses=%d ok=%d\n", coarse->uses, int(created));
    }
  }
  else {
    created = multires_reshape_context_create_from_modifier(
        &context, &work_object, &work_mmd, top_level);
  }
  if (!created) {
    return nullptr;
  }
  }
  bool context_live = true;
  BLI_SCOPED_DEFER([&]() { if (context_live) { multires_reshape_context_free(&context); } });
  if (coarse && (multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_TOPOLOGY_V03") ||
                 multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_COMBINED_V05"))) {
    if (!coarse->smooth_cache_v03) {
      coarse->smooth_cache_v03 = multires_subdivide_smooth_cache_create_v03();
    }
    context.subdivide_smooth_cache_v03 = coarse->smooth_cache_v03;
  }
  if (layer && regional_grids.size() == source.corners_num &&
      mode == MultiresSubdivideModeType::CatmullClark &&
      multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_REGIONAL_V03") &&
      !multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_PRESERVE_RETAINED"))
  {
    context.regional_source_layer_v03 = layer;
    context.regional_output_grids_v03 = regional_grids;
  }
  {
  MultiresSubdivisionPhaseTimer timer("grid_allocate_assign", profile_role, top_level, source.corners_num);
  if (!multires_subdivide_move_original_v02(context)) {
    multires_reshape_store_original_grids(&context);
  }
  multires_reshape_ensure_grids(work, top_level);
  multires_reshape_assign_final_elements_from_orig_mdisps(&context);
  multires_reshape_free_original_grids(&context);
  }
  context.detached_subdivision_v01 = true;
  const char *smooth_failure = nullptr;
  try {
    MultiresSubdivisionPhaseTimer timer("smooth_details", profile_role, top_level, source.corners_num);
    if (ELEM(mode, MultiresSubdivideModeType::Linear, MultiresSubdivideModeType::Simple)) {
      multires_reshape_smooth_object_grids(&context, mode);
    }
    else {
      multires_reshape_smooth_object_grids_with_details(&context);
    }
  }
  catch (const std::bad_alloc &) {
    smooth_failure = "allocation failed";
  }
  catch (const std::length_error &) {
    smooth_failure = "allocation exceeds representable size";
  }
  catch (const MultiresReshapeEvaluatorFailure &) {
    smooth_failure = "evaluator initialization failed";
  }
  if (smooth_failure) {
    std::fprintf(stderr, "[SUBDIVIDE_RECOVERY] phase=smooth_details reason=%s\n", smooth_failure);
    return nullptr;
  }
  {
  MultiresSubdivisionPhaseTimer timer("tangent_conversion", profile_role, top_level, source.corners_num);
  if (!multires_reshape_regional_object_to_tangent_v03(&context)) {
    multires_reshape_object_grids_to_tangent_displacement(&context);
  }
  multires_reshape_context_free(&context);
  context_live = false;
  }

  /* Geometry smoothing samples its old geometric lattice. If a mask was
   * independently finer, that traversal can erase real samples when the new
   * geometric level reaches or exceeds the mask level. Restore/refine from
   * the original independent lattice on the detached base, before publishing.
   * Finer-than-target masks are not written by the reshape traversal. */
  if (!layer) {
    const auto *old_masks = static_cast<const GridPaintMask *>(
        CustomData_get_layer(&source.corner_data, CD_GRID_PAINT_MASK));
    auto *new_masks = static_cast<GridPaintMask *>(CustomData_get_layer_for_write(
        &work->corner_data, CD_GRID_PAINT_MASK, work->corners_num));
    if (bool(old_masks) != bool(new_masks)) {
      return nullptr;
    }
    for (int corner = 0; old_masks && corner < work->corners_num; ++corner) {
      const GridPaintMask &old_mask = old_masks[corner];
      GridPaintMask &new_mask = new_masks[corner];
      if (!old_mask.data || old_mask.level <= mmd.totlvl || old_mask.level > top_level) {
        continue;
      }
      const int old_side = bke::subdiv::grid_size_from_level(old_mask.level);
      const int new_side = bke::subdiv::grid_size_from_level(top_level);
      if (!new_mask.data || new_mask.level != top_level ||
          MEM_allocN_len(new_mask.data) < size_t(new_side) * new_side * sizeof(float)) {
        return nullptr;
      }
      bke::multires_journal::refine_mask_from_own_lattice(
          old_mask.data, old_side, new_mask.data, new_side);
    }
  }

  MultiresSubdivisionPhaseTimer hidden_timer("retained_and_hidden", profile_role, top_level, source.corners_num);
  /* ensure_grids reallocates displacement, but not the hidden bitmap. */
  const MDisps *original = static_cast<const MDisps *>(
      CustomData_get_layer(&source.corner_data, CD_MDISPS));
  const int new_side = bke::subdiv::grid_size_from_level(top_level);
  const char *preserve_env = BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_PRESERVE_RETAINED");
  const bool preserve_retained = mode == MultiresSubdivideModeType::CatmullClark &&
                                preserve_env && preserve_env[0] == '1' &&
                                preserve_env[1] == '\0';
  for (int corner = 0; corner < work->corners_num; corner++) {
    if (preserve_retained) {
      const MDisps *layer_grid = layer && layer->disps ? &layer->disps[corner] : nullptr;
      if (!multires_preserve_retained_samples(original[corner], layer_grid, grids[corner])) {
        return nullptr;
      }
    }
    MEM_SAFE_DELETE(grids[corner].hidden);
    if (!original[corner].hidden) {
      continue;
    }
    const int old_side = bke::subdiv::grid_size_from_level(original[corner].level);
    grids[corner].hidden = BLI_BITMAP_NEW(new_side * new_side, "subdivided hidden grid");
    for (int y = 0; y < new_side; y++) {
      for (int x = 0; x < new_side; x++) {
        const int sx = int(std::round(float(x) * (old_side - 1) / (new_side - 1)));
        const int sy = int(std::round(float(y) * (old_side - 1) / (new_side - 1)));
        BLI_BITMAP_SET(grids[corner].hidden, y * new_side + x,
                       BLI_BITMAP_TEST_BOOL(original[corner].hidden, sy * old_side + sx));
      }
    }
  }
  multires_subdivide_trace_grids_audit17(
      "surface", profile_role, grids, work->corners_num, top_level);
  keep_work = true;
  return work;
}
catch (const std::bad_alloc &)
{
  std::fprintf(stderr, "[SUBDIVIDE_RECOVERY] phase=detached_surface reason=allocation failed\n");
  return nullptr;
}
catch (const std::length_error &)
{
  std::fprintf(stderr, "[SUBDIVIDE_RECOVERY] phase=detached_surface reason=allocation exceeds representable size\n");
  return nullptr;
}

/* Convert the already-subdivided unit-layer surface into final deltas in
 * scratch storage. Nothing in the live layer is modified on failure. */
static bool multires_stage_subdivided_layer_serial_v01(const MultiresSculptLayer &layer,
                                           const MDisps *base,
                                           MDisps *result,
                                           const int grids_num,
                                           const int new_level,
                                           const bool allow_sparse = false,
                                           const Span<int8_t> regional_support = {})
{
  if (!base || !result || !layer.disps || layer.grids_num != grids_num ||
      layer.level < 1 || new_level <= layer.level || new_level > 13)
  {
    return false;
  }
  const int old_side = bke::subdiv::grid_size_from_level(layer.level);
  const int new_side = bke::subdiv::grid_size_from_level(new_level);
  for (int corner = 0; corner < grids_num; corner++) {
    const MDisps &old = layer.disps[corner];
    MDisps &grid = result[corner];
    if ((!old.disps && !allow_sparse) || old.level != layer.level || old.totdisp != old_side * old_side ||
        !base[corner].disps || base[corner].level != new_level ||
        base[corner].totdisp != new_side * new_side || !grid.disps ||
        grid.level != new_level || grid.totdisp != new_side * new_side)
    {
      return false;
    }
    /* Retain resample_all's validation of the old layer, including hidden layers. */
    for (int i = 0; old.disps && i < old.totdisp; i++) {
      for (int axis = 0; axis < 3; axis++) {
        if (!std::isfinite(old.disps[i][axis])) {
          return false;
        }
      }
    }
    const bool inactive = regional_support.size() == grids_num && !regional_support[corner];
    for (int i = 0; i < grid.totdisp; i++) {
      for (int axis = 0; axis < 3; axis++) {
        const float delta = inactive ?
            base[corner].disps[i][axis] - base[corner].disps[i][axis] :
            grid.disps[i][axis] - base[corner].disps[i][axis];
        if (!std::isfinite(delta)) {
          return false;
        }
        if (!inactive) {
          grid.disps[i][axis] = delta;
        }
      }
    }
    if (inactive) {
      MEM_SAFE_DELETE(grid.disps);
    }
    /* The scratch surface carries the BASE hidden bitmap. Replace it with the
     * layer's own bitmap, using exactly the old resample_all mapping. */
    MEM_SAFE_DELETE(grid.hidden);
    if (old.hidden) {
      grid.hidden = BLI_BITMAP_NEW(grid.totdisp, "subdivided sculpt layer hidden");
      for (int y = 0; y < new_side; y++) {
        const float v = float(y) * float(old_side - 1) / float(new_side - 1);
        const int sy = int(std::round(v));
        for (int x = 0; x < new_side; x++) {
          const float u = float(x) * float(old_side - 1) / float(new_side - 1);
          const int sx = int(std::round(u));
          BLI_BITMAP_SET(grid.hidden, y * new_side + x,
                         BLI_BITMAP_TEST_BOOL(old.hidden, sy * old_side + sx));
        }
      }
    }
  }
  return true;
}

static bool multires_stage_subdivided_layer(const MultiresSculptLayer &layer,
                                           const MDisps *base,
                                           MDisps *result,
                                           const int grids_num,
                                           const int new_level,
                                           const bool allow_sparse = false,
                                           const Span<int8_t> regional_support = {},
                                           const MutableSpan<uint8_t> zero_candidates = {})
{
  if (!zero_candidates.is_empty() && zero_candidates.size() != grids_num) {
    return false;
  }
  if (!multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_PARALLEL_V01")) {
    /* V10 is scoped to the parallel compact path. */
    if (!zero_candidates.is_empty()) {
      return false;
    }
    return multires_stage_subdivided_layer_serial_v01(
        layer, base, result, grids_num, new_level, allow_sparse, regional_support);
  }

  if (!base || !result || !layer.disps || layer.grids_num != grids_num ||
      layer.level < 1 || new_level <= layer.level || new_level > 13)
  {
    return false;
  }
  const int old_side = bke::subdiv::grid_size_from_level(layer.level);
  const int new_side = bke::subdiv::grid_size_from_level(new_level);
  const auto validate = [&](const int corner) {
    const MDisps &old = layer.disps[corner];
    const MDisps &grid = result[corner];
    if ((!old.disps && !allow_sparse) || old.level != layer.level || old.totdisp != old_side * old_side ||
        !base[corner].disps || base[corner].level != new_level ||
        base[corner].totdisp != new_side * new_side || !grid.disps ||
        grid.level != new_level || grid.totdisp != new_side * new_side)
    {
      return false;
    }
    /* Retain resample_all's validation of the old layer, including hidden layers. */
    for (int i = 0; old.disps && i < old.totdisp; i++) {
      for (int axis = 0; axis < 3; axis++) {
        if (!std::isfinite(old.disps[i][axis])) {
          return false;
        }
      }
    }
    return true;
  };
  std::atomic<bool> valid{true};
  {
    MultiresSubdivisionPhaseTimer timer("validate_delta_v01", "layer", new_level, grids_num);
    multires_subdivide_grids_v01(grids_num, new_side * new_side, [&](const int corner) {
      if (!validate(corner)) {
        valid.store(false, std::memory_order_relaxed);
      }
    });
  }
  if (!valid.load(std::memory_order_relaxed)) {
    return false;
  }
  multires_subdivide_grids_v01(grids_num, new_side * new_side, [&](const int corner) {
    const MDisps &old = layer.disps[corner];
    MDisps &grid = result[corner];
    const bool inactive = regional_support.size() == grids_num && !regional_support[corner];
    /* Use separate loop instantiations so flag-off retains the original
     * arithmetic and does not execute a per-component classification branch. */
    const auto extract = [&](const auto track_zero) {
      bke::multires_layers::subdivide_work_v01::ZeroScanV10 zero_scan;
      for (int i = 0; i < grid.totdisp; i++) {
        for (int axis = 0; axis < 3; axis++) {
          const float delta = inactive ?
              base[corner].disps[i][axis] - base[corner].disps[i][axis] :
              grid.disps[i][axis] - base[corner].disps[i][axis];
          if (!std::isfinite(delta)) {
            valid.store(false, std::memory_order_relaxed);
          }
          if (!inactive) {
            grid.disps[i][axis] = delta;
            if constexpr (decltype(track_zero)::value) {
              zero_scan.add(grid.disps[i][axis]);
            }
          }
        }
      }
      if constexpr (decltype(track_zero)::value) {
        zero_candidates[corner] = uint8_t(zero_scan.all_zero());
      }
    };
    if (!inactive && !zero_candidates.is_empty()) {
      extract(std::true_type{});
    }
    else {
      extract(std::false_type{});
    }
    if (inactive) {
      MEM_SAFE_DELETE(grid.disps);
    }
    /* The scratch surface carries the BASE hidden bitmap. Replace it with the
     * layer's own bitmap, using exactly the old resample_all mapping. */
    MEM_SAFE_DELETE(grid.hidden);
    if (old.hidden) {
      grid.hidden = BLI_BITMAP_NEW(grid.totdisp, "subdivided sculpt layer hidden");
      for (int y = 0; y < new_side; y++) {
        const float v = float(y) * float(old_side - 1) / float(new_side - 1);
        const int sy = int(std::round(v));
        for (int x = 0; x < new_side; x++) {
          const float u = float(x) * float(old_side - 1) / float(new_side - 1);
          const int sx = int(std::round(u));
          BLI_BITMAP_SET(grid.hidden, y * new_side + x,
                         BLI_BITMAP_TEST_BOOL(old.hidden, sy * old_side + sx));
        }
      }
    }
  });
  if (BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
    std::printf("[SUBDIVIDE_WORK_V01] grids=%d area=%d lanes=%d valid=%d\n",
                grids_num, new_side * new_side,
                multires_subdivide_lanes_v01(grids_num, new_side * new_side),
                int(valid.load(std::memory_order_relaxed)));
  }
  return valid.load(std::memory_order_relaxed);
}

/* Restore the actual layer delta rather than (base + delta) - base, which
 * can lose low bits through floating-point cancellation. Only detached ordinary
 * layer grids reach this helper. Absent source pages denote logical zero;
 * newly inserted samples keep the globally evaluated subdivision result. */
static bool multires_restore_retained_layer_deltas(const MultiresSculptLayer &layer,
                                                  MDisps *result,
                                                  const int count,
                                                  const int new_level)
{
  if (!layer.disps || !result || layer.grids_num != count || count <= 0 ||
      layer.level < 1 || new_level <= layer.level || new_level > 13 ||
      MEM_allocN_len(layer.disps) < size_t(count) * sizeof(MDisps) ||
      MEM_allocN_len(result) < size_t(count) * sizeof(MDisps)) {
    return false;
  }
  const int old_side = bke::subdiv::grid_size_from_level(layer.level);
  const int new_side = bke::subdiv::grid_size_from_level(new_level);
  if ((new_side - 1) % (old_side - 1) != 0) {
    return false;
  }
  const int stride = (new_side - 1) / (old_side - 1);
  for (int corner = 0; corner < count; ++corner) {
    const MDisps &old = layer.disps[corner];
    MDisps &dst = result[corner];
    if (old.level != layer.level || old.totdisp != old_side * old_side ||
        dst.level != new_level || dst.totdisp != new_side * new_side || !dst.disps ||
        MEM_allocN_len(dst.disps) < size_t(dst.totdisp) * sizeof(float[3]) ||
        (old.disps && MEM_allocN_len(old.disps) < size_t(old.totdisp) * sizeof(float[3]))) {
      return false;
    }
    for (int y = 0; y < old_side; ++y) {
      for (int x = 0; x < old_side; ++x) {
        const int src = y * old_side + x;
        const int target = y * stride * new_side + x * stride;
        if (old.disps) {
          for (int axis = 0; axis < 3; ++axis) {
            if (!std::isfinite(old.disps[src][axis])) {
              return false;
            }
          }
          std::memcpy(dst.disps[target], old.disps[src], sizeof(float[3]));
        }
        else {
          std::memset(dst.disps[target], 0, sizeof(float[3]));
        }
      }
    }
  }
  if (BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
    std::printf("[SUBDIVIDE_RETAINED_DELTA] uid=%llu grids=%d old=%d new=%d staged=1\n",
                static_cast<unsigned long long>(layer.sculpt_uid), count, layer.level, new_level);
  }
  return true;
}

/* Subdivision propagates detail beyond the old support. Never skip old null
 * grids locally: run the native global surface algorithm first, and release
 * only final all-zero delta arrays after successful extraction. */
static void multires_subdivide_prune_zero_v01(MDisps *grids,
                                               const int count,
                                               const int level,
                                               const Span<uint8_t> zero_candidates = {})
{
  if (!multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_ZERO_V01")) {
    return;
  }
  MultiresSubdivisionPhaseTimer timer("prune_exact_zero_v01", "layer", level, count);
  std::atomic<int64_t> released{0};
  const int side = bke::subdiv::grid_size_from_level(level);
  bool fused = count > 0 && zero_candidates.size() == count;
  if (fused && multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_ZERO_SCAN_VERIFY_V10")) {
    /* Independent legacy oracle before any release. A mismatch falls back
     * for the whole layer and is a native qualification failure. */
    std::atomic<int> mismatches{0};
    multires_subdivide_grids_v01(count, side * side, [&](const int grid) {
      const bool expected = bke::multires_layers::subdivide_work_v01::exactly_zero(
          grids[grid].disps, grids[grid].totdisp);
      const bool observed = grids[grid].disps != nullptr && zero_candidates[grid] != 0;
      if (expected != observed) {
        mismatches.fetch_add(1, std::memory_order_relaxed);
      }
    });
    const int mismatch_count = mismatches.load(std::memory_order_relaxed);
    std::printf("[SUBDIVIDE_ZERO_SCAN_VERIFY_V10] grids=%d mismatches=%d fallback=%d\n",
                count, mismatch_count, int(mismatch_count != 0));
    fused = mismatch_count == 0;
  }
  multires_subdivide_grids_v01(count, side * side, [&](const int grid) {
    /* Preserve legacy null-grid semantics; receipts are consumed only after
     * successful staging and the existing pre-prune audit trace. */
    const bool zero = fused ?
        (grids[grid].disps != nullptr && zero_candidates[grid] != 0) :
        bke::multires_layers::subdivide_work_v01::exactly_zero(
            grids[grid].disps, grids[grid].totdisp);
    if (zero) {
      MEM_SAFE_DELETE(grids[grid].disps);
      /* Preserve the descriptor and its independent hidden bitmap. */
      released.fetch_add(1, std::memory_order_relaxed);
    }
  });
  if (BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
    if (fused) {
      std::printf("[SUBDIVIDE_ZERO_SCAN_V10] grids=%d released=%lld receipt_bytes=%zu\n",
                  count, static_cast<long long>(released.load()), size_t(count));
    }
    std::printf("[SUBDIVIDE_ZERO_V01] grids=%d released=%lld payload_saved_mib=%.3f\n",
                count, static_cast<long long>(released.load()),
                double(released.load()) * side * side * sizeof(float[3]) / (1024.0 * 1024.0));
  }
}

/* Called only after every layer has been staged and the sculpt session flushed.
 * Scratch destruction releases the old grids after ownership is exchanged. */
static void multires_publish_subdivided_layer(MultiresSculptLayer &layer,
                                             MDisps *result,
                                             const int new_level)
{
  for (int corner = 0; corner < layer.grids_num; corner++) {
    std::swap(layer.disps[corner], result[corner]);
  }
  layer.level = new_level;
}

/* The first sparse-subdivide optimization handles structurally empty layers
 * only. Partial layers keep the existing global algorithm and seam propagation.
 * L0 contributions and layer hidden bitmaps retain their established path. */
static bool multires_layer_can_keep_empty_subdivide(const MultiresSculptLayer &layer)
{
  if (layer.level <= 0 || layer.level > 13 || layer.disps == nullptr || layer.grids_num <= 0) {
    return false;
  }
  if (layer.base_deltas != nullptr) {
    for (int vertex = 0; vertex < layer.base_verts_num; vertex++) {
      const float *delta = layer.base_deltas[vertex];
      if (delta[0] != 0.0f || delta[1] != 0.0f || delta[2] != 0.0f) {
        return false;
      }
    }
  }
  const int side = bke::subdiv::grid_size_from_level(layer.level);
  for (int grid = 0; grid < layer.grids_num; grid++) {
    const MDisps &data = layer.disps[grid];
    if (data.disps != nullptr || data.hidden != nullptr || data.level != layer.level ||
        data.totdisp != side * side)
    {
      return false;
    }
  }
  return true;
}

static void multires_publish_empty_subdivided_layer(MultiresSculptLayer &layer,
                                                   const int new_level)
{
  const int side = bke::subdiv::grid_size_from_level(new_level);
  for (int grid = 0; grid < layer.grids_num; grid++) {
    BLI_assert(layer.disps[grid].disps == nullptr && layer.disps[grid].hidden == nullptr);
    layer.disps[grid].level = new_level;
    layer.disps[grid].totdisp = side * side;
  }
  layer.level = new_level;
}

/* Check allocated zero buffers too. Hidden grids and nonzero L0 deltas retain
 * the established surface pipeline. A non-finite component cannot be empty. */
static bool multires_compact_layer_is_empty(const MultiresSculptLayer &layer)
{
  if (layer.level < 1 || layer.level > 13 || !layer.disps || layer.grids_num <= 0) {
    return false;
  }
  if (layer.base_deltas &&
      !bke::multires_layers::subdivide_work_v01::exactly_zero(
          layer.base_deltas, layer.base_verts_num)) {
    return false;
  }
  const int side = bke::subdiv::grid_size_from_level(layer.level);
  for (int corner = 0; corner < layer.grids_num; corner++) {
    const MDisps &grid = layer.disps[corner];
    if (grid.level != layer.level || grid.totdisp != side * side || grid.hidden) {
      return false;
    }
    if (grid.disps &&
        !bke::multires_layers::subdivide_work_v01::exactly_zero(grid.disps, grid.totdisp)) {
      return false;
    }
  }
  return true;
}

/* All new payloads remain staged until every layer succeeds. Retain only the
 * necessary MDisps, rather than a complete Mesh and paint masks per layer. */
struct MultiresCompactSubdivisionStage {
  int corners_num;
  std::vector<std::pair<MultiresSculptLayer *, MDisps *>> layers;

  explicit MultiresCompactSubdivisionStage(const int corners_num) : corners_num(corners_num) {}
  MultiresCompactSubdivisionStage(const MultiresCompactSubdivisionStage &) = delete;
  MultiresCompactSubdivisionStage &operator=(const MultiresCompactSubdivisionStage &) = delete;
  ~MultiresCompactSubdivisionStage()
  {
    for (const auto &[layer, grids] : layers) {
      (void)layer;
      for (int corner = 0; corner < corners_num; corner++) {
        MEM_SAFE_DELETE(grids[corner].disps);
        MEM_SAFE_DELETE(grids[corner].hidden);
      }
      MEM_delete(grids);
    }
  }
};

/* Prepare every base/mask write target before live layer publication.
 * This is synchronous staging, not a lifetime lease. COW can change
 * storage identity but no sample or level is committed by prepare(). */
struct MultiresSubdivisionWriteTargets {
  MDisps *destination = nullptr;
  MDisps *new_base = nullptr;
  GridPaintMask *masks = nullptr;
  GridPaintMask *new_masks = nullptr;

  bool prepare(Mesh &mesh, Mesh &base)
  {
    if (mesh.corners_num != base.corners_num || mesh.corners_num <= 0 ||
        !CustomData_get_layer(&mesh.corner_data, CD_MDISPS) ||
        !CustomData_get_layer(&base.corner_data, CD_MDISPS) ||
        bool(CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK)) !=
            bool(CustomData_get_layer(&base.corner_data, CD_GRID_PAINT_MASK))) {
      return false;
    }
    const bool expected_mask = CustomData_has_layer(&mesh.corner_data, CD_GRID_PAINT_MASK);
    mesh.runtime->multires_master_writes.before_layout_change();
    destination = static_cast<MDisps *>(
        CustomData_get_layer_for_write(&mesh.corner_data, CD_MDISPS, mesh.corners_num));
    new_base = static_cast<MDisps *>(
        CustomData_get_layer_for_write(&base.corner_data, CD_MDISPS, base.corners_num));
    masks = static_cast<GridPaintMask *>(CustomData_get_layer_for_write(
        &mesh.corner_data, CD_GRID_PAINT_MASK, mesh.corners_num));
    new_masks = static_cast<GridPaintMask *>(CustomData_get_layer_for_write(
        &base.corner_data, CD_GRID_PAINT_MASK, base.corners_num));
    return destination && new_base && bool(masks) == bool(new_masks) &&
           bool(masks) == expected_mask;
  }

  void publish(const int corners)
  {
    for (int corner = 0; corner < corners; ++corner) {
      std::swap(destination[corner], new_base[corner]);
      if (masks) {
        std::swap(masks[corner], new_masks[corner]);
      }
    }
  }
};

static bool multires_subdivide_compact_layers(Object *object,
                                              MultiresModifierData *mmd,
                                              const int top_level,
                                              const MultiresSubdivideModeType mode)
{
  const double started = BLI_time_now_seconds();
  const bool preserve_retained = mode == MultiresSubdivideModeType::CatmullClark &&
      multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_PRESERVE_RETAINED");
  Mesh *mesh = id_cast<Mesh *>(object->data);
  MultiresSubdivisionPhaseTimer total_timer("compact_including_cleanup", "all", top_level, mesh->corners_num);
  std::vector<MultiresSculptLayer *> empty;
  empty.reserve(mmd->sculpt_layers.count());
  {
  MultiresSubdivisionPhaseTimer timer("classify_empty", "all", top_level, mesh->corners_num);
  for (MultiresSculptLayer &layer : mmd->sculpt_layers) {
    /* Empty-layer skipping is a separate numerical optimization. Keep the
     * default Compact route aligned with Legacy until native parity passes. */
    if (multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_COMPACT_EMPTY_EXPERIMENT") &&
        multires_compact_layer_is_empty(layer)) {
      empty.push_back(&layer);
    }
  }
  }
  MultiresSubdivideCoarseV02 coarse;
  Mesh *base = multires_subdivide_layer_surface(object, *mmd, nullptr, top_level, mode, &coarse);
  BLI_SCOPED_DEFER([&]() { if (base) { BKE_id_free(nullptr, base); } });
  MultiresCompactSubdivisionStage staged(mesh->corners_num);
  staged.layers.reserve(mmd->sculpt_layers.count());
  bool valid = base != nullptr;
  const MDisps *base_grids = base ? static_cast<const MDisps *>(
      CustomData_get_layer(&base->corner_data, CD_MDISPS)) : nullptr;
  valid = valid && base_grids &&
          MEM_allocN_len(base_grids) >= size_t(mesh->corners_num) * sizeof(MDisps);
  for (MultiresSculptLayer &layer : mmd->sculpt_layers) {
    if (!valid) {
      break;
    }
    if (std::find(empty.begin(), empty.end(), &layer) != empty.end()) {
      continue;
    }
    Array<int8_t> regional_grids(
        !preserve_retained && multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_REGIONAL_V03") ?
            mesh->corners_num : 0,
        int8_t(1));
    Mesh *surface = multires_subdivide_layer_surface(
        object, *mmd, &layer, top_level, mode, &coarse, regional_grids, true);
    if (!surface) {
      valid = false;
      break;
    }
    BLI_SCOPED_DEFER([&]() { if (surface) { BKE_id_free(nullptr, surface); } });
    MDisps *grids = static_cast<MDisps *>(CustomData_get_layer_for_write(
        &surface->corner_data, CD_MDISPS, surface->corners_num));
    if (!grids || surface->corners_num != mesh->corners_num ||
        MEM_allocN_len(grids) < size_t(mesh->corners_num) * sizeof(MDisps)) {
      valid = false;
      break;
    }
    const bool combined_v05 =
        multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_COMBINED_V05") &&
        multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_ZERO_V01");
    if (!regional_grids.is_empty() && !combined_v05) {
      /* Exact base bytes produce exact zero deltas in unchanged native staging. */
      const int side = bke::subdiv::grid_size_from_level(top_level);
      for (int g = 0; g < mesh->corners_num; ++g) {
        if (!regional_grids[g]) {
          if (!grids[g].disps || !base_grids[g].disps ||
              grids[g].level != top_level || base_grids[g].level != top_level ||
              grids[g].totdisp != side * side || base_grids[g].totdisp != side * side ||
              MEM_allocN_len(grids[g].disps) < size_t(side) * side * sizeof(float[3]) ||
              MEM_allocN_len(base_grids[g].disps) < size_t(side) * side * sizeof(float[3]))
          {
            valid = false;
            break;
          }
          std::memcpy(grids[g].disps, base_grids[g].disps,
                      sizeof(float[3]) * grids[g].totdisp);
        }
      }
    }
    if (!valid) {
      break;
    }
    /* V10 is opt-in and only produces receipts for the compact parallel
     * extraction path that already performs exact-zero pruning. */
    const bool fused_zero = !preserve_retained &&
        multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_ZERO_SCAN_V10") &&
        multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_ZERO_V01") &&
        multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_PARALLEL_V01");
    Array<uint8_t> zero_candidates(fused_zero ? mesh->corners_num : 0, uint8_t(0));
    {
    MultiresSubdivisionPhaseTimer timer("extract_delta", "layer", top_level, mesh->corners_num);
    valid = multires_stage_subdivided_layer(
        layer, base_grids, grids, mesh->corners_num, top_level, true,
        combined_v05 ? regional_grids.as_span() : Span<int8_t>(),
        zero_candidates.as_mutable_span());
    if (combined_v05 && !regional_grids.is_empty() &&
        BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
      const int inactive = int(std::count(regional_grids.begin(), regional_grids.end(), int8_t(0)));
      std::printf("[SUBDIVIDE_COMBINED_STAGING_V05] inactive=%d/%d valid=%d\n",
                  inactive, mesh->corners_num, int(valid));
    }
    }
    if (valid && preserve_retained) {
      valid = multires_restore_retained_layer_deltas(layer, grids, mesh->corners_num, top_level);
    }
    if (valid) {
      multires_subdivide_trace_grids_audit17(
          "delta", "layer", grids, mesh->corners_num, top_level);
      multires_subdivide_prune_zero_v01(
          grids, mesh->corners_num, top_level, zero_candidates.as_span());
      MDisps *owned = MEM_new_array_zeroed<MDisps>(mesh->corners_num, "staged compact layer grids");
      for (int corner = 0; corner < mesh->corners_num; corner++) {
        std::swap(owned[corner], grids[corner]);
      }
      staged.layers.emplace_back(&layer, owned);
    }
    /* The layer's final grids are owned by staged; discard its duplicate mesh,
     * attributes and paint-mask storage before processing the next layer. */
    {
    MultiresSubdivisionPhaseTimer timer("free_surface_mesh", "layer", top_level, mesh->corners_num);
    BKE_id_free(nullptr, surface);
    surface = nullptr;
    }
  }
  {
  MultiresSubdivisionPhaseTimer timer("force_sculpt_rebuild", "all", top_level, mesh->corners_num);
  valid = valid && multires_force_sculpt_rebuild(object);
  }
  MultiresSubdivisionWriteTargets targets;
  valid = valid && !multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_BASE_REJECT_STAGED") &&
          targets.prepare(*mesh, *base);
  if (valid) {
    MultiresSubdivisionPhaseTimer timer("publish_facesets", "all", top_level, mesh->corners_num);
    /* before_layout_change() was recorded by targets.prepare(). */
    for (MultiresSculptLayer *layer : empty) {
      bke::multires_layers::weight_hot_delta_cache_invalidate(layer);
      for (int corner = 0; corner < layer->grids_num; corner++) {
        MEM_SAFE_DELETE(layer->disps[corner].disps);
      }
      multires_publish_empty_subdivided_layer(*layer, top_level);
    }
    for (const auto &[layer, grids] : staged.layers) {
      bke::multires_layers::weight_hot_delta_cache_invalidate(layer);
      multires_publish_subdivided_layer(*layer, grids, top_level);
    }
    targets.publish(mesh->corners_num);
    multires_set_tot_level(object, mmd, top_level);
    mmd->sculpt_layer_recording = 0;
  }
  if (BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
    std::printf("[SUBDIVIDE_COMPACT] success=%d layers=%d empty=%d active=%d live_layer_meshes_max=1 total=%.3fms\n",
                int(valid), int(mmd->sculpt_layers.count()), int(empty.size()),
                int(staged.layers.size()), (BLI_time_now_seconds() - started) * 1000.0);
  }
  return valid;
}

/* Validate actual allocated extents before the scratch path reads any
 * per-grid sample. The existing compatible() checks metadata, not lengths.
 * No writable CustomData acquisition or payload materialization here. */
static bool multires_subdivide_source_storage_valid(const MultiresModifierData &mmd,
                                                    const Mesh &mesh)
{
  if (mmd.totlvl < 1 || mmd.totlvl > 13 || mesh.corners_num <= 0 ||
      mesh.verts_num < 0) {
    return false;
  }
  const int side = bke::subdiv::grid_size_from_level(mmd.totlvl);
  const int area = side * side;
  const auto *base = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  const size_t directory_bytes = size_t(mesh.corners_num) * sizeof(MDisps);
  if (!base || MEM_allocN_len(base) < directory_bytes) {
    return false;
  }
  const auto valid_grid = [&](const MDisps &grid, bool require_dense) {
    return grid.level == mmd.totlvl && grid.totdisp == area &&
           (!require_dense || grid.disps) &&
           (!grid.disps || MEM_allocN_len(grid.disps) >= size_t(area) * sizeof(float[3])) &&
           (!grid.hidden || MEM_allocN_len(grid.hidden) >= size_t((area + 31) / 32) * sizeof(BLI_bitmap));
  };
  for (int corner = 0; corner < mesh.corners_num; ++corner) {
    if (!valid_grid(base[corner], true)) {
      return false;
    }
  }
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.level != mmd.totlvl || layer.grids_num != mesh.corners_num ||
        !layer.disps || MEM_allocN_len(layer.disps) < directory_bytes ||
        (layer.base_deltas &&
         (layer.base_verts_num != mesh.verts_num ||
          MEM_allocN_len(layer.base_deltas) < size_t(mesh.verts_num) * sizeof(float[3])))) {
      return false;
    }
    for (int corner = 0; corner < mesh.corners_num; ++corner) {
      if (!valid_grid(layer.disps[corner], false)) {
        return false;
      }
    }
  }
  return true;
}

/* Validate actual mask storage before copying it into the detached evaluator.
 * The mask lattice is independent of the geometric level. */
static bool multires_subdivide_mask_storage_valid(const Mesh &mesh)
{
  const auto *masks = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  if (!masks) {
    return true;
  }
  if (MEM_allocN_len(masks) < size_t(mesh.corners_num) * sizeof(GridPaintMask)) {
    return false;
  }
  for (int corner = 0; corner < mesh.corners_num; ++corner) {
    const GridPaintMask &mask = masks[corner];
    if (!mask.data) {
      continue;
    }
    if (mask.level < 1 || mask.level > 13) {
      return false;
    }
    const int side = bke::subdiv::grid_size_from_level(mask.level);
    if (MEM_allocN_len(mask.data) < size_t(side) * side * sizeof(float)) {
      return false;
    }
    for (int i = 0; i < side * side; ++i) {
      if (!std::isfinite(mask.data[i]) || mask.data[i] < 0.0f || mask.data[i] > 1.0f) {
        return false;
      }
    }
  }
  return true;
}

/* Input descriptors and allocation extents must already be validated.
 * Detached grids are immutable here; use the existing bounded worker policy.
 * No floating-point reduction or change in sample order/representation. */
static bool multires_subdivide_finite_base_output(const MDisps *grids,
                                                   const int corners,
                                                   const int level)
{
  MultiresSubdivisionPhaseTimer timer("validate_base_output", "base", level, corners);
  const int side = bke::subdiv::grid_size_from_level(level);
  std::atomic<bool> valid{true};
  multires_subdivide_grids_v01(corners, side * side, [&](const int corner) {
    if (!valid.load(std::memory_order_relaxed)) { return; }
    const MDisps &grid = grids[corner];
    for (int i = 0; i < grid.totdisp; ++i) {
      for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(grid.disps[i][axis])) {
          valid.store(false, std::memory_order_relaxed);
          return;
        }
      }
    }
  });
  return valid.load(std::memory_order_relaxed);
}

/* Existing positive-level base-only subdivision now uses the same detached
 * native surface evaluator as the layered route, including hidden resampling.
 * No live payload write occurs before the complete output has been validated.
 * Caller still owns synchronous operator serialization; Face Sets/L0 and
 * allocation admission are separate follow-up transaction work. */
static bool multires_subdivide_base_staged(Object *object,
                                           MultiresModifierData *mmd,
                                           const int top_level,
                                           const MultiresSubdivideModeType mode)
{
  Mesh &mesh = *id_cast<Mesh *>(object->data);
  if (!multires_force_sculpt_rebuild(object) ||
      !multires_subdivide_source_storage_valid(*mmd, mesh) ||
      !multires_subdivide_mask_storage_valid(mesh)) {
    return false;
  }
  Mesh *work = multires_subdivide_layer_surface(object, *mmd, nullptr, top_level, mode);
  if (!work) {
    return false;
  }
  BLI_SCOPED_DEFER([&]() { BKE_id_free(nullptr, work); });
  MultiresModifierData staged_mmd = dna::shallow_copy(*mmd);
  staged_mmd.totlvl = top_level;
  if (!multires_subdivide_source_storage_valid(staged_mmd, *work) ||
      !multires_subdivide_mask_storage_valid(*work)) {
    return false;
  }
  const auto *result = static_cast<const MDisps *>(
      CustomData_get_layer(&work->corner_data, CD_MDISPS));
  const auto *old_masks = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  const auto *result_masks = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&work->corner_data, CD_GRID_PAINT_MASK));
  if (bool(old_masks) != bool(result_masks)) {
    return false;
  }
  if (!multires_subdivide_finite_base_output(result, mesh.corners_num, top_level)) {
    return false;
  }
  for (int corner = 0; corner < mesh.corners_num; ++corner) {
    if (old_masks && old_masks[corner].data &&
        (!result_masks[corner].data || result_masks[corner].level < old_masks[corner].level)) {
      return false;
    }
  }
  /* Opt-in native fault injection after complete staging, before publication. */
  if (multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_BASE_REJECT_STAGED")) {
    return false;
  }
  mesh.runtime->multires_master_writes.before_layout_change();
  auto *destination = static_cast<MDisps *>(
      CustomData_get_layer_for_write(&mesh.corner_data, CD_MDISPS, mesh.corners_num));
  auto *new_base = static_cast<MDisps *>(
      CustomData_get_layer_for_write(&work->corner_data, CD_MDISPS, work->corners_num));
  auto *masks = static_cast<GridPaintMask *>(CustomData_get_layer_for_write(
      &mesh.corner_data, CD_GRID_PAINT_MASK, mesh.corners_num));
  auto *new_masks = static_cast<GridPaintMask *>(CustomData_get_layer_for_write(
      &work->corner_data, CD_GRID_PAINT_MASK, work->corners_num));
  if (!destination || !new_base || bool(masks) != bool(new_masks) ||
      bool(masks) != bool(old_masks)) {
    return false;
  }
  for (int corner = 0; corner < mesh.corners_num; ++corner) {
    std::swap(destination[corner], new_base[corner]);
    if (masks) {
      std::swap(masks[corner], new_masks[corner]);
    }
  }
  multires_set_tot_level(object, mmd, top_level);
  return true;
}

/* A fresh Multires owns no displacement yet. Never overwrite another
 * modifier's retained grids when the zero-level owner is out of sync.
 * An existing but entirely empty descriptor layer is safe to initialize. */
static bool multires_subdivide_initial_staged(Object *object,
                                              MultiresModifierData *mmd,
                                              const int top_level,
                                              const MultiresSubdivideModeType mode,
                                              MultiresModifierData *staged_binding)
{
  Mesh &mesh = *id_cast<Mesh *>(object->data);
  if (mmd->totlvl != 0 || mesh.corners_num <= 0 ||
      !multires_force_sculpt_rebuild(object) ||
      CustomData_external_test(&mesh.corner_data, CD_MDISPS)) {
    return false;
  }
  const auto *old = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  if (old) {
    if (MEM_allocN_len(old) < size_t(mesh.corners_num) * sizeof(MDisps)) {
      return false;
    }
    for (int corner = 0; corner < mesh.corners_num; ++corner) {
      if (old[corner].disps || old[corner].hidden || old[corner].totdisp || old[corner].level) {
        return false;
      }
    }
  }

  Mesh *work = BKE_mesh_copy_for_eval(mesh);
  if (!work) {
    return false;
  }
  BLI_SCOPED_DEFER([&]() { BKE_id_free(nullptr, work); });
  /* Initializing geometry does not initialize or promote a Mask master. */
  CustomData_free_layers(&work->corner_data, CD_GRID_PAINT_MASK);
  if (!CustomData_has_layer(&work->corner_data, CD_MDISPS)) {
    CustomData_add_layer(&work->corner_data, CD_MDISPS, CD_SET_DEFAULT, work->corners_num);
  }
  if (!CustomData_has_layer(&work->corner_data, CD_MDISPS)) {
    return false;
  }
  Object work_object = dna::shallow_copy(*object);
  work_object.data = &work->id;
  MultiresModifierData staged_mmd = dna::shallow_copy(*mmd);
  staged_mmd.sculpt_layers = {};
  if (ELEM(mode, MultiresSubdivideModeType::Linear, MultiresSubdivideModeType::Simple)) {
    if (!multires_subdivide_initialize_linear_scratch(&work_object, &staged_mmd)) {
      return false;
    }
    if (top_level > 1) {
      /* Use the normal native surface solver from the initialized L1.
       * The live modifier remains at L0 throughout. */
      Mesh *higher = multires_subdivide_layer_surface(
          &work_object, staged_mmd, nullptr, top_level, mode);
      if (!higher) {
        return false;
      }
      BKE_id_free(nullptr, work);
      work = higher;
      work_object.data = &work->id;
    }
  }
  else {
    multires_reshape_ensure_grids(work, top_level, true);
  }
  staged_mmd.totlvl = top_level;
  if (!multires_subdivide_source_storage_valid(staged_mmd, *work)) {
    return false;
  }
  const auto *result = static_cast<const MDisps *>(
      CustomData_get_layer(&work->corner_data, CD_MDISPS));
  if (!multires_subdivide_finite_base_output(result, work->corners_num, top_level)) {
    return false;
  }
  if (multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_BASE_REJECT_STAGED")) {
    return false;
  }
  /* Acquire scratch and live directories before the L0 corner-ID writer.
   * If there was no live directory, allocate only empty descriptors and
   * remove them on refusal. No dense displacement is copied. */
  auto *new_base = static_cast<MDisps *>(
      CustomData_get_layer_for_write(&work->corner_data, CD_MDISPS, work->corners_num));
  if (!new_base) {
    return false;
  }
  mesh.runtime->multires_master_writes.before_layout_change();
  const bool created_directory = !old;
  bool committed = false;
  BLI_SCOPED_DEFER([&]() {
    if (created_directory && !committed) {
      CustomData_free_layers(&mesh.corner_data, CD_MDISPS);
    }
  });
  auto *destination = static_cast<MDisps *>(old ?
      CustomData_get_layer_for_write(&mesh.corner_data, CD_MDISPS, mesh.corners_num) :
      CustomData_add_layer(&mesh.corner_data, CD_MDISPS, CD_SET_DEFAULT, mesh.corners_num));
  if (!destination) {
    return false;
  }
  /* Existing corner attributes are checked, or new ones initialized, only
   * after the geometry solver and fault gate succeeded. The remaining
   * synchronous publication uses the acquired MDisps allocation, whose
   * data is separate from the CustomData layer directory. */
  if (staged_binding && !bke::multires_layers::base_remap_for_l0_subdivision(
                            *mmd, mesh, [&]() {
                              return bke::multires_layers::prepare_l0_subdivision_corner_binding(
                                  *mmd, mesh, *staged_binding);
                            })) {
    return false;
  }
  for (int corner = 0; corner < mesh.corners_num; ++corner) {
    std::swap(destination[corner], new_base[corner]);
  }
  multires_set_tot_level(object, mmd, top_level);
  committed = true;
  return true;
}

/* Stage every changed Face Set descriptor and dense payload before geometry
 * publication. Compose the legacy nearest-neighbor maps without allocating
 * an intermediate dense master. Uniform and already-finer grids stay sparse
 * or untouched respectively. */
struct MultiresSubdivisionFaceSets {
  MultiresModifierData staged{};

  ~MultiresSubdivisionFaceSets()
  {
    bke::multires_layers::faceset_clear(staged);
  }
  bool prepare(const MultiresModifierData &mmd, const Mesh &mesh, const int target)
  {
    const bool coarse_attribute = mesh.attributes().contains(".sculpt_face_set");
    if (target < 1 || target > 13 || mesh.corners_num <= 0) {
      return false;
    }
    if (mmd.sculpt_face_set_grids) {
      if (!bke::multires_layers::faceset_master_valid(mmd, mesh.corners_num)) {
        return false;
      }
      if (mmd.sculpt_face_set_level >= target) {
        return true;
      }
      const int old_side = bke::subdiv::grid_size_from_level(mmd.sculpt_face_set_level);
      const int new_side = bke::subdiv::grid_size_from_level(target);
      const int intermediate_side = coarse_attribute && mmd.totlvl > mmd.sculpt_face_set_level ?
          bke::subdiv::grid_size_from_level(mmd.totlvl) : old_side;
      Array<int> coordinate(new_side);
      for (int i = 0; i < new_side; ++i) {
        coordinate[i] = bke::multires_journal::faceset_subdivision_source(
            i, old_side, intermediate_side, new_side);
      }
      /* DNA descriptors have default member initializers. Construct them
       * just like faceset_ensure_from_mesh and release with MEM_delete. */
      staged.sculpt_face_set_grids = MEM_new_array<MultiresFaceSetGrid>(
          mesh.corners_num, "staged subdivision face sets");
      staged.sculpt_face_set_grids_num = mesh.corners_num;
      staged.sculpt_face_set_level = target;
      for (int corner = 0; corner < mesh.corners_num; ++corner) {
        const MultiresFaceSetGrid &source = mmd.sculpt_face_set_grids[corner];
        MultiresFaceSetGrid &destination = staged.sculpt_face_set_grids[corner];
        destination.level = target;
        destination.uniform_id = source.uniform_id;
        destination.storage_version = source.storage_version;
        if (!source.ids) {
          continue;
        }
        destination.totid = new_side * new_side;
        destination.ids = MEM_new_array_uninitialized<int>(
            destination.totid, "staged dense subdivision face sets");
        for (int y = 0; y < new_side; ++y) {
          for (int x = 0; x < new_side; ++x) {
            destination.ids[y * new_side + x] = source.ids[coordinate[y] * old_side + coordinate[x]];
          }
        }
      }
      return true;
    }
    if (mmd.sculpt_face_set_grids_num != 0 || mmd.sculpt_face_set_level != 0) {
      return false;
    }
    if (mmd.totlvl > 0 && coarse_attribute) {
      return bke::multires_layers::faceset_ensure_from_mesh(staged, mesh, target);
    }
    return true;
  }
  void publish(MultiresModifierData &mmd, Mesh &mesh, const int /*target*/)
  {
    if (staged.sculpt_face_set_grids) {
      mesh.runtime->multires_master_writes.before_face_set_write();
      std::swap(mmd.sculpt_face_set_grids, staged.sculpt_face_set_grids);
      std::swap(mmd.sculpt_face_set_grids_num, staged.sculpt_face_set_grids_num);
      std::swap(mmd.sculpt_face_set_level, staged.sculpt_face_set_level);
    }
  }
};

/* L0 Sculpt Layers need only the directory of implicit-zero HR grids.
 * Keep node identity and base deltas intact; allocate directories before
 * geometry publication, release scratch automatically on refusal. */
struct MultiresL0SubdivisionLayers {
  std::vector<std::pair<MultiresSculptLayer *, MDisps *>> directories;
  int level = 0;
  int corners = 0;

  ~MultiresL0SubdivisionLayers()
  {
    for (auto &entry : directories) {
      MEM_SAFE_DELETE(entry.second);
    }
  }

  bool prepare(MultiresModifierData &mmd, const Mesh &mesh, const int target)
  {
    if (mmd.totlvl != 0 || target < 1 || target > 13 || mesh.corners_num <= 0) {
      return false;
    }
    for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
      if (layer.disps || layer.grids_num != 0 || layer.level != 0 ||
          !std::isfinite(layer.strength)) {
        return false;
      }
    }
    /* Cage counts are validated/remapped at the final L0 metadata boundary. */
    level = target;
    corners = mesh.corners_num;
    const int side = bke::subdiv::grid_size_from_level(level);
    directories.reserve(mmd.sculpt_layers.count());
    for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
      MDisps *grids = MEM_new_array_zeroed<MDisps>(corners, "staged L0 layer grid directory");
      directories.emplace_back(&layer, grids);
      for (int corner = 0; corner < corners; ++corner) {
        grids[corner].level = level;
        grids[corner].totdisp = side * side;
      }
    }
    return true;
  }

  void publish()
  {
    for (auto &[layer, grids] : directories) {
      BLI_assert(!layer->disps && layer->grids_num == 0 && layer->level == 0);
      bke::multires_layers::weight_hot_delta_cache_invalidate(layer);
      std::swap(layer->disps, grids);
      layer->grids_num = corners;
      layer->level = level;
    }
  }
};

/* Admission is intentionally a lower bound, not a promise of peak memory.
 * A detached dense base output must coexist with the old master. CCG sample
 * indices and foreach topology counters are signed int in the current API. */
static const char *multires_subdivide_admission_v01(const Mesh &mesh,
                                                   const MultiresModifierData &mmd,
                                                   const int target,
                                                   const MultiresSubdivideModeType mode)
{
  if (target < 1 || target > 13 || mmd.totlvl < 0 || mmd.totlvl >= target ||
      mesh.corners_num <= 0 ||
      mesh.verts_num < 0 || mesh.edges_num < 0) {
    return "Invalid Multires subdivision dimensions";
  }
  const uint64_t side = bke::subdiv::grid_size_from_level(target);
  const uint64_t corners = uint64_t(mesh.corners_num);
  const uint64_t samples = corners * side * side;
  const uint64_t int_limit = uint64_t(std::numeric_limits<int>::max());
  if (samples > int_limit) {
    return "Subdivision exceeds the current signed CCG sample index range";
  }
  /* At reshape level L, each base corner accounts for 4^(L-1) quads.
   * foreach_subdiv_geometry stores their four loops in an int. For direct
   * L0 initialization no intermediate above L1 is needed. For a direct
   * L0 jump in Linear/Simple the temporary positive reshape is L1. */
  const int reshape_level = std::max(1, int(mmd.totlvl));
  const uint64_t segments = uint64_t(1) << reshape_level;
  const uint64_t reshape_loops = corners * segments * segments;
  const uint64_t edge_vertices = uint64_t(mesh.edges_num) * (segments - 1);
  if (reshape_loops > int_limit ||
      uint64_t(mesh.verts_num) + edge_vertices > int_limit) {
    return "Subdivision exceeds signed intermediate topology index range";
  }
  /* Match subdiv_foreach_ctx_count's integer topology formulas, including
   * loose-edge boundary vertices and non-quad Ptex faces. */
  uint64_t reshape_vertices = uint64_t(mesh.verts_num) + edge_vertices;
  uint64_t reshape_edges = uint64_t(mesh.edges_num) * segments;
  if (reshape_edges > int_limit) {
    return "Subdivision exceeds signed intermediate edge index range";
  }
  const uint64_t p = segments / 2;
  const uint64_t inner = p >= 2 ? (p - 2) * p + (p - 1) * (p - 1) : 0;
  for (const int face : mesh.faces().index_range()) {
    const uint64_t n = mesh.faces()[face].size();
    if (n == 4) {
      reshape_vertices += (segments - 1) * (segments - 1);
      reshape_edges += 2 * (segments - 2) * (segments - 1) + 4 * (segments - 1);
    }
    else {
      reshape_vertices += 1 + n * (p - 1) * p;
      reshape_edges += n * (inner + (p - 1) + (segments - 1) + (p >= 2 ? 1 : 0));
    }
    if (reshape_vertices > int_limit || reshape_edges > int_limit) {
      return "Subdivision exceeds signed intermediate vertex or edge index range";
    }
  }
  /* A full base Catmull-Clark surface holds a dense target displacement
   * and a dense tangent-detail scratch array at the same time. Mask scratch
   * exists only if a mask master participates. L0 initialization is special. */
  const uint64_t base_output_bytes = samples * sizeof(float[3]);
  uint64_t minimum_bytes = base_output_bytes;
  if (mmd.totlvl > 0) {
    if (mode == MultiresSubdivideModeType::CatmullClark) {
      minimum_bytes += base_output_bytes;
    }
    if (CustomData_has_layer(&mesh.corner_data, CD_GRID_PAINT_MASK)) {
      minimum_bytes += samples * sizeof(float);
    }
  }
  uint64_t available_commit = 0;
  const bool commit_known = BLI_system_memory_commit_available_bytes(&available_commit);
  uint64_t budget = 0;
  bool budget_known = false;
  if (const char *setting = BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_MEMORY_BUDGET_MB")) {
    if (*setting >= '0' && *setting <= '9') {
      char *end = nullptr;
      errno = 0;
      const unsigned long long mb = std::strtoull(setting, &end, 10);
      if (errno == 0 && end != setting && *end == '\0' &&
          mb <= std::numeric_limits<uint64_t>::max() / (1024 * 1024)) {
        budget = uint64_t(mb) * 1024 * 1024;
        budget_known = true;
      }
    }
  }
  const bool refuse_commit = commit_known && minimum_bytes > available_commit;
  const bool refuse_budget = budget_known && minimum_bytes > budget;
  if (refuse_commit || refuse_budget || BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
    std::fprintf(stderr,
                 "[SUBDIVIDE_ADMISSION_V01] old=%d target=%d corners=%d samples=%llu "
                 "reshape_loops=%llu reshape_vertices=%llu reshape_edges=%llu "
                 "base_output_min_bytes=%llu known_min_bytes=%llu commit_known=%d "
                 "commit_available=%llu physical_available=%llu budget_known=%d budget=%llu "
                 "accepted=%d\n",
                 int(mmd.totlvl), target, mesh.corners_num,
                 static_cast<unsigned long long>(samples),
                 static_cast<unsigned long long>(reshape_loops),
                 static_cast<unsigned long long>(reshape_vertices),
                 static_cast<unsigned long long>(reshape_edges),
                 static_cast<unsigned long long>(base_output_bytes),
                 static_cast<unsigned long long>(minimum_bytes), int(commit_known),
                 static_cast<unsigned long long>(available_commit),
                 static_cast<unsigned long long>(BLI_system_memory_physical_available_bytes()),
                 int(budget_known), static_cast<unsigned long long>(budget),
                 int(!refuse_commit && !refuse_budget));
  }
  if (refuse_commit) {
    return "Insufficient current system commit headroom for required subdivision buffers";
  }
  if (refuse_budget) {
    return "Subdivision exceeds configured minimum allocation budget";
  }
  return nullptr;
}

void multiresModifier_subdivide_to_level(Object *object,
                                         MultiresModifierData *mmd,
                                         const int top_level,
                                         const MultiresSubdivideModeType mode)
{
  if (top_level <= mmd->totlvl || top_level > 13) {
    return;
  }
  Mesh *mesh = id_cast<Mesh *>(object->data);
  /* VERIFY02-C: observe the real subdivision entry, not only level sync.
   * Do not read or modify correction pages here. */
  const char *verify02_env = BLI_getenv("BLENDER_SUBCORR_VERIFY02_TRACE");
  const bool verify02_trace = verify02_env && verify02_env[0] == '1' &&
                              verify02_env[1] == '\0';
  const int verify02_before_level = mmd->totlvl;
  const bool verify02_compensated = bke::multires_layers::correction_stage_present(*mmd);
  if (verify02_trace) {
    std::printf("[SUBCORR_VERIFY02_ENTRY] old_level=%d requested_level=%d corners=%d "
                "layers=%lld compensated=%d\n",
                verify02_before_level,
                top_level,
                mesh->corners_num,
                static_cast<long long>(BLI_listbase_count(&mmd->sculpt_layers)),
                int(verify02_compensated));
  }
  MultiresSubdivisionPhaseTimer all_timer("subdivide_total", "all", top_level, mesh->corners_num);
  if (const char *reason = multires_subdivide_admission_v01(*mesh, *mmd, top_level, mode)) {
    BKE_modifier_set_error(object, &mmd->modifier, "%s", reason);
    return;
  }

  /* SUB-CORR01-B/C: read-only admission for compensated subdivision.
   * All checks precede the Sculpt flush, topology remap and master writes.
   * This does not enable correction-aware rebase: ordinary subdivision stays
   * on its existing path and compensated input remains fail-closed. */
  if (bke::multires_layers::correction_stage_present(*mmd)) {
    const auto inventory = bke::multires_layers::inspect_storage(*mmd, *mesh, true);
    if (verify02_trace) {
      std::printf("[SUBCORR_VERIFY02_STORAGE] inventory_rejected=%d binding_matched=%d "
                  "source_ownership_valid=%d\n",
                  int(inventory.rejected),
                  int(inventory.binding == bke::multires_owner::Binding::Matched),
                  int(bke::multires_layers::separate_source_ownership_valid(*mesh, *mmd)));
    }
    if (inventory.rejected ||
        inventory.binding != bke::multires_owner::Binding::Matched)
    {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: invalid compensated storage or persistent identity");
      return;
    }
    if (!bke::multires_layers::separate_source_ownership_valid(*mesh, *mmd)) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: compensated storage ownership or alias violation");
      return;
    }
    int verify02_layer_index = 0;
    for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
      const bool axis_valid = bke::multires_layers::axis_stage_valid(layer);
      const bool low_valid = bke::multires_layers::residual_stage_valid(layer);
      if (verify02_trace) {
        std::printf("[SUBCORR_VERIFY02_LAYER] index=%d axis_valid=%d low_valid=%d\n",
                    verify02_layer_index, int(axis_valid), int(low_valid));
      }
      ++verify02_layer_index;
      if (!axis_valid || !low_valid)
      {
        BKE_modifier_set_error(object, &mmd->modifier,
                               "Cannot subdivide: invalid Axis or Low correction storage");
        return;
      }
    }
    /* SUB-CORR01-D1: construct and discard a detached, read-only mesh candidate.
     * BKE_mesh_copy_for_eval may retain shared/COW CustomData pages: never
     * write to this candidate or treat it as an independently owned master.
     * The modifier's correction lanes are deliberately not copied here.
     * D2 must explicitly deep-copy those lanes before enabling rebase. */
    Mesh *candidate_mesh = BKE_mesh_copy_for_eval(*mesh);
    if (!candidate_mesh) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: failed to prepare detached correction candidate");
      return;
    }
    BLI_SCOPED_DEFER([&]() { BKE_id_free(nullptr, candidate_mesh); });
    /* SUB-CORR01-D2a: deep, independently owned snapshots of correction
     * payloads. These snapshots are not yet a writable modifier candidate.
     * Keep all live pointers untouched; RAII releases snapshots on refusal. */
    struct CorrectionSnapshot {
      std::vector<std::byte> axis;
      std::vector<std::byte> low;
      /* Sparse layer High pages, including absent grids and their descriptors. */
      std::vector<std::vector<float>> high_pages;
      std::vector<int> high_counts;
      std::vector<int> high_levels;
    };
    std::vector<CorrectionSnapshot> correction_snapshots;
    try {
      correction_snapshots.reserve(mmd->sculpt_layers.count());
      for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
        CorrectionSnapshot snapshot;
        if (layer.grids_num != mesh->corners_num || !layer.disps) {
          BKE_modifier_set_error(object, &mmd->modifier,
                                 "Cannot subdivide: invalid layer High grid directory");
          return;
        }
        snapshot.high_pages.reserve(layer.grids_num);
        snapshot.high_counts.reserve(layer.grids_num);
        snapshot.high_levels.reserve(layer.grids_num);
        for (int corner = 0; corner < layer.grids_num; ++corner) {
          const MDisps &grid = layer.disps[corner];
          if (grid.totdisp < 0 || grid.level < 0 || grid.level > 13 ||
              (grid.totdisp > 0 && !grid.disps))
          {
            BKE_modifier_set_error(object, &mmd->modifier,
                                   "Cannot subdivide: invalid layer High grid descriptor");
            return;
          }
          std::vector<float> page;
          if (grid.totdisp > 0) {
            const size_t count = size_t(grid.totdisp) * 3;
            page.resize(count);
            std::memcpy(page.data(), grid.disps, count * sizeof(float));
          }
          snapshot.high_counts.push_back(grid.totdisp);
          snapshot.high_levels.push_back(grid.level);
          snapshot.high_pages.push_back(std::move(page));
        }
        if (layer.axis_stage_num > 0) {
          if (!layer.axis_stage || !bke::multires_layers::axis_stage_valid(layer)) {
            BKE_modifier_set_error(object, &mmd->modifier,
                                   "Cannot subdivide: invalid Axis snapshot source");
            return;
          }
          const size_t bytes = size_t(layer.axis_stage_num) * sizeof(*layer.axis_stage);
          snapshot.axis.resize(bytes);
          std::memcpy(snapshot.axis.data(), layer.axis_stage, bytes);
        }
        if (layer.residual_stage_num > 0) {
          if (!layer.residual_stage || !bke::multires_layers::residual_stage_valid(layer)) {
            BKE_modifier_set_error(object, &mmd->modifier,
                                   "Cannot subdivide: invalid Low snapshot source");
            return;
          }
          const size_t bytes = size_t(layer.residual_stage_num) * sizeof(*layer.residual_stage);
          snapshot.low.resize(bytes);
          std::memcpy(snapshot.low.data(), layer.residual_stage, bytes);
        }
        correction_snapshots.push_back(std::move(snapshot));
      }
    }
    catch (const std::bad_alloc &) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: insufficient memory for correction snapshots");
      return;
    }
    /* SUB-CORR01-D2b: independently owned High displacement snapshot.
     * Do not install the snapshot in a candidate Mesh: CustomData and
     * modifier graph ownership must be transferred together in D2c. */
    struct HighSnapshot {
      int level = 0;
      int count = 0;
      std::vector<float> samples;
    };
    std::vector<HighSnapshot> high_snapshots;
    try {
      const MDisps *high = static_cast<const MDisps *>(
          CustomData_get_layer(&mesh->corner_data, CD_MDISPS));
      if (!high) {
        BKE_modifier_set_error(object, &mmd->modifier,
                               "Cannot subdivide: compensated High master is absent");
        return;
      }
      high_snapshots.reserve(mesh->corners_num);
      for (int corner = 0; corner < mesh->corners_num; ++corner) {
        const MDisps &grid = high[corner];
        if (grid.level < 1 || grid.level > 13 || grid.totdisp < 0 ||
            (grid.totdisp > 0 && !grid.disps))
        {
          BKE_modifier_set_error(object, &mmd->modifier,
                                 "Cannot subdivide: invalid High grid descriptor");
          return;
        }
        HighSnapshot snapshot;
        snapshot.level = grid.level;
        snapshot.count = grid.totdisp;
        if (grid.totdisp > 0) {
          const size_t sample_count = size_t(grid.totdisp) * 3;
          snapshot.samples.resize(sample_count);
          std::memcpy(snapshot.samples.data(), grid.disps, sample_count * sizeof(float));
        }
        high_snapshots.push_back(std::move(snapshot));
      }
    }
    catch (const std::bad_alloc &) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: insufficient memory for High snapshot");
      return;
    }
    /* SUB-CORR01-D2c1: snapshot the persistent corner identity directory.
     * This is an independently owned, read-only transaction witness, not a
     * substitute for a detached modifier with its own owned grid pages. */
    std::vector<int> corner_identity_snapshot;
    try {
      if (!mmd->sculpt_corner_ids || mmd->sculpt_corner_ids_num != mesh->corners_num) {
        BKE_modifier_set_error(object, &mmd->modifier,
                               "Cannot subdivide: invalid persistent corner identity directory");
        return;
      }
      corner_identity_snapshot.assign(mmd->sculpt_corner_ids,
                                      mmd->sculpt_corner_ids + mmd->sculpt_corner_ids_num);
    }
    catch (const std::bad_alloc &) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: insufficient memory for corner identity snapshot");
      return;
    }
    /* Every writable snapshot allocation must be disjoint from its source.
     * Do not compare only descriptor addresses: the backing payload matters. */
    bool detached_payloads_valid = corner_identity_snapshot.data() != mmd->sculpt_corner_ids;
    const MDisps *source_high = static_cast<const MDisps *>(
        CustomData_get_layer(&mesh->corner_data, CD_MDISPS));
    for (int corner = 0; detached_payloads_valid && corner < mesh->corners_num; ++corner) {
      const HighSnapshot &snapshot = high_snapshots[corner];
      const MDisps &source = source_high[corner];
      detached_payloads_valid = snapshot.count == source.totdisp &&
                                snapshot.level == source.level &&
                                (snapshot.samples.empty() ||
                                 static_cast<const void *>(snapshot.samples.data()) !=
                                     static_cast<const void *>(source.disps));
    }
    int layer_index = 0;
    for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
      const CorrectionSnapshot &snapshot = correction_snapshots[layer_index++];
      for (int corner = 0; detached_payloads_valid && corner < layer.grids_num; ++corner) {
        const MDisps &source = layer.disps[corner];
        const std::vector<float> &page = snapshot.high_pages[corner];
        detached_payloads_valid = snapshot.high_counts[corner] == source.totdisp &&
                                  snapshot.high_levels[corner] == source.level &&
                                  (page.empty() ||
                                   static_cast<const void *>(page.data()) !=
                                       static_cast<const void *>(source.disps));
      }
      detached_payloads_valid &= snapshot.axis.empty() ||
                                 static_cast<const void *>(snapshot.axis.data()) !=
                                     static_cast<const void *>(layer.axis_stage);
      detached_payloads_valid &= snapshot.low.empty() ||
                                 static_cast<const void *>(snapshot.low.data()) !=
                                     static_cast<const void *>(layer.residual_stage);
    }
    if (!detached_payloads_valid ||
        !std::equal(corner_identity_snapshot.begin(),
                    corner_identity_snapshot.end(),
                    mmd->sculpt_corner_ids))
    {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: correction snapshot ownership or identity mismatch");
      return;
    }
    /* SUB-CORR01-D3a: immutable staging receipt. Every buffer remains owned
     * by its vector; no live DNA pointers are rebound and rollback is simply
     * destruction of this scope. This is not yet a writable native modifier. */
    size_t staged_high_samples = 0;
    size_t staged_correction_bytes = 0;
    for (const HighSnapshot &grid : high_snapshots) {
      staged_high_samples += grid.samples.size();
    }
    for (const CorrectionSnapshot &layer : correction_snapshots) {
      staged_correction_bytes += layer.axis.size() + layer.low.size();
      for (const std::vector<float> &page : layer.high_pages) {
        staged_high_samples += page.size();
      }
    }
    const bool stage_receipt_valid =
        correction_snapshots.size() == size_t(mmd->sculpt_layers.count()) &&
        high_snapshots.size() == size_t(mesh->corners_num) &&
        corner_identity_snapshot.size() == size_t(mesh->corners_num) &&
        staged_high_samples > 0;
    if (verify02_trace) {
      std::printf("[SUBCORR_VERIFY02_STAGE] high_samples=%zu correction_bytes=%zu "
                  "high_grids=%zu layer_snapshots=%zu receipt_valid=%d\n",
                  staged_high_samples,
                  staged_correction_bytes,
                  high_snapshots.size(),
                  correction_snapshots.size(),
                  int(stage_receipt_valid));
    }
    if (!stage_receipt_valid) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: incomplete detached correction staging receipt");
      return;
    }
    /* SUB-CORR01-D3b: non-owning ledger of the independently allocated
     * snapshot buffers. The vectors remain the sole owners: never free these
     * addresses through a second allocator or hand them to DNA structures.
     * A duplicate address or overlap with a source payload is a hard refusal. */
    std::vector<const void *> staged_page_addresses;
    try {
      staged_page_addresses.reserve(size_t(mesh->corners_num) +
                                    size_t(mmd->sculpt_layers.count()) * 2 +
                                    size_t(mesh->corners_num) *
                                        size_t(mmd->sculpt_layers.count()) + 1);
      const auto record_page = [&](const void *ptr) {
        if (!ptr) {
          return true;
        }
        if (std::find(staged_page_addresses.begin(), staged_page_addresses.end(), ptr) !=
            staged_page_addresses.end())
        {
          return false;
        }
        staged_page_addresses.push_back(ptr);
        return true;
      };
      bool ledger_valid = record_page(corner_identity_snapshot.data());
      for (const HighSnapshot &grid : high_snapshots) {
        ledger_valid &= record_page(grid.samples.data());
      }
      for (const CorrectionSnapshot &layer : correction_snapshots) {
        ledger_valid &= record_page(layer.axis.data());
        ledger_valid &= record_page(layer.low.data());
        for (const std::vector<float> &page : layer.high_pages) {
          ledger_valid &= record_page(page.data());
        }
      }
      if (verify02_trace) {
        std::printf("[SUBCORR_VERIFY02_LEDGER] pages=%zu unique=%d\n",
                    staged_page_addresses.size(), int(ledger_valid));
      }
      if (!ledger_valid) {
        BKE_modifier_set_error(object, &mmd->modifier,
                               "Cannot subdivide: duplicate correction staging allocation");
        return;
      }
    }
    catch (const std::bad_alloc &) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: insufficient memory for correction ownership ledger");
      return;
    }
    /* SUB-CORR01-D3c1: detached transaction descriptor. This is intentionally
     * not a MultiresModifierData: its pointers are borrowed exclusively from
     * the staging vectors, so Blender DNA cannot accidentally destroy them.
     * A later materialization must allocate and transfer independent DNA
     * ownership before enabling writes or publication. */
    struct DetachedCorrectionCandidate {
      const Mesh *mesh = nullptr;
      const std::vector<HighSnapshot> *base_high = nullptr;
      const std::vector<CorrectionSnapshot> *layers = nullptr;
      const std::vector<int> *corner_ids = nullptr;
      size_t high_samples = 0;
      size_t correction_bytes = 0;
      bool complete(const int corners, const int layer_count) const
      {
        return mesh && base_high && layers && corner_ids &&
               mesh->corners_num == corners &&
               base_high->size() == size_t(corners) &&
               layers->size() == size_t(layer_count) &&
               corner_ids->size() == size_t(corners);
      }
    };
    const DetachedCorrectionCandidate detached_candidate{
        candidate_mesh,
        &high_snapshots,
        &correction_snapshots,
        &corner_identity_snapshot,
        staged_high_samples,
        staged_correction_bytes};
    if (!detached_candidate.complete(mesh->corners_num, mmd->sculpt_layers.count())) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: incomplete detached correction candidate");
      return;
    }
    /* SUB-CORR01-D3c2: prepare a pointer-free native modifier header.
     * Never shallow-copy the live modifier: its ListBase and correction
     * pointers would alias live ownership and make rollback unsafe.
     * Materialization of DNA-owned layers is deliberately not enabled. */
    MultiresModifierData detached_modifier{};
    detached_modifier.totlvl = mmd->totlvl;
    detached_modifier.lvl = mmd->lvl;
    detached_modifier.sculptlvl = mmd->sculptlvl;
    detached_modifier.renderlvl = mmd->renderlvl;
    /* Keep scalar evaluation settings identical without borrowing any DNA
     * owning pointer. Procedural stages are not supported by LOW03. */
    detached_modifier.flags = mmd->flags;
    detached_modifier.quality = mmd->quality;
    detached_modifier.uv_smooth = mmd->uv_smooth;
    detached_modifier.boundary_smooth = mmd->boundary_smooth;
    detached_modifier.modifier.persistent_uid = mmd->modifier.persistent_uid;
    if (detached_modifier.totlvl != mmd->totlvl ||
        detached_modifier.sculpt_corner_ids != nullptr ||
        detached_modifier.sculpt_corner_ids_num != 0 ||
        !detached_modifier.sculpt_layers.is_empty())
    {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: invalid detached modifier header");
      return;
    }
    /* SUB-CORR01-D3c3: use the existing native deep-copy implementation
     * rather than installing vector-backed pointers into DNA. clear() owns
     * and destroys every copied layer, binding, color and Face Set payload.
     * This modifier is never published and cannot modify the live owner. */
    bke::multires_layers::copy(detached_modifier, *mmd);
    BLI_SCOPED_DEFER([&]() { bke::multires_layers::clear(detached_modifier); });
    bool copied_layers_valid =
        detached_modifier.sculpt_layers.count() == mmd->sculpt_layers.count() &&
        detached_modifier.sculpt_corner_ids_num == mmd->sculpt_corner_ids_num &&
        detached_modifier.sculpt_corner_ids != mmd->sculpt_corner_ids &&
        detached_modifier.sculpt_corner_ids != nullptr &&
        std::equal(corner_identity_snapshot.begin(),
                   corner_identity_snapshot.end(),
                   detached_modifier.sculpt_corner_ids);
    auto *source_layer = static_cast<const MultiresSculptLayer *>(mmd->sculpt_layers.first);
    auto *copied_layer = static_cast<const MultiresSculptLayer *>(
        detached_modifier.sculpt_layers.first);
    while (copied_layers_valid && source_layer && copied_layer) {
      copied_layers_valid =
          source_layer != copied_layer &&
          source_layer->disps != copied_layer->disps &&
          (!source_layer->axis_stage ||
           source_layer->axis_stage != copied_layer->axis_stage) &&
          (!source_layer->residual_stage ||
           source_layer->residual_stage != copied_layer->residual_stage) &&
          bke::multires_layers::axis_stage_valid(*copied_layer) &&
          bke::multires_layers::residual_stage_valid(*copied_layer);
      /* SUB-CORR02-A0: enforce complete descriptors before dereferencing
       * copied grids or correction pages. A deep copy with missing storage
       * must fail closed instead of crashing during verification. */
      copied_layers_valid &= copied_layer->grids_num == source_layer->grids_num &&
                             (source_layer->grids_num == 0 ||
                              (source_layer->disps && copied_layer->disps)) &&
                             copied_layer->axis_stage_num == source_layer->axis_stage_num &&
                             copied_layer->residual_stage_num == source_layer->residual_stage_num &&
                             (!source_layer->axis_stage ||
                              copied_layer->axis_stage != nullptr) &&
                             (!source_layer->residual_stage ||
                              copied_layer->residual_stage != nullptr) &&
                             (!source_layer->base_deltas ||
                              (copied_layer->base_deltas &&
                               source_layer->base_deltas != copied_layer->base_deltas));
      for (int corner = 0; copied_layers_valid && corner < source_layer->grids_num; ++corner) {
        const MDisps &source_grid = source_layer->disps[corner];
        const MDisps &copy_grid = copied_layer->disps[corner];
        copied_layers_valid &= source_grid.totdisp == copy_grid.totdisp &&
                               source_grid.level == copy_grid.level &&
                               (!source_grid.disps || (copy_grid.disps &&
                                source_grid.disps != copy_grid.disps)) &&
                               (!source_grid.hidden || (copy_grid.hidden &&
                                source_grid.hidden != copy_grid.hidden));
      }
      /* SUB-CORR01-D4: independently allocated pages must also preserve the
       * source bytes. Pointer inequality alone does not establish a correct
       * detached transaction candidate. */
      if (copied_layers_valid && source_layer->axis_stage_num > 0) {
        copied_layers_valid = copied_layer->axis_stage_num == source_layer->axis_stage_num &&
                              copied_layer->axis_stage != nullptr &&
                              std::memcmp(source_layer->axis_stage,
                                          copied_layer->axis_stage,
                                          size_t(source_layer->axis_stage_num) *
                                              sizeof(*source_layer->axis_stage)) == 0;
      }
      if (copied_layers_valid && source_layer->residual_stage_num > 0) {
        copied_layers_valid =
            copied_layer->residual_stage_num == source_layer->residual_stage_num &&
            copied_layer->residual_stage != nullptr &&
            std::memcmp(source_layer->residual_stage,
                        copied_layer->residual_stage,
                        size_t(source_layer->residual_stage_num) *
                            sizeof(*source_layer->residual_stage)) == 0;
      }
      for (int corner = 0; copied_layers_valid && corner < source_layer->grids_num; ++corner) {
        const MDisps &source_grid = source_layer->disps[corner];
        const MDisps &copy_grid = copied_layer->disps[corner];
        if (source_grid.totdisp > 0) {
          copied_layers_valid = source_grid.disps != nullptr && copy_grid.disps != nullptr &&
                                std::memcmp(source_grid.disps,
                                            copy_grid.disps,
                                            size_t(source_grid.totdisp) *
                                                sizeof(*source_grid.disps)) == 0;
        }
      }
      source_layer = source_layer->next;
      copied_layer = copied_layer->next;
    }
    if (verify02_trace) {
      std::printf("[SUBCORR_VERIFY02_COPY] source_layers=%d detached_layers=%d "
                  "ownership_valid=%d traversal_complete=%d\n",
                  mmd->sculpt_layers.count(),
                  detached_modifier.sculpt_layers.count(),
                  int(copied_layers_valid),
                  int(!source_layer && !copied_layer));
    }
    if (!copied_layers_valid || source_layer || copied_layer) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: detached native layer ownership invalid");
      return;
    }
    /* A read-only second census ensures that staging did not silently
     * relax the source identity/ownership contract. */
    const auto post_inventory = bke::multires_layers::inspect_storage(*mmd, *mesh, true);
    if (post_inventory.rejected ||
        post_inventory.binding != bke::multires_owner::Binding::Matched ||
        !bke::multires_layers::separate_source_ownership_valid(*mesh, *mmd))
    {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: correction source ownership changed during staging");
      return;
    }
    if (candidate_mesh->corners_num != mesh->corners_num ||
        !multires_subdivide_mask_storage_valid(*candidate_mesh))
    {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: detached correction candidate has invalid mesh storage");
      return;
    }
    /* SUB-CORR02-A2a: calculate the next High grid layout without allocating
     * or touching source pages. Grid side at multires level L is
     * 2^(L-1) + 1; reject unsupported or inconsistent descriptors before
     * attempting a correction-aware resample in A2b. */
    /* Validate before shifting. An invalid requested level must not reach
     * arithmetic that assumes a positive, bounded subdivision exponent. */
    const bool target_level_valid = top_level > verify02_before_level &&
                                    top_level >= 1 && top_level <= 13;
    if (!target_level_valid) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: invalid compensated target level");
      return;
    }
    const uint64_t target_side = (uint64_t(1) << (top_level - 1)) + 1;
    const uint64_t target_samples = target_side * target_side;
    bool high_layout_valid =
        target_samples <= uint64_t(std::numeric_limits<int>::max());
    uint64_t total_high_samples = 0;
    for (const HighSnapshot &witness : high_snapshots) {
      if (!high_layout_valid) {
        break;
      }
      /* Validate the level before shifting: malformed descriptors must not
       * trigger a negative or oversized shift during preflight. */
      if (witness.level < 1 || witness.level > verify02_before_level ||
          witness.level > 13)
      {
        high_layout_valid = false;
        break;
      }
      const uint64_t source_side = (uint64_t(1) << (witness.level - 1)) + 1;
      const uint64_t source_samples = source_side * source_side;
      high_layout_valid = witness.count == int(source_samples) &&
                          witness.samples.size() == size_t(source_samples) * 3 &&
                          total_high_samples <=
                              std::numeric_limits<uint64_t>::max() - target_samples;
      if (high_layout_valid) {
        total_high_samples += target_samples;
      }
    }
    if (verify02_trace) {
      std::printf("[SUBCORR02_HIGH_LAYOUT] valid=%d target_level=%d side=%llu "
                  "samples_per_grid=%llu total_samples=%llu\n",
                  int(high_layout_valid),
                  top_level,
                  static_cast<unsigned long long>(target_side),
                  static_cast<unsigned long long>(target_samples),
                  static_cast<unsigned long long>(total_high_samples));
    }
    if (!high_layout_valid) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: invalid compensated High target layout");
      return;
    }
    /* SUB-CORR02 LOW03-C1/C2: opt-in exact-source-level compensated
     * reconstruction and disposable geometry transfer. Never bind correction
     * records to the target lattice or flatten them into authoritative High.
     * The old master and the private modifier remain immutable during reads. */
    if (multires_subdivide_flag_v01("BLENDER_SUBCORR_LOW03_SOURCE_PROBE")) {
      using namespace bke::subdiv;
      const int level = detached_modifier.totlvl;
      bool source_valid = level >= 2 && level <= 9 &&
                          !mmd->sculpt_displacement_enabled &&
                          !mmd->sculpt_shrinkwrap_enabled &&
                          candidate_mesh->corners_num > 0;
      const int side = source_valid ? grid_size_from_level(level) : 0;
      const int64_t count = int64_t(candidate_mesh->corners_num) * side * side;
      source_valid &= count > 0 && count <= 1048576;
      uint64_t expected_low = 0;
      for (const MultiresSculptLayer &entry : detached_modifier.sculpt_layers) {
        if (bke::multires_layers::is_effective(entry)) {
          expected_low += uint64_t(entry.residual_stage_num);
        }
      }
      uint64_t bound_low = 0;
      bool transfer_valid = false;
      const bool transfer = multires_subdivide_flag_v01(
          "BLENDER_SUBCORR_LOW03_TRANSFER_PROBE");
      try {
        /* Like the existing Separate corrected witness, the CCG takes
         * ownership of the fresh CPU evaluator. The CCG must retire before
         * the private modifier/mesh or any of their borrowed pages. */
        const auto reconstruct = [&]() -> std::unique_ptr<SubdivCCG> {
          Settings settings;
          BKE_multires_subdiv_settings_init(&settings, &detached_modifier);
          std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)> eval(
              new_from_mesh(&settings, candidate_mesh), bke::subdiv::free);
          if (!eval) return {};
          displacement_attach_from_multires(eval.get(), candidate_mesh, &detached_modifier);
          if (!eval->displacement_evaluator ||
              !displacement_bind_staged_corrections(*eval, *candidate_mesh, detached_modifier) ||
              !eval->rc2_force_scalar ||
              uint64_t(eval->rc2_bound_residuals.size()) != expected_low ||
              !eval_begin_from_mesh(eval.get(), candidate_mesh, SUBDIV_EVALUATOR_TYPE_CPU))
          {
            return {};
          }
          bound_low = uint64_t(eval->rc2_bound_residuals.size());
          const SubdivToCCGSettings ccg_settings{2 * side - 1, true, false};
          return BKE_subdiv_to_ccg(*eval.release(), ccg_settings, *candidate_mesh, nullptr, false);
        };
        const auto finite_surface = [&](const SubdivCCG &ccg) {
          if (ccg.level != level || ccg.grid_size != side ||
              ccg.grid_area != side * side ||
              ccg.grids_num != candidate_mesh->corners_num || ccg.positions.size() != count)
          {
            return false;
          }
          for (const float3 &p : ccg.positions) {
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
          }
          return true;
        };
        if (source_valid) {
          auto source_surface = reconstruct();
          auto replay = reconstruct();
          source_valid = source_surface && replay &&
                         finite_surface(*source_surface) && finite_surface(*replay);
          for (int64_t i = 0; source_valid && i < count; ++i) {
            const float3 &a = source_surface->positions[i];
            const float3 &b = replay->positions[i];
            source_valid = std::memcmp(&a, &b, sizeof(float3)) == 0;
          }
          replay.reset();
          if (source_valid && transfer &&
              mesh->corners_num <= int64_t(1048576) / int64_t(target_samples))
          {
            /* The native reshape and subdivision routes can make a rounded
             * geometry-only carrier. It is an experiment, not a Low solver,
             * not a layer delta, and must never be published or used as an
             * exact oracle for a different subdivision mode. */
            Mesh *carrier = BKE_mesh_copy_for_eval(*candidate_mesh);
            BLI_SCOPED_DEFER([&]() { if (carrier) BKE_id_free(nullptr, carrier); });
            if (carrier && multires_reshape_from_ccg_impl(level, carrier, source_surface.get(), true)) {
              source_surface.reset();
              Object carrier_object = dna::shallow_copy(*object);
              carrier_object.data = &carrier->id;
              Mesh *target = multires_subdivide_layer_surface(
                  &carrier_object, detached_modifier, nullptr, top_level, mode);
              BLI_SCOPED_DEFER([&]() { if (target) BKE_id_free(nullptr, target); });
              const auto *grids = target ? static_cast<const MDisps *>(
                  CustomData_get_layer(&target->corner_data, CD_MDISPS)) : nullptr;
              transfer_valid = target && target->corners_num == mesh->corners_num && grids &&
                               MEM_allocN_len(grids) >= size_t(mesh->corners_num) * sizeof(MDisps);
              for (int g = 0; transfer_valid && g < mesh->corners_num; ++g) {
                const MDisps &grid = grids[g];
                transfer_valid = grid.level == top_level && grid.totdisp == int(target_samples) &&
                                 grid.disps &&
                                 MEM_allocN_len(grid.disps) >= target_samples * sizeof(float[3]);
                for (int i = 0; transfer_valid && i < grid.totdisp; ++i) {
                  for (int axis = 0; axis < 3; ++axis) {
                    transfer_valid &= std::isfinite(grid.disps[i][axis]);
                  }
                }
              }
            }
          }
        }
      }
      catch (const std::bad_alloc &) {
        source_valid = false;
      }
      catch (const std::length_error &) {
        source_valid = false;
      }
      catch (const MultiresReshapeEvaluatorFailure &) {
        source_valid = false;
      }
      /* Compare both the original and the detached payloads against the
       * pre-probe snapshots after all readers have retired. The snapshots
       * cover High, Axis, Low and corner identity, not all companion data. */
      const auto matches_snapshot = [&](const Mesh &check_mesh,
                                        const MultiresModifierData &check_mmd) {
        if (check_mmd.totlvl != level ||
            check_mesh.corners_num != mesh->corners_num ||
            check_mmd.sculpt_layers.count() != int(correction_snapshots.size()) ||
            !check_mmd.sculpt_corner_ids ||
            check_mmd.sculpt_corner_ids_num != int(corner_identity_snapshot.size()) ||
            !std::equal(corner_identity_snapshot.begin(), corner_identity_snapshot.end(),
                        check_mmd.sculpt_corner_ids))
        {
          return false;
        }
        const auto *base = static_cast<const MDisps *>(
            CustomData_get_layer(&check_mesh.corner_data, CD_MDISPS));
        if (!base || MEM_allocN_len(base) < size_t(mesh->corners_num) * sizeof(MDisps)) {
          return false;
        }
        const auto bytes_match = [](const void *p, const size_t n, const auto &snapshot) {
          const size_t bytes = snapshot.size() * sizeof(snapshot[0]);
          return n == bytes && (bytes == 0 ||
                               (p && MEM_allocN_len(p) >= bytes &&
                                std::memcmp(p, snapshot.data(), bytes) == 0));
        };
        for (int g = 0; g < mesh->corners_num; ++g) {
          const auto &saved = high_snapshots[g];
          const auto &grid = base[g];
          if (grid.level != saved.level || grid.totdisp != saved.count ||
              !bytes_match(grid.disps, size_t(grid.totdisp) * sizeof(float[3]), saved.samples))
          {
            return false;
          }
        }
        int index = 0;
        for (const MultiresSculptLayer &entry : check_mmd.sculpt_layers) {
          const auto &saved = correction_snapshots[index++];
          if (entry.grids_num != mesh->corners_num || !entry.disps ||
              MEM_allocN_len(entry.disps) < size_t(entry.grids_num) * sizeof(MDisps) ||
              !bytes_match(entry.axis_stage, size_t(entry.axis_stage_num) * sizeof(*entry.axis_stage),
                           saved.axis) ||
              !bytes_match(entry.residual_stage,
                           size_t(entry.residual_stage_num) * sizeof(*entry.residual_stage), saved.low))
          {
            return false;
          }
          for (int g = 0; g < entry.grids_num; ++g) {
            const MDisps &grid = entry.disps[g];
            if (grid.level != saved.high_levels[g] || grid.totdisp != saved.high_counts[g] ||
                !bytes_match(grid.disps, size_t(grid.totdisp) * sizeof(float[3]), saved.high_pages[g]))
            {
              return false;
            }
          }
        }
        return true;
      };
      const bool snapshots_valid = matches_snapshot(*mesh, *mmd) &&
                                   matches_snapshot(*candidate_mesh, detached_modifier);
      source_valid &= snapshots_valid;
      if (verify02_trace) {
        std::printf("[SUBCORR02_LOW03_SOURCE] valid=%d level=%d samples=%lld "
                    "expected_low=%llu bound_low=%llu snapshots_valid=%d published=0\n",
                    int(source_valid), level, static_cast<long long>(count),
                    static_cast<unsigned long long>(expected_low),
                    static_cast<unsigned long long>(bound_low), int(snapshots_valid));
        std::printf("[SUBCORR02_LOW03_TRANSFER] requested=%d valid=%d target_level=%d "
                    "geometry_only=1 rebase=0 published=0\n",
                    int(transfer), int(transfer_valid), top_level);
      }
      if (!source_valid || (transfer && !transfer_valid)) {
        BKE_modifier_set_error(object, &mmd->modifier,
                               "Cannot subdivide: LOW03 detached source or transfer refused");
        return;
      }
    }
    /* SUB-CORR03-CARRY: independently owned target-lattice candidate.
     * This carries only coincident correction records, not a solver for
     * newly inserted samples. It MUST NOT publish, even if its finite set
     * of retained-sample witnesses passes. */
    if (multires_subdivide_flag_v01("BLENDER_SUBCORR_RETAINED_CANDIDATE_PROBE")) {
      using namespace bke::subdiv;
      const int old_level = detached_modifier.totlvl;
      const int layer_count = detached_modifier.sculpt_layers.count();
      bool valid = mode == MultiresSubdivideModeType::CatmullClark &&
                   multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_PRESERVE_RETAINED") &&
                   old_level >= 2 && top_level <= 9 && layer_count > 0 && layer_count <= 16 &&
                   !mmd->sculpt_displacement_enabled && !mmd->sculpt_shrinkwrap_enabled &&
                   mesh->corners_num <= int64_t(1048576) / int64_t(target_samples);
      const char *phase = "admission";
      int64_t axis_carried = 0, low_carried = 0, samples_checked = 0;
      int states_checked = 0;
      double max_error = 0.0;
      try {
        if (valid) {
          phase = "target_base";
          Object scratch_object = dna::shallow_copy(*object);
          scratch_object.data = &candidate_mesh->id;
          Mesh *target_base = multires_subdivide_layer_surface(
              &scratch_object, detached_modifier, nullptr, top_level, mode);
          BLI_SCOPED_DEFER([&]() { if (target_base) BKE_id_free(nullptr, target_base); });
          const MDisps *base = target_base ? static_cast<const MDisps *>(
              CustomData_get_layer(&target_base->corner_data, CD_MDISPS)) : nullptr;
          valid = target_base && target_base->corners_num == mesh->corners_num && base &&
                  MEM_allocN_len(base) >= size_t(mesh->corners_num) * sizeof(MDisps);
          MultiresModifierData target{};
          target.totlvl = top_level;
          target.lvl = top_level;
          target.sculptlvl = top_level;
          target.renderlvl = top_level;
          target.flags = detached_modifier.flags;
          target.quality = detached_modifier.quality;
          target.uv_smooth = detached_modifier.uv_smooth;
          target.boundary_smooth = detached_modifier.boundary_smooth;
          target.modifier.persistent_uid = detached_modifier.modifier.persistent_uid;
          BLI_SCOPED_DEFER([&]() { bke::multires_layers::clear(target); });
          if (valid) {
            phase = "layer_copy";
            bke::multires_layers::copy(target, detached_modifier);
            target.sculpt_layer_recording = 0;
            valid = target.sculpt_layers.count() == layer_count &&
                    target.sculpt_corner_ids &&
                    target.sculpt_corner_ids_num == mesh->corners_num &&
                    target.sculpt_corner_ids != detached_modifier.sculpt_corner_ids &&
                    std::equal(corner_identity_snapshot.begin(), corner_identity_snapshot.end(),
                               target.sculpt_corner_ids);
          }
          if (valid) phase = "corner_identity";
          std::unordered_map<int, int> corner_by_id;
          for (int g = 0; valid && g < mesh->corners_num; ++g) {
            valid = corner_by_id.emplace(corner_identity_snapshot[g], g).second;
          }
          auto *old = static_cast<const MultiresSculptLayer *>(detached_modifier.sculpt_layers.first);
          auto *next = static_cast<MultiresSculptLayer *>(target.sculpt_layers.first);
          for (; valid && old && next; old = old->next, next = next->next) {
            phase = "layer_ownership";
            valid = old->level == old_level && next->level == old_level &&
                    old->sculpt_uid == next->sculpt_uid &&
                    next->grids_num == mesh->corners_num && next->disps &&
                    next->disps != old->disps &&
                    next->axis_stage_num == old->axis_stage_num &&
                    next->residual_stage_num == old->residual_stage_num &&
                    (!old->axis_stage_num || (next->axis_stage &&
                                             next->axis_stage != old->axis_stage)) &&
                    (!old->residual_stage_num || (next->residual_stage &&
                                                 next->residual_stage != old->residual_stage));
            if (!valid) break;
            phase = "layer_subdivision";
            Mesh *unit = multires_subdivide_layer_surface(
                &scratch_object, detached_modifier, old, top_level, mode, nullptr, {}, true);
            BLI_SCOPED_DEFER([&]() { if (unit) BKE_id_free(nullptr, unit); });
            MDisps *grids = unit ? static_cast<MDisps *>(CustomData_get_layer_for_write(
                &unit->corner_data, CD_MDISPS, unit->corners_num)) : nullptr;
            valid = unit && unit->corners_num == mesh->corners_num && grids &&
                    MEM_allocN_len(grids) >= size_t(mesh->corners_num) * sizeof(MDisps) &&
                    multires_stage_subdivided_layer(
                        *old, base, grids, mesh->corners_num, top_level, true) &&
                    multires_restore_retained_layer_deltas(
                        *old, grids, mesh->corners_num, top_level);
            if (!valid) break;
            /* Persistent identity is unchanged, only the sample address moves.
             * Validate the source and retained target High byte witnesses. */
            const auto carry = [&](const auto &source, auto &destination) {
              const auto found = corner_by_id.find(source.corner_id);
              int sample = -1;
              if (found == corner_by_id.end() ||
                  !bke::multires_corrections::hybrid::coincident_subdivide_sample(
                      old_level, top_level, source.sample, sample)) return false;
              const int g = found->second;
              if (!old->disps[g].disps || source.sample < 0 ||
                  source.sample >= old->disps[g].totdisp || sample < 0 ||
                  sample >= grids[g].totdisp || !grids[g].disps ||
                  std::memcmp(old->disps[g].disps[source.sample], source.high, sizeof(float[3])) ||
                  std::memcmp(grids[g].disps[sample], source.high, sizeof(float[3]))) return false;
              destination = source;
              destination.sample = sample;
              return true;
            };
            phase = "axis_carry";
            for (int i = 0; valid && i < old->axis_stage_num; ++i) {
              valid = carry(old->axis_stage[i], next->axis_stage[i]);
              axis_carried += int(valid);
            }
            if (valid) phase = "low_carry";
            for (int i = 0; valid && i < old->residual_stage_num; ++i) {
              valid = carry(old->residual_stage[i], next->residual_stage[i]);
              low_carried += int(valid);
            }
            if (!valid) break;
            /* Swap into the private modifier only. The disposable unit mesh
             * takes ownership of the old private grids and retires them. */
            phase = "private_layer_validation";
            multires_publish_subdivided_layer(*next, grids, top_level);
            valid = bke::multires_layers::axis_stage_valid(*next) &&
                    bke::multires_layers::residual_stage_valid(*next);
          }
          valid &= !old && !next;
          /* Independent native CCG evaluation of the original and carried
           * candidate, with immutable borrowed layer-control descriptors. */
          const int old_side = grid_size_from_level(old_level);
          const int new_side = grid_size_from_level(top_level);
          const int stride = (new_side - 1) / (old_side - 1);
          const auto reconstruct = [](const Mesh &surface, const MultiresModifierData &view,
                                      const int side) -> std::unique_ptr<SubdivCCG> {
            Settings settings;
            BKE_multires_subdiv_settings_init(&settings, &view);
            std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)> eval(
                new_from_mesh(&settings, &surface), bke::subdiv::free);
            if (!eval) return {};
            displacement_attach_from_multires(eval.get(), &surface, &view);
            if (!eval->displacement_evaluator ||
                (bke::multires_layers::correction_stage_present(view) &&
                 !displacement_bind_staged_corrections(*eval, surface, view)) ||
                !eval_begin_from_mesh(eval.get(), &surface, SUBDIV_EVALUATOR_TYPE_CPU)) return {};
            const SubdivToCCGSettings settings_ccg{2 * side - 1, true, false};
            return BKE_subdiv_to_ccg(*eval.release(), settings_ccg, surface, nullptr, false);
          };
          /* RECOVERY01 / SUB-CORR04-A: reuse the existing native LOW03
           * geometry-only carrier, independently per stack state. The
           * carrier is a rounded geometric reference, not a Low RHS or a
           * correction-aware subdivision oracle until qualified. */
          const bool target_reference_probe = multires_subdivide_flag_v01(
              "BLENDER_SUBCORR_TARGET_REFERENCE_PROBE");
          const auto compare_reference = [&](SubdivCCG &original,
                                             const SubdivCCG &carried,
                                             const MultiresModifierData &source_view,
                                             const MultiresModifierData &target_view,
                                             const int isolated,
                                             const float strength,
                                             const bool plain) {
            int64_t retained_count = 0, inserted_count = 0, boundary_count = 0;
            double roundtrip_error = 0.0, retained_error = 0.0, inserted_error = 0.0;
            double boundary_error = 0.0;
            bool roundtrip_valid = false, reference_valid = false;
            bool retained_match = false, inserted_match = false, boundary_match = false;
            const auto measure = [](const float3 &a, const float3 &b, double &maximum,
                                    bool &matched) {
              for (int c = 0; c < 3; ++c) {
                const double error = std::abs(double(a[c]) - double(b[c]));
                if (!std::isfinite(error)) return false;
                maximum = std::max(maximum, error);
                matched &= error <= 1.0e-6 * std::max(1.0, std::abs(double(a[c])));
              }
              return true;
            };
            Mesh *carrier = BKE_mesh_copy_for_eval(*candidate_mesh);
            BLI_SCOPED_DEFER([&]() { if (carrier) BKE_id_free(nullptr, carrier); });
            if (carrier && multires_reshape_from_ccg_impl(
                               old_level, carrier, &original, true)) {
              MultiresModifierData geometry = dna::shallow_copy(source_view);
              geometry.sculpt_layers = {};
              geometry.sculpt_layer_recording = 0;
              auto roundtrip = reconstruct(*carrier, geometry, old_side);
              roundtrip_valid = roundtrip && roundtrip->grid_size == old_side &&
                                roundtrip->positions.size() == original.positions.size();
              bool matched = true;
              for (int64_t i = 0; roundtrip_valid && i < original.positions.size(); ++i) {
                roundtrip_valid = measure(original.positions[i], roundtrip->positions[i],
                                          roundtrip_error, matched);
              }
              roundtrip_valid &= matched;
              roundtrip.reset();
              if (roundtrip_valid) {
                Object carrier_object = dna::shallow_copy(*object);
                carrier_object.data = &carrier->id;
                Mesh *reference_mesh = multires_subdivide_layer_surface(
                    &carrier_object, geometry, nullptr, top_level, mode);
                BLI_SCOPED_DEFER([&]() {
                  if (reference_mesh) BKE_id_free(nullptr, reference_mesh);
                });
                geometry.totlvl = top_level;
                geometry.lvl = top_level;
                geometry.sculptlvl = top_level;
                geometry.renderlvl = top_level;
                auto reference = reference_mesh ?
                    reconstruct(*reference_mesh, geometry, new_side) : nullptr;
                reference_valid = reference && reference->grid_size == new_side &&
                                  reference->positions.size() == carried.positions.size() &&
                                  reference->grids_num == mesh->corners_num;
                retained_match = inserted_match = boundary_match = true;
                for (int g = 0; reference_valid && g < mesh->corners_num; ++g) {
                  for (int y = 0; reference_valid && y < new_side; ++y) {
                    for (int x = 0; reference_valid && x < new_side; ++x) {
                      const int64_t slot = int64_t(g) * new_side * new_side +
                                           y * new_side + x;
                      const auto &p = reference->positions[slot];
                      const auto &q = carried.positions[slot];
                      if (x % stride == 0 && y % stride == 0) {
                        reference_valid = measure(p, q, retained_error, retained_match);
                        ++retained_count;
                      }
                      else {
                        reference_valid = measure(p, q, inserted_error, inserted_match);
                        ++inserted_count;
                      }
                      if (reference_valid &&
                          (x == 0 || y == 0 || x == new_side - 1 || y == new_side - 1)) {
                        reference_valid = measure(p, q, boundary_error, boundary_match);
                        ++boundary_count;
                      }
                    }
                  }
                }
                reference_valid &= retained_count == int64_t(mesh->corners_num)*old_side*old_side &&
                                   retained_count + inserted_count == carried.positions.size() &&
                                   boundary_count == int64_t(mesh->corners_num)*(4*new_side-4);
                /* SUB-CORR04-B1: opt-in singleton interior writer pilot.
                 * Reuse the native raw response and hybrid solver; the RHS
                 * comes from the rounded carrier's raw evaluation, not a
                 * subtraction of stitched float coordinates. A successful
                 * proposal only affects a private replay descriptor. */
                const bool singleton_probe = multires_subdivide_flag_v01("BLENDER_SUBCORR_LOCAL_LOW_PROBE");
                const bool coupled_probe = multires_subdivide_flag_v01("BLENDER_SUBCORR_COUPLED_LOW_PROBE");
                const bool external_probe = multires_subdivide_flag_v01("BLENDER_SUBCORR_EXTERNAL_SEAM_PROBE");
                if ((singleton_probe || coupled_probe || external_probe) &&
                    isolated >= 0 && strength == 1.0f && !plain) {
                  namespace response = bke::multires_corrections::symmetry;
                  namespace solve = bke::multires_corrections::separate;
                  int attempted = 0, solved = 0, replayed = 0, outside = 0, examined = 0;
                  int selected_grid = -1, selected_sample = -1;
                  double rhs_max = 0.0;
                  const auto run_local = [&]() {
                    if (!reference_valid) return;
                    auto *layer = static_cast<const MultiresSculptLayer *>(
                        target_view.sculpt_layers.first);
                    for (int i = 0; layer && i < isolated; ++i) layer = layer->next;
                    if (!layer || !bke::multires_layers::is_effective(*layer) ||
                        !layer->disps || !bke::multires_layers::residual_stage_valid(*layer) ||
                        !reference->subdiv || !carried.subdiv) return;
                    const auto faces = target_base->faces();
                    const Span<int> grid_faces = target_base->corner_to_face_map();
                    const int area = new_side * new_side;
                    const auto coord = [&](Subdiv &eval, int g, int i,
                                           int &ptex, float &u, float &v) {
                      if (!grid_faces.index_range().contains(g)) return false;
                      const int f = grid_faces[g];
                      const auto offsets = face_ptex_offset_get(&eval);
                      if (!faces.index_range().contains(f) || faces[f].size()!=4 ||
                          !faces[f].contains(g) || offsets.size()!=faces.size()+1 ||
                          offsets[f+1]-offsets[f]!=1) return false;
                      ptex = offsets[f];
                      const float inv = 1.0f / float(new_side-1);
                      rotate_grid_to_quad(g-faces[f].start(), (i%new_side)*inv,
                                          (i/new_side)*inv, &u, &v);
                      return true;
                    };
                    const auto raw = [](Subdiv &eval, int p, float u, float v,
                                        response::RawPoint &out) {
                      float3 limit, du, dv, displacement;
                      eval_limit_point_and_derivatives(&eval,p,u,v,limit,du,dv);
                      eval_displacement(&eval,p,u,v,du,dv,displacement);
                      const float3 final = eval_final_point(&eval,p,u,v);
                      out = {{limit.x,limit.y,limit.z},
                             {displacement.x,displacement.y,displacement.z},
                             {final.x,final.y,final.z}, {}};
                      return eval_bound_multires_residual_rc2(&eval,p,u,v,out.low);
                    };
                    /* Only probe singleton interior writers at a newly
                     * inserted sample. Full face enumeration checks that
                     * every other represented reader is outside its closure. */
                    for (int g=0; g<mesh->corners_num && !attempted; ++g) {
                      const MDisps &grid = layer->disps[g];
                      if (!grid.disps || grid.totdisp!=area || grid.level!=top_level) continue;
                      for (int y=1; y<new_side-1 && !attempted; ++y) {
                        for (int x=1; x<new_side-1 && !attempted; ++x) {
                          if (x%stride==0 && y%stride==0) continue;
                          const int i=y*new_side+x;
                          int p, rp;
                          float u,v,ru,rv;
                          if (!coord(*carried.subdiv,g,i,p,u,v) ||
                              !coord(*reference->subdiv,g,i,rp,ru,rv)) continue;
                          std::array<uint64_t,4> reads{};
                          int n=0;
                          const uint64_t slot=uint64_t(g)*area+i;
                          if (!displacement_raw_read_slots_rc2(*carried.subdiv,layer->disps,
                                                              p,u,v,reads,n) ||
                              n!=1 || reads[0]!=slot) continue;
                          response::RawPoint desired{}, baseline{};
                          response::D3 rhs{};
                          if (!raw(*reference->subdiv,rp,ru,rv,desired) ||
                              !raw(*carried.subdiv,p,u,v,baseline) ||
                              !solve::response_rhs(desired,baseline,rhs) ||
                              (rhs[0]==0.0 && rhs[1]==0.0 && rhs[2]==0.0)) continue;
                          if (++examined > 32) return;
                          int references=0;
                          bool closure=true;
                          for (int other : faces[grid_faces[g]]) {
                            for (int j=0; closure && j<area; ++j) {
                              int op; float ou,ov;
                              std::array<uint64_t,4> rr{};
                              int count=0;
                              closure=coord(*carried.subdiv,other,j,op,ou,ov) &&
                                  displacement_raw_read_slots_rc2(*carried.subdiv,layer->disps,
                                                                 op,ou,ov,rr,count) &&
                                  count>=0 && count<=4;
                              for (int k=0; closure && k<count; ++k)
                                references += rr[k]==slot;
                            }
                          }
                          if (!closure || references!=1) continue;
                          attempted=1;
                          selected_grid=g; selected_sample=i;
                          rhs_max=std::max({std::abs(rhs[0]),std::abs(rhs[1]),std::abs(rhs[2])});
                          std::vector<float> coefficients;
                          const bool proposed=bke::multires_corrections::hybrid::propose_native(
                              1,1,[&](size_t, response::D3 &r) {r=rhs; return true;},
                              [&](size_t,size_t,size_t axis,response::F3 &r) {
                                float3 col;
                                if (!displacement_raw_layer_response_stable01(
                                        *carried.subdiv,layer->disps,p,u,v,g,i,int(axis),col))
                                  return false;
                                r={col.x,col.y,col.z};
                                return true;
                              },coefficients);
                          if (!proposed || coefficients.size()!=3) return;
                          solved=1;
                          std::vector<MultiresLayerResidualStage> records;
                          for (int k=0;k<layer->residual_stage_num;++k)
                            records.push_back(layer->residual_stage[k]);
                          MultiresLayerResidualStage term{};
                          term.corner_id=target_view.sculpt_corner_ids[g];
                          term.sample=i;
                          std::copy_n(grid.disps[i],3,term.high);
                          std::copy_n(coefficients.data(),3,term.low);
                          records.push_back(term);
                          std::sort(records.begin(),records.end(),[](const auto &a,const auto &b) {
                            return a.corner_id!=b.corner_id ? a.corner_id<b.corner_id :
                                                            a.sample<b.sample;
                          });
                          MultiresModifierData trial=dna::shallow_copy(target_view);
                          trial.sculpt_layers={};
                          MultiresSculptLayer trial_layer=*layer;
                          trial_layer.next=trial_layer.prev=nullptr;
                          trial_layer.residual_stage=MEM_new_array<MultiresLayerResidualStage>(
                              records.size(),"SUBCORR04 private singleton Low");
                          if (!trial_layer.residual_stage) return;
                          BLI_SCOPED_DEFER([&]() { MEM_SAFE_DELETE(trial_layer.residual_stage); });
                          trial_layer.residual_stage_num=int(records.size());
                          std::copy(records.begin(),records.end(),trial_layer.residual_stage);
                          if (!bke::multires_layers::residual_stage_valid(trial_layer)) return;
                          BLI_addtail(&trial.sculpt_layers,&trial_layer);
                          auto replay=reconstruct(*target_base,trial,new_side);
                          if (!replay || !replay->subdiv ||
                              replay->positions.size()!=carried.positions.size()) return;
                          response::D3 actual{};
                          const float3 point=eval_final_point(replay->subdiv,p,u,v);
                          const response::F3 actual_final{point.x,point.y,point.z};
                          if (!eval_bound_multires_residual_rc2(replay->subdiv,p,u,v,actual) ||
                              !solve::response_matches(rhs,actual) ||
                              !response::exact(desired.final,actual_final)) return;
                          for (int64_t k=0;k<replay->positions.size();++k) {
                            if (k==int64_t(slot)) continue;
                            const float3 &a=carried.positions[k], &b=replay->positions[k];
                            outside += std::memcmp(&a,&b,sizeof(float3))!=0;
                          }
                          replayed=outside==0 &&
                              std::memcmp(&reference->positions[slot],&replay->positions[slot],
                                          sizeof(float3))==0;
                        }
                      }
                    }
                  };
                  if (singleton_probe) {
                    run_local();
                    std::printf("[SUBCORR04_LOCAL_LOW] isolated=%d attempted=%d solved=%d replay=%d "
                               "grid=%d sample=%d outside=%d examined=%d rhs_max=%.17g "
                              "rounded_carrier=1 published=0\n",isolated,attempted,solved,replayed,
                              selected_grid,selected_sample,outside,examined,rhs_max);
                  }
                  /* SUB-CORR04-B2: native two-writer internal patch seam.
                   * The outer PTEX boundary is deliberately out of scope.
                   * Discover the pair through the evaluator, not grid adjacency.
                   * Every represented raw reader on that face is enumerated
                   * before assembling the existing coupled solver. */
                  if (coupled_probe) {
                    int attempted_pair = 0, solved_pair = 0, replay_pair = 0;
                    int writers_count = 0, readers_count = 0, shared = 0;
                    int installed = 0, escaped = 0, scanned = 0;
                    double pair_rhs_max = 0.0;
                    const auto run_coupled = [&]() {
                      if (!reference_valid || !carried.subdiv || !reference->subdiv ||
                          !target_view.sculpt_corner_ids) return;
                      auto *layer = static_cast<const MultiresSculptLayer *>(
                          target_view.sculpt_layers.first);
                      for (int j = 0; layer && j < isolated; ++j) layer = layer->next;
                      if (!layer || !bke::multires_layers::is_effective(*layer) ||
                          !layer->disps || layer->grids_num != mesh->corners_num ||
                          !bke::multires_layers::residual_stage_valid(*layer)) return;
                      const auto faces = target_base->faces();
                      const Span<int> grid_faces = target_base->corner_to_face_map();
                      const int area = new_side * new_side;
                      const auto internal_inserted = [&](uint64_t slot) {
                        if (slot >= uint64_t(layer->grids_num) * area) return false;
                        const int i = int(slot % area), x = i % new_side, y = i / new_side;
                        return ((x == 0 && y > 0 && y < new_side - 1) ||
                                (y == 0 && x > 0 && x < new_side - 1)) &&
                               (x % stride != 0 || y % stride != 0);
                      };
                      const auto coord = [&](Subdiv &eval, int g, int i,
                                             int &p, float &u, float &v) {
                        if (!grid_faces.index_range().contains(g)) return false;
                        const int f = grid_faces[g];
                        const auto offsets = face_ptex_offset_get(&eval);
                        if (!faces.index_range().contains(f) || faces[f].size() != 4 ||
                            !faces[f].contains(g) || offsets.size() != faces.size() + 1 ||
                            offsets[f+1] - offsets[f] != 1) return false;
                        p = offsets[f];
                        const float inv = 1.0f / float(new_side - 1);
                        rotate_grid_to_quad(g-faces[f].start(), (i%new_side)*inv,
                                            (i/new_side)*inv, &u, &v);
                        return true;
                      };
                      const auto raw = [](Subdiv &eval, int p, float u, float v,
                                          response::RawPoint &out) {
                        float3 limit, du, dv, displacement;
                        eval_limit_point_and_derivatives(&eval,p,u,v,limit,du,dv);
                        eval_displacement(&eval,p,u,v,du,dv,displacement);
                        const float3 final = eval_final_point(&eval,p,u,v);
                        out = {{limit.x,limit.y,limit.z},
                               {displacement.x,displacement.y,displacement.z},
                               {final.x,final.y,final.z}, {}};
                        return eval_bound_multires_residual_rc2(&eval,p,u,v,out.low);
                      };
                      struct Reader {
                        uint64_t slot;
                        int p;
                        float u, v;
                        unsigned mask;
                        response::D3 rhs;
                        response::F3 final;
                      };
                      for (int g = 0; g < layer->grids_num && !attempted_pair; ++g) {
                        for (int i = 0; i < area && !attempted_pair; ++i) {
                          const uint64_t slot = uint64_t(g) * area + i;
                          if (!internal_inserted(slot)) continue;
                          int p, rp; float u,v,ru,rv;
                          std::array<uint64_t,4> reads{};
                          int n = 0;
                          if (!coord(*carried.subdiv,g,i,p,u,v) ||
                              !coord(*reference->subdiv,g,i,rp,ru,rv) ||
                              !displacement_raw_read_slots_rc2(*carried.subdiv,layer->disps,
                                                               p,u,v,reads,n) ||
                              n != 2 || reads[0] == reads[1] ||
                              !internal_inserted(reads[0]) || !internal_inserted(reads[1]) ||
                              (reads[0] != slot && reads[1] != slot)) continue;
                          std::array<uint64_t,2> writers{reads[0],reads[1]};
                          std::sort(writers.begin(), writers.end());
                          if (slot != writers[0]) continue; /* one scan per pair */
                          bool eligible = true;
                          for (uint64_t w : writers) {
                            const int wg = int(w / area), wi = int(w % area);
                            const MDisps &grid = layer->disps[wg];
                            eligible &= grid_faces[wg] == grid_faces[g] && grid.disps &&
                                        grid.totdisp == area && grid.level == top_level &&
                                        target_view.sculpt_corner_ids[wg] > 0;
                            for (int k = 0; eligible && k < layer->residual_stage_num; ++k)
                              eligible &= layer->residual_stage[k].corner_id !=
                                              target_view.sculpt_corner_ids[wg] ||
                                          layer->residual_stage[k].sample != wi;
                          }
                          response::RawPoint desired{}, baseline{};
                          response::D3 first_rhs{};
                          if (!eligible || !raw(*reference->subdiv,rp,ru,rv,desired) ||
                              !raw(*carried.subdiv,p,u,v,baseline) ||
                              !solve::response_rhs(desired,baseline,first_rhs) ||
                              (first_rhs[0]==0.0 && first_rhs[1]==0.0 && first_rhs[2]==0.0))
                            continue;
                          if (scanned == 32) return;
                          ++scanned;
                          std::vector<Reader> rows;
                          unsigned visited = 0;
                          int shared_rows = 0;
                          double max_rhs = 0.0;
                          bool closed = true;
                          for (int og : faces[grid_faces[g]]) {
                            for (int j = 0; closed && j < area; ++j) {
                              int op; float ou,ov; int count = 0;
                              std::array<uint64_t,4> rr{};
                              closed = coord(*carried.subdiv,og,j,op,ou,ov) &&
                                  displacement_raw_read_slots_rc2(*carried.subdiv,layer->disps,
                                                                  op,ou,ov,rr,count) &&
                                  count >= 0 && count <= 4;
                              if (!closed) break;
                              unsigned mask = 0;
                              for (int k = 0; k < count; ++k) {
                                for (int w = 0; w < 2; ++w) {
                                  if (rr[k] != writers[w]) continue;
                                  const unsigned bit = 1u << w;
                                  if (mask & bit) closed = false;
                                  mask |= bit;
                                }
                              }
                              if (!closed || !mask) continue;
                              const uint64_t reader_slot = uint64_t(og)*area+j;
                              Reader row{reader_slot,op,ou,ov,mask,{},{}};
                              int ref_p; float ref_u,ref_v;
                              response::RawPoint source_raw{}, target_raw{};
                              closed = rows.size() < 128 && internal_inserted(reader_slot) &&
                                  coord(*reference->subdiv,og,j,ref_p,ref_u,ref_v) &&
                                  raw(*reference->subdiv,ref_p,ref_u,ref_v,source_raw) &&
                                  raw(*carried.subdiv,op,ou,ov,target_raw) &&
                                  solve::response_rhs(source_raw,target_raw,row.rhs);
                              if (!closed) break;
                              row.final = source_raw.final;
                              for (double v_rhs : row.rhs)
                                max_rhs = std::max(max_rhs,std::abs(v_rhs));
                              visited |= mask;
                              shared_rows += int(mask == 3);
                              rows.push_back(row);
                            }
                            if (!closed) break;
                          }
                          if (!closed || visited != 3 || shared_rows < 2 || max_rhs == 0.0)
                            continue;
                          attempted_pair = 1;
                          writers_count = 2;
                          readers_count = int(rows.size());
                          shared = shared_rows;
                          pair_rhs_max = max_rhs;
                          std::vector<float> coefficients;
                          if (!bke::multires_corrections::hybrid::propose_native(
                              rows.size(), writers.size(),
                              [&](size_t r,response::D3 &rhs) {rhs=rows[r].rhs; return true;},
                              [&](size_t r,size_t w,size_t axis,response::F3 &col) {
                                col = {};
                                if (!(rows[r].mask & (1u << w))) return true;
                                float3 value;
                                const Reader &row = rows[r];
                                if (!displacement_raw_layer_response_stable01(
                                      *carried.subdiv,layer->disps,row.p,row.u,row.v,
                                      int(writers[w]/area),int(writers[w]%area),int(axis),value))
                                  return false;
                                col = {value.x,value.y,value.z};
                                return true;
                              }, coefficients) || coefficients.size() != 6) return;
                          solved_pair = 1;
                          std::vector<MultiresLayerResidualStage> records;
                          for (int k = 0; k < layer->residual_stage_num; ++k)
                            records.push_back(layer->residual_stage[k]);
                          for (int w = 0; w < 2; ++w) {
                            const float *low = coefficients.data()+3*w;
                            if (low[0]==0 && low[1]==0 && low[2]==0) continue;
                            const int wg=int(writers[w]/area), wi=int(writers[w]%area);
                            MultiresLayerResidualStage term{};
                            term.corner_id=target_view.sculpt_corner_ids[wg];
                            term.sample=wi;
                            std::copy_n(layer->disps[wg].disps[wi],3,term.high);
                            std::copy_n(low,3,term.low);
                            records.push_back(term);
                            ++installed;
                          }
                          if (installed != 2) return;
                          std::sort(records.begin(),records.end(),[](const auto &a,const auto &b) {
                            return a.corner_id != b.corner_id ? a.corner_id < b.corner_id :
                                                                 a.sample < b.sample;
                          });
                          MultiresModifierData trial = dna::shallow_copy(target_view);
                          trial.sculpt_layers = {};
                          MultiresSculptLayer trial_layer = *layer;
                          trial_layer.next = trial_layer.prev = nullptr;
                          trial_layer.residual_stage = MEM_new_array<MultiresLayerResidualStage>(
                              records.size(),"SUBCORR04 private coupled Low");
                          if (!trial_layer.residual_stage) return;
                          BLI_SCOPED_DEFER([&]() { MEM_SAFE_DELETE(trial_layer.residual_stage); });
                          trial_layer.residual_stage_num = int(records.size());
                          std::copy(records.begin(),records.end(),trial_layer.residual_stage);
                          if (!bke::multires_layers::residual_stage_valid(trial_layer)) return;
                          BLI_addtail(&trial.sculpt_layers,&trial_layer);
                          auto replay = reconstruct(*target_base,trial,new_side);
                          if (!replay || !replay->subdiv ||
                              replay->positions.size() != carried.positions.size()) return;
                          bool matches = true;
                          for (const Reader &row : rows) {
                            response::D3 actual{};
                            const float3 pt=eval_final_point(replay->subdiv,row.p,row.u,row.v);
                            matches &= eval_bound_multires_residual_rc2(
                                            replay->subdiv,row.p,row.u,row.v,actual) &&
                                       solve::response_matches(row.rhs,actual) &&
                                       response::exact(row.final,{pt.x,pt.y,pt.z});
                            matches &= std::memcmp(&reference->positions[row.slot],
                                                   &replay->positions[row.slot],sizeof(float3))==0;
                          }
                          /* All stitched slots outside the discovered reader
                           * union must remain unchanged, including other faces. */
                          for (int64_t k=0;k<replay->positions.size();++k) {
                            if (std::any_of(rows.begin(),rows.end(),[&](const Reader &r) {
                                  return r.slot==uint64_t(k); })) continue;
                            escaped += std::memcmp(&carried.positions[k],&replay->positions[k],
                                                   sizeof(float3))!=0;
                          }
                          replay_pair = matches && escaped == 0;
                        }
                      }
                    };
                    run_coupled();
                    std::printf("[SUBCORR04_COUPLED_LOW] isolated=%d attempted=%d solved=%d "
                                "replay=%d writers=%d readers=%d shared=%d installed=%d "
                                "outside=%d scanned=%d rhs_max=%.17g "
                                "internal_seam=1 rounded_carrier=1 published=0\n",
                                isolated,attempted_pair,solved_pair,replay_pair,writers_count,
                                readers_count,shared,installed,escaped,scanned,pair_rhs_max);
                  }
                  /* SUB-CORR04-B3: external PTEX edge, two distinct coarse quads.
                   * Raw evaluator readers and stitched CCG destinations are different
                   * domains. Never infer one from the other or solve from rounded CCG
                   * coordinate differences. All writes below are private Low records. */
                  if (external_probe) {
                    namespace seam = bke::multires_canonical_seam;
                    int attempted = 0, solved = 0, replayed = 0, readers = 0, closure_size = 0;
                    int scanned = 0, perturbations = 0, installed = 0, escaped = 0;
                    int reject_read=0, reject_duplicate=0, reject_retained=0;
                    int reject_limit=0, reject_rhs=0, reject_coverage=0, reject_zero=0;
                    int reject_raw_point=0, reject_baseline_low=0;
                    int reject_lookup=0, reject_size=0, reject_members=0;
                    int global_checked=0, global_failed=0, global_mismatch=0;
                    double rhs_max = 0.0;
                    const auto run_external = [&]() {
                      if (!reference_valid || !carried.subdiv || !reference->subdiv ||
                          !target_view.sculpt_corner_ids || new_side < 3 || new_side > 257 ||
                          stride < 2) return;
                      auto *layer = static_cast<const MultiresSculptLayer *>(
                          target_view.sculpt_layers.first);
                      for (int j = 0; layer && j < isolated; ++j) layer = layer->next;
                      if (!layer || !bke::multires_layers::is_effective(*layer) ||
                          !layer->disps || layer->grids_num != mesh->corners_num ||
                          !bke::multires_layers::residual_stage_valid(*layer) ||
                          layer->residual_stage_num > 126) return;
                      const auto faces = target_base->faces();
                      const Span<int> grid_faces = target_base->corner_to_face_map();
                      const int area = new_side * new_side;
                      const uint64_t extent = uint64_t(carried.positions.size());
                      if (extent != uint64_t(layer->grids_num) * area) return;
                      const auto inserted = [&](uint64_t slot) {
                        if (slot >= extent) return false;
                        const int i = int(slot % area), x = i % new_side, y = i / new_side;
                        return ((x == new_side-1 && y > 0 && y < new_side-1) ||
                                (y == new_side-1 && x > 0 && x < new_side-1)) &&
                               (x % stride != 0 || y % stride != 0);
                      };
                      const auto lookup = [&](int stage, uint64_t slot, seam::Group &group) {
                        Vector<uint64_t> members;
                        bool pair = false;
                        if (!BKE_subdiv_ccg_canonical_seam_group_perf06(
                                carried, stage, slot, members, pair)) return false;
                        group.kind = pair ? seam::Kind::Pair : seam::Kind::Accumulate;
                        group.slots.assign(members.begin(), members.end());
                        return true;
                      };
                      const auto coord = [&](Subdiv &eval, int g, int i,
                                             int &p, float &u, float &v) {
                        if (!grid_faces.index_range().contains(g)) return false;
                        const int f = grid_faces[g];
                        const auto offsets = face_ptex_offset_get(&eval);
                        if (!faces.index_range().contains(f) || faces[f].size()!=4 ||
                            !faces[f].contains(g) || offsets.size()!=faces.size()+1 ||
                            offsets[f+1]-offsets[f]!=1) return false;
                        p = offsets[f];
                        const float inv = 1.0f / float(new_side-1);
                        rotate_grid_to_quad(g-faces[f].start(),(i%new_side)*inv,
                                            (i/new_side)*inv,&u,&v);
                        return true;
                      };
                      const auto raw = [](Subdiv &eval, int p, float u, float v,
                                          response::RawPoint &out) {
                        float3 limit,du,dv,displacement;
                        eval_limit_point_and_derivatives(&eval,p,u,v,limit,du,dv);
                        eval_displacement(&eval,p,u,v,du,dv,displacement);
                        const float3 final = eval_final_point(&eval,p,u,v);
                        out = {{limit.x,limit.y,limit.z},{displacement.x,displacement.y,displacement.z},
                               {final.x,final.y,final.z},{}};
                        return eval_bound_multires_residual_rc2(&eval,p,u,v,out.low);
                      };
                      struct Reader {
                        uint64_t slot;
                        int p;
                        float u,v;
                        unsigned mask;
                        response::D3 rhs;
                        response::F3 final;
                      };
                      for (uint64_t slot=0; slot<extent && !attempted; ++slot) {
                        if (!inserted(slot)) continue;
                        seam::Group group{seam::Kind::Accumulate,{}};
                        if (!lookup(2,slot,group) || group.kind!=seam::Kind::Accumulate ||
                            group.slots.size()!=2) continue;
                        std::array<uint64_t,2> writers{group.slots[0],group.slots[1]};
                        std::sort(writers.begin(),writers.end());
                        if (slot!=writers[0] || !inserted(writers[1])) continue;
                        const int g0=int(writers[0]/area), g1=int(writers[1]/area);
                        if (!grid_faces.index_range().contains(g0) ||
                            !grid_faces.index_range().contains(g1)) continue;
                        const int f0=grid_faces[g0], f1=grid_faces[g1];
                        if (f0==f1 || !faces.index_range().contains(f0) ||
                            !faces.index_range().contains(f1) ||
                            faces[f0].size()!=4 || faces[f1].size()!=4) continue;
                        bool eligible=true;
                        for (uint64_t w : writers) {
                          const int g=int(w/area), i=int(w%area);
                          const MDisps &grid=layer->disps[g];
                          eligible &= grid.disps && grid.totdisp==area &&
                                      grid.level==top_level && target_view.sculpt_corner_ids[g]>0;
                          for (int k=0; eligible && k<layer->residual_stage_num; ++k)
                            eligible &= layer->residual_stage[k].corner_id!=
                                            target_view.sculpt_corner_ids[g] ||
                                        layer->residual_stage[k].sample!=i;
                        }
                        if (!eligible) continue;
                        if (scanned==32) return;
                        ++scanned;
                        std::vector<Reader> rows;
                        std::unordered_set<uint64_t> closure;
                        unsigned visited=0;
                        double maximum=0.0;
                        bool closed=true;
                        for (int f : {f0,f1}) {
                          for (int g : faces[f]) {
                            for (int i=0; closed && i<area; ++i) {
                              int p; float u,v; int n=0;
                              std::array<uint64_t,4> reads{};
                              closed=coord(*carried.subdiv,g,i,p,u,v) &&
                                  displacement_raw_read_slots_rc2(*carried.subdiv,layer->disps,
                                                                  p,u,v,reads,n) &&
                                  n>=0 && n<=4;
                              if (!closed) { ++reject_read; break; }
                              unsigned mask=0;
                              for (int k=0;k<n;++k) for (int w=0;w<2;++w) {
                                if (reads[k]!=writers[w]) continue;
                                if (mask & (1u<<w)) { closed=false; ++reject_duplicate; }
                                mask |= 1u<<w;
                              }
                              if (!closed || !mask) continue;
                              const uint64_t id=uint64_t(g)*area+i;
                              Reader row{id,p,u,v,mask,{},{}};
                              int rp; float ru,rv;
                              response::RawPoint desired{},baseline{};
                              if (rows.size()>=128) { ++reject_limit; closed=false; break; }
                              if (!inserted(id)) { ++reject_retained; closed=false; break; }
                              closed=
                                  coord(*reference->subdiv,g,i,rp,ru,rv) &&
                                  raw(*reference->subdiv,rp,ru,rv,desired) &&
                                  raw(*carried.subdiv,p,u,v,baseline);
                              if (!closed) { ++reject_raw_point; ++reject_rhs; break; }
                              if (baseline.low[0]!=0.0 || baseline.low[1]!=0.0 ||
                                  baseline.low[2]!=0.0) {
                                ++reject_baseline_low; ++reject_rhs; closed=false; break;
                              }
                              closed=solve::response_rhs(desired,baseline,row.rhs);
                              if (!closed) { ++reject_rhs; break; }
                              row.final=desired.final;
                              for (double d : row.rhs) maximum=std::max(maximum,std::abs(d));
                              visited |= mask;
                              closure.insert(id);
                              rows.push_back(row);
                            }
                            if (!closed) break;
                          }
                          if (!closed) break;
                        }
                        if (!closed) continue;
                        if (visited!=3) { ++reject_coverage; continue; }
                        if (maximum==0.0) { ++reject_zero; continue; }
                        auto global = closure;
                        if (!seam::Plan::forward_closure(extent,closure,lookup)) {
                          ++reject_lookup; continue;
                        }
                        ++global_checked;
                        if (!seam::Plan::forward_closure_global(
                                extent, global, [&](int stage, const auto &add) {
                                  return multires_perf06_enumerate_seam_stage(
                                      carried, faces, stage, add);
                                })) {
                          ++global_failed; continue;
                        }
                        if (global != closure) { ++global_mismatch; continue; }
                        if (closure.size()!=2) { ++reject_size; continue; }
                        if (!closure.count(writers[0]) || !closure.count(writers[1])) {
                          ++reject_members; continue;
                        }
                        attempted=1;
                        readers=int(rows.size());
                        closure_size=int(closure.size());
                        rhs_max=maximum;
                        /* Each reconstruction borrows immutable High/Axis/identity
                         * data and owns only its new Low array. All original layer
                         * descriptors remain untouched, including hidden layers. */
                        const auto trial_replay = [&](const std::array<float,6> &low,
                                                      bool require_changed, const auto &check) {
                          std::vector<MultiresLayerResidualStage> records;
                          for (int k=0;k<layer->residual_stage_num;++k)
                            records.push_back(layer->residual_stage[k]);
                          for (int w=0;w<2;++w) {
                            const float *v=low.data()+3*w;
                            if (v[0]==0 && v[1]==0 && v[2]==0) continue;
                            const int g=int(writers[w]/area), i=int(writers[w]%area);
                            MultiresLayerResidualStage term{};
                            term.corner_id=target_view.sculpt_corner_ids[g];
                            term.sample=i;
                            std::copy_n(layer->disps[g].disps[i],3,term.high);
                            std::copy_n(v,3,term.low);
                            records.push_back(term);
                          }
                          std::sort(records.begin(),records.end(),[](const auto &a,const auto &b) {
                            return a.corner_id!=b.corner_id ? a.corner_id<b.corner_id :
                                                            a.sample<b.sample;
                          });
                          MultiresModifierData trial=dna::shallow_copy(target_view);
                          trial.sculpt_layers={};
                          std::vector<MultiresSculptLayer> views;
                          views.reserve(target_view.sculpt_layers.count());
                          int index=0;
                          for (const MultiresSculptLayer &entry : target_view.sculpt_layers) {
                            views.push_back(entry);
                            ++index;
                          }
                          if (isolated>=index || records.empty()) return false;
                          auto &active=views[isolated];
                          auto *owned=MEM_new_array<MultiresLayerResidualStage>(
                              records.size(),"SUBCORR04 private external Low");
                          if (!owned) return false;
                          BLI_SCOPED_DEFER([&]() { MEM_SAFE_DELETE(owned); });
                          std::copy(records.begin(),records.end(),owned);
                          active.residual_stage=owned;
                          active.residual_stage_num=int(records.size());
                          if (!bke::multires_layers::residual_stage_valid(active)) return false;
                          for (auto &entry : views) {
                            entry.next=entry.prev=nullptr;
                            BLI_addtail(&trial.sculpt_layers,&entry);
                          }
                          auto replay=reconstruct(*target_base,trial,new_side);
                          if (!replay || !replay->subdiv || replay->grid_size!=new_side ||
                              replay->positions.size()!=carried.positions.size()) return false;
                          int changed=0;
                          for (int64_t k=0;k<replay->positions.size();++k) {
                            const auto &q=replay->positions[k];
                            if (!std::isfinite(q.x) || !std::isfinite(q.y) ||
                                !std::isfinite(q.z)) return false;
                            if (std::memcmp(&carried.positions[k],&q,sizeof(float3))==0) continue;
                            if (!closure.count(uint64_t(k))) ++escaped;
                            else ++changed;
                          }
                          return escaped==0 && (!require_changed || changed==2) && check(*replay);
                        };
                        /* Measure each native degree of freedom independently.
                         * The exact raw response is the solver column; the
                         * stitched observation certifies its spatial support. */
                        const auto native_column = [&](size_t r,size_t w,size_t axis,
                                                       response::F3 &col) {
                          col={};
                          const Reader &row=rows[r];
                          if (!(row.mask & (1u<<w))) return true;
                          float3 value;
                          if (!displacement_raw_layer_response_stable01(
                                  *carried.subdiv,layer->disps,row.p,row.u,row.v,
                                  int(writers[w]/area),int(writers[w]%area),int(axis),value))
                            return false;
                          col={value.x,value.y,value.z};
                          return true;
                        };
                        for (int c=0;c<6;++c) {
                          std::array<float,6> unit{};
                          unit[c]=1.0f;
                          if (!trial_replay(unit,true,[&](const SubdivCCG &replay) {
                            for (size_t r=0;r<rows.size();++r) {
                              response::F3 column{};
                              response::D3 actual{};
                              const Reader &row=rows[r];
                              if (!native_column(r,c/3,c%3,column) ||
                                  !eval_bound_multires_residual_rc2(
                                      replay.subdiv,row.p,row.u,row.v,actual) ||
                                  !solve::response_matches(
                                      {double(column[0]),double(column[1]),double(column[2])},
                                      actual)) return false;
                            }
                            return true;
                          })) return;
                          ++perturbations;
                        }
                        std::vector<float> coefficients;
                        if (!bke::multires_corrections::hybrid::propose_native(
                            rows.size(),writers.size(),
                            [&](size_t r,response::D3 &rhs) {rhs=rows[r].rhs; return true;},
                            native_column,coefficients) || coefficients.size()!=6) return;
                        solved=1;
                        std::array<float,6> low{};
                        std::copy(coefficients.begin(),coefficients.end(),low.begin());
                        for (int w=0;w<2;++w)
                          installed += int(low[3*w]!=0 || low[3*w+1]!=0 || low[3*w+2]!=0);
                        if (installed!=2) return;
                        replayed=trial_replay(low,false,[&](const SubdivCCG &replay) {
                          for (const Reader &row : rows) {
                            response::D3 actual{};
                            const float3 pt=eval_final_point(replay.subdiv,row.p,row.u,row.v);
                            if (!eval_bound_multires_residual_rc2(replay.subdiv,row.p,row.u,row.v,actual) ||
                                !solve::response_matches(row.rhs,actual) ||
                                !response::exact(row.final,{pt.x,pt.y,pt.z})) return false;
                          }
                          for (uint64_t id : closure)
                            if (std::memcmp(&reference->positions[id],&replay.positions[id],
                                            sizeof(float3))!=0) return false;
                          return true;
                        });
                      }
                    };
                    run_external();
                    std::printf("[SUBCORR04_EXTERNAL_CLOSURE] isolated=%d checked=%d "
                                "failed=%d mismatch=%d published=0\n",
                                isolated, global_checked, global_failed, global_mismatch);
                    std::printf("[SUBCORR04_EXTERNAL_RHS] isolated=%d raw_point=%d "
                                "baseline_low=%d rhs_total=%d published=0\n",
                                isolated, reject_raw_point, reject_baseline_low, reject_rhs);
                    std::printf("[SUBCORR04_EXTERNAL_REJECTIONS] isolated=%d scanned=%d "
                                "raw_read=%d duplicate=%d retained=%d reader_limit=%d rhs=%d "
                                "coverage=%d zero_rhs=%d closure_lookup=%d closure_size=%d "
                                "closure_members=%d published=0\n",
                                isolated, scanned, reject_read, reject_duplicate, reject_retained,
                                reject_limit, reject_rhs, reject_coverage, reject_zero,
                                reject_lookup, reject_size, reject_members);
                    std::printf("[SUBCORR04_EXTERNAL_SEAM] isolated=%d attempted=%d solved=%d "
                                "replay=%d readers=%d closure=%d perturbations=%d installed=%d "
                                "outside=%d scanned=%d rhs_max=%.17g "
                                "external_seam=1 rounded_carrier=1 published=0\n",
                                isolated,attempted,solved,replayed,readers,closure_size,
                                perturbations,installed,escaped,scanned,rhs_max);
                  }
                }

              }
            }
            std::printf("[SUBCORR04_TARGET_REFERENCE] isolated=%d strength=%.9g plain=%d "
                        "roundtrip=%d reference=%d retained=%lld inserted=%lld boundary=%lld "
                        "retained_match=%d inserted_match=%d boundary_match=%d "
                        "roundtrip_error=%.17g retained_error=%.17g inserted_error=%.17g "
                        "boundary_error=%.17g rounded_geometry=1 low_rhs=0 published=0\n",
                        isolated, double(strength), int(plain), int(roundtrip_valid),
                        int(reference_valid), static_cast<long long>(retained_count),
                        static_cast<long long>(inserted_count), static_cast<long long>(boundary_count),
                        int(reference_valid && retained_match), int(reference_valid && inserted_match),
                        int(reference_valid && boundary_match), roundtrip_error, retained_error,
                        inserted_error, boundary_error);
          };
          const auto verify = [&](const int isolated, const float strength, const bool plain) {
            MultiresModifierData before = dna::shallow_copy(detached_modifier);
            MultiresModifierData after = dna::shallow_copy(target);
            before.sculpt_layers = {};
            after.sculpt_layers = {};
            std::vector<MultiresSculptLayer> a(size_t(layer_count), MultiresSculptLayer{});
            std::vector<MultiresSculptLayer> b(size_t(layer_count), MultiresSculptLayer{});
            auto *src = static_cast<const MultiresSculptLayer *>(detached_modifier.sculpt_layers.first);
            auto *dst = static_cast<const MultiresSculptLayer *>(target.sculpt_layers.first);
            for (int i = 0; i < layer_count; ++i, src = src->next, dst = dst->next) {
              if (!src || !dst) return false;
              a[i] = *src;
              b[i] = *dst;
              for (auto *l : {&a[i], &b[i]}) {
                l->next = l->prev = nullptr;
                if (isolated != -1) {
                  l->flag &= ~MULTIRES_SCULPT_LAYER_VISIBLE;
                  if (i == isolated) {
                    l->flag |= MULTIRES_SCULPT_LAYER_VISIBLE;
                    l->strength = strength;
                  }
                }
                if (plain) {
                  l->axis_stage = nullptr;
                  l->axis_stage_num = 0;
                  l->residual_stage = nullptr;
                  l->residual_stage_num = 0;
                }
              }
              BLI_addtail(&before.sculpt_layers, &a[i]);
              BLI_addtail(&after.sculpt_layers, &b[i]);
            }
            auto original = reconstruct(*candidate_mesh, before, old_side);
            auto carried = reconstruct(*target_base, after, new_side);
            if (!original || !carried || original->grid_size != old_side ||
                carried->grid_size != new_side ||
                original->positions.size() != int64_t(mesh->corners_num) * old_side * old_side ||
                carried->positions.size() != int64_t(mesh->corners_num) * new_side * new_side) return false;
            bool matched = true;
            for (int g = 0; g < mesh->corners_num; ++g) {
              for (int y = 0; y < old_side; ++y) {
                for (int x = 0; x < old_side; ++x) {
                  const float3 &p = original->positions[int64_t(g)*old_side*old_side+y*old_side+x];
                  const float3 &q = carried->positions[int64_t(g)*new_side*new_side+
                                                        y*stride*new_side+x*stride];
                  for (int axis = 0; axis < 3; ++axis) {
                    const double error = std::abs(double(p[axis]) - double(q[axis]));
                    if (!std::isfinite(error)) return false;
                    max_error = std::max(max_error, error);
                    matched &= error <= 1.0e-6 * std::max(1.0, std::abs(double(p[axis])));
                  }
                  ++samples_checked;
                }
              }
            }
            if (target_reference_probe) {
              compare_reference(*original, *carried, before, after, isolated, strength, plain);
            }
            ++states_checked;
            return matched;
          };
          if (valid) {
            phase = "state_verification";
            /* Always exercise all states, even if one witness differs. */
            const auto checked = [&](const int isolated, const float strength, const bool plain) {
              const bool ok = verify(isolated, strength, plain);
              std::printf("[SUBCORR03_RETAINED_STATE] isolated=%d strength=%.9g plain=%d valid=%d\n",
                          isolated, double(strength), int(plain), int(ok));
              return ok;
            };
            bool matched = checked(-2, 0.0f, false);
            matched = checked(-1, 0.0f, false) && matched;
            matched = checked(-1, 0.0f, true) && matched;
            for (int i = 0; i < layer_count; ++i) {
              for (float weight : {1.0f, -1.0f}) {
                matched = checked(i, weight, false) && matched;
                matched = checked(i, weight, true) && matched;
              }
            }
            valid = matched && states_checked == 3 + 4 * layer_count;
          }
        }
      }
      catch (const std::bad_alloc &) { valid = false; }
      catch (const std::length_error &) { valid = false; }
      catch (const MultiresReshapeEvaluatorFailure &) { valid = false; }
      std::printf("[SUBCORR03_RETAINED_PHASE] phase=%s valid=%d published=0\n",
                  phase, int(valid));
      std::printf("[SUBCORR03_RETAINED_CANDIDATE] valid=%d axis=%lld low=%lld "
                  "states=%d samples=%lld max_error=%.17g inserted_samples=unverified "
                  "published=0\n", int(valid), static_cast<long long>(axis_carried),
                  static_cast<long long>(low_carried), states_checked,
                  static_cast<long long>(samples_checked), max_error);
      /* Keep the original refusal and source-byte rollback witness active
       * even when a candidate fails. Neither outcome grants publication. */
    }
    /* SUB-CORR02-NATIVE01: exercise the existing Blender subdivision
     * evaluator on an isolated base-surface output. This probe does not
     * reconstruct Axis/Low and never publishes evaluated grids. Keep it
     * opt-in until compensated source semantics have native coverage. */
    const char *native_probe_env = BLI_getenv("BLENDER_SUBCORR_NATIVE_SURFACE_PROBE");
    const bool native_surface_probe = native_probe_env && native_probe_env[0] == '1' &&
                                      native_probe_env[1] == '\0';
    if (native_surface_probe) {
      /* The evaluator reads object->data as its source. Bind it to the
       * already validated detached candidate, never the live original. */
      Object native_candidate_object = dna::shallow_copy(*object);
      native_candidate_object.data = &candidate_mesh->id;
      Mesh *evaluated_base = multires_subdivide_layer_surface(
          &native_candidate_object, detached_modifier, nullptr, top_level, mode);
      BLI_SCOPED_DEFER([&]() {
        if (evaluated_base) {
          BKE_id_free(nullptr, evaluated_base);
        }
      });
      const MDisps *evaluated_grids = evaluated_base ?
          static_cast<const MDisps *>(
              CustomData_get_layer(&evaluated_base->corner_data, CD_MDISPS)) :
          nullptr;
      bool native_surface_valid = evaluated_base &&
                                  evaluated_base->corners_num == mesh->corners_num &&
                                  evaluated_grids != nullptr &&
                                  MEM_allocN_len(evaluated_grids) >=
                                      size_t(mesh->corners_num) * sizeof(MDisps);
      for (int corner = 0; native_surface_valid && corner < mesh->corners_num; ++corner) {
        const MDisps &grid = evaluated_grids[corner];
        native_surface_valid = grid.level == top_level &&
                               grid.totdisp == int(target_samples) &&
                               grid.disps != nullptr &&
                               MEM_allocN_len(grid.disps) >=
                                   size_t(target_samples) * sizeof(float[3]);
        for (int sample = 0; native_surface_valid && sample < grid.totdisp; ++sample) {
          for (int component = 0; component < 3; ++component) {
            native_surface_valid &= std::isfinite(grid.disps[sample][component]);
          }
        }
      }
      if (verify02_trace) {
        std::printf("[SUBCORR02_NATIVE_BASE] valid=%d target_level=%d corners=%d "
                    "published=0\n",
                    int(native_surface_valid),
                    top_level,
                    mesh->corners_num);
      }
      if (!native_surface_valid) {
        BKE_modifier_set_error(object, &mmd->modifier,
                               "Cannot subdivide: native detached base evaluation failed");
        return;
      }

      /* SUB-CORR02-NATIVE02: compare the native base surface with the
       * source-independent snapshots, but never confuse a successful base
       * evaluation with correction-aware layer reconstruction. */
      bool native_layers_valid = true;
      int native_layers_checked = 0;
      int native_corrected_layers_skipped = 0;
      int native_layers_expected = 0;
      uint64_t native_axis_terms = 0;
      uint64_t native_low_terms = 0;
      for (const MultiresSculptLayer &layer : detached_modifier.sculpt_layers) {
        if (!bke::multires_layers::correction_stage_present(layer)) {
          ++native_layers_expected;
        }
      }
      for (const MultiresSculptLayer &layer : detached_modifier.sculpt_layers) {
        if (!native_layers_valid) {
          break;
        }
        /* The native helper expects an ordinary layer displacement surface.
         * Corrected layers carry additional Axis/Low semantics; evaluating
         * them as plain layers would silently drop those contributions. */
        if (bke::multires_layers::correction_stage_present(layer)) {
          /* Never feed a corrected layer to the ordinary unit-layer
           * evaluator. Its Axis/Low descriptors require a separate
           * reconstruction, but their detached ownership and structural
           * validity must still be checked in this native probe. */
          const bool correction_valid =
              bke::multires_layers::axis_stage_valid(layer) &&
              bke::multires_layers::residual_stage_valid(layer) &&
              layer.sculpt_uid > 0 &&
              layer.grids_num == mesh->corners_num &&
              layer.disps != nullptr &&
              MEM_allocN_len(layer.disps) >=
                  size_t(mesh->corners_num) * sizeof(MDisps);
          /* Bind sparse correction records to the copied persistent corner
           * identity and their original High lattice before any rebase.
           * Descriptor validity alone cannot establish that a record still
           * identifies a sample on the detached source. */
          bool records_bound = correction_valid;
          const auto record_bound = [&](const int corner_id, const int sample) {
            if (sample < 0 || !detached_modifier.sculpt_corner_ids ||
                detached_modifier.sculpt_corner_ids_num != layer.grids_num)
            {
              return false;
            }
            int matched_corner = -1;
            for (int corner = 0; corner < layer.grids_num; ++corner) {
              if (detached_modifier.sculpt_corner_ids[corner] == corner_id) {
                if (matched_corner != -1) {
                  return false; /* Ambiguous persistent identity. */
                }
                matched_corner = corner;
              }
            }
            if (matched_corner < 0) {
              return false;
            }
            const MDisps &grid = layer.disps[matched_corner];
            return grid.disps && grid.level == layer.level &&
                   sample < grid.totdisp &&
                   MEM_allocN_len(grid.disps) >=
                       size_t(grid.totdisp) * sizeof(float[3]);
          };
          /* Both sparse correction families bind an exact High witness.
           * Validate the source value before reconstructing or transporting
           * either correction; a structurally valid index is insufficient. */
          const auto high_witness_matches = [&](const int corner_id,
                                                const int sample,
                                                const float *expected_high) {
            if (!record_bound(corner_id, sample)) {
              return false;
            }
            for (int corner = 0; corner < layer.grids_num; ++corner) {
              if (detached_modifier.sculpt_corner_ids[corner] == corner_id) {
                return std::memcmp(layer.disps[corner].disps[sample],
                                   expected_high,
                                   sizeof(float[3])) == 0;
              }
            }
            return false;
          };
          for (int term = 0; records_bound && term < layer.axis_stage_num; ++term) {
            const auto &record = layer.axis_stage[term];
            records_bound = high_witness_matches(record.corner_id,
                                                  record.sample,
                                                  record.high);
          }
          for (int term = 0; records_bound && term < layer.residual_stage_num; ++term) {
            const auto &record = layer.residual_stage[term];
            records_bound = high_witness_matches(record.corner_id,
                                                  record.sample,
                                                  record.high);
          }
          /* SUB-CORR02-RECON01: materialize the source correction terms in
           * detached tangent-domain samples. This is deliberately not a
           * world-space surface: the Axis tangent_z term and Low residual
           * must be applied through the native displacement evaluator before
           * any geometric equivalence or publication can be claimed. */
          enum class CorrectionDomain : uint8_t { AxisTangent, LowResidual };
          struct SparseCorrectionSample {
            int corner = -1;
            int sample = -1;
            CorrectionDomain domain = CorrectionDomain::AxisTangent;
            float value[3] = {0.0f, 0.0f, 0.0f};
          };
          std::vector<SparseCorrectionSample> reconstructed_terms;
          if (records_bound) {
            try {
              reconstructed_terms.reserve(size_t(layer.axis_stage_num) +
                                          size_t(layer.residual_stage_num));
              const auto resolve_corner = [&](const int corner_id) {
                for (int corner = 0; corner < layer.grids_num; ++corner) {
                  if (detached_modifier.sculpt_corner_ids[corner] == corner_id) {
                    return corner;
                  }
                }
                return -1;
              };
              for (int term = 0; term < layer.axis_stage_num; ++term) {
                const auto &record = layer.axis_stage[term];
                SparseCorrectionSample sample;
                sample.corner = resolve_corner(record.corner_id);
                sample.sample = record.sample;
                sample.domain = CorrectionDomain::AxisTangent;
                sample.value[2] = record.tangent_z;
                records_bound &= sample.corner >= 0 && std::isfinite(sample.value[2]);
                reconstructed_terms.push_back(sample);
              }
              for (int term = 0; term < layer.residual_stage_num; ++term) {
                const auto &record = layer.residual_stage[term];
                SparseCorrectionSample sample;
                sample.corner = resolve_corner(record.corner_id);
                sample.sample = record.sample;
                for (int axis = 0; axis < 3; ++axis) {
                  sample.domain = CorrectionDomain::LowResidual;
                  sample.value[axis] = record.low[axis];
                  records_bound &= std::isfinite(sample.value[axis]);
                }
                records_bound &= sample.corner >= 0;
                reconstructed_terms.push_back(sample);
              }
            }
            catch (const std::bad_alloc &) {
              records_bound = false;
            }
          }
          records_bound &= reconstructed_terms.size() ==
                           size_t(layer.axis_stage_num) +
                               size_t(layer.residual_stage_num);
          /* SUB-CORR02-AUDIT02: Axis tangent and Low residual are distinct
           * evaluator domains. Never sum them into one tangent vector.
           * SUB-CORR02-AUDIT01: keep this diagnostic sparse. Allocating one
           * dense buffer per High grid multiplied memory by every corner
           * although Axis/Low stages are bounded sparse descriptors. It also
           * produced an unused full-grid copy. Accumulate only addressed
           * samples and reject non-finite sums before any native evaluation. */
          struct AccumulatedCorrection {
            int corner;
            int sample;
            CorrectionDomain domain;
            float value[3];
          };
          std::vector<AccumulatedCorrection> sparse_witness;
          if (records_bound) {
            try {
              sparse_witness.reserve(reconstructed_terms.size());
              for (const SparseCorrectionSample &term : reconstructed_terms) {
                if (term.corner < 0 || term.corner >= layer.grids_num ||
                    term.sample < 0 || term.sample >= layer.disps[term.corner].totdisp)
                {
                  records_bound = false;
                  break;
                }
                auto found = std::find_if(
                    sparse_witness.begin(), sparse_witness.end(),
                    [&](const AccumulatedCorrection &entry) {
                      return entry.corner == term.corner && entry.sample == term.sample &&
                             entry.domain == term.domain;
                    });
                if (found == sparse_witness.end()) {
                  sparse_witness.push_back({term.corner, term.sample, term.domain,
                                            {0.0f, 0.0f, 0.0f}});
                  found = sparse_witness.end() - 1;
                }
                for (int axis = 0; axis < 3; ++axis) {
                  const float sum = found->value[axis] + term.value[axis];
                  if (!std::isfinite(sum)) {
                    records_bound = false;
                    break;
                  }
                  found->value[axis] = sum;
                }
                if (!records_bound) {
                  break;
                }
              }
            }
            catch (const std::bad_alloc &) {
              records_bound = false;
            }
          }
          /* SUB-CORR02-LOW02: independently reconstruct the sparse Low
           * residual witness, without reinterpreting it as tangent MDisps.
           * This is a read-only domain-integrity check, NOT a world-space
           * surface evaluator. Low remains excluded from publication. */
          const char *low_probe_env = BLI_getenv("BLENDER_SUBCORR_LOW_CANDIDATE_PROBE");
          if (records_bound && low_probe_env && low_probe_env[0] == '1' &&
              low_probe_env[1] == '\0') {
            bool low_valid = true;
            uint64_t low_samples = 0;
            double low_squared_norm = 0.0;
            double low_max_norm = 0.0;
            for (const AccumulatedCorrection &term : sparse_witness) {
              if (term.domain != CorrectionDomain::LowResidual) {
                continue;
              }
              /* Re-derive each accumulated Low sample from the independent
               * source records, including persistent corner identity. */
              double expected[3] = {0.0, 0.0, 0.0};
              int matches = 0;
              const int corner_id = detached_modifier.sculpt_corner_ids[term.corner];
              for (int i = 0; i < layer.residual_stage_num; ++i) {
                const auto &record = layer.residual_stage[i];
                if (record.corner_id != corner_id || record.sample != term.sample) {
                  continue;
                }
                ++matches;
                for (int axis = 0; axis < 3; ++axis) {
                  expected[axis] += double(record.low[axis]);
                }
              }
              double squared = 0.0;
              for (int axis = 0; axis < 3; ++axis) {
                const float expected_float = float(expected[axis]);
                low_valid &= std::isfinite(expected[axis]) &&
                             std::isfinite(expected_float) &&
                             expected_float == term.value[axis];
                squared += expected[axis] * expected[axis];
              }
              low_valid &= matches == 1 && std::isfinite(squared);
              low_squared_norm += squared;
              low_max_norm = std::max(low_max_norm, std::sqrt(squared));
              ++low_samples;
            }
            low_valid &= low_samples == uint64_t(layer.residual_stage_num) &&
                         std::isfinite(low_squared_norm) &&
                         std::isfinite(low_max_norm);
            native_layers_valid &= low_valid;
            if (verify02_trace) {
              std::printf("[SUBCORR02_LOW_CANDIDATE] uid=%d valid=%d "
                          "samples=%llu squared_norm=%.17g max_norm=%.17g "
                          "native_surface=0 published=0\n",
                          layer.sculpt_uid, int(low_valid),
                          static_cast<unsigned long long>(low_samples),
                          low_squared_norm, low_max_norm);
            }
          }
          native_layers_valid &= records_bound;
          if (records_bound) {
            native_axis_terms += uint64_t(layer.axis_stage_num);
            native_low_terms += uint64_t(layer.residual_stage_num);
          }
          /* Exercise the native subdivision evaluator on the detached High
           * surface of a corrected layer. This deliberately excludes Axis/Low:
           * it is a baseline geometry witness, NOT compensated evaluation.
           * Never allow an invalid sparse correction to reach the evaluator. */
          if (records_bound) {
            Mesh *high_baseline = multires_subdivide_layer_surface(
                &native_candidate_object, detached_modifier, &layer, top_level, mode, nullptr, {}, true);
            BLI_SCOPED_DEFER([&]() {
              if (high_baseline) {
                BKE_id_free(nullptr, high_baseline);
              }
            });
            const MDisps *high_grids = high_baseline ?
                static_cast<const MDisps *>(
                    CustomData_get_layer(&high_baseline->corner_data, CD_MDISPS)) :
                nullptr;
            bool high_baseline_valid = high_baseline &&
                                       high_baseline->corners_num == mesh->corners_num &&
                                       high_grids &&
                                       MEM_allocN_len(high_grids) >=
                                           size_t(mesh->corners_num) * sizeof(MDisps);
            for (int corner = 0; high_baseline_valid && corner < mesh->corners_num; ++corner) {
              const MDisps &grid = high_grids[corner];
              high_baseline_valid = grid.level == top_level &&
                                    grid.totdisp == int(target_samples) &&
                                    grid.disps &&
                                    MEM_allocN_len(grid.disps) >=
                                        size_t(target_samples) * sizeof(float[3]);
              for (int sample = 0; high_baseline_valid && sample < grid.totdisp; ++sample) {
                for (int axis = 0; axis < 3; ++axis) {
                  high_baseline_valid &= std::isfinite(grid.disps[sample][axis]);
                }
              }
            }
            /* HYBRID03-C2: bind each sparse source witness to a coincident
             * target High sample. This checks identity and lattice bounds,
             * not correction equivalence or permission to write. */
            if (high_baseline_valid) {
              for (const SparseCorrectionSample &term : reconstructed_terms) {
                int target_sample = -1;
                if (term.corner < 0 || term.corner >= mesh->corners_num ||
                    !bke::multires_corrections::hybrid::coincident_subdivide_sample(
                        layer.level, top_level, term.sample, target_sample) ||
                    target_sample >= high_grids[term.corner].totdisp)
                {
                  high_baseline_valid = false;
                  break;
                }
              }
            }
            /* The native helper composes base MDisps with layer High.
             * Assert that its read-only invocation did not mutate the
             * detached source pages or sparse correction descriptors. */
            bool source_unchanged = true;
            for (int corner = 0; source_unchanged && corner < layer.grids_num; ++corner) {
              const MDisps &grid = layer.disps[corner];
              source_unchanged = grid.disps != nullptr &&
                                 grid.totdisp > 0 &&
                                 grid.level == layer.level;
              for (int sample = 0; source_unchanged && sample < grid.totdisp; ++sample) {
                for (int axis = 0; axis < 3; ++axis) {
                  source_unchanged &= std::isfinite(grid.disps[sample][axis]);
                }
              }
            }
            for (const SparseCorrectionSample &term : reconstructed_terms) {
              if (!source_unchanged) {
                break;
              }
              source_unchanged &= term.corner >= 0 &&
                                  term.corner < layer.grids_num &&
                                  term.sample >= 0 &&
                                  term.sample < layer.disps[term.corner].totdisp;
            }
            /* Evaluate a separate, opt-in Axis-only candidate through the
             * same native subdivision path. Axis is an additional tangent-z
             * term; Low is a distinct residual domain and MUST NOT be added
             * to these displacement samples. This is diagnostic only and
             * does not establish a fully compensated geometric rebase. */
            if (high_baseline_valid && source_unchanged &&
                BLI_getenv("BLENDER_SUBCORR_AXIS_CANDIDATE_PROBE"))
            {
              Mesh *axis_source = BKE_mesh_copy_for_eval(*candidate_mesh);
              if (!axis_source) {
                native_layers_valid = false;
              }
              else {
                BLI_SCOPED_DEFER([&]() { BKE_id_free(nullptr, axis_source); });
                Object axis_object = dna::shallow_copy(native_candidate_object);
                axis_object.data = &axis_source->id;
                MultiresSculptLayer axis_layer = layer;
                std::vector<MDisps> axis_grids;
                std::vector<std::vector<std::array<float, 3>>> axis_pages;
                bool axis_valid = true;
                try {
                  axis_grids.resize(size_t(layer.grids_num));
                  axis_pages.resize(size_t(layer.grids_num));
                  for (int corner = 0; corner < layer.grids_num; ++corner) {
                    const MDisps &source_grid = layer.disps[corner];
                    axis_pages[corner].resize(size_t(source_grid.totdisp));
                    for (int sample = 0; sample < source_grid.totdisp; ++sample) {
                      for (int component = 0; component < 3; ++component) {
                        axis_pages[corner][sample][component] =
                            source_grid.disps[sample][component];
                      }
                    }
                    axis_grids[corner] = source_grid;
                    axis_grids[corner].disps =
                        reinterpret_cast<float (*)[3]>(axis_pages[corner].data());
                  }
                  for (const AccumulatedCorrection &term : sparse_witness) {
                    if (term.domain != CorrectionDomain::AxisTangent) {
                      continue;
                    }
                    float &z = axis_pages[term.corner][term.sample][2];
                    const float next = z + term.value[2];
                    if (!std::isfinite(next)) {
                      axis_valid = false;
                      break;
                    }
                    z = next;
                  }
                }
                catch (const std::bad_alloc &) {
                  axis_valid = false;
                }
                if (axis_valid) {
                  axis_layer.disps = axis_grids.data();
                  Mesh *axis_evaluated = multires_subdivide_layer_surface(
                      &axis_object, detached_modifier, &axis_layer, top_level, mode, nullptr, {}, true);
                  axis_valid = axis_evaluated != nullptr;
                  if (axis_evaluated) {
                    BKE_id_free(nullptr, axis_evaluated);
                  }
                }
                native_layers_valid &= axis_valid;
                if (verify02_trace) {
                  std::printf("[SUBCORR02_AXIS_CANDIDATE] uid=%d valid=%d "
                              "low_applied=0 published=0\\n",
                              layer.sculpt_uid, int(axis_valid));
                }
              }
            }
            native_layers_valid &= high_baseline_valid && source_unchanged;
            if (verify02_trace) {
              std::printf("[SUBCORR02_NATIVE_HIGH_BASELINE] uid=%d valid=%d "
                          "source_valid=%d base_plus_high=1 compensation_applied=0 "
                          "published=0\\n",
                          layer.sculpt_uid, int(high_baseline_valid), int(source_unchanged));
            }
          }
          ++native_corrected_layers_skipped;
          if (verify02_trace) {
            std::printf("[SUBCORR02_NATIVE_LAYER] uid=%d skipped=1 valid=%d "
                        "reason=correction_stage_requires_rebase\n",
                        layer.sculpt_uid,
                        int(correction_valid));
          }
          continue;
        }
        Mesh *evaluated_layer = multires_subdivide_layer_surface(
            &native_candidate_object, detached_modifier, &layer, top_level, mode, nullptr, {}, true);
        BLI_SCOPED_DEFER([&]() {
          if (evaluated_layer) {
            BKE_id_free(nullptr, evaluated_layer);
          }
        });
        const MDisps *layer_grids = evaluated_layer ?
            static_cast<const MDisps *>(
                CustomData_get_layer(&evaluated_layer->corner_data, CD_MDISPS)) :
            nullptr;
        native_layers_valid = evaluated_layer &&
                              evaluated_layer->corners_num == mesh->corners_num &&
                              layer_grids != nullptr &&
                              MEM_allocN_len(layer_grids) >=
                                  size_t(mesh->corners_num) * sizeof(MDisps);
        for (int corner = 0; native_layers_valid && corner < mesh->corners_num; ++corner) {
          const MDisps &grid = layer_grids[corner];
          native_layers_valid = grid.level == top_level &&
                                grid.totdisp == int(target_samples) &&
                                grid.disps != nullptr &&
                                MEM_allocN_len(grid.disps) >=
                                    size_t(target_samples) * sizeof(float[3]);
          for (int sample = 0; native_layers_valid && sample < grid.totdisp; ++sample) {
            for (int component = 0; component < 3; ++component) {
              native_layers_valid &= std::isfinite(grid.disps[sample][component]);
            }
          }
        }
        ++native_layers_checked;
      }
      native_layers_valid &= native_layers_checked == native_layers_expected &&
                             native_layers_checked + native_corrected_layers_skipped ==
                                 detached_modifier.sculpt_layers.count();
      if (verify02_trace) {
        std::printf("[SUBCORR02_NATIVE_LAYERS] valid=%d evaluated=%d "
                    "corrected_layers_skipped=%d axis_terms=%llu low_terms=%llu "
                    "published=0\n",
                    int(native_layers_valid),
                    native_layers_checked,
                    native_corrected_layers_skipped,
                    static_cast<unsigned long long>(native_axis_terms),
                    static_cast<unsigned long long>(native_low_terms));
      }
      if (!native_layers_valid) {
        BKE_modifier_set_error(object, &mmd->modifier,
                               "Cannot subdivide: native detached layer evaluation failed");
        return;
      }
    }
    /* The bilinear pilot is diagnostic, not a valid correction-aware rebase.
     * Do not allocate potentially hundreds of MiB on every normal
     * compensated Subdivide attempt. Explicitly opt in for development. */
    const char *pilot_env = BLI_getenv("BLENDER_SUBCORR_HIGH_PILOT");
    const bool run_high_pilot = pilot_env && pilot_env[0] == '1' &&
                                pilot_env[1] == '\0';
    if (!run_high_pilot) {
      if (verify02_trace) {
        std::printf("[SUBCORR02_HIGH_PILOT] skipped=1 reason=opt_in_required\n");
      }
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide compensated Sculpt Layers: native correction rebase required");
      return;
    }
    /* SUB-CORR02-A2b: prepare an independently owned target-grid directory.
     * This is a bounded allocation pilot, not yet a geometric rebase: target
     * samples are intentionally left unpopulated and must never be published.
     * Avoid multiplying large sample counts before checking the byte budget. */
    constexpr uint64_t pilot_limit_bytes = uint64_t(256) * 1024 * 1024;
    const uint64_t bytes_per_grid = target_samples * sizeof(float[3]);
    const bool pilot_budget_valid =
        bytes_per_grid > 0 && total_high_samples <= pilot_limit_bytes / sizeof(float[3]);
    if (!pilot_budget_valid) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: correction target pilot exceeds memory limit");
      return;
    }
    struct TargetHighGrid {
      int level;
      std::vector<float> samples;
    };
    std::vector<TargetHighGrid> target_high_grids;
    try {
      target_high_grids.reserve(high_snapshots.size());
      for (size_t corner = 0; corner < high_snapshots.size(); ++corner) {
        TargetHighGrid grid;
        grid.level = top_level;
        grid.samples.resize(size_t(target_samples) * 3);
        target_high_grids.push_back(std::move(grid));
      }
    }
    catch (const std::bad_alloc &) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: insufficient memory for detached target High grids");
      return;
    }
    bool target_high_storage_valid = target_high_grids.size() == high_snapshots.size();
    for (const TargetHighGrid &grid : target_high_grids) {
      target_high_storage_valid &= grid.level == top_level &&
                                   grid.samples.size() == size_t(target_samples) * 3;
    }
    if (verify02_trace) {
      std::printf("[SUBCORR02_TARGET_HIGH_ALLOC] valid=%d grids=%llu bytes=%llu\n",
                  int(target_high_storage_valid),
                  static_cast<unsigned long long>(target_high_grids.size()),
                  static_cast<unsigned long long>(total_high_samples * sizeof(float[3])));
    }
    if (!target_high_storage_valid) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: invalid detached target High allocation");
      return;
    }
    /* SUB-CORR02-A2c: detached bilinear High sampling pilot.
     * Interpolate each corner grid in its local parameter domain. This is
     * NOT a Catmull-Clark correction-aware rebase, does not reconcile shared
     * boundaries, and must not be published to the live mesh. */
    bool high_sampling_valid = true;
    for (size_t corner = 0; high_sampling_valid && corner < high_snapshots.size(); ++corner) {
      const HighSnapshot &source = high_snapshots[corner];
      TargetHighGrid &target = target_high_grids[corner];
      const size_t source_side = (size_t(1) << (source.level - 1)) + 1;
      const size_t destination_side = size_t(target_side);
      high_sampling_valid = source.samples.size() == source_side * source_side * 3 &&
                            target.samples.size() == destination_side * destination_side * 3;
      if (!high_sampling_valid) {
        break;
      }
      for (size_t y = 0; y < destination_side; ++y) {
        const size_t y_numerator = y * (source_side - 1);
        const size_t y0 = y_numerator / (destination_side - 1);
        const size_t y1 = std::min(y0 + 1, source_side - 1);
        const double fy = double(y_numerator % (destination_side - 1)) /
                          double(destination_side - 1);
        for (size_t x = 0; x < destination_side; ++x) {
          const size_t x_numerator = x * (source_side - 1);
          const size_t x0 = x_numerator / (destination_side - 1);
          const size_t x1 = std::min(x0 + 1, source_side - 1);
          const double fx = double(x_numerator % (destination_side - 1)) /
                            double(destination_side - 1);
          const size_t dst = (y * destination_side + x) * 3;
          for (size_t component = 0; component < 3; ++component) {
            const double a = source.samples[(y0 * source_side + x0) * 3 + component];
            const double b = source.samples[(y0 * source_side + x1) * 3 + component];
            const double d = source.samples[(y1 * source_side + x0) * 3 + component];
            const double e = source.samples[(y1 * source_side + x1) * 3 + component];
            /* Non-finite source displacement cannot be used to establish a
             * valid detached High candidate. Reject before storing it. */
            if (!std::isfinite(a) || !std::isfinite(b) ||
                !std::isfinite(d) || !std::isfinite(e))
            {
              high_sampling_valid = false;
              break;
            }
            const double interpolated =
                (1.0 - fy) * ((1.0 - fx) * a + fx * b) +
                fy * ((1.0 - fx) * d + fx * e);
            if (!std::isfinite(interpolated) ||
                std::abs(interpolated) > std::numeric_limits<float>::max())
            {
              high_sampling_valid = false;
              break;
            }
            target.samples[dst + component] = float(interpolated);
          }
          if (!high_sampling_valid) {
            break;
          }
        }
        if (!high_sampling_valid) {
          break;
        }
      }
    }
    if (verify02_trace) {
      std::printf("[SUBCORR02_HIGH_SAMPLE_PILOT] valid=%d grids=%llu method=bilinear "
                  "published=0\n",
                  int(high_sampling_valid),
                  static_cast<unsigned long long>(target_high_grids.size()));
    }
    if (!high_sampling_valid) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: invalid detached High sampling pilot");
      return;
    }
    /* SUB-CORR02-A2d: the bilinear pilot must reproduce every source
     * lattice sample at its exact integer position in the target grid.
     * This checks the sampler only; it does not certify geometric rebase,
     * inter-grid seams, or corrected Axis/Low reconstruction. */
    bool inherited_samples_valid = high_sampling_valid;
    uint64_t inherited_samples_checked = 0;
    for (size_t corner = 0;
         inherited_samples_valid && corner < high_snapshots.size();
         ++corner)
    {
      const HighSnapshot &source = high_snapshots[corner];
      const TargetHighGrid &target = target_high_grids[corner];
      const size_t source_side = (size_t(1) << (source.level - 1)) + 1;
      const size_t destination_side = size_t(target_side);
      const size_t source_intervals = source_side - 1;
      const size_t destination_intervals = destination_side - 1;
      inherited_samples_valid = source_intervals != 0 &&
                                destination_intervals % source_intervals == 0;
      if (!inherited_samples_valid) {
        break;
      }
      const size_t stride = destination_intervals / source_intervals;
      for (size_t y = 0; inherited_samples_valid && y < source_side; ++y) {
        for (size_t x = 0; inherited_samples_valid && x < source_side; ++x) {
          const size_t src_offset = (y * source_side + x) * 3;
          const size_t dst_offset = ((y * stride) * destination_side + x * stride) * 3;
          for (size_t component = 0; component < 3; ++component) {
            /* The interpolation at integer source positions is exact by
             * construction, including signed zero; compare values rather
             * than float representations after conversion. */
            inherited_samples_valid &= target.samples[dst_offset + component] ==
                                       source.samples[src_offset + component];
          }
          ++inherited_samples_checked;
        }
      }
    }
    if (verify02_trace) {
      std::printf("[SUBCORR02_INHERITED_HIGH] valid=%d samples_checked=%llu "
                  "published=0\n",
                  int(inherited_samples_valid),
                  static_cast<unsigned long long>(inherited_samples_checked));
    }
    if (!inherited_samples_valid) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: inherited High samples changed in detached pilot");
      return;
    }
    /* SUB-CORR02-A2e: verify that every target-grid boundary is a
     * deterministic resample of its own source boundary. This does not
     * establish agreement between adjacent face corners: orientation and
     * topology-aware seam reconciliation belong to the native rebase. */
    bool boundary_resampling_valid = true;
    uint64_t boundary_samples_checked = 0;
    for (size_t corner = 0; boundary_resampling_valid && corner < high_snapshots.size(); ++corner) {
      const HighSnapshot &source = high_snapshots[corner];
      const TargetHighGrid &target = target_high_grids[corner];
      const size_t source_side = (size_t(1) << (source.level - 1)) + 1;
      const size_t destination_side = size_t(target_side);
      for (size_t t = 0; boundary_resampling_valid && t < destination_side; ++t) {
        const size_t numerator = t * (source_side - 1);
        const size_t i0 = numerator / (destination_side - 1);
        const size_t i1 = std::min(i0 + 1, source_side - 1);
        const double f = double(numerator % (destination_side - 1)) /
                         double(destination_side - 1);
        for (int edge = 0; boundary_resampling_valid && edge < 4; ++edge) {
          const size_t sx0 = edge == 0 ? i0 : edge == 1 ? source_side - 1 :
                             edge == 2 ? i0 : 0;
          const size_t sy0 = edge == 0 ? 0 : edge == 1 ? i0 :
                             edge == 2 ? source_side - 1 : i0;
          const size_t sx1 = edge == 0 ? i1 : edge == 1 ? source_side - 1 :
                             edge == 2 ? i1 : 0;
          const size_t sy1 = edge == 0 ? 0 : edge == 1 ? i1 :
                             edge == 2 ? source_side - 1 : i1;
          const size_t dx = edge == 0 ? t : edge == 1 ? destination_side - 1 :
                            edge == 2 ? t : 0;
          const size_t dy = edge == 0 ? 0 : edge == 1 ? t :
                            edge == 2 ? destination_side - 1 : t;
          for (size_t component = 0; component < 3; ++component) {
            const double v0 = source.samples[(sy0 * source_side + sx0) * 3 + component];
            const double v1 = source.samples[(sy1 * source_side + sx1) * 3 + component];
            const float expected = float((1.0 - f) * v0 + f * v1);
            const float actual =
                target.samples[(dy * destination_side + dx) * 3 + component];
            /* The 2D interpolation and the edge-only interpolation have
             * different floating-point operation orders. Compare with a
             * scale-aware tolerance rather than requiring identical bits. */
            const double tolerance = 1.0e-6 *
                                     std::max(1.0, std::max(std::abs(double(expected)),
                                                             std::abs(double(actual))));
            boundary_resampling_valid &= std::isfinite(expected) &&
                                         std::isfinite(actual) &&
                                         std::abs(double(expected) - double(actual)) <= tolerance;
          }
          ++boundary_samples_checked;
        }
      }
    }
    if (verify02_trace) {
      std::printf("[SUBCORR02_BOUNDARY_PILOT] valid=%d checked=%llu topology_seams=unverified\n",
                  int(boundary_resampling_valid),
                  static_cast<unsigned long long>(boundary_samples_checked));
    }
    if (!boundary_resampling_valid) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: detached High boundary resampling mismatch");
      return;
    }
    /* SUB-CORR02-A1: qualify the read-only mesh candidate against the
     * independent High witness before any rebase is permitted. Copy-for-eval
     * may share backing pages: byte equality is required, not ownership. */
    const MDisps *candidate_high = static_cast<const MDisps *>(
        CustomData_get_layer(&candidate_mesh->corner_data, CD_MDISPS));
    bool candidate_high_valid = candidate_high != nullptr &&
                                candidate_mesh->corners_num == mesh->corners_num &&
                                high_snapshots.size() == size_t(mesh->corners_num);
    for (int corner = 0; candidate_high_valid && corner < mesh->corners_num; ++corner) {
      const HighSnapshot &witness = high_snapshots[corner];
      const MDisps &grid = candidate_high[corner];
      candidate_high_valid = grid.level == witness.level &&
                             grid.totdisp == witness.count &&
                             (witness.samples.empty() ||
                              (grid.disps &&
                               std::memcmp(grid.disps,
                                           witness.samples.data(),
                                           witness.samples.size() * sizeof(float)) == 0));
    }
    if (verify02_trace) {
      std::printf("[SUBCORR02_CANDIDATE_HIGH] valid=%d corners=%d requested_level=%d\n",
                  int(candidate_high_valid),
                  candidate_mesh->corners_num,
                  top_level);
    }
    if (!candidate_high_valid) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: detached candidate High does not match source");
      return;
    }
    if (verify02_trace) {
      std::printf("[SUBCORR_VERIFY02_REFUSED] old_level=%d current_level=%d "
                  "compensated=%d reason=rebase_required\n",
                  verify02_before_level,
                  mmd->totlvl,
                  int(verify02_compensated));
    }
    /* VERIFY02-D: compare live payload bytes with the detached snapshots
     * immediately before fail-closed. This checks staging did not mutate the
     * source; it does not certify Undo/Redo or the unimplemented rebase. */
    bool source_unchanged = mmd->totlvl == verify02_before_level &&
                            mmd->sculpt_layers.count() == int(correction_snapshots.size()) &&
                            mmd->sculpt_corner_ids_num == int(corner_identity_snapshot.size()) &&
                            mmd->sculpt_corner_ids != nullptr &&
                            std::memcmp(mmd->sculpt_corner_ids,
                                        corner_identity_snapshot.data(),
                                        corner_identity_snapshot.size() * sizeof(int)) == 0;
    const MDisps *current_high = static_cast<const MDisps *>(
        CustomData_get_layer(&mesh->corner_data, CD_MDISPS));
    source_unchanged &= current_high != nullptr &&
                        high_snapshots.size() == size_t(mesh->corners_num);
    for (int corner = 0; source_unchanged && corner < mesh->corners_num; ++corner) {
      const HighSnapshot &snapshot = high_snapshots[corner];
      const MDisps &grid = current_high[corner];
      source_unchanged = grid.level == snapshot.level && grid.totdisp == snapshot.count &&
                         (snapshot.samples.empty() ||
                          (grid.disps && std::memcmp(grid.disps,
                                                    snapshot.samples.data(),
                                                    snapshot.samples.size() * sizeof(float)) == 0));
    }
    int verify02_check_layer = 0;
    for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
      if (!source_unchanged) {
        break;
      }
      const CorrectionSnapshot &snapshot = correction_snapshots[verify02_check_layer++];
      source_unchanged = layer.grids_num == int(snapshot.high_pages.size()) &&
                         size_t(layer.axis_stage_num) * sizeof(*layer.axis_stage) ==
                             snapshot.axis.size() &&
                         size_t(layer.residual_stage_num) * sizeof(*layer.residual_stage) ==
                             snapshot.low.size() &&
                         (snapshot.axis.empty() ||
                          (layer.axis_stage &&
                           std::memcmp(layer.axis_stage, snapshot.axis.data(),
                                       snapshot.axis.size()) == 0)) &&
                         (snapshot.low.empty() ||
                          (layer.residual_stage &&
                           std::memcmp(layer.residual_stage, snapshot.low.data(),
                                       snapshot.low.size()) == 0));
      for (int corner = 0; source_unchanged && corner < layer.grids_num; ++corner) {
        const MDisps &grid = layer.disps[corner];
        const std::vector<float> &page = snapshot.high_pages[corner];
        source_unchanged = grid.totdisp == snapshot.high_counts[corner] &&
                           grid.level == snapshot.high_levels[corner] &&
                           (page.empty() ||
                            (grid.disps && std::memcmp(grid.disps, page.data(),
                                                       page.size() * sizeof(float)) == 0));
      }
    }
    if (verify02_trace) {
      std::printf("[SUBCORR_VERIFY02_ROLLBACK_WITNESS] unchanged=%d old_level=%d "
                  "current_level=%d checked_layers=%d\n",
                  int(source_unchanged),
                  verify02_before_level,
                  mmd->totlvl,
                  verify02_check_layer);
    }
    if (!source_unchanged) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: correction source changed during staging");
      return;
    }
    BKE_modifier_set_error(object, &mmd->modifier,
                           "Cannot subdivide compensated Sculpt Layers: correction-aware rebase required");
    return;
  }

  /* Publish before initializing HR companion masters or remapping/allocating
   * layer storage. Never try to flush an old CCG against a new level. */
  if (!multires_flush_sculpt_updates(object)) {
    BKE_modifier_set_error(object, &mmd->modifier,
                           "Cannot subdivide: pending Sculpt publication failed");
    return;
  }

  MultiresSubdivisionFaceSets face_sets;
  const auto prepare_face_sets = [&]() {
    if (!face_sets.prepare(*mmd, *mesh, top_level)) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot subdivide: invalid high-resolution Face Set master");
      return false;
    }
    return true;
  };

  if (mmd->totlvl == 0 && !mmd->sculpt_layers.is_empty()) {
    if (!bke::multires_layers::commit(*object)) {
      BKE_modifier_set_error(object, &mmd->modifier, "Cannot preserve L0 layers during subdivision");
      return;
    }
    if (!prepare_face_sets()) {
      return;
    }
    MultiresL0SubdivisionLayers staged_layers;
    if (!staged_layers.prepare(*mmd, *mesh, top_level)) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Cannot stage L0 Sculpt Layer grid directories");
      return;
    }
    MultiresModifierData staged_binding{};
    BLI_SCOPED_DEFER([&]() { MEM_SAFE_DELETE(staged_binding.sculpt_corner_ids); });
    multiresModifier_subdivide_to_level_base(object, mmd, top_level, mode, &staged_binding);
    if (mmd->totlvl == top_level) {
      mesh->runtime->multires_master_writes.before_layout_change();
      face_sets.publish(*mmd, *mesh, top_level);
      staged_layers.publish();
      std::swap(mmd->sculpt_corner_ids, staged_binding.sculpt_corner_ids);
      std::swap(mmd->sculpt_corner_ids_num, staged_binding.sculpt_corner_ids_num);
    }
    return;
  }
  if (mmd->sculpt_layers.is_empty()) {
    if (!prepare_face_sets()) {
      return;
    }
    multiresModifier_subdivide_to_level_base(object, mmd, top_level, mode);
    if (mmd->totlvl == top_level) {
      face_sets.publish(*mmd, *mesh, top_level);
    }
    return;
  }
  if (!bke::multires_layers::remap_after_topology_edit(*mmd, *mesh)) {
    BKE_modifier_set_error(object, &mmd->modifier,
                           "Cannot preserve Sculpt Layers: invalid corner storage binding; legacy non-canonical IDs require an Edit round-trip");
    return;
  }
  if (top_level > 13 || ID_REAL_USERS(&mesh->id) > 1 ||
      !bke::multires_layers::compatible(*mmd, *mesh) ||
      !bke::multires_layers::commit(*object))
  {
    BKE_modifier_set_error(object, &mmd->modifier,
                           "Cannot subdivide: sculpt layer grids or pending edits are invalid");
    return;
  }

  if (!multires_subdivide_source_storage_valid(*mmd, *mesh) ||
      !multires_subdivide_mask_storage_valid(*mesh)) {
    BKE_modifier_set_error(object, &mmd->modifier,
                           "Cannot subdivide: invalid allocated Sculpt Layer, base or Mask extent");
    return;
  }
  if (!prepare_face_sets()) {
    return;
  }

  const char *compact_env = BLI_getenv("BLENDER_SCULPT_SUBDIVIDE_COMPACT");
  if (compact_env && compact_env[0] == '1' && compact_env[1] == '\0') {
    if (!multires_subdivide_compact_layers(object, mmd, top_level, mode)) {
      BKE_modifier_set_error(object, &mmd->modifier,
                             "Compact Sculpt Layer subdivision failed; original grids retained");
    }
    else {
      face_sets.publish(*mmd, *mesh, top_level);
    }
    return;
  }

  /* Do not materialize live zero grids before staging. The legacy global
   * solver still evaluates every unit-layer surface, including contributions
   * propagated across grid boundaries. Its previous +0.0f operation for
   * absent grids is reproduced in detached scratch (signed-zero parity). */
  const char *sparse_env = BLI_getenv("BLENDER_SCULPT_EMPTY_LAYER_SUBDIVIDE");
  const bool keep_empty = sparse_env != nullptr && sparse_env[0] == '1' && sparse_env[1] == '\0';
  std::vector<MultiresSculptLayer *> empty_layers;
  for (MultiresSculptLayer &layer : mmd->sculpt_layers) {
    if (keep_empty && multires_layer_can_keep_empty_subdivide(layer)) {
      empty_layers.push_back(&layer);
      continue;
    }
  }

  std::vector<std::pair<MultiresSculptLayer *, Mesh *>> surfaces;
  surfaces.reserve(mmd->sculpt_layers.count());
  Mesh *base = multires_subdivide_layer_surface(object, *mmd, nullptr, top_level, mode);
  BLI_SCOPED_DEFER([&]() {
    if (base) { BKE_id_free(nullptr, base); }
    for (const auto &entry : surfaces) {
      if (entry.second) { BKE_id_free(nullptr, entry.second); }
    }
  });
  bool valid = base != nullptr;
  for (MultiresSculptLayer &layer : mmd->sculpt_layers) {
    if (std::find(empty_layers.begin(), empty_layers.end(), &layer) != empty_layers.end()) {
      continue;
    }
    if (!valid) {
      break;
    }
    Mesh *surface = multires_subdivide_layer_surface(
        object, *mmd, &layer, top_level, mode, nullptr, {}, true);
    surfaces.emplace_back(&layer, surface);
    valid = surface != nullptr;
  }
  const MDisps *base_grids = base ? static_cast<const MDisps *>(
      CustomData_get_layer(&base->corner_data, CD_MDISPS)) : nullptr;
  std::vector<std::pair<MultiresSculptLayer *, MDisps *>> ready_layers;
  ready_layers.reserve(surfaces.size());
  for (const auto &[layer, surface] : surfaces) {
    if (!valid) {
      break;
    }
    MDisps *grids = static_cast<MDisps *>(CustomData_get_layer_for_write(
        &surface->corner_data, CD_MDISPS, surface->corners_num));
    valid = multires_stage_subdivided_layer(
        *layer, base_grids, grids, mesh->corners_num, top_level, true);
    if (valid && mode == MultiresSubdivideModeType::CatmullClark &&
        multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_PRESERVE_RETAINED")) {
      valid = multires_restore_retained_layer_deltas(*layer, grids, mesh->corners_num, top_level);
    }
    if (valid) {
      multires_subdivide_trace_grids_audit17(
          "delta", "layer", grids, mesh->corners_num, top_level);
      ready_layers.emplace_back(layer, grids);
    }
  }
  valid = valid && multires_force_sculpt_rebuild(object);
  MultiresSubdivisionWriteTargets targets;
  valid = valid && !multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_BASE_REJECT_STAGED") &&
          targets.prepare(*mesh, *base);
  if (valid) {
    /* before_layout_change() was recorded by targets.prepare(). */
    for (MultiresSculptLayer *layer : empty_layers) {
      bke::multires_layers::weight_hot_delta_cache_invalidate(layer);
      multires_publish_empty_subdivided_layer(*layer, top_level);
    }
    if (BLI_getenv("BLENDER_LAYER_RESP_TRACE")) {
      std::printf("[LAYER_EMPTY_SUBDIVIDE] skipped=%d grids=%d old_level=%d new_level=%d\n",
                  int(empty_layers.size()), mesh->corners_num, mmd->totlvl, top_level);
    }
    for (const auto &[layer, grids] : ready_layers) {
      bke::multires_layers::weight_hot_delta_cache_invalidate(layer);
      multires_publish_subdivided_layer(*layer, grids, top_level);
    }
    targets.publish(mesh->corners_num);
    multires_set_tot_level(object, mmd, top_level);
    face_sets.publish(*mmd, *mesh, top_level);
    mmd->sculpt_layer_recording = 0;
  }
  else {
    BKE_modifier_set_error(object, &mmd->modifier,
                           "Sculpt Layer subdivision failed; original grids retained");
  }
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Apply base
 * \{ */

static bke::multires_layers::conform::Frame multires_conform_frame(
    const MultiresReshapeContext &context, const GridCoord &coord)
{
  float3 position;
  float3x3 tangent;
  multires_reshape_evaluate_base_mesh_limit_at_grid(&context, &coord, position, tangent);
  bke::multires_layers::conform::Frame frame{};
  for (int r = 0; r < 3; r++) {
    frame.origin[r] = position[r];
    for (int c = 0; c < 3; c++) {
      frame.axes[r][c] = tangent[c][r];
    }
  }
  return frame;
}

const char *multiresModifier_rebaseAfterSeparate(Object *source,
                                                 MultiresModifierData *source_mmd,
                                                 Object *destination,
                                                 MultiresModifierData *destination_mmd)
{
  using namespace bke::multires_layers::conform;
  if (!source || !source_mmd || !destination || !destination_mmd) {
    return "Missing Multires separation source or destination";
  }
  Mesh *source_mesh = id_cast<Mesh *>(source->data);
  Mesh *destination_mesh = id_cast<Mesh *>(destination->data);
  if (!source_mesh || !destination_mesh || source_mmd->totlvl <= 0 || source_mmd->totlvl > 13 ||
      source_mmd->totlvl != destination_mmd->totlvl)
  {
    return "Incompatible Multires separation levels";
  }

  if (bke::multires_layers::correction_stage_present(*source_mmd) ||
      bke::multires_layers::correction_stage_present(*destination_mmd))
  {
    return "Compensated Multires separation requires a correction-aware rebase";
  }
  if (destination_mesh->corners_num == 0) {
    return nullptr;
  }

  const bke::AttributeReader<int> source_ids_reader = source_mesh->attributes().lookup<int>(
      bke::multires_layers::corner_id_attribute, bke::AttrDomain::Corner);
  const bke::AttributeReader<int> destination_ids_reader =
      destination_mesh->attributes().lookup<int>(bke::multires_layers::corner_id_attribute,
                                                 bke::AttrDomain::Corner);
  if (!source_ids_reader || !destination_ids_reader) {
    return "Missing stable corner identities after Multires separation";
  }
  const VArraySpan<int> source_ids(source_ids_reader.varray);
  const VArraySpan<int> destination_ids(destination_ids_reader.varray);
  if (source_ids.size() != source_mesh->corners_num ||
      destination_ids.size() != destination_mesh->corners_num)
  {
    return "Invalid stable corner identities after Multires separation";
  }

  std::unordered_map<int, int> source_corner_by_id;
  source_corner_by_id.reserve(source_ids.size());
  for (const int corner : source_ids.index_range()) {
    if (source_ids[corner] <= 0 || !source_corner_by_id.emplace(source_ids[corner], corner).second) {
      return "Ambiguous source corner identities after Multires separation";
    }
  }
  Array<int> destination_to_source(destination_mesh->corners_num, -1);
  Array<bool> used_source_corners(source_mesh->corners_num, false);
  for (const int corner : destination_ids.index_range()) {
    const auto found = source_corner_by_id.find(destination_ids[corner]);
    if (found == source_corner_by_id.end()) {
      return "Separated Multires corner has no source identity";
    }
    if (used_source_corners[found->second]) {
      return "Duplicate separated Multires corner identity";
    }
    used_source_corners[found->second] = true;
    destination_to_source[corner] = found->second;
  }

  MultiresModifierData source_evaluator = dna::shallow_copy(*source_mmd);
  source_evaluator.sculpt_layers = {};
  MultiresModifierData destination_evaluator = dna::shallow_copy(*destination_mmd);
  destination_evaluator.sculpt_layers = {};
  MultiresReshapeContext source_context;
  if (!multires_reshape_context_create_from_modifier(
          &source_context, source, &source_evaluator, source_mmd->totlvl))
  {
    return "Could not evaluate source Multires tangent frames";
  }
  BLI_SCOPED_DEFER([&]() { multires_reshape_context_free(&source_context); });
  MultiresReshapeContext destination_context;
  if (!multires_reshape_context_create_from_modifier(
          &destination_context, destination, &destination_evaluator, destination_mmd->totlvl))
  {
    return "Could not evaluate separated Multires tangent frames";
  }
  BLI_SCOPED_DEFER([&]() { multires_reshape_context_free(&destination_context); });

  const int side = bke::subdiv::grid_size_from_level(destination_mmd->totlvl);
  const int area = side * side;
  MDisps *destination_base = static_cast<MDisps *>(CustomData_get_layer_for_write(
      &destination_mesh->corner_data, CD_MDISPS, destination_mesh->corners_num));
  if (!destination_base ||
      MEM_allocN_len(destination_base) < size_t(destination_mesh->corners_num) * sizeof(MDisps))
  {
    return "Separated mesh has no native Multires displacement";
  }
  for (const int corner : destination_to_source.index_range()) {
    if (destination_base[corner].level != destination_mmd->totlvl ||
        destination_base[corner].totdisp != area || !destination_base[corner].disps ||
        MEM_allocN_len(destination_base[corner].disps) < size_t(area) * sizeof(float[3]))
    {
      return "Separated mesh has invalid native Multires grids";
    }
  }
  for (const MultiresSculptLayer &layer : destination_mmd->sculpt_layers) {
    if (layer.grids_num != destination_mesh->corners_num || !layer.disps ||
        layer.level != destination_mmd->totlvl ||
        MEM_allocN_len(layer.disps) < size_t(layer.grids_num) * sizeof(MDisps))
    {
      return "Separated mesh has invalid Sculpt Layer grids";
    }
    for (const int corner : destination_to_source.index_range()) {
      const MDisps &grid = layer.disps[corner];
      if (grid.disps && (grid.level != destination_mmd->totlvl || grid.totdisp != area ||
                         MEM_allocN_len(grid.disps) < size_t(area) * sizeof(float[3])))
      {
        return "Separated mesh has invalid Sculpt Layer sample extent";
      }
    }
  }

  /* Both contexts evaluate the undisplaced base limit surface. Validate
   * the numerical transformation of every sample before writing any of
   * them. Re-evaluate the same immutable frames in the publication pass;
   * this avoids a second dense copy of the complete layer stack.
   * This is a local payload dry-run, not a topology rollback. */
  for (const bool publish : {false, true}) {
    for (const int destination_corner : destination_to_source.index_range()) {
      const int source_corner = destination_to_source[destination_corner];
      for (int y = 0; y < side; y++) {
        for (int x = 0; x < side; x++) {
          const int sample = y * side + x;
          const float u = side == 1 ? 0.0f : float(x) / float(side - 1);
          const float v = side == 1 ? 0.0f : float(y) / float(side - 1);
          const Frame before = multires_conform_frame(source_context, {source_corner, u, v});
          const Frame after = multires_conform_frame(
              destination_context, {destination_corner, u, v});
          Mapping mapping;
          if (!make_mapping(before, after, mapping)) {
            return "Degenerate tangent frame at separated Multires boundary";
          }
          float rebased[3];
          float *native_sample = destination_base[destination_corner].disps[sample];
          if (!rebase(mapping, native_sample, true, rebased) ||
              !preserves(before, after, native_sample, rebased, true))
          {
            return "Native Multires preservation failed after separation";
          }
          if (publish) {
            std::copy_n(rebased, 3, native_sample);
          }

          for (MultiresSculptLayer &layer : destination_mmd->sculpt_layers) {
            MDisps &grid = layer.disps[destination_corner];
            if (!grid.disps) {
              continue;
            }
            float *layer_sample = grid.disps[sample];
            if (!rebase(mapping, layer_sample, false, rebased) ||
                !preserves(before, after, layer_sample, rebased, false))
            {
              return "Sculpt Layer preservation failed after separation";
            }
            if (publish) {
              std::copy_n(rebased, 3, layer_sample);
            }
          }
        }
      }
    }
  }
  destination_mesh->tag_positions_changed();
  return nullptr;
}

/* SEP09G5: the native correction solver owns only newly allocated lanes.
 * The detached High graph remains owned by its caller. Journal at the
 * allocation site, before attaching a lane. On refusal, remove only the
 * installed lanes, then release the proven allocations without traversing
 * the rest of the modifier graph. Evaluators are scoped inside this guard. */
class SeparateSolverStageGuard {
  bke::multires_layer_residual::SeparateOwnedPages protected_pages_;
  bke::multires_layer_residual::SeparateAllocationLedger &ledger_;
  MultiresModifierData &child_;
  std::array<void *, 8> lanes_{};
  bool committed_ = false;
  size_t installed_ = 0;
  size_t fail_after_ = 0;

 public:
  SeparateSolverStageGuard(MultiresModifierData &child,
                           bke::multires_layer_residual::SeparateAllocationLedger &ledger)
      : ledger_(ledger), child_(child)
  {
    const char *flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_SOLVER_FAIL_AFTER");
    if (flag && flag[0]) {
      char *end = nullptr;
      const unsigned long count = std::strtoul(flag, &end, 10);
      if (end != flag && *end == '\0' && count >= 1 && count <= 1000000) {
        fail_after_ = size_t(count);
      }
    }
  }

  bool admit(const Mesh &source_mesh, const MultiresModifierData &source, const Mesh &child_mesh)
  {
    for (const MultiresSculptLayer &layer : child_.sculpt_layers) {
      if (layer.axis_stage || layer.axis_stage_num || layer.residual_stage || layer.residual_stage_num) {
        return false;
      }
    }
    return bke::multires_layers::separate_source_ownership_valid(source_mesh, source, &protected_pages_) &&
           bke::multires_layers::separate_source_ownership_valid(child_mesh, child_, &protected_pages_);
  }

  template<typename T>
  bool install(T *&slot, int &count, const Span<T> values, const char *name)
  {
    if (slot || count || values.is_empty() || values.size() > std::numeric_limits<int>::max() ||
        installed_ >= lanes_.size()) {
      return false;
    }
    T *allocation = MEM_new_array<T>(values.size(), name);
    if (!allocation) return false;
    if (!ledger_.track_fresh(allocation,
                             [](void *p) noexcept { MEM_delete(static_cast<T *>(p)); },
                             protected_pages_))
    {
      if (!protected_pages_.contains(allocation) && !ledger_.contains(allocation)) {
        MEM_delete(allocation);
      }
      return false;
    }
    /* Deliberate failure after registration and before descriptor attachment. */
    lanes_[installed_++] = allocation;
    if (installed_ == fail_after_) {
      std::fprintf(stderr, "[BSE_SEPARATE] solver_fault_after=%zu publish=0\n", installed_);
      return false;
    }
    std::copy(values.begin(), values.end(), allocation);
    slot = allocation;
    count = int(values.size());
    return true;
  }

  void commit() noexcept
  {
    committed_ = true; /* The pair-wide ledger retains these lanes. */
  }

  ~SeparateSolverStageGuard()
  {
    if (committed_ || installed_ == 0) return;
    const auto owns = [&](const void *p) {
      return p && std::find(lanes_.begin(), lanes_.begin() + installed_, p) !=
                      lanes_.begin() + installed_;
    };
    for (MultiresSculptLayer &layer : child_.sculpt_layers) {
      if (owns(layer.axis_stage)) {
        layer.axis_stage = nullptr;
        layer.axis_stage_num = 0;
      }
      if (owns(layer.residual_stage)) {
        layer.residual_stage = nullptr;
        layer.residual_stage_num = 0;
      }
    }
    for (size_t i = 0; i < installed_; i++) {
      ledger_.dispose(lanes_[i]);
    }
  }
};

bool bke::multires_layers::separate_corrected_carry_probe(
    const Mesh &source_mesh,
    const MultiresModifierData &source,
    const Mesh &child_mesh,
    MultiresModifierData &child,
    const std::vector<multires_layer_residual::SeparateLayerPlan> &plans,
    const bool first,
    multires_layer_residual::SeparateAllocationLedger &ledger)
try
{
  namespace storage = multires_layer_residual;
  namespace response = multires_corrections::symmetry;
  using namespace bke::subdiv;
  const int level = source.totlvl;
  const int count = source.sculpt_layers.count();
  if (level < 2 || level > 9 || child.totlvl != level || count < 1 || count > 4 ||
      child.sculpt_layers.count() != count || plans.empty() ||
      source.sculpt_displacement_enabled || child.sculpt_displacement_enabled ||
      source.sculpt_shrinkwrap_enabled || child.sculpt_shrinkwrap_enabled ||
      correction_stage_present(child) || !compatible(child, child_mesh))
    return false;
  const int side = grid_size_from_level(level), area = side * side;
  if (int64_t(source_mesh.corners_num) * area > 131072 ||
      child_mesh.corners_num <= 0 ||
      int64_t(child_mesh.corners_num) * area > 131072)
    return false;
  const auto si = inspect_storage(source, source_mesh, true);
  const auto ci = inspect_storage(child, child_mesh, true);
  if (si.rejected || ci.rejected || si.binding != multires_owner::Binding::Matched ||
      ci.binding != multires_owner::Binding::Matched)
    return false;
  std::unordered_map<int, int> old_grids, child_grids;
  for (int g = 0; g < source_mesh.corners_num; g++)
    if (!old_grids.emplace(source.sculpt_corner_ids[g], g).second) return false;
  std::vector<int> mapping;
  for (int g = 0; g < child_mesh.corners_num; g++) {
    const int id = child.sculpt_corner_ids[g];
    if (!old_grids.count(id) || !child_grids.emplace(id, g).second) return false;
    mapping.push_back(old_grids.at(id));
  }
  std::vector<const MultiresSculptLayer *> originals;
  std::vector<MultiresSculptLayer *> children;
  for (const auto &l : source.sculpt_layers) originals.push_back(&l);
  for (auto &l : child.sculpt_layers) children.push_back(&l);
  SeparateSolverStageGuard stage_guard(child, ledger);
  if (!stage_guard.admit(source_mesh, source, child_mesh)) return false;
  size_t used_plans = 0;
  for (int k = 0; k < count; k++) {
    const auto &old = *originals[k];
    auto &next = *children[k];
    if (old.sculpt_uid <= 0 || old.sculpt_uid != next.sculpt_uid ||
        old.flag != next.flag || old.strength != next.strength ||
        !std::isfinite(old.strength) || old.base_deltas || old.base_verts_num ||
        next.base_deltas || next.base_verts_num || !old.disps || !next.disps ||
        !axis_stage_valid(old) || !residual_stage_valid(old))
      return false;
    const auto plan = std::find_if(plans.begin(), plans.end(), [&](const auto &p) {
      return p.uid == old.sculpt_uid;
    });
    if (!correction_stage_present(old)) {
      if (plan != plans.end()) return false;
      continue;
    }
    if (plan == plans.end()) return false;
    used_plans++;
    const auto &prior = first ? plan->split.first : plan->split.second;
    Vector<MultiresLayerAxisStage> axis;
    Vector<MultiresLayerResidualStage> low;
    const auto high_matches = [&](int id, int sample, const float high[3]) {
      if (!old_grids.count(id) || !child_grids.count(id) || sample < 0 || sample >= area)
        return false;
      const auto &a = old.disps[old_grids.at(id)];
      const auto &b = next.disps[child_grids.at(id)];
      return a.disps && b.disps && a.disps != b.disps &&
             a.level == level && b.level == level && a.totdisp == area && b.totdisp == area &&
             MEM_allocN_len(a.disps) >= size_t(area) * sizeof(float[3]) &&
             MEM_allocN_len(b.disps) >= size_t(area) * sizeof(float[3]) &&
             std::memcmp(a.disps[sample], high, sizeof(float[3])) == 0 &&
             std::memcmp(b.disps[sample], high, sizeof(float[3])) == 0;
    };
    for (int i = 0; i < old.axis_stage_num; i++) {
      const auto &r = old.axis_stage[i];
      if (!child_grids.count(r.corner_id)) continue;
      storage::AxisRecord expected{old.sculpt_uid, r.corner_id, level, uint32_t(r.sample)};
      std::memcpy(expected.expected_high.data(), r.high, sizeof(r.high));
      std::memcpy(&expected.tangent_z, &r.tangent_z, sizeof(r.tangent_z));
      if (axis.size() >= int64_t(prior.axis.size()) ||
          !storage::same_axis_record(expected, prior.axis[axis.size()]) ||
          !high_matches(r.corner_id, r.sample, r.high))
        return false;
      axis.append(r);
    }
    for (int i = 0; i < old.residual_stage_num; i++) {
      const auto &r = old.residual_stage[i];
      if (!child_grids.count(r.corner_id)) continue;
      storage::Record expected{old.sculpt_uid, r.corner_id, level, uint32_t(r.sample)};
      std::memcpy(expected.expected_high.data(), r.high, sizeof(r.high));
      std::memcpy(expected.low.data(), r.low, sizeof(r.low));
      if (low.size() >= int64_t(prior.low.size()) ||
          !storage::same_record(expected, prior.low[low.size()]) ||
          !high_matches(r.corner_id, r.sample, r.high))
        return false;
      low.append(r);
    }
    if (axis.size() != int64_t(prior.axis.size()) || low.size() != int64_t(prior.low.size()))
      return false;
    /* Copy the two lanes independently. No evaluator is alive here.
     * An error later discards the entire detached child, not these terms
     * from the original owner. Changed High requires a different solver. */
    if (!axis.is_empty() &&
        !stage_guard.install(next.axis_stage, next.axis_stage_num, axis.as_span(), "Separate private Axis"))
    {
      return false;
    }
    if (!low.is_empty() &&
        !stage_guard.install(next.residual_stage, next.residual_stage_num, low.as_span(), "Separate private Low"))
    {
      return false;
    }
    if (!axis_stage_valid(next) || !residual_stage_valid(next)) return false;
  }
  if (used_plans != plans.size()) return false;

  using EvalOwner = std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)>;
  const auto evaluator = [](const Mesh &mesh, const MultiresModifierData &mmd) {
    Settings settings;
    BKE_multires_subdiv_settings_init(&settings, &mmd);
    EvalOwner eval(new_from_mesh(&settings, &mesh), bke::subdiv::free);
    if (eval) {
      displacement_attach_from_multires(eval.get(), &mesh, &mmd);
      if (!eval->displacement_evaluator ||
          (correction_stage_present(mmd) &&
           !displacement_bind_staged_corrections(*eval, mesh, mmd)) ||
          !eval_begin_from_mesh(eval.get(), &mesh, SUBDIV_EVALUATOR_TYPE_CPU))
        eval.reset();
    }
    return eval;
  };
  const auto old_faces = source_mesh.faces(), new_faces = child_mesh.faces();
  const Span<int> of = source_mesh.corner_to_face_map(), nf = child_mesh.corner_to_face_map();
  const auto coord = [&](Subdiv &subdiv, const OffsetIndices<int> faces,
                         const Span<int> grid_faces, int g, int i,
                         int &p, float &u, float &v) {
    if (!grid_faces.index_range().contains(g)) return false;
    const int f = grid_faces[g];
    const Span<int> offsets = face_ptex_offset_get(&subdiv);
    if (!faces.index_range().contains(f) || faces[f].size() != 4 ||
        !faces[f].contains(g) || offsets.size() != faces.size() + 1 ||
        offsets[f+1] - offsets[f] != 1) return false;
    p = offsets[f];
    const float inv = 1.0f / float(side - 1);
    rotate_grid_to_quad(g - faces[f].start(), (i % side)*inv, (i / side)*inv, &u, &v);
    return true;
  };
  const auto f3 = [](const float3 &v) { return response::F3{v.x, v.y, v.z}; };
  const auto exact_low = [](const response::D3 &a, const response::D3 &b) {
    return response::finite_vector(a) && response::finite_vector(b) &&
           std::memcmp(a.data(), b.data(), sizeof(double)*3) == 0;
  };

  /* Borrow payloads through private descriptor lists. Do not copy or
   * change live layer controls. Verify the current stack, all muted,
   * each layer omitted, and each isolated at +1 and -1. In every state
   * also compare with corrections disabled to expose the High-only lane.
   * This is a conservative finite witness, not arbitrary animation proof. */
  const auto verify = [&](int isolated, int omitted, float strength, bool plain) {
    MultiresModifierData old_view = dna::shallow_copy(source);
    MultiresModifierData new_view = dna::shallow_copy(child);
    old_view.sculpt_layers = {};
    new_view.sculpt_layers = {};
    std::vector<MultiresSculptLayer> ol(count), nl(count);
    for (int k = 0; k < count; k++) {
      ol[k] = *originals[k];
      nl[k] = *children[k];
      for (auto *l : {&ol[k], &nl[k]}) {
        l->next = l->prev = nullptr;
        if (isolated >= 0) {
          l->flag = k == isolated ? l->flag | MULTIRES_SCULPT_LAYER_VISIBLE :
                                   l->flag & ~MULTIRES_SCULPT_LAYER_VISIBLE;
          if (k == isolated) l->strength = strength;
        }
        if (omitted == k || omitted == count) l->flag &= ~MULTIRES_SCULPT_LAYER_VISIBLE;
        if (plain) {
          l->axis_stage = nullptr;
          l->axis_stage_num = 0;
          l->residual_stage = nullptr;
          l->residual_stage_num = 0;
        }
      }
      BLI_addtail(&old_view.sculpt_layers, &ol[k]);
      BLI_addtail(&new_view.sculpt_layers, &nl[k]);
    }
    auto before = evaluator(source_mesh, old_view);
    auto after = evaluator(child_mesh, new_view);
    if (!before || !after) return false;
    for (int ng = 0; ng < child_mesh.corners_num; ng++) {
      const int og = mapping[ng];
      for (int i = 0; i < area; i++) {
        int op, np;
        float ou, ov, nu, nv;
        if (!coord(*before, old_faces, of, og, i, op, ou, ov) ||
            !coord(*after, new_faces, nf, ng, i, np, nu, nv)) return false;
        float3 a, b, adu, adv, bdu, bdv, da, db;
        eval_limit_point_and_derivatives(before.get(), op, ou, ov, a, adu, adv);
        eval_limit_point_and_derivatives(after.get(), np, nu, nv, b, bdu, bdv);
        eval_displacement(before.get(), op, ou, ov, adu, adv, da);
        eval_displacement(after.get(), np, nu, nv, bdu, bdv, db);
        response::D3 al{}, bl{};
        if (!response::exact(f3(a), f3(b)) || !response::exact(f3(da), f3(db)) ||
            !eval_bound_multires_residual_rc2(before.get(), op, ou, ov, al) ||
            !eval_bound_multires_residual_rc2(after.get(), np, nu, nv, bl) ||
            !exact_low(al, bl) ||
            !response::exact(f3(eval_final_point(before.get(), op, ou, ov)),
                             f3(eval_final_point(after.get(), np, nu, nv))))
          return false;
      }
    }
    const SubdivToCCGSettings settings{2*side-1, true, false};
    auto oc = BKE_subdiv_to_ccg(*before.release(), settings, source_mesh, nullptr, false);
    auto nc = BKE_subdiv_to_ccg(*after.release(), settings, child_mesh, nullptr, false);
    if (!oc || !nc || oc->positions.size() != int64_t(source_mesh.corners_num)*area ||
        nc->positions.size() != int64_t(child_mesh.corners_num)*area) return false;
    for (int ng = 0; ng < child_mesh.corners_num; ng++)
      for (int i = 0; i < area; i++)
        if (!response::exact(f3(oc->positions[int64_t(mapping[ng])*area+i]),
                             f3(nc->positions[int64_t(ng)*area+i]))) return false;
    return true;
  };
  std::vector<storage::SeparateCarryWitness> witnesses;
  if (!storage::separate_carry_witnesses(count, witnesses)) return false;
  for (const auto &w : witnesses) {
    if (!verify(w.isolated, w.omitted, w.strength, w.plain)) return false;
  }
  stage_guard.commit();
  return true;
}
catch (...) {
  return false;
}

static auto hybrid_native_response_evaluator(const Mesh &mesh, const MultiresModifierData &mmd)
  {
    using namespace bke::subdiv;
    using bke::multires_layers::correction_stage_present;
    using EvalOwner = std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)>;
    Settings settings;
    BKE_multires_subdiv_settings_init(&settings, &mmd);
    EvalOwner eval(new_from_mesh(&settings, &mesh), bke::subdiv::free);
    if (!eval) {
      return eval;
    }
    displacement_attach_from_multires(eval.get(), &mesh, &mmd);
    if (!eval->displacement_evaluator ||
        (correction_stage_present(mmd) &&
         !displacement_bind_staged_corrections(*eval, mesh, mmd)) ||
        !eval_begin_from_mesh(eval.get(), &mesh, SUBDIV_EVALUATOR_TYPE_CPU))
    {
      eval.reset();
    }
    return eval;
  }

bool bke::multires_layers::separate_corrected_low_probe(
    const Mesh &source_mesh,
    const MultiresModifierData &source,
    const Mesh &child_mesh,
    MultiresModifierData &child,
    const multires_layer_residual::CorrectionState &prior,
    multires_layer_residual::SeparateAllocationLedger &ledger)
try
{
  namespace storage = multires_layer_residual;
  namespace response = multires_corrections::symmetry;
  namespace solve = multires_corrections::separate;
  using namespace bke::subdiv;
  const int level = source.totlvl;
  if (level < 2 || level > 9 || child.totlvl != level ||
      source.sculpt_layers.count() != 1 || child.sculpt_layers.count() != 1 ||
      !prior.axis.empty() || source.sculpt_displacement_enabled ||
      child.sculpt_displacement_enabled || source.sculpt_shrinkwrap_enabled ||
      child.sculpt_shrinkwrap_enabled || correction_stage_present(child))
  {
    return false;
  }
  const int side = grid_size_from_level(level), area = side * side;
  const auto &old_layer = *static_cast<const MultiresSculptLayer *>(source.sculpt_layers.first);
  auto &layer = *static_cast<MultiresSculptLayer *>(child.sculpt_layers.first);
  if (axis_stage_present(old_layer) || !residual_stage_valid(old_layer) ||
      !residual_stage_present(old_layer) || !is_effective(old_layer) ||
      std::abs(old_layer.strength) < 1e-6f || old_layer.strength != layer.strength ||
      old_layer.sculpt_uid <= 0 || old_layer.sculpt_uid != layer.sculpt_uid ||
      old_layer.base_deltas || old_layer.base_verts_num || layer.base_deltas ||
      layer.base_verts_num || !old_layer.disps || !layer.disps ||
      !source.sculpt_corner_ids || !child.sculpt_corner_ids ||
      source.sculpt_corner_ids_num != source_mesh.corners_num ||
      child.sculpt_corner_ids_num != child_mesh.corners_num ||
      int64_t(source_mesh.corners_num) * area > 1048576 ||
      int64_t(child_mesh.corners_num) * area > 1048576)
  {
    return false;
  }
  const auto source_inventory = inspect_storage(source, source_mesh, true);
  const auto child_inventory = inspect_storage(child, child_mesh, true);
  if (source_inventory.rejected || child_inventory.rejected ||
      source_inventory.binding != multires_owner::Binding::Matched ||
      child_inventory.binding != multires_owner::Binding::Matched ||
      !compatible(child, child_mesh))
  {
    return false;
  }
  std::unordered_map<int, int> old_grids, child_grids;
  for (int g = 0; g < source_mesh.corners_num; g++) {
    if (!old_grids.emplace(source.sculpt_corner_ids[g], g).second) {
      return false;
    }
  }
  for (int g = 0; g < child_mesh.corners_num; g++) {
    const int id = child.sculpt_corner_ids[g];
    if (!old_grids.count(id) || !child_grids.emplace(id, g).second) {
      return false;
    }
  }
  /* Revalidate the actual source record partition. A caller may not omit
   * a surviving record or introduce a foreign record. */
  size_t retained = 0;
  for (int j = 0; j < old_layer.residual_stage_num; j++) {
    const auto &record = old_layer.residual_stage[j];
    if (!child_grids.count(record.corner_id)) {
      continue;
    }
    if (retained >= prior.low.size()) {
      return false;
    }
    storage::Record expected{old_layer.sculpt_uid, record.corner_id, level,
                             uint32_t(record.sample)};
    std::memcpy(expected.expected_high.data(), record.high, sizeof(record.high));
    std::memcpy(expected.low.data(), record.low, sizeof(record.low));
    if (!storage::same_record(expected, prior.low[retained++])) {
      return false;
    }
  }
  if (retained != prior.low.size()) {
    return false;
  }
  SeparateSolverStageGuard stage_guard(child, ledger);
  if (!stage_guard.admit(source_mesh, source, child_mesh)) return false;

  const auto evaluator = hybrid_native_response_evaluator;
  auto before = evaluator(source_mesh, source);
  auto after = evaluator(child_mesh, child);
  if (!before || !after) {
    return false;
  }
  const auto old_faces = source_mesh.faces();
  const auto new_faces = child_mesh.faces();
  const Span<int> old_grid_faces = source_mesh.corner_to_face_map();
  const Span<int> new_grid_faces = child_mesh.corner_to_face_map();
  const auto coord = [&](Subdiv &eval, const OffsetIndices<int> faces,
                         const Span<int> grid_faces, int grid, int sample,
                         int &ptex, float &u, float &v) {
    if (!grid_faces.index_range().contains(grid)) {
      return false;
    }
    const int f = grid_faces[grid];
    const Span<int> offsets = face_ptex_offset_get(&eval);
    if (!faces.index_range().contains(f) || faces[f].size() != 4 ||
        !faces[f].contains(grid) || offsets.size() != faces.size() + 1 ||
        offsets[f + 1] - offsets[f] != 1)
    {
      return false;
    }
    ptex = offsets[f];
    const float inv = 1.0f / float(side - 1);
    rotate_grid_to_quad(grid - faces[f].start(),
                        (sample % side) * inv, (sample / side) * inv, &u, &v);
    return true;
  };
  const auto f3 = [](const float3 &v) { return response::F3{v.x, v.y, v.z}; };
  Vector<MultiresLayerResidualStage> solved;
  struct RawWitness {
    int ptex;
    float u, v;
    response::F3 target;
    response::D3 expected_low;
  };
  Vector<RawWitness> raw_witnesses;
  /* Native raw reads are confined to the same quad PTex face. Group
   * retained writers by that face, then enumerate its complete lattice
   * to discover every reader of the correction, including seams. No
   * additional writer or cross-face extrapolation is authorized here. */
  std::map<int, std::vector<uint64_t>> face_writers;
  for (const auto &record : prior.low) {
    if (record.sample >= uint32_t(area) || !old_grids.count(record.corner_id) ||
        !child_grids.count(record.corner_id))
    {
      return false;
    }
    const int g = child_grids.at(record.corner_id);
    const int face = new_grid_faces[g];
    if (!new_faces.index_range().contains(face) || new_faces[face].size() != 4 ||
        !new_faces[face].contains(g))
    {
      return false;
    }
    face_writers[face].push_back(uint64_t(g) * area + record.sample);
  }
  for (auto &[face, writers] : face_writers) {
    std::sort(writers.begin(), writers.end());
    if (writers.size() > 128 ||
        std::adjacent_find(writers.begin(), writers.end()) != writers.end())
    {
      return false;
    }
    std::vector<std::vector<double>> matrix;
    std::vector<double> rhs_values;
    std::vector<bool> visited(writers.size(), false);
    for (const int ng : new_faces[face]) {
      const int og = old_grids.at(child.sculpt_corner_ids[ng]);
      for (int i = 0; i < area; i++) {
        int op, np;
        float ou, ov, nu, nv;
        if (!coord(*before, old_faces, old_grid_faces, og, i, op, ou, ov) ||
            !coord(*after, new_faces, new_grid_faces, ng, i, np, nu, nv))
        {
          return false;
        }
        std::array<uint64_t, 4> old_reads{}, new_reads{};
        int old_count = 0, new_count = 0;
        if (!displacement_raw_read_slots_rc2(*before, old_layer.disps, op, ou, ov,
                                            old_reads, old_count) ||
            !displacement_raw_read_slots_rc2(*after, layer.disps, np, nu, nv,
                                            new_reads, new_count) ||
            old_count < 0 || old_count > 4 || new_count < 0 || new_count > 4)
        {
          return false;
        }
        /* Express both reader sets in child slot space. Refuse ambiguous
         * multiplicity or a changed reader footprint rather than silently
         * dropping a source correction on the new boundary. */
        for (int j = 0; j < old_count; j++) {
          const uint64_t slot = old_reads[j];
          if (slot >= uint64_t(source_mesh.corners_num) * area) return false;
          const auto mapped = child_grids.find(source.sculpt_corner_ids[slot / area]);
          if (mapped == child_grids.end()) return false;
          old_reads[j] = uint64_t(mapped->second) * area + slot % area;
        }
        auto old_sorted = old_reads;
        auto new_sorted = new_reads;
        std::sort(old_sorted.begin(), old_sorted.begin() + old_count);
        std::sort(new_sorted.begin(), new_sorted.begin() + new_count);
        if (old_count != new_count ||
            !std::equal(old_sorted.begin(), old_sorted.begin() + old_count,
                        new_sorted.begin()) ||
            std::adjacent_find(new_sorted.begin(), new_sorted.begin() + new_count) !=
                new_sorted.begin() + new_count)
        {
          return false;
        }
        std::vector<size_t> columns_used;
        for (int j = 0; j < new_count; j++) {
          const auto found = std::lower_bound(writers.begin(), writers.end(), new_reads[j]);
          if (found != writers.end() && *found == new_reads[j]) {
            const size_t index = size_t(found - writers.begin());
            visited[index] = true;
            columns_used.push_back(index);
          }
        }
        if (columns_used.empty()) continue;
        if (matrix.size() >= 384) return false;
        float3 limit, du, dv, displacement;
        eval_limit_point_and_derivatives(before.get(), op, ou, ov, limit, du, dv);
        eval_displacement(before.get(), op, ou, ov, du, dv, displacement);
        response::RawPoint original_raw{f3(limit), f3(displacement),
                                        f3(eval_final_point(before.get(), op, ou, ov)), {}};
        if (!eval_bound_multires_residual_rc2(before.get(), op, ou, ov, original_raw.low))
          return false;
        eval_limit_point_and_derivatives(after.get(), np, nu, nv, limit, du, dv);
        eval_displacement(after.get(), np, nu, nv, du, dv, displacement);
        response::RawPoint baseline{f3(limit), f3(displacement),
                                    f3(eval_final_point(after.get(), np, nu, nv)), {}};
        response::D3 rhs{};
        if (!solve::response_rhs(original_raw, baseline, rhs)) return false;
        raw_witnesses.append({np, nu, nv, original_raw.final, rhs});
        const size_t row = matrix.size();
        matrix.resize(row + 3, std::vector<double>(writers.size() * 3, 0.0));
        rhs_values.insert(rhs_values.end(), rhs.begin(), rhs.end());
        for (const size_t index : columns_used) {
          const int wg = int(writers[index] / area), wi = int(writers[index] % area);
          for (int a = 0; a < 3; a++) {
            float3 column;
            if (!displacement_raw_layer_response_stable01(
                    *after, layer.disps, np, nu, nv, wg, wi, a, column))
              return false;
            for (int j = 0; j < 3; j++) matrix[row+j][index*3+a] = double(column[j]);
          }
        }
      }
    }
    if (std::find(visited.begin(), visited.end(), false) != visited.end()) return false;
    std::vector<float> values;
    if (!bke::multires_corrections::hybrid::propose(matrix, rhs_values, values)) return false;
    for (size_t j = 0; j < writers.size(); j++) {
      const float *low = values.data() + j * 3;
      if (low[0] == 0.0f && low[1] == 0.0f && low[2] == 0.0f) continue;
      const int ng = int(writers[j] / area), i = int(writers[j] % area);
      MultiresLayerResidualStage term{};
      term.corner_id = child.sculpt_corner_ids[ng];
      term.sample = i;
      std::copy_n(layer.disps[ng].disps[i], 3, term.high);
      std::copy_n(low, 3, term.low);
      solved.append(term);
    }
  }
  std::sort(solved.begin(), solved.end(), [](const auto &a, const auto &b) {
    return a.corner_id != b.corner_id ? a.corner_id < b.corner_id : a.sample < b.sample;
  });
  /* End both borrowed evaluators before modifying the private child. */
  before.reset();
  after.reset();
  if (!solved.is_empty()) {
    if (!stage_guard.install(layer.residual_stage, layer.residual_stage_num,
                             solved.as_span(), "Separate private solved Low") ||
        !residual_stage_valid(layer)) {
      return false;
    }
  }

  {
    auto replay = evaluator(child_mesh, child);
    if (!replay) {
      return false;
    }
    for (const RawWitness &w : raw_witnesses) {
      response::D3 actual{};
      if (!eval_bound_multires_residual_rc2(replay.get(), w.ptex, w.u, w.v, actual) ||
          !solve::response_matches(w.expected_low, actual) ||
          !response::exact(w.target, f3(eval_final_point(replay.get(), w.ptex, w.u, w.v))))
      {
        return false;
      }
    }
  }

  /* Independent native stitched reconstruction, not just the local solver
   * equations. Compare every surviving sample with its original corner.
   * The muted oracle also checks the rebased native base independently. */
  const auto reconstruct = [&](const Mesh &mesh, const MultiresModifierData &mmd) {
    auto eval = evaluator(mesh, mmd);
    if (!eval) {
      return std::unique_ptr<SubdivCCG>();
    }
    const SubdivToCCGSettings settings{2 * side - 1, true, false};
    return BKE_subdiv_to_ccg(*eval.release(), settings, mesh, nullptr, false);
  };
  for (bool muted : {false, true}) {
    MultiresModifierData old_view = dna::shallow_copy(source);
    MultiresModifierData new_view = dna::shallow_copy(child);
    if (muted) {
      old_view.sculpt_layers = {};
      new_view.sculpt_layers = {};
    }
    auto original = reconstruct(source_mesh, old_view);
    auto candidate = reconstruct(child_mesh, new_view);
    if (!original || !candidate ||
        original->positions.size() != int64_t(source_mesh.corners_num) * area ||
        candidate->positions.size() != int64_t(child_mesh.corners_num) * area)
    {
      return false;
    }
    for (int ng = 0; ng < child_mesh.corners_num; ng++) {
      const int og = old_grids.at(child.sculpt_corner_ids[ng]);
      for (int i = 0; i < area; i++) {
        if (!response::exact(f3(original->positions[int64_t(og) * area + i]),
                             f3(candidate->positions[int64_t(ng) * area + i])))
        {
          return false;
        }
      }
    }
  }
  stage_guard.commit();
  return true;
}
catch (...) {
  return false;
}

const char *multiresModifier_conform_layers(Object *object,
                                           MultiresModifierData *mmd,
                                           const bool include_visible_layers)
{
  printf("[CONFORM_TRACE] CORE ENTER layers=%d\n", BLI_listbase_count(&mmd->sculpt_layers));
  fflush(stdout);
  using namespace bke::multires_layers::conform;
  if (!object || !mmd || object->mode != OB_MODE_OBJECT) {
    return "Layer-aware Conform currently requires Object Mode";
  }
  Mesh *mesh = id_cast<Mesh *>(object->data);
  if (mesh->key || ID_REAL_USERS(&mesh->id) > 1 ||
      CustomData_external_test(&mesh->corner_data, CD_MDISPS))
  {
    return "Conform requires a single-user mesh without shape keys or external displacement";
  }
  if (object->modifiers.count() != 1 || object->modifiers.first != &mmd->modifier) {
    return "Layer-aware Conform currently supports a single Multires modifier only";
  }
  /*
   * Sculpt Layer compatibility is required only when a layer stack exists.
   * With an empty stack this routine also acts as the standard Multires
   * Conform path: conform the cage and rebase the base MDisps only.
   */
  if (!mmd->sculpt_layers.is_empty() &&
      !bke::multires_layers::compatible(*mmd, *mesh))
  {
    return "Conform requires valid Sculpt Layers at the stored Multires level";
  }
  /* Object Mode has no pending brush transaction. Never publish a cage while
   * a live sculpt session owns uncommitted grid coordinates. */
  if (object->runtime->sculpt_session) {
    return "Finish the sculpt session before using layer-aware Conform";
  }

  MultiresModifierData evaluator_mmd = dna::shallow_copy(*mmd);
  evaluator_mmd.sculpt_layers = {};
  MultiresReshapeContext old_context;
  if (!multires_reshape_context_create_from_modifier(
          &old_context, object, &evaluator_mmd, mmd->totlvl))
  {
    return "Could not evaluate the original Multires surface";
  }
  BLI_SCOPED_DEFER([&]() { multires_reshape_context_free(&old_context); });

  Mesh *work = BKE_mesh_copy_for_eval(*mesh);
  BLI_SCOPED_DEFER([&]() { BKE_id_free(nullptr, work); });
  const MDisps *base = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh->corner_data, CD_MDISPS));
  if (!base) {
    return "Conform requires valid base Multires displacement grids";
  }
  const int side = bke::subdiv::grid_size_from_level(mmd->totlvl);
  const int area = side * side;
  /*
   * CONFORM_HYBRID_RESTORE_FINAL_V1
   *
   * "Conform from Final Result" must actually include visible weighted
   * Sculpt Layers when choosing the new cage. This is the original
   * layer-aware behavior.
   *
   * Without Layers / standard Conform keeps Blender's native cage core.
   */
  if (include_visible_layers && !mmd->sculpt_layers.is_empty()) {
    Array<float3> sums(mesh->verts_num, float3(0.0f));
    Array<int> counts(mesh->verts_num, 0);
    const Span<int> corner_verts = mesh->corner_verts();

    for (const int corner : corner_verts.index_range()) {
      const GridCoord coord{corner, 1.0f, 1.0f};
      const Frame frame = multires_conform_frame(old_context, coord);

      if (base[corner].disps == nullptr || base[corner].totdisp != area) {
        return "Conform requires materialized base Multires grids";
      }

      double displacement[3];
      for (int axis = 0; axis < 3; axis++) {
        displacement[axis] = base[corner].disps[area - 1][axis];
      }

      for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
        if (!(layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) ||
            layer.strength == 0.0f ||
            layer.disps == nullptr)
        {
          continue;
        }

        const MDisps &layer_grid = layer.disps[corner];
        if (layer_grid.disps == nullptr) {
          continue;
        }

        for (int axis = 0; axis < 3; axis++) {
          displacement[axis] +=
              double(layer.strength) * layer_grid.disps[area - 1][axis];
        }
      }

      float3 position;
      for (int r = 0; r < 3; r++) {
        double value = frame.origin[r];

        for (int axis = 0; axis < 3; axis++) {
          value += frame.axes[r][axis] * displacement[axis];
        }

        if (!std::isfinite(value) ||
            std::abs(value) > std::numeric_limits<float>::max())
        {
          return "Non-finite cage coordinates; original data retained";
        }

        position[r] = float(value);
      }

      const int vert = corner_verts[corner];
      sums[vert] += position;
      counts[vert]++;
    }

    MutableSpan<float3> positions = work->vert_positions_for_write();

    for (const int vert : positions.index_range()) {
      if (counts[vert] == 0) {
        continue;
      }

      positions[vert] = sums[vert] / float(counts[vert]);

      for (int axis = 0; axis < 3; axis++) {
        if (!std::isfinite(positions[vert][axis])) {
          return "Non-finite conformed cage; original data retained";
        }
      }
    }

    work->tag_positions_changed();
  }
  else {
    /*
     * Base-only target: use Blender's native Conform Base cage fitting.
     * evaluator_mmd deliberately contains no Sculpt Layers.
     */
    Object work_object = dna::shallow_copy(*object);
    work_object.data = &work->id;

    MultiresReshapeContext cage_context;
    if (!multires_reshape_context_create_from_modifier(
            &cage_context, &work_object, &evaluator_mmd, mmd->totlvl))
    {
      return "Could not initialize native Conform Base cage; original data retained";
    }

    BLI_SCOPED_DEFER([&]() {
      multires_reshape_context_free(&cage_context);
    });

    multires_reshape_store_original_grids(&cage_context);
    multires_reshape_assign_final_coords_from_mdisps(&cage_context);
    multires_reshape_apply_base_refine_from_base(&cage_context);
    multires_reshape_apply_base_update_mesh_coords(&cage_context);

    work->tag_positions_changed();
  }

  Object work_object = dna::shallow_copy(*object);
  work_object.data = &work->id;
  MultiresReshapeContext new_context;
  if (!multires_reshape_context_create_from_modifier(
          &new_context, &work_object, &evaluator_mmd, mmd->totlvl))
  {
    return "Could not evaluate the conformed cage; original data retained";
  }
  BLI_SCOPED_DEFER([&]() { multires_reshape_context_free(&new_context); });

  MultiresModifierData staged = dna::shallow_copy(*mmd);
  staged.sculpt_layers = {};
  bke::multires_layers::copy(staged, *mmd);
  BLI_SCOPED_DEFER([&]() { bke::multires_layers::clear(staged); });
  std::vector<std::pair<MultiresSculptLayer *, MultiresSculptLayer *>> layers;
  auto *dst_layer = static_cast<MultiresSculptLayer *>(staged.sculpt_layers.first);
  for (MultiresSculptLayer &src_layer : mmd->sculpt_layers) {
    layers.emplace_back(&src_layer, dst_layer);
    dst_layer = dst_layer->next;
  }
  MDisps *rebased = static_cast<MDisps *>(CustomData_get_layer_for_write(
      &work->corner_data, CD_MDISPS, work->corners_num));
  double conform_base_delta_sum = 0.0;
  double conform_layer_delta_sum = 0.0;
  double conform_base_delta_max = 0.0;
  double conform_layer_delta_max = 0.0;
  uint64_t conform_base_samples = 0;
  uint64_t conform_layer_samples = 0;

  for (int corner = 0; corner < mesh->corners_num; corner++) {
    for (int y = 0; y < side; y++) {
      for (int x = 0; x < side; x++) {
        const int i = y * side + x;
        const GridCoord coord{corner, float(x) / (side - 1), float(y) / (side - 1)};
        const Frame before = multires_conform_frame(old_context, coord);
        const Frame after = multires_conform_frame(new_context, coord);
        Mapping mapping;
        if (!make_mapping(before, after, mapping)) {
          return "Degenerate tangent frame; original data retained";
        }
        if (!rebase(mapping, base[corner].disps[i], true, rebased[corner].disps[i]) ||
            !preserves(before, after, base[corner].disps[i], rebased[corner].disps[i], true))
        {
          return "Base preservation check failed; original data retained";
        }
        for (int axis = 0; axis < 3; axis++) {
          const double d = double(rebased[corner].disps[i][axis]) -
                           double(base[corner].disps[i][axis]);
          conform_base_delta_sum += d * d;
          conform_base_delta_max = std::max(conform_base_delta_max, std::abs(d));
          conform_base_samples++;
        }

        for (const auto &[src, dst] : layers) {
          const MDisps &src_grid = src->disps[corner];
          MDisps &dst_grid = dst->disps[corner];
          /* Sparse Sculpt Layer grids use nullptr as an implicit all-zero delta.
           * Rebasing a zero vector is still zero, so preserve sparsity instead of
           * dereferencing or materializing the grid. */
          if (src_grid.disps == nullptr) {
            continue;
          }
          if (dst_grid.disps == nullptr ||
              !rebase(mapping, src_grid.disps[i], false, dst_grid.disps[i]) ||
              !preserves(before, after, src_grid.disps[i], dst_grid.disps[i], false))
          {
            return "Layer preservation check failed; original data retained";
          }

          for (int axis = 0; axis < 3; axis++) {
            const double d = double(dst_grid.disps[i][axis]) -
                             double(src_grid.disps[i][axis]);
            conform_layer_delta_sum += d * d;
            conform_layer_delta_max = std::max(conform_layer_delta_max, std::abs(d));
            conform_layer_samples++;
          }
        }
        float old_final[3], new_final[3];
        for (int axis = 0; axis < 3; axis++) {
          double old_value = base[corner].disps[i][axis];
          double new_value = rebased[corner].disps[i][axis];
          for (const auto &[src, dst] : layers) {
            if (src->flag & MULTIRES_SCULPT_LAYER_VISIBLE) {
              const MDisps &src_grid = src->disps[corner];
              const MDisps &dst_grid = dst->disps[corner];
              if (src_grid.disps != nullptr) {
                if (dst_grid.disps == nullptr) {
                  return "Layer preservation check failed; original data retained";
                }
                old_value += double(src->strength) * src_grid.disps[i][axis];
                new_value += double(src->strength) * dst_grid.disps[i][axis];
              }
            }
          }
          if (!std::isfinite(old_value) || !std::isfinite(new_value) ||
              std::abs(old_value) > std::numeric_limits<float>::max() ||
              std::abs(new_value) > std::numeric_limits<float>::max())
          {
            return "Non-finite composed surface; original data retained";
          }
          old_final[axis] = float(old_value);
          new_final[axis] = float(new_value);
        }
        if (!preserves(before, after, old_final, new_final, true)) {
          return "Final surface preservation check failed; original data retained";
        }
      }
    }
  }
  printf(
      "[CONFORM_MEASURE] base_rms=%g base_max=%g base_n=%llu "
      "layer_rms=%g layer_max=%g layer_n=%llu\n",
      conform_base_samples ?
          std::sqrt(conform_base_delta_sum / double(conform_base_samples)) : 0.0,
      conform_base_delta_max,
      (unsigned long long)conform_base_samples,
      conform_layer_samples ?
          std::sqrt(conform_layer_delta_sum / double(conform_layer_samples)) : 0.0,
      conform_layer_delta_max,
      (unsigned long long)conform_layer_samples);
  fflush(stdout);

  printf("[CONFORM_TRACE] VALIDATION PASSED\n");
  fflush(stdout);

  /* All conversion and validation completed on owned scratch storage. Preserve
   * layer objects, names, visibility, strength and RNA animation paths. */
  /* LAYER_CCG_UNDO_CACHE_GUARD_V1: invalidate derived layer payload caches
   * before publishing the rebased buffers. Never flush an old Sculpt CCG here. */
  bke::multires_layers::weight_hot_delta_cache_invalidate();
  mesh->runtime->multires_master_writes.before_displacement_write();
  mesh->runtime->multires_master_writes.before_layer_payload_write();
  MDisps *destination = static_cast<MDisps *>(CustomData_get_layer_for_write(
      &mesh->corner_data, CD_MDISPS, mesh->corners_num));
  mesh->vert_positions_for_write().copy_from(work->vert_positions());


  for (int corner = 0; corner < mesh->corners_num; corner++) {
    std::swap(destination[corner], rebased[corner]);
  }
  for (const auto &[src, dst] : layers) {
    std::swap(src->disps, dst->disps);
  }
  mmd->sculpt_layer_recording = 0;
  mesh->tag_positions_changed();
  printf("[CONFORM_TRACE] PUBLISH COMPLETE\n");
  fflush(stdout);
  return nullptr;
}

void multiresModifier_base_apply(Depsgraph *depsgraph,
                                 Object *object,
                                 MultiresModifierData *mmd,
                                 const ApplyBaseMode mode)
{
  if (!multires_force_sculpt_rebuild(object)) {
    return;
  }

  MultiresReshapeContext reshape_context;
  if (!multires_reshape_context_create_from_object(&reshape_context, depsgraph, object, mmd)) {
    return;
  }

  multires_reshape_store_original_grids(&reshape_context);

  /* At this point base_mesh is object's mesh, the subdiv is initialized to the deformed state of
   * the base mesh.
   * Store coordinates of top level grids in object space which will define true shape we would
   * want to reshape to after modifying the base mesh. */
  multires_reshape_assign_final_coords_from_mdisps(&reshape_context);

  /* For modifying base mesh we only want to consider deformation caused by multires displacement
   * and ignore all deformation which might be caused by deformation modifiers leading the multires
   * one.
   * So refine the subdiv to the original mesh vertices positions, which will also need to make
   * it so object space displacement is re-evaluated for them (as in, can not re-use any knowledge
   * from the final coordinates in the object space ). */
  multires_reshape_apply_base_refine_from_base(&reshape_context);

  /* Modify original mesh coordinates. This happens in two steps:
   * - Coordinates are set to their final location, where they are intended to be in the final
   *   result.
   * - Heuristic moves them a bit, kind of canceling out the effect of subsurf (so then when
   *   multires modifier applies subsurf vertices are placed at the desired location). */
  multires_reshape_apply_base_update_mesh_coords(&reshape_context);
  if (mode == ApplyBaseMode::ForSubdivision) {
    multires_reshape_apply_base_refit_base_mesh(&reshape_context);
  }
  multires_reshape_apply_base_update_shape_key(&reshape_context);

  /* Reshape to the stored final state.
   * Not that the base changed, so the subdiv is to be refined to the new positions. Unfortunately,
   * this can not be done foe entirely cheap: if there were deformation modifiers prior to the
   * multires they need to be re-evaluated for the new base mesh. */
  multires_reshape_apply_base_refine_from_deform(&reshape_context);
  multires_reshape_object_grids_to_tangent_displacement(&reshape_context);

  multires_reshape_context_free(&reshape_context);
}

/** \} */

}  // namespace blender
