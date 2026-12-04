/* SPDX-FileCopyrightText: 2024 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "editors/sculpt_paint/mesh/brushes/brushes.hh"
#include "editors/sculpt_paint/mesh/mesh_brush_common.hh"
#include "editors/sculpt_paint/mesh/sculpt_automask.hh"

#include "DNA_brush_types.h"
#include "DNA_modifier_types.h"

#include <cstdio>
#include <algorithm>
#include <atomic>
#include "BKE_modifier.hh"
#include "MEM_guardedalloc.h"
#include <variant>

#include "BKE_multires_sculpt_layers.hh"
#include "BKE_sculpt_facesets_dense_probe_v06d.hh"
#include "BKE_sculpt_facesets_rc1.hh"
#include "BKE_sculpt_facesets_visibility_rc2.hh"
#include "BKE_customdata.hh"
#include "DNA_meshdata_types.h"
#include "BLI_bitmap.h"
#include "BKE_ccg.hh"
#include "BKE_subdiv.hh"
#include "BKE_mesh.hh"
#include "BKE_mesh_types.hh"
#include "BKE_object_types.hh"
#include "BKE_paint_bvh.hh"
#include "BKE_subdiv_ccg.hh"

#include "BLI_array.hh"
#include "BLI_index_mask.hh"
#include "BLI_enumerable_thread_specific.hh"
#include "BLI_string.h"
#include "BLI_utildefines.h"
#include <cstdlib>
#include "BLI_math_base.hh"
#include "BLI_math_geom.h"
#include "BLI_math_vector.hh"
#include <cmath>
#include <limits>
#include "BLI_task.hh"

#include "PRF_profile.hh"

#include "editors/sculpt_paint/mesh/sculpt_face_set.hh"
#include "editors/sculpt_paint/mesh/sculpt_intern.hh"
#include "editors/sculpt_paint/mesh/sculpt_facesets_sweep_v18.hh"
#include "editors/sculpt_paint/mesh/sculpt_undo.hh"

#include "ED_sculpt.hh"

#include "bmesh.hh"

namespace blender::ed::sculpt_paint::brushes {
inline namespace draw_face_sets_cc {

/* MULTIRES_FACESETS_DRAW_V01: callers initialize/validate the master serially,
 * before Undo workers or paint workers can touch its descriptors. */
static bool rebuild_brush_v05_enabled()
{
  const char *v=std::getenv("BLENDER_FACESETS_BRUSH_V05");
  return v && v[0]=='1' && v[1]=='\0';
}
static bool use_high_resolution_face_sets(const Object &object)
{
  const SculptSession &ss = *object.runtime->sculpt_session;
  return (rebuild_brush_v05_enabled() || bke::multires_layers::faceset_high_resolution_enabled()) &&
         bke::object::pbvh_get(object)->type() == bke::pbvh::Type::Grids &&
         ss.multires_modifier && ss.subdiv_ccg;
}

static bool prepare_high_resolution_face_sets(Object &object)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  MultiresModifierData &mmd = *ss.multires_modifier;
  const Mesh &mesh = *id_cast<Mesh *>(object.data);
  const CCGKey key = BKE_subdiv_ccg_key_top_level(*ss.subdiv_ccg);
  if (mmd.totlvl < 1 || mmd.totlvl > 13 || key.grid_size < 2 ||
      ss.subdiv_ccg->grids_num != mesh.corners_num ||
      !bke::multires_layers::faceset_ensure_from_mesh(mmd, mesh, mmd.totlvl) ||
      !bke::multires_layers::faceset_master_valid(mmd, mesh.corners_num))
  {
    return false;
  }
  const int side = bke::subdiv::grid_size_from_level(mmd.sculpt_face_set_level);
  return key.grid_size <= side && (side - 1) % (key.grid_size - 1) == 0;
}

static int pick_high_resolution_face_set(const Object &object)
{
  const SculptSession &ss = *object.runtime->sculpt_session;
  const int fallback = face_set::active_face_set_get(object);
  const auto active_vert = ss.active_vert();
  const int *active = std::get_if<int>(&active_vert);
  if (!active || *active < 0) {
    return fallback;
  }
  const CCGKey key = BKE_subdiv_ccg_key_top_level(*ss.subdiv_ccg);
  if (int64_t(*active) >= int64_t(ss.subdiv_ccg->grids_num) * key.grid_area) {
    return fallback;
  }
  const SubdivCCGCoord coord = SubdivCCGCoord::from_index(key, *active);
  return bke::multires_layers::faceset_sample(*ss.multires_modifier,
                                             coord.grid_index,
                                             float(coord.x) / float(key.grid_size - 1),
                                             float(coord.y) / float(key.grid_size - 1),
                                             fallback);
}


