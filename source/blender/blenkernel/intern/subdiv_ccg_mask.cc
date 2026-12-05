/* SPDX-FileCopyrightText: 2018 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 */

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "BLI_array.hh"

#include "BKE_subdiv_ccg.hh"

#include "DNA_mesh_types.h"
#include "DNA_meshdata_types.h"

#include "BKE_customdata.hh"
#include "BKE_subdiv.hh"

#include "MEM_guardedalloc.h"

namespace blender {

using namespace blender::bke::subdiv;

struct PolyCornerIndex {
  int face_index;
  int corner;
};

struct GridPaintMaskData {
  // int grid_size;
  OffsetIndices<int> faces;
  const GridPaintMask *grid_paint_mask;
  /* Indexed by ptex face index, contains face/corner which corresponds
   * to it.
   *
   * NOTE: For quad face this is an index of first corner only, since
   * there we only have one ptex.
   */
  Array<PolyCornerIndex> ptex_face_corner;
};

static int mask_get_grid_and_coord(SubdivCCGMaskEvaluator *mask_evaluator,
                                   const int ptex_face_index,
                                   const float u,
                                   const float v,
                                   const GridPaintMask **r_mask_grid,
                                   float *grid_u,
                                   float *grid_v)
{
  GridPaintMaskData *data = static_cast<GridPaintMaskData *>(mask_evaluator->user_data);
  const PolyCornerIndex *poly_corner = &data->ptex_face_corner[ptex_face_index];
  const IndexRange face = data->faces[poly_corner->face_index];
  const int start_grid_index = face.start() + poly_corner->corner;
  int corner = 0;
  if (face.size() == 4) {
    float corner_u, corner_v;
    corner = rotate_quad_to_corner(u, v, &corner_u, &corner_v);
    *r_mask_grid = &data->grid_paint_mask[start_grid_index + corner];
    ptex_face_uv_to_grid_uv(corner_u, corner_v, grid_u, grid_v);
  }
  else {
    *r_mask_grid = &data->grid_paint_mask[start_grid_index];
    ptex_face_uv_to_grid_uv(u, v, grid_u, grid_v);
  }
  return corner;
}

BLI_INLINE float read_mask_grid(const GridPaintMask *mask_grid,
                                const float grid_u,
                                const float grid_v)
{
  if (mask_grid->data == nullptr) {
    return 0;
  }
  const int grid_size = grid_size_from_level(mask_grid->level);
  const int x = roundf(grid_u * (grid_size - 1));
  const int y = roundf(grid_v * (grid_size - 1));
  return mask_grid->data[y * grid_size + x];
}

static float eval_mask(SubdivCCGMaskEvaluator *mask_evaluator,
                       const int ptex_face_index,
                       const float u,
                       const float v)
{
  const GridPaintMask *mask_grid;
  float grid_u, grid_v;
  mask_get_grid_and_coord(mask_evaluator, ptex_face_index, u, v, &mask_grid, &grid_u, &grid_v);
  return read_mask_grid(mask_grid, grid_u, grid_v);
}

static void free_mask_data(SubdivCCGMaskEvaluator *mask_evaluator)
{
  GridPaintMaskData *data = static_cast<GridPaintMaskData *>(mask_evaluator->user_data);
  MEM_delete(data);
  mask_evaluator->user_data = nullptr;
}

/* TODO(sergey): This seems to be generally used information, which almost
 * worth adding to a subdiv itself, with possible cache of the value.
 */
static int count_num_ptex_faces(const Mesh *mesh)
{
  int num_ptex_faces = 0;
  const OffsetIndices faces = mesh->faces();
  for (const int face_index : faces.index_range()) {
    num_ptex_faces += (faces[face_index].size() == 4) ? 1 : faces[face_index].size();
  }
  return num_ptex_faces;
}

static void mask_data_init_mapping(GridPaintMaskData &data, const Mesh *mesh)
{
  const OffsetIndices faces = mesh->faces();
  const int num_ptex_faces = count_num_ptex_faces(mesh);
  /* Allocate memory. */
  data.ptex_face_corner.reinitialize(num_ptex_faces);
  /* Fill in offsets. */
  int ptex_face_index = 0;
  PolyCornerIndex *ptex_face_corner = data.ptex_face_corner.data();
  for (const int face_index : faces.index_range()) {
    const IndexRange face = faces[face_index];
    if (face.size() == 4) {
      ptex_face_corner[ptex_face_index].face_index = face_index;
      ptex_face_corner[ptex_face_index].corner = 0;
      ptex_face_index++;
    }
    else {
      for (int corner = 0; corner < face.size(); corner++) {
        ptex_face_corner[ptex_face_index].face_index = face_index;
        ptex_face_corner[ptex_face_index].corner = corner;
        ptex_face_index++;
      }
    }
  }
}

static void mask_init_data(GridPaintMaskData &data, const Mesh *mesh)
{
  data.faces = mesh->faces();
  data.grid_paint_mask = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh->corner_data, CD_GRID_PAINT_MASK));
  mask_data_init_mapping(data, mesh);
}

