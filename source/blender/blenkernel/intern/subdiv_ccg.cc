/* SPDX-FileCopyrightText: 2018 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 */

#include <atomic>
#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <limits>
#include <new>
#include "BLI_time.h"
#include "BLI_threads.h"
#include "BKE_subdiv_ccg.hh"
#include "BKE_multires_layer_smooth_reference.hh"
#include "BKE_multires_xperf_normal_tile.hh"
#include "BKE_sculpt_cold_start_profile.hh"
#include "subdiv_ccg_eval_schedule_t11.hh"

#include "MEM_guardedalloc.h"

#include "BLI_array.hh"
#include "BLI_enumerable_thread_specific.hh"
#include "BLI_index_mask.hh"
#include "BLI_math_bits.h"
#include "BLI_math_geom.h"
#include "BLI_math_vector.h"
#include "BLI_math_vector.hh"
#include "BLI_ordered_edge.hh"
#include "BLI_set.hh"
#include "BLI_task.hh"
#include "BLI_vector_set.hh"

#include "BKE_ccg.hh"
#include "BKE_attribute.hh"
#include "BKE_mesh.hh"
#include "BKE_lib_id.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_eval.hh"

#ifdef WITH_OPENSUBDIV
#  include "opensubdiv_evaluator.hh"
#  include "opensubdiv_topology_refiner.hh"
#endif

namespace blender {

using namespace bke::subdiv;
using namespace bke::ccg;
using bke::multires_journal::SeamWrites;

/* T11.2: record identities and logical array payloads only. No ownership
 * transfer, no pointer retained by the logger, no allocator/VRAM claim.
 * DESTROY_BEGIN precedes member destruction, not proof memory was released. */
static void ccg_trace_lifecycle_t11(const char *phase, const SubdivCCG &ccg,
                                    const void *coarse_mesh = nullptr)
{
  if (!bke::sculpt_cold_v01::path()) { return; }
  bke::sculpt_cold_v01::event(
      "CCG_LIFECYCLE_T11",
      "phase=%s ccg=%p subdiv=%p mesh=%p pos_bytes=%llu normal_bytes=%llu mask_bytes=%llu",
      phase, static_cast<const void *>(&ccg), static_cast<const void *>(ccg.subdiv), coarse_mesh,
      static_cast<unsigned long long>(ccg.positions.size()) * sizeof(float3),
      static_cast<unsigned long long>(ccg.normals.size()) * sizeof(float3),
      static_cast<unsigned long long>(ccg.masks.size()) * sizeof(float));
}

/* -------------------------------------------------------------------- */
/** \name Various forward declarations
 * \{ */

void BKE_subdiv_ccg_invalidate_sculpt_publication(SubdivCCG &subdiv_ccg)
{
  /* Evaluator writes change the coordinate frame even if the CCG allocation
   * is retained. Discard its publication evidence, not the dirty footprint.
   * The two locks are intentionally held separately. */
  {
    std::lock_guard lock(subdiv_ccg.sculpt_region_index_mutex);
    subdiv_ccg.sculpt_region_index.reset();
  }
  {
    std::lock_guard lock(subdiv_ccg.sculpt_dirty_position_grids_mutex);
    subdiv_ccg.sculpt_journal_baseline.retire();
    subdiv_ccg.sculpt_layer_observation = {};
    if (bke::multires_journal::sparse_prewrite_shadow_enabled()) {
      subdiv_ccg.sculpt_sparse_prewrite.unknown_before_write();
    }
    subdiv_ccg.sculpt_region_publication.reset();
    subdiv_ccg.sculpt_region_covered_window = 0;
    subdiv_ccg.sculpt_region_changed_samples = 0;
    subdiv_ccg.sculpt_region_verified_owner = 0;
    subdiv_ccg.sculpt_region_verified_view = 0;
  }
}

#ifdef WITH_OPENSUBDIV

static void subdiv_ccg_average_inner_face_grids(SubdivCCG &subdiv_ccg,
                                                const CCGKey &key,
                                                const IndexRange face,
                                                SeamWrites *writes = nullptr,
    bool update_masks = true);

void subdiv_ccg_average_faces_boundaries_and_corners(SubdivCCG &subdiv_ccg,
                                                     const CCGKey &key,
                                                     const IndexMask &face_mask,
                                                     SeamWrites *writes = nullptr,
    bool update_masks = true);

static bool shape_key_ccg_reuse_adjacency_enabled();
static void shape_key_ccg_stitch_update_normals(SubdivCCG &subdiv_ccg,
                                                 const IndexMask &face_mask,
                                                 double &r_stitch_ms,
                                                 double &r_normals_ms,
    bool update_masks);

/** \} */

/* -------------------------------------------------------------------- */
/** \name Internal helpers for CCG creation
 * \{ */

/* TODO(sergey): Make it more accessible function. */
static int topology_refiner_count_face_corners(
    const opensubdiv::TopologyRefinerImpl *topology_refiner)
{
  const int num_faces = topology_refiner->base_level().GetNumFaces();
  int num_corners = 0;
  for (int face_index = 0; face_index < num_faces; face_index++) {
    num_corners += topology_refiner->base_level().GetFaceVertices(face_index).size();
  }
  return num_corners;
}

/* NOTE: Grid size and layer flags are to be filled in before calling this
 * function. */
static void subdiv_ccg_alloc_elements(SubdivCCG &subdiv_ccg,
                                      Subdiv &subdiv,
                                      const SubdivToCCGSettings &settings)
{
  const opensubdiv::TopologyRefinerImpl *topology_refiner = subdiv.topology_refiner;
  /* Allocate memory for surface grids. */
  const int64_t num_grids = topology_refiner_count_face_corners(topology_refiner);
  const int64_t grid_size = grid_size_from_level(subdiv_ccg.level);
  const int64_t grid_area = grid_size * grid_size;
  subdiv_ccg.positions.reinitialize(num_grids * grid_area);
  if (settings.need_normal) {
    subdiv_ccg.normals.reinitialize(num_grids * grid_area);
  }
  if (settings.need_mask) {
    subdiv_ccg.masks.reinitialize(num_grids * grid_area);
  }
  /* TODO(sergey): Allocate memory for loose elements. */
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Grids evaluation
 * \{ */

static void subdiv_ccg_eval_grid_element_limit(Subdiv &subdiv,
                                               SubdivCCG &subdiv_ccg,
                                               const int ptex_face_index,
                                               const float u,
                                               const float v,
                                               const int element)
{
  if (subdiv.displacement_evaluator != nullptr) {
    subdiv_ccg.positions[element] = eval_final_point(&subdiv, ptex_face_index, u, v);
  }
  else if (!subdiv_ccg.normals.is_empty()) {
    eval_limit_point_and_normal(&subdiv,
                                ptex_face_index,
                                u,
                                v,
                                subdiv_ccg.positions[element],
                                subdiv_ccg.normals[element]);
  }
  else {
    subdiv_ccg.positions[element] = eval_limit_point(&subdiv, ptex_face_index, u, v);
  }
}

static void subdiv_ccg_eval_grid_element_mask(SubdivCCG &subdiv_ccg,
                                              SubdivCCGMaskEvaluator *mask_evaluator,
                                              const int ptex_face_index,
                                              const float u,
                                              const float v,
                                              const int element)
{
  if (subdiv_ccg.masks.is_empty()) {
    return;
  }
  if (mask_evaluator != nullptr) {
    subdiv_ccg.masks[element] = mask_evaluator->eval_mask(mask_evaluator, ptex_face_index, u, v);
  }
  else {
    subdiv_ccg.masks[element] = 0.0f;
  }
}

static void subdiv_ccg_eval_grid_element(Subdiv &subdiv,
                                         SubdivCCG &subdiv_ccg,
                                         SubdivCCGMaskEvaluator *mask_evaluator,
                                         const int ptex_face_index,
                                         const float u,
                                         const float v,
                                         const int element,
    const bool update_masks)
{
  subdiv_ccg_eval_grid_element_limit(subdiv, subdiv_ccg, ptex_face_index, u, v, element);
  if (update_masks) {
    subdiv_ccg_eval_grid_element_mask(subdiv_ccg, mask_evaluator, ptex_face_index, u, v, element);
  }
}

static void subdiv_ccg_eval_regular_grid(Subdiv &subdiv,
                                         SubdivCCG &subdiv_ccg,
                                         const Span<int> face_ptex_offset,
                                         SubdivCCGMaskEvaluator *mask_evaluator,
                                         const int face_index,
    const bool update_masks = true)
{
  const int ptex_face_index = face_ptex_offset[face_index];
  const int grid_size = subdiv_ccg.grid_size;
  const int grid_area = subdiv_ccg.grid_area;
  const float grid_size_1_inv = 1.0f / (grid_size - 1);
  const IndexRange face = subdiv_ccg.faces[face_index];
  for (int corner = 0; corner < face.size(); corner++) {
    const int grid_index = face.start() + corner;
    const IndexRange range = grid_range(grid_area, grid_index);
    for (int y = 0; y < grid_size; y++) {
      const float grid_v = y * grid_size_1_inv;
      for (int x = 0; x < grid_size; x++) {
        const float grid_u = x * grid_size_1_inv;
        float u, v;
        rotate_grid_to_quad(corner, grid_u, grid_v, &u, &v);
        const int element = range[CCG_grid_xy_to_index(grid_size, x, y)];
        subdiv_ccg_eval_grid_element(
            subdiv, subdiv_ccg, mask_evaluator, ptex_face_index, u, v, element, update_masks);
      }
    }
  }
}

static void subdiv_ccg_eval_special_grid(Subdiv &subdiv,
                                         SubdivCCG &subdiv_ccg,
                                         const Span<int> face_ptex_offset,
                                         SubdivCCGMaskEvaluator *mask_evaluator,
                                         const int face_index,
    const bool update_masks = true)
{
  const int grid_size = subdiv_ccg.grid_size;
  const int grid_area = subdiv_ccg.grid_area;
  const float grid_size_1_inv = 1.0f / (grid_size - 1);
  const IndexRange face = subdiv_ccg.faces[face_index];
  for (int corner = 0; corner < face.size(); corner++) {
    const int grid_index = face.start() + corner;
    const int ptex_face_index = face_ptex_offset[face_index] + corner;
    const IndexRange range = grid_range(grid_area, grid_index);
    for (int y = 0; y < grid_size; y++) {
      const float u = 1.0f - (y * grid_size_1_inv);
      for (int x = 0; x < grid_size; x++) {
        const float v = 1.0f - (x * grid_size_1_inv);
        const int element = range[CCG_grid_xy_to_index(grid_size, x, y)];
        subdiv_ccg_eval_grid_element(
            subdiv, subdiv_ccg, mask_evaluator, ptex_face_index, u, v, element, update_masks);
      }
    }
  }
}

/* Fresh-build-only, immutable source and disjoint destination sample slots.
 * The persistent displacement/Mask/visibility state is never cached. */
struct LimitBuildS08 {
  std::shared_ptr<const LimitSampleCacheS08> source;
  std::shared_ptr<LimitSampleCacheS08> destination;
  std::atomic<int64_t> reused{0}, captured{0}, nonfinite{0};
  std::atomic<int64_t> checked{0}, mismatched{0};
  bool verify_hits = false;
};

static int64_t limit_sample_index_s08(const LimitSampleCacheS08 &cache,
                                      const SubdivCCG &ccg,
                                      const int element)
{
  const int grid = element / ccg.grid_area;
  if (grid >= cache.grids || grid < 0) { return -1; }
  const int local = element % ccg.grid_area;
  const int x = local % ccg.grid_size, y = local / ccg.grid_size;
  const int source_width = ccg.grid_size - 1, target_width = cache.side - 1;
  if (x == 0 || y == 0 || x == source_width || y == source_width) { return -1; }
  const int sx = x * target_width, sy = y * target_width;
  if (sx % source_width || sy % source_width) { return -1; }
  const int ix = sx / source_width - 1, iy = sy / source_width - 1;
  const int inner = cache.side - 2;
  return int64_t(grid) * inner * inner + iy * inner + ix;
}

/* MULTIRES_CCG_FULL_BATCH_V01: opt-in, bounded temporary scratch only. */
static bool subdiv_ccg_eval_full_batch_v01(SubdivCCG &subdiv_ccg,
                                          Subdiv &subdiv,
                                          Span<int> face_ptex_offset,
                                          SubdivCCGMaskEvaluator *mask_evaluator,
                                          bool update_masks,
                                          LimitBuildS08 *limit_build);

/* S08 diagnostic only: evaluate the coarser dyadic lattice independently
 * through the current scalar evaluator and compare its coincident fine
 * samples before and after stitching. Never retain or publish sample data.
 * This intentionally says nothing about unchanged inputs across builds. */
static void subdiv_ccg_nested_probe_s08(Subdiv &subdiv,
                                        const SubdivCCG &ccg,
                                        const Span<int> offsets,
                                        SubdivCCGMaskEvaluator *mask_evaluator,
                                        const bool update_masks,
                                        const bool post_stitch)
{
  const int side = ccg.grid_size;
  if (!subdiv.displacement_evaluator || side < 5 || side > 65 ||
      (side - 1) % 2 != 0 || ccg.grids_num <= 0 ||
      ccg.grid_to_face_map.size() != ccg.grids_num ||
      offsets.size() != ccg.faces.size() + 1 ||
      ccg.positions.size() != int64_t(ccg.grids_num) * ccg.grid_area) {
    return;
  }
  const int coarse_side = (side + 1) / 2;
  const float inv = 1.0f / float(coarse_side - 1);
  const int grids = std::min(8, ccg.grids_num);
  int interior = 0, border = 0, interior_pos_diff = 0, border_pos_diff = 0;
  int interior_mask_diff = 0, border_mask_diff = 0, mask_samples = 0, nonfinite = 0;
  float max_position_delta = 0.0f;
  for (int k = 0; k < grids; ++k) {
    const int grid = grids == 1 ? 0 : int(int64_t(k) * (ccg.grids_num - 1) / (grids - 1));
    const int face_i = ccg.grid_to_face_map[grid];
    const IndexRange face = ccg.faces[face_i];
    const int corner = int(grid - face.start());
    const bool regular = face.size() == 4;
    const int ptex = offsets[face_i] + (regular ? 0 : corner);
    for (int y = 0; y < coarse_side; ++y) {
      for (int x = 0; x < coarse_side; ++x) {
        const float gu = x * inv, gv = y * inv;
        float u, v;
        if (regular) {
          rotate_grid_to_quad(corner, gu, gv, &u, &v);
        }
        else {
          u = 1.0f - gv;
          v = 1.0f - gu;
        }
        const int64_t index = int64_t(grid) * ccg.grid_area + (2 * y) * side + 2 * x;
        const bool edge = x == 0 || y == 0 || x == coarse_side - 1 || y == coarse_side - 1;
        const float3 expected = eval_final_point(&subdiv, ptex, u, v);
        const float3 &actual = ccg.positions[index];
        bool finite = true;
        for (int axis = 0; axis < 3; ++axis) {
          finite &= std::isfinite(expected[axis]) && std::isfinite(actual[axis]);
          if (finite) {
            max_position_delta = std::max(max_position_delta,
                                          std::abs(expected[axis] - actual[axis]));
          }
        }
        const bool pos_diff = std::memcmp(&expected, &actual, sizeof(float3)) != 0;
        nonfinite += !finite;
        if (edge) { ++border; border_pos_diff += pos_diff; }
        else { ++interior; interior_pos_diff += pos_diff; }
        if (update_masks && !ccg.masks.is_empty()) {
          ++mask_samples;
          const float expected_mask = mask_evaluator ?
              mask_evaluator->eval_mask(mask_evaluator, ptex, u, v) : 0.0f;
          const float actual_mask = ccg.masks[index];
          nonfinite += !std::isfinite(expected_mask) || !std::isfinite(actual_mask);
          const bool mask_diff = std::memcmp(&expected_mask, &actual_mask, sizeof(float)) != 0;
          if (edge) { border_mask_diff += mask_diff; }
          else { interior_mask_diff += mask_diff; }
        }
      }
    }
  }
  if (!post_stitch) {
    /* Disposable incremental kernel on the same sealed evaluator. Construct
     * independent coarse raw samples, then reconstruct fine interiors using
     * only coincident coarse interiors; all seam slots are evaluated anew.
     * Also reconstruct coarse interiors from raw fine data. No production
     * CCG writes, retained pointer, or cross-build validity assumption. */
    Array<float3> coarse_positions(coarse_side * coarse_side);
    Array<float> coarse_masks(coarse_side * coarse_side);
    int64_t up_reused = 0, up_evaluated = 0, down_reused = 0, down_evaluated = 0;
    int64_t up_diff = 0, down_diff = 0, repeated_diff = 0;
    const bool masks = update_masks && !ccg.masks.is_empty();
    const auto exact = [](const float3 &a, const float3 &b) {
      for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(a[axis]) || !std::isfinite(b[axis])) { return false; }
      }
      return std::memcmp(&a, &b, sizeof(float3)) == 0;
    };
    const auto exact_mask = [](const float a, const float b) {
      return std::isfinite(a) && std::isfinite(b) &&
             std::memcmp(&a, &b, sizeof(float)) == 0;
    };
    for (int k = 0; k < grids; ++k) {
      const int grid = grids == 1 ? 0 : int(int64_t(k) * (ccg.grids_num - 1) / (grids - 1));
      const int face_i = ccg.grid_to_face_map[grid];
      const IndexRange face = ccg.faces[face_i];
      const int corner = int(grid - face.start());
      const bool regular = face.size() == 4;
      const int ptex = offsets[face_i] + (regular ? 0 : corner);
      const auto evaluate = [&](int x, int y, int resolution, float3 &p, float &m) {
        const float step = 1.0f / float(resolution - 1);
        const float gu = x * step, gv = y * step;
        float u, v;
        if (regular) { rotate_grid_to_quad(corner, gu, gv, &u, &v); }
        else { u = 1.0f - gv; v = 1.0f - gu; }
        p = eval_final_point(&subdiv, ptex, u, v);
        m = masks && mask_evaluator ?
                mask_evaluator->eval_mask(mask_evaluator, ptex, u, v) : 0.0f;
      };
      for (int y = 0; y < coarse_side; ++y) {
        for (int x = 0; x < coarse_side; ++x) {
          const int i = y * coarse_side + x;
          evaluate(x, y, coarse_side, coarse_positions[i], coarse_masks[i]);
          const bool edge = x == 0 || y == 0 || x == coarse_side - 1 || y == coarse_side - 1;
          const int64_t fine = int64_t(grid) * ccg.grid_area + 2 * y * side + 2 * x;
          float3 p;
          float m;
          if (edge) {
            evaluate(x, y, coarse_side, p, m);
            ++down_evaluated;
          }
          else {
            p = ccg.positions[fine];
            m = masks ? ccg.masks[fine] : 0.0f;
            ++down_reused;
          }
          down_diff += !exact(p, coarse_positions[i]) ||
                       (masks && !exact_mask(m, coarse_masks[i]));
        }
      }
      for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
          const int64_t fine = int64_t(grid) * ccg.grid_area + y * side + x;
          const bool reuse = x > 0 && y > 0 && x < side - 1 && y < side - 1 &&
                             x % 2 == 0 && y % 2 == 0;
          float3 p;
          float m;
          if (reuse) {
            const int i = (y / 2) * coarse_side + x / 2;
            p = coarse_positions[i];
            m = coarse_masks[i];
            ++up_reused;
          }
          else {
            evaluate(x, y, side, p, m);
            ++up_evaluated;
          }
          up_diff += !exact(p, ccg.positions[fine]) ||
                     (masks && !exact_mask(m, ccg.masks[fine]));
          /* Same-input repeated evaluation oracle, not permission to skip
           * a future depsgraph request with potentially different inputs. */
          evaluate(x, y, side, p, m);
          repeated_diff += !exact(p, ccg.positions[fine]) ||
                           (masks && !exact_mask(m, ccg.masks[fine]));
        }
      }
    }
    std::printf("[SUBDIV_S08_INCREMENTAL] level=%d grids=%d up_reused=%lld up_evaluated=%lld "
                "down_reused=%lld down_evaluated=%lld up_diff=%lld down_diff=%lld repeated_diff=%lld\n",
                ccg.level, grids, static_cast<long long>(up_reused),
                static_cast<long long>(up_evaluated), static_cast<long long>(down_reused),
                static_cast<long long>(down_evaluated), static_cast<long long>(up_diff),
                static_cast<long long>(down_diff), static_cast<long long>(repeated_diff));
  }
  std::printf("[SUBDIV_S08_NESTED] phase=%s level=%d interior=%d border=%d "
              "interior_pos_diff=%d border_pos_diff=%d interior_mask_diff=%d "
              "border_mask_diff=%d mask_samples=%d nonfinite=%d max_position_delta=%.9g\n",
              post_stitch ? "POST" : "RAW", ccg.level, interior, border,
              interior_pos_diff, border_pos_diff, interior_mask_diff, border_mask_diff,
              mask_samples, nonfinite, double(max_position_delta));
}

