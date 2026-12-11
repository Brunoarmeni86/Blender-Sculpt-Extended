/* SPDX-FileCopyrightText: 2024 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

#include "editors/sculpt_paint/mesh/brushes/brushes.hh"

#include <atomic>
#include <cstdio>
#include <cstdlib>

#include "DNA_brush_types.h"
#include "smooth_preserve_shape.hh"
#include "DNA_mesh_types.h"
#include "DNA_object_types.h"
#include "DNA_scene_types.h"

#include "BKE_mesh.hh"
#include "BKE_object_types.hh"
#include "BKE_paint.hh"
#include "BKE_paint_bvh.hh"
#include "BKE_subdiv_ccg.hh"

#include "BLI_array.hh"
#include "BLI_enumerable_thread_specific.hh"
#include "BLI_task.hh"

#include "editors/sculpt_paint/mesh/mesh_brush_common.hh"
#include "editors/sculpt_paint/mesh/sculpt_automask.hh"
#include "editors/sculpt_paint/mesh/sculpt_boundary.hh"
#include "editors/sculpt_paint/mesh/sculpt_intern.hh"
#include "editors/sculpt_paint/mesh/sculpt_smooth.hh"

#include "bmesh.hh"
#ifdef WITH_SCULPT_XPBD_OTHER_BRUSHES_V15
#  include "physics_brush_v15.hh"
#endif
#include "editors/sculpt_paint/mesh/sculpt_layer_delta_smooth_v01.hh"
#ifdef WITH_STABLE01_SMOOTH_WARP
#  include "smooth_cuda.hh"
#  include "smooth_regional_graph.hh"
#  include "smooth_ccg_alias.hh"
#  include <algorithm>
#  include <cmath>
#  include <vector>
#endif

namespace blender::ed::sculpt_paint::brushes {

inline namespace smooth_cc {

static Vector<float> iteration_strengths(const float strength)
{
  constexpr int max_iterations = 4;

  BLI_assert_msg(strength >= 0.0f,
                 "The smooth brush expects a non-negative strength to behave properly");
  const float clamped_strength = std::min(strength, 1.0f);

  const int count = int(clamped_strength * max_iterations);
  const float last = max_iterations * (clamped_strength - float(count) / max_iterations);
  Vector<float> result;
  result.append_n_times(1.0f, count);
  result.append(last);
  return result;
}

struct LocalData {
  Vector<float3> positions;
  Vector<float3> normals;
  Vector<float> factors;
  Vector<float> distances;
  Vector<int> neighbor_offsets;
  Vector<int> neighbor_data;
  Vector<float3> new_positions;
  Vector<float3> translations;
};

BLI_NOINLINE static void apply_positions_faces(const Sculpt &sd,
                                               const Brush &brush,
                                               const Span<float3> vert_normals,
                                               const bke::pbvh::MeshNode &node,
                                               Object &object,
                                               LocalData &tls,
                                               const Span<float> factors,
                                               const Span<float3> new_positions,
                                               const PositionDeformData &position_data)
{
  PRF_scope(ProfileCategory::Editor);
  SculptSession &ss = *object.runtime->sculpt_session;

  const Span<int> verts = node.verts();

  tls.translations.resize(verts.size());
  const MutableSpan<float3> translations = tls.translations;
  translations_from_new_positions(new_positions, verts, position_data.eval, translations);
  /* SCULPT_SMOOTH_PRESERVE_SHAPE_V1 */
  if (brush.flag2 & BRUSH_SCULPT_SMOOTH_SHAPE_PRESERVE) {
    for (const int i : verts.index_range()) {
      smooth_preserve_shape_translation(translations[i], vert_normals[verts[i]]);
    }
  }
  scale_translations(translations, factors);

  clip_and_lock_translations(sd, ss, position_data.eval, verts, translations);
  position_data.deform(translations, verts);
}

#ifdef WITH_SCULPT_XPBD_OTHER_BRUSHES_V15
/* Reuse the SAME native Smooth interior-neighbor averaging and per-iteration
 * strengths. XPBD changes how finished Smooth targets satisfy material bonds;
 * it does not replace Blender's Smooth brush with uniform Laplacian targets.
 * Active Sculpt Layer delta isolation is NOT supported in this first preview. */
static bool try_smooth_physics_v15(const Depsgraph &depsgraph,
                                  const Sculpt &sd,
                                  const Brush &brush,
                                  Object &object,
                                  const IndexMask &node_mask,
                                  const float brush_strength)
{
  if (!physics_v15::requested()) return false;
  const SculptSession &ss=*object.runtime->sculpt_session;
  bke::pbvh::Tree &pbvh=*bke::object::pbvh_get(object);
  if (pbvh.type()!=bke::pbvh::Type::Mesh) {
    return physics_v15::freeze_if_mode_changed(object,pbvh);
  }
  const auto &delta=layer_delta_smooth_v01::state();
  // Layer delta smoothing requires a separate Multires/SculptLayer writer.
  if (delta.object==&object && delta.mesh_l0) return false;
  Mesh &mesh=*id_cast<Mesh *>(object.data);
  const OffsetIndices faces=mesh.faces();
  const Span<int> corner_verts=mesh.corner_verts();
  const GroupedSpan<int> vert_to_face_map=mesh.vert_to_face_map();
  const MeshAttributeData attributes(mesh);
  const PositionDeformData pos(depsgraph,object);
  const Span<float3> normals=bke::pbvh::vert_normals_eval(depsgraph,object);
  MutableSpan<bke::pbvh::MeshNode> nodes=pbvh.nodes<bke::pbvh::MeshNode>();

  for (const float strength : iteration_strengths(brush_strength)) {
    LocalData tls;
    std::vector<sculpt_physics::NativeBrushTranslation> native;
    node_mask.foreach_index([&](const int ni) {
      const bke::pbvh::MeshNode &node=nodes[ni];
      const Span<int> verts=node.verts();
      calc_factors_common_mesh_indexed(
          depsgraph,brush,object,attributes,pos.eval,normals,node,
          tls.factors,tls.distances);
      scale_factors(tls.factors,strength);
      const GroupedSpan<int> neighbors=calc_vert_neighbors_interior(
          faces,corner_verts,vert_to_face_map,
          ss.boundary_info_cache->verts,
          ss.boundary_info_cache->edges,
          attributes.hide_poly,verts,tls.factors,
          tls.neighbor_offsets,tls.neighbor_data);
      tls.new_positions.resize(verts.size());
      smooth::neighbor_data_average_mesh_check_loose(
          pos.eval,verts,neighbors,tls.new_positions.as_mutable_span());
      tls.translations.resize(verts.size());
      translations_from_new_positions(
          tls.new_positions,verts,pos.eval,tls.translations);
      if (brush.flag2 & BRUSH_SCULPT_SMOOTH_SHAPE_PRESERVE) {
        for (const int j : verts.index_range()) {
          smooth_preserve_shape_translation(
              tls.translations[j],normals[verts[j]]);
        }
      }
      scale_translations(tls.translations,tls.factors);
      for (const int j : verts.index_range()) {
        const float3 v=tls.translations[j];
        native.push_back({std::size_t(verts[j]),
                          {double(v.x),double(v.y),double(v.z)}});
      }
    });
    if (!physics_v15::try_apply(
            sd,object,node_mask,pos,
            sculpt_physics::NativeSculptBrushKind::Smooth,native)) {
      return false; // V15 not activated; stock mesh smoothing takes over
    }
    // The native PBVH writer runs synchronously in try_apply; the next
    // iteration therefore reads the updated mesh, like the stock brush.
  }
  return true;
}
#endif