/* V18B6b bridge retains the V17 point master; this is not quad migration.
 * Require an existing exact-top master and native displacement layout for
 * sparse L0 Undo. Refuse linked/shared/unsupported meshes. */
static bool safe_writes_v18_enabled()
{
  const char *v = std::getenv("BLENDER_MULTIRES_FACESETS_SAFE_WRITES_V18");
  return v && STREQ(v, "1");
}

/* Check exhaustion without signed overflow, and consider base-only IDs
 * when allocating a retained-master category. */
static int next_base_id_v18(const Mesh &mesh)
{
  const VArraySpan<int> ids = *mesh.attributes().lookup_or_default<int>(
      ".sculpt_face_set", bke::AttrDomain::Face, 1);
  int max_id = 1;
  for (const int id : ids) { max_id = std::max(max_id, id); }
  return max_id == std::numeric_limits<int>::max() ? 0 : max_id + 1;
}

static bool l0_master_bridge_v18_enabled()
{
  const char *v = std::getenv("BLENDER_MULTIRES_FACESETS_L0_MASTER_V18");
  return v && STREQ(v, "1");
}

static bool l0_master_bridge_v18_valid(const Object &object,
                                      const Mesh &mesh,
                                      const MultiresModifierData &mmd)
{
  return bke::facesets_visibility_rc2::legacy_l0_bridge_valid(object, mesh, mmd);
}

/* A coarse overwrite cannot preserve a partially protected fine region
 * while also assigning one base category. Conservatively skip that whole
 * polygon. Read only the persistent native mask/visibility payloads. */
static bool l0_face_protected_v18(const IndexRange corners,
                                   const MDisps *disps,
                                   const GridPaintMask *masks,
                                   const int top)
{
  for (const int c : corners) {
    if (bke::facesets_visibility_rc2::retained_grid_protected(
            disps[c], masks ? &masks[c] : nullptr, top)) {
      return true;
    }
  }
  return false;
}

struct MeshLocalData {
  Vector<float3> positions;
  Vector<float3> normals;
  Vector<float> factors;
  Vector<float> distances;
};

static void calc_face_normals(const OffsetIndices<int> faces,
                              const Span<int> corner_verts,
                              const Span<float3> vert_positions,
                              const Span<int> face_indices,
                              const MutableSpan<float3> normals)
{
  PRF_scope(ProfileCategory::Editor);
  BLI_assert(face_indices.size() == normals.size());

  for (const int i : face_indices.index_range()) {
    normals[i] = bke::mesh::face_normal_calc(vert_positions,
                                             corner_verts.slice(faces[face_indices[i]]));
  }
}

BLI_NOINLINE static void apply_face_set(const int face_set_id,
                                        const Span<int> face_indices,
                                        const Span<float> factors,
                                        const MutableSpan<int> face_sets)
{
  PRF_scope(ProfileCategory::Editor);
  BLI_assert(face_indices.size() == factors.size());

  for (const int i : face_indices.index_range()) {
    if (factors[i] > face_set::FACE_SET_MIN_FADE) {
      face_sets[face_indices[i]] = face_set_id;
    }
  }
}

/* V18B6a: use the actual polygon surface for the spherical dab distance.
 * The current PBVH gather is still dab-local. Preserve the existing
 * hide/mask, clipping, front-face, texture, falloff and Undo routes.
 * This is not the V18 screen-space capsule or a new categorical master. */
static void calc_face_surface_distances_v18(const Span<float3> positions,
                                             const OffsetIndices<int> faces,
                                             const Span<int> corner_verts,
                                             const Span<int3> corner_tris,
                                             const Span<int> face_indices,
                                             const float3 &center,
                                             const MutableSpan<float> distances)
{
  for (const int i : face_indices.index_range()) {
    float best = std::numeric_limits<float>::infinity();
    for (const int tri_index : bke::mesh::face_triangles_range(faces, face_indices[i])) {
      const int3 &tri = corner_tris[tri_index];
      float3 nearest;
      closest_on_tri_to_point_v3(nearest,
                                center,
                                positions[corner_verts[tri[0]]],
                                positions[corner_verts[tri[1]]],
                                positions[corner_verts[tri[2]]]);
      const float candidate = math::distance(center, nearest);
      if (std::isfinite(candidate)) {
        best = std::min(best, candidate);
      }
    }
    /* A concave polygon center can lie outside its actual surface. Do not
     * count it as a footprint hit; retain the old metric only for invalid
     * tessellation where no finite surface distance exists. */
    if (std::isfinite(best)) { distances[i] = best; }
  }
}

