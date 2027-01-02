/* SPDX-FileCopyrightText: 2012-2025 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup render
 *
 * Baker from the Multires
 * =======================
 *
 * This file is an implementation of a special baking mode which bakes data (normals, displacement)
 * from the highest multi-resolution level to the current viewport subdivision level.
 *
 * The initial historical reasoning for having such baker was:
 * - Lower memory footprint than the regular baker.
 * - Performance (due to lower overhead compared to the regular baker at that time).
 * - Ease of use: no need to have explicit object to define cage.
 * Over the time some of these points became less relevant, but the ease of use is still there.
 *
 * The general idea of the algorithm is pretty simple:
 * - Rasterize UV of the mesh at the bake level.
 * - For every UV pixel that is rasterized, figure out attributes on the bake level mesh and the
 *   highest subdivision multi-resolution level (such as normal, position).
 * - Do the math (like convert normal to the tangent space),
 * - Write pixel to the image.
 *
 * SubdivCCG is used to access attributes at the highest multi-resolution subdivision level.
 *
 * The core rasterization logic works on triangles and those triangles are fed to the rasterizer in
 * a way that makes it easy to sample attributes in the SubdivCCG:
 * - Triangle knows which CCG index it corresponds to (triangle never covers multiple grids).
 * - It also knows UV coordinates of its vertices within that grid.
 *
 * The way triangles are calculated when baking to the base level is pretty straightforward:
 * - Triangles are actually calculated from a quad.
 * - Quad vertices align with the grid vertices.
 * This means that the top level loop iterates over face corners, calculates quad for the grids,
 * and passes it to the triangle rasterization.
 *
 * When baking to a non-0 subdivision level a special trick is used to know grid index and its UV
 * coordinates in the base mesh: for every loop in the bake-level mesh the algorithm calculates
 * this information using subdiv's foreach logic. This assumes that the bake level mesh is
 * calculated using the same foreach logic.
 *
 * Use low resolution mesh
 * -----------------------
 *
 * This is a special option for the displacement baker.
 *
 * When it is ON: displacement is calculated between the multi-resolution at the highest
 * subdivision level and the bake-level mesh.
 *
 * When it is OFF: displacement is calculated between the multi-resolution at the highest
 * subdivision level and a mesh which is created from the bake level mesh by subdividing it further
 * to reach the same subdivision level of the highest multi-resolution level. Additionally, the
 * texture UV, and UV tangents are used from this "special" mesh.
 *
 * Possible optimizations
 * ----------------------
 *
 * - Reuse mesh from the viewport as bake-level mesh.
 *
 *   It could be a bit challenging since mesh could be in sculpt mode, where it has own SubdivCCG
 *   and does not have UV map on the subdivided state. Additionally, it will make it harder to
 *   calculate tangent space as well.
 */

#include "RE_multires_bake.h"

#include <cstring>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

#if (defined(__GNUC__) || defined(__clang__)) && !defined(_MSC_VER) && \
    (defined(__x86_64__) || defined(__i386__))
#  include <immintrin.h>
#  define BSE_BAKE_AVX2_TARGET 1
#endif

#ifdef BSE_BAKE_MSVC_AVX2
#  include <intrin.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

#include "DNA_image_types.h"
#include "DNA_mesh_types.h"
#include "DNA_modifier_types.h"

#include "BLI_array.hh"
#include "BLI_function_ref.hh"
#include "BLI_listbase.h"
#include "BLI_map.hh"
#include "BLI_math_base.hh"
#include "BLI_math_geom.h"
#include "BLI_math_matrix.hh"
#include "BLI_math_vector.hh"
#include "BLI_span.hh"
#include "BLI_path_utils.hh"
#include "BLI_task.hh"
#include "BLI_threads.h"

#include "BKE_attribute.hh"
#include "BKE_attribute_storage.hh"
#include "BKE_customdata.hh"
#include "BKE_global.hh"
#include "BKE_image.hh"
#include "BKE_lib_id.hh"
#include "BKE_mesh.hh"
#include "BKE_mesh_tangent.hh"
#include "BKE_multires.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_ccg.hh"
#include "BKE_subdiv_eval.hh"
#include "BKE_subdiv_foreach.hh"
#include "BKE_subdiv_mesh.hh"

#include "IMB_imbuf.hh"
#include "IMB_imbuf_types.hh"

#include "DEG_depsgraph.hh"

#include "RE_texture_margin.h"

namespace blender {
#ifdef BSE_BAKE_MSVC_AVX2
namespace render {
unsigned int multires_bake_avx2_coverage(const float *x, const float *y);
void multires_bake_avx2_grid(const float *u, const float *v,
                             const float *gx, const float *gy, float *x, float *y);
unsigned int multires_bake_avx2_resolve_coverage_grid(
    const float *x, const float *y, double a, double b, double c, double d,
    double det, float *u, float *v, const float *gx, const float *gy,
    float *grid_x, float *grid_y);
unsigned int multires_bake_avx2_resolve_coverage_grid_axes(
    const float *x, const float *y, double a, double b, double c, double d,
    double det, float *u, float *v, const float *gx, const float *gy,
    float *grid_x, float *grid_y);
unsigned int multires_bake_avx2_resolve_coverage(const float *x, const float *y,
                                                double a, double b, double c, double d,
                                                double det, float *u, float *v);
void multires_bake_avx2_resolve(const float *x, const float *y, double a, double b,
                               double c, double d, double det, float *u, float *v);
}
#endif


bool RE_multires_bake_source_supported(const MultiresModifierData &mmd)
{
  if (!bke::multires_layers::correction_stage_present(mmd)) {
    return true;
  }
  /* Lower-level displaced mesh conversion has no general corrected shared
   * sample contract yet. L0 uses the original cage as its reference.
   * Keep this exact-level high CCG route background-only until native tests
   * qualify the baked pixels, and never silently drop Axis/Low terms. */
  const char *enabled=std::getenv("BLENDER_MULTIRES_BAKE_CORRECTED_L0_R05");
  return G.background && BLI_thread_is_main() && enabled &&
         enabled[0]=='1' && enabled[1]=='\0' && mmd.lvl==0 &&
         mmd.totlvl>=2 && mmd.totlvl<=9 &&
         !mmd.sculpt_displacement_enabled && !mmd.sculpt_shrinkwrap_enabled;
}

namespace render {
namespace {

namespace subdiv = bke::subdiv;

/* -------------------------------------------------------------------- */
/** \name Math utilities that should actually be in the BLI
 * The only reason they are here is that there is currently no great place to put them to.
 * \{ */

template<class T> T interp_barycentric_triangle(const T data[3], const float2 &uv)
{
  return data[0] * uv.x + data[1] * uv.y + data[2] * (1.0f - uv.x - uv.y);
}

template<class T>
T interp_bilinear_quad(
    const float u, const float v, const T &p0, const T &p1, const T &p2, const T &p3)
{
  const float w0 = (1 - u) * (1 - v);
  const float w1 = u * (1 - v);
  const float w2 = u * v;
  const float w3 = (1 - u) * v;

  return p0 * w0 + p1 * w1 + p2 * w2 + p3 * w3;
}

float2 resolve_tri_uv(const float2 &st, const float2 &st0, const float2 &st1, const float2 &st2)
{
  float2 uv;
  resolve_tri_uv_v2(uv, st, st0, st1, st2);
  return uv;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Implementation of data accessor from the subdiv
 * \{ */

static bool bake_vse_flag(const char *name);
static inline bool bake_vse_flag_literal(const char *name, bool native_default);

/* FIX17-A02: only cache explicitly selected hot switches. The opt-in is
 * process-scoped, like the existing FIX04 collector cache. With it disabled,
 * the original dynamic environment reads remain available. */
struct BakeHotFlagsFix17 {
  bool grid_cell;
  bool sample_reuse;
  bool normal_sample_reuse;
  bool pixel_trace;
  bool vector_center;
  bool shared_center;
  bool shared_grid_cell;
  bool scalar_center_only;
  bool scalar_uv_axes;
  bool owner_reject;
  bool center_reuse;
  bool uv_center_reuse;
};

static inline bool bake_hot_flag_fix17(bool BakeHotFlagsFix17::*member, const char *name)
{
  static const bool enabled = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_CACHE_FLAGS_FIX17", true);
  if (!enabled) {
    return bake_vse_flag(name);
  }
  static const BakeHotFlagsFix17 flags = {
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_GRID_CELL_FIX16", true),
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SAMPLE_REUSE_FIX04", true),
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_NORMAL_SAMPLE_REUSE_FIX16", true),
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_PIXEL_TRACE_FIX09", false),
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_VECTOR_CENTER_FIX04", true),
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SHARED_CENTER_FIX04", true),
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SHARED_GRID_CELL_FIX16", true),
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SCALAR_CENTER_ONLY_FIX16", true),
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SCALAR_UV_AXES_FIX16", true),
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UV_OWNER_REJECT_FIX16", true),
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_CENTER_REUSE_FIX04", true),
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UV_CENTER_REUSE_FIX16", true),
  };
  return flags.*member;
}

/* Value-only interpolation descriptor: no borrowed grid storage. */
struct BakeGridCellFix16 {
  int64_t i0, i1, i2, i3;
  float w0, w1, w2, w3;

  static BakeGridCellFix16 prepare(const float2 uv, const int side_size)
  {
    const float2 xy = uv * (side_size - 1);
    const int x0 = int(xy.x);
    const int x1 = x0 >= side_size - 1 ? side_size - 1 : x0 + 1;
    const int y0 = int(xy.y);
    const int y1 = y0 >= side_size - 1 ? side_size - 1 : y0 + 1;
    const int64_t row0 = int64_t(y0) * side_size;
    const int64_t row1 = int64_t(y1) * side_size;
    const float u = xy.x - x0;
    const float v = xy.y - y0;
    return {row0 + x0, row0 + x1, row1 + x1, row1 + x0,
            (1 - u) * (1 - v), u * (1 - v), u * v, (1 - u) * v};
  }

  template<class T> T sample(const Span<T> data) const
  {
    const T p0 = data[i0];
    const T p1 = i1 == i0 ? p0 : data[i1];
    const T p3 = i3 == i0 ? p0 : data[i3];
    const T p2 = i2 == i1 ? p1 : (i2 == i3 ? p3 : data[i2]);
    return p0 * w0 + p1 * w1 + p2 * w2 + p3 * w3;
  }
};

template<class T> class Grid {
  Span<T> data_;
  int side_size_;

  T get_element(const int x, const int y) const
  {
    const int64_t index = int64_t(y) * side_size_ + x;
    return data_[index];
  }

 public:
  Grid(const Span<T> data, const int side_size) : data_(data), side_size_(side_size)
  {
    BLI_assert(data.size() == side_size_ * side_size_);
  }

  T sample(const float2 uv) const
  {
    if (bake_hot_flag_fix17(&BakeHotFlagsFix17::grid_cell, "BLENDER_MULTIRES_BAKE_GRID_CELL_FIX16")) {
      return BakeGridCellFix16::prepare(uv, side_size_).sample(data_);
    }
    const float2 xy = uv * (side_size_ - 1);

    const int x0 = int(xy.x);
    const int x1 = x0 >= (side_size_ - 1) ? (side_size_ - 1) : (x0 + 1);

    const int y0 = int(xy.y);
    const int y1 = y0 >= (side_size_ - 1) ? (side_size_ - 1) : (y0 + 1);

    const float u = xy.x - x0;
    const float v = xy.y - y0;

    return interp_bilinear_quad(
        u, v, get_element(x0, y0), get_element(x1, y0), get_element(x1, y1), get_element(x0, y1));
  }
};

/* Raster workers need only a sampled grid view. They cannot reach an
 * OpenSubdiv descriptor, a Sculpt Session or a mutable layer payload. */
struct BakeSampledSurface {
  int grid_size;
  int grid_area;
  int grids_num;
  Span<float3> positions;
  Span<float3> normals;
};

/* Move-only sample owner; views are produced on demand, never persisted
 * across an owner move or release. */
struct BakeOwnedSamples {
  int grid_size = 0, grid_area = 0, grids_num = 0;
  Array<float3> positions, normals;

  BakeOwnedSamples() = default;
  BakeOwnedSamples(const BakeOwnedSamples &) = delete;
  BakeOwnedSamples &operator=(const BakeOwnedSamples &) = delete;

  void take(SubdivCCG &ccg)
  {
    grid_size = ccg.grid_size;
    grid_area = ccg.grid_area;
    grids_num = ccg.grids_num;
    positions = std::move(ccg.positions);
    normals = std::move(ccg.normals);
  }
  BakeSampledSurface view() const
  {
    return {grid_size, grid_area, grids_num, positions.as_span(), normals.as_span()};
  }
  void clear()
  {
    positions = {};
    normals = {};
  }
};

static bool sampled_surface_valid(const BakeSampledSurface &samples, const eBakeType type)
{
  const int64_t expected_samples = int64_t(samples.grids_num) * samples.grid_area;
  return samples.grid_size >= 2 && samples.grid_size <= 4097 &&
         samples.grid_area == samples.grid_size * samples.grid_size &&
         samples.grids_num > 0 && samples.positions.size() == expected_samples &&
         (type != R_BAKE_NORMALS || samples.normals.size() == expected_samples);
}

static BakeSampledSurface sampled_surface_view(const SubdivCCG &ccg)
{
  return {ccg.grid_size, ccg.grid_area, ccg.grids_num,
          ccg.positions.as_span(), ccg.normals.as_span()};
}

template<class T>
Grid<T> get_subdiv_ccg_grid(const BakeSampledSurface &subdiv_ccg, const int grid_index, const Span<T> data)
{
  const int64_t offset = int64_t(grid_index) * subdiv_ccg.grid_area;
  return Grid(Span(data.data() + offset, subdiv_ccg.grid_area), subdiv_ccg.grid_size);
}

float3 sample_position_on_subdiv_ccg(const BakeSampledSurface &subdiv_ccg,
                                     const int grid_index,
                                     const float2 grid_uv)
{
  const Grid<float3> grid = get_subdiv_ccg_grid(
      subdiv_ccg, grid_index, subdiv_ccg.positions);
  return grid.sample(grid_uv);
}

float3 sample_normal_on_subdiv_ccg(const BakeSampledSurface &subdiv_ccg,
                                   const int grid_index,
                                   const float2 grid_uv)
{
  /* TODO(sergey): Support flat normals.
   * It seems that the baker always used smooth interpolation for CCG. */
  const Grid<float3> grid = get_subdiv_ccg_grid(
      subdiv_ccg, grid_index, subdiv_ccg.normals);
  return grid.sample(grid_uv);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Storage of mesh arrays, for quicker access without any lookup
 * \{ */

struct MeshArrays {
  Span<float3> vert_positions;
  Span<float3> vert_normals;

  Span<int> corner_verts;
  Span<int3> corner_tris;
  Span<float3> corner_normals;

  Span<int> tri_faces;

  OffsetIndices<int> faces;
  Span<float3> face_normals;
  VArraySpan<bool> sharp_faces;

  VArraySpan<float2> uv_map;

  VArraySpan<int> material_indices;

  MeshArrays() = default;

  explicit MeshArrays(const Mesh &mesh, const bool need_tangent_data)
  {
    const auto prepare = [&]() {
      bke::AttributeAccessor attributes = mesh.attributes();
  
      const StringRef active_uv_map = mesh.active_uv_map_name();
      vert_positions = mesh.vert_positions();
      vert_normals = mesh.vert_normals();
  
      corner_verts = mesh.corner_verts();
      /* Only tangent generation consumes these potentially dense caches.
       * Scalar and object-space vector displacement never need them here. */
      if (need_tangent_data) {
        corner_tris = mesh.corner_tris();
        corner_normals = mesh.corner_normals();
        tri_faces = mesh.corner_tri_faces();
      }
  
      faces = mesh.faces();
      face_normals = mesh.face_normals();
      sharp_faces = *attributes.lookup_or_default<bool>("sharp_face", bke::AttrDomain::Face, false);
  
      uv_map = *attributes.lookup<float2>(active_uv_map, bke::AttrDomain::Corner);
  
      material_indices = *attributes.lookup_or_default<int>(
          "material_index", bke::AttrDomain::Face, 0);
    };
#ifdef WITH_TBB
    const char *serial = std::getenv("BLENDER_MULTIRES_BAKE_SERIAL_PREP_FIX06");
    if (!serial || (serial[0] == '1' && serial[1] == '\0')) {
      tbb::task_arena arena(1);
      arena.execute(prepare);
    }
    else
#endif
    {
      prepare();
    }
  }
};

/* Calculate UV map coordinates at the center of the face (grid coordinates (0, 0)). */
static float2 face_center_tex_uv_calc(const MeshArrays &mesh_arrays, const int face_index)
{
  const IndexRange &face = mesh_arrays.faces[face_index];
  float2 tex_uv_acc(0.0f, 0.0f);
  for (const int corner : face) {
    tex_uv_acc += mesh_arrays.uv_map[corner];
  }
  return tex_uv_acc / face.size();
}

/* Calculate smooth normal coordinates at the center of the face (grid coordinates (0, 0)).
 * NOTE: The returned value is not normalized to allow linear interpolation with other grid
 * elements. */
static float3 face_center_smooth_normal_calc(const MeshArrays &mesh_arrays, const int face_index)
{
  const IndexRange &face = mesh_arrays.faces[face_index];
  float3 normal_acc(0.0f, 0.0f, 0.0f);
  for (const int corner : face) {
    normal_acc += mesh_arrays.vert_normals[mesh_arrays.corner_verts[corner]];
  }
  /* NOTE: No normalization here: do it after interpolation at the baking point.
   *
   * This preserves linearity of operation. If normalization is done here interpolation will go
   * wrong. */
  return normal_acc / face.size();
}

/* Calculate tangent space for the given mesh state. */


template<typename T>
static void fix03_geometry_hash(const char *phase, const Span<T> values)
{
  if (!bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_FINGERPRINT_FIX03", false)) {
    return;
  }
  const auto *bytes = reinterpret_cast<const unsigned char *>(values.data());
  const uint64_t size = uint64_t(values.size()) * sizeof(T);
  uint64_t hash = 14695981039346656037ULL;
  for (uint64_t i = 0; i < size; ++i) {
    hash = (hash ^ bytes[i]) * 1099511628211ULL;
  }
  std::fprintf(stderr, "[FIX03_GEOMETRY] phase=%s count=%lld hash=%016llx\n",
               phase, static_cast<long long>(values.size()), static_cast<unsigned long long>(hash));
}

Array<float4> calc_uv_tangents(const MeshArrays &mesh_arrays)
{
  const auto calculate = [&]() {
    return bke::mesh::calc_uv_tangents(mesh_arrays.vert_positions,
                                                                  mesh_arrays.faces,
                                                                  mesh_arrays.corner_verts,
                                                                  mesh_arrays.corner_tris,
                                                                  mesh_arrays.tri_faces,
                                                                  mesh_arrays.sharp_faces,
                                                                  mesh_arrays.vert_normals,
                                                                  mesh_arrays.face_normals,
                                                                  mesh_arrays.corner_normals,
                                                                  {mesh_arrays.uv_map});
  };
  Array<Array<float4>> tangent_data;
#ifdef WITH_TBB
  if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SERIAL_TANGENT_FIX04", true)) {
    tbb::task_arena arena(1);
    tangent_data = arena.execute(calculate);
  }
  else
#endif
  {
    tangent_data = calculate();
  }

  fix03_geometry_hash("tangent_input_positions", mesh_arrays.vert_positions);
  fix03_geometry_hash("tangent_input_vertex_normals", mesh_arrays.vert_normals);
  fix03_geometry_hash("tangent_input_face_normals", mesh_arrays.face_normals);
  fix03_geometry_hash("tangent_input_corner_normals", mesh_arrays.corner_normals);
  fix03_geometry_hash<float2>("tangent_input_uv", mesh_arrays.uv_map);
  fix03_geometry_hash("tangent_input_corner_verts", mesh_arrays.corner_verts);
  fix03_geometry_hash("tangent_input_corner_tris", mesh_arrays.corner_tris);
  fix03_geometry_hash("tangent_input_tri_faces", mesh_arrays.tri_faces);
  fix03_geometry_hash<bool>("tangent_input_sharp_faces", mesh_arrays.sharp_faces);
  fix03_geometry_hash("tangent_output", tangent_data[0].as_span());
  return std::move(tangent_data[0]);
}

/* Calculate tangent space at the center of the face (grid coordinates (0, 0)). */
static float4 face_center_uv_tangent_calc(const MeshArrays &mesh_arrays,
                                          const Span<float4> uv_tangents,
                                          const int face_index)
{
  const IndexRange &face = mesh_arrays.faces[face_index];
  float4 tex_uv_acc(0.0f, 0.0f, 0.0f, 0.0f);
  for (const int corner : face) {
    tex_uv_acc += uv_tangents[corner];
  }
  return tex_uv_acc / face.size();
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Common data types and utilities
 * \{ */

/* Compact owner keys preserve the exact lexicographic ordering of the wide
 * key (center priority, raster triangle index). A reserved all-ones sentinel
 * requires strictly fewer than 2^30 source quads. Larger surfaces keep the
 * original 64-bit path; no lossy truncation or changed overlap policy. */
struct QualityPixelOwners {
  Array<uint32_t> compact;
  Array<uint64_t> wide;

  static bool compact_admitted(const int64_t quad_count)
  {
    return quad_count > 0 && quad_count < (int64_t(1) << 30);
  }

  static uint32_t compact_key(const uint64_t key)
  {
    return (uint32_t(key >> 32) << 31) | uint32_t(key);
  }

  bool is_empty() const
  {
    return compact.is_empty() && wide.is_empty();
  }

  uint64_t bytes() const
  {
    return uint64_t(compact.size()) * sizeof(uint32_t) +
           uint64_t(wide.size()) * sizeof(uint64_t);
  }

  void initialize(const int64_t pixels, const bool use_compact, const bool reuse = false)
  {
    if (use_compact) {
      wide = {};
      if (!reuse || int64_t(compact.size()) != pixels) {
        compact = {};
        compact.reinitialize(pixels);
      }
      compact.fill(std::numeric_limits<uint32_t>::max());
    }
    else {
      compact = {};
      if (!reuse || int64_t(wide.size()) != pixels) {
        wide = {};
        wide.reinitialize(pixels);
      }
      wide.fill(std::numeric_limits<uint64_t>::max());
    }
  }

  /* Called under the coverage lock or by the exclusive owner of a row band. */
  bool better(const int64_t pixel, const uint64_t key) const
  {
    return compact.is_empty() ? key < wide[pixel] : compact_key(key) < compact[pixel];
  }

  void publish(const int64_t pixel, const uint64_t key)
  {
    if (compact.is_empty()) {
      wide[pixel] = key;
    }
    else {
      compact[pixel] = compact_key(key);
    }
  }
};

struct ExtraBuffers {
  Array<float> displacement_buffer;
  Array<char> mask_buffer;

  /* MULTIRES_BAKE_COVERAGE_V1: one ownership bit for every 4x4 sub-sample. */
  Array<uint16_t> displacement_coverage_mask;

  /* MULTIRES_SCALAR_DISPLACEMENT_CENTER_V2
   * Exact center sample used for fully covered texels. */
  Array<float> displacement_center_buffer;
  Array<char> displacement_center_valid;

  /* Normal/vector HQ chooses a stable triangle per texel, including partial
   * UV coverage. This temporary buffer is released after rasterization. */
  QualityPixelOwners quality_pixel_owner;
};

struct CoverageLockPool {
  static constexpr int lock_count = 4096;
  std::array<SpinLock, lock_count> locks;

  CoverageLockPool()
  {
    for (SpinLock &lock : locks) {
      BLI_spin_init(&lock);
    }
  }

  ~CoverageLockPool()
  {
    for (SpinLock &lock : locks) {
      BLI_spin_end(&lock);
    }
  }

  SpinLock &for_pixel(const int64_t pixel)
  {
    return locks[size_t(pixel) & (lock_count - 1)];
  }
};

class MultiresBaker;

struct RasterizeTriangle {
  uint32_t raster_index;

  /* UV coordinates with the CCG. All vertices belong to the same grid. */
  int grid_index;
  float2 grid_uvs[3];

  /* UV texture coordinates of the triangle vertices within the tile. */
  float2 tex_uvs[3];

  /* Positions and normals of the vertices, at the bake level. */
  float3 positions[3];
  float3 normals[3];

  /* Triangle is shaded flat: it has the same normal at every point of its surface.
   * Face normal is stored in all elements of the normals array. */
  bool is_flat;

  /* Optional tangents.
   * The uv_tangents might be uninitialized if has_uv_tangents=false. */
  bool has_uv_tangents;
  float4 uv_tangents[3] = {};

  float3 get_position(const float2 &uv) const
  {
    return interp_barycentric_triangle(positions, uv);
  }

  float3 get_normal(const float2 &uv) const
  {
    if (is_flat) {
      return normals[0];
    }
    return math::normalize(interp_barycentric_triangle(normals, uv));
  }
};

struct RasterizeTile {
  Vector<RasterizeTriangle> *prepared_triangles = nullptr;
  ImBuf *ibuf = nullptr; /* Image buffer of the tile. */
  ExtraBuffers *extra_buffers = nullptr;
  float2 uv_offset; /* UV coordinate of the tile origin. */
  CoverageLockPool *coverage_locks = nullptr;
  bool cull_disjoint_uv = false;
  /* FUSION04: only bound for a validated synchronous HQ pair. */
  static constexpr int fusion_max_consumers = 4;
  const MultiresBaker *fusion_followers[fusion_max_consumers - 1] = {};
  const RasterizeTile *fusion_follower_tiles[fusion_max_consumers - 1] = {};
  int fusion_follower_count = 0;
  /* FIX02 regional groundwork: global pixel coordinates, half-open row interval. */
  int region_y_begin = 0;
  int region_y_end = 2147483647;
  bool contains_row(const int y) const { return y >= region_y_begin && y < region_y_end; }
  float *fusion_pixels = nullptr;
  /* Optional band-local ownership. Output and coverage indices remain global. */
  ExtraBuffers *regional_scalar = nullptr;
  int64_t regional_scalar_offset = 0;
  ExtraBuffers &scalar_scratch() const
  {
    return regional_scalar ? *regional_scalar : *extra_buffers;
  }
  int64_t scalar_index(const int64_t pixel) const
  {
    return pixel - regional_scalar_offset;
  }
  const MultiresBaker *shared_scalar_baker = nullptr;
  const RasterizeTile *shared_scalar_tile = nullptr;
  bool exclusive_region = false;
  QualityPixelOwners *regional_owner = nullptr;
  int64_t regional_owner_offset = 0;
  QualityPixelOwners &pixel_owners() const
  {
    return regional_owner ? *regional_owner : extra_buffers->quality_pixel_owner;
  }
  int64_t owner_index(const int64_t pixel) const
  {
    return pixel - regional_owner_offset;
  }
};



struct RasterizeQuad {
  uint32_t raster_index;

  /* UV coordinates with the CCG. All vertices belong to the same grid. */
  int grid_index;
  float2 grid_uvs[4];

  /* UV texture coordinates of the triangle vertices within the tile. */
  float2 tex_uvs[4];

  /* Positions and normals of the vertices, at the bake level. */
  float3 positions[4];
  float3 normals[4];

  /* Quad is shaded flat: it has the same normal at every point of its surface.
   * Face normal is stored in all elements of the normals array. */
  bool is_flat;

  /* Optional tangents.
   * The uv_tangents might be uninitialized if has_uv_tangents=false. */
  bool has_uv_tangents;
  float4 uv_tangents[4];
};

/* VSE03: independent opt-in switches. Do not mix the memory experiment
 * with quality/supersampling or margin changes. */
/* Literal call sites carry the same qualified default without scanning the list.
 * Keep environment overrides live, including explicit disable values. */
/* FIX05: opt-in process-level diagnostic; no algorithm or default changes.
 * Counters are intentionally disabled for performance measurements. */
struct TitanFlagAudit {
  static constexpr const char *names[] = {
      "BLENDER_MULTIRES_BAKE_ROW_EDGE_REUSE_FIX17",
      "BLENDER_MULTIRES_BAKE_COVERAGE_UV_REUSE_FIX17",
      "BLENDER_MULTIRES_BAKE_GRID_COORD_REUSE_FIX17",
      "BLENDER_MULTIRES_BAKE_SCALAR_TRIANGLE_UV_FIX16",
  };
  std::atomic<unsigned long long> counts[4][4]{};
  ~TitanFlagAudit()
  {
    for (int i = 0; i < 4; i++) {
      std::fprintf(stderr, "[TITAN_FIX05] %s absent_on=%llu absent_off=%llu explicit_on=%llu explicit_off=%llu\n",
                   names[i], counts[i][0].load(), counts[i][1].load(),
                   counts[i][2].load(), counts[i][3].load());
    }
  }
};

static inline bool bake_vse_flag_literal(const char *name, const bool native_default)
{
  const char *value = std::getenv(name);
  const bool enabled = value ? (value[0] == '1' && value[1] == '\0') : native_default;
  static const bool audit = [] {
    const char *v = std::getenv("BSE_TITAN_FLAG_AUDIT");
    return v && v[0] == '1' && v[1] == '\0';
  }();
  if (audit) {
    static TitanFlagAudit counters;
    for (int i = 0; i < 4; i++) {
      if (std::strcmp(name, TitanFlagAudit::names[i]) == 0) {
        counters.counts[i][(value ? 2 : 0) + (enabled ? 0 : 1)].fetch_add(
            1, std::memory_order_relaxed);
        break;
      }
    }
  }
  return enabled;
}

/* FIX06: process-stable performance switches; overrides must be set before first bake. */
static inline bool titan_cached_row_edge_reuse_fix17()
{
  static const bool enabled = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_ROW_EDGE_REUSE_FIX17", true);
  return enabled;
}

static inline bool titan_cached_coverage_uv_reuse_fix17()
{
  static const bool enabled = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_COVERAGE_UV_REUSE_FIX17", true);
  return enabled;
}

static inline bool titan_cached_grid_coord_reuse_fix17()
{
  static const bool enabled = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_GRID_COORD_REUSE_FIX17", true);
  return enabled;
}

static inline bool titan_cached_scalar_triangle_uv_fix16()
{
  static const bool enabled = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SCALAR_TRIANGLE_UV_FIX16", true);
  return enabled;
}

/* FIX07: cache remaining selected raster hot-path decisions. */
static inline bool titan_cached_avx2_coverage_fix04()
{
  static const bool enabled = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_AVX2_COVERAGE_FIX04", true);
  return enabled;
}

static inline bool titan_cached_verify_batch_fix04()
{
  static const bool enabled = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_VERIFY_BATCH_FIX04", false);
  return enabled;
}

static inline bool titan_cached_prepared_uv_fix04()
{
  static const bool enabled = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_PREPARED_UV_FIX04", true);
  return enabled;
}

static inline bool titan_cached_triangle_uv_fix04()
{
  static const bool enabled = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_TRIANGLE_UV_FIX04", true);
  return enabled;
}

static inline bool titan_cached_quad_cull_fix04()
{
  static const bool enabled = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_QUAD_CULL_FIX04", true);
  return enabled;
}

static inline bool titan_cached_exclusive_lock_fix04()
{
  static const bool enabled = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_EXCLUSIVE_LOCK_FIX04", true);
  return enabled;
}

static inline bool titan_cached_shared_quad_fix04()
{
  static const bool enabled = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SHARED_QUAD_FIX04", true);
  return enabled;
}

static bool bake_vse_flag(const char *name)
{
  const char *value = std::getenv(name);
  if (value) {
    return value[0] == '1' && value[1] == '\0';
  }
  /* TITAN: qualified FIX14/16/17 performance switches only. */
  static const char *const defaults[] = {
      "BLENDER_MULTIRES_BAKE_RELEASE_SCRATCH_VSE03",
      "BLENDER_MULTIRES_BAKE_SERIAL_TANGENT_FIX04",
      "BLENDER_MULTIRES_BAKE_REGIONAL_FIX02",
      "BLENDER_MULTIRES_BAKE_STABLE_ORDER_FIX05",
      "BLENDER_MULTIRES_BAKE_REGIONAL_OWNER_V03",
      "BLENDER_MULTIRES_BAKE_PARALLEL_OWNER_V03",
      "BLENDER_MULTIRES_BAKE_REGIONAL_SCALAR_V03",
      "BLENDER_MULTIRES_BAKE_COMPACT_OWNER_V01",
      "BLENDER_MULTIRES_BAKE_SHARED_QUAD_FIX04",
      "BLENDER_MULTIRES_BAKE_QUAD_CULL_FIX04",
      "BLENDER_MULTIRES_BAKE_CENTER_REUSE_FIX04",
      "BLENDER_MULTIRES_BAKE_SAMPLE_REUSE_FIX04",
      "BLENDER_MULTIRES_BAKE_PREFILTER_FIX04",
      "BLENDER_MULTIRES_BAKE_EXCLUSIVE_LOCK_FIX04",
      "BLENDER_MULTIRES_BAKE_DYNAMIC_BANDS_FIX04",
      "BLENDER_MULTIRES_BAKE_ADAPTIVE_BANDS_FIX04",
      "BLENDER_MULTIRES_BAKE_PREPARED_TRIANGLES_FIX04",
      "BLENDER_MULTIRES_BAKE_INTERIOR_FIX04",
      "BLENDER_MULTIRES_BAKE_VECTOR_CENTER_FIX04",
      "BLENDER_MULTIRES_BAKE_SHARED_CENTER_FIX04",
      "BLENDER_MULTIRES_BAKE_BATCH_COVERAGE_FIX04",
      "BLENDER_MULTIRES_BAKE_PREPARED_UV_FIX04",
      "BLENDER_MULTIRES_BAKE_TRIANGLE_UV_FIX04",
      "BLENDER_MULTIRES_BAKE_AVX2_UV_FIX04",
      "BLENDER_MULTIRES_BAKE_AVX2_COVERAGE_FIX04",
      "BLENDER_MULTIRES_BAKE_AVX2_GRID_FIX04",
      "BLENDER_MULTIRES_BAKE_AVX2_FUSED_FIX04",
      "BLENDER_MULTIRES_BAKE_AVX2_FUSED_GRID_FIX04",
      "BLENDER_MULTIRES_BAKE_AVX2_AXES_FIX04",
      "BLENDER_MULTIRES_BAKE_CACHE_FLAGS_FIX04",
      "BLENDER_MULTIRES_BAKE_UV_OWNER_REJECT_FIX16",
      "BLENDER_MULTIRES_BAKE_UV_CENTER_REUSE_FIX16",
      "BLENDER_MULTIRES_BAKE_SCALAR_TRIANGLE_UV_FIX16",
      "BLENDER_MULTIRES_BAKE_SCALAR_UV_AXES_FIX16",
      "BLENDER_MULTIRES_BAKE_SCALAR_CENTER_ONLY_FIX16",
      "BLENDER_MULTIRES_BAKE_NORMAL_SAMPLE_REUSE_FIX16",
      "BLENDER_MULTIRES_BAKE_GRID_CELL_FIX16",
      "BLENDER_MULTIRES_BAKE_SHARED_GRID_CELL_FIX16",
      "BLENDER_MULTIRES_BAKE_ROW_EDGE_REUSE_FIX17",
      "BLENDER_MULTIRES_BAKE_CACHE_FLAGS_FIX17",
      "BLENDER_MULTIRES_BAKE_COVERAGE_UV_REUSE_FIX17",
      "BLENDER_MULTIRES_BAKE_GRID_COORD_REUSE_FIX17",
  };
  for (const char *flag : defaults) {
    if (std::strcmp(name, flag) == 0) {
      return true;
    }
  }
  return false;
}

/* Diagnostic staging budget, in MiB. This is not a total-process memory
 * limit. Invalid overrides refuse the staged route rather than silently
 * allowing unbounded allocation or destructive direct writes. */
static uint64_t stage_output_budget(const char *text)
{
  constexpr uint64_t mib = 1024ULL * 1024;
  if (!text) {
    return 128 * mib;
  }
  uint64_t value = 0;
  if (!*text) {
    return 0;
  }
  for (; *text; ++text) {
    if (*text < '0' || *text > '9') {
      return 0;
    }
    value = value * 10 + uint64_t(*text - '0');
    if (value > 4096) {
      return 0;
    }
  }
  return value * mib;
}

static bool stage_output_bytes(const int width,
                               const int height,
                               const bool has_byte,
                               const bool has_float,
                               const uint64_t used,
                               const uint64_t budget,
                               uint64_t &r_bytes)
{
  r_bytes = 0;
  if (width <= 0 || height <= 0 || used > budget) {
    return false;
  }
  const uint64_t stride = (has_byte ? 4ULL : 0ULL) + (has_float ? 16ULL : 0ULL);
  const uint64_t pixels = uint64_t(width) * uint64_t(height);
  if (!stride || pixels > (budget - used) / stride) {
    return false;
  }
  r_bytes = pixels * stride;
  return true;
}

static uint64_t extra_buffer_bytes(const ExtraBuffers &b)
{
  return uint64_t(b.displacement_buffer.size()) * sizeof(float) +
         uint64_t(b.mask_buffer.size()) * sizeof(char) +
         uint64_t(b.displacement_coverage_mask.size()) * sizeof(uint16_t) +
         uint64_t(b.displacement_center_buffer.size()) * sizeof(float) +
         uint64_t(b.displacement_center_valid.size()) * sizeof(char) +
         b.quality_pixel_owner.bytes();
}

struct RasterizeResult {
  float height_min = FLT_MAX;
  float height_max = -FLT_MAX;
};

struct BakedImBuf {
  Image *image = nullptr;
  ImBuf *ibuf = nullptr;
  /* Non-null only when ibuf is a private staged duplicate. */
  ImBuf *destination = nullptr;
  const uint8_t *destination_byte = nullptr;
  const float *destination_float = nullptr;
  bool filtered = false;
  ExtraBuffers extra_buffers;
  float2 uv_offset;
};

struct MultiresBakeResult {
  Vector<BakedImBuf> baked_ibufs;
  bool staged = false;
  uint64_t staged_bytes = 0;
  uint64_t staged_budget = 0;
  Set<ImBuf *> staged_destinations;
  Set<Image *> staged_clear;

  ~MultiresBakeResult()
  {
    for (BakedImBuf &item : baked_ibufs) {
      if (item.destination) {
        if (item.ibuf) {
          IMB_freeImBuf(item.ibuf);
        }
        BKE_image_release_ibuf(item.image, item.destination, nullptr);
      }
      else if (item.ibuf) {
        BKE_image_release_ibuf(item.image, item.ibuf, nullptr);
      }
    }
  }

  /* Bake-level mesh subdivided to the final multi-resolution level.
   * It is created by displacement baker that used "Use Low Resolution Mesh" OFF.
   *
   * This mesh is to be used to filter baked images. */
  const Mesh *highres_bake_mesh = nullptr;

  /* Minimum and maximum height during displacement baking. */
  float height_min = FLT_MAX;
  float height_max = -FLT_MAX;
};

class MultiresBaker {
 public:
  virtual ~MultiresBaker() = default;

  virtual float3 bake_pixel(const RasterizeTriangle &triangle,
                            const float2 &bary_uv,
                            const float2 &grid_uv,
                            RasterizeResult &result) const = 0;

  virtual void write_pixel(const RasterizeTile &tile,
                           const int2 &coord,
                           const float3 &value) const = 0;

  virtual bool supports_quality_supersampling() const
  {
    return false;
  }

  virtual bool supports_quality_coverage() const
  {
    return false;
  }

  virtual float3 bake_quality_sample(const RasterizeTriangle &triangle,
                                     const float2 &bary_uv,
                                     const float2 &grid_uv,
                                     RasterizeResult &result) const
  {
    return bake_pixel(triangle, bary_uv, grid_uv, result);
  }

  virtual int quality_grid_side() const { return 0; }
  virtual float3 bake_quality_prepared_cell(const RasterizeTriangle &triangle,
                                            const float2 &bary_uv,
                                            const float2 &grid_uv,
                                            const BakeGridCellFix16 &,
                                            RasterizeResult &result) const
  {
    return bake_quality_sample(triangle, bary_uv, grid_uv, result);
  }

  /* Identical non-null keys promise identical HQ object-space samples. */
  virtual const void *quality_sample_key() const { return nullptr; }
  virtual const void *quality_normal_sample_key() const { return nullptr; }
  virtual bool quality_full_center_only() const { return false; }
  virtual float3 quality_finalize_center(const RasterizeTriangle &,
                                         const float2 &, const float3 &value) const
  {
    return value;
  }

  virtual float3 finalize_quality_samples(const float3 &sum, const int samples) const
  {
    return sum / float(samples);
  }

  virtual float3 finalize_quality_samples_at_pixel(const RasterizeTriangle & /*triangle*/,
                                                   const float2 & /*center_bary_uv*/,
                                                   const float3 &sum,
                                                   const int samples) const
  {
    return finalize_quality_samples(sum, samples);
  }

 protected:
  void write_pixel_to_image_buffer(ImBuf &ibuf, const int2 &coord, const float3 &value) const
  {
    const int64_t pixel = int64_t(ibuf.x) * coord.y + coord.x;

    if (ibuf.float_data()) {
      /* TODO(sergey): Properly tackle ibuf.channels. */
      BLI_assert(ibuf.channels == 4);
      float *rrgbf = ibuf.float_data_for_write() + pixel * 4;
      rrgbf[0] = value[0];
      rrgbf[1] = value[1];
      rrgbf[2] = value[2];
      rrgbf[3] = 1.0f;
      ibuf.userflags |= IB_RECT_INVALID;
    }

    if (ibuf.byte_data()) {
      uchar *rrgb = ibuf.byte_data_for_write() + pixel * 4;
      unit_float_to_uchar_clamp_v3(rrgb, value);
      rrgb[3] = 255;
    }

    ibuf.userflags |= IB_DISPLAY_BUFFER_INVALID;
  }
};

static bool multiresbake_test_break(const MultiresBakeRender &bake)
{
  if (bake.atomic_stop) {
    return bake.atomic_stop->load(std::memory_order_relaxed);
  }
  if (!bake.stop) {
    /* This means baker is executed outside from job system (for example, from Python API).
     * In this case there is no need to cancel, as it will be quite strange to cancel out
     * execution of a script. */
    return false;
  }
  return *bake.stop || G.is_break;
}

static float2 get_tile_uv(Image &image, ImageTile &tile)
{
  float uv_offset[2];
  BKE_image_get_tile_uv(&image, tile.tile_number, uv_offset);
  return uv_offset;
}

static bool need_tangent(const MultiresBakeRender &bake)
{
  return (bake.type == R_BAKE_NORMALS) || (bake.type == R_BAKE_VECTOR_DISPLACEMENT &&
                                           bake.displacement_space == R_BAKE_SPACE_TANGENT);
}

/* Get matrix which converts tangent space to object space in the (tangent, bitangent, normal)
 * convention. */
static float3x3 get_from_tangent_matrix_tbn(const RasterizeTriangle &triangle,
                                            const float2 &bary_uv)
{
  if (!triangle.has_uv_tangents) {
    return float3x3::identity();
  }

  const float u = bary_uv.x;
  const float v = bary_uv.y;
  const float w = 1 - u - v;

  const float3 &no0 = triangle.normals[0];
  const float3 &no1 = triangle.normals[1];
  const float3 &no2 = triangle.normals[2];

  const float4 &tang0 = triangle.uv_tangents[0];
  const float4 &tang1 = triangle.uv_tangents[1];
  const float4 &tang2 = triangle.uv_tangents[2];

  /* The sign is the same at all face vertices for any non-degenerate face.
   * Just in case we clamp the interpolated value though. */
  const float sign = (tang0.w * u + tang1.w * v + tang2.w * w) < 0 ? (-1.0f) : 1.0f;

  /* x - tangent
   * y - bitangent (B = sign * cross(N, T))
   * z - normal */
  float3x3 from_tangent;
  from_tangent.x = tang0.xyz() * u + tang1.xyz() * v + tang2.xyz() * w;
  from_tangent.z = no0.xyz() * u + no1.xyz() * v + no2.xyz() * w;
  from_tangent.y = sign * math::cross(from_tangent.z, from_tangent.x);

  return from_tangent;
}

/* Get matrix which converts object space to tangent space in the (tangent, bitangent, normal)
 * convention. */
static float3x3 get_to_tangent_matrix_tbn(const RasterizeTriangle &triangle, const float2 &bary_uv)
{
  const float3x3 from_tangent = get_from_tangent_matrix_tbn(triangle, bary_uv);
  return math::invert(from_tangent);
}

/* MULTIRES_BAKE_NORMAL_HQ_V2
 *
 * HQ normal samples are accumulated in object space and converted only once,
 * at texel center, using a stable orthonormal TBN.
 *
 * UV handedness is preserved for mirrored islands. Degenerate tangent frames
 * conservatively fall back to the legacy TBN construction. */
static float3x3 get_to_tangent_matrix_tbn_hq(const RasterizeTriangle &triangle,
                                             const float2 &bary_uv)
{
  if (!triangle.has_uv_tangents) {
    return float3x3::identity();
  }

  const float u = bary_uv.x;
  const float v = bary_uv.y;
  const float w = 1.0f - u - v;

  const float4 &tang0 = triangle.uv_tangents[0];
  const float4 &tang1 = triangle.uv_tangents[1];
  const float4 &tang2 = triangle.uv_tangents[2];

  const float sign = (tang0.w * u + tang1.w * v + tang2.w * w) < 0.0f ? -1.0f : 1.0f;

  const float3 normal = triangle.get_normal(bary_uv);
  float3 tangent = tang0.xyz() * u + tang1.xyz() * v + tang2.xyz() * w;

  tangent -= normal * math::dot(normal, tangent);
  if (math::dot(tangent, tangent) <= 1.0e-20f) {
    return get_to_tangent_matrix_tbn(triangle, bary_uv);
  }
  tangent = math::normalize(tangent);

  float3 bitangent = sign * math::cross(normal, tangent);
  if (math::dot(bitangent, bitangent) <= 1.0e-20f) {
    return get_to_tangent_matrix_tbn(triangle, bary_uv);
  }
  bitangent = math::normalize(bitangent);

  float3x3 from_tangent;
  from_tangent.x = tangent;
  from_tangent.y = bitangent;
  from_tangent.z = normal;
  return math::invert(from_tangent);
}


/* Vector Displacement uses normalized N and B, but the interpolated T
 * remains unnormalized in Cycles. Return a T,B,N inverse; callers retain
 * the existing T,N,B channel packing. Do not normalize the displacement. */
static float3x3 get_to_tangent_matrix_vector_tbn(const RasterizeTriangle &triangle,
                                               const float2 &bary_uv)
{
  static const bool enabled = []() {
    const char *value = BLI_getenv("BLENDER_MULTIRES_BAKE_VECTOR_CYCLES_TBN");
    return value == nullptr || value[0] != '0' || value[1] != '\0';
  }();
  if (!enabled) {
    return get_to_tangent_matrix_tbn_hq(triangle, bary_uv);
  }
  if (!triangle.has_uv_tangents) {
    return float3x3::identity();
  }

  const float u = bary_uv.x;
  const float v = bary_uv.y;
  const float w = 1.0f - u - v;
  const float4 &tang0 = triangle.uv_tangents[0];
  const float4 &tang1 = triangle.uv_tangents[1];
  const float4 &tang2 = triangle.uv_tangents[2];
  const float sign = tang0.w * u + tang1.w * v + tang2.w * w;
  const float3 tangent = tang0.xyz() * u + tang1.xyz() * v + tang2.xyz() * w;
  const float3 normal = triangle.get_normal(bary_uv);
  float3 bitangent = math::cross(normal, tangent);
  if (math::dot(bitangent, bitangent) <= 1.0e-20f || math::abs(sign) <= 1.0e-10f) {
    return get_to_tangent_matrix_tbn_hq(triangle, bary_uv);
  }
  bitangent = math::normalize(bitangent) * sign;

  float3x3 from_tangent;
  from_tangent.x = tangent;
  from_tangent.y = bitangent;
  from_tangent.z = normal;
  return math::invert(from_tangent);
}

/* Get matrix which converts object space to tangent space in the (tangent, normal, bitangent)
 * convention. */
static float3x3 get_to_tangent_matrix_tnb(const RasterizeTriangle &triangle, const float2 &bary_uv)
{
  float3x3 from_tangent = get_from_tangent_matrix_tbn(triangle, bary_uv);
  std::swap(from_tangent.y, from_tangent.z);
  return math::invert(from_tangent);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Experimental high quality sampling
 * \{ */

/* MULTIRES_BAKE_HQ_DEFAULT_V1
 *
 * High quality Multires bake is now the normal behavior for scalar Displacement
 * and tangent-space Normal baking.
 *
 * Default:
 *   4x4 supersampling = 16 samples per texel.
 *
 * There is intentionally no user-facing bake-mode switch. The legacy one-sample
 * path is kept only as a hidden diagnostic fallback:
 *
 *   BLENDER_MULTIRES_BAKE_SS=1  -> legacy 1x1
 *   BLENDER_MULTIRES_BAKE_SS=2  -> diagnostic 2x2
 *   BLENDER_MULTIRES_BAKE_SS=4  -> normal/default HQ path
 *   BLENDER_MULTIRES_BAKE_SS=8  -> diagnostic 8x8
 *
 * Unset or invalid values use the production default, 4x4.
 *
 * Vector Displacement also uses HQ sampling. Selected-to-Active/Cycles baking
 * is a separate pipeline.
 */
static int multires_bake_quality_sample_side()
{
  /* Read once per Blender process so environment handling stays entirely out
   * of the per-pixel hot path. Restart Blender after changing the diagnostic
   * environment variable. */
  static const int side = []() {
    const char *value = BLI_getenv("BLENDER_MULTIRES_BAKE_SS");

    if (value == nullptr || value[0] == '\0') {
      return 4;
    }
    if (value[0] == '1' && value[1] == '\0') {
      return 1;
    }
    if (value[0] == '2' && value[1] == '\0') {
      return 2;
    }
    if (value[0] == '4' && value[1] == '\0') {
      return 4;
    }
    if (value[0] == '8' && value[1] == '\0') {
      return 8;
    }

    return 4;
  }();

  return side;
}

static bool multires_bake_quality_trace_enabled()
{
  const char *value = BLI_getenv("BLENDER_MULTIRES_BAKE_TRACE");
  return value != nullptr && value[0] != '\0' && value[0] != '0';
}

static bool multires_bake_normal_cycles_tbn_enabled()
{
  static const bool enabled = []() {
    const char *value = BLI_getenv("BLENDER_MULTIRES_BAKE_NORMAL_CYCLES_TBN");
    return value == nullptr || value[0] != '0' || value[1] != '\0';
  }();
  return enabled;
}

static bool multires_bake_quality_uv_coverage_enabled()
{
  static const bool enabled = []() {
    const char *value = BLI_getenv("BLENDER_MULTIRES_BAKE_UV_COVERAGE");
    return value == nullptr || value[0] != '0' || value[1] != '\0';
  }();
  return enabled;
}

static bool barycentric_inside_triangle(const float2 &uv)
{
  constexpr float epsilon = 1.0e-6f;
  const float w = 1.0f - uv.x - uv.y;
  return uv.x >= -epsilon && uv.y >= -epsilon && w >= -epsilon;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Baking pipeline
 * \{ */

/* Keep the original scalar barycentric solver and comparison order.
 * Fixed-size batches allow compiler vectorization without changing the CPU baseline. */
#ifdef BSE_BAKE_AVX2_TARGET
__attribute__((target("avx2")))
static unsigned int fusion_coverage_mask_avx2_fix04(const float2 *bary)
{
  unsigned int mask = 0;
  const __m256 epsilon = _mm256_set1_ps(-1.0e-6f);
  const __m256 one = _mm256_set1_ps(1.0f);
  for (int base = 0; base < 16; base += 8) {
    float x[8], y[8];
    for (int i = 0; i < 8; ++i) {
      x[i] = bary[base + i].x;
      y[i] = bary[base + i].y;
    }
    const __m256 u = _mm256_loadu_ps(x);
    const __m256 v = _mm256_loadu_ps(y);
    const __m256 w = _mm256_sub_ps(_mm256_sub_ps(one, u), v);
    const __m256 valid = _mm256_and_ps(
        _mm256_and_ps(_mm256_cmp_ps(u, epsilon, _CMP_GE_OQ),
                      _mm256_cmp_ps(v, epsilon, _CMP_GE_OQ)),
        _mm256_cmp_ps(w, epsilon, _CMP_GE_OQ));
    mask |= unsigned(_mm256_movemask_ps(valid)) << base;
  }
  return mask;
}
#endif

#ifdef BSE_BAKE_MSVC_AVX2
static bool msvc_avx2_available_fix04()
{
  int regs[4];
  __cpuid(regs, 0);
  if (regs[0] < 7) { return false; }
  __cpuid(regs, 1);
  /* XSAVE, OSXSAVE and AVX must all be present before reading XCR0. */
  constexpr int required = (1 << 26) | (1 << 27) | (1 << 28);
  if ((regs[2] & required) != required) {
    return false;
  }
  if ((_xgetbv(0) & 6) != 6) { return false; }
  __cpuidex(regs, 7, 0);
  return (regs[1] & (1 << 5)) != 0;
}
#endif

static unsigned int fusion_coverage_mask_fix04(const float2 *bary, const int count)
{
#ifdef BSE_BAKE_MSVC_AVX2
  static const bool avx2_available = msvc_avx2_available_fix04();
  if (count == 16 && avx2_available &&
      titan_cached_avx2_coverage_fix04()) {
    float x[16], y[16];
    for (int i = 0; i < 16; ++i) {
      x[i] = bary[i].x;
      y[i] = bary[i].y;
    }
    return ::blender::render::multires_bake_avx2_coverage(x, y);
  }
#endif
#ifdef BSE_BAKE_AVX2_TARGET
  static const bool avx2_available = __builtin_cpu_supports("avx2");
  if (count == 16 && avx2_available &&
      titan_cached_avx2_coverage_fix04()) {
    return fusion_coverage_mask_avx2_fix04(bary);
  }
#endif
  unsigned int mask = 0;
  for (int i = 0; i < count; ++i) {
    if (barycentric_inside_triangle(bary[i])) {
      mask |= 1u << i;
    }
  }
  return mask;
}

/* FUSION04-B1: a bounded, stack-owned geometry packet. Consumers keep
 * independent output ownership and reduction state. No cross-pixel cache. */
struct FusionPixelSamples {
  float2 bary[16];
  float2 grid[16];
  float2 reference;
  int count = 0;
  bool center_fallback = false;
};

struct FusionPixelConsumer {
  const MultiresBaker *baker;
  const RasterizeTile *tile;
  RasterizeResult *result;
};

/* Match resolve_tri_uv_v2: float differences, double arithmetic.
 * Degenerate and non-finite determinants stay on the native path. */
struct FusionPreparedUVFix04 {
  float2 origin;
  double a, b, c, d, det;
  bool vector_eligible;

  explicit FusionPreparedUVFix04(const RasterizeTriangle &tri)
      : origin(tri.tex_uvs[2]),
        a(tri.tex_uvs[0].x - origin.x),
        b(tri.tex_uvs[1].x - origin.x),
        c(tri.tex_uvs[0].y - origin.y),
        d(tri.tex_uvs[1].y - origin.y),
        det(a * d - c * b),
        vector_eligible(std::isfinite(origin.x) && std::isfinite(origin.y) &&
                        std::isfinite(a) && std::isfinite(b) &&
                        std::isfinite(c) && std::isfinite(d) &&
                        std::isfinite(det) && std::abs(det) > 1.0e-5)
  {
  }

  float2 resolve(const float2 &st, const RasterizeTriangle &tri) const
  {
    if (!vector_eligible) {
      return resolve_tri_uv(st, tri.tex_uvs[0], tri.tex_uvs[1], tri.tex_uvs[2]);
    }
    const double x = st.x - origin.x;
    const double y = st.y - origin.y;
    return float2(float((d * x - b * y) / det), float(((-c) * x + a * y) / det));
  }
};

/* FIX17-B01: scalar coverage has no SIMD conditioning requirement. Match
 * resolve_tri_uv_v2's double epsilon guard, including the native fallback
 * for degenerate and non-finite triangles. The wider FIX04 SIMD guard is
 * intentionally untouched. */
struct CoveragePreparedUVFix17 {
  const FusionPreparedUVFix04 uv;
  const bool eligible;

  explicit CoveragePreparedUVFix17(const RasterizeTriangle &triangle)
      : uv(triangle),
        eligible(std::isfinite(uv.origin.x) && std::isfinite(uv.origin.y) &&
                 std::isfinite(uv.a) && std::isfinite(uv.b) &&
                 std::isfinite(uv.c) && std::isfinite(uv.d) &&
                 std::isfinite(uv.det) &&
                 std::abs(uv.det) >= std::numeric_limits<double>::epsilon())
  {
  }

  float2 resolve(const float2 &st, const RasterizeTriangle &triangle) const
  {
    if (!eligible) {
      return resolve_tri_uv(st, triangle.tex_uvs[0], triangle.tex_uvs[1], triangle.tex_uvs[2]);
    }
    const double x = st.x - uv.origin.x;
    const double y = st.y - uv.origin.y;
    return float2(float((uv.d * x - uv.b * y) / uv.det),
                  float(((-uv.c) * x + uv.a * y) / uv.det));
  }
};

/* Worker-local diagnostic batches. Emit additive counters and squared errors
 * so the qualification harness can merge reports without averaging RMS values. */
struct FusionVerifyBatchFix04 {
  uint64_t pixels = 0, changed = 0, nonfinite = 0, masks = 0;
  uint64_t prepared = 0, vector = 0, fused = 0, compact = 0, native_uv = 0;
  double squared = 0.0, maximum = 0.0;
  uint64_t grid_samples = 0, grid_changed = 0, grid_nonfinite = 0;
  double grid_squared = 0.0, grid_maximum = 0.0;
  void flush()
  {
    if (!pixels) {
      return;
    }
    std::fprintf(stderr,
                 "BSE FIX04 verify_batch pixels=%llu samples=%llu changed=%llu "
                 "nonfinite=%llu masks=%llu squared=%.17g max=%.17g\n",
                 (unsigned long long)pixels, (unsigned long long)(pixels * 16),
                 (unsigned long long)changed, (unsigned long long)nonfinite,
                 (unsigned long long)masks, squared, maximum);
    std::fprintf(stderr,
                 "BSE FIX04 compact_grid_batch samples=%llu changed=%llu "
                 "nonfinite=%llu squared=%.17g max=%.17g\n",
                 (unsigned long long)grid_samples, (unsigned long long)grid_changed,
                 (unsigned long long)grid_nonfinite, grid_squared, grid_maximum);
    grid_samples = grid_changed = grid_nonfinite = 0;
    grid_squared = grid_maximum = 0.0;
    std::fprintf(stderr,
                 "BSE FIX04 activation_batch pixels=%llu prepared=%llu vector=%llu "
                 "fused=%llu compact=%llu native_uv=%llu\n",
                 (unsigned long long)pixels, (unsigned long long)prepared,
                 (unsigned long long)vector, (unsigned long long)fused,
                 (unsigned long long)compact, (unsigned long long)native_uv);
    prepared = vector = fused = compact = native_uv = 0;
    pixels = changed = nonfinite = masks = 0;
    squared = maximum = 0.0;
  }
  ~FusionVerifyBatchFix04()
  {
    flush();
  }
};

static FusionVerifyBatchFix04 &fusion_verify_worker_batch_fix04()
{
  static thread_local FusionVerifyBatchFix04 batch;
  return batch;
}

static bool fusion_collect_pixel(const RasterizeTile &tile,
                                 const RasterizeTriangle &triangle,
                                 const int x, const int y, const int side,
                                 FusionPixelSamples &packet,
                                 const float2 *prepared_center = nullptr,
                                 const FusionPreparedUVFix04 *shared_uv = nullptr)
{
  /* Opt-in process-lifetime snapshot for fixed-environment benchmark runs. */
  static const bool cache_flags = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_CACHE_FLAGS_FIX04", true);
  static const bool cached_interior_fix04 = cache_flags && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_INTERIOR_FIX04", true);
  static const bool cached_batch_coverage_fix04 = cache_flags && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_BATCH_COVERAGE_FIX04", true);
  static const bool cached_prepared_uv_fix04 = cache_flags && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_PREPARED_UV_FIX04", true);
  static const bool cached_avx2_uv_fix04 = cache_flags && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_AVX2_UV_FIX04", true);
  static const bool cached_simd_verify_fix04 = cache_flags && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SIMD_VERIFY_FIX04", false);
  static const bool cached_avx2_coverage_fix04 = cache_flags && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_AVX2_COVERAGE_FIX04", true);
  static const bool cached_avx2_fused_fix04 = cache_flags && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_AVX2_FUSED_FIX04", true);
  static const bool cached_avx2_grid_fix04 = cache_flags && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_AVX2_GRID_FIX04", true);
  static const bool cached_avx2_fused_grid_fix04 = cache_flags && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_AVX2_FUSED_GRID_FIX04", true);
  static const bool cached_avx2_axes_fix04 = cache_flags && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_AVX2_AXES_FIX04", true);
  const float inv = 1.0f / float(side);
  const float2 center_st{(x + 0.5f) / tile.ibuf->x, (y + 0.5f) / tile.ibuf->y};
  const float2 center = prepared_center ? *prepared_center : resolve_tri_uv(
      center_st, triangle.tex_uvs[0], triangle.tex_uvs[1], triangle.tex_uvs[2]);
  const bool inside = barycentric_inside_triangle(center);
  const bool needs_mean = !(cache_flags ? cached_interior_fix04 : bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_INTERIOR_FIX04", true)) ||
                          (!inside && !tile.pixel_owners().is_empty());
  float2 bary_sum(0.0f, 0.0f);
  if (side == 4 && (cache_flags ? cached_batch_coverage_fix04 : bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_BATCH_COVERAGE_FIX04", true))) {
    const bool prepared_uv = (cache_flags ? cached_prepared_uv_fix04 : bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_PREPARED_UV_FIX04", true));
    std::optional<FusionPreparedUVFix04> local_uv;
    if (prepared_uv && !shared_uv) {
      local_uv.emplace(triangle);
    }
    const FusionPreparedUVFix04 *uv_solver = prepared_uv ?
        (shared_uv ? shared_uv : &*local_uv) : nullptr;
    float2 bary_batch[16];
    /* Preserve the native arithmetic order, including division and rounding. */
    float sample_x[4], sample_y[4];
    for (int i = 0; i < 4; ++i) {
      sample_x[i] = (x + (float(i) + 0.5f) * inv) / tile.ibuf->x;
      sample_y[i] = (y + (float(i) + 0.5f) * inv) / tile.ibuf->y;
    }
#ifdef BSE_BAKE_MSVC_AVX2
    static const bool avx2_available = msvc_avx2_available_fix04();
    const bool vector_uv = prepared_uv && avx2_available &&
                           uv_solver->vector_eligible &&
                           (cache_flags ? cached_avx2_uv_fix04 : bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_AVX2_UV_FIX04", true));
    const bool fused_uv_coverage = vector_uv &&
        (cache_flags ? cached_avx2_coverage_fix04 : bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_AVX2_COVERAGE_FIX04", true)) &&
        (cache_flags ? cached_avx2_fused_fix04 : bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_AVX2_FUSED_FIX04", true));
    const bool fused_grid = fused_uv_coverage &&
        (cache_flags ? cached_avx2_grid_fix04 : bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_AVX2_GRID_FIX04", true)) &&
        (cache_flags ? cached_avx2_fused_grid_fix04 : bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_AVX2_FUSED_GRID_FIX04", true));
    const bool compact_axes = fused_grid && (cache_flags ? cached_avx2_axes_fix04 : bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_AVX2_AXES_FIX04", true));
    float dx[16], dy[16];
    float axis_dx[4], axis_dy[4];
#endif
#ifdef BSE_BAKE_MSVC_AVX2
    if (vector_uv) {

      for (int i = 0; i < 4; ++i) {
        axis_dx[i] = sample_x[i] - uv_solver->origin.x;
        axis_dy[i] = sample_y[i] - uv_solver->origin.y;
      }
      if (!compact_axes) {
      /* Four contiguous lanes per row; keep the existing kernel ABI. */
      for (int sy = 0; sy < 4; ++sy) {
        const int row = sy * 4;
        const float row_dy = axis_dy[sy];
        dx[row + 0] = axis_dx[0];
        dx[row + 1] = axis_dx[1];
        dx[row + 2] = axis_dx[2];
        dx[row + 3] = axis_dx[3];
        dy[row + 0] = row_dy;
        dy[row + 1] = row_dy;
        dy[row + 2] = row_dy;
        dy[row + 3] = row_dy;
      }
      }
    }
    else
#endif
    {
      if (prepared_uv) {
        for (int sy = 0; sy < 4; ++sy) {
          for (int sx = 0; sx < 4; ++sx) {
            const float2 st{sample_x[sx], sample_y[sy]};
            bary_batch[sy * 4 + sx] = uv_solver->resolve(st, triangle);
          }
        }
      }
      else {
        for (int sy = 0; sy < 4; ++sy) {
          for (int sx = 0; sx < 4; ++sx) {
            const float2 st{sample_x[sx], sample_y[sy]};
            bary_batch[sy * 4 + sx] = resolve_tri_uv(st, triangle.tex_uvs[0], triangle.tex_uvs[1], triangle.tex_uvs[2]);
          }
        }
      }
    }
    const bool verify_simd = (cache_flags ? cached_simd_verify_fix04 : bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SIMD_VERIFY_FIX04", false));
#ifdef BSE_BAKE_MSVC_AVX2
    float grid_x[16], grid_y[16];
    unsigned int fused_mask = 0;
    float u[16], v[16];
    if (vector_uv) {
      if (fused_grid) {
        float gx[3], gy[3];
        for (int i = 0; i < 3; ++i) {
          gx[i] = triangle.grid_uvs[i].x;
          gy[i] = triangle.grid_uvs[i].y;
        }
        if (compact_axes) {
          fused_mask = ::blender::render::multires_bake_avx2_resolve_coverage_grid_axes(
              axis_dx, axis_dy, uv_solver->a, uv_solver->b, uv_solver->c, uv_solver->d,
              uv_solver->det, u, v, gx, gy, grid_x, grid_y);
        }
        else {
        fused_mask = ::blender::render::multires_bake_avx2_resolve_coverage_grid(
            dx, dy, uv_solver->a, uv_solver->b, uv_solver->c, uv_solver->d, uv_solver->det,
            u, v, gx, gy, grid_x, grid_y);
        }
      }
      else if (fused_uv_coverage) {
        fused_mask = ::blender::render::multires_bake_avx2_resolve_coverage(
            dx, dy, uv_solver->a, uv_solver->b, uv_solver->c, uv_solver->d, uv_solver->det, u, v);
      }
      else {
        ::blender::render::multires_bake_avx2_resolve(
            dx, dy, uv_solver->a, uv_solver->b, uv_solver->c, uv_solver->d, uv_solver->det, u, v);
      }
      if (!fused_uv_coverage || verify_simd) {
        for (int i = 0; i < 16; ++i) {
          bary_batch[i] = float2(u[i], v[i]);
        }
      }
    }
#endif
    unsigned int mask =
#ifdef BSE_BAKE_MSVC_AVX2
        fused_uv_coverage ? fused_mask :
#endif
        fusion_coverage_mask_fix04(bary_batch, 16);

    if (verify_simd) {
      unsigned int native_mask = 0;
      bool mismatch = false;
#ifdef BSE_BAKE_MSVC_AVX2
      unsigned int compact_grid_changed = 0, compact_grid_nonfinite = 0;
      double compact_grid_max = 0.0, compact_grid_squared = 0.0;
      unsigned int compact_grid_count = 0;
#endif
      unsigned int changed = 0, nonfinite = 0;
      double max_error = 0.0, sum_squared = 0.0;
      for (int i = 0; i < 16; ++i) {
        const int sx = i % 4, sy = i / 4;
        const float2 st{(x + (float(sx) + 0.5f) * inv) / tile.ibuf->x,
                        (y + (float(sy) + 0.5f) * inv) / tile.ibuf->y};
        const float2 native = resolve_tri_uv(
            st, triangle.tex_uvs[0], triangle.tex_uvs[1], triangle.tex_uvs[2]);
        const bool different = !(native.x == bary_batch[i].x && native.y == bary_batch[i].y);
        mismatch |= different;
        changed += unsigned(different);
        const double ex = double(native.x) - double(bary_batch[i].x);
        const double ey = double(native.y) - double(bary_batch[i].y);
        const double squared = ex * ex + ey * ey;
        if (std::isfinite(squared)) {
          sum_squared += squared;
          max_error = std::max(max_error, std::sqrt(squared));
        }
        else {
          ++nonfinite;
        }
#ifdef BSE_BAKE_MSVC_AVX2
        const unsigned int group = 15u << (i & ~3);
        if (compact_axes && (fused_mask & group) == group) {
          const float2 expected = interp_barycentric_triangle(triangle.grid_uvs, native);
          const double gx_error = double(expected.x) - double(grid_x[i]);
          const double gy_error = double(expected.y) - double(grid_y[i]);
          const double error = gx_error * gx_error + gy_error * gy_error;
          ++compact_grid_count;
          compact_grid_changed += unsigned(!(expected.x == grid_x[i] && expected.y == grid_y[i]));
          if (std::isfinite(error)) {
            compact_grid_squared += error;
            compact_grid_max = std::max(compact_grid_max, std::sqrt(error));
          }
          else {
            ++compact_grid_nonfinite;
          }
        }
#endif
        bary_batch[i] = native;
        if (barycentric_inside_triangle(native)) {
          native_mask |= 1u << i;
        }
      }
      if (mismatch || native_mask != mask) {
        static std::atomic<unsigned int> reports{0};
        if (reports.fetch_add(1, std::memory_order_relaxed) < 16) {
          std::fprintf(stderr,
                       "BSE FIX04 SIMD UV/mask mismatch at %d,%d changed=%u "
                       "nonfinite=%u native_mask=%04x candidate_mask=%04x max=%g rms=%g\n",
                       x, y, changed, nonfinite, native_mask, mask, max_error,
                       nonfinite < 16 ? std::sqrt(sum_squared / double(16 - nonfinite)) : 0.0);
        }
      }
#ifdef BSE_BAKE_MSVC_AVX2
      if (compact_axes && compact_grid_changed) {
        static std::atomic<unsigned int> compact_reports{0};
        if (compact_reports.fetch_add(1, std::memory_order_relaxed) < 16) {
          std::fprintf(stderr,
                       "BSE FIX04 compact grid mismatch at %d,%d count=%u changed=%u "
                       "nonfinite=%u max=%g rms=%g\n",
                       x, y, compact_grid_count, compact_grid_changed, compact_grid_nonfinite,
                       compact_grid_max,
                       compact_grid_count > compact_grid_nonfinite ?
                           std::sqrt(compact_grid_squared /
                                     double(compact_grid_count - compact_grid_nonfinite)) : 0.0);
        }
      }
#endif
      if (titan_cached_verify_batch_fix04()) {
        auto &batch = fusion_verify_worker_batch_fix04();
        ++batch.pixels;
        batch.prepared += unsigned(prepared_uv && uv_solver->vector_eligible);
        batch.native_uv += unsigned(!prepared_uv || !uv_solver->vector_eligible);
#ifdef BSE_BAKE_MSVC_AVX2
        batch.vector += unsigned(vector_uv);
        batch.fused += unsigned(fused_uv_coverage);
        batch.compact += unsigned(compact_axes);
#endif
        batch.changed += changed;
        batch.nonfinite += nonfinite;
        batch.masks += unsigned(native_mask != mask);
        batch.squared += sum_squared;
        batch.maximum = std::max(batch.maximum, max_error);
#ifdef BSE_BAKE_MSVC_AVX2
        batch.grid_samples += compact_grid_count;
        batch.grid_changed += compact_grid_changed;
        batch.grid_nonfinite += compact_grid_nonfinite;
        batch.grid_squared += compact_grid_squared;
        batch.grid_maximum = std::max(batch.grid_maximum, compact_grid_max);
#endif
        if (batch.pixels >= 4096) {
          batch.flush();
        }
      }
      mask = native_mask;
    }
#ifdef BSE_BAKE_MSVC_AVX2
    /* Avoid evaluating rejected lanes: use the vector path only for full coverage. */
    const bool vector_grid = avx2_available && mask == 0xffffu &&
                             (cache_flags ? cached_avx2_grid_fix04 : bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_AVX2_GRID_FIX04", true));
    if (vector_grid && !fused_grid) {
      float gx[3], gy[3];
      /* Verification replaces candidate UVs with native values. Repack only
       * in that case or when the scalar solver produced the batch. */
      if (!vector_uv || verify_simd) {
        for (int i = 0; i < 16; ++i) {
          u[i] = bary_batch[i].x;
          v[i] = bary_batch[i].y;
        }
      }
      for (int i = 0; i < 3; ++i) {
        gx[i] = triangle.grid_uvs[i].x;
        gy[i] = triangle.grid_uvs[i].y;
      }
      ::blender::render::multires_bake_avx2_grid(u, v, gx, gy, grid_x, grid_y);
    }
#endif
    for (int i = 0; i < 16; ++i) {
      if (!(mask & (1u << i))) {
        continue;
      }
      const float2 bary =
#ifdef BSE_BAKE_MSVC_AVX2
          fused_uv_coverage && !verify_simd ? float2(u[i], v[i]) :
#endif
          bary_batch[i];
      packet.bary[packet.count] = bary;
#ifdef BSE_BAKE_MSVC_AVX2
      const unsigned int group_mask = 15u << (i & ~3);
      if (fused_grid && (fused_mask & group_mask) == group_mask) {
        packet.grid[packet.count] = float2(grid_x[i], grid_y[i]);
        if (verify_simd) {
          const float2 native = interp_barycentric_triangle(triangle.grid_uvs, bary);
          if (!(native.x == grid_x[i] && native.y == grid_y[i])) {
            static std::atomic<unsigned int> reports{0};
            if (reports.fetch_add(1, std::memory_order_relaxed) < 16) {
              std::fprintf(stderr, "BSE FIX04 fused grid mismatch at %d,%d\n", x, y);
            }
          }
          packet.grid[packet.count] = native;
        }
      }
      else if (vector_grid && !fused_grid) {
        packet.grid[packet.count] = float2(grid_x[i], grid_y[i]);
        if (verify_simd) {
          const float2 native = interp_barycentric_triangle(triangle.grid_uvs, bary);
          if (!(native.x == grid_x[i] && native.y == grid_y[i])) {
            static std::atomic<unsigned int> reports{0};
            if (reports.fetch_add(1, std::memory_order_relaxed) < 16) {
              std::fprintf(stderr, "BSE FIX04 SIMD grid mismatch at %d,%d\\n", x, y);
            }
          }
          packet.grid[packet.count] = native;
        }
      }
      else
#endif
      {
        packet.grid[packet.count] = interp_barycentric_triangle(triangle.grid_uvs, bary);
      }
      if (needs_mean) { bary_sum += bary; }
      ++packet.count;
    }
  }
  else {
    for (int sy = 0; sy < side; ++sy) {
      for (int sx = 0; sx < side; ++sx) {
        const float2 st{(x + (float(sx) + 0.5f) * inv) / tile.ibuf->x,
                        (y + (float(sy) + 0.5f) * inv) / tile.ibuf->y};
        const float2 bary = resolve_tri_uv(
            st, triangle.tex_uvs[0], triangle.tex_uvs[1], triangle.tex_uvs[2]);
        if (!barycentric_inside_triangle(bary)) {
          continue;
        }
        packet.bary[packet.count] = bary;
        packet.grid[packet.count] = interp_barycentric_triangle(triangle.grid_uvs, bary);
        if (needs_mean) { bary_sum += bary; }
        ++packet.count;
      }
    }
  }
  if (packet.count == 0) {
    if (!inside && !tile.pixel_owners().is_empty()) {
      return false;
    }
    packet.bary[0] = center;
    packet.grid[0] = interp_barycentric_triangle(triangle.grid_uvs, center);
    bary_sum = center;
    packet.count = 1;
    packet.center_fallback = true;
  }
  packet.reference = (inside || tile.pixel_owners().is_empty()) ?
                         center : bary_sum / float(packet.count);
  return true;
}

/* Caller must establish identical raster geometry, coverage ownership and
 * tile dimensions before admitting multiple consumers. */
static void fusion_evaluate_pixel(const FusionPixelSamples &packet,
                                  const RasterizeTriangle &triangle,
                                  const int2 &coord,
                                  Span<FusionPixelConsumer> consumers)
{
  const bool reuse = bake_hot_flag_fix17(&BakeHotFlagsFix17::sample_reuse, "BLENDER_MULTIRES_BAKE_SAMPLE_REUSE_FIX04");
  const bool reuse_normals = bake_hot_flag_fix17(&BakeHotFlagsFix17::normal_sample_reuse, "BLENDER_MULTIRES_BAKE_NORMAL_SAMPLE_REUSE_FIX16");
  const bool trace_pixel = bake_hot_flag_fix17(&BakeHotFlagsFix17::pixel_trace, "BLENDER_MULTIRES_BAKE_PIXEL_TRACE_FIX09");
  const int side = multires_bake_quality_sample_side();
  const bool full_center = bake_hot_flag_fix17(&BakeHotFlagsFix17::vector_center, "BLENDER_MULTIRES_BAKE_VECTOR_CENTER_FIX04") &&
                           side > 1 && packet.count == side * side;
  const bool shared_center = full_center &&
                             bake_hot_flag_fix17(&BakeHotFlagsFix17::shared_center, "BLENDER_MULTIRES_BAKE_SHARED_CENTER_FIX04");
  float2 center_grid(0.0f, 0.0f);
  bool center_grid_ready = false;
  const void *keys[4] = {};
  bool normal_keys[4] = {};
  float3 sums[4];
  int cached = 0;
  const void *center_keys[4] = {};
  float3 center_values[4];
  int center_cached = 0;
  const bool share_cells = consumers.size() > 1 && packet.count > 0 && packet.count <= 16 &&
                           bake_hot_flag_fix17(&BakeHotFlagsFix17::shared_grid_cell, "BLENDER_MULTIRES_BAKE_SHARED_GRID_CELL_FIX16");
  BakeGridCellFix16 cells[16];
  int prepared_side = 0;
  int eligible_side = 0;
  if (share_cells) {
    int sides[4] = {};
    const void *sample_keys[4] = {};
    bool sample_normal_keys[4] = {};
    int count = 0;
    for (const FusionPixelConsumer &consumer : consumers) {
      if (full_center && consumer.baker->quality_full_center_only()) {
        continue;
      }
      const int candidate = consumer.baker->quality_grid_side();
      if (candidate < 2 || candidate > 4097) {
        continue;
      }
      const void *candidate_key = reuse ? consumer.baker->quality_sample_key() : nullptr;
      bool candidate_normal = false;
      if (!candidate_key && reuse_normals) {
        candidate_key = consumer.baker->quality_normal_sample_key();
        candidate_normal = candidate_key != nullptr;
      }
      bool duplicate = false;
      for (int j = 0; j < count; ++j) {
        if (candidate_key && sample_keys[j] == candidate_key &&
            sample_normal_keys[j] == candidate_normal) {
          duplicate = true;
          break;
        }
      }
      if (duplicate) {
        continue;
      }
      for (int j = 0; j < count; ++j) {
        if (sides[j] == candidate) {
          eligible_side = candidate;
          break;
        }
      }
      if (eligible_side != 0) {
        break;
      }
      if (count < 4) {
        sides[count] = candidate;
        sample_keys[count] = candidate_key;
        sample_normal_keys[count++] = candidate_normal;
      }
    }
  }
  for (const FusionPixelConsumer &consumer : consumers) {
    const int grid_side = eligible_side != 0 ? consumer.baker->quality_grid_side() : 0;
    const auto sample = [&](const int i) -> float3 {
      if (grid_side >= 2 && grid_side == eligible_side &&
          (prepared_side == 0 || prepared_side == grid_side)) {
        if (prepared_side == 0) {
          bool valid = true;
          for (int j = 0; j < packet.count; ++j) {
            const float2 uv = packet.grid[j];
            if (!std::isfinite(uv.x) || !std::isfinite(uv.y) ||
                uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f) {
              valid = false;
              break;
            }
            cells[j] = BakeGridCellFix16::prepare(uv, grid_side);
          }
          prepared_side = valid ? grid_side : -1;
        }
        if (prepared_side != grid_side) {
          return consumer.baker->bake_quality_sample(
              triangle, packet.bary[i], packet.grid[i], *consumer.result);
        }
        return consumer.baker->bake_quality_prepared_cell(
            triangle, packet.bary[i], packet.grid[i], cells[i], *consumer.result);
      }
      return consumer.baker->bake_quality_sample(
          triangle, packet.bary[i], packet.grid[i], *consumer.result);
    };
    float3 sum(0.0f, 0.0f, 0.0f);
    const void *key = reuse ? consumer.baker->quality_sample_key() : nullptr;
    bool normal_key = false;
    if (!key && reuse_normals) {
      key = consumer.baker->quality_normal_sample_key();
      normal_key = key != nullptr;
    }
    int hit = -1;
    if (key) {
      for (int i = 0; i < cached; ++i) {
        if (keys[i] == key && normal_keys[i] == normal_key) { hit = i; break; }
      }
    }
    const bool center_only = full_center && consumer.baker->quality_full_center_only();
    if (center_only) {
      /* Vector finalization uses the exact center and ignores the sum. */
    }
    else if (hit >= 0) {
      sum = sums[hit];
    }
    else if (packet.center_fallback) {
      sum = sample(0);
    }
    else {
      for (int i = 0; i < packet.count; ++i) {
        sum += sample(i);
      }
    }
    if (!center_only && key && hit < 0 && cached < 4) {
      keys[cached] = key;
      normal_keys[cached] = normal_key;
      sums[cached++] = sum;
    }
    float3 value;
    if (center_only && shared_center) {
      const void *center_key = consumer.baker->quality_sample_key();
      int center_hit = -1;
      if (center_key) {
        for (int i = 0; i < center_cached; ++i) {
          if (center_keys[i] == center_key) { center_hit = i; break; }
        }
      }
      float3 displacement;
      if (center_hit >= 0) {
        displacement = center_values[center_hit];
      }
      else {
        if (!center_grid_ready) {
          center_grid = interp_barycentric_triangle(triangle.grid_uvs, packet.reference);
          center_grid_ready = true;
        }
        displacement = consumer.baker->bake_quality_sample(
            triangle, packet.reference, center_grid, *consumer.result);
        if (center_key && center_cached < 4) {
          center_keys[center_cached] = center_key;
          center_values[center_cached++] = displacement;
        }
      }
      value = consumer.baker->quality_finalize_center(triangle, packet.reference, displacement);
    }
    else {
      value = consumer.baker->finalize_quality_samples_at_pixel(
          triangle, packet.reference, sum, packet.count);
    }
    if (trace_pixel &&
        consumer.tile->ibuf->x == 512 && consumer.tile->ibuf->y == 512 &&
        ((coord.y == 476 && coord.x == 170) ||
         (coord.y == 471 && (coord.x == 435 || coord.x == 462)) ||
         (coord.y == 472 && coord.x == 355))) {
      std::fprintf(stderr,
                   "[FIX09_VECTOR] x=%d y=%d triangle=%u grid=%d samples=%d ref=(%.9g,%.9g) sum=(%.9g,%.9g,%.9g) value=(%.9g,%.9g,%.9g)\n",
                   coord.x, coord.y, triangle.raster_index, triangle.grid_index, packet.count,
                   double(packet.reference.x), double(packet.reference.y),
                   double(sum.x), double(sum.y), double(sum.z),
                   double(value.x), double(value.y), double(value.z));
      for (int j = 0; j < packet.count; ++j) {
        std::fprintf(stderr, "[FIX09_SAMPLE] x=%d y=%d triangle=%u sample=%d bary=(%.9g,%.9g) grid=(%.9g,%.9g)\n",
                     coord.x, coord.y, triangle.raster_index, j,
                     double(packet.bary[j].x), double(packet.bary[j].y),
                     double(packet.grid[j].x), double(packet.grid[j].y));
      }
    }
    if (float *pixels = consumer.tile->fusion_pixels) {
      /* Exclusive storage was bound before workers started. The common
       * owner lock serializes both outputs; no per-pixel ImBuf metadata writes. */
      float *dst = pixels + (int64_t(coord.y) * consumer.tile->ibuf->x + coord.x) * 4;
      dst[0] = value.x;
      dst[1] = value.y;
      dst[2] = value.z;
      dst[3] = 1.0f;
    }
    else {
      consumer.baker->write_pixel(*consumer.tile, coord, value);
    }
  }
}

static bool flush_pixel(const MultiresBaker &baker,
                        const RasterizeTile &tile,
                        const RasterizeTriangle &triangle,
                        const int x,
                        const int y,
                        RasterizeResult &result,
                        const float2 *prepared_center = nullptr,
                                 const FusionPreparedUVFix04 *shared_uv = nullptr)
{
  const int quality_side = baker.supports_quality_supersampling() ?
                               multires_bake_quality_sample_side() :
                               1;

  if (quality_side <= 1) {
    const float2 st{(x + 0.5f) / tile.ibuf->x, (y + 0.5f) / tile.ibuf->y};

    const float2 bary_uv = prepared_center ? *prepared_center : resolve_tri_uv(
        st, triangle.tex_uvs[0], triangle.tex_uvs[1], triangle.tex_uvs[2]);
    const float2 grid_uv = interp_barycentric_triangle(triangle.grid_uvs, bary_uv);

    const float3 baked_pixel = baker.bake_pixel(triangle, bary_uv, grid_uv, result);
    baker.write_pixel(tile, int2(x, y), baked_pixel);
    return true;
  }

  if (quality_side <= 4 && tile.fusion_follower_count > 0) {
    FusionPixelSamples packet;
    if (!fusion_collect_pixel(tile, triangle, x, y, quality_side, packet, prepared_center, shared_uv)) {
      return false;
    }
    BLI_assert(tile.fusion_follower_count < RasterizeTile::fusion_max_consumers);
    RasterizeResult follower_results[RasterizeTile::fusion_max_consumers - 1];
    FusionPixelConsumer consumers[RasterizeTile::fusion_max_consumers] = {};
    consumers[0] = {&baker, &tile, &result};
    for (int i = 0; i < tile.fusion_follower_count; ++i) {
      consumers[i + 1] = {tile.fusion_followers[i], tile.fusion_follower_tiles[i],
                          &follower_results[i]};
    }
    fusion_evaluate_pixel(packet, triangle, int2(x, y),
                          Span<FusionPixelConsumer>(consumers, 1 + tile.fusion_follower_count));
    return true;
  }

  float3 sum(0.0f, 0.0f, 0.0f);
  float2 bary_sum(0.0f, 0.0f);
  int valid_samples = 0;
  /* Vector displacement uses the exact center for fully covered pixels.
   * Defer geometric sampling until coverage is known, retaining sample order
   * for partial coverage. Other bakers keep their original evaluation path. */
  const bool defer_geometry = quality_side <= 4 && baker.quality_full_center_only() &&
                              bake_hot_flag_fix17(&BakeHotFlagsFix17::scalar_center_only, "BLENDER_MULTIRES_BAKE_SCALAR_CENTER_ONLY_FIX16");
  float2 deferred_bary[16];
  const float inv_side = 1.0f / float(quality_side);
  const float2 center_st{(x + 0.5f) / tile.ibuf->x, (y + 0.5f) / tile.ibuf->y};
  const float2 center_bary_uv = prepared_center ? *prepared_center : resolve_tri_uv(
      center_st, triangle.tex_uvs[0], triangle.tex_uvs[1], triangle.tex_uvs[2]);
  const bool center_inside = barycentric_inside_triangle(center_bary_uv);

  const bool reuse_axes = quality_side <= 4 &&
                          bake_hot_flag_fix17(&BakeHotFlagsFix17::scalar_uv_axes, "BLENDER_MULTIRES_BAKE_SCALAR_UV_AXES_FIX16");
  float axis_x[4], axis_y[4];
  if (reuse_axes) {
    for (int i = 0; i < quality_side; ++i) {
      const float offset = (float(i) + 0.5f) * inv_side;
      axis_x[i] = (x + offset) / tile.ibuf->x;
      axis_y[i] = (y + offset) / tile.ibuf->y;
    }
  }
  for (int sample_y = 0; sample_y < quality_side; sample_y++) {
    for (int sample_x = 0; sample_x < quality_side; sample_x++) {
      const float2 st = reuse_axes ?
          float2(axis_x[sample_x], axis_y[sample_y]) :
          float2((x + (float(sample_x) + 0.5f) * inv_side) / tile.ibuf->x,
                 (y + (float(sample_y) + 0.5f) * inv_side) / tile.ibuf->y);

      const float2 bary_uv = shared_uv ? shared_uv->resolve(st, triangle) : resolve_tri_uv(
          st, triangle.tex_uvs[0], triangle.tex_uvs[1], triangle.tex_uvs[2]);

      if (!barycentric_inside_triangle(bary_uv)) {
        continue;
      }

      if (defer_geometry) {
        deferred_bary[valid_samples] = bary_uv;
      }
      else {
        const float2 grid_uv = interp_barycentric_triangle(triangle.grid_uvs, bary_uv);
        sum += baker.bake_quality_sample(triangle, bary_uv, grid_uv, result);
      }
      bary_sum += bary_uv;
      valid_samples++;
    }
  }

  if (defer_geometry && valid_samples != quality_side * quality_side) {
    for (int i = 0; i < valid_samples; ++i) {
      const float2 grid_uv = interp_barycentric_triangle(triangle.grid_uvs, deferred_bary[i]);
      sum += baker.bake_quality_sample(triangle, deferred_bary[i], grid_uv, result);
    }
  }

  if (valid_samples == 0) {
    if (!center_inside && !tile.pixel_owners().is_empty()) {
      return false;
    }
    const float2 grid_uv = interp_barycentric_triangle(triangle.grid_uvs, center_bary_uv);
    sum = baker.bake_quality_sample(triangle, center_bary_uv, grid_uv, result);
    bary_sum = center_bary_uv;
    valid_samples = 1;
  }

  /* At an outer UV edge the texel center may be outside the chosen triangle.
   * Use an interior reference for TBN instead of extrapolating its attributes.
   * Interior texels retain the existing exact center reference. */
  const float2 reference_bary_uv =
      (center_inside || tile.pixel_owners().is_empty()) ?
          center_bary_uv :
          bary_sum / float(valid_samples);
  const float3 final_value = baker.finalize_quality_samples_at_pixel(
      triangle, reference_bary_uv, sum, valid_samples);
  if (bake_hot_flag_fix17(&BakeHotFlagsFix17::pixel_trace, "BLENDER_MULTIRES_BAKE_PIXEL_TRACE_FIX09") &&
      tile.ibuf->x == 512 && tile.ibuf->y == 512 &&
      ((y == 476 && x == 170) || (y == 471 && (x == 435 || x == 462)) ||
       (y == 472 && x == 355))) {
    std::fprintf(stderr, "[FIX09_NATIVE] x=%d y=%d triangle=%u grid=%d samples=%d ref=(%.9g,%.9g) sum=(%.9g,%.9g,%.9g) value=(%.9g,%.9g,%.9g)\n",
                 x, y, triangle.raster_index, triangle.grid_index, valid_samples,
                 double(reference_bary_uv.x), double(reference_bary_uv.y),
                 double(sum.x), double(sum.y), double(sum.z),
                 double(final_value.x), double(final_value.y), double(final_value.z));
  }
  baker.write_pixel(tile, int2(x, y), final_value);
  return true;
}


static int coverage_bit_count(uint16_t bits)
{
  int count = 0;
  while (bits != 0) {
    count += int(bits & 1u);
    bits >>= 1;
  }
  return count;
}

static void coverage_store_sample(const MultiresBaker &baker,
                                  const RasterizeTile &tile,
                                  const RasterizeTriangle &triangle,
                                  const int x,
                                  const int y,
                                  const float2 sample_offset,
                                  const int sample_index,
                                  RasterizeResult &result,
                                  const CoveragePreparedUVFix17 *coverage_uv)
{
  const int w = tile.ibuf->x;
  const int h = tile.ibuf->y;
  if (x < 0 || x >= w || y < 0 || y >= h || !tile.contains_row(y) || tile.coverage_locks == nullptr) {
    return;
  }

  const float2 st{(x + sample_offset.x) / w, (y + sample_offset.y) / h};
  const float2 bary_uv = coverage_uv ? coverage_uv->resolve(st, triangle) : resolve_tri_uv(
      st, triangle.tex_uvs[0], triangle.tex_uvs[1], triangle.tex_uvs[2]);
  if (!barycentric_inside_triangle(bary_uv)) {
    return;
  }

  const float2 grid_uv = interp_barycentric_triangle(triangle.grid_uvs, bary_uv);
  const float3 value = baker.bake_pixel(triangle, bary_uv, grid_uv, result);
  const int64_t pixel = int64_t(y) * w + x;
  const uint16_t bit = uint16_t(1u << sample_index);

  SpinLock *lock = tile.exclusive_region ? nullptr : &tile.coverage_locks->for_pixel(pixel);
  if (lock) { BLI_spin_lock(lock); }
  uint16_t &coverage = tile.scalar_scratch().displacement_coverage_mask[tile.scalar_index(pixel)];
  if (bake_hot_flag_fix17(&BakeHotFlagsFix17::pixel_trace, "BLENDER_MULTIRES_BAKE_PIXEL_TRACE_FIX09") &&
      w == 512 && h == 512 && x == 355 && y == 472) {
    std::fprintf(stderr, "[FIX09_SCALAR] x=%d y=%d triangle=%u grid=%d sample=%d accepted=%d mask=%u bary=(%.9g,%.9g) uv=(%.9g,%.9g) value=%.9g sum_before=%.9g\n",
                 x, y, triangle.raster_index, triangle.grid_index, sample_index,
                 int((coverage & bit) == 0), unsigned(coverage),
                 double(bary_uv.x), double(bary_uv.y), double(grid_uv.x), double(grid_uv.y),
                 double(value.x), double(tile.extra_buffers->displacement_buffer[pixel]));
  }
  if ((coverage & bit) == 0) {
    coverage |= bit;
    tile.extra_buffers->displacement_buffer[pixel] += value.x;
  }
  if (lock) { BLI_spin_unlock(lock); }
}

static void coverage_store_center_sample(const MultiresBaker &baker,
                                         const RasterizeTile &tile,
                                         const RasterizeTriangle &triangle,
                                         const int x,
                                         const int y,
                                         RasterizeResult &result,
                                         const CoveragePreparedUVFix17 *coverage_uv)
{
  const int w = tile.ibuf->x;
  const int h = tile.ibuf->y;
  if (x < 0 || x >= w || y < 0 || y >= h || !tile.contains_row(y) || tile.coverage_locks == nullptr) {
    return;
  }

  const float2 st{(x + 0.5f) / w, (y + 0.5f) / h};
  const float2 bary_uv = coverage_uv ? coverage_uv->resolve(st, triangle) : resolve_tri_uv(
      st, triangle.tex_uvs[0], triangle.tex_uvs[1], triangle.tex_uvs[2]);
  if (!barycentric_inside_triangle(bary_uv)) {
    return;
  }

  const float2 grid_uv = interp_barycentric_triangle(triangle.grid_uvs, bary_uv);
  const float3 value = baker.bake_pixel(triangle, bary_uv, grid_uv, result);
  const int64_t pixel = int64_t(y) * w + x;

  SpinLock *lock = tile.exclusive_region ? nullptr : &tile.coverage_locks->for_pixel(pixel);
  if (lock) { BLI_spin_lock(lock); }
  if (bake_hot_flag_fix17(&BakeHotFlagsFix17::pixel_trace, "BLENDER_MULTIRES_BAKE_PIXEL_TRACE_FIX09") &&
      w == 512 && h == 512 && x == 355 && y == 472) {
    std::fprintf(stderr, "[FIX09_CENTER] x=%d y=%d triangle=%u grid=%d accepted=%d bary=(%.9g,%.9g) uv=(%.9g,%.9g) value=%.9g\n",
                 x, y, triangle.raster_index, triangle.grid_index,
                 int(tile.scalar_scratch().displacement_center_valid[tile.scalar_index(pixel)] == 0),
                 double(bary_uv.x), double(bary_uv.y), double(grid_uv.x), double(grid_uv.y), double(value.x));
  }
  if (tile.scalar_scratch().displacement_center_valid[tile.scalar_index(pixel)] == 0) {
    tile.scalar_scratch().displacement_center_buffer[tile.scalar_index(pixel)] = value.x;
    tile.scalar_scratch().displacement_center_valid[tile.scalar_index(pixel)] = 1;
  }
  if (lock) { BLI_spin_unlock(lock); }
}

/* Preserve ordinary scanline rounding, but never convert out-of-range floats
 * to int. A nonfinite edge is rejected by its caller; the defensive guard
 * here also keeps this helper safe in isolation. */
static int raster_clamped_ceil(const float coordinate, const int extent)
{
  if (extent <= 0 || !std::isfinite(coordinate)) {
    return 0;
  }
  return int(std::clamp(double(ceilf(coordinate)), 0.0, double(extent)));
}

static bool raster_finite_triangle(const float2 &a, const float2 &b, const float2 &c)
{
  return std::isfinite(a.x) && std::isfinite(a.y) &&
         std::isfinite(b.x) && std::isfinite(b.y) &&
         std::isfinite(c.x) && std::isfinite(c.y);
}

static void rasterize_half_center_reference(const MultiresBaker &baker,
                                            const RasterizeTile &tile,
                                            const RasterizeTriangle &triangle,
                                            const float2 &s0,
                                            const float2 &s1,
                                            const float2 &l0,
                                            const float2 &l1,
                                            const int y0_in,
                                            const int y1_in,
                                            const bool is_mid_right,
                                            RasterizeResult &result,
                                            const CoveragePreparedUVFix17 *coverage_uv)
{
  const bool s_stable = fabsf(s1.y - s0.y) > FLT_EPSILON;
  const bool l_stable = fabsf(l1.y - l0.y) > FLT_EPSILON;
  const int w = tile.ibuf->x;
  const int h = tile.ibuf->y;

  if (y1_in <= 0 || y0_in >= h) {
    return;
  }

  const int y0 = std::max(std::max(0, y0_in), tile.region_y_begin);
  const int y1 = std::min(std::min(h, y1_in), tile.region_y_end);

  for (int y = y0; y < y1; y++) {
    float xl = s_stable ? s0.x + ((s1.x - s0.x) * (y - s0.y)) / (s1.y - s0.y) : s0.x;
    float xr = l_stable ? l0.x + ((l1.x - l0.x) * (y - l0.y)) / (l1.y - l0.y) : l0.x;
    if (is_mid_right) {
      std::swap(xl, xr);
    }

    if (!std::isfinite(xl) || !std::isfinite(xr)) {
      continue;
    }
    const int xb = raster_clamped_ceil(xl, w);
    const int xe = raster_clamped_ceil(xr, w);
    if (xe <= 0 || xb >= w) {
      continue;
    }


    for (int x = xb; x < xe; x++) {
      coverage_store_center_sample(baker, tile, triangle, x, y, result, coverage_uv);
    }
  }
}

static void rasterize_triangle_center_reference(const MultiresBaker &baker,
                                                const RasterizeTile &tile,
                                                const RasterizeTriangle &triangle,
                                                RasterizeResult &result,
                                                const CoveragePreparedUVFix17 *coverage_uv)
{
  const float2 size(tile.ibuf->x, tile.ibuf->y);
  const float2 center_offset(0.5f, 0.5f);

  float2 low = triangle.tex_uvs[0] * size - center_offset;
  float2 mid = triangle.tex_uvs[1] * size - center_offset;
  float2 high = triangle.tex_uvs[2] * size - center_offset;

  if ((low.x == mid.x && low.y == mid.y) ||
      (low.x == high.x && low.y == high.y) ||
      (mid.x == high.x && mid.y == high.y))
  {
    return;
  }

  if (!raster_finite_triangle(low, mid, high)) {
    return;
  }
  if (low.y > mid.y && low.y > high.y) {
    std::swap(high, low);
  }
  else if (mid.y > high.y) {
    std::swap(high, mid);
  }
  if (low.y > mid.y) {
    std::swap(low, mid);
  }

  const float orientation = math::cross(mid - high, high - low);
  if (!std::isfinite(orientation)) {
    return;
  }
  const bool mid_right = orientation > 0;
  const int y0 = raster_clamped_ceil(low.y, tile.ibuf->y);
  const int ym = raster_clamped_ceil(mid.y, tile.ibuf->y);
  const int y1 = raster_clamped_ceil(high.y, tile.ibuf->y);

  rasterize_half_center_reference(
      baker, tile, triangle, low, mid, low, high, y0, ym, mid_right, result, coverage_uv);
  rasterize_half_center_reference(
      baker, tile, triangle, mid, high, low, high, ym, y1, mid_right, result, coverage_uv);
}

static void rasterize_half_coverage(const MultiresBaker &baker,
                                    const RasterizeTile &tile,
                                    const RasterizeTriangle &triangle,
                                    const float2 &s0,
                                    const float2 &s1,
                                    const float2 &l0,
                                    const float2 &l1,
                                    const int y0_in,
                                    const int y1_in,
                                    const bool is_mid_right,
                                    const float2 sample_offset,
                                    const int sample_index,
                                    RasterizeResult &result,
                                    const CoveragePreparedUVFix17 *coverage_uv)
{
  const bool s_stable = fabsf(s1.y - s0.y) > FLT_EPSILON;
  const bool l_stable = fabsf(l1.y - l0.y) > FLT_EPSILON;
  const int w = tile.ibuf->x;
  const int h = tile.ibuf->y;
  if (y1_in <= 0 || y0_in >= h) {
    return;
  }

  const int y0 = std::max(std::max(0, y0_in), tile.region_y_begin);
  const int y1 = std::min(std::min(h, y1_in), tile.region_y_end);
  for (int y = y0; y < y1; y++) {
    float xl = s_stable ? s0.x + ((s1.x - s0.x) * (y - s0.y)) / (s1.y - s0.y) : s0.x;
    float xr = l_stable ? l0.x + ((l1.x - l0.x) * (y - l0.y)) / (l1.y - l0.y) : l0.x;
    if (is_mid_right) {
      std::swap(xl, xr);
    }

    if (!std::isfinite(xl) || !std::isfinite(xr)) {
      continue;
    }
    const int xb = raster_clamped_ceil(xl, w);
    const int xe = raster_clamped_ceil(xr, w);
    if (xe <= 0 || xb >= w) {
      continue;
    }

    for (int x = xb; x < xe; x++) {
      coverage_store_sample(
          baker, tile, triangle, x, y, sample_offset, sample_index, result, coverage_uv);
    }
  }
}

static void rasterize_triangle_coverage(const MultiresBaker &baker,
                                        const RasterizeTile &tile,
                                        const RasterizeTriangle &triangle,
                                        const float2 sample_offset,
                                        const int sample_index,
                                        RasterizeResult &result,
                                        const CoveragePreparedUVFix17 *coverage_uv)
{
  const float2 size(tile.ibuf->x, tile.ibuf->y);
  float2 low = triangle.tex_uvs[0] * size - sample_offset;
  float2 mid = triangle.tex_uvs[1] * size - sample_offset;
  float2 high = triangle.tex_uvs[2] * size - sample_offset;

  if ((low.x == mid.x && low.y == mid.y) ||
      (low.x == high.x && low.y == high.y) ||
      (mid.x == high.x && mid.y == high.y))
  {
    return;
  }

  if (!raster_finite_triangle(low, mid, high)) {
    return;
  }
  if (low.y > mid.y && low.y > high.y) {
    std::swap(high, low);
  }
  else if (mid.y > high.y) {
    std::swap(high, mid);
  }
  if (low.y > mid.y) {
    std::swap(low, mid);
  }

  const float orientation = math::cross(mid - high, high - low);
  if (!std::isfinite(orientation)) {
    return;
  }
  const bool mid_right = orientation > 0;
  const int y0 = raster_clamped_ceil(low.y, tile.ibuf->y);
  const int ym = raster_clamped_ceil(mid.y, tile.ibuf->y);
  const int y1 = raster_clamped_ceil(high.y, tile.ibuf->y);

  rasterize_half_coverage(
      baker, tile, triangle, low, mid, low, high, y0, ym, mid_right, sample_offset, sample_index, result, coverage_uv);
  rasterize_half_coverage(
      baker, tile, triangle, mid, high, low, high, ym, y1, mid_right, sample_offset, sample_index, result, coverage_uv);
}

static void finalize_displacement_coverage(const MultiresBaker &baker,
                                           const RasterizeTile &tile)
{
  const int side = multires_bake_quality_sample_side();
  if (!baker.supports_quality_coverage() || side <= 1 || side > 4 ||
      tile.scalar_scratch().displacement_coverage_mask.is_empty())
  {
    return;
  }

  const int64_t pixels = IMB_get_pixel_count(tile.ibuf);
  const int64_t begin = tile.regional_scalar ? tile.regional_scalar_offset : 0;
  const int64_t end = tile.regional_scalar ?
      std::min(pixels, int64_t(tile.region_y_end) * tile.ibuf->x) : pixels;
  for (int64_t pixel = begin; pixel < end; pixel++) {
    const uint16_t coverage = tile.scalar_scratch().displacement_coverage_mask[tile.scalar_index(pixel)];
    if (coverage == 0) {
      continue;
    }
    const int count = coverage_bit_count(coverage);
    const int full_sample_count = side * side;

    float value;
    if (count == full_sample_count &&
        !tile.scalar_scratch().displacement_center_valid.is_empty() &&
        tile.scalar_scratch().displacement_center_valid[tile.scalar_index(pixel)] != 0)
    {
      value = tile.scalar_scratch().displacement_center_buffer[tile.scalar_index(pixel)];
    }
    else {
      value = tile.extra_buffers->displacement_buffer[pixel] / float(count);
    }

    tile.extra_buffers->displacement_buffer[pixel] = value;
    tile.extra_buffers->mask_buffer[pixel] = FILTER_MASK_USED;

    const int x = int(pixel % tile.ibuf->x);
    const int y = int(pixel / tile.ibuf->x);
    baker.write_pixel(tile, int2(x, y), float3(value));
  }
}

static void set_rast_triangle(const MultiresBaker &baker,
                              const RasterizeTile &tile,
                              const RasterizeTriangle &triangle,
                              const int x,
                              const int y,
                              RasterizeResult &result,
                              const FusionPreparedUVFix04 *shared_uv = nullptr)
{
  const int w = tile.ibuf->x;
  const int h = tile.ibuf->y;

  if (x >= 0 && x < w && y >= 0 && y < h && tile.contains_row(y)) {
    const int64_t pixel = int64_t(y) * w + x;
    if (!tile.pixel_owners().is_empty()) {
      /* Exclusive row bands can reject a losing triangle before computing
       * barycentrics. Its best possible key assumes center containment.
       * Shared bands retain the original locked path to avoid a data race. */
      if (tile.exclusive_region &&
          bake_hot_flag_fix17(&BakeHotFlagsFix17::owner_reject, "BLENDER_MULTIRES_BAKE_UV_OWNER_REJECT_FIX16") &&
          !tile.pixel_owners().better(tile.owner_index(pixel), uint64_t(triangle.raster_index)))
      {
        return;
      }
      const float2 st{(x + 0.5f) / w, (y + 0.5f) / h};
      const float2 bary_uv = resolve_tri_uv(
          st, triangle.tex_uvs[0], triangle.tex_uvs[1], triangle.tex_uvs[2]);
      /* Prefer a triangle containing the center. Break overlap and seam ties
       * by mesh order, never by which worker happens to finish first. */
      const uint64_t owner =
          (uint64_t(!barycentric_inside_triangle(bary_uv)) << 32) | triangle.raster_index;
      SpinLock *lock = tile.exclusive_region ? nullptr : &tile.coverage_locks->for_pixel(pixel);
      if (lock) { BLI_spin_lock(lock); }
      QualityPixelOwners &owners = tile.pixel_owners();
      if (owners.better(tile.owner_index(pixel), owner) && flush_pixel(baker, tile, triangle, x, y, result,
          (bake_hot_flag_fix17(&BakeHotFlagsFix17::center_reuse, "BLENDER_MULTIRES_BAKE_CENTER_REUSE_FIX04") ||
           bake_hot_flag_fix17(&BakeHotFlagsFix17::uv_center_reuse, "BLENDER_MULTIRES_BAKE_UV_CENTER_REUSE_FIX16")) ?
              &bary_uv : nullptr, shared_uv)) {
        owners.publish(tile.owner_index(pixel), owner);
        tile.extra_buffers->mask_buffer[pixel] = FILTER_MASK_USED;
        for (int i = 0; i < tile.fusion_follower_count; ++i) {
          tile.fusion_follower_tiles[i]->extra_buffers->mask_buffer[pixel] = FILTER_MASK_USED;
        }
      }
      if (lock) { BLI_spin_unlock(lock); }
      return;
    }
    if (tile.extra_buffers->mask_buffer[pixel] == FILTER_MASK_NULL) {
      tile.extra_buffers->mask_buffer[pixel] = FILTER_MASK_USED;
      flush_pixel(baker, tile, triangle, x, y, result, nullptr, shared_uv);
    }
  }
}

static void rasterize_half(const MultiresBaker &baker,
                           const RasterizeTile &tile,
                           const RasterizeTriangle &triangle,
                           const float2 &s0,
                           const float2 &s1,
                           const float2 &l0,
                           const float2 &l1,
                           const int y0_in,
                           const int y1_in,
                           const bool is_mid_right,
                           RasterizeResult &result)
{
  const bool s_stable = fabsf(s1.y - s0.y) > FLT_EPSILON;
  const bool l_stable = fabsf(l1.y - l0.y) > FLT_EPSILON;
  const int w = tile.ibuf->x;
  const int h = tile.ibuf->y;

  if (y1_in <= 0 || y0_in >= h) {
    return;
  }

  const int y0 = std::max(std::max(0, y0_in), tile.region_y_begin);
  const int y1 = std::min(std::min(h, y1_in), tile.region_y_end);

  for (int y = y0; y < y1; y++) {
    /* `-b(x-x0) + a(y-y0) = 0`. */
    float x_l = s_stable ? (s0.x + (((s1.x - s0.x) * (y - s0.y)) / (s1.y - s0.y))) : s0.x;
    float x_r = l_stable ? (l0.x + (((l1.x - l0.x) * (y - l0.y)) / (l1.y - l0.y))) : l0.x;
    if (is_mid_right) {
      std::swap(x_l, x_r);
    }

    if (!std::isfinite(x_l) || !std::isfinite(x_r)) {
      continue;
    }
    const int iXl = raster_clamped_ceil(x_l, w);
    const int iXr = raster_clamped_ceil(x_r, w);

    if (iXr > 0 && iXl < w) {

      for (int x = iXl; x < iXr; x++) {
        set_rast_triangle(baker, tile, triangle, x, y, result);
      }
    }
  }
}

/* Visit each candidate texel once using the triangle's extent across the
 * sample-row band. The shader still tests the existing fixed sample lattice.
 * This avoids both center-only culling and a full triangle bounding-box scan. */
static void rasterize_triangle_quality_pixels(const MultiresBaker &baker,
                                              const RasterizeTile &tile,
                                              const RasterizeTriangle &triangle,
                                              const int side,
                                              RasterizeResult &result)
{
  const bool reuse_uv = (side == 4 && tile.fusion_follower_count > 0 &&
                         titan_cached_prepared_uv_fix04() &&
                         titan_cached_triangle_uv_fix04()) ||
                        (side > 1 && tile.fusion_follower_count == 0 &&
                         titan_cached_scalar_triangle_uv_fix16());
  std::optional<FusionPreparedUVFix04> shared_uv;
  if (reuse_uv) {
    shared_uv.emplace(triangle);
  }
  const int w = tile.ibuf->x;
  const int h = tile.ibuf->y;
  double px[3], py[3];
  for (int i = 0; i < 3; i++) {
    px[i] = double(triangle.tex_uvs[i].x) * w;
    py[i] = double(triangle.tex_uvs[i].y) * h;
    if (!std::isfinite(px[i]) || !std::isfinite(py[i])) {
      return;
    }
  }
  const double area = (px[1] - px[0]) * (py[2] - py[0]) -
                      (py[1] - py[0]) * (px[2] - px[0]);
  if (area == 0.0) {
    return;
  }
  const double sample_min = 0.5 / side;
  const double sample_max = 1.0 - sample_min;
  const double y_min = std::min({py[0], py[1], py[2]});
  const double y_max = std::max({py[0], py[1], py[2]});
  /* Clamp before converting to int: UVs may lie well outside this UDIM tile. */
  const int y0 = std::max(tile.region_y_begin,
                          int(std::clamp(std::ceil(y_min - sample_max), 0.0, double(h))));
  const int y1 = std::min(tile.region_y_end,
                          int(std::clamp(std::floor(y_max - sample_min) + 1.0, 0.0, double(h))));
  /* FIX17-A01: cache invariant edge differences without changing division
   * order or sample bounds. Keep the original path available for A/B. */
  const bool reuse_edges = titan_cached_row_edge_reuse_fix17();
  double edge_dx[3] = {}, edge_dy[3] = {};
  if (reuse_edges) {
    for (int i = 0; i < 3; i++) {
      const int j = (i + 1) % 3;
      edge_dx[i] = px[j] - px[i];
      edge_dy[i] = py[j] - py[i];
    }
  }
  for (int y = y0; y < y1; y++) {
    const double row_min = y + sample_min;
    const double row_max = y + sample_max;
    double x_min = std::numeric_limits<double>::max();
    double x_max = -std::numeric_limits<double>::max();
    const auto include_x = [&](const double x) {
      x_min = std::min(x_min, x);
      x_max = std::max(x_max, x);
    };
    for (int i = 0; i < 3; i++) {
      if (py[i] >= row_min && py[i] <= row_max) {
        include_x(px[i]);
      }
      const int j = (i + 1) % 3;
      if (py[i] == py[j]) {
        continue;
      }
      for (const double row_edge : {row_min, row_max}) {
        const double t = (row_edge - py[i]) / (reuse_edges ? edge_dy[i] : (py[j] - py[i]));
        if (t >= 0.0 && t <= 1.0) {
          include_x(px[i] + t * (reuse_edges ? edge_dx[i] : (px[j] - px[i])));
        }
      }
    }
    if (x_min > x_max) {
      continue;
    }
    const int x0 = int(std::clamp(std::ceil(x_min - sample_max), 0.0, double(w)));
    const int x1 = int(std::clamp(std::floor(x_max - sample_min) + 1.0, 0.0, double(w)));
    for (int x = x0; x < x1; x++) {
      set_rast_triangle(baker, tile, triangle, x, y, result, shared_uv ? &*shared_uv : nullptr);
    }
  }
}

static void rasterize_triangle(const MultiresBaker &baker,
                               const RasterizeTile &tile,
                               const RasterizeTriangle &triangle,
                               RasterizeResult &result)
{
  const int side = baker.supports_quality_supersampling() ?
                       multires_bake_quality_sample_side() :
                       1;
  if (baker.supports_quality_coverage() && side > 1 && side <= 4 &&
      tile.coverage_locks != nullptr)
  {
    /* Center sample is kept only as the exact interior reference. */
    /* FIX17-B01: prepare the native scalar UV solver once per coverage
     * triangle, not once per sample; preserve sample order and extrema. */
    std::optional<CoveragePreparedUVFix17> coverage_uv;
    if (titan_cached_coverage_uv_reuse_fix17()) {
      coverage_uv.emplace(triangle);
    }
    const CoveragePreparedUVFix17 *coverage_solver = coverage_uv ? &*coverage_uv : nullptr;
    rasterize_triangle_center_reference(baker, tile, triangle, result, coverage_solver);

    const float inv = 1.0f / float(side);
    int sample_index = 0;
    for (int sy = 0; sy < side; sy++) {
      for (int sx = 0; sx < side; sx++, sample_index++) {
        const float2 sample_offset((float(sx) + 0.5f) * inv,
                                   (float(sy) + 0.5f) * inv);
        rasterize_triangle_coverage(
            baker, tile, triangle, sample_offset, sample_index, result, coverage_solver);
      }
    }
    return;
  }

  if (side > 1 && !tile.pixel_owners().is_empty()) {
    rasterize_triangle_quality_pixels(baker, tile, triangle, side, result);
    return;
  }

  const float2 ibuf_size(tile.ibuf->x, tile.ibuf->y);

  const float2 &st0_in = triangle.tex_uvs[0];
  const float2 &st1_in = triangle.tex_uvs[1];
  const float2 &st2_in = triangle.tex_uvs[2];

  float2 p_low = st0_in * ibuf_size - 0.5f;
  float2 p_mid = st1_in * ibuf_size - 0.5f;
  float2 p_high = st2_in * ibuf_size - 0.5f;

  /* Skip degenerates. */
  if ((p_low.x == p_mid.x && p_low.y == p_mid.y) || (p_low.x == p_high.x && p_low.y == p_high.y) ||
      (p_mid.x == p_high.x && p_mid.y == p_high.y))
  {
    return;
  }

  if (!raster_finite_triangle(p_low, p_mid, p_high)) {
    return;
  }
  /* Sort by T. */
  if (p_low.y > p_mid.y && p_low.y > p_high.y) {
    std::swap(p_high.x, p_low.x);
    std::swap(p_high.y, p_low.y);
  }
  else if (p_mid.y > p_high.y) {
    std::swap(p_high.x, p_mid.x);
    std::swap(p_high.y, p_mid.y);
  }

  if (p_low.y > p_mid.y) {
    std::swap(p_low.x, p_mid.x);
    std::swap(p_low.y, p_mid.y);
  }

  /* Check if mid-point is to the left or to the right of the lo-hi edge. */
  const float orientation = math::cross(p_mid - p_high, p_high - p_low);
  if (!std::isfinite(orientation)) {
    return;
  }
  const bool is_mid_right = orientation > 0;
  const int ylo = raster_clamped_ceil(p_low.y, tile.ibuf->y);
  const int yhi_beg = raster_clamped_ceil(p_mid.y, tile.ibuf->y);
  const int yhi = raster_clamped_ceil(p_high.y, tile.ibuf->y);

  rasterize_half(
      baker, tile, triangle, p_low, p_mid, p_low, p_high, ylo, yhi_beg, is_mid_right, result);
  rasterize_half(
      baker, tile, triangle, p_mid, p_high, p_low, p_high, yhi_beg, yhi, is_mid_right, result);
}

static void prepare_quad_triangles(const RasterizeQuad &quad, RasterizeTriangle (&triangles)[2])
{

  const int3 quad_split_data[2] = {{0, 1, 2}, {2, 3, 0}};
  uint32_t triangle_index = 0;
  for (const int3 &triangle_idx : Span(quad_split_data, 2)) {
    RasterizeTriangle &triangle = triangles[triangle_index];
    triangle.grid_index = quad.grid_index;
    triangle.is_flat = quad.is_flat;
    triangle.has_uv_tangents = quad.has_uv_tangents;
    triangle.raster_index = quad.raster_index * 2u + triangle_index++;
    triangle.grid_uvs[0] = quad.grid_uvs[triangle_idx.x];
    triangle.grid_uvs[1] = quad.grid_uvs[triangle_idx.y];
    triangle.grid_uvs[2] = quad.grid_uvs[triangle_idx.z];

    triangle.tex_uvs[0] = quad.tex_uvs[triangle_idx.x];
    triangle.tex_uvs[1] = quad.tex_uvs[triangle_idx.y];
    triangle.tex_uvs[2] = quad.tex_uvs[triangle_idx.z];

    triangle.positions[0] = quad.positions[triangle_idx.x];
    triangle.positions[1] = quad.positions[triangle_idx.y];
    triangle.positions[2] = quad.positions[triangle_idx.z];

    triangle.normals[0] = quad.normals[triangle_idx.x];
    triangle.normals[1] = quad.normals[triangle_idx.y];
    triangle.normals[2] = quad.normals[triangle_idx.z];

    if (triangle.has_uv_tangents) {
      triangle.uv_tangents[0] = quad.uv_tangents[triangle_idx.x];
      triangle.uv_tangents[1] = quad.uv_tangents[triangle_idx.y];
      triangle.uv_tangents[2] = quad.uv_tangents[triangle_idx.z];
    }

  }
}

static void rasterize_quad(const MultiresBaker &baker,
                           const RasterizeTile &tile,
                           const RasterizeQuad &quad,
                           RasterizeResult &result)
{
  /* Conservative rejection before constructing triangles. Nonfinite coordinates
   * retain the original raster path; two pixels cover all HQ sample offsets. */
  if (titan_cached_quad_cull_fix04() &&
      (tile.region_y_begin > 0 || tile.region_y_end < tile.ibuf->y))
  {
    double lo = double(tile.ibuf->y), hi = 0.0;
    bool finite = true;
    for (int i = 0; i < 4; ++i) {
      const double y = double(quad.tex_uvs[i].y) * tile.ibuf->y;
      if (!std::isfinite(y)) { finite = false; break; }
      lo = std::min(lo, y);
      hi = std::max(hi, y);
    }
    if (finite && (hi + 2.0 < tile.region_y_begin || lo - 2.0 >= tile.region_y_end)) {
      return;
    }
  }
  RasterizeTriangle triangles[2];
  prepare_quad_triangles(quad, triangles);
  if (tile.prepared_triangles) {
    tile.prepared_triangles->append(triangles[0]);
    tile.prepared_triangles->append(triangles[1]);
    return;
  }
  for (const RasterizeTriangle &triangle : triangles) {
    if (tile.shared_scalar_baker && tile.shared_scalar_tile) {
      rasterize_triangle(*tile.shared_scalar_baker, *tile.shared_scalar_tile, triangle, result);
    }
    rasterize_triangle(baker, tile, triangle, result);
  }
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Displacement Baker
 * \{ */

class MultiresDisplacementBaker : public MultiresBaker {
  const BakeSampledSurface &high_subdiv_ccg_;

 public:
  MultiresDisplacementBaker(const BakeSampledSurface &subdiv_ccg,
                            const ImBuf &ibuf,
                            ExtraBuffers &extra_buffers)
      : high_subdiv_ccg_(subdiv_ccg)
  {
    extra_buffers.displacement_buffer.reinitialize(IMB_get_pixel_count(&ibuf));
    extra_buffers.displacement_buffer.fill(0);
  }

  float3 bake_pixel(const RasterizeTriangle &triangle,
                    const float2 &bary_uv,
                    const float2 &grid_uv,
                    RasterizeResult &result) const override
  {
    const float3 bake_level_position = triangle.get_position(bary_uv);
    const float3 bake_level_normal = triangle.get_normal(bary_uv);
    const float3 high_level_position = sample_position_on_subdiv_ccg(
        high_subdiv_ccg_, triangle.grid_index, grid_uv);

    const float length = math::dot(bake_level_normal, (high_level_position - bake_level_position));

    result.height_min = math::min(result.height_min, length);
    result.height_max = math::max(result.height_max, length);

    return {length, length, length};
  }

  bool supports_quality_supersampling() const override
  {
    return true;
  }

  bool supports_quality_coverage() const override
  {
    return true;
  }

  void write_pixel(const RasterizeTile &tile,
                   const int2 &coord,
                   const float3 &value) const override
  {
    const ImBuf &ibuf = *tile.ibuf;

    const int64_t pixel = int64_t(ibuf.x) * coord.y + coord.x;
    tile.extra_buffers->displacement_buffer[pixel] = value.x;

    /* Fusion has already acquired exclusive float storage before workers start.
     * Defer shared ImBuf metadata updates to finish_images after the join. */
    if (tile.fusion_pixels) {
      float *rgba = tile.fusion_pixels + pixel * 4;
      rgba[0] = value.x;
      rgba[1] = value.y;
      rgba[2] = value.z;
      rgba[3] = 1.0f;
    }
    else {
      write_pixel_to_image_buffer(*tile.ibuf, coord, value);
    }
  }
};

class MultiresVectorDisplacementBaker : public MultiresBaker {
  const BakeSampledSurface &high_subdiv_ccg_;
  eBakeSpace space_;

 public:
  MultiresVectorDisplacementBaker(const BakeSampledSurface &subdiv_ccg, const eBakeSpace space)
      : high_subdiv_ccg_(subdiv_ccg), space_(space)
  {
  }

  /* MULTIRES_VECTOR_DISPLACEMENT_HQ_V2_CENTER_PRESERVE
   *
   * Keep supersampling near partial triangle coverage, but preserve the exact
   * center displacement for fully covered texels. */
  bool supports_quality_supersampling() const override
  {
    return true;
  }

  float3 bake_pixel(const RasterizeTriangle &triangle,
                    const float2 &bary_uv,
                    const float2 &grid_uv,
                    RasterizeResult & /*result*/) const override
  {
    const float3 bake_level_position = triangle.get_position(bary_uv);
    const float3 high_level_position = sample_position_on_subdiv_ccg(
        high_subdiv_ccg_, triangle.grid_index, grid_uv);
    const float3 displacement = high_level_position - bake_level_position;

    if (space_ != R_BAKE_SPACE_TANGENT) {
      return displacement;
    }

    const float3 tbn = get_to_tangent_matrix_vector_tbn(triangle, bary_uv) * displacement;
    return float3(tbn.x, tbn.z, tbn.y);
  }

  int quality_grid_side() const override
  {
    return sampled_surface_valid(high_subdiv_ccg_, R_BAKE_VECTOR_DISPLACEMENT) ?
               high_subdiv_ccg_.grid_size : 0;
  }
  float3 bake_quality_prepared_cell(const RasterizeTriangle &triangle,
                                    const float2 &bary_uv,
                                    const float2 &,
                                    const BakeGridCellFix16 &cell,
                                    RasterizeResult &) const override
  {
    const int64_t offset = int64_t(triangle.grid_index) * high_subdiv_ccg_.grid_area;
    const Span<float3> grid(high_subdiv_ccg_.positions.data() + offset,
                            high_subdiv_ccg_.grid_area);
    return cell.sample(grid) - triangle.get_position(bary_uv);
  }

  const void *quality_sample_key() const override { return &high_subdiv_ccg_; }
  bool quality_full_center_only() const override { return true; }
  float3 quality_finalize_center(const RasterizeTriangle &triangle,
                                 const float2 &bary, const float3 &value) const override
  {
    if (space_ != R_BAKE_SPACE_TANGENT) { return value; }
    const float3 tbn = get_to_tangent_matrix_vector_tbn(triangle, bary) * value;
    return float3(tbn.x, tbn.z, tbn.y);
  }

  float3 bake_quality_sample(const RasterizeTriangle &triangle,
                             const float2 &bary_uv,
                             const float2 &grid_uv,
                             RasterizeResult & /*result*/) const override
  {
    const float3 bake_level_position = triangle.get_position(bary_uv);
    const float3 high_level_position = sample_position_on_subdiv_ccg(
        high_subdiv_ccg_, triangle.grid_index, grid_uv);
    return high_level_position - bake_level_position;
  }

  float3 finalize_quality_samples_at_pixel(const RasterizeTriangle &triangle,
                                           const float2 &center_bary_uv,
                                           const float3 &sum,
                                           const int samples) const override
  {
    const int side = multires_bake_quality_sample_side();
    const int full_sample_count = side * side;

    float3 displacement;
    if (samples == full_sample_count && side > 1) {
      const float2 center_grid_uv = interp_barycentric_triangle(
          triangle.grid_uvs, center_bary_uv);
      const float3 bake_level_position = triangle.get_position(center_bary_uv);
      const float3 high_level_position = sample_position_on_subdiv_ccg(
          high_subdiv_ccg_, triangle.grid_index, center_grid_uv);
      displacement = high_level_position - bake_level_position;
    }
    else {
      displacement = sum / float(samples);
    }

    if (space_ != R_BAKE_SPACE_TANGENT) {
      return displacement;
    }

    const float3 tbn = get_to_tangent_matrix_vector_tbn(triangle, center_bary_uv) *
                       displacement;
    return float3(tbn.x, tbn.z, tbn.y);
  }

  void write_pixel(const RasterizeTile &tile,
                   const int2 &coord,
                   const float3 &value) const override
  {
    write_pixel_to_image_buffer(*tile.ibuf, coord, value);
  }
};

/** \} */

/* -------------------------------------------------------------------- */
/** \name Normal Maps Baker
 * \{ */

class MultiresNormalsBaker : public MultiresBaker {
  const BakeSampledSurface &subdiv_ccg_;

 public:
  explicit MultiresNormalsBaker(const BakeSampledSurface &subdiv_ccg) : subdiv_ccg_(subdiv_ccg) {}

  int quality_grid_side() const override
  {
    return sampled_surface_valid(subdiv_ccg_, R_BAKE_NORMALS) ? subdiv_ccg_.grid_size : 0;
  }
  float3 bake_quality_prepared_cell(const RasterizeTriangle &triangle,
                                    const float2 &,
                                    const float2 &,
                                    const BakeGridCellFix16 &cell,
                                    RasterizeResult &) const override
  {
    const int64_t offset = int64_t(triangle.grid_index) * subdiv_ccg_.grid_area;
    const Span<float3> grid(subdiv_ccg_.normals.data() + offset, subdiv_ccg_.grid_area);
    const float3 normal = cell.sample(grid);
    if (math::dot(normal, normal) > 1.0e-20f) {
      return math::normalize(normal);
    }
    return float3(0.0f, 0.0f, 1.0f);
  }

  const void *quality_normal_sample_key() const override { return &subdiv_ccg_; }

  /* Legacy 1x1 reference path. Keep it unchanged for diagnostics. */
  float3 bake_pixel(const RasterizeTriangle &triangle,
                    const float2 &bary_uv,
                    const float2 &grid_uv,
                    RasterizeResult & /*result*/) const override
  {
    const float3x3 to_tangent = get_to_tangent_matrix_tbn(triangle, bary_uv);
    const float3 normal = sample_normal_on_subdiv_ccg(
        subdiv_ccg_, triangle.grid_index, grid_uv);
    return math::normalize(to_tangent * normal) * 0.5f +
           float3(0.5f, 0.5f, 0.5f);
  }

  bool supports_quality_supersampling() const override
  {
    return true;
  }

  /* HQ path: accumulate all sub-pixel directions in object space. */
  float3 bake_quality_sample(const RasterizeTriangle &triangle,
                             const float2 & /*bary_uv*/,
                             const float2 &grid_uv,
                             RasterizeResult & /*result*/) const override
  {
    float3 normal = sample_normal_on_subdiv_ccg(
        subdiv_ccg_, triangle.grid_index, grid_uv);

    if (math::dot(normal, normal) > 1.0e-20f) {
      return math::normalize(normal);
    }

    return float3(0.0f, 0.0f, 1.0f);
  }

  /* Convert the averaged object-space direction once at the selected texel
   * reference. Cycles reconstructs with unnormalized interpolated N and T,
   * and B = sign * cross(N, T). Use that exact inverse rather than changing
   * the frame through orthonormalization. The sampling remains in object space. */
  float3 finalize_quality_samples_at_pixel(const RasterizeTriangle &triangle,
                                           const float2 &center_bary_uv,
                                           const float3 &sum,
                                           const int /*samples*/) const override
  {
    float3 object_normal = sum;

    if (math::dot(object_normal, object_normal) > 1.0e-20f) {
      object_normal = math::normalize(object_normal);
    }
    else {
      object_normal = triangle.get_normal(center_bary_uv);
    }

    const float3x3 to_tangent = multires_bake_normal_cycles_tbn_enabled() ?
                                  get_to_tangent_matrix_tbn(triangle, center_bary_uv) :
                                  get_to_tangent_matrix_tbn_hq(triangle, center_bary_uv);
    float3 tangent_normal = to_tangent * object_normal;

    if (math::dot(tangent_normal, tangent_normal) > 1.0e-20f) {
      tangent_normal = math::normalize(tangent_normal);
    }
    else {
      tangent_normal = float3(0.0f, 0.0f, 1.0f);
    }

    return tangent_normal * 0.5f + float3(0.5f, 0.5f, 0.5f);
  }

  void write_pixel(const RasterizeTile &tile,
                   const int2 &coord,
                   const float3 &value) const override
  {
    write_pixel_to_image_buffer(*tile.ibuf, coord, value);
  }
};

/** \} */

/* -------------------------------------------------------------------- */
/** \name Image initialization
 * \{ */

static void initialize_images(MultiresBakeRender &bake)
{
  bake.images.clear();

  for (Image *image : bake.ob_image) {
    if (image) {
      bake.images.add(image);
    }
  }
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Bake to base (non-subdivided) mesh
 * \{ */

static std::unique_ptr<MultiresBaker> create_baker(const MultiresBakeRender &bake,
                                                   const BakeSampledSurface &subdiv_ccg,
                                                   const ImBuf &ibuf,
                                                   ExtraBuffers &extra_buffers)
{
  fix03_geometry_hash("sample_positions", subdiv_ccg.positions);
  fix03_geometry_hash("sample_normals", subdiv_ccg.normals);
  switch (bake.type) {
    case R_BAKE_NORMALS:
      return std::make_unique<MultiresNormalsBaker>(subdiv_ccg);
    case R_BAKE_DISPLACEMENT:
      return std::make_unique<MultiresDisplacementBaker>(subdiv_ccg, ibuf, extra_buffers);
    case R_BAKE_VECTOR_DISPLACEMENT:
      return std::make_unique<MultiresVectorDisplacementBaker>(subdiv_ccg,
                                                               bake.displacement_space);
    case R_BAKE_AO:
      /* Not implemented, should not be used. */
      break;
  }
  BLI_assert_unreachable();
  return nullptr;
}

static void rasterize_base_face(const MultiresBaker &baker,
                                const RasterizeTile &tile,
                                const MeshArrays &mesh_arrays,
                                const Span<float4> uv_tangents,
                                const int face_index,
                                RasterizeResult &result)
{
  const IndexRange &face = mesh_arrays.faces[face_index];
  const Span<int> face_verts = mesh_arrays.corner_verts.slice(face);

  RasterizeQuad quad;

  /* - Grid coordinate (0, 0): face center.
   * - Grid axis U points from the face center to the middle of the edge connecting corner to
   *   next_corner.
   * - Grid axis V points from the face center to the middle of the edge connecting prev_corner to
   *   corner. */
  quad.grid_uvs[0] = float2(0.0f, 0.0f);
  quad.grid_uvs[1] = float2(1.0f, 0.0f);
  quad.grid_uvs[2] = float2(1.0f, 1.0f);
  quad.grid_uvs[3] = float2(0.0f, 1.0f);

  quad.tex_uvs[0] = face_center_tex_uv_calc(mesh_arrays, face_index) - tile.uv_offset;
  quad.positions[0] = bke::mesh::face_center_calc(mesh_arrays.vert_positions, face_verts);

  /* TODO(sergey): Support corner normals. */

  quad.is_flat = mesh_arrays.sharp_faces[face_index];
  if (quad.is_flat) {
    quad.normals[0] = mesh_arrays.face_normals[face_index];
  }
  else {
    quad.normals[0] = face_center_smooth_normal_calc(mesh_arrays, face_index);
  }

  quad.has_uv_tangents = !uv_tangents.is_empty();
  if (quad.has_uv_tangents) {
    quad.uv_tangents[0] = face_center_uv_tangent_calc(mesh_arrays, uv_tangents, face_index);
  }

  for (const int corner : face) {
    const int prev_corner = bke::mesh::face_corner_prev(face, corner);
    const int next_corner = bke::mesh::face_corner_next(face, corner);

    const float3 &position = mesh_arrays.vert_positions[mesh_arrays.corner_verts[corner]];
    const float3 &next_position =
        mesh_arrays.vert_positions[mesh_arrays.corner_verts[next_corner]];
    const float3 &prev_position =
        mesh_arrays.vert_positions[mesh_arrays.corner_verts[prev_corner]];

    quad.grid_index = corner;
    quad.raster_index = uint32_t(corner);

    quad.tex_uvs[1] = (mesh_arrays.uv_map[corner] + mesh_arrays.uv_map[next_corner]) * 0.5f -
                      tile.uv_offset;
    quad.tex_uvs[2] = mesh_arrays.uv_map[corner] - tile.uv_offset;
    quad.tex_uvs[3] = (mesh_arrays.uv_map[prev_corner] + mesh_arrays.uv_map[corner]) * 0.5f -
                      tile.uv_offset;

    quad.positions[1] = (position + next_position) * 0.5f;
    quad.positions[2] = position;
    quad.positions[3] = (prev_position + position) * 0.5f;

    if (quad.is_flat) {
      quad.normals[1] = quad.normals[0];
      quad.normals[2] = quad.normals[0];
      quad.normals[3] = quad.normals[0];
    }
    else {
      const float3 &normal = mesh_arrays.vert_normals[mesh_arrays.corner_verts[corner]];
      const float3 &next_normal = mesh_arrays.vert_normals[mesh_arrays.corner_verts[next_corner]];
      const float3 &prev_normal = mesh_arrays.vert_normals[mesh_arrays.corner_verts[prev_corner]];

      /* NOTE: No normalization here: do it after interpolation at the baking point.
       *
       * This preserves linearity of operation. If normalization is done here interpolation will go
       * wrong. */
      quad.normals[1] = (normal + next_normal) * 0.5f;
      quad.normals[2] = normal;
      quad.normals[3] = (prev_normal + normal) * 0.5f;
    }

    if (quad.has_uv_tangents) {
      const float4 &tangent = uv_tangents[corner];
      const float4 &next_tangent = uv_tangents[next_corner];
      const float4 &prev_tangent = uv_tangents[prev_corner];

      quad.uv_tangents[1] = (tangent + next_tangent) * 0.5f;
      quad.uv_tangents[2] = tangent;
      quad.uv_tangents[3] = (prev_tangent + tangent) * 0.5f;
    }

    rasterize_quad(baker, tile, quad, result);
  }
}

/* A single invocation owns the image partition. Original face indices and
 * ascending order are preserved, including multiple slots targeting one image.
 * The bounded candidate never duplicates the mesh or persists between jobs. */
using BakeImageFaces = Map<const Image *, Vector<int>>;

static const Image *bake_face_image(const MultiresBakeRender &bake,
                                   const MeshArrays &mesh_arrays,
                                   const int64_t face_index)
{
  const int mat_nr = mesh_arrays.material_indices[face_index];
  return mat_nr >= 0 && mat_nr < bake.ob_image.size() ? bake.ob_image[mat_nr] : nullptr;
}

static BakeImageFaces build_bake_image_faces(const MultiresBakeRender &bake,
                                             const MeshArrays &mesh_arrays)
{
  BakeImageFaces groups;
  for (const int face : mesh_arrays.faces.index_range()) {
    if (const Image *image = bake_face_image(bake, mesh_arrays, face)) {
      groups.lookup_or_add_default(image).append(face);
    }
  }
  return groups;
}

/* Per-face reference mode remains available. The optional batched route
 * aggregates extrema locally, never changes pixel locks or sample ownership,
 * and publishes completed work even when a cancellation interrupts a range. */
/* FIX02-B2: conservative face-to-row-band index. UV corner bounds also
 * contain the base-face center and edge midpoints. Preserve input order.
 * Nonfinite UVs are conservatively admitted to every band. */
static bool build_regional_face_index(
    const MeshArrays &mesh_arrays,
    const Vector<int> *face_indices,
    const float2 uv_offset,
    const int height,
    const int band_height,
    const int64_t max_entries,
    Vector<Vector<int>> &bands)
{
  if (height <= 0 || band_height <= 0 || max_entries <= 0) {
    return false;
  }
  const int band_count = 1 + (height - 1) / band_height;
  if (band_count > max_entries) {
    return false;
  }
  bands.clear();
  for (int b = 0; b < band_count; ++b) {
    bands.append(Vector<int>());
  }
  int64_t entries = 0;
  const int64_t count = face_indices ? face_indices->size() : mesh_arrays.faces.size();
  for (int64_t i = 0; i < count; ++i) {
    const int face_index = face_indices ? (*face_indices)[i] : int(i);
    double lo = double(height), hi = 0.0;
    bool finite = true;
    for (const int corner : mesh_arrays.faces[face_index]) {
      const double y = double(mesh_arrays.uv_map[corner].y - uv_offset.y) * height;
      if (!std::isfinite(y)) {
        finite = false;
        break;
      }
      lo = std::min(lo, y);
      hi = std::max(hi, y);
    }
    int first = 0, last = band_count - 1;
    if (finite) {
      if (hi < -2.0 || lo > double(height) + 2.0) {
        continue;
      }
      first = int(std::clamp(lo - 2.0, 0.0, double(height - 1))) / band_height;
      last = int(std::clamp(hi + 2.0, 0.0, double(height - 1))) / band_height;
    }
    if (int64_t(last - first + 1) > max_entries - entries) {
      bands.clear();
      return false;
    }
    for (int b = first; b <= last; ++b) {
      bands[b].append(face_index);
      ++entries;
    }
  }
  return true;
}

template<typename RasterizeFace>
static void rasterize_image_faces(MultiresBakeRender &bake,
                                  const MeshArrays &mesh_arrays,
                                  const Image &image,
                                  const Vector<int> *face_indices,
                                  MultiresBakeResult &result,
                                  const RasterizeFace &rasterize_face,
                                  const RasterizeTile *regional_tile = nullptr)
{
  const bool verify_batches = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_VERIFY_BATCH_FIX04", false);
  const bool batch = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_BATCH_REDUCE_V01", false);
  const int64_t face_count = face_indices ? face_indices->size() : mesh_arrays.faces.size();
  SpinLock spin_lock;
  BLI_spin_init(&spin_lock);
  int64_t num_baked_faces = 0;
  const auto publish = [&](const RasterizeResult &local, const int64_t count) {
    if (count == 0) {
      return;
    }
    BLI_spin_lock(&spin_lock);
    num_baked_faces += count;
    result.height_min = std::min(result.height_min, local.height_min);
    result.height_max = std::max(result.height_max, local.height_max);
    if (bake.do_update) {
      *bake.do_update = true;
    }
    if (bake.progress && bake.num_total_objects > 0 && !mesh_arrays.faces.is_empty()) {
      *bake.progress = (float(bake.num_baked_objects) +
                        float(num_baked_faces) / mesh_arrays.faces.size()) /
                       bake.num_total_objects;
    }
    BLI_spin_unlock(&spin_lock);
  };

  const bool stable_order = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_STABLE_ORDER_FIX05", true);
  if (regional_tile && (stable_order || bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_REGIONAL_FIX02", true)) &&
      !bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SERIAL_RASTER_FIX02", false))
  {
    constexpr int band_height = 32;
    Vector<Vector<int>> bands;
    if (build_regional_face_index(mesh_arrays, face_indices, regional_tile->uv_offset,
                                  regional_tile->ibuf->y, band_height, 4 * 1024 * 1024, bands))
    {
      if (stable_order) {
        for (Vector<int> &band : bands) {
          std::sort(band.begin(), band.end());
        }
      }
      const bool adaptive_bands = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_ADAPTIVE_BANDS_FIX16", false);
      const auto process_bands = [&](const IndexRange range) {
        RasterizeResult aggregate;
        for (const int64_t b : range) {
          RasterizeResult local;
          for (const int face : bands[b]) {
            if (multiresbake_test_break(bake)) {
              break;
            }
            if (!face_indices && bake_face_image(bake, mesh_arrays, face) != &image) {
              continue;
            }
            rasterize_face(face, local, int(b * band_height),
                           int(std::min<int64_t>((b + 1) * band_height, regional_tile->ibuf->y)));
          }
          if (adaptive_bands) {
            aggregate.height_min = std::min(aggregate.height_min, local.height_min);
            aggregate.height_max = std::max(aggregate.height_max, local.height_max);
          }
          else {
            BLI_spin_lock(&spin_lock);
            result.height_min = std::min(result.height_min, local.height_min);
            result.height_max = std::max(result.height_max, local.height_max);
            BLI_spin_unlock(&spin_lock);
          }
        }
        if (adaptive_bands) {
          BLI_spin_lock(&spin_lock);
          result.height_min = std::min(result.height_min, aggregate.height_min);
          result.height_max = std::max(result.height_max, aggregate.height_max);
          BLI_spin_unlock(&spin_lock);
        }
        if (verify_batches) {
          fusion_verify_worker_batch_fix04().flush();
        }
      };
      if (adaptive_bands && bands.size() <= 2) {
        process_bands(IndexRange(bands.size()));
      }
      else {
        threading::parallel_for(IndexRange(bands.size()), 1, process_bands);
      }
      if (bake.do_update) {
        *bake.do_update = true;
      }
      BLI_spin_end(&spin_lock);
      std::fprintf(stderr, "[FIX02_REGIONAL] bands=%lld\n", static_cast<long long>(bands.size()));
      return;
    }
  }

  const auto process_range = [&](const IndexRange range) {
    RasterizeResult range_result;
    int64_t range_count = 0;
    for (const int64_t i : range) {
      if (multiresbake_test_break(bake)) {
        break;
      }
      const int64_t face_index = face_indices ? (*face_indices)[i] : i;
      if (!face_indices && bake_face_image(bake, mesh_arrays, face_index) != &image) {
        continue;
      }
      RasterizeResult face_result;
      rasterize_face(face_index, face_result, 0, 2147483647);
      if (batch) {
        range_result.height_min = std::min(range_result.height_min, face_result.height_min);
        range_result.height_max = std::max(range_result.height_max, face_result.height_max);
        ++range_count;
      }
      else {
        publish(face_result, 1);
      }
    }
    if (batch) {
      publish(range_result, range_count);
    }
    if (verify_batches) {
      fusion_verify_worker_batch_fix04().flush();
    }
  };
  if (stable_order || bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SERIAL_RASTER_FIX02", false)) {
    if (stable_order && face_indices) {
      Vector<int> ordered = *face_indices;
      std::sort(ordered.begin(), ordered.end());
      for (const int face : ordered) {
        if (multiresbake_test_break(bake)) { break; }
        RasterizeResult local;
        rasterize_face(face, local, 0, 2147483647);
        publish(local, 1);
      }
      if (verify_batches) {
        fusion_verify_worker_batch_fix04().flush();
      }
    }
    else {
      process_range(IndexRange(face_count));
    }
  }
  else {
    threading::parallel_for(IndexRange(face_count), batch ? 32 : 1, process_range);
  }
  BLI_spin_end(&spin_lock);
}

static void bake_single_image_to_base_mesh(MultiresBakeRender &bake,
                                           const MeshArrays &mesh_arrays,
                                           const BakeSampledSurface &subdiv_ccg,
                                           Span<float4> uv_tangents,
                                           const Vector<int> *face_indices,
                                           Image &image,
                                           ImageTile &image_tile,
                                           ImBuf &ibuf,
                                           ExtraBuffers &extra_buffers,
                                           MultiresBakeResult &result)
{
  std::unique_ptr<MultiresBaker> baker = create_baker(bake, subdiv_ccg, ibuf, extra_buffers);
  if (!baker) {
    return;
  }

  Array<float4> local_tangents;
  if (need_tangent(bake) && uv_tangents.is_empty()) {
    local_tangents = calc_uv_tangents(mesh_arrays);
    uv_tangents = local_tangents.as_span();
  }

  RasterizeTile tile;
  tile.ibuf = &ibuf;
  tile.extra_buffers = &extra_buffers;
  tile.uv_offset = get_tile_uv(image, image_tile);
  /* Only the HQ normal/vector ownership route is qualified for this candidate.
   * Keep the legacy and scalar scanline paths untouched. */
  tile.cull_disjoint_uv = !extra_buffers.quality_pixel_owner.is_empty() &&
                         bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UV_CULL_V01", false);

  CoverageLockPool coverage_locks;
  tile.coverage_locks = &coverage_locks;

  rasterize_image_faces(
      bake, mesh_arrays, image, face_indices, result,
      [&](const int64_t face_index, RasterizeResult &face_result, const int y0, const int y1) {
        RasterizeTile clipped = tile;
        clipped.region_y_begin = y0;
        clipped.region_y_end = y1;
        rasterize_base_face(*baker, clipped, mesh_arrays, uv_tangents, face_index, face_result);
      }, &tile);
  finalize_displacement_coverage(*baker, tile);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Bake to subdivided mesh (base mesh with some subdivision levels)
 * \{ */

struct GridCoord {
  int grid_index;
  float2 uv;
};

/* FIX16-B2-A1: Owned compact representation for quad-only grid coordinates.
 * This is a preparatory, inactive storage contract. Production callers still
 * consume Span<GridCoord> until all raster paths have a compact reader.
 * A failed conversion retains the complete legacy payload without loss. */
struct CompactGridCoords {
  Array<float2> corner_uvs;
  Array<int> face_grid_indices;
  Array<GridCoord> legacy_coords;
  bool compact = false;

  /* Direct producer entry point: caller owns one grid index per quad and
   * one UV per corner. No expanded GridCoord array is needed on this route.
   * Invalid input is rejected without publishing a partially compact view. */
  bool initialize_direct(Array<float2> &&uvs,
                         Array<int> &&indices,
                         const OffsetIndices<int> faces)
  {
    if (uvs.size() != faces.total_size() || indices.size() != faces.size()) {
      return false;
    }
    for (const int face_index : faces.index_range()) {
      if (faces[face_index].size() != 4 || indices[face_index] < 0) {
        return false;
      }
    }
    for (const float2 uv : uvs) {
      if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) {
        return false;
      }
    }

    /* Commit only after validating all input, including empty meshes. */
    corner_uvs = std::move(uvs);
    face_grid_indices = std::move(indices);
    legacy_coords = {};
    compact = true;
    return true;
  }

  bool initialize(Array<GridCoord> &&source, const OffsetIndices<int> faces)
  {
    compact = false;
    corner_uvs = {};
    face_grid_indices = {};
    legacy_coords = std::move(source);

    if (legacy_coords.size() != faces.total_size()) {
      return false;
    }
    for (const int face_index : faces.index_range()) {
      const IndexRange face = faces[face_index];
      if (face.size() != 4) {
        return false;
      }
      const int grid_index = legacy_coords[face.start()].grid_index;
      if (grid_index < 0) {
        return false;
      }
      for (const int corner : face) {
        const GridCoord &coord = legacy_coords[corner];
        if (coord.grid_index != grid_index || !std::isfinite(coord.uv.x) ||
            !std::isfinite(coord.uv.y))
        {
          return false;
        }
      }
    }

    /* All validation is complete before publishing the compact layout. */
    corner_uvs.reinitialize(legacy_coords.size());
    face_grid_indices.reinitialize(faces.size());
    for (const int face_index : faces.index_range()) {
      const IndexRange face = faces[face_index];
      face_grid_indices[face_index] = legacy_coords[face.start()].grid_index;
      for (const int corner : face) {
        corner_uvs[corner] = legacy_coords[corner].uv;
      }
    }
    legacy_coords = {};
    compact = true;
    return true;
  }

  GridCoord read(const int face_index, const int corner_index) const
  {
    if (compact) {
      return {face_grid_indices[face_index], corner_uvs[corner_index]};
    }
    return legacy_coords[corner_index];
  }
};

/* FIX16-B2-B3: Borrowed, allocation-free raster view. The owning cache must
 * outlive every raster worker; no expanded coordinate array is produced.
 * Exactly one backing representation is selected by the caller. */
struct GridCoordRasterView {
  Span<GridCoord> legacy;
  const CompactGridCoords *compact = nullptr;

  explicit GridCoordRasterView(const Span<GridCoord> coords) : legacy(coords) {}
  explicit GridCoordRasterView(const CompactGridCoords &coords) : compact(&coords) {}

  GridCoord read(const int face, const int corner) const
  {
    return compact ? compact->read(face, corner) : legacy[corner];
  }
};

static Array<GridCoord> get_subdivided_corner_grid_coords(subdiv::Subdiv &subdiv,
                                                          const Mesh &coarse_mesh,
                                                          const int level)
{
  struct SubdividedCornerGridCoordData {
    OffsetIndices<int> coarse_faces;
    Array<GridCoord> corner_grid_coords;
  };

  subdiv::ToMeshSettings mesh_settings;
  mesh_settings.resolution = (1 << level) + 1;

  SubdividedCornerGridCoordData data;
  data.coarse_faces = coarse_mesh.faces();

  subdiv::ForeachContext foreach_context;
  foreach_context.user_data = &data;

  foreach_context.topology_info = [](const subdiv::ForeachContext *context,
                                     const int /*num_vertices*/,
                                     const int /*num_edges*/,
                                     const int num_corners,
                                     const int /*num_faces*/,
                                     const Span<int> /*subdiv_face_offset*/) -> bool {
    SubdividedCornerGridCoordData *data = static_cast<SubdividedCornerGridCoordData *>(
        context->user_data);
    data->corner_grid_coords.reinitialize(num_corners);
    return true;
  };

  foreach_context.loop = [](const subdiv::ForeachContext *context,
                            void * /*tls*/,
                            const int /*ptex_face_index*/,
                            const float u,
                            const float v,
                            const int /*coarse_corner_index*/,
                            const int coarse_face_index,
                            const int coarse_corner,
                            const int subdiv_corner_index,
                            const int /*subdiv_vert_index*/,
                            const int /*subdiv_edge_index*/) {
    SubdividedCornerGridCoordData *data = static_cast<SubdividedCornerGridCoordData *>(
        context->user_data);

    const float2 ptex_uv(u, v);
    const IndexRange coarse_face = data->coarse_faces[coarse_face_index];

    GridCoord &corner_grid_coord = data->corner_grid_coords[subdiv_corner_index];
    corner_grid_coord.grid_index = coarse_face.start() + coarse_corner;

    if (coarse_face.size() == 4) {
      corner_grid_coord.uv = subdiv::ptex_face_uv_to_grid_uv(
          subdiv::rotate_quad_to_corner(coarse_corner, ptex_uv));
    }
    else {
      corner_grid_coord.uv = subdiv::ptex_face_uv_to_grid_uv(ptex_uv);
    }
  };

  if (!foreach_subdiv_geometry(&subdiv, &foreach_context, &mesh_settings, &coarse_mesh)) {
    return {};
  }

  return std::move(data.corner_grid_coords);
}

/* Subdivided faces have four direct, tile-local UVs (no face-center
 * averaging). A strict separating axis with a generous guard band proves
 * that neither triangle can cover any sample in this tile. Invalid or
 * extreme inputs stay on the original raster route. */
static bool bake_quad_outside_tile(const float2 uv[4])
{
  float min_x = uv[0].x, max_x = uv[0].x;
  float min_y = uv[0].y, max_y = uv[0].y;
  for (int i = 0; i < 4; ++i) {
    if (!std::isfinite(uv[i].x) || !std::isfinite(uv[i].y) ||
        std::abs(uv[i].x) > 4096.0f || std::abs(uv[i].y) > 4096.0f)
    {
      return false;
    }
    min_x = std::min(min_x, uv[i].x);
    max_x = std::max(max_x, uv[i].x);
    min_y = std::min(min_y, uv[i].y);
    max_y = std::max(max_y, uv[i].y);
  }
  constexpr float guard = 1.0f / 1024.0f;
  return max_x < -guard || min_x > 1.0f + guard ||
         max_y < -guard || min_y > 1.0f + guard;
}

template<typename ReadGridCoord>
static void rasterize_subdivided_face_with_reader(const MultiresBaker &baker,
                                      const RasterizeTile &tile,
                                      const MeshArrays &mesh_arrays,
                                      const ReadGridCoord &read_coord,
                                      const Span<float4> uv_tangents,
                                      const int face_index,
                                      RasterizeResult &result)
{
  const IndexRange &face = mesh_arrays.faces[face_index];

  /* This code operates with mesh with at least one subdivision level applied. Such mesh only has
   * quad faces as per how subdivision works. */
  BLI_assert(face.size() == 4);

  RasterizeQuad quad;
  if (tile.cull_disjoint_uv) {
    for (int i = 0; i < 4; ++i) {
      quad.tex_uvs[i] = mesh_arrays.uv_map[face[i]] - tile.uv_offset;
    }
    if (bake_quad_outside_tile(quad.tex_uvs)) {
      return;
    }
  }

  /* TODO(sergey): Support corner normals. */

  quad.raster_index = uint32_t(face_index);
  quad.is_flat = mesh_arrays.sharp_faces[face_index];
  quad.has_uv_tangents = !uv_tangents.is_empty();
  /* FIX17-C01: the compact and legacy views both return immutable values.
   * Reuse the first corner and each decoded coordinate without changing UVs. */
  const bool reuse_coords = titan_cached_grid_coord_reuse_fix17();
  const GridCoord first_coord = read_coord(face_index, face.start());
  quad.grid_index = first_coord.grid_index;

  for (int i = 0; i < 4; ++i) {
    const int corner = face[i];
    const int vert = mesh_arrays.corner_verts[corner];

    if (reuse_coords) {
      const GridCoord coord = i == 0 ? first_coord : read_coord(face_index, corner);
      BLI_assert(coord.grid_index == quad.grid_index);
      quad.grid_uvs[i] = coord.uv;
    }
    else {
      BLI_assert(read_coord(face_index, corner).grid_index == quad.grid_index);
      quad.grid_uvs[i] = read_coord(face_index, corner).uv;
    }

    if (!tile.cull_disjoint_uv) {
      quad.tex_uvs[i] = mesh_arrays.uv_map[corner] - tile.uv_offset;
    }
    quad.positions[i] = mesh_arrays.vert_positions[vert];
    if (!quad.is_flat) {
      quad.normals[i] = mesh_arrays.vert_normals[vert];
    }

    if (quad.has_uv_tangents) {
      quad.uv_tangents[i] = uv_tangents[corner];
    }
  }

  if (quad.is_flat) {
    quad.normals[0] = mesh_arrays.face_normals[face_index];
    quad.normals[1] = quad.normals[0];
    quad.normals[2] = quad.normals[0];
    quad.normals[3] = quad.normals[0];
  }

  rasterize_quad(baker, tile, quad, result);
}

/* FIX16-B2-B1: Both representations share the same quad raster math.
 * The compact reader is deliberately not wired into the production bake yet. */
static void rasterize_subdivided_face(const MultiresBaker &baker,
                                      const RasterizeTile &tile,
                                      const MeshArrays &mesh_arrays,
                                      const Span<GridCoord> &corner_grid_coords,
                                      const Span<float4> uv_tangents,
                                      const int face_index,
                                      RasterizeResult &result)
{
  const GridCoordRasterView view(corner_grid_coords);
  const auto read_coord = [&](const int face, const int corner) -> GridCoord {
    return view.read(face, corner);
  };
  rasterize_subdivided_face_with_reader(
      baker, tile, mesh_arrays, read_coord, uv_tangents, face_index, result);
}

[[maybe_unused]] static void rasterize_subdivided_face(const MultiresBaker &baker,
                                      const RasterizeTile &tile,
                                      const MeshArrays &mesh_arrays,
                                      const CompactGridCoords &corner_grid_coords,
                                      const Span<float4> uv_tangents,
                                      const int face_index,
                                      RasterizeResult &result)
{
  const GridCoordRasterView view(corner_grid_coords);
  const auto read_coord = [&](const int face, const int corner) -> GridCoord {
    return view.read(face, corner);
  };
  rasterize_subdivided_face_with_reader(
      baker, tile, mesh_arrays, read_coord, uv_tangents, face_index, result);
}

static void bake_single_image_to_subdivided_mesh(MultiresBakeRender &bake,
                                                 const MeshArrays &mesh_arrays,
                                                 const BakeSampledSurface &subdiv_ccg,
                                                 const GridCoordRasterView &corner_grid_coords,
                                                 Span<float4> uv_tangents,
                                                 const Vector<int> *face_indices,
                                                 Image &image,
                                                 ImageTile &image_tile,
                                                 ImBuf &ibuf,
                                                 ExtraBuffers &extra_buffers,
                                                 MultiresBakeResult &result)
{
  std::unique_ptr<MultiresBaker> baker = create_baker(bake, subdiv_ccg, ibuf, extra_buffers);
  if (!baker) {
    return;
  }

  Array<float4> local_tangents;
  if (need_tangent(bake) && uv_tangents.is_empty()) {
    local_tangents = calc_uv_tangents(mesh_arrays);
    uv_tangents = local_tangents.as_span();
  }

  RasterizeTile tile;
  tile.ibuf = &ibuf;
  tile.extra_buffers = &extra_buffers;
  tile.uv_offset = get_tile_uv(image, image_tile);
  /* Only the HQ normal/vector ownership route is qualified for this candidate.
   * Keep the legacy and scalar scanline paths untouched. */
  tile.cull_disjoint_uv = !extra_buffers.quality_pixel_owner.is_empty() &&
                         bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UV_CULL_V01", false);

  CoverageLockPool coverage_locks;
  tile.coverage_locks = &coverage_locks;

  rasterize_image_faces(
      bake, mesh_arrays, image, face_indices, result,
      [&](const int64_t face_index, RasterizeResult &face_result, const int y0, const int y1) {
        RasterizeTile clipped = tile;
        clipped.region_y_begin = y0;
        clipped.region_y_end = y1;
        const auto read_coord = [&](const int face, const int corner) -> GridCoord {
          return corner_grid_coords.read(face, corner);
        };
        rasterize_subdivided_face_with_reader(*baker, clipped, mesh_arrays, read_coord,
                                             uv_tangents, face_index, face_result);
      }, &tile);
  finalize_displacement_coverage(*baker, tile);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name High resolution displacement baking
 * Used in cases of displacement baking with Low Resolution Mesh equals False.
 * \{ */

/* Subdivide bake_level_mesh to the level of `total level - viewport level`.
 * Essentially bring the bake_level_mesh to the same resolution level as the top multi-resolution
 * level. */
using ScopedBakeSubdiv = std::unique_ptr<subdiv::Subdiv, decltype(&subdiv::free)>;

/* Immutable value-only settings required after the high/low surfaces have
 * been sampled. No layer descriptors, ID pointers or evaluator ownership. */
struct BakeGeometrySettings {
  int level;
  int top_level;
  subdiv::Settings subdivision;
};

static const Mesh *create_highres_mesh(const Mesh &bake_level_mesh,
                                       const BakeGeometrySettings &geometry,
                                       ScopedBakeSubdiv &reference_subdiv)
{
  const int top_level = geometry.top_level;
  const int bake_level = geometry.level;
  const int subdivide_level = top_level - bake_level;
  if (subdivide_level == 0) {
    return &bake_level_mesh;
  }

  reference_subdiv.reset(
      subdiv::update_from_mesh(nullptr, &geometry.subdivision, &bake_level_mesh));
  if (!reference_subdiv) {
    return nullptr;
  }

  subdiv::ToMeshSettings mesh_settings;
  mesh_settings.resolution = (1 << subdivide_level) + 1;

#ifdef WITH_TBB
  if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SERIAL_GEOMETRY_FIX10", false)) {
    tbb::task_arena arena(1);
    return arena.execute([&]() {
      return subdiv::subdiv_to_mesh(reference_subdiv.get(), &mesh_settings, &bake_level_mesh);
    });
  }
#endif
  return subdiv::subdiv_to_mesh(reference_subdiv.get(), &mesh_settings, &bake_level_mesh);
}

/* Get grid coordinates for every corner of the highres_bake_mesh. */
static Array<GridCoord> get_highres_mesh_loop_grid_coords(
    subdiv::Subdiv &base_subdiv,
    subdiv::Subdiv &reference_subdiv,
    const BakeGeometrySettings &geometry,
    const Mesh &base_mesh,
    const Mesh &bake_level_mesh,
    const Mesh &highres_bake_mesh)
{
  if (geometry.level == 0) {
    /* Simple case: baking from subdivided mesh highres_bake_mesh to the base mesh. */
    return get_subdivided_corner_grid_coords(
        reference_subdiv, bake_level_mesh, geometry.top_level - geometry.level);
  }

  /* More tricky case:
   * - The base_mesh is first subdivided to the viewport level (bake_level_mesh)
   * - The bake_level_mesh is then further subdivided (highres_bake_mesh).
   *
   * This case needs an extra level of indirection: map loops from the highres_bake_mesh to the
   * faces of the bake_level_mesh, and then interpolate the grid coordinates calculated for the
   * bake_level_mesh to get grid coordinates.
   *
   * The coarse mesh here is the same as bake_level_mesh, and the subdiv mesh is the same as
   * highres_bake_mesh.
   *
   * It is possible to optimize the memory usage here by utilizing an implicit knowledge about
   * how faces in the high-res mesh are created from the bake level mesh: Since the bake level
   * mesh has some amount of subdivisions in this branch all its faces are quads. So all the
   * faces in the high-res mesh are also quads, created in the grid pattern from the bake level
   * faces. */

  struct HighresCornerGridCoordData {
    OffsetIndices<int> bake_level_faces;
    Array<GridCoord> bake_level_corner_grid_coords;

    Array<GridCoord> corner_grid_coords;
  };

  const int top_level = geometry.top_level;
  const int bake_level = geometry.level;
  const int subdivide_level = top_level - bake_level;

  subdiv::ToMeshSettings mesh_settings;
  mesh_settings.resolution = (1 << subdivide_level) + 1;

  HighresCornerGridCoordData data;
  data.bake_level_faces = bake_level_mesh.faces();
  data.bake_level_corner_grid_coords = get_subdivided_corner_grid_coords(
      base_subdiv, base_mesh, geometry.level);
  if (data.bake_level_corner_grid_coords.size() != bake_level_mesh.corners_num) {
    return {};
  }
  /* The second traversal is over the already subdivided mesh. Validate the
   * four-corner grid association before the parallel interpolation. */
  for (const int face_index : data.bake_level_faces.index_range()) {
    const IndexRange face = data.bake_level_faces[face_index];
    if (face.size() != 4) {
      return {};
    }
    const int grid = data.bake_level_corner_grid_coords[face.start()].grid_index;
    for (const int corner : face) {
      if (data.bake_level_corner_grid_coords[corner].grid_index != grid) {
        return {};
      }
    }
  }

  subdiv::ForeachContext foreach_context;
  foreach_context.user_data = &data;

  foreach_context.topology_info = [](const subdiv::ForeachContext *context,
                                     const int /*num_vertices*/,
                                     const int /*num_edges*/,
                                     const int num_corners,
                                     const int /*num_faces*/,
                                     const Span<int> /*subdiv_face_offset*/) -> bool {
    HighresCornerGridCoordData *data = static_cast<HighresCornerGridCoordData *>(
        context->user_data);
    data->corner_grid_coords.reinitialize(num_corners);
    return true;
  };

  foreach_context.loop = [](const subdiv::ForeachContext *context,
                            void * /*tls*/,
                            const int /*ptex_face_index*/,
                            const float u,
                            const float v,
                            const int /*bake_level_corner_index*/,
                            const int bake_level_face_index,
                            const int /*bake_level_corner*/,
                            const int highres_corner_index,
                            const int /*highres_vert_index*/,
                            const int /*highres_edge_index*/) {
    HighresCornerGridCoordData *data = static_cast<HighresCornerGridCoordData *>(
        context->user_data);

    const Span<GridCoord> bake_level_corner_grid_coords = data->bake_level_corner_grid_coords;

    const IndexRange bake_level_face = data->bake_level_faces[bake_level_face_index];
    BLI_assert(bake_level_face.size() == 4);

    const int bake_level_face_start = bake_level_face.start();

    GridCoord &corner_grid_coord = data->corner_grid_coords[highres_corner_index];
    corner_grid_coord.grid_index = bake_level_corner_grid_coords[bake_level_face_start].grid_index;
    corner_grid_coord.uv = interp_bilinear_quad(
        u,
        v,
        bake_level_corner_grid_coords[bake_level_face_start + 0].uv,
        bake_level_corner_grid_coords[bake_level_face_start + 1].uv,
        bake_level_corner_grid_coords[bake_level_face_start + 2].uv,
        bake_level_corner_grid_coords[bake_level_face_start + 3].uv);

    /* Loops of the bake level mesh are supposed to be in the same grid. */
    BLI_assert(corner_grid_coord.grid_index ==
               bake_level_corner_grid_coords[bake_level_face_start + 1].grid_index);
    BLI_assert(corner_grid_coord.grid_index ==
               bake_level_corner_grid_coords[bake_level_face_start + 2].grid_index);
    BLI_assert(corner_grid_coord.grid_index ==
               bake_level_corner_grid_coords[bake_level_face_start + 3].grid_index);
  };

  /* Use the actual reference mesh's refiner, not the base CCG refiner.
   * foreach_subdiv_geometry uses its PTex offsets for each coarse face. */
  if (!foreach_subdiv_geometry(
          &reference_subdiv, &foreach_context, &mesh_settings, &bake_level_mesh) ||
      data.corner_grid_coords.size() != highres_bake_mesh.corners_num)
  {
    return {};
  }
  return std::move(data.corner_grid_coords);
}

/* FIX16-B2-A2: Direct compact high-reference producer (opt-in wiring pending).
 * Every output face is a quad, so its first corner owns the face grid index.
 * Only that callback writes the index, avoiding concurrent writes to the
 * same location; all four callbacks own disjoint UV slots. */
[[maybe_unused]] static bool get_highres_compact_grid_coords(
    subdiv::Subdiv &base_subdiv,
    subdiv::Subdiv &reference_subdiv,
    const BakeGeometrySettings &geometry,
    const Mesh &base_mesh,
    const Mesh &bake_level_mesh,
    const Mesh &highres_bake_mesh,
    CompactGridCoords &output)
{
  if (geometry.level == 0 || geometry.top_level <= geometry.level) {
    return false;
  }
  const OffsetIndices<int> high_faces = highres_bake_mesh.faces();
  for (const int face_index : high_faces.index_range()) {
    if (high_faces[face_index].size() != 4 ||
        high_faces[face_index].start() != int64_t(face_index) * 4)
    {
      return false;
    }
  }

  struct DirectData {
    OffsetIndices<int> bake_faces;
    Array<GridCoord> bake_coords;
    Array<float2> uvs;
    Array<int> indices;
  };
  DirectData data;
  data.bake_faces = bake_level_mesh.faces();
  data.bake_coords = get_subdivided_corner_grid_coords(
      base_subdiv, base_mesh, geometry.level);
  if (data.bake_coords.size() != bake_level_mesh.corners_num) {
    return false;
  }
  for (const int face_index : data.bake_faces.index_range()) {
    const IndexRange face = data.bake_faces[face_index];
    if (face.size() != 4) {
      return false;
    }
    const int grid = data.bake_coords[face.start()].grid_index;
    if (grid < 0) {
      return false;
    }
    for (const int corner : face) {
      if (data.bake_coords[corner].grid_index != grid) {
        return false;
      }
    }
  }

  subdiv::ToMeshSettings settings;
  settings.resolution = (1 << (geometry.top_level - geometry.level)) + 1;
  subdiv::ForeachContext context;
  context.user_data = &data;
  context.topology_info = [](const subdiv::ForeachContext *context,
                             const int /*verts*/, const int /*edges*/,
                             const int corners, const int faces,
                             const Span<int> /*offsets*/) -> bool {
    DirectData &data = *static_cast<DirectData *>(context->user_data);
    data.uvs.reinitialize(corners);
    data.indices.reinitialize(faces);
    /* Detect missing first-corner callbacks instead of reading uninitialized
     * grid indices when the traversal topology differs from the mesh. */
    data.indices.fill(-1);
    return true;
  };
  context.loop = [](const subdiv::ForeachContext *context,
                    void * /*tls*/, const int /*ptex*/, const float u, const float v,
                    const int /*coarse_corner*/, const int coarse_face,
                    const int /*corner_in_face*/, const int output_corner,
                    const int /*vert*/, const int /*edge*/) {
    DirectData &data = *static_cast<DirectData *>(context->user_data);
    const IndexRange face = data.bake_faces[coarse_face];
    const int start = face.start();
    if (output_corner % 4 == 0) {
      data.indices[output_corner / 4] = data.bake_coords[start].grid_index;
    }
    data.uvs[output_corner] = interp_bilinear_quad(
        u, v, data.bake_coords[start].uv, data.bake_coords[start + 1].uv,
        data.bake_coords[start + 2].uv, data.bake_coords[start + 3].uv);
  };
  if (!foreach_subdiv_geometry(
          &reference_subdiv, &context, &settings, &bake_level_mesh) ||
      data.uvs.size() != highres_bake_mesh.corners_num ||
      data.indices.size() != highres_bake_mesh.faces_num)
  {
    return false;
  }
  return output.initialize_direct(
      std::move(data.uvs), std::move(data.indices), high_faces);
}

/* FIX16-B2-B3: Single reader entry point for both raster storage formats. */
static void rasterize_subdivided_face(const MultiresBaker &baker,
                                      const RasterizeTile &tile,
                                      const MeshArrays &mesh_arrays,
                                      const GridCoordRasterView &coords,
                                      const Span<float4> uv_tangents,
                                      const int face_index,
                                      RasterizeResult &result)
{
  const auto read_coord = [&](const int face, const int corner) -> GridCoord {
    return coords.read(face, corner);
  };
  rasterize_subdivided_face_with_reader(
      baker, tile, mesh_arrays, read_coord, uv_tangents, face_index, result);
}

static void bake_single_image_displacement(MultiresBakeRender &bake,
                                           const MeshArrays &mesh_arrays,
                                           const BakeSampledSurface &subdiv_ccg,
                                           const GridCoordRasterView &corner_grid_coords,
                                           Span<float4> uv_tangents,
                                           const Vector<int> *face_indices,
                                           Image &image,
                                           ImageTile &image_tile,
                                           ImBuf &ibuf,
                                           ExtraBuffers &extra_buffers,
                                           MultiresBakeResult &result)
{
  std::unique_ptr<MultiresBaker> baker = create_baker(bake, subdiv_ccg, ibuf, extra_buffers);
  if (!baker) {
    return;
  }

  Array<float4> local_tangents;
  if (need_tangent(bake) && uv_tangents.is_empty()) {
    local_tangents = calc_uv_tangents(mesh_arrays);
    uv_tangents = local_tangents.as_span();
  }

  RasterizeTile tile;
  tile.ibuf = &ibuf;
  tile.extra_buffers = &extra_buffers;
  tile.uv_offset = get_tile_uv(image, image_tile);
  /* Only the HQ normal/vector ownership route is qualified for this candidate.
   * Keep the legacy and scalar scanline paths untouched. */
  tile.cull_disjoint_uv = !extra_buffers.quality_pixel_owner.is_empty() &&
                         bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UV_CULL_V01", false);

  CoverageLockPool coverage_locks;
  tile.coverage_locks = &coverage_locks;

  rasterize_image_faces(
      bake, mesh_arrays, image, face_indices, result,
      [&](const int64_t face_index, RasterizeResult &face_result, const int y0, const int y1) {
        RasterizeTile clipped = tile;
        clipped.region_y_begin = y0;
        clipped.region_y_end = y1;
        const auto read_coord = [&](const int face, const int corner) -> GridCoord {
          return corner_grid_coords.read(face, corner);
        };
        rasterize_subdivided_face_with_reader(*baker, clipped, mesh_arrays, read_coord,
                                             uv_tangents, face_index, face_result);
      }, &tile);
  finalize_displacement_coverage(*baker, tile);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Image baking entry point
 * \{ */

static bool bake_uses_highres_reference(const MultiresBakeRender &bake,
                                        const BakeGeometrySettings &geometry)
{
  return ELEM(bake.type, R_BAKE_DISPLACEMENT, R_BAKE_VECTOR_DISPLACEMENT) &&
         !bake.use_low_resolution_mesh &&
         geometry.level != geometry.top_level;
}

static void bake_single_image(MultiresBakeRender &bake,
                              const BakeGeometrySettings &geometry,
                              const MeshArrays &mesh_arrays,
                              const BakeSampledSurface &subdiv_ccg,
                              const GridCoordRasterView &corner_grid_coords,
                              Span<float4> uv_tangents,
                              const Vector<int> *face_indices,
                              Image &image,
                              ImageTile &image_tile,
                              ImBuf &ibuf,
                              ExtraBuffers &extra_buffers,
                              MultiresBakeResult &result)
{
  if (bake_uses_highres_reference(bake, geometry))
  {
    bake_single_image_displacement(
        bake, mesh_arrays, subdiv_ccg, corner_grid_coords, uv_tangents,
        face_indices, image, image_tile, ibuf, extra_buffers, result);
    return;
  }

  if (geometry.level == 0) {
    bake_single_image_to_base_mesh(
        bake, mesh_arrays, subdiv_ccg, uv_tangents, face_indices,
        image, image_tile, ibuf, extra_buffers, result);
    return;
  }

  bake_single_image_to_subdivided_mesh(
      bake, mesh_arrays, subdiv_ccg, corner_grid_coords, uv_tangents,
      face_indices, image, image_tile, ibuf, extra_buffers, result);
}

/* EB01: coarse opt-in timings, outside all per-sample loops. The existing
 * VSE03 memory controls and the bake-quality routes remain independent. */
class BakeStageTimer {
  using Clock = std::chrono::steady_clock;
  const char *stage_;
  bool enabled_;
  Clock::time_point start_;

 public:
  explicit BakeStageTimer(const char *stage)
      : stage_(stage),
        enabled_(bake_vse_flag_literal("BLENDER_EXTENDED_BAKE_PROFILE", false)),
        start_(enabled_ ? Clock::now() : Clock::time_point{})
  {
  }

  ~BakeStageTimer()
  {
    if (enabled_) {
      const double ms = std::chrono::duration<double, std::milli>(Clock::now() - start_).count();
      std::fprintf(stderr, "[EB01] stage=%s ms=%.3f\n", stage_, ms);
    }
  }
};

/* Clear only the tile that is about to be rasterized, after geometry and
 * tile scratch are ready. Keep historical neutral values and alpha behavior. */
static void clear_bake_tile(ImBuf &ibuf, const eBakeType type)
{
  float color[4] = {0.0f, 0.0f, 0.0f, ibuf.can_contain_alpha() ? 0.0f : 1.0f};
  if (type == R_BAKE_NORMALS) {
    color[0] = color[1] = 0.5f;
    color[2] = 1.0f;
  }
  else if (type == R_BAKE_DISPLACEMENT) {
    color[0] = color[1] = color[2] = 0.5f;
  }
  IMB_rectfill(&ibuf, color);
}

static void bake_ibuf_filter(ImBuf &ibuf,
                             MutableSpan<char> mask,
                             const Mesh &bake_level_mesh,
                             int margin,
                             eBakeMarginType margin_type,
                             float2 uv_offset);

/* Preserve the duplicate's metadata and color-space descriptors, but do
 * not read/copy the old pixels if the admitted tile will be fully cleared. */
static bool allocate_cleared_stage(ImBuf &stage, const ImBuf &source)
{
  if (source.byte_data()) {
    if (!IMB_alloc_byte_pixels(&stage, false)) {
      return false;
    }
    stage.byte_buffer.colorspace = source.byte_buffer.colorspace;
  }
  if (source.float_data()) {
    if (!IMB_alloc_float_pixels(&stage, source.channels, false)) {
      return false;
    }
    stage.float_buffer.colorspace = source.float_buffer.colorspace;
  }
  return true;
}

static bool bake_images(MultiresBakeRender &bake,
                        const BakeGeometrySettings &geometry,
                        const Mesh &bake_level_mesh,
                        const MeshArrays &mesh_arrays,
                        const BakeSampledSurface &subdiv_ccg,
                        const GridCoordRasterView &corner_grid_coords,
                        const Span<float4> uv_tangents,
                        MultiresBakeResult &result)
{
  /* Cap indexed face payload at 32 MiB (container capacity/metadata extra).
   * For a single image the extra partition has little value. */
  const bool indexed = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_IMAGE_INDEX_V01", false) &&
                       bake.images.size() > 1 &&
                       int64_t(mesh_arrays.faces.size()) <= (int64_t(32) * 1024 * 1024) / int64_t(sizeof(int));
  BakeImageFaces image_faces;
  if (indexed) {
    BakeStageTimer timer("image_face_index");
    image_faces = build_bake_image_faces(bake, mesh_arrays);
  }
  const Vector<int> empty_faces;
  /* Only one tile owns this scratch at a time; all its workers have joined
   * before it is moved back. No retained per-tile ownership or image alias. */
  const bool reuse_owner = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_REUSE_OWNER_V01", false);
  QualityPixelOwners reusable_owner;
  for (Image *image : bake.images) {
    const bool clear = bake.cleared_images && !bake.cleared_images->contains(image);
    const Vector<int> *face_indices = indexed ? image_faces.lookup_ptr(image) : nullptr;
    if (indexed && !face_indices) {
      face_indices = &empty_faces;
    }
    for (ImageTile &image_tile : image->tiles) {
      if (multiresbake_test_break(bake)) {
        return false;
      }
      ImageUser iuser;
      BKE_imageuser_default(&iuser);
      iuser.tile = image_tile.tile_number;

      ImBuf *ibuf = BKE_image_acquire_ibuf(image, &iuser, nullptr);
      if (ibuf && ibuf->x > 0 && ibuf->y > 0 &&
          (ibuf->byte_data() || ibuf->float_data()) &&
          (!ibuf->float_data() || ELEM(ibuf->channels, 0, 4)))
      {
        result.baked_ibufs.append({});

        BakedImBuf &baked_ibuf = result.baked_ibufs.last();
        baked_ibuf.image = image;
        baked_ibuf.ibuf = ibuf;
        baked_ibuf.uv_offset = get_tile_uv(*image, image_tile);
        if (result.staged) {
          /* Bound additional pixel storage, not total bake scratch. A
           * large pass must refuse before publishing any destination. */
          uint64_t tile_bytes = 0;
          if (!stage_output_bytes(ibuf->x, ibuf->y, bool(ibuf->byte_data()),
                                  bool(ibuf->float_data()), result.staged_bytes,
                                  result.staged_budget, tile_bytes) ||
              (ibuf->float_data() && ibuf->channels != 4) || ibuf->exrhandle ||
              (ibuf->userflags & IB_HOST_BUFFER_INVALID) ||
              result.staged_destinations.contains(ibuf))
          {
            return false;
          }
          result.staged_destinations.add(ibuf);
          ImBuf *stage = IMB_dupImBuf(ibuf);
          if (!stage) {
            return false;
          }
          baked_ibuf.destination = ibuf;
          baked_ibuf.ibuf = stage;
          baked_ibuf.destination_byte = ibuf->byte_data();
          baked_ibuf.destination_float = ibuf->float_data();
          /* Clear replaces every RGBA pixel. Allocate fresh storage without
           * copying old contents. Otherwise force COW before writes. */
          if (clear) {
            if (!allocate_cleared_stage(*stage, *ibuf)) {
              return false;
            }
          }
          else if ((ibuf->byte_data() && !stage->byte_data_for_write()) ||
                   (ibuf->float_data() && !stage->float_data_for_write()))
          {
            return false;
          }
          if ((ibuf->byte_data() && stage->byte_data() == ibuf->byte_data()) ||
              (ibuf->float_data() && stage->float_data() == ibuf->float_data()))
          {
            return false;
          }
          result.staged_bytes += tile_bytes;
          ibuf = stage;
        }

        ExtraBuffers &extra_buffers = baked_ibuf.extra_buffers;
        const int64_t pixel_count = int64_t(ibuf->y) * ibuf->x;
        extra_buffers.mask_buffer.reinitialize(pixel_count);
        extra_buffers.mask_buffer.fill(FILTER_MASK_NULL);

        const int quality_side = multires_bake_quality_sample_side();
        if (ELEM(bake.type, R_BAKE_NORMALS, R_BAKE_VECTOR_DISPLACEMENT) && quality_side > 1 &&
            multires_bake_quality_uv_coverage_enabled())
        {
          const int64_t quad_count = result.highres_bake_mesh ?
                                         result.highres_bake_mesh->faces_num :
                                         (geometry.level == 0 ?
                                              bake_level_mesh.corners_num :
                                              bake_level_mesh.faces_num);
          const bool compact = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_COMPACT_OWNER_V01", true) &&
                               QualityPixelOwners::compact_admitted(quad_count);
          if (reuse_owner) {
            extra_buffers.quality_pixel_owner = std::move(reusable_owner);
          }
          extra_buffers.quality_pixel_owner.initialize(pixel_count, compact, reuse_owner);
        }
        if (bake.type == R_BAKE_DISPLACEMENT && quality_side > 1 && quality_side <= 4) {
          extra_buffers.displacement_coverage_mask.reinitialize(pixel_count);
          extra_buffers.displacement_coverage_mask.fill(0);

          extra_buffers.displacement_center_buffer.reinitialize(pixel_count);
          extra_buffers.displacement_center_buffer.fill(0.0f);
          extra_buffers.displacement_center_valid.reinitialize(pixel_count);
          extra_buffers.displacement_center_valid.fill(0);
        }
        else {
          extra_buffers.displacement_coverage_mask = {};
          extra_buffers.displacement_center_buffer = {};
          extra_buffers.displacement_center_valid = {};
        }

        if (clear) {
          clear_bake_tile(*ibuf, bake.type);
        }
        {
          BakeStageTimer timer("tile_evaluate");
          bake_single_image(
              bake, geometry, mesh_arrays, subdiv_ccg, corner_grid_coords, uv_tangents,
              face_indices, *image, image_tile, *ibuf, extra_buffers, result);
        }
        if (reuse_owner) {
          reusable_owner = std::move(extra_buffers.quality_pixel_owner);
        }
        extra_buffers.quality_pixel_owner = {};
        /* All three raster routes join their workers and finalize scalar
         * coverage before returning. Only displacement_buffer and mask_buffer
         * are used by finish_images. Keep the cross-image height range. */
        /* Native conservative streaming for tiled images. Keep the explicit
         * diagnostic override and do not enable experimental fusion/extrema. */
        const char *stream_override = std::getenv("BLENDER_MULTIRES_BAKE_UDIM_STREAM_V03");
        const bool udim_stream = !result.staged &&
            (stream_override ? std::strcmp(stream_override, "1") == 0 :
                               image->source == IMA_SRC_TILED);
        const bool early_release = udim_stream ||
            bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_RELEASE_SCRATCH_VSE03", true);
        if (early_release) {
          extra_buffers.displacement_coverage_mask = {};
          extra_buffers.displacement_center_buffer = {};
          extra_buffers.displacement_center_valid = {};
        }
        /* Normal and vector maps need no cross-tile extrema. Finish the
         * private tile now and release its mask/scratch before the next
         * tile. Scalar displacement retains the global normalization. */
        if ((result.staged || udim_stream) && bake.type != R_BAKE_DISPLACEMENT) {
          if (multiresbake_test_break(bake)) {
            return false;
          }
          const Mesh &filter_mesh = result.highres_bake_mesh ? *result.highres_bake_mesh :
                                                              bake_level_mesh;
          bake_ibuf_filter(*ibuf, extra_buffers.mask_buffer, filter_mesh,
                           bake.bake_margin, bake.bake_margin_type, baked_ibuf.uv_offset);
          baked_ibuf.filtered = true;
          extra_buffers = {};
          if (udim_stream) {
            std::fprintf(stderr, "[FUSION06_UDIM] tile=%d scratch_released=1\n",
                         image_tile.tile_number);
          }
        }
        if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_MEMORY_TRACE_VSE03", false)) {
          std::fprintf(stderr,
                       "[VSE03_BAKE_TILE] tile=%d pixels=%lld retained_scratch_bytes=%llu "
                       "early_release=%d authority=0\n",
                       image_tile.tile_number,
                       static_cast<long long>(pixel_count),
                       static_cast<unsigned long long>(extra_buffer_bytes(extra_buffers)),
                       int(early_release));
        }
      }
      else {
        /* No result owns this acquired tile. Balance the acquire even when
         * its buffer is empty or unavailable. */
        BKE_image_release_ibuf(image, ibuf, nullptr);
        return false;
      }
      if (multiresbake_test_break(bake)) {
        return false;
      }
    }
    if (clear) {
      if (result.staged) {
        result.staged_clear.add(image);
      }
      else {
        bake.cleared_images->add(image);
      }
    }
  }
  return true;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Image postprocessing
 * \{ */

/* Independent pixel ranges; no reduction, no change to the original
 * normalization expression or to untouched pixels. */
static void normalize_displacement_range(const IndexRange range,
                                         const float *displacement,
                                         const char *mask,
                                         const float max_distance,
                                         uchar *byte_data,
                                         float *float_data)
{
  for (const int64_t i : range) {
    if (mask[i] != FILTER_MASK_USED) {
      continue;
    }
    const float normalized_displacement = (displacement[i] + max_distance) /
                                          (max_distance * 2);
    if (float_data) {
      float *fp = float_data + i * 4;
      fp[0] = fp[1] = fp[2] = normalized_displacement;
      fp[3] = 1.0f;
    }
    if (byte_data) {
      uchar *cp = byte_data + i * 4;
      cp[0] = cp[1] = cp[2] = unit_float_to_uchar_clamp(normalized_displacement);
      cp[3] = 255;
    }
  }
}

static void bake_ibuf_normalize_displacement(ImBuf &ibuf,
                                             const MutableSpan<float> displacement,
                                             const Span<char> mask,
                                             const float displacement_min,
                                             const float displacement_max)
{
  const float max_distance = math::max(math::abs(displacement_min), math::abs(displacement_max));
  if (max_distance <= 1e-5f) {
    const float col[4] = {0.5f, 0.5f, 0.5f, 1.0f};
    IMB_rectfill(&ibuf, col);
    return;
  }

  const int64_t pixel_count = int64_t(ibuf.x) * ibuf.y;
  BLI_assert(displacement.size() == pixel_count && mask.size() == pixel_count);
  /* Detach shared storage exactly once, before launching any workers. */
  uchar *byte_data = ibuf.byte_data_for_write();
  float *float_data = ibuf.float_data_for_write();
  BLI_assert(!float_data || ibuf.channels == 4);
  const auto normalize = [&](const IndexRange range) {
    normalize_displacement_range(range, displacement.data(), mask.data(),
                                 max_distance, byte_data, float_data);
  };
  if (pixel_count >= 262144 &&
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_PARALLEL_NORMALIZE_V01", false))
  {
    threading::parallel_for(IndexRange(pixel_count), 32768, normalize);
  }
  else {
    normalize(IndexRange(pixel_count));
  }
}

static void bake_ibuf_filter(ImBuf &ibuf,
                             const MutableSpan<char> mask,
                             const Mesh &bake_level_mesh,
                             const int margin,
                             const eBakeMarginType margin_type,
                             const float2 uv_offset)
{
  /* NOTE: Must check before filtering. */
  const bool is_new_alpha = !ibuf.can_contain_alpha() && BKE_imbuf_alpha_test(&ibuf);

  if (margin) {
    switch (margin_type) {
      case R_BAKE_ADJACENT_FACES: {
        RE_generate_texturemargin_adjacentfaces(&ibuf,
                                                mask.data(),
                                                margin,
                                                &bake_level_mesh,
                                                bake_level_mesh.active_uv_map_name(),
                                                uv_offset);
        break;
      }
      default:
        /* Fall through. */
      case R_BAKE_EXTEND:
        IMB_filter_extend(&ibuf, mask.data(), margin);
        break;
    }
  }

  /* If the bake results in new alpha then change the image setting. */
  if (is_new_alpha) {
    ibuf.color_mode = ImColorMode::RGBA;
  }
  else {
    if (margin && !ibuf.can_contain_alpha()) {
      /* Clear alpha added by filtering. */
      IMB_rectfill_alpha(&ibuf, 1.0f);
    }
  }
}

/* Diagnostic only: fingerprint existing float storage without allocating a copy. */
static void fix03_image_fingerprint(const MultiresBakeRender &bake,
                                    const ImBuf &ibuf,
                                    const char *phase)
{
  if (!bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_FINGERPRINT_FIX03", false) || !ibuf.float_data()) {
    return;
  }
  const auto *bytes = reinterpret_cast<const unsigned char *>(ibuf.float_data());
  const uint64_t size = uint64_t(ibuf.x) * uint64_t(ibuf.y) * uint64_t(ibuf.channels) *
                        sizeof(float);
  uint64_t hash = 14695981039346656037ULL;
  for (uint64_t i = 0; i < size; ++i) {
    hash = (hash ^ bytes[i]) * 1099511628211ULL;
  }
  std::fprintf(stderr, "[FIX03_HASH] phase=%s type=%d size=%dx%d hash=%016llx\n",
               phase, int(bake.type), ibuf.x, ibuf.y, static_cast<unsigned long long>(hash));
}

static bool finish_images(MultiresBakeRender &bake,
                          const Mesh &bake_level_mesh,
                          MultiresBakeResult &result)
{
  const bool use_displacement_buffer = bake.type == R_BAKE_DISPLACEMENT;
  /* Optional covered-texel reduction across the entire map, never per UDIM.
   * Keep the original sampled extrema unless explicitly requested. */
  const bool udim_covered = use_displacement_buffer && result.baked_ibufs.size() > 1 &&
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UDIM_EXTREMA_V03", false);
  float udim_min = 0.0f, udim_max = 0.0f;
  int64_t udim_covered_count = 0;
  if (udim_covered) {
    for (const BakedImBuf &item : result.baked_ibufs) {
      if (multiresbake_test_break(bake)) { return false; }
      const auto &values = item.extra_buffers.displacement_buffer;
      const auto &mask = item.extra_buffers.mask_buffer;
      if (values.size() != mask.size()) { return false; }
      for (const int64_t pixel : values.index_range()) {
        if (mask[pixel] == FILTER_MASK_USED && std::isfinite(values[pixel])) {
          udim_min = std::min(udim_min, values[pixel]);
          udim_max = std::max(udim_max, values[pixel]);
          ++udim_covered_count;
        }
      }
    }
    std::fprintf(stderr, "[FUSION06_UDIM_EXTREMA] min=%.9g max=%.9g covered=%lld\n",
                 double(udim_min), double(udim_max), static_cast<long long>(udim_covered_count));
  }

  for (BakedImBuf &baked_ibuf : result.baked_ibufs) {
    Image *image = baked_ibuf.image;
    ImBuf *ibuf = baked_ibuf.ibuf;

    fix03_image_fingerprint(bake, *ibuf, "pre_normalize");
    if (use_displacement_buffer) {
      if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_FINGERPRINT_FIX03", false)) {
        fix03_geometry_hash("scalar_displacement", baked_ibuf.extra_buffers.displacement_buffer.as_span());
        fix03_geometry_hash("scalar_mask", baked_ibuf.extra_buffers.mask_buffer.as_span());
        std::fprintf(stderr, "[FIX03_SCALAR] min=%.9g max=%.9g\n",
                     double(result.height_min), double(result.height_max));
      }
      /* FIX07 diagnostic: compare sampled extrema with final covered texels.
       * Keep legacy normalization unless explicitly requested. */
      float normalize_min = result.height_min;
      float normalize_max = result.height_max;
      const bool final_extrema = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_FINAL_EXTREMA_FIX07", false);
      if (final_extrema || bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_FINGERPRINT_FIX03", false)) {
        float covered_min = 0.0f;
        float covered_max = 0.0f;
        int64_t covered = 0;
        const auto &values = baked_ibuf.extra_buffers.displacement_buffer;
        const auto &mask = baked_ibuf.extra_buffers.mask_buffer;
        for (const int64_t pixel : values.index_range()) {
          if (mask[pixel] == FILTER_MASK_USED && std::isfinite(values[pixel])) {
            covered_min = std::min(covered_min, values[pixel]);
            covered_max = std::max(covered_max, values[pixel]);
            ++covered;
          }
        }
        std::fprintf(stderr, "[FIX03_EXTREMA] sampled=%.9g,%.9g covered=%.9g,%.9g count=%lld\\n",
                     double(normalize_min), double(normalize_max), double(covered_min),
                     double(covered_max), static_cast<long long>(covered));
        /* Single image only: preserve cross-tile normalization semantics. */
        if (final_extrema && covered && result.baked_ibufs.size() == 1) {
          normalize_min = covered_min;
          normalize_max = covered_max;
        }
      }
      if (udim_covered && udim_covered_count > 0) {
        normalize_min = udim_min;
        normalize_max = udim_max;
      }
      bake_ibuf_normalize_displacement(*ibuf,
                                       baked_ibuf.extra_buffers.displacement_buffer,
                                       baked_ibuf.extra_buffers.mask_buffer,
                                       normalize_min,
                                       normalize_max);
    }

    fix03_image_fingerprint(bake, *ibuf, "pre_margin");
    if (!baked_ibuf.filtered) {
      bake_ibuf_filter(*ibuf,
                       baked_ibuf.extra_buffers.mask_buffer,
                       bake_level_mesh,
                       bake.bake_margin,
                       bake.bake_margin_type,
                       baked_ibuf.uv_offset);
    }

    fix03_image_fingerprint(bake, *ibuf, "post_margin");
    if (result.staged) {
      baked_ibuf.extra_buffers = {};
      if (multiresbake_test_break(bake)) {
        return false;
      }
      continue;
    }
    ibuf->userflags |= IB_DISPLAY_BUFFER_INVALID;
    BKE_image_mark_dirty(image, ibuf);

    if (ibuf->float_data()) {
      ibuf->userflags |= IB_RECT_INVALID;
    }

    BKE_image_release_ibuf(image, ibuf, nullptr);
    baked_ibuf.ibuf = nullptr;
    DEG_id_tag_update(&image->id, 0);
    if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_RELEASE_SCRATCH_VSE03", true)) {
      /* No later image references these per-image arrays. */
      baked_ibuf.extra_buffers = {};
    }
  }
  if (result.staged) {
    if (multiresbake_test_break(bake)) {
      return false;
    }
    /* Validate every destination before the first publication. Caller
     * must exclude concurrent destination edits throughout this pass. */
    for (const BakedImBuf &item : result.baked_ibufs) {
      if (!item.destination || !item.ibuf ||
          item.destination->x != item.ibuf->x || item.destination->y != item.ibuf->y ||
          item.destination->channels != item.ibuf->channels ||
          (item.destination->userflags & IB_HOST_BUFFER_INVALID) ||
          item.destination->byte_data() != item.destination_byte ||
          item.destination->float_data() != item.destination_float ||
          bool(item.destination->byte_data()) != bool(item.ibuf->byte_data()) ||
          bool(item.destination->float_data()) != bool(item.ibuf->float_data()))
      {
        return false;
      }
    }
    for (Image *image : result.staged_clear) {
      bake.cleared_images->add(image);
    }
    /* Transfer owned pixel storage without allocating a second copy.
     * Do not swap the ImBuf itself: cache identity, metadata and GPU
     * bookkeeping belong to the destination. No cancellation mid-commit. */
    for (BakedImBuf &item : result.baked_ibufs) {
      ImBuf &dst = *item.destination;
      ImBuf &stage = *item.ibuf;
      std::swap(dst.byte_buffer, stage.byte_buffer);
      std::swap(dst.float_buffer, stage.float_buffer);
      dst.color_mode = stage.color_mode;
      dst.userflags |= IB_DISPLAY_BUFFER_INVALID;
      if (dst.float_data()) {
        dst.userflags |= IB_RECT_INVALID;
      }
      BKE_image_mark_dirty(item.image, &dst);
      IMB_freeImBuf(item.ibuf);
      item.ibuf = nullptr;
      BKE_image_release_ibuf(item.image, item.destination, nullptr);
      item.destination = nullptr;
      DEG_id_tag_update(&item.image->id, 0);
    }
  }
  return true;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Helpers to create mesh and CCG at requested levels
 * \{ */

static subdiv::Subdiv *create_subdiv(const Mesh &mesh,
                                     const MultiresModifierData &multires_modifier,
                                     const float4x4 &texture_mapping_matrix,
                                     const bool defer_evaluation = false)
{
  subdiv::Settings subdiv_settings;
  BKE_multires_subdiv_settings_init(&subdiv_settings, &multires_modifier);
  subdiv::Subdiv *subdiv = subdiv::update_from_mesh(nullptr, &subdiv_settings, &mesh);
  if (!subdiv) {
    return nullptr;
  }
  subdiv::displacement_attach_from_multires(subdiv, &mesh, &multires_modifier, texture_mapping_matrix);
  if (bke::multires_layers::correction_stage_present(multires_modifier)) {
    /* Bind the same persistent correction records as the exact-level
     * CPU CCG oracle, before any numeric evaluator initialization. Never
     * fall back to a visually plausible but uncorrected surface. */
    if (!RE_multires_bake_source_supported(multires_modifier) || defer_evaluation ||
        !subdiv::displacement_bind_staged_corrections(*subdiv, mesh, multires_modifier))
    {
      subdiv::free(subdiv);
      return nullptr;
    }
  }

  /* subdiv_to_mesh initializes/refines its own evaluator. When preparing
   * only its input descriptor, do not perform that work a second time. */
  if (defer_evaluation) {
    return subdiv;
  }

  /* Initialization evaluation of the limit surface and the displacement. */
  if (!subdiv::eval_begin_from_mesh(subdiv, &mesh, subdiv::SUBDIV_EVALUATOR_TYPE_CPU)) {
    subdiv::free(subdiv);
    return nullptr;
  }
  /* eval_begin_from_mesh already calls eval_init_displacement through
   * eval_begin. Retain the historical explicit call for native A/B. */
  if (!bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SINGLE_INIT_V01", false)) {
    subdiv::eval_init_displacement(subdiv);
  }

  return subdiv;
}

static std::unique_ptr<SubdivCCG> create_subdiv_ccg(const Mesh &mesh,
                                                    const MultiresModifierData &multires_modifier,
                                                    const float4x4 &texture_mapping_matrix,
                                                    const bool need_shrinkwrap_mask)
{
  subdiv::Subdiv *subdiv = create_subdiv(mesh, multires_modifier, texture_mapping_matrix);
  if (!subdiv) {
    return nullptr;
  }

  SubdivToCCGSettings settings;
  settings.resolution = (1 << multires_modifier.totlvl) + 1;
  settings.need_normal = true;
  settings.need_mask = need_shrinkwrap_mask &&
      CustomData_has_layer(&mesh.corner_data, CD_GRID_PAINT_MASK);
  SubdivCCGMaskEvaluator mask_evaluator{};
  if (settings.need_mask && !BKE_subdiv_ccg_mask_init_from_paint(&mask_evaluator, &mesh)) {
    subdiv::free(subdiv);
    return nullptr;
  }
  std::unique_ptr<SubdivCCG> ccg = BKE_subdiv_to_ccg(
      *subdiv, settings, mesh, settings.need_mask ? &mask_evaluator : nullptr);
  if (settings.need_mask) {
    mask_evaluator.free(&mask_evaluator);
  }
  return ccg;
}

static Mesh *create_bake_level_mesh(const Mesh &base_mesh,
                                    const MultiresModifierData &multires_modifier,
                                    const float4x4 &texture_mapping_matrix,
                                    const MultiresBakeRender &bake,
                                    subdiv::Subdiv *high_subdiv)
{
  const bool single_init = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SINGLE_INIT_V01", false);
  /* Reuse only invocation-local immutable assets. The low evaluator and its
   * displacement binding must have independent numerical state. */
  ScopedBakeSubdiv retained(nullptr, subdiv::free);
  ScopedBakeSubdiv owner(nullptr, subdiv::free);
  bool reused = false;
  if (high_subdiv && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_REUSE_CPU_ASSETS_V01", false)) {
    BakeStageTimer timer("low_topology_reuse");
    retained.reset(subdiv::retain_cpu_topology_s02(*high_subdiv));
    if (retained) {
      subdiv::Settings settings;
      BKE_multires_subdiv_settings_init(&settings, &multires_modifier);
      owner.reset(subdiv::new_from_retained_cpu_topology_s02(*retained, settings, base_mesh));
      if (owner) {
        subdiv::displacement_attach_from_multires(
            owner.get(), &base_mesh, &multires_modifier, texture_mapping_matrix);
        reused = true;
      }
    }
  }
  if (!owner) {
    owner.reset(create_subdiv(base_mesh, multires_modifier, texture_mapping_matrix, single_init));
  }
  subdiv::Subdiv *subdiv = owner.get();
  if (!subdiv) {
    return nullptr;
  }

  subdiv::ToMeshSettings mesh_settings;
  mesh_settings.resolution = (1 << multires_modifier.lvl) + 1;
  if (!single_init && !reused) {
    subdiv::displacement_attach_from_multires(
        subdiv, &base_mesh, &multires_modifier, texture_mapping_matrix);
  }
  /* Both routes enter the native mesh converter. Its eval_begin_from_mesh
   * initializes displacement and refines the exact same coarse geometry. */
  Mesh *result = nullptr;
#ifdef WITH_TBB
  if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SERIAL_GEOMETRY_FIX10", false)) {
    tbb::task_arena arena(1);
    result = arena.execute([&]() {
      return subdiv::subdiv_to_mesh(subdiv, &mesh_settings, &base_mesh);
    });
  }
  else
#endif
  {
    result = subdiv::subdiv_to_mesh(subdiv, &mesh_settings, &base_mesh);
  }
  if (reused && (!result || result == &base_mesh ||
                 !subdiv::uses_retained_cpu_assets_perf06(*subdiv, *retained)))
  {
    /* Refusal is not a bake failure. Discard only private output and retry
     * from an independent descriptor, before any projection or image write. */
    if (result && result != &base_mesh) {
      BKE_id_free(nullptr, result);
    }
    owner.reset();
    retained.reset();
    return create_bake_level_mesh(
        base_mesh, multires_modifier, texture_mapping_matrix, bake, nullptr);
  }
  if (result && result != &base_mesh && bake.shrinkwrap_modifier) {
    Array<float> masks;
    if (!bke::multires_layers::shrinkwrap_mesh_masks(
            *subdiv, mesh_settings, base_mesh, result->verts_num, masks) ||
        !bke::multires_layers::shrinkwrap_mesh(
            bake.shrinkwrap_depsgraph, *bake.shrinkwrap_object,
            *bake.shrinkwrap_modifier, *result, true, masks))
    {
      BKE_id_free(nullptr, result);
      result = nullptr;
    }
  }
  return result;
}

/** \} */

}  // namespace
}  // namespace render

namespace render {
namespace {

/* At most one reference class is retained. Clear between incompatible
 * consecutive passes; never retain an evaluator or a second mapping. */
struct BakeReferenceCache {
  const Mesh *highres_bake_mesh = nullptr;
  Array<GridCoord> corner_grid_coords;
  /* FIX16-B2-B2: reserved reference-owned compact payload. This remains
   * inactive until every raster pass can consume the compact reader. */
  CompactGridCoords compact_grid_coords;
  /* Set only after a full corner-by-corner equality check. */
  bool compact_shadow_verified = false;
  /* Retained after an explicitly authorized release of the legacy buffer. */
  int64_t verified_grid_corner_count = 0;
  int64_t verified_grid_face_count = 0;
  Array<float4> uv_tangents;
  /* Optional batch-local materialized views, never owned by an image pass.
   * Their backing mesh must outlive the views. */
  std::unique_ptr<MeshArrays> mesh_arrays;
  const Mesh *arrays_mesh = nullptr;
  bool arrays_need_tangents = false;
  bool ready = false;
  bool high_reference = false;
  /* Invocation-local identity only; borrowed pointers are never dereferenced. */
  const Mesh *source_cage_identity = nullptr;
  const Mesh *level_mesh_identity = nullptr;
  /* Distinguish different subdivision evaluators with identical mesh counts. */
  const subdiv::Subdiv *subdiv_identity = nullptr;
  int geometry_level_identity = -1;
  int geometry_top_level_identity = -1;
  /* O(1) topology shape checks complement pointer identity; they do not
   * detect edits that preserve element counts or mesh addresses. */
  int64_t source_verts_identity = -1;
  int64_t source_edges_identity = -1;
  int64_t source_faces_identity = -1;
  int64_t source_corners_identity = -1;
  int64_t level_verts_identity = -1;
  int64_t level_edges_identity = -1;
  int64_t level_faces_identity = -1;
  int64_t level_corners_identity = -1;

  BakeReferenceCache() = default;
  BakeReferenceCache(const BakeReferenceCache &) = delete;
  BakeReferenceCache &operator=(const BakeReferenceCache &) = delete;

  /* Detached consumers cannot rebuild the reference from a retired evaluator.
   * Check only owned raster data and the surviving private mesh. */
  bool detached_ready(const Mesh &level_mesh, const bool expected_high_reference) const
  {
    if (!ready || high_reference != expected_high_reference ||
        (expected_high_reference && !highres_bake_mesh)) {
      return false;
    }
    const Mesh &mesh = highres_bake_mesh ? *highres_bake_mesh : level_mesh;
    if (compact_shadow_verified && compact_grid_coords.compact &&
        verified_grid_corner_count == mesh.corners_num &&
        verified_grid_face_count == mesh.faces_num &&
        compact_grid_coords.corner_uvs.size() == mesh.corners_num &&
        compact_grid_coords.face_grid_indices.size() == mesh.faces_num) {
      return true;
    }
    return corner_grid_coords.size() == mesh.corners_num ||
           (!expected_high_reference && geometry_level_identity == 0 &&
            corner_grid_coords.is_empty());
  }

  void clear_arrays()
  {
    mesh_arrays.reset();
    arrays_mesh = nullptr;
    arrays_need_tangents = false;
    corner_grid_coords = {};
    compact_grid_coords = {};
    compact_shadow_verified = false;
    verified_grid_corner_count = 0;
    verified_grid_face_count = 0;
    uv_tangents = {};
  }

  void clear()
  {
    clear_arrays();
    if (highres_bake_mesh) {
      BKE_id_free(nullptr, const_cast<Mesh *>(highres_bake_mesh));
      highres_bake_mesh = nullptr;
    }
    ready = false;
    high_reference = false;
    source_cage_identity = nullptr;
    level_mesh_identity = nullptr;
    subdiv_identity = nullptr;
    geometry_level_identity = -1;
    geometry_top_level_identity = -1;
    source_verts_identity = source_edges_identity = source_faces_identity =
        source_corners_identity = -1;
    level_verts_identity = level_edges_identity = level_faces_identity =
        level_corners_identity = -1;
  }

  ~BakeReferenceCache()
  {
    clear();
  }
};

}  // namespace
}  // namespace render

/* Opaque, invocation-local owner. No source or graph pointer is stored.
 * Output IDs remain the caller's separate lifetime responsibility. */
struct MultiresBakePrepared {
  struct MeshRelease {
    void operator()(Mesh *mesh) const
    {
      if (mesh) {
        BKE_id_free(nullptr, mesh);
      }
    }
  };
  render::BakeGeometrySettings geometry{};
  std::unique_ptr<Mesh, MeshRelease> level_mesh;
  render::BakeReferenceCache reference;
  /* Optional second reference, allocated only for a mixed reference batch.
   * Both caches must retire before the private level mesh. */
  std::unique_ptr<render::BakeReferenceCache> alternate_reference;
  render::BakeOwnedSamples samples;
  eBakeType type = R_BAKE_NORMALS;
  eBakeSpace space = R_BAKE_SPACE_OBJECT;
  bool use_low_resolution_mesh = false;
  bool consumed = false;
  int pass_count = 1;
  struct PassContract {
    eBakeType type = R_BAKE_NORMALS;
    eBakeSpace space = R_BAKE_SPACE_OBJECT;
    bool low = false;
    Vector<Image *> images;
    Vector<unsigned int> image_uids;
  };
  PassContract contracts[8];

  render::BakeReferenceCache *reference_for(const bool high)
  {
    if (reference.ready && reference.high_reference == high) return &reference;
    if (alternate_reference && alternate_reference->ready &&
        alternate_reference->high_reference == high) {
      return alternate_reference.get();
    }
    return nullptr;
  }

  void clear_references()
  {
    alternate_reference.reset();
    reference.clear();
  }
};

/* Pass-local image buffers and output extrema are never shared. Reference
 * geometry can be borrowed only by a consecutive compatible pass. */
/* Preparation-only boundary: the raster phase consumes the mapped mesh
 * and sampled CCG arrays, never the displacement evaluator. A later
 * asynchronous handoff may prepare this reference on the owning thread. */
/* FIX16-B2-B6: Central selection policy shared by all raster paths.
 * The shadow-verified compact data and the legacy data have equal corners.
 * Both remain reference-owned for the duration of synchronous raster work. */
/* FIX16-B2-Q01: Validate once before raster dispatch, including Release builds.
 * The view borrows reference-owned storage and must not outlive the cache. */
static bool bake_reference_raster_view_checked(
    const render::BakeReferenceCache &reference,
    const Mesh &raster_mesh,
    render::GridCoordRasterView &r_view)
{
  using namespace blender::render;
  const bool legacy_released = reference.corner_grid_coords.is_empty() &&
                               reference.verified_grid_corner_count > 0;
  const bool compact_valid =
      reference.compact_shadow_verified &&
      reference.compact_grid_coords.compact &&
      reference.verified_grid_corner_count == raster_mesh.corners_num &&
      reference.verified_grid_face_count == raster_mesh.faces_num &&
      reference.compact_grid_coords.corner_uvs.size() == raster_mesh.corners_num &&
      reference.compact_grid_coords.face_grid_indices.size() == raster_mesh.faces_num;
  if (legacy_released && !compact_valid) {
    std::fprintf(stderr, "[FIX16_COMPACT_READER] invalid_released_reference\n");
    return false;
  }
  if (compact_valid &&
      (legacy_released || bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_COMPACT_READ_FIX16", false)))
  {
    r_view = GridCoordRasterView(reference.compact_grid_coords);
    return true;
  }
  if (reference.corner_grid_coords.size() != raster_mesh.corners_num) {
    std::fprintf(stderr, "[FIX16_COMPACT_READER] invalid_legacy_reference\n");
    return false;
  }
  r_view = GridCoordRasterView(reference.corner_grid_coords.as_span());
  return true;
}

static bool prepare_bake_reference(const MultiresBakeRender &bake,
                                   const render::BakeGeometrySettings &geometry,
                                   const SubdivCCG &subdiv_ccg,
                                   const Mesh &source_cage,
                                   const Mesh &bake_level_mesh,
                                   render::BakeReferenceCache &reference)
{
  using namespace blender::render;
  if (!subdiv_ccg.subdiv) {
    return false;
  }
  const bool high_reference = bake_uses_highres_reference(bake, geometry);
  const bool needs_grid_coords = high_reference || geometry.level != 0;
  /* A previous pass may have retired the raster arrays while retaining the
   * high-resolution mesh for filtering. Never reuse that cache as a ready
   * raster reference: rebuild against the current geometry instead. */
  if (reference.ready) {
    const bool identity_changed =
        reference.high_reference != high_reference ||
        reference.source_cage_identity != &source_cage ||
        reference.level_mesh_identity != &bake_level_mesh ||
        reference.subdiv_identity != subdiv_ccg.subdiv ||
        reference.geometry_level_identity != geometry.level ||
        reference.geometry_top_level_identity != geometry.top_level ||
        reference.source_verts_identity != source_cage.verts_num ||
        reference.source_edges_identity != source_cage.edges_num ||
        reference.source_faces_identity != source_cage.faces_num ||
        reference.source_corners_identity != source_cage.corners_num ||
        reference.level_verts_identity != bake_level_mesh.verts_num ||
        reference.level_edges_identity != bake_level_mesh.edges_num ||
        reference.level_faces_identity != bake_level_mesh.faces_num ||
        reference.level_corners_identity != bake_level_mesh.corners_num;
    const Mesh *expected_raster_mesh = reference.highres_bake_mesh ?
                                           reference.highres_bake_mesh : &bake_level_mesh;
    const bool missing_high_mesh = high_reference && !reference.highres_bake_mesh;
    const bool invalid_arrays = reference.mesh_arrays &&
                                reference.arrays_mesh != expected_raster_mesh;
    bool invalid_grid_coords = false;
    if (needs_grid_coords) {
      if (reference.corner_grid_coords.is_empty()) {
        invalid_grid_coords =
            !reference.compact_shadow_verified || !reference.compact_grid_coords.compact ||
            reference.verified_grid_corner_count != expected_raster_mesh->corners_num ||
            reference.verified_grid_face_count != expected_raster_mesh->faces_num ||
            reference.verified_grid_corner_count <= 0 ||
            reference.verified_grid_face_count <= 0 ||
            reference.compact_grid_coords.corner_uvs.size() !=
                reference.verified_grid_corner_count ||
            reference.compact_grid_coords.face_grid_indices.size() !=
                reference.verified_grid_face_count;
      }
      else {
        invalid_grid_coords =
            reference.corner_grid_coords.size() != expected_raster_mesh->corners_num;
      }
    }
    if (identity_changed || missing_high_mesh || invalid_arrays || invalid_grid_coords) {
      reference.clear();
    }
  }
  if (!reference.ready) {
    ScopedBakeSubdiv reference_subdiv(nullptr, subdiv::free);
    if (high_reference) {
      BakeStageTimer timer("highres_reference");
      const Mesh *mesh = create_highres_mesh(
          bake_level_mesh, geometry, reference_subdiv);
      /* The high-reference route must own a distinct mesh. */
      if (!mesh || mesh == &bake_level_mesh) {
        return false;
      }
      reference.highres_bake_mesh = mesh;
      if (!reference_subdiv) {
        return false;
      }
    }

    const Mesh &raster_mesh = reference.highres_bake_mesh ? *reference.highres_bake_mesh :
                                                              bake_level_mesh;
    Array<GridCoord> &corner_grid_coords = reference.corner_grid_coords;
    if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_MEMORY_TRACE_FIX16", false)) {
      std::fprintf(stderr,
                   "[FIX16_REFERENCE] high=%d level=%d source_faces=%d source_corners=%d "
                   "level_faces=%d level_corners=%d raster_faces=%d raster_corners=%d "
                   "raster_verts=%d grids=%d expected_grid_coord_bytes=%llu\n",
                   int(high_reference), geometry.level, source_cage.faces_num,
                   source_cage.corners_num, bake_level_mesh.faces_num,
                   bake_level_mesh.corners_num, raster_mesh.faces_num,
                   raster_mesh.corners_num, raster_mesh.verts_num, subdiv_ccg.grids_num,
                   static_cast<unsigned long long>(needs_grid_coords ? raster_mesh.corners_num : 0) *
                       sizeof(GridCoord));
    }
    if (needs_grid_coords) {
      BakeStageTimer timer("grid_coordinates");
      if (high_reference) {
        corner_grid_coords = get_highres_mesh_loop_grid_coords(
            *subdiv_ccg.subdiv, *reference_subdiv, geometry,
            source_cage, bake_level_mesh, raster_mesh);
      }
      else {
        corner_grid_coords = get_subdivided_corner_grid_coords(
            *subdiv_ccg.subdiv, source_cage, geometry.level);
      }
      if (corner_grid_coords.size() != raster_mesh.corners_num ||
          !std::all_of(corner_grid_coords.begin(), corner_grid_coords.end(),
                       [&](const GridCoord &coord) {
                         return coord.grid_index >= 0 && coord.grid_index < subdiv_ccg.grids_num &&
                                std::isfinite(coord.uv.x) && std::isfinite(coord.uv.y);
                       }))
      {
        return false;
      }
      /* FIX16-B2-B2: optional shadow verification. Never substitute compact
       * data into the production raster path before all pass consumers are
       * converted. The reference cache owns this candidate until clear(). */
      /* Shadow comparison deliberately holds two mappings simultaneously.
       * Require an explicit byte ceiling to prevent surprise memory spikes. */
      const char *shadow_budget_env = std::getenv(
          "BLENDER_MULTIRES_BAKE_COMPACT_SHADOW_MAX_MIB_FIX16");
      /* Parse strictly: reject negatives, suffixes, zero and overflow.
       * Cap shadow scratch to 64 GiB independently of available system RAM. */
      uint64_t shadow_budget_mib = 0;
      if (shadow_budget_env && shadow_budget_env[0] >= '1' &&
          shadow_budget_env[0] <= '9')
      {
        bool valid = true;
        for (const char *p = shadow_budget_env; *p; ++p) {
          if (*p < '0' || *p > '9') {
            valid = false;
            break;
          }
          const uint64_t digit = uint64_t(*p - '0');
          if (shadow_budget_mib > (uint64_t(65536) - digit) / 10) {
            valid = false;
            break;
          }
          shadow_budget_mib = shadow_budget_mib * 10 + digit;
        }
        if (!valid) {
          shadow_budget_mib = 0;
        }
      }
      /* All mesh counts are nonnegative and fit in int, but use an
       * overflow-checked sum so the budget gate cannot wrap on large data. */
      /* Check each product as well as the sum. The budget limits additional
       * shadow storage, not total process RSS: legacy coordinates, the raster
       * mesh and subdivision caches are already resident. */
      const uint64_t shadow_max = std::numeric_limits<uint64_t>::max();
      const auto checked_bytes = [&](const int count, const uint64_t stride, uint64_t &bytes) {
        if (count < 0 || uint64_t(count) > shadow_max / stride) {
          return false;
        }
        bytes = uint64_t(count) * stride;
        return true;
      };
      uint64_t shadow_uv_bytes = 0;
      uint64_t shadow_index_bytes = 0;
      uint64_t shadow_producer_bytes = 0;
      const bool shadow_products_safe =
          checked_bytes(raster_mesh.corners_num, sizeof(float2), shadow_uv_bytes) &&
          checked_bytes(raster_mesh.faces_num, sizeof(int), shadow_index_bytes) &&
          checked_bytes(bake_level_mesh.corners_num, sizeof(GridCoord), shadow_producer_bytes);
      const bool shadow_sum_safe =
          shadow_products_safe &&
          shadow_uv_bytes <= shadow_max - shadow_index_bytes &&
          shadow_uv_bytes + shadow_index_bytes <= shadow_max - shadow_producer_bytes;
      const uint64_t shadow_additional_bytes = shadow_sum_safe ?
          shadow_uv_bytes + shadow_index_bytes + shadow_producer_bytes : shadow_max;
      const bool shadow_budget_ok = shadow_budget_mib > 0 && shadow_sum_safe &&
          shadow_additional_bytes <= (shadow_budget_mib << 20);
      if (high_reference && geometry.level > 0 && shadow_budget_ok &&
          bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_COMPACT_SHADOW_FIX16", false))
      {
        CompactGridCoords candidate;
        bool equivalent = get_highres_compact_grid_coords(
            *subdiv_ccg.subdiv, *reference_subdiv, geometry,
            source_cage, bake_level_mesh, raster_mesh, candidate);
        if (equivalent) {
          const OffsetIndices<int> faces = raster_mesh.faces();
          for (const int face_index : faces.index_range()) {
            for (const int corner : faces[face_index]) {
              const GridCoord value = candidate.read(face_index, corner);
              const GridCoord &original = corner_grid_coords[corner];
              if (value.grid_index < 0 || value.grid_index >= subdiv_ccg.grids_num ||
                  value.grid_index != original.grid_index ||
                  value.uv.x != original.uv.x || value.uv.y != original.uv.y)
              {
                equivalent = false;
                break;
              }
            }
            if (!equivalent) {
              break;
            }
          }
        }
        if (equivalent) {
          reference.compact_grid_coords = std::move(candidate);
          reference.compact_shadow_verified = true;
          reference.verified_grid_corner_count = raster_mesh.corners_num;
          reference.verified_grid_face_count = raster_mesh.faces_num;
        }
        else {
          reference.compact_grid_coords = {};
          reference.compact_shadow_verified = false;
          reference.verified_grid_corner_count = 0;
          reference.verified_grid_face_count = 0;
        }
        std::fprintf(stderr,
                     "[FIX16_COMPACT_SHADOW] equivalent=%d compact_bytes=%llu legacy_bytes=%llu\\n",
                     int(equivalent),
                     static_cast<unsigned long long>(
                         reference.compact_grid_coords.corner_uvs.size() * sizeof(float2) +
                         reference.compact_grid_coords.face_grid_indices.size() * sizeof(int)),
                     static_cast<unsigned long long>(corner_grid_coords.size() *
                                                     sizeof(GridCoord)));
      }
    }
    if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_FINGERPRINT_FIX03", false)) {
      const MeshArrays input_arrays(bake_level_mesh, false);
      const MeshArrays raster_arrays(raster_mesh, false);
      fix03_geometry_hash("fix10_input_uv", Span<float2>(input_arrays.uv_map));
      fix03_geometry_hash("fix10_raster_uv", Span<float2>(raster_arrays.uv_map));
      fix03_geometry_hash("fix10_raster_positions", raster_arrays.vert_positions);
      fix03_geometry_hash("fix10_raster_corners", raster_arrays.corner_verts);
      uint64_t hash = 14695981039346656037ULL;
      for (const GridCoord &coord : corner_grid_coords) {
        const auto append = [&](const auto &value) {
          const auto *bytes = reinterpret_cast<const unsigned char *>(&value);
          for (size_t i = 0; i < sizeof(value); ++i) {
            hash = (hash ^ bytes[i]) * 1099511628211ULL;
          }
        };
        append(coord.grid_index);
        append(coord.uv.x);
        append(coord.uv.y);
      }
      std::fprintf(stderr, "[FIX03_GEOMETRY] phase=fix10_grid_mapping count=%lld hash=%016llx\n",
                   static_cast<long long>(corner_grid_coords.size()),
                   static_cast<unsigned long long>(hash));
    }
    /* FIX16-B2-B7: Opt-in release only after the complete shadow comparison
     * and optional legacy fingerprint have finished. The compact view is
     * reference-owned and all raster consumers use the shared selector.
     * Without every explicit opt-in, preserve the original allocation. */
    if (needs_grid_coords &&
        bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_COMPACT_RELEASE_FIX16", false) &&
        bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_COMPACT_READ_FIX16", false) &&
        reference.compact_shadow_verified &&
        reference.compact_grid_coords.compact &&
        reference.compact_grid_coords.corner_uvs.size() == raster_mesh.corners_num &&
        reference.compact_grid_coords.face_grid_indices.size() == raster_mesh.faces_num &&
        corner_grid_coords.size() == raster_mesh.corners_num)
    {
      corner_grid_coords = {};
    }
    reference_subdiv.reset();
    reference.high_reference = high_reference;
    reference.source_cage_identity = &source_cage;
    reference.level_mesh_identity = &bake_level_mesh;
    reference.subdiv_identity = subdiv_ccg.subdiv;
    reference.geometry_level_identity = geometry.level;
    reference.geometry_top_level_identity = geometry.top_level;
    reference.source_verts_identity = source_cage.verts_num;
    reference.source_edges_identity = source_cage.edges_num;
    reference.source_faces_identity = source_cage.faces_num;
    reference.source_corners_identity = source_cage.corners_num;
    reference.level_verts_identity = bake_level_mesh.verts_num;
    reference.level_edges_identity = bake_level_mesh.edges_num;
    reference.level_faces_identity = bake_level_mesh.faces_num;
    reference.level_corners_identity = bake_level_mesh.corners_num;
    reference.ready = true;
  }
  return reference.ready;
}

static bool raster_prepared_pass(MultiresBakeRender &bake,
                                 const render::BakeGeometrySettings &geometry,
                                 render::BakeSampledSurface samples,
                                 Mesh *bake_level_mesh,
                                 render::BakeReferenceCache &reference,
                                 const bool keep_reference,
                                 const bool last_pass,
                                 const bool release_sampled_ccg,
                                 FunctionRef<void()> release_samples)
{
  using namespace blender::render;
  if (!bake_level_mesh || !reference.ready ||
      !sampled_surface_valid(samples, bake.type) || multiresbake_test_break(bake))
  {
    return false;
  }
  const bool early_release = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_RELEASE_SCRATCH_VSE03", true);
  const bool memory_trace = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_MEMORY_TRACE_VSE03", false);
  MultiresBakeResult result;
  result.staged = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_STAGE_OUTPUT_V01", false);
  if (result.staged) {
    result.staged_budget = stage_output_budget(std::getenv("BLENDER_MULTIRES_BAKE_STAGE_MIB"));
    if (!result.staged_budget) {
      return false;
    }
  }
  result.highres_bake_mesh = reference.highres_bake_mesh;
  const Mesh &raster_mesh = result.highres_bake_mesh ? *result.highres_bake_mesh :
                                                       *bake_level_mesh;
  GridCoordRasterView raster_coords(reference.corner_grid_coords.as_span());
  if ((reference.highres_bake_mesh || geometry.level != 0) &&
      !bake_reference_raster_view_checked(reference, raster_mesh, raster_coords))
  {
    return false;
  }
  bool raster_ok = false;

  /* These owned arrays are scoped to one bake invocation. Never reuse
   * tangent or grid data across objects, geometry changes or separate jobs. */
  {
    /* Own materialized VArraySpans for the complete raster phase. The mesh
     * outlives the views and all parallel raster workers join per tile.
     * Only share across consecutive compatible passes of this synchronous
     * batch, and only on a private reference (not a borrowed L0 cage). */
    const bool tangent_data = need_tangent(bake);
    const bool reuse_arrays =
        bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_REUSE_MESH_ARRAYS_V01", false) &&
        (geometry.level != 0 || reference.highres_bake_mesh != nullptr);
    std::unique_ptr<MeshArrays> mesh_arrays;
    if (reuse_arrays && reference.mesh_arrays && reference.arrays_mesh == &raster_mesh &&
        reference.arrays_need_tangents == tangent_data)
    {
      BakeStageTimer timer("mesh_arrays_reuse");
      mesh_arrays = std::move(reference.mesh_arrays);
    }
    else {
      reference.mesh_arrays.reset();
      BakeStageTimer timer("mesh_arrays");
      mesh_arrays = std::make_unique<MeshArrays>(raster_mesh, tangent_data);
    }
    reference.arrays_mesh = nullptr;
    reference.arrays_need_tangents = false;
    if (mesh_arrays->uv_map.size() != raster_mesh.corners_num ||
        mesh_arrays->material_indices.size() != raster_mesh.faces_num ||
        mesh_arrays->sharp_faces.size() != raster_mesh.faces_num)
    {
      return false;
    }
    Span<float4> uv_tangents;
    if (need_tangent(bake) && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_REUSE_TANGENTS_V01", false)) {
      if (reference.uv_tangents.is_empty()) {
        BakeStageTimer timer("uv_tangents");
        reference.uv_tangents = calc_uv_tangents(*mesh_arrays);
      }
      if (reference.uv_tangents.size() != raster_mesh.corners_num) {
        return false;
      }
      uv_tangents = reference.uv_tangents.as_span();
    }
    {
      BakeStageTimer timer("image_initialize");
      initialize_images(bake);
    }
    {
      BakeStageTimer timer("image_evaluate");
      raster_ok = bake_images(bake, geometry, *bake_level_mesh, *mesh_arrays, samples,
                              raster_coords, uv_tangents, result);
    }
    if (raster_ok && reuse_arrays && keep_reference && !multiresbake_test_break(bake)) {
      reference.mesh_arrays = std::move(mesh_arrays);
      reference.arrays_mesh = &raster_mesh;
      reference.arrays_need_tangents = tangent_data;
    }
  }
  /* Failed or cancelled raster work cannot feed a subsequent pass.
   * Retire reference arrays before filtering, but retain the reference mesh
   * until finish_images has completed its remaining consumers. */
  if (!keep_reference || !raster_ok || multiresbake_test_break(bake)) {
    reference.clear_arrays();
  }
  if (memory_trace) {
    uint64_t retained_scratch = 0;
    for (const BakedImBuf &item : result.baked_ibufs) {
      retained_scratch += extra_buffer_bytes(item.extra_buffers);
    }
    std::fprintf(stderr,
                 "[VSE03_BAKE_RASTER_DONE] tiles=%lld retained_scratch_bytes=%llu "
                 "highres_mesh=%d ccg_release=%d authority=0\n",
                 static_cast<long long>(result.baked_ibufs.size()),
                 static_cast<unsigned long long>(retained_scratch),
                 int(result.highres_bake_mesh != nullptr), int(release_sampled_ccg || (last_pass && early_release)));
  }
  /* Filtering and global scalar normalization consume only the resulting
   * arrays, image buffers and filter mesh, not the high-resolution CCG. */
  if (last_pass && early_release) {
    samples.positions = {};
    samples.normals = {};
    release_samples();
  }

  const Mesh *filter_mesh = result.highres_bake_mesh ? result.highres_bake_mesh : bake_level_mesh;
  {
    BakeStageTimer timer("image_finish");
    if (result.staged && !raster_ok) {
      /* Raster workers and their mesh views have unwound at this point. */
      reference.clear();
      return false;
    }
    raster_ok = finish_images(bake, *filter_mesh, result) && raster_ok;
  }

  /* A failed raster/finish must never leave a ready cache for the next pass. */
  if (!keep_reference || !raster_ok || multiresbake_test_break(bake)) {
    reference.clear();
  }
  return raster_ok;
}

static bool bake_prepared_pass(MultiresBakeRender &bake,
                               const render::BakeGeometrySettings &geometry,
                               std::unique_ptr<SubdivCCG> &subdiv_ccg,
                               const Mesh &source_cage,
                               Mesh *bake_level_mesh,
                               render::BakeReferenceCache &reference,
                               const bool keep_reference,
                               const bool last_pass)
{
  using namespace blender::render;
  if (!subdiv_ccg || !bake_level_mesh || multiresbake_test_break(bake)) {
    /* No raster borrower has been created; a cancelled pass cannot retain a cache. */
    reference.clear();
    return false;
  }
  if (multires_bake_quality_trace_enabled()) {
    const int side = multires_bake_quality_sample_side();
    std::fprintf(stderr,
                 "[MULTIRES_BAKE_QUALITY] type=%d supersample=%dx%d samples=%d\n",
                 int(bake.type), side, side, side * side);
  }
  if (!prepare_bake_reference(bake, geometry, *subdiv_ccg, source_cage, *bake_level_mesh, reference)) {
    reference.clear();
    return false;
  }
  /* All mapping traversals have completed. A final pass can transfer the
   * dense samples in O(1), then destroy the now-unused CCG/refiner.
   * Keep the baseline lifetime available for native same-binary A/B. */
  BakeSampledSurface samples = sampled_surface_view(*subdiv_ccg);
  if (!sampled_surface_valid(samples, bake.type)) {
    reference.clear();
    return false;
  }
  BakeOwnedSamples owned_samples;
  const bool release_sampled_ccg = last_pass &&
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_RELEASE_SAMPLED_CCG_V01", false);
  if (release_sampled_ccg) {
    BakeStageTimer timer("ccg_retire_sampled");
    owned_samples.take(*subdiv_ccg);
    samples = owned_samples.view();
    subdiv_ccg.reset();
  }
  return raster_prepared_pass(bake, geometry, samples, bake_level_mesh, reference,
                              keep_reference, last_pass, release_sampled_ccg, [&]() {
    owned_samples.clear();
    subdiv_ccg.reset();
  });
}

/* FUSION04-B2: two HQ consumers, one raster traversal, one owner array.
 * Narrow synchronous direct-output route. All refusals precede pixel writes;
 * staging, cancellation, UDIM, scalar and incompatible reference stay native. */
enum class FusionPairStatus { Refused, Failed, Done };

/* Conservative preflight for adaptive fusion scratch, excluding already acquired
 * output images and geometry. Existing path-specific admission remains active. */
static bool adaptive_fusion_scratch_admitted(const int64_t pixels, const uint64_t stride)
{
  const char *limit = std::getenv("BLENDER_MULTIRES_BAKE_FUSION_TOTAL_MIB");
  uint64_t budget = limit ? render::stage_output_budget(limit) : 512ULL * 1024 * 1024;
#ifdef _WIN32
  MEMORYSTATUSEX memory = {};
  memory.dwLength = sizeof(memory);
  if (!GlobalMemoryStatusEx(&memory)) {
    return false;
  }
  constexpr uint64_t reserve = 2ULL * 1024 * 1024 * 1024;
  const uint64_t available = uint64_t(memory.ullAvailPhys);
  budget = std::min(budget, available > reserve ? (available - reserve) / 4 : uint64_t(0));
#endif
  const bool admitted = pixels > 0 && stride > 0 && uint64_t(pixels) <= budget / stride;
  std::fprintf(stderr, "[FUSION06_MEMORY] pixels=%lld stride=%llu budget=%llu admitted=%d\n",
               static_cast<long long>(pixels), static_cast<unsigned long long>(stride),
               static_cast<unsigned long long>(budget), int(admitted));
  return admitted;
}

static FusionPairStatus try_fusion_pair(MultiresBakeRender &a,
                                        MultiresBakeRender &b,
                                        const render::BakeGeometrySettings &geometry,
                                        const SubdivCCG &ccg,
                                        const Mesh &source_cage,
                                        Mesh &level_mesh,
                                        render::BakeReferenceCache &reference)
{
  using namespace blender::render;
  const auto refuse = [](const char *reason) {
    std::fprintf(stderr, "[FUSION04_PAIR] route=native reason=%s\n", reason);
    return FusionPairStatus::Refused;
  };
  const int side = multires_bake_quality_sample_side();
  if ((!G.background && !(BLI_thread_is_main() &&
      (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_GUI_FUSION_V01", false) ||
       (a.synchronous_editor_fusion && b.synchronous_editor_fusion)))) || a.stop || b.stop || a.atomic_stop != b.atomic_stop ||
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_STAGE_OUTPUT_V01", false) ||
      side <= 1 || side > 4 || !multires_bake_quality_uv_coverage_enabled() ||
      !ELEM(a.type, R_BAKE_NORMALS, R_BAKE_VECTOR_DISPLACEMENT) ||
      !ELEM(b.type, R_BAKE_NORMALS, R_BAKE_VECTOR_DISPLACEMENT) ||
      bake_uses_highres_reference(a, geometry) != bake_uses_highres_reference(b, geometry) ||
      need_tangent(a) != need_tangent(b))
  {
    return refuse("mode");
  }
  if (a.ob_image.is_empty() || a.ob_image.size() != b.ob_image.size()) {
    return refuse("slots");
  }
  Image *ia = a.ob_image[0];
  Image *ib = b.ob_image[0];
  if (!ia || !ib || ia == ib || !a.cleared_images || !b.cleared_images ||
      a.cleared_images->contains(ia) || b.cleared_images->contains(ib))
  {
    return refuse("clear_or_alias");
  }
  for (const int64_t i : a.ob_image.index_range()) {
    if (a.ob_image[i] != ia || b.ob_image[i] != ib) {
      return refuse("material_partition");
    }
  }
  ImageTile *ta = nullptr;
  ImageTile *tb = nullptr;
  for (ImageTile &tile : ia->tiles) {
    if (ta) {
      return refuse("multiple_tiles");
    }
    ta = &tile;
  }
  for (ImageTile &tile : ib->tiles) {
    if (tb) {
      return refuse("multiple_tiles");
    }
    tb = &tile;
  }
  if (!ta || !tb || ta->tile_number != tb->tile_number ||
      get_tile_uv(*ia, *ta) != get_tile_uv(*ib, *tb))
  {
    return refuse("tile_layout");
  }

  /* RAII owns both acquired buffers even on admission refusal. */
  MultiresBakeResult ra, rb;
  const auto acquire = [](Image &image, ImageTile &tile, MultiresBakeResult &result) {
    ImageUser user;
    BKE_imageuser_default(&user);
    user.tile = tile.tile_number;
    result.baked_ibufs.append({});
    BakedImBuf &item = result.baked_ibufs.last();
    item.image = &image;
    item.uv_offset = get_tile_uv(image, tile);
    item.ibuf = BKE_image_acquire_ibuf(&image, &user, nullptr);
  };
  acquire(*ia, *ta, ra);
  acquire(*ib, *tb, rb);
  BakedImBuf &oa = ra.baked_ibufs.last();
  BakedImBuf &ob = rb.baked_ibufs.last();
  const auto valid = [](const ImBuf *buf) {
    return buf && buf->x > 0 && buf->y > 0 && buf->channels == 4 &&
           buf->float_data() && !buf->byte_data() && !buf->exrhandle &&
           !(buf->userflags & IB_HOST_BUFFER_INVALID);
  };
  if (!valid(oa.ibuf) || !valid(ob.ibuf) || oa.ibuf == ob.ibuf ||
      oa.ibuf->float_data() == ob.ibuf->float_data() ||
      oa.ibuf->x != ob.ibuf->x || oa.ibuf->y != ob.ibuf->y)
  {
    return refuse("buffer_layout");
  }
  const int64_t pixels = int64_t(oa.ibuf->x) * oa.ibuf->y;
  if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_ADAPTIVE_V03", false) &&
      !adaptive_fusion_scratch_admitted(pixels, 2 * sizeof(char) + sizeof(uint64_t)))
  {
    return refuse("adaptive_scratch_budget");
  }
  /* The second mask costs one byte per pixel; cap incremental scratch. */
  if (uint64_t(pixels) > stage_output_budget(std::getenv("BLENDER_MULTIRES_BAKE_FUSION_MIB"))) {
    return refuse("mask_budget");
  }

  if (!prepare_bake_reference(a, geometry, ccg, source_cage, level_mesh, reference)) {
    reference.clear();
    return FusionPairStatus::Failed;
  }
  /* Clear only after raster-local mesh views and workers have unwound.
   * In particular, never free highres_bake_mesh from inside their scope. */
  struct ReferenceExitCleanup {
    render::BakeReferenceCache &cache;
    ~ReferenceExitCleanup() { cache.clear(); }
  } reference_exit_cleanup{reference};
  const BakeSampledSurface samples = sampled_surface_view(ccg);
  if (!sampled_surface_valid(samples, a.type) || !sampled_surface_valid(samples, b.type)) {
    /* ReferenceExitCleanup clears after local destructors. */
    return FusionPairStatus::Failed;
  }
  const Mesh &raster_mesh = reference.highres_bake_mesh ? *reference.highres_bake_mesh : level_mesh;
  GridCoordRasterView raster_coords(reference.corner_grid_coords.as_span());
  if ((reference.highres_bake_mesh || geometry.level != 0) &&
      !bake_reference_raster_view_checked(reference, raster_mesh, raster_coords))
  {
    /* ReferenceExitCleanup clears after local destructors. */
    return FusionPairStatus::Failed;
  }
  ra.highres_bake_mesh = rb.highres_bake_mesh = reference.highres_bake_mesh;
  {
    /* Own exactly one mesh view and tangent array through the raster join. */
    BakeStageTimer timer("fusion_pair_raster");
    reference.mesh_arrays.reset();
    reference.arrays_mesh = nullptr;
    reference.uv_tangents = {};
    MeshArrays arrays(raster_mesh, need_tangent(a));
    if (arrays.uv_map.size() != raster_mesh.corners_num ||
        arrays.material_indices.size() != raster_mesh.faces_num ||
        arrays.sharp_faces.size() != raster_mesh.faces_num)
    {
      return FusionPairStatus::Failed;
    }
    Array<float4> tangents;
    if (need_tangent(a)) {
      tangents = calc_uv_tangents(arrays);
      if (tangents.size() != raster_mesh.corners_num) {
        return FusionPairStatus::Failed;
      }
    }
    for (BakedImBuf *out : {&oa, &ob}) {
      out->extra_buffers.mask_buffer.reinitialize(pixels);
      out->extra_buffers.mask_buffer.fill(FILTER_MASK_NULL);
    }
    const int64_t quads = reference.highres_bake_mesh ? raster_mesh.faces_num :
                          (geometry.level == 0 ? level_mesh.corners_num : level_mesh.faces_num);
    const bool compact = (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_COMPACT_OWNER_V01", true) ||
                          bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_ADAPTIVE_V03", false)) &&
                         QualityPixelOwners::compact_admitted(quads);
    if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_ADAPTIVE_V03", false)) {
      std::fprintf(stderr, "[FUSION06_OWNER] compact=%d pixels=%lld bytes=%llu\n",
                   int(compact), static_cast<long long>(pixels),
                   static_cast<unsigned long long>(uint64_t(pixels) *
                                                   (compact ? sizeof(uint32_t) : sizeof(uint64_t))));
    }
    oa.extra_buffers.quality_pixel_owner.initialize(pixels, compact, false);
    std::unique_ptr<MultiresBaker> ba = create_baker(a, samples, *oa.ibuf, oa.extra_buffers);
    std::unique_ptr<MultiresBaker> bb = create_baker(b, samples, *ob.ibuf, ob.extra_buffers);
    if (!ba || !bb || !ba->supports_quality_supersampling() ||
        !bb->supports_quality_supersampling() || ba->supports_quality_coverage() ||
        bb->supports_quality_coverage())
    {
      return refuse("baker");
    }
    if (!oa.ibuf->float_data_for_write() || !ob.ibuf->float_data_for_write()) {
      return refuse("exclusive_storage");
    }
    CoverageLockPool locks;
    RasterizeTile primary, secondary;
    primary.ibuf = oa.ibuf;
    primary.extra_buffers = &oa.extra_buffers;
    primary.uv_offset = oa.uv_offset;
    primary.coverage_locks = &locks;
    primary.cull_disjoint_uv = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UV_CULL_V01", false);
    secondary.ibuf = ob.ibuf;
    secondary.extra_buffers = &ob.extra_buffers;
    secondary.uv_offset = ob.uv_offset;
    primary.fusion_followers[0] = bb.get();
    primary.fusion_follower_tiles[0] = &secondary;
    primary.fusion_follower_count = 1;
    initialize_images(a);
    initialize_images(b);
    /* Validate writable, distinct storage before mutating either tile. */
    primary.fusion_pixels = oa.ibuf->float_data_for_write();
    secondary.fusion_pixels = ob.ibuf->float_data_for_write();
    if (!primary.fusion_pixels || !secondary.fusion_pixels ||
        primary.fusion_pixels == secondary.fusion_pixels)
    {
      /* ReferenceExitCleanup clears after local destructors. */
      return FusionPairStatus::Failed;
    }
    /* Commit boundary: no fallback after clearing or writing either image. */
    clear_bake_tile(*oa.ibuf, a.type);
    clear_bake_tile(*ob.ibuf, b.type);
    rasterize_image_faces(a, arrays, *ia, nullptr, ra,
        [&](const int64_t face, RasterizeResult &local, const int /*y0*/, const int /*y1*/) {
          if (!reference.highres_bake_mesh && geometry.level == 0) {
            rasterize_base_face(*ba, primary, arrays, tangents.as_span(), face, local);
          }
          else {
            rasterize_subdivided_face(*ba, primary, arrays,
                raster_coords, tangents.as_span(), face, local);
          }
        });
  }
  oa.extra_buffers.quality_pixel_owner = {};
  reference.clear_arrays();
  a.cleared_images->add(ia);
  b.cleared_images->add(ib);
  {
    BakeStageTimer timer("fusion_pair_finish");
    if (!finish_images(a, raster_mesh, ra) || !finish_images(b, raster_mesh, rb)) {
      /* Output may already be modified. Do not retry via an unfused fallback. */
      /* ReferenceExitCleanup clears after local destructors. */
      return FusionPairStatus::Failed;
    }
  }
  if (b.do_update) {
    *b.do_update = true;
  }
  /* ReferenceExitCleanup clears after local destructors. */
  std::fprintf(stderr, "[FUSION04_PAIR] route=fused consumers=2 traversals=1 pixels=%lld owner_arrays=1\n",
               static_cast<long long>(pixels));
  return FusionPairStatus::Done;
}

static FusionPairStatus try_fusion_group(MutableSpan<MultiresBakeRender> group,
                                        const render::BakeGeometrySettings &geometry,
                                        const SubdivCCG *ccg,
                                        const decltype(render::sampled_surface_view(std::declval<const SubdivCCG &>())) &shared_samples,
                                        const Mesh *source_cage,
                                        Mesh &level_mesh,
                                        render::BakeReferenceCache &reference,
                                        const int selected_tile = -1,
                                        render::MultiresBakeResult *deferred_scalar = nullptr)
{
  using namespace blender::render;
  const auto refuse = [](const char *reason) {
    std::fprintf(stderr, "[FUSION05_GROUP] route=native reason=%s\n", reason);
    return FusionPairStatus::Refused;
  };
  constexpr int capacity = RasterizeTile::fusion_max_consumers;
  const int count = int(group.size());
  if (count < 2 || count > capacity) { return refuse("count"); }
  MultiresBakeRender &a = group[0];
  /* Keep live reference preparation behind a single invocation-local boundary.
   * A detached provider must eventually supply the same reference and samples. */
  const auto ensure_reference = [&]() {
    if (ccg) {
      return source_cage && prepare_bake_reference(a, geometry, *ccg, *source_cage, level_mesh, reference);
    }
    return reference.detached_ready(level_mesh, bake_uses_highres_reference(a, geometry));
  };
  const int side = multires_bake_quality_sample_side();
  if (side != 4) { return refuse("hq4_required"); }
  if ((!G.background && !(BLI_thread_is_main() &&
      (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_GUI_FUSION_V01", false) ||
       a.synchronous_editor_fusion))) ||
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_STAGE_OUTPUT_V01", false) ||
      side <= 1 || side > 4 || !multires_bake_quality_uv_coverage_enabled()) {
    return refuse("mode");
  }
  bool group_needs_tangent = false;
  int scalar_index = -1;
  Image *images[capacity] = {};
  ImageTile *image_tiles[capacity] = {};
  MultiresBakeResult results[capacity];
  BakedImBuf *outputs[capacity] = {};
  for (int i = 0; i < count; ++i) {
    auto &pass = group[i];
    /* All consumers must satisfy the synchronous GUI contract, including
     * recursive UDIM dispatch. A single opted-in pass is not sufficient. */
    if ((!G.background && !pass.synchronous_editor_fusion &&
         !bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_GUI_FUSION_V01", false)) ||
        pass.stop || pass.atomic_stop != a.atomic_stop ||
        (!G.background && (pass.progress || pass.do_update)) ||
        !ELEM(pass.type, R_BAKE_NORMALS, R_BAKE_VECTOR_DISPLACEMENT, R_BAKE_DISPLACEMENT) ||
        bake_uses_highres_reference(pass, geometry) != bake_uses_highres_reference(a, geometry) ||
        pass.ob_image.is_empty() || pass.ob_image.size() != a.ob_image.size()) {
      return refuse("mode_or_slots");
    }
    if (pass.type == R_BAKE_DISPLACEMENT) {
      if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_FUSION_NO_SCALAR_V02", false)) {
        return refuse("diagnostic_scalar_isolation");
      }
      if (i == 0 || scalar_index != -1) { return refuse("scalar_order_or_count"); }
      scalar_index = i;
    }
    group_needs_tangent |= need_tangent(pass);
    Image *image = pass.ob_image[0];
    if (!image || !pass.cleared_images || pass.cleared_images->contains(image)) {
      return refuse("clear");
    }
    for (int j = 0; j < i; ++j) {
      if (images[j] == image) { return refuse("image_alias"); }
    }
    for (Image *slot : pass.ob_image) {
      if (slot != image) { return refuse("material_partition"); }
    }
    images[i] = image;
    for (ImageTile &tile : image->tiles) {
      if (!image_tiles[i]) { image_tiles[i] = &tile; }
    }
    if (!image_tiles[i]) { return refuse("tile_layout"); }
  }
  int tile_count = 0;
  for (const ImageTile &tile : images[0]->tiles) {
    (void)tile;
    ++tile_count;
  }
  if (selected_tile < 0 && tile_count > 1 && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UDIM_STREAM_V03", false)) {
    for (int i = 0; i < count; ++i) {
      int other_count = 0;
      for (const ImageTile &tile : images[i]->tiles) { (void)tile; ++other_count; }
      if (other_count != tile_count) { return refuse("udim_count"); }
    }
    Set<const ImBuf *> udim_buffers;
    Set<const float *> udim_storage;
    uint64_t retained_estimate = 0;
    uint64_t largest_tile_scratch = 0;
    const char *udim_limit = std::getenv("BLENDER_MULTIRES_BAKE_FUSION_TOTAL_MIB");
    uint64_t udim_budget = udim_limit ? stage_output_budget(udim_limit) : 512ULL * 1024 * 1024;
#ifdef _WIN32
    MEMORYSTATUSEX udim_memory = {};
    udim_memory.dwLength = sizeof(udim_memory);
    if (!GlobalMemoryStatusEx(&udim_memory)) { return refuse("udim_ram_unknown"); }
    constexpr uint64_t udim_reserve = 2ULL * 1024 * 1024 * 1024;
    const uint64_t udim_available = uint64_t(udim_memory.ullAvailPhys);
    udim_budget = std::min(udim_budget, udim_available > udim_reserve ?
        (udim_available - udim_reserve) / 4 : uint64_t(0));
#endif
    for (ImageTile &base_tile : images[0]->tiles) {
      int width = 0, height = 0;
      for (int i = 0; i < count; ++i) {
        ImageTile *match = nullptr;
        for (ImageTile &tile : images[i]->tiles) {
          if (tile.tile_number == base_tile.tile_number) {
            if (match) { return refuse("udim_duplicate"); }
            match = &tile;
          }
        }
        if (!match || get_tile_uv(*images[i], *match) != get_tile_uv(*images[0], base_tile)) {
          return refuse("udim_layout");
        }
        ImageUser user;
        BKE_imageuser_default(&user);
        user.tile = match->tile_number;
        ImBuf *buf = BKE_image_acquire_ibuf(images[i], &user, nullptr);
        const bool valid = buf && buf->x > 0 && buf->y > 0 && buf->channels == 4 &&
            buf->float_data() && !buf->byte_data() && !buf->exrhandle &&
            !(buf->userflags & IB_HOST_BUFFER_INVALID) &&
            (i == 0 || (buf->x == width && buf->y == height));
        const bool alias = valid &&
            (!udim_buffers.add(buf) || !udim_storage.add(buf->float_data()));
        if (buf) {
          if (i == 0) { width = buf->x; height = buf->y; }
          BKE_image_release_ibuf(images[i], buf, nullptr);
        }
        if (!valid) { return refuse("udim_buffer_layout"); }
        if (alias) { return refuse("udim_buffer_alias"); }
      }
      const uint64_t tile_pixels = uint64_t(width) * uint64_t(height);
      const uint64_t retained_stride = scalar_index >= 0 ? sizeof(float) + sizeof(char) : 0;
      const uint64_t transient_stride = uint64_t(count) + sizeof(uint64_t) +
          (scalar_index >= 0 ? 2 * sizeof(float) + sizeof(uint16_t) + sizeof(char) : 0);
      if (tile_pixels > udim_budget / transient_stride) { return refuse("udim_tile_budget"); }
      largest_tile_scratch = std::max(largest_tile_scratch, tile_pixels * transient_stride);
      if (retained_stride && tile_pixels > (udim_budget - retained_estimate) / retained_stride) {
        return refuse("udim_retained_budget");
      }
      retained_estimate += tile_pixels * retained_stride;
    }
    if (largest_tile_scratch > udim_budget - retained_estimate) {
      return refuse("udim_cumulative_budget");
    }
    std::fprintf(stderr, "[FUSION06_UDIM_MEMORY] retained=%llu transient=%llu budget=%llu\n",
                 static_cast<unsigned long long>(retained_estimate),
                 static_cast<unsigned long long>(largest_tile_scratch),
                 static_cast<unsigned long long>(udim_budget));
    std::fprintf(stderr, "[FUSION06_UDIM] compatible_layout=1 tiles=%d consumers=%d\n",
                 tile_count, count);
    if (!bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UDIM_FUSION_V03", false) ||
        (scalar_index >= 0 && !bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UDIM_SCALAR_V03", false))) {
      return refuse("udim_fusion_not_enabled_or_scalar");
    }
    /* Each tile has its own output lifetime. After any completed tile,
     * refusal must become failure rather than re-running a partially written group. */
    struct TiledReferenceCleanup {
      render::BakeReferenceCache &cache;
      bool native;
      ~TiledReferenceCleanup() { if (native) cache.clear(); }
    } tiled_reference_cleanup{reference, ccg != nullptr};
    MultiresBakeResult scalar_result;
    bool wrote_tile = false;
    for (ImageTile &tile : images[0]->tiles) {
      if (multiresbake_test_break(a)) return FusionPairStatus::Failed;
      const FusionPairStatus status = try_fusion_group(
          group, geometry, ccg, shared_samples, source_cage, level_mesh, reference, tile.tile_number,
          scalar_index >= 0 ? &scalar_result : nullptr);
      if (status != FusionPairStatus::Done) {
        return wrote_tile ? FusionPairStatus::Failed : status;
      }
      wrote_tile = true;
    }
    if (scalar_index >= 0) {
      if (!ensure_reference()) {
        reference.clear();
        return FusionPairStatus::Failed;
      }
      const Mesh &filter_mesh = reference.highres_bake_mesh ? *reference.highres_bake_mesh : level_mesh;
      if (!finish_images(group[scalar_index], filter_mesh, scalar_result)) {
        /* No mesh-borrowing raster locals are active in this tiled finish path. */
        reference.clear();
        return FusionPairStatus::Failed;
      }
      if (group[scalar_index].do_update) { *group[scalar_index].do_update = true; }
      if (ccg) {
        reference.clear(); /* Native tiled path exits before the scoped cleanup guard. */
      }
    }
    for (int i = 0; i < count; ++i) {
      if (multiresbake_test_break(group[i])) return FusionPairStatus::Failed;
      group[i].cleared_images->add(images[i]);
    }
    return FusionPairStatus::Done;
  }
  for (int i = 0; i < count; ++i) {
    int tiles = 0;
    for (const ImageTile &tile : images[i]->tiles) { (void)tile; ++tiles; }
    if (selected_tile >= 0) {
      image_tiles[i] = nullptr;
      for (ImageTile &tile : images[i]->tiles) {
        if (tile.tile_number == selected_tile) { image_tiles[i] = &tile; break; }
      }
      if (!image_tiles[i]) { return refuse("udim_missing_tile"); }
    }
    else if (tiles != 1) { return refuse("multiple_tiles"); }
    if (image_tiles[i]->tile_number != image_tiles[0]->tile_number ||
        get_tile_uv(*images[i], *image_tiles[i]) != get_tile_uv(*images[0], *image_tiles[0])) {
      return refuse("tile_layout");
    }
  }
  const auto acquire = [](Image &image, ImageTile &tile, MultiresBakeResult &result) {
    ImageUser user;
    BKE_imageuser_default(&user);
    user.tile = tile.tile_number;
    result.baked_ibufs.append({});
    BakedImBuf &item = result.baked_ibufs.last();
    item.image = &image;
    item.uv_offset = get_tile_uv(image, tile);
    item.ibuf = BKE_image_acquire_ibuf(&image, &user, nullptr);
  };
  const auto valid = [](const ImBuf *buf) {
    return buf && buf->x > 0 && buf->y > 0 && buf->channels == 4 &&
           buf->float_data() && !buf->byte_data() && !buf->exrhandle &&
           !(buf->userflags & IB_HOST_BUFFER_INVALID);
  };
  for (int i = 0; i < count; ++i) {
    acquire(*images[i], *image_tiles[i], results[i]);
    outputs[i] = &results[i].baked_ibufs.last();
    ImBuf *buf = outputs[i]->ibuf;
    if (!valid(buf) || (i && (buf->x != outputs[0]->ibuf->x ||
                              buf->y != outputs[0]->ibuf->y))) {
      return refuse("buffer_layout");
    }
    for (int j = 0; j < i; ++j) {
      if (buf == outputs[j]->ibuf || buf->float_data() == outputs[j]->ibuf->float_data()) {
        return refuse("buffer_alias");
      }
    }
  }
  const int64_t pixels = int64_t(outputs[0]->ibuf->x) * outputs[0]->ibuf->y;
  /* Experimental crossover: prefer the established pair path at 4K and above
   * when its first two consumers satisfy the cheap semantic admission checks.
   * Refusal happens before reference preparation or any output write. */
  if (selected_tile < 0 && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_ADAPTIVE_V03", false) &&
      pixels >= int64_t(4096) * 4096 &&
      ELEM(group[0].type, R_BAKE_NORMALS, R_BAKE_VECTOR_DISPLACEMENT) &&
      ELEM(group[1].type, R_BAKE_NORMALS, R_BAKE_VECTOR_DISPLACEMENT) &&
      need_tangent(group[0]) == need_tangent(group[1]))
  {
    return refuse("adaptive_prefer_pair");
  }
  /* FIX04: do not expand the established pair into expensive regional scalar
   * groups at high resolution. Keep the existing native/pair fallback intact. */
  if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_CROSSOVER_FIX04", false) &&
      pixels >= int64_t(4096) * 4096 && scalar_index >= 0)
  {
    return refuse("fix04_scalar_crossover");
  }
  const uint64_t scalar_stride = scalar_index >= 0 ?
      sizeof(float) + sizeof(uint16_t) + sizeof(char) : 0;
  const uint64_t base_stride = uint64_t(count - 1) +
      (scalar_index >= 0 ? sizeof(float) : 0);
  const bool request_regional_scalar =
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_REGIONAL_OWNER_V03", true) &&
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_REGIONAL_SCALAR_V03", true);
  const uint64_t preliminary_stride = base_stride +
      (request_regional_scalar ? 0 : scalar_stride);
  const uint64_t budget = stage_output_budget(std::getenv("BLENDER_MULTIRES_BAKE_FUSION_MIB"));
  if (uint64_t(pixels) > budget / preliminary_stride) {
    return refuse("mask_budget");
  }

  if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_ADAPTIVE_V03", false) &&
      !adaptive_fusion_scratch_admitted(pixels, preliminary_stride + sizeof(char) +
          (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_REGIONAL_OWNER_V03", true) ? 0 : sizeof(uint64_t))))
  {
    return refuse("adaptive_scratch_budget");
  }

  if (!ensure_reference()) {
    reference.clear();
    return FusionPairStatus::Failed;
  }
  /* Clear only after raster-local mesh views and workers have unwound.
   * In particular, never free highres_bake_mesh from inside their scope. */
  struct ReferenceExitCleanup {
    render::BakeReferenceCache &cache;
    bool retain;
    ~ReferenceExitCleanup() { if (!retain) cache.clear(); }
  };
  const Mesh &retained_mesh = reference.highres_bake_mesh ? *reference.highres_bake_mesh : level_mesh;
  const uint64_t reference_estimate =
      uint64_t(retained_mesh.verts_num) * 96 +
      uint64_t(retained_mesh.edges_num) * 48 +
      uint64_t(retained_mesh.faces_num) * 96 +
      uint64_t(retained_mesh.corners_num) * 128;
  uint64_t reference_budget = 512ULL * 1024 * 1024;
#ifdef _WIN32
  MEMORYSTATUSEX reference_memory{};
  reference_memory.dwLength = sizeof(reference_memory);
  if (GlobalMemoryStatusEx(&reference_memory)) {
    const uint64_t available = uint64_t(reference_memory.ullAvailPhys);
    const uint64_t reserve = 2ULL * 1024 * 1024 * 1024;
    reference_budget = std::min(reference_budget,
        available > reserve ? (available - reserve) / 8 : uint64_t(0));
  }
  else {
    reference_budget = 0;
  }
#endif
  const bool detached_reference = ccg == nullptr;
  /* No output is written yet; the valid detached reference can still
   * service sequential rasterization when fusion exceeds its budget. */
  if (detached_reference && reference_estimate > reference_budget) {
    return refuse("detached_reference_budget");
  }
  const bool retain_reference = detached_reference || (selected_tile >= 0 &&
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UDIM_REFERENCE_REUSE_V04", false) &&
      reference_estimate <= reference_budget);
  ReferenceExitCleanup reference_exit_cleanup{reference, retain_reference};
  if (selected_tile >= 0 && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UDIM_REFERENCE_REUSE_V04", false)) {
    std::fprintf(stderr, "[TITAN_UDIM_REFERENCE] retain=%d estimate=%llu budget=%llu\n",
                 int(retain_reference), static_cast<unsigned long long>(reference_estimate),
                 static_cast<unsigned long long>(reference_budget));
  }
  const BakeSampledSurface &samples = shared_samples;
  for (auto &pass : group) {
    if (!sampled_surface_valid(samples, pass.type)) {
      /* ReferenceExitCleanup clears after local destructors. */
      return FusionPairStatus::Failed;
    }
  }
  const Mesh &raster_mesh = reference.highres_bake_mesh ? *reference.highres_bake_mesh : level_mesh;
  GridCoordRasterView raster_coords(reference.corner_grid_coords.as_span());
  if ((reference.highres_bake_mesh || geometry.level != 0) &&
      !bake_reference_raster_view_checked(reference, raster_mesh, raster_coords))
  {
    /* ReferenceExitCleanup clears after local destructors. */
    return FusionPairStatus::Failed;
  }
  for (int i = 0; i < count; ++i) { results[i].highres_bake_mesh = reference.highres_bake_mesh; }
  {
    /* Own exactly one mesh view and tangent array through the raster join. */
    BakeStageTimer timer("fusion_pair_raster");
    const bool reuse_requested = selected_tile >= 0 &&
        bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UDIM_REFERENCE_REUSE_V04", false) &&
        bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UDIM_ARRAY_REUSE_V04", false);
    /* Conservative estimate of retained mesh views and tangent payload,
     * not a measurement of total process or mesh memory. */
    const uint64_t cache_estimate = uint64_t(raster_mesh.corners_num) * 96 +
        uint64_t(raster_mesh.verts_num) * 64 +
        uint64_t(raster_mesh.faces_num) * 64;
    uint64_t cache_budget = 256ULL * 1024 * 1024;
#ifdef _WIN32
    MEMORYSTATUSEX cache_memory{};
    cache_memory.dwLength = sizeof(cache_memory);
    if (GlobalMemoryStatusEx(&cache_memory)) {
      const uint64_t available = uint64_t(cache_memory.ullAvailPhys);
      const uint64_t reserve = 2ULL * 1024 * 1024 * 1024;
      cache_budget = std::min(cache_budget, available > reserve ? (available - reserve) / 8 : uint64_t(0));
    }
    else {
      cache_budget = 0;
    }
#endif
    /* Both retained payloads share the reference allowance; do not
     * independently spend the same available RAM twice. */
    const bool reuse_arrays = reuse_requested && retain_reference &&
        cache_estimate <= cache_budget &&
        cache_estimate <= reference_budget - reference_estimate;
    if (reuse_requested && !reuse_arrays) {
      std::fprintf(stderr, "[TITAN_UDIM_ARRAYS] budget_refused=1 estimate=%llu budget=%llu\n",
                   static_cast<unsigned long long>(cache_estimate),
                   static_cast<unsigned long long>(cache_budget));
    }
    const bool hit = reuse_arrays && reference.mesh_arrays &&
        reference.arrays_mesh == &raster_mesh &&
        reference.arrays_need_tangents == group_needs_tangent &&
        (!group_needs_tangent || reference.uv_tangents.size() == raster_mesh.corners_num);
    if (!hit) {
      reference.mesh_arrays.reset();
      reference.arrays_mesh = nullptr;
      reference.uv_tangents = {};
      reference.mesh_arrays = std::make_unique<MeshArrays>(raster_mesh, group_needs_tangent);
      reference.arrays_mesh = &raster_mesh;
      reference.arrays_need_tangents = group_needs_tangent;
      if (group_needs_tangent) {
        reference.uv_tangents = calc_uv_tangents(*reference.mesh_arrays);
      }
    }
    /* Destroy non-admitted arrays after raster locals unwind, before the next tile. */
    struct ArrayRetentionGuard {
      render::BakeReferenceCache &cache;
      bool retain;
      ~ArrayRetentionGuard() {
        if (!retain) {
          cache.mesh_arrays.reset();
          cache.arrays_mesh = nullptr;
          cache.arrays_need_tangents = false;
          cache.uv_tangents = {};
        }
      }
    } array_retention_guard{reference, reuse_arrays};
    const MeshArrays &arrays = *reference.mesh_arrays;
    const Array<float4> &tangents = reference.uv_tangents;
    if (arrays.uv_map.size() != raster_mesh.corners_num ||
        arrays.material_indices.size() != raster_mesh.faces_num ||
        arrays.sharp_faces.size() != raster_mesh.faces_num ||
        (group_needs_tangent && tangents.size() != raster_mesh.corners_num))
    {
      return FusionPairStatus::Failed;
    }
    if (reuse_arrays) {
      std::fprintf(stderr, "[TITAN_UDIM_ARRAYS] tile=%d hit=%d\n", selected_tile, int(hit));
    }
    const int64_t quads = reference.highres_bake_mesh ? raster_mesh.faces_num :
                          (geometry.level == 0 ? level_mesh.corners_num : level_mesh.faces_num);
    const bool compact = (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_COMPACT_OWNER_V01", true) ||
                          bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_ADAPTIVE_V03", false)) &&
                         QualityPixelOwners::compact_admitted(quads);
    if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_ADAPTIVE_V03", false)) {
      std::fprintf(stderr, "[FUSION06_OWNER] compact=%d pixels=%lld bytes=%llu\n",
                   int(compact), static_cast<long long>(pixels),
                   static_cast<unsigned long long>(uint64_t(pixels) *
                                                   (compact ? sizeof(uint32_t) : sizeof(uint64_t))));
    }
    int owner_band_height = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_WIDE_BANDS_FIX04", false) ? 128 : 32;
    if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_ADAPTIVE_BANDS_FIX04", true)) {
      /* Bound per-worker scratch and retain enough bands for load balancing.
       * The existing admission gate still checks the actual allocation size. */
      const int width = outputs[0]->ibuf->x;
      const int height = outputs[0]->ibuf->y;
      const int64_t row_bytes = int64_t(width) *
          ((compact ? sizeof(uint32_t) : sizeof(uint64_t)) +
           (scalar_index >= 0 ? sizeof(float) + sizeof(uint16_t) + sizeof(char) : 0));
      const int64_t target_rows = (4 * 1024 * 1024) / std::max<int64_t>(1, row_bytes);
      owner_band_height = 32;
      while (owner_band_height < 128 &&
             int64_t(owner_band_height) * 2 <= target_rows &&
             int64_t(owner_band_height) * 2 * 24 <= height)
      {
        owner_band_height *= 2;
      }
    }
    Vector<Vector<int>> owner_bands;
    Vector<int> owner_face_indices;
    const bool prefilter_owner_faces = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_PREFILTER_FIX04", true) &&
        bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_REGIONAL_OWNER_V03", true);
    const auto index_start = std::chrono::steady_clock::now();
    if (prefilter_owner_faces) {
      for (const int face : arrays.faces.index_range()) {
        if (bake_face_image(a, arrays, face) == images[0]) {
          owner_face_indices.append(face);
        }
      }
    }
    const bool regional_owner = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_REGIONAL_OWNER_V03", true) &&
        build_regional_face_index(arrays, prefilter_owner_faces ? &owner_face_indices : nullptr, outputs[0]->uv_offset,
                                  outputs[0]->ibuf->y, owner_band_height,
                                  4 * 1024 * 1024, owner_bands);
    if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_PROFILE_FIX04", false)) {
      int64_t entries = 0;
      for (const auto &band : owner_bands) { entries += band.size(); }
      const double ms = std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - index_start).count();
      std::fprintf(stderr, "[FUSION06_FIX04_INDEX] ms=%.3f entries=%lld band_height=%d prefilter=%d\n",
                   ms, static_cast<long long>(entries), owner_band_height, int(prefilter_owner_faces));
    }
    constexpr int max_owner_workers = 6;
    QualityPixelOwners band_owners[max_owner_workers];
    ExtraBuffers scalar_bands[max_owner_workers];
    int owner_workers = regional_owner ? int(std::min<int64_t>(owner_bands.size(),
        (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_PARALLEL_OWNER_V03", true) &&
         !bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SERIAL_RASTER_FIX02", false)) ? max_owner_workers : 1)) : 0;
    const bool regional_scalar = regional_owner && scalar_index >= 0 &&
        bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_REGIONAL_SCALAR_V03", true);
    const uint64_t band_pixels = uint64_t(outputs[0]->ibuf->x) *
        std::min(owner_band_height, outputs[0]->ibuf->y);
    const uint64_t owner_stride = compact ? sizeof(uint32_t) : sizeof(uint64_t);
    const char *total_limit = std::getenv("BLENDER_MULTIRES_BAKE_FUSION_TOTAL_MIB");
    uint64_t total_budget = total_limit ? stage_output_budget(total_limit) : 512ULL * 1024 * 1024;
#ifdef _WIN32
    MEMORYSTATUSEX memory = {};
    memory.dwLength = sizeof(memory);
    if (!GlobalMemoryStatusEx(&memory)) {
      return refuse("available_ram_unknown");
    }
    constexpr uint64_t reserve = 2ULL * 1024 * 1024 * 1024;
    const uint64_t available = uint64_t(memory.ullAvailPhys);
    const uint64_t adaptive = available > reserve ? (available - reserve) / 4 : 0;
    total_budget = std::min(total_budget, adaptive);
#endif
    if (deferred_scalar) {
      uint64_t retained = 0;
      for (const BakedImBuf &item : deferred_scalar->baked_ibufs) {
        const uint64_t bytes = extra_buffer_bytes(item.extra_buffers);
        if (bytes > total_budget - retained) { return refuse("udim_live_retained_budget"); }
        retained += bytes;
      }
      total_budget -= retained;
    }
    const auto estimate = [&](const int workers, uint64_t &incremental, uint64_t &scratch) {
      const uint64_t owner_pixels = regional_owner ? band_pixels * uint64_t(workers) :
                                                    uint64_t(pixels);
      const uint64_t scalar_pixels = regional_scalar ? owner_pixels : uint64_t(pixels);
      incremental = uint64_t(pixels) * base_stride + scalar_pixels * scalar_stride;
      scratch = incremental + uint64_t(pixels) * sizeof(char) + owner_pixels * owner_stride;
    };
    uint64_t incremental_bytes = 0, scratch_bytes = 0;
    estimate(owner_workers, incremental_bytes, scratch_bytes);
    const int requested_workers = owner_workers;
    if (regional_owner && bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_ADAPTIVE_WORKERS_V03", false)) {
      while (owner_workers > 1 &&
             (incremental_bytes > budget || scratch_bytes > total_budget)) {
        --owner_workers;
        estimate(owner_workers, incremental_bytes, scratch_bytes);
      }
    }
    if (incremental_bytes > budget) { return refuse("effective_mask_budget"); }
    if (scratch_bytes > total_budget) { return refuse("total_scratch_budget"); }
    std::fprintf(stderr, "[FUSION06_WORKERS] requested=%d admitted=%d scratch=%llu\n",
                 requested_workers, owner_workers, static_cast<unsigned long long>(scratch_bytes));
    std::fprintf(stderr, "[FUSION06_SCALAR_MEMORY] regional=%d bytes=%llu\n",
                 int(regional_scalar), static_cast<unsigned long long>(
                     (regional_scalar ? band_pixels * uint64_t(owner_workers) : uint64_t(pixels)) *
                     scalar_stride));
    std::fprintf(stderr, "[FUSION05_MEMORY] consumers=%d scratch_estimate=%llu budget=%llu scalar=%d\n",
                 count, static_cast<unsigned long long>(scratch_bytes),
                 static_cast<unsigned long long>(total_budget), int(scalar_index >= 0));
    for (int i = 0; i < count; ++i) {
      BakedImBuf *out = outputs[i];
      out->extra_buffers.mask_buffer.reinitialize(pixels);
      out->extra_buffers.mask_buffer.fill(FILTER_MASK_NULL);
    }
    if (regional_owner) {
      for (int w = 0; w < owner_workers; ++w) {
        band_owners[w].initialize(int64_t(outputs[0]->ibuf->x) *
                                    std::min(owner_band_height, outputs[0]->ibuf->y), compact);
      }
    }
    else {
      outputs[0]->extra_buffers.quality_pixel_owner.initialize(pixels, compact, false);
    }
    std::unique_ptr<MultiresBaker> bakers[capacity];
    RasterizeTile tiles[capacity];
    CoverageLockPool locks;
    RasterizeTile &primary = tiles[0];
    for (int i = 0; i < count; ++i) {
      auto &out = *outputs[i];
      bakers[i] = create_baker(group[i], samples, *out.ibuf, out.extra_buffers);
      if (!bakers[i] || !bakers[i]->supports_quality_supersampling() ||
          (bakers[i]->supports_quality_coverage() != (i == scalar_index)) ||
          !out.ibuf->float_data_for_write()) {
        return refuse("baker_or_storage");
      }
      tiles[i].ibuf = out.ibuf;
      tiles[i].extra_buffers = &out.extra_buffers;
      tiles[i].uv_offset = out.uv_offset;
      if (i == scalar_index) {
        if (!regional_scalar) {
        out.extra_buffers.displacement_coverage_mask.reinitialize(pixels);
        out.extra_buffers.displacement_coverage_mask.fill(0);
        out.extra_buffers.displacement_center_buffer.reinitialize(pixels);
        out.extra_buffers.displacement_center_buffer.fill(0);
        out.extra_buffers.displacement_center_valid.reinitialize(pixels);
        out.extra_buffers.displacement_center_valid.fill(0);
        }
        tiles[i].coverage_locks = &locks;
      }
      else if (i) {
        const int follower = primary.fusion_follower_count++;
        primary.fusion_followers[follower] = bakers[i].get();
        primary.fusion_follower_tiles[follower] = &tiles[i];
      }
    }

    if (regional_scalar) {
      const int64_t band_pixels = int64_t(outputs[0]->ibuf->x) *
                                  std::min(owner_band_height, outputs[0]->ibuf->y);
      for (int w = 0; w < owner_workers; ++w) {
        scalar_bands[w].displacement_coverage_mask.reinitialize(band_pixels);
        scalar_bands[w].displacement_center_buffer.reinitialize(band_pixels);
        scalar_bands[w].displacement_center_valid.reinitialize(band_pixels);
      }
    }
    primary.coverage_locks = &locks;
    primary.cull_disjoint_uv = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_UV_CULL_V01", false);
    /* Invocation-local immutable triangle packets. Capture is only enabled
     * for the primary path when scalar shares its geometry or is absent. */
    Vector<Vector<RasterizeTriangle>> prepared_faces;
    const uint64_t packet_budget = std::min<uint64_t>(
        16ULL * 1024 * 1024, total_budget - scratch_bytes);
    /* Include vector growth headroom and per-face container storage. */
    const uint64_t packet_estimate = uint64_t(raster_mesh.corners_num) *
        (4 * sizeof(RasterizeTriangle) + 2 * sizeof(Vector<RasterizeTriangle>));
    bool prepare_packets = regional_owner &&
        bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_PREPARED_TRIANGLES_FIX04", true) &&
        (scalar_index < 0 ||
         (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SHARED_QUAD_FIX04", true) &&
          tiles[0].cull_disjoint_uv == tiles[scalar_index].cull_disjoint_uv)) &&
        packet_estimate <= packet_budget;
    uint64_t packet_count = 0;
    const auto packet_start = std::chrono::steady_clock::now();
    if (prepare_packets) {
      for (const int face : arrays.faces.index_range()) {
        prepared_faces.append(Vector<RasterizeTriangle>());
        if (bake_face_image(a, arrays, face) != images[0]) { continue; }
        RasterizeTile capture = tiles[0];
        capture.prepared_triangles = &prepared_faces.last();
        RasterizeResult unused;
        if (!reference.highres_bake_mesh && geometry.level == 0) {
          rasterize_base_face(*bakers[0], capture, arrays, tangents.as_span(), face, unused);
        }
        else {
          rasterize_subdivided_face(*bakers[0], capture, arrays,
              raster_coords, tangents.as_span(), face, unused);
        }
        packet_count += prepared_faces.last().size();
      }
    }
    if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_PREPARED_TRIANGLES_FIX04", true)) {
      const double packet_ms = std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - packet_start).count();
      std::fprintf(stderr,
                   "[FUSION06_FIX04_PACKETS] admitted=%d triangles=%llu estimate=%llu budget=%llu ms=%.3f\n",
                   int(prepare_packets), static_cast<unsigned long long>(packet_count),
                   static_cast<unsigned long long>(packet_estimate),
                   static_cast<unsigned long long>(packet_budget), packet_ms);
    }
    /* Initialize all consumers, then validate writable and non-aliased
     * storage before the first destructive tile clear. */
    for (int i = 0; i < count; ++i) {
      initialize_images(group[i]);
    }
    for (int i = 0; i < count; ++i) {
      tiles[i].fusion_pixels = outputs[i]->ibuf->float_data_for_write();
      if (!tiles[i].fusion_pixels) {
        /* ReferenceExitCleanup clears after local destructors. */
        return FusionPairStatus::Failed;
      }
      for (int j = 0; j < i; ++j) {
        if (tiles[i].fusion_pixels == tiles[j].fusion_pixels) {
          /* ReferenceExitCleanup clears after local destructors. */
          return FusionPairStatus::Failed;
        }
      }
    }
    /* No native fallback after this boundary. */
    for (int i = 0; i < count; ++i) {
      clear_bake_tile(*outputs[i]->ibuf, group[i].type);
    }
    const auto raster_face = [&](const int64_t face, RasterizeResult &local, const int y0, const int y1, QualityPixelOwners *owner, ExtraBuffers *scalar) {
          RasterizeTile clipped[RasterizeTile::fusion_max_consumers];
          for (int i = 0; i < count; ++i) {
            clipped[i] = tiles[i];
            clipped[i].region_y_begin = y0;
            clipped[i].region_y_end = y1;
          }
          if (regional_owner) {
            if (titan_cached_exclusive_lock_fix04()) {
              for (int i = 0; i < count; ++i) { clipped[i].exclusive_region = true; }
            }
            clipped[0].regional_owner = owner;
            clipped[0].regional_owner_offset = int64_t(y0) * outputs[0]->ibuf->x;
          }
          if (scalar) {
            clipped[scalar_index].regional_scalar = scalar;
            clipped[scalar_index].regional_scalar_offset = int64_t(y0) * outputs[0]->ibuf->x;
          }
          int follower = 0;
          for (int i = 1; i < count; ++i) {
            if (i != scalar_index) {
              clipped[0].fusion_follower_tiles[follower++] = &clipped[i];
            }
          }
          if (scalar_index >= 0 && titan_cached_shared_quad_fix04() &&
              clipped[0].cull_disjoint_uv == clipped[scalar_index].cull_disjoint_uv) {
            clipped[0].shared_scalar_baker = bakers[scalar_index].get();
            clipped[0].shared_scalar_tile = &clipped[scalar_index];
          }
          else if (scalar_index >= 0) {
            if (!reference.highres_bake_mesh && geometry.level == 0) {
              rasterize_base_face(*bakers[scalar_index], clipped[scalar_index], arrays,
                                  tangents.as_span(), face, local);
            }
            else {
              rasterize_subdivided_face(*bakers[scalar_index], clipped[scalar_index], arrays,
                  raster_coords, tangents.as_span(), face, local);
            }
          }
          if (prepare_packets) {
            for (const RasterizeTriangle &triangle : prepared_faces[face]) {
              if (clipped[0].shared_scalar_baker) {
                rasterize_triangle(*clipped[0].shared_scalar_baker,
                                   *clipped[0].shared_scalar_tile, triangle, local);
              }
              rasterize_triangle(*bakers[0], clipped[0], triangle, local);
            }
          }
          else if (!reference.highres_bake_mesh && geometry.level == 0) {
            rasterize_base_face(*bakers[0], clipped[0], arrays, tangents.as_span(), face, local);
          }
          else {
            rasterize_subdivided_face(*bakers[0], clipped[0], arrays,
                raster_coords, tangents.as_span(), face, local);
          }
        };
    const auto fix04_raster_start = std::chrono::steady_clock::now();
    if (regional_owner) {
      RasterizeResult worker_results[max_owner_workers];
      const bool dynamic_bands = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_DYNAMIC_BANDS_FIX04", true);
      std::atomic<int64_t> next_band{0};
      threading::parallel_for(IndexRange(owner_workers), 1, [&](const IndexRange range) {
        for (const int64_t w : range) {
          auto &owner = band_owners[w];
          auto &local = worker_results[w];
          for (int64_t b = dynamic_bands ? next_band.fetch_add(1, std::memory_order_relaxed) : w;
               b < owner_bands.size();
               b = dynamic_bands ? next_band.fetch_add(1, std::memory_order_relaxed) : b + owner_workers) {
            if (multiresbake_test_break(a)) { break; }
            auto &faces = owner_bands[b];
            /* The index is already ascending when built from the full mesh or
             * the ascending prefiltered face list. */
            owner.initialize(int64_t(outputs[0]->ibuf->x) *
                               std::min(owner_band_height, outputs[0]->ibuf->y), compact, true);
            const int y0 = int(b * owner_band_height);
            const int y1 = std::min(y0 + owner_band_height, outputs[0]->ibuf->y);
            ExtraBuffers *scalar = regional_scalar ? &scalar_bands[w] : nullptr;
            if (scalar) {
              scalar->displacement_coverage_mask.fill(0);
              scalar->displacement_center_buffer.fill(0);
              scalar->displacement_center_valid.fill(0);
            }
            for (const int face : faces) {
              if (multiresbake_test_break(a)) { break; }
              if (prefilter_owner_faces || bake_face_image(a, arrays, face) == images[0]) {
                raster_face(face, local, y0, y1, &owner, scalar);
              }
            }
            if (scalar && !multiresbake_test_break(a)) {
              RasterizeTile clipped = tiles[scalar_index];
              clipped.region_y_begin = y0;
              clipped.region_y_end = y1;
              clipped.regional_scalar = scalar;
              clipped.regional_scalar_offset = int64_t(y0) * outputs[0]->ibuf->x;
              finalize_displacement_coverage(*bakers[scalar_index], clipped);
            }
          }
        }
        if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_VERIFY_BATCH_FIX04", false)) {
          fusion_verify_worker_batch_fix04().flush();
        }
      });
      if (multiresbake_test_break(a)) {
        /* Workers have joined; invalidate the reference before returning. */
        /* ReferenceExitCleanup clears after local destructors. */
        return FusionPairStatus::Failed;
      }
      uint64_t owner_bytes = 0;
      for (int w = 0; w < owner_workers; ++w) {
        results[0].height_min = std::min(results[0].height_min, worker_results[w].height_min);
        results[0].height_max = std::max(results[0].height_max, worker_results[w].height_max);
        owner_bytes += band_owners[w].bytes();
      }
      std::fprintf(stderr, "[FUSION06_REGIONAL_OWNER] bands=%lld workers=%d bytes=%llu\n",
                   static_cast<long long>(owner_bands.size()), owner_workers,
                   static_cast<unsigned long long>(owner_bytes));
    }
    else {
      rasterize_image_faces(a, arrays, *images[0], nullptr, results[0],
          [&](const int64_t face, RasterizeResult &local, const int y0, const int y1) {
            raster_face(face, local, y0, y1, nullptr, nullptr);
          }, &primary);
    }
    if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_PROFILE_FIX04", false)) {
      const double ms = std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - fix04_raster_start).count();
      std::fprintf(stderr, "[FUSION06_FIX04_PHASE] raster_ms=%.3f consumers=%d regional=%d scalar=%d\\n",
                   ms, count, int(regional_owner), int(scalar_index >= 0));
    }
    if (scalar_index >= 0) {
      results[scalar_index].height_min = results[0].height_min;
      results[scalar_index].height_max = results[0].height_max;
      if (!regional_scalar) {
        finalize_displacement_coverage(*bakers[scalar_index], tiles[scalar_index]);
      }
      auto &scratch = outputs[scalar_index]->extra_buffers;
      scratch.displacement_coverage_mask = {};
      scratch.displacement_center_buffer = {};
      scratch.displacement_center_valid = {};
    }
  }
  outputs[0]->extra_buffers.quality_pixel_owner = {};
  if (multiresbake_test_break(a)) return FusionPairStatus::Failed;
  /* Retained geometry includes grid mappings, not just the reference mesh.
   * ArrayRetentionGuard already manages the raster-only views. */
  if (!retain_reference) reference.clear_arrays();
  if (selected_tile < 0) {
    for (int i = 0; i < count; ++i) {
      group[i].cleared_images->add(images[i]);
    }
  }
  {
    BakeStageTimer timer("fusion_group_finish");
    for (int i = 0; i < count; ++i) {
      if (deferred_scalar && i == scalar_index) {
        deferred_scalar->height_min = std::min(deferred_scalar->height_min, results[i].height_min);
        deferred_scalar->height_max = std::max(deferred_scalar->height_max, results[i].height_max);
        deferred_scalar->baked_ibufs.append(std::move(*outputs[i]));
        outputs[i]->ibuf = nullptr;
        continue;
      }
      if (multiresbake_test_break(group[i]) ||
          !finish_images(group[i], raster_mesh, results[i]) ||
          multiresbake_test_break(group[i])) {
        /* Earlier group outputs may have committed; never signal a retry. */
        /* ReferenceExitCleanup clears after local destructors. */
        return FusionPairStatus::Failed;
      }
      outputs[i]->extra_buffers = {};
      if (group[i].do_update) { *group[i].do_update = true; }
    }
  }
  /* ReferenceExitCleanup clears after local destructors. */
  std::fprintf(stderr, "[FUSION05_GROUP] route=fused consumers=%d traversals=1 pixels=%lld owner_arrays=1\n",
               count, static_cast<long long>(pixels));
  return FusionPairStatus::Done;
}

/* Internal synchronous batch boundary. Callers must hold the same immutable
 * source mesh/modifier snapshot and exclusive output images for the entire
 * call. Pointer equality here is admission, not a persistent cache key. */
static bool bake_passes_impl(MutableSpan<MultiresBakeRender> passes,
                             MultiresBakePrepared *prepare_only)
{
  using namespace blender::render;
  if (passes.is_empty() || passes.size() > 8) {
    return false;
  }
  MultiresBakeRender &first = passes[0];
  if (!first.base_mesh || !first.multires_modifier ||
      first.multires_modifier->lvl < 0 ||
      first.multires_modifier->totlvl < first.multires_modifier->lvl ||
      first.multires_modifier->totlvl > 13)
  {
    return false;
  }

  if (!RE_multires_bake_source_supported(*first.multires_modifier) ||
      (prepare_only && bke::multires_layers::correction_stage_present(*first.multires_modifier)))
  {
    return false;
  }

  const bool live_shrinkwrap = first.multires_modifier->sculpt_shrinkwrap_enabled &&
      first.multires_modifier->sculpt_shrinkwrap_target &&
      first.multires_modifier->sculpt_shrinkwrap_strength > 0.0f;
  if (live_shrinkwrap != (first.shrinkwrap_modifier != nullptr) ||
      (live_shrinkwrap && (!first.shrinkwrap_depsgraph || !first.shrinkwrap_object)))
  {
    return false;
  }

  Set<Image *> batch_images;
  bool displacement_only = true;
  for (const MultiresBakeRender &pass : passes) {
    if (pass.base_mesh != first.base_mesh ||
        pass.multires_modifier != first.multires_modifier ||
        pass.shrinkwrap_modifier != first.shrinkwrap_modifier ||
        pass.shrinkwrap_depsgraph != first.shrinkwrap_depsgraph ||
        pass.shrinkwrap_object != first.shrinkwrap_object ||
        !ELEM(pass.type, R_BAKE_NORMALS, R_BAKE_DISPLACEMENT, R_BAKE_VECTOR_DISPLACEMENT) ||
        multiresbake_test_break(pass))
    {
      return false;
    }
    for (int col = 0; col < 4; ++col) {
      for (int row = 0; row < 4; ++row) {
        const float value = pass.texture_mapping_matrix[col][row];
        if (!std::isfinite(value) || value != first.texture_mapping_matrix[col][row]) {
          return false;
        }
      }
    }
    displacement_only &= pass.type != R_BAKE_NORMALS;
    /* Multiple material slots may target one image within a pass, but two
     * passes must not overwrite the same output in this batch. */
    Set<Image *> pass_images;
    for (Image *image : pass.ob_image) {
      if (image) {
        pass_images.add(image);
      }
    }
    if (passes.size() > 1 && pass_images.is_empty()) {
      return false;
    }
    for (Image *image : pass_images) {
      if (batch_images.contains(image)) {
        return false;
      }
      batch_images.add(image);
    }
  }

  BakeGeometrySettings geometry{first.multires_modifier->lvl, first.multires_modifier->totlvl, {}};
  BKE_multires_subdiv_settings_init(&geometry.subdivision, first.multires_modifier);

  BakeStageTimer total_timer("multires_total");
  /* Match the modifier's L0 composition, but never write into the original
   * cage or merge a visible layer into native MDisps. Both CCG and the
   * bake-level reference must use the same composed cage. */
  const auto free_mesh = [](Mesh *mesh) { BKE_id_free(nullptr, mesh); };
  std::unique_ptr<Mesh, decltype(free_mesh)> owned_cage(nullptr, free_mesh);
  Mesh *source_cage = first.base_mesh;
  for (const MultiresSculptLayer &layer : first.multires_modifier->sculpt_layers) {
    if ((layer.base_deltas || layer.base_verts_num != 0) &&
        bke::multires_layers::is_effective(layer))
    {
      BakeStageTimer timer("compose_l0_cage");
      owned_cage.reset(BKE_mesh_copy_for_eval(*first.base_mesh));
      if (!owned_cage ||
          !bke::multires_layers::base_deltas_apply(
              *first.multires_modifier, owned_cage->vert_positions_for_write()))
      {
        return false;
      }
      owned_cage->tag_positions_changed();
      source_cage = owned_cage.get();
      break;
    }
  }

  std::unique_ptr<SubdivCCG> subdiv_ccg;
  {
    BakeStageTimer timer("ccg_create");
    subdiv_ccg = create_subdiv_ccg(*source_cage, *first.multires_modifier, first.texture_mapping_matrix,
                                   live_shrinkwrap);
  }
  if (!subdiv_ccg) {
    return false;
  }
  /* The synchronous context owns the graph throughout projection. Raster
   * workers are launched only after this call returns; they read geometry. */
  if (live_shrinkwrap) {
    BakeStageTimer timer("shrinkwrap_high");
    if (!bke::multires_layers::shrinkwrap_ccg(
            first.shrinkwrap_depsgraph, *first.shrinkwrap_object, *first.shrinkwrap_modifier,
            *source_cage, *subdiv_ccg, true))
    {
      return false;
    }
    BKE_subdiv_ccg_average_grids(*subdiv_ccg, false);
    BKE_subdiv_ccg_recalc_normals(*subdiv_ccg, false);
    subdiv_ccg->masks = {};
  }
  /* Native CCG construction stitches positions as part of normal
   * calculation. Only retire normals after construction, and only if
   * no pass in the batch needs them. */
  const bool release_normals = displacement_only &&
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_RELEASE_HIGH_NORMALS_VSE03", false);
  const uint64_t built_normal_bytes = uint64_t(subdiv_ccg->normals.size()) * sizeof(float3);
  if (release_normals) {
    subdiv_ccg->normals = {};
  }
  if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_MEMORY_TRACE_VSE03", false)) {
    std::fprintf(stderr,
                 "[VSE03_BAKE_CCG] positions=%lld normals=%lld positions_bytes=%llu "
                 "normals_bytes=%llu built_normal_bytes=%llu release_normals=%d authority=0\n",
                 static_cast<long long>(subdiv_ccg->positions.size()),
                 static_cast<long long>(subdiv_ccg->normals.size()),
                 static_cast<unsigned long long>(subdiv_ccg->positions.size()) * sizeof(float3),
                 static_cast<unsigned long long>(subdiv_ccg->normals.size()) * sizeof(float3),
                 static_cast<unsigned long long>(built_normal_bytes), int(release_normals));
  }

  Mesh *bake_level_mesh = source_cage;
  if (first.multires_modifier->lvl != 0) {
    BakeStageTimer timer("bake_level_mesh");
    bake_level_mesh = create_bake_level_mesh(*source_cage, *first.multires_modifier, first.texture_mapping_matrix, first,
                                             subdiv_ccg->subdiv);
    if (!bake_level_mesh || bake_level_mesh == source_cage) {
      return false;
    }
  }
  else if (live_shrinkwrap) {
    BakeStageTimer timer("shrinkwrap_l0_reference");
    std::unique_ptr<Mesh, decltype(free_mesh)> projected(BKE_mesh_copy_for_eval(*source_cage), free_mesh);
    if (!projected ||
        !bke::multires_layers::shrinkwrap_mesh(
            first.shrinkwrap_depsgraph, *first.shrinkwrap_object,
            *first.shrinkwrap_modifier, *projected))
    {
      return false;
    }
    bake_level_mesh = projected.release();
  }
  /* FIX09-C: after CCG evaluation, retain only the raster-level mesh.
   * AttributeStorage uses owned, reference-counted COW buffers; no legacy
   * MDisps or grid mask CustomData, evaluator, material IDs or runtime
   * caches are copied from the original cage. */
  if (prepare_only && geometry.level == 0 && !owned_cage && !live_shrinkwrap) {
    Mesh *snapshot = BKE_mesh_new_nomain(source_cage->verts_num,
                                        source_cage->edges_num,
                                        source_cage->faces_num,
                                        source_cage->corners_num);
    if (!snapshot) {
      return false;
    }
    snapshot->attribute_storage.wrap() = source_cage->attribute_storage.wrap();
    snapshot->face_offsets_for_write().copy_from(source_cage->face_offsets());
    snapshot->uv_maps_active_set(source_cage->active_uv_map_name());
    bake_level_mesh = snapshot;
  }
  /* Destroy the shared temporary mesh even when a later pass refuses. */
  std::unique_ptr<Mesh, decltype(free_mesh)> owned_level_mesh(
      bake_level_mesh == source_cage ? nullptr : bake_level_mesh, free_mesh);
  /* Geometry is fully sampled; subsequent reference traversal uses only
   * the retained topology refiner. Retire the borrowed layer/texture binding
   * early in the opt-in candidate, never before low-level evaluation. */
  if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_DETACH_EVALUATOR_V01", false)) {
    if (!subdiv_ccg->subdiv) {
      return false;
    }
    subdiv::displacement_detach(subdiv_ccg->subdiv);
  }

  if (prepare_only) {
    if (!owned_level_mesh && !owned_cage) return false;
    /* Transfer the mesh before the references so a refused preparation also
     * destroys all borrowed raster views before their backing mesh. */
    prepare_only->level_mesh.reset(owned_level_mesh ? owned_level_mesh.release() :
                                                      owned_cage.release());
    const auto mesh_charge = [](const Mesh &mesh) -> uint64_t {
      return uint64_t(mesh.verts_num) * 96 + uint64_t(mesh.edges_num) * 48 +
             uint64_t(mesh.faces_num) * 96 + uint64_t(mesh.corners_num) * 128;
    };
    uint64_t budget = 512ULL * 1024 * 1024;
    uint64_t charge = 0;
    if (passes.size() > 1) {
      /* Bound both reference classes before allocating either. This remains
       * a conservative estimated retained-memory gate, not a reservation. */
      const char *limit = std::getenv("BLENDER_MULTIRES_BAKE_DETACHED_GEOMETRY_MIB");
      if (limit) budget = stage_output_budget(limit);
#ifdef _WIN32
      MEMORYSTATUSEX memory{};
      memory.dwLength = sizeof(memory);
      if (!GlobalMemoryStatusEx(&memory)) return false;
      const uint64_t available = uint64_t(memory.ullAvailPhys);
      const uint64_t reserve = 2ULL * 1024 * 1024 * 1024;
      budget = std::min(budget, available > reserve ? (available - reserve) / 8 : uint64_t(0));
#endif
      charge = mesh_charge(*bake_level_mesh);
      const auto add_estimate = [&](uint64_t units, uint64_t stride) {
        if (charge > budget || units > (budget - charge) / stride) return false;
        charge += units * stride;
        return true;
      };
      if (!add_estimate(uint64_t(subdiv_ccg->positions.size()), sizeof(float3)) ||
          !add_estimate(uint64_t(subdiv_ccg->normals.size()), sizeof(float3))) return false;
      bool needs_high = false, needs_low = false;
      for (const MultiresBakeRender &pass : passes) {
        if (bake_uses_highres_reference(pass, geometry)) needs_high = true;
        else needs_low = true;
      }
      const uint64_t retained_base = charge;
      if ((needs_low && !add_estimate(uint64_t(bake_level_mesh->corners_num), 128)) ||
          (needs_high && !add_estimate(uint64_t(subdiv_ccg->positions.size()), 1024))) {
        return false;
      }
      charge = retained_base;
    }
    const auto admit_reference = [&](const MultiresBakeRender &pass, BakeReferenceCache &cache) {
      if (!prepare_bake_reference(pass, geometry, *subdiv_ccg, *source_cage,
                                  *bake_level_mesh, cache) ||
          !cache.detached_ready(*bake_level_mesh, bake_uses_highres_reference(pass, geometry))) {
        return false;
      }
      if (passes.size() == 1) return true;
      const auto add_charge = [&](uint64_t bytes) {
        if (charge > budget || bytes > budget - charge) return false;
        charge += bytes;
        return true;
      };
      return (!cache.highres_bake_mesh || add_charge(mesh_charge(*cache.highres_bake_mesh))) &&
             add_charge(uint64_t(cache.corner_grid_coords.size()) * sizeof(GridCoord)) &&
             add_charge(uint64_t(cache.compact_grid_coords.legacy_coords.size()) * sizeof(GridCoord)) &&
             add_charge(uint64_t(cache.compact_grid_coords.corner_uvs.size()) * sizeof(float2)) &&
             add_charge(uint64_t(cache.compact_grid_coords.face_grid_indices.size()) * sizeof(int));
    };
    if (!admit_reference(first, prepare_only->reference) || multiresbake_test_break(first)) {
      return false;
    }
    for (const MultiresBakeRender &pass : passes) {
      if (bake_uses_highres_reference(pass, geometry) == prepare_only->reference.high_reference) {
        continue;
      }
      prepare_only->alternate_reference = std::make_unique<BakeReferenceCache>();
      if (!admit_reference(pass, *prepare_only->alternate_reference)) return false;
      break;
    }
    for (const MultiresBakeRender &pass : passes) {
      if (!sampled_surface_valid(sampled_surface_view(*subdiv_ccg), pass.type) ||
          multiresbake_test_break(pass)) return false;
    }
    prepare_only->pass_count = int(passes.size());
    for (int i = 0; i < passes.size(); ++i) {
      auto &contract = prepare_only->contracts[i];
      contract.type = passes[i].type;
      contract.space = passes[i].displacement_space;
      contract.low = passes[i].use_low_resolution_mesh;
      for (Image *image : passes[i].ob_image) {
        contract.images.append(image);
        contract.image_uids.append(image ? image->id.session_uid : 0);
      }
    }
    prepare_only->geometry = geometry;
    prepare_only->type = first.type;
    prepare_only->space = first.displacement_space;
    prepare_only->use_low_resolution_mesh = first.use_low_resolution_mesh;
    prepare_only->samples.take(*subdiv_ccg);
    subdiv_ccg.reset();
    /* Reference mapping is finished, no consumer needs grid displacement
     * or mask payloads on the private raster mesh. */
    CustomData_free_layers(&prepare_only->level_mesh->corner_data, CD_MDISPS);
    CustomData_free_layers(&prepare_only->level_mesh->corner_data, CD_GRID_PAINT_MASK);
    return true;
  }

  BakeReferenceCache reference;
  /* Strict ownership mode: the reference may span passes only if both the
   * composed cage and bake-level mesh are private to this synchronous batch.
   * Pointer/count identity alone cannot detect edits to caller-owned geometry.
   * This is an opt-in safety gate; the existing path remains available for A/B. */
  const bool strict_reference_ownership =
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_STRICT_REFERENCE_OWNER_FIX16", false);
  /* At level zero the private composed cage can itself be the raster-level
   * mesh. Requiring a second owner in that case incorrectly rejects reuse.
   * Both source and level identities must still be invocation-owned. */
  const bool private_reference_geometry = bool(owned_cage) &&
      (bool(owned_level_mesh) || bake_level_mesh == owned_cage.get());
  const bool reuse_reference = passes.size() > 1 &&
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_REUSE_REFERENCE_V01", false) &&
      (!strict_reference_ownership || private_reference_geometry);
  /* Retire the stitched high normals as soon as the last consumer has
   * returned, not before CCG construction or while any raster worker reads
   * them. Displacement-only batches already release them above. */
  int64_t last_normal_pass = -1;
  if (bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_RELEASE_HIGH_NORMALS_VSE03", false)) {
    for (const int64_t i : passes.index_range()) {
      if (passes[i].type == R_BAKE_NORMALS) {
        last_normal_pass = i;
      }
    }
  }
  /* FULL01: group fusion remains explicitly requested until numerical parity
   * is qualified; ordinary passes retain their existing shared preparation. */
  const bool adaptive_fusion = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_ADAPTIVE_V03", false);
  const bool fusion = adaptive_fusion || bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_FUSION_V01", false);
  /* Fusion consumers share the same reference within a synchronous raster join.
   * In strict mode, do not enter those paths with caller-owned geometry:
   * fall back to ordinary sequential passes instead. */
  /* GUI admission is experimental and requires synchronous main-thread
   * execution with private geometry. Background behavior is unchanged. */
  bool editor_requested = true;
  for (const MultiresBakeRender &pass : passes) {
    editor_requested = editor_requested && pass.synchronous_editor_fusion;
  }
  bool gui_sync = !G.background && BLI_thread_is_main() && !prepare_only &&
      (editor_requested || bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_GUI_FUSION_V01", false));
  for (const MultiresBakeRender &pass : passes) {
    gui_sync = gui_sync && !pass.stop && !pass.progress && !pass.do_update;
  }
  const bool gui_private = bool(owned_cage) &&
      (bool(owned_level_mesh) || bake_level_mesh == owned_cage.get());
  bool editor_contract = gui_sync && !live_shrinkwrap;
  for (const MultiresBakeRender &pass : passes) {
    editor_contract = editor_contract && pass.synchronous_editor_fusion;
  }
  const bool fusion_reference_admitted = G.background ?
      (!strict_reference_ownership || private_reference_geometry) :
      (gui_sync && (gui_private || (!strict_reference_ownership && editor_contract)));
  if (!G.background && editor_requested) {
    std::fprintf(stderr, "[TITAN_GUI_FUSION] admitted=%d sync=%d private=%d contract=%d strict=%d\n",
                 int(fusion_reference_admitted), int(gui_sync), int(gui_private),
                 int(editor_contract), int(strict_reference_ownership));
  }
  for (int64_t i = 0; i < passes.size(); ++i) {
    if (multiresbake_test_break(passes[i])) return false;
    if (fusion_reference_admitted &&
        (adaptive_fusion || bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_FUSION_V02", false)) && subdiv_ccg) {
      const int64_t limit = std::min<int64_t>(RasterizeTile::fusion_max_consumers, passes.size() - i);
      bool done = false;
      for (int64_t count = limit; count >= 2; --count) {
        const FusionPairStatus status = try_fusion_group(
            passes.slice(i, count), geometry, subdiv_ccg.get(), sampled_surface_view(*subdiv_ccg),
            source_cage, *bake_level_mesh, reference);
        if (status == FusionPairStatus::Failed) { return false; }
        if (status == FusionPairStatus::Done) {
          if (last_normal_pass >= i && last_normal_pass < i + count && i + count < passes.size()) {
            subdiv_ccg->normals = {};
          }
          i += count - 1;
          done = true;
          break;
        }
      }
      if (done) { continue; }
    }
    if (fusion_reference_admitted && fusion && subdiv_ccg && i + 1 < passes.size()) {
      const FusionPairStatus status = try_fusion_pair(
          passes[i], passes[i + 1], geometry, *subdiv_ccg, *source_cage,
          *bake_level_mesh, reference);
      if (status == FusionPairStatus::Failed) {
        return false;
      }
      if (status == FusionPairStatus::Done) {
        if (last_normal_pass >= i && last_normal_pass <= i + 1 &&
            i + 2 < passes.size()) {
          subdiv_ccg->normals = {};
        }
        ++i;
        continue;
      }
    }
    const bool last_pass = i + 1 == passes.size();
    const bool keep_reference = reuse_reference && !last_pass &&
        bake_uses_highres_reference(passes[i], geometry) ==
        bake_uses_highres_reference(passes[i + 1], geometry);
    if (!bake_prepared_pass(passes[i], geometry, subdiv_ccg, *source_cage, bake_level_mesh, reference,
                            keep_reference, last_pass)) {
      return false;
    }
    if (multiresbake_test_break(passes[i])) {
      /* A completed raster can still be cancelled before the next pass.
       * Do not leave a retained high-resolution reference alive on this exit. */
      reference.clear();
      return false;
    }
    if (!last_pass && i == last_normal_pass && subdiv_ccg) {
      BakeStageTimer timer("ccg_retire_last_normal");
      subdiv_ccg->normals = {};
    }
  }
  return true;
}

bool RE_multires_bake_passes(MutableSpan<MultiresBakeRender> passes)
{
  using namespace blender::render;
  const bool diagnostic = bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_VERIFY_BATCH_FIX04", false) &&
                          bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_SIMD_VERIFY_FIX04", false);
  if (diagnostic) {
    std::fprintf(stderr, "BSE FIX04 verify_session_begin\n");
  }
  const bool ok = bake_passes_impl(passes, nullptr);
  if (diagnostic) {
    fusion_verify_worker_batch_fix04().flush();
    std::fprintf(stderr, "BSE FIX04 verify_session_end status=%s\n", ok ? "ok" : "failed");
  }
  return ok;
}

MultiresBakePrepared *RE_multires_bake_prepare(MultiresBakeRender &bake)
{
  auto prepared = std::make_unique<MultiresBakePrepared>();
  if (!bake_passes_impl(MutableSpan<MultiresBakeRender>(&bake, 1), prepared.get())) {
    return nullptr;
  }
  return prepared.release();
}

MultiresBakePrepared *RE_multires_bake_prepare_group(MutableSpan<MultiresBakeRender> passes)
{
  if (passes.size() < 2 || passes.size() > 8) return nullptr;
  auto prepared = std::make_unique<MultiresBakePrepared>();
  if (!bake_passes_impl(passes, prepared.get())) return nullptr;
  return prepared.release();
}

bool RE_multires_bake_prepared(MultiresBakeRender &bake, MultiresBakePrepared &prepared)
{
  using render::multiresbake_test_break;
  if (prepared.pass_count != 1 || prepared.consumed || !prepared.level_mesh || bake.base_mesh || bake.multires_modifier ||
      bake.shrinkwrap_depsgraph || bake.shrinkwrap_object || bake.shrinkwrap_modifier ||
      bake.type != prepared.type || bake.displacement_space != prepared.space ||
      bake.use_low_resolution_mesh != prepared.use_low_resolution_mesh)
  {
    return false;
  }
  const auto &contract = prepared.contracts[0];
  if (!prepared.reference.detached_ready(*prepared.level_mesh,
                                         prepared.reference.high_reference) ||
      bake.ob_image.size() != contract.images.size() ||
      bake.ob_image.size() != contract.image_uids.size() || multiresbake_test_break(bake)) {
    return false;
  }
  for (int64_t slot = 0; slot < bake.ob_image.size(); ++slot) {
    Image *image = bake.ob_image[slot];
    if (image != contract.images[slot] ||
        (image && image->id.session_uid != contract.image_uids[slot])) return false;
  }
  prepared.consumed = true;
  const bool ok = raster_prepared_pass(bake, prepared.geometry, prepared.samples.view(),
                                      prepared.level_mesh.get(), prepared.reference,
                                      false, true, true, [&]() { prepared.samples.clear(); });
  prepared.clear_references();
  prepared.samples.clear();
  prepared.level_mesh.reset();
  return ok && !multiresbake_test_break(bake);
}

/* Validate all destination identities and both reference classes before
 * touching images. The caller owns output lifetime and rollback. */
bool RE_multires_bake_prepared_group(MutableSpan<MultiresBakeRender> passes,
                                     MultiresBakePrepared &prepared)
{
  using namespace blender::render;
  if (prepared.consumed || !prepared.level_mesh || passes.size() < 2 ||
      passes.size() > 8 || passes.size() != prepared.pass_count) {
    return false;
  }
  Set<Image *> images;
  for (int i = 0; i < passes.size(); ++i) {
    const MultiresBakeRender &pass = passes[i];
    const auto &contract = prepared.contracts[i];
    if (pass.base_mesh || pass.multires_modifier || pass.shrinkwrap_depsgraph ||
        pass.shrinkwrap_object || pass.shrinkwrap_modifier ||
        pass.type != contract.type || pass.displacement_space != contract.space ||
        pass.use_low_resolution_mesh != contract.low ||
        multiresbake_test_break(pass)) {
      return false;
    }
    const bool high = bake_uses_highres_reference(pass, prepared.geometry);
    const BakeReferenceCache *reference = prepared.reference_for(high);
    if (!reference || !reference->detached_ready(*prepared.level_mesh, high) ||
        !sampled_surface_valid(prepared.samples.view(), pass.type) ||
        pass.ob_image.size() != contract.images.size() ||
        pass.ob_image.size() != contract.image_uids.size()) return false;
    for (int64_t slot = 0; slot < pass.ob_image.size(); ++slot) {
      Image *image = pass.ob_image[slot];
      if (image != contract.images[slot] ||
          (image && (contract.image_uids[slot] == 0 ||
                     image->id.session_uid != contract.image_uids[slot]))) return false;
    }
    Set<Image *> local;
    for (Image *image : pass.ob_image) {
      if (image) local.add(image);
    }
    if (local.is_empty()) return false;
    for (Image *image : local) {
      if (images.contains(image)) return false;
      images.add(image);
    }
  }
  prepared.consumed = true;
  /* Fusion stays on the owning thread. Try only consecutive compatible
   * subgroups, and retry sequentially only after a pre-write refusal. */
  const bool fusion = BLI_thread_is_main() &&
      bake_vse_flag_literal("BLENDER_MULTIRES_BAKE_DETACHED_FUSION_V01", false);
  bool ok = true;
  for (int64_t i = 0; i < passes.size(); ++i) {
    const bool high = bake_uses_highres_reference(passes[i], prepared.geometry);
    BakeReferenceCache *reference = prepared.reference_for(high);
    if (!reference || multiresbake_test_break(passes[i])) {
      ok = false;
      break;
    }
    if (fusion) {
      int64_t limit = 1;
      while (limit < RasterizeTile::fusion_max_consumers && i + limit < passes.size() &&
             bake_uses_highres_reference(passes[i + limit], prepared.geometry) == high) {
        ++limit;
      }
      bool fused = false;
      for (int64_t count = limit; count >= 2; --count) {
        const FusionPairStatus status = try_fusion_group(
            passes.slice(i, count), prepared.geometry, nullptr, prepared.samples.view(),
            nullptr, *prepared.level_mesh, *reference);
        if (status == FusionPairStatus::Failed) {
          ok = false;
          break;
        }
        if (status == FusionPairStatus::Done) {
          for (int64_t j = i; j < i + count; ++j) {
            ok &= !multiresbake_test_break(passes[j]);
          }
          std::fprintf(stderr, "[TITAN_DETACHED_FUSION] route=fused passes=%lld\n",
                       static_cast<long long>(count));
          i += count - 1;
          bool keep = false;
          for (int64_t j = i + 1; j < passes.size(); ++j) {
            keep |= bake_uses_highres_reference(passes[j], prepared.geometry) == high;
          }
          if (!keep) reference->clear();
          fused = true;
          break;
        }
      }
      if (!ok) break;
      if (fused) continue;
    }
    const bool last = i + 1 == passes.size();
    bool keep = false;
    for (int64_t j = i + 1; j < passes.size(); ++j) {
      keep |= bake_uses_highres_reference(passes[j], prepared.geometry) == high;
    }
    if (!raster_prepared_pass(passes[i], prepared.geometry, prepared.samples.view(),
                              prepared.level_mesh.get(), *reference,
                              keep, last, true, [&]() { prepared.samples.clear(); }) ||
        multiresbake_test_break(passes[i])) {
      ok = false;
      break;
    }
  }
  prepared.clear_references();
  prepared.samples.clear();
  prepared.level_mesh.reset();
  return ok;
}

void RE_multires_bake_prepared_free(MultiresBakePrepared *prepared)
{
  delete prepared;
}

bool RE_multires_bake_images(MultiresBakeRender &bake)
{
  return RE_multires_bake_passes(MutableSpan<MultiresBakeRender>(&bake, 1));
}

MultiresBakeMixedResult RE_multires_bake_mixed(
    MutableSpan<MultiresBakeRender> geometry, const MultiresBakeColorPhase *color)
{
  MultiresBakeMixedResult result;
  if ((geometry.is_empty() && !color) || geometry.size() > 8 ||
      (color && (!color->preflight || !color->execute || !color->preflight(color->user_data)))) {
    return result;
  }
  result.admitted = true;
  if (!geometry.is_empty()) {
    result.geometry_completed = RE_multires_bake_passes(geometry);
    if (!result.geometry_completed) return result;
  }
  if (color) result.color_completed = color->execute(color->user_data);
  return result;
}

}  // namespace blender