#ifdef WITH_STABLE01_SMOOTH_WARP
/* S02: deliberately conservative ordinary Mesh adapter. Every dab reads the
 * actual native positions, including prior clip/lock writes. No shared GPU
 * numerical state is trusted between dabs. Prepare every translation before
 * the first write; unsupported scopes leave the standard Smooth untouched. */
static bool try_stable01_smooth_cuda(const Depsgraph &depsgraph,
                                    const Sculpt &sd,
                                    const Brush &brush,
                                    Object &object,
                                    const IndexMask &node_mask,
                                    const float brush_strength)
{
  const char *enabled = std::getenv("BLENDER_SCULPT_GPU_SMOOTH_A1");
  const char *mode = std::getenv("BLENDER_SCULPT_GPU_SMOOTH_MODE");
  if (!enabled || !STREQ(enabled, "1") || !mode ||
      !(STREQ(mode, "strong") || STREQ(mode, "dense"))) return false;
  namespace recovery = sculpt_physics::smooth_recovery_d13;
  const char *policy_env = std::getenv("BLENDER_SCULPT_D13_SMOOTH_RECOVERY");
  const auto policy = policy_env ? recovery::parse(policy_env) : recovery::Policy::Classic;
  const auto fallback = [](const char *reason) {
    if (std::getenv("BLENDER_SCULPT_SMOOTH_DIAG"))
      std::printf("[STABLE01_SMOOTH_NATIVE] result=FALLBACK reason=%s\n",reason);
    return false;
  };
  if (policy != recovery::Policy::Classic && policy != recovery::Policy::Original)
    return fallback("policy");
  SculptSession &ss = *object.runtime->sculpt_session;
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const auto &layer = layer_delta_smooth_v01::state();
  if (!ss.cache || pbvh.type() != bke::pbvh::Type::Mesh ||
      ss.deform_modifiers_active || ss.shapekey_active ||
      (layer.object == &object && layer.mesh_l0) ||
      bke::multires_layers::base_modifier(object) != nullptr ||
      ss.cache->tile_pass != 0 || ss.cache->radial_symmetry_pass != 0 ||
      (brush.flag2 & BRUSH_SCULPT_SMOOTH_SHAPE_PRESERVE))
    return fallback("scope");
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  const PositionDeformData pos(depsgraph,object);
  const MeshAttributeData attr(mesh);
  const Span<float3> normals = bke::pbvh::vert_normals_eval(depsgraph,object);
  if (mesh.verts_num <= 0 || pos.eval.size() != mesh.verts_num ||
      normals.size() != mesh.verts_num || !std::isfinite(brush_strength) ||
      !std::isfinite(ss.cache->radius) || ss.cache->radius <= 0)
    return fallback("layout");
  /* Hidden topology requires a separate neighbor-graph contract. Reject
   * rather than let hidden edges participate as visible neighbors. */
  for (const bool hidden : attr.hide_poly) if (hidden) return fallback("hidden_faces");
  for (const bool hidden : attr.hide_vert) if (hidden) return fallback("hidden_vertices");
  const Span<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
  struct Target { int vertex; float factor; };
  std::vector<Target> targets;
  stable01_smooth::Workset work;
  std::vector<stable01_smooth::Point> result;
  Vector<int> write_vertices;
  Vector<float3> write_translations;
  try {
    /* Bound host work, including exact CSR key and miss construction. */
    constexpr int64_t host_budget = int64_t(512) * 1024 * 1024;
    if (int64_t(mesh.verts_num) * 112 + int64_t(mesh.edges_num) * 32 > host_budget)
      return fallback("budget");
    LocalData tls;
    bool factors_valid=true;
    node_mask.foreach_index([&](const int ni) {
      const auto &node = nodes[ni];
      const Span<int> verts = node.verts();
      tls.factors.resize(verts.size());
      tls.distances.resize(verts.size());
      calc_factors_common_mesh_indexed(depsgraph,brush,object,attr,pos.eval,normals,node,
                                      tls.factors,tls.distances);
      scale_factors(tls.factors,std::clamp(brush_strength,0.0f,1.0f));
      for (const int j : verts.index_range()) {
        const int v = verts[j];
        const float factor = tls.factors[j];
        if (v<0 || v>=mesh.verts_num || !std::isfinite(factor)) {
          factors_valid=false; continue;
        }
        if (factor > 0.0f && (attr.mask.is_empty() || attr.mask[v] < 0.999f))
          targets.push_back({v,std::min(1.0f,std::clamp(factor,1.0e-4f,1.0f)*1.75f)});
      }
    });
    if (!factors_valid) return fallback("factors");
    if (targets.empty()) return true;
    std::sort(targets.begin(),targets.end(),[](const Target &a,const Target &b) {return a.vertex<b.vertex;});
    for (size_t j=0;j<targets.size();++j) {
      const auto &t=targets[j];
      if (t.vertex<0 || t.vertex>=mesh.verts_num || (j && targets[j-1].vertex==t.vertex))
        return fallback("active_identity");
      const float3 n=normals[t.vertex];
      work.active.push_back(t.vertex); work.weights.push_back(t.factor);
      work.normals.push_back({n.x,n.y,n.z});
    }
    work.positions.reserve(mesh.verts_num);
    for (const float3 &p : pos.eval) work.positions.push_back({p.x,p.y,p.z});
    /* One value-owned host graph per calling thread, no retained Blender pointers.
     * Exact ordered edge comparison and current edge scale share the same scan.
     * Oversized graphs use a call-local cache instead of retaining memory. */
    static thread_local stable01_smooth::CsrCache resident_csr;
    stable01_smooth::CsrCache local_csr;
    const auto edges=mesh.edges();
    constexpr uint64_t csr_budget=uint64_t(64)*1024*1024;
    const bool retain=stable01_smooth::CsrCache::payload_bytes(mesh.verts_num,edges.size())<=csr_budget;
    if (!retain) resident_csr=stable01_smooth::CsrCache{};
    auto &csr=retain?resident_csr:local_csr;
    double edge_sum=0;
    int64_t edge_count=0;
    bool csr_hit=false;
    if (!csr.prepare(mesh.verts_num,edges.size(),
                     [&](size_t i) {
                       const int2 e=edges[i];
                       return stable01_smooth::CsrCache::Edge{e[0],e[1]};
                     },
                     [&](const stable01_smooth::CsrCache::Edge &e) {
                       const float3 a=pos.eval[e[0]], b=pos.eval[e[1]];
                       const double x=double(a.x)-b.x,y=double(a.y)-b.y,z=double(a.z)-b.z;
                       edge_sum+=std::sqrt(x*x+y*y+z*z); ++edge_count;
                     },csr_hit))
      return fallback("edge_identity");
    work.reference_edge=float(edge_sum/double(edge_count));
    work.radius=double(ss.cache->radius);
    if (std::getenv("BLENDER_SCULPT_SMOOTH_DIAG"))
      std::printf("[STABLE01_SMOOTH_HOST_CSR] hit=%d retained=%d vertices=%d edges=%zu\n",
                  int(csr_hit),int(retain),mesh.verts_num,size_t(edges.size()));
    if (!stable01_smooth::solve_cuda(work,policy,result,csr.offsets,csr.neighbors) ||
        result.size()!=targets.size())
      return fallback("cuda");
    /* Clip/lock against the current positions, before any native store.
     * Publish active nonzero translations only, never touch a protected
     * vertex merely by adding zero to its original floating-point value. */
    Array<float3> compact_translations(targets.size());
    for (const int64_t i:compact_translations.index_range()) {
      const auto &p=result[size_t(i)];
      compact_translations[i]=float3(p.x,p.y,p.z)-pos.eval[work.active[size_t(i)]];
    }
    const Span<int> active_span(work.active.data(),work.active.size());
    clip_and_lock_translations(sd,ss,pos.eval,active_span,compact_translations.as_mutable_span());
    write_vertices.reserve(targets.size());
    write_translations.reserve(targets.size());
    for (const int64_t i:compact_translations.index_range()) {
      const float3 p=compact_translations[i];
      const float3 next=pos.eval[active_span[i]]+p;
      if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
          !std::isfinite(next.x) || !std::isfinite(next.y) || !std::isfinite(next.z))
        return fallback("translation");
      if (p!=float3(0)) {
        write_vertices.append(active_span[i]);
        write_translations.append(p);
      }
    }

  }
  catch (...) { return fallback("prepare"); }
  /* All potentially failing preparation precedes this native writer. Do not
   * catch a partial store and retry the stock brush. Undo is owned by the
   * existing Sculpt dispatcher, as for the normal Mesh brush. */
  if (!write_vertices.is_empty()) {
    pos.deform(write_translations.as_mutable_span(),write_vertices.as_span());
  }
  if (std::getenv("BLENDER_SCULPT_SMOOTH_DIAG"))
    std::printf("[STABLE01_SMOOTH_NATIVE] result=APPLIED policy=%s active=%zu\n",
                recovery::name(policy),targets.size());
  return true;
}
#endif

