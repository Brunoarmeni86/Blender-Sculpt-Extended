/* SPDX-FileCopyrightText: 2023 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 */

#include "BLI_time.h"
#include <cstdlib>
#include <new>
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <cstring>

#include <cfloat>

#include "BLI_array_utils.hh"
#include "BLI_bit_span_ops.hh"
#include "BLI_bounds.hh"
#include "BLI_listbase.h"
#include "BLI_math_geom.h"
#include "BLI_math_matrix.h"
#include "BLI_math_vector.h"
#include "BLI_math_vector.hh"
#include "BLI_stack.hh"
#include "BLI_task.hh"
#include "BLI_utildefines.h"
#include "BLI_vector.hh"
#include "BLI_vector_set.hh"

#include "DNA_object_types.h"
#include "DNA_modifier_types.h"

#include "BKE_attribute.hh"
#include "BKE_ccg.hh"
#include "BKE_customdata.hh"
#include "BKE_mesh.hh"
#include "BKE_object.hh"
#include "BKE_paint.hh"
#include "BKE_paint_bvh.hh"
#include "BKE_paint_bvh_pixels.hh"
#include "BKE_subdiv_ccg.hh"
#include "BKE_sculpt_cold_start_profile.hh"
#include "pbvh_face_indices.hh"

#include "DEG_depsgraph_query.hh"

#include "PRF_profile.hh"

#include "bmesh.hh"

#include "pbvh_intern.hh"
#include "multires_pbvh_group_probe_v01.hh"

