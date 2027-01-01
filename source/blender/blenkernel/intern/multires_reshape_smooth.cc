/* SPDX-FileCopyrightText: 2020 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 */

#include "multires_reshape.hh"
#include "multires_subdivide_flag_policy.hh"
#include "multires_stable_detail_transport.hh"
#include <cstring>
#include <memory>
#include <new>
#include <limits>
#include <stdexcept>
#include <vector>
#include <cstdlib>

#include "MEM_guardedalloc.h"

#include "DNA_mesh_types.h"
#include "DNA_meshdata_types.h"
#include "DNA_modifier_types.h"

#include "BLI_function_ref.hh"
#include "BLI_math_matrix.h"
#include "BLI_math_matrix.hh"
#include "BLI_math_vector.h"
#include "BLI_task.hh"
#include "BLI_time.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include "BLI_utildefines.h"

#include "BKE_customdata.hh"
#include "BKE_mesh.hh"
#include "BKE_multires.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_eval.hh"
#include "BKE_subdiv_foreach.hh"
#include "BKE_subdiv_mesh.hh"

#include "opensubdiv_converter_capi.hh"
#ifdef WITH_OPENSUBDIV
#  include "opensubdiv_evaluator.hh"
#  include "opensubdiv_topology_refiner.hh"
#  include <opensubdiv/far/patchTableFactory.h>
#  include "multires_subdivide_support_v03.hh"
#  include "multires_subdivide_grid_order_v06.hh"
#  include "multires_subdivide_last_writer_v07.hh"
#endif
#include "opensubdiv_evaluator_capi.hh"

#include "atomic_ops.h"
#include "subdiv_converter.hh"

namespace blender {

#ifdef WITH_OPENSUBDIV

/* -------------------------------------------------------------------- */
/** \name Local Structs
 * \{ */

/* Cached tangent-space detail from the original surface, evaluated before
 * the subdivision evaluator is refined to the edited coordinates. */

/* SUBDIV_DETAIL_CACHE_V1: retain the final tangent-space detail, rather
 * than the original point and its 3x3 tangent matrix. */
struct SurfacePoint {
  float3 detail_delta_tangent = float3(0.0f);
};
static_assert(sizeof(SurfacePoint) == sizeof(float3));

struct SurfaceGrid {
  Array<SurfacePoint> points = {};
};

/* Geometry elements which are used to simplify creation of topology refiner at the sculpt level.
 * Contains a limited subset of information needed to construct topology refiner. */

struct Vertex {
  /* All grid coordinates which the vertex corresponding to.
   * For a vertices which are created from inner points of grids there is always one coordinate. */
  Vector<GridCoord> grid_coords = {};

  float sharpness = 0.0f;
  bool is_infinite_sharp = false;
};

/* Every generated reshape face is a quad within one original grid.
 * Store its grid identity once per face, rather than four times. */
struct Edge {
  int v1 = 0;
  int v2 = 0;

  float sharpness = 0.0f;
};

/* Storage of data which is linearly interpolated from the reshape level to the top level. */

struct LinearGridElement {
  float mask = 0.0f;
};

struct LinearGrid {
  /* Span pointing to section of `elements_storage` in `LinearGrids` */
  MutableSpan<LinearGridElement> elements = {};
};

struct LinearGrids {
  int num_grids = 0;
  int level = 0;

  /* Cached size for the grid, for faster lookup. */
  int grid_size;

  /* Indexed by grid index. */
  Array<LinearGrid> grids;

  /* Elements for all grids are allocated in a single array, for the allocation performance. */
  Array<LinearGridElement> elements_storage;
};

/* Context which holds all information needed during propagation and smoothing. */

struct MultiresReshapeSmoothContext : NonCopyable, NonMovable {
  const MultiresReshapeContext *reshape_context;
  /* SPIKE_DETAIL_ROTATION_V02: sample mode once for both cache stages. */
  const bool stable_detail_transport = []() {
    const char *mode = std::getenv("BLENDER_MULTIRES_DETAIL_TRANSPORT");
    return mode && std::strcmp(mode, "rotation") == 0;
  }();

  /* Geometry at a reshape multires level. */
  struct {
    Array<Vertex> vertices;

    /* Maximum number of edges which might be stored in the edges array.
     * Is calculated based on the number of edges in the base mesh and the subdivision level. */
    int max_edges;

    /* Sparse storage of edges. Will only include edges which have non-zero sharpness.
     *
     * NOTE: Different type from others to be able to easier use atomic ops. */
    size_t num_edges;
    Array<Edge> edges;

    Array<int> corner_vertices;
    Array<int> face_grid_indices;
    multires_subdivide_grid_order_v06::GridOrder grid_order_v06;

    /* Face topology of subdivision level. */
    Array<int> face_offsets;

    OffsetIndices<int> faces() const
    {
      return OffsetIndices<int>(face_offsets, offset_indices::NoSortCheck());
    }
  } geometry;

  /* Grids of data which is linearly interpolated between grid elements at the reshape level.
   * The data is actually stored as a delta, which is then to be added to the higher levels. */
  LinearGrids linear_delta_grids;

  /* From #Mesh::loose_edges(). May be empty. */
  BitVector<> loose_base_edges = {};

  /* Subdivision surface created for geometry at a reshape level. */
  bke::subdiv::Subdiv *reshape_subdiv = nullptr;
  /* Non-owning, set only while the V03 lease is actually active. */
  MultiresSubdivideSmoothCacheV03 *active_cache_v08 = nullptr;

  /* Limit surface of the base mesh with original sculpt level details on it, subdivided up to the
   * top level.
   * Is used as a base point to calculate how much displacement has been made in the sculpt mode.
   *
   * NOTE: Referring to sculpt as it is the main user of this functionality and it is clear to
   * understand what it actually means in a concrete example. This is a generic code which is also
   * used by Subdivide operation, but the idea is exactly the same as propagation in the sculpt
   * mode. */
  Array<SurfaceGrid> base_surface_grids;

  /* Defines how displacement is interpolated on the higher levels (for example, whether
   * displacement is smoothed in Catmull-Clark mode or interpolated linearly preserving sharp edges
   * of the current sculpt level).
   *
   * NOTE: Uses same enumerator type as Subdivide operator, since the values are the same and
   * decoupling type just adds extra headache to convert one enumerator to another. */
  MultiresSubdivideModeType smoothing_type;

  MultiresReshapeSmoothContext(const MultiresReshapeContext *reshape_context,
                               const MultiresSubdivideModeType smoothing_type)
      : reshape_context(reshape_context),
        geometry(),
        linear_delta_grids(),
        smoothing_type(smoothing_type)
  {
  }
  ~MultiresReshapeSmoothContext();
};

MultiresReshapeSmoothContext::~MultiresReshapeSmoothContext()
{
  if (this->reshape_subdiv == nullptr) {
    return;
  }
  bke::subdiv::free(this->reshape_subdiv);
}

/** \} */

/* V03 cache contains only immutable topology and the base-only detail
 * phase, plus a sequentially reused evaluator. All new coarse positions are
 * uploaded before EVERY final refine. No layer's output positions are cached.
 * A null parent pointer in saved prevents retaining a dead work context. */
struct MultiresSubdivideSmoothCacheV03 {
  std::unique_ptr<MultiresReshapeSmoothContext> saved;
  int verts = 0, edges = 0, faces = 0, corners = 0;
  int old_level = 0, top_level = 0;
  MultiresSubdivideModeType mode{};
  bool busy = false;
  /* V08-A/B: byte-for-byte original input XYZ, scoped to the V02 transaction.
   * Probe mode always recomputes; experimental reuse keeps upload/refine unchanged. */
  std::vector<float> original_xyz_v08;
  const bke::subdiv::Subdiv *original_base_v08 = nullptr;
  const bke::subdiv::Subdiv *original_reshape_v08 = nullptr;
  bool original_xyz_valid_v08 = false;
  /* V08-C retains the complete first original detail surface, not a layer
   * output. Combined V05 normally leaves this existing V03 storage empty. */
  const bke::subdiv::Subdiv *detail_base_v08 = nullptr;
  const bke::subdiv::Subdiv *detail_reshape_v08 = nullptr;
  bool detail_stable_v08 = false;
  bool detail_valid_v08 = false;
  multires_subdivide_support_v03::ScratchV10 support_scratch_v10;

  void clear_original_xyz_v08()
  {
    std::vector<float>().swap(original_xyz_v08);
    original_base_v08 = nullptr;
    original_reshape_v08 = nullptr;
    original_xyz_valid_v08 = false;
  }
};

static bool subdivide_flag_v03(const char *name)
{
  return bke::multires_subdivide_policy::environment_flag_enabled(name);
}

static int64_t subdivide_base_budget_v03()
{
  /* T02-A release profile: no retained base cache by default. Explicit bounded
   * overrides remain available for independent A/B comparisons. */
  long mb = 0;
  const char *value = std::getenv("BLENDER_SCULPT_SUBDIVIDE_BASE_CACHE_MB_V03");
  if (value && value[0]) {
    char *end = nullptr;
    const long parsed = std::strtol(value, &end, 10);
    if (end != value && *end == '\0' && parsed >= 0 && parsed <= 4096) {
      mb = parsed;
    }
  }
  return int64_t(mb) * 1024 * 1024;
}

struct MultiresSubdivideLeaseV03 {
  MultiresReshapeSmoothContext &work;
  MultiresSubdivideSmoothCacheV03 *cache = nullptr;
  bool topology_hit = false;
  bool base_hit = false;
  bool keep_base = false;
  bool completed = false;
  bool detail_capture_v08 = false;
  bool detail_shadow_v08 = false;
  bool detail_hit_v08 = false;