/* Read-only fixture observation of the actual modifier-input Mask storage.
 * Never grant publication authority or scan a dense HR production mesh. */
static void mask_input_trace_audit17(const Mesh &mesh, const GridPaintMask *grids)
{
  const char *fixture = std::getenv("T1539_AUDIT11_FIXTURE");
  const char *trace = std::getenv("BLENDER_MULTIRES_MASK_INPUT_TRACE_AUDIT17");
  if (!fixture || std::strcmp(fixture, "1") != 0 ||
      !trace || std::strcmp(trace, "1") != 0)
  {
    return;
  }
  constexpr int64_t limit = 1048576;
  uint64_t hash = 1469598103934665603ULL;
  int64_t samples = 0, zeros = 0, halves = 0, other = 0;
  int materialized = 0;
  const char *status = "OK";
  if (!grids) {
    status = "ABSENT";
  }
  else if (mesh.corners_num < 0 ||
           MEM_allocN_len(grids) < size_t(mesh.corners_num) * sizeof(GridPaintMask))
  {
    status = "INVALID_DIRECTORY";
  }
  else {
    for (int i = 0; i < mesh.corners_num; i++) {
      const GridPaintMask &grid = grids[i];
      if (!grid.data) {
        continue;
      }
      if (grid.level < 1 || grid.level > 13) {
        status = "INVALID_LEVEL";
        break;
      }
      const int64_t side = grid_size_from_level(grid.level);
      const int64_t area = side * side;
      if (area > limit - samples) {
        status = "BUDGET";
        break;
      }
      if (MEM_allocN_len(grid.data) < size_t(area) * sizeof(float)) {
        status = "INVALID_PAYLOAD";
        break;
      }
      ++materialized;
      for (int64_t j = 0; j < area; j++) {
        const float value = grid.data[j];
        const auto *bytes = reinterpret_cast<const unsigned char *>(&value);
        for (size_t byte = 0; byte < sizeof(float); byte++) {
          hash ^= bytes[byte];
          hash *= 1099511628211ULL;
        }
        zeros += value == 0.0f;
        halves += value == 0.5f;
        other += value != 0.0f && value != 0.5f;
      }
      samples += area;
    }
  }
  std::printf("[AUDIT17_MASK_INPUT] status=%s mesh=%p storage=%p corners=%d grids=%d "
              "samples=%lld zero=%lld half=%lld other=%lld hash=%llu authority=0\n",
              status, static_cast<const void *>(&mesh), static_cast<const void *>(grids),
              mesh.corners_num, materialized,
              static_cast<long long>(samples), static_cast<long long>(zeros),
              static_cast<long long>(halves), static_cast<long long>(other),
              static_cast<unsigned long long>(hash));
  std::fflush(stdout);
}

static void mask_init_functions(SubdivCCGMaskEvaluator *mask_evaluator)
{
  mask_evaluator->eval_mask = eval_mask;
  mask_evaluator->free = free_mask_data;
}

bool BKE_subdiv_ccg_mask_init_from_paint(SubdivCCGMaskEvaluator *mask_evaluator, const Mesh *mesh)
{
  const auto *grids = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh->corner_data, CD_GRID_PAINT_MASK));
  mask_input_trace_audit17(*mesh, grids);
  if (!grids) {
    return false;
  }
  /* Publish only after mapping allocation succeeds. The mapping is owned by
   * the data object, and an exception cannot leak a partly initialized evaluator. */
  const auto destroy = [](GridPaintMaskData *data) { MEM_delete(data); };
  std::unique_ptr<GridPaintMaskData, decltype(destroy)> data(
      MEM_new<GridPaintMaskData>("mask from grid data"), destroy);
  mask_init_data(*data, mesh);
  mask_evaluator->user_data = data.release();
  mask_init_functions(mask_evaluator);
  return true;
}

}  // namespace blender
