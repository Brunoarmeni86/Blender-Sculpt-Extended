/* SPDX-FileCopyrightText: 2024 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup gpu
 *
 * bke::pbvh::Tree drawing.
 * Embeds GPU meshes inside of bke::pbvh::Tree nodes, used by mesh sculpt mode.
 */

#include <algorithm>
#include <memory>
#include <utility>
#include <cstring>
#include "BLI_bit_span_ops.hh"
#include "BLI_color.hh"
#include "BLI_vector_set.hh"
#include "BLI_time.h"
#include <cstdlib>
#include <cstdio>
#include "multires_draw_profile_v01.hh"
#include "multires_draw_node_limits.hh"
#include "compact_mesh_normal_halo.hh"
#include "BLI_map.hh"
#include "BLI_offset_indices.hh"
#include "BLI_math_geom.h"
#include "BLI_math_vector_types.hh"
#include "BLI_utildefines.h"
#include "BLI_vector.hh"

#include "DNA_object_types.h"
#include "DNA_modifier_types.h"

#include "BKE_attribute.hh"
#include "BKE_attribute_legacy_convert.hh"
#include "BKE_attribute_math.hh"
#include "BKE_customdata.hh"
#include "BKE_mesh.hh"
#include "BKE_modifier.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BKE_multires_polypaint_l0_v04d.hh"
#include <atomic>
#include "BKE_sculpt_facesets_dense_probe_v06d.hh"
#include "BKE_sculpt_facesets_quad_domain_v18.hh"
#include "BKE_paint.hh"
#include "BKE_paint_bvh.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_ccg.hh"
#include "BKE_multires_xperf_normal_provider.hh"
#include "BKE_multires_xperf_native_normals.hh"
#include "BKE_multires_xperf_normal_snapshot.hh"
#include "BKE_multires_xperf_normal_borrowed.hh"
#include <mutex>
#include "BLI_math_vector.h"
#include <new>

#include "DEG_depsgraph_query.hh"

#include "GPU_batch.hh"
#include "GPU_context.hh"

#include "DRW_engine.hh"
#include "DRW_pbvh.hh"
#include "DRW_render.hh"

#include <cmath>
#include <string>

#include "attribute_convert.hh"
#include "bmesh.hh"

namespace blender {

template<> struct DefaultHash<draw::pbvh::AttributeRequest> {
  uint64_t operator()(const draw::pbvh::AttributeRequest &value) const
  {
    using namespace draw::pbvh;
    if (const CustomRequest *request_type = std::get_if<CustomRequest>(&value)) {
      return get_default_hash(*request_type);
    }
    const GenericRequest &attr = std::get<GenericRequest>(value);
    return get_default_hash(attr);
  }
};

namespace draw::pbvh {

uint64_t ViewportRequest::hash() const
{
  return get_default_hash(attributes, use_coarse_grids);
}

/**
 * Because many sculpt mode operations skip tagging dependency graph for reevaluation for
 * performance reasons, the relevant data must be retrieved directly from the original mesh rather
 * than the evaluated copy.
 */
struct OrigMeshData {
  StringRef active_color;
  StringRef default_color;
  StringRef active_uv_map;
  StringRef default_uv_map;
  int face_set_default;
  int face_set_seed;
  bke::AttributeAccessor attributes;
  OrigMeshData(const Mesh &mesh)
      : active_color(mesh.active_color_attribute),
        default_color(mesh.default_color_attribute),
        active_uv_map(mesh.active_uv_map_name()),
        default_uv_map(mesh.default_uv_map_name()),
        face_set_default(mesh.face_sets_color_default),
        face_set_seed(mesh.face_sets_color_seed),
        attributes(mesh.attributes())
  {
  }
};

/**
 * Stores the data necessary to draw the PBVH geometry. A separate `*Impl` class is used to hide
 * implementation details from the public header.
 */
/* MULTIRES_GEOMETRY_BUFFER_V01: same values, one static VBO for pos + nor per node. */
static bool multires_geometry_buffer_v01_enabled()
{
  static const bool enabled = []() {
    const char *value = std::getenv("BLENDER_MULTIRES_GEOMETRY_BUFFER");
    return value && value[0] == '1' && value[1] == '\0';
  }();
  return enabled;
}

/* Untrusted immutable candidates shared by both normal upload paths.
 * Their exact validation, not grid index or dirty tags, is the admission
 * gate. Mutex protects only these owned snapshots; no native read lease. */
struct XperfDrawNormalSnapshots {
  std::mutex mutex;
  std::array<bke::xperf::VerifiedHybridSnapshot<float3>, 8> slots;
  struct BorrowedSlot {
    int grid = -1;
    bke::xperf::VerifiedBorrowedNormalGrid<float3> candidate;
  };
  std::array<BorrowedSlot, 8> borrowed;
  void clear(bool topology = false)
  {
    std::lock_guard lock(mutex);
    for (auto &slot : slots) slot.reset();
    /* The borrowed candidates are untrusted after position tags; complete
     * per-read validation catches stale normals and retains other grids.
     * Topology changes discard all layout candidates. */
    if (topology) {
      for (auto &slot : borrowed) {
        slot.candidate.reset();
        slot.grid = -1;
      }
    }
  }
};

class DrawCacheImpl : public DrawCache {
  struct AttributeData {
    /** A vertex buffer for each BVH node. If null, the draw data for the node must be created. */
    Vector<gpu::VertBufPtr> vbos;
    /* Grid attributes can change from the unsupported-attribute fallback to
     * Polypaint. Values alone are not enough to describe the cached VBO: its
     * format and shader aliases depend on the active/render color roles too. */
    bool grids_format_initialized = false;
    bool grids_is_polypaint = false;
    std::string grids_active_color;
    std::string grids_default_color;
    /**
     * A separate "dirty" bit per node. We track the dirty value separately from deleting the VBO
     * for a node in order to avoid recreating batches with new VBOs. It's also a necessary
     * addition to the flags stored in the PBVH which are cleared after it's used for drawing
     * (those aren't sufficient when multiple viewports are drawing with the same PBVH but request
     * different sets of attributes).
     */
    BitVector<> dirty_nodes;
    /**
     * Mark attribute values dirty for specific nodes. The next time the attribute is requested,
     * the values will be extracted again.
     */
    void tag_dirty(const IndexMask &node_mask);
  };

  AttributeData grid_geometry_v01_;
  XperfDrawNormalSnapshots xperf_normal_snapshots_;
  Span<gpu::VertBufPtr> ensure_grid_geometry_v01(const Object &object,
                                                const OrigMeshData &orig_mesh_data,
                                                const IndexMask &node_mask);

  /* Sculpt Mesh V4 Compact Draw: independent caches, never mixed with legacy VBO layouts. */
  struct CompactMeshNodeData {
    gpu::VertBufPtr positions;
    gpu::VertBufPtr normals;
    gpu::IndexBufPtr triangles;
    gpu::Batch *batch = nullptr;
    const int *verts_identity = nullptr;
    const int *faces_identity = nullptr;
    int verts_num = 0;
    int faces_num = 0;
    int corners_num = 0;
    bool supported = false;
    bool legacy_preferred = false;
    bool layout_dirty = false;
    bool positions_dirty = true;
    bool normals_dirty = true;
    uint64_t normal_generation = 0;
    bool indices_dirty = true;
    ~CompactMeshNodeData()
    {
      /* Batches borrow buffers. Destroy the batch before member buffers are released. */
      GPU_BATCH_DISCARD_SAFE(batch);
    }
  };
  Vector<std::unique_ptr<CompactMeshNodeData>> compact_mesh_nodes_;
  uint64_t compact_mesh_normal_generation_ = 1;
  uint64_t compact_mesh_partition_ = 0;
  compact_normal_halo::Index compact_halo_;
  uint64_t compact_halo_partition_ = 0;
  /* Borrowed batch pointers; the compact entries and legacy tris_batches_ own the batches. */
  Vector<gpu::Batch *> compact_mesh_draw_batches_;

  /** Used to determine whether to use indexed VBO layouts for multires grids. */
  BitVector<> use_flat_layout_;
  bool grid_layout_dirty_ = false;
  /** The material index for each node. */
  Array<int> material_indices_;

  /** Index buffers for wireframe geometry for each node. */
  Vector<gpu::IndexBufPtr> lines_ibos_;
  /** Index buffers for coarse "fast navigate" wireframe geometry for each node. */
  Vector<gpu::IndexBufPtr> lines_ibos_coarse_;
  /* SHARED_UNHIDDEN_GRID_INDICES_V01: immutable owners outlive node subranges.
   * Declared before node IBOs so reverse member destruction frees subranges first. */
  Map<uint64_t, gpu::IndexBufPtr> shared_grid_tri_indices_;

  /** Index buffers for triangles for each node, only used for grids. */
  Vector<gpu::IndexBufPtr> tris_ibos_;
  /** Index buffers for coarse "fast navigate" triangles for each node, only used for grids. */
  Vector<gpu::IndexBufPtr> tris_ibos_coarse_;
  /**
   * GPU data and per-node dirty status for all requested attributes.
   * \note Currently we do not remove "stale" attributes that haven't been requested in a while.
   */
  Map<AttributeRequest, AttributeData> attribute_vbos_;

  /** Batches for drawing wireframe geometry. */
  Vector<gpu::Batch *> lines_batches_;
  /** Batches for drawing coarse "fast navigate" wireframe geometry. */
  Vector<gpu::Batch *> lines_batches_coarse_;
  /**
   * Batches for drawing triangles, stored separately for each combination of attributes and
   * coarse-ness. Different viewports might request different sets of attributes, and we don't want
   * to recreate the batches on every redraw.
   */
  Map<ViewportRequest, Vector<gpu::Batch *>> tris_batches_;

  /**
   * Which nodes (might) have a different number of visible faces.
   *
   * \note Theoretically the dirty tag is redundant with checking for a different number of visible
   * triangles in the PBVH node on every redraw. We could do that too, but it's simpler overall to
   * just tag the node whenever there is such a topology change, and for now there is no real
   * downside.
   */
  BitVector<> dirty_topology_;

 public:
  ~DrawCacheImpl() override;

  void tag_positions_changed(const IndexMask &node_mask) override;
  void tag_compact_mesh_normals_refreshed() override;
  void tag_compact_mesh_normals_region(Span<bke::pbvh::MeshNode> nodes,
                                       const IndexMask &dirty,
                                       Span<int> boundary_verts,
                                       uint64_t partition) override;
  void tag_visibility_changed(const IndexMask &node_mask) override;
  void tag_topology_changed(const IndexMask &node_mask) override;
  void tag_face_sets_changed(const IndexMask &node_mask) override;
  void tag_masks_changed(const IndexMask &node_mask) override;
  void tag_attribute_changed(const IndexMask &node_mask, StringRef attribute_name) override;

  Span<gpu::Batch *> ensure_tris_batches(const Object &object,
                                         const ViewportRequest &request,
                                         const IndexMask &nodes_to_update) override;

  Span<gpu::Batch *> ensure_lines_batches(const Object &object,
                                          const ViewportRequest &request,
                                          const IndexMask &nodes_to_update) override;

  Span<int> ensure_material_indices(const Object &object) override;

 private:
  void prepare_compact_mesh_normal_halo(const bke::pbvh::Tree &tree, const Mesh &mesh);
  void tag_compact_mesh_positions(const IndexMask &node_mask);
  void tag_compact_mesh_indices(const IndexMask &node_mask);
  void tag_compact_mesh_layout(const IndexMask &node_mask);

  Span<gpu::Batch *> ensure_compact_mesh_tris_batches(const Object &object,
                                                     const ViewportRequest &request,
                                                     const IndexMask &nodes_to_update);
  Span<gpu::Batch *> ensure_tris_batches_legacy(const Object &object,
                                               const ViewportRequest &request,
                                               const IndexMask &nodes_to_update);

  /**
   * Free all GPU data for nodes with a changed visible triangle count. The next time the data is
   * requested it will be rebuilt.
   */
  void free_nodes_with_changed_topology(const bke::pbvh::Tree &pbvh);

  void ensure_grids_attribute_format(const OrigMeshData &orig_mesh_data,
                                     const AttributeRequest &attr,
                                     bool use_polypaint,
                                     AttributeData &data);

  BitSpan ensure_use_flat_layout(const Object &object, const OrigMeshData &orig_mesh_data);

  Span<gpu::VertBufPtr> ensure_attribute_data(const Object &object,
                                              const OrigMeshData &orig_mesh_data,
                                              const AttributeRequest &attr,
                                              const IndexMask &node_mask);

  Span<gpu::IndexBufPtr> ensure_tri_indices(const Object &object,
                                            const OrigMeshData &orig_mesh_data,
                                            const IndexMask &node_mask,
                                            bool coarse);