static bool subdiv_ccg_evaluate_existing_impl(SubdivCCG &subdiv_ccg,
                                                Subdiv &subdiv,
                                                SubdivCCGMaskEvaluator *mask_evaluator,
                                                const bool update_masks,
                                                LimitBuildS08 *limit_build)
{
  BKE_subdiv_ccg_invalidate_sculpt_publication(subdiv_ccg);
  /* LAYER_VISIBLE_CCG_EVAL_TRACE_V2 */
  const char *layer_trace_env = std::getenv("BLENDER_LAYER_RESP_TRACE");
  const bool layer_trace = layer_trace_env && layer_trace_env[0] && layer_trace_env[0] != '0';
  const double layer_eval_start = layer_trace ? BLI_time_now_seconds() : 0.0;
  const opensubdiv::TopologyRefinerImpl *topology_refiner = subdiv.topology_refiner;
  const int num_faces = topology_refiner->base_level().GetNumFaces();
  const Span<int> face_ptex_offset = face_ptex_offset_get(&subdiv);
  BLI_assert(face_ptex_offset.size() == subdiv_ccg.faces.size() + 1);
  ccg_trace_lifecycle_t11("EVAL_BEGIN", subdiv_ccg);
  const bool full_batch = subdiv_ccg_eval_full_batch_v01(
      subdiv_ccg, subdiv, face_ptex_offset, mask_evaluator, update_masks, limit_build);
  bke::sculpt_cold_v01::event(
      "CCG_EVAL_ROUTE_T11", "route=%s faces=%d grids=%d area=%d",
      full_batch ? "FULL_BATCH" : "SCALAR", num_faces, subdiv_ccg.grids_num, subdiv_ccg.grid_area);
  if (!full_batch) {
    const char *grain_env = std::getenv("BLENDER_MULTIRES_CCG_SCALAR_GRAIN_T11");
    const char *auto_env = std::getenv("BLENDER_MULTIRES_CCG_AUTO_BATCH_S05");
    const bool adaptive_grain = (grain_env && grain_env[0] == '1' && grain_env[1] == '\0') ||
                                (auto_env && auto_env[0] == '1' && auto_env[1] == '\0');
    const int threads = std::max(1, BLI_system_thread_count());
    const int grain = adaptive_grain ?
                          blender::bke::subdiv_ccg_t11::scalar_face_grain(
                              num_faces, subdiv_ccg.grids_num, subdiv_ccg.grid_area, threads) :
                          1024;
    blender::bke::sculpt_cold_v01::event(
        "CCG_SCALAR_GRAIN_T11", "adaptive=%d faces=%d grids=%d area=%d threads=%d grain=%d",
        int(adaptive_grain), num_faces, subdiv_ccg.grids_num, subdiv_ccg.grid_area, threads, grain);
    threading::parallel_for(IndexRange(num_faces), grain, [&](const IndexRange range) {
      for (const int face_index : range) {
        if (subdiv_ccg.faces[face_index].size() == 4) {
          subdiv_ccg_eval_regular_grid(
              subdiv, subdiv_ccg, face_ptex_offset, mask_evaluator, face_index, update_masks);
        }
        else {
          subdiv_ccg_eval_special_grid(
              subdiv, subdiv_ccg, face_ptex_offset, mask_evaluator, face_index, update_masks);
        }
      }
    });
  }
  ccg_trace_lifecycle_t11("POSITIONS_DONE", subdiv_ccg);
  const char *nested_env = std::getenv("BLENDER_SUBDIV_NESTED_PROBE_S08");
  const bool nested_probe = nested_env && nested_env[0] == '1' && nested_env[1] == '\0';
  if (nested_probe) {
    subdiv_ccg_nested_probe_s08(subdiv, subdiv_ccg, face_ptex_offset,
                                mask_evaluator, update_masks, false);
  }
  const double layer_positions_end = layer_trace ? BLI_time_now_seconds() : 0.0;
  /* If displacement is used, need to calculate normals after all final
   * coordinates are known. */
  if (subdiv.displacement_evaluator != nullptr) {
    BKE_subdiv_ccg_recalc_normals(subdiv_ccg, update_masks);
  }
  if (nested_probe) {
    subdiv_ccg_nested_probe_s08(subdiv, subdiv_ccg, face_ptex_offset,
                                mask_evaluator, update_masks, true);
  }
  const char *normal_hash_env = std::getenv("BLENDER_SUBDIV_NORMAL_HASH_S06");
  if (normal_hash_env && std::strcmp(normal_hash_env, "1") == 0 &&
      !subdiv_ccg.normals.is_empty()) {
    /* Diagnostic full-array fingerprint after native stitching, not a
     * production validity token. Timing processes never enable this. */
    uint64_t hash = UINT64_C(14695981039346656037);
    int64_t nonfinite = 0;
    for (const float3 &normal : subdiv_ccg.normals) {
      for (int axis = 0; axis < 3; ++axis) {
        uint32_t bits;
        std::memcpy(&bits, &normal[axis], sizeof(bits));
        nonfinite += !std::isfinite(normal[axis]);
        for (int byte = 0; byte < 4; ++byte) {
          hash = (hash ^ ((bits >> (8 * byte)) & 255)) * UINT64_C(1099511628211);
        }
      }
    }
    bke::sculpt_cold_v01::event("CCG_NORMAL_HASH_S06",
                              "level=%d count=%lld hash=%016llx nonfinite=%lld",
                              subdiv_ccg.level,
                              static_cast<long long>(subdiv_ccg.normals.size()),
                              static_cast<unsigned long long>(hash),
                              static_cast<long long>(nonfinite));
  }
  ccg_trace_lifecycle_t11("EVAL_END", subdiv_ccg);
  if (layer_trace) {
    const double end = BLI_time_now_seconds();
    std::printf("[MULTIRES_CCG_EVAL] faces=%d grids=%d area=%d positions=%.3fms normals=%.3fms total=%.3fms\n",
                num_faces, subdiv_ccg.grids_num, subdiv_ccg.grid_area,
                (layer_positions_end - layer_eval_start) * 1000.0,
                (end - layer_positions_end) * 1000.0,
                (end - layer_eval_start) * 1000.0);
  }
  return true;
}

bool BKE_subdiv_ccg_evaluate_existing(SubdivCCG &subdiv_ccg,
                                      Subdiv &subdiv,
                                      SubdivCCGMaskEvaluator *mask_evaluator,
                                      const bool update_masks)
{
  return subdiv_ccg_evaluate_existing_impl(subdiv_ccg, subdiv, mask_evaluator,
                                            update_masks, nullptr);
}

#ifdef WITH_OPENSUBDIV
/* V2.4: batch OpenSubdiv limit-surface evaluation for one dirty coarse face.
 *
 * Shape Key + Multires has the Multires displacement evaluator attached in this
 * fast path. The previous code performed one OpenSubdiv patch lookup/evaluation
 * per CCG element. Here all elements of a coarse face are evaluated in one
 * batch, then Multires displacement and mask are applied per element.
 */
struct SubdivCCGFaceBatchScratch {
  Array<OpenSubdiv_PatchCoord> patch_coords;
  Array<int> elements;
  Array<OpenSubdiv_PatchCoord> missing_coords;
  Array<int> missing_indices;
  bool limit_compaction_declined = false;
  Array<float3> positions;
  Array<float3> dPdu;
  Array<float3> dPdv;
};

/* SHAPEKEY_BATCH_PROFILE_V241
 * Temporary CPU-time accumulation. Values are sums across worker threads. */
struct SubdivCCGBatchProfile {
  std::atomic<unsigned long long> faces{0};
  std::atomic<unsigned long long> points{0};
  std::atomic<unsigned long long> coord_ns{0};
  std::atomic<unsigned long long> osd_ns{0};
  std::atomic<unsigned long long> displacement_ns{0};
  std::atomic<unsigned long long> mask_ns{0};
};

static void subdiv_ccg_profile_add_ns(std::atomic<unsigned long long> &dst,
                                     const double seconds)
{
  dst.fetch_add(static_cast<unsigned long long>(seconds * 1.0e9),
                std::memory_order_relaxed);
}

#ifdef WITH_OPENSUBDIV
/* V2.5: evaluate multiple dirty coarse faces in one OpenSubdiv batch.
 *
 * The CCG grids of different coarse faces are independent until the later
 * stitch phase, so batching only changes evaluator call granularity.
 */
/* SHAPEKEY_ADAPTIVE_BATCH_V261
 *
 * Hardened adaptive batching:
 * - tuning key includes thread count, mask state and face-corner complexity;
 * - scratch memory is capped both per worker and approximately in aggregate;
 * - batch size also preserves enough parallel jobs for the current machine;
 * - the existing 3% hysteresis keeps near-ties on the smaller/conservative batch.
 */
struct ShapeKeyBatchTuneState {
  int grid_area = 0;
  int face_bucket = 0;
  int max_grids_per_face = 0;
  int thread_count = 0;
  bool has_mask = false;
  bool warmup_done = false;
  int trial_cursor = 0;
  int best_batch = 1;
  double best_ms = 1.0e30;
  bool complete = false;
};

static int shape_key_batch_face_bucket(const int faces_num)
{
  int bucket = 32;
  while (bucket < faces_num && bucket < 16384) {
    bucket *= 2;
  }
  return bucket;
}

static int shape_key_batch_max_grids_per_face(const SubdivCCG &subdiv_ccg,
                                              const Span<int> dirty_face_indices)
{
  int max_grids_per_face = 1;
  for (const int face_index : dirty_face_indices) {
    max_grids_per_face = std::max(max_grids_per_face,
                                  int(subdiv_ccg.faces[face_index].size()));
  }
  return max_grids_per_face;
}

static ShapeKeyBatchTuneState &shape_key_batch_tune_state(
    const int grid_area,
    const int face_bucket,
    const int max_grids_per_face,
    const int thread_count,
    const bool has_mask)
{
  static thread_local Vector<ShapeKeyBatchTuneState> states;
  for (ShapeKeyBatchTuneState &state : states) {
    if (state.grid_area == grid_area &&
        state.face_bucket == face_bucket &&
        state.max_grids_per_face == max_grids_per_face &&
        state.thread_count == thread_count &&
        state.has_mask == has_mask)
    {
      return state;
    }
  }

  ShapeKeyBatchTuneState state;
  state.grid_area = grid_area;
  state.face_bucket = face_bucket;
  state.max_grids_per_face = max_grids_per_face;
  state.thread_count = thread_count;
  state.has_mask = has_mask;
  states.append(state);
  return states.last();
}

static int shape_key_batch_memory_cap(const SubdivCCG &subdiv_ccg,
                                      const Span<int> dirty_face_indices,
                                      const int max_grids_per_face,
                                      const int thread_count)
{
  const size_t bytes_per_point = sizeof(OpenSubdiv_PatchCoord) + sizeof(int) +
                                 sizeof(float3) * 3;
  const size_t bytes_per_face = size_t(max_grids_per_face) *
                                size_t(subdiv_ccg.grid_area) * bytes_per_point;
  if (bytes_per_face == 0) {
    return 1;
  }

  constexpr size_t max_bytes_per_worker = size_t(1) * 1024 * 1024;
  constexpr size_t max_total_scratch = size_t(32) * 1024 * 1024;
  const int effective_workers = std::max(
      1, std::min(thread_count, int(dirty_face_indices.size())));
  const size_t total_limited_per_worker = std::max(
      size_t(1), max_total_scratch / size_t(effective_workers));
  const size_t worker_budget = std::min(
      max_bytes_per_worker, total_limited_per_worker);

  int memory_cap = int(worker_budget / bytes_per_face);
  memory_cap = std::clamp(memory_cap, 1, 16);

  const int desired_jobs = std::max(
      1, std::min(int(dirty_face_indices.size()), thread_count * 2));
  const int parallelism_cap = std::max(
      1, int(dirty_face_indices.size()) / desired_jobs);

  return std::clamp(std::min(memory_cap, parallelism_cap), 1, 16);
}

static int shape_key_batch_next_trial(ShapeKeyBatchTuneState &state,
                                      const int max_batch)
{
  static constexpr int candidates[] = {1, 2, 4, 8, 16};
  constexpr int candidates_num = int(sizeof(candidates) / sizeof(candidates[0]));

  while (state.trial_cursor < candidates_num &&
         candidates[state.trial_cursor] > max_batch)
  {
    state.trial_cursor++;
  }

  if (state.trial_cursor >= candidates_num) {
    state.complete = true;
    return std::clamp(state.best_batch, 1, max_batch);
  }
  return candidates[state.trial_cursor];
}

static void shape_key_batch_record_trial(ShapeKeyBatchTuneState &state,
                                         const int tested_batch,
                                         const double eval_ms,
                                         const int max_batch)
{
  if (eval_ms > 0.0 &&
      (state.best_ms >= 1.0e29 || eval_ms < state.best_ms * 0.97))
  {
    state.best_ms = eval_ms;
    state.best_batch = tested_batch;
  }

  state.trial_cursor++;
  shape_key_batch_next_trial(state, max_batch);
  if (state.complete) {
    state.best_batch = std::clamp(state.best_batch, 1, max_batch);
  }
}

/* Evaluate one prepared batch. Both whole-face and tiled paths use the
 * same displacement, derivative repair and Mask semantics. */
static void subdiv_ccg_eval_prepared_batch(
    Subdiv &subdiv,
    SubdivCCG &subdiv_ccg,
    SubdivCCGMaskEvaluator *mask_evaluator,
    SubdivCCGFaceBatchScratch &scratch,
    const int points_num,
    SubdivCCGBatchProfile *profile,
    const bool preserve_native_derivatives,
    const bool update_masks,
    const int first_element = -1,
    LimitBuildS08 *limit_build = nullptr)
{
  const double profile_osd_start = profile ? BLI_time_now_seconds() : 0.0;
  const auto element_at = [&](const int i) {
    return first_element >= 0 ? first_element + i : scratch.elements[i];
  };
  const auto *source = limit_build ? limit_build->source.get() : nullptr;
  /* Both full-batch callers enumerate increasing destination indices.
   * Skip cache bookkeeping entirely outside the bounded grid prefix. */
  if (source && (scratch.limit_compaction_declined ||
                 int64_t(element_at(0)) >= int64_t(source->grids) * subdiv_ccg.grid_area)) {
    source = nullptr;
  }
  if (source) {
    try {
      if (scratch.missing_coords.size() < points_num ||
          scratch.missing_indices.size() < points_num) {
        scratch.missing_coords.reinitialize(points_num);
        scratch.missing_indices.reinitialize(points_num);
      }
    }
    catch (const std::bad_alloc &) {
      scratch.limit_compaction_declined = true;
      source = nullptr;
    }
  }
  int misses = points_num;
  if (source) {
    misses = 0;
    for (const int i : IndexRange(points_num)) {
      if (limit_sample_index_s08(*source, subdiv_ccg, element_at(i)) < 0) {
        scratch.missing_coords[misses] = scratch.patch_coords[i];
        scratch.missing_indices[misses++] = i;
      }
    }
  }
  if (misses) {
    subdiv.evaluator->eval_output->evaluatePatchesLimit(
        source ? scratch.missing_coords.data() : scratch.patch_coords.data(),
        misses,
        reinterpret_cast<float *>(scratch.positions.data()),
        reinterpret_cast<float *>(scratch.dPdu.data()),
        reinterpret_cast<float *>(scratch.dPdv.data()));
  }
  if (source) {
    /* Compact results are scattered backwards: destination indices are
     * strictly increasing and never smaller than their packed index. */
    for (int i = misses - 1; i >= 0; --i) {
      const int dst = scratch.missing_indices[i];
      scratch.positions[dst] = scratch.positions[i];
      scratch.dPdu[dst] = scratch.dPdu[i];
      scratch.dPdv[dst] = scratch.dPdv[i];
    }
    int64_t checked = 0, mismatched = 0;
    for (const int i : IndexRange(points_num)) {
      const int64_t index = limit_sample_index_s08(*source, subdiv_ccg, element_at(i));
      if (index >= 0) {
        const LimitSampleS08 &sample = source->samples[index];
        scratch.positions[i] = sample.p;
        scratch.dPdu[i] = sample.du;
        scratch.dPdv[i] = sample.dv;
        /* Independent raw query, not eval_final_point (which repairs
         * derivatives and adds displacement). Sample the first eight hits
         * in each batch, before the usual derivative repair. */
        if (limit_build->verify_hits && checked < 8) {
          LimitSampleS08 fresh;
          subdiv.evaluator->eval_output->evaluatePatchesLimit(
              &scratch.patch_coords[i], 1, fresh.p, fresh.du, fresh.dv);
          ++checked;
          if (std::memcmp(&sample.p, &fresh.p, sizeof(float3)) ||
              std::memcmp(&sample.du, &fresh.du, sizeof(float3)) ||
              std::memcmp(&sample.dv, &fresh.dv, sizeof(float3))) {
            ++mismatched;
            scratch.positions[i] = fresh.p;
            scratch.dPdu[i] = fresh.du;
            scratch.dPdv[i] = fresh.dv;
          }
        }
      }
    }
    limit_build->checked.fetch_add(checked, std::memory_order_relaxed);
    limit_build->mismatched.fetch_add(mismatched, std::memory_order_relaxed);
    limit_build->reused.fetch_add(points_num - misses, std::memory_order_relaxed);
  }
  if (limit_build && limit_build->destination &&
      int64_t(element_at(0)) < int64_t(limit_build->destination->grids) * subdiv_ccg.grid_area) {
    auto &dst = *limit_build->destination;
    int64_t captured = 0, nonfinite = 0;
    for (const int i : IndexRange(points_num)) {
      const int64_t index = limit_sample_index_s08(dst, subdiv_ccg, element_at(i));
      if (index >= 0) {
        dst.samples[index] = {scratch.positions[i], scratch.dPdu[i], scratch.dPdv[i]};
        const auto finite = [](const float3 &v) {
          return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };
        nonfinite += !(finite(scratch.positions[i]) && finite(scratch.dPdu[i]) &&
                       finite(scratch.dPdv[i]));
        ++captured;
      }
    }
    limit_build->captured.fetch_add(captured, std::memory_order_relaxed);
    limit_build->nonfinite.fetch_add(nonfinite, std::memory_order_relaxed);
  }
  if (profile) {
    subdiv_ccg_profile_add_ns(
        profile->osd_ns, BLI_time_now_seconds() - profile_osd_start);
  }

  const double profile_displacement_start = profile ? BLI_time_now_seconds() : 0.0;
  for (const int i : IndexRange(points_num)) {
    const OpenSubdiv_PatchCoord &coord = scratch.patch_coords[i];
    /* The native scalar path repairs zero/equal tangents near singularities.
     * Keep this opt-in for full evaluation; existing local batch calls retain
     * their previous behavior through the default false parameter. */
    if (preserve_native_derivatives &&
        (math::is_zero(scratch.dPdu[i]) || math::is_zero(scratch.dPdv[i]) ||
         math::is_equal(scratch.dPdu[i], scratch.dPdv[i])))
    {
      eval_limit_point_and_derivatives(&subdiv,
                                      coord.ptex_face,
                                      coord.u,
                                      coord.v,
                                      scratch.positions[i],
                                      scratch.dPdu[i],
                                      scratch.dPdv[i]);
    }
    float3 displacement;
    eval_displacement(&subdiv,
                      coord.ptex_face,
                      coord.u,
                      coord.v,
                      scratch.dPdu[i],
                      scratch.dPdv[i],
                      displacement);
    const int element = first_element >= 0 ? first_element + i : scratch.elements[i];
    subdiv_ccg.positions[element] = scratch.positions[i] + displacement;
  }
  if (profile) {
    subdiv_ccg_profile_add_ns(
        profile->displacement_ns, BLI_time_now_seconds() - profile_displacement_start);
  }

  if (update_masks) {
    const double profile_mask_start = profile ? BLI_time_now_seconds() : 0.0;
    for (const int i : IndexRange(points_num)) {
      const OpenSubdiv_PatchCoord &coord = scratch.patch_coords[i];
      subdiv_ccg_eval_grid_element_mask(subdiv_ccg,
                                        mask_evaluator,
                                        coord.ptex_face,
                                        coord.u,
                                        coord.v,
                                        first_element >= 0 ? first_element + i : scratch.elements[i]);
    }
    if (profile) {
      subdiv_ccg_profile_add_ns(
          profile->mask_ns, BLI_time_now_seconds() - profile_mask_start);
    }
  }
}

static void subdiv_ccg_eval_displaced_faces_batch(
    Subdiv &subdiv,
    SubdivCCG &subdiv_ccg,
    const Span<int> face_ptex_offset,
    SubdivCCGMaskEvaluator *mask_evaluator,
    const Span<int> face_indices,
    SubdivCCGFaceBatchScratch &scratch,
    SubdivCCGBatchProfile *profile,
    const bool preserve_native_derivatives = false,
    const bool update_masks = true,
    LimitBuildS08 *limit_build = nullptr)
{
  const int grid_size = subdiv_ccg.grid_size;
  const int grid_area = subdiv_ccg.grid_area;
  const float grid_size_1_inv = 1.0f / float(grid_size - 1);

  int points_num = 0;
  for (const int face_index : face_indices) {
    points_num += subdiv_ccg.faces[face_index].size() * grid_area;
  }
  if (points_num == 0) {
    return;
  }

  const double profile_coord_start = profile ? BLI_time_now_seconds() : 0.0;

  scratch.patch_coords.reinitialize(points_num);
  scratch.elements.reinitialize(points_num);
  scratch.positions.reinitialize(points_num);
  scratch.dPdu.reinitialize(points_num);
  scratch.dPdv.reinitialize(points_num);

  int batch_i = 0;
  for (const int face_index : face_indices) {
    const IndexRange face = subdiv_ccg.faces[face_index];
    const bool regular = face.size() == 4;
    const int base_ptex_face_index = face_ptex_offset[face_index];

    for (int corner = 0; corner < face.size(); corner++) {
      const int grid_index = face.start() + corner;
      const IndexRange range = grid_range(grid_area, grid_index);

      for (int y = 0; y < grid_size; y++) {
        const float grid_v = y * grid_size_1_inv;
        for (int x = 0; x < grid_size; x++, batch_i++) {
          const float grid_u = x * grid_size_1_inv;

          int ptex_face_index;
          float u;
          float v;
          if (regular) {
            ptex_face_index = base_ptex_face_index;
            rotate_grid_to_quad(corner, grid_u, grid_v, &u, &v);
          }
          else {
            ptex_face_index = base_ptex_face_index + corner;
            u = 1.0f - grid_v;
            v = 1.0f - grid_u;
          }

          scratch.patch_coords[batch_i] = {ptex_face_index, u, v};
          scratch.elements[batch_i] = range[CCG_grid_xy_to_index(grid_size, x, y)];
        }
      }
    }
  }

  BLI_assert(batch_i == points_num);

  if (profile) {
    profile->faces.fetch_add(
        static_cast<unsigned long long>(face_indices.size()), std::memory_order_relaxed);
    profile->points.fetch_add(
        static_cast<unsigned long long>(points_num), std::memory_order_relaxed);
    subdiv_ccg_profile_add_ns(
        profile->coord_ns, BLI_time_now_seconds() - profile_coord_start);
  }

  subdiv_ccg_eval_prepared_batch(subdiv, subdiv_ccg, mask_evaluator, scratch,
                                 points_num, profile, preserve_native_derivatives, update_masks,
                                 -1, limit_build);
}