BLI_NOINLINE static void do_smooth_brush_mesh(const Depsgraph &depsgraph,
                                              const Sculpt &sd,
                                              const Brush &brush,
                                              Object &object,
                                              const IndexMask &node_mask,
                                              const float brush_strength)
{
  const SculptSession &ss = *object.runtime->sculpt_session;
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  MutableSpan<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  const OffsetIndices faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();
  const GroupedSpan<int> vert_to_face_map = mesh.vert_to_face_map();
  const MeshAttributeData attribute_data(mesh);

  const PositionDeformData position_data(depsgraph, object);
  const Span<float3> vert_normals = bke::pbvh::vert_normals_eval(depsgraph, object);

  Array<int> node_offset_data;
  const OffsetIndices<int> node_vert_offsets = create_node_vert_offsets(
      nodes, node_mask, node_offset_data);
  Array<float3> new_positions(node_vert_offsets.total_size());
  Array<float> all_factors(node_vert_offsets.total_size());
  Array<float> all_distances(node_vert_offsets.total_size());

  threading::EnumerableThreadSpecific<LocalData> all_tls;

  const auto &delta_state = layer_delta_smooth_v01::state();
  const bool isolate_l0 = delta_state.object == &object && delta_state.mesh_l0 &&
                          delta_state.mesh_reference.size() == position_data.eval.size();
  Array<float3> layer_values;
  if (isolate_l0) { layer_values.reinitialize(position_data.eval.size()); }

  /* Calculate the new positions into a separate array in a separate loop because multiple loops
   * are updated in parallel. Without this there would be non-threadsafe access to changing
   * positions in other bke::pbvh::Tree nodes. */
  for (const float strength : iteration_strengths(brush_strength)) {
    if (isolate_l0) {
      for (const int i : layer_values.index_range()) {
        layer_values[i] = position_data.eval[i] - delta_state.mesh_reference[i];
      }
    }
    node_mask.foreach_index(
        [&](const int i, const int pos) {
          LocalData &tls = all_tls.local();
          const Span<int> verts = nodes[i].verts();
          const MutableSpan<float> node_factors = all_factors.as_mutable_span().slice(
              node_vert_offsets[pos]);
          calc_factors_common_mesh_indexed(
              depsgraph,
              brush,
              object,
              attribute_data,
              position_data.eval,
              vert_normals,
              nodes[i],
              node_factors,
              all_distances.as_mutable_span().slice(node_vert_offsets[pos]));
          scale_factors(node_factors, strength);
          const GroupedSpan<int> neighbors = calc_vert_neighbors_interior(
              faces,
              corner_verts,
              vert_to_face_map,
              ss.boundary_info_cache->verts,
              ss.boundary_info_cache->edges,
              attribute_data.hide_poly,
              verts,
              node_factors,
              tls.neighbor_offsets,
              tls.neighbor_data);
          smooth::neighbor_data_average_mesh_check_loose(
              isolate_l0 ? layer_values.as_span() : position_data.eval,
              verts,
              neighbors,
              new_positions.as_mutable_span().slice(node_vert_offsets[pos]));
          if (isolate_l0) {
            MutableSpan<float3> targets = new_positions.as_mutable_span().slice(node_vert_offsets[pos]);
            for (const int j : verts.index_range()) {
              targets[j] += delta_state.mesh_reference[verts[j]];
            }
          }
        },
        exec_mode::grain_size(1));

    node_mask.foreach_index(
        [&](const int i, const int pos) {
          LocalData &tls = all_tls.local();
          apply_positions_faces(sd,
                                brush,
                                vert_normals,
                                nodes[i],
                                object,
                                tls,
                                all_factors.as_mutable_span().slice(node_vert_offsets[pos]),
                                new_positions.as_span().slice(node_vert_offsets[pos]),
                                position_data);
        },
        exec_mode::grain_size(1));
  }
}

