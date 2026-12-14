/* SPDX-FileCopyrightText: 2020 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup edsculpt
 */
#include "sculpt_face_set.hh"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <queue>
#include <memory>
#include <vector>
#include "sculpt_facesets_edit_math_rc10.hh"

#include "MEM_guardedalloc.h"

#include "BLI_array.hh"
#include "BLI_array_utils.hh"
#include "BLI_bit_vector.hh"
#include "BLI_bit_span_ops.hh"
#include "BLI_enumerable_thread_specific.hh"
#include "BLI_function_ref.hh"
#include "BLI_hash.h"
#include "BLI_math_matrix.h"
#include "BLI_math_matrix.hh"
#include <map>

#include "BLI_map.hh"
#include "BLI_math_vector.h"
#include "BLI_math_vector.hh"
#include "BLI_math_vector_types.hh"
#include "BLI_span.hh"
#include "BLI_task.hh"
#include "BLI_vector.hh"

#include "BLT_translation.hh"

#include "DNA_customdata_types.h"
#include "DNA_modifier_types.h"
#include "DNA_mesh_types.h"
#include "DNA_userdef_types.h"
#include "DNA_view3d_types.h"
#include "DNA_object_types.h"
#include "DNA_scene_types.h"
#include "DNA_screen_types.h"

#include "BKE_attribute.hh"
#include "BKE_ccg.hh"
#include "BKE_context.hh"
#include "BKE_customdata.hh"
#include "BKE_layer.hh"
#include "BKE_mesh.hh"
#include "BKE_mesh_types.hh"
#include "BKE_modifier.hh"
#include "BKE_sculpt_facesets_rc1.hh"
#include "BKE_sculpt_facesets_quad_domain_v18.hh"
#include "BKE_sculpt_facesets_visibility_rc2.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BKE_mesh_fair.hh"
#include "BKE_lib_id.hh"
#include "BKE_mesh_mapping.hh"
#include "BKE_multires.hh"
#include "BKE_report.hh"
#include "BKE_object.hh"
#include "BKE_object_types.hh"
#include "BKE_paint.hh"
#include "BKE_paint_bvh.hh"
#include "BKE_paint_types.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_ccg.hh"

#include "DEG_depsgraph.hh"
#include "DEG_depsgraph_build.hh"

#include "WM_api.hh"
#include "WM_types.hh"

#include "ED_sculpt.hh"
#include "ED_screen.hh"
#include "ED_object.hh"
#include "ED_undo.hh"

#include "mesh_brush_common.hh"
#include "paint_hide.hh"
#include "sculpt_boundary.hh"
#include "sculpt_gesture.hh"
#include "sculpt_intern.hh"
#include "sculpt_islands.hh"
#include "sculpt_undo.hh"

#include "RNA_access.hh"
#include "RNA_define.hh"
#include "RNA_prototypes.hh"

#include "bmesh.hh"

namespace blender::ed::sculpt_paint::face_set {

/* MULTIRES_FACESETS_DRAW_V01: base-only tools must not silently overwrite or
 * ignore the retained HR groups. HR isolation/masking are a separate stage. */
static bool rc10_tools_enabled();
static bool rc10_master_valid(const Object &object);

static bool base_face_sets_poll(bContext *C)
{
  if (!sculpt_mode_poll(C)) {
    return false;
  }
  const Object *object = CTX_data_active_object(C);
  const SculptSession *ss = object ? object->runtime->sculpt_session : nullptr;
  const auto *rc10_mmd=object ? bke::facesets_visibility_rc2::modifier(*object) : nullptr;
  if (rc10_tools_enabled() && rc10_mmd && rc10_mmd->sculpt_face_set_grids) {
    CTX_wm_operator_poll_msg_set(C,"This tool uses base faces and has no HR Face Set implementation yet");
    return false;
  }
  if (bke::multires_layers::faceset_high_resolution_enabled() && ss &&
      ss->multires_modifier && ss->multires_modifier->sculpt_face_set_grids)
  {
    CTX_wm_operator_poll_msg_set(C,
        "HR Face Sets V01 supports Draw Face Sets and Multires Face Sets from Base; "
        "this tool still uses base faces");
    return false;
  }
  return true;
}

static bool base_face_sets_poll_view3d(bContext *C)
{
  return sculpt_mode_poll_view3d(C) && base_face_sets_poll(C);
}

/* -------------------------------------------------------------------- */
/** \name Public API
 * \{ */

int find_next_available_id(const Mesh &mesh)
{
  const bke::AttributeAccessor attributes = mesh.attributes();
  const VArraySpan<int> face_sets = *attributes.lookup<int>(".sculpt_face_set",
                                                            bke::AttrDomain::Face);
  const int max = threading::parallel_reduce(
      face_sets.index_range(),
      4096,
      1,
      [&](const IndexRange range, int max) {
        for (const int id : face_sets.slice(range)) {
          max = std::max(max, id);
        }
        return max;
      },
      [](const int a, const int b) { return std::max(a, b); });
  return max == INT_MAX ? 0 : max + 1;
}

int find_next_available_id(Object &object)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  switch (bke::object::pbvh_get(object)->type()) {
    case bke::pbvh::Type::Mesh:
    case bke::pbvh::Type::Grids: {
      Mesh &mesh = *id_cast<Mesh *>(object.data);
      return find_next_available_id(mesh);
    }
    case bke::pbvh::Type::BMesh: {
      BMesh &bm = *ss.bm;
      const int cd_offset = CustomData_get_offset_named(
          &bm.pdata, CD_PROP_INT32, ".sculpt_face_set");
      if (cd_offset == -1) {
        /* Default face set ID is 1, so the next available id should never be 1 */
        return 2;
      }
      int next_face_set = 1;
      BMIter iter;
      BMFace *f;
      BM_ITER_MESH (f, &iter, &bm, BM_FACES_OF_MESH) {
        const int fset = *static_cast<const int *>(POINTER_OFFSET(f->head.data, cd_offset));
        next_face_set = std::max(next_face_set, fset);
      }

      return next_face_set == INT_MAX ? 0 : next_face_set + 1;
    }
  }
  BLI_assert_unreachable();
  return 0;
}

void initialize_none_to_id(Mesh *mesh, const int new_id)
{
  bke::MutableAttributeAccessor attributes = mesh->attributes_for_write();
  bke::SpanAttributeWriter<int> face_sets = attributes.lookup_for_write_span<int>(
      ".sculpt_face_set");
  if (!face_sets) {
    return;
  }

  for (const int i : face_sets.span.index_range()) {
    if (face_sets.span[i] == face_set_none_id) {
      face_sets.span[i] = new_id;
    }
  }
  face_sets.finish();
}

int active_update_and_get(bContext *C, Object &ob, const float mval[2])
{
  if (!ob.runtime->sculpt_session) {
    return face_set_none_id;
  }

  if (!cursor_geometry_info_update(C, mval, false)) {
    return face_set_none_id;
  }

  return active_face_set_get(ob);
}

bool create_face_sets_mesh(Object &object)
{
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  bke::MutableAttributeAccessor attributes = mesh.attributes_for_write();
  if (attributes.contains(".sculpt_face_set")) {
    return false;
  }
  attributes.add<int>(".sculpt_face_set", bke::AttrDomain::Face, bke::AttributeInitValue(1));
  mesh.face_sets_color_default = 1;
  return true;
}

bke::SpanAttributeWriter<int> ensure_face_sets_mesh(Mesh &mesh)
{
  bke::MutableAttributeAccessor attributes = mesh.attributes_for_write();
  if (!attributes.contains(".sculpt_face_set")) {
    attributes.add<int>(".sculpt_face_set", bke::AttrDomain::Face, bke::AttributeInitValue(1));
    mesh.face_sets_color_default = 1;
  }
  return attributes.lookup_or_add_for_write_span<int>(".sculpt_face_set", bke::AttrDomain::Face);
}

int ensure_face_sets_bmesh(Object &object)
{
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  SculptSession &ss = *object.runtime->sculpt_session;
  BMesh &bm = *ss.bm;
  if (!CustomData_has_layer_named(&bm.pdata, CD_PROP_INT32, ".sculpt_face_set")) {
    BM_data_layer_add_named(&bm, &bm.pdata, CD_PROP_INT32, ".sculpt_face_set");
    const int offset = CustomData_get_offset_named(&bm.pdata, CD_PROP_INT32, ".sculpt_face_set");
    if (offset == -1) {
      return -1;
    }
    BMIter iter;
    BMFace *face;
    BM_ITER_MESH (face, &iter, &bm, BM_FACES_OF_MESH) {
      BM_ELEM_CD_SET_INT(face, offset, 1);
    }
    mesh.face_sets_color_default = 1;
    return offset;
  }
  return CustomData_get_offset_named(&bm.pdata, CD_PROP_INT32, ".sculpt_face_set");
}

Array<int> duplicate_face_sets(const Mesh &mesh)
{
  const bke::AttributeAccessor attributes = mesh.attributes();
  const VArray<int> attribute = *attributes.lookup_or_default(
      ".sculpt_face_set", bke::AttrDomain::Face, 0);
  Array<int> face_sets(attribute.size());
  array_utils::copy(attribute, face_sets.as_mutable_span());
  return face_sets;
}

void filter_verts_with_unique_face_sets_mesh(const GroupedSpan<int> vert_to_face_map,
                                             const Span<int> face_sets,
                                             const bool unique,
                                             const Span<int> verts,
                                             const MutableSpan<float> factors)
{
  PRF_scope(ProfileCategory::Editor);
  BLI_assert(verts.size() == factors.size());

  for (const int i : verts.index_range()) {
    if (unique == face_set::vert_has_unique_face_set(vert_to_face_map, face_sets, verts[i])) {
      factors[i] = 0.0f;
    }
  }
}

void filter_verts_with_unique_face_sets_grids(const OffsetIndices<int> faces,
                                              const Span<int> corner_verts,
                                              const GroupedSpan<int> vert_to_face_map,
                                              const Span<int> face_sets,
                                              const SubdivCCG &subdiv_ccg,
                                              const bool unique,
                                              const Span<int> grids,
                                              const MutableSpan<float> factors)
{
  PRF_scope(ProfileCategory::Editor);
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
  BLI_assert(grids.size() * key.grid_area == factors.size());

  for (const int i : grids.index_range()) {
    const int node_start = i * key.grid_area;
    for (const int y : IndexRange(key.grid_size)) {
      for (const int x : IndexRange(key.grid_size)) {
        const int offset = CCG_grid_xy_to_index(key.grid_size, x, y);
        const int node_vert = node_start + offset;
        if (factors[node_vert] == 0.0f) {
          continue;
        }

        SubdivCCGCoord coord{};
        coord.grid_index = grids[i];
        coord.x = x;
        coord.y = y;
        if (unique == face_set::vert_has_unique_face_set(
                          faces, corner_verts, vert_to_face_map, face_sets, subdiv_ccg, coord))
        {
          factors[node_vert] = 0.0f;
        }
      }
    }
  }
}

void filter_verts_with_unique_face_sets_bmesh(int face_set_offset,
                                              const bool unique,
                                              const Set<BMVert *, 0> &verts,
                                              const MutableSpan<float> factors)
{
  PRF_scope(ProfileCategory::Editor);
  BLI_assert(verts.size() == factors.size());

  int i = 0;
  for (const BMVert *vert : verts) {
    if (unique == face_set::vert_has_unique_face_set(face_set_offset, *vert)) {
      factors[i] = 0.0f;
    }
    i++;
  }
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Global Mesh Operators
 * Operators that work on the mesh as a whole.
 * \{ */

static void face_sets_update(const Depsgraph &depsgraph,
                             Object &object,
                             const IndexMask &node_mask,
                             const FunctionRef<void(Span<int>, MutableSpan<int>)> calc_face_sets)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);

  bke::SpanAttributeWriter<int> face_sets = ensure_face_sets_mesh(*id_cast<Mesh *>(object.data));

  struct TLS {
    Vector<int> face_indices;
    Vector<int> new_face_sets;
  };

  Array<bool> node_changed(pbvh.nodes_num(), false);

  threading::EnumerableThreadSpecific<TLS> all_tls;
  if (pbvh.type() == bke::pbvh::Type::Mesh) {
    MutableSpan<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
    node_mask.foreach_index(
        [&](const int i) {
          TLS &tls = all_tls.local();
          const Span<int> faces = nodes[i].faces();

          tls.new_face_sets.resize(faces.size());
          MutableSpan<int> new_face_sets = tls.new_face_sets;
          gather_data_mesh(face_sets.span.as_span(), faces, new_face_sets);
          calc_face_sets(faces, new_face_sets);
          if (array_utils::indexed_data_equal<int>(face_sets.span, faces, new_face_sets)) {
            return;
          }

          undo::push_node(depsgraph, object, &nodes[i], undo::Type::FaceSet);
          scatter_data_mesh(new_face_sets.as_span(), faces, face_sets.span);
          node_changed[i] = true;
        },
        exec_mode::grain_size(1));
  }
  else if (pbvh.type() == bke::pbvh::Type::Grids) {
    MutableSpan<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
    node_mask.foreach_index(
        [&](const int i) {
          TLS &tls = all_tls.local();
          const Span<int> faces = bke::pbvh::node_face_indices_calc_grids(
              *ss.subdiv_ccg, nodes[i], tls.face_indices);

          tls.new_face_sets.resize(faces.size());
          MutableSpan<int> new_face_sets = tls.new_face_sets;
          gather_data_mesh(face_sets.span.as_span(), faces, new_face_sets);
          calc_face_sets(faces, new_face_sets);
          if (array_utils::indexed_data_equal<int>(face_sets.span, faces, new_face_sets)) {
            return;
          }

          undo::push_node(depsgraph, object, &nodes[i], undo::Type::FaceSet);
          scatter_data_mesh(new_face_sets.as_span(), faces, face_sets.span);
          node_changed[i] = true;
        },
        exec_mode::grain_size(1));
  }

  IndexMaskMemory memory;
  pbvh.tag_face_sets_changed(IndexMask::from_bools(node_changed, memory));
  face_sets.finish();
}

enum class CreateMode {
  Masked = 0,
  Visible = 1,
  All = 2,
  Selection = 3,
};

static void clear_face_sets(const Depsgraph &depsgraph, Object &object, const IndexMask &node_mask)
{
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  bke::MutableAttributeAccessor attributes = mesh.attributes_for_write();
  if (!attributes.contains(".sculpt_face_set")) {
    return;
  }
  SculptSession &ss = *object.runtime->sculpt_session;
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);

  Array<bool> node_changed(pbvh.nodes_num(), false);

  const int default_face_set = mesh.face_sets_color_default;
  const VArraySpan face_sets = *attributes.lookup<int>(".sculpt_face_set", bke::AttrDomain::Face);
  if (pbvh.type() == bke::pbvh::Type::Mesh) {
    MutableSpan<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
    node_mask.foreach_index(
        [&](const int i) {
          const Span<int> faces = nodes[i].faces();
          if (std::any_of(faces.begin(), faces.end(), [&](const int face) {
                return face_sets[face] != default_face_set;
              }))
          {
            undo::push_node(depsgraph, object, &nodes[i], undo::Type::FaceSet);
            node_changed[i] = true;
          }
        },
        exec_mode::grain_size(1));
  }
  else if (pbvh.type() == bke::pbvh::Type::Grids) {
    threading::EnumerableThreadSpecific<Vector<int>> all_face_indices;
    MutableSpan<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
    node_mask.foreach_index(
        [&](const int i) {
          Vector<int> &face_indices = all_face_indices.local();
          const Span<int> faces = bke::pbvh::node_face_indices_calc_grids(
              *ss.subdiv_ccg, nodes[i], face_indices);
          if (std::any_of(faces.begin(), faces.end(), [&](const int face) {
                return face_sets[face] != default_face_set;
              }))
          {
            undo::push_node(depsgraph, object, &nodes[i], undo::Type::FaceSet);
            node_changed[i] = true;
          }
        },
        exec_mode::grain_size(1));
  }
  IndexMaskMemory memory;
  pbvh.tag_face_sets_changed(IndexMask::from_bools(node_changed, memory));
  attributes.remove(".sculpt_face_set");
}

/* FS17A: use the same retained categorical writer and node Undo as Draw
 * Face Sets. No coarse-face assignment or full-domain temporary ID arrays. */
static bool hr_tools_have_master(const Object &object);
static bool hr_tools_valid(const Object &object);

static bool hr_create_poll(bContext *C)
{
  if (!sculpt_mode_poll(C)) { return false; }
  const Object &object = *CTX_data_active_object(C);
  const auto *ss = object.runtime->sculpt_session;
  const auto *tree = bke::object::pbvh_get(object);
  return (!rc10_tools_enabled() && hr_tools_have_master(object) && ss && ss->subdiv_ccg &&
          tree && tree->type() == bke::pbvh::Type::Grids) || base_face_sets_poll(C);
}

static wmOperatorStatus hr_create_region(bContext *C, wmOperator *op, const CreateMode mode)
{
  if (mode != CreateMode::Masked && mode != CreateMode::Visible) {
    BKE_report(op->reports, RPT_ERROR, "HR Create currently supports Masked and Visible only");
    return OPERATOR_CANCELLED;
  }
  Object &object = *CTX_data_active_object(C);
  Depsgraph &depsgraph = *CTX_data_ensure_evaluated_depsgraph(C);
  BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);
  if (!hr_tools_valid(object)) {
    BKE_report(op->reports, RPT_ERROR, "Invalid HR Face Set master");
    return OPERATOR_CANCELLED;
  }
  SculptSession &ss = *object.runtime->sculpt_session;
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  if (ss.cache || ss.filter_cache || mesh.id.us != 1 || mesh.id.lib || object.id.lib ||
      !(U.uiflag & USER_GLOBALUNDO) || U.undosteps <= 0) {
    BKE_report(op->reports, RPT_ERROR, "Use a local single-user mesh and Global Undo; finish the stroke first");
    return OPERATOR_CANCELLED;
  }
  SubdivCCG &ccg = *ss.subdiv_ccg;
  MultiresModifierData &mmd = *ss.multires_modifier;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  const int master_side = (1 << (mmd.sculpt_face_set_level - 1)) + 1;
  if (key.level != mmd.sculpt_face_set_level || key.level != mmd.totlvl) {
    BKE_report(op->reports, RPT_ERROR, "Use the retained highest Sculpt Level for HR Create V17");
    return OPERATOR_CANCELLED;
  }
  if (key.grid_size < 2 || key.grid_size != master_side ||
      (!ccg.grid_hidden.is_empty() &&
       (ccg.grid_hidden.size() != ccg.grids_num ||
        ccg.grid_hidden.group_size() != key.grid_area)) ||
      (mode == CreateMode::Masked &&
       ccg.masks.size() != int64_t(ccg.grids_num) * key.grid_area)) {
    BKE_report(op->reports, RPT_ERROR, "Invalid HR layout or no sculpt mask");
    return OPERATOR_CANCELLED;
  }
  const int id = bke::multires_layers::faceset_next_available_id(mmd, find_next_available_id(mesh));
  if (id <= 0) { return OPERATOR_CANCELLED; }
  auto &tree = *bke::object::pbvh_get(object);
  MutableSpan<bke::pbvh::GridsNode> leaves = tree.nodes<bke::pbvh::GridsNode>();
  IndexMaskMemory memory;
  const IndexMask nodes = bke::pbvh::all_leaf_nodes(tree, memory);
  Array<bool> changed(tree.nodes_num(), false);
  const auto selected = [&](const int grid, const int i) {
    return (ccg.grid_hidden.is_empty() || !ccg.grid_hidden[grid][i]) &&
           (mode == CreateMode::Visible ||
            ccg.masks[int64_t(grid) * key.grid_area + i] > 0.5f);
  };
  /* Reject empty selections before Undo allocation. */
  const IndexMask affected = IndexMask::from_predicate(
      nodes, memory, [&](const int node) {
        for (const int grid : leaves[node].grids()) {
          for (const int i : IndexRange(key.grid_area)) {
            if (selected(grid, i)) { return true; }
          }
        }
        return false;
      }, exec_mode::grain_size(1));
  if (affected.is_empty()) {
    BKE_report(op->reports, RPT_INFO, "No visible samples selected");
    return OPERATOR_CANCELLED;
  }
  /* Snapshot the complete affected node set before any worker changes the
   * master. This also keeps all Undo allocation ahead of publication. */
  int64_t undo_grids = 0;
  affected.foreach_index([&](const int node) { undo_grids += leaves[node].grids().size(); });
  constexpr int64_t budget = int64_t(512) * 1024 * 1024;
  if (undo_grids * int64_t(key.grid_area) * sizeof(int) > budget) {
    BKE_report(op->reports, RPT_ERROR, "HR Create estimated Undo budget exceeded");
    return OPERATOR_CANCELLED;
  }
  undo::push_begin(*CTX_data_scene(C), object, op);
  undo::push_nodes(depsgraph, object, affected, undo::Type::FaceSet);
  id_cast<Mesh *>(object.data)->runtime->multires_master_writes.before_face_set_write();
  threading::EnumerableThreadSpecific<Vector<float>> scratch;
  affected.foreach_index([&](const int node) {
    Vector<float> &factors = scratch.local();
    factors.resize(key.grid_area);
    for (const int grid : leaves[node].grids()) {
      bool any = false;
      for (const int i : IndexRange(key.grid_area)) {
        const bool keep = selected(grid, i);
        factors[i] = keep ? 1.0f : 0.0f;
        any |= keep;
      }
      if (any) {
        changed[node] = bke::multires_layers::faceset_paint_grid(
            mmd, grid, key.grid_size, factors.as_span(), 0.5f, id) || changed[node];
      }
    }
  }, exec_mode::grain_size(1));
  tree.tag_face_sets_changed(IndexMask::from_bools(changed, memory));
  undo::push_end(object);
  if (auto *current_tree = bke::object::pbvh_get(object);
      current_tree == &tree && current_tree->nodes_num() == changed.size()) {
    current_tree->tag_face_sets_changed(IndexMask::from_bools(changed, memory));
  }
  WM_event_add_notifier(C, NC_OBJECT | ND_DRAW, &object);
  WM_event_add_notifier(C, NC_SPACE | ND_SPACE_VIEW3D, nullptr);
  ed::sculpt_paint::face_set_overlay_check(*C, *op);
  BKE_reportf(op->reports, RPT_INFO, "Created HR Face Set %d", id);
  return OPERATOR_FINISHED;
}

static wmOperatorStatus create_op_exec(bContext *C, wmOperator *op)
{
  const Scene &scene = *CTX_data_scene(C);
  Object &object = *CTX_data_active_object(C);
  if (!multires_sculpt_writer_entry_admitted(object)) {
    BKE_report(op->reports, RPT_ERROR, "Multires writer busy or recovery required");
    return OPERATOR_CANCELLED;
  }
  Depsgraph &depsgraph = *CTX_data_depsgraph_pointer(C);

  const CreateMode mode = CreateMode(RNA_enum_get(op->ptr, "mode"));
  if (!rc10_tools_enabled() && hr_tools_have_master(object)) {
    return hr_create_region(C, op, mode);
  }
  if (!base_face_sets_poll(C)) { return OPERATOR_CANCELLED; }

  const View3D *v3d = CTX_wm_view3d(C);
  const Base *base = CTX_data_active_base(C);
  if (!BKE_base_is_visible(v3d, base)) {
    return OPERATOR_CANCELLED;
  }

  ed::sculpt_paint::face_set_overlay_check(*C, *op);

  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  if (pbvh.type() == bke::pbvh::Type::BMesh) {
    /* Dyntopo not supported. */
    return OPERATOR_CANCELLED;
  }

  Mesh &mesh = *id_cast<Mesh *>(object.data);
  const bke::AttributeAccessor attributes = mesh.attributes();

  BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);

  const int next_face_set = find_next_available_id(object);
  if (next_face_set <= 0) {
    BKE_report(op->reports, RPT_ERROR, "No unused Face Set ID is available");
    return OPERATOR_CANCELLED;
  }
  undo::push_begin(scene, object, op);

  IndexMaskMemory memory;
  const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);
  switch (mode) {
    case CreateMode::Masked: {
      if (pbvh.type() == bke::pbvh::Type::Mesh) {
        const OffsetIndices faces = mesh.faces();
        const Span<int> corner_verts = mesh.corner_verts();
        const VArraySpan<bool> hide_poly = *attributes.lookup<bool>(".hide_poly",
                                                                    bke::AttrDomain::Face);
        const VArraySpan<float> mask = *attributes.lookup<float>(".sculpt_mask",
                                                                 bke::AttrDomain::Point);
        if (!mask.is_empty()) {
          face_sets_update(depsgraph,
                           object,
                           node_mask,
                           [&](const Span<int> indices, MutableSpan<int> face_sets) {
                             for (const int i : indices.index_range()) {
                               if (!hide_poly.is_empty() && hide_poly[indices[i]]) {
                                 continue;
                               }
                               const Span<int> face_verts = corner_verts.slice(faces[indices[i]]);
                               if (!std::any_of(face_verts.begin(),
                                                face_verts.end(),
                                                [&](const int vert) { return mask[vert] > 0.5f; }))
                               {
                                 continue;
                               }
                               face_sets[i] = next_face_set;
                             }
                           });
        }
      }
      else if (pbvh.type() == bke::pbvh::Type::Grids) {
        const OffsetIndices<int> faces = mesh.faces();
        const SculptSession &ss = *object.runtime->sculpt_session;
        const SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;
        const int grid_area = subdiv_ccg.grid_area;
        const VArraySpan<bool> hide_poly = *attributes.lookup<bool>(".hide_poly",
                                                                    bke::AttrDomain::Face);
        const Span<float> masks = subdiv_ccg.masks;
        if (!masks.is_empty()) {
          face_sets_update(depsgraph,
                           object,
                           node_mask,
                           [&](const Span<int> indices, MutableSpan<int> face_sets) {
                             for (const int i : indices.index_range()) {
                               if (!hide_poly.is_empty() && hide_poly[indices[i]]) {
                                 continue;
                               }

                               const Span<float> face_masks = masks.slice(
                                   bke::ccg::face_range(faces, grid_area, indices[i]));
                               if (!std::any_of(face_masks.begin(),
                                                face_masks.end(),
                                                [&](const float mask) { return mask > 0.5f; }))
                               {
                                 continue;
                               }
                               face_sets[i] = next_face_set;
                             }
                           });
        }
      }
      break;
    }
    case CreateMode::Visible: {
      const VArray<bool> hide_poly = *attributes.lookup<bool>(".hide_poly", bke::AttrDomain::Face);
      switch (array_utils::booleans_mix_calc(hide_poly)) {
        case array_utils::BooleanMix::None:
        case array_utils::BooleanMix::AllTrue:
        case array_utils::BooleanMix::AllFalse:
          /* If all vertices in the sculpt are visible, remove face sets and update the default
           * color. This way the new face set will be white, and it is a quick way of disabling all
           * face sets and the performance hit of rendering the overlay. */
          clear_face_sets(depsgraph, object, node_mask);
          break;
        case array_utils::BooleanMix::Mixed:
          const VArraySpan<bool> hide_poly_span(hide_poly);
          face_sets_update(depsgraph,
                           object,
                           node_mask,
                           [&](const Span<int> indices, MutableSpan<int> face_sets) {
                             for (const int i : indices.index_range()) {
                               if (!hide_poly_span[indices[i]]) {
                                 face_sets[i] = next_face_set;
                               }
                             }
                           });
          break;
      }
      break;
    }
    case CreateMode::All: {
      face_sets_update(depsgraph,
                       object,
                       node_mask,
                       [&](const Span<int> /*indices*/, MutableSpan<int> face_sets) {
                         face_sets.fill(next_face_set);
                       });
      break;
    }
    case CreateMode::Selection: {
      const VArraySpan<bool> select_poly = *attributes.lookup_or_default<bool>(
          ".select_poly", bke::AttrDomain::Face, false);
      const VArraySpan<bool> hide_poly = *attributes.lookup<bool>(".hide_poly",
                                                                  bke::AttrDomain::Face);

      face_sets_update(
          depsgraph, object, node_mask, [&](const Span<int> indices, MutableSpan<int> face_sets) {
            for (const int i : indices.index_range()) {
              if (select_poly[indices[i]]) {
                if (!hide_poly.is_empty() && hide_poly[indices[i]]) {
                  continue;
                }
                face_sets[i] = next_face_set;
              }
            }
          });

      break;
    }
  }

  undo::push_end(object);

  tag_update_overlays(C);

  return OPERATOR_FINISHED;
}

