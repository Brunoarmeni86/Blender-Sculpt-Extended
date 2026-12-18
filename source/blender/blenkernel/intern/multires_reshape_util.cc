/* SPDX-FileCopyrightText: 2020 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 */

#include "multires_reshape.hh"
#include "multires_subdivide_flag_policy.hh"
#include "BKE_multires_mask_address.hh"
#include "BKE_multires_reconstruction_audit.hh"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>

#include <cmath>

#include "MEM_guardedalloc.h"

#include "DNA_key_types.h"
#include "DNA_mesh_types.h"
#include "DNA_meshdata_types.h"
#include "DNA_modifier_types.h"
#include "DNA_object_types.h"

#include "BLI_math_matrix.h"
#include "BLI_math_matrix.hh"
#include "BLI_math_vector.h"
#include "BLI_task.h"

#include "BKE_attribute.hh"
#include "BKE_customdata.hh"
#include "BKE_mesh_runtime.hh"
#include "BKE_multires.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_ccg.hh"
#include "BKE_subdiv_eval.hh"

#include "DEG_depsgraph_query.hh"

namespace blender {

/* -------------------------------------------------------------------- */
/** \name Construct/destruct reshape context
 * \{ */

bke::subdiv::Subdiv *multires_reshape_create_subdiv(Depsgraph *depsgraph,
                                                    /*const*/ Object *object,
                                                    const MultiresModifierData *mmd)
{
  using namespace blender::bke;
  Mesh *base_mesh;

  if (depsgraph != nullptr) {
    Scene *scene_eval = DEG_get_evaluated_scene(depsgraph);
    Object *object_eval = DEG_get_evaluated(depsgraph, object);
    base_mesh = mesh_get_eval_deform(depsgraph, scene_eval, object_eval, &CD_MASK_BAREMESH);
  }
  else {
    base_mesh = id_cast<Mesh *>(object->data);
  }

  subdiv::Settings subdiv_settings;
  BKE_multires_subdiv_settings_init(&subdiv_settings, mmd);
  std::unique_ptr<subdiv::Subdiv, decltype(&subdiv::free)> subdiv(
      subdiv::new_from_mesh(&subdiv_settings, base_mesh), subdiv::free);
  if (!subdiv || !subdiv::eval_begin_from_mesh(subdiv.get(), base_mesh,
                                                subdiv::SUBDIV_EVALUATOR_TYPE_CPU)) {
    return nullptr;
  }
  return subdiv.release();
}

static void context_zero(MultiresReshapeContext *reshape_context)
{
  *reshape_context = {};
}

static void context_init_lookup(MultiresReshapeContext *reshape_context)
{
  const OffsetIndices faces = reshape_context->base_faces;

  reshape_context->face_start_grid_index.reinitialize(faces.size());
  int num_grids = 0;
  int num_ptex_faces = 0;
  for (const int face_index : faces.index_range()) {
    const int num_corners = faces[face_index].size();
    reshape_context->face_start_grid_index[face_index] = num_grids;
    num_grids += num_corners;
    num_ptex_faces += (num_corners == 4) ? 1 : num_corners;
  }

  reshape_context->grid_to_face_index.reinitialize(num_grids);
  reshape_context->ptex_start_grid_index.reinitialize(num_ptex_faces);
  for (int face_index = 0, grid_index = 0, ptex_index = 0; face_index < faces.size(); ++face_index)
  {
    const int num_corners = faces[face_index].size();
    const int num_face_ptex_faces = (num_corners == 4) ? 1 : num_corners;
    for (int i = 0; i < num_face_ptex_faces; ++i) {
      reshape_context->ptex_start_grid_index[ptex_index + i] = grid_index + i;
    }
    for (int corner = 0; corner < num_corners; ++corner, ++grid_index) {
      reshape_context->grid_to_face_index[grid_index] = face_index;
    }
    ptex_index += num_face_ptex_faces;
  }

  /* Store number of grids, which will be used for sanity checks. */
  reshape_context->num_grids = num_grids;
}

static void context_init_grid_pointers(MultiresReshapeContext *reshape_context)
{
  Mesh *base_mesh = reshape_context->base_mesh;
  reshape_context->mdisps = static_cast<MDisps *>(
      CustomData_get_layer_for_write(&base_mesh->corner_data, CD_MDISPS, base_mesh->corners_num));
  if (!reshape_context->preserve_paint_mask) {
    reshape_context->grid_paint_masks = static_cast<GridPaintMask *>(CustomData_get_layer_for_write(
        &base_mesh->corner_data, CD_GRID_PAINT_MASK, base_mesh->corners_num));
  }
}

static void context_init_common(MultiresReshapeContext *reshape_context)
{
  BLI_assert(reshape_context->subdiv != nullptr);
  BLI_assert(reshape_context->base_mesh != nullptr);

  reshape_context->face_ptex_offset = bke::subdiv::face_ptex_offset_get(reshape_context->subdiv);

  context_init_lookup(reshape_context);
  context_init_grid_pointers(reshape_context);
}

static bool context_is_valid(MultiresReshapeContext *reshape_context)
{
  if (reshape_context->mdisps == nullptr) {
    /* Multi-resolution displacement has been removed before current changes were applies. */
    return false;
  }
  return true;
}

static bool context_verify_or_free(MultiresReshapeContext *reshape_context)
{
  const bool is_valid = context_is_valid(reshape_context);
  if (!is_valid) {
    multires_reshape_context_free(reshape_context);
  }
  return is_valid;
}

bool multires_reshape_context_create_from_base_mesh(MultiresReshapeContext *reshape_context,
                                                    Depsgraph *depsgraph,
                                                    Object *object,
                                                    MultiresModifierData *mmd)
{
  context_zero(reshape_context);

  const bool use_render_params = false;
  Scene *scene_eval = DEG_get_evaluated_scene(depsgraph);
  Mesh *base_mesh = id_cast<Mesh *>(object->data);

  reshape_context->depsgraph = depsgraph;
  reshape_context->object = object;
  reshape_context->mmd = mmd;

  reshape_context->base_mesh = base_mesh;
  reshape_context->base_positions = base_mesh->vert_positions();
  reshape_context->base_edges = base_mesh->edges();
  reshape_context->base_faces = base_mesh->faces();
  reshape_context->base_corner_verts = base_mesh->corner_verts();
  reshape_context->base_corner_edges = base_mesh->corner_edges();

  std::unique_ptr<bke::subdiv::Subdiv, decltype(&bke::subdiv::free)> subdiv_owner(
      multires_reshape_create_subdiv(nullptr, object, mmd), bke::subdiv::free);
  if (!subdiv_owner) {
    return false;
  }
  reshape_context->subdiv = subdiv_owner.get();
  reshape_context->need_free_subdiv = false;

  reshape_context->reshape.level = multires_get_level(
      scene_eval, object, mmd, use_render_params, true);
  reshape_context->reshape.grid_size = bke::subdiv::grid_size_from_level(
      reshape_context->reshape.level);

  reshape_context->top.level = mmd->totlvl;
  reshape_context->top.grid_size = bke::subdiv::grid_size_from_level(reshape_context->top.level);

  context_init_common(reshape_context);

  if (!context_verify_or_free(reshape_context)) { return false; }
  reshape_context->subdiv = subdiv_owner.release();
  reshape_context->need_free_subdiv = true;
  return true;
}

bool multires_reshape_context_create_from_object(MultiresReshapeContext *reshape_context,
                                                 Depsgraph *depsgraph,
                                                 Object *object,
                                                 MultiresModifierData *mmd)
{
  using namespace blender::bke;
  context_zero(reshape_context);

  const bool use_render_params = false;
  Scene *scene_eval = DEG_get_evaluated_scene(depsgraph);
  Mesh *base_mesh = id_cast<Mesh *>(object->data);

  reshape_context->depsgraph = depsgraph;
  reshape_context->object = object;
  reshape_context->mmd = mmd;

  reshape_context->base_mesh = base_mesh;
  reshape_context->base_positions = base_mesh->vert_positions();
  /* TODO: The following check can be replaced by ShapeKeyData struct member `basis_key_active`
   * found in `sculpt_intern.hh`.*/
  if (base_mesh->key && object->shapenr > 0) {
    KeyBlock *kb = base_mesh->key->refkey;
    reshape_context->basis_shape_key = kb;
  }
  reshape_context->base_edges = base_mesh->edges();
  reshape_context->base_faces = base_mesh->faces();
  reshape_context->base_corner_verts = base_mesh->corner_verts();
  reshape_context->base_corner_edges = base_mesh->corner_edges();

  std::unique_ptr<bke::subdiv::Subdiv, decltype(&bke::subdiv::free)> subdiv_owner(
      multires_reshape_create_subdiv(depsgraph, object, mmd), bke::subdiv::free);
  if (!subdiv_owner) {
    return false;
  }
  reshape_context->subdiv = subdiv_owner.get();
  reshape_context->need_free_subdiv = false;

  reshape_context->reshape.level = multires_get_level(
      scene_eval, object, mmd, use_render_params, true);
  reshape_context->reshape.grid_size = subdiv::grid_size_from_level(
      reshape_context->reshape.level);

  reshape_context->top.level = mmd->totlvl;
  reshape_context->top.grid_size = subdiv::grid_size_from_level(reshape_context->top.level);

  const bke::AttributeAccessor attributes = base_mesh->attributes();
  reshape_context->cd_vert_crease = *attributes.lookup<float>("crease_vert", AttrDomain::Point);
  reshape_context->cd_edge_crease = *attributes.lookup<float>("crease_edge", AttrDomain::Edge);

  context_init_common(reshape_context);

  if (!context_verify_or_free(reshape_context)) { return false; }
  reshape_context->subdiv = subdiv_owner.release();
  reshape_context->need_free_subdiv = true;
  return true;
}

bool multires_reshape_context_create_from_ccg(MultiresReshapeContext *reshape_context,
                                              SubdivCCG *subdiv_ccg,
                                              Mesh *base_mesh,
                                              int top_level)
{
  context_zero(reshape_context);

  reshape_context->base_mesh = base_mesh;
  reshape_context->base_positions = base_mesh->vert_positions();
  reshape_context->base_edges = base_mesh->edges();
  reshape_context->base_faces = base_mesh->faces();
  reshape_context->base_corner_verts = base_mesh->corner_verts();
  reshape_context->base_corner_edges = base_mesh->corner_edges();

  reshape_context->subdiv = subdiv_ccg->subdiv;
  reshape_context->need_free_subdiv = false;

  reshape_context->reshape.level = subdiv_ccg->level;
  reshape_context->reshape.grid_size = bke::subdiv::grid_size_from_level(
      reshape_context->reshape.level);

  reshape_context->top.level = top_level;
  reshape_context->top.grid_size = bke::subdiv::grid_size_from_level(reshape_context->top.level);

  /* Mask authority is independent of geometry and is never writable merely
   * because its stored level differs from the current geometric top level. */
  reshape_context->preserve_paint_mask = !subdiv_ccg->dirty.masks;
  context_init_common(reshape_context);

  return context_verify_or_free(reshape_context);
}

bool multires_reshape_context_create_from_ccg_evaluation(
    MultiresReshapeContext *reshape_context,
    SubdivCCG *subdiv_ccg,
    Mesh *base_mesh,
    int top_level)
{
  context_zero(reshape_context);
  if (subdiv_ccg == nullptr || subdiv_ccg->subdiv == nullptr || base_mesh == nullptr) {
    return false;
  }

  reshape_context->base_mesh = base_mesh;
  reshape_context->base_positions = base_mesh->vert_positions();
  reshape_context->base_edges = base_mesh->edges();
  reshape_context->base_faces = base_mesh->faces();
  reshape_context->base_corner_verts = base_mesh->corner_verts();
  reshape_context->base_corner_edges = base_mesh->corner_edges();
  reshape_context->subdiv = subdiv_ccg->subdiv;
  reshape_context->need_free_subdiv = false;
  reshape_context->reshape.level = subdiv_ccg->level;
  reshape_context->reshape.grid_size = bke::subdiv::grid_size_from_level(subdiv_ccg->level);
  reshape_context->top.level = top_level;
  reshape_context->top.grid_size = bke::subdiv::grid_size_from_level(top_level);

  /* The local V4 solver only evaluates the base limit surface, tangents and PTex mapping.
   * Avoid CustomData_get_layer_for_write(): it triggers expensive copy-on-write of
   * CD_MDISPS/CD_GRID_PAINT_MASK although this context never writes either layer. */
  reshape_context->face_ptex_offset = bke::subdiv::face_ptex_offset_get(reshape_context->subdiv);
  context_init_lookup(reshape_context);

  return reshape_context->num_grids == base_mesh->corners_num;
}

bool multires_reshape_context_create_from_modifier(MultiresReshapeContext *reshape_context,
                                                   Object *object,
                                                   MultiresModifierData *mmd,
                                                   int top_level)
{
  std::unique_ptr<bke::subdiv::Subdiv, decltype(&bke::subdiv::free)> subdiv(
      multires_reshape_create_subdiv(nullptr, object, mmd), bke::subdiv::free);
  if (!subdiv) {
    context_zero(reshape_context);
    return false;
  }

  const bool result = multires_reshape_context_create_from_subdiv(
      reshape_context, object, mmd, subdiv.get(), top_level);

  if (!result) {
    /* The borrowed-context factory does not own this evaluator on failure. */
    reshape_context->subdiv = nullptr;
    return false;
  }
  reshape_context->subdiv = subdiv.release();
  reshape_context->need_free_subdiv = true;
  return true;
}

bool multires_reshape_context_create_from_subdiv(MultiresReshapeContext *reshape_context,
                                                 Object *object,
                                                 MultiresModifierData *mmd,
                                                 bke::subdiv::Subdiv *subdiv,
                                                 int top_level)
{
  using namespace blender::bke;
  context_zero(reshape_context);

  Mesh *base_mesh = id_cast<Mesh *>(object->data);

  reshape_context->mmd = mmd;
  reshape_context->base_mesh = base_mesh;
  reshape_context->base_positions = base_mesh->vert_positions();
  reshape_context->base_edges = base_mesh->edges();
  reshape_context->base_faces = base_mesh->faces();
  reshape_context->base_corner_verts = base_mesh->corner_verts();
  reshape_context->base_corner_edges = base_mesh->corner_edges();

  const bke::AttributeAccessor attributes = base_mesh->attributes();
  reshape_context->cd_vert_crease = *attributes.lookup<float>("crease_vert", AttrDomain::Point);

  reshape_context->subdiv = subdiv;
  reshape_context->need_free_subdiv = false;

  reshape_context->reshape.level = mmd->totlvl;
  reshape_context->reshape.grid_size = subdiv::grid_size_from_level(
      reshape_context->reshape.level);

  reshape_context->top.level = top_level;
  reshape_context->top.grid_size = subdiv::grid_size_from_level(reshape_context->top.level);

  context_init_common(reshape_context);

  return context_verify_or_free(reshape_context);
}

void multires_reshape_free_original_grids(MultiresReshapeContext *reshape_context)
{
  MDisps *orig_mdisps = reshape_context->orig.mdisps;
  GridPaintMask *orig_grid_paint_masks = reshape_context->orig.grid_paint_masks;

  if (orig_mdisps == nullptr && orig_grid_paint_masks == nullptr) {
    return;
  }

  const int num_grids = reshape_context->num_grids;
  for (int grid_index = 0; grid_index < num_grids; grid_index++) {
    if (orig_mdisps != nullptr) {
      MDisps *orig_grid = &orig_mdisps[grid_index];
      MEM_SAFE_DELETE(orig_grid->disps);
    }
    if (orig_grid_paint_masks != nullptr) {
      GridPaintMask *orig_paint_mask_grid = &orig_grid_paint_masks[grid_index];
      MEM_SAFE_DELETE(orig_paint_mask_grid->data);
    }
  }

  MEM_SAFE_DELETE(orig_mdisps);
  MEM_SAFE_DELETE(orig_grid_paint_masks);

  reshape_context->orig.mdisps = nullptr;
  reshape_context->orig.grid_paint_masks = nullptr;
}

void multires_reshape_context_free(MultiresReshapeContext *reshape_context)
{
  if (reshape_context->need_free_subdiv) {
    bke::subdiv::free(reshape_context->subdiv);
  }

  multires_reshape_free_original_grids(reshape_context);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Helper accessors
 * \{ */

int multires_reshape_grid_to_face_index(const MultiresReshapeContext *reshape_context,
                                        int grid_index)
{
  BLI_assert(grid_index >= 0);
  BLI_assert(grid_index < reshape_context->num_grids);

  /* TODO(sergey): Optimization: when SubdivCCG is known we can calculate face index using
   * SubdivCCG::grid_faces and SubdivCCG::faces, saving memory used by grid_to_face_index. */

  return reshape_context->grid_to_face_index[grid_index];
}

int multires_reshape_grid_to_corner(const MultiresReshapeContext *reshape_context, int grid_index)
{
  BLI_assert(grid_index >= 0);
  BLI_assert(grid_index < reshape_context->num_grids);

  /* TODO(sergey): Optimization: when SubdivCCG is known we can calculate face index using
   * SubdivCCG::grid_faces and SubdivCCG::faces, saving memory used by grid_to_face_index. */

  const int face_index = multires_reshape_grid_to_face_index(reshape_context, grid_index);
  return grid_index - reshape_context->face_start_grid_index[face_index];
}

bool multires_reshape_is_quad_face(const MultiresReshapeContext *reshape_context, int face_index)
{
  return reshape_context->base_faces[face_index].size() == 4;
}

int multires_reshape_grid_to_ptex_index(const MultiresReshapeContext *reshape_context,
                                        int grid_index)
{
  const int face_index = multires_reshape_grid_to_face_index(reshape_context, grid_index);
  const int corner = multires_reshape_grid_to_corner(reshape_context, grid_index);
  const bool is_quad = multires_reshape_is_quad_face(reshape_context, face_index);
  return reshape_context->face_ptex_offset[face_index] + (is_quad ? 0 : corner);
}

PTexCoord multires_reshape_grid_coord_to_ptex(const MultiresReshapeContext *reshape_context,
                                              const GridCoord *grid_coord)
{
  PTexCoord ptex_coord;

  ptex_coord.ptex_face_index = multires_reshape_grid_to_ptex_index(reshape_context,
                                                                   grid_coord->grid_index);

  float corner_u, corner_v;
  bke::subdiv::grid_uv_to_ptex_face_uv(grid_coord->u, grid_coord->v, &corner_u, &corner_v);

  const int face_index = multires_reshape_grid_to_face_index(reshape_context,
                                                             grid_coord->grid_index);
  const int corner = multires_reshape_grid_to_corner(reshape_context, grid_coord->grid_index);
  if (multires_reshape_is_quad_face(reshape_context, face_index)) {
    float grid_u, grid_v;
    bke::subdiv::ptex_face_uv_to_grid_uv(corner_u, corner_v, &grid_u, &grid_v);
    bke::subdiv::rotate_grid_to_quad(corner, grid_u, grid_v, &ptex_coord.u, &ptex_coord.v);
  }
  else {
    ptex_coord.u = corner_u;
    ptex_coord.v = corner_v;
  }

  return ptex_coord;
}

GridCoord multires_reshape_ptex_coord_to_grid(const MultiresReshapeContext *reshape_context,
                                              const PTexCoord *ptex_coord)
{
  GridCoord grid_coord;

  const int start_grid_index = reshape_context->ptex_start_grid_index[ptex_coord->ptex_face_index];
  const int face_index = reshape_context->grid_to_face_index[start_grid_index];

  int corner_delta;
  if (multires_reshape_is_quad_face(reshape_context, face_index)) {
    corner_delta = bke::subdiv::rotate_quad_to_corner(
        ptex_coord->u, ptex_coord->v, &grid_coord.u, &grid_coord.v);
  }
  else {
    corner_delta = 0;
    grid_coord.u = ptex_coord->u;
    grid_coord.v = ptex_coord->v;
  }
  grid_coord.grid_index = start_grid_index + corner_delta;

  bke::subdiv::ptex_face_uv_to_grid_uv(grid_coord.u, grid_coord.v, &grid_coord.u, &grid_coord.v);

  return grid_coord;
}

void multires_reshape_tangent_matrix_for_corner(const MultiresReshapeContext *reshape_context,
                                                const int face_index,
                                                const int corner,
                                                const float3 &dPdu,
                                                const float3 &dPdv,
                                                float3x3 &r_tangent_matrix)
{
  /* For a quad faces we would need to flip the tangent, since they will use
   * use different coordinates within displacement grid compared to the ptex face. */
  const bool is_quad = multires_reshape_is_quad_face(reshape_context, face_index);
  const int tangent_corner = is_quad ? corner : 0;
  BKE_multires_construct_tangent_matrix(r_tangent_matrix, dPdu, dPdv, tangent_corner);
}

ReshapeGridElement multires_reshape_grid_element_for_grid_coord(
    const MultiresReshapeContext *reshape_context, const GridCoord *grid_coord)
{
  ReshapeGridElement grid_element = {nullptr, nullptr};

  const int grid_size = reshape_context->top.grid_size;
  const int grid_x = lround(grid_coord->u * (grid_size - 1));
  const int grid_y = lround(grid_coord->v * (grid_size - 1));
  const int grid_element_index = grid_y * grid_size + grid_x;

  if (reshape_context->mdisps != nullptr) {
    MDisps *displacement_grid = &reshape_context->mdisps[grid_coord->grid_index];
    grid_element.displacement = reinterpret_cast<float3 *>(
        displacement_grid->disps[grid_element_index]);
  }

  if (!reshape_context->preserve_paint_mask && reshape_context->grid_paint_masks != nullptr) {
    GridPaintMask *grid_paint_mask = &reshape_context->grid_paint_masks[grid_coord->grid_index];
    /* Mixed-resolution masks have their own publication path. Never write
     * just a subset of a finer lattice through the geometry traversal, and
     * never alias different geometry samples to a lower-resolution mask. */
    if (grid_paint_mask->data && grid_paint_mask->level == reshape_context->top.level) {
      const int index = bke::multires_journal::mask_sample_index(
          grid_paint_mask->level, grid_coord->u, grid_coord->v);
      if (index >= 0) {
        grid_element.mask = &grid_paint_mask->data[index];
      }
    }
  }

  return grid_element;
}

ReshapeGridElement multires_reshape_grid_element_for_ptex_coord(
    const MultiresReshapeContext *reshape_context, const PTexCoord *ptex_coord)
{
  GridCoord grid_coord = multires_reshape_ptex_coord_to_grid(reshape_context, ptex_coord);
  return multires_reshape_grid_element_for_grid_coord(reshape_context, &grid_coord);
}

ReshapeConstGridElement multires_reshape_orig_grid_element_for_grid_coord(
    const MultiresReshapeContext *reshape_context, const GridCoord *grid_coord)
{
  ReshapeConstGridElement grid_element = {{0.0f, 0.0f, 0.0f}, 0.0f};

  const MDisps *mdisps = reshape_context->orig.mdisps;
  if (mdisps != nullptr) {
    const MDisps *displacement_grid = &mdisps[grid_coord->grid_index];
    if (displacement_grid->disps != nullptr) {
      const int grid_size = bke::subdiv::grid_size_from_level(displacement_grid->level);
      const int grid_x = lround(grid_coord->u * (grid_size - 1));
      const int grid_y = lround(grid_coord->v * (grid_size - 1));
      const int grid_element_index = grid_y * grid_size + grid_x;
      grid_element.displacement = displacement_grid->disps[grid_element_index];
    }
  }

  const GridPaintMask *grid_paint_masks = reshape_context->orig.grid_paint_masks;
  if (grid_paint_masks != nullptr) {
    const GridPaintMask *paint_mask_grid = &grid_paint_masks[grid_coord->grid_index];
    if (paint_mask_grid->data != nullptr) {
      const int index = bke::multires_journal::mask_sample_index(
          paint_mask_grid->level, grid_coord->u, grid_coord->v);
      if (index >= 0) {
        grid_element.mask = paint_mask_grid->data[index];
      }
    }
  }

  return grid_element;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Sample limit surface of the base mesh
 * \{ */

static void reshape_evaluate_grid_frame(const MultiresReshapeContext *reshape_context,
                                        const int ptex_face_index,
                                        const bool is_quad,
                                        const int corner,
                                        const float u,
                                        const float v,
                                        float3 &r_P,
                                        float3x3 &r_tangent_matrix)
{
  PTexCoord ptex_coord;
  ptex_coord.ptex_face_index = ptex_face_index;
  if (is_quad) {
    bke::subdiv::rotate_grid_to_quad(corner, u, v, &ptex_coord.u, &ptex_coord.v);
  }
  else {
    bke::subdiv::grid_uv_to_ptex_face_uv(u, v, &ptex_coord.u, &ptex_coord.v);
  }
  float3 dPdu;
  float3 dPdv;
  bke::subdiv::eval_limit_point_and_derivatives(reshape_context->subdiv,
                                                 ptex_coord.ptex_face_index,
                                                 ptex_coord.u,
                                                 ptex_coord.v,
                                                 r_P,
                                                 dPdu,
                                                 dPdv);
  const int tangent_corner = is_quad ? corner : 0;
  BKE_multires_construct_tangent_matrix(r_tangent_matrix, dPdu, dPdv, tangent_corner);
}

void multires_reshape_evaluate_base_mesh_limit_at_grid(
    const MultiresReshapeContext *reshape_context,
    const GridCoord *grid_coord,
    float3 &r_P,
    float3x3 &r_tangent_matrix)
{
  /* V4.3a: Grid metadata is invariant for all samples of a grid.
   * Avoid the generic grid->PTex path doing repeated face/corner lookups,
   * and use the same direct quad parameterization as SubdivCCG evaluation. */
  const int grid_index = grid_coord->grid_index;
  const int face_index = multires_reshape_grid_to_face_index(reshape_context, grid_index);
  const int corner = grid_index - reshape_context->face_start_grid_index[face_index];
  const bool is_quad = multires_reshape_is_quad_face(reshape_context, face_index);

  const int ptex = reshape_context->face_ptex_offset[face_index] + (is_quad ? 0 : corner);
  reshape_evaluate_grid_frame(reshape_context, ptex, is_quad, corner,
                              grid_coord->u, grid_coord->v, r_P, r_tangent_matrix);
}
/** \} */

/* -------------------------------------------------------------------- */
/** \name Custom data preparation
 * \{ */

static void allocate_displacement_grid(MDisps *displacement_grid, const int level)
{
  const int grid_size = bke::subdiv::grid_size_from_level(level);
  const int grid_area = grid_size * grid_size;
  float (*disps)[3] = MEM_new_array_zeroed<float[3]>(grid_area, "multires disps");
  if (displacement_grid->disps != nullptr) {
    MEM_delete(displacement_grid->disps);
  }
  /* TODO(sergey): Preserve data on the old level. */
  displacement_grid->disps = disps;
  displacement_grid->totdisp = grid_area;
  displacement_grid->level = level;
}

static void ensure_displacement_grid(MDisps *displacement_grid, const int level)
{
  if (displacement_grid->disps != nullptr && displacement_grid->level >= level) {
    return;
  }
  allocate_displacement_grid(displacement_grid, level);
}

static void ensure_displacement_grids(Mesh *mesh, const int grid_level)
{
  const int num_grids = mesh->corners_num;
  MDisps *mdisps = static_cast<MDisps *>(
      CustomData_get_layer_for_write(&mesh->corner_data, CD_MDISPS, mesh->corners_num));
  if (!mdisps || MEM_allocN_len(mdisps) < size_t(num_grids) * sizeof(MDisps)) {
    throw MultiresReshapeEvaluatorFailure{};
  }
  for (int grid_index = 0; grid_index < num_grids; grid_index++) {
    ensure_displacement_grid(&mdisps[grid_index], grid_level);
  }
}

static void ensure_mask_grids(Mesh *mesh, const int level)
{
  GridPaintMask *grid_paint_masks = static_cast<GridPaintMask *>(
      CustomData_get_layer_for_write(&mesh->corner_data, CD_GRID_PAINT_MASK, mesh->corners_num));
  if (grid_paint_masks == nullptr) {
    if (CustomData_has_layer(&mesh->corner_data, CD_GRID_PAINT_MASK)) {
      throw MultiresReshapeEvaluatorFailure{};
    }
    return;
  }
  const int num_grids = mesh->corners_num;
  if (MEM_allocN_len(grid_paint_masks) < size_t(num_grids) * sizeof(GridPaintMask)) {
    throw MultiresReshapeEvaluatorFailure{};
  }
  const int grid_size = bke::subdiv::grid_size_from_level(level);
  const int grid_area = grid_size * grid_size;
  for (int grid_index = 0; grid_index < num_grids; grid_index++) {
    GridPaintMask *grid_paint_mask = &grid_paint_masks[grid_index];
    if (grid_paint_mask->data && grid_paint_mask->level >= level) {
      continue;
    }
    /* Allocate before dropping the previous buffer. A failed allocation
     * must not leave the live or detached descriptor pointing to freed data. */
    float *new_data = MEM_new_array_zeroed<float>(grid_area, "gpm.data");
    if (grid_paint_mask->data) {
      MEM_delete(grid_paint_mask->data);
    }
    grid_paint_mask->data = new_data;
    grid_paint_mask->level = level;
  }
}

void multires_reshape_ensure_grids(Mesh *mesh, const int level, const bool preserve_mask)
{
  ensure_displacement_grids(mesh, level);
  if (!preserve_mask) {
    ensure_mask_grids(mesh, level);
  }
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Displacement, space conversion
 * \{ */

void multires_reshape_store_original_grids(MultiresReshapeContext *reshape_context)
{
  const MDisps *mdisps = reshape_context->mdisps;
  const GridPaintMask *grid_paint_masks = reshape_context->grid_paint_masks;

  const int num_grids = reshape_context->num_grids;
  BLI_assert(!reshape_context->orig.mdisps && !reshape_context->orig.grid_paint_masks);
  /* Zeroed directories own only successfully copied payloads. Never leave
   * borrowed live payload pointers in a partially constructed snapshot. */
  try {
    reshape_context->orig.mdisps = MEM_new_array_zeroed<MDisps>(num_grids, "reshape original grids");
    if (grid_paint_masks) {
      reshape_context->orig.grid_paint_masks =
          MEM_new_array_zeroed<GridPaintMask>(num_grids, "reshape original masks");
    }
    for (int grid_index = 0; grid_index < num_grids; grid_index++) {
      MDisps &orig = reshape_context->orig.mdisps[grid_index];
      orig = mdisps[grid_index];
      orig.disps = nullptr;
      if (mdisps[grid_index].disps) {
        orig.disps = MEM_dupalloc(mdisps[grid_index].disps);
      }
      if (grid_paint_masks) {
        GridPaintMask &mask = reshape_context->orig.grid_paint_masks[grid_index];
        mask.level = grid_paint_masks[grid_index].level;
        if (grid_paint_masks[grid_index].data) {
          mask.data = MEM_dupalloc(grid_paint_masks[grid_index].data);
        }
      }
    }
  }
  catch (...) {
    multires_reshape_free_original_grids(reshape_context);
    throw;
  }
}

using ForeachGridCoordinateCallback = void (*)(const MultiresReshapeContext *reshape_context,
                                               const GridCoord *grid_coord,
                                               void *userdata_v);

struct ForeachGridCoordinateTaskData {
  const MultiresReshapeContext *reshape_context;

  int grid_size;
  float grid_size_1_inv;

  ForeachGridCoordinateCallback callback;
  void *callback_userdata_v;
};

static void foreach_grid_face_coordinate_task(void *__restrict userdata_v,
                                              const int face_index,
                                              const TaskParallelTLS *__restrict /*tls*/)
{
  ForeachGridCoordinateTaskData *data = static_cast<ForeachGridCoordinateTaskData *>(userdata_v);

  const MultiresReshapeContext *reshape_context = data->reshape_context;

  const OffsetIndices faces = reshape_context->base_faces;
  const int grid_size = data->grid_size;
  const float grid_size_1_inv = 1.0f / (float(grid_size) - 1.0f);

  const int num_corners = faces[face_index].size();
  int grid_index = reshape_context->face_start_grid_index[face_index];
  for (int corner = 0; corner < num_corners; ++corner, ++grid_index) {
    for (int y = 0; y < grid_size; ++y) {
      const float v = float(y) * grid_size_1_inv;
      for (int x = 0; x < grid_size; ++x) {
        const float u = float(x) * grid_size_1_inv;

        GridCoord grid_coord;
        grid_coord.grid_index = grid_index;
        grid_coord.u = u;
        grid_coord.v = v;

        data->callback(data->reshape_context, &grid_coord, data->callback_userdata_v);
      }
    }
  }
}

/* Run given callback for every grid coordinate at a given level. */
static void foreach_grid_coordinate(const MultiresReshapeContext *reshape_context,
                                    const int level,
                                    ForeachGridCoordinateCallback callback,
                                    void *userdata_v)
{
  ForeachGridCoordinateTaskData data;
  data.reshape_context = reshape_context;
  data.grid_size = bke::subdiv::grid_size_from_level(level);
  data.grid_size_1_inv = 1.0f / (float(data.grid_size) - 1.0f);
  data.callback = callback;
  data.callback_userdata_v = userdata_v;

  TaskParallelSettings parallel_range_settings;
  BLI_parallel_range_settings_defaults(&parallel_range_settings);
  parallel_range_settings.min_iter_per_thread = 1;

  const Mesh *base_mesh = reshape_context->base_mesh;
  const int num_faces = base_mesh->faces_num;
  BLI_task_parallel_range(
      0, num_faces, &data, foreach_grid_face_coordinate_task, &parallel_range_settings);
}

static void object_grid_element_to_tangent_displacement(
    const MultiresReshapeContext *reshape_context,
    const GridCoord *grid_coord,
    void * /*userdata_v*/)
{
  float3 P;
  float3x3 tangent_matrix;
  multires_reshape_evaluate_base_mesh_limit_at_grid(
      reshape_context, grid_coord, P, tangent_matrix);

  const float3x3 inv_tangent_matrix = math::invert(tangent_matrix);

  ReshapeGridElement grid_element = multires_reshape_grid_element_for_grid_coord(reshape_context,
                                                                                 grid_coord);

  float3 D = *grid_element.displacement - P;

  float3 tangent_D = math::transform_direction(inv_tangent_matrix, D);

  *grid_element.displacement = tangent_D;
}

/* Same face scheduling and scalar evaluator as the legacy traversal.
 * Resolve PTex/grid metadata once per grid and use the exact integer lattice.
 * Only the disposable equal-level caller may request this route. */
namespace global_frame = bke::multires_global_frame_v01;

struct DisposableTangentTask {
  const MultiresReshapeContext &context;
  global_frame::Cache *build = nullptr;
  const global_frame::Cache *compare = nullptr;
  std::atomic<size_t> mismatches{0};
  std::atomic<size_t> nonfinite{0};
};

template<bool Shadow>
static void reshape_disposable_tangent_face(void *__restrict userdata,
                                            const int face,
                                            const TaskParallelTLS *__restrict /*tls*/)
{
  auto &task = *static_cast<DisposableTangentTask *>(userdata);
  const auto &r = task.context;
  const int side = r.top.grid_size;
  const float inv = 1.0f / (float(side) - 1.0f);
  const int corners = r.base_faces[face].size();
  const bool quad = multires_reshape_is_quad_face(&r, face);
  const int first = r.face_start_grid_index[face];
  for (int corner = 0; corner < corners; ++corner) {
    MDisps &grid = r.mdisps[first + corner];
    const int ptex = r.face_ptex_offset[face] + (quad ? 0 : corner);
    for (int y = 0; y < side; ++y) {
      const float v = float(y) * inv;
      for (int x = 0; x < side; ++x) {
        const float u = float(x) * inv;
        float3 P;
        float3x3 tangent_matrix;
        reshape_evaluate_grid_frame(&r, ptex, quad, corner, u, v, P, tangent_matrix);
        const float3x3 inv_tangent_matrix = math::invert(tangent_matrix);
        if constexpr (Shadow) {
          const size_t g = size_t(first + corner);
          const global_frame::Cache *shadow = task.build ? task.build : task.compare;
          if (shadow && g < shadow->covered) {
            global_frame::Frame frame;
            for (int i = 0; i < 3; ++i) {
              frame[i] = P[i];
              for (int j = 0; j < 3; ++j) {
                frame[3 + i * 3 + j] = inv_tangent_matrix[i][j];
              }
            }
            const size_t sample = size_t(y) * side + x;
            if (!std::all_of(frame.begin(), frame.end(), [](float v) { return std::isfinite(v); })) {
              task.nonfinite.fetch_add(1, std::memory_order_relaxed);
            }
            if (task.build) {
              task.build->frame(g, sample) = frame;
            }
            else if (std::memcmp(frame.data(), task.compare->frame(g, sample).data(),
                                 frame.size() * sizeof(float)) != 0) {
              task.mismatches.fetch_add(1, std::memory_order_relaxed);
            }
          }
        }
        float3 &position = *reinterpret_cast<float3 *>(grid.disps[y * side + x]);
        const float3 D = position - P;
        const float3 tangent_D = math::transform_direction(inv_tangent_matrix, D);
        position = tangent_D;
      }
    }
  }
}

static void run_disposable_tangent(DisposableTangentTask &task)
{
  TaskParallelSettings settings;
  BLI_parallel_range_settings_defaults(&settings);
  settings.min_iter_per_thread = 1;
  BLI_task_parallel_range(0, task.context.base_mesh->faces_num, &task,
                          task.build || task.compare ? reshape_disposable_tangent_face<true> :
                                                       reshape_disposable_tangent_face<false>,
                          &settings);
}

void multires_reshape_disposable_tangent(const MultiresReshapeContext *reshape_context)
{
  DisposableTangentTask task{*reshape_context};
  run_disposable_tangent(task);
}

/* Exact ordered mapping for every retained grid. No hash-only identity.
 * The live numeric descriptor and its revision cover the evaluator inputs. */
static global_frame::GridIdentity global_frame_grid_identity(const MultiresReshapeContext &r,
                                                             const int grid)
{
  const int face = r.grid_to_face_index[grid];
  const int corner = grid - r.face_start_grid_index[face];
  const bool quad = multires_reshape_is_quad_face(&r, face);
  return {r.face_ptex_offset[face] + (quad ? 0 : corner), corner,
          r.base_corner_verts[grid], quad};
}

void multires_reshape_global_frame_shadow_v01(const MultiresReshapeContext *reshape_context)
{
  const auto &r = *reshape_context;
  auto &owner = *r.subdiv;
  DisposableTangentTask task{r};
  const global_frame::Key key{&owner, owner.evaluator, owner.global_frame_revision.epoch,
                              r.top.level, r.top.grid_size, r.num_grids};
  std::shared_ptr<global_frame::Cache> candidate;
  auto previous = owner.global_frame_shadow;
  /* V02 shares the exact V01 allocation; release its lease before replacement. */
  auto previous_binding = std::move(owner.global_frame_binding_v02);
  bool binding_match = false;
  if (!owner.global_frame_revision.ready || !owner.evaluator || r.need_free_subdiv ||
      r.detached_subdivision_v01 || r.top.level != r.reshape.level ||
      r.base_corner_verts.size() != r.num_grids || r.grid_to_face_index.size() != r.num_grids)
  {
    previous.reset();
    owner.global_frame_shadow.reset();
  }
  else {
    bool match = previous && previous->key == key;
    if (match) {
      for (size_t g = 0; g < previous->covered; ++g) {
        if (!(previous->identity(g) == global_frame_grid_identity(r, int(g)))) {
          match = false;
          break;
        }
      }
    }
    if (match) {
      task.compare = previous.get();
      binding_match = previous_binding && owner.global_geometry_identity_v02 &&
                      owner.global_cage_snapshot_v02 &&
                      previous_binding->matches_inputs(*owner.global_geometry_identity_v02,
                                                       *owner.global_cage_snapshot_v02, *previous);
    }
    else {
      previous_binding.reset();
      owner.global_frame_shadow.reset();
      previous.reset();
      try {
        candidate = global_frame::Cache::create(key);
        if (candidate) {
          for (size_t g = 0; g < candidate->covered; ++g) {
            candidate->identity(g) = global_frame_grid_identity(r, int(g));
          }
          task.build = candidate.get();
        }
      }
      catch (const std::bad_alloc &) {
        candidate.reset();
      }
    }
  }

  /* Same parallel task and same native arithmetic on every path. Shadow
   * storage is never read for the published displacement. */
  run_disposable_tangent(task);
  const size_t mismatches = task.mismatches.load(std::memory_order_relaxed);
  const size_t nonfinite = task.nonfinite.load(std::memory_order_relaxed);
  const bool valid = !mismatches && !nonfinite && owner.global_frame_revision.ready &&
                     owner.global_frame_revision.epoch == key.epoch &&
                     owner.evaluator == key.evaluator;
  const auto *examined = task.build ? task.build : task.compare;
  if (!valid) {
    owner.global_frame_shadow.reset();
  }
  else if (candidate) {
    owner.global_frame_shadow = candidate;
  }
  if (valid && binding_match && task.compare) {
    owner.global_frame_binding_v02 = std::move(previous_binding);
  }
  else if (valid && examined && owner.global_frame_shadow &&
      owner.global_geometry_identity_v02 && owner.global_cage_snapshot_v02) {
    owner.global_frame_binding_v02 = bke::multires_global_frame_v02::FrameBinding::create(
        owner.global_geometry_identity_v02, owner.global_cage_snapshot_v02,
        owner.global_frame_shadow, key.level, size_t(key.side), size_t(key.grids));
  }
  previous_binding.reset();
  std::printf("[R08_GLOBAL_FRAME_V02] state=%s compared=%d mismatches=%zu reserved=%zu authority=0\n",
              owner.global_frame_binding_v02 ? "BOUND" : "UNBOUND",
              int(binding_match && task.compare), binding_match ? mismatches : size_t(0),
              global_frame::reserved_bytes.load(std::memory_order_relaxed));
  std::printf("[R08_GLOBAL_FRAME_V01] state=%s epoch=%llu grids=%zu samples=%zu "
              "bytes=%zu mismatches=%zu nonfinite=%zu authority=0\n",
              !examined ? "BYPASS" : (!valid ? "REJECT" : (task.build ? "BUILD" : "HIT")),
              static_cast<unsigned long long>(key.epoch),
              examined ? examined->covered : 0,
              examined ? examined->covered * examined->area() : 0,
              examined ? examined->bytes() : 0, mismatches, nonfinite);
}

void multires_reshape_object_grids_to_tangent_displacement(
    const MultiresReshapeContext *reshape_context)
{
  /* V09: use the already existing direct-lattice tangent kernel only for
   * validated detached full-grid subdivision. No mask writes, no new
   * evaluator scheduling, and no alteration of tangent arithmetic. */
  const auto &r = *reshape_context;
  if (r.detached_subdivision_v01 && !r.regional_active_v03 &&
      bke::multires_subdivide_policy::environment_flag_enabled(
          "BLENDER_SCULPT_SUBDIVIDE_DIRECT_TANGENT_V09") &&
      r.top.level == r.reshape.level + 1 &&
      r.top.level >= 1 && r.top.level <= 13 &&
      r.top.grid_size == bke::subdiv::grid_size_from_level(r.top.level) &&
      r.num_grids > 0 && r.base_mesh && r.num_grids == r.base_mesh->corners_num &&
      r.mdisps && MEM_allocN_len(r.mdisps) >= size_t(r.num_grids) * sizeof(MDisps)) {
    const int64_t area = int64_t(r.top.grid_size) * r.top.grid_size;
    bool valid = true;
    for (int g = 0; g < r.num_grids; ++g) {
      const MDisps &grid = r.mdisps[g];
      if (!grid.disps || grid.level != r.top.level || grid.totdisp != area ||
          MEM_allocN_len(grid.disps) < size_t(area) * sizeof(float[3])) {
        valid = false;
        break;
      }
    }
    if (valid) {
      multires_reshape_disposable_tangent(reshape_context);
      if (bke::multires_subdivide_policy::environment_flag_enabled("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
        std::printf("[SUBDIVIDE_DIRECT_TANGENT_V09] state=ACTIVE grids=%d\n", r.num_grids);
      }
      return;
    }
  }
  foreach_grid_coordinate(reshape_context,
                          reshape_context->top.level,
                          object_grid_element_to_tangent_displacement,
                          nullptr);
}

bool multires_reshape_stage_native_grids(Mesh &mesh,
                                         SubdivCCG &ccg,
                                         const int top_level,
                                         const Span<int> grids,
                                         const MutableSpan<float3> staged)
{
  /* Deliberately conservative initial shadow scope. No persistent allocation
   * or COW access: the evaluation-only context is shared with the layer solver. */
  if (!ccg.subdiv || top_level < 1 || top_level > 13 || ccg.level != top_level ||
      ccg.grids_num <= 0 || ccg.grids_num != mesh.corners_num ||
      ccg.grid_size < 2 || ccg.grid_size != bke::subdiv::grid_size_from_level(top_level) ||
      int64_t(ccg.grid_area) != int64_t(ccg.grid_size) * ccg.grid_size ||
      ccg.positions.size() != int64_t(ccg.grids_num) * ccg.grid_area ||
      grids.is_empty() || grids.size() > ccg.grids_num ||
      staged.size() != grids.size() * int64_t(ccg.grid_area))
  {
    return false;
  }
  for (const int face : mesh.faces().index_range()) {
    if (mesh.faces()[face].size() != 4) {
      return false;
    }
  }
  const auto *mdisps = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  if (!mdisps) {
    return false;
  }
  for (int grid = 0; grid < ccg.grids_num; ++grid) {
    if (!mdisps[grid].disps || mdisps[grid].level != top_level ||
        mdisps[grid].totdisp != ccg.grid_area)
    {
      return false;
    }
  }
  BitVector<> seen(ccg.grids_num, false);
  for (const int grid : grids) {
    if (grid < 0 || grid >= ccg.grids_num || seen[grid]) {
      return false;
    }
    seen[grid].set();
  }

  MultiresReshapeContext context;
  if (!multires_reshape_context_create_from_ccg_evaluation(&context, &ccg, &mesh, top_level)) {
    return false;
  }
  const auto finite = [](const float3 &v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
  };
  const int side = ccg.grid_size;
  const float inv = 1.0f / float(side - 1);
  bool ok = true;
  /* Serial first reference: do not introduce new evaluator concurrency. */
  for (const int i : grids.index_range()) {
    const int grid = grids[i];
    for (int y = 0; y < side && ok; ++y) {
      for (int x = 0; x < side; ++x) {
        const GridCoord coord{grid, float(x) * inv, float(y) * inv};
        float3 P;
        float3x3 tangent;
        multires_reshape_evaluate_base_mesh_limit_at_grid(&context, &coord, P, tangent);
        const float determinant = math::determinant(tangent);
        const int offset = y * side + x;
        const float3 &position = ccg.positions[int64_t(grid) * ccg.grid_area + offset];
        if (!finite(P) || !finite(position) || !std::isfinite(determinant) ||
            std::abs(determinant) < 1e-8f)
        {
          ok = false;
          break;
        }
        /* Match legacy arithmetic, not the optimized layer dual solve. */
        const float3 D = position - P;
        const float3 value = math::transform_direction(math::invert(tangent), D);
        if (!finite(value)) {
          ok = false;
          break;
        }
        staged[int64_t(i) * ccg.grid_area + offset] = value;
      }
    }
    if (!ok) {
      break;
    }
  }
  multires_reshape_context_free(&context);
  return ok;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name MDISPS
 * \{ */

/* TODO(sergey): Make foreach_grid_coordinate more accessible and move this functionality to
 * its own file. */

bool multires_reshape_audit_reconstruction(Mesh &mesh,
                                          SubdivCCG &ccg,
                                          const int top_level,
                                          const Span<int> grids,
                                          const Span<float3> staged,
                                          const bool hybrid)
{
  if (!ccg.subdiv || ccg.level != top_level || top_level < 1 || top_level > 13 ||
      ccg.grids_num <= 0 || ccg.grids_num != mesh.corners_num ||
      ccg.grid_size < 2 || ccg.grid_size != bke::subdiv::grid_size_from_level(top_level) ||
      int64_t(ccg.grid_area) != int64_t(ccg.grid_size) * ccg.grid_size ||
      ccg.positions.size() != int64_t(ccg.grids_num) * ccg.grid_area ||
      grids.is_empty() || grids.size() > ccg.grids_num ||
      (hybrid && staged.size() != grids.size() * int64_t(ccg.grid_area)) ||
      ccg.grids_num > (4 * 1024 * 1024) / int(sizeof(int)))
  {
    return false;
  }
  for (const int face : mesh.faces().index_range()) {
    if (mesh.faces()[face].size() != 4) {
      return false;
    }
  }
  const auto *mdisps = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  if (!mdisps) {
    return false;
  }
  Array<int> candidate(ccg.grids_num, -1);
  for (const int i : grids.index_range()) {
    const int grid = grids[i];
    if (grid < 0 || grid >= ccg.grids_num || candidate[grid] != -1) {
      return false;
    }
    candidate[grid] = i;
  }
  for (int grid = 0; grid < ccg.grids_num; ++grid) {
    if (!mdisps[grid].disps || mdisps[grid].level != top_level ||
        mdisps[grid].totdisp != ccg.grid_area)
    {
      return false;
    }
  }
  MultiresReshapeContext context;
  if (!multires_reshape_context_create_from_ccg_evaluation(&context, &ccg, &mesh, top_level)) {
    return false;
  }
  bke::multires_reconstruction_audit::Partition partition;
  const int side = ccg.grid_size;
  const float inv = 1.0f / float(side - 1);
  const auto reconstruct = [&](const int grid, const int x, const int y) {
    const int offset = y * side + x;
    const GridCoord coord{grid, float(x) * inv, float(y) * inv};
    float3 P;
    float3x3 tangent;
    multires_reshape_evaluate_base_mesh_limit_at_grid(&context, &coord, P, tangent);
    const float *stored = mdisps[grid].disps[offset];
    const float3 D = hybrid && candidate[grid] >= 0 ?
                         staged[int64_t(candidate[grid]) * ccg.grid_area + offset] :
                         float3(stored[0], stored[1], stored[2]);
    return P + math::transform_direction(tangent, D);
  };
  for (int grid = 0; grid < ccg.grids_num; ++grid) {
    const bool selected = candidate[grid] >= 0;
    for (int y = 0; y < side; ++y) {
      for (int x = 0; x < side; ++x) {
        const int offset = y * side + x;
        const float3 reconstructed = reconstruct(grid, x, y);
        const bool boundary = x == 0 || y == 0 || x == side - 1 || y == side - 1;
        partition.get(selected, boundary).add(
            ccg.positions[int64_t(grid) * ccg.grid_area + offset], reconstructed);
      }
    }
  }
  const char *seam_env = std::getenv("BLENDER_MULTIRES_NATIVE_SEAM_AUDIT_T15");
  if (seam_env && seam_env[0] == '1' && seam_env[1] == '\0') {
    using namespace bke::multires_reconstruction_audit;
    /* Mirror native CCG stitching groups. Some slots participate in more than
     * one group (notably at the midpoint of a base edge). Pair counts are
     * visits in the native groups, not a count of unique geometric vertices. */
    std::array<SeamAudit, 4> audits{};
    std::array<SeamMember, SeamAudit::max_members> members{};
    uint64_t pair_visits = 0;
    uint64_t skipped_singletons = 0;
    constexpr uint64_t pair_budget = 16000000;
    bool topology_valid = ccg.faces.size() == mesh.faces().size() &&
                          side <= std::numeric_limits<short>::max() &&
                          ccg.adjacent_edges.size() == mesh.edges_num &&
                          ccg.adjacent_verts.size() == mesh.verts_num;
    if (topology_valid) {
      for (const int face : ccg.faces.index_range()) {
        const IndexRange a = ccg.faces[face];
        const IndexRange b = mesh.faces()[face];
        if (a.start() != b.start() || a.size() != b.size() || a.size() != 4 ||
            a.start() < 0 || a.one_after_last() > ccg.grids_num)
        {
          topology_valid = false;
          break;
        }
      }
    }
    const auto coord = [](int grid, int x, int y) {
      return SubdivCCGCoord{grid, short(x), short(y)};
    };
    const auto group = [&](int kind, int64_t count, const auto &read_coord) {
      auto &audit = audits[kind];
      if (count < 2) {
        ++skipped_singletons;
        return;
      }
      if (count > SeamAudit::max_members) {
        ++audit.rejected_groups;
        return;
      }
      const uint64_t pairs = uint64_t(count) * uint64_t(count - 1) / 2;
      if (pairs > pair_budget - pair_visits) {
        ++audit.rejected_groups;
        return;
      }
      /* Validate membership before evaluating any of the slots. */
      for (int i = 0; i < count; ++i) {
        const SubdivCCGCoord p = read_coord(i);
        if (p.grid_index < 0 || p.grid_index >= ccg.grids_num ||
            p.x < 0 || p.y < 0 || p.x >= side || p.y >= side)
        {
          ++audit.rejected_groups;
          return;
        }
        const int64_t slot = int64_t(p.grid_index) * ccg.grid_area + p.y * side + p.x;
        auto &m = members[i];
        m.slot = uint64_t(slot);
        m.selected = candidate[p.grid_index] >= 0;
        for (int j = 0; j < i; ++j) {
          if (members[j].slot == m.slot) {
            ++audit.rejected_groups;
            return;
          }
        }
      }
      for (int i = 0; i < count; ++i) {
        const SubdivCCGCoord p = read_coord(i);
        const float3 raw = reconstruct(p.grid_index, p.x, p.y);
        const float3 &live = ccg.positions[int64_t(members[i].slot)];
        members[i].raw = {raw.x, raw.y, raw.z};
        members[i].live = {live.x, live.y, live.z};
      }
      if (audit.observe(members.data(), int(count))) {
        pair_visits += pairs;
      }
    };
    if (topology_valid) {
      for (const int face : ccg.faces.index_range()) {
        const IndexRange face_grids = ccg.faces[face];
        int prev = int(face_grids.one_after_last() - 1);
        for (const int grid : face_grids) {
          for (int i = 1; i < side; ++i) {
            group(0, 2, [&](int j) {
              return j == 0 ? coord(prev, i, 0) : coord(grid, 0, i);
            });
          }
          prev = grid;
        }
        group(1, face_grids.size(), [&](int j) {
          return coord(int(face_grids.start()) + j, 0, 0);
        });
      }
      for (const SubdivCCGAdjacentEdge &edge : ccg.adjacent_edges) {
        const int64_t count = edge.boundary_coords.size();
        bool layout_valid = true;
        for (const auto &row : edge.boundary_coords) {
          if (row.size() != 2 * side) {
            layout_valid = false;
            break;
          }
        }
        if (!layout_valid) {
          ++audits[2].rejected_groups;
          continue;
        }
        if (count < 2) {
          ++skipped_singletons;
          continue;
        }
        for (int i = 1; i < 2 * side - 1; ++i) {
          group(2, count, [&](int j) { return edge.boundary_coords[j][i]; });
        }
      }
      for (const SubdivCCGAdjacentVertex &vertex : ccg.adjacent_verts) {
        group(3, vertex.corner_coords.size(), [&](int j) { return vertex.corner_coords[j]; });
      }
    }
    const char *kinds[] = {"face_edge", "face_center", "base_edge", "base_vertex"};
    const char *classes[] = {"selected", "excluded", "mixed"};
    for (int kind = 0; kind < 4; ++kind) {
      const auto &audit = audits[kind];
      const SeamPairs *parts[] = {&audit.selected_pairs, &audit.excluded_pairs,
                                  &audit.mixed_pairs};
      for (int part = 0; part < 3; ++part) {
        const auto &raw = parts[part]->raw;
        const auto &live = parts[part]->live;
        const bool observed = topology_valid && audit.rejected_groups == 0 &&
                              raw.comparable() && live.comparable();
        std::printf("[T15_NATIVE_SEAM_AUDIT] route=%s kind=%s pair_class=%s "
                    "groups=%llu mixed_groups=%llu rejected_groups=%llu pairs=%llu "
                    "raw_bit_gap=%llu raw_nonfinite=%llu raw_max=%.12g raw_rms=%.12g "
                    "live_nonfinite=%llu live_max=%.12g live_rms=%.12g "
                    "result=%s seam_average=0 authority=0\n",
                    hybrid ? "HYBRID" : "FULL", kinds[kind], classes[part],
                    static_cast<unsigned long long>(audit.groups),
                    static_cast<unsigned long long>(audit.mixed_groups),
                    static_cast<unsigned long long>(audit.rejected_groups),
                    static_cast<unsigned long long>(raw.samples),
                    static_cast<unsigned long long>(raw.bit_changed),
                    static_cast<unsigned long long>(raw.nonfinite), raw.maximum(), raw.rms(),
                    static_cast<unsigned long long>(live.nonfinite), live.maximum(), live.rms(),
                    observed ? "OBSERVED" : "INCONCLUSIVE");
      }
    }
    std::printf("[T15_NATIVE_SEAM_SCOPE] route=%s topology_valid=%d pair_visits=%llu "
                "skipped_singletons=%llu pair_budget=%llu authority=0\n",
                hybrid ? "HYBRID" : "FULL", int(topology_valid),
                static_cast<unsigned long long>(pair_visits),
                static_cast<unsigned long long>(skipped_singletons),
                static_cast<unsigned long long>(pair_budget));
  }
  multires_reshape_context_free(&context);
  bool finite = true;
  for (const bool selected : {false, true}) {
    for (const bool boundary : {false, true}) {
      const auto &m = partition.get(selected, boundary);
      finite &= m.nonfinite == 0;
      std::printf("[T15_NATIVE_RECONSTRUCTION] route=%s region=%s slots=%s "
                  "samples=%llu bit_changed=%llu nonfinite=%llu max=%.12g rms=%.12g "
                  "result=%s seam_average=0 authority=0\n",
                  hybrid ? "HYBRID" : "FULL", selected ? "selected" : "excluded",
                  boundary ? "boundary" : "interior",
                  static_cast<unsigned long long>(m.samples),
                  static_cast<unsigned long long>(m.bit_changed),
                  static_cast<unsigned long long>(m.nonfinite),
                  m.maximum(), m.rms(),
                  m.comparable() ? "OBSERVED" : "INCONCLUSIVE");
    }
  }
  std::fflush(stdout);
  return finite;
}

static void assign_final_coords_from_mdisps(const MultiresReshapeContext *reshape_context,
                                            const GridCoord *grid_coord,
                                            void * /*userdata_v*/)
{
  float3 P;
  float3x3 tangent_matrix;
  multires_reshape_evaluate_base_mesh_limit_at_grid(
      reshape_context, grid_coord, P, tangent_matrix);

  ReshapeGridElement grid_element = multires_reshape_grid_element_for_grid_coord(reshape_context,
                                                                                 grid_coord);
  const float3 D = math::transform_direction(tangent_matrix, *grid_element.displacement);

  *grid_element.displacement = P + D;
}

void multires_reshape_assign_final_coords_from_mdisps(
    const MultiresReshapeContext *reshape_context)
{
  foreach_grid_coordinate(
      reshape_context, reshape_context->top.level, assign_final_coords_from_mdisps, nullptr);
}

static void assign_final_elements_from_orig_mdisps(const MultiresReshapeContext *reshape_context,
                                                   const GridCoord *grid_coord,
                                                   void * /*userdata_v*/)
{
  float3 P;
  float3x3 tangent_matrix;
  multires_reshape_evaluate_base_mesh_limit_at_grid(
      reshape_context, grid_coord, P, tangent_matrix);

  const ReshapeConstGridElement orig_grid_element =
      multires_reshape_orig_grid_element_for_grid_coord(reshape_context, grid_coord);

  float3 D = math::transform_direction(tangent_matrix, orig_grid_element.displacement);

  ReshapeGridElement grid_element = multires_reshape_grid_element_for_grid_coord(reshape_context,
                                                                                 grid_coord);
  *grid_element.displacement = P + D;

  if (grid_element.mask != nullptr) {
    *grid_element.mask = orig_grid_element.mask;
  }
}

void multires_reshape_assign_final_elements_from_orig_mdisps(
    const MultiresReshapeContext *reshape_context)
{
  foreach_grid_coordinate(reshape_context,
                          reshape_context->top.level,
                          assign_final_elements_from_orig_mdisps,
                          nullptr);
}

/** \} */

}  // namespace blender