  MultiresSubdivideLeaseV03(MultiresReshapeSmoothContext &work, const bool with_details)
      : work(work)
  {
    const MultiresReshapeContext &r = *work.reshape_context;
    auto *candidate = r.subdivide_smooth_cache_v03;
    if (!candidate || candidate->busy ||
        !(subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_TOPOLOGY_V03") ||
          subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_COMBINED_V05"))) {
      return;
    }
    const Mesh &mesh = *r.base_mesh;
    if (candidate->saved &&
        (candidate->verts != mesh.verts_num || candidate->edges != mesh.edges_num ||
         candidate->faces != mesh.faces_num || candidate->corners != mesh.corners_num ||
         candidate->old_level != r.reshape.level || candidate->top_level != r.top.level ||
         candidate->mode != work.smoothing_type)) {
      return;
    }
    cache = candidate;
    if (!cache->saved) {
      cache->saved = std::make_unique<MultiresReshapeSmoothContext>(nullptr, work.smoothing_type);
      cache->verts = mesh.verts_num;
      cache->edges = mesh.edges_num;
      cache->faces = mesh.faces_num;
      cache->corners = mesh.corners_num;
      cache->old_level = r.reshape.level;
      cache->top_level = r.top.level;
      cache->mode = work.smoothing_type;
    }
    cache->busy = true;
    work.active_cache_v08 = cache;
    std::swap(work.geometry, cache->saved->geometry);
    std::swap(work.loose_base_edges, cache->saved->loose_base_edges);
    std::swap(work.reshape_subdiv, cache->saved->reshape_subdiv);
    topology_hit = work.reshape_subdiv != nullptr;

    /* The cached detail phase is base-only ONLY after original snapshots were
     * freed. Never share it with Commit/reshape contexts holding old sculpt data. */
    const int64_t side = r.top.grid_size;
    const int64_t bytes = int64_t(r.num_grids) *
                          (side * side * sizeof(SurfacePoint) + sizeof(SurfaceGrid));
    keep_base = with_details && !r.orig.mdisps && !r.orig.grid_paint_masks &&
                !subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_COMBINED_V05") &&
                subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_BASE_PHASE_V03") &&
                bytes <= subdivide_base_budget_v03();
    /* V08-C: start with the full base surface, then reuse only in the same
     * detached transaction. Regional output selection remains unchanged.
     * Reserve at most 384 MiB of detail payload + descriptors; XYZ uses
     * its separate 128 MiB cap. Never build from partial regional output. */
    const bool detail_requested = r.detached_subdivision_v01 &&
        (with_details || r.regional_source_layer_v03) &&
        subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_DETAIL_CACHE_V08");
    if (detail_requested && !r.orig.mdisps && !r.orig.grid_paint_masks &&
        !r.need_free_subdiv && r.top.level == r.reshape.level + 1 &&
        work.smoothing_type == MultiresSubdivideModeType::CatmullClark &&
        subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_COARSE_REUSE_V02") &&
        subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_COMBINED_V05") &&
        subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_REGIONAL_V03") &&
        subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_GRID_OWNER_V06") &&
        bytes > 0 && bytes <= int64_t(384) * 1024 * 1024) {
      if (!topology_hit && with_details && !r.regional_source_layer_v03 &&
          !r.regional_active_v03 && !cache->detail_valid_v08) {
        detail_capture_v08 = true;
        keep_base = true;
      }
      else if (topology_hit && r.regional_source_layer_v03 && cache->detail_valid_v08 &&
               cache->detail_base_v08 == r.subdiv &&
               cache->detail_reshape_v08 == work.reshape_subdiv &&
               cache->detail_stable_v08 == work.stable_detail_transport &&
               cache->saved->base_surface_grids.size() == r.num_grids) {
        const int area = r.top.grid_size * r.top.grid_size;
        bool full = true;
        for (const SurfaceGrid &grid : cache->saved->base_surface_grids) {
          if (grid.points.size() != area) {
            full = false;
            break;
          }
        }
        if (full) {
          detail_shadow_v08 = subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_DETAIL_VERIFY_V08");
          detail_hit_v08 = !detail_shadow_v08;
          keep_base = detail_hit_v08;
        }
      }
    }
    if (keep_base) {
      std::swap(work.base_surface_grids, cache->saved->base_surface_grids);
      base_hit = !work.base_surface_grids.is_empty();
    }
    if (detail_requested && subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
      std::printf("[SUBDIVIDE_DETAIL_CACHE_V08] state=%s retained_mib=%.3f\n",
                  detail_capture_v08 ? "BUILD" : (detail_hit_v08 ? "HIT" :
                  (detail_shadow_v08 ? "SHADOW" : "BYPASS")),
                  detail_capture_v08 || detail_hit_v08 || detail_shadow_v08 ?
                      double(bytes) / (1024.0 * 1024.0) : 0.0);
    }
    if (subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
      std::printf("[SUBDIVIDE_SHARED_V03] topology=%s base=%s retained_mib=%.3f\n",
                  topology_hit ? "HIT" : "BUILD",
                  keep_base ? (base_hit ? "HIT" : "BUILD") : "BYPASS",
                  keep_base ? double(bytes) / (1024.0 * 1024.0) : 0.0);
    }
  }
  /* Shadow mode compares the freshly encoded active grids before decode.
   * It never substitutes the reference data, even when comparison succeeds. */
  void verify_detail_v08()
  {
    if (!detail_shadow_v08) {
      return;
    }
    const auto &r = *work.reshape_context;
    int checked = 0, mismatches = 0;
    for (int g = 0; g < r.num_grids; ++g) {
      if (r.regional_active_v03 && !r.regional_output_grids_v03[g]) {
        continue;
      }
      ++checked;
      const auto &actual = work.base_surface_grids[g].points;
      const auto &expected = cache->saved->base_surface_grids[g].points;
      if (actual.size() != expected.size() ||
          std::memcmp(actual.data(), expected.data(), size_t(actual.size()) * sizeof(SurfacePoint)) != 0) {
        ++mismatches;
      }
    }
    std::printf("[SUBDIVIDE_DETAIL_VERIFY_V08] grids=%d mismatches=%d\n", checked, mismatches);
    if (mismatches != 0) {
      cache->detail_valid_v08 = false;
    }
  }

  ~MultiresSubdivideLeaseV03()
  {
    if (!cache) {
      return;
    }
    if (!completed) {
      /* Never retain a partially populated topology, evaluator or detail
       * buffer on exception. The work context owns and frees its resources. */
      cache->saved.reset();
      cache->clear_original_xyz_v08();
      cache->detail_valid_v08 = false;
      cache->detail_base_v08 = nullptr;
      cache->detail_reshape_v08 = nullptr;
      cache->support_scratch_v10.clear();
      work.active_cache_v08 = nullptr;
      cache->busy = false;
      return;
    }
    if (detail_capture_v08) {
      cache->detail_base_v08 = work.reshape_context->subdiv;
      cache->detail_reshape_v08 = work.reshape_subdiv;
      cache->detail_stable_v08 = work.stable_detail_transport;
      cache->detail_valid_v08 = true;
    }
    std::swap(work.geometry, cache->saved->geometry);
    std::swap(work.loose_base_edges, cache->saved->loose_base_edges);
    std::swap(work.reshape_subdiv, cache->saved->reshape_subdiv);
    if (keep_base) {
      std::swap(work.base_surface_grids, cache->saved->base_surface_grids);
    }
    work.active_cache_v08 = nullptr;
    cache->busy = false;
  }
  MultiresSubdivideLeaseV03(const MultiresSubdivideLeaseV03 &) = delete;
  MultiresSubdivideLeaseV03 &operator=(const MultiresSubdivideLeaseV03 &) = delete;
};

/* -------------------------------------------------------------------- */
/** \name Linear grids manipulation
 * \{ */

static void linear_grids_allocate(LinearGrids *linear_grids, int num_grids, int level)
{
  const size_t grid_size = bke::subdiv::grid_size_from_level(level);
  const size_t grid_area = grid_size * grid_size;
  const size_t num_grid_elements = num_grids * grid_area;

  linear_grids->num_grids = num_grids;
  linear_grids->level = level;
  linear_grids->grid_size = grid_size;

  linear_grids->grids.reinitialize(num_grids);
  linear_grids->elements_storage.reinitialize(num_grid_elements);

  for (int i = 0; i < num_grids; ++i) {
    const size_t element_offset = grid_area * i;
    linear_grids->grids[i].elements = linear_grids->elements_storage.as_mutable_span().slice(
        element_offset, grid_area);
  }
}

static LinearGridElement *linear_grid_element_get(LinearGrids *linear_grids,
                                                  const GridCoord *grid_coord)
{
  BLI_assert(grid_coord->grid_index >= 0);
  BLI_assert(grid_coord->grid_index < linear_grids->num_grids);

  const int grid_size = linear_grids->grid_size;

  const int grid_x = lround(grid_coord->u * (grid_size - 1));
  const int grid_y = lround(grid_coord->v * (grid_size - 1));
  const int grid_element_index = grid_y * grid_size + grid_x;

  LinearGrid *grid = &linear_grids->grids[grid_coord->grid_index];
  return &grid->elements[grid_element_index];
}

static void linear_grid_element_init(LinearGridElement *linear_grid_element)
{
  linear_grid_element->mask = 0.0f;
}

/* result = a - b. */
static void linear_grid_element_sub(LinearGridElement *result,
                                    const LinearGridElement *a,
                                    const LinearGridElement *b)
{
  result->mask = a->mask - b->mask;
}

static void linear_grid_element_interpolate(LinearGridElement *result,
                                            const LinearGridElement elements[4],
                                            const float weights[4])
{
  result->mask = elements[0].mask * weights[0] + elements[1].mask * weights[1] +
                 elements[2].mask * weights[2] + elements[3].mask * weights[3];
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Surface
 * \{ */

static void base_surface_grids_allocate(MultiresReshapeSmoothContext *reshape_smooth_context)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;

  const int num_grids = reshape_context->num_grids;
  const int grid_size = reshape_context->top.grid_size;
  const int grid_area = grid_size * grid_size;

  reshape_smooth_context->base_surface_grids.reinitialize(num_grids);

  for (const int i : reshape_smooth_context->base_surface_grids.index_range()) {
    if (!reshape_context->regional_active_v03 || reshape_context->regional_output_grids_v03[i]) {
      reshape_smooth_context->base_surface_grids[i].points.reinitialize(grid_area);
    }
  }
}

static SurfacePoint *base_surface_grids_read(MultiresReshapeSmoothContext *reshape_smooth_context,
                                             const GridCoord *grid_coord)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;

  const int grid_index = grid_coord->grid_index;
  const int grid_size = reshape_context->top.grid_size;
  const int grid_x = lround(grid_coord->u * (grid_size - 1));
  const int grid_y = lround(grid_coord->v * (grid_size - 1));
  const int grid_element_index = grid_y * grid_size + grid_x;

  SurfaceGrid *surface_grid = &reshape_smooth_context->base_surface_grids[grid_index];
  return &surface_grid->points[grid_element_index];
}

static void evaluate_final_original_point(
    const MultiresReshapeSmoothContext *reshape_smooth_context,
    const GridCoord *grid_coord,
    float3 &r_orig_final_P);

static void base_surface_grids_write(MultiresReshapeSmoothContext *reshape_smooth_context,
                                     const GridCoord *grid_coord,
                                     const float3 &P,
                                     const float3x3 &tangent_matrix)
{
  SurfacePoint *point = base_surface_grids_read(reshape_smooth_context, grid_coord);
  float3 orig_final_P;
  evaluate_final_original_point(reshape_smooth_context, grid_coord, orig_final_P);
  const float3 original_detail_delta = orig_final_P - P;
  if (reshape_smooth_context->stable_detail_transport) {
    point->detail_delta_tangent = multires_stable_detail::encode(
        tangent_matrix, original_detail_delta);
  }
  else {
    const float3x3 inverse = math::invert(tangent_matrix);
    point->detail_delta_tangent = math::transform_direction(inverse, original_detail_delta);
  }
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Evaluation of subdivision surface at a reshape level
 * \{ */

/* Find grid index which given face was created for. */
static int get_face_grid_index(const MultiresReshapeSmoothContext *reshape_smooth_context,
                               const IndexRange face)
{
  BLI_assert(face.size() == 4 && face.start() % 4 == 0);
  return reshape_smooth_context->geometry.face_grid_indices[face.start() / 4];
}

static std::optional<GridCoord> vert_grid_coord_with_grid_index(const Vertex *vert,
                                                                const int grid_index)
{
  for (const int i : vert->grid_coords.index_range()) {
    if (vert->grid_coords[i].grid_index == grid_index) {
      return vert->grid_coords[i];
    }
  }
  return std::nullopt;
}

/* Get grid coordinates which correspond to corners of the given face.
 * All the grid coordinates will be from the same grid index. */
static std::array<std::optional<GridCoord>, 4> grid_coords_from_face_verts(
    MultiresReshapeSmoothContext *reshape_smooth_context, const IndexRange face)
{
  std::array<std::optional<GridCoord>, 4> result;
  BLI_assert(face.size() == 4);

  const int grid_index = get_face_grid_index(reshape_smooth_context, face);
  BLI_assert(grid_index != -1);

  for (const int i : face.index_range()) {
    const int corner_index = face[i];
    const int vertex = reshape_smooth_context->geometry.corner_vertices[corner_index];
    result[i] = vert_grid_coord_with_grid_index(
        &reshape_smooth_context->geometry.vertices[vertex], grid_index);
    BLI_assert(result[i].has_value());
  }
  return result;
}

/**
 * C++20 has a built-in #lerp function, so use a different name here to avoid ambiguous calls for
 * now.
 */
static float lerp_f(float t, float a, float b)
{
  return (a + t * (b - a));
}

static GridCoord interpolate_grid_coord(Span<std::optional<GridCoord>> face_grid_coords,
                                        const float u,
                                        const float v)
{
  /*
   * v
   * ^
   * | (3) -------- (2)
   * |  |            |
   * |  |            |
   * |  |            |
   * |  |            |
   * | (0) -------- (1)
   * *--------------------------> u
   */
  GridCoord result;

  const float u01 = lerp_f(u, face_grid_coords[0]->u, face_grid_coords[1]->u);
  const float u32 = lerp_f(u, face_grid_coords[3]->u, face_grid_coords[2]->u);

  const float v03 = lerp_f(v, face_grid_coords[0]->v, face_grid_coords[3]->v);
  const float v12 = lerp_f(v, face_grid_coords[1]->v, face_grid_coords[2]->v);

  result.grid_index = face_grid_coords[0]->grid_index;
  result.u = lerp_f(v, u01, u32);
  result.v = lerp_f(u, v03, v12);

  return result;
}

static void foreach_toplevel_grid_coord(
    MultiresReshapeSmoothContext *reshape_smooth_context,
    FunctionRef<void(const PTexCoord *, const GridCoord *)> callback)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;
  const int level_difference = (reshape_context->top.level - reshape_context->reshape.level);

  const int inner_grid_size = (1 << level_difference) + 1;
  const float inner_grid_size_1_inv = 1.0f / float(inner_grid_size - 1);

  const OffsetIndices<int> faces = reshape_smooth_context->geometry.faces();
  const auto visit_face = [&](const int face_index, const auto &visit_sample) {
    const IndexRange face = faces[face_index];
    if (reshape_context->regional_active_v03 &&
        !reshape_context->regional_output_grids_v03[get_face_grid_index(reshape_smooth_context, face)])
    {
      return;
    }
    const std::array<std::optional<GridCoord>, 4> face_grid_coords = grid_coords_from_face_verts(
        reshape_smooth_context, face);

    for (int y = 0; y < inner_grid_size; ++y) {
      const float ptex_v = float(y) * inner_grid_size_1_inv;
      for (int x = 0; x < inner_grid_size; ++x) {
        const float ptex_u = float(x) * inner_grid_size_1_inv;
        PTexCoord ptex_coord;
        ptex_coord.ptex_face_index = face_index;
        ptex_coord.u = ptex_u;
        ptex_coord.v = ptex_v;
        const GridCoord grid_coord = interpolate_grid_coord(
            Span(face_grid_coords), ptex_u, ptex_v);
        visit_sample(&ptex_coord, &grid_coord);
      }
    }
  };

  /* Adjacent reshape faces within a single original grid visit the same
   * output elements at shared edges/corners. The face-parallel traversal
   * can write those elements concurrently, including the three-component
   * tangent detail. Keep native per-grid serial face order, but run
   * independent grids in parallel. Do not change non-detached reshape,
   * arithmetic, sample count or default routing in this experimental lane. */
  if (reshape_context->detached_subdivision_v01 &&
      subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_GRID_OWNER_V06"))
  {
    auto &geometry = reshape_smooth_context->geometry;
    auto &order = geometry.grid_order_v06;
    if (!order.ready()) {
      if (geometry.face_grid_indices.size() != faces.size() ||
          !order.build(geometry.face_grid_indices.data(),
                       std::size_t(faces.size()),
                       reshape_context->num_grids))
      {
        throw MultiresReshapeEvaluatorFailure{};
      }
      if (subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
        std::printf("[SUBDIVIDE_GRID_OWNER_V06] state=BUILD grids=%d faces=%zu bytes=%zu\n",
                    reshape_context->num_grids,
                    order.faces.size(),
                    (order.faces.capacity() + order.offsets.capacity()) * sizeof(int));
      }
    }
    /* V07: only the last V06 visit to a sample is observable in the
     * independent detail encode/decode callbacks. Keep exact PTex inputs.
     * Do not change mask-writing paths, non-detached reshape, multi-level
     * jumps or unbounded scratch layouts in this first experimental lane. */
    const bool last_writer_requested =
        subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_LAST_WRITER_V07");
    const int side = reshape_context->top.grid_size;
    const bool last_writer = last_writer_requested && level_difference == 1 &&
                             side >= 2 &&
                             side <= multires_subdivide_last_writer_v07::LastWriter::max_side &&
                             (reshape_context->preserve_paint_mask ||
                              !reshape_context->grid_paint_masks);
    const bool profile = last_writer_requested &&
                         subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_PROFILE");
    std::atomic<uint64_t> unique_grids{0}, fallback_grids{0}, source_visits{0},
        emitted_visits{0};
    threading::parallel_for(IndexRange(reshape_context->num_grids),
                            last_writer ? 8 : 1,
                            [&](const IndexRange range) {
      multires_subdivide_last_writer_v07::LastWriter writers;
      uint64_t local_unique = 0, local_fallback = 0, local_source = 0, local_emitted = 0;
      for (const int grid : range) {
        if (reshape_context->regional_active_v03 &&
            !reshape_context->regional_output_grids_v03[grid])
        {
          continue;
        }
        if (last_writer && writers.reset(side, grid)) {
          /* Planning is read-only. Validate the entire grid before calling
           * any evaluator or writing the destination. */
          for (int i = order.offsets[grid]; i < order.offsets[grid + 1]; ++i) {
            visit_face(order.faces[i], [&](const PTexCoord *p, const GridCoord *g) {
              writers.record(p->ptex_face_index, p->u, p->v, g->grid_index, g->u, g->v);
            });
          }
          if (writers.complete()) {
            for (const auto &sample : writers.samples()) {
              PTexCoord p{sample.face, sample.ptex_u, sample.ptex_v};
              GridCoord g{grid, sample.grid_u, sample.grid_v};
              callback(&p, &g);
            }
            if (profile) {
              ++local_unique;
              local_source += writers.visits();
              local_emitted += writers.samples().size();
            }
            continue;
          }
        }
        if (profile) {
          ++local_fallback;
          const uint64_t visits = uint64_t(order.offsets[grid + 1] - order.offsets[grid]) *
                                  inner_grid_size * inner_grid_size;
          local_source += visits;
          local_emitted += visits;
        }
        for (int i = order.offsets[grid]; i < order.offsets[grid + 1]; ++i) {
          visit_face(order.faces[i], callback);
        }
      }
      if (profile) {
        unique_grids.fetch_add(local_unique, std::memory_order_relaxed);
        fallback_grids.fetch_add(local_fallback, std::memory_order_relaxed);
        source_visits.fetch_add(local_source, std::memory_order_relaxed);
        emitted_visits.fetch_add(local_emitted, std::memory_order_relaxed);
      }
    });
    if (profile) {
      std::printf("[SUBDIVIDE_LAST_WRITER_V07] eligible=%d side=%d unique_grids=%llu "
                  "fallback_grids=%llu source_visits=%llu emitted_visits=%llu\n",
                  int(last_writer), side,
                  static_cast<unsigned long long>(unique_grids.load()),
                  static_cast<unsigned long long>(fallback_grids.load()),
                  static_cast<unsigned long long>(source_visits.load()),
                  static_cast<unsigned long long>(emitted_visits.load()));
      std::fflush(stdout);
    }
    return;
  }
  threading::parallel_for(faces.index_range(), 1, [&](const IndexRange range) {
    for (const int face_index : range) {
      visit_face(face_index, callback);
    }
  });
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Generation of a topology information for OpenSubdiv converter
 *
 * Calculates vertices, their coordinates in the original grids, and connections of them so then
 * it's easy to create OpenSubdiv's topology refiner.
 * \{ */

static int get_reshape_level_resolution(const MultiresReshapeContext *reshape_context)
{
  return (1 << reshape_context->reshape.level) + 1;
}

static bool is_crease_supported(const MultiresReshapeSmoothContext *reshape_smooth_context)
{
  return !ELEM(reshape_smooth_context->smoothing_type,
               MultiresSubdivideModeType::Linear,
               MultiresSubdivideModeType::Simple);
}

/* Get crease which will be used for communication to OpenSubdiv topology.
 * Note that simple subdivision treats all base edges as infinitely sharp. */
static float get_effective_crease(const MultiresReshapeSmoothContext *reshape_smooth_context,
                                  const int base_edge_index)
{
  if (!is_crease_supported(reshape_smooth_context)) {
    return 1.0f;
  }
  if (reshape_smooth_context->reshape_context->cd_edge_crease.is_empty()) {
    return 0.0f;
  }
  return reshape_smooth_context->reshape_context->cd_edge_crease[base_edge_index];
}

static float get_effective_crease_float(const MultiresReshapeSmoothContext *reshape_smooth_context,
                                        const float crease)
{
  if (!is_crease_supported(reshape_smooth_context)) {
    return 1.0f;
  }
  return crease;
}

static bool foreach_topology_info(const bke::subdiv::ForeachContext *foreach_context,
                                  const int num_vertices,
                                  const int num_edges,
                                  const int num_loops,
                                  const int num_faces,
                                  const Span<int> /*subdiv_face_offset*/)
{
  MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<MultiresReshapeSmoothContext *>(foreach_context->user_data);
  const int max_edges = reshape_smooth_context->smoothing_type ==
                                MultiresSubdivideModeType::Linear ?
                            num_edges :
                            reshape_smooth_context->geometry.max_edges;

  if (num_vertices < 0 || max_edges < 0 || num_faces < 0 ||
      num_loops < 0 || int64_t(num_faces) * 4 != num_loops) {
    return false;
  }
  reshape_smooth_context->geometry.vertices.reinitialize(num_vertices);

  reshape_smooth_context->geometry.max_edges = max_edges;
  reshape_smooth_context->geometry.edges.reinitialize(max_edges);

  reshape_smooth_context->geometry.corner_vertices.reinitialize(num_loops);
  reshape_smooth_context->geometry.face_grid_indices.reinitialize(num_faces);

  reshape_smooth_context->geometry.face_offsets.reinitialize(num_faces + 1);
  offset_indices::fill_constant_group_size(4, 0, reshape_smooth_context->geometry.face_offsets);
  reshape_smooth_context->geometry.face_offsets.last() = num_loops;

  return true;
}

static void foreach_single_vert(const bke::subdiv::ForeachContext *foreach_context,
                                const GridCoord *grid_coord,
                                const int coarse_vert_index,
                                const int subdiv_vert_index)
{
  MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<MultiresReshapeSmoothContext *>(foreach_context->user_data);

  BLI_assert(subdiv_vert_index < reshape_smooth_context->geometry.vertices.size());

  Vertex *vert = &reshape_smooth_context->geometry.vertices[subdiv_vert_index];

  vert->grid_coords.append(*grid_coord);

  if (coarse_vert_index == -1) {
    return;
  }

  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;
  if (reshape_context->cd_vert_crease.is_empty()) {
    return;
  }

  float crease = reshape_context->cd_vert_crease[coarse_vert_index];
  if (crease == 0.0f) {
    return;
  }

  crease = get_effective_crease_float(reshape_smooth_context, crease);
  vert->sharpness = bke::subdiv::crease_to_sharpness(crease);
}

/* TODO(sergey): De-duplicate with similar function in multires_reshape_vertcos.cc */
static void foreach_vert(const bke::subdiv::ForeachContext *foreach_context,
                         const PTexCoord *ptex_coord,
                         const int coarse_vert_index,
                         const int subdiv_vert_index)
{
  const MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<const MultiresReshapeSmoothContext *>(foreach_context->user_data);
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;

  const GridCoord grid_coord = multires_reshape_ptex_coord_to_grid(reshape_context, ptex_coord);
  const int face_index = multires_reshape_grid_to_face_index(reshape_context,
                                                             grid_coord.grid_index);

  const int num_corners = reshape_context->base_faces[face_index].size();
  const int start_grid_index = reshape_context->face_start_grid_index[face_index];
  const int corner = grid_coord.grid_index - start_grid_index;

  if (grid_coord.u == 0.0f && grid_coord.v == 0.0f) {
    for (int current_corner = 0; current_corner < num_corners; ++current_corner) {
      GridCoord corner_grid_coord = grid_coord;
      corner_grid_coord.grid_index = start_grid_index + current_corner;
      foreach_single_vert(
          foreach_context, &corner_grid_coord, coarse_vert_index, subdiv_vert_index);
    }
    return;
  }

  foreach_single_vert(foreach_context, &grid_coord, coarse_vert_index, subdiv_vert_index);

  if (grid_coord.u == 0.0f) {
    GridCoord prev_grid_coord;
    prev_grid_coord.grid_index = start_grid_index + ((corner + num_corners - 1) % num_corners);
    prev_grid_coord.u = grid_coord.v;
    prev_grid_coord.v = 0.0f;

    foreach_single_vert(foreach_context, &prev_grid_coord, coarse_vert_index, subdiv_vert_index);
  }

  if (grid_coord.v == 0.0f) {
    GridCoord next_grid_coord;
    next_grid_coord.grid_index = start_grid_index + ((corner + 1) % num_corners);
    next_grid_coord.u = 0.0f;
    next_grid_coord.v = grid_coord.u;

    foreach_single_vert(foreach_context, &next_grid_coord, coarse_vert_index, subdiv_vert_index);
  }
}

static void foreach_vert_inner(const bke::subdiv::ForeachContext *foreach_context,
                               void * /*tls*/,
                               const int ptex_face_index,
                               const float ptex_face_u,
                               const float ptex_face_v,
                               const int /*coarse_face_index*/,
                               const int /*coarse_corner*/,
                               const int subdiv_vert_index)
{
  PTexCoord ptex_coord{};
  ptex_coord.ptex_face_index = ptex_face_index;
  ptex_coord.u = ptex_face_u;
  ptex_coord.v = ptex_face_v;
  foreach_vert(foreach_context, &ptex_coord, -1, subdiv_vert_index);
}

static void foreach_vert_every_corner(const bke::subdiv::ForeachContext *foreach_context,
                                      void * /*tls_v*/,
                                      const int ptex_face_index,
                                      const float ptex_face_u,
                                      const float ptex_face_v,
                                      const int coarse_vert_index,
                                      const int /*coarse_face_index*/,
                                      const int /*coarse_face_corner*/,
                                      const int subdiv_vert_index)
{
  PTexCoord ptex_coord{};
  ptex_coord.ptex_face_index = ptex_face_index;
  ptex_coord.u = ptex_face_u;
  ptex_coord.v = ptex_face_v;
  foreach_vert(foreach_context, &ptex_coord, coarse_vert_index, subdiv_vert_index);
}

static void foreach_vert_every_edge(const bke::subdiv::ForeachContext *foreach_context,
                                    void * /*tls_v*/,
                                    const int ptex_face_index,
                                    const float ptex_face_u,
                                    const float ptex_face_v,
                                    const int /*coarse_edge_index*/,
                                    const int /*coarse_face_index*/,
                                    const int /*coarse_face_corner*/,
                                    const int subdiv_vert_index)
{
  PTexCoord ptex_coord{};
  ptex_coord.ptex_face_index = ptex_face_index;
  ptex_coord.u = ptex_face_u;
  ptex_coord.v = ptex_face_v;
  foreach_vert(foreach_context, &ptex_coord, -1, subdiv_vert_index);
}

static void foreach_loop(const bke::subdiv::ForeachContext *foreach_context,
                         void * /*tls*/,
                         const int /*ptex_face_index*/,
                         const float /*ptex_face_u*/,
                         const float /*ptex_face_v*/,
                         const int /*coarse_loop_index*/,
                         const int coarse_face_index,
                         const int coarse_corner,
                         const int subdiv_loop_index,
                         const int subdiv_vert_index,
                         const int /*subdiv_edge_index*/)
{
  MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<MultiresReshapeSmoothContext *>(foreach_context->user_data);
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;

  BLI_assert(subdiv_loop_index < reshape_smooth_context->geometry.corner_vertices.size());
  reshape_smooth_context->geometry.corner_vertices[subdiv_loop_index] = subdiv_vert_index;
  /* Each quad's first loop uniquely owns the face entry; no concurrent
   * writes to the same entry from the other three loop callbacks. */
  if (subdiv_loop_index % 4 == 0) {
    const int first_grid_index = reshape_context->face_start_grid_index[coarse_face_index];
    reshape_smooth_context->geometry.face_grid_indices[subdiv_loop_index / 4] =
        first_grid_index + coarse_corner;
  }
}

static void foreach_vert_of_loose_edge(const bke::subdiv::ForeachContext *foreach_context,
                                       void * /*tls*/,
                                       const int /*coarse_edge_index*/,
                                       const float /*u*/,
                                       const int vert_index)
{
  MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<MultiresReshapeSmoothContext *>(foreach_context->user_data);
  Vertex *vert = &reshape_smooth_context->geometry.vertices[vert_index];

  vert->is_infinite_sharp = !vert->grid_coords.is_empty();
}

static void store_edge(MultiresReshapeSmoothContext *reshape_smooth_context,
                       const int subdiv_v1,
                       const int subdiv_v2,
                       const float crease)
{
  /* This is a bit overhead to use atomics in such a simple function called from many threads,
   * but this allows to save quite measurable amount of memory. */
  const size_t edge_index = atomic_fetch_and_add_z(&reshape_smooth_context->geometry.num_edges, 1);
  if (edge_index >= size_t(reshape_smooth_context->geometry.max_edges)) {
    return; /* Keep the count for the post-traversal rejection, never write out of bounds. */
  }

  Edge *edge = &reshape_smooth_context->geometry.edges[edge_index];
  edge->v1 = subdiv_v1;
  edge->v2 = subdiv_v2;
  edge->sharpness = bke::subdiv::crease_to_sharpness(crease);
}

static void foreach_edge(const bke::subdiv::ForeachContext *foreach_context,
                         void * /*tls*/,
                         const int coarse_edge_index,
                         const int /*subdiv_edge_index*/,
                         const bool is_loose,
                         const int subdiv_v1,
                         const int subdiv_v2)
{
  MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<MultiresReshapeSmoothContext *>(foreach_context->user_data);

  if (reshape_smooth_context->smoothing_type == MultiresSubdivideModeType::Linear) {
    if (!is_loose) {
      store_edge(reshape_smooth_context, subdiv_v1, subdiv_v2, 1.0f);
    }
    return;
  }

  /* Ignore all inner face edges as they have sharpness of zero. */
  if (coarse_edge_index == ORIGINDEX_NONE) {
    return;
  }
  /* Ignore all loose edges as well, as they are not communicated to the OpenSubdiv. */
  if (!reshape_smooth_context->loose_base_edges.is_empty()) {
    if (reshape_smooth_context->loose_base_edges[coarse_edge_index]) {
      return;
    }
  }
  /* Edges without crease are to be ignored as well. */
  const float crease = get_effective_crease(reshape_smooth_context, coarse_edge_index);
  if (crease == 0.0f) {
    return;
  }
  store_edge(reshape_smooth_context, subdiv_v1, subdiv_v2, crease);
}

static void geometry_init_loose_information(MultiresReshapeSmoothContext *reshape_smooth_context)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;
  const Mesh *base_mesh = reshape_context->base_mesh;

  const IndexMask &loose_edges = base_mesh->loose_edges();
  if (!loose_edges.is_empty()) {
    reshape_smooth_context->loose_base_edges.resize(base_mesh->edges_num);
    loose_edges.to_bits(reshape_smooth_context->loose_base_edges);
  }

  IndexMaskMemory memory;
  const IndexMask non_loose_edges = loose_edges.complement(IndexRange(base_mesh->edges_num),
                                                           memory);
  int num_used_edges = 0;
  non_loose_edges.foreach_index([&](const int edge) {
    const float crease = get_effective_crease(reshape_smooth_context, edge);
    if (crease == 0.0f) {
      return;
    }
    num_used_edges++;
  });

  const int resolution = get_reshape_level_resolution(reshape_context);
  const int num_subdiv_vertices_per_base_edge = resolution - 2;
  const int64_t max_edges = int64_t(num_used_edges) *
                            (num_subdiv_vertices_per_base_edge + 1);
  if (max_edges > std::numeric_limits<int>::max()) {
    throw MultiresReshapeEvaluatorFailure{};
  }
  reshape_smooth_context->geometry.max_edges = int(max_edges);
}

static void geometry_create(MultiresReshapeSmoothContext *reshape_smooth_context)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;

  bke::subdiv::ForeachContext foreach_context{};
  foreach_context.topology_info = foreach_topology_info;
  foreach_context.vert_inner = foreach_vert_inner;
  foreach_context.vert_every_corner = foreach_vert_every_corner;
  foreach_context.vert_every_edge = foreach_vert_every_edge;
  foreach_context.loop = foreach_loop;
  foreach_context.vert_of_loose_edge = foreach_vert_of_loose_edge;
  foreach_context.edge = foreach_edge;
  foreach_context.user_data = reshape_smooth_context;

  geometry_init_loose_information(reshape_smooth_context);

  bke::subdiv::ToMeshSettings mesh_settings;
  mesh_settings.resolution = get_reshape_level_resolution(reshape_context);
  mesh_settings.use_optimal_display = false;

  /* TODO(sergey): Tell the foreach() to ignore loose vertices. */
  if (!bke::subdiv::foreach_subdiv_geometry(
          reshape_context->subdiv, &foreach_context, &mesh_settings, reshape_context->base_mesh) ||
      reshape_smooth_context->geometry.num_edges >
          size_t(reshape_smooth_context->geometry.max_edges)) {
    throw MultiresReshapeEvaluatorFailure{};
  }
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Generation of OpenSubdiv evaluator for topology created form reshape level
 * \{ */

static OpenSubdiv_SchemeType get_scheme_type(const OpenSubdiv_Converter * /*converter*/)
{
  return OSD_SCHEME_CATMARK;
}

static OpenSubdiv_VtxBoundaryInterpolation get_vtx_boundary_interpolation(
    const OpenSubdiv_Converter *converter)
{
  const MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<const MultiresReshapeSmoothContext *>(converter->user_data);
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;
  const bke::subdiv::Settings *settings = &reshape_context->subdiv->settings;

  return OpenSubdiv_VtxBoundaryInterpolation(
      bke::subdiv::converter_vtx_boundary_interpolation_from_settings(settings));
}

static OpenSubdiv_FVarLinearInterpolation get_fvar_linear_interpolation(
    const OpenSubdiv_Converter *converter)
{
  const MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<const MultiresReshapeSmoothContext *>(converter->user_data);
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;
  const bke::subdiv::Settings *settings = &reshape_context->subdiv->settings;

  return OpenSubdiv_FVarLinearInterpolation(
      bke::subdiv::converter_fvar_linear_from_settings(settings));
}

static bool specifies_full_topology(const OpenSubdiv_Converter * /*converter*/)
{
  return false;
}

static int get_num_vertices(const OpenSubdiv_Converter *converter)
{
  const MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<const MultiresReshapeSmoothContext *>(converter->user_data);

  return reshape_smooth_context->geometry.vertices.size();
}

static void get_face_vertices(const OpenSubdiv_Converter *converter,
                              int face_index,
                              int *face_vertices)
{
  const MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<const MultiresReshapeSmoothContext *>(converter->user_data);
  BLI_assert(face_index < reshape_smooth_context->geometry.faces().size());

  const IndexRange face = reshape_smooth_context->geometry.faces()[face_index];

  for (const int i : face.index_range()) {
    const int corner_index = face[i];
    face_vertices[i] = reshape_smooth_context->geometry.corner_vertices[corner_index];
  }
}

static int get_num_edges(const OpenSubdiv_Converter *converter)
{
  const MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<const MultiresReshapeSmoothContext *>(converter->user_data);
  return reshape_smooth_context->geometry.num_edges;
}

static void get_edge_vertices(const OpenSubdiv_Converter *converter,
                              const int edge_index,
                              int edge_vertices[2])
{
  const MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<const MultiresReshapeSmoothContext *>(converter->user_data);
  BLI_assert(edge_index < reshape_smooth_context->geometry.num_edges);

  const Edge *edge = &reshape_smooth_context->geometry.edges[edge_index];
  edge_vertices[0] = edge->v1;
  edge_vertices[1] = edge->v2;
}

static float get_edge_sharpness(const OpenSubdiv_Converter *converter, const int edge_index)
{
  const MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<const MultiresReshapeSmoothContext *>(converter->user_data);
  BLI_assert(edge_index < reshape_smooth_context->geometry.num_edges);

  const Edge *edge = &reshape_smooth_context->geometry.edges[edge_index];
  return edge->sharpness;
}

static float get_vert_sharpness(const OpenSubdiv_Converter *converter, const int vert_index)
{
  const MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<const MultiresReshapeSmoothContext *>(converter->user_data);
  BLI_assert(vert_index < reshape_smooth_context->geometry.vertices.size());

  const Vertex *vertex = &reshape_smooth_context->geometry.vertices[vert_index];
  return vertex->sharpness;
}

static bool is_infinite_sharp_vertex(const OpenSubdiv_Converter *converter, int vert_index)
{
  const MultiresReshapeSmoothContext *reshape_smooth_context =
      static_cast<const MultiresReshapeSmoothContext *>(converter->user_data);

  BLI_assert(vert_index < reshape_smooth_context->geometry.vertices.size());

  const Vertex *vertex = &reshape_smooth_context->geometry.vertices[vert_index];
  return vertex->is_infinite_sharp;
}

static void converter_init(const MultiresReshapeSmoothContext *reshape_smooth_context,
                           OpenSubdiv_Converter *converter)
{
  converter->getSchemeType = get_scheme_type;
  converter->getVtxBoundaryInterpolation = get_vtx_boundary_interpolation;
  converter->getFVarLinearInterpolation = get_fvar_linear_interpolation;
  converter->specifiesFullTopology = specifies_full_topology;

  converter->faces = reshape_smooth_context->geometry.faces();

  converter->getNumEdges = get_num_edges;
  converter->getNumVertices = get_num_vertices;

  converter->getFaceVertices = get_face_vertices;
  converter->getFaceEdges = nullptr;

  converter->getEdgeVertices = get_edge_vertices;
  converter->getNumEdgeFaces = nullptr;
  converter->getEdgeFaces = nullptr;
  converter->getEdgeSharpness = get_edge_sharpness;

  converter->getNumVertexEdges = nullptr;
  converter->getVertexEdges = nullptr;
  converter->getNumVertexFaces = nullptr;
  converter->getVertexFaces = nullptr;
  converter->isInfiniteSharpVertex = is_infinite_sharp_vertex;
  converter->getVertexSharpness = get_vert_sharpness;

  converter->getNumUVLayers = nullptr;
  converter->precalcUVLayer = nullptr;
  converter->finishUVLayer = nullptr;
  converter->getNumUVCoordinates = nullptr;
  converter->getFaceCornerUVIndex = nullptr;

  converter->freeUserData = nullptr;

  converter->user_data = (void *)reshape_smooth_context;
}

/* Create subdiv descriptor created for topology at a reshape level. */
static void reshape_subdiv_create(MultiresReshapeSmoothContext *reshape_smooth_context)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;
  const bke::subdiv::Settings *settings = &reshape_context->subdiv->settings;

  OpenSubdiv_Converter converter;
  converter_init(reshape_smooth_context, &converter);
  if (reshape_context->detached_subdivision_v01 &&
      subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
    std::printf("[SUBDIVIDE_RESHAPE_TOPOLOGY] level=%d verts=%lld edges=%zu corners=%lld faces=%lld\n",
                reshape_context->reshape.level,
                static_cast<long long>(reshape_smooth_context->geometry.vertices.size()),
                reshape_smooth_context->geometry.num_edges,
                static_cast<long long>(reshape_smooth_context->geometry.corner_vertices.size()),
                static_cast<long long>(reshape_smooth_context->geometry.faces().size()));
  }

  std::unique_ptr<bke::subdiv::Subdiv, decltype(&bke::subdiv::free)> reshape_subdiv(
      bke::subdiv::new_from_converter(settings, &converter), bke::subdiv::free);
  /* This converter only borrows geometry; freeUserData is null. */
  bke::subdiv::converter_free(&converter);

  if (reshape_context->detached_subdivision_v01 &&
      subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_FAIL_EVALUATOR_ALLOC")) {
    throw std::bad_alloc();
  }
  OpenSubdiv_EvaluatorSettings evaluator_settings = {0};
  if (!reshape_subdiv ||
      !bke::subdiv::eval_begin(reshape_subdiv.get(),
                               bke::subdiv::SUBDIV_EVALUATOR_TYPE_CPU,
                               nullptr,
                               &evaluator_settings)) {
    throw MultiresReshapeEvaluatorFailure{};
  }
  /* A failed evaluator must never be published to the work/cache lease. */
  reshape_smooth_context->reshape_subdiv = reshape_subdiv.release();
}

/* Callback to provide coarse position for subdivision surface topology at a reshape level. */
using ReshapeSubdivCoarsePositionCb = void(
    const MultiresReshapeSmoothContext *reshape_smooth_context, const Vertex *vert, float3 &r_P);

/* The final callback reads stored positions only. The original callback also
 * enters a surface evaluator and deliberately remains serial in V01. */
static void reshape_subdiv_refine_final_P(
    const MultiresReshapeSmoothContext *reshape_smooth_context, const Vertex *vert, float3 &r_P);
static void reshape_subdiv_refine_orig_P(
    const MultiresReshapeSmoothContext *reshape_smooth_context, const Vertex *vert, float3 &r_P);

/* Refine subdivision surface topology at a reshape level for new coarse vertices positions. */
static void reshape_subdiv_refine(const MultiresReshapeSmoothContext *reshape_smooth_context,
                                  ReshapeSubdivCoarsePositionCb coarse_position_cb)
{
  /* SUBDIV_REFINE_SERIAL_BATCH_V1: bounded buffer, serial callbacks and upload. */
  bke::subdiv::Subdiv *reshape_subdiv = reshape_smooth_context->reshape_subdiv;
  const int num_vertices = reshape_smooth_context->geometry.vertices.size();
  reshape_subdiv->invalidate_global_frame_v01();
  constexpr int batch_size = 4096;
  Array<float> positions(std::min(num_vertices, batch_size) * 3);

  /* V08-B is experimental; V08-A probe takes precedence and never skips
   * the original callback. Both retain identical upload batches and refine. */
  const auto &r = *reshape_smooth_context->reshape_context;
  const bool original = r.detached_subdivision_v01 &&
                        coarse_position_cb == reshape_subdiv_refine_orig_P;
  const bool observe = original &&
                       subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_ORIGINAL_PROBE_V08");
  const bool reuse_requested = original &&
                       subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_ORIGINAL_XYZ_V08");
  auto *probe = (observe || reuse_requested) ? reshape_smooth_context->active_cache_v08 : nullptr;
  const uint64_t bytes = uint64_t(num_vertices) * 3 * sizeof(float);
  constexpr uint64_t budget = uint64_t(128) * 1024 * 1024;
  bool capture = false, compare = false, reuse = false;
  int64_t mismatch_vertices = 0;
  double prepare_seconds = 0.0, upload_seconds = 0.0, refine_seconds = 0.0;
  if (probe && num_vertices > 0 && bytes <= budget && !r.orig.mdisps &&
      !r.orig.grid_paint_masks && !r.need_free_subdiv &&
      r.top.level == r.reshape.level + 1 &&
      reshape_smooth_context->smoothing_type == MultiresSubdivideModeType::CatmullClark &&
      subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_COARSE_REUSE_V02") &&
      subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_COMBINED_V05")) {
    if (!probe->original_xyz_valid_v08) {
      try {
        probe->original_xyz_v08.resize(size_t(num_vertices) * 3);
        capture = true;
      }
      catch (const std::bad_alloc &) {
        probe->clear_original_xyz_v08();
      }
      catch (const std::length_error &) {
        probe->clear_original_xyz_v08();
      }
    }
    else {
      const bool identity = probe->original_base_v08 == r.subdiv &&
                            probe->original_reshape_v08 == reshape_subdiv &&
                            probe->original_xyz_v08.size() == size_t(num_vertices) * 3;
      compare = identity && observe;
      reuse = identity && reuse_requested && !observe;
    }
  }

  for (int first = 0; first < num_vertices; first += batch_size) {
    const int count = std::min(num_vertices - first, batch_size);
    const auto fill_positions = [&](const IndexRange range) {
    for (const int j : range) {
      const Vertex *vert = &reshape_smooth_context->geometry.vertices[first + j];
      float3 P;
      coarse_position_cb(reshape_smooth_context, vert, P);
      positions[j * 3] = P[0];
      positions[j * 3 + 1] = P[1];
      positions[j * 3 + 2] = P[2];
    }
    };
    /* Final coordinates only read immutable displacement grids. Keep evaluator
     * calls and uploads serial; original coordinates may enter an evaluator. */
    const double prepare_start = observe ? BLI_time_now_seconds() : 0.0;
    if (reuse) {
      std::memcpy(positions.data(),
                  probe->original_xyz_v08.data() + size_t(first) * 3,
                  size_t(count) * 3 * sizeof(float));
    }
    else if (coarse_position_cb == reshape_subdiv_refine_final_P) {
      threading::parallel_for(IndexRange(count), 512, fill_positions);
    }
    else {
      fill_positions(IndexRange(count));
    }
    if (observe) {
      prepare_seconds += BLI_time_now_seconds() - prepare_start;
    }
    if (capture || compare) {
      float *reference = probe->original_xyz_v08.data() + size_t(first) * 3;
      const size_t batch_bytes = size_t(count) * 3 * sizeof(float);
      if (capture) {
        std::memcpy(reference, positions.data(), batch_bytes);
      }
      else if (std::memcmp(reference, positions.data(), batch_bytes) != 0) {
        for (int j = 0; j < count; ++j) {
          mismatch_vertices += std::memcmp(reference + j * 3,
                                           positions.data() + j * 3,
                                           3 * sizeof(float)) != 0;
        }
      }
    }
    const double upload_start = observe ? BLI_time_now_seconds() : 0.0;
    reshape_subdiv->evaluator->eval_output->setCoarsePositions(
        positions.data(), first, count);
    if (observe) {
      upload_seconds += BLI_time_now_seconds() - upload_start;
    }
  }
  const double refine_start = observe ? BLI_time_now_seconds() : 0.0;
  reshape_subdiv->evaluator->eval_output->refine();
  reshape_subdiv->global_frame_revision.refined();
  if (capture) {
    probe->original_base_v08 = r.subdiv;
    probe->original_reshape_v08 = reshape_subdiv;
    probe->original_xyz_valid_v08 = true;
  }
  if (reuse_requested && subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
    std::printf("[SUBDIVIDE_ORIGINAL_XYZ_V08] state=%s vertices=%d bytes=%llu\n",
                reuse ? "HIT" : (capture ? "BUILD" : "BYPASS"),
                num_vertices, static_cast<unsigned long long>(capture || reuse ? bytes : 0));
  }
  if (observe) {
    refine_seconds = BLI_time_now_seconds() - refine_start;
    std::printf("[SUBDIVIDE_ORIGINAL_PROBE_V08] state=%s vertices=%d bytes=%llu "
                "mismatch_vertices=%lld prepare_ms=%.3f upload_ms=%.3f refine_ms=%.3f\n",
                capture ? "CAPTURE" : (compare ? "COMPARE" : "BYPASS"),
                num_vertices, static_cast<unsigned long long>(capture || compare ? bytes : 0),
                static_cast<long long>(mismatch_vertices), prepare_seconds * 1000.0,
                upload_seconds * 1000.0, refine_seconds * 1000.0);
    std::fflush(stdout);
    if (compare && mismatch_vertices != 0) {
      probe->clear_original_xyz_v08();
    }
  }
}

BLI_INLINE const GridCoord *reshape_subdiv_refine_vert_grid_coord(const Vertex *vert)
{
  if (vert->grid_coords.is_empty()) {
    /* This is a loose vertex, the coordinate is not important. */
    /* TODO(sergey): Once the subdiv_foreach() supports properly ignoring loose elements this
     * should become an assert instead. */
    return nullptr;
  }
  /* NOTE: All grid coordinates will point to the same object position, so can be simple and use
   * first grid coordinate. */
  return &vert->grid_coords[0];
}

/* Version of reshape_subdiv_refine() which uses coarse position from original grids. */
static void reshape_subdiv_refine_orig_P(
    const MultiresReshapeSmoothContext *reshape_smooth_context, const Vertex *vert, float3 &r_P)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;
  const GridCoord *grid_coord = reshape_subdiv_refine_vert_grid_coord(vert);

  /* Check whether this is a loose vertex. */
  if (grid_coord == nullptr) {
    r_P = float3(0.0f);
    return;
  }

  float3 limit_P;
  float3x3 tangent_matrix;
  multires_reshape_evaluate_base_mesh_limit_at_grid(
      reshape_context, grid_coord, limit_P, tangent_matrix);

  const ReshapeConstGridElement orig_grid_element =
      multires_reshape_orig_grid_element_for_grid_coord(reshape_context, grid_coord);

  const float3 D = math::transform_direction(tangent_matrix, orig_grid_element.displacement);

  r_P = limit_P + D;
}
static void reshape_subdiv_refine_orig(const MultiresReshapeSmoothContext *reshape_smooth_context)
{
  reshape_subdiv_refine(reshape_smooth_context, reshape_subdiv_refine_orig_P);
}

/* Version of reshape_subdiv_refine() which uses coarse position from final grids. */
static void reshape_subdiv_refine_final_P(
    const MultiresReshapeSmoothContext *reshape_smooth_context, const Vertex *vert, float3 &r_P)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;
  const GridCoord *grid_coord = reshape_subdiv_refine_vert_grid_coord(vert);

  /* Check whether this is a loose vertex. */
  if (grid_coord == nullptr) {
    r_P = float3(0.0f);
    return;
  }

  const ReshapeGridElement grid_element = multires_reshape_grid_element_for_grid_coord(
      reshape_context, grid_coord);

  /* NOTE: At this point in reshape/propagate pipeline grid displacement is actually storing object
   * vertices coordinates. */
  r_P = *grid_element.displacement;
}
static void reshape_subdiv_refine_final(const MultiresReshapeSmoothContext *reshape_smooth_context)
{
  reshape_subdiv_refine(reshape_smooth_context, reshape_subdiv_refine_final_P);
}

static void reshape_subdiv_evaluate_limit_at_grid(
    const MultiresReshapeSmoothContext *reshape_smooth_context,
    const PTexCoord *ptex_coord,
    const GridCoord *grid_coord,
    float3 &limit_P,
    float3x3 &r_tangent_matrix)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;

  float3 dPdu;
  float3 dPdv;
  bke::subdiv::eval_limit_point_and_derivatives(reshape_smooth_context->reshape_subdiv,
                                                ptex_coord->ptex_face_index,
                                                ptex_coord->u,
                                                ptex_coord->v,
                                                limit_P,
                                                dPdu,
                                                dPdv);

  const int face_index = multires_reshape_grid_to_face_index(reshape_context,
                                                             grid_coord->grid_index);
  const int corner = multires_reshape_grid_to_corner(reshape_context, grid_coord->grid_index);
  multires_reshape_tangent_matrix_for_corner(
      reshape_context, face_index, corner, dPdu, dPdv, r_tangent_matrix);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Linearly interpolated data
 * \{ */

static LinearGridElement linear_grid_element_orig_get(
    const MultiresReshapeSmoothContext *reshape_smooth_context, const GridCoord *grid_coord)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;
  const ReshapeConstGridElement orig_grid_element =
      multires_reshape_orig_grid_element_for_grid_coord(reshape_context, grid_coord);

  LinearGridElement linear_grid_element;
  linear_grid_element_init(&linear_grid_element);

  linear_grid_element.mask = orig_grid_element.mask;

  return linear_grid_element;
}

static LinearGridElement linear_grid_element_final_get(
    const MultiresReshapeSmoothContext *reshape_smooth_context, const GridCoord *grid_coord)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;
  const ReshapeGridElement final_grid_element = multires_reshape_grid_element_for_grid_coord(
      reshape_context, grid_coord);

  LinearGridElement linear_grid_element;
  linear_grid_element_init(&linear_grid_element);

  if (final_grid_element.mask != nullptr) {
    linear_grid_element.mask = *final_grid_element.mask;
  }

  return linear_grid_element;
}

/* Interpolate difference of the linear data.
 *
 * Will access final data and original data at the grid elements at the reshape level,
 * calculate difference between final and original, and linearly interpolate to get value at the
 * top level. */
static void linear_grid_element_delta_interpolate(
    const MultiresReshapeSmoothContext *reshape_smooth_context,
    const GridCoord *grid_coord,
    LinearGridElement *result)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;