#ifdef WITH_STABLE01_SMOOTH_WARP
/* S04A read-only diagnostic. PBVH candidates are an upper bound, not an
 * active brush set. Raw CCG IDs intentionally remain distinct: discovering
 * seam aliases is not a permission to smooth or publish them. */
static void stable01_smooth_grid_shadow(const Object &object,
                                        const bke::pbvh::Tree &pbvh,
                                        const IndexMask &node_mask)
{
  const char *env=std::getenv("BLENDER_STABLE01_SMOOTH_GRID_SHADOW");
  if (!env || !STREQ(env,"1")) return;
  try {
    const SculptSession &ss=*object.runtime->sculpt_session;
    if (!ss.subdiv_ccg) return;
    const SubdivCCG &ccg=*ss.subdiv_ccg;
    const CCGKey key=BKE_subdiv_ccg_key_top_level(ccg);
    const int64_t total=int64_t(ccg.grids_num)*key.grid_area;
    constexpr size_t point_cap=32768, edge_cap=524288;
    if (key.grid_area<=0 || total<=0 || total>2147483647LL ||
        total!=ccg.positions.size()) return;
    const auto nodes=pbvh.nodes<bke::pbvh::GridsNode>();
    std::vector<int> candidates;
    bool fits=true;
    node_mask.foreach_index([&](const int i) {
      for (const int grid:nodes[i].grids()) {
        if (!fits) return;
        if (grid<0 || grid>=ccg.grids_num ||
            size_t(key.grid_area)>point_cap-candidates.size()) {fits=false;return;}
        for (int j=0;j<key.grid_area;++j) candidates.push_back(grid*key.grid_area+j);
      }
    });
    if (!fits || candidates.empty()) {
      std::printf("[STABLE01_SMOOTH_GRID_SHADOW] result=SKIP reason=budget_or_empty\n");
      return;
    }
    std::sort(candidates.begin(),candidates.end());
    candidates.erase(std::unique(candidates.begin(),candidates.end()),candidates.end());
    stable01_smooth::RegionalGraph graph;
    size_t aliased_rows=0;
    const bool ok=stable01_smooth::build_regional_graph(
        candidates,int(total),2,point_cap,edge_cap,
        [&](int id,std::vector<int> &row) {
          const auto coord=SubdivCCGCoord::from_index(key,id);
          SubdivCCGNeighbors neighbors;
          BKE_subdiv_ccg_neighbor_coords_get(ccg,coord,true,neighbors);
          if (!neighbors.duplicates().is_empty()) ++aliased_rows;
          for (const auto n:neighbors.unique()) {
            if (!BKE_subdiv_ccg_check_coord_valid(ccg,n)) return false;
            row.push_back(n.to_index(key));
          }
          return true;
        },graph);
    std::printf("[STABLE01_SMOOTH_GRID_SHADOW] result=%s candidates=%zu support=%zu rows=%zu aliases=%zu edges=%zu\n",
                ok?"READ_FOOTPRINT":"SKIP",candidates.size(),graph.global.size(),
                graph.queried_rows,aliased_rows,graph.neighbors.size());
  }
  catch (...) {
    std::printf("[STABLE01_SMOOTH_GRID_SHADOW] result=SKIP reason=prepare\n");
  }
}
#endif

static void calc_grids(const Depsgraph &depsgraph,
                       const Sculpt &sd,
                       const OffsetIndices<int> faces,
                       const Span<int> corner_verts,
                       const BitSpan boundary_verts,
                       const Set<OrderedEdge> &boundary_edges,
                       Object &object,
                       const Brush &brush,
                       const float strength,
                       const bke::pbvh::GridsNode &node,
                       LocalData &tls,
                       const MutableSpan<float3> staged_translations = {})
{
  SculptSession &ss = *object.runtime->sculpt_session;
  SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;

  const Span<int> grids = node.grids();
  const MutableSpan positions = gather_grids_positions(subdiv_ccg, grids, tls.positions);

  calc_factors_common_grids(depsgraph, brush, object, positions, node, tls.factors, tls.distances);

  scale_factors(tls.factors, strength);

  tls.new_positions.resize(positions.size());
  const MutableSpan<float3> new_positions = tls.new_positions;
  smooth::neighbor_position_average_interior_grids(faces,
                                                   corner_verts,
                                                   boundary_verts,
                                                   boundary_edges,
                                                   subdiv_ccg,
                                                   grids,
                                                   tls.factors,
                                                   new_positions);

  if (staged_translations.is_empty()) {
    tls.translations.resize(positions.size());
  }
  const MutableSpan<float3> translations = staged_translations.is_empty() ?
                                               tls.translations.as_mutable_span() :
                                               staged_translations;
  BLI_assert(translations.size() == positions.size());
  translations_from_new_positions(new_positions, positions, translations);
  if (brush.flag2 & BRUSH_SCULPT_SMOOTH_SHAPE_PRESERVE) {
    tls.normals.resize(positions.size());
    gather_grids_normals(subdiv_ccg, grids, tls.normals.as_mutable_span());
    for (const int i : translations.index_range()) {
      smooth_preserve_shape_translation(translations[i], tls.normals[i]);
    }
  }
  scale_translations(translations, tls.factors);

  clip_and_lock_translations(sd, ss, positions, translations);
  if (staged_translations.is_empty()) {
    apply_translations(translations, grids, subdiv_ccg);
  }
}

/* DELTA_SMOOTH_V01: fixed sparse reference, Jacobi reads followed by separate writes.
 * Reads delta = live CCG - (stroke-start CCG - stitched weighted active-layer delta).
 * Thus no curvature from base/other layers enters the smoothing average. */
/* LAYER_DELTA_SMOOTH_GUARD_V02
 * Mirror clipping may snap a stationary point to its plane. For isolated
 * Smooth, a zero layer delta must stay stationary, including masked samples. */
static void clip_layer_delta_translations(const Sculpt &sd,
                                          const SculptSession &ss,
                                          const Span<float3> positions,
                                          const MutableSpan<float3> translations)
{
  if (!ss.cache || ss.cache->mirror_modifier_clip.flag == 0) {
    clip_and_lock_translations(sd, ss, positions, translations);
    return;
  }
  Vector<int, 64> stationary;
  for (const int i : translations.index_range()) {
    const float3 &delta = translations[i];
    if (delta.x == 0.0f && delta.y == 0.0f && delta.z == 0.0f) {
      stationary.append(i);
    }
  }
  clip_and_lock_translations(sd, ss, positions, translations);
  for (const int i : stationary) {
    translations[i] = float3(0.0f);
  }
}

#ifdef WITH_STABLE01_SMOOTH_WARP
/* S04E-G: canonical regional physical graph. All aliases of a writable
 * point must be present in the native Undo region with equal factors.
 * Whole-dab fallback on conflict; no persistent layer writer here. */