namespace blender {

namespace bke::pbvh {

#define STACK_FIXED_DEPTH 100

/** Create invalid bounds for use with #math::min_max. */
static Bounds<float3> negative_bounds()
{
  return {float3(std::numeric_limits<float>::max()), float3(std::numeric_limits<float>::lowest())};
}

static Bounds<float3> merge_bounds(const Bounds<float3> &a, const Bounds<float3> &b)
{
  return bounds::merge(a, b);
}

int partition_along_axis(const Span<float3> face_centers,
                         MutableSpan<int> faces,
                         const int axis,
                         const float middle)
{
  const int *split = std::partition(faces.begin(), faces.end(), [&](const int face) {
    return face_centers[face][axis] >= middle;
  });
  return split - faces.begin();
}

int partition_material_indices(const Span<int> material_indices, MutableSpan<int> faces)
{
  const int first = material_indices[faces.first()];
  const int *split = std::partition(
      faces.begin(), faces.end(), [&](const int face) { return material_indices[face] == first; });
  return split - faces.begin();
}

BLI_NOINLINE static void build_mesh_leaf_nodes(const int verts_num,
                                               const OffsetIndices<int> faces,
                                               const Span<int> corner_verts,
                                               MutableSpan<MeshNode> nodes)
{
  PRF_scope(ProfileCategory::Core);
  Array<Array<int>> verts_per_node(nodes.size(), NoInitialization());
  threading::parallel_for(nodes.index_range(), 8, [&](const IndexRange range) {
    Set<int> verts;
    for (const int i : range) {
      MeshNode &node = nodes[i];

      verts.clear();
      int corners_count = 0;
      for (const int face_index : node.face_indices_) {
        const IndexRange face = faces[face_index];
        verts.add_multiple(corner_verts.slice(face));
        corners_count += face.size();
      }
      nodes[i].corners_num_ = corners_count;

      new (&verts_per_node[i]) Array<int>(verts.size());
      std::copy(verts.begin(), verts.end(), verts_per_node[i].begin());
      std::ranges::sort(verts_per_node[i]);
    }
  });

  Vector<int> owned_verts;
  Vector<int> shared_verts;
  BitVector<> vert_used(verts_num);
  for (const int i : nodes.index_range()) {
    MeshNode &node = nodes[i];

    owned_verts.clear();
    shared_verts.clear();
    for (const int vert : verts_per_node[i]) {
      if (vert_used[vert]) {
        shared_verts.append(vert);
      }
      else {
        vert_used[vert].set();
        owned_verts.append(vert);
      }
    }
    node.unique_verts_num_ = owned_verts.size();
    node.vert_indices_.reserve(owned_verts.size() + shared_verts.size());
    node.vert_indices_.add_multiple(owned_verts);
    node.vert_indices_.add_multiple(shared_verts);
  }
}

bool leaf_needs_material_split(const Span<int> faces, const Span<int> material_indices)
{
  if (material_indices.is_empty()) {
    return false;
  }
  const int first = material_indices[faces.first()];
  return std::any_of(
      faces.begin(), faces.end(), [&](const int face) { return material_indices[face] != first; });
}

static void build_nodes_recursive_mesh(const Span<int> material_indices,
                                       const int leaf_limit,
                                       const int node_index,
                                       const int parent_index,
                                       const std::optional<Bounds<float3>> &bounds_precalc,
                                       const Span<float3> face_centers,
                                       const int depth,
                                       MutableSpan<int> faces,
                                       Vector<MeshNode> &nodes)
{
  PRF_scope(ProfileCategory::Core);
  BLI_assert(parent_index >= -1);

  MeshNode &node = nodes[node_index];
  node.parent_ = parent_index;

  /* Decide whether this is a leaf or not */
  const bool below_leaf_limit = faces.size() <= leaf_limit || depth >= STACK_FIXED_DEPTH - 1;
  if (below_leaf_limit) {
    if (!leaf_needs_material_split(faces, material_indices)) {
      node.flag_ |= Node::Leaf;
      node.face_indices_ = faces;
      return;
    }
  }

  /* Add two child nodes */
  nodes[node_index].children_offset_ = nodes.size();
  nodes.resize(nodes.size() + 2);

  int split;
  if (!below_leaf_limit) {
    Bounds<float3> bounds;
    if (bounds_precalc) {
      bounds = *bounds_precalc;
    }
    else {
      bounds = threading::parallel_reduce(
          faces.index_range(),
          1024,
          negative_bounds(),
          [&](const IndexRange range, Bounds<float3> value) {
            for (const int face : faces.slice(range)) {
              math::min_max(face_centers[face], value.min, value.max);
            }
            return value;
          },
          merge_bounds);
    }
    const int axis = math::dominant_axis(bounds.max - bounds.min);

    /* Partition primitives along that axis */
    split = partition_along_axis(
        face_centers, faces, axis, math::midpoint(bounds.min[axis], bounds.max[axis]));
  }
  else {
    /* Partition primitives by material */
    split = partition_material_indices(material_indices, faces);
  }

  /* Build children */
  build_nodes_recursive_mesh(material_indices,
                             leaf_limit,
                             nodes[node_index].children_offset_,
                             node_index,
                             std::nullopt,
                             face_centers,
                             depth + 1,
                             faces.take_front(split),
                             nodes);
  build_nodes_recursive_mesh(material_indices,
                             leaf_limit,
                             nodes[node_index].children_offset_ + 1,
                             node_index,
                             std::nullopt,
                             face_centers,
                             depth + 1,
                             faces.drop_front(split),
                             nodes);
}

Tree Tree::from_spatially_organized_mesh(const Mesh &mesh)
{
  PRF_scope(ProfileCategory::Core);

  Tree pbvh(Type::Mesh);
  const Span<float3> vert_positions = mesh.vert_positions();

  const Span<MeshGroup> &spatial_groups = *mesh.runtime->spatial_groups;

  if (spatial_groups.is_empty()) {
    return pbvh;
  }

  Vector<MeshNode> &nodes = std::get<Vector<MeshNode>>(pbvh.nodes_);
  nodes.resize(spatial_groups.size());

  pbvh.prim_indices_.reinitialize(mesh.faces_num);
  array_utils::fill_index_range<int>(pbvh.prim_indices_);

  threading::parallel_for(nodes.index_range(), 8, [&](const IndexRange range) {
    for (const int node_idx : range) {
      MeshNode &pbvh_node = nodes[node_idx];
      pbvh_node.parent_ = spatial_groups[node_idx].parent;

      if (spatial_groups[node_idx].children_offset != 0) {
        pbvh_node.children_offset_ = spatial_groups[node_idx].children_offset;
      }
      else {
        pbvh_node.children_offset_ = 0;
        pbvh_node.flag_ = Node::Leaf;

        const IndexRange face_range = spatial_groups[node_idx].faces;
        const int face_count = face_range.size();

        if (face_count > 0) {
          pbvh_node.face_indices_ = Span<int>(&pbvh.prim_indices_[face_range.start()], face_count);

          pbvh_node.corners_num_ = spatial_groups[node_idx].corners_count;

          pbvh_node.unique_verts_num_ = spatial_groups[node_idx].unique_verts.size();

          pbvh_node.vert_indices_.reserve(spatial_groups[node_idx].unique_verts.size() +
                                          spatial_groups[node_idx].shared_verts.size());

          for (const int i : spatial_groups[node_idx].unique_verts.index_range()) {
            const int vert_idx = spatial_groups[node_idx].unique_verts.start() + i;
            pbvh_node.vert_indices_.add(vert_idx);
          }

          for (const int vert_idx : spatial_groups[node_idx].shared_verts) {
            pbvh_node.vert_indices_.add(vert_idx);
          }
        }
        else {
          pbvh_node.unique_verts_num_ = 0;
          pbvh_node.corners_num_ = 0;
        }
      }
    }
  });

  pbvh.tag_positions_changed(nodes.index_range());
  pbvh.update_bounds_mesh(vert_positions);
  store_bounds_orig(pbvh);

  const AttributeAccessor attributes = mesh.attributes();
  const VArraySpan hide_vert = *attributes.lookup<bool>(".hide_vert", AttrDomain::Point);

  if (!hide_vert.is_empty()) {
    threading::parallel_for(nodes.index_range(), 8, [&](const IndexRange range) {
      for (const int i : range) {
        node_update_visibility_mesh(hide_vert, nodes[i]);
      }
    });
  }

  update_mask_mesh(mesh, nodes.index_range(), pbvh);

  return pbvh;
}

Tree Tree::from_mesh(const Mesh &mesh)
{
  PRF_scope(ProfileCategory::Core);
  if (mesh.runtime->spatial_groups) {
    return from_spatially_organized_mesh(mesh);
  }
  Tree pbvh(Type::Mesh);
  const Span<float3> vert_positions = mesh.vert_positions();
  const OffsetIndices<int> faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();
  if (faces.is_empty()) {
    return pbvh;
  }

  constexpr int leaf_limit = 2500;
  static_assert(leaf_limit < std::numeric_limits<MeshNode::LocalVertMapIndexT>::max());

  Array<float3> face_centers(faces.size());
  const Bounds<float3> bounds = threading::parallel_reduce(
      faces.index_range(),
      1024,
      negative_bounds(),
      [&](const IndexRange range, const Bounds<float3> &init) {
        Bounds<float3> current = init;
        for (const int face : range) {
          const Bounds<float3> bounds = calc_face_bounds(vert_positions,
                                                         corner_verts.slice(faces[face]));
          face_centers[face] = bounds.center();
          current = bounds::merge(current, bounds);
        }
        return current;
      },
      merge_bounds);

  const AttributeAccessor attributes = mesh.attributes();
  const VArraySpan hide_vert = *attributes.lookup<bool>(".hide_vert", AttrDomain::Point);
  const VArraySpan material_index = *attributes.lookup<int>("material_index", AttrDomain::Face);

  pbvh.prim_indices_.reinitialize(faces.size());
  array_utils::fill_index_range<int>(pbvh.prim_indices_);

  Vector<MeshNode> &nodes = std::get<Vector<MeshNode>>(pbvh.nodes_);
  nodes.resize(1);
  {
    build_nodes_recursive_mesh(
        material_index, leaf_limit, 0, -1, bounds, face_centers, 0, pbvh.prim_indices_, nodes);
  }

  build_mesh_leaf_nodes(mesh.verts_num, faces, corner_verts, nodes);

  pbvh.tag_positions_changed(nodes.index_range());

  pbvh.update_bounds_mesh(vert_positions);
  store_bounds_orig(pbvh);

  if (!hide_vert.is_empty()) {
    threading::parallel_for(nodes.index_range(), 8, [&](const IndexRange range) {
      for (const int i : range) {
        node_update_visibility_mesh(hide_vert, nodes[i]);
      }
    });
  }

  update_mask_mesh(mesh, nodes.index_range(), pbvh);

  return pbvh;
}

static void build_nodes_recursive_grids(const Span<int> material_indices,
                                        const OffsetIndices<int> coarse_faces,
                                        const int grid_budget,
                                        const int leaf_limit,
                                        const int node_index,
                                        const int parent_index,
                                        const std::optional<Bounds<float3>> &bounds_precalc,
                                        const Span<float3> face_centers,
                                        const int depth,
                                        MutableSpan<int> faces,
                                        Vector<GridsNode> &nodes)
{
  PRF_scope(ProfileCategory::Core);
  BLI_assert(parent_index >= -1);

  GridsNode &node = nodes[node_index];
  node.parent_ = parent_index;

  /* Decide whether this is a leaf or not */
  /* C5b: an optional whole-face grid budget, in addition to the existing
   * face-count threshold. Never split a coarse face or change grid order
   * inside it. Depth and singleton exceptions remain explicit. */
  bool within_grid_budget = true;
  if (grid_budget > 0 && faces.size() > 1 && faces.size() <= leaf_limit) {
    int64_t grids = 0;
    for (const int face : faces) {
      grids += coarse_faces[face].size();
      if (grids > grid_budget) {
        within_grid_budget = false;
        break;
      }
    }
  }
  const bool below_leaf_limit = (faces.size() <= leaf_limit && within_grid_budget) ||
                                depth >= STACK_FIXED_DEPTH - 1;
  if (below_leaf_limit) {
    if (!leaf_needs_material_split(faces, material_indices)) {
      node.flag_ |= Node::Leaf;
      node.prim_indices_ = faces;
      return;
    }
  }

  /* Add two child nodes */
  nodes[node_index].children_offset_ = nodes.size();
  nodes.resize(nodes.size() + 2);

  int split;
  if (!below_leaf_limit) {
    Bounds<float3> bounds;
    if (bounds_precalc) {
      bounds = *bounds_precalc;
    }
    else {
      bounds = threading::parallel_reduce(
          faces.index_range(),
          1024,
          negative_bounds(),
          [&](const IndexRange range, Bounds<float3> value) {
            for (const int face : faces.slice(range)) {
              math::min_max(face_centers[face], value.min, value.max);
            }
            return value;
          },
          merge_bounds);
    }
    const int axis = math::dominant_axis(bounds.max - bounds.min);

    /* Partition primitives along that axis */
    split = partition_along_axis(
        face_centers, faces, axis, math::midpoint(bounds.min[axis], bounds.max[axis]));
    if (grid_budget > 0) {
      /* Coincident centers can yield an empty partition; guarantee progress
       * for the candidate without changing the existing default partition. */
      split = group_probe_v01::nonempty_split(int(faces.size()), split);
    }
  }
  else {
    /* Partition primitives by material */
    split = partition_material_indices(material_indices, faces);
  }

  /* Build children */
  build_nodes_recursive_grids(material_indices,
                              coarse_faces,
                              grid_budget,
                              leaf_limit,
                              nodes[node_index].children_offset_,
                              node_index,
                              std::nullopt,
                              face_centers,
                              depth + 1,
                              faces.take_front(split),
                              nodes);
  build_nodes_recursive_grids(material_indices,
                              coarse_faces,
                              grid_budget,
                              leaf_limit,
                              nodes[node_index].children_offset_ + 1,
                              node_index,
                              std::nullopt,
                              face_centers,
                              depth + 1,
                              faces.drop_front(split),
                              nodes);
}

static Bounds<float3> calc_face_grid_bounds(const OffsetIndices<int> faces,
                                            const Span<float3> positions,
                                            const CCGKey &key,
                                            const int face)
{
  Bounds<float3> bounds = negative_bounds();
  for (const float3 &position : positions.slice(ccg::face_range(faces, key, face))) {
    math::min_max(position, bounds.min, bounds.max);
  }
  return bounds;
}

Tree Tree::from_grids(const Mesh &base_mesh, const SubdivCCG &subdiv_ccg)
{
  PRF_scope(ProfileCategory::Core);
  blender::bke::sculpt_cold_v01::Scope memory_trace("pbvh.from_grids", &base_mesh);
  Tree pbvh(Type::Grids);
  const OffsetIndices faces = base_mesh.faces();
  if (faces.is_empty()) {
    return pbvh;
  }

  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
  const Span<float3> positions = subdiv_ccg.positions;
  if (positions.is_empty()) {
    return pbvh;
  }

  /* We use a lower value here compared to regular mesh sculpting because the number of elements is
   * on average 4x as many due to the prim_indices_ being associated with face corners, not faces.
   */
  /* MULTIRES_PBVH_GROUP_PROBE_V01: opt-in partition-size diagnostic.
   * Default/invalid factor keeps the exact previous partition threshold. */
  const char *group_factor_env = std::getenv("BLENDER_MULTIRES_PBVH_GROUP_FACTOR");
  const int requested_group_factor = group_probe_v01::factor(group_factor_env);
  int group_factor = requested_group_factor;
  const char *budget_env = std::getenv("BLENDER_MULTIRES_PBVH_GRID_BUDGET_STABLE01");
  const bool budget_requested = budget_env && budget_env[0] == '1' && budget_env[1] == '\0';
  int grid_budget = budget_requested ? group_probe_v01::grid_budget(key.grid_size) : 0;
  /* The native draw layout becomes flat when ANY face in a node is sharp.
   * Keep the original partition for mixed smooth/flat meshes, so regrouping
   * cannot change which smooth grids inherit that layout. */
  if (group_factor != 1 || grid_budget > 0) {
    const VArraySpan sharp_faces = *base_mesh.attributes().lookup<bool>(
        "sharp_face", AttrDomain::Face);
    bool has_flat = false, has_smooth = false;
    for (const bool sharp : sharp_faces) {
      has_flat |= sharp;
      has_smooth |= !sharp;
      if (has_flat && has_smooth) break;
    }
    if (has_flat && has_smooth) {
      group_factor = 1;
      grid_budget = 0;
    }
  }
  const int leaf_limit = group_probe_v01::leaf_faces(
      key.grid_area, group_factor == 1 ? nullptr : group_factor_env);

  /* S300-P1 operational experiment: reuse the already computed finite face bounds.
   * Explicit zero or invalid override preserves the legacy full scan. */
  const char *reuse_env = std::getenv("BLENDER_MULTIRES_PBVH_REUSE_FACE_BOUNDS_S300");
  const bool reuse_requested = !reuse_env || (reuse_env[0] == '1' && reuse_env[1] == '\0');
  constexpr int64_t metadata_budget = 16 * 1024 * 1024;
  const bool cache_faces = reuse_requested &&
      faces.size() <= metadata_budget / int64_t(sizeof(Bounds<float3>) + sizeof(uint8_t));
  Array<Bounds<float3>> face_bounds(cache_faces ? faces.size() : 0);
  Array<uint8_t> face_valid(cache_faces ? faces.size() : 0);
  Array<float3> face_centers(faces.size());
  const Bounds<float3> bounds = threading::parallel_reduce(
      faces.index_range(),
      leaf_limit,
      negative_bounds(),
      [&](const IndexRange range, const Bounds<float3> &init) {
        Bounds<float3> current = init;
        for (const int face : range) {
          Bounds<float3> bounds;
          if (cache_faces) {
            const Span<float3> points = positions.slice(ccg::face_range(faces, key, face));
            bool finite = !points.is_empty();
            bounds = negative_bounds();
            for (const float3 &position : points) {
              finite &= std::isfinite(position.x) && std::isfinite(position.y) &&
                        std::isfinite(position.z);
              math::min_max(position, bounds.min, bounds.max);
            }
            face_bounds[face] = bounds;
            face_valid[face] = uint8_t(finite);
          }
          else {
            bounds = calc_face_grid_bounds(faces, positions, key, face);
          }
          face_centers[face] = bounds.center();
          current = bounds::merge(current, bounds);
        }
        return current;
      },
      merge_bounds);

  const AttributeAccessor attributes = base_mesh.attributes();
  const VArraySpan material_index = *attributes.lookup<int>("material_index", AttrDomain::Face);

  Array<int> face_indices(faces.size());
  array_utils::fill_index_range<int>(face_indices);

  Vector<GridsNode> &nodes = std::get<Vector<GridsNode>>(pbvh.nodes_);
  nodes.resize(1);
  {
    build_nodes_recursive_grids(
        material_index, faces, grid_budget, leaf_limit, 0, -1, bounds, face_centers, 0, face_indices, nodes);
  }

  const bool reuse_face_bounds = cache_faces &&
      std::all_of(face_valid.begin(), face_valid.end(), [](uint8_t v) { return v != 0; });
  memory_trace.mark("partition_faces");
  if (reuse_face_bounds) {
    /* Before converting the primitive ranges, each leaf owns whole base faces.
     * Internal nodes have empty primitive ranges, as in the grid scan. */
    threading::parallel_for(nodes.index_range(), 16, [&](const IndexRange range) {
      for (const int i : range) {
        Bounds<float3> node_bounds = negative_bounds();
        for (const int face : nodes[i].prim_indices_) {
          /* Native min_max chooses the incoming operand on equal extrema,
           * including signed zero. Preserve that order across whole faces. */
          node_bounds.min = math::min(face_bounds[face].min, node_bounds.min);
          node_bounds.max = math::max(face_bounds[face].max, node_bounds.max);
        }
        nodes[i].bounds_ = node_bounds;
      }
    });
  }
  /* Convert face indices into grid indices. */
  pbvh.prim_indices_.reinitialize(faces.total_size());
  {
    int offset = 0;
    for (const int i : nodes.index_range()) {
      for (const int face : nodes[i].prim_indices_) {
        for (const int corner : faces[face]) {
          pbvh.prim_indices_[offset] = corner;
          offset++;
        }
      }
    }
  }

  /* Change the nodes to reference the BVH prim_indices array instead of the local face indices. */
  Array<int> node_grids_num(nodes.size() + 1);
  threading::parallel_for(nodes.index_range(), 16, [&](const IndexRange range) {
    for (const int i : range) {
      node_grids_num[i] = offset_indices::sum_group_sizes(faces, nodes[i].prim_indices_);
    }
  });
  const OffsetIndices<int> node_grid_offsets = offset_indices::accumulate_counts_to_offsets(
      node_grids_num);

  threading::parallel_for(nodes.index_range(), 512, [&](const IndexRange range) {
    for (const int i : range) {
      nodes[i].prim_indices_ = pbvh.prim_indices_.as_span().slice(node_grid_offsets[i]);
    }
  });

  pbvh.tag_positions_changed(nodes.index_range());

  const char *verify_env = std::getenv("BLENDER_MULTIRES_PBVH_REUSE_FACE_BOUNDS_VERIFY_S300");
  const bool verify_requested = verify_env && verify_env[0] == '1' && verify_env[1] == '\0';
  const bool verify = reuse_face_bounds && verify_requested;
  if (verify) {
    /* Independent native leaf scan; retain its result regardless of parity.
     * Same ordered face-to-grid conversion and original parent flush. */
    int64_t mismatches = 0;
    for (const int i : nodes.index_range()) {
      const Bounds<float3> candidate = nodes[i].bounds_;
      update_node_bounds_grids(key.grid_area, positions, nodes[i]);
      const Bounds<float3> &reference = nodes[i].bounds_;
      bool equal = true;
      for (int axis = 0; axis < 3; ++axis) {
        const float a = candidate.min[axis], b = reference.min[axis];
        const float c = candidate.max[axis], d = reference.max[axis];
        equal &= std::memcmp(&a, &b, sizeof(float)) == 0 &&
                 std::memcmp(&c, &d, sizeof(float)) == 0;
      }
      mismatches += !equal;
    }
    std::printf("[S300_P1_BOUNDS_VERIFY] result=%s nodes=%lld mismatch_nodes=%lld authority=0\n",
                mismatches ? "MISMATCH" : "EXACT",
                static_cast<long long>(nodes.size()),
                static_cast<long long>(mismatches));
    pbvh.flush_bounds_to_parents();
  }
  else if (reuse_face_bounds) {
    pbvh.flush_bounds_to_parents();
  }
  else {
    pbvh.update_bounds_grids(positions, key.grid_area);
  }
  /* The unset default must not print diagnostics during normal Sculpt use. */
  if (reuse_requested && (reuse_env || verify_requested)) {
    std::printf("[S300_P1_BOUNDS] route=%s faces=%lld metadata_bytes=%lld authority=0\n",
                reuse_face_bounds ? (verify ? "VERIFY" : "REUSE") :
                                   (cache_faces ? "FALLBACK_LAYOUT" : "FALLBACK_BUDGET"),
                static_cast<long long>(faces.size()),
                static_cast<long long>(cache_faces ? faces.size() *
                    int64_t(sizeof(Bounds<float3>) + sizeof(uint8_t)) : 0));
  }
  store_bounds_orig(pbvh);
  memory_trace.mark("grid_indices_and_bounds");

  /* Build only for explicit A/B until native partition-lifetime validation.
   * Reject duplicate, missing and out-of-range grid ownership. */
  const char *index_env = std::getenv("BLENDER_SHAPEKEY_PBVH_INDEX");
  if (index_env && index_env[0] == '1') {
    /* Optional inverse metadata must not abandon an otherwise constructed
     * tree on a recoverable allocation exception. Ordinary scans remain
     * the authority and need no inverse. */
    try {
      Array<int> inverse(subdiv_ccg.grids_num, -1);
      bool valid = true;
      int seen = 0;
      for (int node : nodes.index_range()) {
        for (int grid : nodes[node].grids()) {
          if (grid < 0 || grid >= inverse.size() || inverse[grid] != -1) {
            valid = false;
            continue;
          }
          inverse[grid] = node;
          ++seen;
        }
      }
      if (valid && seen == inverse.size()) {
        pbvh.grid_to_node_ = std::move(inverse);
      }
    }
    catch (const std::bad_alloc &) {
      std::printf("[PERF06_PBVH_INDEX] result=REFUSED reason=allocation authority=0\n");
    }
  }

  const BitGroupVector<> &grid_hidden = subdiv_ccg.grid_hidden;
  if (!grid_hidden.is_empty()) {
    threading::parallel_for(nodes.index_range(), 8, [&](const IndexRange range) {
      for (const int i : range) {
        node_update_visibility_grids(grid_hidden, nodes[i]);
      }
    });
  }

  update_mask_grids(subdiv_ccg, nodes.index_range(), pbvh);
  memory_trace.mark("visibility_and_masks");

  if (std::getenv("BLENDER_LAYER_RESP_TRACE")) {
    int leaves = 0;
    for (const GridsNode &node : nodes) {
      leaves += !node.grids().is_empty();
    }
    std::printf("[MULTIRES_PBVH_GROUP_V01] factor=%d requested_factor=%d leaf_faces=%d leaves=%d nodes=%d grids=%d area=%d samples=%lld\n",
                group_factor, requested_group_factor, leaf_limit, leaves, int(nodes.size()),
                subdiv_ccg.grids_num, key.grid_area, (long long)positions.size());
    if (budget_requested) {
      int64_t max_grids = 0;
      int oversized = 0;
      for (const GridsNode &node : nodes) {
        max_grids = std::max(max_grids, int64_t(node.grids().size()));
        oversized += grid_budget > 0 && node.grids().size() > grid_budget;
      }
      std::printf("[STABLE01_C5B_PARTITION] requested=1 applied=%d grid_budget=%d "
                  "max_grids=%lld oversized_leaves=%d authority=0\n",
                  int(grid_budget > 0), grid_budget, static_cast<long long>(max_grids), oversized);
    }
    std::fflush(stdout);
  }

  /* Building the PBVH needs to tag every node so bounds, normals and draw data are initialized.
   * Those tags are not sculpt edits and must not seed the persistent V3 change journal.
   * Otherwise the first Multires flush incorrectly reports the entire PBVH as position-dirty. */
  pbvh.clear_changes();

  return pbvh;
}

Tree::Tree(const Type type) : type_(type)
{
  switch (type) {
    case bke::pbvh::Type::Mesh:
      nodes_ = Vector<MeshNode>();
      break;
    case bke::pbvh::Type::Grids:
      nodes_ = Vector<GridsNode>();
      break;
    case bke::pbvh::Type::BMesh:
      nodes_ = Vector<BMeshNode>();
      break;
  }
}

int Tree::nodes_num() const
{
  return std::visit([](const auto &nodes) { return nodes.size(); }, this->nodes_);
}

template<> Span<MeshNode> Tree::nodes() const
{
  return std::get<Vector<MeshNode>>(this->nodes_);
}
template<> Span<GridsNode> Tree::nodes() const
{
  return std::get<Vector<GridsNode>>(this->nodes_);
}
template<> Span<BMeshNode> Tree::nodes() const
{
  return std::get<Vector<BMeshNode>>(this->nodes_);
}
template<> MutableSpan<MeshNode> Tree::nodes()
{
  return std::get<Vector<MeshNode>>(this->nodes_);
}
template<> MutableSpan<GridsNode> Tree::nodes()
{
  return std::get<Vector<GridsNode>>(this->nodes_);
}
template<> MutableSpan<BMeshNode> Tree::nodes()
{
  return std::get<Vector<BMeshNode>>(this->nodes_);
}

Tree::~Tree()
{
  pixels_free(this);
}

/* V4.4b2 sparse PBVH journal.
 *
 * Recording is proportional to the nodes actually tagged. Duplicate node IDs are allowed while
 * recording because that keeps the hot tag path cheap; changed_nodes() sorts and deduplicates only
 * when the journal is consumed. */
static void journal_nodes(Vector<int> &journal, const IndexMask &node_mask)
{
  journal.reserve(journal.size() + node_mask.size());
  node_mask.foreach_index([&](const int i) { journal.append(i); });
}

static IndexMask journal_mask(const Span<int> journal, IndexMaskMemory &memory)
{
  if (journal.is_empty()) {
    return {};
  }

  Vector<int> indices;
  indices.reserve(journal.size());
  indices.extend(journal);
  std::sort(indices.begin(), indices.end());

  const auto unique_end = std::unique(indices.begin(), indices.end());
  const int64_t unique_num = unique_end - indices.begin();
  return IndexMask::from_indices(indices.as_span().take_front(unique_num), memory);
}

void Tree::tag_positions_changed(const IndexMask &node_mask)
{
  /* Sculpt Mesh V2 sparse operational dirty sets.
   * Keep tagging proportional to the PBVH nodes actually touched by the stroke.
   * Duplicates are intentionally cheap here and are removed by journal_mask()
   * only when bounds/normals are consumed. */
  journal_nodes(bounds_dirty_, node_mask);
  journal_nodes(normals_dirty_, node_mask);
  journal_nodes(change_positions_, node_mask);
  if (!node_mask.is_empty()) {
    channel_revisions_.notify(multires_changes::bit(multires_changes::Channel::Positions));
  }
  if (this->draw_data) {
    this->draw_data->tag_positions_changed(node_mask);
  }
}

IndexMask Tree::pending_normal_nodes_perf06(IndexMaskMemory &memory) const
{
  return journal_mask(normals_dirty_, memory);
}

IndexMask Tree::pending_bounds_nodes_perf06(IndexMaskMemory &memory) const
{
  return journal_mask(bounds_dirty_, memory);
}

IndexMask Tree::changed_nodes(const ChangeType type, IndexMaskMemory &memory) const
{
  switch (type) {
    case ChangeType::Positions:
      return journal_mask(change_positions_, memory);
    case ChangeType::Masks:
      return journal_mask(change_masks_, memory);
    case ChangeType::Visibility:
      return journal_mask(change_visibility_, memory);
    case ChangeType::FaceSets:
      return journal_mask(change_face_sets_, memory);
    case ChangeType::Topology:
      return journal_mask(change_topology_, memory);
  }
  BLI_assert_unreachable();
  return {};
}

IndexMask Tree::changed_color_nodes(IndexMaskMemory &memory) const
{
  return IndexMask::from_bits(change_color_bits_, memory);
}

void Tree::clear_changes()
{
  /* Vector::clear() keeps capacity, so repeated sculpt flushes do not scan PBVH-sized bitsets. */
  change_positions_.clear();
  change_masks_.clear();
  change_visibility_.clear();
  change_face_sets_.clear();
  change_topology_.clear();
  change_color_bits_.fill(false);
  /* Revision counters are never reset by consumption. */
}

void Tree::tag_visibility_changed(const IndexMask &node_mask)
{
  visibility_dirty_.resize(std::max(visibility_dirty_.size(), node_mask.min_array_size()), false);
  node_mask.set_bits(visibility_dirty_);
  journal_nodes(change_visibility_, node_mask);
  if (!node_mask.is_empty()) {
    channel_revisions_.notify(multires_changes::bit(multires_changes::Channel::Visibility));
  }
  if (this->draw_data) {
    this->draw_data->tag_visibility_changed(node_mask);
  }
}

void Tree::tag_topology_changed(const IndexMask &node_mask)
{
  journal_nodes(change_topology_, node_mask);
  if (!node_mask.is_empty()) {
    partition_generation_ = multires_journal::allocate_lifetime_generation(
        multires_journal::next_lifetime_generation);
    /* PERF06-F12-C: the inverse belongs to the previous partition.
     * Retire it on a topology notification before any subsequent consumer
     * can mistake its still-in-range indices for current ownership.
     * Shape Key retains its existing full-scan fallback. */
    grid_to_node_ = {};
    channel_revisions_.notify(multires_changes::bit(multires_changes::Channel::Topology));
  }
  if (this->draw_data) {
    this->draw_data->tag_topology_changed(node_mask);
  }
}

void Tree::tag_face_sets_changed(const IndexMask &node_mask)
{
  journal_nodes(change_face_sets_, node_mask);
  if (!node_mask.is_empty()) {
    channel_revisions_.notify(multires_changes::bit(multires_changes::Channel::FaceSets));
  }
  if (this->draw_data) {
    this->draw_data->tag_face_sets_changed(node_mask);
  }
}

void Tree::tag_masks_changed(const IndexMask &node_mask)
{
  journal_nodes(change_masks_, node_mask);
  if (!node_mask.is_empty()) {
    channel_revisions_.notify(multires_changes::bit(multires_changes::Channel::Masks));
  }
  if (this->draw_data) {
    this->draw_data->tag_masks_changed(node_mask);
  }
}

void Tree::tag_attribute_changed(const IndexMask &node_mask, const StringRef attribute_name)
{
  if (this->draw_data) {
    this->draw_data->tag_attribute_changed(node_mask, attribute_name);
  }
}

void Tree::tag_colors_changed(const IndexMask &node_mask, const StringRef attribute_name)
{
  if (!node_mask.is_empty()) {
    change_color_bits_.resize(std::max(change_color_bits_.size(), node_mask.min_array_size()),
                             false);
    node_mask.set_bits(change_color_bits_);
    channel_revisions_.notify(multires_changes::bit(multires_changes::Channel::Colors));
  }
  tag_attribute_changed(node_mask, attribute_name);
}

static bool tree_is_empty(const Tree &pbvh)
{
  return std::visit([](const auto &nodes) { return nodes.is_empty(); }, pbvh.nodes_);
}

static Node &first_node(Tree &pbvh)
{
  BLI_assert(!tree_is_empty(pbvh));
  return std::visit([](auto &nodes) -> Node & { return nodes.first(); }, pbvh.nodes_);
}

struct StackItem {
  Node *node;
  bool revisiting;
};

struct PBVHIter {
  Tree *pbvh;
  FunctionRef<bool(Node &)> scb;