void SCULPT_OT_face_sets_create(wmOperatorType *ot)
{
  ot->name = "Create Face Set";
  ot->idname = "SCULPT_OT_face_sets_create";
  ot->description = "Create a new face set";

  ot->exec = create_op_exec;
  ot->poll = hr_create_poll;

  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  static EnumPropertyItem modes[] = {
      {int(CreateMode::Masked),
       "MASKED",
       0,
       "Face Set from Masked",
       "Create a new face set from the masked faces"},
      {int(CreateMode::Visible),
       "VISIBLE",
       0,
       "Face Set from Visible",
       "Create a new face set from the visible vertices"},
      {int(CreateMode::All),
       "ALL",
       0,
       "Face Set Full Mesh",
       "Create a unique face set with all faces in the sculpt"},
      {int(CreateMode::Selection),
       "SELECTION",
       0,
       "Face Set from Edit Mode Selection",
       "Create a face set corresponding to the Edit Mode face selection"},
      {0, nullptr, 0, nullptr, nullptr},
  };
  RNA_def_enum(ot->srna, "mode", modes, int(CreateMode::Masked), "Mode", "");
}

enum class InitMode {
  LooseParts = 0,
  Materials = 1,
  Normals = 2,
  UVSeams = 3,
  Creases = 4,
  SharpEdges = 5,
  BevelWeight = 6,
  FaceSetBoundaries = 8,
};

using FaceSetsFloodFillFn = FunctionRef<bool(int from_face, int edge, int to_face)>;

static void init_flood_fill(Object &ob, const FaceSetsFloodFillFn &test_fn)
{
  SculptSession &ss = *ob.runtime->sculpt_session;
  Mesh *mesh = id_cast<Mesh *>(ob.data);

  BitVector<> visited_faces(mesh->faces_num, false);

  bke::SpanAttributeWriter<int> face_sets = ensure_face_sets_mesh(*mesh);

  const Span<int2> edges = mesh->edges();
  const OffsetIndices faces = mesh->faces();
  const Span<int> corner_edges = mesh->corner_edges();

  if (ss.edge_to_face_map.is_empty()) {
    ss.edge_to_face_map = bke::mesh::build_edge_to_face_map(
        faces, corner_edges, edges.size(), ss.edge_to_face_offsets, ss.edge_to_face_indices);
  }

  const bke::AttributeAccessor attributes = mesh->attributes();
  const VArraySpan<bool> hide_poly = *attributes.lookup<bool>(".hide_poly", bke::AttrDomain::Face);
  const Set<int> hidden_face_sets = gather_hidden_face_sets(hide_poly, face_sets.span);

  int next_face_set = 1;

  for (const int i : faces.index_range()) {
    if (!hide_poly.is_empty() && hide_poly[i]) {
      continue;
    }
    if (visited_faces[i]) {
      continue;
    }
    std::queue<int> queue;

    while (hidden_face_sets.contains(next_face_set)) {
      next_face_set += 1;
    }
    face_sets.span[i] = next_face_set;
    visited_faces[i].set(true);
    queue.push(i);

    while (!queue.empty()) {
      const int face_i = queue.front();
      queue.pop();

      for (const int edge_i : corner_edges.slice(faces[face_i])) {
        for (const int neighbor_i : ss.edge_to_face_map[edge_i]) {
          if (neighbor_i == face_i) {
            continue;
          }
          if (visited_faces[neighbor_i]) {
            continue;
          }
          if (!hide_poly.is_empty() && hide_poly[neighbor_i]) {
            continue;
          }
          if (!test_fn(face_i, edge_i, neighbor_i)) {
            continue;
          }

          face_sets.span[neighbor_i] = next_face_set;
          visited_faces[neighbor_i].set(true);
          queue.push(neighbor_i);
        }
      }
    }

    next_face_set += 1;
  }

  face_sets.finish();
}

Set<int> gather_hidden_face_sets(const Span<bool> hide_poly, const Span<int> face_sets)
{
  if (hide_poly.is_empty()) {
    return {};
  }

  Set<int> hidden_face_sets;
  for (const int i : hide_poly.index_range()) {
    if (hide_poly[i]) {
      hidden_face_sets.add(face_sets[i]);
    }
  }

  return hidden_face_sets;
}

/* FS17D: classify base-face regions by native material/topology attributes,
 * then assign fresh categorical IDs only to visible HR samples. Fine HR
 * boundary and curvature classification require a separate algorithm. */
static wmOperatorStatus hr_init_v17(bContext *C, wmOperator *op, const InitMode mode)
{
  Object &object = *CTX_data_active_object(C);
  Depsgraph &depsgraph = *CTX_data_ensure_evaluated_depsgraph(C);
  BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);
  if (!hr_tools_valid(object)) {
    BKE_report(op->reports, RPT_ERROR, "Invalid HR Face Set master");
    return OPERATOR_CANCELLED;
  }
  SculptSession &ss = *object.runtime->sculpt_session;
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  if (ss.cache || ss.filter_cache || mesh.id.us != 1 || mesh.id.lib || object.id.lib ||
      !(U.uiflag & USER_GLOBALUNDO) || U.undosteps <= 0) {
    BKE_report(op->reports, RPT_ERROR, "Use a local single-user mesh and Global Undo; finish the stroke first");
    return OPERATOR_CANCELLED;
  }
  SubdivCCG &ccg = *ss.subdiv_ccg;
  MultiresModifierData &mmd = *ss.multires_modifier;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  if (key.level != mmd.sculpt_face_set_level || key.level != mmd.totlvl ||
      key.grid_area <= 0 || ccg.grid_to_face_map.size() != ccg.grids_num ||
      (!ccg.grid_hidden.is_empty() &&
       (ccg.grid_hidden.size() != ccg.grids_num ||
        ccg.grid_hidden.group_size() != key.grid_area))) {
    BKE_report(op->reports, RPT_ERROR, "Use the retained highest Sculpt Level for HR initialization");
    return OPERATOR_CANCELLED;
  }
  for (const int face : ccg.grid_to_face_map) {
    if (face < 0 || face >= mesh.faces_num) { return OPERATOR_CANCELLED; }
  }
  const int first = bke::multires_layers::faceset_next_available_id(mmd, find_next_available_id(mesh));
  if (first <= 0) { return OPERATOR_CANCELLED; }
  const auto faces = mesh.faces();
  const auto attributes = mesh.attributes();
  Array<bool> face_visible(mesh.faces_num, false);
  for (const int face : faces.index_range()) {
    for (const int grid : faces[face]) {
      if (ccg.grid_hidden.is_empty() || bits::any_bit_unset(ccg.grid_hidden[grid])) {
        face_visible[face] = true;
        break;
      }
    }
  }
  Array<int> ids(mesh.faces_num, 0);
  int64_t next = first;
  if (mode == InitMode::Materials) {
    const VArraySpan<int> materials = *attributes.lookup_or_default<int>(
        "material_index", bke::AttrDomain::Face, 0);
    std::map<int, int> slot_ids;
    for (const int face : faces.index_range()) {
      /* Keep stable IDs based on base face order, even for hidden slots. */
      const int slot = materials[face];
      auto it = slot_ids.find(slot);
      if (it == slot_ids.end()) {
        if (next > INT_MAX) {
          BKE_report(op->reports, RPT_ERROR, "No unused HR Face Set IDs available");
          return OPERATOR_CANCELLED;
        }
        it = slot_ids.emplace(slot, int(next++)).first;
      }
      ids[face] = it->second;
    }
  }
  else {
    const auto corner_edges = mesh.corner_edges();
    if (ss.edge_to_face_map.is_empty()) {
      ss.edge_to_face_map = bke::mesh::build_edge_to_face_map(
          faces, corner_edges, mesh.edges_num, ss.edge_to_face_offsets, ss.edge_to_face_indices);
    }
    const float threshold = RNA_float_get(op->ptr, "threshold");
    const VArraySpan<bool> seams = *attributes.lookup_or_default<bool>(
        "uv_seam", bke::AttrDomain::Edge, false);
    const VArraySpan<bool> sharp = *attributes.lookup_or_default<bool>(
        "sharp_edge", bke::AttrDomain::Edge, false);
    const VArraySpan<float> creases = *attributes.lookup_or_default<float>(
        "crease_edge", bke::AttrDomain::Edge, 0.0f);
    const VArraySpan<float> bevel = *attributes.lookup_or_default<float>(
        "bevel_weight_edge", bke::AttrDomain::Edge, 0.0f);
    const Span<float3> normals = mode == InitMode::Normals ? mesh.face_normals() : Span<float3>();
    const auto connected = [&](const int from, const int edge, const int to) {
      switch (mode) {
        case InitMode::LooseParts: return true;
        case InitMode::UVSeams: return !seams[edge];
        case InitMode::SharpEdges: return !sharp[edge];
        case InitMode::Creases: return creases[edge] < threshold;
        case InitMode::BevelWeight: return bevel[edge] < threshold;
        case InitMode::Normals:
          return std::abs(math::dot(normals[from], normals[to])) > threshold;
        default: return false;
      }
    };
    std::queue<int> queue;
    for (const int face : faces.index_range()) {
      if (!face_visible[face] || ids[face] != 0) { continue; }
      if (next > INT_MAX) {
        BKE_report(op->reports, RPT_ERROR, "No unused HR Face Set IDs available");
        return OPERATOR_CANCELLED;
      }
      const int group = int(next++);
      ids[face] = group;
      queue.push(face);
      while (!queue.empty()) {
        const int from = queue.front();
        queue.pop();
        for (const int edge : corner_edges.slice(faces[from])) {
          for (const int to : ss.edge_to_face_map[edge]) {
            if (!face_visible[to] || ids[to] != 0 || !connected(from, edge, to)) { continue; }
            ids[to] = group;
            queue.push(to);
          }
        }
      }
    }
  }
  auto &tree = *bke::object::pbvh_get(object);
  const auto leaves = tree.nodes<bke::pbvh::GridsNode>();
  IndexMaskMemory memory;
  const IndexMask nodes = bke::pbvh::all_leaf_nodes(tree, memory);
  const auto visible = [&](const int grid, const int i) {
    return ccg.grid_hidden.is_empty() || !ccg.grid_hidden[grid][i];
  };
  const IndexMask affected = IndexMask::from_predicate(
      nodes, memory, [&](const int node) {
        for (const int grid : leaves[node].grids()) {
          for (const int i : IndexRange(key.grid_area)) {
            if (visible(grid, i)) { return true; }
          }
        }
        return false;
      }, exec_mode::grain_size(1));
  if (affected.is_empty()) { return OPERATOR_CANCELLED; }
  int64_t undo_grids = 0;
  affected.foreach_index([&](const int node) { undo_grids += leaves[node].grids().size(); });
  constexpr int64_t budget = int64_t(512) * 1024 * 1024;
  if (undo_grids * int64_t(key.grid_area) * sizeof(int) > budget) {
    BKE_report(op->reports, RPT_ERROR, "HR initialization estimated Undo budget exceeded");
    return OPERATOR_CANCELLED;
  }
  undo::push_begin(*CTX_data_scene(C), object, op);
  undo::push_nodes(depsgraph, object, affected, undo::Type::FaceSet);
  id_cast<Mesh *>(object.data)->runtime->multires_master_writes.before_face_set_write();
  threading::EnumerableThreadSpecific<Vector<float>> scratch;
  affected.foreach_index([&](const int node) {
    Vector<float> &factors = scratch.local();
    factors.resize(key.grid_area);
    for (const int grid : leaves[node].grids()) {
      bool any = false;
      for (const int i : IndexRange(key.grid_area)) {
        const bool keep = visible(grid, i);
        factors[i] = keep ? 1.0f : 0.0f;
        any |= keep;
      }
      if (any) {
        bke::multires_layers::faceset_paint_grid(
            mmd, grid, key.grid_size, factors.as_span(), 0.5f,
            ids[ccg.grid_to_face_map[grid]]);
      }
    }
  }, exec_mode::grain_size(1));
  tree.tag_face_sets_changed(affected);
  undo::push_end(object);
  if (auto *current_tree = bke::object::pbvh_get(object); current_tree == &tree) {
    current_tree->tag_face_sets_changed(affected);
  }
  WM_event_add_notifier(C, NC_OBJECT | ND_DRAW, &object);
  WM_event_add_notifier(C, NC_SPACE | ND_SPACE_VIEW3D, nullptr);
  ed::sculpt_paint::face_set_overlay_check(*C, *op);
  BKE_reportf(op->reports, RPT_INFO, "Initialized HR Face Sets from %lld base groups",
              static_cast<long long>(next - first));
  return OPERATOR_FINISHED;
}

static wmOperatorStatus init_op_exec(bContext *C, wmOperator *op)
{
  const Scene &scene = *CTX_data_scene(C);
  Object &ob = *CTX_data_active_object(C);
  if (!multires_sculpt_writer_entry_admitted(ob)) {
    BKE_report(op->reports, RPT_ERROR, "Multires writer busy or recovery required");
    return OPERATOR_CANCELLED;
  }
  Depsgraph *depsgraph = CTX_data_depsgraph_pointer(C);

  const InitMode mode = InitMode(RNA_enum_get(op->ptr, "mode"));
  if (!rc10_tools_enabled() && hr_tools_have_master(ob)) {
    if (ELEM(mode, InitMode::Materials, InitMode::LooseParts, InitMode::UVSeams,
             InitMode::SharpEdges, InitMode::Creases, InitMode::BevelWeight, InitMode::Normals)) {
      return hr_init_v17(C, op, mode);
    }
    BKE_report(op->reports, RPT_ERROR, "Initialization by existing HR Face Set boundaries is not implemented");
    return OPERATOR_CANCELLED;
  }
  if (!base_face_sets_poll(C)) { return OPERATOR_CANCELLED; }

  const View3D *v3d = CTX_wm_view3d(C);
  const Base *base = CTX_data_active_base(C);
  if (!BKE_base_is_visible(v3d, base)) {
    return OPERATOR_CANCELLED;
  }

  ed::sculpt_paint::face_set_overlay_check(*C, *op);

  BKE_sculpt_update_object_for_edit(depsgraph, &ob, false);

  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(ob);
  /* Dyntopo not supported. */
  if (pbvh.type() == bke::pbvh::Type::BMesh) {
    return OPERATOR_CANCELLED;
  }

  IndexMaskMemory memory;
  const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);
  if (node_mask.is_empty()) {
    return OPERATOR_CANCELLED;
  }

  undo::push_begin(scene, ob, op);
  undo::push_nodes(*depsgraph, ob, node_mask, undo::Type::FaceSet);

  const float threshold = RNA_float_get(op->ptr, "threshold");

  Mesh *mesh = id_cast<Mesh *>(ob.data);
  const bke::AttributeAccessor attributes = mesh->attributes();

  switch (mode) {
    case InitMode::LooseParts: {
      const VArray<bool> hide_poly = *attributes.lookup_or_default<bool>(
          ".hide_poly", bke::AttrDomain::Face, false);
      init_flood_fill(ob, [&](const int from_face, const int /*edge*/, const int to_face) {
        return hide_poly[from_face] == hide_poly[to_face];
      });
      break;
    }
    case InitMode::Materials: {
      bke::SpanAttributeWriter<int> face_sets = ensure_face_sets_mesh(*mesh);
      const VArraySpan<int> material_indices = *attributes.lookup_or_default<int>(
          "material_index", bke::AttrDomain::Face, 0);
      const VArraySpan<bool> hide_poly = *attributes.lookup<bool>(".hide_poly",
                                                                  bke::AttrDomain::Face);
      for (const int i : IndexRange(mesh->faces_num)) {
        if (!hide_poly.is_empty() && hide_poly[i]) {
          continue;
        }

        /* In some cases material face set index could be same as hidden face set index
         * A more robust implementation is needed to avoid this */
        face_sets.span[i] = material_indices[i] + 1;
      }

      face_sets.finish();
      break;
    }
    case InitMode::Normals: {
      const Span<float3> face_normals = mesh->face_normals();
      init_flood_fill(ob, [&](const int from_face, const int /*edge*/, const int to_face) -> bool {
        return std::abs(math::dot(face_normals[from_face], face_normals[to_face])) > threshold;
      });
      break;
    }
    case InitMode::UVSeams: {
      const VArraySpan<bool> uv_seams = *mesh->attributes().lookup_or_default<bool>(
          "uv_seam", bke::AttrDomain::Edge, false);
      init_flood_fill(ob,
                      [&](const int /*from_face*/, const int edge, const int /*to_face*/) -> bool {
                        return !uv_seams[edge];
                      });
      break;
    }
    case InitMode::Creases: {
      const VArraySpan<float> creases = *attributes.lookup_or_default<float>(
          "crease_edge", bke::AttrDomain::Edge, 0.0f);
      init_flood_fill(ob,
                      [&](const int /*from_face*/, const int edge, const int /*to_face*/) -> bool {
                        return creases[edge] < threshold;
                      });
      break;
    }
    case InitMode::SharpEdges: {
      const VArraySpan<bool> sharp_edges = *mesh->attributes().lookup_or_default<bool>(
          "sharp_edge", bke::AttrDomain::Edge, false);
      init_flood_fill(ob,
                      [&](const int /*from_face*/, const int edge, const int /*to_face*/) -> bool {
                        return !sharp_edges[edge];
                      });
      break;
    }
    case InitMode::BevelWeight: {
      const VArraySpan<float> bevel_weights = *attributes.lookup_or_default<float>(
          "bevel_weight_edge", bke::AttrDomain::Edge, 0.0f);
      init_flood_fill(ob,
                      [&](const int /*from_face*/, const int edge, const int /*to_face*/) -> bool {
                        return bevel_weights[edge] < threshold;
                      });
      break;
    }
    case InitMode::FaceSetBoundaries: {
      Array<int> face_sets_copy = duplicate_face_sets(*mesh);
      init_flood_fill(ob, [&](const int from_face, const int /*edge*/, const int to_face) -> bool {
        return face_sets_copy[from_face] == face_sets_copy[to_face];
      });
      break;
    }
  }

  undo::push_end(ob);

  pbvh.tag_face_sets_changed(node_mask);

  tag_update_overlays(C);

  return OPERATOR_FINISHED;
}

void SCULPT_OT_face_sets_init(wmOperatorType *ot)
{
  ot->name = "Init Face Sets";
  ot->idname = "SCULPT_OT_face_sets_init";
  ot->description = "Initializes all face sets in the mesh";

  ot->exec = init_op_exec;
  ot->poll = hr_create_poll;

  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  static EnumPropertyItem modes[] = {
      {int(InitMode::LooseParts),
       "LOOSE_PARTS",
       0,
       "Face Sets from Loose Parts",
       "Create a face set per loose part in the mesh"},
      {int(InitMode::Materials),
       "MATERIALS",
       0,
       "Face Sets from Material Slots",
       "Create a face set per material slot"},
      {int(InitMode::Normals),
       "NORMALS",
       0,
       "Face Sets from Mesh Normals",
       "Create face sets for faces that have similar normal"},
      {int(InitMode::UVSeams),
       "UV_SEAMS",
       0,
       "Face Sets from UV Seams",
       "Create face sets using UV seams as boundaries"},
      {int(InitMode::Creases),
       "CREASES",
       0,
       "Face Sets from Edge Creases",
       "Create face sets using edge creases as boundaries"},
      {int(InitMode::BevelWeight),
       "BEVEL_WEIGHT",
       0,
       "Face Sets from Bevel Weight",
       "Create face sets using bevel weights as boundaries"},
      {int(InitMode::SharpEdges),
       "SHARP_EDGES",
       0,
       "Face Sets from Sharp Edges",
       "Create face sets using sharp edges as boundaries"},
      {int(InitMode::FaceSetBoundaries),
       "FACE_SET_BOUNDARIES",
       0,
       "Face Sets from Face Set Boundaries",
       "Create a face set per isolated face set"},
      {0, nullptr, 0, nullptr, nullptr},
  };
  RNA_def_enum(ot->srna, "mode", modes, int(InitMode::LooseParts), "Mode", "");
  RNA_def_float(
      ot->srna,
      "threshold",
      0.5f,
      0.0f,
      1.0f,
      "Threshold",
      "Minimum value to consider a certain attribute a boundary when creating the face sets",
      0.0f,
      1.0f);
}

enum class VisibilityMode {
  Toggle = 0,
  ShowActive = 1,
  HideActive = 2,
};

/* MULTIRES_FACESETS_VISIBILITY_V02: IDs remain read-only. Visibility and masks
 * use Blender's CCG storage/Undo, never a second copy of the Face Set master. */
static bool rc10_tools_enabled()
{
  const char *v=std::getenv("BLENDER_FACESETS_TOOLS_RC10");
  return bke::facesets_rc1::enabled() && v && std::strcmp(v,"1")==0;
}
static bool rc10_master_valid(const Object &object)
{
  const auto *mmd=bke::facesets_visibility_rc2::modifier(object);
  const auto &mesh=*id_cast<const Mesh *>(object.data);
  return mmd && mesh.id.us==1 && bke::facesets_rc1::eligible(object,mesh,*mmd) &&
      mmd->sculpt_face_set_level>=mmd->totlvl && mmd->sculpt_face_set_level<=8 &&
      bke::multires_layers::faceset_master_valid(*mmd,mesh.corners_num);
}
static bool hr_tools_enabled()
{
  const char *value = std::getenv("BLENDER_MULTIRES_FACESETS_VISIBILITY_V02");
  return value && value[0] == '1' && value[1] == '\0' &&
         bke::multires_layers::faceset_high_resolution_enabled();
}

static bool hr_tools_have_master(const Object &object)
{
  const SculptSession *ss = object.runtime->sculpt_session;
  if (rc10_tools_enabled()) { return rc10_master_valid(object) && ss && ss->multires_modifier; }
  return hr_tools_enabled() && ss && ss->multires_modifier &&
         ss->multires_modifier->sculpt_face_set_grids;
}

static bool hr_tools_valid(const Object &object)
{
  const SculptSession *ss = object.runtime->sculpt_session;
  const bke::pbvh::Tree *pbvh = bke::object::pbvh_get(object);
  if (!hr_tools_have_master(object) || !pbvh || pbvh->type() != bke::pbvh::Type::Grids ||
      !ss->subdiv_ccg) {
    return false;
  }
  const Mesh &mesh = *id_cast<const Mesh *>(object.data);
  const CCGKey key = BKE_subdiv_ccg_key_top_level(*ss->subdiv_ccg);
  return key.grid_size > 1 && ss->subdiv_ccg->grids_num == mesh.corners_num &&
         (rc10_tools_enabled() ? rc10_master_valid(object) :
          bke::multires_layers::faceset_master_valid(*ss->multires_modifier, mesh.corners_num));
}

static bool hr_tools_poll(bContext *C)
{
  return sculpt_mode_poll(C) && hr_tools_valid(*CTX_data_active_object(C));
}

/* Rebuilt RC2 visibility is independent of geometric layers and legacy HR tools. */
static bool rc2_visibility_enabled()
{
  const char *flag=std::getenv("BLENDER_FACESETS_VISIBILITY_RC2");
  return bke::facesets_rc1::enabled() && flag && std::strcmp(flag,"1")==0;
}
static const MultiresModifierData *rc2_source_master(const Object &object)
{
  if (!object.modifiers.is_single()) { return nullptr; }
  const auto *md=static_cast<const ModifierData *>(object.modifiers.first);
  if (md->type!=eModifierType_Multires || !(md->mode&eModifierMode_Realtime) ||
      (md->mode&eModifierMode_DisableTemporary)) { return nullptr; }
  const ModifierData *original=BKE_modifier_get_original(&object,const_cast<ModifierData *>(md));
  return reinterpret_cast<const MultiresModifierData *>(original?original:md);
}
static bool visibility_have_master(const Object &object)
{
  return rc2_visibility_enabled() ? rc2_source_master(object)!=nullptr : hr_tools_have_master(object);
}
static bool visibility_valid(const Object &object)
{
  if (!rc2_visibility_enabled()) { return hr_tools_valid(object); }
  const auto *mmd=rc2_source_master(object);
  const auto *ss=object.runtime->sculpt_session;
  const auto *pbvh=bke::object::pbvh_get(object);
  if (!mmd || !ss || !pbvh) { return false; }
  const Mesh &mesh=*id_cast<const Mesh *>(object.data);
  if (pbvh->type()==bke::pbvh::Type::Mesh && mmd->sculptlvl==0) {
    return bke::facesets_rc1::master_valid(object,mesh,*mmd) &&
        bke::facesets_visibility_rc2::layout(mesh,*mmd);
  }
  if (!ss->subdiv_ccg || pbvh->type()!=bke::pbvh::Type::Grids) { return false; }
  const CCGKey key=BKE_subdiv_ccg_key_top_level(*ss->subdiv_ccg);
  if (!bke::facesets_rc1::master_valid(object,mesh,*mmd)) { return false; }
  const int side=(1<<(mmd->sculpt_face_set_level-1))+1;
  return
      key.grid_size>1 && key.grid_size<=side && (side-1)%(key.grid_size-1)==0 &&
      ss->subdiv_ccg->grids_num==mesh.corners_num;
}