static bool try_stable01_smooth_grids(const Depsgraph &depsgraph,
                                     const Sculpt &sd,
                                     const Brush &brush,
                                     Object &object,
                                     const IndexMask &node_mask,
                                     const float brush_strength)
{
  namespace delta=layer_delta_smooth_v01;
  namespace recovery=sculpt_physics::smooth_recovery_d13;
  namespace gpu=stable01_smooth;
  const char *enabled=std::getenv("BLENDER_STABLE01_SMOOTH_GRIDS");
  const char *gpu_enabled=std::getenv("BLENDER_SCULPT_GPU_SMOOTH_A1");
  const char *mode=std::getenv("BLENDER_SCULPT_GPU_SMOOTH_MODE");
  if (!enabled || !STREQ(enabled,"1") || !gpu_enabled || !STREQ(gpu_enabled,"1") ||
      !mode || !(STREQ(mode,"strong") || STREQ(mode,"dense"))) return false;
  const auto fallback=[](const char *why) {
    if (std::getenv("BLENDER_SCULPT_SMOOTH_DIAG"))
      std::printf("[STABLE01_SMOOTH_GRIDS] result=FALLBACK reason=%s\n",why);
    return false;
  };
  const char *policy_env=std::getenv("BLENDER_SCULPT_D13_SMOOTH_RECOVERY");
  const auto policy=policy_env?recovery::parse(policy_env):recovery::Policy::Classic;
  if (policy!=recovery::Policy::Classic && policy!=recovery::Policy::Original)
    return fallback("policy");
  const int rings=policy==recovery::Policy::Classic?1:2;
  SculptSession &ss=*object.runtime->sculpt_session;
  const auto *mmd=ss.multires_modifier;
  if (!ss.cache || !ss.subdiv_ccg || !mmd ||
      mmd->sculpt_displacement_enabled || mmd->sculpt_shrinkwrap_enabled ||
      ss.deform_modifiers_active || ss.shapekey_active ||
      ss.cache->tile_pass!=0 || ss.cache->radial_symmetry_pass!=0 ||
      brush.sculpt_brush_type!=SCULPT_BRUSH_TYPE_SMOOTH ||
      brush.smooth_deform_type!=BRUSH_SMOOTH_DEFORM_LAPLACIAN ||
      (brush.flag2 & BRUSH_SCULPT_SMOOTH_SHAPE_PRESERVE) ||
      !std::isfinite(brush_strength) || !std::isfinite(ss.cache->radius) ||
      ss.cache->radius<=0) return fallback("scope");
  SubdivCCG &ccg=*ss.subdiv_ccg;
  const CCGKey key=BKE_subdiv_ccg_key_top_level(ccg);
  const int64_t total=int64_t(ccg.grids_num)*key.grid_area;
  if (key.grid_size<=1 || key.grid_area<=0 || total<=0 ||
      total>2147483647LL || total!=ccg.positions.size() ||
      !ccg.grid_hidden.is_empty() ||
      (!ccg.masks.is_empty() && ccg.masks.size()!=total))
    return fallback("layout_or_hidden");
  const auto &state=delta::state();
  const bool isolated=delta::owns(object) && !delta::uses_native_smooth(object) &&
                      state.ready && !state.mesh_l0 && state.ccg==&ccg &&
                      !state.gpu_halo_disabled;
  /* Any layer-stack route not already certified by native preparation stays
   * native. In particular do not replace failed Preserve Other Layers. */
  if ((!mmd->sculpt_layers.is_empty() || delta::owns(object)) && !isolated)
    return fallback("layer_scope");
  const auto &pbvh=*bke::object::pbvh_get(object);
  const auto nodes=pbvh.nodes<bke::pbvh::GridsNode>();
  struct Target {int id;float weight;};
  std::vector<Target> targets,raw_targets;
  std::vector<int> write_grids;
  std::vector<float3> writes;
  size_t support_count=0;
  try {
    constexpr size_t point_cap=32768, edge_cap=524288, candidate_cap=262144;
    size_t candidates=0;
    bool valid=true;
    LocalData tls;
    node_mask.foreach_index([&](const int ni) {
      if (!valid) return;
      const auto &node=nodes[ni];
      const Span<int> grids=node.grids();
      if (size_t(grids.size())>(candidate_cap-candidates)/size_t(key.grid_area)) {
        valid=false;return;
      }
      candidates+=size_t(grids.size())*key.grid_area;
      for (int grid:grids) if (grid<0 || grid>=ccg.grids_num) {valid=false;return;}
      const auto positions=gather_grids_positions(ccg,grids,tls.positions);
      calc_factors_common_grids(depsgraph,brush,object,positions,node,tls.factors,tls.distances);
      if (tls.factors.size()!=positions.size() ||
          positions.size()!=grids.size()*key.grid_area) {valid=false;return;}
      scale_factors(tls.factors,std::clamp(brush_strength,0.0f,1.0f));
      int local=0;
      for (int grid:grids) for (int j=0;j<key.grid_area;++j,++local) {
        const int id=grid*key.grid_area+j;
        const float factor=tls.factors[local];
        const float mask=ccg.masks.is_empty()?0.0f:ccg.masks[id];
        if (!std::isfinite(factor) || !std::isfinite(mask)) {valid=false;return;}
        if (factor<=0 || mask>=0.999f) continue;
        if (raw_targets.size()>=candidate_cap) {valid=false;return;}
        raw_targets.push_back({id,std::min(1.0f,std::clamp(factor,1.0e-4f,1.0f)*1.75f)});
      }
    });
    if (!valid) return fallback("candidate_budget");
    if (raw_targets.empty()) return true;
    std::sort(raw_targets.begin(),raw_targets.end(),[](const Target &a,const Target &b){return a.id<b.id;});
    for (size_t i=1;i<raw_targets.size();++i)
      if (raw_targets[i-1].id==raw_targets[i].id) return fallback("duplicate_active");
    gpu::CanonicalAliases aliases(int(total),candidate_cap);
    const auto get_aliases=[&](int id,std::vector<int> &v) {
      return stable01_ccg::alias_ids(ccg,key,id,v);
    };
    std::map<int,float> physical;
    for (const auto &t:raw_targets) {
      int id;
      if (!aliases.resolve(t.id,get_aliases,id)) return fallback("alias_identity");
      if (physical.find(id)!=physical.end()) continue;
      for (int raw:aliases.members(id)) {
        const auto it=std::lower_bound(raw_targets.begin(),raw_targets.end(),raw,
                                     [](const Target &t,int v){return t.id<v;});
        if (it==raw_targets.end() || it->id!=raw || it->weight!=t.weight)
          return fallback("alias_factor_or_undo");
      }
      if (physical.size()>=point_cap) return fallback("active_budget");
      physical.emplace(id,t.weight);
    }
    std::vector<int> active_ids;
    active_ids.reserve(physical.size()); targets.reserve(physical.size());
    for (const auto &entry:physical) {
      active_ids.push_back(entry.first);
      targets.push_back({entry.first,entry.second});
    }
    gpu::RegionalGraph graph;
    if (!gpu::build_regional_graph(active_ids,int(total),rings,point_cap,edge_cap,
         [&](int id,std::vector<int> &row) {
           return stable01_ccg::physical_row(ccg,key,aliases,id,row);
         },graph)) return fallback("support");
    support_count=graph.global.size();
    gpu::Workset work;
    work.active=graph.active;
    work.positions.reserve(support_count);
    for (int id:graph.global) {
      const float3 live=ccg.positions[id];
      float3 p=live;
      const float3 *ref=nullptr;
      if (isolated) {
        ref=state.reference.lookup_ptr(id);
        if (!ref) return fallback("uncaptured_reference");
        p-=*ref;
      }
      if (!delta::finite(p) || !delta::finite(live)) return fallback("support_nonfinite");
      for (int raw:aliases.members(id)) {
        if (ccg.positions[raw]!=live) return fallback("alias_position");
        if (isolated) {
          const float3 *other=state.reference.lookup_ptr(raw);
          if (!other || *other!=*ref) return fallback("alias_reference");
        }
      }
      work.positions.push_back({p.x,p.y,p.z});
    }
    double edge_sum=0;
    size_t edge_count=0;
    for (size_t i=0;i<targets.size();++i) {
      const auto &t=targets[i];
      const auto n=ccg.normal_sample_for_read(t.id);
      if (!delta::finite(n)) return fallback("normal");
      work.normals.push_back({n.x,n.y,n.z});
      work.weights.push_back(t.weight);
      const int local=graph.active[i];
      const auto p=ccg.positions[t.id];
      for (int j=graph.offsets[local];j<graph.offsets[local+1];++j) {
        const auto q=ccg.positions[graph.global[graph.neighbors[j]]];
        const double x=double(p.x)-q.x,y=double(p.y)-q.y,z=double(p.z)-q.z;
        edge_sum+=std::sqrt(x*x+y*y+z*z);++edge_count;
      }
    }
    if (!edge_count) return fallback("edge_scale");
    /* Regional composed-surface scale is explicitly a preview choice, not
     * historical global reference-edge parity on a Multires mesh. */
    work.reference_edge=float(edge_sum/double(edge_count));
    work.radius=double(ss.cache->radius);
    std::vector<gpu::Point> result;
    if (!gpu::solve_cuda(work,policy,result,graph.offsets,graph.neighbors) ||
        result.size()!=targets.size()) return fallback("cuda");
    Array<float3> current(targets.size()),changes(targets.size());
    for (size_t i=0;i<targets.size();++i) {
      current[i]=ccg.positions[targets[i].id];
      const auto p=work.positions[work.active[i]],q=result[i];
      changes[i]=float3(q.x,q.y,q.z)-float3(p.x,p.y,p.z);
      if (!delta::finite(changes[i])) return fallback("translation");
    }
    clip_layer_delta_translations(sd,ss,current,changes);
    struct Write {int id;float3 value;};
    std::vector<Write> staged_writes;
    staged_writes.reserve(raw_targets.size());
    for (size_t i=0;i<targets.size();++i) {
      const float3 v=changes[i];
      if (!delta::finite(v) || !delta::finite(current[i]+v)) return fallback("clip");
      if (v==float3(0)) continue;
      /* Every raw destination was in the original active PBVH node mask;
       * same live positions and same clipped translation on every alias. */
      for (int raw:aliases.members(targets[i].id)) staged_writes.push_back({raw,v});
    }
    std::sort(staged_writes.begin(),staged_writes.end(),
              [](const Write &a,const Write &b){return a.id<b.id;});
    int previous=-1;
    for (const auto &entry:staged_writes) {
      if (entry.id<=previous) return fallback("duplicate_write");
      previous=entry.id;
      const int grid=entry.id/key.grid_area;
      if (write_grids.empty() || write_grids.back()!=grid) {
        write_grids.push_back(grid);
        writes.resize(writes.size()+key.grid_area,float3(0));
      }
      writes[writes.size()-key.grid_area+entry.id%key.grid_area]=entry.value;
    }
  }
  catch (...) {return fallback("prepare");}
  /* Use the existing instrumented CCG translation writer, not direct
   * position stores or layer payload publication. Never retry after writes. */
  if (!write_grids.empty()) {
    apply_translations(Span<float3>(writes.data(),writes.size()),
                       Span<int>(write_grids.data(),write_grids.size()),ccg);
  }
  if (std::getenv("BLENDER_SCULPT_SMOOTH_DIAG"))
    std::printf("[STABLE01_SMOOTH_GRIDS] result=APPLIED policy=%s active=%zu support=%zu grids=%zu isolated=%d\n",
                recovery::name(policy),targets.size(),support_count,write_grids.size(),int(isolated));
  return true;
}
#endif