  const int reshape_level = reshape_context->reshape.level;
  const int reshape_level_grid_size = bke::subdiv::grid_size_from_level(reshape_level);
  const int reshape_level_grid_size_1 = reshape_level_grid_size - 1;
  const float reshape_level_grid_size_1_inv = 1.0f / float(reshape_level_grid_size_1);

  const float x_f = grid_coord->u * reshape_level_grid_size_1;
  const float y_f = grid_coord->v * reshape_level_grid_size_1;

  const int x_i = x_f;
  const int y_i = y_f;
  const int x_n_i = (x_i == reshape_level_grid_size - 1) ? (x_i) : (x_i + 1);
  const int y_n_i = (y_i == reshape_level_grid_size - 1) ? (y_i) : (y_i + 1);

  const int corners_int_coords[4][2] = {{x_i, y_i}, {x_n_i, y_i}, {x_n_i, y_n_i}, {x_i, y_n_i}};

  LinearGridElement corner_elements[4];
  for (int i = 0; i < 4; ++i) {
    GridCoord corner_grid_coord;
    corner_grid_coord.grid_index = grid_coord->grid_index;
    corner_grid_coord.u = corners_int_coords[i][0] * reshape_level_grid_size_1_inv;
    corner_grid_coord.v = corners_int_coords[i][1] * reshape_level_grid_size_1_inv;

    const LinearGridElement orig_element = linear_grid_element_orig_get(reshape_smooth_context,
                                                                        &corner_grid_coord);
    const LinearGridElement final_element = linear_grid_element_final_get(reshape_smooth_context,
                                                                          &corner_grid_coord);
    linear_grid_element_sub(&corner_elements[i], &final_element, &orig_element);
  }