/* SUBDIV-PERF S04: partition the flattened CCG sample lattice rather than
 * coarse faces. Scratch is bounded even when a single grid exceeds the
 * previous per-worker face budget. The evaluator is read-only here, as in
 * the existing parallel face-batch path. Stitch/normals remain with caller. */
static bool subdiv_ccg_eval_tiled_batch_s04(SubdivCCG &ccg,
                                           Subdiv &subdiv,
                                           const Span<int> face_ptex_offset,
                                           SubdivCCGMaskEvaluator *mask_evaluator,
                                           const bool update_masks,
                                           LimitBuildS08 *limit_build)
{
  const auto reject = [](const char *reason) {
    std::printf("[SUBDIV_S04_TILED_BATCH] mode=FALLBACK reason=%s\n", reason);
    return false;
  };
  const int64_t total = ccg.positions.size();
  if (total <= 0 || total > std::numeric_limits<int>::max() ||
      ccg.grid_to_face_map.size() != ccg.grids_num) {
    return reject("INDEX_RANGE");
  }
  /* Validate the mapping before any destination write. Each flattened
   * interval then owns distinct destination samples, even inside a face. */
  for (const int face_i : ccg.faces.index_range()) {
    const IndexRange face = ccg.faces[face_i];
    if (face.is_empty() || face.start() < 0 || face.one_after_last() > ccg.grids_num ||
        int64_t(face_ptex_offset[face_i + 1]) - face_ptex_offset[face_i] !=
            (face.size() == 4 ? 1 : face.size()) || face_ptex_offset[face_i] < 0) {
      return reject("FACE_LAYOUT");
    }
    for (const int grid : face) {
      if (ccg.grid_to_face_map[grid] != face_i) { return reject("GRID_FACE_MAP"); }
    }
  }
  constexpr int64_t total_budget = 16 * 1024 * 1024;
  constexpr int64_t worker_budget = 1024 * 1024;
  /* Tiled destination indices are contiguous; only the face-batch path
   * needs an explicit scatter directory. */
  const int64_t bytes_per_point = sizeof(OpenSubdiv_PatchCoord) + 3 * sizeof(float3) +
      (limit_build && limit_build->source ? sizeof(OpenSubdiv_PatchCoord) + sizeof(int) : 0);
  const int threads = std::max(1, BLI_system_thread_count());
  const int64_t budget = std::min(worker_budget, total_budget / threads);
  const int tile_points = int(std::min(total, budget / bytes_per_point));
  if (tile_points <= 0) { return reject("SCRATCH_LIMIT"); }
  const int64_t chunks = (total + tile_points - 1) / tile_points;
  const int lanes = int(std::min<int64_t>(threads, chunks));
  /* Allocate fixed-capacity scratch before the first write. The last short
   * chunk uses only the leading count; no resize or extra TLS allocation. */
  Array<SubdivCCGFaceBatchScratch> scratch(lanes);
  for (SubdivCCGFaceBatchScratch &local : scratch) {
    local.patch_coords.reinitialize(tile_points);
    local.positions.reinitialize(tile_points);
    local.dPdu.reinitialize(tile_points);
    local.dPdv.reinitialize(tile_points);
  }
  const int side = ccg.grid_size;
  const int area = ccg.grid_area;
  const float inv = 1.0f / float(side - 1);
  static_assert(sizeof(int) >= 4);
  SubdivCCGBatchProfile profile_data;
  SubdivCCGBatchProfile *profile = bke::sculpt_cold_v01::path() ? &profile_data : nullptr;
  threading::parallel_for(IndexRange(lanes), 1, [&](const IndexRange lane_range) {
    for (const int lane : lane_range) {
      SubdivCCGFaceBatchScratch &local = scratch[lane];
      for (int64_t chunk = lane; chunk < chunks; chunk += lanes) {
        const int64_t start = chunk * tile_points;
        const int count = int(std::min<int64_t>(tile_points, total - start));
        const double coord_start = profile ? BLI_time_now_seconds() : 0.0;
        int batch_i = 0;
        while (batch_i < count) {
          const int64_t flat = start + batch_i;
          const int grid = int(flat / area);
          const int first = int(flat % area);
          const int span = std::min(area - first, count - batch_i);
          const int face_i = ccg.grid_to_face_map[grid];
          const IndexRange face = ccg.faces[face_i];
          const int corner = int(grid - face.start());
          const bool regular = face.size() == 4;
          const int ptex = face_ptex_offset[face_i] + (regular ? 0 : corner);
          /* Compute division/remainder once at the grid-span boundary.
           * Advance exact integer row/column coordinates thereafter; still
           * multiply by inv for each coordinate (no accumulated float step). */
          int x = first % side, y = first / side;
          for (int j = 0; j < span; ++j, ++batch_i) {
            const float grid_u = x * inv, grid_v = y * inv;
            float u, v;
            if (regular) {
              rotate_grid_to_quad(corner, grid_u, grid_v, &u, &v);
            }
            else {
              u = 1.0f - grid_v;
              v = 1.0f - grid_u;
            }
            local.patch_coords[batch_i] = {ptex, u, v};
            if (++x == side) { x = 0; ++y; }
          }
        }
        if (profile) {
          profile->points.fetch_add(count, std::memory_order_relaxed);
          subdiv_ccg_profile_add_ns(profile->coord_ns, BLI_time_now_seconds() - coord_start);
        }
        subdiv_ccg_eval_prepared_batch(subdiv, ccg, mask_evaluator, local, count,
                                       profile, true, update_masks, int(start), limit_build);
      }
    }
  });
  if (profile) {
    bke::sculpt_cold_v01::event(
        "CCG_TILED_PROFILE_S05",
        "points=%llu coord_worker_ms=%.3f osd_worker_ms=%.3f displacement_worker_ms=%.3f mask_worker_ms=%.3f",
        profile->points.load(), double(profile->coord_ns.load()) / 1e6,
        double(profile->osd_ns.load()) / 1e6, double(profile->displacement_ns.load()) / 1e6,
        double(profile->mask_ns.load()) / 1e6);
  }
  std::printf("[SUBDIV_S04_TILED_BATCH] mode=TILED points=%lld chunks=%lld lanes=%d "
              "tile_points=%d scratch_bytes=%lld\n",
              static_cast<long long>(total), static_cast<long long>(chunks), lanes, tile_points,
              static_cast<long long>(int64_t(lanes) * tile_points * bytes_per_point));
  return true;
}

static bool subdiv_ccg_eval_full_batch_v01(SubdivCCG &subdiv_ccg,
                                          Subdiv &subdiv,
                                          const Span<int> face_ptex_offset,
                                          SubdivCCGMaskEvaluator *mask_evaluator,
                                          const bool update_masks,
                                          LimitBuildS08 *limit_build)
{
  const char *env = std::getenv("BLENDER_MULTIRES_CCG_FULL_BATCH");
  const char *tiled_env = std::getenv("BLENDER_MULTIRES_CCG_TILED_BATCH_S04");
  const bool tiled = tiled_env && tiled_env[0] == '1' && tiled_env[1] == '\0';
  const bool face_forced = env && env[0] == '1' && env[1] == '\0';
  const char *auto_env = std::getenv("BLENDER_MULTIRES_CCG_AUTO_BATCH_S05");
  const bool automatic = !tiled && !face_forced && auto_env &&
                         auto_env[0] == '1' && auto_env[1] == '\0';
  if (!tiled && !face_forced && !automatic) {
    return false;
  }
  const auto reject = [](const char *reason) {
    std::printf("[MULTIRES_CCG_FULL_BATCH_V01] mode=LEGACY reason=%s\n", reason);
    return false;
  };
  if (!subdiv.displacement_evaluator || !subdiv.evaluator ||
      !subdiv.evaluator->eval_output || !subdiv.topology_refiner) {
    return reject("EVALUATOR");
  }
  const int num_faces = subdiv.topology_refiner->base_level().GetNumFaces();
  if (num_faces <= 0 || num_faces != subdiv_ccg.faces.size() ||
      face_ptex_offset.size() != num_faces + 1 || subdiv_ccg.grid_area <= 0 ||
      subdiv_ccg.grid_size <= 1 ||
      int64_t(subdiv_ccg.grid_size) * subdiv_ccg.grid_size != subdiv_ccg.grid_area ||
      subdiv_ccg.positions.size() != int64_t(subdiv_ccg.grids_num) * subdiv_ccg.grid_area ||
      (!subdiv_ccg.masks.is_empty() &&
       subdiv_ccg.masks.size() != subdiv_ccg.positions.size())) {
    return reject("LAYOUT");
  }
  int max_corners = 0;
  for (const int face_i : IndexRange(num_faces)) {
    max_corners = std::max(max_corners, int(subdiv_ccg.faces[face_i].size()));
  }
  if (max_corners <= 0 || subdiv_ccg.faces.total_size() != subdiv_ccg.grids_num) {
    return reject("CORNERS");
  }
  if (tiled) {
    return subdiv_ccg_eval_tiled_batch_s04(subdiv_ccg, subdiv, face_ptex_offset,
                                          mask_evaluator, update_masks, limit_build);
  }
  /* Up to 1 MiB per worker, with a 16 MiB target split over reported CPU threads.
   * Nothing is reserved up front. Oversized individual faces use native scalar
   * evaluation; never allocate scratch proportional to the entire dense mesh. */
  const int threads = std::max(1, BLI_system_thread_count());
  const int64_t scratch_budget = std::min<int64_t>(1024 * 1024,
                                                   (16 * 1024 * 1024) / threads);
  const int64_t bytes_per_point = sizeof(OpenSubdiv_PatchCoord) + sizeof(int) +
                                  3 * sizeof(float3) +
      (limit_build && limit_build->source ? sizeof(OpenSubdiv_PatchCoord) + sizeof(int) : 0);
  const int64_t face_points = int64_t(max_corners) * subdiv_ccg.grid_area;
  /* Compare before multiplication. The automatic route does not attempt
   * the face batch when its largest face cannot fit, and does not change
   * the arithmetic of either native kernel. */
  const bool fits = face_points <= scratch_budget / bytes_per_point;
  if (automatic) {
    bke::sculpt_cold_v01::event(
        "CCG_AUTO_BATCH_S05", "choice=%s face_points=%lld budget=%lld threads=%d",
        fits ? "FACE" : "TILED", static_cast<long long>(face_points),
        static_cast<long long>(scratch_budget), threads);
    if (!fits) {
      return subdiv_ccg_eval_tiled_batch_s04(subdiv_ccg, subdiv, face_ptex_offset,
                                            mask_evaluator, update_masks, limit_build);
    }
  }
  if (!fits) {
    return reject("SCRATCH_LIMIT");
  }
  const int64_t bytes_per_face = face_points * bytes_per_point;
  const int batch_faces = int(std::min<int64_t>(8, scratch_budget / bytes_per_face));
  const int chunks = int((int64_t(num_faces) + batch_faces - 1) / batch_faces);
  threading::EnumerableThreadSpecific<SubdivCCGFaceBatchScratch> scratch;
  threading::parallel_for(IndexRange(chunks), 1, [&](const IndexRange range) {
    SubdivCCGFaceBatchScratch &local = scratch.local();
    for (const int chunk : range) {
      const int start = chunk * batch_faces;
      const int count = std::min(batch_faces, num_faces - start);
      int indices[8];
      for (int i = 0; i < count; i++) {
        indices[i] = start + i;
      }
      subdiv_ccg_eval_displaced_faces_batch(subdiv,
                                           subdiv_ccg,
                                           face_ptex_offset,
                                           mask_evaluator,
                                           Span<int>(indices, count),
                                           local,
                                           nullptr,
                                           true,
                                           update_masks,
                                           limit_build);
    }
  });
  std::printf("[MULTIRES_CCG_FULL_BATCH_V01] mode=BATCH faces=%d batch_faces=%d "
              "scratch_per_worker_max_kib=%.1f\n",
              num_faces, batch_faces, double(bytes_per_face * batch_faces) / 1024.0);
  return true;
}

#endif
#endif

bool BKE_subdiv_ccg_region_grid_footprint(const SubdivCCG &ccg,
                                           const IndexMask &face_mask,
                                           Set<int> &r_grids)
{
#ifdef WITH_OPENSUBDIV
  if (!ccg.subdiv || !ccg.subdiv->topology_refiner || ccg.grid_size < 2 || ccg.grids_num <= 0 ||
      int64_t(ccg.grid_area) != int64_t(ccg.grid_size) * ccg.grid_size ||
      ccg.positions.size() != int64_t(ccg.grids_num) * ccg.grid_area ||
      (!ccg.normals.is_empty() && ccg.normals.size() != ccg.positions.size()) ||
      (!ccg.masks.is_empty() && ccg.masks.size() != ccg.positions.size()))
  {
    return false;
  }
  const auto &level = ccg.subdiv->topology_refiner->base_level();
  if (ccg.faces.size() != level.GetNumFaces() ||
      ccg.adjacent_edges.size() != level.GetNumEdges() ||
      ccg.adjacent_verts.size() != level.GetNumVertices()) {
    return false;
  }

  Set<int> grids, edges, verts;
  bool valid = true;
  face_mask.foreach_index([&](const int face) {
    if (!ccg.faces.index_range().contains(face)) {
      valid = false;
      return;
    }
    const IndexRange face_grids = ccg.faces[face];
    if (face_grids.is_empty() || face_grids.start() < 0 ||
        face_grids.one_after_last() > ccg.grids_num)
    {
      valid = false;
      return;
    }
    for (const int grid : face_grids) {
      grids.add(grid);
    }
    const auto face_edges = level.GetFaceEdges(face);
    const auto face_verts = level.GetFaceVertices(face);
    edges.add_multiple({face_edges.begin(), face_edges.size()});
    verts.add_multiple({face_verts.begin(), face_verts.size()});
  });
  const auto include_coord = [&](const SubdivCCGCoord &coord) {
    if (!IndexRange(ccg.grids_num).contains(coord.grid_index) ||
        !IndexRange(ccg.grid_size).contains(coord.x) ||
        !IndexRange(ccg.grid_size).contains(coord.y))
    {
      valid = false;
      return;
    }
    grids.add(coord.grid_index);
  };
  if (!valid) {
    return false;
  }
  for (const int edge : edges) {
    if (!ccg.adjacent_edges.index_range().contains(edge)) {
      return false;
    }
    const auto &boundary = ccg.adjacent_edges[edge].boundary_coords;
    if (boundary.is_empty()) {
      return false;
    }
    if (boundary.size() == 1) {
      continue;
    }
    for (const auto &row : boundary) {
      if (row.size() != int64_t(ccg.grid_size) * 2) {
        return false;
      }
      for (const int i : IndexRange(1, row.size() - 2)) {
        include_coord(row[i]);
      }
    }
  }
  for (const int vert : verts) {
    if (!ccg.adjacent_verts.index_range().contains(vert)) {
      return false;
    }
    const auto &corners = ccg.adjacent_verts[vert].corner_coords;
    if (corners.is_empty()) {
      return false;
    }
    if (corners.size() > 1) {
      for (const SubdivCCGCoord &coord : corners) {
        include_coord(coord);
      }
    }
  }
  if (!valid) {
    return false;
  }
  r_grids = std::move(grids);
  return true;
#else
  UNUSED_VARS(ccg, face_mask, r_grids);
  return false;
#endif
}

bool BKE_subdiv_ccg_can_evaluate_faces_existing(const SubdivCCG &subdiv_ccg,
                                                Subdiv &subdiv,
                                                const IndexMask &face_mask)
{
#ifdef WITH_OPENSUBDIV
  if (face_mask.is_empty()) {
    return true;
  }
  const opensubdiv::TopologyRefinerImpl *topology_refiner = subdiv.topology_refiner;
  if (topology_refiner == nullptr) {
    return false;
  }
  const int num_faces = topology_refiner->base_level().GetNumFaces();
  if (num_faces != subdiv_ccg.faces.size()) {
    return false;
  }
  const Span<int> face_ptex_offset = face_ptex_offset_get(&subdiv);
  if (face_ptex_offset.size() != subdiv_ccg.faces.size() + 1) {
    return false;
  }
  bool valid = true;
  face_mask.foreach_index([&](const int face_index) {
    if (face_index < 0 || face_index >= num_faces) {
      valid = false;
    }
  });
  return valid;
#else
  UNUSED_VARS(subdiv_ccg, subdiv, face_mask);
  return false;
#endif
}

bool BKE_subdiv_ccg_evaluate_faces_existing(
    SubdivCCG &subdiv_ccg,
    Subdiv &subdiv,
    const IndexMask &face_mask,
    SubdivCCGMaskEvaluator *mask_evaluator,
    const bool update_masks)
{
#ifdef WITH_OPENSUBDIV
  /* SHAPEKEY_CCG_PROFILE_V22B */
  const char *shape_key_trace_env = std::getenv("BLENDER_SHAPEKEY_LOCAL_TRACE");
  const bool shape_key_trace = shape_key_trace_env != nullptr &&
                               shape_key_trace_env[0] != '\0' &&
                               shape_key_trace_env[0] != '0';
  const double profile_total_start = BLI_time_now_seconds();

  if (face_mask.is_empty()) {
    return true;
  }

  if (!BKE_subdiv_ccg_can_evaluate_faces_existing(subdiv_ccg, subdiv, face_mask)) {
    return false;
  }
  const Span<int> face_ptex_offset = face_ptex_offset_get(&subdiv);

  BKE_subdiv_ccg_invalidate_sculpt_publication(subdiv_ccg);

  /* SHAPEKEY_LOCAL_CCG_V261
   * Hardened automatic OpenSubdiv batch tuning. One candidate is measured per
   * slider update; geometry is never evaluated multiple times just for tuning. */
  threading::EnumerableThreadSpecific<SubdivCCGFaceBatchScratch> face_batch_scratch;
  SubdivCCGBatchProfile batch_profile;
  const bool can_batch_displaced =
      subdiv.displacement_evaluator != nullptr && subdiv.evaluator != nullptr &&
      subdiv.evaluator->eval_output != nullptr;

  Vector<int> dirty_face_indices;
  if (can_batch_displaced) {
    dirty_face_indices.reserve(face_mask.size());
    face_mask.foreach_index([&](const int face_index) { dirty_face_indices.append(face_index); });
  }

  const int system_threads = std::max(1, BLI_system_thread_count());
  const bool has_mask = update_masks && mask_evaluator != nullptr;
  const int max_grids_per_face = dirty_face_indices.is_empty() ?
                                     1 :
                                     shape_key_batch_max_grids_per_face(
                                         subdiv_ccg, dirty_face_indices);

  int forced_batch = 0;
  if (const char *batch_env = std::getenv("BLENDER_SHAPEKEY_BATCH_FACES")) {
    const int requested = std::atoi(batch_env);
    if (requested > 0) {
      forced_batch = std::clamp(requested, 1, 32);
    }
  }

  int batch_faces = forced_batch > 0 ? forced_batch : 1;
  int max_auto_batch = 1;
  ShapeKeyBatchTuneState *tune_state = nullptr;
  bool tune_warmup = false;
  bool tune_trial = false;

  if (can_batch_displaced && forced_batch == 0 && !dirty_face_indices.is_empty()) {
    max_auto_batch = shape_key_batch_memory_cap(
        subdiv_ccg, dirty_face_indices, max_grids_per_face, system_threads);
    const int face_bucket = shape_key_batch_face_bucket(int(dirty_face_indices.size()));
    tune_state = &shape_key_batch_tune_state(subdiv_ccg.grid_area,
                                             face_bucket,
                                             max_grids_per_face,
                                             system_threads,
                                             has_mask);

    if (!tune_state->warmup_done) {
      batch_faces = std::min(4, max_auto_batch);
      tune_warmup = true;
    }
    else if (!tune_state->complete) {
      batch_faces = shape_key_batch_next_trial(*tune_state, max_auto_batch);
      tune_trial = !tune_state->complete;
    }
    else {
      batch_faces = std::clamp(tune_state->best_batch, 1, max_auto_batch);
    }
  }

  const bool collect_batch_profile =
      shape_key_trace &&
      (forced_batch > 0 || (tune_state != nullptr && tune_state->complete));

  const double profile_eval_start = BLI_time_now_seconds();
  if (can_batch_displaced) {
    const int chunks_num =
        (int(dirty_face_indices.size()) + batch_faces - 1) / batch_faces;

    threading::parallel_for(
        IndexRange(chunks_num),
        1,
        [&](const IndexRange chunk_range) {
          for (const int chunk_i : chunk_range) {
            const int start = chunk_i * batch_faces;
            const int size = std::min(
                batch_faces, int(dirty_face_indices.size()) - start);
            subdiv_ccg_eval_displaced_faces_batch(
                subdiv,
                subdiv_ccg,
                face_ptex_offset,
                mask_evaluator,
                dirty_face_indices.as_span().slice(start, size),
                face_batch_scratch.local(),
                collect_batch_profile ? &batch_profile : nullptr, false, update_masks);
          }
        });
  }
  else {
    face_mask.foreach_index(
        [&](const int face_index) {
          if (subdiv_ccg.faces[face_index].size() == 4) {
            subdiv_ccg_eval_regular_grid(
                subdiv, subdiv_ccg, face_ptex_offset, mask_evaluator, face_index, update_masks);
          }
          else {
            subdiv_ccg_eval_special_grid(
                subdiv, subdiv_ccg, face_ptex_offset, mask_evaluator, face_index, update_masks);
          }
        },
        exec_mode::grain_size(8));
  }
  const double profile_eval_ms = (BLI_time_now_seconds() - profile_eval_start) * 1000.0;

  if (tune_state != nullptr) {
    if (tune_warmup) {
      tune_state->warmup_done = true;
      if (shape_key_trace) {
        std::printf(
            "[SHAPEKEY_AUTOTUNE] phase=WARMUP grid_area=%d bucket=%d "
            "threads=%d mask=%d corners=%d batch=%d max=%d eval=%.3fms\n",
            subdiv_ccg.grid_area,
            tune_state->face_bucket,
            system_threads,
            has_mask ? 1 : 0,
            max_grids_per_face,
            batch_faces,
            max_auto_batch,
            profile_eval_ms);
      }
    }
    else if (tune_trial) {
      shape_key_batch_record_trial(
          *tune_state, batch_faces, profile_eval_ms, max_auto_batch);
      if (shape_key_trace) {
        std::printf(
            "[SHAPEKEY_AUTOTUNE] phase=%s grid_area=%d bucket=%d "
            "threads=%d mask=%d corners=%d batch=%d max=%d "
            "eval=%.3fms best=%d best_ms=%.3fms\n",
            tune_state->complete ? "LOCKED" : "TRIAL",
            subdiv_ccg.grid_area,
            tune_state->face_bucket,
            system_threads,
            has_mask ? 1 : 0,
            max_grids_per_face,
            batch_faces,
            max_auto_batch,
            profile_eval_ms,
            tune_state->best_batch,
            tune_state->best_ms);
      }
    }
  }

  if (shape_key_trace && can_batch_displaced) {
    if (collect_batch_profile) {
      const double ns_to_ms = 1.0e-6;
      std::printf(
          "[SHAPEKEY_BATCH] mode=%s batch_faces=%d faces=%llu points=%llu "
          "coord_cpu=%.3fms osd_cpu=%.3fms disp_cpu=%.3fms mask_cpu=%.3fms\n",
          forced_batch > 0 ? "FORCED" : "AUTO_LOCKED",
          batch_faces,
          batch_profile.faces.load(std::memory_order_relaxed),
          batch_profile.points.load(std::memory_order_relaxed),
          double(batch_profile.coord_ns.load(std::memory_order_relaxed)) * ns_to_ms,
          double(batch_profile.osd_ns.load(std::memory_order_relaxed)) * ns_to_ms,
          double(batch_profile.displacement_ns.load(std::memory_order_relaxed)) * ns_to_ms,
          double(batch_profile.mask_ns.load(std::memory_order_relaxed)) * ns_to_ms);
    }
    else {
      std::printf(
          "[SHAPEKEY_BATCH] mode=AUTO_TUNING batch_faces=%d faces=%d "
          "detail_profile=OFF\n",
          batch_faces,
          int(dirty_face_indices.size()));
    }
  }

  double profile_stitch_ms = 0.0;
  double profile_normals_ms = 0.0;
  if (shape_key_ccg_reuse_adjacency_enabled()) {
    shape_key_ccg_stitch_update_normals(
        subdiv_ccg, face_mask, profile_stitch_ms, profile_normals_ms, update_masks);
  }
  else {
    const double profile_stitch_start = BLI_time_now_seconds();
    BKE_subdiv_ccg_average_stitch_faces(subdiv_ccg, face_mask, nullptr, update_masks);
    profile_stitch_ms = (BLI_time_now_seconds() - profile_stitch_start) * 1000.0;

    const double profile_normals_start = BLI_time_now_seconds();
    BKE_subdiv_ccg_update_normals(subdiv_ccg, face_mask, nullptr, update_masks);
    profile_normals_ms = (BLI_time_now_seconds() - profile_normals_start) * 1000.0;
  }
  const double profile_total_ms = (BLI_time_now_seconds() - profile_total_start) * 1000.0;

  if (shape_key_trace) {
    std::printf(
        "[SHAPEKEY_CCG] faces=%lld eval=%.3fms stitch=%.3fms normals=%.3fms total=%.3fms\n",
        static_cast<long long>(face_mask.size()),
        profile_eval_ms,
        profile_stitch_ms,
        profile_normals_ms,
        profile_total_ms);
  }
  return true;
#else
  UNUSED_VARS(subdiv_ccg, subdiv, face_mask, mask_evaluator, update_masks);
  return false;
#endif
}

