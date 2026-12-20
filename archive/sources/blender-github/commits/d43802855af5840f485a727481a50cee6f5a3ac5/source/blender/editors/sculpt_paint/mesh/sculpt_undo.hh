/* SPDX-FileCopyrightText: 2024 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup edsculpt
 */

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include "BLI_index_mask_fwd.hh"
#include "BLI_math_vector_types.hh"
#include "BLI_span.hh"
#include "BLI_string_ref.hh"
#include "BLI_vector.hh"

namespace blender {

struct Depsgraph;
struct Mesh;
struct Object;
struct MultiresModifierData;
struct Scene;
struct wmOperator;
struct wmOperatorType;
namespace bke::pbvh {
class Node;
}

namespace ed::sculpt_paint::undo {

enum class Type : int8_t {
  None,
  Position,
  HideVert,
  HideFace,
  Mask,
  DyntopoBegin,
  DyntopoEnd,
  Geometry,
  FaceSet,
  Color,
};

struct StepData;
struct FaceSetsL0MasterSnapshot;
void attach_facesets_l0_master(std::unique_ptr<FaceSetsL0MasterSnapshot> snapshot);
bool capture_facesets_visibility(Mesh &mesh,const MultiresModifierData &mmd);
const char *capture_facesets_l0_master(MultiresModifierData &mmd,int corners,Span<int> indices);

/** Read-only opt-in native verification operator. */
void SCULPT_OT_undo_memory_audit_v01(wmOperatorType *ot);

/**
 * Store undo data of the given type for a pbvh::Tree node. This function can be called by multiple
 * threads concurrently, as long as they don't pass the same pbvh::Tree node.
 *
 * This is only possible when building an undo step, in between #push_begin and #push_end.
 */
void push_node(const Depsgraph &depsgraph,
               const Object &object,
               const bke::pbvh::Node *node,
               undo::Type type);
void push_nodes(const Depsgraph &depsgraph,
                Object &object,
                const IndexMask &node_mask,
                undo::Type type);

/**
 * Pushes an undo step using the operator name. This is necessary for
 * redo panels to work; operators that do not support that may use
 * #push_begin_ex instead if so desired.
 */
void push_begin(const Scene &scene, Object &ob, const wmOperator *op);

/** Capture only payloads that a destructive group delete is about to remove. */
bool capture_deleted_layer_group(MultiresModifierData &mmd, int group_id);

/** Capture/exchange only the layer payloads replaced by a destructive group merge. */
bool capture_layer_group_merge(MultiresModifierData &mmd, int group_id);
bool finalize_layer_group_merge(MultiresModifierData &mmd);
void cancel_layer_group_merge_capture();

/** Runtime pivot only: no mesh, mask, or layer payload capture. */
void push_pivot_begin(Object &ob, const wmOperator *op);

/**
 * Pushes an undo step when entering Sculpt mode.
 *
 * Similar to geometry_push, this undo type does not need the PBVH to be constructed.
 */
void push_enter_sculpt_mode(const Scene &scene, Object &ob, const wmOperator *op);

/**
 * NOTE: #push_begin is preferred since `name`
 * must match operator name for redo panels to work.
 */
void push_begin_ex(const Scene &scene, Object &ob, const char *name);
// Sparse compaction snapshot, paired with native Position Undo/Redo.
bool capture_physics_compaction_v29(const Object &object,Span<int> ids,Span<float> values);
/* D15-C5/C6: used only by the explicit experimental UV preservation path.
 * Captures old values and expected new values before any mesh write. Caller
 * must prepare all writers and publish the exact proposals immediately. */
struct UVCornerProposalD15 {
  std::string layer;
  int corner = -1;
  std::array<float, 2> after{};
};
bool capture_uv_corners_d15(Object &object, Span<UVCornerProposalD15> proposals);
/* Replace live UV samples with their stroke-start values where the journal has originals. */
void read_uv_stroke_start_d15(const Object &object,
                             StringRefNull layer,
                             Span<int> corners,
                             MutableSpan<float2> values);
/* Restore stroke-start UVs without swapping the journal (cancel / replay). */
bool restore_uv_corners_from_active_step_d15(Object &object);
void push_end(Object &ob);
void push_end_ex(Object &ob, bool use_nested_undo);

void restore_from_bmesh_enter_geometry(const StepData &step_data, Mesh &mesh);
bool has_bmesh_log_entry();

void restore_position_from_undo_step(const Depsgraph &depsgraph, Object &object);

namespace compression {

/**
 * Compress a span with ZSTD, using a prefiltering step that can improve compression speed and
 * ratios for certain data.
 */
template<typename T>
void filter_compress(const Span<T> src,
                     Vector<std::byte> &filter_buffer,
                     Vector<std::byte> &compress_buffer);

/** Decompress data compressed with #filter_compress. */
template<typename T>
void filter_decompress(const Span<std::byte> src, Vector<std::byte> &buffer, Vector<T> &dst);

}  // namespace compression

}  // namespace ed::sculpt_paint::undo

}  // namespace blender