static void calc_faces(const Depsgraph &depsgraph,
                       Object &object,
                       const Brush &brush,
                       const float strength,
                       const int face_set_id,
                       Span<float3> positions_eval,
                       const bke::pbvh::MeshNode &node,
                       const Span<int> face_indices,
                       const Span<int3> footprint_tris,
                       MultiresModifierData *l0_master,
                       const bool protect_hr,
                       const MDisps *hr_disps,
                       const GridPaintMask *hr_masks,
                       MeshLocalData &tls,
                       const MutableSpan<int> face_sets)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  const StrokeCache &cache = *ss.cache;
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  const OffsetIndices<int> faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();

  tls.positions.resize(face_indices.size());
  const MutableSpan<float3> face_centers = tls.positions;
  face_set::calc_face_centers(faces, corner_verts, positions_eval, face_indices, face_centers);

  tls.normals.resize(face_indices.size());
  const MutableSpan<float3> face_normals = tls.normals;
  calc_face_normals(faces, corner_verts, positions_eval, face_indices, face_normals);

  tls.factors.resize(face_indices.size());
  const MutableSpan<float> factors = tls.factors;

  face_set::fill_factor_from_hide_and_mask(mesh, face_indices, factors);

  filter_region_clip_factors(ss, face_centers, factors);
  if (brush.flag & BRUSH_FRONTFACE) {
    calc_front_face(cache.view_normal_symm, face_normals, factors);
  }

  tls.distances.resize(face_indices.size());
  const MutableSpan<float> distances = tls.distances;
  calc_brush_distances(ss, face_centers, eBrushFalloffShape(brush.falloff_shape), distances);
  if (!footprint_tris.is_empty()) {
    calc_face_surface_distances_v18(
        positions_eval, faces, corner_verts, footprint_tris, face_indices,
        cache.location_symm, distances);
  }
  filter_distances_with_radius(cache.radius, distances, factors);
  apply_hardness_to_distances(cache, distances);
  calc_brush_strength_factors(cache, brush, distances, factors);

  if (cache.automasking) {
    const OffsetIndices<int> faces = mesh.faces();
    const Span<int> corner_verts = mesh.corner_verts();
    auto_mask::calc_face_factors(
        depsgraph, object, faces, corner_verts, *cache.automasking, node, face_indices, factors);
  }

  calc_brush_texture_factors(ss, brush, face_centers, factors);
  scale_factors(factors, strength);

  if (protect_hr) {
    for (const int i : face_indices.index_range()) {
      if (factors[i] > face_set::FACE_SET_MIN_FADE &&
          l0_face_protected_v18(faces[face_indices[i]], hr_disps, hr_masks, l0_master->totlvl)) {
        factors[i] = 0.0f;
      }
    }
  }
  apply_face_set(face_set_id, face_indices, factors, face_sets);
  if (l0_master) {
    for (const int i : face_indices.index_range()) {
      if (!(factors[i] > face_set::FACE_SET_MIN_FADE)) { continue; }
      for (const int corner : faces[face_indices[i]]) {
        auto &grid = l0_master->sculpt_face_set_grids[corner];
        MEM_SAFE_DELETE(grid.ids);
        grid.totid = 0;
        grid.level = l0_master->sculpt_face_set_level;
        grid.uniform_id = face_set_id;
      }
    }
  }
}