  Span<gpu::IndexBufPtr> ensure_lines_indices(const Object &object,
                                              const OrigMeshData &orig_mesh_data,
                                              const IndexMask &node_mask,
                                              bool coarse);
};

void DrawCacheImpl::AttributeData::tag_dirty(const IndexMask &node_mask)
{
  this->dirty_nodes.resize(std::max(this->dirty_nodes.size(), node_mask.min_array_size()), false);
  node_mask.set_bits(this->dirty_nodes);
}

void DrawCacheImpl::tag_positions_changed(const IndexMask &node_mask)
{
  this->tag_compact_mesh_positions(node_mask);
  /* Conservative until native producer coverage exists. No reliance on
   * tags for safety: every reused candidate is checked in full anyway. */
  const char *hybrid_env = std::getenv("BLENDER_MULTIRES_XPERF_DRAW_HYBRID_VERIFY");
  if (hybrid_env && std::strcmp(hybrid_env, "1") == 0) xperf_normal_snapshots_.clear();
  if (multires_geometry_buffer_v01_enabled()) {
    grid_geometry_v01_.tag_dirty(node_mask);
  }
  if (DrawCacheImpl::AttributeData *data = attribute_vbos_.lookup_ptr(CustomRequest::Position)) {
    data->tag_dirty(node_mask);
  }
  if (DrawCacheImpl::AttributeData *data = attribute_vbos_.lookup_ptr(CustomRequest::Normal)) {
    data->tag_dirty(node_mask);
  }
}

void DrawCacheImpl::tag_visibility_changed(const IndexMask &node_mask)
{
  this->tag_compact_mesh_indices(node_mask);
  dirty_topology_.resize(std::max(dirty_topology_.size(), node_mask.min_array_size()), false);
  node_mask.set_bits(dirty_topology_);
}

void DrawCacheImpl::tag_topology_changed(const IndexMask &node_mask)
{
  this->tag_compact_mesh_layout(node_mask);
  compact_halo_.clear();
  compact_halo_partition_ = 0;
  const char *hybrid_env = std::getenv("BLENDER_MULTIRES_XPERF_DRAW_HYBRID_VERIFY");
  const char *borrowed_env = std::getenv("BLENDER_MULTIRES_XPERF_DRAW_BORROWED_VERIFY");
  if ((hybrid_env && std::strcmp(hybrid_env, "1") == 0) ||
      (borrowed_env && std::strcmp(borrowed_env, "1") == 0))
  {
    xperf_normal_snapshots_.clear(true);
  }
  /** Currently the only times where topology changes are for BMesh dynamic topology, where tagging
   * a visibility update deletes all the GPU data anyway. */
  this->tag_visibility_changed(node_mask);
}

void DrawCacheImpl::tag_face_sets_changed(const IndexMask &node_mask)
{
  if (DrawCacheImpl::AttributeData *data = attribute_vbos_.lookup_ptr(CustomRequest::FaceSet)) {
    data->tag_dirty(node_mask);
  }
}

void DrawCacheImpl::tag_masks_changed(const IndexMask &node_mask)
{
  if (DrawCacheImpl::AttributeData *data = attribute_vbos_.lookup_ptr(CustomRequest::Mask)) {
    data->tag_dirty(node_mask);
  }
}

void DrawCacheImpl::tag_attribute_changed(const IndexMask &node_mask, StringRef attribute_name)
{
  this->tag_compact_mesh_layout(node_mask);
  if (attribute_name == "sharp_face") {
    /* Even if a node stays flat because another face is sharp, its normal
     * values can change. If the layout changes, reallocate all dependent
     * buffers on the draw thread before constructing any new batches. */
    grid_layout_dirty_ = true;
    if (multires_geometry_buffer_v01_enabled()) {
      grid_geometry_v01_.tag_dirty(node_mask);
    }
    if (AttributeData *data = attribute_vbos_.lookup_ptr(CustomRequest::Normal)) {
      data->tag_dirty(node_mask);
    }
  }

  for (const auto &[data_request, data] : attribute_vbos_.items()) {
    if (const GenericRequest *request = std::get_if<GenericRequest>(&data_request)) {
      if (*request == attribute_name) {
        data.tag_dirty(node_mask);
      }
    }
  }
}

DrawCache &ensure_draw_data(std::unique_ptr<bke::pbvh::DrawCache> &ptr)
{
  if (!ptr) {
    ptr = std::make_unique<DrawCacheImpl>();
  }
  return dynamic_cast<DrawCache &>(*ptr);
}

BLI_NOINLINE static void free_ibos(const MutableSpan<gpu::IndexBufPtr> ibos,
                                   const IndexMask &node_mask)
{
  IndexMaskMemory memory;
  const IndexMask mask = IndexMask::from_intersection(node_mask, ibos.index_range(), memory);
  mask.foreach_index([&](const int i) { ibos[i].reset(); });
}

BLI_NOINLINE static void free_vbos(const MutableSpan<gpu::VertBufPtr> vbos,
                                   const IndexMask &node_mask)
{
  IndexMaskMemory memory;
  const IndexMask mask = IndexMask::from_intersection(node_mask, vbos.index_range(), memory);
  mask.foreach_index([&](const int i) { vbos[i].reset(); });
}

BLI_NOINLINE static void free_batches(const MutableSpan<gpu::Batch *> batches,
                                      const IndexMask &node_mask)
{
  IndexMaskMemory memory;
  const IndexMask mask = IndexMask::from_intersection(node_mask, batches.index_range(), memory);
  mask.foreach_index([&](const int i) { GPU_BATCH_DISCARD_SAFE(batches[i]); });
}

void DrawCacheImpl::ensure_grids_attribute_format(const OrigMeshData &orig_mesh_data,
                                                 const AttributeRequest &attr,
                                                 const bool use_polypaint,
                                                 AttributeData &data)
{
  if (data.grids_format_initialized && data.grids_is_polypaint == use_polypaint &&
      StringRef(data.grids_active_color) == orig_mesh_data.active_color &&
      StringRef(data.grids_default_color) == orig_mesh_data.default_color)
  {
    return;
  }

  if (!data.vbos.is_empty()) {
    /* Batches borrow these VBOs. Discard every dependent batch before releasing
     * a VBO, including nodes outside the current stroke/visible-node mask.
     * Index buffers and unrelated attribute buffers can remain cached. */
    for (auto &&[request, batches] : tris_batches_.items()) {
      if (request.attributes.contains(attr)) {
        free_batches(batches, batches.index_range());
      }
    }
    free_vbos(data.vbos, data.vbos.index_range());
  }

  data.grids_format_initialized = true;
  data.grids_is_polypaint = use_polypaint;
  data.grids_active_color = std::string(orig_mesh_data.active_color);
  data.grids_default_color = std::string(orig_mesh_data.default_color);
}

static const GPUVertFormat &position_format()
{
  static const GPUVertFormat format = GPU_vertformat_from_attribute(
      "pos", gpu::VertAttrType::SFLOAT_32_32_32);
  return format;
}

static const GPUVertFormat &normal_format()
{
  static const GPUVertFormat format = GPU_vertformat_from_attribute(
      "nor", gpu::VertAttrType::SNORM_16_16_16_16);
  return format;
}

static const GPUVertFormat &mask_format()
{
  static const GPUVertFormat format = GPU_vertformat_from_attribute("msk",
                                                                    gpu::VertAttrType::SFLOAT_32);
  return format;
}

/* FACESETS_QUAD_DISPLAY_V06C: strictly scoped small-fixture display probe.
 * Keep the legacy layout unchanged when disabled or on any other object. */
static bool facesets_quad_layout_rc1(const Object &object)
{
  if (!bke::facesets_rc1::enabled() || object.type!=OB_MESH) { return false; }
  const SculptSession *ss=object.runtime->sculpt_session;
  return ss && ss->subdiv_ccg && ss->multires_modifier &&
      bke::facesets_rc1::eligible(object,*id_cast<const Mesh *>(object.data),*ss->multires_modifier);
}
/* T09.7: decide the layout from stable CCG dimensions, not from whether
 * the first brush has already initialized a master. All VBO/IBO consumers
 * must use the same layout for the lifetime of the PBVH cache.
 * Explicit opt-in; the vertex limit is not a GPU memory guarantee. */
static bool facesets_quad_layout_t09(const Object &object)
{
  const char *enabled = std::getenv("BLENDER_MULTIRES_FACESETS_QUAD_LAYOUT_T09");
  if (!enabled || std::strcmp(enabled, "1") != 0 ||
      !bke::multires_layers::faceset_high_resolution_enabled() || object.type != OB_MESH) {
    return false;
  }
  const SculptSession *ss = object.runtime->sculpt_session;
  if (!ss || !ss->subdiv_ccg || !ss->multires_modifier) { return false; }
  const SubdivCCG &ccg = *ss->subdiv_ccg;
  const char *limit_env = std::getenv("BLENDER_MULTIRES_FACESETS_QUAD_LAYOUT_MAX_VERTS");
  unsigned long long limit = 16777216ULL;
  if (limit_env) {
    char *end = nullptr;
    if (limit_env[0] < '0' || limit_env[0] > '9') { return false; }
    limit = std::strtoull(limit_env, &end, 10);
    if (!end || *end != '\0' || limit > 134217728ULL) { return false; }
  }
  return bke::facesets_quad_v18::quad_layout_fits(ccg.grid_size, ccg.grids_num, limit);
}

static bool facesets_quad_display_v06c(const Object &object)
{
  const char *flag=std::getenv("BLENDER_FACESETS_QUAD_DISPLAY_V06C");
  const char *display=std::getenv("BLENDER_FACESETS_DISPLAY_V05");
  const char *brush=std::getenv("BLENDER_FACESETS_BRUSH_V05");
  if (!flag || std::strcmp(flag,"1") || !display || std::strcmp(display,"1") ||
      !brush || std::strcmp(brush,"1") || object.type!=OB_MESH) {
    return false;
  }
  const Mesh &mesh=*id_cast<const Mesh *>(object.data);
  const SculptSession *ss=object.runtime->sculpt_session;
  const MultiresModifierData *mmd=ss?ss->multires_modifier:nullptr;
  if (ss && ss->subdiv_ccg && mmd &&
      bke::facesets_dense_v06d::master_valid(object,mesh,*mmd)) {
    return true;
  }
  return std::strcmp(object.id.name+2,"FaceSets_Rebuild_L0_Test")==0 &&
      mesh.verts_num==8 && mesh.corners_num==24 && mesh.faces_num==6 &&
      ss && ss->subdiv_ccg && mmd && mmd->totlvl==3 &&
      mmd->sculpt_face_set_level==3 && mmd->sculpt_face_set_grids &&
      mmd->sculpt_face_set_grids_num==24 &&
      bke::multires_layers::faceset_master_valid(*mmd,24);
}
static const GPUVertFormat &face_set_format()
{
  static const GPUVertFormat format = GPU_vertformat_from_attribute(
      "fset", gpu::VertAttrType::UNORM_8_8_8_8);
  return format;
}

static GPUVertFormat attribute_format(const OrigMeshData &orig_mesh_data,
                                      const StringRef name,
                                      const bke::AttrType data_type)
{
  GPUVertFormat format = init_format_for_attribute(data_type, "data");

  bool is_render, is_active;
  const char *prefix = "a";

  if (CD_TYPE_AS_MASK(*bke::attr_type_to_custom_data_type(data_type))) {
    prefix = "c";
    is_active = orig_mesh_data.active_color == name;
    is_render = orig_mesh_data.default_color == name;
  }
  if (data_type == bke::AttrType::Float2) {
    prefix = "u";
    is_active = orig_mesh_data.active_uv_map == name;
    is_render = orig_mesh_data.default_uv_map == name;
  }

  DRW_cdlayer_attr_aliases_add(&format, prefix, data_type, name, is_render, is_active);
  return format;
}

/* F19-C1b: experimental per-call alternative provider. The caller already
 * owns the normal Draw read interval; this adds no native lifetime lease.
 * A bounded number of grids are compared in their entirety against dense
 * normals before the alternate scratch can be used. Never persist scratch
 * or reuse a revision across draw calls. */
static int xperf_normal_draw_quota()
{
  const char *env = std::getenv("BLENDER_MULTIRES_XPERF_DRAW_NORMAL_VERIFY");
  const char *hybrid = std::getenv("BLENDER_MULTIRES_XPERF_DRAW_HYBRID_VERIFY");
  const char *borrowed = std::getenv("BLENDER_MULTIRES_XPERF_DRAW_BORROWED_VERIFY");
  return (env && std::strcmp(env, "1") == 0) ||
         (hybrid && std::strcmp(hybrid, "1") == 0) ||
         (borrowed && std::strcmp(borrowed, "1") == 0) ? 8 : 0;
}

static Span<float3> xperf_normal_grid_for_draw(
    const SubdivCCG &ccg,
    const int grid,
    const Span<float3> positions,
    std::unique_ptr<float3[]> &scratch,
    std::atomic<int> &quota,
    XperfDrawNormalSnapshots &snapshots)
{
  const Span<float3> dense = ccg.normal_grid_for_read(grid);
  int remaining = quota.load(std::memory_order_relaxed);
  if (remaining <= 0) return dense;
  const char *borrowed = std::getenv("BLENDER_MULTIRES_XPERF_DRAW_BORROWED_VERIFY");
  const bool use_borrowed = borrowed && std::strcmp(borrowed, "1") == 0;
  const uint64_t sample_limit = use_borrowed ? bke::xperf::borrowed_normal_sample_limit : 65536;
  const int side = ccg.grid_size;
  if (side < 5 || ccg.grid_area <= 0 || uint64_t(ccg.grid_area) > sample_limit ||
      int64_t(side) * side != ccg.grid_area || positions.size() != ccg.grid_area ||
      dense.size() != ccg.grid_area)
  {
    return dense;
  }
  while (remaining > 0 &&
         !quota.compare_exchange_weak(remaining, remaining - 1, std::memory_order_relaxed)) {}
  if (remaining <= 0) return dense;
  scratch.reset(new (std::nothrow) float3[size_t(ccg.grid_area)]);
  if (!scratch) {
    std::printf("[PERF06_F19_DRAW_PROVIDER] result=FALLBACK reason=allocation authority=0\n");
    return dense;
  }
  const auto index = [&](int x, int y) { return y * side + x; };
  const auto quad = [&](int x, int y) {
    return bke::xperf::native_quad_normal(positions[index(x,y+1)],positions[index(x+1,y+1)],
                                          positions[index(x+1,y)],positions[index(x,y)]);
  };
  const auto combine = [](const float3 &a, const float3 &b, const float3 &c, const float3 &d) {
    return bke::xperf::native_average_four(a,b,c,d);
  };
  if (use_borrowed) {
    std::lock_guard lock(snapshots.mutex);
    auto &entry = snapshots.borrowed[size_t(grid) % snapshots.borrowed.size()];
    if (entry.grid != grid) {
      entry.candidate.reset();
      entry.grid = grid;
    }
    bke::xperf::HybridReadStats stats;
    bool retried = false;
    const bool exact = entry.candidate.read(
        side, [&](int x,int y) { return dense[index(x,y)]; }, quad, combine,
        [&](int x,int y,const float3 &v) { scratch[index(x,y)] = v; }, stats, retried);
    std::printf("[PERF06_F20_DRAW_BORROWED] result=%s grid=%d retried=%d hits=%llu "
                "misses=%llu samples=%llu bytes=%llu position_copy_bytes=0 authority=0\n",
                exact ? "EXACT_ALTERNATE" : "FALLBACK", grid, int(retried),
                static_cast<unsigned long long>(stats.hits),
                static_cast<unsigned long long>(stats.misses),
                static_cast<unsigned long long>(stats.band + stats.interior),
                static_cast<unsigned long long>(entry.candidate.bytes()));
    if (!exact) {
      scratch.reset();
      return dense;
    }
    return Span<float3>(scratch.get(), ccg.grid_area);
  }
  const char *hybrid = std::getenv("BLENDER_MULTIRES_XPERF_DRAW_HYBRID_VERIFY");
  if (hybrid && std::strcmp(hybrid, "1") == 0) {
    std::lock_guard lock(snapshots.mutex);
    auto &candidate = snapshots.slots[size_t(grid) % snapshots.slots.size()];
    bke::xperf::HybridReadStats stats;
    bool reused = false;
    const bool exact = candidate.read(side,
        [&](int i) { return positions[i]; }, [&](int i) { return dense[i]; },
        [](const float3 *p, int s, int x, int y) {
          return bke::xperf::native_quad_normal(
              p[(y+1)*s+x],p[(y+1)*s+x+1],p[y*s+x+1],p[y*s+x]);
        }, combine, [&](int i, const float3 &v) { scratch[i] = v; }, stats, reused);
    std::printf("[PERF06_F20_DRAW_HYBRID] result=%s grid=%d reused=%d hits=%llu "
                "misses=%llu samples=%llu bytes=%llu authority=0\n",
                exact ? "EXACT_ALTERNATE" : "FALLBACK", grid, int(reused),
                static_cast<unsigned long long>(stats.hits),
                static_cast<unsigned long long>(stats.misses),
                static_cast<unsigned long long>(stats.band + stats.interior),
                static_cast<unsigned long long>(candidate.bytes()));
    if (!exact) {
      scratch.reset();
      return dense;
    }
    return Span<float3>(scratch.get(), ccg.grid_area);
  }
  bke::xperf::NormalProviderEvidence evidence;
  const bool exact = bke::xperf::verified_normal_grid<float3>(
      side, [&](int x, int y) { return dense[index(x, y)]; }, quad, combine,
      [&](int x, int y, const float3 &v) { scratch[index(x, y)] = v; }, evidence);
  std::printf("[PERF06_F19_DRAW_PROVIDER] result=%s grid=%d band=%llu interior=%llu "
              "changed=%llu nonfinite=%llu authority=0\n",
              exact ? "EXACT_ALTERNATE" : "FALLBACK", grid,
              static_cast<unsigned long long>(evidence.band),
              static_cast<unsigned long long>(evidence.interior),
              static_cast<unsigned long long>(evidence.changed),
              static_cast<unsigned long long>(evidence.nonfinite));
  if (!exact) {
    scratch.reset();
    return dense;
  }
  return Span<float3>(scratch.get(), ccg.grid_area);
}

inline short4 normal_float_to_short(const float3 &value)
{
  short3 result;
  normal_float_to_short_v3(result, value);
  return short4(result.x, result.y, result.z, 0);
}


Span<gpu::VertBufPtr> DrawCacheImpl::ensure_grid_geometry_v01(
    const Object &object, const OrigMeshData &orig_mesh_data, const IndexMask &node_mask)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  BLI_assert(pbvh.type() == bke::pbvh::Type::Grids);
  const bool profile = multires_draw_profile_v01::path();
  const double started = profile ? BLI_time_now_seconds() : 0.0;
  AttributeData &data = grid_geometry_v01_;
  data.vbos.resize(pbvh.nodes_num());
  IndexMaskMemory memory;
  const IndexMask missing = IndexMask::from_predicate(
      node_mask, memory, [&](const int i) { return !data.vbos[i]; });
  const IndexMask dirty = IndexMask::from_bits(
      node_mask.slice_content(data.dirty_nodes.index_range()), data.dirty_nodes, memory);
  const IndexMask mask = IndexMask::from_union(missing, dirty, memory);
  if (mask.is_empty()) { return data.vbos; }