static void subdiv_ccg_allocate_adjacent_edges(SubdivCCG &subdiv_ccg, const int num_edges)
{
  subdiv_ccg.adjacent_edges = Array<SubdivCCGAdjacentEdge>(num_edges, SubdivCCGAdjacentEdge{});
}

static SubdivCCGCoord subdiv_ccg_coord(int grid_index, int x, int y)
{
  SubdivCCGCoord coord{};
  coord.grid_index = grid_index;
  coord.x = x;
  coord.y = y;
  return coord;
}

/* Returns storage where boundary elements are to be stored. */
static MutableSpan<SubdivCCGCoord> subdiv_ccg_adjacent_edge_add_face(
    const int num_elements, SubdivCCGAdjacentEdge &adjacent_edge)
{
  Array<SubdivCCGCoord> coords(num_elements);
  adjacent_edge.boundary_coords.append(std::move(coords));
  return adjacent_edge.boundary_coords[adjacent_edge.boundary_coords.size() - 1];
}

static void subdiv_ccg_init_faces_edge_neighborhood(SubdivCCG &subdiv_ccg)
{
  Subdiv *subdiv = subdiv_ccg.subdiv;
  const OffsetIndices<int> faces = subdiv_ccg.faces;
  const OpenSubdiv::Far::TopologyLevel &base_level = subdiv->topology_refiner->base_level();
  const int num_edges = base_level.GetNumEdges();
  const int grid_size = subdiv_ccg.grid_size;
  if (num_edges == 0) {
    /* Early output, nothing to do in this case. */
    return;
  }
  subdiv_ccg_allocate_adjacent_edges(subdiv_ccg, num_edges);

  /* Store adjacency for all faces. */
  for (const int face_index : faces.index_range()) {
    const IndexRange face = faces[face_index];
    const int num_face_grids = face.size();
    const OpenSubdiv::Far::ConstIndexArray face_vertices = base_level.GetFaceVertices(face_index);
    /* Note that order of edges is same as order of MLoops, which also
     * means it's the same as order of grids. */
    const OpenSubdiv::Far::ConstIndexArray face_edges = base_level.GetFaceEdges(face_index);
    /* Store grids adjacency for this edge. */
    for (int corner = 0; corner < num_face_grids; corner++) {
      const int vertex_index = face_vertices[corner];
      const int edge_index = face_edges[corner];
      const OpenSubdiv::Far::ConstIndexArray edge_vertices = base_level.GetEdgeVertices(
          edge_index);
      const bool is_edge_flipped = (edge_vertices[0] != vertex_index);
      /* Grid which is adjacent to the current corner. */
      const int current_grid_index = face.start() + corner;
      /* Grid which is adjacent to the next corner. */
      const int next_grid_index = face.start() + (corner + 1) % num_face_grids;
      /* Add new face to the adjacent edge. */
      SubdivCCGAdjacentEdge &adjacent_edge = subdiv_ccg.adjacent_edges[edge_index];
      MutableSpan<SubdivCCGCoord> boundary_coords = subdiv_ccg_adjacent_edge_add_face(
          grid_size * 2, adjacent_edge);
      /* Fill CCG elements along the edge. */
      int boundary_element_index = 0;
      if (is_edge_flipped) {
        for (int i = 0; i < grid_size; i++) {
          boundary_coords[boundary_element_index++] = subdiv_ccg_coord(
              next_grid_index, grid_size - i - 1, grid_size - 1);
        }
        for (int i = 0; i < grid_size; i++) {
          boundary_coords[boundary_element_index++] = subdiv_ccg_coord(
              current_grid_index, grid_size - 1, i);
        }
      }
      else {
        for (int i = 0; i < grid_size; i++) {
          boundary_coords[boundary_element_index++] = subdiv_ccg_coord(
              current_grid_index, grid_size - 1, grid_size - i - 1);
        }
        for (int i = 0; i < grid_size; i++) {
          boundary_coords[boundary_element_index++] = subdiv_ccg_coord(
              next_grid_index, i, grid_size - 1);
        }
      }
    }
  }
}

static void subdiv_ccg_allocate_adjacent_vertices(SubdivCCG &subdiv_ccg, const int num_vertices)
{
  subdiv_ccg.adjacent_verts = Array<SubdivCCGAdjacentVertex>(num_vertices,
                                                             SubdivCCGAdjacentVertex{});
}

/* Returns storage where corner elements are to be stored. This is a pointer
 * to the actual storage. */
static void subdiv_ccg_adjacent_vertex_add_face(SubdivCCGAdjacentVertex &adjacent_vertex,
                                                const int grid_index,
                                                const short x,
                                                const short y)
{
  adjacent_vertex.corner_coords.append(SubdivCCGCoord{grid_index, x, y});
}

static void subdiv_ccg_init_faces_vertex_neighborhood(SubdivCCG &subdiv_ccg)
{
  Subdiv *subdiv = subdiv_ccg.subdiv;
  const OffsetIndices<int> faces = subdiv_ccg.faces;
  const opensubdiv::TopologyRefinerImpl *topology_refiner = subdiv->topology_refiner;
  const int num_vertices = topology_refiner->base_level().GetNumVertices();
  const int grid_size = subdiv_ccg.grid_size;
  if (num_vertices == 0) {
    /* Early output, nothing to do in this case. */
    return;
  }
  subdiv_ccg_allocate_adjacent_vertices(subdiv_ccg, num_vertices);
  /* Store adjacency for all faces. */
  for (const int face_index : faces.index_range()) {
    const IndexRange face = faces[face_index];
    const int num_face_grids = face.size();
    const OpenSubdiv::Far::ConstIndexArray face_vertices =
        topology_refiner->base_level().GetFaceVertices(face_index);
    for (int corner = 0; corner < num_face_grids; corner++) {
      const int vertex_index = face_vertices[corner];
      /* Grid which is adjacent to the current corner. */
      const int grid_index = face.start() + corner;
      /* Add new face to the adjacent edge. */
      SubdivCCGAdjacentVertex &adjacent_vertex = subdiv_ccg.adjacent_verts[vertex_index];
      subdiv_ccg_adjacent_vertex_add_face(
          adjacent_vertex, grid_index, grid_size - 1, grid_size - 1);
    }
  }
}

static void subdiv_ccg_init_faces_neighborhood(SubdivCCG &subdiv_ccg)
{
  std::lock_guard lock(subdiv_ccg.sculpt_region_index_mutex);
  subdiv_ccg.sculpt_region_index.reset();
  subdiv_ccg_init_faces_edge_neighborhood(subdiv_ccg);
  subdiv_ccg_init_faces_vertex_neighborhood(subdiv_ccg);
}

#endif

/** \} */

/* -------------------------------------------------------------------- */
/** \name Creation / evaluation
 * \{ */

std::unique_ptr<SubdivCCG> BKE_subdiv_to_ccg(Subdiv &subdiv,
                                             const SubdivToCCGSettings &settings,
                                             const Mesh &coarse_mesh,
                                             SubdivCCGMaskEvaluator *mask_evaluator,
                                             const bool allow_limit_cache_s08)
{
  std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)> owned_subdiv(&subdiv, bke::subdiv::free);
#ifdef WITH_OPENSUBDIV
  blender::bke::sculpt_cold_v01::Scope memory_trace("subdiv.ccg_storage", &coarse_mesh);
  /* LAYER_VISIBLE_CCG_BUILD_TRACE_V2 */
  const char *layer_trace_env = std::getenv("BLENDER_LAYER_RESP_TRACE");
  const bool layer_trace = layer_trace_env && layer_trace_env[0] && layer_trace_env[0] != '0';
  const double layer_build_start = layer_trace ? BLI_time_now_seconds() : 0.0;
  double layer_alloc_ms = 0.0, layer_neighbors_ms = 0.0;
  stats_begin(&subdiv.stats, SUBDIV_STATS_SUBDIV_TO_CCG);
  std::unique_ptr<SubdivCCG> subdiv_ccg = std::make_unique<SubdivCCG>();
  subdiv_ccg->subdiv = owned_subdiv.release();
  subdiv_ccg->level = bitscan_forward_i(settings.resolution - 1);
  subdiv_ccg->grid_size = grid_size_from_level(subdiv_ccg->level);
  subdiv_ccg->grid_area = subdiv_ccg->grid_size * subdiv_ccg->grid_size;
  subdiv_ccg->coarse_face_offsets_storage = Array<int>(coarse_mesh.faces().data());
  subdiv_ccg->coarse_grid_to_face_storage = Array<int>(coarse_mesh.corner_to_face_map());
  subdiv_ccg->faces = OffsetIndices<int>(subdiv_ccg->coarse_face_offsets_storage.as_span());
  subdiv_ccg->grids_num = subdiv_ccg->faces.total_size();
  subdiv_ccg->grid_to_face_map = subdiv_ccg->coarse_grid_to_face_storage.as_span();
  if (coarse_mesh.corners_num) {
    BLI_assert(subdiv.topology_refiner);
    const double alloc_start = layer_trace ? BLI_time_now_seconds() : 0.0;
    subdiv_ccg_alloc_elements(*subdiv_ccg, subdiv, settings);
    ccg_trace_lifecycle_t11("ALLOCATED", *subdiv_ccg, &coarse_mesh);
    memory_trace.mark("allocate_elements");
    const double alloc_end = layer_trace ? BLI_time_now_seconds() : 0.0;
    subdiv_ccg_init_faces_neighborhood(*subdiv_ccg);
    memory_trace.mark("init_face_neighborhood");
    const double neighbors_end = layer_trace ? BLI_time_now_seconds() : 0.0;
    layer_alloc_ms = (alloc_end - alloc_start) * 1000.0;
    layer_neighbors_ms = (neighbors_end - alloc_end) * 1000.0;
    LimitBuildS08 limit_build;
    const char *limit_env = std::getenv("BLENDER_SUBDIV_LIMIT_CACHE_S08");
    const char *cache_env = std::getenv("BLENDER_MULTIRES_CCG_TOPOLOGY_CACHE_S02");
    const auto flag_enabled = [](const char *name) {
      const char *value = std::getenv(name);
      return value && std::strcmp(value, "1") == 0;
    };
    const bool batch_enabled = flag_enabled("BLENDER_MULTIRES_CCG_AUTO_BATCH_S05") ||
                               flag_enabled("BLENDER_MULTIRES_CCG_FULL_BATCH") ||
                               flag_enabled("BLENDER_MULTIRES_CCG_TILED_BATCH_S04");
    const int side = subdiv_ccg->grid_size;
    const bool enabled = allow_limit_cache_s08 && batch_enabled &&
                         limit_env && std::strcmp(limit_env, "1") == 0 &&
                         cache_env && std::strcmp(cache_env, "1") == 0 &&
                         subdiv.evaluator && subdiv.evaluator->type == OPENSUBDIV_EVALUATOR_CPU &&
                         subdiv.evaluator->prepared_assets &&
                         subdiv.displacement_evaluator && side >= 5 && side <= 129 &&
                         ((side - 1) & (side - 2)) == 0 &&
                         subdiv_ccg->positions.size() <= std::numeric_limits<int>::max();
    auto prior = std::move(subdiv.limit_samples_s08);
    if (enabled) {
      const char *verify_env = std::getenv("BLENDER_SUBDIV_LIMIT_VERIFY_S08");
      limit_build.verify_hits = verify_env && std::strcmp(verify_env, "1") == 0;
      try {
        const auto positions = coarse_mesh.vert_positions();
        const auto corners = coarse_mesh.corner_verts();
        const auto offsets = coarse_mesh.faces().data();
        const auto exact = [](const auto &array, const auto &span) {
          return array.size() == span.size() &&
                 (span.is_empty() || std::memcmp(array.data(), span.data(), span.size_in_bytes()) == 0);
        };
        bool finite = true;
        for (const float3 &p : positions) {
          finite &= std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
        }
        if (finite && prior && subdiv.shared_cpu_topology_s02 &&
            prior->prepared_identity == subdiv.evaluator->prepared_assets.get() &&
            prior->total_grids == subdiv_ccg->grids_num &&
            prior->side >= 3 && prior->side <= 33 && prior->grids > 0 &&
            prior->grids <= prior->total_grids &&
            prior->samples.size() == int64_t(prior->grids) * (prior->side - 2) * (prior->side - 2) &&
            exact(prior->cage, positions) && exact(prior->corner_verts, corners) &&
            exact(prior->face_offsets, offsets)) {
          limit_build.source = prior;
        }
        constexpr int64_t budget = 8 * 1024 * 1024;
        const int64_t input_bytes = positions.size_in_bytes() + corners.size_in_bytes() +
                                    offsets.size_in_bytes();
        const int cache_side = std::min(side, 33);
        const int64_t per_grid = int64_t(cache_side - 2) * (cache_side - 2) *
                                 sizeof(LimitSampleS08);
        const int grids = finite && input_bytes < budget ?
            int(std::min<int64_t>(subdiv_ccg->grids_num, (budget - input_bytes) / per_grid)) : 0;
        if (grids > 0) {
          auto next = std::make_shared<LimitSampleCacheS08>();
          next->cage = Array<float3>(positions);
          next->corner_verts = Array<int>(corners);
          next->face_offsets = Array<int>(offsets);
          next->prepared_identity = subdiv.evaluator->prepared_assets.get();
          next->side = cache_side;
          next->grids = grids;
          next->total_grids = subdiv_ccg->grids_num;
          next->built_level = subdiv_ccg->level;
          next->samples.reinitialize(int64_t(grids) * (cache_side - 2) * (cache_side - 2));
          limit_build.destination = std::move(next);
        }
      }
      catch (const std::bad_alloc &) {
        limit_build.source.reset();
        limit_build.destination.reset();
      }
    }
    if (!subdiv_ccg_evaluate_existing_impl(*subdiv_ccg, subdiv, mask_evaluator, true,
            limit_build.source || limit_build.destination ? &limit_build : nullptr)) {
      stats_end(&subdiv.stats, SUBDIV_STATS_SUBDIV_TO_CCG);
      return nullptr;
    }
    if (enabled) {
      const int64_t captured = limit_build.captured.load(std::memory_order_relaxed);
      const int64_t reused = limit_build.reused.load(std::memory_order_relaxed);
      const int64_t checked = limit_build.checked.load(std::memory_order_relaxed);
      const int64_t mismatched = limit_build.mismatched.load(std::memory_order_relaxed);
      if (mismatched) {
        /* Do not publish a diagnostic candidate with any suspect hit:
         * restore the entire CCG through the existing uncached path. */
        limit_build.destination.reset();
        if (!subdiv_ccg_evaluate_existing_impl(*subdiv_ccg, subdiv, mask_evaluator, true, nullptr)) {
          stats_end(&subdiv.stats, SUBDIV_STATS_SUBDIV_TO_CCG);
          return nullptr;
        }
      }
      bke::sculpt_cold_v01::event("CCG_LIMIT_VERIFY_S08",
          "level=%d checked=%lld mismatched=%lld",
          subdiv_ccg->level, static_cast<long long>(checked), static_cast<long long>(mismatched));
      const bool complete = limit_build.destination &&
                            captured == limit_build.destination->samples.size() &&
                            limit_build.nonfinite.load(std::memory_order_relaxed) == 0;
      if (complete) {
        subdiv.limit_samples_s08 = std::move(limit_build.destination);
      }
      bke::sculpt_cold_v01::event("CCG_LIMIT_CACHE_S08",
          "level=%d source_level=%d source_side=%d reused=%lld captured=%lld stored=%d",
          subdiv_ccg->level, limit_build.source ? limit_build.source->built_level : -1,
          limit_build.source ? limit_build.source->side : 0,
          static_cast<long long>(reused), static_cast<long long>(captured), int(complete));
    }
    memory_trace.mark("evaluate_existing");
  }
  stats_end(&subdiv.stats, SUBDIV_STATS_SUBDIV_TO_CCG);
  if (layer_trace) {
    std::printf("[MULTIRES_CCG_BUILD] grids=%d alloc=%.3fms neighbors=%.3fms total=%.3fms\n",
                subdiv_ccg->grids_num, layer_alloc_ms, layer_neighbors_ms,
                (BLI_time_now_seconds() - layer_build_start) * 1000.0);
  }
  if (bke::multires_journal::native_lifetime_probe_enabled()) {
    const auto witness = subdiv_ccg->sculpt_lifetime_witness.observe().lock();
    std::printf("[AUDIT12_CCG_LIFETIME] phase=READY generation=%llu level=%d grids=%d\n",
                static_cast<unsigned long long>(witness ? witness->generation : 0),
                subdiv_ccg->level, subdiv_ccg->grids_num);
    std::fflush(stdout);
  }
  return subdiv_ccg;
#else
  UNUSED_VARS(settings, coarse_mesh, mask_evaluator, allow_limit_cache_s08);
  return {};
#endif
}

#ifdef WITH_OPENSUBDIV
/* Opt-in disposable native probe: two numeric evaluators on the exact same
 * refiner, same inputs first, then change only the candidate's cage. Never
 * publish the candidate or let it own the borrowed refiner. */
