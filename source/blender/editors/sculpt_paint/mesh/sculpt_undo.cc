/* SPDX-FileCopyrightText: 2006 by Nicholas Bishop. All rights reserved.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup edsculpt
 * Implements the Sculpt Mode undo system.
 *
 * Usage Guide
 * ===========
 *
 * The sculpt undo system is a delta-based system. Each undo step stores the difference with the
 * prior one.
 *
 * To use the sculpt undo system, you must call #push_begin inside an operator exec or invoke
 * callback (#geometry_begin may be called if you wish to save a non-delta copy of the entire
 * mesh). This will initialize the sculpt undo stack and set up an undo step.
 *
 * At the end of the operator you should call #push_end.
 *
 * #push_begin and #geometry_begin both take a #wmOperatorType as an argument. There are _ex
 * versions that allow a custom name; try to avoid using them. These can break the redo panel since
 * it requires the undo push to have the same name as the calling operator.
 */
#include "sculpt_undo.hh"
#include "sculpt_polypaint_v04_api.hh"
#include "sculpt_facesets_l0_snapshot_v02.hh"
#include "sculpt_facesets_grid_undo_v17.hh"
#include "sculpt_layer_delta_smooth_v01.hh"
#include "BKE_sculpt_facesets_visibility_rc2.hh"
#include "BKE_modifier.hh"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>

#include <limits>
#include <new>
#include <stdexcept>
#include <mutex>
#include <vector>
#include "BLI_set.hh"
#include <zstd.h>

#include "CLG_log.h"

#include "MEM_guardedalloc.h"
#include "BLI_array.hh"
#include "BLI_bit_vector.hh"
#include "BLI_bit_group_vector.hh"
#include "BLI_compression.hh"
#include "BLI_enumerable_thread_specific.hh"
#include "BLI_listbase.h"
#include "BLI_map.hh"
#include "BLI_memory_counter.hh"
#include "BLI_memory_utils.hh"
#include "BLI_time.h"
#include "BLI_string_utf8.h"
#include "BLI_task.h"
#include "BLI_utildefines.h"
#include "BLI_vector.hh"

#include "DNA_key_types.h"
#include "DNA_modifier_types.h"
#include "DNA_object_types.h"
#include "DNA_scene_types.h"
#include "DNA_screen_types.h"

#include "BKE_attribute.hh"
#include "BKE_attribute_legacy_convert.hh"
#include "BKE_ccg.hh"
#include "BKE_context.hh"
#include "BKE_customdata.hh"
#include "BKE_global.hh"
#include "BKE_key.hh"
#include "BKE_layer.hh"
#include "BKE_main.hh"
#include "BKE_mesh.hh"
#include "BKE_mesh_types.hh"
#include "BKE_multires.hh"
#include "BKE_multires_grid_fingerprint.hh"
#include "BKE_multires_mask_undo_resample.hh"
#include "BKE_sculpt_cold_start_profile.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BKE_multires_layer_residual_stable01.hh"
#include "BKE_object.hh"
#include "BKE_object_types.hh"
#include "BKE_paint.hh"
#include "BKE_paint_types.hh"
#include "BKE_scene.hh"
#include "BKE_report.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_ccg.hh"
#include "BKE_undo_system.hh"

/* TODO(sergey): Ideally should be no direct call to such low level things. */
#include "BKE_subdiv_eval.hh"

#include "DEG_depsgraph.hh"
#include "DEG_depsgraph_query.hh"

#include "WM_api.hh"
#include "WM_types.hh"

#include "RNA_access.hh"
#include "RNA_define.hh"

#include "ED_geometry.hh"
#include "ED_object.hh"
#include "ED_sculpt.hh"
#include "ED_undo.hh"

#include "bmesh.hh"
#include "mesh_brush_common.hh"
#include "paint_hide.hh"
#include "sculpt_color.hh"
#include "sculpt_dyntopo.hh"
#include "sculpt_face_set.hh"
#include "sculpt_intern.hh"
#include "sculpt_layer_detail_v01.hh"

#include "sculpt_polypaint_v04_snapshot.hh"

namespace blender {

// #define DEBUG_TIME

#ifdef DEBUG_TIME
#  include "BLI_timeit.hh"
#endif

static CLG_LogRef LOG = {"undo.sculpt"};

namespace ed::sculpt_paint::undo {

/* Implementation of undo system for objects in sculpt mode.
 *
 * Each undo step in sculpt mode consists of list of nodes, each node contains a flat array of data
 * related to the step type.
 *
 * Node type used for undo depends on specific operation and active sculpt mode ("regular" or
 * dynamic topology).
 *
 * Regular sculpt brushes will use Position, HideVert, HideFace, Mask, FaceSet nodes. These
 * nodes are created for every BVH node which is affected by the brush. The undo push for the node
 * happens BEFORE modifications. This makes the operation undo to work in the following way: for
 * every node in the undo step swap happens between node in the undo stack and the corresponding
 * value in the BVH. This is how redo is possible after undo.
 *
 * The COORDS, HIDDEN or MASK type of nodes contains arrays of the corresponding values.
 *
 * Operations like Symmetrize are using GEOMETRY type of nodes which pushes the entire state of the
 * mesh to the undo stack. This node contains all CustomData layers.
 *
 * The tricky aspect of this undo node type is that it stores mesh before and after modification.
 * This allows the undo system to both undo and redo the symmetrize operation within the
 * pre-modified-push of other node type behavior, but it uses more memory that it seems it should
 * be.
 *
 * The dynamic topology undo nodes are handled somewhat separately from all other ones and the idea
 * there is to store log of operations: which vertices and faces have been added or removed.
 *
 * Begin of dynamic topology sculpting mode have own node type. It contains an entire copy of mesh
 * since just enabling the dynamic topology mode already does modifications on it.
 *
 * End of dynamic topology and symmetrize in this mode are handled in a special manner as well. */

#define NO_ACTIVE_LAYER bke::AttrDomain::Auto

/* FS17: preserve the retained master's uniform/dense representation.
 * Ownership is exclusive: the snapshot copies dense input once and exchanges
 * descriptors with the live master on Undo/Redo, without allocating. */
struct FaceSetGridAllocationV17 {
  static int *allocate(const int count)
  {
    return MEM_new_array_uninitialized<int>(count, "HR compact Face Set Undo");
  }
  static void free(int *ids) { MEM_delete(ids); }
};
using FaceSetGridUndoV17 = FaceSetGridSnapshotV17<MultiresFaceSetGrid, FaceSetGridAllocationV17>;

struct Node {
  Array<float3, 0> position;
  Array<float3, 0> orig_position;
  Array<float3, 0> normal;
  Array<float4, 0> col;
  /* Persisted COLOR master CCG side, independent of current Sculpt Level. */
  int grid_color_side = 0;
  /* Track implicit (base attribute) vs actual master colors for Undo. */
  BitVector<0> grid_color_present;
  Array<float, 0> mask;
  /* Lower-level Mask Undo must retain fine samples lost by clipping/resampling.
   * Only grids in this Undo node are stored, never the whole surface. */
  Array<float, 0> mask_master;
  int mask_master_side = 0;
  int mask_master_level = 0;
  Vector<int> mask_master_grids;

  Array<float4, 0> loop_col;

  /* Mesh. */

  Array<int, 0> vert_indices;
  int unique_verts_num;

  /**
   * \todo Storing corners rather than faces is unnecessary.
   */
  Vector<int, 0> corner_indices;

  BitVector<0> vert_hidden;
  BitVector<0> face_hidden;

  /* Multires. */

  /** Indices of grids in the pbvh::Tree node. */
  Array<int, 0> grids;
  BitGroupVector<0> grid_hidden;

  /* SCULPT_LAYER_UNDO_PERSISTENT_V3.
   * Pre-stroke persistent, unweighted displacement of the active Sculpt Layer for these grids.
   * The layer can be stored at the Multires top level even when the live CCG is lower level. */
  Array<float3, 0> sculpt_layer_disps;
  /* Capture physical allocation identity independently of expanded values. */
  Array<uint8_t, 0> sculpt_layer_presence;
  bool sculpt_layer_packed = false;
  int sculpt_layer_grid_area = 0;

  /* Sculpt Face Sets */
  Array<int, 0> face_sets;

  /* High-resolution Multires Face Set master values for this undo node's grids. */
  Array<int, 0> grid_face_sets;
  std::unique_ptr<FaceSetGridUndoV17> grid_face_sets_v17;
  int grid_face_set_side = 0;

  Vector<int> face_indices;
};

struct SculptAttrRef {
  bke::AttrDomain domain;
  eCustomDataType type;
  char name[MAX_CUSTOMDATA_LAYER_NAME];
  bool was_set;
};

/* Storage of geometry for the undo node.
 * Is used as a storage for either original or modified geometry. */
struct NodeGeometry {
  /* Is used for sanity check, helping with ensuring that two and only two
   * geometry pushes happened in the undo stack. */
  bool is_initialized;

  bke::AttributeStorage attribute_storage;
  CustomData vert_data;
  CustomData edge_data;
  CustomData corner_data;
  CustomData face_data;
  int *face_offset_indices;
  const ImplicitSharingInfo *face_offsets_sharing_info;
  int verts_num;
  int edges_num;
  int corners_num;
  int faces_num;
};

struct Node;
struct PositionUndoStorage;

/* Layer UID is local to the already resolved logical modifier. */
static bool undo_layer_matches(const MultiresSculptLayer &layer, int uid, const std::string &name)
{
  return bke::multires_layer_residual::identity_matches(uid, name, layer.sculpt_uid, layer.name);
}
static MultiresSculptLayer *undo_find_layer(MultiresModifierData &mmd, int uid, const std::string &name)
{
  MultiresSculptLayer *result = nullptr;
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (!undo_layer_matches(layer, uid, name)) continue;
    if (result) return nullptr;
    result = &layer;
  }
  return result;
}
static bool undo_layer_stack_identity_valid(const MultiresModifierData &mmd)
{
  if (mmd.sculpt_layer_uid_high_water < 0) return false;
  for (const MultiresSculptLayer &a : mmd.sculpt_layers) {
    if (a.sculpt_uid < 0) return false;
    for (const MultiresSculptLayer &b : mmd.sculpt_layers) {
      if (&a != &b && bke::multires_layer_residual::identity_matches(
                          a.sculpt_uid, a.name, b.sculpt_uid, b.name)) return false;
    }
  }
  return true;
}

/* SCULPT_LAYER_UNDO_METADATA_V1 */
struct SculptLayerUndoMetadata {
  std::string name;
  float strength;
  bool visible;
  int group_id;
  int group_flag;
  std::string group_name;
  int uid = 0;
  bool saved_visible = false;
};

struct SculptLayerUndoDeletedItem {
  int index = -1;
  std::string name;
  MultiresSculptLayer *layer = nullptr;
  int uid = 0;

  SculptLayerUndoDeletedItem() = default;
  SculptLayerUndoDeletedItem(const int index, MultiresSculptLayer *layer)
      : index(index), name(layer ? layer->name : ""), layer(layer), uid(layer ? layer->sculpt_uid : 0)
  {}
  SculptLayerUndoDeletedItem(const SculptLayerUndoDeletedItem &) = delete;
  SculptLayerUndoDeletedItem &operator=(const SculptLayerUndoDeletedItem &) = delete;
  SculptLayerUndoDeletedItem(SculptLayerUndoDeletedItem &&other) noexcept
      : index(other.index), name(std::move(other.name)), layer(other.layer), uid(other.uid)
  {
    other.layer = nullptr;
  }
  SculptLayerUndoDeletedItem &operator=(SculptLayerUndoDeletedItem &&other) noexcept
  {
    if (this != &other) {
      if (layer) {
        bke::multires_layers::destroy_detached(*layer);
      }
      index = other.index;
      name = std::move(other.name);
      layer = other.layer;
      uid = other.uid;
      other.layer = nullptr;
    }
    return *this;
  }
  ~SculptLayerUndoDeletedItem()
  {
    if (layer) {
      bke::multires_layers::destroy_detached(*layer);
    }
  }
};

static bool sculpt_layer_undo_metadata_enabled()
{
  const char *value = std::getenv("BLENDER_SCULPT_LAYER_UNDO_METADATA");
  return value == nullptr || value[0] == '\0' || value[0] != '0';
}


/* SCULPT_LAYER_UNDO_FRAME_V1: store composition metadata, never high-res payloads. */
struct SculptLayerUndoFrameItem {
  std::string name;
  float strength;
  bool visible;
  int uid = 0;
};

static bool sculpt_layer_undo_frame_enabled()
{
  const char *value = std::getenv("BLENDER_SCULPT_LAYER_UNDO_FRAME");
  return value && value[0] == '1';
}


/* CCG coordinates are the sole stroke undo payload. Persistent deltas are written by the
 * normal pending flush; the captured composition frame handles weight/level transitions.
 * Set BLENDER_SCULPT_LAYER_UNDO_CCG=0 to compare the previous persistent implementation. */
static bool sculpt_layer_undo_ccg_enabled()
{
  const char *value = std::getenv("BLENDER_SCULPT_LAYER_UNDO_CCG");
  return value == nullptr || value[0] == '\0' || value[0] != '0';
}

/* SCULPT_LAYER_UNDO_PERSISTENT_V3
 *
 * Position undo for Sculpt Layers must exchange the persistent, unweighted layer payload,
 * not only the already-composed CCG surface. Enabled by default for this fork; set
 * BLENDER_SCULPT_LAYER_UNDO_PERSISTENT_V3=0 for emergency A/B fallback. */
static bool sculpt_layer_undo_persistent_enabled()
{
  const char *value = std::getenv("BLENDER_SCULPT_LAYER_UNDO_PERSISTENT_V3");
  return value == nullptr || value[0] == '\0' || value[0] != '0';
}


struct StepData {
 private:
  bool applied_ = true;

 public:
  /**
   * The type of data stored in this undo step. For historical reasons this is often set when the
   * first undo node is pushed.
   */
  Type type = Type::None;
  /* Transient decode outcome for Position and pre-swap Mask refusals.
   * Keep the existing field name for the shared Undo cursor contract. */
  bool position_restore_rejected = false;
  /* Sticky for this step: an uncertain publication cannot be retried as a clean swap. */
  bool position_recovery_quarantined = false;
  /* Capture the history direction at the first uncertain exchange. */
  bool position_recovery_expected_applied = false;
  std::unique_ptr<ColorMasterSnapshotV04> color_master_v04;
  std::unique_ptr<FaceSetsL0MasterSnapshot> facesets_l0_master;
  std::unique_ptr<bke::facesets_visibility_rc2::Snapshot> facesets_visibility;

  /* Lightweight post-Add state replacing the visible Memfile history entry.
   * The preceding Memfile is retained, not decoded for the first stroke undo. */
  bool layer_add_boundary_anchor = false;
  bool layer_metadata_only = false;

  /** Name of the object associated with this undo data (`object.id.name`). */
  std::string object_name;

  /* Only the OPEN node-map uses PBVH addresses as keys. Never interpret these
   * addresses as persistent Undo identity: a rebuilt tree may reuse them.
   * Non-owning tokens are compared to the current live objects, never dereferenced.
   * Stored Undo/Redo continues to use its existing index and payload authority. */
  const Object *live_node_owner = nullptr;
  unsigned int live_node_owner_uid = 0;
  const ID *live_node_data = nullptr;
  unsigned int live_node_data_uid = 0;
  const SculptSession *live_node_session = nullptr;
  const bke::pbvh::Tree *live_node_tree = nullptr;
  uint64_t live_node_partition = 0;

  /** Name of the object's active shape key when the undo step was created. */
  std::string active_shape_key_name;
  std::string base_modifier_name;
  std::string base_layer_name;
  int base_layer_uid = 0;
  Array<float3> base_layer_deltas;
  std::string layer_frame_modifier;
  Vector<SculptLayerUndoFrameItem> layer_frame;
  int layer_frame_active = -1;
  int layer_frame_level = 0;
  int layer_frame_top_level = 0;
  /* Per-step decision made before the stroke: never pair pending CCG coordinates with
   * stale persistent deltas, or a lower-level surface with a partial top-level snapshot. */
  bool layer_persistent_snapshot_valid = false;
  /* L0 cage edits at the top level need the persistent layer exchange as well
   * as the CCG display swap. Coordinate-only Undo can otherwise reapply an
   * unrelated layer contribution when the restored surface is later flushed. */
  bool layer_l0_persistent = false;
  /* Isolation strokes use unweighted active-layer payload Undo, as L0 Smooth does.
   * Coordinate-only swaps can reapply another weighted layer on pending flush. */
  bool layer_detail_persistent = false;
  /* A refresh restores persistent data without exchanging compressed_positions. Once that
   * happens, those coordinates must no longer be used as the paired redo representation. */
  bool layer_position_buffers_match_payload = true;
  /* The stroke edits native base MDisps while every stored layer is hidden. */
  bool native_multires_base_undo = false;
  std::string layer_metadata_modifier;
  std::string layer_metadata_active_name;
  int layer_metadata_active_uid = 0;
  Vector<SculptLayerUndoMetadata> layer_metadata;
  Vector<SculptLayerUndoDeletedItem> layer_deleted_group;
  std::string layer_deleted_active_name;
  int layer_deleted_active_uid = 0;
  Vector<SculptLayerUndoDeletedItem> layer_merged_group;
  Vector<std::string> layer_merge_live_names;
  Vector<int> layer_merge_live_uids;
  std::string layer_merge_active_name;
  int layer_merge_active_uid = 0;


  /* TODO: Combine the three structs into a variant, since they specify data that is only valid
   * within a single mode. */
  struct {
    /* The number of vertices in the entire mesh. */
    int verts_num;
    /* The number of face corners in the entire mesh. */
    int corners_num;
  } mesh;

  struct {
    /** The number of grids in the entire mesh. A copy of #SubdivCCG::grids_num. */
    int grids_num;
    /** A copy of #SubdivCCG::grid_size. */
    int grid_size;
  } grids;

  struct {
    /**
     * The current log entry for the given BMLog step. Represents the most recent step at the time
     * that this entry is added.
     *
     * There are two usages of this pointer:
     * - If undoing or redoing a enter / exit from Dyntopo, this entry is used to rebuild the
     *   BMLog from all of the relevant entries
     * - When an undo step is no longer valid, this is used to free the data that it holds and
     *   remove it from the underlying list.
     */
    BMLogEntry *bm_entry;

    /* Geometry at the bmesh enter moment. */
    NodeGeometry geometry_enter;
  } bmesh;

  float3 pivot_pos;
  float4 pivot_rot;
  bool pivot_only = false;

  /* Geometry modification operations. */
  /* Original geometry is stored before the modification and is restored from when undoing. */
  NodeGeometry geometry_original;
  /* Modified geometry is stored after the modification and is restored from when redoing. */
  NodeGeometry geometry_modified;

  Mutex nodes_mutex;
  Set<int> mask_master_claimed_grids;

  /**
   * #undo::Node is stored per #pbvh::Node to reduce data storage needed for changes only impacting
   * small portions of the mesh. During undo step creation and brush evaluation we often need to
   * look up the undo state for a specific node. That lookup must be protected by a lock since
   * nodes are pushed from multiple threads. This map speeds up undo node access to reduce the
   * amount of time we wait for the lock.
   *
   * This is only accessible when building the undo step, in between #push_begin and #push_end.
   */
  Map<const bke::pbvh::Node *, std::unique_ptr<Node>> undo_nodes_by_pbvh_node;

  /** Storage of per-node undo data after creation of the undo step is finished. */
  Vector<std::unique_ptr<Node>> nodes;
  std::unique_ptr<PositionUndoStorage> position_step_storage;
  size_t undo_size;

  /** Whether processing code needs to handle the current data as an undo step. */
  bool needs_undo() const
  {
    return applied_;
  }

  void tag_needs_undo()
  {
    applied_ = true;
  }

  void tag_needs_redo()
  {
    applied_ = false;
  }
};

namespace compression {

/* In-process Undo storage only. This prefix cannot be a ZSTD frame magic.
 * Retain exact unfiltered bytes if the encoder returns an error. */
static constexpr char raw_undo_magic[] = {'B', 'S', 'E', '0'};

template<typename T>
static void store_raw_undo(const Span<T> src, Vector<std::byte> &buffer)
{
  buffer.resize(sizeof(raw_undo_magic) + src.size_in_bytes());
  std::memcpy(buffer.data(), raw_undo_magic, sizeof(raw_undo_magic));
  if (!src.is_empty()) {
    std::memcpy(buffer.data() + sizeof(raw_undo_magic), src.data(), src.size_in_bytes());
  }
}

/**
 * Compress a span, using a prefiltering step that can improve compression speed and ratios for
 * certain float data types.
 */
template<typename T>
void filter_compress(const Span<T> src,
                     Vector<std::byte> &filter_buffer,
                     Vector<std::byte> &compress_buffer)
{
  PRF_scope(ProfileCategory::Editor);
  const char *force_raw = std::getenv("BLENDER_SCULPT_UNDO_FORCE_RAW_V01");
  if (src.is_empty() || (force_raw && force_raw[0] == '1' && force_raw[1] == '\0')) {
    store_raw_undo(src, compress_buffer);
    return;
  }
  filter_buffer.resize(src.size_in_bytes());
  filter_transpose_delta(reinterpret_cast<const uint8_t *>(src.data()),
                         reinterpret_cast<uint8_t *>(filter_buffer.data()),
                         src.size(),
                         sizeof(T));

  /* Level 3 gives a good balance of compression performance and ratio, and is also used elsewhere
   * across Blender for calls to #ZSTD_compress. */
  constexpr int zstd_level = 3;
  compress_buffer.resize(ZSTD_compressBound(src.size_in_bytes()));
  const size_t dst_size = ZSTD_compress(compress_buffer.data(),
                                        compress_buffer.size(),
                                        filter_buffer.data(),
                                        filter_buffer.size(),
                                        zstd_level);
  if (ZSTD_isError(dst_size)) {
    store_raw_undo(src, compress_buffer);
    return;
  }
  /* Incompressible nodes need not occupy more retained memory than the
   * existing exact raw representation. Its marker is already supported
   * by all readers; no new encoding or Undo layout. */
  if (dst_size >= sizeof(raw_undo_magic) &&
      dst_size - sizeof(raw_undo_magic) >= size_t(src.size_in_bytes())) {
    store_raw_undo(src, compress_buffer);
    return;
  }

  compress_buffer.resize(dst_size);
}

template<typename T>
void filter_decompress(const Span<std::byte> src, Vector<std::byte> &buffer, Vector<T> &dst)
{
  PRF_scope(ProfileCategory::Editor);
  if (src.size() >= sizeof(raw_undo_magic) &&
      std::memcmp(src.data(), raw_undo_magic, sizeof(raw_undo_magic)) == 0) {
    const int64_t bytes = src.size() - sizeof(raw_undo_magic);
    if (bytes % sizeof(T) != 0) { dst.clear(); return; }
    dst.resize(bytes / sizeof(T));
    if (bytes) {
      std::memcpy(dst.data(), src.data() + sizeof(raw_undo_magic), bytes);
    }
    return;
  }
  const unsigned long long dst_size_in_bytes = ZSTD_getFrameContentSize(src.data(), src.size());
  if (ELEM(dst_size_in_bytes, ZSTD_CONTENTSIZE_ERROR, ZSTD_CONTENTSIZE_UNKNOWN) ||
      dst_size_in_bytes > uint64_t(std::numeric_limits<int64_t>::max()) ||
      dst_size_in_bytes % sizeof(T) != 0) {
    dst.clear();
    return;
  }

  buffer.resize(dst_size_in_bytes);
  const size_t result = ZSTD_decompress(buffer.data(), buffer.size(), src.data(), src.size());
  if (ZSTD_isError(result) || result != dst_size_in_bytes) {
    dst.clear();
    return;
  }

  dst.resize(buffer.size() / sizeof(T));
  unfilter_transpose_delta(reinterpret_cast<const uint8_t *>(buffer.data()),
                           reinterpret_cast<uint8_t *>(dst.data()),
                           dst.size(),
                           sizeof(T));
}

/* Position Undo captures element counts before compression. The frame
 * header is not authority for the size of an allocation. */
template<typename T>
static bool filter_decompress_exact(const Span<std::byte> src,
                                    const int64_t expected_count,
                                    Vector<std::byte> &buffer,
                                    Vector<T> &dst)
{
  dst.clear();
  if (expected_count < 0 ||
      uint64_t(expected_count) > uint64_t(std::numeric_limits<int64_t>::max()) / sizeof(T) ||
      uint64_t(expected_count) > std::numeric_limits<size_t>::max() / sizeof(T)) {
    return false;
  }
  const size_t expected_bytes = size_t(expected_count) * sizeof(T);
  const size_t prefix = sizeof(raw_undo_magic);
  if (src.size() >= prefix && std::memcmp(src.data(), raw_undo_magic, prefix) == 0) {
    if (size_t(src.size()) - prefix != expected_bytes) {
      return false;
    }
  }
  else if (expected_count == 0 || src.is_empty() ||
           ZSTD_getFrameContentSize(src.data(), src.size()) != expected_bytes) {
    return false;
  }
  filter_decompress<T>(src, buffer, dst);
  return dst.size() == expected_count;
}

template void filter_compress<float3>(Span<float3>, Vector<std::byte> &, Vector<std::byte> &);
template void filter_compress<int>(Span<int>, Vector<std::byte> &, Vector<std::byte> &);

template void filter_decompress<float3>(Span<std::byte>, Vector<std::byte> &, Vector<float3> &);
template void filter_decompress<int>(Span<std::byte>, Vector<std::byte> &, Vector<int> &);

}  // namespace compression

/* UNDO_MEMORY_ASYNC_V01: saturating arithmetic for byte reservations. */
static size_t undo_memory_add(const size_t a, const size_t b)
{
  return b > std::numeric_limits<size_t>::max() - a ?
             std::numeric_limits<size_t>::max() : a + b;
}

static size_t node_size_in_bytes(const Node &node);

struct PositionUndoStorage : NonMovable {
  Vector<std::unique_ptr<Node>> nodes_to_compress;
  bool multires_undo;

  Array<Array<std::byte>> compressed_indices;

  /* As undo and redo happen, the data in these arrays is swapped (an undo step becomes a redo
   * step, and vice versa). */
  Array<Array<std::byte>> compressed_positions;

  /* Persistent Sculpt Layer payload paired with compressed_indices. Unlike compressed_positions,
   * this is always the unweighted top-level layer delta, independent of Strength. */
  Array<Array<std::byte>> compressed_layer_disps;
  /* One byte per recorded grid, independent of raw/compressed node ownership.
   * Fixed size across Undo/Redo, populated before transferring nodes. */
  Array<Array<uint8_t>> layer_grid_presence;
  bool sculpt_layer_packed = false;
  bool sculpt_layer_undo = false;
  int sculpt_layer_grid_area = 0;

  Array<int> unique_verts_nums;
  struct NodeExtent {
    int64_t indices;
    int64_t positions;
  };
  /* Immutable across Undo/Redo, including failed compression nodes. */
  Array<NodeExtent> node_extents;

  TaskPool *compression_task_pool = nullptr;
  std::atomic<bool> compression_ready = false;
  std::atomic<bool> compression_started = false;
  /* Immutable storage overhead + atomic payload count. Workers never write StepData
   * or UndoStep. While pending, include retained nodes and output compress bounds. */
  size_t persistent_memory_size = 0;
  int compression_lanes = 1;
  std::atomic<size_t> tracked_memory_size = 0;

  void account_recompressed_size(const size_t old_size, const size_t new_size)
  {
    if (new_size >= old_size) {
      tracked_memory_size.fetch_add(new_size - old_size, std::memory_order_relaxed);
    }
    else {
      tracked_memory_size.fetch_sub(old_size - new_size, std::memory_order_relaxed);
    }
  }

  size_t memory_size_get() const
  {
    return tracked_memory_size.load(std::memory_order_acquire);
  }

  /* A node is either fully compressed or still owned in its native form.
   * In the latter case its original arrays are also its mutable redo storage. */
  Node *raw_node(const int i) const { return nodes_to_compress[i].get(); }

  template<typename T>
  static void copy_raw(const Span<T> src, Vector<T> &dst)
  {
    dst.resize(src.size());
    if (!src.is_empty()) {
      std::memcpy(dst.data(), src.data(), src.size_in_bytes());
    }
  }

  bool read_indices(const int i,
                    const int64_t live_limit,
                    Vector<std::byte> &scratch,
                    Vector<int> &dst) const
  {
    dst.clear();
    if (i < 0 || i >= node_extents.size() || i >= nodes_to_compress.size() ||
        i >= compressed_indices.size()) {
      return false;
    }
    const int64_t count = node_extents[i].indices;
    if (count < 0 || count > live_limit) {
      return false;
    }
    if (const Node *node = raw_node(i)) {
      const Span<int> values = multires_undo ? node->grids.as_span() : node->vert_indices.as_span();
      if (values.size() != count) {
        return false;
      }
      copy_raw<int>(values, dst);
      return true;
    }
    return compression::filter_decompress_exact<int>(compressed_indices[i], count, scratch, dst);
  }

  bool read_positions(const int i,
                      const int64_t live_limit,
                      Vector<std::byte> &scratch,
                      Vector<float3> &dst) const
  {
    dst.clear();
    if (i < 0 || i >= node_extents.size() || i >= nodes_to_compress.size() ||
        i >= compressed_positions.size()) {
      return false;
    }
    const int64_t count = node_extents[i].positions;
    if (count < 0 || count > live_limit) {
      return false;
    }
    if (const Node *node = raw_node(i)) {
      const Span<float3> values = node->orig_position.is_empty() ? node->position.as_span() :
                                                                 node->orig_position.as_span();
      if (values.size() != count) {
        return false;
      }
      copy_raw<float3>(values, dst);
      return true;
    }
    return compression::filter_decompress_exact<float3>(
        compressed_positions[i], count, scratch, dst);
  }

  bool read_layer(const int i,
                  const int64_t expected_count,
                  Vector<std::byte> &scratch,
                  Vector<float3> &dst) const
  {
    dst.clear();
    if (i < 0 || i >= nodes_to_compress.size() || i >= compressed_layer_disps.size() ||
        expected_count < 0 ||
        uint64_t(expected_count) > uint64_t(std::numeric_limits<int64_t>::max()) / sizeof(float3) ||
        uint64_t(expected_count) > std::numeric_limits<size_t>::max() / sizeof(float3)) {
      return false;
    }
    if (const Node *node = raw_node(i)) {
      if (node->sculpt_layer_disps.size() != expected_count) {
        return false;
      }
      copy_raw<float3>(node->sculpt_layer_disps.as_span(), dst);
      return true;
    }
    return compression::filter_decompress_exact<float3>(
        compressed_layer_disps[i], expected_count, scratch, dst);
  }

  void replace_positions(const int i,
                         const Span<float3> positions,
                         Vector<std::byte> &filter,
                         Vector<std::byte> &scratch)
  {
    if (Node *node = raw_node(i)) {
      auto &target = node->orig_position.is_empty() ? node->position : node->orig_position;
      BLI_assert(target.size() == positions.size());
      if (!positions.is_empty()) {
        std::memcpy(target.data(), positions.data(), positions.size_in_bytes());
      }
      return;
    }
    compression::filter_compress<float3>(positions, filter, scratch);
    const size_t old_size = compressed_positions[i].as_span().size_in_bytes();
    compressed_positions[i] = scratch.as_span();
    account_recompressed_size(old_size, scratch.as_span().size_in_bytes());
  }

  size_t retained_memory_size() const
  {
    size_t bytes = persistent_memory_size;
    for (const int i : compressed_indices.index_range()) {
      if (const Node *node = raw_node(i)) {
        bytes = undo_memory_add(bytes, node_size_in_bytes(*node));
      }
      bytes = undo_memory_add(bytes, compressed_indices[i].as_span().size_in_bytes());
      bytes = undo_memory_add(bytes, compressed_positions[i].as_span().size_in_bytes());
      if (sculpt_layer_undo) {
        bytes = undo_memory_add(bytes, compressed_layer_disps[i].as_span().size_in_bytes());
      }
    }
    return bytes;
  }

  explicit PositionUndoStorage(StepData &step_data)
  {
    this->multires_undo = step_data.grids.grids_num != 0;
    if (!multires_undo) {
      this->unique_verts_nums.reinitialize(step_data.nodes.size());
      for (const int i : step_data.nodes.index_range()) {
        this->unique_verts_nums[i] = step_data.nodes[i]->unique_verts_num;
      }
    }
    else if (!step_data.nodes.is_empty()) {
      const int area = step_data.nodes[0]->sculpt_layer_grid_area;
      bool valid_layer_payload = area > 0;
      const bool packed = step_data.nodes[0]->sculpt_layer_packed;
      for (const std::unique_ptr<Node> &node : step_data.nodes) {
        int64_t stored_grids = 0;
        for (const uint8_t present : node->sculpt_layer_presence) {
          valid_layer_payload &= present <= 1;
          stored_grids += packed ? int(present != 0) : 1;
        }
        valid_layer_payload &= node->sculpt_layer_grid_area == area &&
                               node->sculpt_layer_packed == packed &&
                               node->sculpt_layer_presence.size() == node->grids.size() &&
                               node->sculpt_layer_disps.size() == stored_grids * int64_t(area);
      }
      if (valid_layer_payload) {
        this->sculpt_layer_undo = true;
        this->sculpt_layer_packed = packed;
        this->sculpt_layer_grid_area = area;
      }
    }

    /* Allocate the output directories before transferring the original nodes.
     * Workers never need to allocate a directory to represent a failed node. */
    node_extents.reinitialize(step_data.nodes.size());
    for (const int i : step_data.nodes.index_range()) {
      const Node &node = *step_data.nodes[i];
      node_extents[i] = {multires_undo ? node.grids.size() : node.vert_indices.size(),
                         node.orig_position.is_empty() ? node.position.size() :
                                                         node.orig_position.size()};
    }
    compressed_indices.reinitialize(step_data.nodes.size());
    compressed_positions.reinitialize(step_data.nodes.size());
    compressed_layer_disps.reinitialize(sculpt_layer_undo ? step_data.nodes.size() : 0);
    persistent_memory_size = sizeof(PositionUndoStorage);
    persistent_memory_size = undo_memory_add(
        persistent_memory_size, size_t(step_data.nodes.size()) * sizeof(std::unique_ptr<Node>));
    persistent_memory_size = undo_memory_add(
        persistent_memory_size, unique_verts_nums.as_span().size_in_bytes());
    persistent_memory_size = undo_memory_add(
        persistent_memory_size, node_extents.as_span().size_in_bytes());
    persistent_memory_size = undo_memory_add(
        persistent_memory_size,
        size_t(step_data.nodes.size()) * sizeof(Array<std::byte>) *
            (sculpt_layer_undo ? 3 : 2));
    if (sculpt_layer_undo) {
      layer_grid_presence.reinitialize(step_data.nodes.size());
      persistent_memory_size = undo_memory_add(
          persistent_memory_size, layer_grid_presence.as_span().size_in_bytes());
      for (const int i : step_data.nodes.index_range()) {
        layer_grid_presence[i] = step_data.nodes[i]->sculpt_layer_presence.as_span();
        persistent_memory_size = undo_memory_add(
            persistent_memory_size, layer_grid_presence[i].as_span().size_in_bytes());
      }
    }
    size_t reservation = persistent_memory_size;
    size_t largest_input = 0;
    for (const std::unique_ptr<Node> &node : step_data.nodes) {
      reservation = undo_memory_add(reservation, node_size_in_bytes(*node));
      const Span<int> indices = multires_undo ? node->grids : node->vert_indices;
      const Span<float3> positions = !node->orig_position.is_empty() ?
                                         node->orig_position : node->position;
      largest_input = std::max({largest_input, size_t(indices.size_in_bytes()),
                                size_t(positions.size_in_bytes())});
      reservation = undo_memory_add(reservation, ZSTD_compressBound(indices.size_in_bytes()));
      reservation = undo_memory_add(reservation, ZSTD_compressBound(positions.size_in_bytes()));
      if (sculpt_layer_undo) {
        largest_input = std::max(largest_input, size_t(node->sculpt_layer_disps.as_span().size_in_bytes()));
        reservation = undo_memory_add(
            reservation, ZSTD_compressBound(node->sculpt_layer_disps.as_span().size_in_bytes()));
      }
    }
    /* Bound concurrent filter/compression vectors, not the retained Undo
     * payload. A single oversized node still needs one lane. */
    const size_t scratch = undo_memory_add(largest_input, ZSTD_compressBound(largest_input));
    constexpr size_t scratch_budget = 128 * 1024 * 1024;
    const size_t budget_lanes = scratch ? std::max(size_t(1), scratch_budget / scratch) : 8;
    compression_lanes = int(std::max(size_t(1), std::min({size_t(8), budget_lanes,
                                                        size_t(step_data.nodes.size())})));
    for (int i = 0; i < compression_lanes; ++i) {
      reservation = undo_memory_add(reservation, scratch);
    }
    if (std::getenv("BLENDER_SCULPT_UNDO_COMPRESSION_PROFILE")) {
      std::printf("[UNDO_COMPRESSION_ADMISSION] lanes=%d scratch_per_lane=%zu reservation=%zu\n",
                  compression_lanes, scratch, reservation);
    }
    tracked_memory_size.store(reservation, std::memory_order_release);

    /* Do not move the original nodes until preparation is complete. */
    nodes_to_compress = std::move(step_data.nodes);
    try {
      compression_task_pool = BLI_task_pool_create_background(this, TASK_PRIORITY_LOW);
    }
    catch (const std::bad_alloc &) {
      compression_task_pool = nullptr;
    }
    if (!compression_task_pool) {
      tracked_memory_size.store(retained_memory_size(), std::memory_order_release);
      compression_ready.store(true, std::memory_order_release);
      return;
    }
    compression_started = true;
    BLI_task_pool_push(compression_task_pool, compress_fn, this, false, nullptr);
  }

  ~PositionUndoStorage()
  {
    if (compression_started.load() && compression_task_pool) {
      BLI_task_pool_work_and_wait(compression_task_pool);
      BLI_task_pool_free(compression_task_pool);
    }
  }

  void ensure_compression_complete()
  {
    if (!compression_ready.load(std::memory_order_acquire)) {
      const char *profile = std::getenv("BLENDER_SCULPT_UNDO_COMPRESSION_PROFILE");
      const bool trace = profile && profile[0] == '1' && profile[1] == '\0';
      const double started = trace ? BLI_time_now_seconds() : 0.0;
      BLI_task_pool_work_and_wait(compression_task_pool);
      if (trace) {
        std::printf("[UNDO_COMPRESSION_WAIT] elapsed=%.3fms ready=%d\n",
                    (BLI_time_now_seconds() - started) * 1000.0,
                    int(compression_ready.load(std::memory_order_acquire)));
      }
    }
  }

  static void compress_fn(TaskPool * /*pool*/, void *task_data)
  {
#ifdef DEBUG_TIME
    SCOPED_TIMER_AVERAGED(__func__);
#endif
    auto *data = static_cast<PositionUndoStorage *>(task_data);
    MutableSpan<std::unique_ptr<Node>> nodes = data->nodes_to_compress;
    const int nodes_num = nodes.size();

    auto &compressed_indices = data->compressed_indices;
    auto &compressed_data = data->compressed_positions;
    auto &compressed_layer_data = data->compressed_layer_disps;
    const char *fault = std::getenv("BLENDER_SCULPT_UNDO_FAIL_COMPRESS_NODE");
    char *end = nullptr;
    const long requested = fault ? std::strtol(fault, &end, 10) : -1;
    const long fail_node = fault && end != fault && *end == '\0' ? requested : -1;
    struct CompressLocalData {
      Vector<std::byte> filtered;
      Vector<std::byte> compressed;
    };
    try {
    threading::isolate_task([&]() {
      threading::parallel_for(IndexRange(data->compression_lanes), 1, [&](const IndexRange range) {
        for (const int lane : range) {
        CompressLocalData local_data;
        for (int i = lane; i < nodes_num; i += data->compression_lanes) {
          try {
          if (i == fail_node) { throw std::bad_alloc(); }
          const Span<int> indices = data->multires_undo ? nodes[i]->grids : nodes[i]->vert_indices;
          const Span<float3> positions = !nodes[i]->orig_position.is_empty() ?
                                             nodes[i]->orig_position :
                                             nodes[i]->position;
          compression::filter_compress(indices, local_data.filtered, local_data.compressed);
          compressed_indices[i] = local_data.compressed.as_span();
          compression::filter_compress(positions, local_data.filtered, local_data.compressed);
          compressed_data[i] = local_data.compressed.as_span();
          if (data->sculpt_layer_undo) {
            const auto payload = nodes[i]->sculpt_layer_disps.as_span();
            if (payload.is_empty()) {
              /* Explicit empty frame, without calling the transpose filter. */
              compression::store_raw_undo<float3>(payload, local_data.compressed);
            }
            else {
              compression::filter_compress<float3>(payload, local_data.filtered, local_data.compressed);
            }
            compressed_layer_data[i] = local_data.compressed.as_span();
          }
          /* Only release a complete node after every payload has an owner. */
          nodes[i].reset();
          }
          catch (const std::bad_alloc &) {
            compressed_indices[i] = Array<std::byte>();
            compressed_data[i] = Array<std::byte>();
            if (data->sculpt_layer_undo) { compressed_layer_data[i] = Array<std::byte>(); }
          }
          catch (const std::length_error &) {
            compressed_indices[i] = Array<std::byte>();
            compressed_data[i] = Array<std::byte>();
            if (data->sculpt_layer_undo) { compressed_layer_data[i] = Array<std::byte>(); }
          }
        }
        }
      });
    });
    }
    catch (const std::bad_alloc &) {
      /* Scheduler/scratch setup failure: unvisited nodes still own originals. */
    }
    catch (const std::length_error &) {
    }
    int raw_count = 0;
    for (const int i : IndexRange(nodes_num)) {
      if (nodes[i]) {
        ++raw_count;
        /* Never keep partially encoded duplicates of a native fallback. */
        compressed_indices[i] = Array<std::byte>();
        compressed_data[i] = Array<std::byte>();
        if (data->sculpt_layer_undo) { compressed_layer_data[i] = Array<std::byte>(); }
      }
    }
    if (raw_count) {
      std::fprintf(stderr, "[UNDO_COMPRESSION_RECOVERY] native_nodes=%d total=%d\n", raw_count, nodes_num);
    }
    data->tracked_memory_size.store(data->retained_memory_size(), std::memory_order_release);
    data->compression_ready.store(true, std::memory_order_release);
  }
};

struct SculptUndoStep {
  UndoStep step;
  /* NOTE: will split out into list for multi-object-sculpt-mode. */
  StepData data;

  /* Active color attribute at the start of this undo step. */
  SculptAttrRef active_color_start;

  /* Active color attribute at the end of this undo step. */
  SculptAttrRef active_color_end;
};

/* Count owned allocations, including sparse directory and correction lanes. */
static size_t detached_layer_memory_size(const MultiresSculptLayer &layer)
{
  size_t size = MEM_allocN_len(&layer);
  const auto add = [&](const void *ptr) {
    if (ptr) {
      size = undo_memory_add(size, MEM_allocN_len(ptr));
    }
  };
  add(layer.base_deltas);
  add(layer.axis_stage);
  add(layer.residual_stage);
  add(layer.disps);
  if (layer.disps && layer.grids_num > 0 &&
      size_t(layer.grids_num) <= MEM_allocN_len(layer.disps) / sizeof(MDisps)) {
    for (int i = 0; i < layer.grids_num; i++) {
      add(layer.disps[i].disps);
      add(layer.disps[i].hidden);
    }
  }
  return size;
}

static size_t sculpt_metadata_memory_size(const StepData &data)
{
  size_t size = data.base_layer_deltas.size() * sizeof(float3);
  size = undo_memory_add(size, data.mask_master_claimed_grids.size_in_bytes());
  size = undo_memory_add(size, data.layer_frame.size() * sizeof(SculptLayerUndoFrameItem));
  size = undo_memory_add(size, data.layer_frame_modifier.size());
  for (const SculptLayerUndoFrameItem &item : data.layer_frame) {
    size = undo_memory_add(size, item.name.size());
  }
  size = undo_memory_add(size, data.layer_metadata.size() * sizeof(SculptLayerUndoMetadata));
  size = undo_memory_add(size, data.layer_metadata_modifier.size());
  size = undo_memory_add(size, data.layer_metadata_active_name.size());
  for (const SculptLayerUndoMetadata &saved : data.layer_metadata) {
    size = undo_memory_add(size, saved.name.size());
    size = undo_memory_add(size, saved.group_name.size());
  }
  size = undo_memory_add(size,
                         data.layer_deleted_group.size() * sizeof(SculptLayerUndoDeletedItem));
  for (const SculptLayerUndoDeletedItem &item : data.layer_deleted_group) {
    size = undo_memory_add(size, item.name.size());
    if (!item.layer) {
      continue;
    }
    size = undo_memory_add(size, detached_layer_memory_size(*item.layer));
  }
  if (data.color_master_v04) { size=undo_memory_add(size,data.color_master_v04->memory_bytes()); }
  if (data.facesets_l0_master) { size=undo_memory_add(size,data.facesets_l0_master->memory_bytes()); }
  if (data.facesets_visibility) { size=undo_memory_add(size,data.facesets_visibility->memory_bytes()); }
  return size;
}

size_t step_memory_size_get(UndoStep *step)
{
  if (step->type != BKE_UNDOSYS_TYPE_SCULPT) {
    return 0;
  }
  const SculptUndoStep *sculpt_step = reinterpret_cast<const SculptUndoStep *>(step);
  const StepData &data = sculpt_step->data;
  size_t size = undo_memory_add(data.undo_size, sculpt_metadata_memory_size(data));
  /* Pointer exchange changes snapshot density. Count current retained bytes,
   * not the stale capture-time payload in data.undo_size. */
  for (const auto &node : data.nodes) {
    if (node->grid_face_sets_v17) {
      size = undo_memory_add(size, node->grid_face_sets_v17->memory_bytes());
    }
  }
  if (data.position_step_storage) {
    size = undo_memory_add(size, data.position_step_storage->memory_size_get());
  }
  size = undo_memory_add(size,
                         data.layer_merged_group.size() * sizeof(SculptLayerUndoDeletedItem));
  for (const SculptLayerUndoDeletedItem &item : data.layer_merged_group) {
    size = undo_memory_add(size, item.name.size());
    if (item.layer) {
      size = undo_memory_add(size, detached_layer_memory_size(*item.layer));
    }
  }
  size = undo_memory_add(size, data.layer_merge_live_uids.size() * sizeof(int));
  for (const std::string &name : data.layer_merge_live_names) {
    size = undo_memory_add(size, name.size());
  }
  size = undo_memory_add(size, data.layer_merge_active_name.size());
  return size;
}

static SculptUndoStep *get_active_step()
{
  UndoStack *ustack = ED_undo_stack_get();
  if (!ustack) return nullptr;
  UndoStep *us = BKE_undosys_stack_init_or_active_with_type(ustack, BKE_UNDOSYS_TYPE_SCULPT);
  return reinterpret_cast<SculptUndoStep *>(us);
}

/* Capture/finalize must never fall back to a published history step. */
static StepData *get_pending_step_data()
{
  UndoStack *ustack = ED_undo_stack_get();
  if (!ustack || !ustack->step_init ||
      ustack->step_init->type != BKE_UNDOSYS_TYPE_SCULPT)
  {
    return nullptr;
  }
  return &reinterpret_cast<SculptUndoStep *>(ustack->step_init)->data;
}

static StepData *get_step_data()
{
  if (SculptUndoStep *us = get_active_step()) {
    return &us->data;
  }
  return nullptr;
}

static bool use_multires_undo(const StepData &step_data, const SculptSession &ss)
{
  return step_data.grids.grids_num != 0 && ss.subdiv_ccg != nullptr;
}

static bool topology_matches(const StepData &step_data, const Object &object)
{
  const SculptSession &ss = *object.runtime->sculpt_session;
  if (use_multires_undo(step_data, ss)) {
    const SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;
    return subdiv_ccg.grids_num == step_data.grids.grids_num &&
           subdiv_ccg.grid_size == step_data.grids.grid_size;
  }
  const Mesh &mesh = *id_cast<Mesh *>(object.data);
  return mesh.verts_num == step_data.mesh.verts_num;
}

static bool indices_contain_true(const Span<bool> data, const Span<int> indices)
{
  return std::any_of(indices.begin(), indices.end(), [&](const int i) { return data[i]; });
}

static bool restore_active_shape_key(bContext &C,
                                     Depsgraph &depsgraph,
                                     const StepData &step_data,
                                     Object &object)
{
  const SculptSession &ss = *object.runtime->sculpt_session;
  if (ss.shapekey_active && ss.shapekey_active->name != step_data.active_shape_key_name) {
    /* Shape key has been changed before calling undo operator. */

    Key *key = BKE_key_from_object(&object);
    const KeyBlock *kb = key ?
                             BKE_keyblock_find_name(key, step_data.active_shape_key_name.c_str()) :
                             nullptr;

    if (kb) {
      object.shapenr = BLI_findindex(&key->block, kb) + 1;

      BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);
      WM_event_add_notifier(&C, NC_OBJECT | ND_DATA, &object);
    }
    else {
      /* Key has been removed -- skip this undo node. */
      return false;
    }
  }
  return true;
}

template<typename T>
static void swap_indexed_data(MutableSpan<T> full, const Span<int> indices, MutableSpan<T> indexed)
{
  PRF_scope(ProfileCategory::Editor);
  BLI_assert(full.size() == indices.size());
  for (const int i : indices.index_range()) {
    std::swap(full[i], indexed[indices[i]]);
  }
}

/* All tasks own a distinct output slot; caller validates global index
 * ownership first and joins all work before touching live payloads. */
template<typename PrepareNode>
static bool prepare_undo_nodes_bounded(const int64_t count,
                                       const size_t largest_bytes,
                                       const size_t touched_bytes,
                                       const char *route,
                                       const PrepareNode &prepare_node)
{
  const size_t scratch_per_lane = undo_memory_add(
      undo_memory_add(largest_bytes, largest_bytes),
      undo_memory_add(largest_bytes, ZSTD_compressBound(largest_bytes)));
  constexpr size_t budget = 128 * 1024 * 1024;
  const size_t budget_lanes = scratch_per_lane ? std::max(size_t(1), budget / scratch_per_lane) : 1;
  const char *serial = std::getenv("BLENDER_SCULPT_UNDO_STAGE_SERIAL");
  const int lanes = ((serial && serial[0] == '1' && serial[1] == '\0') ||
                     touched_bytes < 512 * 1024) ? 1 :
      int(std::max(size_t(1), std::min({size_t(8), budget_lanes, size_t(count)})));
  std::atomic<bool> valid{true};
  const char *alloc_trace = std::getenv("BLENDER_MULTIRES_UNDO_ALLOC_TRACE");
  const bool trace_capacity = alloc_trace && std::strcmp(alloc_trace, "1") == 0;
  size_t lane_peak[8] = {};

  const auto work = [&](const IndexRange range) {
    for (const int lane : range) {
      Vector<std::byte> scratch, filter;
      Vector<float3> incoming, outgoing;
      try {
        for (int64_t i = lane; i < count; i += lanes) {
          if (!valid.load(std::memory_order_relaxed)) { break; }
          const bool prepared = prepare_node(int(i), scratch, filter, incoming, outgoing);
          if (trace_capacity) {
            const size_t bytes = undo_memory_add(
                undo_memory_add(size_t(scratch.capacity()), size_t(filter.capacity())),
                undo_memory_add(size_t(incoming.capacity()) * sizeof(float3),
                                size_t(outgoing.capacity()) * sizeof(float3)));
            lane_peak[lane] = std::max(lane_peak[lane], bytes);
          }
          if (!prepared) {
            valid.store(false, std::memory_order_relaxed);
            break;
          }
        }
      }
      catch (const std::bad_alloc &) { valid.store(false, std::memory_order_relaxed); }
      catch (const std::length_error &) { valid.store(false, std::memory_order_relaxed); }
    }
  };
  if (lanes == 1) { work(IndexRange(1)); }
  else { threading::parallel_for(IndexRange(lanes), 1, work); }
  if (std::getenv("BLENDER_SCULPT_UNDO_COMPRESSION_PROFILE")) {
    std::printf("[UNDO_STAGE] route=%s lanes=%d touched_bytes=%zu scratch_per_lane=%zu\n",
                route, lanes, touched_bytes, scratch_per_lane);
  }
  if (trace_capacity) {
    size_t sum = 0, maximum = 0;
    for (int lane = 0; lane < lanes; ++lane) {
      sum = undo_memory_add(sum, lane_peak[lane]);
      maximum = std::max(maximum, lane_peak[lane]);
    }
    std::printf("[M05_WORKER_CAPACITY] route=%s lanes=%d sum_lane_max=%zu max_lane=%zu\n",
                route, lanes, sum, maximum);
  }
  return valid.load(std::memory_order_relaxed);
}

static bool restore_position_mesh(Object &object,
                                  PositionUndoStorage &undo_data,
                                  const MutableSpan<bool> modified_verts)
try
{
  PRF_scope(ProfileCategory::Editor);
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  MutableSpan<float3> positions = mesh.vert_positions_for_write();
  std::optional<ShapeKeyData> shape_key_data = ShapeKeyData::from_object(object);
  MutableSpan<float3> active = shape_key_data ? shape_key_data->active_key_data : positions;
  if (active.size() != positions.size() || modified_verts.size() != positions.size()) {
    return false;
  }
  if (shape_key_data) {
    for (MutableSpan<float3> data : shape_key_data->dependent_keys) {
      if (data.size() != active.size()) { return false; }
    }
  }
  undo_data.ensure_compression_complete();
  const int nodes_num = undo_data.unique_verts_nums.size();
  if (undo_data.compressed_indices.size() != nodes_num ||
      undo_data.compressed_positions.size() != nodes_num ||
      undo_data.nodes_to_compress.size() != nodes_num) { return false; }

  struct StagedNode {
    Array<int> verts;
    int64_t captured_count = 0;
    Array<float3> incoming;
    Array<float3> translations;
    Array<float3> raw_redo;
    Array<std::byte> compressed_redo;
  };
  Array<StagedNode> staged(nodes_num);
  size_t largest_bytes = 0, touched_bytes = 0;
  {
    BitVector<> seen(positions.size(), false);
    Vector<std::byte> scratch;
    Vector<int> indices;
    for (const int i : staged.index_range()) {
      if (!undo_data.read_indices(i, active.size(), scratch, indices)) { return false; }
      const int count = undo_data.unique_verts_nums[i];
      if (count < 0 || count > indices.size()) { return false; }
      staged[i].captured_count = indices.size();
      staged[i].verts = indices.as_span().take_front(count);
      for (const int v : staged[i].verts) {
        if (v < 0 || v >= active.size() || seen[v].test()) { return false; }
        seen[v].set(true);
      }
      const size_t bytes = size_t(indices.size()) * sizeof(float3);
      largest_bytes = std::max(largest_bytes, bytes);
      touched_bytes = undo_memory_add(touched_bytes, bytes);
    }
  }
  const auto prepare_node = [&](const int i,
                                Vector<std::byte> &scratch,
                                Vector<std::byte> &filter,
                                Vector<float3> &incoming,
                                Vector<float3> &outgoing) -> bool {
    StagedNode &stage = staged[i];
    const int count = stage.verts.size();
    const Node *raw = undo_data.raw_node(i);
    Span<float3> values;
    if (raw) {
      values = raw->orig_position.is_empty() ? raw->position.as_span() :
                                               raw->orig_position.as_span();
    }
    else {
      if (!undo_data.read_positions(i, stage.captured_count, scratch, incoming)) {
        return false;
      }
      values = incoming.as_span();
    }
    /* Mesh capture stores one position for every index, including shared
     * boundary vertices. Only the unique prefix participates in exchange. */
    if (values.size() != stage.captured_count || values.size() < count) {
      return false;
    }
    stage.incoming = values.take_front(count);
    if (raw) {
      stage.raw_redo.reinitialize(count);
    }
    else {
      outgoing.resize(values.size());
      const Span<float3> tail = values.drop_front(count);
      if (!tail.is_empty()) {
        std::memcpy(outgoing.data() + count, tail.data(), tail.size_in_bytes());
      }
    }
    for (const int j : stage.verts.index_range()) {
      const int v = stage.verts[j];
      const float3 p = stage.incoming[j];
      if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) { return false; }
      if (raw) {
        stage.raw_redo[j] = active[v];
      }
      else {
        outgoing[j] = active[v];
      }
    }
    if (shape_key_data && !shape_key_data->dependent_keys.is_empty()) {
      stage.translations.reinitialize(count);
      translations_from_new_positions(stage.incoming.as_span(), stage.verts.as_span(),
                                      active, stage.translations);
      for (const float3 delta : stage.translations) {
        if (!std::isfinite(delta.x) || !std::isfinite(delta.y) || !std::isfinite(delta.z)) {
          return false;
        }
      }
      for (MutableSpan<float3> dependent : shape_key_data->dependent_keys) {
        for (const int j : stage.verts.index_range()) {
          const float3 p = dependent[stage.verts[j]] + stage.translations[j];
          if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) { return false; }
        }
      }
    }
    if (!raw) {
      compression::filter_compress<float3>(outgoing.as_span(), filter, scratch);
      if (scratch.is_empty()) { return false; }
      stage.compressed_redo = scratch.as_span();
    }
    return true;
  };
  if (!prepare_undo_nodes_bounded(staged.size(), largest_bytes, touched_bytes, "MESH", prepare_node)) {
    return false;
  }
  const char *reject = std::getenv("BLENDER_SCULPT_UNDO_REJECT_POSITION_STAGE");
  if (reject && reject[0] == '1' && reject[1] == '\0') { return false; }

  for (const int i : staged.index_range()) {
    StagedNode &stage = staged[i];
    if (shape_key_data && !shape_key_data->dependent_keys.is_empty()) {
      for (MutableSpan<float3> data : shape_key_data->dependent_keys) {
        apply_translations(stage.translations.as_span(), stage.verts.as_span(), data);
      }
    }
    if (shape_key_data && shape_key_data->basis_key_active) {
      scatter_data_mesh(stage.incoming.as_span(), stage.verts.as_span(), positions);
    }
    scatter_data_mesh(stage.incoming.as_span(), stage.verts.as_span(), active);
    modified_verts.fill_indices(stage.verts.as_span(), true);
    if (Node *raw = undo_data.raw_node(i)) {
      auto &target = raw->orig_position.is_empty() ? raw->position : raw->orig_position;
      BLI_assert(target.size() == stage.captured_count);
      BLI_assert(stage.raw_redo.size() == stage.verts.size());
      if (!stage.raw_redo.is_empty()) {
        std::memcpy(target.data(), stage.raw_redo.data(), stage.raw_redo.as_span().size_in_bytes());
      }
    }
    else {
      const size_t old_size = undo_data.compressed_positions[i].as_span().size_in_bytes();
      const size_t new_size = stage.compressed_redo.as_span().size_in_bytes();
      undo_data.compressed_positions[i] = std::move(stage.compressed_redo);
      undo_data.account_recompressed_size(old_size, new_size);
    }
  }
  return true;
}
catch (const std::bad_alloc &)
{
  return false;
}
catch (const std::length_error &)
{
  return false;
}

/* Prepare a complete coordinate exchange before any CCG write. The
 * incoming array and alternate compressed representation remain owned by
 * the transaction until its caller decides whether Commit succeeded. */
struct GridPositionExchange {
  struct StagedNode {
    Array<int> grids;
    Array<float3> incoming;
    Array<std::byte> alternate;
  };
  Array<StagedNode> staged;
  float3 *bound_positions = nullptr;
  int64_t bound_count = 0;
  int area = 0;
  int grids_num = 0;

  bool prepare(const Span<float3> positions,
               const CCGKey &key,
               PositionUndoStorage &undo_data,
               const int grid_count)
  try
  {
    undo_data.ensure_compression_complete();
    if (key.grid_area <= 0 || grid_count <= 0 ||
        positions.size() != int64_t(grid_count) * key.grid_area ||
        undo_data.compressed_positions.size() != undo_data.compressed_indices.size() ||
        undo_data.nodes_to_compress.size() != undo_data.compressed_indices.size()) {
      return false;
    }
    area = key.grid_area;
    grids_num = grid_count;
    bound_count = positions.size();
    staged.reinitialize(undo_data.compressed_indices.size());
    /* First prove global ownership of the touched grids. The subsequent
     * per-node preparation reads only the live coordinates and owns its
     * output stage, so workers cannot race on publication or the bitset. */
    size_t largest_bytes = 0, touched_bytes = 0;
    {
      BitVector<> seen(grid_count, false);
      Vector<std::byte> scratch;
      Vector<int> grids;
      for (const int i : staged.index_range()) {
        if (!undo_data.read_indices(i, grid_count, scratch, grids)) { return false; }
        if (grids.is_empty()) { return false; }
        for (const int g : grids) {
          if (g < 0 || g >= grid_count || seen[g].test()) { return false; }
          seen[g].set(true);
        }
        staged[i].grids = grids.as_span();
        const size_t bytes = size_t(grids.size()) * size_t(area) * sizeof(float3);
        largest_bytes = std::max(largest_bytes, bytes);
        touched_bytes = undo_memory_add(touched_bytes, bytes);
      }
    }
    /* Approximate scratch budget, excluding retained transaction payloads,
     * allocator capacity and ZSTD's internal workspace. Never set zero lanes. */
    const size_t scratch_per_lane = undo_memory_add(
        undo_memory_add(largest_bytes, largest_bytes),
        undo_memory_add(largest_bytes, ZSTD_compressBound(largest_bytes)));
    constexpr size_t scratch_budget = 128 * 1024 * 1024;
    const size_t budget_lanes = scratch_per_lane ?
                                   std::max(size_t(1), scratch_budget / scratch_per_lane) : 1;
    const char *serial = std::getenv("BLENDER_SCULPT_UNDO_STAGE_SERIAL");
    const int lanes = ((serial && serial[0] == '1' && serial[1] == '\0') ||
                       touched_bytes < 512 * 1024) ? 1 :
        int(std::max(size_t(1), std::min({size_t(8), budget_lanes, size_t(staged.size())})));
    const auto prepare_node = [&](const int i,
                                  Vector<std::byte> &scratch,
                                  Vector<std::byte> &filter,
                                  Vector<float3> &incoming,
                                  Vector<float3> &outgoing) -> bool {
      StagedNode &stage = staged[i];
      const Span<int> grids = stage.grids;
      const Node *raw = undo_data.raw_node(i);
      Span<float3> values;
      if (raw) {
        /* Native fallback already owns its incoming samples. Do not copy
         * them into the transaction merely to exchange the same bytes. */
        values = raw->orig_position.is_empty() ? raw->position.as_span() :
                                                raw->orig_position.as_span();
      }
      else {
        if (!undo_data.read_positions(i, int64_t(grids.size()) * area, scratch, incoming)) {
          return false;
        }
        values = incoming.as_span();
      }
      if (values.size() != int64_t(grids.size()) * area) { return false; }
      if (!raw) {
        stage.incoming = values;
        outgoing.resize(values.size());
      }
      for (const int j : grids.index_range()) {
        const int64_t offset = int64_t(j) * area;
        const Span<float3> live = positions.slice(int64_t(grids[j]) * area, area);
        for (const int k : live.index_range()) {
          const float3 value = values[offset + k];
          if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) {
            return false;
          }
        }
        if (!raw) {
          std::memcpy(outgoing.data() + offset, live.data(), live.size_in_bytes());
        }
      }
      if (!raw) {
        compression::filter_compress<float3>(outgoing.as_span(), filter, scratch);
        if (scratch.is_empty()) { return false; }
        stage.alternate = scratch.as_span();
      }
      return true;
    };
    std::atomic<bool> valid{true};
    const char *capacity_env = std::getenv("BLENDER_MULTIRES_UNDO_ALLOC_TRACE");
    const bool trace_capacity = capacity_env && std::strcmp(capacity_env, "1") == 0;
    size_t lane_peak[8] = {};
    const auto prepare_lanes = [&](const IndexRange range) {
      for (const int lane : range) {
        Vector<std::byte> scratch, filter;
        Vector<float3> incoming, outgoing;
        try {
          for (int64_t i = lane; i < staged.size(); i += lanes) {
            if (!valid.load(std::memory_order_relaxed)) { break; }
            const bool prepared = prepare_node(int(i), scratch, filter, incoming, outgoing);
            if (trace_capacity) {
              const size_t bytes = undo_memory_add(
                  undo_memory_add(size_t(scratch.capacity()), size_t(filter.capacity())),
                  undo_memory_add(size_t(incoming.capacity()) * sizeof(float3),
                                  size_t(outgoing.capacity()) * sizeof(float3)));
              lane_peak[lane] = std::max(lane_peak[lane], bytes);
            }
            if (!prepared) {
              valid.store(false, std::memory_order_relaxed);
              break;
            }
          }
        }
        catch (const std::bad_alloc &) { valid.store(false, std::memory_order_relaxed); }
        catch (const std::length_error &) { valid.store(false, std::memory_order_relaxed); }
      }
    };
    if (lanes == 1) { prepare_lanes(IndexRange(1)); }
    else { threading::parallel_for(IndexRange(lanes), 1, prepare_lanes); }
    if (trace_capacity) {
      size_t sum = 0, maximum = 0;
      for (int lane = 0; lane < lanes; ++lane) {
        sum = undo_memory_add(sum, lane_peak[lane]);
        maximum = std::max(maximum, lane_peak[lane]);
      }
      std::printf("[M05_WORKER_CAPACITY] route=CCG lanes=%d sum_lane_max=%zu max_lane=%zu\n",
                  lanes, sum, maximum);
    }
    if (!valid.load(std::memory_order_relaxed)) { return false; }
    if (std::getenv("BLENDER_SCULPT_UNDO_COMPRESSION_PROFILE")) {
      std::printf("[UNDO_POSITION_STAGE] lanes=%d touched_bytes=%zu scratch_per_lane=%zu\n",
                  lanes, touched_bytes, scratch_per_lane);
    }
    const char *alloc_trace = std::getenv("BLENDER_MULTIRES_UNDO_ALLOC_TRACE");
    if (alloc_trace && std::strcmp(alloc_trace, "1") == 0) {
      size_t incoming = 0, alternate = 0, borrowed = 0, indices = 0;
      for (const int i : staged.index_range()) {
        const StagedNode &stage = staged[i];
        incoming = undo_memory_add(incoming, stage.incoming.as_span().size_in_bytes());
        alternate = undo_memory_add(alternate, stage.alternate.as_span().size_in_bytes());
        indices = undo_memory_add(indices, stage.grids.as_span().size_in_bytes());
        if (const Node *raw = undo_data.raw_node(i)) {
          const Span<float3> values = raw->orig_position.is_empty() ?
                                          raw->position.as_span() : raw->orig_position.as_span();
          borrowed = undo_memory_add(borrowed, values.size_in_bytes());
        }
      }
      std::printf("[M05_POSITION_ALLOC] phase=prepared incoming=%zu alternate=%zu "
                  "borrowed=%zu indices=%zu touched=%zu lanes=%d scratch_estimate_per_lane=%zu\n",
                  incoming, alternate, borrowed, indices, touched_bytes, lanes, scratch_per_lane);
      std::fflush(stdout);
    }
    const char *reject = std::getenv("BLENDER_SCULPT_UNDO_REJECT_POSITION_STAGE");
    if (reject && reject[0] == '1' && reject[1] == '\0') { return false; }
    bound_positions = const_cast<float3 *>(positions.data());
    return true;
  }
  catch (const std::bad_alloc &)
  {
    return false;
  }
  catch (const std::length_error &)
  {
    return false;
  }

  /* Same operation in either direction. No decoding, recompression or
   * allocation is needed to roll back a completed coordinate swap. */
  bool exchange(const MutableSpan<float3> positions,
                PositionUndoStorage &undo_data,
                const MutableSpan<bool> modified_grids,
                const bool keep_reverse = true)
  {
    if (!bound_positions || positions.data() != bound_positions ||
        positions.size() != bound_count || modified_grids.size() != grids_num) {
      return false;
    }
    for (const int i : staged.index_range()) {
      StagedNode &stage = staged[i];
      Node *raw = undo_data.raw_node(i);
      MutableSpan<float3> saved_positions = stage.incoming.as_mutable_span();
      if (raw) {
        auto &target = raw->orig_position.is_empty() ? raw->position : raw->orig_position;
        saved_positions = target.as_mutable_span();
      }
      for (const int j : stage.grids.index_range()) {
        const int g = stage.grids[j];
        MutableSpan<float3> live = positions.slice(int64_t(g) * area, area);
        MutableSpan<float3> saved = saved_positions.slice(int64_t(j) * area, area);
        if (raw || keep_reverse) {
          for (const int k : live.index_range()) {
            std::swap(live[k], saved[k]);
          }
        }
        else {
          /* The normal successful Undo/Redo needs only the already encoded
           * redo data, not another dense copy of the outgoing coordinates. */
          std::memcpy(live.data(), saved.data(), live.size_in_bytes());
        }
        modified_grids[g] = true;
      }
      if (!raw) {
        const size_t old_size = undo_data.compressed_positions[i].as_span().size_in_bytes();
        const size_t new_size = stage.alternate.as_span().size_in_bytes();
        std::swap(undo_data.compressed_positions[i], stage.alternate);
        undo_data.account_recompressed_size(old_size, new_size);
      }
    }
    return true;
  }
};

static bool restore_position_grids(const MutableSpan<float3> positions,
                                   const CCGKey &key,
                                   PositionUndoStorage &undo_data,
                                   const MutableSpan<bool> modified_grids)
{
  PRF_scope(ProfileCategory::Editor);
  GridPositionExchange transaction;
  return transaction.prepare(positions, key, undo_data, modified_grids.size()) &&
         transaction.exchange(positions, undo_data, modified_grids, false);
}

static void restore_vert_visibility_mesh(Object &object,
                                         Node &unode,
                                         const MutableSpan<bool> modified_verts)
{
  PRF_scope(ProfileCategory::Editor);
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  bke::MutableAttributeAccessor attributes = mesh.attributes_for_write();
  bke::SpanAttributeWriter<bool> hide_vert = attributes.lookup_or_add_for_write_span<bool>(
      ".hide_vert", bke::AttrDomain::Point);
  for (const int i : unode.vert_indices.index_range().take_front(unode.unique_verts_num)) {
    const int vert = unode.vert_indices[i];
    if (unode.vert_hidden[i].test() != hide_vert.span[vert]) {
      unode.vert_hidden[i].set(!unode.vert_hidden[i].test());
      hide_vert.span[vert] = !hide_vert.span[vert];
      modified_verts[vert] = true;
    }
  }
  hide_vert.finish();
}

static void restore_vert_visibility_grids(SubdivCCG &subdiv_ccg,
                                          Node &unode,
                                          const MutableSpan<bool> modified_grids)
{
  PRF_scope(ProfileCategory::Editor);
  if (unode.grid_hidden.is_empty()) {
    BKE_subdiv_ccg_grid_hidden_free(subdiv_ccg);
    return;
  }

  BitGroupVector<> &grid_hidden = BKE_subdiv_ccg_grid_hidden_ensure(subdiv_ccg);
  const Span<int> grids = unode.grids;
  for (const int i : grids.index_range()) {
    /* Swap the two bit spans. */
    MutableBoundedBitSpan a = unode.grid_hidden[i];
    MutableBoundedBitSpan b = grid_hidden[grids[i]];
    for (const int j : a.index_range()) {
      const bool value_a = a[j];
      const bool value_b = b[j];
      a[j].set(value_b);
      b[j].set(value_a);
    }
  }

  modified_grids.fill_indices(grids, true);
}

static void restore_hidden_face(Object &object,
                                Node &unode,
                                const MutableSpan<bool> modified_faces)
{
  PRF_scope(ProfileCategory::Editor);
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  bke::MutableAttributeAccessor attributes = mesh.attributes_for_write();
  bke::SpanAttributeWriter hide_poly = attributes.lookup_or_add_for_write_span<bool>(
      ".hide_poly", bke::AttrDomain::Face);

  const Span<int> face_indices = unode.face_indices;

  for (const int i : face_indices.index_range()) {
    const int face = face_indices[i];
    if (unode.face_hidden[i].test() != hide_poly.span[face]) {
      unode.face_hidden[i].set(!unode.face_hidden[i].test());
      hide_poly.span[face] = !hide_poly.span[face];
      modified_faces[face] = true;
    }
  }
  hide_poly.finish();
}

static void restore_color(Object &object,
                          StepData &step_data,
                          const MutableSpan<bool> modified_verts)
{
  PRF_scope(ProfileCategory::Editor);
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  bke::GSpanAttributeWriter color_attribute = color::active_color_attribute_for_write(mesh);

  for (std::unique_ptr<Node> &unode : step_data.nodes) {
    if (color_attribute.domain == bke::AttrDomain::Point && !unode->col.is_empty()) {
      color::swap_gathered_colors(
          unode->vert_indices.as_span().take_front(unode->unique_verts_num),
          color_attribute.span,
          unode->col);
    }
    else if (color_attribute.domain == bke::AttrDomain::Corner && !unode->loop_col.is_empty()) {
      color::swap_gathered_colors(unode->corner_indices, color_attribute.span, unode->loop_col);
    }

    modified_verts.fill_indices(unode->vert_indices.as_span(), true);
  }

  color_attribute.finish();
}

static void restore_color_grids(Object &object, StepData &step_data)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  MultiresModifierData *mmd = ss.multires_modifier;
  SubdivCCG *ccg = ss.subdiv_ccg;
  /* V04 records only the changed master pixels. Exchange that snapshot before
   * the caller invalidates the affected draw nodes. */
  if (step_data.color_master_v04) {
    if (mmd) {
      step_data.color_master_v04->exchange(*mmd);
    }
    return;
  }
  /* POLYPAINT_REDO_MASTER_V1: memfile Undo can remove the entire sparse
   * master table. Redo still owns the captured colors in its Sculpt nodes.
   * Recreate the table at the captured master level, never the Sculpt level. */
  if (!mmd || !ccg) {
    return;
  }
  /* Validate every legacy snapshot before switching or exchanging any master. */
  int snapshot_side = 0;
  for (const std::unique_ptr<Node> &unode : step_data.nodes) {
    const int side = unode->grid_color_side;
    if (side < 2 || side > 4097 || ((side - 1) & (side - 2)) ||
        (snapshot_side && snapshot_side != side) ||
        unode->grid_color_present.size() != unode->grids.size() ||
        unode->col.size() != int64_t(unode->grids.size()) * side * side) {
      return;
    }
    snapshot_side = side;
    for (const int grid : unode->grids) {
      if (grid < 0 || grid >= ccg->grids_num) {
        return;
      }
    }
  }
  const Mesh &mesh = *id_cast<Mesh *>(object.data);
  mesh.runtime->multires_master_writes.before_color_write();
  if (mmd->sculpt_color_attribute[0] && mesh.active_color_attribute &&
      !STREQ(mmd->sculpt_color_attribute, mesh.active_color_attribute) &&
      !bke::multires_layers::polypaint_attribute_activate(*mmd, mesh.active_color_attribute)) {
    return;
  }
  if (mmd->sculpt_color_grids &&
      (mmd->sculpt_color_level < 1 || mmd->sculpt_color_level > 13 ||
       (snapshot_side && snapshot_side != bke::subdiv::grid_size_from_level(mmd->sculpt_color_level)))) {
    return;
  }
  if (!mmd->sculpt_color_grids) {
    int saved_level = 0;
    bool has_saved_colors = false;
    for (const std::unique_ptr<Node> &unode : step_data.nodes) {
      int level = 0;
      for (int candidate = 1; candidate <= 13; candidate++) {
        if (bke::subdiv::grid_size_from_level(candidate) == unode->grid_color_side) {
          level = candidate;
          break;
        }
      }
      if (level == 0 || (saved_level != 0 && saved_level != level) ||
          unode->grid_color_present.size() != unode->grids.size() ||
          unode->col.size() != unode->grids.size() *
                                   unode->grid_color_side * unode->grid_color_side)
      {
        return;
      }
      saved_level = level;
      for (const int i : unode->grids.index_range()) {
        if (unode->grids[i] < 0 || unode->grids[i] >= ccg->grids_num) {
          return;
        }
        has_saved_colors |= bool(unode->grid_color_present[i]);
      }
    }
    /* Nothing to restore: preserve implicit base-attribute colors. */
    if (!has_saved_colors) {
      return;
    }
    if (!bke::multires_layers::polypaint_ensure(*mmd, saved_level, ccg->grids_num)) {
      return;
    }
    const char *trace = std::getenv("BLENDER_LAYER_RESP_TRACE");
    if (trace && trace[0] && trace[0] != '0') {
      std::printf("[POLYPAINT_UNDO] event=MASTER_RECREATE level=%d grids=%d\n",
                  saved_level, ccg->grids_num);
      std::fflush(stdout);
    }
  }
  if (!mmd->sculpt_color_grids || mmd->sculpt_color_level < 1 ||
      mmd->sculpt_color_level > 13 ||
      mmd->sculpt_color_grids_num != ccg->grids_num)
  {
    return;
  }
  for (std::unique_ptr<Node> &unode : step_data.nodes) {
    const int side = unode->grid_color_side;
    if (side < 2 || side != bke::subdiv::grid_size_from_level(mmd->sculpt_color_level) ||
        unode->grid_color_present.size() != unode->grids.size())
    {
      continue;
    }
    const int area = side * side;
    if (unode->col.size() != unode->grids.size() * area) {
      continue;
    }
    for (const int i : unode->grids.index_range()) {
      const int grid_index = unode->grids[i];
      float4 *stored = unode->col.data() + i * area;
      const float (*current)[4] = bke::multires_layers::polypaint_grid(*mmd, grid_index);
      const bool had_color = unode->grid_color_present[i];
      const bool has_color = current != nullptr;
      if (had_color && has_color) {
        float (*writable)[4] = bke::multires_layers::polypaint_grid_ensure_master(*mmd,
                                                                                   grid_index);
        if (!writable) {
          continue;
        }
        for (int p = 0; p < area; p++) {
          for (int c = 0; c < 4; c++) {
            std::swap(writable[p][c], stored[p][c]);
          }
        }
      }
      else if (!had_color && has_color) {
        for (int p = 0; p < area; p++) {
          stored[p] = float4(current[p]);
        }
        if (!bke::multires_layers::polypaint_grid_discard(*mmd, grid_index)) {
          continue;
        }
      }
      else if (had_color && !has_color) {
        float (*created)[4] = bke::multires_layers::polypaint_grid_ensure_master(*mmd,
                                                                                  grid_index);
        if (!created) {
          continue;
        }
        for (int p = 0; p < area; p++) {
          for (int c = 0; c < 4; c++) {
            created[p][c] = stored[p][c];
          }
        }
      }
      unode->grid_color_present[i].set(has_color);
    }
  }
}

static void restore_mask_master(Object &object, Node &unode)
{
  if (unode.mask_master_side <= 0) { return; }
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  const Span<int> grids = unode.mask_master_grids.is_empty() ?
                             unode.grids.as_span() : unode.mask_master_grids.as_span();
  if (grids.is_empty()) { return; }
  if (unode.mask_master_level < 1 || unode.mask_master_level > 13 ||
      unode.mask_master_side != bke::subdiv::grid_size_from_level(unode.mask_master_level)) {
    return;
  }
  const int area = unode.mask_master_side * unode.mask_master_side;
  if (unode.mask_master.size() != int64_t(grids.size()) * area) { return; }
  const auto *old_grids = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  /* Validate the complete sparse index set before acquiring or changing any grid. */
  for (const int grid : grids) {
    if (grid < 0 || grid >= mesh.corners_num ||
        (old_grids && old_grids[grid].data &&
         (old_grids[grid].level < 1 || old_grids[grid].level > 13))) { return; }
  }
  mesh.runtime->multires_master_writes.before_grid_mask_write();
  auto *stored = static_cast<GridPaintMask *>(CustomData_get_layer_for_write(
      &mesh.corner_data, CD_GRID_PAINT_MASK, mesh.corners_num));
  if (!stored) {
    stored = static_cast<GridPaintMask *>(CustomData_add_layer(
        &mesh.corner_data, CD_GRID_PAINT_MASK, CD_SET_DEFAULT, mesh.corners_num));
  }
  if (!stored) { return; }
  for (const int i : grids.index_range()) {
    auto &grid = stored[grids[i]];
    if (!grid.data || grid.level != unode.mask_master_level) {
      /* Undo is a reversible exchange: the current retained values must
       * become the Redo payload, even when the descriptor is promoted. */
      float *promoted = MEM_new_array_zeroed<float>(area, "Multires mask Undo master");
      if (grid.data) {
        const int old_side = bke::subdiv::grid_size_from_level(grid.level);
        bke::multires_journal::resample_mask_undo_original(
            grid.data, old_side, promoted, unode.mask_master_side);
      }
      MEM_SAFE_DELETE(grid.data);
      grid.data = promoted;
      grid.level = unode.mask_master_level;
    }
    for (int j = 0; j < area; j++) {
      std::swap(grid.data[j], unode.mask_master[int64_t(i) * area + j]);
    }
  }
}

static void restore_mask_mesh(Object &object, Node &unode, const MutableSpan<bool> modified_verts)
{
  PRF_scope(ProfileCategory::Editor);
  Mesh *mesh = BKE_object_get_original_mesh(&object);

  bke::MutableAttributeAccessor attributes = mesh->attributes_for_write();
  bke::SpanAttributeWriter<float> mask = attributes.lookup_or_add_for_write_span<float>(
      ".sculpt_mask", bke::AttrDomain::Point);

  const Span<int> index = unode.vert_indices.as_span().take_front(unode.unique_verts_num);

  for (const int i : index.index_range()) {
    const int vert = index[i];
    if (mask.span[vert] != unode.mask[i]) {
      std::swap(mask.span[vert], unode.mask[i]);
      modified_verts[vert] = true;
    }
  }

  mask.finish();
  restore_mask_master(object, unode);
}

static void restore_mask_grids(Object &object, Node &unode, const MutableSpan<bool> modified_grids)
{
  PRF_scope(ProfileCategory::Editor);
  SculptSession &ss = *object.runtime->sculpt_session;
  SubdivCCG *subdiv_ccg = ss.subdiv_ccg;
  MutableSpan<float> masks = subdiv_ccg->masks;

  const CCGKey key = BKE_subdiv_ccg_key_top_level(*subdiv_ccg);

  const Span<int> grids = unode.grids;
  MutableSpan<float> undo_mask = unode.mask;

  for (const int i : grids.index_range()) {
    MutableSpan data = masks.slice(bke::ccg::grid_range(key, grids[i]));
    MutableSpan undo_data = undo_mask.slice(bke::ccg::grid_range(key, i));
    for (const int offset : data.index_range()) {
      std::swap(data[offset], undo_data[offset]);
    }
  }

  restore_mask_master(object, unode);
  modified_grids.fill_indices(unode.grids.as_span(), true);
}

bool capture_facesets_visibility(Mesh &mesh,const MultiresModifierData &mmd,
                                 const int mode,const int id)
{
  StepData *data=get_step_data();
  if (!data || !ELEM(data->type,Type::None,Type::HideVert,Type::HideFace) || data->facesets_visibility) { return false; }
  auto saved=std::make_unique<bke::facesets_visibility_rc2::Snapshot>();
  if (!saved->prepare(mesh,mmd,mode,id)) { return false; }
  const char *trace=std::getenv("BLENDER_MULTIRES_FACESETS_VISIBILITY_UNDO_T09");
  if (trace && std::strcmp(trace,"1")==0) {
    std::printf("[FACESETS_VISIBILITY_UNDO_T09] sparse=%d captured=%lld total=%d bytes=%lld mode=%d\n",
                int(saved->sparse), static_cast<long long>(saved->saved.size()),
                saved->corner_count, static_cast<long long>(saved->memory_bytes()), mode);
    std::fflush(stdout);
  }
  data->facesets_visibility=std::move(saved);
  return true;
}

bool capture_color_master_region_v04(
    Object &object,const int grid,const int x,const int y,const int width,const int height)
{
  StepData *data=get_step_data();
  if(!data || data->type!=Type::Color)return false;
  auto *md=BKE_modifiers_findby_type(&object,eModifierType_Multires);
  if(!md)return false;
  auto &mmd=*reinterpret_cast<MultiresModifierData*>(md);
  if(!data->color_master_v04)data->color_master_v04=std::make_unique<ColorMasterSnapshotV04>();
  return data->color_master_v04->capture_region(mmd,grid,x,y,width,height);
}
bool capture_color_master_indices_v04(Object &object,const int grid,const int *indices,const size_t count)
{
  StepData *data=get_step_data();
  if(!data||data->type!=Type::Color)return false;
  auto *md=BKE_modifiers_findby_type(&object,eModifierType_Multires);
  if(!md)return false;
  auto &mmd=*reinterpret_cast<MultiresModifierData*>(md);
  if(!data->color_master_v04)data->color_master_v04=std::make_unique<ColorMasterSnapshotV04>();
  return data->color_master_v04->capture_indices(mmd,grid,indices,count);
}
void attach_facesets_l0_master(std::unique_ptr<FaceSetsL0MasterSnapshot> snapshot)
{
  StepData *data=get_step_data();
  BLI_assert(data && !data->facesets_l0_master && data->type==Type::None);
  data->facesets_l0_master=std::move(snapshot);
}

const char *capture_facesets_l0_master(MultiresModifierData &mmd,const int corners,
                                      const Span<int> indices)
{
  StepData *data=get_step_data();
  if (!data || !ELEM(data->type,Type::None,Type::FaceSet)) {
    return "FaceSets RC1 requires an active FaceSet Undo transaction";
  }
  if (data->facesets_l0_master) {
    return data->facesets_l0_master->extend(mmd,corners,indices);
  }
  auto snapshot=std::make_unique<FaceSetsL0MasterSnapshot>();
  if (const char *error=snapshot->prepare(mmd,corners,indices)) { return error; }
  snapshot->modifier_name=mmd.modifier.name;
  data->facesets_l0_master=std::move(snapshot);
  return nullptr;
}

static bool restore_face_sets(Object &object,
                              Node &unode,
                              const MutableSpan<bool> modified_face_set_faces)
{
  PRF_scope(ProfileCategory::Editor);
  const Span<int> face_indices = unode.face_indices;

  bke::SpanAttributeWriter<int> face_sets = face_set::ensure_face_sets_mesh(
      *id_cast<Mesh *>(object.data));
  bool modified = false;
  for (const int i : face_indices.index_range()) {
    const int face = face_indices[i];
    if (unode.face_sets[i] == face_sets.span[face]) {
      continue;
    }
    std::swap(unode.face_sets[i], face_sets.span[face]);
    modified_face_set_faces[face] = true;
    modified = true;
  }
  face_sets.finish();
  return modified;
}

static bool validate_face_sets_grids_undo(const SculptSession &ss, const Node &unode)
{
  const MultiresModifierData *mmd = ss.multires_modifier;
  if (unode.grid_face_set_side == 0) {
    return !unode.grid_face_sets_v17 && unode.grid_face_sets.is_empty();
  }
  if (!mmd || !mmd->sculpt_face_set_grids || unode.grid_face_set_side < 0) {
    return false;
  }

  /* MULTIRES_FACESETS_DRAW_V01: avoid invalid-level shifts and preflight
   * before swapping any of this undo node's grids. */
  if (mmd->sculpt_face_set_level < 1 || mmd->sculpt_face_set_level > 13 ||
      unode.grid_face_set_side > 4097) {
    return false;
  }
  const int area = unode.grid_face_set_side * unode.grid_face_set_side;
  /* The snapshot uses the retained master side, not the live Sculpt Level. */
  if (bke::subdiv::grid_size_from_level(mmd->sculpt_face_set_level) !=
      unode.grid_face_set_side) {
    return false;
  }
  if (unode.grid_face_sets_v17 ?
          int64_t(unode.grid_face_sets_v17->grids.size()) != unode.grids.size() :
          unode.grid_face_sets.size() != int64_t(unode.grids.size()) * area) {
    return false;
  }

  for (const int grid : unode.grids) {
    if (grid < 0 || grid >= mmd->sculpt_face_set_grids_num) {
      return false;
    }
    const MultiresFaceSetGrid &stored = mmd->sculpt_face_set_grids[grid];
    if (stored.storage_version != 0 || stored.level != mmd->sculpt_face_set_level ||
        (stored.ids ? stored.totid != area : stored.totid != 0)) {
      return false;
    }
  }
  if (unode.grid_face_sets_v17) {
    const auto &saved = unode.grid_face_sets_v17->grids;
    for (const auto &grid : saved) {
      if (grid.level != mmd->sculpt_face_set_level ||
          (grid.ids ? grid.totid != area : grid.totid != 0)) { return false; }
    }
  }
  return true;
}

/* The caller preflights every node before exchanging any base or HR IDs. */
static bool restore_face_sets_grids(Object &object, Node &unode)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  MultiresModifierData *mmd = ss.multires_modifier;
  if (unode.grid_face_set_side <= 0) { return false; }
  BLI_assert(validate_face_sets_grids_undo(ss, unode));
  id_cast<Mesh *>(object.data)->runtime->multires_master_writes.before_face_set_write();
  const int area = unode.grid_face_set_side * unode.grid_face_set_side;
  if (unode.grid_face_sets_v17) {
    auto &saved = unode.grid_face_sets_v17->grids;
    for (const int i : unode.grids.index_range()) {
      unode.grid_face_sets_v17->exchange(i, mmd->sculpt_face_set_grids[unode.grids[i]]);
    }
    return !saved.empty();
  }
  bool modified = false;
  for (const int i : unode.grids.index_range()) {
    modified |= bke::multires_layers::faceset_grid_swap(
        *mmd, unode.grids[i],
        unode.grid_face_sets.as_mutable_span().slice(int64_t(i) * area, area));
  }
  return modified;
}

static void bmesh_restore_generic(StepData &step_data, Object &object)
{
  PRF_scope(ProfileCategory::Editor);
  SculptSession &ss = *object.runtime->sculpt_session;
  if (step_data.needs_undo()) {
    BM_log_undo(ss.bm, ss.bm_log);
    step_data.tag_needs_redo();
  }
  else {
    BM_log_redo(ss.bm, ss.bm_log);
    step_data.tag_needs_undo();
  }

  if (step_data.type == Type::Mask) {
    bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
    IndexMaskMemory memory;
    const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);
    pbvh.tag_masks_changed(node_mask);
    bke::pbvh::update_mask_bmesh(*ss.bm, node_mask, pbvh);
  }
  else {
    BKE_sculptsession_free_pbvh(object);
    DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);
    BM_mesh_normals_update(ss.bm);
  }
}

/* Create empty sculpt BMesh and enable logging. */
static void bmesh_enable(Object &object, const StepData &step_data)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  Mesh *mesh = id_cast<Mesh *>(object.data);

  BKE_sculptsession_free_pbvh(object);
  DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);

  /* Create empty BMesh and enable logging. */
  BMeshCreateParams bmesh_create_params{};
  bmesh_create_params.use_toolflags = false;

  ss.bm = BM_mesh_create(&bm_mesh_allocsize_default, &bmesh_create_params);
  BM_data_layer_add_named(ss.bm, &ss.bm->vdata, CD_PROP_FLOAT, ".sculpt_mask");

  mesh->flag |= ME_SCULPT_DYNAMIC_TOPOLOGY;

  /* Restore the BMLog using saved entries. */
  ss.bm_log = BM_log_from_existing_entries_create(ss.bm, step_data.bmesh.bm_entry);
}

static void bmesh_handle_dyntopo_begin(bContext *C, StepData &step_data, Object &object)
{
  if (step_data.needs_undo()) {
    dyntopo::disable(C, &step_data);
    step_data.tag_needs_redo();
  }
  else /* needs_redo */ {
    SculptSession &ss = *object.runtime->sculpt_session;
    bmesh_enable(object, step_data);

    /* Restore the mesh from the first log entry. */
    BM_log_redo(ss.bm, ss.bm_log);

    step_data.tag_needs_undo();
  }
}

static void bmesh_handle_dyntopo_end(bContext *C, StepData &step_data, Object &object)
{
  if (step_data.needs_undo()) {
    SculptSession &ss = *object.runtime->sculpt_session;
    bmesh_enable(object, step_data);

    /* Restore the mesh from the last log entry. */
    BM_log_undo(ss.bm, ss.bm_log);

    step_data.tag_needs_redo();
  }
  else /* needs_redo */ {
    /* Disable dynamic topology sculpting. */
    dyntopo::disable(C, nullptr);
    step_data.tag_needs_undo();
  }
}

static void store_geometry_data(NodeGeometry *geometry, const Object &object)
{
  PRF_scope(ProfileCategory::Editor);
  const Mesh *mesh = id_cast<const Mesh *>(object.data);

  BLI_assert(!geometry->is_initialized);
  geometry->is_initialized = true;

  geometry->attribute_storage = mesh->attribute_storage.wrap();
  CustomData_init_from(
      &mesh->vert_data, &geometry->vert_data, CD_MASK_MESH.vmask, mesh->verts_num);
  CustomData_init_from(
      &mesh->edge_data, &geometry->edge_data, CD_MASK_MESH.emask, mesh->edges_num);
  CustomData_init_from(
      &mesh->corner_data, &geometry->corner_data, CD_MASK_MESH.lmask, mesh->corners_num);
  CustomData_init_from(
      &mesh->face_data, &geometry->face_data, CD_MASK_MESH.pmask, mesh->faces_num);
  implicit_sharing::copy_shared_pointer(mesh->face_offset_indices,
                                        mesh->runtime->face_offsets_sharing_info,
                                        &geometry->face_offset_indices,
                                        &geometry->face_offsets_sharing_info);

  geometry->verts_num = mesh->verts_num;
  geometry->edges_num = mesh->edges_num;
  geometry->corners_num = mesh->corners_num;
  geometry->faces_num = mesh->faces_num;
}

static void restore_geometry_data(const NodeGeometry *geometry, Mesh *mesh)
{
  PRF_scope(ProfileCategory::Editor);
  BLI_assert(geometry->is_initialized);

  BKE_mesh_clear_geometry(mesh);

  mesh->verts_num = geometry->verts_num;
  mesh->edges_num = geometry->edges_num;
  mesh->corners_num = geometry->corners_num;
  mesh->faces_num = geometry->faces_num;
  mesh->totface_legacy = 0;

  mesh->attribute_storage.wrap() = geometry->attribute_storage.wrap();
  CustomData_init_from(
      &geometry->vert_data, &mesh->vert_data, CD_MASK_MESH.vmask, geometry->verts_num);
  CustomData_init_from(
      &geometry->edge_data, &mesh->edge_data, CD_MASK_MESH.emask, geometry->edges_num);
  CustomData_init_from(
      &geometry->corner_data, &mesh->corner_data, CD_MASK_MESH.lmask, geometry->corners_num);
  CustomData_init_from(
      &geometry->face_data, &mesh->face_data, CD_MASK_MESH.pmask, geometry->faces_num);
  implicit_sharing::copy_shared_pointer(geometry->face_offset_indices,
                                        geometry->face_offsets_sharing_info,
                                        &mesh->face_offset_indices,
                                        &mesh->runtime->face_offsets_sharing_info);
}

static void geometry_free_data(NodeGeometry *geometry)
{
  PRF_scope(ProfileCategory::Editor);
  CustomData_free(&geometry->vert_data);
  CustomData_free(&geometry->edge_data);
  CustomData_free(&geometry->corner_data);
  CustomData_free(&geometry->face_data);
  implicit_sharing::free_shared_data(&geometry->face_offset_indices,
                                     &geometry->face_offsets_sharing_info);
}

static void restore_geometry(StepData &step_data, Object &object)
{
  PRF_scope(ProfileCategory::Editor);
  BKE_sculptsession_free_pbvh(object);
  DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);

  Mesh *mesh = id_cast<Mesh *>(object.data);

  if (step_data.needs_undo()) {
    restore_geometry_data(&step_data.geometry_original, mesh);
    step_data.tag_needs_redo();
  }
  else {
    restore_geometry_data(&step_data.geometry_modified, mesh);
    step_data.tag_needs_undo();
  }
}

/* Handle all dynamic-topology updates
 *
 * Returns true if this was a dynamic-topology undo step, otherwise
 * returns false to indicate the non-dyntopo code should run. */
static int bmesh_restore(bContext *C, Depsgraph &depsgraph, StepData &step_data, Object &object)
{
  if (step_data.type == Type::None && !step_data.bmesh.bm_entry) {
    return false;
  }
  SculptSession &ss = *object.runtime->sculpt_session;
  switch (step_data.type) {
    case Type::DyntopoBegin:
      BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);
      bmesh_handle_dyntopo_begin(C, step_data, object);
      return true;

    case Type::DyntopoEnd:
      BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);
      bmesh_handle_dyntopo_end(C, step_data, object);
      return true;
    default:
      if (ss.bm_log) {
        BKE_sculpt_update_object_for_edit(&depsgraph, &object, false);
        bmesh_restore_generic(step_data, object);
        return true;
      }
      break;
  }

  return false;
}

void restore_from_bmesh_enter_geometry(const StepData &step_data, Mesh &mesh)
{
  restore_geometry_data(&step_data.bmesh.geometry_enter, &mesh);
}

bool has_bmesh_log_entry()
{
  return get_step_data()->bmesh.bm_entry;
}

/* Geometry updates (such as Apply Base, for example) will re-evaluate the object and refine its
 * Subdiv descriptor. Upon undo it is required that mesh, grids, and subdiv all stay consistent
 * with each other. This means that when geometry coordinate changes the undo should refine the
 * subdiv to the new coarse mesh coordinates. Tricky part is: this needs to happen without using
 * dependency graph tag: tagging object for geometry update will either loose sculpted data from
 * the sculpt grids, or will wrongly "commit" them to the CD_MDISPS.
 *
 * So what we do instead is do minimum object evaluation to get base mesh coordinates for the
 * multires modifier input. While this is expensive, it is less expensive than dependency graph
 * evaluation and is only happening when geometry coordinates changes on undo.
 *
 * Note that the dependency graph is ensured to be evaluated prior to the undo step is decoded,
 * so if the object's modifier stack references other object it is all fine. */
static void refine_subdiv(Depsgraph *depsgraph,
                          const SculptSession &ss,
                          Object &object,
                          bke::subdiv::Subdiv *subdiv)
{
  Array<float3> deformed_verts = BKE_multires_create_deformed_base_mesh_vert_coords(
      depsgraph, &object, ss.multires_modifier);

  bke::subdiv::eval_refine_from_mesh(subdiv, id_cast<const Mesh *>(object.data), deformed_verts);
}

enum class LayerGroupRestoreResult { NotApplicable, Restored, Rejected };

static LayerGroupRestoreResult sculpt_layer_undo_deleted_group_restore(bContext *C,
                                                    Object &object,
                                                    StepData &step_data)
{
  if (step_data.layer_deleted_group.is_empty()) {
    return LayerGroupRestoreResult::NotApplicable;
  }
  MultiresModifierData *mmd = nullptr;
  for (ModifierData &md : object.modifiers) {
    if (md.type == eModifierType_Multires && md.name == step_data.layer_metadata_modifier) {
      mmd = reinterpret_cast<MultiresModifierData *>(&md);
      break;
    }
  }
  if (!mmd || !bke::multires_layers::commit(object)) {
    return LayerGroupRestoreResult::Rejected;
  }

  if (!undo_layer_stack_identity_valid(*mmd)) return LayerGroupRestoreResult::Rejected;
  const bool snapshot_owns_layers = step_data.layer_deleted_group.first().layer != nullptr;
  Vector<MultiresSculptLayer *> outgoing;
  for (const auto &item : step_data.layer_deleted_group) {
    if (bool(item.layer) != snapshot_owns_layers || item.uid < 0) return LayerGroupRestoreResult::Rejected;
    if (snapshot_owns_layers) {
      if (!undo_layer_matches(*item.layer, item.uid, item.name)) return LayerGroupRestoreResult::Rejected;
      for (const auto &live : mmd->sculpt_layers) {
        if (undo_layer_matches(live, item.uid, item.name)) return LayerGroupRestoreResult::Rejected;
      }
    }
    else {
      auto *found = undo_find_layer(*mmd, item.uid, item.name);
      if (!found || outgoing.contains(found)) return LayerGroupRestoreResult::Rejected;
      outgoing.append(found);
    }
    for (const auto &other : step_data.layer_deleted_group) {
      if (&item != &other && bke::multires_layer_residual::identity_matches(
                                item.uid, item.name, other.uid, other.name)) return LayerGroupRestoreResult::Rejected;
    }
  }
  std::string current_active_name;
  if (const MultiresSculptLayer *active = bke::multires_layers::active(*mmd)) {
    current_active_name = active->name;
  }
  const int current_active_uid = bke::multires_layers::active(*mmd) ?
      bke::multires_layers::active(*mmd)->sculpt_uid : 0;
  const std::string wanted_active_name = step_data.layer_deleted_active_name;
  const int wanted_active_uid = step_data.layer_deleted_active_uid;

  if (snapshot_owns_layers) {
    for (SculptLayerUndoDeletedItem &item : step_data.layer_deleted_group) {
      MultiresSculptLayer *before = static_cast<MultiresSculptLayer *>(
          BLI_findlink(&mmd->sculpt_layers, item.index));
      if (before) {
        BLI_insertlinkbefore(&mmd->sculpt_layers, before, item.layer);
      }
      else {
        BLI_addtail(&mmd->sculpt_layers, item.layer);
      }
      mmd->sculpt_layer_uid_high_water = std::max(mmd->sculpt_layer_uid_high_water, item.uid);
      item.layer = nullptr;
    }
  }
  else {
    int i = 0;
    for (SculptLayerUndoDeletedItem &item : step_data.layer_deleted_group) {
      MultiresSculptLayer *found = outgoing[i++];
      bke::multires_layers::detach(*mmd, *found);
      item.layer = found;
    }
  }

  step_data.layer_deleted_active_name = std::move(current_active_name);
  step_data.layer_deleted_active_uid = current_active_uid;
  mmd->sculpt_layer_active = 0;
  if (!wanted_active_name.empty()) {
    int index = 0;
    for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
      if (undo_layer_matches(layer, wanted_active_uid, wanted_active_name)) {
        mmd->sculpt_layer_active = index;
        break;
      }
      index++;
    }
  }
  mmd->sculpt_layer_recording = 0;
  bke::multires_layers::weight_hot_delta_cache_invalidate();
  if (object.runtime && object.runtime->sculpt_session) {
    BKE_sculptsession_free_pbvh(object);
  }
  DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, &object);
  std::printf("[LAYER_UNDO_DELETE_GROUP] mode=%s layers=%d\n",
              snapshot_owns_layers ? "RESTORE" : "REMOVE",
              int(step_data.layer_deleted_group.size()));
  return LayerGroupRestoreResult::Restored;
}

static LayerGroupRestoreResult sculpt_layer_undo_merged_group_restore(bContext *C,
                                                   Object &object,
                                                   StepData &step_data)
{
  if (step_data.layer_merged_group.is_empty() &&
      step_data.layer_merge_live_names.is_empty() &&
      step_data.layer_merge_live_uids.is_empty()) {
    return LayerGroupRestoreResult::NotApplicable;
  }
  if (step_data.layer_merged_group.is_empty() ||
      step_data.layer_merge_live_names.is_empty() ||
      step_data.layer_merge_live_names.size() != step_data.layer_merge_live_uids.size())
  {
    return LayerGroupRestoreResult::Rejected;
  }
  MultiresModifierData *mmd = nullptr;
  for (ModifierData &md : object.modifiers) {
    if (md.type == eModifierType_Multires && md.name == step_data.layer_metadata_modifier) {
      mmd = reinterpret_cast<MultiresModifierData *>(&md);
      break;
    }
  }
  if (!mmd) {
    return LayerGroupRestoreResult::Rejected;
  }

  if (!bke::multires_layers::commit(object)) {
    std::printf("[LAYER_UNDO_MERGE_GROUP] mode=SKIP reason=COMMIT_FAILED\n");
    return LayerGroupRestoreResult::Rejected;
  }
  if (!undo_layer_stack_identity_valid(*mmd)) return LayerGroupRestoreResult::Rejected;
  Vector<MultiresSculptLayer *> live_layers;
  for (const int i : step_data.layer_merge_live_names.index_range()) {
    MultiresSculptLayer *found = undo_find_layer(
        *mmd, step_data.layer_merge_live_uids[i], step_data.layer_merge_live_names[i]);
    if (!found || live_layers.contains(found)) {
      std::printf("[LAYER_UNDO_MERGE_GROUP] mode=SKIP reason=LIVE_SET_MISMATCH\n");
      return LayerGroupRestoreResult::Rejected;
    }
    live_layers.append(found);
  }
  for (const SculptLayerUndoDeletedItem &item : step_data.layer_merged_group) {
    if (!item.layer || !undo_layer_matches(*item.layer, item.uid, item.name)) {
      std::printf("[LAYER_UNDO_MERGE_GROUP] mode=SKIP reason=SNAPSHOT_NOT_OWNED\n");
      return LayerGroupRestoreResult::Rejected;
    }
    for (auto &live : mmd->sculpt_layers) {
      if (undo_layer_matches(live, item.uid, item.name) && !live_layers.contains(&live))
        return LayerGroupRestoreResult::Rejected;
    }
    for (const auto &other : step_data.layer_merged_group) {
      if (&item != &other && bke::multires_layer_residual::identity_matches(
                                item.uid, item.name, other.uid, other.name)) return LayerGroupRestoreResult::Rejected;
    }
  }
  std::string current_active_name;
  if (const MultiresSculptLayer *active = bke::multires_layers::active(*mmd)) {
    current_active_name = active->name;
  }
  const int current_active_uid = bke::multires_layers::active(*mmd) ?
      bke::multires_layers::active(*mmd)->sculpt_uid : 0;
  const std::string wanted_active_name = step_data.layer_merge_active_name;
  const int wanted_active_uid = step_data.layer_merge_active_uid;
  Vector<SculptLayerUndoDeletedItem> current_state;
  current_state.reserve(live_layers.size());
  Vector<int> original_indices;
  original_indices.reserve(live_layers.size());
  for (auto *layer : live_layers) {
    const int index = BLI_findindex(&mmd->sculpt_layers, layer);
    if (index < 0) return LayerGroupRestoreResult::Rejected;
    original_indices.append(index);
  }
  /* Allocate all snapshot names and arrays before the first ownership
   * transfer. Until detachment, the staged item must not own a live layer. */
  for (const int i : live_layers.index_range()) {
    SculptLayerUndoDeletedItem item;
    item.index = original_indices[i];
    item.name = live_layers[i]->name;
    item.uid = live_layers[i]->sculpt_uid;
    current_state.append(std::move(item));
  }
  Vector<std::string> inserted_names;
  Vector<int> inserted_uids;
  inserted_names.reserve(step_data.layer_merged_group.size());
  inserted_uids.reserve(step_data.layer_merged_group.size());
  for (const auto &item : step_data.layer_merged_group) {
    inserted_names.append(item.layer->name);
    inserted_uids.append(item.uid);
  }
  for (const int i : live_layers.index_range()) {
    bke::multires_layers::detach(*mmd, *live_layers[i]);
    current_state[i].layer = live_layers[i];
  }
  std::sort(current_state.begin(), current_state.end(),
            [](const auto &a, const auto &b) { return a.index < b.index; });
  for (SculptLayerUndoDeletedItem &item : step_data.layer_merged_group) {
    MultiresSculptLayer *before = static_cast<MultiresSculptLayer *>(
        BLI_findlink(&mmd->sculpt_layers, item.index));
    if (before) {
      BLI_insertlinkbefore(&mmd->sculpt_layers, before, item.layer);
    }
    else {
      BLI_addtail(&mmd->sculpt_layers, item.layer);
    }
    mmd->sculpt_layer_uid_high_water = std::max(mmd->sculpt_layer_uid_high_water, item.uid);
    item.layer = nullptr;
  }
  step_data.layer_merged_group = std::move(current_state);
  step_data.layer_merge_live_names = std::move(inserted_names);
  step_data.layer_merge_live_uids = std::move(inserted_uids);
  step_data.layer_merge_active_name = std::move(current_active_name);
  step_data.layer_merge_active_uid = current_active_uid;

  mmd->sculpt_layer_active = 0;
  if (!wanted_active_name.empty()) {
    int index = 0;
    for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
      if (undo_layer_matches(layer, wanted_active_uid, wanted_active_name)) {
        mmd->sculpt_layer_active = index;
        break;
      }
      index++;
    }
  }
  mmd->sculpt_layer_recording = 0;
  bke::multires_layers::weight_hot_delta_cache_invalidate();
  if (object.runtime && object.runtime->sculpt_session) {
    BKE_sculptsession_free_pbvh(object);
  }
  DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, &object);
  std::printf("[LAYER_UNDO_MERGE_GROUP] mode=EXCHANGE inserted=%d removed=%d\n",
              int(step_data.layer_merge_live_names.size()),
              int(step_data.layer_merged_group.size()));
  return LayerGroupRestoreResult::Restored;
}

static LayerGroupRestoreResult sculpt_layer_undo_metadata_restore(bContext *C,
                                               Depsgraph *depsgraph,
                                               Object &object,
                                               StepData &step_data)
{
  if ((!step_data.layer_metadata_only && !sculpt_layer_undo_metadata_enabled()) ||
      step_data.layer_metadata.is_empty()) {
    return LayerGroupRestoreResult::NotApplicable;
  }
  MultiresModifierData *mmd = nullptr;
  for (ModifierData &md : object.modifiers) {
    if (md.type == eModifierType_Multires && md.name == step_data.layer_metadata_modifier) {
      mmd = reinterpret_cast<MultiresModifierData *>(&md);
      break;
    }
  }
  if (!mmd || !undo_layer_stack_identity_valid(*mmd) ||
      mmd->sculpt_layers.count() != step_data.layer_metadata.size()) {
    std::printf("[LAYER_UNDO_METADATA] mode=SKIP reason=STACK_MISMATCH\n");
    return LayerGroupRestoreResult::Rejected;
  }
  const Vector<SculptLayerUndoMetadata> saved_metadata = step_data.layer_metadata;
  const std::string saved_active_name = step_data.layer_metadata_active_name;
  const int saved_active_uid = step_data.layer_metadata_active_uid;
  Vector<MultiresSculptLayer *> ordered_layers;
  ordered_layers.reserve(saved_metadata.size());
  bool changed = false;
  bool composition_changed = false;
  int current_index = 0;
  for (const SculptLayerUndoMetadata &saved : saved_metadata) {
    MultiresSculptLayer *layer = nullptr;
    int found_index = 0;
    for (MultiresSculptLayer &candidate : mmd->sculpt_layers) {
      if (undo_layer_matches(candidate, saved.uid, saved.name)) {
        layer = &candidate;
        break;
      }
      found_index++;
    }
    bool duplicate = false;
    for (const MultiresSculptLayer *ordered : ordered_layers) {
      duplicate |= ordered == layer;
    }
    if (!layer || duplicate) {
      std::printf("[LAYER_UNDO_METADATA] mode=SKIP reason=LAYER_SET_MISMATCH\n");
      return LayerGroupRestoreResult::Rejected;
    }
    ordered_layers.append(layer);
    composition_changed |= found_index != current_index++ || layer->strength != saved.strength ||
                           ((layer->flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0) != saved.visible;
    changed |= saved.name != layer->name ||
               layer->group_id != saved.group_id || layer->group_flag != saved.group_flag ||
               saved.group_name != layer->group_name ||
               saved.saved_visible !=
                   ((layer->flag & MULTIRES_SCULPT_LAYER_GROUP_SAVED_VISIBLE) != 0);
  }
  const MultiresSculptLayer *current_active = bke::multires_layers::active(*mmd);
  MultiresSculptLayer *wanted_active = saved_active_name.empty() ? nullptr :
      undo_find_layer(*mmd, saved_active_uid, saved_active_name);
  if (!saved_active_name.empty() && !wanted_active) {
    return LayerGroupRestoreResult::Rejected;
  }
  changed |= composition_changed || current_active != wanted_active;
  if (!changed) {
    return LayerGroupRestoreResult::Restored;
  }
  /* Flush current composition before changing its weights; never keep stale grid references. */
  if (!bke::multires_layers::commit(object)) {
    std::printf("[LAYER_UNDO_METADATA] mode=SKIP reason=COMMIT_FAILED\n");
    return LayerGroupRestoreResult::Rejected;
  }
  if (!undo_layer_stack_identity_valid(*mmd) ||
      mmd->sculpt_layers.count() != saved_metadata.size()) return LayerGroupRestoreResult::Rejected;
  for (const int i : ordered_layers.index_range()) {
    if (undo_find_layer(*mmd, saved_metadata[i].uid, saved_metadata[i].name) !=
        ordered_layers[i]) return LayerGroupRestoreResult::Rejected;
  }
  Vector<SculptLayerUndoMetadata> outgoing_metadata;
  outgoing_metadata.reserve(mmd->sculpt_layers.count());
  std::string outgoing_active_name;
  int outgoing_active_uid = 0;
  if (const MultiresSculptLayer *active = bke::multires_layers::active(*mmd)) {
    outgoing_active_name = active->name;
    outgoing_active_uid = active->sculpt_uid;
  }
  for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
    outgoing_metadata.append({layer.name,
                                     layer.strength,
                                     (layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0,
                                     layer.group_id,
                                     layer.group_flag,
                                     layer.group_name, layer.sculpt_uid,
                                     (layer.flag & MULTIRES_SCULPT_LAYER_GROUP_SAVED_VISIBLE) != 0});
  }
  for (const int index : ordered_layers.index_range()) {
    MultiresSculptLayer &layer = *ordered_layers[index];
    const SculptLayerUndoMetadata &saved = saved_metadata[index];
    BLI_remlink(&mmd->sculpt_layers, &layer);
    BLI_addtail(&mmd->sculpt_layers, &layer);
    STRNCPY_UTF8(layer.name, saved.name.c_str());
    layer.strength = saved.strength;
    if (saved.visible) {
      layer.flag |= MULTIRES_SCULPT_LAYER_VISIBLE;
    }
    else {
      layer.flag &= ~MULTIRES_SCULPT_LAYER_VISIBLE;
    }
    if (saved.saved_visible) {
      layer.flag |= MULTIRES_SCULPT_LAYER_GROUP_SAVED_VISIBLE;
    }
    else {
      layer.flag &= ~MULTIRES_SCULPT_LAYER_GROUP_SAVED_VISIBLE;
    }
    layer.group_id = saved.group_id;
    layer.group_flag = saved.group_flag;
    STRNCPY_UTF8(layer.group_name, saved.group_name.c_str());
  }
  step_data.layer_metadata = std::move(outgoing_metadata);
  step_data.layer_metadata_active_name = std::move(outgoing_active_name);
  step_data.layer_metadata_active_uid = outgoing_active_uid;
  mmd->sculpt_layer_active = 0;
  if (!saved_active_name.empty()) {
    int index = 0;
    for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
      if (undo_layer_matches(layer, saved_active_uid, saved_active_name)) {
        mmd->sculpt_layer_active = index;
        break;
      }
      index++;
    }
  }
  if (composition_changed) {
    bke::multires_layers::weight_hot_delta_cache_invalidate();
    multires_force_sculpt_rebuild(&object);
    DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);
    BKE_scene_graph_evaluated_ensure(depsgraph, CTX_data_main(C));
  }
  else {
    DEG_id_tag_update(&object.id, ID_RECALC_SYNC_TO_EVAL);
  }
  WM_main_add_notifier(NC_OBJECT | ND_MODIFIER, &object);
  std::printf("[LAYER_UNDO_METADATA] mode=RESTORE layers=%d\n",
              int(step_data.layer_metadata.size()));
  return LayerGroupRestoreResult::Restored;
}



enum class SculptLayerPersistentRestoreResult {
  NotApplicable,
  PositionSwap,
  /* SCULPT_LAYER_UNDO_LOWER_NATIVE_V34: CCG is authoritative until normal flush. */
  DeferredPositionSwap,
  Refreshed,
};

static bool sculpt_layer_undo_persistent_payload_swap(
    MultiresSculptLayer &layer,
    PositionUndoStorage &undo_data,
    GridPositionExchange *paired_grid = nullptr,
    MutableSpan<float3> paired_positions = {},
    MutableSpan<bool> paired_modified = {},
    Object *refresh_object = nullptr,
    MultiresModifierData *refresh_modifier = nullptr,
    bool *recovery_failed = nullptr)
try
{
  if (recovery_failed) { *recovery_failed = false; }
  /* H11: swap/decode below requires individually owned legacy allocations. */
  if (layer.high_owner_runtime) return false;
  undo_data.ensure_compression_complete();
  if (!undo_data.sculpt_layer_undo || undo_data.sculpt_layer_grid_area <= 0 ||
      undo_data.compressed_layer_disps.size() != undo_data.compressed_indices.size() ||
      undo_data.layer_grid_presence.size() != undo_data.compressed_indices.size() ||
      undo_data.nodes_to_compress.size() != undo_data.compressed_indices.size() ||
      layer.level < 1 || layer.level > 13 || !layer.disps || layer.grids_num <= 0 ||
      MEM_allocN_len(layer.disps) < size_t(layer.grids_num) * sizeof(MDisps)) {
    return false;
  }
  const int area = undo_data.sculpt_layer_grid_area;
  MDisps *const bound_directory = layer.disps;
  const int bound_level = layer.level, bound_grids = layer.grids_num;
  const int side = bke::subdiv::grid_size_from_level(layer.level);
  if (side < 2 || side * side != area) { return false; }

  /* M05: opt-in native A/B. Raw Undo already owns immutable incoming
   * pages until publication; use that storage directly instead of cloning
   * it into the staging array. Separately, decode compressed nodes
   * directly into their staged storage instead of copying lane scratch. */
  const char *raw_direct_env = std::getenv("BLENDER_MULTIRES_UNDO_RAW_DIRECT");
  const bool raw_direct_enabled = raw_direct_env && std::strcmp(raw_direct_env, "1") == 0;
  const char *decode_direct_env = std::getenv("BLENDER_MULTIRES_UNDO_DECODE_DIRECT");
  const bool decode_direct_enabled = decode_direct_env &&
                                     std::strcmp(decode_direct_env, "1") == 0;
  struct StagedNode {
    Array<int> grids;
    Array<float3> incoming;
    bool raw_direct = false;
    bool decode_direct = false;
    Vector<float3> decoded;
    Array<int64_t> outgoing_offsets;

    MutableSpan<float3> staged_values()
    {
      return decode_direct ? decoded.as_mutable_span() : incoming.as_mutable_span();
    }
    Array<int64_t> incoming_offsets;
    Array<float3, 0> raw_redo;
    Array<std::byte> compressed_redo;
    Array<float (*)[3]> expected_pages;
    Array<float (*)[3]> missing;
    Array<float (*)[3]> published;
    /* Detached old allocated pages stay owned until publication/refresh succeeds. */
    Array<float (*)[3]> retired;
    Array<uint8_t> redo_presence;
    BitVector<> originally_sparse;
  };
  Array<StagedNode> staged(undo_data.compressed_indices.size());
  /* D3f: observe actual transaction-owned frees at the existing cleanup
   * boundary. The receipt is local; it does not track external readers. */
  const char *cleanup_audit_env = std::getenv("BLENDER_MULTIRES_MEMFILE_HIGH_AUDIT");
  const bool cleanup_audit = cleanup_audit_env && cleanup_audit_env[0] == '1' &&
                             cleanup_audit_env[1] == '\0';
  BLI_SCOPED_DEFER([&]() {
    size_t freed_missing = 0;
    size_t freed_retired = 0;
    for (StagedNode &stage : staged) {
      for (auto *grid : stage.missing) {
        if (grid) {
          MEM_delete(grid);
          ++freed_missing;
        }
      }
      for (auto *grid : stage.retired) {
        if (grid) {
          MEM_delete(grid);
          ++freed_retired;
        }
      }
    }
    if (cleanup_audit && (freed_missing || freed_retired)) {
      std::fprintf(stderr,
                   "[LAYER_UNDO_PAGE_CLEANUP] freed_staged_missing=%zu "
                   "freed_detached_retired=%zu reader_lifetime_verified=0\n",
                   freed_missing, freed_retired);
    }
  });
  size_t largest_bytes = 0, touched_bytes = 0;
  {
    BitVector<> seen(layer.grids_num, false);
    Vector<std::byte> scratch;
    Vector<int> grids;
    for (const int node_i : staged.index_range()) {
      if (!undo_data.read_indices(node_i, layer.grids_num, scratch, grids)) { return false; }
      if (grids.is_empty()) { return false; }
      for (const int g : grids) {
        if (g < 0 || g >= layer.grids_num || seen[g].test()) { return false; }
        seen[g].set(true);
        const MDisps &live = layer.disps[g];
        if (live.level != layer.level || live.totdisp != area ||
            (live.disps && MEM_allocN_len(live.disps) < size_t(area) * sizeof(float[3]))) {
          return false;
        }
      }
      staged[node_i].grids = grids.as_span();
      const Span<uint8_t> presence = undo_data.layer_grid_presence[node_i];
      if (presence.size() != grids.size()) { return false; }
      size_t incoming_grids = 0, outgoing_grids = 0;
      for (const int j : grids.index_range()) {
        if (presence[j] > 1) { return false; }
        incoming_grids += !undo_data.sculpt_layer_packed || presence[j] != 0;
        outgoing_grids += !undo_data.sculpt_layer_packed || layer.disps[grids[j]].disps != nullptr;
      }
      const size_t bytes = std::max(incoming_grids, outgoing_grids) * size_t(area) * sizeof(float3);
      largest_bytes = std::max(largest_bytes, bytes);
      touched_bytes = undo_memory_add(touched_bytes, bytes);
    }
  }
  /* Prepare disjoint incoming payloads, sparse buffers and all redo bytes
   * before either writer can publish. */
  const auto prepare_node = [&](const int node_i,
                                Vector<std::byte> &scratch,
                                Vector<std::byte> &filter,
                                Vector<float3> &deltas,
                                Vector<float3> &outgoing) -> bool {
    StagedNode &stage = staged[node_i];
    const Span<int> grids = stage.grids;
    const Span<uint8_t> presence = undo_data.layer_grid_presence[node_i];
    if (presence.size() != grids.size()) { return false; }
    const bool packed = undo_data.sculpt_layer_packed;
    int64_t incoming_count = 0, outgoing_count = 0;
    stage.incoming_offsets = Array<int64_t>(grids.size(), -1);
    for (const int j : grids.index_range()) {
      if (presence[j] > 1) { return false; }
      if (!packed || presence[j] != 0) {
        stage.incoming_offsets[j] = incoming_count;
        incoming_count += area;
      }
      if (!packed || layer.disps[grids[j]].disps) { outgoing_count += area; }
    }
    const Node *raw = undo_data.raw_node(node_i);
    stage.raw_direct = raw_direct_enabled && raw;
    stage.decode_direct = decode_direct_enabled && !raw;
    Span<float3> incoming_values;
    if (stage.raw_direct) {
      if (raw->sculpt_layer_disps.size() != incoming_count) { return false; }
      incoming_values = raw->sculpt_layer_disps.as_span();
      stage.outgoing_offsets = Array<int64_t>(grids.size(), -1);
      stage.raw_redo.reinitialize(outgoing_count);
    }
    else if (stage.decode_direct) {
      if (!undo_data.read_layer(node_i, incoming_count, scratch, stage.decoded)) { return false; }
      incoming_values = stage.decoded.as_span();
    }
    else {
      if (!undo_data.read_layer(node_i, incoming_count, scratch, deltas)) { return false; }
      stage.incoming = deltas.as_span();
      incoming_values = stage.incoming.as_span();
    }
    stage.expected_pages = Array<float (*)[3]>(grids.size(), nullptr);
    stage.missing = Array<float (*)[3]>(grids.size(), nullptr);
    stage.retired = Array<float (*)[3]>(grids.size(), nullptr);
    stage.redo_presence = Array<uint8_t>(grids.size());
    if (refresh_object) {
      stage.published = Array<float (*)[3]>(grids.size(), nullptr);
      stage.originally_sparse = BitVector<>(grids.size(), false);
    }
    MutableSpan<float3> outgoing_values;
    if (stage.raw_direct) {
      outgoing_values = stage.raw_redo.as_mutable_span();
    }
    else {
      outgoing.resize(outgoing_count);
      outgoing_values = outgoing.as_mutable_span();
    }
    int64_t outgoing_offset = 0;
    for (const int grid_i : grids.index_range()) {
      const int g = grids[grid_i];
      const MDisps &live = layer.disps[g];
      const int64_t offset = stage.incoming_offsets[grid_i];
      if (presence[grid_i] > 1) { return false; }
      const bool incoming_sparse = presence[grid_i] == 0;
      stage.expected_pages[grid_i] = live.disps;
      stage.redo_presence[grid_i] = uint8_t(live.disps != nullptr);
      /* An absent captured page must have exact positive-zero expanded bytes.
       * An allocated zero page remains allocated; never infer identity from value. */
      for (int j = 0; offset >= 0 && j < area; ++j) {
        const float3 value = incoming_values[offset + j];
        if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z)) {
          return false;
        }
        if (incoming_sparse &&
            (value.x != 0.0f || value.y != 0.0f || value.z != 0.0f ||
             std::signbit(value.x) || std::signbit(value.y) || std::signbit(value.z))) {
          return false;
        }
      }
      if (stage.raw_direct && (!packed || live.disps)) {
        stage.outgoing_offsets[grid_i] = outgoing_offset;
      }
      if (live.disps) {
        std::memcpy(outgoing_values.data() + outgoing_offset, live.disps, size_t(area) * sizeof(float3));
        outgoing_offset += area;
      }
      else if (!packed) {
        outgoing_values.slice(outgoing_offset, area).fill(float3(0));
        outgoing_offset += area;
      }
      if (!live.disps) {
        if (refresh_object) { stage.originally_sparse[grid_i].set(true); }
        if (!incoming_sparse) {
          stage.missing[grid_i] = MEM_new_array<float[3]>(area, "Undo staged sparse layer grid");
          if (!stage.missing[grid_i]) { return false; }
        }
      }
    }
    if (outgoing_offset != outgoing_count) { return false; }
    if (raw) {
      if (!stage.raw_direct) {
        stage.raw_redo = outgoing.as_span();
      }
    }
    else {
      if (outgoing.is_empty()) {
        compression::store_raw_undo<float3>(outgoing.as_span(), scratch);
      }
      else {
        compression::filter_compress<float3>(outgoing.as_span(), filter, scratch);
      }
      if (scratch.is_empty()) { return false; }
      stage.compressed_redo = scratch.as_span();
    }
    return true;
  };
  if (!prepare_undo_nodes_bounded(staged.size(), largest_bytes, touched_bytes, "LAYER", prepare_node)) {
    return false;
  }
  /* Observational accounting only: logical bytes owned by this transaction.
   * Borrowed raw input is reported separately, never counted as new storage.
   * Excludes vector spare capacity, allocator overhead and worker scratch. */
  const char *alloc_trace = std::getenv("BLENDER_MULTIRES_UNDO_ALLOC_TRACE");
  if (alloc_trace && std::strcmp(alloc_trace, "1") == 0) {
    size_t incoming = 0, decoded = 0, raw_redo = 0, compressed_redo = 0;
    size_t missing = 0, borrowed = 0, metadata = 0, decoded_capacity = 0;
    for (const int i : staged.index_range()) {
      const StagedNode &stage = staged[i];
      incoming = undo_memory_add(incoming, stage.incoming.as_span().size_in_bytes());
      decoded = undo_memory_add(decoded, stage.decoded.as_span().size_in_bytes());
      decoded_capacity = undo_memory_add(decoded_capacity, size_t(stage.decoded.capacity()) * sizeof(float3));
      raw_redo = undo_memory_add(raw_redo, stage.raw_redo.as_span().size_in_bytes());
      compressed_redo = undo_memory_add(compressed_redo,
                                        stage.compressed_redo.as_span().size_in_bytes());
      if (stage.raw_direct) {
        borrowed = undo_memory_add(borrowed,
            undo_data.raw_node(i)->sculpt_layer_disps.as_span().size_in_bytes());
      }
      for (const auto *page : stage.missing) {
        if (page) { missing = undo_memory_add(missing, MEM_allocN_len(page)); }
      }
      metadata = undo_memory_add(metadata, stage.grids.as_span().size_in_bytes());
      metadata = undo_memory_add(metadata, stage.incoming_offsets.as_span().size_in_bytes());
      metadata = undo_memory_add(metadata, stage.outgoing_offsets.as_span().size_in_bytes());
      metadata = undo_memory_add(metadata, stage.expected_pages.as_span().size_in_bytes());
      metadata = undo_memory_add(metadata, stage.missing.as_span().size_in_bytes());
      metadata = undo_memory_add(metadata, stage.retired.as_span().size_in_bytes());
      metadata = undo_memory_add(metadata, stage.published.as_span().size_in_bytes());
      metadata = undo_memory_add(metadata, stage.redo_presence.as_span().size_in_bytes());
    }
    std::printf("[M05_ALLOC] phase=prepared incoming=%zu decoded=%zu raw_redo=%zu "
                "compressed_redo=%zu missing=%zu borrowed=%zu metadata_partial=%zu "
                "touched=%zu packed=%d decoded_capacity=%zu\n",
                incoming, decoded, raw_redo, compressed_redo, missing, borrowed, metadata,
                touched_bytes, int(undo_data.sculpt_layer_packed), decoded_capacity);
    std::fflush(stdout);
  }
  const char *reject = std::getenv("BLENDER_SCULPT_UNDO_REJECT_LAYER_STAGE");
  if (reject && reject[0] == '1' && reject[1] == '\0') { return false; }

  /* Recheck authority before either half of the paired exchange mutates.
   * Staging and compression completion do not grant a lasting raw alias. */
  if (layer.high_owner_runtime || layer.disps != bound_directory ||
      layer.level != bound_level || layer.grids_num != bound_grids ||
      MEM_allocN_len(layer.disps) / sizeof(MDisps) < size_t(bound_grids)) {
    return false;
  }

  for (const StagedNode &stage : staged) {
    for (const int i : stage.grids.index_range()) {
      const MDisps &live = layer.disps[stage.grids[i]];
      if (live.disps != stage.expected_pages[i] ||
          live.level != bound_level || live.totdisp != area ||
          (live.disps && MEM_allocN_len(live.disps) / sizeof(float[3]) < size_t(area))) {
        return false;
      }
    }
  }

  /* D3b: capture transaction-local page identities at the last authority
   * check, before publication. This does not certify allocator generations. */
  const char *page_audit_env = std::getenv("BLENDER_MULTIRES_MEMFILE_HIGH_AUDIT");
  const bool page_audit = page_audit_env && page_audit_env[0] == '1' &&
                          page_audit_env[1] == '\0';
  Vector<float (*)[3]> page_prepublication;
  if (page_audit && refresh_object) {
    for (const StagedNode &stage : staged) {
      for (const int j : stage.grids.index_range()) {
        page_prepublication.append(stage.expected_pages[j]);
      }
    }
  }
  /* D3h: local staged-allocation census. Capture which missing pages were
   * actually allocated before publication, without storing borrowed pointers
   * in a global registry or extending their lifetime. */
  size_t staged_sparse_allocations = 0;
  if (page_audit && refresh_object) {
    for (const StagedNode &stage : staged) {
      for (const auto *page : stage.missing) {
        staged_sparse_allocations += page != nullptr;
      }
    }
  }
  /* Both preparations have finished. The CCG exchange checks its binding
   * before writing. No layer payload changes on a paired rejection. The
   * following layer publication has no payload allocation or decode. */
  if (paired_grid && !paired_grid->exchange(paired_positions, undo_data, paired_modified, false)) {
    return false;
  }
  /* All allocations finished; publish exact samples and redo ownership.
   * No live layer descriptor is changed before this loop. */
  for (const int node_i : staged.index_range()) {
    StagedNode &stage = staged[node_i];
    MutableSpan<float3> staged_values = stage.staged_values();
    const Span<float3> incoming_values = stage.raw_direct ?
        undo_data.raw_node(node_i)->sculpt_layer_disps.as_span() :
        staged_values.as_span();
    for (const int grid_i : stage.grids.index_range()) {
      const int g = stage.grids[grid_i];
      MDisps &live = layer.disps[g];
      if (undo_data.layer_grid_presence[node_i][grid_i] == 0) {
        /* Detach, not free: a failed refresh may need this exact page back. */
        std::swap(live.disps, stage.retired[grid_i]);
      }
      if (stage.missing[grid_i]) {
        live.disps = stage.missing[grid_i];
        stage.missing[grid_i] = nullptr;
      }
      const int64_t offset = stage.incoming_offsets[grid_i];
      if (refresh_object) { stage.published[grid_i] = live.disps; }
      /* A captured absent page needs no write. Its outgoing allocation and
       * redo bytes are retained independently for reversal. */
      if (!live.disps) { continue; }
      if (!stage.raw_direct && refresh_object && !stage.originally_sparse[grid_i].test()) {
        /* Retain the exact pre-exchange live values in the existing stage. */
        for (int j = 0; j < area; ++j) {
          for (int axis = 0; axis < 3; ++axis) {
            std::swap(live.disps[j][axis], staged_values[offset + j][axis]);
          }
        }
      }
      else {
        std::memcpy(live.disps, incoming_values.data() + offset, size_t(area) * sizeof(float[3]));
      }
    }
    std::swap(undo_data.layer_grid_presence[node_i], stage.redo_presence);
    if (Node *raw = undo_data.raw_node(node_i)) {
      const size_t old_size = raw->sculpt_layer_disps.as_span().size_in_bytes();
      const size_t new_size = stage.raw_redo.as_span().size_in_bytes();
      std::swap(raw->sculpt_layer_disps, stage.raw_redo);
      undo_data.account_recompressed_size(old_size, new_size);
    }
    else {
      const size_t old_size = undo_data.compressed_layer_disps[node_i].as_span().size_in_bytes();
      const size_t new_size = stage.compressed_redo.as_span().size_in_bytes();
      std::swap(undo_data.compressed_layer_disps[node_i], stage.compressed_redo);
      undo_data.account_recompressed_size(old_size, new_size);
    }
  }
  if (alloc_trace && std::strcmp(alloc_trace, "1") == 0) {
    size_t retired = 0, old_encoded = 0, old_raw = 0;
    for (const StagedNode &stage : staged) {
      for (const auto *page : stage.retired) {
        if (page) { retired = undo_memory_add(retired, MEM_allocN_len(page)); }
      }
      old_encoded = undo_memory_add(old_encoded, stage.compressed_redo.as_span().size_in_bytes());
      old_raw = undo_memory_add(old_raw, stage.raw_redo.as_span().size_in_bytes());
    }
    std::printf("[M05_ALLOC] phase=exchanged retired=%zu old_encoded=%zu old_raw=%zu\n",
                retired, old_encoded, old_raw);
    std::fflush(stdout);
  }
  const auto trace_presence = [&]() {
    const char *trace = std::getenv("BLENDER_LAYER_RESP_TRACE");
    if (!trace || !trace[0] || trace[0] == '0') { return; }
    int64_t retained_sparse = 0, retained_allocated = 0, allocated = 0, detached = 0;
    int64_t raw_nodes = 0, direct_raw_nodes = 0, direct_decode_nodes = 0;
    for (const int node_i : staged.index_range()) {
      raw_nodes += undo_data.raw_node(node_i) != nullptr;
      const StagedNode &stage = staged[node_i];
      direct_raw_nodes += stage.raw_direct;
      direct_decode_nodes += stage.decode_direct;
      /* After the exchange, stage owns the incoming presence witness and
       * Undo owns the outgoing one. */
      for (const int j : stage.grids.index_range()) {
        const bool before = undo_data.layer_grid_presence[node_i][j] != 0;
        const bool after = stage.redo_presence[j] != 0;
        if (before && after) { ++retained_allocated; }
        else if (!before && !after) { ++retained_sparse; }
        else if (after) { ++allocated; }
        else { ++detached; }
      }
    }
    std::printf("[LAYER_UNDO_PRESENCE] result=COMMITTED sparse=%lld allocated_kept=%lld "
                "allocated_new=%lld detached=%lld raw_nodes=%lld nodes=%lld refresh=%d "
                "direct_raw_nodes=%lld direct_decode_nodes=%lld\n",
                static_cast<long long>(retained_sparse),
                static_cast<long long>(retained_allocated),
                static_cast<long long>(allocated),
                static_cast<long long>(detached),
                static_cast<long long>(raw_nodes),
                static_cast<long long>(staged.size()), int(refresh_object != nullptr),
                static_cast<long long>(direct_raw_nodes),
                static_cast<long long>(direct_decode_nodes));
    std::fflush(stdout);
  };
  if (!refresh_object) {
    bke::multires_layers::weight_hot_delta_cache_invalidate(&layer);
    trace_presence();
    return true;
  }
  /* Refresh must use the newly exchanged persistent payload. Keep both
   * original samples and original encoded Undo bytes until it succeeds. */
  bool refreshed = false;
  try {
    bke::multires_layers::weight_hot_delta_cache_invalidate(&layer);
    const char *fault = std::getenv("BLENDER_SCULPT_UNDO_REJECT_LAYER_REFRESH");
    const bool reject_refresh = fault && fault[0] == '1' && fault[1] == '\0';
    refreshed = !reject_refresh && multires_refresh_sculpt_ccg(refresh_object, refresh_modifier);
  }
  catch (const std::bad_alloc &) {
  }
  catch (const std::length_error &) {
  }
  /* Resolve membership without dereferencing a stale modifier or layer.
   * The original payload may only be restored to the same live owner. */
  bool binding_valid = false;
  for (ModifierData &md : refresh_object->modifiers) {
    if (&md != reinterpret_cast<ModifierData *>(refresh_modifier) ||
        md.type != eModifierType_Multires) { continue; }
    for (MultiresSculptLayer &candidate : reinterpret_cast<MultiresModifierData &>(md).sculpt_layers) {
      if (&candidate == &layer && !candidate.high_owner_runtime &&
          candidate.disps == bound_directory && candidate.level == bound_level &&
          candidate.grids_num == bound_grids &&
          MEM_allocN_len(candidate.disps) / sizeof(MDisps) >= size_t(bound_grids)) {
        binding_valid = true;
        break;
      }
    }
    break;
  }
  if (binding_valid) {
    for (const StagedNode &stage : staged) {
      for (const int j : stage.grids.index_range()) {
        const MDisps &live = bound_directory[stage.grids[j]];
        if (live.disps != stage.published[j] || live.level != bound_level ||
            live.totdisp != area ||
            (live.disps && MEM_allocN_len(live.disps) / sizeof(float[3]) < size_t(area))) {
          binding_valid = false;
        }
      }
    }
  }
  if (page_audit && refresh_object && binding_valid) {
    size_t transferred_sparse_allocations = 0;
    for (const StagedNode &stage : staged) {
      for (const int j : stage.grids.index_range()) {
        if (stage.originally_sparse[j].test() && stage.published[j] != nullptr &&
            stage.missing[j] == nullptr) {
          ++transferred_sparse_allocations;
        }
      }
    }
    std::fprintf(stderr,
                 "[LAYER_UNDO_SPARSE_TRANSFER] allocated=%zu transferred=%zu "
                 "count_consistent=%d reader_lifetime_verified=0\n",
                 staged_sparse_allocations, transferred_sparse_allocations,
                 int(staged_sparse_allocations == transferred_sparse_allocations));
  }
  /* F1E3E4D3a: transaction-local page identity receipt. Compare the
   * captured directory slots against the staged published page identities
   * while both the staging arrays and original binding are still live.
   * Do not dereference retired pages or retain addresses beyond this scope.
   * Identity is not allocation-generation/lifetime provenance. */
  const char *receipt_audit = std::getenv("BLENDER_MULTIRES_MEMFILE_HIGH_AUDIT");
  if (receipt_audit && receipt_audit[0] == '1' && receipt_audit[1] == '\0') {
    size_t slots = 0, matched = 0, mismatched = 0, retired_pages = 0;
    size_t original_identity_matched = 0, original_identity_mismatched = 0;
    size_t receipt_index = 0;
    if (binding_valid) {
      for (const StagedNode &stage : staged) {
        for (const int j : stage.grids.index_range()) {
          ++slots;
          const bool same = bound_directory[stage.grids[j]].disps == stage.published[j];
          matched += same;
          mismatched += !same;
          retired_pages += stage.retired[j] != nullptr;
          /* Compare the captured original against the actual post-exchange
           * custody: detached pages are held in retired; pages that remain
           * bound are held in the live directory. Do not compare against
           * expected_pages, which is an unchanged staging snapshot. */
          const bool original_detached = stage.retired[j] != nullptr;
          const float (*original_custodian)[3] = stage.originally_sparse[j].test() ?
              nullptr : (original_detached ? stage.retired[j] :
                         bound_directory[stage.grids[j]].disps);
          const bool original_same = receipt_index < page_prepublication.size() &&
                                     page_prepublication[receipt_index] == original_custodian;
          original_identity_matched += original_same;
          original_identity_mismatched += !original_same;
          ++receipt_index;
        }
      }
    }
    /* A receipt is complete only if every captured original has a matching
     * post-publication custodian. This does not certify allocator lifetime. */
    const bool custody_complete = binding_valid &&
                                  receipt_index == page_prepublication.size() &&
                                  original_identity_mismatched == 0 &&
                                  mismatched == 0;
    std::fprintf(stderr,
                 "[LAYER_UNDO_PAGE_RECEIPT] custody_complete=%d binding_valid=%d slots=%zu matched=%zu "
                 "mismatched=%zu retired=%zu original_matched=%zu original_mismatched=%zu "
                 "lifetime_verified=0 "
                 "generation_verified=0 quarantine_clear=0\n",
                 int(custody_complete), int(binding_valid), slots, matched, mismatched,
                 retired_pages, original_identity_matched, original_identity_mismatched);
  }
  if (!binding_valid) {
    if (recovery_failed) { *recovery_failed = true; }
    std::fprintf(stderr, "[LAYER_UNDO_RECOVERY] binding_changed=1\n");
    DEG_id_tag_update(&refresh_object->id, ID_RECALC_GEOMETRY);
    return false;
  }
  if (refreshed) {
    trace_presence();
    return true;
  }
  /* No new allocation, decode, or recompression in the payload rollback.
   * Restore absent sparse grids as absent, not as materialized zeros. */
  for (const int node_i : staged.index_range()) {
    StagedNode &stage = staged[node_i];
    for (const int j : stage.grids.index_range()) {
      MDisps &live = bound_directory[stage.grids[j]];
      if (stage.retired[j]) {
        /* Original allocated page was detached, not overwritten. */
        std::swap(live.disps, stage.retired[j]);
      }
      else if (stage.originally_sparse[j].test()) {
        std::swap(live.disps, stage.missing[j]);
      }
      else if (stage.raw_direct) {
        /* Raw Undo now owns the exact outgoing values, captured before
         * publication. Its packed offsets are independent of the incoming
         * sparse layout. Recover before exchanging the two raw arrays back. */
        const Node *raw = undo_data.raw_node(node_i);
        const int64_t offset = stage.outgoing_offsets[j];
        BLI_assert(raw && offset >= 0 && offset + area <= raw->sculpt_layer_disps.size());
        std::memcpy(live.disps, raw->sculpt_layer_disps.data() + offset, size_t(area) * sizeof(float[3]));
      }
      else {
        const int64_t offset = stage.incoming_offsets[j];
        std::memcpy(live.disps, stage.staged_values().data() + offset, size_t(area) * sizeof(float[3]));
      }
    }
    std::swap(undo_data.layer_grid_presence[node_i], stage.redo_presence);
    if (Node *raw = undo_data.raw_node(node_i)) {
      const size_t old_size = raw->sculpt_layer_disps.as_span().size_in_bytes();
      const size_t new_size = stage.raw_redo.as_span().size_in_bytes();
      std::swap(raw->sculpt_layer_disps, stage.raw_redo);
      undo_data.account_recompressed_size(old_size, new_size);
    }
    else {
      const size_t old_size = undo_data.compressed_layer_disps[node_i].as_span().size_in_bytes();
      const size_t new_size = stage.compressed_redo.as_span().size_in_bytes();
      std::swap(undo_data.compressed_layer_disps[node_i], stage.compressed_redo);
      undo_data.account_recompressed_size(old_size, new_size);
    }
  }
  /* F1E3E4D3e: verify rollback custody before stage destruction frees
   * detached incoming pages. Compare identities only, never retired bytes.
   * This receipt cannot prove allocation lifetime or evaluator recovery. */
  if (page_audit && refresh_object) {
    size_t restored = 0, missing_originals = 0, incoming_retained = 0;
    size_t receipt_index = 0;
    for (const StagedNode &stage : staged) {
      for (const int j : stage.grids.index_range()) {
        const float (*live_page)[3] = bound_directory[stage.grids[j]].disps;
        const bool same = receipt_index < page_prepublication.size() &&
                          page_prepublication[receipt_index] == live_page;
        restored += same;
        missing_originals += !same;
        incoming_retained += stage.retired[j] != nullptr;
        ++receipt_index;
      }
    }
    const bool rollback_custody_complete =
        receipt_index == page_prepublication.size() && missing_originals == 0;
    /* A failed rollback custody check must not be reported as a merely
     * rejected refresh. Escalate to sticky quarantine through the existing
     * recovery_failed signal; never clear quarantine from this diagnostic. */
    if (!rollback_custody_complete && recovery_failed) {
      *recovery_failed = true;
    }
    std::fprintf(stderr,
                 "[LAYER_UNDO_ROLLBACK_CUSTODY] complete=%d restored=%zu "
                 "missing_originals=%zu detached_incoming_to_free=%zu "
                 "lifetime_verified=0 geometry_verified=0 quarantine_clear=0\n",
                 int(rollback_custody_complete), restored, missing_originals, incoming_retained);
  }
  bke::multires_layers::weight_hot_delta_cache_invalidate(&layer);
  /* The failed in-place evaluation may have changed the display or attached
   * evaluator. Request reevaluation, do not claim the CCG was rolled back. */
  DEG_id_tag_update(&refresh_object->id, ID_RECALC_GEOMETRY);
  std::fprintf(stderr, "[LAYER_UNDO_RECOVERY] payload_restored=1 display_rebuild_required=1\n");
  return false;
}
catch (const std::bad_alloc &)
{
  return false;
}
catch (const std::length_error &)
{
  return false;
}

static bool sculpt_layer_undo_persistent_frame_matches(const MultiresModifierData &mmd,
                                                       const StepData &step_data)
{
  if (mmd.sculptlvl != step_data.layer_frame_level ||
      mmd.sculpt_layer_active != step_data.layer_frame_active ||
      mmd.totlvl != step_data.layer_frame_top_level ||
      mmd.sculpt_layers.count() != step_data.layer_frame.size() ||
      !undo_layer_stack_identity_valid(mmd))
  {
    return false;
  }

  int i = 0;
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    const SculptLayerUndoFrameItem &saved = step_data.layer_frame[i++];
    if (!undo_layer_matches(layer, saved.uid, saved.name) || saved.strength != layer.strength ||
        saved.visible != ((layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0))
    {
      return false;
    }
  }
  return true;
}

static SculptLayerPersistentRestoreResult sculpt_layer_undo_persistent_restore(
    bContext *C, Depsgraph *depsgraph, Object &object, StepData &step_data)
{
  /* H11: refuse before a lower-level deferred swap or legacy persistent exchange.
   * Do not promote a read-only attachment and do not enter the fallback path. */
  if (step_data.type == Type::Position && !step_data.layer_frame.is_empty()) {
    for (const ModifierData &md : object.modifiers) {
      if (md.type == eModifierType_Multires && md.name == step_data.layer_frame_modifier) {
        const auto &mmd = reinterpret_cast<const MultiresModifierData &>(md);
        if (!bke::multires_layers::legacy_high_stack_write_allowed(mmd)) {
          step_data.position_restore_rejected = true;
          std::fprintf(stderr, "[LAYER_UNDO_TRANSACTION] rejected=MANAGED_HIGH_STACK\n");
          return SculptLayerPersistentRestoreResult::Refreshed;
        }
        break;
      }
    }
  }
  /* Lower-level CCG Undo does not need (and must not be gated by) a top-level
   * persistent snapshot. Route it before the persistent-only eligibility guard.
   * The unchanged frame is restored by native coordinate exchange, then a normal
   * detail-preserving Commit records that surface exactly once. */
  if (step_data.type == Type::Position && step_data.position_step_storage &&
      !step_data.layer_frame.is_empty() && object.runtime->sculpt_session) {
    SculptSession &ss = *object.runtime->sculpt_session;
    const char *env = std::getenv("BLENDER_SCULPT_LAYER_UNDO_LOWER_NATIVE");
    for (ModifierData &md : object.modifiers) {
      if (md.type != eModifierType_Multires || md.name != step_data.layer_frame_modifier) { continue; }
      const auto &mmd = reinterpret_cast<const MultiresModifierData &>(md);
      if ((!env || env[0] != '0') && ss.subdiv_ccg && !ss.cache && !ss.filter_cache &&
          mmd.sculptlvl > 0 && mmd.sculptlvl < mmd.totlvl &&
          ss.subdiv_ccg->level == mmd.sculptlvl && !ss.subdiv_ccg->dirty.masks &&
          !ss.subdiv_ccg->dirty.hidden &&
          sculpt_layer_undo_persistent_frame_matches(mmd, step_data) &&
          topology_matches(step_data, object)) {
        std::printf("[LAYER_UNDO_V35] mode=LOWER_NATIVE_FRAME level=%d top=%d\n",
                    mmd.sculptlvl, mmd.totlvl);
        return SculptLayerPersistentRestoreResult::DeferredPositionSwap;
      }
      break;
    }
  }
  if ((sculpt_layer_undo_ccg_enabled() && !step_data.layer_l0_persistent &&
       !step_data.layer_detail_persistent) ||
      !sculpt_layer_undo_persistent_enabled() || step_data.type != Type::Position ||
      !step_data.position_step_storage || !step_data.position_step_storage->sculpt_layer_undo ||
      step_data.layer_frame.is_empty() || step_data.layer_frame_active < 0 ||
      step_data.layer_frame_active >= step_data.layer_frame.size())
  {
    return SculptLayerPersistentRestoreResult::NotApplicable;
  }

  MultiresModifierData *mmd = nullptr;
  for (ModifierData &md : object.modifiers) {
    if (md.type == eModifierType_Multires && md.name == step_data.layer_frame_modifier) {
      mmd = reinterpret_cast<MultiresModifierData *>(&md);
      break;
    }
  }
  if (!mmd || mmd->totlvl != step_data.layer_frame_top_level) {
    std::printf("[LAYER_UNDO_V3] mode=FALLBACK reason=MODIFIER_OR_TOP_LEVEL_CHANGED\n");
    return SculptLayerPersistentRestoreResult::NotApplicable;
  }

  const auto &recorded_identity = step_data.layer_frame[step_data.layer_frame_active];
  const std::string &recorded_layer_name = recorded_identity.name;
  const int recorded_layer_uid = recorded_identity.uid;
  MultiresSculptLayer *recorded_layer = undo_layer_stack_identity_valid(*mmd) ?
      undo_find_layer(*mmd, recorded_layer_uid, recorded_layer_name) : nullptr;
  if (!recorded_layer || recorded_layer->level != mmd->totlvl ||
      !object.runtime->sculpt_session || !object.runtime->sculpt_session->subdiv_ccg)
  {
    std::printf("[LAYER_UNDO_V3] mode=FALLBACK reason=LAYER_OR_SESSION_CHANGED\n");
    return SculptLayerPersistentRestoreResult::NotApplicable;
  }

  const bool same_position_frame =
      sculpt_layer_undo_persistent_frame_matches(*mmd, step_data) &&
      topology_matches(step_data, object);

  /* SCULPT_LAYER_UNDO_LOWER_NATIVE_V34
   * Lower-level commit uses a global, detail-preserving reshape. A per-node
   * top-level payload snapshot cannot undo every grid that this reshape may
   * modify. When the composition/layout is identical, native compressed CCG
   * position exchange is sufficient. Keep it pending, just like a stroke;
   * a later normal flush persists the restored surface in the active layer.
   * Both Undo and Redo use this path. Do not exchange persistent payloads,
   * re-evaluate the CCG, or report it as already synchronized here. */
  const char *lower_native_env = std::getenv("BLENDER_SCULPT_LAYER_UNDO_LOWER_NATIVE");
  const SculptSession &live_ss = *object.runtime->sculpt_session;
  if (same_position_frame && mmd->sculptlvl > 0 && mmd->sculptlvl < mmd->totlvl &&
      live_ss.subdiv_ccg->level == mmd->sculptlvl && !live_ss.cache &&
      !live_ss.filter_cache && !live_ss.subdiv_ccg->dirty.hidden &&
      !live_ss.subdiv_ccg->dirty.masks &&
      (!lower_native_env || lower_native_env[0] != '0'))
  {
    std::printf("[LAYER_UNDO_V34] mode=LOWER_NATIVE_PENDING level=%d top=%d strength=%.6f\n",
                mmd->sculptlvl, mmd->totlvl, recorded_layer->strength);
    return SculptLayerPersistentRestoreResult::DeferredPositionSwap;
  }

  const auto reject = [&](const char *reason) {
    step_data.position_restore_rejected = true;
    std::fprintf(stderr, "[LAYER_UNDO_TRANSACTION] rejected=%s\n", reason);
    return SculptLayerPersistentRestoreResult::Refreshed; /* handled, no fallback */
  };
  const char *entry_audit_env = std::getenv("BLENDER_SCULPT_REDO_ENTRY_AUDIT_V01");
  const auto audit_entry = [&](const char *phase) {
    if (!entry_audit_env || std::strcmp(entry_audit_env, "1") != 0) {
      return;
    }
    const SculptSession *session = object.runtime->sculpt_session;
    const SubdivCCG *view = session ? session->subdiv_ccg : nullptr;
    if (!view || view->grid_area <= 0 ||
        view->positions.size() != int64_t(view->grids_num) * view->grid_area) {
      std::printf("[REDO_ENTRY_AUDIT] phase=%s invalid=1\n", phase);
      return;
    }
    for (const int g : {9038, 22977}) {
      if (g >= view->grids_num) {
        continue;
      }
      const Mesh &coarse = *id_cast<Mesh *>(object.data);
      const auto corners = coarse.corner_verts();
      const auto edges = coarse.corner_edges();
      if (g < corners.size() && g < edges.size() &&
          g < view->grid_to_face_map.size()) {
        const int face = view->grid_to_face_map[g];
        if (face >= 0 && face < coarse.faces().size() && face < view->faces.size()) {
          const IndexRange range = coarse.faces()[face];
          const IndexRange ccg_range = view->faces[face];
          if (range.contains(g) && ccg_range.start() == range.start() &&
              ccg_range.size() == range.size()) {
            const int local = g - range.start();
            const int prev = range.start() + (local + range.size() - 1) % range.size();
            std::printf("[REDO_GRID_TOPOLOGY] phase=%s grid=%d face=%d corner=%d vertex=%d edge_next=%d edge_prev=%d face_size=%d\n",
                        phase, g, face, local, corners[g], edges[g], edges[prev],
                        int(range.size()));
          }
          else {
            std::printf("[REDO_GRID_TOPOLOGY] phase=%s grid=%d invalid=1\n", phase, g);
          }
        }
        else {
          std::printf("[REDO_GRID_TOPOLOGY] phase=%s grid=%d invalid=1\n", phase, g);
        }
      }
      else {
        std::printf("[REDO_GRID_TOPOLOGY] phase=%s grid=%d invalid=1\n", phase, g);
      }
      bke::multires_grid_audit::Fingerprint p;
      for (int j = 0; j < view->grid_area; ++j) {
        const auto &v = view->positions[int64_t(g) * view->grid_area + j];
        p.add(v.x, v.y, v.z);
      }
      std::printf("[REDO_ENTRY_AUDIT] phase=%s grid=%d view=%p level=%d area=%d dirty=%d/%d/%d positions=%llu nonfinite=%llu\n",
                  phase, g, static_cast<const void *>(view), view->level, view->grid_area,
                  int(view->dirty.coords), int(view->dirty.hidden), int(view->dirty.masks),
                  (unsigned long long)p.hash, (unsigned long long)p.nonfinite);
    }
  };
  audit_entry("BEFORE_COMMIT");
  /* The live CCG is the authoritative post-stroke surface until it is flushed. Convert that
   * surface to the active persistent layer exactly once before exchanging persistent undo data. */
  if (!bke::multires_layers::commit(object)) {
    return reject("COMMIT_FAILED");
  }
  audit_entry("AFTER_COMMIT");
  /* A Commit can change runtime bindings. Reacquire the recorded layer. */
  recorded_layer = undo_layer_stack_identity_valid(*mmd) ?
      undo_find_layer(*mmd, recorded_layer_uid, recorded_layer_name) : nullptr;
  if (!recorded_layer || recorded_layer->level != mmd->totlvl) {
    return reject("POST_COMMIT_LAYER_CHANGED");
  }

  const bool paired = same_position_frame && mmd->sculptlvl == mmd->totlvl &&
                      step_data.layer_position_buffers_match_payload;
  if (paired) {
    /* Prepare the exact native position exchange before the persistent layer
     * publishes. No second allocating native Position restore is needed. */
    BKE_sculpt_update_object_for_edit(depsgraph, &object, false);
    audit_entry("AFTER_SCULPT_UPDATE");
    bke::pbvh::Tree &pbvh = bke::object::pbvh_ensure(*depsgraph, object);
    audit_entry("AFTER_PBVH_ENSURE");
    SculptSession *ss = object.runtime->sculpt_session;
    if (!ss || !ss->subdiv_ccg || pbvh.type() != bke::pbvh::Type::Grids ||
        !topology_matches(step_data, object) ||
        !sculpt_layer_undo_persistent_frame_matches(*mmd, step_data)) {
      return reject("PAIRED_FRAME_CHANGED");
    }
    recorded_layer = undo_find_layer(*mmd, recorded_layer_uid, recorded_layer_name);
    if (!recorded_layer || recorded_layer->level != mmd->totlvl) {
      return reject("PAIRED_LAYER_CHANGED");
    }
    SubdivCCG &ccg = *ss->subdiv_ccg;
    PositionUndoStorage &storage = *step_data.position_step_storage;
    GridPositionExchange grid;
    if (!grid.prepare(ccg.positions, BKE_subdiv_ccg_key_top_level(ccg), storage, ccg.grids_num)) {
      return reject("PAIRED_POSITION_STAGE");
    }
    Array<bool> modified_grids(ccg.grids_num, false);
    for (const auto &stage : grid.staged) {
      modified_grids.as_mutable_span().fill_indices(stage.grids.as_span(), true);
    }
    const char *redo_audit_env = std::getenv("BLENDER_SCULPT_REDO_GRID_AUDIT_V01");
    const bool redo_audit = redo_audit_env && std::strcmp(redo_audit_env, "1") == 0;
    const auto audit_grids = [&](const char *phase) {
      if (!redo_audit || ccg.grid_area <= 0 ||
          ccg.positions.size() != int64_t(ccg.grids_num) * ccg.grid_area ||
          ccg.normals.size() != ccg.positions.size()) {
        return;
      }
      bke::multires_grid_audit::Fingerprint p[2], n[2];
      int counts[2] = {};
      for (int g = 0; g < ccg.grids_num; ++g) {
        const int selected = modified_grids[g] ? 1 : 0;
        ++counts[selected];
        for (int j = 0; j < ccg.grid_area; ++j) {
          const int64_t i = int64_t(g) * ccg.grid_area + j;
          const auto &v = ccg.positions[i];
          const auto &w = ccg.normals[i];
          p[selected].add(v.x, v.y, v.z);
          n[selected].add(w.x, w.y, w.z);
        }
      }
      for (int k = 0; k < 2; ++k) {
        std::printf("[REDO_GRID_AUDIT] phase=%s selected=%d grids=%d positions=%llu normals=%llu nonfinite_positions=%llu nonfinite_normals=%llu\n",
                    phase, k, counts[k], (unsigned long long)p[k].hash,
                    (unsigned long long)n[k].hash, (unsigned long long)p[k].nonfinite,
                    (unsigned long long)n[k].nonfinite);
      }
    };
    if (redo_audit) {
      for (int g = 0; g < ccg.grids_num; ++g) {
        if (modified_grids[g]) {
          std::printf("[REDO_GRID_INDEX] grid=%d\n", g);
        }
      }
    }
    audit_entry("BEFORE_SWAP");
    audit_grids("BEFORE_SWAP");
    IndexMaskMemory memory;
    const IndexMask all_nodes = bke::pbvh::all_leaf_nodes(pbvh, memory);
    const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
    const IndexMask changed_nodes = IndexMask::from_predicate(
        all_nodes, memory,
        [&](const int i) { return indices_contain_true(modified_grids, nodes[i].grids()); },
        exec_mode::grain_size(1));
    MutableSpan<float3> restore_positions = ccg.positions_for_untracked_sculpt_write(
        bke::multires_journal::Writer::Unclassified);
    if (!sculpt_layer_undo_persistent_payload_swap(
            *recorded_layer, storage, &grid, restore_positions, modified_grids)) {
      return reject("PAIRED_LAYER_OR_POSITION_STAGE");
    }
    audit_grids("AFTER_SWAP");
    ss->pivot_pos = step_data.pivot_pos;
    ss->pivot_rot = step_data.pivot_rot;
    pbvh.tag_positions_changed(changed_nodes);
    Mesh &mesh = *id_cast<Mesh *>(object.data);
    RegionView3D *rv3d = CTX_wm_region_view3d(C);
    if (ID_REAL_USERS(object.data) > 1 || !BKE_sculptsession_use_pbvh_draw(&object, rv3d) ||
        ss->shapekey_active || ss->deform_modifiers_active) {
      mesh.tag_positions_changed();
      BKE_sculptsession_free_deformMats(ss);
    }
    else {
      mesh.runtime->corner_normals_cache.tag_dirty();
    }
    pbvh.update_bounds(*depsgraph, object);
    bke::pbvh::store_bounds_orig(pbvh);
    DEG_id_tag_update(&object.id, ID_RECALC_SYNC_TO_EVAL);
    WM_main_add_notifier(NC_OBJECT | ND_DRAW, &object);
    audit_grids("AFTER_TAG");
    std::printf("[LAYER_UNDO_V3] mode=CCG_SWAP_CLEAN persistent_synced=1\n");
    return SculptLayerPersistentRestoreResult::Refreshed;
  }

  /* F1E3E4B2: representation witness for both compressed and retained raw
   * nodes. This is diagnostic only: a matching hash cannot release quarantine. */
  const auto fingerprint = [](PositionUndoStorage &storage, uint64_t &result) {
    try {
      storage.ensure_compression_complete();
      if (storage.nodes_to_compress.size() != storage.compressed_indices.size() ||
          storage.nodes_to_compress.size() != storage.compressed_positions.size() ||
          storage.nodes_to_compress.size() != storage.compressed_layer_disps.size() ||
          storage.nodes_to_compress.size() != storage.layer_grid_presence.size() ||
          storage.nodes_to_compress.size() != storage.node_extents.size()) {
        return false;
      }
      uint64_t hash = 14695981039346656037ULL;
      const auto mix_bytes = [&](const void *data, const size_t count) {
        const auto *bytes = static_cast<const unsigned char *>(data);
        for (size_t i = 0; i < count; ++i) {
          hash = (hash ^ bytes[i]) * 1099511628211ULL;
        }
      };
      const auto mix_span = [&](const auto values) {
        const uint64_t count = values.size();
        mix_bytes(&count, sizeof(count));
        mix_bytes(values.data(), values.size_in_bytes());
      };
      for (const int i : storage.nodes_to_compress.index_range()) {
        const Node *raw = storage.raw_node(i);
        const uint8_t representation = raw ? 1 : 0;
        mix_bytes(&representation, sizeof(representation));
        if (raw) {
          const Span<int> indices = storage.multires_undo ? raw->grids.as_span() :
                                                            raw->vert_indices.as_span();
          const Span<float3> positions = raw->orig_position.is_empty() ?
                                             raw->position.as_span() :
                                             raw->orig_position.as_span();
          if (indices.size() != storage.node_extents[i].indices ||
              positions.size() != storage.node_extents[i].positions) {
            return false;
          }
          mix_span(indices);
          mix_span(positions);
          mix_span(raw->sculpt_layer_disps.as_span());
        }
        else {
          mix_span(storage.compressed_indices[i].as_span());
          mix_span(storage.compressed_positions[i].as_span());
          mix_span(storage.compressed_layer_disps[i].as_span());
        }
        mix_span(storage.layer_grid_presence[i].as_span());
      }
      result = hash;
      return true;
    }
    catch (...) {
      /* A failed optional diagnostic must not unwind an uncertain Undo decode. */
      return false;
    }
  };
  const char *recovery_audit = std::getenv("BLENDER_MULTIRES_MEMFILE_HIGH_AUDIT");
  uint64_t before_payload = 0;
  const bool before_valid = recovery_audit && std::strcmp(recovery_audit, "1") == 0 &&
      fingerprint(*step_data.position_step_storage, before_payload);
  /* F1E3E4D2c: independent live HIGH byte witness. This is intentionally
   * separate from the Undo representation hash and never grants recovery.
   * Only inspect a validated bound directory; sparse grids contribute a tag. */
  const auto live_high_witness = [&]() -> std::pair<bool, uint64_t> {
    try {
      if (!mmd || object.type != OB_MESH || !object.data ||
          !bke::multires_layers::legacy_high_stack_write_allowed(*mmd)) {
        return {false, 0};
      }
      const Mesh &mesh = *id_cast<const Mesh *>(object.data);
      const auto inventory = bke::multires_layers::inspect_storage(*mmd, mesh, true);
      if (inventory.rejected ||
          inventory.binding != bke::multires_owner::Binding::Matched) {
        return {false, 0};
      }
      uint64_t hash = 14695981039346656037ULL;
      const auto mix = [&](const void *ptr, const size_t bytes) {
        const auto *data = static_cast<const unsigned char *>(ptr);
        for (size_t i = 0; i < bytes; ++i) {
          hash = (hash ^ data[i]) * 1099511628211ULL;
        }
      };
      for (const MultiresSculptLayer &candidate : mmd->sculpt_layers) {
        mix(&candidate.level, sizeof(candidate.level));
        mix(&candidate.grids_num, sizeof(candidate.grids_num));
        if (candidate.grids_num < 0) return {false, 0};
        const bool directory_present = candidate.disps != nullptr;
        mix(&directory_present, sizeof(directory_present));
        if (!directory_present) continue;
        if (MEM_allocN_len(candidate.disps) / sizeof(MDisps) <
            size_t(candidate.grids_num)) return {false, 0};
        const int side = bke::subdiv::grid_size_from_level(candidate.level);
        const int64_t area = int64_t(side) * side;
        if (side < 2 || area <= 0) return {false, 0};
        for (int grid = 0; grid < candidate.grids_num; ++grid) {
          const MDisps &descriptor = candidate.disps[grid];
          if (descriptor.level != candidate.level || descriptor.totdisp != area) {
            return {false, 0};
          }
          const bool present = descriptor.disps != nullptr;
          mix(&present, sizeof(present));
          if (!present) continue;
          if (MEM_allocN_len(descriptor.disps) / sizeof(float[3]) <
              size_t(area)) return {false, 0};
          mix(descriptor.disps, size_t(area) * sizeof(float[3]));
        }
      }
      return {true, hash};
    }
    catch (...) {
      return {false, 0};
    }
  };
  const auto live_before = before_valid ? live_high_witness() :
                                         std::pair<bool, uint64_t>{false, 0};
  /* Changed frame: retain the transaction through the display refresh. */
  bool recovery_failed = false;
  if (!sculpt_layer_undo_persistent_payload_swap(
          *recorded_layer, *step_data.position_step_storage, nullptr, {}, {},
          &object, mmd, &recovery_failed)) {
    if (recovery_failed) {
      step_data.position_recovery_quarantined = true;
      /* F1E3E4C1: history-local diagnostic correlation. The MemFile step is
       * inspected only while its UndoStack is live; no pointer is retained in
       * StepData or across Main reconstruction. Names are labels, not identity. */
      if (const UndoStack *history = ED_undo_stack_get()) {
        const UndoStep *checkpoint = history->step_active_memfile;
        int64_t ordinal = 0;
        int64_t checkpoint_ordinal = -1;
        int64_t active_ordinal = -1;
        bool checkpoint_linked = false;
        bool active_linked = false;
        for (const UndoStep *entry = static_cast<const UndoStep *>(history->steps.first);
             entry; entry = entry->next, ++ordinal)
        {
          if (entry == checkpoint && entry->type == BKE_UNDOSYS_TYPE_MEMFILE) {
            checkpoint_ordinal = ordinal;
            checkpoint_linked = true;
          }
          if (entry == history->step_active) {
            active_ordinal = ordinal;
            active_linked = true;
          }
        }
        /* C2: validate live step identity by membership and pointer equality,
         * never by an ordinal or display name. No pointer survives this scope.
         * This does not read MemFile-private fingerprint/verification state. */
        const bool history_pair_valid = checkpoint_linked && active_linked &&
                                        checkpoint_ordinal <= active_ordinal;
        MemFileHighDiagnostic memfile_witness{};
        const bool checkpoint_readable = history_pair_valid &&
            ED_memfile_high_diagnostic(checkpoint, memfile_witness);
        /* This reference fingerprints the serialized HIGH state, whereas
         * before_payload fingerprints the Undo representation. Their hash
         * values are NOT interchangeable and must never be compared. */
        std::fprintf(stderr,
                     "[LAYER_UNDO_MEMFILE_CORRELATION] checkpoint_linked=%d "
                     "checkpoint_ordinal=%lld checkpoint_name=%s "
                     "active_linked=%d active_ordinal=%lld history_pair_valid=%d "
                     "checkpoint_readable=%d high_reference_valid=%d "
                     "high_decode_verified=%d undo_representation_valid=%d "
                     "fingerprint_correlated=0 quarantine_clear=0 geometry_verified=0\n",
                     int(checkpoint_linked),
                     static_cast<long long>(checkpoint_ordinal),
                     checkpoint_linked ? checkpoint->name : "<none>",
                     int(active_linked),
                     static_cast<long long>(active_ordinal),
                     int(history_pair_valid),
                     int(checkpoint_readable),
                     int(checkpoint_readable && memfile_witness.reference_valid),
                     int(checkpoint_readable && memfile_witness.decode_verified),
                     int(before_valid));
      }
      /* F1E3E4D1: conservative recovery eligibility census. An unchanged
       * representation is not proof of geometry, ownership or history. */
      uint64_t after_payload = 0;
      const bool representation_comparable = before_valid &&
          fingerprint(*step_data.position_step_storage, after_payload);
      const bool representation_unchanged = representation_comparable &&
                                            before_payload == after_payload;
      /* D2: inspect current storage without dereferencing any retired page.
       * This is a structural observation, not an ownership-lifetime proof. */
      bool ownership_structure_valid = false;
      if (before_valid) try {
        if (object.type == OB_MESH && object.data && mmd) {
          const Mesh &mesh = *id_cast<const Mesh *>(object.data);
          const auto inventory = bke::multires_layers::inspect_storage(*mmd, mesh, true);
          ownership_structure_valid = !inventory.rejected &&
              inventory.binding == bke::multires_owner::Binding::Matched &&
              bke::multires_layers::legacy_high_stack_write_allowed(*mmd);
        }
      }
      catch (...) {
        ownership_structure_valid = false;
      }
      /* D2b: census only live directory entries. Do not dereference retired
       * pages or infer allocation lifetime from unique pointer addresses. */
      bool live_page_census_valid = false;
      if (before_valid) {
      live_page_census_valid = ownership_structure_valid;
      size_t live_page_count = 0;
      size_t live_page_aliases = 0;
      try {
        std::vector<const void *> live_pages;
        if (live_page_census_valid) {
          for (const MultiresSculptLayer &candidate : mmd->sculpt_layers) {
            if (candidate.grids_num < 0 ||
                (candidate.disps &&
                 MEM_allocN_len(candidate.disps) / sizeof(MDisps) <
                     size_t(candidate.grids_num))) {
              live_page_census_valid = false;
              break;
            }
            if (!candidate.disps) {
              continue;
            }
            const int side = bke::subdiv::grid_size_from_level(candidate.level);
            const int64_t area = int64_t(side) * side;
            if (side < 2 || area <= 0) {
              live_page_census_valid = false;
              break;
            }
            for (int grid = 0; grid < candidate.grids_num; ++grid) {
              const MDisps &descriptor = candidate.disps[grid];
              if (descriptor.level != candidate.level || descriptor.totdisp != area) {
                live_page_census_valid = false;
                break;
              }
              if (descriptor.disps) {
                if (MEM_allocN_len(descriptor.disps) / sizeof(float[3]) < size_t(area)) {
                  live_page_census_valid = false;
                  break;
                }
                live_pages.push_back(descriptor.disps);
              }
            }
            if (!live_page_census_valid) {
              break;
            }
          }
        }
        if (live_page_census_valid) {
          std::sort(live_pages.begin(), live_pages.end(), std::less<const void *>{});
          live_page_count = live_pages.size();
          for (size_t i = 1; i < live_pages.size(); ++i) {
            live_page_aliases += live_pages[i] == live_pages[i - 1];
          }
          live_page_census_valid = live_page_aliases == 0;
        }
      }
      catch (...) {
        live_page_census_valid = false;
      }
      std::fprintf(stderr,
                   "[LAYER_UNDO_HIGH_PAGE_CENSUS] valid=%d pages=%zu aliases=%zu "
                   "lifetime_verified=0 provenance_verified=0\n",
                   int(live_page_census_valid), live_page_count, live_page_aliases);
      }
      const auto live_after = before_valid ? live_high_witness() :
                                            std::pair<bool, uint64_t>{false, 0};
      const bool live_comparable = live_before.first && live_after.first;
      const bool live_unchanged = live_comparable &&
                                  live_before.second == live_after.second;
      std::fprintf(stderr,
                   "[LAYER_UNDO_LIVE_HIGH_WITNESS] comparable=%d unchanged=%d "
                   "geometry_equivalent=0 quarantine_clear=0\n",
                   int(live_comparable), int(live_unchanged));
      const bool geometry_equivalent = false; /* Independent native comparison pending. */
      const bool ownership_verified = false; /* Lifetime/provenance receipt pending. */
      const bool history_reconciled = false; /* Atomic history rollback receipt pending. */
      const bool recovery_eligible = representation_unchanged && geometry_equivalent &&
                                     ownership_verified && history_reconciled;
      std::fprintf(stderr,
                   "[LAYER_UNDO_RECOVERY_GATE] representation_comparable=%d "
                   "representation_unchanged=%d geometry_equivalent=%d "
                   "ownership_structure_valid=%d ownership_verified=%d history_reconciled=%d "
                   "eligible=%d quarantine_clear=0\n",
                   int(representation_comparable), int(representation_unchanged),
                   int(geometry_equivalent), int(ownership_structure_valid), int(ownership_verified),
                   int(history_reconciled), int(recovery_eligible));
      if (before_valid) {
        std::fprintf(stderr,
                     "[LAYER_UNDO_PAYLOAD_WITNESS] comparable=%d unchanged=%d quarantine_clear=0\\n",
                     int(representation_comparable), int(representation_unchanged));
      }
    }
    return reject(recovery_failed ? "LAYER_RECOVERY_FAILED" : "LAYER_STAGE_OR_REFRESH_REJECTED");
  }

  SculptSession &ss = *object.runtime->sculpt_session;
  ss.pivot_pos = step_data.pivot_pos;
  ss.pivot_rot = step_data.pivot_rot;
  DEG_id_tag_update(&object.id, ID_RECALC_SYNC_TO_EVAL);
  WM_main_add_notifier(NC_OBJECT | ND_DRAW, &object);
  std::printf(
      "[LAYER_UNDO_V3] mode=PERSISTENT_REFRESH recorded_level=%d display_level=%d strength=%.6f\n",
      step_data.layer_frame_level,
      mmd->sculptlvl,
      recorded_layer->strength);
  step_data.layer_position_buffers_match_payload = false;
  return SculptLayerPersistentRestoreResult::Refreshed;
}


/* Grid undo positions are expressed in the composition at stroke time.
 * Convert back to persistent layer deltas in that same composition, then
 * display the result using the current weights. Undo/redo both exchange
 * coordinates in the saved frame, so changing strength cannot amplify them.
 * This intentionally leaves property undo to its own undo steps. */
static bool sculpt_layer_undo_frame_restore(bContext *C,
                                           Depsgraph *depsgraph,
                                           Object &object,
                                           StepData &step_data)
{
  /* This function is reached only when persistent restore did not handle the step.
   * Native coordinates are still tied to their captured composition, regardless of why
   * persistent restore declined (pending capture, invalid payload, or failed commit). */
  const bool coordinate_frame_fallback = sculpt_layer_undo_ccg_enabled() ||
                                         sculpt_layer_undo_persistent_enabled();
  if ((!sculpt_layer_undo_frame_enabled() && !step_data.native_multires_base_undo &&
       !coordinate_frame_fallback) ||
      step_data.type != Type::Position ||
      step_data.layer_frame.is_empty())
  {
    return false;
  }
  const auto reject = [&](const char *reason) {
    step_data.position_restore_rejected = true;
    std::printf("[LAYER_UNDO_FRAME] mode=SKIP reason=%s\n", reason);
    return true; /* Do not fall through to coordinate undo in an incompatible frame. */
  };
  MultiresModifierData *mmd = nullptr;
  for (ModifierData &md : object.modifiers) {
    if (md.type == eModifierType_Multires && md.name == step_data.layer_frame_modifier) {
      mmd = reinterpret_cast<MultiresModifierData *>(&md);
      break;
    }
  }
  if (!mmd || !undo_layer_stack_identity_valid(*mmd) ||
      mmd->sculpt_layers.count() != step_data.layer_frame.size() ||
      mmd->totlvl != step_data.layer_frame_top_level || !step_data.position_step_storage ||
      step_data.layer_frame_active < 0 ||
      step_data.layer_frame_active >= step_data.layer_frame.size())
  {
    return reject("STACK_MISMATCH");
  }

  /* SCULPT_LAYER_UNDO_CROSS_LEVEL_V2
   *
   * Position undo is stored in the CCG layout used by the stroke. A later
   * Sculpt Levels change can therefore not swap those coordinates directly
   * into the current CCG. The level setter commits pending layer edits before
   * changing level (see rna_MultiresModifier_sculpt_levels_set), so it is safe
   * to temporarily rebuild the live CCG at the recorded level, perform the
   * normal swap+commit there, then return to the user's display level.
   *
   * This path is intentionally only used for cross-level undo/redo. Same-level
   * strokes keep the cheap STANDARD_SWAP path and never pay for a rebuild. */
  const int display_level = mmd->sculptlvl;
  const bool cross_level = display_level != step_data.layer_frame_level;
  const auto rebuild_level = [&](const int level) -> bool {
    if (mmd->sculptlvl == level && object.runtime->sculpt_session &&
        object.runtime->sculpt_session->subdiv_ccg &&
        object.runtime->sculpt_session->subdiv_ccg->grids_num == step_data.grids.grids_num &&
        object.runtime->sculpt_session->subdiv_ccg->grid_size == step_data.grids.grid_size)
    {
      return true;
    }
    /* Flush while the old CCG still matches its level, then rebuild at the
     * requested level. Never change sculptlvl before the flush. */
    if (!multires_force_sculpt_rebuild(&object)) {
      return false;
    }
    mmd->sculptlvl = std::clamp(level, 0, int(mmd->totlvl));
    DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);
    BKE_scene_graph_evaluated_ensure(depsgraph, CTX_data_main(C));
    bke::pbvh::Tree &level_pbvh = bke::object::pbvh_ensure(*depsgraph, object);
    SculptSession *level_ss = object.runtime->sculpt_session;
    return level_pbvh.type() == bke::pbvh::Type::Grids && level_ss && level_ss->subdiv_ccg &&
           level_ss->subdiv_ccg->grids_num == step_data.grids.grids_num &&
           level_ss->subdiv_ccg->grid_size == step_data.grids.grid_size;
  };
  const auto restore_display_level = [&]() -> bool {
    if (!cross_level) {
      return true;
    }
    /* The recorded-level swap has already been committed to persistent layer
     * data. Rebuild the user's original level from that payload. */
    if (!multires_force_sculpt_rebuild(&object)) {
      /* Keep the user-visible level selection coherent even if the rebuild
       * itself failed; the geometry tag below lets the normal fallback path
       * rebuild it later. */
      mmd->sculptlvl = std::clamp(display_level, 0, int(mmd->totlvl));
      DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);
      WM_main_add_notifier(NC_OBJECT | ND_DRAW, &object);
      return false;
    }
    mmd->sculptlvl = std::clamp(display_level, 0, int(mmd->totlvl));
    DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);
    BKE_scene_graph_evaluated_ensure(depsgraph, CTX_data_main(C));
    bke::object::pbvh_ensure(*depsgraph, object);
    WM_main_add_notifier(NC_OBJECT | ND_DRAW, &object);
    return true;
  };
  Vector<SculptLayerUndoFrameItem> current;
  int index = 0;
  for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
    const SculptLayerUndoFrameItem &saved = step_data.layer_frame[index++];
    if (!undo_layer_matches(layer, saved.uid, saved.name) || !std::isfinite(saved.strength) ||
        !std::isfinite(layer.strength))
    {
      return reject("LAYER_MISMATCH");
    }
    /* The in-place CCG refresh does not refine a changed L0 base cage. */
    if (layer.base_deltas &&
        (saved.strength != layer.strength ||
         saved.visible != ((layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0)))
    {
      return reject("L0_FRAME_CHANGED");
    }
    current.append({layer.name, layer.strength,
                    (layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0, layer.sculpt_uid});
  }
  const auto &recorded_active = step_data.layer_frame[step_data.layer_frame_active];
  if (!step_data.native_multires_base_undo &&
      (!recorded_active.visible || std::abs(recorded_active.strength) < 1e-6f)) {
    return reject("INVALID_RECORDED_WEIGHT");
  }
  if (cross_level && !rebuild_level(step_data.layer_frame_level)) {
    /* Best effort to leave the object at the level selected by the user. */
    restore_display_level();
    return reject("RECORDED_LEVEL_REBUILD_FAILED");
  }
  const auto reject_runtime = [&](const char *reason) {
    if (cross_level) {
      restore_display_level();
    }
    return reject(reason);
  };
  SculptSession *ss = object.runtime->sculpt_session;
  if (!ss || !ss->subdiv_ccg || ss->cache || ss->filter_cache ||
      ss->subdiv_ccg->grids_num != step_data.grids.grids_num ||
      ss->subdiv_ccg->grid_size != step_data.grids.grid_size)
  {
    /* Runtime/layout failures remain fatal for this frame. Attribute dirtiness
     * is checked separately after the exact native coordinate-swap decision. */
    std::printf("[LAYER_UNDO_SESSION] session=%d ccg=%d cache=%d filter=%d "
                "grids=%d/%d side=%d/%d hidden_dirty=%d masks_dirty=%d\n",
                int(ss != nullptr), int(ss && ss->subdiv_ccg), int(ss && ss->cache),
                int(ss && ss->filter_cache),
                ss && ss->subdiv_ccg ? ss->subdiv_ccg->grids_num : -1,
                step_data.grids.grids_num,
                ss && ss->subdiv_ccg ? ss->subdiv_ccg->grid_size : -1,
                step_data.grids.grid_size,
                int(ss && ss->subdiv_ccg && ss->subdiv_ccg->dirty.hidden),
                int(ss && ss->subdiv_ccg && ss->subdiv_ccg->dirty.masks));
    return reject_runtime("SESSION_MISMATCH");
  }
  /* SCULPT_LAYER_UNDO_FAST_STANDARD_V2
   *
   * The expensive Frame-v1 path commits the live CCG, changes composition,
   * swaps coordinates, commits again, then evaluates the CCG again. That is
   * only required when the composition really changed.
   *
   * When layer order/names, active layer, level, strength and visibility are
   * identical to the frame recorded for this stroke, Blender's native
   * Multires Position undo is already the exact operation we need:
   *
   *   compressed position swap -> PBVH dirty nodes -> pending Multires CCG
   *
   * Do not commit or rebuild here. Keeping the restored CCG dirty is the same
   * model used by a normal sculpt stroke; the next operation that needs
   * persistent layer data will commit it. This is especially important at
   * lower Sculpt Levels, where forcing a layer commit + CCG refresh turns a
   * cheap local undo into a global reshape/evaluation.
   *
   * A/B fallback:
   *   BLENDER_SCULPT_LAYER_UNDO_FAST_STANDARD=0
   */
  const int current_active = mmd->sculpt_layer_active;
  const char *same_frame_env = std::getenv("BLENDER_SCULPT_LAYER_UNDO_SAME_FRAME");
  bool same_frame = !cross_level &&
                    (step_data.native_multires_base_undo || coordinate_frame_fallback ||
                     (same_frame_env && same_frame_env[0] == '1')) &&
                    current_active == step_data.layer_frame_active;
  for (const int i : current.index_range()) {
    same_frame &= current[i].strength == step_data.layer_frame[i].strength &&
                  current[i].visible == step_data.layer_frame[i].visible;
  }

  const char *fast_standard_env = std::getenv("BLENDER_SCULPT_LAYER_UNDO_FAST_STANDARD");
  const bool fast_standard =
      fast_standard_env == nullptr || fast_standard_env[0] == '\0' ||
      fast_standard_env[0] != '0';

  if (same_frame && fast_standard) {
    std::printf(
        "[LAYER_UNDO_V2] mode=STANDARD_SWAP level=%d layers=%d pending_preserved=1 "
        "pending_masks=%d pending_hidden=%d\n",
        mmd->sculptlvl,
        int(current.size()), int(ss->subdiv_ccg->dirty.masks),
        int(ss->subdiv_ccg->dirty.hidden));
    /* Not handled by Frame-v1: deliberately fall through to Blender's native
     * Position undo below. Do not consume the step here. */
    return false;
  }

  /* SCULPT_UNDO_MASK_PENDING_V1: native same-frame Position Undo only
   * exchanges coordinates. Pending mask/hide values are independent and
   * must retain both their buffers and dirty flags. The compositing/refresh
   * path below still requires clean attributes before it can change frames. */
  if (ss->subdiv_ccg->dirty.hidden || ss->subdiv_ccg->dirty.masks) {
    std::printf("[LAYER_UNDO_FRAME] pending_hidden=%d pending_masks=%d\n",
                int(ss->subdiv_ccg->dirty.hidden), int(ss->subdiv_ccg->dirty.masks));
    return reject_runtime("PENDING_MASK_OR_HIDE_FRAME_REFRESH");
  }

  bke::pbvh::Tree &pbvh = bke::object::pbvh_ensure(*depsgraph, object);
  if (pbvh.type() != bke::pbvh::Type::Grids || !bke::multires_layers::commit(object)) {
    return reject_runtime("PREPARE_FAILED");
  }

  /* Legacy Frame-v1 A/B path. After Commit the journal is expected to be
   * clean; preserve its previous SAME_FRAME optimization when the V2 bypass
   * is explicitly disabled. */
  if (same_frame) {
    const SubdivCCG &live_ccg = *object.runtime->sculpt_session->subdiv_ccg;
    std::lock_guard<std::mutex> lock(live_ccg.sculpt_dirty_position_grids_mutex);
    same_frame &= !live_ccg.dirty.coords && !live_ccg.dirty.hidden &&
                  !live_ccg.dirty.masks && live_ccg.sculpt_dirty_position_grids.is_empty();
  }
  const auto set_frame = [&](const Span<SculptLayerUndoFrameItem> frame, const int active) {
    const char *absolute = std::getenv("BLENDER_SCULPT_WEIGHT_ABSOLUTE_V01");
    if (absolute && std::strcmp(absolute, "1") == 0) {
      SculptSession *live = object.runtime->sculpt_session;
      if (live && live->subdiv_ccg) {
        SubdivCCG &view = *live->subdiv_ccg;
        std::lock_guard<std::mutex> lock(view.sculpt_dirty_position_grids_mutex);
        view.sculpt_absolute_composition_changed_locked();
      }
    }
    int i = 0;
    for (MultiresSculptLayer &layer : mmd->sculpt_layers) {
      const SculptLayerUndoFrameItem &item = frame[i++];
      layer.strength = item.strength;
      if (item.visible) {
        layer.flag |= MULTIRES_SCULPT_LAYER_VISIBLE;
      }
      else {
        layer.flag &= ~MULTIRES_SCULPT_LAYER_VISIBLE;
      }
    }
    mmd->sculpt_layer_active = active;
    bke::multires_layers::weight_hot_delta_cache_invalidate();
  };
  const auto finish = [&]() {
    set_frame(current.as_span(), current_active);
    if (cross_level) {
      /* No need to re-evaluate the recorded level just before replacing it
       * with the user's display level. */
      return true;
    }
    const bool refreshed = multires_refresh_sculpt_ccg(&object, mmd);
    DEG_id_tag_update(&object.id, refreshed ? ID_RECALC_SYNC_TO_EVAL : ID_RECALC_GEOMETRY);
    WM_main_add_notifier(NC_OBJECT | ND_DRAW, &object);
    return refreshed;
  };
  if (!same_frame) {
    set_frame(step_data.layer_frame.as_span(), step_data.layer_frame_active);
    if (!multires_refresh_sculpt_ccg(&object, mmd)) {
      finish();
      return reject_runtime("RECORDED_FRAME_REFRESH_FAILED");
    }
  }
  else {
    /* Match the journal cleanup done by the skipped refresh. No coordinates,
     * normals or bounds are modified here; the final refresh still runs. */
    pbvh.clear_changes();
  }
  /* Refresh is in-place; it keeps the CCG and PBVH alive and clears its journal.
   * Reacquire positions after refresh and mark only exchanged grids for commit. */
  SubdivCCG &ccg = *object.runtime->sculpt_session->subdiv_ccg;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  Array<bool> modified_grids(ccg.grids_num, false);
  GridPositionExchange transaction;
  /* ABS01: revoke the observed coordinate frame before the direct exchange.
   * Keep the existing transaction and journal semantics unchanged. */
  const char *absolute = std::getenv("BLENDER_SCULPT_WEIGHT_ABSOLUTE_V01");
  if (absolute && std::strcmp(absolute, "1") == 0) {
    std::lock_guard<std::mutex> lock(ccg.sculpt_dirty_position_grids_mutex);
    ccg.sculpt_absolute_surface_changed_locked();
  }
  if (!transaction.prepare(ccg.positions, key, *step_data.position_step_storage, ccg.grids_num) ||
      !transaction.exchange(ccg.positions, *step_data.position_step_storage, modified_grids)) {
    step_data.position_restore_rejected = true;
    finish();
    return reject_runtime("POSITION_STAGE_REJECTED");
  }
  IndexMaskMemory memory;
  const IndexMask all_nodes = bke::pbvh::all_leaf_nodes(pbvh, memory);
  const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  const IndexMask changed_nodes = IndexMask::from_predicate(
      all_nodes, memory,
      [&](const int i) { return indices_contain_true(modified_grids, nodes[i].grids()); },
      exec_mode::grain_size(1));
  pbvh.tag_positions_changed(changed_nodes);
  multires_mark_as_modified(depsgraph, &object, MULTIRES_COORDS_MODIFIED);
  const bool committed = bke::multires_layers::commit(object);
  if (!committed) {
    /* Commit retains pending coordinates on failure. Undo our coordinate swap
     * before refreshing, preserving both the payload and the redo storage. */
    SculptSession *live = object.runtime->sculpt_session;
    if (!live || live->subdiv_ccg != &ccg ||
        !transaction.exchange(live->subdiv_ccg->positions,
                              *step_data.position_step_storage, modified_grids)) {
      /* Do not attempt a second allocating Undo or claim rollback. */
      std::fprintf(stderr, "[UNDO_POSITION_RECOVERY] CCG binding changed during failed Commit\n");
      step_data.position_restore_rejected = true;
      return reject_runtime("COMMIT_FAILED_ROLLBACK_BINDING_CHANGED");
    }
  }
  const bool refreshed = finish();
  if (!committed) {
    step_data.position_restore_rejected = true;
    return reject_runtime("COMMIT_FAILED_ROLLED_BACK");
  }
  if (!refreshed) {
    std::fprintf(stderr, "[LAYER_UNDO_FRAME] committed=1 display_refresh_failed=1\n");
    if (cross_level) { restore_display_level(); }
    return true;
  }
  if (!restore_display_level()) {
    std::fprintf(stderr, "[LAYER_UNDO_FRAME] committed=1 display_level_restore_failed=1\n");
    return true;
  }
  ss = object.runtime->sculpt_session;
  ss->pivot_pos = step_data.pivot_pos;
  ss->pivot_rot = step_data.pivot_rot;
  std::printf("[LAYER_UNDO_FRAME] mode=RESTORE layers=%d active=%d weights=PRESERVED\n",
              int(current.size()), step_data.layer_frame_active);
  std::printf("[LAYER_UNDO_FRAME_FAST] mode=%s skipped_eval=%d\n",
              same_frame ? "SAME_FRAME" : (cross_level ? "CROSS_LEVEL" : "FULL"),
              same_frame ? 1 : 0);
  if (cross_level) {
    std::printf("[LAYER_UNDO_CROSS_LEVEL] recorded=%d display=%d restored=1\n",
                step_data.layer_frame_level,
                display_level);
  }
  return true;
}


/* Mask decode may follow a MemFile boundary or active-attribute restoration.
 * Finish pending publication and evaluate/rebind BEFORE borrowing PBVH nodes
 * or mask spans. At an absent live mask, use native storage creation and
 * evaluation, not a guessed zero array (the retained mask may be nonzero).
 * All calls below run on the Undo main-thread boundary. */
static bool prepare_mask_restore_view(bContext *C, Depsgraph *depsgraph,
                                      Object &object, const StepData &step)
{
  if (!object.runtime->sculpt_session) {
    return false;
  }
  if (!bke::multires_layers::commit(object)) {
    return false;
  }
  BKE_scene_graph_evaluated_ensure(depsgraph, CTX_data_main(C));
  if (!object.runtime->sculpt_session) {
    return false;
  }
  BKE_sculpt_update_object_for_edit(depsgraph, &object, false);
  /* Independently validate all retained snapshots before any swap, also
   * for an L0 mask step. The legacy restore helper cannot report failure
   * after a preceding node has already exchanged its values. */
  const Mesh &master_mesh = *id_cast<const Mesh *>(object.data);
  const auto *master_grids = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&master_mesh.corner_data, CD_GRID_PAINT_MASK));
  const auto *master_mmd = reinterpret_cast<const MultiresModifierData *>(
      BKE_modifiers_findby_type(&object, eModifierType_Multires));
  if (master_grids &&
      MEM_allocN_len(master_grids) < size_t(master_mesh.corners_num) * sizeof(GridPaintMask)) {
    return false;
  }
  Set<int> master_seen;
  for (const auto &node : step.nodes) {
    if (node->mask_master_side == 0) {
      continue;
    }
    if (!master_mmd || node->mask_master_level != master_mmd->totlvl ||
        node->mask_master_level < 1 || node->mask_master_level > 13 ||
        node->mask_master_side != bke::subdiv::grid_size_from_level(node->mask_master_level)) {
      return false;
    }
    const Span<int> grids = node->mask_master_grids.is_empty() ?
                                node->grids.as_span() : node->mask_master_grids.as_span();
    if (node->mask_master.size() != int64_t(grids.size()) * node->mask_master_side *
                                         node->mask_master_side) {
      return false;
    }
    for (const int grid : grids) {
      if (grid < 0 || grid >= master_mesh.corners_num || !master_seen.add(grid) ||
          (master_grids && master_grids[grid].data &&
           (master_grids[grid].level < 1 || master_grids[grid].level > 13))) {
        return false;
      }
      if (master_grids && master_grids[grid].data) {
        const auto &stored = master_grids[grid];
        /* A10.19: a uniform retained-level snapshot cannot reversibly
         * exchange a finer independent Mask lattice. Refuse before any
         * live or master swap instead of downsampling its Redo payload.
         * Per-grid level-aware snapshots are a separate required change. */
        if (stored.level > node->mask_master_level) {
          return false;
        }
        const int64_t side = bke::subdiv::grid_size_from_level(stored.level);
        if (MEM_allocN_len(stored.data) < size_t(side * side) * sizeof(float)) {
          return false;
        }
      }
    }
  }
  /* A deliberately refused fixture must not advance the Undo cursor.
   * This gate precedes every Mask sample exchange. */
  const char *fixture = std::getenv("T1539_AUDIT11_FIXTURE");
  const char *reject = std::getenv("BLENDER_SCULPT_UNDO_REJECT_MASK_STAGE_AUDIT17");
  if (fixture && std::strcmp(fixture, "1") == 0 &&
      reject && std::strcmp(reject, "1") == 0) {
    return false;
  }
  if (!step.grids.grids_num) {
    return object.runtime->sculpt_session != nullptr;
  }
  SculptSession *ss = object.runtime->sculpt_session;
  if (!ss || !ss->subdiv_ccg || !ss->multires_ccg_view_valid() ||
      !topology_matches(step, object)) {
    return false;
  }
  if (ss->subdiv_ccg->masks.is_empty()) {
    MultiresModifierData *mmd = BKE_sculpt_multires_active(CTX_data_scene(C), &object);
    if (!mmd) {
      return false;
    }
    const Mesh &mesh = *id_cast<const Mesh *>(object.data);
    const bool had_storage = CustomData_has_layer(&mesh.corner_data, CD_GRID_PAINT_MASK);
    if (!had_storage) {
      BKE_sculpt_mask_layers_ensure(depsgraph, CTX_data_main(C), &object, mmd);
    }
    else {
      /* The ensure function falls through to adding a base .sculpt_mask
       * when the grid layer already exists. Only refresh the missing view. */
      DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);
    }
    BKE_scene_graph_evaluated_ensure(depsgraph, CTX_data_main(C));
    if (!object.runtime->sculpt_session) {
      return false;
    }
    BKE_sculpt_update_object_for_edit(depsgraph, &object, false);
  }
  ss = object.runtime->sculpt_session;
  if (!ss || !ss->subdiv_ccg || !ss->multires_ccg_view_valid() ||
      !topology_matches(step, object)) {
    return false;
  }
  const Object *evaluated = DEG_get_evaluated(depsgraph, &object);
  const Mesh *evaluated_mesh = evaluated ? BKE_object_get_evaluated_mesh_unchecked(evaluated) :
                                          nullptr;
  if (!evaluated_mesh || evaluated_mesh->runtime->subdiv_ccg.get() != ss->subdiv_ccg) {
    return false;
  }
  const SubdivCCG &ccg = *ss->subdiv_ccg;
  const auto *pbvh = bke::object::pbvh_get(object);
  const int64_t count = int64_t(ccg.grids_num) * ccg.grid_area;
  if (!pbvh || pbvh->type() != bke::pbvh::Type::Grids ||
      count <= 0 || ccg.positions.size() != count || ccg.masks.size() != count) {
    return false;
  }
  Set<int> seen;
  for (const auto &node : step.nodes) {
    if (node->mask.size() != int64_t(node->grids.size()) * ccg.grid_area) {
      return false;
    }
    for (const int grid : node->grids) {
      if (grid < 0 || grid >= ccg.grids_num || !seen.add(grid)) {
        return false;
      }
    }
  }
  return true;
}

static bool restore_mask_master_step(Object &object, StepData &step)
{
  if (step.type != Type::Mask || step.nodes.is_empty() ||
      !std::all_of(step.nodes.begin(), step.nodes.end(), [](const std::unique_ptr<Node> &node) {
        return node->mask_master_side > 0;
      })) { return false; }
  auto *mmd = reinterpret_cast<MultiresModifierData *>(BKE_modifiers_findby_type(&object, eModifierType_Multires));
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  auto *ss = object.runtime->sculpt_session;
  if (!mmd || !ss || ss->cache || ss->filter_cache || !ss->pbvh) { return false; }
  Set<int> changed_grids;
  for (const auto &node : step.nodes) {
    if (node->mask_master_level != mmd->totlvl) { return false; }
    const Span<int> grids = node->mask_master_grids.is_empty() ? node->grids.as_span() : node->mask_master_grids.as_span();
    for (const int grid : grids) {
      if (grid < 0 || grid >= mesh.corners_num) { return false; }
      changed_grids.add(grid);
    }
  }
  if (ss->subdiv_ccg && ss->subdiv_ccg->grids_num != mesh.corners_num) { return false; }
  /* prepare_mask_restore_view already flushed and rebound the view. */
  for (auto &node : step.nodes) { restore_mask_master(object, *node); }
  bke::pbvh::Tree &pbvh = *ss->pbvh;
  IndexMaskMemory memory;
  if (ss->subdiv_ccg && pbvh.type() == bke::pbvh::Type::Grids) {
    SubdivCCG &ccg = *ss->subdiv_ccg;
    if (ccg.masks.is_empty()) { ccg.masks.reinitialize(ccg.positions.size());ccg.masks.fill(0.0f); }
    const auto *stored = static_cast<const GridPaintMask *>(CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
    for (const int grid : changed_grids) {
      const auto &src = stored[grid];
      const int side = bke::subdiv::grid_size_from_level(src.level);
      auto dst = ccg.masks.as_mutable_span().slice(int64_t(grid) * ccg.grid_area, ccg.grid_area);
      for (int y = 0; y < ccg.grid_size; y++) {
        const int my = int(std::round(float(y) * float(side - 1) / float(ccg.grid_size - 1)));
        for (int x = 0; x < ccg.grid_size; x++) {
          const int mx = int(std::round(float(x) * float(side - 1) / float(ccg.grid_size - 1)));
          dst[y * ccg.grid_size + x] = src.data ? src.data[my * side + mx] : 0.0f;
        }
      }
    }
    const auto nodes = pbvh.nodes<bke::pbvh::GridsNode>();
    const IndexMask mask = IndexMask::from_predicate(nodes.index_range(), memory, [&](const int i) {
      for (const int grid : nodes[i].grids()) { if (changed_grids.contains(grid)) { return true; } }
      return false;
    }, exec_mode::grain_size(1));
    bke::pbvh::update_mask_grids(ccg, mask, pbvh);pbvh.tag_masks_changed(mask);ccg.dirty.masks = false;
  }
  else if (pbvh.type() == bke::pbvh::Type::Mesh) {
    if (!multires_mask_sync_to_base(mesh)) { return false; }
    const IndexMask mask = bke::pbvh::all_leaf_nodes(pbvh, memory);
    bke::pbvh::update_mask_mesh(mesh, mask, pbvh);pbvh.tag_masks_changed(mask);
  }
  DEG_id_tag_update(&object.id, ID_RECALC_SYNC_TO_EVAL);WM_main_add_notifier(NC_OBJECT | ND_DRAW, &object);
  return true;
}

static void restore_list(bContext *C, Depsgraph *depsgraph, StepData &step_data)
{
  /* A pivot placement is a runtime metadata transaction. Do not refresh or
   * publish Multires coordinates when undoing it. Exchange for exact redo. */
  if (step_data.pivot_only) {
    Object *object = CTX_data_active_object(C);
    if (object && object->id.name == step_data.object_name && object->runtime->sculpt_session) {
      SculptSession &ss = *object->runtime->sculpt_session;
      std::swap(ss.pivot_pos, step_data.pivot_pos);
      std::swap(ss.pivot_rot, step_data.pivot_rot);
      if (Paint *paint = BKE_paint_get_active_from_context(C)) {
        paint->runtime->average_stroke_accum = ss.pivot_pos;
        paint->runtime->average_stroke_counter = 1;
        paint->runtime->last_stroke_valid = true;
      }
      WM_event_add_notifier(C, NC_OBJECT | ND_DRAW, object);
    }
    return;
  }

  PRF_scope(ProfileCategory::Editor);
  const Main *bmain = CTX_data_main(C);
  Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  RegionView3D *rv3d = CTX_wm_region_view3d(C);
  BKE_view_layer_synced_ensure(*bmain, scene, view_layer);
  Object *active_object = BKE_view_layer_active_object_get(view_layer);
  if (!active_object || step_data.object_name != active_object->id.name) {
    if (step_data.layer_metadata_only) step_data.position_restore_rejected = true;
    return;
  }
  Object &object = *active_object;

  /* Q08D0: current stroke snapshots do not own Axis/Low state. Do
   * not allow either the persistent exchange or deferred/native CCG
   * fallback to change a corrected layer's High frame independently.
   * Memfile and metadata-only group operations are separate paths. */
  if (step_data.type == Type::Position &&
      (step_data.position_step_storage || !step_data.nodes.is_empty() ||
       !step_data.base_layer_name.empty() || !step_data.layer_frame.is_empty())) {
    for (const ModifierData &md : object.modifiers) {
      if (md.type != eModifierType_Multires) continue;
      const auto &mmd = reinterpret_cast<const MultiresModifierData &>(md);
      for (const MultiresSculptLayer &entry : mmd.sculpt_layers) {
        if (bke::multires_layers::correction_stage_present(entry)) {
          step_data.position_restore_rejected = true;
          std::fprintf(stderr, "[RC2_CORRECTION_UNDO_GUARD] refused=1 authority=0\n");
          return;
        }
      }
    }
  }

  /* D7-C05A: revoke before any persistent exchange or native restore.
   * Undo/Redo runs on the serialized editor path. Do not retain the old
   * reference even when restoration subsequently fails. Pivot-only steps
   * have already returned above. */
  if (object.runtime && object.runtime->sculpt_session) {
    if (SubdivCCG *ccg = object.runtime->sculpt_session->subdiv_ccg) {
      if (SubdivCCG::absolute_observation_enabled()) {
        {
          std::lock_guard<std::mutex> lock(ccg->sculpt_dirty_position_grids_mutex);
          ccg->sculpt_absolute_external_write_locked();
        }
        ccg->sculpt_absolute_coordinator_clear();
      }
    }
  }

  const SculptLayerPersistentRestoreResult persistent_result =
      sculpt_layer_undo_persistent_restore(C, depsgraph, object, step_data);
  if (persistent_result == SculptLayerPersistentRestoreResult::Refreshed) {
    return;
  }
  const bool persistent_position_swap =
      persistent_result == SculptLayerPersistentRestoreResult::PositionSwap;
  const bool layer_position_swap = persistent_position_swap ||
      persistent_result == SculptLayerPersistentRestoreResult::DeferredPositionSwap;

  /* V3 owns Position undo whenever persistent layer deltas were exchanged. Do not restore
   * Strength/Visibility metadata from the stroke step: those are independent user properties. */
  if (!layer_position_swap) {
    const LayerGroupRestoreResult merge_result = sculpt_layer_undo_merged_group_restore(
        C, object, step_data);
    if (merge_result == LayerGroupRestoreResult::Rejected) {
      step_data.position_restore_rejected = true;
      return;
    }
    if (merge_result == LayerGroupRestoreResult::Restored) {
      return;
    }
    if (sculpt_layer_undo_frame_restore(C, depsgraph, object, step_data)) {
      return;
    }
    const LayerGroupRestoreResult delete_result = sculpt_layer_undo_deleted_group_restore(
        C, object, step_data);
    if (delete_result == LayerGroupRestoreResult::Rejected) {
      step_data.position_restore_rejected = true;
      return;
    }
    /* Delete exchanges the layer set itself. Its pre-operation metadata has a
     * different cardinality on redo, so do not decode it as an independent step. */
    if (delete_result == LayerGroupRestoreResult::Restored) {
      return;
    }
    const LayerGroupRestoreResult metadata_result = sculpt_layer_undo_metadata_restore(
        C, depsgraph, object, step_data);
    if (metadata_result == LayerGroupRestoreResult::Rejected ||
        (step_data.layer_metadata_only && metadata_result != LayerGroupRestoreResult::Restored)) {
      step_data.position_restore_rejected = true;
      return;
    }
    if (step_data.layer_metadata_only) {
      return;
    }
  }
  if (step_data.type == Type::Mask &&
      (step_data.grids.grids_num || std::any_of(step_data.nodes.begin(), step_data.nodes.end(),
          [](const std::unique_ptr<Node> &node) { return node->mask_master_side > 0; }))) {
    if (!prepare_mask_restore_view(C, depsgraph, object, step_data)) {
      std::fprintf(stderr, "[AUDIT12_MASK_RESTORE] refused invalid view or payload before swap\n");
      std::fflush(stderr);
      step_data.position_restore_rejected = true;
      return;
    }
  }
  SculptSession &ss = *object.runtime->sculpt_session;
  bke::pbvh::Tree &pbvh = bke::object::pbvh_ensure(*depsgraph, object);

  if (restore_mask_master_step(object, step_data)) { return; }

  if (step_data.type == Type::Position && !step_data.base_layer_name.empty()) {
    MultiresModifierData *mmd = nullptr;
    for (ModifierData &md : object.modifiers) {
      if (md.type == eModifierType_Multires && md.name == step_data.base_modifier_name) {
        mmd = reinterpret_cast<MultiresModifierData *>(&md);
        break;
      }
    }
    if (!mmd) {
      return;
    }
    MultiresSculptLayer *resolved = undo_layer_stack_identity_valid(*mmd) ?
        undo_find_layer(*mmd, step_data.base_layer_uid, step_data.base_layer_name) : nullptr;
    if (resolved) {
      MultiresSculptLayer &layer = *resolved;
      if (!layer.base_deltas || layer.base_verts_num != step_data.base_layer_deltas.size()) {
        return;
      }
      MutableSpan<float3> deltas(reinterpret_cast<float3 *>(layer.base_deltas), layer.base_verts_num);
      for (const int vertex : deltas.index_range()) {
        std::swap(deltas[vertex], step_data.base_layer_deltas[vertex]);
      }
      multires_force_sculpt_rebuild(&object);
      DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);
      WM_main_add_notifier(NC_OBJECT | ND_DRAW, &object);
      return;
    }
    return;
  }

  /* Restore pivot. */
  ss.pivot_pos = step_data.pivot_pos;
  ss.pivot_rot = step_data.pivot_rot;

  if (bmesh_restore(C, *depsgraph, step_data, object)) {
    return;
  }

  /* Switching to sculpt mode does not push a particular type.
   * See #124484. */
  /* TODO: Add explicit type for switching into Sculpt Mode. */
  if (step_data.type == Type::None && step_data.nodes.is_empty()) {
    return;
  }

  /* Adding multires via the `subdivision_set` operator results in the subsequent undo step
   * not correctly performing a global undo step; we exit early here to avoid crashing.
   * See: #131478 */
  const bool multires_undo_step = use_multires_undo(step_data, ss);
  if ((multires_undo_step && pbvh.type() != bke::pbvh::Type::Grids) ||
      (!multires_undo_step && pbvh.type() != bke::pbvh::Type::Mesh))
  {
    CLOG_WARN(&LOG,
              "Undo step type and sculpt geometry type do not match: skipping undo state restore");
    return;
  }

  const bool tag_update = ID_REAL_USERS(object.data) > 1 ||
                          !BKE_sculptsession_use_pbvh_draw(&object, rv3d) || ss.shapekey_active ||
                          ss.deform_modifiers_active;

  switch (step_data.type) {
    case Type::None: {
      BLI_assert_unreachable();
      break;
    }
    case Type::Position: {
      IndexMaskMemory memory;
      const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);

      BKE_sculpt_update_object_for_edit(depsgraph, &object, false);
      if (!topology_matches(step_data, object)) {
        return;
      }

      if (use_multires_undo(step_data, ss)) {
        MutableSpan<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
        SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;
        const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);

        Array<bool> modified_grids(subdiv_ccg.grids_num, false);
        /* Even an already-published swap changes the observed coordinate frame. */
        MutableSpan<float3> restore_positions = subdiv_ccg.positions_for_untracked_sculpt_write(
            bke::multires_journal::Writer::Unclassified);
        if (!restore_position_grids(
                restore_positions, key, *step_data.position_step_storage, modified_grids)) {
          step_data.position_restore_rejected = true;
          std::fprintf(stderr, "[UNDO_POSITION_REJECTED] grids persistent_already_swapped=%d\n",
                       int(persistent_position_swap));
          return;
        }

        const IndexMask changed_nodes = IndexMask::from_predicate(
            node_mask,
            memory,
            [&](const int i) { return indices_contain_true(modified_grids, nodes[i].grids()); },
            exec_mode::grain_size(1));
        pbvh.tag_positions_changed(changed_nodes);
        if (!persistent_position_swap) {
          multires_mark_as_modified(depsgraph, &object, MULTIRES_COORDS_MODIFIED);
        }
        else {
          /* Persistent layer data already matches the restored CCG. Marking MULTIRES_COORDS_MODIFIED
           * here would make a later flush solve the same stroke a second time (Strength 0.5 -> the
           * characteristic doubled/1.0-looking result). Keep only PBVH draw/bounds/normals dirty. */
          std::printf("[LAYER_UNDO_V3] mode=CCG_SWAP_CLEAN persistent_synced=1\n");
        }
      }
      else {
        MutableSpan<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
        if (!restore_active_shape_key(*C, *depsgraph, step_data, object)) {
          return;
        }
        const Mesh &mesh = *id_cast<const Mesh *>(object.data);
        Array<bool> modified_verts(mesh.verts_num, false);
        if (!restore_position_mesh(object, *step_data.position_step_storage, modified_verts)) {
          step_data.position_restore_rejected = true;
          std::fprintf(stderr, "[UNDO_POSITION_REJECTED] mesh\n");
          return;
        }

        const IndexMask changed_nodes = IndexMask::from_predicate(
            node_mask,
            memory,
            [&](const int i) {
              return indices_contain_true(modified_verts, nodes[i].all_verts());
            },
            exec_mode::grain_size(1));
        pbvh.tag_positions_changed(changed_nodes);
      }

      if (tag_update) {
        Mesh &mesh = *id_cast<Mesh *>(object.data);
        mesh.tag_positions_changed();
        BKE_sculptsession_free_deformMats(&ss);
      }
      else {
        Mesh &mesh = *id_cast<Mesh *>(object.data);
        /* The BVH normals recalculation that will happen later (caused by
         * `pbvh.tag_positions_changed`) won't recalculate the face corner normals.
         * We need to manually clear that cache. */
        mesh.runtime->corner_normals_cache.tag_dirty();
      }
      pbvh.update_bounds(*depsgraph, object);
      bke::pbvh::store_bounds_orig(pbvh);
      break;
    }
    case Type::HideVert: {
      auto *visibility_mmd=bke::facesets_visibility_rc2::modifier(object);
      Mesh &visibility_mesh=*id_cast<Mesh *>(object.data);
      if (step_data.facesets_visibility &&
          (!visibility_mmd || !step_data.facesets_visibility->valid(visibility_mesh,*visibility_mmd))) {
        return;
      }
      IndexMaskMemory memory;
      const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);

      BKE_sculpt_update_object_for_edit(depsgraph, &object, false);
      if (!topology_matches(step_data, object)) {
        return;
      }

      if (use_multires_undo(step_data, ss)) {
        MutableSpan<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
        SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;
        Array<bool> modified_grids(subdiv_ccg.grids_num, false);
        for (std::unique_ptr<Node> &unode : step_data.nodes) {
          restore_vert_visibility_grids(subdiv_ccg, *unode, modified_grids);
        }
        const IndexMask changed_nodes = IndexMask::from_predicate(
            node_mask,
            memory,
            [&](const int i) { return indices_contain_true(modified_grids, nodes[i].grids()); },
            exec_mode::grain_size(1));
        pbvh.tag_visibility_changed(changed_nodes);
      }
      else {
        MutableSpan<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
        const Mesh &mesh = *id_cast<const Mesh *>(object.data);
        Array<bool> modified_verts(mesh.verts_num, false);
        for (std::unique_ptr<Node> &unode : step_data.nodes) {
          restore_vert_visibility_mesh(object, *unode, modified_verts);
        }
        const IndexMask changed_nodes = IndexMask::from_predicate(
            node_mask,
            memory,
            [&](const int i) {
              return indices_contain_true(modified_verts, nodes[i].all_verts());
            },
            exec_mode::grain_size(1));
        pbvh.tag_visibility_changed(changed_nodes);
      }

      if (step_data.facesets_visibility) {
        if (!step_data.facesets_visibility->exchange(visibility_mesh,*visibility_mmd)) { return; }
        if (ss.subdiv_ccg && pbvh.type() == bke::pbvh::Type::Grids) {
          std::vector<unsigned char> projected_grids;
          if (bke::facesets_visibility_rc2::project(
                  visibility_mesh, *visibility_mmd, *ss.subdiv_ccg, &projected_grids)) {
            const auto leaves = pbvh.nodes<bke::pbvh::GridsNode>();
            IndexMaskMemory projected_memory;
            const IndexMask projected_nodes = IndexMask::from_predicate(
                node_mask, projected_memory, [&](const int i) {
                  for (const int grid : leaves[i].grids()) {
                    if (grid < 0 || size_t(grid) >= projected_grids.size() ||
                        projected_grids[grid]) { return true; }
                  }
                  return false;
                }, exec_mode::grain_size(1));
            if (!projected_nodes.is_empty()) { pbvh.tag_visibility_changed(projected_nodes); }
          }
          else { pbvh.tag_visibility_changed(node_mask); }
        }
        else {
          bke::facesets_visibility_rc2::project_faces(visibility_mesh,*visibility_mmd);
          pbvh.tag_visibility_changed(node_mask);
        }
      }
      if (step_data.facesets_visibility && !ss.subdiv_ccg) { hide::sync_all_from_faces(object); }
      else { BKE_pbvh_sync_visibility_from_verts(object); }
      pbvh.update_visibility(object);
      if (BKE_sculpt_multires_active(scene, &object)) {
        multires_mark_as_modified(depsgraph, &object, MULTIRES_HIDDEN_MODIFIED);
        const char *legacy = std::getenv("BLENDER_MULTIRES_FACESETS_VISIBILITY_V02");
        if (legacy && std::strcmp(legacy, "1") == 0 &&
            !bke::facesets_visibility_rc2::enabled() && !step_data.facesets_visibility &&
            ss.subdiv_ccg && ss.multires_modifier &&
            ss.subdiv_ccg->level == ss.multires_modifier->totlvl) {
          if (!multires_flush_visibility_for_extract(object)) {
            std::fprintf(stderr, "[MULTIRES_HIDE_UNDO_V18] master flush deferred; pending edits retained\n");
          }
          else {
            std::printf("[MULTIRES_HIDE_UNDO_V18] exact_level_master_published\n");
          }
        }
      }
      break;
    }
    case Type::HideFace: {
      auto *visibility_mmd=bke::facesets_visibility_rc2::modifier(object);
      Mesh &visibility_mesh=*id_cast<Mesh *>(object.data);
      if (step_data.facesets_visibility &&
          (!visibility_mmd || !step_data.facesets_visibility->valid(visibility_mesh,*visibility_mmd))) { return; }
      IndexMaskMemory memory;
      const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);

      BKE_sculpt_update_object_for_edit(depsgraph, &object, false);
      if (!topology_matches(step_data, object)) {
        return;
      }

      const Mesh &mesh = *id_cast<const Mesh *>(object.data);
      Array<bool> modified_faces(mesh.faces_num, false);
      for (std::unique_ptr<Node> &unode : step_data.nodes) {
        restore_hidden_face(object, *unode, modified_faces);
      }

      if (use_multires_undo(step_data, ss)) {
        MutableSpan<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
        const SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;
        const IndexMask changed_nodes = IndexMask::from_predicate(
            node_mask,
            memory,
            [&](const int i) {
              Vector<int> faces_vector;
              const Span<int> faces = bke::pbvh::node_face_indices_calc_grids(
                  subdiv_ccg, nodes[i], faces_vector);
              return indices_contain_true(modified_faces, faces);
            },
            exec_mode::grain_size(1));
        pbvh.tag_visibility_changed(changed_nodes);
      }
      else {
        MutableSpan<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
        const IndexMask changed_nodes = IndexMask::from_predicate(
            node_mask,
            memory,
            [&](const int i) { return indices_contain_true(modified_faces, nodes[i].faces()); },
            exec_mode::grain_size(1));
        pbvh.tag_visibility_changed(changed_nodes);
      }

      if (step_data.facesets_visibility) {
        if (!step_data.facesets_visibility->exchange(visibility_mesh,*visibility_mmd)) { return; }
        if (ss.subdiv_ccg && pbvh.type() == bke::pbvh::Type::Grids) {
          std::vector<unsigned char> dirty;
          if (bke::facesets_visibility_rc2::project(visibility_mesh, *visibility_mmd,
                                                   *ss.subdiv_ccg, &dirty)) {
            const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
            const IndexMask changed = IndexMask::from_predicate(node_mask, memory, [&](const int i) {
              for (const int grid : nodes[i].grids()) {
                if (grid < 0 || size_t(grid) >= dirty.size() || dirty[grid]) {
                  return true;
                }
              }
              return false;
            });
            pbvh.tag_visibility_changed(changed);
          }
          else {
            pbvh.tag_visibility_changed(node_mask);
          }
        }
        else {
          if (ss.subdiv_ccg) {
            bke::facesets_visibility_rc2::project(visibility_mesh, *visibility_mmd, *ss.subdiv_ccg);
          }
          else {
            bke::facesets_visibility_rc2::project_faces(visibility_mesh, *visibility_mmd);
          }
          pbvh.tag_visibility_changed(node_mask);
        }
      }
      hide::sync_all_from_faces(object);
      pbvh.update_visibility(object);
      break;
    }
    case Type::Mask: {
      /* Multires view was refreshed before borrowing PBVH; do not evaluate
       * between the node-mask acquisition and the swap/publication. */
      if (!step_data.grids.grids_num) {
        BKE_sculpt_update_object_for_edit(depsgraph, &object, false);
      }
      if (!topology_matches(step_data, object)) {
        return;
      }
      SculptSession &mask_ss = *object.runtime->sculpt_session;
      bke::pbvh::Tree &mask_pbvh = bke::object::pbvh_ensure(*depsgraph, object);
      IndexMaskMemory memory;
      const IndexMask node_mask = bke::pbvh::all_leaf_nodes(mask_pbvh, memory);

      if (use_multires_undo(step_data, mask_ss)) {
        const bool has_master = std::all_of(step_data.nodes.begin(), step_data.nodes.end(),
            [](const std::unique_ptr<Node> &node) { return node->mask_master_side > 0; });
        MutableSpan<bke::pbvh::GridsNode> nodes = mask_pbvh.nodes<bke::pbvh::GridsNode>();
        Array<bool> modified_grids(mask_ss.subdiv_ccg->grids_num, false);
        for (std::unique_ptr<Node> &unode : step_data.nodes) {
          restore_mask_grids(object, *unode, modified_grids);
        }
        const IndexMask changed_nodes = IndexMask::from_predicate(
            node_mask,
            memory,
            [&](const int i) { return indices_contain_true(modified_grids, nodes[i].grids()); },
            exec_mode::grain_size(1));
        bke::pbvh::update_mask_grids(*mask_ss.subdiv_ccg, changed_nodes, mask_pbvh);
        mask_pbvh.tag_masks_changed(changed_nodes);
        /* Same dirty flag as multires_mark_as_modified, on the validated
         * session CCG, without a second evaluated-object lookup. */
        mask_ss.subdiv_ccg->dirty.masks = true;
        if (has_master) {
          /* Both sampled display and authoritative fine masks were exchanged. */
          mask_ss.subdiv_ccg->dirty.masks = false;
        }
        else if (mask_ss.multires_modifier &&
                 mask_ss.subdiv_ccg->level == mask_ss.multires_modifier->totlvl &&
                 !changed_nodes.is_empty()) {
          /* At the retained level, the live Undo payload is the exact master
           * snapshot. store_mask_master intentionally avoids a second dense
           * copy in this case. Publish the exchanged live samples now, just
           * as stroke completion does, before exposing Undo/Redo to readers.
           * The lower-level path retains its independent fine snapshot. */
          if (!multires_flush_mask_brush_updates(object)) {
            std::fprintf(stderr,
                         "[MULTIRES_MASK_UNDO_V18] master flush deferred; pending edits retained\n");
          }
          else {
            /* AUDIT17-A10: isolate the original Mesh synchronization tag at the
             * successful exact-level Undo/Redo publication boundary. No graph
             * evaluation is forced here; production behavior is unchanged.
             * A9 proved a generic Mesh tag works, not which recalc component
             * is necessary. Never tag a refused or deferred publication. */
            const char *fixture = std::getenv("T1539_AUDIT11_FIXTURE");
            const char *sync_probe = std::getenv("BLENDER_MULTIRES_MASK_PUBLISH_SYNC_AUDIT17");
            if (fixture && STREQ(fixture, "1") && sync_probe) {
              Mesh &master = *id_cast<Mesh *>(object.data);
              if (STREQ(sync_probe, "SYNC")) {
                DEG_id_tag_update(&master.id, ID_RECALC_SYNC_TO_EVAL);
                std::printf("[AUDIT17_MASK_PUBLISH_SYNC] mode=SYNC authority=0\n");
                std::fflush(stdout);
              }
              else if (STREQ(sync_probe, "GEOMETRY")) {
                DEG_id_tag_update(&master.id, ID_RECALC_GEOMETRY);
                std::printf("[AUDIT17_MASK_PUBLISH_SYNC] mode=GEOMETRY authority=0\n");
                std::fflush(stdout);
              }
            }
            if (const char *audit = std::getenv("BLENDER_SCULPT_POLYPAINT_V04_DIAGNOSTICS");
                audit && audit[0] == '1' && audit[1] == '\0') {
              std::printf("[MULTIRES_MASK_UNDO_V18] exact_level_master_published nodes=%lld\n",
                          static_cast<long long>(changed_nodes.size()));
            }
          }
        }
      }
      else {
        MutableSpan<bke::pbvh::MeshNode> nodes = mask_pbvh.nodes<bke::pbvh::MeshNode>();
        const Mesh &mesh = *id_cast<const Mesh *>(object.data);
        Array<bool> modified_verts(mesh.verts_num, false);
        for (std::unique_ptr<Node> &unode : step_data.nodes) {
          restore_mask_mesh(object, *unode, modified_verts);
        }
        const IndexMask changed_nodes = IndexMask::from_predicate(
            node_mask,
            memory,
            [&](const int i) {
              return indices_contain_true(modified_verts, nodes[i].all_verts());
            },
            exec_mode::grain_size(1));
        bke::pbvh::update_mask_mesh(mesh, changed_nodes, mask_pbvh);
        mask_pbvh.tag_masks_changed(changed_nodes);
      }
      break;
    }
    case Type::FaceSet: {
      IndexMaskMemory memory;
      const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);

      BKE_sculpt_update_object_for_edit(depsgraph, &object, false);
      if (!topology_matches(step_data, object)) {
        return;
      }

      const Mesh &mesh = *id_cast<const Mesh *>(object.data);
      MultiresModifierData *l0_modifier=nullptr;
      if (step_data.facesets_l0_master) {
        l0_modifier=reinterpret_cast<MultiresModifierData *>(BKE_modifiers_findby_type(&object,eModifierType_Multires));
        if (!l0_modifier || step_data.facesets_l0_master->modifier_name!=l0_modifier->modifier.name) {
          std::fprintf(stderr,"[FACESETS_SCULPT_L0_V02] Undo modifier mismatch\n");return;
        }
        if (const char *error=step_data.facesets_l0_master->validate_live(*l0_modifier,mesh.corners_num)) {
          std::fprintf(stderr,"[FACESETS_SCULPT_L0_V02] %s\n",error);return;
        }
      }
      const bool grid_undo = use_multires_undo(step_data, ss);
      if ((grid_undo && pbvh.type() != bke::pbvh::Type::Grids) ||
          (!grid_undo && pbvh.type() != bke::pbvh::Type::Mesh)) {
        std::fprintf(stderr, "[FACESETS_UNDO_V18] PBVH layout mismatch; no exchange\n");
        return;
      }
      for (const auto &unode : step_data.nodes) {
        if (unode->face_sets.size() != unode->face_indices.size() ||
            std::any_of(unode->face_indices.begin(), unode->face_indices.end(),
                        [&](int face) { return face < 0 || face >= mesh.faces_num; }) ||
            (unode->grid_face_set_side != 0 && !grid_undo) ||
            !validate_face_sets_grids_undo(ss, *unode) ||
            (grid_undo && std::any_of(unode->grids.begin(), unode->grids.end(),
                        [&](int grid) { return grid < 0 || grid >= ss.subdiv_ccg->grids_num; }))) {
          std::fprintf(stderr, "[FACESETS_UNDO_V18] invalid snapshot; no exchange\n");
          return;
        }
      }
      /* Each HR grid must have a single snapshot owner. Exchanging a duplicate
       * twice would silently corrupt the reversible compact snapshot. */
      Array<bool> captured_grids(grid_undo ? ss.subdiv_ccg->grids_num : 0, false);
      if (grid_undo) {
        for (const auto &unode : step_data.nodes) {
          if (unode->grid_face_set_side == 0) {
            continue;
          }
          for (const int grid : unode->grids) {
            if (captured_grids[grid]) {
              std::fprintf(stderr, "[FACESETS_UNDO_V18] duplicate HR grid; no exchange\n");
              return;
            }
            captured_grids[grid] = true;
          }
        }
      }
      Array<bool> modified_faces(mesh.faces_num, false);
      Array<bool> modified_grids(grid_undo ? ss.subdiv_ccg->grids_num : 0, false);
      for (std::unique_ptr<Node> &unode : step_data.nodes) {
        if (!unode->face_indices.is_empty()) {
          restore_face_sets(object, *unode, modified_faces);
        }
        if (grid_undo && restore_face_sets_grids(object, *unode)) {
          for (const int grid : unode->grids) { modified_grids[grid] = true; }
        }
      }
      if (l0_modifier) {
        step_data.facesets_l0_master->exchange(*l0_modifier);
        std::printf("[FACESETS_SCULPT_L0_V02] Undo/Redo master exchanged present=%d level=%d bytes=%zu\n",
            int(l0_modifier->sculpt_face_set_grids!=nullptr),l0_modifier->sculpt_face_set_level,
            step_data.facesets_l0_master->memory_bytes());
        std::fflush(stdout);
      }
      if (use_multires_undo(step_data, ss)) {
        MutableSpan<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
        const SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;
        const IndexMask changed_nodes = IndexMask::from_predicate(
                node_mask,
                memory,
                [&](const int i) {
                  if (indices_contain_true(modified_grids, nodes[i].grids())) { return true; }
                  Vector<int> faces_vector;
                  const Span<int> faces = bke::pbvh::node_face_indices_calc_grids(
                      subdiv_ccg, nodes[i], faces_vector);
                  return indices_contain_true(modified_faces, faces);
                },
                exec_mode::grain_size(1));
        pbvh.tag_face_sets_changed(changed_nodes);
      }
      else {
        MutableSpan<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
        const IndexMask changed_nodes = IndexMask::from_predicate(
            node_mask,
            memory,
            [&](const int i) { return indices_contain_true(modified_faces, nodes[i].faces()); },
            exec_mode::grain_size(1));
        pbvh.tag_face_sets_changed(changed_nodes);
      }
      break;
    }
    case Type::Color: {
      IndexMaskMemory memory;
      const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);

      BKE_sculpt_update_object_for_edit(depsgraph, &object, false);
      if (!topology_matches(step_data, object)) {
        return;
      }

      if (pbvh.type() == bke::pbvh::Type::Grids) {
        restore_color_grids(object, step_data);
        /* Generic draw requests are invalidated by exact attribute name. An empty
         * name leaves the painted VBO unchanged even after the master is restored. */
        const Mesh &mesh = *id_cast<const Mesh *>(object.data);
        const char *redraw_env = std::getenv("BLENDER_SCULPT_POLYPAINT_LOCAL_REDRAW_V3");
        const bool local_redraw = !redraw_env || redraw_env[0] != '0';
        int64_t redraw_nodes = node_mask.size();
        if (mesh.active_color_attribute && mesh.active_color_attribute[0]) {
          if (local_redraw) {
            const SubdivCCG &ccg = *ss.subdiv_ccg;
            Array<bool> dirty(ccg.grids_num, false);
            for (const std::unique_ptr<Node> &unode : step_data.nodes) {
              for (const int grid : unode->grids) {
                if (grid >= 0 && grid < ccg.grids_num) dirty[grid] = true;
              }
            }
            /* A seam projection can reach a grid outside the original brush
             * nodes. The sparse master snapshot records those grids too. */
            if (step_data.color_master_v04) {
              for (const ColorMasterSnapshotV04::Entry &entry :
                   step_data.color_master_v04->saved)
              {
                if (entry.grid_index >= 0 && entry.grid_index < ccg.grids_num) {
                  dirty[entry.grid_index] = true;
                }
              }
            }
            const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
            const IndexMask redraw = IndexMask::from_predicate(node_mask, memory,
                [&](const int i) {
                  for (const int grid : nodes[i].grids()) {
                    if (grid >= 0 && grid < dirty.size() && dirty[grid]) return true;
                  }
                  return false;
                });
            pbvh.tag_colors_changed(redraw, mesh.active_color_attribute);
            redraw_nodes = redraw.size();
          }
          else {
            pbvh.tag_colors_changed(node_mask, mesh.active_color_attribute);
          }
        }
        const char *trace = std::getenv("BLENDER_LAYER_RESP_TRACE");
        if (trace && trace[0] && trace[0] != '0') {
          std::printf("[POLYPAINT_UNDO] event=DRAW_INVALIDATE nodes=%lld attribute=%s redraw_nodes=%lld local=%d\n",
                      static_cast<long long>(step_data.nodes.size()),
                      mesh.active_color_attribute ? mesh.active_color_attribute : "",
                      static_cast<long long>(redraw_nodes), int(local_redraw));
          std::fflush(stdout);
        }
        break;
      }

      const Span<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();

      const Mesh &mesh = *id_cast<const Mesh *>(object.data);
      Array<bool> modified_verts(mesh.verts_num, false);
      restore_color(object, step_data, modified_verts);
      if(step_data.color_master_v04){
        auto *md=BKE_modifiers_findby_type(&object,eModifierType_Multires);
        if(!md || !step_data.color_master_v04->exchange(*reinterpret_cast<MultiresModifierData*>(md)))return;
      }
      const IndexMask changed_nodes = IndexMask::from_predicate(
          node_mask,
          memory,
          [&](const int i) { return indices_contain_true(modified_verts, nodes[i].all_verts()); },
          exec_mode::grain_size(1));
      pbvh.tag_colors_changed(changed_nodes, mesh.active_color_attribute);
      break;
    }
    case Type::Geometry: {
      BLI_assert(!ss.bm);

      restore_geometry(step_data, object);
      BKE_sculptsession_free_deformMats(&ss);
      if (SubdivCCG *subdiv_ccg = ss.subdiv_ccg) {
        refine_subdiv(depsgraph, ss, object, subdiv_ccg->subdiv);
      }
      break;
    }
    case Type::DyntopoBegin:
    case Type::DyntopoEnd:
      /* Handled elsewhere. */
      BLI_assert_unreachable();
      break;
  }

  DEG_id_tag_update(&object.id, ID_RECALC_SHADING);
  if (tag_update) {
    DEG_id_tag_update(&object.id, ID_RECALC_GEOMETRY);
  }
}

static void free_step_data(StepData &step_data)
{
  geometry_free_data(&step_data.geometry_original);
  geometry_free_data(&step_data.geometry_modified);
  geometry_free_data(&step_data.bmesh.geometry_enter);
  if (step_data.bmesh.bm_entry) {
    BM_log_entry_drop(step_data.bmesh.bm_entry);
  }
  step_data.~StepData();
}

/**
 * Retrieve the undo data of a given type for the active undo step. For example, this is used to
 * access "original" data from before the current stroke.
 *
 * This is only possible when building an undo step, in between #push_begin and #push_end.
 */
static const Node *get_node(const Object &object,
                            const bke::pbvh::Node *node,
                            const Type type)
{
  const StepData *step_data = get_step_data();
  if (!step_data || step_data->type != type ||
      step_data->live_node_owner != &object ||
      step_data->live_node_owner_uid != object.id.session_uid ||
      !object.data || step_data->live_node_data != object.data ||
      step_data->live_node_data_uid != object.data->session_uid ||
      !object.runtime || !object.runtime->sculpt_session ||
      step_data->live_node_session != object.runtime->sculpt_session)
  {
    return nullptr;
  }
  const bke::pbvh::Tree *tree = bke::object::pbvh_get(object);
  if (!tree || tree != step_data->live_node_tree ||
      tree->partition_generation() != step_data->live_node_partition)
  {
    return nullptr;
  }
  /* This access does not need to be locked because this function is not expected to be called
   * while the per-node undo data is being pushed. In other words, this must not be called
   * concurrently with #push_node. */
  const std::unique_ptr<Node> *node_ptr = step_data->undo_nodes_by_pbvh_node.lookup_ptr(node);
  if (!node_ptr) {
    return nullptr;
  }
  return node_ptr->get();
}

static void store_vert_visibility_grids(const SubdivCCG &subdiv_ccg,
                                        const bke::pbvh::GridsNode &node,
                                        Node &unode)
{
  PRF_scope(ProfileCategory::Editor);
  const BitGroupVector<> &grid_hidden = subdiv_ccg.grid_hidden;
  if (grid_hidden.is_empty()) {
    return;
  }

  const Span<int> grid_indices = node.grids();
  unode.grid_hidden = BitGroupVector<0>(grid_indices.size(), grid_hidden.group_size());
  for (const int i : grid_indices.index_range()) {
    unode.grid_hidden[i].copy_from(grid_hidden[grid_indices[i]]);
  }
}

static void store_positions_mesh(const Depsgraph &depsgraph, const Object &object, Node &unode)
{
  PRF_scope(ProfileCategory::Editor);
  const SculptSession &ss = *object.runtime->sculpt_session;
  gather_data_mesh(bke::pbvh::vert_positions_eval(depsgraph, object),
                   unode.vert_indices.as_span(),
                   unode.position.as_mutable_span());
  gather_data_mesh(bke::pbvh::vert_normals_eval(depsgraph, object),
                   unode.vert_indices.as_span(),
                   unode.normal.as_mutable_span());

  if (ss.deform_modifiers_active) {
    const Mesh &mesh = *id_cast<const Mesh *>(object.data);
    const Span<float3> orig_positions = ss.shapekey_active ? Span(static_cast<const float3 *>(
                                                                      ss.shapekey_active->data),
                                                                  mesh.verts_num) :
                                                             mesh.vert_positions();

    gather_data_mesh(
        orig_positions, unode.vert_indices.as_span(), unode.orig_position.as_mutable_span());
  }
}

static void store_positions_grids(const SubdivCCG &subdiv_ccg, Node &unode)
{
  PRF_scope(ProfileCategory::Editor);
  gather_data_grids(
      subdiv_ccg, subdiv_ccg.positions.as_span(), unode.grids, unode.position.as_mutable_span());
  gather_grids_normals(subdiv_ccg, unode.grids, unode.normal.as_mutable_span());
}

static void store_vert_visibility_mesh(const Mesh &mesh, const bke::pbvh::Node &node, Node &unode)
{
  PRF_scope(ProfileCategory::Editor);
  const bke::AttributeAccessor attributes = mesh.attributes();
  const VArraySpan<bool> hide_vert = *attributes.lookup<bool>(".hide_vert",
                                                              bke::AttrDomain::Point);
  if (hide_vert.is_empty()) {
    return;
  }

  const Span<int> verts = static_cast<const bke::pbvh::MeshNode &>(node).all_verts();
  for (const int i : verts.index_range()) {
    unode.vert_hidden[i].set(hide_vert[verts[i]]);
  }
}

static void store_face_visibility(const Mesh &mesh, Node &unode)
{
  PRF_scope(ProfileCategory::Editor);
  const bke::AttributeAccessor attributes = mesh.attributes();
  const VArraySpan<bool> hide_poly = *attributes.lookup<bool>(".hide_poly", bke::AttrDomain::Face);
  if (hide_poly.is_empty()) {
    unode.face_hidden.fill(false);
    return;
  }
  const Span<int> faces = unode.face_indices;
  for (const int i : faces.index_range()) {
    unode.face_hidden[i].set(hide_poly[faces[i]]);
  }
}

static void store_mask_mesh(const Mesh &mesh, Node &unode)
{
  PRF_scope(ProfileCategory::Editor);
  const bke::AttributeAccessor attributes = mesh.attributes();
  const VArraySpan mask = *attributes.lookup<float>(".sculpt_mask", bke::AttrDomain::Point);
  if (mask.is_empty()) {
    unode.mask.fill(0.0f);
  }
  else {
    gather_data_mesh(mask, unode.vert_indices.as_span(), unode.mask.as_mutable_span());
  }
}

static void store_mask_master(const SubdivCCG &ccg, const Mesh &mesh,
                              const MultiresModifierData *mmd, Node &unode)
{
  if (!mmd || ccg.level >= mmd->totlvl || mmd->totlvl < 1 || mmd->totlvl > 13) { return; }
  const auto *grids = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  for (const int grid : unode.grids) {
    if (grid < 0 || grid >= mesh.corners_num ||
        (grids && grids[grid].data && (grids[grid].level < 1 || grids[grid].level > 13))) {
      return;
    }
  }
  const int side = bke::subdiv::grid_size_from_level(mmd->totlvl);
  const int area = side * side;
  unode.mask_master.reinitialize(int64_t(unode.grids.size()) * area);
  for (const int i : unode.grids.index_range()) {
    MutableSpan<float> dst = unode.mask_master.as_mutable_span().slice(int64_t(i) * area, area);
    const GridPaintMask *grid = grids ? &grids[unode.grids[i]] : nullptr;
    if (!grid || !grid->data) { dst.fill(0.0f); }
    else if (grid->level == mmd->totlvl) { dst.copy_from(Span<float>(grid->data, area)); }
    else {
      /* Match the native mask evaluator for descriptors not promoted yet. */
      const int old_side = bke::subdiv::grid_size_from_level(grid->level);
      for (int y = 0; y < side; y++) {
        const int my = int(std::round(float(y) * float(old_side - 1) / float(side - 1)));
        for (int x = 0; x < side; x++) {
          const int mx = int(std::round(float(x) * float(old_side - 1) / float(side - 1)));
          dst[y * side + x] = grid->data[my * old_side + mx];
        }
      }
    }
  }
  unode.mask_master_side = side;
  unode.mask_master_level = mmd->totlvl;
}

static void store_mask_grids(const SubdivCCG &subdiv_ccg, Node &unode)
{
  PRF_scope(ProfileCategory::Editor);
  if (!subdiv_ccg.masks.is_empty()) {
    gather_data_grids(
        subdiv_ccg, subdiv_ccg.masks.as_span(), unode.grids, unode.mask.as_mutable_span());
  }
  else {
    unode.mask.fill(0.0f);
  }
}

static void store_color(const Mesh &mesh, const bke::pbvh::MeshNode &node, Node &unode)
{
  PRF_scope(ProfileCategory::Editor);
  const OffsetIndices<int> faces = mesh.faces();
  const Span<int> corner_verts = mesh.corner_verts();
  const GroupedSpan<int> vert_to_face_map = mesh.vert_to_face_map();
  const bke::GAttributeReader color_attribute = color::active_color_attribute(mesh);
  const GVArraySpan colors(*color_attribute);

  /* NOTE: even with loop colors we still store (derived)
   * vertex colors for original data lookup. */
  const Span<int> verts = node.verts();
  unode.col.reinitialize(verts.size());
  color::gather_colors_vert(
      faces, corner_verts, vert_to_face_map, colors, color_attribute.domain, verts, unode.col);

  if (color_attribute.domain == bke::AttrDomain::Corner) {
    for (const int face : node.faces()) {
      for (const int corner : faces[face]) {
        unode.corner_indices.append(corner);
      }
    }
    unode.loop_col.reinitialize(unode.corner_indices.size());
    color::gather_colors(colors, unode.corner_indices, unode.loop_col);
  }
}

static NodeGeometry *geometry_get(StepData &step_data)
{
  if (!step_data.geometry_original.is_initialized) {
    return &step_data.geometry_original;
  }

  BLI_assert(!step_data.geometry_modified.is_initialized);

  return &step_data.geometry_modified;
}

static void geometry_push(const Object &object)
{
  StepData *step_data = get_step_data();

  step_data->type = Type::Geometry;

  NodeGeometry *geometry = geometry_get(*step_data);
  store_geometry_data(geometry, object);
}

static void store_face_sets(const Mesh &mesh, Node &unode)
{
  PRF_scope(ProfileCategory::Editor);
  const bke::AttributeAccessor attributes = mesh.attributes();
  const VArraySpan face_sets = *attributes.lookup<int>(".sculpt_face_set", bke::AttrDomain::Face);
  if (face_sets.is_empty()) {
    unode.face_sets.fill(1);
  }
  else {
    gather_data_mesh(face_sets, unode.face_indices.as_span(), unode.face_sets.as_mutable_span());
  }
}

static void store_mask_master_mesh(const Object &object, const Mesh &mesh, Node &unode)
{
  const auto *mmd = bke::multires_layers::base_modifier(const_cast<Object &>(object));
  StepData *step = get_step_data();
  if (!mmd || !step || mmd->totlvl < 1 || mmd->totlvl > 13) { return; }
  /* A coarse vertex changes the mask interpolation over its incident faces.
   * Claim each corner grid once even when neighboring PBVH nodes share a face. */
  std::scoped_lock lock(step->nodes_mutex);
  const auto vertex_faces = mesh.vert_to_face_map();
  for (const int vertex : unode.vert_indices.as_span().take_front(unode.unique_verts_num)) {
    for (const int face : vertex_faces[vertex]) {
      for (const int corner : mesh.faces()[face]) {
        if (step->mask_master_claimed_grids.add(corner)) { unode.mask_master_grids.append(corner); }
      }
    }
  }
  const int side = bke::subdiv::grid_size_from_level(mmd->totlvl), area = side * side;
  const auto *grids = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  unode.mask_master.reinitialize(int64_t(unode.mask_master_grids.size()) * area);
  for (const int i : unode.mask_master_grids.index_range()) {
    auto dst = unode.mask_master.as_mutable_span().slice(int64_t(i) * area, area);
    const GridPaintMask *grid = grids ? &grids[unode.mask_master_grids[i]] : nullptr;
    if (!grid || !grid->data || grid->level < 1 || grid->level > 13) { dst.fill(0.0f);continue; }
    const int old_side = bke::subdiv::grid_size_from_level(grid->level);
    for (int y = 0; y < side; y++) {
      const int my = int(std::round(float(y) * float(old_side - 1) / float(side - 1)));
      for (int x = 0; x < side; x++) {
        const int mx = int(std::round(float(x) * float(old_side - 1) / float(side - 1)));
        dst[y * side + x] = grid->data[my * old_side + mx];
      }
    }
  }
  unode.mask_master_side = side;unode.mask_master_level = mmd->totlvl;
}

static void fill_node_data_mesh(const Depsgraph &depsgraph,
                                const Object &object,
                                const bke::pbvh::MeshNode &node,
                                const Type type,
                                Node &unode)
{
  const SculptSession &ss = *object.runtime->sculpt_session;
  const Mesh &mesh = *id_cast<Mesh *>(object.data);

  unode.vert_indices = node.all_verts();
  unode.unique_verts_num = node.verts().size();

  const int verts_num = unode.vert_indices.size();

  if (ELEM(type, Type::FaceSet, Type::HideFace)) {
    unode.face_indices = node.faces();
  }

  switch (type) {
    case Type::None:
      BLI_assert_unreachable();
      break;
    case Type::Position: {
      unode.position.reinitialize(verts_num);
      /* Needed for original data lookup. */
      unode.normal.reinitialize(verts_num);
      if (ss.deform_modifiers_active) {
        unode.orig_position.reinitialize(verts_num);
      }
      store_positions_mesh(depsgraph, object, unode);
      break;
    }
    case Type::HideVert: {
      unode.vert_hidden.resize(unode.vert_indices.size());
      store_vert_visibility_mesh(mesh, node, unode);
      break;
    }
    case Type::HideFace: {
      unode.face_hidden.resize(unode.face_indices.size());
      store_face_visibility(mesh, unode);
      break;
    }
    case Type::Mask: {
      unode.mask.reinitialize(verts_num);
      store_mask_mesh(mesh, unode);
      store_mask_master_mesh(object, mesh, unode);
      break;
    }
    case Type::Color: {
      store_color(mesh, node, unode);
      break;
    }
    case Type::DyntopoBegin:
    case Type::DyntopoEnd:
      /* Dyntopo should be handled elsewhere. */
      BLI_assert_unreachable();
      break;
    case Type::Geometry:
      /* See #geometry_push. */
      BLI_assert_unreachable();
      break;
    case Type::FaceSet: {
      unode.face_sets.reinitialize(unode.face_indices.size());
      store_face_sets(mesh, unode);
      break;
    }
  }
}

static void store_sculpt_layer_disps(const Object &object,
                                     Node &unode,
                                     const bool persistent_snapshot_valid)
{
  /* The snapshot-valid flag already selects the configured CCG/persistent path,
   * including the targeted L0 exception captured before the stroke. */
  if (!sculpt_layer_undo_persistent_enabled() || !persistent_snapshot_valid)
  {
    return;
  }
  const SculptSession &ss = *object.runtime->sculpt_session;
  if (!ss.multires_modifier) {
    return;
  }
  const MultiresModifierData &mmd = *ss.multires_modifier;
  if (mmd.totlvl <= 0 || !bke::multires_layers::base_has_visible_layers(mmd)) {
    return;
  }
  const MultiresSculptLayer *layer = bke::multires_layers::active(mmd);
  if (!layer || !layer->disps || layer->level != mmd.totlvl ||
      layer->grids_num != id_cast<const Mesh *>(object.data)->corners_num ||
      layer->grids_num <= 0 ||
      MEM_allocN_len(layer->disps) < size_t(layer->grids_num) * sizeof(MDisps))
  {
    return;
  }

  const int side = bke::subdiv::grid_size_from_level(layer->level);
  const int area = side * side;
  if (side < 2 || area <= 0) {
    return;
  }

  /* Validate every descriptor before allocating the undo payload. Sparse null payloads are valid
   * and represent an implicit all-zero grid. */
  for (const int grid : unode.grids) {
    if (grid < 0 || grid >= layer->grids_num || layer->disps[grid].level != layer->level ||
        layer->disps[grid].totdisp != area ||
        (layer->disps[grid].disps &&
         MEM_allocN_len(layer->disps[grid].disps) < size_t(area) * sizeof(float[3])))
    {
      return;
    }
  }

  /* Process-start opt-in; all nodes of one Undo step use the same format.
   * Keep the dense format as the control until native validation. */
  static const bool packed = []() {
    const char *env = std::getenv("BLENDER_SCULPT_UNDO_SPARSE_PAYLOAD_PERF04");
    return env && env[0] == '1' && env[1] == '\0';
  }();
  unode.sculpt_layer_presence.reinitialize(unode.grids.size());
  unode.sculpt_layer_grid_area = area;
  unode.sculpt_layer_packed = packed;
  int64_t stored_grids = 0;
  for (const int grid_i : unode.grids.index_range()) {
    const bool present = layer->disps[unode.grids[grid_i]].disps != nullptr;
    unode.sculpt_layer_presence[grid_i] = uint8_t(present);
    stored_grids += !packed || present;
  }
  unode.sculpt_layer_disps.reinitialize(stored_grids * int64_t(area));
  int64_t offset = 0;
  for (const int grid_i : unode.grids.index_range()) {
    const float (*src)[3] = layer->disps[unode.grids[grid_i]].disps;
    if (packed && !src) { continue; }
    MutableSpan<float3> dst = unode.sculpt_layer_disps.as_mutable_span().slice(offset, area);
    offset += area;
    if (src == nullptr) {
      dst.fill(float3(0.0f, 0.0f, 0.0f));
      continue;
    }
    for (const int i : dst.index_range()) {
      dst[i] = float3(src[i]);
    }
  }
}

static void fill_node_data_grids(const Object &object,
                                 const bke::pbvh::GridsNode &node,
                                 const Type type,
                                 Node &unode,
                                 const bool persistent_snapshot_valid)
{
  const SculptSession &ss = *object.runtime->sculpt_session;
  const Mesh &base_mesh = *id_cast<const Mesh *>(object.data);
  const SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;

  unode.grids = node.grids();

  const int grid_area = subdiv_ccg.grid_size * subdiv_ccg.grid_size;
  const int verts_num = unode.grids.size() * grid_area;

  if (ELEM(type, Type::FaceSet, Type::HideFace)) {
    bke::pbvh::node_face_indices_calc_grids(subdiv_ccg, node, unode.face_indices);
  }

  switch (type) {
    case Type::None:
      BLI_assert_unreachable();
      break;
    case Type::Position: {
      unode.position.reinitialize(verts_num);
      /* Needed for original data lookup. */
      unode.normal.reinitialize(verts_num);
      store_sculpt_layer_disps(object, unode, persistent_snapshot_valid);
      store_positions_grids(subdiv_ccg, unode);
      break;
    }
    case Type::HideVert: {
      store_vert_visibility_grids(subdiv_ccg, node, unode);
      break;
    }
    case Type::HideFace: {
      unode.face_hidden.resize(unode.face_indices.size());
      store_face_visibility(base_mesh, unode);
      break;
    }
    case Type::Mask: {
      unode.mask.reinitialize(verts_num);
      store_mask_grids(subdiv_ccg, unode);
      store_mask_master(subdiv_ccg, base_mesh, ss.multires_modifier, unode);
      break;
    }
    case Type::Color: {
      MultiresModifierData *mmd = ss.multires_modifier;
      /* The V04 brush captures exact master rectangles after calculating the
       * dab and before publication. A dense copy here scales with every sample
       * in each PBVH node, even for a very small brush. Keep the node's grid
       * indices for redraw and let the shared sparse snapshot own the colors. */
      if (color::polypaint_v04_enabled() && ss.cache && ss.cache->brush &&
          brush_type_is_paint(ss.cache->brush->sculpt_brush_type) && mmd &&
          mmd->sculpt_color_grids && mmd->sculpt_color_grids_num == subdiv_ccg.grids_num &&
          mmd->sculpt_color_level >= std::max(1, int(mmd->sculptlvl)) &&
          base_mesh.active_color_attribute &&
          STREQ(mmd->sculpt_color_attribute, base_mesh.active_color_attribute))
      {
        break;
      }
      /* The first color stroke may materialize a previously implicit grid.
       * Capture presence separately, so Undo returns to the base attribute. */
      if (!mmd || mmd->totlvl < 1 || mmd->totlvl > 13) {
        break;
      }
      if (mmd->sculpt_color_grids &&
          mmd->sculpt_color_grids_num != subdiv_ccg.grids_num)
      {
        break;
      }
      if (mmd->sculpt_color_grids && mmd->sculpt_color_level < mmd->totlvl &&
          (bke::multires_layers::polypaint_lazy_master_enabled() ?
               mmd->sculpt_color_level < mmd->sculptlvl :
               !bke::multires_layers::polypaint_resample(*mmd, mmd->totlvl)))
      {
        break;
      }
      const int master_level = mmd->sculpt_color_grids ? mmd->sculpt_color_level :
                                                             mmd->totlvl;
      unode.grid_color_side = bke::subdiv::grid_size_from_level(master_level);
      const int master_area = unode.grid_color_side * unode.grid_color_side;
      unode.col.reinitialize(unode.grids.size() * master_area);
      const char *fast_env = std::getenv("BLENDER_SCULPT_POLYPAINT_UNDO_COPY_V3");
      const bool fast_copy = !fast_env || fast_env[0] != '0';
      /* Absent slots are never read: restore fills them before Redo can read
       * them, and original-color lookup rejects any missing presence bit.
       * Dense slots are overwritten in full. Avoid touching every page twice. */
      if (!fast_copy) unode.col.fill(float4(0.0f));
      unode.grid_color_present.resize(unode.grids.size());
      for (const int i : unode.grids.index_range()) {
        const float (*colors)[4] = bke::multires_layers::polypaint_grid(*mmd, unode.grids[i]);
        if (!colors) {
          unode.grid_color_present[i].set(false);
          continue;
        }
        unode.grid_color_present[i].set(true);
        if (fast_copy) {
          static_assert(sizeof(float4) == sizeof(float[4]));
          std::memcpy(unode.col.data() + i * master_area, colors,
                      size_t(master_area) * sizeof(float4));
        }
        else {
          for (int p = 0; p < master_area; p++) {
            unode.col[i * master_area + p] = float4(colors[p]);
          }
        }
      }
      break;
    }
    case Type::DyntopoBegin:
    case Type::DyntopoEnd:
      /* Dyntopo should be handled elsewhere. */
      BLI_assert_unreachable();
      break;
    case Type::Geometry:
      /* See #geometry_push. */
      BLI_assert_unreachable();
      break;
    case Type::FaceSet: {
      unode.face_sets.reinitialize(unode.face_indices.size());
      store_face_sets(base_mesh, unode);

      MultiresModifierData *mmd = ss.multires_modifier;
      if (mmd && mmd->totlvl > 0 &&
          bke::multires_layers::faceset_ensure_from_mesh(*mmd, base_mesh, mmd->totlvl))
      {
        unode.grid_face_set_side = bke::subdiv::grid_size_from_level(mmd->sculpt_face_set_level);
        const int master_area = unode.grid_face_set_side * unode.grid_face_set_side;
        const char *compact = std::getenv("BLENDER_MULTIRES_FACESETS_COMPACT_UNDO_V17");
        if (compact && compact[0] == '1' && compact[1] == '\0') {
          bool valid = true;
          for (const int grid : unode.grids) {
            if (grid < 0 || grid >= mmd->sculpt_face_set_grids_num) {
              valid = false;
              break;
            }
            const auto &stored = mmd->sculpt_face_set_grids[grid];
            if (stored.storage_version != 0 || stored.level != mmd->sculpt_face_set_level ||
                (stored.ids ? stored.totid != master_area : stored.totid != 0)) {
              valid = false;
              break;
            }
          }
          if (valid) {
            auto snapshot = std::make_unique<FaceSetGridUndoV17>();
            snapshot->grids.resize(unode.grids.size());
            for (const int i : unode.grids.index_range()) {
              const auto &stored = mmd->sculpt_face_set_grids[unode.grids[i]];
              snapshot->capture(i, stored);
            }
            unode.grid_face_sets_v17 = std::move(snapshot);
            break;
          }
        }
        unode.grid_face_sets.reinitialize(int64_t(unode.grids.size()) * master_area);

        int64_t offset = 0;
        for (const int grid : unode.grids) {
          const int *ids = bke::multires_layers::faceset_grid(*mmd, grid);
          const MultiresFaceSetGrid &stored = mmd->sculpt_face_set_grids[grid];
          if (ids) {
            std::copy_n(ids, master_area, unode.grid_face_sets.data() + offset);
          }
          else {
            std::fill_n(unode.grid_face_sets.data() + offset, master_area, stored.uniform_id);
          }
          offset += master_area;
        }
      }
      break;
    }
  }
}

/**
 * Dynamic topology stores only one undo node per stroke, regardless of the number of
 * bke::pbvh::Tree nodes modified.
 */
BLI_NOINLINE static void bmesh_push(const Object &object,
                                    const bke::pbvh::BMeshNode *node,
                                    Type type)
{
  StepData *step_data = get_step_data();
  const SculptSession &ss = *object.runtime->sculpt_session;

  std::scoped_lock lock(step_data->nodes_mutex);

  if (step_data->nodes.is_empty()) {
    /* We currently need to append data here so that the overall undo system knows to indicate that
     * data should be flushed to the memfile */
    /* TODO: Once we store entering Sculpt Mode as a specific type of action, we can remove this
     * call. */
    step_data->nodes.append(std::make_unique<Node>());

    step_data->type = type;

    if (type == Type::DyntopoEnd) {
      step_data->bmesh.bm_entry = BM_log_entry_add(ss.bm_log);
      BM_log_before_all_removed(ss.bm, ss.bm_log);
    }
    else if (type == Type::DyntopoBegin) {
      /* Store a copy of the mesh's current vertices, loops, and
       * faces. A full copy like this is needed because entering
       * dynamic-topology immediately does topological edits
       * (converting faces to triangles) that the BMLog can't
       * fully restore from. */
      NodeGeometry *geometry = &step_data->bmesh.geometry_enter;
      store_geometry_data(geometry, object);

      step_data->bmesh.bm_entry = BM_log_entry_add(ss.bm_log);
      BM_log_all_added(ss.bm, ss.bm_log);
    }
    else {
      step_data->bmesh.bm_entry = BM_log_entry_add(ss.bm_log);
    }
  }

  if (node) {
    const int cd_vert_mask_offset = CustomData_get_offset_named(
        &ss.bm->vdata, CD_PROP_FLOAT, ".sculpt_mask");

    /* The vertices and node aren't changed, though pointers to them are stored in the log. */
    bke::pbvh::BMeshNode *node_mut = const_cast<bke::pbvh::BMeshNode *>(node);

    switch (type) {
      case Type::None:
        BLI_assert_unreachable();
        break;
      case Type::Position:
      case Type::Mask:
        /* Before any vertex values get modified, ensure their
         * original positions are logged. */
        for (BMVert *vert : BKE_pbvh_bmesh_node_unique_verts(node_mut)) {
          BM_log_vert_before_modified(ss.bm_log, vert, cd_vert_mask_offset);
        }
        for (BMVert *vert : BKE_pbvh_bmesh_node_other_verts(node_mut)) {
          BM_log_vert_before_modified(ss.bm_log, vert, cd_vert_mask_offset);
        }
        break;

      case Type::HideFace:
      case Type::HideVert: {
        for (BMVert *vert : BKE_pbvh_bmesh_node_unique_verts(node_mut)) {
          BM_log_vert_before_modified(ss.bm_log, vert, cd_vert_mask_offset);
        }
        for (BMVert *vert : BKE_pbvh_bmesh_node_other_verts(node_mut)) {
          BM_log_vert_before_modified(ss.bm_log, vert, cd_vert_mask_offset);
        }

        for (BMFace *f : BKE_pbvh_bmesh_node_faces(node_mut)) {
          BM_log_face_modified(ss.bm_log, f);
        }
        break;
      }

      case Type::DyntopoBegin:
      case Type::DyntopoEnd:
      case Type::Geometry:
      case Type::FaceSet:
      case Type::Color:
        break;
    }
  }
}

/**
 * Add an undo node for the bke::pbvh::Tree node to the step's storage. If the node was
 * newly created and needs to be filled with data, set \a r_new to true.
 */
static Node *ensure_node(StepData &step_data, const bke::pbvh::Node &node, bool &r_new)
{
  std::scoped_lock lock(step_data.nodes_mutex);
  r_new = false;
  std::unique_ptr<Node> &unode = step_data.undo_nodes_by_pbvh_node.lookup_or_add_cb(&node, [&]() {
    std::unique_ptr<Node> new_unode = std::make_unique<Node>();
    r_new = true;
    return new_unode;
  });
  return unode.get();
}

void push_node(const Depsgraph &depsgraph,
               const Object &object,
               const bke::pbvh::Node *node,
               const Type type)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  if (ss.bm || ELEM(type, Type::DyntopoBegin, Type::DyntopoEnd)) {
    bmesh_push(object, static_cast<const bke::pbvh::BMeshNode *>(node), type);
    return;
  }

  StepData *step_data = get_step_data();
  BLI_assert(ELEM(step_data->type, Type::None, type));
  step_data->type = type;

  bool newly_added;
  Node *unode = ensure_node(*step_data, *node, newly_added);
  if (!newly_added) {
    /* The node was already filled with data for this undo step. */
    return;
  }

  ss.needs_flush_to_id = true;

  switch (pbvh.type()) {
    case bke::pbvh::Type::Mesh:
      fill_node_data_mesh(
          depsgraph, object, static_cast<const bke::pbvh::MeshNode &>(*node), type, *unode);
      break;
    case bke::pbvh::Type::Grids:
      fill_node_data_grids(object,
                           static_cast<const bke::pbvh::GridsNode &>(*node),
                           type,
                           *unode,
                           step_data->layer_persistent_snapshot_valid);
      break;
    case bke::pbvh::Type::BMesh:
      BLI_assert_unreachable();
      break;
  }
}

void push_nodes(const Depsgraph &depsgraph,
                Object &object,
                const IndexMask &node_mask,
                const Type type)
{
  PRF_scope(ProfileCategory::Editor);
  SculptSession &ss = *object.runtime->sculpt_session;

  ss.needs_flush_to_id = true;

  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  if (ss.bm || ELEM(type, Type::DyntopoBegin, Type::DyntopoEnd)) {
    const Span<bke::pbvh::BMeshNode> nodes = pbvh.nodes<bke::pbvh::BMeshNode>();
    node_mask.foreach_index([&](const int i) { bmesh_push(object, &nodes[i], type); });
    return;
  }

  StepData *step_data = get_step_data();
  BLI_assert(ELEM(step_data->type, Type::None, type));
  step_data->type = type;

  switch (pbvh.type()) {
    case bke::pbvh::Type::Mesh: {
      const Span<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
      Vector<std::pair<const bke::pbvh::MeshNode *, Node *>, 32> nodes_to_fill;
      node_mask.foreach_index([&](const int i) {
        bool newly_added;
        Node *unode = ensure_node(*step_data, nodes[i], newly_added);
        if (newly_added) {
          nodes_to_fill.append({&nodes[i], unode});
        }
      });
      threading::parallel_for(nodes_to_fill.index_range(), 1, [&](const IndexRange range) {
        for (const auto &[node, unode] : nodes_to_fill.as_span().slice(range)) {
          fill_node_data_mesh(depsgraph, object, *node, type, *unode);
        }
      });
      break;
    }
    case bke::pbvh::Type::Grids: {
      const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
      Vector<std::pair<const bke::pbvh::GridsNode *, Node *>, 32> nodes_to_fill;
      node_mask.foreach_index([&](const int i) {
        bool newly_added;
        Node *unode = ensure_node(*step_data, nodes[i], newly_added);
        if (newly_added) {
          nodes_to_fill.append({&nodes[i], unode});
        }
      });
      threading::parallel_for(nodes_to_fill.index_range(), 1, [&](const IndexRange range) {
        for (const auto &[node, unode] : nodes_to_fill.as_span().slice(range)) {
          fill_node_data_grids(
              object, *node, type, *unode, step_data->layer_persistent_snapshot_valid);
        }
      });
      break;
    }
    case bke::pbvh::Type::BMesh: {
      BLI_assert_unreachable();
      break;
    }
  }
}

static void save_active_attribute(Object &object, SculptAttrRef *attr)
{
  Mesh *mesh = BKE_object_get_original_mesh(&object);
  attr->was_set = true;
  attr->domain = NO_ACTIVE_LAYER;
  attr->name[0] = 0;
  if (!mesh) {
    return;
  }
  const char *name = mesh->active_color_attribute;
  const bke::AttributeAccessor attributes = mesh->attributes();
  const std::optional<bke::AttributeMetaData> meta_data = attributes.lookup_meta_data(name);
  if (!bke::mesh::is_color_attribute(meta_data)) {
    return;
  }
  attr->domain = meta_data->domain;
  STRNCPY_UTF8(attr->name, name);
  attr->type = *bke::attr_type_to_custom_data_type(meta_data->data_type);
}

/**
 * Does not save topology counts, as that data is unneeded for full geometry pushes and
 * requires the PBVH to exist.
 */
static void save_common_data(Object &ob,
                             SculptUndoStep *us,
                             const MultiresModifierData *metadata_modifier = nullptr)
{
  us->data.object_name = ob.id.name;
  if (!metadata_modifier && ob.runtime->sculpt_session && ob.runtime->sculpt_session->subdiv_ccg &&
      ob.runtime->sculpt_session->multires_modifier &&
      (sculpt_layer_undo_ccg_enabled() || sculpt_layer_undo_frame_enabled() ||
       sculpt_layer_undo_persistent_enabled() ||
       !bke::multires_layers::base_has_visible_layers(
           *ob.runtime->sculpt_session->multires_modifier)))
  {
    for (ModifierData &md : ob.modifiers) {
      if (md.type != eModifierType_Multires ||
          &md != &ob.runtime->sculpt_session->multires_modifier->modifier)
      {
        continue;
      }
      const auto &mmd = *reinterpret_cast<MultiresModifierData *>(&md);
      if (mmd.sculpt_layers.is_empty()) {
        break;
      }
      us->data.native_multires_base_undo =
          !bke::multires_layers::base_has_visible_layers(mmd);
      us->data.layer_frame_modifier = md.name;
      us->data.layer_frame_active = mmd.sculpt_layer_active;
      us->data.layer_frame_level = mmd.sculptlvl;
      us->data.layer_frame_top_level = mmd.totlvl;
      const SubdivCCG &ccg = *ob.runtime->sculpt_session->subdiv_ccg;
      const MultiresSculptLayer *active_layer = bke::multires_layers::active(mmd);
      if (active_layer && active_layer->base_deltas && mmd.sculptlvl == mmd.totlvl &&
          ccg.level == mmd.totlvl) {
        for (int i = 0; i < active_layer->base_verts_num; i++) {
          const float *delta = active_layer->base_deltas[i];
          if (delta[0] != 0.0f || delta[1] != 0.0f || delta[2] != 0.0f) {
            us->data.layer_l0_persistent = true;
            break;
          }
        }
      }
      const auto &detail = layer_detail_v01::state();
      const auto &smooth = layer_delta_smooth_v01::state();
      /* Layer payload and displayed coordinates must form one Undo transaction,
       * including unit-weight native strokes after switching layer or isolation.
       * Only touched PBVH nodes are captured by store_sculpt_layer_disps(). */
      const bool recording_native_layer = active_layer &&
          !(mmd.flags & eMultiresModifierFlag_UseSculptBaseMesh) &&
          bke::multires_layers::can_record(mmd, *id_cast<Mesh *>(ob.data));
      const bool isolated_layer_stroke =
          (detail.object == &ob && !detail.others.is_empty()) ||
          (smooth.object == &ob && smooth.ccg == &ccg && smooth.ready) || recording_native_layer;
      us->data.layer_detail_persistent = isolated_layer_stroke &&
          mmd.sculptlvl == mmd.totlvl && ccg.level == mmd.totlvl;
      us->data.layer_persistent_snapshot_valid =
          (!sculpt_layer_undo_ccg_enabled() || us->data.layer_l0_persistent ||
           us->data.layer_detail_persistent) &&
          !us->data.native_multires_base_undo &&
          mmd.sculptlvl == mmd.totlvl &&
          ccg.level == mmd.totlvl && !ccg.dirty.coords && !ccg.dirty.hidden &&
          !ccg.dirty.masks;
      for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
        us->data.layer_frame.append({layer.name, layer.strength,
                                    (layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0,
                                    layer.sculpt_uid});
      }
      break;
    }
  }


  if (metadata_modifier || sculpt_layer_undo_metadata_enabled()) {
    for (ModifierData &md : ob.modifiers) {
      if (md.type != eModifierType_Multires ||
          (metadata_modifier && &md != &metadata_modifier->modifier)) {
        continue;
      }
      const auto &mmd = reinterpret_cast<const MultiresModifierData &>(md);
      if (mmd.sculpt_layers.is_empty()) {
        continue;
      }
      us->data.layer_metadata_modifier = md.name;
      if (const MultiresSculptLayer *active = bke::multires_layers::active(mmd)) {
        us->data.layer_metadata_active_name = active->name;
        us->data.layer_metadata_active_uid = active->sculpt_uid;
      }
      for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
        us->data.layer_metadata.append({layer.name, layer.strength,
                                        (layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0,
                                        layer.group_id,
                                        layer.group_flag,
                                        layer.group_name, layer.sculpt_uid,
                                     (layer.flag & MULTIRES_SCULPT_LAYER_GROUP_SAVED_VISIBLE) != 0});
      }
      break;
    }
  }



  if (!us->active_color_start.was_set) {
    save_active_attribute(ob, &us->active_color_start);
  }

  /* Set end attribute in case push_end is not called,
   * so we don't end up with corrupted state.
   */
  if (!us->active_color_end.was_set) {
    save_active_attribute(ob, &us->active_color_end);
    us->active_color_end.was_set = false;
  }

  const SculptSession &ss = *ob.runtime->sculpt_session;

  us->data.pivot_pos = ss.pivot_pos;
  us->data.pivot_rot = ss.pivot_rot;

  if (const KeyBlock *key = BKE_keyblock_from_object(&ob)) {
    us->data.active_shape_key_name = key->name;
  }
}

/* SCULPT_LAYER_FIRST_STROKE_ANCHOR_V41
 * Sculpt decodes the current step when undoing. If its preceding visible state
 * is a Memfile, even a successful local position swap is followed by a full
 * Memfile decode. Create a native Type::None boundary BEFORE any stroke edits,
 * using the same history name as the post-Add or Set Active Modifier checkpoint. Keep the checkpoint
 * as an internal step, so undoing Add and redoing it still read all scene IDs.
 * No global snapshot, high-resolution copy, or flush is created here. */
static bool sculpt_layer_first_stroke_anchor_eligible(const UndoStack &ustack,
                                                       const Object &ob,
                                                       const char *&r_reason)
{
  const UndoStep *checkpoint = ustack.step_active;
  /* OPEN_FILE_UNDO_ANCHOR_V01: only the actual initial Memfile root.
   * Its persistent payload is already captured in Original. Add a native,
   * metadata-only Sculpt boundary; do not resnapshot or retain extra geometry. */
  const char *open_env = std::getenv("BLENDER_SCULPT_OPEN_FILE_ANCHOR");
  const bool open_file_root = (!open_env || open_env[0] != '0') &&
      checkpoint && checkpoint->prev == nullptr && std::string(checkpoint->name) == "Original";
  if (ustack.step_init) {
    r_reason = "ENCODE_IN_PROGRESS";
    return false;
  }
  if (ustack.group_level != 0) {
    r_reason = "UNDO_GROUP";
    return false;
  }
  if (!checkpoint || checkpoint->type != BKE_UNDOSYS_TYPE_MEMFILE || checkpoint->skip ||
      (!checkpoint->prev && !open_file_root))
  {
    r_reason = "HISTORY_STATE";
    return false;
  }
  if (checkpoint != ustack.step_active_memfile) {
    r_reason = "CHECKPOINT_NOT_ACTIVE";
    return false;
  }
  /* Any written metadata/global checkpoint needs a native Sculpt boundary
   * before its first stroke, including Sculpt Level changes. The checkpoint
   * remains in history for full-scene Undo/Redo; no geometry is copied here. */
  const bool metadata_checkpoint = !open_file_root && checkpoint->prev != nullptr;
  /* A new stroke already discards redo via push_init_with_type. Let that same
   * function discard it when inserting the boundary; the active checkpoint is
   * retained. Rejecting checkpoint->next prevented this after a first Undo. */
  if (ob.type != OB_MESH || !(ob.mode & OB_MODE_SCULPT) || ob.id.lib || !ob.data ||
      ID_REAL_USERS(ob.data) != 1 || (ob.id.recalc & ID_RECALC_GEOMETRY))
  {
    r_reason = "OBJECT";
    return false;
  }
  const Mesh &mesh = *id_cast<const Mesh *>(ob.data);
  const SculptSession *ss = ob.runtime->sculpt_session;
  const SubdivCCG *ccg = ss ? ss->subdiv_ccg : nullptr;
  const bke::pbvh::Tree *pbvh = bke::object::pbvh_get(ob);
  /* Keep a live BMLog across the first stroke after a global checkpoint.
   * Decoding that checkpoint during stroke Undo replaces the session/log and
   * leaves the stroke's topology entry disconnected for Redo. */
  if (!mesh.id.lib && ss && ss->bm && ss->bm_log && !ss->filter_cache &&
      !ss->expand_cache && pbvh && pbvh->type() == bke::pbvh::Type::BMesh &&
      G_MAIN && G_MAIN->is_memfile_undo_written)
  {
    r_reason = "READY_DYNTOPO";
    return true;
  }
  if (mesh.id.lib || !ss || ss->bm || ss->filter_cache || ss->expand_cache ||
      !ccg || !pbvh || pbvh->type() != bke::pbvh::Type::Grids ||
      ccg->dirty.coords || ccg->dirty.hidden || ccg->dirty.masks ||
      ss->deform_modifiers_active || ss->shapekey_active)
  {
    r_reason = "SCULPT_STATE";
    return false;
  }
  const MultiresModifierData *mmd = nullptr;
  for (const ModifierData &md : ob.modifiers) {
    if (!(md.mode & eModifierMode_Realtime) || (md.mode & eModifierMode_DisableTemporary)) {
      continue;
    }
    if (md.type != eModifierType_Multires || mmd) {
      r_reason = "MODIFIER_STACK";
      return false;
    }
    mmd = reinterpret_cast<const MultiresModifierData *>(&md);
  }
  if (!mmd || mmd != ss->multires_modifier || mmd->totlvl <= 0 ||
      mmd->sculptlvl < 1 || mmd->sculptlvl > mmd->totlvl || ccg->level != mmd->sculptlvl ||
      ccg->grids_num != mesh.corners_num ||
      ccg->grid_size != bke::subdiv::grid_size_from_level(mmd->sculptlvl) ||
      ccg->grid_area != ccg->grid_size * ccg->grid_size ||
      ccg->positions.size() != int64_t(ccg->grids_num) * ccg->grid_area ||
      mmd->sculpt_displacement_enabled || mmd->sculpt_shrinkwrap_enabled ||
      mmd->sculpt_layers.is_empty() ||
      (!open_file_root && !metadata_checkpoint &&
       mmd->sculpt_layer_active != mmd->sculpt_layers.count() - 1))
  {
    r_reason = "MULTIRES_FRAME";
    return false;
  }
  const MultiresSculptLayer *layer = bke::multires_layers::active(*mmd);
  if (!layer || !bke::multires_layers::is_effective(*layer) ||
      (!metadata_checkpoint && !open_file_root &&
       (layer->base_deltas || layer->base_verts_num != 0)) ||
      layer->level != mmd->totlvl || !layer->disps ||
      layer->grids_num != ccg->grids_num)
  {
    r_reason = "NEW_LAYER";
    return false;
  }
  if (metadata_checkpoint) {
    if (!G_MAIN || !G_MAIN->is_memfile_undo_written ||
        !bke::multires_layers::can_record(*mmd, mesh)) {
      r_reason = "METADATA_CHECKPOINT_FRAME";
      return false;
    }
    r_reason = "READY_METADATA_FRAME";
    return true;
  }
  if (open_file_root) {
    /* An opened file can have an occupied layer at any valid stack position.
     * Keep every frame/ownership/runtime check above, and validate the stored
     * descriptors through can_record. Never scan/copy dense sample arrays. */
    if (!G_MAIN || !G_MAIN->is_memfile_undo_written) {
      r_reason = "OPEN_FILE_CHECKPOINT_NOT_WRITTEN";
      return false;
    }
    if (!bke::multires_layers::can_record(*mmd, mesh)) {
      r_reason = "OPEN_FILE_FRAME";
      return false;
    }
    r_reason = "READY_OPEN_FILE";
    return true;
  }
  /* A newly added sparse layer has no payload. Check descriptors only; never
   * scan or allocate high-resolution samples in the pre-stroke path. */
  for (int grid = 0; grid < layer->grids_num; grid++) {
    if (layer->disps[grid].disps || layer->disps[grid].level != mmd->totlvl ||
        layer->disps[grid].totdisp != ccg->grid_area)
    {
      r_reason = "LAYER_NOT_EMPTY_SPARSE";
      return false;
    }
  }
  r_reason = "READY";
  return true;
}

static void sculpt_layer_first_stroke_anchor_ensure(UndoStack &ustack, Object &ob)
{
  const char *env = std::getenv("BLENDER_SCULPT_FIRST_STROKE_ANCHOR");
  if (env && env[0] == '0') {
    return;
  }
  const double anchor_start = BLI_time_now_seconds();
  const char *reason = nullptr;
  if (!sculpt_layer_first_stroke_anchor_eligible(ustack, ob, reason)) {
    const char *open_env = std::getenv("BLENDER_SCULPT_OPEN_FILE_ANCHOR");
    const bool trace_open = open_env && open_env[0] == '1' && open_env[1] == '\0';
    if (ustack.step_active && ustack.step_active->type == BKE_UNDOSYS_TYPE_MEMFILE &&
        (std::string(ustack.step_active->name) == "Add Sculpt Layer" ||
         std::string(ustack.step_active->name) == "Set Active Modifier" ||
         (trace_open && std::string(ustack.step_active->name) == "Original")))
    {
      std::printf("[LAYER_UNDO_ANCHOR] mode=SKIP reason=%s\n", reason);
      std::fflush(stdout);
    }
    return;
  }
  const bool open_file_root = std::string(reason) == "READY_OPEN_FILE";
  UndoStep *checkpoint = ustack.step_active;
  SculptUndoStep *anchor = reinterpret_cast<SculptUndoStep *>(
      BKE_undosys_step_push_init_with_type(
          &ustack, nullptr, checkpoint->name, BKE_UNDOSYS_TYPE_SCULPT));
  if (!anchor) {
    return;
  }
  save_common_data(ob, anchor);
  save_active_attribute(ob, &anchor->active_color_end);
  if (const SubdivCCG *ccg = ob.runtime->sculpt_session->subdiv_ccg) {
    anchor->data.grids.grids_num = ccg->grids_num;
    anchor->data.grids.grid_size = ccg->grid_size;
  }
  anchor->data.layer_add_boundary_anchor = true;

  const eUndoPushReturn result = BKE_undosys_step_push(&ustack, nullptr, nullptr);
  if ((result & UNDO_PUSH_RET_SUCCESS) && ustack.step_active == &anchor->step &&
      anchor->step.prev == checkpoint && ustack.step_active_memfile == checkpoint)
  {
    /* Replace the visible Add state, not the global checkpoint itself. The
     * first stroke now undoes onto this native boundary. Crossing back before
     * Add still decodes the retained Memfile and the earlier scene checkpoint. */
    checkpoint->skip = true;
    if (open_file_root) {
      std::printf("[LAYER_OPEN_FILE_ANCHOR_V01] mode=CREATE checkpoint=Original grids=%d geometry_copies=0 total=%.3fms\n",
                  anchor->data.grids.grids_num,
                  (BLI_time_now_seconds() - anchor_start) * 1000.0);
      std::fflush(stdout);
    }
    std::printf("[LAYER_UNDO_ANCHOR] mode=CREATE version=4.1 checkpoint=%s grids=%d total=%.3fms\n",
                checkpoint->name, anchor->data.grids.grids_num,
                (BLI_time_now_seconds() - anchor_start) * 1000.0);
    std::fflush(stdout);
  }
}

void push_begin_ex(const Scene & /*scene*/, Object &ob, const char *name)
{
  blender::bke::sculpt_cold_v01::Scope cold_trace("undo.push_begin", &ob);
  UndoStack *ustack = ED_undo_stack_get();
  if (blender::bke::sculpt_cold_v01::path()) {
    blender::bke::sculpt_cold_v01::event("UNDO_INPUT", "object=%p active=%s memfile=%d init=%d",
      static_cast<void *>(&ob), ustack->step_active ? ustack->step_active->name : "<none>",
      int(ustack->step_active && ustack->step_active->type == BKE_UNDOSYS_TYPE_MEMFILE),
      int(ustack->step_init != nullptr));
  }
  if (!ustack->sculpt_python_no_undo) {
    sculpt_layer_first_stroke_anchor_ensure(*ustack, ob);
  }
  cold_trace.mark("first_stroke_anchor");

  /* If possible, we need to tag the object and its geometry data as 'changed in the future' in
   * the previous undo step if it's a memfile one. */
  ED_undosys_stack_memfile_id_changed_tag(ustack, &ob.id);
  ED_undosys_stack_memfile_id_changed_tag(ustack, ob.data);

  /* Special case, we never read from this. */
  bContext *C = nullptr;

  SculptUndoStep *us = reinterpret_cast<SculptUndoStep *>(
      BKE_undosys_step_push_init_with_type(ustack, C, name, BKE_UNDOSYS_TYPE_SCULPT));

  const SculptSession &ss = *ob.runtime->sculpt_session;
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(ob);

  cold_trace.mark("undo_step_allocate");
  save_common_data(ob, us);
  cold_trace.mark("save_common_metadata");
  us->data.live_node_owner = &ob;
  us->data.live_node_owner_uid = ob.id.session_uid;
  us->data.live_node_data = ob.data;
  us->data.live_node_data_uid = ob.data ? ob.data->session_uid : 0;
  us->data.live_node_session = &ss;
  us->data.live_node_tree = &pbvh;
  us->data.live_node_partition = pbvh.partition_generation();

  switch (pbvh.type()) {
    case bke::pbvh::Type::Mesh: {
      const Mesh &mesh = *id_cast<const Mesh *>(ob.data);
      us->data.mesh.verts_num = mesh.verts_num;
      us->data.mesh.corners_num = mesh.corners_num;
      /* Color Undo must not materialize geometric layer deltas on the cage.
       * The Color step stores the base attribute and its own HR color snapshot. */
      const bool color_only_v04 = color::polypaint_v04_enabled() && ss.cache &&
          ss.cache->brush && brush_type_is_paint(ss.cache->brush->sculpt_brush_type);
      if (MultiresSculptLayer *layer = color_only_v04 ? nullptr :
              bke::multires_layers::base_recording_layer(ob)) {
        if (bke::multires_layers::base_deltas_ensure(*layer, mesh.verts_num)) {
          us->data.base_modifier_name = bke::multires_layers::base_modifier(ob)->modifier.name;
          us->data.base_layer_name = layer->name;
          us->data.base_layer_uid = layer->sculpt_uid;
          us->data.base_layer_deltas = Array<float3>(
              Span(reinterpret_cast<const float3 *>(layer->base_deltas), layer->base_verts_num));
        }
      }
      break;
    }
    case bke::pbvh::Type::Grids: {
      us->data.grids.grids_num = ss.subdiv_ccg->grids_num;
      us->data.grids.grid_size = ss.subdiv_ccg->grid_size;
      break;
    }
    case bke::pbvh::Type::BMesh: {
      break;
    }
  }
}

void push_pivot_begin(Object &ob, const wmOperator *op)
{
  UndoStack *ustack = ED_undo_stack_get();
  SculptUndoStep *us = reinterpret_cast<SculptUndoStep *>(
      BKE_undosys_step_push_init_with_type(ustack, nullptr, op->type->name, BKE_UNDOSYS_TYPE_SCULPT));
  us->data.object_name = ob.id.name;
  us->data.pivot_only = true;
  const SculptSession &ss = *ob.runtime->sculpt_session;
  us->data.pivot_pos = ss.pivot_pos;
  us->data.pivot_rot = ss.pivot_rot;
  save_active_attribute(ob, &us->active_color_start);
  save_active_attribute(ob, &us->active_color_end);
}

void push_begin(const Scene &scene, Object &ob, const wmOperator *op)
{
  push_begin_ex(scene, ob, op->type->name);
}

bool push_layer_metadata_begin(Object &ob, MultiresModifierData &mmd, const wmOperator *op)
{
  UndoStack *ustack = ED_undo_stack_get();
  if (!ustack || ustack->step_init || mmd.sculpt_layers.is_empty() ||
      !undo_layer_stack_identity_valid(mmd)) {
    return false;
  }
  SculptUndoStep *us = reinterpret_cast<SculptUndoStep *>(
      BKE_undosys_step_push_init_with_type(
          ustack, nullptr, op->type->name, BKE_UNDOSYS_TYPE_SCULPT, true));
  if (!us) {
    return false;
  }
  us->data.layer_metadata_only = true;
  save_common_data(ob, us, &mmd);
  if (us->data.layer_metadata.is_empty()) {
    BKE_undosys_step_cancel_pending(ustack, &us->step, BKE_UNDOSYS_TYPE_SCULPT);
    return false;
  }
  return true;
}

bool capture_deleted_layer_group(MultiresModifierData &mmd, const int group_id)
{
  StepData *step_data = get_pending_step_data();
  if (!step_data || step_data->layer_metadata_modifier != mmd.modifier.name ||
      group_id <= 0 || !step_data->layer_deleted_group.is_empty()) {
    return false;
  }
  int index = 0;
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.group_id == group_id) {
      MultiresSculptLayer *clone = bke::multires_layers::clone_detached(layer);
      if (!clone) {
        step_data->layer_deleted_group.clear();
        return false;
      }
      step_data->layer_deleted_group.append({index, clone});
    }
    index++;
  }
  if (step_data->layer_deleted_group.is_empty()) {
    return false;
  }
  if (const MultiresSculptLayer *active = bke::multires_layers::active(mmd)) {
    step_data->layer_deleted_active_name = active->name;
    step_data->layer_deleted_active_uid = active->sculpt_uid;
  }
  return true;
}

bool capture_layer_group_merge(MultiresModifierData &mmd, const int group_id)
{
  StepData *step_data = get_pending_step_data();
  if (!step_data || step_data->layer_metadata_modifier != mmd.modifier.name ||
      group_id <= 0 || !step_data->layer_merged_group.is_empty()) {
    return false;
  }
  int index = 0;
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.group_id == group_id) {
      MultiresSculptLayer *clone = bke::multires_layers::clone_detached(layer);
      if (!clone) {
        step_data->layer_merged_group.clear();
        return false;
      }
      step_data->layer_merged_group.append({index, clone});
    }
    index++;
  }
  if (step_data->layer_merged_group.size() < 2) {
    step_data->layer_merged_group.clear();
    return false;
  }
  /* The merge retains the last member's identity and the group's name. */
  const auto &first = *step_data->layer_merged_group.first().layer;
  const auto &last = *step_data->layer_merged_group.last().layer;
  const char *merged_name = first.group_name[0] ? first.group_name : "Merged Group";
  for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
    if (layer.group_id != group_id && undo_layer_matches(layer, last.sculpt_uid, merged_name)) {
      step_data->layer_merged_group.clear();
      return false;
    }
  }
  step_data->layer_merge_live_names.append(merged_name);
  step_data->layer_merge_live_uids.append(last.sculpt_uid);
  if (const MultiresSculptLayer *active = bke::multires_layers::active(mmd)) {
    step_data->layer_merge_active_name = active->name;
    step_data->layer_merge_active_uid = active->sculpt_uid;
  }
  return true;
}

bool finalize_layer_group_merge(MultiresModifierData &mmd)
{
  StepData *step_data = get_pending_step_data();
  const MultiresSculptLayer *merged = bke::multires_layers::active(mmd);
  if (!step_data || step_data->layer_merged_group.is_empty() || !merged) {
    return false;
  }
  step_data->layer_merge_live_names.clear();
  step_data->layer_merge_live_names.append(merged->name);
  step_data->layer_merge_live_uids.clear();
  step_data->layer_merge_live_uids.append(merged->sculpt_uid);
  return true;
}

void cancel_layer_group_merge_capture()
{
  if (StepData *step_data = get_pending_step_data()) {
    step_data->layer_merged_group.clear();
    step_data->layer_merge_live_names.clear();
    step_data->layer_merge_active_name.clear();
    step_data->layer_merge_active_uid = 0;
    step_data->layer_merge_live_uids.clear();
  }
}

void push_enter_sculpt_mode(const Scene & /*scene*/, Object &ob, const wmOperator *op)
{
  UndoStack *ustack = ED_undo_stack_get();

  /* If possible, we need to tag the object and its geometry data as 'changed in the future' in
   * the previous undo step if it's a memfile one. */
  ED_undosys_stack_memfile_id_changed_tag(ustack, &ob.id);
  ED_undosys_stack_memfile_id_changed_tag(ustack, ob.data);

  /* Special case, we never read from this. */
  bContext *C = nullptr;

  SculptUndoStep *us = reinterpret_cast<SculptUndoStep *>(
      BKE_undosys_step_push_init_with_type(ustack, C, op->type->name, BKE_UNDOSYS_TYPE_SCULPT));
  save_common_data(ob, us);
}

static size_t node_size_in_bytes(const Node &node)
{
  size_t size = sizeof(Node);
  size += node.position.as_span().size_in_bytes();
  size += node.orig_position.as_span().size_in_bytes();
  size += node.normal.as_span().size_in_bytes();
  size += node.col.as_span().size_in_bytes();
  size += node.mask.as_span().size_in_bytes();
  size += node.mask_master.as_span().size_in_bytes();
  size += node.mask_master_grids.as_span().size_in_bytes();
  size += node.loop_col.as_span().size_in_bytes();
  size += node.vert_indices.as_span().size_in_bytes();
  size += node.corner_indices.as_span().size_in_bytes();
  size += node.vert_hidden.size() / 8;
  size += node.face_hidden.size() / 8;
  size += node.grids.as_span().size_in_bytes();
  size += node.grid_hidden.all_bits().size() / 8;
  size += node.face_sets.as_span().size_in_bytes();
  /* MULTIRES_FACESETS_DRAW_V01: count retained HR IDs in Blender's Undo budget. */
  size += node.grid_face_sets.as_span().size_in_bytes();
  size += node.sculpt_layer_disps.as_span().size_in_bytes();
  size += node.sculpt_layer_presence.as_span().size_in_bytes();
  size += node.face_indices.as_span().size_in_bytes();
  return size;
}

bool push_end_ex(Object &ob, const bool use_nested_undo, bool *r_published)
{
  if (r_published) {
    *r_published = false;
  }
  StepData *step_data = get_pending_step_data();
  if (!step_data) {
    return false;
  }
  UndoStack *ustack = ED_undo_stack_get();
  auto *us = reinterpret_cast<SculptUndoStep *>(ustack->step_init);

  /* Move undo node storage from map to vector. */
  step_data->nodes.reserve(step_data->undo_nodes_by_pbvh_node.size());
  for (std::unique_ptr<Node> &node : step_data->undo_nodes_by_pbvh_node.values()) {
    step_data->nodes.append(std::move(node));
  }
  step_data->undo_nodes_by_pbvh_node.clear();
  if (const char *flag = std::getenv("BLENDER_SCULPT_METADATA_UNDO_AUDIT_V01");
      flag && std::strcmp(flag, "1") == 0) {
    std::printf("[METADATA_UNDO_OWNER] phase=LIVE_FINALIZE payload=%p object=%p mesh=%p session=%p pbvh=%p partition=%llu\n",
                static_cast<const void *>(step_data),
                static_cast<const void *>(step_data->live_node_owner),
                static_cast<const void *>(step_data->live_node_data),
                static_cast<const void *>(step_data->live_node_session),
                static_cast<const void *>(step_data->live_node_tree),
                static_cast<unsigned long long>(step_data->live_node_partition));
    std::fflush(stdout);
  }
  step_data->live_node_owner = nullptr;
  step_data->live_node_owner_uid = 0;
  step_data->live_node_data = nullptr;
  step_data->live_node_data_uid = 0;
  step_data->live_node_session = nullptr;
  step_data->live_node_tree = nullptr;
  step_data->live_node_partition = 0;

  /* We don't need normals in the undo stack. */
  for (std::unique_ptr<Node> &unode : step_data->nodes) {
    unode->normal = {};
  }
  /* TODO: When #Node.orig_positions is stored, #Node.positions is unnecessary, don't keep it in
   * the stored undo step. In the future the stored undo step should use a different format with
   * just one positions array that has a different semantic meaning depending on whether there are
   * deform modifiers. */

  if (step_data->type == Type::Position) {
    step_data->position_step_storage = std::make_unique<PositionUndoStorage>(*step_data);
  }
  else {
    step_data->undo_size = threading::parallel_reduce(
        step_data->nodes.index_range(),
        16,
        0,
        [&](const IndexRange range, size_t size) {
          for (const int i : range) {
            size += node_size_in_bytes(*step_data->nodes[i]);
          }
          return size;
        },
        std::plus<size_t>());
  }

  /* We could remove this and enforce all callers run in an operator using 'OPTYPE_UNDO'. */
  wmWindowManager *wm = static_cast<wmWindowManager *>(G_MAIN->wm.first);
  const char *meta_audit = std::getenv("BLENDER_SCULPT_METADATA_UNDO_AUDIT_V01");
  if (meta_audit && std::strcmp(meta_audit, "1") == 0) {
    const UndoStack *stack = ED_undo_stack_get();
    const UndoStep *step = stack ? stack->step_init : nullptr;
    std::printf("[METADATA_UNDO_OWNER] phase=SCULPT_END step=%p name=%s depth=%d nested=%d publish=%d\n", static_cast<const void *>(step), step ? step->name : "", int(wm->op_undo_depth), int(use_nested_undo), int(wm->op_undo_depth == 0 || use_nested_undo));
    std::fflush(stdout);
  }
  save_active_attribute(ob, &us->active_color_end);
  if (step_data->layer_metadata_only) {
    ED_undosys_stack_memfile_id_changed_tag(ustack, &ob.id);
    ED_undosys_stack_memfile_id_changed_tag(ustack, ob.data);
  }
  /* A metadata scope can request nested publication for an interactive operator.
   * Under Python's explicit no-Undo boundary, release its completed capture instead. */
  if (ustack->sculpt_python_no_undo && us->step.sculpt_python_no_undo && use_nested_undo) {
    G_MAIN->is_memfile_undo_flush_needed = true;
    const bool released = BKE_undosys_step_cancel_pending(
        ustack, &us->step, BKE_UNDOSYS_TYPE_SCULPT);
    if (released) {
      WM_file_tag_modified();
    }
    return released;
  }
  if (wm->op_undo_depth == 0 || use_nested_undo) {
    const eUndoPushReturn result = BKE_undosys_step_push(ustack, nullptr, nullptr);
    if (!(result & UNDO_PUSH_RET_SUCCESS)) {
      return false;
    }
    if (r_published) {
      *r_published = true;
    }
    if (wm->op_undo_depth == 0) {
      BKE_undosys_stack_limit_steps_and_memory_defaults(ustack);
    }
    WM_file_tag_modified();
  }
  return true;
}

void push_end(Object &ob)
{
  push_end_ex(ob, false);
}

/* -------------------------------------------------------------------- */
/** \name Implements ED Undo System
 * \{ */

static void set_active_layer(bContext *C, const SculptAttrRef *attr_ref)
{
  if (attr_ref->domain == bke::AttrDomain::Auto) {
    return;
  }

  Object *ob = CTX_data_active_object(C);
  Mesh *mesh = BKE_object_get_original_mesh(ob);

  SculptAttrRef existing;
  save_active_attribute(*ob, &existing);

  bke::MutableAttributeAccessor attributes = mesh->attributes_for_write();

  /* Temporary fix for #97408. This is a fundamental
   * bug in the undo stack; the operator code needs to push
   * an extra undo step before running an operator if a
   * non-memfile undo system is active.
   *
   * For now, detect if the layer does exist but with a different
   * domain and just unconvert it.
   */
  if (const bke::GAttributeReader attr = attributes.lookup(attr_ref->name)) {
    if (attr.domain != attr_ref->domain ||
        bke::cpp_type_to_custom_data_type(attr.varray.type()) != attr_ref->type)
    {
      AttributeOwner owner = AttributeOwner::from_id(&mesh->id);
      if (ed::geometry::convert_attribute(owner,
                                          mesh->attributes_for_write(),
                                          attr_ref->name,
                                          attr_ref->domain,
                                          *bke::custom_data_type_to_attr_type(attr_ref->type),
                                          nullptr))
      {
      }
    }
  }

  if (!attributes.contains(attr_ref->name)) {
    /* Memfile undo killed the layer; re-create it. */
    mesh->attributes_for_write().add(attr_ref->name,
                                     attr_ref->domain,
                                     *bke::custom_data_type_to_attr_type(attr_ref->type),
                                     bke::AttributeInitDefaultValue());
    DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
  }

  if (attributes.contains(attr_ref->name)) {
    BKE_id_attributes_active_color_set(&mesh->id, attr_ref->name);
  }
}

static void step_encode_init(bContext * /*C*/, UndoStep *us_p)
{
  SculptUndoStep *us = reinterpret_cast<SculptUndoStep *>(us_p);
  new (&us->data) StepData();
}

static bool step_encode(bContext * /*C*/, Main *bmain, UndoStep *us_p)
{
  /* Dummy, encoding is done along the way by adding tiles
   * to the current 'SculptUndoStep' added by encode_init. */
  SculptUndoStep *us = reinterpret_cast<SculptUndoStep *>(us_p);
  us->step.data_size = step_memory_size_get(&us->step);
  if (us->data.type == Type::Color && us->data.grids.grids_num != 0) {
    const char *trace = std::getenv("BLENDER_LAYER_RESP_TRACE");
    if (trace && trace[0] && trace[0] != '0') {
      std::printf("[POLYPAINT_UNDO] event=ENCODE step=%s nodes=%lld grids=%d "
                  "node_bytes=%llu master_bytes=%llu total_bytes=%llu\n",
                  us_p->name, static_cast<long long>(us->data.nodes.size()),
                  us->data.grids.grids_num,
                   static_cast<unsigned long long>(us->data.undo_size),
                   static_cast<unsigned long long>(us->data.color_master_v04 ?
                       us->data.color_master_v04->memory_bytes() : 0),
                   static_cast<unsigned long long>(us->step.data_size));
      std::fflush(stdout);
    }
  }
  /* Metadata and async storage are counted by the shared callback above. */

  if (us->data.type == Type::DyntopoEnd) {
    us->step.use_memfile_step = true;
  }
  us->step.is_applied = true;

  /* We do not flush data when entering sculpt mode - this is currently indicated by Type::None */
  if (us->data.type != Type::None || us->data.layer_metadata_only) {
    bmain->is_memfile_undo_flush_needed = true;
  }

  return true;
}

/* Opt-in sampled state trace. It observes live state and never commits or edits data. */
static void sculpt_layer_undo_trace_state(bContext *C,
                                          const SculptUndoStep &us,
                                          const char *event)
{
  const char *trace = std::getenv("BLENDER_SCULPT_LAYER_UNDO_TRACE");
  if (!trace || trace[0] != '1') {
    return;
  }
  const Object *object = CTX_data_active_object(C);
  if (!object || object->type != OB_MESH) {
    return;
  }
  const Mesh &mesh = *id_cast<const Mesh *>(object->data);
  const SculptSession *ss = object->runtime->sculpt_session;
  const SubdivCCG *ccg = ss ? ss->subdiv_ccg : nullptr;
  std::printf(
      "[UNDO_STATE] event=%s step=%s type=%d mode=%d mesh=%d/%d/%d "
      "saved_grids=%d saved_side=%d live_grids=%d live_side=%d pending=%d/%d/%d\n",
      event, us.step.name, int(us.data.type), int(object->mode),
      mesh.verts_num, mesh.faces_num, mesh.corners_num,
      us.data.grids.grids_num, us.data.grids.grid_size,
      ccg ? ccg->grids_num : 0, ccg ? ccg->grid_size : 0,
      ccg ? int(ccg->dirty.coords) : 0,
      ccg ? int(ccg->dirty.hidden) : 0,
      ccg ? int(ccg->dirty.masks) : 0);
  for (const ModifierData &md : object->modifiers) {
    if (md.type != eModifierType_Multires) {
      continue;
    }
    const auto &mmd = reinterpret_cast<const MultiresModifierData &>(md);
    int layer_index = 0;
    for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
      /* Bound the cost to 256 grids and three samples per grid. This is a sampled
       * signature: zero energy does not prove the complete layer is empty. */
      double energy = 0.0;
      double signature = 0.0;
      int samples = 0;
      const int grids = std::min(layer.grids_num, 256);
      for (int sample_grid = 0; layer.disps && sample_grid < grids; sample_grid++) {
        const int corner = int(int64_t(sample_grid) * layer.grids_num / grids);
        const MDisps &grid = layer.disps[corner];
        if (!grid.disps || grid.totdisp <= 0) {
          continue;
        }
        const int indices[3] = {0, grid.totdisp / 2, grid.totdisp - 1};
        for (const int index : indices) {
          for (int axis = 0; axis < 3; axis++) {
            const double value = grid.disps[index][axis];
            energy += value * value;
            signature += value * double(1 + corner * 3 + axis);
          }
          samples++;
        }
      }
      std::printf(
          "[UNDO_LAYER_STATE] event=%s modifier=%s sculpt=%d top=%d layer=%d name=%s "
          "visible=%d strength=%.9g grids=%d sampled=%d energy=%.17g signature=%.17g\n",
          event, md.name, mmd.sculptlvl, mmd.totlvl, layer_index++, layer.name,
          int((layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0),
          double(layer.strength), layer.grids_num, samples, energy, signature);
    }
  }
  fflush(stdout);
}

static void step_decode_undo_impl(bContext *C, Depsgraph *depsgraph, SculptUndoStep *us)
{
  BLI_assert(us->step.is_applied == true);

  if (us->data.position_recovery_quarantined) {
    us->data.position_restore_rejected = true;
    std::fprintf(stderr,
                 "[LAYER_UNDO_RECOVERY] quarantined_step=1 expected_applied=%d actual_applied=%d\n",
                 int(us->data.position_recovery_expected_applied), int(us->step.is_applied));
    return;
  }
  us->data.position_restore_rejected = false;
  sculpt_layer_undo_trace_state(C, *us, "UNDO_BEFORE");
  restore_list(C, depsgraph, us->data);
  sculpt_layer_undo_trace_state(C, *us, "UNDO_AFTER");
  if (us->data.position_recovery_quarantined) {
    us->data.position_recovery_expected_applied = true;
  }
  if (!us->data.position_restore_rejected) { us->step.is_applied = false; }
}

static void step_decode_redo_impl(bContext *C, Depsgraph *depsgraph, SculptUndoStep *us)
{
  BLI_assert(us->step.is_applied == false);

  if (us->data.position_recovery_quarantined) {
    us->data.position_restore_rejected = true;
    std::fprintf(stderr,
                 "[LAYER_UNDO_RECOVERY] quarantined_step=1 expected_applied=%d actual_applied=%d\n",
                 int(us->data.position_recovery_expected_applied), int(us->step.is_applied));
    return;
  }
  us->data.position_restore_rejected = false;
  sculpt_layer_undo_trace_state(C, *us, "REDO_BEFORE");
  restore_list(C, depsgraph, us->data);
  sculpt_layer_undo_trace_state(C, *us, "REDO_AFTER");
  if (us->data.position_recovery_quarantined) {
    us->data.position_recovery_expected_applied = false;
  }
  if (!us->data.position_restore_rejected) { us->step.is_applied = true; }
}

/* SCULPT_LAYER_UNDO_BOUNDARY_V31
 *
 * The first Position undo after entering Sculpt Mode lands on the Type::None
 * Sculpt boundary. That boundary can still represent the modifier state that
 * existed when Sculpt Mode was entered (for example Strength=1 and max
 * sculptlvl). Keep Position undo geometric: when crossing that boundary,
 * re-apply the frame captured at stroke begin instead of letting the boundary
 * change Sculpt Layer weights or display level.
 */
static void sculpt_layer_restore_position_boundary_frame(bContext *C,
                                                         Depsgraph *depsgraph,
                                                         const StepData &step_data)
{
  if (step_data.type != Type::Position || step_data.layer_frame.is_empty() ||
      step_data.native_multires_base_undo) {
    return;
  }

  Object *object = CTX_data_active_object(C);
  if (!object) {
    return;
  }

  MultiresModifierData *mmd = nullptr;
  for (ModifierData &md : object->modifiers) {
    if (md.type == eModifierType_Multires && md.name == step_data.layer_frame_modifier) {
      mmd = reinterpret_cast<MultiresModifierData *>(&md);
      break;
    }
  }
  if (!mmd || !undo_layer_stack_identity_valid(*mmd) ||
      mmd->sculpt_layers.count() != step_data.layer_frame.size()) {
    std::printf("[LAYER_UNDO_BOUNDARY] mode=SKIP reason=STACK_MISMATCH\n");
    return;
  }

  int i = 0;
  for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
    const auto &saved = step_data.layer_frame[i++];
    if (!undo_layer_matches(layer, saved.uid, saved.name)) {
      std::printf("[LAYER_UNDO_BOUNDARY] mode=SKIP reason=LAYER_MISMATCH\n");
      return;
    }
  }

  const int wanted_level = std::clamp(step_data.layer_frame_level, 0, int(mmd->totlvl));
  const bool level_changed = mmd->sculptlvl != wanted_level;
  const bool active_changed = mmd->sculpt_layer_active != step_data.layer_frame_active;
  bool weights_changed = false;
  bool changed = level_changed || active_changed;

  i = 0;
  for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
    const SculptLayerUndoFrameItem &saved = step_data.layer_frame[i++];
    const bool layer_changed = layer.strength != saved.strength ||
                              (((layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0) != saved.visible);
    weights_changed |= layer_changed;
    changed |= layer_changed;
  }

  const char *trace_env = std::getenv("BLENDER_LAYER_RESP_TRACE");
  if (trace_env && trace_env[0] && trace_env[0] != '0') {
    std::printf("[LAYER_UNDO_BOUNDARY_CHECK] level_changed=%d weights_changed=%d active_changed=%d\n",
                int(level_changed), int(weights_changed), int(active_changed));
    std::fflush(stdout);
  }

  if (!changed) {
    std::printf("[LAYER_UNDO_BOUNDARY] mode=PRESERVE no_change=1 level=%d\n", wanted_level);
    return;
  }

  /* Only an active-index correction is surface-neutral. Flush the old frame before changing metadata;
   * avoid freeing the CCG/PBVH after a certified local
   * publication or an already clean CCG. Changed levels/weights still rebuild. */
  const char *boundary_env = std::getenv("BLENDER_SCULPT_UNDO_BOUNDARY_METADATA");
  /* Metadata-only Undo boundaries are the normal path when every structural
   * and dirty-state guard below succeeds. Set to 0 for the legacy rebuild. */
  const bool boundary_fast = !boundary_env || boundary_env[0] == '\0' || boundary_env[0] != '0';
  SculptSession *boundary_ss = object->runtime->sculpt_session;
  SubdivCCG *boundary_ccg = boundary_ss ? boundary_ss->subdiv_ccg : nullptr;
  if (boundary_fast && !level_changed && !weights_changed && boundary_ss && boundary_ccg &&
      !boundary_ss->cache && !boundary_ss->filter_cache && !boundary_ss->expand_cache &&
      mmd->totlvl == step_data.layer_frame_top_level &&
      boundary_ccg->level == wanted_level &&
      boundary_ccg->grids_num == step_data.grids.grids_num &&
      boundary_ccg->grid_size == step_data.grids.grid_size &&
      !boundary_ccg->dirty.hidden && !boundary_ccg->dirty.masks)
  {
    const bool was_clean = !boundary_ccg->dirty.coords;
    bool local_surface_preserved = false;
    if (multires_flush_sculpt_updates(object, &local_surface_preserved) &&
        (was_clean || local_surface_preserved))
    {
      mmd->sculpt_layer_active = step_data.layer_frame_active;
      bke::multires_layers::weight_hot_delta_cache_invalidate();
      DEG_id_tag_update(&object->id, ID_RECALC_SYNC_TO_EVAL);
      WM_main_add_notifier(NC_OBJECT | ND_MODIFIER, object);
      std::printf("[LAYER_UNDO_BOUNDARY] mode=METADATA_ONLY active=%d\n", mmd->sculpt_layer_active);
      std::fflush(stdout);
      return;
    }
  }

  /* Native CCG undo can leave restored coordinates pending. Flush/release the CCG
   * while its level and weights still match the current modifier. Changing those
   * first can make the flush reject the level or solve deltas against wrong weights. */
  if (!multires_force_sculpt_rebuild(object)) {
    std::printf("[LAYER_UNDO_BOUNDARY] mode=SKIP reason=OLD_FRAME_FLUSH_FAILED pending_retained=1\n");
    return;
  }

  mmd->sculptlvl = wanted_level;
  mmd->sculpt_layer_active = step_data.layer_frame_active;

  i = 0;
  for (MultiresSculptLayer &layer : mmd->sculpt_layers) {
    const SculptLayerUndoFrameItem &saved = step_data.layer_frame[i++];
    layer.strength = saved.strength;
    if (saved.visible) {
      layer.flag |= MULTIRES_SCULPT_LAYER_VISIBLE;
    }
    else {
      layer.flag &= ~MULTIRES_SCULPT_LAYER_VISIBLE;
    }
  }

  bke::multires_layers::weight_hot_delta_cache_invalidate();

  /* The old-frame CCG was already flushed/released before metadata changed.
   * Evaluate the captured frame from that now-coherent persistent state. */
  DEG_id_tag_update(&object->id, ID_RECALC_GEOMETRY);
  BKE_scene_graph_evaluated_ensure(depsgraph, CTX_data_main(C));
  WM_main_add_notifier(NC_OBJECT | ND_MODIFIER, object);

  const float active_strength =
      (step_data.layer_frame_active >= 0 &&
       step_data.layer_frame_active < step_data.layer_frame.size()) ?
          step_data.layer_frame[step_data.layer_frame_active].strength :
          0.0f;
  std::printf(
      "[LAYER_UNDO_BOUNDARY] mode=RESTORE_FIRST_POSITION level=%d active=%d strength=%.6f\n",
      wanted_level,
      step_data.layer_frame_active,
      active_strength);
}
static void step_decode_undo(bContext *C,
                             Depsgraph *depsgraph,
                             SculptUndoStep *us,
                             const bool is_final)
{
  /* Walk forward over any applied steps of same type,
   * then walk back in the next loop, un-applying them. */
  SculptUndoStep *us_iter = us;
  while (us_iter->step.next && (us_iter->step.next->type == us_iter->step.type)) {
    if (us_iter->step.next->is_applied == false) {
      break;
    }
    us_iter = reinterpret_cast<SculptUndoStep *>(us_iter->step.next);
  }

  while ((us_iter != us) || (!is_final && us_iter == us)) {
    BLI_assert(us_iter->step.type == us->step.type); /* Previous loop ensures this. */

    set_active_layer(C, &us_iter->active_color_start);
    step_decode_undo_impl(C, depsgraph, us_iter);
    if (us_iter->data.position_restore_rejected) {
      us->step.decode_rejected_at = &us_iter->step;
      return;
    }

    if (us_iter == us) {
      if (us_iter->step.prev && us_iter->step.prev->type == BKE_UNDOSYS_TYPE_SCULPT) {
        SculptUndoStep *prev = reinterpret_cast<SculptUndoStep *>(us_iter->step.prev);
        if (us_iter->data.type == Type::Position && prev->data.type == Type::None) {
          sculpt_layer_undo_trace_state(C, *us_iter, "BOUNDARY_BEFORE");
          sculpt_layer_restore_position_boundary_frame(C, depsgraph, us_iter->data);
          sculpt_layer_undo_trace_state(C, *us_iter, "BOUNDARY_AFTER");
        }
        set_active_layer(C, &prev->active_color_end);
      }
      break;
    }

    us_iter = reinterpret_cast<SculptUndoStep *>(us_iter->step.prev);
  }
}

static void step_decode_redo(bContext *C, Depsgraph *depsgraph, SculptUndoStep *us)
{
  SculptUndoStep *us_iter = us;
  while (us_iter->step.prev && (us_iter->step.prev->type == us_iter->step.type)) {
    if (us_iter->step.prev->is_applied == true) {
      break;
    }
    us_iter = reinterpret_cast<SculptUndoStep *>(us_iter->step.prev);
  }
  while (us_iter && (us_iter->step.is_applied == false)) {
    set_active_layer(C, &us_iter->active_color_end);
    step_decode_redo_impl(C, depsgraph, us_iter);
    if (us_iter->data.position_restore_rejected) {
      us->step.decode_rejected_at = &us_iter->step;
      return;
    }

    if (us_iter == us) {
      if (us_iter->step.prev && us_iter->step.prev->type == BKE_UNDOSYS_TYPE_SCULPT) {
        SculptUndoStep *prev = reinterpret_cast<SculptUndoStep *>(us_iter->step.prev);
        if (us_iter->data.type == Type::Position && prev->data.type == Type::None) {
          sculpt_layer_restore_position_boundary_frame(C, depsgraph, us_iter->data);
        }
      }
      set_active_layer(C, &us_iter->active_color_start);
      break;
    }
    us_iter = reinterpret_cast<SculptUndoStep *>(us_iter->step.next);
  }
}

static void step_decode(
    bContext *C, Main *bmain, UndoStep *us_p, const eUndoStepDir dir, const bool is_final)
{
  blender::bke::sculpt_cold_v01::Scope t15_trace("t15.undo_decode");
  const char *trace_env = std::getenv("BLENDER_LAYER_RESP_TRACE");
  const bool trace = trace_env && trace_env[0] && trace_env[0] != '0';
  const double trace_start = trace ? BLI_time_now_seconds() : 0.0;
  BLI_SCOPED_DEFER([&]() {
    if (trace) {
      std::printf("[LAYER_SCULPT_DECODE] direction=%d step=%s total=%.3fms\n",
                  int(dir), us_p->name, (BLI_time_now_seconds() - trace_start) * 1000.0);
      std::fflush(stdout);
    }
  });
  /* NOTE: behavior for undo/redo closely matches image undo. */
  BLI_assert(dir != STEP_INVALID);
  /* Undo/Redo changes the live CCG and/or persistent layer payload outside a
   * brush transaction.  Never reuse a protected Smooth reference captured in
   * the previous coordinate frame. */
  layer_delta_smooth_v01::reset();
  sculpt_layer_undo_trace_state(
      C, *reinterpret_cast<const SculptUndoStep *>(us_p), "DECODE_ENTER");
  t15_trace.mark("reset_and_trace");

  Depsgraph *depsgraph = CTX_data_ensure_evaluated_depsgraph(C);
  t15_trace.mark("ensure_depsgraph");

  /* Ensure sculpt mode. */
  {
    Scene *scene = CTX_data_scene(C);
    ViewLayer *view_layer = CTX_data_view_layer(C);
    BKE_view_layer_synced_ensure(*bmain, scene, view_layer);
    Object *ob = BKE_view_layer_active_object_get(view_layer);
    if (ob && (ob->type == OB_MESH)) {
      if (ob->mode & (OB_MODE_SCULPT)) {
        /* Pass. */
      }
      else {
        object::mode_generic_exit(bmain, depsgraph, scene, ob);

        /* Sculpt needs evaluated state.
         * NOTE: needs to be done here, as #object::mode_generic_exit will usually invalidate
         * (some) evaluated data. */
        BKE_scene_graph_evaluated_ensure(depsgraph, bmain);

        Mesh *mesh = id_cast<Mesh *>(ob->data);
        /* Don't add sculpt topology undo steps when reading back undo state.
         * The undo steps must enter/exit for us. */
        mesh->flag &= ~ME_SCULPT_DYNAMIC_TOPOLOGY;
        object_sculpt_mode_enter(*bmain, *depsgraph, *scene, *ob, true, nullptr);
      }

      if (ob->runtime->sculpt_session) {
        ob->runtime->sculpt_session->needs_flush_to_id = true;
      }
      bmain->is_memfile_undo_flush_needed = true;
    }
    else {
      BLI_assert(0);
      return;
    }
  }

  t15_trace.mark("ensure_sculpt_mode");
  SculptUndoStep *us = reinterpret_cast<SculptUndoStep *>(us_p);
  sculpt_layer_undo_trace_state(C, *us, "DECODE_READY");
  if (trace && us->data.layer_add_boundary_anchor) {
    std::printf("[LAYER_UNDO_ANCHOR] mode=DECODE direction=%d final=%d step=%s\n",
                int(dir), int(is_final), us_p->name);
    std::fflush(stdout);
  }
  t15_trace.mark("prepare_step");
  if (dir == STEP_UNDO) {
    /* Landing on an already-applied Sculpt step after undoing a global level
     * change does not exchange its positions. Restore its display frame too. */
    if (is_final && us->step.is_applied && us->data.type == Type::Position) {
      sculpt_layer_restore_position_boundary_frame(C, depsgraph, us->data);
    }
    t15_trace.mark("position_boundary_check");
    step_decode_undo(C, depsgraph, us, is_final);
    t15_trace.mark("undo_steps");
  }
  else if (dir == STEP_REDO) {
    step_decode_redo(C, depsgraph, us);
    t15_trace.mark("redo_steps");
  }
}

static void step_free(UndoStep *us_p)
{
  SculptUndoStep *us = reinterpret_cast<SculptUndoStep *>(us_p);
  free_step_data(us->data);
}

void geometry_begin(const Scene &scene, Object &ob, const wmOperator *op)
{
  geometry_begin_ex(scene, ob, op->type->name);
}

void geometry_begin_ex(const Scene & /*scene*/, Object &ob, const char *name)
{
  UndoStack *ustack = ED_undo_stack_get();

  /* If possible, we need to tag the object and its geometry data as 'changed in the future' in
   * the previous undo step if it's a memfile one. */
  ED_undosys_stack_memfile_id_changed_tag(ustack, &ob.id);
  ED_undosys_stack_memfile_id_changed_tag(ustack, ob.data);

  /* Special case, we never read from this. */
  bContext *C = nullptr;

  SculptUndoStep *us = reinterpret_cast<SculptUndoStep *>(
      BKE_undosys_step_push_init_with_type(ustack, C, name, BKE_UNDOSYS_TYPE_SCULPT));
  save_common_data(ob, us);
  geometry_push(ob);
}

static size_t calculate_node_geometry_allocated_size(const NodeGeometry &node_geometry)
{
  BLI_assert(node_geometry.is_initialized);

  MemoryCount memory;
  MemoryCounter memory_counter(memory);

  memory_counter.add_shared(node_geometry.face_offsets_sharing_info,
                            sizeof(int) * (node_geometry.faces_num + 1));

  CustomData_count_memory(node_geometry.corner_data, node_geometry.corners_num, memory_counter);
  CustomData_count_memory(node_geometry.face_data, node_geometry.faces_num, memory_counter);
  CustomData_count_memory(node_geometry.vert_data, node_geometry.verts_num, memory_counter);
  CustomData_count_memory(node_geometry.edge_data, node_geometry.edges_num, memory_counter);
  node_geometry.attribute_storage.wrap().count_memory(memory_counter);

  return memory.total_bytes;
}

static size_t estimate_geometry_step_size(const StepData &step_data)
{
  size_t step_size = 0;

  /* TODO: This calculation is not entirely accurate, as the current amount of memory consumed by
   * Sculpt Undo is not updated when elements are evicted. Further changes to the overall undo
   * system would be needed to measure this accurately. */
  step_size += calculate_node_geometry_allocated_size(step_data.geometry_original);
  step_size += calculate_node_geometry_allocated_size(step_data.geometry_modified);

  return step_size;
}

void geometry_end(Object &ob)
{
  geometry_push(ob);

  StepData *step_data = get_step_data();
  step_data->undo_size = estimate_geometry_step_size(*step_data);

  /* We could remove this and enforce all callers run in an operator using 'OPTYPE_UNDO'. */
  wmWindowManager *wm = static_cast<wmWindowManager *>(G_MAIN->wm.first);
  if (wm->op_undo_depth == 0) {
    UndoStack *ustack = ED_undo_stack_get();
    BKE_undosys_step_push(ustack, nullptr, nullptr);
    if (wm->op_undo_depth == 0) {
      BKE_undosys_stack_limit_steps_and_memory_defaults(ustack);
    }
    WM_file_tag_modified();
  }
}

PP09UndoMemory pp09_undo_memory()
{
  PP09UndoMemory result;
  UndoStack *stack = ED_undo_stack_get();
  if (!stack) {
    return result;
  }
  for (UndoStep *step = static_cast<UndoStep *>(stack->steps.first); step; step = step->next) {
    ++result.steps;
    const size_t bytes = BKE_undosys_step_data_size_get(step);
    result.stack_bytes = undo_memory_add(result.stack_bytes, bytes);
    if (step->type != BKE_UNDOSYS_TYPE_SCULPT) {
      continue;
    }
    result.sculpt_bytes = undo_memory_add(result.sculpt_bytes, bytes);
    const auto &data = reinterpret_cast<const SculptUndoStep *>(step)->data;
    if (data.color_master_v04) {
      result.color_master_bytes = undo_memory_add(result.color_master_bytes,
                                                   data.color_master_v04->memory_bytes());
    }
  }
  return result;
}

static wmOperatorStatus undo_memory_audit_exec(bContext * /*C*/, wmOperator *op)
{
  const char *enabled = std::getenv("BLENDER_SCULPT_UNDO_MEMORY_AUDIT");
  if (!enabled || enabled[0] != '1') {
    BKE_report(op->reports, RPT_ERROR, "Enable the Undo memory verification profile first");
    return OPERATOR_CANCELLED;
  }
  UndoStack *stack = ED_undo_stack_get();
  if (!stack) {
    return OPERATOR_CANCELLED;
  }
  int position_steps = 0, pending = 0, complete = 0;
  size_t total = 0;
  for (UndoStep *step = static_cast<UndoStep *>(stack->steps.first); step; step = step->next) {
    const size_t reported = BKE_undosys_step_data_size_get(step);
    total = undo_memory_add(total, reported);
    if (step->data_size != reported) {
      BKE_report(op->reports, RPT_ERROR, "Undo cached size differs from shared count");
      return OPERATOR_CANCELLED;
    }
    if (step->type != BKE_UNDOSYS_TYPE_SCULPT) {
      continue;
    }
    const SculptUndoStep &sculpt = *reinterpret_cast<SculptUndoStep *>(step);
    const PositionUndoStorage *storage = sculpt.data.position_step_storage.get();
    if (!storage) {
      continue;
    }
    position_steps++;
    if (!storage->compression_ready.load(std::memory_order_acquire)) {
      pending++;
      continue;
    }
    complete++;
    const size_t retained = storage->retained_memory_size();
    if (retained != storage->memory_size_get()) {
      BKE_report(op->reports, RPT_ERROR, "Undo compressed payload size mismatch");
      return OPERATOR_CANCELLED;
    }
  }
  if (RNA_boolean_get(op->ptr, "require_position") && position_steps == 0) {
    BKE_report(op->reports, RPT_ERROR, "No position Undo step was tested");
    return OPERATOR_CANCELLED;
  }
  std::printf("[UNDO_MEMORY_V01] status=PASS position_steps=%d pending=%d complete=%d bytes=%llu\n",
              position_steps, pending, complete, static_cast<unsigned long long>(total));
  std::fflush(stdout);
  return OPERATOR_FINISHED;
}

void SCULPT_OT_undo_memory_audit_v01(wmOperatorType *ot)
{
  ot->name = "Verify Sculpt Undo Memory";
  ot->idname = "SCULPT_OT_undo_memory_audit_v01";
  ot->description = "Verify shared Undo byte accounting without waiting for compression";
  ot->exec = undo_memory_audit_exec;
  RNA_def_boolean(ot->srna, "require_position", false, "Require Position Step", "Fail if no position step exists");
}

void register_type(UndoType *ut)
{
  ut->name = "Sculpt";
  ut->poll = nullptr; /* No poll from context for now. */
  ut->step_encode_init = step_encode_init;
  ut->step_encode = step_encode;
  ut->step_decode = step_decode;
  ut->step_free = step_free;
  ut->step_memory_size_get = step_memory_size_get;

  ut->flags = UNDOTYPE_FLAG_DECODE_ACTIVE_STEP;

  ut->step_size = sizeof(SculptUndoStep);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Multires + Base Mesh Undo
 *
 * Example of a relevant operator is Apply Base.
 *
 * Usage:
 *
 *   static int operator_exec(bContext *C, wmOperator *op) {
 *
 *      if (!ed::sculpt_paint::undo::push_multires_mesh_begin(C, op->type->name)) {
 *        return OPERATOR_CANCELLED;
 *      }
 *      // Modify base mesh.
 *      ed::sculpt_paint::undo::push_multires_mesh_end(C, op->type->name);
 *
 *      return OPERATOR_FINISHED;
 *   }
 *
 * If object is not in Sculpt mode or there is no active multires object, ED_undo_push is used
 * instead.
 * \{ */

static bool use_multires_mesh(bContext *C)
{
  if (BKE_paintmode_get_active_from_context(C) != PaintMode::Sculpt) {
    return false;
  }

  const Object *object = CTX_data_active_object(C);
  const SculptSession *sculpt_session = object->runtime->sculpt_session;

  return sculpt_session->multires_modifier;
}

bool push_multires_mesh_begin(bContext *C, const char *str)
{
  if (!use_multires_mesh(C)) {
    return true;
  }

  const Scene &scene = *CTX_data_scene(C);
  Object *object = CTX_data_active_object(C);

  if (!multires_flush_sculpt_updates(object)) {
    return false;
  }

  push_begin_ex(scene, *object, str);

  geometry_push(*object);
  return true;
}

void push_multires_mesh_end(bContext *C, const char *str)
{
  if (!use_multires_mesh(C)) {
    ED_undo_push(C, str);
    return;
  }

  Object *object = CTX_data_active_object(C);

  geometry_push(*object);

  push_end(*object);
}

/** \} */

}  // namespace ed::sculpt_paint::undo

namespace ed::sculpt_paint {

std::optional<OrigPositionData> orig_position_data_lookup_mesh_all_verts(
    const Object &object, const bke::pbvh::MeshNode &node)
{
  const undo::Node *unode = undo::get_node(object, &node, undo::Type::Position);
  if (!unode || unode->unique_verts_num != node.verts().size() ||
      unode->position.size() != node.all_verts().size() ||
      unode->normal.size() != unode->position.size())
  {
    return std::nullopt;
  }
  return OrigPositionData{unode->position.as_span(), unode->normal.as_span()};
}

std::optional<OrigPositionData> orig_position_data_lookup_mesh(const Object &object,
                                                               const bke::pbvh::MeshNode &node)
{
  const std::optional<OrigPositionData> result = orig_position_data_lookup_mesh_all_verts(object,
                                                                                          node);
  if (!result) {
    return std::nullopt;
  }
  return OrigPositionData{result->positions.take_front(node.verts().size()),
                          result->normals.take_front(node.verts().size())};
}

std::optional<OrigPositionData> orig_position_data_lookup_grids(const Object &object,
                                                                const bke::pbvh::GridsNode &node)
{
  const undo::Node *unode = undo::get_node(object, &node, undo::Type::Position);
  if (!unode || !object.runtime->sculpt_session->subdiv_ccg) {
    return std::nullopt;
  }
  const SubdivCCG &ccg = *object.runtime->sculpt_session->subdiv_ccg;
  const int64_t count = int64_t(node.grids().size()) * ccg.grid_area;
  if (ccg.grid_area <= 0 || unode->grids.size() != node.grids().size() ||
      unode->position.size() != count || unode->normal.size() != count)
  {
    return std::nullopt;
  }
  return OrigPositionData{unode->position.as_span(), unode->normal.as_span()};
}

void orig_position_data_gather_bmesh(const BMLog &bm_log,
                                     const Set<BMVert *, 0> &verts,
                                     const MutableSpan<float3> positions,
                                     const MutableSpan<float3> normals)
{
  int i = 0;
  for (const BMVert *vert : verts) {
    const float *co;
    const float *no;
    BM_log_original_vert_data(&const_cast<BMLog &>(bm_log), const_cast<BMVert *>(vert), &co, &no);
    if (!positions.is_empty()) {
      positions[i] = co;
    }
    if (!normals.is_empty()) {
      normals[i] = no;
    }
    i++;
  }
}

std::optional<Span<float4>> orig_color_data_lookup_mesh(const Object &object,
                                                        const bke::pbvh::MeshNode &node)
{
  const undo::Node *unode = undo::get_node(object, &node, undo::Type::Color);
  if (!unode) {
    return std::nullopt;
  }
  return unode->col.as_span();
}

std::optional<Span<float4>> orig_color_data_lookup_grids(const Object &object,
                                                         const bke::pbvh::GridsNode &node)
{
  const undo::Node *unode = undo::get_node(object, &node, undo::Type::Color);
  if (!unode) {
    return std::nullopt;
  }
  const SculptSession *ss = object.runtime->sculpt_session;
  if (!ss || !ss->subdiv_ccg ||
      unode->grid_color_side != ss->subdiv_ccg->grid_size ||
      unode->grid_color_present.size() != unode->grids.size() ||
      unode->grids.size() != node.grids().size() ||
      unode->col.size() != int64_t(node.grids().size()) * ss->subdiv_ccg->grid_area)
  {
    return std::nullopt;
  }
  /* Missing grids are represented by the base attribute, not by the zeroed
   * slots in Undo's master snapshot. Callers must not treat those as paint. */
  for (const int i : unode->grids.index_range()) {
    if (!unode->grid_color_present[i]) {
      return std::nullopt;
    }
  }
  return unode->col.as_span();
}

std::optional<Span<int>> orig_face_set_data_lookup_mesh(const Object &object,
                                                        const bke::pbvh::MeshNode &node)
{
  const undo::Node *unode = undo::get_node(object, &node, undo::Type::FaceSet);
  if (!unode) {
    return std::nullopt;
  }
  return unode->face_sets.as_span();
}

std::optional<Span<int>> orig_face_set_data_lookup_grids(const Object &object,
                                                         const bke::pbvh::GridsNode &node)
{
  const undo::Node *unode = undo::get_node(object, &node, undo::Type::FaceSet);
  if (!unode) {
    return std::nullopt;
  }
  return unode->face_sets.as_span();
}

std::optional<Span<float>> orig_mask_data_lookup_mesh(const Object &object,
                                                      const bke::pbvh::MeshNode &node)
{
  const undo::Node *unode = undo::get_node(object, &node, undo::Type::Mask);
  if (!unode) {
    return std::nullopt;
  }
  return unode->mask.as_span();
}

std::optional<Span<float>> orig_mask_data_lookup_grids(const Object &object,
                                                       const bke::pbvh::GridsNode &node)
{
  const undo::Node *unode = undo::get_node(object, &node, undo::Type::Mask);
  if (!unode) {
    return std::nullopt;
  }
  return unode->mask.as_span();
}

}  // namespace ed::sculpt_paint

}  // namespace blender