static bool visibility_hr_or_base_poll(bContext *C)
{
  return (rc2_visibility_enabled() || hr_tools_enabled()) ? sculpt_mode_poll(C) : base_face_sets_poll(C);
}

static int hr_id_at_sample(const Object &object, const CCGKey &key, const int grid, const int i)
{
  const SculptSession &ss = *object.runtime->sculpt_session;
  const MultiresModifierData *mmd=rc2_visibility_enabled()?rc2_source_master(object):ss.multires_modifier;
  if (!mmd || key.grid_size<2 || grid<0 || i<0 || i>=key.grid_area) return 1;
  /* The validated point-domain master is dyadically nested with the live
   * CCG. Direct integer projection avoids repeated UV conversions and
   * owner resolution. Non-nested/unsupported layouts retain the sampler. */
  if (mmd->sculpt_face_set_grids && grid<mmd->sculpt_face_set_grids_num &&
      mmd->sculpt_face_set_level>=1 && mmd->sculpt_face_set_level<=13 &&
      MEM_allocN_len(mmd->sculpt_face_set_grids) >=
          size_t(mmd->sculpt_face_set_grids_num) * sizeof(MultiresFaceSetGrid)) {
    const auto &stored=mmd->sculpt_face_set_grids[grid];
    const int side=(1<<(mmd->sculpt_face_set_level-1))+1;
    if (stored.storage_version==0 && stored.level==mmd->sculpt_face_set_level &&
        side>=key.grid_size && (side-1)%(key.grid_size-1)==0) {
      if (!stored.ids && stored.totid==0) return stored.uniform_id;
      if (stored.ids && stored.totid==side*side &&
          MEM_allocN_len(stored.ids) >= size_t(side) * side * sizeof(int)) {
        const int stride=(side-1)/(key.grid_size-1);
        return stored.ids[(i/key.grid_size)*stride*side+(i%key.grid_size)*stride];
      }
    }
  }
  return bke::multires_layers::faceset_sample(*mmd, grid,
      float(i % key.grid_size) / float(key.grid_size - 1),
      float(i / key.grid_size) / float(key.grid_size - 1), 1);
}

static bool rc3_l0(const Object &object)
{
  return rc2_visibility_enabled() && bke::object::pbvh_get(object)->type()==bke::pbvh::Type::Mesh;
}
static bool visibility_any_hidden(const Object &object)
{
  if (rc3_l0(object)) {
    return bke::facesets_visibility_rc2::any_hidden(*id_cast<const Mesh *>(object.data),*rc2_source_master(object));
  }
  const auto &ccg=*object.runtime->sculpt_session->subdiv_ccg;
  if (ccg.grid_hidden.is_empty()) { return false; }
  for (const int g:IndexRange(ccg.grids_num)) { if (bits::any_bit_set(ccg.grid_hidden[g])) { return true; } }
  return false;
}
static bool hr_id_present(const Object &object, const int id)
{
  if (rc3_l0(object)) {
    const auto &mesh=*id_cast<const Mesh *>(object.data);
    const auto *mmd=rc2_source_master(object);
    for (const int face:mesh.faces().index_range()) {
      if (bke::facesets_visibility_rc2::face_id(mesh,*mmd,face)==id) { return true; }
    }
    return false;
  }
  const SubdivCCG &ccg = *object.runtime->sculpt_session->subdiv_ccg;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  const auto *mmd = rc2_visibility_enabled() ? rc2_source_master(object) :
                                                 object.runtime->sculpt_session->multires_modifier;
  for (const int grid : IndexRange(ccg.grids_num)) {
    /* Uniform master grids need one categorical comparison, not a full scan.
     * Dense exact-level grids retain the original nearest-sample semantics. */
    if (mmd && mmd->sculpt_face_set_grids && grid < mmd->sculpt_face_set_grids_num &&
        mmd->sculpt_face_set_level >= 1 && mmd->sculpt_face_set_level <= 13 &&
        MEM_allocN_len(mmd->sculpt_face_set_grids) >=
            size_t(mmd->sculpt_face_set_grids_num) * sizeof(MultiresFaceSetGrid)) {
      const auto &stored = mmd->sculpt_face_set_grids[grid];
      if (stored.storage_version == 0 && stored.level == mmd->sculpt_face_set_level &&
          !stored.ids && stored.totid == 0) {
        if (stored.uniform_id == id) { return true; }
        continue;
      }
      if (stored.storage_version == 0 && stored.ids &&
          stored.level == mmd->sculpt_face_set_level &&
          mmd->sculpt_face_set_level == key.level && stored.totid == key.grid_area &&
          MEM_allocN_len(stored.ids) >= size_t(key.grid_area) * sizeof(int)) {
        for (const int i : IndexRange(key.grid_area)) {
          if (stored.ids[i] == id) { return true; }
        }
        continue;
      }
    }
    for (const int i : IndexRange(key.grid_area)) {
      if (hr_id_at_sample(object, key, grid, i) == id) {
        return true;
      }
    }
  }
  return false;
}

static int hr_id_at_cursor(const Object &object)
{
  const SculptSession &ss = *object.runtime->sculpt_session;
  if (rc3_l0(object)) {
    const auto &mesh=*id_cast<const Mesh *>(object.data);
    const auto face=ss.active_face_index;
    return face && *face>=0 && *face<mesh.faces_num ?
        bke::facesets_visibility_rc2::face_id(mesh,*rc2_source_master(object),*face) : 0;
  }
  const auto active_vert = ss.active_vert();
  const int *active = std::get_if<int>(&active_vert);
  if (!active || *active < 0) {
    return 0;
  }
  const CCGKey key = BKE_subdiv_ccg_key_top_level(*ss.subdiv_ccg);
  if (int64_t(*active) >= int64_t(ss.subdiv_ccg->grids_num) * key.grid_area) {
    return 0;
  }
  const SubdivCCGCoord coord = SubdivCCGCoord::from_index(key, *active);
  const int sample = coord.y * key.grid_size + coord.x;
  const auto &ccg = *ss.subdiv_ccg;
  if (!ccg.grid_hidden.is_empty() &&
      (ccg.grid_hidden.size() != ccg.grids_num ||
       ccg.grid_hidden.group_size() != key.grid_area ||
       ccg.grid_hidden[coord.grid_index][sample])) {
    return 0;
  }
  return hr_id_at_sample(object, key, coord.grid_index, sample);
}

static bool hr_any_hidden(const SubdivCCG &ccg)
{
  if (ccg.grid_hidden.is_empty()) {
    return false;
  }
  for (const int grid : IndexRange(ccg.grids_num)) {
    if (bits::any_bit_set(ccg.grid_hidden[grid])) {
      return true;
    }
  }
  return false;
}

/* Pure decisions shared by the native operations and the extracted unit test. */
static bool hr_hide_value(const int mode, const bool old_hidden, const bool matches)
{
  switch (mode) {
    case 0: return !matches; /* Isolate. Toggle-to-show-all is handled once globally. */
    case 1: return matches ? false : old_hidden;
    case 2: return matches ? true : old_hidden;
  }
  return old_hidden;
}

static float hr_mask_value(const int mode, const float old_mask, const bool matches)
{
  switch (mode) {
    case 0: return matches ? 1.0f : 0.0f; /* Replace visible mask. */
    case 1: return matches ? 1.0f : old_mask; /* Add. */
    case 2: return matches ? 0.0f : old_mask; /* Remove. */
    case 3: return matches ? 0.0f : 1.0f; /* Protect others. */
  }
  return old_mask;
}

static void hr_visibility_update(Depsgraph &depsgraph,
                                 Object &object,
                                 const IndexMask &nodes,
                                 const int mode,
                                 const int active_id)
{
  const SubdivCCG &ccg = *object.runtime->sculpt_session->subdiv_ccg;
  if (mode == 0 && hr_any_hidden(ccg)) {
    hide::grids_show_all(depsgraph, object, nodes);
    return;
  }
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  const auto *mmd = rc2_visibility_enabled() ? rc2_source_master(object) :
                                                 object.runtime->sculpt_session->multires_modifier;
  /* Filter exact-level and uniform grids before allocating any per-node
   * visibility scratch or Undo. Mixed grids retain the original decision
   * for every sample; lower-level grids conservatively use the old path. */
  const auto leaves = bke::object::pbvh_get(object)->nodes<bke::pbvh::GridsNode>();
  IndexMaskMemory memory;
  const auto may_change = [&](const int grid) {
    if (!mmd || !mmd->sculpt_face_set_grids || grid < 0 ||
        grid >= mmd->sculpt_face_set_grids_num) {
      return true;
    }
    const auto &stored = mmd->sculpt_face_set_grids[grid];
    const BoundedBitSpan hidden = ccg.grid_hidden.is_empty() ? BoundedBitSpan() :
                                                               ccg.grid_hidden[grid];
    if (!stored.ids) {
      const bool matches = stored.uniform_id == active_id;
      if (mode == 0) {
        return matches ? (!hidden.is_empty() && bits::any_bit_set(hidden)) :
                         (hidden.is_empty() || bits::any_bit_unset(hidden));
      }
      if (!matches) { return false; }
      return mode == 1 ? (!hidden.is_empty() && bits::any_bit_set(hidden)) :
                         (hidden.is_empty() || bits::any_bit_unset(hidden));
    }
    if (stored.level != mmd->sculpt_face_set_level ||
        stored.level != key.level || stored.totid != key.grid_area) {
      return true;
    }
    for (const int i : IndexRange(key.grid_area)) {
      const bool old_hidden = !hidden.is_empty() && bool(hidden[i]);
      if (hr_hide_value(mode, old_hidden, stored.ids[i] == active_id) != old_hidden) {
        return true;
      }
    }
    return false;
  };
  const IndexMask affected = IndexMask::from_predicate(
      nodes, memory, [&](const int node) {
        for (const int grid : leaves[node].grids()) {
          if (may_change(grid)) { return true; }
        }
        return false;
      }, exec_mode::grain_size(1));
  if (affected.is_empty()) { return; }
  hide::grid_hide_update(depsgraph, object, affected,
      [&](const int grid, MutableBoundedBitSpan hidden) {
        if (mmd && mmd->sculpt_face_set_grids && grid < mmd->sculpt_face_set_grids_num) {
          const auto &stored = mmd->sculpt_face_set_grids[grid];
          if (!stored.ids) {
            const bool matches = stored.uniform_id == active_id;
            if (mode == 0) { hidden.set_all(!matches); }
            else if (matches && mode == 1) { hidden.reset_all(); }
            else if (matches && mode == 2) { hidden.set_all(); }
            return;
          }
          if (stored.level == mmd->sculpt_face_set_level &&
              mmd->sculpt_face_set_level == key.level && stored.totid == key.grid_area) {
            for (const int i : IndexRange(key.grid_area)) {
              hidden[i].set(hr_hide_value(mode, bool(hidden[i]), stored.ids[i] == active_id));
            }
            return;
          }
        }
        for (const int i : IndexRange(key.grid_area)) {
          const bool matches = hr_id_at_sample(object, key, grid, i) == active_id;
          hidden[i].set(hr_hide_value(mode, bool(hidden[i]), matches));
        }
      });
}

/* Stitch scalar masks only. Never run geometry/normals averaging for a mask edit.
 * The lowest visible duplicate owns each seam group; hidden masks are retained. */
static void hr_average_visible_masks(SubdivCCG &ccg, const CCGKey &key)
{
  SubdivCCGNeighbors neighbors;
  for (const int grid : IndexRange(ccg.grids_num)) {
    for (const int y : IndexRange(key.grid_size)) {
      /* Same boundary visit order as the full scan, without iterating
       * over interior samples that cannot have seam duplicates. */
      const int x_step = (y == 0 || y == key.grid_size - 1) ? 1 : key.grid_size - 1;
      for (int x = 0; x < key.grid_size; x += x_step) {
        const int local = y * key.grid_size + x;
        if (!ccg.grid_hidden.is_empty() && ccg.grid_hidden[grid][local]) {
          continue;
        }
        const SubdivCCGCoord coord = {grid, short(x), short(y)};
        const int owner = coord.to_index(key);
        BKE_subdiv_ccg_neighbor_coords_get(ccg, coord, true, neighbors);
        bool is_owner = true;
        int count = 1;
        double sum = ccg.masks[owner];
        for (const SubdivCCGCoord &other : neighbors.duplicates()) {
          const int index = other.to_index(key);
          const int i = other.y * key.grid_size + other.x;
          if (!ccg.grid_hidden.is_empty() && ccg.grid_hidden[other.grid_index][i]) {
            continue;
          }
          if (index < owner) {
            is_owner = false;
            break;
          }
          sum += ccg.masks[index];
          count++;
        }
        if (!is_owner || count == 1) {
          continue;
        }
        const float value = float(sum / count);
        ccg.masks[owner] = value;
        for (const SubdivCCGCoord &other : neighbors.duplicates()) {
          const int i = other.y * key.grid_size + other.x;
          if (ccg.grid_hidden.is_empty() || !ccg.grid_hidden[other.grid_index][i]) {
            ccg.masks[other.to_index(key)] = value;
          }
        }
      }
    }
  }
}

static wmOperatorStatus hr_mask_exec(bContext *C, wmOperator *op)
{
  Object &object = *CTX_data_active_object(C);
  if (!multires_sculpt_writer_entry_admitted(object)) {
    BKE_report(op->reports, RPT_ERROR, "Multires writer busy or recovery required");
    return OPERATOR_CANCELLED;
  }
  Depsgraph &depsgraph = *CTX_data_ensure_evaluated_depsgraph(C);
  BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);
  if (!hr_tools_valid(object)) {
    BKE_report(op->reports, RPT_ERROR, "A valid HR Face Set master and Multires grids are required");
    return OPERATOR_CANCELLED;
  }
  const int active_id = RNA_int_get(op->ptr, "active_face_set");
  const int mode = RNA_enum_get(op->ptr, "mode");
  if (active_id <= 0 || mode < 0 || mode > 3 || !hr_id_present(object, active_id)) {
    BKE_report(op->reports, RPT_ERROR, "Choose an HR Face Set ID represented at the current sculpt level");
    return OPERATOR_CANCELLED;
  }
  /* HR_MASK_STORAGE_LIFETIME_FIX_V01: adding the native grid-mask layer
   * may reevaluate the object and replace its CCG/PBVH. Never keep tree,
   * node-mask, session or grid references across that call. */
  MultiresModifierData *mask_modifier = object.runtime->sculpt_session->multires_modifier;
  BKE_sculpt_mask_layers_ensure(&depsgraph, CTX_data_main(C), &object, mask_modifier);
  BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);
  if (!hr_tools_valid(object) || !hr_id_present(object, active_id)) {
    BKE_report(op->reports, RPT_ERROR, "HR Face Set grids unavailable after mask preparation");
    return OPERATOR_CANCELLED;
  }
  SculptSession &ss = *object.runtime->sculpt_session;
  SubdivCCG &ccg = *ss.subdiv_ccg;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  if (int64_t(ccg.masks.size()) != int64_t(ccg.grids_num) * key.grid_area) {
    BKE_report(op->reports, RPT_ERROR, "Native Multires mask storage has an invalid size");
    return OPERATOR_CANCELLED;
  }
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  IndexMaskMemory memory;
  const IndexMask nodes = bke::pbvh::all_leaf_nodes(pbvh, memory);
  if (nodes.is_empty()) {
    return OPERATOR_CANCELLED;
  }
  Scene &scene = *CTX_data_scene(C);
  undo::push_begin(scene, object, op);
  MutableSpan<float> masks = ccg.masks;
  undo::push_nodes(depsgraph, object, nodes, undo::Type::Mask);
  MutableSpan<bke::pbvh::GridsNode> pbvh_nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  const MultiresModifierData *mmd = rc2_visibility_enabled() ? rc2_source_master(object) :
                                                             ss.multires_modifier;
  nodes.foreach_index([&](const int node) {
    for (const int grid : pbvh_nodes[node].grids()) {
      MutableSpan<float> grid_mask = masks.slice(bke::ccg::grid_range(key, grid));
      if (mmd && mmd->sculpt_face_set_grids && grid < mmd->sculpt_face_set_grids_num) {
        const auto &stored = mmd->sculpt_face_set_grids[grid];
        if (!stored.ids) {
          const bool matches = stored.uniform_id == active_id;
          BKE_subdiv_ccg_foreach_visible_grid_vert(key, ccg.grid_hidden, grid, [&](const int i) {
            grid_mask[i] = hr_mask_value(mode, grid_mask[i], matches);
          });
          continue;
        }
        if (stored.level == mmd->sculpt_face_set_level &&
            stored.level == key.level && stored.totid == key.grid_area) {
          BKE_subdiv_ccg_foreach_visible_grid_vert(key, ccg.grid_hidden, grid, [&](const int i) {
            grid_mask[i] = hr_mask_value(mode, grid_mask[i], stored.ids[i] == active_id);
          });
          continue;
        }
      }
      BKE_subdiv_ccg_foreach_visible_grid_vert(key, ccg.grid_hidden, grid, [&](const int i) {
        grid_mask[i] = hr_mask_value(mode, grid_mask[i],
                                   hr_id_at_sample(object, key, grid, i) == active_id);
      });
    }
  }, exec_mode::grain_size(1));
  hr_average_visible_masks(ccg, key);
  nodes.foreach_index([&](const int node) {
    bke::pbvh::node_update_mask_grids(key, masks, pbvh_nodes[node]);
  }, exec_mode::grain_size(1));
  pbvh.tag_masks_changed(nodes);
  multires_mark_as_modified(&depsgraph, &object, MULTIRES_MASK_MODIFIED);
  undo::push_end(object);
  mask_overlay_check(*C, *op);
  tag_update_overlays(C);
  return OPERATOR_FINISHED;
}

/* T10.2 cell query is deliberately read-only. The live point master still
 * owns persistence; a mixed region must not become an authoritative ID.
 * Keep explicit hit data local to the current ray and validate its layout. */
static bool cell_pick_t10_enabled()
{
  const char *value = std::getenv("BLENDER_MULTIRES_FACESETS_CELL_PICK_T10");
  return value && std::strcmp(value, "1") == 0;
}

static std::optional<bke::facesets_quad_v18::CellCategory> hr_cell_at_hit_t10(
    const Object &object, const CursorGeometryInfo &hit)
{
  namespace quad = bke::facesets_quad_v18;
  const SculptSession &ss = *object.runtime->sculpt_session;
  if (!hit.grid_cell || !ss.subdiv_ccg || !ss.multires_modifier ||
      rc2_visibility_enabled() || hit.grid_cell_level != ss.subdiv_ccg->level) {
    return std::nullopt;
  }
  const CCGKey key = BKE_subdiv_ccg_key_top_level(*ss.subdiv_ccg);
  const auto &mmd = *ss.multires_modifier;
  const auto &coord = *hit.grid_cell;
  if (coord.grid_index < 0 || coord.grid_index >= ss.subdiv_ccg->grids_num ||
      coord.x < 0 || coord.y < 0 || coord.x >= key.grid_size - 1 ||
      coord.y >= key.grid_size - 1 ||
      !bke::multires_layers::faceset_master_valid(mmd, ss.subdiv_ccg->grids_num)) {
    return std::nullopt;
  }
  const auto &grid = mmd.sculpt_face_set_grids[coord.grid_index];
  const int master_side = bke::subdiv::grid_size_from_level(mmd.sculpt_face_set_level);
  const auto result = quad::resolve_live_category(
      grid.storage_version, {master_side, grid.uniform_id, grid.ids, grid.totid},
      key.grid_size, coord.x, coord.y);
  if (result.region.kind == quad::RegionKind::Invalid ||
      result.region.kind == quad::RegionKind::Empty) {
    return std::nullopt;
  }
  const int legacy_id = hr_id_at_cursor(object);
  std::printf("[FACESETS_CELL_PICK_T10] level=%d grid=%d x=%d y=%d kind=%s "
              "preview=%d authoritative=%d nearest_point=%d\n",
              key.level, coord.grid_index, int(coord.x), int(coord.y),
              result.region.kind == quad::RegionKind::Mixed ? "MIXED" : "UNIFORM",
              result.preview_id, result.authoritative_id(), legacy_id);
  return result;
}

/* Explicit click after the menu closes. No geometry, mask, or Undo writes. */
static bool hr_pick_poll(bContext *C)
{
  const ARegion *region = CTX_wm_region(C);
  return region && region->regiontype == RGN_TYPE_WINDOW &&
         CTX_wm_view3d(C) && CTX_wm_window(C) && hr_tools_poll(C);
}

static void hr_pick_cancel(bContext *C, wmOperator *op)
{
  if (wmWindow *win = CTX_wm_window(C)) {
    WM_cursor_modal_restore(win);
  }
  op->customdata = nullptr;
}

/* Explicit-coordinate diagnostic, useful to test the native raycast without
 * simulating modal mouse events. No Scene ID, master, Mask or Undo write. */
static wmOperatorStatus hr_pick_audit_exec(bContext *C, wmOperator *op)
{
  if (!cell_pick_t10_enabled() || !RNA_boolean_get(op->ptr, "audit_cell")) {
    BKE_report(op->reports, RPT_ERROR, "Use Invoke for Pick, or enable T10 cell audit");
    return OPERATOR_CANCELLED;
  }
  const ARegion &region = *CTX_wm_region(C);
  const float2 mouse(float(RNA_int_get(op->ptr, "mouse_x")),
                     float(RNA_int_get(op->ptr, "mouse_y")));
  if (mouse.x < 0 || mouse.y < 0 || mouse.x >= region.winx || mouse.y >= region.winy) {
    return OPERATOR_CANCELLED;
  }
  Object &object = *CTX_data_active_object(C);
  Depsgraph &depsgraph = *CTX_data_ensure_evaluated_depsgraph(C);
  BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);
  if (!hr_tools_valid(object)) {
    return OPERATOR_CANCELLED;
  }
  vert_random_access_ensure(object);
  const auto hit = cursor_geometry_info_update(C, mouse, false, true);
  if (!hit || !hr_cell_at_hit_t10(object, *hit)) {
    return OPERATOR_CANCELLED;
  }
  return OPERATOR_FINISHED;
}

static wmOperatorStatus hr_pick_modal(bContext *C, wmOperator *op, const wmEvent *event)
{
  if (!hr_pick_poll(C) || CTX_data_active_object(C) != op->customdata ||
      (ELEM(event->type, EVT_ESCKEY, RIGHTMOUSE) && event->val == KM_PRESS)) {
    hr_pick_cancel(C, op);
    return OPERATOR_CANCELLED;
  }
  if (event->type != LEFTMOUSE || event->val != KM_PRESS) {
    return OPERATOR_RUNNING_MODAL;
  }
  const ARegion &region = *CTX_wm_region(C);
  const float mouse[2] = {float(event->xy[0] - region.winrct.xmin),
                          float(event->xy[1] - region.winrct.ymin)};
  if (mouse[0] < 0 || mouse[1] < 0 || mouse[0] >= region.winx || mouse[1] >= region.winy) {
    return OPERATOR_RUNNING_MODAL;
  }
  Object &object = *CTX_data_active_object(C);
  Depsgraph &depsgraph = *CTX_data_ensure_evaluated_depsgraph(C);
  BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);
  if (!hr_tools_valid(object)) {
    hr_pick_cancel(C, op);
    return OPERATOR_CANCELLED;
  }
  vert_random_access_ensure(object);
  const bool strict_cell = cell_pick_t10_enabled();
  const auto hit = cursor_geometry_info_update(C, mouse, false, strict_cell);
  int id = hit ? hr_id_at_cursor(object) : 0;
  if (strict_cell) {
    const auto cell = hit ? hr_cell_at_hit_t10(object, *hit) : std::nullopt;
    id = cell ? cell->authoritative_id() : 0;
  }
  if (id <= 0) {
    BKE_report(op->reports, RPT_INFO, strict_cell ?
                   "Pick a uniform visible Face Set cell, or Esc to cancel" :
                   "Click a visible Face Set, or Esc to cancel");
    return OPERATOR_RUNNING_MODAL;
  }
  Scene &scene = *CTX_data_scene(C);
  PointerRNA ptr = RNA_pointer_create_discrete(&scene.id, RNA_Scene, &scene);
  PropertyRNA *prop = RNA_struct_find_property(&ptr, "facesets_rc2_id");
  if (!prop) {
    BKE_report(op->reports, RPT_ERROR, "Face Set ID UI property is unavailable");
    hr_pick_cancel(C, op);
    return OPERATOR_CANCELLED;
  }
  RNA_property_int_set(&ptr, prop, id);
  RNA_property_update(C, &ptr, prop);
  BKE_reportf(op->reports, RPT_INFO, "Active HR Face Set: %d", id);
  WM_event_add_notifier(C, NC_SCENE | ND_TOOLSETTINGS, &scene);
  hr_pick_cancel(C, op);
  return OPERATOR_FINISHED;
}

static wmOperatorStatus hr_pick_invoke(bContext *C, wmOperator *op, const wmEvent * /*event*/)
{
  if (!hr_pick_poll(C)) { return OPERATOR_CANCELLED; }
  op->customdata = CTX_data_active_object(C);
  WM_cursor_modal_set(CTX_wm_window(C), WM_CURSOR_EYEDROPPER);
  BKE_report(op->reports, RPT_INFO, "Click a visible HR Face Set; Esc cancels");
  WM_event_add_modal_handler(C, op);
  return OPERATOR_RUNNING_MODAL;
}