static bool do_layer_delta_smooth(const Depsgraph &depsgraph,
                                 const Sculpt &sd,
                                 const Brush &brush,
                                 Object &object,
                                 const IndexMask &node_mask,
                                 const float brush_strength)
{
  namespace delta = layer_delta_smooth_v01;
  bke::sculpt_cold_v01::Scope profile("smooth.delta_brush", &object);
  /* Intentional native routing is not a failed Delta Smooth preparation.
   * This also covers Shift and Auto Smooth using the stroke's original choice. */
  if (delta::uses_native_smooth(object)) {
    return false;
  }
  if (!delta::owns(object)) {
    const SculptSession &session = *object.runtime->sculpt_session;
    const MultiresModifierData *mmd = session.multires_modifier;
    if (delta::enabled() && mmd && delta::targets_layer(*mmd)) {
      delta::fail("stroke_not_prepared");
      return true;
    }
    return false;
  }
  if (!delta::prepare_region(object, node_mask)) { return true; }
  SculptSession &ss = *object.runtime->sculpt_session;
  SubdivCCG &ccg = *ss.subdiv_ccg;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  const Mesh &mesh = *id_cast<const Mesh *>(object.data);
  const OffsetIndices faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();
  Array<int> offset_data;
  const OffsetIndices<int> offsets = create_node_vert_offsets(key, nodes, node_mask, offset_data);
  Array<float3> changes(offsets.total_size());
  threading::EnumerableThreadSpecific<LocalData> all_tls;
  const auto &reference = delta::state().reference;
  const char *grid_read_env = std::getenv("BLENDER_SCULPT_DELTA_GRID_READ_V01");
  const bool use_grid_read = grid_read_env && grid_read_env[0] == '1' && grid_read_env[1] == '\0';
  /* PERF04 experimental two-scale stencil. Work on the active delta only.
   * Keep the original one-ring stencil at seams and fade the wider stencil
   * out near grid boundaries. All wide reads are inside prepared grids.
   * Do not change the default solver before native comparison. */
  const char *multiscale_env = std::getenv("BLENDER_SCULPT_DELTA_MULTISCALE_PERF04");
  const bool multiscale = multiscale_env && multiscale_env[0] == '1' &&
                          multiscale_env[1] == '\0' && ccg.level >= 5;
  const int wide_step = multiscale ? (1 << std::min(int(ccg.level) - 4, 3)) : 1;
  const char *trace = std::getenv("BLENDER_LAYER_RESP_TRACE");
  const bool trace_multiscale = multiscale && trace && trace[0] == '1' && trace[1] == '\0';
  std::atomic<int64_t> wide_samples{0};
  if (trace_multiscale) {
    std::printf("[PERF04_DELTA_MULTISCALE] level=%d step=%d nodes=%lld\n",
                int(ccg.level), wide_step, static_cast<long long>(node_mask.size()));
  }
  const auto read_delta = [&](const SubdivCCGCoord coord) -> float3 {
    const int index = coord.to_index(key);
    return ccg.positions[index] - reference.lookup(index);
  };
  for (const float strength : iteration_strengths(brush_strength)) {
    if (strength <= 0.0f) { continue; }
    node_mask.foreach_index([&](const int i, const int pos) {
      LocalData &tls = all_tls.local();
      const Span<int> grids = nodes[i].grids();
      const MutableSpan positions = gather_grids_positions(ccg, grids, tls.positions);
      calc_factors_common_grids(depsgraph, brush, object, positions, nodes[i],
                                tls.factors, tls.distances);
      scale_factors(tls.factors, strength);
      MutableSpan<float3> node_changes = changes.as_mutable_span().slice(offsets[pos]);
      int64_t node_wide_samples = 0;
      int local_index = 0;
      for (const int grid : grids) {
        const float3 *grid_reference = use_grid_read ? reference.complete_grid_data(grid) : nullptr;
        const int grid_offset = grid * key.grid_area;
        const auto read_grid_delta = [&](const SubdivCCGCoord coord) -> float3 {
          if (grid_reference && coord.grid_index == grid) {
            const int index = coord.to_index(key);
            return ccg.positions[index] - grid_reference[index - grid_offset];
          }
          return read_delta(coord);
        };
        for (int y = 0; y < key.grid_size; y++) {
          for (int x = 0; x < key.grid_size; x++, local_index++) {
            node_changes[local_index] = float3(0.0f);
            if (tls.factors[local_index] == 0.0f) { continue; }
            const SubdivCCGCoord coord{grid, short(x), short(y)};
            SubdivCCGNeighbors neighbors;
            BKE_subdiv_ccg_neighbor_coords_get(ccg, coord, false, neighbors);
            if (boundary::vert_is_boundary(faces, corner_verts,
                                           ss.boundary_info_cache->verts,
                                           ss.boundary_info_cache->edges, ccg, coord)) {
              if (neighbors.coords.size() == 2) { neighbors.coords.clear(); }
              else {
                neighbors.coords.remove_if([&](const SubdivCCGCoord neighbor) {
                  return !boundary::vert_is_boundary(faces, corner_verts,
                      ss.boundary_info_cache->verts, ss.boundary_info_cache->edges, ccg, neighbor);
                });
              }
            }
            if (neighbors.coords.is_empty()) { continue; }
            const float3 center = read_grid_delta(coord);
            float3 translation(0.0f);
            for (const SubdivCCGCoord neighbor : neighbors.coords) {
              translation += read_grid_delta(neighbor) - center;
            }
            translation /= float(neighbors.coords.size());
            if (multiscale) {
              const int edge_distance = std::min(std::min(x, y),
                  std::min(key.grid_size - 1 - x, key.grid_size - 1 - y));
              /* At least one sample of clearance for every wide read.
               * Continuous ramp avoids a hard transition to the seam path. */
              /* Do not jump across fully excluded brush samples (mask,
               * hide, clipping, automask or brush falloff). Keep the
               * ordinary stencil when a wide ray leaves the active region.
               * Partial factors still use the standard center weighting. */
              bool wide_allowed = edge_distance > wide_step && neighbors.coords.size() == 4;
              for (int step = 1; wide_allowed && step <= wide_step; ++step) {
                const int dy = step * key.grid_size;
                wide_allowed = tls.factors[local_index - step] > 0.0f &&
                               tls.factors[local_index + step] > 0.0f &&
                               tls.factors[local_index - dy] > 0.0f &&
                               tls.factors[local_index + dy] > 0.0f;
              }
              if (wide_allowed) {
                if (trace_multiscale) { ++node_wide_samples; }
                const float blend = 0.5f * std::min(
                    1.0f, float(edge_distance - wide_step) / float(wide_step));
                const float3 wide =
                    ((read_grid_delta({grid, short(x - wide_step), short(y)}) - center) +
                     (read_grid_delta({grid, short(x + wide_step), short(y)}) - center) +
                     (read_grid_delta({grid, short(x), short(y - wide_step)}) - center) +
                     (read_grid_delta({grid, short(x), short(y + wide_step)}) - center)) * 0.25f;
                translation = translation * (1.0f - blend) + wide * blend;
              }
            }
            if (brush.flag2 & BRUSH_SCULPT_SMOOTH_SHAPE_PRESERVE) {
              smooth_preserve_shape_translation(translation, ccg.normal_sample_for_read(coord.to_index(key)));
            }
            node_changes[local_index] = translation * tls.factors[local_index];
          }
        }
      }
      clip_layer_delta_translations(sd, ss, positions, node_changes);
      if (trace_multiscale && node_wide_samples) {
        wide_samples.fetch_add(node_wide_samples, std::memory_order_relaxed);
      }
    }, exec_mode::grain_size(1));
    /* A barrier separates all neighbor reads from all position writes, including other nodes. */
    node_mask.foreach_index([&](const int i, const int pos) {
      apply_translations(changes.as_span().slice(offsets[pos]), nodes[i].grids(), ccg);
    }, exec_mode::grain_size(1));
  }
  if (trace_multiscale) {
    std::printf("[PERF04_DELTA_MULTISCALE_EFFECT] level=%d wide_samples=%lld\n",
                int(ccg.level), static_cast<long long>(wide_samples.load(std::memory_order_relaxed)));
  }
  return true;
}