  const SubdivCCG &ccg = *object.runtime->sculpt_session->subdiv_ccg;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  const BitSpan flat_layout = this->ensure_use_flat_layout(object, orig_mesh_data);
  const VArraySpan sharp_faces = *orig_mesh_data.attributes.lookup<bool>(
      "sharp_face", bke::AttrDomain::Face);
  static const GPUVertFormat format = []() {
    GPUVertFormat result{};
    GPU_vertformat_attr_add(&result, "pos", gpu::VertAttrType::SFLOAT_32_32_32);
    GPU_vertformat_attr_add(&result, "nor", gpu::VertAttrType::SNORM_16_16_16_16);
    return result;
  }();
  const double fill_start = profile ? BLI_time_now_seconds() : 0.0;
  std::atomic<int> normal_quota{xperf_normal_draw_quota()};
  const auto fill_nodes = [&](const IndexMask &batch) {
    batch.foreach_index([&](const int i) {
      if (!data.vbos[i]) {
        /* Static discards the CPU staging data after upload, as in the legacy cache. */
        data.vbos[i] = gpu::VertBufPtr(GPU_vertbuf_create_with_format(format));
      }
      gpu::VertBuf &vbo = *data.vbos[i];
      const int per_grid = flat_layout[i] ? (key.grid_size - 1) * (key.grid_size - 1) * 4 :
                                          key.grid_area;
      GPU_vertbuf_data_alloc(vbo, nodes[i].grids().size() * per_grid);
      uchar *output = vbo.data<uchar>().data();
      /* Read packed offsets/stride from the GPU format; no float3 struct-padding assumptions. */
      const uint pos_offset = vbo.format.attrs[0].offset;
      const uint nor_offset = vbo.format.attrs[1].offset;
      const uint stride = vbo.format.stride;
      const auto write = [&](const float3 &pos, const short4 &normal) {
        const float coordinates[3] = {pos.x, pos.y, pos.z};
        const short packed_normal[4] = {normal.x, normal.y, normal.z, normal.w};
        std::memcpy(output + pos_offset, coordinates, sizeof(coordinates));
        std::memcpy(output + nor_offset, packed_normal, sizeof(packed_normal));
        output += stride;
      };
      for (const int grid : nodes[i].grids()) {
        const Span<float3> positions = ccg.positions.as_span().slice(bke::ccg::grid_range(key, grid));
        const bool sharp = flat_layout[i] && !sharp_faces.is_empty() &&
                           sharp_faces[ccg.grid_to_face_map[grid]];
        std::unique_ptr<float3[]> normal_scratch;
        const Span<float3> normals = sharp ? Span<float3>{} :
            xperf_normal_grid_for_draw(
                ccg, grid, positions, normal_scratch, normal_quota, xperf_normal_snapshots_);
        if (flat_layout[i]) {
          for (int y = 0; y < key.grid_size - 1; y++) {
            for (int x = 0; x < key.grid_size - 1; x++) {
              const int p0 = CCG_grid_xy_to_index(key.grid_size, x, y);
              const int p1 = CCG_grid_xy_to_index(key.grid_size, x + 1, y);
              const int p2 = CCG_grid_xy_to_index(key.grid_size, x + 1, y + 1);
              const int p3 = CCG_grid_xy_to_index(key.grid_size, x, y + 1);
              float3 normal;
              if (sharp) {
                normal_quad_v3(normal, positions[p3], positions[p2], positions[p1], positions[p0]);
                const short4 packed = normal_float_to_short(normal);
                write(positions[p0], packed);
                write(positions[p1], packed);
                write(positions[p2], packed);
                write(positions[p3], packed);
              }
              else {
                /* Duplicated quad vertices still need their individual smooth normals. */
                write(positions[p0], normal_float_to_short(normals[p0]));
                write(positions[p1], normal_float_to_short(normals[p1]));
                write(positions[p2], normal_float_to_short(normals[p2]));
                write(positions[p3], normal_float_to_short(normals[p3]));
              }
            }
          }
        }
        else {
          for (const int j : positions.index_range()) {
            write(positions[j], normal_float_to_short(normals[j]));
          }
        }
      }
    }, exec_mode::grain_size(1));
  };
  /* S300-D1: avoid staging all visible/dirty nodes simultaneously.
   * Each batch finishes CPU writes before the context thread uploads it.
   * The original all-at-once path remains the default. The nominal budget
   * covers application-side payload only, not GPU/backend staging or RSS. */
  const char *staging_env = std::getenv("BLENDER_MULTIRES_DRAW_CHUNKED_S300");
  const bool chunked = staging_env && std::strcmp(staging_env, "1") == 0;
  constexpr int64_t budget = 32LL * 1024 * 1024;
  const auto estimate_bytes = [&](const int i) -> int64_t {
    const int64_t side = key.grid_size;
    const int64_t per_grid = flat_layout[i] ? 4 * (side - 1) * (side - 1) : key.grid_area;
    /* Conservative allowance for packed position + short4 normal. */
    return int64_t(nodes[i].grids().size()) * per_grid * 32;
  };
  int64_t batches = 0, peak_payload = 0, total_payload = 0, oversized = 0;
  double fill_ms = 0.0, upload_ms = 0.0;
  const auto submit = [&](const IndexMask &batch) {
    const double begin = profile ? BLI_time_now_seconds() : 0.0;
    fill_nodes(batch);
    const double ready = profile ? BLI_time_now_seconds() : 0.0;
    int64_t payload = 0;
    if (profile) {
      batch.foreach_index([&](const int i) {
        payload += int64_t(data.vbos[i]->size_alloc_get());
      });
      peak_payload = std::max(peak_payload, payload);
      total_payload += payload;
    }
    /* GPU calls remain on the context thread. */
    batch.foreach_index([&](const int i) { GPU_vertbuf_use(data.vbos[i].get()); });
    if (profile) {
      fill_ms += (ready - begin) * 1000.0;
      upload_ms += (BLI_time_now_seconds() - ready) * 1000.0;
    }
    ++batches;
  };
  if (chunked) {
    int64_t start = 0, pending = 0;
    for (const int64_t offset : IndexRange(mask.size())) {
      const int64_t bytes = estimate_bytes(int(mask[offset]));
      if (offset > start && bytes > budget - pending) {
        submit(mask.slice(start, offset - start));
        start = offset;
        pending = 0;
      }
      pending += bytes;
      if (bytes > budget) {
        /* One existing node is indivisible here. Report, do not claim a
         * hard cap or change draw topology as an implicit fallback. */
        ++oversized;
      }
    }
    if (start < mask.size()) {
      submit(mask.slice(start, mask.size() - start));
    }
  }
  else {
    submit(mask);
  }
  const double finished = profile ? BLI_time_now_seconds() : 0.0;
  dirty.foreach_index([&](const int i) { data.dirty_nodes[i].reset(); });
  if (profile) {
    multires_draw_profile_v01::log(
        "[MULTIRES_DRAW_CHUNK_S300] enabled=%d batches=%lld payload_bytes=%lld "
        "peak_batch_payload_bytes=%lld nominal_budget_bytes=%lld oversized_nodes=%lld\n",
        int(chunked), static_cast<long long>(batches), static_cast<long long>(total_payload),
        static_cast<long long>(peak_payload), static_cast<long long>(budget),
        static_cast<long long>(oversized));
  }
  if (profile) {
    multires_draw_profile_v01::log(
        "[MULTIRES_GEOMETRY_V01] requested=%lld empty=%lld dirty=%lld actual=%lld "
        "uploads=%lld select_ms=%.3f fill_ms=%.3f upload_call_ms=%.3f total_ms=%.3f\n",
        static_cast<long long>(node_mask.size()), static_cast<long long>(missing.size()),
        static_cast<long long>(dirty.size()), static_cast<long long>(mask.size()),
        static_cast<long long>(mask.size()), (fill_start - started) * 1000.0,
        fill_ms, upload_ms, (finished - started) * 1000.0);
  }
  return data.vbos;
}

template<typename T>
void extract_data_vert_mesh(const OffsetIndices<int> faces,
                            const Span<int> corner_verts,
                            const Span<T> attribute,
                            const Span<int> face_indices,
                            gpu::VertBuf &vbo)
{
  using Converter = AttributeConverter<T>;
  using VBOType = typename Converter::VBOType;
  VBOType *data = vbo.data<VBOType>().data();
  for (const int face : face_indices) {
    for (const int vert : corner_verts.slice(faces[face])) {
      *data = Converter::convert(attribute[vert]);
      data++;
    }
  }
}

template<typename T>
void extract_data_face_mesh(const OffsetIndices<int> faces,
                            const Span<T> attribute,
                            const Span<int> face_indices,
                            gpu::VertBuf &vbo)
{
  using Converter = AttributeConverter<T>;
  using VBOType = typename Converter::VBOType;

  VBOType *data = vbo.data<VBOType>().data();
  for (const int face : face_indices) {
    const int face_size = faces[face].size();
    std::fill_n(data, face_size, Converter::convert(attribute[face]));
    data += face_size;
  }
}

template<typename T>
void extract_data_corner_mesh(const OffsetIndices<int> faces,
                              const Span<T> attribute,
                              const Span<int> face_indices,
                              gpu::VertBuf &vbo)
{
  using Converter = AttributeConverter<T>;
  using VBOType = typename Converter::VBOType;

  VBOType *data = vbo.data<VBOType>().data();
  for (const int face : face_indices) {
    for (const int corner : faces[face]) {
      *data = Converter::convert(attribute[corner]);
      data++;
    }
  }
}

template<typename T> const T &bmesh_cd_vert_get(const BMVert &vert, const int offset)
{
  return *static_cast<const T *>(POINTER_OFFSET(vert.head.data, offset));
}

template<typename T> const T &bmesh_cd_loop_get(const BMLoop &loop, const int offset)
{
  return *static_cast<const T *>(POINTER_OFFSET(loop.head.data, offset));
}

template<typename T> const T &bmesh_cd_face_get(const BMFace &face, const int offset)
{
  return *static_cast<const T *>(POINTER_OFFSET(face.head.data, offset));
}

template<typename T>
void extract_data_vert_bmesh(const Set<BMFace *, 0> &faces, const int cd_offset, gpu::VertBuf &vbo)
{
  using Converter = AttributeConverter<T>;
  using VBOType = typename Converter::VBOType;
  VBOType *data = vbo.data<VBOType>().data();

  for (const BMFace *face : faces) {
    if (BM_elem_flag_test(face, BM_ELEM_HIDDEN)) {
      continue;
    }
    const BMLoop *l = face->l_first;
    *data = Converter::convert(bmesh_cd_vert_get<T>(*l->prev->v, cd_offset));
    data++;
    *data = Converter::convert(bmesh_cd_vert_get<T>(*l->v, cd_offset));
    data++;
    *data = Converter::convert(bmesh_cd_vert_get<T>(*l->next->v, cd_offset));
    data++;
  }
}

template<typename T>
void extract_data_face_bmesh(const Set<BMFace *, 0> &faces, const int cd_offset, gpu::VertBuf &vbo)
{
  using Converter = AttributeConverter<T>;
  using VBOType = typename Converter::VBOType;
  VBOType *data = vbo.data<VBOType>().data();

  for (const BMFace *face : faces) {
    if (BM_elem_flag_test(face, BM_ELEM_HIDDEN)) {
      continue;
    }
    std::fill_n(data, 3, Converter::convert(bmesh_cd_face_get<T>(*face, cd_offset)));
    data += 3;
  }
}

template<typename T>
void extract_data_corner_bmesh(const Set<BMFace *, 0> &faces,
                               const int cd_offset,
                               gpu::VertBuf &vbo)
{
  using Converter = AttributeConverter<T>;
  using VBOType = typename Converter::VBOType;
  VBOType *data = vbo.data<VBOType>().data();

  for (const BMFace *face : faces) {
    if (BM_elem_flag_test(face, BM_ELEM_HIDDEN)) {
      continue;
    }
    const BMLoop *l = face->l_first;
    *data = Converter::convert(bmesh_cd_loop_get<T>(*l->prev, cd_offset));
    data++;
    *data = Converter::convert(bmesh_cd_loop_get<T>(*l, cd_offset));
    data++;
    *data = Converter::convert(bmesh_cd_loop_get<T>(*l->next, cd_offset));
    data++;
  }
}

static int count_visible_tris_bmesh(const Set<BMFace *, 0> &faces)
{
  return std::count_if(faces.begin(), faces.end(), [&](const BMFace *face) {
    return !BM_elem_flag_test_bool(face, BM_ELEM_HIDDEN);
  });
}

DrawCacheImpl::~DrawCacheImpl()
{
  free_batches(lines_batches_, lines_batches_.index_range());
  free_batches(lines_batches_coarse_, lines_batches_coarse_.index_range());
  for (MutableSpan<gpu::Batch *> batches : tris_batches_.values()) {
    free_batches(batches, batches.index_range());
  }
}

void DrawCacheImpl::free_nodes_with_changed_topology(const bke::pbvh::Tree &pbvh)
{
  /* NOTE: Theoretically we shouldn't need to free batches with a changed triangle count, but
   * currently it's the simplest way to reallocate all the GPU data while keeping everything in a
   * consistent state. */
  IndexMaskMemory memory;
  const IndexMask nodes_to_free = IndexMask::from_bits(dirty_topology_, memory);
  if (nodes_to_free.is_empty()) {
    return;
  }

  dirty_topology_.clear_and_shrink();

  /* Retire borrowing batches before their buffers. */
  free_batches(lines_batches_, nodes_to_free);
  free_batches(lines_batches_coarse_, nodes_to_free);
  for (MutableSpan<gpu::Batch *> batches : tris_batches_.values()) {
    free_batches(batches, nodes_to_free);
  }
  free_ibos(lines_ibos_, nodes_to_free);
  free_ibos(lines_ibos_coarse_, nodes_to_free);
  free_ibos(tris_ibos_, nodes_to_free);
  free_ibos(tris_ibos_coarse_, nodes_to_free);
  if (pbvh.type() == bke::pbvh::Type::BMesh) {
    /* For BMesh, VBOs are only filled with data for visible triangles, and topology can also
     * completely change due to dynamic topology, so VBOs must be rebuilt from scratch. For other
     * types, actual topology doesn't change, and visibility changes are accounted for by the index
     * buffers. */
    for (AttributeData &data : attribute_vbos_.values()) {
      free_vbos(data.vbos, nodes_to_free);
    }
  }
}

BLI_NOINLINE static void ensure_vbos_allocated_mesh(const Object &object,
                                                    const GPUVertFormat &format,
                                                    const IndexMask &node_mask,
                                                    const MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
  node_mask.foreach_index(
      [&](const int i) {
        if (!vbos[i]) {
          vbos[i] = gpu::VertBufPtr(GPU_vertbuf_create_with_format(format));
        }
        GPU_vertbuf_data_alloc(*vbos[i], nodes[i].corners_num());
      },
      exec_mode::grain_size(64));
}

BLI_NOINLINE static void ensure_vbos_allocated_grids(const Object &object,
                                                     const GPUVertFormat &format,
                                                     const BitSpan use_flat_layout,
                                                     const IndexMask &node_mask,
                                                     const MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  const SubdivCCG &subdiv_ccg = *object.runtime->sculpt_session->subdiv_ccg;
  node_mask.foreach_index(
      [&](const int i) {
        if (!vbos[i]) {
          vbos[i] = gpu::VertBufPtr(GPU_vertbuf_create_with_format(format));
        }
        const int verts_per_grid = use_flat_layout[i] ? square_i(subdiv_ccg.grid_size - 1) * 4 :
                                                        square_i(subdiv_ccg.grid_size);
        const int verts_num = nodes[i].grids().size() * verts_per_grid;
        GPU_vertbuf_data_alloc(*vbos[i], verts_num);
      },
      exec_mode::grain_size(64));
}

BLI_NOINLINE static void ensure_vbos_allocated_bmesh(const Object &object,
                                                     const GPUVertFormat &format,
                                                     const IndexMask &node_mask,
                                                     const MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::BMeshNode> nodes = pbvh.nodes<bke::pbvh::BMeshNode>();
  node_mask.foreach_index(
      [&](const int i) {
        if (!vbos[i]) {
          vbos[i] = gpu::VertBufPtr(GPU_vertbuf_create_with_format(format));
        }
        const Set<BMFace *, 0> &faces = BKE_pbvh_bmesh_node_faces(
            &const_cast<bke::pbvh::BMeshNode &>(nodes[i]));
        const int verts_num = count_visible_tris_bmesh(faces) * 3;
        GPU_vertbuf_data_alloc(*vbos[i], verts_num);
      },
      exec_mode::grain_size(64));
}

static void update_positions_mesh(const Object &object,
                                  const IndexMask &node_mask,
                                  MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
  const Mesh &mesh = DRW_object_get_data_for_drawing<Mesh>(object);
  const OffsetIndices<int> faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();
  const Span<float3> vert_positions = bke::pbvh::vert_positions_eval_from_eval(object);
  ensure_vbos_allocated_mesh(object, position_format(), node_mask, vbos);
  node_mask.foreach_index(
      [&](const int i) {
        extract_data_vert_mesh<float3>(
            faces, corner_verts, vert_positions, nodes[i].faces(), *vbos[i]);
      },
      exec_mode::grain_size(1));
}

static void update_normals_mesh(const Object &object,
                                const IndexMask &node_mask,
                                MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
  const Mesh &mesh = DRW_object_get_data_for_drawing<Mesh>(object);
  const OffsetIndices<int> faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();
  const Span<float3> vert_normals = bke::pbvh::vert_normals_eval_from_eval(object);
  const Span<float3> face_normals = bke::pbvh::face_normals_eval_from_eval(object);
  const bke::AttributeAccessor attributes = mesh.attributes();
  /* Sculpt Mesh V3 Local Normals Fix: read only faces in the actual update mask.
   * A VArraySpan may materialize the entire face attribute, including untouched nodes. */
  const VArray<bool> sharp_faces = *attributes.lookup<bool>("sharp_face", bke::AttrDomain::Face);
  ensure_vbos_allocated_mesh(object, normal_format(), node_mask, vbos);
  node_mask.foreach_index(
      [&](const int i) {
        short4 *data = vbos[i]->data<short4>().data();

        for (const int face : nodes[i].faces()) {
          if (!sharp_faces.is_empty() && sharp_faces[face]) {
            const int face_size = faces[face].size();
            std::fill_n(data, face_size, normal_float_to_short(face_normals[face]));
            data += face_size;
          }
          else {
            for (const int vert : corner_verts.slice(faces[face])) {
              *data = normal_float_to_short(vert_normals[vert]);
              data++;
            }
          }
        }
      },
      exec_mode::grain_size(1));
}

BLI_NOINLINE static void update_masks_mesh(const Object &object,
                                           const OrigMeshData &orig_mesh_data,
                                           const IndexMask &node_mask,
                                           MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
  const Mesh &mesh = DRW_object_get_data_for_drawing<Mesh>(object);
  const OffsetIndices<int> faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();
  const VArraySpan mask = *orig_mesh_data.attributes.lookup<float>(".sculpt_mask",
                                                                   bke::AttrDomain::Point);
  ensure_vbos_allocated_mesh(object, mask_format(), node_mask, vbos);
  if (!mask.is_empty()) {
    node_mask.foreach_index(
        [&](const int i) {
          float *data = vbos[i]->data<float>().data();
          for (const int face : nodes[i].faces()) {
            for (const int vert : corner_verts.slice(faces[face])) {
              *data = mask[vert];
              data++;
            }
          }
        },
        exec_mode::grain_size(1));
  }
  else {
    node_mask.foreach_index([&](const int i) { vbos[i]->data<float>().fill(0.0f); },
                            exec_mode::grain_size(64));
  }
}

BLI_NOINLINE static void update_face_sets_mesh(const Object &object,
                                               const OrigMeshData &orig_mesh_data,
                                               const IndexMask &node_mask,
                                               MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
  const Mesh &mesh = DRW_object_get_data_for_drawing<Mesh>(object);
  const OffsetIndices<int> faces = mesh.faces();
  const int color_default = orig_mesh_data.face_set_default;
  const int color_seed = orig_mesh_data.face_set_seed;
  const VArraySpan face_sets = *orig_mesh_data.attributes.lookup<int>(".sculpt_face_set",
                                                                      bke::AttrDomain::Face);
  /* L0 display samples the shared face center: CCG (0,0).
   * Categorical IDs may disagree between corner grids; use the first corner
   * deterministically. Never replace the stored base attribute or HR master. */
  const MultiresModifierData *l0_master=nullptr;
  if (bke::facesets_rc1::enabled() && object.modifiers.is_single()) {
    const auto *md=static_cast<const ModifierData *>(object.modifiers.first);
    if (md->type==eModifierType_Multires) {
      const ModifierData *source_md=BKE_modifier_get_original(&object,const_cast<ModifierData *>(md));
      if (!source_md) { source_md=md; }
      const auto *candidate=reinterpret_cast<const MultiresModifierData *>(source_md);
      const Mesh &original_mesh=*id_cast<const Mesh *>(object.data);
      if (candidate->sculptlvl==0 &&
          (md->mode&eModifierMode_Realtime) && !(md->mode&eModifierMode_DisableTemporary) &&
          mesh.corners_num==original_mesh.corners_num && mesh.faces_num==original_mesh.faces_num &&
          bke::facesets_rc1::master_valid(object,original_mesh,*candidate)) {
        l0_master=candidate;
      }
    }
  }
  ensure_vbos_allocated_mesh(object, face_set_format(), node_mask, vbos);
  if (!face_sets.is_empty() || l0_master) {
    node_mask.foreach_index(
        [&](const int i) {
          uchar4 *data = vbos[i]->data<uchar4>().data();
          for (const int face : nodes[i].faces()) {
            int id = face_sets.is_empty()?color_default:face_sets[face];
            if (l0_master && !faces[face].is_empty()) {
              const auto &grid=l0_master->sculpt_face_set_grids[faces[face].start()];
              id=grid.ids?grid.ids[0]:grid.uniform_id;
            }

            uchar4 fset_color(UCHAR_MAX);
            if (id != color_default) {
              BKE_paint_face_set_overlay_color_get(id, color_seed, fset_color);
            }
            else {
              /* Skip for the default color face set to render it white. */
              fset_color[0] = fset_color[1] = fset_color[2] = UCHAR_MAX;
            }

            const int face_size = faces[face].size();
            std::fill_n(data, face_size, fset_color);
            data += face_size;
          }
        },
        exec_mode::grain_size(1));
  }
  else {
    node_mask.foreach_index([&](const int i) { vbos[i]->data<uchar4>().fill(uchar4(255)); },
                            exec_mode::grain_size(64));
  }
}

BLI_NOINLINE static void update_generic_attribute_mesh(const Object &object,
                                                       const OrigMeshData &orig_mesh_data,
                                                       const IndexMask &node_mask,
                                                       const StringRef name,
                                                       MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
  const Mesh &mesh = DRW_object_get_data_for_drawing<Mesh>(object);
  const OffsetIndices<int> faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();
  const bke::AttributeAccessor attributes = orig_mesh_data.attributes;
  const bke::GAttributeReader attr = attributes.lookup(name);
  if (!attr || attr.domain == bke::AttrDomain::Edge) {
    return;
  }
  const bke::AttrType data_type = bke::cpp_type_to_attribute_type(attr.varray.type());
  ensure_vbos_allocated_mesh(
      object, attribute_format(orig_mesh_data, name, data_type), node_mask, vbos);
  node_mask.foreach_index(
      [&](const int i) {
        bke::attribute_math::to_static_type(attr.varray.type(), [&]<typename T>() {
          if constexpr (!std::is_void_v<typename AttributeConverter<T>::VBOType>) {
            const VArraySpan<T> src = attr.varray.typed<T>();
            switch (attr.domain) {
              case bke::AttrDomain::Point:
                extract_data_vert_mesh<T>(faces, corner_verts, src, nodes[i].faces(), *vbos[i]);
                break;
              case bke::AttrDomain::Face:
                extract_data_face_mesh<T>(faces, src, nodes[i].faces(), *vbos[i]);
                break;
              case bke::AttrDomain::Corner:
                extract_data_corner_mesh<T>(faces, src, nodes[i].faces(), *vbos[i]);
                break;
              default:
                BLI_assert_unreachable();
            }
          }
        });
      },
      exec_mode::grain_size(1));
}

BLI_NOINLINE static void fill_positions_grids(const Object &object,
                                              const BitSpan use_flat_layout,
                                              const IndexMask &node_mask,
                                              const MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  const SubdivCCG &subdiv_ccg = *object.runtime->sculpt_session->subdiv_ccg;
  const Span<float3> positions = subdiv_ccg.positions;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
  ensure_vbos_allocated_grids(object, position_format(), use_flat_layout, node_mask, vbos);
  node_mask.foreach_index(
      [&](const int i) {
        float3 *data = vbos[i]->data<float3>().data();
        if (use_flat_layout[i]) {
          const int grid_size_1 = key.grid_size - 1;
          for (const int grid : nodes[i].grids()) {
            const Span<float3> grid_positions = positions.slice(bke::ccg::grid_range(key, grid));
            for (int y = 0; y < grid_size_1; y++) {
              for (int x = 0; x < grid_size_1; x++) {
                *data = grid_positions[CCG_grid_xy_to_index(key.grid_size, x, y)];
                data++;
                *data = grid_positions[CCG_grid_xy_to_index(key.grid_size, x + 1, y)];
                data++;
                *data = grid_positions[CCG_grid_xy_to_index(key.grid_size, x + 1, y + 1)];
                data++;
                *data = grid_positions[CCG_grid_xy_to_index(key.grid_size, x, y + 1)];
                data++;
              }
            }
          }
        }
        else {
          for (const int grid : nodes[i].grids()) {
            const Span<float3> grid_positions = positions.slice(bke::ccg::grid_range(key, grid));
            std::copy_n(grid_positions.data(), grid_positions.size(), data);
            data += grid_positions.size();
          }
        }
      },
      exec_mode::grain_size(1));
}

BLI_NOINLINE static void fill_normals_grids(const Object &object,
                                            const OrigMeshData &orig_mesh_data,
                                            const BitSpan use_flat_layout,
                                            const IndexMask &node_mask,
                                            const MutableSpan<gpu::VertBufPtr> vbos,
                                            XperfDrawNormalSnapshots &snapshots)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  const SubdivCCG &subdiv_ccg = *object.runtime->sculpt_session->subdiv_ccg;
  const Span<float3> positions = subdiv_ccg.positions;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
  const Span<int> grid_to_face_map = subdiv_ccg.grid_to_face_map;
  const bke::AttributeAccessor attributes = orig_mesh_data.attributes;
  const VArraySpan sharp_faces = *attributes.lookup<bool>("sharp_face", bke::AttrDomain::Face);
  ensure_vbos_allocated_grids(object, normal_format(), use_flat_layout, node_mask, vbos);
  std::atomic<int> normal_quota{xperf_normal_draw_quota()};
  node_mask.foreach_index(
      [&](const int i) {
        short4 *data = vbos[i]->data<short4>().data();

        if (use_flat_layout[i]) {
          const int grid_size_1 = key.grid_size - 1;
          for (const int grid : nodes[i].grids()) {
            const Span<float3> grid_positions = positions.slice(bke::ccg::grid_range(key, grid));
            if (!sharp_faces.is_empty() && sharp_faces[grid_to_face_map[grid]]) {
              for (int y = 0; y < grid_size_1; y++) {
                for (int x = 0; x < grid_size_1; x++) {
                  float3 no;
                  normal_quad_v3(no,
                                 grid_positions[CCG_grid_xy_to_index(key.grid_size, x, y + 1)],
                                 grid_positions[CCG_grid_xy_to_index(key.grid_size, x + 1, y + 1)],
                                 grid_positions[CCG_grid_xy_to_index(key.grid_size, x + 1, y)],
                                 grid_positions[CCG_grid_xy_to_index(key.grid_size, x, y)]);
                  std::fill_n(data, 4, normal_float_to_short(no));
                  data += 4;
                }
              }
            }
            else {
              std::unique_ptr<float3[]> normal_scratch;
              const Span<float3> grid_normals = xperf_normal_grid_for_draw(
                  subdiv_ccg, grid, grid_positions, normal_scratch, normal_quota, snapshots);
              for (int y = 0; y < grid_size_1; y++) {
                for (int x = 0; x < grid_size_1; x++) {
                  /* Quad duplication is a storage layout, not a flat-shading request. */
                  *data++ = normal_float_to_short(
                      grid_normals[CCG_grid_xy_to_index(key.grid_size, x, y)]);
                  *data++ = normal_float_to_short(
                      grid_normals[CCG_grid_xy_to_index(key.grid_size, x + 1, y)]);
                  *data++ = normal_float_to_short(
                      grid_normals[CCG_grid_xy_to_index(key.grid_size, x + 1, y + 1)]);
                  *data++ = normal_float_to_short(
                      grid_normals[CCG_grid_xy_to_index(key.grid_size, x, y + 1)]);
                }
              }
            }
          }
        }
        else {
          /* The non-flat VBO layout does not support sharp faces. */
          for (const int grid : nodes[i].grids()) {
            std::unique_ptr<float3[]> normal_scratch;
            const Span<float3> grid_positions = positions.slice(bke::ccg::grid_range(key, grid));
            for (const float3 &normal : xperf_normal_grid_for_draw(
                     subdiv_ccg, grid, grid_positions, normal_scratch, normal_quota, snapshots)) {
              *data = normal_float_to_short(normal);
              data++;
            }
          }
        }
      },
      exec_mode::grain_size(1));
}