void SCULPT_OT_multires_face_sets_hr_pick(wmOperatorType *ot)
{
  ot->name = "Pick HR Face Set";
  ot->idname = "SCULPT_OT_multires_face_sets_hr_pick";
  ot->description = "Click a visible HR Face Set to select its ID for subsequent operations";
  ot->poll = hr_pick_poll;
  ot->exec = hr_pick_audit_exec;
  ot->invoke = hr_pick_invoke;
  ot->modal = hr_pick_modal;
  ot->cancel = hr_pick_cancel;
  /* The modal picker owns cursor selection; avoid the WM cursor-placement preflight. */
  ot->flag = 0;
  RNA_def_boolean(ot->srna, "audit_cell", false, "Audit Cell", "Read-only T10 cell query");
  RNA_def_int(ot->srna, "mouse_x", -1, -1, INT_MAX, "Mouse X", "Region coordinate", -1, 16384);
  RNA_def_int(ot->srna, "mouse_y", -1, -1, INT_MAX, "Mouse Y", "Region coordinate", -1, 16384);
}

static wmOperatorStatus hr_mask_invoke(bContext *C, wmOperator *op, const wmEvent *event)
{
  Object &object = *CTX_data_active_object(C);
  const float mouse[2] = {float(event->mval[0]), float(event->mval[1])};
  vert_random_access_ensure(object);
  const bool hit = cursor_geometry_info_update(C, mouse, false).has_value();
  const int id = hit ? hr_id_at_cursor(object) : 0;
  if (id <= 0) {
    BKE_report(op->reports, RPT_ERROR, "Place the cursor over a visible HR Face Set");
    return OPERATOR_CANCELLED;
  }
  RNA_int_set(op->ptr, "active_face_set", id);
  return hr_mask_exec(C, op);
}

void SCULPT_OT_multires_face_sets_hr_mask(wmOperatorType *ot)
{
  ot->name = "Mask from Multires HR Face Set";
  ot->idname = "SCULPT_OT_multires_face_sets_hr_mask";
  ot->description = "Create or edit the visible sculpt mask using high-resolution Face Set IDs";
  ot->poll = hr_tools_poll;
  ot->exec = hr_mask_exec;
  ot->invoke = hr_mask_invoke;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_DEPENDS_ON_CURSOR;
  static const EnumPropertyItem modes[] = {
      {0, "REPLACE", 0, "Mask Group", "Replace the visible mask with this group"},
      {1, "ADD", 0, "Add Group", "Mask this group and retain other mask values"},
      {2, "REMOVE", 0, "Unmask Group", "Clear this group and retain other mask values"},
      {3, "OTHERS", 0, "Mask Others", "Unmask this group and mask the other visible groups"},
      {0, nullptr, 0, nullptr, nullptr},
  };
  RNA_def_enum(ot->srna, "mode", modes, 0, "Mode", "Mask operation");
  PropertyRNA *prop = RNA_def_int(ot->srna, "active_face_set", 1, 1, INT_MAX,
                                 "Face Set ID", "HR group to mask", 1, INT_MAX);
  RNA_def_property_flag(prop, PROP_SKIP_SAVE);
}

/* Read-only per-ID CCG audit for manual level/Undo checks. */
static wmOperatorStatus hr_state_exec(bContext *C, wmOperator *op)
{
  const Object &object = *CTX_data_active_object(C);
  const SubdivCCG &ccg = *object.runtime->sculpt_session->subdiv_ccg;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  const int id = RNA_int_get(op->ptr, "active_face_set");
  int64_t matched = 0, hidden_matched = 0, hidden_other = 0;
  double mask_sum_matched = 0, mask_sum_other = 0;
  for (const int grid : IndexRange(ccg.grids_num)) {
    for (const int i : IndexRange(key.grid_area)) {
      const bool match = hr_id_at_sample(object, key, grid, i) == id;
      const bool hidden = !ccg.grid_hidden.is_empty() && ccg.grid_hidden[grid][i];
      const float mask = ccg.masks.is_empty() ? 0.0f : ccg.masks[grid * key.grid_area + i];
      matched += match;
      hidden_matched += hidden && match;
      hidden_other += hidden && !match;
      mask_sum_matched += match ? mask : 0.0;
      mask_sum_other += match ? 0.0 : mask;
    }
  }
  std::printf("[FACESETS_HR_STATE] {\"id\":%d,\"side\":%d,\"samples\":%lld,"
              "\"matched\":%lld,\"hidden_matched\":%lld,\"hidden_other\":%lld,"
              "\"mask_sum_matched\":%.9g,\"mask_sum_other\":%.9g}\n",
              id, key.grid_size, (long long)ccg.grids_num * key.grid_area,
              (long long)matched, (long long)hidden_matched, (long long)hidden_other,
              mask_sum_matched, mask_sum_other);
  std::fflush(stdout);
  BKE_reportf(op->reports, RPT_INFO, "HR Face Set %d: %lld samples; visibility/mask counts in the log",
              id, (long long)matched);
  return OPERATOR_FINISHED;
}

static wmOperatorStatus hr_state_invoke(bContext *C, wmOperator *op, const wmEvent *event)
{
  Object &object = *CTX_data_active_object(C);
  const float mouse[2] = {float(event->mval[0]), float(event->mval[1])};
  vert_random_access_ensure(object);
  const bool hit = cursor_geometry_info_update(C, mouse, false).has_value();
  const int id = hit ? hr_id_at_cursor(object) : 0;
  if (id <= 0) {
    BKE_report(op->reports, RPT_ERROR, "Place the cursor over a visible HR Face Set");
    return OPERATOR_CANCELLED;
  }
  RNA_int_set(op->ptr, "active_face_set", id);
  return hr_state_exec(C, op);
}

void SCULPT_OT_multires_face_sets_hr_state(wmOperatorType *ot)
{
  ot->name = "Multires HR Face Set Visibility and Mask Audit";
  ot->idname = "SCULPT_OT_multires_face_sets_hr_state";
  ot->description = "Read-only counts at the current sculpt level; master IDs are unchanged";
  ot->poll = hr_tools_poll;
  ot->exec = hr_state_exec;
  ot->invoke = hr_state_invoke;
  ot->flag = OPTYPE_DEPENDS_ON_CURSOR;
  RNA_def_int(ot->srna, "active_face_set", 1, 1, INT_MAX, "Face Set ID", "Group to inspect", 1, INT_MAX);
}

/* MULTIRES_HR_EXTRACT_V05: implementation shares read-only HR sampling helpers. */
#include "sculpt_multires_hr_extract_v05.hh"

static void face_hide_update(const Depsgraph &depsgraph,
                             Object &object,
                             const IndexMask &node_mask,
                             const FunctionRef<void(Span<int>, MutableSpan<bool>)> calc_hide)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  bke::MutableAttributeAccessor attributes = mesh.attributes_for_write();
  bke::SpanAttributeWriter<bool> hide_poly = attributes.lookup_or_add_for_write_span<bool>(
      ".hide_poly", bke::AttrDomain::Face);

  struct TLS {
    Vector<int> face_indices;
    Vector<bool> new_hide;
  };

  Array<bool> node_changed(node_mask.min_array_size(), false);

  threading::EnumerableThreadSpecific<TLS> all_tls;
  if (pbvh.type() == bke::pbvh::Type::Mesh) {
    MutableSpan<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
    node_mask.foreach_index(
        [&](const int i) {
          TLS &tls = all_tls.local();
          const Span<int> faces = nodes[i].faces();

          tls.new_hide.resize(faces.size());
          MutableSpan<bool> new_hide = tls.new_hide;
          gather_data_mesh(hide_poly.span.as_span(), faces, new_hide);
          calc_hide(faces, new_hide);
          if (array_utils::indexed_data_equal<bool>(hide_poly.span, faces, new_hide)) {
            return;
          }

          undo::push_node(depsgraph, object, &nodes[i], undo::Type::HideFace);
          scatter_data_mesh(new_hide.as_span(), faces, hide_poly.span);
          node_changed[i] = true;
        },
        exec_mode::grain_size(1));
  }
  else if (pbvh.type() == bke::pbvh::Type::Grids) {
    MutableSpan<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
    node_mask.foreach_index(
        [&](const int i) {
          TLS &tls = all_tls.local();
          const Span<int> faces = bke::pbvh::node_face_indices_calc_grids(
              *ss.subdiv_ccg, nodes[i], tls.face_indices);

          tls.new_hide.resize(faces.size());
          MutableSpan<bool> new_hide = tls.new_hide;
          gather_data_mesh(hide_poly.span.as_span(), faces, new_hide);
          calc_hide(faces, new_hide);
          if (array_utils::indexed_data_equal<bool>(hide_poly.span, faces, new_hide)) {
            return;
          }

          undo::push_node(depsgraph, object, &nodes[i], undo::Type::HideFace);
          scatter_data_mesh(new_hide.as_span(), faces, hide_poly.span);
          node_changed[i] = true;
        },
        exec_mode::grain_size(1));
  }

  hide_poly.finish();

  IndexMaskMemory memory;
  const IndexMask changed_nodes = IndexMask::from_bools(node_changed, memory);
  if (changed_nodes.is_empty()) {
    return;
  }
  hide::sync_all_from_faces(object);
  pbvh.tag_visibility_changed(node_mask);
}

static void show_all(Depsgraph &depsgraph, Object &object, const IndexMask &node_mask)
{
  switch (bke::object::pbvh_get(object)->type()) {
    case bke::pbvh::Type::Mesh:
      hide::mesh_show_all(depsgraph, object, node_mask);
      break;
    case bke::pbvh::Type::Grids:
      hide::grids_show_all(depsgraph, object, node_mask);
      break;
    case bke::pbvh::Type::BMesh:
      BLI_assert_unreachable();
      break;
  }
}

static wmOperatorStatus change_visibility_exec(bContext *C, wmOperator *op)
{
  const Scene &scene = *CTX_data_scene(C);
  Object &object = *CTX_data_active_object(C);
  if (!multires_sculpt_writer_entry_admitted(object)) {
    BKE_report(op->reports, RPT_ERROR, "Multires writer busy or recovery required");
    return OPERATOR_CANCELLED;
  }
  SculptSession &ss = *object.runtime->sculpt_session;
  Depsgraph &depsgraph = *CTX_data_depsgraph_pointer(C);

  Mesh *mesh = BKE_object_get_original_mesh(&object);
  BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);

  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);

  if (pbvh.type() == bke::pbvh::Type::BMesh) {
    /* Not supported for dyntopo. There is no active face. */
    return OPERATOR_CANCELLED;
  }

  const VisibilityMode mode = VisibilityMode(RNA_enum_get(op->ptr, "mode"));
  const int active_face_set = RNA_int_get(op->ptr, "active_face_set");
  const bool use_hr = visibility_have_master(object);
  if (rc2_visibility_enabled() && (!use_hr || !visibility_valid(object))) {
    BKE_report(op->reports,RPT_ERROR,"HR visibility requires a valid master and supported mesh");
    return OPERATOR_CANCELLED;
  }
  if (use_hr && (!visibility_valid(object) ||
      (!(mode == VisibilityMode::Toggle && visibility_any_hidden(object)) &&
       (active_face_set <= 0 || !hr_id_present(object, active_face_set))))) {
    BKE_report(op->reports, RPT_ERROR, "A valid HR master and a Face Set under the cursor are required");
    return OPERATOR_CANCELLED;
  }

  const MultiresModifierData *persistent_mmd=rc2_visibility_enabled()?rc2_source_master(object):nullptr;
  if (persistent_mmd &&
      (persistent_mmd->sculpt_face_set_level != persistent_mmd->totlvl ||
       !bke::multires_layers::faceset_master_valid(*persistent_mmd, mesh->corners_num) ||
       !bke::facesets_visibility_rc2::layout(*mesh,*persistent_mmd))) {
    BKE_report(op->reports,RPT_ERROR,"Persistent visibility requires a matching point-domain Face Set master; no change");
    return OPERATOR_CANCELLED;
  }
  undo::push_begin(scene, object, op);

  IndexMaskMemory memory;
  const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);

  if (use_hr && rc3_l0(object)) {
    if (!undo::capture_facesets_visibility(*mesh,*persistent_mmd,int(mode),active_face_set)) {
      undo::push_end(object);return OPERATOR_CANCELLED;
    }
    /* Capture every base face even when fine hidden bits have no L0 representation. */
    undo::push_nodes(depsgraph,object,node_mask,undo::Type::HideFace);
    const bool all=mode==VisibilityMode::Toggle && visibility_any_hidden(object);
    bke::facesets_visibility_rc2::change(*mesh,*persistent_mmd,int(mode),active_face_set,all);
    bke::facesets_visibility_rc2::project_faces(*mesh,*persistent_mmd);
    hide::sync_all_from_faces(object);
    pbvh.tag_visibility_changed(node_mask);
  }
  else if (use_hr) {
    if (persistent_mmd) {
      if (!undo::capture_facesets_visibility(*mesh,*persistent_mmd,int(mode),active_face_set)) {
        undo::push_end(object);
        BKE_report(op->reports,RPT_ERROR,"Cannot capture persistent visibility Undo");return OPERATOR_CANCELLED;
      }
      const bool show_all=mode==VisibilityMode::Toggle && hr_any_hidden(*ss.subdiv_ccg);
      /* First push native CCG Undo and tags. The persistent bitmap owns the
       * cross-level result and is exchanged together with this Undo step. */
      hr_visibility_update(depsgraph, object, node_mask, int(mode), active_face_set);
      bke::facesets_visibility_rc2::change(*mesh,*persistent_mmd,int(mode),active_face_set,show_all);
      std::vector<unsigned char> projected_grids;
      const bool projected = bke::facesets_visibility_rc2::project(
          *mesh, *persistent_mmd, *ss.subdiv_ccg, &projected_grids);
      BKE_pbvh_sync_visibility_from_verts(object);
      /* Native grid_hide_update/Show All already tags its own changed nodes.
       * Only add nodes whose live bits were subsequently changed by projection.
       * Keep the conservative global fallback on unsupported layouts. */
      if (projected && projected_grids.size() == size_t(ss.subdiv_ccg->grids_num)) {
        const auto leaves = pbvh.nodes<bke::pbvh::GridsNode>();
        IndexMaskMemory projected_memory;
        const IndexMask projected_nodes = IndexMask::from_predicate(
            node_mask, projected_memory, [&](const int node) {
              for (const int grid : leaves[node].grids()) {
                if (projected_grids[grid]) { return true; }
              }
              return false;
            }, exec_mode::grain_size(1));
        if (!projected_nodes.is_empty()) {
          pbvh.tag_visibility_changed(projected_nodes);
        }
      }
      else {
        pbvh.tag_visibility_changed(node_mask);
      }
    }
    else { hr_visibility_update(depsgraph, object, node_mask, int(mode), active_face_set); }
  }
  else {
    const bke::AttributeAccessor attributes = mesh->attributes();
    const VArraySpan<bool> hide_poly = *attributes.lookup<bool>(".hide_poly", bke::AttrDomain::Face);
    const VArraySpan<int> face_sets = *attributes.lookup<int>(".sculpt_face_set",
                                                              bke::AttrDomain::Face);

    switch (mode) {
      case VisibilityMode::Toggle: {
        if (hide_poly.contains(true) || face_sets.is_empty()) {
          show_all(depsgraph, object, node_mask);
        }
        else {
          face_hide_update(
              depsgraph, object, node_mask, [&](const Span<int> faces, MutableSpan<bool> hide) {
                for (const int i : hide.index_range()) {
                  hide[i] = face_sets[faces[i]] != active_face_set;
                }
              });
        }
        break;
      }
      case VisibilityMode::ShowActive:
        if (face_sets.is_empty()) {
          show_all(depsgraph, object, node_mask);
        }
        else {
          face_hide_update(
              depsgraph, object, node_mask, [&](const Span<int> faces, MutableSpan<bool> hide) {
                for (const int i : hide.index_range()) {
                  if (face_sets[faces[i]] == active_face_set) {
                    hide[i] = false;
                  }
                }
              });
        }
        break;
      case VisibilityMode::HideActive:
        if (face_sets.is_empty()) {
          face_hide_update(
              depsgraph, object, node_mask, [&](const Span<int> /*faces*/, MutableSpan<bool> hide) {
                hide.fill(true);
              });
        }
        else {
          face_hide_update(
              depsgraph, object, node_mask, [&](const Span<int> faces, MutableSpan<bool> hide) {
                for (const int i : hide.index_range()) {
                  if (face_sets[faces[i]] == active_face_set) {
                    hide[i] = true;
                  }
                }
              });
        }
        break;
    }

  }

  /* For modes that use the cursor active vertex, update the rotation origin for viewport
   * navigation. */
  if (ELEM(mode, VisibilityMode::Toggle, VisibilityMode::ShowActive)) {
    Paint *paint = BKE_paint_get_active_from_context(C);
    bke::PaintRuntime *paint_runtime = paint->runtime;
    if (std::holds_alternative<std::monostate>(ss.active_vert())) {
      paint_runtime->last_stroke_valid = false;
    }
    else {
      float location[3];
      copy_v3_v3(location, ss.active_vert_position(depsgraph, object));
      mul_m4_v3(object.object_to_world().ptr(), location);
      copy_v3_v3(paint_runtime->average_stroke_accum, location);
      paint_runtime->average_stroke_counter = 1;
      paint_runtime->last_stroke_valid = true;
    }
  }

  undo::push_end(object);

  pbvh.update_visibility(object);

  islands::invalidate(*object.runtime->sculpt_session);
  hide::tag_update_visibility(*C);

  return OPERATOR_FINISHED;
}

static wmOperatorStatus change_visibility_invoke(bContext *C, wmOperator *op, const wmEvent *event)
{
  Object &ob = *CTX_data_active_object(C);

  const View3D *v3d = CTX_wm_view3d(C);
  const Base *base = CTX_data_active_base(C);
  if (!BKE_base_is_visible(v3d, base)) {
    return OPERATOR_CANCELLED;
  }

  /* Update the active vertex and face set using the cursor position to avoid relying on the paint
   * cursor updates. */
  const float mval_fl[2] = {float(event->mval[0]), float(event->mval[1])};
  vert_random_access_ensure(ob);
  cursor_geometry_info_update(C, mval_fl, false);

  const bool use_hr = visibility_have_master(ob);
  if (use_hr && !visibility_valid(ob)) {
    BKE_report(op->reports, RPT_ERROR, "Invalid HR Face Set master; no visibility changed");
    return OPERATOR_CANCELLED;
  }
  const int active_face_set = use_hr ? hr_id_at_cursor(ob) : active_face_set_get(ob);
  RNA_int_set(op->ptr, "active_face_set", active_face_set);

  return change_visibility_exec(C, op);
}

void SCULPT_OT_face_set_change_visibility(wmOperatorType *ot)
{
  ot->name = "Face Sets Visibility";
  ot->idname = "SCULPT_OT_face_set_change_visibility";
  ot->description = "Change the visibility of the face sets of the sculpt";

  ot->exec = change_visibility_exec;
  ot->invoke = change_visibility_invoke;
  ot->poll = visibility_hr_or_base_poll;

  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_DEPENDS_ON_CURSOR;

  static EnumPropertyItem modes[] = {
      {int(VisibilityMode::Toggle),
       "TOGGLE",
       0,
       "Toggle Visibility",
       "Hide all face sets except for the active one"},
      {int(VisibilityMode::ShowActive),
       "SHOW_ACTIVE",
       0,
       "Show Active Face Set",
       "Show the active face set"},
      {int(VisibilityMode::HideActive),
       "HIDE_ACTIVE",
       0,
       "Hide Active Face Set",
       "Hide the active face set"},
      {0, nullptr, 0, nullptr, nullptr},
  };
  RNA_def_enum(ot->srna, "mode", modes, int(VisibilityMode::Toggle), "Mode", "");

  PropertyRNA *prop = RNA_def_int(
      ot->srna, "active_face_set", 0, 0, INT_MAX, "Active Face Set", "", 0, INT_MAX);
  RNA_def_property_flag(prop, PROP_SKIP_SAVE);
}

static wmOperatorStatus randomize_colors_exec(bContext *C, wmOperator * /*op*/)
{
  Object &ob = *CTX_data_active_object(C);

  const View3D *v3d = CTX_wm_view3d(C);
  const Base *base = CTX_data_active_base(C);
  if (!BKE_base_is_visible(v3d, base)) {
    return OPERATOR_CANCELLED;
  }

  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(ob);

  /* Dyntopo not supported. */
  if (pbvh.type() == bke::pbvh::Type::BMesh) {
    return OPERATOR_CANCELLED;
  }

  Mesh *mesh = id_cast<Mesh *>(ob.data);
  const bke::AttributeAccessor attributes = mesh->attributes();

  if (!attributes.contains(".sculpt_face_set")) {
    return OPERATOR_CANCELLED;
  }

  const VArray<int> face_sets = *attributes.lookup<int>(".sculpt_face_set", bke::AttrDomain::Face);
  const int random_index = clamp_i(mesh->faces_num * BLI_hash_int_01(mesh->face_sets_color_seed),
                                   0,
                                   max_ii(0, mesh->faces_num - 1));
  mesh->face_sets_color_default = face_sets[random_index];

  mesh->face_sets_color_seed += 1;

  IndexMaskMemory memory;
  const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);
  pbvh.tag_face_sets_changed(node_mask);

  tag_update_overlays(C);

  return OPERATOR_FINISHED;
}

