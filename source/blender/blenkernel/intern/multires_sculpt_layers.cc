/* SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 */

#include <algorithm>
#include <array>
#include <map>
#include <vector>
#include <type_traits>
#include "BLI_kdtree.hh"
#include <cfloat>
#include <climits>
#include <cstring>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "BKE_multires_sculpt_layers.hh"
#include "BKE_multires_reader_census_stable01.hh"
#include "BKE_multires_layer_residual_stable01.hh"
#include "BKE_multires_separate_correction_plan.hh"
#include "BKE_multires_symmetry_correction_plan.hh"
#include "BKE_multires_symmetry_response.hh"
#include "BKE_multires_separate_low_response.hh"
#include "BKE_multires_canonical_seam_perf06.hh"
#include "BKE_multires_graph_output_probe.hh"
#include "BKE_multires_layer_smooth_reference.hh"
#include "BKE_sculpt_cold_start_profile.hh"
#include <unordered_map>
#include <memory>
#include <new>
#include <stdexcept>
#include "polypaint_cpu_math.hh"
#include "BLI_color.hh"
#include "multires_layer_base_math.hh"
#include "multires_layer_corner_identity.hh"
#include "multires_shape_key_support.hh"
#include "BKE_attribute.hh"
#include "BKE_idprop.hh"
#include "BKE_subdiv.hh"
#include "BKE_customdata.hh"
#include "BKE_key.hh"
#include "BKE_deform.hh"
#include "BKE_lib_id.hh"
#include "BKE_mesh_runtime.hh"
#include "BKE_multires.hh"
#include "BKE_multires_corner_orientation.hh"
#include "BKE_multires_transaction.hh"
#include "BKE_multires_sparse_owned_exchange.hh"
#include "multires_native_high_owner_v02.hh"
#include "multires_native_layer_exchange.hh"
#include "BKE_multires_domain.hh"
#include "BKE_sculpt_facesets_quad_edit_v18.hh"
#include "BKE_sculpt_facesets_shared_edit.hh"
#include "BKE_sculpt_facesets_native_shadow.hh"
#include <limits>
#include "BKE_modifier.hh"
#include "BKE_mesh.hh"
#include "BKE_mesh_types.hh"
#include "BKE_object_types.hh"
#include "DEG_depsgraph_query.hh"
#include "BKE_paint.hh"
#include "BKE_paint_bvh.hh"
#include "BKE_shrinkwrap.hh"
#include "BKE_subdiv_ccg.hh"
#include "BKE_subdiv_eval.hh"
#include "BKE_subdiv_foreach.hh"
#include "BKE_subdiv_mesh.hh"
#ifdef WITH_OPENSUBDIV
#  include "opensubdiv_evaluator.hh"
#  include "opensubdiv_evaluator_capi.hh"
#endif
#include "multires_reshape.hh"
#include "DNA_mesh_types.h"
#include "DNA_key_types.h"
#include "DNA_object_types.h"

#include "DNA_modifier_types.h"
#include "DNA_meshdata_types.h"

#include <mutex>
#include <unordered_set>

#include "BLI_listbase.h"
#include "BLI_array.hh"
#include "BLI_bit_vector.hh"
#include "BLI_index_mask.hh"
#include "BLI_bitmap.h"
#include "BLI_string.h"
#include "BLI_string_utils.hh"
#include "BLI_math_vector.hh"
#include "BLI_math_base.hh"
#include "BLI_map.hh"
#include "BLI_memory_utils.hh"
#include "BLI_set.hh"
#include "BLI_math_vector.h"
#include "BLI_math_matrix.h"
#include "BLI_math_matrix.hh"
#include "BLI_path_utils.hh"
#include "BLI_task.hh"
#include "BLI_threads.h"
#include "BLI_time.h"

#include "DEG_depsgraph_query.hh"

#include "MEM_guardedalloc.h"
#include "multires_detail_transfer_v01.hh"

namespace blender::bke::multires_layers {

using NativeLayerHighRuntime = resident_high::LayerHighRuntime<MultiresSculptLayer>;

/* The registry has an explicit CCG destruction hook. Its entries borrow only
 * that CCG's topology, never original/evaluated Mesh, Object or layer pointers. */
struct SmoothL0Reference {
  bke::subdiv::Subdiv values{};
  Array<float3> coarse_snapshot;
  float strength = 0.0f;
  bool has_values = false;
  bool snapshot_valid = false;
  ~SmoothL0Reference()
  {
#ifdef WITH_OPENSUBDIV
    delete values.evaluator;
#endif
    values.evaluator = nullptr;
    values.topology_refiner = nullptr; /* Borrowed, owned by the live CCG. */
  }
};
static std::unordered_map<const SubdivCCG *, std::unique_ptr<SmoothL0Reference>> &smooth_l0_references()
{
  static std::unordered_map<const SubdivCCG *, std::unique_ptr<SmoothL0Reference>> entries;
  return entries;
}
static std::unordered_map<const SubdivCCG *, std::unique_ptr<SmoothL0Reference>> &detail_l0_references()
{
  static std::unordered_map<const SubdivCCG *, std::unique_ptr<SmoothL0Reference>> entries;
  return entries;
}
static std::mutex &smooth_l0_reference_mutex()
{
  static std::mutex mutex;
  return mutex;
}
void smooth_l0_reference_clear(const SubdivCCG &ccg)
{
  std::lock_guard<std::mutex> lock(smooth_l0_reference_mutex());
  smooth_l0_references().erase(&ccg);
  detail_l0_references().erase(&ccg);
}
static bool l0_reference_prepare(const MultiresSculptLayer &layer,
                                 const Mesh &mesh,
                                 SubdivCCG &ccg,
                                 const SmoothL0Reference *&r_reference,
                                 const bool protected_layers)
{
  r_reference = nullptr;
  if (!layer.base_deltas) {
    return true;
  }
  if (!ccg.subdiv || !ccg.subdiv->topology_refiner ||
      layer.base_verts_num != mesh.verts_num || mesh.corners_num != ccg.grids_num ||
      mesh.faces_num != ccg.faces.size() || !std::isfinite(layer.strength)) {
    return false;
  }
#ifndef WITH_OPENSUBDIV
  return false;
#else
  bke::sculpt_cold_v01::Scope profile("smooth.l0_reference", &ccg);
  std::lock_guard<std::mutex> lock(smooth_l0_reference_mutex());
  auto &slot = (protected_layers ? detail_l0_references() : smooth_l0_references())[&ccg];
  if (!slot) {
    slot = std::make_unique<SmoothL0Reference>();
    slot->values.settings = ccg.subdiv->settings;
    slot->values.topology_refiner = ccg.subdiv->topology_refiner;
    /* Pin the immutable refiner when S02 owns it. Numeric evaluators remain
     * independent; the non-shared route still relies on the CCG boundary. */
    slot->values.shared_cpu_topology_s02 = ccg.subdiv->shared_cpu_topology_s02;
  }
  SmoothL0Reference &entry = *slot;
  if (entry.values.topology_refiner != ccg.subdiv->topology_refiner ||
      entry.values.shared_cpu_topology_s02 != ccg.subdiv->shared_cpu_topology_s02)
  {
    /* Never use numeric values prepared for a different refiner. */
    return false;
  }
  static_assert(sizeof(float3) == sizeof(float[3]));
  const size_t bytes = size_t(mesh.verts_num) * sizeof(float3);
  if (entry.snapshot_valid && entry.coarse_snapshot.size() == mesh.verts_num &&
      entry.strength == layer.strength &&
      std::memcmp(entry.coarse_snapshot.data(), layer.base_deltas, bytes) == 0) {
    r_reference = entry.has_values ? &entry : nullptr;
    profile.mark("EXACT_COARSE_HIT");
    return true;
  }
  Array<float3> weighted(mesh.verts_num);
  bool nonzero = false;
  for (const int i : weighted.index_range()) {
    weighted[i] = float3(layer.base_deltas[i]) * layer.strength;
    if (!std::isfinite(weighted[i].x) || !std::isfinite(weighted[i].y) ||
        !std::isfinite(weighted[i].z)) {
      return false;
    }
    nonzero |= weighted[i] != float3(0.0f);
  }
  profile.mark("COARSE_VALUES");
  /* Refinement mutates numeric buffers in place. Invalidate the previous
   * witness first, so an exception cannot make an old key a false cache hit.
   * Allocate the next snapshot before touching those buffers. */
  entry.snapshot_valid = false;
  entry.has_values = false;
  const auto discard_failed_values = [&]() {
    if (!entry.snapshot_valid) {
      delete entry.values.evaluator;
      entry.values.evaluator = nullptr;
    }
  };
  BLI_SCOPED_DEFER(discard_failed_values);
  if (entry.coarse_snapshot.size() != mesh.verts_num) {
    entry.coarse_snapshot.reinitialize(mesh.verts_num);
  }
  if (nonzero) {
    /* Reuse the existing live topology. This evaluator has independent numeric
     * buffers, so no positions, native displacement, masks or UVs are overwritten. */
    if (!bke::subdiv::eval_begin_from_mesh(&entry.values, &mesh,
                                          bke::subdiv::SUBDIV_EVALUATOR_TYPE_CPU,
                                          weighted)) {
      return false;
    }
    profile.mark("REFINE_CHANGED_VALUES");
  }
  std::memcpy(entry.coarse_snapshot.data(), layer.base_deltas, bytes);
  entry.strength = layer.strength;
  entry.has_values = nonzero;
  entry.snapshot_valid = true;
  r_reference = nonzero ? &entry : nullptr;
  return true;
#endif
}
bool smooth_l0_reference_prepare(const MultiresSculptLayer &layer,
                                 const Mesh &mesh, SubdivCCG &ccg,
                                 const SmoothL0Reference *&r_reference)
{
  if (layer.base_deltas &&
      (layer.base_verts_num != mesh.verts_num || mesh.verts_num < 0 ||
       MEM_allocN_len(layer.base_deltas) < size_t(mesh.verts_num) * sizeof(float[3]))) {
    r_reference = nullptr;
    return false;
  }
  return l0_reference_prepare(layer, mesh, ccg, r_reference, false);
}
bool detail_l0_reference_prepare(const MultiresModifierData &mmd,
                                 const MultiresSculptLayer &active,
                                 const Mesh &mesh, SubdivCCG &ccg,
                                 const SmoothL0Reference *&r_reference)
{
  r_reference = nullptr;
  Array<float3> sum;
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (&layer == &active || !is_effective(layer) || !layer.base_deltas) { continue; }
    if (layer.base_verts_num != mesh.verts_num || mesh.verts_num < 0 ||
        !std::isfinite(layer.strength) ||
        MEM_allocN_len(layer.base_deltas) < size_t(mesh.verts_num) * sizeof(float[3])) {
      return false;
    }
    if (sum.is_empty()) { sum.reinitialize(mesh.verts_num); sum.fill(float3(0)); }
    for (const int i : sum.index_range()) {
      sum[i] += float3(layer.base_deltas[i]) * layer.strength;
    }
  }
  if (sum.is_empty()) { return true; }
  MultiresSculptLayer aggregate{};
  aggregate.base_deltas = reinterpret_cast<float (*)[3]>(sum.data());
  aggregate.base_verts_num = mesh.verts_num;
  aggregate.strength = 1.0f;
  return l0_reference_prepare(aggregate, mesh, ccg, r_reference, true);
}
float3 smooth_l0_reference_sample(const SmoothL0Reference &reference,
                                  const int ptex, const float u, const float v)
{
  return bke::subdiv::eval_limit_point(
      const_cast<bke::subdiv::Subdiv *>(&reference.values), ptex, u, v);
}


struct LayerPayloadIndex {
  const MultiresSculptLayer *layer = nullptr;
  const MDisps *descriptors = nullptr;
  int grids_num = 0;
  int level = 0;
  int uid = 0;
  Vector<int> grids;

  void clear()
  {
    layer = nullptr;
    descriptors = nullptr;
    grids_num = level = uid = 0;
    grids.clear();
  }
};

static Vector<LayerPayloadIndex> &payload_indices()
{
  static Vector<LayerPayloadIndex> caches;
  return caches;
}

static constexpr int payload_index_capacity = 4;

static std::mutex &payload_index_mutex()
{
  static std::mutex mutex;
  return mutex;
}

struct LegacyZeroGridScan {
  const MDisps *descriptors = nullptr;
  int grids_num = 0;
  int level = 0;
  std::vector<uint8_t> checked;
};

static std::unordered_map<const MultiresSculptLayer *, LegacyZeroGridScan> &
legacy_zero_grid_scans()
{
  static std::unordered_map<const MultiresSculptLayer *, LegacyZeroGridScan> scans;
  return scans;
}

void payload_index_invalidate(const MultiresSculptLayer *layer)
{
  std::lock_guard<std::mutex> lock(payload_index_mutex());
  Vector<LayerPayloadIndex> &caches = payload_indices();
  if (layer == nullptr) {
    caches.clear();
  }
  else {
    caches.remove_if([&](const LayerPayloadIndex &cache) { return cache.layer == layer; });
  }
  if (layer == nullptr) {
    legacy_zero_grid_scans().clear();
  }
  else {
    legacy_zero_grid_scans().erase(layer);
  }
}

int64_t compact_legacy_zero_grid(MultiresSculptLayer &layer, const int grid_index)
{
  const char *env = BLI_getenv("BLENDER_SCULPT_LAYER_LEGACY_COMPACT");
  if (!NativeLayerHighRuntime::legacy_write_allowed(layer) ||
      correction_stage_present(layer) || env == nullptr || env[0] != '1' || env[1] != '\0' ||
      layer.disps == nullptr ||
      grid_index < 0 || grid_index >= layer.grids_num ||
      layer.level <= 0 || layer.level > 13 ||
      MEM_allocN_len(layer.disps) < size_t(layer.grids_num) * sizeof(MDisps))
  {
    return 0;
  }

  const int side = subdiv::grid_size_from_level(layer.level);
  const int area = side * side;
  std::lock_guard<std::mutex> lock(payload_index_mutex());
  LegacyZeroGridScan &scan = legacy_zero_grid_scans()[&layer];
  if (scan.descriptors != layer.disps || scan.grids_num != layer.grids_num ||
      scan.level != layer.level || scan.checked.size() != size_t(layer.grids_num))
  {
    scan.descriptors = layer.disps;
    scan.grids_num = layer.grids_num;
    scan.level = layer.level;
    scan.checked.assign(layer.grids_num, uint8_t(0));
  }
  if (scan.checked[grid_index]) {
    return 0;
  }
  scan.checked[grid_index] = 1;

  MDisps &grid = layer.disps[grid_index];
  if (grid.disps == nullptr || grid.level != layer.level || grid.totdisp != area ||
      MEM_allocN_len(grid.disps) < size_t(area) * sizeof(float[3])) {
    return 0;
  }
  for (int i = 0; i < area; i++) {
    const float *value = grid.disps[i];
    if (value[0] != 0.0f || value[1] != 0.0f || value[2] != 0.0f) {
      return 0;
    }
  }

  resident_high::legacy_release(grid);
  Vector<LayerPayloadIndex> &payload_caches = payload_indices();
  payload_caches.remove_if(
      [&](const LayerPayloadIndex &cache) { return cache.layer == &layer; });
  return int64_t(area) * int64_t(sizeof(float[3]));
}

int64_t compact_legacy_zero_payloads(MultiresModifierData &mmd, int *r_compacted_grids)
{
  int compacted_grids = 0;
  int64_t released_bytes = 0;
  const double start = BLI_time_now_seconds();

  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (!NativeLayerHighRuntime::legacy_write_allowed(layer) ||
        correction_stage_present(layer) || layer.disps == nullptr ||
        layer.grids_num <= 0 || layer.level <= 0 ||
        layer.level > 13 ||
        MEM_allocN_len(layer.disps) < size_t(layer.grids_num) * sizeof(MDisps))
    {
      continue;
    }
    const int side = subdiv::grid_size_from_level(layer.level);
    const int area = side * side;
    Array<uint8_t> zero_payloads(layer.grids_num, uint8_t(0));
    threading::parallel_for(IndexRange(layer.grids_num), 64, [&](const IndexRange range) {
      for (const int grid_index : range) {
        const MDisps &grid = layer.disps[grid_index];
        if (grid.disps == nullptr || grid.level != layer.level || grid.totdisp != area ||
            MEM_allocN_len(grid.disps) < size_t(area) * sizeof(float[3])) {
          continue;
        }
        bool is_zero = true;
        for (int i = 0; i < area; i++) {
          const float *value = grid.disps[i];
          if (value[0] != 0.0f || value[1] != 0.0f || value[2] != 0.0f) {
            is_zero = false;
            break;
          }
        }
        zero_payloads[grid_index] = is_zero ? uint8_t(1) : uint8_t(0);
      }
    });
    for (const int grid_index : IndexRange(layer.grids_num)) {
      if (!zero_payloads[grid_index]) {
        continue;
      }
      /* Revoke all cached observations before the first destructive store,
       * not after processing the entire stack. A later layer allocation
       * may fail after earlier pages have already been released. */
      if (compacted_grids == 0) {
        weight_hot_delta_cache_invalidate();
      }
      resident_high::legacy_release(layer.disps[grid_index]);
      compacted_grids++;
      released_bytes += int64_t(area) * int64_t(sizeof(float[3]));
    }
  }

  if (r_compacted_grids) {
    *r_compacted_grids = compacted_grids;
  }
  if (BLI_getenv("BLENDER_LAYER_RESP_TRACE")) {
    std::printf("[LAYER_LEGACY_COMPACT] boundary=FILE_LOAD grids=%d released=%.1fMiB total=%.3fms\n",
                compacted_grids,
                double(released_bytes) / (1024.0 * 1024.0),
                (BLI_time_now_seconds() - start) * 1000.0);
    std::fflush(stdout);
  }
  return released_bytes;
}

bool payload_grids(const MultiresSculptLayer &layer,
                   const int expected_grids,
                   Vector<int> &r_grids)
{
  r_grids.clear();
  if (layer.disps == nullptr || expected_grids <= 0 || layer.grids_num != expected_grids ||
      layer.level <= 0 || layer.level > 13 ||
      MEM_allocN_len(layer.disps) < size_t(expected_grids) * sizeof(MDisps))
  {
    return false;
  }
  const int side = subdiv::grid_size_from_level(layer.level);
  const int area = side * side;
  /* The index stores one int per occupied grid for a small set of hot layers and is
   * invalidated by every payload allocation/mutation path. Keep it enabled by
   * default: repeated Strength updates and A/B layer switching should not rescan
   * every grid descriptor. The fixed capacity bounds persistent memory.
   * Set BLENDER_SCULPT_LAYER_SUPPORT_CACHE=0 for diagnostics/A-B comparison. */
  const char *value = BLI_getenv("BLENDER_SCULPT_LAYER_SUPPORT_CACHE");
  const bool enabled = value == nullptr || value[0] == '\0' || value[0] != '0';
  std::lock_guard<std::mutex> lock(payload_index_mutex());
  Vector<LayerPayloadIndex> &caches = payload_indices();
  int cache_index = -1;
  if (enabled) {
    for (const int i : caches.index_range()) {
      const LayerPayloadIndex &candidate = caches[i];
      if (candidate.layer == &layer && candidate.descriptors == layer.disps &&
          candidate.grids_num == expected_grids && candidate.level == layer.level &&
          candidate.uid == layer.sculpt_uid)
      {
        cache_index = i;
        break;
      }
    }
  }
  const bool hit = cache_index >= 0;
  if (hit) {
    /* Validate occupied descriptors; zero-payload allocation changes invalidate
     * the index via grid_ensure before the next property transaction. */
    LayerPayloadIndex &cache = caches[cache_index];
    for (const int grid : cache.grids) {
      if (grid < 0 || grid >= expected_grids) {
        caches.remove(cache_index);
        return false;
      }
      const MDisps &data = layer.disps[grid];
      if (data.disps == nullptr || data.level != layer.level || data.totdisp != area) {
        caches.remove(cache_index);
        return false;
      }
    }
    /* A hit validates positive entries, but cannot by itself prove that
     * a formerly empty descriptor did not acquire a page. Audit the entire
     * support only in the lifetime diagnostic, not in the hot path. */
    if (multires_journal::native_lifetime_probe_enabled()) {
      size_t occupied = 0;
      for (int grid = 0; grid < expected_grids; ++grid) {
        if (layer.disps[grid].disps) {
          if (occupied >= size_t(cache.grids.size()) || cache.grids[occupied] != grid) {
            caches.remove(cache_index);
            return false;
          }
          ++occupied;
        }
      }
      if (occupied != size_t(cache.grids.size())) {
        caches.remove(cache_index);
        return false;
      }
    }
    r_grids.extend(cache.grids.as_span());
  }
  else {
    for (int grid = 0; grid < expected_grids; grid++) {
      const MDisps &data = layer.disps[grid];
      if (data.disps == nullptr) {
        continue;
      }
      if (data.level != layer.level || data.totdisp != area) {
        return false;
      }
      r_grids.append(grid);
    }
    if (enabled) {
      if (caches.size() >= payload_index_capacity) {
        caches.remove(0);
      }
      caches.append(LayerPayloadIndex{});
      LayerPayloadIndex &cache = caches.last();
      cache.layer = &layer;
      cache.descriptors = layer.disps;
      cache.grids_num = expected_grids;
      cache.level = layer.level;
      cache.uid = layer.sculpt_uid;
      cache.grids.extend(r_grids.as_span());
    }
  }
  if (BLI_getenv("BLENDER_LAYER_RESP_TRACE")) {
    std::printf("[LAYER_SUPPORT_INDEX] mode=%s grids=%d/%d\n",
                enabled ? (hit ? "HIT" : "BUILD") : "OFF",
                int(r_grids.size()), expected_grids);
  }
  return true;
}

bool is_effective(const MultiresSculptLayer &layer)
{
  return (layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0 && std::isfinite(layer.strength) &&
         std::abs(layer.strength) >= 1e-6f;
}

bool base_has_visible_layers(const MultiresModifierData &mmd)
{
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) {
      return true;
    }
  }
  return false;
}

MultiresModifierData *base_modifier(Object &object)
{
  for (ModifierData &md : object.modifiers) {
    if (md.type == eModifierType_Multires && (md.mode & eModifierMode_Realtime)) {
      auto *mmd = reinterpret_cast<MultiresModifierData *>(&md);
      if (mmd->sculptlvl == 0 || (mmd->flags & eMultiresModifierFlag_UseSculptBaseMesh)) {
        return mmd;
      }
      return nullptr;
    }
  }
  return nullptr;
}

MultiresSculptLayer *base_recording_layer(Object &object)
{
  MultiresModifierData *mmd = base_modifier(object);
  if (!mmd || (mmd->flags & eMultiresModifierFlag_UseSculptBaseMesh)) {
    return nullptr;
  }
  Mesh *mesh = id_cast<Mesh *>(object.data);
  if (!can_record(*mmd, *mesh)) {
    return nullptr;
  }
  return active(*mmd);
}

void base_ensure_vertex_ids(Mesh &mesh)
{
  if (mesh.attributes().contains(vertex_id_attribute)) {
    return;
  }
  SpanAttributeWriter<int> ids = mesh.attributes_for_write().lookup_or_add_for_write_span<int>(
      vertex_id_attribute, AttrDomain::Point);
  if (!ids || !multires_transaction::writer_valid(true, ids.domain == AttrDomain::Point, ids.span.size(), mesh.verts_num)) {
    if (ids) {
      ids.finish();
    }
    return;
  }
  for (const int vertex : ids.span.index_range()) {
    ids.span[vertex] = vertex + 1;
  }
  ids.finish();
}

class BaseDeltaRemapPlan {
  struct Staged {
    MultiresSculptLayer *layer;
    float (*deltas)[3];
    int count;
  };
  std::vector<Staged> staged_;
  int count_ = 0;
  bool ready_ = false;

 public:
  BaseDeltaRemapPlan() = default;
  BaseDeltaRemapPlan(const BaseDeltaRemapPlan &) = delete;
  BaseDeltaRemapPlan &operator=(const BaseDeltaRemapPlan &) = delete;
  ~BaseDeltaRemapPlan()
  {
    for (Staged &item : staged_) {
      MEM_SAFE_DELETE(item.deltas);
    }
  }

  bool prepare(MultiresModifierData &mmd, const int old_verts_num, const Span<int> new_to_old)
  {
    if (ready_ || !staged_.empty() || old_verts_num < 0 || new_to_old.size() > INT_MAX) {
      return false;
    }
    count_ = int(new_to_old.size());
    for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
      if (!layer.base_deltas && layer.base_verts_num == 0) {
        continue;
      }
      if (layer.base_verts_num != old_verts_num ||
          (layer.base_deltas &&
           MEM_allocN_len(layer.base_deltas) < size_t(old_verts_num) * sizeof(float[3]))) {
        return false;
      }
      float (*deltas)[3] = new_to_old.is_empty() ? nullptr :
          MEM_new_array_zeroed<float[3]>(new_to_old.size(), "remapped sculpt layer cage deltas");
      staged_.push_back({&layer, deltas, count_});
      if (!base_math::remap(layer.base_deltas, old_verts_num, new_to_old.data(), count_, deltas)) {
        return false;
      }
    }
    ready_ = true;
    return true;
  }

  /* Swapping twice restores the exact original payload pointers and counts.
   * The plan owns the inactive side until its destructor. */
  void exchange()
  {
    if (ready_) {
      for (Staged &item : staged_) {
        std::swap(item.layer->base_deltas, item.deltas);
        std::swap(item.layer->base_verts_num, item.count);
      }
    }
  }

  void publish()
  {
    exchange();
    ready_ = false;
  }
};

static bool prepare_base_topology_remap(MultiresModifierData &mmd, Mesh &mesh,
                                        BaseDeltaRemapPlan &plan, bool &reindex)
{
  int stored_count = -1;
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.base_verts_num < 0 ||
        bool(layer.base_deltas) != (layer.base_verts_num > 0))
    {
      return false;
    }
    if (layer.base_deltas || layer.base_verts_num > 0) {
      if (stored_count >= 0 && stored_count != layer.base_verts_num) {
        return false;
      }
      stored_count = layer.base_verts_num;
    }
  }
  /* Even without cage deltas, refuse an incompatible existing identity attribute.
   * Reindexing must not silently replace categorical data of another domain/type. */
  const GAttributeReader existing_ids = mesh.attributes().lookup(vertex_id_attribute);
  if (existing_ids &&
      (existing_ids.domain != AttrDomain::Point || !existing_ids.varray.type().is<int>() ||
       existing_ids.varray.size() != mesh.verts_num))
  {
    return false;
  }
  if (stored_count == -1) {
    /* No cage deltas depend on the old IDs. Reindex even if the attribute survived an edit,
     * so later creation of L0 deltas starts from the current vertex order. */
    reindex = true;
    return true;
  }
  /* Identity is categorical: never interpolate domains or convert types. */
  const GAttributeReader raw_ids = mesh.attributes().lookup(vertex_id_attribute);
  if (!raw_ids || raw_ids.domain != AttrDomain::Point || !raw_ids.varray.type().is<int>()) {
    return false;
  }
  const AttributeReader<int> ids_reader = raw_ids.typed<int>();
  if (!ids_reader) {
    return false;
  }
  const VArraySpan<int> ids(ids_reader.varray);
  if (ids.size() != mesh.verts_num) {
    return false;
  }
  bool identity = stored_count == mesh.verts_num;
  if (identity) {
    for (const int vertex : ids.index_range()) {
      identity &= ids[vertex] == vertex + 1;
    }
  }
  if (identity) {
    return true;
  }
  Array<int> counts(stored_count, 0);
  for (const int stored_id : ids) {
    if (stored_id > 0 && stored_id <= stored_count) {
      counts[stored_id - 1]++;
    }
  }
  Array<int> map(mesh.verts_num, -1);
  for (const int vertex : ids.index_range()) {
    const int stored_id = ids[vertex];
    if (stored_id > 0 && stored_id <= stored_count && counts[stored_id - 1] == 1) {
      map[vertex] = stored_id - 1;
    }
  }
  if (!plan.prepare(mmd, stored_count, map)) {
    return false;
  }
  reindex = true;
  return true;
}

bool base_remap_after_topology_edit(MultiresModifierData &mmd, Mesh &mesh)
{
  BaseDeltaRemapPlan plan;
  bool reindex = false;
  if (!prepare_base_topology_remap(mmd, mesh, plan, reindex)) {
    return false;
  }
  /* Do not discard the old identity attribute before acquiring its replacement.
   * Keep staged cage deltas unpublished if the writer cannot be acquired. */
  if (reindex) {
    const bool existed = mesh.attributes().contains(vertex_id_attribute);
    SpanAttributeWriter<int> ids = mesh.attributes_for_write().lookup_or_add_for_write_span<int>(
        vertex_id_attribute, AttrDomain::Point);
    if (!ids || !multires_transaction::writer_valid(true, ids.domain == AttrDomain::Point, ids.span.size(), mesh.verts_num)) {
      if (ids) {
        ids.finish();
      }
      if (!existed) {
        mesh.attributes_for_write().remove(vertex_id_attribute);
      }
      return false;
    }
    for (const int vertex : ids.span.index_range()) {
      ids.span[vertex] = vertex + 1;
    }
    ids.finish();
  }
  plan.publish();
  return true;
}

bool base_remap_for_l0_subdivision(MultiresModifierData &mmd,
                                  Mesh &mesh,
                                  FunctionRef<bool()> prepare_binding)
{
  if (mmd.totlvl != 0) {
    return false;
  }
  BaseDeltaRemapPlan plan;
  bool reindex = false;
  if (!prepare_base_topology_remap(mmd, mesh, plan, reindex)) {
    return false;
  }
  /* A canonical existing attribute does not require a writable span. */
  if (reindex) {
    const auto reader = mesh.attributes().lookup<int>(vertex_id_attribute, AttrDomain::Point);
    if (reader) {
      const VArraySpan<int> values(reader.varray);
      bool canonical = values.size() == mesh.verts_num;
      for (const int v : values.index_range()) {
        canonical &= values[v] == v + 1;
      }
      reindex = !canonical;
    }
  }
  const bool existed = mesh.attributes().contains(vertex_id_attribute);
  SpanAttributeWriter<int> ids;
  if (reindex) {
    ids = mesh.attributes_for_write().lookup_or_add_for_write_span<int>(
        vertex_id_attribute, AttrDomain::Point);
    if (!ids || ids.domain != AttrDomain::Point || ids.span.size() != mesh.verts_num) {
      if (ids) {
        ids.finish();
      }
      if (!existed) {
        mesh.attributes_for_write().remove(vertex_id_attribute);
      }
      return false;
    }
  }
  /* The binding validator needs the remapped cage counts. No evaluator or
   * depsgraph work occurs inside the callback, only corner-domain attributes.
   * Point attributes are separate storage and the original values are intact
   * until after the callback succeeds. */
  plan.exchange();
  if (!prepare_binding()) {
    plan.exchange();
    if (ids) {
      ids.finish();
    }
    if (reindex && !existed) {
      mesh.attributes_for_write().remove(vertex_id_attribute);
    }
    return false;
  }
  if (ids) {
    for (const int v : ids.span.index_range()) {
      ids.span[v] = v + 1;
    }
    ids.finish();
  }
  /* The old cage buffers are released by plan destruction. */
  return true;
}

bool base_deltas_ensure(MultiresSculptLayer &layer, const int verts_num)
{
  if (verts_num < 0 || (layer.base_verts_num != 0 && layer.base_verts_num != verts_num)) {
    return false;
  }
  if (!layer.base_deltas && verts_num > 0) {
    layer.base_deltas = MEM_new_array_zeroed<float[3]>(verts_num, "sculpt layer cage deltas");
  }
  layer.base_verts_num = verts_num;
  return true;
}

bool base_deltas_apply(const MultiresModifierData &mmd, const MutableSpan<float3> positions)
{
  std::vector<base_math::LayerView> layers;
  layers.reserve(mmd.sculpt_layers.count());
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if ((!layer.base_deltas && layer.base_verts_num == 0) || !is_effective(layer)) {
      continue;
    }
    layers.push_back({layer.base_deltas, layer.base_verts_num, layer.strength, true});
  }
  if (layers.empty()) {
    return true;
  }
  return base_math::compose(reinterpret_cast<const float (*)[3]>(positions.data()),
                            int(positions.size()),
                            layers,
                            reinterpret_cast<float (*)[3]>(positions.data()));
}

bool base_deltas_record(MultiresSculptLayer &layer,
                        const Span<int> vertices,
                        const Span<float3> translations)
{
  if (!(layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) || vertices.size() != translations.size()) {
    return false;
  }
  return base_math::record(layer.base_deltas, layer.base_verts_num, layer.strength,
                            vertices.data(),
                            reinterpret_cast<const float (*)[3]>(translations.data()),
                            int(vertices.size()));
}

bool base_deltas_remap(MultiresModifierData &mmd,
                       const int old_verts_num,
                       const Span<int> new_to_old)
{
  BaseDeltaRemapPlan plan;
  if (!plan.prepare(mmd, old_verts_num, new_to_old)) {
    return false;
  }
  plan.publish();
  return true;
}

static ShrinkwrapModifierData shrinkwrap_settings(const MultiresModifierData &mmd)
{
  ShrinkwrapModifierData smd{};
  smd.target = mmd.sculpt_shrinkwrap_target;
  smd.auxTarget = mmd.sculpt_shrinkwrap_aux_target;
  smd.keepDist = mmd.sculpt_shrinkwrap_offset;
  smd.shrinkType = mmd.sculpt_shrinkwrap_method;
  smd.shrinkMode = mmd.sculpt_shrinkwrap_mode;
  smd.shrinkOpts = mmd.sculpt_shrinkwrap_options;
  smd.projAxis = mmd.sculpt_shrinkwrap_axis;
  smd.projLimit = mmd.sculpt_shrinkwrap_project_limit;
  smd.subsurfLevels = mmd.sculpt_shrinkwrap_subsurf_levels;
  return smd;
}

static bool shrinkwrap_enabled(const MultiresModifierData &mmd)
{
  return mmd.sculpt_shrinkwrap_enabled && mmd.sculpt_shrinkwrap_target &&
         mmd.sculpt_shrinkwrap_strength > 0.0f;
}

bool shrinkwrap_mesh_masks(bke::subdiv::Subdiv &subdiv,
                                                 const bke::subdiv::ToMeshSettings &settings,
                                                 const Mesh &base_mesh,
                                                 const int verts_num,
                                                 Array<float> &r_masks)
{
  r_masks = {};
  if (!CustomData_has_layer(&base_mesh.corner_data, CD_GRID_PAINT_MASK)) {
    return true;
  }
  if (verts_num <= 0) {
    return false;
  }
  SubdivCCGMaskEvaluator evaluator{};
  if (!BKE_subdiv_ccg_mask_init_from_paint(&evaluator, &base_mesh)) {
    return false;
  }
  BLI_SCOPED_DEFER([&]() { evaluator.free(&evaluator); });
  Array<float> masks(verts_num, 0.0f);
  struct UserData {
    SubdivCCGMaskEvaluator *evaluator;
    MutableSpan<float> masks;
  } data{&evaluator, masks};
  bke::subdiv::ForeachContext context{};
  context.user_data = &data;
  context.vert_corner = context.vert_edge = [](
      const bke::subdiv::ForeachContext *ctx, void *, const int ptex, const float u,
      const float v, int, int, int, const int vert) {
    auto &data = *static_cast<UserData *>(ctx->user_data);
    data.masks[vert] = data.evaluator->eval_mask(data.evaluator, ptex, u, v);
  };
  context.vert_inner = [](
      const bke::subdiv::ForeachContext *ctx, void *, const int ptex, const float u,
      const float v, int, int, const int vert) {
    auto &data = *static_cast<UserData *>(ctx->user_data);
    data.masks[vert] = data.evaluator->eval_mask(data.evaluator, ptex, u, v);
  };
  if (!bke::subdiv::foreach_subdiv_geometry(&subdiv, &context, &settings, &base_mesh)) {
    return false;
  }
  for (const float mask : masks) {
    if (!std::isfinite(mask)) {
      return false;
    }
  }
  r_masks = std::move(masks);
  return true;
}

bool shrinkwrap_mesh(Depsgraph *depsgraph,
                     Object &object,
                     const MultiresModifierData &mmd,
                     Mesh &mesh,
                     const bool respect_mask,
                     const Span<float> sampled_masks)
{
  if (!depsgraph || !shrinkwrap_enabled(mmd) ||
      (!sampled_masks.is_empty() && sampled_masks.size() != mesh.verts_num)) {
    return false;
  }
  ShrinkwrapModifierData smd = shrinkwrap_settings(mmd);
  const int group = BKE_object_defgroup_name_index(&object, mmd.sculpt_shrinkwrap_vgroup);
  const Span<MDeformVert> dverts = mesh.deform_verts();
  const bool invert = smd.shrinkOpts & MOD_SHRINKWRAP_INVERT_VGROUP;
  const VArray<float> masks = sampled_masks.is_empty() ?
      mesh.attributes().lookup_or_default<float>(".sculpt_mask", AttrDomain::Point, 0.0f).varray :
      VArray<float>::from_span(sampled_masks);
  Array<float> weights(mesh.verts_num);
  for (const int i : weights.index_range()) {
    weights[i] = BKE_defvert_array_find_weight_safe(
        dverts.is_empty() ? nullptr : dverts.data(), i, group, invert) *
        std::clamp(mmd.sculpt_shrinkwrap_strength * (1.0f - (respect_mask ? masks[i] : 0.0f)), 0.0f, 1.0f);
  }
  const bool normal_projection = smd.shrinkType == MOD_SHRINKWRAP_PROJECT && smd.projAxis == 0;
  const Span<float3> normals = normal_projection ? mesh.vert_normals() : Span<float3>();
  Array<float3> subdivided;
  if (normal_projection && smd.subsurfLevels > 0) {
    subdivided = shrinkwrap_subdivided_positions(mesh, smd.subsurfLevels);
  }
  const Span<float3> reference = subdivided.is_empty() ? mesh.vert_positions() : subdivided.as_span();
  const ModifierEvalContext ctx{depsgraph, &object, ModifierApplyFlag(0)};
  const bool changed = shrinkwrap_samples_deform(
      ctx, smd, mesh.vert_positions_for_write(), normals, reference, weights);
  if (changed) {
    mesh.tag_positions_changed();
  }
  return changed;
}

/* Match subdivision's vertex-group interpolation, including the original quad parameterization.
 * Inverting after interpolation matches the standard modifier on a subdivided mesh. */
static Array<float> shrinkwrap_grid_interpolate(const Mesh &mesh,
                                              const SubdivCCG &ccg,
                                              const Span<float> coarse_values)
{
  const auto weight = [&](const int vert) { return coarse_values[vert]; };
  const OffsetIndices faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();
  Array<float> weights(ccg.positions.size());
  const int side = ccg.grid_size;
  const float inv = 1.0f / float(side - 1);
  threading::parallel_for(faces.index_range(), 128, [&](const IndexRange range) {
    for (const int face : range) {
      const IndexRange corners = faces[face];
      float center = 0.0f;
      for (const int corner : corners) {
        center += weight(corner_verts[corner]);
      }
      center /= float(corners.size());
      for (const int corner : corners) {
        const int local = corner - corners.start();
        const float current = weight(corner_verts[corner]);
        const float next = weight(corner_verts[corners.start() + (local + 1) % corners.size()]);
        const float prev = weight(corner_verts[corners.start() +
                                                      (local + corners.size() - 1) % corners.size()]);
        for (int y = 0; y < side; y++) {
          for (int x = 0; x < side; x++) {
            float u, v;
            float w;
            if (corners.size() == 4) {
              subdiv::rotate_grid_to_quad(local, float(x) * inv, float(y) * inv, &u, &v);
              w = weight(corner_verts[corners[0]]) * (1-u) * (1-v) +
                  weight(corner_verts[corners[1]]) * u * (1-v) +
                  weight(corner_verts[corners[2]]) * u * v +
                  weight(corner_verts[corners[3]]) * (1-u) * v;
            }
            else {
              subdiv::grid_uv_to_ptex_face_uv(float(x) * inv, float(y) * inv, &u, &v);
              w = current * (1-u) * (1-v) + (current+next) * 0.5f * u * (1-v) +
                  center * u * v + (current+prev) * 0.5f * (1-u) * v;
            }
            const int i = corner * side * side + y * side + x;
            weights[i] = w;
          }
        }
      }
    }
  });
  return weights;
}

static Array<float> shrinkwrap_grid_weights(const Object &object,
                                           const MultiresModifierData &mmd,
                                           const Mesh &mesh,
                                           const SubdivCCG &ccg,
                                           const bool respect_mask)
{
  const int group = BKE_object_defgroup_name_index(&object, mmd.sculpt_shrinkwrap_vgroup);
  const Span<MDeformVert> dverts = mesh.deform_verts();
  const bool invert = mmd.sculpt_shrinkwrap_options & MOD_SHRINKWRAP_INVERT_VGROUP;
  Array<float> coarse(mesh.verts_num);
  for (const int i : coarse.index_range()) {
    coarse[i] = BKE_defvert_array_find_weight_safe(
        dverts.is_empty() ? nullptr : dverts.data(), i, group, invert);
  }
  Array<float> weights = shrinkwrap_grid_interpolate(mesh, ccg, coarse);
  threading::parallel_for(weights.index_range(), 4096, [&](const IndexRange range) {
    for (const int i : range) {
      const float mask = respect_mask && !ccg.masks.is_empty() ? ccg.masks[i] : 0.0f;
      weights[i] *= std::clamp(mmd.sculpt_shrinkwrap_strength * (1.0f-mask), 0.0f, 1.0f);
    }
  });
  return weights;
}

/* Only normal Project with Subdivision Levels needs source topology. Weld logical grid seams
 * (never by coordinate proximity), then use the normal modifier's subdivision helper. Other
 * modes operate on sample spans and do not allocate a high-resolution mesh. */
static Array<float3> shrinkwrap_grid_projection_positions(const SubdivCCG &ccg,
                                                          const Mesh &base_mesh,
                                                          const int level)
{
  const int side = ccg.grid_size;
  const int area = side * side;
  Array<int> map(ccg.positions.size());
  for (const int i : map.index_range()) {
    map[i] = i;
  }
  SubdivCCGNeighbors neighbors;
  for (int grid = 0; grid < ccg.grids_num; grid++) {
    for (int y = 0; y < side; y++) {
      for (int x = 0; x < side; x++) {
        if (x != 0 && x != side-1 && y != 0 && y != side-1) {
          continue;
        }
        const int i = grid * area + y * side + x;
        BKE_subdiv_ccg_neighbor_coords_get(ccg, {grid, short(x), short(y)}, true, neighbors);
        for (const SubdivCCGCoord &coord : neighbors.duplicates()) {
          map[i] = std::min(map[i], coord.grid_index * area + coord.y * side + coord.x);
        }
      }
    }
  }
  Array<int> compact(map.size(), -1);
  int verts_num = 0;
  for (const int i : map.index_range()) {
    if (map[i] == i) {
      compact[i] = verts_num++;
    }
  }
  const int faces_num = ccg.grids_num * (side-1) * (side-1);
  Mesh *mesh = BKE_mesh_new_nomain(verts_num, 0, faces_num, faces_num * 4);
  if (!mesh) {
    return {};
  }
  BLI_SCOPED_DEFER([&]() { BKE_id_free(nullptr, mesh); });
  Array<int> original_indices(verts_num);
  MutableSpan<float3> positions = mesh->vert_positions_for_write();
  for (const int i : map.index_range()) {
    if (map[i] == i) {
      original_indices[compact[i]] = i;
      positions[compact[i]] = ccg.positions[i];
    }
    map[i] = compact[map[i]];
  }
  MutableSpan<int> offsets = mesh->face_offsets_for_write();
  MutableSpan<int> corners = mesh->corner_verts_for_write();
  int face = 0;
  for (int grid = 0; grid < ccg.grids_num; grid++) {
    for (int y = 0; y < side-1; y++) {
      for (int x = 0; x < side-1; x++, face++) {
        const int i = grid * area + y * side + x;
        offsets[face] = face * 4;
        corners[face*4+0] = map[i];
        corners[face*4+1] = map[i+side];
        corners[face*4+2] = map[i+side+1];
        corners[face*4+3] = map[i+1];
      }
    }
  }
  offsets.last() = corners.size();
  mesh_calc_edges(*mesh, false, false);
  const AttributeAccessor base_attrs = base_mesh.attributes();
  if (const AttributeReader<float> coarse = base_attrs.lookup<float>("crease_vert", AttrDomain::Point)) {
    Array<float> coarse_values(base_mesh.verts_num);
    coarse.varray.materialize(coarse_values);
    const Array<float> values = shrinkwrap_grid_interpolate(base_mesh, ccg, coarse_values);
    SpanAttributeWriter<float> crease = mesh->attributes_for_write().lookup_or_add_for_write_span<float>(
        "crease_vert", AttrDomain::Point);
    for (const int i : original_indices.index_range()) {
      crease.span[i] = values[original_indices[i]];
    }
    crease.finish();
  }
  if (const AttributeReader<float> coarse = base_attrs.lookup<float>("crease_edge", AttrDomain::Edge)) {
    Map<OrderedEdge, float> coarse_edges;
    for (const int edge : base_mesh.edges().index_range()) {
      const int2 verts = base_mesh.edges()[edge];
      coarse_edges.add(OrderedEdge(verts[0], verts[1]), coarse.varray[edge]);
    }
    const auto adjacency = [&](const int vert, int &v1, int &v2) {
      const int i = original_indices[vert];
      const SubdivCCGCoord coord{i / area, short(i % side), short((i % area) / side)};
      return BKE_subdiv_ccg_coarse_mesh_adjacency_info_get(
          ccg, coord, base_mesh.corner_verts(), base_mesh.faces(), v1, v2);
    };
    SpanAttributeWriter<float> crease = mesh->attributes_for_write().lookup_or_add_for_write_span<float>(
        "crease_edge", AttrDomain::Edge);
    for (const int edge : mesh->edges().index_range()) {
      const int2 verts = mesh->edges()[edge];
      int a1=-1, a2=-1, b1=-1, b2=-1;
      const SubdivCCGAdjacencyType a = adjacency(verts[0], a1, a2);
      const SubdivCCGAdjacencyType b = adjacency(verts[1], b1, b2);
      float value = 0.0f;
      if (a == SubdivCCGAdjacencyType::Edge && b == SubdivCCGAdjacencyType::Edge &&
          OrderedEdge(a1,a2) == OrderedEdge(b1,b2)) {
        value = coarse_edges.lookup_default(OrderedEdge(a1,a2), 0.0f);
      }
      else if (a == SubdivCCGAdjacencyType::Vertex && b == SubdivCCGAdjacencyType::Edge &&
               ELEM(a1,b1,b2)) {
        value = coarse_edges.lookup_default(OrderedEdge(b1,b2), 0.0f);
      }
      else if (b == SubdivCCGAdjacencyType::Vertex && a == SubdivCCGAdjacencyType::Edge &&
               ELEM(b1,a1,a2)) {
        value = coarse_edges.lookup_default(OrderedEdge(a1,a2), 0.0f);
      }
      crease.span[edge] = value;
    }
    crease.finish();
  }
  const Array<float3> smooth = shrinkwrap_subdivided_positions(*mesh, level);
  Array<float3> result(map.size());
  for (const int i : map.index_range()) {
    result[i] = smooth[map[i]];
  }
  return result;
}

/* The normal modifier projects along angle-weighted mesh vertex normals. Sculpt CCG
 * normals use a different averaging rule, so compute the native mesh rule directly on
 * grids and sum contributions at logical seams. No high-resolution topology is allocated. */
static Array<float3> shrinkwrap_grid_mesh_normals(SubdivCCG &ccg)
{
  BKE_subdiv_ccg_xperf_normal_producer_observe(ccg, "SHRINKWRAP_ANGLE_WEIGHTED",
                                            ccg.faces.size());
  const int side = ccg.grid_size;
  const int area = side * side;
  Array<float3> sums(ccg.positions.size(), float3(0.0f));
  threading::parallel_for(IndexRange(ccg.grids_num), 16, [&](const IndexRange range) {
    for (const int grid : range) {
      for (int y = 0; y < side-1; y++) {
        for (int x = 0; x < side-1; x++) {
          const int i = grid * area + y * side + x;
          const int indices[4] = {i, i+side, i+side+1, i+1};
          float3 face_normal(0.0f);
          for (int corner = 0; corner < 4; corner++) {
            add_newell_cross_v3_v3v3(face_normal,
                ccg.positions[indices[(corner+3)%4]], ccg.positions[indices[corner]]);
          }
          if (normalize_v3(face_normal) == 0.0f) {
            face_normal.z = 1.0f;
          }
          for (int corner = 0; corner < 4; corner++) {
            const int vert = indices[corner];
            const float3 prev = math::normalize(ccg.positions[indices[(corner+3)%4]] -
                                                ccg.positions[vert]);
            const float3 next = math::normalize(ccg.positions[indices[(corner+1)%4]] -
                                                ccg.positions[vert]);
            sums[vert] += face_normal * math::safe_acos_approx(math::dot(prev, next));
          }
        }
      }
    }
  });
  /* Keep the native CCG normals intact until the projection succeeds.
   * In particular, a missing/invalid target must not change draw normals. */
  Array<float3> normals(ccg.positions.size());
  threading::parallel_for(IndexRange(ccg.grids_num), 16, [&](const IndexRange range) {
    SubdivCCGNeighbors neighbors;
    for (const int grid : range) {
      for (int y = 0; y < side; y++) {
        for (int x = 0; x < side; x++) {
          const int i = grid * area + y * side + x;
          float3 normal = sums[i];
          if (x == 0 || x == side-1 || y == 0 || y == side-1) {
            BKE_subdiv_ccg_neighbor_coords_get(ccg, {grid, short(x), short(y)}, true, neighbors);
            for (const SubdivCCGCoord &coord : neighbors.duplicates()) {
              normal += sums[coord.grid_index * area + coord.y * side + coord.x];
            }
          }
          normals[i] = math::normalize(normal);
        }
      }
    }
  });
  return normals;
}

bool shrinkwrap_ccg(Depsgraph *depsgraph,
                    Object &object,
                    const MultiresModifierData &mmd,
                    const Mesh &base_mesh,
                    SubdivCCG &ccg,
                    const bool respect_mask)
{
  if (!depsgraph || !shrinkwrap_enabled(mmd) ||
      !std::isfinite(mmd.sculpt_shrinkwrap_strength) ||
      ccg.grid_size < 2 || ccg.grid_size > 4097 || ccg.grids_num <= 0 ||
      ccg.grids_num != base_mesh.corners_num ||
      ccg.grid_area != ccg.grid_size * ccg.grid_size ||
      ccg.positions.size() != int64_t(ccg.grids_num) * ccg.grid_area ||
      ccg.positions.size() > INT_MAX ||
      (respect_mask && !ccg.masks.is_empty() && ccg.masks.size() != ccg.positions.size())) {
    return false;
  }
  ShrinkwrapModifierData smd = shrinkwrap_settings(mmd);
  const bool normal_projection = smd.shrinkType == MOD_SHRINKWRAP_PROJECT && smd.projAxis == 0;
  if (normal_projection && smd.subsurfLevels > 0 &&
      int64_t(ccg.grids_num) * (ccg.grid_size - 1) * (ccg.grid_size - 1) > INT_MAX / 4) {
    /* Temporary welded mesh uses signed int face/corner indices. */
    return false;
  }
  const Array<float> weights = shrinkwrap_grid_weights(object, mmd, base_mesh, ccg, respect_mask);
  Array<float3> normals;
  if (normal_projection) {
    normals = shrinkwrap_grid_mesh_normals(ccg);
  }
  Array<float3> subdivided;
  if (normal_projection && smd.subsurfLevels > 0) {
    subdivided = shrinkwrap_grid_projection_positions(ccg, base_mesh, smd.subsurfLevels);
    if (subdivided.size() != ccg.positions.size()) {
      return false;
    }
  }
  const Span<float3> reference = subdivided.is_empty() ? ccg.positions.as_span() : subdivided.as_span();
  const ModifierEvalContext ctx{depsgraph, &object, ModifierApplyFlag(0)};
  BKE_subdiv_ccg_xperf_normal_producer_observe(ccg, "SHRINKWRAP_DEFORM",
                                            ccg.faces.size());
  const Span<float3> projection_normals = normal_projection ? normals.as_span() :
                                                               ccg.normals.as_span();
  return shrinkwrap_samples_deform(ctx, smd, ccg.positions, projection_normals, reference, weights);
}

void polypaint_clear(MultiresModifierData &mmd)
{
  if (mmd.sculpt_color_grids) {
    for (int i = 0; i < mmd.sculpt_color_grids_num; i++) {
      MEM_SAFE_DELETE(mmd.sculpt_color_grids[i].colors);
    }
    MEM_delete(mmd.sculpt_color_grids);
  }
  mmd.sculpt_color_grids = nullptr;
  mmd.sculpt_color_grids_num = 0;
  mmd.sculpt_color_level = 0;
}

/* POLYPAINT_MULTI_ATTRIBUTE_V1: one active owner, inactive named owners.
 * Read views are borrowed and never alter the source or free its allocations. */
static bool polypaint_attribute_name_valid(const char *name)
{
  return name && name[0] && std::strlen(name) < sizeof(MultiresColorAttribute::name);
}

static MultiresColorAttribute *polypaint_attribute_find(MultiresModifierData &mmd,
                                                       const char *name)
{
  for (MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
    if (STREQ(attribute.name, name)) {
      return &attribute;
    }
  }
  return nullptr;
}

bool polypaint_attribute_view(const MultiresModifierData &mmd,
                             const char *name, MultiresModifierData &r_view)
{
  if (!polypaint_attribute_name_valid(name)) {
    return false;
  }
  /* A legacy file has no name yet. Its only master belongs to the current
   * mesh color attribute; callers must only use this fallback for that name. */
  if (STREQ(mmd.sculpt_color_attribute, name) ||
      (!mmd.sculpt_color_attribute[0] && mmd.sculpt_color_attributes.is_empty())) {
    r_view.sculpt_color_grids = mmd.sculpt_color_grids;
    r_view.sculpt_color_grids_num = mmd.sculpt_color_grids_num;
    r_view.sculpt_color_level = mmd.sculpt_color_level;
    return true;
  }
  for (const MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
    if (STREQ(attribute.name, name)) {
      r_view.sculpt_color_grids = attribute.grids;
      r_view.sculpt_color_grids_num = attribute.grids_num;
      r_view.sculpt_color_level = attribute.level;
      return true;
    }
  }
  return false;
}

bool polypaint_attribute_activate(MultiresModifierData &mmd, const char *name)
{
  if (!polypaint_attribute_name_valid(name)) {
    return false;
  }
  if (!mmd.sculpt_color_attribute[0]) {
    if (!mmd.sculpt_color_grids) {
      if (MultiresColorAttribute *target = polypaint_attribute_find(mmd, name)) {
        mmd.sculpt_color_grids = target->grids;
        mmd.sculpt_color_grids_num = target->grids_num;
        mmd.sculpt_color_level = target->level;
        BLI_remlink(&mmd.sculpt_color_attributes, target);
        MEM_delete(target);
      }
    }
    /* Migration only: the caller supplies the original mesh's current name
     * before selecting a different attribute. No old colors are reallocated. */
    BLI_strncpy(mmd.sculpt_color_attribute, name, sizeof(mmd.sculpt_color_attribute));
    return true;
  }
  if (STREQ(mmd.sculpt_color_attribute, name)) {
    return true;
  }
  MultiresColorAttribute *target = polypaint_attribute_find(mmd, name);
  /* Validate both directories before publishing the ownership exchange. */
  if ((mmd.sculpt_color_grids && (mmd.sculpt_color_level < 1 ||
                                 mmd.sculpt_color_level > 13 || mmd.sculpt_color_grids_num < 0)) ||
      (target && target->grids && (target->level < 1 || target->level > 13 ||
                                 target->grids_num < 0))) {
    return false;
  }
  auto *old = MEM_new<MultiresColorAttribute>("inactive Polypaint attribute");
  BLI_strncpy(old->name, mmd.sculpt_color_attribute, sizeof(old->name));
  old->grids = mmd.sculpt_color_grids;
  old->grids_num = mmd.sculpt_color_grids_num;
  old->level = mmd.sculpt_color_level;
  mmd.sculpt_color_grids = target ? target->grids : nullptr;
  mmd.sculpt_color_grids_num = target ? target->grids_num : 0;
  mmd.sculpt_color_level = target ? target->level : 0;
  BLI_strncpy(mmd.sculpt_color_attribute, name, sizeof(mmd.sculpt_color_attribute));
  if (target) {
    BLI_remlink(&mmd.sculpt_color_attributes, target);
    MEM_delete(target); /* Payload ownership has moved to the active slot. */
  }
  BLI_addtail(&mmd.sculpt_color_attributes, old);
  return true;
}

void polypaint_attribute_remove(MultiresModifierData &mmd, const char *name)
{
  if (!polypaint_attribute_name_valid(name)) {
    return;
  }
  if (STREQ(mmd.sculpt_color_attribute, name)) {
    polypaint_clear(mmd);
    mmd.sculpt_color_attribute[0] = '\0';
    return;
  }
  if (MultiresColorAttribute *attribute = polypaint_attribute_find(mmd, name)) {
    MultiresModifierData owned{};
    owned.sculpt_color_grids = attribute->grids;
    owned.sculpt_color_grids_num = attribute->grids_num;
    owned.sculpt_color_level = attribute->level;
    polypaint_clear(owned);
    BLI_remlink(&mmd.sculpt_color_attributes, attribute);
    MEM_delete(attribute);
  }
}

bool polypaint_attribute_rename(MultiresModifierData &mmd, const char *old_name,
                               const char *new_name)
{
  if (!polypaint_attribute_name_valid(old_name) || !polypaint_attribute_name_valid(new_name)) {
    return false;
  }
  if (STREQ(old_name, new_name)) {
    return true;
  }
  if (STREQ(mmd.sculpt_color_attribute, new_name) || polypaint_attribute_find(mmd, new_name)) {
    return false;
  }
  if (STREQ(mmd.sculpt_color_attribute, old_name)) {
    BLI_strncpy(mmd.sculpt_color_attribute, new_name, sizeof(mmd.sculpt_color_attribute));
  }
  else if (MultiresColorAttribute *attribute = polypaint_attribute_find(mmd, old_name)) {
    BLI_strncpy(attribute->name, new_name, sizeof(attribute->name));
  }
  return true;
}

void polypaint_attributes_clear(MultiresModifierData &mmd)
{
  while (!mmd.sculpt_color_attributes.is_empty()) {
    auto *attribute = static_cast<MultiresColorAttribute *>(mmd.sculpt_color_attributes.first);
    /* Do not use remove(name) here: malformed duplicate names must also free
     * the exact list entry, never the active allocation. */
    MultiresModifierData owned{};
    owned.sculpt_color_grids = attribute->grids;
    owned.sculpt_color_grids_num = attribute->grids_num;
    owned.sculpt_color_level = attribute->level;
    polypaint_clear(owned);
    BLI_remlink(&mmd.sculpt_color_attributes, attribute);
    MEM_delete(attribute);
  }
  polypaint_clear(mmd);
  mmd.sculpt_color_attribute[0] = '\0';
}

bool polypaint_ensure(MultiresModifierData &mmd, const int level, const int grids_num)
{
  if (level < 1 || level > 13 || grids_num < 0) {
    return false;
  }
  if (mmd.sculpt_color_grids) {
    /* A Sculpt Level change must NOT resample/destroy the high-res master.
     * Topology changes are handled by explicit remapping, never by clear(). */
    return mmd.sculpt_color_grids_num == grids_num &&
           mmd.sculpt_color_level >= 1 && mmd.sculpt_color_level <= 13;
  }
  if (grids_num > 0) {
    mmd.sculpt_color_grids = MEM_new_array_zeroed<MultiresColorGrid>(
        grids_num, "multires polypaint grids");
  }
  mmd.sculpt_color_grids_num = grids_num;
  mmd.sculpt_color_level = level;
  return true;
}

bool polypaint_lazy_master_enabled()
{
  const char *value = BLI_getenv("BLENDER_SCULPT_POLYPAINT_LAZY_MASTER");
  return value && value[0] == '1' && value[1] == '\0';
}

bool polypaint_stage_master(const MultiresModifierData &source,
                           const int level,
                           const int corners_num,
                           MultiresModifierData &destination)
{
  if (level < 1 || level > 13 || corners_num <= 0 ||
      destination.sculpt_color_grids || destination.sculpt_color_grids_num != 0 ||
      destination.sculpt_color_level != 0)
  {
    return false;
  }
  const int old_level = source.sculpt_color_level;
  if (source.sculpt_color_grids) {
    if (old_level < 1 || old_level > 13 || level <= old_level ||
        source.sculpt_color_grids_num != corners_num ||
        MEM_allocN_len(source.sculpt_color_grids) < size_t(corners_num)*sizeof(MultiresColorGrid))
    {
      return false;
    }
    const int old_side = subdiv::grid_size_from_level(old_level);
    for (int corner = 0; corner < corners_num; corner++) {
      const MultiresColorGrid &grid = source.sculpt_color_grids[corner];
      if (!grid.colors) {
        continue;
      }
      if (grid.level != old_level || grid.totcolor != old_side * old_side ||
          MEM_allocN_len(grid.colors) < size_t(old_side)*old_side*sizeof(float[4])) {
        return false;
      }
      for (int sample = 0; sample < grid.totcolor; sample++) {
        for (int channel = 0; channel < 4; channel++) {
          if (!std::isfinite(grid.colors[sample][channel])) {
            return false;
          }
        }
      }
    }
  }
  else if (old_level != 0 || source.sculpt_color_grids_num != 0) {
    return false;
  }

  /* Own all staged buffers until the editor's Undo boundary succeeds. Neither
   * the live master nor earlier Color Undo snapshots are resized in place. */
  if (!polypaint_ensure(destination, level, corners_num)) {
    return false;
  }
  const int new_side = subdiv::grid_size_from_level(level);
  const int old_side = source.sculpt_color_grids ? subdiv::grid_size_from_level(old_level) : 0;
  const int step = old_side ? (new_side - 1) / (old_side - 1) : 0;
  for (int corner = 0; corner < corners_num; corner++) {
    MultiresColorGrid &grid = destination.sculpt_color_grids[corner];
    grid.level = level;
    grid.totcolor = new_side * new_side;
    if (!source.sculpt_color_grids || !source.sculpt_color_grids[corner].colors) {
      continue;
    }
    const float (*old)[4] = source.sculpt_color_grids[corner].colors;
    grid.colors = MEM_new_array_uninitialized<float[4]>(grid.totcolor,
                                                       "staged polypaint master");
    for (int y = 0; y < new_side; y++) {
      const int y0 = y / step, y1 = std::min(y0 + 1, old_side - 1);
      const double fy = double(y % step) / step;
      for (int x = 0; x < new_side; x++) {
        const int x0 = x / step, x1 = std::min(x0 + 1, old_side - 1);
        if (x % step == 0 && y % step == 0) {
          memcpy(grid.colors[y * new_side + x], old[y0 * old_side + x0], sizeof(float[4]));
          continue;
        }
        const double fx = double(x % step) / step;
        for (int channel = 0; channel < 4; channel++) {
          const double a = double(old[y0 * old_side + x0][channel]) * (1.0 - fx) +
                           double(old[y0 * old_side + x1][channel]) * fx;
          const double b = double(old[y1 * old_side + x0][channel]) * (1.0 - fx) +
                           double(old[y1 * old_side + x1][channel]) * fx;
          grid.colors[y * new_side + x][channel] = float(a * (1.0 - fy) + b * fy);
        }
      }
    }
  }
  return true;
}

void polypaint_swap_master(MultiresModifierData &a, MultiresModifierData &b)
{
  std::swap(a.sculpt_color_grids, b.sculpt_color_grids);
  std::swap(a.sculpt_color_grids_num, b.sculpt_color_grids_num);
  std::swap(a.sculpt_color_level, b.sculpt_color_level);
}

float (*polypaint_grid_ensure_master(MultiresModifierData &mmd, const int corner))[4]
{
  if (!mmd.sculpt_color_grids || corner < 0 || corner >= mmd.sculpt_color_grids_num ||
      mmd.sculpt_color_level < 1 || mmd.sculpt_color_level > 13 ||
      MEM_allocN_len(mmd.sculpt_color_grids) <
          size_t(mmd.sculpt_color_grids_num)*sizeof(MultiresColorGrid))
  {
    return nullptr;
  }
  MultiresColorGrid &grid = mmd.sculpt_color_grids[corner];
  const int side = subdiv::grid_size_from_level(mmd.sculpt_color_level);
  const int area = side * side;
  if (grid.colors && (grid.level != mmd.sculpt_color_level || grid.totcolor != area ||
                      MEM_allocN_len(grid.colors)<size_t(area)*sizeof(float[4]))) {
    /* Fail closed: never return malformed storage to brush/undo writers. */
    return nullptr;
  }
  if (!grid.colors) {
    grid.colors = MEM_new_array_uninitialized<float[4]>(area, "multires polypaint color");
    for (int i = 0; i < area; i++) {
      grid.colors[i][0] = grid.colors[i][1] = grid.colors[i][2] = grid.colors[i][3] = 1.0f;
    }
    grid.totcolor = area;
    grid.level = mmd.sculpt_color_level;
  }
  return grid.colors;
}

float (*polypaint_grid_ensure(MultiresModifierData &mmd, const int corner))[4]
{
  /* Legacy writers index using the current CCG side. Never allow those writes
   * at a different (lower or higher) level than the stored color master. */
  return mmd.sculptlvl == mmd.sculpt_color_level ? polypaint_grid_ensure_master(mmd, corner) :
                                                  nullptr;
}

const float (*polypaint_grid(const MultiresModifierData &mmd, const int corner))[4]
{
  if (!mmd.sculpt_color_grids || corner < 0 || corner >= mmd.sculpt_color_grids_num ||
      mmd.sculpt_color_level < 1 || mmd.sculpt_color_level > 13)
  {
    return nullptr;
  }
  const MultiresColorGrid &grid = mmd.sculpt_color_grids[corner];
  const int side = subdiv::grid_size_from_level(mmd.sculpt_color_level);
  return grid.colors && grid.level == mmd.sculpt_color_level && grid.totcolor == side * side ?
             grid.colors :
             nullptr;
}

bool polypaint_sample_grid(const MultiresColorGrid &grid,
                           const float u,
                           const float v,
                           float r_rgba[4])
{
  if (r_rgba == nullptr) {
    return false;
  }
  r_rgba[0] = r_rgba[1] = r_rgba[2] = r_rgba[3] = 1.0f;
  if (!grid.colors || grid.level < 1 || grid.level > 13 || !std::isfinite(u) ||
      !std::isfinite(v))
  {
    return false;
  }
  const int side = subdiv::grid_size_from_level(grid.level);
  if (side < 2 || grid.totcolor != side * side) {
    return false;
  }
  const float x = std::clamp(u, 0.0f, 1.0f) * float(side - 1);
  const float y = std::clamp(v, 0.0f, 1.0f) * float(side - 1);
  const int x0 = int(x), y0 = int(y);
  const int x1 = std::min(x0 + 1, side - 1), y1 = std::min(y0 + 1, side - 1);
  const float tx = x - float(x0), ty = y - float(y0);
  for (int channel = 0; channel < 4; channel++) {
    const float a = grid.colors[y0 * side + x0][channel] * (1.0f - tx) +
                    grid.colors[y0 * side + x1][channel] * tx;
    const float b = grid.colors[y1 * side + x0][channel] * (1.0f - tx) +
                    grid.colors[y1 * side + x1][channel] * tx;
    r_rgba[channel] = a * (1.0f - ty) + b * ty;
  }
  return true;
}

bool polypaint_sample(const MultiresModifierData &mmd,
                      const int corner,
                      const float u,
                      const float v,
                      float r_rgba[4])
{
  if (r_rgba == nullptr) {
    return false;
  }
  r_rgba[0] = r_rgba[1] = r_rgba[2] = r_rgba[3] = 1.0f;
  if (!mmd.sculpt_color_grids || corner < 0 || corner >= mmd.sculpt_color_grids_num) {
    return false;
  }
  return polypaint_sample_grid(mmd.sculpt_color_grids[corner], u, v, r_rgba);
}

bool polypaint_grid_discard(MultiresModifierData &mmd, const int corner)
{
  if (!mmd.sculpt_color_grids || corner < 0 || corner >= mmd.sculpt_color_grids_num) {
    return false;
  }
  MultiresColorGrid &grid = mmd.sculpt_color_grids[corner];
  MEM_SAFE_DELETE(grid.colors);
  grid.totcolor = 0;
  grid.level = mmd.sculpt_color_level;
  return true;
}

static bool polypaint_resample_validate(const MultiresModifierData &mmd, const int grids_num)
{
  if (!mmd.sculpt_color_grids || grids_num <= 0 ||
      mmd.sculpt_color_grids_num != grids_num ||
      mmd.sculpt_color_level < 1 || mmd.sculpt_color_level > 13 ||
      MEM_allocN_len(mmd.sculpt_color_grids) < size_t(grids_num) * sizeof(MultiresColorGrid))
  {
    return false;
  }
  const int old_side = subdiv::grid_size_from_level(mmd.sculpt_color_level);
  /* Preflight all grids before changing any: invalid metadata would otherwise
   * read past the source and partially corrupt the persistent color master. */
  for (int corner = 0; corner < mmd.sculpt_color_grids_num; corner++) {
    const MultiresColorGrid &grid = mmd.sculpt_color_grids[corner];
    if (grid.colors && (grid.level != mmd.sculpt_color_level ||
                        grid.totcolor != old_side * old_side ||
                        MEM_allocN_len(grid.colors) < size_t(old_side) * old_side * sizeof(float[4])))
    {
      return false;
    }
  }
  return true;
}

/* Requires a validated master and valid target level at a synchronous
 * mutation boundary. No recoverable failure after the first write. */
static void polypaint_resample_prevalidated(MultiresModifierData &mmd, const int new_level)
{
  if (new_level == mmd.sculpt_color_level) {
    return;
  }
  const int old_side = subdiv::grid_size_from_level(mmd.sculpt_color_level);
  const int new_side = subdiv::grid_size_from_level(new_level);
  Array<multires_polypaint_cpu::ResampleCoordinate> coordinates(new_side);
  for (const int i:coordinates.index_range())
    coordinates[i]=multires_polypaint_cpu::resample_coordinate(i,old_side,new_side);
  for (int corner = 0; corner < mmd.sculpt_color_grids_num; corner++) {
    MultiresColorGrid &grid = mmd.sculpt_color_grids[corner];
    if (!grid.colors) {
      continue;
    }
    float (*colors)[4] = MEM_new_array_uninitialized<float[4]>(new_side * new_side,
                                                               "resampled polypaint");
    for (int y=0;y<new_side;++y) {
      for (int x=0;x<new_side;++x) {
        multires_polypaint_cpu::resample_pixel(
            grid.colors,old_side,coordinates[x],coordinates[y],colors[y*new_side+x]);
      }
    }
    MEM_delete(grid.colors);
    grid.colors = colors;
    grid.totcolor = new_side * new_side;
    grid.level = new_level;
  }
  mmd.sculpt_color_level = new_level;
}

bool polypaint_resample(MultiresModifierData &mmd, const int new_level)
{
  if (new_level < 1 || new_level > 13 ||
      !polypaint_resample_validate(mmd, mmd.sculpt_color_grids_num)) {
    return false;
  }
  polypaint_resample_prevalidated(mmd, new_level);
  return true;
}



/* POLYPAINT_V02A_CPU_FIRST: never synthesize white grids on a missing source.
 * This reads the original Mesh attribute at per-face-corner resolution.
 * Shared CCG edge values follow the same face-center/edge-midpoint convention
 * as the CPU-side subdivision attribute approximation. */
static bool polypaint_base_patch(const Mesh &base_mesh,
                                 const char *attribute_name,
                                 const int corner,
                                 float r_patch[4][4])
{
  if (!attribute_name || attribute_name[0] == '\0' || corner < 0 ||
      corner >= base_mesh.corners_num)
  {
    return false;
  }
  const VArray<ColorGeometry4f> colors = *base_mesh.attributes().lookup<ColorGeometry4f>(
      attribute_name, AttrDomain::Corner);
  if (!colors || colors.size() != base_mesh.corners_num) {
    return false;
  }
  const Span<int> corner_faces = base_mesh.corner_to_face_map();
  if (corner >= corner_faces.size()) {
    return false;
  }
  const int face_index = corner_faces[corner];
  const OffsetIndices<int> faces = base_mesh.faces();
  if (face_index < 0 || face_index >= faces.size()) {
    return false;
  }
  const IndexRange face = faces[face_index];
  const int count = face.size();
  if (count < 3 || corner < face.start() || corner >= face.one_after_last()) {
    return false;
  }
  const int offset = corner - face.start();
  const int next = face.start() + (offset + 1) % count;
  const int prev = face.start() + (offset + count - 1) % count;
  const ColorGeometry4f a = colors[corner];
  const ColorGeometry4f b = colors[next];
  const ColorGeometry4f d = colors[prev];
  const float values_a[4] = {a.r, a.g, a.b, a.a};
  const float values_b[4] = {b.r, b.g, b.b, b.a};
  const float values_d[4] = {d.r, d.g, d.b, d.a};
  for (int c = 0; c < 4; c++) {
    r_patch[0][c] = 0.0f;
    r_patch[1][c] = (values_a[c] + values_b[c]) * 0.5f;
    r_patch[2][c] = (values_a[c] + values_d[c]) * 0.5f;
    r_patch[3][c] = values_a[c];
  }
  for (const int face_corner : face) {
    const ColorGeometry4f value = colors[face_corner];
    r_patch[0][0] += value.r / float(count);
    r_patch[0][1] += value.g / float(count);
    r_patch[0][2] += value.b / float(count);
    r_patch[0][3] += value.a / float(count);
  }
  return true;
}

bool polypaint_sample_with_base(const MultiresModifierData &mmd,
                                const Mesh &base_mesh,
                                const char *attribute_name,
                                const int corner,
                                const float u,
                                const float v,
                                float r_rgba[4])
{
  if (!r_rgba || !std::isfinite(u) || !std::isfinite(v) ||
      corner < 0 || corner >= base_mesh.corners_num)
  {
    return false;
  }
  /* Existing true color values, including painted white, take precedence. */
  const bool active = !mmd.sculpt_color_attribute[0] ||
      (attribute_name && STREQ(mmd.sculpt_color_attribute, attribute_name));
  if (active) {
    /* The hot brush path reads the active slot directly: no directory search
     * or modifier-sized temporary for every painted sample. */
    if (polypaint_sample(mmd, corner, u, v, r_rgba)) {
      return true;
    }
  }
  else {
    MultiresModifierData view{};
    if (polypaint_attribute_view(mmd, attribute_name, view) &&
        polypaint_sample(view, corner, u, v, r_rgba)) {
      return true;
    }
  }
  float patch[4][4];
  if (!polypaint_base_patch(base_mesh, attribute_name, corner, patch)) {
    return false;
  }
  multires_polypaint_cpu::sample_patch(patch, u, v, r_rgba);
  return true;
}

bool polypaint_fill_grid_from_base(const Mesh &base_mesh,
                                   const char *attribute_name,
                                   const int corner,
                                   const int level,
                                   float (*r_colors)[4])
{
  if (!r_colors || level < 1 || level > 13) {
    return false;
  }
  float patch[4][4];
  if (!polypaint_base_patch(base_mesh, attribute_name, corner, patch)) {
    return false;
  }
  const int side = subdiv::grid_size_from_level(level);
  const float inv_side = 1.0f / float(side - 1);
  threading::parallel_for(IndexRange(side), 16, [&](const IndexRange rows) {
    for (const int y : rows) {
      const float v = float(y) * inv_side;
      float row_start[4], row_end[4];
      for (int c = 0; c < 4; c++) {
        row_start[c] = patch[0][c] * (1.0f - v) + patch[2][c] * v;
        row_end[c] = patch[1][c] * (1.0f - v) + patch[3][c] * v;
      }
      for (int x = 0; x < side; x++) {
        const float u = float(x) * inv_side;
        for (int c = 0; c < 4; c++) {
          r_colors[y * side + x][c] = row_start[c] * (1.0f - u) + row_end[c] * u;
        }
      }
    }
  });
  return true;
}

float (*polypaint_grid_ensure_from_base(MultiresModifierData &mmd,
                                        const Mesh &base_mesh,
                                        const char *attribute_name,
                                        const int corner))[4]
{
  if (mmd.sculpt_color_attribute[0] &&
      (!attribute_name || !STREQ(mmd.sculpt_color_attribute, attribute_name))) {
    return nullptr;
  }
  if (corner < 0 || corner >= base_mesh.corners_num || mmd.totlvl < 1 ||
      mmd.totlvl > 13)
  {
    return nullptr;
  }
  /* Preflight topology before any resample: no partial mutation on mismatched meshes. */
  if (mmd.sculpt_color_grids &&
      (mmd.sculpt_color_grids_num != base_mesh.corners_num ||
       mmd.sculpt_color_level<1 || mmd.sculpt_color_level>13 ||
       MEM_allocN_len(mmd.sculpt_color_grids)<
           size_t(base_mesh.corners_num)*sizeof(MultiresColorGrid))) {
    return nullptr;
  }
  if (polypaint_lazy_master_enabled() && !mmd.sculpt_color_grids) {
    /* A writer cannot establish an Undo boundary. Stroke entry owns creation. */
    return nullptr;
  }
  /* A color master older than the geometric maximum must be promoted before any
   * edit. Returning an existing lower-resolution grid here would silently cap
   * subsequent painting at its former level. */
  if (mmd.sculpt_color_grids && mmd.sculpt_color_level < mmd.totlvl) {
    if (polypaint_lazy_master_enabled()) {
      /* The main-thread stroke entry must prepare before parallel Undo capture.
       * Geometry may be finer; only the actual Paint level needs coverage. */
      if (mmd.sculpt_color_level < mmd.sculptlvl) {
        return nullptr;
      }
    }
    else if (!polypaint_resample(mmd, mmd.totlvl)) {
      return nullptr;
    }
  }
  /* Existing painted data is authoritative, including explicit white.
   * Never treat an invalid occupied page as missing and overwrite it. */
  if (mmd.sculpt_color_grids && mmd.sculpt_color_grids[corner].colors) {
    return polypaint_grid_ensure_master(mmd,corner);
  }
  /* Delete Higher may leave an independent color master above the geometric
   * maximum. Materialize a previously untouched corner at that stored stride,
   * then let the coarse writer apply its interpolated difference as usual. */
  const int master_level = mmd.sculpt_color_grids ? mmd.sculpt_color_level : mmd.totlvl;
  if (master_level < 1 || master_level > 13) {
    return nullptr;
  }
  float patch[4][4];
  if (!polypaint_base_patch(base_mesh, attribute_name, corner, patch)) {
    return nullptr;
  }
  if (!polypaint_ensure(mmd, master_level, base_mesh.corners_num) ||
      mmd.sculpt_color_level != master_level)
  {
    return nullptr;
  }
  if (!mmd.sculpt_color_grids ||
      MEM_allocN_len(mmd.sculpt_color_grids)<
          size_t(base_mesh.corners_num)*sizeof(MultiresColorGrid)) {
    return nullptr;
  }
  MultiresColorGrid &grid=mmd.sculpt_color_grids[corner];
  if (grid.colors) return polypaint_grid_ensure_master(mmd,corner);
  const int side=subdiv::grid_size_from_level(master_level), area=side*side;
  if (!multires_domain::color_descriptor_valid(master_level,grid.level,grid.totcolor,false))
    return nullptr;
  /* Unlike the white-initializing public accessor, this private allocation
   * is completely overwritten by the base patch before it becomes visible.
   * Keep the original arithmetic order; fill_grid_from_base uses a different
   * interpolation order and is not substituted here. */
  float (*master)[4]=MEM_new_array_uninitialized<float[4]>(area,"multires base color page");
  if (!master) return nullptr;
  if (!multires_polypaint_cpu::fill_patch_rows(patch,side,0,side,master)) {
    MEM_delete(master);
    return nullptr;
  }
  grid.level=master_level;
  grid.totcolor=area;
  grid.colors=master;
  return master;
}

bool polypaint_write_coarse_sample(MultiresModifierData &mmd,
                                   const Mesh &base_mesh,
                                   const char *attribute_name,
                                   const int corner,
                                   const int paint_level,
                                   const int x,
                                   const int y,
                                   const float rgba[4])
{
  if (!rgba || paint_level < 1 || paint_level > mmd.totlvl ||
      paint_level > 13 || x < 0 || y < 0)
  {
    return false;
  }
  const int paint_side = subdiv::grid_size_from_level(paint_level);
  if (x >= paint_side || y >= paint_side) {
    return false;
  }
  for (int c = 0; c < 4; c++) {
    if (!std::isfinite(rgba[c])) {
      return false;
    }
  }
  float (*master)[4] = polypaint_grid_ensure_from_base(mmd, base_mesh, attribute_name, corner);
  if (!master) {
    return false;
  }
  const int side = subdiv::grid_size_from_level(mmd.sculpt_color_level);
  const float u = float(x) / float(paint_side - 1);
  const float v = float(y) / float(paint_side - 1);
  float current[4];
  if (!multires_polypaint_cpu::sample_grid(master, side, u, v, current)) {
    return false;
  }
  float delta[4];
  for (int c = 0; c < 4; c++) {
    delta[c] = rgba[c] - current[c];
  }
  return multires_polypaint_cpu::add_coarse_delta(
      master, side, paint_side, x, y, delta);
}

/* MULTIRES_FACESETS_DRAW_V01: categorical IDs, independent of sculpt layers. */
bool faceset_high_resolution_enabled()
{
  const char *value = BLI_getenv("BLENDER_MULTIRES_FACESETS_DRAW_V01");
  return value && value[0] == '1' && value[1] == '\0';
}

bool faceset_master_valid(const MultiresModifierData &mmd, const int grids_num)
{
  if (!mmd.sculpt_face_set_grids || grids_num <= 0 ||
      mmd.sculpt_face_set_grids_num != grids_num || mmd.sculpt_face_set_level < 1 ||
      mmd.sculpt_face_set_level > 13 ||
      MEM_allocN_len(mmd.sculpt_face_set_grids) < size_t(grids_num) * sizeof(MultiresFaceSetGrid))
  {
    return false;
  }
  const int side = subdiv::grid_size_from_level(mmd.sculpt_face_set_level);
  for (int corner = 0; corner < grids_num; corner++) {
    const MultiresFaceSetGrid &grid = mmd.sculpt_face_set_grids[corner];
    if (grid.storage_version != 0 || grid.level != mmd.sculpt_face_set_level ||
        (grid.ids ? (grid.totid != side * side ||
                     MEM_allocN_len(grid.ids) < size_t(side) * side * sizeof(int)) :
                    grid.totid != 0))
    {
      return false;
    }
  }
  return true;
}

int faceset_next_available_id(const MultiresModifierData &mmd, const int base_next_id)
{
  if (base_next_id <= 0 ||
      !faceset_master_valid(mmd, mmd.sculpt_face_set_grids_num))
  {
    return 0;
  }
  int maximum = base_next_id - 1;
  for (int corner = 0; corner < mmd.sculpt_face_set_grids_num; corner++) {
    const MultiresFaceSetGrid &grid = mmd.sculpt_face_set_grids[corner];
    if (!grid.ids) {
      maximum = std::max(maximum, grid.uniform_id);
      continue;
    }
    for (int i = 0; i < grid.totid; i++) {
      maximum = std::max(maximum, grid.ids[i]);
    }
  }
  return maximum == INT_MAX ? 0 : maximum + 1;
}

/* Diagnostic bridge: exercise the exact live brush selection and quad writer
 * against temporary cell storage. Never publish it to the DNA point master.
 * Mixed point data cannot be losslessly imported and is deliberately refused.
 * Retained Hide/Mask and the full native undo lifecycle are not enabled here. */
static void faceset_quad_write_shadow(const MultiresModifierData &mmd,
                                       const int corner,
                                       const int paint_side,
                                       const Span<float> factors,
                                       const float threshold,
                                       const int id)
{
  const char *enabled = BLI_getenv("BLENDER_MULTIRES_FACESETS_QUAD_WRITE_SHADOW_V18");
  if (!enabled || std::strcmp(enabled, "1") != 0) { return; }
  namespace quad = blender::bke::facesets_quad_v18;
  const int master_side = subdiv::grid_size_from_level(mmd.sculpt_face_set_level);
  if (!quad::supported_side(master_side) || !quad::supported_side(paint_side) ||
      corner < 0 || corner >= mmd.sculpt_face_set_grids_num) { return; }
  /* A single-grid temporary model does not require persistent corner IDs.
   * Never seed or repair native identity from a diagnostic brush dab.
   * Refuse malformed present bindings; a wholly absent legacy binding gets
   * an explicitly local token, valid only within this synchronous comparison. */
  const bool bound = mmd.sculpt_corner_ids != nullptr;
  if ((bound && (mmd.sculpt_corner_ids_num != mmd.sculpt_face_set_grids_num ||
                 mmd.sculpt_corner_ids[corner] <= 0)) ||
      (!bound && mmd.sculpt_corner_ids_num != 0)) { return; }
  const int shadow_token = bound ? mmd.sculpt_corner_ids[corner] : corner + 1;
  const MultiresFaceSetGrid &grid = mmd.sculpt_face_set_grids[corner];
  quad::QuadGrid imported;
  if (quad::import_uniform_cells(master_side, grid.ids, grid.totid,
                                 grid.uniform_id, imported) != quad::LegacyImportResult::Converted) {
    return;
  }
  std::vector<quad::QuadFootprint> cells;
  for (int y = 0; y < paint_side - 1; ++y) {
    for (int x = 0; x < paint_side - 1; ++x) {
      if (quad::cell_selected(factors.data(), int(factors.size()), paint_side, x, y, threshold)) {
        cells.push_back({x, y, 1});
      }
    }
  }
  if (cells.empty()) { return; }
  const int count = (master_side - 1) * (master_side - 1);
  facesets_shared::Transaction shared;
  const auto shared_result = facesets_native_shadow::stage(
      imported, shadow_token, paint_side, cells, id,
      size_t(count)*sizeof(int), shared);
  imported.ids.assign(count, imported.uniform_id);
  std::vector<quad::QuadGrid> live{imported};
  std::vector<quad::GridDelta> staged{{0, imported}};
  const auto result = quad::write_live_batch(1, staged[0].replacement.ids.data(), count,
                                             master_side, paint_side, cells.data(),
                                             int(cells.size()), id);
  if (result != quad::QuadWriteResult::Changed) {
    if (shared_result == facesets_shared::Result::Staged) {
      std::fprintf(stderr, "[T12_QUAD_NATIVE_SHADOW] result=FAIL reason=oracle_no_change\n");
    }
    return;
  }
  bool shared_equal = shared_result == facesets_shared::Result::Staged &&
                      shared.deltas.size() == 1;
  if (shared_equal) {
    const auto &replacement = shared.deltas.front().replacement;
    for (int i = 0; i < count; ++i) {
      shared_equal &= facesets_shared::value_at(replacement,i) == staged[0].replacement.ids[i];
    }
  }
  std::fprintf(stderr, "[T12_QUAD_NATIVE_SHADOW] result=%s grid=%d cells=%d authority=0 protection=unproven binding=%s\n",
               shared_equal ? "PASS" : "FAIL", corner, count,
               bound ? "stored_unverified" : "local_only");
  std::vector<quad::SparseCellDelta> delta;
  const std::vector<int> binding{shadow_token};
  const bool captured = quad::stage_sparse_cell_undo(
      live, staged, size_t(count) * sizeof(quad::SparseCellDelta), delta);
  const auto after = staged[0].replacement.ids;
  bool passed = false;
  if (captured) {
    quad::exchange_edits(live, staged);
    passed = quad::exchange_sparse_cells_bound(live, delta, binding, binding) &&
             live[0].ids == imported.ids &&
             quad::exchange_sparse_cells_bound(live, delta, binding, binding) &&
             live[0].ids == after;
  }
  std::fprintf(stderr, "[FACESETS_QUAD_SHADOW_V18] grid=%d cells=%zu undo=%zu result=%s\n",
               corner, cells.size(), delta.size(), passed ? "PASS" : "FAIL");
}

bool faceset_paint_grid(MultiresModifierData &mmd,
                       const int corner,
                       const int paint_side,
                       const Span<float> factors,
                       const float threshold,
                       const int id)
{
  if (!mmd.sculpt_face_set_grids || corner < 0 ||
      corner >= mmd.sculpt_face_set_grids_num || mmd.sculpt_face_set_level < 1 ||
      mmd.sculpt_face_set_level > 13 ||
      MEM_allocN_len(mmd.sculpt_face_set_grids) <
          size_t(mmd.sculpt_face_set_grids_num)*sizeof(MultiresFaceSetGrid) || paint_side < 2 || id <= 0)
  {
    return false;
  }
  const int master_side = subdiv::grid_size_from_level(mmd.sculpt_face_set_level);
  if (paint_side > master_side || (master_side - 1) % (paint_side - 1) != 0 ||
      factors.size() != int64_t(paint_side) * paint_side)
  {
    return false;
  }
  MultiresFaceSetGrid &grid = mmd.sculpt_face_set_grids[corner];
  if (grid.storage_version != 0 || grid.level != mmd.sculpt_face_set_level ||
      (grid.ids ? (grid.totid != master_side * master_side ||
                   MEM_allocN_len(grid.ids)<size_t(master_side * master_side)*sizeof(int)) : grid.totid != 0))
  {
    return false;
  }
  /* Empty live footprints must not scan or materialize the retained master.
   * Keep the strict threshold used by the categorical writer, including NaNs. */
  if (std::none_of(factors.begin(), factors.end(),
                   [&](const float factor) { return factor > threshold; })) {
    return false;
  }
  faceset_quad_write_shadow(mmd, corner, paint_side, factors, threshold, id);
  if (!grid.ids && grid.uniform_id == id) {
    return false;
  }
  /* A fully selected live grid owns every retained categorical sample.
   * Keep it uniform instead of allocating and filling a dense ID array.
   * Partial coverage continues through the original nearest-owner path. */
  if (std::all_of(factors.begin(), factors.end(),
                  [&](const float factor) { return factor > threshold; })) {
    if (grid.ids && std::all_of(grid.ids, grid.ids + grid.totid,
                               [&](const int value) { return value == id; })) {
      return false;
    }
    MEM_SAFE_DELETE(grid.ids);
    grid.uniform_id = id;
    grid.totid = 0;
    return true;
  }
  const int stride = (master_side - 1) / (paint_side - 1);
  bool changed = false;
  /* At equal levels each selected point owns only itself. At lower paint
   * levels visit exactly the inverse owner rectangles, not the full master.
   * Each fine site belongs to exactly one rectangle. */
  for (int py=0;py<paint_side;++py) {
    const auto yr=bke::facesets_shared::point_owner_range(py,paint_side,stride);
    for (int px=0;px<paint_side;++px) {
      if (!(factors[py*paint_side+px]>threshold)) continue;
      const auto xr=bke::facesets_shared::point_owner_range(px,paint_side,stride);
      for (int y=yr.begin;y<yr.end;++y) {
        for (int x=xr.begin;x<xr.end;++x) {
          const int index=y*master_side+x;
          const int previous=grid.ids?grid.ids[index]:grid.uniform_id;
          if (previous==id) continue;
          if (!grid.ids && !faceset_grid_ensure_dense(mmd,corner)) return changed;
          grid.ids[index]=id;
          changed=true;
        }
      }
    }
  }
  return changed;
}

bool faceset_grid_swap(MultiresModifierData &mmd,
                      const int corner,
                      const MutableSpan<int> undo_values)
{
  if (!mmd.sculpt_face_set_grids || corner < 0 ||
      corner >= mmd.sculpt_face_set_grids_num || mmd.sculpt_face_set_level < 1 ||
      mmd.sculpt_face_set_level > 13 ||
      MEM_allocN_len(mmd.sculpt_face_set_grids) <
          size_t(mmd.sculpt_face_set_grids_num)*sizeof(MultiresFaceSetGrid))
  {
    return false;
  }
  const int side = subdiv::grid_size_from_level(mmd.sculpt_face_set_level);
  MultiresFaceSetGrid &grid = mmd.sculpt_face_set_grids[corner];
  if (grid.storage_version != 0 || undo_values.size() != side * side ||
      grid.level != mmd.sculpt_face_set_level ||
      (grid.ids ? (grid.totid != side * side ||
                   MEM_allocN_len(grid.ids)<size_t(side * side)*sizeof(int)) : grid.totid != 0))
  {
    return false;
  }
  bool different = false;
  bool uniform = true;
  const int incoming_id = undo_values[0];
  for (const int i : undo_values.index_range()) {
    different |= undo_values[i] != (grid.ids ? grid.ids[i] : grid.uniform_id);
    uniform &= undo_values[i] == incoming_id;
  }
  if (!different) {
    return false;
  }
  if (uniform) {
    for (const int i : undo_values.index_range()) {
      undo_values[i] = grid.ids ? grid.ids[i] : grid.uniform_id;
    }
    MEM_SAFE_DELETE(grid.ids);
    grid.totid = 0;
    grid.uniform_id = incoming_id;
    return true;
  }
  int *ids = faceset_grid_ensure_dense(mmd, corner);
  if (!ids) {
    return false;
  }
  for (const int i : undo_values.index_range()) {
    std::swap(ids[i], undo_values[i]);
  }
  return true;
}

void faceset_clear(MultiresModifierData &mmd)
{
  /* MULTIRES_FACESETS_DRAW_V01: release the independent Face Set master. */
  if (mmd.sculpt_face_set_grids) {
    for (int i = 0; i < mmd.sculpt_face_set_grids_num; i++) {
      MEM_SAFE_DELETE(mmd.sculpt_face_set_grids[i].ids);
    }
    MEM_delete(mmd.sculpt_face_set_grids);
  }
  mmd.sculpt_face_set_grids = nullptr;
  mmd.sculpt_face_set_grids_num = 0;
  mmd.sculpt_face_set_level = 0;
}

bool faceset_ensure_from_mesh(MultiresModifierData &mmd, const Mesh &mesh, const int level)
{
  if (level < 1 || level > 13 || mesh.corners_num < 0) {
    return false;
  }

  if (mmd.sculpt_face_set_grids) {
    if (mmd.sculpt_face_set_grids_num != mesh.corners_num) {
      return false;
    }
    if (level > mmd.sculpt_face_set_level) {
      return faceset_resample_up(mmd, level);
    }
    /* The existing higher-resolution master remains authoritative. */
    return true;
  }

  const AttributeAccessor attributes = mesh.attributes();
  const VArraySpan<int> face_sets = *attributes.lookup_or_default<int>(
      ".sculpt_face_set", AttrDomain::Face, 1);

  mmd.sculpt_face_set_grids = mesh.corners_num == 0 ? nullptr :
      MEM_new_array<MultiresFaceSetGrid>(mesh.corners_num, "multires face set grids");
  mmd.sculpt_face_set_grids_num = mesh.corners_num;
  mmd.sculpt_face_set_level = level;

  const OffsetIndices<int> faces = mesh.faces();
  for (const int face : faces.index_range()) {
    const int id = face_sets[face];
    for (const int corner : faces[face]) {
      MultiresFaceSetGrid &grid = mmd.sculpt_face_set_grids[corner];
      grid.level = level;
      grid.uniform_id = id;
    }
  }
  return true;
}

int *faceset_grid_ensure_dense(MultiresModifierData &mmd, const int corner)
{
  if (!mmd.sculpt_face_set_grids || corner < 0 || corner >= mmd.sculpt_face_set_grids_num ||
      mmd.sculpt_face_set_level < 1 || mmd.sculpt_face_set_level > 13 ||
      MEM_allocN_len(mmd.sculpt_face_set_grids) <
          size_t(mmd.sculpt_face_set_grids_num)*sizeof(MultiresFaceSetGrid))
  {
    return nullptr;
  }
  MultiresFaceSetGrid &grid = mmd.sculpt_face_set_grids[corner];
  const int side = subdiv::grid_size_from_level(mmd.sculpt_face_set_level);
  const int area = side * side;
  /* FACESET_DENSE_DESCRIPTOR_GUARD_V01: never expose an undersized existing buffer. */
  if (grid.storage_version != 0 || grid.level != mmd.sculpt_face_set_level ||
      (grid.ids ? (grid.totid != area ||
                   MEM_allocN_len(grid.ids)<size_t(area)*sizeof(int)) : grid.totid != 0)) {
    return nullptr;
  }
  if (!grid.ids) {
    grid.ids = MEM_new_array_uninitialized<int>(area, "multires face set ids");
    std::fill_n(grid.ids, area, grid.uniform_id);
    grid.totid = area;
    grid.level = mmd.sculpt_face_set_level;
  }
  return grid.ids;
}

const int *faceset_grid(const MultiresModifierData &mmd, const int corner)
{
  if (!mmd.sculpt_face_set_grids || corner < 0 || corner >= mmd.sculpt_face_set_grids_num) {
    return nullptr;
  }
  const MultiresFaceSetGrid &grid = mmd.sculpt_face_set_grids[corner];
  return grid.storage_version == 0 ? grid.ids : nullptr;
}

bool faceset_resample_up(MultiresModifierData &mmd, const int new_level)
{
  if (!mmd.sculpt_face_set_grids || mmd.sculpt_face_set_level < 1 ||
      mmd.sculpt_face_set_level > 13 || new_level < 1 || new_level > 13)
  {
    return false;
  }
  /* MULTIRES_FACESETS_DRAW_V01: no partial resample on invalid storage. */
  if (!faceset_master_valid(mmd, mmd.sculpt_face_set_grids_num)) {
    return false;
  }
  faceset_resample_up_prevalidated(mmd, new_level);
  return true;
}

void faceset_resample_up_prevalidated(MultiresModifierData &mmd, const int new_level)
{
  if (new_level <= mmd.sculpt_face_set_level) {
    /* Keep the validated master; never destructively downsample it. */
    return;
  }
  const int old_side = subdiv::grid_size_from_level(mmd.sculpt_face_set_level);
  const int new_side = subdiv::grid_size_from_level(new_level);
  for (int corner = 0; corner < mmd.sculpt_face_set_grids_num; corner++) {
    MultiresFaceSetGrid &grid = mmd.sculpt_face_set_grids[corner];
    if (!grid.ids) {
      grid.level = new_level;
      continue;
    }
    int *ids = MEM_new_array_uninitialized<int>(new_side * new_side,
                                                "resampled multires face sets");
    for (int y = 0; y < new_side; y++) {
      const int sy = int(std::round(float(y) * float(old_side - 1) / float(new_side - 1)));
      for (int x = 0; x < new_side; x++) {
        const int sx = int(std::round(float(x) * float(old_side - 1) / float(new_side - 1)));
        ids[y * new_side + x] = grid.ids[sy * old_side + sx];
      }
    }
    MEM_delete(grid.ids);
    grid.ids = ids;
    grid.totid = new_side * new_side;
    grid.level = new_level;
  }
  mmd.sculpt_face_set_level = new_level;
}

int faceset_sample(const MultiresModifierData &mmd,
                   const int corner,
                   const float grid_u,
                   const float grid_v,
                   const int fallback_id)
{
  if (!mmd.sculpt_face_set_grids || corner < 0 || corner >= mmd.sculpt_face_set_grids_num ||
      mmd.sculpt_face_set_level < 1 || mmd.sculpt_face_set_level > 13 ||
      !std::isfinite(grid_u) || !std::isfinite(grid_v) ||
      MEM_allocN_len(mmd.sculpt_face_set_grids) <
          size_t(mmd.sculpt_face_set_grids_num) * sizeof(MultiresFaceSetGrid))
  {
    return fallback_id;
  }
  const MultiresFaceSetGrid &grid = mmd.sculpt_face_set_grids[corner];
  if (grid.storage_version != 0 || grid.level != mmd.sculpt_face_set_level) {
    return fallback_id;
  }
  if (!grid.ids) {
    return grid.totid == 0 ? grid.uniform_id : fallback_id;
  }
  const int side = subdiv::grid_size_from_level(mmd.sculpt_face_set_level);
  if (grid.totid != side * side ||
      MEM_allocN_len(grid.ids) < size_t(side) * side * sizeof(int)) {
    return fallback_id;
  }
  const int x = int(std::round(std::clamp(grid_u,0.0f,1.0f)*float(side-1)));
  const int y = int(std::round(std::clamp(grid_v,0.0f,1.0f)*float(side-1)));
  return grid.ids[y * side + x];
}

bool commit(Object &object, bool *r_local_surface_preserved)
{
  if (r_local_surface_preserved) {
    *r_local_surface_preserved = false;
  }
  const SculptSession *ss = object.runtime->sculpt_session;
  if (ss && (ss->cache || ss->filter_cache || ss->expand_cache)) {
    return false;
  }
  return multires_flush_sculpt_updates(&object, r_local_surface_preserved);
}

bool compatible(const MultiresModifierData &mmd, const Mesh &mesh)
{
  /* A10.8: a matching level/count does not prove that a legacy payload owns
   * the corresponding allocation. Check directories before indexing them.
   * Keep this descriptor-only: no dense sample scan in can_record(). */
  if (mmd.totlvl < 0 || mmd.totlvl > 13 || mesh.corners_num < 0 || mesh.verts_num < 0) {
    return false;
  }
  const size_t directory_bytes = size_t(mesh.corners_num) * sizeof(MDisps);
  const MDisps *base = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  if (mmd.totlvl > 0 &&
      (!base || MEM_allocN_len(base) < directory_bytes)) {
    return false;
  }
  const int side = mmd.totlvl > 0 ? subdiv::grid_size_from_level(mmd.totlvl) : 0;
  const size_t payload_bytes = size_t(side) * side * sizeof(float[3]);
  for (int corner = 0; mmd.totlvl > 0 && corner < mesh.corners_num; corner++) {
    if (!base[corner].disps || base[corner].level != mmd.totlvl ||
        base[corner].totdisp != side * side ||
        MEM_allocN_len(base[corner].disps) < payload_bytes) {
      return false;
    }
  }
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    /* Staging is not an operational geometric payload. Do not admit recording
     * or merge-to-base on a stack with unresolved staged residuals. */
    if (correction_stage_present(layer)) return false;
    if ((layer.base_deltas &&
         (layer.base_verts_num != mesh.verts_num ||
          MEM_allocN_len(layer.base_deltas) < size_t(mesh.verts_num) * sizeof(float[3]))) ||
        !std::isfinite(layer.strength)) {
      return false;
    }
    if (mmd.totlvl == 0) {
      if (layer.disps || layer.grids_num != 0 || layer.level != 0) {
        return false;
      }
      continue;
    }
    if (!layer.disps || layer.level != mmd.totlvl ||
        layer.grids_num != mesh.corners_num ||
        MEM_allocN_len(layer.disps) < directory_bytes) {
      return false;
    }
    for (int corner = 0; corner < mesh.corners_num; corner++) {
      const MDisps &grid = layer.disps[corner];
      /* A null displacement page is the valid sparse, implicit-zero case. */
      if (grid.level != mmd.totlvl || grid.totdisp != side * side ||
          (grid.disps && MEM_allocN_len(grid.disps) < payload_bytes)) {
        return false;
      }
    }
  }
  return true;
}

bool resample_all(MultiresModifierData &mmd, const int new_level, const int grids_num)
{
  if (!NativeLayerHighRuntime::legacy_stack_write_allowed(mmd.sculpt_layers)) {
    return false;
  }
  /* SUBDIV_PROFILE_V1: opt-in; no per-grid clock calls. */
  const char *profile_path = BLI_getenv("BLENDER_SUBDIV_PROFILE_LOG");
  const bool profile = profile_path && profile_path[0];
  const double profile_start = profile ? BLI_time_now_seconds() : 0.0;
  weight_hot_delta_cache_invalidate();
  if (new_level <= 0 || new_level > 13 || grids_num <= 0) {
    return false;
  }
  /* Color resolution is independent: never downsample a retained finer
   * master as a side effect of geometric subdivision. Decide the route once
   * and validate every participating domain before touching any payload. */
  if (mmd.sculpt_color_grids &&
      !polypaint_resample_validate(mmd, grids_num)) {
    return false;
  }
  const bool promote_color = !polypaint_lazy_master_enabled() &&
                             mmd.sculpt_color_grids && mmd.sculpt_color_level < new_level;
  const int new_side = subdiv::grid_size_from_level(new_level);
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.level <= 0 || layer.level >= new_level || layer.grids_num != grids_num ||
        !layer.disps || MEM_allocN_len(layer.disps) < size_t(grids_num) * sizeof(MDisps))
    {
      return false;
    }
    const int old_side = subdiv::grid_size_from_level(layer.level);
    for (int corner = 0; corner < grids_num; corner++) {
      const MDisps &grid = layer.disps[corner];
      if (grid.level != layer.level || grid.totdisp != old_side * old_side ||
          (grid.disps && MEM_allocN_len(grid.disps) < size_t(grid.totdisp) * sizeof(float[3])) ||
          (grid.hidden && MEM_allocN_len(grid.hidden) < size_t((grid.totdisp + 31) / 32) * sizeof(BLI_bitmap))) {
        return false;
      }
      /* A null layer payload is an exact implicit zero grid. The bitmap,
       * if present, still has the old grid's logical extent. */
      if (!grid.disps) {
        continue;
      }
      for (int i = 0; i < grid.totdisp; i++) {
        for (int axis = 0; axis < 3; axis++) {
          if (!std::isfinite(grid.disps[i][axis])) {
            return false;
          }
        }
      }
    }
  }

  const double validation_end = profile ? BLI_time_now_seconds() : 0.0;
  double coordinate_ms = 0.0;
  int layers_processed = 0;
  double output_mib = 0.0;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    const double coordinate_start = profile ? BLI_time_now_seconds() : 0.0;
    const int old_side = subdiv::grid_size_from_level(layer.level);
    /* SUBDIV_COORD_TABLE_V1: reuse identical coordinates for all grids.
     * Keep the original floating-point expression and interpolation order. */
    Array<int> coord_lower(new_side);
    Array<int> coord_upper(new_side);
    Array<int> coord_nearest(new_side);
    Array<float> coord_fraction(new_side);
    for (int i = 0; i < new_side; i++) {
      const float u = float(i) * float(old_side - 1) / float(new_side - 1);
      coord_lower[i] = int(u);
      coord_upper[i] = std::min(int(u) + 1, old_side - 1);
      coord_nearest[i] = int(std::round(u));
      coord_fraction[i] = u - float(int(u));
    }
    if (profile) {
      coordinate_ms += (BLI_time_now_seconds() - coordinate_start) * 1000.0;
      layers_processed++;
    }
    /* Input validation above covers every layer before any mutation. Process
     * one grid at a time so old and new full-layer buffers never coexist.
     * There are no recoverable failure exits after this point. */
    for (int corner = 0; corner < grids_num; corner++) {
      MDisps &old_grid = layer.disps[corner];
      MDisps new_grid{};
      new_grid.level = new_level;
      new_grid.totdisp = new_side * new_side;
      /* Preserve absent payloads, including grids with a separate bitmap.
       * Every materialized component is assigned before publication. */
      if (old_grid.disps) {
        resident_high::legacy_allocate_missing(
            new_grid, new_grid.totdisp, false, "resampled sculpt layer displacement");
        if (profile) {
          output_mib += double(new_grid.totdisp) * sizeof(float[3]) / (1024.0 * 1024.0);
        }
      }
      if (old_grid.hidden) {
        new_grid.hidden = BLI_BITMAP_NEW(new_grid.totdisp, "resampled sculpt layer hidden");
      }
      if (!new_grid.disps && !new_grid.hidden) {
        old_grid = new_grid;
        continue;
      }
      for (int y = 0; y < new_side; y++) {
        const int y0 = coord_lower[y], y1 = coord_upper[y];
        const float fy = coord_fraction[y];
        for (int x = 0; x < new_side; x++) {
          const int x0 = coord_lower[x], x1 = coord_upper[x];
          const float fx = coord_fraction[x];
          const int dst = y * new_side + x;
          const int i00 = y0 * old_side + x0, i10 = y0 * old_side + x1;
          const int i01 = y1 * old_side + x0, i11 = y1 * old_side + x1;
          if (new_grid.disps) {
            for (int axis = 0; axis < 3; axis++) {
              const float a = old_grid.disps[i00][axis] * (1.0f - fx) +
                              old_grid.disps[i10][axis] * fx;
              const float b = old_grid.disps[i01][axis] * (1.0f - fx) +
                              old_grid.disps[i11][axis] * fx;
              new_grid.disps[dst][axis] = a * (1.0f - fy) + b * fy;
            }
          }
          if (old_grid.hidden) {
            const int sx = coord_nearest[x], sy = coord_nearest[y];
            BLI_BITMAP_SET(new_grid.hidden, dst,
                           BLI_BITMAP_TEST_BOOL(old_grid.hidden, sy * old_side + sx));
          }
        }
      }
      resident_high::legacy_release(old_grid);
      MEM_SAFE_DELETE(old_grid.hidden);
      old_grid = new_grid;
    }
    layer.level = new_level;
    layer.grids_num = grids_num;
  }
  const double layer_end = profile ? BLI_time_now_seconds() : 0.0;
  if (promote_color) {
    polypaint_resample_prevalidated(mmd, new_level);
  }
  const bool result = true;
  if (profile) {
    const double end = BLI_time_now_seconds();
    if (FILE *log = std::fopen(profile_path, "a")) {
      std::fprintf(log,
                   "[SUBDIV_PROFILE_V1] level=%d grids=%d layers=%d ok=%d "
                   "validation_ms=%.3f coordinates_ms=%.3f resample_ms=%.3f "
                   "polypaint_ms=%.3f total_ms=%.3f output_disps_mib=%.3f\n",
                   new_level, grids_num, layers_processed, int(result),
                   (validation_end - profile_start) * 1000.0, coordinate_ms,
                   (layer_end - validation_end) * 1000.0 - coordinate_ms,
                   (end - layer_end) * 1000.0, (end - profile_start) * 1000.0,
                   output_mib);
      std::fclose(log);
    }
    else {
      std::fprintf(stderr, "[SUBDIV_PROFILE_V1] Cannot open log: %s\n", profile_path);
    }
  }
  return result;
}

bool can_record(const MultiresModifierData &mmd, const Mesh &mesh)
{
  const MultiresSculptLayer *layer = active(mmd);
  return layer && (layer->flag & MULTIRES_SCULPT_LAYER_VISIBLE) &&
         !(mmd.flags & eMultiresModifierFlag_UseSculptBaseMesh) &&
         std::isfinite(layer->strength) && std::abs(layer->strength) >= 1e-6f &&
         mmd.sculptlvl <= mmd.totlvl && compatible(mmd, mesh);
}

const char *merge_visible_to_base(MultiresModifierData &mmd, Mesh &mesh,
                                  const bool remove_layers, const bool validate_only)
{
  /* MERGE_VISIBLE_NATIVE_BASE_V1. Keep the original cage/tangent frames.
   * All validations precede CustomData writable access and layer removal.
   * Once published, no further operation in this transaction can fail. */
  if (mesh.id.lib || ID_REAL_USERS(&mesh.id) > 1 || mesh.key ||
      CustomData_external_test(&mesh.corner_data, CD_MDISPS))
  {
    return "Merge requires a single-user mesh without shape keys or external displacement";
  }
  if (mmd.totlvl <= 0 || !compatible(mmd, mesh)) {
    return "Merge requires valid native and layer grids at the maximum Multires level";
  }
  Vector<MultiresSculptLayer *> visible;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (!(layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) ||
        (layer.group_flag & MULTIRES_SCULPT_LAYER_GROUP_HIDDEN)) {
      continue;
    }
    if (!NativeLayerHighRuntime::legacy_write_allowed(layer)) {
      return "Managed High storage requires structural ownership handoff before merge";
    }
    visible.append(&layer);
    if (!is_effective(layer) || !layer.base_deltas) {
      continue;
    }
    for (int vertex = 0; vertex < layer.base_verts_num; vertex++) {
      for (int axis = 0; axis < 3; axis++) {
        if (layer.base_deltas[vertex][axis] != 0.0f) {
          return "Visible L0 cage edits require frame rebasing; original layers retained";
        }
      }
    }
  }
  if (visible.is_empty()) {
    return "No visible Sculpt Layers to merge";
  }
  const MDisps *base = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  /* Match native compositor order, zero-strength threshold and sparse reads.
   * Deterministic two-pass computation needs no additional high-resolution
   * staging buffer. A shared CustomData buffer is detached only on publication. */
  for (int corner = 0; corner < mesh.corners_num; corner++) {
    for (int sample = 0; sample < base[corner].totdisp; sample++) {
      for (int axis = 0; axis < 3; axis++) {
        float value = base[corner].disps[sample][axis];
        if (!std::isfinite(value)) {
          return "Non-finite native displacement; original layers retained";
        }
        for (const MultiresSculptLayer *layer : visible) {
          const MDisps &grid = layer->disps[corner];
          if (is_effective(*layer) && grid.disps) {
            value += grid.disps[sample][axis] * layer->strength;
            if (!std::isfinite(value)) {
              return "Non-finite merged displacement; original layers retained";
            }
          }
        }
      }
    }
  }

  if (validate_only) {
    return nullptr;
  }

  /* Shared by both Bake entry points; invalidate once after numerical preflight. */
  mesh.runtime->multires_master_writes.before_displacement_write();
  weight_hot_delta_cache_invalidate();
  MDisps *destination = static_cast<MDisps *>(
      CustomData_get_layer_for_write(&mesh.corner_data, CD_MDISPS, mesh.corners_num));
  if (!destination) {
    return "Native displacement is not writable; original layers retained";
  }
  weight_hot_delta_cache_invalidate();
  for (int corner = 0; corner < mesh.corners_num; corner++) {
    for (int sample = 0; sample < destination[corner].totdisp; sample++) {
      for (int axis = 0; axis < 3; axis++) {
        float value = destination[corner].disps[sample][axis];
        for (const MultiresSculptLayer *layer : visible) {
          const MDisps &grid = layer->disps[corner];
          if (is_effective(*layer) && grid.disps) {
            value += grid.disps[sample][axis] * layer->strength;
          }
        }
        destination[corner].disps[sample][axis] = value;
      }
    }
  }
  const MultiresSculptLayer *selected = active(mmd);
  const bool keep_selected = selected &&
      (!(selected->flag & MULTIRES_SCULPT_LAYER_VISIBLE) ||
       (selected->group_flag & MULTIRES_SCULPT_LAYER_GROUP_HIDDEN));
  mesh.runtime->multires_master_writes.before_layer_payload_write();
  for (MultiresSculptLayer *layer : visible) {
    if (remove_layers) {
      remove(mmd, *layer);
    }
    else {
      for (int corner = 0; corner < layer->grids_num; corner++) {
        resident_high::legacy_release(layer->disps[corner]);
      }
      MEM_SAFE_DELETE(layer->base_deltas);
      layer->base_verts_num = 0;
    }
  }
  if (remove_layers && keep_selected) {
    mmd.sculpt_layer_active = BLI_findindex(&mmd.sculpt_layers, selected);
  }
  mmd.sculpt_layer_recording = 0;
  return nullptr;
}

bool bake_visible_to_base(MultiresModifierData &mmd, Mesh &mesh)
{
  if (!compatible(mmd, mesh) || mesh.id.lib || ID_REAL_USERS(&mesh.id) > 1 || mesh.key) {
    return false;
  }
  if (mmd.totlvl > 0) {
    /* BAKE_SPARSE_B04_V01: same-cage HR bake shares the sparse/finite preflight
     * and rejects effective L0 edits that would need tangent-frame rebasing. */
    return merge_visible_to_base(mmd, mesh, false, false) == nullptr;
  }
  /* BAKE_VISIBLE_HIDDEN_V01: hidden offsets remain independent of the baked
   * base. At L0 there are no tangent frames to rebase. Validate and stage only
   * visible contributions, then clear only those same layers. */
  std::vector<base_math::LayerView> visible;
  bool has_visible = false;
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (!(layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) ||
        (layer.group_flag & MULTIRES_SCULPT_LAYER_GROUP_HIDDEN))
    {
      continue;
    }
    has_visible = true;
    if ((!layer.base_deltas && layer.base_verts_num == 0) || !is_effective(layer)) {
      continue;
    }
    visible.push_back({layer.base_deltas, layer.base_verts_num, layer.strength, true});
  }
  if (!has_visible) {
    return false;
  }
  Array<float3> baked_positions(mesh.vert_positions());
  if (!base_math::compose(reinterpret_cast<const float (*)[3]>(baked_positions.data()),
                          int(baked_positions.size()),
                          visible,
                          reinterpret_cast<float (*)[3]>(baked_positions.data())))
  {
    return false;
  }
  weight_hot_delta_cache_invalidate();
  mesh.vert_positions_for_write().copy_from(baked_positions);
  mesh.tag_positions_changed();
  mesh.runtime->multires_master_writes.before_layer_payload_write();
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (!(layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) ||
        (layer.group_flag & MULTIRES_SCULPT_LAYER_GROUP_HIDDEN))
    {
      continue;
    }
    MEM_SAFE_DELETE(layer.base_deltas);
    layer.base_verts_num = 0;
  }
  mmd.sculpt_layer_recording = 0;
  return true;
}

bool residual_stage_present(const MultiresSculptLayer &layer)
{
  return layer.residual_stage != nullptr || layer.residual_stage_num != 0;
}

static bool residual_stage_records_valid(const MultiresSculptLayer &layer,
                                         Span<MultiresLayerResidualStage> records)
{
  if (layer.sculpt_uid <= 0 || layer.level < 1 || layer.level > 13 ||
      records.is_empty() || records.size() > residual_stage_limit) return false;
  const int side = subdiv::grid_size_from_level(layer.level);
  const int area = side * side;
  int last_corner = 0, last_sample = -1;
  for (const auto &record : records) {
    if (record.corner_id <= 0 || record.sample < 0 || record.sample >= area ||
        record.corner_id < last_corner ||
        (record.corner_id == last_corner && record.sample <= last_sample)) return false;
    bool nonzero = false;
    for (int a = 0; a < 3; ++a) {
      if (!std::isfinite(record.high[a]) || !std::isfinite(record.low[a])) return false;
      nonzero |= record.low[a] != 0.0f;
    }
    if (!nonzero) return false;
    last_corner = record.corner_id;
    last_sample = record.sample;
  }
  return true;
}

bool residual_stage_valid(const MultiresSculptLayer &layer)
{
  if (!residual_stage_present(layer)) return true;
  if (!layer.residual_stage || layer.residual_stage_num <= 0 ||
      layer.residual_stage_num > residual_stage_limit ||
      MEM_allocN_len(layer.residual_stage) <
          size_t(layer.residual_stage_num) * sizeof(MultiresLayerResidualStage)) return false;
  return residual_stage_records_valid(
      layer, Span<MultiresLayerResidualStage>(layer.residual_stage, layer.residual_stage_num));
}

bool residual_stage_set_detached(MultiresSculptLayer &layer,
                                Span<MultiresLayerResidualStage> records)
{
  /* No live list ownership, no native high pages, no replacement of old data.
   * Only the diagnostic metadata owner is eligible for this first stage. */
  if (layer.next || layer.prev || layer.disps || layer.grids_num ||
      layer.base_deltas || layer.base_verts_num || residual_stage_present(layer) ||
      !residual_stage_records_valid(layer, records)) return false;
  auto *copy = MEM_new_array<MultiresLayerResidualStage>(records.size(), "RC2 residual stage");
  if (!copy) return false;
  std::copy(records.begin(), records.end(), copy);
  layer.residual_stage = copy;
  layer.residual_stage_num = int(records.size());
  return true;
}

bool axis_stage_present(const MultiresSculptLayer &layer)
{
  return layer.axis_stage != nullptr || layer.axis_stage_num != 0;
}

bool correction_stage_present(const MultiresSculptLayer &layer)
{
  return residual_stage_present(layer) || axis_stage_present(layer);
}

static bool axis_stage_records_valid(const MultiresSculptLayer &layer,
                                     Span<MultiresLayerAxisStage> records)
{
  if (layer.sculpt_uid <= 0 || layer.level < 1 || layer.level > 13 ||
      records.is_empty() || records.size() > residual_stage_limit) return false;
  const int side = subdiv::grid_size_from_level(layer.level);
  const int area = side * side;
  int last_corner = 0, last_sample = -1;
  for (const auto &record : records) {
    const int i = record.sample;
    if (record.corner_id <= 0 || i < 0 || i >= area ||
        i % side == 0 || i % side == side - 1 ||
        i / side == 0 || i / side == side - 1 ||
        record.corner_id < last_corner ||
        (record.corner_id == last_corner && i <= last_sample) ||
        !std::isfinite(record.tangent_z) || record.tangent_z == 0.0f) return false;
    for (float high : record.high) if (!std::isfinite(high)) return false;
    last_corner = record.corner_id;
    last_sample = i;
  }
  return true;
}

bool axis_stage_valid(const MultiresSculptLayer &layer)
{
  if (!axis_stage_present(layer)) return true;
  if (!layer.axis_stage || layer.axis_stage_num <= 0 ||
      layer.axis_stage_num > residual_stage_limit ||
      MEM_allocN_len(layer.axis_stage) <
          size_t(layer.axis_stage_num) * sizeof(MultiresLayerAxisStage)) return false;
  return axis_stage_records_valid(
      layer, Span<MultiresLayerAxisStage>(layer.axis_stage, layer.axis_stage_num));
}

bool axis_stage_set_detached(MultiresSculptLayer &layer, Span<MultiresLayerAxisStage> records)
{
  if (layer.next || layer.prev || layer.disps || layer.grids_num ||
      layer.base_deltas || layer.base_verts_num || axis_stage_present(layer) ||
      !axis_stage_records_valid(layer, records)) return false;
  auto *copy = MEM_new_array<MultiresLayerAxisStage>(records.size(), "RC2 Axis stage");
  if (!copy) return false;
  std::copy(records.begin(), records.end(), copy);
  layer.axis_stage = copy;
  layer.axis_stage_num = int(records.size());
  return true;
}

bool correction_stage_present(const MultiresModifierData &mmd)
{
  for (const auto &layer : mmd.sculpt_layers) {
    if (correction_stage_present(layer)) return true;
  }
  return false;
}

static void free_layer(MultiresSculptLayer &layer)
{
  weight_hot_delta_cache_invalidate(&layer);
  /* High mirrors are borrowed while attached. Retire before touching
   * the descriptor array, including through allocate_layer_grids(). */
  if (!resident_high::LayerHighRuntime<MultiresSculptLayer>::retire(layer)) {
    std::terminate();
  }
  MEM_SAFE_DELETE(layer.residual_stage);
  layer.residual_stage_num = 0;
  MEM_SAFE_DELETE(layer.axis_stage);
  layer.axis_stage_num = 0;
  MEM_SAFE_DELETE(layer.base_deltas);
  layer.base_verts_num = 0;
  if (layer.disps != nullptr) {
    for (int i = 0; i < layer.grids_num; i++) {
      resident_high::legacy_release(layer.disps[i]);
      MEM_SAFE_DELETE(layer.disps[i].hidden);
    }
    MEM_delete(layer.disps);
    layer.disps = nullptr;
  }
  layer.grids_num = 0;
}

static void allocate_layer_grids(MultiresSculptLayer &layer, const int level, const int grids_num)
{
  float (*base_deltas)[3] = layer.base_deltas;
  const int base_verts_num = layer.base_verts_num;
  layer.base_deltas = nullptr;
  free_layer(layer);
  layer.base_deltas = base_deltas;
  layer.base_verts_num = base_verts_num;
  layer.level = level;
  layer.grids_num = level > 0 ? grids_num : 0;
  if (grids_num <= 0 || level <= 0) {
    return;
  }
  const int grid_size = subdiv::grid_size_from_level(level);
  const int grid_area = grid_size * grid_size;
  layer.disps = MEM_new_array_zeroed<MDisps>(grids_num, "multires sculpt layer grids");

  /* V4.5b CORE lazy payloads.
   * A null per-grid payload is an implicit all-zero Sculpt Layer grid.
   * The high-resolution float[3] buffer is allocated by grid_ensure() only
   * when a dirty grid actually receives layer data. */
  for (int i = 0; i < grids_num; i++) {
    layer.disps[i].totdisp = grid_area;
    layer.disps[i].level = level;
    layer.disps[i].disps = nullptr;
  }
}

/* CORNER_STORAGE_BINDING_B10_V02: this binding belongs to modifier storage,
 * not to the mutable Mesh. Topology publication updates it with the payloads. */
static void corner_storage_binding_clear(MultiresModifierData &mmd)
{
  MEM_SAFE_DELETE(mmd.sculpt_corner_ids);
  mmd.sculpt_corner_ids_num = 0;
}

static bool corner_storage_ids_valid(const Span<int> ids)
{
  std::unordered_set<int> seen;
  seen.reserve(ids.size());
  for (const int id : ids) {
    if (id <= 0 || !seen.insert(id).second) {
      return false;
    }
  }
  return true;
}

static void corner_storage_binding_set(MultiresModifierData &mmd, const Span<int> ids)
{
  int *copy = ids.is_empty() ? nullptr :
      MEM_new_array<int>(ids.size(), "Multires corner storage binding");
  if (copy) {
    std::copy(ids.begin(), ids.end(), copy);
  }
  corner_storage_binding_clear(mmd);
  mmd.sculpt_corner_ids = copy;
  mmd.sculpt_corner_ids_num = int(ids.size());
}

/* Validate every owner's array count before trusting a single shared binding. */
static bool corner_storage_layout_count(const MultiresModifierData &mmd, int &r_count)
{
  r_count = -1;
  const auto accept = [&](const int count) {
    if (count < 0 || (r_count >= 0 && r_count != count)) {
      return false;
    }
    r_count = count;
    return true;
  };
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (!accept(layer.grids_num)) {
      return false;
    }
  }
  if (mmd.sculpt_color_grids && !accept(mmd.sculpt_color_grids_num)) {
    return false;
  }
  for (const MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
    if (attribute.grids && !accept(attribute.grids_num)) {
      return false;
    }
  }
  if (mmd.sculpt_face_set_grids && !accept(mmd.sculpt_face_set_grids_num)) {
    return false;
  }
  return true;
}

static bool corner_storage_binding_valid(const MultiresModifierData &mmd)
{
  if (mmd.sculpt_corner_ids_num < 0 ||
      bool(mmd.sculpt_corner_ids) != (mmd.sculpt_corner_ids_num > 0)) {
    return false;
  }
  int count;
  if (!corner_storage_layout_count(mmd, count)) {
    return false;
  }
  if (mmd.sculpt_corner_ids &&
      (MEM_allocN_len(mmd.sculpt_corner_ids) < size_t(mmd.sculpt_corner_ids_num) * sizeof(int) ||
       (count >= 0 && count != mmd.sculpt_corner_ids_num) ||
       !corner_storage_ids_valid(Span<int>(mmd.sculpt_corner_ids, mmd.sculpt_corner_ids_num)))) {
    return false;
  }
  return true;
}

multires_owner::Inventory inspect_storage(const MultiresModifierData &mmd,
                                          const Mesh &mesh,
                                          bool strict_extents)
{
  using namespace multires_owner;
  using multires_changes::Channel;
  Inventory result;
  /* Do not create attributes or repair any descriptors in this audit. */
  if (!corner_storage_binding_valid(mmd)) {
    result.binding = Binding::Mismatch;
  }
  else if (mmd.sculpt_corner_ids) {
    const auto reader = mesh.attributes().lookup<int>(corner_id_attribute, AttrDomain::Corner);
    result.binding = Binding::Mismatch;
    if (reader && mmd.sculpt_corner_ids_num == mesh.corners_num) {
      const VArraySpan<int> ids(reader.varray);
      if (ids.size() == mesh.corners_num &&
          std::equal(ids.begin(), ids.end(), mmd.sculpt_corner_ids)) {
        result.binding = Binding::Matched;
      }
    }
  }
  const int corners = mesh.corners_num;
  if (corners < 0) { ++result.rejected; return result; }
  /* Opt-in for corrected evaluators: validate descriptor allocation before
   * indexing. Preserve the legacy inventory's ordinary fast route. */
  const auto extent_ok = [&](const auto *ptr) {
    return !strict_extents || (ptr && MEM_allocN_len(ptr) >= size_t(corners) * sizeof(*ptr));
  };
  const auto grid_sites = [](int level) -> uint64_t {
    const int side = multires_domain::side(level);
    return uint64_t(side)*side;
  };
  const auto record_displacement = [&](const MDisps &grid, int expected_level, bool allow_empty) {
    if (allow_empty && !grid.disps && !grid.hidden && grid.totdisp == 0 &&
        (grid.level == 0 || grid.level == expected_level)) {
      result.add({Channel::Positions, Layout::Points, expected_level,
                  grid_sites(expected_level), 0, false});
      return;
    }
    const uint64_t sites = grid_sites(grid.level);
    if (!sites || grid.level != expected_level || grid.totdisp < 0 ||
        uint64_t(grid.totdisp) != sites) {
      ++result.rejected;
      return;
    }
    if (strict_extents && grid.disps &&
        MEM_allocN_len(grid.disps) < sites*sizeof(float[3])) {
      ++result.rejected;
      return;
    }
    result.add({Channel::Positions, Layout::Points, grid.level, sites,
                grid.disps ? sites*sizeof(float[3]) : 0, grid.disps != nullptr});
    /* Layer hidden descriptors are counted if they exist; they are not
     * implicitly treated as native base visibility. */
    if (grid.hidden) {
      const uint64_t bytes = ((sites + 31) / 32) * sizeof(BLI_bitmap);
      if (strict_extents && MEM_allocN_len(grid.hidden) < bytes) {
        ++result.rejected;
        return;
      }
      /* Registry counts logical packed bits, not allocator word padding. */
      result.add({Channel::Visibility, Layout::PointBits, grid.level, sites,
                  (sites+7)/8, true});
    }
  };
  if (mmd.totlvl < 0 || mmd.totlvl > 13) {
    ++result.rejected;
    return result;
  }
  if (const auto *base = static_cast<const MDisps *>(
          CustomData_get_layer(&mesh.corner_data, CD_MDISPS))) {
    if (!extent_ok(base)) { ++result.rejected; return result; }
    for (int c=0; c<corners; ++c) {
      record_displacement(base[c], mmd.totlvl, true);
    }
  }
  if (const auto *masks = static_cast<const GridPaintMask *>(
          CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK))) {
    if (!extent_ok(masks)) { ++result.rejected; return result; }
    for (int c=0; c<corners; ++c) {
      const auto &mask = masks[c];
      if (!mask.data && mask.level == 0 && mmd.totlvl > 0) {
        result.add({Channel::Masks, Layout::Points, mmd.totlvl, grid_sites(mmd.totlvl), 0, false});
      }
      else if (mask.level < 1 || mask.level > unsigned(mmd.totlvl)) {
        ++result.rejected;
      }
      else {
        const uint64_t sites = grid_sites(int(mask.level));
        if (strict_extents && mask.data && MEM_allocN_len(mask.data) < sites*sizeof(float)) {
          ++result.rejected;
          continue;
        }
        result.add({Channel::Masks, Layout::Points, int(mask.level), sites,
                    mask.data ? sites*sizeof(float) : 0, mask.data != nullptr});
      }
    }
  }
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (strict_extents &&
        (!axis_stage_valid(layer) || !residual_stage_valid(layer) ||
         !std::isfinite(layer.strength))) {
      ++result.rejected;
      continue;
    }
    if (layer.base_deltas) {
      if (layer.base_verts_num < 0 || layer.base_verts_num != mesh.verts_num ||
          (strict_extents && MEM_allocN_len(layer.base_deltas) <
                                 size_t(layer.base_verts_num) * sizeof(float[3])))
      {
        ++result.rejected;
      }
      else {
        const uint64_t sites = uint64_t(layer.base_verts_num);
        result.add({Channel::Positions, Layout::Vertices, 0, sites,
                    sites*sizeof(float[3]), true});
      }
    }
    else if (layer.base_verts_num != 0) { ++result.rejected; }
    if (!layer.disps) {
      if (layer.grids_num != 0) { ++result.rejected; }
      continue;
    }
    if (layer.grids_num != corners || layer.level != mmd.totlvl ||
        !extent_ok(layer.disps)) {
      ++result.rejected;
      continue;
    }
    for (int c=0; c<corners; ++c) { record_displacement(layer.disps[c], layer.level, false); }
  }
  const auto record_color = [&](const MultiresColorGrid *grids, int count, int level) {
    if (!grids) { if (count != 0) { ++result.rejected; } return; }
    /* A retained Polypaint master may be finer than geometry. Its
     * independent level is validated against the storage schema, not totlvl. */
    if (count != corners || level < 1 || level > 13 || !extent_ok(grids)) {
      ++result.rejected;
      return;
    }
    const uint64_t sites = grid_sites(level);
    for (int c=0; c<corners; ++c) {
      const auto &grid = grids[c];
      if (!multires_domain::color_descriptor_valid(level, grid.level, grid.totcolor, grid.colors != nullptr)) {
        ++result.rejected;
        continue;
      }
      if (strict_extents && grid.colors &&
          MEM_allocN_len(grid.colors) < sites * sizeof(float[4]))
      {
        ++result.rejected;
        continue;
      }
      result.add({Channel::Colors, Layout::Points, level, sites,
                  grid.colors ? sites*sizeof(float[4]) : 0, grid.colors != nullptr});
    }
  };
  record_color(mmd.sculpt_color_grids, mmd.sculpt_color_grids_num, mmd.sculpt_color_level);
  for (const MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
    record_color(attribute.grids, attribute.grids_num, attribute.level);
  }
  if (mmd.sculpt_face_set_grids) {
    const int level = mmd.sculpt_face_set_level;
    if (mmd.sculpt_face_set_grids_num != corners || level < 1 || level > mmd.totlvl ||
        !extent_ok(mmd.sculpt_face_set_grids)) {
      ++result.rejected;
    }
    else {
      namespace quad = bke::facesets_quad_v18;
      const int side = multires_domain::side(level);
      for (int c=0; c<corners; ++c) {
        const auto &grid = mmd.sculpt_face_set_grids[c];
        if (grid.level != level ||
            !quad::storage_descriptor_valid(grid.storage_version,
                                           {side,grid.uniform_id,grid.ids,grid.totid})) {
          ++result.rejected;
          continue;
        }
        const uint64_t sites = quad::dense_storage_count(grid.storage_version, side);
        if (strict_extents && grid.ids && MEM_allocN_len(grid.ids) < sites * sizeof(int)) {
          ++result.rejected;
          continue;
        }
        result.add({Channel::FaceSets, grid.storage_version == 0 ? Layout::Points : Layout::Cells,
                    level, sites, grid.ids ? sites*sizeof(int) : 0, grid.ids != nullptr});
      }
    }
  }
  else if (mmd.sculpt_face_set_grids_num != 0) { ++result.rejected; }
  return result;
}

/* SEP10B: validation is deliberately separate from compatible(), which
 * must still refuse correction stages for recording and general remapping. */
bool corrected_identity_storage_valid(const MultiresModifierData &mmd, const Mesh &mesh)
try
{
  if (!correction_stage_present(mmd) || mmd.totlvl < 1 || mmd.totlvl > 13 ||
      mesh.corners_num <= 0 || mesh.key || mmd.sculpt_displacement_enabled ||
      mmd.sculpt_shrinkwrap_enabled ||
      CustomData_external_test(&mesh.corner_data, CD_MDISPS))
  {
    return false;
  }
  const auto inventory = inspect_storage(mmd, mesh, true);
  if (inventory.rejected || inventory.binding != multires_owner::Binding::Matched) {
    return false;
  }
  const int side = subdiv::grid_size_from_level(mmd.totlvl);
  const int area = side * side;
  const auto *base = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  if (!base || MEM_allocN_len(base) < size_t(mesh.corners_num) * sizeof(MDisps)) {
    return false;
  }
  for (int g = 0; g < mesh.corners_num; g++) {
    if (!base[g].disps || base[g].level != mmd.totlvl || base[g].totdisp != area ||
        MEM_allocN_len(base[g].disps) < size_t(area) * sizeof(float[3]))
    {
      return false;
    }
  }
  std::unordered_map<int, int> grid_by_id;
  grid_by_id.reserve(mesh.corners_num);
  for (int g = 0; g < mesh.corners_num; g++) {
    if (!grid_by_id.emplace(mmd.sculpt_corner_ids[g], g).second) return false;
  }
  std::vector<int> uids;
  uids.reserve(mmd.sculpt_layers.count());
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    uids.push_back(layer.sculpt_uid);
    if (layer.base_deltas || layer.base_verts_num || !layer.disps ||
        layer.level != mmd.totlvl || layer.grids_num != mesh.corners_num ||
        !axis_stage_valid(layer) || !residual_stage_valid(layer))
    {
      return false;
    }
    const auto record_matches = [&](const auto &record) {
      const auto found = grid_by_id.find(record.corner_id);
      if (found == grid_by_id.end() || record.sample < 0 || record.sample >= area) return false;
      const MDisps &grid = layer.disps[found->second];
      return grid.disps &&
             std::memcmp(grid.disps[record.sample], record.high, sizeof(float[3])) == 0;
    };
    for (int i = 0; i < layer.axis_stage_num; i++) {
      if (!record_matches(layer.axis_stage[i])) return false;
    }
    for (int i = 0; i < layer.residual_stage_num; i++) {
      if (!record_matches(layer.residual_stage[i])) return false;
    }
  }
  return multires_layer_residual::inspect_ids(uids, mmd.sculpt_layer_uid_high_water).valid;
}
catch (...) {
  return false;
}

void initialize_layer_grids(MultiresModifierData &mmd, const int level, const int corners_num)
{
  /* This legacy void entry point cannot report refusal to all callers.
   * Preserve staging rather than discard it; callers need a status contract
   * before nonempty staging can be attached to a live modifier. */
  if (correction_stage_present(mmd)) {
    std::fprintf(stderr, "[STABLE01_RC2_RESIDUAL_STAGE] initialize_refused=1 authority=0\n");
    return;
  }
  weight_hot_delta_cache_invalidate();
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    allocate_layer_grids(layer, level, corners_num);
  }
  /* Fresh payload arrays follow the caller's current mesh order. Drop a stale
   * count; ensure_corner_ids will seed a new binding from newly created IDs. */
  if (level == 0 || mmd.sculpt_corner_ids_num != corners_num) {
    corner_storage_binding_clear(mmd);
  }
}

static bool faceset_remap_descriptors_valid(const MultiresModifierData &mmd,
                                            const int old_corners_num)
{
  /* Descriptor transfer does not interpret sample ownership. Validate both
   * known domains before moving any companion payload. Unknown schemas
   * remain blocked, since removed corners could otherwise discard them. */
  if (mmd.sculpt_face_set_grids) {
    const int level = mmd.sculpt_face_set_level;
    if (mmd.sculpt_face_set_grids_num != old_corners_num || level < 1 || level > 13) {
      return false;
    }
    const int grid_side = subdiv::grid_size_from_level(level);
    for (int corner = 0; corner < old_corners_num; corner++) {
      const MultiresFaceSetGrid &grid = mmd.sculpt_face_set_grids[corner];
      if (grid.level != level ||
          (grid.storage_version != 0 && grid.storage_version != 1) ||
          (grid.storage_version == 1 && level > 8)) {
        return false;
      }
      const int stride = grid_side - (grid.storage_version == 1 ? 1 : 0);
      if (grid.ids ? grid.totid != stride * stride :
                     grid.totid != 0 || grid.uniform_id <= 0) {
        return false;
      }
    }
  }
  return true;
}

/* Corner IDs alone do not prove the orientation of a dense quad grid.
 * Until the native remap carries old and new cyclic neighborhoods, refuse
 * topology remaps of quad-domain payloads before moving companion layers. */
static bool faceset_remap_orientation_unproven(const MultiresModifierData &mmd)
{
  if (!mmd.sculpt_face_set_grids) {
    return false;
  }
  for (int corner = 0; corner < mmd.sculpt_face_set_grids_num; corner++) {
    if (mmd.sculpt_face_set_grids[corner].storage_version == 1) {
      return true;
    }
  }
  return false;
}

static bool separate_collect_owned_pages(
    const Mesh &mesh,
    const MultiresModifierData &mmd,
    multires_layer_residual::SeparateOwnedPages &pages,
    const bool permit_legacy_absent = false)
{
  const auto inventory = inspect_storage(mmd, mesh, true);
  const bool binding_ok = inventory.binding == multires_owner::Binding::Matched ||
                          (permit_legacy_absent &&
                           inventory.binding == multires_owner::Binding::LegacyAbsent);
  if (inventory.rejected || !binding_ok ||
      mesh.corners_num <= 0 || !pages.add(&mesh) || !pages.add(&mmd) ||
      !pages.add(mmd.sculpt_corner_ids))
  {
    return false;
  }
  const auto disps = [&](const MDisps *directory, int count) {
    if (!directory) return true;
    if (!pages.add(directory)) return false;
    for (int i = 0; i < count; i++) {
      if (!pages.add(directory[i].disps) || !pages.add(directory[i].hidden)) return false;
    }
    return true;
  };
  const auto colors = [&](const MultiresColorGrid *directory, int count) {
    if (!directory) return true;
    if (!pages.add(directory)) return false;
    for (int i = 0; i < count; i++) {
      if (!pages.add(directory[i].colors)) return false;
    }
    return true;
  };
  const auto *base = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  const auto *masks = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  if (!base || !disps(base, mesh.corners_num) || !pages.add(masks)) return false;
  if (masks) {
    for (int i = 0; i < mesh.corners_num; i++) {
      if (!pages.add(masks[i].data)) return false;
    }
  }
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    /* FINAL-C02.4: a managed source must have valid writable authority. */
    if (layer.high_owner_runtime && !NativeLayerHighRuntime::writable_binding(layer)) {
      return false;
    }
    if (!pages.add(&layer) || !pages.add(layer.base_deltas) ||
        !pages.add(layer.axis_stage) || !pages.add(layer.residual_stage) ||
        !disps(layer.disps, layer.grids_num))
      return false;
  }
  if (!colors(mmd.sculpt_color_grids, mmd.sculpt_color_grids_num)) return false;
  for (const MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
    if (!pages.add(&attribute) || !colors(attribute.grids, attribute.grids_num))
      return false;
  }
  if (!pages.add(mmd.sculpt_face_set_grids)) return false;
  if (mmd.sculpt_face_set_grids) {
    for (int i = 0; i < mmd.sculpt_face_set_grids_num; i++) {
      if (!pages.add(mmd.sculpt_face_set_grids[i].ids)) return false;
    }
  }
  return true;
}

/* Independent base CustomData census for retained candidates. HIGH
 * companion aliases are admitted only by the separate ledger witness. */
bool separate_retained_mesh_pair_valid(
    const Mesh &first, const Mesh &second,
    const multires_layer_residual::SeparateOwnedPages &protected_pages,
    const multires_layer_residual::SeparateAllocationLedger &ledger)
try {
  auto pages = protected_pages;
  const auto add = [&](const void *p) {
    return !p || (!ledger.contains(p) && !ledger.contains_shared(p) && pages.add(p));
  };
  for (const Mesh *mesh : {&first, &second}) {
    if (mesh->corners_num <= 0 || !add(mesh)) return false;
    const auto *base = static_cast<const MDisps *>(
        CustomData_get_layer(&mesh->corner_data, CD_MDISPS));
    const auto *masks = static_cast<const GridPaintMask *>(
        CustomData_get_layer(&mesh->corner_data, CD_GRID_PAINT_MASK));
    if (!base || !add(base) || !add(masks) ||
        MEM_allocN_len(base) / sizeof(*base) < size_t(mesh->corners_num) ||
        (masks && MEM_allocN_len(masks) / sizeof(*masks) < size_t(mesh->corners_num))) {
      return false;
    }
    for (int i = 0; i < mesh->corners_num; ++i) {
      if (!add(base[i].disps) || !add(base[i].hidden) ||
          (masks && !add(masks[i].data))) return false;
    }
  }
  return true;
}
catch (...) {
  return false;
}

bool separate_source_ownership_valid(const Mesh &mesh,
                                     const MultiresModifierData &mmd,
                                     multires_layer_residual::SeparateOwnedPages *additional)
try
{
  multires_layer_residual::SeparateOwnedPages pages;
  return separate_collect_owned_pages(mesh, mmd, additional ? *additional : pages);
}
catch (...) {
  return false;
}

bool separate_pair_ownership_valid(const Mesh &source_mesh,
                                   const MultiresModifierData &source,
                                   const Mesh &first_mesh,
                                   const MultiresModifierData &first,
                                   const Mesh &second_mesh,
                                   const MultiresModifierData &second)
try
{
  multires_layer_residual::SeparateOwnedPages pages;
  /* One census, not three independent comparisons. Detect same-owner
   * duplicates and aliases between siblings, even at unrelated corners. */
  return separate_collect_owned_pages(source_mesh, source, pages) &&
         separate_collect_owned_pages(first_mesh, first, pages) &&
         separate_collect_owned_pages(second_mesh, second, pages);
}
catch (...) {
  return false;
}

static bool separate_channel_subset_matches_impl(const Mesh &source_mesh,
                                     const MultiresModifierData &source,
                                     const Mesh &child_mesh,
                                     const MultiresModifierData &child,
                                     const multires_layer_residual::SeparateAllocationLedger *ledger)
try
{
  const auto si = inspect_storage(source, source_mesh, true);
  const auto ci = inspect_storage(child, child_mesh, true);
  if (si.rejected || ci.rejected || si.binding != multires_owner::Binding::Matched ||
      ci.binding != multires_owner::Binding::Matched ||
      source.totlvl != child.totlvl || source.totlvl < 1 ||
      source.sculpt_layers.count() != child.sculpt_layers.count() ||
      source.sculpt_color_attributes.count() != child.sculpt_color_attributes.count() ||
      source.sculpt_layer_active != child.sculpt_layer_active ||
      source.sculpt_layer_uid_high_water != child.sculpt_layer_uid_high_water ||
      std::strcmp(source.sculpt_color_attribute, child.sculpt_color_attribute) != 0 ||
      !source.sculpt_corner_ids || !child.sculpt_corner_ids ||
      source.sculpt_corner_ids == child.sculpt_corner_ids ||
      source.sculpt_corner_ids_num != source_mesh.corners_num ||
      child.sculpt_corner_ids_num != child_mesh.corners_num ||
      MEM_allocN_len(source.sculpt_corner_ids) < size_t(source_mesh.corners_num) * sizeof(int) ||
      MEM_allocN_len(child.sculpt_corner_ids) < size_t(child_mesh.corners_num) * sizeof(int))
  {
    return false;
  }
  std::unordered_map<int, int> old_grids;
  for (int g = 0; g < source_mesh.corners_num; g++) {
    if (!old_grids.emplace(source.sculpt_corner_ids[g], g).second) return false;
  }
  std::vector<int> mapping;
  std::unordered_set<int> seen;
  for (int g = 0; g < child_mesh.corners_num; g++) {
    const auto found = old_grids.find(child.sculpt_corner_ids[g]);
    if (found == old_grids.end() || !seen.insert(found->second).second) return false;
    mapping.push_back(found->second);
  }
  /* Null is meaningful (implicit zero or uniform); do not materialize it.
   * Check byte extents before comparison and reject any borrowed writable page. */
  const auto page_equal = [](const void *a, const void *b, size_t bytes) {
    if (!a || !b) return a == b;
    return a != b && MEM_allocN_len(a) >= bytes && MEM_allocN_len(b) >= bytes &&
           std::memcmp(a, b, bytes) == 0;
  };
  const auto hidden_equal = [&](const MDisps &a, const MDisps &b) {
    return a.level == b.level && a.totdisp == b.totdisp && a.totdisp >= 0 &&
           page_equal(a.hidden, b.hidden,
                      size_t((uint64_t(a.totdisp) + 31) / 32) * sizeof(BLI_bitmap));
  };
  const auto *old_base = static_cast<const MDisps *>(
      CustomData_get_layer(&source_mesh.corner_data, CD_MDISPS));
  const auto *new_base = static_cast<const MDisps *>(
      CustomData_get_layer(&child_mesh.corner_data, CD_MDISPS));
  const auto *old_masks = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&source_mesh.corner_data, CD_GRID_PAINT_MASK));
  const auto *new_masks = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&child_mesh.corner_data, CD_GRID_PAINT_MASK));
  if (!old_base || !new_base || old_base == new_base ||
      bool(old_masks) != bool(new_masks) || (old_masks && old_masks == new_masks))
    return false;
  for (int g = 0; g < child_mesh.corners_num; g++) {
    const int old = mapping[g];
    if (!hidden_equal(old_base[old], new_base[g]) ||
        !old_base[old].disps || !new_base[g].disps ||
        old_base[old].disps == new_base[g].disps)
      return false;
    if (old_masks) {
      const auto &a = old_masks[old];
      const auto &b = new_masks[g];
      if (a.level != b.level || a.level > unsigned(source.totlvl)) return false;
      const int side = a.level ? subdiv::grid_size_from_level(a.level) : 0;
      if (!page_equal(a.data, b.data, size_t(side) * side * sizeof(float))) return false;
    }
  }

  const auto *old_layer = static_cast<const MultiresSculptLayer *>(source.sculpt_layers.first);
  const auto *new_layer = static_cast<const MultiresSculptLayer *>(child.sculpt_layers.first);
  for (; old_layer && new_layer; old_layer = old_layer->next, new_layer = new_layer->next) {
    if (old_layer == new_layer || old_layer->sculpt_uid != new_layer->sculpt_uid ||
        std::strcmp(old_layer->name, new_layer->name) != 0 ||
        std::memcmp(&old_layer->strength, &new_layer->strength, sizeof(float)) != 0 ||
        old_layer->flag != new_layer->flag || old_layer->group_id != new_layer->group_id ||
        old_layer->group_flag != new_layer->group_flag ||
        std::strcmp(old_layer->group_name, new_layer->group_name) != 0 ||
        old_layer->base_deltas || new_layer->base_deltas ||
        !old_layer->disps || !new_layer->disps || old_layer->disps == new_layer->disps ||
        old_layer->grids_num != source_mesh.corners_num ||
        new_layer->grids_num != child_mesh.corners_num ||
        !axis_stage_valid(*old_layer) || !axis_stage_valid(*new_layer) ||
        !residual_stage_valid(*old_layer) || !residual_stage_valid(*new_layer) ||
        (old_layer->axis_stage && old_layer->axis_stage == new_layer->axis_stage) ||
        (old_layer->residual_stage && old_layer->residual_stage == new_layer->residual_stage))
      return false;
    for (int g = 0; g < child_mesh.corners_num; g++) {
      const MDisps &a = old_layer->disps[mapping[g]], &b = new_layer->disps[g];
      if (!hidden_equal(a, b) || bool(a.disps) != bool(b.disps) ||
          (a.disps && a.disps == b.disps &&
           (!ledger || !ledger->contains_shared(b.disps) ||
            !resident_high::layout_valid(b))))
        return false;
    }
  }

  const auto color_equal = [&](const MultiresColorGrid *a, int an, int al,
                               const MultiresColorGrid *b, int bn, int bl) {
    if (al != bl || bool(a) != bool(b)) return false;
    if (!a) return an == 0 && bn == 0;
    if (a == b || an != source_mesh.corners_num || bn != child_mesh.corners_num)
      return false;
    for (int g = 0; g < bn; g++) {
      const auto &x = a[mapping[g]], &y = b[g];
      if (x.level != y.level || x.totcolor != y.totcolor || x.totcolor < 0 ||
          !page_equal(x.colors, y.colors, size_t(x.totcolor) * sizeof(float[4])))
        return false;
    }
    return true;
  };
  if (!color_equal(source.sculpt_color_grids, source.sculpt_color_grids_num,
                   source.sculpt_color_level, child.sculpt_color_grids,
                   child.sculpt_color_grids_num, child.sculpt_color_level))
    return false;
  const auto *ca = static_cast<const MultiresColorAttribute *>(source.sculpt_color_attributes.first);
  const auto *cb = static_cast<const MultiresColorAttribute *>(child.sculpt_color_attributes.first);
  for (; ca && cb; ca = ca->next, cb = cb->next) {
    if (ca == cb || std::strcmp(ca->name, cb->name) != 0 ||
        !color_equal(ca->grids, ca->grids_num, ca->level, cb->grids, cb->grids_num, cb->level))
      return false;
  }

  const auto *fa = source.sculpt_face_set_grids;
  const auto *fb = child.sculpt_face_set_grids;
  if (source.sculpt_face_set_level != child.sculpt_face_set_level || bool(fa) != bool(fb))
    return false;
  if (fa) {
    if (fa == fb || source.sculpt_face_set_grids_num != source_mesh.corners_num ||
        child.sculpt_face_set_grids_num != child_mesh.corners_num)
      return false;
    for (int g = 0; g < child_mesh.corners_num; g++) {
      const auto &a = fa[mapping[g]], &b = fb[g];
      if (a.level != b.level || a.totid != b.totid || a.totid < 0 ||
          a.storage_version != b.storage_version || a.uniform_id != b.uniform_id ||
          !page_equal(a.ids, b.ids, size_t(a.totid) * sizeof(int)))
        return false;
    }
  }
  else if (source.sculpt_face_set_grids_num || child.sculpt_face_set_grids_num) {
    return false;
  }
  return true;
}
catch (...) {
  return false;
}

bool separate_channel_subset_matches(const Mesh &source_mesh,
                                     const MultiresModifierData &source,
                                     const Mesh &child_mesh,
                                     const MultiresModifierData &child)
{
  return separate_channel_subset_matches_impl(source_mesh, source, child_mesh, child, nullptr);
}

bool separate_retained_channel_subset_matches(
    const Mesh &source_mesh, const MultiresModifierData &source,
    const Mesh &child_mesh, const MultiresModifierData &child,
    const multires_layer_residual::SeparateAllocationLedger &ledger)
{
  return separate_channel_subset_matches_impl(source_mesh, source, child_mesh, child, &ledger);
}

/* F3B: exact displacement comparison between independently rebased
 * candidates in the same final corner order. No materialization or hashing. */
bool separate_rebased_payload_equal(
    const Mesh &reference_mesh, const MultiresModifierData &reference,
    const Mesh &candidate_mesh, const MultiresModifierData &candidate)
try {
  if (reference_mesh.corners_num <= 0 ||
      reference_mesh.corners_num != candidate_mesh.corners_num ||
      reference.totlvl != candidate.totlvl ||
      reference.sculpt_corner_ids_num != reference_mesh.corners_num ||
      candidate.sculpt_corner_ids_num != candidate_mesh.corners_num ||
      !reference.sculpt_corner_ids || !candidate.sculpt_corner_ids ||
      MEM_allocN_len(reference.sculpt_corner_ids) / sizeof(int) <
          size_t(reference_mesh.corners_num) ||
      MEM_allocN_len(candidate.sculpt_corner_ids) / sizeof(int) <
          size_t(candidate_mesh.corners_num) ||
      std::memcmp(reference.sculpt_corner_ids, candidate.sculpt_corner_ids,
                  size_t(reference_mesh.corners_num) * sizeof(int)) != 0) return false;
  const auto a = inspect_storage(reference, reference_mesh, true);
  const auto b = inspect_storage(candidate, candidate_mesh, true);
  if (a.rejected || b.rejected || a.binding != multires_owner::Binding::Matched ||
      b.binding != multires_owner::Binding::Matched) return false;
  const auto equal = [](const MDisps *x, const MDisps *y, int count) {
    if (!x || !y || MEM_allocN_len(x) / sizeof(MDisps) < size_t(count) ||
        MEM_allocN_len(y) / sizeof(MDisps) < size_t(count)) return false;
    for (int i = 0; i < count; ++i) {
      if (x[i].level != y[i].level || x[i].totdisp != y[i].totdisp ||
          x[i].totdisp < 0 || bool(x[i].disps) != bool(y[i].disps)) return false;
      if (!x[i].disps) continue;
      const size_t n = size_t(x[i].totdisp);
      if (MEM_allocN_len(x[i].disps) / sizeof(float[3]) < n ||
          MEM_allocN_len(y[i].disps) / sizeof(float[3]) < n ||
          std::memcmp(x[i].disps, y[i].disps, n * sizeof(float[3])) != 0) return false;
    }
    return true;
  };
  const int count = reference_mesh.corners_num;
  if (!equal(static_cast<const MDisps *>(CustomData_get_layer(&reference_mesh.corner_data, CD_MDISPS)),
             static_cast<const MDisps *>(CustomData_get_layer(&candidate_mesh.corner_data, CD_MDISPS)),
             count)) return false;
  const auto *x = static_cast<const MultiresSculptLayer *>(reference.sculpt_layers.first);
  const auto *y = static_cast<const MultiresSculptLayer *>(candidate.sculpt_layers.first);
  for (; x && y; x = x->next, y = y->next) {
    if (x->sculpt_uid != y->sculpt_uid || x->grids_num != count ||
        y->grids_num != count || !equal(x->disps, y->disps, count)) return false;
  }
  return !x && !y;
}
catch (...) {
  return false;
}

bool separate_correction_storage_plan(
    const MultiresModifierData &source,
    const Mesh &mesh,
    const std::vector<int> &first,
    const std::vector<int> &second,
    std::vector<multires_layer_residual::SeparateLayerPlan> &out)
try
{
  namespace storage = multires_layer_residual;
  const int level = source.totlvl;
  if (level < 1 || level > 13 || mesh.corners_num <= 0 ||
      !source.sculpt_corner_ids || source.sculpt_corner_ids_num != mesh.corners_num ||
      MEM_allocN_len(source.sculpt_corner_ids) < size_t(mesh.corners_num) * sizeof(int))
  {
    return false;
  }
  const int side = subdiv::grid_size_from_level(level);
  const int area = side * side;
  const auto inventory = inspect_storage(source, mesh, true);
  if (inventory.rejected || inventory.binding != multires_owner::Binding::Matched) {
    return false;
  }
  std::vector<int> original(source.sculpt_corner_ids,
                            source.sculpt_corner_ids + source.sculpt_corner_ids_num);
  std::vector<int> sorted_original(original), sorted_first(first), sorted_second(second);
  if (!storage::separate_corner_partition_valid(sorted_original, sorted_first, sorted_second)) {
    return false;
  }
  std::unordered_map<int, int> corner_grid;
  corner_grid.reserve(original.size());
  for (int corner = 0; corner < mesh.corners_num; corner++) {
    corner_grid.emplace(original[corner], corner);
  }
  std::vector<int> uids;
  for (const MultiresSculptLayer &layer : source.sculpt_layers) {
    uids.push_back(layer.sculpt_uid);
    if (layer.base_deltas || layer.base_verts_num || !std::isfinite(layer.strength)) {
      return false;
    }
  }
  if (!storage::inspect_ids(uids, source.sculpt_layer_uid_high_water).valid) {
    return false;
  }
  const auto *base = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  if (!base || MEM_allocN_len(base) < size_t(mesh.corners_num) * sizeof(MDisps)) {
    return false;
  }
  const Span<int> grid_to_face = mesh.corner_to_face_map();
  const auto faces = mesh.faces();
  if (grid_to_face.size() != mesh.corners_num) {
    return false;
  }
  const auto bits = [](const float *value) {
    storage::Bits result{};
    std::memcpy(result.data(), value, sizeof(float[3]));
    return result;
  };
  std::vector<storage::SeparateLayerPlan> candidate;
  int axis_owners = 0, low_count = 0;
  for (const MultiresSculptLayer &layer : source.sculpt_layers) {
    if (!correction_stage_present(layer)) {
      continue;
    }
    if (!axis_stage_valid(layer) || !residual_stage_valid(layer) || layer.sculpt_uid <= 0 ||
        layer.level != level || layer.grids_num != mesh.corners_num || !layer.disps ||
        MEM_allocN_len(layer.disps) < size_t(mesh.corners_num) * sizeof(MDisps))
    {
      return false;
    }
    axis_owners += axis_stage_present(layer);
    low_count += layer.residual_stage_num;
    if (axis_owners > 1 || low_count > 512) {
      return false;
    }
    storage::CorrectionState prior;
    for (int i = 0; i < layer.axis_stage_num; i++) {
      const auto &record = layer.axis_stage[i];
      uint32_t tangent;
      std::memcpy(&tangent, &record.tangent_z, sizeof(tangent));
      prior.axis.push_back({layer.sculpt_uid, record.corner_id, level,
                            uint32_t(record.sample), bits(record.high), tangent});
    }
    for (int i = 0; i < layer.residual_stage_num; i++) {
      const auto &record = layer.residual_stage[i];
      prior.low.push_back({layer.sculpt_uid, record.corner_id, level,
                           uint32_t(record.sample), bits(record.high), bits(record.low)});
    }
    const auto resolve = [&](const auto &record) {
      const auto found = corner_grid.find(record.corner_id);
      if (found == corner_grid.end() || record.sample >= uint32_t(area)) {
        return false;
      }
      const int corner = found->second;
      const int face = grid_to_face[corner];
      if (!faces.index_range().contains(face) || faces[face].size() != 4 ||
          !faces[face].contains(corner))
      {
        return false;
      }
      const MDisps &grid = layer.disps[corner];
      const MDisps &native = base[corner];
      return grid.level == level && native.level == level &&
             grid.totdisp == area && native.totdisp == area &&
             grid.disps && native.disps &&
             MEM_allocN_len(grid.disps) >= size_t(area) * sizeof(float[3]) &&
             MEM_allocN_len(native.disps) >= size_t(area) * sizeof(float[3]) &&
             bits(grid.disps[record.sample]) == record.expected_high;
    };
    storage::SeparateLayerPlan entry;
    entry.uid = layer.sculpt_uid;
    if (!storage::plan_separate_corrections(
            prior, entry.uid, level, sorted_original, sorted_first, sorted_second,
            resolve, [](bool, const auto &) { return false; }, entry.split))
    {
      return false;
    }
    candidate.push_back(std::move(entry));
  }
  out.swap(candidate);
  return true;
}
catch (...) {
  return false;
}

static bool remap_surviving_corners_preflight(const MultiresModifierData &mmd,
                            const int old_corners_num,
                            const Span<int> new_to_old)
{
  if (!NativeLayerHighRuntime::legacy_stack_write_allowed(mmd.sculpt_layers) ||
      correction_stage_present(mmd) || old_corners_num < 0 ||
      new_to_old.size() > INT_MAX || mmd.totlvl < 1 || mmd.totlvl > 13)
  {
    return false;
  }
  /* A copied/interpolated edit-mesh index is not proof of a surviving corner.
   * Require a one-to-one map so duplicated faces cannot silently inherit detail. */
  Array<bool> used(old_corners_num, false);
  for (const int old_corner : new_to_old) {
    if (old_corner < -1 || old_corner >= old_corners_num) {
      return false;
    }
    if (old_corner >= 0) {
      if (used[old_corner]) {
        return false;
      }
      used[old_corner] = true;
    }
  }
  const int side = subdiv::grid_size_from_level(mmd.totlvl);
  const int area = side * side;
  /* Validate all companion storage before publishing any layer changes. */
  for (const MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
    if (attribute.grids && (attribute.grids_num != old_corners_num ||
                            attribute.level < 1 || attribute.level > 13)) {
      return false;
    }
  }
  if (mmd.sculpt_color_grids &&
      (mmd.sculpt_color_grids_num != old_corners_num ||
       mmd.sculpt_color_level < 1 || mmd.sculpt_color_level > 13))
  {
    return false;
  }
  /* Empty color descriptors are intentionally zeroed for new corners.
   * Materialized grids must match their owner's level and sample count. */
  const auto color_layout_valid = [&](const MultiresColorGrid *grids, const int level) {
    if (!grids) {
      return true;
    }
    for (int corner = 0; corner < old_corners_num; corner++) {
      const MultiresColorGrid &grid = grids[corner];
      if (!multires_domain::color_descriptor_valid(
              level, grid.level, grid.totcolor, grid.colors != nullptr)) {
        return false;
      }
    }
    return true;
  };
  if (!color_layout_valid(mmd.sculpt_color_grids, mmd.sculpt_color_level)) {
    return false;
  }
  for (const MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
    if (!color_layout_valid(attribute.grids, attribute.level)) {
      return false;
    }
  }
  if (!faceset_remap_descriptors_valid(mmd, old_corners_num) ||
      faceset_remap_orientation_unproven(mmd)) {
    return false;
  }
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.level != mmd.totlvl || layer.grids_num != old_corners_num ||
        (old_corners_num > 0 && layer.disps == nullptr))
    {
      return false;
    }
    for (const int old_corner : new_to_old) {
      if (old_corner < 0) {
        continue;
      }
      const MDisps &grid = layer.disps[old_corner];
      if (grid.level != layer.level || grid.totdisp != area) {
        return false;
      }
    }
  }
  /* Account for descriptor staging only; surviving high-resolution payloads
   * are transferred, not copied. No arbitrary cap on valid topology edits. */
  multires_transaction::Plan staging(std::numeric_limits<std::size_t>::max());
  const std::size_t count = std::size_t(new_to_old.size());
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    (void)layer;
    if (!staging.reserve(count, sizeof(MDisps))) {
      return false;
    }
  }
  for (const MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
    if (attribute.grids && !staging.reserve(count, sizeof(MultiresColorGrid))) {
      return false;
    }
  }
  if ((mmd.sculpt_color_grids && !staging.reserve(count, sizeof(MultiresColorGrid))) ||
      (mmd.sculpt_face_set_grids && !staging.reserve(count, sizeof(MultiresFaceSetGrid))) ||
      !staging.seal(true))
  {
    return false;
  }
  return true;
}

static bool remap_surviving_corners_prevalidated(MultiresModifierData &mmd,
                                                const Span<int> new_to_old)
{
  if (!NativeLayerHighRuntime::legacy_stack_write_allowed(mmd.sculpt_layers)) {
    return false;
  }
  const int side = subdiv::grid_size_from_level(mmd.totlvl);
  const int area = side * side;
  /* Raw directory allocations remain individually owned until the
   * complete staging phase has succeeded. Directory deleters never walk
   * copied payload pointers. A failed stage leaves the old graph untouched. */
  using MDispsOwner = std::unique_ptr<MDisps, void (*)(MDisps *)>;
  using ColorOwner = std::unique_ptr<MultiresColorGrid, void (*)(MultiresColorGrid *)>;
  using FaceSetOwner = std::unique_ptr<MultiresFaceSetGrid, void (*)(MultiresFaceSetGrid *)>;
  const auto free_disps = [](MDisps *p) { MEM_delete(p); };
  const auto free_color = [](MultiresColorGrid *p) { MEM_delete(p); };
  const auto free_facesets = [](MultiresFaceSetGrid *p) { MEM_delete(p); };
  std::vector<MDispsOwner> staged_layers;
  std::vector<ColorOwner> staged_attributes;
  ColorOwner staged_color(nullptr, free_color);
  FaceSetOwner staged_facesets(nullptr, free_facesets);
  try {
    staged_layers.reserve(mmd.sculpt_layers.count());
    staged_attributes.reserve(mmd.sculpt_color_attributes.count());
    for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
      (void)layer;
      MDispsOwner next(new_to_old.is_empty() ? nullptr :
          MEM_new_array_zeroed<MDisps>(new_to_old.size(), "remapped sculpt layer grids"), free_disps);
      staged_layers.push_back(std::move(next));
    }
    for (const MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
      if (attribute.grids) {
        ColorOwner next(new_to_old.is_empty() ? nullptr :
            MEM_new_array_zeroed<MultiresColorGrid>(new_to_old.size(), "remapped Paint attribute"), free_color);
        staged_attributes.push_back(std::move(next));
      }
    }
    staged_color.reset(!mmd.sculpt_color_grids || new_to_old.is_empty() ? nullptr :
        MEM_new_array_zeroed<MultiresColorGrid>(new_to_old.size(), "remapped polypaint grids"));
    staged_facesets.reset(!mmd.sculpt_face_set_grids || new_to_old.is_empty() ? nullptr :
        MEM_new_array<MultiresFaceSetGrid>(new_to_old.size(), "remapped multires face set grids"));
  }
  catch (...) {
    return false;
  }
  int layer_index = 0;
  int attribute_index = 0;
  weight_hot_delta_cache_invalidate();
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    MDisps *remapped = staged_layers[layer_index].get();
    for (const int new_corner : new_to_old.index_range()) {
      MDisps &dst = remapped[new_corner];
      dst.level = layer.level;
      dst.totdisp = area;
      const int old_corner = new_to_old[new_corner];
      if (old_corner >= 0) {
        /* Transfer ownership, including implicit zero grids, without duplicating high-res
         * payloads. The one-to-one map above ensures each payload is moved only once. */
        resident_high::legacy_transfer_descriptor(dst, layer.disps[old_corner]);
      }
    }
    /* free_layer() also frees L0 deltas; those were remapped separately and must survive. */
    float (*base_deltas)[3] = layer.base_deltas;
    const int base_verts_num = layer.base_verts_num;
    layer.base_deltas = nullptr;
    free_layer(layer);
    layer.base_deltas = base_deltas;
    layer.base_verts_num = base_verts_num;
    layer.disps = staged_layers[layer_index++].release();
    layer.grids_num = int(new_to_old.size());
  }
  if (mmd.sculpt_color_grids) {
    const int stored_level = mmd.sculpt_color_level;
    MultiresColorGrid *remapped = staged_color.get();
    for (const int new_corner : new_to_old.index_range()) {
      const int old_corner = new_to_old[new_corner];
      if (old_corner >= 0) {
        remapped[new_corner] = mmd.sculpt_color_grids[old_corner];
        mmd.sculpt_color_grids[old_corner] = {};
      }
    }
    polypaint_clear(mmd);
    mmd.sculpt_color_grids = staged_color.release();
    mmd.sculpt_color_grids_num = int(new_to_old.size());
    mmd.sculpt_color_level = stored_level;
  }
  for (MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
    if (!attribute.grids) {
      continue;
    }
    MultiresColorGrid *remapped = staged_attributes[attribute_index].get();
    for (const int new_corner : new_to_old.index_range()) {
      const int old_corner = new_to_old[new_corner];
      if (old_corner >= 0) {
        remapped[new_corner] = attribute.grids[old_corner];
        attribute.grids[old_corner] = {};
      }
    }
    for (int i = 0; i < attribute.grids_num; i++) {
      MEM_SAFE_DELETE(attribute.grids[i].colors);
    }
    MEM_delete(attribute.grids);
    attribute.grids = staged_attributes[attribute_index++].release();
    attribute.grids_num = int(new_to_old.size());
  }
  if (mmd.sculpt_face_set_grids) {
    MultiresFaceSetGrid *remapped = staged_facesets.get();
    for (const int new_corner : new_to_old.index_range()) {
      const int old_corner = new_to_old[new_corner];
      if (old_corner >= 0) {
        remapped[new_corner] = mmd.sculpt_face_set_grids[old_corner];
        mmd.sculpt_face_set_grids[old_corner] = {};
      }
      else {
        remapped[new_corner].level = mmd.sculpt_face_set_level;
        remapped[new_corner].uniform_id = 1;
      }
    }
    const int stored_level = mmd.sculpt_face_set_level;
    faceset_clear(mmd);
    mmd.sculpt_face_set_grids = staged_facesets.release();
    mmd.sculpt_face_set_grids_num = int(new_to_old.size());
    mmd.sculpt_face_set_level = stored_level;
  }
  mmd.sculpt_layer_recording = 0;
  corner_storage_binding_clear(mmd);
  return true;
}

/* SEP09G6: ownership of these private companions comes exclusively from
 * allocation sites. Read only registered nodes and directories. Unlike the
 * ordinary clear path, an invalid graph is never used as a destruction plan. */
static bool separate_collect_modifier_ledger_graph(
    const MultiresModifierData &mmd,
    const multires_layer_residual::SeparateAllocationLedger &ledger,
    multires_layer_residual::SeparateOwnedPages &seen,
    const bool allow_managed_high = false)
{
  const auto add = [&](const void *p) {
    return !p || (ledger.contains(p) && seen.add(p));
  };
  /* F5-C04-A: only HIGH displacement slots may refer to a retained
   * managed page. All other allocations must remain private. A single
   * census across both children still rejects duplicate addresses. */
  const auto add_high = [&](const MDisps &g) {
    if (!g.disps || ledger.contains(g.disps)) return add(g.disps);
    return allow_managed_high && ledger.contains_shared(g.disps) &&
           resident_high::layout_valid(g) &&
           MEM_allocN_len(g.disps) / sizeof(float[3]) >= size_t(g.totdisp) &&
           seen.add(g.disps);
  };
  const auto directory = [&](const auto *p, const int count, const auto &visit) {
    if (count < 0 || bool(p) != (count > 0) || !add(p)) return false;
    if (!p) return true;
    if (MEM_allocN_len(p) / sizeof(*p) < size_t(count)) return false;
    for (int i = 0; i < count; i++) {
      if (!visit(p[i])) return false;
    }
    return true;
  };
  const auto colors = [&](const auto *p, const int n) {
    return directory(p, n, [&](const MultiresColorGrid &g) { return add(g.colors); });
  };
  if (!directory(mmd.sculpt_corner_ids, mmd.sculpt_corner_ids_num, [](int) { return true; }) ||
      !colors(mmd.sculpt_color_grids, mmd.sculpt_color_grids_num) ||
      !directory(mmd.sculpt_face_set_grids, mmd.sculpt_face_set_grids_num,
                 [&](const MultiresFaceSetGrid &g) { return add(g.ids); }))
  {
    return false;
  }
  const MultiresSculptLayer *previous = nullptr;
  for (auto *layer = static_cast<const MultiresSculptLayer *>(mmd.sculpt_layers.first);
       layer; layer = layer->next)
  {
    if (!add(layer) || MEM_allocN_len(layer) < sizeof(*layer) || layer->prev != previous ||
        !add(layer->base_deltas) || !add(layer->axis_stage) || !add(layer->residual_stage) ||
        !directory(layer->disps, layer->grids_num,
                   [&](const MDisps &g) { return add_high(g) && add(g.hidden); }))
    {
      return false;
    }
    previous = layer;
  }
  if (previous != mmd.sculpt_layers.last) return false;
  const MultiresColorAttribute *previous_color = nullptr;
  for (auto *attribute = static_cast<const MultiresColorAttribute *>(mmd.sculpt_color_attributes.first);
       attribute; attribute = attribute->next)
  {
    if (!add(attribute) || MEM_allocN_len(attribute) < sizeof(*attribute) ||
        attribute->prev != previous_color || !colors(attribute->grids, attribute->grids_num))
    {
      return false;
    }
    previous_color = attribute;
  }
  return previous_color == mmd.sculpt_color_attributes.last;
}

/* Detached managed census only. Not a publication authorization: legacy
 * handoff and remap must continue to use the private-only witness. */
bool separate_managed_pair_provenance_valid(
    const MultiresModifierData &first,
    const MultiresModifierData &second,
    const multires_layer_residual::SeparateAllocationLedger &ledger)
{
  multires_layer_residual::SeparateOwnedPages seen;
  return &first != &second &&
         separate_collect_modifier_ledger_graph(first, ledger, seen, true) &&
         separate_collect_modifier_ledger_graph(second, ledger, seen, true) &&
         seen.size() == ledger.size() + ledger.shared_size();
}

/* Detached end-to-end diagnostic. Runtime owners never escape this scope. */
bool separate_mixed_runtime_probe(
    MultiresModifierData &first, MultiresModifierData &second,
    multires_layer_residual::SeparateAllocationLedger &ledger,
    const multires_layer_residual::SeparateOwnedPages &protected_pages)
try {
  if (!separate_managed_pair_provenance_valid(first, second, ledger)) return false;
  std::vector<MultiresSculptLayer *> layers;
  for (auto *modifier : {&first, &second}) {
    for (auto *layer = static_cast<MultiresSculptLayer *>(modifier->sculpt_layers.first);
         layer; layer = layer->next) {
      if (layer->disps && layer->grids_num > 0) layers.push_back(layer);
    }
  }
  NativeLayerHighRuntime::MixedSeparateDiscardScope<
      multires_layer_residual::SeparateAllocationLedger> scope(ledger);
  if (!scope.adopt(layers, protected_pages)) return false;
  bool valid = ledger.shared_size() == 0;
  for (const auto *layer : layers) {
    valid = valid && NativeLayerHighRuntime::writable_binding(*layer) &&
            !NativeLayerHighRuntime::legacy_write_allowed(*layer);
  }
  if (!scope.discard()) std::terminate();
  return valid && separate_managed_pair_provenance_valid(first, second, ledger);
}
catch (...) {
  return false;
}

bool separate_modifier_pair_provenance_valid(
    const MultiresModifierData &first,
    const MultiresModifierData &second,
    const multires_layer_residual::SeparateAllocationLedger &ledger)
{
  multires_layer_residual::SeparateOwnedPages seen;
  return &first != &second && separate_collect_modifier_ledger_graph(first, ledger, seen) &&
         separate_collect_modifier_ledger_graph(second, ledger, seen) && seen.size() == ledger.size();
}

template<typename T>
static T *separate_track_new(T *address,
                             multires_layer_residual::SeparateAllocationLedger &ledger,
                             const multires_layer_residual::SeparateOwnedPages &protected_pages)
{
  if (!address || protected_pages.contains(address) || ledger.contains(address)) {
    throw std::bad_alloc();
  }
  const auto release = [](void *p) noexcept { MEM_delete(static_cast<T *>(p)); };
  if (!ledger.track_fresh(address, release, protected_pages)) {
    release(address); /* Proven fresh, not an already registered/protected pointer. */
    throw std::bad_alloc();
  }
  return address;
}

/* Exact subset only: the preceding no-discard admission guarantees every
 * materialized page is retained. Stage each final-order directory, then retire
 * its old raw directory. The same ledger continues to own all pages,
 * both old and newly allocated directories on interruption, and list nodes.
 * Never invoke recursive layer/color/Face Set clear on this graph. */
static bool remap_separate_corners_tracked(
    MultiresModifierData &mmd,
    const Span<int> new_to_old,
    multires_layer_residual::SeparateAllocationLedger &ledger,
    const multires_layer_residual::SeparateOwnedPages &protected_pages)
try
{
  multires_layer_residual::SeparateOwnedPages seen;
  if (!NativeLayerHighRuntime::legacy_stack_write_allowed(mmd.sculpt_layers) ||
      new_to_old.is_empty() || !separate_collect_modifier_ledger_graph(mmd, ledger, seen)) {
    return false;
  }
  size_t fail_after = 0;
  if (const char *fault = std::getenv("BLENDER_MULTIRES_SEPARATE_REMAP_FAIL_AFTER")) {
    char *end = nullptr;
    const long count = std::strtol(fault, &end, 10);
    if (end == fault || *end != '\0' || count < 1 || count > 1000000) return false;
    fail_after = size_t(count);
  }
  size_t staged_count = 0;
  const auto stage = [&](const auto *old, const char *name) {
    using Grid = std::remove_cv_t<std::remove_pointer_t<decltype(old)>>;
    if (!old) return static_cast<Grid *>(nullptr);
    Grid *next = separate_track_new(MEM_new_array<Grid>(new_to_old.size(), name),
                                    ledger, protected_pages);
    if (++staged_count == fail_after) {
      std::fprintf(stderr, "[BSE_SEPARATE] remap_fault_after=%zu publish=0\n", staged_count);
      throw std::bad_alloc();
    }
    for (const int corner : new_to_old.index_range()) {
      next[corner] = old[new_to_old[corner]];
    }
    return next;
  };
  /* F5-B: this graph is disposable and the ledger is the sole cleanup
   * authority. Replace each directory immediately after staging it, rather
   * than retaining every old and new directory until the end. On any fault
   * the caller must discard both children; no live owner is modified. */
  weight_hot_delta_cache_invalidate();
  const auto replace = [&](auto *&directory, int &count, const char *name) {
    auto *old = directory;
    auto *next = stage(old, name);
    directory = next;
    count = next ? int(new_to_old.size()) : 0;
    return !old || ledger.dispose(old);
  };
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (!replace(layer.disps, layer.grids_num, "Separate tracked High directory")) return false;
  }
  for (MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
    if (attribute.grids &&
        !replace(attribute.grids, attribute.grids_num, "Separate tracked color directory")) {
      return false;
    }
  }
  if (!replace(mmd.sculpt_color_grids, mmd.sculpt_color_grids_num,
               "Separate tracked active color directory") ||
      !replace(mmd.sculpt_face_set_grids, mmd.sculpt_face_set_grids_num,
               "Separate tracked Face Set directory")) {
    return false;
  }
  if (!ledger.dispose(mmd.sculpt_corner_ids)) return false;
  mmd.sculpt_corner_ids = nullptr;
  mmd.sculpt_corner_ids_num = 0;
  mmd.sculpt_layer_recording = 0;
  return true;
}
catch (...) {
  /* The caller abandons this detached candidate pair. All allocations,
   * even directories never attached to a descriptor, remain journaled. */
  return false;
}

bool remap_surviving_corners(MultiresModifierData &mmd,
                            const int old_corners_num,
                            const Span<int> new_to_old)
{
  if (!remap_surviving_corners_preflight(mmd, old_corners_num, new_to_old)) {
    return false;
  }
  return remap_surviving_corners_prevalidated(mmd, new_to_old);
}


/* A mesh system property survives BMesh replacement, including deleting all vertices.
 * It is a high-water mark, not a grid index. Older full memfile states restore it
 * together with their modifier data; Edit snapshots cannot accidentally recycle it. */
static constexpr char corner_counter_property[] = "sculpt_layer_corner_id_counter";

static int corner_id_counter(Mesh &mesh)
{
  IDProperty *property = IDP_GetPropertyFromGroup_null(
      IDP_ID_system_properties_get(&mesh.id), corner_counter_property);
  if (!property) {
    return 0;
  }
  return property->type == IDP_INT ? std::max(0, IDP_int_get(property)) : -1;
}

static void corner_id_counter_set(Mesh &mesh, const int value)
{
  IDProperty *group = IDP_ID_system_properties_ensure(&mesh.id);
  IDProperty *property = IDP_GetPropertyFromGroup_null(group, corner_counter_property);
  if (!property) {
    IDP_AddToGroup(group, IDP_NewInt(value, corner_counter_property));
  }
  else {
    IDP_int_set(property, std::max(IDP_int_get(property), value));
  }
}

/* TOPOLOGY_COMPANIONS_B11_V01: include inactive Polypaint masters too. */
bool has_persistent_companions(const MultiresModifierData &mmd)
{
  return !mmd.sculpt_layers.is_empty() || mmd.sculpt_color_grids ||
         !mmd.sculpt_color_attributes.is_empty() || mmd.sculpt_face_set_grids ||
         mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num != 0;
}

void ensure_corner_ids(MultiresModifierData &mmd, Mesh &mesh)
{
  if (!has_persistent_companions(mmd)) {
    return;
  }
  /* An existing attribute belongs to the current topology. Keep it until a
   * mismatch is consumed by remap_after_topology_edit(). */
  if (mesh.attributes().contains(corner_id_attribute)) {
    return;
  }
  int stored_corners = 0;
  if (!mmd.sculpt_layers.is_empty()) {
    stored_corners = static_cast<const MultiresSculptLayer *>(mmd.sculpt_layers.first)->grids_num;
  }
  else if (mmd.sculpt_face_set_grids) {
    stored_corners = mmd.sculpt_face_set_grids_num;
  }
  else if (mmd.sculpt_color_grids) {
    stored_corners = mmd.sculpt_color_grids_num;
  }
  else {
    stored_corners = mesh.corners_num;
    for (const MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
      if (attribute.grids) {
        stored_corners = attribute.grids_num;
        break;
      }
    }
  }
  if (stored_corners != mesh.corners_num) {
    return;
  }
  const int id_base = corner_id_counter(mesh);
  if (id_base < 0 || id_base > INT_MAX - mesh.corners_num) {
    return;
  }
  SpanAttributeWriter<int> ids = mesh.attributes_for_write().lookup_or_add_for_write_span<int>(
      corner_id_attribute, AttrDomain::Corner);
  for (const int corner : ids.span.index_range()) {
    ids.span[corner] = id_base + corner + 1;
  }
  corner_id_counter_set(mesh, id_base + mesh.corners_num);
  if (mmd.totlvl > 0) {
    corner_storage_binding_set(mmd, ids.span);
  }
  ids.finish();
  SpanAttributeWriter<int> previous = mesh.attributes_for_write().lookup_or_add_for_write_span<int>(
      corner_prev_attribute, AttrDomain::Corner);
  SpanAttributeWriter<int> next = mesh.attributes_for_write().lookup_or_add_for_write_span<int>(
      corner_next_attribute, AttrDomain::Corner);
  SpanAttributeWriter<int> sizes = mesh.attributes_for_write().lookup_or_add_for_write_span<int>(
      corner_face_size_attribute, AttrDomain::Corner);
  const OffsetIndices faces = mesh.faces();
  for (const int face_i : faces.index_range()) {
    const IndexRange face = faces[face_i];
    for (const int corner : face) {
      previous.span[corner] = id_base + (corner == face.start() ? face.last() : corner - 1) + 1;
      next.span[corner] = id_base + (corner == face.last() ? face.start() : corner + 1) + 1;
      sizes.span[corner] = face.size();
    }
  }
  previous.finish();
  next.finish();
  sizes.finish();
}

bool prepare_l0_subdivision_corner_binding(const MultiresModifierData &mmd,
                                           Mesh &mesh,
                                           MultiresModifierData &staged)
{
  if (mmd.totlvl != 0 || mesh.corners_num <= 0 ||
      !compatible(mmd, mesh) || staged.sculpt_corner_ids || staged.sculpt_corner_ids_num != 0 ||
      (mmd.sculpt_color_grids && !polypaint_resample_validate(mmd, mesh.corners_num)) ||
      (mmd.sculpt_face_set_grids && !faceset_master_valid(mmd, mesh.corners_num))) {
    return false;
  }
  for (const MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
    if (attribute.grids) {
      MultiresModifierData view{};
      view.sculpt_color_grids = attribute.grids;
      view.sculpt_color_grids_num = attribute.grids_num;
      view.sculpt_color_level = attribute.level;
      if (!polypaint_resample_validate(view, mesh.corners_num)) {
        return false;
      }
    }
  }
  const auto valid_meta = [&](const StringRef name) {
    const auto metadata = mesh.attributes().lookup_meta_data(name);
    return metadata && metadata->domain == AttrDomain::Corner &&
           metadata->data_type == cpp_type_to_attribute_type(CPPType::get<int>());
  };
  if (mesh.attributes().contains(corner_id_attribute)) {
    if (!valid_meta(corner_id_attribute)) {
      return false;
    }
    const AttributeReader<int> reader = mesh.attributes().lookup<int>(corner_id_attribute,
                                                                    AttrDomain::Corner);
    if (!reader) {
      return false;
    }
    const VArraySpan<int> ids(reader.varray);
    if (ids.size() != mesh.corners_num || !corner_storage_ids_valid(ids)) {
      return false;
    }
    if (mmd.sculpt_corner_ids) {
      if (mmd.sculpt_corner_ids_num != mesh.corners_num ||
          MEM_allocN_len(mmd.sculpt_corner_ids) < size_t(mesh.corners_num) * sizeof(int) ||
          !std::equal(ids.begin(), ids.end(), mmd.sculpt_corner_ids)) {
        return false;
      }
    }
    else if (mmd.sculpt_corner_ids_num != 0) {
      return false;
    }
    corner_storage_binding_set(staged, ids);
    return true;
  }
  /* A missing identity cannot reconstruct a retained explicit HR binding. */
  if (mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num != 0) {
    return false;
  }
  const int id_base = corner_id_counter(mesh);
  if (id_base < 0 || id_base > INT_MAX - mesh.corners_num) {
    return false;
  }
  /* Acquire every writer before modifying any attribute. Existing companion
   * metadata is accepted only in its exact storage domain/type. */
  const bool had_prev = mesh.attributes().contains(corner_prev_attribute);
  const bool had_next = mesh.attributes().contains(corner_next_attribute);
  const bool had_sizes = mesh.attributes().contains(corner_face_size_attribute);
  if ((had_prev && !valid_meta(corner_prev_attribute)) ||
      (had_next && !valid_meta(corner_next_attribute)) ||
      (had_sizes && !valid_meta(corner_face_size_attribute))) {
    return false;
  }
  SpanAttributeWriter<int> ids = mesh.attributes_for_write().lookup_or_add_for_write_span<int>(
      corner_id_attribute, AttrDomain::Corner);
  SpanAttributeWriter<int> previous = mesh.attributes_for_write().lookup_or_add_for_write_span<int>(
      corner_prev_attribute, AttrDomain::Corner);
  SpanAttributeWriter<int> next = mesh.attributes_for_write().lookup_or_add_for_write_span<int>(
      corner_next_attribute, AttrDomain::Corner);
  SpanAttributeWriter<int> sizes = mesh.attributes_for_write().lookup_or_add_for_write_span<int>(
      corner_face_size_attribute, AttrDomain::Corner);
  const auto valid_writer = [&](const SpanAttributeWriter<int> &writer) {
    return writer && writer.domain == AttrDomain::Corner && writer.span.size() == mesh.corners_num;
  };
  if (!valid_writer(ids) || !valid_writer(previous) || !valid_writer(next) || !valid_writer(sizes)) {
    if (ids) ids.finish();
    if (previous) previous.finish();
    if (next) next.finish();
    if (sizes) sizes.finish();
    mesh.attributes_for_write().remove(corner_id_attribute);
    if (!had_prev) mesh.attributes_for_write().remove(corner_prev_attribute);
    if (!had_next) mesh.attributes_for_write().remove(corner_next_attribute);
    if (!had_sizes) mesh.attributes_for_write().remove(corner_face_size_attribute);
    return false;
  }
  for (const int corner : ids.span.index_range()) {
    ids.span[corner] = id_base + corner + 1;
  }
  const OffsetIndices faces = mesh.faces();
  for (const int face_i : faces.index_range()) {
    const IndexRange face = faces[face_i];
    for (const int corner : face) {
      previous.span[corner] = id_base + (corner == face.start() ? face.last() : corner - 1) + 1;
      next.span[corner] = id_base + (corner == face.last() ? face.start() : corner + 1) + 1;
      sizes.span[corner] = face.size();
    }
  }
  corner_storage_binding_set(staged, ids.span);
  ids.finish();
  previous.finish();
  next.finish();
  sizes.finish();
  corner_id_counter_set(mesh, id_base + mesh.corners_num);
  return true;
}

bool bind_initialized_corner_grids(MultiresModifierData &mmd, const Mesh &mesh)
{
  int count;
  if (mmd.totlvl <= 0 || !corner_storage_layout_count(mmd, count) ||
      count != mesh.corners_num) {
    return false;
  }
  const AttributeReader<int> reader = mesh.attributes().lookup<int>(corner_id_attribute,
                                                                  AttrDomain::Corner);
  if (!reader) {
    return false;
  }
  const VArraySpan<int> ids(reader.varray);
  if (ids.size() != mesh.corners_num || !corner_storage_ids_valid(ids)) {
    return false;
  }
  corner_storage_binding_set(mmd, ids);
  return true;
}

/* BMesh owns native Multires interpolation. Keep valid results, even when no Sculpt Layer
 * identity can be recovered. New layer deltas and native base displacement are independent. */

bool remap_after_topology_edit(MultiresModifierData &mmd,
                              Mesh &mesh,
                              BitVector<> *r_reset_corners,
                              const Span<int> old_corner_ids,
                              const bool exact_detached_subset,
                              multires_layer_residual::SeparateAllocationLedger *separate_ledger,
                              const multires_layer_residual::SeparateOwnedPages *protected_pages)
{
  if (!NativeLayerHighRuntime::legacy_stack_write_allowed(mmd.sculpt_layers) ||
      bool(separate_ledger) != bool(protected_pages) || (separate_ledger && !exact_detached_subset)) {
    return false;
  }
  if (separate_ledger) {
    multires_layer_residual::SeparateOwnedPages seen;
    if (!separate_collect_modifier_ledger_graph(mmd, *separate_ledger, seen)) return false;
  }
  if (correction_stage_present(mmd)) return false;
  if (exact_detached_subset && (mmd.totlvl <= 0 || !mmd.sculpt_corner_ids ||
                                !has_persistent_companions(mmd) || mesh.corners_num <= 0 ||
                                (mesh.corners_num > mmd.sculpt_corner_ids_num ||
                                 (mesh.corners_num == mmd.sculpt_corner_ids_num && !separate_ledger)))) {
    return false;
  }
  /* CORNER_STORAGE_REMAP_B10_V02: validate the stored order before any L0,
   * identity, payload or output-bitset writes. Explicit captured old IDs must
   * agree with a binding that already exists; never overwrite stale evidence. */
  if (mmd.totlvl > 0 && has_persistent_companions(mmd)) {
    if (!corner_storage_binding_valid(mmd)) {
      return false;
    }
    if (mmd.sculpt_corner_ids) {
      if (!mesh.attributes().lookup<int>(corner_id_attribute, AttrDomain::Corner)) {
        return false;
      }
      if (!old_corner_ids.is_empty()) {
        if (old_corner_ids.size() != mmd.sculpt_corner_ids_num) {
          return false;
        }
        for (const int i : old_corner_ids.index_range()) {
          if (old_corner_ids[i] != mmd.sculpt_corner_ids[i]) {
            return false;
          }
        }
      }
    }
    else if (old_corner_ids.is_empty()) {
      /* Legacy files have no proof of non-canonical storage order. Canonical
       * migration is safe; non-canonical files use the explicit Edit path. */
      const AttributeReader<int> current_reader = mesh.attributes().lookup<int>(
          corner_id_attribute, AttrDomain::Corner);
      if (current_reader) {
        const VArraySpan<int> current_ids(current_reader.varray);
        if (current_ids.size() != mesh.corners_num) {
          return false;
        }
        for (const int corner : current_ids.index_range()) {
          if (current_ids[corner] != corner + 1) {
            return false;
          }
        }
      }
    }
  }
  if (mmd.sculpt_face_set_grids &&
      (!faceset_remap_descriptors_valid(mmd, mmd.sculpt_face_set_grids_num) ||
       faceset_remap_orientation_unproven(mmd))) {
    return false;
  }
  if (mmd.totlvl == 0) {
    /* Reject incompatible L0 descriptors before publishing cage deltas. */
    for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
      if (layer.disps || layer.grids_num != 0 || layer.level != 0 ||
          !std::isfinite(layer.strength)) {
        return false;
      }
    }
    if (!base_remap_after_topology_edit(mmd, mesh)) {
      return false;
    }
    /* No corner-grid payload exists at L0. The next grid initialization will
     * establish its own association; vertex identities have a separate map. */
    corner_storage_binding_clear(mmd);
    /* L0 descriptors were checked above and cage counts were validated or
     * remapped by base_remap_after_topology_edit. No late refusal. */
    BLI_assert(compatible(mmd, mesh));
    if (r_reset_corners) {
      r_reset_corners->clear();
    }
    return true;
  }
  if (!has_persistent_companions(mmd)) {
    if (!base_remap_after_topology_edit(mmd, mesh)) {
      return false;
    }
    if (r_reset_corners) {
      r_reset_corners->clear();
    }
    return true;
  }
  int old_corners_num = 0;
  if (!mmd.sculpt_layers.is_empty()) {
    old_corners_num = static_cast<const MultiresSculptLayer *>(mmd.sculpt_layers.first)->grids_num;
  }
  else if (mmd.sculpt_face_set_grids) {
    old_corners_num = mmd.sculpt_face_set_grids_num;
  }
  else {
    old_corners_num = mmd.sculpt_corner_ids ? mmd.sculpt_corner_ids_num : mesh.corners_num;
    if (mmd.sculpt_color_grids) {
      old_corners_num = mmd.sculpt_color_grids_num;
    }
    else {
      for (const MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
        if (attribute.grids) {
          old_corners_num = attribute.grids_num;
          break;
        }
      }
    }
  }
  if (old_corners_num < 0 || mmd.totlvl < 1 || mmd.totlvl > 13) {
    return false;
  }
  /* Validate cage remap before identity initialization can modify attributes. */
  BaseDeltaRemapPlan base_plan;
  bool reindex_base = false;
  if (!prepare_base_topology_remap(mmd, mesh, base_plan, reindex_base)) {
    return false;
  }
  /* Missing identity is not evidence of surviving topology. Initialization
   * belongs to the explicit grid creation path, not a topology transaction. */
  if (!mesh.attributes().contains(corner_id_attribute)) {
    return false;
  }
  const AttributeReader<int> ids_reader = mesh.attributes().lookup<int>(corner_id_attribute,
                                                                        AttrDomain::Corner);
  if (!ids_reader) {
    return false;
  }
  const VArraySpan<int> ids(ids_reader.varray);
  if (ids.size() != mesh.corners_num) {
    return false;
  }
  const AttributeReader<int> previous_reader = mesh.attributes().lookup<int>(
      corner_prev_attribute, AttrDomain::Corner);
  const AttributeReader<int> next_reader = mesh.attributes().lookup<int>(
      corner_next_attribute, AttrDomain::Corner);
  const AttributeReader<int> size_reader = mesh.attributes().lookup<int>(
      corner_face_size_attribute, AttrDomain::Corner);
  if (!previous_reader || !next_reader || !size_reader) {
    return false;
  }
  const VArraySpan<int> previous(previous_reader.varray);
  const VArraySpan<int> next(next_reader.varray);
  const VArraySpan<int> sizes(size_reader.varray);
  if (previous.size() != mesh.corners_num || next.size() != mesh.corners_num ||
      sizes.size() != mesh.corners_num)
  {
    return false;
  }
  /* Grid storage follows the OLD mesh array order, not numeric ID order. */
  Array<int> canonical_ids;
  Span<int> storage_ids = old_corner_ids;
  if (storage_ids.is_empty() && mmd.sculpt_corner_ids) {
    storage_ids = Span<int>(mmd.sculpt_corner_ids, mmd.sculpt_corner_ids_num);
  }
  if (storage_ids.is_empty() && old_corners_num > 0) {
    canonical_ids.reinitialize(old_corners_num);
    for (const int i : canonical_ids.index_range()) {
      canonical_ids[i] = i + 1;
    }
    storage_ids = canonical_ids.as_span();
  }
  if (storage_ids.size() != old_corners_num) {
    return false;
  }
  Array<int> counts(old_corners_num, 0);
  Array<int> new_to_old(mesh.corners_num, -1);
  int max_old_id = 0;
  const int high_water_mark = corner_id_counter(mesh);
  if (high_water_mark < 0) {
    return false;
  }
  if (!detail::corner_identity_lookup(storage_ids.data(),
                                     old_corners_num,
                                     ids.data(),
                                     mesh.corners_num,
                                     new_to_old.data(),
                                     counts.data(),
                                     max_old_id))
  {
    return false;
  }
  max_old_id = std::max(max_old_id, high_water_mark);
  const OffsetIndices faces = mesh.faces();
  bool identity = old_corners_num == mesh.corners_num;
  for (const int face_i : faces.index_range()) {
    const IndexRange face = faces[face_i];
    for (const int corner : face) {
      const int id = new_to_old[corner];
      const int prev_corner = corner == face.start() ? face.last() : corner - 1;
      const int next_corner = corner == face.last() ? face.start() : corner + 1;
      /* A retained loop ID alone cannot establish grid orientation after Dissolve, Flip
       * or rebuilding a face. Preserve only an unchanged cyclic neighborhood. */
      if (id >= 0 && id < old_corners_num && counts[id] == 1 &&
          multires_orientation::classify(
              {ids[corner], previous[corner], next[corner], sizes[corner]},
              {ids[corner], ids[prev_corner], ids[next_corner], int(face.size())}) ==
              multires_orientation::Orientation::Unchanged)
      {
        new_to_old[corner] = id;
      }
      else {
        new_to_old[corner] = -1;
      }
      identity &= new_to_old[corner] == corner;
    }
  }
  if (exact_detached_subset) {
    /* Equal-sized private graphs are admitted only when already in final order.
     * Retain the base and metadata checks otherwise performed by the remap path. */
    if (mesh.corners_num == old_corners_num) {
      if (!identity || !separate_ledger || mmd.totlvl < 1 || mmd.totlvl > 13) return false;
      for (const auto &name : {corner_id_attribute, corner_prev_attribute,
                               corner_next_attribute, corner_face_size_attribute}) {
        const auto metadata = mesh.attributes().lookup_meta_data(name);
        if (!metadata || metadata->domain != AttrDomain::Corner ||
            metadata->data_type != cpp_type_to_attribute_type(CPPType::get<int>())) return false;
      }
      const int side = subdiv::grid_size_from_level(mmd.totlvl);
      const MDisps *base = static_cast<const MDisps *>(
          CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
      if (!base) return false;
      for (const int corner : new_to_old.index_range()) {
        if (base[corner].level != mmd.totlvl || base[corner].totdisp != side * side ||
            !base[corner].disps) return false;
      }
    }
    /* The routed clone must not lose any materialized companion page or
     * manufacture an identity during its private remap. This is a stricter
     * admission rule than ordinary topology edits. */
    if (!remap_surviving_corners_preflight(mmd, old_corners_num, new_to_old)) {
      return false;
    }
    for (const int corner : new_to_old.index_range()) {
      const int old = new_to_old[corner];
      if (old < 0 || storage_ids[old] != ids[corner]) {
        return false;
      }
    }
    for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
      if (layer.base_deltas || layer.base_verts_num) return false;
      for (int old = 0; old < old_corners_num; old++) {
        if (!counts[old] && (layer.disps[old].disps || layer.disps[old].hidden)) return false;
      }
    }
    const auto discarded_color_empty = [&](const MultiresColorGrid *grids) {
      if (!grids) return true;
      for (int old = 0; old < old_corners_num; old++) {
        if (!counts[old] && grids[old].colors) return false;
      }
      return true;
    };
    if (!discarded_color_empty(mmd.sculpt_color_grids)) return false;
    for (const MultiresColorAttribute &attribute : mmd.sculpt_color_attributes) {
      if (!discarded_color_empty(attribute.grids)) return false;
    }
    if (mmd.sculpt_face_set_grids) {
      for (int old = 0; old < old_corners_num; old++) {
        if (!counts[old] && mmd.sculpt_face_set_grids[old].ids) return false;
      }
    }
  }
  /* Without a persisted binding or explicit old order, canonical numbering
   * alone cannot prove a topology edit preserved the original payload order. */
  if (!multires_orientation::legacy_remap_allowed(
          mmd.sculpt_corner_ids != nullptr, !old_corner_ids.is_empty(), identity)) {
    return false;
  }
  if (identity) {
    /* Identity mapping still requires valid companion descriptors before publication. */
    if (!exact_detached_subset &&
        !remap_surviving_corners_preflight(mmd, old_corners_num, new_to_old)) {
      return false;
    }
    /* Stage legacy binding before publishing base deltas, even on identity remaps. */
    const bool needs_binding = !mmd.sculpt_corner_ids;
    int *binding = nullptr;
    if (needs_binding && !storage_ids.is_empty()) {
      binding = MEM_new_array<int>(storage_ids.size(), "Multires identity corner binding");
      std::copy(storage_ids.begin(), storage_ids.end(), binding);
    }
    /* Identity HR remap has no grid ownership transfer. Validate and publish
     * the cage identity before installing the staged corner binding. */
    if (reindex_base) {
      const bool existed = mesh.attributes().contains(vertex_id_attribute);
      SpanAttributeWriter<int> ids = mesh.attributes_for_write().lookup_or_add_for_write_span<int>(
          vertex_id_attribute, AttrDomain::Point);
      if (!ids || !multires_transaction::writer_valid(true, ids.domain == AttrDomain::Point, ids.span.size(), mesh.verts_num)) {
        if (ids) {
          ids.finish();
        }
        if (!existed) {
          mesh.attributes_for_write().remove(vertex_id_attribute);
        }
        MEM_SAFE_DELETE(binding);
        return false;
      }
      for (const int vertex : ids.span.index_range()) {
        ids.span[vertex] = vertex + 1;
      }
      ids.finish();
    }
    base_plan.publish();
    if (needs_binding) {
      corner_storage_binding_clear(mmd);
      mmd.sculpt_corner_ids = binding;
      mmd.sculpt_corner_ids_num = int(storage_ids.size());
    }
    if (r_reset_corners) {
      r_reset_corners->clear();
    }
    return true;
  }

  /* Surviving identities stay stable across remaps. Allocate fresh IDs only for
   * new/ambiguous corners; never recycle old array indices as identities. */
  int new_ids_num = 0;
  for (const int old_corner : new_to_old) {
    new_ids_num += old_corner < 0;
  }
  if (max_old_id > INT_MAX - new_ids_num) {
    return false;
  }
  Array<int> stable_ids(mesh.corners_num);
  int next_id = max_old_id;
  for (const int corner : new_to_old.index_range()) {
    stable_ids[corner] = new_to_old[corner] >= 0 ? storage_ids[new_to_old[corner]] : ++next_id;
  }

  /* Stage the binding in RAII storage before transferring any grid ownership.
   * Publish by ownership transfer, without allocating after companion publication. */
  struct StagedBinding {
    int *data = nullptr;
    bool journal_owned = false;
    ~StagedBinding()
    {
      if (data && !journal_owned) {
        MEM_delete(data);
      }
    }
  } staged_binding;
  if (!stable_ids.is_empty()) {
    if (separate_ledger) {
      try {
        staged_binding.data = separate_track_new(
            MEM_new_array<int>(stable_ids.size(), "Separate tracked corner binding"),
            *separate_ledger, *protected_pages);
        staged_binding.journal_owned = true;
      }
      catch (...) {
        return false;
      }
    }
    else {
      staged_binding.data = MEM_new_array<int>(stable_ids.size(), "Multires staged corner binding");
    }
    std::copy(stable_ids.begin(), stable_ids.end(), staged_binding.data);
  }

  /* Stage the complete neighborhood before transferring any grid ownership. */
  multires_transaction::Plan identity_staging(std::numeric_limits<std::size_t>::max());
  if (!identity_staging.reserve(std::size_t(mesh.corners_num), 3 * sizeof(int)) ||
      !identity_staging.seal(true))
  {
    return false;
  }
  Array<int> staged_previous(mesh.corners_num);
  Array<int> staged_next(mesh.corners_num);
  Array<int> staged_sizes(mesh.corners_num);
  for (const int face_i : faces.index_range()) {
    const IndexRange face = faces[face_i];
    for (const int corner : face) {
      staged_previous[corner] = stable_ids[corner == face.start() ? face.last() : corner - 1];
      staged_next[corner] = stable_ids[corner == face.last() ? face.start() : corner + 1];
      staged_sizes[corner] = int(face.size());
    }
  }

  /* Native Multires displacement is stored directly on the current mesh
   * corners. BMesh preserves CD_MDISPS for surviving loops, while newly
   * created loops have empty/default grids. Validate surviving grids before
   * touching the Sculpt Layer stack; after a successful layer remap, allocate
   * zero displacement for genuinely new base corners. */
  const int side = subdiv::grid_size_from_level(mmd.totlvl);
  const int area = side * side;
  const MDisps *base_read = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  if (base_read == nullptr) {
    return false;
  }
  for (const int new_corner : new_to_old.index_range()) {
    if (new_to_old[new_corner] >= 0) {
      const MDisps &grid = base_read[new_corner];
      if (grid.level != mmd.totlvl || grid.totdisp != area || grid.disps == nullptr) {
        return false;
      }
    }
  }
  if (!remap_surviving_corners_preflight(mmd, old_corners_num, new_to_old)) {
    return false;
  }
  /* Acquire the point writer before borrowing corner storage. Attribute
   * creation may change mesh storage; do not write IDs until HR remap succeeds. */
  /* Check exact stored metadata, not adapted reader domains. */
  for (const auto &name : {corner_id_attribute, corner_prev_attribute,
                           corner_next_attribute, corner_face_size_attribute}) {
    const auto metadata = mesh.attributes().lookup_meta_data(name);
    if (!metadata || metadata->domain != AttrDomain::Corner ||
        metadata->data_type != cpp_type_to_attribute_type(CPPType::get<int>())) {
      return false;
    }
  }
  if (reindex_base) {
    const auto metadata = mesh.attributes().lookup_meta_data(vertex_id_attribute);
    if (metadata && (metadata->domain != AttrDomain::Point ||
                     metadata->data_type != cpp_type_to_attribute_type(CPPType::get<int>()))) {
      return false;
    }
  }
  const bool base_ids_existed = mesh.attributes().contains(vertex_id_attribute);
  SpanAttributeWriter<int> base_ids;
  const auto discard_base_ids = [&]() {
    if (base_ids) {
      base_ids.finish();
    }
    if (reindex_base && !base_ids_existed) {
      mesh.attributes_for_write().remove(vertex_id_attribute);
    }
  };
  if (reindex_base) {
    base_ids = mesh.attributes_for_write().lookup_or_add_for_write_span<int>(
        vertex_id_attribute, AttrDomain::Point);
    if (!base_ids || !multires_transaction::writer_valid(true, base_ids.domain == AttrDomain::Point, base_ids.span.size(), mesh.verts_num))
    {
      discard_base_ids();
      return false;
    }
  }
  MDisps *base = static_cast<MDisps *>(
      CustomData_get_layer_for_write(&mesh.corner_data, CD_MDISPS, mesh.corners_num));
  if (base == nullptr) {
    discard_base_ids();
    return false;
  }
  SpanAttributeWriter<int> published_ids =
      mesh.attributes_for_write().lookup_for_write_span<int>(corner_id_attribute);
  SpanAttributeWriter<int> published_previous =
      mesh.attributes_for_write().lookup_for_write_span<int>(corner_prev_attribute);
  SpanAttributeWriter<int> published_next =
      mesh.attributes_for_write().lookup_for_write_span<int>(corner_next_attribute);
  SpanAttributeWriter<int> published_sizes =
      mesh.attributes_for_write().lookup_for_write_span<int>(corner_face_size_attribute);
  const auto corner_writer_valid = [&](const SpanAttributeWriter<int> &writer) {
    return writer && multires_transaction::writer_valid(
                         true, writer.domain == AttrDomain::Corner,
                         writer.span.size(), mesh.corners_num);
  };
  const bool writers_valid = corner_writer_valid(published_ids) &&
                             corner_writer_valid(published_previous) &&
                             corner_writer_valid(published_next) &&
                             corner_writer_valid(published_sizes);
  if (!writers_valid) {
    if (published_ids) { published_ids.finish(); }
    if (published_previous) { published_previous.finish(); }
    if (published_next) { published_next.finish(); }
    if (published_sizes) { published_sizes.finish(); }
    discard_base_ids();
    return false;
  }
  /* Allocate new base displacement payloads and output bits before moving
   * any companion ownership. On rejection the staged buffers are released. */
  struct StagedBaseGrids {
    Array<float (*)[3]> buffers;
    explicit StagedBaseGrids(const int count) : buffers(count, nullptr) {}
    ~StagedBaseGrids()
    {
      for (auto *buffer : buffers) {
        if (buffer) {
          MEM_delete(buffer);
        }
      }
    }
  } staged_base(mesh.corners_num);
  BitVector<> staged_reset(r_reset_corners ? mesh.corners_num : 0, false);
  for (const int corner : new_to_old.index_range()) {
    if (new_to_old[corner] >= 0) {
      continue;
    }
    const MDisps &grid = base[corner];
    if (grid.disps && grid.level == mmd.totlvl && grid.totdisp == area) {
      continue;
    }
    staged_base.buffers[corner] = MEM_new_array_zeroed<float[3]>(
        area, "staged new multires base corner");
    if (r_reset_corners) {
      staged_reset[corner].set();
    }
  }
  /* Stage the counter property before moving HR ownership. The system
   * property group itself may be created here, but its counter is not changed
   * until the remap succeeds. */
  IDProperty *counter_group = IDP_ID_system_properties_get(&mesh.id);
  IDProperty *counter = IDP_GetPropertyFromGroup_null(counter_group, corner_counter_property);
  struct StagedCounter {
    IDProperty *property = nullptr;
    ~StagedCounter()
    {
      if (property) {
        IDP_FreeProperty(property);
      }
    }
  } staged_counter;
  if (!counter) {
    staged_counter.property = IDP_NewInt(next_id, corner_counter_property);
  }
  const bool remapped = separate_ledger ?
      remap_separate_corners_tracked(mmd, new_to_old, *separate_ledger, *protected_pages) :
      remap_surviving_corners_prevalidated(mmd, new_to_old);
  if (!remapped) {
    published_ids.finish();
    published_previous.finish();
    published_next.finish();
    published_sizes.finish();
    discard_base_ids();
    return false;
  }
  for (const int corner : new_to_old.index_range()) {
    if (!staged_base.buffers[corner]) {
      continue;
    }
    MDisps &grid = base[corner];
    MEM_SAFE_DELETE(grid.disps);
    MEM_SAFE_DELETE(grid.hidden);
    grid.level = mmd.totlvl;
    grid.totdisp = area;
    grid.disps = staged_base.buffers[corner];
    staged_base.buffers[corner] = nullptr;
  }
  if (r_reset_corners) {
    *r_reset_corners = std::move(staged_reset);
  }

  if (counter) {
    IDP_int_set(counter, std::max(IDP_int_get(counter), next_id));
  }
  else {
    /* The name was absent during preflight; mesh mutation is synchronous. */
    if (!counter_group) {
      counter_group = IDP_ID_system_properties_ensure(&mesh.id);
    }
    const bool inserted = IDP_AddToGroup(counter_group, staged_counter.property);
    BLI_assert(inserted);
    if (inserted) {
      staged_counter.property = nullptr;
    }
  }
  published_ids.span.copy_from(stable_ids);
  published_ids.finish();
  published_previous.span.copy_from(staged_previous);
  published_next.span.copy_from(staged_next);
  published_sizes.span.copy_from(staged_sizes);
  published_previous.finish();
  published_next.finish();
  published_sizes.finish();
  /* All required writers were acquired before HR ownership transfer. */
  if (base_ids) {
    for (const int vertex : base_ids.span.index_range()) {
      base_ids.span[vertex] = vertex + 1;
    }
    base_ids.finish();
  }
  base_plan.publish();
  if (!separate_ledger) {
    corner_storage_binding_clear(mmd);
  }
  mmd.sculpt_corner_ids = staged_binding.data;
  mmd.sculpt_corner_ids_num = int(stable_ids.size());
  staged_binding.data = nullptr;
  return true;
}

/* Q07E1: preserve existing legacy behavior if identity cannot be allocated.
 * Only new authoring layers get IDs; read/eval does not rewrite legacy data.
 * Invalid duplicate/negative IDs or exhaustion leave the new layer unbound,
 * and any future residual admission must refuse that stack. */
static void assign_new_layer_uid(MultiresModifierData &mmd, MultiresSculptLayer &layer)
{
  layer.sculpt_uid = 0;
  try {
    std::vector<int> ids;
    ids.reserve(mmd.sculpt_layers.count());
    for (const MultiresSculptLayer &entry : mmd.sculpt_layers) ids.push_back(entry.sculpt_uid);
    const auto audit = multires_layer_residual::inspect_ids(
        std::move(ids), mmd.sculpt_layer_uid_high_water);
    const int uid = multires_layer_residual::next_id(audit);
    if (uid) {
      layer.sculpt_uid = uid;
      mmd.sculpt_layer_uid_high_water = uid;
    }
  }
  catch (const std::bad_alloc &) {
    /* Identity allocation is not yet a requirement for ordinary sculpt layers. */
  }
}

MultiresSculptLayer *add(MultiresModifierData &mmd,
                         const char *name,
                         const int level,
                         const int grids_num)
{
  if (level < 0 || level > 13 || (level > 0 && grids_num <= 0)) {
    return nullptr;
  }
  mmd.sculpt_layer_recording = 0;
  auto *layer = MEM_new<MultiresSculptLayer>("multires sculpt layer");
  BLI_strncpy(layer->name, name ? name : "Layer", sizeof(layer->name));
  layer->strength = 1.0f;
  layer->flag = MULTIRES_SCULPT_LAYER_VISIBLE;
  layer->group_id = 0;
  layer->group_flag = 0;
  layer->group_name[0] = '\0';
  allocate_layer_grids(*layer, level, grids_num);
  /* FINAL-A02: experimental admission only for a freshly allocated, private
   * layer. Existing masters and evaluated copies are never adopted here.
   * Keep disabled until downstream initialization and legacy writers qualify. */
  static const bool adopt_new_high = [] {
    const char *value = std::getenv("BLENDER_MULTIRES_HIGH_ADOPT_NEW_FINAL_A");
    return value && std::strcmp(value, "1") == 0;
  }();
  if (adopt_new_high && layer->disps && layer->grids_num > 0) {
    try {
      NativeLayerHighRuntime::ensure_writable_master(*layer);
    }
    catch (const std::bad_alloc &) {
      /* Admission allocation failure preserves the private legacy owner. */
    }
    catch (const std::length_error &) {
      /* Unsupported directory extent: retain legacy ownership. */
    }
  }
  assign_new_layer_uid(mmd, *layer);
  if (SubdivCCG::absolute_observation_enabled()) {
    weight_absolute_composition_invalidate();
  }
  BLI_addtail(&mmd.sculpt_layers, layer);
  BLI_uniquename(&mmd.sculpt_layers,
                 layer,
                 "Layer",
                 '.',
                 offsetof(MultiresSculptLayer, name),
                 sizeof(layer->name));
  mmd.sculpt_layer_active = mmd.sculpt_layers.count() - 1;
  return layer;
}

void remove(MultiresModifierData &mmd, MultiresSculptLayer &layer)
{
  weight_hot_delta_cache_invalidate(&layer);
  const int index = BLI_findindex(&mmd.sculpt_layers, &layer);
  if (index < 0) {
    return;
  }
  mmd.sculpt_layer_recording = 0;
  BLI_remlink(&mmd.sculpt_layers, &layer);
  free_layer(layer);
  MEM_delete(&layer);
  mmd.sculpt_layer_active = mmd.sculpt_layers.is_empty() ? 0 :
                               std::clamp(mmd.sculpt_layer_active, 0, mmd.sculpt_layers.count() - 1);
}

MultiresSculptLayer *active(MultiresModifierData &mmd)
{
  if (mmd.sculpt_layers.is_empty()) {
    return nullptr;
  }
  const int index = std::clamp(mmd.sculpt_layer_active, 0, mmd.sculpt_layers.count() - 1);
  return static_cast<MultiresSculptLayer *>(BLI_findlink(&mmd.sculpt_layers, index));
}

const MultiresSculptLayer *active(const MultiresModifierData &mmd)
{
  return active(const_cast<MultiresModifierData &>(mmd));
}

void set_active(MultiresModifierData &mmd, const int index)
{
  mmd.sculpt_layer_recording = 0;
  if (mmd.sculpt_layers.is_empty()) {
    mmd.sculpt_layer_active = 0;
    return;
  }
  mmd.sculpt_layer_active = std::clamp(index, 0, mmd.sculpt_layers.count() - 1);
}

/* MERGE_SPARSE_TRANSACTION_V01: UI operations only; no per-stroke work.
 * Validate every layout and numerical result before payload publication.
 * Scratch is O(base vertices + grid count + layer count), never a full HR
 * copy of all layers. Allocation failure follows Blender's allocator policy. */
static bool merge_layers_validated(MultiresModifierData &mmd,
                                   const std::vector<MultiresSculptLayer *> &layers,
                                   MultiresSculptLayer &destination)
{
  if (layers.empty() || std::find(layers.begin(), layers.end(), &destination) == layers.end()) {
    return false;
  }
  const int level = destination.level;
  const int grids_num = destination.grids_num;
  if (level < 0 || level > 13 || grids_num < 0 || (level == 0 && grids_num != 0)) {
    return false;
  }
  const int side = level > 0 ? subdiv::grid_size_from_level(level) : 0;
  const int area = side * side;
  int base_count = 0;
  for (const MultiresSculptLayer *layer : layers) {
    if (!layer || !NativeLayerHighRuntime::legacy_write_allowed(*layer) ||
        correction_stage_present(*layer) || !std::isfinite(layer->strength) ||
        !(layer->flag & MULTIRES_SCULPT_LAYER_VISIBLE) ||
        (layer->group_flag & MULTIRES_SCULPT_LAYER_GROUP_HIDDEN) ||
        layer->level != level || layer->grids_num != grids_num ||
        (grids_num > 0 && !layer->disps) || layer->base_verts_num < 0 ||
        bool(layer->base_deltas) != (layer->base_verts_num > 0)) {
      return false;
    }
    if (layer->base_verts_num > 0) {
      if (base_count != 0 && base_count != layer->base_verts_num) {
        return false;
      }
      base_count = layer->base_verts_num;
    }
    for (int grid = 0; grid < grids_num; grid++) {
      if (layer->disps[grid].level != level || layer->disps[grid].totdisp != area) {
        return false;
      }
    }
  }
  struct Contribution {
    const float (*values)[3];
    float scale;
  };
  std::vector<Contribution> base_contributors;
  base_contributors.reserve(layers.size());
  for (const MultiresSculptLayer *layer : layers) {
    if (layer->base_deltas) {
      base_contributors.push_back({layer->base_deltas, is_effective(*layer) ? layer->strength : 0.0f});
    }
  }
  Array<float3> merged_base(base_count, float3(0));
  bool base_nonzero = false;
  for (int vertex = 0; vertex < base_count; vertex++) {
    for (int axis = 0; axis < 3; axis++) {
      float value = 0.0f;
      for (const Contribution &source : base_contributors) {
        const float input = source.values[vertex][axis];
        if (!std::isfinite(input)) {
          return false;
        }
        value += input * source.scale;
        if (!std::isfinite(value)) {
          return false;
        }
      }
      merged_base[vertex][axis] = value;
      base_nonzero |= value != 0.0f;
    }
  }

  /* Reuse a short per-grid list; sparse grids and zero effective strengths do
   * not cause destination materialization. Still reject non-finite payloads. */
  Array<bool> nonzero_grids(grids_num, false);
  std::vector<Contribution> contributors;
  contributors.reserve(layers.size());
  for (int grid = 0; grid < grids_num; grid++) {
    contributors.clear();
    for (const MultiresSculptLayer *layer : layers) {
      if (layer->disps[grid].disps) {
        contributors.push_back({layer->disps[grid].disps, is_effective(*layer) ? layer->strength : 0.0f});
      }
    }
    if (contributors.empty()) {
      continue;
    }
    for (int sample = 0; sample < area; sample++) {
      for (int axis = 0; axis < 3; axis++) {
        float value = 0.0f;
        for (const Contribution &source : contributors) {
          const float input = source.values[sample][axis];
          if (!std::isfinite(input)) {
            return false;
          }
          value += input * source.scale;
          if (!std::isfinite(value)) {
            return false;
          }
        }
        nonzero_grids[grid] = nonzero_grids[grid] || value != 0.0f;
      }
    }
  }

  /* No recoverable validation exits below. All source strengths and payloads
   * remain readable until the complete destination has been published. */
  weight_hot_delta_cache_invalidate();
  if (base_nonzero) {
    if (!destination.base_deltas) {
      destination.base_deltas = MEM_new_array_zeroed<float[3]>(base_count, "merged layer L0");
    }
    std::memcpy(destination.base_deltas, merged_base.data(), sizeof(float[3]) * base_count);
    destination.base_verts_num = base_count;
  }
  else {
    MEM_SAFE_DELETE(destination.base_deltas);
    destination.base_verts_num = 0;
  }
  for (int grid = 0; grid < grids_num; grid++) {
    MDisps &output = destination.disps[grid];
    if (!nonzero_grids[grid]) {
      resident_high::legacy_release(output);
      continue;
    }
    contributors.clear();
    for (const MultiresSculptLayer *layer : layers) {
      if (layer->disps[grid].disps) {
        contributors.push_back({layer->disps[grid].disps, is_effective(*layer) ? layer->strength : 0.0f});
      }
    }
    /* Allocate only after gathering contributors: a formerly null destination
     * must not accidentally become a new input while it is being initialized. */
    if (!output.disps) {
      resident_high::legacy_allocate_missing(output, area, false, "merged sparse layer grid");
    }
    for (int sample = 0; sample < area; sample++) {
      for (int axis = 0; axis < 3; axis++) {
        float value = 0.0f;
        for (const Contribution &source : contributors) {
          value += source.values[sample][axis] * source.scale;
        }
        output.disps[sample][axis] = value;
      }
    }
  }
  destination.strength = 1.0f;
  for (MultiresSculptLayer *layer : layers) {
    if (layer == &destination) {
      continue;
    }
    BLI_remlink(&mmd.sculpt_layers, layer);
    free_layer(*layer);
    MEM_delete(layer);
  }
  mmd.sculpt_layer_active = BLI_findindex(&mmd.sculpt_layers, &destination);
  mmd.sculpt_layer_recording = 0;
  return true;
}

static std::vector<MultiresSculptLayer *> group_stack_order(MultiresModifierData &mmd)
{
  std::vector<MultiresSculptLayer *> order;
  order.reserve(mmd.sculpt_layers.count());
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    order.push_back(&layer);
  }
  return order;
}

static bool group_order_contiguous(const std::vector<MultiresSculptLayer *> &order)
{
  std::vector<int> closed;
  int previous_group = 0;
  for (const MultiresSculptLayer *layer : order) {
    if (layer->group_id == previous_group) {
      continue;
    }
    if (previous_group != 0) {
      closed.push_back(previous_group);
    }
    if (layer->group_id != 0 &&
        std::find(closed.begin(), closed.end(), layer->group_id) != closed.end()) {
      return false;
    }
    previous_group = layer->group_id;
  }
  return true;
}

static bool group_extract_to_border(MultiresModifierData &mmd, MultiresSculptLayer &layer)
{
  if (!group_order_contiguous(group_stack_order(mmd))) {
    return false;
  }
  if (layer.group_id == 0) {
    return true;
  }
  MultiresSculptLayer *last = &layer;
  for (MultiresSculptLayer *next = layer.next; next && next->group_id == layer.group_id;
       next = next->next) {
    last = next;
  }
  if (last != &layer) {
    BLI_remlink(&mmd.sculpt_layers, &layer);
    BLI_insertlinkafter(&mmd.sculpt_layers, last, &layer);
  }
  mmd.sculpt_layer_active = BLI_findindex(&mmd.sculpt_layers, &layer);
  return true;
}

bool move(MultiresModifierData &mmd, const int from_index, const int to_index)
{
  const int count = mmd.sculpt_layers.count();
  if (count < 2 || from_index < 0 || from_index >= count || to_index < 0 ||
      to_index >= count || from_index == to_index)
  {
    return false;
  }

  /* A row move must not split an organizational folder. Reordering within a
   * folder is allowed; moving a row through its interior from outside is not. */
  std::vector<MultiresSculptLayer *> order = group_stack_order(mmd);
  MultiresSculptLayer *entry = order[from_index];
  order.erase(order.begin() + from_index);
  order.insert(order.begin() + to_index, entry);
  if (!group_order_contiguous(order)) {
    return false;
  }
  /* Preserve the active layer by identity, not by index arithmetic. */
  MultiresSculptLayer *active_layer = active(mmd);
  MultiresSculptLayer *moving_layer = static_cast<MultiresSculptLayer *>(
      BLI_findlink(&mmd.sculpt_layers, from_index));
  if (moving_layer == nullptr ||
      !BLI_listbase_move_index(&mmd.sculpt_layers, from_index, to_index))
  {
    return false;
  }

  if (SubdivCCG::absolute_observation_enabled()) {
    weight_absolute_composition_invalidate();
  }
  if (active_layer != nullptr) {
    const int active_index = BLI_findindex(&mmd.sculpt_layers, active_layer);
    mmd.sculpt_layer_active = active_index >= 0 ? active_index : 0;
  }
  else {
    mmd.sculpt_layer_active = 0;
  }
  return true;
}


static int group_next_id(const MultiresModifierData &mmd)
{
  int max_id = 0;
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    max_id = std::max(max_id, layer.group_id);
  }
  return max_id == INT_MAX ? 0 : max_id + 1;
}

static void group_assign(MultiresSculptLayer &layer,
                         const int group_id,
                         const char *group_name,
                         const int group_flag)
{
  /* GROUP_VISIBILITY_B09_V01: leave the old folder in individual visibility
   * space, then enter the new one. Saved bits never leak across folders. */
  if (layer.group_id != 0 &&
      (layer.group_flag & MULTIRES_SCULPT_LAYER_GROUP_HIDDEN)) {
    if (layer.flag & MULTIRES_SCULPT_LAYER_GROUP_SAVED_VISIBLE) {
      layer.flag |= MULTIRES_SCULPT_LAYER_VISIBLE;
    }
    else {
      layer.flag &= ~MULTIRES_SCULPT_LAYER_VISIBLE;
    }
  }
  layer.flag &= ~MULTIRES_SCULPT_LAYER_GROUP_SAVED_VISIBLE;
  layer.group_id = group_id;
  layer.group_flag = group_flag;
  BLI_strncpy(layer.group_name, group_name ? group_name : "", sizeof(layer.group_name));
  if (group_flag & MULTIRES_SCULPT_LAYER_GROUP_HIDDEN) {
    if (layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) {
      layer.flag |= MULTIRES_SCULPT_LAYER_GROUP_SAVED_VISIBLE;
    }
    layer.flag &= ~MULTIRES_SCULPT_LAYER_VISIBLE;
  }
}

bool group_with_below(MultiresModifierData &mmd)
{
  MultiresSculptLayer *src = active(mmd);
  if (src == nullptr || src->next == nullptr ||
      !group_order_contiguous(group_stack_order(mmd))) {
    return false;
  }
  MultiresSculptLayer *below = static_cast<MultiresSculptLayer *>(src->next);

  int target_id = 0;
  int target_flag = 0;
  char target_name[64] = "";

  if (src->group_id != 0) {
    target_id = src->group_id;
    target_flag = src->group_flag;
    BLI_strncpy(target_name, src->group_name, sizeof(target_name));
  }
  else if (below->group_id != 0) {
    target_id = below->group_id;
    target_flag = below->group_flag;
    BLI_strncpy(target_name, below->group_name, sizeof(target_name));
  }
  else {
    target_id = group_next_id(mmd);
    if (target_id <= 0) {
      return false;
    }
    BLI_snprintf(target_name, sizeof(target_name), "Group %d", target_id);
  }

  const int src_old = src->group_id;
  const int below_old = below->group_id;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if ((src_old != 0 && layer.group_id == src_old) ||
        (below_old != 0 && layer.group_id == below_old))
    {
      group_assign(layer, target_id, target_name, target_flag);
    }
  }
  if (src_old == 0) {
    group_assign(*src, target_id, target_name, target_flag);
  }
  if (below_old == 0) {
    group_assign(*below, target_id, target_name, target_flag);
  }
  if (MultiresSculptLayer *active_layer = active(mmd);
      active_layer && !(active_layer->flag & MULTIRES_SCULPT_LAYER_VISIBLE))
  {
    mmd.sculpt_layer_recording = 0;
  }
  return true;
}


bool group_create_from_active(MultiresModifierData &mmd)
{
  MultiresSculptLayer *layer = active(mmd);
  const int group_id = group_next_id(mmd);
  if (!layer || group_id <= 0 || !group_extract_to_border(mmd, *layer)) {
    return false;
  }
  char name[64];
  BLI_snprintf(name, sizeof(name), "Group %d", group_id);
  group_assign(*layer, group_id, name, 0);
  return true;
}

bool group_add_active(MultiresModifierData &mmd, const int group_id)
{
  MultiresSculptLayer *layer = active(mmd);
  if (group_id <= 0 || !layer || !group_order_contiguous(group_stack_order(mmd))) {
    return false;
  }
  MultiresSculptLayer *target_first = nullptr;
  MultiresSculptLayer *target_last = nullptr;
  for (MultiresSculptLayer &candidate : mmd.sculpt_layers) {
    if (candidate.group_id == group_id) {
      if (!target_first) {
        target_first = &candidate;
      }
      target_last = &candidate;
    }
  }
  if (!target_first || !target_last) {
    return false;
  }
  if (layer->group_id == group_id) {
    return true;
  }
  const int target_flag = target_first->group_flag;
  char target_name[64];
  BLI_strncpy(target_name, target_first->group_name, sizeof(target_name));
  BLI_remlink(&mmd.sculpt_layers, layer);
  BLI_insertlinkafter(&mmd.sculpt_layers, target_last, layer);
  group_assign(*layer, group_id, target_name, target_flag);
  mmd.sculpt_layer_active = BLI_findindex(&mmd.sculpt_layers, layer);
  if (!(layer->flag & MULTIRES_SCULPT_LAYER_VISIBLE)) {
    mmd.sculpt_layer_recording = 0;
  }
  return true;
}

bool group_rename(MultiresModifierData &mmd, const int group_id, const char *name)
{
  if (group_id <= 0 || name == nullptr || name[0] == '\0') {
    return false;
  }
  bool found = false;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.group_id == group_id) {
      BLI_strncpy(layer.group_name, name, sizeof(layer.group_name));
      found = true;
    }
  }
  return found;
}

bool group_move(MultiresModifierData &mmd, const int group_id, const int direction)
{
  if (group_id <= 0 || !ELEM(direction, -1, 1) ||
      !group_order_contiguous(group_stack_order(mmd)))
  {
    return false;
  }

  std::vector<MultiresSculptLayer *> members;
  MultiresSculptLayer *first = nullptr;
  MultiresSculptLayer *last = nullptr;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.group_id == group_id) {
      if (first == nullptr) {
        first = &layer;
      }
      last = &layer;
      members.push_back(&layer);
    }
  }
  if (members.empty()) {
    return false;
  }

  MultiresSculptLayer *active_layer = active(mmd);
  if (direction < 0) {
    MultiresSculptLayer *anchor = first->prev;
    if (anchor == nullptr) {
      return false;
    }
    if (anchor->group_id != 0) {
      const int adjacent_group = anchor->group_id;
      while (anchor->prev && anchor->prev->group_id == adjacent_group) {
        anchor = anchor->prev;
      }
    }
    for (MultiresSculptLayer *member : members) {
      BLI_remlink(&mmd.sculpt_layers, member);
      BLI_insertlinkbefore(&mmd.sculpt_layers, anchor, member);
    }
  }
  else {
    MultiresSculptLayer *anchor = last->next;
    if (anchor == nullptr) {
      return false;
    }
    if (anchor->group_id != 0) {
      const int adjacent_group = anchor->group_id;
      while (anchor->next && anchor->next->group_id == adjacent_group) {
        anchor = anchor->next;
      }
    }
    for (MultiresSculptLayer *member : members) {
      BLI_remlink(&mmd.sculpt_layers, member);
      BLI_insertlinkafter(&mmd.sculpt_layers, anchor, member);
      anchor = member;
    }
  }

  mmd.sculpt_layer_active = active_layer ? BLI_findindex(&mmd.sculpt_layers, active_layer) : 0;
  return true;
}

bool group_dissolve(MultiresModifierData &mmd, const int group_id)
{
  if (group_id <= 0) {
    return false;
  }
  bool found = false;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.group_id == group_id) {
      /* Restore each member's individual visibility if the folder was hidden,
       * then remove organizational metadata only. Payloads and layer rows stay. */
      group_assign(layer, 0, "", 0);
      found = true;
    }
  }
  return found;
}

bool group_delete(MultiresModifierData &mmd, const int group_id)
{
  if (group_id <= 0) {
    return false;
  }
  std::vector<MultiresSculptLayer *> members;
  MultiresSculptLayer *active_layer = active(mmd);
  int first_index = -1;
  int index = 0;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.group_id == group_id) {
      if (first_index < 0) {
        first_index = index;
      }
      members.push_back(&layer);
    }
    index++;
  }
  if (members.empty()) {
    return false;
  }
  const bool active_removed = std::find(members.begin(), members.end(), active_layer) !=
                              members.end();
  for (MultiresSculptLayer *layer : members) {
    remove(mmd, *layer);
  }
  if (!active_removed && active_layer != nullptr) {
    const int active_index = BLI_findindex(&mmd.sculpt_layers, active_layer);
    mmd.sculpt_layer_active = active_index >= 0 ? active_index : 0;
  }
  else if (!mmd.sculpt_layers.is_empty()) {
    mmd.sculpt_layer_active = std::clamp(first_index, 0, mmd.sculpt_layers.count() - 1);
  }
  mmd.sculpt_layer_recording = 0;
  return true;
}

bool group_merge(MultiresModifierData &mmd, const int group_id)
{
  if (group_id <= 0 || !group_order_contiguous(group_stack_order(mmd))) {
    return false;
  }
  std::vector<MultiresSculptLayer *> members;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.group_id == group_id) {
      members.push_back(&layer);
    }
  }
  if (members.size() < 2) {
    return false;
  }
  char merged_name[64];
  BLI_strncpy(merged_name, members.front()->group_name[0] ?
              members.front()->group_name : "Merged Group", sizeof(merged_name));
  /* Publish once, rather than chaining pair merges that can fail halfway. */
  MultiresSculptLayer *result = members.back();
  if (!merge_layers_validated(mmd, members, *result)) {
    return false;
  }
  BLI_strncpy(result->name, merged_name, sizeof(result->name));
  result->group_id = 0;
  result->group_flag = 0;
  result->group_name[0] = '\0';
  result->flag &= ~MULTIRES_SCULPT_LAYER_GROUP_SAVED_VISIBLE;
  return true;
}

bool group_remove_active(MultiresModifierData &mmd)
{
  MultiresSculptLayer *layer = active(mmd);
  if (!layer || layer->group_id == 0 || !group_extract_to_border(mmd, *layer)) {
    return false;
  }
  /* Remove the row at the folder border, preserving the remaining block. */
  group_assign(*layer, 0, "", 0);
  return true;
}

bool group_toggle_visibility(MultiresModifierData &mmd, const int group_id)
{
  if (group_id <= 0) {
    return false;
  }

  MultiresSculptLayer *first = nullptr;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.group_id == group_id) {
      first = &layer;
      break;
    }
  }
  if (first == nullptr) {
    return false;
  }

  const bool hide = (first->group_flag & MULTIRES_SCULPT_LAYER_GROUP_HIDDEN) == 0;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.group_id != group_id) {
      continue;
    }

    if (hide) {
      if (layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) {
        layer.flag |= MULTIRES_SCULPT_LAYER_GROUP_SAVED_VISIBLE;
      }
      else {
        layer.flag &= ~MULTIRES_SCULPT_LAYER_GROUP_SAVED_VISIBLE;
      }
      layer.flag &= ~MULTIRES_SCULPT_LAYER_VISIBLE;
      layer.group_flag |= MULTIRES_SCULPT_LAYER_GROUP_HIDDEN;
    }
    else {
      if (layer.flag & MULTIRES_SCULPT_LAYER_GROUP_SAVED_VISIBLE) {
        layer.flag |= MULTIRES_SCULPT_LAYER_VISIBLE;
      }
      layer.flag &= ~MULTIRES_SCULPT_LAYER_GROUP_SAVED_VISIBLE;
      layer.group_flag &= ~MULTIRES_SCULPT_LAYER_GROUP_HIDDEN;
    }
  }
  mmd.sculpt_layer_recording = 0;
  return true;
}

bool group_toggle_collapsed(MultiresModifierData &mmd, const int group_id)
{
  if (group_id <= 0) {
    return false;
  }

  MultiresSculptLayer *first = nullptr;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.group_id == group_id) {
      first = &layer;
      break;
    }
  }
  if (first == nullptr) {
    return false;
  }

  const bool collapse =
      (first->group_flag & MULTIRES_SCULPT_LAYER_GROUP_COLLAPSED) == 0;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.group_id != group_id) {
      continue;
    }
    if (collapse) {
      layer.group_flag |= MULTIRES_SCULPT_LAYER_GROUP_COLLAPSED;
    }
    else {
      layer.group_flag &= ~MULTIRES_SCULPT_LAYER_GROUP_COLLAPSED;
    }
  }
  return true;
}

MultiresSculptLayer *previous(MultiresModifierData & /*mmd*/, const MultiresSculptLayer &layer)
{
  return layer.prev ? static_cast<MultiresSculptLayer *>(layer.prev) : nullptr;
}

bool merge_down(MultiresModifierData &mmd)
{
  MultiresSculptLayer *src = active(mmd);
  if (!src || !src->next) {
    return false;
  }
  MultiresSculptLayer *dst = src->next;
  /* Match the old destination-first arithmetic order for this pair. */
  return merge_layers_validated(mmd, {dst, src}, *dst);
}

bool flatten(MultiresModifierData &mmd)
{
  if (mmd.sculpt_layers.is_empty()) {
    return false;
  }
  std::vector<MultiresSculptLayer *> layers = group_stack_order(mmd);
  MultiresSculptLayer *result = layers.front();
  if (!merge_layers_validated(mmd, layers, *result)) {
    return false;
  }
  BLI_strncpy(result->name, "Sculpt Layer", sizeof(result->name));
  result->group_id = 0;
  result->group_flag = 0;
  result->group_name[0] = '\0';
  result->flag &= ~MULTIRES_SCULPT_LAYER_GROUP_SAVED_VISIBLE;
  return true;
}

void set_solo(MultiresModifierData &mmd, const int index)
{
  mmd.sculpt_layer_recording = 0;
  int i = 0;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    set_visible(layer, i == index);
    i++;
  }
}

void set_visible(MultiresSculptLayer &layer, const bool visible)
{
  if (SubdivCCG::absolute_observation_enabled() &&
      ((layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0) != visible) {
    weight_absolute_composition_invalidate();
  }
  if (visible) {
    layer.flag |= MULTIRES_SCULPT_LAYER_VISIBLE;
  }
  else {
    layer.flag &= ~MULTIRES_SCULPT_LAYER_VISIBLE;
  }
}

void clear(MultiresModifierData &mmd)
{
  /* Invalidate only the layer payloads this modifier actually owns. */
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    weight_hot_delta_cache_invalidate(&layer);
  }
  polypaint_attributes_clear(mmd);
  faceset_clear(mmd);
  corner_storage_binding_clear(mmd);
  mmd.sculpt_layer_recording = 0;
  while (!mmd.sculpt_layers.is_empty()) {
    MultiresSculptLayer &layer = *static_cast<MultiresSculptLayer *>(mmd.sculpt_layers.first);
    BLI_remlink(&mmd.sculpt_layers, &layer);
    free_layer(layer);
    MEM_delete(&layer);
  }
  mmd.sculpt_layer_active = 0;
}

/* A10.12: measure the bytes already duplicated by the native copy, without
 * an additional scan of the displacement/color/Face Set sample arrays. */
/* During detached clone construction, register allocations in the same
 * journal that survives remap and solver. The graph is not a cleanup authority. */
struct SeparateCopyJournal {
  multires_layer_residual::SeparateAllocationLedger &ledger;
  const multires_layer_residual::SeparateOwnedPages &protected_pages;
  size_t fail_after = 0;
  size_t allocated = 0;

  template<typename T> T *record(T *address)
  {
    if (!address || protected_pages.contains(address) || ledger.contains(address)) {
      throw std::bad_alloc();
    }
    const auto release = [](void *p) noexcept { MEM_delete(static_cast<T *>(p)); };
    if (!ledger.track_fresh(address, release, protected_pages)) {
      /* Known fresh, not protected or previously tracked. */
      release(address);
      throw std::bad_alloc();
    }
    /* Diagnostic fault after registration, before returning the pointer to
     * its descriptor. Covers a freshly allocated but not yet linked node. */
    if (++allocated == fail_after) {
      std::fprintf(stderr, "[BSE_SEPARATE] clone_fault_after=%zu publish=0\n", fail_after);
      throw std::bad_alloc();
    }
    return address;
  }
};

template<typename T> static T *record_copy_allocation(T *address, SeparateCopyJournal *journal)
{
  return journal ? journal->record(address) : address;
}

template<typename T> static T *copy_measured_payload(T *source, uint64_t *bytes,
                                                     SeparateCopyJournal *journal = nullptr)
{
  if (!source) {
    return nullptr;
  }
  if (bytes) {
    *bytes += MEM_allocN_len(source);
  }
  return record_copy_allocation(MEM_dupalloc(source), journal);
}

/* Legacy evaluated-copy reuse, not shared ownership. The destination must
 * have no live runtime readers. Every reused allocation remains unique:
 * no source page or borrowed private reader address enters the pool.
 * Match exact allocation extent (including trailing legacy capacity).
 * Prepare all maps before removing a single destination pointer. */
class LegacyHighCopyReuse {
  using Grid = float[3];
  struct Entry {
    MDisps *retired;
    Grid *owned = nullptr;
    size_t bytes;
  };
  std::unordered_map<const MDisps *, Entry> entries_;
 public:
  uint64_t pages = 0, bytes = 0;
  uint64_t matching_layers = 0, matching_pages = 0;
  uint64_t rejected_layer_layout = 0, rejected_page_layout = 0;
  const char *rejection = "none";
  LegacyHighCopyReuse() = default;
  LegacyHighCopyReuse(const LegacyHighCopyReuse &) = delete;
  LegacyHighCopyReuse &operator=(const LegacyHighCopyReuse &) = delete;
  ~LegacyHighCopyReuse()
  {
    for (auto &item : entries_) {
      MEM_SAFE_DELETE(item.second.owned);
    }
  }

  bool prepare(MultiresModifierData &dst, const MultiresModifierData &src)
  {
    if (&dst == &src) {
      rejection = "same_object";
      return false;
    }
    if (dst.modifier.runtime) {
      rejection = "destination_runtime";
      return false;
    }
    if (dst.sculpt_layers.is_empty()) {
      rejection = "empty_destination";
      return false;
    }
    std::unordered_set<const void *> addresses;
    const auto valid = [&](const MultiresModifierData &mmd) {
      for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
        /* Reuse steals legacy allocations and cannot consume borrowed mirrors. */
        if (layer.high_owner_runtime) return false;
        if (!layer.disps) {
          if (layer.grids_num != 0) return false;
          continue;
        }
        if (layer.grids_num <= 0 ||
            size_t(layer.grids_num) > MEM_allocN_len(layer.disps) / sizeof(MDisps) ||
            !addresses.insert(layer.disps).second) return false;
        for (int i = 0; i < layer.grids_num; ++i) {
          const MDisps &grid = layer.disps[i];
          if (grid.disps &&
              (!resident_high::layout_valid(grid) ||
               MEM_allocN_len(grid.disps) < size_t(grid.totdisp) * sizeof(Grid) ||
               !addresses.insert(grid.disps).second)) return false;
        }
      }
      return true;
    };
    if (!valid(src)) {
      rejection = "invalid_or_borrowed_source";
      return false;
    }
    if (!valid(dst)) {
      rejection = "invalid_or_borrowed_destination";
      return false;
    }
    /* A modifier's layer order may change while stable sculpt UIDs remain
     * unchanged. Match by unique identity, never by list position. Refuse
     * ambiguous duplicate UIDs on either side instead of stealing a page
     * from an unrelated layer. No mutation happens during this scan. */
    for (const MultiresSculptLayer &layer : src.sculpt_layers) {
      MultiresSculptLayer *previous = nullptr;
      int source_matches = 0;
      int destination_matches = 0;
      for (const MultiresSculptLayer &candidate : src.sculpt_layers) {
        source_matches += int(candidate.sculpt_uid == layer.sculpt_uid);
      }
      for (MultiresSculptLayer &candidate : dst.sculpt_layers) {
        if (candidate.sculpt_uid == layer.sculpt_uid) {
          ++destination_matches;
          previous = &candidate;
        }
      }
      if (source_matches != 1 || destination_matches != 1 || !previous ||
          !layer.disps || !previous->disps || layer.level != previous->level ||
          layer.grids_num != previous->grids_num) {
        ++rejected_layer_layout;
        continue;
      }
      ++matching_layers;
      for (int i = 0; i < layer.grids_num; ++i) {
        const MDisps &from = layer.disps[i];
        MDisps &to = previous->disps[i];
        if (!from.disps || !to.disps || from.level != to.level ||
            from.totdisp != to.totdisp) {
          ++rejected_page_layout;
          continue;
        }
        const size_t extent = MEM_allocN_len(from.disps);
        if (extent == MEM_allocN_len(to.disps)) {
          ++matching_pages;
          entries_.emplace(&from, Entry{&to, nullptr, extent});
        }
        else {
          ++rejected_page_layout;
        }
      }
    }
    /* No fallible work below: the old descriptor is disarmed before its
     * normal destructor runs. All other allocations follow the old path. */
    for (auto &item : entries_) {
      auto &entry = item.second;
      entry.owned = std::exchange(entry.retired->disps, nullptr);
      entry.retired = nullptr;
    }
    if (entries_.empty()) {
      rejection = matching_layers == 0 ? "no_compatible_layers" : "no_compatible_pages";
    }
    return !entries_.empty();
  }

  bool copy(MDisps &dst, const MDisps &src, uint64_t *measured_bytes)
  {
    auto it = entries_.find(&src);
    if (it == entries_.end() || !it->second.owned) return false;
    auto &entry = it->second;
    if (dst.disps || !src.disps || MEM_allocN_len(src.disps) != entry.bytes ||
        MEM_allocN_len(entry.owned) != entry.bytes || entry.owned == src.disps) return false;
    std::memcpy(entry.owned, src.disps, entry.bytes);
    dst.disps = std::exchange(entry.owned, nullptr);
    if (measured_bytes) *measured_bytes += entry.bytes;
    ++pages;
    bytes += entry.bytes;
    return true;
  }
};

enum class HighCopyPolicy { Deep, Omit };

static void copy_layer(MultiresSculptLayer &dst,
                       const MultiresSculptLayer &src,
                       uint64_t *payload_bytes = nullptr,
                       const HighCopyPolicy high_policy = HighCopyPolicy::Deep,
                       const bool omit_corrections = false,
                       const Span<bool> retained_corners = {},
                       SeparateCopyJournal *journal = nullptr,
                       LegacyHighCopyReuse *reuse = nullptr,
                       const Span<int> compact_order = {},
                       const bool retain_managed_high = false)
{
  if (retain_managed_high && (!journal || reuse || compact_order.is_empty() ||
                              high_policy != HighCopyPolicy::Deep)) {
    throw std::bad_alloc();
  }
  /* Explicit field copy leaves ownership with the original layer. */
  BLI_assert(dst.high_owner_runtime == nullptr);
  BLI_strncpy(dst.name, src.name, sizeof(dst.name));
  dst.strength = src.strength;
  dst.flag = src.flag;
  dst.sculpt_uid = src.sculpt_uid;
  dst.residual_stage = nullptr;
  dst.residual_stage_num = 0;
  dst.axis_stage = nullptr;
  dst.axis_stage_num = 0;
  if (!omit_corrections) {
    dst.residual_stage_num = src.residual_stage_num;
    if (src.residual_stage && src.residual_stage_num > 0 &&
        src.residual_stage_num <= residual_stage_limit &&
        MEM_allocN_len(src.residual_stage) >=
            size_t(src.residual_stage_num) * sizeof(MultiresLayerResidualStage)) {
      dst.residual_stage = copy_measured_payload(src.residual_stage, payload_bytes, journal);
    }
    else if (residual_stage_present(src)) {
      dst.residual_stage_num = -1; /* preserve invalid state, never silently empty */
    }
    dst.axis_stage_num = src.axis_stage_num;
    if (src.axis_stage && src.axis_stage_num > 0 &&
        src.axis_stage_num <= residual_stage_limit &&
        MEM_allocN_len(src.axis_stage) >=
            size_t(src.axis_stage_num) * sizeof(MultiresLayerAxisStage)) {
      dst.axis_stage = copy_measured_payload(src.axis_stage, payload_bytes, journal);
    }
    else if (axis_stage_present(src)) {
      dst.axis_stage_num = -1;
    }
  }
  dst.group_id = src.group_id;
  dst.group_flag = src.group_flag;
  BLI_strncpy(dst.group_name, src.group_name, sizeof(dst.group_name));
  dst.level = src.level;
  dst.base_verts_num = src.base_verts_num;
  dst.base_deltas = src.base_deltas ? copy_measured_payload(src.base_deltas, payload_bytes, journal) : nullptr;
  dst.grids_num = 0;
  dst.disps = nullptr;
  if (src.disps == nullptr || src.grids_num == 0) {
    return;
  }
  const bool retain_layer = retain_managed_high && NativeLayerHighRuntime::attached(src);
  if (retain_layer && !NativeLayerHighRuntime::valid_binding(src)) {
    throw std::bad_alloc(); /* Never deep-copy through a broken managed binding. */
  }
  dst.grids_num = compact_order.is_empty() ? src.grids_num : int(compact_order.size());
  dst.disps = record_copy_allocation(MEM_new_array_zeroed<MDisps>(dst.grids_num, "multires sculpt layer copy"), journal);
  for (int i = 0; i < dst.grids_num; i++) {
    const int old = compact_order.is_empty() ? i : compact_order[i];
    dst.disps[i].totdisp = src.disps[old].totdisp;
    dst.disps[i].level = src.disps[old].level;
    /* Compact Separate copies route each descriptor directly to its final slot. */
    const bool retained = retained_corners.is_empty() || retained_corners[old];
    if (retained && high_policy == HighCopyPolicy::Deep && src.disps[old].disps != nullptr) {
      if (retain_layer) {
        if (!NativeLayerHighRuntime::retain_separate_corner_prevalidated(
                src, size_t(old), dst.disps[i], journal->ledger, journal->protected_pages)) {
          throw std::bad_alloc();
        }
      }
      else if (!reuse || !reuse->copy(dst.disps[i], src.disps[old], payload_bytes)) {
        resident_high::legacy_copy_high(
            dst.disps[i], src.disps[old], payload_bytes,
            [journal](float (*address)[3]) { return record_copy_allocation(address, journal); });
      }
    }
    if (retained && src.disps[old].hidden != nullptr) {
      dst.disps[i].hidden = copy_measured_payload(src.disps[old].hidden, payload_bytes, journal);
    }
  }
}

MultiresSculptLayer *clone_detached(const MultiresSculptLayer &source)
{
  auto *layer = MEM_new<MultiresSculptLayer>("multires sculpt layer undo clone");
  copy_layer(*layer, source);
  return layer;
}

MultiresSculptLayer *clone_detached_high_reader(const MultiresSculptLayer &source)
try
{
  if (!NativeLayerHighRuntime::valid_binding(source) || correction_stage_present(source) ||
      source.base_deltas || source.base_verts_num) {
    return nullptr;
  }
  const auto release = [](MultiresSculptLayer *layer) { destroy_detached(*layer); };
  std::unique_ptr<MultiresSculptLayer, decltype(release)> reader(
      MEM_new<MultiresSculptLayer>("multires immutable High reader"), release);
  copy_layer(*reader, source, nullptr, HighCopyPolicy::Omit);
  if (!NativeLayerHighRuntime::share_reader(source, *reader)) {
    return nullptr;
  }
  return reader.release();
}
catch (const std::bad_alloc &) {
  return nullptr;
}
catch (const std::length_error &) {
  return nullptr;
}

bool legacy_high_stack_write_allowed(const MultiresModifierData &mmd)
{
  return NativeLayerHighRuntime::legacy_stack_write_allowed(mmd.sculpt_layers);
}

/* F4-B: retain actual detached DNA arrays, not just abstract keys. The
 * original High and native correction arrays remain authoritative. */
namespace {
struct DetachedSeparateRecPair {
  MultiresSculptLayer first{}, second{};
  std::vector<multires_layer_residual::ResidualKey> first_rebase, second_rebase;
  ~DetachedSeparateRecPair()
  {
    for (MultiresSculptLayer *layer : {&first, &second}) {
      MEM_SAFE_DELETE(layer->axis_stage);
      MEM_SAFE_DELETE(layer->residual_stage);
    }
  }
};
}  // namespace

bool prepare_separate_rec_proposal(
    const MultiresSculptLayer &source,
    const multires_layer_residual::SeparateCorrectionPlan &plan,
    MultiresSculptLayer &first,
    MultiresSculptLayer &second)
try
{
  namespace storage = multires_layer_residual;
  const auto empty = [&](const MultiresSculptLayer &dst) {
    return &dst != &source && dst.sculpt_uid == source.sculpt_uid &&
           dst.level == source.level && !dst.next && !dst.prev &&
           !dst.disps && !dst.grids_num && !dst.high_owner_runtime &&
           !dst.base_deltas && !dst.base_verts_num && !correction_stage_present(dst);
  };
  if (&first == &second || source.sculpt_uid <= 0 ||
      source.level < 1 || source.level > 13 ||
      !axis_stage_valid(source) || !residual_stage_valid(source) ||
      !empty(first) || !empty(second)) {
    return false;
  }
  /* Merge both ordered child lists against the original native array.
   * Check every field and both coverage directions before allocating DNA.
   * A duplicate, omission, changed bits or unexpected UID fails atomically. */
  const auto bits = [](const float *value) {
    storage::Bits result{};
    std::memcpy(result.data(), value, sizeof(float[3]));
    return result;
  };
  const auto axis_equal = [&](const MultiresLayerAxisStage &native,
                              const storage::AxisRecord &record) {
    uint32_t tangent;
    std::memcpy(&tangent, &native.tangent_z, sizeof(tangent));
    return record.layer_uid == source.sculpt_uid && record.level == source.level &&
           record.corner_id == native.corner_id && record.sample == uint32_t(native.sample) &&
           bits(native.high) == record.expected_high && tangent == record.tangent_z;
  };
  const auto low_equal = [&](const MultiresLayerResidualStage &native,
                             const storage::Record &record) {
    return record.layer_uid == source.sculpt_uid && record.level == source.level &&
           record.corner_id == native.corner_id && record.sample == uint32_t(native.sample) &&
           bits(native.high) == record.expected_high && bits(native.low) == record.low;
  };
  const auto split = [](const auto *native, const int count,
                        const auto &a, const auto &b, auto equal,
                        auto &out_a, auto &out_b) {
    if (count < 0 || a.size() > size_t(count) || b.size() != size_t(count) - a.size()) {
      return false;
    }
    out_a.reserve(a.size());
    out_b.reserve(b.size());
    size_t i = 0, j = 0;
    for (int k = 0; k < count; ++k) {
      const auto &row = native[k];
      const bool in_a = i < a.size() && equal(row, a[i]);
      const bool in_b = j < b.size() && equal(row, b[j]);
      if (in_a == in_b) return false;
      if (in_a) {
        out_a.push_back(row);
        ++i;
      }
      else {
        out_b.push_back(row);
        ++j;
      }
    }
    return i == a.size() && j == b.size();
  };
  std::vector<MultiresLayerAxisStage> axis_a, axis_b;
  std::vector<MultiresLayerResidualStage> low_a, low_b;
  if (!split(source.axis_stage, source.axis_stage_num, plan.first.axis, plan.second.axis,
             axis_equal, axis_a, axis_b) ||
      !split(source.residual_stage, source.residual_stage_num, plan.first.low, plan.second.low,
             low_equal, low_a, low_b)) {
    return false;
  }

  DetachedSeparateRecPair staged;
  for (auto *dst : {&staged.first, &staged.second}) {
    dst->level = source.level;
    dst->sculpt_uid = source.sculpt_uid;
  }
  const auto fill = [](MultiresSculptLayer &dst, const auto &axis, const auto &low) {
    return (axis.empty() || axis_stage_set_detached(
                dst, Span<MultiresLayerAxisStage>(axis.data(), axis.size()))) &&
           (low.empty() || residual_stage_set_detached(
                dst, Span<MultiresLayerResidualStage>(low.data(), low.size()))) &&
           axis_stage_valid(dst) && residual_stage_valid(dst);
  };
  if (!fill(staged.first, axis_a, low_a) || !fill(staged.second, axis_b, low_b)) {
    return false;
  }
  const auto matches = [&](const MultiresSculptLayer &dst,
                           const storage::CorrectionState &expected) {
    if (size_t(dst.axis_stage_num) != expected.axis.size() ||
        size_t(dst.residual_stage_num) != expected.low.size()) return false;
    for (int i = 0; i < dst.axis_stage_num; ++i) {
      if (!axis_equal(dst.axis_stage[i], expected.axis[i])) return false;
    }
    for (int i = 0; i < dst.residual_stage_num; ++i) {
      if (!low_equal(dst.residual_stage[i], expected.low[i])) return false;
    }
    return true;
  };
  if (!matches(staged.first, plan.first) || !matches(staged.second, plan.second)) {
    return false;
  }
  /* Independent owners, exact record fields and no allocations during
   * the two-destination transfer. These are still unresolved proposals. */
  const auto exchange = [](MultiresSculptLayer &dst, MultiresSculptLayer &src) noexcept {
    using std::swap;
    swap(dst.axis_stage, src.axis_stage);
    swap(dst.axis_stage_num, src.axis_stage_num);
    swap(dst.residual_stage, src.residual_stage);
    swap(dst.residual_stage_num, src.residual_stage_num);
  };
  exchange(first, staged.first);
  exchange(second, staged.second);
  return true;
}
catch (...) {
  return false;
}

/* Prepare and retain both native REC proposals through the detached HIGH
 * probe. Every record remains an unresolved numeric dependency. */
static bool prepare_high_separate_correction_proposals(
    const MultiresModifierData &mmd,
    const Mesh &mesh,
    const std::vector<size_t> &first,
    const std::vector<size_t> &second,
    std::vector<std::unique_ptr<DetachedSeparateRecPair>> &out)
try
{
  if (!mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num != mesh.corners_num ||
      mesh.corners_num <= 0 ||
      MEM_allocN_len(mmd.sculpt_corner_ids) < size_t(mesh.corners_num) * sizeof(int)) {
    return false;
  }
  std::vector<int> first_ids, second_ids;
  const auto resolve = [&](const std::vector<size_t> &indices, std::vector<int> &ids) {
    ids.reserve(indices.size());
    for (const size_t index : indices) {
      if (index >= size_t(mesh.corners_num)) return false;
      ids.push_back(mmd.sculpt_corner_ids[index]);
    }
    return true;
  };
  if (!resolve(first, first_ids) || !resolve(second, second_ids)) return false;
  std::vector<multires_layer_residual::SeparateLayerPlan> candidate;
  if (!separate_correction_storage_plan(mmd, mesh, first_ids, second_ids, candidate)) {
    return false;
  }
  /* Negative REC binding witness: a duplicate persistent corner must never
   * be accepted as a complete disjoint partition. Keep the valid plan intact. */
  if (first_ids.empty() || second_ids.empty()) return false;
  auto invalid_second = second_ids;
  invalid_second.front() = first_ids.front();
  std::vector<multires_layer_residual::SeparateLayerPlan> rejected;
  if (separate_correction_storage_plan(mmd, mesh, first_ids, invalid_second, rejected)) {
    return false;
  }
  std::vector<std::unique_ptr<DetachedSeparateRecPair>> prepared;
  prepared.reserve(candidate.size());
  size_t axis_count = 0, low_count = 0, rebase_count = 0;
  size_t plan_index = 0;
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (!correction_stage_present(layer)) continue;
    if (plan_index >= candidate.size() || candidate[plan_index].uid != layer.sculpt_uid) {
      return false;
    }
    const auto &plan = candidate[plan_index++].split;
    auto pair = std::make_unique<DetachedSeparateRecPair>();
    for (auto *dst : {&pair->first, &pair->second}) {
      dst->sculpt_uid = layer.sculpt_uid;
      dst->level = layer.level;
    }
    if (!prepare_separate_rec_proposal(layer, plan, pair->first, pair->second)) return false;
    axis_count += size_t(pair->first.axis_stage_num) + size_t(pair->second.axis_stage_num);
    low_count += size_t(pair->first.residual_stage_num) + size_t(pair->second.residual_stage_num);
    pair->first_rebase = plan.first_rebase;
    pair->second_rebase = plan.second_rebase;
    rebase_count += pair->first_rebase.size() + pair->second_rebase.size();
    prepared.push_back(std::move(pair));
  }
  if (plan_index != candidate.size()) return false;
  out.swap(prepared);
  std::fprintf(stderr,
               "[BSE_HIGH_SEPARATE_REC_STAGE] layers=%zu axis=%zu low=%zu rebase=%zu copied_bytes=%zu publish=0\n",
               out.size(), axis_count, low_count, rebase_count,
               axis_count * sizeof(MultiresLayerAxisStage) +
                   low_count * sizeof(MultiresLayerResidualStage));
  return true;
}
catch (const std::bad_alloc &) {
  return false;
}
catch (const std::length_error &) {
  return false;
}

bool probe_high_separate_partition(MultiresModifierData &mmd,
                                   const std::vector<size_t> &first,
                                   const std::vector<size_t> &second,
                                   const size_t fail_before_layer)
try
{
  std::vector<MultiresSculptLayer *> sources;
  std::vector<MultiresSculptLayer *> temporary;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (!layer.disps && layer.grids_num == 0 && !layer.high_owner_runtime) continue;
    if (layer.high_owner_runtime && !NativeLayerHighRuntime::writable_binding(layer)) return false;
    sources.push_back(&layer);
    if (!layer.high_owner_runtime) temporary.push_back(&layer);
  }
  if (sources.empty() || !NativeLayerHighRuntime::adopt_writable_stack(sources)) return false;
  struct RestoreLegacy {
    const std::vector<MultiresSculptLayer *> &layers;
    ~RestoreLegacy()
    {
      if (!NativeLayerHighRuntime::restore_exclusive_stack(layers)) {
        std::terminate();
      }
    }
  } restore{temporary};
  return NativeLayerHighRuntime::probe_detached_partition_stack(sources, first, second, fail_before_layer);
}
catch (const std::bad_alloc &) {
  return false;
}
catch (const std::length_error &) {
  return false;
}

bool probe_high_separate_partition_with_rec(MultiresModifierData &mmd,
                                            const Mesh &mesh,
                                            const std::vector<size_t> &first,
                                            const std::vector<size_t> &second,
                                            const size_t fail_before_layer)
{
  std::vector<std::unique_ptr<DetachedSeparateRecPair>> proposals;
  if (!prepare_high_separate_correction_proposals(mmd, mesh, first, second, proposals)) {
    return false;
  }
  return probe_high_separate_partition(mmd, first, second, fail_before_layer);
}

/* F4 terminal experiment: the expensive independent rebase/REC oracle has
 * already run. Substitute only byte-identical HIGH pages at the last
 * reversible boundary; never use this to avoid numerical validation. */
namespace {
class ExactSeparateHighReuse final : public SeparateHighReuse {
 public:
  struct ParkedPage {
    MDisps *slot;
    float (*page)[3];
  };
  std::vector<MultiresSculptLayer *> source, first, second;
  std::vector<ParkedPage> parked;
  NativeLayerHighRuntime::PartitionJournal journal;
  size_t bytes = 0;
  bool armed = false;

  ~ExactSeparateHighReuse() override { rollback(); }

  size_t reused_bytes() const noexcept override { return bytes; }

  void rollback() noexcept override
  {
    if (!armed) return;
    journal.rollback();
    for (const auto *group : {&first, &second}) {
      for (auto *layer : *group) {
        if (!NativeLayerHighRuntime::retire(*layer)) std::terminate();
      }
    }
    for (const auto &entry : parked) {
      if (entry.slot->disps) std::terminate();
      entry.slot->disps = entry.page;
    }
    armed = false;
  }

  void publish() noexcept override
  {
    if (!armed || !journal.pending()) std::terminate();
    journal.publish();
    /* The independent pre-rebase/rebase candidates are no longer needed.
     * Keep each parked allocation until the actual post-MemFile commit. */
    for (const auto &entry : parked) {
      if (entry.page) MEM_delete(entry.page);
    }
    armed = false;
  }
};
}  // namespace

std::unique_ptr<SeparateHighReuse> begin_separate_high_reuse(
    const Mesh &source_mesh,
    MultiresModifierData &source,
    const Mesh &first_mesh,
    MultiresModifierData &first,
    const Mesh &second_mesh,
    MultiresModifierData &second)
try
{
  if (&source == &first || &source == &second || &first == &second ||
      source.totlvl != 3 || source_mesh.corners_num != 32 || source_mesh.faces_num != 8 ||
      first_mesh.corners_num != 16 || first_mesh.faces_num != 4 ||
      second_mesh.corners_num != 16 || second_mesh.faces_num != 4 ||
      !source.sculpt_layers.is_single() || !correction_stage_present(source) ||
      !separate_pair_ownership_valid(source_mesh, source, first_mesh, first, second_mesh, second) ||
      !separate_channel_subset_matches(source_mesh, source, first_mesh, first) ||
      !separate_channel_subset_matches(source_mesh, source, second_mesh, second)) {
    return nullptr;
  }
  std::unordered_map<int, size_t> by_id;
  for (int i = 0; i < source_mesh.corners_num; ++i) {
    if (source.sculpt_corner_ids[i] <= 0 ||
        !by_id.emplace(source.sculpt_corner_ids[i], size_t(i)).second) return nullptr;
  }
  std::vector<unsigned char> seen(size_t(source_mesh.corners_num), 0);
  std::vector<size_t> first_map, second_map;
  const auto map = [&](const MultiresModifierData &child, std::vector<size_t> &out) {
    out.reserve(child.sculpt_corner_ids_num);
    for (int i = 0; i < child.sculpt_corner_ids_num; ++i) {
      const auto it = by_id.find(child.sculpt_corner_ids[i]);
      if (it == by_id.end() || seen[it->second]) return false;
      seen[it->second] = 1;
      out.push_back(it->second);
    }
    return true;
  };
  if (!map(first, first_map) || !map(second, second_map) ||
      std::find(seen.begin(), seen.end(), 0) != seen.end()) return nullptr;

  auto reuse = std::make_unique<ExactSeparateHighReuse>();
  auto *a = static_cast<MultiresSculptLayer *>(first.sculpt_layers.first);
  auto *b = static_cast<MultiresSculptLayer *>(second.sculpt_layers.first);
  auto *src = static_cast<MultiresSculptLayer *>(source.sculpt_layers.first);
  if (!src || !a || !b || !NativeLayerHighRuntime::writable_binding(*src) ||
      NativeLayerHighRuntime::attached(*a) || NativeLayerHighRuntime::attached(*b)) {
    return nullptr;
  }
  reuse->source.push_back(src);
  reuse->first.push_back(a);
  reuse->second.push_back(b);
  reuse->parked.reserve(first_map.size() + second_map.size());
  const auto park_plan = [&](MultiresSculptLayer &child, const std::vector<size_t> &indices) {
    if (!child.disps || size_t(child.grids_num) != indices.size()) return false;
    for (size_t i = 0; i < indices.size(); ++i) {
      const MDisps &old = src->disps[indices[i]];
      MDisps &dst = child.disps[i];
      /* Layer visibility is not yet a qualified persistence lane. Native
       * Mesh visibility and masks remain in their independently verified
       * CustomData allocations. Never discard an existing hidden page. */
      if (old.hidden || dst.hidden || old.level != 3 || dst.level != old.level ||
          old.totdisp != 25 || dst.totdisp != old.totdisp ||
          bool(old.disps) != bool(dst.disps)) return false;
      if (old.disps) {
        constexpr size_t logical = 25 * sizeof(float[3]);
        if (old.disps == dst.disps || MEM_allocN_len(old.disps) < logical ||
            MEM_allocN_len(dst.disps) < logical ||
            std::memcmp(old.disps, dst.disps, logical) != 0) return false;
        reuse->bytes += logical;
      }
      reuse->parked.push_back({&dst, dst.disps});
    }
    return true;
  };
  if (!park_plan(*a, first_map) || !park_plan(*b, second_map) || !reuse->bytes) {
    return nullptr;
  }
  /* No changes above this boundary. On any refusal below, the scoped
   * owner restores the original legacy child addresses. */
  for (const auto &entry : reuse->parked) entry.slot->disps = nullptr;
  reuse->armed = true;
  if (!NativeLayerHighRuntime::bind_partition_reader_stack(
          reuse->source, reuse->first, reuse->second, first_map, second_map) ||
      !NativeLayerHighRuntime::begin_partition_journal(
          reuse->source, reuse->first, reuse->second, first_map, second_map, reuse->journal)) {
    return nullptr;
  }
  return reuse;
}
catch (...) {
  return nullptr;
}

bool high_stack_transfer_allowed(const MultiresModifierData &mmd)
{
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.high_owner_runtime && !NativeLayerHighRuntime::writable_binding(layer)) {
      return false;
    }
  }
  return true;
}

/* C02.6-A: no payload copies; publish count only after full admission. */
bool adopt_high_stack_for_native(MultiresModifierData &mmd, size_t &r_masters)
try
{
  std::vector<MultiresSculptLayer *> layers;
  layers.reserve(mmd.sculpt_layers.count());
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (!layer.disps && layer.grids_num == 0) {
      continue;
    }
    layers.push_back(&layer);
  }
  if (layers.empty() || !NativeLayerHighRuntime::adopt_writable_stack(layers)) {
    return false;
  }
  r_masters = layers.size();
  return true;
}
catch (const std::bad_alloc &) {
  return false;
}
catch (const std::length_error &) {
  return false;
}

/* FINAL-A05: internal bridge for a future verified structural boundary.
 * The caller must retire borrowed evaluator/CCG aliases, invalidate caches
 * and serialize mutation through the subsequent legacy operation.
 * This helper deliberately does not infer quiescence from a modifier flag. */
bool materialize_high_stack_for_legacy(MultiresModifierData &mmd,
                                       const size_t copy_budget,
                                       size_t &r_copied_bytes)
try
{
  std::vector<MultiresSculptLayer *> layers;
  layers.reserve(mmd.sculpt_layers.count());
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    layers.push_back(&layer);
  }
  return NativeLayerHighRuntime::materialize_writable_stack(
      layers, copy_budget, r_copied_bytes);
}
catch (const std::bad_alloc &) {
  return false;
}
catch (const std::length_error &) {
  return false;
}

void destroy_detached(MultiresSculptLayer &layer)
{
  free_layer(layer);
  MEM_delete(&layer);
}

void detach(MultiresModifierData &mmd, MultiresSculptLayer &layer)
{
  /* Undo can transfer a still-live descriptor into another owner. Its
   * address is not proof of the old cache's owner or payload epoch. */
  weight_hot_delta_cache_invalidate(&layer);
  BLI_remlink(&mmd.sculpt_layers, &layer);
  mmd.sculpt_layer_recording = 0;
}

MultiresSculptLayer *duplicate(MultiresModifierData &mmd, const MultiresSculptLayer &source)
{
  mmd.sculpt_layer_recording = 0;
  auto *layer = MEM_new<MultiresSculptLayer>("multires sculpt layer duplicate");
  copy_layer(*layer, source);
  assign_new_layer_uid(mmd, *layer);
  /* A fresh UID is mandatory for duplicating nonempty staging. */
  if (correction_stage_present(*layer) && !layer->sculpt_uid) {
    free_layer(*layer);
    MEM_delete(layer);
    return nullptr;
  }
  BLI_insertlinkafter(&mmd.sculpt_layers, const_cast<MultiresSculptLayer *>(&source), layer);
  BLI_uniquename(&mmd.sculpt_layers,
                 layer,
                 "Layer",
                 '.',
                 offsetof(MultiresSculptLayer, name),
                 sizeof(layer->name));
  mmd.sculpt_layer_active = BLI_findindex(&mmd.sculpt_layers, layer);
  return layer;
}

static void copy_impl(MultiresModifierData &dst, const MultiresModifierData &src,
                      const bool omit_high, const bool omit_color_faceset = false,
                      const bool omit_corrections = false,
                      const Span<bool> retained_corners = {},
                      SeparateCopyJournal *journal = nullptr,
                      LegacyHighCopyReuse *reuse = nullptr,
                      const bool share_managed_high = false,
                      const Span<int> compact_order = {},
                      const bool retain_separate_high = false)
{
  if (retain_separate_high && (!journal || omit_high || share_managed_high ||
                               reuse || compact_order.is_empty())) {
    throw std::bad_alloc();
  }
  const auto fixture_read = subdiv::displacement_lock_multires_fixture_read();
  static const bool trace = [] {
    const char *fixture = std::getenv("T1539_AUDIT11_FIXTURE");
    const bool disposable = fixture && std::strcmp(fixture, "1") == 0;
    const char *probe = std::getenv("BLENDER_MULTIRES_LAYER_COPY_TRACE_AUDIT17");
    return disposable && probe && std::strcmp(probe, "1") == 0;
  }();
  const double start = trace ? BLI_time_now_seconds() : 0.0;
  uint64_t layer_bytes = 0, color_bytes = 0, face_set_bytes = 0, binding_bytes = 0;
  /* LAYER_WEIGHT_CACHE_SCOPE_FIX_V1: copy creates a new payload; source is unchanged. */
  /* The caller must make sure the destination does not own a previous layer list.
   * Do not call clear() here: after a generic modifier copy the destination list may
   * temporarily contain the source pointers. */
  dst.sculpt_layers.clear_no_delete();
  dst.sculpt_color_attributes.clear_no_delete();
  /* Generic modifier copies are shallow: do not free the source binding. */
  const auto compact_count = [&](const int count) {
    return compact_order.is_empty() || count == 0 ? count : int(compact_order.size());
  };
  if (!compact_order.is_empty()) {
    dst.sculpt_corner_ids_num = int(compact_order.size());
    dst.sculpt_corner_ids = record_copy_allocation(
        MEM_new_array<int>(compact_order.size(), "Separate final corner binding"), journal);
    for (const int i : compact_order.index_range()) {
      dst.sculpt_corner_ids[i] = src.sculpt_corner_ids[compact_order[i]];
    }
    binding_bytes += size_t(dst.sculpt_corner_ids_num) * sizeof(int);
  }
  else {
    dst.sculpt_corner_ids = src.sculpt_corner_ids ? copy_measured_payload(src.sculpt_corner_ids, trace ? &binding_bytes : nullptr, journal) : nullptr;
    dst.sculpt_corner_ids_num = src.sculpt_corner_ids_num;
  }
  BLI_strncpy(dst.sculpt_color_attribute, src.sculpt_color_attribute,
              sizeof(dst.sculpt_color_attribute));
  if (!omit_color_faceset) for (const MultiresColorAttribute &source : src.sculpt_color_attributes) {
    auto *destination = record_copy_allocation(MEM_new<MultiresColorAttribute>("Polypaint attribute copy"), journal);
    BLI_strncpy(destination->name, source.name, sizeof(destination->name));
    destination->grids_num = compact_count(source.grids_num);
    destination->level = source.level;
    if (source.grids && source.grids_num > 0) {
      destination->grids = record_copy_allocation(MEM_new_array_zeroed<MultiresColorGrid>(
          destination->grids_num, "Polypaint attribute directory copy"), journal);
      for (int i = 0; i < destination->grids_num; i++) {
        const int old = compact_order.is_empty() ? i : compact_order[i];
        if (!retained_corners.is_empty() && !retained_corners[old]) {
          continue; /* Zero descriptor: discarded by native remap. */
        }
        /* Never put the source's owning pointer in a destination slot,
         * even temporarily while cloning the inactive color master. */
        destination->grids[i].level = source.grids[old].level;
        destination->grids[i].totcolor = source.grids[old].totcolor;
        destination->grids[i].colors = source.grids[old].colors ?
            copy_measured_payload(source.grids[old].colors, trace ? &color_bytes : nullptr, journal) : nullptr;
      }
    }
    BLI_addtail(&dst.sculpt_color_attributes, destination);
  }
  dst.sculpt_color_grids = nullptr;
  dst.sculpt_color_grids_num = 0;
  dst.sculpt_color_level = 0;
  dst.sculpt_face_set_grids = nullptr;
  dst.sculpt_face_set_grids_num = 0;
  dst.sculpt_face_set_level = 0;
  dst.sculpt_layer_active = src.sculpt_layer_active;
  dst.sculpt_layer_recording = src.sculpt_layer_recording;
  dst.sculpt_layer_uid_high_water = src.sculpt_layer_uid_high_water;
  for (const MultiresSculptLayer &src_layer : src.sculpt_layers) {
    if (share_managed_high && !omit_high && !omit_corrections &&
        retained_corners.is_empty() && compact_order.is_empty() && !journal && !reuse) {
      if (MultiresSculptLayer *reader = clone_detached_high_reader(src_layer)) {
        BLI_addtail(&dst.sculpt_layers, reader);
        continue;
      }
    }
    auto *dst_layer = record_copy_allocation(MEM_new<MultiresSculptLayer>("multires sculpt layer copy"), journal);
    copy_layer(*dst_layer, src_layer, trace ? &layer_bytes : nullptr,
               omit_high ? HighCopyPolicy::Omit : HighCopyPolicy::Deep, omit_corrections, retained_corners, journal, reuse, compact_order,
               retain_separate_high);
    BLI_addtail(&dst.sculpt_layers, dst_layer);
  }
  if (!omit_color_faceset && src.sculpt_color_grids && src.sculpt_color_grids_num > 0) {
    dst.sculpt_color_grids = record_copy_allocation(MEM_new_array_zeroed<MultiresColorGrid>(
        compact_count(src.sculpt_color_grids_num), "multires polypaint copy"), journal);
    dst.sculpt_color_grids_num = compact_count(src.sculpt_color_grids_num);
    dst.sculpt_color_level = src.sculpt_color_level;
    for (int i = 0; i < dst.sculpt_color_grids_num; i++) {
      const int old = compact_order.is_empty() ? i : compact_order[i];
      if (!retained_corners.is_empty() && !retained_corners[old]) {
        continue;
      }
      dst.sculpt_color_grids[i].totcolor = src.sculpt_color_grids[old].totcolor;
      dst.sculpt_color_grids[i].level = src.sculpt_color_grids[old].level;
      if (src.sculpt_color_grids[old].colors) {
        dst.sculpt_color_grids[i].colors = copy_measured_payload(src.sculpt_color_grids[old].colors, trace ? &color_bytes : nullptr, journal);
      }
    }
  }
  if (!omit_color_faceset && src.sculpt_face_set_grids && src.sculpt_face_set_grids_num > 0) {
    dst.sculpt_face_set_grids = record_copy_allocation(MEM_new_array<MultiresFaceSetGrid>(
        compact_count(src.sculpt_face_set_grids_num), "multires face set copy"), journal);
    dst.sculpt_face_set_grids_num = compact_count(src.sculpt_face_set_grids_num);
    dst.sculpt_face_set_level = src.sculpt_face_set_level;
    for (int i = 0; i < dst.sculpt_face_set_grids_num; i++) {
      const int old = compact_order.is_empty() ? i : compact_order[i];
      if (!retained_corners.is_empty() && !retained_corners[old]) {
        /* Keep a valid uniform descriptor, including the source schema.
         * Native preflight still rejects unproven cell orientation. */
        dst.sculpt_face_set_grids[i] = {};
        dst.sculpt_face_set_grids[i].level = src.sculpt_face_set_grids[old].level;
        dst.sculpt_face_set_grids[i].storage_version = src.sculpt_face_set_grids[old].storage_version;
        dst.sculpt_face_set_grids[i].uniform_id = 1;
        continue;
      }
      dst.sculpt_face_set_grids[i].totid = src.sculpt_face_set_grids[old].totid;
      dst.sculpt_face_set_grids[i].level = src.sculpt_face_set_grids[old].level;
      dst.sculpt_face_set_grids[i].uniform_id = src.sculpt_face_set_grids[old].uniform_id;
      dst.sculpt_face_set_grids[i].storage_version = src.sculpt_face_set_grids[old].storage_version;
      if (src.sculpt_face_set_grids[old].ids) {
        dst.sculpt_face_set_grids[i].ids = copy_measured_payload(src.sculpt_face_set_grids[old].ids, trace ? &face_set_bytes : nullptr, journal);
      }
    }
  }
  dst.sculpt_layer_active = dst.sculpt_layers.is_empty() ? 0 :
                               std::clamp(dst.sculpt_layer_active, 0, dst.sculpt_layers.count() - 1);
  if (trace) {
    std::printf("[AUDIT17_LAYER_COPY] layers=%d layer_bytes=%llu color_bytes=%llu "
                "face_set_bytes=%llu binding_bytes=%llu copy_ms=%.3f authority=0\n",
                src.sculpt_layers.count(),
                static_cast<unsigned long long>(layer_bytes),
                static_cast<unsigned long long>(color_bytes),
                static_cast<unsigned long long>(face_set_bytes),
                static_cast<unsigned long long>(binding_bytes),
                (BLI_time_now_seconds() - start) * 1000.0);
    std::fflush(stdout);
  }
}

void copy(MultiresModifierData &dst, const MultiresModifierData &src)
{
  copy_impl(dst,src,false);
}

void copy_after_generic(MultiresModifierData &dst,
                        const MultiresModifierData &src,
                        const bool reuse_high,
                        FunctionRef<void()> generic_copy,
                        const bool share_managed_high)
{
  const auto fixture_read = subdiv::displacement_lock_multires_fixture_read();
  /* H04 diagnostic: distinguish a never-populated evaluated destination from
   * one containing layer descriptors but no resident HIGH pages. Read only:
   * never resurrect pages or change the lifetime of evaluated data here. */
  const int destination_layers_before = dst.sculpt_layers.count();
  const int source_layers_before = src.sculpt_layers.count();
  uint64_t destination_resident_pages_before = 0;
  for (const MultiresSculptLayer &layer : dst.sculpt_layers) {
    if (layer.disps && layer.grids_num > 0) {
      for (int i = 0; i < layer.grids_num; ++i) {
        destination_resident_pages_before += uint64_t(layer.disps[i].disps != nullptr);
      }
    }
  }
  const bool destination_runtime_before = dst.modifier.runtime != nullptr;
  LegacyHighCopyReuse pool;
  bool admitted = false;
  if (reuse_high) {
    try {
      admitted = pool.prepare(dst, src);
    }
    catch (const std::bad_alloc &) {
      /* Preparation is read-only until its final non-throwing transfer. */
    }
    catch (const std::length_error &) {
    }
  }
  /* Generic modifier copy first retires destination runtime and clears
   * owned storage, then shallow-copies DNA. Do not clear the layers early. */
  generic_copy();
  /* Empty evaluated destinations cannot donate legacy pages. When the caller
   * explicitly enables managed HIGH sharing as well, use the existing
   * detached-reader CoW implementation instead of forcing a deep copy.
   * clone_detached_high_reader() admits only safely managed sources and
   * falls back to deep copying for unsupported layers. A populated legacy
   * destination still uses the exclusive pool and never shares pages. */
  const bool managed_empty_fallback = reuse_high && !admitted &&
                                      destination_layers_before == 0 &&
                                      share_managed_high;
  copy_impl(dst, src, false, false, false, {}, nullptr, admitted ? &pool : nullptr,
            (share_managed_high && !reuse_high) || managed_empty_fallback);
  /* H04 L5: record actual managed reader bindings, not merely an enabled
   * fallback. A zero count means the source was not shareable and the deep
   * copy path remained necessary. No ownership transition is performed here. */
  if (managed_empty_fallback) {
    int source_managed_layers = 0;
    int destination_reader_layers = 0;
    for (const MultiresSculptLayer &layer : src.sculpt_layers) {
      source_managed_layers += int(NativeLayerHighRuntime::writable_binding(layer));
    }
    for (const MultiresSculptLayer &layer : dst.sculpt_layers) {
      destination_reader_layers += int(NativeLayerHighRuntime::attached(layer));
    }
    std::printf("[HIGH_COW01_MANAGED_L5] source_managed_layers=%d "
                "destination_reader_layers=%d source_layers=%d destination_layers=%d\\n",
                source_managed_layers, destination_reader_layers,
                source_layers_before, dst.sculpt_layers.count());
    std::fflush(stdout);
  }
  if (reuse_high) {
    std::printf("[HIGH_COW01_EXCLUSIVE_REUSE] admitted=%d pages=%llu bytes=%llu aliases=0 "
                "reason=%s matched_layers=%llu matched_pages=%llu "
                "rejected_layers=%llu rejected_pages=%llu "
                "dst_layers_before=%d dst_pages_before=%llu src_layers_before=%d "
                "dst_runtime_before=%d managed_empty_fallback=%d\n",
                int(admitted), static_cast<unsigned long long>(pool.pages),
                static_cast<unsigned long long>(pool.bytes), pool.rejection,
                static_cast<unsigned long long>(pool.matching_layers),
                static_cast<unsigned long long>(pool.matching_pages),
                static_cast<unsigned long long>(pool.rejected_layer_layout),
                static_cast<unsigned long long>(pool.rejected_page_layout),
                destination_layers_before,
                static_cast<unsigned long long>(destination_resident_pages_before),
                source_layers_before, int(destination_runtime_before), int(managed_empty_fallback));
    std::fflush(stdout);
  }
}

static bool copy_separate_subset_impl(MultiresModifierData &dst,
                                  const MultiresModifierData &src,
                                  const std::vector<int> &selected_ids,
                                  const bool omit_corrections,
                                  const multires_layer_residual::SeparateOwnedPages &protected_pages,
                                  multires_layer_residual::SeparateAllocationLedger &ledger,
                                  Mesh *final_mesh,
                                  const bool retain_managed_high)
{
  if (retain_managed_high && (!final_mesh ||
      std::getenv("BLENDER_MULTIRES_SEPARATE_REMAP_FAIL_AFTER") ||
      std::getenv("BLENDER_MULTIRES_SEPARATE_COPY_FAIL_AFTER"))) {
    return false;
  }
  /* Only after source census and exact two-child identity partition. The
   * caller owns a disarmed destination; no writes on admission failure. */
  if (&dst == &src || !dst.sculpt_layers.is_empty() ||
      !dst.sculpt_color_attributes.is_empty() || dst.sculpt_color_grids ||
      dst.sculpt_face_set_grids || dst.sculpt_corner_ids ||
      dst.sculpt_color_grids_num || dst.sculpt_face_set_grids_num || dst.sculpt_corner_ids_num ||
      !src.sculpt_corner_ids || src.sculpt_corner_ids_num <= 0 ||
      selected_ids.empty() || selected_ids.size() >= size_t(src.sculpt_corner_ids_num) ||
      selected_ids.front() <= 0 || !std::is_sorted(selected_ids.begin(), selected_ids.end()) ||
      std::adjacent_find(selected_ids.begin(), selected_ids.end()) != selected_ids.end())
  {
    return false;
  }
  Array<bool> retained(src.sculpt_corner_ids_num, false);
  size_t found = 0;
  for (const int corner : retained.index_range()) {
    retained[corner] = std::binary_search(selected_ids.begin(), selected_ids.end(),
                                          src.sculpt_corner_ids[corner]);
    found += retained[corner];
  }
  if (found != selected_ids.size()) {
    return false;
  }
  for (const MultiresSculptLayer &layer : src.sculpt_layers) {
    if (layer.grids_num != src.sculpt_corner_ids_num || !layer.disps ||
        layer.base_deltas || layer.base_verts_num ||
        (!omit_corrections && correction_stage_present(layer)))
    {
      return false;
    }
  }
  const auto valid_directory = [&](const auto *directory, const int count) {
    return directory ? count == src.sculpt_corner_ids_num : count == 0;
  };
  if (!valid_directory(src.sculpt_color_grids, src.sculpt_color_grids_num) ||
      !valid_directory(src.sculpt_face_set_grids, src.sculpt_face_set_grids_num) ||
      !faceset_remap_descriptors_valid(src, src.sculpt_corner_ids_num) ||
      faceset_remap_orientation_unproven(src))
  {
    return false;
  }
  for (const MultiresColorAttribute &attribute : src.sculpt_color_attributes) {
    if (!valid_directory(attribute.grids, attribute.grids_num)) {
      return false;
    }
  }
  /* This entry point is used only by the opt-in Separate diagnostic.
   * Fault injection is bounded; ordinary copy never creates this journal. */
  size_t fail_after = 0;
  if (const char *fault = std::getenv("BLENDER_MULTIRES_SEPARATE_COPY_FAIL_AFTER")) {
    char *end = nullptr;
    const long count = std::strtol(fault, &end, 10);
    if (end == fault || *end != '\0' || count < 1 || count > 1000000) {
      return false;
    }
    fail_after = size_t(count);
  }
  SeparateCopyJournal journal{ledger, protected_pages, fail_after};
  try {
    /* Keep the legacy route for the existing remap-stage fault qualification. */
    if (final_mesh && !std::getenv("BLENDER_MULTIRES_SEPARATE_REMAP_FAIL_AFTER")) {
      const auto reader = final_mesh->attributes().lookup<int>(corner_id_attribute, AttrDomain::Corner);
      if (!reader || final_mesh->corners_num != int(selected_ids.size()) ||
          corner_id_counter(*final_mesh) < 0) {
        return false;
      }
      const VArraySpan<int> ids(reader.varray);
      if (ids.size() != final_mesh->corners_num) return false;
      std::unordered_map<int, int> source_index;
      source_index.reserve(selected_ids.size());
      int max_source_id = 0;
      for (int old = 0; old < src.sculpt_corner_ids_num; old++) {
        const int id = src.sculpt_corner_ids[old];
        max_source_id = std::max(max_source_id, id);
        if (retained[old] && !source_index.emplace(id, old).second) return false;
      }
      Array<int> order(ids.size());
      for (const int i : order.index_range()) {
        const auto it = source_index.find(ids[i]);
        if (it == source_index.end()) return false;
        order[i] = it->second;
        source_index.erase(it);
      }
      if (!source_index.empty()) return false;
      copy_impl(dst, src, false, false, omit_corrections, {}, &journal, nullptr, false,
                order.as_span(), retain_managed_high);
      /* Preserve the source high-water mark even if the child omits the largest ID.
       * The Mesh is detached; any later refusal discards it together with the pair. */
      corner_id_counter_set(*final_mesh, max_source_id);
    }
    else {
      copy_impl(dst, src, false, false, omit_corrections, retained.as_span(), &journal);
    }
  }
  catch (...) {
    /* The pair-wide journal owns raw allocations, including unlinked nodes.
     * Disarm this partial graph; the caller must abandon the pair. */
    multires_layer_residual::forget_borrowed_separate_companions(dst);
    return false;
  }
  return true; /* The pair-wide journal remains the only cleanup authority. */
}

bool copy_separate_private_subset(MultiresModifierData &dst,
                                  const MultiresModifierData &src,
                                  const std::vector<int> &selected_ids,
                                  const bool omit_corrections,
                                  const multires_layer_residual::SeparateOwnedPages &protected_pages,
                                  multires_layer_residual::SeparateAllocationLedger &ledger,
                                  Mesh *final_mesh)
{
  return copy_separate_subset_impl(dst, src, selected_ids, omit_corrections,
                                   protected_pages, ledger, final_mesh, false);
}

/* Managed candidates remain detached and ledger-owned. Do not pass them to
 * legacy remap or destruction until the managed handoff is installed. */
[[maybe_unused]] static bool copy_separate_managed_subset(
    MultiresModifierData &dst, const MultiresModifierData &src,
    const std::vector<int> &selected_ids, const bool omit_corrections,
    const multires_layer_residual::SeparateOwnedPages &protected_pages,
    multires_layer_residual::SeparateAllocationLedger &ledger, Mesh *final_mesh)
{
  return copy_separate_subset_impl(dst, src, selected_ids, omit_corrections,
                                   protected_pages, ledger, final_mesh, true);
}

/* F5-C04-B3c: pair admission is atomic with respect to the detached
 * companion graphs. The caller must discard both detached meshes on failure.
 * No legacy destruction or rebase is permitted before this gate succeeds. */
bool copy_separate_managed_pair(
    MultiresModifierData &first, MultiresModifierData &second,
    const MultiresModifierData &source,
    const std::vector<int> &first_ids, const std::vector<int> &second_ids,
    const bool omit_corrections,
    const multires_layer_residual::SeparateOwnedPages &protected_pages,
    multires_layer_residual::SeparateAllocationLedger &ledger,
    Mesh *first_mesh, Mesh *second_mesh)
{
  const auto empty = [](const MultiresModifierData &mmd) {
    return mmd.sculpt_layers.is_empty() && mmd.sculpt_color_attributes.is_empty() &&
           !mmd.sculpt_color_grids && !mmd.sculpt_face_set_grids &&
           !mmd.sculpt_corner_ids && !mmd.sculpt_color_grids_num &&
           !mmd.sculpt_face_set_grids_num && !mmd.sculpt_corner_ids_num;
  };
  if (&first == &second || &first == &source || &second == &source ||
      !first_mesh || !second_mesh || first_mesh == second_mesh ||
      ledger.size() || ledger.shared_size() || !empty(first) || !empty(second) ||
      !source.sculpt_corner_ids || source.sculpt_corner_ids_num <= 0 ||
      size_t(source.sculpt_corner_ids_num) > MEM_allocN_len(source.sculpt_corner_ids) / sizeof(int) ||
      first_ids.size() > size_t(source.sculpt_corner_ids_num) ||
      second_ids.size() != size_t(source.sculpt_corner_ids_num) - first_ids.size()) {
    return false;
  }
  try {
    std::vector<int> source_ids(source.sculpt_corner_ids,
                                source.sculpt_corner_ids + source.sculpt_corner_ids_num);
    auto first_partition = first_ids;
    auto second_partition = second_ids;
    if (!multires_layer_residual::separate_corner_partition_valid(
            source_ids, first_partition, second_partition)) {
      return false;
    }
    if (copy_separate_managed_subset(first, source, first_ids, omit_corrections,
                                     protected_pages, ledger, first_mesh) &&
        copy_separate_managed_subset(second, source, second_ids, omit_corrections,
                                     protected_pages, ledger, second_mesh) &&
        separate_managed_pair_provenance_valid(first, second, ledger)) {
      return true;
    }
  }
  catch (...) {
    /* The ledger remains the sole cleanup authority. */
  }
  multires_layer_residual::forget_borrowed_separate_companions(first);
  multires_layer_residual::forget_borrowed_separate_companions(second);
  ledger.dispose_all();
  return false;
}

bool copy_separate_private_full(MultiresModifierData &dst,
                                const MultiresModifierData &src,
                                const multires_layer_residual::SeparateOwnedPages &protected_pages,
                                multires_layer_residual::SeparateAllocationLedger &ledger)
{
  if (&dst == &src || ledger.size() || !dst.sculpt_layers.is_empty() ||
      !dst.sculpt_color_attributes.is_empty() || dst.sculpt_color_grids ||
      dst.sculpt_face_set_grids || dst.sculpt_corner_ids ||
      dst.sculpt_color_grids_num || dst.sculpt_face_set_grids_num || dst.sculpt_corner_ids_num ||
      !src.sculpt_corner_ids || src.sculpt_corner_ids_num <= 0 ||
      dst.totlvl != src.totlvl)
  {
    return false;
  }
  SeparateCopyJournal journal{ledger, protected_pages, 0};
  try {
    copy_impl(dst, src, false, false, false, {}, &journal);
    MultiresModifierData empty{};
    if (separate_modifier_pair_provenance_valid(dst, empty, ledger)) return true;
  }
  catch (...) {
    /* The independent journal, not a possibly partial graph, owns cleanup. */
  }
  multires_layer_residual::forget_borrowed_separate_companions(dst);
  return false;
}

void copy_rc2_private_without_high(MultiresModifierData &dst,const MultiresModifierData &src,
                                  const bool omit_color_faceset)
{
  copy_impl(dst,src,true,omit_color_faceset);
}

bool bake_shrinkwrap_to_active(Depsgraph *depsgraph,
                              Object &object,
                              const bool respect_mask,
                              bool &r_used_mask)
try
{
  weight_hot_delta_cache_invalidate();
  r_used_mask = false;
  auto *mmd = reinterpret_cast<MultiresModifierData *>(
      BKE_modifiers_findby_type(&object, eModifierType_Multires));
  Mesh *mesh = BKE_mesh_from_object(&object);
  if (!depsgraph || !mmd || !mesh || !mmd->sculpt_shrinkwrap_target ||
      !std::isfinite(mmd->sculpt_shrinkwrap_strength) ||
      mmd->sculpt_shrinkwrap_strength <= 0.0f || mmd->totlvl < 0 || mmd->totlvl > 13 ||
      correction_stage_present(*mmd)) {
    return false;
  }
  MultiresSculptLayer *layer = active(*mmd);
  if (!layer || !NativeLayerHighRuntime::legacy_write_allowed(*layer) ||
      !(layer->flag & MULTIRES_SCULPT_LAYER_VISIBLE) ||
      !std::isfinite(layer->strength) || std::abs(layer->strength) < 1e-8f) {
    return false;
  }
  MultiresModifierData settings = dna::shallow_copy(*mmd);
  settings.sculpt_shrinkwrap_enabled = 1;
  for (const MultiresSculptLayer &entry : mmd->sculpt_layers) {
    if (!std::isfinite(entry.strength) ||
        (entry.base_deltas &&
         (entry.base_verts_num != mesh->verts_num ||
          MEM_allocN_len(entry.base_deltas) < size_t(mesh->verts_num) * sizeof(float[3])))) {
      return false;
    }
  }
  Mesh *cage = BKE_mesh_copy_for_eval(*mesh);
  if (!cage) {
    return false;
  }
  BLI_SCOPED_DEFER([&]() { BKE_id_free(nullptr, cage); });
  if (!base_deltas_apply(*mmd, cage->vert_positions_for_write())) {
    return false;
  }
  cage->tag_positions_changed();
  if (mmd->sculptlvl == 0 || mmd->totlvl == 0) {
    const Array<float3> original = cage->vert_positions();
    if (!shrinkwrap_mesh(depsgraph, object, settings, *cage, respect_mask)) {
      return false;
    }
    const VArray<float> masks = mesh->attributes().lookup_or_default<float>(
        ".sculpt_mask", AttrDomain::Point, 0.0f).varray;
    Array<float3> translations(mesh->verts_num);
    Array<int> indices(mesh->verts_num);
    bool used_mask = false;
    for (const int i : translations.index_range()) {
      translations[i] = cage->vert_positions()[i] - original[i];
      indices[i] = i;
      used_mask |= respect_mask && masks[i] > 0.0f;
    }
    if (layer->base_verts_num != 0 && layer->base_verts_num != mesh->verts_num) {
      return false;
    }
    /* The existing record kernel validates all candidates before writing.
     * Allocate missing L0 data detached so a rejected record cannot leave
     * an empty newly allocated live layer. */
    /* Borrow only the fields read by base_deltas_ensure/record.
     * Do not duplicate the layer's list links or HR owner pointers. */
    MultiresSculptLayer staged{};
    staged.base_deltas = layer->base_deltas;
    staged.base_verts_num = layer->base_verts_num;
    staged.flag = layer->flag;
    staged.strength = layer->strength;
    const bool missing_base = layer->base_deltas == nullptr;
    BLI_SCOPED_DEFER([&]() {
      if (missing_base && staged.base_deltas) {
        MEM_delete(staged.base_deltas);
      }
    });
    if (!base_deltas_ensure(staged, mesh->verts_num) ||
        !base_deltas_record(staged, indices, translations)) {
      return false;
    }
    if (missing_base) {
      layer->base_deltas = staged.base_deltas;
      staged.base_deltas = nullptr;
    }
    layer->base_verts_num = staged.base_verts_num;
    base_ensure_vertex_ids(*mesh);
    r_used_mask = used_mask;
    return true;
  }
  if (!layer->disps || layer->grids_num != mesh->corners_num || layer->grids_num <= 0 ||
      layer->level != mmd->totlvl || layer->level < 1 ||
      MEM_allocN_len(layer->disps) < size_t(layer->grids_num) * sizeof(MDisps)) {
    return false;
  }
  const int side = subdiv::grid_size_from_level(layer->level);
  const int area = side * side;
  const int64_t total = int64_t(layer->grids_num) * area;
  if (total > INT_MAX) {
    return false;
  }
  /* Sparse null pages are valid zero contributions during evaluation.
   * Do not change their ownership before the full bake is qualified. */
  for (const int g : IndexRange(layer->grids_num)) {
    const MDisps &grid = layer->disps[g];
    if (grid.level != layer->level || grid.totdisp != area ||
        (grid.disps && MEM_allocN_len(grid.disps) < size_t(area) * sizeof(float[3]))) {
      return false;
    }
  }
  subdiv::Settings subdiv_settings;
  BKE_multires_subdiv_settings_init(&subdiv_settings, mmd);
  subdiv::Subdiv *subdiv = subdiv::new_from_mesh(&subdiv_settings, cage);
  if (!subdiv) {
    return false;
  }
  BLI_SCOPED_DEFER([&]() {
    if (subdiv) {
      subdiv::free(subdiv);
    }
  });
  subdiv::displacement_attach_from_multires(
      subdiv, cage, mmd, multires_texture_mapping_matrix(*mmd, object));
  SubdivToCCGSettings ccg_settings{};
  ccg_settings.resolution = (1 << mmd->totlvl) + 1;
  ccg_settings.need_normal = true;
  ccg_settings.need_mask = respect_mask &&
      CustomData_has_layer(&mesh->corner_data, CD_GRID_PAINT_MASK);
  if (!subdiv::eval_begin_from_mesh(subdiv, cage, subdiv::SUBDIV_EVALUATOR_TYPE_CPU)) {
    return false;
  }
  SubdivCCGMaskEvaluator mask_evaluator{};
  const bool has_mask = ccg_settings.need_mask &&
      BKE_subdiv_ccg_mask_init_from_paint(&mask_evaluator, cage);
  BLI_SCOPED_DEFER([&]() {
    if (has_mask) {
      mask_evaluator.free(&mask_evaluator);
    }
  });
  /* BKE_subdiv_to_ccg takes ownership even when grid evaluation fails. */
  subdiv::Subdiv *owned_subdiv = subdiv;
  subdiv = nullptr;
  std::unique_ptr<SubdivCCG> ccg_owner = BKE_subdiv_to_ccg(
      *owned_subdiv, ccg_settings, *cage, has_mask ? &mask_evaluator : nullptr);
  if (!ccg_owner) {
    return false;
  }
  SubdivCCG &ccg = *ccg_owner;
  if (ccg.grids_num != layer->grids_num || ccg.grid_area != area ||
      ccg.positions.size() != total ||
      (!ccg.masks.is_empty() && ccg.masks.size() != total)) {
    return false;
  }
  Array<float3> deltas = ccg.positions;
  if (!shrinkwrap_ccg(depsgraph, object, settings, *cage, ccg, respect_mask)) {
    return false;
  }
  MultiresReshapeContext context{};
  if (!multires_reshape_context_create_from_ccg(&context, &ccg, mesh, mmd->totlvl)) {
    return false;
  }
  BLI_SCOPED_DEFER([&]() { multires_reshape_context_free(&context); });
  const float inv = 1.0f / float(side - 1);
  bool used_mask = false;
  for (const int g : IndexRange(layer->grids_num)) {
    const MDisps &grid = layer->disps[g];
    for (int y = 0; y < side; y++) {
      for (int x = 0; x < side; x++) {
        const int j = y * side + x;
        const int64_t i = int64_t(g) * area + j;
        const GridCoord coord{g, float(x)*inv, float(y)*inv};
        float3 P;
        float3x3 tangent;
        multires_reshape_evaluate_base_mesh_limit_at_grid(&context, &coord, P, tangent);
        const float3 movement = ccg.positions[i] - deltas[i];
        const float determinant = math::determinant(tangent);
        if (!std::isfinite(determinant)) {
          return false;
        }
        const float3 delta = std::abs(determinant) < 1e-12f ? float3(0.0f) :
            math::invert(tangent) * (movement / layer->strength);
        for (int axis = 0; axis < 3; axis++) {
          const float old = grid.disps ? grid.disps[j][axis] : 0.0f;
          deltas[i][axis] = old + delta[axis];
          if (!std::isfinite(deltas[i][axis])) {
            return false;
          }
        }
        used_mask |= respect_mask && !ccg.masks.is_empty() && ccg.masks[i] > 0.0f;
      }
    }
  }
  /* Reuse the initial position snapshot as the final candidate. Allocate
   * only missing pages, detached, and publish after all allocations succeed. */
  Array<float (*)[3]> staged_pages(layer->grids_num, nullptr);
  BLI_SCOPED_DEFER([&]() {
    for (auto *page : staged_pages) {
      if (page) {
        MEM_delete(page);
      }
    }
  });
  for (const int g : IndexRange(layer->grids_num)) {
    if (!layer->disps[g].disps) {
      staged_pages[g] = MEM_new_array_uninitialized<float[3]>(area, "staged Shrinkwrap bake");
      if (!staged_pages[g]) {
        return false;
      }
      std::memcpy(staged_pages[g], deltas.data() + int64_t(g) * area, size_t(area) * sizeof(float3));
    }
  }
  for (const int g : IndexRange(layer->grids_num)) {
    MDisps &grid = layer->disps[g];
    if (grid.disps) {
      std::memcpy(grid.disps, deltas.data() + int64_t(g) * area, size_t(area) * sizeof(float3));
    }
    else {
      resident_high::legacy_publish_missing(grid, staged_pages[g]);
    }
  }
  r_used_mask = used_mask;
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

bool bake_texture_displacement_to_active(Depsgraph *depsgraph,
                                         Object &object,
                                         const bool respect_mask,
                                         bool &r_used_mask)
try
{
  weight_hot_delta_cache_invalidate();
  r_used_mask = false;
  MultiresModifierData *mmd = reinterpret_cast<MultiresModifierData *>(
      BKE_modifiers_findby_type(&object, eModifierType_Multires));
  Mesh *mesh = BKE_mesh_from_object(&object);
  if (!depsgraph || !mmd || !mesh || !mmd->sculpt_displacement_enabled ||
      !mmd->sculpt_displacement_texture ||
      !std::isfinite(mmd->sculpt_displacement_strength) ||
      !std::isfinite(mmd->sculpt_displacement_midlevel) ||
      mmd->sculpt_displacement_strength == 0.0f || correction_stage_present(*mmd)) {
    return false;
  }

  MultiresSculptLayer *layer = active(*mmd);
  if (!layer || !NativeLayerHighRuntime::legacy_write_allowed(*layer) ||
      (layer->flag & MULTIRES_SCULPT_LAYER_VISIBLE) == 0 ||
      layer->disps == nullptr || layer->grids_num != mesh->corners_num ||
      layer->grids_num <= 0 || layer->level < 1 || layer->level > 13 ||
      !std::isfinite(layer->strength) || std::abs(layer->strength) <= 1e-8f ||
      MEM_allocN_len(layer->disps) < size_t(layer->grids_num) * sizeof(MDisps)) {
    return false;
  }
  const int side = subdiv::grid_size_from_level(layer->level);
  const int area = side * side;
  const GridPaintMask *masks = respect_mask ? static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh->corner_data, CD_GRID_PAINT_MASK)) : nullptr;
  if (masks && MEM_allocN_len(masks) < size_t(layer->grids_num) * sizeof(GridPaintMask)) {
    return false;
  }
  /* Validate all descriptors before allocating or sampling a candidate. */
  for (const int g : IndexRange(layer->grids_num)) {
    const MDisps &grid = layer->disps[g];
    if (grid.level != layer->level || grid.totdisp != area ||
        (grid.disps && MEM_allocN_len(grid.disps) < size_t(area) * sizeof(float[3]))) {
      return false;
    }
    if (masks && masks[g].data) {
      if (masks[g].level < 1 || masks[g].level > 13) {
        return false;
      }
      const int mask_side = CCG_grid_size(masks[g].level);
      if (MEM_allocN_len(masks[g].data) < size_t(mask_side) * mask_side * sizeof(float)) {
        return false;
      }
    }
  }

  MultiresReshapeContext reshape_context{};
  if (!multires_reshape_context_create_from_object(&reshape_context, depsgraph, &object, mmd)) {
    return false;
  }
  BLI_SCOPED_DEFER([&]() { multires_reshape_context_free(&reshape_context); });
  const Object *object_eval = DEG_get_evaluated(depsgraph, &object);
  if (!object_eval || !reshape_context.base_mesh || !reshape_context.subdiv) {
    return false;
  }
  const Object *map_eval = mmd->sculpt_displacement_map_object ?
      DEG_get_evaluated(depsgraph, mmd->sculpt_displacement_map_object) : nullptr;
  const float4x4 texture_matrix = multires_texture_mapping_matrix(*mmd, *object_eval, map_eval);
  /* The binding belongs to this synchronous evaluator, not to the master.
   * Resolve the named UV channel once, not once per lattice sample. */
  const MultiresTextureEvaluation texture =
      multires_texture_evaluation(*reshape_context.base_mesh, *mmd);
  if (!texture.active) {
    return false;
  }
  const float inv = 1.0f / float(side - 1);
  const float inv_strength = 1.0f / layer->strength;
  bool used_mask = false;

  /* Existing pages only change Z: stage one float per sample. Missing
   * pages own their detached candidate directly, with no second Z array.
   * No live layer stores are permitted until all samples are finite. */
  Array<Array<float>> staged_z(layer->grids_num);
  Array<float (*)[3]> staged_pages(layer->grids_num, nullptr);
  BLI_SCOPED_DEFER([&]() {
    for (auto *page : staged_pages) {
      if (page) {
        MEM_delete(page);
      }
    }
  });
  for (const int g : IndexRange(layer->grids_num)) {
    const MDisps &grid = layer->disps[g];
    if (grid.disps) {
      staged_z[g].reinitialize(area);
    }
    else {
      staged_pages[g] = MEM_new_array_zeroed<float[3]>(area, "staged texture displacement bake");
      if (!staged_pages[g]) {
        return false;
      }
    }
    for (int y = 0; y < side; y++) {
      for (int x = 0; x < side; x++) {
        const int i = y * side + x;
        const GridCoord grid_coord{g, float(x) * inv, float(y) * inv};
        const PTexCoord ptex = multires_reshape_grid_coord_to_ptex(&reshape_context, &grid_coord);
        float influence = 1.0f;
        if (masks && masks[g].data) {
          const GridPaintMask &mask_grid = masks[g];
          const int mask_side = CCG_grid_size(mask_grid.level);
          const int mx = std::clamp(int(std::round(float(x) * float(mask_side - 1) * inv)),
                                    0, mask_side - 1);
          const int my = std::clamp(int(std::round(float(y) * float(mask_side - 1) * inv)),
                                    0, mask_side - 1);
          const float value = mask_grid.data[my * mask_side + mx];
          if (!std::isfinite(value)) {
            return false;
          }
          const float mask = std::clamp(value, 0.0f, 1.0f);
          used_mask |= mask > 0.0f;
          influence = 1.0f - mask;
        }
        const float delta = multires_texture_displacement_sample(
            texture, *reshape_context.subdiv, ptex.ptex_face_index, ptex.u, ptex.v, &texture_matrix) *
            influence;
        const float old_z = grid.disps ? grid.disps[i][2] : 0.0f;
        const float candidate = old_z + delta * inv_strength;
        if (!std::isfinite(candidate)) {
          return false;
        }
        if (grid.disps) {
          staged_z[g][i] = candidate;
        }
        else {
          staged_pages[g][i][2] = candidate;
        }
      }
    }
  }
  /* Publish with no allocation or texture sampling. */
  for (const int g : IndexRange(layer->grids_num)) {
    MDisps &grid = layer->disps[g];
    if (grid.disps) {
      for (const int i : IndexRange(area)) {
        grid.disps[i][2] = staged_z[g][i];
      }
    }
    else {
      resident_high::legacy_publish_missing(grid, staged_pages[g]);
    }
  }
  r_used_mask = used_mask;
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

/* V4.5a sparse Sculpt Layer foundation.
 *
 * The MDisps descriptor array stays dense and cheap, while the high-resolution float[3] payload
 * can be materialized one CCG grid at a time. A null payload is semantically an all-zero layer
 * contribution for that grid. */
static float (*grid_ensure_impl(MultiresSculptLayer &layer,
                                const int corner,
                                const bool invalidate_cache))[3]
{
  /* This legacy API returns a mutable raw alias. Until regional admission
   * is wired into the caller, do not expose an attached High mirror. */
  if (!NativeLayerHighRuntime::legacy_write_allowed(layer) ||
      layer.disps == nullptr || layer.grids_num <= 0 ||
      MEM_allocN_len(layer.disps) / sizeof(MDisps) < size_t(layer.grids_num) || corner < 0 ||
      corner >= layer.grids_num || layer.level <= 0 || layer.level > 13)
  {
    return nullptr;
  }

  const int side = subdiv::grid_size_from_level(layer.level);
  if (side < 2) {
    return nullptr;
  }
  const int area = side * side;

  MDisps &grid = layer.disps[corner];

  /* Future sparse layers initialize descriptor metadata up front. Be tolerant of a completely
   * empty descriptor as well, so old/new construction paths converge here safely. */
  if (grid.disps == nullptr && grid.totdisp == 0 && grid.level == 0) {
    grid.totdisp = area;
    grid.level = layer.level;
  }

  if (grid.level != layer.level || grid.totdisp != area ||
      (grid.disps && MEM_allocN_len(grid.disps) / sizeof(float[3]) < size_t(area))) {
    return nullptr;
  }

  if (grid.disps == nullptr) {
    resident_high::legacy_allocate_missing(grid, area, true, "multires sparse sculpt layer grid");
    if (invalidate_cache) {
      weight_hot_delta_cache_invalidate(&layer);
    }
  }

  return grid.disps;
}

float (*grid_ensure(MultiresSculptLayer &layer, const int corner))[3]
{
  return grid_ensure_impl(layer, corner, true);
}

float (*grid_ensure_deferred_cache_invalidation(MultiresSculptLayer &layer,
                                                const int corner))[3]
{
  return grid_ensure_impl(layer, corner, false);
}
bool sample_tangent(const MultiresSculptLayer &layer,
                    const int corner,
                    const int /*grid_size*/,
                    const float grid_u,
                    const float grid_v,
                    float r_tangent_D[3])
{
  if ((layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) == 0 || layer.disps == nullptr ||
      corner < 0 || corner >= layer.grids_num || (layer.level <= 0 || layer.level > 13) ||
      !std::isfinite(layer.strength) || !std::isfinite(grid_u) || !std::isfinite(grid_v) ||
      layer.disps[corner].disps == nullptr)
  {
    return false;
  }
  const MDisps &grid = layer.disps[corner];
  const int layer_grid_size = subdiv::grid_size_from_level(layer.level);
  if (grid.level != layer.level || grid.totdisp != layer_grid_size * layer_grid_size) {
    return false;
  }
  /* Sample in normalized grid coordinates. This deliberately allows a layer to be
   * stored at a different level than the currently evaluated sculpt level. */
  const float fx = std::clamp(grid_u * float(layer_grid_size - 1),
                              0.0f,
                              float(layer_grid_size - 1));
  const float fy = std::clamp(grid_v * float(layer_grid_size - 1),
                              0.0f,
                              float(layer_grid_size - 1));
  const int x0 = int(std::floor(fx));
  const int y0 = int(std::floor(fy));
  const int x1 = std::min(x0 + 1, layer_grid_size - 1);
  const int y1 = std::min(y0 + 1, layer_grid_size - 1);
  const float tx = fx - float(x0);
  const float ty = fy - float(y0);
  const float *v00 = grid.disps[y0 * layer_grid_size + x0];
  const float *v10 = grid.disps[y0 * layer_grid_size + x1];
  const float *v01 = grid.disps[y1 * layer_grid_size + x0];
  const float *v11 = grid.disps[y1 * layer_grid_size + x1];
  float sampled[3];
  for (int axis = 0; axis < 3; axis++) {
    if (!std::isfinite(v00[axis]) || !std::isfinite(v10[axis]) ||
        !std::isfinite(v01[axis]) || !std::isfinite(v11[axis])) {
      return false;
    }
    const float a = std::lerp(v00[axis], v10[axis], tx);
    const float b = std::lerp(v01[axis], v11[axis], tx);
    sampled[axis] = std::lerp(a, b, ty) * layer.strength;
    if (!std::isfinite(sampled[axis])) {
      return false;
    }
  }
  std::copy_n(sampled, 3, r_tangent_D);
  return true;
}



/* Support is rebuilt from current coarse inputs. Address/count equality
 * cannot certify in-place key/topology edits or a replaced resource. */
struct ShapeKeySupport {
  int affected_vert_count = 0;
  Vector<int> dirty_faces;
  Vector<int> dirty_grids;
};

static bool shape_key_local_trace_enabled()
{
  const char *value = BLI_getenv("BLENDER_SHAPEKEY_LOCAL_TRACE");
  return value != nullptr && value[0] != '\0' && value[0] != '0';
}

bool shape_key_fast_update(Object &object, Key &key, KeyBlock &key_block)
{
  const double total_start = BLI_time_now_seconds();

  if ((object.mode & OB_MODE_SCULPT) == 0 || object.type != OB_MESH ||
      object.runtime == nullptr || object.runtime->sculpt_session == nullptr ||
      key.type != KEY_RELATIVE || key.refkey == &key_block ||
      multires_publication_recovery_required(object))
  {
    return false;
  }

  if (key_block.flag & KEYBLOCK_MUTE) {
    return true;
  }

  SculptSession &ss = *object.runtime->sculpt_session;
  SubdivCCG *ccg = ss.subdiv_ccg;
  bke::pbvh::Tree *pbvh = bke::object::pbvh_get(object);
  if (ccg == nullptr || ccg->subdiv == nullptr || pbvh == nullptr ||
      pbvh->type() != bke::pbvh::Type::Grids || ss.cache != nullptr ||
      ss.filter_cache != nullptr || ss.expand_cache != nullptr)
  {
    return false;
  }

  if (ccg->dirty.coords || ccg->dirty.hidden || ccg->dirty.masks) {
    return false;
  }

  Mesh *mesh = id_cast<Mesh *>(object.data);
  if (mesh == nullptr || mesh->verts_num <= 0 || mesh->faces_num <= 0 ||
      ccg->grids_num != mesh->corners_num || ID_REAL_USERS(&mesh->id) != 1 ||
      mesh->id.lib || CustomData_external_test(&mesh->corner_data, CD_MDISPS))
  {
    return false;
  }

  MultiresModifierData *mmd = nullptr;
  for (ModifierData &md : object.modifiers) {
    if ((md.mode & eModifierMode_Realtime) == 0) {
      continue;
    }
    if (md.type == eModifierType_Multires) {
      mmd = reinterpret_cast<MultiresModifierData *>(&md);
      break;
    }
    return false;
  }
  if (mmd == nullptr || ss.multires_modifier != mmd || mmd->totlvl <= 0 ||
      ccg->level != mmd->sculptlvl || mmd->sculpt_shrinkwrap_enabled) {
    return false;
  }

  bke::subdiv::Settings settings{};
  BKE_multires_subdiv_settings_init(&settings, mmd);
  if (!bke::subdiv::topology_matches_mesh(*ccg->subdiv, settings, *mesh)) {
    return false;
  }

  KeyBlock *relative = BKE_keyblock_find_by_index(&key, key_block.relative);
  if (relative == nullptr || key_block.data == nullptr || relative->data == nullptr ||
      key_block.totelem != mesh->verts_num || relative->totelem != mesh->verts_num)
  {
    return false;
  }

  const double support_start = BLI_time_now_seconds();
  ShapeKeySupport support;
  {
    const Span<float3> key_data(static_cast<const float3 *>(key_block.data), key_block.totelem);
    const Span<float3> relative_data(static_cast<const float3 *>(relative->data), relative->totelem);

    Vector<int> affected_verts;
    for (const int vert : IndexRange(mesh->verts_num)) {
      bool changed = false;
      for (const int axis : IndexRange(3)) {
        const float value = key_data[vert][axis];
        const float reference = relative_data[vert][axis];
        if (!std::isfinite(value) || !std::isfinite(reference)) {
          return false;
        }
        changed |= value != reference;
      }
      if (changed) {
        affected_verts.append(vert);
        support.affected_vert_count++;
      }
    }

    if (support.affected_vert_count == 0) {
      return true;
    }

    const OffsetIndices faces = mesh->faces();
    const Span<int> corner_verts = mesh->corner_verts();
    const GroupedSpan<int> vert_to_face = mesh->vert_to_face_map();

    /* SHAPEKEY_DIRTY_SUPPORT_V27
     *
     * A regular Catmull-Clark/B-spline patch influenced by a coarse vertex is
     * covered by the directly incident faces plus one vertex-adjacent face
     * ring. The old path expanded two complete rings, which is deliberately
     * conservative but often evaluates substantially more CCG patches.
     *
     * Keep the tighter one-ring support in regular quad regions, then restore
     * the second ring only around extraordinary/boundary/non-quad topology.
     * This preserves a conservative halo around poles while avoiding a global
     * second-ring expansion on ordinary surface regions.
     *
     * Debug override:
     *   BLENDER_SHAPEKEY_DIRTY_SUPPORT=1  -> force one ring
     *   BLENDER_SHAPEKEY_DIRTY_SUPPORT=2  -> force legacy two rings
     *   unset / anything else             -> topology-aware auto mode
     */
    int support_mode = 0; /* 0 = topology-aware auto. */
    if (const char *support_env = BLI_getenv("BLENDER_SHAPEKEY_DIRTY_SUPPORT")) {
      if (support_env[0] == '1' && support_env[1] == '\0') {
        support_mode = 1;
      }
      else if (support_env[0] == '2' && support_env[1] == '\0') {
        support_mode = 2;
      }
    }

    const auto incident = [&](const int vert, const auto &visit) {
      for (const int face : vert_to_face[vert]) {
        visit(face);
      }
    };
    const auto neighbors = [&](const int face, const auto &visit) {
      for (const int corner : faces[face]) {
        incident(corner_verts[corner], visit);
      }
    };
    const auto irregular = [&](const int face) {
      if (faces[face].size() != 4) {
        return true;
      }
      for (const int corner : faces[face]) {
        if (vert_to_face[corner_verts[corner]].size() != 4) {
          return true;
        }
      }
      return false;
    };

    const bool trace_support = shape_key_local_trace_enabled();
    const shape_support::Result region = shape_support::build(
        mesh->faces_num, affected_verts, incident, neighbors, irregular, support_mode, trace_support);
    if (trace_support) {
      const int final_count = int(region.faces.size());
      const char *mode_name = support_mode == 1 ? "RING1" :
                              support_mode == 2 ? "LEGACY2" : "AUTO";
      std::printf(
          "[SHAPEKEY_SUPPORT] mode=%s direct=%d ring1=%d irregular=%d "
          "final=%d legacy=%d saved=%d\n",
          mode_name,
          region.direct,
          region.ring1,
          region.irregular,
          final_count,
          region.legacy,
          std::max(0, region.legacy - final_count));
    }
    support.dirty_faces.reserve(region.faces.size());
    for (const int face : region.faces) {
      support.dirty_faces.append(face);
    }

    if (support.dirty_faces.is_empty()) {
      return false;
    }

    /* SHAPEKEY_BROAD_FAST_V271
     *
     * The previous V2 cache rejected any support region >= 50% of the coarse
     * mesh. That cutoff was intentionally conservative, but it also forces a
     * full depsgraph rebuild for broad facial/body Shape Keys even though the
     * existing CCG can still be refreshed safely in-place.
     *
     * Default to allowing the complete coarse-face range through the in-place
     * path. A diagnostic cap can still be requested with:
     *
     *   BLENDER_SHAPEKEY_LOCAL_MAX_PERCENT=50
     *   BLENDER_SHAPEKEY_LOCAL_MAX_PERCENT=75
     *   BLENDER_SHAPEKEY_LOCAL_MAX_PERCENT=90
     *   BLENDER_SHAPEKEY_LOCAL_MAX_PERCENT=95
     *   BLENDER_SHAPEKEY_LOCAL_MAX_PERCENT=100
     *
     * This is a performance policy only; all of the existing correctness
     * guards remain unchanged.
     */
    int max_local_percent = 100;
    if (const char *value = BLI_getenv("BLENDER_SHAPEKEY_LOCAL_MAX_PERCENT")) {
      int parsed = 0;
      bool valid = value[0] != '\0';
      for (int i = 0; value[i] != '\0'; i++) {
        if (value[i] < '0' || value[i] > '9') {
          valid = false;
          break;
        }
        parsed = parsed * 10 + int(value[i] - '0');
        if (parsed > 1000) {
          valid = false;
          break;
        }
      }
      if (valid) {
        max_local_percent = std::clamp(parsed, 1, 100);
      }
    }

    const int64_t support_percent_num =
        int64_t(support.dirty_faces.size()) * int64_t(100);
    const int64_t support_percent_den = int64_t(mesh->faces_num);
    const bool broad_fallback =
        support_percent_num > support_percent_den * int64_t(max_local_percent);

    if (shape_key_local_trace_enabled()) {
      const double ratio = mesh->faces_num > 0 ?
          (100.0 * double(support.dirty_faces.size()) / double(mesh->faces_num)) :
          100.0;
      std::printf(
          "[SHAPEKEY_SUPPORT_LIMIT] faces=%d/%d ratio=%.2f%% max=%d%% action=%s\n",
          int(support.dirty_faces.size()),
          mesh->faces_num,
          ratio,
          max_local_percent,
          broad_fallback ? "FALLBACK" : "LOCAL");
    }

    if (broad_fallback) {
      return false;
    }

    for (const int face : support.dirty_faces) {
      for (const int grid : faces[face]) {
        support.dirty_grids.append(grid);
      }
    }

  }

  const double support_ms = (BLI_time_now_seconds() - support_start) * 1000.0;

  /* Resolve the exact coarse support and PBVH publication footprint before
   * any evaluator or CCG writes. A nonempty node set alone is not coverage. */
  const double coverage_start = BLI_time_now_seconds();
  const OffsetIndices publication_faces = mesh->faces();
  int previous_face = -1;
  int64_t grid_cursor = 0;
  for (const int face : support.dirty_faces) {
    if (face <= previous_face || face >= publication_faces.size()) {
      return false;
    }
    previous_face = face;
    for (const int grid : publication_faces[face]) {
      if (grid < 0 || grid >= ccg->grids_num ||
          grid_cursor >= support.dirty_grids.size() ||
          support.dirty_grids[grid_cursor] != grid)
      {
        return false;
      }
      ++grid_cursor;
    }
  }
  if (grid_cursor == 0 || grid_cursor != support.dirty_grids.size()) {
    return false;
  }

  IndexMaskMemory face_memory;
  const IndexMask face_mask = IndexMask::from_indices(support.dirty_faces.as_span(), face_memory);
  Set<int> dirty_grids;
  if (!BKE_subdiv_ccg_region_grid_footprint(*ccg, face_mask, dirty_grids)) {
    return false;
  }

  const Span<bke::pbvh::GridsNode> nodes = pbvh->nodes<bke::pbvh::GridsNode>();
  IndexMaskMemory node_memory;
  Vector<int> indexed_nodes;
  const Span<int> inverse = pbvh->grid_to_node_index();
  /* Honor the explicit benchmark switch; default retains the indexed path.
   * Snapshot getenv before any later query on MSVC. */
  const char *index_env = BLI_getenv("BLENDER_SHAPEKEY_PBVH_INDEX");
  const bool index_enabled = !index_env || index_env[0] != '0';
  bool use_index = index_enabled && !inverse.is_empty() && inverse.size() == ccg->grids_num;
  if (use_index) {
    for (int grid : dirty_grids) {
      if (grid < 0 || grid >= inverse.size() || inverse[grid] < 0 ||
          inverse[grid] >= nodes.size())
      {
        use_index = false;
        break;
      }
      indexed_nodes.append(inverse[grid]);
    }
    std::sort(indexed_nodes.begin(), indexed_nodes.end());
    indexed_nodes.resize(std::unique(indexed_nodes.begin(), indexed_nodes.end()) -
                         indexed_nodes.begin());
  }
  const auto scan_nodes = [&]() {
    return IndexMask::from_predicate(
        nodes.index_range(),
        node_memory,
        [&](const int node_i) {
          for (const int grid : nodes[node_i].grids()) {
            if (dirty_grids.contains(grid)) {
              return true;
            }
          }
          return false;
        },
        exec_mode::grain_size(1));
  };
  const IndexMask changed_nodes = use_index ?
      IndexMask::from_indices(indexed_nodes.as_span(), node_memory) : scan_nodes();
  const char *verify_index_env = BLI_getenv("BLENDER_SHAPEKEY_PBVH_INDEX_VERIFY");
  /* Consume immediately: BLI_getenv reuses a static buffer on MSVC. */
  const bool verify_index = !verify_index_env || verify_index_env[0] != '0';
  /* Until the native partition-writer census is closed, cross-check by
   * default. Explicit zero is benchmark-only and is not an admission proof. */
  if (use_index && verify_index) {
    const IndexMask scanned = scan_nodes();
    if (scanned.size() != changed_nodes.size()) {
      return false;
    }
    for (const int64_t i : scanned.index_range()) {
      if (scanned[i] != changed_nodes[i]) {
        return false;
      }
    }
  }
  if (changed_nodes.is_empty()) {
    return false;
  }

  if (shape_key_local_trace_enabled()) {
    std::printf("[SHAPEKEY_PBVH_INDEX] mode=%s nodes=%d\n",
                use_index ? (verify_index ? "VERIFY" : "FAST") :
                            "SCAN",
                int(changed_nodes.size()));
  }
  BitVector<> covered_grids(ccg->grids_num, false);
  bool valid_nodes = true;
  changed_nodes.foreach_index([&](const int node_i) {
    for (const int grid : nodes[node_i].grids()) {
      if (grid < 0 || grid >= ccg->grids_num) {
        valid_nodes = false;
        continue;
      }
      if (dirty_grids.contains(grid)) {
        if (covered_grids[grid]) {
          valid_nodes = false;
        }
        covered_grids[grid].set();
      }
    }
  });
  if (!valid_nodes) {
    return false;
  }
  for (const int grid : dirty_grids) {
    if (!covered_grids[grid]) {
      return false;
    }
  }
  const double coverage_ms = (BLI_time_now_seconds() - coverage_start) * 1000.0;

  const double cage_start = BLI_time_now_seconds();
  Array<float3> cage_positions(mesh->verts_num);
  int evaluated_verts = 0;
  if (BKE_key_evaluate_object_ex(&object,
                                 &evaluated_verts,
                                 reinterpret_cast<float *>(cage_positions.data()),
                                 sizeof(float3) * size_t(cage_positions.size()),
                                 std::nullopt,
                                 nullptr) == nullptr ||
      evaluated_verts != mesh->verts_num)
  {
    return false;
  }

  /* Compose directly into private coarse controls. OpenSubdiv accepts a position
   * override; topology, UVs and vertex attributes remain on the read-only mesh.
   * No temporary Mesh ID, CustomData copy or mesh position tagging is needed. */
  if (!base_deltas_apply(*mmd, cage_positions.as_mutable_span())) {
    return false;
  }
  for (const float3 &control : cage_positions) {
    for (const int axis : IndexRange(3)) {
      if (!std::isfinite(control[axis])) {
        return false;
      }
    }
  }
  const double cage_ms = (BLI_time_now_seconds() - cage_start) * 1000.0;

  bke::subdiv::Subdiv *subdiv = ccg->subdiv;
  if (!BKE_subdiv_ccg_can_evaluate_faces_existing(*ccg, *subdiv, face_mask)) {
    return false;
  }

  /* Keep the old bindings until publication succeeds. The full path prepares
   * independent numeric evaluator buffers with borrowed live topology. */
  auto *previous_displacement = subdiv->displacement_evaluator;
  auto *previous_evaluator = subdiv->evaluator;
#ifdef WITH_OPENSUBDIV
  /* The spare is tied to Subdiv ownership, never to a process-global cache or
   * an address-only witness. The existing topology check ran before this. */
  if ((previous_evaluator && previous_evaluator->type != OPENSUBDIV_EVALUATOR_CPU) ||
      (subdiv->shape_key_spare_evaluator &&
       (subdiv->shape_key_spare_evaluator == previous_evaluator ||
        subdiv->shape_key_spare_evaluator->type != OPENSUBDIV_EVALUATOR_CPU)))
  {
    return false;
  }
  const char *reuse_env = BLI_getenv("BLENDER_SHAPEKEY_REUSE_PREPARED");
  const bool reuse_prepared = !reuse_env || reuse_env[0] != '0';
  if (!reuse_prepared) {
    delete subdiv->shape_key_spare_evaluator;
    subdiv->shape_key_spare_evaluator = nullptr;
  }
#endif
  bool displacement_replaced = false;
  bool evaluator_replaced = false;
  bool published = false;
  /* Keep preprocessor directives outside macro arguments: the legacy MSVC
   * preprocessor does not reliably handle conditional directives inside
   * a function-like macro invocation. Define the lambda independently. */
  const auto restore_or_retire_evaluators = [&]() {
    if (displacement_replaced) {
      if (published) {
        bke::subdiv::displacement_free_prepared(previous_displacement);
      }
      else {
        bke::subdiv::displacement_free_prepared(subdiv->displacement_evaluator);
        subdiv->displacement_evaluator = previous_displacement;
      }
    }
#ifdef WITH_OPENSUBDIV
    if (evaluator_replaced) {
      if (published) {
        if (reuse_prepared) {
          BLI_assert(subdiv->shape_key_spare_evaluator == nullptr);
          subdiv->shape_key_spare_evaluator = previous_evaluator;
        }
        else {
          delete previous_evaluator;
        }
      }
      else {
        subdiv->invalidate_global_frame_v01();
        delete subdiv->evaluator;
        subdiv->evaluator = previous_evaluator;
      }
    }
#endif
  };
  BLI_SCOPED_DEFER(restore_or_retire_evaluators);
  const double attach_start = BLI_time_now_seconds();
  const float4x4 texture_matrix = multires_texture_mapping_matrix(*mmd, object);
  const char *binding_env = BLI_getenv("BLENDER_SHAPEKEY_REUSE_DISPLACEMENT");
  const bool reuse_binding = binding_env && binding_env[0] == '1' &&
                             bke::subdiv::displacement_matches_shape_key_binding(
                                 *subdiv, *mesh, *mmd, texture_matrix);
  if (!reuse_binding) {
    subdiv->displacement_evaluator = nullptr;
    displacement_replaced = true;
    bke::subdiv::displacement_attach_from_multires(subdiv, mesh, mmd, texture_matrix);
    if (!subdiv->displacement_evaluator) {
      return false;
    }
    bke::subdiv::eval_init_displacement(subdiv);
  }
  if (shape_key_local_trace_enabled()) {
    std::printf("[SHAPEKEY_DISPLACEMENT] mode=%s\n", reuse_binding ? "REUSE" : "PREPARE");
  }
  const double attach_ms = (BLI_time_now_seconds() - attach_start) * 1000.0;

  /* Prepare independent numeric buffers, reusing the inactive evaluator
   * associated with this exact live topology. All coarse positions, UVs and
   * vertex data are uploaded again; no numeric continuity is assumed. The
   * published evaluator remains untouched until successful publication. */
  const double evaluator_start = BLI_time_now_seconds();
#ifdef WITH_OPENSUBDIV
  bke::subdiv::Subdiv candidate{};
  candidate.settings = subdiv->settings;
  candidate.topology_refiner = subdiv->topology_refiner;
  candidate.evaluator = subdiv->shape_key_spare_evaluator;
  subdiv->shape_key_spare_evaluator = nullptr;
  const bool reused_evaluator = candidate.evaluator != nullptr;
  /* eval_begin_from_mesh may create an evaluator and then throw during
   * upload/refinement. Own the candidate until its explicit transfer. The
   * borrowed topology is never freed by this guard. */
  const auto release_candidate_evaluator = [&]() { delete candidate.evaluator; };
  BLI_SCOPED_DEFER(release_candidate_evaluator);
  if (!bke::subdiv::eval_begin_from_mesh(
          &candidate, mesh, bke::subdiv::SUBDIV_EVALUATOR_TYPE_CPU, cage_positions.as_span()))
  {
    return false;
  }
  subdiv->invalidate_global_frame_v01();
  subdiv->evaluator = candidate.evaluator;
  candidate.evaluator = nullptr;
  evaluator_replaced = true;
#else
  return false;
#endif
  const double evaluator_ms = (BLI_time_now_seconds() - evaluator_start) * 1000.0;
  const double subdiv_ms = attach_ms + evaluator_ms;

  if (shape_key_local_trace_enabled()) {
#ifdef WITH_OPENSUBDIV
    std::printf("[SHAPEKEY_OSD] mode=%s full=%.3fms\n",
                reused_evaluator ? "PREPARED_REUSE" : "PREPARED_BUILD", evaluator_ms);
#endif
  }

  const double ccg_start = BLI_time_now_seconds();

  const bool eval_ok = BKE_subdiv_ccg_evaluate_faces_existing(
      *ccg, *subdiv, face_mask, nullptr, false);
  if (!eval_ok) {
    return false;
  }
  published = true;
  subdiv->global_frame_revision.refined();
  const double ccg_ms = (BLI_time_now_seconds() - ccg_start) * 1000.0;
  if (bke::multires_journal::native_lifetime_probe_enabled()) {
    std::printf("[AUDIT12_LOCAL_COARSE] owner=%u verts=%lld hash=%llu authority=0\n",
                unsigned(object.id.session_uid),static_cast<long long>(cage_positions.size()),
                static_cast<unsigned long long>(
                    bke::multires_journal::graph_coarse_position_hash(cage_positions)));
    std::fflush(stdout);
  }

  const double pbvh_start = BLI_time_now_seconds();

  pbvh->tag_positions_changed(changed_nodes);
  /* update_bounds_grids already flushes the same dirty journal to parents. */
  pbvh->update_bounds_grids(ccg->positions, ccg->grid_area);

  pbvh->clear_changes();
  ccg->dirty.coords = false;

  const double pbvh_ms = coverage_ms + (BLI_time_now_seconds() - pbvh_start) * 1000.0;
  const double total_ms = (BLI_time_now_seconds() - total_start) * 1000.0;

  if (shape_key_local_trace_enabled()) {
    std::printf(
        "[SHAPEKEY_LOCAL] key='%s' cache=REBUILT verts=%d/%d faces=%d/%d nodes=%d/%d "
        "support=%.3fms cage=%.3fms attach=%.3fms evaluator=%.3fms "
        "subdiv=%.3fms ccg=%.3fms pbvh=%.3fms total=%.3fms\n",
        key_block.name,
        support.affected_vert_count,
        mesh->verts_num,
        int(support.dirty_faces.size()),
        mesh->faces_num,
        int(changed_nodes.size()),
        int(nodes.size()),
        support_ms,
        cage_ms,
        attach_ms,
        evaluator_ms,
        subdiv_ms,
        ccg_ms,
        pbvh_ms,
        total_ms);
  }

  return true;
}

#include "multires_detail_symmetry_preview.hh"

}  // namespace blender::bke::multires_layers