BLI_NOINLINE static void fill_masks_grids(const Object &object,
                                          const BitSpan use_flat_layout,
                                          const IndexMask &node_mask,
                                          const MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  const SubdivCCG &subdiv_ccg = *object.runtime->sculpt_session->subdiv_ccg;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
  const Span<float> masks = subdiv_ccg.masks;
  ensure_vbos_allocated_grids(object, mask_format(), use_flat_layout, node_mask, vbos);
  if (!masks.is_empty()) {
    node_mask.foreach_index(
        [&](const int i) {
          float *data = vbos[i]->data<float>().data();
          if (use_flat_layout[i]) {
            const int grid_size_1 = key.grid_size - 1;
            for (const int grid : nodes[i].grids()) {
              const Span<float> grid_masks = masks.slice(bke::ccg::grid_range(key, grid));
              for (int y = 0; y < grid_size_1; y++) {
                for (int x = 0; x < grid_size_1; x++) {
                  *data = grid_masks[CCG_grid_xy_to_index(key.grid_size, x, y)];
                  data++;
                  *data = grid_masks[CCG_grid_xy_to_index(key.grid_size, x + 1, y)];
                  data++;
                  *data = grid_masks[CCG_grid_xy_to_index(key.grid_size, x + 1, y + 1)];
                  data++;
                  *data = grid_masks[CCG_grid_xy_to_index(key.grid_size, x, y + 1)];
                  data++;
                }
              }
            }
          }
          else {
            for (const int grid : nodes[i].grids()) {
              const Span<float> grid_masks = masks.slice(bke::ccg::grid_range(key, grid));
              std::copy_n(grid_masks.data(), grid_masks.size(), data);
              data += grid_masks.size();
            }
          }
        },
        exec_mode::grain_size(1));
  }
  else {
    node_mask.foreach_index([&](const int i) { vbos[i]->data<float>().fill(0.0f); },
                            exec_mode::grain_size(64));
  }
}

BLI_NOINLINE static void fill_face_sets_grids(const Object &object,
                                              const OrigMeshData &orig_mesh_data,
                                              const BitSpan use_flat_layout,
                                              const IndexMask &node_mask,
                                              const MutableSpan<gpu::VertBufPtr> vbos)
{
  const bool quad_face_sets=facesets_quad_display_v06c(object);
  const bool t09_quad_layout = facesets_quad_layout_t09(object);
  const bool rc1_quad_layout = facesets_quad_layout_rc1(object);
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  const SubdivCCG &subdiv_ccg = *object.runtime->sculpt_session->subdiv_ccg;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
  const int color_default = orig_mesh_data.face_set_default;
  const int color_seed = orig_mesh_data.face_set_seed;
  const Span<int> grid_to_face_map = subdiv_ccg.grid_to_face_map;
  const bke::AttributeAccessor attributes = orig_mesh_data.attributes;
  const MultiresModifierData *mmd = object.runtime->sculpt_session->multires_modifier;
  /* V05 data probe: master drawing is a separately enabled read-only path. */
  const char *probe=std::getenv("BLENDER_FACESETS_BRUSH_V05");
  const char *display=std::getenv("BLENDER_FACESETS_DISPLAY_V05");
  if (probe && probe[0]=='1' && probe[1]=='\0' &&
      !(display && display[0]=='1' && display[1]=='\0')) {
    mmd=nullptr;
  }
  /* V18B1: read-only preview on existing flat nodes at the retained level.
   * Do not change geometry/index layout or the persistent sample master. */
  const char *preview_env = std::getenv("BLENDER_MULTIRES_FACESETS_QUAD_PREVIEW_V18");
  const bool quad_preview = preview_env && std::strcmp(preview_env, "1") == 0 &&
                            mmd && mmd->sculpt_face_set_grids &&
                            mmd->sculpt_face_set_level == key.level &&
                            bke::facesets_quad_v18::supported_side(key.grid_size);
  ensure_vbos_allocated_grids(object, face_set_format(), use_flat_layout, node_mask, vbos);
  /* FACESETS_HR_DISPLAY_V04: the categorical HR master is authoritative even
   * when no coarse attribute exists. Never synthesize base IDs while drawing. */
  const VArray<int> face_sets = *attributes.lookup<int>(".sculpt_face_set",
                                                       bke::AttrDomain::Face);
  if (face_sets || (mmd && mmd->sculpt_face_set_grids)) {
    node_mask.foreach_index(
        [&](const int i) {
          const Span<int> grids = nodes[i].grids();
          uchar4 *data = vbos[i]->data<uchar4>().data();
          for (const int grid : grids) {
            const int fallback = face_sets ? face_sets[grid_to_face_map[grid]] : color_default;
            auto color_for_xy = [&](const int x, const int y) {
              const float u = key.grid_size > 1 ? float(x) / float(key.grid_size - 1) : 0.0f;
              const float v = key.grid_size > 1 ? float(y) / float(key.grid_size - 1) : 0.0f;
              const int fset = (mmd && mmd->sculpt_face_set_grids) ?
                                   bke::multires_layers::faceset_sample(
                                       *mmd, grid, u, v, fallback) :
                                   fallback;
              uchar4 color{UCHAR_MAX};
              if (fset != color_default) {
                BKE_paint_face_set_overlay_color_get(fset, color_seed, color);
              }
              return color;
            };

            if (use_flat_layout[i]) {
              const bool preview_grid = quad_preview && grid >= 0 &&
                  grid < mmd->sculpt_face_set_grids_num &&
                  mmd->sculpt_face_set_grids[grid].storage_version == 0 &&
                  (!mmd->sculpt_face_set_grids[grid].ids ||
                   (mmd->sculpt_face_set_grids[grid].level == key.level &&
                    mmd->sculpt_face_set_grids[grid].totid == key.grid_area));
              for (int y = 0; y < key.grid_size - 1; y++) {
                for (int x = 0; x < key.grid_size - 1; x++) {
                  if (preview_grid && !quad_face_sets) {
                    const auto &stored = mmd->sculpt_face_set_grids[grid];
                    const int index = bke::facesets_quad_v18::legacy_sample_index(
                        key.grid_size, key.grid_size, x, y);
                    const int id = stored.ids ? stored.ids[index] : stored.uniform_id;
                    uchar4 color{UCHAR_MAX};
                    if (id != color_default) {
                      BKE_paint_face_set_overlay_color_get(id, color_seed, color);
                    }
                    std::fill_n(data, 4, color);
                    data += 4;
                  }
                  else if ((quad_face_sets || t09_quad_layout) && mmd && mmd->sculpt_face_set_grids &&
                           grid >= 0 && grid < mmd->sculpt_face_set_grids_num &&
                           mmd->sculpt_face_set_level >= 1 && mmd->sculpt_face_set_level <= 8 &&
                           mmd->sculpt_face_set_grids[grid].storage_version == 0 &&
                           mmd->sculpt_face_set_grids[grid].level == mmd->sculpt_face_set_level) {
                    const auto &stored=mmd->sculpt_face_set_grids[grid];
                    const int master_side=bke::subdiv::grid_size_from_level(mmd->sculpt_face_set_level);
                    const int index = bke::facesets_quad_v18::legacy_sample_index(
                        key.grid_size, master_side, x, y);
                    /* T10: duplicated T09 layout and the shared first-vertex
                     * overlay use the same aligned lower-coordinate anchor.
                     * V06C keeps its historical center preview. Neither is
                     * authoritative for a mixed retained footprint. */
                    const int anchor = t09_quad_layout ?
                        bke::facesets_quad_v18::cell_preview_anchor(
                            stored.storage_version,
                            {master_side, stored.uniform_id, stored.ids, stored.totid},
                            key.grid_size, x, y) : 0;
                    const int id = t09_quad_layout ? (anchor > 0 ? anchor : fallback) :
                        (stored.ids ?
                           (index >= 0 && stored.totid == master_side * master_side &&
                            index < stored.totid ? stored.ids[index] : fallback) :
                           stored.uniform_id);
                    uchar4 color{UCHAR_MAX};
                    if (id!=color_default) { BKE_paint_face_set_overlay_color_get(id,color_seed,color); }
                    /* Every provoking vertex now carries the same categorical ID. */
                    std::fill_n(data,4,color);data+=4;
                  }
                  else {
                    if (mmd && mmd->sculpt_face_set_grids && rc1_quad_layout) {
                      /* RC1 already uses a flat quad layout. Keep both GPU triangles
                       * categorical even when the retained-level preview is disabled. */
                      const int master_side = bke::subdiv::grid_size_from_level(
                          mmd->sculpt_face_set_level);
                      const int index = bke::facesets_quad_v18::legacy_sample_index(
                          key.grid_size, master_side, x, y);
                      uchar4 color = color_for_xy(x, y);
                      if (index >= 0 && grid >= 0 && grid < mmd->sculpt_face_set_grids_num) {
                        const auto &stored = mmd->sculpt_face_set_grids[grid];
                        if (stored.storage_version == 0 &&
                            (!stored.ids || (stored.level == mmd->sculpt_face_set_level &&
                                             index < stored.totid))) {
                          const int id = stored.ids ? stored.ids[index] : stored.uniform_id;
                          color = uchar4{UCHAR_MAX};
                          if (id != color_default) {
                            BKE_paint_face_set_overlay_color_get(id, color_seed, color);
                          }
                        }
                      }
                      std::fill_n(data, 4, color);
                      data += 4;
                    }
                    else {
                      *data++ = color_for_xy(x, y);
                      *data++ = color_for_xy(x + 1, y);
                      *data++ = color_for_xy(x + 1, y + 1);
                      *data++ = color_for_xy(x, y + 1);
                    }
                  }
                }
              }
            }
            else {
              for (int y = 0; y < key.grid_size; y++) {
                for (int x = 0; x < key.grid_size; x++) {
                  *data++ = color_for_xy(x, y);
                }
              }
            }
          }
        },
        exec_mode::grain_size(1));
  }
  else {
    node_mask.foreach_index([&](const int i) { vbos[i]->data<uchar4>().fill(uchar4{UCHAR_MAX}); },
                            exec_mode::grain_size(1));
  }
}

static const MultiresModifierData *polypaint_source_modifier(const Object &object)
{
  const SculptSession *session=object.runtime->sculpt_session;
  if(!session)return nullptr;
  const SculptSession &ss = *session;
  const MultiresModifierData *mmd = ss.multires_modifier;
  if (!mmd) {
    /* At L0 there is no CCG and ss.multires_modifier can be null. The
     * persistent original modifier still owns exactly the same HR master. */
    if (!bke::multires_polypaint_l0_v04d::enabled() || !object.modifiers.is_single()) {
      return nullptr;
    }
    const ModifierData *md=static_cast<const ModifierData *>(object.modifiers.first);
    if (md->type!=eModifierType_Multires || !(md->mode&eModifierMode_Realtime) ||
        (md->mode&eModifierMode_DisableTemporary)) {
      return nullptr;
    }
    mmd=reinterpret_cast<const MultiresModifierData *>(md);
    if(mmd->sculptlvl!=0 || mmd->totlvl<1 || mmd->totlvl>13 ||
       (mmd->flags&eMultiresModifierFlag_UseSculptBaseMesh)) {
      return nullptr;
    }
  }

  /* The persistent Polypaint master belongs to the original modifier, not the
   * evaluated copy. Prefer it whenever available, including after an undo or a
   * newly painted stroke. A stale evaluated grid directory must not mask the
   * current original data. */
  ModifierData *orig_md = BKE_modifier_get_original(
      &object, const_cast<ModifierData *>(&mmd->modifier));
  if (orig_md && orig_md->type == eModifierType_Multires) {
    mmd = reinterpret_cast<MultiresModifierData *>(orig_md);
  }
  return mmd;
}

static float4 sample_polypaint_grid_color(const MultiresColorGrid *grid,
                                         const int grid_size,
                                         const int index)
{
  const float4 white(1.0f);
  if (!grid || !grid->colors || grid->level < 1 || grid->level > 13 || grid_size < 2 ||
      grid_size > bke::subdiv::grid_size_from_level(13) || index < 0 ||
      index >= grid_size * grid_size)
  {
    return white;
  }

  const int stored_size = bke::subdiv::grid_size_from_level(grid->level);
  if (grid->totcolor != stored_size * stored_size) {
    return white;
  }
  if (stored_size == grid_size) {
    /* Preserve the fast exact-resolution path: no interpolation and no per-vertex
     * sampling work at the common case of millions of CCG samples. */
    return float4(grid->colors[index]);
  }

  /* Use the BKE V0.1b master reader for cross-level colors. This centralizes
   * metadata validation and keeps shader/viewport sampling consistent. */
  const float u = float(index % grid_size) / float(grid_size - 1);
  const float v = float(index / grid_size) / float(grid_size - 1);
  float rgba[4];
  if (!bke::multires_layers::polypaint_sample_grid(*grid, u, v, rgba)) {
    return white;
  }
  return float4(rgba[0], rgba[1], rgba[2], rgba[3]);
}

/* Base mesh color fallback for Multires grids that do not have a painted
 * Polypaint master yet. Grid (0,0) is the coarse-face center, (1,0) is
 * the forward edge midpoint, (0,1) the previous edge midpoint, and
 * (1,1) is the original coarse corner.  Using the same face center for
 * every grid in a face keeps colors continuous along internal seams. */
struct PolypaintBaseColorPatch {
  float4 center = float4(1.0f);
  float4 next_edge = float4(1.0f);
  float4 prev_edge = float4(1.0f);
  float4 corner = float4(1.0f);
  bool valid = false;
};

static float4 polypaint_base_to_float4(const ColorGeometry4f &value)
{
  return float4(value.r, value.g, value.b, value.a);
}

static PolypaintBaseColorPatch polypaint_base_patch(
    const SubdivCCG &subdiv_ccg,
    const VArray<ColorGeometry4f> &corner_colors,
    const int grid_index)
{
  PolypaintBaseColorPatch patch;
  if (!corner_colors || grid_index < 0 || grid_index >= subdiv_ccg.grid_to_face_map.size()) {
    return patch;
  }
  const int face_index = subdiv_ccg.grid_to_face_map[grid_index];
  if (face_index < 0 || face_index >= subdiv_ccg.faces.size()) {
    return patch;
  }
  const IndexRange face = subdiv_ccg.faces[face_index];
  const int start = face.start();
  const int count = face.size();
  if (count < 3 || grid_index < start || grid_index >= start + count ||
      start + count > corner_colors.size())
  {
    return patch;
  }

  const int local = grid_index - start;
  const int next = start + ((local + 1) % count);
  const int prev = start + ((local + count - 1) % count);
  patch.corner = polypaint_base_to_float4(corner_colors[grid_index]);
  patch.next_edge = (patch.corner + polypaint_base_to_float4(corner_colors[next])) * 0.5f;
  patch.prev_edge = (patch.corner + polypaint_base_to_float4(corner_colors[prev])) * 0.5f;
  patch.center = float4(0.0f);
  for (const int corner : face) {
    patch.center += polypaint_base_to_float4(corner_colors[corner]);
  }
  patch.center /= float(count);
  patch.valid = true;
  return patch;
}

static float4 sample_polypaint_base_patch(const PolypaintBaseColorPatch &patch,
                                         const int grid_size,
                                         const int index)
{
  if (!patch.valid || grid_size < 2) {
    return float4(1.0f);
  }
  const float u = float(index % grid_size) / float(grid_size - 1);
  const float v = float(index / grid_size) / float(grid_size - 1);
  return patch.center * ((1.0f - u) * (1.0f - v)) +
         patch.next_edge * (u * (1.0f - v)) +
         patch.prev_edge * ((1.0f - u) * v) +
         patch.corner * (u * v);
}

/* L0 uses the original Polypaint master, just like the Grids renderer.
 * The cage has no internal grid vertices: restrict each corner patch to its
 * area-mean RGBA for display. This never writes the mesh color attribute. */
BLI_NOINLINE static void fill_polypaint_mesh_l0_v04d(const Object &object,
                                                    const OrigMeshData &orig_mesh_data,
                                                    const GenericRequest &request,
                                                    const IndexMask &node_mask,
                                                    const MutableSpan<gpu::VertBufPtr> vbos)
{
  const Mesh &mesh=DRW_object_get_data_for_drawing<Mesh>(object);
  const auto faces=mesh.faces();
  const auto &tree=*bke::object::pbvh_get(object);
  const auto nodes=tree.nodes<bke::pbvh::MeshNode>();
  const auto *source=polypaint_source_modifier(object);
  MultiresModifierData view{};
  const std::string name(request);
  const auto *mmd=source && bke::multires_layers::polypaint_attribute_view(*source,name.c_str(),view) &&
      view.sculpt_color_grids_num==mesh.corners_num ? &view : nullptr;
  const VArray<ColorGeometry4f> base_colors=
      *orig_mesh_data.attributes.lookup<ColorGeometry4f>(request,bke::AttrDomain::Corner);
  auto base_color=[&](int corner){
    if(!base_colors)return float4(1.f);
    const auto value=base_colors[corner];return float4(value.r,value.g,value.b,value.a);
  };
  ensure_vbos_allocated_mesh(object,
      attribute_format(orig_mesh_data,request,bke::AttrType::ColorFloat),node_mask,vbos);
  std::atomic<int64_t> sampled{0},fallbacks{0};
  node_mask.foreach_index([&](int n){
    float4 *dst=vbos[n]->data<float4>().data();
    int64_t local_sampled=0,local_fallback=0;
    for(int face:nodes[n].faces()){
      const auto corners=faces[face];
      float4 center(0.f);
      for(int corner:corners)center+=base_color(corner)/float(corners.size());
      for(int j=0;j<corners.size();j++){
        const int corner=corners[j];
        const auto a=base_color(corner),b=base_color(corners[(j+1)%corners.size()]),
                   d=base_color(corners[(j+corners.size()-1)%corners.size()]);
        const float4 implicit_mean=center*.25f+a*.5f+(b+d)*.125f;
        const auto *grid=mmd && mmd->sculpt_color_grids ? &mmd->sculpt_color_grids[corner] : nullptr;
        float4 color;
        const bool used=bke::multires_polypaint_l0_v04d::restrict_grid(
            grid?grid->colors:nullptr,grid?grid->level:0,grid?grid->totcolor:0,implicit_mean,color);
        *dst++=color;local_sampled+=used;local_fallback+=!used;
      }
    }
    sampled.fetch_add(local_sampled,std::memory_order_relaxed);
    fallbacks.fetch_add(local_fallback,std::memory_order_relaxed);
  },exec_mode::grain_size(1));
  const char *trace=std::getenv("BLENDER_SCULPT_POLYPAINT_L0_TRACE");
  if(trace && std::strcmp(trace,"1")==0){
    std::printf("[POLYPAINT_L0_DRAW_V04D] nodes=%lld master_corners=%lld implicit_corners=%lld\n",
      (long long)node_mask.size(),(long long)sampled.load(),(long long)fallbacks.load());
    std::fflush(stdout);
  }
}