static void do_draw_face_sets_brush_mesh(const Depsgraph &depsgraph,
                                         Object &object,
                                         const Brush &brush,
                                         const IndexMask &node_mask)
{
  const SculptSession &ss = *object.runtime->sculpt_session;
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<float3> positions_eval = bke::pbvh::vert_positions_eval(depsgraph, object);

  MultiresModifierData *l0_master = bke::facesets_rc1::modifier(object);
  if (!l0_master || l0_master->totlvl <= 0 || l0_master->sculptlvl != 0 ||
      !l0_master->sculpt_face_set_grids ||
      (!bke::facesets_rc1::enabled() && !l0_master_bridge_v18_enabled())) {
    l0_master = nullptr;
  }
  const bool protect_hr = l0_master && l0_master_bridge_v18_enabled() &&
                          !bke::facesets_rc1::enabled();
  const Mesh &mesh = *id_cast<const Mesh *>(object.data);
  if (protect_hr && !l0_master_bridge_v18_valid(object, mesh, *l0_master)) { return; }
  const auto *hr_disps = protect_hr ? static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS)) : nullptr;
  const auto *hr_masks = protect_hr ? static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK)) : nullptr;

  if (l0_master) {
      MultiresModifierData *mmd = l0_master;
      Vector<int> corners;
      const Span<bke::pbvh::MeshNode> mesh_nodes=pbvh.nodes<bke::pbvh::MeshNode>();
      node_mask.foreach_index([&](const int node) {
        for (const int face:mesh_nodes[node].faces()) {
          for (const int corner:mesh.faces()[face]) { corners.append(corner); }
        }
      });
      if (corners.is_empty()) { return; }
      std::sort(corners.begin(),corners.end());
      const int unique_count=int(std::unique(corners.begin(),corners.end())-corners.begin());
      corners.resize(unique_count);
      if (corners.is_empty()) { return; }
      if (const char *error=undo::capture_facesets_l0_master(*mmd,mesh.corners_num,corners.as_span())) {
        std::fprintf(stderr,"[FACESETS_L0_MASTER] %s; no L0 write\n",error);return;
      }
  }
  undo::push_nodes(depsgraph, object, node_mask, undo::Type::FaceSet);
  /* Observe writable acquisition once, before the base/retained worker batch. */
  id_cast<Mesh *>(object.data)->runtime->multires_master_writes.before_face_set_write();

  bke::SpanAttributeWriter<int> face_sets = face_set::ensure_face_sets_mesh(
      *id_cast<Mesh *>(object.data));

  /* Cache tessellation before launching workers. Do not extend an existing
   * HR-master/base-ID mismatch: when a retained master exists, only the
   * already validated RC1 write/Undo route may opt in. */
  const char *footprint_env = std::getenv("BLENDER_MULTIRES_FACESETS_L0_FOOTPRINT_V18");
  const MultiresModifierData *footprint_mmd = bke::facesets_rc1::modifier(object);
  const Mesh &footprint_mesh = *id_cast<const Mesh *>(object.data);
  const bool footprint_enabled = footprint_env && STREQ(footprint_env, "1") &&
      brush.falloff_shape == PAINT_FALLOFF_SHAPE_SPHERE &&
      footprint_mmd && footprint_mmd->totlvl > 0 && footprint_mmd->sculptlvl == 0 &&
      positions_eval.size() == footprint_mesh.verts_num &&
      (!footprint_mmd->sculpt_face_set_grids ||
       (bke::facesets_rc1::enabled() &&
        bke::facesets_rc1::master_valid(object, footprint_mesh, *footprint_mmd)) ||
       protect_hr);
  const Span<int3> footprint_tris = footprint_enabled ? footprint_mesh.corner_tris() :
                                                       Span<int3>();
  if (footprint_env && STREQ(footprint_env, "1") && ss.cache->first_time) {
    std::printf("[FACESETS_L0_FOOTPRINT_V18] active=%d retained_master=%d triangles=%lld\n",
                int(!footprint_tris.is_empty()),
                int(footprint_mmd && footprint_mmd->sculpt_face_set_grids),
                static_cast<long long>(footprint_tris.size()));
    std::fflush(stdout);
  }

  threading::EnumerableThreadSpecific<MeshLocalData> all_tls;
  MutableSpan<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
  node_mask.foreach_index(
      [&](const int i) {
        MeshLocalData &tls = all_tls.local();
        const Span<int> face_indices = nodes[i].faces();
        calc_faces(depsgraph,
                   object,
                   brush,
                   ss.cache->bstrength,
                   ss.cache->paint_face_set,
                   positions_eval,
                   nodes[i],
                   face_indices,
                   footprint_tris,
                   l0_master,
                   protect_hr,
                   hr_disps,
                   hr_masks,
                   tls,
                   face_sets.span);
      },
      exec_mode::grain_size(1));
  pbvh.tag_face_sets_changed(node_mask);
  face_sets.finish();
}

static bool facesets_audit_enabled()
{
  const char *flag = std::getenv("BLENDER_FACESETS_AUDIT_V01");
  return flag && flag[0] == '1' && flag[1] == '\0';
}

struct GridWriteAudit {
  std::atomic<int64_t> grids{0}, selected_samples{0}, changed_grids{0};
};

struct GridLocalData {
  Vector<int> face_indices;
  Vector<float3> positions;
  Vector<float> factors;
  Vector<float> distances;
};