void SCULPT_OT_face_sets_randomize_colors(wmOperatorType *ot)
{
  ot->name = "Randomize Face Sets Colors";
  ot->idname = "SCULPT_OT_face_sets_randomize_colors";
  ot->description = "Generates a new set of random colors to render the face sets in the viewport";

  ot->exec = randomize_colors_exec;
  ot->poll = sculpt_mode_poll;

  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

enum class EditMode {
  Grow = 0,
  Shrink = 1,
  DeleteGeometry = 2,
  FairPositions = 3,
  FairTangency = 4,
  SmoothBoundaryHR = 5,
  ExpandTopologyHR = 6,
  ExpandCurvatureHR = 7,
};

/* FACESETS_TOOLS_RC10: explicit master boundary edit, independent of geometric layers. */
struct RC10GridStage {
  int corner;
  int *ids = nullptr;
  ~RC10GridStage() { MEM_SAFE_DELETE(ids); }
};
static bool hr_edit_v17_requested(const Object &object)
{
  const char *flag = std::getenv("BLENDER_MULTIRES_FACESETS_EDIT_V17");
  return flag && flag[0] == '1' && flag[1] == '\0' &&
         !rc10_tools_enabled() && !rc2_visibility_enabled() && hr_tools_have_master(object);
}

static bool l0_boundary_v17_requested(const Object &object);

static bool rc10_edit_poll(bContext *C)
{
  if (!sculpt_mode_poll(C)) { return false; }
  const Object &object = *CTX_data_active_object(C);
  return rc10_tools_enabled() || hr_edit_v17_requested(object) ||
         l0_boundary_v17_requested(object) || base_face_sets_poll(C);
}

/* Exact-level synchronous categorical boundary step. Read the original
 * master throughout staging; never cascade into newly assigned samples.
 * Only changed grids and their PBVH Undo nodes are materialized. */
static wmOperatorStatus hr_boundary_edit_v17(bContext *C, wmOperator *op, const EditMode mode)
{
  const bool expand = ELEM(mode, EditMode::ExpandTopologyHR, EditMode::ExpandCurvatureHR);
  const bool curvature = mode == EditMode::ExpandCurvatureHR;
  const bool grow = mode == EditMode::Grow || expand;
  const bool smooth = mode == EditMode::SmoothBoundaryHR;
  const int steps = expand ? RNA_int_get(op->ptr, "expand_steps") :
                             RNA_int_get(op->ptr, "boundary_steps");
  const bool use_frontier = steps > 1;
  const float angle = curvature ? RNA_float_get(op->ptr, "expand_max_angle") : 180.0f;
  const float min_dot = std::cos(angle * 0.01745329251994329577f);
  Object &object = *CTX_data_active_object(C);
  Depsgraph &depsgraph = *CTX_data_ensure_evaluated_depsgraph(C);
  BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);
  if (!hr_tools_valid(object)) {
    BKE_report(op->reports, RPT_ERROR, "Invalid HR Face Set master");
    return OPERATOR_CANCELLED;
  }
  SculptSession &ss = *object.runtime->sculpt_session;
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  if (ss.cache || ss.filter_cache || mesh.id.us != 1 || mesh.id.lib || object.id.lib ||
      !(U.uiflag & USER_GLOBALUNDO) || U.undosteps <= 0) {
    BKE_report(op->reports, RPT_ERROR, "Use a local single-user mesh and Global Undo; finish the stroke first");
    return OPERATOR_CANCELLED;
  }
  const SubdivCCG &ccg = *ss.subdiv_ccg;
  MultiresModifierData &mmd = *ss.multires_modifier;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  const int side = key.grid_size, area = key.grid_area;
  const char *coarse_flag = std::getenv("BLENDER_MULTIRES_FACESETS_COARSE_EDIT_T09");
  const bool coarse = key.level < mmd.sculpt_face_set_level;
  if ((coarse && (!coarse_flag || std::strcmp(coarse_flag, "1") != 0)) ||
      key.level < 1 || key.level > mmd.sculpt_face_set_level ||
      mmd.sculpt_face_set_level != mmd.totlvl || mmd.totlvl > 13 ||
      side < 2 || area != int64_t(side) * side || int64_t(ccg.grids_num) * area > INT_MAX ||
      (!ccg.grid_hidden.is_empty() &&
       (ccg.grid_hidden.size() != ccg.grids_num || ccg.grid_hidden.group_size() != area))) {
    BKE_report(op->reports, RPT_ERROR, "Use the retained highest Sculpt Level for HR boundary edit V17");
    return OPERATOR_CANCELLED;
  }
  const int master_side = (1 << (mmd.sculpt_face_set_level - 1)) + 1;
  const int master_area = master_side * master_side;
  if (side > master_side || (master_side - 1) % (side - 1)) {
    BKE_report(op->reports, RPT_ERROR, "Incompatible retained Face Set sampling domain");
    return OPERATOR_CANCELLED;
  }
  const int stride = (master_side - 1) / (side - 1);
  const auto *retained_disps = coarse ? static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS)) : nullptr;
  const auto *retained_masks = coarse ? static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK)) : nullptr;
  if (coarse && (!retained_disps || ccg.dirty.masks || ccg.dirty.hidden ||
                 !bke::facesets_visibility_rc2::layout(mesh, mmd))) {
    BKE_report(op->reports, RPT_ERROR, "Retained protection unavailable; no boundary write");
    return OPERATOR_CANCELLED;
  }
  Array<bool> protected_grids(coarse ? ccg.grids_num : 0, false);
  if (coarse) {
    for (const int grid : IndexRange(ccg.grids_num)) {
      protected_grids[grid] = bke::facesets_visibility_rc2::retained_grid_protected(
          retained_disps[grid], retained_masks ? &retained_masks[grid] : nullptr, mmd.totlvl);
    }
  }
  if (curvature && ccg.normal_count_for_read() != int64_t(ccg.grids_num) * area) {
    BKE_report(op->reports, RPT_ERROR, "HR curvature expansion requires current CCG normals");
    return OPERATOR_CANCELLED;
  }
  const int active = RNA_int_get(op->ptr, "active_face_set");
  const bool modify_hidden = RNA_boolean_get(op->ptr, "modify_hidden");
  if (active <= 0 || !hr_id_present(object, active)) {
    BKE_report(op->reports, RPT_ERROR, "Choose a Face Set represented at the current level");
    return OPERATOR_CANCELLED;
  }
  /* SafeWrites is intentionally conservative for categorical edits:
   * any nonzero or nonfinite live mask is protected, including at the
   * retained level. Explicit modify_hidden retains its existing meaning. */
  const char *safe_writes = std::getenv("BLENDER_MULTIRES_FACESETS_SAFE_WRITES_V18");
  const bool protect_live_mask = safe_writes && std::strcmp(safe_writes, "1") == 0;
  if (protect_live_mask && !ccg.masks.is_empty() &&
      ccg.masks.size() != int64_t(ccg.grids_num) * area) {
    BKE_report(op->reports, RPT_ERROR, "Invalid live Mask layout; no boundary write");
    return OPERATOR_CANCELLED;
  }
  const auto visible = [&](const int grid, const int i) {
    return (!coarse || !protected_grids[grid]) &&
           (!protect_live_mask || ccg.masks.is_empty() ||
            ccg.masks[int64_t(grid) * area + i] == 0.0f) &&
           (modify_hidden || ccg.grid_hidden.is_empty() || !ccg.grid_hidden[grid][i]);
  };
  const auto id_at = [&](const int grid, const int i) {
    const auto &stored = mmd.sculpt_face_set_grids[grid];
    const int p = (i / side) * stride * master_side + (i % side) * stride;
    return stored.ids ? stored.ids[p] : stored.uniform_id;
  };
  /* Bound estimated staging + dense Undo ID payload. This is not a
   * process-RAM guarantee; allocator and other Undo overhead are separate. */
  constexpr int64_t budget = int64_t(512) * 1024 * 1024;
  const int64_t grid_bytes = int64_t(area) * sizeof(int);
  const int64_t master_grid_bytes = int64_t(master_area) * sizeof(int);
  const auto initialize_stage = [&](int *dst, const int grid) {
    const auto &old = mmd.sculpt_face_set_grids[grid];
    if (!old.ids) { std::fill_n(dst, area, old.uniform_id); }
    else if (!coarse) { std::copy_n(old.ids, area, dst); }
    else {
      for (const int i : IndexRange(area)) { dst[i] = id_at(grid, i); }
    }
  };
  const auto can_cross = [&](const int grid, const int i, const int other, const int j) {
    if (!curvature) { return true; }
    const float dot = math::dot(ccg.normal_sample_for_read(int64_t(grid) * area + i),
                                ccg.normal_sample_for_read(int64_t(other) * area + j));
    return std::isfinite(dot) && std::clamp(dot, -1.0f, 1.0f) >= min_dot;
  };
  if (use_frontier && int64_t(ccg.grids_num) * sizeof(int) >= budget) {
    BKE_report(op->reports, RPT_ERROR, "HR expansion grid index budget exceeded");
    return OPERATOR_CANCELLED;
  }
  std::vector<std::unique_ptr<RC10GridStage>> staged;
  Array<bool> changed_grids(ccg.grids_num, false);
  Array<int> stage_by_grid(use_frontier ? ccg.grids_num : 0, -1);
  std::vector<int> frontier, next_frontier;
  const auto extra_bytes = [&]() -> int64_t {
    return (int64_t(frontier.capacity()) + int64_t(next_frontier.capacity()) +
            int64_t(stage_by_grid.size())) * int64_t(sizeof(int));
  };
  const auto append_frontier = [&](std::vector<int> &dst, const int index,
                                   const int64_t stages) {
    if (dst.size() == dst.capacity()) {
      const int64_t used = stages * grid_bytes + extra_bytes();
      const int64_t room = (budget - used) / int64_t(sizeof(int));
      if (room <= 0) { return false; }
      const int64_t add = std::min(room, std::max(int64_t(64), int64_t(dst.capacity())));
      dst.reserve(dst.capacity() + size_t(add));
    }
    if (stages * grid_bytes + extra_bytes() > budget) { return false; }
    dst.push_back(index);
    return true;
  };
  SubdivCCGNeighbors adjacent;
  Vector<int> neighbors;
  for (const int grid : IndexRange(ccg.grids_num)) {
    const auto &old = mmd.sculpt_face_set_grids[grid];
    std::unique_ptr<RC10GridStage> stage;
    for (const int y : IndexRange(side)) {
      /* Uniform grids have no interior categorical boundaries. */
      const int step = (!old.ids && y > 0 && y < side - 1) ? side - 1 : 1;
      for (int x = 0; x < side; x += step) {
        const int i = y * side + x;
        const int current = id_at(grid, i);
        if (!visible(grid, i) || (!smooth && (grow ? current == active : current != active))) { continue; }
        int replacement = current;
        if (x > 0 && x < side - 1 && y > 0 && y < side - 1) {
          /* BKE's interior neighbors are exactly the four cardinal samples. */
          const int indices[4] = {i - side, i + side, i - 1, i + 1};
          int ids[4], count = 0;
          for (const int n : indices) {
            if (visible(grid, n) && can_cross(grid, i, grid, n)) { ids[count++] = id_at(grid, n); }
          }
          replacement = smooth ? facesets_v17_smooth_id(current, active, ids, count) :
                                 facesets_rc10_boundary_id(current, active, grow, ids, count);
        }
        else {
          BKE_subdiv_ccg_neighbor_coords_get(
              ccg, SubdivCCGCoord{grid, short(x), short(y)}, true, adjacent);
          neighbors.clear();
          /* Coincident CCG copies are not additional geometric neighbors.
           * Exclude their votes from majority smoothing; retain legacy
           * duplicate connectivity for Grow/Shrink. */
          const Span<SubdivCCGCoord> voting = smooth ? adjacent.unique() :
                                                          adjacent.coords.as_span();
          for (const auto &coord : voting) {
            const int n = int(coord.y) * side + coord.x;
            if (visible(coord.grid_index, n) && can_cross(grid, i, coord.grid_index, n)) {
              neighbors.append(id_at(coord.grid_index, n));
            }
          }
          replacement = smooth ?
              facesets_v17_smooth_id(current, active, neighbors.data(), int(neighbors.size())) :
              facesets_rc10_boundary_id(current, active, grow, neighbors.data(), int(neighbors.size()));
        }
        if (replacement == current) { continue; }
        if (!stage) {
          if ((int64_t(staged.size()) + 1) * grid_bytes + extra_bytes() > budget) {
            BKE_report(op->reports, RPT_ERROR, "HR boundary edit staging budget exceeded; no changes made");
            return OPERATOR_CANCELLED;
          }
          stage = std::make_unique<RC10GridStage>();
          stage->corner = grid;
          stage->ids = MEM_new_array_uninitialized<int>(area, "V17 staged Face Set grid");
          initialize_stage(stage->ids, grid);
        }
        stage->ids[i] = replacement;
        if (use_frontier &&
            !append_frontier(frontier, grid * area + i, int64_t(staged.size()) + 1)) {
          BKE_report(op->reports, RPT_ERROR, "HR expansion frontier budget exceeded; no changes made");
          return OPERATOR_CANCELLED;
        }
      }
    }
    if (stage) {
      changed_grids[grid] = true;
      if (use_frontier) { stage_by_grid[grid] = int(staged.size()); }
      staged.push_back(std::move(stage));
    }
  }
  /* The first step scans the unchanged master. Subsequent steps visit only
   * the preceding frontier, accumulating into staged copies. No live IDs
   * change before budget/Undo preflight and no same-step cascade occurs. */
  /* CCG seam neighbor lists are not guaranteed to be reciprocal. A
   * frontier built from changed samples can miss a reader on another
   * grid, making batched erosion differ from repeated native edits.
   * For correctness, scan the staged state synchronously on later
   * Shrink/Smooth passes. Store only actual decisions before applying. */
  for (int step = 1; !grow && step < steps && !frontier.empty(); ++step) {
    next_frontier.clear();
    const auto staged_id = [&](const int grid, const int i) {
      const int stage = stage_by_grid[grid];
      return stage >= 0 ? staged[stage]->ids[i] : id_at(grid, i);
    };
    std::vector<int> replacements;
    for (const int grid : IndexRange(ccg.grids_num)) {
      if (coarse && protected_grids[grid]) { continue; }
      const bool uniform = stage_by_grid[grid] < 0 && !mmd.sculpt_face_set_grids[grid].ids;
      for (const int y_scan : IndexRange(side)) {
        const int x_step = uniform && y_scan > 0 && y_scan < side - 1 ? side - 1 : 1;
        for (int x_scan = 0; x_scan < side; x_scan += x_step) {
        const int i = y_scan * side + x_scan;
        if (!visible(grid, i)) { continue; }
        const int current = staged_id(grid, i);
        if (!smooth && current != active) { continue; }
        const int x = i % side, y = i / side;
        neighbors.clear();
        if (x > 0 && x < side - 1 && y > 0 && y < side - 1) {
          for (const int n : {i - side, i + side, i - 1, i + 1}) {
            if (visible(grid, n)) { neighbors.append(staged_id(grid, n)); }
          }
        }
        else {
          BKE_subdiv_ccg_neighbor_coords_get(
              ccg, SubdivCCGCoord{grid, short(x), short(y)}, true, adjacent);
          const Span<SubdivCCGCoord> voting = smooth ? adjacent.unique() :
                                                          adjacent.coords.as_span();
          for (const auto &coord : voting) {
            const int n = int(coord.y) * side + coord.x;
            if (visible(coord.grid_index, n)) {
              neighbors.append(staged_id(coord.grid_index, n));
            }
          }
        }
        const int replacement = smooth ?
            facesets_v17_smooth_id(current, active, neighbors.data(), int(neighbors.size())) :
            facesets_rc10_boundary_id(current, active, false, neighbors.data(), int(neighbors.size()));
        if (replacement != current) {
          if (replacements.size() == replacements.capacity()) {
            const int64_t used = int64_t(staged.size()) * grid_bytes + extra_bytes() +
                                 int64_t(replacements.capacity()) * sizeof(int);
            const int64_t room = (budget - used) / (2 * int64_t(sizeof(int)));
            if (room <= 0) {
              BKE_report(op->reports, RPT_ERROR, "HR boundary decision budget exceeded; no changes made");
              return OPERATOR_CANCELLED;
            }
            const int64_t add = std::min(room, std::max(int64_t(64), int64_t(replacements.capacity())));
            replacements.reserve(replacements.capacity() + size_t(add));
          }
          if (!append_frontier(next_frontier, grid * area + i, int64_t(staged.size())) ||
              int64_t(staged.size()) * grid_bytes + extra_bytes() +
                  int64_t(replacements.capacity()) * sizeof(int) > budget) {
            BKE_report(op->reports, RPT_ERROR, "HR boundary decision budget exceeded; no changes made");
            return OPERATOR_CANCELLED;
          }
          replacements.push_back(replacement);
        }
        }
      }
    }
    const size_t changed_count = next_frontier.size();
    for (size_t pos = 0; pos < changed_count; ++pos) {
      const int index = next_frontier[pos], grid = index / area, i = index % area;
      int stage_index = stage_by_grid[grid];
      if (stage_index < 0) {
        if ((int64_t(staged.size()) + 1) * grid_bytes + extra_bytes() +
                int64_t(replacements.capacity()) * sizeof(int) > budget) {
          BKE_report(op->reports, RPT_ERROR, "HR boundary staging budget exceeded; no changes made");
          return OPERATOR_CANCELLED;
        }
        auto stage = std::make_unique<RC10GridStage>();
        stage->corner = grid;
        stage->ids = MEM_new_array_uninitialized<int>(area, "T09 staged Face Set boundary");
        initialize_stage(stage->ids, grid);
        stage_index = int(staged.size());
        stage_by_grid[grid] = stage_index;
        changed_grids[grid] = true;
        staged.push_back(std::move(stage));
      }
      staged[stage_index]->ids[i] = replacements[pos];
    }
    frontier.swap(next_frontier);
  }
  for (int step = 1; grow && step < steps && !frontier.empty(); ++step) {
    next_frontier.clear();
    for (const int index : frontier) {
      const int grid = index / area, i = index % area;
      const int x = i % side, y = i / side;
      const auto visit = [&](const int other, const int j) {
        if (other < 0 || other >= ccg.grids_num || j < 0 || j >= area ||
            !visible(other, j) || !can_cross(grid, i, other, j)) { return true; }
        int stage_index = stage_by_grid[other];
        if ((stage_index >= 0 ? staged[stage_index]->ids[j] : id_at(other, j)) == active) {
          return true;
        }
        if (stage_index < 0) {
          if ((int64_t(staged.size()) + 1) * grid_bytes + extra_bytes() > budget) {
            return false;
          }
          auto stage = std::make_unique<RC10GridStage>();
          stage->corner = other;
          stage->ids = MEM_new_array_uninitialized<int>(area, "V17 expanded Face Set grid");
          initialize_stage(stage->ids, other);
          stage_index = int(staged.size());
          stage_by_grid[other] = stage_index;
          changed_grids[other] = true;
          staged.push_back(std::move(stage));
        }
        if (!append_frontier(next_frontier, other * area + j, int64_t(staged.size()))) {
          return false;
        }
        staged[stage_index]->ids[j] = active;
        return true;
      };
      bool ok = true;
      if (x > 0 && x < side - 1 && y > 0 && y < side - 1) {
        const int indices[4] = {i - side, i + side, i - 1, i + 1};
        for (const int n : indices) { if (!visit(grid, n)) { ok = false; break; } }
      }
      else {
        BKE_subdiv_ccg_neighbor_coords_get(
            ccg, SubdivCCGCoord{grid, short(x), short(y)}, true, adjacent);
        for (const auto &coord : adjacent.coords) {
          if (!visit(coord.grid_index, int(coord.y) * side + coord.x)) {
            ok = false;
            break;
          }
        }
      }
      if (!ok) {
        BKE_report(op->reports, RPT_ERROR, "HR expansion staging/frontier budget exceeded; no changes made");
        return OPERATOR_CANCELLED;
      }
    }
    frontier.swap(next_frontier);
  }
  /* Frontier buffers are no longer needed during Undo capture. */
  std::vector<int>().swap(frontier);
  std::vector<int>().swap(next_frontier);
  stage_by_grid = Array<int>();
  /* A multi-pass smooth can return a grid to its original state. Do not
   * capture Undo or invalidate its draw cache for a net no-op. */
  if (steps > 1) {
    staged.erase(std::remove_if(staged.begin(), staged.end(), [&](const auto &stage) {
      bool same = true;
      for (const int i : IndexRange(area)) {
        if (stage->ids[i] != id_at(stage->corner, i)) { same = false; break; }
      }
      if (same) { changed_grids[stage->corner] = false; }
      return same;
    }), staged.end());
  }
  if (staged.empty()) {
    std::printf("[FACESETS_EDIT_V17] mode=%s active=%d grids=0 reason=NO_CATEGORY_CHANGE\n",
                smooth ? "SMOOTH_BOUNDARY" : (expand ? "EXPAND" : (grow ? "GROW" : "SHRINK")),
                active);
    std::fflush(stdout);
    return OPERATOR_FINISHED;
  }
  auto &tree = *bke::object::pbvh_get(object);
  IndexMaskMemory memory;
  const IndexMask nodes = bke::pbvh::all_leaf_nodes(tree, memory);
  const auto leaves = tree.nodes<bke::pbvh::GridsNode>();
  const IndexMask affected = IndexMask::from_predicate(
      nodes, memory, [&](const int node) {
        for (const int grid : leaves[node].grids()) {
          if (changed_grids[grid]) { return true; }
        }
        return false;
      }, exec_mode::grain_size(1));
  int64_t undo_grids = 0;
  affected.foreach_index([&](const int node) { undo_grids += leaves[node].grids().size(); });
  if (affected.is_empty() ||
      (int64_t(staged.size()) + undo_grids) * master_grid_bytes +
          (coarse ? grid_bytes : 0) > budget) {
    BKE_report(op->reports, RPT_ERROR, "HR boundary edit estimated staging and Undo budget exceeded; no changes made");
    return OPERATOR_CANCELLED;
  }
  /* Lift each coarse decision to the retained point domain before any Undo
   * or live write. Replace only the original category inside its footprint. */
  if (coarse) {
    for (auto &stage : staged) {
      const auto &old = mmd.sculpt_face_set_grids[stage->corner];
      int *fine = MEM_new_array_uninitialized<int>(master_area, "T09 retained boundary stage");
      for (const int y : IndexRange(master_side)) {
        for (const int x : IndexRange(master_side)) {
          const int i = facesets_t09_lift_index(x, y, side, stride);
          const int p = y * master_side + x;
          const int source = id_at(stage->corner, i);
          const int value = old.ids ? old.ids[p] : old.uniform_id;
          fine[p] = facesets_t09_lift_id(value, source, stage->ids[i]);
        }
      }
      MEM_SAFE_DELETE(stage->ids);
      stage->ids = fine;
    }
  }
  const int node_count = tree.nodes_num();
  undo::push_begin(*CTX_data_scene(C), object, op);
  undo::push_nodes(depsgraph, object, affected, undo::Type::FaceSet);
  mesh.runtime->multires_master_writes.before_face_set_write();
  for (auto &stage : staged) {
    auto &stored = mmd.sculpt_face_set_grids[stage->corner];
    const int first = stage->ids[0];
    const bool uniform = std::all_of(stage->ids, stage->ids + master_area,
                                     [&](const int id) { return id == first; });
    MEM_SAFE_DELETE(stored.ids);
    if (uniform) {
      stored.uniform_id = first;
      stored.totid = 0;
    }
    else {
      stored.ids = stage->ids;
      stage->ids = nullptr;
      stored.totid = master_area;
    }
  }
  tree.tag_face_sets_changed(affected);
  undo::push_end(object);
  if (auto *current_tree = bke::object::pbvh_get(object);
      current_tree == &tree && current_tree->nodes_num() == node_count) {
    current_tree->tag_face_sets_changed(affected);
  }
  WM_event_add_notifier(C, NC_OBJECT | ND_DRAW, &object);
  WM_event_add_notifier(C, NC_SPACE | ND_SPACE_VIEW3D, nullptr);
  ed::sculpt_paint::face_set_overlay_check(*C, *op);
  std::printf("[FACESETS_EDIT_V17] mode=%s grids=%lld undo_grids=%lld nodes=%lld\n",
              smooth ? "SMOOTH_BOUNDARY" : (expand ? (curvature ? "EXPAND_CURVATURE" :
                  "EXPAND_TOPOLOGY") : (grow ? "GROW" : "SHRINK")),
              static_cast<long long>(staged.size()),
              static_cast<long long>(undo_grids), static_cast<long long>(affected.size()));
  std::fflush(stdout);
  return OPERATOR_FINISHED;
}
static wmOperatorStatus rc10_grow_shrink(bContext *C, wmOperator *op, const bool grow)
{
  Object &object = *CTX_data_active_object(C);
  auto &depsgraph = *CTX_data_ensure_evaluated_depsgraph(C);
  BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  auto *mmd = const_cast<MultiresModifierData *>(rc2_source_master(object));
  auto *ss = object.runtime->sculpt_session;
  auto *tree = bke::object::pbvh_get(object);
  if (!mmd || !ss || !tree || ss->cache || ss->filter_cache || mesh.id.us != 1 ||
      !bke::facesets_rc1::eligible(object,mesh,*mmd) ||
      !bke::multires_layers::faceset_master_valid(*mmd,mesh.corners_num) ||
      mmd->sculpt_face_set_level < mmd->totlvl || mmd->sculpt_face_set_level > 8 ||
      tree->type() == bke::pbvh::Type::BMesh || (!(U.uiflag & USER_GLOBALUNDO) || U.undosteps<=0)) {
    BKE_report(op->reports,RPT_ERROR,"Grow/Shrink requires a local valid HR master and Global Undo; finish the stroke first");
    return OPERATOR_CANCELLED;
  }
  const int active = RNA_int_get(op->ptr,"active_face_set");
  const bool modify_hidden = RNA_boolean_get(op->ptr,"modify_hidden");
  if (active <= 0) { BKE_report(op->reports,RPT_ERROR,"Choose a visible Face Set");return OPERATOR_CANCELLED; }
  const bool l0 = tree->type() == bke::pbvh::Type::Mesh && mmd->sculptlvl == 0;
  if (!l0 && (tree->type()!=bke::pbvh::Type::Grids || !ss->subdiv_ccg)) { return OPERATOR_CANCELLED; }
  const int master_side=(1<<(mmd->sculpt_face_set_level-1))+1;
  const int64_t master_area=int64_t(master_side)*master_side;
  if (int64_t(mesh.corners_num)*master_area > 16777216) {
    BKE_report(op->reports,RPT_ERROR,"Retained Face Set master exceeds the audited RC10 sample limit");return OPERATOR_CANCELLED;
  }
  IndexMaskMemory memory;
  const IndexMask nodes=bke::pbvh::all_leaf_nodes(*tree,memory);
  if (nodes.is_empty()) { return OPERATOR_CANCELLED; }
  Vector<int> neighbors;
  if (l0) {
    const auto faces=mesh.faces();
    const auto verts=mesh.corner_verts();
    const auto vert_faces=mesh.vert_to_face_map();
    const auto hidden=*mesh.attributes().lookup_or_default<bool>(".hide_poly",bke::AttrDomain::Face,false);
    Array<int> before(mesh.faces_num),after(mesh.faces_num);
    bool present=false,changed=false;
    for (const int f:faces.index_range()) { before[f]=bke::facesets_visibility_rc2::face_id(mesh,*mmd,f);present|=before[f]==active; }
    Vector<int> corners;
    for (const int f:faces.index_range()) {
      after[f]=before[f];
      if (!modify_hidden && hidden[f]) { continue; }
      neighbors.clear();
      for (const int v:verts.slice(faces[f])) {
        for (const int other:vert_faces[v]) {
          if (other!=f && (modify_hidden || !hidden[other])) { neighbors.append(before[other]); }
        }
      }
      after[f]=facesets_rc10_boundary_id(before[f],active,grow,neighbors.data(),neighbors.size());
      /* Until L0 has a lossless mixed-grid projection, do not flatten
       * retained categories unrelated to the coarse source face. */
      if (after[f]!=before[f]) {
        for (const int c:faces[f]) {
          const auto &grid=mmd->sculpt_face_set_grids[c];
          const bool same=grid.ids ?
              std::all_of(grid.ids,grid.ids+grid.totid,
                          [&](const int id) { return id==before[f]; }) :
              grid.uniform_id==before[f];
          if (!same) { after[f]=before[f]; break; }
        }
      }
      if (after[f]!=before[f]) { changed=true;for (const int c:faces[f]) { corners.append(c); } }
    }
    if (!present) { BKE_report(op->reports,RPT_ERROR,"Face Set is not represented at L0");return OPERATOR_CANCELLED; }
    if (!changed) { return OPERATOR_FINISHED; }
    undo::push_begin(*CTX_data_scene(C),object,op);
    if (const char *error=undo::capture_facesets_l0_master(*mmd,mesh.corners_num,corners.as_span())) {
      undo::push_end(object);BKE_report(op->reports,RPT_ERROR,error);return OPERATOR_CANCELLED;
    }
    undo::push_nodes(depsgraph,object,nodes,undo::Type::FaceSet);
    mesh.runtime->multires_master_writes.before_face_set_write();
    auto base=ensure_face_sets_mesh(mesh);
    for (const int f:faces.index_range()) {
      if (after[f]==before[f]) { continue; }
      base.span[f]=after[f];
      for (const int c:faces[f]) {
        auto &grid=mmd->sculpt_face_set_grids[c];
        MEM_SAFE_DELETE(grid.ids);grid.totid=0;grid.level=mmd->sculpt_face_set_level;grid.uniform_id=after[f];
      }
    }
    base.finish();
  }
  else {
    const auto &ccg=*ss->subdiv_ccg;
    const CCGKey key=BKE_subdiv_ccg_key_top_level(ccg);
    const int side=key.grid_size,area=key.grid_area;
    if (side<2 || side>master_side || (master_side-1)%(side-1) || ccg.grids_num!=mesh.corners_num) { return OPERATOR_CANCELLED; }
    const int total=ccg.grids_num*area;
    Array<int> before(total),after(total);
    auto visible=[&](const int index) { return modify_hidden || ccg.grid_hidden.is_empty() || !ccg.grid_hidden[index/area][index%area]; };
    bool present=false;
    for (const int i:IndexRange(total)) { before[i]=hr_id_at_sample(object,key,i/area,i%area);present|=before[i]==active; }
    if (!present) { BKE_report(op->reports,RPT_ERROR,"Face Set is not represented at this Sculpt Level");return OPERATOR_CANCELLED; }
    SubdivCCGNeighbors adjacent;
    for (const int i:IndexRange(total)) {
      after[i]=before[i];if (!visible(i)) { continue; }
      BKE_subdiv_ccg_neighbor_coords_get(ccg,SubdivCCGCoord::from_index(key,i),true,adjacent);
      neighbors.clear();
      for (const auto &coord:adjacent.coords) { const int n=coord.to_index(key);if (visible(n)) { neighbors.append(before[n]); } }
      after[i]=facesets_rc10_boundary_id(before[i],active,grow,neighbors.data(),neighbors.size());
    }
    const auto *visibility=static_cast<const MDisps *>(CustomData_get_layer(&mesh.corner_data,CD_MDISPS));
    if (!modify_hidden && !bke::facesets_visibility_rc2::layout(mesh,*mmd)) {
      BKE_report(op->reports,RPT_ERROR,"Cannot protect hidden samples: invalid persistent visibility layout");return OPERATOR_CANCELLED;
    }
    const int visibility_side=(1<<(mmd->totlvl-1))+1;
    const int stride=(master_side-1)/(side-1);
    const int visibility_stride=(master_side-1)/(visibility_side-1);
    std::vector<std::unique_ptr<RC10GridStage>> staged;
    for (const int c:IndexRange(mesh.corners_num)) {
      const auto &old=mmd->sculpt_face_set_grids[c];
      std::unique_ptr<RC10GridStage> stage;
      for (int y=0;y<master_side;y++) {
        const int sy=std::min((y+stride/2)/stride,side-1);
        for (int x=0;x<master_side;x++) {
          const int sx=std::min((x+stride/2)/stride,side-1);
          const int low=c*area+sy*side+sx;
          if (after[low]==before[low]) { continue; }
          if (!modify_hidden && visibility[c].hidden) {
            const int vx=std::min((x+visibility_stride/2)/visibility_stride,visibility_side-1);
            const int vy=std::min((y+visibility_stride/2)/visibility_stride,visibility_side-1);
            if (BLI_BITMAP_TEST_BOOL(visibility[c].hidden,vy*visibility_side+vx)) { continue; }
          }
          const int p=y*master_side+x,old_id=old.ids?old.ids[p]:old.uniform_id;
          /* A coarse boundary decision may replace its source category,
           * but must not erase unrelated fine categories inside its footprint. */
          if (old_id!=before[low] || old_id==after[low]) { continue; }
          if (!stage) {
            stage=std::make_unique<RC10GridStage>();stage->corner=c;
            stage->ids=MEM_new_array_uninitialized<int>(master_area,"RC10 staged Face Set grid");
            for (int j=0;j<master_area;j++) { stage->ids[j]=old.ids?old.ids[j]:old.uniform_id; }
          }
          stage->ids[p]=after[low];
        }
      }
      if (stage) { staged.push_back(std::move(stage)); }
    }
    if (staged.empty()) { return OPERATOR_FINISHED; }
    undo::push_begin(*CTX_data_scene(C),object,op);
    /* Capture complete old master values before publishing any staged grid. */
    undo::push_nodes(depsgraph,object,nodes,undo::Type::FaceSet);
    mesh.runtime->multires_master_writes.before_face_set_write();
    for (auto &stage:staged) {
      auto &grid=mmd->sculpt_face_set_grids[stage->corner];
      MEM_SAFE_DELETE(grid.ids);grid.ids=stage->ids;stage->ids=nullptr;
      grid.totid=int(master_area);grid.level=mmd->sculpt_face_set_level;
    }
  }
  tree->tag_face_sets_changed(nodes);
  undo::push_end(object);
  /* Face Set edits must not flush/recompose geometric layers. */
  tree->tag_face_sets_changed(nodes);
  WM_event_add_notifier(C,NC_OBJECT|ND_DRAW,&object);
  tag_update_overlays(C);
  return OPERATOR_FINISHED;
}