  Stack<StackItem, 100> stack;
};

static void pbvh_iter_begin(PBVHIter *iter, Tree &pbvh, FunctionRef<bool(Node &)> scb)
{
  iter->pbvh = &pbvh;
  iter->scb = scb;
  iter->stack.push({&first_node(pbvh), false});
}

static Node *pbvh_iter_next(PBVHIter *iter, Node::Flags leaf_flag)
{
  /* purpose here is to traverse tree, visiting child nodes before their
   * parents, this order is necessary for example computing bounding boxes */

  while (!iter->stack.is_empty()) {
    StackItem item = iter->stack.pop();
    Node *node = item.node;
    bool revisiting = item.revisiting;

    /* on a mesh with no faces this can happen
     * can remove this check if we know meshes have at least 1 face */
    if (node == nullptr) {
      return nullptr;
    }

    /* revisiting node already checked */
    if (revisiting) {
      return node;
    }

    if (iter->scb && !iter->scb(*node)) {
      continue; /* don't traverse, outside of search zone */
    }

    if (node->flag_ & leaf_flag) {
      /* immediately hit leaf node */
      return node;
    }

    /* come back later when children are done */
    iter->stack.push({node, true});

    /* push two child nodes on the stack */
    std::visit(
        [&](auto &nodes) {
          iter->stack.push({&nodes[node->children_offset_ + 1], false});
          iter->stack.push({&nodes[node->children_offset_], false});
        },
        iter->pbvh->nodes_);
  }

  return nullptr;
}

static Node *pbvh_iter_next_occluded(PBVHIter *iter)
{
  while (!iter->stack.is_empty()) {
    StackItem item = iter->stack.pop();
    Node *node = item.node;

    /* on a mesh with no faces this can happen
     * can remove this check if we know meshes have at least 1 face */
    if (node == nullptr) {
      return nullptr;
    }

    if (iter->scb && !iter->scb(*node)) {
      continue; /* don't traverse, outside of search zone */
    }

    if (node->flag_ & Node::Leaf) {
      /* immediately hit leaf node */
      return node;
    }

    std::visit(
        [&](auto &nodes) {
          iter->stack.push({&nodes[node->children_offset_ + 1], false});
          iter->stack.push({&nodes[node->children_offset_], false});
        },
        iter->pbvh->nodes_);
  }

  return nullptr;
}

struct NodeTree {
  Node *data;