static bool calc_grids(const Depsgraph &depsgraph,
                       Object &object,
                       const Brush &brush,
                       const float strength,
                       const int face_set_id,
                       const bke::pbvh::GridsNode &node,
                       GridLocalData &tls,
                       const MutableSpan<int> face_sets,
                       MultiresModifierData *hr_master,
                       const MDisps *retained_disps,
                       const GridPaintMask *retained_masks,
                       GridWriteAudit *audit)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  const StrokeCache &cache = *ss.cache;
  SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;

  const Span<int> grids = node.grids();
  const MutableSpan positions = gather_grids_positions(subdiv_ccg, grids, tls.positions);

  tls.factors.resize(positions.size());
  const MutableSpan<float> factors = tls.factors;
  ed::sculpt_paint::fill_factor_from_hide_and_mask(subdiv_ccg, grids, factors);
  filter_region_clip_factors(ss, positions, factors);
  if (brush.flag & BRUSH_FRONTFACE) {
    calc_front_face(cache.view_normal_symm, subdiv_ccg, grids, factors);
  }

  tls.distances.resize(positions.size());
  const MutableSpan<float> distances = tls.distances;
  if (facesets_sweep_v18_active(object, brush)) {
    for (const int i : positions.index_range()) {
      distances[i] = float(std::sqrt(facesets_sweep_v18::point_distance_sq(
          positions[i], cache.last_location_symm, cache.location_symm)));
    }
  }
  else {
    calc_brush_distances(ss, positions, eBrushFalloffShape(brush.falloff_shape), distances);
  }
  filter_distances_with_radius(cache.radius, distances, factors);
  apply_hardness_to_distances(cache, distances);
  calc_brush_strength_factors(cache, brush, distances, factors);

  auto_mask::calc_grids_factors(depsgraph, object, cache.automasking.get(), node, grids, factors);

  calc_brush_texture_factors(ss, brush, positions, factors);
  scale_factors(factors, strength);

  /* Use the route selected by the caller before parallel dispatch.
   * Re-reading the HR environment flag here can disagree with the
   * empty base attribute span supplied for the HR path. */
  if (hr_master) {
    const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
    int64_t selected = 0, changed_grids = 0;
    for (const int i : grids.index_range()) {
      const auto grid_factors = factors.slice(bke::ccg::grid_range(key, i));
      if (retained_disps &&
          std::any_of(grid_factors.begin(), grid_factors.end(),
                      [](float factor) { return factor > face_set::FACE_SET_MIN_FADE; }) &&
          l0_face_protected_v18(IndexRange(grids[i], 1), retained_disps,
                               retained_masks, hr_master->totlvl)) {
        continue;
      }
      if (audit) {
        for (const float factor : grid_factors) {
          selected += factor > face_set::FACE_SET_MIN_FADE;
        }
      }
      const bool changed = bke::multires_layers::faceset_paint_grid(
          *hr_master, grids[i], key.grid_size,
          grid_factors, face_set::FACE_SET_MIN_FADE, face_set_id);
      changed_grids += changed;
    }
    if (audit) {
      audit->grids.fetch_add(grids.size(), std::memory_order_relaxed);
      audit->selected_samples.fetch_add(selected, std::memory_order_relaxed);
      audit->changed_grids.fetch_add(changed_grids, std::memory_order_relaxed);
    }
    return changed_grids != 0;
  }

  /* Never fall back to writing an absent base attribute. */
  if (face_sets.is_empty()) {
    std::fprintf(stderr, "[FACESETS_ROUTE_T09] refused empty base span; no write\n");
    return false;
  }
  tls.face_indices.resize(positions.size());
  MutableSpan<int> face_indices = tls.face_indices;
  face_set::calc_face_indices_grids(subdiv_ccg, grids, face_indices);
  apply_face_set(face_set_id, face_indices, factors, face_sets);
  return true;  // Base path keeps conservative redraw.
}