static bool subdiv_prepared_assets_probe_s02(Subdiv &original, const Mesh &mesh)
{
  const auto report = [](const char *result) {
    std::printf("[SUBDIV_S02_PROBE] result=%s\n", result);
    return std::strcmp(result, "PASS") == 0;
  };
  if (!original.evaluator || !original.evaluator->prepared_assets) {
    return report("NOT_EXERCISED");
  }
  Subdiv candidate{};
  candidate.settings = original.settings;
  candidate.topology_refiner = original.topology_refiner;
  const auto release_candidate = [](Subdiv *value) { delete value->evaluator; };
  std::unique_ptr<Subdiv, decltype(release_candidate)> owner(&candidate, release_candidate);
  if (!eval_begin_from_mesh(&candidate, &mesh, SUBDIV_EVALUATOR_TYPE_CPU) ||
      !candidate.evaluator ||
      candidate.evaluator->prepared_assets != original.evaluator->prepared_assets ||
      candidate.evaluator->eval_output == original.evaluator->eval_output ||
      candidate.evaluator->patch_table != original.evaluator->patch_table ||
      candidate.evaluator->patch_map != original.evaluator->patch_map) {
    return report("SHARING_FAILURE");
  }
  const Span<int> offsets = face_ptex_offset_get(&original);
  if (offsets.size() < 2 || offsets.last() <= 0 || mesh.verts_num <= 0) {
    return report("EMPTY");
  }
  const int ptex[3] = {0, offsets.last() / 2, offsets.last() - 1};
  /* Include actual patch edges and corners, not only interior samples. */
  const float uv[5] = {0.0f, 0.125f, 0.5f, 0.875f, 1.0f};
  struct Sample {
    float3 p, du, dv;
  };
  constexpr int samples_num = 3 * 5 * 5;
  Array<Sample> baseline(samples_num);
  const auto read = [&](Subdiv &target, MutableSpan<Sample> samples) {
    int index = 0;
    for (const int face : ptex) {
      for (const float u : uv) {
        for (const float v : uv) {
          Sample &sample = samples[index++];
          eval_limit_point_and_derivatives(&target, face, u, v, sample.p, sample.du, sample.dv);
        }
      }
    }
  };
  const auto equal = [](const Span<Sample> a, const Span<Sample> b) {
    for (const int i : a.index_range()) {
      for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(a[i].p[axis]) || !std::isfinite(a[i].du[axis]) ||
            !std::isfinite(a[i].dv[axis]) || !std::isfinite(b[i].p[axis]) ||
            !std::isfinite(b[i].du[axis]) || !std::isfinite(b[i].dv[axis])) {
          return false;
        }
      }
      if (std::memcmp(&a[i].p, &b[i].p, sizeof(float3)) ||
          std::memcmp(&a[i].du, &b[i].du, sizeof(float3)) ||
          std::memcmp(&a[i].dv, &b[i].dv, sizeof(float3))) {
        return false;
      }
    }
    return true;
  };
  read(original, baseline);
  Array<Sample> observed(samples_num);
  read(candidate, observed);
  if (!equal(baseline, observed)) { return report("INITIAL_PARITY"); }
  /* Independent fresh refiner/evaluator is the control, not a second
   * reader of the same prepared tables. No displacement is evaluated here. */
  std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)> reference(
      new_from_mesh(&original.settings, &mesh), bke::subdiv::free);
  if (!reference || !eval_begin_from_mesh(reference.get(), &mesh, SUBDIV_EVALUATOR_TYPE_CPU) ||
      reference->topology_refiner == original.topology_refiner ||
      reference->evaluator->prepared_assets == original.evaluator->prepared_assets) {
    return report("INDEPENDENT_REFERENCE_FAILURE");
  }
  read(*reference, observed);
  if (!equal(baseline, observed)) { return report("INDEPENDENT_PARITY"); }
  /* Separate lifetime proof, using the independent disposable descriptor.
   * Neither the original CCG nor its borrowed siblings change ownership. */
  std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)> retained(
      retain_cpu_topology_s02(*reference), bke::subdiv::free);
  if (!retained || retained->evaluator || retained->displacement_evaluator ||
      !retained->shared_cpu_topology_s02) {
    return report("RETAIN_FAILURE");
  }
  const auto *retained_refiner = reference->topology_refiner;
  const auto *retained_assets = reference->evaluator->prepared_assets.get();
  reference.reset();
  Settings mismatch = original.settings;
  mismatch.is_simple = !mismatch.is_simple;
  std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)> rejected(
      new_from_retained_cpu_topology_s02(*retained, mismatch, mesh), bke::subdiv::free);
  if (rejected) { return report("SETTINGS_REJECTION_FAILURE"); }
  /* Modify only a disposable cage; the retained refiner must reject new
   * face-varying topology and crease tags even when counts are unchanged. */
  const auto free_mesh = [](Mesh *value) { BKE_id_free(nullptr, value); };
  std::unique_ptr<Mesh, decltype(free_mesh)> changed(BKE_mesh_copy_for_eval(mesh), free_mesh);
  {
    auto uv_writer = changed->attributes_for_write().lookup_or_add_for_write_span<float2>(
        "S02B_probe_extra_uv", bke::AttrDomain::Corner);
    if (!uv_writer || uv_writer.span.is_empty()) { return report("UV_PROBE_SETUP"); }
    uv_writer.span.fill(float2(0.125f, 0.25f));
    uv_writer.finish();
  }
  rejected.reset(new_from_retained_cpu_topology_s02(*retained, original.settings, *changed));
  if (rejected) { return report("UV_REJECTION_FAILURE"); }
  Settings crease_toggle = original.settings;
  crease_toggle.use_creases = !crease_toggle.use_creases;
  rejected.reset(new_from_retained_cpu_topology_s02(*retained, crease_toggle, mesh));
  if (rejected) { return report("CREASE_SETTINGS_REJECTION_FAILURE"); }
  if (original.settings.use_creases) {
    changed.reset(BKE_mesh_copy_for_eval(mesh));
    auto crease = changed->attributes_for_write().lookup_or_add_for_write_span<float>(
        "crease_edge", bke::AttrDomain::Edge);
    if (!crease || crease.span.is_empty()) { return report("CREASE_PROBE_SETUP"); }
    crease.span.fill(0.375f);
    crease.finish();
    rejected.reset(new_from_retained_cpu_topology_s02(*retained, original.settings, *changed));
    if (rejected) { return report("CREASE_REJECTION_FAILURE"); }
  }
  changed.reset();
  std::printf("[SUBDIV_S02B_INVALIDATION] result=PASS crease_payload=%d\n",
              int(original.settings.use_creases));
  std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)> recreated(
      new_from_retained_cpu_topology_s02(*retained, original.settings, mesh),
      bke::subdiv::free);
  if (!recreated || recreated->topology_refiner != retained_refiner ||
      recreated->evaluator || recreated->displacement_evaluator ||
      !eval_begin_from_mesh(recreated.get(), &mesh, SUBDIV_EVALUATOR_TYPE_CPU) ||
      recreated->evaluator->prepared_assets.get() != retained_assets) {
    return report("RECREATE_FAILURE");
  }
  retained.reset();
  read(*recreated, observed);
  if (!equal(baseline, observed)) { return report("RETAINED_PARITY"); }
  recreated.reset();
  std::printf("[SUBDIV_S02B_LIFETIME] result=PASS\n");
  Array<float3> shifted(mesh.vert_positions());
  for (float3 &p : shifted) { p.x += 0.125f; }
  if (!eval_refine_from_mesh(&candidate, &mesh, shifted.as_span())) {
    return report("REFINE_FAILURE");
  }
  read(candidate, observed);
  if (equal(baseline, observed)) { return report("INEFFECTIVE_CHANGE"); }
  read(original, observed);
  if (!equal(baseline, observed)) { return report("NUMERIC_ALIAS"); }
  /* Keep a later-created sibling alive while the earlier candidate dies.
   * Check both survivors before and after releasing it. */
  Subdiv sibling{};
  sibling.settings = original.settings;
  sibling.topology_refiner = original.topology_refiner;
  std::unique_ptr<Subdiv, decltype(release_candidate)> sibling_owner(&sibling, release_candidate);
  if (!eval_begin_from_mesh(&sibling, &mesh, SUBDIV_EVALUATOR_TYPE_CPU) ||
      sibling.evaluator->prepared_assets != original.evaluator->prepared_assets ||
      sibling.evaluator->eval_output == original.evaluator->eval_output) {
    return report("SIBLING_FAILURE");
  }
  owner.reset();
  read(sibling, observed);
  if (!equal(baseline, observed)) { return report("SIBLING_RETIRE_FAILURE"); }
  sibling_owner.reset();
  read(original, observed);
  return report(equal(baseline, observed) ? "PASS" : "RETIRE_FAILURE");
}
#endif

Mesh *BKE_subdiv_to_ccg_mesh(Subdiv &subdiv,
                             const SubdivToCCGSettings &settings,
                             const Mesh &coarse_mesh)
{
  blender::bke::sculpt_cold_v01::Scope cold_trace("subdiv.to_ccg_mesh", &coarse_mesh);
  /* The caller transfers ownership even if evaluator initialization fails.
   * BKE_subdiv_to_ccg takes it at the next boundary. */
  std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)> owned_subdiv(&subdiv, bke::subdiv::free);
  const char *fault = std::getenv("BLENDER_T1539_CCG_BUILD_FAULT");
  if (fault && std::strcmp(fault, "early") == 0) {
    std::fputs("[AUDIT08_CCG_BUILD] fault=early\n", stderr);
    return nullptr;
  }
  stats_begin(&subdiv.stats, SUBDIV_STATS_SUBDIV_TO_CCG);
  const bool evaluator_ready = eval_begin_from_mesh(&subdiv, &coarse_mesh, SUBDIV_EVALUATOR_TYPE_CPU);
  stats_end(&subdiv.stats, SUBDIV_STATS_SUBDIV_TO_CCG);
  if (!evaluator_ready && coarse_mesh.faces_num) {
    return nullptr;
  }
  cold_trace.mark("evaluator_begin_from_mesh");
#ifdef WITH_OPENSUBDIV
  const char *probe = std::getenv("BLENDER_SUBDIV_PREPARED_ASSETS_PROBE_S02");
  if (probe && probe[0] == '1' && probe[1] == '\0' && evaluator_ready) {
    if (!subdiv_prepared_assets_probe_s02(subdiv, coarse_mesh)) {
      return nullptr;
    }
  }
#endif
  SubdivCCGMaskEvaluator mask_evaluator{};
  const bool has_mask = BKE_subdiv_ccg_mask_init_from_paint(&mask_evaluator, &coarse_mesh);
  const auto free_mask = [](SubdivCCGMaskEvaluator *evaluator) { evaluator->free(evaluator); };
  std::unique_ptr<SubdivCCGMaskEvaluator, decltype(free_mask)> mask_owner(
      has_mask ? &mask_evaluator : nullptr, free_mask);
  std::unique_ptr<SubdivCCG> subdiv_ccg = BKE_subdiv_to_ccg(
      *owned_subdiv.release(), settings, coarse_mesh, mask_owner.get(), true);
  mask_owner.reset();
  if (!subdiv_ccg) {
    return nullptr;
  }
  if (fault && std::strcmp(fault, "late") == 0) {
    std::fputs("[AUDIT08_CCG_BUILD] fault=late\n", stderr);
    return nullptr;
  }
  cold_trace.mark("evaluate_ccg");
  Mesh *result = BKE_mesh_copy_for_eval(coarse_mesh);
  cold_trace.mark("copy_coarse_mesh_for_eval");
  result->runtime->subdiv_ccg = std::move(subdiv_ccg);
  return result;
}

bool BKE_subdiv_ccg_adopt_modifier_input(Mesh &result, Mesh &temporary_input)
{
  if (&result == &temporary_input || !result.runtime || !temporary_input.runtime ||
      temporary_input.runtime->subdiv_ccg) {
    return false;
  }
  SubdivCCG *ccg = result.runtime->subdiv_ccg.get();
  if (!ccg || !ccg->subdiv || ccg->owned_l0_evaluation_cage ||
      !bke::subdiv::displacement_borrows_multires_mesh(*ccg->subdiv, temporary_input)) {
    return false;
  }
  ccg->owned_l0_evaluation_cage = &temporary_input;
  if (bke::multires_journal::native_lifetime_probe_enabled()) {
    std::printf("[AUDIT12_CCG_CAGE] action=ADOPT_MODIFIER_INPUT authority=0\n");
    std::fflush(stdout);
  }
  return true;
}

SubdivCCG::~SubdivCCG()
{
  if (bke::multires_journal::native_lifetime_probe_enabled()) {
    const auto witness = sculpt_lifetime_witness.observe().lock();
    std::printf("[AUDIT12_CCG_LIFETIME] phase=RETIRE generation=%llu\n",
                static_cast<unsigned long long>(witness ? witness->generation : 0));
    std::fflush(stdout);
  }
  /* Mark dead before evaluator/cache destruction, not at member teardown. */
  sculpt_lifetime_witness.retire();
  ccg_trace_lifecycle_t11("DESTROY_BEGIN", *this);
  bke::multires_layers::smooth_l0_reference_clear(*this);
  if (this->subdiv != nullptr) {
    free(this->subdiv);
  }
  /* The displacement evaluator borrows Mesh, CustomData and topology
   * references from this cage. Release the cage only after the evaluator. */
  if (this->owned_l0_evaluation_cage) {
    BKE_id_free(nullptr, this->owned_l0_evaluation_cage);
  }
}

CCGKey BKE_subdiv_ccg_key(const SubdivCCG & /*subdiv_ccg*/, int level)
{
#ifdef WITH_OPENSUBDIV
  /* Most #CCGKey fields are unused for #SubdivCCG but still used in other areas of Blender.
   * Initialize them to invalid values to catch mistaken use more easily. */
  CCGKey key;
  key.level = level;
  key.elem_size = -1;
  key.grid_size = grid_size_from_level(level);
  key.grid_area = key.grid_size * key.grid_size;
  key.grid_bytes = -1;

  key.normal_offset = -1;
  key.mask_offset = -1;

  key.has_normals = false;
  key.has_mask = false;
  return key;
#else
  UNUSED_VARS(level);
  return {};
#endif
}