BLI_NOINLINE static void fill_polypaint_grids(const Object &object,
                                              const OrigMeshData &orig_mesh_data,
                                              const GenericRequest &request,
                                              const BitSpan use_flat_layout,
                                              const IndexMask &node_mask,
                                              const MutableSpan<gpu::VertBufPtr> vbos)
{
  const SculptSession &ss = *object.runtime->sculpt_session;
  const MultiresModifierData *source = polypaint_source_modifier(object);
  MultiresModifierData view{};
  const std::string attribute_name(request);
  const MultiresModifierData *mmd = source &&
      bke::multires_layers::polypaint_attribute_view(*source, attribute_name.c_str(), view) ?
      &view : nullptr;
  const SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
  /* AttributeAccessor can adapt both FLOAT_COLOR and BYTE_COLOR from the
   * point/corner domain to a CORNER float-color view.  No source data is
   * modified, and the view is used only while filling these VBOs. */
  const VArray<ColorGeometry4f> base_colors =
      *orig_mesh_data.attributes.lookup<ColorGeometry4f>(request, bke::AttrDomain::Corner);
  ensure_vbos_allocated_grids(object,
                              attribute_format(orig_mesh_data, request, bke::AttrType::ColorFloat),
                              use_flat_layout,
                              node_mask,
                              vbos);
  node_mask.foreach_index(
      [&](const int node_index) {
        float4 *data = vbos[node_index]->data<float4>().data();
        for (const int grid : nodes[node_index].grids()) {
          const MultiresColorGrid *color_grid =
              mmd && mmd->sculpt_color_grids && grid >= 0 &&
                      grid < mmd->sculpt_color_grids_num ?
                  &mmd->sculpt_color_grids[grid] :
                  nullptr;
          /* Never allocate or mutate a Polypaint master just to display
           * the base attribute: an unpainted object must render the base
           * colors, not a flat white grid. */
          const bool has_master = color_grid && color_grid->colors;
          const PolypaintBaseColorPatch base_patch = has_master ?
              PolypaintBaseColorPatch{} :
              polypaint_base_patch(subdiv_ccg, base_colors, grid);
          const auto sample = [&](const int index) -> float4 {
            return has_master ? sample_polypaint_grid_color(color_grid, key.grid_size, index) :
                                sample_polypaint_base_patch(base_patch, key.grid_size, index);
          };
          if (use_flat_layout[node_index]) {
            for (int y = 0; y < key.grid_size - 1; y++) {
              for (int x = 0; x < key.grid_size - 1; x++) {
                const int indices[4] = {CCG_grid_xy_to_index(key.grid_size, x, y),
                                        CCG_grid_xy_to_index(key.grid_size, x + 1, y),
                                        CCG_grid_xy_to_index(key.grid_size, x + 1, y + 1),
                                        CCG_grid_xy_to_index(key.grid_size, x, y + 1)};
                for (const int index : indices) {
                  *data++ = sample(index);
                }
              }
            }
          }
          else {
            const int area = key.grid_size * key.grid_size;
            for (int i = 0; i < area; i++) {
              *data++ = sample(i);
            }
          }
        }
      },
      exec_mode::grain_size(1));
}

BLI_NOINLINE static void update_positions_bmesh(const Object &object,
                                                const IndexMask &node_mask,
                                                const MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::BMeshNode> nodes = pbvh.nodes<bke::pbvh::BMeshNode>();
  ensure_vbos_allocated_bmesh(object, position_format(), node_mask, vbos);
  node_mask.foreach_index(
      [&](const int i) {
        float3 *data = vbos[i]->data<float3>().data();
        for (const BMFace *face :
             BKE_pbvh_bmesh_node_faces(&const_cast<bke::pbvh::BMeshNode &>(nodes[i])))
        {
          if (BM_elem_flag_test(face, BM_ELEM_HIDDEN)) {
            continue;
          }
          const BMLoop *l = face->l_first;
          *data = l->prev->v->co;
          data++;
          *data = l->v->co;
          data++;
          *data = l->next->v->co;
          data++;
        }
      },
      exec_mode::grain_size(1));
}

BLI_NOINLINE static void update_normals_bmesh(const Object &object,
                                              const IndexMask &node_mask,
                                              const MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::BMeshNode> nodes = pbvh.nodes<bke::pbvh::BMeshNode>();
  ensure_vbos_allocated_bmesh(object, normal_format(), node_mask, vbos);
  node_mask.foreach_index(
      [&](const int i) {
        short4 *data = vbos[i]->data<short4>().data();
        for (const BMFace *face :
             BKE_pbvh_bmesh_node_faces(&const_cast<bke::pbvh::BMeshNode &>(nodes[i])))
        {
          if (BM_elem_flag_test(face, BM_ELEM_HIDDEN)) {
            continue;
          }
          if (BM_elem_flag_test(face, BM_ELEM_SMOOTH)) {
            const BMLoop *l = face->l_first;
            *data = normal_float_to_short(l->prev->v->no);
            data++;
            *data = normal_float_to_short(l->v->no);
            data++;
            *data = normal_float_to_short(l->next->v->no);
            data++;
          }
          else {
            std::fill_n(data, 3, normal_float_to_short(face->no));
            data += 3;
          }
        }
      },
      exec_mode::grain_size(1));
}

BLI_NOINLINE static void update_masks_bmesh(const Object &object,
                                            const IndexMask &node_mask,
                                            const MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::BMeshNode> nodes = pbvh.nodes<bke::pbvh::BMeshNode>();
  const BMesh &bm = *object.runtime->sculpt_session->bm;
  const int cd_offset = CustomData_get_offset_named(&bm.vdata, CD_PROP_FLOAT, ".sculpt_mask");
  ensure_vbos_allocated_bmesh(object, mask_format(), node_mask, vbos);
  if (cd_offset != -1) {
    node_mask.foreach_index(
        [&](const int i) {
          float *data = vbos[i]->data<float>().data();
          for (const BMFace *face :
               BKE_pbvh_bmesh_node_faces(&const_cast<bke::pbvh::BMeshNode &>(nodes[i])))
          {
            if (BM_elem_flag_test(face, BM_ELEM_HIDDEN)) {
              continue;
            }
            const BMLoop *l = face->l_first;
            *data = bmesh_cd_vert_get<float>(*l->prev->v, cd_offset);
            data++;
            *data = bmesh_cd_vert_get<float>(*l->v, cd_offset);
            data++;
            *data = bmesh_cd_vert_get<float>(*l->next->v, cd_offset);
            data++;
          }
        },
        exec_mode::grain_size(1));
  }
  else {
    node_mask.foreach_index([&](const int i) { vbos[i]->data<float>().fill(0.0f); },
                            exec_mode::grain_size(64));
  }
}

BLI_NOINLINE static void update_face_sets_bmesh(const Object &object,
                                                const OrigMeshData &orig_mesh_data,
                                                const IndexMask &node_mask,
                                                const MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::BMeshNode> nodes = pbvh.nodes<bke::pbvh::BMeshNode>();
  const BMesh &bm = *object.runtime->sculpt_session->bm;
  const int color_default = orig_mesh_data.face_set_default;
  const int color_seed = orig_mesh_data.face_set_seed;
  const int offset = CustomData_get_offset_named(&bm.pdata, CD_PROP_INT32, ".sculpt_face_set");
  ensure_vbos_allocated_bmesh(object, face_set_format(), node_mask, vbos);
  if (offset != -1) {
    node_mask.foreach_index(
        [&](const int i) {
          uchar4 *data = vbos[i]->data<uchar4>().data();
          for (const BMFace *face :
               BKE_pbvh_bmesh_node_faces(&const_cast<bke::pbvh::BMeshNode &>(nodes[i])))
          {
            if (BM_elem_flag_test(face, BM_ELEM_HIDDEN)) {
              continue;
            }
            uchar4 color{UCHAR_MAX};
            const int fset = bmesh_cd_face_get<int>(*face, offset);
            if (fset != color_default) {
              BKE_paint_face_set_overlay_color_get(fset, color_seed, color);
            }
            std::fill_n(data, 3, color);
            data += 3;
          }
        },
        exec_mode::grain_size(1));
  }
  else {
    node_mask.foreach_index([&](const int i) { vbos[i]->data<uchar4>().fill(uchar4(255)); },
                            exec_mode::grain_size(64));
  }
}

BLI_NOINLINE static void update_generic_attribute_bmesh(const Object &object,
                                                        const OrigMeshData &orig_mesh_data,
                                                        const IndexMask &node_mask,
                                                        const StringRef name,
                                                        const MutableSpan<gpu::VertBufPtr> vbos)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Span<bke::pbvh::BMeshNode> nodes = pbvh.nodes<bke::pbvh::BMeshNode>();
  const BMesh &bm = *object.runtime->sculpt_session->bm;
  const BMDataLayerLookup attr = BM_data_layer_lookup(bm, name);
  if (attr.domain == bke::AttrDomain::Edge) {
    return;
  }

  if (!attr) {
    ensure_vbos_allocated_bmesh(
        object, attribute_format(orig_mesh_data, name, bke::AttrType::Float3), node_mask, vbos);
    node_mask.foreach_index([&](const int i) { vbos[i]->data<float3>().fill(float3(0.0f)); },
                            exec_mode::grain_size(1));
    return;
  }

  ensure_vbos_allocated_bmesh(
      object, attribute_format(orig_mesh_data, name, attr.type), node_mask, vbos);
  node_mask.foreach_index(
      [&](const int i) {
        bke::attribute_math::to_static_type(attr.type, [&]<typename T>() {
          const auto &faces = BKE_pbvh_bmesh_node_faces(
              &const_cast<bke::pbvh::BMeshNode &>(nodes[i]));
          if constexpr (!std::is_void_v<typename AttributeConverter<T>::VBOType>) {
            switch (attr.domain) {
              case bke::AttrDomain::Point:
                extract_data_vert_bmesh<T>(faces, attr.offset, *vbos[i]);
                break;
              case bke::AttrDomain::Face:
                extract_data_face_bmesh<T>(faces, attr.offset, *vbos[i]);
                break;
              case bke::AttrDomain::Corner:
                extract_data_corner_bmesh<T>(faces, attr.offset, *vbos[i]);
                break;
              default:
                BLI_assert_unreachable();
            }
          }
        });
      },
      exec_mode::grain_size(1));
}

static gpu::IndexBufPtr create_lines_index_faces(const OffsetIndices<int> faces,
                                                 const Span<bool> hide_poly,
                                                 const Span<int> face_indices)
{
  int corners_count = 0;
  for (const int face : face_indices) {
    if (!hide_poly.is_empty() && hide_poly[face]) {
      continue;
    }
    corners_count += faces[face].size();
  }

  GPUIndexBufBuilder builder;
  GPU_indexbuf_init(&builder, GPU_PRIM_LINES, corners_count, INT_MAX);
  MutableSpan<uint2> data = GPU_indexbuf_get_data(&builder).cast<uint2>();

  int node_corner_offset = 0;
  int line_index = 0;
  for (const int face_index : face_indices) {
    const int face_size = faces[face_index].size();
    if (!hide_poly.is_empty() && hide_poly[face_index]) {
      node_corner_offset += face_size;
      continue;
    }
    for (const int i : IndexRange(face_size)) {
      const int next = (i == face_size - 1) ? 0 : i + 1;
      data[line_index] = uint2(i, next) + node_corner_offset;
      line_index++;
    }

    node_corner_offset += face_size;
  }

  return gpu::IndexBufPtr(GPU_indexbuf_build_ex(&builder, 0, node_corner_offset, false));
}

static gpu::IndexBufPtr create_lines_index_bmesh(const Set<BMFace *, 0> &faces,
                                                 const int visible_faces_num)
{
  GPUIndexBufBuilder builder;
  GPU_indexbuf_init(&builder, GPU_PRIM_LINES, visible_faces_num * 3, INT_MAX);

  MutableSpan<uint2> data = GPU_indexbuf_get_data(&builder).cast<uint2>();

  int line_index = 0;
  int vert_index = 0;

  for (const BMFace *face : faces) {
    if (BM_elem_flag_test(face, BM_ELEM_HIDDEN)) {
      continue;
    }

    data[line_index] = uint2(vert_index, vert_index + 1);
    line_index++;
    data[line_index] = uint2(vert_index + 1, vert_index + 2);
    line_index++;
    data[line_index] = uint2(vert_index + 2, vert_index);
    line_index++;

    vert_index += 3;
  }

  return gpu::IndexBufPtr(GPU_indexbuf_build_ex(&builder, 0, visible_faces_num * 3, false));
}

static int create_tri_index_grids(const Span<int> grid_indices,
                                  const BitGroupVector<> &grid_hidden,
                                  const int gridsize,
                                  const int skip,
                                  const int totgrid,
                                  MutableSpan<uint3> data,
                                  uint &r_max_index)
{
  int tri_index = 0;
  int offset = 0;
  const int grid_vert_len = gridsize * gridsize;
  for (int i = 0; i < totgrid; i++, offset += grid_vert_len) {
    uint v0, v1, v2, v3;

    const BoundedBitSpan gh = grid_hidden.is_empty() ? BoundedBitSpan() :
                                                       grid_hidden[grid_indices[i]];
    if (!gh.is_empty() && !bits::any_bit_unset(gh)) {
      continue;
    }
    const bool mixed_visibility = !gh.is_empty() && bits::any_bit_set(gh);

    for (int y = 0; y < gridsize - skip; y += skip) {
      for (int x = 0; x < gridsize - skip; x += skip) {
        /* Skip hidden grid face */
        if (mixed_visibility && paint_is_grid_face_hidden(gh, gridsize, x, y)) {
          continue;
        }
        /* Indices in a Clockwise QUAD disposition. */
        v0 = offset + CCG_grid_xy_to_index(gridsize, x, y);
        v1 = offset + CCG_grid_xy_to_index(gridsize, x + skip, y);
        v2 = offset + CCG_grid_xy_to_index(gridsize, x + skip, y + skip);
        v3 = offset + CCG_grid_xy_to_index(gridsize, x, y + skip);

        r_max_index = std::max({r_max_index, v0, v1, v2, v3});
        data[tri_index] = uint3(v0, v2, v1);
        tri_index++;
        data[tri_index] = uint3(v0, v3, v2);
        tri_index++;
      }
    }
  }

  return tri_index;
}

static int create_tri_index_grids_flat_layout(const Span<int> grid_indices,
                                              const BitGroupVector<> &grid_hidden,
                                              const int gridsize,
                                              const int skip,
                                              const int totgrid,
                                              MutableSpan<uint3> data,
                                  uint &r_max_index)
{
  int tri_index = 0;
  int offset = 0;
  const int grid_vert_len = square_uint(gridsize - 1) * 4;
  for (int i = 0; i < totgrid; i++, offset += grid_vert_len) {
    const BoundedBitSpan gh = grid_hidden.is_empty() ? BoundedBitSpan() :
                                                       grid_hidden[grid_indices[i]];
    if (!gh.is_empty() && !bits::any_bit_unset(gh)) {
      continue;
    }
    const bool mixed_visibility = !gh.is_empty() && bits::any_bit_set(gh);

    uint v0, v1, v2, v3;
    for (int y = 0; y < gridsize - skip; y += skip) {
      for (int x = 0; x < gridsize - skip; x += skip) {
        /* Skip hidden grid face */
        if (mixed_visibility && paint_is_grid_face_hidden(gh, gridsize, x, y)) {
          continue;
        }

        v0 = (y * (gridsize - 1) + x) * 4;

        if (skip > 1) {
          v1 = (y * (gridsize - 1) + x + skip - 1) * 4;
          v2 = ((y + skip - 1) * (gridsize - 1) + x + skip - 1) * 4;
          v3 = ((y + skip - 1) * (gridsize - 1) + x) * 4;
        }
        else {
          v1 = v2 = v3 = v0;
        }

        /* VBO data are in a Clockwise QUAD disposition.  Note
         * that vertices might be in different quads if we're
         * building a coarse index buffer.
         */
        v0 += offset;
        v1 += offset + 1;
        v2 += offset + 2;
        v3 += offset + 3;

        r_max_index = std::max({r_max_index, v0, v1, v2, v3});
        data[tri_index] = uint3(v0, v2, v1);
        tri_index++;
        data[tri_index] = uint3(v0, v3, v2);
        tri_index++;
      }
    }
  }
  return tri_index;
}

static void create_lines_index_grids(const Span<int> grid_indices,
                                     int display_gridsize,
                                     const BitGroupVector<> &grid_hidden,
                                     const int gridsize,
                                     const int skip,
                                     const int totgrid,
                                     MutableSpan<uint2> data,
                                     uint &r_max_index)
{
  int line_index = 0;
  int offset = 0;
  const int grid_vert_len = gridsize * gridsize;
  for (int i = 0; i < totgrid; i++, offset += grid_vert_len) {
    uint v0, v1, v2, v3;
    bool grid_visible = false;

    const BoundedBitSpan gh = grid_hidden.is_empty() ? BoundedBitSpan() :
                                                       grid_hidden[grid_indices[i]];
    if (!gh.is_empty() && !bits::any_bit_unset(gh)) {
      continue;
    }
    const bool mixed_visibility = !gh.is_empty() && bits::any_bit_set(gh);

    for (int y = 0; y < gridsize - skip; y += skip) {
      for (int x = 0; x < gridsize - skip; x += skip) {
        /* Skip hidden grid face */
        if (mixed_visibility && paint_is_grid_face_hidden(gh, gridsize, x, y)) {
          continue;
        }
        /* Indices in a Clockwise QUAD disposition. */
        v0 = offset + CCG_grid_xy_to_index(gridsize, x, y);
        v1 = offset + CCG_grid_xy_to_index(gridsize, x + skip, y);
        v2 = offset + CCG_grid_xy_to_index(gridsize, x + skip, y + skip);
        v3 = offset + CCG_grid_xy_to_index(gridsize, x, y + skip);

        r_max_index = std::max({r_max_index, v0, v1, v2, v3});
        data[line_index] = uint2(v0, v1);
        line_index++;
        data[line_index] = uint2(v0, v3);
        line_index++;

        if (y / skip + 2 == display_gridsize) {
          data[line_index] = uint2(v2, v3);
          line_index++;
        }
        grid_visible = true;
      }

      if (grid_visible) {
        data[line_index] = uint2(v1, v2);
        line_index++;
      }
    }
  }
}

static void create_lines_index_grids_flat_layout(const Span<int> grid_indices,
                                                 int display_gridsize,
                                                 const BitGroupVector<> &grid_hidden,
                                                 const int gridsize,
                                                 const int skip,
                                                 const int totgrid,
                                                 MutableSpan<uint2> data,
                                     uint &r_max_index)
{
  int line_index = 0;
  int offset = 0;
  const int grid_vert_len = square_uint(gridsize - 1) * 4;
  for (int i = 0; i < totgrid; i++, offset += grid_vert_len) {
    bool grid_visible = false;
    const BoundedBitSpan gh = grid_hidden.is_empty() ? BoundedBitSpan() :
                                                       grid_hidden[grid_indices[i]];
    if (!gh.is_empty() && !bits::any_bit_unset(gh)) {
      continue;
    }
    const bool mixed_visibility = !gh.is_empty() && bits::any_bit_set(gh);

    uint v0, v1, v2, v3;
    for (int y = 0; y < gridsize - skip; y += skip) {
      for (int x = 0; x < gridsize - skip; x += skip) {
        /* Skip hidden grid face */
        if (mixed_visibility && paint_is_grid_face_hidden(gh, gridsize, x, y)) {
          continue;
        }

        v0 = (y * (gridsize - 1) + x) * 4;

        if (skip > 1) {
          v1 = (y * (gridsize - 1) + x + skip - 1) * 4;
          v2 = ((y + skip - 1) * (gridsize - 1) + x + skip - 1) * 4;
          v3 = ((y + skip - 1) * (gridsize - 1) + x) * 4;
        }
        else {
          v1 = v2 = v3 = v0;
        }

        /* VBO data are in a Clockwise QUAD disposition.  Note
         * that vertices might be in different quads if we're
         * building a coarse index buffer.
         */
        v0 += offset;
        v1 += offset + 1;
        v2 += offset + 2;
        v3 += offset + 3;

        r_max_index = std::max({r_max_index, v0, v1, v2, v3});
        data[line_index] = uint2(v0, v1);
        line_index++;
        data[line_index] = uint2(v0, v3);
        line_index++;

        if (y / skip + 2 == display_gridsize) {
          data[line_index] = uint2(v2, v3);
          line_index++;
        }
        grid_visible = true;
      }

      if (grid_visible) {
        data[line_index] = uint2(v1, v2);
        line_index++;
      }
    }
  }
}