static void calc_bmesh(const Depsgraph &depsgraph,
                       const Sculpt &sd,
                       Object &object,
                       const Brush &brush,
                       const float strength,
                       bke::pbvh::BMeshNode &node,
                       LocalData &tls)
{
  SculptSession &ss = *object.runtime->sculpt_session;

  const Set<BMVert *, 0> &verts = BKE_pbvh_bmesh_node_unique_verts(&node);
  const MutableSpan positions = gather_bmesh_positions(verts, tls.positions);

  calc_factors_common_bmesh(depsgraph, brush, object, positions, node, tls.factors, tls.distances);

  scale_factors(tls.factors, strength);

  tls.new_positions.resize(verts.size());
  const MutableSpan<float3> new_positions = tls.new_positions;
  smooth::neighbor_position_average_interior_bmesh(verts, tls.factors, new_positions);

  tls.translations.resize(verts.size());
  const MutableSpan<float3> translations = tls.translations;
  translations_from_new_positions(new_positions, positions, translations);
  if (brush.flag2 & BRUSH_SCULPT_SMOOTH_SHAPE_PRESERVE) {
    tls.normals.resize(positions.size());
    gather_bmesh_normals(verts, tls.normals.as_mutable_span());
    for (const int i : translations.index_range()) {
      smooth_preserve_shape_translation(translations[i], tls.normals[i]);
    }
  }
  scale_translations(translations, tls.factors);

  clip_and_lock_translations(sd, ss, positions, translations);
  apply_translations(translations, verts);
}

}  // namespace smooth_cc