static void edit_grow_shrink(const Depsgraph &depsgraph,
                             const Scene &scene,
                             Object &object,
                             const EditMode mode,
                             const int active_face_set_id,
                             const bool modify_hidden,
                             wmOperator *op)
{
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  const OffsetIndices faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();
  const GroupedSpan<int> vert_to_face_map = mesh.vert_to_face_map();
  const bke::AttributeAccessor attributes = mesh.attributes();

  BLI_assert(attributes.contains(".sculpt_face_set"));

  const VArraySpan<bool> hide_poly = *attributes.lookup<bool>(".hide_poly", bke::AttrDomain::Face);
  Array<int> prev_face_sets = duplicate_face_sets(mesh);

  undo::push_begin(scene, object, op);

  IndexMaskMemory memory;
  const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);
  face_sets_update(
      depsgraph, object, node_mask, [&](const Span<int> indices, MutableSpan<int> face_sets) {
        for (const int i : indices.index_range()) {
          const int face = indices[i];
          if (!modify_hidden && !hide_poly.is_empty() && hide_poly[face]) {
            continue;
          }
          if (mode == EditMode::Grow) {
            for (const int vert : corner_verts.slice(faces[face])) {
              for (const int neighbor_face_index : vert_to_face_map[vert]) {
                if (neighbor_face_index == face) {
                  continue;
                }
                if (prev_face_sets[neighbor_face_index] == active_face_set_id) {
                  face_sets[i] = active_face_set_id;
                }
              }
            }
          }
          else {
            if (prev_face_sets[face] == active_face_set_id) {
              for (const int vert_i : corner_verts.slice(faces[face])) {
                for (const int neighbor_face_index : vert_to_face_map[vert_i]) {
                  if (neighbor_face_index == face) {
                    continue;
                  }
                  if (prev_face_sets[neighbor_face_index] != active_face_set_id) {
                    face_sets[i] = prev_face_sets[neighbor_face_index];
                  }
                }
              }
            }
          }
        }
      });

  undo::push_end(object);
}

static bool check_single_face_set(const Object &object, const bool check_visible_only)
{
  const Mesh &mesh = *id_cast<const Mesh *>(object.data);
  const bke::AttributeAccessor attributes = mesh.attributes();
  const VArraySpan<bool> hide_poly = *attributes.lookup<bool>(".hide_poly", bke::AttrDomain::Face);
  const VArraySpan<int> face_sets = *attributes.lookup<int>(".sculpt_face_set",
                                                            bke::AttrDomain::Face);

  if (face_sets.is_empty()) {
    return true;
  }
  int first_face_set = face_set_none_id;
  if (check_visible_only) {
    for (const int i : face_sets.index_range()) {
      if (!hide_poly.is_empty() && hide_poly[i]) {
        continue;
      }
      first_face_set = face_sets[i];
      break;
    }
  }
  else {
    first_face_set = face_sets[0];
  }

  if (first_face_set == face_set_none_id) {
    return true;
  }

  for (const int i : face_sets.index_range()) {
    if (check_visible_only && !hide_poly.is_empty() && hide_poly[i]) {
      continue;
    }
    if (face_sets[i] != first_face_set) {
      return false;
    }
  }
  return true;
}

static void delete_geometry(Object &ob, const int active_face_set_id, const bool modify_hidden)
{
  Mesh &mesh = *id_cast<Mesh *>(ob.data);
  const bke::AttributeAccessor attributes = mesh.attributes();
  const VArraySpan<bool> hide_poly = *attributes.lookup<bool>(".hide_poly", bke::AttrDomain::Face);
  const VArraySpan<int> face_sets = *attributes.lookup<int>(".sculpt_face_set",
                                                            bke::AttrDomain::Face);

  const BMAllocTemplate allocsize = BMALLOC_TEMPLATE_FROM_ME(&mesh);
  BMeshCreateParams create_params{};
  create_params.use_toolflags = true;
  BMesh *bm = BM_mesh_create(&allocsize, &create_params);

  BMeshFromMeshParams convert_params{};
  convert_params.calc_vert_normal = true;
  convert_params.calc_face_normal = true;
  BM_mesh_bm_from_me(bm, &mesh, &convert_params);

  BM_mesh_elem_table_init(bm, BM_FACE);
  BM_mesh_elem_table_ensure(bm, BM_FACE);
  BM_mesh_elem_hflag_disable_all(bm, BM_VERT | BM_EDGE | BM_FACE, BM_ELEM_TAG, false);
  BMIter iter;
  BMFace *f;
  BM_ITER_MESH (f, &iter, bm, BM_FACES_OF_MESH) {
    const int face_index = BM_elem_index_get(f);
    if (!modify_hidden && !hide_poly.is_empty() && hide_poly[face_index]) {
      continue;
    }
    BM_elem_flag_set(f, BM_ELEM_TAG, face_sets[face_index] == active_face_set_id);
  }
  BM_mesh_delete_hflag_context(bm, BM_ELEM_TAG, DEL_FACES);
  BM_mesh_elem_hflag_disable_all(bm, BM_VERT | BM_EDGE | BM_FACE, BM_ELEM_TAG, false);

  BMeshToMeshParams bmesh_to_mesh_params{};
  bmesh_to_mesh_params.calc_object_remap = false;
  BM_mesh_bm_to_me(nullptr, bm, &mesh, &bmesh_to_mesh_params);

  BM_mesh_free(bm);
}

static void edit_fairing(const Depsgraph &depsgraph,
                         const Sculpt &sd,
                         Object &ob,
                         const int active_face_set_id,
                         const eMeshFairingDepth fair_order,
                         const float strength)
{
  SculptSession &ss = *ob.runtime->sculpt_session;
  Mesh &mesh = *id_cast<Mesh *>(ob.data);
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(ob);
  boundary::ensure_boundary_info(ob);

  const PositionDeformData position_data(depsgraph, ob);
  const Span<float3> positions = position_data.eval;
  const GroupedSpan<int> vert_to_face_map = mesh.vert_to_face_map();
  const BitSpan boundary_verts = ss.boundary_info_cache->verts;
  const bke::AttributeAccessor attributes = mesh.attributes();
  const VArraySpan hide_poly = *attributes.lookup<bool>(".hide_poly", bke::AttrDomain::Face);
  const VArraySpan face_sets = *attributes.lookup<int>(".sculpt_face_set", bke::AttrDomain::Face);

  Array<bool> fair_verts(positions.size(), false);
  for (const int vert : positions.index_range()) {
    if (boundary::vert_is_boundary(vert_to_face_map, hide_poly, boundary_verts, vert)) {
      continue;
    }
    if (!vert_has_face_set(vert_to_face_map, face_sets, vert, active_face_set_id)) {
      continue;
    }
    if (!vert_has_unique_face_set(vert_to_face_map, face_sets, vert)) {
      continue;
    }
    fair_verts[vert] = true;
  }

  Array<float3> new_positions = positions;
  BKE_mesh_prefair_and_fair_verts(&mesh, new_positions, fair_verts.data(), fair_order);

  struct LocalData {
    Vector<float3> translations;
  };

  IndexMaskMemory memory;
  const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);
  MutableSpan<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();

  threading::EnumerableThreadSpecific<LocalData> all_tls;
  node_mask.foreach_index(
      [&](const int i) {
        LocalData &tls = all_tls.local();
        const Span<int> verts = nodes[i].verts();
        tls.translations.resize(verts.size());
        const MutableSpan<float3> translations = tls.translations;
        for (const int i : verts.index_range()) {
          translations[i] = new_positions[verts[i]] - positions[verts[i]];
        }
        scale_translations(translations, strength);
        clip_and_lock_translations(sd, ss, positions, verts, translations);
        position_data.deform(translations, verts);
      },
      exec_mode::grain_size(1));
}

static bool edit_is_operation_valid(const Object &object,
                                    const EditMode mode,
                                    const bool modify_hidden)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  if (pbvh.type() == bke::pbvh::Type::BMesh) {
    /* Dyntopo is not supported. */
    return false;
  }

  if (mode == EditMode::DeleteGeometry) {
    if (pbvh.type() == bke::pbvh::Type::Grids) {
      /* Modification of base mesh geometry requires special remapping of multi-resolution
       * displacement, which does not happen here.
       * Disable delete operation. It can be supported in the future by doing similar displacement
       * data remapping as what happens in the mesh edit mode. */
      return false;
    }
    if (check_single_face_set(object, !modify_hidden)) {
      /* Cancel the operator if the mesh only contains one face set to avoid deleting the
       * entire object. */
      return false;
    }
  }

  if (ELEM(mode, EditMode::FairPositions, EditMode::FairTangency)) {
    if (pbvh.type() == bke::pbvh::Type::Grids) {
      /* TODO: Multi-resolution topology representation using grids and duplicates can't be used
       * directly by the fair algorithm. Multi-resolution topology needs to be exposed in a
       * different way or converted to a mesh for this operation. */
      return false;
    }
  }

  if (ELEM(mode, EditMode::Grow, EditMode::Shrink)) {
    if (pbvh.type() == bke::pbvh::Type::Mesh) {
      const Mesh &mesh = *id_cast<Mesh *>(object.data);
      const bke::AttributeAccessor attributes = mesh.attributes();
      if (!attributes.contains(".sculpt_face_set")) {
        /* If a mesh does not have the face set attribute, growing or shrinking the face set will
         * have no effect, exit early in this case. */
        return false;
      }
    }
  }

  return true;
}

static void edit_modify_geometry(
    bContext *C, Object &ob, const int active_face_set, const bool modify_hidden, wmOperator *op)
{
  const Scene &scene = *CTX_data_scene(C);
  Mesh *mesh = id_cast<Mesh *>(ob.data);
  undo::geometry_begin(scene, ob, op);
  delete_geometry(ob, active_face_set, modify_hidden);
  undo::geometry_end(ob);
  BKE_sculptsession_free_pbvh(ob);
  BKE_mesh_batch_cache_dirty_tag(mesh, BKE_MESH_BATCH_DIRTY_ALL);
  DEG_id_tag_update(&ob.id, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_GEOM | ND_DATA, mesh);
}

static void edit_modify_coordinates(
    bContext *C, Object &ob, const int active_face_set, const EditMode mode, wmOperator *op)
{
  const Scene &scene = *CTX_data_scene(C);
  const Depsgraph &depsgraph = *CTX_data_depsgraph_pointer(C);
  const Sculpt &sd = *CTX_data_tool_settings(C)->sculpt;
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(ob);
  IndexMaskMemory memory;
  const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);

  const float strength = RNA_float_get(op->ptr, "strength");

  undo::push_begin(scene, ob, op);
  undo::push_nodes(depsgraph, ob, node_mask, undo::Type::Position);

  switch (mode) {
    case EditMode::FairPositions:
      edit_fairing(depsgraph, sd, ob, active_face_set, MESH_FAIRING_DEPTH_POSITION, strength);
      break;
    case EditMode::FairTangency:
      edit_fairing(depsgraph, sd, ob, active_face_set, MESH_FAIRING_DEPTH_TANGENCY, strength);
      break;
    default:
      BLI_assert_unreachable();
  }

  pbvh.tag_positions_changed(node_mask);
  pbvh.update_bounds(depsgraph, ob);
  flush_update_step(C, UpdateType::Position);
  flush_update_done(C, ob, UpdateType::Position);
  undo::push_end(ob);
}

static bool edit_op_init(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  Depsgraph *depsgraph = CTX_data_ensure_evaluated_depsgraph(C);
  const EditMode mode = EditMode(RNA_enum_get(op->ptr, "mode"));
  const bool modify_hidden = RNA_boolean_get(op->ptr, "modify_hidden");

  if (!edit_is_operation_valid(*ob, mode, modify_hidden)) {
    return false;
  }

  BKE_sculpt_update_object_for_edit(depsgraph, ob, false);

  return true;
}

/* L0 uses base topology, but publishes only the source category in each
 * retained corner grid. Capture both domains before modifying either. */
static bool l0_boundary_v17_requested(const Object &object)
{
  const char *edit = std::getenv("BLENDER_MULTIRES_FACESETS_EDIT_V17");
  const char *coarse = std::getenv("BLENDER_MULTIRES_FACESETS_COARSE_EDIT_T09");
  const auto *mmd = bke::facesets_visibility_rc2::modifier(object);
  return edit && std::strcmp(edit, "1") == 0 && coarse &&
         std::strcmp(coarse, "1") == 0 &&
         bke::facesets_visibility_rc2::legacy_l0_bridge_enabled() &&
         !rc10_tools_enabled() && !rc2_visibility_enabled() && mmd &&
         mmd->sculptlvl == 0 && mmd->totlvl > 0;
}