static Array<int> calc_material_indices(const Object &object, const OrigMeshData &orig_mesh_data)
{
  const SculptSession &ss = *object.runtime->sculpt_session;
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  switch (pbvh.type()) {
    case bke::pbvh::Type::Mesh: {
      const Span<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
      const Mesh &mesh = DRW_object_get_data_for_drawing<Mesh>(object);
      const bke::AttributeAccessor attributes = mesh.attributes();
      const VArray material_indices = *attributes.lookup<int>("material_index",
                                                              bke::AttrDomain::Face);
      if (!material_indices) {
        return {};
      }
      Array<int> node_materials(nodes.size());
      threading::parallel_for(nodes.index_range(), 64, [&](const IndexRange range) {
        for (const int i : range) {
          const Span<int> face_indices = nodes[i].faces();
          if (face_indices.is_empty()) {
            continue;
          }
          node_materials[i] = material_indices[face_indices.first()];
        }
      });
      return node_materials;
    }
    case bke::pbvh::Type::Grids: {
      const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
      /* Use original mesh data because evaluated mesh is empty. */
      const bke::AttributeAccessor attributes = orig_mesh_data.attributes;
      const VArray material_indices = *attributes.lookup<int>("material_index",
                                                              bke::AttrDomain::Face);
      if (!material_indices) {
        return {};
      }
      Array<int> node_materials(nodes.size());
      const SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;
      const Span<int> grid_faces = subdiv_ccg.grid_to_face_map;
      threading::parallel_for(nodes.index_range(), 64, [&](const IndexRange range) {
        for (const int i : range) {
          const Span<int> grids = nodes[i].grids();
          if (grids.is_empty()) {
            continue;
          }
          node_materials[i] = material_indices[grid_faces[grids.first()]];
        }
      });
      return node_materials;
    }
    case bke::pbvh::Type::BMesh:
      return {};
  }
  BLI_assert_unreachable();
  return {};
}

static BitVector<> calc_use_flat_layout(const Object &object, const OrigMeshData &orig_mesh_data)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  switch (pbvh.type()) {
    case bke::pbvh::Type::Mesh:
      /* NOTE: Theoretically it would be possible to used vertex indexed buffers if there are no
       * face corner attributes, sharp faces, or face sets. */
      return {};
    case bke::pbvh::Type::Grids: {
      const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
      if (facesets_quad_layout_t09(object)) {
        const auto &ccg = *object.runtime->sculpt_session->subdiv_ccg;
        std::printf("[FACESETS_QUAD_LAYOUT_T09] grids=%d side=%d vertices=%llu\n",
                    ccg.grids_num, ccg.grid_size,
                    4ULL * ccg.grids_num * (ccg.grid_size - 1) * (ccg.grid_size - 1));
        return BitVector<>(nodes.size(), true);
      }
      if (facesets_quad_display_v06c(object) || facesets_quad_layout_rc1(object)) {
        return BitVector<>(nodes.size(),true);
      }
      const bke::AttributeAccessor attributes = orig_mesh_data.attributes;
      const VArraySpan sharp_faces = *attributes.lookup<bool>("sharp_face", bke::AttrDomain::Face);
      if (sharp_faces.is_empty()) {
        return BitVector<>(nodes.size(), false);
      }

      const SubdivCCG &subdiv_ccg = *object.runtime->sculpt_session->subdiv_ccg;
      const Span<int> grid_to_face_map = subdiv_ccg.grid_to_face_map;

      /* Use boolean array instead of #BitVector for parallelized writing. */
      Array<bool> use_flat_layout(nodes.size());
      threading::parallel_for(nodes.index_range(), 4, [&](const IndexRange range) {
        for (const int i : range) {
          const Span<int> grids = nodes[i].grids();
          if (grids.is_empty()) {
            continue;
          }
          use_flat_layout[i] = std::any_of(grids.begin(), grids.end(), [&](const int grid) {
            return sharp_faces[grid_to_face_map[grid]];
          });
        }
      });
      return BitVector<>(use_flat_layout);
    }
    case bke::pbvh::Type::BMesh:
      return {};
  }
  BLI_assert_unreachable();
  return {};
}

static gpu::IndexBufPtr create_tri_index_mesh(const OffsetIndices<int> faces,
                                              const Span<int3> corner_tris,
                                              const Span<bool> hide_poly,
                                              const bke::pbvh::MeshNode &node)
{
  const Span<int> face_indices = node.faces();
  int tris_num = 0;
  if (hide_poly.is_empty()) {
    tris_num = poly_to_tri_count(face_indices.size(), node.corners_num());
  }
  else {
    for (const int face : face_indices) {
      if (hide_poly[face]) {
        continue;
      }
      tris_num += bke::mesh::face_triangles_num(faces[face].size());
    }
  }

  GPUIndexBufBuilder builder;
  GPU_indexbuf_init(&builder, GPU_PRIM_TRIS, tris_num, INT_MAX);
  MutableSpan<uint3> data = GPU_indexbuf_get_data(&builder).cast<uint3>();

  int tri_index = 0;
  int node_corner_offset = 0;
  for (const int face_index : face_indices) {
    const IndexRange face = faces[face_index];
    if (!hide_poly.is_empty() && hide_poly[face_index]) {
      node_corner_offset += face.size();
      continue;
    }
    for (const int3 &tri : corner_tris.slice(bke::mesh::face_triangles_range(faces, face_index))) {
      for (int i : IndexRange(3)) {
        const int corner = tri[i];
        const int index_in_face = corner - face.first();
        data[tri_index][i] = node_corner_offset + index_in_face;
      }
      tri_index++;
    }
    node_corner_offset += face.size();
  }

  return gpu::IndexBufPtr(GPU_indexbuf_build_ex(&builder, 0, node_corner_offset, false));
}

static gpu::IndexBufPtr create_tri_index_grids(const CCGKey &key,
                                               const BitGroupVector<> &grid_hidden,
                                               const bool do_coarse,
                                               const Span<int> grid_indices,
                                               const bool use_flat_layout)
{
  int gridsize = key.grid_size;
  int display_gridsize = gridsize;
  int totgrid = grid_indices.size();
  int skip = 1;

  const int display_level = do_coarse ? 0 : key.level;

  if (display_level < key.level) {
    display_gridsize = (1 << display_level) + 1;
    skip = 1 << (key.level - display_level - 1);
  }

  uint visible_quad_len = bke::pbvh::count_grid_quads(
      grid_hidden, grid_indices, key.grid_size, display_gridsize);

  GPUIndexBufBuilder builder;
  GPU_indexbuf_init(&builder, GPU_PRIM_TRIS, 2 * visible_quad_len, INT_MAX);

  MutableSpan<uint3> data = GPU_indexbuf_get_data(&builder).cast<uint3>();

  int tri_count;
  uint max_index = 0;
  if (use_flat_layout) {
    tri_count = create_tri_index_grids_flat_layout(
        grid_indices, grid_hidden, gridsize, skip, totgrid, data, max_index);
  }
  else {
    tri_count = create_tri_index_grids(
        grid_indices, grid_hidden, gridsize, skip, totgrid, data, max_index);
  }

  builder.index_len = uint(tri_count) * 3u;
  builder.index_min = 0;
  /* Visibility and coarse display reduce emitted indices, not VBO offsets.
   * A count-derived maximum can truncate high indices during U16 packing. */
  builder.index_max = max_index;
  builder.uses_restart_indices = false;
  gpu::IndexBufPtr result = gpu::IndexBufPtr(GPU_indexbuf_calloc());
  GPU_indexbuf_build_in_place(&builder, result.get());
  return result;
}

static gpu::IndexBufPtr create_lines_index_grids(const CCGKey &key,
                                                 const BitGroupVector<> &grid_hidden,
                                                 const bool do_coarse,
                                                 const Span<int> grid_indices,
                                                 const bool use_flat_layout)
{
  int gridsize = key.grid_size;
  int display_gridsize = gridsize;
  int totgrid = grid_indices.size();
  int skip = 1;

  const int display_level = do_coarse ? 0 : key.level;

  if (display_level < key.level) {
    display_gridsize = (1 << display_level) + 1;
    skip = 1 << (key.level - display_level - 1);
  }

  GPUIndexBufBuilder builder;
  GPU_indexbuf_init(
      &builder, GPU_PRIM_LINES, 2 * totgrid * display_gridsize * (display_gridsize - 1), INT_MAX);

  MutableSpan<uint2> data = GPU_indexbuf_get_data(&builder).cast<uint2>();
  /* The buffer might contain hidden elements which are not initialized but still accounted. We
   * don't count them to skip from allocation, so must fill that gaps by 0 to hide redundant edges.
   */
  data.fill(uint2(0));

  uint max_index = 0;
  if (use_flat_layout) {
    create_lines_index_grids_flat_layout(
        grid_indices, display_gridsize, grid_hidden, gridsize, skip, totgrid, data, max_index);
  }
  else {
    create_lines_index_grids(
        grid_indices, display_gridsize, grid_hidden, gridsize, skip, totgrid, data, max_index);
  }

  return gpu::IndexBufPtr(GPU_indexbuf_build_ex(&builder, 0, max_index, false));
}

Span<gpu::IndexBufPtr> DrawCacheImpl::ensure_lines_indices(const Object &object,
                                                           const OrigMeshData &orig_mesh_data,
                                                           const IndexMask &node_mask,
                                                           const bool coarse)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  Vector<gpu::IndexBufPtr> &ibos = coarse ? lines_ibos_coarse_ : lines_ibos_;
  ibos.resize(pbvh.nodes_num());

  IndexMaskMemory memory;
  const IndexMask nodes_to_calculate = IndexMask::from_predicate(
      node_mask, memory, [&](const int i) { return !ibos[i]; });

  switch (pbvh.type()) {
    case bke::pbvh::Type::Mesh: {
      const Span<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
      const Mesh &mesh = DRW_object_get_data_for_drawing<Mesh>(object);
      const OffsetIndices<int> faces = mesh.faces();
      const bke::AttributeAccessor attributes = orig_mesh_data.attributes;
      const VArraySpan hide_poly = *attributes.lookup<bool>(".hide_poly", bke::AttrDomain::Face);
      nodes_to_calculate.foreach_index(
          [&](const int i) {
            ibos[i] = create_lines_index_faces(faces, hide_poly, nodes[i].faces());
          },
          exec_mode::grain_size(1));
      break;
    }
    case bke::pbvh::Type::Grids: {
      const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
      nodes_to_calculate.foreach_index(
          [&](const int i) {
            const SubdivCCG &subdiv_ccg = *object.runtime->sculpt_session->subdiv_ccg;
            const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
            ibos[i] = create_lines_index_grids(
                key, subdiv_ccg.grid_hidden, coarse && !facesets_quad_display_v06c(object) && !facesets_quad_layout_rc1(object) && !facesets_quad_layout_t09(object),
                nodes[i].grids(), use_flat_layout_[i]);
          },
          exec_mode::grain_size(1));
      break;
    }
    case bke::pbvh::Type::BMesh: {
      const Span<bke::pbvh::BMeshNode> nodes = pbvh.nodes<bke::pbvh::BMeshNode>();
      nodes_to_calculate.foreach_index(
          [&](const int i) {
            const Set<BMFace *, 0> &faces = BKE_pbvh_bmesh_node_faces(
                &const_cast<bke::pbvh::BMeshNode &>(nodes[i]));
            const int visible_faces_num = count_visible_tris_bmesh(faces);
            ibos[i] = create_lines_index_bmesh(faces, visible_faces_num);
          },
          exec_mode::grain_size(1));
      break;
    }
  }

  return ibos;
}

BitSpan DrawCacheImpl::ensure_use_flat_layout(const Object &object,
                                              const OrigMeshData &orig_mesh_data)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  if (grid_layout_dirty_ && pbvh.type() == bke::pbvh::Type::Grids &&
      use_flat_layout_.size() == pbvh.nodes_num())
  {
    BitVector<> next = calc_use_flat_layout(object, orig_mesh_data);
    IndexMaskMemory memory;
    const IndexMask changed = IndexMask::from_predicate(
        IndexRange(pbvh.nodes_num()), memory, [&](const int i) {
          return bool(use_flat_layout_[i]) != bool(next[i]);
        });
    /* A batch borrows both vertex and index buffers. Retire batches first,
     * including off-screen nodes and all attribute request combinations.
     * Shared immutable index owners remain valid for other subranges. */
    free_batches(lines_batches_, changed);
    free_batches(lines_batches_coarse_, changed);
    for (MutableSpan<gpu::Batch *> batches : tris_batches_.values()) {
      free_batches(batches, changed);
    }
    free_ibos(lines_ibos_, changed);
    free_ibos(lines_ibos_coarse_, changed);
    free_ibos(tris_ibos_, changed);
    free_ibos(tris_ibos_coarse_, changed);
    free_vbos(grid_geometry_v01_.vbos, changed);
    for (AttributeData &data : attribute_vbos_.values()) {
      free_vbos(data.vbos, changed);
    }
    use_flat_layout_ = std::move(next);
  }
  else if (use_flat_layout_.size() != pbvh.nodes_num()) {
    use_flat_layout_ = calc_use_flat_layout(object, orig_mesh_data);
  }
  grid_layout_dirty_ = false;
  return use_flat_layout_;
}

BLI_NOINLINE static void flush_vbo_data(const Span<gpu::VertBufPtr> vbos,
                                        const IndexMask &node_mask)
{
  node_mask.foreach_index([&](const int i) { GPU_vertbuf_use(vbos[i].get()); });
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

Span<gpu::VertBufPtr> DrawCacheImpl::ensure_attribute_data(const Object &object,
                                                           const OrigMeshData &orig_mesh_data,
                                                           const AttributeRequest &attr,
                                                           const IndexMask &node_mask)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const bool multires_draw_probe = pbvh.type() == bke::pbvh::Type::Grids &&
      multires_draw_profile_v01::path();
  const bool v3deep = multires_draw_probe ||
      (sculpt_mesh_v3deep_enabled() && pbvh.type() == bke::pbvh::Type::Mesh);
  const double v3deep_start = v3deep ? BLI_time_now_seconds() : 0.0;
  if (multires_geometry_buffer_v01_enabled() && pbvh.type() == bke::pbvh::Type::Grids) {
    if (const CustomRequest *type = std::get_if<CustomRequest>(&attr)) {
      if (*type == CustomRequest::Position || *type == CustomRequest::Normal) {
        return this->ensure_grid_geometry_v01(object, orig_mesh_data, node_mask);
      }
    }
  }
  AttributeData &data = attribute_vbos_.lookup_or_add_default(attr);
  bool use_polypaint = false;
  const bool l0_draw=bke::multires_polypaint_l0_v04d::enabled() &&
      pbvh.type()==bke::pbvh::Type::Mesh && object.modifiers.is_single() &&
      static_cast<const ModifierData *>(object.modifiers.first)->type==eModifierType_Multires;
  if (pbvh.type() == bke::pbvh::Type::Grids || l0_draw ||
      (pbvh.type()==bke::pbvh::Type::Mesh && data.grids_format_initialized)) {
    if (const GenericRequest *request = std::get_if<GenericRequest>(&attr)) {
      const MultiresModifierData *mmd = (pbvh.type()==bke::pbvh::Type::Grids || l0_draw) ?
          polypaint_source_modifier(object) : nullptr;
      const std::string attribute_name(*request);
      MultiresModifierData view{};
      use_polypaint = mmd && (pbvh.type()==bke::pbvh::Type::Grids ||
          (mmd->sculptlvl==0 && !(mmd->flags&eMultiresModifierFlag_UseSculptBaseMesh))) &&
          bke::mesh::is_color_attribute(
          orig_mesh_data.attributes.lookup_meta_data(*request)) &&
          (*request == orig_mesh_data.active_color ||
           (mmd->sculpt_color_attribute[0] &&
            bke::multires_layers::polypaint_attribute_view(*mmd, attribute_name.c_str(), view)));
      /* Also reset batches/VBOs when the cage switches between native BYTE_COLOR
       * and HR float4, or when the active/render color attribute changes. */
      this->ensure_grids_attribute_format(orig_mesh_data, attr, use_polypaint, data);
    }
  }
  Vector<gpu::VertBufPtr> &vbos = data.vbos;
  vbos.resize(pbvh.nodes_num());

  /* The nodes we recompute here are a combination of:
   *   1. null VBOs, which correspond to nodes that either haven't been drawn before, or have been
   *      cleared completely by #free_nodes_with_changed_topology.
   *   2. Nodes that have been tagged dirty as their values are changed.
   * We also only process a subset of the nodes referenced by the caller, for example to only
   * recompute visible nodes. */
  IndexMaskMemory memory;
  const IndexMask empty_mask = IndexMask::from_predicate(
      node_mask, memory, [&](const int i) { return !vbos[i]; });
  const IndexMask dirty_mask = IndexMask::from_bits(
      node_mask.slice_content(data.dirty_nodes.index_range()), data.dirty_nodes, memory);
  const IndexMask mask = IndexMask::from_union(empty_mask, dirty_mask, memory);

  /* Sculpt Mesh V3 Local Normals Fix: avoid attribute setup and materialization
   * when no visible Mesh VBO is missing or dirty. Other nodes retain their dirty bits. */
  if (pbvh.type() == bke::pbvh::Type::Mesh && mask.is_empty()) {
    return vbos;
  }

  const double v3deep_fill_start = v3deep ? BLI_time_now_seconds() : 0.0;
  switch (pbvh.type()) {
    case bke::pbvh::Type::Mesh: {
      if (const CustomRequest *request_type = std::get_if<CustomRequest>(&attr)) {
        switch (*request_type) {
          case CustomRequest::Position:
            update_positions_mesh(object, mask, vbos);
            break;
          case CustomRequest::Normal:
            update_normals_mesh(object, mask, vbos);
            break;
          case CustomRequest::Mask:
            update_masks_mesh(object, orig_mesh_data, mask, vbos);
            break;
          case CustomRequest::FaceSet:
            update_face_sets_mesh(object, orig_mesh_data, mask, vbos);
            break;
        }
      }
      else {
        if(use_polypaint){
          fill_polypaint_mesh_l0_v04d(object,orig_mesh_data,std::get<GenericRequest>(attr),mask,vbos);
        }
        else {
          update_generic_attribute_mesh(
              object, orig_mesh_data, mask, std::get<GenericRequest>(attr), vbos);
        }
      }
      break;
    }
    case bke::pbvh::Type::Grids: {
      if (const CustomRequest *request_type = std::get_if<CustomRequest>(&attr)) {
        switch (*request_type) {
          case CustomRequest::Position:
            fill_positions_grids(object, use_flat_layout_, mask, vbos);
            break;
          case CustomRequest::Normal:
            fill_normals_grids(object, orig_mesh_data, use_flat_layout_, mask, vbos,
                               xperf_normal_snapshots_);
            break;
          case CustomRequest::Mask:
            fill_masks_grids(object, use_flat_layout_, mask, vbos);
            break;
          case CustomRequest::FaceSet:
            fill_face_sets_grids(object, orig_mesh_data, use_flat_layout_, mask, vbos);
            break;
        }
      }
      else {
        const GenericRequest &request = std::get<GenericRequest>(attr);
        if (use_polypaint) {
          fill_polypaint_grids(
              object, orig_mesh_data, request, use_flat_layout_, mask, vbos);
        }
        else {
          ensure_vbos_allocated_grids(
              object,
              attribute_format(orig_mesh_data, "Dummy", bke::AttrType::Float3),
              use_flat_layout_,
              mask,
              vbos);
          mask.foreach_index([&](const int i) { vbos[i]->data<float3>().fill(float3(0.0f)); },
                             exec_mode::grain_size(1));
        }
      }
      break;
    }
    case bke::pbvh::Type::BMesh: {
      if (const CustomRequest *request_type = std::get_if<CustomRequest>(&attr)) {
        switch (*request_type) {
          case CustomRequest::Position:
            update_positions_bmesh(object, mask, vbos);
            break;
          case CustomRequest::Normal:
            update_normals_bmesh(object, mask, vbos);
            break;
          case CustomRequest::Mask:
            update_masks_bmesh(object, mask, vbos);
            break;
          case CustomRequest::FaceSet:
            update_face_sets_bmesh(object, orig_mesh_data, mask, vbos);
            break;
        }
      }
      else {
        update_generic_attribute_bmesh(
            object, orig_mesh_data, mask, std::get<GenericRequest>(attr), vbos);
      }
      break;
    }
  }

  /* TODO: It would be good to deallocate the bit vector if all of the bits have been reset to
   * avoid unnecessary processing in subsequent redraws. */
  dirty_mask.foreach_index_optimized<int>([&](const int i) { data.dirty_nodes[i].reset(); });

  const double v3deep_upload_start = v3deep ? BLI_time_now_seconds() : 0.0;
  flush_vbo_data(vbos, mask);
  const double v3deep_end = v3deep ? BLI_time_now_seconds() : 0.0;
  const char *facesets_audit = std::getenv("BLENDER_FACESETS_AUDIT_V01");
  if (facesets_audit && facesets_audit[0] == '1' && facesets_audit[1] == '\0' &&
      !mask.is_empty()) {
    if (const CustomRequest *type = std::get_if<CustomRequest>(&attr)) {
      if (*type == CustomRequest::FaceSet) {
        std::printf("[FACESETS_AUDIT_V01] draw pbvh_type=%d requested=%lld missing=%lld "
                    "dirty=%lld uploaded_nodes=%lld\n",
                    int(pbvh.type()), static_cast<long long>(node_mask.size()),
                    static_cast<long long>(empty_mask.size()),
                    static_cast<long long>(dirty_mask.size()),
                    static_cast<long long>(mask.size()));
        std::fflush(stdout);
      }
    }
  }


  if (multires_draw_probe) {
    const char *kind = "generic";
    if (const CustomRequest *type = std::get_if<CustomRequest>(&attr)) {
      switch (*type) {
        case CustomRequest::Position: kind = "position"; break;
        case CustomRequest::Normal: kind = "normal"; break;
        case CustomRequest::Mask: kind = "mask"; break;
        case CustomRequest::FaceSet: kind = "faceset"; break;
      }
    }
    long long grids = 0, flat_nodes = 0;
    const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
    mask.foreach_index([&](const int i) {
      grids += nodes[i].grids().size();
      flat_nodes += use_flat_layout_[i] ? 1 : 0;
    });
    multires_draw_profile_v01::log(
        "[MULTIRES_ATTR] kind=%s requested=%lld empty=%lld dirty=%lld actual=%lld "
        "grids_updated=%lld flat_nodes=%lld select_ms=%.3f fill_ms=%.3f "
        "upload_call_ms=%.3f total_ms=%.3f\n",
        kind, static_cast<long long>(node_mask.size()),
        static_cast<long long>(empty_mask.size()), static_cast<long long>(dirty_mask.size()),
        static_cast<long long>(mask.size()), grids, flat_nodes,
        (v3deep_fill_start - v3deep_start) * 1000.0,
        (v3deep_upload_start - v3deep_fill_start) * 1000.0,
        (v3deep_end - v3deep_upload_start) * 1000.0,
        (v3deep_end - v3deep_start) * 1000.0);
  }

  if (v3deep && pbvh.type() == bke::pbvh::Type::Mesh &&
      (v3deep_end - v3deep_start) * 1000.0 >= 0.50) {
    const char *kind = "generic";
    int bytes_per_element = 0;
    if (const CustomRequest *request_type = std::get_if<CustomRequest>(&attr)) {
      switch (*request_type) {
        case CustomRequest::Position: kind = "position"; bytes_per_element = 12; break;
        case CustomRequest::Normal: kind = "normal"; bytes_per_element = 8; break;
        case CustomRequest::Mask: kind = "mask"; bytes_per_element = 4; break;
        case CustomRequest::FaceSet: kind = "faceset"; bytes_per_element = 4; break;
      }
    }
    long long elements = 0;
    const Span<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
    mask.foreach_index([&](const int i) { elements += nodes[i].corners_num(); });
    std::fprintf(stderr,
                 "[SculptMeshV3Attr] kind=%s requested=%lld empty=%lld dirty=%lld actual=%lld "
                 "elements=%lld payload_est=%.3f MiB total=%.3f ms select=%.3f "
                 "fill=%.3f upload_call=%.3f\n",
                 kind, static_cast<long long>(node_mask.size()),
                 static_cast<long long>(empty_mask.size()),
                 static_cast<long long>(dirty_mask.size()),
                 static_cast<long long>(mask.size()), elements,
                 double(elements) * bytes_per_element / (1024.0 * 1024.0),
                 (v3deep_end - v3deep_start) * 1000.0,
                 (v3deep_fill_start - v3deep_start) * 1000.0,
                 (v3deep_upload_start - v3deep_fill_start) * 1000.0,
                 (v3deep_end - v3deep_upload_start) * 1000.0);
  }

  return vbos;
}