static void do_draw_face_sets_brush_grids(const Depsgraph &depsgraph,
                                          Object &object,
                                          const Brush &brush,
                                          const IndexMask &node_mask)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);

  /* The HR master is independent of the coarse Face Set attribute. Allocating
   * that attribute during an HR stroke can invalidate the evaluated mesh and
   * make a freshly painted grid disappear on the next level evaluation. */
  const bool high_resolution = use_high_resolution_face_sets(object);
  MultiresModifierData *hr_master = high_resolution ? ss.multires_modifier : nullptr;
  if (high_resolution && (!hr_master || !ss.subdiv_ccg ||
      !bke::multires_layers::faceset_master_valid(*hr_master, ss.subdiv_ccg->grids_num))) {
    std::fprintf(stderr, "[FACESETS_ROUTE_T09] invalid HR master; no base fallback\n");
    return;
  }
  GridWriteAudit audit;
  const bool audit_on = facesets_audit_enabled();
  const bool safe_writes = high_resolution && safe_writes_v18_enabled();
  const MDisps *retained_disps = nullptr;
  const GridPaintMask *retained_masks = nullptr;
  if (safe_writes) {
    const Mesh &mesh = *id_cast<const Mesh *>(object.data);
    const auto &mmd = *ss.multires_modifier;
    const auto &ccg = *ss.subdiv_ccg;
    if (ccg.level < mmd.sculpt_face_set_level) {
      /* Lower-resolution factors cannot represent all retained protection.
       * Conservatively skip protected grids; refuse stale/unknown layout. */
      if (mmd.sculpt_face_set_level != mmd.totlvl ||
          !bke::facesets_visibility_rc2::layout(mesh, mmd) ||
          ccg.dirty.masks || ccg.dirty.hidden ||
          ccg.grids_num != mesh.corners_num) {
        std::fprintf(stderr, "[FACESETS_SAFE_WRITES_V18] lower-level protection unavailable; no write\n");
        return;
      }
      retained_disps = static_cast<const MDisps *>(
          CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
      retained_masks = static_cast<const GridPaintMask *>(
          CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
      if (!retained_disps) { return; }
    }
  }
  /* No snapshot allocation when lower-level preflight refuses the dab. */
  undo::push_nodes(depsgraph, object, node_mask, undo::Type::FaceSet);
  /* One conservative observation covers both base and retained HR routes. */
  id_cast<Mesh *>(object.data)->runtime->multires_master_writes.before_face_set_write();
  Array<bool> changed(pbvh.nodes_num(), false);
  const auto paint_nodes = [&](const MutableSpan<int> base_face_sets) {
    threading::EnumerableThreadSpecific<GridLocalData> all_tls;
    MutableSpan<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
    node_mask.foreach_index(
        [&](const int i) {
          GridLocalData &tls = all_tls.local();
          changed[i] = calc_grids(depsgraph,
                     object,
                     brush,
                     ss.cache->bstrength,
                     ss.cache->paint_face_set,
                     nodes[i],
                     tls,
                     base_face_sets,
                     hr_master,
                     retained_disps,
                     retained_masks,
                     audit_on ? &audit : nullptr);
        },
        exec_mode::grain_size(1));
  };
  if (high_resolution) {
    paint_nodes(MutableSpan<int>());
  }
  else {
    bke::SpanAttributeWriter<int> face_sets = face_set::ensure_face_sets_mesh(
        *id_cast<Mesh *>(object.data));
    paint_nodes(face_sets.span);
    face_sets.finish();
  }
  IndexMaskMemory changed_memory;
  /* T07.6: redraw selection is independent of the retained-level write
   * protection policy. Only HR painting reports exact changed nodes.
   * Keep the legacy base path and default behavior conservative. */
  const char *local_redraw = std::getenv("BLENDER_MULTIRES_FACESETS_LOCAL_REDRAW_V18");
  const bool selective_redraw = safe_writes ||
      (high_resolution && local_redraw && STREQ(local_redraw, "1"));
  const IndexMask changed_nodes = selective_redraw ?
      IndexMask::from_predicate(node_mask, changed_memory,
                                [&](const int i) { return changed[i]; },
                                exec_mode::grain_size(1)) :
      node_mask;
  if (!changed_nodes.is_empty()) {
    pbvh.tag_face_sets_changed(changed_nodes);
  }
  if (audit_on) {
    std::printf("[FACESETS_REDRAW_V18] selective=%d candidates=%lld dirty=%lld skipped=%lld\n",
                int(selective_redraw), static_cast<long long>(node_mask.size()),
                static_cast<long long>(changed_nodes.size()),
                static_cast<long long>(node_mask.size() - changed_nodes.size()));
    std::printf("[FACESETS_AUDIT_V01] route=%s id=%d nodes_tagged=%lld grids=%lld "
                "selected_live_samples=%lld changed_master_grids=%lld sweep=%d\n",
                high_resolution ? "HR" : "BASE", ss.cache->paint_face_set,
                static_cast<long long>(changed_nodes.size()),
                static_cast<long long>(audit.grids.load(std::memory_order_relaxed)),
                static_cast<long long>(audit.selected_samples.load(std::memory_order_relaxed)),
                static_cast<long long>(audit.changed_grids.load(std::memory_order_relaxed)),
                int(facesets_sweep_v18_active(object, brush)));
    std::fflush(stdout);
  }
}
struct BMeshLocalData {
  Vector<float3> positions;
  Vector<float> factors;
  Vector<float> distances;
};

BLI_NOINLINE static void apply_face_set(const int face_set_id,
                                        const Set<BMFace *, 0> &faces,
                                        const MutableSpan<float> factors,
                                        const int cd_offset)
{
  int i = 0;
  for (BMFace *face : faces) {
    if (factors[i] > face_set::FACE_SET_MIN_FADE) {
      BM_ELEM_CD_SET_INT(face, cd_offset, face_set_id);
    }
    i++;
  }
}

static void calc_bmesh(Object &object,
                       const Brush &brush,
                       const float strength,
                       const int face_set_id,
                       bke::pbvh::BMeshNode &node,
                       BMeshLocalData &tls,
                       const int cd_offset)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  const StrokeCache &cache = *ss.cache;

  const Set<BMFace *, 0> &faces = BKE_pbvh_bmesh_node_faces(&node);
  tls.positions.resize(faces.size());
  const MutableSpan<float3> positions = tls.positions;
  face_set::calc_face_centers(faces, positions);

  tls.factors.resize(faces.size());
  const MutableSpan<float> factors = tls.factors;
  face_set::fill_factor_from_hide_and_mask(*ss.bm, faces, factors);
  filter_region_clip_factors(ss, positions, factors);
  if (brush.flag & BRUSH_FRONTFACE) {
    calc_front_face(cache.view_normal_symm, faces, factors);
  }

  tls.distances.resize(faces.size());
  const MutableSpan<float> distances = tls.distances;
  calc_brush_distances(ss, positions, eBrushFalloffShape(brush.falloff_shape), distances);
  filter_distances_with_radius(cache.radius, distances, factors);
  apply_hardness_to_distances(cache, distances);
  calc_brush_strength_factors(cache, brush, distances, factors);

  calc_brush_texture_factors(ss, brush, positions, factors);
  scale_factors(factors, strength);

  apply_face_set(face_set_id, faces, factors, cd_offset);
}