static wmOperatorStatus l0_boundary_edit_v17(bContext *C, wmOperator *op, const EditMode mode)
{
  Object &object = *CTX_data_active_object(C);
  Depsgraph &depsgraph = *CTX_data_ensure_evaluated_depsgraph(C);
  BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  auto *mmd = const_cast<MultiresModifierData *>(bke::facesets_visibility_rc2::modifier(object));
  auto *tree = bke::object::pbvh_get(object);
  const auto *ss = object.runtime->sculpt_session;
  if (!mmd || !tree || tree->type() != bke::pbvh::Type::Mesh || !ss ||
      ss->cache || ss->filter_cache || !(U.uiflag & USER_GLOBALUNDO) || U.undosteps <= 0 ||
      !bke::facesets_visibility_rc2::legacy_l0_bridge_valid(object, mesh, *mmd)) {
    BKE_report(op->reports, RPT_ERROR, "Invalid L0 boundary master or Undo state");
    return OPERATOR_CANCELLED;
  }
  const int active = RNA_int_get(op->ptr, "active_face_set");
  const bool smooth = mode == EditMode::SmoothBoundaryHR;
  const bool grow = ELEM(mode, EditMode::Grow, EditMode::ExpandTopologyHR);
  const int steps = mode == EditMode::ExpandTopologyHR ? RNA_int_get(op->ptr, "expand_steps") :
                                                         RNA_int_get(op->ptr, "boundary_steps");
  const auto faces = mesh.faces();
  const auto verts = mesh.corner_verts();
  const auto vert_faces = mesh.vert_to_face_map();
  const auto attrs = mesh.attributes();
  const auto base_ids = *attrs.lookup_or_default<int>(".sculpt_face_set", bke::AttrDomain::Face, 1);
  const auto hidden = *attrs.lookup_or_default<bool>(".hide_poly", bke::AttrDomain::Face, false);
  const auto mask = *attrs.lookup_or_default<float>(".sculpt_mask", bke::AttrDomain::Point, 0.0f);
  const auto *disps = static_cast<const MDisps *>(CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  const auto *masks = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  if (!disps || active <= 0) { return OPERATOR_CANCELLED; }
  Array<int> original(mesh.faces_num), current(mesh.faces_num), next(mesh.faces_num);
  Array<bool> protected_faces(mesh.faces_num, false);
  bool present = false;
  for (const int face : faces.index_range()) {
    original[face] = current[face] = base_ids[face];
    bool blocked = hidden[face] ||
        bke::facesets_visibility_rc2::face_id(mesh, *mmd, face) != original[face];
    for (const int corner : faces[face]) {
      const float value = mask[verts[corner]];
      if (!std::isfinite(value) || value != 0.0f ||
          bke::facesets_visibility_rc2::retained_grid_protected(
              disps[corner], masks ? &masks[corner] : nullptr, mmd->totlvl)) {
        blocked = true;
        break;
      }
    }
    protected_faces[face] = blocked;
    present |= !blocked && original[face] == active;
  }
  if (!present) {
    BKE_report(op->reports, RPT_ERROR, "Choose an unprotected Face Set represented at L0");
    return OPERATOR_CANCELLED;
  }
  std::vector<int> adjacent;
  Vector<int> votes;
  for (int step = 0; step < steps; ++step) {
    bool any = false;
    for (const int face : faces.index_range()) {
      next[face] = current[face];
      if (protected_faces[face]) { continue; }
      adjacent.clear();
      for (const int vertex : verts.slice(faces[face])) {
        for (const int other : vert_faces[vertex]) {
          if (other != face && !protected_faces[other]) { adjacent.push_back(other); }
        }
      }
      std::sort(adjacent.begin(), adjacent.end());
      adjacent.erase(std::unique(adjacent.begin(), adjacent.end()), adjacent.end());
      votes.clear();
      for (const int other : adjacent) { votes.append(current[other]); }
      next[face] = smooth ?
          facesets_v17_smooth_id(current[face], active, votes.data(), int(votes.size())) :
          facesets_rc10_boundary_id(current[face], active, grow, votes.data(), int(votes.size()));
      any |= next[face] != current[face];
    }
    std::swap(current, next);
    if (!any) { break; }
  }
  Vector<int> corners;
  for (const int face : faces.index_range()) {
    if (current[face] != original[face]) {
      for (const int corner : faces[face]) { corners.append(corner); }
    }
  }
  if (corners.is_empty()) { return OPERATOR_FINISHED; }
  IndexMaskMemory memory;
  const IndexMask nodes = bke::pbvh::all_leaf_nodes(*tree, memory);
  const auto leaves = tree->nodes<bke::pbvh::MeshNode>();
  const IndexMask affected = IndexMask::from_predicate(
      nodes, memory, [&](const int node) {
        for (const int face : leaves[node].faces()) {
          if (current[face] != original[face]) { return true; }
        }
        return false;
      }, exec_mode::grain_size(1));
  if (affected.is_empty()) { return OPERATOR_CANCELLED; }
  undo::push_begin(*CTX_data_scene(C), object, op);
  if (const char *error = undo::capture_facesets_l0_master(*mmd, mesh.corners_num, corners.as_span())) {
    undo::push_end(object);
    BKE_report(op->reports, RPT_ERROR, error);
    return OPERATOR_CANCELLED;
  }
  undo::push_nodes(depsgraph, object, affected, undo::Type::FaceSet);
  mesh.runtime->multires_master_writes.before_face_set_write();
  auto base = ensure_face_sets_mesh(mesh);
  for (const int face : faces.index_range()) {
    if (current[face] == original[face]) { continue; }
    base.span[face] = current[face];
    for (const int corner : faces[face]) {
      auto &grid = mmd->sculpt_face_set_grids[corner];
      if (!grid.ids) {
        if (grid.uniform_id == original[face]) { grid.uniform_id = current[face]; }
        continue;
      }
      for (const int i : IndexRange(grid.totid)) {
        grid.ids[i] = facesets_t09_lift_id(grid.ids[i], original[face], current[face]);
      }
    }
  }
  base.finish();
  const int node_count = tree->nodes_num();
  tree->tag_face_sets_changed(affected);
  undo::push_end(object);
  if (auto *current_tree = bke::object::pbvh_get(object);
      current_tree == tree && current_tree->nodes_num() == node_count) {
    current_tree->tag_face_sets_changed(affected);
  }
  WM_event_add_notifier(C, NC_OBJECT | ND_DRAW, &object);
  tag_update_overlays(C);
  std::printf("[FACESETS_L0_BOUNDARY_T09] corners=%lld nodes=%lld\n",
              static_cast<long long>(corners.size()), static_cast<long long>(affected.size()));
  std::fflush(stdout);
  return OPERATOR_FINISHED;
}

static wmOperatorStatus edit_op_exec(bContext *C, wmOperator *op)
{
  if (!multires_sculpt_writer_entry_admitted(*CTX_data_active_object(C))) {
    BKE_report(op->reports, RPT_ERROR, "Multires writer busy or recovery required");
    return OPERATOR_CANCELLED;
  }
  if (l0_boundary_v17_requested(*CTX_data_active_object(C))) {
    const EditMode mode = EditMode(RNA_enum_get(op->ptr, "mode"));
    if (ELEM(mode, EditMode::Grow, EditMode::Shrink, EditMode::SmoothBoundaryHR,
             EditMode::ExpandTopologyHR)) {
      return l0_boundary_edit_v17(C, op, mode);
    }
    if (mode == EditMode::ExpandCurvatureHR) {
      BKE_report(op->reports, RPT_ERROR, "L0 curvature expansion is not implemented");
      return OPERATOR_CANCELLED;
    }
  }
  if (hr_edit_v17_requested(*CTX_data_active_object(C))) {
    const EditMode mode = EditMode(RNA_enum_get(op->ptr, "mode"));
    if (ELEM(mode, EditMode::Grow, EditMode::Shrink, EditMode::SmoothBoundaryHR,
             EditMode::ExpandTopologyHR, EditMode::ExpandCurvatureHR)) {
      return hr_boundary_edit_v17(C, op, mode);
    }
    BKE_report(op->reports, RPT_ERROR, "This HR Face Set geometry operation is not implemented");
    return OPERATOR_CANCELLED;
  }
  const auto *rc10_mmd=bke::facesets_visibility_rc2::modifier(*CTX_data_active_object(C));
  if (rc10_tools_enabled() && rc10_mmd && rc10_mmd->sculpt_face_set_grids) {
    const EditMode mode=EditMode(RNA_enum_get(op->ptr,"mode"));
    if (ELEM(mode,EditMode::Grow,EditMode::Shrink)) { return rc10_grow_shrink(C,op,mode==EditMode::Grow); }
    BKE_report(op->reports,RPT_ERROR,"This HR Face Set geometry operation is not implemented; Grow/Shrink and Extract are separate supported tools");
    return OPERATOR_CANCELLED;
  }
  if (ELEM(EditMode(RNA_enum_get(op->ptr, "mode")), EditMode::SmoothBoundaryHR,
           EditMode::ExpandTopologyHR, EditMode::ExpandCurvatureHR)) {
    BKE_report(op->reports, RPT_ERROR, "This HR boundary edit requires the V17 HR Face Set master");
    return OPERATOR_CANCELLED;
  }
  if (!edit_op_init(C, op)) {
    return OPERATOR_CANCELLED;
  }

  const Scene &scene = *CTX_data_scene(C);
  const Depsgraph &depsgraph = *CTX_data_depsgraph_pointer(C);
  Object &ob = *CTX_data_active_object(C);

  const int active_face_set = RNA_int_get(op->ptr, "active_face_set");
  const EditMode mode = EditMode(RNA_enum_get(op->ptr, "mode"));
  const bool modify_hidden = RNA_boolean_get(op->ptr, "modify_hidden");

  if (ELEM(mode, EditMode::Grow, EditMode::Shrink)) {
    ed::sculpt_paint::face_set_overlay_check(*C, *op);
  }

  switch (mode) {
    case EditMode::DeleteGeometry:
      edit_modify_geometry(C, ob, active_face_set, modify_hidden, op);
      break;
    case EditMode::Grow:
    case EditMode::Shrink:
      edit_grow_shrink(depsgraph, scene, ob, mode, active_face_set, modify_hidden, op);
      break;
    case EditMode::FairPositions:
    case EditMode::FairTangency:
      edit_modify_coordinates(C, ob, active_face_set, mode, op);
      break;
    case EditMode::SmoothBoundaryHR:
    case EditMode::ExpandTopologyHR:
    case EditMode::ExpandCurvatureHR:
      return OPERATOR_CANCELLED;
  }

  tag_update_overlays(C);

  return OPERATOR_FINISHED;
}

static wmOperatorStatus edit_op_invoke(bContext *C, wmOperator *op, const wmEvent *event)
{
  Depsgraph *depsgraph = CTX_data_depsgraph_pointer(C);
  Object &ob = *CTX_data_active_object(C);

  const View3D *v3d = CTX_wm_view3d(C);
  const Base *base = CTX_data_active_base(C);
  if (!BKE_base_is_visible(v3d, base)) {
    return OPERATOR_CANCELLED;
  }

  BKE_sculpt_update_object_for_edit(depsgraph, &ob, false);

  /* Update the current active face set and Vertex as the operator can be used directly from the
   * tool without brush cursor. */
  vert_random_access_ensure(ob);
  const float mval_fl[2] = {float(event->mval[0]), float(event->mval[1])};
  if (!cursor_geometry_info_update(C, mval_fl, false).has_value()) {
    /* The cursor is not over the mesh. Cancel to avoid editing the last updated face set ID. */
    return OPERATOR_CANCELLED;
  }
  const bool hr_pick = (rc10_tools_enabled() && rc10_master_valid(ob)) ||
                       (hr_edit_v17_requested(ob) && hr_tools_valid(ob));
  const int id = hr_pick ? hr_id_at_cursor(ob) : active_face_set_get(ob);
  if (id <= 0) {
    return OPERATOR_CANCELLED;
  }
  RNA_int_set(op->ptr, "active_face_set", id);

  return edit_op_exec(C, op);
}

/* T09.3: pick once, drag to choose the amount, publish once on release.
 * This intentionally previews only the step count, not live master writes.
 * Cancel/reverse while dragging needs no geometry or Undo rollback. */
struct HRBoundaryDrag {
  Object *object;
  ScrArea *area;
  ARegion *region;
  const MultiresModifierData *modifier;
  int level;
  int start_x;
  bool dragging;
};

static bool hr_boundary_drag_poll(bContext *C)
{
  if (!sculpt_mode_poll(C)) { return false; }
  const Object &object = *CTX_data_active_object(C);
  if (l0_boundary_v17_requested(object)) {
    const ARegion *region = CTX_wm_region(C);
    const auto *ss = object.runtime->sculpt_session;
    const auto *tree = bke::object::pbvh_get(object);
    const auto *mmd = bke::facesets_visibility_rc2::modifier(object);
    return region && region->regiontype == RGN_TYPE_WINDOW &&
           CTX_wm_view3d(C) && CTX_wm_window(C) && ss && !ss->cache && !ss->filter_cache &&
           tree && tree->type() == bke::pbvh::Type::Mesh && mmd &&
           bke::facesets_visibility_rc2::legacy_l0_bridge_valid(
               object, *id_cast<const Mesh *>(object.data), *mmd);
  }
  if (!hr_pick_poll(C)) { return false; }
  if (!hr_edit_v17_requested(object)) { return false; }
  const auto &ss = *object.runtime->sculpt_session;
  if (ss.cache || ss.filter_cache || !ss.subdiv_ccg || !ss.multires_modifier) {
    return false;
  }
  const int level = ss.subdiv_ccg->level;
  const auto &mmd = *ss.multires_modifier;
  if (level == mmd.totlvl && level == mmd.sculpt_face_set_level) { return true; }
  const char *flag = std::getenv("BLENDER_MULTIRES_FACESETS_COARSE_EDIT_T09");
  if (!flag || std::strcmp(flag, "1") != 0 || level < 1 ||
      level >= mmd.sculpt_face_set_level || mmd.sculpt_face_set_level != mmd.totlvl ||
      ss.subdiv_ccg->dirty.masks || ss.subdiv_ccg->dirty.hidden) {
    return false;
  }
  const Mesh &mesh = *id_cast<const Mesh *>(object.data);
  return bke::facesets_visibility_rc2::layout(mesh, mmd);
}

static void hr_boundary_drag_cancel(bContext *C, wmOperator *op)
{
  auto *drag = static_cast<HRBoundaryDrag *>(op->customdata);
  if (!drag) { return; }
  if (CTX_wm_area(C) == drag->area) {
    ED_area_status_text(drag->area, nullptr);
  }
  MEM_delete(drag);
  op->customdata = nullptr;
}

static bool hr_boundary_drag_context_valid(bContext *C, const HRBoundaryDrag &drag)
{
  if (CTX_data_active_object(C) != drag.object || CTX_wm_area(C) != drag.area ||
      CTX_wm_region(C) != drag.region || !hr_boundary_drag_poll(C)) {
    return false;
  }
  if (drag.level == 0) {
    return l0_boundary_v17_requested(*drag.object) &&
           bke::facesets_visibility_rc2::modifier(*drag.object) == drag.modifier;
  }
  const auto &ss = *drag.object->runtime->sculpt_session;
  return ss.subdiv_ccg && ss.multires_modifier == drag.modifier &&
         ss.subdiv_ccg->level == drag.level;
}

static wmOperatorStatus hr_boundary_drag_modal(bContext *C, wmOperator *op, const wmEvent *event)
{
  auto *drag = static_cast<HRBoundaryDrag *>(op->customdata);
  if (!drag || !hr_boundary_drag_context_valid(C, *drag) ||
      (ELEM(event->type, EVT_ESCKEY, RIGHTMOUSE) && event->val == KM_PRESS)) {
    hr_boundary_drag_cancel(C, op);
    return OPERATOR_CANCELLED;
  }
  if (!drag->dragging) {
    if (event->type != LEFTMOUSE || event->val != KM_PRESS) {
      return OPERATOR_RUNNING_MODAL;
    }
    const ARegion &region = *drag->region;
    const float mouse[2] = {float(event->xy[0] - region.winrct.xmin),
                            float(event->xy[1] - region.winrct.ymin)};
    if (mouse[0] < 0 || mouse[1] < 0 || mouse[0] >= region.winx || mouse[1] >= region.winy) {
      return OPERATOR_RUNNING_MODAL;
    }
    Depsgraph &depsgraph = *CTX_data_ensure_evaluated_depsgraph(C);
    BKE_sculpt_update_object_for_edit(&depsgraph, drag->object, false);
    if (!hr_boundary_drag_context_valid(C, *drag)) {
      hr_boundary_drag_cancel(C, op);
      return OPERATOR_CANCELLED;
    }
    vert_random_access_ensure(*drag->object);
    const int id = cursor_geometry_info_update(C, mouse, false).has_value() ?
                       (drag->level == 0 ? active_face_set_get(*drag->object) :
                                           hr_id_at_cursor(*drag->object)) : 0;
    if (id <= 0) {
      ED_area_status_text(drag->area, "Pick a visible Face Set | Esc: cancel");
      return OPERATOR_RUNNING_MODAL;
    }
    RNA_int_set(op->ptr, "active_face_set", id);
    drag->start_x = event->xy[0];
    drag->dragging = true;
    ED_area_status_text(drag->area, "Drag horizontally | Steps: 0 | Release: apply | Esc: cancel");
    return OPERATOR_RUNNING_MODAL;
  }
  const int steps = facesets_t09_drag_steps(drag->start_x, event->xy[0]);
  if (event->type == LEFTMOUSE && event->val == KM_RELEASE) {
    hr_boundary_drag_cancel(C, op);
    if (steps == 0) { return OPERATOR_CANCELLED; }
    RNA_int_set(op->ptr, "boundary_steps", steps);
    return edit_op_exec(C, op);
  }
  if (ELEM(event->type, MOUSEMOVE, INBETWEEN_MOUSEMOVE)) {
    char status[128];
    std::snprintf(status, sizeof(status),
                  "Boundary steps: %d / 16 | Release: apply | Esc: cancel", steps);
    ED_area_status_text(drag->area, status);
  }
  return OPERATOR_RUNNING_MODAL;
}

static wmOperatorStatus hr_boundary_drag_invoke(bContext *C, wmOperator *op, const wmEvent * /*event*/)
{
  if (!hr_boundary_drag_poll(C)) { return OPERATOR_CANCELLED; }
  Object *object = CTX_data_active_object(C);
  if (!multires_sculpt_writer_entry_admitted(*object)) {
    BKE_report(op->reports, RPT_ERROR, "Multires writer busy or recovery required");
    return OPERATOR_CANCELLED;
  }
  const auto &ss = *object->runtime->sculpt_session;
  auto *drag = MEM_new_zeroed<HRBoundaryDrag>(__func__);
  drag->object = object;
  drag->area = CTX_wm_area(C);
  drag->region = CTX_wm_region(C);
  const bool l0 = l0_boundary_v17_requested(*object);
  drag->modifier = l0 ? bke::facesets_visibility_rc2::modifier(*object) : ss.multires_modifier;
  drag->level = l0 ? 0 : ss.subdiv_ccg->level;
  op->customdata = drag;
  ED_area_status_text(drag->area, "Click a visible Face Set and drag | Esc: cancel");
  WM_event_add_modal_handler(C, op);
  return OPERATOR_RUNNING_MODAL;
}

void SCULPT_OT_multires_face_sets_hr_boundary_drag(wmOperatorType *ot)
{
  ot->name = "Drag HR Face Set Boundary";
  ot->idname = "SCULPT_OT_multires_face_sets_hr_boundary_drag";
  ot->description = "Pick a visible HR Face Set, drag to select the number of boundary passes, and release to apply";
  ot->poll = hr_boundary_drag_poll;
  ot->invoke = hr_boundary_drag_invoke;
  ot->modal = hr_boundary_drag_modal;
  ot->cancel = hr_boundary_drag_cancel;
  ot->flag = OPTYPE_UNDO;
  static const EnumPropertyItem modes[] = {
      {int(EditMode::Grow), "GROW", 0, "Grow", "Grow the selected boundary"},
      {int(EditMode::Shrink), "SHRINK", 0, "Shrink", "Shrink the selected boundary"},
      {int(EditMode::SmoothBoundaryHR), "SMOOTH_BOUNDARY_HR", 0, "Smooth", "Smooth the selected boundary"},
      {0, nullptr, 0, nullptr, nullptr},
  };
  RNA_def_enum(ot->srna, "mode", modes, int(EditMode::Grow), "Mode", "");
  RNA_def_int(ot->srna, "active_face_set", 0, 0, INT_MAX, "Active Face Set", "", 0, 64);
  RNA_def_int(ot->srna, "boundary_steps", 1, 1, 16, "Boundary Steps", "", 1, 16);
  RNA_def_boolean(ot->srna, "modify_hidden", false, "Modify Hidden", "");
}

void SCULPT_OT_face_sets_edit(wmOperatorType *ot)
{
  ot->name = "Edit Face Set";
  ot->idname = "SCULPT_OT_face_set_edit";
  ot->description = "Edits the current active face set";

  ot->invoke = edit_op_invoke;
  ot->exec = edit_op_exec;
  ot->poll = rc10_edit_poll;

  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_DEPENDS_ON_CURSOR;

  PropertyRNA *prop = RNA_def_int(
      ot->srna, "active_face_set", 1, 0, INT_MAX, "Active Face Set", "", 0, 64);
  RNA_def_property_flag(prop, PROP_HIDDEN);

  static EnumPropertyItem modes[] = {
      {int(EditMode::Grow),
       "GROW",
       0,
       "Grow Face Set",
       "Grows the face set boundary by one face based on mesh topology"},
      {int(EditMode::Shrink),
       "SHRINK",
       0,
       "Shrink Face Set",
       "Shrinks the face set boundary by one face based on mesh topology"},
      {int(EditMode::SmoothBoundaryHR),
       "SMOOTH_BOUNDARY_HR",
       0,
       "Smooth HR Face Set Boundary",
       "Smooth categorical boundaries of the active HR Face Set without moving geometry"},
      {int(EditMode::ExpandTopologyHR),
       "EXPAND_TOPOLOGY_HR",
       0,
       "Expand Active HR Face Set by Steps",
       "Expand the active categorical HR region by a bounded number of adjacency steps"},
      {int(EditMode::ExpandCurvatureHR),
       "EXPAND_CURVATURE_HR",
       0,
       "Expand Active HR Face Set with Angle Limit",
       "Expand by adjacency steps, stopping across local normal angles above the limit"},
      {int(EditMode::DeleteGeometry),
       "DELETE_GEOMETRY",
       0,
       "Delete Geometry",
       "Deletes the faces that are assigned to the face set"},
      {int(EditMode::FairPositions),
       "FAIR_POSITIONS",
       0,
       "Fair Positions",
       "Creates the smoothest possible geometry patch from the face set minimizing changes in "
       "vertex positions"},
      {int(EditMode::FairTangency),
       "FAIR_TANGENCY",
       0,
       "Fair Tangency",
       "Creates the smoothest possible geometry patch from the face set minimizing changes in "
       "vertex tangents"},
      {0, nullptr, 0, nullptr, nullptr},
  };
  RNA_def_enum(ot->srna, "mode", modes, int(EditMode::Grow), "Mode", "");
  RNA_def_int(ot->srna, "boundary_steps", 1, 1, 16, "Boundary Steps",
              "Synchronous HR Grow, Shrink or Smooth passes in one Undo transaction", 1, 16);
  RNA_def_int(ot->srna, "expand_steps", 4, 1, 64, "Expansion Steps",
              "Maximum adjacency steps for explicit HR expansion", 1, 32);
  RNA_def_float(ot->srna, "expand_max_angle", 45.0f, 0.0f, 180.0f, "Maximum Normal Angle",
                "Local normal-angle limit in degrees for HR curvature expansion", 0.0f, 180.0f);
  prop = RNA_def_float(ot->srna, "strength", 1.0f, 0.0f, 1.0f, "Strength", "", 0.0f, 1.0f);
  RNA_def_property_translation_context(prop, BLT_I18NCONTEXT_AMOUNT);

  ot->prop = RNA_def_boolean(ot->srna,
                             "modify_hidden",
                             false,
                             "Modify Hidden",
                             "Apply the edit operation to hidden geometry");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Gesture Operators
 * Operators that modify face sets based on a selected area.
 * \{ */

void fill_factor_from_hide_and_mask(const BMesh &bm,
                                    const Set<BMFace *, 0L> &faces,
                                    const MutableSpan<float> r_factors)
{
  BLI_assert(faces.size() == r_factors.size());

  /* TODO: Avoid overhead of accessing attributes for every bke::pbvh::Tree node. */
  const int mask_offset = CustomData_get_offset_named(&bm.vdata, CD_PROP_FLOAT, ".sculpt_mask");
  int i = 0;
  for (BMFace *f : faces) {
    if (BM_elem_flag_test(f, BM_ELEM_HIDDEN)) {
      r_factors[i] = 0.0f;
      continue;
    }
    if (mask_offset == -1) {
      r_factors[i] = 1.0f;
      continue;
    }

    const BMLoop *l_iter = f->l_first = BM_FACE_FIRST_LOOP(f);
    int total_verts = 0;
    float sum = 0.0f;
    do {
      BMVert *vert = l_iter->v;
      sum += BM_ELEM_CD_GET_FLOAT(vert, mask_offset);
      total_verts++;
    } while ((l_iter = l_iter->next) != f->l_first);
    r_factors[i] = 1.0f - sum * math::rcp(float(total_verts));
    i++;
  }
}

void fill_factor_from_hide_and_mask(const Mesh &mesh,
                                    const Span<int> face_indices,
                                    const MutableSpan<float> r_factors)
{
  BLI_assert(face_indices.size() == r_factors.size());

  const OffsetIndices<int> faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();

  /* TODO: Avoid overhead of accessing attributes for every bke::pbvh::Tree node. */
  const bke::AttributeAccessor attributes = mesh.attributes();
  if (const VArray mask = *attributes.lookup<float>(".sculpt_mask", bke::AttrDomain::Point)) {
    const VArraySpan span(mask);
    for (const int i : face_indices.index_range()) {
      const Span<int> face_verts = corner_verts.slice(faces[face_indices[i]]);
      const float inv_size = math::rcp(float(face_verts.size()));
      float sum = 0.0f;
      for (const int vert : face_verts) {
        sum += span[vert];
      }
      r_factors[i] = 1.0f - sum * inv_size;
    }
  }
  else {
    r_factors.fill(1.0f);
  }

  if (const VArray hide_poly = *attributes.lookup<bool>(".hide_poly", bke::AttrDomain::Face)) {
    const VArraySpan span(hide_poly);
    for (const int i : face_indices.index_range()) {
      if (span[face_indices[i]]) {
        r_factors[i] = 0.0f;
      }
    }
  }
}

void calc_face_centers(const OffsetIndices<int> faces,
                       const Span<int> corner_verts,
                       const Span<float3> vert_positions,
                       const Span<int> face_indices,
                       const MutableSpan<float3> positions)
{
  BLI_assert(face_indices.size() == positions.size());

  for (const int i : face_indices.index_range()) {
    positions[i] = bke::mesh::face_center_calc(vert_positions,
                                               corner_verts.slice(faces[face_indices[i]]));
  }
}

void calc_face_centers(const Set<BMFace *, 0L> &faces, const MutableSpan<float3> centers)
{
  BLI_assert(faces.size() == centers.size());

  int i = 0;
  for (const BMFace *f : faces) {
    float3 face_center;
    BM_face_calc_center_median(f, face_center);

    centers[i] = face_center;
    i++;
  }
}

void calc_face_indices_grids(const SubdivCCG &subdiv_ccg,
                             const Span<int> grids,
                             const MutableSpan<int> &face_indices)
{
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
  BLI_assert(grids.size() * key.grid_area == face_indices.size());

  for (const int i : grids.index_range()) {
    const int start = i * key.grid_area;
    for (const int offset : IndexRange(key.grid_area)) {
      face_indices[start + offset] = BKE_subdiv_ccg_grid_to_face_index(subdiv_ccg, grids[i]);
    }
  }
}

struct FaceSetOperation {
  gesture::Operation op;

  int new_face_set_id;
  bool high_resolution;
  bool rc5_l0;
  bool legacy_l0;
  bool rc5_failed;
  /* FACESETS_HR_DISPLAY_V04: union across symmetry passes, freed at gesture_end. */
  bool *hr_changed_nodes;
  int hr_changed_nodes_num;
};

/* MULTIRES_FACESETS_GESTURES_V03: gestures edit categorical IDs per CCG sample,
 * never the coarse face attribute. Master/ID preflight runs before Undo workers. */
static bool rc5_gestures_enabled()
{
  const char *v=std::getenv("BLENDER_FACESETS_GESTURES_RC5");
  return bke::facesets_rc1::enabled() && v && std::strcmp(v,"1")==0;
}
static bool hr_gestures_enabled()
{
  const char *value = std::getenv("BLENDER_MULTIRES_FACESETS_GESTURES_V03");
  return rc5_gestures_enabled() ||
      (value && value[0] == '1' && value[1] == '\0' && hr_tools_enabled());
}

static bool hr_gesture_requested(const Object &object)
{
  const SculptSession *ss = object.runtime->sculpt_session;
  const bke::pbvh::Tree *pbvh = bke::object::pbvh_get(object);
  return hr_gestures_enabled() && ss && ss->multires_modifier && ss->subdiv_ccg &&
         pbvh && pbvh->type() == bke::pbvh::Type::Grids;
}

static bool hr_gesture_poll(bContext *C)
{
  if (!sculpt_mode_poll_view3d(C)) {
    return false;
  }
  const Object &object=*CTX_data_active_object(C);
  const auto *mmd=rc2_source_master(object);
  const Mesh &mesh=*id_cast<const Mesh *>(object.data);
  /* RC10_FIX_A: L0 gestures already have their own master update and Undo path.
   * Poll before PBVH rebuild: the requested Sculpt level identifies that path. */
  const bool l0=rc5_gestures_enabled() && mmd && mmd->totlvl>0 && mmd->sculptlvl==0 &&
      mesh.id.us==1 && bke::facesets_rc1::eligible(object,mesh,*mmd);
  const bool legacy_l0 = bke::facesets_visibility_rc2::legacy_l0_bridge_enabled() &&
      mmd && mmd->sculptlvl == 0 &&
      bke::facesets_visibility_rc2::legacy_l0_bridge_valid(object, mesh, *mmd);
  return l0 || legacy_l0 || hr_gesture_requested(object) || base_face_sets_poll(C);
}

static bool hr_gesture_prepare(Object &object, wmOperator &op)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  MultiresModifierData &mmd = *ss.multires_modifier;
  const SubdivCCG &ccg = *ss.subdiv_ccg;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  const int64_t samples = int64_t(ccg.grids_num) * key.grid_area;
  if (ss.cache || ss.filter_cache || ss.expand_cache ||
      multires_publication_recovery_required(object) ||
      mesh.id.us != 1 || mesh.id.lib || object.id.lib ||
      mesh.id.override_library || object.id.override_library ||
      !(U.uiflag & USER_GLOBALUNDO) || U.undosteps <= 0 ||
      key.grid_size < 2 || key.grid_area != int64_t(key.grid_size) * key.grid_size ||
      ccg.grids_num != mesh.corners_num || samples <= 0 || samples > INT_MAX ||
      ccg.positions.size() != samples ||
      (!ccg.masks.is_empty() && ccg.masks.size() != samples) ||
      (ccg.normal_count_for_read() != 0 && ccg.normal_count_for_read() != samples) ||
      (!ccg.grid_hidden.is_empty() &&
       (ccg.grid_hidden.size() != ccg.grids_num ||
        ccg.grid_hidden.group_size() != key.grid_area))) {
    BKE_report(op.reports, RPT_ERROR, "Invalid HR Face Set master/layout; gesture cancelled");
    return false;
  }
  /* Kept separate from paint batches. A valid existing master does not write
   * here, whereas initialization or resampling can change retained storage. */
  if (!mmd.sculpt_face_set_grids || mmd.sculpt_face_set_level < mmd.totlvl) {
    mesh.runtime->multires_master_writes.before_face_set_write();
  }
  if (!bke::multires_layers::faceset_ensure_from_mesh(mmd, mesh, mmd.totlvl) ||
      !bke::multires_layers::faceset_master_valid(mmd, mesh.corners_num)) {
    BKE_report(op.reports, RPT_ERROR, "Invalid HR Face Set master/layout; gesture cancelled");
    return false;
  }
  const int master_side = (1 << (mmd.sculpt_face_set_level - 1)) + 1;
  if (key.grid_size > master_side || (master_side - 1) % (key.grid_size - 1) != 0) {
    BKE_report(op.reports, RPT_ERROR, "HR Face Set and sculpt levels are incompatible");
    return false;
  }
  const char *safe_writes = std::getenv("BLENDER_MULTIRES_FACESETS_SAFE_WRITES_V18");
  if (safe_writes && std::strcmp(safe_writes, "1") == 0 &&
      key.level < mmd.sculpt_face_set_level &&
      (mmd.sculpt_face_set_level != mmd.totlvl || ccg.dirty.masks || ccg.dirty.hidden ||
       !bke::facesets_visibility_rc2::layout(mesh, mmd))) {
    BKE_report(op.reports, RPT_ERROR, "Retained Face Set protection unavailable; no gesture write");
    return false;
  }
  return true;
}

static void gesture_apply_hr(gesture::GestureData &gesture_data, const IndexMask &node_mask)
{
  Object &object = *gesture_data.vc.obact;
  SculptSession &ss = *object.runtime->sculpt_session;
  SubdivCCG &ccg = *ss.subdiv_ccg;
  MultiresModifierData &mmd = *ss.multires_modifier;
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  MutableSpan<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  const Depsgraph &depsgraph = *gesture_data.vc.depsgraph;
  auto &operation = *reinterpret_cast<FaceSetOperation *>(gesture_data.operation);
  const char *safe_writes = std::getenv("BLENDER_MULTIRES_FACESETS_SAFE_WRITES_V18");
  const bool protect_retained = safe_writes && std::strcmp(safe_writes, "1") == 0 &&
                                key.level < mmd.sculpt_face_set_level;
  const Mesh &mesh = *id_cast<const Mesh *>(object.data);
  const auto *retained_disps = protect_retained ? static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS)) : nullptr;
  const auto *retained_masks = protect_retained ? static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK)) : nullptr;
  if (protect_retained && (!retained_disps || ccg.dirty.masks || ccg.dirty.hidden ||
                          mmd.sculpt_face_set_level != mmd.totlvl ||
                          !bke::facesets_visibility_rc2::layout(mesh, mmd))) {
    return;
  }
  struct TLS {
    Vector<float3> positions;
    Vector<float3> normals;
    Vector<float> factors;
  };
  threading::EnumerableThreadSpecific<TLS> all_tls;
  Array<bool> changed(node_mask.min_array_size(), false);
  /* Compute selection before capturing Undo. The previous worker-side push_node
   * mutated shared StepData metadata while other workers were also capturing
   * and writing. Batch staging keeps only a bounded number of node factor
   * arrays alive and uses the serial-registration push_nodes API. */
  constexpr int64_t batch_nodes = 32;
  int64_t captured_nodes = 0;
  for (int64_t start = 0; start < node_mask.size(); start += batch_nodes) {
    const IndexMask batch = node_mask.slice(
        start, std::min<int64_t>(batch_nodes, node_mask.size() - start));
    Array<Vector<float>> staged(batch.size());
    batch.foreach_index([&](const int node, const int64_t pos) {
      TLS &tls = all_tls.local();
      const Span<int> grids = nodes[node].grids();
      const MutableSpan positions = gather_grids_positions(ccg, grids, tls.positions);
      tls.factors.resize(positions.size());
      const MutableSpan<float> factors = tls.factors;
      ed::sculpt_paint::fill_factor_from_hide_and_mask(ccg, grids, factors);
      filter_region_clip_factors(ss, positions, factors);
      tls.normals.resize(positions.size());
      if (ccg.normal_count_for_read() == 0) {
        tls.normals.as_mutable_span().fill(float3(0.0f));
      }
      else {
        gather_grids_normals(ccg, grids, tls.normals.as_mutable_span());
      }
      gesture::filter_factors(gesture_data, positions, tls.normals.as_span(), factors);
      /* Native Front Faces Only admits zero and non-finite normal dots.
       * Reject ambiguous samples in the HR categorical path; this is a
       * normal-facing test, not depth-buffer occlusion. */
      if (gesture_data.front_faces_only) {
        for (const int i : factors.index_range()) {
          const float dot = math::dot(gesture_data.view_normal, tls.normals[i]);
          if (!std::isfinite(dot) || dot <= 0.0f) {
            factors[i] = 0.0f;
          }
        }
      }
      if (retained_disps) {
        for (const int i : grids.index_range()) {
          const int grid = grids[i];
          if (bke::facesets_visibility_rc2::retained_grid_protected(
                  retained_disps[grid], retained_masks ? &retained_masks[grid] : nullptr,
                  mmd.totlvl)) {
            factors.slice(bke::ccg::grid_range(key, i)).fill(0.0f);
          }
        }
      }
      if (std::any_of(factors.begin(), factors.end(),
                      [](float factor) { return factor > FACE_SET_MIN_FADE; })) {
        staged[pos].extend(factors);
      }
    }, exec_mode::grain_size(1));
    Vector<int> selected;
    for (const int64_t pos : staged.index_range()) {
      if (!staged[pos].is_empty()) {
        selected.append(int(batch[pos]));
      }
    }
    if (selected.is_empty()) {
      continue;
    }
    IndexMaskMemory batch_memory;
    const IndexMask affected = IndexMask::from_indices(selected.as_span(), batch_memory);
    undo::push_nodes(depsgraph, object, affected, undo::Type::FaceSet);
    captured_nodes += affected.size();
    id_cast<Mesh *>(object.data)->runtime->multires_master_writes.before_face_set_write();
    batch.foreach_index([&](const int node, const int64_t pos) {
      if (staged[pos].is_empty()) {
        return;
      }
      const Span<float> factors = staged[pos].as_span();
      const Span<int> grids = nodes[node].grids();
      for (const int i : grids.index_range()) {
        changed[node] = bke::multires_layers::faceset_paint_grid(
            mmd, grids[i], key.grid_size, factors.slice(bke::ccg::grid_range(key, i)),
            FACE_SET_MIN_FADE, operation.new_face_set_id) || changed[node];
      }
      if (operation.hr_changed_nodes && node < operation.hr_changed_nodes_num && changed[node]) {
        operation.hr_changed_nodes[node] = true;
      }
    }, exec_mode::grain_size(1));
  }
  if (const char *audit = std::getenv("BLENDER_FACESETS_AUDIT_V01");
      audit && audit[0] == '1' && audit[1] == '\0') {
    std::printf("[FACESETS_GESTURE_T09] candidates=%lld captured=%lld\n",
                static_cast<long long>(node_mask.size()),
                static_cast<long long>(captured_nodes));
  }
  IndexMaskMemory memory;
  pbvh.tag_face_sets_changed(IndexMask::from_bools(changed, memory));
}