  NodeTree *left;
  NodeTree *right;
};

static void node_tree_insert(NodeTree *tree, NodeTree *new_node)
{
  if (new_node->data->tmin_ < tree->data->tmin_) {
    if (tree->left) {
      node_tree_insert(tree->left, new_node);
    }
    else {
      tree->left = new_node;
    }
  }
  else {
    if (tree->right) {
      node_tree_insert(tree->right, new_node);
    }
    else {
      tree->right = new_node;
    }
  }
}

static void traverse_tree(NodeTree *tree,
                          const FunctionRef<void(Node &node, float *tmin)> hit_fn,
                          float *tmin)
{
  if (tree->left) {
    traverse_tree(tree->left, hit_fn, tmin);
  }

  hit_fn(*tree->data, tmin);

  if (tree->right) {
    traverse_tree(tree->right, hit_fn, tmin);
  }
}

static void free_tree(NodeTree *tree)
{
  if (tree->left) {
    free_tree(tree->left);
    tree->left = nullptr;
  }

  if (tree->right) {
    free_tree(tree->right);
    tree->right = nullptr;
  }

  ::free(tree);
}

}  // namespace bke::pbvh

float BKE_pbvh_node_get_tmin(const bke::pbvh::Node *node)
{
  return node->tmin_;
}

namespace bke::pbvh {

static void search_callback_occluded(Tree &pbvh,
                                     const FunctionRef<bool(Node &)> scb,
                                     const FunctionRef<void(Node &node, float *tmin)> hit_fn)
{
  if (tree_is_empty(pbvh)) {
    return;
  }
  PBVHIter iter;
  Node *node;
  NodeTree *tree = nullptr;

  pbvh_iter_begin(&iter, pbvh, scb);

  while ((node = pbvh_iter_next_occluded(&iter))) {
    if (node->flag_ & Node::Leaf) {
      NodeTree *new_node = static_cast<NodeTree *>(malloc(sizeof(NodeTree)));

      new_node->data = node;

      new_node->left = nullptr;
      new_node->right = nullptr;

      if (tree) {
        node_tree_insert(tree, new_node);
      }
      else {
        tree = new_node;
      }
    }
  }

  if (tree) {
    float tmin = FLT_MAX;
    traverse_tree(tree, hit_fn, &tmin);
    free_tree(tree);
  }
}

/**
 * Logic used to test whether to use the evaluated mesh for positions.
 * \todo A deeper test of equality of topology array pointers would be better. This is kept for now
 * to avoid changing logic during a refactor.
 */
static bool mesh_topology_count_matches(const Mesh &a, const Mesh &b)
{
  return a.faces_num == b.faces_num && a.corners_num == b.corners_num &&
         a.verts_num == b.verts_num;
}

enum class PositionSource : int8_t {
  Eval,
  EvalDeform,
  Orig,
  RuntimeDeform,
};

struct PositionSourceResult {
  PositionSource cache_source;
  const Mesh *mesh_eval;
};

static PositionSourceResult cache_source_get(const Object &object_orig, const Object &object_eval)
{
  const SculptSession &ss = *object_orig.runtime->sculpt_session;
  const Mesh &mesh_orig = *id_cast<const Mesh *>(object_orig.data);
  BLI_assert(bke::object::pbvh_get(object_orig)->type() == Type::Mesh);
  if (object_orig.mode & (OB_MODE_VERTEX_PAINT | OB_MODE_WEIGHT_PAINT)) {
    if (const Mesh *mesh_eval = BKE_object_get_evaluated_mesh_no_subsurf(&object_eval)) {
      if (mesh_topology_count_matches(*mesh_eval, mesh_orig)) {
        return {PositionSource::Eval, mesh_eval};
      }
    }
    if (!ss.deform_cos.is_empty()) {
      BLI_assert(ss.deform_cos.size() == mesh_orig.verts_num);
      return {PositionSource::RuntimeDeform, nullptr};
    }
    if (const Mesh *mesh_eval = BKE_object_get_mesh_deform_eval(&object_eval)) {
      return {PositionSource::EvalDeform, mesh_eval};
    }
  }

  if (!ss.deform_cos.is_empty()) {
    BLI_assert(ss.deform_cos.size() == mesh_orig.verts_num);
    return {PositionSource::RuntimeDeform, nullptr};
  }

  return {PositionSource::Orig, nullptr};
}

static const SharedCache<Vector<float3>> &vert_normals_cache_eval(const Object &object_orig,
                                                                  const Object &object_eval)
{
  const SculptSession &ss = *object_orig.runtime->sculpt_session;
  const Mesh &mesh_orig = *id_cast<const Mesh *>(object_orig.data);
  BLI_assert(bke::object::pbvh_get(object_orig)->type() == Type::Mesh);

  const PositionSourceResult result = cache_source_get(object_orig, object_eval);
  switch (result.cache_source) {
    case PositionSource::EvalDeform:
      return result.mesh_eval->runtime->vert_normals_true_cache;
    case PositionSource::Eval:
      return result.mesh_eval->runtime->vert_normals_true_cache;
    case PositionSource::RuntimeDeform:
      return ss.vert_normals_deform;
    case PositionSource::Orig:
      return mesh_orig.runtime->vert_normals_true_cache;
  }
  BLI_assert_unreachable();
  return mesh_orig.runtime->vert_normals_true_cache;
}
static SharedCache<Vector<float3>> &vert_normals_cache_eval_for_write(Object &object_orig,
                                                                      Object &object_eval)
{
  return const_cast<SharedCache<Vector<float3>> &>(
      vert_normals_cache_eval(object_orig, object_eval));
}

static const SharedCache<Vector<float3>> &face_normals_cache_eval(const Object &object_orig,
                                                                  const Object &object_eval)
{
  const SculptSession &ss = *object_orig.runtime->sculpt_session;
  const Mesh &mesh_orig = *id_cast<const Mesh *>(object_orig.data);
  BLI_assert(bke::object::pbvh_get(object_orig)->type() == Type::Mesh);
  const PositionSourceResult result = cache_source_get(object_orig, object_eval);
  switch (result.cache_source) {
    case PositionSource::EvalDeform:
      return result.mesh_eval->runtime->face_normals_true_cache;
    case PositionSource::Eval:
      return result.mesh_eval->runtime->face_normals_true_cache;
    case PositionSource::RuntimeDeform:
      return ss.face_normals_deform;
    case PositionSource::Orig:
      return mesh_orig.runtime->face_normals_true_cache;
  }
  BLI_assert_unreachable();
  return mesh_orig.runtime->face_normals_true_cache;
}
static SharedCache<Vector<float3>> &face_normals_cache_eval_for_write(Object &object_orig,
                                                                      Object &object_eval)
{
  return const_cast<SharedCache<Vector<float3>> &>(
      face_normals_cache_eval(object_orig, object_eval));
}

static Span<float3> vert_positions_eval(const Object &object_orig, const Object &object_eval)
{
  const SculptSession &ss = *object_orig.runtime->sculpt_session;
  const Mesh &mesh_orig = *id_cast<const Mesh *>(object_orig.data);
  BLI_assert(bke::object::pbvh_get(object_orig)->type() == Type::Mesh);
  const PositionSourceResult result = cache_source_get(object_orig, object_eval);
  switch (result.cache_source) {
    case PositionSource::EvalDeform:
      return result.mesh_eval->vert_positions();
    case PositionSource::Eval:
      return result.mesh_eval->vert_positions();
    case PositionSource::RuntimeDeform:
      return ss.deform_cos;
    case PositionSource::Orig:
      return mesh_orig.vert_positions();
  }
  BLI_assert_unreachable();
  return mesh_orig.vert_positions();
}

static MutableSpan<float3> vert_positions_eval_for_write(Object &object_orig, Object &object_eval)
{
  SculptSession &ss = *object_orig.runtime->sculpt_session;
  Mesh &mesh_orig = *id_cast<Mesh *>(object_orig.data);
  BLI_assert(bke::object::pbvh_get(object_orig)->type() == Type::Mesh);
  const PositionSourceResult result = cache_source_get(object_orig, object_eval);
  switch (result.cache_source) {
    case PositionSource::EvalDeform:
      return const_cast<Mesh *>(result.mesh_eval)->vert_positions_for_write();
    case PositionSource::Eval:
      return const_cast<Mesh *>(result.mesh_eval)->vert_positions_for_write();
    case PositionSource::RuntimeDeform:
      return ss.deform_cos;
    case PositionSource::Orig:
      return mesh_orig.vert_positions_for_write();
  }
  BLI_assert_unreachable();
  return mesh_orig.vert_positions_for_write();
}

Span<float3> vert_positions_eval(const Depsgraph &depsgraph, const Object &object_orig)
{
  const Object &object_eval = *DEG_get_evaluated(&depsgraph, &const_cast<Object &>(object_orig));
  return vert_positions_eval(object_orig, object_eval);
}

Span<float3> vert_positions_eval_from_eval(const Object &object_eval)
{
  BLI_assert(!DEG_is_original(&object_eval));
  const Object &object_orig = *DEG_get_original(&object_eval);
  return vert_positions_eval(object_orig, object_eval);
}

MutableSpan<float3> vert_positions_eval_for_write(const Depsgraph &depsgraph, Object &object_orig)
{
  Object &object_eval = *DEG_get_evaluated(&depsgraph, &object_orig);
  return vert_positions_eval_for_write(object_orig, object_eval);
}

Span<float3> vert_normals_eval(const Depsgraph &depsgraph, const Object &object_orig)
{
  const Object &object_eval = *DEG_get_evaluated(&depsgraph, &object_orig);
  return vert_normals_cache_eval(object_orig, object_eval).data();
}

Span<float3> vert_normals_eval_from_eval(const Object &object_eval)
{
  BLI_assert(!DEG_is_original(&object_eval));
  const Object &object_orig = *DEG_get_original(&object_eval);
  return vert_normals_cache_eval(object_orig, object_eval).data();
}

Span<float3> face_normals_eval_from_eval(const Object &object_eval)
{
  BLI_assert(!DEG_is_original(&object_eval));
  const Object &object_orig = *DEG_get_original(&object_eval);
  return face_normals_cache_eval(object_orig, object_eval).data();
}

static void normals_calc_faces(const Span<float3> positions,
                               const OffsetIndices<int> faces,
                               const Span<int> corner_verts,
                               const Span<int> face_indices,
                               MutableSpan<float3> face_normals)
{
  for (const int i : face_indices) {
    face_normals[i] = mesh::face_normal_calc(positions, corner_verts.slice(faces[i]));
  }
}

static void calc_boundary_face_normals(const Span<float3> positions,
                                       const OffsetIndices<int> faces,
                                       const Span<int> corner_verts,
                                       const Span<int> face_indices,
                                       MutableSpan<float3> face_normals)
{
  threading::parallel_for(face_indices.index_range(), 512, [&](const IndexRange range) {
    normals_calc_faces(positions, faces, corner_verts, face_indices.slice(range), face_normals);
  });
}

static void calc_node_face_normals(const Span<float3> positions,
                                   const OffsetIndices<int> faces,
                                   const Span<int> corner_verts,
                                   const Span<MeshNode> nodes,
                                   const IndexMask &nodes_to_update,
                                   MutableSpan<float3> face_normals)
{
  nodes_to_update.foreach_index(
      [&](const int i) {
        normals_calc_faces(positions, faces, corner_verts, nodes[i].faces(), face_normals);
      },
      exec_mode::grain_size(1));
}

static void normals_calc_verts_simple(const GroupedSpan<int> vert_to_face_map,
                                      const Span<float3> face_normals,
                                      const Span<int> verts,
                                      MutableSpan<float3> vert_normals)
{
  for (const int vert : verts) {
    float3 normal(0.0f);
    for (const int face : vert_to_face_map[vert]) {
      normal += face_normals[face];
    }
    float length;
    vert_normals[vert] = math::normalize_and_get_length(normal, length);
    if (length == 0.0f) {
      vert_normals[vert] = float3(0, 0, 1);
    }
  }
}

static void calc_boundary_vert_normals(const GroupedSpan<int> vert_to_face_map,
                                       const Span<float3> face_normals,
                                       const Span<int> verts,
                                       MutableSpan<float3> vert_normals)
{
  threading::parallel_for(verts.index_range(), 1024, [&](const IndexRange range) {
    normals_calc_verts_simple(vert_to_face_map, face_normals, verts.slice(range), vert_normals);
  });
}

static void calc_node_vert_normals(const GroupedSpan<int> vert_to_face_map,
                                   const Span<float3> face_normals,
                                   const Span<MeshNode> nodes,
                                   const IndexMask &nodes_to_update,
                                   MutableSpan<float3> vert_normals)
{
  nodes_to_update.foreach_index(
      [&](const int i) {
        normals_calc_verts_simple(vert_to_face_map, face_normals, nodes[i].verts(), vert_normals);
      },
      exec_mode::grain_size(1));
}

/* Sculpt Mesh V3 Deep Probe: opt-in diagnostics, never required for local updates. */
static bool sculpt_mesh_v3deep_enabled()
{
  static const bool enabled = []() {
    const char *value = std::getenv("BLENDER_SCULPT_V3_DEEP_PROBE");
    return value && value[0] == '1' && value[1] == '\0';
  }();
  return enabled;
}

static void update_normals_mesh(Object &object_orig,
                                Object &object_eval,
                                const Span<MeshNode> nodes,
                                const IndexMask &nodes_to_update,
                                DrawCache *draw_cache,
                                const uint64_t partition_generation)
{
  /* Position changes are tracked on a per-node level, so all the vertex and face normals for every
   * affected node are recalculated. However, the additional complexity comes from the fact that
   * changing vertex normals also changes surrounding face normals. Those changed face normals then
   * change the normals of all connected vertices, which can be in other nodes. So the set of
   * vertices that need recalculated normals can propagate into unchanged/untagged Tree nodes.
   *
   * Currently we have no good way of finding neighboring Tree nodes, so we use the vertex to
   * face topology map to find the neighboring vertices that need normal recalculation.
   *
   * Those boundary face and vertex indices are deduplicated with #VectorSet in order to avoid
   * duplicate work recalculation for the same vertex, and to make parallel storage for vertices
   * during recalculation thread-safe. */
  /* Sculpt Mesh V3 Local Normals Fix: clean caches need no writable update.
   * Preserve full recalculation when either cache is dirty, even with no tagged nodes. */
  if (nodes_to_update.is_empty() &&
      !vert_normals_cache_eval(object_orig, object_eval).is_dirty() &&
      !face_normals_cache_eval(object_orig, object_eval).is_dirty())
  {
    return;
  }

  const bool v3deep = sculpt_mesh_v3deep_enabled();
  const double v3deep_start = v3deep ? BLI_time_now_seconds() : 0.0;
  Mesh &mesh = *id_cast<Mesh *>(object_orig.data);
  const Span<float3> positions = bke::pbvh::vert_positions_eval_from_eval(object_eval);
  const OffsetIndices faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();
  const GroupedSpan<int> vert_to_face_map = mesh.vert_to_face_map();

  SharedCache<Vector<float3>> &vert_normals_cache = vert_normals_cache_eval_for_write(object_orig,
                                                                                      object_eval);
  SharedCache<Vector<float3>> &face_normals_cache = face_normals_cache_eval_for_write(object_orig,
                                                                                      object_eval);

  const bool face_full = face_normals_cache.is_dirty();
  const bool vert_full = vert_normals_cache.is_dirty();
  const bool v3deep_face_full = v3deep && face_full;
  const bool v3deep_vert_full = v3deep && vert_full;
  const double v3deep_boundary_start = v3deep ? BLI_time_now_seconds() : 0.0;
  VectorSet<int> boundary_faces;
  nodes_to_update.foreach_index([&](const int i) {
    const MeshNode &node = nodes[i];
    for (const int vert : node.vert_indices_.as_span().drop_front(node.unique_verts_num_)) {
      boundary_faces.add_multiple(vert_to_face_map[vert]);
    }
  });

  VectorSet<int> boundary_verts;

  const double v3deep_faces_start = v3deep ? BLI_time_now_seconds() : 0.0;
  threading::parallel_invoke(
      [&]() {
        if (face_normals_cache.is_dirty()) {
          face_normals_cache.ensure([&](Vector<float3> &r_data) {
            r_data.resize(faces.size());
            bke::mesh::normals_calc_faces(positions, faces, corner_verts, r_data);
          });
        }
        else {
          face_normals_cache.update([&](Vector<float3> &r_data) {
            calc_node_face_normals(positions, faces, corner_verts, nodes, nodes_to_update, r_data);
            calc_boundary_face_normals(positions, faces, corner_verts, boundary_faces, r_data);
          });
        }
      },
      [&]() {
        /* Update all normals connected to affected faces, even if not explicitly tagged. */
        boundary_verts.reserve(boundary_faces.size());
        for (const int face : boundary_faces) {
          boundary_verts.add_multiple(corner_verts.slice(faces[face]));
        }
      });
  const double v3deep_verts_start = v3deep ? BLI_time_now_seconds() : 0.0;
  const Span<float3> face_normals = face_normals_cache.data();

  if (vert_normals_cache.is_dirty()) {
    vert_normals_cache.ensure([&](Vector<float3> &r_data) {
      r_data.resize(positions.size());
      mesh::normals_calc_verts(
          positions, faces, corner_verts, vert_to_face_map, face_normals, r_data);
    });
  }
  else {
    vert_normals_cache.update([&](Vector<float3> &r_data) {
      calc_node_vert_normals(vert_to_face_map, face_normals, nodes, nodes_to_update, r_data);
      calc_boundary_vert_normals(vert_to_face_map, face_normals, boundary_verts, r_data);
    });
  }
  if (v3deep && mesh.verts_num >= 1'000'000) {
    const double end = BLI_time_now_seconds();
    const double total_ms = (end - v3deep_start) * 1000.0;
    if (total_ms >= 0.50) {
      std::fprintf(stderr,
                   "[SculptMeshV3Normals] nodes=%lld boundary_faces=%lld boundary_verts=%lld "
                   "full_faces=%d full_verts=%d total=%.3f ms setup=%.3f "
                   "boundary=%.3f faces_parallel=%.3f verts=%.3f\n",
                   static_cast<long long>(nodes_to_update.size()),
                   static_cast<long long>(boundary_faces.size()),
                   static_cast<long long>(boundary_verts.size()),
                   int(v3deep_face_full), int(v3deep_vert_full), total_ms,
                   (v3deep_boundary_start - v3deep_start) * 1000.0,
                   (v3deep_faces_start - v3deep_boundary_start) * 1000.0,
                   (v3deep_verts_start - v3deep_faces_start) * 1000.0,
                   (end - v3deep_verts_start) * 1000.0);
    }
  }
  if (draw_cache) {
    if (face_full || vert_full) {
      draw_cache->tag_compact_mesh_normals_refreshed();
    }
    else {
      draw_cache->tag_compact_mesh_normals_region(
          nodes, nodes_to_update, boundary_verts.as_span(), partition_generation);
    }
  }
}

bool multires_seam_producer_supported(const Object &object, const Tree &pbvh)
{
  if (!multires_journal::seam_producer_enabled() || object.type != OB_MESH ||
      object.mode != OB_MODE_SCULPT || object.id.lib || object.id.override_library ||
      !object.modifiers.is_single() || pbvh.type() != Type::Grids ||
      bke::object::pbvh_get(object) != &pbvh) {
    return false;
  }
  const SculptSession *ss = object.runtime->sculpt_session;
  if (!ss || !ss->subdiv_ccg || !ss->multires_modifier) {
    return false;
  }
  const SubdivCCG &ccg = *ss->subdiv_ccg;
  const MultiresModifierData *original_mmd = nullptr;
  for (const ModifierData &md : object.modifiers) {
    if (md.type == eModifierType_Multires &&
        reinterpret_cast<const MultiresModifierData *>(&md) == ss->multires_modifier) {
      original_mmd = reinterpret_cast<const MultiresModifierData *>(&md);
      break;
    }
  }
  if (!original_mmd) {
    return false;
  }
  const auto &mmd = *original_mmd;
  const Mesh &mesh = *id_cast<const Mesh *>(object.data);
  return mesh.id.us == 1 && !mesh.id.lib &&
         !mesh.id.override_library && !mesh.key && mmd.sculpt_layers.is_empty() &&
         !(mmd.flags & eMultiresModifierFlag_UseSculptBaseMesh) &&
         !mmd.sculpt_displacement_enabled && !mmd.sculpt_shrinkwrap_enabled &&
         !CustomData_external_test(const_cast<CustomData *>(&mesh.corner_data), CD_MDISPS) &&
         ccg.subdiv && ccg.level > 0 && ccg.level <= 13 &&
         ccg.level == mmd.totlvl && ccg.level == mmd.sculptlvl &&
         ccg.grids_num > 0 && ccg.grids_num == mesh.corners_num &&
         ccg.grid_size > 1 && ccg.grid_area > 0 &&
         int64_t(ccg.grid_size) * ccg.grid_size == ccg.grid_area &&
         ccg.positions.size() == int64_t(ccg.grids_num) * ccg.grid_area &&
         (ccg.masks.is_empty() || ccg.masks.size() == ccg.positions.size());
}

void Tree::record_multires_seam_writes(SubdivCCG &ccg,
                                      const multires_journal::SeamWrites &writes,
                                      const IndexMask *normal_nodes_processed)
{
  using namespace multires_journal;
  if (writes.empty()) {
    return;
  }
  BLI_assert(this->type() == Type::Grids);
  /* The caller has joined all averaging tasks. Map ALL changed destinations,
   * not just the input brush nodes. No persistent data writes occur here. */
  const bool pos_changed = writes.has_positions();
  const bool mask_changed = writes.has_masks();
  ccg.dirty.coords |= pos_changed;
  ccg.dirty.masks |= mask_changed;
  const int grids = ccg.grids_num;
  const int area = ccg.grid_area;
  const int64_t count = ccg.positions.size();
  bool valid = !writes.position_overflow && !writes.mask_overflow &&
               !ccg.sculpt_seam_footprint_invalid && grids > 0 && area > 0 &&
               count == int64_t(grids) * area;
  if (mask_changed && ccg.masks.size() != count) {
    valid = false;
  }
  IndexMaskMemory leaf_memory, pos_memory, mask_memory, normal_memory;
  const IndexMask leaves = all_leaf_nodes(*this, leaf_memory);
  const Span<GridsNode> nodes = this->nodes<GridsNode>();
  BitVector<> position_nodes(nodes.size(), false), mask_nodes(nodes.size(), false);
  uint64_t new_samples = 0, new_grids = 0;
  int64_t outside_normal_nodes = normal_nodes_processed ? 0 : -1;
  if (valid) {
    Array<int> owners(grids, -1);
    leaves.foreach_index([&](const int node) {
      for (const int grid : nodes[node].grids()) {
        if (grid < 0 || grid >= grids || owners[grid] != -1) {
          valid = false;
          continue;
        }
        owners[grid] = node;
      }
    });
    for (const int owner : owners) {
      valid &= owner >= 0;
    }
    const auto map_samples = [&](const std::vector<int> &ids, BitVector<> &bits) {
      return seam_sample_nodes(ids, grids, area, count, nodes.size(),
                               [&](int grid) { return owners[grid]; },
                               [&](int node) { bits[node].set(); });
    };
    valid = valid && map_samples(writes.positions, position_nodes) &&
            map_samples(writes.masks, mask_nodes);
  }
  {
    std::lock_guard<std::mutex> lock(ccg.sculpt_dirty_position_grids_mutex);
    auto &flags = ccg.sculpt_dirty_position_grid_flags;
    auto &samples = ccg.sculpt_dirty_position_sample_flags;
    auto &ids = ccg.sculpt_dirty_position_grids;
    if (pos_changed && valid && flags.size() == grids) {
      BitVector<> seen(grids, false);
      for (const int grid : ids) {
        if (grid < 0 || grid >= grids || seen[grid] || !flags[grid]) {
          valid = false;
          break;
        }
        seen[grid].set();
      }
      if (valid) {
        for (int grid = 0; grid < grids; ++grid) {
          if (bool(seen[grid]) != flags[grid]) {
            valid = false;
            break;
          }
        }
      }
    }
    if (pos_changed && valid) {
      /* An inconsistent existing footprint must not be repaired by erasing
       * prior writes. Force the full route and retain evidence instead. */
      if ((flags.size() != grids && (!flags.is_empty() || !ids.is_empty())) ||
          (samples.size() != count && (!samples.is_empty() || !ids.is_empty()))) {
        valid = false;
      }
      else {
        if (flags.size() != grids) {
          flags.reinitialize(grids);
          flags.fill(false);
        }
        if (samples.size() != count) {
          samples.resize(count, false);
          samples.fill(false);
        }
        for (const int sample : writes.positions) {
          const int grid = seam_sample_grid(sample, grids, area, count);
          new_samples += !bool(samples[sample]);
          samples[sample].set();
          if (!flags[grid]) {
            ++new_grids;
            flags[grid] = true;
            ids.append(grid);
          }
        }
      }
    }
    ccg.sculpt_seam_footprint_invalid |= !valid;
    if (multires_journal::runtime_enabled() && pos_changed) {
      ccg.sculpt_journal_observation.record(valid ? Writer::Tracked : Writer::Untracked);
    }
  }
  const IndexMask pos = !pos_changed ? IndexMask() :
      valid ? IndexMask::from_bits(position_nodes, pos_memory) : leaves;
  const IndexMask mask = !mask_changed ? IndexMask() :
      valid ? IndexMask::from_bits(mask_nodes, mask_memory) : leaves;
  if (!pos.is_empty()) {
    this->tag_positions_changed(pos);
    if (normal_nodes_processed) {
      /* The current normals pass has already averaged its own nodes.
       * Keep newly reached neighbors pending without re-running all the
       * original nodes solely because the seam copy changed their slots. */
      const IndexMask remaining = IndexMask::from_difference(
          pos, *normal_nodes_processed, normal_memory);
      outside_normal_nodes = remaining.size();
      normals_dirty_.clear();
      journal_nodes(normals_dirty_, remaining);
    }
    this->update_bounds_grids(ccg.positions, area);
  }
  if (!mask.is_empty()) {
    this->tag_masks_changed(mask);
    update_mask_grids(ccg, mask, *this);
  }
  if (multires_journal::runtime_enabled()) {
    std::printf("[T1531_SEAM_PRODUCER] result=%s position_events=%llu mask_events=%llu "
                "position_nodes=%lld mask_nodes=%lld new_samples=%llu new_grids=%llu "
                "outside_normal_nodes=%lld pos_overflow=%d mask_overflow=%d authority=0\n",
                valid ? "RECORDED" : "FULL_FALLBACK",
                static_cast<unsigned long long>(writes.positions.size()),
                static_cast<unsigned long long>(writes.masks.size()),
                static_cast<long long>(pos.size()), static_cast<long long>(mask.size()),
                static_cast<unsigned long long>(new_samples),
                static_cast<unsigned long long>(new_grids),
                static_cast<long long>(outside_normal_nodes),
                int(writes.position_overflow), int(writes.mask_overflow));
    std::fflush(stdout);
  }
}

void Tree::update_normals(Object &object_orig, Object &object_eval)
{
  PRF_scope(ProfileCategory::Core);
  IndexMaskMemory memory;
  const IndexMask nodes_to_update = journal_mask(normals_dirty_, memory);

  switch (this->type()) {
    case Type::Mesh: {
      update_normals_mesh(object_orig,
                          object_eval,
                          this->nodes<MeshNode>(),
                          nodes_to_update,
                          this->draw_data.get(),
                          this->partition_generation());
      break;
    }
    case Type::Grids: {
      SculptSession &ss = *object_orig.runtime->sculpt_session;
      SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;
      MutableSpan<GridsNode> nodes = this->nodes<GridsNode>();
      IndexMaskMemory memory;
      const IndexMask faces_to_update = nodes_to_face_selection_grids(
          subdiv_ccg, nodes, nodes_to_update, memory);
      /* An idle geometry/normal refresh must not silently average an
       * independent clean Mask. Keep existing seam policy during strokes
       * (the Mask dirty bit may be published at stroke-step end) and when
       * a real Mask edit is pending. */
      const bool update_masks = subdiv_ccg.dirty.masks || ss.cache != nullptr;
      /* REDO-CORR01 B5: only qualify the published top-level layer view.
       * Brush/filter/expand, pending channel edits, other modifier frames,
       * and active mutation transactions retain their legacy stitch route.
       * This is an opt-in candidate, not an assertion that all clean CCGs
       * have already stitched geometry. */
      const char *b5 = std::getenv("BLENDER_SCULPT_REDO_NORMALS_ONLY_B5");
      const MultiresModifierData *mmd = ss.multires_modifier;
      const bool published_layer_candidate = b5 && std::strcmp(b5, "1") == 0 &&
          object_orig.mode == OB_MODE_SCULPT && object_orig.modifiers.is_single() &&
          !object_orig.id.lib && !object_orig.id.override_library &&
          mmd && !mmd->sculpt_layers.is_empty() && mmd->totlvl > 0 &&
          mmd->sculptlvl == mmd->totlvl && subdiv_ccg.level == mmd->totlvl &&
          !(mmd->flags & eMultiresModifierFlag_UseSculptBaseMesh) &&
          !mmd->sculpt_displacement_enabled && !mmd->sculpt_shrinkwrap_enabled &&
          !ss.shapekey_active && !ss.deform_modifiers_active &&
          !ss.cache && !ss.filter_cache && !ss.expand_cache && !ss.bm &&
          !ss.multires_mutation_probe.batch_active() &&
          !ss.multires_mutation_probe.exclusive_active() &&
          !subdiv_ccg.dirty.coords && !subdiv_ccg.dirty.hidden && !subdiv_ccg.dirty.masks &&
          ss.multires_ccg_view_valid() && ss.pbvh.get() == this;
      if (b5 && std::strcmp(b5, "1") == 0 && !faces_to_update.is_empty()) {
        std::printf("[REDO_B5_CHANNELS] policy=%s faces=%lld level=%d dirty=%d/%d/%d active=%d/%d/%d\n",
                    published_layer_candidate ? "NORMALS_ONLY" : "LEGACY",
                    static_cast<long long>(faces_to_update.size()), subdiv_ccg.level,
                    int(subdiv_ccg.dirty.coords), int(subdiv_ccg.dirty.hidden),
                    int(subdiv_ccg.dirty.masks), int(ss.cache != nullptr),
                    int(ss.filter_cache != nullptr), int(ss.expand_cache != nullptr));
        std::fflush(stdout);
      }
      if (published_layer_candidate && !faces_to_update.is_empty()) {
        BKE_subdiv_ccg_update_normals(
            subdiv_ccg, faces_to_update, nullptr, CCGUpdateChannels::normals_only());
        break;
      }
      if (!faces_to_update.is_empty() && (subdiv_ccg.dirty.coords || ss.cache) &&
          multires_seam_producer_supported(object_orig, *this)) {
        multires_journal::SeamWrites writes;
        BKE_subdiv_ccg_update_normals(subdiv_ccg, faces_to_update, &writes, update_masks);
        /* Retire only the normal work just consumed before tagging newly
         * affected neighbors. The geometry/Mask journals are not cleared. */
        normals_dirty_.clear();
        record_multires_seam_writes(subdiv_ccg, writes, &nodes_to_update);
        return;
      }
      BKE_subdiv_ccg_update_normals(subdiv_ccg, faces_to_update, nullptr, update_masks);
      break;
    }
    case Type::BMesh: {
      bmesh_normals_update(*this, nodes_to_update);
      break;
    }
  }
  normals_dirty_.clear();
}

void update_normals(const Depsgraph &depsgraph, Object &object_orig, Tree &pbvh)
{
  BLI_assert(DEG_is_original(&object_orig));
  Object &object_eval = *DEG_get_evaluated(&depsgraph, &object_orig);
  pbvh.update_normals(object_orig, object_eval);
}

void update_normals_from_eval(Object &object_eval, Tree &pbvh)
{
  /* Updating the original object's mesh normals caches is necessary because we skip dependency
   * graph updates for sculpt deformations in some cases (so the evaluated object doesn't contain
   * their result), and also because (currently) sculpt deformations skip tagging the mesh normals
   * caches dirty. */
  Object &object_orig = *DEG_get_original(&object_eval);
  pbvh.update_normals(object_orig, object_eval);
}

void update_node_bounds_mesh(const Span<float3> positions, MeshNode &node)
{
  Bounds<float3> bounds = negative_bounds();
  for (const int vert : node.all_verts()) {
    math::min_max(positions[vert], bounds.min, bounds.max);
  }
  node.bounds_ = bounds;
}

void update_node_bounds_grids(const int grid_area, const Span<float3> positions, GridsNode &node)
{
  Bounds<float3> bounds = negative_bounds();
  for (const int grid : node.grids()) {
    for (const float3 &position : positions.slice(bke::ccg::grid_range(grid_area, grid))) {
      math::min_max(position, bounds.min, bounds.max);
    }
  }
  node.bounds_ = bounds;
}

void update_node_bounds_bmesh(BMeshNode &node)
{
  Bounds<float3> bounds = negative_bounds();
  for (const BMVert *vert : node.bm_unique_verts_) {
    math::min_max(float3(vert->co), bounds.min, bounds.max);
  }
  for (const BMVert *vert : node.bm_other_verts_) {
    math::min_max(float3(vert->co), bounds.min, bounds.max);
  }
  node.bounds_ = bounds;
}

void Tree::flush_bounds_to_parents()
{
  IndexMaskMemory memory;
  const IndexMask node_mask = journal_mask(bounds_dirty_, memory);

  std::visit(
      [&](auto &nodes) {
        Set<int> nodes_to_update;
        nodes_to_update.reserve(node_mask.size());

        node_mask.foreach_index([&](int i) {
          if (std::optional<int> parent = nodes[i].parent()) {
            nodes_to_update.add(*parent);
          }
        });

        while (!nodes_to_update.is_empty()) {
          const int node_index = *nodes_to_update.begin();
          nodes_to_update.remove(node_index);

          auto &node = nodes[node_index];
          const Bounds<float3> old_bounds = node.bounds_;

          const Bounds<float3> bounds1 = nodes[node.children_offset_].bounds_;
          const Bounds<float3> bounds2 = nodes[node.children_offset_ + 1].bounds_;
          node.bounds_ = bounds::merge(bounds1, bounds2);

          const std::optional<int> parent = node.parent();
          const bool bounds_changed = node.bounds_.min != old_bounds.min ||
                                      node.bounds_.max != old_bounds.max;

          if (bounds_changed && parent) {
            nodes_to_update.add(*parent);
          }
        }
      },
      this->nodes_);
  bounds_dirty_.clear();
}

void Tree::update_bounds_mesh(const Span<float3> vert_positions)
{
  IndexMaskMemory memory;
  const IndexMask nodes_to_update = journal_mask(bounds_dirty_, memory);
  if (nodes_to_update.is_empty()) {
    return;
  }
  MutableSpan<MeshNode> nodes = this->nodes<MeshNode>();
  nodes_to_update.foreach_index(
      [&](const int i) { update_node_bounds_mesh(vert_positions, nodes[i]); },
      exec_mode::grain_size(1));
  this->flush_bounds_to_parents();
}

void Tree::update_bounds_grids(const Span<float3> positions, const int grid_area)
{
  IndexMaskMemory memory;
  const IndexMask nodes_to_update = journal_mask(bounds_dirty_, memory);
  if (nodes_to_update.is_empty()) {
    return;
  }
  MutableSpan<GridsNode> nodes = this->nodes<GridsNode>();
  nodes_to_update.foreach_index(
      [&](const int i) { update_node_bounds_grids(grid_area, positions, nodes[i]); },
      exec_mode::grain_size(1));
  this->flush_bounds_to_parents();
}

void Tree::update_bounds_bmesh(const BMesh & /*bm*/)
{
  IndexMaskMemory memory;
  const IndexMask nodes_to_update = journal_mask(bounds_dirty_, memory);
  if (nodes_to_update.is_empty()) {
    return;
  }
  MutableSpan<BMeshNode> nodes = this->nodes<BMeshNode>();
  nodes_to_update.foreach_index([&](const int i) { update_node_bounds_bmesh(nodes[i]); },
                                exec_mode::grain_size(1));
  this->flush_bounds_to_parents();
}

void Tree::update_bounds(const Depsgraph &depsgraph, const Object &object)
{
  PRF_scope(ProfileCategory::Core);
  switch (this->type()) {
    case Type::Mesh: {
      const Span<float3> positions = bke::pbvh::vert_positions_eval(depsgraph, object);
      this->update_bounds_mesh(positions);
      break;
    }
    case Type::Grids: {
      const SculptSession &ss = *object.runtime->sculpt_session;
      const SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;
      this->update_bounds_grids(subdiv_ccg.positions, subdiv_ccg.grid_area);
      break;
    }
    case Type::BMesh: {
      const SculptSession &ss = *object.runtime->sculpt_session;
      this->update_bounds_bmesh(*ss.bm);
      break;
    }
  }
}

void store_bounds_orig(Tree &pbvh)
{
  std::visit(
      [](auto &nodes) {
        threading::parallel_for(nodes.index_range(), 256, [&](const IndexRange range) {
          for (const int i : range) {
            nodes[i].bounds_orig_ = nodes[i].bounds_;
          }
        });
      },
      pbvh.nodes_);
}

void node_update_mask_mesh(const Span<float> mask, MeshNode &node)
{
  const Span<int> verts = node.all_verts();
  const bool fully_masked = std::all_of(
      verts.begin(), verts.end(), [&](const int vert) { return mask[vert] == 1.0f; });
  const bool fully_unmasked = std::all_of(
      verts.begin(), verts.end(), [&](const int vert) { return mask[vert] <= 0.0f; });
  SET_FLAG_FROM_TEST(node.flag_, fully_masked, Node::FullyMasked);
  SET_FLAG_FROM_TEST(node.flag_, fully_unmasked, Node::FullyUnmasked);
}

void update_mask_mesh(const Mesh &mesh, const IndexMask &node_mask, Tree &pbvh)
{
  const MutableSpan<MeshNode> nodes = pbvh.nodes<MeshNode>();
  const AttributeAccessor attributes = mesh.attributes();
  const VArraySpan<float> mask = *attributes.lookup<float>(".sculpt_mask", AttrDomain::Point);
  if (mask.is_empty()) {
    node_mask.foreach_index([&](const int i) {
      nodes[i].flag_ &= ~Node::FullyMasked;
      nodes[i].flag_ |= Node::FullyUnmasked;
    });
    return;
  }

  node_mask.foreach_index([&](const int i) { node_update_mask_mesh(mask, nodes[i]); },
                          exec_mode::grain_size(1));
}

void node_update_mask_grids(const CCGKey &key, const Span<float> masks, GridsNode &node)
{
  bool fully_masked = true;
  bool fully_unmasked = true;
  for (const int grid : node.grids()) {
    for (const float mask : masks.slice(bke::ccg::grid_range(key, grid))) {
      fully_masked &= mask == 1.0f;
      fully_unmasked &= mask <= 0.0f;
    }
  }
  SET_FLAG_FROM_TEST(node.flag_, fully_masked, Node::FullyMasked);
  SET_FLAG_FROM_TEST(node.flag_, fully_unmasked, Node::FullyUnmasked);
}

void update_mask_grids(const SubdivCCG &subdiv_ccg, const IndexMask &node_mask, Tree &pbvh)
{
  const MutableSpan<GridsNode> nodes = pbvh.nodes<GridsNode>();
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
  if (subdiv_ccg.masks.is_empty()) {
    node_mask.foreach_index([&](const int i) {
      nodes[i].flag_ &= ~Node::FullyMasked;
      nodes[i].flag_ |= Node::FullyUnmasked;
    });
    return;
  }

  node_mask.foreach_index(
      [&](const int i) { node_update_mask_grids(key, subdiv_ccg.masks, nodes[i]); },
      exec_mode::grain_size(1));
}

void node_update_mask_bmesh(const int mask_offset, BMeshNode &node)
{
  BLI_assert(mask_offset != -1);
  bool fully_masked = true;
  bool fully_unmasked = true;
  for (const BMVert *vert : node.bm_unique_verts_) {
    fully_masked &= BM_ELEM_CD_GET_FLOAT(vert, mask_offset) == 1.0f;
    fully_unmasked &= BM_ELEM_CD_GET_FLOAT(vert, mask_offset) <= 0.0f;
  }
  for (const BMVert *vert : node.bm_other_verts_) {
    fully_masked &= BM_ELEM_CD_GET_FLOAT(vert, mask_offset) == 1.0f;
    fully_unmasked &= BM_ELEM_CD_GET_FLOAT(vert, mask_offset) <= 0.0f;
  }
  SET_FLAG_FROM_TEST(node.flag_, fully_masked, Node::FullyMasked);
  SET_FLAG_FROM_TEST(node.flag_, fully_unmasked, Node::FullyUnmasked);
}

void update_mask_bmesh(const BMesh &bm, const IndexMask &node_mask, Tree &pbvh)
{
  const MutableSpan<BMeshNode> nodes = pbvh.nodes<BMeshNode>();
  const int offset = CustomData_get_offset_named(&bm.vdata, CD_PROP_FLOAT, ".sculpt_mask");
  if (offset == -1) {
    node_mask.foreach_index([&](const int i) {
      nodes[i].flag_ &= ~Node::FullyMasked;
      nodes[i].flag_ |= Node::FullyUnmasked;
    });
    return;
  }

  node_mask.foreach_index([&](const int i) { node_update_mask_bmesh(offset, nodes[i]); },
                          exec_mode::grain_size(1));
}

void node_update_visibility_mesh(const Span<bool> hide_vert, MeshNode &node)
{
  BLI_assert(!hide_vert.is_empty());
  const Span<int> verts = node.all_verts();
  const bool fully_hidden = std::all_of(
      verts.begin(), verts.end(), [&](const int vert) { return hide_vert[vert]; });
  SET_FLAG_FROM_TEST(node.flag_, fully_hidden, Node::FullyHidden);
}

static void update_visibility_faces(const Mesh &mesh,
                                    const MutableSpan<MeshNode> nodes,
                                    const IndexMask &node_mask)
{
  const AttributeAccessor attributes = mesh.attributes();
  const VArraySpan<bool> hide_vert = *attributes.lookup<bool>(".hide_vert", AttrDomain::Point);
  if (hide_vert.is_empty()) {
    node_mask.foreach_index([&](const int i) { nodes[i].flag_ &= ~Node::FullyHidden; });
    return;
  }

  node_mask.foreach_index([&](const int i) { node_update_visibility_mesh(hide_vert, nodes[i]); },
                          exec_mode::grain_size(1));
}

void node_update_visibility_grids(const BitGroupVector<> &grid_hidden, GridsNode &node)
{
  BLI_assert(!grid_hidden.is_empty());
  const bool fully_hidden = std::none_of(
      node.prim_indices_.begin(), node.prim_indices_.end(), [&](const int grid) {
        return bits::any_bit_unset(grid_hidden[grid]);
      });
  SET_FLAG_FROM_TEST(node.flag_, fully_hidden, Node::FullyHidden);
}

static void update_visibility_grids(const SubdivCCG &subdiv_ccg,
                                    const MutableSpan<GridsNode> nodes,
                                    const IndexMask &node_mask)
{
  const BitGroupVector<> &grid_hidden = subdiv_ccg.grid_hidden;
  if (grid_hidden.is_empty()) {
    node_mask.foreach_index([&](const int i) { nodes[i].flag_ &= ~Node::FullyHidden; });
    return;
  }

  node_mask.foreach_index(
      [&](const int i) { node_update_visibility_grids(grid_hidden, nodes[i]); },
      exec_mode::grain_size(1));
}

void node_update_visibility_bmesh(BMeshNode &node)
{
  const bool unique_hidden = std::all_of(
      node.bm_unique_verts_.begin(), node.bm_unique_verts_.end(), [&](const BMVert *vert) {
        return BM_elem_flag_test(vert, BM_ELEM_HIDDEN);
      });
  const bool other_hidden = std::all_of(
      node.bm_other_verts_.begin(), node.bm_other_verts_.end(), [&](const BMVert *vert) {
        return BM_elem_flag_test(vert, BM_ELEM_HIDDEN);
      });
  SET_FLAG_FROM_TEST(node.flag_, unique_hidden && other_hidden, Node::FullyHidden);
}

static void update_visibility_bmesh(const MutableSpan<BMeshNode> nodes, const IndexMask &node_mask)
{
  node_mask.foreach_index([&](const int i) { node_update_visibility_bmesh(nodes[i]); },
                          exec_mode::grain_size(1));
}

void Tree::update_visibility(const Object &object)
{
  PRF_scope(ProfileCategory::Core);
  IndexMaskMemory memory;
  const IndexMask node_mask = IndexMask::from_bits(visibility_dirty_, memory);
  if (node_mask.is_empty()) {
    return;
  }
  visibility_dirty_.clear_and_shrink();
  switch (this->type()) {
    case Type::Mesh: {
      const Mesh &mesh = *id_cast<const Mesh *>(object.data);
      update_visibility_faces(mesh, this->nodes<MeshNode>(), node_mask);
      break;
    }
    case Type::Grids: {
      const SculptSession &ss = *object.runtime->sculpt_session;
      update_visibility_grids(*ss.subdiv_ccg, this->nodes<GridsNode>(), node_mask);
      break;
    }
    case Type::BMesh: {
      update_visibility_bmesh(this->nodes<BMeshNode>(), node_mask);
      break;
    }
  }
}

int count_grid_quads(const BitGroupVector<> &grid_hidden,
                     const Span<int> grid_indices,
                     int gridsize,
                     int display_gridsize)
{
  const int gridarea = (gridsize - 1) * (gridsize - 1);
  if (grid_hidden.is_empty()) {
    return gridarea * grid_indices.size();
  }

  /* grid hidden layer is present, so have to check each grid for
   * visibility */

  int depth1 = int(log2(double(gridsize) - 1.0) + DBL_EPSILON);
  int depth2 = int(log2(double(display_gridsize) - 1.0) + DBL_EPSILON);

  int skip = depth2 < depth1 ? 1 << (depth1 - depth2 - 1) : 1;

  int totquad = 0;
  for (const int grid : grid_indices) {
    const BoundedBitSpan gh = grid_hidden[grid];
    /* Uniform visibility needs no per-quad tests. Preserve the existing
     * display-level loop count and the mixed-grid path. */
    if (!bits::any_bit_set(gh)) {
      const int display_side = (gridsize - 1) / skip;
      totquad += display_side * display_side;
      continue;
    }
    if (!bits::any_bit_unset(gh)) {
      continue;
    }
    /* Mixed grid: check each element. */
    for (int y = 0; y < gridsize - skip; y += skip) {
      for (int x = 0; x < gridsize - skip; x += skip) {
        if (!paint_is_grid_face_hidden(gh, gridsize, x, y)) {
          totquad++;
        }
      }
    }
  }

  return totquad;
}

}  // namespace bke::pbvh

namespace bke::pbvh {

IndexMask nodes_to_face_selection_grids(const SubdivCCG &subdiv_ccg,
                                        const Span<GridsNode> nodes,
                                        const IndexMask &nodes_mask,
                                        IndexMaskMemory &memory)
{
  const Span<int> grid_to_face_map = subdiv_ccg.grid_to_face_map;
  if (nodes_mask.is_empty()) {
    return {};
  }
  int64_t selected_grids = 0;
  nodes_mask.foreach_index(
      [&](const int i) { selected_grids += nodes[i].grids().size(); }, exec_mode::serial);
  /* Small strokes must not initialize and scan a flag for every base face.
   * Use the existing parallel dense path for broad updates. Count grids (an
   * upper bound on unique faces), so sparse scratch is conservatively bounded. */
  if (selected_grids < subdiv_ccg.faces.size() / 8) {
    Vector<int> face_indices;
    face_indices.reserve(selected_grids);
    nodes_mask.foreach_index(
        [&](const int i) {
          for (const int grid : nodes[i].grids()) {
            face_indices.append(grid_to_face_map[grid]);
          }
        },
        exec_mode::serial);
    sort_unique_face_indices(face_indices);
    return IndexMask::from_indices(face_indices.as_span(), memory);
  }
  /* Using a #VectorSet for index deduplication would also work, but the performance gets much
   * worse with large selections since the loop would be single-threaded. A boolean array has an
   * overhead regardless of selection size, but that is small. */
  Array<bool> faces_to_update(subdiv_ccg.faces.size(), false);
  nodes_mask.foreach_index(
      [&](const int i) {
        for (const int grid : nodes[i].grids()) {
          faces_to_update[grid_to_face_map[grid]] = true;
        }
      },
      exec_mode::grain_size(1));
  return IndexMask::from_bools(faces_to_update, memory);
}

Bounds<float3> bounds_get(const Tree &pbvh)
{
  return std::visit(
      [](auto &nodes) -> Bounds<float3> {
        if (nodes.is_empty()) {
          return Bounds<float3>(float3(0));
        }
        return nodes.first().bounds_;
      },
      pbvh.nodes_);
}

}  // namespace bke::pbvh

/***************************** Node Access ***********************************/

void BKE_pbvh_mark_rebuild_pixels(bke::pbvh::Tree &pbvh)
{
  if (pbvh.pixels_) {
    pbvh.pixels_->flags.dirty = true;
  }
}

void BKE_pbvh_node_fully_hidden_set(bke::pbvh::Node &node, int fully_hidden)
{
  BLI_assert(node.flag_ & bke::pbvh::Node::Leaf);

  if (fully_hidden) {
    node.flag_ |= bke::pbvh::Node::FullyHidden;
  }
  else {
    node.flag_ &= ~bke::pbvh::Node::FullyHidden;
  }
}

bool BKE_pbvh_node_fully_hidden_get(const bke::pbvh::Node &node)
{
  return (node.flag_ & bke::pbvh::Node::Leaf) && (node.flag_ & bke::pbvh::Node::FullyHidden);
}

void BKE_pbvh_node_fully_masked_set(bke::pbvh::Node &node, int fully_masked)
{
  BLI_assert(node.flag_ & bke::pbvh::Node::Leaf);

  if (fully_masked) {
    node.flag_ |= bke::pbvh::Node::FullyMasked;
  }
  else {
    node.flag_ &= ~bke::pbvh::Node::FullyMasked;
  }
}

bool BKE_pbvh_node_fully_masked_get(const bke::pbvh::Node &node)
{
  return (node.flag_ & bke::pbvh::Node::Leaf) && (node.flag_ & bke::pbvh::Node::FullyMasked);
}

void BKE_pbvh_node_fully_unmasked_set(bke::pbvh::Node &node, int fully_masked)
{
  BLI_assert(node.flag_ & bke::pbvh::Node::Leaf);

  if (fully_masked) {
    node.flag_ |= bke::pbvh::Node::FullyUnmasked;
  }
  else {
    node.flag_ &= ~bke::pbvh::Node::FullyUnmasked;
  }
}

bool BKE_pbvh_node_fully_unmasked_get(const bke::pbvh::Node &node)
{
  return (node.flag_ & bke::pbvh::Node::Leaf) && (node.flag_ & bke::pbvh::Node::FullyUnmasked);
}

namespace bke::pbvh {

Span<int> node_face_indices_calc_grids(const SubdivCCG &subdiv_ccg,
                                       const GridsNode &node,
                                       Vector<int> &faces)
{
  faces.clear();
  const Span<int> grid_to_face_map = subdiv_ccg.grid_to_face_map;
  int prev_face = -1;
  for (const int grid : node.grids()) {
    const int face = grid_to_face_map[grid];
    if (face != prev_face) {
      faces.append(face);
      prev_face = face;
    }
  }
  return faces.as_span();
}

}  // namespace bke::pbvh

void BKE_pbvh_node_get_bm_orco_data(const bke::pbvh::BMeshNode &node,
                                    Span<float3> &r_orig_positions,
                                    Span<int3> &r_orig_tris)
{
  r_orig_positions = node.orig_positions_;
  r_orig_tris = node.orig_tris_;
}

/********************************* Ray-cast ***********************************/

namespace bke::pbvh {

struct RaycastData {
  IsectRayAABB_Precalc ray;
  bool original;
};

static bool ray_aabb_intersect(Node &node, const RaycastData &rcd)
{
  if (rcd.original) {
    return isect_ray_aabb_v3(&rcd.ray, node.bounds_orig_.min, node.bounds_orig_.max, &node.tmin_);
  }
  return isect_ray_aabb_v3(&rcd.ray, node.bounds_.min, node.bounds_.max, &node.tmin_);
}

void raycast(Tree &pbvh,
             const FunctionRef<void(Node &node, float *tmin)> hit_fn,
             const float3 &ray_start,
             const float3 &ray_normal,
             bool original)
{
  PRF_scope(ProfileCategory::Core);
  RaycastData rcd;

  isect_ray_aabb_v3_precalc(&rcd.ray, ray_start, ray_normal);
  rcd.original = original;

  search_callback_occluded(
      pbvh, [&](Node &node) { return ray_aabb_intersect(node, rcd); }, hit_fn);
}

bool ray_face_intersection_quad(const float3 &ray_start,
                                const IsectRayPrecalc *isect_precalc,
                                const float3 &t0,
                                const float3 &t1,
                                const float3 &t2,
                                const float3 &t3,
                                float *depth)
{
  float depth_test;

  if ((isect_ray_tri_watertight_v3(ray_start, isect_precalc, t0, t1, t2, &depth_test, nullptr) &&
       (depth_test < *depth)) ||
      (isect_ray_tri_watertight_v3(ray_start, isect_precalc, t0, t2, t3, &depth_test, nullptr) &&
       (depth_test < *depth)))
  {
    *depth = depth_test;
    return true;
  }

  return false;
}

bool ray_face_intersection_tri(const float3 &ray_start,
                               const IsectRayPrecalc *isect_precalc,
                               const float3 &t0,
                               const float3 &t1,
                               const float3 &t2,
                               float *depth)
{
  float depth_test;
  if (isect_ray_tri_watertight_v3(ray_start, isect_precalc, t0, t1, t2, &depth_test, nullptr) &&
      (depth_test < *depth))
  {
    *depth = depth_test;
    return true;
  }

  return false;
}

/* Take advantage of the fact we know this won't be an intersection.
 * Just handle ray-tri edges. */
static float dist_squared_ray_to_tri_v3_fast(const float3 &ray_origin,
                                             const float3 &ray_direction,
                                             const float3 &v0,
                                             const float3 &v1,
                                             const float3 &v2,
                                             float3 &r_point,
                                             float *r_depth)
{
  const float *tri[3] = {v0, v1, v2};
  float dist_sq_best = FLT_MAX;
  for (int i = 0, j = 2; i < 3; j = i++) {
    float3 point_test;
    float depth_test = FLT_MAX;
    const float dist_sq_test = dist_squared_ray_to_seg_v3(
        ray_origin, ray_direction, tri[i], tri[j], point_test, &depth_test);
    if (dist_sq_test < dist_sq_best || i == 0) {
      copy_v3_v3(r_point, point_test);
      *r_depth = depth_test;
      dist_sq_best = dist_sq_test;
    }
  }
  return dist_sq_best;
}

bool ray_face_nearest_quad(const float3 &ray_start,
                           const float3 &ray_normal,
                           const float3 &t0,
                           const float3 &t1,
                           const float3 &t2,
                           const float3 &t3,
                           float *r_depth,
                           float *dist_sq)
{
  float dist_sq_test;
  float3 co;
  float depth_test;

  if ((dist_sq_test = dist_squared_ray_to_tri_v3_fast(
           ray_start, ray_normal, t0, t1, t2, co, &depth_test)) < *dist_sq)
  {
    *dist_sq = dist_sq_test;
    *r_depth = depth_test;
    if ((dist_sq_test = dist_squared_ray_to_tri_v3_fast(
             ray_start, ray_normal, t0, t2, t3, co, &depth_test)) < *dist_sq)
    {
      *dist_sq = dist_sq_test;
      *r_depth = depth_test;
    }
    return true;
  }

  return false;
}

bool ray_face_nearest_tri(const float3 &ray_start,
                          const float3 &ray_normal,
                          const float3 &t0,
                          const float3 &t1,
                          const float3 &t2,
                          float *r_depth,
                          float *dist_sq)
{
  float dist_sq_test;
  float3 co;
  float depth_test;

  if ((dist_sq_test = dist_squared_ray_to_tri_v3_fast(
           ray_start, ray_normal, t0, t1, t2, co, &depth_test)) < *dist_sq)
  {
    *dist_sq = dist_sq_test;
    *r_depth = depth_test;
    return true;
  }

  return false;
}

static void calc_mesh_intersect_data(const Span<int> corner_verts,
                                     const Span<int3> corner_tris,
                                     const float3 &ray_start,
                                     const float3 &ray_normal,
                                     const int face_index,
                                     const int tri_index,
                                     const std::array<const float *, 3> co,
                                     const float depth,
                                     int &r_active_vertex,
                                     int &r_active_face_index,
                                     float3 &r_face_normal)

{
  float3 nearest_vertex_co(0.0f);
  normal_tri_v3(r_face_normal, co[0], co[1], co[2]);

  const float3 location = ray_start + ray_normal * depth;
  for (int i = 0; i < co.size(); i++) {
    /* Always assign nearest_vertex_co in the first iteration to avoid comparison against
     * uninitialized values. This stores the closest vertex in the current intersecting
     * triangle. */
    if (i == 0 ||
        len_squared_v3v3(location, co[i]) < len_squared_v3v3(location, nearest_vertex_co))
    {
      nearest_vertex_co = co[i];
      r_active_vertex = corner_verts[corner_tris[tri_index][i]];
      r_active_face_index = face_index;
    }
  }
}

bool node_raycast_mesh(const MeshNode &node,
                       const Span<float3> node_positions,
                       const Span<float3> vert_positions,
                       const OffsetIndices<int> faces,
                       const Span<int> corner_verts,
                       const Span<int3> corner_tris,
                       const Span<bool> hide_poly,
                       const float3 &ray_start,
                       const float3 &ray_normal,
                       IsectRayPrecalc *isect_precalc,
                       float *depth,
                       int &r_active_vertex,
                       int &r_active_face_index,
                       float3 &r_face_normal)
{
  const Span<int> face_indices = node.faces();

  bool hit = false;
  if (node_positions.is_empty()) {
    for (const int i : face_indices.index_range()) {
      const int face_i = face_indices[i];
      if (!hide_poly.is_empty() && hide_poly[face_i]) {
        continue;
      }

      for (const int tri_i : bke::mesh::face_triangles_range(faces, face_i)) {
        const int3 &tri = corner_tris[tri_i];
        const std::array<const float *, 3> co{{vert_positions[corner_verts[tri[0]]],
                                               vert_positions[corner_verts[tri[1]]],
                                               vert_positions[corner_verts[tri[2]]]}};
        if (ray_face_intersection_tri(ray_start, isect_precalc, co[0], co[1], co[2], depth)) {
          hit = true;
          calc_mesh_intersect_data(corner_verts,
                                   corner_tris,
                                   ray_start,
                                   ray_normal,
                                   face_i,
                                   tri_i,
                                   co,
                                   *depth,
                                   r_active_vertex,
                                   r_active_face_index,
                                   r_face_normal);
        }
      }
    }
  }
  else {
    const MeshNode::LocalVertMap &vert_map = node.vert_indices_;
    for (const int i : face_indices.index_range()) {
      const int face_i = face_indices[i];
      if (!hide_poly.is_empty() && hide_poly[face_i]) {
        continue;
      }

      for (const int tri_i : bke::mesh::face_triangles_range(faces, face_i)) {
        const int3 &tri = corner_tris[tri_i];
        const std::array<const float *, 3> co{
            {node_positions[vert_map.index_of(corner_verts[tri[0]])],
             node_positions[vert_map.index_of(corner_verts[tri[1]])],
             node_positions[vert_map.index_of(corner_verts[tri[2]])]}};
        if (ray_face_intersection_tri(ray_start, isect_precalc, co[0], co[1], co[2], depth)) {
          hit = true;
          calc_mesh_intersect_data(corner_verts,
                                   corner_tris,
                                   ray_start,
                                   ray_normal,
                                   face_i,
                                   tri_i,
                                   co,
                                   *depth,
                                   r_active_vertex,
                                   r_active_face_index,
                                   r_face_normal);
        }
      }
    }
  }

  return hit;
}

static void calc_grids_intersect_data(const float3 &ray_start,
                                      const float3 &ray_normal,
                                      const int grid,
                                      const short x,
                                      const short y,
                                      const std::array<const float *, 4> co,
                                      const float depth,
                                      SubdivCCGCoord &r_active_vertex,
                                      int &r_active_grid_index,
                                      float3 &r_face_normal)

{
  float3 nearest_vertex_co;
  normal_quad_v3(r_face_normal, co[0], co[1], co[2], co[3]);

  const float3 location = ray_start + ray_normal * depth;

  constexpr short x_it[4] = {0, 1, 1, 0};
  constexpr short y_it[4] = {1, 1, 0, 0};

  for (int i = 0; i < co.size(); i++) {
    /* Always assign nearest_vertex_co in the first iteration to avoid comparison against
     * uninitialized values. This stores the closest vertex in the current intersecting
     * quad. */
    if (i == 0 ||
        len_squared_v3v3(location, co[i]) < len_squared_v3v3(location, nearest_vertex_co))
    {
      copy_v3_v3(nearest_vertex_co, co[i]);
      r_active_vertex = SubdivCCGCoord{grid, short(x + x_it[i]), short(y + y_it[i])};
    }
  }
  r_active_grid_index = grid;
}

bool node_raycast_grids(const SubdivCCG &subdiv_ccg,
                        GridsNode &node,
                        const Span<float3> node_positions,
                        const float3 &ray_start,
                        const float3 &ray_normal,
                        const IsectRayPrecalc *isect_precalc,
                        float *depth,
                        SubdivCCGCoord &r_active_vertex,
                        int &r_active_grid_index,
                        float3 &r_face_normal,
                        SubdivCCGCoord *r_active_cell,
                        const bool match_draw_diagonal)
{
  const auto intersect_cell = [&](const std::array<const float *, 4> &co) {
    if (!match_draw_diagonal) {
      return ray_face_intersection_quad(ray_start, isect_precalc, co[0], co[1], co[2], co[3], depth);
    }
    /* co ordering is (v3,v2,v1,v0). Match draw_pbvh's (v0,v2,v1)
     * and (v0,v3,v2). Evaluate both to retain the nearest folded hit. */
    const bool first = ray_face_intersection_tri(
        ray_start, isect_precalc, co[3], co[1], co[2], depth);
    const bool second = ray_face_intersection_tri(
        ray_start, isect_precalc, co[3], co[0], co[1], depth);
    return first || second;
  };
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
  const Span<int> grids = node.grids();
  const int grid_size = key.grid_size;
  bool hit = false;
  const BitGroupVector<> &grid_hidden = subdiv_ccg.grid_hidden;
  const Span<float3> positions = subdiv_ccg.positions;

  if (node_positions.is_empty()) {
    for (const int grid : grids) {
      const Span<float3> grid_positions = positions.slice(bke::ccg::grid_range(key, grid));
      for (const short y : IndexRange(grid_size - 1)) {
        for (const short x : IndexRange(grid_size - 1)) {
          if (!grid_hidden.is_empty()) {
            if (paint_is_grid_face_hidden(grid_hidden[grid], grid_size, x, y)) {
              continue;
            }
          }
          const std::array<const float *, 4> co{
              {grid_positions[CCG_grid_xy_to_index(grid_size, x, y + 1)],
               grid_positions[CCG_grid_xy_to_index(grid_size, x + 1, y + 1)],
               grid_positions[CCG_grid_xy_to_index(grid_size, x + 1, y)],
               grid_positions[CCG_grid_xy_to_index(grid_size, x, y)]}};
          if (intersect_cell(co))
          {
            hit = true;
            /* The actual intersected cell is distinct from its nearest vertex.
             * Update only when the existing depth test accepts a closer hit. */
            if (r_active_cell) {
              *r_active_cell = SubdivCCGCoord{grid, x, y};
            }
            calc_grids_intersect_data(ray_start,
                                      ray_normal,
                                      grid,
                                      x,
                                      y,
                                      co,
                                      *depth,
                                      r_active_vertex,
                                      r_active_grid_index,
                                      r_face_normal);
          }
        }
      }
    }
  }
  else {
    for (const int i : grids.index_range()) {
      const int grid = grids[i];
      const Span<float3> grid_positions = node_positions.slice(bke::ccg::grid_range(key, i));
      for (const short y : IndexRange(grid_size - 1)) {
        for (const short x : IndexRange(grid_size - 1)) {
          if (!grid_hidden.is_empty()) {
            if (paint_is_grid_face_hidden(grid_hidden[grid], grid_size, x, y)) {
              continue;
            }
          }
          const std::array<const float *, 4> co{grid_positions[(y + 1) * grid_size + x],
                                                grid_positions[(y + 1) * grid_size + x + 1],
                                                grid_positions[y * grid_size + x + 1],
                                                grid_positions[y * grid_size + x]};
          if (intersect_cell(co))
          {
            hit = true;
            /* The actual intersected cell is distinct from its nearest vertex.
             * Update only when the existing depth test accepts a closer hit. */
            if (r_active_cell) {
              *r_active_cell = SubdivCCGCoord{grid, x, y};
            }
            calc_grids_intersect_data(ray_start,
                                      ray_normal,
                                      grid,
                                      x,
                                      y,
                                      co,
                                      *depth,
                                      r_active_vertex,
                                      r_active_grid_index,
                                      r_face_normal);
          }
        }
      }
    }
  }

  return hit;
}

void clip_ray_ortho(
    Tree &pbvh, bool original, float ray_start[3], float ray_end[3], float ray_normal[3])
{
  if (tree_is_empty(pbvh)) {
    return;
  }
  float rootmin_start, rootmin_end;
  Bounds<float3> bb_root;
  float bb_center[3], bb_diff[3];
  IsectRayAABB_Precalc ray;
  float ray_normal_inv[3];
  float offset = 1.0f + 1e-3f;
  const float offset_vec[3] = {1e-3f, 1e-3f, 1e-3f};

  if (original) {
    bb_root = first_node(pbvh).bounds_orig();
  }
  else {
    bb_root = first_node(pbvh).bounds();
  }

  /* Calc rough clipping to avoid overflow later. See #109555. */
  float mat[3][3];
  axis_dominant_v3_to_m3(mat, ray_normal);
  float a[3], b[3], min[3] = {FLT_MAX, FLT_MAX, FLT_MAX}, max[3] = {FLT_MIN, FLT_MIN, FLT_MIN};

  /* Compute AABB bounds rotated along ray_normal. */
  copy_v3_v3(a, bb_root.min);
  copy_v3_v3(b, bb_root.max);
  mul_m3_v3(mat, a);
  mul_m3_v3(mat, b);
  minmax_v3v3_v3(min, max, a);
  minmax_v3v3_v3(min, max, b);

  float cent[3];

  /* Find midpoint of aabb on ray. */
  mid_v3_v3v3(cent, bb_root.min, bb_root.max);
  float t = line_point_factor_v3(cent, ray_start, ray_end);
  interp_v3_v3v3(cent, ray_start, ray_end, t);

  /* Compute rough interval. */
  float dist = max[2] - min[2];
  madd_v3_v3v3fl(ray_start, cent, ray_normal, -dist);
  madd_v3_v3v3fl(ray_end, cent, ray_normal, dist);

  /* Slightly offset min and max in case we have a zero width node
   * (due to a plane mesh for instance), or faces very close to the bounding box boundary. */
  mid_v3_v3v3(bb_center, bb_root.max, bb_root.min);
  /* Diff should be same for both min/max since it's calculated from center. */
  sub_v3_v3v3(bb_diff, bb_root.max, bb_center);
  /* Handles case of zero width bb. */
  add_v3_v3(bb_diff, offset_vec);
  madd_v3_v3v3fl(bb_root.max, bb_center, bb_diff, offset);
  madd_v3_v3v3fl(bb_root.min, bb_center, bb_diff, -offset);

  /* Final projection of start ray. */
  isect_ray_aabb_v3_precalc(&ray, ray_start, ray_normal);
  if (!isect_ray_aabb_v3(&ray, bb_root.min, bb_root.max, &rootmin_start)) {
    return;
  }

  /* Final projection of end ray. */
  mul_v3_v3fl(ray_normal_inv, ray_normal, -1.0);
  isect_ray_aabb_v3_precalc(&ray, ray_end, ray_normal_inv);
  /* Unlikely to fail exiting if entering succeeded, still keep this here. */
  if (!isect_ray_aabb_v3(&ray, bb_root.min, bb_root.max, &rootmin_end)) {
    return;
  }

  /*
   * As a last-ditch effort to correct floating point overflow compute
   * and add an epsilon if rootmin_start == rootmin_end.
   */

  float epsilon = (std::nextafter(rootmin_start, rootmin_start + 1000.0f) - rootmin_start) *
                  5000.0f;

  if (rootmin_start == rootmin_end) {
    rootmin_start -= epsilon;
    rootmin_end += epsilon;
  }

  madd_v3_v3v3fl(ray_start, ray_start, ray_normal, rootmin_start);
  madd_v3_v3v3fl(ray_end, ray_end, ray_normal_inv, rootmin_end);
}

/* -------------------------------------------------------------------- */

static bool nearest_to_ray_aabb_dist_sq(Node *node,
                                        const DistRayAABB_Precalc &dist_ray_to_aabb_precalc,
                                        const bool original)
{
  const float *bb_min, *bb_max;

  if (original) {
    /* BKE_pbvh_node_get_original_BB */
    bb_min = node->bounds_orig_.min;
    bb_max = node->bounds_orig_.max;
  }
  else {
    bb_min = node->bounds_.min;
    bb_max = node->bounds_.max;
  }

  float co_dummy[3], depth;
  node->tmin_ = dist_squared_ray_to_aabb_v3(
      &dist_ray_to_aabb_precalc, bb_min, bb_max, co_dummy, &depth);
  /* Ideally we would skip distances outside the range. */
  return depth > 0.0f;
}

void find_nearest_to_ray(Tree &pbvh,
                         const FunctionRef<void(Node &node, float *tmin)> fn,
                         const float3 &ray_start,
                         const float3 &ray_normal,
                         const bool original)
{
  const DistRayAABB_Precalc ray_dist_precalc = dist_squared_ray_to_aabb_v3_precalc(ray_start,
                                                                                   ray_normal);

  search_callback_occluded(
      pbvh,
      [&](Node &node) { return nearest_to_ray_aabb_dist_sq(&node, ray_dist_precalc, original); },
      fn);
}

static bool pbvh_faces_node_nearest_to_ray(const MeshNode &node,
                                           const Span<float3> node_positions,
                                           const Span<float3> vert_positions,
                                           const OffsetIndices<int> faces,
                                           const Span<int> corner_verts,
                                           const Span<int3> corner_tris,
                                           const Span<bool> hide_poly,
                                           const float3 &ray_start,
                                           const float3 &ray_normal,
                                           float *r_depth,
                                           float *dist_sq)
{
  const Span<int> face_indices = node.faces();

  bool hit = false;
  if (node_positions.is_empty()) {
    for (const int i : face_indices.index_range()) {
      const int face_i = face_indices[i];
      if (!hide_poly.is_empty() && hide_poly[face_i]) {
        continue;
      }

      for (const int tri_i : bke::mesh::face_triangles_range(faces, face_i)) {
        const int3 &corner_tri = corner_tris[tri_i];
        hit |= ray_face_nearest_tri(ray_start,
                                    ray_normal,
                                    vert_positions[corner_verts[corner_tri[0]]],
                                    vert_positions[corner_verts[corner_tri[1]]],
                                    vert_positions[corner_verts[corner_tri[2]]],
                                    r_depth,
                                    dist_sq);
      }
    }
  }
  else {
    const MeshNode::LocalVertMap &vert_map = node.vert_indices_;
    for (const int i : face_indices.index_range()) {
      const int face_i = face_indices[i];
      if (!hide_poly.is_empty() && hide_poly[face_i]) {
        continue;
      }

      for (const int tri_i : bke::mesh::face_triangles_range(faces, face_i)) {
        const int3 &corner_tri = corner_tris[tri_i];
        hit |= ray_face_nearest_tri(ray_start,
                                    ray_normal,
                                    node_positions[vert_map.index_of(corner_verts[corner_tri[0]])],
                                    node_positions[vert_map.index_of(corner_verts[corner_tri[1]])],
                                    node_positions[vert_map.index_of(corner_verts[corner_tri[2]])],
                                    r_depth,
                                    dist_sq);
      }
    }
  }

  return hit;
}

static bool pbvh_grids_node_nearest_to_ray(const SubdivCCG &subdiv_ccg,
                                           GridsNode &node,
                                           const Span<float3> node_positions,
                                           const float ray_start[3],
                                           const float ray_normal[3],
                                           float *r_depth,
                                           float *dist_sq)
{
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
  const Span<int> grids = node.grids();
  const int grid_size = key.grid_size;
  const BitGroupVector<> &grid_hidden = subdiv_ccg.grid_hidden;
  const Span<float3> positions = subdiv_ccg.positions;

  bool hit = false;
  if (node_positions.is_empty()) {
    for (const int grid : grids) {
      const Span<float3> grid_positions = positions.slice(bke::ccg::grid_range(key, grid));
      for (const short y : IndexRange(grid_size - 1)) {
        for (const short x : IndexRange(grid_size - 1)) {
          if (!grid_hidden.is_empty()) {
            if (paint_is_grid_face_hidden(grid_hidden[grid], grid_size, x, y)) {
              continue;
            }
          }
          hit |= ray_face_nearest_quad(
              ray_start,
              ray_normal,
              grid_positions[CCG_grid_xy_to_index(grid_size, x, y)],
              grid_positions[CCG_grid_xy_to_index(grid_size, x + 1, y)],
              grid_positions[CCG_grid_xy_to_index(grid_size, x + 1, y + 1)],
              grid_positions[CCG_grid_xy_to_index(grid_size, x, y + 1)],
              r_depth,
              dist_sq);
        }
      }
    }
  }
  else {
    for (const int i : grids.index_range()) {
      const int grid = grids[i];
      const Span<float3> grid_positions = node_positions.slice(bke::ccg::grid_range(key, i));
      for (const short y : IndexRange(grid_size - 1)) {
        for (const short x : IndexRange(grid_size - 1)) {
          if (!grid_hidden.is_empty()) {
            if (paint_is_grid_face_hidden(grid_hidden[grid], grid_size, x, y)) {
              continue;
            }
          }
          hit |= ray_face_nearest_quad(ray_start,
                                       ray_normal,
                                       grid_positions[y * grid_size + x],
                                       grid_positions[y * grid_size + x + 1],
                                       grid_positions[(y + 1) * grid_size + x + 1],
                                       grid_positions[(y + 1) * grid_size + x],
                                       r_depth,
                                       dist_sq);
        }
      }
    }
  }

  return hit;
}

bool find_nearest_to_ray_node(Tree &pbvh,
                              Node &node,
                              const Span<float3> node_positions,
                              bool use_origco,
                              const Span<float3> vert_positions,
                              const OffsetIndices<int> faces,
                              const Span<int> corner_verts,
                              const Span<int3> corner_tris,
                              const Span<bool> hide_poly,
                              const SubdivCCG *subdiv_ccg,
                              const float ray_start[3],
                              const float ray_normal[3],
                              float *depth,
                              float *dist_sq)
{
  if (node.flag_ & Node::FullyHidden) {
    return false;
  }
  switch (pbvh.type()) {
    case Type::Mesh:
      return pbvh_faces_node_nearest_to_ray(static_cast<MeshNode &>(node),
                                            node_positions,
                                            vert_positions,
                                            faces,
                                            corner_verts,
                                            corner_tris,
                                            hide_poly,
                                            ray_start,
                                            ray_normal,
                                            depth,
                                            dist_sq);
    case Type::Grids:
      return pbvh_grids_node_nearest_to_ray(*subdiv_ccg,
                                            static_cast<GridsNode &>(node),
                                            node_positions,
                                            ray_start,
                                            ray_normal,
                                            depth,
                                            dist_sq);
    case Type::BMesh:
      return bmesh_node_nearest_to_ray(
          static_cast<BMeshNode &>(node), ray_start, ray_normal, depth, dist_sq, use_origco);
  }
  BLI_assert_unreachable();
  return false;
}

enum class PlaneAABBIsect : int8_t {
  Inside,
  Outside,
  Intersect,
};

/* Adapted from:
 * http://www.gamedev.net/community/forums/topic.asp?topic_id=512123
 * Returns true if the AABB is at least partially within the frustum
 * (ok, not a real frustum), false otherwise.
 */
static PlaneAABBIsect test_frustum_aabb(const Bounds<float3> &bounds,
                                        const Span<float4> frustum_planes)
{
  PlaneAABBIsect ret = PlaneAABBIsect::Inside;

  for (const int i : frustum_planes.index_range()) {
    float vmin[3], vmax[3];

    for (int axis = 0; axis < 3; axis++) {
      if (frustum_planes[i][axis] < 0) {
        vmin[axis] = bounds.min[axis];
        vmax[axis] = bounds.max[axis];
      }
      else {
        vmin[axis] = bounds.max[axis];
        vmax[axis] = bounds.min[axis];
      }
    }

    if (dot_v3v3(frustum_planes[i], vmin) + frustum_planes[i][3] < 0) {
      return PlaneAABBIsect::Outside;
    }
    if (dot_v3v3(frustum_planes[i], vmax) + frustum_planes[i][3] <= 0) {
      ret = PlaneAABBIsect::Intersect;
    }
  }

  return ret;
}

bool node_frustum_contain_aabb(const Node &node, const Span<float4> frustum_planes)
{
  return test_frustum_aabb(node.bounds_, frustum_planes) != PlaneAABBIsect::Outside;
}

bool node_frustum_exclude_aabb(const Node &node, const Span<float4> frustum_planes)
{
  return test_frustum_aabb(node.bounds_, frustum_planes) != PlaneAABBIsect::Inside;
}

}  // namespace bke::pbvh

void BKE_pbvh_vert_coords_apply(bke::pbvh::Tree &pbvh, const Span<float3> vert_positions)
{
  using namespace blender::bke::pbvh;
  pbvh.tag_positions_changed(IndexRange(pbvh.nodes_num()));
  pbvh.update_bounds_mesh(vert_positions);
  store_bounds_orig(pbvh);
}

int BKE_pbvh_debug_draw_gen_get(bke::pbvh::Node &node)
{
  return node.debug_draw_gen_;
}

void BKE_pbvh_sync_visibility_from_verts(Object &object)
{
  using namespace blender::bke;
  const SculptSession &ss = *object.runtime->sculpt_session;
  switch (object::pbvh_get(object)->type()) {
    case bke::pbvh::Type::Mesh: {
      Mesh &mesh = *id_cast<Mesh *>(object.data);
      mesh_hide_vert_flush(mesh);
      break;
    }
    case bke::pbvh::Type::BMesh: {
      BMesh &bm = *ss.bm;
      BMIter iter;
      BMVert *v;
      BMEdge *e;
      BMFace *f;

      BM_ITER_MESH (f, &iter, &bm, BM_FACES_OF_MESH) {
        BM_elem_flag_disable(f, BM_ELEM_HIDDEN);
      }

      BM_ITER_MESH (e, &iter, &bm, BM_EDGES_OF_MESH) {
        BM_elem_flag_disable(e, BM_ELEM_HIDDEN);
      }

      BM_ITER_MESH (v, &iter, &bm, BM_VERTS_OF_MESH) {
        if (!BM_elem_flag_test(v, BM_ELEM_HIDDEN)) {
          continue;
        }
        BMIter iter_l;
        BMLoop *l;

        BM_ITER_ELEM (l, &iter_l, v, BM_LOOPS_OF_VERT) {
          BM_elem_flag_enable(l->e, BM_ELEM_HIDDEN);
          BM_elem_flag_enable(l->f, BM_ELEM_HIDDEN);
        }
      }
      break;
    }
    case bke::pbvh::Type::Grids: {
      Mesh &mesh = *id_cast<Mesh *>(object.data);
      const SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;
      const BitGroupVector<> &grid_hidden = subdiv_ccg.grid_hidden;
      const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
      const OffsetIndices faces = mesh.faces();

      IndexMaskMemory memory;
      const IndexMask hidden_faces =
          !grid_hidden.is_empty() ?
              IndexMask::from_predicate(
                  faces.index_range(),
                  memory,
                  [&](const int i) {
                    const IndexRange face = faces[i];
                    return std::any_of(face.begin(), face.end(), [&](const int corner) {
                      return grid_hidden[corner][key.grid_area - 1];
                    });
                  },
                  exec_mode::grain_size(1024)) :
              IndexMask();

      MutableAttributeAccessor attributes = mesh.attributes_for_write();
      if (hidden_faces.is_empty()) {
        attributes.remove(".hide_poly");
      }
      else {
        SpanAttributeWriter<bool> hide_poly = attributes.lookup_or_add_for_write_span<bool>(
            ".hide_poly", AttrDomain::Face, AttributeInitConstruct());
        hide_poly.span.fill(false);
        index_mask::masked_fill(hide_poly.span, true, hidden_faces);
        hide_poly.finish();
      }

      mesh_hide_face_flush(mesh);
      break;
    }
  }
}

namespace bke::pbvh {

IndexMask all_leaf_nodes(const Tree &pbvh, IndexMaskMemory &memory)
{
  return std::visit(
      [&](const auto &nodes) {
        return IndexMask::from_predicate(nodes.index_range(), memory, [&](const int i) {
          return (nodes[i].flag_ & Node::Leaf) != 0;
        });
      },
      pbvh.nodes_);
}

static Vector<Node *> search_gather(Tree &pbvh,
                                    const FunctionRef<bool(Node &)> scb,
                                    Node::Flags leaf_flag)
{
  if (tree_is_empty(pbvh)) {
    return {};
  }

  PBVHIter iter;
  Vector<Node *> nodes;

  pbvh_iter_begin(&iter, pbvh, scb);

  Node *node;
  while ((node = pbvh_iter_next(&iter, leaf_flag))) {
    if (node->flag_ & leaf_flag) {
      nodes.append(node);
    }
  }

  return nodes;
}

IndexMask search_nodes(const Tree &pbvh,
                       IndexMaskMemory &memory,
                       FunctionRef<bool(const Node &)> filter_fn)
{
  Vector<Node *> nodes = search_gather(
      const_cast<Tree &>(pbvh), [&](Node &node) { return filter_fn(node); }, Node::Leaf);
  Array<int> indices(nodes.size());
  std::visit(
      [&](const auto &pbvh_nodes) {
        using VectorT = std::decay_t<decltype(pbvh_nodes)>;
        for (const int i : nodes.index_range()) {
          indices[i] = static_cast<typename VectorT::value_type *>(nodes[i]) - pbvh_nodes.data();
        }
      },
      pbvh.nodes_);
  std::ranges::sort(indices);
  return IndexMask::from_indices(indices.as_span(), memory);
}

}  // namespace bke::pbvh
}  // namespace blender