static void do_draw_face_sets_brush_bmesh(const Depsgraph &depsgraph,
                                          Object &object,
                                          const Brush &brush,
                                          const IndexMask &node_mask)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);

  undo::push_nodes(depsgraph, object, node_mask, undo::Type::FaceSet);

  const int cd_offset = face_set::ensure_face_sets_bmesh(object);

  threading::EnumerableThreadSpecific<BMeshLocalData> all_tls;
  MutableSpan<bke::pbvh::BMeshNode> nodes = pbvh.nodes<bke::pbvh::BMeshNode>();
  node_mask.foreach_index(
      [&](const int i) {
        BMeshLocalData &tls = all_tls.local();
        calc_bmesh(object,
                   brush,
                   ss.cache->bstrength,
                   ss.cache->paint_face_set,
                   nodes[i],
                   tls,
                   cd_offset);
      },
      exec_mode::grain_size(1));
  pbvh.tag_face_sets_changed(node_mask);
}

}  // namespace draw_face_sets_cc

void do_draw_face_sets_brush(const Depsgraph &depsgraph,
                             const Sculpt &sd,
                             Object &object,
                             const IndexMask &node_mask)
{
  PRF_scope(ProfileCategory::Editor);
  const Brush &brush = *BKE_paint_brush_for_read(&sd.paint);

  MultiresModifierData *rc_mmd=bke::facesets_rc1::enabled()?bke::facesets_rc1::modifier(object):nullptr;
  if (bke::facesets_rc1::enabled()) {
    const Mesh &mesh=*id_cast<Mesh *>(object.data);
    /* A Multires modifier with no subdivisions is still an ordinary mesh for
     * Face Sets. Keep Blender's native base-mesh path until the first level is
     * created; that level will initialize the HR master from the base IDs. */
    if (rc_mmd && rc_mmd->totlvl > 0) {
      if (!bke::facesets_rc1::eligible(object,mesh,*rc_mmd) || mesh.id.us!=1 ||
          bke::object::pbvh_get(object)->type()==bke::pbvh::Type::BMesh ||
          !ELEM(brush.stroke_method,BRUSH_STROKE_DOTS,BRUSH_STROKE_SPACE)) {
        std::fprintf(stderr,"[FACESETS_RC1] unsupported mesh; no Face Set write\n");return;
      }
      auto base_ids=face_set::ensure_face_sets_mesh(*id_cast<Mesh *>(object.data));
      base_ids.finish();
      if (!bke::multires_layers::faceset_ensure_from_mesh(*rc_mmd,mesh,rc_mmd->totlvl) ||
          !bke::facesets_rc1::master_valid(object,mesh,*rc_mmd)) {
        std::fprintf(stderr,"[FACESETS_RC1] invalid master; no Face Set write\n");return;
      }
    }
    if (!rc_mmd && BKE_modifiers_findby_type(&object,eModifierType_Multires)) {
      std::fprintf(stderr,"[FACESETS_RC1] requires one active Multires modifier; no write\n");return;
    }
  }
  const bool high_resolution = use_high_resolution_face_sets(object);
  MultiresModifierData *bridge_mmd = l0_master_bridge_v18_enabled() &&
      !bke::facesets_rc1::enabled() &&
      bke::object::pbvh_get(object)->type() == bke::pbvh::Type::Mesh ?
          bke::facesets_rc1::modifier(object) : nullptr;
  const bool bridge_l0 = bridge_mmd && bridge_mmd->sculptlvl == 0 &&
                         bridge_mmd->sculpt_face_set_grids;
  if (l0_master_bridge_v18_enabled() && !bke::facesets_rc1::enabled() &&
      bke::object::pbvh_get(object)->type() == bke::pbvh::Type::Mesh && !bridge_mmd &&
      BKE_modifiers_findby_type(&object, eModifierType_Multires)) {
    std::fprintf(stderr, "[FACESETS_L0_MASTER_V18] unsupported modifier stack; no base fallback\n");
    return;
  }
  if (bridge_l0) {
    const Mesh &mesh = *id_cast<const Mesh *>(object.data);
    const auto &cache = *object.runtime->sculpt_session->cache;
    if (!l0_master_bridge_v18_valid(object, mesh, *bridge_mmd) ||
        cache.toggle_settings.invert) {
      if (cache.first_time) {
        std::fprintf(stderr, "[FACESETS_L0_MASTER_V18] unsupported layout or invert; no L0 write\n");
      }
      return;
    }
  }
  const bool rc_l0=rc_mmd && rc_mmd->totlvl>0 && rc_mmd->sculptlvl==0 &&
      bke::object::pbvh_get(object)->type()==bke::pbvh::Type::Mesh;
  if (rebuild_brush_v05_enabled() && !bke::facesets_rc1::enabled()) {
    const SculptSession &ss=*object.runtime->sculpt_session;
    const Mesh &mesh=*id_cast<const Mesh *>(object.data);
    /* First brush probe deliberately requires the exact small, prepared fixture.
     * Never silently fall back to coarse base-face painting at L0. */
    const bool old_fixture = high_resolution && mesh.verts_num==8 && mesh.faces_num==6 &&
        mesh.corners_num==24 && STREQ(object.id.name+2,"FaceSets_Rebuild_L0_Test") &&
        ss.multires_modifier->totlvl==3 && ss.multires_modifier->sculpt_face_set_level==3 &&
        bke::multires_layers::faceset_master_valid(*ss.multires_modifier,24);
    const bool dense_fixture = high_resolution &&
        bke::facesets_dense_v06d::master_valid(object,mesh,*ss.multires_modifier);
    if (!old_fixture && !dense_fixture) {
      std::fprintf(stderr,"[FACESETS_BRUSH_V05] requires generated V05/V06d fixture, Grids and prepared L3 master; no brush write\n");
      return;
    }
  }
  if (object.runtime->sculpt_session->cache->paint_face_set == face_set_none_id) {
    if (high_resolution && !prepare_high_resolution_face_sets(object)) {
      std::fprintf(stderr, "[FACESETS_HR_V01] invalid master/layout; no Face Set painted\n");
      return;
    }
    if (object.runtime->sculpt_session->cache->toggle_settings.invert) {
      object.runtime->sculpt_session->cache->paint_face_set = high_resolution ?
          pick_high_resolution_face_set(object) : face_set::active_face_set_get(object);
    }
    else {
      object.runtime->sculpt_session->cache->paint_face_set = bridge_l0 ?
          bke::multires_layers::faceset_next_available_id(
              *bridge_mmd, next_base_id_v18(*id_cast<const Mesh *>(object.data))) :
          (high_resolution || rc_l0) ?
              bke::multires_layers::faceset_next_available_id(
                  *(rc_l0 ? rc_mmd : object.runtime->sculpt_session->multires_modifier),
                  next_base_id_v18(*id_cast<const Mesh *>(object.data))) :
              face_set::find_next_available_id(object);
      if (bridge_l0) {
        std::printf("[FACESETS_L0_MASTER_V18] stroke_id=%d level=%d\n",
                    object.runtime->sculpt_session->cache->paint_face_set,
                    int(bridge_mmd->sculpt_face_set_level));
        std::fflush(stdout);
      }
    }
    if (facesets_audit_enabled()) {
      const auto &session = *object.runtime->sculpt_session;
      std::printf("[FACESETS_AUDIT_V01] stroke_start hr=%d rc_l0=%d id=%d sculpt_level=%d master_level=%d\n",
                  int(high_resolution), int(rc_l0), session.cache->paint_face_set,
                  session.multires_modifier ? int(session.multires_modifier->sculptlvl) : -1,
                  session.multires_modifier ? int(session.multires_modifier->sculpt_face_set_level) : -1);
      std::fflush(stdout);
    }
    if (object.runtime->sculpt_session->cache->paint_face_set <= 0) {
      return;
    }
    if (rebuild_brush_v05_enabled() && !rc_l0 && object.runtime->sculpt_session->multires_modifier) {
      std::printf("[FACESETS_BRUSH_V05] native stroke id=%d level=%d master=%d\n",
          object.runtime->sculpt_session->cache->paint_face_set,
          int(object.runtime->sculpt_session->multires_modifier->sculptlvl),
          object.runtime->sculpt_session->multires_modifier->sculpt_face_set_level);
      std::fflush(stdout);
    }
  }

  switch (bke::object::pbvh_get(object)->type()) {
    case bke::pbvh::Type::Mesh:
      do_draw_face_sets_brush_mesh(depsgraph, object, brush, node_mask);
      break;
    case bke::pbvh::Type::Grids:
      do_draw_face_sets_brush_grids(depsgraph, object, brush, node_mask);
      break;
    case bke::pbvh::Type::BMesh:
      do_draw_face_sets_brush_bmesh(depsgraph, object, brush, node_mask);
      break;
  }
}
}  // namespace blender::ed::sculpt_paint::brushes