static void gesture_begin(bContext &C, wmOperator &op, gesture::GestureData &gesture_data)
{
  const Scene &scene = *CTX_data_scene(&C);
  Depsgraph *depsgraph = CTX_data_depsgraph_pointer(&C);
  BKE_sculpt_update_object_for_edit(depsgraph, gesture_data.vc.obact, false);
  undo::push_begin(scene, *gesture_data.vc.obact, &op);
  auto &operation=*reinterpret_cast<FaceSetOperation *>(gesture_data.operation);
  if (operation.rc5_l0) {
    Object &object=*gesture_data.vc.obact;
    auto *mmd=const_cast<MultiresModifierData *>(rc2_source_master(object));
    const Mesh &mesh=*id_cast<const Mesh *>(object.data);
    if (!mmd || (operation.legacy_l0 &&
                 !bke::facesets_visibility_rc2::legacy_l0_bridge_valid(object, mesh, *mmd))) {
      BKE_report(op.reports, RPT_ERROR, "L0 master changed during gesture initialization");
      operation.rc5_failed = true;
      return;
    }
    Vector<int> corners;
    for (const int corner:IndexRange(mesh.corners_num)) { corners.append(corner); }
    if (const char *error=undo::capture_facesets_l0_master(*mmd,mesh.corners_num,corners.as_span())) {
      BKE_report(op.reports,RPT_ERROR,error);operation.rc5_failed=true;
    }
  }
}

static void gesture_apply_mesh(gesture::GestureData &gesture_data, const IndexMask &node_mask)
{
  FaceSetOperation *face_set_operation = reinterpret_cast<FaceSetOperation *>(
      gesture_data.operation);
  const int new_face_set = face_set_operation->new_face_set_id;
  const Depsgraph &depsgraph = *gesture_data.vc.depsgraph;
  Object &object = *gesture_data.vc.obact;
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  SculptSession &ss = *gesture_data.ss;
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);

  const Span<float3> positions_eval = bke::pbvh::vert_positions_eval(depsgraph, object);
  const OffsetIndices<int> faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();
  auto *l0_master = face_set_operation->rc5_l0 ?
      const_cast<MultiresModifierData *>(rc2_source_master(object)) : nullptr;
  const auto *retained_disps = face_set_operation->legacy_l0 ? static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS)) : nullptr;
  const auto *retained_masks = face_set_operation->legacy_l0 ? static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK)) : nullptr;
  if (face_set_operation->rc5_l0 && (!l0_master ||
      (face_set_operation->legacy_l0 && (!retained_disps ||
       !bke::facesets_visibility_rc2::legacy_l0_bridge_valid(object, mesh, *l0_master))))) {
    face_set_operation->rc5_failed = true;
    return;
  }
  bke::SpanAttributeWriter<int> face_sets = face_set::ensure_face_sets_mesh(mesh);

  struct TLS {
    Vector<int> face_indices;
    Vector<float3> positions;
    Vector<float> factors;
  };

  Array<bool> node_changed(pbvh.nodes_num(), false);

  threading::EnumerableThreadSpecific<TLS> all_tls;
  if (pbvh.type() == bke::pbvh::Type::Mesh) {
    MutableSpan<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
    undo::push_nodes(depsgraph, object, node_mask, undo::Type::FaceSet);
    node_mask.foreach_index(
        [&](const int i) {
          TLS &tls = all_tls.local();
          bool any_updated = false;

          const Span<int> face_indices = nodes[i].faces();

          tls.positions.resize(face_indices.size());
          const MutableSpan<float3> face_centers = tls.positions;
          calc_face_centers(
              mesh.faces(), corner_verts, positions_eval, face_indices, face_centers);

          tls.factors.resize(face_indices.size());
          const MutableSpan<float> factors = tls.factors;
          fill_factor_from_hide_and_mask(mesh, face_indices, factors);
          filter_region_clip_factors(ss, face_centers, factors);

          for (const int idx : face_indices.index_range()) {
            if (factors[idx] < FACE_SET_MIN_FADE) {
              continue;
            }

            const int face = face_indices[idx];

            const Span<int> face_verts = corner_verts.slice(faces[face]);
            const float3 face_normal = bke::mesh::face_normal_calc(positions_eval, face_verts);
            if (!gesture::is_affected(gesture_data, face_centers[idx], face_normal)) {
              continue;
            }
            if (retained_disps) {
              bool protected_face = false;
              for (const int corner : faces[face]) {
                if (bke::facesets_visibility_rc2::retained_grid_protected(
                        retained_disps[corner], retained_masks ? &retained_masks[corner] : nullptr,
                        l0_master->totlvl)) {
                  protected_face = true;
                  break;
                }
              }
              if (protected_face) { continue; }
            }
            face_sets.span[face] = new_face_set;
            if (l0_master) {
              for (const int corner : faces[face]) {
                auto &grid = l0_master->sculpt_face_set_grids[corner];
                MEM_SAFE_DELETE(grid.ids);
                grid.totid = 0;
                grid.level = l0_master->sculpt_face_set_level;
                grid.uniform_id = new_face_set;
              }
            }
            any_updated = true;
          }
          if (any_updated) {
            node_changed[i] = true;
          }
        },
        exec_mode::grain_size(1));
  }
  else if (pbvh.type() == bke::pbvh::Type::Grids) {
    MutableSpan<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
    node_mask.foreach_index(
        [&](const int i) {
          TLS &tls = all_tls.local();
          undo::push_node(depsgraph, *gesture_data.vc.obact, &nodes[i], undo::Type::FaceSet);

          bool any_updated = false;

          const Span<int> grids = nodes[i].grids();
          const MutableSpan positions = gather_grids_positions(
              *ss.subdiv_ccg, grids, tls.positions);

          tls.factors.resize(positions.size());
          const MutableSpan<float> factors_grid = tls.factors;
          ed::sculpt_paint::fill_factor_from_hide_and_mask(*ss.subdiv_ccg, grids, factors_grid);
          ed::sculpt_paint::filter_region_clip_factors(ss, positions_eval, factors_grid);

          tls.face_indices.resize(positions.size());
          Vector<int> face_indices_grid = tls.face_indices;
          calc_face_indices_grids(*ss.subdiv_ccg, grids, face_indices_grid);

          for (const int idx : face_indices_grid.index_range()) {
            if (factors_grid[idx] < FACE_SET_MIN_FADE) {
              continue;
            }

            const int face = face_indices_grid[idx];

            const Span<int> face_verts = corner_verts.slice(faces[face]);
            const float3 face_center = bke::mesh::face_center_calc(positions_eval, face_verts);
            const float3 face_normal = bke::mesh::face_normal_calc(positions_eval, face_verts);
            if (!gesture::is_affected(gesture_data, face_center, face_normal)) {
              continue;
            }
            face_sets.span[face] = new_face_set;
            any_updated = true;
          }
          if (any_updated) {
            node_changed[i] = true;
          }
        },
        exec_mode::grain_size(1));
  }

  IndexMaskMemory memory;
  pbvh.tag_face_sets_changed(IndexMask::from_bools(node_changed, memory));
  face_sets.finish();
  if (face_set_operation->legacy_l0) {
    std::printf("[FACESETS_L0_GESTURE_T09] changed_nodes=%lld\n",
                static_cast<long long>(IndexMask::from_bools(node_changed, memory).size()));
  }
}

static void gesture_apply_bmesh(gesture::GestureData &gesture_data, const IndexMask &node_mask)
{
  SculptSession &ss = *gesture_data.ss;
  FaceSetOperation *face_set_operation = reinterpret_cast<FaceSetOperation *>(
      gesture_data.operation);
  const Depsgraph &depsgraph = *gesture_data.vc.depsgraph;
  const int new_face_set = face_set_operation->new_face_set_id;
  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(*gesture_data.vc.obact);
  MutableSpan<bke::pbvh::BMeshNode> nodes = pbvh.nodes<bke::pbvh::BMeshNode>();
  const int offset = face_set::ensure_face_sets_bmesh(*gesture_data.vc.obact);

  struct TLS {
    Vector<float3> positions;
    Vector<float> factors;
  };

  Array<bool> node_changed(node_mask.min_array_size(), false);

  threading::EnumerableThreadSpecific<TLS> all_tls;
  node_mask.foreach_index(
      [&](const int i) {
        TLS &tls = all_tls.local();
        undo::push_node(depsgraph, *gesture_data.vc.obact, &nodes[i], undo::Type::FaceSet);

        bool any_updated = false;

        const Set<BMFace *, 0> &faces = BKE_pbvh_bmesh_node_faces(&nodes[i]);

        tls.positions.resize(faces.size());
        const MutableSpan<float3> face_centers = tls.positions;
        calc_face_centers(faces, face_centers);

        tls.factors.resize(faces.size());
        const MutableSpan<float> factors = tls.factors;
        fill_factor_from_hide_and_mask(*ss.bm, faces, factors);
        filter_region_clip_factors(ss, face_centers, factors);

        int idx = 0;
        for (BMFace *face : faces) {
          if (factors[idx] < FACE_SET_MIN_FADE) {
            idx++;
            continue;
          }
          if (!gesture::is_affected(gesture_data, face_centers[idx], face->no)) {
            idx++;
            continue;
          }
          BM_ELEM_CD_SET_INT(face, offset, new_face_set);
          any_updated = true;
          idx++;
        }
        if (any_updated) {
          node_changed[i] = true;
        }
      },
      exec_mode::grain_size(1));

  IndexMaskMemory memory;
  const IndexMask changed_nodes = IndexMask::from_bools(node_changed, memory);
  if (changed_nodes.is_empty()) {
    return;
  }
  pbvh.tag_face_sets_changed(node_mask);
}

static void gesture_apply_for_symmetry_pass(bContext & /*C*/, gesture::GestureData &gesture_data)
{
  const auto &operation = *reinterpret_cast<FaceSetOperation *>(gesture_data.operation);
  if (operation.rc5_failed) { return; }
  if (operation.high_resolution) {
    gesture_apply_hr(gesture_data, gesture_data.node_mask);
    return;
  }
  switch (bke::object::pbvh_get(*gesture_data.vc.obact)->type()) {
    case bke::pbvh::Type::Grids:
    case bke::pbvh::Type::Mesh:
      gesture_apply_mesh(gesture_data, gesture_data.node_mask);
      break;
    case bke::pbvh::Type::BMesh:
      gesture_apply_bmesh(gesture_data, gesture_data.node_mask);
      break;
  }
}

static void gesture_end(bContext &C, gesture::GestureData &gesture_data)
{
  Object &object = *gesture_data.vc.obact;
  auto &operation = *reinterpret_cast<FaceSetOperation *>(gesture_data.operation);
  undo::push_end(object);
  if (operation.high_resolution && operation.hr_changed_nodes) {
    /* FACESETS_HR_DISPLAY_V04: publish after Undo finalization as well. Reuse
     * the union of actual changed nodes; no full-mesh geometry invalidation. */
    bke::pbvh::Tree *pbvh = bke::object::pbvh_get(object);
    if (pbvh && pbvh->nodes_num() == operation.hr_changed_nodes_num) {
      IndexMaskMemory memory;
      const IndexMask changed = IndexMask::from_bools(
          Span<bool>(operation.hr_changed_nodes, operation.hr_changed_nodes_num), memory);
      if (!changed.is_empty()) {
        pbvh->tag_face_sets_changed(changed);
        WM_event_add_notifier(&C, NC_OBJECT | ND_DRAW, &object);
        WM_event_add_notifier(&C, NC_SPACE | ND_SPACE_VIEW3D, nullptr);
        std::printf("[FACESETS_HR_PUBLISH_V04] nodes=%lld; master_only=1\n",
                    (long long)changed.size());
        std::fflush(stdout);
      }
    }
    MEM_SAFE_DELETE(operation.hr_changed_nodes);
    operation.hr_changed_nodes_num = 0;
  }
}

static bool init_operation(gesture::GestureData &gesture_data, wmOperator &op)
{
  Object &object = *gesture_data.vc.obact;
  const bool high_resolution = hr_gesture_requested(object);
  auto *mmd=const_cast<MultiresModifierData *>(rc2_source_master(object));
  bool l0=false;
  /* RC5 augments a real subdivided Multires surface. Without Multires, or
   * before its first subdivision, gestures must retain Blender's native
   * base-mesh behavior and native Undo payload. */
  if (rc5_gestures_enabled() && mmd && mmd->totlvl > 0) {
    Mesh &mesh = *id_cast<Mesh *>(object.data);
    const SculptSession *ss = object.runtime->sculpt_session;
    const bke::pbvh::Tree *pbvh = bke::object::pbvh_get(object);
    if (!ss || ss->cache || ss->filter_cache || ss->expand_cache || !pbvh ||
        multires_publication_recovery_required(object) ||
        !bke::facesets_rc1::eligible(object, mesh, *mmd) || mesh.id.us != 1 ||
        pbvh->type() == bke::pbvh::Type::BMesh) {
      BKE_report(op.reports, RPT_ERROR, "Face Set gesture requires a supported single Multires mesh");
      return false;
    }
    l0 = mmd->sculptlvl == 0 && pbvh->type() == bke::pbvh::Type::Mesh;
    if (!high_resolution && !l0) {
      BKE_report(op.reports, RPT_ERROR, "Unsupported Face Set gesture layout");
      return false;
    }
    if (!mesh.attributes().contains(".sculpt_face_set") || !mmd->sculpt_face_set_grids ||
        mmd->sculpt_face_set_level < mmd->totlvl) {
      mesh.runtime->multires_master_writes.before_face_set_write();
    }
    auto base_ids = ensure_face_sets_mesh(mesh);
    base_ids.finish();
    if (!bke::multires_layers::faceset_ensure_from_mesh(*mmd, mesh, mmd->totlvl) ||
        !bke::facesets_rc1::master_valid(object, mesh, *mmd)) {
      BKE_report(op.reports, RPT_ERROR, "Cannot initialize gesture master");
      return false;
    }
  }
  const bool legacy_l0 = bke::facesets_visibility_rc2::legacy_l0_bridge_enabled() &&
      mmd && mmd->sculptlvl == 0 && mmd->sculpt_face_set_grids;
  if (legacy_l0) {
    const Mesh &mesh = *id_cast<const Mesh *>(object.data);
    const auto &ss = *object.runtime->sculpt_session;
    if (!bke::facesets_visibility_rc2::legacy_l0_bridge_valid(object, mesh, *mmd) ||
        bke::object::pbvh_get(object)->type() != bke::pbvh::Type::Mesh ||
        ss.cache || ss.filter_cache || !(U.uiflag & USER_GLOBALUNDO) || U.undosteps <= 0) {
      BKE_report(op.reports, RPT_ERROR, "Invalid legacy L0 Face Set master; no gesture write");
      return false;
    }
    l0 = true;
  }
  if (high_resolution && !hr_gesture_prepare(object, op)) {
    return false;
  }
  if (high_resolution && gesture_data.front_faces_only &&
      object.runtime->sculpt_session->subdiv_ccg->normal_count_for_read() == 0) {
    BKE_report(op.reports, RPT_ERROR, "Front-face HR gesture requires evaluated grid normals");
    return false;
  }
  const int new_id = (high_resolution || l0) ? bke::multires_layers::faceset_next_available_id(
      *(l0?rc2_source_master(object):object.runtime->sculpt_session->multires_modifier), face_set::find_next_available_id(object)) : face_set::find_next_available_id(object);
  if (new_id <= 0) {
    BKE_report(op.reports, RPT_ERROR, "No unused Face Set ID is available");
    return false;
  }
  gesture_data.operation = reinterpret_cast<gesture::Operation *>(
      MEM_new_zeroed<FaceSetOperation>(__func__));

  FaceSetOperation *face_set_operation = reinterpret_cast<FaceSetOperation *>(
      gesture_data.operation);

  face_set_operation->op.begin = gesture_begin;
  face_set_operation->op.apply_for_symmetry_pass = gesture_apply_for_symmetry_pass;
  face_set_operation->op.end = gesture_end;

  face_set_operation->new_face_set_id = new_id;
  face_set_operation->high_resolution = high_resolution;
  face_set_operation->rc5_l0=l0;
  face_set_operation->legacy_l0=legacy_l0;
  if (high_resolution) {
    face_set_operation->hr_changed_nodes_num = bke::object::pbvh_get(object)->nodes_num();
    face_set_operation->hr_changed_nodes = MEM_new_array_zeroed<bool>(
        face_set_operation->hr_changed_nodes_num, __func__);
  }
  return true;
}

static wmOperatorStatus gesture_box_invoke(bContext *C, wmOperator *op, const wmEvent *event)
{
  const View3D *v3d = CTX_wm_view3d(C);
  const Base *base = CTX_data_active_base(C);
  if (!BKE_base_is_visible(v3d, base)) {
    return OPERATOR_CANCELLED;
  }

  return WM_gesture_box_invoke(C, op, event);
}

static wmOperatorStatus gesture_box_exec(bContext *C, wmOperator *op)
{
  std::unique_ptr<gesture::GestureData> gesture_data = gesture::init_from_box(C, op);
  if (!gesture_data) {
    return OPERATOR_CANCELLED;
  }
  if (!init_operation(*gesture_data, *op)) {
    return OPERATOR_CANCELLED;
  }
  ed::sculpt_paint::face_set_overlay_check(*C, *op);
  gesture::apply(*C, *gesture_data, *op);
  const auto &operation = *reinterpret_cast<FaceSetOperation *>(gesture_data->operation);
  return operation.rc5_failed ? OPERATOR_CANCELLED : OPERATOR_FINISHED;
}

static wmOperatorStatus gesture_lasso_invoke(bContext *C, wmOperator *op, const wmEvent *event)
{
  const View3D *v3d = CTX_wm_view3d(C);
  const Base *base = CTX_data_active_base(C);
  if (!BKE_base_is_visible(v3d, base)) {
    return OPERATOR_CANCELLED;
  }

  return WM_gesture_lasso_invoke(C, op, event);
}

static wmOperatorStatus gesture_lasso_exec(bContext *C, wmOperator *op)
{
  std::unique_ptr<gesture::GestureData> gesture_data = gesture::init_from_lasso(C, op);
  if (!gesture_data) {
    return OPERATOR_CANCELLED;
  }
  if (!init_operation(*gesture_data, *op)) {
    return OPERATOR_CANCELLED;
  }
  ed::sculpt_paint::face_set_overlay_check(*C, *op);
  gesture::apply(*C, *gesture_data, *op);
  const auto &operation = *reinterpret_cast<FaceSetOperation *>(gesture_data->operation);
  return operation.rc5_failed ? OPERATOR_CANCELLED : OPERATOR_FINISHED;
}

static wmOperatorStatus gesture_line_invoke(bContext *C, wmOperator *op, const wmEvent *event)
{
  const View3D *v3d = CTX_wm_view3d(C);
  const Base *base = CTX_data_active_base(C);
  if (!BKE_base_is_visible(v3d, base)) {
    return OPERATOR_CANCELLED;
  }

  return WM_gesture_straightline_active_side_invoke(C, op, event);
}

static wmOperatorStatus gesture_line_exec(bContext *C, wmOperator *op)
{
  std::unique_ptr<gesture::GestureData> gesture_data = gesture::init_from_line(C, op);
  if (!gesture_data) {
    return OPERATOR_CANCELLED;
  }
  if (!init_operation(*gesture_data, *op)) {
    return OPERATOR_CANCELLED;
  }
  ed::sculpt_paint::face_set_overlay_check(*C, *op);
  gesture::apply(*C, *gesture_data, *op);
  const auto &operation = *reinterpret_cast<FaceSetOperation *>(gesture_data->operation);
  return operation.rc5_failed ? OPERATOR_CANCELLED : OPERATOR_FINISHED;
}

static wmOperatorStatus gesture_polyline_invoke(bContext *C, wmOperator *op, const wmEvent *event)
{
  const View3D *v3d = CTX_wm_view3d(C);
  const Base *base = CTX_data_active_base(C);
  if (!BKE_base_is_visible(v3d, base)) {
    return OPERATOR_CANCELLED;
  }

  return WM_gesture_polyline_invoke(C, op, event);
}

static wmOperatorStatus gesture_polyline_exec(bContext *C, wmOperator *op)
{
  std::unique_ptr<gesture::GestureData> gesture_data = gesture::init_from_polyline(C, op);
  if (!gesture_data) {
    return OPERATOR_CANCELLED;
  }
  if (!init_operation(*gesture_data, *op)) {
    return OPERATOR_CANCELLED;
  }
  ed::sculpt_paint::face_set_overlay_check(*C, *op);
  gesture::apply(*C, *gesture_data, *op);
  const auto &operation = *reinterpret_cast<FaceSetOperation *>(gesture_data->operation);
  return operation.rc5_failed ? OPERATOR_CANCELLED : OPERATOR_FINISHED;
}

void SCULPT_OT_face_set_polyline_gesture(wmOperatorType *ot)
{
  ot->name = "Face Set Lasso Gesture";
  ot->idname = "SCULPT_OT_face_set_polyline_gesture";
  ot->description = "Add a face set in a shape defined by the cursor";

  ot->invoke = gesture_polyline_invoke;
  ot->modal = WM_gesture_polyline_modal;
  ot->exec = gesture_polyline_exec;

  ot->poll = hr_gesture_poll;

  ot->flag = OPTYPE_DEPENDS_ON_CURSOR;

  WM_operator_properties_gesture_polyline(ot);
  gesture::operator_properties(ot, gesture::ShapeType::Lasso, true);
}

void SCULPT_OT_face_set_box_gesture(wmOperatorType *ot)
{
  ot->name = "Face Set Box Gesture";
  ot->idname = "SCULPT_OT_face_set_box_gesture";
  ot->description = "Add a face set in a rectangle defined by the cursor";

  ot->invoke = gesture_box_invoke;
  ot->modal = WM_gesture_box_modal;
  ot->exec = gesture_box_exec;

  ot->poll = hr_gesture_poll;

  ot->flag = OPTYPE_REGISTER;

  WM_operator_properties_border(ot);
  gesture::operator_properties(ot, gesture::ShapeType::Box, true);
}

void SCULPT_OT_face_set_lasso_gesture(wmOperatorType *ot)
{
  ot->name = "Face Set Lasso Gesture";
  ot->idname = "SCULPT_OT_face_set_lasso_gesture";
  ot->description = "Add a face set in a shape defined by the cursor";

  ot->invoke = gesture_lasso_invoke;
  ot->modal = WM_gesture_lasso_modal;
  ot->exec = gesture_lasso_exec;

  ot->poll = hr_gesture_poll;

  ot->flag = OPTYPE_DEPENDS_ON_CURSOR;

  WM_operator_properties_gesture_lasso(ot);
  gesture::operator_properties(ot, gesture::ShapeType::Lasso, true);
}

void SCULPT_OT_face_set_line_gesture(wmOperatorType *ot)
{
  ot->name = "Face Set Line Gesture";
  ot->idname = "SCULPT_OT_face_set_line_gesture";
  ot->description = "Add a face set to one side of a line defined by the cursor";

  ot->invoke = gesture_line_invoke;
  ot->modal = WM_gesture_straightline_oneshot_modal;
  ot->exec = gesture_line_exec;

  ot->poll = hr_gesture_poll;

  ot->flag = OPTYPE_REGISTER;

  WM_operator_properties_gesture_straightline(ot, WM_CURSOR_EDIT);
  gesture::operator_properties(ot, gesture::ShapeType::Line, false);
}
/** \} */

}  // namespace blender::ed::sculpt_paint::face_set