void do_smooth_brush(const Depsgraph &depsgraph,
                     const Sculpt &sd,
                     Object &object,
                     const IndexMask &node_mask,
                     const float brush_strength)
{
  PRF_scope(ProfileCategory::Editor);
  SculptSession &ss = *object.runtime->sculpt_session;
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Brush &brush = *BKE_paint_brush_for_read(&sd.paint);

  boundary::ensure_boundary_info(object);

#ifdef WITH_STABLE01_SMOOTH_WARP
  if (try_stable01_smooth_cuda(depsgraph,sd,brush,object,node_mask,brush_strength)) {
    pbvh.tag_positions_changed(node_mask);
    pbvh.update_bounds(depsgraph,object);
    return;
  }
#endif

#ifdef WITH_SCULPT_XPBD_OTHER_BRUSHES_V15
  if (try_smooth_physics_v15(
          depsgraph,sd,brush,object,node_mask,brush_strength)) {
    pbvh.tag_positions_changed(node_mask);
    pbvh.update_bounds(depsgraph,object);
    return;
  }
#endif

  switch (pbvh.type()) {
    case bke::pbvh::Type::Mesh:
      do_smooth_brush_mesh(depsgraph, sd, brush, object, node_mask, brush_strength);
      break;
    case bke::pbvh::Type::Grids: {
#ifdef WITH_STABLE01_SMOOTH_WARP
      stable01_smooth_grid_shadow(object,pbvh,node_mask);
      if (try_stable01_smooth_grids(depsgraph,sd,brush,object,node_mask,brush_strength)) {
        break;
      }
#endif
      if (do_layer_delta_smooth(depsgraph, sd, brush, object, node_mask, brush_strength)) {
        break;
      }
      const Mesh &base_mesh = *id_cast<const Mesh *>(object.data);
      const OffsetIndices faces = base_mesh.faces();
      const Span<int> corner_verts = base_mesh.corner_verts();

      /* D3-FIX01: opt-in experiment. Keep ordinary CCG neighbor reads and
       * coordinate writes in separate joined phases per iteration.
       * This is not a D4 lifetime or publication barrier. The default route
       * retains the existing numerical iteration order. */
      const char *jacobi_env = std::getenv("BLENDER_MULTIRES_SMOOTH_JACOBI_T1539");
      if (jacobi_env && jacobi_env[0] == '1' && jacobi_env[1] == '\0' &&
          !node_mask.is_empty()) {
        SubdivCCG &ccg = *ss.subdiv_ccg;
        const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
        const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
        /* Bound the additional translation buffer; existing per-thread
         * scratch is separate. Precheck before constructing int offsets. */
        constexpr int64_t sample_cap = (int64_t(64) * 1024 * 1024) / sizeof(float3);
        int64_t samples = 0;
        bool fits = key.grid_area > 0;
        node_mask.foreach_index([&](const int i) {
          if (!fits || nodes[i].grids().size() > (sample_cap - samples) / key.grid_area) {
            fits = false;
            return;
          }
          samples += int64_t(nodes[i].grids().size()) * key.grid_area;
        });
        if (fits && samples > 0) {
          Array<int> offset_data;
          const OffsetIndices<int> offsets = create_node_vert_offsets(
              key, nodes, node_mask, offset_data);
          BLI_assert(offsets.total_size() == samples);
          Array<float3> changes(offsets.total_size());
          threading::EnumerableThreadSpecific<LocalData> all_tls;
          std::printf("[T1539_SMOOTH_JACOBI] route=JACOBI samples=%lld bytes=%lld\n",
                      static_cast<long long>(samples),
                      static_cast<long long>(samples * sizeof(float3)));
          for (const float strength : iteration_strengths(brush_strength)) {
            node_mask.foreach_index(
                [&](const int i, const int pos) {
                  calc_grids(depsgraph,
                             sd,
                             faces,
                             corner_verts,
                             ss.boundary_info_cache->verts,
                             ss.boundary_info_cache->edges,
                             object,
                             brush,
                             strength,
                             nodes[i],
                             all_tls.local(),
                             changes.as_mutable_span().slice(offsets[pos]));
                },
                exec_mode::grain_size(1));
            /* foreach_index joins the read phase before any writer runs. */
            node_mask.foreach_index(
                [&](const int i, const int pos) {
                  apply_translations(changes.as_span().slice(offsets[pos]), nodes[i].grids(), ccg);
                },
                exec_mode::grain_size(1));
          }
          break;
        }
        /* No claim of Jacobi coverage on this explicit legacy fallback. */
        std::printf("[T1539_SMOOTH_JACOBI] route=LEGACY_FALLBACK reason=budget_or_empty\n");
      }

      threading::EnumerableThreadSpecific<LocalData> all_tls;
      for (const float strength : iteration_strengths(brush_strength)) {
        MutableSpan<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
        node_mask.foreach_index(
            [&](const int i) {
              LocalData &tls = all_tls.local();
              calc_grids(depsgraph,
                         sd,
                         faces,
                         corner_verts,
                         ss.boundary_info_cache->verts,
                         ss.boundary_info_cache->edges,
                         object,
                         brush,
                         strength,
                         nodes[i],
                         tls);
            },
            exec_mode::grain_size(1));
      }
      break;
    }
    case bke::pbvh::Type::BMesh: {
      vert_random_access_ensure(object);
      threading::EnumerableThreadSpecific<LocalData> all_tls;
      for (const float strength : iteration_strengths(brush_strength)) {
        MutableSpan<bke::pbvh::BMeshNode> nodes = pbvh.nodes<bke::pbvh::BMeshNode>();
        node_mask.foreach_index(
            [&](const int i) {
              LocalData &tls = all_tls.local();
              calc_bmesh(depsgraph, sd, object, brush, strength, nodes[i], tls);
            },
            exec_mode::grain_size(1));
      }
      break;
    }
  }
  pbvh.tag_positions_changed(node_mask);
  pbvh.update_bounds(depsgraph, object);
}

}  // namespace blender::ed::sculpt_paint::brushes