Span<gpu::IndexBufPtr> DrawCacheImpl::ensure_tri_indices(const Object &object,
                                                         const OrigMeshData &orig_mesh_data,
                                                         const IndexMask &node_mask,
                                                         const bool coarse)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  switch (pbvh.type()) {
    case bke::pbvh::Type::Mesh: {
      const Span<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();

      Vector<gpu::IndexBufPtr> &ibos = tris_ibos_;
      ibos.resize(nodes.size());

      /* Whenever a node's visible triangle count has changed the index buffers are freed, so we
       * only recalculate null IBOs here. A new mask is recalculated for more even task
       * distribution between threads. */
      IndexMaskMemory memory;
      const IndexMask nodes_to_calculate = IndexMask::from_predicate(
          node_mask, memory, [&](const int i) { return !ibos[i]; });
      /* Do not request mesh triangulation on an entirely cached index path.
       * Position edits can invalidate the mesh corner-triangle cache even
       * when the draw IBO policy does not require a rebuild. */
      if (nodes_to_calculate.is_empty()) {
        return ibos;
      }

      const Mesh &mesh = DRW_object_get_data_for_drawing<Mesh>(object);
      const OffsetIndices<int> faces = mesh.faces();
      const Span<int3> corner_tris = mesh.corner_tris();
      const bke::AttributeAccessor attributes = orig_mesh_data.attributes;
      const VArraySpan hide_poly = *attributes.lookup<bool>(".hide_poly", bke::AttrDomain::Face);
      nodes_to_calculate.foreach_index(
          [&](const int i) {
            ibos[i] = create_tri_index_mesh(faces, corner_tris, hide_poly, nodes[i]);
          },
          exec_mode::grain_size(1));
      return ibos;
    }
    case bke::pbvh::Type::Grids: {
      /* Unlike the other geometry types, multires grids use indexed vertex buffers because when
       * there are no flat faces, vertices can be shared between neighboring quads. This results in
       * a 4x decrease in the amount of data uploaded. Theoretically it also means freeing VBOs
       * because of visibility changes is unnecessary.
       *
       * TODO: With the "flat layout" and no hidden faces, the index buffers are unnecessary, we
       * should avoid creating them in that case. */
      const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();

      Vector<gpu::IndexBufPtr> &ibos = coarse ? tris_ibos_coarse_ : tris_ibos_;
      ibos.resize(nodes.size());

      /* Whenever a node's visible triangle count has changed the index buffers are freed, so we
       * only recalculate null IBOs here. A new mask is recalculated for more even task
       * distribution between threads. */
      IndexMaskMemory memory;
      const IndexMask nodes_to_calculate = IndexMask::from_predicate(
          node_mask, memory, [&](const int i) { return !ibos[i]; });

      const SubdivCCG &subdiv_ccg = *object.runtime->sculpt_session->subdiv_ccg;
      const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);

      const char *share_env = std::getenv("BLENDER_MULTIRES_SHARED_INDEX_V01");
      if (share_env && share_env[0] == '1' && share_env[1] == '\0' &&
          GPU_backend_get_type() == GPU_BACKEND_OPENGL && subdiv_ccg.grid_hidden.is_empty())
      {
        const bool coarse_layout = coarse && !facesets_quad_display_v06c(object) &&
                                   !facesets_quad_layout_rc1(object) && !facesets_quad_layout_t09(object);
        /* With no hidden elements, triangle indices depend only on local grid
         * count, resolution, coarse mode and flat/smooth layout. Source IBOs
         * are immutable. Per-node subranges keep existing batch ownership and
         * visibility invalidation; hidden grids use the original path below. */
        nodes_to_calculate.foreach_index([&](const int i) {
          const uint64_t cache_key = (uint64_t(key.level) << 34) |
                                     (uint64_t(coarse_layout) << 33) |
                                     (uint64_t(use_flat_layout_[i]) << 32) |
                                     uint64_t(nodes[i].grids().size());
          if (!shared_grid_tri_indices_.contains(cache_key)) {
            shared_grid_tri_indices_.add_new(
                cache_key, create_tri_index_grids(key, {}, coarse_layout,
                                                 nodes[i].grids(), use_flat_layout_[i]));
          }
          gpu::IndexBuf *source = shared_grid_tri_indices_.lookup(cache_key).get();
          ibos[i] = gpu::IndexBufPtr(
              GPU_indexbuf_create_subrange(source, 0, source->index_len_get()));
        });
        if (multires_draw_profile_v01::path()) {
          multires_draw_profile_v01::log(
              "[MULTIRES_SHARED_INDEX_V01] new_nodes=%lld source_patterns=%lld\n",
              (long long)nodes_to_calculate.size(),
              (long long)shared_grid_tri_indices_.size());
        }
        return ibos;
      }

      nodes_to_calculate.foreach_index(
          [&](const int i) {
            ibos[i] = create_tri_index_grids(
                key, subdiv_ccg.grid_hidden, coarse && !facesets_quad_display_v06c(object) && !facesets_quad_layout_rc1(object) && !facesets_quad_layout_t09(object),
                nodes[i].grids(), use_flat_layout_[i]);
          },
          exec_mode::grain_size(1));
      return ibos;
    }
    case bke::pbvh::Type::BMesh:
      return {};
  }
  BLI_assert_unreachable();
  return {};
}

/* Sculpt Mesh V4 Compact Draw: experimental, enabled only by an explicit environment switch. */
static bool sculpt_mesh_v4_compact_enabled()
{
  static const bool enabled = []() {
    const char *value = std::getenv("BLENDER_SCULPT_V4_COMPACT");
    return value && value[0] == '1' && value[1] == '\0';
  }();
  return enabled;
}

static bool sculpt_mesh_v4_compact_request_supported(const ViewportRequest &request)
{
  if (request.attributes.size() != 2) {
    return false;
  }
  bool position = false;
  bool normal = false;
  for (const AttributeRequest &attr : request.attributes) {
    const CustomRequest *type = std::get_if<CustomRequest>(&attr);
    if (!type) {
      return false;
    }
    position |= *type == CustomRequest::Position;
    normal |= *type == CustomRequest::Normal;
  }
  return position && normal;
}

void DrawCacheImpl::tag_compact_mesh_normals_refreshed()
{
  if (compact_mesh_nodes_.is_empty()) {
    return;
  }
  /* A Mesh normal refresh may affect vertices outside the position-tagged nodes.
   * Keep the conservative epoch until an exact vertex-to-node closure is available.
   * Off-screen entries remain stale until requested; never dirty positions here. */
  if (++compact_mesh_normal_generation_ == 0) {
    compact_mesh_normal_generation_ = 1;
    for (const auto &entry : compact_mesh_nodes_) {
      if (entry) {
        entry->normal_generation = 0;
      }
    }
  }
}

/* The regional candidate is independently selectable for same-binary A/B.
 * Only build on the original topology of an explicitly requested compact view. */
void DrawCacheImpl::prepare_compact_mesh_normal_halo(const bke::pbvh::Tree &tree,
                                                     const Mesh &mesh)
{
  static const bool enabled = []() {
    const char *value = std::getenv("BLENDER_SCULPT_V4_COMPACT_HALO");
    return value && value[0] == '1' && value[1] == '\0';
  }();
  if (!enabled || compact_halo_partition_ == tree.partition_generation()) return;
  compact_halo_.clear();
  compact_halo_partition_ = tree.partition_generation();
  const Span<bke::pbvh::MeshNode> nodes = tree.nodes<bke::pbvh::MeshNode>();
  const OffsetIndices<int> faces = mesh.faces();
  const Span<int> corners = mesh.corner_verts();
  const GroupedSpan<int> vert_faces = mesh.vert_to_face_map();
  if (vert_faces.size() != mesh.verts_num) return;
  IndexMaskMemory memory;
  const IndexMask leaves = bke::pbvh::all_leaf_nodes(tree, memory);
  compact_halo_.build(
      [&](auto emit) {
        bool ok = true;
        leaves.foreach_index([&](const int i) {
          if (!ok) return;
          const auto &node = nodes[i];
          for (int v : node.all_verts().drop_front(node.verts().size())) {
            if (v < 0 || v >= mesh.verts_num || !emit(v)) { ok = false; break; }
          }
        });
        return ok;
      },
      [&](int v, auto emit) {
        if (v < 0 || v >= mesh.verts_num) return false;
        for (int f : vert_faces[v]) {
          if (f < 0 || f >= faces.size()) return false;
          for (int w : corners.slice(faces[f])) {
            if (w < 0 || w >= mesh.verts_num || !emit(w)) return false;
          }
        }
        return true;
      },
      [&](auto emit) {
        bool ok = true;
        leaves.foreach_index([&](const int i) {
          if (!ok) return;
          for (int v : nodes[i].all_verts()) {
            if (v < 0 || v >= mesh.verts_num || !emit(v, i)) { ok = false; break; }
          }
        });
        return ok;
      });
}

void DrawCacheImpl::tag_compact_mesh_normals_region(
    Span<bke::pbvh::MeshNode> nodes,
    const IndexMask &dirty,
    Span<int> boundary_verts,
    const uint64_t partition)
{
  if (compact_mesh_nodes_.is_empty()) return;
  if (!compact_halo_.ready() || partition != compact_halo_partition_) {
    this->tag_compact_mesh_normals_refreshed();
    return;
  }
  size_t work = 0;
  auto charge = [&]() { return ++work <= compact_normal_halo::Index::query_limit; };
  auto mark = [&](const int i) {
    if (!charge() || i < 0 || i >= nodes.size()) return false;
    if (i < compact_mesh_nodes_.size() && compact_mesh_nodes_[i]) {
      compact_mesh_nodes_[i]->normals_dirty = true;
    }
    return true;
  };
  bool ok = true;
  dirty.foreach_index([&](const int i) {
    if (!ok) return;
    if (!mark(i)) { ok = false; return; }
    for (int v : nodes[i].verts()) {
      if (!charge() || !compact_halo_.visit(v, false, mark)) { ok = false; break; }
    }
  });
  for (int v : boundary_verts) {
    if (!ok || !charge() || !compact_halo_.visit(v, true, mark)) {
      ok = false;
      break;
    }
  }
  /* Partial marks cannot authorize a regional result. All cached normals
   * remain conservatively invalidated if coverage/budget is not complete. */
  if (!ok) this->tag_compact_mesh_normals_refreshed();
}

void DrawCacheImpl::tag_compact_mesh_positions(const IndexMask &node_mask)
{
  if (compact_mesh_nodes_.is_empty()) {
    return;
  }
  node_mask.foreach_index([&](const int i) {
    if (i < compact_mesh_nodes_.size() && compact_mesh_nodes_[i]) {
      compact_mesh_nodes_[i]->positions_dirty = true;
      compact_mesh_nodes_[i]->normals_dirty = true;
    }
  });
}

void DrawCacheImpl::tag_compact_mesh_indices(const IndexMask &node_mask)
{
  if (compact_mesh_nodes_.is_empty()) {
    return;
  }
  node_mask.foreach_index([&](const int i) {
    if (i < compact_mesh_nodes_.size() && compact_mesh_nodes_[i]) {
      compact_mesh_nodes_[i]->indices_dirty = true;
    }
  });
}

void DrawCacheImpl::tag_compact_mesh_layout(const IndexMask &node_mask)
{
  if (compact_mesh_nodes_.is_empty()) {
    return;
  }
  node_mask.foreach_index([&](const int i) {
    if (i < compact_mesh_nodes_.size() && compact_mesh_nodes_[i]) {
      compact_mesh_nodes_[i]->layout_dirty = true;
    }
  });
}

/* Reuse the PBVH's existing local vertex map and order, including shared
 * boundary vertices. No duplicate hash table is needed for compact IBO construction. */
static gpu::IndexBufPtr create_tri_index_compact_mesh(const OffsetIndices<int> faces,
                                                      const Span<int> corner_verts,
                                                      const Span<int3> corner_tris,
                                                      const VArray<bool> &hide_poly,
                                                      const bke::pbvh::MeshNode &node)
{
  const bke::pbvh::MeshNode::LocalVertMap &local_verts = node.vert_indices_;
  BLI_assert(local_verts.size() == node.all_verts().size());
  int triangles_num = 0;
  for (const int face : node.faces()) {
    if (hide_poly.is_empty() || !hide_poly[face]) {
      triangles_num += bke::mesh::face_triangles_num(faces[face].size());
    }
  }
  GPUIndexBufBuilder builder;
  GPU_indexbuf_init(&builder, GPU_PRIM_TRIS, triangles_num, INT_MAX);
  MutableSpan<uint3> data = GPU_indexbuf_get_data(&builder).cast<uint3>();
  int triangle = 0;
  for (const int face : node.faces()) {
    if (!hide_poly.is_empty() && hide_poly[face]) {
      continue;
    }
    for (const int3 &tri : corner_tris.slice(bke::mesh::face_triangles_range(faces, face))) {
      for (const int j : IndexRange(3)) {
        const int local_vertex = local_verts.index_of(corner_verts[tri[j]]);
        BLI_assert(local_vertex >= 0 && local_vertex < node.all_verts().size());
        data[triangle][j] = local_vertex;
      }
      triangle++;
    }
  }
  BLI_assert(triangle == triangles_num);
  return gpu::IndexBufPtr(
      GPU_indexbuf_build_ex(&builder, 0, node.all_verts().size(), false));
}