CCGKey BKE_subdiv_ccg_key_top_level(const SubdivCCG &subdiv_ccg)
{
  return BKE_subdiv_ccg_key(subdiv_ccg, subdiv_ccg.level);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Normals
 * \{ */

#ifdef WITH_OPENSUBDIV

/* Evaluate high-res face normals, for faces which corresponds to grid elements
 *
 *   {(x, y), {x + 1, y}, {x + 1, y + 1}, {x, y + 1}}
 *
 * The result is stored in normals storage from TLS. */
static void subdiv_ccg_recalc_inner_face_normals(const SubdivCCG &subdiv_ccg,
                                                 MutableSpan<float3> face_normals,
                                                 const int corner)
{
  const int grid_size = subdiv_ccg.grid_size;
  const int grid_area = subdiv_ccg.grid_area;
  const int grid_size_1 = grid_size - 1;
  const Span grid_positions = subdiv_ccg.positions.as_span().slice(grid_range(grid_area, corner));
  for (int y = 0; y < grid_size - 1; y++) {
    for (int x = 0; x < grid_size - 1; x++) {
      const int face_index = y * grid_size_1 + x;
      float *face_normal = face_normals[face_index];
      normal_quad_v3(face_normal,
                     grid_positions[CCG_grid_xy_to_index(grid_size, x, y + 1)],
                     grid_positions[CCG_grid_xy_to_index(grid_size, x + 1, y + 1)],
                     grid_positions[CCG_grid_xy_to_index(grid_size, x + 1, y)],
                     grid_positions[CCG_grid_xy_to_index(grid_size, x, y)]);
    }
  }
}

/* Average normals at every grid element, using adjacent faces normals. */
static void subdiv_ccg_average_inner_face_normals(SubdivCCG &subdiv_ccg,
                                                  const Span<float3> face_normals,
                                                  const int corner)
{
  const int grid_size = subdiv_ccg.grid_size;
  const int grid_area = subdiv_ccg.grid_area;
  const int grid_size_1 = grid_size - 1;
  MutableSpan grid_normals = subdiv_ccg.normals.as_mutable_span().slice(
      grid_range(grid_area, corner));
  for (int y = 0; y < grid_size; y++) {
    for (int x = 0; x < grid_size; x++) {
      float normal_acc[3] = {0.0f, 0.0f, 0.0f};
      int counter = 0;
      /* Accumulate normals of all adjacent faces. */
      if (x < grid_size_1 && y < grid_size_1) {
        add_v3_v3(normal_acc, face_normals[y * grid_size_1 + x]);
        counter++;
      }
      if (x >= 1) {
        if (y < grid_size_1) {
          add_v3_v3(normal_acc, face_normals[y * grid_size_1 + (x - 1)]);
          counter++;
        }
        if (y >= 1) {
          add_v3_v3(normal_acc, face_normals[(y - 1) * grid_size_1 + (x - 1)]);
          counter++;
        }
      }
      if (y >= 1 && x < grid_size_1) {
        add_v3_v3(normal_acc, face_normals[(y - 1) * grid_size_1 + x]);
        counter++;
      }
      /* Normalize and store. */
      mul_v3_v3fl(grid_normals[CCG_grid_xy_to_index(grid_size, x, y)], normal_acc, 1.0f / counter);
    }
  }
}

/* S06-A: two alternating rows of quad normals, with the original
 * normal_quad_v3 input order and vertex accumulation order. Each grid
 * is still processed before its enclosing face is stitched. */
static void subdiv_ccg_normals_two_rows_s06(SubdivCCG &ccg,
                                           MutableSpan<float3> rows,
                                           const int corner)
{
  const int side = ccg.grid_size;
  const int width = side - 1;
  const Span<float3> p = ccg.positions.as_span().slice(grid_range(ccg.grid_area, corner));
  MutableSpan<float3> n = ccg.normals.as_mutable_span().slice(grid_range(ccg.grid_area, corner));
  for (int y = 0; y < side; ++y) {
    MutableSpan<float3> current = rows.slice((y & 1) * width, width);
    const Span<float3> previous = rows.slice(((y + 1) & 1) * width, width);
    if (y < width) {
      for (int x = 0; x < width; ++x) {
        normal_quad_v3(current[x],
                       p[CCG_grid_xy_to_index(side, x, y + 1)],
                       p[CCG_grid_xy_to_index(side, x + 1, y + 1)],
                       p[CCG_grid_xy_to_index(side, x + 1, y)],
                       p[CCG_grid_xy_to_index(side, x, y)]);
      }
    }
    for (int x = 0; x < side; ++x) {
      float acc[3] = {0.0f, 0.0f, 0.0f};
      int count = 0;
      if (x < width && y < width) {
        add_v3_v3(acc, current[x]);
        ++count;
      }
      if (x >= 1) {
        if (y < width) {
          add_v3_v3(acc, current[x - 1]);
          ++count;
        }
        if (y >= 1) {
          add_v3_v3(acc, previous[x - 1]);
          ++count;
        }
      }
      if (y >= 1 && x < width) {
        add_v3_v3(acc, previous[x]);
        ++count;
      }
      mul_v3_v3fl(n[CCG_grid_xy_to_index(side, x, y)], acc, 1.0f / count);
    }
  }
}

/* XP02-N2a: pure per-sample reconstruction of RAW grid normals.
 * Call before any stitching in this face. This is not a reconstruction
 * of final seam normals, nor of normals from the limit-surface evaluator.
 * The input span is read-only and the accumulation order matches the
 * existing full-grid and S06 two-row routes. */
static float3 xperf_raw_grid_normal(const Span<float3> p,
                                    const int side,
                                    const int x,
                                    const int y)
{
  float3 acc(0.0f);
  int count = 0;
  const int width = side - 1;
  const auto add_quad = [&](const int qx, const int qy) {
    float3 q;
    normal_quad_v3(q,
                   p[CCG_grid_xy_to_index(side, qx, qy + 1)],
                   p[CCG_grid_xy_to_index(side, qx + 1, qy + 1)],
                   p[CCG_grid_xy_to_index(side, qx + 1, qy)],
                   p[CCG_grid_xy_to_index(side, qx, qy)]);
    add_v3_v3(acc, q);
    ++count;
  };
  if (x < width && y < width) {
    add_quad(x, y);
  }
  if (x >= 1) {
    if (y < width) {
      add_quad(x - 1, y);
    }
    if (y >= 1) {
      add_quad(x - 1, y - 1);
    }
  }
  if (y >= 1 && x < width) {
    add_quad(x, y - 1);
  }
  float3 result;
  mul_v3_v3fl(result, acc, 1.0f / count);
  return result;
}

/* Recalculate normals which corresponds to non-boundaries elements of grids. */
static void subdiv_ccg_recalc_inner_grid_normals(SubdivCCG &subdiv_ccg,
                                                  const IndexMask &face_mask,
                                                  SeamWrites *writes = nullptr,
    const bool update_masks = true)
{
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);

  const int grid_size_1 = subdiv_ccg.grid_size - 1;
  const char *row_env = std::getenv("BLENDER_SUBDIV_NORMAL_ROWS_S06");
  const bool two_rows = row_env && row_env[0] == '1' && row_env[1] == '\0' &&
                        grid_size_1 >= 2;
  const int64_t scratch_elements = two_rows ? 2LL * grid_size_1 :
                                               int64_t(grid_size_1) * grid_size_1;
  threading::EnumerableThreadSpecific<Array<float3>> face_normals_tls(
      [&]() { return Array<float3>(scratch_elements); });
  if (two_rows) {
    bke::sculpt_cold_v01::event("CCG_NORMAL_ROWS_S06",
                              "side=%d scratch_elements=%lld legacy_elements=%lld",
                              subdiv_ccg.grid_size, static_cast<long long>(scratch_elements),
                              static_cast<long long>(int64_t(grid_size_1) * grid_size_1));
  }

  const OffsetIndices<int> faces = subdiv_ccg.faces;
  const char *normal_env = std::getenv("BLENDER_SUBDIV_NORMAL_GRAIN_S08");
  const int threads = std::max(1, BLI_system_thread_count());
  const int64_t scratch_per_worker = scratch_elements * sizeof(float3);
  /* Finer tasks may activate more TLS scratch buffers. Limit the new
   * scheduling path at extreme levels; the legacy path remains unchanged. */
  const bool adaptive = normal_env && normal_env[0] == '1' && normal_env[1] == '\0' &&
                        scratch_per_worker <= (16 * 1024 * 1024) / threads;
  /* A face mask may be regional. Estimate its workload using the global
   * average corners per face without enumerating the mask again.
   * Each task still owns whole faces; no change to within-face arithmetic
   * or to the subsequent cross-face boundary/corner barrier. */
  const int64_t selected_faces = face_mask.size();
  const int64_t estimated_grids = faces.is_empty() ? 0 :
      (selected_faces * subdiv_ccg.grids_num + faces.size() - 1) / faces.size();
  const int grain = adaptive ?
      std::min(512, bke::subdiv_ccg_t11::scalar_face_grain(
          int(selected_faces), int(estimated_grids), subdiv_ccg.grid_area, threads)) : 512;
  if (adaptive) {
    bke::sculpt_cold_v01::event("CCG_NORMAL_GRAIN_S08",
                               "faces=%lld estimated_grids=%lld grain=%d threads=%d",
                               static_cast<long long>(selected_faces),
                               static_cast<long long>(estimated_grids), grain, threads);
  }
  static const bool xperf_verify = [] {
    const char *v = std::getenv("BLENDER_MULTIRES_XPERF_RAW_NORMAL_VERIFY");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  std::atomic<uint64_t> xperf_seen{0}, xperf_checked{0}, xperf_mismatch{0},
      xperf_nonfinite{0};
  /* Bound diagnostic cost: at most 64 grids, 9 distinct points per grid.
   * Task scheduling can change the selected grids; report sampled parity,
   * never whole-grid coverage. No candidate values are published. */
  face_mask.foreach_segment(
      [&](const IndexMaskSegment segment) {
        MutableSpan<float3> face_normals = face_normals_tls.local();
        for (const int face_index : segment) {
          const IndexRange face = faces[face_index];
          for (const int grid_index : face) {
            if (two_rows) {
              subdiv_ccg_normals_two_rows_s06(subdiv_ccg, face_normals, grid_index);
            }
            else {
              subdiv_ccg_recalc_inner_face_normals(subdiv_ccg, face_normals, grid_index);
              subdiv_ccg_average_inner_face_normals(subdiv_ccg, face_normals, grid_index);
            }
            if (xperf_verify && subdiv_ccg.grid_size >= 2 &&
                xperf_seen.fetch_add(1, std::memory_order_relaxed) < 64)
            {
              const int side = subdiv_ccg.grid_size;
              const Span<float3> p = subdiv_ccg.positions.as_span().slice(
                  grid_range(subdiv_ccg.grid_area, grid_index));
              const Span<float3> n = subdiv_ccg.normals.as_span().slice(
                  grid_range(subdiv_ccg.grid_area, grid_index));
              const int coords[3] = {0, side / 2, side - 1};
              uint64_t checked = 0, mismatch = 0, nonfinite = 0;
              for (int iy = 0; iy < 3; ++iy) {
                if (iy > 0 && coords[iy] == coords[iy - 1]) {
                  continue;
                }
                for (int ix = 0; ix < 3; ++ix) {
                  if (ix > 0 && coords[ix] == coords[ix - 1]) {
                    continue;
                  }
                  const int x = coords[ix], y = coords[iy];
                  const float3 candidate = xperf_raw_grid_normal(p, side, x, y);
                  const float3 &reference = n[CCG_grid_xy_to_index(side, x, y)];
                  bool equal = true, finite = true;
                  for (int axis = 0; axis < 3; ++axis) {
                    const float a = candidate[axis], b = reference[axis];
                    finite &= std::isfinite(a) && std::isfinite(b);
                    equal &= std::memcmp(&a, &b, sizeof(float)) == 0;
                  }
                  ++checked;
                  mismatch += !equal;
                  nonfinite += !finite;
                }
              }
              xperf_checked.fetch_add(checked, std::memory_order_relaxed);
              xperf_mismatch.fetch_add(mismatch, std::memory_order_relaxed);
              xperf_nonfinite.fetch_add(nonfinite, std::memory_order_relaxed);
            }
          }
          subdiv_ccg_average_inner_face_grids(subdiv_ccg, key, face, writes, update_masks);
        }
      },
      exec_mode::grain_size(grain));
  if (xperf_verify) {
    const uint64_t checked = xperf_checked.load(std::memory_order_relaxed);
    const uint64_t mismatch = xperf_mismatch.load(std::memory_order_relaxed);
    const uint64_t nonfinite = xperf_nonfinite.load(std::memory_order_relaxed);
    std::printf("[XPERF_RAW_NORMAL_VERIFY] result=%s route=%s grids_seen=%llu "
                "checked=%llu mismatch=%llu nonfinite=%llu authority=0\n",
                mismatch ? "MISMATCH" : (!checked || nonfinite) ? "INCONCLUSIVE" : "MATCH_SAMPLED",
                two_rows ? "S06_ROWS" : "FULL_SCRATCH",
                static_cast<unsigned long long>(xperf_seen.load(std::memory_order_relaxed)),
                static_cast<unsigned long long>(checked),
                static_cast<unsigned long long>(mismatch),
                static_cast<unsigned long long>(nonfinite));
  }
}

/* XP02-N2b: compare RAW reconstruction after stitching. The outer two
 * sample rings may depend on positions changed by stitching. Observed
 * interior parity does not establish a general reconstruction permit. */
static void xperf_post_grid_normal_verify(const SubdivCCG &ccg,
                                         const IndexMask &face_mask,
                                         const char *route)
{
  static const bool enabled = [] {
    const char *v = std::getenv("BLENDER_MULTIRES_XPERF_POST_NORMAL_VERIFY");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  if (!enabled) {
    return;
  }
  const int side = ccg.grid_size;
  if (side < 5 || ccg.grid_area <= 0 ||
      int64_t(side) * side != ccg.grid_area ||
      ccg.positions.size() != ccg.normals.size() ||
      ccg.positions.size() != int64_t(ccg.grids_num) * ccg.grid_area)
  {
    std::printf("[XPERF_POST_NORMAL_VERIFY] route=%s result=SKIP_LAYOUT authority=0\n", route);
    return;
  }
  const int coords[] = {0, 1, 2, side / 2, side - 3, side - 2, side - 1};
  uint64_t grids = 0, interior = 0, interior_mismatch = 0, interior_nonfinite = 0;
  uint64_t band = 0, band_mismatch = 0, band_nonfinite = 0;
  face_mask.foreach_index([&](const int face) {
    if (grids >= 16) {
      return;
    }
    for (const int grid : ccg.faces[face]) {
      if (grids >= 16) {
        break;
      }
      ++grids;
      const Span<float3> p = ccg.positions.as_span().slice(grid_range(ccg.grid_area, grid));
      const Span<float3> n = ccg.normals.as_span().slice(grid_range(ccg.grid_area, grid));
      for (int iy = 0; iy < 7; ++iy) {
        if (iy > 0 && coords[iy] == coords[iy - 1]) {
          continue;
        }
        for (int ix = 0; ix < 7; ++ix) {
          if (ix > 0 && coords[ix] == coords[ix - 1]) {
            continue;
          }
          const int x = coords[ix], y = coords[iy];
          const float3 candidate = xperf_raw_grid_normal(p, side, x, y);
          const float3 &reference = n[CCG_grid_xy_to_index(side, x, y)];
          bool equal = true, finite = true;
          for (int axis = 0; axis < 3; ++axis) {
            const float a = candidate[axis], b = reference[axis];
            finite &= std::isfinite(a) && std::isfinite(b);
            equal &= std::memcmp(&a, &b, sizeof(float)) == 0;
          }
          if (x >= 2 && y >= 2 && x <= side - 3 && y <= side - 3) {
            ++interior;
            interior_mismatch += !equal;
            interior_nonfinite += !finite;
          }
          else {
            ++band;
            band_mismatch += !equal;
            band_nonfinite += !finite;
          }
        }
      }
    }
  });
  std::printf("[XPERF_POST_NORMAL_VERIFY] route=%s result=%s grids=%llu "
              "interior=%llu interior_mismatch=%llu interior_nonfinite=%llu "
              "band=%llu band_mismatch=%llu band_nonfinite=%llu authority=0\n",
              route,
              interior_mismatch ? "MISMATCH_INTERIOR" :
              (!interior || interior_nonfinite) ? "INCONCLUSIVE" : "MATCH_INTERIOR_SAMPLED",
              static_cast<unsigned long long>(grids),
              static_cast<unsigned long long>(interior),
              static_cast<unsigned long long>(interior_mismatch),
              static_cast<unsigned long long>(interior_nonfinite),
              static_cast<unsigned long long>(band),
              static_cast<unsigned long long>(band_mismatch),
              static_cast<unsigned long long>(band_nonfinite));
}

/* XP02-N3B: bounded native tile oracle. Only strict interior is eligible.
 * This is a read-only diagnostic after the existing normal update/stitch.
 * It does not infer a producer revision or grant permission to retire normals. */
static void xperf_normal_tile_verify(const SubdivCCG &ccg,
                                     const IndexMask &face_mask,
                                     const char *route)
{
  static const bool enabled = [] {
    const char *v = std::getenv("BLENDER_MULTIRES_XPERF_NORMAL_TILE_VERIFY");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  if (!enabled) {
    return;
  }
  const int side = ccg.grid_size;
  if (side < 5 || ccg.grid_area <= 0 ||
      int64_t(side) * side != ccg.grid_area || ccg.grids_num <= 0 ||
      ccg.positions.size() != ccg.normals.size() ||
      ccg.positions.size() != int64_t(ccg.grids_num) * ccg.grid_area)
  {
    std::printf("[XPERF_NORMAL_TILE_VERIFY] route=%s result=SKIP_LAYOUT authority=0\n", route);
    return;
  }
  uint64_t grids = 0, tiles = 0, checked = 0, quads = 0;
  uint64_t dense_mismatch = 0, scalar_mismatch = 0, nonfinite = 0, rejected = 0;
  constexpr int width = bke::xperf::normal_tile_side;
  const int origins[] = {2, std::max(2, side - 2 - width)};
  face_mask.foreach_index([&](const int face) {
    if (grids >= 8) {
      return;
    }
    for (const int grid : ccg.faces[face]) {
      if (grids >= 8) {
        break;
      }
      ++grids;
      const Span<float3> p = ccg.positions.as_span().slice(grid_range(ccg.grid_area, grid));
      const Span<float3> n = ccg.normals.as_span().slice(grid_range(ccg.grid_area, grid));
      for (int iy = 0; iy < 2; ++iy) {
        if (iy && origins[0] == origins[1]) {
          continue;
        }
        for (int ix = 0; ix < 2; ++ix) {
          if (ix && origins[0] == origins[1]) {
            continue;
          }
          const int x = origins[ix], y = origins[iy];
          const int w = std::min(width, side - 2 - x);
          const int h = std::min(width, side - 2 - y);
          /* For small interiors, use a single tile, not overlapping samples. */
          if (side - 4 < 2 * width && (ix || iy)) {
            continue;
          }
          const bool ok = bke::xperf::normal_tile<float3>(
              side, x, y, w, h,
              [&](const int qx, const int qy) {
                ++quads;
                float3 q;
                normal_quad_v3(q,
                               p[CCG_grid_xy_to_index(side, qx, qy + 1)],
                               p[CCG_grid_xy_to_index(side, qx + 1, qy + 1)],
                               p[CCG_grid_xy_to_index(side, qx + 1, qy)],
                               p[CCG_grid_xy_to_index(side, qx, qy)]);
                return q;
              },
              [](const float3 &a, const float3 &b, const float3 &c, const float3 &d) {
                float3 acc(0.0f), result;
                add_v3_v3(acc, a);
                add_v3_v3(acc, b);
                add_v3_v3(acc, c);
                add_v3_v3(acc, d);
                mul_v3_v3fl(result, acc, 0.25f);
                return result;
              },
              [&](const int vx, const int vy, const float3 &candidate) {
                const float3 scalar = xperf_raw_grid_normal(p, side, vx, vy);
                const float3 &reference = n[CCG_grid_xy_to_index(side, vx, vy)];
                bool dense_equal = true, scalar_equal = true, finite = true;
                for (int axis = 0; axis < 3; ++axis) {
                  const float a = candidate[axis], b = reference[axis], c = scalar[axis];
                  dense_equal &= std::memcmp(&a, &b, sizeof(float)) == 0;
                  scalar_equal &= std::memcmp(&a, &c, sizeof(float)) == 0;
                  finite &= std::isfinite(a) && std::isfinite(b) && std::isfinite(c);
                }
                ++checked;
                dense_mismatch += !dense_equal;
                scalar_mismatch += !scalar_equal;
                nonfinite += !finite;
              });
          tiles += ok;
          rejected += !ok;
        }
      }
    }
  });
  const char *result = scalar_mismatch || dense_mismatch ? "MISMATCH" :
                       (!checked || nonfinite || rejected) ? "INCONCLUSIVE" : "MATCH_SAMPLED_TILES";
  std::printf("[XPERF_NORMAL_TILE_VERIFY] route=%s result=%s grids=%llu tiles=%llu "
              "checked=%llu quads=%llu dense_mismatch=%llu scalar_mismatch=%llu "
              "nonfinite=%llu rejected=%llu authority=0\n",
              route, result, static_cast<unsigned long long>(grids),
              static_cast<unsigned long long>(tiles), static_cast<unsigned long long>(checked),
              static_cast<unsigned long long>(quads), static_cast<unsigned long long>(dense_mismatch),
              static_cast<unsigned long long>(scalar_mismatch),
              static_cast<unsigned long long>(nonfinite), static_cast<unsigned long long>(rejected));
}

#endif

void BKE_subdiv_ccg_recalc_normals(SubdivCCG &subdiv_ccg, const bool update_masks)
{
#ifdef WITH_OPENSUBDIV
  if (subdiv_ccg.normals.is_empty()) {
    /* Grids don't have normals, can do early output. */
    return;
  }
  subdiv_ccg_recalc_inner_grid_normals(
      subdiv_ccg, subdiv_ccg.faces.index_range(), nullptr, update_masks);
  BKE_subdiv_ccg_average_grids(subdiv_ccg, update_masks);
  xperf_post_grid_normal_verify(subdiv_ccg, subdiv_ccg.faces.index_range(), "FULL");
  xperf_normal_tile_verify(subdiv_ccg, subdiv_ccg.faces.index_range(), "FULL");
#else
  UNUSED_VARS(subdiv_ccg, update_masks);
#endif
}

void BKE_subdiv_ccg_update_normals(SubdivCCG &subdiv_ccg,
                                   const IndexMask &face_mask,
                                   SeamWrites *writes,
    const bool update_masks)
{
#ifdef WITH_OPENSUBDIV
  if (subdiv_ccg.normals.is_empty()) {
    /* Grids don't have normals, can do early output. */
    return;
  }
  if (face_mask.is_empty()) {
    /* No faces changed, so nothing to do here. */
    return;
  }
  subdiv_ccg_recalc_inner_grid_normals(subdiv_ccg, face_mask, writes, update_masks);

  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
  subdiv_ccg_average_faces_boundaries_and_corners(subdiv_ccg, key, face_mask, writes, update_masks);
  xperf_post_grid_normal_verify(subdiv_ccg, face_mask, "REGIONAL");
  xperf_normal_tile_verify(subdiv_ccg, face_mask, "REGIONAL");
#else
  UNUSED_VARS(subdiv_ccg, face_mask, writes, update_masks);
#endif
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Boundary averaging/stitching
 * \{ */

#ifdef WITH_OPENSUBDIV

static void average_grid_element_value_v3(float a[3], float b[3])
{
  add_v3_v3(a, b);
  mul_v3_fl(a, 0.5f);
  copy_v3_v3(b, a);
}

/* Observe actual seam destinations. An explicit live caller may collect
 * a transient producer footprint; the independent baseline remains separate.
 * Existing averaging tasks own the destination slots. The two collectors
 * serialize their own records, without changing averaging arithmetic. */
static void t153_note_seam_destination(SubdivCCG &ccg,
                                       const int index,
                                       const float3 &before,
                                       const float before_mask,
                                       SeamWrites *writes)
{
  const float3 &after = ccg.positions[index];
  bool position_changed = false;
  for (int axis = 0; axis < 3; ++axis) {
    position_changed |= std::memcmp(&before[axis], &after[axis], sizeof(float)) != 0;
  }
  const bool mask_changed = !ccg.masks.is_empty() &&
      std::memcmp(&before_mask, &ccg.masks[index], sizeof(float)) != 0;
  if (!position_changed && !mask_changed) {
    return;
  }
  if (writes) {
    writes->note(index, position_changed, mask_changed);
  }
  if (ccg.sculpt_journal_baseline.seam_trace_active()) {
    std::lock_guard<std::mutex> lock(ccg.sculpt_dirty_position_grids_mutex);
    ccg.sculpt_journal_baseline.note_seam_write(uint64_t(index), position_changed, mask_changed);
  }
}

static void average_grid_element(SubdivCCG &subdiv_ccg,
                                 const int grid_element_a,
                                 const int grid_element_b,
                                 SeamWrites *writes,
    const bool update_masks)
{
  const bool trace = writes || subdiv_ccg.sculpt_journal_baseline.seam_trace_active();
  float3 before_a, before_b;
  float mask_a = 0.0f, mask_b = 0.0f;
  if (trace) {
    before_a = subdiv_ccg.positions[grid_element_a];
    before_b = subdiv_ccg.positions[grid_element_b];
    if (!subdiv_ccg.masks.is_empty()) {
      mask_a = subdiv_ccg.masks[grid_element_a];
      mask_b = subdiv_ccg.masks[grid_element_b];
    }
  }
  {
    auto prewrite_lease = subdiv_ccg.sparse_shadow_lease(
        grid_element_a / subdiv_ccg.grid_area, grid_element_b / subdiv_ccg.grid_area);
    if (bke::multires_journal::sparse_prewrite_shadow_enabled()) {
      /* Compute exactly the same pair average on local values first.
       * A no-op destination needs no original grid snapshot. Keep the
       * actual legacy stores, including signed-zero and nonfinite bits. */
      float3 &a = subdiv_ccg.positions[grid_element_a];
      float3 &b = subdiv_ccg.positions[grid_element_b];
      float3 next_a = a, next_b = b;
      if (grid_element_a == grid_element_b) {
        average_grid_element_value_v3(next_a, next_a);
        next_b = next_a;
      }
      else {
        average_grid_element_value_v3(next_a, next_b);
      }
      const bool changed_a = std::memcmp(&a[0], &next_a[0], 3 * sizeof(float)) != 0;
      const bool changed_b = std::memcmp(&b[0], &next_b[0], 3 * sizeof(float)) != 0;
      if (changed_a || changed_b) {
        prewrite_lease.capture([&] {
          if (changed_a) {
            subdiv_ccg.sparse_capture_grid_locked(grid_element_a / subdiv_ccg.grid_area);
          }
          if (changed_b) {
            subdiv_ccg.sparse_capture_grid_locked(grid_element_b / subdiv_ccg.grid_area);
          }
        });
      }
      average_grid_element_value_v3(a, b);
    }
    else {
      average_grid_element_value_v3(subdiv_ccg.positions[grid_element_a],
                                    subdiv_ccg.positions[grid_element_b]);
    }
  }
  if (!subdiv_ccg.normals.is_empty()) {
    average_grid_element_value_v3(subdiv_ccg.normals[grid_element_a],
                                  subdiv_ccg.normals[grid_element_b]);
  }
  if (update_masks && !subdiv_ccg.masks.is_empty()) {
    float mask = (subdiv_ccg.masks[grid_element_a] + subdiv_ccg.masks[grid_element_b]) * 0.5f;
    subdiv_ccg.masks[grid_element_a] = mask;
    subdiv_ccg.masks[grid_element_b] = mask;
  }
  if (trace) {
    t153_note_seam_destination(subdiv_ccg, grid_element_a, before_a, mask_a, writes);
    t153_note_seam_destination(subdiv_ccg, grid_element_b, before_b, mask_b, writes);
  }
}

/* Accumulator to hold data during averaging. */
struct GridElementAccumulator {
  float3 co;
  float3 no;
  float mask;
};

static void element_accumulator_init(GridElementAccumulator &accumulator)
{
  zero_v3(accumulator.co);
  zero_v3(accumulator.no);
  accumulator.mask = 0.0f;
}

static void element_accumulator_add(GridElementAccumulator &accumulator,
                                    const SubdivCCG &subdiv_ccg,
                                    const int elem,
    const bool update_masks)
{
  accumulator.co += subdiv_ccg.positions[elem];
  if (!subdiv_ccg.normals.is_empty()) {
    accumulator.no += subdiv_ccg.normals[elem];
  }
  if (update_masks && !subdiv_ccg.masks.is_empty()) {
    accumulator.mask += subdiv_ccg.masks[elem];
  }
}

static void element_accumulator_mul_fl(GridElementAccumulator &accumulator, const float f)
{
  mul_v3_fl(accumulator.co, f);
  mul_v3_fl(accumulator.no, f);
  accumulator.mask *= f;
}

static void element_accumulator_copy(SubdivCCG &subdiv_ccg,
                                     const int destination,
                                     const GridElementAccumulator &accumulator,
                                     SeamWrites *writes,
    const bool update_masks)
{
  const bool trace = writes || subdiv_ccg.sculpt_journal_baseline.seam_trace_active();
  float3 before;
  float before_mask = 0.0f;
  if (trace) {
    before = subdiv_ccg.positions[destination];
    if (!subdiv_ccg.masks.is_empty()) {
      before_mask = subdiv_ccg.masks[destination];
    }
  }
  {
    auto prewrite_lease = subdiv_ccg.sparse_shadow_lease(
        destination / subdiv_ccg.grid_area, destination / subdiv_ccg.grid_area);
    if (bke::multires_journal::sparse_prewrite_shadow_enabled()) {
      const float3 &old = subdiv_ccg.positions[destination];
      if (std::memcmp(&old[0], &accumulator.co[0], 3 * sizeof(float)) != 0) {
        prewrite_lease.capture([&] {
          subdiv_ccg.sparse_capture_grid_locked(destination / subdiv_ccg.grid_area);
        });
      }
    }
    subdiv_ccg.positions[destination] = accumulator.co;
  }
  if (!subdiv_ccg.normals.is_empty()) {
    subdiv_ccg.normals[destination] = accumulator.no;
  }
  if (update_masks && !subdiv_ccg.masks.is_empty()) {
    subdiv_ccg.masks[destination] = accumulator.mask;
  }
  if (trace) {
    t153_note_seam_destination(subdiv_ccg, destination, before, before_mask, writes);
  }
}

static void subdiv_ccg_average_inner_face_grids(SubdivCCG &subdiv_ccg,
                                                const CCGKey &key,
                                                const IndexRange face,
                                                SeamWrites *writes,
    const bool update_masks)
{
  const int num_face_grids = face.size();
  const int grid_size = subdiv_ccg.grid_size;
  int prev_grid = face.start() + num_face_grids - 1;
  /* Average boundary between neighbor grid. */
  for (const int grid : face) {
    for (int i = 1; i < grid_size; i++) {
      const int prev_grid_element = grid_xy_to_vert(key, prev_grid, i, 0);
      const int grid_element = grid_xy_to_vert(key, grid, 0, i);
      average_grid_element(subdiv_ccg, prev_grid_element, grid_element, writes, update_masks);
    }
    prev_grid = grid;
  }
  /* Average all grids centers into a single accumulator, and share it.
   * Guarantees correct and smooth averaging in the center. */
  GridElementAccumulator center_accumulator;
  element_accumulator_init(center_accumulator);
  for (const int grid : face) {
    const int grid_center_element = grid_xy_to_vert(key, grid, 0, 0);
    element_accumulator_add(center_accumulator, subdiv_ccg, grid_center_element, update_masks);
  }
  element_accumulator_mul_fl(center_accumulator, 1.0f / num_face_grids);
  for (const int grid : face) {
    const int grid_center_element = grid_xy_to_vert(key, grid, 0, 0);
    element_accumulator_copy(subdiv_ccg, grid_center_element, center_accumulator, writes, update_masks);
  }
}

static void subdiv_ccg_average_grids_boundary(SubdivCCG &subdiv_ccg,
                                              const CCGKey &key,
                                              const SubdivCCGAdjacentEdge &adjacent_edge,
                                              MutableSpan<GridElementAccumulator> accumulators,
                                              SeamWrites *writes,
    const bool update_masks)
{
  const int num_adjacent_faces = adjacent_edge.boundary_coords.size();
  const int grid_size2 = subdiv_ccg.grid_size * 2;
  if (num_adjacent_faces == 1) {
    /* Nothing to average with. */
    return;
  }
  for (int i = 1; i < grid_size2 - 1; i++) {
    element_accumulator_init(accumulators[i]);
  }
  for (int face_index = 0; face_index < num_adjacent_faces; face_index++) {
    for (int i = 1; i < grid_size2 - 1; i++) {
      const int grid_element = adjacent_edge.boundary_coords[face_index][i].to_index(key);
      element_accumulator_add(accumulators[i], subdiv_ccg, grid_element, update_masks);
    }
  }
  for (int i = 1; i < grid_size2 - 1; i++) {
    element_accumulator_mul_fl(accumulators[i], 1.0f / num_adjacent_faces);
  }
  /* Copy averaged value to all the other faces. */
  for (int face_index = 0; face_index < num_adjacent_faces; face_index++) {
    for (int i = 1; i < grid_size2 - 1; i++) {
      const int grid_element = adjacent_edge.boundary_coords[face_index][i].to_index(key);
      element_accumulator_copy(subdiv_ccg, grid_element, accumulators[i], writes, update_masks);
    }
  }
}

static void subdiv_ccg_average_grids_corners(SubdivCCG &subdiv_ccg,
                                             const CCGKey &key,
                                             const SubdivCCGAdjacentVertex &adjacent_vertex,
                                             SeamWrites *writes,
    const bool update_masks)
{
  const int num_adjacent_faces = adjacent_vertex.corner_coords.size();
  if (num_adjacent_faces == 1) {
    /* Nothing to average with. */
    return;
  }
  GridElementAccumulator accumulator;
  element_accumulator_init(accumulator);
  for (int face_index = 0; face_index < num_adjacent_faces; face_index++) {
    const int grid_element = adjacent_vertex.corner_coords[face_index].to_index(key);
    element_accumulator_add(accumulator, subdiv_ccg, grid_element, update_masks);
  }
  element_accumulator_mul_fl(accumulator, 1.0f / num_adjacent_faces);
  /* Copy averaged value to all the other faces. */
  for (int face_index = 0; face_index < num_adjacent_faces; face_index++) {
    const int grid_element = adjacent_vertex.corner_coords[face_index].to_index(key);
    element_accumulator_copy(subdiv_ccg, grid_element, accumulator, writes, update_masks);
  }
}

static void subdiv_ccg_average_boundaries(SubdivCCG &subdiv_ccg,
                                          const CCGKey &key,
                                          const IndexMask &adjacent_edge_mask,
                                          SeamWrites *writes = nullptr,
    const bool update_masks = true)
{
  threading::EnumerableThreadSpecific<Array<GridElementAccumulator>> all_accumulators(
      [&]() { return Array<GridElementAccumulator>(subdiv_ccg.grid_size * 2); });

  adjacent_edge_mask.foreach_segment(
      [&](const IndexMaskSegment segment) {
        MutableSpan<GridElementAccumulator> accumulators = all_accumulators.local();
        for (const int i : segment) {
          const SubdivCCGAdjacentEdge &adjacent_edge = subdiv_ccg.adjacent_edges[i];
          subdiv_ccg_average_grids_boundary(subdiv_ccg, key, adjacent_edge, accumulators, writes, update_masks);
        }
      },
      exec_mode::grain_size(1024));
}

static void subdiv_ccg_average_corners(SubdivCCG &subdiv_ccg,
                                       const CCGKey &key,
                                       const IndexMask &adjacent_vert_mask,
                                       SeamWrites *writes = nullptr,
    const bool update_masks = true)
{
  adjacent_vert_mask.foreach_index(
      [&](const int i) {
        const SubdivCCGAdjacentVertex &adjacent_vert = subdiv_ccg.adjacent_verts[i];
        subdiv_ccg_average_grids_corners(subdiv_ccg, key, adjacent_vert, writes, update_masks);
      },
      exec_mode::grain_size(1024));
}

#endif

void BKE_subdiv_ccg_average_grids(SubdivCCG &subdiv_ccg, const bool update_masks)
{
#ifdef WITH_OPENSUBDIV
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
  /* Average inner boundaries of grids (within one face), across faces
   * from different face-corners. */
  BKE_subdiv_ccg_average_stitch_faces(
      subdiv_ccg, subdiv_ccg.faces.index_range(), nullptr, update_masks);
  subdiv_ccg_average_boundaries(
      subdiv_ccg, key, subdiv_ccg.adjacent_edges.index_range(), nullptr, update_masks);
  subdiv_ccg_average_corners(
      subdiv_ccg, key, subdiv_ccg.adjacent_verts.index_range(), nullptr, update_masks);
#else
  UNUSED_VARS(subdiv_ccg, update_masks);
#endif
}

#ifdef WITH_OPENSUBDIV

static void subdiv_ccg_affected_face_adjacency(SubdivCCG &subdiv_ccg,
                                               const IndexMask &face_mask,
                                               Set<int> &adjacent_verts,
                                               Set<int> &adjacent_edges)
{
  Subdiv *subdiv = subdiv_ccg.subdiv;
  const opensubdiv::TopologyRefinerImpl *topology_refiner = subdiv->topology_refiner;

  face_mask.foreach_index([&](const int face_index) {
    const OpenSubdiv::Far::ConstIndexArray face_vertices =
        topology_refiner->base_level().GetFaceVertices(face_index);
    adjacent_verts.add_multiple({face_vertices.begin(), face_vertices.size()});

    const OpenSubdiv::Far::ConstIndexArray face_edges =
        topology_refiner->base_level().GetFaceEdges(face_index);
    adjacent_edges.add_multiple({face_edges.begin(), face_edges.size()});
  });
}

void subdiv_ccg_average_faces_boundaries_and_corners(SubdivCCG &subdiv_ccg,
                                                     const CCGKey &key,
                                                     const IndexMask &face_mask,
                                                     SeamWrites *writes,
    const bool update_masks)
{
  Set<int> adjacent_vert_set;
  Set<int> adjacent_edge_set;
  subdiv_ccg_affected_face_adjacency(subdiv_ccg, face_mask, adjacent_vert_set, adjacent_edge_set);

  Vector<int> adjacent_verts(adjacent_vert_set.begin(), adjacent_vert_set.end());
  Vector<int> adjacent_edges(adjacent_edge_set.begin(), adjacent_edge_set.end());

  std::ranges::sort(adjacent_verts);
  std::ranges::sort(adjacent_edges);

  IndexMaskMemory memory;
  subdiv_ccg_average_boundaries(
      subdiv_ccg, key, IndexMask::from_indices(adjacent_edges.as_span(), memory), writes, update_masks);

  subdiv_ccg_average_corners(
      subdiv_ccg, key, IndexMask::from_indices(adjacent_verts.as_span(), memory), writes, update_masks);
}

#endif

void BKE_subdiv_ccg_average_stitch_faces(SubdivCCG &subdiv_ccg,
                                         const IndexMask &face_mask,
                                         SeamWrites *writes,
    const bool update_masks)
{
#ifdef WITH_OPENSUBDIV
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
  face_mask.foreach_index(
      [&](const int face_index) {
        subdiv_ccg_average_inner_face_grids(subdiv_ccg, key, subdiv_ccg.faces[face_index], writes, update_masks);
      },
      exec_mode::grain_size(512));
  /* V2.3: only stitch coarse edges/vertices adjacent to modified faces. */
  subdiv_ccg_average_faces_boundaries_and_corners(subdiv_ccg, key, face_mask, writes, update_masks);
#else
  UNUSED_VARS(subdiv_ccg, face_mask, writes, update_masks);
#endif
}

void BKE_subdiv_ccg_topology_counters(const SubdivCCG &subdiv_ccg,
                                      int &r_num_vertices,
                                      int &r_num_edges,
                                      int &r_num_faces,
                                      int &r_num_loops)
{
  const int num_grids = subdiv_ccg.grids_num;
  const int grid_size = subdiv_ccg.grid_size;
  const int grid_area = grid_size * grid_size;
  const int num_edges_per_grid = 2 * (grid_size * (grid_size - 1));
  r_num_vertices = num_grids * grid_area;
  r_num_edges = num_grids * num_edges_per_grid;
  r_num_faces = num_grids * (grid_size - 1) * (grid_size - 1);
  r_num_loops = r_num_faces * 4;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Neighbors
 * \{ */

void BKE_subdiv_ccg_print_coord(const char *message, const SubdivCCGCoord &coord)
{
  printf("%s: grid index: %d, coord: (%d, %d)\n", message, coord.grid_index, coord.x, coord.y);
}

bool BKE_subdiv_ccg_check_coord_valid(const SubdivCCG &subdiv_ccg, const SubdivCCGCoord &coord)
{
  if (coord.grid_index < 0 || coord.grid_index >= subdiv_ccg.grids_num) {
    return false;
  }
  const int grid_size = subdiv_ccg.grid_size;
  if (coord.x < 0 || coord.x >= grid_size) {
    return false;
  }
  if (coord.y < 0 || coord.y >= grid_size) {
    return false;
  }
  return true;
}

BLI_INLINE void subdiv_ccg_neighbors_init(SubdivCCGNeighbors &neighbors,
                                          const int num_unique,
                                          const int num_duplicates)
{
  const int size = num_unique + num_duplicates;
  neighbors.coords.reinitialize(size);
  neighbors.num_duplicates = num_duplicates;
}

/* Check whether given coordinate belongs to a grid corner. */
BLI_INLINE bool is_corner_grid_coord(const SubdivCCG &subdiv_ccg, const SubdivCCGCoord &coord)
{
  const int grid_size_1 = subdiv_ccg.grid_size - 1;
  return (coord.x == 0 && coord.y == 0) || (coord.x == 0 && coord.y == grid_size_1) ||
         (coord.x == grid_size_1 && coord.y == grid_size_1) ||
         (coord.x == grid_size_1 && coord.y == 0);
}

/* Check whether given coordinate belongs to a grid boundary. */
BLI_INLINE bool is_boundary_grid_coord(const SubdivCCG &subdiv_ccg, const SubdivCCGCoord &coord)
{
  const int grid_size_1 = subdiv_ccg.grid_size - 1;
  return coord.x == 0 || coord.y == 0 || coord.x == grid_size_1 || coord.y == grid_size_1;
}

/* Check whether coordinate is at the boundary between two grids of the same face. */
BLI_INLINE bool is_inner_edge_grid_coordinate(const SubdivCCG &subdiv_ccg,
                                              const SubdivCCGCoord &coord)
{
  const int grid_size_1 = subdiv_ccg.grid_size - 1;
  if (coord.x == 0) {
    return coord.y > 0 && coord.y < grid_size_1;
  }
  if (coord.y == 0) {
    return coord.x > 0 && coord.x < grid_size_1;
  }
  return false;
}

BLI_INLINE SubdivCCGCoord coord_at_prev_row(const SubdivCCG & /*subdiv_ccg*/,
                                            const SubdivCCGCoord &coord)
{
  BLI_assert(coord.y > 0);
  SubdivCCGCoord result = coord;
  result.y -= 1;
  return result;
}
BLI_INLINE SubdivCCGCoord coord_at_next_row(const SubdivCCG &subdiv_ccg,
                                            const SubdivCCGCoord &coord)
{
  UNUSED_VARS_NDEBUG(subdiv_ccg);
  BLI_assert(coord.y < subdiv_ccg.grid_size - 1);
  SubdivCCGCoord result = coord;
  result.y += 1;
  return result;
}

BLI_INLINE SubdivCCGCoord coord_at_prev_col(const SubdivCCG & /*subdiv_ccg*/,
                                            const SubdivCCGCoord &coord)
{
  BLI_assert(coord.x > 0);
  SubdivCCGCoord result = coord;
  result.x -= 1;
  return result;
}
BLI_INLINE SubdivCCGCoord coord_at_next_col(const SubdivCCG &subdiv_ccg,
                                            const SubdivCCGCoord &coord)
{
  UNUSED_VARS_NDEBUG(subdiv_ccg);
  BLI_assert(coord.x < subdiv_ccg.grid_size - 1);
  SubdivCCGCoord result = coord;
  result.x += 1;
  return result;
}

#ifdef WITH_OPENSUBDIV

/* For the input coordinate which is at the boundary of the grid do one step inside. */
static SubdivCCGCoord coord_step_inside_from_boundary(const SubdivCCG &subdiv_ccg,
                                                      const SubdivCCGCoord &coord)

{
  SubdivCCGCoord result = coord;
  const int grid_size_1 = subdiv_ccg.grid_size - 1;
  if (result.x == grid_size_1) {
    --result.x;
  }
  else if (result.y == grid_size_1) {
    --result.y;
  }
  else if (result.x == 0) {
    ++result.x;
  }
  else if (result.y == 0) {
    ++result.y;
  }
  else {
    BLI_assert_msg(0, "non-boundary element given");
  }
  return result;
}

BLI_INLINE
int next_grid_index_from_coord(const SubdivCCG &subdiv_ccg, const SubdivCCGCoord &coord)
{
  const IndexRange face = subdiv_ccg.faces[subdiv_ccg.grid_to_face_map[coord.grid_index]];
  const int face_grid_index = coord.grid_index;
  int next_face_grid_index = face_grid_index + 1 - face.start();
  if (next_face_grid_index == face.size()) {
    next_face_grid_index = 0;
  }
  return face.start() + next_face_grid_index;
}
BLI_INLINE int prev_grid_index_from_coord(const SubdivCCG &subdiv_ccg, const SubdivCCGCoord &coord)
{
  const IndexRange face = subdiv_ccg.faces[subdiv_ccg.grid_to_face_map[coord.grid_index]];
  const int face_grid_index = coord.grid_index;
  int prev_face_grid_index = face_grid_index - 1 - face.start();
  if (prev_face_grid_index < 0) {
    prev_face_grid_index = face.size() - 1;
  }
  return face.start() + prev_face_grid_index;
}

/* Simple case of getting neighbors of a corner coordinate: the corner is a face center, so
 * can only iterate over grid of a single face, without looking into adjacency. */
static void neighbor_coords_corner_center_get(const SubdivCCG &subdiv_ccg,
                                              const SubdivCCGCoord &coord,
                                              const bool include_duplicates,
                                              SubdivCCGNeighbors &r_neighbors)
{
  const IndexRange face = subdiv_ccg.faces[subdiv_ccg.grid_to_face_map[coord.grid_index]];
  const int num_adjacent_grids = face.size();

  subdiv_ccg_neighbors_init(
      r_neighbors, num_adjacent_grids, (include_duplicates) ? num_adjacent_grids - 1 : 0);

  int duplicate_face_grid_index = num_adjacent_grids;
  for (int face_grid_index = 0; face_grid_index < num_adjacent_grids; ++face_grid_index) {
    SubdivCCGCoord neighbor_coord;
    neighbor_coord.grid_index = face.start() + face_grid_index;
    neighbor_coord.x = 1;
    neighbor_coord.y = 0;
    r_neighbors.coords[face_grid_index] = neighbor_coord;

    if (include_duplicates && neighbor_coord.grid_index != coord.grid_index) {
      neighbor_coord.x = 0;
      r_neighbors.coords[duplicate_face_grid_index++] = neighbor_coord;
    }
  }
}

/* Get index within adjacent_verts array for the given CCG coordinate. */
static int adjacent_vertex_index_from_coord(const SubdivCCG &subdiv_ccg,
                                            const SubdivCCGCoord &coord)
{
  Subdiv *subdiv = subdiv_ccg.subdiv;
  const opensubdiv::TopologyRefinerImpl *topology_refiner = subdiv->topology_refiner;

  const int face_index = subdiv_ccg.grid_to_face_map[coord.grid_index];
  const IndexRange face = subdiv_ccg.faces[face_index];
  const int face_grid_index = coord.grid_index - face.start();

  const OpenSubdiv::Far::ConstIndexArray face_vertices =
      topology_refiner->base_level().GetFaceVertices(face_index);

  const int adjacent_vertex_index = face_vertices[face_grid_index];
  return adjacent_vertex_index;
}

/* The corner is adjacent to a coarse vertex. */
static void neighbor_coords_corner_vertex_get(const SubdivCCG &subdiv_ccg,
                                              const SubdivCCGCoord &coord,
                                              const bool include_duplicates,
                                              SubdivCCGNeighbors &r_neighbors)
{
  Subdiv *subdiv = subdiv_ccg.subdiv;
  const opensubdiv::TopologyRefinerImpl *topology_refiner = subdiv->topology_refiner;

  const int adjacent_vertex_index = adjacent_vertex_index_from_coord(subdiv_ccg, coord);
  const OpenSubdiv::Far::ConstIndexArray vertex_edges =
      topology_refiner->base_level().GetVertexEdges(adjacent_vertex_index);

  const SubdivCCGAdjacentVertex &adjacent_vert = subdiv_ccg.adjacent_verts[adjacent_vertex_index];
  const int num_adjacent_faces = adjacent_vert.corner_coords.size();

  subdiv_ccg_neighbors_init(
      r_neighbors, vertex_edges.size(), (include_duplicates) ? num_adjacent_faces - 1 : 0);

  for (int i = 0; i < vertex_edges.size(); ++i) {
    const int edge_index = vertex_edges[i];

    /* Use very first grid of every edge. */
    const int edge_face_index = 0;

    /* Depending edge orientation we use first (zero-based) or previous-to-last point. */
    const OpenSubdiv::Far::ConstIndexArray edge_vertices_indices =
        topology_refiner->base_level().GetEdgeVertices(edge_index);
    int edge_point_index, duplicate_edge_point_index;
    if (edge_vertices_indices[0] == adjacent_vertex_index) {
      duplicate_edge_point_index = 0;
      edge_point_index = duplicate_edge_point_index + 1;
    }
    else {
      /* Edge "consists" of 2 grids, which makes it 2 * grid_size elements per edge.
       * The index of last edge element is 2 * grid_size - 1 (due to zero-based indices),
       * and we are interested in previous to last element. */
      duplicate_edge_point_index = subdiv_ccg.grid_size * 2 - 1;
      edge_point_index = duplicate_edge_point_index - 1;
    }

    const SubdivCCGAdjacentEdge &adjacent_edge = subdiv_ccg.adjacent_edges[edge_index];
    r_neighbors.coords[i] = adjacent_edge.boundary_coords[edge_face_index][edge_point_index];
  }

  if (include_duplicates) {
    /* Add duplicates of the current grid vertex in adjacent faces if requested. */
    for (int i = 0, duplicate_i = vertex_edges.size(); i < num_adjacent_faces; i++) {
      SubdivCCGCoord neighbor_coord = adjacent_vert.corner_coords[i];
      if (neighbor_coord.grid_index != coord.grid_index) {
        r_neighbors.coords[duplicate_i++] = neighbor_coord;
      }
    }
  }
}

static int adjacent_edge_index_from_coord(const SubdivCCG &subdiv_ccg, const SubdivCCGCoord &coord)
{
  Subdiv *subdiv = subdiv_ccg.subdiv;
  const opensubdiv::TopologyRefinerImpl *topology_refiner = subdiv->topology_refiner;

  const int face_index = subdiv_ccg.grid_to_face_map[coord.grid_index];
  const IndexRange face = subdiv_ccg.faces[face_index];
  const int face_grid_index = coord.grid_index - face.start();

  const OpenSubdiv::Far::ConstIndexArray face_edges = topology_refiner->base_level().GetFaceEdges(
      face_index);

  const int grid_size_1 = subdiv_ccg.grid_size - 1;
  int adjacent_edge_index = -1;
  if (coord.x == grid_size_1) {
    adjacent_edge_index = face_edges[face_grid_index];
  }
  else {
    BLI_assert(coord.y == grid_size_1);
    adjacent_edge_index = face_edges[face_grid_index == 0 ? face.size() - 1 : face_grid_index - 1];
  }

  return adjacent_edge_index;
}

static int adjacent_edge_point_index_from_coord(const SubdivCCG &subdiv_ccg,
                                                const SubdivCCGCoord &coord,
                                                const int adjacent_edge_index)
{
  Subdiv *subdiv = subdiv_ccg.subdiv;
  const opensubdiv::TopologyRefinerImpl *topology_refiner = subdiv->topology_refiner;

  const int adjacent_vertex_index = adjacent_vertex_index_from_coord(subdiv_ccg, coord);
  const OpenSubdiv::Far::ConstIndexArray edge_vertices_indices =
      topology_refiner->base_level().GetEdgeVertices(adjacent_edge_index);

  /* Vertex index of an edge which is used to see whether edge points in the right direction.
   * Tricky part here is that depending whether input coordinate is a maximum X or Y coordinate
   * of the grid we need to use different edge direction.
   * Basically, the edge adjacent to a previous loop needs to point opposite direction. */
  int directional_edge_vertex_index = -1;

  const int grid_size_1 = subdiv_ccg.grid_size - 1;
  int adjacent_edge_point_index = -1;
  if (coord.x == grid_size_1) {
    adjacent_edge_point_index = subdiv_ccg.grid_size - coord.y - 1;
    directional_edge_vertex_index = edge_vertices_indices[0];
  }
  else {
    BLI_assert(coord.y == grid_size_1);
    adjacent_edge_point_index = subdiv_ccg.grid_size + coord.x;
    directional_edge_vertex_index = edge_vertices_indices[1];
  }

  /* Flip the index if the edge points opposite direction. */
  if (adjacent_vertex_index != directional_edge_vertex_index) {
    const int num_edge_points = subdiv_ccg.grid_size * 2;
    adjacent_edge_point_index = num_edge_points - adjacent_edge_point_index - 1;
  }

  return adjacent_edge_point_index;
}

/* Adjacent edge has two points in the middle which corresponds to grid corners, but which are
 * the same point in the final geometry.
 * So need to use extra step when calculating next/previous points, so we don't go from a corner
 * of one grid to a corner of adjacent grid. */
static int next_adjacent_edge_point_index(const SubdivCCG &subdiv_ccg, const int point_index)
{
  if (point_index == subdiv_ccg.grid_size - 1) {
    return point_index + 2;
  }
  return point_index + 1;
}
static int prev_adjacent_edge_point_index(const SubdivCCG &subdiv_ccg, const int point_index)
{
  if (point_index == subdiv_ccg.grid_size) {
    return point_index - 2;
  }
  return point_index - 1;
}

/* When the point index corresponds to a grid corner, returns the point index which corresponds to
 * the corner of the adjacent grid, as the adjacent edge has two separate points for each grid
 * corner at the middle of the edge. */
static int adjacent_grid_corner_point_index_on_edge(const SubdivCCG &subdiv_ccg,
                                                    const int point_index)
{
  if (point_index == subdiv_ccg.grid_size) {
    return point_index - 1;
  }
  return point_index + 1;
}

/* Common implementation of neighbor calculation when input coordinate is at the edge between two
 * coarse faces, but is not at the coarse vertex. */
static void neighbor_coords_edge_get(const SubdivCCG &subdiv_ccg,
                                     const SubdivCCGCoord &coord,
                                     const bool include_duplicates,
                                     SubdivCCGNeighbors &r_neighbors)

{
  const bool is_corner = is_corner_grid_coord(subdiv_ccg, coord);
  const int adjacent_edge_index = adjacent_edge_index_from_coord(subdiv_ccg, coord);
  const SubdivCCGAdjacentEdge *adjacent_edge = &subdiv_ccg.adjacent_edges[adjacent_edge_index];

  /* 2 neighbor points along the edge, plus one inner point per every adjacent grid. */
  const int num_adjacent_faces = adjacent_edge->boundary_coords.size();
  int num_duplicates = 0;
  if (include_duplicates) {
    num_duplicates += num_adjacent_faces - 1;
    if (is_corner) {
      /* When the coord is a grid corner, add an extra duplicate per adjacent grid in all adjacent
       * faces to the edge. */
      num_duplicates += num_adjacent_faces;
    }
  }
  subdiv_ccg_neighbors_init(r_neighbors, num_adjacent_faces + 2, num_duplicates);

  const int point_index = adjacent_edge_point_index_from_coord(
      subdiv_ccg, coord, adjacent_edge_index);
  const int point_index_duplicate = adjacent_grid_corner_point_index_on_edge(subdiv_ccg,
                                                                             point_index);

  const int next_point_index = next_adjacent_edge_point_index(subdiv_ccg, point_index);
  const int prev_point_index = prev_adjacent_edge_point_index(subdiv_ccg, point_index);

  int duplicate_i = num_adjacent_faces;
  for (int i = 0; i < num_adjacent_faces; ++i) {
    const Span<SubdivCCGCoord> boundary_coords = adjacent_edge->boundary_coords[i];
    /* One step into the grid from the edge for each adjacent face. */
    SubdivCCGCoord grid_coord = boundary_coords[point_index];
    r_neighbors.coords[i + 2] = coord_step_inside_from_boundary(subdiv_ccg, grid_coord);

    if (grid_coord.grid_index == coord.grid_index) {
      /* Previous and next along the edge for the current grid. */
      r_neighbors.coords[0] = boundary_coords[prev_point_index];
      r_neighbors.coords[1] = boundary_coords[next_point_index];
    }
    else if (include_duplicates) {
      /* Same coordinate on neighboring grids if requested. */
      r_neighbors.coords[duplicate_i + 2] = grid_coord;
      duplicate_i++;
    }

    /* When it is a corner, add the duplicate of the adjacent grid in the same face. */
    if (include_duplicates && is_corner) {
      SubdivCCGCoord duplicate_corner_grid_coord = boundary_coords[point_index_duplicate];
      r_neighbors.coords[duplicate_i + 2] = duplicate_corner_grid_coord;
      duplicate_i++;
    }
  }
  BLI_assert(duplicate_i - num_adjacent_faces == num_duplicates);
}

/* The corner is at the middle of edge between faces. */
static void neighbor_coords_corner_edge_get(const SubdivCCG &subdiv_ccg,
                                            const SubdivCCGCoord &coord,
                                            const bool include_duplicates,
                                            SubdivCCGNeighbors &r_neighbors)
{
  neighbor_coords_edge_get(subdiv_ccg, coord, include_duplicates, r_neighbors);
}

/* Input coordinate is at one of 4 corners of its grid corners. */
static void neighbor_coords_corner_get(const SubdivCCG &subdiv_ccg,
                                       const SubdivCCGCoord &coord,
                                       const bool include_duplicates,
                                       SubdivCCGNeighbors &r_neighbors)
{
  if (coord.x == 0 && coord.y == 0) {
    neighbor_coords_corner_center_get(subdiv_ccg, coord, include_duplicates, r_neighbors);
  }
  else {
    const int grid_size_1 = subdiv_ccg.grid_size - 1;
    if (coord.x == grid_size_1 && coord.y == grid_size_1) {
      neighbor_coords_corner_vertex_get(subdiv_ccg, coord, include_duplicates, r_neighbors);
    }
    else {
      neighbor_coords_corner_edge_get(subdiv_ccg, coord, include_duplicates, r_neighbors);
    }
  }
}

/* Simple case of getting neighbors of a boundary coordinate: the input coordinate is at the
 * boundary between two grids of the same face and there is no need to check adjacency with
 * other faces. */
static void neighbor_coords_boundary_inner_get(const SubdivCCG &subdiv_ccg,
                                               const SubdivCCGCoord &coord,
                                               const bool include_duplicates,
                                               SubdivCCGNeighbors &r_neighbors)
{
  subdiv_ccg_neighbors_init(r_neighbors, 4, (include_duplicates) ? 1 : 0);

  if (coord.x == 0) {
    r_neighbors.coords[0] = coord_at_prev_row(subdiv_ccg, coord);
    r_neighbors.coords[1] = coord_at_next_row(subdiv_ccg, coord);
    r_neighbors.coords[2] = coord_at_next_col(subdiv_ccg, coord);

    r_neighbors.coords[3].grid_index = prev_grid_index_from_coord(subdiv_ccg, coord);
    r_neighbors.coords[3].x = coord.y;
    r_neighbors.coords[3].y = 1;

    if (include_duplicates) {
      r_neighbors.coords[4] = r_neighbors.coords[3];
      r_neighbors.coords[4].y = 0;
    }
  }
  else if (coord.y == 0) {
    r_neighbors.coords[0] = coord_at_prev_col(subdiv_ccg, coord);
    r_neighbors.coords[1] = coord_at_next_col(subdiv_ccg, coord);
    r_neighbors.coords[2] = coord_at_next_row(subdiv_ccg, coord);

    r_neighbors.coords[3].grid_index = next_grid_index_from_coord(subdiv_ccg, coord);
    r_neighbors.coords[3].x = 1;
    r_neighbors.coords[3].y = coord.x;

    if (include_duplicates) {
      r_neighbors.coords[4] = r_neighbors.coords[3];
      r_neighbors.coords[4].x = 0;
    }
  }
}

/* Input coordinate is on an edge between two faces. Need to check adjacency. */
static void neighbor_coords_boundary_outer_get(const SubdivCCG &subdiv_ccg,
                                               const SubdivCCGCoord &coord,
                                               const bool include_duplicates,
                                               SubdivCCGNeighbors &r_neighbors)
{
  neighbor_coords_edge_get(subdiv_ccg, coord, include_duplicates, r_neighbors);
}

/* Input coordinate is at one of 4 boundaries of its grid.
 * It could either be an inner boundary (which connects face center to the face edge) or could be
 * a part of coarse face edge. */
static void neighbor_coords_boundary_get(const SubdivCCG &subdiv_ccg,
                                         const SubdivCCGCoord &coord,
                                         const bool include_duplicates,
                                         SubdivCCGNeighbors &r_neighbors)
{
  if (is_inner_edge_grid_coordinate(subdiv_ccg, coord)) {
    neighbor_coords_boundary_inner_get(subdiv_ccg, coord, include_duplicates, r_neighbors);
  }
  else {
    neighbor_coords_boundary_outer_get(subdiv_ccg, coord, include_duplicates, r_neighbors);
  }
}

/* Input coordinate is inside of its grid, all the neighbors belong to the same grid. */
static void neighbor_coords_inner_get(const SubdivCCG &subdiv_ccg,
                                      const SubdivCCGCoord &coord,
                                      SubdivCCGNeighbors &r_neighbors)
{
  subdiv_ccg_neighbors_init(r_neighbors, 4, 0);

  r_neighbors.coords[0] = coord_at_prev_row(subdiv_ccg, coord);
  r_neighbors.coords[1] = coord_at_next_row(subdiv_ccg, coord);
  r_neighbors.coords[2] = coord_at_prev_col(subdiv_ccg, coord);
  r_neighbors.coords[3] = coord_at_next_col(subdiv_ccg, coord);
}

#endif

void BKE_subdiv_ccg_neighbor_coords_get(const SubdivCCG &subdiv_ccg,
                                        const SubdivCCGCoord &coord,
                                        const bool include_duplicates,
                                        SubdivCCGNeighbors &r_neighbors)
{
#ifdef WITH_OPENSUBDIV
  BLI_assert(coord.grid_index >= 0);
  BLI_assert(coord.grid_index < subdiv_ccg.grids_num);
  BLI_assert(coord.x >= 0);
  BLI_assert(coord.x < subdiv_ccg.grid_size);
  BLI_assert(coord.y >= 0);
  BLI_assert(coord.y < subdiv_ccg.grid_size);

  if (is_corner_grid_coord(subdiv_ccg, coord)) {
    neighbor_coords_corner_get(subdiv_ccg, coord, include_duplicates, r_neighbors);
  }
  else if (is_boundary_grid_coord(subdiv_ccg, coord)) {
    neighbor_coords_boundary_get(subdiv_ccg, coord, include_duplicates, r_neighbors);
  }
  else {
    neighbor_coords_inner_get(subdiv_ccg, coord, r_neighbors);
  }

#  ifndef NDEBUG
  for (const int i : r_neighbors.coords.index_range()) {
    BLI_assert(BKE_subdiv_ccg_check_coord_valid(subdiv_ccg, r_neighbors.coords[i]));
  }
#  endif
#else
  UNUSED_VARS(subdiv_ccg, coord, include_duplicates, r_neighbors);
#endif
}

static void adjacent_vertices_index_from_adjacent_edge(const SubdivCCG &subdiv_ccg,
                                                       const SubdivCCGCoord &coord,
                                                       const Span<int> corner_verts,
                                                       const OffsetIndices<int> faces,
                                                       int &r_v1,
                                                       int &r_v2)
{
  const int grid_size_1 = subdiv_ccg.grid_size - 1;
  const int face_index = BKE_subdiv_ccg_grid_to_face_index(subdiv_ccg, coord.grid_index);
  const IndexRange face = faces[face_index];
  r_v1 = corner_verts[coord.grid_index];

  const int corner = bke::mesh::face_find_corner_from_vert(face, corner_verts, r_v1);
  if (coord.x == grid_size_1) {
    const int next = bke::mesh::face_corner_next(face, corner);
    r_v2 = corner_verts[next];
  }
  if (coord.y == grid_size_1) {
    const int prev = bke::mesh::face_corner_prev(face, corner);
    r_v2 = corner_verts[prev];
  }
}

SubdivCCGAdjacencyType BKE_subdiv_ccg_coarse_mesh_adjacency_info_get(
    const SubdivCCG &subdiv_ccg,
    const SubdivCCGCoord &coord,
    const Span<int> corner_verts,
    const OffsetIndices<int> faces,
    int &r_v1,
    int &r_v2)
{

  const int grid_size_1 = subdiv_ccg.grid_size - 1;
  if (is_corner_grid_coord(subdiv_ccg, coord)) {
    if (coord.x == 0 && coord.y == 0) {
      /* Grid corner in the center of a face. */
      return SubdivCCGAdjacencyType::None;
    }
    if (coord.x == grid_size_1 && coord.y == grid_size_1) {
      /* Grid corner adjacent to a coarse mesh vertex. */
      r_v1 = r_v2 = corner_verts[coord.grid_index];
      return SubdivCCGAdjacencyType::Vertex;
    }
    /* Grid corner adjacent to the middle of a coarse mesh edge. */
    adjacent_vertices_index_from_adjacent_edge(subdiv_ccg, coord, corner_verts, faces, r_v1, r_v2);
    return SubdivCCGAdjacencyType::Edge;
  }

  if (is_boundary_grid_coord(subdiv_ccg, coord)) {
    if (!is_inner_edge_grid_coordinate(subdiv_ccg, coord)) {
      /* Grid boundary adjacent to a coarse mesh edge. */
      adjacent_vertices_index_from_adjacent_edge(
          subdiv_ccg, coord, corner_verts, faces, r_v1, r_v2);
      return SubdivCCGAdjacencyType::Edge;
    }
  }
  return SubdivCCGAdjacencyType::None;
}

bool BKE_subdiv_ccg_coord_is_mesh_boundary(const OffsetIndices<int> faces,
                                           const Span<int> corner_verts,
                                           const BitSpan boundary_verts,
                                           const Set<OrderedEdge> &boundary_edges,
                                           const SubdivCCG &subdiv_ccg,
                                           const SubdivCCGCoord coord)
{
  int v1, v2;
  const SubdivCCGAdjacencyType adjacency = BKE_subdiv_ccg_coarse_mesh_adjacency_info_get(
      subdiv_ccg, coord, corner_verts, faces, v1, v2);
  switch (adjacency) {
    case SubdivCCGAdjacencyType::Vertex:
      return boundary_verts[v1];
    case SubdivCCGAdjacencyType::Edge:
      return boundary_edges.contains(OrderedEdge(v1, v2));
    case SubdivCCGAdjacencyType::None:
      return false;
  }
  BLI_assert_unreachable();
  return false;
}

BitGroupVector<> &BKE_subdiv_ccg_grid_hidden_ensure(SubdivCCG &subdiv_ccg)
{
  if (subdiv_ccg.grid_hidden.is_empty()) {
    const int grid_area = subdiv_ccg.grid_area;
    subdiv_ccg.grid_hidden = BitGroupVector<>(subdiv_ccg.grids_num, grid_area, false);
  }
  return subdiv_ccg.grid_hidden;
}

void BKE_subdiv_ccg_grid_hidden_free(SubdivCCG &subdiv_ccg)
{
  subdiv_ccg.grid_hidden = {};
}

static void subdiv_ccg_coord_to_ptex_coord(const SubdivCCG &subdiv_ccg,
                                           const SubdivCCGCoord &coord,
                                           int &r_ptex_face_index,
                                           float &r_u,
                                           float &r_v)
{
  Subdiv *subdiv = subdiv_ccg.subdiv;

  const float grid_size = subdiv_ccg.grid_size;
  const float grid_size_1_inv = 1.0f / (grid_size - 1);

  const float grid_u = coord.x * grid_size_1_inv;
  const float grid_v = coord.y * grid_size_1_inv;

  const int face_index = BKE_subdiv_ccg_grid_to_face_index(subdiv_ccg, coord.grid_index);
  const OffsetIndices<int> faces = subdiv_ccg.faces;
  const IndexRange face = faces[face_index];
  const Span<int> face_ptex_offset = face_ptex_offset_get(subdiv);
  r_ptex_face_index = face_ptex_offset[face_index];

  const float corner = coord.grid_index - face.start();

  if (face.size() == 4) {
    rotate_grid_to_quad(corner, grid_u, grid_v, &r_u, &r_v);
  }
  else {
    r_ptex_face_index += corner;
    r_u = 1.0f - grid_v;
    r_v = 1.0f - grid_u;
  }
}

void BKE_subdiv_ccg_eval_limit_positions(const SubdivCCG &subdiv_ccg,
                                         const CCGKey &key,
                                         const int grid_index,
                                         const MutableSpan<float3> r_limit_positions)
{
  SubdivCCGCoord coord{};
  coord.grid_index = grid_index;
  for (const int y : IndexRange(key.grid_size)) {
    for (const int x : IndexRange(key.grid_size)) {
      const int i = CCG_grid_xy_to_index(key.grid_size, x, y);
      coord.x = x;
      coord.y = y;

      int ptex_face_index;
      float u, v;
      subdiv_ccg_coord_to_ptex_coord(subdiv_ccg, coord, ptex_face_index, u, v);

      r_limit_positions[i] = eval_limit_point(subdiv_ccg.subdiv, ptex_face_index, u, v);
    }
  }
}

/** \} */

}

namespace blender {
#ifdef WITH_OPENSUBDIV
/* SHAPEKEY_CCG_POST_V28_NAMESPACE_REPAIR_V3 */
/* SHAPEKEY_CCG_POST_V28
 *
 * The V2.3 local stitch and BKE_subdiv_ccg_update_normals() both discover,
 * hash and sort the exact same coarse-edge/coarse-vertex adjacency. Reuse that
 * adjacency for the position stitch and the subsequent normal seam averaging.
 * Geometry math and operation order stay unchanged.
 */
static bool shape_key_ccg_reuse_adjacency_enabled()
{
  const char *value = std::getenv("BLENDER_SHAPEKEY_REUSE_ADJACENCY");
  return value == nullptr || value[0] == '\0' || value[0] != '0';
}

static void shape_key_ccg_stitch_update_normals(SubdivCCG &subdiv_ccg,
                                                 const IndexMask &face_mask,
                                                 double &r_stitch_ms,
                                                 double &r_normals_ms,
    const bool update_masks)
{
  Set<int> adjacent_vert_set;
  Set<int> adjacent_edge_set;
  subdiv_ccg_affected_face_adjacency(
      subdiv_ccg, face_mask, adjacent_vert_set, adjacent_edge_set);

  Vector<int> adjacent_verts(adjacent_vert_set.begin(), adjacent_vert_set.end());
  Vector<int> adjacent_edges(adjacent_edge_set.begin(), adjacent_edge_set.end());
  std::ranges::sort(adjacent_verts);
  std::ranges::sort(adjacent_edges);

  IndexMaskMemory edge_memory;
  IndexMaskMemory vert_memory;
  const IndexMask adjacent_edge_mask =
      IndexMask::from_indices(adjacent_edges.as_span(), edge_memory);
  const IndexMask adjacent_vert_mask =
      IndexMask::from_indices(adjacent_verts.as_span(), vert_memory);
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);

  const double stitch_start = BLI_time_now_seconds();
  face_mask.foreach_index(
      [&](const int face_index) {
        subdiv_ccg_average_inner_face_grids(
            subdiv_ccg, key, subdiv_ccg.faces[face_index], nullptr, update_masks);
      },
      exec_mode::grain_size(512));
  subdiv_ccg_average_boundaries(subdiv_ccg, key, adjacent_edge_mask, nullptr, update_masks);
  subdiv_ccg_average_corners(subdiv_ccg, key, adjacent_vert_mask, nullptr, update_masks);
  r_stitch_ms = (BLI_time_now_seconds() - stitch_start) * 1000.0;

  const double normals_start = BLI_time_now_seconds();
  if (!subdiv_ccg.normals.is_empty()) {
    subdiv_ccg_recalc_inner_grid_normals(subdiv_ccg, face_mask, nullptr, update_masks);
    subdiv_ccg_average_boundaries(subdiv_ccg, key, adjacent_edge_mask, nullptr, update_masks);
    subdiv_ccg_average_corners(subdiv_ccg, key, adjacent_vert_mask, nullptr, update_masks);
  }
  r_normals_ms = (BLI_time_now_seconds() - normals_start) * 1000.0;
}

/* LAYER_WEIGHT_SURFACE_REUSE_V1_1_FIX
 * Reuse the already validated Shape Key adjacency path for layer weight updates.
 */
void BKE_subdiv_ccg_stitch_update_normals_reuse(SubdivCCG &subdiv_ccg,
                                                const IndexMask &face_mask,
                                                double &r_stitch_ms,
                                                double &r_normals_ms,
    const bool update_masks)
{
  shape_key_ccg_stitch_update_normals(
      subdiv_ccg, face_mask, r_stitch_ms, r_normals_ms, update_masks);
}

#endif  /* WITH_OPENSUBDIV */
}  // namespace blender

  // namespace blender