  const float u = x_f - x_i;
  const float v = y_f - y_i;
  const float weights[4] = {(1.0f - u) * (1.0f - v), u * (1.0f - v), u * v, (1.0f - u) * v};

  linear_grid_element_interpolate(result, corner_elements, weights);
}

static void evaluate_linear_delta_grids(MultiresReshapeSmoothContext *reshape_smooth_context)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;
  if (reshape_context->preserve_paint_mask || !reshape_context->grid_paint_masks) {
    return;
  }
  const int num_grids = reshape_context->num_grids;
  const int top_level = reshape_context->top.level;

  linear_grids_allocate(&reshape_smooth_context->linear_delta_grids, num_grids, top_level);

  foreach_toplevel_grid_coord(reshape_smooth_context,
                              [&](const PTexCoord * /*ptex_coord*/, const GridCoord *grid_coord) {
                                LinearGridElement *linear_delta_element = linear_grid_element_get(
                                    &reshape_smooth_context->linear_delta_grids, grid_coord);

                                linear_grid_element_delta_interpolate(
                                    reshape_smooth_context, grid_coord, linear_delta_element);
                              });
}

static void propagate_linear_data_delta(MultiresReshapeSmoothContext *reshape_smooth_context,
                                        ReshapeGridElement *final_grid_element,
                                        const GridCoord *grid_coord)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;
  if (reshape_context->preserve_paint_mask || !reshape_context->grid_paint_masks) {
    return;
  }

  LinearGridElement *linear_delta_element = linear_grid_element_get(
      &reshape_smooth_context->linear_delta_grids, grid_coord);

  const ReshapeConstGridElement orig_grid_element =
      multires_reshape_orig_grid_element_for_grid_coord(reshape_context, grid_coord);

  if (final_grid_element->mask != nullptr) {
    *final_grid_element->mask = clamp_f(
        orig_grid_element.mask + linear_delta_element->mask, 0.0f, 1.0f);
  }
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Evaluation of base surface
 * \{ */

static void evaluate_base_surface_grids(MultiresReshapeSmoothContext *reshape_smooth_context)
{
  foreach_toplevel_grid_coord(
      reshape_smooth_context, [&](const PTexCoord *ptex_coord, const GridCoord *grid_coord) {
        float3 limit_P;
        float3x3 tangent_matrix;
        reshape_subdiv_evaluate_limit_at_grid(
            reshape_smooth_context, ptex_coord, grid_coord, limit_P, tangent_matrix);

        base_surface_grids_write(reshape_smooth_context, grid_coord, limit_P, tangent_matrix);
      });
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Evaluation of new surface
 * \{ */

/* Evaluate final position of the original (pre-sculpt-edit) point position at a given grid
 * coordinate. */
static void evaluate_final_original_point(
    const MultiresReshapeSmoothContext *reshape_smooth_context,
    const GridCoord *grid_coord,
    float3 &r_orig_final_P)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;

  /* Element of an original MDISPS grid. */
  const ReshapeConstGridElement orig_grid_element =
      multires_reshape_orig_grid_element_for_grid_coord(reshape_context, grid_coord);

  /* Limit surface of the base mesh. */
  float3 base_mesh_limit_P;
  float3x3 base_mesh_tangent_matrix;
  multires_reshape_evaluate_base_mesh_limit_at_grid(
      reshape_context, grid_coord, base_mesh_limit_P, base_mesh_tangent_matrix);

  /* Convert original displacement from tangent space to object space. */
  const float3 orig_displacement = math::transform_direction(base_mesh_tangent_matrix,
                                                             orig_grid_element.displacement);

  /* Final point = limit surface + displacement. */
  r_orig_final_P = base_mesh_limit_P + orig_displacement;
}

static void evaluate_higher_grid_positions_with_details(
    MultiresReshapeSmoothContext *reshape_smooth_context)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;
  foreach_toplevel_grid_coord(
      reshape_smooth_context, [&](const PTexCoord *ptex_coord, const GridCoord *grid_coord) {
        /* Detail was computed from original grids before refining final positions. */
        const SurfacePoint *orig_sculpt_point = base_surface_grids_read(reshape_smooth_context,
                                                                        grid_coord);
        const float3 &original_detail_delta_tangent = orig_sculpt_point->detail_delta_tangent;

        /* Limit surface of smoothed (subdivided) edited sculpt level. */
        float3 smooth_limit_P;
        float3x3 smooth_tangent_matrix;
        reshape_subdiv_evaluate_limit_at_grid(
            reshape_smooth_context, ptex_coord, grid_coord, smooth_limit_P, smooth_tangent_matrix);

        /* Add original detail to the smoothed surface. */
        float3 smooth_delta = reshape_smooth_context->stable_detail_transport ?
            multires_stable_detail::decode(smooth_tangent_matrix, original_detail_delta_tangent) :
            math::transform_direction(smooth_tangent_matrix, original_detail_delta_tangent);

        /* Grid element of the result.
         *
         * NOTE: Displacement is storing object space coordinate. */
        ReshapeGridElement grid_element = multires_reshape_grid_element_for_grid_coord(
            reshape_context, grid_coord);

        *grid_element.displacement = smooth_limit_P + smooth_delta;

        /* Propagate non-coordinate data. */
        if (!reshape_context->regional_active_v03) {
          propagate_linear_data_delta(reshape_smooth_context, &grid_element, grid_coord);
        }
      });
}

static void evaluate_higher_grid_positions(MultiresReshapeSmoothContext *reshape_smooth_context)
{
  const MultiresReshapeContext *reshape_context = reshape_smooth_context->reshape_context;
  foreach_toplevel_grid_coord(
      reshape_smooth_context, [&](const PTexCoord *ptex_coord, const GridCoord *grid_coord) {
        bke::subdiv::Subdiv *reshape_subdiv = reshape_smooth_context->reshape_subdiv;

        ReshapeGridElement grid_element = multires_reshape_grid_element_for_grid_coord(
            reshape_context, grid_coord);

        /* Surface. */
        const float3 P = bke::subdiv::eval_limit_point(
            reshape_subdiv, ptex_coord->ptex_face_index, ptex_coord->u, ptex_coord->v);

        *grid_element.displacement = P;

        /* Propagate non-coordinate data. */
        propagate_linear_data_delta(reshape_smooth_context, &grid_element, grid_coord);
      });
}

/* SUBDIVIDE_REGIONAL_EXECUTE_V03: only compact Subdivide unit-layer work.
 * Coordinate calculations are native. We skip whole grids only after deriving
 * a conservative closure from the actual evaluator's topology. */
static bool subdivide_regional_prepare_v03(MultiresReshapeSmoothContext *work)
{
  const auto &r = *work->reshape_context;
  const MultiresSculptLayer *layer = r.regional_source_layer_v03;
  if (!layer || r.regional_output_grids_v03.size() != r.num_grids ||
      !work->reshape_subdiv->settings.is_adaptive || r.orig.mdisps ||
      r.orig.grid_paint_masks || r.top.level != r.reshape.level + 1 ||
      layer->level != r.reshape.level || layer->grids_num != r.num_grids || !layer->disps)
  {
    return false;
  }
  const int old_side = bke::subdiv::grid_size_from_level(layer->level);
  for (int g = 0; g < r.num_grids; ++g) {
    const MDisps &grid = layer->disps[g];
    if (grid.level != layer->level || grid.totdisp != old_side * old_side) {
      return false;
    }
  }
  std::vector<unsigned char> changed(work->geometry.vertices.size(), 0);
  for (int v = 0; v < int(work->geometry.vertices.size()); ++v) {
    for (const GridCoord &coord : work->geometry.vertices[v].grid_coords) {
      if (coord.grid_index < 0 || coord.grid_index >= r.num_grids) {
        return false;
      }
      const MDisps &grid = layer->disps[coord.grid_index];
      if (!grid.disps) {
        continue;
      }
      const int x = int(std::lround(coord.u * (old_side - 1)));
      const int y = int(std::lround(coord.v * (old_side - 1)));
      if (x < 0 || y < 0 || x >= old_side || y >= old_side) {
        return false;
      }
      const float *delta = grid.disps[y * old_side + x];
      for (int a = 0; a < 3; ++a) {
        if (!std::isfinite(delta[a])) {
          return false;
        }
        if (delta[a] != 0.0f) {
          changed[v] = 1;
        }
      }
    }
  }
  const auto &refiner = *work->reshape_subdiv->topology_refiner->topology_refiner;
  const auto *patches = work->reshape_subdiv->evaluator->patch_table;
  if (!patches) {
    return false;
  }
  std::vector<unsigned char> faces;
  /* Independent V10-B flag. The 32 MiB retained workspace is disabled
   * when both V08 caches/probes are requested, preserving the aggregate
   * 512 MiB experimental retained-payload ceiling. */
  auto *cache = work->active_cache_v08;
  const bool xyz_requested =
      subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_ORIGINAL_PROBE_V08") ||
      subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_ORIGINAL_XYZ_V08");
  const bool detail_requested =
      subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_DETAIL_CACHE_V08");
  auto *scratch = cache && r.detached_subdivision_v01 &&
                          !(xyz_requested && detail_requested) &&
                          subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_SUPPORT_SCRATCH_V10") ?
                      &cache->support_scratch_v10 : nullptr;
  const size_t before = scratch ? scratch->retained_bytes() : 0;
  const bool detected = multires_subdivide_support_v03::detect(
      refiner, *patches, changed, faces, scratch);
  if (scratch && subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
    std::printf("[SUBDIVIDE_SUPPORT_SCRATCH_V10] before_bytes=%zu after_bytes=%zu ok=%d\n",
                before, scratch->retained_bytes(), int(detected));
  }
  if (!detected || faces.size() != size_t(work->geometry.faces().size()))
  {
    return false;
  }
  std::vector<int8_t> grids(r.num_grids, 0);
  int affected_faces = 0;
  for (int f = 0; f < int(faces.size()); ++f) {
    if (!faces[f]) {
      continue;
    }
    const int grid = get_face_grid_index(work, work->geometry.faces()[f]);
    if (grid < 0 || grid >= r.num_grids) {
      return false;
    }
    grids[grid] = 1;
    ++affected_faces;
  }
  const int active = int(std::count(grids.begin(), grids.end(), int8_t(1)));
  if (active * int64_t(5) > int64_t(r.num_grids) * 3) {
    return false; /* Dense support: preserve the full native path. */
  }
  for (int g = 0; g < r.num_grids; ++g) {
    r.regional_output_grids_v03[g] = grids[g];
  }
  r.regional_active_v03 = true;
  if (subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
    std::printf("[SUBDIVIDE_REGIONAL_V03] state=ACTIVE grids=%d/%d faces=%d/%d\n",
                active, r.num_grids, affected_faces, int(faces.size()));
  }
  return true;
}

static void subdivide_regional_smooth_v03(MultiresReshapeSmoothContext *work)
{
  /* V05 reuses only topology/evaluator ownership within this one transaction.
   * It never retains the global base detail buffer. Both original and final
   * positions are still uploaded/refined for EVERY surface. */
  MultiresSubdivideLeaseV03 shared(*work, false);
  const char *trace_env = std::getenv("BLENDER_LAYER_RESP_TRACE");
  const bool trace = trace_env && trace_env[0] && trace_env[0] != '0';
  double phase_start = trace ? BLI_time_now_seconds() : 0.0;
  const auto phase = [&](const char *name) {
    if (trace) {
      const double now = BLI_time_now_seconds();
      std::printf("[SUBDIVIDE_REGIONAL_PHASE] phase=%s active=%d ms=%.3f\n",
                  name, int(work->reshape_context->regional_active_v03),
                  (now - phase_start) * 1000.0);
      std::fflush(stdout);
      phase_start = now;
    }
  };
  if (!shared.topology_hit) {
    geometry_create(work);
  }
  phase("geometry_create");
  if (!shared.topology_hit) {
    reshape_subdiv_create(work);
  }
  phase("evaluator_create");
  if (subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_COMBINED_V05") &&
      subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
    std::printf("[SUBDIVIDE_COMBINED_TOPOLOGY_V05] hit=%d base_cache=%d\n",
                int(shared.topology_hit), int(shared.detail_hit_v08));
  }
  const bool regional_active = subdivide_regional_prepare_v03(work);
  phase("regional_prepare");
  if (!regional_active) {
    if (subdivide_flag_v03("BLENDER_SCULPT_SUBDIVIDE_PROFILE")) {
      std::printf("[SUBDIVIDE_REGIONAL_V03] state=FALLBACK\n");
    }
    evaluate_linear_delta_grids(work);
  }
  phase("mask_interpolation");
  /* Unit-layer masks are discarded by compact Subdivide; the base surface's
   * complete mask propagation and final publication remain unchanged. */
  if (!shared.base_hit) {
    base_surface_grids_allocate(work);
    phase("detail_allocate");
    reshape_subdiv_refine_orig(work);
    phase("original_refine");
    evaluate_base_surface_grids(work);
    phase("detail_encode");
    shared.verify_detail_v08();
  }
  reshape_subdiv_refine_final(work);
  phase("edited_refine");
  evaluate_higher_grid_positions_with_details(work);
  phase("detail_decode");
  shared.completed = true;
}


#endif

/** \} */

/* -------------------------------------------------------------------- */
/** \name Entry point
 * \{ */

MultiresSubdivideSmoothCacheV03 *multires_subdivide_smooth_cache_create_v03()
{
#ifdef WITH_OPENSUBDIV
  return MEM_new<MultiresSubdivideSmoothCacheV03>(__func__);
#else
  return nullptr;
#endif
}

void multires_subdivide_smooth_cache_free_v03(MultiresSubdivideSmoothCacheV03 *cache)
{
#ifdef WITH_OPENSUBDIV
  if (cache) {
    MEM_delete(cache);
  }
#else
  UNUSED_VARS(cache);
#endif
}

void multires_reshape_smooth_object_grids_with_details(
    const MultiresReshapeContext *reshape_context)
{
#ifdef WITH_OPENSUBDIV
  const int level_difference = (reshape_context->top.level - reshape_context->reshape.level);
  if (level_difference == 0) {
    /* Early output. */
    return;
  }

  const MultiresSubdivideModeType smoothing_type = reshape_context->subdiv->settings.is_simple ?
                                                       MultiresSubdivideModeType::Simple :
                                                       MultiresSubdivideModeType::CatmullClark;
  MultiresReshapeSmoothContext reshape_smooth_context(reshape_context, smoothing_type);
  if (reshape_context->regional_source_layer_v03) {
    subdivide_regional_smooth_v03(&reshape_smooth_context);
    return;
  }
  MultiresSubdivideLeaseV03 shared(reshape_smooth_context, true);
  const char *trace_env = std::getenv("BLENDER_LAYER_RESP_TRACE");
  const bool trace = trace_env && trace_env[0] && trace_env[0] != '0';
  double phase_start = trace ? BLI_time_now_seconds() : 0.0;
  const auto phase = [&](const char *name) {
    if (trace) {
      const double now = BLI_time_now_seconds();
      std::printf("[LOWER_RESHAPE_PHASE] phase=%s preserve_mask=%d ms=%.3f\n",
                  name, int(reshape_context->preserve_paint_mask),
                  (now - phase_start) * 1000.0);
      std::fflush(stdout);
      phase_start = now;
    }
  };
  if (!shared.topology_hit) {
    geometry_create(&reshape_smooth_context);
  }
  phase("geometry_create");
  evaluate_linear_delta_grids(&reshape_smooth_context);
  phase("mask_interpolation");
  if (!shared.topology_hit) {
    reshape_subdiv_create(&reshape_smooth_context);
  }
  phase("evaluator_create");
  if (!shared.base_hit) {
    base_surface_grids_allocate(&reshape_smooth_context);
    phase("detail_allocate");
    reshape_subdiv_refine_orig(&reshape_smooth_context);
    phase("original_refine");
    evaluate_base_surface_grids(&reshape_smooth_context);
    phase("detail_encode");
  }

  reshape_subdiv_refine_final(&reshape_smooth_context);
  phase("edited_refine");
  evaluate_higher_grid_positions_with_details(&reshape_smooth_context);
  phase("detail_decode");
  shared.completed = true;
#else
  UNUSED_VARS(reshape_context);
#endif
}

void multires_reshape_smooth_object_grids(const MultiresReshapeContext *reshape_context,
                                          const MultiresSubdivideModeType mode)
{
#ifdef WITH_OPENSUBDIV
  const int level_difference = (reshape_context->top.level - reshape_context->reshape.level);
  if (level_difference == 0) {
    /* Early output. */
    return;
  }

  MultiresReshapeSmoothContext reshape_smooth_context(reshape_context, mode);
  MultiresSubdivideLeaseV03 shared(reshape_smooth_context, false);
  if (!shared.topology_hit) {
    geometry_create(&reshape_smooth_context);
  }
  evaluate_linear_delta_grids(&reshape_smooth_context);
  if (!shared.topology_hit) {
    reshape_subdiv_create(&reshape_smooth_context);
  }

  reshape_subdiv_refine_final(&reshape_smooth_context);
  evaluate_higher_grid_positions(&reshape_smooth_context);
  shared.completed = true;
#else
  UNUSED_VARS(reshape_context, mode);
#endif
}

/** \} */

}  // namespace blender

namespace blender {
bool multires_reshape_regional_object_to_tangent_v03(const MultiresReshapeContext *r)
{
#ifdef WITH_OPENSUBDIV
  if (!r->regional_active_v03) {
    return false;
  }
  const int side = r->top.grid_size;
  const float inv = 1.0f / float(side - 1);
  threading::parallel_for(IndexRange(r->num_grids), 1, [&](const IndexRange range) {
    for (const int grid : range) {
      if (!r->regional_output_grids_v03[grid]) {
        continue;
      }
      for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
          GridCoord coord;
          coord.grid_index = grid;
          coord.u = float(x) * inv;
          coord.v = float(y) * inv;
          float3 p;
          float3x3 frame;
          multires_reshape_evaluate_base_mesh_limit_at_grid(r, &coord, p, frame);
          ReshapeGridElement element = multires_reshape_grid_element_for_grid_coord(r, &coord);
          const float3 delta = *element.displacement - p;
          *element.displacement = math::transform_direction(math::invert(frame), delta);
        }
      }
    }
  });
  return true;
#else
  UNUSED_VARS(r);
  return false;
#endif
}
}  // namespace blender