Span<gpu::Batch *> DrawCacheImpl::ensure_compact_mesh_tris_batches(
    const Object &object, const ViewportRequest &request, const IndexMask &nodes_to_update)
{
  /* Compact rendering and its diagnostics have independent opt-in controls.
   * Keep the measurement path out of trace-off performance comparisons. */
  static const bool trace = []() {
    const char *value = std::getenv("BLENDER_SCULPT_V4_COMPACT_TRACE");
    return value && value[0] == '1' && value[1] == '\0';
  }();
  const double start = trace ? BLI_time_now_seconds() : 0.0;
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  BLI_assert(pbvh.type() == bke::pbvh::Type::Mesh);
  const Span<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
  const Mesh &mesh = DRW_object_get_data_for_drawing<Mesh>(object);
  const OffsetIndices<int> faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();
  const bke::AttributeAccessor attributes = mesh.attributes();
  const VArray<bool> sharp_faces = *attributes.lookup<bool>("sharp_face", bke::AttrDomain::Face);
  const Object &object_orig = *DEG_get_original(&object);
  const Mesh &orig_mesh = *id_cast<const Mesh *>(object_orig.data);
  const bke::AttributeAccessor orig_attributes = orig_mesh.attributes();
  const VArray<bool> hide_poly = *orig_attributes.lookup<bool>(".hide_poly", bke::AttrDomain::Face);

  /* Pointer/size identity alone cannot detect an in-place partition replacement.
   * Retire all compact entries on the draw thread before reading a new partition,
   * including nodes not requested by the current viewport. Borrowed batch pointers
   * are cleared before their owners; legacy cache ownership is independent. */
  if (compact_mesh_partition_ != pbvh.partition_generation()) {
    compact_mesh_draw_batches_.clear();
    compact_mesh_nodes_.clear();
    compact_halo_.clear();
    compact_halo_partition_ = 0;
    compact_mesh_partition_ = pbvh.partition_generation();
  }
  this->prepare_compact_mesh_normal_halo(pbvh, orig_mesh);
  compact_mesh_nodes_.resize(nodes.size());
  compact_mesh_draw_batches_.resize(nodes.size(), nullptr);

  /* Optional admission-only policy. Existing legacy buffers may be borrowed
   * by other viewport passes, so never evict them here. Prefer their reuse
   * if both geometry attributes already exist when a compact entry is created. */
  static const bool avoid_duplicate = []() {
    const char *value = std::getenv("BLENDER_SCULPT_V4_COMPACT_AVOID_DUPLICATE");
    return value && value[0] == '1' && value[1] == '\0';
  }();
  const AttributeData *legacy_positions = avoid_duplicate ?
      attribute_vbos_.lookup_ptr(CustomRequest::Position) : nullptr;
  const AttributeData *legacy_normals = avoid_duplicate ?
      attribute_vbos_.lookup_ptr(CustomRequest::Normal) : nullptr;

  /* Independent owners prevent mixing compact and per-corner VBOs between viewport requests.
   * Layout changes discard the dependent batch before its borrowed buffers are released. */
  nodes_to_update.foreach_index(
      [&](const int i) {
        std::unique_ptr<CompactMeshNodeData> &entry = compact_mesh_nodes_[i];
        const bke::pbvh::MeshNode &node = nodes[i];
        const Span<int> verts = node.all_verts();
        const Span<int> node_faces = node.faces();
        if (entry && (entry->layout_dirty || entry->verts_identity != verts.data() ||
                      entry->faces_identity != node_faces.data() ||
                      entry->verts_num != verts.size() || entry->faces_num != node_faces.size() ||
                      entry->corners_num != node.corners_num()))
        {
          entry.reset();
          compact_mesh_draw_batches_[i] = nullptr;
        }
        if (!entry) {
          entry = std::make_unique<CompactMeshNodeData>();
          entry->verts_identity = verts.data();
          entry->faces_identity = node_faces.data();
          entry->verts_num = verts.size();
          entry->faces_num = node_faces.size();
          entry->corners_num = node.corners_num();
          entry->legacy_preferred = avoid_duplicate &&
              (verts.size() >= node.corners_num() ||
               (legacy_positions && legacy_normals &&
                i < legacy_positions->vbos.size() && i < legacy_normals->vbos.size() &&
                legacy_positions->vbos[i] && legacy_normals->vbos[i]));
          entry->supported = !verts.is_empty() && !entry->legacy_preferred;
          for (const int face : node_faces) {
            if (!sharp_faces.is_empty() && sharp_faces[face]) {
              entry->supported = false;
              break;
            }
          }
        }
      },
      exec_mode::grain_size(64));

  IndexMaskMemory memory;
  const IndexMask compact_mask = IndexMask::from_predicate(
      nodes_to_update, memory, [&](const int i) { return compact_mesh_nodes_[i]->supported; });
  const IndexMask fallback_mask = IndexMask::from_predicate(
      nodes_to_update, memory, [&](const int i) { return !compact_mesh_nodes_[i]->supported; });
  const IndexMask position_mask = IndexMask::from_predicate(
      compact_mask, memory, [&](const int i) { return compact_mesh_nodes_[i]->positions_dirty; });
  const IndexMask normal_mask = IndexMask::from_predicate(
      compact_mask, memory, [&](const int i) {
        const CompactMeshNodeData &entry = *compact_mesh_nodes_[i];
        return entry.normals_dirty || entry.normal_generation != compact_mesh_normal_generation_;
      });
  const IndexMask index_mask = IndexMask::from_predicate(
      compact_mask, memory, [&](const int i) { return compact_mesh_nodes_[i]->indices_dirty; });
  const double select_end = trace ? BLI_time_now_seconds() : 0.0;

  if (!index_mask.is_empty()) {
    const Span<int3> corner_tris = mesh.corner_tris();
    index_mask.foreach_index(
        [&](const int i) {
          CompactMeshNodeData &entry = *compact_mesh_nodes_[i];
          GPU_BATCH_DISCARD_SAFE(entry.batch);
          entry.triangles = create_tri_index_compact_mesh(
              faces, corner_verts, corner_tris, hide_poly, nodes[i]);
          entry.indices_dirty = false;
        },
        exec_mode::grain_size(1));
  }
  const double indices_end = trace ? BLI_time_now_seconds() : 0.0;
  if (!position_mask.is_empty()) {
    const Span<float3> positions = bke::pbvh::vert_positions_eval_from_eval(object);
    position_mask.foreach_index(
        [&](const int i) {
          CompactMeshNodeData &entry = *compact_mesh_nodes_[i];
          if (!entry.positions) {
            entry.positions = gpu::VertBufPtr(GPU_vertbuf_create_with_format(position_format()));
          }
          const Span<int> verts = nodes[i].all_verts();
          GPU_vertbuf_data_alloc(*entry.positions, verts.size());
          float3 *data = entry.positions->data<float3>().data();
          for (const int j : verts.index_range()) {
            data[j] = positions[verts[j]];
          }
        },
        exec_mode::grain_size(1));
  }
  if (!normal_mask.is_empty()) {
    const Span<float3> normals = bke::pbvh::vert_normals_eval_from_eval(object);
    normal_mask.foreach_index(
        [&](const int i) {
          CompactMeshNodeData &entry = *compact_mesh_nodes_[i];
          if (!entry.normals) {
            entry.normals = gpu::VertBufPtr(GPU_vertbuf_create_with_format(normal_format()));
          }
          const Span<int> verts = nodes[i].all_verts();
          GPU_vertbuf_data_alloc(*entry.normals, verts.size());
          short4 *data = entry.normals->data<short4>().data();
          for (const int j : verts.index_range()) {
            data[j] = normal_float_to_short(normals[verts[j]]);
          }
        },
        exec_mode::grain_size(1));
  }
  const double fill_end = trace ? BLI_time_now_seconds() : 0.0;
  /* GPU calls stay on the draw thread, as in flush_vbo_data(). */
  position_mask.foreach_index([&](const int i) {
    CompactMeshNodeData &entry = *compact_mesh_nodes_[i];
    GPU_vertbuf_use(entry.positions.get());
    entry.positions_dirty = false;
  });
  normal_mask.foreach_index([&](const int i) {
    CompactMeshNodeData &entry = *compact_mesh_nodes_[i];
    GPU_vertbuf_use(entry.normals.get());
    entry.normals_dirty = false;
    entry.normal_generation = compact_mesh_normal_generation_;
  });
  const double upload_end = trace ? BLI_time_now_seconds() : 0.0;
  compact_mask.foreach_index(
      [&](const int i) {
        CompactMeshNodeData &entry = *compact_mesh_nodes_[i];
        if (!entry.batch) {
          entry.batch = GPU_batch_create(GPU_PRIM_TRIS, nullptr, entry.triangles.get());
          GPU_batch_vertbuf_add(entry.batch, entry.positions.get(), false);
          GPU_batch_vertbuf_add(entry.batch, entry.normals.get(), false);
        }
        compact_mesh_draw_batches_[i] = entry.batch;
      },
      exec_mode::grain_size(64));
  if (!fallback_mask.is_empty()) {
    const Span<gpu::Batch *> legacy = this->ensure_tris_batches_legacy(
        object, request, fallback_mask);
    fallback_mask.foreach_index([&](const int i) { compact_mesh_draw_batches_[i] = legacy[i]; });
  }
  if (trace && avoid_duplicate && !fallback_mask.is_empty()) {
    int64_t preferred = 0;
    fallback_mask.foreach_index([&](const int i) {
      preferred += int(compact_mesh_nodes_[i]->legacy_preferred);
    });
    if (preferred) {
      std::fprintf(stderr,
                   "[SculptMeshV4CompactAdmission] legacy_preferred=%lld fallback=%lld\n",
                   static_cast<long long>(preferred),
                   static_cast<long long>(fallback_mask.size()));
    }
  }
  const double end = trace ? BLI_time_now_seconds() : 0.0;
  /* Report compact uploads separately; estimates exclude IBOs and legacy fallback nodes. */
  if (trace && (!position_mask.is_empty() || !normal_mask.is_empty() || !index_mask.is_empty())) {
    int64_t position_elements = 0, normal_elements = 0, legacy_elements = 0;
    position_mask.foreach_index([&](const int i) {
      position_elements += nodes[i].all_verts().size();
      legacy_elements += int64_t(nodes[i].corners_num()) * 12;
    });
    normal_mask.foreach_index([&](const int i) {
      normal_elements += nodes[i].all_verts().size();
      legacy_elements += int64_t(nodes[i].corners_num()) * 8;
    });
    const double payload = double(position_elements) * 12 + double(normal_elements) * 8;
    std::fprintf(stderr,
                 "[SculptMeshV4Compact] requested=%lld compact=%lld fallback=%lld "
                 "pos_nodes=%lld normal_nodes=%lld index_nodes=%lld pos_elements=%lld "
                 "normal_elements=%lld payload_est=%.3f MiB legacy_payload_est=%.3f MiB "
                 "total=%.3f ms select=%.3f indices=%.3f fill=%.3f upload_call=%.3f rest=%.3f\n",
                 static_cast<long long>(nodes_to_update.size()),
                 static_cast<long long>(compact_mask.size()),
                 static_cast<long long>(fallback_mask.size()),
                 static_cast<long long>(position_mask.size()),
                 static_cast<long long>(normal_mask.size()),
                 static_cast<long long>(index_mask.size()),
                 static_cast<long long>(position_elements),
                 static_cast<long long>(normal_elements), payload / (1024.0 * 1024.0),
                 double(legacy_elements) / (1024.0 * 1024.0),
                 (end - start) * 1000.0, (select_end - start) * 1000.0,
                 (indices_end - select_end) * 1000.0, (fill_end - indices_end) * 1000.0,
                 (upload_end - fill_end) * 1000.0, (end - upload_end) * 1000.0);
  }
  return compact_mesh_draw_batches_;
}

Span<gpu::Batch *> DrawCacheImpl::ensure_tris_batches(const Object &object,
                                                      const ViewportRequest &request,
                                                      const IndexMask &nodes_to_update)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  if (sculpt_mesh_v4_compact_enabled() && pbvh.type() == bke::pbvh::Type::Mesh &&
      sculpt_mesh_v4_compact_request_supported(request))
  {
    return this->ensure_compact_mesh_tris_batches(object, request, nodes_to_update);
  }
  return this->ensure_tris_batches_legacy(object, request, nodes_to_update);
}

Span<gpu::Batch *> DrawCacheImpl::ensure_tris_batches_legacy(const Object &object,
                                                      const ViewportRequest &request,
                                                      const IndexMask &nodes_to_update)
{
  const Object &object_orig = *DEG_get_original(&object);
  const OrigMeshData orig_mesh_data{*id_cast<const Mesh *>(object_orig.data)};
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);

  const bool multires_draw_probe = pbvh.type() == bke::pbvh::Type::Grids &&
      multires_draw_profile_v01::path();
  const bool v3deep = multires_draw_probe ||
      (sculpt_mesh_v3deep_enabled() && pbvh.type() == bke::pbvh::Type::Mesh);
  const double v3deep_start = v3deep ? BLI_time_now_seconds() : 0.0;
  this->ensure_use_flat_layout(object, orig_mesh_data);
  this->free_nodes_with_changed_topology(pbvh);

  /* C5: inspect full-layout bounds before constructing draw buffers.
   * Keep this in the existing opt-in profiling path; do not silently drop
   * nodes or mark dirty buffers clean on a diagnostic risk observation. */
  if (multires_draw_probe) {
    const SubdivCCG &ccg = *object.runtime->sculpt_session->subdiv_ccg;
    const auto nodes = pbvh.nodes<bke::pbvh::GridsNode>();
    uint64_t peak_vertices = 0, peak_tri = 0, peak_lines = 0;
    int64_t invalid = 0, risky = 0;
    nodes_to_update.foreach_index([&](const int i) {
      const auto counts = node_limits::full_display(
          nodes[i].grids().size(), ccg.grid_size, use_flat_layout_[i]);
      invalid += !counts.valid;
      risky += counts.valid && !counts.representable();
      peak_vertices = std::max(peak_vertices, counts.vertices);
      peak_tri = std::max(peak_tri, counts.triangle_indices);
      peak_lines = std::max(peak_lines, counts.line_indices);
    });
    multires_draw_profile_v01::log(
        "[STABLE01_C5_NODE_LIMITS] nodes=%lld invalid=%lld full_display_risk=%lld "
        "max_vertices=%llu max_tri_indices=%llu max_line_indices=%llu authority=0\n",
        static_cast<long long>(nodes_to_update.size()), static_cast<long long>(invalid),
        static_cast<long long>(risky), static_cast<unsigned long long>(peak_vertices),
        static_cast<unsigned long long>(peak_tri), static_cast<unsigned long long>(peak_lines));
  }

  const double v3deep_indices_start = v3deep ? BLI_time_now_seconds() : 0.0;
  const Span<gpu::IndexBufPtr> ibos = this->ensure_tri_indices(
      object, orig_mesh_data, nodes_to_update, request.use_coarse_grids);

  const double v3deep_attrs_start = v3deep ? BLI_time_now_seconds() : 0.0;
  for (const AttributeRequest &attr : request.attributes) {
    this->ensure_attribute_data(object, orig_mesh_data, attr, nodes_to_update);
  }

  const double v3deep_batches_start = v3deep ? BLI_time_now_seconds() : 0.0;
  /* Collect VBO spans in a different loop because #ensure_attribute_data invalidates the allocated
   * arrays when its map is changed. */
  Vector<Span<gpu::VertBufPtr>> attr_vbos;
  bool geometry_v01_added = false;
  for (const AttributeRequest &attr : request.attributes) {
    if (multires_geometry_buffer_v01_enabled() && pbvh.type() == bke::pbvh::Type::Grids) {
      if (const CustomRequest *type = std::get_if<CustomRequest>(&attr)) {
        if (*type == CustomRequest::Position || *type == CustomRequest::Normal) {
          if (!geometry_v01_added) {
            attr_vbos.append(grid_geometry_v01_.vbos);
            geometry_v01_added = true;
          }
          continue;
        }
      }
    }
    if (const AttributeData *attr_data = attribute_vbos_.lookup_ptr(attr)) {
      attr_vbos.append(attr_data->vbos);
    }
  }

  /* Except for the first iteration of the draw loop, we only need to rebuild batches for nodes
   * with changed topology (visible triangle count). */
  Vector<gpu::Batch *> &batches = tris_batches_.lookup_or_add_default(request);
  batches.resize(pbvh.nodes_num(), nullptr);
  nodes_to_update.foreach_index(
      [&](const int i) {
        if (!batches[i]) {
          batches[i] = GPU_batch_create(
              GPU_PRIM_TRIS, nullptr, ibos.is_empty() ? nullptr : ibos[i].get());
          for (const Span<gpu::VertBufPtr> vbos : attr_vbos) {
            GPU_batch_vertbuf_add(batches[i], vbos[i].get(), false);
          }
        }
      },
      exec_mode::grain_size(64));

  /* S300-M1: separately report logical cached payload, not physical GPU residency.
   * Shared index ranges may overlap. Do not sum them with shared owners. */
  const char *ledger_env = std::getenv("BLENDER_MULTIRES_DRAW_LEDGER_S300");
  if (multires_draw_probe && ledger_env && std::strcmp(ledger_env, "1") == 0) {
    const auto vbo_bytes = [](const Span<gpu::VertBufPtr> buffers) {
      uint64_t total = 0;
      for (const gpu::VertBufPtr &buffer : buffers) {
        if (buffer) {
          total += buffer->size_alloc_get();
        }
      }
      return total;
    };
    const auto ibo_bytes = [](const Span<gpu::IndexBufPtr> buffers) {
      uint64_t total = 0;
      for (const gpu::IndexBufPtr &buffer : buffers) {
        if (buffer) {
          total += buffer->size_get();
        }
      }
      return total;
    };
    uint64_t attributes = 0, shared_owners = 0;
    for (const AttributeData &data : attribute_vbos_.values()) {
      attributes += vbo_bytes(data.vbos);
    }
    for (const gpu::IndexBufPtr &buffer : shared_grid_tri_indices_.values()) {
      if (buffer) {
        shared_owners += buffer->size_get();
      }
    }
    const uint64_t geometry = vbo_bytes(grid_geometry_v01_.vbos);
    const uint64_t tri_ranges = ibo_bytes(tris_ibos_) + ibo_bytes(tris_ibos_coarse_);
    const uint64_t line_ranges = ibo_bytes(lines_ibos_) + ibo_bytes(lines_ibos_coarse_);
    multires_draw_profile_v01::log(
        "[MULTIRES_DRAW_LEDGER_S300] geometry_vbo_bytes=%llu attribute_vbo_bytes=%llu "
        "triangle_range_bytes=%llu line_range_bytes=%llu shared_owner_bytes=%llu "
        "requested_nodes=%lld total_nodes=%lld tracked_global_vbo_bytes=%llu\n",
        static_cast<unsigned long long>(geometry), static_cast<unsigned long long>(attributes),
        static_cast<unsigned long long>(tri_ranges), static_cast<unsigned long long>(line_ranges),
        static_cast<unsigned long long>(shared_owners),
        static_cast<long long>(nodes_to_update.size()), static_cast<long long>(pbvh.nodes_num()),
        static_cast<unsigned long long>(GPU_vertbuf_get_memory_usage_size()));
  }
  if (multires_draw_probe) {
    const double end = BLI_time_now_seconds();
    multires_draw_profile_v01::log(
        "[MULTIRES_CACHE] requested=%lld attrs=%lld coarse=%d layout_ms=%.3f "
        "indices_ms=%.3f attributes_ms=%.3f batches_ms=%.3f total_ms=%.3f\n",
        static_cast<long long>(nodes_to_update.size()),
        static_cast<long long>(request.attributes.size()), int(request.use_coarse_grids),
        (v3deep_indices_start - v3deep_start) * 1000.0,
        (v3deep_attrs_start - v3deep_indices_start) * 1000.0,
        (v3deep_batches_start - v3deep_attrs_start) * 1000.0,
        (end - v3deep_batches_start) * 1000.0, (end - v3deep_start) * 1000.0);
  }

  if (v3deep && !multires_draw_probe) {
    const double end = BLI_time_now_seconds();
    if ((end - v3deep_start) * 1000.0 >= 1.0) {
      std::fprintf(stderr,
                   "[SculptMeshV3Cache] requested=%lld attrs=%lld total=%.3f ms "
                   "layout_topology=%.3f indices=%.3f attributes=%.3f batches=%.3f\n",
                   static_cast<long long>(nodes_to_update.size()),
                   static_cast<long long>(request.attributes.size()),
                   (end - v3deep_start) * 1000.0,
                   (v3deep_indices_start - v3deep_start) * 1000.0,
                   (v3deep_attrs_start - v3deep_indices_start) * 1000.0,
                   (v3deep_batches_start - v3deep_attrs_start) * 1000.0,
                   (end - v3deep_batches_start) * 1000.0);
    }
  }
  return batches;
}

Span<gpu::Batch *> DrawCacheImpl::ensure_lines_batches(const Object &object,
                                                       const ViewportRequest &request,
                                                       const IndexMask &nodes_to_update)
{
  const Object &object_orig = *DEG_get_original(&object);
  const OrigMeshData orig_mesh_data(*id_cast<const Mesh *>(object_orig.data));
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);

  this->ensure_use_flat_layout(object, orig_mesh_data);
  this->free_nodes_with_changed_topology(pbvh);

  const Span<gpu::VertBufPtr> position = this->ensure_attribute_data(
      object, orig_mesh_data, CustomRequest::Position, nodes_to_update);
  const Span<gpu::IndexBufPtr> lines = this->ensure_lines_indices(
      object, orig_mesh_data, nodes_to_update, request.use_coarse_grids);

  /* Except for the first iteration of the draw loop, we only need to rebuild batches for nodes
   * with changed topology (visible triangle count). */
  Vector<gpu::Batch *> &batches = request.use_coarse_grids ? lines_batches_coarse_ :
                                                             lines_batches_;
  batches.resize(pbvh.nodes_num(), nullptr);
  nodes_to_update.foreach_index(
      [&](const int i) {
        if (!batches[i]) {
          batches[i] = GPU_batch_create(GPU_PRIM_LINES, nullptr, lines[i].get());
          GPU_batch_vertbuf_add(batches[i], position[i].get(), false);
        }
      },
      exec_mode::grain_size(64));

  return batches;
}

Span<int> DrawCacheImpl::ensure_material_indices(const Object &object)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  if (material_indices_.size() != pbvh.nodes_num()) {
    const Object &object_orig = *DEG_get_original(&object);
    const OrigMeshData orig_mesh_data(*id_cast<const Mesh *>(object_orig.data));
    material_indices_ = calc_material_indices(object, orig_mesh_data);
  }
  return material_indices_;
}

}  // namespace draw::pbvh
}  // namespace blender
