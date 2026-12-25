/* SPDX-FileCopyrightText: 2004 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup edmesh
 */

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>
#include <fmt/format.h>

#include "MEM_guardedalloc.h"

#include "DNA_key_types.h"
#include "DNA_material_types.h"
#include "DNA_mesh_types.h"
#include "DNA_meshdata_types.h"
#include "DNA_modifier_types.h"
#include "DNA_object_types.h"
#include "DNA_scene_types.h"

#include "BLI_array.hh"
#include "BLI_bitmap.h"
#include "BLI_heap_simple.h"
#include "BLI_implicit_sharing.hh"
#include "BLI_linklist.h"
#include "BLI_linklist_stack.h"
#include "BLI_listbase.h"
#include "BLI_math_bits.h"
#include "BLI_math_geom.h"
#include "BLI_math_matrix.h"
#include "BLI_math_rotation.h"
#include "BLI_math_vector.h"
#include "BLI_memory_utils.hh"
#include "BLI_rand.h"
#include "BLI_sort_utils.h"
#include "BLI_system.h"
#include "BLI_threads.h"
#include "BLI_path_utils.hh"

#include "BKE_attribute.h"
#include "BKE_context.hh"
#include "BKE_collection.hh"
#include "BKE_lib_query.hh"
#include "BKE_main.hh"
#include "BKE_customdata.hh"
#include "BKE_deform.hh"
#include "BKE_editmesh.hh"
#include "BKE_global.hh"
#include "BKE_key.hh"
#include "BKE_layer.hh"
#include "BKE_lib_id.hh"
#include "BKE_idprop.hh"
#include "BKE_material.hh"
#include "BKE_mesh.h"
#include "BKE_mesh.hh"
#include "BKE_mesh_types.hh"
#include "BKE_mesh_runtime.hh"
#include "BKE_bvhutils.hh"
#include "BKE_modifier.hh"
#include "BKE_multires.hh"
#include "BKE_multires_separate_correction_plan.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BKE_object.hh"
#include "BKE_object_types.hh"
#include "BKE_paint.hh"
#include "BKE_paint_bvh.hh"
#include "BKE_report.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_ccg.hh"
#include "BKE_subdiv_eval.hh"

#include "DEG_depsgraph.hh"
#include "DEG_depsgraph_build.hh"
#include "DEG_depsgraph_query.hh"

#include "BLT_translation.hh"

#include "RNA_access.hh"
#include "RNA_define.hh"
#include "RNA_enum_types.hh"
#include "RNA_prototypes.hh"

#include "WM_api.hh"
#include "WM_types.hh"

#include "ED_mesh.hh"
#include "ED_object.hh"
#include "ED_outliner.hh"
#include "ED_screen.hh"
#include "ED_select_utils.hh"
#include "ED_transform.hh"
#include "ED_undo.hh"
#include "ED_uvedit.hh"
#include "ED_view3d.hh"

#include "UI_interface.hh"
#include "UI_interface_layout.hh"
#include "UI_resources.hh"

#include "mesh_intern.hh" /* own include */

#include "bmesh_tools.hh"

namespace blender {

#define USE_FACE_CREATE_SEL_EXTEND

/* -------------------------------------------------------------------- */
/** \name Subdivide Operator
 * \{ */

static wmOperatorStatus edbm_subdivide_exec(bContext *C, wmOperator *op)
{
  const int cuts = RNA_int_get(op->ptr, "number_cuts");
  const float smooth = RNA_float_get(op->ptr, "smoothness");
  const float fractal = RNA_float_get(op->ptr, "fractal") / 2.5f;
  const float along_normal = RNA_float_get(op->ptr, "fractal_along_normal");
  const bool use_quad_tri = !RNA_boolean_get(op->ptr, "ngon");

  if (use_quad_tri && RNA_enum_get(op->ptr, "quadcorner") == SUBD_CORNER_STRAIGHT_CUT) {
    RNA_enum_set(op->ptr, "quadcorner", SUBD_CORNER_INNERVERT);
  }
  const int quad_corner_type = RNA_enum_get(op->ptr, "quadcorner");
  const int seed = RNA_int_get(op->ptr, "seed");

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (!(em->bm->totedgesel || em->bm->totfacesel)) {
      continue;
    }

    BM_mesh_esubdivide(em->bm,
                       BM_ELEM_SELECT,
                       smooth,
                       SUBD_FALLOFF_LIN,
                       false,
                       fractal,
                       along_normal,
                       cuts,
                       SUBDIV_SELECT_ORIG,
                       quad_corner_type,
                       use_quad_tri,
                       true,
                       false,
                       seed);

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

/* NOTE: these values must match delete_mesh() event values. */
static const EnumPropertyItem prop_mesh_cornervert_types[] = {
    {SUBD_CORNER_INNERVERT, "INNERVERT", 0, "Inner Vert", ""},
    {SUBD_CORNER_PATH, "PATH", 0, "Path", ""},
    {SUBD_CORNER_STRAIGHT_CUT, "STRAIGHT_CUT", 0, "Straight Cut", ""},
    {SUBD_CORNER_FAN, "FAN", 0, "Fan", ""},
    {0, nullptr, 0, nullptr, nullptr},
};

void MESH_OT_subdivide(wmOperatorType *ot)
{
  PropertyRNA *prop;

  /* identifiers */
  ot->name = "Subdivide";
  ot->description = "Subdivide selected edges";
  ot->idname = "MESH_OT_subdivide";

  /* API callbacks. */
  ot->exec = edbm_subdivide_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* properties */
  prop = RNA_def_int(ot->srna, "number_cuts", 1, 1, 100, "Number of Cuts", "", 1, 10);
  /* avoid re-using last var because it can cause
   * _very_ high poly meshes and annoy users (or worse crash) */
  RNA_def_property_flag(prop, PROP_SKIP_SAVE);

  RNA_def_float(
      ot->srna, "smoothness", 0.0f, 0.0f, 1e3f, "Smoothness", "Smoothness factor", 0.0f, 1.0f);

  WM_operatortype_props_advanced_begin(ot);

  RNA_def_boolean(ot->srna,
                  "ngon",
                  true,
                  "Create N-Gons",
                  "When disabled, newly created faces are limited to 3 and 4 sided faces");
  RNA_def_enum(
      ot->srna,
      "quadcorner",
      prop_mesh_cornervert_types,
      SUBD_CORNER_STRAIGHT_CUT,
      "Quad Corner Type",
      "How to subdivide quad corners (anything other than Straight Cut will prevent n-gons)");

  RNA_def_float(ot->srna,
                "fractal",
                0.0f,
                0.0f,
                1e6f,
                "Fractal",
                "Fractal randomness factor",
                0.0f,
                1000.0f);
  RNA_def_float(ot->srna,
                "fractal_along_normal",
                0.0f,
                0.0f,
                1.0f,
                "Along Normal",
                "Apply fractal displacement along normal only",
                0.0f,
                1.0f);
  RNA_def_int(ot->srna,
              "seed",
              0,
              0,
              INT_MAX,
              "Random Seed",
              "Seed for the random number generator",
              0,
              255);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Edge Ring Subdivide Operator
 *
 * Bridge code shares props.
 *
 * \{ */

struct EdgeRingOpSubdProps {
  int interp_mode;
  int cuts;
  float smooth;

  int profile_shape;
  float profile_shape_factor;
};

static void mesh_operator_edgering_props(wmOperatorType *ot,
                                         const int cuts_min,
                                         const int cuts_default)
{
  /* NOTE: these values must match delete_mesh() event values. */
  static const EnumPropertyItem prop_subd_edgering_types[] = {
      {SUBD_RING_INTERP_LINEAR, "LINEAR", 0, "Linear", ""},
      {SUBD_RING_INTERP_PATH, "PATH", 0, "Blend Path", ""},
      {SUBD_RING_INTERP_SURF, "SURFACE", 0, "Blend Surface", ""},
      {0, nullptr, 0, nullptr, nullptr},
  };

  PropertyRNA *prop;

  prop = RNA_def_int(
      ot->srna, "number_cuts", cuts_default, 0, 1000, "Number of Cuts", "", cuts_min, 64);
  RNA_def_property_flag(prop, PROP_SKIP_SAVE);

  RNA_def_enum(ot->srna,
               "interpolation",
               prop_subd_edgering_types,
               SUBD_RING_INTERP_PATH,
               "Interpolation",
               "Interpolation method");

  RNA_def_float(
      ot->srna, "smoothness", 1.0f, 0.0f, 1e3f, "Smoothness", "Smoothness factor", 0.0f, 2.0f);

  /* profile-shape */
  RNA_def_float(ot->srna,
                "profile_shape_factor",
                0.0f,
                -1e3f,
                1e3f,
                "Profile Factor",
                "How much intermediary new edges are shrunk/expanded",
                -2.0f,
                2.0f);

  prop = RNA_def_property(ot->srna, "profile_shape", PROP_ENUM, PROP_NONE);
  RNA_def_property_enum_items(prop, rna_enum_proportional_falloff_curve_only_items);
  RNA_def_property_enum_default(prop, PROP_SMOOTH);
  RNA_def_property_ui_text(prop, "Profile Shape", "Shape of the profile");
  RNA_def_property_translation_context(prop,
                                       BLT_I18NCONTEXT_ID_CURVE_LEGACY); /* Abusing id_curve :/ */
}

static void mesh_operator_edgering_props_get(wmOperator *op, EdgeRingOpSubdProps *op_props)
{
  op_props->interp_mode = RNA_enum_get(op->ptr, "interpolation");
  op_props->cuts = RNA_int_get(op->ptr, "number_cuts");
  op_props->smooth = RNA_float_get(op->ptr, "smoothness");

  op_props->profile_shape = RNA_enum_get(op->ptr, "profile_shape");
  op_props->profile_shape_factor = RNA_float_get(op->ptr, "profile_shape_factor");
}

static wmOperatorStatus edbm_subdivide_edge_ring_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  EdgeRingOpSubdProps op_props;

  mesh_operator_edgering_props_get(op, &op_props);

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totedgesel == 0) {
      continue;
    }

    if (!EDBM_op_callf(em,
                       op,
                       "subdivide_edgering edges=%he interp_mode=%i cuts=%i smooth=%f "
                       "profile_shape=%i profile_shape_factor=%f",
                       BM_ELEM_SELECT,
                       op_props.interp_mode,
                       op_props.cuts,
                       op_props.smooth,
                       op_props.profile_shape,
                       op_props.profile_shape_factor))
    {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_subdivide_edgering(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Subdivide Edge-Ring";
  ot->description = "Subdivide perpendicular edges to the selected edge-ring";
  ot->idname = "MESH_OT_subdivide_edgering";

  /* API callbacks. */
  ot->exec = edbm_subdivide_edge_ring_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* properties */
  mesh_operator_edgering_props(ot, 1, 10);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Un-Subdivide Operator
 * \{ */

static wmOperatorStatus edbm_unsubdivide_exec(bContext *C, wmOperator *op)
{
  const int iterations = RNA_int_get(op->ptr, "iterations");
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if ((em->bm->totvertsel == 0) && (em->bm->totedgesel == 0) && (em->bm->totfacesel == 0)) {
      continue;
    }

    BMOperator bmop;
    EDBM_op_init(em, &bmop, op, "unsubdivide verts=%hv iterations=%i", BM_ELEM_SELECT, iterations);

    BMO_op_exec(em->bm, &bmop);

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }

    if ((em->selectmode & SCE_SELECT_VERTEX) == 0) {
      EDBM_selectmode_flush_ex(em, SCE_SELECT_VERTEX); /* need to flush vert->face first */
    }
    EDBM_selectmode_flush(em);

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_unsubdivide(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Un-Subdivide";
  ot->description = "Un-subdivide selected edges and faces";
  ot->idname = "MESH_OT_unsubdivide";

  /* API callbacks. */
  ot->exec = edbm_unsubdivide_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* props */
  RNA_def_int(
      ot->srna, "iterations", 2, 1, 1000, "Iterations", "Number of times to un-subdivide", 1, 100);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Delete Operator
 * \{ */

/* NOTE: these values must match delete_mesh() event values. */
enum {
  MESH_DELETE_VERT = 0,
  MESH_DELETE_EDGE = 1,
  MESH_DELETE_FACE = 2,
  MESH_DELETE_EDGE_FACE = 3,
  MESH_DELETE_ONLY_FACE = 4,
};

/** Remap modifier-owned Sculpt Extended payloads after a separated BMesh has
 * replaced the duplicate object's Mesh. The duplicate initially owns a deep
 * copy in the source corner order, while the hidden stable corner IDs copied
 * by BMesh describe the surviving subset and its new order. */
static void mesh_separate_remap_multires(Object &source, Object &destination)
{
  Mesh *mesh = id_cast<Mesh *>(destination.data);
  if (mesh == nullptr) {
    return;
  }

  ModifierData *source_md = static_cast<ModifierData *>(source.modifiers.first);
  for (ModifierData &destination_md : destination.modifiers) {
    if (!source_md) {
      break;
    }
    ModifierData *current_source_md = source_md;
    source_md = source_md->next;
    if (destination_md.type != eModifierType_Multires ||
        current_source_md->type != eModifierType_Multires)
    {
      continue;
    }
    auto &source_mmd = reinterpret_cast<MultiresModifierData &>(*current_source_md);
    auto &destination_mmd = reinterpret_cast<MultiresModifierData &>(destination_md);
    /* Ordinary Multires does not necessarily have persistent corner IDs.
     * Keep its native BMesh separation path instead of forcing a BSE rebase. */
    if (!bke::multires_layers::has_persistent_companions(destination_mmd)) {
      continue;
    }
    if (!bke::multires_layers::remap_after_topology_edit(destination_mmd, *mesh))
    {
      destination_mmd.sculpt_layer_recording = 0;
      BKE_modifier_set_error(
          &destination, &destination_md, "Sculpt layer separation remap failed; REC disabled");
      continue;
    }
    if (destination_mmd.totlvl == 0) {
      continue;
    }
    const auto inventory = bke::multires_layers::inspect_storage(destination_mmd, *mesh, true);
    if (inventory.rejected || inventory.binding != bke::multires_owner::Binding::Matched ||
        !bke::multires_layers::compatible(destination_mmd, *mesh))
    {
      destination_mmd.sculpt_layer_recording = 0;
      BKE_modifier_set_error(&destination, &destination_md, "Separated Multires binding is invalid");
      continue;
    }
    if (const char *error = multiresModifier_rebaseAfterSeparate(
            &source, &source_mmd, &destination, &destination_mmd))
    {
      destination_mmd.sculpt_layer_recording = 0;
      BKE_modifier_set_error(&destination, &destination_md, "%s", error);
    }
  }
}

static Mesh *mesh_separate_snapshot_source(Object &source)
{
  Mesh *mesh = id_cast<Mesh *>(source.data);
  if (!mesh) {
    return nullptr;
  }
  for (const ModifierData &md : source.modifiers) {
    if (md.type == eModifierType_Multires &&
        bke::multires_layers::has_persistent_companions(
            reinterpret_cast<const MultiresModifierData &>(md)))
    {
      return BKE_mesh_copy_for_eval(*mesh);
    }
  }
  return nullptr;
}

static void mesh_separate_rebase_remaining(Main *bmain,
                                           Object &source,
                                           Mesh *source_mesh_before,
                                           BMesh *bm)
{
  if (!source_mesh_before) {
    return;
  }
  Object source_before = dna::shallow_copy(source);
  source_before.data = &source_mesh_before->id;

  /* Publish the remaining BMesh now, while the pre-separation cage is still
   * available for tangent-frame conversion. Keeping free_data false also
   * updates the live BMesh identities for the eventual Edit Mode exit. */
  const bool in_edit_mode = source.mode & OB_MODE_EDIT;
  if (in_edit_mode) {
    EDBM_mesh_load_ex(bmain, &source, false);
  }
  else {
    BMeshToMeshParams params{};
    params.calc_object_remap = true;
    BM_mesh_bm_to_me(bmain, bm, id_cast<Mesh *>(source.data), &params);
  }
  for (ModifierData &md : source.modifiers) {
    if (md.type != eModifierType_Multires) {
      continue;
    }
    auto &destination_mmd = reinterpret_cast<MultiresModifierData &>(md);
    if (!bke::multires_layers::has_persistent_companions(destination_mmd)) {
      continue;
    }
    Mesh *remaining_mesh = id_cast<Mesh *>(source.data);
    if (!remaining_mesh ||
        (!in_edit_mode && bke::multires_layers::has_persistent_companions(destination_mmd) &&
         !bke::multires_layers::remap_after_topology_edit(destination_mmd, *remaining_mesh)))
    {
      destination_mmd.sculpt_layer_recording = 0;
      BKE_modifier_set_error(&source, &md, "Remaining Sculpt layer separation remap failed; REC disabled");
      continue;
    }
    if (bke::multires_layers::has_persistent_companions(destination_mmd) &&
        !bke::multires_layers::compatible(destination_mmd, *remaining_mesh))
    {
      destination_mmd.sculpt_layer_recording = 0;
      BKE_modifier_set_error(&source, &md, "Remaining Sculpt Layer binding is incompatible");
      continue;
    }
    if (destination_mmd.totlvl == 0) {
      continue;
    }
    if (remaining_mesh->corners_num == 0) {
      continue;
    }
    const auto inventory = bke::multires_layers::inspect_storage(
        destination_mmd, *remaining_mesh, true);
    if (inventory.rejected || inventory.binding != bke::multires_owner::Binding::Matched) {
      destination_mmd.sculpt_layer_recording = 0;
      BKE_modifier_set_error(&source, &md, "Remaining Multires corner ownership is invalid");
      continue;
    }
    /* Certify the complete next-flush writeback before touching Mesh
     * displacement values. Never copy a valid prefix then silently skip
     * mismatched live BMesh pages. Index mapping was set by BM->Mesh. */
    const MDisps *base_before = static_cast<const MDisps *>(
        CustomData_get_layer(&remaining_mesh->corner_data, CD_MDISPS));
    Array<MDisps *> live_grids(remaining_mesh->corners_num, nullptr);
    bool writeback_valid = base_before &&
        MEM_allocN_len(base_before) >= size_t(remaining_mesh->corners_num) * sizeof(MDisps) &&
        bm->totloop == remaining_mesh->corners_num;
    BMIter iter;
    BMFace *face;
    BM_ITER_MESH (face, &iter, bm, BM_FACES_OF_MESH) {
      if (!writeback_valid) break;
      BMLoop *loop = BM_FACE_FIRST_LOOP(face);
      BMLoop *first = loop;
      do {
        const int corner = BM_elem_index_get(loop);
        MDisps *grid = static_cast<MDisps *>(
            CustomData_bmesh_get(&bm->ldata, loop->head.data, CD_MDISPS));
        if (corner < 0 || corner >= remaining_mesh->corners_num || live_grids[corner] ||
            !grid || !grid->disps || !base_before[corner].disps ||
            grid->totdisp <= 0 || !(grid->totdisp == base_before[corner].totdisp) ||
            grid->level != base_before[corner].level ||
            MEM_allocN_len(grid->disps) < size_t(grid->totdisp) * sizeof(float[3]) ||
            MEM_allocN_len(base_before[corner].disps) <
                size_t(grid->totdisp) * sizeof(float[3]))
        {
          writeback_valid = false;
          break;
        }
        live_grids[corner] = grid;
      } while ((loop = loop->next) != first);
    }
    if (!writeback_valid ||
        std::find(live_grids.begin(), live_grids.end(), nullptr) != live_grids.end())
    {
      destination_mmd.sculpt_layer_recording = 0;
      BKE_modifier_set_error(&source, &md, "Remaining Multires BMesh writeback is incompatible");
      continue;
    }

    if (const char *error = multiresModifier_rebaseAfterSeparate(
            &source_before, &destination_mmd, &source, &destination_mmd))
    {
      destination_mmd.sculpt_layer_recording = 0;
      BKE_modifier_set_error(&source, &md, "%s", error);
      continue;
    }
    /* Reacquire the Mesh directory after the rebase's copy-on-write.
     * Descriptors and sample extents remain the same by contract. */
    const MDisps *base = static_cast<const MDisps *>(
        CustomData_get_layer(&remaining_mesh->corner_data, CD_MDISPS));
    for (const int corner : live_grids.index_range()) {
      MDisps *grid = live_grids[corner];
      for (int sample = 0; sample < grid->totdisp; sample++) {
        std::copy_n(base[corner].disps[sample], 3, grid->disps[sample]);
      }
    }
  }
  BKE_id_free(nullptr, source_mesh_before);
}

static void edbm_report_delete_info(ReportList *reports,
                                    const int totelem_old[3],
                                    const int totelem_new[3])
{
  BKE_reportf(reports,
              RPT_INFO,
              "Removed: %d vertices, %d edges, %d faces",
              totelem_old[0] - totelem_new[0],
              totelem_old[1] - totelem_new[1],
              totelem_old[2] - totelem_new[2]);
}

static wmOperatorStatus edbm_delete_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);

  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  bool changed_multi = false;

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    const int type = RNA_enum_get(op->ptr, "type");

    switch (type) {
      case MESH_DELETE_VERT: /* Erase Vertices */
        if (em->bm->totvertsel == 0) {
          continue;
        }
        BM_custom_loop_normals_to_vector_layer(em->bm);
        if (!EDBM_op_callf(em, op, "delete geom=%hv context=%i", BM_ELEM_SELECT, DEL_VERTS)) {
          continue;
        }
        break;
      case MESH_DELETE_EDGE: /* Erase Edges */
        if (em->bm->totedgesel == 0) {
          continue;
        }
        BM_custom_loop_normals_to_vector_layer(em->bm);
        if (!EDBM_op_callf(em, op, "delete geom=%he context=%i", BM_ELEM_SELECT, DEL_EDGES)) {
          continue;
        }
        break;
      case MESH_DELETE_FACE: /* Erase Faces */
        if (em->bm->totfacesel == 0) {
          continue;
        }
        BM_custom_loop_normals_to_vector_layer(em->bm);
        if (!EDBM_op_callf(em, op, "delete geom=%hf context=%i", BM_ELEM_SELECT, DEL_FACES)) {
          continue;
        }
        break;
      case MESH_DELETE_EDGE_FACE: /* Edges and Faces */
        if ((em->bm->totedgesel == 0) && (em->bm->totfacesel == 0)) {
          continue;
        }
        BM_custom_loop_normals_to_vector_layer(em->bm);
        if (!EDBM_op_callf(em, op, "delete geom=%hef context=%i", BM_ELEM_SELECT, DEL_EDGESFACES))
        {
          continue;
        }
        break;
      case MESH_DELETE_ONLY_FACE: /* Only faces. */
        if (em->bm->totfacesel == 0) {
          continue;
        }
        BM_custom_loop_normals_to_vector_layer(em->bm);
        if (!EDBM_op_callf(em, op, "delete geom=%hf context=%i", BM_ELEM_SELECT, DEL_ONLYFACES)) {
          continue;
        }
        break;
      default:
        BLI_assert(0);
        break;
    }

    changed_multi = true;

    EDBM_flag_disable_all(em, BM_ELEM_SELECT);

    BM_custom_loop_normals_from_vector_layer(em->bm, false);

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);

    DEG_id_tag_update(obedit->data, ID_RECALC_SELECT);
    WM_event_add_notifier(C, NC_GEOM | ND_SELECT, obedit->data);
  }

  return changed_multi ? OPERATOR_FINISHED : OPERATOR_CANCELLED;
}

void MESH_OT_delete(wmOperatorType *ot)
{
  static const EnumPropertyItem prop_mesh_delete_types[] = {
      {MESH_DELETE_VERT, "VERT", 0, "Vertices", ""},
      {MESH_DELETE_EDGE, "EDGE", 0, "Edges", ""},
      {MESH_DELETE_FACE, "FACE", 0, "Faces", ""},
      {MESH_DELETE_EDGE_FACE, "EDGE_FACE", 0, "Only Edges & Faces", ""},
      {MESH_DELETE_ONLY_FACE, "ONLY_FACE", 0, "Only Faces", ""},
      {0, nullptr, 0, nullptr, nullptr},
  };

  /* identifiers */
  ot->name = "Delete";
  ot->description = "Delete selected vertices, edges or faces";
  ot->idname = "MESH_OT_delete";

  /* API callbacks. */
  ot->invoke = WM_menu_invoke;
  ot->exec = edbm_delete_exec;

  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* props */
  ot->prop = RNA_def_enum(ot->srna,
                          "type",
                          prop_mesh_delete_types,
                          MESH_DELETE_VERT,
                          "Type",
                          "Method used for deleting mesh data");
  RNA_def_property_flag(ot->prop, PROP_HIDDEN | PROP_SKIP_SAVE);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Delete Loose Operator
 * \{ */

static bool bm_face_is_loose(BMFace *f)
{
  BMLoop *l_iter, *l_first;

  l_iter = l_first = BM_FACE_FIRST_LOOP(f);
  do {
    if (!BM_edge_is_boundary(l_iter->e)) {
      return false;
    }
  } while ((l_iter = l_iter->next) != l_first);

  return true;
}

static wmOperatorStatus edbm_delete_loose_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  int totelem_old_sel[3];
  int totelem_old[3];

  Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  EDBM_mesh_stats_multi(objects, totelem_old, totelem_old_sel);

  const bool use_verts = (RNA_boolean_get(op->ptr, "use_verts") && totelem_old_sel[0]);
  const bool use_edges = (RNA_boolean_get(op->ptr, "use_edges") && totelem_old_sel[1]);
  const bool use_faces = (RNA_boolean_get(op->ptr, "use_faces") && totelem_old_sel[2]);

  for (Object *obedit : objects) {

    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;
    BMIter iter;

    BM_mesh_elem_hflag_disable_all(bm, BM_VERT | BM_EDGE | BM_FACE, BM_ELEM_TAG, false);

    if (use_faces) {
      BMFace *f;

      BM_ITER_MESH (f, &iter, bm, BM_FACES_OF_MESH) {
        if (BM_elem_flag_test(f, BM_ELEM_SELECT)) {
          BM_elem_flag_set(f, BM_ELEM_TAG, bm_face_is_loose(f));
        }
      }

      BM_mesh_delete_hflag_context(bm, BM_ELEM_TAG, DEL_FACES);
    }

    if (use_edges) {
      BMEdge *e;

      BM_ITER_MESH (e, &iter, bm, BM_EDGES_OF_MESH) {
        if (BM_elem_flag_test(e, BM_ELEM_SELECT)) {
          BM_elem_flag_set(e, BM_ELEM_TAG, BM_edge_is_wire(e));
        }
      }

      BM_mesh_delete_hflag_context(bm, BM_ELEM_TAG, DEL_EDGES);
    }

    if (use_verts) {
      BMVert *v;

      BM_ITER_MESH (v, &iter, bm, BM_VERTS_OF_MESH) {
        if (BM_elem_flag_test(v, BM_ELEM_SELECT)) {
          BM_elem_flag_set(v, BM_ELEM_TAG, (v->e == nullptr));
        }
      }

      BM_mesh_delete_hflag_context(bm, BM_ELEM_TAG, DEL_VERTS);
    }

    EDBM_flag_disable_all(em, BM_ELEM_SELECT);

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  int totelem_new[3];
  EDBM_mesh_stats_multi(objects, totelem_new, nullptr);

  edbm_report_delete_info(op->reports, totelem_old, totelem_new);

  return OPERATOR_FINISHED;
}

void MESH_OT_delete_loose(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Delete Loose";
  ot->description = "Delete loose vertices, edges or faces";
  ot->idname = "MESH_OT_delete_loose";

  /* API callbacks. */
  ot->exec = edbm_delete_loose_exec;

  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* props */
  RNA_def_boolean(ot->srna, "use_verts", true, "Vertices", "Remove loose vertices");
  RNA_def_boolean(ot->srna, "use_edges", true, "Edges", "Remove loose edges");
  RNA_def_boolean(ot->srna, "use_faces", false, "Faces", "Remove loose faces");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Collapse Edge Operator
 * \{ */

static wmOperatorStatus edbm_collapse_edge_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totedgesel == 0) {
      continue;
    }

    if (!EDBM_op_callf(em, op, "collapse edges=%he uvs=%b", BM_ELEM_SELECT, true)) {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_edge_collapse(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Collapse Edges & Faces";
  ot->description =
      "Collapse isolated edge and face regions, merging data such as UVs and color attributes. "
      "This can collapse edge-rings as well as regions of connected faces into vertices";
  ot->idname = "MESH_OT_edge_collapse";

  /* API callbacks. */
  ot->exec = edbm_collapse_edge_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Create Edge/Face Operator
 * \{ */

static bool edbm_add_edge_face__smooth_get(BMesh *bm)
{
  BMEdge *e;
  BMIter iter;

  uint vote_on_smooth[2] = {0, 0};

  BM_ITER_MESH (e, &iter, bm, BM_EDGES_OF_MESH) {
    if (BM_elem_flag_test(e, BM_ELEM_SELECT) && e->l) {
      vote_on_smooth[BM_elem_flag_test_bool(e->l->f, BM_ELEM_SMOOTH)]++;
    }
  }

  return (vote_on_smooth[0] < vote_on_smooth[1]);
}

#ifdef USE_FACE_CREATE_SEL_EXTEND
/**
 * Function used to get a fixed number of edges linked to a vertex that passes a test function.
 * This is used so we can request all boundary edges connected to a vertex for eg.
 */
static int edbm_add_edge_face_exec__vert_edge_lookup(
    BMVert *v, BMEdge *e_used, BMEdge **e_arr, const int e_arr_len, bool (*func)(const BMEdge *))
{
  BMIter iter;
  BMEdge *e_iter;
  int i = 0;
  BM_ITER_ELEM (e_iter, &iter, v, BM_EDGES_OF_VERT) {
    if (BM_elem_flag_test(e_iter, BM_ELEM_HIDDEN) == false) {
      if ((e_used == nullptr) || (e_used != e_iter)) {
        if (func(e_iter)) {
          e_arr[i++] = e_iter;
          if (i >= e_arr_len) {
            break;
          }
        }
      }
    }
  }
  return i;
}

static BMElem *edbm_add_edge_face_exec__tricky_extend_sel(BMesh *bm)
{
  BMIter iter;
  bool found = false;

  if (bm->totvertsel == 1 && bm->totedgesel == 0 && bm->totfacesel == 0) {
    /* first look for 2 boundary edges */
    BMVert *v;

    BM_ITER_MESH (v, &iter, bm, BM_VERTS_OF_MESH) {
      if (BM_elem_flag_test(v, BM_ELEM_SELECT)) {
        found = true;
        break;
      }
    }

    if (found) {
      BMEdge *ed_pair[3];
      if (((edbm_add_edge_face_exec__vert_edge_lookup(v, nullptr, ed_pair, 3, BM_edge_is_wire) ==
            2) &&
           (BM_edge_share_face_check(ed_pair[0], ed_pair[1]) == false)) ||

          ((edbm_add_edge_face_exec__vert_edge_lookup(
                v, nullptr, ed_pair, 3, BM_edge_is_boundary) == 2) &&
           (BM_edge_share_face_check(ed_pair[0], ed_pair[1]) == false)))
      {
        BMEdge *e_other = BM_edge_exists(BM_edge_other_vert(ed_pair[0], v),
                                         BM_edge_other_vert(ed_pair[1], v));
        BM_edge_select_set(bm, ed_pair[0], true);
        BM_edge_select_set(bm, ed_pair[1], true);
        if (e_other) {
          BM_edge_select_set(bm, e_other, true);
        }
        return reinterpret_cast<BMElem *>(v);
      }
    }
  }
  else if (bm->totvertsel == 2 && bm->totedgesel == 1 && bm->totfacesel == 0) {
    /* first look for 2 boundary edges */
    BMEdge *e;

    BM_ITER_MESH (e, &iter, bm, BM_EDGES_OF_MESH) {
      if (BM_elem_flag_test(e, BM_ELEM_SELECT)) {
        found = true;
        break;
      }
    }
    if (found) {
      BMEdge *ed_pair_v1[2];
      BMEdge *ed_pair_v2[2];
      if (((edbm_add_edge_face_exec__vert_edge_lookup(e->v1, e, ed_pair_v1, 2, BM_edge_is_wire) ==
            1) &&
           (edbm_add_edge_face_exec__vert_edge_lookup(e->v2, e, ed_pair_v2, 2, BM_edge_is_wire) ==
            1) &&
           (BM_edge_share_face_check(e, ed_pair_v1[0]) == false) &&
           (BM_edge_share_face_check(e, ed_pair_v2[0]) == false)) ||

#  if 1 /* better support mixed cases #37203. */
          ((edbm_add_edge_face_exec__vert_edge_lookup(e->v1, e, ed_pair_v1, 2, BM_edge_is_wire) ==
            1) &&
           (edbm_add_edge_face_exec__vert_edge_lookup(
                e->v2, e, ed_pair_v2, 2, BM_edge_is_boundary) == 1) &&
           (BM_edge_share_face_check(e, ed_pair_v1[0]) == false) &&
           (BM_edge_share_face_check(e, ed_pair_v2[0]) == false)) ||

          ((edbm_add_edge_face_exec__vert_edge_lookup(
                e->v1, e, ed_pair_v1, 2, BM_edge_is_boundary) == 1) &&
           (edbm_add_edge_face_exec__vert_edge_lookup(e->v2, e, ed_pair_v2, 2, BM_edge_is_wire) ==
            1) &&
           (BM_edge_share_face_check(e, ed_pair_v1[0]) == false) &&
           (BM_edge_share_face_check(e, ed_pair_v2[0]) == false)) ||
#  endif

          ((edbm_add_edge_face_exec__vert_edge_lookup(
                e->v1, e, ed_pair_v1, 2, BM_edge_is_boundary) == 1) &&
           (edbm_add_edge_face_exec__vert_edge_lookup(
                e->v2, e, ed_pair_v2, 2, BM_edge_is_boundary) == 1) &&
           (BM_edge_share_face_check(e, ed_pair_v1[0]) == false) &&
           (BM_edge_share_face_check(e, ed_pair_v2[0]) == false)))
      {
        BMVert *v1_other = BM_edge_other_vert(ed_pair_v1[0], e->v1);
        BMVert *v2_other = BM_edge_other_vert(ed_pair_v2[0], e->v2);
        BMEdge *e_other = (v1_other != v2_other) ? BM_edge_exists(v1_other, v2_other) : nullptr;
        BM_edge_select_set(bm, ed_pair_v1[0], true);
        BM_edge_select_set(bm, ed_pair_v2[0], true);
        if (e_other) {
          BM_edge_select_set(bm, e_other, true);
        }
        return reinterpret_cast<BMElem *>(e);
      }
    }
  }

  return nullptr;
}
static void edbm_add_edge_face_exec__tricky_finalize_sel(BMesh *bm, BMElem *ele_desel, BMFace *f)
{
  /* Now we need to find the edge that isn't connected to this element. */
  BM_select_history_clear(bm);

  /* Notes on hidden geometry:
   * - Un-hide the face since its possible hidden was copied when copying
   *   surrounding face attributes.
   * - Un-hide before adding to select history
   *   since we may extend into an existing, hidden vert/edge.
   */

  BM_elem_flag_disable(f, BM_ELEM_HIDDEN);
  BM_face_select_set(bm, f, false);

  if (ele_desel->head.htype == BM_VERT) {
    BMLoop *l = BM_face_vert_share_loop(f, reinterpret_cast<BMVert *>(ele_desel));
    BLI_assert(f->len == 3);
    BM_vert_select_set(bm, reinterpret_cast<BMVert *>(ele_desel), false);
    BM_edge_select_set(bm, l->next->e, true);
    BM_select_history_store(bm, l->next->e);
  }
  else {
    BMLoop *l = BM_face_edge_share_loop(f, reinterpret_cast<BMEdge *>(ele_desel));
    BLI_assert(ELEM(f->len, 4, 3));

    BM_edge_select_set(bm, reinterpret_cast<BMEdge *>(ele_desel), false);
    if (f->len == 4) {
      BMEdge *e_active = l->next->next->e;
      BM_elem_flag_disable(e_active, BM_ELEM_HIDDEN);
      BM_edge_select_set(bm, e_active, true);
      BM_select_history_store(bm, e_active);
    }
    else {
      BMVert *v_active = l->next->next->v;
      BM_elem_flag_disable(v_active, BM_ELEM_HIDDEN);
      BM_vert_select_set(bm, v_active, true);
      BM_select_history_store(bm, v_active);
    }
  }
}
#endif /* USE_FACE_CREATE_SEL_EXTEND */

static wmOperatorStatus edbm_add_edge_face_exec(bContext *C, wmOperator *op)
{
  /* When this is used to dissolve we could avoid this, but checking isn't too slow. */
  bool changed_multi = false;
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if ((em->bm->totvertsel == 0) && (em->bm->totedgesel == 0) && (em->bm->totfacesel == 0)) {
      continue;
    }

    bool use_smooth = edbm_add_edge_face__smooth_get(em->bm);
    int totedge_orig = em->bm->totedge;
    int totface_orig = em->bm->totface;

    BMOperator bmop;
#ifdef USE_FACE_CREATE_SEL_EXTEND
    BMElem *ele_desel;
    BMFace *ele_desel_face;

    /* be extra clever, figure out if a partial selection should be extended so we can create
     * geometry with single vert or single edge selection. */
    ele_desel = edbm_add_edge_face_exec__tricky_extend_sel(em->bm);
#endif
    if (!EDBM_op_init(em,
                      &bmop,
                      op,
                      "contextual_create geom=%hfev mat_nr=%i use_smooth=%b",
                      BM_ELEM_SELECT,
                      em->mat_nr,
                      use_smooth))
    {
      continue;
    }

    BMO_op_exec(em->bm, &bmop);

    /* cancel if nothing was done */
    if ((totedge_orig == em->bm->totedge) && (totface_orig == em->bm->totface)) {
      EDBM_op_finish(em, &bmop, op, true);
      continue;
    }
#ifdef USE_FACE_CREATE_SEL_EXTEND
    /* normally we would want to leave the new geometry selected,
     * but being able to press F many times to add geometry is too useful! */
    if (ele_desel && (BMO_slot_buffer_len(bmop.slots_out, "faces.out") == 1) &&
        (ele_desel_face = static_cast<BMFace *>(
             BMO_slot_buffer_get_first(bmop.slots_out, "faces.out"))))
    {
      edbm_add_edge_face_exec__tricky_finalize_sel(em->bm, ele_desel, ele_desel_face);
    }
    else
#endif
    {
      /* Newly created faces may include existing hidden edges,
       * copying face data from surrounding, may have copied hidden face flag too.
       *
       * Important that faces use flushing since 'edges.out'
       * won't include hidden edges that already existed.
       */
      BMO_slot_buffer_hflag_disable(
          em->bm, bmop.slots_out, "faces.out", BM_FACE, BM_ELEM_HIDDEN, true);
      BMO_slot_buffer_hflag_disable(
          em->bm, bmop.slots_out, "edges.out", BM_EDGE, BM_ELEM_HIDDEN, false);

      BMO_slot_buffer_hflag_enable(
          em->bm, bmop.slots_out, "faces.out", BM_FACE, BM_ELEM_SELECT, true);
      BMO_slot_buffer_hflag_enable(
          em->bm, bmop.slots_out, "edges.out", BM_EDGE, BM_ELEM_SELECT, true);
    }

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
    changed_multi = true;
  }

  if (!changed_multi) {
    return OPERATOR_CANCELLED;
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_edge_face_add(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Make Edge/Face";
  ot->description = "Add an edge or face to selected";
  ot->idname = "MESH_OT_edge_face_add";

  /* API callbacks. */
  ot->exec = edbm_add_edge_face_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Mark Edge (Seam) Operator
 * \{ */

static wmOperatorStatus edbm_mark_seam_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  BMEdge *eed;
  BMIter iter;
  const bool clear = RNA_boolean_get(op->ptr, "clear");

  Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;

    if (bm->totedgesel == 0) {
      continue;
    }

    if (clear) {
      BM_ITER_MESH (eed, &iter, bm, BM_EDGES_OF_MESH) {
        if (!BM_elem_flag_test(eed, BM_ELEM_SELECT) || BM_elem_flag_test(eed, BM_ELEM_HIDDEN)) {
          continue;
        }

        BM_elem_flag_disable(eed, BM_ELEM_SEAM);
      }
    }
    else {
      BM_ITER_MESH (eed, &iter, bm, BM_EDGES_OF_MESH) {
        if (!BM_elem_flag_test(eed, BM_ELEM_SELECT) || BM_elem_flag_test(eed, BM_ELEM_HIDDEN)) {
          continue;
        }
        BM_elem_flag_enable(eed, BM_ELEM_SEAM);
      }
    }
  }

  ED_uvedit_live_unwrap(scene, objects);

  for (Object *obedit : objects) {
    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_mark_seam(wmOperatorType *ot)
{
  PropertyRNA *prop;

  /* identifiers */
  ot->name = "Mark Seam";
  ot->idname = "MESH_OT_mark_seam";
  ot->description = "(Un)mark selected edges as a seam";

  /* API callbacks. */
  ot->exec = edbm_mark_seam_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  prop = RNA_def_boolean(ot->srna, "clear", false, "Clear", "");
  RNA_def_property_flag(prop, PROP_HIDDEN | PROP_SKIP_SAVE);

  WM_operatortype_props_advanced_begin(ot);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Mark Edge (Sharp) Operator
 * \{ */

static wmOperatorStatus edbm_mark_sharp_exec(bContext *C, wmOperator *op)
{
  BMEdge *eed;
  BMIter iter;
  const bool clear = RNA_boolean_get(op->ptr, "clear");
  const bool use_verts = RNA_boolean_get(op->ptr, "use_verts");
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);

  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;

    if ((use_verts && bm->totvertsel == 0) || (!use_verts && bm->totedgesel == 0)) {
      continue;
    }

    BM_ITER_MESH (eed, &iter, bm, BM_EDGES_OF_MESH) {
      if (use_verts) {
        if (!(BM_elem_flag_test(eed->v1, BM_ELEM_SELECT) ||
              BM_elem_flag_test(eed->v2, BM_ELEM_SELECT)))
        {
          continue;
        }
      }
      else if (!BM_elem_flag_test(eed, BM_ELEM_SELECT)) {
        continue;
      }

      BM_elem_flag_set(eed, BM_ELEM_SMOOTH, clear);
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_mark_sharp(wmOperatorType *ot)
{
  PropertyRNA *prop;

  /* identifiers */
  ot->name = "Mark Sharp";
  ot->idname = "MESH_OT_mark_sharp";
  ot->description = "(Un)mark selected edges as sharp";

  /* API callbacks. */
  ot->exec = edbm_mark_sharp_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  prop = RNA_def_boolean(ot->srna, "clear", false, "Clear", "");
  RNA_def_property_flag(prop, PROP_HIDDEN | PROP_SKIP_SAVE);
  prop = RNA_def_boolean(
      ot->srna,
      "use_verts",
      false,
      "Vertices",
      "Consider vertices instead of edges to select which edges to (un)tag as sharp");
  RNA_def_property_flag(prop, PROP_SKIP_SAVE);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Connect Vertex Path Operator
 * \{ */

static bool edbm_connect_vert_pair(BMEditMesh *em, Mesh *mesh, wmOperator *op)
{
  BMesh *bm = em->bm;
  BMOperator bmop;
  const int verts_len = bm->totvertsel;
  bool is_pair = (verts_len == 2);
  int len = 0;
  bool check_degenerate = true;

  bool checks_succeded = true;

  /* sanity check */
  if (verts_len < 2) {
    return false;
  }

  BMVert **verts = MEM_new_array_uninitialized<BMVert *>(verts_len, __func__);
  {
    BMIter iter;
    BMVert *v;
    int i = 0;

    BM_ITER_MESH (v, &iter, bm, BM_VERTS_OF_MESH) {
      if (BM_elem_flag_test(v, BM_ELEM_SELECT)) {
        verts[i++] = v;
      }
    }

    if (BM_vert_pair_share_face_check_cb(
            verts[0], verts[1], BM_elem_cb_check_hflag_disabled_simple(BMFace *, BM_ELEM_HIDDEN)))
    {
      check_degenerate = false;
      is_pair = false;
    }
  }

  if (is_pair) {
    if (!EDBM_op_init(em,
                      &bmop,
                      op,
                      "connect_vert_pair verts=%eb verts_exclude=%hv faces_exclude=%hf",
                      verts,
                      verts_len,
                      BM_ELEM_HIDDEN,
                      BM_ELEM_HIDDEN))
    {
      checks_succeded = false;
    }
  }
  else {
    if (!EDBM_op_init(em,
                      &bmop,
                      op,
                      "connect_verts verts=%eb faces_exclude=%hf check_degenerate=%b",
                      verts,
                      verts_len,
                      BM_ELEM_HIDDEN,
                      check_degenerate))
    {
      checks_succeded = false;
    }
  }
  if (checks_succeded) {
    BMBackup em_backup = EDBM_redo_state_store(em);

    BM_custom_loop_normals_to_vector_layer(bm);

    BMO_op_exec(bm, &bmop);
    const bool failure = BMO_error_occurred_at_level(bm, BMO_ERROR_FATAL);
    len = BMO_slot_get(bmop.slots_out, "edges.out")->len;

    if (len && is_pair) {
      /* new verts have been added, we have to select the edges, not just flush */
      BMO_slot_buffer_hflag_enable(
          em->bm, bmop.slots_out, "edges.out", BM_EDGE, BM_ELEM_SELECT, true);
    }

    bool em_backup_free = true;
    if (!EDBM_op_finish(em, &bmop, op, false)) {
      len = 0;
    }
    else if (failure) {
      len = 0;
      EDBM_redo_state_restore_and_free(&em_backup, em, true);
      em_backup_free = false;
    }
    else {
      /* so newly created edges get the selection state from the vertex */
      EDBM_selectmode_flush(em);

      BM_custom_loop_normals_from_vector_layer(bm, false);

      EDBMUpdate_Params params{};
      params.calc_looptris = true;
      params.calc_normals = false;
      params.is_destructive = true;
      EDBM_update(mesh, &params);
    }

    if (em_backup_free) {
      EDBM_redo_state_free(&em_backup);
    }
  }
  MEM_delete(verts);

  return len;
}

static wmOperatorStatus edbm_vert_connect_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  uint failed_objects_len = 0;
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (!edbm_connect_vert_pair(em, id_cast<Mesh *>(obedit->data), op)) {
      failed_objects_len++;
    }
  }
  return failed_objects_len == objects.size() ? OPERATOR_CANCELLED : OPERATOR_FINISHED;
}

void MESH_OT_vert_connect(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Vertex Connect";
  ot->idname = "MESH_OT_vert_connect";
  ot->description = "Connect selected vertices of faces, splitting the face";

  /* API callbacks. */
  ot->exec = edbm_vert_connect_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Connect Vertex Path Operator
 * \{ */

/**
 * check that endpoints are verts and only have a single selected edge connected.
 */
static bool bm_vert_is_select_history_open(BMesh *bm)
{
  BMEditSelection *ele_a = static_cast<BMEditSelection *>(bm->selected.first);
  BMEditSelection *ele_b = static_cast<BMEditSelection *>(bm->selected.last);
  if ((ele_a->htype == BM_VERT) && (ele_b->htype == BM_VERT)) {
    if ((BM_iter_elem_count_flag(
             BM_EDGES_OF_VERT, reinterpret_cast<BMVert *>(ele_a->ele), BM_ELEM_SELECT, true) ==
         1) &&
        (BM_iter_elem_count_flag(
             BM_EDGES_OF_VERT, reinterpret_cast<BMVert *>(ele_b->ele), BM_ELEM_SELECT, true) == 1))
    {
      return true;
    }
  }

  return false;
}

static bool bm_vert_connect_pair(BMesh *bm,
                                 BMVert *v_a,
                                 BMVert *v_b,
                                 const bool skip_normals = false)
{
  BMOperator bmop;
  BMVert **verts;
  const int totedge_orig = bm->totedge;

  BMO_op_init(bm, &bmop, BMO_FLAG_DEFAULTS, "connect_vert_pair");

  verts = static_cast<BMVert **>(BMO_slot_buffer_alloc(&bmop, bmop.slots_in, "verts", 2));
  verts[0] = v_a;
  verts[1] = v_b;

  /* Note that normals may be overridden when connecting more than 2 vertices. */
  if (!skip_normals) {
    BM_vert_normal_update(verts[0]);
    BM_vert_normal_update(verts[1]);
  }

  BMO_op_exec(bm, &bmop);
  BMO_slot_buffer_hflag_enable(bm, bmop.slots_out, "edges.out", BM_EDGE, BM_ELEM_SELECT, true);
  BMO_op_finish(bm, &bmop);
  return (bm->totedge != totedge_orig);
}

static bool bm_vert_connect_select_history(BMesh *bm)
{
  /* Logic is as follows:
   *
   * - If there are any isolated/wire verts - connect as edges.
   * - Otherwise connect faces.
   * - If all edges have been created already, closed the loop.
   */
  if (BLI_listbase_count_at_most(&bm->selected, 2) == 2 && (bm->totvertsel > 2)) {
    BMEditSelection *ese;
    int tot = 0;
    bool changed = false;
    bool has_wire = false;
    // bool all_verts;

    /* ensure all verts have history */
    for (ese = static_cast<BMEditSelection *>(bm->selected.first); ese; ese = ese->next, tot++) {
      BMVert *v;
      if (ese->htype != BM_VERT) {
        break;
      }
      v = reinterpret_cast<BMVert *>(ese->ele);
      if ((has_wire == false) && ((v->e == nullptr) || BM_vert_is_wire(v))) {
        has_wire = true;
      }
    }
    // all_verts = (ese == nullptr);

    if (has_wire == false) {
      /* all verts have faces , connect verts via faces! */
      if (tot == bm->totvertsel) {
        BMEditSelection *ese_last;
        Map<BMVert *, float3> orig_normals;

        /* Connecting more than 2 vertices can change the mesh normal state, which can break
         * symmetry in cases where it is expected so we store the original normals to restore
         * later before connecting. See #154197 */
        const bool is_multi_cut = (bm->totvertsel > 2);
        if (is_multi_cut) {
          for (ese_last = static_cast<BMEditSelection *>(bm->selected.first); ese_last;
               ese_last = ese_last->next)
          {
            BMVert *v = reinterpret_cast<BMVert *>(ese_last->ele);
            BM_vert_normal_update(v);
            orig_normals.add(v, v->no);
          }
        }
        ese_last = static_cast<BMEditSelection *>(bm->selected.first);
        ese = ese_last->next;

        do {

          if (BM_edge_exists(reinterpret_cast<BMVert *>(ese_last->ele),
                             reinterpret_cast<BMVert *>(ese->ele)))
          {
            /* pass, edge exists (and will be selected) */
          }
          else {
            BMVert *v_last = reinterpret_cast<BMVert *>(ese_last->ele);
            BMVert *v_curr = reinterpret_cast<BMVert *>(ese->ele);

            if (is_multi_cut) {
              BLI_assert(orig_normals.contains(v_last));
              BLI_assert(orig_normals.contains(v_curr));
              copy_v3_v3(v_last->no, orig_normals.lookup(v_last));
              copy_v3_v3(v_curr->no, orig_normals.lookup(v_curr));
            }
            changed |= bm_vert_connect_pair(bm, v_last, v_curr, is_multi_cut);
          }
        } while ((void)(ese_last = ese), (ese = ese->next));

        if (changed) {
          return true;
        }
      }

      if (changed == false) {
        /* existing loops: close the selection */
        if (bm_vert_is_select_history_open(bm)) {
          changed |= bm_vert_connect_pair(
              bm,
              reinterpret_cast<BMVert *>(
                  (static_cast<BMEditSelection *>(bm->selected.first))->ele),
              reinterpret_cast<BMVert *>(
                  (static_cast<BMEditSelection *>(bm->selected.last))->ele));

          if (changed) {
            return true;
          }
        }
      }
    }

    else {
      /* no faces, simply connect the verts by edges */
      BMEditSelection *ese_prev;
      ese_prev = static_cast<BMEditSelection *>(bm->selected.first);
      ese = ese_prev->next;

      do {
        if (BM_edge_exists(reinterpret_cast<BMVert *>(ese_prev->ele),
                           reinterpret_cast<BMVert *>(ese->ele)))
        {
          /* pass, edge exists (and will be selected) */
        }
        else {
          BMEdge *e;
          e = BM_edge_create(bm,
                             reinterpret_cast<BMVert *>(ese_prev->ele),
                             reinterpret_cast<BMVert *>(ese->ele),
                             nullptr,
                             eBMCreateFlag(0));
          BM_edge_select_set(bm, e, true);
          changed = true;
        }
      } while ((void)(ese_prev = ese), (ese = ese->next));

      if (changed == false) {
        /* existing loops: close the selection */
        if (bm_vert_is_select_history_open(bm)) {
          BMEdge *e;
          ese_prev = static_cast<BMEditSelection *>(bm->selected.first);
          ese = static_cast<BMEditSelection *>(bm->selected.last);
          e = BM_edge_create(bm,
                             reinterpret_cast<BMVert *>(ese_prev->ele),
                             reinterpret_cast<BMVert *>(ese->ele),
                             nullptr,
                             eBMCreateFlag(0));
          BM_edge_select_set(bm, e, true);
        }
      }

      return true;
    }
  }

  return false;
}

/**
 * Convert an edge selection to a temp vertex selection
 * (which must be cleared after use as a path to connect).
 */
static bool bm_vert_connect_select_history_edge_to_vert_path(
    BMesh *bm, ListBaseT<BMEditSelection> *r_selected)
{
  ListBaseT<BMEditSelection> selected_orig = {nullptr, nullptr};
  int edges_len = 0;
  bool side = false;

  /* first check all edges are OK */
  for (BMEditSelection &ese : bm->selected) {
    if (ese.htype == BM_EDGE) {
      edges_len += 1;
    }
    else {
      return false;
    }
  }
  /* if this is a mixed selection, bail out! */
  if (bm->totedgesel != edges_len) {
    return false;
  }

  std::swap(bm->selected, selected_orig);

  /* convert edge selection into 2 ordered loops (where the first edge ends up in the middle) */
  for (BMEditSelection &ese : selected_orig) {
    BMEdge *e_curr = reinterpret_cast<BMEdge *>(ese.ele);
    BMEdge *e_prev = ese.prev ? reinterpret_cast<BMEdge *>(ese.prev->ele) : nullptr;
    BMLoop *l_curr;
    BMLoop *l_prev;
    BMVert *v;

    if (e_prev) {
      BMFace *f = BM_edge_pair_share_face_by_len(e_curr, e_prev, &l_curr, &l_prev, true);
      if (f) {
        if ((e_curr->v1 != l_curr->v) == (e_prev->v1 != l_prev->v)) {
          side = !side;
        }
      }
      else if (is_quad_flip_v3(e_curr->v1->co, e_curr->v2->co, e_prev->v2->co, e_prev->v1->co)) {
        side = !side;
      }
    }

    v = (&e_curr->v1)[side];
    if (!bm->selected.last ||
        reinterpret_cast<BMVert *>((static_cast<BMEditSelection *>(bm->selected.last))->ele) != v)
    {
      BM_select_history_store_notest(bm, v);
    }

    v = (&e_curr->v1)[!side];
    if (!bm->selected.first ||
        reinterpret_cast<BMVert *>((static_cast<BMEditSelection *>(bm->selected.first))->ele) != v)
    {
      BM_select_history_store_head_notest(bm, v);
    }

    e_prev = e_curr;
  }

  *r_selected = bm->selected;
  bm->selected = selected_orig;

  return true;
}

static wmOperatorStatus edbm_vert_connect_path_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  uint failed_selection_order_len = 0;
  uint failed_connect_len = 0;
  bool has_select_history_mixed = false;
  bool has_select_history_face = false;
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;
    const bool is_pair = (em->bm->totvertsel == 2);
    ListBaseT<BMEditSelection> selected_orig = {nullptr, nullptr};

    if (bm->totvertsel == 0) {
      continue;
    }

    /* when there is only 2 vertices, we can ignore selection order */
    if (is_pair) {
      if (!edbm_connect_vert_pair(em, id_cast<Mesh *>(obedit->data), op)) {
        failed_connect_len++;
      }
      continue;
    }

    /* Skip mixed selections since path handling only supports uniform types, see #147150. */
    const char htype_selected = BM_select_history_htype_all(bm);
    if (count_bits_i(htype_selected) > 1) {
      has_select_history_mixed = true;
      failed_selection_order_len++;
      continue;
    }
    /* Faces are not supported, this check is only done to show a more useful error. */
    if (htype_selected & BM_FACE) {
      has_select_history_face = true;
      failed_selection_order_len++;
      continue;
    }

    if (bm->selected.first) {
      BMEditSelection *ese = static_cast<BMEditSelection *>(bm->selected.first);
      if (ese->htype == BM_EDGE) {
        if (bm_vert_connect_select_history_edge_to_vert_path(bm, &selected_orig)) {
          std::swap(bm->selected, selected_orig);
        }
      }
    }

    BM_custom_loop_normals_to_vector_layer(bm);

    if (bm_vert_connect_select_history(bm)) {
      EDBM_selectmode_flush(em);

      BM_custom_loop_normals_from_vector_layer(bm, false);

      EDBMUpdate_Params params{};
      params.calc_looptris = true;
      params.calc_normals = false;
      params.is_destructive = true;
      EDBM_update(id_cast<Mesh *>(obedit->data), &params);
    }
    else {
      failed_selection_order_len++;
    }

    if (!selected_orig.is_empty()) {
      BM_select_history_clear(bm);
      bm->selected = selected_orig;
    }
  }

  if (failed_selection_order_len == objects.size()) {
    if (has_select_history_mixed) {
      BKE_report(op->reports, RPT_ERROR, "Could not connect mixed selection types");
    }
    else if (has_select_history_face) {
      BKE_report(op->reports, RPT_ERROR, "Could not connect a face selection");
    }
    else {
      BKE_report(op->reports, RPT_ERROR, "Invalid selection order");
    }
    return OPERATOR_CANCELLED;
  }
  if (failed_connect_len == objects.size()) {
    BKE_report(op->reports, RPT_ERROR, "Could not connect vertices");
    return OPERATOR_CANCELLED;
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_vert_connect_path(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Vertex Connect Path";
  ot->idname = "MESH_OT_vert_connect_path";
  ot->description = "Connect vertices by their selection order, creating edges, splitting faces";

  /* API callbacks. */
  ot->exec = edbm_vert_connect_path_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Connect Concave Operator
 * \{ */

static wmOperatorStatus edbm_vert_connect_concave_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    if (!EDBM_op_call_and_selectf(
            em, op, "faces.out", true, "connect_verts_concave faces=%hf", BM_ELEM_SELECT))
    {
      continue;
    }
    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_vert_connect_concave(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Split Concave Faces";
  ot->idname = "MESH_OT_vert_connect_concave";
  ot->description = "Split concave faces by connecting vertices to make them convex";

  /* API callbacks. */
  ot->exec = edbm_vert_connect_concave_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Split Non-Planar Faces Operator
 * \{ */

static wmOperatorStatus edbm_vert_connect_nonplaner_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const float angle_limit = RNA_float_get(op->ptr, "angle_limit");
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    if (!EDBM_op_call_and_selectf(em,
                                  op,
                                  "faces.out",
                                  true,
                                  "connect_verts_nonplanar faces=%hf angle_limit=%f",
                                  BM_ELEM_SELECT,
                                  angle_limit))
    {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_vert_connect_nonplanar(wmOperatorType *ot)
{
  PropertyRNA *prop;

  /* identifiers */
  ot->name = "Split Non-Planar Faces";
  ot->idname = "MESH_OT_vert_connect_nonplanar";
  ot->description = "Split non-planar faces that exceed the angle threshold";

  /* API callbacks. */
  ot->exec = edbm_vert_connect_nonplaner_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* props */
  prop = RNA_def_float_rotation(ot->srna,
                                "angle_limit",
                                0,
                                nullptr,
                                0.0f,
                                DEG2RADF(180.0f),
                                "Max Angle",
                                "Angle limit",
                                0.0f,
                                DEG2RADF(180.0f));
  RNA_def_property_float_default(prop, DEG2RADF(5.0f));
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Make Planar Faces Operator
 * \{ */

static wmOperatorStatus edbm_face_make_planar_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  const int repeat = RNA_int_get(op->ptr, "repeat");
  const float fac = RNA_float_get(op->ptr, "factor");

  int totobjects = 0;

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    if (ed::object::shape_key_report_if_locked(obedit, op->reports)) {
      continue;
    }

    totobjects++;

    if (!EDBM_op_callf(
            em, op, "planar_faces faces=%hf iterations=%i factor=%f", BM_ELEM_SELECT, repeat, fac))
    {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = true;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return totobjects ? OPERATOR_FINISHED : OPERATOR_CANCELLED;
}

void MESH_OT_face_make_planar(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Make Planar Faces";
  ot->idname = "MESH_OT_face_make_planar";
  ot->description = "Flatten selected faces";

  /* API callbacks. */
  ot->exec = edbm_face_make_planar_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* props */
  RNA_def_float(ot->srna, "factor", 1.0f, -10.0f, 10.0f, "Factor", "", 0.0f, 1.0f);
  RNA_def_int(ot->srna, "repeat", 1, 1, 10000, "Iterations", "", 1, 200);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Split Edge Operator
 * \{ */

static bool edbm_edge_split_selected_edges(wmOperator *op, Object *obedit, BMEditMesh *em)
{
  BMesh *bm = em->bm;
  if (bm->totedgesel == 0) {
    return false;
  }

  BM_custom_loop_normals_to_vector_layer(em->bm);

  if (!EDBM_op_call_and_selectf(
          em, op, "edges.out", false, "split_edges edges=%he", BM_ELEM_SELECT))
  {
    return false;
  }

  BM_custom_loop_normals_from_vector_layer(em->bm, false);

  EDBM_select_flush_from_verts(em, true);
  EDBMUpdate_Params params{};
  params.calc_looptris = true;
  params.calc_normals = false;
  params.is_destructive = true;
  EDBM_update(id_cast<Mesh *>(obedit->data), &params);

  return true;
}

static bool edbm_edge_split_selected_verts(wmOperator *op, Object *obedit, BMEditMesh *em)
{
  BMesh *bm = em->bm;

  /* Note that tracking vertices through the 'split_edges' operator is complicated.
   * Instead, tag loops for selection. */
  if (bm->totvertsel == 0) {
    return false;
  }

  BM_custom_loop_normals_to_vector_layer(em->bm);

  /* Flush from vertices to edges. */
  BMIter iter;
  BMEdge *eed;
  BM_ITER_MESH (eed, &iter, bm, BM_EDGES_OF_MESH) {
    BM_elem_flag_disable(eed, BM_ELEM_TAG);
    if (eed->l != nullptr) {
      if (!BM_elem_flag_test(eed, BM_ELEM_HIDDEN) && (BM_elem_flag_test(eed->v1, BM_ELEM_SELECT) ||
                                                      BM_elem_flag_test(eed->v2, BM_ELEM_SELECT)))
      {
        BM_elem_flag_enable(eed, BM_ELEM_TAG);
      }
      /* Store selection in loop tags. */
      BMLoop *l_iter = eed->l;
      do {
        BM_elem_flag_set(l_iter, BM_ELEM_TAG, BM_elem_flag_test(l_iter->v, BM_ELEM_SELECT));
      } while ((l_iter = l_iter->radial_next) != eed->l);
    }
  }

  if (!EDBM_op_callf(em,
                     op,
                     "split_edges edges=%he verts=%hv use_verts=%b",
                     BM_ELEM_TAG,
                     BM_ELEM_SELECT,
                     true))
  {
    return false;
  }

  BM_ITER_MESH (eed, &iter, em->bm, BM_EDGES_OF_MESH) {
    if (eed->l != nullptr) {
      BMLoop *l_iter = eed->l;
      do {
        if (BM_elem_flag_test(l_iter, BM_ELEM_TAG)) {
          BM_vert_select_set(em->bm, l_iter->v, true);
        }
      } while ((l_iter = l_iter->radial_next) != eed->l);
    }
    else {
      /* Split out wire. */
      for (int i = 0; i < 2; i++) {
        BMVert *v = *(&eed->v1 + i);
        if (BM_elem_flag_test(v, BM_ELEM_SELECT)) {
          if (eed != BM_DISK_EDGE_NEXT(eed, v)) {
            BM_vert_separate(bm, v, &eed, 1, true, nullptr, nullptr);
          }
        }
      }
    }
  }

  BM_custom_loop_normals_from_vector_layer(em->bm, false);

  EDBM_select_flush_from_verts(em, true);
  EDBMUpdate_Params params{};
  params.calc_looptris = true;
  params.calc_normals = false;
  params.is_destructive = true;
  EDBM_update(id_cast<Mesh *>(obedit->data), &params);

  return true;
}

static wmOperatorStatus edbm_edge_split_exec(bContext *C, wmOperator *op)
{
  const int type = RNA_enum_get(op->ptr, "type");

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    switch (type) {
      case BM_VERT:
        if (!edbm_edge_split_selected_verts(op, obedit, em)) {
          continue;
        }
        break;
      case BM_EDGE:
        if (!edbm_edge_split_selected_edges(op, obedit, em)) {
          continue;
        }
        break;
      default:
        BLI_assert(0);
    }
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_edge_split(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Edge Split";
  ot->idname = "MESH_OT_edge_split";
  ot->description = "Split selected edges so that each neighbor face gets its own copy";

  /* API callbacks. */
  ot->exec = edbm_edge_split_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* properties */
  static const EnumPropertyItem split_type_items[] = {
      {BM_EDGE, "EDGE", 0, "Faces by Edges", "Split faces along selected edges"},
      {BM_VERT,
       "VERT",
       0,
       "Faces & Edges by Vertices",
       "Split faces and edges connected to selected vertices"},
      {0, nullptr, 0, nullptr, nullptr},
  };

  ot->prop = RNA_def_enum(
      ot->srna, "type", split_type_items, BM_EDGE, "Type", "Method to use for splitting");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Duplicate Operator
 * \{ */

static wmOperatorStatus edbm_duplicate_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  bool changed = false;

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    if (em->bm->totvertsel == 0) {
      continue;
    }

    BMOperator bmop;
    BMesh *bm = em->bm;
    changed = true;

    EDBM_op_init(em,
                 &bmop,
                 op,
                 "duplicate geom=%hvef use_select_history=%b use_edge_flip_from_face=%b",
                 BM_ELEM_SELECT,
                 true,
                 true);

    BMO_op_exec(bm, &bmop);

    /* de-select all would clear otherwise */
    BM_SELECT_HISTORY_BACKUP(bm);

    EDBM_flag_disable_all(em, BM_ELEM_SELECT);

    BMO_slot_buffer_hflag_enable(
        bm, bmop.slots_out, "geom.out", BM_ALL_NOLOOP, BM_ELEM_SELECT, true);

    /* Rebuild edit-selection. */
    BM_SELECT_HISTORY_RESTORE(bm);

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }
    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return (changed) ? OPERATOR_FINISHED : OPERATOR_CANCELLED;
}

static wmOperatorStatus edbm_duplicate_invoke(bContext *C,
                                              wmOperator *op,
                                              const wmEvent * /*event*/)
{
  WM_cursor_wait(true);
  const wmOperatorStatus retval = edbm_duplicate_exec(C, op);
  WM_cursor_wait(false);

  return retval;
}

void MESH_OT_duplicate(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Duplicate";
  ot->description = "Duplicate selected vertices, edges or faces";
  ot->idname = "MESH_OT_duplicate";

  /* API callbacks. */
  ot->invoke = edbm_duplicate_invoke;
  ot->exec = edbm_duplicate_exec;

  ot->poll = ED_operator_editmesh;

  /* to give to transform */
  PropertyRNA *prop = RNA_def_int(
      ot->srna, "mode", ed::transform::TFM_TRANSLATION, 0, INT_MAX, "Mode", "", 0, INT_MAX);
  RNA_def_property_flag(prop, PROP_HIDDEN);
}

static BMLoopNorEditDataArray *flip_custom_normals_init_data(BMesh *bm)
{
  BMLoopNorEditDataArray *lnors_ed_arr = nullptr;
  if (CustomData_has_layer_named(&bm->ldata, CD_PROP_INT16_2D, "custom_normal")) {
    /* The mesh has custom normal data, update these too.
     * Otherwise they will be left in a mangled state.
     */
    BM_lnorspace_update(bm);
    lnors_ed_arr = BM_loop_normal_editdata_array_init_with_htype(
        bm,
        true,
        /* Force #BM_FACE because the loop below operates on all selected faces. */
        BM_FACE);
  }

  return lnors_ed_arr;
}

static bool flip_custom_normals(BMesh *bm, BMLoopNorEditDataArray *lnors_ed_arr)
{
  if (!lnors_ed_arr) {
    return false;
  }

  if (lnors_ed_arr->totloop == 0) {
    /* No loops normals to flip, exit early! */
    return false;
  }

  bm->spacearr_dirty |= BM_SPACEARR_DIRTY_ALL;
  BM_lnorspace_update(bm);

  /* We need to recreate the custom normal array because the clnors_data will
   * be mangled because we swapped the loops around when we flipped the faces. */
  BMLoopNorEditDataArray *lnors_ed_arr_new_full = BM_loop_normal_editdata_array_init_with_htype(
      bm,
      true,
      /* Force #BM_FACE because the loop below operates on all selected faces. */
      BM_FACE);

  {
    /* We need to recalculate all loop normals in the affected area. Even the ones that are not
     * going to be flipped because the clnors data is mangled. */

    BMLoopNorEditData *lnor_ed_new_full = lnors_ed_arr_new_full->lnor_editdata;
    for (int i = 0; i < lnors_ed_arr_new_full->totloop; i++, lnor_ed_new_full++) {

      BMLoopNorEditData *lnor_ed =
          lnors_ed_arr->lidx_to_lnor_editdata[lnor_ed_new_full->loop_index];

      BLI_assert(lnor_ed != nullptr);

      BKE_lnor_space_custom_normal_to_data(
          bm->lnor_spacearr->lspacearr[lnor_ed_new_full->loop_index],
          lnor_ed->nloc,
          lnor_ed_new_full->clnors_data);
    }
  }

  BMFace *f;
  BMLoop *l, *l_start;
  BMIter iter_f;
  BM_ITER_MESH (f, &iter_f, bm, BM_FACES_OF_MESH) {
    /* Flip all the custom loop normals on the selected faces. */
    if (!BM_elem_flag_test(f, BM_ELEM_SELECT)) {
      continue;
    }

    /* Because the winding has changed, we need to go the reverse way around the face to get the
     * correct placement of the normals. However we need to derive the old loop index to get the
     * correct data. Note that the first loop index is the same though. So the loop starts and ends
     * in the same place as before the flip.
     */

    l_start = l = BM_FACE_FIRST_LOOP(f);
    int old_index = BM_elem_index_get(l);
    do {
      int loop_index = BM_elem_index_get(l);

      BMLoopNorEditData *lnor_ed = lnors_ed_arr->lidx_to_lnor_editdata[old_index];
      BMLoopNorEditData *lnor_ed_new = lnors_ed_arr_new_full->lidx_to_lnor_editdata[loop_index];
      BLI_assert(lnor_ed != nullptr && lnor_ed_new != nullptr);

      negate_v3(lnor_ed->nloc);

      BKE_lnor_space_custom_normal_to_data(
          bm->lnor_spacearr->lspacearr[loop_index], lnor_ed->nloc, lnor_ed_new->clnors_data);

      old_index++;
      l = l->prev;
    } while (l != l_start);
  }
  BM_loop_normal_editdata_array_free(lnors_ed_arr_new_full);
  return true;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Flip Normals Operator
 * \{ */

static void edbm_flip_normals_custom_loop_normals(Object *obedit, BMEditMesh *em)
{
  if (!CustomData_has_layer_named(&em->bm->ldata, CD_PROP_INT16_2D, "custom_normal")) {
    return;
  }

  /* The mesh has custom normal data, flip them. */
  BMesh *bm = em->bm;

  BM_lnorspace_update(bm);
  BMLoopNorEditDataArray *lnors_ed_arr = BM_loop_normal_editdata_array_init(bm, false);
  BMLoopNorEditData *lnor_ed = lnors_ed_arr->lnor_editdata;

  for (int i = 0; i < lnors_ed_arr->totloop; i++, lnor_ed++) {
    negate_v3(lnor_ed->nloc);

    BKE_lnor_space_custom_normal_to_data(
        bm->lnor_spacearr->lspacearr[lnor_ed->loop_index], lnor_ed->nloc, lnor_ed->clnors_data);
  }
  BM_loop_normal_editdata_array_free(lnors_ed_arr);
  EDBMUpdate_Params params{};
  params.calc_looptris = true;
  params.calc_normals = false;
  params.is_destructive = false;
  EDBM_update(id_cast<Mesh *>(obedit->data), &params);
}

static void edbm_flip_quad_tessellation(wmOperator *op, Object *obedit, BMEditMesh *em)
{
  if (EDBM_op_callf(em, op, "flip_quad_tessellation faces=%hf", BM_ELEM_SELECT)) {
    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }
}

static void edbm_flip_normals_face_winding(wmOperator *op, Object *obedit, BMEditMesh *em)
{

  bool has_flipped_faces = false;

  /* See if we have any custom normals to flip. */
  BMLoopNorEditDataArray *lnors_ed_arr = flip_custom_normals_init_data(em->bm);

  if (EDBM_op_callf(em, op, "reverse_faces faces=%hf flip_multires=%b", BM_ELEM_SELECT, true)) {
    has_flipped_faces = true;
  }

  if (flip_custom_normals(em->bm, lnors_ed_arr) || has_flipped_faces) {
    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  if (lnors_ed_arr != nullptr) {
    BM_loop_normal_editdata_array_free(lnors_ed_arr);
  }
}

static wmOperatorStatus edbm_flip_quad_tessellation_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    if (em->bm->totfacesel == 0) {
      continue;
    }
    edbm_flip_quad_tessellation(op, obedit, em);
  }

  return OPERATOR_FINISHED;
}

static wmOperatorStatus edbm_flip_normals_exec(bContext *C, wmOperator *op)
{
  const bool only_clnors = RNA_boolean_get(op->ptr, "only_clnors");

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (only_clnors) {
      if ((em->bm->totvertsel == 0) && (em->bm->totedgesel == 0) && (em->bm->totfacesel == 0)) {
        continue;
      }
      edbm_flip_normals_custom_loop_normals(obedit, em);
    }
    else {
      if (em->bm->totfacesel == 0) {
        continue;
      }
      edbm_flip_normals_face_winding(op, obedit, em);
    }
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_flip_normals(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Flip Normals";
  ot->description = "Flip the direction of selected faces' normals (and of their vertices)";
  ot->idname = "MESH_OT_flip_normals";

  /* API callbacks. */
  ot->exec = edbm_flip_normals_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_boolean(ot->srna,
                  "only_clnors",
                  false,
                  "Custom Normals Only",
                  "Only flip the custom loop normals of the selected elements");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Rotate Edge Operator
 * \{ */

/**
 * Rotate the edges between selected faces, otherwise rotate the selected edges.
 */
static wmOperatorStatus edbm_edge_rotate_selected_exec(bContext *C, wmOperator *op)
{
  BMEdge *eed;
  BMIter iter;
  const bool use_ccw = RNA_boolean_get(op->ptr, "use_ccw");

  int tot_failed_all = 0;
  bool no_selected_edges = true, invalid_selected_edges = true;

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    int tot = 0;

    if (em->bm->totedgesel == 0) {
      continue;
    }
    no_selected_edges = false;

    /* first see if we have two adjacent faces */
    BM_ITER_MESH (eed, &iter, em->bm, BM_EDGES_OF_MESH) {
      BM_elem_flag_disable(eed, BM_ELEM_TAG);
      if (BM_elem_flag_test(eed, BM_ELEM_SELECT)) {
        BMFace *fa, *fb;
        if (BM_edge_face_pair(eed, &fa, &fb)) {
          /* if both faces are selected we rotate between them,
           * otherwise - rotate between 2 unselected - but not mixed */
          if (BM_elem_flag_test(fa, BM_ELEM_SELECT) == BM_elem_flag_test(fb, BM_ELEM_SELECT)) {
            BM_elem_flag_enable(eed, BM_ELEM_TAG);
            tot++;
          }
        }
      }
    }

    /* OK, we don't have two adjacent faces, but we do have two selected ones.
     * that's an error condition. */
    if (tot == 0) {
      continue;
    }
    invalid_selected_edges = false;

    BMOperator bmop;
    EDBM_op_init(em, &bmop, op, "rotate_edges edges=%he use_ccw=%b", BM_ELEM_TAG, use_ccw);

    /* avoids leaving old verts selected which can be a problem running multiple times,
     * since this means the edges become selected around the face
     * which then attempt to rotate */
    BMO_slot_buffer_hflag_disable(em->bm, bmop.slots_in, "edges", BM_EDGE, BM_ELEM_SELECT, true);

    BMO_op_exec(em->bm, &bmop);
    /* edges may rotate into hidden vertices, if this does _not_ run we get an illogical state */
    BMO_slot_buffer_hflag_disable(
        em->bm, bmop.slots_out, "edges.out", BM_EDGE, BM_ELEM_HIDDEN, true);
    BMO_slot_buffer_hflag_enable(
        em->bm, bmop.slots_out, "edges.out", BM_EDGE, BM_ELEM_SELECT, true);

    const int tot_rotate = BMO_slot_buffer_len(bmop.slots_out, "edges.out");
    const int tot_failed = tot - tot_rotate;

    tot_failed_all += tot_failed;

    if (tot_failed != 0) {
      /* If some edges fail to rotate, we need to re-select them,
       * otherwise we can end up with invalid selection
       * (unselected edge between 2 selected faces). */
      BM_mesh_elem_hflag_enable_test(em->bm, BM_EDGE, BM_ELEM_SELECT, true, false, BM_ELEM_TAG);
    }

    EDBM_selectmode_flush(em);

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  if (no_selected_edges) {
    BKE_report(
        op->reports, RPT_ERROR, "Select edges or face pairs for edge loops to rotate about");
    return OPERATOR_CANCELLED;
  }

  /* Ok, we don't have two adjacent faces, but we do have two selected ones.
   * that's an error condition. */
  if (invalid_selected_edges) {
    BKE_report(op->reports, RPT_ERROR, "Could not find any selected edges that can be rotated");
    return OPERATOR_CANCELLED;
  }

  if (tot_failed_all != 0) {
    BKE_reportf(op->reports, RPT_WARNING, "Unable to rotate %d edge(s)", tot_failed_all);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_edge_rotate(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Rotate Selected Edge";
  ot->description = "Rotate selected edge or adjoining faces";
  ot->idname = "MESH_OT_edge_rotate";

  /* API callbacks. */
  ot->exec = edbm_edge_rotate_selected_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* props */
  RNA_def_boolean(ot->srna, "use_ccw", false, "Counter Clockwise", "");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Hide Operator
 * \{ */

static wmOperatorStatus edbm_hide_exec(bContext *C, wmOperator *op)
{
  const bool unselected = RNA_boolean_get(op->ptr, "unselected");
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  bool changed = false;

  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;

    if (unselected) {
      if (em->selectmode & SCE_SELECT_VERTEX) {
        if (bm->totvertsel == bm->totvert) {
          continue;
        }
      }
      else if (em->selectmode & SCE_SELECT_EDGE) {
        if (bm->totedgesel == bm->totedge) {
          continue;
        }
      }
      else if (em->selectmode & SCE_SELECT_FACE) {
        if (bm->totfacesel == bm->totface) {
          continue;
        }
      }
    }
    else {
      if (bm->totvertsel == 0) {
        continue;
      }
    }

    /* Disable as this causes the following problem:
     * Selecting an area of interest (on one side of the mesh), "Invert" then "Hide"
     * will hide the area of interest too. */
#if 0
    /* Only if symmetry is enabled. */
    EDBM_select_mirrored_extend_all(obedit, em);
#endif

    if (EDBM_mesh_hide(em, unselected)) {
      EDBMUpdate_Params params{};
      params.calc_looptris = true;
      params.calc_normals = false;
      params.is_destructive = false;
      EDBM_update(id_cast<Mesh *>(obedit->data), &params);
      changed = true;
    }
  }

  if (!changed) {
    return OPERATOR_CANCELLED;
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_hide(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Hide Selected";
  ot->idname = "MESH_OT_hide";
  ot->description = "Hide (un)selected vertices, edges or faces";

  /* API callbacks. */
  ot->exec = edbm_hide_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* props */
  RNA_def_boolean(
      ot->srna, "unselected", false, "Unselected", "Hide unselected rather than selected");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Reveal Operator
 * \{ */

static wmOperatorStatus edbm_reveal_exec(bContext *C, wmOperator *op)
{
  const bool select = RNA_boolean_get(op->ptr, "select");
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);

  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (EDBM_mesh_reveal(em, select)) {
      EDBMUpdate_Params params{};
      params.calc_looptris = true;
      params.calc_normals = false;
      params.is_destructive = false;
      EDBM_update(id_cast<Mesh *>(obedit->data), &params);
    }
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_reveal(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Reveal Hidden";
  ot->idname = "MESH_OT_reveal";
  ot->description = "Reveal all hidden vertices, edges and faces";

  /* API callbacks. */
  ot->exec = edbm_reveal_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_boolean(ot->srna, "select", true, "Select", "");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Recalculate Normals Operator
 * \{ */

static wmOperatorStatus edbm_normals_make_consistent_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const bool inside = RNA_boolean_get(op->ptr, "inside");

  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    BMLoopNorEditDataArray *lnors_ed_arr = nullptr;

    if (inside) {
      /* Save custom normal data for later so we can flip them correctly. */
      lnors_ed_arr = flip_custom_normals_init_data(em->bm);
    }

    if (!EDBM_op_callf(em, op, "recalc_face_normals faces=%hf", BM_ELEM_SELECT)) {
      continue;
    }

    if (inside) {
      EDBM_op_callf(em, op, "reverse_faces faces=%hf flip_multires=%b", BM_ELEM_SELECT, true);
      flip_custom_normals(em->bm, lnors_ed_arr);
      if (lnors_ed_arr != nullptr) {
        BM_loop_normal_editdata_array_free(lnors_ed_arr);
      }
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_normals_make_consistent(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Recalculate Normals";
  ot->description = "Make face and vertex normals point either outside or inside the mesh";
  ot->idname = "MESH_OT_normals_make_consistent";

  /* API callbacks. */
  ot->exec = edbm_normals_make_consistent_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_boolean(ot->srna, "inside", false, "Inside", "");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Smooth Vertices Operator
 * \{ */

static wmOperatorStatus edbm_do_smooth_vertex_exec(bContext *C, wmOperator *op)
{
  const float fac = RNA_float_get(op->ptr, "factor");

  const bool xaxis = RNA_boolean_get(op->ptr, "xaxis");
  const bool yaxis = RNA_boolean_get(op->ptr, "yaxis");
  const bool zaxis = RNA_boolean_get(op->ptr, "zaxis");
  int repeat = RNA_int_get(op->ptr, "repeat");

  if (!repeat) {
    repeat = 1;
  }

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  int tot_selected = 0, tot_locked = 0;
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    Mesh *mesh = id_cast<Mesh *>(obedit->data);
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    bool mirrx = false, mirry = false, mirrz = false;
    float clip_dist = 0.0f;
    const bool use_topology = (mesh->editflag & ME_EDIT_MIRROR_TOPO) != 0;

    if (em->bm->totvertsel == 0) {
      continue;
    }

    if (ed::object::shape_key_report_if_locked(obedit, op->reports)) {
      tot_locked++;
      continue;
    }

    tot_selected++;

    /* mirror before smooth */
    if ((id_cast<Mesh *>(obedit->data))->symmetry & ME_SYMMETRY_X) {
      EDBM_verts_mirror_cache_begin(em, 0, false, true, false, use_topology);
    }

    /* if there is a mirror modifier with clipping, flag the verts that
     * are within tolerance of the plane(s) of reflection
     */
    for (ModifierData &md : obedit->modifiers) {
      if (md.type == eModifierType_Mirror && (md.mode & eModifierMode_Realtime)) {
        MirrorModifierData *mmd = reinterpret_cast<MirrorModifierData *>(&md);

        if (mmd->flag & MOD_MIR_CLIPPING) {
          if (mmd->flag & MOD_MIR_AXIS_X) {
            mirrx = true;
          }
          if (mmd->flag & MOD_MIR_AXIS_Y) {
            mirry = true;
          }
          if (mmd->flag & MOD_MIR_AXIS_Z) {
            mirrz = true;
          }

          clip_dist = mmd->tolerance;
        }
      }
    }

    for (int i = 0; i < repeat; i++) {
      if (!EDBM_op_callf(
              em,
              op,
              "smooth_vert verts=%hv factor=%f mirror_clip_x=%b mirror_clip_y=%b mirror_clip_z=%b "
              "clip_dist=%f use_axis_x=%b use_axis_y=%b use_axis_z=%b",
              BM_ELEM_SELECT,
              fac,
              mirrx,
              mirry,
              mirrz,
              clip_dist,
              xaxis,
              yaxis,
              zaxis))
      {
        continue;
      }
    }

    /* NOTE: redundant calculation could be avoided if the EDBM API could skip calculation. */
    bool calc_normals = false;

    /* apply mirror */
    if ((id_cast<Mesh *>(obedit->data))->symmetry & ME_SYMMETRY_X) {
      EDBM_verts_mirror_apply(em, BM_ELEM_SELECT, 0);
      EDBM_verts_mirror_cache_end(em);
      calc_normals = true;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = calc_normals;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  if (tot_selected == 0 && !tot_locked) {
    BKE_report(op->reports, RPT_WARNING, "No selected vertex");
  }

  return tot_selected ? OPERATOR_FINISHED : OPERATOR_CANCELLED;
}

void MESH_OT_vertices_smooth(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Smooth Vertices";
  ot->description = "Flatten angles of selected vertices";
  ot->idname = "MESH_OT_vertices_smooth";

  /* API callbacks. */
  ot->exec = edbm_do_smooth_vertex_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  ot->prop = RNA_def_float_factor(
      ot->srna, "factor", 0.0f, -10.0f, 10.0f, "Smoothing", "Smoothing factor", 0.0f, 1.0f);
  RNA_def_int(
      ot->srna, "repeat", 1, 1, 1000, "Repeat", "Number of times to smooth the mesh", 1, 100);

  WM_operatortype_props_advanced_begin(ot);

  RNA_def_boolean(ot->srna, "xaxis", true, "X-Axis", "Smooth along the X axis");
  RNA_def_boolean(ot->srna, "yaxis", true, "Y-Axis", "Smooth along the Y axis");
  RNA_def_boolean(ot->srna, "zaxis", true, "Z-Axis", "Smooth along the Z axis");

  /* Set generic modal callbacks. */
  WM_operator_type_modal_from_exec_for_object_edit_coords(ot);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Laplacian Smooth Vertices Operator
 * \{ */

static wmOperatorStatus edbm_do_smooth_laplacian_vertex_exec(bContext *C, wmOperator *op)
{
  int tot_selected = 0, tot_locked = 0;
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);

  const float lambda_factor = RNA_float_get(op->ptr, "lambda_factor");
  const float lambda_border = RNA_float_get(op->ptr, "lambda_border");
  const bool usex = RNA_boolean_get(op->ptr, "use_x");
  const bool usey = RNA_boolean_get(op->ptr, "use_y");
  const bool usez = RNA_boolean_get(op->ptr, "use_z");
  const bool preserve_volume = RNA_boolean_get(op->ptr, "preserve_volume");
  int repeat = RNA_int_get(op->ptr, "repeat");

  if (!repeat) {
    repeat = 1;
  }

  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    Mesh *mesh = id_cast<Mesh *>(obedit->data);
    bool use_topology = (mesh->editflag & ME_EDIT_MIRROR_TOPO) != 0;

    if (em->bm->totvertsel == 0) {
      continue;
    }

    if (ed::object::shape_key_report_if_locked(obedit, op->reports)) {
      tot_locked++;
      continue;
    }

    tot_selected++;

    /* Mirror before smooth. */
    if ((id_cast<Mesh *>(obedit->data))->symmetry & ME_SYMMETRY_X) {
      EDBM_verts_mirror_cache_begin(em, 0, false, true, false, use_topology);
    }

    bool failed_repeat_loop = false;
    for (int i = 0; i < repeat; i++) {
      if (!EDBM_op_callf(em,
                         op,
                         "smooth_laplacian_vert verts=%hv lambda_factor=%f lambda_border=%f "
                         "use_x=%b use_y=%b use_z=%b preserve_volume=%b",
                         BM_ELEM_SELECT,
                         lambda_factor,
                         lambda_border,
                         usex,
                         usey,
                         usez,
                         preserve_volume))
      {
        failed_repeat_loop = true;
        break;
      }
    }
    if (failed_repeat_loop) {
      continue;
    }

    /* NOTE: redundant calculation could be avoided if the EDBM API could skip calculation. */
    bool calc_normals = false;

    /* Apply mirror. */
    if ((id_cast<Mesh *>(obedit->data))->symmetry & ME_SYMMETRY_X) {
      EDBM_verts_mirror_apply(em, BM_ELEM_SELECT, 0);
      EDBM_verts_mirror_cache_end(em);
      calc_normals = true;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = calc_normals;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  if (tot_selected == 0 && !tot_locked) {
    BKE_report(op->reports, RPT_WARNING, "No selected vertex");
  }

  return tot_selected ? OPERATOR_FINISHED : OPERATOR_CANCELLED;
}

void MESH_OT_vertices_smooth_laplacian(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Laplacian Smooth Vertices";
  ot->description = "Laplacian smooth of selected vertices";
  ot->idname = "MESH_OT_vertices_smooth_laplacian";

  /* API callbacks. */
  ot->exec = edbm_do_smooth_laplacian_vertex_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_int(
      ot->srna, "repeat", 1, 1, 1000, "Number of iterations to smooth the mesh", "", 1, 200);
  RNA_def_float(
      ot->srna, "lambda_factor", 1.0f, 1e-7f, 1000.0f, "Lambda factor", "", 1e-7f, 1000.0f);
  RNA_def_float(ot->srna,
                "lambda_border",
                5e-5f,
                1e-7f,
                1000.0f,
                "Lambda factor in border",
                "",
                1e-7f,
                1000.0f);

  WM_operatortype_props_advanced_begin(ot);

  RNA_def_boolean(ot->srna, "use_x", true, "Smooth X Axis", "Smooth object along X axis");
  RNA_def_boolean(ot->srna, "use_y", true, "Smooth Y Axis", "Smooth object along Y axis");
  RNA_def_boolean(ot->srna, "use_z", true, "Smooth Z Axis", "Smooth object along Z axis");
  RNA_def_boolean(ot->srna,
                  "preserve_volume",
                  true,
                  "Preserve Volume",
                  "Apply volume preservation after smooth");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Set Faces Smooth Shading Operator
 * \{ */

static void mesh_set_smooth_faces(BMEditMesh *em, short smooth)
{
  BMIter iter;
  BMFace *efa;

  if (em == nullptr) {
    return;
  }

  BM_ITER_MESH (efa, &iter, em->bm, BM_FACES_OF_MESH) {
    if (BM_elem_flag_test(efa, BM_ELEM_SELECT)) {
      BM_elem_flag_set(efa, BM_ELEM_SMOOTH, smooth);
    }
  }
}

static wmOperatorStatus edbm_faces_shade_smooth_exec(bContext *C, wmOperator * /*op*/)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    mesh_set_smooth_faces(em, 1);
    EDBMUpdate_Params params{};
    params.calc_looptris = false;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_faces_shade_smooth(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Shade Smooth";
  ot->description = "Display faces smooth (using vertex normals)";
  ot->idname = "MESH_OT_faces_shade_smooth";

  /* API callbacks. */
  ot->exec = edbm_faces_shade_smooth_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Set Faces Flat Shading Operator
 * \{ */

static wmOperatorStatus edbm_faces_shade_flat_exec(bContext *C, wmOperator * /*op*/)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    mesh_set_smooth_faces(em, 0);
    EDBMUpdate_Params params{};
    params.calc_looptris = false;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_faces_shade_flat(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Shade Flat";
  ot->description = "Display faces flat";
  ot->idname = "MESH_OT_faces_shade_flat";

  /* API callbacks. */
  ot->exec = edbm_faces_shade_flat_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name UV/Color Rotate/Reverse Operator
 * \{ */

static wmOperatorStatus edbm_rotate_uvs_exec(bContext *C, wmOperator *op)
{
  /* get the direction from RNA */
  const bool use_ccw = RNA_boolean_get(op->ptr, "use_ccw");

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    BMOperator bmop;

    EDBM_op_init(em, &bmop, op, "rotate_uvs faces=%hf use_ccw=%b", BM_ELEM_SELECT, use_ccw);

    BMO_op_exec(em->bm, &bmop);

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = false;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

static wmOperatorStatus edbm_reverse_uvs_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    BMOperator bmop;

    EDBM_op_init(em, &bmop, op, "reverse_uvs faces=%hf", BM_ELEM_SELECT);

    BMO_op_exec(em->bm, &bmop);

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }
    EDBMUpdate_Params params{};
    params.calc_looptris = false;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

static wmOperatorStatus edbm_rotate_colors_exec(bContext *C, wmOperator *op)
{
  /* get the direction from RNA */
  const bool use_ccw = RNA_boolean_get(op->ptr, "use_ccw");

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (uint ob_index = 0; ob_index < objects.size(); ob_index++) {
    Object *ob = objects[ob_index];
    BMEditMesh *em = BKE_editmesh_from_object(ob);
    if (em->bm->totfacesel == 0) {
      continue;
    }

    BMOperator bmop;

    Mesh *mesh = BKE_object_get_original_mesh(ob);
    AttributeOwner owner = AttributeOwner::from_id(&mesh->id);

    int color_index = BKE_attribute_to_index(
        owner, mesh->active_color_attribute, ATTR_DOMAIN_MASK_CORNER, CD_MASK_COLOR_ALL);
    if (color_index == -1) {
      continue;
    }
    EDBM_op_init(em,
                 &bmop,
                 op,
                 "rotate_colors faces=%hf use_ccw=%b color_index=%i",
                 BM_ELEM_SELECT,
                 use_ccw,
                 color_index);

    BMO_op_exec(em->bm, &bmop);

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }

    /* dependencies graph and notification stuff */
    EDBMUpdate_Params params{};
    params.calc_looptris = false;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(ob->data), &params);
  }

  return OPERATOR_FINISHED;
}

static wmOperatorStatus edbm_reverse_colors_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    Mesh *mesh = BKE_object_get_original_mesh(obedit);
    AttributeOwner owner = AttributeOwner::from_id(&mesh->id);

    BMOperator bmop;

    int color_index = BKE_attribute_to_index(
        owner, mesh->active_color_attribute, ATTR_DOMAIN_MASK_CORNER, CD_MASK_COLOR_ALL);
    if (color_index == -1) {
      continue;
    }
    EDBM_op_init(
        em, &bmop, op, "reverse_colors faces=%hf color_index=%i", BM_ELEM_SELECT, color_index);

    BMO_op_exec(em->bm, &bmop);

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = false;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_uvs_rotate(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Rotate UVs";
  ot->idname = "MESH_OT_uvs_rotate";
  ot->description = "Rotate UV coordinates inside faces";

  /* API callbacks. */
  ot->exec = edbm_rotate_uvs_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* props */
  RNA_def_boolean(ot->srna, "use_ccw", false, "Counter Clockwise", "");
}

void MESH_OT_uvs_reverse(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Reverse UVs";
  ot->idname = "MESH_OT_uvs_reverse";
  ot->description = "Flip direction of UV coordinates inside faces";

  /* API callbacks. */
  ot->exec = edbm_reverse_uvs_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* props */
  // RNA_def_enum(ot->srna, "axis", axis_items, DIRECTION_CW, "Axis", "Axis to mirror UVs around");
}

void MESH_OT_colors_rotate(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Rotate Colors";
  ot->idname = "MESH_OT_colors_rotate";
  ot->description = "Rotate face corner color attribute inside faces";

  /* API callbacks. */
  ot->exec = edbm_rotate_colors_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* props */
  RNA_def_boolean(ot->srna, "use_ccw", false, "Counter Clockwise", "");
}

void MESH_OT_colors_reverse(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Reverse Colors";
  ot->idname = "MESH_OT_colors_reverse";
  ot->description = "Flip direction of face corner color attribute inside faces";

  /* API callbacks. */
  ot->exec = edbm_reverse_colors_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* props */
#if 0
  RNA_def_enum(ot->srna, "axis", axis_items, DIRECTION_CW, "Axis", "Axis to mirror colors around");
#endif
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Merge Vertices Operator
 * \{ */

enum {
  MESH_MERGE_LAST = 1,
  MESH_MERGE_CENTER = 3,
  MESH_MERGE_CURSOR = 4,
  MESH_MERGE_COLLAPSE = 5,
  MESH_MERGE_FIRST = 6,
};

static bool merge_firstlast(BMEditMesh *em,
                            const bool use_first,
                            const bool use_uvmerge,
                            wmOperator *wmop)
{
  BMVert *mergevert;
  BMEditSelection *ese;

  /* operator could be called directly from shortcut or python,
   * so do extra check for data here
   */

  /* While #merge_type_itemf does a sanity check, this operation runs on all edit-mode objects.
   * Some of them may not have the expected selection state. */
  if (use_first == false) {
    if (!em->bm->selected.last ||
        (static_cast<BMEditSelection *>(em->bm->selected.last))->htype != BM_VERT)
    {
      return false;
    }

    ese = static_cast<BMEditSelection *>(em->bm->selected.last);
    mergevert = reinterpret_cast<BMVert *>(ese->ele);
  }
  else {
    if (!em->bm->selected.first ||
        (static_cast<BMEditSelection *>(em->bm->selected.first))->htype != BM_VERT)
    {
      return false;
    }

    ese = static_cast<BMEditSelection *>(em->bm->selected.first);
    mergevert = reinterpret_cast<BMVert *>(ese->ele);
  }

  if (!BM_elem_flag_test(mergevert, BM_ELEM_SELECT)) {
    return false;
  }

  if (use_uvmerge) {
    if (!EDBM_op_callf(
            em, wmop, "pointmerge_facedata verts=%hv vert_target=%e", BM_ELEM_SELECT, mergevert))
    {
      return false;
    }
  }

  if (!EDBM_op_callf(em,
                     wmop,
                     "pointmerge verts=%hv merge_co=%v vert_target=%e",
                     BM_ELEM_SELECT,
                     mergevert->co,
                     mergevert))
  {
    return false;
  }

  return true;
}

static bool merge_target(BMEditMesh *em,
                         Scene *scene,
                         Object *ob,
                         const bool use_cursor,
                         const bool use_uvmerge,
                         wmOperator *wmop)
{
  BMIter iter;
  BMVert *v;
  float co[3], cent[3] = {0.0f, 0.0f, 0.0f};
  const float *vco = nullptr;

  if (use_cursor) {
    vco = scene->cursor.location;
    copy_v3_v3(co, vco);
    invert_m4_m4(ob->runtime->world_to_object.ptr(), ob->object_to_world().ptr());
    mul_m4_v3(ob->world_to_object().ptr(), co);
  }
  else {
    float fac;
    int i = 0;
    BM_ITER_MESH (v, &iter, em->bm, BM_VERTS_OF_MESH) {
      if (!BM_elem_flag_test(v, BM_ELEM_SELECT)) {
        continue;
      }
      add_v3_v3(cent, v->co);
      i++;
    }

    if (!i) {
      return false;
    }

    fac = 1.0f / float(i);
    mul_v3_fl(cent, fac);
    copy_v3_v3(co, cent);
    vco = co;
  }

  if (!vco) {
    return false;
  }

  if (use_uvmerge) {
    if (!EDBM_op_callf(em, wmop, "average_vert_facedata verts=%hv", BM_ELEM_SELECT)) {
      return false;
    }
  }

  if (!EDBM_op_callf(em, wmop, "pointmerge verts=%hv merge_co=%v", BM_ELEM_SELECT, co)) {
    return false;
  }

  return true;
}

static wmOperatorStatus edbm_merge_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  const int type = RNA_enum_get(op->ptr, "type");
  const bool uvs = RNA_boolean_get(op->ptr, "uvs");

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totvertsel == 0) {
      continue;
    }

    BM_custom_loop_normals_to_vector_layer(em->bm);

    bool ok = false;
    switch (type) {
      case MESH_MERGE_CENTER:
        ok = merge_target(em, scene, obedit, false, uvs, op);
        break;
      case MESH_MERGE_CURSOR:
        ok = merge_target(em, scene, obedit, true, uvs, op);
        break;
      case MESH_MERGE_LAST:
        ok = merge_firstlast(em, false, uvs, op);
        break;
      case MESH_MERGE_FIRST:
        ok = merge_firstlast(em, true, uvs, op);
        break;
      case MESH_MERGE_COLLAPSE:
        ok = EDBM_op_callf(em, op, "collapse edges=%he uvs=%b", BM_ELEM_SELECT, uvs);
        break;
      default:
        BLI_assert(0);
        break;
    }

    if (!ok) {
      continue;
    }

    BM_custom_loop_normals_from_vector_layer(em->bm, false);

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);

    /* once collapsed, we can't have edge/face selection */
    if ((em->selectmode & SCE_SELECT_VERTEX) == 0) {
      EDBM_flag_disable_all(em, BM_ELEM_SELECT);
    }
    /* Only active object supported, see comment below. */
    if (ELEM(type, MESH_MERGE_FIRST, MESH_MERGE_LAST)) {
      break;
    }
  }

  return OPERATOR_FINISHED;
}

static const EnumPropertyItem merge_type_items[] = {
    {MESH_MERGE_CENTER, "CENTER", 0, "At Center", ""},
    {MESH_MERGE_CURSOR, "CURSOR", 0, "At Cursor", ""},
    {MESH_MERGE_COLLAPSE, "COLLAPSE", 0, "Collapse", ""},
    {MESH_MERGE_FIRST, "FIRST", 0, "At First", ""},
    {MESH_MERGE_LAST, "LAST", 0, "At Last", ""},
    {0, nullptr, 0, nullptr, nullptr},
};

static const EnumPropertyItem *merge_type_itemf(bContext *C,
                                                PointerRNA * /*ptr*/,
                                                PropertyRNA * /*prop*/,
                                                bool *r_free)
{
  if (!C) { /* needed for docs */
    return merge_type_items;
  }

  Object *obedit = CTX_data_edit_object(C);
  if (obedit && obedit->type == OB_MESH) {
    EnumPropertyItem *item = nullptr;
    int totitem = 0;
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    /* Keep these first so that their automatic shortcuts don't change. */
    RNA_enum_items_add_value(&item, &totitem, merge_type_items, MESH_MERGE_CENTER);
    RNA_enum_items_add_value(&item, &totitem, merge_type_items, MESH_MERGE_CURSOR);
    RNA_enum_items_add_value(&item, &totitem, merge_type_items, MESH_MERGE_COLLAPSE);

    /* Only active object supported:
     * In practice it doesn't make sense to run this operation on non-active meshes
     * since selecting will activate - we could have a separate code-path for these but it's a
     * hassle for now just apply to the active (first) object. */
    if (em->selectmode & SCE_SELECT_VERTEX) {
      if (em->bm->selected.first && em->bm->selected.last &&
          (static_cast<BMEditSelection *>(em->bm->selected.first))->htype == BM_VERT &&
          (static_cast<BMEditSelection *>(em->bm->selected.last))->htype == BM_VERT)
      {
        RNA_enum_items_add_value(&item, &totitem, merge_type_items, MESH_MERGE_FIRST);
        RNA_enum_items_add_value(&item, &totitem, merge_type_items, MESH_MERGE_LAST);
      }
      else if (em->bm->selected.first &&
               (static_cast<BMEditSelection *>(em->bm->selected.first))->htype == BM_VERT)
      {
        RNA_enum_items_add_value(&item, &totitem, merge_type_items, MESH_MERGE_FIRST);
      }
      else if (em->bm->selected.last &&
               (static_cast<BMEditSelection *>(em->bm->selected.last))->htype == BM_VERT)
      {
        RNA_enum_items_add_value(&item, &totitem, merge_type_items, MESH_MERGE_LAST);
      }
    }

    RNA_enum_item_end(&item, &totitem);

    *r_free = true;

    return item;
  }

  /* Get all items e.g. when creating keymap item. */
  return merge_type_items;
}

void MESH_OT_merge(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Merge";
  ot->description = "Merge selected vertices";
  ot->idname = "MESH_OT_merge";

  /* API callbacks. */
  ot->exec = edbm_merge_exec;
  ot->invoke = WM_menu_invoke;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* properties */
  ot->prop = RNA_def_enum(
      ot->srna, "type", merge_type_items, MESH_MERGE_CENTER, "Type", "Merge method to use");
  RNA_def_property_translation_context(ot->prop, BLT_I18NCONTEXT_ID_MESH);
  RNA_def_enum_funcs(ot->prop, merge_type_itemf);

  WM_operatortype_props_advanced_begin(ot);

  RNA_def_boolean(ot->srna, "uvs", false, "UVs", "Move UVs according to merge");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Merge By Distance Operator
 * \{ */

static wmOperatorStatus edbm_remove_doubles_exec(bContext *C, wmOperator *op)
{
  const float threshold = RNA_float_get(op->ptr, "threshold");
  const bool use_unselected = RNA_boolean_get(op->ptr, "use_unselected");
  const bool use_sharp_edge_from_normals = RNA_boolean_get(op->ptr, "use_sharp_edge_from_normals");

  int count_multi = 0;

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    /* Selection used as target with 'use_unselected'. */
    if (em->bm->totvertsel == 0) {
      continue;
    }

    BMOperator bmop;
    const int totvert_orig = em->bm->totvert;

    /* avoid losing selection state (select -> tags) */
    char htype_select;
    if (em->selectmode & SCE_SELECT_VERTEX) {
      htype_select = BM_VERT;
    }
    else if (em->selectmode & SCE_SELECT_EDGE) {
      htype_select = BM_EDGE;
    }
    else {
      htype_select = BM_FACE;
    }

    BM_custom_loop_normals_to_vector_layer(em->bm);

    /* store selection as tags */
    BM_mesh_elem_hflag_enable_test(em->bm, htype_select, BM_ELEM_TAG, true, true, BM_ELEM_SELECT);

    const bool use_centroid = RNA_boolean_get(op->ptr, "use_centroid");

    if (use_unselected) {
      EDBM_automerge(obedit, false, BM_ELEM_SELECT, threshold, use_centroid);
    }
    else {
      EDBM_op_init(em, &bmop, op, "find_doubles verts=%hv dist=%f", BM_ELEM_SELECT, threshold);

      BMO_op_exec(em->bm, &bmop);

      if (!EDBM_op_callf(em,
                         op,
                         "weld_verts targetmap=%S use_centroid=%b",
                         &bmop,
                         "targetmap.out",
                         use_centroid))
      {
        BMO_op_finish(em->bm, &bmop);
        continue;
      }

      if (!EDBM_op_finish(em, &bmop, op, true)) {
        continue;
      }
    }

    const int count = (totvert_orig - em->bm->totvert);

    /* restore selection from tags */
    BM_mesh_elem_hflag_enable_test(em->bm, htype_select, BM_ELEM_SELECT, true, true, BM_ELEM_TAG);
    EDBM_selectmode_flush(em);

    BM_custom_loop_normals_from_vector_layer(em->bm, use_sharp_edge_from_normals);

    if (count) {
      count_multi += count;
      EDBMUpdate_Params params{};
      params.calc_looptris = true;
      params.calc_normals = false;
      params.is_destructive = true;
      EDBM_update(id_cast<Mesh *>(obedit->data), &params);
    }
  }

  BKE_reportf(op->reports,
              RPT_INFO,
              count_multi == 1 ? RPT_("Removed %d vertex") : RPT_("Removed %d vertices"),
              count_multi);

  return OPERATOR_FINISHED;
}

void MESH_OT_remove_doubles(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Merge by Distance";
  ot->description = "Merge vertices based on their proximity";
  ot->idname = "MESH_OT_remove_doubles";

  /* API callbacks. */
  ot->exec = edbm_remove_doubles_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_float_distance(ot->srna,
                         "threshold",
                         1e-4f,
                         1e-6f,
                         50.0f,
                         "Merge Distance",
                         "Maximum distance between elements to merge",
                         1e-5f,
                         10.0f);
  RNA_def_boolean(ot->srna,
                  "use_centroid",
                  true,
                  "Centroid Merge",
                  "Move vertices to the centroid of the duplicate cluster, "
                  "otherwise the vertex closest to the centroid is used.");

  RNA_def_boolean(ot->srna,
                  "use_unselected",
                  false,
                  "Unselected",
                  "Merge selected to other unselected vertices");

  RNA_def_boolean(ot->srna,
                  "use_sharp_edge_from_normals",
                  false,
                  "Sharp Edges",
                  "Calculate sharp edges using custom normal data (when available)");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Shape Key Propagate Operator
 * \{ */

/* BMESH_TODO this should be properly encapsulated in a bmop.  but later. */
static bool shape_propagate(BMEditMesh *em, bool use_symmetry)
{
  BMIter iter;
  BMVert *eve = nullptr;
  float *co;
  int totshape = CustomData_number_of_layers(&em->bm->vdata, CD_SHAPEKEY);

  if (!CustomData_has_layer(&em->bm->vdata, CD_SHAPEKEY)) {
    return false;
  }

  BM_ITER_MESH (eve, &iter, em->bm, BM_VERTS_OF_MESH) {
    if (!BM_elem_flag_test(eve, BM_ELEM_SELECT) || BM_elem_flag_test(eve, BM_ELEM_HIDDEN)) {
      BMVert *mirr = use_symmetry ? EDBM_verts_mirror_get(em, eve) : nullptr;

      if (!mirr || !BM_elem_flag_test(mirr, BM_ELEM_SELECT) ||
          BM_elem_flag_test(mirr, BM_ELEM_HIDDEN))
      {
        continue;
      }
    }

    for (int i = 0; i < totshape; i++) {
      co = static_cast<float *>(
          CustomData_bmesh_get_n(&em->bm->vdata, eve->head.data, CD_SHAPEKEY, i));
      copy_v3_v3(co, eve->co);
    }
  }
  return true;
}

static wmOperatorStatus edbm_shape_propagate_to_all_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  int tot_shapekeys = 0;
  int tot_selected_verts_objects = 0;
  int tot_locked = 0;

  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    Mesh *mesh = id_cast<Mesh *>(obedit->data);
    BMEditMesh *em = mesh->runtime->edit_mesh.get();

    if (em->bm->totvertsel == 0) {
      continue;
    }

    /* Check for locked shape keys. */
    if (ed::object::shape_key_report_if_any_locked(obedit, op->reports)) {
      tot_locked++;
      continue;
    }

    tot_selected_verts_objects++;

    const bool use_symmetry = (mesh->symmetry & ME_SYMMETRY_X) != 0;

    if (use_symmetry) {
      const bool use_topology = (mesh->editflag & ME_EDIT_MIRROR_TOPO) != 0;

      EDBM_verts_mirror_cache_begin(em, 0, false, false, false, use_topology);
    }

    if (shape_propagate(em, use_symmetry)) {
      tot_shapekeys++;
    }

    if (use_symmetry) {
      EDBM_verts_mirror_cache_end(em);
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = false;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(mesh, &params);
  }

  if (tot_selected_verts_objects == 0) {
    if (!tot_locked) {
      BKE_report(op->reports, RPT_ERROR, "No selected vertex");
    }
    return OPERATOR_CANCELLED;
  }
  if (tot_shapekeys == 0) {
    BKE_report(op->reports, RPT_ERROR, "Mesh(es) do not have shape keys");
    return OPERATOR_CANCELLED;
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_shape_propagate_to_all(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Shape Propagate";
  ot->description = "Apply selected vertex locations to all other shape keys";
  ot->idname = "MESH_OT_shape_propagate_to_all";

  /* API callbacks. */
  ot->exec = edbm_shape_propagate_to_all_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Blend from Shape Operator
 * \{ */

/* BMESH_TODO this should be properly encapsulated in a bmop.  but later. */
static wmOperatorStatus edbm_blend_from_shape_exec(bContext *C, wmOperator *op)
{
  Object *obedit_ref = CTX_data_edit_object(C);
  Mesh *me_ref = id_cast<Mesh *>(obedit_ref->data);
  Key *key_ref = me_ref->key;
  KeyBlock *kb_ref = nullptr;
  BMEditMesh *em_ref = me_ref->runtime->edit_mesh.get();
  BMVert *eve;
  BMIter iter;
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  float co[3], *sco;
  int totshape_ref = 0;

  const float blend = RNA_float_get(op->ptr, "blend");
  int shape_ref = RNA_enum_get(op->ptr, "shape");
  const bool use_add = RNA_boolean_get(op->ptr, "add");

  /* Sanity check. */
  totshape_ref = CustomData_number_of_layers(&em_ref->bm->vdata, CD_SHAPEKEY);

  if (totshape_ref == 0 || shape_ref < 0) {
    BKE_report(op->reports, RPT_ERROR, "Active mesh does not have shape keys");
    return OPERATOR_CANCELLED;
  }
  if (shape_ref >= totshape_ref) {
    /* This case occurs if operator was used before on object with more keys than current one. */
    shape_ref = 0; /* default to basis */
  }

  /* Get shape key - needed for finding reference shape (for add mode only). */
  if (key_ref) {
    kb_ref = static_cast<KeyBlock *>(BLI_findlink(&key_ref->block, shape_ref));
  }

  int tot_selected_verts_objects = 0, tot_locked = 0;
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    Mesh *mesh = id_cast<Mesh *>(obedit->data);
    Key *key = mesh->key;
    KeyBlock *kb = nullptr;
    BMEditMesh *em = mesh->runtime->edit_mesh.get();
    int shape;

    if (em->bm->totvertsel == 0) {
      continue;
    }

    if (ed::object::shape_key_report_if_locked(obedit, op->reports)) {
      tot_locked++;
      continue;
    }

    tot_selected_verts_objects++;

    if (!key) {
      continue;
    }
    kb = BKE_keyblock_find_name(key, kb_ref->name);
    shape = BLI_findindex(&key->block, kb);

    if (kb) {
      const bool use_symmetry = (mesh->symmetry & ME_SYMMETRY_X) != 0;

      if (use_symmetry) {
        const bool use_topology = (mesh->editflag & ME_EDIT_MIRROR_TOPO) != 0;

        EDBM_verts_mirror_cache_begin(em, 0, false, true, false, use_topology);
      }

      /* Perform blending on selected vertices. */
      BM_ITER_MESH (eve, &iter, em->bm, BM_VERTS_OF_MESH) {
        if (!BM_elem_flag_test(eve, BM_ELEM_SELECT) || BM_elem_flag_test(eve, BM_ELEM_HIDDEN)) {
          continue;
        }

        /* Get coordinates of shapekey we're blending from. */
        sco = static_cast<float *>(
            CustomData_bmesh_get_n(&em->bm->vdata, eve->head.data, CD_SHAPEKEY, shape));
        copy_v3_v3(co, sco);

        if (use_add) {
          /* In add mode, we add relative shape key offset. */
          const float *rco = static_cast<const float *>(
              CustomData_bmesh_get_n(&em->bm->vdata, eve->head.data, CD_SHAPEKEY, kb->relative));
          sub_v3_v3v3(co, co, rco);

          madd_v3_v3fl(eve->co, co, blend);
        }
        else {
          /* In blend mode, we interpolate to the shape key. */
          interp_v3_v3v3(eve->co, eve->co, co, blend);
        }
      }

      if (use_symmetry) {
        EDBM_verts_mirror_apply(em, BM_ELEM_SELECT, 0);
        EDBM_verts_mirror_cache_end(em);
      }

      EDBMUpdate_Params params{};
      params.calc_looptris = true;
      params.calc_normals = true;
      params.is_destructive = false;
      EDBM_update(mesh, &params);
    }
  }

  if (tot_selected_verts_objects == 0 && !tot_locked) {
    BKE_report(op->reports, RPT_ERROR, "No selected vertex");
  }

  return tot_selected_verts_objects ? OPERATOR_FINISHED : OPERATOR_CANCELLED;
}

static const EnumPropertyItem *shape_itemf(bContext *C,
                                           PointerRNA * /*ptr*/,
                                           PropertyRNA * /*prop*/,
                                           bool *r_free)
{
  Object *obedit = (C) ? CTX_data_edit_object(C) : nullptr;
  BMEditMesh *em;
  EnumPropertyItem *item = nullptr;
  int totitem = 0;

  if ((obedit && obedit->type == OB_MESH) && (em = BKE_editmesh_from_object(obedit)) &&
      CustomData_has_layer(&em->bm->vdata, CD_SHAPEKEY))
  {
    EnumPropertyItem tmp = {0, "", 0, "", ""};
    int a;

    for (a = 0; a < em->bm->vdata.totlayer; a++) {
      if (em->bm->vdata.layers[a].type != CD_SHAPEKEY) {
        continue;
      }

      tmp.value = totitem;
      tmp.identifier = em->bm->vdata.layers[a].name;
      tmp.name = em->bm->vdata.layers[a].name;
      /* RNA_enum_item_add sets totitem itself! */
      RNA_enum_item_add(&item, &totitem, &tmp);
    }
  }

  RNA_enum_item_end(&item, &totitem);
  *r_free = true;

  return item;
}

static void edbm_blend_from_shape_ui(bContext *C, wmOperator *op)
{
  ui::Layout &layout = *op->layout;
  Object *obedit = CTX_data_edit_object(C);
  Mesh *mesh = id_cast<Mesh *>(obedit->data);

  PointerRNA ptr_key = RNA_id_pointer_create(id_cast<ID *>(mesh->key));

  layout.use_property_split_set(true);
  layout.use_property_decorate_set(false);

  layout.prop_search(op->ptr, "shape", &ptr_key, "key_blocks", std::nullopt, ICON_SHAPEKEY_DATA);
  layout.prop(op->ptr, "blend", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  layout.prop(op->ptr, "add", UI_ITEM_NONE, std::nullopt, ICON_NONE);
}

void MESH_OT_blend_from_shape(wmOperatorType *ot)
{
  PropertyRNA *prop;

  /* identifiers */
  ot->name = "Blend from Shape";
  ot->description = "Blend in shape from a shape key";
  ot->idname = "MESH_OT_blend_from_shape";

  /* API callbacks. */
  ot->exec = edbm_blend_from_shape_exec;
  /* disable because search popup closes too easily */
  //  ot->invoke = WM_operator_props_popup_call;
  ot->ui = edbm_blend_from_shape_ui;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* properties */
  prop = RNA_def_enum(
      ot->srna, "shape", rna_enum_dummy_NULL_items, 0, "Shape", "Shape key to use for blending");
  RNA_def_enum_funcs(prop, shape_itemf);
  RNA_def_property_flag(prop, PROP_ENUM_NO_TRANSLATE | PROP_NEVER_UNLINK);
  RNA_def_float(ot->srna, "blend", 1.0f, -1e3f, 1e3f, "Blend", "Blending factor", -2.0f, 2.0f);
  RNA_def_boolean(ot->srna, "add", true, "Add", "Add rather than blend between shapes");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Solidify Mesh Operator
 * \{ */

static wmOperatorStatus edbm_solidify_exec(bContext *C, wmOperator *op)
{
  const float thickness = RNA_float_get(op->ptr, "thickness");

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;

    if (em->bm->totfacesel == 0) {
      continue;
    }

    BMOperator bmop;

    if (!EDBM_op_init(em, &bmop, op, "solidify geom=%hf thickness=%f", BM_ELEM_SELECT, thickness))
    {
      continue;
    }

    /* deselect only the faces in the region to be solidified (leave wire
     * edges and loose verts selected, as there will be no corresponding
     * geometry selected below) */
    BMO_slot_buffer_hflag_disable(bm, bmop.slots_in, "geom", BM_FACE, BM_ELEM_SELECT, true);

    /* run the solidify operator */
    BMO_op_exec(bm, &bmop);

    /* select the newly generated faces */
    BMO_slot_buffer_hflag_enable(bm, bmop.slots_out, "geom.out", BM_FACE, BM_ELEM_SELECT, true);

    /* No need to flush the selection, any selection history is no longer valid. */
    BM_select_history_clear(bm);

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_solidify(wmOperatorType *ot)
{
  PropertyRNA *prop;
  /* identifiers */
  ot->name = "Solidify";
  ot->description = "Create a solid skin by extruding, compensating for sharp angles";
  ot->idname = "MESH_OT_solidify";

  /* API callbacks. */
  ot->exec = edbm_solidify_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  prop = RNA_def_float_distance(
      ot->srna, "thickness", 0.01f, -1e4f, 1e4f, "Thickness", "", -10.0f, 10.0f);
  RNA_def_property_ui_range(prop, -10.0, 10.0, 0.1, 4);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Separate Parts Operator
 * \{ */

enum {
  MESH_SEPARATE_SELECTED = 0,
  MESH_SEPARATE_MATERIAL = 1,
  MESH_SEPARATE_LOOSE = 2,
};

/** TODO: Use #mesh_separate_arrays since it's more efficient. */
static Base *mesh_separate_tagged(
    Main *bmain, Scene *scene, ViewLayer *view_layer, Base *base_old, BMesh *bm_old)
{
  Object *obedit = base_old->object;
  Mesh *source_mesh_before = mesh_separate_snapshot_source(*obedit);
  BMeshCreateParams create_params{};
  create_params.use_toolflags = true;
  BMesh *bm_new = BM_mesh_create(&bm_mesh_allocsize_default, &create_params);
  BM_mesh_elem_toolflags_ensure(bm_new); /* Needed for 'duplicate' BMO. */

  const bool use_custom_normals = (bm_old->lnor_spacearr != nullptr);
  if (use_custom_normals) {
    /* Needed so the temporary normal layer is copied too. */
    BM_mesh_copy_init_customdata_all_layers(bm_new, bm_old, BM_ALL, &bm_mesh_allocsize_default);
  }
  else {
    BM_mesh_copy_init_customdata(bm_new, bm_old, &bm_mesh_allocsize_default);
  }

  /* Take into account user preferences for duplicating actions. */
  const eDupli_ID_Flags dupflag = eDupli_ID_Flags(USER_DUP_MESH | (U.dupflag & USER_DUP_ACT));
  Base *base_new = ed::object::add_duplicate(bmain, scene, view_layer, base_old, dupflag);

  /* normally would call directly after but in this case delay recalc */
  // DAG_relations_tag_update(bmain);

  /* new in 2.5 */
  BKE_object_material_array_assign(bmain,
                                   base_new->object,
                                   BKE_object_material_array_p(obedit),
                                   *BKE_object_material_len_p(obedit),
                                   false);

  ed::object::base_select(base_new, ed::object::BA_SELECT);

  BMO_op_callf(bm_old,
               (BMO_FLAG_DEFAULTS & ~BMO_FLAG_RESPECT_HIDE),
               "duplicate geom=%hvef dest=%p",
               BM_ELEM_TAG,
               bm_new);
  BMO_op_callf(bm_old,
               (BMO_FLAG_DEFAULTS & ~BMO_FLAG_RESPECT_HIDE),
               "delete geom=%hvef context=%i",
               BM_ELEM_TAG,
               DEL_FACES);

  /* deselect loose data - this used to get deleted,
   * we could de-select edges and verts only, but this turns out to be less complicated
   * since de-selecting all skips selection flushing logic */
  BM_mesh_elem_hflag_disable_all(bm_old, BM_VERT | BM_EDGE | BM_FACE, BM_ELEM_SELECT, false);

  if (use_custom_normals) {
    BM_custom_loop_normals_from_vector_layer(bm_new, false);
  }
  else {
    BM_mesh_normals_update(bm_new);
  }

  BMeshToMeshParams to_mesh_params{};
  BM_mesh_bm_to_me(bmain, bm_new, id_cast<Mesh *>(base_new->object->data), &to_mesh_params);

  mesh_separate_remap_multires(*obedit, *base_new->object);
  mesh_separate_rebase_remaining(bmain, *obedit, source_mesh_before, bm_old);

  BM_mesh_free(bm_new);
  (id_cast<Mesh *>(base_new->object->data))->runtime->edit_mesh = nullptr;

  return base_new;
}

static Base *mesh_separate_arrays(Main *bmain,
                                  Scene *scene,
                                  ViewLayer *view_layer,
                                  Base *base_old,
                                  BMesh *bm_old,
                                  BMVert **verts,
                                  uint verts_len,
                                  BMEdge **edges,
                                  uint edges_len,
                                  BMFace **faces,
                                  uint faces_len)
{
  BMAllocTemplate bm_new_allocsize{};
  bm_new_allocsize.totvert = verts_len;
  bm_new_allocsize.totedge = edges_len;
  bm_new_allocsize.totloop = faces_len * 3;
  bm_new_allocsize.totface = faces_len;

  const bool use_custom_normals = (bm_old->lnor_spacearr != nullptr);

  Object *obedit = base_old->object;
  Mesh *source_mesh_before = mesh_separate_snapshot_source(*obedit);

  BMeshCreateParams create_params{};
  BMesh *bm_new = BM_mesh_create(&bm_new_allocsize, &create_params);

  if (use_custom_normals) {
    /* Needed so the temporary normal layer is copied too. */
    BM_mesh_copy_init_customdata_all_layers(bm_new, bm_old, BM_ALL, &bm_new_allocsize);
  }
  else {
    BM_mesh_copy_init_customdata(bm_new, bm_old, &bm_new_allocsize);
  }

  /* Take into account user preferences for duplicating actions. */
  const eDupli_ID_Flags dupflag = eDupli_ID_Flags(USER_DUP_MESH | (U.dupflag & USER_DUP_ACT));
  Base *base_new = ed::object::add_duplicate(bmain, scene, view_layer, base_old, dupflag);

  /* normally would call directly after but in this case delay recalc */
  // DAG_relations_tag_update(bmain);

  /* new in 2.5 */
  BKE_object_material_array_assign(bmain,
                                   base_new->object,
                                   BKE_object_material_array_p(obedit),
                                   *BKE_object_material_len_p(obedit),
                                   false);

  ed::object::base_select(base_new, ed::object::BA_SELECT);

  BM_mesh_copy_arrays(bm_old, bm_new, verts, verts_len, edges, edges_len, faces, faces_len);

  if (use_custom_normals) {
    BM_custom_loop_normals_from_vector_layer(bm_new, false);
  }

  for (uint i = 0; i < verts_len; i++) {
    BM_vert_kill(bm_old, verts[i]);
  }
  BMeshToMeshParams to_mesh_params{};
  BM_mesh_bm_to_me(bmain, bm_new, id_cast<Mesh *>(base_new->object->data), &to_mesh_params);

  mesh_separate_remap_multires(*obedit, *base_new->object);
  mesh_separate_rebase_remaining(bmain, *obedit, source_mesh_before, bm_old);

  BM_mesh_free(bm_new);
  (id_cast<Mesh *>(base_new->object->data))->runtime->edit_mesh = nullptr;

  return base_new;
}

static bool mesh_separate_selected(
    Main *bmain, Scene *scene, ViewLayer *view_layer, Base *base_old, BMesh *bm_old)
{
  BM_custom_loop_normals_to_vector_layer(bm_old);

  /* we may have tags from previous operators */
  BM_mesh_elem_hflag_disable_all(bm_old, BM_FACE | BM_EDGE | BM_VERT, BM_ELEM_TAG, false);

  /* sel -> tag */
  BM_mesh_elem_hflag_enable_test(
      bm_old, BM_FACE | BM_EDGE | BM_VERT, BM_ELEM_TAG, true, false, BM_ELEM_SELECT);

  Base *base_new = mesh_separate_tagged(bmain, scene, view_layer, base_old, bm_old);

  BM_custom_loop_normals_from_vector_layer(bm_old, false);

  return (base_new != nullptr);
}

/**
 * Sets an object to a single material. from one of its slots.
 *
 * \note This could be used for split-by-material for non mesh types.
 * \note This could take material data from another object or args.
 */
static void mesh_separate_material_assign_mat_nr(Main *bmain, Object *ob, const short mat_nr)
{
  ID *obdata = ob->data;

  const short *totcolp = BKE_id_material_len_p(obdata);
  Material ***matarar = BKE_id_material_array_p(obdata);

  if ((totcolp && matarar) == 0) {
    BLI_assert(0);
    return;
  }

  if (*totcolp) {
    Material *ma_ob;
    Material *ma_obdata;
    char matbit;

    if (mat_nr < ob->totcol) {
      ma_ob = ob->mat[mat_nr];
      matbit = ob->matbits[mat_nr];
    }
    else {
      ma_ob = nullptr;
      matbit = 0;
    }

    if (mat_nr < *totcolp) {
      ma_obdata = (*matarar)[mat_nr];
    }
    else {
      ma_obdata = nullptr;
    }

    BKE_id_material_clear(bmain, obdata);
    BKE_id_material_resize(bmain, obdata, 1, true);
    BKE_objects_materials_sync_length_all(bmain, obdata);

    ob->mat[0] = ma_ob;
    id_us_plus(id_cast<ID *>(ma_ob));
    ob->matbits[0] = matbit;
    (*matarar)[0] = ma_obdata;
    id_us_plus(id_cast<ID *>(ma_obdata));
  }
  else {
    BKE_id_material_clear(bmain, obdata);
  }
}

static bool mesh_separate_material(
    Main *bmain, Scene *scene, ViewLayer *view_layer, Base *base_old, BMesh *bm_old)
{
  BMFace *f_cmp, *f;
  BMIter iter;
  bool result = false;

  BM_custom_loop_normals_to_vector_layer(bm_old);

  while ((f_cmp = static_cast<BMFace *>(BM_iter_at_index(bm_old, BM_FACES_OF_MESH, nullptr, 0)))) {
    Base *base_new;
    const short mat_nr = f_cmp->mat_nr;
    int tot = 0;

    BM_mesh_elem_hflag_disable_all(bm_old, BM_VERT | BM_EDGE | BM_FACE, BM_ELEM_TAG, false);

    BM_ITER_MESH (f, &iter, bm_old, BM_FACES_OF_MESH) {
      if (f->mat_nr == mat_nr) {
        BMLoop *l_iter;
        BMLoop *l_first;

        BM_elem_flag_enable(f, BM_ELEM_TAG);
        l_iter = l_first = BM_FACE_FIRST_LOOP(f);
        do {
          BM_elem_flag_enable(l_iter->v, BM_ELEM_TAG);
          BM_elem_flag_enable(l_iter->e, BM_ELEM_TAG);
        } while ((l_iter = l_iter->next) != l_first);

        tot++;
      }
    }

    /* leave the current object with some materials */
    if (tot == bm_old->totface) {
      mesh_separate_material_assign_mat_nr(bmain, base_old->object, mat_nr);

      /* since we're in editmode, must set faces here */
      BM_ITER_MESH (f, &iter, bm_old, BM_FACES_OF_MESH) {
        f->mat_nr = 0;
      }
      break;
    }

    /* Move selection into a separate object */
    base_new = mesh_separate_tagged(bmain, scene, view_layer, base_old, bm_old);
    if (base_new) {
      mesh_separate_material_assign_mat_nr(bmain, base_new->object, mat_nr);
    }

    result |= (base_new != nullptr);
  }

  BM_custom_loop_normals_from_vector_layer(bm_old, false);

  return result;
}

static bool mesh_separate_loose(
    Main *bmain, Scene *scene, ViewLayer *view_layer, Base *base_old, BMesh *bm_old)
{
  /* Without this, we duplicate the object mode mesh for each loose part.
   * This can get very slow especially for large meshes with many parts
   * which would duplicate the mesh on entering edit-mode. */
  bool clear_object_data = true;
  for (const ModifierData &md : base_old->object->modifiers) {
    if (md.type == eModifierType_Multires &&
        bke::multires_layers::has_persistent_companions(
            reinterpret_cast<const MultiresModifierData &>(md)))
    {
      /* The old cage and stable IDs are needed for every BSE subset rebase. */
      clear_object_data = false;
      break;
    }
  }

  bool result = false;

  Array<BMVert *> vert_groups(bm_old->totvert);
  Array<BMEdge *> edge_groups(bm_old->totedge);
  Array<BMFace *> face_groups(bm_old->totface);

  int (*groups)[3] = nullptr;
  int groups_len = BM_mesh_calc_edge_groups_as_arrays(
      bm_old, vert_groups.data(), edge_groups.data(), face_groups.data(), &groups);
  if (groups_len <= 1) {
    MEM_SAFE_DELETE(groups);
    return false;
  }

  if (clear_object_data) {
    ED_mesh_geometry_clear(id_cast<Mesh *>(base_old->object->data));
  }

  BM_custom_loop_normals_to_vector_layer(bm_old);

  /* Separate out all groups except the first. */
  uint group_ofs[3] = {uint(groups[0][0]), uint(groups[0][1]), uint(groups[0][2])};
  for (int i = 1; i < groups_len; i++) {
    Base *base_new = mesh_separate_arrays(bmain,
                                          scene,
                                          view_layer,
                                          base_old,
                                          bm_old,
                                          vert_groups.data() + group_ofs[0],
                                          groups[i][0],
                                          edge_groups.data() + group_ofs[1],
                                          groups[i][1],
                                          face_groups.data() + group_ofs[2],
                                          groups[i][2]);
    result |= (base_new != nullptr);

    group_ofs[0] += groups[i][0];
    group_ofs[1] += groups[i][1];
    group_ofs[2] += groups[i][2];
  }

  Mesh *me_old = id_cast<Mesh *>(base_old->object->data);
  BM_mesh_elem_hflag_disable_all(bm_old, BM_VERT | BM_EDGE | BM_FACE, BM_ELEM_SELECT, false);

  if (clear_object_data) {
    BMeshToMeshParams to_mesh_params{};
    to_mesh_params.update_shapekey_indices = true;
    BM_mesh_bm_to_me(nullptr, bm_old, me_old, &to_mesh_params);
  }

  MEM_delete(groups);
  return result;
}

static bool mesh_separate_correction_preflight(const Object &object, ReportList *reports)
{
  const Mesh *mesh = id_cast<Mesh *>(object.data);
  int multires_count = 0;
  const MultiresModifierData *companion_owner = nullptr;
  for (const ModifierData &md : object.modifiers) {
    if (md.type != eModifierType_Multires) {
      continue;
    }
    multires_count++;
    const auto &mmd = reinterpret_cast<const MultiresModifierData &>(md);
    if (bke::multires_layers::correction_stage_present(mmd)) {
      BKE_report(reports, RPT_ERROR,
                 "Separate cannot yet partition compensated Multires layer corrections");
      return false;
    }
    if (bke::multires_layers::has_persistent_companions(mmd)) {
      companion_owner = &mmd;
    }
  }
  if (!companion_owner) {
    return true;
  }
  /* A Mesh-owned MDisps grid cannot be rebased once per independent
   * modifier owner, nor can a shared/external master be rewritten in
   * place by a split of just this object. Refuse before BMesh mutation. */
  if (!mesh || multires_count != 1 || ID_REAL_USERS(&mesh->id) > 1 ||
      CustomData_external_test(const_cast<CustomData *>(&mesh->corner_data), CD_MDISPS))
  {
    BKE_report(reports, RPT_ERROR,
               "Separate layered Multires requires one Multires modifier and single-user internal displacement");
    return false;
  }
  if (companion_owner->totlvl > 0) {
    const auto inventory = bke::multires_layers::inspect_storage(*companion_owner, *mesh, true);
    if (inventory.rejected || inventory.binding != bke::multires_owner::Binding::Matched ||
        !bke::multires_layers::compatible(*companion_owner, *mesh))
    {
      BKE_report(reports, RPT_ERROR, "Separate layered Multires source payload or binding is invalid");
      return false;
    }
  }
  return true;
}

/* SEP09G1: synchronize only the privately owned remaining Edit Mesh after
 * native rebase. No Main insertion, live BMesh writes, or reader publication.
 * All checks precede the in-place copies; no dense replacement pages needed.
 * The caller must own independently constructed Mesh/BMesh scratch. */
static bool mesh_separate_sync_detached_remaining(BMesh &bm,
                                                 const Mesh &part,
                                                 const MultiresModifierData &candidate,
                                                 const bke::multires_layer_residual::SeparateOwnedPages &protected_pages)
{
  using namespace bke::multires_layers;
  if (bm.totvert != part.verts_num || bm.totedge != part.edges_num ||
      bm.totface != part.faces_num || bm.totloop != part.corners_num ||
      !candidate.sculpt_corner_ids || candidate.sculpt_corner_ids_num != part.corners_num)
  {
    return false;
  }
  const int vertex_offset = CustomData_get_offset_named(&bm.vdata, CD_PROP_INT32, vertex_id_attribute);
  const int corner_offset = CustomData_get_offset_named(&bm.ldata, CD_PROP_INT32, corner_id_attribute);
  const int prev_offset = CustomData_get_offset_named(&bm.ldata, CD_PROP_INT32, corner_prev_attribute);
  const int next_offset = CustomData_get_offset_named(&bm.ldata, CD_PROP_INT32, corner_next_attribute);
  const int size_offset = CustomData_get_offset_named(&bm.ldata, CD_PROP_INT32, corner_face_size_attribute);
  if (vertex_offset < 0 || corner_offset < 0 || prev_offset < 0 || next_offset < 0 || size_offset < 0) {
    return false;
  }
  const auto point_reader = part.attributes().lookup<int>(vertex_id_attribute, bke::AttrDomain::Point);
  const auto id_reader = part.attributes().lookup<int>(corner_id_attribute, bke::AttrDomain::Corner);
  const auto prev_reader = part.attributes().lookup<int>(corner_prev_attribute, bke::AttrDomain::Corner);
  const auto next_reader = part.attributes().lookup<int>(corner_next_attribute, bke::AttrDomain::Corner);
  const auto size_reader = part.attributes().lookup<int>(corner_face_size_attribute, bke::AttrDomain::Corner);
  if (!point_reader || !id_reader || !prev_reader || !next_reader || !size_reader ||
      point_reader.varray.size() != part.verts_num || id_reader.varray.size() != part.corners_num ||
      prev_reader.varray.size() != part.corners_num || next_reader.varray.size() != part.corners_num ||
      size_reader.varray.size() != part.corners_num)
  {
    return false;
  }
  const VArraySpan<int> points(point_reader.varray), ids(id_reader.varray),
      previous(prev_reader.varray), next(next_reader.varray), sizes(size_reader.varray);
  const auto *base = static_cast<const MDisps *>(CustomData_get_layer(&part.corner_data, CD_MDISPS));
  const auto *masks = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&part.corner_data, CD_GRID_PAINT_MASK));
  if (!base || bool(masks) != CustomData_has_layer(&bm.ldata, CD_GRID_PAINT_MASK) ||
      !CustomData_has_layer(&bm.ldata, CD_MDISPS) || candidate.totlvl < 1 || candidate.totlvl > 13 ||
      MEM_allocN_len(base) < size_t(part.corners_num) * sizeof(MDisps) ||
      (masks && MEM_allocN_len(masks) < size_t(part.corners_num) * sizeof(GridPaintMask)) ||
      MEM_allocN_len(candidate.sculpt_corner_ids) < size_t(part.corners_num) * sizeof(int))
  {
    return false;
  }
  const size_t side = (size_t(1) << (candidate.totlvl - 1)) + 1;
  const size_t area = side * side;
  const size_t bytes = area * sizeof(float[3]);
  const size_t hidden_bytes = ((area + 31) / 32) * sizeof(BLI_bitmap);
  const Span<float3> positions = part.vert_positions();
  const Span<int> corner_verts = part.corner_verts();
  Array<BMVert *> vertices(part.verts_num, nullptr);
  Array<BMLoop *> loops(part.corners_num, nullptr);
  Array<MDisps *> grids(part.corners_num, nullptr);
  bke::multires_layer_residual::SeparateOwnedPages scratch_pages;
  const auto private_page = [&](const void *address) {
    return !address || (!protected_pages.contains(address) && scratch_pages.add(address));
  };
  BMIter iter;
  BMVert *vert;
  /* BM_mesh_bm_to_me assigned the indices. Validate them instead of
   * refreshing tables or guessing the post-remap vertex ID ordering. */
  BM_ITER_MESH (vert, &iter, &bm, BM_VERTS_OF_MESH) {
    const int v = BM_elem_index_get(vert);
    if (v < 0 || v >= part.verts_num || vertices[v] || points[v] <= 0 ||
        std::memcmp(vert->co, &positions[v][0], sizeof(float[3])) != 0)
    {
      return false;
    }
    vertices[v] = vert;
  }
  const auto valid_grid = [&](const MDisps &grid) {
    return grid.level == candidate.totlvl && size_t(grid.totdisp) == area && grid.disps &&
           MEM_allocN_len(grid.disps) >= bytes &&
           (!grid.hidden || MEM_allocN_len(grid.hidden) >= hidden_bytes);
  };
  BMFace *face;
  BM_ITER_MESH (face, &iter, &bm, BM_FACES_OF_MESH) {
    BMLoop *loop = BM_FACE_FIRST_LOOP(face);
    const BMLoop *first_loop = loop;
    do {
      const int g = BM_elem_index_get(loop);
      const int p = BM_elem_index_get(loop->prev), n = BM_elem_index_get(loop->next);
      if (g < 0 || g >= part.corners_num || loops[g] ||
          p < 0 || p >= part.corners_num || n < 0 || n >= part.corners_num ||
          ids[g] != candidate.sculpt_corner_ids[g] ||
          BM_ELEM_CD_GET_INT(loop, corner_offset) != ids[g] ||
          BM_elem_index_get(loop->v) != corner_verts[g] ||
          previous[g] != ids[p] || next[g] != ids[n] || sizes[g] != face->len)
      {
        return false;
      }
      auto *grid = static_cast<MDisps *>(CustomData_bmesh_get(&bm.ldata, loop->head.data, CD_MDISPS));
      const MDisps &stored = base[g];
      if (!grid || !valid_grid(*grid) || !valid_grid(stored) || grid->disps == stored.disps ||
          bool(grid->hidden) != bool(stored.hidden) ||
          (grid->hidden && (grid->hidden == stored.hidden ||
                            std::memcmp(grid->hidden, stored.hidden, hidden_bytes) != 0)))
      {
        return false;
      }
      if (!private_page(grid->disps) || !private_page(grid->hidden) ||
          !private_page(stored.disps) || !private_page(stored.hidden)) {
        return false;
      }
      if (masks) {
        const auto *mask = static_cast<const GridPaintMask *>(
            CustomData_bmesh_get(&bm.ldata, loop->head.data, CD_GRID_PAINT_MASK));
        const GridPaintMask &stored_mask = masks[g];
        if (!mask || bool(mask->data) != bool(stored_mask.data) || mask->level != stored_mask.level ||
            !private_page(mask->data) || !private_page(stored_mask.data)) {
          return false;
        }
        if (mask->data) {
          if (mask->data == stored_mask.data || mask->level < 1 ||
              mask->level > unsigned(candidate.totlvl))
          {
            return false;
          }
          const size_t mask_side = (size_t(1) << (mask->level - 1)) + 1;
          const size_t mask_bytes = mask_side * mask_side * sizeof(float);
          if (MEM_allocN_len(mask->data) < mask_bytes || MEM_allocN_len(stored_mask.data) < mask_bytes ||
              std::memcmp(mask->data, stored_mask.data, mask_bytes) != 0)
          {
            return false;
          }
        }
      }
      loops[g] = loop;
      grids[g] = grid;
    } while ((loop = loop->next) != first_loop);
  }
  for (const int v : vertices.index_range()) {
    if (!vertices[v]) return false;
  }
  for (const int g : loops.index_range()) {
    if (!loops[g] || !grids[g]) return false;
  }
  /* Rebase changed only displacement values; the existing owned scratch
   * pages can be reused. Visibility/Mask are certified unchanged above. */
  for (const int v : vertices.index_range()) {
    BM_ELEM_CD_SET_INT(vertices[v], vertex_offset, points[v]);
  }
  for (const int g : loops.index_range()) {
    std::memcpy(grids[g]->disps, base[g].disps, bytes);
    BM_ELEM_CD_SET_INT(loops[g], corner_offset, ids[g]);
    BM_ELEM_CD_SET_INT(loops[g], prev_offset, previous[g]);
    BM_ELEM_CD_SET_INT(loops[g], next_offset, next[g]);
    BM_ELEM_CD_SET_INT(loops[g], size_offset, sizes[g]);
  }
  for (const int g : loops.index_range()) {
    if (std::memcmp(grids[g]->disps, base[g].disps, bytes) != 0 ||
        BM_ELEM_CD_GET_INT(loops[g], corner_offset) != ids[g])
    {
      return false;
    }
  }
  return true;
}

/* SEP10A: independent native flush witness for the already synchronized
 * detached remaining Edit Mesh. In particular, corrected layers cannot
 * simply enter EDBM_mesh_load_ex's general topology remapper: that remapper
 * refuses correction stages. Verify that native conversion alone preserves
 * the bound topology and rebased base pages before designing a live commit.
 * No modifier remap, Main insertion, or live reader publication here. */
static bool mesh_separate_verify_detached_flush(
    BMesh &bm,
    const Mesh &part,
    const MultiresModifierData &candidate,
    const BMEditMesh &original_editmesh)
{
  using namespace bke::multires_layers;
  /* Stage the actual native wrapper, with borrowed BMesh lifetime owned
   * by the caller. Never call EDBM_mesh_free_data on this wrapper; it would
   * free the same BMesh. No evaluated mesh holds a reference to it. */
  auto staged_editmesh = std::make_shared<BMEditMesh>();
  staged_editmesh->bm = &bm;
  staged_editmesh->selectmode = original_editmesh.selectmode;
  staged_editmesh->mat_nr = original_editmesh.mat_nr;
  staged_editmesh->mirror_cdlayer = -1;
  staged_editmesh->needs_flush_to_id = 0;
  if (bm.selectmode != staged_editmesh->selectmode) return false;
  BKE_editmesh_looptris_and_normals_calc(staged_editmesh.get());
  if (staged_editmesh->looptris.size() != int64_t(bm.totloop) - 2 * int64_t(bm.totface)) {
    return false;
  }
  std::unordered_map<const BMFace *, int> triangles_per_face;
  triangles_per_face.reserve(bm.totface);
  BMIter iter;
  BMFace *face;
  BM_ITER_MESH (face, &iter, &bm, BM_FACES_OF_MESH) {
    if (face->len < 3 || !triangles_per_face.emplace(face, 0).second) return false;
  }
  for (const auto &tri : staged_editmesh->looptris) {
    if (!tri[0] || !tri[1] || !tri[2] || tri[0] == tri[1] ||
        tri[0] == tri[2] || tri[1] == tri[2] ||
        tri[0]->f != tri[1]->f || tri[0]->f != tri[2]->f)
    {
      return false;
    }
    const auto found = triangles_per_face.find(tri[0]->f);
    if (found == triangles_per_face.end()) return false;
    found->second++;
  }
  for (const auto &[f, count] : triangles_per_face) {
    if (count != f->len - 2) return false;
  }

  const auto free_mesh = [](Mesh *value) { BKE_id_free(nullptr, value); };
  std::unique_ptr<Mesh, decltype(free_mesh)> flushed(BKE_mesh_copy_for_eval(part), free_mesh);
  if (!flushed) return false;
  BMeshToMeshParams params{};
  BM_mesh_bm_to_me(nullptr, staged_editmesh->bm, flushed.get(), &params);
  if (flushed->verts_num != part.verts_num || flushed->edges_num != part.edges_num ||
      flushed->faces_num != part.faces_num || flushed->corners_num != part.corners_num)
  {
    return false;
  }
  const auto same_array = [](const auto &a, const auto &b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin());
  };
  if (!same_array(part.edges(), flushed->edges()) ||
      !same_array(part.corner_verts(), flushed->corner_verts()) ||
      !same_array(part.corner_edges(), flushed->corner_edges()) ||
      !same_array(part.face_offsets(), flushed->face_offsets()) ||
      std::memcmp(part.vert_positions().data(), flushed->vert_positions().data(),
                  size_t(part.verts_num) * sizeof(float3)) != 0)
  {
    return false;
  }
  const auto same_int_attribute = [&](const char *name, const bke::AttrDomain domain, int count) {
    const auto a = part.attributes().lookup<int>(name, domain);
    const auto b = flushed->attributes().lookup<int>(name, domain);
    if (!a || !b || a.varray.size() != count || b.varray.size() != count) return false;
    return same_array(VArraySpan<int>(a.varray), VArraySpan<int>(b.varray));
  };
  if (!same_int_attribute(vertex_id_attribute, bke::AttrDomain::Point, part.verts_num)) {
    return false;
  }
  for (const char *name : {corner_id_attribute, corner_prev_attribute,
                           corner_next_attribute, corner_face_size_attribute})
  {
    if (!same_int_attribute(name, bke::AttrDomain::Corner, part.corners_num)) return false;
  }
  const auto old_inventory = inspect_storage(candidate, part, true);
  const auto new_inventory = inspect_storage(candidate, *flushed, true);
  if (old_inventory.rejected || new_inventory.rejected ||
      old_inventory.binding != bke::multires_owner::Binding::Matched ||
      new_inventory.binding != bke::multires_owner::Binding::Matched)
  {
    return false;
  }
  if (correction_stage_present(candidate) &&
      (!corrected_identity_storage_valid(candidate, part) ||
       !corrected_identity_storage_valid(candidate, *flushed)))
  {
    return false;
  }
  const auto *old_base = static_cast<const MDisps *>(
      CustomData_get_layer(&part.corner_data, CD_MDISPS));
  const auto *new_base = static_cast<const MDisps *>(
      CustomData_get_layer(&flushed->corner_data, CD_MDISPS));
  const auto *old_mask = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&part.corner_data, CD_GRID_PAINT_MASK));
  const auto *new_mask = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&flushed->corner_data, CD_GRID_PAINT_MASK));
  if (!old_base || !new_base || old_base == new_base || bool(old_mask) != bool(new_mask) ||
      (old_mask && old_mask == new_mask))
  {
    return false;
  }
  const size_t side = (size_t(1) << (candidate.totlvl - 1)) + 1;
  const size_t area = side * side;
  const size_t hidden_bytes = ((area + 31) / 32) * sizeof(BLI_bitmap);
  for (int g = 0; g < part.corners_num; g++) {
    const MDisps &a = old_base[g], &b = new_base[g];
    if (a.level != b.level || a.totdisp != b.totdisp || !a.disps || !b.disps ||
        a.disps == b.disps || bool(a.hidden) != bool(b.hidden) ||
        std::memcmp(a.disps, b.disps, area * sizeof(float[3])) != 0 ||
        (a.hidden && (a.hidden == b.hidden ||
                      std::memcmp(a.hidden, b.hidden, hidden_bytes) != 0)))
    {
      return false;
    }
    if (old_mask) {
      const auto &ma = old_mask[g], &mb = new_mask[g];
      if (ma.level != mb.level || bool(ma.data) != bool(mb.data)) return false;
      if (ma.data) {
        const size_t mask_side = (size_t(1) << (ma.level - 1)) + 1;
        if (ma.data == mb.data ||
            std::memcmp(ma.data, mb.data, mask_side * mask_side * sizeof(float)) != 0)
        {
          return false;
        }
      }
    }
  }
  return true;
}

/* SEP10D3B: certify real local material references on detached candidate
 * Mesh IDs. Never insert into the live Main or touch the original Mesh.
 * Only direct Mesh material slots are admitted; other ID links and
 * special real-user/linked-ID accounting are deliberately refused. */
static bool mesh_separate_material_reference_probe(Main &main,
                                                    const Mesh &source,
                                                    Mesh &first,
                                                    Mesh &second)
{
  if (source.totcol <= 0 || source.totcol > 64 || !source.mat ||
      first.totcol != source.totcol || second.totcol != source.totcol ||
      !first.mat || !second.mat || first.mat == second.mat ||
      first.mat == source.mat || second.mat == source.mat)
  {
    return false;
  }
  std::unordered_map<Material *, int> multiplicity;
  for (int i = 0; i < source.totcol; i++) {
    Material *material = source.mat[i];
    if (first.mat[i] != material || second.mat[i] != material) return false;
    if (!material) continue;
    bool in_main = false;
    for (const Material &candidate : main.materials) {
      if (&candidate == material) {
        in_main = true;
        break;
      }
    }
    if (!in_main || material->id.lib || material->id.override_library ||
        (material->id.tag & (ID_TAG_NO_MAIN | ID_TAG_NO_USER_REFCOUNT |
                             ID_TAG_EXTRAUSER | ID_TAG_EXTRAUSER_SET)) ||
        material->id.us < 0 || material->id.us > 1000000000)
    {
      return false;
    }
    multiplicity[material]++;
  }
  if (multiplicity.empty()) return false;
  const auto only_material_slots = [](Mesh &part) {
    if (!(part.id.tag & ID_TAG_NO_MAIN) || !(part.id.tag & ID_TAG_NO_USER_REFCOUNT) ||
        part.id.lib || part.id.override_library || part.key || part.adt ||
        part.runtime->edit_mesh || part.runtime->mesh_eval)
    {
      return false;
    }
    struct Walk {
      Mesh &part;
      int seen = 0;
      bool valid = true;
    } walk{part};
    BKE_library_foreach_ID_link(nullptr, &part.id,
                                [](LibraryIDLinkCallbackData *data) {
                                  auto &w = *static_cast<Walk *>(data->user_data);
                                  if (!*data->id_pointer) return IDWALK_RET_NOP;
                                  for (int i = 0; i < w.part.totcol; i++) {
                                    if (static_cast<const void *>(data->id_pointer) ==
                                        static_cast<const void *>(&w.part.mat[i]) &&
                                        w.part.mat[i] && *data->id_pointer == &w.part.mat[i]->id)
                                    {
                                      w.seen++;
                                      return IDWALK_RET_NOP;
                                    }
                                  }
                                  w.valid = false;
                                  return IDWALK_RET_STOP_ITER;
                                }, &walk, IDWALK_READONLY);
    int expected = 0;
    for (int i = 0; i < part.totcol; i++) expected += part.mat[i] != nullptr;
    return walk.valid && walk.seen == expected;
  };
  if (!only_material_slots(first) || !only_material_slots(second)) return false;

  struct MaterialWitness {
    Material *material;
    int users;
    int tag;
    int multiplicity;
  };
  std::vector<MaterialWitness> witnesses;
  witnesses.reserve(multiplicity.size());
  for (const auto &[material, count] : multiplicity) {
    witnesses.push_back({material, material->id.us, material->id.tag, count});
  }
  const auto matches = [&](int factor) {
    for (const MaterialWitness &w : witnesses) {
      if (w.material->id.us != w.users + factor * w.multiplicity ||
          w.material->id.tag != w.tag)
      {
        return false;
      }
    }
    for (int i = 0; i < source.totcol; i++) {
      if (first.mat[i] != source.mat[i] || second.mat[i] != source.mat[i]) return false;
    }
    return true;
  };
  struct Rollback {
    Main &main;
    Mesh &first, &second;
    void undo()
    {
      BKE_libblock_management_usercounts_clear(&main, &second);
      BKE_libblock_management_usercounts_clear(&main, &first);
    }
    ~Rollback() { undo(); }
  } rollback{main, first, second};
  int fault = 0;
  if (const char *flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_MATERIAL_FAIL_AFTER")) {
    if ((flag[0] != '1' && flag[0] != '2') || flag[1] != '\0') return false;
    fault = flag[0] - '0';
  }
  const auto restored = [&]() {
    return matches(0) && (first.id.tag & ID_TAG_NO_MAIN) &&
           (second.id.tag & ID_TAG_NO_MAIN) &&
           (first.id.tag & ID_TAG_NO_USER_REFCOUNT) &&
           (second.id.tag & ID_TAG_NO_USER_REFCOUNT);
  };
  const auto fail_at = [&](int step) {
    if (fault != step) return false;
    rollback.undo();
    if (restored()) {
      std::fprintf(stderr, "[BSE_SEPARATE] material_refs_fault_after=%d rollback=1 publish=0\n", step);
    }
    return true;
  };
  BKE_libblock_management_usercounts_set(&main, &first);
  if (!matches(1) || (first.id.tag & ID_TAG_NO_USER_REFCOUNT) || fail_at(1)) return false;
  BKE_libblock_management_usercounts_set(&main, &second);
  if (!matches(2) || (second.id.tag & ID_TAG_NO_USER_REFCOUNT) || fail_at(2)) return false;
  rollback.undo();
  if (!restored()) return false;
  std::fprintf(stderr, "[BSE_SEPARATE] material_refs=2 material_refs_rollback=1 publish=0\n");
  return true;
}

/* SEP10D3C: validate material assignments against the live Edit Mesh,
 * not the possibly stale source Mesh face attributes. Then rehearse the
 * one additional Object's exact raw slots (including inactive pointers)
 * and its native outgoing reference counts. No Main insertion. */
static bool mesh_separate_object_material_probe(Main &main,
                                                const Object &source_object,
                                                const Mesh &source,
                                                BMesh &live,
                                                BMesh &remaining,
                                                Mesh &first,
                                                Mesh &second)
{
  using namespace bke::multires_layers;
  const int slots = source.totcol;
  if (source_object.data != &source.id || source_object.type != OB_MESH ||
      slots <= 0 || slots > 64 || source_object.totcol != slots ||
      first.totcol != slots || second.totcol != slots ||
      !source_object.mat || !source_object.matbits || !source.mat ||
      !first.mat || !second.mat ||
      MEM_allocN_len(source_object.mat) < size_t(slots) * sizeof(Material *) ||
      MEM_allocN_len(source_object.matbits) < size_t(slots) ||
      source_object.actcol < 0 || source_object.actcol > slots)
  {
    return false;
  }
  /* Use each stable corner exactly once across both children. Checking
   * only a representative corner could miss a mixed or duplicated face. */
  std::unordered_map<int, int> expected;
  expected.reserve(live.totloop);
  const auto visit_bmesh = [&](BMesh &bm, auto &&visit) {
    const int offset = CustomData_get_offset_named(&bm.ldata, CD_PROP_INT32, corner_id_attribute);
    if (offset < 0) return false;
    BMIter iter;
    BMFace *face;
    BM_ITER_MESH (face, &iter, &bm, BM_FACES_OF_MESH) {
      if (face->mat_nr < 0 || face->mat_nr >= slots) return false;
      BMLoop *loop = BM_FACE_FIRST_LOOP(face);
      BMLoop *start = loop;
      do {
        const int id = BM_ELEM_CD_GET_INT(loop, offset);
        if (id <= 0 || !visit(id, int(face->mat_nr))) return false;
      } while ((loop = loop->next) != start);
    }
    return true;
  };
  if (!visit_bmesh(live, [&](int id, int mat) { return expected.emplace(id, mat).second; }) ||
      expected.size() != size_t(live.totloop))
  {
    return false;
  }
  std::unordered_map<int, int> retained;
  retained.reserve(first.corners_num);
  const auto check_mesh = [&](const Mesh &part, bool keep) {
    const auto ids = part.attributes().lookup<int>(corner_id_attribute, bke::AttrDomain::Corner);
    const auto mats = part.attributes().lookup<int>("material_index", bke::AttrDomain::Face);
    if (!ids || ids.varray.size() != part.corners_num ||
        (mats && mats.varray.size() != part.faces_num))
    {
      return false;
    }
    const OffsetIndices faces = part.faces();
    for (const int f : faces.index_range()) {
      const int mat = mats ? mats.varray[f] : 0;
      if (mat < 0 || mat >= slots) return false;
      for (const int c : faces[f]) {
        const int id = ids.varray[c];
        const auto found = expected.find(id);
        if (found == expected.end() || found->second != mat) return false;
        if (keep && !retained.emplace(id, mat).second) return false;
        expected.erase(found);
      }
    }
    return true;
  };
  if (!check_mesh(first, true) || !check_mesh(second, false) || !expected.empty() ||
      !visit_bmesh(remaining, [&](int id, int mat) {
        const auto found = retained.find(id);
        if (found == retained.end() || found->second != mat) return false;
        retained.erase(found);
        return true;
      }) || !retained.empty())
  {
    return false;
  }
  std::unordered_map<Material *, int> multiplicity;
  bool has_override = false;
  for (int i = 0; i < slots; i++) {
    if (source_object.matbits[i] != 0 && source_object.matbits[i] != 1) return false;
    has_override |= source_object.matbits[i] != 0;
    Material *material = source_object.mat[i];
    if (!material) continue;
    bool in_main = false;
    for (const Material &candidate : main.materials) {
      if (&candidate == material) { in_main = true; break; }
    }
    if (!in_main || material->id.lib || material->id.override_library ||
        (material->id.tag & (ID_TAG_NO_MAIN | ID_TAG_NO_USER_REFCOUNT |
                             ID_TAG_EXTRAUSER | ID_TAG_EXTRAUSER_SET)) ||
        material->id.us < 0 || material->id.us > 1000000000)
    {
      return false;
    }
    multiplicity[material]++;
  }
  if (!has_override || multiplicity.empty()) return false;
  struct Witness {
    Material *material;
    int users;
    int tag;
    int count;
  };
  std::vector<Witness> witnesses;
  witnesses.reserve(multiplicity.size());
  for (const auto &[material, count] : multiplicity) {
    witnesses.push_back({material, material->id.us, material->id.tag, count});
  }
  const auto free_object = [](Object *object) { BKE_id_free(nullptr, object); };
  std::unique_ptr<Object, decltype(free_object)> child(
      BKE_id_new_nomain<Object>("SEP10 material child"), free_object);
  if (!child || !(child->id.tag & ID_TAG_NO_MAIN) ||
      !(child->id.tag & ID_TAG_NO_USER_REFCOUNT) || child->mat || child->matbits ||
      !(second.id.tag & ID_TAG_NO_MAIN) || !(second.id.tag & ID_TAG_NO_USER_REFCOUNT) ||
      (second.id.tag & (ID_TAG_EXTRAUSER | ID_TAG_EXTRAUSER_SET)))
  {
    return false;
  }
  child->type = OB_MESH;
  child->data = &second.id;
  child->mat = MEM_new_array_zeroed<Material *>(slots, __func__);
  child->matbits = MEM_new_array_zeroed<char>(slots, __func__);
  std::copy_n(source_object.mat, slots, child->mat);
  std::copy_n(source_object.matbits, slots, child->matbits);
  child->totcol = slots;
  child->actcol = source_object.actcol;
  /* New Object must own only the expected outgoing ID links. */
  struct Walk {
    Object &child;
    int links = 0;
    bool valid = true;
  } walk{*child};
  BKE_library_foreach_ID_link(nullptr, &child->id,
                              [](LibraryIDLinkCallbackData *data) {
                                auto &w = *static_cast<Walk *>(data->user_data);
                                if (!*data->id_pointer) return IDWALK_RET_NOP;
                                if (data->id_pointer == &w.child.data) {
                                  w.links++;
                                  return IDWALK_RET_NOP;
                                }
                                for (int i = 0; i < w.child.totcol; i++) {
                                  if (static_cast<const void *>(data->id_pointer) ==
                                      static_cast<const void *>(&w.child.mat[i]))
                                  {
                                    w.links++;
                                    return IDWALK_RET_NOP;
                                  }
                                }
                                w.valid = false;
                                return IDWALK_RET_STOP_ITER;
                              }, &walk, IDWALK_READONLY);
  int expected_links = 1;
  for (int i = 0; i < slots; i++) expected_links += child->mat[i] != nullptr;
  if (!walk.valid || walk.links != expected_links) return false;
  const int mesh_users = second.id.us;
  const int mesh_tag = second.id.tag;
  const auto matches = [&](int factor) {
    if (second.id.us != mesh_users + factor || second.id.tag != mesh_tag ||
        child->data != &second.id || child->totcol != slots ||
        child->actcol != source_object.actcol ||
        child->mat == source_object.mat || child->matbits == source_object.matbits)
    {
      return false;
    }
    for (const Witness &w : witnesses) {
      if (w.material->id.us != w.users + factor * w.count || w.material->id.tag != w.tag) {
        return false;
      }
    }
    for (int i = 0; i < slots; i++) {
      if (child->mat[i] != source_object.mat[i] || child->matbits[i] != source_object.matbits[i]) {
        return false;
      }
      Material *effective = source_object.matbits[i] ? source_object.mat[i] : source.mat[i];
      /* Native accessor may normalize totcol; call only on the private Object. */
      if (BKE_object_material_get(child.get(), i + 1) != effective) return false;
    }
    return child->totcol == slots;
  };
  struct Rollback {
    Main &main;
    Object &child;
    void undo() { BKE_libblock_management_usercounts_clear(&main, &child); }
    ~Rollback() { undo(); }
  } rollback{main, *child};
  const char *fault = BLI_getenv("BLENDER_MULTIRES_SEPARATE_OBJECT_MATERIAL_FAIL");
  if (fault && (fault[0] != '1' || fault[1] != '\0')) return false;
  if (!matches(0)) return false;
  BKE_libblock_management_usercounts_set(&main, child.get());
  if (!matches(1) || (child->id.tag & ID_TAG_NO_USER_REFCOUNT)) return false;
  rollback.undo();
  if (!matches(0) || !(child->id.tag & ID_TAG_NO_USER_REFCOUNT)) return false;
  if (fault) {
    std::fprintf(stderr, "[BSE_SEPARATE] object_material_fault=1 rollback=1 publish=0\n");
    return false;
  }
  std::fprintf(stderr, "[BSE_SEPARATE] face_materials=2 object_material_slots=1 rollback=1 publish=0\n");
  return true;
}

/* SEP10D4A: reversible geometry-only owner exchange. This helper requires
 * exclusive access to both meshes and NO cache/evaluation consumers until
 * rollback or explicit cache retirement. It deliberately does not exchange
 * the ID, materials, animation, shape keys, texcomesh, or MeshRuntime.
 * The face-offset sharing owner must travel with the face-offset pointer.
 * This is exercised only in an isolated Main below, never on a live ID. */
static void mesh_separate_exchange_geometry_owners(Mesh &a, Mesh &b)
{
  using std::swap;
  swap(a.verts_num, b.verts_num);
  swap(a.edges_num, b.edges_num);
  swap(a.faces_num, b.faces_num);
  swap(a.corners_num, b.corners_num);
  swap(a.face_offset_indices, b.face_offset_indices);
  swap(a.runtime->face_offsets_sharing_info, b.runtime->face_offsets_sharing_info);
  swap(a.attribute_storage.runtime, b.attribute_storage.runtime);
  swap(a.vert_data, b.vert_data);
  swap(a.edge_data, b.edge_data);
  swap(a.face_data, b.face_data);
  swap(a.corner_data, b.corner_data);
  swap(a.mselect, b.mselect);
  swap(a.totselect, b.totselect);
  swap(a.act_face, b.act_face);
  swap(a.vertex_group_names, b.vertex_group_names);
  swap(a.vertex_group_active_index, b.vertex_group_active_index);
  swap(a.attributes_active_index, b.attributes_active_index);
  swap(a.active_color_attribute, b.active_color_attribute);
  swap(a.default_color_attribute, b.default_color_attribute);
  swap(a.active_uv_map_attribute, b.active_uv_map_attribute);
  swap(a.default_uv_map_attribute, b.default_uv_map_attribute);
  swap(a.stencil_uv_map_attribute, b.stencil_uv_map_attribute);
  swap(a.clone_uv_map_attribute, b.clone_uv_map_attribute);
}

static bool mesh_separate_stable_identity_probe(Mesh &candidate, Mesh *source_snapshot)
{
  const auto admitted = [](const Mesh &part) {
    return part.runtime && !part.runtime->edit_mesh && !part.runtime->mesh_eval &&
           !part.runtime->subdiv_ccg && !part.runtime->batch_cache &&
           !part.attribute_storage.dna_attributes && part.attribute_storage.dna_attributes_num == 0 &&
           !part.fdata_legacy.layers && part.totface_legacy == 0 &&
           !part.vert_data.external && !part.edge_data.external &&
           !part.face_data.external && !part.corner_data.external &&
           !part.vert_data.pool && !part.edge_data.pool && !part.face_data.pool &&
           !part.corner_data.pool;
  };
  if (!admitted(candidate) || !(candidate.id.tag & ID_TAG_NO_MAIN) ||
      !(candidate.id.tag & ID_TAG_NO_USER_REFCOUNT) || candidate.corners_num <= 0 ||
      candidate.key || candidate.adt)
  {
    return false;
  }
  std::unique_ptr<Main, decltype(&BKE_main_free)> sandbox(BKE_main_new(), BKE_main_free);
  if (!sandbox) return false;
  Mesh *original = BKE_id_new<Mesh>(sandbox.get(), "SEP10 stable Mesh");
  Object *object = BKE_id_new<Object>(sandbox.get(), "SEP10 stable Object");
  Material *material = BKE_id_new<Material>(sandbox.get(), "SEP10 stable Material");
  Collection *collection = BKE_collection_add(sandbox.get(), nullptr, "SEP10 stable Collection");
  if (!original || !object || !material || !collection || !admitted(*original)) return false;
  original->mat = MEM_new_array_zeroed<Material *>(1, __func__);
  original->mat[0] = material;
  original->totcol = 1;
  id_us_plus(&material->id);
  object->type = OB_MESH;
  object->data = &original->id;
  id_us_plus(&original->id);
  if (!BKE_collection_object_add_notest(sandbox.get(), collection, object)) return false;
  IDProperty *properties = IDP_EnsureProperties(&original->id);
  IDProperty *object_properties = IDP_EnsureProperties(&object->id);
  if (!properties || !object_properties ||
      !IDP_AddToGroup(properties, IDP_NewInt(17, "stable_mesh")) ||
      !IDP_AddToGroup(object_properties, IDP_NewInt(23, "stable_object")))
  {
    return false;
  }
  const ID mesh_id = original->id;
  const ID object_id = object->id;
  Material **const material_slots = original->mat;
  const int material_users = material->id.us;
  const auto *const original_runtime = original->runtime;
  const auto *const candidate_runtime = candidate.runtime;
  Material **const candidate_slots = candidate.mat;
  const int candidate_slot_count = candidate.totcol;
  const ID candidate_id = candidate.id;
  const auto identity_matches = [](const ID &now, const ID &old) {
    return now.session_uid == old.session_uid && now.us == old.us &&
           now.tag == old.tag && now.flag == old.flag && now.lib == old.lib &&
           now.properties == old.properties && now.system_properties == old.system_properties &&
           now.recalc == old.recalc && now.prev == old.prev && now.next == old.next &&
           std::strcmp(now.name, old.name) == 0;
  };
  const auto identity = [&]() {
    return identity_matches(original->id, mesh_id) && identity_matches(object->id, object_id) &&
           identity_matches(candidate.id, candidate_id) &&
           object->data == &original->id && original->runtime == original_runtime &&
           candidate.runtime == candidate_runtime && original->mat == material_slots &&
           original->totcol == 1 && original->mat[0] == material &&
           candidate.mat == candidate_slots && candidate.totcol == candidate_slot_count &&
           material->id.us == material_users &&
           BKE_collection_has_object(collection, object) &&
           sandbox->meshes.count() == 1 && sandbox->objects.count() == 1;
  };
  struct GeometryWitness {
    int verts, edges, faces, corners, selected, active_face;
    const void *offsets, *offset_sharing, *attributes;
    const void *vertex_data, *edge_data, *face_data, *corner_data;
    const void *base, *mask, *selection;
    const void *group_first, *group_last;
    int group_active, attribute_active;
    const char *active_color, *default_color, *active_uv, *default_uv, *stencil_uv, *clone_uv;
    bool operator==(const GeometryWitness &) const = default;
  };
  const auto witness = [](const Mesh &part) {
    return GeometryWitness{part.verts_num, part.edges_num, part.faces_num, part.corners_num,
                           part.totselect, part.act_face, part.face_offset_indices,
                           part.runtime->face_offsets_sharing_info, part.attribute_storage.runtime,
                           part.vert_data.layers, part.edge_data.layers, part.face_data.layers,
                           part.corner_data.layers,
                           CustomData_get_layer(&part.corner_data, CD_MDISPS),
                           CustomData_get_layer(&part.corner_data, CD_GRID_PAINT_MASK), part.mselect,
                           part.vertex_group_names.first, part.vertex_group_names.last,
                           part.vertex_group_active_index, part.attributes_active_index,
                           part.active_color_attribute, part.default_color_attribute,
                           part.active_uv_map_attribute, part.default_uv_map_attribute,
                           part.stencil_uv_map_attribute, part.clone_uv_map_attribute};
  };
  struct Exchange {
    Mesh &original, &candidate;
    bool exchanged = false;
    void apply()
    {
      mesh_separate_exchange_geometry_owners(original, candidate);
      exchanged = true;
    }
    void rollback()
    {
      if (exchanged) {
        mesh_separate_exchange_geometry_owners(original, candidate);
        exchanged = false;
      }
    }
    ~Exchange() { rollback(); }
  };
  const GeometryWitness empty = witness(*original);
  const GeometryWitness incoming = witness(candidate);
  /* SEP10D4B: reuse the already allocated private pre-partition snapshot.
   * Neither its runtime nor the candidate runtime may be evaluated while
   * their geometry is borrowed by the isolated original. Both are restored
   * before the diagnostic returns, even on a failed cache check. */
  std::optional<Exchange> seed;
  if (source_snapshot) {
    if (source_snapshot == &candidate || !admitted(*source_snapshot) ||
        !(source_snapshot->id.tag & ID_TAG_NO_MAIN) ||
        !(source_snapshot->id.tag & ID_TAG_NO_USER_REFCOUNT) ||
        source_snapshot->key || source_snapshot->adt ||
        source_snapshot->corners_num <= candidate.corners_num ||
        source_snapshot->faces_num <= candidate.faces_num)
    {
      return false;
    }
  }
  const GeometryWitness full = source_snapshot ? witness(*source_snapshot) : empty;
  const auto valid_triangle_cache = [](const Mesh &part) {
    const auto triangles = part.corner_tris();
    const auto triangle_faces = part.corner_tri_faces();
    if (triangles.size() != int64_t(part.corners_num) - 2 * int64_t(part.faces_num) ||
        triangle_faces.size() != triangles.size())
    {
      return false;
    }
    const OffsetIndices faces = part.faces();
    for (const int64_t i : triangles.index_range()) {
      const int f = triangle_faces[i];
      if (f < 0 || f >= part.faces_num) return false;
      const IndexRange face = faces[f];
      const int3 tri = triangles[i];
      if (!face.contains(tri[0]) || !face.contains(tri[1]) || !face.contains(tri[2]) ||
          tri[0] == tri[1] || tri[0] == tri[2] || tri[1] == tri[2])
      {
        return false;
      }
    }
    return true;
  };
  if (source_snapshot) {
    seed.emplace(Exchange{*original, *source_snapshot});
    seed->apply();
    if (!identity() || !(witness(*original) == full) || !(witness(*source_snapshot) == empty)) {
      return false;
    }
    /* Only the isolated original has cache readers. Seed a full-topology
     * triangulation cache before replacing it with the partition. */
    original->tag_topology_changed();
    if (!valid_triangle_cache(*original)) return false;
  }
  const GeometryWitness before = witness(*original);
  Exchange exchange{*original, candidate};
  const char *fault = BLI_getenv("BLENDER_MULTIRES_SEPARATE_IDENTITY_FAIL");
  if (fault && (fault[0] != '1' || fault[1] != '\0')) return false;
  exchange.apply();
  if (!identity() || !(witness(*original) == incoming) || !(witness(candidate) == before)) {
    return false;
  }
  if (source_snapshot) {
    original->tag_topology_changed();
    if (!valid_triangle_cache(*original)) return false;
  }
  exchange.rollback();
  if (!identity() || !(witness(*original) == before) || !(witness(candidate) == incoming)) {
    return false;
  }
  if (source_snapshot) {
    original->tag_topology_changed();
    if (!valid_triangle_cache(*original)) return false;
    seed->rollback();
    original->tag_topology_changed();
    if (!identity() || !(witness(*original) == empty) ||
        !(witness(*source_snapshot) == full) || !(witness(candidate) == incoming))
    {
      return false;
    }
    std::fprintf(stderr, "[BSE_SEPARATE] nonempty_identity_exchange=1 isolated_triangulation_rebuild=3 rollback=1 publish=0\n");
  }
  if (fault) {
    std::fprintf(stderr, "[BSE_SEPARATE] stable_identity_fault=1 rollback=1 publish=0\n");
    return false;
  }
  std::fprintf(stderr, "[BSE_SEPARATE] stable_identity=1 geometry_owner_exchange=1 rollback=1 publish=0\n");
  return true;
}

/* SEP10D2: exercise real Main insertion and collection linkage on the
 * actual two detached candidate Mesh IDs, in a non-global Main containing
 * no scenes. Admit no references outside that Main. This is a rollback
 * rehearsal, not publication in the user's scene. Candidate modifiers and
 * the Edit Mesh stay privately owned by the outer transaction. */
static bool mesh_separate_isolated_main_probe(Mesh &first, Mesh &second)
{
  const auto no_external_links = [](Mesh &mesh) {
    if (!(mesh.id.tag & ID_TAG_NO_MAIN) || !(mesh.id.tag & ID_TAG_NO_USER_REFCOUNT) ||
        mesh.id.lib || mesh.id.override_library || mesh.key || mesh.adt ||
        mesh.runtime->edit_mesh || mesh.runtime->mesh_eval)
    {
      return false;
    }
    bool valid = true;
    BKE_library_foreach_ID_link(nullptr, &mesh.id,
                                [](LibraryIDLinkCallbackData *data) {
                                  if (*data->id_pointer) {
                                    *static_cast<bool *>(data->user_data) = false;
                                  }
                                  return IDWALK_RET_NOP;
                                }, &valid, IDWALK_READONLY);
    return valid;
  };
  if (&first == &second || !no_external_links(first) || !no_external_links(second)) return false;
  int fault = 0;
  if (const char *flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_MAIN_FAIL_AFTER")) {
    if (flag[0] < '1' || flag[0] > '6' || flag[1] != '\0') return false;
    fault = flag[0] - '0';
  }
  std::unique_ptr<Main, decltype(&BKE_main_free)> sandbox(BKE_main_new(), BKE_main_free);
  if (!sandbox) return false;
  Collection *collection = BKE_collection_add(sandbox.get(), nullptr, "SEP10 private collection");
  if (!collection) return false;
  const auto free_object = [](Object *object) { BKE_id_free(nullptr, object); };
  std::unique_ptr<Object, decltype(free_object)> a(BKE_id_new_nomain<Object>("SEP10 child"), free_object);
  std::unique_ptr<Object, decltype(free_object)> b(BKE_id_new_nomain<Object>("SEP10 child"), free_object);
  if (!a || !b) return false;
  a->type = b->type = OB_MESH;
  a->data = &first.id;
  b->data = &second.id;
  const int first_users = first.id.us, second_users = second.id.us;
  const int a_users = a->id.us, b_users = b->id.us;

  struct MainRollback {
    Main &main;
    Collection &collection;
    Object &a, &b;
    Mesh &first, &second;
    bool clean = true;
    bool finished = false;
    void remove_object(Object &object)
    {
      if (BKE_collection_has_object(&collection, &object)) {
        clean &= BKE_collection_object_remove(&main, &collection, &object, false);
      }
      if (!(object.id.tag & ID_TAG_NO_MAIN)) {
        BKE_libblock_management_main_remove(&main, &object);
      }
      /* Must happen AFTER removal: native usercounts_clear refuses Main IDs. */
      BKE_libblock_management_usercounts_clear(&main, &object);
    }
    void remove_mesh(Mesh &mesh)
    {
      if (!(mesh.id.tag & ID_TAG_NO_MAIN)) {
        BKE_libblock_management_main_remove(&main, &mesh);
      }
      BKE_libblock_management_usercounts_clear(&main, &mesh);
    }
    void rollback()
    {
      if (finished) return;
      remove_object(b);
      remove_object(a);
      remove_mesh(second);
      remove_mesh(first);
      finished = true;
    }
    ~MainRollback() { rollback(); }
  } undo{*sandbox, *collection, *a, *b, first, second};

  const auto restored = [&]() {
    return undo.clean && sandbox->objects.is_empty() && sandbox->meshes.is_empty() &&
           !BKE_collection_has_object(collection, a.get()) &&
           !BKE_collection_has_object(collection, b.get()) &&
           first.id.us == first_users && second.id.us == second_users &&
           a->id.us == a_users && b->id.us == b_users &&
           (first.id.tag & ID_TAG_NO_MAIN) && (first.id.tag & ID_TAG_NO_USER_REFCOUNT) &&
           (second.id.tag & ID_TAG_NO_MAIN) && (second.id.tag & ID_TAG_NO_USER_REFCOUNT) &&
           (a->id.tag & ID_TAG_NO_MAIN) && (a->id.tag & ID_TAG_NO_USER_REFCOUNT) &&
           (b->id.tag & ID_TAG_NO_MAIN) && (b->id.tag & ID_TAG_NO_USER_REFCOUNT);
  };
  const auto fail_at = [&](const int step) {
    if (fault != step) return false;
    undo.rollback();
    if (restored()) {
      std::fprintf(stderr, "[BSE_SEPARATE] isolated_main_fault_after=%d rollback=1 publish=0\n", step);
    }
    return true;
  };
  const auto admitted = [](const ID &id) {
    return !(id.tag & (ID_TAG_NO_MAIN | ID_TAG_NO_USER_REFCOUNT)) && !id.lib;
  };
  BKE_libblock_management_main_add(sandbox.get(), &first);
  if (!admitted(first.id) || fail_at(1)) return false;
  BKE_libblock_management_main_add(sandbox.get(), &second);
  if (!admitted(second.id) || fail_at(2)) return false;
  BKE_libblock_management_main_add(sandbox.get(), a.get());
  if (!admitted(a->id) || first.id.us != first_users + 1 || fail_at(3)) return false;
  BKE_libblock_management_main_add(sandbox.get(), b.get());
  if (!admitted(b->id) || second.id.us != second_users + 1 || fail_at(4)) return false;
  if (!BKE_collection_object_add_notest(sandbox.get(), collection, a.get()) ||
      a->id.us != a_users + 1 || fail_at(5)) return false;
  if (!BKE_collection_object_add_notest(sandbox.get(), collection, b.get()) ||
      b->id.us != b_users + 1 || fail_at(6)) return false;
  if (sandbox->objects.count() != 2 || sandbox->meshes.count() != 2 ||
      std::strcmp(a->id.name, b->id.name) == 0 ||
      !BKE_collection_has_object(collection, a.get()) ||
      !BKE_collection_has_object(collection, b.get()) ||
      a->data != &first.id || b->data != &second.id)
  {
    return false;
  }
  undo.rollback();
  if (!restored()) return false;
  std::fprintf(stderr, "[BSE_SEPARATE] isolated_main_link=2 isolated_main_rollback=1 publish=0\n");
  return true;
}

/* SEP10D4C–E: single reversible transaction in a scene-free Main.
 * The actual candidate Mesh and modifier allocations are used, not a
 * second dense clone. The source snapshot seeds the stable original.
 * The original live Object, Mesh, modifier and edit wrapper are never
 * mutated. This is a rollback rehearsal, NOT a live Separate operator,
 * depsgraph synchronization boundary or Blender Undo implementation. */
/* SEP10J1: native cache witness on privately owned MDATA meshes only.
 * A compact regression digest is not a proof of reader retirement or an
 * authority token. The actual live Main and its evaluated views must never
 * be passed to these helpers. No high-resolution page is copied. */
struct SeparatePrivateCacheWitness {
  uint64_t digest = 14695981039346656037ull;
  int verts = 0, faces = 0, corners = 0, triangles = 0;
  bool operator==(const SeparatePrivateCacheWitness &) const = default;
};

static bool mesh_separate_private_cache_admitted(const Mesh &mesh)
{
  const auto &rt = *mesh.runtime;
  return rt.wrapper_type == ME_WRAPPER_TYPE_MDATA && !rt.edit_mesh &&
         !rt.mesh_eval && !rt.subdiv_ccg && !rt.subsurf_runtime_data &&
         !rt.batch_cache && !rt.edit_data && !rt.corner_tris_cache.frozen;
}

static bool mesh_separate_private_cache_witness(const Mesh &mesh, SeparatePrivateCacheWitness &out)
{
  if (!mesh.runtime || !mesh_separate_private_cache_admitted(mesh) ||
      mesh.verts_num <= 0 || mesh.faces_num <= 0 || mesh.corners_num <= 0)
  {
    return false;
  }
  out = {};
  out.verts = mesh.verts_num;
  out.faces = mesh.faces_num;
  out.corners = mesh.corners_num;
  const auto mix = [&](const auto &value) {
    const auto *p = reinterpret_cast<const unsigned char *>(&value);
    for (size_t i = 0; i < sizeof(value); i++) {
      out.digest = (out.digest ^ p[i]) * 1099511628211ull;
    }
  };
  const auto mix_vector = [&](const float3 &v) {
    for (int axis = 0; axis < 3; axis++) {
      if (!std::isfinite(v[axis])) return false;
      mix(v[axis]);
    }
    return true;
  };
  const auto triangles = mesh.corner_tris();
  const auto tri_faces = mesh.corner_tri_faces();
  const auto corner_faces = mesh.corner_to_face_map();
  const auto faces = mesh.faces();
  if (triangles.size() != int64_t(mesh.corners_num) - 2 * int64_t(mesh.faces_num) ||
      tri_faces.size() != triangles.size() || corner_faces.size() != mesh.corners_num)
  {
    return false;
  }
  out.triangles = int(triangles.size());
  for (const int f : faces.index_range()) {
    for (const int corner : faces[f]) {
      if (corner_faces[corner] != f) return false;
      mix(corner_faces[corner]);
    }
  }
  for (const int64_t i : triangles.index_range()) {
    const int f = tri_faces[i];
    if (f < 0 || f >= mesh.faces_num) return false;
    const int3 tri = triangles[i];
    const IndexRange face = faces[f];
    if (!face.contains(tri[0]) || !face.contains(tri[1]) || !face.contains(tri[2]) ||
        tri[0] == tri[1] || tri[0] == tri[2] || tri[1] == tri[2])
    {
      return false;
    }
    mix(f);
    for (int axis = 0; axis < 3; axis++) mix(tri[axis]);
  }
  const auto vn = mesh.vert_normals();
  const auto fn = mesh.face_normals();
  if (vn.size() != mesh.verts_num || fn.size() != mesh.faces_num) return false;
  for (const float3 &n : vn) if (!mix_vector(n)) return false;
  for (const float3 &n : fn) if (!mix_vector(n)) return false;
  const auto bounds = mesh.bounds_min_max();
  if (!bounds || !mix_vector(bounds->min) || !mix_vector(bounds->max)) return false;
  const auto max_material = mesh.material_index_max();
  if (!max_material) return false;
  mix(*max_material);
  for (const int material : mesh.material_indices_used()) mix(material);
  /* BVH result is scoped to this call. No tree/span escapes into a journal
   * that could subsequently exchange or invalidate its owning mesh. */
  const auto bvh = mesh.bvh_corner_tris();
  if (!bvh.tree || BLI_bvhtree_get_len(bvh.tree) != out.triangles) return false;
  float lo[3], hi[3];
  BLI_bvhtree_get_bounding_box(bvh.tree, lo, hi);
  for (int axis = 0; axis < 3; axis++) {
    if (!std::isfinite(lo[axis]) || !std::isfinite(hi[axis]) || lo[axis] > hi[axis]) {
      return false;
    }
    mix(lo[axis]);
    mix(hi[axis]);
  }
  return true;
}

static bool mesh_separate_private_retire_cache(Mesh &mesh)
{
  if (!mesh.runtime || !mesh_separate_private_cache_admitted(mesh)) return false;
  BKE_mesh_runtime_clear_cache(&mesh);
  const auto &rt = *mesh.runtime;
  return mesh_separate_private_cache_admitted(mesh) &&
         !rt.corner_tris_cache.data.is_cached() && !rt.corner_tri_faces_cache.is_cached() &&
         !rt.corner_to_face_map_cache.is_cached() && !rt.bounds_cache.is_cached() &&
         !rt.vert_normals_cache.is_cached() && !rt.face_normals_cache.is_cached() &&
         !rt.bvh_cache_corner_tris.is_cached() && !rt.max_material_index.is_cached() &&
         !rt.used_material_indices.is_cached();
}

/* SEP13E2: construct a real, stitched CCG on a private candidate, then
 * retire it through the native Mesh runtime cache path BEFORE moving any
 * geometry or modifier owners. The strong State reference owns observation
 * metadata only, never the CCG. No live reader is invalidated here. */
static bool mesh_separate_private_ccg_retire(
    Mesh &mesh,
    const MultiresModifierData &mmd,
    const char *phase,
    std::vector<uint32_t> &words,
    const std::vector<uint32_t> *expected = nullptr)
try
{
  using namespace bke::subdiv;
  using namespace bke::multires_layers;
  if (!G.background || !mesh.runtime || !mesh_separate_private_cache_admitted(mesh) ||
      !correction_stage_present(mmd) || mmd.totlvl != 3 || mesh.corners_num <= 0 ||
      mesh.corners_num > 32 || mmd.sculpt_displacement_enabled ||
      mmd.sculpt_shrinkwrap_enabled ||
      !bke::multires_journal::native_lifetime_probe_enabled()) return false;
  const auto faces = mesh.faces();
  for (const int face : faces.index_range()) {
    if (faces[face].size() != 4) return false;
  }
  const auto inventory = inspect_storage(mmd, mesh, true);
  if (inventory.rejected || inventory.binding != bke::multires_owner::Binding::Matched)
    return false;
  Settings settings{};
  BKE_multires_subdiv_settings_init(&settings, &mmd);
  std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)> subdiv(
      new_from_mesh(&settings, &mesh), bke::subdiv::free);
  if (!subdiv) return false;
  displacement_attach_from_multires(subdiv.get(), &mesh, &mmd);
  if (!subdiv->displacement_evaluator ||
      !displacement_bind_staged_corrections(*subdiv, mesh, mmd) ||
      !eval_begin_from_mesh(subdiv.get(), &mesh, SUBDIV_EVALUATOR_TYPE_CPU))
    return false;
  SubdivToCCGSettings ccg_settings{};
  ccg_settings.resolution = 9;
  ccg_settings.need_normal = true;
  auto ccg = BKE_subdiv_to_ccg(*subdiv.release(), ccg_settings, mesh, nullptr, false);
  const int samples = mesh.corners_num * 25;
  if (!ccg || ccg->positions.size() != samples || ccg->normals.size() != samples)
    return false;
  const auto state = ccg->sculpt_lifetime_witness.observe().lock();
  if (!state || !state->generation || !state->alive.load(std::memory_order_acquire))
    return false;
  std::vector<uint32_t> observed;
  observed.reserve(size_t(samples) * 6);
  const auto capture = [&](const auto &values) {
    for (const float3 &v : values) {
      for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(v[axis])) return false;
        uint32_t bits;
        static_assert(sizeof(bits) == sizeof(float));
        std::memcpy(&bits, &v[axis], sizeof(bits));
        observed.push_back(bits);
      }
    }
    return true;
  };
  if (!capture(ccg->positions) || !capture(ccg->normals)) return false;
  const size_t ccg_words = observed.size();

  /* SEP13E3: a native Grids tree on the private stitched surface. The tree
   * is scoped strictly inside the CCG lifetime. No session, draw cache,
   * visibility projection, worker or external PBVH borrower is installed. */
  const char *pbvh_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_PBVH_RETIRE_V01");
  const bool retire_pbvh = pbvh_flag && pbvh_flag[0] == '1' && pbvh_flag[1] == '\0';
  if (retire_pbvh) {
    using namespace bke::pbvh;
    auto tree = std::make_unique<Tree>(Tree::from_grids(mesh, *ccg));
    const uint64_t generation = tree->partition_generation();
    if (!generation || tree->type() != Type::Grids || tree->nodes_num() <= 0 ||
        tree->nodes_num() > 2 * mesh.faces_num - 1) return false;
    const auto nodes = tree->nodes<GridsNode>();
    std::vector<unsigned char> covered(mesh.corners_num, 0);
    int leaves = 0;
    observed.push_back(uint32_t(nodes.size()));
    for (const int index : nodes.index_range()) {
      const auto &node = nodes[index];
      const bool leaf = bool(node.flag_ & Node::Leaf);
      const auto parent = node.parent();
      if ((index == 0 && parent) || (index != 0 && (!parent || *parent < 0 ||
            *parent >= index))) return false;
      observed.push_back(uint32_t(parent.value_or(-1)));
      observed.push_back(uint32_t(leaf));
      const auto &bounds = node.bounds();
      const auto &original_bounds = node.bounds_orig();
      for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(bounds.min[axis]) || !std::isfinite(bounds.max[axis]) ||
            bounds.min[axis] > bounds.max[axis] ||
            std::memcmp(&bounds.min[axis], &original_bounds.min[axis], sizeof(float)) != 0 ||
            std::memcmp(&bounds.max[axis], &original_bounds.max[axis], sizeof(float)) != 0)
          return false;
      }
      const float3 box[2] = {bounds.min, bounds.max};
      if (!capture(box)) return false;
      const auto grids = node.grids();
      observed.push_back(uint32_t(grids.size()));
      if (!leaf) {
        if (!grids.is_empty()) return false;
        continue;
      }
      if (grids.is_empty()) return false;
      ++leaves;
      for (const int grid : grids) {
        if (grid < 0 || grid >= mesh.corners_num || covered[grid]++) return false;
        observed.push_back(uint32_t(grid));
        /* An independent coverage check of the actual stitched samples.
         * Do not compare just a digest of a self-reported bounding box. */
        for (const float3 &point : ccg->positions.as_span().slice(grid * 25, 25)) {
          for (int axis = 0; axis < 3; ++axis) {
            if (point[axis] < bounds.min[axis] || point[axis] > bounds.max[axis])
              return false;
          }
        }
      }
    }
    if (leaves <= 0 || std::find(covered.begin(), covered.end(), 0) != covered.end())
      return false;
    const int node_count = tree->nodes_num();
    /* No node span or grid reference may be used after reset. The CCG
     * witness must still be alive, then E2 retires it through Mesh runtime. */
    tree.reset();
    if (!state->alive.load(std::memory_order_acquire)) return false;
    if (expected && observed != *expected) {
      std::fprintf(stderr, "[BSE_SEPARATE_PBVH_RETIRE] phase=%s result=REFUSED reason=partition_bounds_or_ccg publish=0\n", phase);
      return false;
    }
    std::fprintf(stderr,
        "[BSE_SEPARATE_PBVH_RETIRE] phase=%s generation=%llu ccg_generation=%llu nodes=%d leaves=%d grids=%d words=%zu exact=%d retired=1 ccg_alive=1 publish=0\n",
        phase, static_cast<unsigned long long>(generation),
        static_cast<unsigned long long>(state->generation), node_count, leaves,
        mesh.corners_num, observed.size() - ccg_words, int(expected != nullptr));
  }
  else if (expected && observed != *expected) {
    std::fprintf(stderr, "[BSE_SEPARATE_CCG_RETIRE] phase=%s result=REFUSED reason=geometry_or_normals publish=0\n", phase);
    return false;
  }
  /* Attach only after all fallible vector work. This is a private Mesh
   * whose runtime owns no other evaluated reader. Native clear destroys
   * the CCG and its borrowed displacement descriptor in this scope. */
  const auto flags = mesh.flag;
  mesh.runtime->subdiv_ccg = std::move(ccg);
  BKE_mesh_runtime_clear_cache(&mesh);
  mesh.flag = flags;
  if (mesh.runtime->subdiv_ccg || state->alive.load(std::memory_order_acquire) ||
      !mesh_separate_private_cache_admitted(mesh)) return false;
  words.swap(observed);
  std::fprintf(stderr,
      "[BSE_SEPARATE_CCG_RETIRE] phase=%s generation=%llu samples=%d words=%zu exact=%d retired=1 publish=0\n",
      phase, static_cast<unsigned long long>(state->generation), samples, ccg_words,
      int(expected != nullptr));
  return true;
}
catch (...) {
  return false;
}

/* SEP13B: exact sparse correction witness, not a dense surface copy.
 * Invoke only after native owner/provenance admission. Store field words,
 * including signed zeros and the referenced materialized High samples;
 * never compare padding or mistake a digest for exact equality. */
static bool mesh_separate_correction_words(const Mesh &mesh,
                                           const MultiresModifierData &mmd,
                                           std::vector<uint32_t> &out)
try
{
  using namespace bke::multires_layers;
  if (!separate_source_ownership_valid(mesh, mmd) || mmd.totlvl < 1 ||
      mmd.totlvl > 13 || mmd.sculpt_corner_ids_num != mesh.corners_num ||
      mmd.sculpt_layers.count() > 8)
  {
    return false;
  }
  std::unordered_map<int, int> grid_by_id;
  grid_by_id.reserve(mesh.corners_num);
  for (int g = 0; g < mesh.corners_num; ++g) {
    const int id = mmd.sculpt_corner_ids[g];
    if (id <= 0 || !grid_by_id.emplace(id, g).second) return false;
  }
  std::vector<uint32_t> words;
  const auto integer = [&](int value) { words.push_back(uint32_t(value)); };
  const auto real = [&](float value) {
    uint32_t bits;
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(bits));
    words.push_back(bits);
  };
  integer(mmd.totlvl);
  integer(mmd.sculpt_layers.count());
  size_t records = 0;
  const int side = (1 << (mmd.totlvl - 1)) + 1;
  const int area = side * side;
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (!axis_stage_valid(layer) || !residual_stage_valid(layer)) return false;
    records += size_t(layer.axis_stage_num) + size_t(layer.residual_stage_num);
    if (records > 4096) return false; /* Bounded diagnostic, no production authority. */
    integer(layer.sculpt_uid);
    integer(layer.level);
    integer(layer.flag);
    real(layer.strength);
    integer(layer.axis_stage_num);
    integer(layer.residual_stage_num);
    const auto sample = [&](const auto &record) {
      const auto found = grid_by_id.find(record.corner_id);
      if (found == grid_by_id.end() || record.sample < 0 || record.sample >= area ||
          layer.level != mmd.totlvl || !layer.disps ||
          layer.grids_num != mesh.corners_num ||
          MEM_allocN_len(layer.disps) / sizeof(MDisps) < size_t(layer.grids_num))
      {
        return false;
      }
      const MDisps &grid = layer.disps[found->second];
      if (grid.level != layer.level || grid.totdisp != area || !grid.disps ||
          MEM_allocN_len(grid.disps) / sizeof(float[3]) < size_t(area) ||
          std::memcmp(grid.disps[record.sample], record.high, sizeof(record.high)) != 0)
      {
        return false;
      }
      integer(record.corner_id);
      integer(record.sample);
      for (float value : record.high) real(value);
      for (float value : grid.disps[record.sample]) real(value);
      return true;
    };
    for (int i = 0; i < layer.axis_stage_num; ++i) {
      const auto &record = layer.axis_stage[i];
      if (!sample(record)) return false;
      real(record.tangent_z);
    }
    for (int i = 0; i < layer.residual_stage_num; ++i) {
      const auto &record = layer.residual_stage[i];
      if (!sample(record)) return false;
      for (float value : record.low) real(value);
    }
  }
  out.swap(words);
  return true;
}
catch (...) {
  return false;
}

static bool mesh_separate_cumulative_transaction_probe(
    Mesh &source_snapshot,
    Mesh &first,
    Mesh &second,
    MultiresModifierData &first_payload,
    MultiresModifierData &second_payload,
    const std::shared_ptr<BMEditMesh> &wrapper,
    const Mesh &live_mesh,
    const Object &live_object,
    const bke::multires_layer_residual::SeparateAllocationLedger &ledger,
    const MultiresModifierData &live_payload,
    const bke::multires_layer_residual::SeparateOwnedPages &protected_pages)
{
  using namespace bke::multires_layers;
  namespace storage = bke::multires_layer_residual;
  const auto admitted = [](Mesh &mesh) {
    if (!(mesh.id.tag & ID_TAG_NO_MAIN) || !(mesh.id.tag & ID_TAG_NO_USER_REFCOUNT) ||
        mesh.id.lib || mesh.id.override_library || mesh.key || mesh.adt ||
        mesh.totcol || mesh.mat || mesh.texcomesh || !mesh.runtime ||
        mesh.runtime->edit_mesh || mesh.runtime->mesh_eval || mesh.runtime->subdiv_ccg ||
        mesh.runtime->batch_cache || mesh.attribute_storage.dna_attributes ||
        mesh.attribute_storage.dna_attributes_num || mesh.fdata_legacy.layers ||
        mesh.totface_legacy || mesh.vert_data.external || mesh.edge_data.external ||
        mesh.face_data.external || mesh.corner_data.external ||
        mesh.vert_data.pool || mesh.edge_data.pool || mesh.face_data.pool || mesh.corner_data.pool)
    {
      return false;
    }
    bool valid = true;
    BKE_library_foreach_ID_link(nullptr, &mesh.id,
                                [](LibraryIDLinkCallbackData *data) {
                                  if (*data->id_pointer) {
                                    *static_cast<bool *>(data->user_data) = false;
                                  }
                                  return IDWALK_RET_NOP;
                                }, &valid, IDWALK_READONLY);
    return valid;
  };
  const auto no_modifier_links = [](const MultiresModifierData &mmd) {
    return !mmd.sculpt_displacement_texture && !mmd.sculpt_displacement_map_object &&
           !mmd.sculpt_shrinkwrap_target && !mmd.sculpt_shrinkwrap_aux_target &&
           !mmd.sculpt_displacement_enabled && !mmd.sculpt_shrinkwrap_enabled;
  };
  /* Borrow the existing live wrapper only for an isolated pointer exchange.
   * Never evaluate or flush it through the surrogate, and never invoke its
   * native BMesh free API. The actual live Mesh remains its owner. */
  if (!live_mesh.runtime || !live_mesh.runtime->edit_mesh ||
      !live_mesh.runtime->edit_mesh->bm || live_mesh.runtime->edit_mesh == wrapper)
  {
    return false;
  }
  const std::shared_ptr<BMEditMesh> live_wrapper = live_mesh.runtime->edit_mesh;
  const BMesh *const live_bmesh = live_wrapper->bm;
  const auto live_flush = live_wrapper->needs_flush_to_id;
  const int live_selectmode = live_wrapper->selectmode;
  const int live_mat_nr = live_wrapper->mat_nr;
  /* Read-only source reader inventory, not a synchronization mechanism.
   * In particular, a nonzero count or a raw CCG/PBVH pointer cannot safely
   * be resolved by freeing caches on the original. */
  if (!live_object.runtime || live_object.data != &live_mesh.id) return false;
  const auto *live_eval = live_mesh.runtime->mesh_eval;
  const auto *live_ccg = live_mesh.runtime->subdiv_ccg.get();
  const auto *live_batch = live_mesh.runtime->batch_cache;
  const auto *live_subsurf = live_mesh.runtime->subsurf_runtime_data;
  const auto *live_session = live_object.runtime->sculpt_session;
  const auto *live_pbvh = live_session ? live_session->pbvh.get() : nullptr;
  const auto *live_session_ccg = live_session ? live_session->subdiv_ccg : nullptr;
  const long live_wrapper_users = live_wrapper.use_count();
  const auto live_edit_unchanged = [&]() {
    return live_mesh.runtime->edit_mesh == live_wrapper && live_wrapper->bm == live_bmesh &&
           live_wrapper->needs_flush_to_id == live_flush &&
           live_wrapper->selectmode == live_selectmode && live_wrapper->mat_nr == live_mat_nr &&
           live_mesh.runtime->mesh_eval == live_eval &&
           live_mesh.runtime->subdiv_ccg.get() == live_ccg &&
           live_mesh.runtime->batch_cache == live_batch &&
           live_mesh.runtime->subsurf_runtime_data == live_subsurf &&
           live_object.runtime->sculpt_session == live_session &&
           (!live_session || (live_session->pbvh.get() == live_pbvh &&
                              live_session->subdiv_ccg == live_session_ccg));
  };
  if (&first == &second || &source_snapshot == &first || &source_snapshot == &second ||
      !admitted(first) || !admitted(second) || !admitted(source_snapshot) ||
      !no_modifier_links(first_payload) || !no_modifier_links(second_payload) ||
      !no_modifier_links(live_payload) || live_payload.totlvl != first_payload.totlvl ||
      !wrapper || !wrapper->bm || wrapper->bm->totloop != first.corners_num ||
      source_snapshot.corners_num != int64_t(first.corners_num) + second.corners_num ||
      live_bmesh->totloop != source_snapshot.corners_num ||
      live_bmesh->totface != source_snapshot.faces_num || wrapper->bm == live_bmesh ||
      first.corners_num <= 0 || second.corners_num <= 0 ||
      !separate_modifier_pair_provenance_valid(first_payload, second_payload, ledger))
  {
    return false;
  }
  const bool corrected = correction_stage_present(live_payload);
  const char *ccg_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_CCG_RETIRE_V01");
  const bool retire_ccg = ccg_flag && ccg_flag[0] == '1' && ccg_flag[1] == '\0';
  if (retire_ccg && (!corrected || !G.background || live_payload.totlvl != 3))
    return false;
  std::vector<uint32_t> source_words, first_words, second_words;
  if (corrected &&
      (!mesh_separate_correction_words(live_mesh, live_payload, source_words) ||
       !mesh_separate_correction_words(first, first_payload, first_words) ||
       !mesh_separate_correction_words(second, second_payload, second_words)))
  {
    return false;
  }
  const auto correction_matches = [&](const Mesh &mesh,
                                      const MultiresModifierData &payload,
                                      const std::vector<uint32_t> &expected) {
    if (!corrected) return true;
    std::vector<uint32_t> observed;
    return mesh_separate_correction_words(mesh, payload, observed) && observed == expected;
  };
  int fault = 0;
  if (const char *flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_CUMULATIVE_FAIL_AFTER")) {
    if (flag[0] < '1' || flag[0] > '7' || flag[1] != '\0') return false;
    fault = flag[0] - '0';
  }
  /* Establish independent compact baseline receipts on all three
   * privately owned meshes, then retire those caches before lending any
   * geometry. Preserve each donor's own persistent flags. */
  SeparatePrivateCacheWitness full_cache, first_cache, second_cache;
  const auto prepare_cache = [](Mesh &mesh, SeparatePrivateCacheWitness &witness) {
    const auto flags = mesh.flag;
    const bool valid = mesh_separate_private_cache_witness(mesh, witness);
    const bool retired = mesh_separate_private_retire_cache(mesh);
    mesh.flag = flags; /* Geometry is unchanged on this private donor. */
    return valid && retired;
  };
  if (!prepare_cache(source_snapshot, full_cache) || !prepare_cache(first, first_cache) ||
      !prepare_cache(second, second_cache))
  {
    return false;
  }
  std::vector<uint32_t> first_ccg_words, second_ccg_words;
  if (retire_ccg &&
      (!mesh_separate_private_ccg_retire(first, first_payload, "baseline_first", first_ccg_words) ||
       !mesh_separate_private_ccg_retire(second, second_payload, "baseline_second", second_ccg_words)))
    return false;
  std::unique_ptr<Main, decltype(&BKE_main_free)> sandbox(BKE_main_new(), BKE_main_free);
  if (!sandbox) return false;
  Mesh *original = BKE_id_new<Mesh>(sandbox.get(), "SEP cumulative original");
  Object *original_object = BKE_id_new<Object>(sandbox.get(), "SEP cumulative original");
  Collection *collection = BKE_collection_add(sandbox.get(), nullptr, "SEP cumulative collection");
  const auto free_object = [](Object *object) { BKE_id_free(nullptr, object); };
  std::unique_ptr<Object, decltype(free_object)> child(
      BKE_id_new_nomain<Object>("SEP cumulative child"), free_object);
  if (!original || !original_object || !collection || !child) return false;
  original_object->type = child->type = OB_MESH;
  original_object->data = &original->id;
  id_us_plus(&original->id);
  child->data = &second.id;
  if (!BKE_collection_object_add_notest(sandbox.get(), collection, original_object)) return false;
  /* Actual heap allocated native modifiers, owned by their Objects.
   * Their companion fields start empty. Copy only scalar configuration;
   * never copy ModifierData list links, runtime or owning ID pointers. */
  const auto add_modifier = [](Object &ob, const MultiresModifierData &settings) {
    ModifierData *md = BKE_modifier_new(eModifierType_Multires);
    if (!md) return static_cast<MultiresModifierData *>(nullptr);
    BLI_addtail(&ob.modifiers, md);
    auto *mmd = reinterpret_cast<MultiresModifierData *>(md);
    mmd->lvl = settings.lvl;
    mmd->sculptlvl = settings.sculptlvl;
    mmd->renderlvl = settings.renderlvl;
    mmd->totlvl = settings.totlvl;
    mmd->flags = settings.flags;
    mmd->quality = settings.quality;
    mmd->uv_smooth = settings.uv_smooth;
    mmd->boundary_smooth = settings.boundary_smooth;
    md->mode = settings.modifier.mode;
    md->flag = settings.modifier.flag;
    md->ui_expand_flag = settings.modifier.ui_expand_flag;
    BKE_modifiers_persistent_uid_init(ob, *md);
    return mmd;
  };
  MultiresModifierData *original_mod = add_modifier(*original_object, first_payload);
  MultiresModifierData *child_mod = add_modifier(*child, second_payload);
  if (!original_mod || !child_mod) return false;

  /* Qualify replacing a NONEMPTY original modifier. This extra full clone
   * is bounded by the preparation fixture cap and is diagnostic-only.
   * Keep old/new graphs under separate journals. Do not copy the live
   * ModifierData runtime, ID links or system properties. */
  storage::SeparateAllocationLedger old_ledger;
  struct DisarmOld {
    MultiresModifierData &owner;
    ~DisarmOld() { storage::forget_borrowed_separate_companions(owner); }
  } disarm_old{*original_mod};
  if (!copy_separate_private_full(*original_mod, live_payload, protected_pages, old_ledger)) {
    return false;
  }
  MultiresModifierData empty_payload{};
  const auto old_graph_valid = [&](const MultiresModifierData &owner) {
    return separate_modifier_pair_provenance_valid(owner, empty_payload, old_ledger);
  };
  if (!old_graph_valid(*original_mod) ||
      !correction_matches(source_snapshot, *original_mod, source_words) ||
      original_mod->sculpt_corner_ids == live_payload.sculpt_corner_ids ||
      (live_payload.sculpt_layers.first &&
       original_mod->sculpt_layers.first == live_payload.sculpt_layers.first))
  {
    return false;
  }

  struct Owners {
    const void *attributes, *offsets, *sharing, *base, *mask, *binding, *layers, *colors, *facesets;
    int corners;
    bool operator==(const Owners &) const = default;
  };
  const auto owners = [](const Mesh &mesh, const MultiresModifierData &mmd) {
    return Owners{mesh.attribute_storage.runtime, mesh.face_offset_indices,
                  mesh.runtime->face_offsets_sharing_info,
                  CustomData_get_layer(&mesh.corner_data, CD_MDISPS),
                  CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK),
                  mmd.sculpt_corner_ids, mmd.sculpt_layers.first, mmd.sculpt_color_grids,
                  mmd.sculpt_face_set_grids, mesh.corners_num};
  };
  const Owners first_before = owners(first, first_payload);
  const Owners second_before = owners(second, second_payload);
  const Owners old_before = owners(source_snapshot, *original_mod);
  const int original_modifier_uid = original_mod->modifier.persistent_uid;
  const int full_corners = source_snapshot.corners_num;
  const auto *full_attrs = source_snapshot.attribute_storage.runtime;
  const auto *full_offsets = source_snapshot.face_offset_indices;
  const auto *full_sharing = source_snapshot.runtime->face_offsets_sharing_info;
  const auto *original_runtime = original->runtime;
  const int original_users = original->id.us, object_users = original_object->id.us;
  const unsigned original_uid = original->id.session_uid, object_uid = original_object->id.session_uid;
  const int second_users = second.id.us, child_users = child->id.us;
  const auto identity = [&]() {
    return original->id.session_uid == original_uid && original_object->id.session_uid == object_uid &&
           original->id.us == original_users && original_object->id.us == object_users &&
           original_object->data == &original->id && original->runtime == original_runtime &&
           original_object->modifiers.first == &original_mod->modifier &&
           original_mod->modifier.persistent_uid == original_modifier_uid &&
           BKE_collection_has_object(collection, original_object);
  };
  /* Every borrowed owner returns to its ledger-backed descriptor before
   * either native Object destructor is allowed to see the modifier. */
  struct Transaction {
    Main &main;
    Collection &collection;
    Mesh &original, &source, &first, &second;
    Object &child;
    MultiresModifierData &original_mod, &child_mod, &first_payload, &second_payload;
    /* A nonempty original Edit Mesh must be parked before replacing its
     * geometry, then returned only after restoring the old geometry.
     * Keep a strong reference throughout the pending transaction. */
    std::shared_ptr<BMEditMesh> parked_edit;
    const BMEditMesh *old_edit_identity = nullptr;
    bool seeded = false, geometry = false, modifiers = false, edit = false, clean = true;
    bool old_edit_restored = false, old_cache_restored = false;
    SeparatePrivateCacheWitness expected_full;
    bool retire_ccg = false;
    std::vector<uint32_t> old_ccg_words;
    void park_edit(const std::shared_ptr<BMEditMesh> &old)
    {
      BLI_assert(!original.runtime->edit_mesh && !parked_edit && !old_edit_identity);
      original.runtime->edit_mesh = old;
      old_edit_identity = old.get();
      parked_edit.swap(original.runtime->edit_mesh);
    }
    void rollback(bool verify_cache = false)
    {
      if (edit) { original.runtime->edit_mesh.reset(); edit = false; }
      /* Retire all private readers before returning their geometry owners.
       * No live ID is involved. Keep the native retirement before swaps. */
      if (seeded) clean &= mesh_separate_private_retire_cache(original);
      if (geometry) {
        const auto flags = second.flag;
        clean &= mesh_separate_private_retire_cache(second);
        second.flag = flags;
      }
      if (BKE_collection_has_object(&collection, &child)) {
        clean &= BKE_collection_object_remove(&main, &collection, &child, false);
      }
      if (!(child.id.tag & ID_TAG_NO_MAIN)) BKE_libblock_management_main_remove(&main, &child);
      BKE_libblock_management_usercounts_clear(&main, &child);
      if (!(second.id.tag & ID_TAG_NO_MAIN)) BKE_libblock_management_main_remove(&main, &second);
      BKE_libblock_management_usercounts_clear(&main, &second);
      if (modifiers) {
        storage::exchange_separate_companion_payload(child_mod, second_payload);
        storage::exchange_separate_companion_payload(original_mod, first_payload);
        modifiers = false;
      }
      if (geometry) {
        mesh_separate_exchange_geometry_owners(original, first);
        geometry = false;
        original.tag_topology_changed();
      }
      if (seeded && verify_cache) {
        if (retire_ccg) {
          std::vector<uint32_t> observed;
          clean &= mesh_separate_private_ccg_retire(
              original, original_mod, "restored", observed, &old_ccg_words);
        }
        SeparatePrivateCacheWitness restored;
        old_cache_restored = mesh_separate_private_cache_witness(original, restored) &&
                             restored == expected_full;
        clean &= old_cache_restored;
        clean &= mesh_separate_private_retire_cache(original);
      }
      if (parked_edit) {
        /* Old geometry and modifier graph are back; restore the old wrapper
         * without calling any reader, flush or native free function. */
        clean &= !original.runtime->edit_mesh;
        parked_edit.swap(original.runtime->edit_mesh);
        old_edit_restored = original.runtime->edit_mesh.get() == old_edit_identity;
        clean &= old_edit_restored;
        /* The surrogate is about to become empty again. Release only its
         * borrowed strong reference, not the live native BMesh data. */
        original.runtime->edit_mesh.reset();
      }
      if (seeded) {
        mesh_separate_exchange_geometry_owners(original, source);
        seeded = false;
        original.tag_topology_changed();
      }
    }
    ~Transaction() { rollback(); }
  } tx{*sandbox, *collection, *original, source_snapshot, first, second, *child,
       *original_mod, *child_mod, first_payload, second_payload};
  tx.expected_full = full_cache;
  tx.retire_ccg = retire_ccg;
  const auto restored = [&]() {
    return tx.clean && identity() && live_edit_unchanged() && !tx.parked_edit &&
           (!tx.old_edit_identity || tx.old_edit_restored) &&
           sandbox->objects.count() == 1 && sandbox->meshes.count() == 1 &&
           !BKE_collection_has_object(collection, child.get()) &&
           !original->runtime->edit_mesh && original->corners_num == 0 &&
           source_snapshot.corners_num == full_corners &&
           source_snapshot.attribute_storage.runtime == full_attrs &&
           source_snapshot.face_offset_indices == full_offsets &&
           source_snapshot.runtime->face_offsets_sharing_info == full_sharing &&
           owners(first, first_payload) == first_before && owners(second, second_payload) == second_before &&
           owners(source_snapshot, *original_mod) == old_before && old_graph_valid(*original_mod) &&
           !child_mod->sculpt_corner_ids && child_mod->sculpt_layers.is_empty() &&
           second.id.us == second_users && child->id.us == child_users &&
           (second.id.tag & ID_TAG_NO_MAIN) && (second.id.tag & ID_TAG_NO_USER_REFCOUNT) &&
           (child->id.tag & ID_TAG_NO_MAIN) && (child->id.tag & ID_TAG_NO_USER_REFCOUNT) &&
           separate_modifier_pair_provenance_valid(first_payload, second_payload, ledger) &&
           live_wrapper.use_count() == live_wrapper_users &&
           correction_matches(live_mesh, live_payload, source_words) &&
           correction_matches(source_snapshot, *original_mod, source_words) &&
           correction_matches(first, first_payload, first_words) &&
           correction_matches(second, second_payload, second_words);
  };
  const auto fail_at = [&](int step) {
    if (fault != step) return false;
    tx.rollback(true);
    if (restored() && tx.old_cache_restored) {
      std::fprintf(stderr, "[BSE_SEPARATE] cumulative_cache_rollback_after=%d full_cache_rebuilt=1 publish=0\n", step);
      if (step >= 2 && tx.old_edit_restored) {
        std::fprintf(stderr, "[BSE_SEPARATE] cumulative_edit_rollback_after=%d old_wrapper_restored=1 publish=0\n", step);
      }
      if (corrected) {
        std::fprintf(stderr, "[BSE_SEPARATE] correction_rollback_step=%d source_exact=1 old_exact=1 children_exact=1 publish=0\n", step);
      }
      std::fprintf(stderr, "[BSE_SEPARATE] cumulative_fault_after=%d rollback=1 publish=0\n", step);
    }
    return true;
  };
  mesh_separate_exchange_geometry_owners(*original, source_snapshot);
  tx.seeded = true;
  original->tag_topology_changed();
  const auto old_inventory = inspect_storage(*original_mod, *original, true);
  SeparatePrivateCacheWitness observed_full;
  if (!mesh_separate_private_cache_witness(*original, observed_full) ||
      !(observed_full == full_cache))
  {
    return false;
  }
  if (retire_ccg &&
      !mesh_separate_private_ccg_retire(*original, *original_mod, "old", tx.old_ccg_words))
    return false;
  if (!identity() || original->corners_num != full_corners ||
      old_inventory.rejected || old_inventory.binding != bke::multires_owner::Binding::Matched ||
      !(owners(*original, *original_mod) == old_before) || fail_at(1))
  {
    return false;
  }
  tx.park_edit(live_wrapper);
  if (!tx.parked_edit || tx.parked_edit.get() != live_wrapper.get() ||
      original->runtime->edit_mesh || !live_edit_unchanged())
  {
    return false;
  }
  if (!mesh_separate_private_retire_cache(*original)) return false;
  mesh_separate_exchange_geometry_owners(*original, first);
  tx.geometry = true;
  original->tag_topology_changed();
  if (!identity() || original->corners_num != first_before.corners || fail_at(2)) return false;
  storage::exchange_separate_companion_payload(first_payload, *original_mod);
  storage::exchange_separate_companion_payload(second_payload, *child_mod);
  tx.modifiers = true;
  if (!(owners(*original, *original_mod) == first_before) ||
      !(owners(second, *child_mod) == second_before) ||
      !separate_modifier_pair_provenance_valid(*original_mod, *child_mod, ledger) ||
      !old_graph_valid(first_payload) ||
      !correction_matches(*original, *original_mod, first_words) ||
      !correction_matches(second, *child_mod, second_words) ||
      !correction_matches(first, first_payload, source_words) || fail_at(3))
  {
    return false;
  }
  BKE_libblock_management_main_add(sandbox.get(), &second);
  if ((second.id.tag & ID_TAG_NO_MAIN) || fail_at(4)) return false;
  BKE_libblock_management_main_add(sandbox.get(), child.get());
  if ((child->id.tag & ID_TAG_NO_MAIN) || second.id.us != second_users + 1 ||
      !BKE_collection_object_add_notest(sandbox.get(), collection, child.get()) ||
      child->id.us != child_users + 1 || fail_at(5))
  {
    return false;
  }
  /* Rebuild both partition views before borrowing the new Edit Mesh.
   * The witness exercises native triangles, maps, normals, bounds, used
   * materials and BVH, not the evaluated HR CCG or GPU draw cache. */
  SeparatePrivateCacheWitness observed_first, observed_second;
  if (!mesh_separate_private_cache_witness(*original, observed_first) ||
      !mesh_separate_private_cache_witness(second, observed_second) ||
      !(observed_first == first_cache) || !(observed_second == second_cache))
  {
    return false;
  }
  const auto second_flags = second.flag;
  if (!mesh_separate_private_retire_cache(*original) ||
      !mesh_separate_private_retire_cache(second))
  {
    return false;
  }
  second.flag = second_flags;
  if (retire_ccg) {
    std::vector<uint32_t> observed_first_ccg, observed_second_ccg;
    if (!mesh_separate_private_ccg_retire(
            *original, *original_mod, "first", observed_first_ccg, &first_ccg_words) ||
        !mesh_separate_private_ccg_retire(
            second, *child_mod, "second", observed_second_ccg, &second_ccg_words))
      return false;
  }
  original->runtime->edit_mesh = wrapper; /* Borrow only; caller retains BMesh owner. */
  tx.edit = true;
  const auto first_inventory = inspect_storage(*original_mod, *original, true);
  const auto second_inventory = inspect_storage(*child_mod, second, true);
  if (!identity() || sandbox->meshes.count() != 2 || sandbox->objects.count() != 2 ||
      child->data != &second.id || child->modifiers.first != &child_mod->modifier ||
      original->runtime->edit_mesh.get() != wrapper.get() || second.runtime->edit_mesh ||
      first_inventory.rejected || second_inventory.rejected ||
      first_inventory.binding != bke::multires_owner::Binding::Matched ||
      second_inventory.binding != bke::multires_owner::Binding::Matched || fail_at(6))
  {
    return false;
  }
  /* A deliberately separate terminal decision after every publication
   * stage and binding check. This models a rejected commit decision, not
   * actual MemFile serialization. Old geometry, payload and Edit Mesh
   * remain reachable until the caller can decide to commit or roll back. */
  if (tx.parked_edit.get() != live_wrapper.get() || !live_edit_unchanged() ||
      !(owners(first, first_payload) == old_before) || !old_graph_valid(first_payload) ||
      fail_at(7))
  {
    return false;
  }
  tx.rollback(true);
  if (!restored() || !tx.old_edit_restored || !tx.old_cache_restored ||
      live_wrapper.use_count() != live_wrapper_users) return false;
  if (corrected) {
    std::fprintf(stderr, "[BSE_SEPARATE] correction_rollback_step=0 source_exact=1 old_exact=1 children_exact=1 publish=0\n");
  }
  std::fprintf(stderr, "[BSE_SEPARATE] cumulative_private_cache_rebuild=3 full_cache_restored=1 live_reader_inventory_unchanged=1 publish=0\n");
  std::fprintf(stderr, "[BSE_SEPARATE] cumulative_edit_journal=1 old_wrapper_restored=1 terminal_decision=1 publish=0\n");
  std::fprintf(stderr, "[BSE_SEPARATE] cumulative_old_payload=1 dual_ledger=1 rollback=1 publish=0\n");
  std::fprintf(stderr, "[BSE_SEPARATE] cumulative_transaction=7 stable_original=1 native_modifiers=2 editmesh_borrow=1 rollback=1 publish=0\n");
  return true;
}

/* SEP13E5A: independent, move-only owner of the verified detached pair.
 * The unique_ptr to this bundle can cross the preparation call boundary.
 * Only companion fields move from the ledger into these descriptors; no
 * live modifier list links, runtime pointer or ID references are copied.
 * Until the real Main transaction exists this remains a refusal rehearsal. */
struct SeparatePreparedPair {
  static void free_mesh(Mesh *mesh) { BKE_id_free(nullptr, mesh); }
  std::unique_ptr<Mesh, decltype(&free_mesh)> first{nullptr, free_mesh};
  std::unique_ptr<Mesh, decltype(&free_mesh)> second{nullptr, free_mesh};
  std::unique_ptr<BMesh, decltype(&BM_mesh_free)> remaining{nullptr, BM_mesh_free};
  MultiresModifierData first_payload{}, second_payload{};
  const Object *source_object = nullptr;
  const Mesh *source_mesh = nullptr;
  const BMEditMesh *source_edit = nullptr;
  const BMesh *source_bm = nullptr;
  unsigned object_uid = 0, mesh_uid = 0;
  int modifier_uid = 0;
  std::vector<uint32_t> source_words, first_words, second_words;
  SeparatePreparedPair() = default;
  SeparatePreparedPair(const SeparatePreparedPair &) = delete;
  SeparatePreparedPair &operator=(const SeparatePreparedPair &) = delete;
  ~SeparatePreparedPair()
  {
    bke::multires_layers::clear(second_payload);
    bke::multires_layers::clear(first_payload);
  }
  static void copy_settings(MultiresModifierData &dst, const MultiresModifierData &src)
  {
    dst.lvl = src.lvl;
    dst.sculptlvl = src.sculptlvl;
    dst.renderlvl = src.renderlvl;
    dst.totlvl = src.totlvl;
    dst.flags = src.flags;
    dst.quality = src.quality;
    dst.uv_smooth = src.uv_smooth;
    dst.boundary_smooth = src.boundary_smooth;
    dst.modifier.persistent_uid = src.modifier.persistent_uid;
  }
};

/* The consumer runs only after every preparation-local owner and ledger
 * has been destroyed. Revalidate actual live identity, exact sparse words,
 * independent channel ownership and the detached synchronized BMesh. */
static bool mesh_separate_prepared_pair_valid(const Object &object,
                                               SeparatePreparedPair &pair)
try
{
  using namespace bke::multires_layers;
  const auto *mesh = id_cast<const Mesh *>(object.data);
  const auto *mmd = reinterpret_cast<const MultiresModifierData *>(
      BKE_modifiers_findby_type(&object, eModifierType_Multires));
  if (!mesh || !mesh->runtime || !mmd || !pair.first || !pair.second || !pair.remaining ||
      &object != pair.source_object || mesh != pair.source_mesh ||
      object.id.session_uid != pair.object_uid || mesh->id.session_uid != pair.mesh_uid ||
      mmd->modifier.persistent_uid != pair.modifier_uid ||
      !mesh->runtime->edit_mesh || mesh->runtime->edit_mesh.get() != pair.source_edit ||
      mesh->runtime->edit_mesh->bm != pair.source_bm ||
      pair.remaining.get() == pair.source_bm ||
      pair.remaining->totloop != pair.first->corners_num ||
      pair.remaining->totface != pair.first->faces_num ||
      pair.remaining->totvert != pair.first->verts_num ||
      pair.remaining->totedge != pair.first->edges_num ||
      !mesh_separate_private_cache_admitted(*pair.first) ||
      !mesh_separate_private_cache_admitted(*pair.second) ||
      !(pair.first->id.tag & ID_TAG_NO_MAIN) || !(pair.second->id.tag & ID_TAG_NO_MAIN) ||
      !(pair.first->id.tag & ID_TAG_NO_USER_REFCOUNT) ||
      !(pair.second->id.tag & ID_TAG_NO_USER_REFCOUNT))
    return false;
  std::vector<uint32_t> source, first, second;
  if (!mesh_separate_correction_words(*mesh, *mmd, source) || source != pair.source_words ||
      !mesh_separate_correction_words(*pair.first, pair.first_payload, first) ||
      first != pair.first_words ||
      !mesh_separate_correction_words(*pair.second, pair.second_payload, second) ||
      second != pair.second_words ||
      !separate_channel_subset_matches(*mesh, *mmd, *pair.first, pair.first_payload) ||
      !separate_channel_subset_matches(*mesh, *mmd, *pair.second, pair.second_payload))
    return false;
  bke::multires_layer_residual::SeparateOwnedPages census;
  if (!separate_source_ownership_valid(*mesh, *mmd, &census) ||
      !separate_source_ownership_valid(*pair.first, pair.first_payload, &census) ||
      !separate_source_ownership_valid(*pair.second, pair.second_payload, &census))
    return false;
  if (!mesh_separate_verify_detached_flush(
          *pair.remaining, *pair.first, pair.first_payload, *pair.source_edit))
    return false;
  std::fprintf(stderr,
      "[BSE_SEPARATE_PREPARED] children=2 corners=%d,%d source_exact=1 channels_exact=1 bmesh_exact=1 owner_handoff=1 publish=0\n",
      pair.first->corners_num, pair.second->corners_num);
  return true;
}
catch (...) {
  return false;
}

/* SEP10C/D: an actual native owner transfer, but only between NO_MAIN,
 * NO_USER_REFCOUNT Mesh IDs and detached modifier descriptors. The generic
 * ID swap moves Mesh data, runtime, implicit-sharing handles and system
 * properties together. Do not use this helper for original/evaluated live
 * IDs: it does not retire readers or account for Main references. */
static bool mesh_separate_native_transfer_probe(
    Mesh &first,
    Mesh &second,
    MultiresModifierData &first_candidate,
    MultiresModifierData &second_candidate,
    std::unique_ptr<BMesh, decltype(&BM_mesh_free)> &remaining_owner,
    const BMEditMesh &original_editmesh,
    bke::multires_layer_residual::SeparateAllocationLedger &ledger,
    const bke::multires_layer_residual::SeparateOwnedPages &protected_pages,
    Main &main,
    const Mesh &source,
    const Object &source_object,
    Mesh &source_snapshot,
    std::unique_ptr<SeparatePreparedPair> *prepared = nullptr)
{
  using namespace bke::multires_layers;
  namespace storage = bke::multires_layer_residual;
  if (!remaining_owner) return false;
  BMesh &remaining = *remaining_owner;
  int fault = 0;
  if (const char *flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_TRANSFER_FAIL_AFTER")) {
    if (flag[0] == '1' && flag[1] == '\0') fault = 1;
    else if (flag[0] == '2' && flag[1] == '\0') fault = 2;
    else return false;
  }
  const auto private_mesh = [](const Mesh &part) {
    return (part.id.tag & ID_TAG_NO_MAIN) && (part.id.tag & ID_TAG_NO_USER_REFCOUNT) &&
           !part.id.lib && !part.key && !part.adt && part.texcomesh != &part &&
           part.runtime && !part.runtime->edit_mesh && !part.runtime->mesh_eval;
  };
  if (&first == &second || !private_mesh(first) || !private_mesh(second) ||
      !separate_modifier_pair_provenance_valid(first_candidate, second_candidate, ledger))
  {
    return false;
  }
  /* Legal sharing of read-only generic attributes is preserved. Native HR
   * directories to be transferred must have a unique strong owner. */
  const auto unique_native_layers = [](const Mesh &part) {
    for (const eCustomDataType type : {CD_MDISPS, CD_GRID_PAINT_MASK}) {
      const int index = CustomData_get_active_layer_index(&part.corner_data, type);
      if (index < 0) {
        if (type == CD_MDISPS) return false;
        continue;
      }
      const CustomDataLayer &layer = part.corner_data.layers[index];
      if (!layer.data || !layer.sharing_info || !layer.sharing_info->is_mutable()) return false;
    }
    return true;
  };
  if (!unique_native_layers(first) || !unique_native_layers(second)) return false;
  storage::SeparateOwnedPages census = protected_pages;
  if (!separate_source_ownership_valid(first, first_candidate, &census) ||
      !separate_source_ownership_valid(second, second_candidate, &census))
  {
    return false;
  }
  BMIter iter;
  BMFace *face;
  BM_ITER_MESH (face, &iter, &remaining, BM_FACES_OF_MESH) {
    BMLoop *loop = BM_FACE_FIRST_LOOP(face);
    const BMLoop *start = loop;
    do {
      const auto *grid = static_cast<const MDisps *>(
          CustomData_bmesh_get(&remaining.ldata, loop->head.data, CD_MDISPS));
      if (!grid || !grid->disps || !census.add(grid->disps) || !census.add(grid->hidden)) return false;
      if (CustomData_has_layer(&remaining.ldata, CD_GRID_PAINT_MASK)) {
        const auto *mask = static_cast<const GridPaintMask *>(
            CustomData_bmesh_get(&remaining.ldata, loop->head.data, CD_GRID_PAINT_MASK));
        if (!mask || !census.add(mask->data)) return false;
      }
    } while ((loop = loop->next) != start);
  }

  /* Allocate empty native ID shells and all witness storage before exchange.
   * BKE_id_new_nomain explicitly disables Main, user counts and DEG tags. */
  const auto free_mesh = [](Mesh *value) { BKE_id_free(nullptr, value); };
  std::unique_ptr<Mesh, decltype(free_mesh)> target_first(BKE_id_new_nomain<Mesh>("SEP10 remaining"), free_mesh);
  std::unique_ptr<Mesh, decltype(free_mesh)> target_second(BKE_id_new_nomain<Mesh>("SEP10 separated"), free_mesh);
  if (!target_first || !target_second || !private_mesh(*target_first) || !private_mesh(*target_second)) {
    return false;
  }
  MultiresModifierData target_first_mmd = dna::shallow_copy(first_candidate);
  MultiresModifierData target_second_mmd = dna::shallow_copy(second_candidate);
  storage::forget_borrowed_separate_companions(target_first_mmd);
  storage::forget_borrowed_separate_companions(target_second_mmd);

  /* Native Edit Mesh wrapper is still borrowed from the caller-owned BMesh.
   * It travels as a unit with the first runtime; no live pointer is changed. */
  auto wrapper = std::make_shared<BMEditMesh>();
  wrapper->bm = &remaining;
  wrapper->selectmode = original_editmesh.selectmode;
  wrapper->mat_nr = original_editmesh.mat_nr;
  wrapper->mirror_cdlayer = -1;
  wrapper->needs_flush_to_id = 0;
  BKE_editmesh_looptris_and_normals_calc(wrapper.get());

  struct OwnerWitness {
    const void *runtime;
    const void *attributes;
    const void *offsets;
    const void *offset_sharing;
    const void *base;
    const void *mask;
    const void *base_sharing;
    const void *mask_sharing;
    const void *vertex_data;
    const void *edge_data;
    const void *face_data;
    const void *corner_data;
    const void *selection;
    const void *properties;
    const void *system_properties;
    const void *binding;
    const void *layers;
    int corners;
    int verts;
  };
  const auto witness = [](const Mesh &part, const MultiresModifierData &mmd) {
    const auto sharing = [&](const eCustomDataType type) -> const void * {
      const int i = CustomData_get_active_layer_index(&part.corner_data, type);
      return i < 0 ? nullptr : part.corner_data.layers[i].sharing_info;
    };
    return OwnerWitness{part.runtime, part.attribute_storage.runtime, part.face_offset_indices,
                        part.runtime->face_offsets_sharing_info,
                        CustomData_get_layer(&part.corner_data, CD_MDISPS),
                        CustomData_get_layer(&part.corner_data, CD_GRID_PAINT_MASK),
                        sharing(CD_MDISPS), sharing(CD_GRID_PAINT_MASK),
                        part.vert_data.layers, part.edge_data.layers, part.face_data.layers,
                        part.corner_data.layers, part.mselect, part.id.properties,
                        part.id.system_properties, mmd.sculpt_corner_ids, mmd.sculpt_layers.first,
                        part.corners_num, part.verts_num};
  };
  const auto matches = [&](const Mesh &part, const MultiresModifierData &mmd, const OwnerWitness &w) {
    const OwnerWitness now = witness(part, mmd);
    return now.runtime == w.runtime && now.attributes == w.attributes && now.offsets == w.offsets &&
           now.offset_sharing == w.offset_sharing && now.base == w.base && now.mask == w.mask &&
           now.base_sharing == w.base_sharing && now.mask_sharing == w.mask_sharing &&
           now.vertex_data == w.vertex_data && now.edge_data == w.edge_data &&
           now.face_data == w.face_data && now.corner_data == w.corner_data &&
           now.selection == w.selection && now.properties == w.properties &&
           now.system_properties == w.system_properties && now.binding == w.binding &&
           now.layers == w.layers && now.corners == w.corners && now.verts == w.verts;
  };
  const OwnerWitness a = witness(first, first_candidate), b = witness(second, second_candidate);
  const OwnerWitness empty_a = witness(*target_first, target_first_mmd);
  const OwnerWitness empty_b = witness(*target_second, target_second_mmd);
  /* Both native calls are the audited Mesh-only, no-Main, no-self-remap
   * route. Inverse exchanges run in reverse order. No allocation or
   * user-count adjustment is expected within the native ID swap itself. */
  struct Exchange {
    Mesh &from_a, &from_b, &to_a, &to_b;
    MultiresModifierData &mod_a, &mod_b, &to_mod_a, &to_mod_b;
    int stage = 0;
    void first()
    {
      BKE_lib_id_swap(nullptr, &from_a.id, &to_a.id, false, 0);
      storage::exchange_separate_companion_payload(mod_a, to_mod_a);
      stage = 1;
    }
    void second()
    {
      BKE_lib_id_swap(nullptr, &from_b.id, &to_b.id, false, 0);
      storage::exchange_separate_companion_payload(mod_b, to_mod_b);
      stage = 2;
    }
    void rollback()
    {
      if (stage >= 2) {
        storage::exchange_separate_companion_payload(mod_b, to_mod_b);
        BKE_lib_id_swap(nullptr, &from_b.id, &to_b.id, false, 0);
      }
      if (stage >= 1) {
        storage::exchange_separate_companion_payload(mod_a, to_mod_a);
        BKE_lib_id_swap(nullptr, &from_a.id, &to_a.id, false, 0);
      }
      stage = 0;
    }
    ~Exchange() { rollback(); }
  } exchange{first, second, *target_first, *target_second,
             first_candidate, second_candidate, target_first_mmd, target_second_mmd};
  const auto restored = [&]() {
    return matches(first, first_candidate, a) && matches(second, second_candidate, b) &&
           matches(*target_first, target_first_mmd, empty_a) &&
           matches(*target_second, target_second_mmd, empty_b) &&
           !first.runtime->edit_mesh && !second.runtime->edit_mesh;
  };
  exchange.first();
  if (!matches(*target_first, target_first_mmd, a)) return false;
  exchange.rollback();
  if (!restored()) return false;
  if (fault == 1) {
    std::fprintf(stderr, "[BSE_SEPARATE] native_exchange_fault_after=1 rollback=1 publish=0\n");
    return false;
  }

  exchange.first();
  exchange.second();
  if (!matches(*target_first, target_first_mmd, a) ||
      !matches(*target_second, target_second_mmd, b)) return false;
  target_first->runtime->edit_mesh = wrapper;
  const bool wrapper_matches = target_first->runtime->edit_mesh->bm == &remaining &&
                               !target_second->runtime->edit_mesh;
  target_first->runtime->edit_mesh.reset();
  exchange.rollback();
  if (!wrapper_matches || !restored()) return false;
  if (fault == 2) {
    std::fprintf(stderr, "[BSE_SEPARATE] native_exchange_fault_after=2 rollback=1 publish=0\n");
    return false;
  }
  std::fprintf(stderr, "[BSE_SEPARATE] native_exchange_rollback=2 publish=0\n");

  /* Successful detached handoff. The ordinary native modifier destructor
   * may now own the verified graphs, not the allocation journal. */
  exchange.first();
  exchange.second();
  if (!matches(*target_first, target_first_mmd, a) ||
      !matches(*target_second, target_second_mmd, b) ||
      !separate_modifier_pair_provenance_valid(target_first_mmd, target_second_mmd, ledger))
  {
    return false;
  }
  const auto inv_a = inspect_storage(target_first_mmd, *target_first, true);
  const auto inv_b = inspect_storage(target_second_mmd, *target_second, true);
  if (inv_a.rejected || inv_b.rejected ||
      inv_a.binding != bke::multires_owner::Binding::Matched ||
      inv_b.binding != bke::multires_owner::Binding::Matched)
  {
    return false;
  }
  const char *main_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_MAIN_V01");
  const bool rehearse_main = main_flag && main_flag[0] == '1' && main_flag[1] == '\0';
  if (rehearse_main && !mesh_separate_isolated_main_probe(*target_first, *target_second)) {
    return false;
  }
  const char *material_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_MATERIAL_V01");
  const bool rehearse_material = material_flag && material_flag[0] == '1' && material_flag[1] == '\0';
  if (rehearse_material && !mesh_separate_material_reference_probe(main, source, *target_first, *target_second)) {
    return false;
  }
  const char *object_material_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_OBJECT_MATERIAL_V01");
  const bool rehearse_object_material = object_material_flag && object_material_flag[0] == '1' &&
                                        object_material_flag[1] == '\0';
  if (rehearse_object_material &&
      (!rehearse_material || !original_editmesh.bm ||
       !mesh_separate_object_material_probe(main, source_object, source, *original_editmesh.bm,
                                            remaining, *target_first, *target_second)))
  {
    return false;
  }
  const char *identity_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_IDENTITY_V01");
  const bool rehearse_identity = identity_flag && identity_flag[0] == '1' && identity_flag[1] == '\0';
  const char *nonempty_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_NONEMPTY_IDENTITY_V01");
  const bool nonempty_identity = nonempty_flag && nonempty_flag[0] == '1' && nonempty_flag[1] == '\0';
  if (rehearse_identity &&
      !mesh_separate_stable_identity_probe(*target_first, nonempty_identity ? &source_snapshot : nullptr))
  {
    return false;
  }
  const char *cumulative_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_CUMULATIVE_V01");
  if (cumulative_flag && cumulative_flag[0] == '1' && cumulative_flag[1] == '\0') {
    const auto *live_payload = reinterpret_cast<const MultiresModifierData *>(
        BKE_modifiers_findby_type(&source_object, eModifierType_Multires));
    if (!live_payload ||
        !mesh_separate_cumulative_transaction_probe(source_snapshot, *target_first, *target_second,
                                                    target_first_mmd, target_second_mmd, wrapper, source, source_object, ledger,
                                                    *live_payload, census))
    {
      return false;
    }
  }
  /* Allocate the receiving bundle and record exact correction words while
   * the ledger and reversible exchange still own the allocations. */
  std::unique_ptr<SeparatePreparedPair> handoff;
  if (prepared) {
    const auto *live_payload = reinterpret_cast<const MultiresModifierData *>(
        BKE_modifiers_findby_type(&source_object, eModifierType_Multires));
    if (*prepared || !G.background || !live_payload ||
        !correction_stage_present(*live_payload) || live_payload->totlvl != 3 ||
        source.corners_num != 32 || target_first->corners_num != 16 ||
        target_second->corners_num != 16 || !original_editmesh.bm)
      return false;
    handoff = std::make_unique<SeparatePreparedPair>();
    handoff->source_object = &source_object;
    handoff->source_mesh = &source;
    handoff->source_edit = &original_editmesh;
    handoff->source_bm = original_editmesh.bm;
    handoff->object_uid = source_object.id.session_uid;
    handoff->mesh_uid = source.id.session_uid;
    handoff->modifier_uid = live_payload->modifier.persistent_uid;
    SeparatePreparedPair::copy_settings(handoff->first_payload, target_first_mmd);
    SeparatePreparedPair::copy_settings(handoff->second_payload, target_second_mmd);
    if (!mesh_separate_correction_words(source, *live_payload, handoff->source_words) ||
        !mesh_separate_correction_words(*target_first, target_first_mmd, handoff->first_words) ||
        !mesh_separate_correction_words(*target_second, target_second_mmd, handoff->second_words))
      return false;
  }
  /* No further fallible admission after this point. Detached shells own
   * their moved native data; the old candidate descriptors are empty. */
  ledger.release_all_to_owner();
  exchange.stage = 0;
  if (handoff) {
    storage::exchange_separate_companion_payload(target_first_mmd, handoff->first_payload);
    storage::exchange_separate_companion_payload(target_second_mmd, handoff->second_payload);
    handoff->first.reset(target_first.release());
    handoff->second.reset(target_second.release());
    wrapper->bm = nullptr; /* The prepared owner, not the borrowed wrapper, owns this BMesh. */
    handoff->remaining.reset(remaining_owner.release());
    *prepared = std::move(handoff);
    std::fprintf(stderr, "[BSE_SEPARATE] native_exchange_handoff=1 editmesh_handoff=1 publish=0\n");
    return true;
  }
  /* Transfer the BMesh to the private native wrapper explicitly. Unlike
   * shared_ptr destruction, the native Edit Mesh free API releases bm. */
  wrapper->bm = remaining_owner.release();
  target_first->runtime->edit_mesh = wrapper;
  BKE_editmesh_free_data(wrapper.get());
  wrapper->bm = nullptr;
  target_first->runtime->edit_mesh.reset();
  clear(target_second_mmd);
  clear(target_first_mmd);
  std::fprintf(stderr, "[BSE_SEPARATE] native_exchange_handoff=1 editmesh_handoff=1 publish=0\n");
  return true;
}

/* SEP09H1: copy two disconnected, completely selected/unselected
 * face components directly into empty private BMeshes. Each corner's
 * native displacement/visibility/mask is copied once, not first to a
 * complete scratch BMesh and then again to the separated scratch.
 * No general connected cut or loose geometry is admitted here.
 * BM_mesh_copy_arrays temporarily writes source vertex/edge indices;
 * restore every index and the dirty mask on all exits. Selection history,
 * UV selection and custom-normal publication are NOT certified by this
 * diagnostic. No private candidate is promoted to the live Edit Mesh. */
static bool mesh_separate_copy_disconnected_probe(BMesh &source,
                                                 BMesh &remaining,
                                                 BMesh &separated)
{
  if (source.lnor_spacearr || source.uv_select_sync_valid ||
      CustomData_has_layer_named(&source.ldata, CD_PROP_INT16_2D, "custom_normal") ||
      remaining.totvert || remaining.totedge || remaining.totface ||
      separated.totvert || separated.totedge || separated.totface)
  {
    return false;
  }
  struct Part {
    std::vector<BMVert *> verts;
    std::vector<BMEdge *> edges;
    std::vector<BMFace *> faces;
    int loops = 0;
  };
  Part parts[2];
  std::unordered_map<const BMVert *, int> vertex_part;
  std::unordered_map<const BMEdge *, int> edge_part;
  vertex_part.reserve(source.totvert);
  edge_part.reserve(source.totedge);
  const auto claim = [](auto &map, const auto *elem, int side) {
    const auto [it, inserted] = map.emplace(elem, side);
    return inserted || it->second == side;
  };
  BMIter iter;
  BMFace *face;
  BM_ITER_MESH (face, &iter, &source, BM_FACES_OF_MESH) {
    const int side = BM_elem_flag_test(face, BM_ELEM_SELECT) ? 1 : 0;
    Part &part = parts[side];
    part.faces.push_back(face);
    part.loops += face->len;
    BMLoop *loop = BM_FACE_FIRST_LOOP(face);
    const BMLoop *first = loop;
    do {
      if (!claim(vertex_part, loop->v, side) || !claim(edge_part, loop->e, side)) {
        return false; /* A cut shares an edge or vertex with the other child. */
      }
    } while ((loop = loop->next) != first);
  }
  if (parts[0].faces.empty() || parts[1].faces.empty() ||
      vertex_part.size() != size_t(source.totvert) ||
      edge_part.size() != size_t(source.totedge) ||
      parts[0].loops + parts[1].loops != source.totloop)
  {
    return false;
  }

  /* Allocate all source-index backup storage before native subset copies. */
  struct IndexRestore {
    BMesh &bm;
    const char dirty;
    std::vector<std::pair<BMVert *, int>> verts;
    std::vector<std::pair<BMEdge *, int>> edges;
    ~IndexRestore()
    {
      for (const auto &[v, index] : verts) BM_elem_index_set(v, index);
      for (const auto &[e, index] : edges) BM_elem_index_set(e, index);
      bm.elem_index_dirty = dirty;
    }
  } restore{source, source.elem_index_dirty, {}, {}};
  restore.verts.reserve(source.totvert);
  restore.edges.reserve(source.totedge);
  BMVert *vert;
  BM_ITER_MESH (vert, &iter, &source, BM_VERTS_OF_MESH) {
    const auto it = vertex_part.find(vert);
    if (it == vertex_part.end() ||
        int(BM_elem_flag_test(vert, BM_ELEM_SELECT) != 0) != it->second) return false;
    parts[it->second].verts.push_back(vert);
    restore.verts.emplace_back(vert, BM_elem_index_get(vert));
  }
  BMEdge *edge;
  BM_ITER_MESH (edge, &iter, &source, BM_EDGES_OF_MESH) {
    const auto it = edge_part.find(edge);
    if (it == edge_part.end() ||
        int(BM_elem_flag_test(edge, BM_ELEM_SELECT) != 0) != it->second) return false;
    parts[it->second].edges.push_back(edge);
    restore.edges.emplace_back(edge, BM_elem_index_get(edge));
  }
  for (int side = 0; side < 2; side++) {
    BMesh &dst = side == 0 ? remaining : separated;
    Part &part = parts[side];
    const BMAllocTemplate allocsize{int(part.verts.size()), int(part.edges.size()),
                                    part.loops, int(part.faces.size())};
    BM_mesh_copy_init_customdata(&dst, &source, &allocsize);
    BM_mesh_copy_arrays(&source, &dst,
                        part.verts.data(), uint(part.verts.size()),
                        part.edges.data(), uint(part.edges.size()),
                        part.faces.data(), uint(part.faces.size()));
    dst.selectmode = source.selectmode;
    dst.shapenr = source.shapenr;
    if (dst.totvert != allocsize.totvert || dst.totedge != allocsize.totedge ||
        dst.totloop != allocsize.totloop || dst.totface != allocsize.totface)
    {
      return false;
    }
  }
  return true;
}

/* PERF02-F1: translate persistent corner identities to source directory
 * indices in destination Mesh order. Unlike sorted partition witnesses,
 * these indices preserve the actual native descriptor order. */
static bool mesh_separate_high_partition_indices(
    const std::vector<int> &source,
    const std::vector<int> &first,
    const std::vector<int> &second,
    std::vector<size_t> &r_first,
    std::vector<size_t> &r_second)
try
{
  if (&r_first == &r_second || first.empty() || second.empty() ||
      first.size() > source.size() || second.size() != source.size() - first.size()) {
    return false;
  }
  std::vector<std::pair<int, size_t>> lookup;
  lookup.reserve(source.size());
  for (size_t i = 0; i < source.size(); ++i) {
    if (source[i] <= 0) return false;
    lookup.emplace_back(source[i], i);
  }
  std::sort(lookup.begin(), lookup.end());
  for (size_t i = 1; i < lookup.size(); ++i) {
    if (lookup[i - 1].first == lookup[i].first) return false;
  }
  std::vector<unsigned char> seen(source.size(), 0);
  std::vector<size_t> a, b;
  const auto map = [&](const std::vector<int> &ids, std::vector<size_t> &out) {
    out.reserve(ids.size());
    for (const int id : ids) {
      const auto it = std::lower_bound(lookup.begin(), lookup.end(),
                                       std::make_pair(id, size_t(0)));
      if (it == lookup.end() || it->first != id || seen[it->second]) return false;
      seen[it->second] = 1;
      out.push_back(it->second);
    }
    return true;
  };
  if (!map(first, a) || !map(second, b)) return false;
  r_first.swap(a);
  r_second.swap(b);
  return true;
}
catch (...) {
  return false;
}

/* SEP06: opt-in, bounded detached preparation experiment for Selection.
 * Run before the ordinary operator allocates a Main object or deletes any
 * live topology. BM_mesh_copy can refresh source index caches, but no
 * authoritative geometry, selection or layer payload is changed here.
 * Candidates are discarded even on success: this is not publication. */
static bool mesh_separate_checkpoint_idle(const bContext *C, const Object &object);

static const char *mesh_separate_prepare_selected_probe(
    bContext *C, Object &object, BMesh &live_bm, Main &main,
    std::unique_ptr<SeparatePreparedPair> *prepared = nullptr)
try
{
  using namespace bke::multires_layers;
  const char *flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_PREPARE_V01");
  const char *direct_high_flag = BLI_getenv("BLENDER_MULTIRES_HIGH_SEPARATE_DIRECT_STAGE_V01");
  const bool direct_high = direct_high_flag && std::strcmp(direct_high_flag, "1") == 0;
  const char *converted_only_flag = BLI_getenv("BLENDER_MULTIRES_HIGH_SEPARATE_CONVERTED_STAGE_ONLY");
  const bool converted_only = converted_only_flag && std::strcmp(converted_only_flag, "1") == 0;
  if (converted_only && (direct_high || !flag || std::strcmp(flag, "1") != 0)) {
    return "Separate converted-stage-only requires private preparation without direct live-face staging";
  }
  if (!direct_high && (!flag || flag[0] != '1' || flag[1] != '\0')) {
    return nullptr;
  }
  auto *mmd = reinterpret_cast<MultiresModifierData *>(
      BKE_modifiers_findby_type(&object, eModifierType_Multires));
  if (!mmd || !has_persistent_companions(*mmd) || mmd->totlvl == 0) {
    return nullptr;
  }
  Mesh *mesh = id_cast<Mesh *>(object.data);
  const bool corrected = correction_stage_present(*mmd);
  if (prepared && (!G.background || !corrected || *prepared || mmd->totlvl != 3 ||
                   !mesh || mesh->corners_num != 32 || mesh->faces_num != 8))
    return "Separate prepared pair requires the corrected disconnected L3 fixture";
  int multires_count = 0;
  for (const ModifierData &md : object.modifiers) {
    multires_count += md.type == eModifierType_Multires;
  }
  if (!mesh || multires_count != 1 || ID_REAL_USERS(&mesh->id) > 1 ||
      CustomData_external_test(&mesh->corner_data, CD_MDISPS))
  {
    return "Separate preparation requires independent internal Multires ownership";
  }
  const BMEditMesh *original_editmesh = mesh->runtime->edit_mesh.get();
  if (!original_editmesh || original_editmesh->bm != &live_bm) {
    return "Separate preparation requires the original Edit Mesh authority";
  }
  if (mesh->key || mmd->totlvl < 1 || mmd->totlvl > 13 ||
      live_bm.totface != mesh->faces_num ||
      live_bm.totvert != mesh->verts_num || live_bm.totedge != mesh->edges_num ||
      live_bm.totloop != mesh->corners_num)
  {
    return "Separate preparation requires a layered cage without shape keys and with unchanged element counts";
  }
  for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
    if (layer.base_deltas || layer.base_verts_num) {
      return "Separate preparation does not yet admit base layer deltas";
    }
  }
  /* Explicitly bound this additional diagnostic copy; not a hard RSS cap. */
  const int64_t side = (int64_t(1) << (mmd->totlvl - 1)) + 1;
  if (mesh->corners_num <= 0 ||
      (!direct_high && (int64_t(mesh->corners_num) * side * side > 1048576 ||
                        mmd->sculpt_layers.count() > 8)))
  {
    return "Separate preparation exceeds the diagnostic fixture scope";
  }
  const auto inventory = inspect_storage(*mmd, *mesh, true);
  if (inventory.rejected || inventory.binding != bke::multires_owner::Binding::Matched ||
      (!corrected && !compatible(*mmd, *mesh)))
  {
    return "Separate preparation requires a valid source payload binding";
  }
  /* Equal element counts alone do not prove that the live cage still
   * represents the persisted displacement frames. Check positions and
   * oriented face loops by identity before making any private copies.
   * Creases are also compared below because they affect limit frames.
   * Other edited attributes still need further coverage. */
  const auto point_reader = mesh->attributes().lookup<int>(vertex_id_attribute,
                                                            bke::AttrDomain::Point);
  const int vertex_offset = CustomData_get_offset_named(
      &live_bm.vdata, CD_PROP_INT32, vertex_id_attribute);
  const int corner_offset = CustomData_get_offset_named(
      &live_bm.ldata, CD_PROP_INT32, corner_id_attribute);
  if (!point_reader || vertex_offset < 0 || corner_offset < 0) {
    return "Separate preparation requires stable vertex and corner identities";
  }
  const VArraySpan<int> point_ids(point_reader.varray);
  if (point_ids.size() != mesh->verts_num) {
    return "Separate preparation has an invalid vertex identity extent";
  }
  for (const int index : point_ids.index_range()) {
    if (point_ids[index] != index + 1) {
      return "Separate preparation requires the canonical vertex binding";
    }
  }
  const auto vertex_crease = mesh->attributes().lookup<float>("crease_vert", bke::AttrDomain::Point);
  const auto edge_crease = mesh->attributes().lookup<float>("crease_edge", bke::AttrDomain::Edge);
  const int vertex_crease_offset = CustomData_get_offset_named(&live_bm.vdata, CD_PROP_FLOAT, "crease_vert");
  const int edge_crease_offset = CustomData_get_offset_named(&live_bm.edata, CD_PROP_FLOAT, "crease_edge");
  if (bool(vertex_crease) != (vertex_crease_offset >= 0) ||
      bool(edge_crease) != (edge_crease_offset >= 0) ||
      (vertex_crease && vertex_crease.varray.size() != mesh->verts_num) ||
      (edge_crease && edge_crease.varray.size() != mesh->edges_num))
  {
    return "Separate preparation requires matching crease storage";
  }
  const auto crease_matches = [](float a, float b) {
    return std::isfinite(a) && std::isfinite(b) && std::memcmp(&a, &b, sizeof(float)) == 0;
  };
  const Span<float3> positions = mesh->vert_positions();
  Array<bool> seen_verts(mesh->verts_num, false);
  BMIter iter;
  BMVert *vert;
  BM_ITER_MESH (vert, &iter, &live_bm, BM_VERTS_OF_MESH) {
    const int id = BM_ELEM_CD_GET_INT(vert, vertex_offset);
    if (id <= 0 || id > mesh->verts_num || seen_verts[id - 1] ||
        std::memcmp(vert->co, &positions[id - 1][0], sizeof(float[3])) != 0)
    {
      return "Separate preparation detected a changed or ambiguous cage vertex";
    }
    if (vertex_crease && !crease_matches(vertex_crease.varray[id - 1],
                                         BM_ELEM_CD_GET_FLOAT(vert, vertex_crease_offset))) {
      return "Separate preparation detected changed vertex crease";
    }
    seen_verts[id - 1] = true;
  }
  /* Include loose edges, not just edges already certified by face cycles.
   * Endpoint identities must form a bijection with the original edge array. */
  using EdgeKey = std::pair<int, int>;
  std::vector<std::pair<EdgeKey, int>> edge_lookup;
  edge_lookup.reserve(mesh->edges_num);
  const auto edge_key = [](int a, int b) -> EdgeKey {
    return {std::min(a, b), std::max(a, b)};
  };
  const Span<int2> edges = mesh->edges();
  for (const int index : edges.index_range()) {
    const int2 endpoints = edges[index];
    if (endpoints[0] < 0 || endpoints[1] < 0 || endpoints[0] >= mesh->verts_num ||
        endpoints[1] >= mesh->verts_num || endpoints[0] == endpoints[1]) {
      return "Separate preparation detected invalid source edge";
    }
    edge_lookup.emplace_back(edge_key(endpoints[0] + 1, endpoints[1] + 1), index);
  }
  std::sort(edge_lookup.begin(), edge_lookup.end());
  if (std::adjacent_find(edge_lookup.begin(), edge_lookup.end(), [](const auto &a, const auto &b) {
        return a.first == b.first;
      }) != edge_lookup.end()) {
    return "Separate preparation detected ambiguous source edges";
  }
  Array<bool> seen_edges(mesh->edges_num, false);
  BMEdge *edge;
  BM_ITER_MESH (edge, &iter, &live_bm, BM_EDGES_OF_MESH) {
    const EdgeKey key = edge_key(BM_ELEM_CD_GET_INT(edge->v1, vertex_offset),
                                 BM_ELEM_CD_GET_INT(edge->v2, vertex_offset));
    const auto found = std::lower_bound(edge_lookup.begin(), edge_lookup.end(),
                                        std::pair<EdgeKey, int>{key, -1});
    if (found == edge_lookup.end() || found->first != key || seen_edges[found->second]) {
      return "Separate preparation detected changed or ambiguous edge topology";
    }
    if (edge_crease && !crease_matches(edge_crease.varray[found->second],
                                       BM_ELEM_CD_GET_FLOAT(edge, edge_crease_offset))) {
      return "Separate preparation detected changed edge crease";
    }
    seen_edges[found->second] = true;
  }
  std::vector<std::pair<int, int>> corner_lookup;
  corner_lookup.reserve(mesh->corners_num);
  for (int corner = 0; corner < mesh->corners_num; corner++) {
    corner_lookup.emplace_back(mmd->sculpt_corner_ids[corner], corner);
  }
  std::sort(corner_lookup.begin(), corner_lookup.end());
  const auto *source_base = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh->corner_data, CD_MDISPS));
  if (!source_base ||
      MEM_allocN_len(source_base) < size_t(mesh->corners_num) * sizeof(MDisps))
  {
    return "Separate preparation requires native displacement storage";
  }
  const auto *source_masks = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh->corner_data, CD_GRID_PAINT_MASK));
  const bool live_masks = CustomData_has_layer(&live_bm.ldata, CD_GRID_PAINT_MASK);
  if (bool(source_masks) != live_masks ||
      (source_masks && MEM_allocN_len(source_masks) <
                           size_t(mesh->corners_num) * sizeof(GridPaintMask)))
  {
    return "Separate preparation requires matching native mask storage";
  }
  const int area = int(side * side);
  const size_t page_bytes = size_t(area) * sizeof(float[3]);
  const size_t hidden_bytes = size_t((area + 31) / 32) * sizeof(BLI_bitmap);
  const Span<int> corner_verts = mesh->corner_verts();
  const Span<int> corner_faces = mesh->corner_to_face_map();
  const auto faces = mesh->faces();
  Array<bool> seen_corners(mesh->corners_num, false);
  bke::multires_layer_residual::SeparateOwnedPages live_pages;
  std::vector<int> selected_ids, remaining_ids;
  BMFace *face;
  BM_ITER_MESH (face, &iter, &live_bm, BM_FACES_OF_MESH) {
    BMLoop *loop = BM_FACE_FIRST_LOOP(face);
    const BMLoop *first_loop = loop;
    do {
      const int id = BM_ELEM_CD_GET_INT(loop, corner_offset);
      const auto found = std::lower_bound(corner_lookup.begin(), corner_lookup.end(),
                                          std::pair<int, int>{id, -1});
      if (found == corner_lookup.end() || found->first != id || seen_corners[found->second]) {
        return "Separate preparation detected an ambiguous face corner";
      }
      const int corner = found->second;
      const IndexRange source_face = faces[corner_faces[corner]];
      const int next_corner = corner == source_face.last() ? source_face.start() : corner + 1;
      if (face->len != source_face.size() ||
          BM_ELEM_CD_GET_INT(loop->v, vertex_offset) != corner_verts[corner] + 1 ||
          BM_ELEM_CD_GET_INT(loop->next, corner_offset) != mmd->sculpt_corner_ids[next_corner])
      {
        return "Separate preparation detected changed face topology or orientation";
      }
      const auto *live_grid = static_cast<const MDisps *>(
          CustomData_bmesh_get(&live_bm.ldata, loop->head.data, CD_MDISPS));
      const MDisps &stored_grid = source_base[corner];
      const auto valid_grid = [&](const MDisps &grid) {
        return grid.level == mmd->totlvl && grid.totdisp == area && grid.disps &&
               MEM_allocN_len(grid.disps) >= page_bytes &&
               (!grid.hidden || MEM_allocN_len(grid.hidden) >= hidden_bytes);
      };
      if (!live_grid || !valid_grid(*live_grid) || !valid_grid(stored_grid) ||
          std::memcmp(live_grid->disps, stored_grid.disps, page_bytes) != 0 ||
          bool(live_grid->hidden) != bool(stored_grid.hidden) ||
          (live_grid->hidden &&
           std::memcmp(live_grid->hidden, stored_grid.hidden, hidden_bytes) != 0))
      {
        return "Separate preparation detected invalid or changed native displacement";
      }
      if (!live_pages.add(live_grid->disps) || !live_pages.add(live_grid->hidden)) {
        return "Separate preparation refused aliased live BMesh displacement or visibility";
      }
      if (source_masks) {
        const auto *live_mask = static_cast<const GridPaintMask *>(
            CustomData_bmesh_get(&live_bm.ldata, loop->head.data, CD_GRID_PAINT_MASK));
        const GridPaintMask &stored = source_masks[corner];
        if (!live_mask || bool(live_mask->data) != bool(stored.data)) {
          return "Separate preparation detected changed native mask storage";
        }
        if (!live_pages.add(live_mask->data)) {
          return "Separate preparation refused aliased live BMesh mask";
        }
        if (stored.data) {
          if (stored.level < 1 || stored.level > unsigned(mmd->totlvl) ||
              live_mask->level != stored.level)
          {
            return "Separate preparation detected changed native mask level";
          }
          const size_t mask_side = (size_t(1) << (stored.level - 1)) + 1;
          const size_t mask_bytes = mask_side * mask_side * sizeof(float);
          if (MEM_allocN_len(stored.data) < mask_bytes ||
              MEM_allocN_len(live_mask->data) < mask_bytes ||
              std::memcmp(stored.data, live_mask->data, mask_bytes) != 0)
          {
            return "Separate preparation detected invalid or changed native mask";
          }
        }
      }
      if (direct_high) {
        (BM_elem_flag_test(face, BM_ELEM_SELECT) ? selected_ids : remaining_ids).push_back(id);
      }
      seen_corners[corner] = true;
    } while ((loop = loop->next) != first_loop);
  }

  if (direct_high) {
    if (prepared || !mesh_separate_checkpoint_idle(C, object) ||
        !high_stack_transfer_allowed(*mmd) ||
        !separate_source_ownership_valid(*mesh, *mmd, &live_pages)) {
      return "Separate direct High staging refused source authority";
    }
    std::vector<int> source_ids(mmd->sculpt_corner_ids,
                                mmd->sculpt_corner_ids + mesh->corners_num);
    std::vector<size_t> first_map, second_map;
    if (!mesh_separate_high_partition_indices(source_ids, selected_ids, remaining_ids,
                                              first_map, second_map)) {
      return "Separate direct High staging refused partition";
    }
    size_t fail_before_layer = 0;
    if (const char *fault = BLI_getenv("BLENDER_MULTIRES_HIGH_SEPARATE_STAGE_FAIL")) {
      for (const char *digit = fault; *digit; ++digit) {
        if (*digit < '0' || *digit > '9' ||
            fail_before_layer > (size_t(1000000) - size_t(*digit - '0')) / 10) {
          return "Separate direct High staging fault index invalid";
        }
        fail_before_layer = fail_before_layer * 10 + size_t(*digit - '0');
      }
      if (!fail_before_layer) return "Separate direct High staging fault index must be positive";
    }
    const auto started = std::chrono::steady_clock::now();
    const size_t baseline = MEM_get_memory_in_use();
    MEM_reset_peak_memory();
    /* F3-C: independently stage native masks and base visibility in partition
     * order. No CustomData ownership is published by this diagnostic. */
    struct CompanionPages {
      std::vector<unsigned char *> pages;
      ~CompanionPages()
      {
        for (unsigned char *page : pages) MEM_delete(page);
      }
      bool copy(const void *source, const size_t bytes)
      {
        if (!source) return true;
        if (MEM_allocN_len(source) < bytes) return false;
        unsigned char *page = MEM_new_array_uninitialized<unsigned char>(bytes, "High Separate companion");
        if (!page) return false;
        pages.push_back(page); /* capacity reserved before allocation */
        std::memcpy(page, source, bytes);
        return std::memcmp(page, source, bytes) == 0;
      }
    } companions;
    companions.pages.reserve(size_t(mesh->corners_num) * 2);
    for (const auto *indices : {&first_map, &second_map}) {
      for (const size_t index : *indices) {
        if (index >= size_t(mesh->corners_num) ||
            !companions.copy(source_base[index].hidden, hidden_bytes)) {
          return "Separate direct High staging refused native visibility";
        }
        if (source_masks && source_masks[index].data) {
          const GridPaintMask &mask = source_masks[index];
          if (mask.level < 1 || mask.level > unsigned(mmd->totlvl)) {
            return "Separate direct High staging refused native mask level";
          }
          const size_t side = (size_t(1) << (mask.level - 1)) + 1;
          if (!companions.copy(mask.data, side * side * sizeof(float))) {
            return "Separate direct High staging refused native mask";
          }
        }
      }
    }
    if (!probe_high_separate_partition_with_rec(*mmd, *mesh, first_map, second_map,
                                                  fail_before_layer)) {
      return "Separate direct High staging refused REC binding or master stack";
    }
    const double seconds = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - started).count();
    std::fprintf(stderr, "[BSE_HIGH_SEPARATE_DIRECT_STAGE] first=%zu second=%zu rollback=1 publish=0 order=live_face fault=%zu seconds=%.6f baseline=%zu peak=%zu end=%zu\n",
                 first_map.size(), second_map.size(), fail_before_layer, seconds,
                 baseline, MEM_get_peak_memory(), MEM_get_memory_in_use());
    return "Separate direct High diagnostic completed without publication";
  }

  uint64_t payload_bytes = 0;
  for (const uint64_t bytes : inventory.bytes) {
    if (bytes > 128 * uint64_t(1024 * 1024) - payload_bytes) {
      return "Separate preparation exceeds the diagnostic payload budget";
    }
    payload_bytes += bytes;
  }

  /* Source-only refusal is safe: no candidate owning allocation exists yet. */
  if (!separate_source_ownership_valid(*mesh, *mmd, &live_pages)) {
    return "Separate preparation refused aliased source ownership";
  }

  const auto free_mesh = [](Mesh *value) { BKE_id_free(nullptr, value); };
  using MeshOwner = std::unique_ptr<Mesh, decltype(free_mesh)>;
  using BMeshOwner = std::unique_ptr<BMesh, decltype(&BM_mesh_free)>;
  /* Disposable process only: guarded allocator peak is process-wide and
   * is not RSS, VRAM or a hard limit. Reset only for an explicitly
   * requested measurement, after admission and before scratch allocation. */
  const char *memory_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_MEMORY_V01");
  struct SeparateMemoryReceipt {
    bool enabled;
    size_t before;
    ~SeparateMemoryReceipt()
    {
      if (enabled) {
        std::fprintf(stderr,
                     "[BSE_SEPARATE_MEMORY] baseline=%zu peak=%zu end=%zu\n",
                     before, MEM_get_peak_memory(), MEM_get_memory_in_use());
      }
    }
  } memory_receipt{memory_flag && memory_flag[0] == '1' && memory_flag[1] == '\0', 0};
  if (memory_receipt.enabled) {
    memory_receipt.before = MEM_get_memory_in_use();
    MEM_reset_peak_memory();
  }
  const char *direct_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_DIRECT_SUBSET_V01");
  const bool direct_subset = direct_flag && direct_flag[0] == '1' && direct_flag[1] == '\0';
  MeshOwner source_mesh(BKE_mesh_copy_for_eval(*mesh), free_mesh);
  BMeshCreateParams create_params{};
  create_params.use_toolflags = !direct_subset;
  /* BM_mesh_copy also writes original vertex/edge/face indices and
   * clears their dirty bits. The diagnostic has no authority to alter
   * even these live caches. Restore the exact prior values on all exits. */
  const auto copy_remaining = [&]() -> BMesh * {
    struct RestoreIndices {
      BMesh &bm;
      const char dirty;
      std::vector<std::pair<BMHeader *, int>> values;
      ~RestoreIndices()
      {
        for (const auto &[header, index] : values) {
          header->index = index;
        }
        bm.elem_index_dirty = dirty;
      }
    } restore{live_bm, live_bm.elem_index_dirty, {}};
    restore.values.reserve(size_t(live_bm.totvert) + live_bm.totedge + live_bm.totface);
    BMIter iter;
    BMVert *vert;
    BMEdge *edge;
    BMFace *face;
    BM_ITER_MESH (vert, &iter, &live_bm, BM_VERTS_OF_MESH) {
      restore.values.emplace_back(&vert->head, BM_elem_index_get(vert));
    }
    BM_ITER_MESH (edge, &iter, &live_bm, BM_EDGES_OF_MESH) {
      restore.values.emplace_back(&edge->head, BM_elem_index_get(edge));
    }
    BM_ITER_MESH (face, &iter, &live_bm, BM_FACES_OF_MESH) {
      restore.values.emplace_back(&face->head, BM_elem_index_get(face));
    }
    return BM_mesh_copy(&live_bm);
  };
  BMeshOwner remaining(direct_subset ? BM_mesh_create(&bm_mesh_allocsize_default, &create_params) :
                                      copy_remaining(), BM_mesh_free);
  BMeshOwner separated(BM_mesh_create(&bm_mesh_allocsize_default, &create_params), BM_mesh_free);
  if (!source_mesh || !remaining || !separated) {
    return "Separate private preparation allocation failed";
  }
  if (direct_subset) {
    if (!mesh_separate_copy_disconnected_probe(live_bm, *remaining, *separated)) {
      return "Separate direct subset requires disconnected fully selected face components without loose geometry or custom normals";
    }
    std::fprintf(stderr, "[BSE_SEPARATE] direct_subset=1 native_corner_copies=%d publish=0\n", live_bm.totloop);
  }
  else {
    BM_mesh_elem_toolflags_ensure(remaining.get());
    BM_mesh_elem_toolflags_ensure(separated.get());
    BM_mesh_copy_init_customdata(separated.get(), remaining.get(), &bm_mesh_allocsize_default);
    BM_mesh_elem_hflag_disable_all(
        remaining.get(), BM_FACE | BM_EDGE | BM_VERT, BM_ELEM_TAG, false);
    BM_mesh_elem_hflag_enable_test(
        remaining.get(), BM_FACE | BM_EDGE | BM_VERT, BM_ELEM_TAG, true, false, BM_ELEM_SELECT);
    if (!BMO_op_callf(remaining.get(), BMO_FLAG_DEFAULTS & ~BMO_FLAG_RESPECT_HIDE,
                     "duplicate geom=%hvef dest=%p", BM_ELEM_TAG, separated.get()) ||
        !BMO_op_callf(remaining.get(), BMO_FLAG_DEFAULTS & ~BMO_FLAG_RESPECT_HIDE,
                     "delete geom=%hvef context=%i", BM_ELEM_TAG, DEL_FACES))
    {
      return "Separate private BMesh preparation failed";
    }
  }

  /* Finish and retire the separated scratch before allocating the other
   * candidate Mesh. The remaining BMesh is the only one needed by later
   * synchronization. Both conversions retain the same native settings and
   * mask path. No new live mutation or publication authority. */
  BMeshToMeshParams params{};
  MeshOwner second(BKE_mesh_copy_for_eval(*mesh), free_mesh);
  if (!second) {
    return "Separate private candidate allocation failed";
  }
  BM_mesh_bm_to_me(nullptr, separated.get(), second.get(), &params);
  separated.reset();
  MeshOwner first(BKE_mesh_copy_for_eval(*mesh), free_mesh);
  if (!first) {
    return "Separate private candidate allocation failed";
  }
  BM_mesh_bm_to_me(nullptr, remaining.get(), first.get(), &params);
  /* Release both BMesh scratch copies normally. The optional sync witness
   * retains only the remaining BMesh, increasing transient memory explicitly. */
  const char *sync_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_SYNC_V01");
  const bool sync_remaining = sync_flag && sync_flag[0] == '1' && sync_flag[1] == '\0';
  const char *flush_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_FLUSH_V01");
  const bool verify_flush = flush_flag && flush_flag[0] == '1' && flush_flag[1] == '\0';
  const char *transfer_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_TRANSFER_V01");
  const bool transfer_native = transfer_flag && transfer_flag[0] == '1' && transfer_flag[1] == '\0';
  const char *main_probe_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_MAIN_V01");
  if (main_probe_flag && main_probe_flag[0] == '1' && main_probe_flag[1] == '\0' &&
      !transfer_native)
  {
    return "Separate isolated Main rehearsal requires native transfer";
  }
  const bool rehearse_main = main_probe_flag && main_probe_flag[0] == '1' && main_probe_flag[1] == '\0';
  if (prepared && (!transfer_native || rehearse_main))
    return "Separate prepared pair requires cumulative native transfer";
  const char *material_probe_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_MATERIAL_V01");
  const bool rehearse_material = material_probe_flag && material_probe_flag[0] == '1' &&
                                  material_probe_flag[1] == '\0';
  if (rehearse_material &&
      (!transfer_native || rehearse_main))
  {
    return "Separate material reference rehearsal requires native transfer without isolated Main";
  }
  const char *object_material_probe_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_OBJECT_MATERIAL_V01");
  if (object_material_probe_flag && object_material_probe_flag[0] == '1' &&
      object_material_probe_flag[1] == '\0' &&
      !rehearse_material)
  {
    return "Separate Object material rehearsal requires Mesh material reference rehearsal";
  }
  const char *identity_probe_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_IDENTITY_V01");
  const bool rehearse_identity = identity_probe_flag && identity_probe_flag[0] == '1' &&
                                  identity_probe_flag[1] == '\0';
  if (rehearse_identity &&
      !transfer_native)
  {
    return "Separate stable identity rehearsal requires native transfer";
  }
  const char *nonempty_identity_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_NONEMPTY_IDENTITY_V01");
  if (nonempty_identity_flag && nonempty_identity_flag[0] == '1' &&
      nonempty_identity_flag[1] == '\0' &&
      !rehearse_identity)
  {
    return "Separate nonempty identity rehearsal requires stable identity rehearsal";
  }
  const char *cumulative_probe_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_CUMULATIVE_V01");
  if (cumulative_probe_flag && cumulative_probe_flag[0] == '1' && cumulative_probe_flag[1] == '\0' &&
      (!transfer_native || rehearse_main ||
       rehearse_material))
  {
    return "Separate cumulative rehearsal requires native transfer and reference-free candidates";
  }
  if (transfer_native && (!sync_remaining || !verify_flush)) {
    return "Separate native transfer requires synchronization and detached flush";
  }
  if (verify_flush && !sync_remaining) {
    return "Separate detached flush requires detached synchronization";
  }
  if (!sync_remaining) {
    remaining.reset();
  }
  const auto corner_ids = [](const Mesh &part, std::vector<int> &ids) {
    const auto reader = part.attributes().lookup<int>(corner_id_attribute, bke::AttrDomain::Corner);
    if (!reader) {
      return false;
    }
    const VArraySpan<int> values(reader.varray);
    if (values.size() != part.corners_num) {
      return false;
    }
    ids.assign(values.begin(), values.end());
    return true;
  };
  std::vector<int> original_ids, first_ids, second_ids;
  if (!corner_ids(*source_mesh, original_ids) || !corner_ids(*first, first_ids) ||
      !corner_ids(*second, second_ids) ||
      !bke::multires_layer_residual::separate_corner_partition_valid(
          original_ids, first_ids, second_ids))
  {
    return "Separate private candidates do not partition the source corner identities";
  }

  /* Opt-in mapping witness only: do not change native ownership here.
   * Re-read Mesh order because the existing partition witness may sort IDs. */
  const char *high_map_flag = BLI_getenv("BLENDER_MULTIRES_HIGH_SEPARATE_MAP_V01");
  const char *stage_flag = BLI_getenv("BLENDER_MULTIRES_HIGH_SEPARATE_STAGE_V01");
  const bool stage = stage_flag && std::strcmp(stage_flag, "1") == 0;
  if (converted_only && (!stage || prepared)) {
    return "Separate converted-stage-only requires the detached staging diagnostic";
  }
  if (stage || (high_map_flag && high_map_flag[0] == '1' && high_map_flag[1] == '\0')) {
    std::vector<int> src_order, first_order, second_order;
    std::vector<size_t> first_map, second_map;
    if (!corner_ids(*source_mesh, src_order) || !corner_ids(*first, first_order) ||
        !corner_ids(*second, second_order) ||
        !mesh_separate_high_partition_indices(
            src_order, first_order, second_order, first_map, second_map)) {
      return "Separate High corner mapping refused";
    }
    /* F3-D: certify cyclic corner orientation in the converted Mesh,
     * not the iteration order of the source BMesh. */
    const auto orientation_matches = [&](const Mesh &part,
                                         const std::vector<size_t> &mapping) {
      if (mapping.size() != size_t(part.corners_num)) return false;
      const auto source_faces = mesh->faces();
      const auto source_corner_faces = mesh->corner_to_face_map();
      const auto source_corner_verts = mesh->corner_verts();
      const auto part_corner_verts = part.corner_verts();
      const auto part_positions = part.vert_positions();
      const auto part_vertex_reader = part.attributes().lookup<int>(
          vertex_id_attribute, bke::AttrDomain::Point);
      if (!part_vertex_reader || source_corner_faces.size() != mesh->corners_num ||
          source_corner_verts.size() != mesh->corners_num ||
          part_corner_verts.size() != part.corners_num ||
          part_positions.size() != part.verts_num) {
        return false;
      }
      const VArraySpan<int> part_vertex_ids(part_vertex_reader.varray);
      if (part_vertex_ids.size() != part.verts_num) return false;
      for (const int face_index : part.faces().index_range()) {
        const IndexRange face = part.faces()[face_index];
        for (const int corner : face) {
          const size_t src = mapping[corner];
          if (src >= size_t(mesh->corners_num)) return false;
          const int source_face_index = source_corner_faces[src];
          const int old_vert = source_corner_verts[src];
          const int new_vert = part_corner_verts[corner];
          if (!source_faces.index_range().contains(source_face_index) ||
              old_vert < 0 || old_vert >= mesh->verts_num ||
              new_vert < 0 || new_vert >= part.verts_num ||
              part_vertex_ids[new_vert] != old_vert + 1 ||
              std::memcmp(&part_positions[new_vert][0], &positions[old_vert][0],
                          sizeof(float[3])) != 0) {
            return false;
          }
          const IndexRange original = source_faces[source_face_index];
          if (!original.contains(int(src)) || original.size() != face.size()) return false;
          const int next = corner == face.last() ? face.start() : corner + 1;
          const size_t expected = src == size_t(original.last()) ?
                                      size_t(original.start()) : src + 1;
          if (mapping[next] != expected) return false;
        }
      }
      return true;
    };
    if (!mmd->sculpt_corner_ids ||
        src_order.size() != size_t(mesh->corners_num) ||
        mmd->sculpt_corner_ids_num != mesh->corners_num ||
        MEM_allocN_len(mmd->sculpt_corner_ids) < src_order.size() * sizeof(int) ||
        !std::equal(src_order.begin(), src_order.end(), mmd->sculpt_corner_ids) ||
        !orientation_matches(*first, first_map) ||
        !orientation_matches(*second, second_map)) {
      return "Separate High converted Mesh orientation refused";
    }
    /* Negative witness: reversing a face with at least three corners must
     * fail the same validator used by the positive converted-Mesh path. */
    for (const auto *part : {first.get(), second.get()}) {
      const auto &mapping = part == first.get() ? first_map : second_map;
      for (const int face_index : part->faces().index_range()) {
        const IndexRange face = part->faces()[face_index];
        if (face.size() < 3) continue;
        auto reversed = mapping;
        std::swap(reversed[face.start()], reversed[face.start() + 1]);
        if (orientation_matches(*part, reversed)) {
          return "Separate High orientation negative witness failed";
        }
        break;
      }
    }
    if (stage) {
      size_t fail_before_layer = 0;
      if (const char *fault = BLI_getenv("BLENDER_MULTIRES_HIGH_SEPARATE_STAGE_FAIL")) {
        for (const char *digit = fault; *digit; ++digit) {
          if (*digit < '0' || *digit > '9' ||
              fail_before_layer > (size_t(1000000) - size_t(*digit - '0')) / 10) {
            return "Separate High staging fault index invalid";
          }
          fail_before_layer = fail_before_layer * 10 + size_t(*digit - '0');
        }
        if (!fail_before_layer) return "Separate High staging fault index must be positive";
      }
      if (!mesh_separate_checkpoint_idle(C, object) || !high_stack_transfer_allowed(*mmd) ||
          !probe_high_separate_partition_with_rec(*mmd, *mesh, first_map, second_map,
                                                  fail_before_layer)) {
        return "Separate High detached staging refused";
      }
      std::fprintf(stderr, "[BSE_HIGH_SEPARATE_STAGE] rollback=1 publish=0 fault=%zu\n",
                   fail_before_layer);
    }
    std::fprintf(stderr, "[BSE_HIGH_SEPARATE_MAP] first=%zu second=%zu publish=0\n",
                 first_map.size(), second_map.size());
    if (converted_only) {
      /* Check the actual converted CustomData, not temporary companion
       * buffers. One census catches aliases across both destinations and
       * any live source/BMesh owner. These are pre-rebase bytes only. */
      bke::multires_layer_residual::SeparateOwnedPages converted_pages;
      const auto independent = [&](const void *ptr) {
        return !live_pages.contains(ptr) && converted_pages.add(ptr);
      };
      const auto page_matches = [&](const void *original, const void *copy, size_t bytes) {
        if (!original || !copy) return original == copy;
        return independent(copy) && MEM_allocN_len(original) >= bytes &&
               MEM_allocN_len(copy) >= bytes && std::memcmp(original, copy, bytes) == 0;
      };
      const auto converted_channels_match = [&](const Mesh &part,
                                                const std::vector<size_t> &mapping) {
        const auto *base = static_cast<const MDisps *>(
            CustomData_get_layer(&part.corner_data, CD_MDISPS));
        const auto *masks = static_cast<const GridPaintMask *>(
            CustomData_get_layer(&part.corner_data, CD_GRID_PAINT_MASK));
        if (!base || mapping.size() != size_t(part.corners_num) ||
            !independent(base) || MEM_allocN_len(base) < mapping.size() * sizeof(MDisps) ||
            bool(masks) != bool(source_masks) ||
            (masks && (!independent(masks) ||
                       MEM_allocN_len(masks) < mapping.size() * sizeof(GridPaintMask)))) {
          return false;
        }
        for (size_t i = 0; i < mapping.size(); ++i) {
          const size_t j = mapping[i];
          if (j >= size_t(mesh->corners_num) ||
              base[i].level != source_base[j].level ||
              base[i].totdisp != source_base[j].totdisp ||
              !page_matches(source_base[j].disps, base[i].disps, page_bytes) ||
              !page_matches(source_base[j].hidden, base[i].hidden, hidden_bytes)) {
            return false;
          }
          if (masks) {
            if (masks[i].level != source_masks[j].level ||
                (masks[i].data && (masks[i].level < 1 ||
                                   masks[i].level > unsigned(mmd->totlvl)))) return false;
            const size_t mask_side = masks[i].data ?
                (size_t(1) << (masks[i].level - 1)) + 1 : 0;
            if (!page_matches(source_masks[j].data, masks[i].data,
                              mask_side * mask_side * sizeof(float))) return false;
          }
        }
        return true;
      };
      if (!converted_channels_match(*first, first_map) ||
          !converted_channels_match(*second, second_map)) {
        return "Separate converted Mesh native mask/visibility/base ownership refused";
      }
      std::fprintf(stderr,
                   "[BSE_HIGH_SEPARATE_CONVERTED_STAGE] first=%zu second=%zu vertex_ids=1 positions_exact=1 orientation=1 channels_exact=1 rollback=1 publish=0\n",
                   first_map.size(), second_map.size());
      return "Separate converted Mesh staging completed without publication";
    }
  }

  /* After remap/rebase, the actual child must still contain exactly its
   * planned identities, with modifier binding in the actual Mesh order. */
  const auto child_binding_matches = [&](const Mesh &part,
                                         const MultiresModifierData &candidate,
                                         const std::vector<int> &planned) {
    std::vector<int> actual;
    if (!corner_ids(part, actual) || !candidate.sculpt_corner_ids ||
        candidate.sculpt_corner_ids_num != part.corners_num ||
        actual.size() != planned.size() ||
        MEM_allocN_len(candidate.sculpt_corner_ids) < actual.size() * sizeof(int) ||
        !std::equal(actual.begin(), actual.end(), candidate.sculpt_corner_ids))
    {
      return false;
    }
    std::sort(actual.begin(), actual.end());
    return actual == planned;
  };

  /* SEP09G6: one provenance journal owns BOTH private companion graphs,
   * from first allocation through remap and the final native witnesses.
   * Destroy descriptors before the journal. Never recursively clear a
   * candidate graph, even if a failed witness detects a sibling alias. */
  MultiresModifierData first_candidate = dna::shallow_copy(*mmd);
  MultiresModifierData second_candidate = dna::shallow_copy(*mmd);
  bke::multires_layer_residual::forget_borrowed_separate_companions(first_candidate);
  bke::multires_layer_residual::forget_borrowed_separate_companions(second_candidate);
  bke::multires_layer_residual::SeparateAllocationLedger candidate_ledger;
  const auto clear_candidate = [](MultiresModifierData *value) {
    weight_hot_delta_cache_invalidate();
    bke::multires_layer_residual::forget_borrowed_separate_companions(*value);
  };
  std::unique_ptr<MultiresModifierData, decltype(clear_candidate)> first_owner(
      &first_candidate, clear_candidate);
  std::unique_ptr<MultiresModifierData, decltype(clear_candidate)> second_owner(
      &second_candidate, clear_candidate);

  /* The F5 path may write a partially rebased child on error. Both Mesh
   * owners and the pair-wide ledger above are still private; every refusal
   * exits this function before handing a candidate to any publisher. */
  const char *f5_single_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_F5_SINGLE_PASS");
  const bool f5_single = f5_single_flag && std::strcmp(f5_single_flag, "1") == 0;
  int f5_fail_grid = 0;
  if (const char *fault = BLI_getenv("BLENDER_MULTIRES_SEPARATE_F5_FAIL_AFTER_GRID")) {
    char *end = nullptr;
    const long count = std::strtol(fault, &end, 10);
    if (!f5_single || end == fault || *end != '\0' || count < 1 ||
        count > first->corners_num) {
      return "F5 private rebase fault index is invalid";
    }
    f5_fail_grid = int(count);
  }
  const auto f5_ownership = [&](const int child_index, const Mesh &part,
                                const MultiresModifierData &candidate) {
    if (!f5_single) return true;
    /* Do not change the protected live census used by the allocation ledger.
     * Prove base CustomData and all companion pages are distinct from the
     * live graph and, for the second child, the first prepared child. */
    auto pages = live_pages;
    return (child_index == 0 || separate_source_ownership_valid(*first, first_candidate, &pages)) &&
           separate_source_ownership_valid(part, candidate, &pages);
  };
  const char *f5_profile_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_F5_PROFILE");
  const bool f5_profile = f5_profile_flag && std::strcmp(f5_profile_flag, "1") == 0;
  const auto f5_phase = [f5_profile](const char *name, int child,
                                     std::chrono::steady_clock::time_point start) {
    if (f5_profile) {
      std::fprintf(stderr, "[BSE_F5_PHASE] phase=%s child=%d seconds=%.9f\n",
                   name, child, std::chrono::duration<double>(
                       std::chrono::steady_clock::now() - start).count());
    }
  };
  if (corrected) {
    /* SEP07A: bind actual persisted records to the private topology pair.
     * All keys need a numeric response witness; generic remap would free
     * the arrays, so do not enter it and never publish this proposal. */
    std::vector<bke::multires_layer_residual::SeparateLayerPlan> plans;
    if (!separate_correction_storage_plan(*mmd, *mesh, first_ids, second_ids, plans) ||
        plans.empty())
    {
      return "Separate corrected storage partition failed validation";
    }
    size_t axis = 0, low = 0, rebase = 0;
    for (const auto &plan : plans) {
      axis += plan.split.first.axis.size() + plan.split.second.axis.size();
      low += plan.split.first.low.size() + plan.split.second.low.size();
      rebase += plan.split.first_rebase.size() + plan.split.second_rebase.size();
    }
    std::fprintf(stderr,
                 "[BSE_SEPARATE] partition=1 corrected=1 layers=%zu axis=%zu low=%zu rebase=%zu publish=0\n",
                 plans.size(), axis, low, rebase);
    const char *numeric = BLI_getenv("BLENDER_MULTIRES_SEPARATE_LOW_SOLVE_V01");
    const bool solve_low = numeric && numeric[0] == '1' && numeric[1] == '\0';
    const char *carry_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_CARRY_V01");
    const bool carry = carry_flag && carry_flag[0] == '1' && carry_flag[1] == '\0';
    if (!solve_low && !carry) {
      return "Separate corrected partition validated; numeric rebase is not yet available";
    }
    if ((!carry && (plans.size() != 1 || mmd->sculpt_layers.count() != 1 ||
                   axis != 0 || low == 0)) ||
        mmd->sculpt_displacement_enabled || mmd->sculpt_shrinkwrap_enabled)
    {
      return "Separate Low solve probe requires one effective Low-only layer without modifiers";
    }
    Object source_before = dna::shallow_copy(object);
    source_before.data = &source_mesh->id;
    /* Borrow only source settings for the ordinary frame conversion; the
     * source's real corrected layer remains intact for the native oracle. */
    MultiresModifierData source_frames = dna::shallow_copy(*mmd);
    source_frames.sculpt_layers = {};
    for (int child_index = 0; child_index < 2; child_index++) {
      Mesh *part = child_index == 0 ? first.get() : second.get();
      MultiresModifierData &candidate = child_index == 0 ? first_candidate : second_candidate;
      /* The validated original record partition remains in plans; avoid
       * allocating two full copies of Axis/Low just to discard them. */
      auto f5_start = std::chrono::steady_clock::now();
      if (!copy_separate_private_subset(candidate, *mmd,
                                        child_index == 0 ? first_ids : second_ids, true, live_pages, candidate_ledger, part)) {
        return "Separate corrected subset copy refused";
      }
      f5_phase("subset_copy", child_index, f5_start);
      f5_start = std::chrono::steady_clock::now();
      candidate.sculpt_layer_recording = 0;
      if (!remap_after_topology_edit(candidate, *part, nullptr, {}, true, &candidate_ledger, &live_pages) || !compatible(candidate, *part) ||
          !child_binding_matches(*part, candidate, child_index == 0 ? first_ids : second_ids)) {
        return "Separate Low solve probe failed private High remap or identity witness";
      }
      f5_phase("remap_binding", child_index, f5_start);
      f5_start = std::chrono::steady_clock::now();
      Object destination = dna::shallow_copy(object);
      destination.data = &part->id;
      if (!f5_ownership(child_index, *part, candidate)) {
        return "F5 corrected private rebase ownership refused";
      }
      if (const char *error = multiresModifier_rebaseAfterSeparate(
              &source_before, &source_frames, &destination, &candidate,
              f5_single, child_index == 0 ? f5_fail_grid : 0))
      {
        return error;
      }
      f5_phase("rebase", child_index, f5_start);
      f5_start = std::chrono::steady_clock::now();
      if (carry) {
        if (!separate_corrected_carry_probe(
                *source_mesh, *mmd, *part, candidate, plans, child_index == 0, candidate_ledger))
        {
          return "Separate carry probe refused exact High or multilayer native response";
        }
      }
      else {
        const auto &prior = child_index == 0 ? plans[0].split.first : plans[0].split.second;
        if (!separate_corrected_low_probe(*source_mesh, *mmd, *part, candidate, prior, candidate_ledger)) {
          return "Separate Low solve probe refused native reconstruction";
        }
      }
      if (!child_binding_matches(*part, candidate, child_index == 0 ? first_ids : second_ids) ||
          !separate_channel_subset_matches(*mesh, *mmd, *part, candidate)) {
        return "Separate Low solve probe refused HR channel ownership or payload mismatch";
      }
      f5_phase("numeric_and_channels", child_index, f5_start);
      std::fprintf(stderr,
                   "[BSE_SEPARATE] %s_child=%d full_exact=1 muted_exact=1 channels_exact=1 publish=0\n",
                   carry ? "carry" : "low_solve", child_index);
    }
    if (!separate_modifier_pair_provenance_valid(first_candidate, second_candidate, candidate_ledger)) {
      return "Separate corrected pair companion provenance mismatch";
    }
    std::fprintf(stderr, "[BSE_SEPARATE] companion_pair_provenance=1 publish=0\n");
    if (sync_remaining) {
      if (!mesh_separate_sync_detached_remaining(*remaining, *first, first_candidate, live_pages)) {
        return "Separate detached remaining Edit Mesh synchronization failed";
      }
      std::fprintf(stderr, "[BSE_SEPARATE] detached_editmesh_sync=1 publish=0\n");
      if (verify_flush) {
        if (!mesh_separate_verify_detached_flush(*remaining, *first, first_candidate, *original_editmesh)) {
          return "Separate detached Edit Mesh native flush mismatch";
        }
        std::fprintf(stderr, "[BSE_SEPARATE] detached_native_flush=1 publish=0\n");
        if (transfer_native) {
          if (!mesh_separate_native_transfer_probe(*first, *second, first_candidate, second_candidate,
                                                  remaining, *original_editmesh, candidate_ledger, live_pages, main, *mesh, object, *source_mesh, prepared))
          {
            return "Separate detached native transfer or rollback witness failed";
          }
          if (prepared && *prepared) return nullptr;
          return "Separate detached native transfer and rollback validated; publication is not yet available";
        }
      }
    }
    if (carry) {
      return "Separate carry probe validated both children; publication is not yet available";
    }
    return "Separate Low solve probe validated both children; publication is not yet available";
  }

  Object source_before = dna::shallow_copy(object);
  source_before.data = &source_mesh->id;
  const char *bilateral_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_F5_BILATERAL");
  const bool bilateral = f5_single && f5_fail_grid == 0 && bilateral_flag &&
                         std::strcmp(bilateral_flag, "1") == 0;
  /* F5-C06: retention-only diagnostic. No legacy remap, writer, or
   * publisher may receive borrowed descriptors until handoff is qualified. */
  const char *retain_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_F5_RETAIN_PROBE");
  if (retain_flag && std::strcmp(retain_flag, "1") == 0) {
    if (!bilateral || sync_remaining || transfer_native || prepared) {
      return "F5 retained HIGH probe requires detached bilateral diagnostic only";
    }
    if (!copy_separate_managed_pair(first_candidate, second_candidate, *mmd,
                                    first_ids, second_ids, false, live_pages,
                                    candidate_ledger, first.get(), second.get()) ||
        !separate_managed_pair_provenance_valid(first_candidate, second_candidate,
                                                candidate_ledger)) {
      return "F5 retained HIGH pair preparation refused";
    }
    std::fprintf(stderr,
                 "[BSE_F5_RETAIN_PROBE] shared_pages=%zu private_pages=%zu publish=0\n",
                 candidate_ledger.shared_size(), candidate_ledger.size());
    if (!candidate_ledger.shared_size()) {
      return "F5 retained HIGH probe found no shared pages";
    }
    if (!separate_retained_mesh_pair_valid(*first, *second, live_pages, candidate_ledger)) {
      return "F5 retained base Mesh ownership refused";
    }
    const char *ab_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_F5_RETAIN_AB");
    const bool compare_ab = ab_flag && std::strcmp(ab_flag, "1") == 0;
    MeshOwner reference_first(nullptr, free_mesh), reference_second(nullptr, free_mesh);
    if (compare_ab) {
      reference_first.reset(BKE_mesh_copy_for_eval(*first));
      reference_second.reset(BKE_mesh_copy_for_eval(*second));
      if (!reference_first || !reference_second) return "F5 AB reference Mesh copy refused";
    }
    const char *writer_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_F5_RETAIN_REBASE");
    if (writer_flag && std::strcmp(writer_flag, "1") == 0) {
      for (int child = 0; child < 2; ++child) {
        Mesh *part = child == 0 ? first.get() : second.get();
        MultiresModifierData &candidate = child == 0 ? first_candidate : second_candidate;
        const MultiresModifierData &peer = child == 0 ? second_candidate : first_candidate;
        candidate.sculpt_layer_recording = 0;
        if (!compatible(candidate, *part) ||
            !child_binding_matches(*part, candidate, child == 0 ? first_ids : second_ids)) {
          return "F5 retained rebase binding refused";
        }
        Object destination = dna::shallow_copy(object);
        destination.data = &part->id;
        if (const char *error = multiresModifier_rebaseAfterSeparateManaged(
                &source_before, mmd, &destination, &candidate, peer,
                candidate_ledger, live_pages)) {
          return error;
        }
        if (!separate_managed_pair_provenance_valid(first_candidate, second_candidate,
                                                    candidate_ledger) ||
            !child_binding_matches(*part, candidate, child == 0 ? first_ids : second_ids)) {
          return "F5 retained rebase postcondition refused";
        }
      }
      std::fprintf(stderr,
                   "[BSE_F5_RETAIN_REBASE] shared_pages=%zu private_pages=%zu publish=0\n",
                   candidate_ledger.shared_size(), candidate_ledger.size());
      if (!separate_retained_mesh_pair_valid(*first, *second, live_pages, candidate_ledger)) {
        return "F5 retained base Mesh post-rebase ownership refused";
      }
      if (!separate_retained_channel_subset_matches(*source_mesh, *mmd, *first,
                                                     first_candidate, candidate_ledger) ||
          !separate_retained_channel_subset_matches(*source_mesh, *mmd, *second,
                                                     second_candidate, candidate_ledger)) {
        return "F5 retained channel subset mismatch";
      }
      if (compare_ab) {
        bke::multires_layer_residual::SeparateAllocationLedger reference_ledger;
        MultiresModifierData a = dna::shallow_copy(*mmd), b = dna::shallow_copy(*mmd);
        bke::multires_layer_residual::forget_borrowed_separate_companions(a);
        bke::multires_layer_residual::forget_borrowed_separate_companions(b);
        std::unique_ptr<MultiresModifierData, decltype(clear_candidate)> a_guard(&a, clear_candidate);
        std::unique_ptr<MultiresModifierData, decltype(clear_candidate)> b_guard(&b, clear_candidate);
        auto reference_protected = live_pages;
        for (int child = 0; child < 2; ++child) {
          Mesh &part = child == 0 ? *reference_first : *reference_second;
          auto &ref = child == 0 ? a : b;
          const auto &ids = child == 0 ? first_ids : second_ids;
          if (!copy_separate_private_subset(ref, *mmd, ids, false,
                                            reference_protected, reference_ledger, &part)) {
            return "F5 AB private subset refused";
          }
          ref.sculpt_layer_recording = 0;
          if (!remap_after_topology_edit(ref, part, nullptr, {}, true,
                                         &reference_ledger, &reference_protected) ||
              !compatible(ref, part) || !child_binding_matches(part, ref, ids) ||
              !separate_source_ownership_valid(part, ref, &reference_protected)) {
            return "F5 AB private reference ownership refused";
          }
          Object destination = dna::shallow_copy(object);
          destination.data = &part.id;
          if (const char *error = multiresModifier_rebaseAfterSeparate(
                  &source_before, mmd, &destination, &ref, false, 0)) return error;
        }
        if (!separate_modifier_pair_provenance_valid(a, b, reference_ledger) ||
            !separate_rebased_payload_equal(*reference_first, a, *first, first_candidate) ||
            !separate_rebased_payload_equal(*reference_second, b, *second, second_candidate)) {
          return "F5 AB exact displacement mismatch";
        }
        std::fprintf(stderr, "[BSE_F5_RETAIN_AB] exact_payload=1 publish=0\n");
      }
      const char *runtime_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_F5_RETAIN_RUNTIME");
      if (runtime_flag && std::strcmp(runtime_flag, "1") == 0) {
        if (!separate_mixed_runtime_probe(first_candidate, second_candidate,
                                          candidate_ledger, live_pages)) {
          return "F5 retained runtime diagnostic refused";
        }
        std::fprintf(stderr, "[BSE_F5_RETAIN_RUNTIME] adoption_retirement=1 publish=0\n");
        return "F5 retained runtime diagnostic completed; publication is disabled";
      }
      return "F5 retained rebase diagnostic completed; publication is disabled";
    }
    return "F5 retained HIGH pair validated; publication is disabled";
  }
  const auto prepare_ordinary_child = [&](const int child_index) -> const char * {
    Mesh *part = child_index == 0 ? first.get() : second.get();
    MultiresModifierData &candidate = child_index == 0 ? first_candidate : second_candidate;
    auto f5_start = std::chrono::steady_clock::now();
    if (!copy_separate_private_subset(candidate, *mmd,
                                      child_index == 0 ? first_ids : second_ids, false, live_pages, candidate_ledger, part)) {
      return "Separate ordinary subset copy refused";
    }
    f5_phase("subset_copy", child_index, f5_start);
    f5_start = std::chrono::steady_clock::now();
    candidate.sculpt_layer_recording = 0;
    if (!remap_after_topology_edit(candidate, *part, nullptr, {}, true, &candidate_ledger, &live_pages) || !compatible(candidate, *part) ||
        !child_binding_matches(*part, candidate, child_index == 0 ? first_ids : second_ids)) {
      return "Separate private companion remap or identity witness failed";
    }
    const auto candidate_inventory = inspect_storage(candidate, *part, true);
    if (candidate_inventory.rejected ||
        candidate_inventory.binding != bke::multires_owner::Binding::Matched)
    {
      return "Separate private companion binding failed";
    }
    f5_phase("remap_binding", child_index, f5_start);
    return nullptr;
  };
  if (bilateral) {
    for (int child_index = 0; child_index < 2; child_index++) {
      if (const char *error = prepare_ordinary_child(child_index)) {
        return error;
      }
    }
    if (!separate_modifier_pair_provenance_valid(first_candidate, second_candidate,
                                                 candidate_ledger)) {
      return "F5 bilateral prepared pair provenance refused";
    }
  }
  for (int child_index = 0; child_index < 2; child_index++) {
    Mesh *part = child_index == 0 ? first.get() : second.get();
    MultiresModifierData &candidate = child_index == 0 ? first_candidate : second_candidate;
    if (!bilateral) {
      if (const char *error = prepare_ordinary_child(child_index)) {
        return error;
      }
    }
    auto f5_start = std::chrono::steady_clock::now();
    Object destination = dna::shallow_copy(object);
    destination.data = &part->id;
    if (!f5_ownership(child_index, *part, candidate)) {
      return "F5 ordinary private rebase ownership refused";
    }
    /* F5-C05: bilateral mode prepares both peers before either write.
     * Legacy managed mode still admits only the second child. */
    const char *managed_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_F5_MANAGED");
    const bool managed_child = bilateral || (f5_single && child_index == 1 && managed_flag &&
                                std::strcmp(managed_flag, "1") == 0);
    if (managed_child &&
        !separate_modifier_pair_provenance_valid(first_candidate, second_candidate,
                                                 candidate_ledger))
    {
      return "F5 managed Separate pair provenance refused before rebase";
    }
    const char *rebase_error = managed_child ?
        multiresModifier_rebaseAfterSeparateManaged(
            &source_before, mmd, &destination, &candidate,
            child_index == 0 ? second_candidate : first_candidate,
            candidate_ledger, live_pages) :
        multiresModifier_rebaseAfterSeparate(
            &source_before, mmd, &destination, &candidate,
            f5_single, child_index == 0 ? f5_fail_grid : 0);
    if (rebase_error) {
      return rebase_error;
    }
    if (managed_child &&
        !separate_modifier_pair_provenance_valid(first_candidate, second_candidate,
                                                 candidate_ledger))
    {
      return "F5 managed Separate pair provenance refused after rebase";
    }
    f5_phase("rebase", child_index, f5_start);
    f5_start = std::chrono::steady_clock::now();
    if (!child_binding_matches(*part, candidate, child_index == 0 ? first_ids : second_ids) ||
        !separate_channel_subset_matches(*mesh, *mmd, *part, candidate)) {
      return "Separate private HR channel ownership or payload mismatch";
    }
    f5_phase("channels", child_index, f5_start);
  }
  if (!separate_modifier_pair_provenance_valid(first_candidate, second_candidate, candidate_ledger)) {
    return "Separate ordinary pair companion provenance mismatch";
  }
  std::fprintf(stderr, "[BSE_SEPARATE] companion_pair_provenance=1 publish=0\n");
  if (sync_remaining) {
    if (!mesh_separate_sync_detached_remaining(*remaining, *first, first_candidate, live_pages)) {
      return "Separate detached remaining Edit Mesh synchronization failed";
    }
    std::fprintf(stderr, "[BSE_SEPARATE] detached_editmesh_sync=1 publish=0\n");
    if (verify_flush) {
      if (!mesh_separate_verify_detached_flush(*remaining, *first, first_candidate, *original_editmesh)) {
        return "Separate detached Edit Mesh native flush mismatch";
      }
      std::fprintf(stderr, "[BSE_SEPARATE] detached_native_flush=1 publish=0\n");
      if (transfer_native) {
        if (!mesh_separate_native_transfer_probe(*first, *second, first_candidate, second_candidate,
                                                remaining, *original_editmesh, candidate_ledger, live_pages, main, *mesh, object, *source_mesh))
        {
          return "Separate detached native transfer or rollback witness failed";
        }
        return "Separate detached native transfer and rollback validated; publication is not yet available";
      }
    }
    return "Separate detached Edit Mesh synchronized; publication is not yet available";
  }
  if (direct_subset) {
    return "Separate direct subset validated; publication is not yet available";
  }
  /* This is still a diagnostic: the candidate pair is destroyed here.
   * Companion ownership is now journaled. The complete Mesh/BMesh census
   * remains disabled until native CustomData allocation lifetimes are tracked. */
  std::fprintf(stderr,
               "[BSE_SEPARATE] partition=1 corrected=0 native_rebase=1 channels_exact=1 publish=0\n");
  return nullptr;
}
catch (...) {
  return "Separate detached preparation refused after recoverable failure";
}

/* SEP13E5B: the real MemFile pre-state may flush Edit Mesh into its
 * persistent Mesh. Take an independent, bounded pre/post payload witness.
 * No pointer values or struct padding are included in the byte stream.
 * Never use this dense diagnostic snapshot as a production Undo format. */
static bool mesh_separate_checkpoint_words(const Mesh &mesh,
                                            const MultiresModifierData &mmd,
                                            std::vector<unsigned char> &out)
try
{
  using namespace bke::multires_layers;
  if (mmd.totlvl != 3 ||
      !((mesh.corners_num == 32 && mesh.faces_num == 8) ||
        (mesh.corners_num == 16 && mesh.faces_num == 4)) ||
      !mmd.sculpt_layers.is_single() || !correction_stage_present(mmd))
    return false;
  const auto inventory = inspect_storage(mmd, mesh, true);
  if (inventory.rejected || inventory.binding != bke::multires_owner::Binding::Matched ||
      !separate_source_ownership_valid(mesh, mmd)) return false;
  std::vector<unsigned char> bytes;
  const auto append = [&](const void *ptr, size_t count) {
    if (count) {
      const auto *p = static_cast<const unsigned char *>(ptr);
      bytes.insert(bytes.end(), p, p + count);
    }
  };
  const auto integer = [&](int value) { append(&value, sizeof(value)); };
  const auto page = [&](const void *ptr, size_t count) {
    integer(ptr != nullptr);
    if (!ptr) return true;
    if (!count || count > 1024 * 1024 || MEM_allocN_len(ptr) < count) return false;
    append(ptr, count);
    return true;
  };
  const auto displacement = [&](const MDisps *grids, int count) {
    if (!grids || count != mesh.corners_num ||
        MEM_allocN_len(grids) < size_t(count) * sizeof(MDisps)) return false;
    integer(count);
    for (int i = 0; i < count; ++i) {
      const auto &g = grids[i];
      if (g.level != 3 || g.totdisp != 25) return false;
      integer(g.level);
      integer(g.totdisp);
      if (!page(g.disps, 25 * sizeof(float[3])) ||
          !page(g.hidden, sizeof(BLI_bitmap))) return false;
    }
    return true;
  };
  std::vector<uint32_t> corrections;
  if (!mesh_separate_correction_words(mesh, mmd, corrections)) return false;
  integer(int(corrections.size()));
  append(corrections.data(), corrections.size() * sizeof(uint32_t));
  integer(mmd.sculpt_layer_active);
  integer(mmd.sculpt_layer_recording);
  integer(mmd.sculpt_layer_uid_high_water);
  append(mmd.sculpt_corner_ids, size_t(mesh.corners_num) * sizeof(int));
  if (!displacement(static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS)), mesh.corners_num)) return false;
  for (const auto &layer : mmd.sculpt_layers) {
    if (layer.base_deltas || layer.base_verts_num) return false;
    append(layer.name, sizeof(layer.name));
    if (!displacement(layer.disps, layer.grids_num)) return false;
  }
  const auto *mask = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  integer(mask != nullptr);
  if (mask) {
    if (MEM_allocN_len(mask) < size_t(mesh.corners_num) * sizeof(GridPaintMask)) return false;
    for (int i = 0; i < mesh.corners_num; ++i) {
      if (mask[i].level > 3 || (mask[i].data && mask[i].level == 0)) return false;
      const int side = mask[i].level ? (1 << (mask[i].level - 1)) + 1 : 0;
      integer(mask[i].level);
      if (!page(mask[i].data, size_t(side) * side * sizeof(float))) return false;
    }
  }
  const auto colors = [&](const MultiresColorGrid *grids, int count, int level) {
    integer(count);
    integer(level);
    integer(grids != nullptr);
    if (!grids) return count == 0;
    if (count != mesh.corners_num || MEM_allocN_len(grids) < size_t(count) * sizeof(*grids))
      return false;
    for (int i = 0; i < count; ++i) {
      const auto &g = grids[i];
      if (g.totcolor < 0 || g.totcolor > 25) return false;
      integer(g.totcolor);
      integer(g.level);
      if (!page(g.colors, size_t(g.totcolor) * sizeof(float[4]))) return false;
    }
    return true;
  };
  append(mmd.sculpt_color_attribute, sizeof(mmd.sculpt_color_attribute));
  if (!colors(mmd.sculpt_color_grids, mmd.sculpt_color_grids_num, mmd.sculpt_color_level))
    return false;
  integer(mmd.sculpt_color_attributes.count());
  for (const auto &attr : mmd.sculpt_color_attributes) {
    append(attr.name, sizeof(attr.name));
    if (!colors(attr.grids, attr.grids_num, attr.level)) return false;
  }
  integer(mmd.sculpt_face_set_grids_num);
  integer(mmd.sculpt_face_set_level);
  integer(mmd.sculpt_face_set_grids != nullptr);
  if (mmd.sculpt_face_set_grids) {
    if (mmd.sculpt_face_set_grids_num != mesh.corners_num ||
        MEM_allocN_len(mmd.sculpt_face_set_grids) <
            size_t(mesh.corners_num) * sizeof(MultiresFaceSetGrid)) return false;
    for (int i = 0; i < mesh.corners_num; ++i) {
      const auto &g = mmd.sculpt_face_set_grids[i];
      if (g.totid < 0 || g.totid > 25) return false;
      integer(g.totid);
      integer(g.level);
      integer(g.uniform_id);
      integer(g.storage_version);
      if (!page(g.ids, size_t(g.totid) * sizeof(int))) return false;
    }
  }
  else if (mmd.sculpt_face_set_grids_num != 0) return false;
  if (bytes.empty() || bytes.size() > 2 * 1024 * 1024) return false;
  out.swap(bytes);
  return true;
}
catch (...) {
  return false;
}

/* Observe the actual active graph and both original/evaluated Mesh owners,
 * including the edit cage. No cache free, graph update or reader lease is
 * hidden in admission. This only certifies the bounded background Edit
 * Mode case; it is not synchronization of arbitrary concurrent readers. */
static bool mesh_separate_checkpoint_idle(const bContext *C, const Object &object)
{
  if (!G.background || !BLI_thread_is_main() || object.mode != OB_MODE_EDIT ||
      object.type != OB_MESH || !object.runtime) return false;
  const Depsgraph *graph = CTX_data_depsgraph_pointer(C);
  if (!graph || !DEG_is_active(graph) || DEG_is_evaluating(graph)) return false;
  const Object *evaluated = DEG_get_evaluated(graph, &object);
  if (!evaluated || evaluated == &object || !evaluated->runtime) return false;
  const auto session_idle = [](const Object &ob) {
    const auto *ss = ob.runtime->sculpt_session;
    return !ss || (!ss->pbvh && !ss->subdiv_ccg && !ss->cache && !ss->filter_cache &&
                   !ss->expand_cache && !ss->bm &&
                   !ss->multires_mutation_probe.batch_active() &&
                   !ss->multires_mutation_probe.exclusive_active());
  };
  if (!session_idle(object) || !session_idle(*evaluated)) return false;
  const auto no_hr_reader = [](const Mesh *mesh) {
    return !mesh || (mesh->runtime && !mesh->runtime->subdiv_ccg &&
                    !mesh->runtime->batch_cache && !mesh->runtime->subsurf_runtime_data);
  };
  return no_hr_reader(id_cast<const Mesh *>(object.data)) &&
         no_hr_reader(BKE_object_get_evaluated_mesh_no_subsurf_unchecked(evaluated)) &&
         no_hr_reader(evaluated->runtime->editmesh_eval_cage) &&
         no_hr_reader(evaluated->runtime->mesh_deform_eval);
}

static bool mesh_separate_checkpoint_probe(bContext *C, Object &object)
try
{
  auto *mesh = id_cast<Mesh *>(object.data);
  auto *mmd = reinterpret_cast<MultiresModifierData *>(
      BKE_modifiers_findby_type(&object, eModifierType_Multires));
  if (!mesh || !mesh->runtime || !mmd || !mesh->runtime->edit_mesh ||
      !mesh->runtime->edit_mesh->bm || !mesh_separate_checkpoint_idle(C, object))
    return false;
  const auto object_uid = object.id.session_uid;
  const auto mesh_uid = mesh->id.session_uid;
  const int modifier_uid = mmd->modifier.persistent_uid;
  std::vector<unsigned char> before, after;
  if (!mesh_separate_checkpoint_words(*mesh, *mmd, before)) return false;
  if (!ED_undo_layered_separate_begin(C)) {
    std::fprintf(stderr, "[BSE_SEPARATE_CHECKPOINT] result=REFUSED reason=memfile publish=0\n");
    return false;
  }
  Main *main = CTX_data_main(C);
  Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  auto bases = BKE_view_layer_array_from_bases_in_edit_mode_unique_data(
      *main, scene, view_layer, CTX_wm_view3d(C));
  if (bases.size() != 1 || bases[0]->object != &object) return false;
  Object &current = *bases[0]->object;
  auto *current_mesh = id_cast<Mesh *>(current.data);
  auto *current_mmd = reinterpret_cast<MultiresModifierData *>(
      BKE_modifiers_findby_type(&current, eModifierType_Multires));
  if (!current_mesh || current_mesh != mesh || !current_mesh->runtime || !current_mmd ||
      current.id.session_uid != object_uid || current_mesh->id.session_uid != mesh_uid ||
      current_mmd->modifier.persistent_uid != modifier_uid ||
      !current_mesh->runtime->edit_mesh || !current_mesh->runtime->edit_mesh->bm ||
      !mesh_separate_checkpoint_idle(C, current) ||
      !mesh_separate_checkpoint_words(*current_mesh, *current_mmd, after) ||
      before != after) return false;
  std::fprintf(stderr,
      "[BSE_SEPARATE_CHECKPOINT] result=MATCH bytes=%zu source_exact=1 graph_idle=1 reacquired=1 publish=0\n",
      after.size());
  return true;
}
catch (...) {
  return false;
}

/* SEP13E5C/D: actual Main, original ID and native collection transaction.
 * Always reverse the transaction in this bounded rehearsal. No graph
 * evaluation or WM notification is allowed between first exchange and
 * rollback. The optional status-bearing cache eviction is not a general
 * reader lease; admission is restricted to the verified background case.
 * The old edit wrapper is kept alive even if a COW Mesh still references it. */
static bool mesh_separate_main_rehearsal(bContext *C, Object &object, SeparatePreparedPair &pair,
                                         const bool terminal = false,
                                         const bool inject_late_failure = false,
                                         bool *committed = nullptr)
try
{
  using namespace bke::multires_layers;
  namespace storage = bke::multires_layer_residual;
  Main *main = CTX_data_main(C);
  Scene *scene = CTX_data_scene(C);
  Depsgraph *graph = CTX_data_depsgraph_pointer(C);
  auto *mesh = id_cast<Mesh *>(object.data);
  auto *mmd = reinterpret_cast<MultiresModifierData *>(
      BKE_modifiers_findby_type(&object, eModifierType_Multires));
  if (!main || !scene || !graph || !mesh || !mmd || !pair.first || !pair.second ||
      !pair.remaining || !mesh_separate_checkpoint_idle(C, object) ||
      main->scenes.count() != 1 || main->objects.count() != 1 ||
      main->meshes.count() != 1 || object.modifiers.count() != 1 ||
      object.id.lib || object.id.override_library || object.adt || object.parent ||
      object.totcol || object.mat || object.matbits || !object.constraints.is_empty() ||
      mesh->id.lib || mesh->id.override_library || mesh->adt || mesh->key ||
      mesh->totcol || mesh->mat || mesh->texcomesh || ID_REAL_USERS(&mesh->id) != 1 ||
      !mesh->runtime || !mesh->runtime->edit_mesh ||
      mesh->runtime->edit_mesh.get() != pair.source_edit ||
      mesh->runtime->edit_mesh->bm != pair.source_bm ||
      mesh->runtime->mesh_eval || mesh->runtime->corner_tris_cache.frozen ||
      mmd->sculpt_displacement_texture || mmd->sculpt_displacement_map_object ||
      mmd->sculpt_shrinkwrap_target || mmd->sculpt_shrinkwrap_aux_target ||
      mmd->sculpt_displacement_enabled || mmd->sculpt_shrinkwrap_enabled)
    return false;
  /* FINAL-C02.4: opt-in bounded rehearsal only, not a general reader lease. */
  const char *high_transfer_flag = std::getenv("BLENDER_MULTIRES_HIGH_SEPARATE_FINAL_C");
  const bool allow_high_transfer = high_transfer_flag &&
                                   std::strcmp(high_transfer_flag, "1") == 0;
  const char *reuse_flag = BLI_getenv("BLENDER_MULTIRES_HIGH_SEPARATE_TRANSACTION_V01");
  const bool reuse_requested = reuse_flag && std::strcmp(reuse_flag, "1") == 0;
  if (reuse_requested && (!terminal || !allow_high_transfer)) {
    return false;
  }
  const char *require_high = std::getenv("BLENDER_MULTIRES_HIGH_SEPARATE_ADOPT_C025");
  if (require_high && std::strcmp(require_high, "1") == 0) {
    size_t masters = 0;
    size_t eligible = 0;
    for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
      if (layer.disps || layer.grids_num != 0) {
        ++eligible;
        if (layer.high_owner_runtime) {
          ++masters;
        }
      }
    }
    const bool qualified = allow_high_transfer && masters > 0 && masters == eligible &&
                           high_stack_transfer_allowed(*mmd);
    std::fprintf(stderr,
                 "[BSE_HIGH_C025_SEPARATE] qualified=%d masters=%zu eligible=%zu\n",
                 int(qualified), masters, eligible);
    if (!qualified) {
      return false;
    }
  }
  const auto source_transfer_allowed = [&]() {
    return legacy_high_stack_write_allowed(*mmd) ||
           (allow_high_transfer && mesh_separate_checkpoint_idle(C, object) &&
            high_stack_transfer_allowed(*mmd));
  };
  if (!source_transfer_allowed() ||
      !legacy_high_stack_write_allowed(pair.first_payload) ||
      !legacy_high_stack_write_allowed(pair.second_payload)) {
    std::fprintf(stderr, "[BSE_SEPARATE_HIGH] refused=unqualified_payload_owner\n");
    return false;
  }
  Collection *collection = nullptr;
  const auto find_collection = [&](Collection *candidate) {
    if (!candidate || !BKE_collection_has_object(candidate, &object)) return true;
    if (collection || candidate->id.lib || candidate->id.override_library) return false;
    collection = candidate;
    return true;
  };
  if (!find_collection(scene->master_collection)) return false;
  for (Collection &candidate : main->collections) {
    if (&candidate != scene->master_collection && !find_collection(&candidate)) return false;
  }
  if (!collection) return false;
  int fault = 0;
  if (const char *flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_LIVE_FAIL_AFTER")) {
    if (flag[0] < '1' || flag[0] > '6' || flag[1] != '\0') return false;
    fault = flag[0] - '0';
  }
  if (terminal && (!committed || *committed || fault)) return false;
  std::vector<unsigned char> original_bytes, first_bytes, second_bytes;
  if (!mesh_separate_checkpoint_words(*mesh, *mmd, original_bytes) ||
      !mesh_separate_checkpoint_words(*pair.first, pair.first_payload, first_bytes) ||
      !mesh_separate_checkpoint_words(*pair.second, pair.second_payload, second_bytes))
    return false;
  const auto equal = [&](const Mesh &part, const MultiresModifierData &payload,
                         const std::vector<unsigned char> &expected) {
    std::vector<unsigned char> observed;
    return mesh_separate_checkpoint_words(part, payload, observed) && observed == expected;
  };
  const auto old_edit = mesh->runtime->edit_mesh;
  const auto old_flags = mesh->flag;
  const auto old_object_uid = object.id.session_uid;
  const auto old_mesh_uid = mesh->id.session_uid;
  const int old_mod_uid = mmd->modifier.persistent_uid;
  const int old_object_users = object.id.us, old_mesh_users = mesh->id.us;
  const auto *old_runtime = mesh->runtime;
  const auto *old_offsets = mesh->face_offset_indices;
  const auto *old_attributes = mesh->attribute_storage.runtime;
  const auto *old_corner_data = mesh->corner_data.layers;
  const auto *old_layers = mmd->sculpt_layers.first;
  const auto *old_binding = mmd->sculpt_corner_ids;
  /* FINAL-C02.2: retain a non-owning identity witness while the original
   * layer list is parked in the prepared payload. The payload itself owns
   * the nodes until commit or rollback; this witness never frees them. */
  struct HighLifetimeWitness {
    const MultiresSculptLayer *layer;
    const void *runtime;
    const MDisps *descriptors;
    int count;
  };
  std::vector<HighLifetimeWitness> old_high;
  for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
    old_high.push_back({&layer, layer.high_owner_runtime, layer.disps, layer.grids_num});
  }
  const auto high_identity = [&](const MultiresModifierData &payload) {
    size_t index = 0;
    for (const MultiresSculptLayer &layer : payload.sculpt_layers) {
      if (index >= old_high.size()) return false;
      const auto &witness = old_high[index++];
      if (&layer != witness.layer || layer.high_owner_runtime != witness.runtime ||
          layer.disps != witness.descriptors || layer.grids_num != witness.count)
        return false;
    }
    return index == old_high.size();
  };
  const auto identity = [&]() {
    return object.id.session_uid == old_object_uid && mesh->id.session_uid == old_mesh_uid &&
           object.id.us == old_object_users && mesh->id.us == old_mesh_users &&
           object.data == &mesh->id && object.modifiers.first == &mmd->modifier &&
           mmd->modifier.persistent_uid == old_mod_uid && mesh->runtime == old_runtime &&
           BKE_collection_has_object(collection, &object);
  };
  /* New native ID and wrapper are prepared while old owners are intact. */
  const auto free_object = [](Object *ob) { BKE_id_free(nullptr, ob); };
  std::unique_ptr<Object, decltype(free_object)> child(
      BKE_id_new_nomain<Object>("Separate prepared child"), free_object);
  if (!child) return false;
  child->type = OB_MESH;
  child->data = &pair.second->id;
  BKE_object_transform_copy(child.get(), &object);
  ModifierData *md = BKE_modifier_new(eModifierType_Multires);
  if (!md) return false;
  BLI_addtail(&child->modifiers, md);
  auto &child_mod = *reinterpret_cast<MultiresModifierData *>(md);
  SeparatePreparedPair::copy_settings(child_mod, *mmd);
  md->mode = mmd->modifier.mode;
  md->flag = mmd->modifier.flag;
  md->ui_expand_flag = mmd->modifier.ui_expand_flag;
  std::memcpy(md->name, mmd->modifier.name, sizeof(md->name));
  const int child_users = child->id.us, second_users = pair.second->id.us;
  auto new_edit = std::make_shared<BMEditMesh>();
  new_edit->bm = pair.remaining.get();
  new_edit->selectmode = old_edit->selectmode;
  new_edit->mat_nr = old_edit->mat_nr;
  new_edit->mirror_cdlayer = -1;
  new_edit->needs_flush_to_id = 0;
  BKE_editmesh_looptris_and_normals_calc(new_edit.get());
  if (new_edit->looptris.size() != pair.remaining->totloop - 2 * pair.remaining->totface)
    return false;
  Object *evaluated = DEG_get_evaluated(graph, &object);
  if (!evaluated || evaluated == &object || DEG_is_evaluating(graph) ||
      !BKE_object_try_free_derived_caches(evaluated)) return false;
  /* The COW Mesh also shares the Edit wrapper. Detach that specific
   * borrower after the evaluated Object cache retirement. Refuse all
   * other unexpected shared owners before modifying the original. */
  Mesh *cow_mesh = terminal ? DEG_get_evaluated(graph, mesh) : nullptr;
  struct CowEditRetirement {
    Mesh *mesh = nullptr;
    const std::shared_ptr<BMEditMesh> &old_edit;
    bool committed = false;
    ~CowEditRetirement()
    {
      if (mesh && !committed) mesh->runtime->edit_mesh = old_edit;
    }
  } cow_retirement{nullptr, old_edit};
  if (terminal) {
    if (!cow_mesh || cow_mesh == mesh || !cow_mesh->runtime ||
        cow_mesh->runtime->subdiv_ccg || cow_mesh->runtime->batch_cache ||
        cow_mesh->runtime->mesh_eval ||
        (cow_mesh->runtime->edit_mesh && cow_mesh->runtime->edit_mesh != old_edit)) {
      DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);
      return false;
    }
    if (cow_mesh->runtime->edit_mesh == old_edit) {
      cow_retirement.mesh = cow_mesh;
      cow_mesh->runtime->edit_mesh.reset();
    }
    if (old_edit.use_count() != 2) {
      DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);
      std::fprintf(stderr, "[BSE_SEPARATE_TERMINAL] refused=borrowers refs=%ld\n",
                   long(old_edit.use_count()));
      return false;
    }
  }
  /* Eviction can change derived caches even on rollback. Re-tag the actual
   * original after restoration; never claim identical runtime cache pointers. */
  struct Transaction {
    Main &main;
    Collection &collection;
    Object &object, &child;
    Mesh &mesh, &first, &second;
    MultiresModifierData &mmd, &child_mod, &first_payload, &second_payload;
    std::shared_ptr<BMEditMesh> old_edit;
    eMesh_Flag old_flags;
    std::unique_ptr<Object, decltype(free_object)> &child_owner;
    decltype(pair.second) &second_owner;
    bool parked = false, geometry = false, payload = false, edit = false, clean = true;
    bool finished = false;
    bool rollback()
    {
      if (finished) return clean;
      if (edit) { mesh.runtime->edit_mesh.reset(); edit = false; }
      if (BKE_collection_has_object(&collection, &child)) {
        if (!BKE_collection_object_remove(&main, &collection, &child, false)) {
          clean = false;
          /* Leave native IDs owned by Main rather than delete a linked ID.
           * Continue restoring original owners. This is a rollback failure. */
        }
      }
      if (!BKE_collection_has_object(&collection, &child)) {
        if (!(child.id.tag & ID_TAG_NO_MAIN)) BKE_libblock_management_main_remove(&main, &child);
        BKE_libblock_management_usercounts_clear(&main, &child);
        if (!(second.id.tag & ID_TAG_NO_MAIN)) BKE_libblock_management_main_remove(&main, &second);
        BKE_libblock_management_usercounts_clear(&main, &second);
        if (payload) storage::exchange_separate_companion_payload(child_mod, second_payload);
      }
      if (payload) {
        storage::exchange_separate_companion_payload(mmd, first_payload);
        payload = false;
      }
      if (geometry) {
        mesh_separate_exchange_geometry_owners(mesh, first);
        geometry = false;
      }
      if (parked) {
        BKE_mesh_runtime_clear_cache(&mesh);
        mesh.flag = old_flags;
        mesh.runtime->edit_mesh = old_edit;
        parked = false;
      }
      DEG_id_tag_update(&mesh.id, ID_RECALC_GEOMETRY);
      DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);
      DEG_relations_tag_update(&main);
      finished = true;
      return clean;
    }
    ~Transaction()
    {
      rollback();
      /* On unexpected native unlink failure do not free an ID still
       * owned by the real Main, even during exception unwinding. */
      if (child_owner && !(child.id.tag & ID_TAG_NO_MAIN)) child_owner.release();
      if (second_owner && !(second.id.tag & ID_TAG_NO_MAIN)) second_owner.release();
    }
  } tx{*main, *collection, object, *child, *mesh, *pair.first, *pair.second,
       *mmd, child_mod, pair.first_payload, pair.second_payload, old_edit, old_flags, child, pair.second};
  /* Declared after tx: unwind HIGH first, then restore native Main owners.
   * Actual source/child layer nodes outlive both scoped transactions. */
  std::unique_ptr<SeparateHighReuse> high_reuse;
  /* All expected failures share a real rollback and full byte comparison.
   * Keep source IDs and native edit wrapper, not just equivalent new IDs. */
  const auto finish = [&](int step) {
    if (high_reuse) {
      high_reuse->rollback();
      std::fprintf(stderr,
                   "[BSE_HIGH_SEPARATE_TRANSACTION] rollback=1 publish=0 step=%d\n", step);
      high_reuse.reset();
    }
    const bool restored = tx.rollback();
    if (!(child->id.tag & ID_TAG_NO_MAIN) || !(pair.second->id.tag & ID_TAG_NO_MAIN)) {
      if (!(child->id.tag & ID_TAG_NO_MAIN)) child.release();
      if (!(pair.second->id.tag & ID_TAG_NO_MAIN)) pair.second.release();
      return false;
    }
    if (!restored || !identity() || main->objects.count() != 1 || main->meshes.count() != 1 ||
        mesh->runtime->edit_mesh != old_edit || old_edit->bm != pair.source_bm ||
        mesh->face_offset_indices != old_offsets || mesh->attribute_storage.runtime != old_attributes ||
        mesh->corner_data.layers != old_corner_data || mmd->sculpt_layers.first != old_layers ||
        mmd->sculpt_corner_ids != old_binding || !high_identity(*mmd) ||
        child->id.us != child_users ||
        pair.second->id.us != second_users || !(child->id.tag & ID_TAG_NO_USER_REFCOUNT) ||
        !(pair.second->id.tag & ID_TAG_NO_USER_REFCOUNT) ||
        !equal(*mesh, *mmd, original_bytes) ||
        !equal(*pair.first, pair.first_payload, first_bytes) ||
        !equal(*pair.second, pair.second_payload, second_bytes))
      return false;
    std::fprintf(stderr,
        "[BSE_SEPARATE_LIVE_MAIN] step=%d original_exact=1 children_exact=1 ids_exact=1 edit_exact=1 rollback=1 publish=0\n",
        step);
    return true;
  };
  mesh->runtime->edit_mesh.reset();
  tx.parked = true;
  BKE_mesh_runtime_clear_cache(mesh);
  if (fault == 1) return finish(1);
  mesh_separate_exchange_geometry_owners(*mesh, *pair.first);
  tx.geometry = true;
  if (!identity() || mesh->corners_num != 16) return finish(-2) && false;
  if (fault == 2) return finish(2);
  /* FINAL-C02.3: recheck the evaluated cache boundary immediately before
   * moving the original payload. This is a refusal witness, not a graph
   * reservation or proof that arbitrary external High aliases are retired.
   * Managed masters require explicit experimental admission. */
  if (DEG_is_evaluating(graph) || !high_identity(*mmd) ||
      !source_transfer_allowed() ||
      !legacy_high_stack_write_allowed(pair.first_payload) ||
      !legacy_high_stack_write_allowed(pair.second_payload) ||
      (terminal && (!cow_mesh || !cow_mesh->runtime ||
                    cow_mesh->runtime->subdiv_ccg || cow_mesh->runtime->batch_cache ||
                    cow_mesh->runtime->mesh_eval || cow_mesh->runtime->edit_mesh))) {
    return finish(-3) && false;
  }
  storage::exchange_separate_companion_payload(*mmd, pair.first_payload);
  storage::exchange_separate_companion_payload(child_mod, pair.second_payload);
  tx.payload = true;
  if (!high_identity(pair.first_payload) || !equal(*mesh, *mmd, first_bytes) ||
      !equal(*pair.first, pair.first_payload, original_bytes) ||
      !equal(*pair.second, child_mod, second_bytes)) return finish(-3) && false;
  if (fault == 3) return finish(3);
  BKE_libblock_management_main_add(main, pair.second.get());
  if (pair.second->id.tag & ID_TAG_NO_MAIN) return finish(-4) && false;
  if (fault == 4) return finish(4);
  BKE_libblock_management_main_add(main, child.get());
  if ((child->id.tag & ID_TAG_NO_MAIN) || pair.second->id.us != second_users + 1 ||
      !BKE_collection_object_add_notest(main, collection, child.get()) ||
      child->id.us != child_users + 1) return finish(-5) && false;
  if (fault == 5) return finish(5);
  mesh->runtime->edit_mesh = new_edit;
  tx.edit = true;
  if (!identity() || main->objects.count() != 2 || main->meshes.count() != 2 ||
      child->data != &pair.second->id || !BKE_collection_has_object(collection, child.get()) ||
      mesh->runtime->edit_mesh->bm != pair.remaining.get() ||
      !equal(*mesh, *mmd, first_bytes) || !equal(*pair.second, child_mod, second_bytes) ||
      !separate_channel_subset_matches(*pair.first, pair.first_payload, *mesh, *mmd) ||
      !separate_channel_subset_matches(*pair.first, pair.first_payload, *pair.second, child_mod))
    return finish(-6) && false;
  if (fault == 6) return finish(6);
  std::fprintf(stderr,
      "[BSE_SEPARATE_LIVE_MAIN] pending=1 objects=2 meshes=2 payload_exact=1 collection_link=1 publish=0\n");
  if (!terminal) return finish(0);
  /* No old BMesh borrowers other than our two explicit owners. Encode
   * the pending state while rollback still owns the original data. */
  if (old_edit.use_count() != 2) return finish(-7) && false;
  DEG_id_tag_update(&mesh->id, ID_RECALC_GEOMETRY);
  DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);
  DEG_id_tag_update(&pair.second->id, ID_RECALC_GEOMETRY);
  DEG_id_tag_update(&child->id, ID_RECALC_GEOMETRY);
  DEG_relations_tag_update(main);
  /* F4: join the actual terminal MemFile boundary only after the existing
   * private rebase, corrected response, ownership census and byte witnesses
   * have passed. Keep the legacy child pages escrowed until writer success.
   * Both forced MemFile flushes must see a clean Edit wrapper; the only
   * other Main object is the detached, now linked Object-mode child. */
  if (reuse_requested) {
    if (DEG_is_evaluating(graph) || object.mode != OB_MODE_EDIT ||
        child->mode != OB_MODE_OBJECT || !mesh->runtime ||
        mesh->runtime->edit_mesh != new_edit || new_edit->needs_flush_to_id != 0 ||
        main->objects.count() != 2 || !high_identity(pair.first_payload)) {
      return finish(-8) && false;
    }
    high_reuse = begin_separate_high_reuse(
        *pair.first, pair.first_payload, *mesh, *mmd, *pair.second, child_mod);
    if (!high_reuse) {
      std::fprintf(stderr,
                   "[BSE_HIGH_SEPARATE_TRANSACTION] refused=nonidentical_or_unqualified_high publish=0\n");
      return finish(-8) && false;
    }
    std::fprintf(stderr,
                 "[BSE_HIGH_SEPARATE_TRANSACTION] pending=1 exact_high=1 reused_bytes=%zu publish=0\n",
                 high_reuse->reused_bytes());
  }
  if (!ED_undo_layered_separate_commit(C, "Separate", inject_late_failure)) {
    const bool restored = finish(7);
    return restored;
  }
  /* Terminal point. No fallible admission, allocation or scene rollback
   * after the post-state has entered history. The prepared pair will
   * destroy the parked original geometry and companion payloads. */
  tx.finished = true;
  if (high_reuse) {
    high_reuse->publish();
    std::fprintf(stderr,
                 "[BSE_HIGH_SEPARATE_TRANSACTION] committed=1 reused_bytes=%zu publish=1\n",
                 high_reuse->reused_bytes());
  }
  cow_retirement.committed = true;
  pair.remaining.release();
  pair.second.release();
  child.release();
  BKE_editmesh_free_data(old_edit.get());
  old_edit->bm = nullptr;
  *committed = true;
  std::fprintf(stderr,
      "[BSE_SEPARATE_TERMINAL] committed=1 old_edit_retired=1 owners_transferred=1 publish=1\n");
  return true;
}
catch (...) {
  return false;
}

/* SEP13E5F1: read persistent originals after actual Undo/Redo and disk
 * reopen. A private native CCG is reconstructed for each owner; this is
 * an oracle, not the live SculptSession or production Object evaluator.
 * The caller compares complete byte streams, not a lossy numeric hash. */
static bool mesh_separate_persisted_snapshot(const Main &main)
try
{
  using namespace bke::multires_layers;
  using namespace bke::subdiv;
  if (!G.background || !BLI_thread_is_main() || main.scenes.count() != 1 ||
      main.objects.count() < 1 || main.objects.count() > 2 ||
      main.meshes.count() != main.objects.count()) return false;
  std::vector<int> ids;
  struct Row {
    int first_id;
    std::vector<unsigned char> bytes;
    std::vector<std::pair<int, std::vector<uint32_t>>> grids;
  };
  std::vector<Row> rows;
  for (const Object &ob : main.objects) {
    if (ob.type != OB_MESH || !(ob.mode == OB_MODE_EDIT || ob.mode == OB_MODE_OBJECT) ||
        ob.modifiers.count() != 1 || !ob.runtime || ob.id.lib || ob.id.override_library)
      return false;
    const auto *mesh = id_cast<const Mesh *>(ob.data);
    const auto *mmd = reinterpret_cast<const MultiresModifierData *>(
        BKE_modifiers_findby_type(&ob, eModifierType_Multires));
    if (!mesh || !mesh->runtime || !mmd ||
        std::strcmp(mmd->modifier.name, "BSE_SEPARATE_CORRECTED_FIXTURE") != 0 ||
        mmd->sculpt_displacement_enabled || mmd->sculpt_shrinkwrap_enabled ||
        mmd->lvl != 3 || mmd->sculptlvl != 3 || ID_REAL_USERS(&mesh->id) != 1 ||
        mesh->runtime->subdiv_ccg) return false;
    Row row{};
    if (!mesh_separate_checkpoint_words(*mesh, *mmd, row.bytes)) return false;
    const auto faces = mesh->faces();
    for (const int f : faces.index_range()) if (faces[f].size() != 4) return false;
    Settings settings{};
    BKE_multires_subdiv_settings_init(&settings, mmd);
    std::unique_ptr<Subdiv, decltype(&bke::subdiv::free)> subdiv(
        new_from_mesh(&settings, mesh), bke::subdiv::free);
    if (!subdiv) return false;
    displacement_attach_from_multires(subdiv.get(), mesh, mmd, float4x4::identity());
    if (!subdiv->displacement_evaluator ||
        !displacement_bind_staged_corrections(*subdiv, *mesh, *mmd) ||
        !eval_begin_from_mesh(subdiv.get(), mesh, SUBDIV_EVALUATOR_TYPE_CPU))
      return false;
    SubdivToCCGSettings ccg_settings{};
    ccg_settings.resolution = 9;
    ccg_settings.need_normal = true;
    ccg_settings.need_mask = false;
    std::unique_ptr<SubdivCCG> ccg(
        BKE_subdiv_to_ccg(*subdiv.release(), ccg_settings, *mesh, nullptr, false));
    if (!ccg || ccg->positions.size() != mesh->corners_num * 25 ||
        ccg->normals.size() != ccg->positions.size()) return false;
    for (int g = 0; g < mesh->corners_num; ++g) {
      const int id = mmd->sculpt_corner_ids[g];
      if (id < 1 || id > 32) return false;
      ids.push_back(id);
      std::vector<uint32_t> words;
      words.reserve(150);
      for (int i = 0; i < 25; ++i) {
        const int slot = g * 25 + i;
        for (const float3 *v : {&ccg->positions[slot], &ccg->normals[slot]}) {
          for (int a = 0; a < 3; ++a) {
            const float value = (*v)[a];
            if (!std::isfinite(value)) return false;
            uint32_t bits;
            std::memcpy(&bits, &value, sizeof(bits));
            words.push_back(bits);
          }
        }
      }
      row.grids.emplace_back(id, std::move(words));
    }
    std::sort(row.grids.begin(), row.grids.end(),
              [](const auto &a, const auto &b) { return a.first < b.first; });
    row.first_id = row.grids.front().first;
    rows.push_back(std::move(row));
  }
  std::sort(ids.begin(), ids.end());
  if (ids.size() != 32) return false;
  for (int i = 0; i < 32; ++i) if (ids[i] != i + 1) return false;
  std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
    return a.first_id < b.first_id;
  });
  std::printf("[BSE_SEPARATE_PERSISTED] owners=%zu grids=32 samples=800 publish=0\n", rows.size());
  for (const Row &row : rows) {
    std::printf("[BSE_SEPARATE_RAW] owner=%d bytes=%zu data=", row.first_id, row.bytes.size());
    for (const unsigned char value : row.bytes) std::printf("%02x", unsigned(value));
    std::printf("\n");
    for (const auto &grid : row.grids) {
      std::printf("[BSE_SEPARATE_HR] corner=%d data=", grid.first);
      for (const uint32_t bits : grid.second) std::printf("%08x", unsigned(bits));
      std::printf("\n");
    }
  }
  std::fflush(stdout);
  return true;
}
catch (...) {
  return false;
}

static wmOperatorStatus edbm_separate_exec(bContext *C, wmOperator *op)
{
  Main *bmain = CTX_data_main(C);
  Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const int type = RNA_enum_get(op->ptr, "type");
  const char *snapshot = BLI_getenv("BLENDER_MULTIRES_SEPARATE_PERSISTED_V01");
  if (snapshot && snapshot[0] == '1' && snapshot[1] == '\0' &&
      type == MESH_SEPARATE_LOOSE) {
    /* Diagnostic route always cancels before any topology or Undo mutation.
     * SELECTED retains the already qualified E5E terminal path. */
    BKE_report(op->reports, RPT_ERROR,
               mesh_separate_persisted_snapshot(*bmain) ?
                   "Separate persisted snapshot captured" : "Separate persisted snapshot refused");
    return OPERATOR_CANCELLED;
  }
  bool changed_multi = false;
  bool layered_memfile = false;
  op->flag &= ~(OP_BSE_SEPARATE_MEMFILE | OP_BSE_SEPARATE_COMMITTED);

  if (ED_operator_editmesh(C)) {
    uint empty_selection_len = 0;
    Vector<Base *> bases = BKE_view_layer_array_from_bases_in_edit_mode_unique_data(
        *bmain, scene, view_layer, CTX_wm_view3d(C));
    const char *handoff_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_PREPARED_V01");
    const bool handoff = handoff_flag && handoff_flag[0] == '1' && handoff_flag[1] == '\0';
    if (handoff && (!G.background || type != MESH_SEPARATE_SELECTED || bases.size() != 1)) {
      BKE_report(op->reports, RPT_ERROR, "Separate prepared pair requires one background Edit Mesh");
      return OPERATOR_CANCELLED;
    }
    const char *checkpoint_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_CHECKPOINT_V01");
    const bool checkpoint = checkpoint_flag && checkpoint_flag[0] == '1' &&
                            checkpoint_flag[1] == '\0';
    const char *live_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_LIVE_MAIN_V01");
    const bool live_rehearsal = live_flag && live_flag[0] == '1' && live_flag[1] == '\0';
    const char *terminal_flag = BLI_getenv("BLENDER_MULTIRES_SEPARATE_TERMINAL_V01");
    const bool terminal = terminal_flag && terminal_flag[0] == '1' && terminal_flag[1] == '\0';
    const char *post_fault = BLI_getenv("BLENDER_MULTIRES_SEPARATE_POST_FAIL_V01");
    const bool inject_post = post_fault && post_fault[0] == '1' && post_fault[1] == '\0';
    if ((terminal && (!live_rehearsal || !checkpoint || !handoff)) ||
        (inject_post && !terminal)) {
      BKE_report(op->reports, RPT_ERROR, "Separate terminal requires corrected checkpoint and live preparation");
      return OPERATOR_CANCELLED;
    }
    if (live_rehearsal && !checkpoint) {
      BKE_report(op->reports, RPT_ERROR, "Separate live rehearsal requires corrected checkpoint");
      return OPERATOR_CANCELLED;
    }
    if (checkpoint) {
      if (!handoff || !G.background || type != MESH_SEPARATE_SELECTED || bases.size() != 1 ||
          !mesh_separate_checkpoint_probe(C, *bases[0]->object)) {
        BKE_report(op->reports, RPT_ERROR, "Separate corrected checkpoint refused");
        return OPERATOR_CANCELLED;
      }
      /* Do not keep a Base or BMesh pointer from before MemFile encoding. */
      bases = BKE_view_layer_array_from_bases_in_edit_mode_unique_data(
          *bmain, scene, view_layer, CTX_wm_view3d(C));
      if (bases.size() != 1) return OPERATOR_CANCELLED;
    }
    for (const Base *base : bases) {
      if (type == MESH_SEPARATE_SELECTED) {
        BMEditMesh *em = BKE_editmesh_from_object(base->object);
        if (em->bm->totfacesel > 0) {
          std::unique_ptr<SeparatePreparedPair> prepared;
          if (const char *error = mesh_separate_prepare_selected_probe(
                  C, *base->object, *em->bm, *bmain, handoff ? &prepared : nullptr)) {
            BKE_report(op->reports, RPT_ERROR, error);
            return OPERATOR_CANCELLED;
          }
          if (handoff) {
            if (!prepared || !mesh_separate_prepared_pair_valid(*base->object, *prepared)) {
              BKE_report(op->reports, RPT_ERROR, "Separate prepared pair handoff failed");
              return OPERATOR_CANCELLED;
            }
            if (live_rehearsal) {
              bool committed = false;
              if (!mesh_separate_main_rehearsal(C, *base->object, *prepared,
                                                 terminal, inject_post, &committed)) {
                BKE_report(op->reports, RPT_ERROR, "Separate live Main rehearsal failed");
                return OPERATOR_CANCELLED;
              }
              prepared.reset();
              if (committed) {
                op->flag |= OP_BSE_SEPARATE_COMMITTED;
                DEG_relations_tag_update(bmain);
                WM_event_add_notifier(C, NC_OBJECT | ND_DRAW, nullptr);
                ED_outliner_select_sync_from_object_tag(C);
                return OPERATOR_FINISHED;
              }
              if (terminal) {
                BKE_report(op->reports, RPT_ERROR, "Separate post-MemFile refused; scene restored");
                return OPERATOR_CANCELLED;
              }
              BKE_report(op->reports, RPT_ERROR,
                         "Separate live Main rehearsal rolled back; publication is not yet available");
              return OPERATOR_CANCELLED;
            }
            /* Still no global Main mutation in the E5A/E5B lanes. */
            prepared.reset();
            BKE_report(op->reports, RPT_ERROR,
                       "Separate detached native transfer and rollback validated; publication is not yet available");
            return OPERATOR_CANCELLED;
          }
        }
      }
      if (handoff) {
        BKE_report(op->reports, RPT_ERROR, "Separate prepared pair needs a selected face subset");
        return OPERATOR_CANCELLED;
      }
      if (!mesh_separate_correction_preflight(*base->object, op->reports)) {
        return OPERATOR_CANCELLED;
      }
    }
    /* SEP10G: test the native global checkpoint route on the existing
     * ordinary layered Selection Separate. Corrected companions still
     * refuse in the earlier preflight; diagnostics never reach this block.
     * Restrict to a top-level single-object partial face partition. */
    const char *profile_env = BLI_getenv("BLENDER_MULTIRES_HIGH_SEPARATE_PROFILE_V01");
    const bool profile = profile_env && std::strcmp(profile_env, "1") == 0;
    const auto phase = [profile](const char *name, std::chrono::steady_clock::time_point start) {
      if (profile) {
        const double seconds = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - start).count();
        std::fprintf(stderr, "[BSE_HIGH_SEPARATE_PROFILE] phase=%s seconds=%.9f\n", name, seconds);
      }
    };
    const char *memfile = BLI_getenv("BLENDER_MULTIRES_SEPARATE_MEMFILE_V01");
    if (memfile && memfile[0] == '1' && memfile[1] == '\0') {
      bool has_companions = false;
      for (const Base *base : bases) {
        for (const ModifierData &md : base->object->modifiers) {
          if (md.type == eModifierType_Multires) {
            has_companions |= bke::multires_layers::has_persistent_companions(
                reinterpret_cast<const MultiresModifierData &>(md));
          }
        }
      }
      if (has_companions) {
        if (type != MESH_SEPARATE_SELECTED || bases.size() != 1) {
          BKE_report(op->reports, RPT_ERROR, "Separate MemFile experiment requires a single Edit Mesh selection");
          return OPERATOR_CANCELLED;
        }
        Object *const original = bases[0]->object;
        /* FIX02-B: diagnostic bridge, restricted to one ordinary Edit Mesh.
         * No legacy writer is admitted until the existing idle gate succeeds.
         * Materialization is representation-only; the topology is unchanged. */
        const char *rebind = BLI_getenv("BLENDER_MULTIRES_HIGH_SEPARATE_REBIND_V01");
        if (rebind && std::strcmp(rebind, "1") == 0) {
          using namespace bke::multires_layers;
          auto *mmd = reinterpret_cast<MultiresModifierData *>(
              BKE_modifiers_findby_type(original, eModifierType_Multires));
          BMEditMesh *initial_edit = BKE_editmesh_from_object(original);
          if (mmd && !legacy_high_stack_write_allowed(*mmd)) {
            if (original->modifiers.count() != 1 || !initial_edit || !initial_edit->bm ||
                initial_edit->bm->totfacesel <= 0 ||
                initial_edit->bm->totfacesel >= initial_edit->bm->totface ||
                !mesh_separate_checkpoint_idle(C, *original) ||
                !high_stack_transfer_allowed(*mmd)) {
              BKE_report(op->reports, RPT_ERROR, "High Separate rebind idle gate refused");
              return OPERATOR_CANCELLED;
            }
            const auto materialize_start = std::chrono::steady_clock::now();
            size_t copied = 0;
            /* Zero-copy-only first qualification: do not allocate copied pages
             * until reader retirement and a memory budget are qualified. */
            if (!materialize_high_stack_for_legacy(*mmd, 0, copied) ||
                !legacy_high_stack_write_allowed(*mmd)) {
              BKE_report(op->reports, RPT_ERROR, "High Separate rebind materialization refused");
              return OPERATOR_CANCELLED;
            }
            phase("materialize", materialize_start);
            std::fprintf(stderr, "[BSE_HIGH_SEPARATE_REBIND] materialized=1 copied=%zu\n", copied);
          }
        }
        const auto checkpoint_start = std::chrono::steady_clock::now();
        BMEditMesh *em = BKE_editmesh_from_object(original);
        if (!em || !em->bm || em->bm->totfacesel <= 0 ||
            em->bm->totfacesel >= em->bm->totface ||
            !ED_undo_layered_separate_begin(C))
        {
          BKE_report(op->reports, RPT_ERROR, "Separate could not establish the pre-mutation MemFile checkpoint");
          return OPERATOR_CANCELLED;
        }
        phase("pre_checkpoint", checkpoint_start);
        /* MemFile encoding can flush the edit cage. Reacquire the bases
         * and validate the persistent source before using any pointers. */
        bases = BKE_view_layer_array_from_bases_in_edit_mode_unique_data(
            *bmain, scene, view_layer, CTX_wm_view3d(C));
        if (bases.size() != 1 || bases[0]->object != original ||
            !mesh_separate_correction_preflight(*original, op->reports))
        {
          return OPERATOR_CANCELLED;
        }
        em = BKE_editmesh_from_object(original);
        if (!em || !em->bm || em->bm->totfacesel <= 0 ||
            em->bm->totfacesel >= em->bm->totface)
        {
          return OPERATOR_CANCELLED;
        }
        layered_memfile = true;
      }
    }
    for (const int base_index : bases.index_range()) {
      Base *base = bases[base_index];
      BMEditMesh *em = BKE_editmesh_from_object(base->object);

      if (type == 0) {
        if ((em->bm->totvertsel == 0) && (em->bm->totedgesel == 0) && (em->bm->totfacesel == 0)) {
          /* when all objects has no selection */
          if (++empty_selection_len == bases.size()) {
            BKE_report(op->reports, RPT_ERROR, "Nothing selected");
          }
          continue;
        }
      }

      /* editmode separate */
      const auto separate_start = std::chrono::steady_clock::now();
      bool changed = false;
      switch (type) {
        case MESH_SEPARATE_SELECTED:
          changed = mesh_separate_selected(bmain, scene, view_layer, base, em->bm);
          break;
        case MESH_SEPARATE_MATERIAL:
          changed = mesh_separate_material(bmain, scene, view_layer, base, em->bm);
          break;
        case MESH_SEPARATE_LOOSE:
          changed = mesh_separate_loose(bmain, scene, view_layer, base, em->bm);
          break;
        default:
          BLI_assert(0);
          break;
      }

      phase("partition", separate_start);
      if (changed) {
        const auto update_start = std::chrono::steady_clock::now();
        EDBMUpdate_Params params{};
        params.calc_looptris = true;
        params.calc_normals = false;
        params.is_destructive = true;
        EDBM_update(id_cast<Mesh *>(base->object->data), &params);
        phase("editmesh_update", update_start);
      }
      changed_multi |= changed;
    }
  }
  else {
    if (type == MESH_SEPARATE_SELECTED) {
      BKE_report(op->reports, RPT_ERROR, "Selection not supported in object mode");
      return OPERATOR_CANCELLED;
    }

    /* Preflight all selected objects before separating any of them. */
    bool admitted = true;
    CTX_DATA_BEGIN (C, Base *, base, selected_editable_bases) {
      if (base->object->type == OB_MESH &&
          !mesh_separate_correction_preflight(*base->object, op->reports))
      {
        admitted = false;
        break;
      }
    }
    CTX_DATA_END;
    if (!admitted) {
      return OPERATOR_CANCELLED;
    }

    /* object mode separate */
    CTX_DATA_BEGIN (C, Base *, base_iter, selected_editable_bases) {
      Object *ob = base_iter->object;
      if (ob->type != OB_MESH) {
        continue;
      }
      Mesh *mesh = id_cast<Mesh *>(ob->data);
      if (!BKE_id_is_editable(bmain, &mesh->id)) {
        continue;
      }

      BMeshCreateParams create_params{};
      create_params.use_toolflags = true;
      BMesh *bm_old = BM_mesh_create(&bm_mesh_allocsize_default, &create_params);

      BMeshFromMeshParams from_mesh_params{};
      from_mesh_params.calc_face_normal = true;
      from_mesh_params.calc_vert_normal = true;
      BM_mesh_bm_from_me(bm_old, mesh, &from_mesh_params);

      bool changed = false;
      switch (type) {
        case MESH_SEPARATE_MATERIAL:
          changed = mesh_separate_material(bmain, scene, view_layer, base_iter, bm_old);
          break;
        case MESH_SEPARATE_LOOSE:
          changed = mesh_separate_loose(bmain, scene, view_layer, base_iter, bm_old);
          break;
        default:
          BLI_assert(0);
          break;
      }

      if (changed) {
        BMeshToMeshParams to_mesh_params{};
        to_mesh_params.calc_object_remap = true;
        BM_mesh_bm_to_me(bmain, bm_old, mesh, &to_mesh_params);
        BKE_sculptsession_free_pbvh(*ob);
        DEG_id_tag_update(&mesh->id, ID_RECALC_GEOMETRY_ALL_MODES);
        WM_event_add_notifier(C, NC_GEOM | ND_DATA, mesh);
      }

      BM_mesh_free(bm_old);

      changed_multi |= changed;
    }
    CTX_DATA_END;
  }

  if (changed_multi) {
    if (layered_memfile) {
      /* Only a finished operation may request a global post-state. The WM
       * already calls ED_undo_push_op for this top-level undo operator. */
      op->flag |= OP_BSE_SEPARATE_MEMFILE;
      bmain->is_memfile_undo_flush_needed = true;
    }
    /* delay depsgraph recalc until all objects are duplicated */
    DEG_relations_tag_update(bmain);
    WM_event_add_notifier(C, NC_OBJECT | ND_DRAW, nullptr);
    ED_outliner_select_sync_from_object_tag(C);

    return OPERATOR_FINISHED;
  }

  return OPERATOR_CANCELLED;
}

void MESH_OT_separate(wmOperatorType *ot)
{
  static const EnumPropertyItem prop_separate_types[] = {
      {MESH_SEPARATE_SELECTED, "SELECTED", 0, "Selection", ""},
      {MESH_SEPARATE_MATERIAL, "MATERIAL", 0, "By Material", ""},
      {MESH_SEPARATE_LOOSE, "LOOSE", 0, "By Loose Parts", ""},
      {0, nullptr, 0, nullptr, nullptr},
  };

  /* identifiers */
  ot->name = "Separate";
  ot->description = "Separate selected geometry into a new mesh";
  ot->idname = "MESH_OT_separate";

  /* API callbacks. */
  ot->invoke = WM_menu_invoke;
  ot->exec = edbm_separate_exec;
  ot->poll = ED_operator_scene_editable; /* object and editmode */

  /* flags */
  ot->flag = OPTYPE_UNDO;

  ot->prop = RNA_def_enum(
      ot->srna, "type", prop_separate_types, MESH_SEPARATE_SELECTED, "Type", "");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Triangle Fill Operator
 * \{ */

static wmOperatorStatus edbm_fill_exec(bContext *C, wmOperator *op)
{
  const bool use_beauty = RNA_boolean_get(op->ptr, "use_beauty");

  bool has_selected_edges = false, has_faces_filled = false;

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    const int totface_orig = em->bm->totface;

    if (em->bm->totedgesel == 0) {
      continue;
    }
    has_selected_edges = true;

    BMOperator bmop;
    if (!EDBM_op_init(
            em, &bmop, op, "triangle_fill edges=%he use_beauty=%b", BM_ELEM_SELECT, use_beauty))
    {
      continue;
    }

    BMO_op_exec(em->bm, &bmop);

    /* cancel if nothing was done */
    if (totface_orig == em->bm->totface) {
      EDBM_op_finish(em, &bmop, op, true);
      continue;
    }
    has_faces_filled = true;

    /* select new geometry */
    BMO_slot_buffer_hflag_enable(
        em->bm, bmop.slots_out, "geom.out", BM_FACE | BM_EDGE, BM_ELEM_SELECT, true);

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  if (!has_selected_edges) {
    BKE_report(op->reports, RPT_ERROR, "No edges selected");
    return OPERATOR_CANCELLED;
  }

  if (!has_faces_filled) {
    BKE_report(op->reports, RPT_WARNING, "No faces filled");
    return OPERATOR_CANCELLED;
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_fill(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Fill";
  ot->idname = "MESH_OT_fill";
  ot->description = "Fill a selected edge loop with faces";
  ot->translation_context = BLT_I18NCONTEXT_ID_MESH;

  /* API callbacks. */
  ot->exec = edbm_fill_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_boolean(ot->srna, "use_beauty", true, "Beauty", "Use best triangulation division");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Grid Fill Operator
 * \{ */

static bool bm_edge_test_fill_grid_cb(BMEdge *e, void * /*bm_v*/)
{
  return BM_elem_flag_test_bool(e, BM_ELEM_SELECT);
}

static float edbm_fill_grid_vert_tag_angle(BMVert *v)
{
  BMIter iter;
  BMEdge *e_iter;
  BMVert *v_pair[2];
  int i = 0;
  BM_ITER_ELEM (e_iter, &iter, v, BM_EDGES_OF_VERT) {
    if (BM_elem_flag_test(e_iter, BM_ELEM_TAG)) {
      v_pair[i++] = BM_edge_other_vert(e_iter, v);
    }
  }
  BLI_assert(i == 2);

  return fabsf(float(M_PI) - angle_v3v3v3(v_pair[0]->co, v->co, v_pair[1]->co));
}

/**
 * non-essential utility function to select 2 open edge loops from a closed loop.
 */
static bool edbm_fill_grid_prepare(BMesh *bm, int offset, int *span_p, const bool span_calc)
{
  /* angle differences below this value are considered 'even'
   * in that they shouldn't be used to calculate corners used for the 'span' */
  const float eps_even = 1e-3f;
  BMEdge *e;
  BMIter iter;
  int count;
  int span = *span_p;

  ListBaseT<BMEdgeLoopStore> eloops = {nullptr};
  BMEdgeLoopStore *el_store;
  // LinkData *el_store;

  count = BM_mesh_edgeloops_find(bm, &eloops, bm_edge_test_fill_grid_cb, bm);
  el_store = static_cast<BMEdgeLoopStore *>(eloops.first);

  if (count != 1) {
    /* Let the operator use the selection flags,
     * most likely failing with an error in this case. */
    BM_mesh_edgeloops_free(&eloops);
    return false;
  }

  /* Only tag edges that are part of a loop. */
  BM_ITER_MESH (e, &iter, bm, BM_EDGES_OF_MESH) {
    BM_elem_flag_disable(e, BM_ELEM_TAG);
  }
  const int verts_len = BM_edgeloop_length_get(el_store);
  const int edges_len = verts_len - (BM_edgeloop_is_closed(el_store) ? 0 : 1);
  BMEdge **edges = MEM_new_array_uninitialized<BMEdge *>(edges_len, __func__);
  BM_edgeloop_edges_get(el_store, edges);
  for (int i = 0; i < edges_len; i++) {
    BM_elem_flag_enable(edges[i], BM_ELEM_TAG);
  }

  if (span_calc) {
    span = verts_len / 4;
  }
  else {
    span = min_ii(span, (verts_len / 2) - 1);
  }
  offset = mod_i(offset, verts_len);

  if ((count == 1) && ((verts_len & 1) == 0) && (verts_len == edges_len)) {

    /* be clever! detect 2 edge loops from one closed edge loop */
    ListBaseT<LinkData> *verts = BM_edgeloop_verts_get(el_store);
    BMVert *v_act = BM_mesh_active_vert_get(bm);
    LinkData *v_act_link;
    int i;

    if (v_act && (v_act_link = static_cast<LinkData *>(
                      BLI_findptr(verts, v_act, offsetof(LinkData, data)))))
    {
      /* pass */
    }
    else {
      /* find the vertex with the best angle (a corner vertex) */
      LinkData *v_link_best = nullptr;
      float angle_best = -1.0f;
      for (LinkData &v_link : *verts) {
        const float angle = edbm_fill_grid_vert_tag_angle(static_cast<BMVert *>(v_link.data));
        if ((angle > angle_best) || (v_link_best == nullptr)) {
          angle_best = angle;
          v_link_best = &v_link;
        }
      }

      v_act_link = v_link_best;
      v_act = static_cast<BMVert *>(v_act_link->data);
    }

    /* set this vertex first */
    BLI_listbase_rotate_first(verts, v_act_link);

    if (offset != 0) {
      v_act_link = static_cast<LinkData *>(BLI_findlink(verts, offset));
      v_act = static_cast<BMVert *>(v_act_link->data);
      BLI_listbase_rotate_first(verts, v_act_link);
    }

    /* Run again to update the edge order from the rotated vertex list. */
    BM_edgeloop_edges_get(el_store, edges);

    if (span_calc) {
      /* calculate the span by finding the next corner in 'verts'
       * we don't know what defines a corner exactly so find the 4 verts
       * in the loop with the greatest angle.
       * Tag them and use the first tagged vertex to calculate the span.
       *
       * NOTE: we may have already checked 'edbm_fill_grid_vert_tag_angle()' on each
       * vert, but advantage of de-duplicating is minimal. */
      SortPtrByFloat *ele_sort = MEM_new_array_uninitialized<SortPtrByFloat>(verts_len, __func__);
      LinkData *v_link;
      for (v_link = static_cast<LinkData *>(verts->first), i = 0; v_link;
           v_link = v_link->next, i++)
      {
        BMVert *v = static_cast<BMVert *>(v_link->data);
        const float angle = edbm_fill_grid_vert_tag_angle(v);
        ele_sort[i].sort_value = angle;
        ele_sort[i].data = v_link;

        /* Do not allow the best corner or the diagonally opposite corner to be detected. */
        if (ELEM(i, 0, verts_len / 2)) {
          ele_sort[i].sort_value = 0;
        }
      }

      qsort(ele_sort, verts_len, sizeof(*ele_sort), BLI_sortutil_cmp_float_reverse);

      /* Check that we have at least 3 corners.
       * The excluded corners are the last and second from last elements (both reset to 0).
       * The best remaining corner is `ele_sort[0]`
       * if the angle on the best remaining corner is roughly the same as the third-last,
       * then we can't calculate 3+ corners - fallback to the even span. */
      if ((ele_sort[0].sort_value - ele_sort[verts_len - 3].sort_value) > eps_even) {
        span = BLI_findindex(verts, ele_sort[0].data);
      }
      MEM_delete(ele_sort);
    }
    /* end span calc */
    int start = 0;

    /* The algorithm needs to iterate the shorter distance, between the best and second best vert.
     * If the second best vert is near the beginning of the loop, it starts at 0 and walks forward.
     * If, instead, the second best vert is near the end of the loop, then it starts at the second
     * best vertex and walks to the end of the loop. */
    if (span > verts_len / 2) {
      span = (verts_len)-span;
      start = (verts_len / 2) - span;
    }

    /* un-flag 'rails' */
    for (i = start; i < start + span; i++) {
      BM_elem_flag_disable(edges[i], BM_ELEM_TAG);
      BM_elem_flag_disable(edges[(verts_len / 2) + i], BM_ELEM_TAG);
    }
  }
  /* else let the bmesh-operator handle it */

  BM_mesh_edgeloops_free(&eloops);
  MEM_delete(edges);

  *span_p = span;

  return true;
}

struct FillGridSplitJoin {
  BMOperator weld_op;
  BMOperator delete_op;
};

/**
 * This function has two responsibilities:
 *
 * - Flush #BM_ELEM_SELECT to #BM_ELEM_TAG (on selected faces edges & vertices too).
 * - Return false if there are no boundary edges, or any of the "boundary" vertices has
 *   more than 2 face users (unsupported).
 *
 * \note Selection pre-processing here avoids having to handle much more
 * complicated errors that can lead to mesh corruption, see #160546.
 */
static bool bm_faces_select_to_tag_with_manifold_bounds_check(BMesh *bm)
{
  BM_mesh_elem_hflag_disable_all(bm, BM_VERT | BM_EDGE, BM_ELEM_TAG, false);
  BMIter iter;
  BMFace *f;
  BM_ITER_MESH (f, &iter, bm, BM_FACES_OF_MESH) {
    if (BM_elem_flag_test(f, BM_ELEM_SELECT)) {
      BM_elem_flag_enable(f, BM_ELEM_TAG);
      BMIter liter;
      BMLoop *l;
      BM_ITER_ELEM (l, &liter, f, BM_LOOPS_OF_FACE) {
        BM_elem_flag_enable(l->v, BM_ELEM_TAG);
        BM_elem_flag_enable(l->e, BM_ELEM_TAG);
      }
    }
    else {
      BM_elem_flag_disable(f, BM_ELEM_TAG);
    }
  }

  BM_mesh_elem_index_ensure(bm, BM_VERT);
  blender::Array<uint8_t> vert_boundary_edge_counts(bm->totvert, 0);
  int boundary_edges_count = 0;
  BMEdge *e;
  BM_ITER_MESH (e, &iter, bm, BM_EDGES_OF_MESH) {
    int faces_tagged = 0;
    BMIter fiter;
    BMFace *f;
    BM_ITER_ELEM (f, &fiter, e, BM_FACES_OF_EDGE) {
      if (BM_elem_flag_test(f, BM_ELEM_TAG)) {
        if (++faces_tagged == 2) {
          break;
        }
      }
    }
    if (faces_tagged == 1) {
      boundary_edges_count++;
      for (int i = 0; i < 2; i++) {
        const BMVert *v = *((&e->v1) + i);
        /* There is no need to check for a count of 1 since we only evaluate
         * edges from face-boundaries the final count will never be one. */
        if (++vert_boundary_edge_counts[BM_elem_index_get(v)] == 3) {
          return false;
        }
      }
    }
  }

  /* No boundary means the faces form a closed region with nothing to grid fill. */
  return boundary_edges_count != 0;
}

/**
 * Split the current selection into a separate island and prepare to rejoin it.
 *
 * This is done only when there are faces selected. Once split this way, fill_grid will
 * interpolate using only the data from the selected faces, not the data from the surrounding
 * faces. This matters for UV edges and face corner colors - the data from the faces being
 * replaced is the right data to use for the interpolation. This relies on the fact that the
 * "exterior" edge of an island is topologically the same as the "interior" edge around a hole.
 *
 * \param em: The edit-mesh to operate on.
 * \return the split join state.
 */
static FillGridSplitJoin *edbm_fill_grid_split_join_init(BMEditMesh *em)
{
  /* Convert selection to tags, so `split` doesn't run on disconnected geometry.
   * The only user of the tag is the call to #BMO_slot_buffer_from_enabled_hflag below. */
  if (!bm_faces_select_to_tag_with_manifold_bounds_check(em->bm)) {
    return nullptr;
  }

  FillGridSplitJoin *split_join = MEM_new_zeroed<FillGridSplitJoin>(__func__);

  /* Split the tagged faces into an island. */
  BMOperator split_op;
  BMO_op_init(em->bm, &split_op, 0, "split");
  BMO_slot_buffer_from_enabled_hflag(
      em->bm, &split_op, split_op.slots_in, "geom", BM_FACE | BM_EDGE | BM_VERT, BM_ELEM_TAG);
  BMO_op_exec(em->bm, &split_op);

  /* Setup the weld op that will undo the split.
   * Switch the selection to the corresponding edges on the island instead of the edges around the
   * hole, so fill_grid will interpolate using the face and loop data from the island.
   * Also create a new map for the weld, which maps pairs of verts instead of pairs of edges. */
  BMO_op_init(em->bm, &split_join->weld_op, 0, "weld_verts");
  BMOpSlot *weld_target_map = BMO_slot_get(split_join->weld_op.slots_in, "targetmap");
  BMOIter siter;
  BMEdge *e;
  BMO_ITER (e, &siter, split_op.slots_out, "boundary_map.out", 0) {
    BMEdge *e_dst = static_cast<BMEdge *>(BMO_iter_map_value_ptr(&siter));

    BLI_assert(e_dst);

    /* For edges, flip the selection from the edge of the hole to the edge of the island. */
    BM_elem_flag_enable(e_dst, BM_ELEM_SELECT);

    /* When these match, the source edge has been deleted. */
    if (e != e_dst) {
      BM_elem_flag_disable(e, BM_ELEM_SELECT);

      /* For verts, flip the selection from the edge of the hole to the edge of the island.
       * Also add it to the weld map. But check selection first. Don't try to add the same vert to
       * the map more than once. If the selection was changed false, it's already been processed.
       */
      if (BM_elem_flag_test(e->v1, BM_ELEM_SELECT)) {
        BM_elem_flag_disable(e->v1, BM_ELEM_SELECT);
        BM_elem_flag_enable(e_dst->v1, BM_ELEM_SELECT);
        BMO_slot_map_elem_insert(&split_join->weld_op, weld_target_map, e->v1, e_dst->v1);
      }
      if (BM_elem_flag_test(e->v2, BM_ELEM_SELECT)) {
        BM_elem_flag_disable(e->v2, BM_ELEM_SELECT);
        BM_elem_flag_enable(e_dst->v2, BM_ELEM_SELECT);
        BMO_slot_map_elem_insert(&split_join->weld_op, weld_target_map, e->v2, e_dst->v2);
      }
    }
  }

  /* Store the island for removal once it has been replaced by new fill_grid geometry. */
  BMO_op_init(em->bm, &split_join->delete_op, 0, "delete");
  BMO_slot_int_set(split_join->delete_op.slots_in, "context", DEL_FACES);
  BMO_slot_buffer_hflag_enable(
      em->bm, split_op.slots_out, "geom.out", BM_FACE, BM_ELEM_SELECT, false);
  BMO_slot_buffer_from_enabled_hflag(em->bm,
                                     &split_join->delete_op,
                                     split_join->delete_op.slots_in,
                                     "geom",
                                     BM_FACE,
                                     BM_ELEM_SELECT);

  /* Clean up the split operator. */
  BMO_op_finish(em->bm, &split_op);

  return split_join;
}

/**
 * Restore the mesh after split and fill_grid.
 *
 * \param em: The editmesh to work on
 * \param op: the wmOperator being run
 * \param split_join: the saved split join state.
 * \param changed: true, if the fill_grid that was run worked.
 */
static void edbm_fill_grid_split_join_finish(BMEditMesh *em,
                                             wmOperator *op,
                                             FillGridSplitJoin *split_join,
                                             bool changed)
{

  /* If fill_grid worked, delete the replaced faces. Otherwise, restore original selection. */
  if (changed) {
    BMO_op_exec(em->bm, &split_join->delete_op);
  }
  else {
    BMO_slot_buffer_hflag_enable(
        em->bm, split_join->delete_op.slots_in, "geom", BM_ALL_NOLOOP, BM_ELEM_SELECT, true);
  }
  BMO_op_finish(em->bm, &split_join->delete_op);

  /* If fill_grid created geometry from faces after those faces had been split
   * from the rest of the mesh, the geometry it generated will be inward-facing.
   * (using the fill_grid on an island instead of a hole is 'inside out'.) Fix it.
   * This is the same as #edbm_flip_normals_face_winding without the #EDBM_update
   * since that will happen later. */
  if (changed) {
    BMLoopNorEditDataArray *lnors_ed_arr = flip_custom_normals_init_data(em->bm);
    EDBM_op_callf(em, op, "reverse_faces faces=%hf flip_multires=%b", BM_ELEM_SELECT, true);
    if (lnors_ed_arr) {
      flip_custom_normals(em->bm, lnors_ed_arr);
      BM_loop_normal_editdata_array_free(lnors_ed_arr);
    }
  }

  /* Put the mesh back together. */
  BMO_op_exec(em->bm, &split_join->weld_op);
  BMO_op_finish(em->bm, &split_join->weld_op);

  MEM_delete(split_join);
}

static wmOperatorStatus edbm_fill_grid_exec(bContext *C, wmOperator *op)
{
  const bool use_interp_simple = RNA_boolean_get(op->ptr, "use_interp_simple");

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (uint ob_index = 0; ob_index < objects.size(); ob_index++) {

    Object *obedit = objects[ob_index];
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    if (em->bm->totedgesel == 0) {
      continue;
    }

    bool use_prepare = true;
    const bool use_smooth = edbm_add_edge_face__smooth_get(em->bm);

    FillGridSplitJoin *split_join = nullptr;
    if (em->bm->totfacesel != 0) {
      split_join = edbm_fill_grid_split_join_init(em);
      if (split_join == nullptr) {
        /* The selected faces don't have a clean boundary to grid fill from, skip this object
         * rather than falling through to a grid fill that would run over the existing faces. */
        continue;
      }
    }

    const int totedge_orig = em->bm->totedge;
    const int totface_orig = em->bm->totface;

    if (use_prepare) {
      /* use when we have a single loop selected */
      PropertyRNA *prop_span = RNA_struct_find_property(op->ptr, "span");
      PropertyRNA *prop_offset = RNA_struct_find_property(op->ptr, "offset");
      bool calc_span;

      int span;
      int offset;

      /* Only reuse on redo because these settings need to match the current selection.
       * We never want to use them on other geometry, repeat last for eg, see: #60777. */
      if (((op->flag & OP_IS_INVOKE) || (op->flag & OP_IS_REPEAT_LAST) == 0) &&
          RNA_property_is_set(op->ptr, prop_span))
      {
        span = RNA_property_int_get(op->ptr, prop_span);
        calc_span = false;
      }
      else {
        /* Will be overwritten if possible. */
        span = 0;
        calc_span = true;
      }

      offset = RNA_property_int_get(op->ptr, prop_offset);

      /* in simple cases, move selection for tags, but also support more advanced cases */
      use_prepare = edbm_fill_grid_prepare(em->bm, offset, &span, calc_span);

      RNA_property_int_set(op->ptr, prop_span, span);
    }
    /* end tricky prepare code */

    bool changed = EDBM_op_call_and_selectf(
        em,
        op,
        "faces.out",
        true,
        "grid_fill edges=%he mat_nr=%i use_smooth=%b use_interp_simple=%b",
        use_prepare ? BM_ELEM_TAG : BM_ELEM_SELECT,
        em->mat_nr,
        use_smooth,
        use_interp_simple);

    /* Check that the results match the return value. */
    const bool has_geometry_changed = totedge_orig != em->bm->totedge ||
                                      totface_orig != em->bm->totface;
    BLI_assert(changed == has_geometry_changed);
    UNUSED_VARS_NDEBUG(has_geometry_changed);

    /* If a split/join in progress, finish it. */
    if (split_join) {
      edbm_fill_grid_split_join_finish(em, op, split_join, changed);
    }

    /* Update the object. */
    if (changed || split_join) {
      EDBMUpdate_Params params{};
      params.calc_looptris = true;
      params.calc_normals = false;
      params.is_destructive = true;
      EDBM_update(id_cast<Mesh *>(obedit->data), &params);
    }
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_fill_grid(wmOperatorType *ot)
{
  PropertyRNA *prop;

  /* identifiers */
  ot->name = "Grid Fill";
  ot->description = "Fill grid from two loops";
  ot->idname = "MESH_OT_fill_grid";

  /* API callbacks. */
  ot->exec = edbm_fill_grid_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* properties */
  prop = RNA_def_int(ot->srna, "span", 1, 1, 1000, "Span", "Number of grid columns", 1, 100);
  RNA_def_property_flag(prop, PROP_SKIP_SAVE);
  prop = RNA_def_int(ot->srna,
                     "offset",
                     0,
                     -1000,
                     1000,
                     "Offset",
                     "Vertex that is the corner of the grid",
                     -100,
                     100);
  RNA_def_property_flag(prop, PROP_SKIP_SAVE);
  RNA_def_boolean(ot->srna,
                  "use_interp_simple",
                  false,
                  "Simple Blending",
                  "Use simple interpolation of grid vertices");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Hole Fill Operator
 * \{ */

static wmOperatorStatus edbm_fill_holes_exec(bContext *C, wmOperator *op)
{
  const int sides = RNA_int_get(op->ptr, "sides");

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totedgesel == 0) {
      continue;
    }

    if (!EDBM_op_call_and_selectf(
            em, op, "faces.out", true, "holes_fill edges=%he sides=%i", BM_ELEM_SELECT, sides))
    {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_fill_holes(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Fill Holes";
  ot->idname = "MESH_OT_fill_holes";
  ot->description = "Fill in holes (boundary edge loops)";

  /* API callbacks. */
  ot->exec = edbm_fill_holes_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_int(ot->srna,
              "sides",
              4,
              0,
              1000,
              "Sides",
              "Number of sides in hole required to fill (zero fills all holes)",
              0,
              100);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Beauty Fill Operator
 * \{ */

static wmOperatorStatus edbm_beautify_fill_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  const float angle_max = M_PI;
  const float angle_limit = RNA_float_get(op->ptr, "angle_limit");
  char hflag;

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    if (angle_limit >= angle_max) {
      hflag = BM_ELEM_SELECT;
    }
    else {
      BMIter iter;
      BMEdge *e;

      BM_ITER_MESH (e, &iter, em->bm, BM_EDGES_OF_MESH) {
        BM_elem_flag_set(e,
                         BM_ELEM_TAG,
                         (BM_elem_flag_test(e, BM_ELEM_SELECT) &&
                          BM_edge_calc_face_angle_ex(e, angle_max) < angle_limit));
      }
      hflag = BM_ELEM_TAG;
    }

    if (!EDBM_op_call_and_selectf(
            em, op, "geom.out", true, "beautify_fill faces=%hf edges=%he", BM_ELEM_SELECT, hflag))
    {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_beautify_fill(wmOperatorType *ot)
{
  PropertyRNA *prop;

  /* identifiers */
  ot->name = "Beautify Faces";
  ot->idname = "MESH_OT_beautify_fill";
  ot->description = "Rearrange some faces to try to get less degenerated geometry";

  /* API callbacks. */
  ot->exec = edbm_beautify_fill_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* props */
  prop = RNA_def_float_rotation(ot->srna,
                                "angle_limit",
                                0,
                                nullptr,
                                0.0f,
                                DEG2RADF(180.0f),
                                "Max Angle",
                                "Angle limit",
                                0.0f,
                                DEG2RADF(180.0f));
  RNA_def_property_float_default(prop, DEG2RADF(180.0f));
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Poke Face Operator
 * \{ */

static wmOperatorStatus edbm_poke_face_exec(bContext *C, wmOperator *op)
{
  const float offset = RNA_float_get(op->ptr, "offset");
  const bool use_relative_offset = RNA_boolean_get(op->ptr, "use_relative_offset");
  const int center_mode = RNA_enum_get(op->ptr, "center_mode");

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    BMOperator bmop;
    EDBM_op_init(em,
                 &bmop,
                 op,
                 "poke faces=%hf offset=%f use_relative_offset=%b center_mode=%i",
                 BM_ELEM_SELECT,
                 offset,
                 use_relative_offset,
                 center_mode);
    BMO_op_exec(em->bm, &bmop);

    EDBM_flag_disable_all(em, BM_ELEM_SELECT);

    BMO_slot_buffer_hflag_enable(
        em->bm, bmop.slots_out, "verts.out", BM_VERT, BM_ELEM_SELECT, true);
    BMO_slot_buffer_hflag_enable(
        em->bm, bmop.slots_out, "faces.out", BM_FACE, BM_ELEM_SELECT, true);

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = true;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_poke(wmOperatorType *ot)
{
  static const EnumPropertyItem poke_center_modes[] = {
      {BMOP_POKE_MEDIAN_WEIGHTED,
       "MEDIAN_WEIGHTED",
       0,
       "Weighted Median",
       "Weighted median face center"},
      {BMOP_POKE_MEDIAN, "MEDIAN", 0, "Median", "Median face center"},
      {BMOP_POKE_BOUNDS, "BOUNDS", 0, "Bounds", "Face bounds center"},
      {0, nullptr, 0, nullptr, nullptr},
  };

  /* identifiers */
  ot->name = "Poke Faces";
  ot->idname = "MESH_OT_poke";
  ot->description = "Split a face into a fan";

  /* API callbacks. */
  ot->exec = edbm_poke_face_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_float_distance(
      ot->srna, "offset", 0.0f, -1e3f, 1e3f, "Poke Offset", "Poke Offset", -10.0f, 10.0f);
  RNA_def_boolean(ot->srna,
                  "use_relative_offset",
                  false,
                  "Offset Relative",
                  "Scale the offset by surrounding geometry");
  RNA_def_enum(ot->srna,
               "center_mode",
               poke_center_modes,
               BMOP_POKE_MEDIAN_WEIGHTED,
               "Poke Center",
               "Poke face center calculation");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Triangulate Face Operator
 * \{ */

static wmOperatorStatus edbm_quads_convert_to_tris_exec(bContext *C, wmOperator *op)
{
  const int quad_method = RNA_enum_get(op->ptr, "quad_method");
  const int ngon_method = RNA_enum_get(op->ptr, "ngon_method");
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);

  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    BMOperator bmop;
    BMOIter oiter;
    BMFace *f;

    BM_custom_loop_normals_to_vector_layer(em->bm);

    EDBM_op_init(em,
                 &bmop,
                 op,
                 "triangulate faces=%hf quad_method=%i ngon_method=%i",
                 BM_ELEM_SELECT,
                 quad_method,
                 ngon_method);
    BMO_op_exec(em->bm, &bmop);

    /* select the output */
    BMO_slot_buffer_hflag_enable(
        em->bm, bmop.slots_out, "faces.out", BM_FACE, BM_ELEM_SELECT, true);

    /* remove the doubles */
    BMO_ITER (f, &oiter, bmop.slots_out, "face_map_double.out", BM_FACE) {
      BM_face_kill(em->bm, f);
    }

    EDBM_selectmode_flush(em);

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }

    BM_custom_loop_normals_from_vector_layer(em->bm, false);

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_quads_convert_to_tris(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Triangulate Faces";
  ot->idname = "MESH_OT_quads_convert_to_tris";
  ot->description = "Triangulate selected faces";

  /* API callbacks. */
  ot->exec = edbm_quads_convert_to_tris_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_enum(ot->srna,
               "quad_method",
               rna_enum_modifier_triangulate_quad_method_items,
               MOD_TRIANGULATE_QUAD_BEAUTY,
               "Quad Method",
               "Method for splitting the quads into triangles");
  RNA_def_enum(ot->srna,
               "ngon_method",
               rna_enum_modifier_triangulate_ngon_method_items,
               MOD_TRIANGULATE_NGON_BEAUTY,
               "N-gon Method",
               "Method for splitting the n-gons into triangles");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Convert to Quads Operator
 * \{ */

#if 0 /* See comments at top of bmo_join_triangles.cc */
#  define USE_JOIN_TRIANGLE_TESTING_API
#endif

static wmOperatorStatus edbm_tris_convert_to_quads_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);

  Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  const bool do_seam = RNA_boolean_get(op->ptr, "seam");
  const bool do_sharp = RNA_boolean_get(op->ptr, "sharp");
  const bool do_uvs = RNA_boolean_get(op->ptr, "uvs");
  const bool do_vcols = RNA_boolean_get(op->ptr, "vcols");
  const bool do_materials = RNA_boolean_get(op->ptr, "materials");

#ifdef USE_JOIN_TRIANGLE_TESTING_API
  int merge_limit = RNA_int_get(op->ptr, "merge_limit");
  int neighbor_debug = RNA_int_get(op->ptr, "neighbor_debug");
#endif

  const float topology_influence = RNA_float_get(op->ptr, "topology_influence");
  const bool deselect_joined = RNA_boolean_get(op->ptr, "deselect_joined");

  float angle_face_threshold, angle_shape_threshold;
  bool is_face_pair;
  {
    int totelem_sel[3];
    EDBM_mesh_stats_multi(objects, nullptr, totelem_sel);
    is_face_pair = (totelem_sel[2] == 2);
  }

  /* When joining exactly 2 faces, no limit.
   * this is useful for one off joins while editing. */
  {
    PropertyRNA *prop;
    prop = RNA_struct_find_property(op->ptr, "face_threshold");
    if (is_face_pair && (RNA_property_is_set(op->ptr, prop) == false)) {
      angle_face_threshold = DEG2RADF(180.0f);
    }
    else {
      angle_face_threshold = RNA_property_float_get(op->ptr, prop);
    }

    prop = RNA_struct_find_property(op->ptr, "shape_threshold");
    if (is_face_pair && (RNA_property_is_set(op->ptr, prop) == false)) {
      angle_shape_threshold = DEG2RADF(180.0f);
    }
    else {
      angle_shape_threshold = RNA_property_float_get(op->ptr, prop);
    }
  }

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    BM_custom_loop_normals_to_vector_layer(em->bm);

    bool extend_selection = (deselect_joined == false);

#ifdef USE_JOIN_TRIANGLE_TESTING_API
    if (merge_limit != -1) {
      extend_selection = false;
    }
#endif

    if (!EDBM_op_call_and_selectf(
            em,
            op,
            "faces.out",
            extend_selection,
            "join_triangles faces=%hf angle_face_threshold=%f angle_shape_threshold=%f "
            "cmp_seam=%b cmp_sharp=%b cmp_uvs=%b cmp_vcols=%b cmp_materials=%b "
#ifdef USE_JOIN_TRIANGLE_TESTING_API
            "merge_limit=%i neighbor_debug=%i "
#endif
            "topology_influence=%f deselect_joined=%b",
            BM_ELEM_SELECT,
            angle_face_threshold,
            angle_shape_threshold,
            do_seam,
            do_sharp,
            do_uvs,
            do_vcols,
            do_materials,
#ifdef USE_JOIN_TRIANGLE_TESTING_API
            merge_limit + 1,
            neighbor_debug,
#endif
            topology_influence,
            deselect_joined))
    {
      continue;
    }

    if (deselect_joined) {
      /* When de-selecting faces outside of face mode:
       * failing to flush would leave an invalid selection. */
      if (em->selectmode & (SCE_SELECT_VERTEX | SCE_SELECT_EDGE)) {
        EDBM_selectmode_flush_ex(em, em->selectmode);
      }
    }
    EDBM_uvselect_clear(em);

    BM_custom_loop_normals_from_vector_layer(em->bm, false);

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

static void join_triangle_props(wmOperatorType *ot)
{
  PropertyRNA *prop;

#ifdef USE_JOIN_TRIANGLE_TESTING_API
  prop = RNA_def_int(ot->srna,
                     "merge_limit",
                     0,
                     -1,
                     INT_MAX,
                     "Merge Limit",
                     "Maximum number of merges",
                     -1,
                     INT_MAX);
  RNA_def_property_int_default(prop, -1);

  prop = RNA_def_int(ot->srna,
                     "neighbor_debug",
                     0,
                     0,
                     INT_MAX,
                     "Neighbor Debug",
                     "Neighbor to highlight",
                     0,
                     INT_MAX);
  RNA_def_property_int_default(prop, 0);
#endif

  prop = RNA_def_float_rotation(ot->srna,
                                "face_threshold",
                                0,
                                nullptr,
                                0.0f,
                                DEG2RADF(180.0f),
                                "Max Face Angle",
                                "Face angle limit",
                                0.0f,
                                DEG2RADF(180.0f));
  RNA_def_property_float_default(prop, DEG2RADF(40.0f));

  prop = RNA_def_float_rotation(ot->srna,
                                "shape_threshold",
                                0,
                                nullptr,
                                0.0f,
                                DEG2RADF(180.0f),
                                "Max Shape Angle",
                                "Shape angle limit",
                                0.0f,
                                DEG2RADF(180.0f));
  RNA_def_property_float_default(prop, DEG2RADF(40.0f));

  prop = RNA_def_float_factor(ot->srna,
                              "topology_influence",
                              0.0f,
                              0.0f,
                              2.0f,
                              "Topology Influence",
                              "How much to prioritize regular grids of quads as well as "
                              "quads that touch existing quads",
                              0.0f,
                              2.0f);

  RNA_def_boolean(ot->srna, "uvs", false, "Compare UVs", "");
  RNA_def_boolean(ot->srna, "vcols", false, "Compare Color Attributes", "");
  RNA_def_boolean(ot->srna, "seam", false, "Compare Seam", "");
  RNA_def_boolean(ot->srna, "sharp", false, "Compare Sharp", "");
  RNA_def_boolean(ot->srna, "materials", false, "Compare Materials", "");

  RNA_def_boolean(ot->srna,
                  "deselect_joined",
                  false,
                  "Deselect Joined",
                  "Only select remaining triangles that were not merged");
}

void MESH_OT_tris_convert_to_quads(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Triangles to Quads";
  ot->idname = "MESH_OT_tris_convert_to_quads";
  ot->description = "Merge triangles into four sided polygons where possible";

  /* API callbacks. */
  ot->exec = edbm_tris_convert_to_quads_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  join_triangle_props(ot);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Decimate Operator
 *
 * \note The function to decimate is intended for use as a modifier,
 * while its handy allow access as a tool - this does cause access to be a little awkward
 * (passing selection as weights for eg).
 *
 * \{ */

static wmOperatorStatus edbm_decimate_exec(bContext *C, wmOperator *op)
{
  const float ratio = RNA_float_get(op->ptr, "ratio");
  bool use_vertex_group = RNA_boolean_get(op->ptr, "use_vertex_group");
  const float vertex_group_factor = RNA_float_get(op->ptr, "vertex_group_factor");
  const bool invert_vertex_group = RNA_boolean_get(op->ptr, "invert_vertex_group");
  const bool use_symmetry = RNA_boolean_get(op->ptr, "use_symmetry");
  const float symmetry_eps = 0.00002f;
  const int symmetry_axis = use_symmetry ? RNA_enum_get(op->ptr, "symmetry_axis") : -1;

  /* nop */
  if (ratio == 1.0f) {
    return OPERATOR_FINISHED;
  }

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;
    if (bm->totedgesel == 0) {
      continue;
    }

    float *vweights = MEM_new_array_uninitialized<float>(bm->totvert, __func__);
    {
      const int cd_dvert_offset = CustomData_get_offset(&bm->vdata, CD_MDEFORMVERT);
      const int defbase_act = BKE_object_defgroup_active_index_get(obedit) - 1;

      if (use_vertex_group && (cd_dvert_offset == -1)) {
        BKE_report(op->reports, RPT_WARNING, "No active vertex group");
        use_vertex_group = false;
      }

      BMIter iter;
      BMVert *v;
      int i;
      BM_ITER_MESH_INDEX (v, &iter, bm, BM_VERTS_OF_MESH, i) {
        float weight = 0.0f;
        if (BM_elem_flag_test(v, BM_ELEM_SELECT)) {
          if (use_vertex_group) {
            const MDeformVert *dv = static_cast<const MDeformVert *>(
                BM_ELEM_CD_GET_VOID_P(v, cd_dvert_offset));
            weight = BKE_defvert_find_weight(dv, defbase_act);
            if (invert_vertex_group) {
              weight = 1.0f - weight;
            }
          }
          else {
            weight = 1.0f;
          }
        }

        vweights[i] = weight;
        BM_elem_index_set(v, i); /* set_inline */
      }
      bm->elem_index_dirty &= ~BM_VERT;
    }

    float ratio_adjust;

    if ((bm->totface == bm->totfacesel) || (ratio == 0.0f)) {
      ratio_adjust = ratio;
    }
    else {
      /**
       * Calculate a new ratio based on faces that could be removed during decimation.
       * needed so 0..1 has a meaningful range when operating on the selection.
       *
       * This doesn't have to be totally accurate,
       * but needs to be greater than the number of selected faces
       */

      int totface_basis = 0;
      int totface_adjacent = 0;
      BMIter iter;
      BMFace *f;
      BM_ITER_MESH (f, &iter, bm, BM_FACES_OF_MESH) {
        /* count faces during decimation, ngons are triangulated */
        const int f_len = f->len > 4 ? (f->len - 2) : 1;
        totface_basis += f_len;

        BMLoop *l_iter, *l_first;
        l_iter = l_first = BM_FACE_FIRST_LOOP(f);
        do {
          if (vweights[BM_elem_index_get(l_iter->v)] != 0.0f) {
            totface_adjacent += f_len;
            break;
          }
        } while ((l_iter = l_iter->next) != l_first);
      }

      ratio_adjust = ratio;
      ratio_adjust = 1.0f - ratio_adjust;
      ratio_adjust *= float(totface_adjacent) / float(totface_basis);
      ratio_adjust = 1.0f - ratio_adjust;
    }

    BM_mesh_decimate_collapse(
        em->bm, ratio_adjust, vweights, vertex_group_factor, false, symmetry_axis, symmetry_eps);

    MEM_delete(vweights);

    {
      short selectmode = em->selectmode;
      if ((selectmode & (SCE_SELECT_VERTEX | SCE_SELECT_EDGE)) == 0) {
        /* ensure we flush edges -> faces */
        selectmode |= SCE_SELECT_EDGE;
      }
      EDBM_selectmode_flush_ex(em, selectmode);
      EDBM_uvselect_clear(em);
    }
    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = true;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

static bool edbm_decimate_check(bContext * /*C*/, wmOperator * /*op*/)
{
  return true;
}

static void edbm_decimate_ui(bContext * /*C*/, wmOperator *op)
{
  ui::Layout &layout = *op->layout;

  layout.use_property_split_set(true);

  layout.prop(op->ptr, "ratio", UI_ITEM_NONE, std::nullopt, ICON_NONE);

  layout.prop(op->ptr, "use_vertex_group", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  ui::Layout &col = layout.column(false);
  col.active_set(RNA_boolean_get(op->ptr, "use_vertex_group"));
  col.prop(op->ptr, "vertex_group_factor", UI_ITEM_NONE, std::nullopt, ICON_NONE);
  col.prop(op->ptr, "invert_vertex_group", UI_ITEM_NONE, std::nullopt, ICON_NONE);

  ui::Layout &row = layout.row(true, IFACE_("Symmetry"));
  row.prop(op->ptr, "use_symmetry", UI_ITEM_NONE, "", ICON_NONE);
  ui::Layout &sub = row.row(true);
  sub.active_set(RNA_boolean_get(op->ptr, "use_symmetry"));
  sub.prop(op->ptr, "symmetry_axis", ui::ITEM_R_EXPAND, std::nullopt, ICON_NONE);
}

void MESH_OT_decimate(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Decimate Geometry";
  ot->idname = "MESH_OT_decimate";
  ot->description = "Simplify geometry by collapsing edges";

  /* API callbacks. */
  ot->exec = edbm_decimate_exec;
  ot->check = edbm_decimate_check;
  ot->ui = edbm_decimate_ui;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* NOTE: keep in sync with 'rna_def_modifier_decimate'. */
  RNA_def_float(ot->srna, "ratio", 1.0f, 0.0f, 1.0f, "Ratio", "", 0.0f, 1.0f);

  RNA_def_boolean(ot->srna,
                  "use_vertex_group",
                  false,
                  "Vertex Group",
                  "Use active vertex group as an influence");
  RNA_def_float(ot->srna,
                "vertex_group_factor",
                1.0f,
                0.0f,
                1000.0f,
                "Weight",
                "Vertex group strength",
                0.0f,
                10.0f);
  RNA_def_boolean(
      ot->srna, "invert_vertex_group", false, "Invert", "Invert vertex group influence");

  RNA_def_boolean(ot->srna, "use_symmetry", false, "Symmetry", "Maintain symmetry on an axis");

  RNA_def_enum(ot->srna, "symmetry_axis", rna_enum_axis_xyz_items, 1, "Axis", "Axis of symmetry");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Dissolve Vertices Operator
 * \{ */

static void edbm_dissolve_prop__use_verts(wmOperatorType *ot, bool value, int flag)
{
  PropertyRNA *prop;

  prop = RNA_def_boolean(ot->srna,
                         "use_verts",
                         value,
                         "Dissolve Vertices",
                         "Dissolve remaining vertices which connect to only two edges");

  if (flag) {
    RNA_def_property_flag(prop, PropertyFlag(flag));
  }
}
static void edbm_dissolve_prop__use_face_split(wmOperatorType *ot)
{
  RNA_def_boolean(ot->srna,
                  "use_face_split",
                  false,
                  "Face Split",
                  "Split off face corners to maintain surrounding geometry");
}
static void edbm_dissolve_prop__use_boundary_tear(wmOperatorType *ot)
{
  RNA_def_boolean(ot->srna,
                  "use_boundary_tear",
                  false,
                  "Tear Boundary",
                  "Split off face corners instead of merging faces");
}
static void edbm_dissolve_prop__use_angle_threshold(wmOperatorType *ot, int flag)
{
  PropertyRNA *prop = RNA_def_float_rotation(
      ot->srna,
      "angle_threshold",
      0,
      nullptr,
      0.0f,
      DEG2RADF(180.0f),
      "Angle Threshold",
      "Remaining vertices which separate edge pairs are preserved if their edge angle exceeds "
      "this threshold.",
      0.0f,
      DEG2RADF(180.0f));
  RNA_def_property_float_default(prop, DEG2RADF(180.0f));
  if (flag) {
    RNA_def_property_flag(prop, PropertyFlag(flag));
  }
}
static void edbm_dissolve_prop__use_preserve_quads(wmOperatorType *ot, bool value, int flag)
{
  PropertyRNA *prop = RNA_def_boolean(
      ot->srna,
      "use_preserve_quads",
      value,
      "Preserve Quads",
      "When dissolving the edge between two triangles, don't dissolve vertices");
  if (flag) {
    RNA_def_property_flag(prop, PropertyFlag(flag));
  }
}

static wmOperatorStatus edbm_dissolve_verts_exec(bContext *C, wmOperator *op)
{
  const bool use_face_split = RNA_boolean_get(op->ptr, "use_face_split");
  const bool use_boundary_tear = RNA_boolean_get(op->ptr, "use_boundary_tear");

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totvertsel == 0) {
      continue;
    }

    BM_custom_loop_normals_to_vector_layer(em->bm);

    if (!EDBM_op_callf(em,
                       op,
                       "dissolve_verts verts=%hv use_face_split=%b use_boundary_tear=%b",
                       BM_ELEM_SELECT,
                       use_face_split,
                       use_boundary_tear))
    {
      continue;
    }

    BM_custom_loop_normals_from_vector_layer(em->bm, false);

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_dissolve_verts(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Dissolve Vertices";
  ot->description = "Dissolve vertices, merge edges and faces";
  ot->idname = "MESH_OT_dissolve_verts";

  /* API callbacks. */
  ot->exec = edbm_dissolve_verts_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  edbm_dissolve_prop__use_face_split(ot);
  edbm_dissolve_prop__use_boundary_tear(ot);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Dissolve Edges Operator
 * \{ */

static wmOperatorStatus edbm_dissolve_edges_exec(bContext *C, wmOperator *op)
{
  const bool use_verts = RNA_boolean_get(op->ptr, "use_verts");
  const bool use_face_split = RNA_boolean_get(op->ptr, "use_face_split");
  const float angle_threshold = RNA_float_get(op->ptr, "angle_threshold");
  const bool use_preserve_quads = RNA_boolean_get(op->ptr, "use_preserve_quads");

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  bool changed_multi = false;

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;
    const int totvert_orig = bm->totvert;
    const int totedge_orig = bm->totedge;
    const int totface_orig = bm->totface;

    if (em->bm->totedgesel == 0) {
      continue;
    }

    BM_custom_loop_normals_to_vector_layer(em->bm);

    if (!EDBM_op_callf(em,
                       op,
                       "dissolve_edges edges=%he use_verts=%b use_face_split=%b "
                       "angle_threshold=%f use_preserve_quads=%b",
                       BM_ELEM_SELECT,
                       use_verts,
                       use_face_split,
                       angle_threshold,
                       use_preserve_quads))
    {
      continue;
    }

    if (totvert_orig == bm->totvert && totedge_orig == bm->totedge && totface_orig == bm->totface)
    {
      continue;
    }

    changed_multi = true;

    BM_custom_loop_normals_from_vector_layer(em->bm, false);

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  if (!changed_multi) {
    BKE_report(op->reports, RPT_WARNING, "No edges dissolved");
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_dissolve_edges(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Dissolve Edges";
  ot->description = "Dissolve edges, merging faces";
  ot->idname = "MESH_OT_dissolve_edges";

  /* API callbacks. */
  ot->exec = edbm_dissolve_edges_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  edbm_dissolve_prop__use_verts(ot, true, 0);
  edbm_dissolve_prop__use_angle_threshold(ot, 0);
  edbm_dissolve_prop__use_face_split(ot);
  edbm_dissolve_prop__use_preserve_quads(ot, true, 0);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Dissolve Faces Operator
 * \{ */

static wmOperatorStatus edbm_dissolve_faces_exec(bContext *C, wmOperator *op)
{
  const bool use_verts = RNA_boolean_get(op->ptr, "use_verts");
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    BM_custom_loop_normals_to_vector_layer(em->bm);

    if (!EDBM_op_call_and_selectf(em,
                                  op,
                                  "region.out",
                                  true,
                                  "dissolve_faces faces=%hf use_verts=%b",
                                  BM_ELEM_SELECT,
                                  use_verts))
    {
      continue;
    }

    BM_custom_loop_normals_from_vector_layer(em->bm, false);

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_dissolve_faces(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Dissolve Faces";
  ot->description = "Dissolve faces";
  ot->idname = "MESH_OT_dissolve_faces";

  /* API callbacks. */
  ot->exec = edbm_dissolve_faces_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  edbm_dissolve_prop__use_verts(ot, false, 0);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Dissolve (Context Sensitive) Operator
 * \{ */

static wmOperatorStatus edbm_dissolve_mode_exec(bContext *C, wmOperator *op)
{
  Object *obedit = CTX_data_edit_object(C);
  BMEditMesh *em = BKE_editmesh_from_object(obedit);
  PropertyRNA *prop;

  prop = RNA_struct_find_property(op->ptr, "use_verts");
  if (!RNA_property_is_set(op->ptr, prop)) {
    /* always enable in edge-mode */
    if ((em->selectmode & SCE_SELECT_FACE) == 0) {
      RNA_property_boolean_set(op->ptr, prop, true);
    }
  }

  if (em->selectmode & SCE_SELECT_VERTEX) {
    return edbm_dissolve_verts_exec(C, op);
  }
  if (em->selectmode & SCE_SELECT_EDGE) {
    return edbm_dissolve_edges_exec(C, op);
  }
  return edbm_dissolve_faces_exec(C, op);
}

static bool dissolve_mode_poll_property(const bContext *C, wmOperator *op, const PropertyRNA *prop)
{
  UNUSED_VARS(op);

  const char *prop_id = RNA_property_identifier(prop);

  Object *obedit = CTX_data_edit_object(C);
  const BMEditMesh *em = BKE_editmesh_from_object(obedit);
  bool is_edge_select_mode = false;

  if (em->selectmode & SCE_SELECT_VERTEX) {
    /* Pass. */
  }
  if (em->selectmode & SCE_SELECT_EDGE) {
    is_edge_select_mode = true;
  }

  if (!is_edge_select_mode) {
    /* Angle Threshold is only used in edge select mode. */
    if (STREQ(prop_id, "angle_threshold")) {
      return false;
    }
    /* Preserve Quads is only used in edge select mode. */
    if (STREQ(prop_id, "use_preserve_quads")) {
      return false;
    }
  }
  return true;
}

void MESH_OT_dissolve_mode(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Dissolve Selection";
  ot->description = "Dissolve geometry based on the selection mode";
  ot->idname = "MESH_OT_dissolve_mode";

  /* API callbacks. */
  ot->exec = edbm_dissolve_mode_exec;
  ot->poll = ED_operator_editmesh;
  ot->poll_property = dissolve_mode_poll_property;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  edbm_dissolve_prop__use_verts(ot, false, PROP_SKIP_SAVE);
  edbm_dissolve_prop__use_angle_threshold(ot, PROP_SKIP_SAVE);
  edbm_dissolve_prop__use_preserve_quads(ot, true, PROP_SKIP_SAVE);
  edbm_dissolve_prop__use_face_split(ot);
  edbm_dissolve_prop__use_boundary_tear(ot);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Limited Dissolve Operator
 * \{ */

static wmOperatorStatus edbm_dissolve_limited_exec(bContext *C, wmOperator *op)
{
  const float angle_limit = RNA_float_get(op->ptr, "angle_limit");
  const bool use_dissolve_boundaries = RNA_boolean_get(op->ptr, "use_dissolve_boundaries");
  const int delimit = RNA_enum_get(op->ptr, "delimit");
  char dissolve_flag;

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;

    if ((bm->totvertsel == 0) && (bm->totedgesel == 0) && (bm->totfacesel == 0)) {
      continue;
    }

    BM_custom_loop_normals_to_vector_layer(em->bm);

    if (em->selectmode == SCE_SELECT_FACE) {
      /* flush selection to tags and untag edges/verts with partially selected faces */
      BMIter iter;
      BMIter liter;

      BMElem *ele;
      BMFace *f;
      BMLoop *l;

      BM_ITER_MESH (ele, &iter, bm, BM_VERTS_OF_MESH) {
        BM_elem_flag_set(ele, BM_ELEM_TAG, BM_elem_flag_test(ele, BM_ELEM_SELECT));
      }
      BM_ITER_MESH (ele, &iter, bm, BM_EDGES_OF_MESH) {
        BM_elem_flag_set(ele, BM_ELEM_TAG, BM_elem_flag_test(ele, BM_ELEM_SELECT));
      }

      BM_ITER_MESH (f, &iter, bm, BM_FACES_OF_MESH) {
        if (!BM_elem_flag_test(f, BM_ELEM_SELECT)) {
          BM_ITER_ELEM (l, &liter, f, BM_LOOPS_OF_FACE) {
            BM_elem_flag_disable(l->v, BM_ELEM_TAG);
            BM_elem_flag_disable(l->e, BM_ELEM_TAG);
          }
        }
      }

      dissolve_flag = BM_ELEM_TAG;
    }
    else {
      dissolve_flag = BM_ELEM_SELECT;
    }

    EDBM_op_call_and_selectf(
        em,
        op,
        "region.out",
        true,
        "dissolve_limit edges=%he verts=%hv angle_limit=%f use_dissolve_boundaries=%b delimit=%i",
        dissolve_flag,
        dissolve_flag,
        angle_limit,
        use_dissolve_boundaries,
        delimit);

    BM_custom_loop_normals_from_vector_layer(em->bm, false);

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_dissolve_limited(wmOperatorType *ot)
{
  PropertyRNA *prop;

  /* identifiers */
  ot->name = "Limited Dissolve";
  ot->idname = "MESH_OT_dissolve_limited";
  ot->description =
      "Dissolve selected edges and vertices, limited by the angle of surrounding geometry";

  /* API callbacks. */
  ot->exec = edbm_dissolve_limited_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  prop = RNA_def_float_rotation(ot->srna,
                                "angle_limit",
                                0,
                                nullptr,
                                0.0f,
                                DEG2RADF(180.0f),
                                "Max Angle",
                                "Angle limit",
                                0.0f,
                                DEG2RADF(180.0f));
  RNA_def_property_float_default(prop, DEG2RADF(5.0f));
  RNA_def_boolean(ot->srna,
                  "use_dissolve_boundaries",
                  false,
                  "All Boundaries",
                  "Dissolve all vertices in between face boundaries");
  RNA_def_enum_flag(ot->srna,
                    "delimit",
                    rna_enum_mesh_delimit_mode_items,
                    BMO_DELIM_NORMAL,
                    "Delimit",
                    "Delimit dissolve operation");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Degenerate Dissolve Operator
 * \{ */

static wmOperatorStatus edbm_dissolve_degenerate_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  int totelem_old[3] = {0, 0, 0};
  int totelem_new[3] = {0, 0, 0};
  bool changed_multi = false;

  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  const float thresh = RNA_float_get(op->ptr, "threshold");

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;
    const int totvert_orig = bm->totvert;
    const int totedge_orig = bm->totedge;
    const int totface_orig = bm->totface;

    if (!EDBM_op_callf(em, op, "dissolve_degenerate edges=%he dist=%f", BM_ELEM_SELECT, thresh)) {
      continue;
    }
    if (totvert_orig == bm->totvert && totedge_orig == bm->totedge && totface_orig == bm->totface)
    {
      continue;
    }

    /* tricky to maintain correct selection here, so just flush up from verts */
    EDBM_select_flush_from_verts(em, true);

    changed_multi = true;
    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);

    totelem_old[0] += totvert_orig;
    totelem_old[1] += totedge_orig;
    totelem_old[2] += totface_orig;

    totelem_new[0] += bm->totvert;
    totelem_new[1] += bm->totedge;
    totelem_new[2] += bm->totface;
  }
  if (!changed_multi) {
    BKE_report(op->reports, RPT_INFO, "No degenerate geometry found");
  }
  else {
    edbm_report_delete_info(op->reports, totelem_old, totelem_new);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_dissolve_degenerate(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Degenerate Dissolve";
  ot->idname = "MESH_OT_dissolve_degenerate";
  ot->description = "Dissolve zero area faces and zero length edges";

  /* API callbacks. */
  ot->exec = edbm_dissolve_degenerate_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_float_distance(ot->srna,
                         "threshold",
                         1e-4f,
                         1e-6f,
                         50.0f,
                         "Merge Distance",
                         "Maximum distance between elements to merge",
                         1e-5f,
                         10.0f);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Delete Edge-Loop Operator
 * \{ */

/* internally uses dissolve */
static wmOperatorStatus edbm_delete_edgeloop_exec(bContext *C, wmOperator *op)
{
  const bool use_face_split = RNA_boolean_get(op->ptr, "use_face_split");
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);

  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totedgesel == 0) {
      continue;
    }

    /* deal with selection */
    {
      BMEdge *e;
      BMIter iter;

      BM_mesh_elem_hflag_disable_all(em->bm, BM_FACE, BM_ELEM_TAG, false);

      BM_ITER_MESH (e, &iter, em->bm, BM_EDGES_OF_MESH) {
        if (BM_elem_flag_test(e, BM_ELEM_SELECT) && e->l) {
          BMLoop *l_iter = e->l;
          do {
            BM_elem_flag_enable(l_iter->f, BM_ELEM_TAG);
          } while ((l_iter = l_iter->radial_next) != e->l);
        }
      }
    }

    if (!EDBM_op_callf(
            em,
            op,
            "dissolve_edges edges=%he use_verts=%b use_face_split=%b angle_threshold=%f",
            BM_ELEM_SELECT,
            true,
            use_face_split,
            M_PI))
    {
      continue;
    }

    BM_mesh_elem_hflag_enable_test(em->bm, BM_FACE, BM_ELEM_SELECT, true, false, BM_ELEM_TAG);

    EDBM_selectmode_flush_ex(em, SCE_SELECT_VERTEX);
    EDBM_uvselect_clear(em);

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_delete_edgeloop(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Delete Edge Loop";
  ot->description = "Delete an edge loop by merging the faces on each side";
  ot->idname = "MESH_OT_delete_edgeloop";

  /* API callbacks. */
  ot->exec = edbm_delete_edgeloop_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_boolean(ot->srna,
                  "use_face_split",
                  true,
                  "Face Split",
                  "Split off face corners to maintain surrounding geometry");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Split Geometry Operator
 * \{ */

static wmOperatorStatus edbm_split_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    if ((em->bm->totvertsel == 0) && (em->bm->totedgesel == 0) && (em->bm->totfacesel == 0)) {
      continue;
    }
    BM_custom_loop_normals_to_vector_layer(em->bm);

    BMOperator bmop;
    EDBM_op_init(em, &bmop, op, "split geom=%hvef use_only_faces=%b", BM_ELEM_SELECT, false);
    BMO_op_exec(em->bm, &bmop);
    BM_mesh_elem_hflag_disable_all(em->bm, BM_VERT | BM_EDGE | BM_FACE, BM_ELEM_SELECT, false);
    BMO_slot_buffer_hflag_enable(
        em->bm, bmop.slots_out, "geom.out", BM_ALL_NOLOOP, BM_ELEM_SELECT, true);

    BM_custom_loop_normals_from_vector_layer(em->bm, false);

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }

    /* Geometry has changed, need to recalculate normals and tessellation. */
    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = true;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_split(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Split";
  ot->idname = "MESH_OT_split";
  ot->description = "Split off selected geometry from connected unselected geometry";

  /* API callbacks. */
  ot->exec = edbm_split_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Sort Geometry Elements Operator
 *
 * Unified for vertices/edges/faces.
 *
 * \{ */

enum {
  /** Use view Z (deep) axis. */
  SRT_VIEW_ZAXIS = 1,
  /** Use view X (left to right) axis. */
  SRT_VIEW_XAXIS,
  /** Use distance from element to 3D cursor. */
  SRT_CURSOR_DISTANCE,
  /** Face only: use mat number. */
  SRT_MATERIAL,
  /** Move selected elements in first, without modifying
   * relative order of selected and unselected elements. */
  SRT_SELECTED,
  /** Randomize selected elements. */
  SRT_RANDOMIZE,
  /** Reverse current order of selected elements. */
  SRT_REVERSE,
};

struct BMElemSort {
  /** Sort factor */
  float srt;
  /** Original index of this element (in its #BLI_mempool). */
  int org_idx;
};

static int bmelemsort_comp(const void *v1, const void *v2)
{
  const BMElemSort *x1 = static_cast<const BMElemSort *>(v1);
  const BMElemSort *x2 = static_cast<const BMElemSort *>(v2);

  return (x1->srt > x2->srt) - (x1->srt < x2->srt);
}

/* Reorders vertices/edges/faces using a given methods. Loops are not supported. */
static void sort_bmelem_flag(bContext *C,
                             Scene *scene,
                             Object *ob,
                             RegionView3D *rv3d,
                             const int types,
                             const int flag,
                             const int action,
                             const int reverse,
                             const uint seed)
{
  BMEditMesh *em = BKE_editmesh_from_object(ob);

  BMVert *ve;
  BMEdge *ed;
  BMFace *fa;
  BMIter iter;

  /* In all five elements below, 0 = vertices, 1 = edges, 2 = faces. */
  /* Just to mark protected elements. */
  char *pblock[3] = {nullptr, nullptr, nullptr}, *pb;
  BMElemSort *sblock[3] = {nullptr, nullptr, nullptr}, *sb;
  uint *map[3] = {nullptr, nullptr, nullptr}, *mp;
  int totelem[3] = {0, 0, 0};
  int affected[3] = {0, 0, 0};
  int i, j;

  if (!(types && flag && action)) {
    return;
  }

  if (types & BM_VERT) {
    totelem[0] = em->bm->totvert;
  }
  if (types & BM_EDGE) {
    totelem[1] = em->bm->totedge;
  }
  if (types & BM_FACE) {
    totelem[2] = em->bm->totface;
  }

  if (ELEM(action, SRT_VIEW_ZAXIS, SRT_VIEW_XAXIS)) {
    float mat[4][4];
    float fact = reverse ? -1.0 : 1.0;
    int coidx = (action == SRT_VIEW_ZAXIS) ? 2 : 0;

    /* Apply the view matrix to the object matrix. */
    mul_m4_m4m4(mat, rv3d->viewmat, ob->object_to_world().ptr());

    if (totelem[0]) {
      pb = pblock[0] = MEM_new_array_zeroed<char>(totelem[0], __func__);
      sb = sblock[0] = MEM_new_array_zeroed<BMElemSort>(totelem[0], __func__);

      BM_ITER_MESH_INDEX (ve, &iter, em->bm, BM_VERTS_OF_MESH, i) {
        if (BM_elem_flag_test(ve, flag)) {
          float co[3];
          mul_v3_m4v3(co, mat, ve->co);

          pb[i] = false;
          sb[affected[0]].org_idx = i;
          sb[affected[0]++].srt = co[coidx] * fact;
        }
        else {
          pb[i] = true;
        }
      }
    }

    if (totelem[1]) {
      pb = pblock[1] = MEM_new_array_zeroed<char>(totelem[1], __func__);
      sb = sblock[1] = MEM_new_array_zeroed<BMElemSort>(totelem[1], __func__);

      BM_ITER_MESH_INDEX (ed, &iter, em->bm, BM_EDGES_OF_MESH, i) {
        if (BM_elem_flag_test(ed, flag)) {
          float co[3];
          mid_v3_v3v3(co, ed->v1->co, ed->v2->co);
          mul_m4_v3(mat, co);

          pb[i] = false;
          sb[affected[1]].org_idx = i;
          sb[affected[1]++].srt = co[coidx] * fact;
        }
        else {
          pb[i] = true;
        }
      }
    }

    if (totelem[2]) {
      pb = pblock[2] = MEM_new_array_zeroed<char>(totelem[2], __func__);
      sb = sblock[2] = MEM_new_array_zeroed<BMElemSort>(totelem[2], __func__);

      BM_ITER_MESH_INDEX (fa, &iter, em->bm, BM_FACES_OF_MESH, i) {
        if (BM_elem_flag_test(fa, flag)) {
          float co[3];
          BM_face_calc_center_median(fa, co);
          mul_m4_v3(mat, co);

          pb[i] = false;
          sb[affected[2]].org_idx = i;
          sb[affected[2]++].srt = co[coidx] * fact;
        }
        else {
          pb[i] = true;
        }
      }
    }
  }

  else if (action == SRT_CURSOR_DISTANCE) {
    float cur[3];
    float mat[4][4];
    float fact = reverse ? -1.0 : 1.0;

    copy_v3_v3(cur, scene->cursor.location);

    invert_m4_m4(mat, ob->object_to_world().ptr());
    mul_m4_v3(mat, cur);

    if (totelem[0]) {
      pb = pblock[0] = MEM_new_array_zeroed<char>(totelem[0], __func__);
      sb = sblock[0] = MEM_new_array_zeroed<BMElemSort>(totelem[0], __func__);

      BM_ITER_MESH_INDEX (ve, &iter, em->bm, BM_VERTS_OF_MESH, i) {
        if (BM_elem_flag_test(ve, flag)) {
          pb[i] = false;
          sb[affected[0]].org_idx = i;
          sb[affected[0]++].srt = len_squared_v3v3(cur, ve->co) * fact;
        }
        else {
          pb[i] = true;
        }
      }
    }

    if (totelem[1]) {
      pb = pblock[1] = MEM_new_array_zeroed<char>(totelem[1], __func__);
      sb = sblock[1] = MEM_new_array_zeroed<BMElemSort>(totelem[1], __func__);

      BM_ITER_MESH_INDEX (ed, &iter, em->bm, BM_EDGES_OF_MESH, i) {
        if (BM_elem_flag_test(ed, flag)) {
          float co[3];
          mid_v3_v3v3(co, ed->v1->co, ed->v2->co);

          pb[i] = false;
          sb[affected[1]].org_idx = i;
          sb[affected[1]++].srt = len_squared_v3v3(cur, co) * fact;
        }
        else {
          pb[i] = true;
        }
      }
    }

    if (totelem[2]) {
      pb = pblock[2] = MEM_new_array_zeroed<char>(totelem[2], __func__);
      sb = sblock[2] = MEM_new_array_zeroed<BMElemSort>(totelem[2], __func__);

      BM_ITER_MESH_INDEX (fa, &iter, em->bm, BM_FACES_OF_MESH, i) {
        if (BM_elem_flag_test(fa, flag)) {
          float co[3];
          BM_face_calc_center_median(fa, co);

          pb[i] = false;
          sb[affected[2]].org_idx = i;
          sb[affected[2]++].srt = len_squared_v3v3(cur, co) * fact;
        }
        else {
          pb[i] = true;
        }
      }
    }
  }

  /* Faces only! */
  else if (action == SRT_MATERIAL && totelem[2]) {
    pb = pblock[2] = MEM_new_array_zeroed<char>(totelem[2], __func__);
    sb = sblock[2] = MEM_new_array_zeroed<BMElemSort>(totelem[2], __func__);

    BM_ITER_MESH_INDEX (fa, &iter, em->bm, BM_FACES_OF_MESH, i) {
      if (BM_elem_flag_test(fa, flag)) {
        /* Reverse materials' order, not order of faces inside each mat! */
        /* NOTE: cannot use totcol, as mat_nr may sometimes be greater... */
        float srt = reverse ? float(MAXMAT - fa->mat_nr) : float(fa->mat_nr);
        pb[i] = false;
        sb[affected[2]].org_idx = i;
        /* Multiplying with totface and adding i ensures us
         * we keep current order for all faces of same mat. */
        sb[affected[2]++].srt = srt * float(totelem[2]) + float(i);
        // printf("e: %d; srt: %f; final: %f\n", i, srt, srt * float(totface) + float(i));
      }
      else {
        pb[i] = true;
      }
    }
  }

  else if (action == SRT_SELECTED) {
    uint *tbuf[3] = {nullptr, nullptr, nullptr}, *tb;

    if (totelem[0]) {
      tb = tbuf[0] = MEM_new_array_zeroed<uint>(totelem[0], __func__);
      mp = map[0] = MEM_new_array_zeroed<uint>(totelem[0], __func__);

      BM_ITER_MESH_INDEX (ve, &iter, em->bm, BM_VERTS_OF_MESH, i) {
        if (BM_elem_flag_test(ve, flag)) {
          mp[affected[0]++] = i;
        }
        else {
          *tb = i;
          tb++;
        }
      }
    }

    if (totelem[1]) {
      tb = tbuf[1] = MEM_new_array_zeroed<uint>(totelem[1], __func__);
      mp = map[1] = MEM_new_array_zeroed<uint>(totelem[1], __func__);

      BM_ITER_MESH_INDEX (ed, &iter, em->bm, BM_EDGES_OF_MESH, i) {
        if (BM_elem_flag_test(ed, flag)) {
          mp[affected[1]++] = i;
        }
        else {
          *tb = i;
          tb++;
        }
      }
    }

    if (totelem[2]) {
      tb = tbuf[2] = MEM_new_array_zeroed<uint>(totelem[2], __func__);
      mp = map[2] = MEM_new_array_zeroed<uint>(totelem[2], __func__);

      BM_ITER_MESH_INDEX (fa, &iter, em->bm, BM_FACES_OF_MESH, i) {
        if (BM_elem_flag_test(fa, flag)) {
          mp[affected[2]++] = i;
        }
        else {
          *tb = i;
          tb++;
        }
      }
    }

    for (j = 3; j--;) {
      int tot = totelem[j];
      int aff = affected[j];
      tb = tbuf[j];
      mp = map[j];
      if (!(tb && mp)) {
        continue;
      }
      if (ELEM(aff, 0, tot)) {
        MEM_delete(tb);
        MEM_delete(mp);
        map[j] = nullptr;
        continue;
      }
      if (reverse) {
        memcpy(tb + (tot - aff), mp, aff * sizeof(int));
      }
      else {
        memcpy(mp + aff, tb, (tot - aff) * sizeof(int));
        tb = mp;
        mp = map[j] = tbuf[j];
        tbuf[j] = tb;
      }

      /* Reverse mapping, we want an org2new one! */
      for (i = tot, tb = tbuf[j] + tot - 1; i--; tb--) {
        mp[*tb] = i;
      }
      MEM_delete(tbuf[j]);
    }
  }

  else if (action == SRT_RANDOMIZE) {
    if (totelem[0]) {
      /* Re-init random generator for each element type, to get consistent random when
       * enabling/disabling an element type. */
      RNG *rng = BLI_rng_new_srandom(seed);
      pb = pblock[0] = MEM_new_array_zeroed<char>(totelem[0], __func__);
      sb = sblock[0] = MEM_new_array_zeroed<BMElemSort>(totelem[0], __func__);

      BM_ITER_MESH_INDEX (ve, &iter, em->bm, BM_VERTS_OF_MESH, i) {
        if (BM_elem_flag_test(ve, flag)) {
          pb[i] = false;
          sb[affected[0]].org_idx = i;
          sb[affected[0]++].srt = BLI_rng_get_float(rng);
        }
        else {
          pb[i] = true;
        }
      }

      BLI_rng_free(rng);
    }

    if (totelem[1]) {
      RNG *rng = BLI_rng_new_srandom(seed);
      pb = pblock[1] = MEM_new_array_zeroed<char>(totelem[1], __func__);
      sb = sblock[1] = MEM_new_array_zeroed<BMElemSort>(totelem[1], __func__);

      BM_ITER_MESH_INDEX (ed, &iter, em->bm, BM_EDGES_OF_MESH, i) {
        if (BM_elem_flag_test(ed, flag)) {
          pb[i] = false;
          sb[affected[1]].org_idx = i;
          sb[affected[1]++].srt = BLI_rng_get_float(rng);
        }
        else {
          pb[i] = true;
        }
      }

      BLI_rng_free(rng);
    }

    if (totelem[2]) {
      RNG *rng = BLI_rng_new_srandom(seed);
      pb = pblock[2] = MEM_new_array_zeroed<char>(totelem[2], __func__);
      sb = sblock[2] = MEM_new_array_zeroed<BMElemSort>(totelem[2], __func__);

      BM_ITER_MESH_INDEX (fa, &iter, em->bm, BM_FACES_OF_MESH, i) {
        if (BM_elem_flag_test(fa, flag)) {
          pb[i] = false;
          sb[affected[2]].org_idx = i;
          sb[affected[2]++].srt = BLI_rng_get_float(rng);
        }
        else {
          pb[i] = true;
        }
      }

      BLI_rng_free(rng);
    }
  }

  else if (action == SRT_REVERSE) {
    if (totelem[0]) {
      pb = pblock[0] = MEM_new_array_zeroed<char>(totelem[0], __func__);
      sb = sblock[0] = MEM_new_array_zeroed<BMElemSort>(totelem[0], __func__);

      BM_ITER_MESH_INDEX (ve, &iter, em->bm, BM_VERTS_OF_MESH, i) {
        if (BM_elem_flag_test(ve, flag)) {
          pb[i] = false;
          sb[affected[0]].org_idx = i;
          sb[affected[0]++].srt = float(-i);
        }
        else {
          pb[i] = true;
        }
      }
    }

    if (totelem[1]) {
      pb = pblock[1] = MEM_new_array_zeroed<char>(totelem[1], __func__);
      sb = sblock[1] = MEM_new_array_zeroed<BMElemSort>(totelem[1], __func__);

      BM_ITER_MESH_INDEX (ed, &iter, em->bm, BM_EDGES_OF_MESH, i) {
        if (BM_elem_flag_test(ed, flag)) {
          pb[i] = false;
          sb[affected[1]].org_idx = i;
          sb[affected[1]++].srt = float(-i);
        }
        else {
          pb[i] = true;
        }
      }
    }

    if (totelem[2]) {
      pb = pblock[2] = MEM_new_array_zeroed<char>(totelem[2], __func__);
      sb = sblock[2] = MEM_new_array_zeroed<BMElemSort>(totelem[2], __func__);

      BM_ITER_MESH_INDEX (fa, &iter, em->bm, BM_FACES_OF_MESH, i) {
        if (BM_elem_flag_test(fa, flag)) {
          pb[i] = false;
          sb[affected[2]].org_idx = i;
          sb[affected[2]++].srt = float(-i);
        }
        else {
          pb[i] = true;
        }
      }
    }
  }

  // printf("%d vertices: %d to be affected...\n", totelem[0], affected[0]);
  // printf("%d edges: %d to be affected...\n", totelem[1], affected[1]);
  // printf("%d faces: %d to be affected...\n", totelem[2], affected[2]);
  if (affected[0] == 0 && affected[1] == 0 && affected[2] == 0) {
    for (j = 3; j--;) {
      if (pblock[j]) {
        MEM_delete(pblock[j]);
      }
      if (sblock[j]) {
        MEM_delete(sblock[j]);
      }
      if (map[j]) {
        MEM_delete(map[j]);
      }
    }
    return;
  }

  /* Sort affected elements, and populate mapping arrays, if needed. */
  for (j = 3; j--;) {
    pb = pblock[j];
    sb = sblock[j];
    if (pb && sb && !map[j]) {
      const char *p_blk;
      BMElemSort *s_blk;
      int tot = totelem[j];
      int aff = affected[j];

      qsort(sb, aff, sizeof(BMElemSort), bmelemsort_comp);

      mp = map[j] = MEM_new_array_uninitialized<uint>(tot, __func__);
      p_blk = pb + tot - 1;
      s_blk = sb + aff - 1;
      for (i = tot; i--; p_blk--) {
        if (*p_blk) { /* Protected! */
          mp[i] = i;
        }
        else {
          mp[s_blk->org_idx] = i;
          s_blk--;
        }
      }
    }
    if (pb) {
      MEM_delete(pb);
    }
    if (sb) {
      MEM_delete(sb);
    }
  }

  BM_mesh_remap(em->bm, map[0], map[1], map[2]);

  EDBMUpdate_Params params{};
  params.calc_looptris = (totelem[2] != 0);
  params.calc_normals = false;
  params.is_destructive = true;
  EDBM_update(id_cast<Mesh *>(ob->data), &params);

  DEG_id_tag_update(ob->data, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_GEOM | ND_DATA, ob->data);

  for (j = 3; j--;) {
    if (map[j]) {
      MEM_delete(map[j]);
    }
  }
}

static wmOperatorStatus edbm_sort_elements_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  Object *ob_active = CTX_data_edit_object(C);

  /* may be nullptr */
  RegionView3D *rv3d = ED_view3d_context_rv3d(C);

  const int action = RNA_enum_get(op->ptr, "type");
  PropertyRNA *prop_elem_types = RNA_struct_find_property(op->ptr, "elements");
  const bool use_reverse = RNA_boolean_get(op->ptr, "reverse");
  uint seed = RNA_int_get(op->ptr, "seed");
  int elem_types = 0;

  if (ELEM(action, SRT_VIEW_ZAXIS, SRT_VIEW_XAXIS)) {
    if (rv3d == nullptr) {
      BKE_report(op->reports, RPT_ERROR, "View not found, cannot sort by view axis");
      return OPERATOR_CANCELLED;
    }
  }

  /* If no elem_types set, use current selection mode to set it! */
  if (RNA_property_is_set(op->ptr, prop_elem_types)) {
    elem_types = RNA_property_enum_get(op->ptr, prop_elem_types);
  }
  else {
    BMEditMesh *em = BKE_editmesh_from_object(ob_active);
    if (em->selectmode & SCE_SELECT_VERTEX) {
      elem_types |= BM_VERT;
    }
    if (em->selectmode & SCE_SELECT_EDGE) {
      elem_types |= BM_EDGE;
    }
    if (em->selectmode & SCE_SELECT_FACE) {
      elem_types |= BM_FACE;
    }
    RNA_enum_set(op->ptr, "elements", elem_types);
  }

  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (uint ob_index = 0; ob_index < objects.size(); ob_index++) {
    Object *ob = objects[ob_index];
    BMEditMesh *em = BKE_editmesh_from_object(ob);
    BMesh *bm = em->bm;

    if (!((elem_types & BM_VERT && bm->totvertsel > 0) ||
          (elem_types & BM_EDGE && bm->totedgesel > 0) ||
          (elem_types & BM_FACE && bm->totfacesel > 0)))
    {
      continue;
    }

    int seed_iter = seed;

    /* This gives a consistent result regardless of object order */
    if (ob_index) {
      seed_iter += BLI_ghashutil_strhash_p(ob->id.name);
    }

    sort_bmelem_flag(
        C, scene, ob, rv3d, elem_types, BM_ELEM_SELECT, action, use_reverse, seed_iter);
  }
  return OPERATOR_FINISHED;
}

static bool edbm_sort_elements_poll_property(const bContext * /*C*/,
                                             wmOperator *op,
                                             const PropertyRNA *prop)
{
  const char *prop_id = RNA_property_identifier(prop);
  const int action = RNA_enum_get(op->ptr, "type");

  /* Only show seed for randomize action! */
  if (STREQ(prop_id, "seed")) {
    if (action == SRT_RANDOMIZE) {
      return true;
    }
    return false;
  }

  /* Hide seed for reverse and randomize actions! */
  if (STREQ(prop_id, "reverse")) {
    if (ELEM(action, SRT_RANDOMIZE, SRT_REVERSE)) {
      return false;
    }
    return true;
  }

  return true;
}

void MESH_OT_sort_elements(wmOperatorType *ot)
{
  static const EnumPropertyItem type_items[] = {
      {SRT_VIEW_ZAXIS,
       "VIEW_ZAXIS",
       0,
       "View Z Axis",
       "Sort selected elements from farthest to nearest one in current view"},
      {SRT_VIEW_XAXIS,
       "VIEW_XAXIS",
       0,
       "View X Axis",
       "Sort selected elements from left to right one in current view"},
      {SRT_CURSOR_DISTANCE,
       "CURSOR_DISTANCE",
       0,
       "Cursor Distance",
       "Sort selected elements from nearest to farthest from 3D cursor"},
      {SRT_MATERIAL,
       "MATERIAL",
       0,
       "Material",
       "Sort selected faces from smallest to greatest material index"},
      {SRT_SELECTED,
       "SELECTED",
       0,
       "Selected",
       "Move all selected elements in first places, preserving their relative order.\n"
       "Warning: This will affect unselected elements' indices as well"},
      {SRT_RANDOMIZE, "RANDOMIZE", 0, "Randomize", "Randomize order of selected elements"},
      {SRT_REVERSE, "REVERSE", 0, "Reverse", "Reverse current order of selected elements"},
      {0, nullptr, 0, nullptr, nullptr},
  };

  static const EnumPropertyItem elem_items[] = {
      {BM_VERT, "VERT", 0, "Vertices", ""},
      {BM_EDGE, "EDGE", 0, "Edges", ""},
      {BM_FACE, "FACE", 0, "Faces", ""},
      {0, nullptr, 0, nullptr, nullptr},
  };

  /* identifiers */
  ot->name = "Sort Mesh Elements";
  ot->description =
      "The order of selected vertices/edges/faces is modified, based on a given method";
  ot->idname = "MESH_OT_sort_elements";

  /* API callbacks. */
  ot->invoke = WM_menu_invoke;
  ot->exec = edbm_sort_elements_exec;
  ot->poll = ED_operator_editmesh;
  ot->poll_property = edbm_sort_elements_poll_property;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* properties */
  ot->prop = RNA_def_enum(ot->srna,
                          "type",
                          type_items,
                          SRT_VIEW_ZAXIS,
                          "Type",
                          "Type of reordering operation to apply");
  RNA_def_enum_flag(ot->srna,
                    "elements",
                    elem_items,
                    BM_VERT,
                    "Elements",
                    "Which elements to affect (vertices, edges and/or faces)");
  RNA_def_boolean(ot->srna, "reverse", false, "Reverse", "Reverse the sorting effect");
  RNA_def_int(ot->srna, "seed", 0, 0, INT_MAX, "Seed", "Seed for random-based operations", 0, 255);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Bridge Operator
 * \{ */

enum {
  MESH_BRIDGELOOP_SINGLE = 0,
  MESH_BRIDGELOOP_CLOSED = 1,
  MESH_BRIDGELOOP_PAIRS = 2,
};

static int edbm_bridge_tag_boundary_edges(BMesh *bm)
{
  /* tags boundary edges from a face selection */
  BMIter iter;
  BMFace *f;
  BMEdge *e;
  int totface_del = 0;

  BM_mesh_elem_hflag_disable_all(bm, BM_EDGE | BM_FACE, BM_ELEM_TAG, false);

  BM_ITER_MESH (e, &iter, bm, BM_EDGES_OF_MESH) {
    if (BM_elem_flag_test(e, BM_ELEM_SELECT)) {
      if (BM_edge_is_wire(e) || BM_edge_is_boundary(e)) {
        BM_elem_flag_enable(e, BM_ELEM_TAG);
      }
      else {
        BMIter fiter;
        bool is_all_sel = true;
        /* check if its only used by selected faces */
        BM_ITER_ELEM (f, &fiter, e, BM_FACES_OF_EDGE) {
          if (BM_elem_flag_test(f, BM_ELEM_SELECT)) {
            /* Tag face for removal. */
            if (!BM_elem_flag_test(f, BM_ELEM_TAG)) {
              BM_elem_flag_enable(f, BM_ELEM_TAG);
              totface_del++;
            }
          }
          else {
            is_all_sel = false;
          }
        }

        if (is_all_sel == false) {
          BM_elem_flag_enable(e, BM_ELEM_TAG);
        }
      }
    }
  }

  return totface_del;
}

static int edbm_bridge_edge_loops_for_single_editmesh(wmOperator *op,
                                                      BMEditMesh *em,
                                                      Mesh *mesh,
                                                      const bool use_pairs,
                                                      const bool use_cyclic,
                                                      const bool use_merge,
                                                      const float merge_factor,
                                                      const int twist_offset)
{
  BMOperator bmop;
  char edge_hflag;
  int totface_del = 0;
  BMFace **totface_del_arr = nullptr;
  const bool use_faces = (em->bm->totfacesel != 0);
  bool changed = false;

  if (use_faces) {
    /* NOTE: When all faces are selected, all faces will be deleted with no edge-loops remaining.
     * In this case bridge will fail with a waning and delete all faces.
     * Ideally it's possible to detect cases when deleting faces leaves remaining edge-loops.
     * While this can be done in trivial cases - by checking the number of selected faces matches
     * the number of faces, that won't work for more involved cases involving hidden faces
     * and wire edges. One option could be to copy & restore the edit-mesh however
     * this is quite an expensive operation - to properly handle clearly invalid input.
     * Accept this limitation, the user must undo to restore the previous state, see: #123405. */

    BMIter iter;
    BMFace *f;
    int i;

    totface_del = edbm_bridge_tag_boundary_edges(em->bm);
    totface_del_arr = MEM_new_array_uninitialized<BMFace *>(totface_del, __func__);

    i = 0;
    BM_ITER_MESH (f, &iter, em->bm, BM_FACES_OF_MESH) {
      if (BM_elem_flag_test(f, BM_ELEM_TAG)) {
        totface_del_arr[i++] = f;
      }
    }
    edge_hflag = BM_ELEM_TAG;
  }
  else {
    edge_hflag = BM_ELEM_SELECT;
  }

  EDBM_op_init(em,
               &bmop,
               op,
               "bridge_loops edges=%he use_pairs=%b use_cyclic=%b use_merge=%b merge_factor=%f "
               "twist_offset=%i",
               edge_hflag,
               use_pairs,
               use_cyclic,
               use_merge,
               merge_factor,
               twist_offset);

  if (use_faces && totface_del) {
    int i;
    BM_mesh_elem_hflag_disable_all(em->bm, BM_FACE, BM_ELEM_TAG, false);
    for (i = 0; i < totface_del; i++) {
      BM_elem_flag_enable(totface_del_arr[i], BM_ELEM_TAG);
    }
    BMO_op_callf(em->bm,
                 BMO_FLAG_DEFAULTS,
                 "delete geom=%hf context=%i",
                 BM_ELEM_TAG,
                 DEL_FACES_KEEP_BOUNDARY);
    changed = true;
  }

  BMO_op_exec(em->bm, &bmop);

  if (!BMO_error_occurred_at_level(em->bm, BMO_ERROR_CANCEL)) {
    /* when merge is used the edges are joined and remain selected */
    if (use_merge == false) {
      EDBM_flag_disable_all(em, BM_ELEM_SELECT);
      BMO_slot_buffer_hflag_enable(
          em->bm, bmop.slots_out, "faces.out", BM_FACE, BM_ELEM_SELECT, true);

      changed = true;
    }

    if (use_merge == false) {
      EdgeRingOpSubdProps op_props;
      mesh_operator_edgering_props_get(op, &op_props);

      if (op_props.cuts) {
        BMOperator bmop_subd;
        /* we only need face normals updated */
        EDBM_mesh_normals_update(em);

        BMO_op_initf(em->bm,
                     &bmop_subd,
                     0,
                     "subdivide_edgering edges=%S interp_mode=%i cuts=%i smooth=%f "
                     "profile_shape=%i profile_shape_factor=%f",
                     &bmop,
                     "edges.out",
                     op_props.interp_mode,
                     op_props.cuts,
                     op_props.smooth,
                     op_props.profile_shape,
                     op_props.profile_shape_factor);
        BMO_op_exec(em->bm, &bmop_subd);
        BMO_slot_buffer_hflag_enable(
            em->bm, bmop_subd.slots_out, "faces.out", BM_FACE, BM_ELEM_SELECT, true);
        BMO_op_finish(em->bm, &bmop_subd);

        changed = true;
      }
    }
  }

  if (totface_del_arr) {
    MEM_delete(totface_del_arr);
  }

  if (EDBM_op_finish(em, &bmop, op, true)) {
    changed = true;
  }

  if (changed) {
    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(mesh, &params);
  }

  /* Always return finished so the user can select different options. */
  return OPERATOR_FINISHED;
}

static wmOperatorStatus edbm_bridge_edge_loops_exec(bContext *C, wmOperator *op)
{
  const int type = RNA_enum_get(op->ptr, "type");
  const bool use_pairs = (type == MESH_BRIDGELOOP_PAIRS);
  const bool use_cyclic = (type == MESH_BRIDGELOOP_CLOSED);
  const bool use_merge = RNA_boolean_get(op->ptr, "use_merge");
  const float merge_factor = RNA_float_get(op->ptr, "merge_factor");
  const int twist_offset = RNA_int_get(op->ptr, "twist_offset");
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);

  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totvertsel == 0) {
      continue;
    }

    edbm_bridge_edge_loops_for_single_editmesh(op,
                                               em,
                                               id_cast<Mesh *>(obedit->data),
                                               use_pairs,
                                               use_cyclic,
                                               use_merge,
                                               merge_factor,
                                               twist_offset);
  }
  return OPERATOR_FINISHED;
}

void MESH_OT_bridge_edge_loops(wmOperatorType *ot)
{
  static const EnumPropertyItem type_items[] = {
      {MESH_BRIDGELOOP_SINGLE, "SINGLE", 0, "Open Loop", ""},
      {MESH_BRIDGELOOP_CLOSED, "CLOSED", 0, "Closed Loop", ""},
      {MESH_BRIDGELOOP_PAIRS, "PAIRS", 0, "Loop Pairs", ""},
      {0, nullptr, 0, nullptr, nullptr},
  };

  /* identifiers */
  ot->name = "Bridge Edge Loops";
  ot->description = "Create a bridge of faces between two or more selected edge loops";
  ot->idname = "MESH_OT_bridge_edge_loops";

  /* API callbacks. */
  ot->exec = edbm_bridge_edge_loops_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  ot->prop = RNA_def_enum(ot->srna,
                          "type",
                          type_items,
                          MESH_BRIDGELOOP_SINGLE,
                          "Connect Loops",
                          "Method of bridging multiple loops");

  RNA_def_boolean(ot->srna, "use_merge", false, "Merge", "Merge rather than creating faces");
  RNA_def_float(ot->srna, "merge_factor", 0.5f, 0.0f, 1.0f, "Merge Factor", "", 0.0f, 1.0f);
  RNA_def_int(ot->srna,
              "twist_offset",
              0,
              -1000,
              1000,
              "Twist",
              "Twist offset for closed loops",
              -1000,
              1000);

  mesh_operator_edgering_props(ot, 0, 0);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Wire-Frame Operator
 * \{ */

static wmOperatorStatus edbm_wireframe_exec(bContext *C, wmOperator *op)
{
  const bool use_boundary = RNA_boolean_get(op->ptr, "use_boundary");
  const bool use_even_offset = RNA_boolean_get(op->ptr, "use_even_offset");
  const bool use_replace = RNA_boolean_get(op->ptr, "use_replace");
  const bool use_relative_offset = RNA_boolean_get(op->ptr, "use_relative_offset");
  const bool use_crease = RNA_boolean_get(op->ptr, "use_crease");
  const float crease_weight = RNA_float_get(op->ptr, "crease_weight");
  const float thickness = RNA_float_get(op->ptr, "thickness");
  const float offset = RNA_float_get(op->ptr, "offset");

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totfacesel == 0) {
      continue;
    }

    BMOperator bmop;

    EDBM_op_init(em,
                 &bmop,
                 op,
                 "wireframe faces=%hf use_replace=%b use_boundary=%b use_even_offset=%b "
                 "use_relative_offset=%b "
                 "use_crease=%b crease_weight=%f thickness=%f offset=%f",
                 BM_ELEM_SELECT,
                 use_replace,
                 use_boundary,
                 use_even_offset,
                 use_relative_offset,
                 use_crease,
                 crease_weight,
                 thickness,
                 offset);

    BMO_op_exec(em->bm, &bmop);

    BM_mesh_elem_hflag_disable_all(em->bm, BM_VERT | BM_EDGE | BM_FACE, BM_ELEM_SELECT, false);
    BMO_slot_buffer_hflag_enable(
        em->bm, bmop.slots_out, "faces.out", BM_FACE, BM_ELEM_SELECT, true);

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_wireframe(wmOperatorType *ot)
{
  PropertyRNA *prop;

  /* identifiers */
  ot->name = "Wireframe";
  ot->idname = "MESH_OT_wireframe";
  ot->description = "Create a solid wireframe from faces";

  /* API callbacks. */
  ot->exec = edbm_wireframe_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* properties */
  RNA_def_boolean(ot->srna, "use_boundary", true, "Boundary", "Inset face boundaries");
  RNA_def_boolean(ot->srna,
                  "use_even_offset",
                  true,
                  "Offset Even",
                  "Scale the offset to give more even thickness");
  RNA_def_boolean(ot->srna,
                  "use_relative_offset",
                  false,
                  "Offset Relative",
                  "Scale the offset by surrounding geometry");
  RNA_def_boolean(ot->srna, "use_replace", true, "Replace", "Remove original faces");
  prop = RNA_def_float_distance(
      ot->srna, "thickness", 0.01f, 0.0f, 1e4f, "Thickness", "", 0.0f, 10.0f);
  /* use 1 rather than 10 for max else dragging the button moves too far */
  RNA_def_property_ui_range(prop, 0.0, 1.0, 0.01, 4);
  RNA_def_float_distance(ot->srna, "offset", 0.01f, 0.0f, 1e4f, "Offset", "", 0.0f, 10.0f);
  RNA_def_boolean(ot->srna,
                  "use_crease",
                  false,
                  "Crease",
                  "Crease hub edges for an improved subdivision surface");
  prop = RNA_def_float(
      ot->srna, "crease_weight", 0.01f, 0.0f, 1e3f, "Crease Weight", "", 0.0f, 1.0f);
  RNA_def_property_ui_range(prop, 0.0, 1.0, 0.1, 2);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Offset Edge-Loop Operator
 * \{ */

static wmOperatorStatus edbm_offset_edgeloop_exec(bContext *C, wmOperator *op)
{
  const bool use_cap_endpoint = RNA_boolean_get(op->ptr, "use_cap_endpoint");
  bool changed_multi = false;
  const Main *bmain = CTX_data_main(C);
  Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  Vector<Base *> bases = BKE_view_layer_array_from_bases_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Base *base : bases) {
    Object *obedit = base->object;
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totedgesel == 0) {
      continue;
    }

    BMOperator bmop;
    EDBM_op_init(em,
                 &bmop,
                 op,
                 "offset_edgeloops edges=%he use_cap_endpoint=%b",
                 BM_ELEM_SELECT,
                 use_cap_endpoint);

    BMO_op_exec(em->bm, &bmop);

    BM_mesh_elem_hflag_disable_all(em->bm, BM_VERT | BM_EDGE | BM_FACE, BM_ELEM_SELECT, false);

    BMO_slot_buffer_hflag_enable(
        em->bm, bmop.slots_out, "edges.out", BM_EDGE, BM_ELEM_SELECT, true);

    if (EDBM_op_finish(em, &bmop, op, true)) {
      EDBMUpdate_Params params{};
      params.calc_looptris = true;
      params.calc_normals = false;
      params.is_destructive = true;
      EDBM_update(id_cast<Mesh *>(obedit->data), &params);
      changed_multi = true;
    }
  }

  if (changed_multi) {
    /** If in face-only select mode, switch to edge select mode so that
     * an edge-only selection is not inconsistent state.
     *
     * We need to run this for all objects, even when nothing is selected.
     * This way we keep them in sync. */
    if (scene->toolsettings->selectmode == SCE_SELECT_FACE) {
      EDBM_selectmode_disable_multi_ex(scene, bases, SCE_SELECT_FACE, SCE_SELECT_EDGE);
    }
  }

  return changed_multi ? OPERATOR_FINISHED : OPERATOR_CANCELLED;
}

void MESH_OT_offset_edge_loops(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Offset Edge Loop";
  ot->idname = "MESH_OT_offset_edge_loops";
  ot->description = "Create offset edge loop from the current selection";

  /* API callbacks. */
  ot->exec = edbm_offset_edgeloop_exec;
  ot->poll = ED_operator_editmesh;

  /* Keep internal, since this is only meant to be accessed via
   * `MESH_OT_offset_edge_loops_slide`. */

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_INTERNAL;

  RNA_def_boolean(
      ot->srna, "use_cap_endpoint", false, "Cap Endpoint", "Extend loop around end-points");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Convex Hull Operator
 * \{ */

#ifdef WITH_BULLET
static wmOperatorStatus edbm_convex_hull_exec(bContext *C, wmOperator *op)
{
  const bool use_existing_faces = RNA_boolean_get(op->ptr, "use_existing_faces");
  const bool delete_unused = RNA_boolean_get(op->ptr, "delete_unused");
  const bool make_holes = RNA_boolean_get(op->ptr, "make_holes");
  const bool join_triangles = RNA_boolean_get(op->ptr, "join_triangles");

  float angle_face_threshold = RNA_float_get(op->ptr, "face_threshold");
  float angle_shape_threshold = RNA_float_get(op->ptr, "shape_threshold");

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totvertsel == 0) {
      continue;
    }

    BMOperator bmop;

    EDBM_op_init(em,
                 &bmop,
                 op,
                 "convex_hull input=%hvef "
                 "use_existing_faces=%b",
                 BM_ELEM_SELECT,
                 use_existing_faces);
    BMO_op_exec(em->bm, &bmop);

    /* Hull fails if input is coplanar */
    if (BMO_error_occurred_at_level(em->bm, BMO_ERROR_CANCEL)) {
      EDBM_op_finish(em, &bmop, op, true);
      continue;
    }

    BMO_slot_buffer_hflag_enable(
        em->bm, bmop.slots_out, "geom.out", BM_FACE, BM_ELEM_SELECT, true);

    /* Delete unused vertices, edges, and faces */
    if (delete_unused) {
      if (!EDBM_op_callf(
              em, op, "delete geom=%S context=%i", &bmop, "geom_unused.out", DEL_ONLYTAGGED))
      {
        EDBM_op_finish(em, &bmop, op, true);
        continue;
      }
    }

    /* Delete hole edges/faces */
    if (make_holes) {
      if (!EDBM_op_callf(
              em, op, "delete geom=%S context=%i", &bmop, "geom_holes.out", DEL_ONLYTAGGED))
      {
        EDBM_op_finish(em, &bmop, op, true);
        continue;
      }
    }

    /* Merge adjacent triangles */
    if (join_triangles) {
      if (!EDBM_op_call_and_selectf(em,
                                    op,
                                    "faces.out",
                                    true,
                                    "join_triangles faces=%S "
                                    "angle_face_threshold=%f angle_shape_threshold=%f",
                                    &bmop,
                                    "geom.out",
                                    angle_face_threshold,
                                    angle_shape_threshold))
      {
        EDBM_op_finish(em, &bmop, op, true);
        continue;
      }
    }

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);

    EDBM_selectmode_flush(em);
    EDBM_uvselect_clear(em);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_convex_hull(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Convex Hull";
  ot->description = "Enclose selected vertices in a convex polyhedron";
  ot->idname = "MESH_OT_convex_hull";

  /* API callbacks. */
  ot->exec = edbm_convex_hull_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  /* props */
  RNA_def_boolean(ot->srna,
                  "delete_unused",
                  true,
                  "Delete Unused",
                  "Delete selected elements that are not used by the hull");

  RNA_def_boolean(ot->srna,
                  "use_existing_faces",
                  true,
                  "Use Existing Faces",
                  "Skip hull triangles that are covered by a pre-existing face");

  RNA_def_boolean(ot->srna,
                  "make_holes",
                  false,
                  "Make Holes",
                  "Delete selected faces that are used by the hull");

  RNA_def_boolean(
      ot->srna, "join_triangles", true, "Join Triangles", "Merge adjacent triangles into quads");

  join_triangle_props(ot);
}
#endif /* WITH_BULLET */

/** \} */

/* -------------------------------------------------------------------- */
/** \name Symmetrize Operator
 * \{ */

static wmOperatorStatus mesh_symmetrize_exec(bContext *C, wmOperator *op)
{
  const float thresh = RNA_float_get(op->ptr, "threshold");
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em->bm->totvertsel == 0) {
      continue;
    }

    BMOperator bmop;
    EDBM_op_init(em,
                 &bmop,
                 op,
                 "symmetrize input=%hvef direction=%i dist=%f",
                 BM_ELEM_SELECT,
                 RNA_enum_get(op->ptr, "direction"),
                 thresh);
    BMO_op_exec(em->bm, &bmop);

    EDBM_flag_disable_all(em, BM_ELEM_SELECT);

    BMO_slot_buffer_hflag_enable(
        em->bm, bmop.slots_out, "geom.out", BM_ALL_NOLOOP, BM_ELEM_SELECT, true);

    if (!EDBM_op_finish(em, &bmop, op, true)) {
      continue;
    }

    bool calc_normals = false;
    if (scene->toolsettings->automerge & AUTO_MERGE) {
      calc_normals = EDBM_automerge_connected(
          obedit, false, BM_ELEM_SELECT, scene->toolsettings->doublimit);
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = calc_normals;
    params.is_destructive = true;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);

    EDBM_selectmode_flush(em);
    EDBM_uvselect_clear(em);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_symmetrize(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Symmetrize";
  ot->description = "Enforce symmetry (both form and topological) across an axis";
  ot->idname = "MESH_OT_symmetrize";

  /* API callbacks. */
  ot->exec = mesh_symmetrize_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  ot->prop = RNA_def_enum(ot->srna,
                          "direction",
                          rna_enum_symmetrize_direction_items,
                          BMO_SYMMETRIZE_NEGATIVE_X,
                          "Direction",
                          "Which sides to copy from and to");
  RNA_def_float_distance(ot->srna,
                         "threshold",
                         1e-4f,
                         0.0f,
                         10.0f,
                         "Threshold",
                         "Limit for snap middle vertices to the axis center",
                         1e-5f,
                         0.1f);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Snap to Symmetry Operator
 * \{ */

static wmOperatorStatus mesh_symmetry_snap_exec(bContext *C, wmOperator *op)
{
  const float eps = 0.00001f;
  const float eps_sq = eps * eps;
  const float thresh = RNA_float_get(op->ptr, "threshold");
  const float fac = RNA_float_get(op->ptr, "factor");
  const bool use_center = RNA_boolean_get(op->ptr, "use_center");
  const bool use_topology = RNA_boolean_get(op->ptr, "use_topology");
  const int axis_dir = RNA_enum_get(op->ptr, "direction");

  /* Vertices stats (total over all selected objects). */
  int totvertfound = 0, totvertmirr = 0, totvertfail = 0, totobjects = 0;

  /* Axis. */
  int axis = axis_dir % 3;
  bool axis_sign = axis != axis_dir;

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;

    if (em->bm->totvertsel == 0) {
      continue;
    }

    if (ed::object::shape_key_report_if_locked(obedit, op->reports)) {
      continue;
    }

    totobjects++;

    /* Only allocate memory after checking whether to skip object. */
    int *index = MEM_new_array_uninitialized<int>(bm->totvert, __func__);

    /* Vertex iter. */
    BMIter iter;
    BMVert *v;
    int i;

    EDBM_verts_mirror_cache_begin_ex(em, axis, true, true, false, use_topology, thresh, index);

    BM_mesh_elem_table_ensure(bm, BM_VERT);

    BM_mesh_elem_hflag_disable_all(bm, BM_VERT, BM_ELEM_TAG, false);

    BM_ITER_MESH_INDEX (v, &iter, bm, BM_VERTS_OF_MESH, i) {
      if ((BM_elem_flag_test(v, BM_ELEM_SELECT) != false) &&
          (BM_elem_flag_test(v, BM_ELEM_TAG) == false))
      {
        int i_mirr = index[i];
        if (i_mirr != -1) {

          BMVert *v_mirr = BM_vert_at_index(bm, index[i]);

          if (v != v_mirr) {
            float co[3], co_mirr[3];

            if ((v->co[axis] > v_mirr->co[axis]) == axis_sign) {
              std::swap(v, v_mirr);
            }

            copy_v3_v3(co_mirr, v_mirr->co);
            co_mirr[axis] *= -1.0f;

            if (len_squared_v3v3(v->co, co_mirr) > eps_sq) {
              totvertmirr++;
            }

            interp_v3_v3v3(co, v->co, co_mirr, fac);

            copy_v3_v3(v->co, co);

            co[axis] *= -1.0f;
            copy_v3_v3(v_mirr->co, co);

            BM_elem_flag_enable(v, BM_ELEM_TAG);
            BM_elem_flag_enable(v_mirr, BM_ELEM_TAG);
            totvertfound++;
          }
          else {
            if (use_center) {

              if (fabsf(v->co[axis]) > eps) {
                totvertmirr++;
              }

              v->co[axis] = 0.0f;
            }
            BM_elem_flag_enable(v, BM_ELEM_TAG);
            totvertfound++;
          }
        }
        else {
          totvertfail++;
        }
      }
    }
    EDBMUpdate_Params params{};
    params.calc_looptris = false;
    params.calc_normals = true;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);

    /* No need to end cache, just free the array. */
    MEM_delete(index);
  }

  if (totvertfail) {
    BKE_reportf(op->reports,
                RPT_WARNING,
                "%d already symmetrical, %d pairs mirrored, %d failed",
                totvertfound - totvertmirr,
                totvertmirr,
                totvertfail);
  }
  else if (totobjects) {
    BKE_reportf(op->reports,
                RPT_INFO,
                "%d already symmetrical, %d pairs mirrored",
                totvertfound - totvertmirr,
                totvertmirr);
  }

  return totobjects ? OPERATOR_FINISHED : OPERATOR_CANCELLED;
}

void MESH_OT_symmetry_snap(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Snap to Symmetry";
  ot->description = "Snap vertex pairs to their mirrored locations";
  ot->idname = "MESH_OT_symmetry_snap";

  /* API callbacks. */
  ot->exec = mesh_symmetry_snap_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  ot->prop = RNA_def_enum(ot->srna,
                          "direction",
                          rna_enum_symmetrize_direction_items,
                          BMO_SYMMETRIZE_NEGATIVE_X,
                          "Direction",
                          "Which sides to copy from and to");
  RNA_def_float_distance(ot->srna,
                         "threshold",
                         0.05f,
                         0.0f,
                         10.0f,
                         "Threshold",
                         "Distance within which matching vertices are searched",
                         1e-4f,
                         1.0f);
  RNA_def_float(ot->srna,
                "factor",
                0.5f,
                0.0f,
                1.0f,
                "Factor",
                "Mix factor of the locations of the vertices",
                0.0f,
                1.0f);
  RNA_def_boolean(
      ot->srna, "use_center", true, "Center", "Snap middle vertices to the axis center");
  RNA_def_boolean(ot->srna,
                  "use_topology",
                  false,
                  "Topology Mirror",
                  "Use topology to find mirrored vertices instead of spatial proximity");
}

/** \} */

#if defined(WITH_FREESTYLE)

/* -------------------------------------------------------------------- */
/** \name Mark Edge (Freestyle) Operator
 * \{ */

static wmOperatorStatus edbm_mark_freestyle_edge_exec(bContext *C, wmOperator *op)
{
  BMEdge *eed;
  BMIter iter;
  const bool clear = RNA_boolean_get(op->ptr, "clear");
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);

  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em == nullptr) {
      continue;
    }

    BMesh *bm = em->bm;

    if (bm->totedgesel == 0) {
      continue;
    }

    BM_data_layer_ensure_named(bm, &em->bm->edata, CD_PROP_BOOL, "freestyle_edge");
    const int offset = CustomData_get_offset_named(&em->bm->edata, CD_PROP_BOOL, "freestyle_edge");
    if (offset == -1) {
      continue;
    }

    if (clear) {
      BM_ITER_MESH (eed, &iter, em->bm, BM_EDGES_OF_MESH) {
        if (BM_elem_flag_test(eed, BM_ELEM_SELECT) && !BM_elem_flag_test(eed, BM_ELEM_HIDDEN)) {
          BM_ELEM_CD_SET_BOOL(eed, offset, false);
        }
      }
    }
    else {
      BM_ITER_MESH (eed, &iter, em->bm, BM_EDGES_OF_MESH) {
        if (BM_elem_flag_test(eed, BM_ELEM_SELECT) && !BM_elem_flag_test(eed, BM_ELEM_HIDDEN)) {
          BM_ELEM_CD_SET_BOOL(eed, offset, true);
        }
      }
    }

    DEG_id_tag_update(obedit->data, ID_RECALC_GEOMETRY);
    WM_event_add_notifier(C, NC_GEOM | ND_DATA, obedit->data);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_mark_freestyle_edge(wmOperatorType *ot)
{
  PropertyRNA *prop;

  /* identifiers */
  ot->name = "Mark Freestyle Edge";
  ot->description = "(Un)mark selected edges as Freestyle feature edges";
  ot->idname = "MESH_OT_mark_freestyle_edge";

  /* API callbacks. */
  ot->exec = edbm_mark_freestyle_edge_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  prop = RNA_def_boolean(ot->srna, "clear", false, "Clear", "");
  RNA_def_property_flag(prop, PROP_HIDDEN | PROP_SKIP_SAVE);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Mark Face (Freestyle) Operator
 * \{ */

static wmOperatorStatus edbm_mark_freestyle_face_exec(bContext *C, wmOperator *op)
{
  BMFace *efa;
  BMIter iter;
  const bool clear = RNA_boolean_get(op->ptr, "clear");
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);

  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);

    if (em == nullptr) {
      continue;
    }

    if (em->bm->totfacesel == 0) {
      continue;
    }

    BM_data_layer_ensure_named(em->bm, &em->bm->pdata, CD_PROP_BOOL, "freestyle_face");
    const int offset = CustomData_get_offset_named(&em->bm->pdata, CD_PROP_BOOL, "freestyle_face");
    if (offset == -1) {
      continue;
    }

    if (clear) {
      BM_ITER_MESH (efa, &iter, em->bm, BM_FACES_OF_MESH) {
        if (BM_elem_flag_test(efa, BM_ELEM_SELECT) && !BM_elem_flag_test(efa, BM_ELEM_HIDDEN)) {
          BM_ELEM_CD_SET_BOOL(efa, offset, false);
        }
      }
    }
    else {
      BM_ITER_MESH (efa, &iter, em->bm, BM_FACES_OF_MESH) {
        if (BM_elem_flag_test(efa, BM_ELEM_SELECT) && !BM_elem_flag_test(efa, BM_ELEM_HIDDEN)) {
          BM_ELEM_CD_SET_BOOL(efa, offset, true);
        }
      }
    }

    DEG_id_tag_update(obedit->data, ID_RECALC_GEOMETRY);
    WM_event_add_notifier(C, NC_GEOM | ND_DATA, obedit->data);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_mark_freestyle_face(wmOperatorType *ot)
{
  PropertyRNA *prop;

  /* identifiers */
  ot->name = "Mark Freestyle Face";
  ot->description = "(Un)mark selected faces for exclusion from Freestyle feature edge detection";
  ot->idname = "MESH_OT_mark_freestyle_face";

  /* API callbacks. */
  ot->exec = edbm_mark_freestyle_face_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  prop = RNA_def_boolean(ot->srna, "clear", false, "Clear", "");
  RNA_def_property_flag(prop, PROP_HIDDEN | PROP_SKIP_SAVE);
}

/** \} */

#endif /* WITH_FREESTYLE */

/* -------------------------------------------------------------------- */
/** \name Loop Normals Editing Tools Modal Map
 * \{ */

/* NOTE: these defines are saved in keymap files, do not change values but just add new ones */
/* NOTE: We could add more here, like e.g. a switch between local or global coordinates of target,
 *       use number-input to type in explicit vector values. */
enum {
  /* Generic commands. */
  EDBM_CLNOR_MODAL_CANCEL = 1,
  EDBM_CLNOR_MODAL_CONFIRM = 2,

  /* Point To operator. */
  EDBM_CLNOR_MODAL_POINTTO_RESET = 101,
  EDBM_CLNOR_MODAL_POINTTO_INVERT = 102,
  EDBM_CLNOR_MODAL_POINTTO_SPHERIZE = 103,
  EDBM_CLNOR_MODAL_POINTTO_ALIGN = 104,

  EDBM_CLNOR_MODAL_POINTTO_USE_MOUSE = 110,
  EDBM_CLNOR_MODAL_POINTTO_USE_PIVOT = 111,
  EDBM_CLNOR_MODAL_POINTTO_USE_OBJECT = 112,
  EDBM_CLNOR_MODAL_POINTTO_SET_USE_3DCURSOR = 113,
  EDBM_CLNOR_MODAL_POINTTO_SET_USE_SELECTED = 114,
};

wmKeyMap *point_normals_modal_keymap(wmKeyConfig *keyconf)
{
  static const EnumPropertyItem modal_items[] = {
      {EDBM_CLNOR_MODAL_CANCEL, "CANCEL", 0, "Cancel", ""},
      {EDBM_CLNOR_MODAL_CONFIRM, "CONFIRM", 0, "Confirm", ""},

      /* Point To operator. */
      {EDBM_CLNOR_MODAL_POINTTO_RESET, "RESET", 0, "Reset", "Reset normals to initial ones"},
      {EDBM_CLNOR_MODAL_POINTTO_INVERT,
       "INVERT",
       0,
       "Invert",
       "Toggle inversion of affected normals"},
      {EDBM_CLNOR_MODAL_POINTTO_SPHERIZE,
       "SPHERIZE",
       0,
       "Spherize",
       "Interpolate between new and original normals"},
      {EDBM_CLNOR_MODAL_POINTTO_ALIGN, "ALIGN", 0, "Align", "Make all affected normals parallel"},

      {EDBM_CLNOR_MODAL_POINTTO_USE_MOUSE,
       "USE_MOUSE",
       0,
       "Use Mouse",
       "Follow mouse cursor position"},
      {EDBM_CLNOR_MODAL_POINTTO_USE_PIVOT,
       "USE_PIVOT",
       0,
       "Use Pivot",
       "Use current rotation/scaling pivot point coordinates"},
      {EDBM_CLNOR_MODAL_POINTTO_USE_OBJECT,
       "USE_OBJECT",
       0,
       "Use Object",
       "Use current edited object's location"},
      {EDBM_CLNOR_MODAL_POINTTO_SET_USE_3DCURSOR,
       "SET_USE_3DCURSOR",
       0,
       "Set and Use 3D Cursor",
       "Set new 3D cursor position and use it"},
      {EDBM_CLNOR_MODAL_POINTTO_SET_USE_SELECTED,
       "SET_USE_SELECTED",
       0,
       "Select and Use Mesh Item",
       "Select new active mesh element and use its location"},
      {0, nullptr, 0, nullptr, nullptr},
  };
  static const char *keymap_name = "Custom Normals Modal Map";

  wmKeyMap *keymap = WM_modalkeymap_find(keyconf, keymap_name);

  /* We only need to add map once */
  if (keymap && keymap->modal_items) {
    return nullptr;
  }

  keymap = WM_modalkeymap_ensure(keyconf, keymap_name, modal_items);

  WM_modalkeymap_assign(keymap, "MESH_OT_point_normals");

  return keymap;
}

#define CLNORS_VALID_VEC_LEN (1e-4f)

/** \} */

/* -------------------------------------------------------------------- */
/** \name Loop Normals 'Point To' Operator
 * \{ */

enum {
  EDBM_CLNOR_POINTTO_MODE_COORDINATES = 1,
  EDBM_CLNOR_POINTTO_MODE_MOUSE = 2,
};

static EnumPropertyItem clnors_pointto_mode_items[] = {
    {EDBM_CLNOR_POINTTO_MODE_COORDINATES,
     "COORDINATES",
     0,
     "Coordinates",
     "Use static coordinates (defined by various means)"},
    {EDBM_CLNOR_POINTTO_MODE_MOUSE, "MOUSE", 0, "Mouse", "Follow mouse cursor"},
    {0, nullptr, 0, nullptr, nullptr},
};

/* Initialize loop normal data */
static bool point_normals_init(bContext *C, wmOperator *op)
{
  Object *obedit = CTX_data_edit_object(C);
  BMEditMesh *em = BKE_editmesh_from_object(obedit);
  BMesh *bm = em->bm;

  BKE_editmesh_lnorspace_update(em);
  BMLoopNorEditDataArray *lnors_ed_arr = BM_loop_normal_editdata_array_init(bm, false);

  op->customdata = lnors_ed_arr;

  return (lnors_ed_arr->totloop != 0);
}

static bool point_normals_ensure(bContext *C, wmOperator *op)
{
  if (op->customdata != nullptr) {
    return true;
  }
  return point_normals_init(C, op);
}

static void point_normals_free(wmOperator *op)
{
  if (op->customdata != nullptr) {
    BMLoopNorEditDataArray *lnors_ed_arr = static_cast<BMLoopNorEditDataArray *>(op->customdata);
    BM_loop_normal_editdata_array_free(lnors_ed_arr);
    op->customdata = nullptr;
  }
}

static void point_normals_cancel(bContext *C, wmOperator *op)
{
  point_normals_free(op);
  ED_workspace_status_text(C, nullptr);
}

static void point_normals_update_statusbar(bContext *C, wmOperator *op)
{
  WorkspaceStatus status(C);

  status.opmodal(IFACE_("Confirm"), op->type, EDBM_CLNOR_MODAL_CONFIRM);
  status.opmodal(IFACE_("Cancel"), op->type, EDBM_CLNOR_MODAL_CANCEL);
  status.opmodal(IFACE_("Reset"), op->type, EDBM_CLNOR_MODAL_POINTTO_RESET);

  status.opmodal(IFACE_("Invert"),
                 op->type,
                 EDBM_CLNOR_MODAL_POINTTO_INVERT,
                 RNA_boolean_get(op->ptr, "invert"));
  status.opmodal(IFACE_("Spherize"),
                 op->type,
                 EDBM_CLNOR_MODAL_POINTTO_SPHERIZE,
                 RNA_boolean_get(op->ptr, "spherize"));
  status.opmodal(IFACE_("Align"),
                 op->type,
                 EDBM_CLNOR_MODAL_POINTTO_ALIGN,
                 RNA_boolean_get(op->ptr, "align"));

  status.opmodal(IFACE_("Use mouse"),
                 op->type,
                 EDBM_CLNOR_MODAL_POINTTO_USE_MOUSE,
                 RNA_enum_get(op->ptr, "mode") == EDBM_CLNOR_POINTTO_MODE_MOUSE);

  status.opmodal(IFACE_("Use Pivot"), op->type, EDBM_CLNOR_MODAL_POINTTO_USE_PIVOT);
  status.opmodal(IFACE_("Use Object"), op->type, EDBM_CLNOR_MODAL_POINTTO_USE_OBJECT);
  status.opmodal(
      IFACE_("Set and use 3D cursor"), op->type, EDBM_CLNOR_MODAL_POINTTO_SET_USE_3DCURSOR);
  status.opmodal(
      IFACE_("Select and use mesh item"), op->type, EDBM_CLNOR_MODAL_POINTTO_SET_USE_SELECTED);
}

/* TODO: move that to generic function in BMesh? */
static void bmesh_selected_verts_center_calc(BMesh *bm, float *r_center)
{
  BMVert *v;
  BMIter viter;
  int i = 0;

  zero_v3(r_center);
  BM_ITER_MESH (v, &viter, bm, BM_VERTS_OF_MESH) {
    if (BM_elem_flag_test(v, BM_ELEM_SELECT)) {
      add_v3_v3(r_center, v->co);
      i++;
    }
  }
  mul_v3_fl(r_center, 1.0f / float(i));
}

static void point_normals_apply(bContext *C, wmOperator *op, float target[3], const bool do_reset)
{
  Object *obedit = CTX_data_edit_object(C);
  BMesh *bm = BKE_editmesh_from_object(obedit)->bm;
  BMLoopNorEditDataArray *lnors_ed_arr = static_cast<BMLoopNorEditDataArray *>(op->customdata);

  const bool do_invert = RNA_boolean_get(op->ptr, "invert");
  const bool do_spherize = RNA_boolean_get(op->ptr, "spherize");
  const bool do_align = RNA_boolean_get(op->ptr, "align");
  float center[3];

  if (do_align && !do_reset) {
    bmesh_selected_verts_center_calc(bm, center);
  }

  sub_v3_v3(target, obedit->loc); /* Move target to local coordinates. */

  BMLoopNorEditData *lnor_ed = lnors_ed_arr->lnor_editdata;
  for (int i = 0; i < lnors_ed_arr->totloop; i++, lnor_ed++) {
    if (do_reset) {
      copy_v3_v3(lnor_ed->nloc, lnor_ed->niloc);
    }
    else if (do_spherize) {
      /* Note that this is *not* real spherical interpolation.
       * Probably good enough in this case though? */
      const float strength = RNA_float_get(op->ptr, "spherize_strength");
      float spherized_normal[3];

      sub_v3_v3v3(spherized_normal, target, lnor_ed->loc);

      /* otherwise, multiplication by strength is meaningless... */
      normalize_v3(spherized_normal);

      mul_v3_fl(spherized_normal, strength);
      mul_v3_v3fl(lnor_ed->nloc, lnor_ed->niloc, 1.0f - strength);
      add_v3_v3(lnor_ed->nloc, spherized_normal);
    }
    else if (do_align) {
      sub_v3_v3v3(lnor_ed->nloc, target, center);
    }
    else {
      sub_v3_v3v3(lnor_ed->nloc, target, lnor_ed->loc);
    }

    if (do_invert && !do_reset) {
      negate_v3(lnor_ed->nloc);
    }
    if (normalize_v3(lnor_ed->nloc) >= CLNORS_VALID_VEC_LEN) {
      BKE_lnor_space_custom_normal_to_data(
          bm->lnor_spacearr->lspacearr[lnor_ed->loop_index], lnor_ed->nloc, lnor_ed->clnors_data);
    }
  }
}

static wmOperatorStatus edbm_point_normals_modal(bContext *C, wmOperator *op, const wmEvent *event)
{
  /* As this operator passes events through, we can't be sure the user didn't exit edit-mode.
   * or performed some other operation. */
  if (!WM_operator_poll(C, op->type)) {
    point_normals_cancel(C, op);
    return OPERATOR_CANCELLED;
  }

  View3D *v3d = CTX_wm_view3d(C);
  Scene *scene = CTX_data_scene(C);
  Object *obedit = CTX_data_edit_object(C);
  BMEditMesh *em = BKE_editmesh_from_object(obedit);
  BMesh *bm = em->bm;

  float target[3];

  wmOperatorStatus ret = OPERATOR_PASS_THROUGH;
  int mode = RNA_enum_get(op->ptr, "mode");
  int new_mode = mode;
  bool force_mousemove = false;
  bool do_reset = false;

  PropertyRNA *prop_target = RNA_struct_find_property(op->ptr, "target_location");

  if (event->type == EVT_MODAL_MAP) {
    switch (event->val) {
      case EDBM_CLNOR_MODAL_CONFIRM:
        RNA_property_float_get_array(op->ptr, prop_target, target);
        ret = OPERATOR_FINISHED;
        break;

      case EDBM_CLNOR_MODAL_CANCEL:
        do_reset = true;
        ret = OPERATOR_CANCELLED;
        break;

      case EDBM_CLNOR_MODAL_POINTTO_RESET:
        do_reset = true;
        ret = OPERATOR_RUNNING_MODAL;
        break;

      case EDBM_CLNOR_MODAL_POINTTO_INVERT: {
        PropertyRNA *prop_invert = RNA_struct_find_property(op->ptr, "invert");
        RNA_property_boolean_set(
            op->ptr, prop_invert, !RNA_property_boolean_get(op->ptr, prop_invert));
        RNA_property_float_get_array(op->ptr, prop_target, target);
        ret = OPERATOR_RUNNING_MODAL;
        break;
      }

      case EDBM_CLNOR_MODAL_POINTTO_SPHERIZE: {
        PropertyRNA *prop_spherize = RNA_struct_find_property(op->ptr, "spherize");
        RNA_property_boolean_set(
            op->ptr, prop_spherize, !RNA_property_boolean_get(op->ptr, prop_spherize));
        RNA_property_float_get_array(op->ptr, prop_target, target);
        ret = OPERATOR_RUNNING_MODAL;
        break;
      }

      case EDBM_CLNOR_MODAL_POINTTO_ALIGN: {
        PropertyRNA *prop_align = RNA_struct_find_property(op->ptr, "align");
        RNA_property_boolean_set(
            op->ptr, prop_align, !RNA_property_boolean_get(op->ptr, prop_align));
        RNA_property_float_get_array(op->ptr, prop_target, target);
        ret = OPERATOR_RUNNING_MODAL;
        break;
      }

      case EDBM_CLNOR_MODAL_POINTTO_USE_MOUSE:
        new_mode = EDBM_CLNOR_POINTTO_MODE_MOUSE;
        /* We want to immediately update to mouse cursor position... */
        force_mousemove = true;
        ret = OPERATOR_RUNNING_MODAL;
        break;

      case EDBM_CLNOR_MODAL_POINTTO_USE_OBJECT:
        new_mode = EDBM_CLNOR_POINTTO_MODE_COORDINATES;
        copy_v3_v3(target, obedit->loc);
        ret = OPERATOR_RUNNING_MODAL;
        break;

      case EDBM_CLNOR_MODAL_POINTTO_SET_USE_3DCURSOR:
        new_mode = EDBM_CLNOR_POINTTO_MODE_COORDINATES;
        ED_view3d_cursor3d_update(C, event->mval, false, V3D_CURSOR_ORIENT_NONE);
        copy_v3_v3(target, scene->cursor.location);
        ret = OPERATOR_RUNNING_MODAL;
        break;

      case EDBM_CLNOR_MODAL_POINTTO_SET_USE_SELECTED: {
        new_mode = EDBM_CLNOR_POINTTO_MODE_COORDINATES;
        view3d_operator_needs_gpu(C);
        SelectPick_Params params{};
        params.sel_op = SEL_OP_SET;
        if (EDBM_select_pick(C, event->mval, params)) {
          /* Point to newly selected active. */
          ed::object::calc_active_center_for_editmode(obedit, false, target);

          add_v3_v3(target, obedit->loc);
          ret = OPERATOR_RUNNING_MODAL;
        }
        break;
      }
      case EDBM_CLNOR_MODAL_POINTTO_USE_PIVOT: {
        new_mode = EDBM_CLNOR_POINTTO_MODE_COORDINATES;
        switch (scene->toolsettings->transform_pivot_point) {
          case V3D_AROUND_CENTER_BOUNDS: /* calculateCenterBound */
          {
            BMVert *v;
            BMIter viter;
            float min[3], max[3];
            int i = 0;

            BM_ITER_MESH (v, &viter, bm, BM_VERTS_OF_MESH) {
              if (BM_elem_flag_test(v, BM_ELEM_SELECT)) {
                if (i) {
                  minmax_v3v3_v3(min, max, v->co);
                }
                else {
                  copy_v3_v3(min, v->co);
                  copy_v3_v3(max, v->co);
                }
                i++;
              }
            }
            mid_v3_v3v3(target, min, max);
            add_v3_v3(target, obedit->loc);
            break;
          }

          case V3D_AROUND_CENTER_MEDIAN: {
            bmesh_selected_verts_center_calc(bm, target);
            add_v3_v3(target, obedit->loc);
            break;
          }

          case V3D_AROUND_CURSOR:
            copy_v3_v3(target, scene->cursor.location);
            break;

          case V3D_AROUND_ACTIVE:
            if (!ed::object::calc_active_center_for_editmode(obedit, false, target)) {
              zero_v3(target);
            }
            add_v3_v3(target, obedit->loc);
            break;

          default:
            BKE_report(op->reports, RPT_WARNING, "Does not support Individual Origins as pivot");
            copy_v3_v3(target, obedit->loc);
        }
        ret = OPERATOR_RUNNING_MODAL;
        break;
      }
      default:
        break;
    }
  }

  if (new_mode != mode) {
    mode = new_mode;
    RNA_enum_set(op->ptr, "mode", mode);
  }

  /* Only handle mouse-move event in case we are in mouse mode. */
  if (event->type == MOUSEMOVE || force_mousemove) {
    if (mode == EDBM_CLNOR_POINTTO_MODE_MOUSE) {
      ARegion *region = CTX_wm_region(C);
      float center[3];

      bmesh_selected_verts_center_calc(bm, center);

      ED_view3d_win_to_3d_int(v3d, region, center, event->mval, target);

      ret = OPERATOR_RUNNING_MODAL;
    }
  }

  if (ret != OPERATOR_PASS_THROUGH) {
    if (!ELEM(ret, OPERATOR_CANCELLED, OPERATOR_FINISHED)) {
      RNA_property_float_set_array(op->ptr, prop_target, target);
    }

    if (point_normals_ensure(C, op)) {
      point_normals_apply(C, op, target, do_reset);
      EDBMUpdate_Params params{};
      params.calc_looptris = true;
      params.calc_normals = false;
      params.is_destructive = false;
      /* Recheck booleans. */
      EDBM_update(id_cast<Mesh *>(obedit->data), &params);

      point_normals_update_statusbar(C, op);
    }
    else {
      ret = OPERATOR_CANCELLED;
    }
  }

  if (ELEM(ret, OPERATOR_CANCELLED, OPERATOR_FINISHED)) {
    point_normals_cancel(C, op);
  }

  /* Keep the normal data active while the operator is running,
   * and only free it when the operation ends or is canceled. */
  if (ELEM(ret, OPERATOR_FINISHED, OPERATOR_CANCELLED)) {
    point_normals_free(op);
  }
  return ret;
}

static wmOperatorStatus edbm_point_normals_invoke(bContext *C,
                                                  wmOperator *op,
                                                  const wmEvent * /*event*/)
{
  if (!point_normals_init(C, op)) {
    point_normals_cancel(C, op);
    return OPERATOR_CANCELLED;
  }

  WM_event_add_modal_handler(C, op);

  point_normals_update_statusbar(C, op);

  op->flag |= OP_IS_MODAL_GRAB_CURSOR;
  return OPERATOR_RUNNING_MODAL;
}

/* TODO: make this work on multiple objects at once */
static wmOperatorStatus edbm_point_normals_exec(bContext *C, wmOperator *op)
{
  Object *obedit = CTX_data_edit_object(C);

  if (!point_normals_init(C, op)) {
    point_normals_cancel(C, op);
    return OPERATOR_CANCELLED;
  }

  /* Note that 'mode' is ignored in exec case,
   * we directly use vector stored in target_location, whatever that is. */

  float target[3];
  RNA_float_get_array(op->ptr, "target_location", target);

  point_normals_apply(C, op, target, false);

  EDBMUpdate_Params params{};
  params.calc_looptris = true;
  params.calc_normals = false;
  params.is_destructive = false;
  EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  point_normals_cancel(C, op);

  return OPERATOR_FINISHED;
}

static bool point_normals_draw_check_prop(PointerRNA *ptr, PropertyRNA *prop, void * /*user_data*/)
{
  const char *prop_id = RNA_property_identifier(prop);

  /* Only show strength option if spherize is enabled. */
  if (STREQ(prop_id, "spherize_strength")) {
    return RNA_boolean_get(ptr, "spherize");
  }

  /* Else, show it! */
  return true;
}

static void edbm_point_normals_ui(bContext *C, wmOperator *op)
{
  ui::Layout &layout = *op->layout;
  wmWindowManager *wm = CTX_wm_manager(C);

  PointerRNA ptr = RNA_pointer_create_discrete(&wm->id, op->type->srna, op->properties);

  layout.use_property_split_set(true);

  /* Main auto-draw call */
  uiDefAutoButsRNA(&layout,
                   &ptr,
                   point_normals_draw_check_prop,
                   nullptr,
                   nullptr,
                   ui::BUT_LABEL_ALIGN_NONE,
                   false);
}

void MESH_OT_point_normals(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Point Normals to Target";
  ot->description = "Point selected custom normals to specified Target";
  ot->idname = "MESH_OT_point_normals";

  /* API callbacks. */
  ot->exec = edbm_point_normals_exec;
  ot->invoke = edbm_point_normals_invoke;
  ot->modal = edbm_point_normals_modal;
  ot->poll = ED_operator_editmesh;
  ot->ui = edbm_point_normals_ui;
  ot->cancel = point_normals_cancel;

  /* flags */
  ot->flag = OPTYPE_BLOCKING | OPTYPE_REGISTER | OPTYPE_UNDO;

  ot->prop = RNA_def_enum(ot->srna,
                          "mode",
                          clnors_pointto_mode_items,
                          EDBM_CLNOR_POINTTO_MODE_COORDINATES,
                          "Mode",
                          "How to define coordinates to point custom normals to");
  RNA_def_property_flag(ot->prop, PROP_HIDDEN);

  RNA_def_boolean(ot->srna, "invert", false, "Invert", "Invert affected normals");

  RNA_def_boolean(ot->srna, "align", false, "Align", "Make all affected normals parallel");

  RNA_def_float_vector_xyz(ot->srna,
                           "target_location",
                           3,
                           nullptr,
                           -FLT_MAX,
                           FLT_MAX,
                           "Target",
                           "Target location to which normals will point",
                           -1000.0f,
                           1000.0f);

  RNA_def_boolean(
      ot->srna, "spherize", false, "Spherize", "Interpolate between original and new normals");

  RNA_def_float(ot->srna,
                "spherize_strength",
                0.1,
                0.0f,
                1.0f,
                "Spherize Strength",
                "Ratio of spherized normal to original normal",
                0.0f,
                1.0f);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Split/Merge Loop Normals Operator
 * \{ */

static void normals_merge(BMesh *bm, BMLoopNorEditDataArray *lnors_ed_arr)
{
  BMLoopNorEditData *lnor_ed = lnors_ed_arr->lnor_editdata;

  BLI_SMALLSTACK_DECLARE(clnors, short *);

  BLI_assert(bm->lnor_spacearr->data_type == MLNOR_SPACEARR_BMLOOP_PTR);

  BM_normals_loops_edges_tag(bm, false);

  for (int i = 0; i < lnors_ed_arr->totloop; i++, lnor_ed++) {
    BLI_assert(BLI_SMALLSTACK_IS_EMPTY(clnors));

    if (BM_elem_flag_test(lnor_ed->loop, BM_ELEM_TAG)) {
      continue;
    }

    MLoopNorSpace *lnor_space = bm->lnor_spacearr->lspacearr[lnor_ed->loop_index];

    if ((lnor_space->flags & MLNOR_SPACE_IS_SINGLE) == 0) {
      LinkNode *loops = lnor_space->loops;
      float avg_normal[3] = {0.0f, 0.0f, 0.0f};
      short *clnors_data;

      for (; loops; loops = loops->next) {
        BMLoop *l = static_cast<BMLoop *>(loops->link);
        const int loop_index = BM_elem_index_get(l);

        BMLoopNorEditData *lnor_ed_tmp = lnors_ed_arr->lidx_to_lnor_editdata[loop_index];
        BLI_assert(lnor_ed_tmp->loop_index == loop_index && lnor_ed_tmp->loop == l);
        add_v3_v3(avg_normal, lnor_ed_tmp->nloc);
        BLI_SMALLSTACK_PUSH(clnors, lnor_ed_tmp->clnors_data);
        BM_elem_flag_enable(l, BM_ELEM_TAG);
      }
      if (normalize_v3(avg_normal) < CLNORS_VALID_VEC_LEN) {
        /* If avg normal is nearly 0, set clnor to default value. */
        zero_v3(avg_normal);
      }
      while ((clnors_data = static_cast<short *>(BLI_SMALLSTACK_POP(clnors)))) {
        BKE_lnor_space_custom_normal_to_data(lnor_space, avg_normal, clnors_data);
      }
    }
  }
}

static void normals_split(BMesh *bm)
{
  BMFace *f;
  BMLoop *l, *l_curr, *l_first;
  BMIter fiter;

  BLI_assert(bm->lnor_spacearr->data_type == MLNOR_SPACEARR_BMLOOP_PTR);

  BM_normals_loops_edges_tag(bm, true);

  BLI_SMALLSTACK_DECLARE(loop_stack, BMLoop *);

  BM_data_layer_ensure_named(bm, &bm->ldata, CD_PROP_INT16_2D, "custom_normal");
  const int cd_clnors_offset = CustomData_get_offset_named(
      &bm->ldata, CD_PROP_INT16_2D, "custom_normal");
  BM_ITER_MESH (f, &fiter, bm, BM_FACES_OF_MESH) {
    BLI_assert(BLI_SMALLSTACK_IS_EMPTY(loop_stack));

    l_curr = l_first = BM_FACE_FIRST_LOOP(f);
    do {
      if (BM_elem_flag_test(l_curr->v, BM_ELEM_SELECT) &&
          (!BM_elem_flag_test(l_curr->e, BM_ELEM_TAG) ||
           (!BM_elem_flag_test(l_curr, BM_ELEM_TAG) && BM_loop_check_cyclic_smooth_fan(l_curr))))
      {
        if (!BM_elem_flag_test(l_curr->e, BM_ELEM_TAG) &&
            !BM_elem_flag_test(l_curr->prev->e, BM_ELEM_TAG))
        {
          const int loop_index = BM_elem_index_get(l_curr);
          short *clnors = static_cast<short *>(BM_ELEM_CD_GET_VOID_P(l_curr, cd_clnors_offset));
          BKE_lnor_space_custom_normal_to_data(
              bm->lnor_spacearr->lspacearr[loop_index], f->no, clnors);
        }
        else {
          BMVert *v_pivot = l_curr->v;
          UNUSED_VARS_NDEBUG(v_pivot);
          BMEdge *e_next;
          const BMEdge *e_org = l_curr->e;
          BMLoop *lfan_pivot, *lfan_pivot_next;

          lfan_pivot = l_curr;
          e_next = lfan_pivot->e;
          float avg_normal[3] = {0.0f};

          while (true) {
            lfan_pivot_next = BM_vert_step_fan_loop(lfan_pivot, &e_next);
            if (lfan_pivot_next) {
              BLI_assert(lfan_pivot_next->v == v_pivot);
            }
            else {
              e_next = (lfan_pivot->e == e_next) ? lfan_pivot->prev->e : lfan_pivot->e;
            }

            BLI_SMALLSTACK_PUSH(loop_stack, lfan_pivot);
            add_v3_v3(avg_normal, lfan_pivot->f->no);

            if (!BM_elem_flag_test(e_next, BM_ELEM_TAG) || (e_next == e_org)) {
              break;
            }
            lfan_pivot = lfan_pivot_next;
          }
          if (normalize_v3(avg_normal) < CLNORS_VALID_VEC_LEN) {
            /* If avg normal is nearly 0, set clnor to default value. */
            zero_v3(avg_normal);
          }
          while ((l = static_cast<BMLoop *>(BLI_SMALLSTACK_POP(loop_stack)))) {
            const int l_index = BM_elem_index_get(l);
            short *clnors = static_cast<short *>(BM_ELEM_CD_GET_VOID_P(l, cd_clnors_offset));
            BKE_lnor_space_custom_normal_to_data(
                bm->lnor_spacearr->lspacearr[l_index], avg_normal, clnors);
          }
        }
      }
    } while ((l_curr = l_curr->next) != l_first);
  }
}

static wmOperatorStatus normals_split_merge(bContext *C, const bool do_merge)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;
    BMEdge *e;
    BMIter eiter;

    BKE_editmesh_lnorspace_update(em);

    /* Note that we need temp lnor editing data for all loops of all affected vertices, since by
     * setting some faces/edges as smooth we are going to change clnors spaces... See also #65809.
     */
    BMLoopNorEditDataArray *lnors_ed_arr = do_merge ?
                                               BM_loop_normal_editdata_array_init(bm, true) :
                                               nullptr;

    mesh_set_smooth_faces(em, do_merge);

    BM_ITER_MESH (e, &eiter, bm, BM_EDGES_OF_MESH) {
      if (BM_elem_flag_test(e, BM_ELEM_SELECT)) {
        BM_elem_flag_set(e, BM_ELEM_SMOOTH, do_merge);
      }
    }

    bm->spacearr_dirty |= BM_SPACEARR_DIRTY_ALL;
    BKE_editmesh_lnorspace_update(em);

    if (do_merge) {
      normals_merge(bm, lnors_ed_arr);
    }
    else {
      normals_split(bm);
    }

    if (lnors_ed_arr) {
      BM_loop_normal_editdata_array_free(lnors_ed_arr);
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

static wmOperatorStatus edbm_merge_normals_exec(bContext *C, wmOperator * /*op*/)
{
  return normals_split_merge(C, true);
}

void MESH_OT_merge_normals(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Merge Normals";
  ot->description = "Merge custom normals of selected vertices";
  ot->idname = "MESH_OT_merge_normals";

  /* API callbacks. */
  ot->exec = edbm_merge_normals_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

static wmOperatorStatus edbm_split_normals_exec(bContext *C, wmOperator * /*op*/)
{
  return normals_split_merge(C, false);
}

void MESH_OT_split_normals(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Split Normals";
  ot->description = "Split custom normals of selected vertices";
  ot->idname = "MESH_OT_split_normals";

  /* API callbacks. */
  ot->exec = edbm_split_normals_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Average Loop Normals Operator
 * \{ */

enum {
  EDBM_CLNOR_AVERAGE_LOOP = 1,
  EDBM_CLNOR_AVERAGE_FACE_AREA = 2,
  EDBM_CLNOR_AVERAGE_ANGLE = 3,
};

static EnumPropertyItem average_method_items[] = {
    {EDBM_CLNOR_AVERAGE_LOOP,
     "CUSTOM_NORMAL",
     0,
     "Custom Normal",
     "Take average of vertex normals"},
    {EDBM_CLNOR_AVERAGE_FACE_AREA,
     "FACE_AREA",
     0,
     "Face Area",
     "Set all vertex normals by face area"},
    {EDBM_CLNOR_AVERAGE_ANGLE,
     "CORNER_ANGLE",
     0,
     "Corner Angle",
     "Set all vertex normals by corner angle"},
    {0, nullptr, 0, nullptr, nullptr},
};

static wmOperatorStatus edbm_average_normals_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  const int average_type = RNA_enum_get(op->ptr, "average_type");
  const float absweight = float(RNA_int_get(op->ptr, "weight"));
  const float threshold = RNA_float_get(op->ptr, "threshold");

  HeapSimple *loop_weight = BLI_heapsimple_new();
  BLI_SMALLSTACK_DECLARE(loop_stack, BMLoop *);

  for (uint ob_index = 0; ob_index < objects.size(); ob_index++) {
    BLI_assert(BLI_SMALLSTACK_IS_EMPTY(loop_stack));
    BLI_assert(BLI_heapsimple_is_empty(loop_weight));

    Object *obedit = objects[ob_index];
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;
    BMFace *f;
    BMLoop *l, *l_curr, *l_first;
    BMIter fiter;

    bm->spacearr_dirty |= BM_SPACEARR_DIRTY_ALL;
    BKE_editmesh_lnorspace_update(em);

    BM_data_layer_ensure_named(bm, &bm->ldata, CD_PROP_INT16_2D, "custom_normal");
    const int cd_clnors_offset = CustomData_get_offset_named(
        &bm->ldata, CD_PROP_INT16_2D, "custom_normal");

    float weight = absweight / 50.0f;
    if (absweight == 100.0f) {
      weight = float(SHRT_MAX);
    }
    else if (absweight == 1.0f) {
      weight = 1 / float(SHRT_MAX);
    }
    else if ((weight - 1) * 25 > 1) {
      weight = (weight - 1) * 25;
    }

    BM_normals_loops_edges_tag(bm, true);

    BM_ITER_MESH (f, &fiter, bm, BM_FACES_OF_MESH) {
      l_curr = l_first = BM_FACE_FIRST_LOOP(f);
      do {
        if (BM_elem_flag_test(l_curr->v, BM_ELEM_SELECT) &&
            (!BM_elem_flag_test(l_curr->e, BM_ELEM_TAG) ||
             (!BM_elem_flag_test(l_curr, BM_ELEM_TAG) && BM_loop_check_cyclic_smooth_fan(l_curr))))
        {
          if (!BM_elem_flag_test(l_curr->e, BM_ELEM_TAG) &&
              !BM_elem_flag_test(l_curr->prev->e, BM_ELEM_TAG))
          {
            const int loop_index = BM_elem_index_get(l_curr);
            short *clnors = static_cast<short *>(BM_ELEM_CD_GET_VOID_P(l_curr, cd_clnors_offset));
            BKE_lnor_space_custom_normal_to_data(
                bm->lnor_spacearr->lspacearr[loop_index], f->no, clnors);
          }
          else {
            BMVert *v_pivot = l_curr->v;
            UNUSED_VARS_NDEBUG(v_pivot);
            BMEdge *e_next;
            const BMEdge *e_org = l_curr->e;
            BMLoop *lfan_pivot, *lfan_pivot_next;

            lfan_pivot = l_curr;
            e_next = lfan_pivot->e;

            while (true) {
              lfan_pivot_next = BM_vert_step_fan_loop(lfan_pivot, &e_next);
              if (lfan_pivot_next) {
                BLI_assert(lfan_pivot_next->v == v_pivot);
              }
              else {
                e_next = (lfan_pivot->e == e_next) ? lfan_pivot->prev->e : lfan_pivot->e;
              }

              float val = 1.0f;
              if (average_type == EDBM_CLNOR_AVERAGE_FACE_AREA) {
                val = 1.0f / BM_face_calc_area(lfan_pivot->f);
              }
              else if (average_type == EDBM_CLNOR_AVERAGE_ANGLE) {
                val = 1.0f / BM_loop_calc_face_angle(lfan_pivot);
              }

              BLI_heapsimple_insert(loop_weight, val, lfan_pivot);

              if (!BM_elem_flag_test(e_next, BM_ELEM_TAG) || (e_next == e_org)) {
                break;
              }
              lfan_pivot = lfan_pivot_next;
            }

            float wnor[3], avg_normal[3] = {0.0f}, count = 0;
            float val = BLI_heapsimple_top_value(loop_weight);

            while (!BLI_heapsimple_is_empty(loop_weight)) {
              const float cur_val = BLI_heapsimple_top_value(loop_weight);
              if (!compare_ff(val, cur_val, threshold)) {
                count++;
                val = cur_val;
              }
              l = static_cast<BMLoop *>(BLI_heapsimple_pop_min(loop_weight));
              BLI_SMALLSTACK_PUSH(loop_stack, l);

              const float n_weight = pow(weight, count);

              if (average_type == EDBM_CLNOR_AVERAGE_LOOP) {
                const int l_index = BM_elem_index_get(l);
                short *clnors = static_cast<short *>(BM_ELEM_CD_GET_VOID_P(l, cd_clnors_offset));
                BKE_lnor_space_custom_data_to_normal(
                    bm->lnor_spacearr->lspacearr[l_index], clnors, wnor);
              }
              else {
                copy_v3_v3(wnor, l->f->no);
              }
              mul_v3_fl(wnor, (1.0f / cur_val) * (1.0f / n_weight));
              add_v3_v3(avg_normal, wnor);
            }

            if (normalize_v3(avg_normal) < CLNORS_VALID_VEC_LEN) {
              /* If avg normal is nearly 0, set clnor to default value. */
              zero_v3(avg_normal);
            }
            while ((l = static_cast<BMLoop *>(BLI_SMALLSTACK_POP(loop_stack)))) {
              const int l_index = BM_elem_index_get(l);
              short *clnors = static_cast<short *>(BM_ELEM_CD_GET_VOID_P(l, cd_clnors_offset));
              BKE_lnor_space_custom_normal_to_data(
                  bm->lnor_spacearr->lspacearr[l_index], avg_normal, clnors);
            }
          }
        }
      } while ((l_curr = l_curr->next) != l_first);
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  BLI_heapsimple_free(loop_weight, nullptr);

  return OPERATOR_FINISHED;
}

static bool average_normals_draw_check_prop(PointerRNA *ptr,
                                            PropertyRNA *prop,
                                            void * /*user_data*/)
{
  const char *prop_id = RNA_property_identifier(prop);
  const int average_type = RNA_enum_get(ptr, "average_type");

  /* Only show weight/threshold options when not in loop average type. */
  const bool is_clor_average_loop = average_type == EDBM_CLNOR_AVERAGE_LOOP;
  if (STREQ(prop_id, "weight")) {
    return !is_clor_average_loop;
  }
  if (STREQ(prop_id, "threshold")) {
    return !is_clor_average_loop;
  }

  /* Else, show it! */
  return true;
}

static void edbm_average_normals_ui(bContext *C, wmOperator *op)
{
  ui::Layout &layout = *op->layout;
  wmWindowManager *wm = CTX_wm_manager(C);

  PointerRNA ptr = RNA_pointer_create_discrete(&wm->id, op->type->srna, op->properties);

  layout.use_property_split_set(true);

  /* Main auto-draw call */
  uiDefAutoButsRNA(&layout,
                   &ptr,
                   average_normals_draw_check_prop,
                   nullptr,
                   nullptr,
                   ui::BUT_LABEL_ALIGN_NONE,
                   false);
}

void MESH_OT_average_normals(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Average Normals";
  ot->description = "Average custom normals of selected vertices";
  ot->idname = "MESH_OT_average_normals";

  /* API callbacks. */
  ot->exec = edbm_average_normals_exec;
  ot->poll = ED_operator_editmesh;
  ot->ui = edbm_average_normals_ui;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  ot->prop = RNA_def_enum(ot->srna,
                          "average_type",
                          average_method_items,
                          EDBM_CLNOR_AVERAGE_LOOP,
                          "Type",
                          "Averaging method");

  RNA_def_int(ot->srna, "weight", 50, 1, 100, "Weight", "Weight applied per face", 1, 100);

  RNA_def_float(ot->srna,
                "threshold",
                0.01f,
                0,
                10,
                "Threshold",
                "Threshold value for different weights to be considered equal",
                0,
                5);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Custom Normal Interface Tools Operator
 * \{ */

enum {
  EDBM_CLNOR_TOOLS_COPY = 1,
  EDBM_CLNOR_TOOLS_PASTE = 2,
  EDBM_CLNOR_TOOLS_MULTIPLY = 3,
  EDBM_CLNOR_TOOLS_ADD = 4,
  EDBM_CLNOR_TOOLS_RESET = 5,
};

static EnumPropertyItem normal_vector_tool_items[] = {
    {EDBM_CLNOR_TOOLS_COPY, "COPY", 0, "Copy Normal", "Copy normal to the internal clipboard"},
    {EDBM_CLNOR_TOOLS_PASTE,
     "PASTE",
     0,
     "Paste Normal",
     "Paste normal from the internal clipboard"},
    {EDBM_CLNOR_TOOLS_ADD, "ADD", 0, "Add Normal", "Add normal vector with selection"},
    {EDBM_CLNOR_TOOLS_MULTIPLY,
     "MULTIPLY",
     0,
     "Multiply Normal",
     "Multiply normal vector with selection"},
    {EDBM_CLNOR_TOOLS_RESET,
     "RESET",
     0,
     "Reset Normal",
     "Reset the internal clipboard and/or normal of selected element"},
    {0, nullptr, 0, nullptr, nullptr},
};

static wmOperatorStatus edbm_normals_tools_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));
  const int mode = RNA_enum_get(op->ptr, "mode");
  const bool absolute = RNA_boolean_get(op->ptr, "absolute");
  float *normal_vector = scene->toolsettings->normal_vector;
  bool done_copy = false;

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;

    if (bm->totloop == 0) {
      continue;
    }

    BKE_editmesh_lnorspace_update(em);
    BMLoopNorEditDataArray *lnors_ed_arr = BM_loop_normal_editdata_array_init(bm, false);
    BMLoopNorEditData *lnor_ed = lnors_ed_arr->lnor_editdata;

    switch (mode) {
      case EDBM_CLNOR_TOOLS_COPY:
        if (bm->totfacesel == 0 && bm->totvertsel == 0) {
          BM_loop_normal_editdata_array_free(lnors_ed_arr);
          continue;
        }

        if (done_copy ||
            (bm->totfacesel != 1 && lnors_ed_arr->totloop != 1 && bm->totvertsel != 1))
        {
          BKE_report(op->reports,
                     RPT_ERROR,
                     "Can only copy one custom normal, vertex normal or face normal");
          BM_loop_normal_editdata_array_free(lnors_ed_arr);
          continue;
        }
        if (lnors_ed_arr->totloop == 1) {
          copy_v3_v3(scene->toolsettings->normal_vector, lnors_ed_arr->lnor_editdata->nloc);
          done_copy = true;
        }
        else if (bm->totfacesel == 1) {
          BMFace *f;
          BMIter fiter;
          BM_ITER_MESH (f, &fiter, bm, BM_FACES_OF_MESH) {
            if (BM_elem_flag_test(f, BM_ELEM_SELECT)) {
              copy_v3_v3(scene->toolsettings->normal_vector, f->no);
            }
          }
          done_copy = true;
        }
        else if (lnors_ed_arr->totloop != 0) {
          /* 'Vertex' normal, i.e. common set of loop normals on the same vertex,
           * only if they are all the same. */
          bool are_same_lnors = true;
          for (int i = 0; i < lnors_ed_arr->totloop; i++, lnor_ed++) {
            if (!compare_v3v3(lnors_ed_arr->lnor_editdata->nloc, lnor_ed->nloc, 1e-4f)) {
              are_same_lnors = false;
            }
          }
          if (are_same_lnors) {
            copy_v3_v3(scene->toolsettings->normal_vector, lnors_ed_arr->lnor_editdata->nloc);
          }
          done_copy = true;
        }
        break;

      case EDBM_CLNOR_TOOLS_PASTE:
        if (!absolute) {
          if (normalize_v3(normal_vector) < CLNORS_VALID_VEC_LEN) {
            /* If normal is nearly 0, do nothing. */
            break;
          }
        }
        for (int i = 0; i < lnors_ed_arr->totloop; i++, lnor_ed++) {
          if (absolute) {
            float abs_normal[3];
            copy_v3_v3(abs_normal, lnor_ed->loc);
            negate_v3(abs_normal);
            add_v3_v3(abs_normal, normal_vector);

            if (normalize_v3(abs_normal) < CLNORS_VALID_VEC_LEN) {
              /* If abs normal is nearly 0, set clnor to initial value. */
              copy_v3_v3(abs_normal, lnor_ed->niloc);
            }
            BKE_lnor_space_custom_normal_to_data(bm->lnor_spacearr->lspacearr[lnor_ed->loop_index],
                                                 abs_normal,
                                                 lnor_ed->clnors_data);
          }
          else {
            BKE_lnor_space_custom_normal_to_data(bm->lnor_spacearr->lspacearr[lnor_ed->loop_index],
                                                 normal_vector,
                                                 lnor_ed->clnors_data);
          }
        }
        break;

      case EDBM_CLNOR_TOOLS_MULTIPLY:
        for (int i = 0; i < lnors_ed_arr->totloop; i++, lnor_ed++) {
          mul_v3_v3(lnor_ed->nloc, normal_vector);

          if (normalize_v3(lnor_ed->nloc) < CLNORS_VALID_VEC_LEN) {
            /* If abs normal is nearly 0, set clnor to initial value. */
            copy_v3_v3(lnor_ed->nloc, lnor_ed->niloc);
          }
          BKE_lnor_space_custom_normal_to_data(bm->lnor_spacearr->lspacearr[lnor_ed->loop_index],
                                               lnor_ed->nloc,
                                               lnor_ed->clnors_data);
        }
        break;

      case EDBM_CLNOR_TOOLS_ADD:
        for (int i = 0; i < lnors_ed_arr->totloop; i++, lnor_ed++) {
          add_v3_v3(lnor_ed->nloc, normal_vector);

          if (normalize_v3(lnor_ed->nloc) < CLNORS_VALID_VEC_LEN) {
            /* If abs normal is nearly 0, set clnor to initial value. */
            copy_v3_v3(lnor_ed->nloc, lnor_ed->niloc);
          }
          BKE_lnor_space_custom_normal_to_data(bm->lnor_spacearr->lspacearr[lnor_ed->loop_index],
                                               lnor_ed->nloc,
                                               lnor_ed->clnors_data);
        }
        break;

      case EDBM_CLNOR_TOOLS_RESET:
        zero_v3(normal_vector);
        for (int i = 0; i < lnors_ed_arr->totloop; i++, lnor_ed++) {
          BKE_lnor_space_custom_normal_to_data(bm->lnor_spacearr->lspacearr[lnor_ed->loop_index],
                                               normal_vector,
                                               lnor_ed->clnors_data);
        }
        break;

      default:
        BLI_assert(0);
        break;
    }

    BM_loop_normal_editdata_array_free(lnors_ed_arr);

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

static bool normals_tools_draw_check_prop(PointerRNA *ptr, PropertyRNA *prop, void * /*user_data*/)
{
  const char *prop_id = RNA_property_identifier(prop);
  const int mode = RNA_enum_get(ptr, "mode");

  /* Only show absolute option in paste mode. */
  if (STREQ(prop_id, "absolute")) {
    return (mode == EDBM_CLNOR_TOOLS_PASTE);
  }

  /* Else, show it! */
  return true;
}

static void edbm_normals_tools_ui(bContext *C, wmOperator *op)
{
  ui::Layout &layout = *op->layout;
  wmWindowManager *wm = CTX_wm_manager(C);

  PointerRNA ptr = RNA_pointer_create_discrete(&wm->id, op->type->srna, op->properties);

  /* Main auto-draw call */
  uiDefAutoButsRNA(&layout,
                   &ptr,
                   normals_tools_draw_check_prop,
                   nullptr,
                   nullptr,
                   ui::BUT_LABEL_ALIGN_NONE,
                   false);
}

static bool edbm_normals_tools_ui_poll(wmOperatorType * /*ot*/, PointerRNA *ptr)
{
  const int mode = RNA_enum_get(ptr, "mode");
  return mode == EDBM_CLNOR_TOOLS_PASTE;
}

void MESH_OT_normals_tools(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Normals Vector Tools";
  ot->description = "Custom normals tools using Normal Vector of UI";
  ot->idname = "MESH_OT_normals_tools";

  /* API callbacks. */
  ot->exec = edbm_normals_tools_exec;
  ot->poll = ED_operator_editmesh;
  ot->ui = edbm_normals_tools_ui;
  ot->ui_poll = edbm_normals_tools_ui_poll;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  ot->prop = RNA_def_enum(ot->srna,
                          "mode",
                          normal_vector_tool_items,
                          EDBM_CLNOR_TOOLS_COPY,
                          "Mode",
                          "Mode of tools taking input from interface");
  RNA_def_property_flag(ot->prop, PROP_HIDDEN);

  RNA_def_boolean(ot->srna,
                  "absolute",
                  false,
                  "Absolute Coordinates",
                  "Copy Absolute coordinates of Normal vector");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Set Normals from Faces Operator
 * \{ */

static wmOperatorStatus edbm_set_normals_from_faces_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;
    if (bm->totfacesel == 0) {
      continue;
    }

    BMFace *f;
    BMVert *v;
    BMEdge *e;
    BMLoop *l;
    BMIter fiter, viter, eiter, liter;

    const bool keep_sharp = RNA_boolean_get(op->ptr, "keep_sharp");

    BKE_editmesh_lnorspace_update(em);

    float (*vert_normals)[3] = MEM_new_array_uninitialized<float[3]>(bm->totvert, __func__);
    {
      int v_index;
      BM_ITER_MESH_INDEX (v, &viter, bm, BM_VERTS_OF_MESH, v_index) {
        BM_elem_index_set(v, v_index); /* set_inline */
        BM_vert_calc_normal_ex(v, BM_ELEM_SELECT, vert_normals[v_index]);
      }
      bm->elem_index_dirty &= ~BM_VERT;
    }

    BM_data_layer_ensure_named(bm, &bm->ldata, CD_PROP_INT16_2D, "custom_normal");
    BM_mesh_elem_index_ensure(bm, BM_LOOP);
    BLI_bitmap *loop_set = BLI_BITMAP_NEW(bm->totloop, __func__);
    const int cd_clnors_offset = CustomData_get_offset_named(
        &bm->ldata, CD_PROP_INT16_2D, "custom_normal");

    BM_ITER_MESH (f, &fiter, bm, BM_FACES_OF_MESH) {
      BM_ITER_ELEM (e, &eiter, f, BM_EDGES_OF_FACE) {
        if (!keep_sharp ||
            (BM_elem_flag_test(e, BM_ELEM_SMOOTH) && BM_elem_flag_test(e, BM_ELEM_SELECT)))
        {
          BM_ITER_ELEM (v, &viter, e, BM_VERTS_OF_EDGE) {
            l = BM_face_vert_share_loop(f, v);
            const int l_index = BM_elem_index_get(l);
            const int v_index = BM_elem_index_get(l->v);

            if (!is_zero_v3(vert_normals[v_index])) {
              short *clnors = static_cast<short *>(BM_ELEM_CD_GET_VOID_P(l, cd_clnors_offset));
              BKE_lnor_space_custom_normal_to_data(
                  bm->lnor_spacearr->lspacearr[l_index], vert_normals[v_index], clnors);

              if (bm->lnor_spacearr->lspacearr[l_index]->flags & MLNOR_SPACE_IS_SINGLE) {
                BLI_BITMAP_ENABLE(loop_set, l_index);
              }
              else {
                LinkNode *loops = bm->lnor_spacearr->lspacearr[l_index]->loops;
                for (; loops; loops = loops->next) {
                  BLI_BITMAP_ENABLE(loop_set, BM_elem_index_get((BMLoop *)loops->link));
                }
              }
            }
          }
        }
      }
    }

    int v_index;
    BM_ITER_MESH_INDEX (v, &viter, bm, BM_VERTS_OF_MESH, v_index) {
      BM_ITER_ELEM (l, &liter, v, BM_LOOPS_OF_VERT) {
        if (BLI_BITMAP_TEST(loop_set, BM_elem_index_get(l))) {
          const int loop_index = BM_elem_index_get(l);
          short *clnors = static_cast<short *>(BM_ELEM_CD_GET_VOID_P(l, cd_clnors_offset));
          BKE_lnor_space_custom_normal_to_data(
              bm->lnor_spacearr->lspacearr[loop_index], vert_normals[v_index], clnors);
        }
      }
    }

    MEM_delete(loop_set);
    MEM_delete(vert_normals);
    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_set_normals_from_faces(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Set Normals from Faces";
  ot->description = "Set the custom normals from the selected faces ones";
  ot->idname = "MESH_OT_set_normals_from_faces";

  /* API callbacks. */
  ot->exec = edbm_set_normals_from_faces_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_boolean(
      ot->srna, "keep_sharp", false, "Keep Sharp Edges", "Do not set sharp edges to face");
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Smooth Normal Vectors Operator
 * \{ */

static wmOperatorStatus edbm_smooth_normals_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;
    BMFace *f;
    BMLoop *l;
    BMIter fiter, liter;

    BKE_editmesh_lnorspace_update(em);
    BMLoopNorEditDataArray *lnors_ed_arr = BM_loop_normal_editdata_array_init(bm, false);

    float (*smooth_normal)[3] = MEM_new_array_zeroed<float[3]>(lnors_ed_arr->totloop, __func__);

    /* NOTE(@mont29): This is weird choice of operation, taking all loops of faces of current
     * vertex. Could lead to some rather far away loops weighting as much as very close ones
     * (topologically speaking), with complex polygons.
     * Using topological distance here (rather than geometrical one)
     * makes sense IMHO, but would rather go with a more consistent and flexible code,
     * we could even add max topological distance to take into account, and a weighting curve.
     * Would do that later though, think for now we can live with that choice. */
    BMLoopNorEditData *lnor_ed = lnors_ed_arr->lnor_editdata;
    for (int i = 0; i < lnors_ed_arr->totloop; i++, lnor_ed++) {
      l = lnor_ed->loop;
      float loop_normal[3];

      BM_ITER_ELEM (f, &fiter, l->v, BM_FACES_OF_VERT) {
        BMLoop *l_other;
        BM_ITER_ELEM (l_other, &liter, f, BM_LOOPS_OF_FACE) {
          const int l_index_other = BM_elem_index_get(l_other);
          short *clnors = static_cast<short *>(
              BM_ELEM_CD_GET_VOID_P(l_other, lnors_ed_arr->cd_custom_normal_offset));
          BKE_lnor_space_custom_data_to_normal(
              bm->lnor_spacearr->lspacearr[l_index_other], clnors, loop_normal);
          add_v3_v3(smooth_normal[i], loop_normal);
        }
      }
    }

    const float factor = RNA_float_get(op->ptr, "factor");

    lnor_ed = lnors_ed_arr->lnor_editdata;
    for (int i = 0; i < lnors_ed_arr->totloop; i++, lnor_ed++) {
      float current_normal[3];

      if (normalize_v3(smooth_normal[i]) < CLNORS_VALID_VEC_LEN) {
        /* Skip in case the smooth normal is invalid. */
        continue;
      }

      BKE_lnor_space_custom_data_to_normal(
          bm->lnor_spacearr->lspacearr[lnor_ed->loop_index], lnor_ed->clnors_data, current_normal);

      /* NOTE: again, this is not true spherical interpolation that normals would need...
       * But it's probably good enough for now. */
      mul_v3_fl(current_normal, 1.0f - factor);
      mul_v3_fl(smooth_normal[i], factor);
      add_v3_v3(current_normal, smooth_normal[i]);

      if (normalize_v3(current_normal) < CLNORS_VALID_VEC_LEN) {
        /* Skip in case the smoothed normal is invalid. */
        continue;
      }

      BKE_lnor_space_custom_normal_to_data(
          bm->lnor_spacearr->lspacearr[lnor_ed->loop_index], current_normal, lnor_ed->clnors_data);
    }

    BM_loop_normal_editdata_array_free(lnors_ed_arr);
    MEM_delete(smooth_normal);

    EDBMUpdate_Params params{};
    params.calc_looptris = true;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

void MESH_OT_smooth_normals(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Smooth Normals Vectors";
  ot->description = "Smooth custom normals based on adjacent vertex normals";
  ot->idname = "MESH_OT_smooth_normals";

  /* API callbacks. */
  ot->exec = edbm_smooth_normals_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_float(ot->srna,
                "factor",
                0.5f,
                0.0f,
                1.0f,
                "Factor",
                "Specifies weight of smooth vs original normal",
                0.0f,
                1.0f);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Weighted Normal Modifier Face Strength
 * \{ */

static wmOperatorStatus edbm_mod_weighted_strength_exec(bContext *C, wmOperator *op)
{
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  const Vector<Object *> objects = BKE_view_layer_array_from_objects_in_edit_mode_unique_data(
      *bmain, scene, view_layer, CTX_wm_view3d(C));

  for (Object *obedit : objects) {
    BMEditMesh *em = BKE_editmesh_from_object(obedit);
    BMesh *bm = em->bm;
    BMFace *f;
    BMIter fiter;
    const int face_strength = RNA_enum_get(op->ptr, "face_strength");
    const bool set = RNA_boolean_get(op->ptr, "set");

    BM_select_history_clear(bm);

    const char *layer_id = MOD_WEIGHTEDNORMALS_FACEWEIGHT_CDLAYER_ID;
    int cd_prop_int_index = CustomData_get_named_layer_index(&bm->pdata, CD_PROP_INT32, layer_id);
    if (cd_prop_int_index == -1) {
      BM_data_layer_add_named(bm, &bm->pdata, CD_PROP_INT32, layer_id);
      cd_prop_int_index = CustomData_get_named_layer_index(&bm->pdata, CD_PROP_INT32, layer_id);
    }
    cd_prop_int_index -= CustomData_get_layer_index(&bm->pdata, CD_PROP_INT32);
    const int cd_prop_int_offset = CustomData_get_n_offset(
        &bm->pdata, CD_PROP_INT32, cd_prop_int_index);

    BM_mesh_elem_index_ensure(bm, BM_FACE);

    if (set) {
      BM_ITER_MESH (f, &fiter, bm, BM_FACES_OF_MESH) {
        if (BM_elem_flag_test(f, BM_ELEM_SELECT)) {
          int *strength = static_cast<int *>(BM_ELEM_CD_GET_VOID_P(f, cd_prop_int_offset));
          *strength = face_strength;
        }
      }
    }
    else {
      BM_ITER_MESH (f, &fiter, bm, BM_FACES_OF_MESH) {
        if (BM_elem_flag_test(f, BM_ELEM_HIDDEN)) {
          continue;
        }
        const int *strength = static_cast<int *>(BM_ELEM_CD_GET_VOID_P(f, cd_prop_int_offset));
        BM_face_select_set(bm, f, *strength == face_strength);
      }
    }

    EDBMUpdate_Params params{};
    params.calc_looptris = false;
    params.calc_normals = false;
    params.is_destructive = false;
    EDBM_update(id_cast<Mesh *>(obedit->data), &params);
  }

  return OPERATOR_FINISHED;
}

static const EnumPropertyItem prop_mesh_face_strength_types[] = {
    {FACE_STRENGTH_WEAK, "WEAK", 0, "Weak", ""},
    {FACE_STRENGTH_MEDIUM, "MEDIUM", 0, "Medium", ""},
    {FACE_STRENGTH_STRONG, "STRONG", 0, "Strong", ""},
    {0, nullptr, 0, nullptr, nullptr},
};

void MESH_OT_mod_weighted_strength(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Face Normals Strength";
  ot->description = "Set/Get strength of face (used in Weighted Normal modifier)";
  ot->idname = "MESH_OT_mod_weighted_strength";

  /* API callbacks. */
  ot->exec = edbm_mod_weighted_strength_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  ot->prop = RNA_def_boolean(ot->srna, "set", false, "Set Value", "Set value of faces");

  ot->prop = RNA_def_enum(
      ot->srna,
      "face_strength",
      prop_mesh_face_strength_types,
      FACE_STRENGTH_MEDIUM,
      "Face Strength",
      "Strength to use for assigning or selecting face influence for weighted normal modifier");
}

void MESH_OT_flip_quad_tessellation(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Flip Quad Tessellation";
  ot->description = "Flips the tessellation of selected quads";
  ot->idname = "MESH_OT_flip_quad_tessellation";

  ot->exec = edbm_flip_quad_tessellation_exec;
  ot->poll = ED_operator_editmesh;

  /* flags */
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

/** \} */

}  // namespace blender
