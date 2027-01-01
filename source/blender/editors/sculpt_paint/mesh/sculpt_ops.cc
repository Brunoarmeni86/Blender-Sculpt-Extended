/* SPDX-FileCopyrightText: 2006 by Nicholas Bishop. All rights reserved.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup edsculpt
 * Implements the Sculpt Mode tools.
 */

#include "BKE_anim_data.hh"
#include "ANIM_action.hh"
#include "BLI_color.hh"
#include "BLI_bit_vector.hh"
#include "BLI_fileops.h"
#include "BLI_bitmap.h"
#include "BLI_index_mask.hh"
#include "BLI_path_utils.hh"
#include "BLI_time.h"
#include <atomic>
#include <cstdio>
#include "bmesh.hh"
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <memory>
#include <new>
#include <limits>
#include <string>
#include "MEM_guardedalloc.h"

#include "BLI_enumerable_thread_specific.hh"
#include "BLI_listbase.h"
#include "BLI_math_matrix.hh"
#include "BLI_math_vector.hh"
#include "BLI_string.h"

#include "BLT_translation.hh"

#include "DNA_anim_types.h"
#include "DNA_brush_types.h"
#include "DNA_listBase.h"
#include "DNA_modifier_types.h"
#include "DNA_meshdata_types.h"
#include "DNA_node_types.h"
#include "DNA_object_types.h"
#include "DNA_scene_types.h"
#include "DNA_userdef_types.h"

#include "BKE_attribute.h"
#include "BKE_attribute.hh"
#include "BKE_brush.hh"
#include "BKE_ccg.hh"
#include "BKE_context.hh"
#include "BKE_global.hh"
#include "BKE_customdata.hh"
#include "BKE_layer.hh"
#include "BKE_main.hh"
#include "BKE_lib_id.hh"
#include <cstring>
#include "BKE_material.hh"
#include "BKE_mesh.hh"
#include "BKE_mesh_runtime.hh"
#include "BKE_mesh_types.hh"
#include "BKE_mesh_mirror.hh"
#include "BKE_modifier.hh"
#include "BKE_multires.hh"
#include "BKE_multires_local_publication_receipt.hh"
#include "BKE_sculpt_cold_start_profile.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BKE_sculpt_facesets_dense_probe_v06d.hh"
#include "BKE_object.hh"
#include "BKE_object_types.hh"
#include "BKE_paint.hh"
#include "BKE_paint_bvh.hh"
#include "BKE_paint_types.hh"
#include "BKE_report.hh"
#include "BKE_scene.hh"
#include "BKE_undo_system.hh"
#include "BKE_subdiv_ccg.hh"
#include "BKE_subdiv.hh"
#include "BKE_subdiv_eval.hh"

#include "DEG_depsgraph_build.hh"
#include "DEG_depsgraph_query.hh"
#include "DEG_depsgraph.hh"

#include "IMB_colormanagement.hh"

#include "WM_api.hh"
#include "WM_message.hh"
#include "WM_toolsystem.hh"
#include "WM_types.hh"

#include "ED_image.hh"
#include "ED_object.hh"
#include "ED_screen.hh"
#include "ED_sculpt.hh"
#include "ED_undo.hh"

#include "../paint_intern.hh"
#include "mesh_brush_common.hh"
#include "paint_mask.hh"
#include "sculpt_automask.hh"
#include "sculpt_color.hh"
#include "sculpt_polypaint_blur_v01_api.hh"
#include <vector>
#include <unordered_map>
#include <string>
#include "sculpt_dyntopo.hh"
#include "sculpt_flood_fill.hh"
#include "sculpt_face_set.hh"
#include "sculpt_intern.hh"
#include "sculpt_undo.hh"
#include "sculpt_facesets_l0_snapshot_v02.hh"

#include "RNA_access.hh"
#include "RNA_define.hh"

#include "UI_interface.hh"
#include "UI_interface_layout.hh"
#include "UI_resources.hh"

#include "bmesh.hh"

#include <cmath>
#include <cstring>
#include <string>

#include "sculpt_polypaint_uv_bake_v01.hh"
#include "sculpt_detail_transfer_v01.hh"

namespace blender::ed::sculpt_paint {

bool polypaint_bake_unpublished(bContext *C, wmOperator *op, PolypaintBakeOutputs &outputs,
                               const std::atomic<bool> *stop)
{
  if (!C || !op || !op->ptr || outputs.count != 0) return false;
  polypaint_uv_v01::BakeControl control;
  control.external_stop = stop;
  if (control.cancelled()) return false;
  try {
    return polypaint_uv_v01::execute_job(C,op,control,false,&outputs)==OPERATOR_FINISHED;
  }
  catch (const std::exception &) {
    BKE_report(op->reports,RPT_ERROR,"Polypaint unpublished bake failed");
    return false;
  }
}

#include "sculpt_facesets_rebuild_l0_v01.hh"
#include "sculpt_facesets_sculpt_l0_v02.hh"
#include "sculpt_facesets_mixed_fixture_v03.hh"
#include "sculpt_facesets_region_v04.hh"
#include "sculpt_facesets_brush_probe_v05.hh"


static MultiresModifierData *sculpt_multires_layer_modifier(Object &ob)
{
  if (ob.runtime->sculpt_session && ob.runtime->sculpt_session->multires_modifier) {
    /* Resolve cached original membership without dereferencing a stale pointer. */
    for (ModifierData &md : ob.modifiers) {
      if (md.type == eModifierType_Multires &&
          reinterpret_cast<MultiresModifierData *>(&md) ==
              ob.runtime->sculpt_session->multires_modifier) {
        return reinterpret_cast<MultiresModifierData *>(&md);
      }
    }
    return nullptr;
  }
  return reinterpret_cast<MultiresModifierData *>(BKE_modifiers_findby_type(
      &ob, eModifierType_Multires));
}

/* Read-only diagnostic. No allocation, flush, evaluation, tagging or Undo push. */
struct MultiresAuditHash {
  uint64_t value = UINT64_C(14695981039346656037);
  uint64_t words = 0;
  uint64_t invalid = 0;

  void word(const uint32_t bits)
  {
    value = (value ^ bits) * UINT64_C(1099511628211);
    words++;
  }
  void scalar(const float component)
  {
    uint32_t bits;
    static_assert(sizeof(bits) == sizeof(component));
    std::memcpy(&bits, &component, sizeof(bits));
    word(bits);
    invalid += !std::isfinite(component);
  }
  void text(const char *value)
  {
    for (; *value; value++) {
      word(uint32_t(static_cast<unsigned char>(*value)));
    }
    word(0);
  }
};

static MultiresAuditHash multires_audit_disps(const MDisps *data, const int count)
{
  MultiresAuditHash hash;
  hash.word(uint32_t(count));
  hash.word(data != nullptr);
  if (!data) {
    hash.invalid += count != 0;
    return hash;
  }
  for (int grid = 0; grid < count; grid++) {
    const MDisps &item = data[grid];
    hash.word(uint32_t(item.level));
    hash.word(uint32_t(item.totdisp));
    hash.word(item.disps != nullptr);
    if (item.totdisp == 0 && item.disps == nullptr) {
      continue;
    }
    if (item.level < 1 || item.level > 13) {
      hash.invalid++;
      continue;
    }
    const int side = (1 << (item.level - 1)) + 1;
    if (item.totdisp != side * side) {
      hash.invalid++;
      continue;
    }
    /* Sparse null payloads are valid zero contributions. */
    if (!item.disps) {
      continue;
    }
    for (int sample = 0; sample < item.totdisp; sample++) {
      for (int axis = 0; axis < 3; axis++) {
        hash.scalar(item.disps[sample][axis]);
      }
    }
  }
  return hash;
}

/* PERF03: opt-in, read-only per-grid diagnostic. Compare logical zero
 * contributions separately from allocation state and signed-zero bits.
 * No storage mutation, no production authority, no per-dab use. */
static void multires_perf03_layer_grid_audit(const MultiresSculptLayer &layer,
                                             const int layer_index,
                                             const int expected_grids)
{
  const char *enabled = BLI_getenv("BLENDER_MULTIRES_LAYER_GRID_AUDIT_PERF03");
  if (!enabled || std::strcmp(enabled, "1") != 0) {
    return;
  }
  /* PERF06-F04: allow the exact L5 Smooth fixture without increasing the
   * original L4 per-layer sample ceiling (8192 grids * 81 samples). */
  constexpr size_t max_grid_samples = size_t(8192) * 81;
  if (layer.level < 1 || layer.level > 5 || layer.grids_num != expected_grids ||
      expected_grids <= 0 || expected_grids > 8192 || !layer.disps ||
      MEM_allocN_len(layer.disps) < size_t(expected_grids) * sizeof(MDisps))
  {
    std::printf("[PERF03_LAYER_GRID_INVALID] layer=%d reason=layout\n", layer_index);
    return;
  }
  const int side = (1 << (layer.level - 1)) + 1;
  const int area = side * side;
  if (size_t(expected_grids) > max_grid_samples / size_t(area)) {
    std::printf("[PERF03_LAYER_GRID_INVALID] layer=%d reason=sample_budget\n", layer_index);
    return;
  }
  for (int grid = 0; grid < expected_grids; grid++) {
    const MDisps &item = layer.disps[grid];
    MultiresAuditHash exact, logical;
    uint64_t nonzero = 0, negative_zero = 0;
    const bool valid = item.level == layer.level && item.totdisp == area &&
                       (!item.disps ||
                        MEM_allocN_len(item.disps) >= size_t(area) * sizeof(float[3]));
    if (valid) {
      for (int sample = 0; sample < area; sample++) {
        for (int axis = 0; axis < 3; axis++) {
          const float value = item.disps ? item.disps[sample][axis] : 0.0f;
          exact.scalar(value);
          logical.scalar(value == 0.0f ? 0.0f : value);
          nonzero += value != 0.0f;
          negative_zero += value == 0.0f && std::signbit(value);
        }
      }
    }
    std::printf("[PERF03_LAYER_GRID] layer=%d grid=%d allocated=%d valid=%d "
                "exact=%016llx logical=%016llx nonzero=%llu negative_zero=%llu invalid=%llu\n",
                layer_index, grid, int(item.disps != nullptr), int(valid),
                static_cast<unsigned long long>(exact.value),
                static_cast<unsigned long long>(logical.value),
                static_cast<unsigned long long>(nonzero),
                static_cast<unsigned long long>(negative_zero),
                static_cast<unsigned long long>(exact.invalid));
  }
}

static void multires_audit_json_string(const char *text)
{
  std::putchar('"');
  for (; *text; text++) {
    const unsigned char byte = static_cast<unsigned char>(*text);
    if (byte == '"' || byte == '\\') {
      std::putchar('\\');
      std::putchar(byte);
    }
    else if (byte < 0x20) {
      std::printf("\\u%04x", unsigned(byte));
    }
    else {
      std::putchar(byte);
    }
  }
  std::putchar('"');
}

/* MULTIRES_FACESETS_DRAW_V01: explicit base propagation and read-only audit. */
static bool multires_face_sets_poll(bContext *C)
{
  const Object *object = CTX_data_active_object(C);
  return object && object->type == OB_MESH && object->mode == OB_MODE_SCULPT &&
         object->runtime->sculpt_session &&
         object->runtime->sculpt_session->multires_modifier &&
         object->runtime->sculpt_session->subdiv_ccg;
}

static wmOperatorStatus multires_face_sets_audit_exec(bContext *C, wmOperator *op)
{
  const Object &object = *CTX_data_active_object(C);
  const SculptSession &ss = *object.runtime->sculpt_session;
  if (ss.cache || ss.filter_cache) {
    BKE_report(op->reports, RPT_ERROR, "Release the stroke or filter before reading Face Sets");
    return OPERATOR_CANCELLED;
  }
  const MultiresModifierData &mmd = *ss.multires_modifier;
  const Mesh &mesh = *id_cast<const Mesh *>(object.data);
  const bool present = mmd.sculpt_face_set_grids != nullptr;
  const bool valid = bke::multires_layers::faceset_master_valid(mmd, mesh.corners_num);
  if (present && !valid) {
    BKE_report(op->reports, RPT_ERROR, "Invalid Face Set master; no data changed");
    return OPERATOR_CANCELLED;
  }
  char label[128];
  RNA_string_get(op->ptr, "label", label);
  MultiresAuditHash hash;
  hash.word(uint32_t(mmd.sculpt_face_set_level));
  hash.word(uint32_t(mmd.sculpt_face_set_grids_num));
  uint64_t dense_grids = 0, payload_bytes = 0;
  int minimum = 0, maximum = 0;
  if (valid) {
    const int side = bke::subdiv::grid_size_from_level(mmd.sculpt_face_set_level);
    minimum = maximum = mmd.sculpt_face_set_grids[0].ids ?
                            mmd.sculpt_face_set_grids[0].ids[0] :
                            mmd.sculpt_face_set_grids[0].uniform_id;
    for (int corner = 0; corner < mmd.sculpt_face_set_grids_num; corner++) {
      const MultiresFaceSetGrid &grid = mmd.sculpt_face_set_grids[corner];
      dense_grids += grid.ids != nullptr;
      payload_bytes += grid.ids ? uint64_t(grid.totid) * sizeof(int) : 0;
      /* Hash logical IDs, so dense -> uniform compression does not change it. */
      for (int i = 0; i < side * side; i++) {
        const int id = grid.ids ? grid.ids[i] : grid.uniform_id;
        hash.word(uint32_t(id));
        minimum = std::min(minimum, id);
        maximum = std::max(maximum, id);
      }
    }
  }
  std::printf("[FACESETS_HR_AUDIT] {\"label\":");
  multires_audit_json_string(label);
  std::printf(
      ",\"object\":");
  multires_audit_json_string(object.id.name + 2);
  std::printf(
      ",\"present\":%d,\"valid\":%d,\"master_level\":%d,\"sculpt_level\":%d,"
      "\"grids\":%d,\"dense_grids\":%llu,\"payload_bytes\":%llu,"
      "\"min_id\":%d,\"max_id\":%d,\"hash\":\"%016llx\"}\n",
      int(present), int(valid), mmd.sculpt_face_set_level, ss.subdiv_ccg->level,
      mmd.sculpt_face_set_grids_num,
      static_cast<unsigned long long>(dense_grids),
      static_cast<unsigned long long>(payload_bytes), minimum, maximum,
      static_cast<unsigned long long>(hash.value));
  std::fflush(stdout);
  BKE_report(op->reports, RPT_INFO, "Face Set master fingerprint written to the launch log");
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_face_sets_audit(wmOperatorType *ot)
{
  ot->name = "Multires Face Sets Audit";
  ot->idname = "SCULPT_OT_multires_face_sets_audit";
  ot->description = "Read the stored Face Set IDs without changing geometry or pushing Undo";
  ot->poll = multires_face_sets_poll;
  ot->exec = multires_face_sets_audit_exec;
  RNA_def_string(ot->srna, "label", "FACESETS", 128, "Label", "Fingerprint label");
}

static wmOperatorStatus multires_face_sets_from_base_exec(bContext *C, wmOperator *op)
{
  Object &object = *CTX_data_active_object(C);
  SculptSession &ss = *object.runtime->sculpt_session;
  Mesh &mesh = *id_cast<Mesh *>(object.data);
  MultiresModifierData &mmd = *ss.multires_modifier;
  UndoStack *stack = ED_undo_stack_get();
  if (!bke::multires_layers::faceset_high_resolution_enabled() || ss.cache || ss.filter_cache ||
      ss.expand_cache || multires_publication_recovery_required(object) ||
      object.id.lib || mesh.id.lib || mesh.id.us != 1 ||
      !(U.uiflag & USER_GLOBALUNDO) || U.undosteps <= 0 || !stack ||
      stack->step_init || stack->group_level != 0 ||
      ss.subdiv_ccg->grids_num != mesh.corners_num)
  {
    BKE_report(op->reports, RPT_ERROR,
               "Use the HR Face Sets launch profile, a local single-user mesh and Global Undo; "
               "finish the stroke or Undo transaction first");
    return OPERATOR_CANCELLED;
  }
  bke::pbvh::Tree *tree = bke::object::pbvh_get(object);
  if (!tree || tree->type() != bke::pbvh::Type::Grids) {
    return OPERATOR_CANCELLED;
  }
  /* Ensure may allocate or resample the retained master. Record once before
   * either that operation or the explicit replacement below. */
  mesh.runtime->multires_master_writes.before_face_set_write();
  if (!bke::multires_layers::faceset_ensure_from_mesh(mmd, mesh, mmd.totlvl) ||
      !bke::multires_layers::faceset_master_valid(mmd, mesh.corners_num))
  {
    BKE_report(op->reports, RPT_ERROR, "Invalid Face Set master; base groups were not propagated");
    return OPERATOR_CANCELLED;
  }
  bke::pbvh::Tree &pbvh = *tree;
  IndexMaskMemory memory;
  const IndexMask nodes = bke::pbvh::all_leaf_nodes(pbvh, memory);
  const bke::AttributeAccessor attributes = mesh.attributes();
  const VArraySpan<int> base_ids = *attributes.lookup_or_default<int>(
      ".sculpt_face_set", bke::AttrDomain::Face, 1);
  const OffsetIndices<int> faces = mesh.faces();
  undo::push_begin(*CTX_data_scene(C), object, op);
  undo::push_nodes(*CTX_data_depsgraph_pointer(C), object, nodes, undo::Type::FaceSet);
  /* Explicit replacement: every descendant of each original face inherits
   * its base ID. Ordinary subdivision-level changes never call this. */
  for (const int face : faces.index_range()) {
    for (const int corner : faces[face]) {
      MultiresFaceSetGrid &grid = mmd.sculpt_face_set_grids[corner];
      MEM_SAFE_DELETE(grid.ids);
      grid.totid = 0;
      grid.uniform_id = base_ids[face];
    }
  }
  auto writer = face_set::ensure_face_sets_mesh(mesh);
  writer.finish();
  pbvh.tag_face_sets_changed(nodes);
  undo::push_end(object);
  WM_event_add_notifier(C, NC_OBJECT | ND_DRAW, &object);
  BKE_report(op->reports, RPT_INFO, "Base Face Sets propagated to all stored Multires samples");
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_face_sets_from_base(wmOperatorType *ot)
{
  ot->name = "Multires Face Sets from Base";
  ot->idname = "SCULPT_OT_multires_face_sets_from_base";
  ot->description = "Replace high-resolution Face Sets with the groups of the original faces; "
                    "this explicitly replaces fine boundaries and can be undone";
  ot->poll = multires_face_sets_poll;
  ot->exec = multires_face_sets_from_base_exec;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}


static bool sculpt_multires_base_fingerprint_poll(bContext *C)
{
  /* Also retained by the independent Face Set audit above. */
  const Object *object = CTX_data_active_object(C);
  return object && object->type == OB_MESH &&
         BKE_modifiers_findby_type(object, eModifierType_Multires);
}

/* AUDIT03 exact, bounded, read-only capture. Format: magic MRGEO03\0,
 * uint64 little-endian level/grids/area/count, then per-grid packed positions,
 * masks and one logical visibility byte per sample. No padding or pointer
 * addresses. Test runner verifies identity and compares corresponding slots. */
static bool audit03_surface_dump(const SubdivCCG &ccg, const char *path)
{
  static_assert(sizeof(float3) == 3 * sizeof(float) && sizeof(float) == 4);
  const uint32_t endian = 1;
  if (*reinterpret_cast<const unsigned char *>(&endian) != 1) {
    return false;
  }
  const int64_t count = ccg.positions.size();
  constexpr int64_t budget = int64_t(512) * 1024 * 1024;
  if (ccg.grids_num <= 0 || ccg.grid_size < 2 || ccg.grid_area <= 0 ||
      int64_t(ccg.grid_size) * ccg.grid_size != ccg.grid_area ||
      count != int64_t(ccg.grids_num) * ccg.grid_area || count <= 0 ||
      count > budget / 17 ||
      (!ccg.masks.is_empty() && ccg.masks.size() != count) ||
      (!ccg.grid_hidden.is_empty() &&
       (ccg.grid_hidden.size() != ccg.grids_num ||
        ccg.grid_hidden.group_size() != ccg.grid_area)) ||
      BLI_exists(path)) {
    return false;
  }
  std::vector<float> clear_mask(ccg.grid_area, 0.0f);
  std::vector<uint8_t> hidden(ccg.grid_area, 0);
  FILE *file = BLI_fopen(path, "wb");
  if (!file) {
    return false;
  }
  const char magic[8] = {'M','R','G','E','O','0','3','\0'};
  const uint64_t header[4] = {uint64_t(ccg.level), uint64_t(ccg.grids_num),
                              uint64_t(ccg.grid_area), uint64_t(count)};
  bool ok = std::fwrite(magic, 1, sizeof(magic), file) == sizeof(magic) &&
            std::fwrite(header, sizeof(uint64_t), 4, file) == 4;
  for (int g = 0; ok && g < ccg.grids_num; ++g) {
    const int64_t start = int64_t(g) * ccg.grid_area;
    const float *mask = ccg.masks.is_empty() ? clear_mask.data() : ccg.masks.data() + start;
    if (!ccg.grid_hidden.is_empty()) {
      const BitSpan bits = ccg.grid_hidden[g];
      for (int k = 0; k < ccg.grid_area; ++k) {
        hidden[k] = uint8_t(bool(bits[k]));
      }
    }
    const size_t area = size_t(ccg.grid_area);
    ok = std::fwrite(ccg.positions.data() + start, sizeof(float3), area, file) == area &&
         std::fwrite(mask, sizeof(float), area, file) == area &&
         std::fwrite(hidden.data(), sizeof(uint8_t), area, file) == area;
  }
  const int closed = std::fclose(file);
  return ok && closed == 0;
}

/* Recovery fixture only: exact original MDisps bytes, separate from the
 * evaluated CCG surface. Uniform fully allocated master, bounded export.
 * No writable CustomData acquisition, no evaluation and no native restore. */
static bool recovery_master_dump(const Mesh &mesh,
                                 const MultiresModifierData &mmd,
                                 const char *path)
{
  const uint32_t endian = 1;
  if (*reinterpret_cast<const unsigned char *>(&endian) != 1 ||
      mmd.totlvl < 1 || mmd.totlvl > 13 || mesh.corners_num <= 0 ||
      !mmd.sculpt_layers.is_empty() || BLI_exists(path)) {
    return false;
  }
  const int side = bke::subdiv::grid_size_from_level(mmd.totlvl);
  const int area = side * side;
  const int64_t count = int64_t(mesh.corners_num) * area;
  if (count > int64_t(512) * 1024 * 1024 / 12) {
    return false;
  }
  const auto *disps = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  if (!disps) {
    return false;
  }
  for (int g = 0; g < mesh.corners_num; ++g) {
    if (!disps[g].disps || disps[g].level != mmd.totlvl || disps[g].totdisp != area) {
      return false;
    }
  }
  FILE *file = BLI_fopen(path, "wb");
  if (!file) {
    return false;
  }
  const char magic[8] = {'M','D','M','S','T','R','0','1'};
  const uint64_t header[3] = {uint64_t(mmd.totlvl), uint64_t(mesh.corners_num), uint64_t(area)};
  bool ok = std::fwrite(magic, 1, 8, file) == 8 &&
            std::fwrite(header, sizeof(uint64_t), 3, file) == 3;
  for (int g = 0; ok && g < mesh.corners_num; ++g) {
    ok = std::fwrite(disps[g].disps, sizeof(float) * 3, size_t(area), file) == size_t(area);
  }
  const int closed = std::fclose(file);
  return ok && closed == 0;
}

/* R3 fixture: compare two newly constructed CPU evaluators. The recovered
 * master is an independently validated MDMSTR01 file, NOT written to Mesh
 * CustomData. Only read-only topology/mask inputs are borrowed synchronously.
 * No active CCG/PBVH, depsgraph binding, Undo or persistent storage replaced.
 * Visibility synchronization belongs to SculptSession, not this CCG builder.
 */
static bool recovery_detached_evaluator(const Object &object,
                                        const Mesh &mesh,
                                        const MultiresModifierData &mmd,
                                        const char *input,
                                        const char *reference_path,
                                        const char *candidate_path)
{
  using namespace bke::subdiv;
  const uint32_t endian = 1;
  if (*reinterpret_cast<const unsigned char *>(&endian) != 1 ||
      object.mode != OB_MODE_OBJECT || object.runtime->sculpt_session ||
      mesh.key || mesh.id.lib || object.id.lib ||
      BLI_listbase_count(&object.modifiers) != 1 ||
      mmd.totlvl != 7 || mmd.sculptlvl != 7 || mesh.corners_num != 6144 ||
      !mmd.sculpt_layers.is_empty() || mmd.sculpt_displacement_enabled ||
      mmd.sculpt_shrinkwrap_enabled ||
      (mmd.flags & eMultiresModifierFlag_UseSculptBaseMesh) ||
      CustomData_external_test(const_cast<CustomData *>(&mesh.corner_data), CD_MDISPS) ||
      !input[0] || !reference_path[0] || !candidate_path[0] ||
      std::strcmp(reference_path, candidate_path) == 0 ||
      BLI_exists(reference_path) || BLI_exists(candidate_path)) {
    return false;
  }
  constexpr int area = 65 * 65;
  constexpr int64_t count = int64_t(6144) * area;
  using Triple = float[3];
  static_assert(sizeof(Triple) == 12);
  const auto *master = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  if (!master) {
    return false;
  }
  for (int g = 0; g < mesh.corners_num; ++g) {
    if (!master[g].disps || master[g].level != 7 || master[g].totdisp != area) {
      return false;
    }
  }

  std::unique_ptr<Triple[]> recovered(new (std::nothrow) Triple[count]);
  if (!recovered) {
    return false;
  }
  FILE *file = BLI_fopen(input, "rb");
  if (!file) {
    return false;
  }
  char magic[8];
  uint64_t header[3];
  const bool read_ok = std::fread(magic, 1, 8, file) == 8 &&
      std::memcmp(magic, "MDMSTR01", 8) == 0 &&
      std::fread(header, sizeof(uint64_t), 3, file) == 3 &&
      header[0] == 7 && header[1] == 6144 && header[2] == area &&
      std::fread(recovered.get(), sizeof(Triple), count, file) == size_t(count) &&
      std::fgetc(file) == EOF && !std::ferror(file);
  const int closed = std::fclose(file);
  if (!read_ok || closed != 0) {
    return false;
  }
  std::vector<MDisps> descriptors(mesh.corners_num);
  for (int g = 0; g < mesh.corners_num; ++g) {
    Triple *data = recovered.get() + int64_t(g) * area;
    /* Independent replay gate already compared all master bytes. Check
     * the reopened template again; fail even for signed-zero mismatch. */
    if (std::memcmp(data, master[g].disps, size_t(area) * sizeof(Triple)) != 0) {
      return false;
    }
    for (int k = 0; k < area; ++k) {
      for (int a = 0; a < 3; ++a) {
        if (!std::isfinite(data[k][a])) {
          return false;
        }
      }
    }
    descriptors[g].disps = data;
    descriptors[g].level = 7;
    descriptors[g].totdisp = area;
    descriptors[g].hidden = nullptr;
  }

  const auto evaluate = [&](bool candidate, const char *path) {
    Settings settings;
    BKE_multires_subdiv_settings_init(&settings, &mmd);
    Subdiv *subdiv = new_from_mesh(&settings, &mesh);
    if (!subdiv) {
      return false;
    }
    if (candidate) {
      if (!displacement_attach_native_shadow(
              subdiv, &mesh, &mmd, descriptors.data(), mesh.corners_num)) {
        free(subdiv);
        return false;
      }
    }
    else {
      displacement_attach_from_multires(subdiv, &mesh, &mmd);
    }
    if (!eval_begin_from_mesh(subdiv, &mesh, SUBDIV_EVALUATOR_TYPE_CPU)) {
      free(subdiv);
      return false;
    }
    SubdivCCGMaskEvaluator mask{};
    const bool has_mask = BKE_subdiv_ccg_mask_init_from_paint(&mask, &mesh);
    const SubdivToCCGSettings ccg_settings{129, true, has_mask};
    /* Successfully initialized Subdiv is consumed by BKE_subdiv_to_ccg,
     * including its internal failure path. Do not double-free. */
    auto ccg = BKE_subdiv_to_ccg(*subdiv, ccg_settings, mesh, has_mask ? &mask : nullptr);
    if (has_mask) {
      mask.free(&mask);
    }
    if (!ccg || ccg->level != 7 || ccg->grids_num != 6144 || ccg->grid_area != area ||
        !ccg->grid_hidden.is_empty()) {
      return false;
    }
    return audit03_surface_dump(*ccg, path);
  };
  /* Sequential builds: never retain both dense CCGs simultaneously.
   * Each is destroyed before descriptors or borrowed mesh can disappear. */
  if (!evaluate(false, reference_path) || !evaluate(true, candidate_path)) {
    return false;
  }
  for (int g = 0; g < mesh.corners_num; ++g) {
    if (std::memcmp(master[g].disps, descriptors[g].disps, size_t(area) * sizeof(Triple)) != 0) {
      return false;
    }
  }
  std::printf("[T1539_RECOVERY_EVALUATOR] result=CAPTURED fresh=2 samples=%lld "
              "master_unchanged=1 visibility_scope=none authority=0\n",
              static_cast<long long>(count));
  std::fflush(stdout);
  return true;
}

static wmOperatorStatus sculpt_multires_base_fingerprint_exec(bContext *C, wmOperator *op)
{
  Object *object = CTX_data_active_object(C);
  if (!object || object->type != OB_MESH) {
    return OPERATOR_CANCELLED;
  }
  const SculptSession *ss = object->runtime->sculpt_session;
  if (ss && (ss->cache || ss->filter_cache)) {
    BKE_report(op->reports, RPT_ERROR, "Release the active stroke or filter before taking a fingerprint");
    return OPERATOR_CANCELLED;
  }
  const MultiresModifierData *mmd = sculpt_multires_layer_modifier(*object);
  if (!mmd) {
    return OPERATOR_CANCELLED;
  }
  const Mesh &mesh = *id_cast<const Mesh *>(object->data);
  const SubdivCCG *ccg = ss ? ss->subdiv_ccg : nullptr;
  if (ss && ccg && !ss->multires_ccg_view_valid()) {
    BKE_report(op->reports, RPT_ERROR, "Multires fingerprint refused: stale CCG instance");
    return OPERATOR_CANCELLED;
  }
  char recovered_path[1024], reference_path[1024], candidate_path[1024];
  RNA_string_get(op->ptr, "recovery_evaluator_input", recovered_path);
  RNA_string_get(op->ptr, "recovery_evaluator_reference", reference_path);
  RNA_string_get(op->ptr, "recovery_evaluator_candidate", candidate_path);
  if (recovered_path[0] || reference_path[0] || candidate_path[0]) {
    const char *enabled = std::getenv("BLENDER_T1539_RECOVERY_EVALUATOR_FIXTURE");
    if (!enabled || std::strcmp(enabled, "1") != 0 ||
        multires_publication_recovery_required(*object) ||
        !recovery_detached_evaluator(*object, mesh, *mmd, recovered_path,
                                     reference_path, candidate_path)) {
      BKE_report(op->reports, RPT_ERROR, "Detached recovery evaluator fixture refused");
      return OPERATOR_CANCELLED;
    }
    return OPERATOR_FINISHED;
  }
  char dump_path[1024];
  RNA_string_get(op->ptr, "audit03_dump_path", dump_path);
  if (dump_path[0]) {
    const char *enabled = std::getenv("BLENDER_MULTIRES_SURFACE_AUDIT03");
    if (!enabled || std::strcmp(enabled, "1") != 0 || !ss || !ccg || ss->expand_cache ||
        !audit03_surface_dump(*ccg, dump_path)) {
      BKE_report(op->reports, RPT_ERROR, "AUDIT03 capture refused or failed");
      return OPERATOR_CANCELLED;
    }
  }
  char master_path[1024];
  RNA_string_get(op->ptr, "recovery_master_path", master_path);
  if (master_path[0]) {
    const char *audit = std::getenv("BLENDER_MULTIRES_SURFACE_AUDIT03");
    const char *fixture = std::getenv("T1539_RECOVERY_CAMPAIGN");
    if (!audit || std::strcmp(audit, "1") != 0 || !fixture ||
        (std::strcmp(fixture, "1") != 0 && std::strcmp(fixture, "control") != 0) ||
        !ss || !ccg || ss->expand_cache || !recovery_master_dump(mesh, *mmd, master_path)) {
      BKE_report(op->reports, RPT_ERROR, "Recovery fixture master capture refused");
      return OPERATOR_CANCELLED;
    }
  }
  char label[128];
  RNA_string_get(op->ptr, "label", label);
  const bool payloads = RNA_boolean_get(op->ptr, "include_layer_payloads");
  const bool surface = RNA_boolean_get(op->ptr, "include_surface");
  const double start = BLI_time_now_seconds();
  const MDisps *base = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  /* No grids before the first subdivision is a valid base. */
  const MultiresAuditHash native = multires_audit_disps(base, base ? mesh.corners_num : 0);
  MultiresAuditHash cage, evaluated, metadata, mask_base, mask_master, mask_live;
  MultiresAuditHash visibility_base, visibility_master;
  cage.word(uint32_t(mesh.verts_num));
  for (const float3 &point : mesh.vert_positions()) {
    for (int axis = 0; axis < 3; axis++) {
      cage.scalar(point[axis]);
    }
  }
  if (surface && ccg) {
    evaluated.word(uint32_t(ccg->level));
    evaluated.word(uint32_t(ccg->grids_num));
    evaluated.word(uint32_t(ccg->grid_size));
    for (const float3 &point : ccg->positions) {
      for (int axis = 0; axis < 3; axis++) {
        evaluated.scalar(point[axis]);
      }
    }
  }
  const VArraySpan<float> base_masks = *mesh.attributes().lookup_or_default<float>(
      ".sculpt_mask", bke::AttrDomain::Point, 0.0f);
  mask_base.word(uint32_t(base_masks.size()));
  for (const float value : base_masks) {
    mask_base.scalar(value);
  }
  const GridPaintMask *stored_masks = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  mask_master.word(uint32_t(mesh.corners_num));
  mask_master.word(stored_masks != nullptr);
  for (int corner = 0; stored_masks && corner < mesh.corners_num; corner++) {
    const GridPaintMask &grid = stored_masks[corner];
    mask_master.word(uint32_t(grid.level));
    mask_master.word(grid.data != nullptr);
    if (grid.level < 1 || grid.level > 13) {
      mask_master.invalid++;
      continue;
    }
    const int side = bke::subdiv::grid_size_from_level(grid.level);
    for (int sample = 0; grid.data && sample < side * side; sample++) {
      mask_master.scalar(grid.data[sample]);
    }
  }
  mask_live.word(uint32_t(ccg ? ccg->masks.size() : 0));
  if (ccg) {
    for (const float value : ccg->masks) {
      mask_live.scalar(value);
    }
  }
  /* T15: fingerprint native visibility separately from displacement. This
   * inventories logical bits, excluding uninitialized bitmap padding. */
  const auto attrs = mesh.attributes();
  const auto hide_vert = attrs.lookup<bool>(".hide_vert", bke::AttrDomain::Point);
  const auto hide_poly = attrs.lookup<bool>(".hide_poly", bke::AttrDomain::Face);
  visibility_base.word(uint32_t(mesh.verts_num));
  visibility_base.word(bool(hide_vert));
  for (int i = 0; hide_vert && i < mesh.verts_num; ++i) {
    visibility_base.word(uint32_t((*hide_vert)[i]));
  }
  visibility_base.word(uint32_t(mesh.faces_num));
  visibility_base.word(bool(hide_poly));
  for (int i = 0; hide_poly && i < mesh.faces_num; ++i) {
    visibility_base.word(uint32_t((*hide_poly)[i]));
  }
  visibility_master.word(uint32_t(mesh.corners_num));
  visibility_master.word(base != nullptr);
  for (int i = 0; base && i < mesh.corners_num; ++i) {
    const MDisps &grid = base[i];
    visibility_master.word(uint32_t(grid.level));
    visibility_master.word(uint32_t(grid.totdisp));
    visibility_master.word(grid.hidden != nullptr);
    if (!grid.hidden) {
      continue;
    }
    if (grid.level < 1 || grid.level > 13) {
      ++visibility_master.invalid;
      continue;
    }
    const int side = bke::subdiv::grid_size_from_level(grid.level);
    if (grid.totdisp != side * side) {
      ++visibility_master.invalid;
      continue;
    }
    for (int j = 0; j < grid.totdisp; ++j) {
      visibility_master.word(uint32_t(bool(BLI_BITMAP_TEST(grid.hidden, j))));
    }
  }
  metadata.word(uint32_t(mmd->sculpt_layer_active));
  metadata.word(uint32_t(mmd->sculpt_layer_recording));
  int visible = 0;
  int index = 0;
  uint64_t layer_invalid = 0;
  std::printf("[MULTIRES_AUDIT_BEGIN] ");
  multires_audit_json_string(label);
  std::putchar('\n');
  for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
    metadata.text(layer.name);
    metadata.word(uint32_t(layer.flag));
    metadata.scalar(layer.strength);
    metadata.word(uint32_t(layer.level));
    metadata.word(uint32_t(layer.grids_num));
    visible += (layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0;
    MultiresAuditHash grids, l0;
    if (payloads) {
      /* Reject incompatible counts without walking an unknown descriptor table. */
      if (layer.grids_num < 0 ||
          (layer.grids_num != 0 && layer.grids_num != mesh.corners_num)) {
        grids.invalid++;
      }
      else {
        grids = multires_audit_disps(layer.disps, layer.grids_num);
      }
      l0.word(uint32_t(layer.base_verts_num));
      l0.word(layer.base_deltas != nullptr);
      if (layer.base_verts_num < 0 ||
          (layer.base_verts_num != 0 && layer.base_verts_num != mesh.verts_num)) {
        l0.invalid++;
      }
      else if (layer.base_deltas) {
        for (int vertex = 0; vertex < layer.base_verts_num; vertex++) {
          for (int axis = 0; axis < 3; axis++) {
            l0.scalar(layer.base_deltas[vertex][axis]);
          }
        }
      }
      else {
        l0.invalid += layer.base_verts_num != 0;
      }
    }
    if (payloads) {
      multires_perf03_layer_grid_audit(layer, index, mesh.corners_num);
    }
    layer_invalid += grids.invalid + l0.invalid;
    std::printf("[MULTIRES_LAYER_AUDIT] {\"index\":%d,\"name\":", index++);
    multires_audit_json_string(layer.name);
    std::printf(",\"level\":%d,\"visible\":%d,\"strength\":", layer.level,
                int((layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0));
    if (std::isfinite(layer.strength)) {
      std::printf("%.9g", double(layer.strength));
    }
    else {
      std::printf("null");
    }
    std::printf(
        ",\"payload_read\":%d,"
        "\"grids_hash\":\"%016llx\",\"l0_hash\":\"%016llx\",\"invalid\":%llu}\n",
        int(payloads),
        static_cast<unsigned long long>(grids.value),
        static_cast<unsigned long long>(l0.value),
        static_cast<unsigned long long>(grids.invalid + l0.invalid));
  }
  std::printf("[MULTIRES_BASE_AUDIT] {\"label\":");
  multires_audit_json_string(label);
  std::printf(
      ",\"object\":");
  multires_audit_json_string(object->id.name + 2);
  std::printf(
      ",\"modifier\":");
  multires_audit_json_string(mmd->modifier.name);
  std::printf(
      ",\"sculpt\":%d,\"top\":%d,\"verts\":%d,\"corners\":%d,\"native_available\":%d,"
      "\"active\":%d,\"recording\":%d,"
      "\"layers\":%d,\"visible\":%d,\"pending_coords\":%d,"
      "\"native_hash\":\"%016llx\",\"native_words\":%llu,"
      "\"cage_hash\":\"%016llx\",\"metadata_hash\":\"%016llx\"," 
      "\"mask_base_hash\":\"%016llx\",\"mask_master_hash\":\"%016llx\"," 
      "\"mask_live_hash\":\"%016llx\",\"mask_dirty\":%d,"
      "\"visibility_base_hash\":\"%016llx\",\"visibility_master_hash\":\"%016llx\","
      "\"surface_read\":%d,\"surface_hash\":\"%016llx\",\"invalid\":%llu,"
      "\"milliseconds\":%.3f}\n",
      mmd->sculptlvl, mmd->totlvl, mesh.verts_num, mesh.corners_num, int(base != nullptr),
      mmd->sculpt_layer_active,
      int(mmd->sculpt_layer_recording), index, visible,
      ccg ? int(ccg->dirty.coords) : 0,
      static_cast<unsigned long long>(native.value),
      static_cast<unsigned long long>(native.words),
      static_cast<unsigned long long>(cage.value),
      static_cast<unsigned long long>(metadata.value),
      static_cast<unsigned long long>(mask_base.value),
      static_cast<unsigned long long>(mask_master.value),
      static_cast<unsigned long long>(mask_live.value),
      ccg ? int(ccg->dirty.masks) : 0,
      static_cast<unsigned long long>(visibility_base.value),
      static_cast<unsigned long long>(visibility_master.value), int(surface && ccg),
      static_cast<unsigned long long>(evaluated.value),
      static_cast<unsigned long long>(native.invalid + cage.invalid + metadata.invalid +
                                      evaluated.invalid + mask_base.invalid + mask_master.invalid +
                                      mask_live.invalid + visibility_base.invalid +
                                      visibility_master.invalid + layer_invalid),
      (BLI_time_now_seconds() - start) * 1000.0);
  if (bke::multires_owner::master_generation_probe_enabled()) {
    const auto &writes = mesh.runtime->multires_master_writes;
    std::printf("[T1539_MASTER_WRITE_GENERATIONS] {\"label\":");
    multires_audit_json_string(label);
    std::printf(",\"grid_mask\":%llu,\"base_mask\":%llu,\"layout\":%llu,"
                "\"displacement\":%llu,\"layer_payload\":%llu,\"colors\":%llu,"
                "\"face_sets\":%llu,\"visibility\":%llu,\"authority\":0}\n",
                static_cast<unsigned long long>(writes.grid_mask.read()),
                static_cast<unsigned long long>(writes.base_mask.read()),
                static_cast<unsigned long long>(writes.layout.read()),
                static_cast<unsigned long long>(writes.displacement.read()),
                static_cast<unsigned long long>(writes.layer_payload.read()),
                static_cast<unsigned long long>(writes.colors.read()),
                static_cast<unsigned long long>(writes.face_sets.read()),
                static_cast<unsigned long long>(writes.visibility.read()));
  }
  if (ss && bke::multires_journal::native_lifetime_probe_enabled()) {
    std::printf("[T1539_VIEW_GENERATIONS] {\"label\":");
    multires_audit_json_string(label);
    std::printf(",\"owner_epoch\":%llu,\"view_epoch\":%llu,\"ccg_instance\":%llu,"
                "\"pbvh_ccg_instance\":%llu,\"authority\":0}\n",
                static_cast<unsigned long long>(ss->multires_owner.epoch()),
                static_cast<unsigned long long>(ss->multires_owner.view()),
                static_cast<unsigned long long>(ss->multires_ccg_lifetime.generation()),
                static_cast<unsigned long long>(ss->multires_pbvh_ccg_lifetime.generation()));
  }
  std::fflush(stdout);
  BKE_report(op->reports, RPT_INFO, "Read-only Multires fingerprints written to the launch log");
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_base_fingerprint(wmOperatorType *ot)
{
  ot->name = "Multires Base Fingerprint";
  ot->idname = "SCULPT_OT_multires_base_fingerprint";
  ot->description = "Read native base, stored layers and live surface without committing or adding an Undo step";
  ot->exec = sculpt_multires_base_fingerprint_exec;
  ot->poll = sculpt_multires_base_fingerprint_poll;
  /* Intentionally no REGISTER/UNDO flags: even Repeat Last must stay untouched. */
  ot->flag = 0;
  RNA_def_string(ot->srna, "label", "manual", 128, "Label", "Label written to the launch log");
  RNA_def_boolean(ot->srna, "include_layer_payloads", true, "Read Layer Payloads", "Read every stored layer sample; explicit cost on large meshes");
  RNA_def_boolean(ot->srna, "include_surface", true, "Read Live Surface", "Read live CCG coordinates without evaluating the object");
  RNA_def_string(ot->srna, "audit03_dump_path", nullptr, 1024, "Audit03 Dump Path",
                 "Opt-in test-only read-only binary capture; refuses existing files");
  RNA_def_string(ot->srna, "recovery_master_path", nullptr, 1024, "Recovery Master Path",
                 "Disposable fixture only; exact original displacement capture");
  RNA_def_string(ot->srna, "recovery_evaluator_input", nullptr, 1024, "Recovered Master",
                 "Fixture-only validated MDMSTR01 input");
  RNA_def_string(ot->srna, "recovery_evaluator_reference", nullptr, 1024, "Fresh Reference",
                 "Fixture-only fresh native CCG capture");
  RNA_def_string(ot->srna, "recovery_evaluator_candidate", nullptr, 1024, "Fresh Candidate",
                 "Fixture-only fresh detached CCG capture");
}


/* T15.1: diagnostic-only publication of an already edited native base.
 * No Mask stroke, new Undo step, layer creation, or alternative writer. */
static bool t151_geometry_probe_enabled()
{
  const auto enabled = [](const char *name) {
    const char *value = std::getenv(name);
    return value && std::strcmp(value, "1") == 0;
  };
  return enabled("BLENDER_MULTIRES_GEOMETRY_PROBE_T151") &&
         enabled("BLENDER_MULTIRES_SHARED_AUDIT") &&
         enabled("BLENDER_MULTIRES_NATIVE_BASE_KEEP_CCG_T12");
}

static bool sculpt_multires_geometry_probe_poll(bContext *C)
{
  const Object *ob = CTX_data_active_object(C);
  return t151_geometry_probe_enabled() && ob && ob->type == OB_MESH &&
         ob->mode == OB_MODE_SCULPT;
}

static wmOperatorStatus sculpt_multires_geometry_probe_exec(bContext *C, wmOperator *op)
{
  const auto reject = [&](const char *reason) {
    std::printf("[T151_GEOMETRY_PROBE] result=REJECTED reason=%s invoked_flush=0 authority=0\n",
                reason);
    std::fflush(stdout);
    BKE_report(op->reports, RPT_WARNING, reason);
    return OPERATOR_CANCELLED;
  };
  if (!sculpt_multires_geometry_probe_poll(C)) {
    return reject("disabled_or_mode");
  }
  Object *ob = CTX_data_active_object(C);
  SculptSession *ss = ob->runtime->sculpt_session;
  if (!ss || !ss->subdiv_ccg || !ss->multires_modifier || ss->cache ||
      ss->filter_cache || ss->expand_cache) {
    return reject("session_or_active_operation");
  }
  SubdivCCG *ccg = ss->subdiv_ccg;
  if (!ccg->dirty.coords || ccg->dirty.masks || ccg->dirty.hidden) {
    return reject("requires_pending_geometry_only");
  }
  if (!ob->modifiers.is_single() || ob->id.lib || ob->id.override_library) {
    return reject("object_or_stack");
  }
  ModifierData *md = nullptr;
  for (ModifierData &item : ob->modifiers) {
    md = &item;
  }
  if (!md || md->type != eModifierType_Multires || md != &ss->multires_modifier->modifier) {
    return reject("modifier_identity");
  }
  const auto &mmd = *ss->multires_modifier;
  Mesh &mesh = *id_cast<Mesh *>(ob->data);
  if (mesh.id.us != 1 || mesh.id.lib || mesh.id.override_library || mesh.key ||
      !mmd.sculpt_layers.is_empty() || (mmd.flags & eMultiresModifierFlag_UseSculptBaseMesh) ||
      mmd.sculpt_displacement_enabled || mmd.sculpt_shrinkwrap_enabled ||
      CustomData_external_test(&mesh.corner_data, CD_MDISPS)) {
    return reject("unsupported_native_storage");
  }
  if (!ccg->subdiv || ccg->level < 1 || ccg->level > 13 ||
      ccg->level != mmd.totlvl || ccg->level != mmd.sculptlvl ||
      ccg->grids_num <= 0 || ccg->grids_num != mesh.corners_num ||
      ccg->grid_size != bke::subdiv::grid_size_from_level(mmd.totlvl) ||
      ccg->grid_area != ccg->grid_size * ccg->grid_size ||
      ccg->positions.size() != int64_t(ccg->grids_num) * ccg->grid_area) {
    return reject("grid_layout");
  }
  for (const int face : mesh.faces().index_range()) {
    if (mesh.faces()[face].size() != 4) {
      return reject("nonquad_base");
    }
  }
  const auto *disps = static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data, CD_MDISPS));
  const auto *masks = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  if (!disps || (!ccg->masks.is_empty() && ccg->masks.size() != ccg->positions.size())) {
    return reject("missing_displacement_or_mask_layout");
  }
  for (int i = 0; i < ccg->grids_num; ++i) {
    if (!disps[i].disps || disps[i].level != mmd.totlvl ||
        disps[i].totdisp != ccg->grid_area ||
        (masks && (!masks[i].data || masks[i].level != mmd.totlvl))) {
      return reject("persistent_grid_layout");
    }
  }
  bke::pbvh::Tree *pbvh = bke::object::pbvh_get(*ob);
  IndexMaskMemory topology_memory;
  if (!pbvh || pbvh->type() != bke::pbvh::Type::Grids ||
      !pbvh->changed_nodes(bke::pbvh::ChangeType::Topology, topology_memory).is_empty()) {
    return reject("pbvh_or_topology");
  }
  const uint64_t owner = ss->multires_owner.epoch();
  const uint64_t view = ss->multires_owner.view();
  if (!owner || !view || ss->multires_owner.notifications().exhausted ||
      !(ss->multires_owner.key() == bke::multires_owner::Key{
            ob->id.session_uid, mesh.id.session_uid, md->persistent_uid})) {
    return reject("owner_or_view");
  }

  /* Same existing full writer used by Mask entry. Never use a fallback
   * refresh to make the diagnostic appear to have preserved its view. */
  bool preserved = false;
  const bool ok = multires_flush_sculpt_updates(ob, &preserved);
  SculptSession *after = ob->runtime->sculpt_session;
  const bool same_view = after && after == ss && after->subdiv_ccg == ccg &&
                         bke::object::pbvh_get(*ob) == pbvh &&
                         after->multires_owner.epoch() == owner &&
                         after->multires_owner.view() == view;
  const bool clean = same_view && !ccg->dirty.coords && !ccg->dirty.masks && !ccg->dirty.hidden;
  bool baseline = false;
  if (same_view) {
    std::lock_guard<std::mutex> lock(ccg->sculpt_dirty_position_grids_mutex);
    baseline = ccg->sculpt_journal_baseline.active();
  }
  const bool pass = ok && preserved && same_view && clean;
  std::printf("[T151_GEOMETRY_PROBE] result=%s invoked_flush=1 flush_ok=%d preserved=%d "
              "same_view=%d clean=%d baseline_active=%d owner=%llu view=%llu authority=0\n",
              pass ? "OBSERVED" : "INCONCLUSIVE", int(ok), int(preserved), int(same_view),
              int(clean), int(baseline), static_cast<unsigned long long>(owner),
              static_cast<unsigned long long>(view));
  std::fflush(stdout);
  if (!pass) {
    /* Flush may already have written storage: no rollback is promised. */
    BKE_report(op->reports, RPT_ERROR, "Diagnostic publication not verified; inspect native log");
    return OPERATOR_CANCELLED;
  }
  return OPERATOR_FINISHED;
}

/* AUDIT04F: disposable-fixture negative control. Attempt the real MemFile
 * push while the pre-publication fault is armed. No normal Undo action is
 * added by this operator, and no existing stack entries should change. */
static wmOperatorStatus sculpt_multires_undo_refusal_probe_exec(bContext *C, wmOperator *op)
{
  const char *fault = BLI_getenv("BLENDER_MULTIRES_FLUSH_REFUSE_AUDIT04");
  const bool fault_enabled = fault && std::strcmp(fault, "1") == 0;
  const char *audit = BLI_getenv("BLENDER_MULTIRES_SURFACE_AUDIT03");
  const bool audit_enabled = audit && std::strcmp(audit, "1") == 0;
  const char *recovery_fixture = BLI_getenv("BLENDER_MULTIRES_RECOVERY_FATAL_FIXTURE_T1539");
  const bool recovery_test = recovery_fixture && std::strcmp(recovery_fixture, "1") == 0 &&
                             multires_publication_serialization_blocked();
  if ((!fault_enabled && !recovery_test) || !audit_enabled) {
    return OPERATOR_CANCELLED;
  }
  Object *ob = CTX_data_active_object(C);
  SculptSession *ss = ob ? ob->runtime->sculpt_session : nullptr;
  SubdivCCG *ccg = ss ? ss->subdiv_ccg : nullptr;
  UndoStack *stack = ED_undo_stack_get();
  if (!ccg || !ccg->dirty.coords || ss->cache || ss->filter_cache ||
      ss->expand_cache || !stack || !stack->step_active || stack->step_init ||
      stack->group_level != 0) {
    BKE_report(op->reports, RPT_ERROR, "AUDIT04 Undo refusal probe prerequisites missing");
    return OPERATOR_CANCELLED;
  }
  struct Entry {
    const UndoStep *step;
    bool skip, applied, memfile, reuse;
    size_t bytes;
  };
  std::vector<Entry> before;
  for (const UndoStep &step : stack->steps) {
    before.push_back({&step, step.skip, step.is_applied, step.use_memfile_step,
                      step.use_old_bmain_data, step.data_size});
  }
  const UndoStep *active = stack->step_active;
  const UndoStep *memfile = stack->step_active_memfile;
  const bool has_redo = active->next != nullptr;
  const auto result = BKE_undosys_step_push_with_type(
      stack, C, "AUDIT04 rejected MemFile", BKE_UNDOSYS_TYPE_MEMFILE);
  bool same = stack->step_active == active && stack->step_active_memfile == memfile &&
              !stack->step_init && stack->group_level == 0;
  size_t i = 0;
  for (const UndoStep &step : stack->steps) {
    if (i >= before.size()) {
      same = false;
      break;
    }
    const Entry &old = before[i++];
    same &= old.step == &step && old.skip == step.skip && old.applied == step.is_applied &&
            old.memfile == step.use_memfile_step && old.reuse == step.use_old_bmain_data &&
            old.bytes == step.data_size;
  }
  same &= i == before.size();
  const bool pending = ob->runtime->sculpt_session == ss && ss->subdiv_ccg == ccg &&
                       ccg->dirty.coords && ss->needs_flush_to_id;
  const bool pass = result == UNDO_PUSH_RET_FAILURE && same && pending;
  std::printf("[AUDIT04_UNDO_REFUSAL_PROBE] result=%s same_stack=%d pending=%d "
              "redo_present=%d entries=%zu authority=0\n",
              pass ? "PASS" : "FAIL", int(same), int(pending), int(has_redo), before.size());
  std::fflush(stdout);
  return pass ? OPERATOR_FINISHED : OPERATOR_CANCELLED;
}

static void SCULPT_OT_multires_undo_refusal_probe_audit04(wmOperatorType *ot)
{
  ot->name = "Multires Undo Refusal Probe AUDIT04";
  ot->idname = "SCULPT_OT_multires_undo_refusal_probe_audit04";
  ot->description = "Diagnostic-only negative MemFile publication test on a disposable fixture";
  ot->exec = sculpt_multires_undo_refusal_probe_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = 0;
}

static void SCULPT_OT_multires_geometry_probe_t151(wmOperatorType *ot)
{
  ot->name = "Multires Geometry Publication Probe T15.1";
  ot->idname = "SCULPT_OT_multires_geometry_probe_t151";
  ot->description = "Diagnostic-only full native geometry publication without a Mask stroke";
  ot->exec = sculpt_multires_geometry_probe_exec;
  ot->poll = sculpt_multires_geometry_probe_poll;
  ot->flag = 0; /* Existing sculpt strokes own their Undo steps. */
}

/* T153.2: deliberately seed a discontinuity on a disposable native fixture.
 * Explicit opt-in; no Undo step and no saving. Not a brush or release tool.
 * The caller must terminate this test process afterwards, including on failure. */
static bool t1532_dependency_poll(bContext *C)
{
  const char *enabled = std::getenv("BLENDER_MULTIRES_DEPENDENCY_PROBE_T1532");
  return enabled && std::strcmp(enabled, "1") == 0 &&
         sculpt_multires_geometry_probe_poll(C) &&
         bke::multires_journal::seam_producer_enabled();
}

static wmOperatorStatus t1532_dependency_exec(bContext *C, wmOperator *op)
{
  using namespace bke::multires_journal;
  const auto fail = [&](const char *why) {
    std::printf("[T1532_DEPENDENCY] result=FAIL reason=%s authority=0\n", why);
    std::fflush(stdout);
    BKE_report(op->reports, RPT_ERROR, why);
    return OPERATOR_CANCELLED;
  };
  if (!t1532_dependency_poll(C)) {
    return fail("disabled");
  }
  Object *ob = CTX_data_active_object(C);
  SculptSession *ss = ob->runtime->sculpt_session;
  bke::pbvh::Tree *pbvh = bke::object::pbvh_get(*ob);
  if (!ss || !pbvh || !bke::pbvh::multires_seam_producer_supported(*ob, *pbvh) ||
      ss->cache || ss->filter_cache || ss->expand_cache || !ss->subdiv_ccg) {
    return fail("scope");
  }
  SubdivCCG &ccg = *ss->subdiv_ccg;
  Mesh &mesh = *id_cast<Mesh *>(ob->data);
  const int count = int(ccg.positions.size());
  const int area = ccg.grid_area;
  const int side = ccg.grid_size;
  const int mode = RNA_int_get(op->ptr, "test_case");
  const bool seed_pos = mode != 1;
  const bool seed_mask = mode != 0;
  const bool overflow = mode == 3;
  constexpr int64_t snapshot_budget = int64_t(512) * 1024 * 1024;
  if (mode < 0 || mode > 3 || ccg.dirty.coords || ccg.dirty.masks || ccg.dirty.hidden ||
      ccg.sculpt_seam_footprint_invalid || !ccg.sculpt_dirty_position_grids.is_empty() ||
      ccg.positions.size() > std::numeric_limits<int>::max() || count <= 0 ||
      int64_t(count) > snapshot_budget / (sizeof(float3) + sizeof(float)) ||
      ccg.masks.size() != count || side < 3 || ccg.normals.size() != count ||
      ccg.sculpt_journal_baseline.active()) {
    return fail("clean_layout_or_snapshot_budget");
  }
  /* Require a fully visible fixture and exact zero mask; avoid touching a
   * protected slot. Require live and persistent mask payloads already equal. */
  if (!ccg.grid_hidden.is_empty() &&
      (ccg.grid_hidden.size() != ccg.grids_num || ccg.grid_hidden.group_size() != area)) {
    return fail("hidden_layout");
  }
  for (int g = 0; g < ccg.grids_num; ++g) {
    if (!ccg.grid_hidden.is_empty()) {
      for (const bool hidden : ccg.grid_hidden[g]) {
        if (hidden) {
          return fail("hidden_fixture");
        }
      }
    }
  }
  const auto *mask_store = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  if (!mask_store) {
    return fail("mask_storage");
  }
  for (int g = 0; g < ccg.grids_num; ++g) {
    if (!mask_store[g].data || mask_store[g].level != ccg.level) {
      return fail("mask_descriptor");
    }
    for (int j = 0; j < area; ++j) {
      const float live = ccg.masks[int64_t(g) * area + j];
      const float stored = mask_store[g].data[j];
      if (live != 0.0f || stored != live || std::signbit(live) || std::signbit(stored)) {
        return fail("mask_not_clear");
      }
    }
  }
  IndexMaskMemory clean_pos_memory, clean_mask_memory, clean_topology_memory;
  if (!pbvh->changed_nodes(bke::pbvh::ChangeType::Positions, clean_pos_memory).is_empty() ||
      !pbvh->changed_nodes(bke::pbvh::ChangeType::Masks, clean_mask_memory).is_empty() ||
      !pbvh->changed_nodes(bke::pbvh::ChangeType::Topology, clean_topology_memory).is_empty()) {
    return fail("pending_pbvh");
  }
  IndexMaskMemory leaf_memory;
  const IndexMask leaves = bke::pbvh::all_leaf_nodes(*pbvh, leaf_memory);
  const auto nodes = pbvh->nodes<bke::pbvh::GridsNode>();
  Array<int> owners(ccg.grids_num, -1);
  bool layout_ok = true;
  leaves.foreach_index([&](const int n) {
    for (const int g : nodes[n].grids()) {
      if (g < 0 || g >= ccg.grids_num || owners[g] != -1) {
        layout_ok = false;
      }
      else {
        owners[g] = n;
      }
    }
  });
  for (const int owner : owners) {
    layout_ok &= owner >= 0;
  }
  if (!layout_ok || ccg.grid_to_face_map.size() != ccg.grids_num) {
    return fail("owner_map");
  }
  const CCGKey key = BKE_subdiv_ccg_key_top_level(ccg);
  int a = -1, b = -1, ga = -1, gb = -1;
  for (const auto &edge : ccg.adjacent_edges) {
    if (edge.boundary_coords.size() != 2 || edge.boundary_coords[0].size() != 2 * side ||
        edge.boundary_coords[1].size() != 2 * side) {
      continue;
    }
    /* Avoid base vertices and the duplicated midpoint. */
    const int k = side / 2;
    const auto p = edge.boundary_coords[0][k];
    const auto q = edge.boundary_coords[1][k];
    const auto valid = [&](const SubdivCCGCoord &v) {
      return v.grid_index >= 0 && v.grid_index < ccg.grids_num &&
             v.x >= 0 && v.y >= 0 && v.x < side && v.y < side;
    };
    const auto outer_interior = [&](const SubdivCCGCoord &v) {
      return (v.x == side - 1 && v.y > 0 && v.y < side - 1) ||
             (v.y == side - 1 && v.x > 0 && v.x < side - 1);
    };
    if (!valid(p) || !valid(q) || !outer_interior(p) || !outer_interior(q) ||
        owners[p.grid_index] == owners[q.grid_index] ||
        ccg.grid_to_face_map[p.grid_index] == ccg.grid_to_face_map[q.grid_index]) {
      continue;
    }
    const int i = p.to_index(key), j = q.to_index(key);
    if (i == j || i < 0 || j < 0 || i >= count || j >= count) {
      continue;
    }
    const float3 &x = ccg.positions[i], &y = ccg.positions[j];
    if (std::memcmp(&x[0], &y[0], 3 * sizeof(float)) != 0 ||
        !std::isfinite(x.x) || !std::isfinite(x.y) || !std::isfinite(x.z) ||
        x.x + 0.001f == x.x) {
      continue;
    }
    a = i; b = j; ga = p.grid_index; gb = q.grid_index;
    break;
  }
  if (a < 0) {
    return fail("no_cross_node_pair");
  }
  const int face = ccg.grid_to_face_map[ga];
  if (face < 0 || face >= ccg.faces.size()) {
    return fail("face");
  }
  std::unique_ptr<float3[]> before(new (std::nothrow) float3[count]);
  std::unique_ptr<float[]> before_mask(new (std::nothrow) float[count]);
  if (!before || !before_mask) {
    return fail("allocation");
  }
  for (int i = 0; i < count; ++i) {
    before[i] = ccg.positions[i];
    before_mask[i] = ccg.masks[i];
  }

  /* Deliberate seed is tracked separately from subsequent real averaging.
   * From this point cancellation does NOT restore the fixture. */
  const float expected_x = (before[a].x + 0.001f + before[b].x) * 0.5f;
  if (seed_pos) {
    ccg.positions[a].x += 0.001f;
  }
  if (seed_mask) {
    ccg.masks[a] = 0.5f;
  }
  SeamWrites seed;
  seed.note(a, seed_pos, seed_mask);
  pbvh->record_multires_seam_writes(ccg, seed);
  const IndexMask initial(IndexRange(owners[ga], 1));
  SeamWrites writes(overflow ? 0 : seam_event_limit);
  BKE_subdiv_ccg_update_normals(ccg, IndexMask(IndexRange(face, 1)), &writes);
  pbvh->record_multires_seam_writes(ccg, writes, &initial);

  IndexMaskMemory pos_memory, mask_memory;
  const IndexMask pn = pbvh->changed_nodes(bke::pbvh::ChangeType::Positions, pos_memory);
  const IndexMask mn = pbvh->changed_nodes(bke::pbvh::ChangeType::Masks, mask_memory);
  uint64_t changed_pos = 0, changed_mask = 0, miss_sample = 0, miss_grid = 0;
  uint64_t miss_pos_node = 0, miss_mask_node = 0, bad_bounds = 0, nonfinite = 0;
  uint64_t mask_outside_pair = 0;
  bool target_pos = false, target_mask = false;
  const bool sample_layout = ccg.sculpt_dirty_position_sample_flags.size() == count;
  const bool grid_layout = ccg.sculpt_dirty_position_grid_flags.size() == ccg.grids_num;
  for (int i = 0; i < count; ++i) {
    const int g = i / area, n = owners[g];
    const float3 &p = ccg.positions[i];
    const bool pc = std::memcmp(&p[0], &before[i][0], 3 * sizeof(float)) != 0;
    const bool mc = std::memcmp(&ccg.masks[i], &before_mask[i], sizeof(float)) != 0;
    nonfinite += !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
                 !std::isfinite(ccg.masks[i]);
    if (pc) {
      ++changed_pos;
      miss_sample += !sample_layout || !ccg.sculpt_dirty_position_sample_flags[i];
      miss_grid += !grid_layout || !ccg.sculpt_dirty_position_grid_flags[g];
      miss_pos_node += !pn.contains(n);
      int bound_node = n;
      int depth = 0;
      while (bound_node >= 0) {
        if (bound_node >= nodes.size() || ++depth > nodes.size()) {
          ++bad_bounds;
          break;
        }
        const auto &bounds = nodes[bound_node].bounds();
        for (int axis = 0; axis < 3; ++axis) {
          bad_bounds += !std::isfinite(bounds.min[axis]) ||
                        !std::isfinite(bounds.max[axis]) ||
                        p[axis] < bounds.min[axis] || p[axis] > bounds.max[axis];
        }
        bound_node = nodes[bound_node].parent().value_or(-1);
      }
      target_pos |= i == b;
    }
    if (mc) {
      ++changed_mask;
      miss_mask_node += !mn.contains(n);
      mask_outside_pair += i != a && i != b;
      target_mask |= i == b;
    }
  }
  const auto mask_flags_clear = [&](int n) {
    return !(nodes[n].flag_ & (bke::pbvh::Node::FullyMasked | bke::pbvh::Node::FullyUnmasked));
  };
  const bool mask_flags_ok = !seed_mask ||
      (mask_flags_clear(owners[ga]) && mask_flags_clear(owners[gb]));
  const bool fallback = ccg.sculpt_seam_footprint_invalid;
  const bool all_leaves_pos = !changed_pos || pn.size() == leaves.size();
  const bool all_leaves_mask = !changed_mask || mn.size() == leaves.size();
  const bool observed = !nonfinite && !bad_bounds && !miss_pos_node && !miss_mask_node &&
      mask_flags_ok && (!seed_pos || (target_pos && ccg.positions[a].x == expected_x &&
                                      ccg.positions[b].x == expected_x &&
                                      ccg.positions[b].x != before[b].x)) &&
      (!seed_mask || target_mask) &&
      (!seed_mask || (ccg.masks[a] == 0.25f && ccg.masks[b] == 0.25f &&
                      mask_outside_pair == 0)) &&
      (overflow ? fallback && all_leaves_pos && all_leaves_mask &&
                      writes.position_overflow && writes.mask_overflow :
                  !fallback && !miss_sample && !miss_grid) &&
      ccg.dirty.coords == (changed_pos != 0) && ccg.dirty.masks == (changed_mask != 0);
  std::printf("[T1532_DEPENDENCY] result=%s case=%d a=%d b=%d node_a=%d node_b=%d "
              "changed_pos=%llu changed_mask=%llu target_pos=%d target_mask=%d "
              "missing_sample=%llu missing_grid_slots=%llu missing_pos_node=%llu "
              "missing_mask_node=%llu bad_bounds=%llu mask_outside_pair=%llu "
              "nonfinite=%llu fallback=%d all_leaves_pos=%d all_leaves_mask=%d "
              "pos_overflow=%d mask_overflow=%d mask_flags_ok=%d authority=0\n",
              observed ? "OBSERVED" : "FAIL", mode, a, b, owners[ga], owners[gb],
              (unsigned long long)changed_pos, (unsigned long long)changed_mask,
              int(target_pos), int(target_mask), (unsigned long long)miss_sample,
              (unsigned long long)miss_grid, (unsigned long long)miss_pos_node,
              (unsigned long long)miss_mask_node, (unsigned long long)bad_bounds,
              (unsigned long long)mask_outside_pair, (unsigned long long)nonfinite,
              int(fallback), int(all_leaves_pos), int(all_leaves_mask),
              int(writes.position_overflow), int(writes.mask_overflow), int(mask_flags_ok));
  std::fflush(stdout);
  if (!observed) {
    return fail("dependency_oracle");
  }
  const char *expansion = std::getenv("BLENDER_MULTIRES_REGION_EXPANSION_T1533");
  if (expansion && std::strcmp(expansion, "1") == 0) {
    if (mode != 0 || !multires_region_expansion_probe_t1533(*ob, ga, gb)) {
      return fail("regional_expansion");
    }
  }
  /* Freeze the edited surface to verify that the existing persistent route
   * does not change it. Mask-only may legitimately report preserved=false. */
  for (int i = 0; i < count; ++i) {
    before[i] = ccg.positions[i];
    before_mask[i] = ccg.masks[i];
  }
  bool preserved = false;
  const bool ok = multires_flush_sculpt_updates(ob, &preserved);
  if (!ok || ob->runtime->sculpt_session != ss || ss->subdiv_ccg != &ccg ||
      bke::object::pbvh_get(*ob) != pbvh) {
    return fail("publication_or_view");
  }
  const auto *after_mask = static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data, CD_GRID_PAINT_MASK));
  uint64_t live_diff = 0, mask_diff = 0, master_diff = 0;
  for (int g = 0; g < ccg.grids_num; ++g) {
    if (!after_mask || !after_mask[g].data || after_mask[g].level != ccg.level) {
      return fail("published_mask_layout");
    }
    for (int j = 0; j < area; ++j) {
      const int i = g * area + j;
      live_diff += std::memcmp(&ccg.positions[i][0], &before[i][0], 3 * sizeof(float)) != 0;
      mask_diff += ccg.masks[i] != before_mask[i];
      master_diff += after_mask[g].data[j] != before_mask[i];
    }
  }
  IndexMaskMemory after_pos_memory, after_mask_memory;
  const bool clean = !ccg.dirty.coords && !ccg.dirty.masks && !ccg.dirty.hidden &&
      !ccg.sculpt_seam_footprint_invalid && ccg.sculpt_dirty_position_grids.is_empty() &&
      pbvh->changed_nodes(bke::pbvh::ChangeType::Positions, after_pos_memory).is_empty() &&
      pbvh->changed_nodes(bke::pbvh::ChangeType::Masks, after_mask_memory).is_empty();
  const bool pass = clean && !live_diff && !mask_diff && !master_diff &&
                    (!changed_pos || preserved);
  std::printf("[T1532_PUBLICATION] result=%s case=%d preserved=%d clean=%d "
              "live_diff=%llu mask_diff=%llu master_mask_diff=%llu authority=0\n",
              pass ? "OBSERVED" : "FAIL", mode, int(preserved), int(clean),
              (unsigned long long)live_diff, (unsigned long long)mask_diff,
              (unsigned long long)master_diff);
  std::fflush(stdout);
  return pass ? OPERATOR_FINISHED : fail("publication_oracle");
}

static void SCULPT_OT_multires_dependency_probe_t1532(wmOperatorType *ot)
{
  ot->name = "Multires Dependency Probe T153.2";
  ot->idname = "SCULPT_OT_multires_dependency_probe_t1532";
  ot->description = "Destructive test-only seam seed on a disposable fixture; no Undo or save";
  ot->poll = t1532_dependency_poll;
  ot->exec = t1532_dependency_exec;
  ot->flag = 0;
  RNA_def_int(ot->srna, "test_case", 0, 0, 3, "Test Case",
              "0 geometry, 1 mask, 2 mixed, 3 overflow", 0, 3);
}

/* Q09 A11: synthetic pending CCG edit on the disposable corrected
 * background fixture. Never call this a brush stroke or a publication.
 * The process must exit without saving, even if an assertion fails. */
static bool q09_pending_probe_poll(bContext *C)
{
  const auto enabled=[](const char *key) {
    const char *v=std::getenv(key);
    return v && std::strcmp(v,"1")==0;
  };
  const char *phase=std::getenv("BSE_RC2_IO_PHASE");
  const Object *ob=CTX_data_active_object(C);
  return G.background && phase && std::strcmp(phase,"q09_pending")==0 &&
         enabled("BSE_RC2_CORRECTED_EVAL") &&
         enabled("BLENDER_MULTIRES_LAYER_PRIOR_CARRY_RC2") &&
         enabled("BLENDER_MULTIRES_LAYER_SECOND_STROKE_RC2") &&
         ob && ob->type==OB_MESH && ob->mode==OB_MODE_SCULPT &&
         std::strcmp(ob->id.name+2,"RC2_RESIDUAL_IO_SOURCE")==0;
}

static wmOperatorStatus q09_pending_probe_exec(bContext *C, wmOperator *op)
{
  const auto fail=[&](const char *why) {
    std::printf("[RC2_Q09_PENDING_FAILURE] reason=%s authority=0\n",why);
    std::fflush(stdout);
    BKE_report(op->reports,RPT_ERROR,why);
    return OPERATOR_CANCELLED;
  };
  if (!q09_pending_probe_poll(C)) return fail("disabled");
  Object *ob=CTX_data_active_object(C);
  SculptSession *ss=ob->runtime->sculpt_session;
  if (!ss || ss->cache || ss->filter_cache || ss->expand_cache ||
      !ss->subdiv_ccg || !ss->multires_ccg_view_valid() ||
      !ob->modifiers.is_single() || ob->id.lib || ob->id.override_library)
    return fail("scope");
  MultiresModifierData *mmd=sculpt_multires_layer_modifier(*ob);
  const ID *original_data=ob->data;
  Mesh &mesh=*id_cast<Mesh *>(ob->data);
  if (!mmd || mmd!=ss->multires_modifier ||
      std::strcmp(mmd->modifier.name,"RC2_Q09_CORRECTED_FIXTURE")!=0 ||
      mesh.id.us!=1 || mesh.id.lib || mesh.id.override_library || mesh.key ||
      CustomData_external_test(&mesh.corner_data,CD_MDISPS))
    return fail("owner");
  if (!bke::object::pbvh_get(*ob)) {
    Depsgraph *depsgraph=CTX_data_ensure_evaluated_depsgraph(C);
    if (!depsgraph) return fail("depsgraph");
    BKE_sculpt_update_object_for_edit(depsgraph,ob,false);
    ss=ob->runtime->sculpt_session;
    mmd=sculpt_multires_layer_modifier(*ob);
  }
  if (ob->data!=original_data || !ss || !mmd || !ss->subdiv_ccg ||
      !ss->multires_ccg_view_valid() || ss->multires_modifier!=mmd ||
      ss->cache || ss->filter_cache || ss->expand_cache)
    return fail("rebinding");
  SubdivCCG *ccg=ss->subdiv_ccg;
  bke::pbvh::Tree *pbvh=bke::object::pbvh_get(*ob);
  const auto *layer=bke::multires_layers::active(*mmd);
  const int side=ccg->grid_size, area=ccg->grid_area;
  const int64_t count=ccg->positions.size();
  const int test_case=RNA_int_get(op->ptr,"test_case");
  if (!pbvh || pbvh->type()!=bke::pbvh::Type::Grids ||
      !layer || !bke::multires_layers::is_effective(*layer) ||
      !bke::multires_layers::axis_stage_valid(*layer) ||
      !bke::multires_layers::residual_stage_valid(*layer) ||
      layer->axis_stage_num!=1 || layer->residual_stage_num!=1 ||
      ccg->dirty.coords || ccg->dirty.masks || ccg->dirty.hidden ||
      side<5 || side>257 || area!=side*side || ccg->level!=mmd->totlvl ||
      ccg->grids_num!=mesh.corners_num || count<=0 || count>131072 ||
      count!=int64_t(ccg->grids_num)*area || test_case<0 || test_case>7 ||
      mmd->sculpt_layers.count()>16 ||
      (!ccg->masks.is_empty() && ccg->masks.size()!=count) ||
      (!ccg->grid_hidden.is_empty() &&
       (ccg->grid_hidden.size()!=ccg->grids_num || ccg->grid_hidden.group_size()!=area)))
    return fail("clean_layout");
  const auto inventory=bke::multires_layers::inspect_storage(*mmd,mesh,true);
  if (inventory.rejected || inventory.binding!=bke::multires_owner::Binding::Matched)
    return fail("inventory");
  const bool low_case=test_case==1 || test_case>=6;
  int corner=low_case ? layer->residual_stage[0].corner_id :
                        layer->axis_stage[0].corner_id;
  int sample=low_case ? layer->residual_stage[0].sample :
                        layer->axis_stage[0].sample;
  const bool protected_case=test_case==2 || test_case==5;
  int g=-1;
  for (int i=0;i<mesh.corners_num;++i) {
    if (mmd->sculpt_corner_ids[i]==corner) {
      if (g>=0) return fail("duplicate_corner");
      g=i;
    }
  }
  if (g<0 || sample<0 || sample>=area || sample%side==0 || sample%side==side-1 ||
      sample/side==0 || sample/side==side-1)
    return fail("seed_identity");
  std::vector<int64_t> slots{int64_t(g)*area+sample};
  const auto writable=[&](int64_t index) {
    return index>=0 && index<count &&
        (ccg->grid_hidden.is_empty() || !ccg->grid_hidden[index/area][index%area]) &&
        (ccg->masks.is_empty() || ccg->masks[index]==0.0f);
  };
  if (test_case>=3 && test_case<=5) {
    /* Use the same native outer-edge coordinate census as T153.2.
     * Both aliases are edited identically, not a discontinuity invented
     * on one side of the seam. Distinct groups use disjoint grids. */
    slots.clear();
    const CCGKey key=BKE_subdiv_ccg_key_top_level(*ccg);
    const size_t wanted=test_case==4 ? 4 : 2;
    const auto outer=[&](const SubdivCCGCoord &v) {
      return v.grid_index>=0 && v.grid_index<ccg->grids_num &&
             v.x>=0 && v.x<side && v.y>=0 && v.y<side &&
             ((v.x==side-1 && v.y>0 && v.y<side-1) ||
              (v.y==side-1 && v.x>0 && v.x<side-1));
    };
    if (ccg->grid_to_face_map.size()!=ccg->grids_num) return fail("seam_face_map");
    for (const auto &edge:ccg->adjacent_edges) {
      if (edge.boundary_coords.size()!=2 ||
          edge.boundary_coords[0].size()!=2*side ||
          edge.boundary_coords[1].size()!=2*side) continue;
      const auto x=edge.boundary_coords[0][side/2];
      const auto y=edge.boundary_coords[1][side/2];
      if (!outer(x) || !outer(y) || x.grid_index==y.grid_index ||
          ccg->grid_to_face_map[x.grid_index]==ccg->grid_to_face_map[y.grid_index]) continue;
      const int64_t i=x.to_index(key), j=y.to_index(key);
      if (i==j || !writable(i) || !writable(j)) continue;
      bool reused=false;
      for (int64_t old:slots)
        reused |= old/area==x.grid_index || old/area==y.grid_index;
      if (reused) continue;
      const auto &u=ccg->positions[i], &v=ccg->positions[j];
      if (std::memcmp(&u[0],&v[0],sizeof(float)*3)!=0 ||
          !std::isfinite(u.x) || !std::isfinite(u.y) || !std::isfinite(u.z) ||
          u.z+0x1p-10f==u.z) continue;
      slots.push_back(i);
      slots.push_back(j);
      if (slots.size()==wanted) break;
    }
    if (slots.size()!=wanted) return fail("seam_pair_census");
    g=int(slots[0]/area);
    sample=int(slots[0]%area);
    corner=mmd->sculpt_corner_ids[g];
    if (corner<=0) return fail("seam_corner_identity");
  }
  const int64_t slot=slots[0];
  if (!ccg->grid_hidden.is_empty() && ccg->grid_hidden[g][sample])
    return fail("seed_hidden");
  if (!ccg->masks.is_empty() && ccg->masks[slot]!=0.0f)
    return fail("seed_existing_mask");
  const bool mask_missing=ccg->masks.is_empty();
  for (int64_t index:slots) {
    const auto &original=ccg->positions[index];
    const float z=original.z+0x1p-10f;
    if (!std::isfinite(original.x) || !std::isfinite(original.y) ||
        !std::isfinite(original.z) || !std::isfinite(z) || z==original.z)
      return fail("seed_nonfinite");
  }

  /* Exact byte and address witnesses, not only hashes or write counters.
   * Snapshot geometry descriptors/pages and correction arrays for EVERY
   * layer and the native base. No claims about unrelated channel writers. */
  struct Part {
    const void *address;
    std::vector<unsigned char> bytes;
  };
  std::vector<Part> parts;
  size_t cursor=0, bytes=0;
  constexpr size_t budget=32*1024*1024;
  const auto part=[&](const void *ptr,size_t size,bool compare,bool allocated=true) {
    if ((!ptr && size) || (ptr && size && allocated && MEM_allocN_len(ptr)<size))
      return false;
    if (compare) {
      if (cursor>=parts.size()) return false;
      const auto &old=parts[cursor++];
      return old.address==ptr && old.bytes.size()==size &&
             (!size || std::memcmp(old.bytes.data(),ptr,size)==0);
    }
    if (size>budget-bytes) return false;
    Part old{ptr,{}};
    if (size) {
      const auto *p=static_cast<const unsigned char *>(ptr);
      old.bytes.assign(p,p+size);
    }
    bytes+=size;
    parts.push_back(std::move(old));
    return true;
  };
  const auto directory=[&](const MDisps *dirs,bool compare) {
    if (!dirs || !part(dirs,size_t(mesh.corners_num)*sizeof(MDisps),compare)) return false;
    for (int j=0;j<mesh.corners_num;++j) {
      const auto &page=dirs[j];
      if (page.level!=ccg->level || page.totdisp!=area ||
          !part(page.disps,page.disps?size_t(area)*sizeof(float[3]):0,compare))
        return false;
    }
    return true;
  };
  const auto capture=[&](bool compare) {
    if (!part(mmd->sculpt_corner_ids,size_t(mesh.corners_num)*sizeof(int),compare) ||
        !directory(static_cast<const MDisps *>(
             CustomData_get_layer(&mesh.corner_data,CD_MDISPS)),compare)) return false;
    for (const auto &entry:mmd->sculpt_layers) {
      if (!part(&entry,sizeof(entry),compare,false) ||
          entry.base_deltas || entry.base_verts_num ||
          entry.grids_num!=mesh.corners_num ||
          !bke::multires_layers::axis_stage_valid(entry) ||
          !bke::multires_layers::residual_stage_valid(entry) ||
          !directory(entry.disps,compare) ||
          !part(entry.axis_stage,size_t(entry.axis_stage_num)*sizeof(MultiresLayerAxisStage),compare) ||
          !part(entry.residual_stage,size_t(entry.residual_stage_num)*sizeof(MultiresLayerResidualStage),compare))
        return false;
    }
    return !compare || cursor==parts.size();
  };
  try {
    if (!capture(false)) return fail("master_snapshot");
    std::vector<float3> target(ccg->positions.begin(),ccg->positions.end());
    for (int64_t index:slots) target[index].z+=0x1p-10f;
    /* A11-FIX01: a clean ordinary fixture may have no live mask buffer.
     * Materialize a zero-only TEMPORARY CCG buffer for the isolated negative
     * probe, not the persistent GridPaintMask. No mask writer is invoked.
     * The deliberate synthetic seed is not a real mask stroke. */
    if (protected_case && mask_missing)
      ccg->masks=Array<float>(count,0.0f);
    std::vector<float> target_masks;
    if (!ccg->masks.is_empty())
      target_masks.assign(ccg->masks.begin(),ccg->masks.end());
    if (protected_case) target_masks[slot]=1.0f;
    const auto owner=ss->multires_owner.epoch(), view=ss->multires_owner.view();
    const auto observations=mesh.runtime->multires_master_writes.observed_tokens();
    std::printf("[RC2_Q09_PENDING_BEGIN] case=%d uid=%d corner=%d sample=%d authority=0\n",
                test_case,layer->sculpt_uid,corner,sample);
    std::fflush(stdout);
    /* Intentional synthetic input: the guard must stop BEFORE footprint
     * synchronization. Do not tag this as a brush or fabricate its journal. */
    for (int64_t index:slots) ccg->positions[index]=target[index];
    if (test_case>=3 && test_case<=5) {
      for (size_t pair=0;pair<slots.size()/2;++pair) {
        const int64_t a=slots[pair*2], b=slots[pair*2+1];
        std::printf("[RC2_Q09_PENDING_SEAM] case=%d pair=%llu grid_a=%lld sample_a=%lld "
                    "grid_b=%lld sample_b=%lld authority=0\n",test_case,
                    static_cast<unsigned long long>(pair),
                    static_cast<long long>(a/area),static_cast<long long>(a%area),
                    static_cast<long long>(b/area),static_cast<long long>(b%area));
      }
    }
    if (protected_case) ccg->masks[slot]=1.0f;
    std::printf("[RC2_Q09_PENDING_MASK] case=%d origin=%s samples=%lld target=%d authority=0\n",
                test_case,mask_missing ? (protected_case ? "SYNTHETIC_ZERO" : "ABSENT") : "EXISTING",
                static_cast<long long>(ccg->masks.size()),protected_case ? 1 : 0);
    std::fflush(stdout);
    ccg->dirty.coords=true;
    ss->needs_flush_to_id=true;
    bool preserved=false;
    /* D4D6G0: protected case 2 enters the actual editor geometry-Undo
     * boundary instead of invoking flush directly. The guard must refuse
     * before push_begin_ex/geometry_push. No synthetic Undo step. */
    const bool undo_probe=test_case==2;
    UndoStack *stack=undo_probe ? ED_undo_stack_get() : nullptr;
    struct UndoWitness {
      const UndoStep *step;
      bool skip, applied, memfile, reuse;
      size_t bytes;
    };
    std::vector<UndoWitness> undo_before;
    const UndoStep *undo_active=stack ? stack->step_active : nullptr;
    const UndoStep *undo_memfile=stack ? stack->step_active_memfile : nullptr;
    const UndoStep *undo_init=stack ? stack->step_init : nullptr;
    const int undo_group=stack ? stack->group_level : 0;
    if (stack) for (const UndoStep &step:stack->steps)
      undo_before.push_back({&step,step.skip,step.is_applied,step.use_memfile_step,
                             step.use_old_bmain_data,step.data_size});
    const bool ok=undo_probe ? undo::push_multires_mesh_begin(C,"RC2 refused geometry Undo") :
                               multires_flush_sculpt_updates(ob,&preserved);
    bool undo_same=true;
    if (undo_probe) {
      undo_same=ED_undo_stack_get()==stack;
      if (undo_same && stack) {
        undo_same=stack->step_active==undo_active && stack->step_active_memfile==undo_memfile &&
                  stack->step_init==undo_init && stack->group_level==undo_group;
        size_t index=0;
        for (const UndoStep &step:stack->steps) {
          if (index>=undo_before.size()) {undo_same=false;break;}
          const auto &old=undo_before[index++];
          undo_same &= old.step==&step && old.skip==step.skip && old.applied==step.is_applied &&
                       old.memfile==step.use_memfile_step && old.reuse==step.use_old_bmain_data &&
                       old.bytes==step.data_size;
        }
        undo_same &= index==undo_before.size();
      }
    }
    const bool same_view=ob->runtime->sculpt_session==ss && ss->subdiv_ccg==ccg &&
        ss->multires_ccg_view_valid() && ss->multires_owner.epoch()==owner &&
        ss->multires_owner.view()==view && bke::object::pbvh_get(*ob)==pbvh;
    const bool pending=same_view && ccg->dirty.coords && ss->needs_flush_to_id &&
                       !ccg->dirty.masks && !ccg->dirty.hidden;
    const bool same_master=same_view && ob->data==original_data &&
        sculpt_multires_layer_modifier(*ob)==mmd && capture(true) &&
        mesh.runtime->multires_master_writes.observed_tokens()==observations;
    uint64_t live_diff=0;
    if (same_view && ccg->positions.size()==count) {
      for (int64_t i=0;i<count;++i)
        live_diff+=std::memcmp(&ccg->positions[i][0],&target[i][0],sizeof(float)*3)!=0;
    }
    else live_diff=uint64_t(count);
    const bool same_masks=same_view && size_t(ccg->masks.size())==target_masks.size() &&
        (target_masks.empty() || std::memcmp(ccg->masks.data(),target_masks.data(),
                                             target_masks.size()*sizeof(float))==0);
    std::printf("[RC2_Q09_PENDING_MASK_END] case=%d same=%d authority=0\n",
                test_case,int(same_masks));
    if (undo_probe) {
      std::printf("[STABLE01_RC2_UNDO_BEGIN_REFUSAL] result=%s stack=%s entries=%llu "
                  "pending=%d master_stores=0 authority=0\n",
                  !ok && undo_same && pending ? "REFUSED" : "FAIL",
                  stack ? "UNCHANGED" : "ABSENT",
                  static_cast<unsigned long long>(undo_before.size()),int(pending));
    }
    const bool pass=!ok && !preserved && pending && same_master && !live_diff && same_masks && undo_same;
    std::printf("[RC2_Q09_PENDING_END] case=%d result=%s flush_ok=%d pending=%d same_view=%d "
                "master_diff=%d live_diff=%llu authority=0\n",test_case,pass?"OBSERVED":"FAIL",
                int(ok),int(pending),int(same_view),int(!same_master),
                static_cast<unsigned long long>(live_diff));
    std::fflush(stdout);
    return pass?OPERATOR_FINISHED:OPERATOR_CANCELLED;
  }
  catch (...) {
    return fail("allocation_or_exception");
  }
}

static void SCULPT_OT_multires_rc2_pending_probe(wmOperatorType *ot)
{
  ot->name="RC2 Corrected Pending Probe";
  ot->idname="SCULPT_OT_multires_rc2_pending_probe";
  ot->description="Destructive background test only: pending corrected CCG, no save or Undo";
  ot->poll=q09_pending_probe_poll;
  ot->exec=q09_pending_probe_exec;
  ot->flag=0;
  RNA_def_int(ot->srna,"test_case",0,0,7,"Test Case",
              "0 Axis, 1 Low, 2 protected, 3 seam, 4 two seams, 5 protected seam alias, 6 positive two-owner Low, 7 negative two-owner Low",0,7);
}

/* Disposable clean view lifecycle test. Unlike the pending probe this
 * performs a real native graph rebuild, without mutating any master. */
static bool q09_clean_rebuild_poll(bContext *C)
{
  const char *phase=std::getenv("BSE_RC2_IO_PHASE");
  const char *enable=std::getenv("BSE_RC2_CLEAN_REBUILD");
  Object *ob=CTX_data_active_object(C);
  return G.background && phase && enable && std::strcmp(enable,"1")==0 &&
         (std::strcmp(phase,"q09_reopen")==0 || std::strcmp(phase,"q09_import_reopen")==0) &&
         ob && ob->type==OB_MESH && ob->mode==OB_MODE_SCULPT &&
         std::strcmp(ob->id.name+2,"RC2_RESIDUAL_IO_SOURCE")==0;
}

static wmOperatorStatus q09_clean_rebuild_exec(bContext *C, wmOperator *op)
{
  if (!q09_clean_rebuild_poll(C)) return OPERATOR_CANCELLED;
  Depsgraph *depsgraph=CTX_data_ensure_evaluated_depsgraph(C);
  Main *bmain=CTX_data_main(C);
  Object *ob=CTX_data_active_object(C);
  if (!depsgraph || !bmain || !ob || !multires_rc2_clean_rebuild_probe(*ob,*depsgraph,*bmain)) {
    BKE_report(op->reports,RPT_ERROR,"RC2 clean rebuild diagnostic refused");
    return OPERATOR_CANCELLED;
  }
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_rc2_clean_rebuild_probe(wmOperatorType *ot)
{
  ot->name="RC2 Clean Rebuild Probe";
  ot->idname="SCULPT_OT_multires_rc2_clean_rebuild_probe";
  ot->description="Disposable corrected clean CCG and PBVH rebuild; no save or live writer";
  ot->poll=q09_clean_rebuild_poll;
  ot->exec=q09_clean_rebuild_exec;
  ot->flag=0;
}

static bool q09_original_rehearsal_poll(bContext *C)
{
  const char *v=std::getenv("BSE_RC2_ORIGINAL_REHEARSAL");
  return v && std::strcmp(v,"1")==0 && q09_pending_probe_poll(C);
}

static wmOperatorStatus q09_original_rehearsal_exec(bContext *C, wmOperator *op)
{
  Object *ob=CTX_data_active_object(C);
  const bool publish=RNA_boolean_get(op->ptr,"publish");
  Depsgraph *depsgraph=publish?CTX_data_depsgraph_pointer(C):nullptr;
  Main *bmain=publish?CTX_data_main(C):nullptr;
  if (!q09_original_rehearsal_poll(C) || !ob || (publish && (!depsgraph || !bmain)) ||
      !multires_rc2_original_rehearsal(*ob,depsgraph,bmain)) {
    BKE_report(op->reports,RPT_ERROR,"RC2 original exchange rehearsal refused");
    return OPERATOR_CANCELLED;
  }
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_rc2_original_rehearsal(wmOperatorType *ot)
{
  ot->name="RC2 Original Exchange Rehearsal";
  ot->idname="SCULPT_OT_multires_rc2_original_rehearsal";
  ot->description="Disposable background exchange; optional isolated commit and verified rebuild";
  ot->poll=q09_original_rehearsal_poll;
  ot->exec=q09_original_rehearsal_exec;
  ot->flag=0;
  RNA_def_boolean(ot->srna,"publish",false,"Publish","Disposable committed fixture only");
}

static bool q09_channels_poll(bContext *C)
{
  const char *enable=std::getenv("BSE_RC2_CHANNELS");
  return G.background && enable && std::strcmp(enable,"1")==0 && CTX_data_active_object(C);
}

static wmOperatorStatus q09_channels_exec(bContext *C, wmOperator *op)
{
  Object *ob=CTX_data_active_object(C);
  if (!q09_channels_poll(C) || !ob ||
      !multires_rc2_channels_probe(*ob,RNA_boolean_get(op->ptr,"seed"))) {
    BKE_report(op->reports,RPT_ERROR,"RC2 materialized companion fixture refused");
    return OPERATOR_CANCELLED;
  }
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_rc2_channels_probe(wmOperatorType *ot)
{
  ot->name="RC2 Materialized Companion Probe";
  ot->idname="SCULPT_OT_multires_rc2_channels_probe";
  ot->description="Disposable background seed and pointer-free persistent channel snapshot";
  ot->poll=q09_channels_poll;
  ot->exec=q09_channels_exec;
  ot->flag=0;
  RNA_def_boolean(ot->srna,"seed",false,"Seed","Seed before corrected master exists");
}

/* Named color selection is a storage transaction, not a geometry rebuild. */
static bool sculpt_multires_polypaint_attribute_poll(bContext *C)
{
  const Object *object = CTX_data_active_object(C);
  return object && object->type == OB_MESH &&
         ELEM(object->mode, OB_MODE_OBJECT, OB_MODE_SCULPT) &&
         BKE_modifiers_findby_type(object, eModifierType_Multires);
}

static wmOperatorStatus sculpt_multires_polypaint_attribute_exec(bContext *C, wmOperator *op)
{
  const char *enabled = BLI_getenv("BLENDER_SCULPT_POLYPAINT_MULTI_ATTRIBUTE");
  if (!enabled || enabled[0] != '1' || enabled[1] != '\0') {
    BKE_report(op->reports, RPT_ERROR, "Enable the multi-attribute Polypaint launch profile");
    return OPERATOR_CANCELLED;
  }
  Object *object = CTX_data_active_object(C);
  Mesh &mesh = *id_cast<Mesh *>(object->data);
  SculptSession *session = object->runtime->sculpt_session;
  if (object->id.lib || mesh.id.lib || mesh.id.us != 1 ||
      !(U.uiflag & USER_GLOBALUNDO) || U.undosteps <= 0 ||
      multires_publication_recovery_required(*object) ||
      (session && (session->cache || session->filter_cache || session->expand_cache))) {
    BKE_report(op->reports, RPT_ERROR, "Finish the stroke and use local single-user mesh data with Global Undo");
    return OPERATOR_CANCELLED;
  }
  MultiresModifierData *mmd = nullptr;
  for (ModifierData &md : object->modifiers) {
    if (md.type == eModifierType_Multires) {
      if (mmd) {
        BKE_report(op->reports, RPT_ERROR, "Select an object with one Multires modifier");
        return OPERATOR_CANCELLED;
      }
      mmd = reinterpret_cast<MultiresModifierData *>(&md);
    }
  }
  char name[68], new_name[68];
  RNA_string_get(op->ptr, "name", name);
  RNA_string_get(op->ptr, "new_name", new_name);
  const int action = RNA_enum_get(op->ptr, "action");
  const auto attributes = mesh.attributes();
  const auto meta = attributes.lookup_meta_data(name);
  bool retained = STREQ(mmd->sculpt_color_attribute, name) && name[0];
  for (const MultiresColorAttribute &item : mmd->sculpt_color_attributes) {
    retained |= name[0] && STREQ(item.name, name);
  }
  /* REMOVE may also address an orphaned named master after the native mesh
   * attribute minus button was used. CLEAR is an explicit complete reset. */
  if (action != 4 && (!name[0] ||
      (action == 1 ? attributes.contains(name) :
       !(bke::mesh::is_color_attribute(meta) || (action == 2 && !meta && retained))) ||
      (meta && !ELEM(meta->domain, bke::AttrDomain::Point, bke::AttrDomain::Corner)) ||
      (action == 3 && (!new_name[0] || attributes.contains(new_name))))) {
    BKE_report(op->reports, RPT_ERROR, "Choose a valid unique Color Attribute or retained Paint master name");
    return OPERATOR_CANCELLED;
  }
  /* A removed external attribute may still own painted data. Do not reuse its
   * name silently: restore it first, or remove its master through these controls. */
  if (action == 1 && retained) {
    BKE_report(op->reports, RPT_ERROR, "A retained Paint master already owns this name; remove that master before reusing it");
    return OPERATOR_CANCELLED;
  }
  UndoStack *stack = ED_undo_stack_get();
  if (!stack || stack->step_init || stack->group_level != 0 ||
      !ED_undo_is_memfile_compatible(C)) {
    BKE_report(op->reports, RPT_ERROR, "Finish the current Undo transaction first");
    return OPERATOR_CANCELLED;
  }
  const UndoStep *previous = stack->step_active;
  ED_undo_push(C, "Before Polypaint Attribute Operation");
  if (!stack->step_active || stack->step_active == previous ||
      stack->step_active->type != BKE_UNDOSYS_TYPE_MEMFILE) {
    BKE_report(op->reports, RPT_ERROR, "Paint attribute checkpoint failed; no data changed");
    return OPERATOR_CANCELLED;
  }
  /* Activation can move retained storage. Record once before any retained
   * or base attribute changes, including attempts that later refuse. */
  mesh.runtime->multires_master_writes.before_color_write();
  /* Bind old one-master files BEFORE changing the mesh's active attribute. */
  if (action != 4 && !mmd->sculpt_color_attribute[0] && mesh.active_color_attribute &&
      mesh.active_color_attribute[0]) {
    if (!bke::multires_layers::polypaint_attribute_activate(*mmd, mesh.active_color_attribute)) {
      return OPERATOR_CANCELLED;
    }
  }
  auto writable = mesh.attributes_for_write();
  std::vector<std::string> cleared_names;
  if (action == 4) {
    writable.foreach_attribute([&](const bke::AttributeIter &attribute) {
      if (bke::mesh::is_color_attribute(writable.lookup_meta_data(attribute.name)) &&
          ELEM(attribute.domain, bke::AttrDomain::Point, bke::AttrDomain::Corner)) {
        cleared_names.push_back(std::string(attribute.name));
      }
    });
    /* Color attributes are optional user data. Structural changes run outside
     * stroke/cache/filter transactions and have a native Memfile checkpoint. */
    for (const std::string &entry : cleared_names) {
      if (!writable.remove(entry)) { return OPERATOR_CANCELLED; }
    }
    if (mmd->sculpt_color_attribute[0]) {
      cleared_names.emplace_back(mmd->sculpt_color_attribute);
    }
    for (const MultiresColorAttribute &entry : mmd->sculpt_color_attributes) {
      cleared_names.emplace_back(entry.name);
    }
    bke::multires_layers::polypaint_attributes_clear(*mmd);
    BKE_id_attributes_active_color_set(&mesh.id, "");
    BKE_id_attributes_default_color_set(&mesh.id, "");
  }
  if (action == 1) {
    if (!writable.add(name, bke::AttrDomain::Corner, bke::AttrType::ColorFloat,
                      bke::AttributeInitDefaultValue())) {
      return OPERATOR_CANCELLED;
    }
    auto colors = writable.lookup_for_write_span<ColorGeometry4f>(name);
    colors.span.fill(ColorGeometry4f(1.0f, 1.0f, 1.0f, 1.0f));
    colors.finish();
  }
  if (ELEM(action, 0, 1)) {
    if (!bke::multires_layers::polypaint_attribute_activate(*mmd, name)) {
      if (action == 1) {
        writable.remove(name);
      }
      BKE_report(op->reports, RPT_ERROR, "Paint master selection failed");
      return OPERATOR_CANCELLED;
    }
    BKE_id_attributes_active_color_set(&mesh.id, name);
    if (!mesh.default_color_attribute || !mesh.default_color_attribute[0]) {
      BKE_id_attributes_default_color_set(&mesh.id, name);
    }
  }
  else if (action == 2) {
    const bool was_active = mesh.active_color_attribute && STREQ(mesh.active_color_attribute, name);
    const bool was_default = mesh.default_color_attribute && STREQ(mesh.default_color_attribute, name);
    if (meta && !writable.remove(name)) {
      return OPERATOR_CANCELLED;
    }
    bke::multires_layers::polypaint_attribute_remove(*mmd, name);
    std::string replacement;
    writable.foreach_attribute([&](const bke::AttributeIter &attribute) {
      if (replacement.empty() && bke::mesh::is_color_attribute(
          writable.lookup_meta_data(attribute.name)) &&
          ELEM(attribute.domain, bke::AttrDomain::Point, bke::AttrDomain::Corner)) {
        replacement = std::string(attribute.name);
      }
    });
    if (was_active) {
      BKE_id_attributes_active_color_set(&mesh.id, replacement.c_str());
      if (!replacement.empty()) {
        bke::multires_layers::polypaint_attribute_activate(*mmd, replacement.c_str());
      }
    }
    if (was_default) {
      BKE_id_attributes_default_color_set(&mesh.id, replacement.c_str());
    }
  }
  else if (action == 3) {
    const bool was_active = mesh.active_color_attribute && STREQ(mesh.active_color_attribute, name);
    const bool was_default = mesh.default_color_attribute && STREQ(mesh.default_color_attribute, name);
    /* Check the archive namespace before renaming the base mesh entry. */
    MultiresModifierData collision{};
    if (mmd->sculpt_color_attribute[0] &&
        bke::multires_layers::polypaint_attribute_view(*mmd, new_name, collision)) {
      BKE_report(op->reports, RPT_ERROR, "A retained Paint master already owns the new name");
      return OPERATOR_CANCELLED;
    }
    if (!writable.rename(name, new_name)) {
      return OPERATOR_CANCELLED;
    }
    if (!bke::multires_layers::polypaint_attribute_rename(*mmd, name, new_name)) {
      writable.rename(new_name, name);
      return OPERATOR_CANCELLED;
    }
    if (was_active) BKE_id_attributes_active_color_set(&mesh.id, new_name);
    if (was_default) BKE_id_attributes_default_color_set(&mesh.id, new_name);
  }
  else if (action == 5) {
    if (!meta || meta->data_type != bke::AttrType::ColorFloat) {
      BKE_report(op->reports, RPT_ERROR, "Fill requires a float Color Attribute");
      return OPERATOR_CANCELLED;
    }
    float fill_rgb[3];
    RNA_float_get_array(op->ptr, "fill_color", fill_rgb);
    const float3 primary(fill_rgb);
    const ColorGeometry4f fill(primary.x, primary.y, primary.z, 1.0f);
    auto colors = writable.lookup_for_write_span<ColorGeometry4f>(name);
    if (!colors || colors.span.size() != mesh.corners_num) {
      BKE_report(op->reports, RPT_ERROR, "Fill requires a corner-domain float Color Attribute");
      return OPERATOR_CANCELLED;
    }
    if (!bke::multires_layers::polypaint_attribute_activate(*mmd, name)) {
      BKE_report(op->reports, RPT_ERROR, "Paint master selection failed");
      return OPERATOR_CANCELLED;
    }
    const int level = mmd->sculpt_color_level > 0 ? mmd->sculpt_color_level :
                                                   std::max(1, int(mmd->totlvl));
    if (!bke::multires_layers::polypaint_ensure(*mmd, level, mesh.corners_num)) {
      BKE_report(op->reports, RPT_ERROR, "Unable to create the Paint master");
      return OPERATOR_CANCELLED;
    }
    const int side = bke::subdiv::grid_size_from_level(level);
    const int area = side * side;
    std::atomic_bool failed = false;
    threading::parallel_for(IndexRange(mesh.corners_num), 32, [&](const IndexRange range) {
      for (const int corner : range) {
        float (*grid)[4] = bke::multires_layers::polypaint_grid_ensure_master(*mmd, corner);
        if (!grid) {
          failed.store(true, std::memory_order_relaxed);
          continue;
        }
        for (int i = 0; i < area; i++) {
          grid[i][0] = primary.x;
          grid[i][1] = primary.y;
          grid[i][2] = primary.z;
          grid[i][3] = 1.0f;
        }
      }
    });
    if (failed.load(std::memory_order_relaxed)) {
      BKE_report(op->reports, RPT_ERROR, "Invalid Paint master grid; use Undo to restore the checkpoint");
      return OPERATOR_CANCELLED;
    }
    colors.span.fill(fill);
    colors.finish();
    BKE_id_attributes_active_color_set(&mesh.id, name);
    if (!mesh.default_color_attribute || !mesh.default_color_attribute[0]) {
      BKE_id_attributes_default_color_set(&mesh.id, name);
    }
  }
  /* Selection only refreshes named GPU buffers. Structural attribute changes
   * also invalidate evaluated mesh attributes through the dependency graph. */
  if (session) {
    if (bke::pbvh::Tree *pbvh = bke::object::pbvh_get(*object)) {
      IndexMaskMemory memory;
      const IndexMask nodes = bke::pbvh::all_leaf_nodes(*pbvh, memory);
      if (name[0]) pbvh->tag_attribute_changed(nodes, name);
      if (new_name[0]) pbvh->tag_attribute_changed(nodes, new_name);
      for (const std::string &entry : cleared_names) {
        pbvh->tag_attribute_changed(nodes, entry);
      }
    }
  }
  DEG_id_tag_update(&mesh.id, action == 0 ? ID_RECALC_SYNC_TO_EVAL : ID_RECALC_GEOMETRY);
  DEG_id_tag_update(&object->id, action == 0 ? ID_RECALC_SYNC_TO_EVAL : ID_RECALC_GEOMETRY);
  WM_main_add_notifier(NC_GEOM | ND_DATA, &mesh);
  WM_main_add_notifier(NC_OBJECT | ND_MODIFIER, object);
  /* FILL creates or replaces a potentially sparse high-resolution payload.
   * Keep both sides of the memfile transaction so Redo can restore the dense
   * master instead of only recovering the base Color Attribute. */
  if (action == 5) {
    ED_undo_push(C, "Polypaint Fill");
  }
  std::printf("[POLYPAINT_ATTRIBUTE] action=%d name=%s master=%s level=%d archived=%d\n",
              action, name, mmd->sculpt_color_attribute, mmd->sculpt_color_level,
              mmd->sculpt_color_attributes.count());
  std::fflush(stdout);
  return OPERATOR_FINISHED;
}

namespace color {
bool remove_attribute_full_v04(bContext *C,wmOperator *op,const char *name)
{
  PointerRNA properties = WM_operator_properties_create("SCULPT_OT_multires_polypaint_attribute");
  RNA_enum_set(&properties,"action",2);RNA_string_set(&properties,"name",name);
  wmOperator transaction{};
  transaction.ptr=&properties;transaction.reports=op->reports;
  transaction.type=WM_operatortype_find("SCULPT_OT_multires_polypaint_attribute",false);
  const wmOperatorStatus status=sculpt_multires_polypaint_attribute_exec(C,&transaction);
  WM_operator_properties_free(&properties);
  return status==OPERATOR_FINISHED;
}
}
static void SCULPT_OT_multires_polypaint_attribute(wmOperatorType *ot)
{
  static const EnumPropertyItem actions[] = {
      {0, "SELECT", 0, "Select", "Paint on this attribute"},
      {1, "ADD", 0, "Add", "Create a white float corner Color Attribute"},
      {2, "REMOVE", 0, "Remove", "Remove the attribute and its Paint master"},
      {3, "RENAME", 0, "Rename", "Rename the attribute and its Paint master together"},
      {4, "CLEAR", 0, "Clear All Colors", "Remove every Color Attribute and all active, inactive and orphaned Multires Paint masters; supports Undo"},
      {5, "FILL", 0, "Fill", "Fill the active float Color Attribute and its Multires Paint master with the primary brush color"},
      {0, nullptr, 0, nullptr, nullptr},
  };
  ot->name = "Multires Polypaint Attribute";
  ot->idname = "SCULPT_OT_multires_polypaint_attribute";
  ot->description = "Manage independent Multires Color Attributes with Undo";
  ot->exec = sculpt_multires_polypaint_attribute_exec;
  ot->poll = sculpt_multires_polypaint_attribute_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  RNA_def_enum(ot->srna, "action", actions, 0, "Action", "Color Attribute operation");
  RNA_def_string(ot->srna, "name", nullptr, 68, "Attribute", "Color Attribute name");
  RNA_def_string(ot->srna, "new_name", nullptr, 68, "New Name", "New unique name");
  RNA_def_float_color(ot->srna,
                      "fill_color",
                      3,
                      nullptr,
                      0.0f,
                      1.0f,
                      "Fill Color",
                      "Color written to the complete active Paint master",
                      0.0f,
                      1.0f);
}

static bool sculpt_multires_merge_visible_to_base_poll(bContext *C)
{
  const Object *object = CTX_data_active_object(C);
  return object && object->type == OB_MESH && object->mode == OB_MODE_OBJECT &&
         BKE_modifiers_findby_type(object, eModifierType_Multires);
}

static wmOperatorStatus sculpt_multires_merge_visible_to_base_exec(bContext *C, wmOperator *op)
{
  const char *enabled = BLI_getenv("BLENDER_SCULPT_LAYER_BAKE_BASE");
  if (!enabled || enabled[0] != '1' || enabled[1] != '\0') {
    BKE_report(op->reports, RPT_ERROR, "Enable the experimental visible-layer bake launch profile first");
    return OPERATOR_CANCELLED;
  }
  Object *object = CTX_data_active_object(C);
  if (!object || object->type != OB_MESH || object->mode != OB_MODE_OBJECT) {
    BKE_report(op->reports, RPT_ERROR, "Switch to Object Mode before baking; pending Sculpt must commit in its original frame");
    return OPERATOR_CANCELLED;
  }
  /* MERGE_EMPTY_ACTION_V2 */
  const auto merge_action_has_content = [](const bAction *dna_action) {
    if (!dna_action) {
      return false;
    }
    const animrig::Action &action = dna_action->wrap();
    for (const animrig::Slot *slot : action.slots()) {
      for (const FCurve *fcu :
           animrig::fcurves_for_action_slot(action, slot->handle))
      {
        if (fcu->totvert > 0 || !fcu->modifiers.is_empty() || fcu->driver) {
          return true;
        }
      }
    }
    return false;
  };
  const AnimData *merge_adt = object->adt;
  const bool merge_has_animation = merge_adt &&
      (merge_action_has_content(merge_adt->action) ||
       merge_adt->tmpact != nullptr ||
       !merge_adt->nla_tracks.is_empty() ||
       !merge_adt->drivers.is_empty() ||
       !merge_adt->overrides.is_empty() ||
       merge_adt->act_track != nullptr ||
       merge_adt->actstrip != nullptr);
  if (object->id.lib || merge_has_animation || object->runtime->sculpt_session ||
      !(U.uiflag & USER_GLOBALUNDO) || U.undosteps <= 0)
  {
    BKE_report(op->reports, RPT_ERROR,
               "Bake requires a local object without animation/drivers, no Sculpt session, and Global Undo enabled");
    return OPERATOR_CANCELLED;
  }
  MultiresModifierData *mmd = nullptr;
  for (ModifierData &md : object->modifiers) {
    if (md.type == eModifierType_Multires) {
      if (mmd) {
        BKE_report(op->reports, RPT_ERROR, "Bake requires one Multires modifier");
        return OPERATOR_CANCELLED;
      }
      mmd = reinterpret_cast<MultiresModifierData *>(&md);
    }
  }
  if (!mmd || mmd->sculpt_displacement_enabled || mmd->sculpt_shrinkwrap_enabled) {
    BKE_report(op->reports, RPT_ERROR, "Disable live displacement and shrinkwrap before baking visible layers");
    return OPERATOR_CANCELLED;
  }
  const bool remove_layers = RNA_boolean_get(op->ptr, "remove_layers");
  Mesh &mesh = *id_cast<Mesh *>(object->data);
  if (const char *error = bke::multires_layers::merge_visible_to_base(
          *mmd, mesh, remove_layers, true))
  {
    BKE_report(op->reports, RPT_ERROR, error);
    return OPERATOR_CANCELLED;
  }
  UndoStack *stack = ED_undo_stack_get();
  if (stack && (stack->step_init || stack->group_level != 0)) {
    BKE_report(op->reports, RPT_ERROR, "Finish the active Undo transaction before baking");
    return OPERATOR_CANCELLED;
  }
  const UndoStep *previous = stack ? stack->step_active : nullptr;
  /* The last visible scene state may be a Sculpt Position step. Capture the
   * already committed Object Mode base AND layer list before removing entries.
   * The operator's normal global Undo push captures the post-bake state. */
  ED_undo_push(C, "Before Bake Visible Sculpt Layers");
  stack = ED_undo_stack_get();
  if (!stack || stack->step_init || !stack->step_active || stack->step_active == previous ||
      stack->step_active->type != BKE_UNDOSYS_TYPE_MEMFILE)
  {
    BKE_report(op->reports, RPT_ERROR, "Pre-bake Undo checkpoint failed; no layer baked");
    return OPERATOR_CANCELLED;
  }
  if (const char *error = bke::multires_layers::merge_visible_to_base(*mmd, mesh, remove_layers)) {
    BKE_report(op->reports, RPT_ERROR, error);
    return OPERATOR_CANCELLED;
  }
  DEG_id_tag_update(&mesh.id, ID_RECALC_GEOMETRY);
  DEG_id_tag_update(&object->id, ID_RECALC_GEOMETRY);
  WM_main_add_notifier(NC_OBJECT | ND_MODIFIER, object);
  std::printf("[LAYER_BAKE_BASE] visible_only=1 remove=%d sculpt=%d top=%d retained_layers=%d\n",
              int(remove_layers), mmd->sculptlvl, mmd->totlvl, mmd->sculpt_layers.count());
  std::fflush(stdout);
  /* Undo already captured the original Action assignment before baking. */
  if (object->adt && !merge_has_animation) {
    BKE_animdata_free(&object->id, true);
    DEG_relations_tag_update(CTX_data_main(C));
    WM_main_add_notifier(NC_ANIMATION | ND_ANIMCHAN, object);
  }
  BKE_report(op->reports, RPT_INFO, "Visible layers baked into native Multires; hidden layers retained");
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_merge_visible_to_base(wmOperatorType *ot)
{
  ot->name = "Bake Visible Sculpt Layers into Base";
  ot->idname = "SCULPT_OT_multires_merge_visible_to_base";
  ot->description = "Bake visible contributions at full resolution into native Multires and remove or empty their layers";
  ot->poll = sculpt_multires_merge_visible_to_base_poll;
  ot->exec = sculpt_multires_merge_visible_to_base_exec;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  RNA_def_boolean(ot->srna, "remove_layers", true, "Remove Baked Layers",
                  "Remove baked visible layers; otherwise retain empty layer slots with zero contribution");
}

static bool sculpt_multires_layer_commit(Object &ob,
                                        wmOperator &op,
                                        bool *r_local_surface_preserved = nullptr)
{
  const bool trace = []() {
    const char *value = BLI_getenv("BLENDER_LAYER_RESP_TRACE");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();

  const double total_start = trace ? BLI_time_now_seconds() : 0.0;
  const bool ok = bke::multires_layers::commit(ob, r_local_surface_preserved);
  const double total_ms = trace ? (BLI_time_now_seconds() - total_start) * 1000.0 : 0.0;

  if (trace) {
    std::printf("[LAYER_COMMIT_OP] ok=%d total=%.3fms\n", ok ? 1 : 0, total_ms);
  }

  if (!ok) {
    BKE_report(op.reports,
               RPT_ERROR,
               "Layer was not recorded; pending sculpt data retained. Restore the sculpt "
               "level used for the strokes, visible active layer and non-zero strength before retrying");
    return false;
  }
  return true;
}

static bool sculpt_multires_layer_commit_if_pending(Object &ob, wmOperator &op)
{
  /* Clean/no-view paths still require recovery, active-tool and witness
   * admission. The kernel flush has a cheap no-dirty-data path; do not
   * inspect a potentially stale CCG or skip admission in the editor. */
  return sculpt_multires_layer_commit(ob, op);
}

struct SculptLayerVisibilityState {
  MultiresSculptLayer *layer;
  bool visible;
};

static std::vector<SculptLayerVisibilityState> sculpt_layer_visibility_snapshot(
    MultiresModifierData &mmd)
{
  std::vector<SculptLayerVisibilityState> state;
  state.reserve(mmd.sculpt_layers.count());
  for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
    state.push_back({&layer, (layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0});
  }
  return state;
}

static bool sculpt_layer_visibility_changed(const std::vector<SculptLayerVisibilityState> &before)
{
  for (const SculptLayerVisibilityState &state : before) {
    if (((state.layer->flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0) != state.visible) {
      return true;
    }
  }
  return false;
}

static void sculpt_layer_metadata_notify(bContext *C, Object &ob)
{
  /* Pure organization is consumed from the original modifier by the layer
   * panel and operators. Additive order, names, group membership and collapsed
   * state do not change evaluated geometry. Avoid copying every stored layer
   * to the evaluated ID; visibility-changing callers take the geometry path in
   * sculpt_layer_group_finish() instead. */
  WM_event_add_notifier(C, NC_OBJECT | ND_DRAW, &ob);
  WM_event_add_notifier(C, NC_SPACE | ND_SPACE_PROPERTIES, nullptr);
}

/* Observation only: do not ensure PBVH, initialize Undo or change ownership. */
static void sculpt_layer_metadata_undo_audit(bContext *C,
                                            Object &ob,
                                            const char *phase,
                                            const UndoStack *stack)
{
  const char *flag = std::getenv("BLENDER_SCULPT_METADATA_UNDO_AUDIT_V01");
  if (!flag || std::strcmp(flag, "1") != 0) {
    return;
  }
  const bool runtime = ob.runtime != nullptr;
  const bool session = runtime && ob.runtime->sculpt_session != nullptr;
  const bool pbvh = session && bke::object::pbvh_get(ob) != nullptr;
  const UndoStep *init = stack ? stack->step_init : nullptr;
  const UndoStep *active = stack ? stack->step_active : nullptr;
  std::printf("[METADATA_UNDO_IDENTITY] phase=%s init=%p init_name=%s init_type=%s "
              "active=%p active_name=%s active_type=%s object=%p mesh=%p\n",
              phase,
              static_cast<const void *>(init),
              init ? init->name : "",
              init && init->type ? init->type->name : "",
              static_cast<const void *>(active),
              active ? active->name : "",
              active && active->type ? active->type->name : "",
              static_cast<const void *>(&ob),
              static_cast<const void *>(ob.data));
  std::printf("[METADATA_UNDO_AUDIT] phase=%s stack=%p step_init=%p active=%p "
              "scene=%d runtime=%d session=%d pbvh=%d background=%d\n",
              phase,
              static_cast<const void *>(stack),
              static_cast<const void *>(stack ? stack->step_init : nullptr),
              static_cast<const void *>(stack ? stack->step_active : nullptr),
              int(CTX_data_scene(C) != nullptr),
              int(runtime),
              int(session),
              int(pbvh),
              int(G.background));
  std::fflush(stdout);
}

class SculptLayerMetadataUndoScope {
 private:
  Object &ob_;
  bContext *context_;
  wmOperator *op_;
  UndoStack *stack_ = nullptr;
  UndoStep *candidate_ = nullptr;
  bool captured_ = false;
  bool allowed_ = false;

 public:
  SculptLayerMetadataUndoScope(bContext *C, Object &ob, MultiresModifierData &mmd, wmOperator *op) : ob_(ob), context_(C), op_(op)
  {
    /* ED_undo_stack_get may return null in a background process until an
     * explicit ed.undo_push. Do not pass a null stack by reference to the
     * first-stroke anchor, and never close an Undo step that was not opened.
     * Metadata-only script operations follow Blender's background no-stack
     * convention. Operations requiring an owned snapshot check captured(). */
    UndoStack *stack = ED_undo_stack_get();
    sculpt_layer_metadata_undo_audit(C, ob_, "ENTRY", stack);
    if (!stack && G.background) {
      allowed_ = true;
      std::printf("[LAYER_METADATA_UNDO_SCOPE] mode=BACKGROUND_NO_STACK\n");
      std::fflush(stdout);
      return;
    }
    const Scene *scene = CTX_data_scene(C);
    if (!stack || stack->step_init || !scene || !ob.runtime ||
        !ob.runtime->sculpt_session || !bke::object::pbvh_get(ob)) {
      BKE_report(op->reports, RPT_ERROR, "Sculpt layer metadata Undo context is unavailable");
      return;
    }
    if (!undo::push_layer_metadata_begin(ob_, mmd, op)) {
      BKE_report(op->reports, RPT_ERROR, "Could not capture Sculpt Layer metadata Undo");
      return;
    }
    sculpt_layer_metadata_undo_audit(C, ob_, "AFTER_BEGIN", ED_undo_stack_get());
    stack_ = stack;
    candidate_ = stack->step_init;
    captured_ = candidate_ && candidate_->type == BKE_UNDOSYS_TYPE_SCULPT;
    allowed_ = captured_;
  }

  bool allowed() const { return allowed_; }
  bool captured() const { return captured_; }

  SculptLayerMetadataUndoScope(const SculptLayerMetadataUndoScope &) = delete;
  SculptLayerMetadataUndoScope &operator=(const SculptLayerMetadataUndoScope &) = delete;

  bool cancel()
  {
    if (!captured_ || ED_undo_stack_get() != stack_) {
      return false;
    }
    if (!BKE_undosys_step_cancel_pending(stack_, candidate_, BKE_UNDOSYS_TYPE_SCULPT)) {
      return false;
    }
    captured_ = false;
    return true;
  }

  bool confirm()
  {
    if (!captured_) return allowed_ && !candidate_;
    if (ED_undo_stack_get() != stack_ || stack_->step_init != candidate_) return false;
    sculpt_layer_metadata_undo_audit(context_, ob_, "BEFORE_END", stack_);
    bool published = false;
    const bool ok = undo::push_end_ex(ob_, true, &published);
    if (ok && published) {
      op_->flag |= OP_BSE_SCULPT_METADATA_COMMITTED;
    }
    if (!ok) {
      cancel();
    }
    captured_ = false;
    sculpt_layer_metadata_undo_audit(context_, ob_, "AFTER_END", ED_undo_stack_get());
    return ok;
  }

  ~SculptLayerMetadataUndoScope()
  {
    cancel();
  }
};

static void sculpt_layer_group_finish(bContext *C,
                                      Object &ob,
                                      const std::vector<SculptLayerVisibilityState> &before)
{
  if (!sculpt_layer_visibility_changed(before)) {
    sculpt_layer_metadata_notify(C, ob);
    return;
  }
  multires_force_sculpt_rebuild(&ob);
  DEG_id_tag_update(&ob.id, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, &ob);
}

static wmOperatorStatus sculpt_multires_layer_commit_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (!ob) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (!mmd || !bke::multires_layers::active(*mmd)) return OPERATOR_CANCELLED;
  const SculptSession *ss_before = ob->runtime->sculpt_session;
  const bool had_pending_coords = ss_before && ss_before->subdiv_ccg &&
                                  ss_before->subdiv_ccg->dirty.coords;
  /* B5a: capture channel flags before commit can replace the CCG.
   * Observation only; no new retained-view permission. */
  const bool had_pending_masks = ss_before && ss_before->subdiv_ccg &&
                                 ss_before->subdiv_ccg->dirty.masks;
  const bool had_pending_hidden = ss_before && ss_before->subdiv_ccg &&
                                  ss_before->subdiv_ccg->dirty.hidden;
  /* UNIFY03: shared receipt-domain observations, not a publication
   * receipt. A native write attempt must not be interpreted as a committed
   * and consumed master revision. */
  using bke::multires_journal::protected_payload_count;
  std::array<uint64_t,protected_payload_count> observed_before{};
  const bool receipt_probe=bke::multires_owner::master_generation_probe_enabled();
  const Mesh *receipt_mesh=receipt_probe?id_cast<Mesh *>(ob->data):nullptr;
  if (receipt_mesh) observed_before=receipt_mesh->runtime->multires_master_writes.observed_tokens();
  bool local_surface_preserved = false;
  if (!sculpt_multires_layer_commit(*ob, *op, &local_surface_preserved)) {
    return OPERATOR_CANCELLED;
  }

  if (receipt_mesh) {
    using namespace bke::multires_journal;
    const Mesh *now=id_cast<Mesh *>(ob->data);
    const auto delta=observed_payload_delta(observed_before,
        now==receipt_mesh?now->runtime->multires_master_writes.observed_tokens():
                          std::array<uint64_t,protected_payload_count>{});
    /* No complete writer/input coverage or consumption witness here. */
    const uint32_t copy_shadow=selective_copy_shadow(EvaluatedPayloadProof{},false);
    std::printf("[STABLE01_UNIFY03_RECEIPT] changed=%u unknown=%u copy_shadow=%u "
                "receipt_issued=0 authority=0\n",unsigned(delta.changed),
                unsigned(delta.unknown),unsigned(copy_shadow));
  }

  /* COMMIT_KEEP_CCG_V1: explicit Commit can be metadata-only after a certified
   * local layer publication. Keep the current CCG/PBVH and synchronize the
   * persistent modifier data, as empty Add Layer already does. This does not
   * cancel geometry updates that other operations have already requested. */
  const char *keep_env = BLI_getenv("BLENDER_SCULPT_COMMIT_KEEP_CCG");
  /* Default on after the local-publication and empty-BMesh-flush paths were
   * validated together. Set to 0 to restore the legacy geometry rebuild. */
  const bool opt_in = !keep_env || keep_env[0] == '\0' || keep_env[0] != '0';
  const SculptSession *ss = ob->runtime->sculpt_session;
  const bool surface_unchanged = !had_pending_coords || local_surface_preserved;
  bool keep_ccg = opt_in && surface_unchanged && ss && ss->subdiv_ccg &&
                  ss->multires_modifier == mmd &&
                  !mmd->sculpt_displacement_enabled && !mmd->sculpt_shrinkwrap_enabled;
  /* Later enabled modifiers may require their own geometry evaluation. */
  if (keep_ccg) {
    for (ModifierData *md = mmd->modifier.next; md; md = md->next) {
      if (BKE_modifier_is_enabled(CTX_data_scene(C), md, eModifierMode_Realtime)) {
        keep_ccg = false;
        break;
      }
    }
  }
  const char *trace_env = BLI_getenv("BLENDER_LAYER_RESP_TRACE");
  const bool trace = trace_env && trace_env[0] && trace_env[0] != '0';
  const double request_start = trace ? BLI_time_now_seconds() : 0.0;
  /* The local commit has already published persistent layer data and the live
   * CCG/PBVH is the committed surface. Tagging SYNC_TO_EVAL here makes the
   * depsgraph rebuild every one of the object's grids during the following
   * Undo push (34 million samples on large meshes). Defer that synchronization
   * until an operation that actually changes/recreates evaluated geometry:
   * level, layer controls, modifiers, Undo/Redo and file reload all tag it.
   * Set BLENDER_SCULPT_COMMIT_DEFER_SYNC=0 for the previous behavior. */
  const char *defer_env = BLI_getenv("BLENDER_SCULPT_COMMIT_DEFER_SYNC");
  const bool defer_sync = (!had_pending_coords || keep_ccg) &&
                          (!defer_env || defer_env[0] == '\0' || defer_env[0] != '0');
  if (!defer_sync) {
    DEG_id_tag_update(&ob->id, keep_ccg ? ID_RECALC_SYNC_TO_EVAL : ID_RECALC_GEOMETRY);
  }
  if (trace) {
    std::printf("[LAYER_COMMIT_REFRESH] request=%s opt_in=%d pending=%d local_surface_preserved=%d "
                "tag=%.3fms\n",
                !had_pending_coords ? "NO_PENDING" :
                (defer_sync ? "DEFERRED" : (keep_ccg ? "SYNC_ONLY" : "GEOMETRY")),
                int(opt_in),
                int(had_pending_coords),
                int(local_surface_preserved),
                (BLI_time_now_seconds() - request_start) * 1000.0);
    std::printf("[STABLE01_B5_REFRESH] coords=%d masks=%d hidden=%d keep_ccg=%d "
                "defer_sync=%d geometry_tag=%d sync_tag=%d authority=0\n",
                int(had_pending_coords), int(had_pending_masks), int(had_pending_hidden),
                int(keep_ccg), int(defer_sync), int(!defer_sync && !keep_ccg),
                int(!defer_sync && keep_ccg));
    std::fflush(stdout);
  }
  /* ND_MODIFIER schedules a complete Multires evaluation even without a
   * depsgraph geometry tag. The local commit has no visible surface change;
   * later layer/level operations issue their own notifier and rebuild. */
  if (!defer_sync) {
    WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, ob);
  }
  BKE_report(op->reports,
             RPT_INFO,
             bke::multires_layers::base_has_visible_layers(*mmd) ?
                 "Layer recorded in memory. Save the .blend to keep it on disk" :
                 "Native Multires base recorded. Hidden layer deltas preserved");
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_commit(wmOperatorType *ot)
{
  ot->name = "Commit Pending Layer Changes";
  ot->idname = "SCULPT_OT_multires_layer_commit";
  ot->description = "Record pending strokes in the active layer without merging; save the blend file separately";
  ot->exec = sculpt_multires_layer_commit_exec;
  ot->poll = sculpt_mode_poll;
  /* Commit changes storage ownership from pending CCG coordinates to the
   * active persistent layer without changing the visible surface. Sculpt
   * strokes already own their native Undo steps; pushing another global
   * operator Undo here serializes the complete multi-gigabyte object and can
   * take tens of seconds. Ctrl-Z therefore continues with the last stroke,
   * which is also the user-visible action. */
  ot->flag = OPTYPE_REGISTER;
}

static wmOperatorStatus sculpt_multires_layer_snapshot_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (!ob) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (!mmd) return OPERATOR_CANCELLED;
  MultiresSculptLayer *source = bke::multires_layers::active(*mmd);
  if (!source || !sculpt_multires_layer_commit_if_pending(*ob, *op)) {
    return OPERATOR_CANCELLED;
  }
  const int original_index = mmd->sculpt_layer_active;
  MultiresSculptLayer *snapshot = bke::multires_layers::duplicate(*mmd, *source);
  BLI_snprintf(snapshot->name, sizeof(snapshot->name), "%.48s - copy", source->name);
  bke::multires_layers::set_visible(*snapshot, false);
  bke::multires_layers::set_active(*mmd, original_index);
  multires_force_sculpt_rebuild(ob);
  DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, ob);
  BKE_report(op->reports, RPT_INFO, "Hidden additive copy created (not a restore point). Save the .blend to keep it on disk");
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_snapshot(wmOperatorType *ot)
{
  ot->name = "Create Hidden Layer Copy";
  ot->idname = "SCULPT_OT_multires_layer_snapshot";
  ot->description = "Record strokes and create a hidden copy of the active layer without changing the visible shape or recording target";
  ot->exec = sculpt_multires_layer_snapshot_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

static wmOperatorStatus sculpt_multires_base_capture_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (!ob) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  Mesh *mesh = BKE_mesh_from_object(ob);
  if (!mmd || !mesh || mmd->sculpt_layers.is_empty()) return OPERATOR_CANCELLED;
  if (!sculpt_multires_layer_commit(*ob, *op)) return OPERATOR_CANCELLED;
  if (!bke::multires_layers::bake_visible_to_base(*mmd, *mesh)) {
    BKE_report(op->reports, RPT_ERROR, "Cannot bake: no visible layers, shared or linked data, shape keys, external or invalid grids, or HR cage edits needing frame rebasing");
    return OPERATOR_CANCELLED;
  }
  multires_force_sculpt_rebuild(ob);
  DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, ob);
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_base_capture(wmOperatorType *ot)
{
  ot->name = "Bake Visible Layers into Base";
  ot->idname = "SCULPT_OT_multires_base_capture";
  ot->description = "Bake visible contributions into the base and clear only their offsets; retain hidden layers. Shared mesh data is rejected";
  ot->exec = sculpt_multires_base_capture_exec;
  ot->invoke = WM_operator_confirm;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

static wmOperatorStatus sculpt_multires_texture_displacement_bake_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (!ob) {
    return OPERATOR_CANCELLED;
  }
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (!mmd || !bke::multires_layers::active(*mmd)) {
    BKE_report(op->reports, RPT_ERROR, "An active Multires Sculpt Layer is required");
    return OPERATOR_CANCELLED;
  }
  if (!sculpt_multires_layer_commit(*ob, *op)) {
    return OPERATOR_CANCELLED;
  }

  const bool respect_mask = RNA_boolean_get(op->ptr, "respect_mask");
  const bool disable_live = RNA_boolean_get(op->ptr, "disable_live");
  bool used_mask = false;
  Depsgraph *depsgraph = CTX_data_ensure_evaluated_depsgraph(C);
  if (!bke::multires_layers::bake_texture_displacement_to_active(
          depsgraph, *ob, respect_mask, used_mask))
  {
    BKE_report(op->reports, RPT_ERROR,
               "Texture displacement could not be baked into the active Sculpt Layer");
    return OPERATOR_CANCELLED;
  }

  if (disable_live) {
    mmd->sculpt_displacement_enabled = 0;
  }

  multires_force_sculpt_rebuild(ob);
  DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, ob);
  BKE_report(op->reports, RPT_INFO, "Texture displacement baked into the active Sculpt Layer");
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_texture_displacement_bake(wmOperatorType *ot)
{
  ot->name = "Bake Texture Displacement to Active Sculpt Layer";
  ot->idname = "SCULPT_OT_multires_texture_displacement_bake";
  ot->description =
      "Convert the procedural Multires texture displacement into tangent-space deltas in the "
      "active Sculpt Layer";
  ot->exec = sculpt_multires_texture_displacement_bake_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_boolean(ot->srna,
                  "respect_mask",
                  true,
                  "Respect Sculpt Mask",
                  "Bake only the unmasked fraction of the texture displacement");
  RNA_def_boolean(ot->srna,
                  "disable_live",
                  true,
                  "Disable Live Displacement",
                  "Disable procedural displacement after baking; masked portions are excluded "
                  "from the layer");
}

static wmOperatorStatus sculpt_multires_shrinkwrap_bake_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (!ob) {
    return OPERATOR_CANCELLED;
  }
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (!mmd || !bke::multires_layers::active(*mmd)) {
    BKE_report(op->reports, RPT_ERROR, "An active Multires Sculpt Layer is required");
    return OPERATOR_CANCELLED;
  }
  if (!sculpt_multires_layer_commit(*ob, *op)) {
    return OPERATOR_CANCELLED;
  }
  const bool respect_mask = RNA_boolean_get(op->ptr, "respect_mask");
  bool used_mask = false;
  Depsgraph *depsgraph = CTX_data_ensure_evaluated_depsgraph(C);
  if (!bke::multires_layers::bake_shrinkwrap_to_active(depsgraph, *ob, respect_mask, used_mask)) {
    BKE_report(op->reports, RPT_ERROR, "Shrinkwrap could not be baked to the active Sculpt Layer");
    return OPERATOR_CANCELLED;
  }
  /* The baked layer already contains the chosen masked contribution. Keeping the live
   * projection active would apply it again to the unmasked region. */
  mmd->sculpt_shrinkwrap_enabled = 0;
  multires_force_sculpt_rebuild(ob);
  DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, ob);
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_shrinkwrap_bake(wmOperatorType *ot)
{
  ot->name = "Bake Shrinkwrap to Active Sculpt Layer";
  ot->idname = "SCULPT_OT_multires_shrinkwrap_bake";
  ot->description = "Store the configured Multires Shrinkwrap projection in the active layer, including at level zero";
  ot->exec = sculpt_multires_shrinkwrap_bake_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  RNA_def_boolean(ot->srna,
                  "respect_mask",
                  true,
                  "Respect Sculpt Mask",
                  "Bake only the unmasked contribution and disable live projection");
}

static wmOperatorStatus sculpt_multires_layer_add_exec(bContext *C, wmOperator *op)
{
  const bool trace = []() {
    const char *value = BLI_getenv("BLENDER_LAYER_RESP_TRACE");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  const double total_start = trace ? BLI_time_now_seconds() : 0.0;

  double commit_ms = 0.0;
  double mesh_ms = 0.0;
  double compatible_ms = 0.0;
  double add_ms = 0.0;
  double vertex_ids_ms = 0.0;
  double l0_ms = 0.0;
  double corner_ids_ms = 0.0;
  double rebuild_ms = 0.0;
  double depsgraph_ms = 0.0;

  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) {
    return OPERATOR_CANCELLED;
  }
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr) {
    return OPERATOR_CANCELLED;
  }

  double stage_start = trace ? BLI_time_now_seconds() : 0.0;
  const bool commit_ok = sculpt_multires_layer_commit_if_pending(*ob, *op);
  if (trace) {
    commit_ms = (BLI_time_now_seconds() - stage_start) * 1000.0;
  }
  if (!commit_ok) {
    return OPERATOR_CANCELLED;
  }

  char name[64];
  BLI_snprintf(name, sizeof(name), "Layer %d", mmd->sculpt_layers.count() + 1);

  stage_start = trace ? BLI_time_now_seconds() : 0.0;
  Mesh *mesh = BKE_mesh_from_object(ob);
  if (trace) {
    mesh_ms = (BLI_time_now_seconds() - stage_start) * 1000.0;
  }

  bool compatible = false;
  if (mesh) {
    stage_start = trace ? BLI_time_now_seconds() : 0.0;
    compatible = bke::multires_layers::compatible(*mmd, *mesh);
    if (trace) {
      compatible_ms = (BLI_time_now_seconds() - stage_start) * 1000.0;
    }
  }

  bool add_ok = false;
  if (mesh && compatible) {
    stage_start = trace ? BLI_time_now_seconds() : 0.0;
    add_ok = bke::multires_layers::add(*mmd, name, mmd->totlvl, mesh->corners_num);
    if (trace) {
      add_ms = (BLI_time_now_seconds() - stage_start) * 1000.0;
    }
  }

  if (!mesh || !compatible || !add_ok) {
    BKE_report(op->reports, RPT_ERROR, "Cannot add layer: incompatible Multires grids");
    return OPERATOR_CANCELLED;
  }

  stage_start = trace ? BLI_time_now_seconds() : 0.0;
  bke::multires_layers::base_ensure_vertex_ids(*mesh);
  if (trace) {
    vertex_ids_ms = (BLI_time_now_seconds() - stage_start) * 1000.0;
  }

  if (mmd->sculptlvl == 0) {
    stage_start = trace ? BLI_time_now_seconds() : 0.0;
    bke::multires_layers::base_deltas_ensure(
        *bke::multires_layers::active(*mmd), mesh->verts_num);
    mmd->sculpt_layer_recording = 1;
    if (trace) {
      l0_ms = (BLI_time_now_seconds() - stage_start) * 1000.0;
    }
  }

  if (mmd->totlvl > 0) {
    stage_start = trace ? BLI_time_now_seconds() : 0.0;
    bke::multires_layers::ensure_corner_ids(*mmd, *mesh);
    if (trace) {
      corner_ids_ms = (BLI_time_now_seconds() - stage_start) * 1000.0;
    }
  }

  /* LAYER_ADD_METADATA_FAST_V2
   * Adding a brand-new empty additive layer is geometry-neutral. The live CCG
   * already represents the correct visible surface, and destroying the PBVH
   * here only forces an expensive lazy rebuild whose cost scales with Multires
   * resolution. Keep the SculptSession/PBVH alive and only synchronize the
   * modifier metadata to the evaluated object.
   *
   * Set BLENDER_LAYER_ADD_FORCE_REBUILD=1 to restore the old behavior for A/B
   * testing or as a conservative fallback while validating this path. */
  bool force_rebuild = false;
  if (const char *value = BLI_getenv("BLENDER_LAYER_ADD_FORCE_REBUILD")) {
    force_rebuild = value[0] != '\0' && value[0] != '0';
  }

  if (force_rebuild) {
    stage_start = trace ? BLI_time_now_seconds() : 0.0;
    multires_force_sculpt_rebuild(ob);
    if (trace) {
      rebuild_ms = (BLI_time_now_seconds() - stage_start) * 1000.0;
    }
  }

  stage_start = trace ? BLI_time_now_seconds() : 0.0;
  DEG_id_tag_update(
      &ob->id, force_rebuild ? ID_RECALC_GEOMETRY : ID_RECALC_SYNC_TO_EVAL);
  if (trace) {
    depsgraph_ms = (BLI_time_now_seconds() - stage_start) * 1000.0;
  }

  /* Layer-list/active-layer UI changed even though geometry did not. Avoid the
   * ND_MODIFIER notifier, which schedules a complete Multires evaluation. */
  if (force_rebuild) {
    WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, ob);
  }
  else {
    WM_event_add_notifier(C, NC_OBJECT | ND_DRAW, ob);
    WM_event_add_notifier(C, NC_SPACE | ND_SPACE_PROPERTIES, nullptr);
  }

  if (trace) {
    const double total_ms = (BLI_time_now_seconds() - total_start) * 1000.0;
    std::printf(
        "[LAYER_ADD] mode=%s level=%d total_level=%d verts=%d corners=%d layers=%d "
        "commit=%.3fms mesh=%.3fms compatible=%.3fms add=%.3fms "
        "vertex_ids=%.3fms l0=%.3fms corner_ids=%.3fms rebuild=%.3fms "
        "depsgraph=%.3fms total=%.3fms\n",
        force_rebuild ? "FULL_REBUILD" : "METADATA_ONLY",
        int(mmd->sculptlvl),
        int(mmd->totlvl),
        mesh->verts_num,
        mesh->corners_num,
        mmd->sculpt_layers.count(),
        commit_ms,
        mesh_ms,
        compatible_ms,
        add_ms,
        vertex_ids_ms,
        l0_ms,
        corner_ids_ms,
        rebuild_ms,
        depsgraph_ms,
        total_ms);
  }

  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_add(wmOperatorType *ot)
{
  ot->name = "Add Sculpt Layer";
  ot->idname = "SCULPT_OT_multires_layer_add";
  ot->description = "Add an empty persistent sculpt layer to the Multires modifier";
  ot->exec = sculpt_multires_layer_add_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}


/* LAYER_DELETE_FAST_V1
 *
 * Delete has three paths:
 *  - metadata-only when the layer has no visible contribution;
 *  - partial CCG re-evaluation when only sparse high-resolution grids contribute;
 *  - full rebuild when the coarse cage (L0), shrinkwrap, or runtime state makes
 *    an in-place update unsafe.
 */

static bool sculpt_multires_layer_has_base_contribution(const MultiresSculptLayer &layer)
{
  if (layer.base_deltas == nullptr || layer.base_verts_num <= 0) {
    return false;
  }
  for (int i = 0; i < layer.base_verts_num; i++) {
    const float *d = layer.base_deltas[i];
    if (d[0] != 0.0f || d[1] != 0.0f || d[2] != 0.0f) {
      return true;
    }
  }
  return false;
}

static BitVector<> sculpt_multires_layer_dirty_faces(const Mesh &mesh,
                                                     const MultiresSculptLayer &layer)
{
  BitVector<> dirty(mesh.faces_num, false);
  if (layer.disps == nullptr || layer.grids_num != mesh.corners_num) {
    return dirty;
  }

  const OffsetIndices faces = mesh.faces();
  for (const int face : faces.index_range()) {
    for (const int corner : faces[face]) {
      if (layer.disps[corner].disps != nullptr) {
        dirty[face].set();
        break;
      }
    }
  }

  /* Boundary stitching and normal averaging can touch a direct neighbor.
   * Expand one vertex-adjacent ring so the partial refresh and PBVH tagging
   * conservatively cover those seams as well. */
  const GroupedSpan<int> vert_to_face = mesh.vert_to_face_map();
  const Span<int> corner_verts = mesh.corner_verts();
  BitVector<> expanded(mesh.faces_num, false);
  for (const int face : faces.index_range()) {
    if (!dirty[face]) {
      continue;
    }
    expanded[face].set();
    for (const int corner : faces[face]) {
      const int vert = corner_verts[corner];
      for (const int neighbor : vert_to_face[vert]) {
        expanded[neighbor].set();
      }
    }
  }
  return expanded;
}

static int sculpt_multires_count_bits(const BitVector<> &bits)
{
  int count = 0;
  for (const int i : bits.index_range()) {
    if (bits[i]) {
      count++;
    }
  }
  return count;
}

static bool sculpt_multires_layer_delete_refresh_partial(Object &ob,
                                                         MultiresModifierData &mmd,
                                                         Mesh &mesh,
                                                         const BitVector<> &dirty_faces)
{
  if (ob.runtime == nullptr || ob.runtime->sculpt_session == nullptr ||
      dirty_faces.is_empty())
  {
    return false;
  }

  SculptSession &ss = *ob.runtime->sculpt_session;
  SubdivCCG *ccg = ss.subdiv_ccg;
  if (ccg == nullptr || ccg->subdiv == nullptr || ss.pbvh == nullptr ||
      ccg->grids_num != mesh.corners_num || ccg->level != mmd.sculptlvl)
  {
    return false;
  }

  bke::subdiv::Subdiv *subdiv = ccg->subdiv;
  bke::subdiv::displacement_attach_from_multires(
      subdiv, &mesh, &mmd, multires_texture_mapping_matrix(mmd, ob));

  IndexMaskMemory face_memory;
  const IndexMask face_mask = IndexMask::from_predicate(
      IndexRange(mesh.faces_num),
      face_memory,
      [&](const int face) { return dirty_faces[face]; },
      exec_mode::grain_size(64));

  if (!BKE_subdiv_ccg_evaluate_faces_existing(*ccg, *subdiv, face_mask, nullptr)) {
    return false;
  }

  BitVector<> dirty_grids(ccg->grids_num, false);
  const OffsetIndices faces = mesh.faces();
  for (const int face : faces.index_range()) {
    if (!dirty_faces[face]) {
      continue;
    }
    for (const int grid : faces[face]) {
      if (grid >= 0 && grid < ccg->grids_num) {
        dirty_grids[grid].set();
      }
    }
  }

  bke::pbvh::Tree &pbvh = *ss.pbvh;
  const Span<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
  IndexMaskMemory node_memory;
  const IndexMask changed_nodes = IndexMask::from_predicate(
      nodes.index_range(),
      node_memory,
      [&](const int node_i) {
        for (const int grid : nodes[node_i].grids()) {
          if (grid >= 0 && grid < dirty_grids.size() && dirty_grids[grid]) {
            return true;
          }
        }
        return false;
      },
      exec_mode::grain_size(1));

  if (changed_nodes.is_empty()) {
    return false;
  }

  pbvh.tag_positions_changed(changed_nodes);
  pbvh.update_bounds_grids(ccg->positions, ccg->grid_area);
  pbvh.flush_bounds_to_parents();
  pbvh.clear_changes();
  ccg->dirty.coords = false;
  return true;
}


static wmOperatorStatus sculpt_multires_layer_delete_exec(bContext *C, wmOperator *op)
{
  const bool trace = []() {
    const char *value = BLI_getenv("BLENDER_LAYER_RESP_TRACE");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  const double total_start = trace ? BLI_time_now_seconds() : 0.0;

  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) {
    return OPERATOR_CANCELLED;
  }
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr) {
    return OPERATOR_CANCELLED;
  }
  MultiresSculptLayer *layer = bke::multires_layers::active(*mmd);
  if (layer == nullptr) {
    return OPERATOR_CANCELLED;
  }

  double t = trace ? BLI_time_now_seconds() : 0.0;
  if (!sculpt_multires_layer_commit_if_pending(*ob, *op)) {
    return OPERATOR_CANCELLED;
  }
  const double commit_ms = trace ? (BLI_time_now_seconds() - t) * 1000.0 : 0.0;

  Mesh *mesh = BKE_mesh_from_object(ob);
  if (mesh == nullptr) {
    return OPERATOR_CANCELLED;
  }

  t = trace ? BLI_time_now_seconds() : 0.0;

  const bool effective = bke::multires_layers::is_effective(*layer);
  const bool has_base = effective && sculpt_multires_layer_has_base_contribution(*layer);
  BitVector<> dirty_faces = effective ? sculpt_multires_layer_dirty_faces(*mesh, *layer) :
                                       BitVector<>(mesh->faces_num, false);
  const int dirty_face_count = sculpt_multires_count_bits(dirty_faces);
  const bool has_highres = effective && dirty_face_count > 0;

  bool force_rebuild = false;
  if (const char *value = BLI_getenv("BLENDER_LAYER_DELETE_FORCE_REBUILD")) {
    force_rebuild = value[0] != '\0' && value[0] != '0';
  }

  enum class DeleteMode {
    MetadataOnly,
    PartialCCG,
    FullRebuild,
  };

  DeleteMode mode = DeleteMode::MetadataOnly;
  if (force_rebuild || has_base || mmd->sculpt_shrinkwrap_enabled) {
    mode = DeleteMode::FullRebuild;
  }
  else if (has_highres) {
    mode = DeleteMode::PartialCCG;
  }

  const double classify_ms = trace ? (BLI_time_now_seconds() - t) * 1000.0 : 0.0;

  t = trace ? BLI_time_now_seconds() : 0.0;
  /* Admit the known full-rebuild route before destroying the layer.
   * Partial reevaluation still needs its own independent transaction. */
  if (mode == DeleteMode::FullRebuild && !multires_force_sculpt_rebuild(ob)) {
    BKE_report(op->reports, RPT_ERROR, "Cannot safely retire the Sculpt Layer view");
    return OPERATOR_CANCELLED;
  }
  mesh->runtime->multires_master_writes.before_layer_payload_write();
  bke::multires_layers::remove(*mmd, *layer);
  const double remove_ms = trace ? (BLI_time_now_seconds() - t) * 1000.0 : 0.0;

  double refresh_ms = 0.0;
  bool partial_ok = false;

  if (mode == DeleteMode::PartialCCG) {
    t = trace ? BLI_time_now_seconds() : 0.0;
    partial_ok = sculpt_multires_layer_delete_refresh_partial(*ob, *mmd, *mesh, dirty_faces);
    refresh_ms = trace ? (BLI_time_now_seconds() - t) * 1000.0 : 0.0;
    if (!partial_ok) {
      mode = DeleteMode::FullRebuild;
    }
  }

  if (mode == DeleteMode::FullRebuild) {
    t = trace ? BLI_time_now_seconds() : 0.0;

    /* Never flush the old CCG after remove(): it can still contain the deleted
     * contribution. Discard PBVH/CCG directly and let depsgraph rebuild from
     * the true base plus the remaining layer stack. */
    if (ob->runtime->sculpt_session) {
      BKE_sculptsession_free_pbvh(*ob);
    }

    refresh_ms += trace ? (BLI_time_now_seconds() - t) * 1000.0 : 0.0;
  }

  t = trace ? BLI_time_now_seconds() : 0.0;
  DEG_id_tag_update(&ob->id,
                    mode == DeleteMode::FullRebuild ? ID_RECALC_GEOMETRY :
                                                      ID_RECALC_SYNC_TO_EVAL);
  WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, ob);
  const double depsgraph_ms = trace ? (BLI_time_now_seconds() - t) * 1000.0 : 0.0;

  if (trace) {
    const char *mode_name = mode == DeleteMode::MetadataOnly ? "METADATA_ONLY" :
                            mode == DeleteMode::PartialCCG ? "PARTIAL_CCG" :
                                                           "FULL_REBUILD";
    const double total_ms = (BLI_time_now_seconds() - total_start) * 1000.0;
    std::printf(
        "[LAYER_DELETE] mode=%s effective=%d base=%d highres=%d faces=%d/%d "
        "commit=%.3fms classify=%.3fms remove=%.3fms refresh=%.3fms "
        "depsgraph=%.3fms total=%.3fms\n",
        mode_name,
        effective ? 1 : 0,
        has_base ? 1 : 0,
        has_highres ? 1 : 0,
        dirty_face_count,
        mesh->faces_num,
        commit_ms,
        classify_ms,
        remove_ms,
        refresh_ms,
        depsgraph_ms,
        total_ms);
  }

  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_delete(wmOperatorType *ot)
{
  ot->name = "Delete Sculpt Layer";
  ot->idname = "SCULPT_OT_multires_layer_delete";
  ot->description = "Delete the active persistent sculpt layer";
  ot->exec = sculpt_multires_layer_delete_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}


static wmOperatorStatus sculpt_multires_detail_symmetrize_exec(bContext *C, wmOperator *op)
{
  op->flag &= ~OP_BSE_SYMMETRY_COMMITTED;
  const char *preview = std::getenv("BLENDER_SCULPT_SYMMETRY_REFERENCE_V01");
  if (!preview || preview[0] != '1' || preview[1] != '\0') return OPERATOR_CANCELLED;
  Object *ob = CTX_data_active_object(C);
  if (!ob || !sculpt_multires_layer_modifier(*ob)) return OPERATOR_CANCELLED;
  const SculptSession *session = ob->runtime->sculpt_session;
  if (!session || session->cache || session->filter_cache || session->expand_cache || session->bm) {
    BKE_report(op->reports, RPT_ERROR, "Finish the stroke/filter before symmetrizing Multires");
    return OPERATOR_CANCELLED;
  }
  int multires_count=0;
  for (const ModifierData &md : ob->modifiers) multires_count += md.type == eModifierType_Multires;
  if (multires_count != 1) return OPERATOR_CANCELLED;
  const MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (!mmd || mmd->totlvl < 1 || mmd->sculptlvl != mmd->totlvl ||
      (mmd->flags & eMultiresModifierFlag_UseSculptBaseMesh)) {
    BKE_report(op->reports, RPT_ERROR, "Preview: use the highest Sculpt level and disable Sculpt Base Mesh");
    return OPERATOR_CANCELLED;
  }
  /* Reject invalid operator inputs before preparing Undo or publishing a
   * pending layer stroke. The BKE transfer remains the final authority. */
  float3 origin, normal;
  RNA_float_get_array(op->ptr, "plane_origin", origin);
  RNA_float_get_array(op->ptr, "plane_normal", normal);
  const float distance = RNA_float_get(op->ptr, "distance");
  for (int axis = 0; axis < 3; axis++) {
    if (!std::isfinite(origin[axis]) || !std::isfinite(normal[axis])) {
      BKE_report(op->reports, RPT_ERROR, "Multires symmetry plane must be finite");
      return OPERATOR_CANCELLED;
    }
  }
  const float normal_length = math::length(normal);
  if (!std::isfinite(normal_length) || std::abs(normal_length - 1.0f) > 1e-4f ||
      !std::isfinite(distance) || distance <= 0.0f)
  {
    BKE_report(op->reports, RPT_ERROR, "Invalid Multires symmetry normal or distance");
    return OPERATOR_CANCELLED;
  }
  if (bke::multires_layers::correction_stage_present(*mmd)) {
    /* Optional native witness (private or disposable reversible original).
     * Always cancel before Undo or pending flush; no permanent publication. */
    const char *probe = std::getenv("BLENDER_MULTIRES_SYMMETRY_CORRECTION_PREFLIGHT");
    if (probe && std::strcmp(probe, "1") == 0) {
      std::string error;
      const Mesh *mesh = id_cast<const Mesh *>(ob->data);
      const char *exchange=std::getenv("BLENDER_MULTIRES_SYMMETRY_CORRECTION_EXCHANGE");
      const bool publish_fixture=G.background && exchange &&
          std::strcmp(exchange,"ORIGINAL_PUBLISH")==0;
      const bool rehearse=publish_fixture || (exchange && (std::strcmp(exchange,"1")==0 ||
                                      std::strcmp(exchange,"ORIGINAL_RESTORE")==0));
      const float sign=RNA_boolean_get(op->ptr,"positive_source") ? 1.0f : -1.0f;
      const bool respect_mask=RNA_boolean_get(op->ptr,"respect_mask");
      const bool base_surface=RNA_boolean_get(op->ptr,"base_surface");
      const char *undo_env=std::getenv("BSE_SYM01_UNDO_FIXTURE");
      const bool undo_fixture=publish_fixture && undo_env && std::strcmp(undo_env,"1")==0;
      const auto encode_terminal=[&]() {
        const char *fault=std::getenv("BSE_SYM01_UNDO_LATE_FAULT");
        return ED_memfile_symmetry_commit(C,fault && std::strcmp(fault,"1")==0);
      };
      const MultiresSymmetryUndoTerminal terminal(encode_terminal);
      const bool valid=mesh && (rehearse ?
          (!base_surface && multires_symmetry_private_exchange_probe(
              *ob,*mmd,origin,normal,distance,sign,respect_mask,error,
              publish_fixture ? CTX_data_depsgraph_pointer(C) : nullptr,
              publish_fixture ? CTX_data_main(C) : nullptr,
              undo_fixture ? &terminal : nullptr)) :
          bke::multires_layers::symmetry_correction_preflight(
              *ob,*mesh,*mmd,origin,normal,distance,sign,respect_mask,base_surface,error));
      if (publish_fixture && valid) {
        if (undo_fixture) op->flag |= OP_BSE_SYMMETRY_COMMITTED;
        return OPERATOR_FINISHED;
      }
      if (!valid) {
        BKE_report(op->reports, RPT_ERROR,
                   error.empty() ? "Correction symmetry preflight failed" : error.c_str());
        return OPERATOR_CANCELLED;
      }
    }
    BKE_report(op->reports, RPT_ERROR,
               "Symmetry cannot yet transfer corrected Axis/Low layers; no changes applied");
    return OPERATOR_CANCELLED;
  }
  std::string error;
  /* This experimental route cannot roll back a separately published
   * pending stroke if symmetry later refuses. Require a clean view before
   * Undo pairing rather than implicitly changing the user's master. */
  const bool base_surface = RNA_boolean_get(op->ptr, "base_surface");
  if (!multires_symmetry_legacy_ready(*ob, *mmd, base_surface, error)) {
    BKE_report(op->reports, RPT_ERROR, error.c_str());
    return OPERATOR_CANCELLED;
  }
  /* Pairing can invoke the actual MemFile encoder. Do not retain a
   * dereferenceable assumption about the old active owner across that call.
   * If a native step requires a companion, a refused encode is not a
   * valid baseline for this topology/payload-changing operation. */
  const Mesh *original_mesh = id_cast<const Mesh *>(ob->data);
  const ID *original_mesh_id = ob->data;
  const auto object_uid = ob->id.session_uid;
  const auto mesh_uid = original_mesh->id.session_uid;
  const auto modifier_uid = mmd->modifier.persistent_uid;
  if (UndoStack *stack = ED_undo_stack_get()) {
    const UndoStep *active = stack->step_active;
    const bool needs_pair = active && active->type == BKE_UNDOSYS_TYPE_SCULPT &&
                            !active->skip && !active->use_memfile_step;
    if (needs_pair && !BKE_undosys_sculpt_step_pair_memfile(stack, C)) {
      BKE_report(op->reports, RPT_ERROR, "Multires symmetry: native Undo baseline refused");
      return OPERATOR_CANCELLED;
    }
    Object *live = CTX_data_active_object(C);
    if (!live || live != ob || live->id.session_uid != object_uid ||
        live->type != OB_MESH || live->data != original_mesh_id ||
        id_cast<const Mesh *>(live->data)->id.session_uid != mesh_uid ||
        ED_undo_stack_get() != stack)
    {
      BKE_report(op->reports, RPT_ERROR, "Multires symmetry: owner changed during Undo preparation");
      return OPERATOR_CANCELLED;
    }
    const MultiresModifierData *live_mmd = sculpt_multires_layer_modifier(*live);
    if (!live_mmd || live_mmd != mmd || live_mmd->modifier.persistent_uid != modifier_uid ||
        !multires_symmetry_legacy_ready(*live, *live_mmd, base_surface, error))
    {
      BKE_report(op->reports, RPT_ERROR,
                 error.empty() ? "Multires symmetry: modifier changed during Undo preparation" : error.c_str());
      return OPERATOR_CANCELLED;
    }
    ob = live;
    mmd = live_mmd;
    ED_undosys_stack_memfile_id_changed_tag(stack, &ob->id);
    ED_undosys_stack_memfile_id_changed_tag(stack, ob->data);
  }
  if (!multires_symmetry_legacy_transfer(*ob,*mmd,origin,normal,distance,
        RNA_boolean_get(op->ptr, "positive_source") ? 1.0f : -1.0f,
        RNA_boolean_get(op->ptr, "respect_mask"),
        base_surface,error)) {
    BKE_report(op->reports, RPT_ERROR, error.c_str());
    return OPERATOR_CANCELLED;
  }
  DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, ob);
  return OPERATOR_FINISHED;
}

/* Disposable, bounded, read-only snapshot of the actual Dyntopo authority.
 * Do not use the original/evaluated Mesh or reindex/mutate the BMesh. */
static bool sym01_dyntopo_snapshot_poll(bContext *C)
{
  const char *enabled=std::getenv("BSE_SYM01_DYNTOPO_SNAPSHOT");
  Object *ob=CTX_data_active_object(C);
  return G.background && enabled && std::strcmp(enabled,"1")==0 && ob &&
         std::strcmp(ob->id.name+2,"SYM01_DIAGNOSTIC")==0 &&
         (ob->mode & OB_MODE_SCULPT) && ob->runtime->sculpt_session &&
         ob->runtime->sculpt_session->bm;
}

static wmOperatorStatus sym01_dyntopo_snapshot_exec(bContext *C,wmOperator *op)
{
  if (!sym01_dyntopo_snapshot_poll(C)) return OPERATOR_CANCELLED;
  const SculptSession &ss=*CTX_data_active_object(C)->runtime->sculpt_session;
  if (ss.cache || ss.filter_cache || ss.expand_cache) return OPERATOR_CANCELLED;
  BMesh *bm=ss.bm;
  if (bm->totvert<=0 || bm->totvert>4096 || bm->totedge<=0 ||
      bm->totedge>16384 || bm->totface<=0 || bm->totface>8192) return OPERATOR_CANCELLED;
  const int mask=CustomData_get_offset_named(&bm->vdata,CD_PROP_FLOAT,".sculpt_mask");
  if (mask<0) return OPERATOR_CANCELLED;
  char path[1024];
  RNA_string_get(op->ptr,"filepath",path);
  if (!path[0] || BLI_exists(path)) return OPERATOR_CANCELLED;
  std::unordered_map<const BMVert *,int> indices;
  indices.reserve(bm->totvert);
  BMIter iter;
  BMVert *v;
  BM_ITER_MESH(v,&iter,bm,BM_VERTS_OF_MESH) {
    if (!std::isfinite(v->co[0]) || !std::isfinite(v->co[1]) ||
        !std::isfinite(v->co[2]) || !std::isfinite(BM_ELEM_CD_GET_FLOAT(v,mask)))
      return OPERATOR_CANCELLED;
    const int index=int(indices.size());
    if (!indices.emplace(v,index).second) return OPERATOR_CANCELLED;
  }
  if (int(indices.size())!=bm->totvert) return OPERATOR_CANCELLED;
  BMEdge *e;
  BM_ITER_MESH(e,&iter,bm,BM_EDGES_OF_MESH) {
    if (!indices.contains(e->v1) || !indices.contains(e->v2)) return OPERATOR_CANCELLED;
  }
  BMFace *f;
  BM_ITER_MESH(f,&iter,bm,BM_FACES_OF_MESH) {
    if (f->len!=3) return OPERATOR_CANCELLED;
    BMIter loop_iter;
    BMLoop *l;
    BM_ITER_ELEM(l,&loop_iter,f,BM_LOOPS_OF_FACE) {
      if (!indices.contains(l->v)) return OPERATOR_CANCELLED;
    }
  }
  FILE *file=BLI_fopen(path,"wb");
  if (!file) return OPERATOR_CANCELLED;
  std::fprintf(file,"{\"schema\":\"bse.sym01-bmesh/1\",\"vertices\":[");
  int count=0;
  BM_ITER_MESH(v,&iter,bm,BM_VERTS_OF_MESH) {
    std::fprintf(file,"%s[%.9g,%.9g,%.9g,%.9g,%d]",count++?",":"",
                 double(v->co[0]),double(v->co[1]),double(v->co[2]),
                 double(BM_ELEM_CD_GET_FLOAT(v,mask)),int(BM_elem_flag_test(v,BM_ELEM_HIDDEN)));
  }
  bool ok=count==bm->totvert;
  std::fprintf(file,"],\"edges\":[");
  count=0;
  BM_ITER_MESH(e,&iter,bm,BM_EDGES_OF_MESH) {
    std::fprintf(file,"%s[%d,%d,%d]",count++?",":"",indices.at(e->v1),indices.at(e->v2),
                 int(BM_elem_flag_test(e,BM_ELEM_HIDDEN)));
  }
  ok &= count==bm->totedge;
  std::fprintf(file,"],\"faces\":[");
  count=0;
  BM_ITER_MESH(f,&iter,bm,BM_FACES_OF_MESH) {
    std::fprintf(file,"%s[",count++?",":"");
    BMIter loop_iter;
    BMLoop *l;
    BM_ITER_ELEM(l,&loop_iter,f,BM_LOOPS_OF_FACE) {
      std::fprintf(file,"%d,",indices.at(l->v));
    }
    std::fprintf(file,"%d]",int(BM_elem_flag_test(f,BM_ELEM_HIDDEN)));
  }
  ok &= count==bm->totface;
  std::fprintf(file,"]}\n");
  ok &= std::ferror(file)==0;
  const int closed=std::fclose(file);
  return ok && closed==0 ? OPERATOR_FINISHED : OPERATOR_CANCELLED;
}

static void SCULPT_OT_sym01_dyntopo_snapshot_probe(wmOperatorType *ot)
{
  ot->name="SYM01 Dyntopo Fixture Snapshot";
  ot->idname="SCULPT_OT_sym01_dyntopo_snapshot_probe";
  ot->description="Read only bounded disposable live BMesh geometry, topology, mask and visibility";
  ot->poll=sym01_dyntopo_snapshot_poll;
  ot->exec=sym01_dyntopo_snapshot_exec;
  ot->flag=OPTYPE_INTERNAL;
  RNA_def_string(ot->srna,"filepath",nullptr,1024,"Path","New disposable snapshot file");
}

static bool sym01_snapshot_poll(bContext *C)
{
  const char *enabled=std::getenv("BSE_SYM01_LOGICAL_SNAPSHOT");
  return G.background && enabled && std::strcmp(enabled,"1")==0 && CTX_data_active_object(C);
}

static wmOperatorStatus sym01_snapshot_exec(bContext *C,wmOperator *op)
{
  if (!sym01_snapshot_poll(C) ||
      !multires_symmetry_logical_snapshot_probe(*CTX_data_active_object(C),
                                                std::getenv("BSE_SYM01_SNAPSHOT_PATH")))
    return OPERATOR_CANCELLED;
  if (RNA_boolean_get(op->ptr,"prepare_undo") && !ED_memfile_symmetry_anchor(C))
    return OPERATOR_CANCELLED;
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_sym01_snapshot_probe(wmOperatorType *ot)
{
  ot->name="SYM01 Fixture Snapshot";
  ot->idname="SCULPT_OT_multires_sym01_snapshot_probe";
  ot->description="Disposable pointer-free payload witness and optional native Undo baseline";
  ot->poll=sym01_snapshot_poll;
  ot->exec=sym01_snapshot_exec;
  ot->flag=OPTYPE_INTERNAL;
  RNA_def_boolean(ot->srna,"prepare_undo",false,"Prepare Undo","Encode the disposable baseline");
}

static void SCULPT_OT_multires_detail_symmetrize_preview(wmOperatorType *ot)
{
  ot->name = "Symmetrize Active Multires Detail";
  ot->idname = "SCULPT_OT_multires_detail_symmetrize_preview";
  ot->description = "Mirror active layer high-resolution detail, preserving cage, other layers and masks";
  ot->exec = sculpt_multires_detail_symmetrize_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  /* RNA retains the default-array pointer rather than copying its values.
   * Keep these arrays alive for the lifetime of the operator RNA. */
  static constexpr float origin[3] = {0, 0, 0}, normal[3] = {1, 0, 0};
  RNA_def_float_vector(ot->srna, "plane_origin", 3, origin, -FLT_MAX, FLT_MAX, "Plane origin", "Object-space point", -10000, 10000);
  RNA_def_float_vector(ot->srna, "plane_normal", 3, normal, -1, 1, "Plane normal", "Unit object-space normal", -1, 1);
  RNA_def_boolean(ot->srna, "base_surface", false, "Native base", "Mirror cage and native Multires base; rebase retained layer detail");
  RNA_def_boolean(ot->srna, "positive_source", true, "Positive source", "Copy positive side to negative side");
  RNA_def_boolean(ot->srna, "respect_mask", true, "Respect mask", "Protect masked destination samples");
  RNA_def_float(ot->srna, "distance", 0.001f, 1e-7f, 10000, "Correspondence distance", "Maximum coarse-vertex matching distance", 1e-7f, 1.0f);
}

static wmOperatorStatus sculpt_multires_layer_duplicate_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr) return OPERATOR_CANCELLED;
  MultiresSculptLayer *layer = bke::multires_layers::active(*mmd);
  if (layer == nullptr) return OPERATOR_CANCELLED;
  if (!sculpt_multires_layer_commit_if_pending(*ob, *op)) return OPERATOR_CANCELLED;
  bke::multires_layers::duplicate(*mmd, *layer);
  multires_force_sculpt_rebuild(ob);
  DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_duplicate(wmOperatorType *ot)
{
  ot->name = "Duplicate Sculpt Layer";
  ot->idname = "SCULPT_OT_multires_layer_duplicate";
  ot->description = "Duplicate the active persistent sculpt layer";
  ot->exec = sculpt_multires_layer_duplicate_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

static wmOperatorStatus sculpt_multires_layer_set_active_exec(bContext *C, wmOperator *op)
{
  /* LAYER_SELECT_OPERATOR_V03: selecting another layer is metadata-only when
   * pending coordinates were either absent or published locally. In that case
   * the live CCG/PBVH already is the exact visible surface: tagging the object
   * (even SYNC_TO_EVAL) or sending ND_MODIFIER needlessly schedules a Multires
   * evaluation on large meshes. Only redraw the UI/viewport. */
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr) return OPERATOR_CANCELLED;
  const int index = RNA_int_get(op->ptr, "index");
  if (index < 0 || index >= mmd->sculpt_layers.count()) return OPERATOR_CANCELLED;
  if (index == mmd->sculpt_layer_active) return OPERATOR_CANCELLED;

  const double started = BLI_time_now_seconds();
  const SculptSession *ss = ob->runtime->sculpt_session;
  const SubdivCCG *old_ccg = ss ? ss->subdiv_ccg : nullptr;
  const bool pending = old_ccg && old_ccg->dirty.coords;
  bool surface_preserved = false;
  /* Pending coordinates still belong to the OLD selected layer. */
  if (pending && !sculpt_multires_layer_commit(*ob, *op, &surface_preserved)) {
    return OPERATOR_CANCELLED;
  }
  if (!pending) {
    const char *trace = BLI_getenv("BLENDER_LAYER_RESP_TRACE");
    if (trace && trace[0] == '1') {
      std::printf("[LAYER_COMMIT_SKIP] op=SELECT_OPERATOR reason=NO_PENDING_COORDS\n");
    }
  }
  const double committed = BLI_time_now_seconds();
  ss = ob->runtime->sculpt_session;
  const bool keep_surface = old_ccg && ss && ss->subdiv_ccg == old_ccg &&
                            bke::object::pbvh_get(*ob) && (!pending || surface_preserved);
  bke::multires_layers::set_active(*mmd, index);
  if (keep_surface) {
    WM_event_add_notifier(C, NC_OBJECT | ND_DRAW, ob);
  }
  else {
    multires_force_sculpt_rebuild(ob);
    DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
    WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, ob);
  }
  const char *trace = BLI_getenv("BLENDER_LAYER_RESP_TRACE");
  if (trace && trace[0] == '1') {
    std::printf("[LAYER_SELECT_OPERATOR_V03] target=%d pending=%d rebuild=%d refresh=%s "
                "commit_ms=%.3f total_ms=%.3f\n",
                index,
                int(pending),
                int(!keep_surface),
                keep_surface ? "DRAW_ONLY" : "GEOMETRY",
                (committed - started) * 1000.0, (BLI_time_now_seconds() - started) * 1000.0);
  }
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_set_active(wmOperatorType *ot)
{
  ot->name = "Set Active Sculpt Layer";
  ot->idname = "SCULPT_OT_multires_layer_set_active";
  ot->description = "Make the selected sculpt layer active";
  ot->exec = sculpt_multires_layer_set_active_exec;
  ot->poll = sculpt_mode_poll;
  /* Active layer selection changes the recording destination, not the visible
   * surface or persistent layer payload. Pending strokes already own their
   * Sculpt Undo step and are committed above before the index changes. A full
   * operator Undo push here can encode an unnecessary layer boundary/memfile on
   * every row click, which is especially expensive on large Multires objects. */
  ot->flag = OPTYPE_REGISTER;
  RNA_def_int(ot->srna, "index", 0, 0, INT_MAX, "Layer", "Layer index", 0, 1000);
}


static wmOperatorStatus sculpt_multires_layer_move_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) {
    return OPERATOR_CANCELLED;
  }

  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr || mmd->sculpt_layers.count() < 2) {
    return OPERATOR_CANCELLED;
  }

  const int direction = RNA_enum_get(op->ptr, "direction");
  const int from_index = mmd->sculpt_layer_active;
  const int to_index = std::clamp(from_index + direction, 0, mmd->sculpt_layers.count() - 1);
  if (to_index == from_index) {
    return OPERATOR_CANCELLED;
  }

  /* Reordering is additive and geometry-neutral. Only a genuinely pending
   * stroke must be published before modifier metadata changes. */
  if (!sculpt_multires_layer_commit_if_pending(*ob, *op)) {
    return OPERATOR_CANCELLED;
  }
  SculptLayerMetadataUndoScope undo_scope(C, *ob, *mmd, op);
  if (!undo_scope.allowed()) return OPERATOR_CANCELLED;
  if (!bke::multires_layers::move(*mmd, from_index, to_index)) {
    BKE_report(op->reports, RPT_ERROR,
               "Cannot move this row through a group; remove it from the group first");
    return OPERATOR_CANCELLED;
  }

  /* Current stack composition is additive, so reorder is geometry-neutral.
   * Avoid an unnecessary PBVH/SubdivCCG rebuild. The new order immediately
   * controls UI ordering and the neighbour consumed by Merge Down. */
  sculpt_layer_metadata_notify(C, *ob);
  if (!undo_scope.confirm()) {
    BKE_report(op->reports, RPT_ERROR, "Sculpt Layer changed but native Undo publication failed");
  }
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_move(wmOperatorType *ot)
{
  static const EnumPropertyItem direction_items[] = {
      {-1, "UP", ICON_TRIA_UP, "Up", "Move the active sculpt layer up in the stack"},
      {1, "DOWN", ICON_TRIA_DOWN, "Down", "Move the active sculpt layer down in the stack"},
      {0, nullptr, 0, nullptr, nullptr},
  };

  ot->name = "Move Sculpt Layer";
  ot->idname = "SCULPT_OT_multires_layer_move";
  ot->description = "Reorder the active Multires sculpt layer";
  ot->exec = sculpt_multires_layer_move_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  RNA_def_enum(ot->srna, "direction", direction_items, -1, "Direction", "Move direction");
}



static wmOperatorStatus sculpt_multires_layer_group_create_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr) return OPERATOR_CANCELLED;
  sculpt_layer_metadata_undo_audit(C, *ob, "GROUP_BEFORE_COMMIT", ED_undo_stack_get());
  if (!sculpt_multires_layer_commit_if_pending(*ob, *op)) return OPERATOR_CANCELLED;
  sculpt_layer_metadata_undo_audit(C, *ob, "GROUP_AFTER_COMMIT", ED_undo_stack_get());
  const std::vector<SculptLayerVisibilityState> visibility_before =
      sculpt_layer_visibility_snapshot(*mmd);

  SculptLayerMetadataUndoScope undo_scope(C, *ob, *mmd, op);
  if (!undo_scope.allowed()) return OPERATOR_CANCELLED;
  if (!bke::multires_layers::group_create_from_active(*mmd)) {
    BKE_report(op->reports, RPT_ERROR, "Select a Sculpt Layer first");
    return OPERATOR_CANCELLED;
  }

  sculpt_layer_group_finish(C, *ob, visibility_before);
  if (!undo_scope.confirm()) {
    BKE_report(op->reports, RPT_ERROR, "Sculpt Layer changed but native Undo publication failed");
  }
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_group_create(wmOperatorType *ot)
{
  ot->name = "New Sculpt Layer Group";
  ot->idname = "SCULPT_OT_multires_layer_group_create";
  ot->description = "Create a new organizational folder containing the active Sculpt Layer";
  ot->exec = sculpt_multires_layer_group_create_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

static wmOperatorStatus sculpt_multires_layer_group_add_active_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr) return OPERATOR_CANCELLED;
  if (!sculpt_multires_layer_commit_if_pending(*ob, *op)) return OPERATOR_CANCELLED;
  const std::vector<SculptLayerVisibilityState> visibility_before =
      sculpt_layer_visibility_snapshot(*mmd);

  const int group_id = RNA_int_get(op->ptr, "group_id");
  SculptLayerMetadataUndoScope undo_scope(C, *ob, *mmd, op);
  if (!undo_scope.allowed()) return OPERATOR_CANCELLED;
  if (!bke::multires_layers::group_add_active(*mmd, group_id)) {
    BKE_report(op->reports, RPT_ERROR, "Could not add active layer to this group");
    return OPERATOR_CANCELLED;
  }

  /* Moving into a visible folder only changes organization. A hidden target
   * changes effective visibility and therefore uses the geometry fallback. */
  sculpt_layer_group_finish(C, *ob, visibility_before);
  if (!undo_scope.confirm()) {
    BKE_report(op->reports, RPT_ERROR, "Sculpt Layer changed but native Undo publication failed");
  }
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_group_add_active(wmOperatorType *ot)
{
  ot->name = "Add Active Layer to Group";
  ot->idname = "SCULPT_OT_multires_layer_group_add_active";
  ot->description = "Move the active Sculpt Layer into this folder";
  ot->exec = sculpt_multires_layer_group_add_active_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  RNA_def_int(ot->srna, "group_id", 0, 0, INT_MAX, "Group", "Group identifier", 0, INT_MAX);
}

static wmOperatorStatus sculpt_multires_layer_group_rename_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr) return OPERATOR_CANCELLED;
  if (!sculpt_multires_layer_commit_if_pending(*ob, *op)) return OPERATOR_CANCELLED;
  const int group_id = RNA_int_get(op->ptr, "group_id");
  char name[64];
  RNA_string_get(op->ptr, "name", name);
  SculptLayerMetadataUndoScope undo_scope(C, *ob, *mmd, op);
  if (!undo_scope.allowed()) return OPERATOR_CANCELLED;
  if (!bke::multires_layers::group_rename(*mmd, group_id, name)) {
    BKE_report(op->reports, RPT_ERROR, "Enter a non-empty name for an existing group");
    return OPERATOR_CANCELLED;
  }
  sculpt_layer_metadata_notify(C, *ob);
  if (!undo_scope.confirm()) {
    BKE_report(op->reports, RPT_ERROR, "Sculpt Layer changed but native Undo publication failed");
  }
  return OPERATOR_FINISHED;
}

static wmOperatorStatus sculpt_multires_layer_group_rename_invoke(bContext *C,
                                                                  wmOperator *op,
                                                                  const wmEvent * /*event*/)
{
  return WM_operator_props_dialog_popup(
      C, op, 260, IFACE_("Rename Sculpt Layer Group"), IFACE_("Rename"));
}

static void SCULPT_OT_multires_layer_group_rename(wmOperatorType *ot)
{
  ot->name = "Rename Sculpt Layer Group";
  ot->idname = "SCULPT_OT_multires_layer_group_rename";
  ot->description = "Rename this organizational Sculpt Layer folder";
  ot->invoke = sculpt_multires_layer_group_rename_invoke;
  ot->exec = sculpt_multires_layer_group_rename_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  RNA_def_int(ot->srna, "group_id", 0, 0, INT_MAX, "Group", "Group identifier", 0, INT_MAX);
  RNA_def_string(ot->srna, "name", nullptr, 64, "Name", "New group name");
}

static wmOperatorStatus sculpt_multires_layer_group_move_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr || !sculpt_multires_layer_commit_if_pending(*ob, *op)) {
    return OPERATOR_CANCELLED;
  }
  const int group_id = RNA_int_get(op->ptr, "group_id");
  const int direction = RNA_enum_get(op->ptr, "direction");
  SculptLayerMetadataUndoScope undo_scope(C, *ob, *mmd, op);
  if (!undo_scope.allowed()) return OPERATOR_CANCELLED;
  if (!bke::multires_layers::group_move(*mmd, group_id, direction)) {
    return OPERATOR_CANCELLED;
  }
  /* Folder order is organizational; additive layer composition is unchanged. */
  sculpt_layer_metadata_notify(C, *ob);
  if (!undo_scope.confirm()) {
    BKE_report(op->reports, RPT_ERROR, "Sculpt Layer changed but native Undo publication failed");
  }
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_group_move(wmOperatorType *ot)
{
  static const EnumPropertyItem direction_items[] = {
      {-1, "UP", ICON_TRIA_UP, "Up", "Move the complete group up"},
      {1, "DOWN", ICON_TRIA_DOWN, "Down", "Move the complete group down"},
      {0, nullptr, 0, nullptr, nullptr},
  };
  ot->name = "Move Sculpt Layer Group";
  ot->idname = "SCULPT_OT_multires_layer_group_move";
  ot->description = "Move this folder and all its layers as one block";
  ot->exec = sculpt_multires_layer_group_move_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  RNA_def_int(ot->srna, "group_id", 0, 0, INT_MAX, "Group", "Group identifier", 0, INT_MAX);
  RNA_def_enum(ot->srna, "direction", direction_items, -1, "Direction", "Move direction");
}

static wmOperatorStatus sculpt_multires_layer_group_dissolve_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr || !sculpt_multires_layer_commit_if_pending(*ob, *op)) {
    return OPERATOR_CANCELLED;
  }
  const std::vector<SculptLayerVisibilityState> visibility_before =
      sculpt_layer_visibility_snapshot(*mmd);
  const int group_id = RNA_int_get(op->ptr, "group_id");
  SculptLayerMetadataUndoScope undo_scope(C, *ob, *mmd, op);
  if (!undo_scope.allowed()) return OPERATOR_CANCELLED;
  if (!bke::multires_layers::group_dissolve(*mmd, group_id)) {
    return OPERATOR_CANCELLED;
  }
  /* A visible folder is metadata-only. Dissolving a hidden folder restores
   * saved member visibility and therefore takes the geometry fallback. */
  sculpt_layer_group_finish(C, *ob, visibility_before);
  if (!undo_scope.confirm()) {
    BKE_report(op->reports, RPT_ERROR, "Sculpt Layer changed but native Undo publication failed");
  }
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_group_dissolve(wmOperatorType *ot)
{
  ot->name = "Dissolve Sculpt Layer Group";
  ot->idname = "SCULPT_OT_multires_layer_group_dissolve";
  ot->description = "Delete only this folder and keep every contained Sculpt Layer";
  ot->exec = sculpt_multires_layer_group_dissolve_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  RNA_def_int(ot->srna, "group_id", 0, 0, INT_MAX, "Group", "Group identifier", 0, INT_MAX);
}

static wmOperatorStatus sculpt_multires_layer_group_delete_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr || !sculpt_multires_layer_commit_if_pending(*ob, *op)) {
    return OPERATOR_CANCELLED;
  }
  const int group_id = RNA_int_get(op->ptr, "group_id");
  SculptLayerMetadataUndoScope undo_scope(C, *ob, *mmd, op);
  if (!undo_scope.allowed()) return OPERATOR_CANCELLED;
  if (!undo_scope.captured()) {
    BKE_report(op->reports, RPT_ERROR, "Delete Group requires an initialized Sculpt Undo snapshot");
    return OPERATOR_CANCELLED;
  }
  if (!undo::capture_deleted_layer_group(*mmd, group_id)) {
    undo_scope.cancel();
    return OPERATOR_CANCELLED;
  }
  bool visible_contribution = false;
  for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
    if (layer.group_id == group_id) {
      visible_contribution |= bke::multires_layers::is_effective(layer);
    }
  }
  if (!bke::multires_layers::group_delete(*mmd, group_id)) {
    return OPERATOR_CANCELLED;
  }
  if (!visible_contribution) {
    sculpt_layer_metadata_notify(C, *ob);
    if (!undo_scope.confirm()) {
      BKE_report(op->reports, RPT_ERROR, "Sculpt Layer changed but native Undo publication failed");
    }
    return OPERATOR_FINISHED;
  }
  /* The live CCG still contains deleted contributions. Discard it without
   * flushing, then rebuild from native base plus the retained layer stack. */
  if (ob->runtime && ob->runtime->sculpt_session) {
    BKE_sculptsession_free_pbvh(*ob);
  }
  DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, ob);
  if (!undo_scope.confirm()) {
    BKE_report(op->reports, RPT_ERROR, "Sculpt Layer changed but native Undo publication failed");
  }
  return OPERATOR_FINISHED;
}

static wmOperatorStatus sculpt_multires_layer_group_delete_invoke(bContext *C,
                                                                  wmOperator *op,
                                                                  const wmEvent * /*event*/)
{
  return WM_operator_confirm_ex(C,
                                op,
                                IFACE_("Delete Group and Sculpt Layers"),
                                IFACE_("Delete the group and every Sculpt Layer inside it?"),
                                IFACE_("Delete"),
                                ui::AlertIcon::Warning,
                                false);
}

static void SCULPT_OT_multires_layer_group_delete(wmOperatorType *ot)
{
  ot->name = "Delete Sculpt Layer Group and Contents";
  ot->idname = "SCULPT_OT_multires_layer_group_delete";
  ot->description = "Delete this folder and every Sculpt Layer contained in it";
  ot->invoke = sculpt_multires_layer_group_delete_invoke;
  ot->exec = sculpt_multires_layer_group_delete_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  RNA_def_int(ot->srna, "group_id", 0, 0, INT_MAX, "Group", "Group identifier", 0, INT_MAX);
}

static wmOperatorStatus sculpt_multires_layer_group_merge_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr) return OPERATOR_CANCELLED;
  if (!sculpt_multires_layer_commit_if_pending(*ob, *op)) return OPERATOR_CANCELLED;

  const int group_id = RNA_int_get(op->ptr, "group_id");
  SculptLayerMetadataUndoScope undo_scope(C, *ob, *mmd, op);
  if (!undo_scope.allowed()) return OPERATOR_CANCELLED;
  if (!undo_scope.captured()) {
    BKE_report(op->reports, RPT_ERROR, "Merge Group requires an initialized Sculpt Undo snapshot");
    return OPERATOR_CANCELLED;
  }
  if (!undo::capture_layer_group_merge(*mmd, group_id)) {
    undo_scope.cancel();
    BKE_report(op->reports, RPT_ERROR, "Merge Group requires at least two layers");
    return OPERATOR_CANCELLED;
  }
  if (!bke::multires_layers::group_merge(*mmd, group_id)) {
    undo_scope.cancel();
    BKE_report(op->reports,
               RPT_ERROR,
               "Merge Group requires contiguous visible compatible layers with finite results; original layers retained");
    return OPERATOR_CANCELLED;
  }

  multires_force_sculpt_rebuild(ob);
  DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, ob);
  if (!undo_scope.confirm()) {
    BKE_report(op->reports, RPT_ERROR, "Sculpt Layer changed but native Undo publication failed");
  }
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_group_merge(wmOperatorType *ot)
{
  ot->name = "Merge Sculpt Layer Group";
  ot->idname = "SCULPT_OT_multires_layer_group_merge";
  ot->description = "Merge all visible compatible layers in this folder into one Sculpt Layer";
  ot->exec = sculpt_multires_layer_group_merge_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  RNA_def_int(ot->srna, "group_id", 0, 0, INT_MAX, "Group", "Group identifier", 0, INT_MAX);
}

static wmOperatorStatus sculpt_multires_layer_group_with_below_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr) return OPERATOR_CANCELLED;
  if (!sculpt_multires_layer_commit_if_pending(*ob, *op)) return OPERATOR_CANCELLED;
  const std::vector<SculptLayerVisibilityState> visibility_before =
      sculpt_layer_visibility_snapshot(*mmd);
  SculptLayerMetadataUndoScope undo_scope(C, *ob, *mmd, op);
  if (!undo_scope.allowed()) return OPERATOR_CANCELLED;
  if (!bke::multires_layers::group_with_below(*mmd)) {
    BKE_report(op->reports, RPT_ERROR, "Select a layer with another layer below it");
    return OPERATOR_CANCELLED;
  }
  sculpt_layer_group_finish(C, *ob, visibility_before);
  if (!undo_scope.confirm()) {
    BKE_report(op->reports, RPT_ERROR, "Sculpt Layer changed but native Undo publication failed");
  }
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_group_with_below(wmOperatorType *ot)
{
  ot->name = "Group Sculpt Layer With Below";
  ot->idname = "SCULPT_OT_multires_layer_group_with_below";
  ot->description = "Create or extend an organizational folder using the active layer and the layer below";
  ot->exec = sculpt_multires_layer_group_with_below_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

static wmOperatorStatus sculpt_multires_layer_group_remove_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr) return OPERATOR_CANCELLED;
  if (!sculpt_multires_layer_commit_if_pending(*ob, *op)) return OPERATOR_CANCELLED;
  const std::vector<SculptLayerVisibilityState> visibility_before =
      sculpt_layer_visibility_snapshot(*mmd);
  const int index = RNA_int_get(op->ptr, "index");
  SculptLayerMetadataUndoScope undo_scope(C, *ob, *mmd, op);
  if (!undo_scope.allowed()) return OPERATOR_CANCELLED;
  const int previous_active = mmd->sculpt_layer_active;
  if (index >= mmd->sculpt_layers.count()) return OPERATOR_CANCELLED;
  if (index >= 0) {
    bke::multires_layers::set_active(*mmd, index);
  }
  if (!bke::multires_layers::group_remove_active(*mmd)) {
    mmd->sculpt_layer_active = previous_active;
    BKE_report(op->reports, RPT_ERROR, "Active layer is not in a group");
    return OPERATOR_CANCELLED;
  }
  sculpt_layer_group_finish(C, *ob, visibility_before);
  if (!undo_scope.confirm()) {
    BKE_report(op->reports, RPT_ERROR, "Sculpt Layer changed but native Undo publication failed");
  }
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_group_remove(wmOperatorType *ot)
{
  ot->name = "Remove Sculpt Layer From Group";
  ot->idname = "SCULPT_OT_multires_layer_group_remove";
  ot->description = "Remove the active Sculpt Layer from its organizational folder";
  ot->exec = sculpt_multires_layer_group_remove_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  RNA_def_int(ot->srna, "index", -1, -1, INT_MAX, "Layer", "Layer index, or active layer", -1, 1000);
}

static wmOperatorStatus sculpt_multires_layer_group_visibility_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr) return OPERATOR_CANCELLED;
  if (!sculpt_multires_layer_commit_if_pending(*ob, *op)) return OPERATOR_CANCELLED;
  const int group_id = RNA_int_get(op->ptr, "group_id");
  SculptLayerMetadataUndoScope undo_scope(C, *ob, *mmd, op);
  if (!undo_scope.allowed()) return OPERATOR_CANCELLED;
  if (!bke::multires_layers::group_toggle_visibility(*mmd, group_id)) {
    return OPERATOR_CANCELLED;
  }
  multires_force_sculpt_rebuild(ob);
  DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, ob);
  if (!undo_scope.confirm()) {
    BKE_report(op->reports, RPT_ERROR, "Sculpt Layer changed but native Undo publication failed");
  }
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_group_visibility(wmOperatorType *ot)
{
  ot->name = "Toggle Sculpt Layer Group Visibility";
  ot->idname = "SCULPT_OT_multires_layer_group_visibility";
  ot->description = "Hide or show all layers in a Sculpt Layer folder while preserving individual visibility";
  ot->exec = sculpt_multires_layer_group_visibility_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  RNA_def_int(ot->srna, "group_id", 0, 0, INT_MAX, "Group", "Group identifier", 0, INT_MAX);
}

static wmOperatorStatus sculpt_multires_layer_group_collapse_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr) return OPERATOR_CANCELLED;
  if (!sculpt_multires_layer_commit_if_pending(*ob, *op)) return OPERATOR_CANCELLED;
  const int group_id = RNA_int_get(op->ptr, "group_id");
  SculptLayerMetadataUndoScope undo_scope(C, *ob, *mmd, op);
  if (!undo_scope.allowed()) return OPERATOR_CANCELLED;
  if (!bke::multires_layers::group_toggle_collapsed(*mmd, group_id)) {
    return OPERATOR_CANCELLED;
  }
  sculpt_layer_metadata_notify(C, *ob);
  if (!undo_scope.confirm()) {
    BKE_report(op->reports, RPT_ERROR, "Sculpt Layer changed but native Undo publication failed");
  }
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_group_collapse(wmOperatorType *ot)
{
  ot->name = "Collapse Sculpt Layer Group";
  ot->idname = "SCULPT_OT_multires_layer_group_collapse";
  ot->description = "Collapse or expand an organizational Sculpt Layer folder";
  ot->exec = sculpt_multires_layer_group_collapse_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  RNA_def_int(ot->srna, "group_id", 0, 0, INT_MAX, "Group", "Group identifier", 0, INT_MAX);
}

static wmOperatorStatus sculpt_multires_layer_merge_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr) return OPERATOR_CANCELLED;
  if (!sculpt_multires_layer_commit(*ob, *op)) return OPERATOR_CANCELLED;
  if (!bke::multires_layers::merge_down(*mmd)) {
    BKE_report(op->reports, RPT_ERROR, "Merge requires two visible layers with matching grids");
    return OPERATOR_CANCELLED;
  }
  multires_force_sculpt_rebuild(ob);
  DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_merge(wmOperatorType *ot)
{
  ot->name = "Merge Sculpt Layer Down";
  ot->idname = "SCULPT_OT_multires_layer_merge";
  ot->description = "Merge the active sculpt layer into the layer below";
  ot->exec = sculpt_multires_layer_merge_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

static wmOperatorStatus sculpt_multires_layer_flatten_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr || mmd->sculpt_layers.is_empty()) return OPERATOR_CANCELLED;
  if (!sculpt_multires_layer_commit(*ob, *op)) return OPERATOR_CANCELLED;
  for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
    if (!(layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE)) {
      BKE_report(op->reports, RPT_ERROR, "Flatten would discard hidden layers or snapshots; operation cancelled");
      return OPERATOR_CANCELLED;
    }
  }
  if (!bke::multires_layers::compatible(*mmd, *BKE_mesh_from_object(ob))) {
    BKE_report(op->reports, RPT_ERROR, "Cannot flatten incompatible layer grids");
    return OPERATOR_CANCELLED;
  }
  if (!bke::multires_layers::flatten(*mmd)) {
    BKE_report(op->reports, RPT_ERROR,
               "Cannot flatten: invalid or non-finite layer data; original layers retained");
    return OPERATOR_CANCELLED;
  }
  multires_force_sculpt_rebuild(ob);
  DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_flatten(wmOperatorType *ot)
{
  ot->name = "Flatten Sculpt Layers";
  ot->idname = "SCULPT_OT_multires_layer_flatten";
  ot->description = "Flatten all sculpt layers into one layer";
  ot->exec = sculpt_multires_layer_flatten_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

static wmOperatorStatus sculpt_multires_layer_solo_exec(bContext *C, wmOperator *op)
{
  Object *ob = CTX_data_active_object(C);
  if (ob == nullptr) return OPERATOR_CANCELLED;
  MultiresModifierData *mmd = sculpt_multires_layer_modifier(*ob);
  if (mmd == nullptr || mmd->sculpt_layers.is_empty()) return OPERATOR_CANCELLED;
  const int index = RNA_int_get(op->ptr, "index");
  if (!sculpt_multires_layer_commit(*ob, *op)) return OPERATOR_CANCELLED;
  bke::multires_layers::set_solo(*mmd, index);
  multires_force_sculpt_rebuild(ob);
  DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
  return OPERATOR_FINISHED;
}

static void SCULPT_OT_multires_layer_solo(wmOperatorType *ot)
{
  ot->name = "Solo Sculpt Layer";
  ot->idname = "SCULPT_OT_multires_layer_solo";
  ot->description = "Show only the selected sculpt layer";
  ot->exec = sculpt_multires_layer_solo_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
  RNA_def_int(ot->srna, "index", 0, 0, INT_MAX, "Layer", "Layer index to solo", 0, 1000);
}

/* -------------------------------------------------------------------- */
/** \name Set Persistent Base Operator
 * \{ */

static wmOperatorStatus set_persistent_base_exec(bContext *C, wmOperator * /*op*/)
{
  Depsgraph *depsgraph = CTX_data_depsgraph_pointer(C);
  Object &ob = *CTX_data_active_object(C);
  SculptSession *ss = ob.runtime->sculpt_session;

  const View3D *v3d = CTX_wm_view3d(C);
  const Base *base = CTX_data_active_base(C);
  if (!BKE_base_is_visible(v3d, base)) {
    return OPERATOR_CANCELLED;
  }

  if (!ss) {
    return OPERATOR_CANCELLED;
  }

  BKE_sculpt_update_object_for_edit(depsgraph, &ob, false);

  switch (bke::object::pbvh_get(ob)->type()) {
    case bke::pbvh::Type::Mesh: {
      Mesh &mesh = *id_cast<Mesh *>(ob.data);
      bke::MutableAttributeAccessor attributes = mesh.attributes_for_write();
      attributes.remove(".sculpt_persistent_co");
      attributes.remove(".sculpt_persistent_no");
      attributes.remove(".sculpt_persistent_disp");

      const bke::AttributeReader positions = attributes.lookup<float3>("position");
      if (positions.sharing_info && positions.varray.is_span()) {
        attributes.add<float3>(
            ".sculpt_persistent_co",
            bke::AttrDomain::Point,
            bke::AttributeInitShared(positions.varray.get_internal_span().data(),
                                     *positions.sharing_info));
      }
      else {
        attributes.add<float3>(".sculpt_persistent_co",
                               bke::AttrDomain::Point,
                               bke::AttributeInitVArray(positions.varray));
      }

      const Span<float3> vert_normals = bke::pbvh::vert_normals_eval(*depsgraph, ob);
      attributes.add<float3>(".sculpt_persistent_no",
                             bke::AttrDomain::Point,
                             bke::AttributeInitVArray(VArray<float3>::from_span(vert_normals)));
      break;
    }
    case bke::pbvh::Type::Grids: {
      const SubdivCCG &subdiv_ccg = *ss->subdiv_ccg;
      ss->persistent.sculpt_persistent_co = subdiv_ccg.positions;
      ss->persistent.sculpt_persistent_no = subdiv_ccg.normals;
      ss->persistent.sculpt_persistent_disp = Array<float>(subdiv_ccg.positions.size(), 0.0f);
      ss->persistent.grid_size = subdiv_ccg.grid_size;
      ss->persistent.grids_num = subdiv_ccg.grids_num;
      break;
    }
    case bke::pbvh::Type::BMesh: {
      return OPERATOR_CANCELLED;
    }
  }

  return OPERATOR_FINISHED;
}

static void SCULPT_OT_set_persistent_base(wmOperatorType *ot)
{
  ot->name = "Set Persistent Base";
  ot->idname = "SCULPT_OT_set_persistent_base";
  ot->description = "Reset the copy of the mesh that is being sculpted on";

  ot->exec = set_persistent_base_exec;
  ot->poll = sculpt_mode_poll;

  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Optimize Operator
 * \{ */

static wmOperatorStatus optimize_exec(bContext *C, wmOperator * /*op*/)
{
  Object &ob = *CTX_data_active_object(C);

  BKE_sculptsession_free_pbvh(ob);
  DEG_id_tag_update(&ob.id, ID_RECALC_GEOMETRY);

  WM_event_add_notifier(C, NC_OBJECT | ND_DRAW, &ob);

  return OPERATOR_FINISHED;
}

/* The BVH gets less optimal more quickly with dynamic topology than
 * regular sculpting. There is no doubt more clever stuff we can do to
 * optimize it on the fly, but for now this gives the user a nicer way
 * to recalculate it than toggling modes. */
static void SCULPT_OT_optimize(wmOperatorType *ot)
{
  ot->name = "Rebuild BVH";
  ot->idname = "SCULPT_OT_optimize";
  ot->description = "Recalculate the sculpt BVH to improve performance";

  ot->exec = optimize_exec;
  ot->poll = sculpt_mode_poll;

  ot->flag = OPTYPE_REGISTER;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Symmetrize Operator
 * \{ */

/* Standard BMesh topology replacement has no remap for the original
 * Multires master, including when its current Sculpt level is zero. */
static bool sculpt_symmetrize_has_multires_payload(const Object &ob)
{
  for (const ModifierData &md : ob.modifiers) {
    if (md.type != eModifierType_Multires) continue;
    const auto &mmd = reinterpret_cast<const MultiresModifierData &>(md);
    if (mmd.totlvl > 0 || !mmd.sculpt_layers.is_empty()) return true;
  }
  return false;
}

static bool no_multires_poll(bContext *C)
{
  Object *ob = CTX_data_active_object(C);
  if (!ob) {
    return false;
  }
  if (ob->type != OB_MESH || sculpt_symmetrize_has_multires_payload(*ob)) {
    return false;
  }
  const bke::pbvh::Tree *pbvh = bke::object::pbvh_get(*ob);
  if (sculpt_mode_poll(C) && ob->runtime->sculpt_session && pbvh) {
    return pbvh->type() != bke::pbvh::Type::Grids;
  }
  return false;
}

static wmOperatorStatus symmetrize_exec(bContext *C, wmOperator *op)
{
  Main *bmain = CTX_data_main(C);
  const Scene &scene = *CTX_data_scene(C);
  const Depsgraph &depsgraph = *CTX_data_depsgraph_pointer(C);
  Object &ob = *CTX_data_active_object(C);
  const Sculpt &sd = *CTX_data_tool_settings(C)->sculpt;
  SculptSession &ss = *ob.runtime->sculpt_session;
  const bke::pbvh::Tree *pbvh = bke::object::pbvh_get(ob);
  const float dist = RNA_float_get(op->ptr, "merge_tolerance");

  /* Background scripts must explicitly initialize Undo; the native geometry
   * and Dyntopo undo implementations assume a live stack. Refuse rather
   * than dereference a null stack. Interactive semantics are unchanged. */
  if (!ED_undo_stack_get()) {
    BKE_report(op->reports, RPT_ERROR, "Initialize Undo before Sculpt Symmetrize");
    return OPERATOR_CANCELLED;
  }
  if (sculpt_symmetrize_has_multires_payload(ob)) {
    BKE_report(op->reports, RPT_ERROR, "Use Multires symmetry to preserve existing detail");
    return OPERATOR_CANCELLED;
  }

  if (!pbvh) {
    return OPERATOR_CANCELLED;
  }

  const View3D *v3d = CTX_wm_view3d(C);
  const Base *base = CTX_data_active_base(C);
  if (!BKE_base_is_visible(v3d, base)) {
    return OPERATOR_CANCELLED;
  }

  switch (pbvh->type()) {
    case bke::pbvh::Type::BMesh: {
      /* Dyntopo Symmetrize. */

      /* To simplify undo for symmetrize, all BMesh elements are logged
       * as deleted, then after symmetrize operation all BMesh elements
       * are logged as added (as opposed to attempting to store just the
       * parts that symmetrize modifies). */
      undo::push_begin(scene, ob, op);
      undo::push_node(depsgraph, ob, nullptr, undo::Type::Geometry);
      BM_log_before_all_removed(ss.bm, ss.bm_log);

      BM_mesh_toolflags_set(ss.bm, true);

      /* Symmetrize and re-triangulate. */
      BMO_op_callf(ss.bm,
                   (BMO_FLAG_DEFAULTS & ~BMO_FLAG_RESPECT_HIDE),
                   "symmetrize input=%avef direction=%i dist=%f use_shapekey=%b",
                   sd.symmetrize_direction,
                   dist,
                   true);
      dyntopo::triangulate(ss.bm);

      /* Bisect operator flags edges (keep tags clean for edge queue). */
      BM_mesh_elem_hflag_disable_all(ss.bm, BM_EDGE, BM_ELEM_TAG, false);

      BM_mesh_toolflags_set(ss.bm, false);

      /* Finish undo. */
      BM_log_all_added(ss.bm, ss.bm_log);
      undo::push_end(ob);

      break;
    }
    case bke::pbvh::Type::Mesh: {
      /* Mesh Symmetrize. */
      undo::geometry_begin(scene, ob, op);
      Mesh *mesh = id_cast<Mesh *>(ob.data);

      BKE_mesh_mirror_apply_mirror_on_axis(bmain, mesh, sd.symmetrize_direction, dist);

      undo::geometry_end(ob);
      BKE_mesh_batch_cache_dirty_tag(mesh, BKE_MESH_BATCH_DIRTY_ALL);

      break;
    }
    case bke::pbvh::Type::Grids:
      return OPERATOR_CANCELLED;
  }

  BKE_sculptsession_free_pbvh(ob);
  DEG_id_tag_update(&ob.id, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_OBJECT | ND_DRAW, &ob);

  return OPERATOR_FINISHED;
}

static void SCULPT_OT_symmetrize(wmOperatorType *ot)
{
  ot->name = "Symmetrize";
  ot->idname = "SCULPT_OT_symmetrize";
  ot->description = "Symmetrize the topology modifications";

  ot->exec = symmetrize_exec;
  ot->poll = no_multires_poll;

  PropertyRNA *prop = RNA_def_float(ot->srna,
                                    "merge_tolerance",
                                    0.0005f,
                                    0.0f,
                                    std::numeric_limits<float>::max(),
                                    "Merge Distance",
                                    "Distance within which symmetrical vertices are merged",
                                    0.0f,
                                    1.0f);

  RNA_def_property_ui_range(prop, 0.0, std::numeric_limits<float>::max(), 0.001, 5);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Sculpt Mode Toggle Operator
 * \{ */

/* MULTIRES_STARTUP_REUSE_V02
 * Reuse only a completed, object-owned CCG from the active viewport graph,
 * before creating the first SculptSession. Never cache a borrowed pointer
 * across operations and never transfer ownership of Mesh/SubdivCCG/Subdiv. */
static SubdivCCG *sculpt_startup_ccg_reuse_candidate(Depsgraph &depsgraph,
                                                    Scene &scene,
                                                    Object &object,
                                                    Object *&r_object_eval,
                                                    const char *&r_reason)
{
  r_object_eval = nullptr;
  const auto reject = [&](const char *reason) -> SubdivCCG * {
    r_reason = reason;
    return nullptr;
  };
  const char *env = std::getenv("BLENDER_MULTIRES_STARTUP_REUSE");
  if (!env || env[0] != '1' || env[1] != '\0') {
    return reject("OFF");
  }
  if (object.type != OB_MESH || object.mode != OB_MODE_SCULPT || !object.data ||
      object.id.lib || object.runtime->sculpt_session) {
    return reject("OBJECT_OR_EXISTING_SESSION");
  }
  if (!DEG_is_active(&depsgraph)) {
    return reject("GRAPH_INACTIVE");
  }
  if (DEG_is_evaluating(&depsgraph)) {
    return reject("GRAPH_EVALUATING");
  }
  if (DEG_get_mode(&depsgraph) != DAG_EVAL_VIEWPORT) {
    return reject("GRAPH_NOT_VIEWPORT");
  }
  if (DEG_get_input_scene(&depsgraph) != &scene) {
    return reject("GRAPH_OTHER_SCENE");
  }
  if (!DEG_is_fully_evaluated(&depsgraph)) {
    return reject("GRAPH_PENDING_UPDATES");
  }
  const Mesh &mesh = *id_cast<const Mesh *>(object.data);
  if (mesh.id.lib || ID_REAL_USERS(&mesh.id) != 1 || mesh.key ||
      (mesh.flag & ME_SCULPT_DYNAMIC_TOPOLOGY)) {
    return reject("MESH_FRAME");
  }
  /* A session changes modifier filtering. Restrict reuse to exactly one
   * enabled modifier including virtual modifiers, so both evaluations agree. */
  VirtualModifierData virtual_data;
  MultiresModifierData *mmd = nullptr;
  for (ModifierData *md = BKE_modifiers_get_virtual_modifierlist(&object, &virtual_data);
       md; md = md->next)
  {
    if (!BKE_modifier_is_enabled(&scene, md, eModifierMode_Realtime)) {
      continue;
    }
    if (md->type != eModifierType_Multires || mmd) {
      return reject("MODIFIER_STACK");
    }
    mmd = reinterpret_cast<MultiresModifierData *>(md);
  }
  if (!mmd || mmd->totlvl <= 0 || mmd->totlvl > 13 ||
      mmd->sculptlvl != mmd->totlvl || mmd->sculpt_layers.is_empty() ||
      (mmd->flags & eMultiresModifierFlag_UseSculptBaseMesh) ||
      mmd->sculpt_displacement_enabled || mmd->sculpt_shrinkwrap_enabled) {
    return reject("MULTIRES_FRAME");
  }
  for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
    if (layer.base_deltas || layer.base_verts_num != 0) {
      return reject("L0_LAYER");
    }
  }
  if (!bke::multires_layers::compatible(*mmd, mesh)) {
    return reject("LAYER_LAYOUT");
  }
  Object *object_eval = DEG_get_evaluated(&depsgraph, &object);
  if (!object_eval || object_eval == &object || !DEG_is_evaluated(object_eval) ||
      DEG_get_original(object_eval) != &object || object_eval->mode != object.mode ||
      !DEG_id_is_fully_evaluated(&depsgraph, &object_eval->id) ||
      !DEG_object_geometry_is_evaluated(*object_eval) ||
      object_eval->runtime->sculpt_session || !object_eval->runtime->is_data_eval_owned) {
    return reject("EVALUATED_OBJECT");
  }
  MultiresModifierData *eval_mmd = nullptr;
  for (ModifierData &md : object_eval->modifiers) {
    if (!BKE_modifier_is_enabled(&scene, &md, eModifierMode_Realtime)) {
      continue;
    }
    if (md.type != eModifierType_Multires || eval_mmd) {
      return reject("EVALUATED_STACK");
    }
    eval_mmd = reinterpret_cast<MultiresModifierData *>(&md);
  }
  if (!eval_mmd || BKE_modifier_get_original(object_eval, &eval_mmd->modifier) != &mmd->modifier ||
      eval_mmd->totlvl != mmd->totlvl || eval_mmd->sculptlvl != mmd->sculptlvl ||
      eval_mmd->flags != mmd->flags ||
      eval_mmd->sculpt_displacement_enabled != mmd->sculpt_displacement_enabled ||
      eval_mmd->sculpt_shrinkwrap_enabled != mmd->sculpt_shrinkwrap_enabled) {
    return reject("EVALUATED_MODIFIER");
  }
  /* No wrapper subdivision: this query only retrieves the existing mesh. */
  Mesh *mesh_eval = BKE_object_get_evaluated_mesh_no_subsurf(object_eval);
  if (!mesh_eval || object_eval->runtime->data_eval != &mesh_eval->id ||
      mesh_eval->verts_num != mesh.verts_num || mesh_eval->faces_num != mesh.faces_num ||
      mesh_eval->corners_num != mesh.corners_num ||
      mesh_eval->runtime->subdiv_ccg_tot_level != mmd->totlvl) {
    return reject("EVALUATED_MESH");
  }
  SubdivCCG *ccg = mesh_eval->runtime->subdiv_ccg.get();
  const int side = bke::subdiv::grid_size_from_level(mmd->totlvl);
  const int64_t samples = int64_t(mesh.corners_num) * side * side;
  if (!ccg || !ccg->subdiv || ccg->level != mmd->totlvl ||
      ccg->grids_num != mesh.corners_num || ccg->grid_size != side ||
      ccg->grid_area != side * side || ccg->positions.size() != samples ||
      ccg->normals.size() != samples || (!ccg->masks.is_empty() && ccg->masks.size() != samples) ||
      ccg->faces.size() != mesh.faces_num || ccg->faces.total_size() != mesh.corners_num ||
      ccg->grid_to_face_map.size() != mesh.corners_num ||
      ccg->dirty.coords || ccg->dirty.hidden || ccg->dirty.masks ||
      !ccg->sculpt_dirty_position_grids.is_empty()) {
    return reject("CCG_LAYOUT_OR_PENDING");
  }
  r_object_eval = object_eval;
  r_reason = "READY";
  return ccg;
}

/* Inspect before ED_editors_init resets the saved mode and tags SYNC_TO_EVAL.
 * This function is read-only; init_sculpt_mode_session validates again after
 * tool-settings initialization. A rejected second check uses native evaluation. */
bool object_sculpt_mode_restore_reuse_ready(Depsgraph &depsgraph, Scene &scene, Object &ob)
{
  Object *object_eval = nullptr;
  const char *reason = nullptr;
  const SubdivCCG *ccg = sculpt_startup_ccg_reuse_candidate(
      depsgraph, scene, ob, object_eval, reason);
  if (std::string(reason) != "OFF") {
    std::printf("[MULTIRES_STARTUP_REUSE_V02] stage=RESTORE_PREFLIGHT ready=%d reason=%s\n",
                ccg != nullptr, reason);
    std::fflush(stdout);
  }
  return ccg != nullptr;
}

static void init_sculpt_mode_session(Main &bmain, Depsgraph &depsgraph, Scene &scene, Object &ob)
{
  blender::bke::sculpt_cold_v01::Scope cold_trace("sculpt.init_session", &ob);
  /* Create persistent sculpt mode data. */
  BKE_sculpt_toolsettings_data_ensure(&bmain, &scene);

  Object *reuse_eval = nullptr;
  const char *reuse_reason = nullptr;
  SubdivCCG *reuse_ccg = sculpt_startup_ccg_reuse_candidate(
      depsgraph, scene, ob, reuse_eval, reuse_reason);

  /* Create sculpt mode session data. */
  if (ob.runtime->sculpt_session != nullptr) {
    BKE_sculptsession_free(&ob);
  }
  ob.runtime->sculpt_session = MEM_new<SculptSession>(__func__);
  ob.runtime->sculpt_session->mode_type = OB_MODE_SCULPT;

  /* Trigger evaluation of modifier stack to ensure
   * multires modifier sets .runtime.ccg in
   * the evaluated mesh.
   */
  if (reuse_ccg) {
    /* Mirror the native copy-on-eval session alias (deg_eval_copy_on_write.cc).
     * The evaluated object must see the new session for draw and modifier code.
     * Mesh/CCG ownership stays entirely with the existing evaluated result. */
    reuse_eval->runtime->sculpt_session = ob.runtime->sculpt_session;
  }
  else {
    DEG_id_tag_update(&ob.id, ID_RECALC_GEOMETRY);
  }

  cold_trace.mark("create_session_and_bind_or_tag_geometry");
  BKE_scene_graph_evaluated_ensure(&depsgraph, &bmain);
  cold_trace.mark("ensure_evaluated_depsgraph");

  /* This function expects a fully evaluated depsgraph. */
  BKE_sculpt_update_object_for_edit(&depsgraph, &ob, false);

  cold_trace.mark("sculpt_object_for_edit");
  if (std::string(reuse_reason) != "OFF") {
    const SubdivCCG *live_ccg = ob.runtime->sculpt_session->subdiv_ccg;
    const bool preserved = reuse_ccg && live_ccg == reuse_ccg;
    std::printf("[MULTIRES_STARTUP_REUSE_V02] mode=%s reason=%s candidate=%p live=%p\n",
                preserved ? "REUSE" : (reuse_ccg ? "REEVALUATED" : "LEGACY"),
                reuse_reason, static_cast<void *>(reuse_ccg), static_cast<const void *>(live_ccg));
    std::fflush(stdout);
  }
  Mesh &mesh = *id_cast<Mesh *>(ob.data);
  if (mesh.attributes().contains(".sculpt_face_set")) {
    /* Here we can detect geometry that was just added to Sculpt Mode as it has the
     * face_set_none assigned, so we can create a new face set for it. */
    /* In sculpt mode all geometry that is assigned to face_set_none is considered as not
     * initialized, which is used is some operators that modify the mesh topology to perform
     * certain actions in the new faces. After these operations are finished, all faces should have
     * a valid face set ID assigned (different from face_set_none) to manage their
     * visibility correctly. */
    /* TODO(pablodp606): Based on this we can improve the UX in future tools for creating new
     * objects, like moving the transform pivot position to the new area or masking existing
     * geometry. */
    const int new_face_set = face_set::find_next_available_id(ob);
    face_set::initialize_none_to_id(id_cast<Mesh *>(ob.data), new_face_set);
  }
}

void ensure_valid_pivot(const Object &ob, Paint &paint)
{
  bke::PaintRuntime &paint_runtime = *paint.runtime;
  const bke::pbvh::Tree *pbvh = bke::object::pbvh_get(ob);

  /* Account for the case where no objects are evaluated. */
  if (!pbvh) {
    return;
  }

  /* No valid pivot? Use bounding box center. */
  if (paint_runtime.average_stroke_counter == 0 || !paint_runtime.last_stroke_valid) {
    const Bounds<float3> bounds = bke::pbvh::bounds_get(*pbvh);
    const float3 center = math::midpoint(bounds.min, bounds.max);
    const float3 location = math::transform_point(ob.object_to_world(), center);

    copy_v3_v3(paint_runtime.average_stroke_accum, location);
    paint_runtime.average_stroke_counter = 1;

    /* Update last stroke position. */
    paint_runtime.last_stroke_valid = true;
  }
}

void object_sculpt_mode_enter(Main &bmain,
                              Depsgraph &depsgraph,
                              Scene &scene,
                              Object &ob,
                              const bool force_dyntopo,
                              ReportList *reports)
{
  blender::bke::sculpt_cold_v01::Scope cold_trace("sculpt.enter_mode", &ob);
  const eObjectMode mode_flag = OB_MODE_SCULPT;
  Mesh *mesh = BKE_mesh_from_object(&ob);

  /* Re-triangulating the mesh for position changes in sculpt mode isn't worth the performance
   * impact, so delay triangulation updates until the user exits sculpt mode. */
  mesh->runtime->corner_tris_cache.freeze();

  /* Enter sculpt mode. */
  ob.mode |= mode_flag;

  init_sculpt_mode_session(bmain, depsgraph, scene, ob);

  if (!(fabsf(ob.scale[0] - ob.scale[1]) < 1e-4f && fabsf(ob.scale[1] - ob.scale[2]) < 1e-4f)) {
    BKE_report(
        reports, RPT_WARNING, "Object has non-uniform scale, sculpting may be unpredictable");
  }
  else if (is_negative_m4(ob.object_to_world().ptr())) {
    BKE_report(reports, RPT_WARNING, "Object has negative scale, sculpting may be unpredictable");
  }

  if (USER_EXPERIMENTAL_TEST(&U, use_sculpt_texture_paint)) {
    BKE_texpaint_slots_refresh_object(&scene, &ob);

    PaintModeSettings *paint_settings = &scene.toolsettings->paint_mode;
    Image *image;
    ImageUser *image_user;

    if (BKE_paint_canvas_image_get(paint_settings, &ob, &image, &image_user)) {
      ED_space_image_sync(&bmain, image, false);
    }
  }

  Paint *paint = BKE_paint_get_active_from_paintmode(&scene, PaintMode::Sculpt);
  BKE_paint_init(&bmain, &scene, PaintMode::Sculpt);

  ED_paint_cursor_start(paint, brush_cursor_poll);

  /* Check dynamic-topology flag; re-enter dynamic-topology mode when changing modes,
   * As long as no data was added that is not supported. */
  if (mesh->flag & ME_SCULPT_DYNAMIC_TOPOLOGY) {
    MultiresModifierData *mmd = BKE_sculpt_multires_active(&scene, &ob);

    const char *message_unsupported = nullptr;
    if (mesh->corners_num != mesh->faces_num * 3) {
      message_unsupported = RPT_("non-triangle face");
    }
    else if (mmd != nullptr) {
      message_unsupported = RPT_("multi-res modifier");
    }
    else {
      const dyntopo::WarnFlag flag = dyntopo::check_attribute_warning(scene, ob);
      if (flag == 0) {
        /* pass */
      }
      else if (flag & dyntopo::ATTRIBUTES) {
        BKE_report(reports,
                   RPT_WARNING,
                   "Dyntopo will not preserve face sets, colors, UVs, or other attributes");
      }
      else if (flag & dyntopo::MODIFIER) {
        message_unsupported = RPT_("constructive modifier");
      }
      else {
        BLI_assert_unreachable();
      }
    }

    if ((message_unsupported == nullptr) || force_dyntopo) {
      /* Needed because we may be entering this mode before the undo system loads. */
      wmWindowManager *wm = static_cast<wmWindowManager *>(bmain.wm.first);
      const bool has_undo = wm->runtime->undo_stack != nullptr;
      /* Undo push is needed to prevent memory leak. */
      if (has_undo) {
        undo::push_begin_ex(scene, ob, "Dynamic topology enable");
      }
      dyntopo::enable_ex(bmain, depsgraph, ob);
      if (has_undo) {
        undo::push_node(depsgraph, ob, nullptr, undo::Type::DyntopoBegin);
        undo::push_end(ob);
      }
    }
    else {
      BKE_reportf(
          reports, RPT_WARNING, "Dynamic Topology found: %s, disabled", message_unsupported);
      mesh->flag &= ~ME_SCULPT_DYNAMIC_TOPOLOGY;
    }
  }

  ensure_valid_pivot(ob, *paint);

  /* Flush object mode. */
  DEG_id_tag_update(&ob.id, ID_RECALC_SYNC_TO_EVAL);
}

void object_sculpt_mode_enter(bContext *C, Depsgraph &depsgraph, ReportList *reports)
{
  Main &bmain = *CTX_data_main(C);
  Scene &scene = *CTX_data_scene(C);
  ViewLayer &view_layer = *CTX_data_view_layer(C);
  BKE_view_layer_synced_ensure(bmain, &scene, &view_layer);
  Object &ob = *BKE_view_layer_active_object_get(&view_layer);
  object_sculpt_mode_enter(bmain, depsgraph, scene, ob, false, reports);
}

bool object_sculpt_mode_exit(Main &bmain, Depsgraph &depsgraph, Scene &scene, Object &ob)
{
  const eObjectMode mode_flag = OB_MODE_SCULPT;
  Mesh *mesh = BKE_mesh_from_object(&ob);
  const SculptSession *ss = ob.runtime->sculpt_session;
  if (ss && ss->subdiv_ccg && (ss->cache || ss->filter_cache || ss->expand_cache)) {
    return false;
  }

  if (!multires_flush_sculpt_updates(&ob)) {
    return false;
  }
  mesh->runtime->corner_tris_cache.unfreeze();

  /* Not needed for now. */
#if 0
  MultiresModifierData *mmd = BKE_sculpt_multires_active(scene, ob);
  const int flush_recalc = ed_object_sculptmode_flush_recalc_flag(scene, ob, mmd);
#endif

  /* Always for now, so leaving sculpt mode always ensures scene is in
   * a consistent state. */
  if (true || /* flush_recalc || */ (ob.runtime->sculpt_session && ob.runtime->sculpt_session->bm))
  {
    DEG_id_tag_update(&ob.id, ID_RECALC_GEOMETRY);
  }

  if (mesh->flag & ME_SCULPT_DYNAMIC_TOPOLOGY) {
    /* Dynamic topology must be disabled before exiting sculpt
     * mode to ensure the undo stack stays in a consistent
     * state. */
    dyntopo::disable_with_undo(bmain, depsgraph, scene, ob);

    /* Store so we know to re-enable when entering sculpt mode. */
    mesh->flag |= ME_SCULPT_DYNAMIC_TOPOLOGY;
  }

  /* Leave sculpt mode. */
  ob.mode &= ~mode_flag;

  BKE_sculptsession_free(&ob);

  paint_cursor_delete_textures();

  /* Never leave derived meshes behind. */
  BKE_object_free_derived_caches(&ob);

  /* Flush object mode. */
  DEG_id_tag_update(&ob.id, ID_RECALC_SYNC_TO_EVAL);
  return true;
}

bool object_sculpt_mode_exit(bContext *C, Depsgraph &depsgraph)
{
  Main &bmain = *CTX_data_main(C);
  Scene &scene = *CTX_data_scene(C);
  ViewLayer &view_layer = *CTX_data_view_layer(C);
  BKE_view_layer_synced_ensure(bmain, &scene, &view_layer);
  Object &ob = *BKE_view_layer_active_object_get(&view_layer);
  return object_sculpt_mode_exit(bmain, depsgraph, scene, ob);
}

static wmOperatorStatus sculpt_mode_toggle_exec(bContext *C, wmOperator *op)
{
  wmMsgBus *mbus = CTX_wm_message_bus(C);
  Main &bmain = *CTX_data_main(C);
  Depsgraph *depsgraph = CTX_data_depsgraph_on_load(C);
  Scene &scene = *CTX_data_scene(C);
  ToolSettings &ts = *scene.toolsettings;
  ViewLayer &view_layer = *CTX_data_view_layer(C);
  BKE_view_layer_synced_ensure(bmain, &scene, &view_layer);
  Object &ob = *BKE_view_layer_active_object_get(&view_layer);
  const eObjectMode mode_flag = OB_MODE_SCULPT;
  const bool is_mode_set = (ob.mode & mode_flag) != 0;

  if (!is_mode_set) {
    if (!object::mode_compat_set(C, &ob, eObjectMode(mode_flag), op->reports)) {
      return OPERATOR_CANCELLED;
    }
  }

  if (is_mode_set) {
    if (!object_sculpt_mode_exit(bmain, *depsgraph, scene, ob)) {
      BKE_report(op->reports, RPT_ERROR, "Cannot leave Sculpt Mode: layer changes could not be recorded");
      return OPERATOR_CANCELLED;
    }
  }
  else {
    if (depsgraph) {
      depsgraph = CTX_data_ensure_evaluated_depsgraph(C);
    }
    object_sculpt_mode_enter(bmain, *depsgraph, scene, ob, false, op->reports);
    BKE_paint_brushes_validate(&bmain, &ts.sculpt->paint);

    if (ob.mode & mode_flag) {
      Mesh *mesh = id_cast<Mesh *>(ob.data);
      /* Dyntopo adds its own undo step. */
      if ((mesh->flag & ME_SCULPT_DYNAMIC_TOPOLOGY) == 0) {
        /* Without this the memfile undo step is used,
         * while it works it causes lag when undoing the first undo step, see #71564. */
        wmWindowManager *wm = CTX_wm_manager(C);
        if (wm->op_undo_depth <= 1) {
          undo::push_enter_sculpt_mode(scene, ob, op);
          undo::push_end(ob);
        }
      }
    }
  }

  WM_event_add_notifier(C, NC_SCENE | ND_MODE, &scene);

  WM_msg_publish_rna_prop(mbus, &ob.id, &ob, Object, mode);

  WM_toolsystem_update_from_context_view3d(C);

  return OPERATOR_FINISHED;
}

static void SCULPT_OT_sculptmode_toggle(wmOperatorType *ot)
{
  ot->name = "Sculpt Mode";
  ot->idname = "SCULPT_OT_sculptmode_toggle";
  ot->description = "Toggle sculpt mode in 3D view";

  ot->exec = sculpt_mode_toggle_exec;
  ot->poll = ED_operator_object_active_editable_mesh_from_view_layer;

  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;
}

/** \} */

namespace mask {

/* -------------------------------------------------------------------- */
/** \name Mask By Color
 * \{ */

/**
 * #sculpt_mask_by_color_delta_get returns values in the (0,1) range that are used to generate the
 * mask based on the difference between two colors (the active color and the color of any other
 * vertex). Ideally, a threshold of 0 should mask only the colors that are equal to the active
 * color and threshold of 1 should mask all colors. In order to avoid artifacts and produce softer
 * falloffs in the mask, the MASK_BY_COLOR_SLOPE defines the size of the transition values between
 * masked and unmasked vertices. The smaller this value is, the sharper the generated mask is going
 * to be.
 */
#define MASK_BY_COLOR_SLOPE 0.25f

static float color_delta_get(const float3 &color_a,
                             const float3 &color_b,
                             const float threshold,
                             const bool invert)
{
  float len = math::distance(color_a, color_b);
  /* Normalize len to the (0, 1) range. */
  len = len / std::numbers::sqrt3_v<float>;

  if (len < threshold - MASK_BY_COLOR_SLOPE) {
    len = 1.0f;
  }
  else if (len >= threshold) {
    len = 0.0f;
  }
  else {
    len = (-len + threshold) / MASK_BY_COLOR_SLOPE;
  }

  if (invert) {
    return 1.0f - len;
  }
  return len;
}

static float final_mask_get(const float current_mask,
                            const float new_mask,
                            const bool invert,
                            const bool preserve_mask)
{
  if (preserve_mask) {
    if (invert) {
      return std::min(current_mask, new_mask);
    }
    return std::max(current_mask, new_mask);
  }
  return new_mask;
}

static void mask_by_color_contiguous_mesh(const Depsgraph &depsgraph,
                                          Object &object,
                                          const int vert,
                                          const float threshold,
                                          const bool invert,
                                          const bool preserve_mask)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Mesh &mesh = *id_cast<const Mesh *>(object.data);
  const GroupedSpan<int> vert_to_face_map = mesh.vert_to_face_map();
  const bke::AttributeAccessor attributes = mesh.attributes();
  const VArraySpan colors = *attributes.lookup_or_default<ColorGeometry4f>(
      mesh.active_color_attribute, bke::AttrDomain::Point, {});
  const float4 active_color = float4(colors[vert]);

  Array<float> new_mask(mesh.verts_num, invert ? 1.0f : 0.0f);

  flood_fill::FillDataMesh flood(mesh.verts_num);
  flood.add_initial(vert);

  flood.execute(object, vert_to_face_map, [&](int /*from_v*/, int to_v) {
    const float4 current_color = float4(colors[to_v]);

    float new_vertex_mask = color_delta_get(
        current_color.xyz(), active_color.xyz(), threshold, invert);
    new_mask[to_v] = new_vertex_mask;

    float len = math::distance(current_color.xyz(), active_color.xyz());
    len = len / std::numbers::sqrt3_v<float>;
    return len <= threshold;
  });

  IndexMaskMemory memory;
  const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);

  update_mask_mesh(
      depsgraph, object, node_mask, [&](MutableSpan<float> node_masks, const Span<int> verts) {
        for (const int i : verts.index_range()) {
          node_masks[i] = final_mask_get(node_masks[i], new_mask[verts[i]], invert, preserve_mask);
        }
      });
}

static void mask_by_color_full_mesh(const Depsgraph &depsgraph,
                                    Object &object,
                                    const int vert,
                                    const float threshold,
                                    const bool invert,
                                    const bool preserve_mask)
{
  const bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(object);
  const Mesh &mesh = *id_cast<const Mesh *>(object.data);
  const bke::AttributeAccessor attributes = mesh.attributes();
  const VArraySpan colors = *attributes.lookup_or_default<ColorGeometry4f>(
      mesh.active_color_attribute, bke::AttrDomain::Point, {});
  const float4 active_color = float4(colors[vert]);

  IndexMaskMemory memory;
  const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);

  update_mask_mesh(
      depsgraph, object, node_mask, [&](MutableSpan<float> node_masks, const Span<int> verts) {
        for (const int i : verts.index_range()) {
          const float4 current_color = float4(colors[verts[i]]);
          const float current_mask = node_masks[i];
          const float new_mask = color_delta_get(
              active_color.xyz(), current_color.xyz(), threshold, invert);
          node_masks[i] = final_mask_get(current_mask, new_mask, invert, preserve_mask);
        }
      });
}

static wmOperatorStatus mask_by_color(bContext *C, wmOperator *op, const float2 region_location)
{
  const Scene &scene = *CTX_data_scene(C);
  Depsgraph *depsgraph = CTX_data_depsgraph_pointer(C);
  Object &ob = *CTX_data_active_object(C);
  SculptSession &ss = *ob.runtime->sculpt_session;
  View3D *v3d = CTX_wm_view3d(C);

  {
    if (v3d && v3d->shading.type == OB_SOLID) {
      v3d->shading.color_type = V3D_SHADING_VERTEX_COLOR;
    }
  }

  const Base *base = CTX_data_active_base(C);
  if (!BKE_base_is_visible(v3d, base)) {
    return OPERATOR_CANCELLED;
  }

  ed::sculpt_paint::mask_overlay_check(*C, *op);

  /* Color data is not available in multi-resolution or dynamic topology. */
  if (!color_supported_check(scene, ob, op->reports)) {
    return OPERATOR_CANCELLED;
  }

  BKE_sculpt_update_object_for_edit(depsgraph, &ob, false);

  /* Tools that are not brushes do not have the brush gizmo to update the vertex as the mouse move,
   * so it needs to be updated here. */
  cursor_geometry_info_update(C, region_location, false);

  if (std::holds_alternative<std::monostate>(ss.active_vert())) {
    return OPERATOR_CANCELLED;
  }

  undo::push_begin(scene, ob, op);
  BKE_sculpt_color_layer_create_if_needed(&ob);

  const float threshold = RNA_float_get(op->ptr, "threshold");
  const bool invert = RNA_boolean_get(op->ptr, "invert");
  const bool preserve_mask = RNA_boolean_get(op->ptr, "preserve_previous_mask");

  const int active_vert = std::get<int>(ss.active_vert());
  if (RNA_boolean_get(op->ptr, "contiguous")) {
    mask_by_color_contiguous_mesh(*depsgraph, ob, active_vert, threshold, invert, preserve_mask);
  }
  else {
    mask_by_color_full_mesh(*depsgraph, ob, active_vert, threshold, invert, preserve_mask);
  }

  undo::push_end(ob);

  flush_update_done(C, ob, UpdateType::Mask);
  DEG_id_tag_update(&ob.id, ID_RECALC_GEOMETRY);

  return OPERATOR_FINISHED;
}

static wmOperatorStatus mask_by_color_exec(bContext *C, wmOperator *op)
{
  int2 mval;
  RNA_int_get_array(op->ptr, "location", mval);
  return mask_by_color(C, op, float2(mval[0], mval[1]));
}

static wmOperatorStatus mask_by_color_invoke(bContext *C, wmOperator *op, const wmEvent *event)
{
  RNA_int_set_array(op->ptr, "location", event->mval);
  return mask_by_color(C, op, float2(event->mval[0], event->mval[1]));
}

static void SCULPT_OT_mask_by_color(wmOperatorType *ot)
{
  ot->name = "Mask by Color";
  ot->idname = "SCULPT_OT_mask_by_color";
  ot->description = "Creates a mask based on the active color attribute";

  ot->invoke = mask_by_color_invoke;
  ot->exec = mask_by_color_exec;
  ot->poll = sculpt_mode_poll;

  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO | OPTYPE_DEPENDS_ON_CURSOR;

  ot->prop = RNA_def_boolean(
      ot->srna, "contiguous", false, "Contiguous", "Mask only contiguous color areas");

  ot->prop = RNA_def_boolean(ot->srna, "invert", false, "Invert", "Invert the generated mask");
  ot->prop = RNA_def_boolean(
      ot->srna,
      "preserve_previous_mask",
      false,
      "Preserve Previous Mask",
      "Preserve the previous mask and add or subtract the new one generated by the colors");

  RNA_def_float(ot->srna,
                "threshold",
                0.35f,
                0.0f,
                1.0f,
                "Threshold",
                "How much changes in color affect the mask generation",
                0.0f,
                1.0f);

  ot->prop = RNA_def_int_array(ot->srna,
                               "location",
                               2,
                               nullptr,
                               0,
                               SHRT_MAX,
                               "Location",
                               "Region coordinates of sampling",
                               0,
                               SHRT_MAX);
  RNA_def_property_flag(ot->prop, PROP_HIDDEN | PROP_SKIP_SAVE);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Mask from Cavity
 * \{ */

enum class ApplyMaskMode : int8_t {
  Mix,
  Multiply,
  Divide,
  Add,
  Subtract,
};

static EnumPropertyItem mix_modes[] = {
    {int(ApplyMaskMode::Mix), "MIX", ICON_NONE, "Mix", ""},
    {int(ApplyMaskMode::Multiply), "MULTIPLY", ICON_NONE, "Multiply", ""},
    {int(ApplyMaskMode::Divide), "DIVIDE", ICON_NONE, "Divide", ""},
    {int(ApplyMaskMode::Add), "ADD", ICON_NONE, "Add", ""},
    {int(ApplyMaskMode::Subtract), "SUBTRACT", ICON_NONE, "Subtract", ""},
    {0, nullptr, 0, nullptr, nullptr},
};

enum class MaskSettingsSource : int8_t { Operator, Scene, Brush };

static EnumPropertyItem settings_sources[] = {
    {int(MaskSettingsSource::Operator),
     "OPERATOR",
     ICON_NONE,
     "Operator",
     "Use settings from operator properties"},
    {int(MaskSettingsSource::Brush), "BRUSH", ICON_NONE, "Brush", "Use settings from brush"},
    {int(MaskSettingsSource::Scene), "SCENE", ICON_NONE, "Scene", "Use settings from scene"},
    {0, nullptr, 0, nullptr, nullptr}};

struct LocalData {
  Vector<float> mask;
  Vector<float> factors;
  Vector<float> new_mask;
};

static void calc_new_masks(const ApplyMaskMode mode,
                           const Span<float> node_mask,
                           const MutableSpan<float> new_mask)
{
  switch (mode) {
    case ApplyMaskMode::Mix:
      break;
    case ApplyMaskMode::Multiply:
      for (const int i : node_mask.index_range()) {
        new_mask[i] = node_mask[i] * new_mask[i];
      }
      break;
    case ApplyMaskMode::Divide:
      for (const int i : node_mask.index_range()) {
        new_mask[i] = new_mask[i] > 0.00001f ? node_mask[i] / new_mask[i] : 0.0f;
      }
      break;
    case ApplyMaskMode::Add:
      for (const int i : node_mask.index_range()) {
        new_mask[i] = node_mask[i] + new_mask[i];
      }
      break;
    case ApplyMaskMode::Subtract:
      for (const int i : node_mask.index_range()) {
        new_mask[i] = node_mask[i] - new_mask[i];
      }
      break;
  }
  mask::clamp_mask(new_mask);
}

static void apply_mask_mesh(const Depsgraph &depsgraph,
                            const Object &object,
                            const Span<bool> hide_vert,
                            const auto_mask::Cache &automasking,
                            const ApplyMaskMode mode,
                            const float factor,
                            const bke::pbvh::MeshNode &node,
                            LocalData &tls,
                            const MutableSpan<float> mask)
{
  const Span<int> verts = node.verts();

  tls.factors.resize(verts.size());
  const MutableSpan<float> factors = tls.factors;
  fill_factor_from_hide(hide_vert, verts, factors);
  scale_factors(factors, factor);

  tls.new_mask.resize(verts.size());
  const MutableSpan<float> new_mask = tls.new_mask;
  new_mask.fill(1.0f);
  auto_mask::calc_vert_factors(depsgraph, object, automasking, node, verts, new_mask);

  mask::invert_mask(new_mask);

  tls.mask.resize(verts.size());
  const MutableSpan<float> node_mask = tls.mask;
  gather_data_mesh(mask.as_span(), verts, node_mask);

  calc_new_masks(mode, node_mask, new_mask);
  mix_new_masks(new_mask, factors, node_mask);

  scatter_data_mesh(node_mask.as_span(), verts, mask);
}

static void apply_mask_grids(const Depsgraph &depsgraph,
                             Object &object,
                             const auto_mask::Cache &automasking,
                             const ApplyMaskMode mode,
                             const float factor,
                             const bke::pbvh::GridsNode &node,
                             LocalData &tls)
{
  SculptSession &ss = *object.runtime->sculpt_session;
  SubdivCCG &subdiv_ccg = *ss.subdiv_ccg;
  const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);

  const Span<int> grids = node.grids();
  const int grid_verts_num = grids.size() * key.grid_area;

  tls.factors.resize(grid_verts_num);
  const MutableSpan<float> factors = tls.factors;
  fill_factor_from_hide(subdiv_ccg, grids, factors);
  scale_factors(factors, factor);

  tls.new_mask.resize(grid_verts_num);
  const MutableSpan<float> new_mask = tls.new_mask;
  new_mask.fill(1.0f);
  auto_mask::calc_grids_factors(depsgraph, object, automasking, node, grids, new_mask);

  mask::invert_mask(new_mask);

  tls.mask.resize(grid_verts_num);
  const MutableSpan<float> node_mask = tls.mask;
  gather_mask_grids(subdiv_ccg, grids, node_mask);

  calc_new_masks(mode, node_mask, new_mask);
  mix_new_masks(new_mask, factors, node_mask);

  scatter_mask_grids(node_mask.as_span(), subdiv_ccg, grids);
}

static void apply_mask_bmesh(const Depsgraph &depsgraph,
                             Object &object,
                             const auto_mask::Cache &automasking,
                             const ApplyMaskMode mode,
                             const float factor,
                             bke::pbvh::BMeshNode &node,
                             LocalData &tls)
{
  const SculptSession &ss = *object.runtime->sculpt_session;
  const Set<BMVert *, 0> &verts = BKE_pbvh_bmesh_node_unique_verts(&node);

  tls.factors.resize(verts.size());
  const MutableSpan<float> factors = tls.factors;
  fill_factor_from_hide(verts, factors);
  scale_factors(factors, factor);

  tls.new_mask.resize(verts.size());
  const MutableSpan<float> new_mask = tls.new_mask;
  new_mask.fill(1.0f);
  auto_mask::calc_vert_factors(depsgraph, object, automasking, node, verts, new_mask);

  mask::invert_mask(new_mask);

  tls.mask.resize(verts.size());
  const MutableSpan<float> node_mask = tls.mask;
  gather_mask_bmesh(*ss.bm, verts, node_mask);

  calc_new_masks(mode, node_mask, new_mask);
  mix_new_masks(new_mask, factors, node_mask);

  scatter_mask_bmesh(node_mask.as_span(), *ss.bm, verts);
}

static void apply_mask_from_settings(const Depsgraph &depsgraph,
                                     Object &object,
                                     bke::pbvh::Tree &pbvh,
                                     const IndexMask &node_mask,
                                     const auto_mask::Cache &automasking,
                                     const ApplyMaskMode mode,
                                     const float factor)
{
  threading::EnumerableThreadSpecific<LocalData> all_tls;
  switch (pbvh.type()) {
    case bke::pbvh::Type::Mesh: {
      Mesh &mesh = *id_cast<Mesh *>(object.data);
      bke::MutableAttributeAccessor attributes = mesh.attributes_for_write();
      bke::SpanAttributeWriter mask = attributes.lookup_or_add_for_write_span<float>(
          ".sculpt_mask", bke::AttrDomain::Point);
      const VArraySpan hide_vert = *attributes.lookup<bool>(".hide_vert", bke::AttrDomain::Point);
      MutableSpan<bke::pbvh::MeshNode> nodes = pbvh.nodes<bke::pbvh::MeshNode>();
      node_mask.foreach_index(
          [&](const int i) {
            LocalData &tls = all_tls.local();
            apply_mask_mesh(
                depsgraph, object, hide_vert, automasking, mode, factor, nodes[i], tls, mask.span);
            bke::pbvh::node_update_mask_mesh(mask.span, nodes[i]);
          },
          exec_mode::grain_size(1));
      mask.finish();
      break;
    }
    case bke::pbvh::Type::Grids: {
      SubdivCCG &subdiv_ccg = *object.runtime->sculpt_session->subdiv_ccg;
      const CCGKey key = BKE_subdiv_ccg_key_top_level(subdiv_ccg);
      MutableSpan<float> masks = subdiv_ccg.masks;
      MutableSpan<bke::pbvh::GridsNode> nodes = pbvh.nodes<bke::pbvh::GridsNode>();
      node_mask.foreach_index(
          [&](const int i) {
            LocalData &tls = all_tls.local();
            apply_mask_grids(depsgraph, object, automasking, mode, factor, nodes[i], tls);
            bke::pbvh::node_update_mask_grids(key, masks, nodes[i]);
          },
          exec_mode::grain_size(1));
      break;
    }
    case bke::pbvh::Type::BMesh: {
      const int mask_offset = CustomData_get_offset_named(
          &object.runtime->sculpt_session->bm->vdata, CD_PROP_FLOAT, ".sculpt_mask");
      MutableSpan<bke::pbvh::BMeshNode> nodes = pbvh.nodes<bke::pbvh::BMeshNode>();
      node_mask.foreach_index(
          [&](const int i) {
            LocalData &tls = all_tls.local();
            apply_mask_bmesh(depsgraph, object, automasking, mode, factor, nodes[i], tls);
            bke::pbvh::node_update_mask_bmesh(mask_offset, nodes[i]);
          },
          exec_mode::grain_size(1));
      break;
    }
  }
}

static wmOperatorStatus mask_from_cavity_exec(bContext *C, wmOperator *op)
{
  const Scene &scene = *CTX_data_scene(C);
  Depsgraph *depsgraph = CTX_data_depsgraph_pointer(C);
  Object &ob = *CTX_data_active_object(C);
  const Sculpt &sd = *CTX_data_tool_settings(C)->sculpt;
  const Paint &paint = sd.paint;
  const Brush *brush = BKE_paint_brush_for_read(&sd.paint);

  const View3D *v3d = CTX_wm_view3d(C);
  const Base *base = CTX_data_active_base(C);
  if (!BKE_base_is_visible(v3d, base)) {
    return OPERATOR_CANCELLED;
  }

  MultiresModifierData *mmd = BKE_sculpt_multires_active(CTX_data_scene(C), &ob);
  BKE_sculpt_mask_layers_ensure(depsgraph, CTX_data_main(C), &ob, mmd);

  ed::sculpt_paint::mask_overlay_check(*C, *op);

  BKE_sculpt_update_object_for_edit(depsgraph, &ob, false);
  vert_random_access_ensure(ob);

  const ApplyMaskMode mode = ApplyMaskMode(RNA_enum_get(op->ptr, "mix_mode"));
  const float factor = RNA_float_get(op->ptr, "mix_factor");

  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(ob);

  IndexMaskMemory memory;
  const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);

  /* Set up automasking settings. */
  Paint scene_copy = dna::shallow_copy(sd.paint);
  /* We don't do a deep copy of the automasking settings, we simply need a new one so that the
   * canonical pointer isn't overwritten. */
  MeshAutomaskingSettings automasking_settings;
  scene_copy.mesh_automasking_settings = &automasking_settings;

  /* TODO: This pattern of recreating the scene / brush and using them as the "settings" is weak
   * and can cause hard to find bugs due to modifying actual data. This should be refactored to
   * take in a options struct */
  MaskSettingsSource src = MaskSettingsSource(RNA_enum_get(op->ptr, "settings_source"));
  switch (src) {
    case MaskSettingsSource::Operator:
      if (RNA_boolean_get(op->ptr, "invert")) {
        scene_copy.mesh_automasking_settings->flags = BRUSH_AUTOMASKING_CAVITY_INVERTED;
      }
      else {
        scene_copy.mesh_automasking_settings->flags = BRUSH_AUTOMASKING_CAVITY_NORMAL;
      }

      if (RNA_boolean_get(op->ptr, "use_curve")) {
        scene_copy.mesh_automasking_settings->flags |= BRUSH_AUTOMASKING_CAVITY_USE_CURVE;
      }

      scene_copy.mesh_automasking_settings->cavity_blur_steps = RNA_int_get(op->ptr, "blur_steps");
      scene_copy.mesh_automasking_settings->cavity_factor = RNA_float_get(op->ptr, "factor");

      scene_copy.mesh_automasking_settings->cavity_curve =
          paint.mesh_automasking_settings->cavity_curve_op;
      break;
    case MaskSettingsSource::Brush:
      if (brush) {
        scene_copy.mesh_automasking_settings->flags = brush->mesh_automasking_settings->flags;
        scene_copy.mesh_automasking_settings->cavity_factor =
            brush->mesh_automasking_settings->cavity_factor;
        scene_copy.mesh_automasking_settings->cavity_curve =
            brush->mesh_automasking_settings->cavity_curve;
        scene_copy.mesh_automasking_settings->cavity_blur_steps =
            brush->mesh_automasking_settings->cavity_blur_steps;

        /* Ensure only cavity masking is enabled. */
        scene_copy.mesh_automasking_settings->flags &= BRUSH_AUTOMASKING_CAVITY_ALL |
                                                       BRUSH_AUTOMASKING_CAVITY_USE_CURVE;
      }
      else {
        scene_copy.mesh_automasking_settings->flags = 0;
        BKE_report(op->reports, RPT_WARNING, "No active brush");

        return OPERATOR_CANCELLED;
      }

      break;
    case MaskSettingsSource::Scene:
      /* Ensure only cavity masking is enabled. */
      scene_copy.mesh_automasking_settings->flags &= BRUSH_AUTOMASKING_CAVITY_ALL |
                                                     BRUSH_AUTOMASKING_CAVITY_USE_CURVE;
      break;
  }

  /* Ensure cavity mask is actually enabled. */
  if (!(scene_copy.mesh_automasking_settings->flags & BRUSH_AUTOMASKING_CAVITY_ALL)) {
    scene_copy.mesh_automasking_settings->flags |= BRUSH_AUTOMASKING_CAVITY_NORMAL;
  }

  /* Create copy of brush with cleared automasking settings. */
  Brush brush_copy = dna::shallow_copy(*brush);
  MeshAutomaskingSettings brush_settings;
  brush_settings.flags = 0;
  brush_settings.boundary_edges_propagation_steps = 1;
  brush_settings.cavity_curve = scene_copy.mesh_automasking_settings->cavity_curve;

  brush_copy.mesh_automasking_settings = &brush_settings;
  /* Set a brush type that doesn't change topology so automasking isn't "disabled". */
  brush_copy.sculpt_brush_type = SCULPT_BRUSH_TYPE_SMOOTH;

  std::unique_ptr<auto_mask::Cache> automasking = auto_mask::cache_init(
      *depsgraph, scene_copy, &brush_copy, ob);

  if (!automasking) {
    return OPERATOR_CANCELLED;
  }

  undo::push_begin(scene, ob, op);
  undo::push_nodes(*depsgraph, ob, node_mask, undo::Type::Mask);

  automasking->calc_cavity_factor(*depsgraph, ob, node_mask);
  apply_mask_from_settings(*depsgraph, ob, pbvh, node_mask, *automasking, mode, factor);

  undo::push_end(ob);

  pbvh.tag_masks_changed(node_mask);
  flush_update_done(C, ob, UpdateType::Mask);
  tag_update_overlays(C);

  return OPERATOR_FINISHED;
}

static void mask_from_cavity_ui(bContext *C, wmOperator *op)
{
  ui::Layout &layout = *op->layout;
  Scene *scene = CTX_data_scene(C);
  Sculpt *sd = scene->toolsettings ? scene->toolsettings->sculpt : nullptr;

  layout.use_property_split_set(true);
  layout.use_property_decorate_set(false);
  MaskSettingsSource source = MaskSettingsSource(RNA_enum_get(op->ptr, "settings_source"));

  if (!sd) {
    source = MaskSettingsSource::Operator;
  }

  switch (source) {
    case MaskSettingsSource::Operator: {
      layout.prop(op->ptr, "mix_mode", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      layout.prop(op->ptr, "mix_factor", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      layout.prop(op->ptr, "factor", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      layout.prop(op->ptr, "blur_steps", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      layout.prop(op->ptr, "invert", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      layout.prop(op->ptr, "use_curve", UI_ITEM_NONE, std::nullopt, ICON_NONE);

      if (sd && RNA_boolean_get(op->ptr, "use_curve")) {
        PointerRNA sculpt_ptr = RNA_pointer_create_discrete(&scene->id, RNA_Sculpt, sd);
        template_curve_mapping(&layout,
                               &sculpt_ptr,
                               "automasking_cavity_curve_op",
                               'v',
                               false,
                               false,
                               false,
                               false,
                               false);
      }
      break;
    }
    case MaskSettingsSource::Brush:
    case MaskSettingsSource::Scene:
      layout.prop(op->ptr, "mix_mode", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      layout.prop(op->ptr, "mix_factor", UI_ITEM_NONE, std::nullopt, ICON_NONE);

      break;
  }
}

static void SCULPT_OT_mask_from_cavity(wmOperatorType *ot)
{
  ot->name = "Mask From Cavity";
  ot->idname = "SCULPT_OT_mask_from_cavity";
  ot->description = "Creates a mask based on the curvature of the surface";

  ot->ui = mask_from_cavity_ui;
  ot->exec = mask_from_cavity_exec;
  ot->poll = sculpt_mode_poll;

  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_enum(ot->srna, "mix_mode", mix_modes, int(ApplyMaskMode::Mix), "Mode", "Mix mode");
  RNA_def_float(ot->srna, "mix_factor", 1.0f, 0.0f, 5.0f, "Mix Factor", "", 0.0f, 1.0f);
  RNA_def_enum(ot->srna,
               "settings_source",
               settings_sources,
               int(MaskSettingsSource::Operator),
               "Settings",
               "Use settings from here");
  RNA_def_float(ot->srna,
                "factor",
                0.5f,
                0.0f,
                5.0f,
                "Factor",
                "The contrast of the cavity mask",
                0.0f,
                1.0f);
  RNA_def_int(ot->srna,
              "blur_steps",
              2,
              0,
              25,
              "Blur",
              "The number of times the cavity mask is blurred",
              0,
              25);
  RNA_def_boolean(ot->srna, "use_curve", false, "Custom Curve", "");
  RNA_def_boolean(ot->srna, "invert", false, "Cavity (Inverted)", "");
}

enum class MaskBoundaryMode : int8_t { Mesh, FaceSets };

static wmOperatorStatus mask_from_boundary_exec(bContext *C, wmOperator *op)
{
  Depsgraph *depsgraph = CTX_data_depsgraph_pointer(C);
  Object &ob = *CTX_data_active_object(C);
  const Sculpt &sd = *CTX_data_tool_settings(C)->sculpt;
  const Scene &scene = *CTX_data_scene(C);
  const Brush *brush = BKE_paint_brush_for_read(&sd.paint);

  const View3D *v3d = CTX_wm_view3d(C);
  const Base *base = CTX_data_active_base(C);
  if (!BKE_base_is_visible(v3d, base)) {
    return OPERATOR_CANCELLED;
  }

  MultiresModifierData *mmd = BKE_sculpt_multires_active(CTX_data_scene(C), &ob);
  BKE_sculpt_mask_layers_ensure(depsgraph, CTX_data_main(C), &ob, mmd);

  ed::sculpt_paint::mask_overlay_check(*C, *op);

  BKE_sculpt_update_object_for_edit(depsgraph, &ob, false);
  vert_random_access_ensure(ob);

  const ApplyMaskMode mode = ApplyMaskMode(RNA_enum_get(op->ptr, "mix_mode"));
  const float factor = RNA_float_get(op->ptr, "mix_factor");

  bke::pbvh::Tree &pbvh = *bke::object::pbvh_get(ob);

  IndexMaskMemory memory;
  const IndexMask node_mask = bke::pbvh::all_leaf_nodes(pbvh, memory);

  /* Set up automasking settings. */
  Paint scene_copy = dna::shallow_copy(sd.paint);
  /* We don't do a deep copy of the automasking settings, we simply need a new one so that the
   * canonical pointer isn't overwritten. */
  MeshAutomaskingSettings automasking_settings;
  scene_copy.mesh_automasking_settings = &automasking_settings;

  MaskSettingsSource src = MaskSettingsSource(RNA_enum_get(op->ptr, "settings_source"));
  switch (src) {
    case MaskSettingsSource::Operator: {
      const MaskBoundaryMode boundary_mode = MaskBoundaryMode(
          RNA_enum_get(op->ptr, "boundary_mode"));
      switch (boundary_mode) {
        case MaskBoundaryMode::Mesh:
          scene_copy.mesh_automasking_settings->flags = BRUSH_AUTOMASKING_BOUNDARY_EDGES;
          break;
        case MaskBoundaryMode::FaceSets:
          scene_copy.mesh_automasking_settings->flags = BRUSH_AUTOMASKING_BOUNDARY_FACE_SETS;
          break;
      }
      scene_copy.mesh_automasking_settings->boundary_edges_propagation_steps = RNA_int_get(
          op->ptr, "propagation_steps");
      break;
    }
    case MaskSettingsSource::Brush:
      if (brush) {
        scene_copy.mesh_automasking_settings->flags = brush->mesh_automasking_settings->flags;
        scene_copy.mesh_automasking_settings->boundary_edges_propagation_steps =
            brush->mesh_automasking_settings->boundary_edges_propagation_steps;

        scene_copy.mesh_automasking_settings->flags &= BRUSH_AUTOMASKING_BOUNDARY_EDGES |
                                                       BRUSH_AUTOMASKING_BOUNDARY_FACE_SETS;
      }
      else {
        scene_copy.mesh_automasking_settings->flags = 0;
        BKE_report(op->reports, RPT_WARNING, "No active brush");

        return OPERATOR_CANCELLED;
      }

      break;
    case MaskSettingsSource::Scene:
      scene_copy.mesh_automasking_settings->flags &= BRUSH_AUTOMASKING_BOUNDARY_EDGES |
                                                     BRUSH_AUTOMASKING_BOUNDARY_FACE_SETS;
      break;
  }

  /* Create copy of brush with cleared automasking settings. */
  Brush brush_copy = dna::shallow_copy(*brush);
  MeshAutomaskingSettings brush_settings;
  brush_settings.flags = 0;
  brush_settings.boundary_edges_propagation_steps = 1;
  /* Set a brush type that doesn't change topology so automasking isn't "disabled". */
  brush_copy.mesh_automasking_settings = &brush_settings;
  brush_copy.sculpt_brush_type = SCULPT_BRUSH_TYPE_SMOOTH;

  std::unique_ptr<auto_mask::Cache> automasking = auto_mask::cache_init(
      *depsgraph, scene_copy, &brush_copy, ob);

  if (!automasking) {
    return OPERATOR_CANCELLED;
  }

  undo::push_begin(scene, ob, op);
  undo::push_nodes(*depsgraph, ob, node_mask, undo::Type::Mask);

  apply_mask_from_settings(*depsgraph, ob, pbvh, node_mask, *automasking, mode, factor);

  undo::push_end(ob);

  pbvh.tag_masks_changed(node_mask);
  flush_update_done(C, ob, UpdateType::Mask);
  tag_update_overlays(C);

  return OPERATOR_FINISHED;
}

static void mask_from_boundary_ui(bContext *C, wmOperator *op)
{
  ui::Layout &layout = *op->layout;
  Scene *scene = CTX_data_scene(C);
  Sculpt *sd = scene->toolsettings ? scene->toolsettings->sculpt : nullptr;

  layout.use_property_split_set(true);
  layout.use_property_decorate_set(false);
  MaskSettingsSource source = MaskSettingsSource(RNA_enum_get(op->ptr, "settings_source"));

  if (!sd) {
    source = MaskSettingsSource::Operator;
  }

  switch (source) {
    case MaskSettingsSource::Operator: {
      layout.prop(op->ptr, "mix_mode", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      layout.prop(op->ptr, "mix_factor", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      layout.prop(op->ptr, "boundary_mode", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      layout.prop(op->ptr, "propagation_steps", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      break;
    }
    case MaskSettingsSource::Brush:
    case MaskSettingsSource::Scene:
      layout.prop(op->ptr, "mix_mode", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      layout.prop(op->ptr, "mix_factor", UI_ITEM_NONE, std::nullopt, ICON_NONE);
      break;
  }
}

static void SCULPT_OT_mask_from_boundary(wmOperatorType *ot)
{
  ot->name = "Mask From Boundary";
  ot->idname = "SCULPT_OT_mask_from_boundary";
  ot->description = "Creates a mask based on the boundaries of the surface";

  ot->ui = mask_from_boundary_ui;
  ot->exec = mask_from_boundary_exec;
  ot->poll = sculpt_mode_poll;

  ot->flag = OPTYPE_REGISTER | OPTYPE_UNDO;

  RNA_def_enum(ot->srna, "mix_mode", mix_modes, int(ApplyMaskMode::Mix), "Mode", "Mix mode");
  RNA_def_float(ot->srna, "mix_factor", 1.0f, 0.0f, 5.0f, "Mix Factor", "", 0.0f, 1.0f);
  RNA_def_enum(ot->srna,
               "settings_source",
               settings_sources,
               int(MaskSettingsSource::Operator),
               "Settings",
               "Use settings from here");

  static EnumPropertyItem mask_boundary_modes[] = {
      {int(MaskBoundaryMode::Mesh),
       "MESH",
       ICON_NONE,
       "Mesh",
       "Calculate the boundary mask based on disconnected mesh topology islands"},
      {int(MaskBoundaryMode::FaceSets),
       "FACE_SETS",
       ICON_NONE,
       "Face Sets",
       "Calculate the boundary mask between face sets"},
      {0, nullptr, 0, nullptr, nullptr}};

  RNA_def_enum(ot->srna,
               "boundary_mode",
               mask_boundary_modes,
               int(MaskBoundaryMode::Mesh),
               "Mode",
               "Boundary type to mask");
  RNA_def_int(ot->srna, "propagation_steps", 1, 1, 20, "Propagation Steps", "", 1, 20);
}

/** \} */

}  // namespace mask

void SCULPT_OT_draw_transport_activate_v03(wmOperatorType *ot);


/* Opt-in, read-only probe for regression fixtures. No mesh/undo/mode changes. */
static wmOperatorStatus reference_geometry_audit_exec(bContext *C, wmOperator * /*op*/)
{
  const char *path = std::getenv("BLENDER_SCULPT_REFERENCE_AUDIT_PATH");
  if (!path || !path[0]) { return OPERATOR_CANCELLED; }
  Object *object = CTX_data_active_object(C);
  if (!object || !object->runtime->sculpt_session) { return OPERATOR_CANCELLED; }
  const SculptSession &ss = *object->runtime->sculpt_session;
  FILE *file = std::fopen(path, "wb");
  if (!file) { return OPERATOR_CANCELLED; }
  std::fprintf(file, "{\"pivot\":[%.9g,%.9g,%.9g],\"positions\":[",
                double(ss.pivot_pos.x), double(ss.pivot_pos.y), double(ss.pivot_pos.z));
  bool first = true;
  const auto emit = [&](const float3 &co) {
    std::fprintf(file, "%s[%.9g,%.9g,%.9g]", first ? "" : ",", double(co.x), double(co.y), double(co.z));
    first = false;
  };
  int edges = 0, faces = 0;
  if (ss.bm) {
    BMIter iterator; BMVert *vertex;
    BM_ITER_MESH(vertex, &iterator, ss.bm, BM_VERTS_OF_MESH) { emit(float3(vertex->co)); }
    edges = ss.bm->totedge; faces = ss.bm->totface;
  }
  else if (ss.subdiv_ccg) {
    for (const float3 &co : ss.subdiv_ccg->positions) { emit(co); }
  }
  else {
    for (const float3 &co : bke::pbvh::vert_positions_eval(*CTX_data_ensure_evaluated_depsgraph(C), *object)) { emit(co); }
    const Mesh &mesh = *id_cast<Mesh *>(object->data); edges = mesh.edges_num; faces = mesh.faces_num;
  }
  std::fprintf(file, "],\"edges\":%d,\"faces\":%d,\"mask_hash\":", edges, faces);
  MultiresAuditHash mask_hash;
  if (ss.subdiv_ccg) { for (const float value : ss.subdiv_ccg->masks) mask_hash.scalar(value); }
  std::fprintf(file, "\"%llu\",\"layer_hashes\":[", static_cast<unsigned long long>(mask_hash.value));
  bool first_layer = true;
  if (MultiresModifierData *mmd = sculpt_multires_layer_modifier(*object)) {
    for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
      const MultiresAuditHash hash = multires_audit_disps(layer.disps, layer.grids_num);
      std::fprintf(file, "%s\"%llu\"", first_layer ? "" : ",", static_cast<unsigned long long>(hash.value));
      first_layer = false;
    }
  }
  std::fprintf(file, "]}");
  const bool failed = std::ferror(file); std::fclose(file);
  return failed ? OPERATOR_CANCELLED : OPERATOR_FINISHED;
}
static void SCULPT_OT_reference_geometry_audit(wmOperatorType *ot)
{
  ot->name = "Reference Geometry Audit";
  ot->idname = "SCULPT_OT_reference_geometry_audit";
  ot->exec = reference_geometry_audit_exec;
  ot->poll = sculpt_mode_poll;
  ot->flag = OPTYPE_INTERNAL;
}

#include "sculpt_reference_parameterize_preview.hh"

void operatortypes_sculpt()
{
  WM_operatortype_append(SCULPT_OT_facesets_brush_activate_v05);
  WM_operatortype_append(OBJECT_OT_facesets_brush_export_v05);
  WM_operatortype_append(OBJECT_OT_facesets_dense_prepare_v06d);
  WM_operatortype_append(OBJECT_OT_facesets_dense_l0_assign_v06d);
  WM_operatortype_append(SCULPT_OT_facesets_region_assign_v04);
  WM_operatortype_append(OBJECT_OT_facesets_region_audit_v04);
  WM_operatortype_append(OBJECT_OT_facesets_mixed_seed_v03);
  WM_operatortype_append(OBJECT_OT_facesets_mixed_audit_v03);
  WM_operatortype_append(SCULPT_OT_facesets_rebuild_l0_assign_v02);
  WM_operatortype_append(OBJECT_OT_facesets_rebuild_l0_assign_v01);
  WM_operatortype_append(OBJECT_OT_facesets_rebuild_l0_audit_v01);
  WM_operatortype_append(SCULPT_OT_brush_stroke);
  WM_operatortype_append(SCULPT_OT_reference_geometry_audit);
  WM_operatortype_append(SCULPT_OT_reference_harmonic_solve_preview);
  WM_operatortype_append(SCULPT_OT_draw_transport_activate_v03);
  WM_operatortype_append(SCULPT_OT_sculptmode_toggle);
  WM_operatortype_append(SCULPT_OT_set_persistent_base);
  WM_operatortype_append(dyntopo::SCULPT_OT_dynamic_topology_toggle);
  WM_operatortype_append(SCULPT_OT_optimize);
  WM_operatortype_append(SCULPT_OT_symmetrize);
  WM_operatortype_append(dyntopo::SCULPT_OT_detail_flood_fill);
  WM_operatortype_append(dyntopo::SCULPT_OT_sample_detail_size);
  WM_operatortype_append(filter::SCULPT_OT_mesh_filter);
  WM_operatortype_append(mask::SCULPT_OT_mask_filter);
  WM_operatortype_append(SCULPT_OT_set_pivot_position);
  WM_operatortype_append(SCULPT_OT_multires_layer_add);
  WM_operatortype_append(SCULPT_OT_multires_layer_commit);
  WM_operatortype_append(SCULPT_OT_multires_layer_snapshot);
  WM_operatortype_append(SCULPT_OT_multires_base_capture);
  WM_operatortype_append(SCULPT_OT_multires_base_fingerprint);
  WM_operatortype_append(SCULPT_OT_multires_geometry_probe_t151);
  WM_operatortype_append(SCULPT_OT_multires_undo_refusal_probe_audit04);
  WM_operatortype_append(SCULPT_OT_multires_dependency_probe_t1532);
  WM_operatortype_append(SCULPT_OT_multires_rc2_pending_probe);
  WM_operatortype_append(SCULPT_OT_multires_rc2_clean_rebuild_probe);
  WM_operatortype_append(SCULPT_OT_multires_rc2_channels_probe);
  WM_operatortype_append(SCULPT_OT_multires_rc2_original_rehearsal);
  WM_operatortype_append(SCULPT_OT_multires_merge_visible_to_base);
  WM_operatortype_append(SCULPT_OT_multires_polypaint_attribute);
  WM_operatortype_append(color::SCULPT_OT_polypaint_blur_probe_v01);
  WM_operatortype_append(SCULPT_OT_multires_polypaint_uv_bake_v01);
  WM_operatortype_append(SCULPT_OT_multires_texture_displacement_bake);
  WM_operatortype_append(SCULPT_OT_multires_shrinkwrap_bake);
  WM_operatortype_append(SCULPT_OT_multires_detail_transfer_import_v01);
  WM_operatortype_append(SCULPT_OT_multires_layer_delete);
  WM_operatortype_append(SCULPT_OT_multires_layer_duplicate);
  WM_operatortype_append(SCULPT_OT_multires_detail_symmetrize_preview);
  WM_operatortype_append(SCULPT_OT_multires_sym01_snapshot_probe);
  WM_operatortype_append(SCULPT_OT_sym01_dyntopo_snapshot_probe);
  WM_operatortype_append(SCULPT_OT_multires_layer_set_active);
  WM_operatortype_append(SCULPT_OT_multires_layer_group_create);
  WM_operatortype_append(SCULPT_OT_multires_layer_group_add_active);
  WM_operatortype_append(SCULPT_OT_multires_layer_group_rename);
  WM_operatortype_append(SCULPT_OT_multires_layer_group_move);
  WM_operatortype_append(SCULPT_OT_multires_layer_group_dissolve);
  WM_operatortype_append(SCULPT_OT_multires_layer_group_delete);
  WM_operatortype_append(SCULPT_OT_multires_layer_group_merge);
  WM_operatortype_append(SCULPT_OT_multires_layer_group_with_below);
  WM_operatortype_append(SCULPT_OT_multires_layer_group_remove);
  WM_operatortype_append(SCULPT_OT_multires_layer_group_visibility);
  WM_operatortype_append(SCULPT_OT_multires_layer_group_collapse);
  WM_operatortype_append(SCULPT_OT_multires_layer_move);
  WM_operatortype_append(SCULPT_OT_multires_layer_merge);
  WM_operatortype_append(SCULPT_OT_multires_layer_flatten);
  WM_operatortype_append(SCULPT_OT_multires_layer_solo);
  WM_operatortype_append(face_set::SCULPT_OT_face_sets_create);
  WM_operatortype_append(SCULPT_OT_multires_face_sets_audit);
  WM_operatortype_append(undo::SCULPT_OT_undo_memory_audit_v01);
  WM_operatortype_append(SCULPT_OT_multires_face_sets_from_base);
  WM_operatortype_append(face_set::SCULPT_OT_face_set_change_visibility); /* HR tools V02 */
  WM_operatortype_append(face_set::SCULPT_OT_multires_face_sets_hr_pick);
  WM_operatortype_append(face_set::SCULPT_OT_multires_face_sets_hr_boundary_drag);
  WM_operatortype_append(face_set::SCULPT_OT_multires_face_sets_hr_mask);
  WM_operatortype_append(face_set::SCULPT_OT_multires_face_sets_hr_state);
  WM_operatortype_append(face_set::SCULPT_OT_multires_hr_extract_v05);
  WM_operatortype_append(face_set::SCULPT_OT_face_sets_randomize_colors);
  WM_operatortype_append(face_set::SCULPT_OT_face_sets_init);
  WM_operatortype_append(face_set::SCULPT_OT_face_sets_edit);
  WM_operatortype_append(cloth::SCULPT_OT_cloth_filter);
  WM_operatortype_append(face_set::SCULPT_OT_face_set_lasso_gesture);
  WM_operatortype_append(face_set::SCULPT_OT_face_set_box_gesture);
  WM_operatortype_append(face_set::SCULPT_OT_face_set_line_gesture);
  WM_operatortype_append(face_set::SCULPT_OT_face_set_polyline_gesture);
  WM_operatortype_append(trim::SCULPT_OT_trim_box_gesture);
  WM_operatortype_append(trim::SCULPT_OT_trim_lasso_gesture);
  WM_operatortype_append(trim::SCULPT_OT_trim_line_gesture);
  WM_operatortype_append(trim::SCULPT_OT_trim_polyline_gesture);
  WM_operatortype_append(project::SCULPT_OT_project_line_gesture);

  WM_operatortype_append(color::SCULPT_OT_color_filter);
  WM_operatortype_append(mask::SCULPT_OT_mask_by_color);
  WM_operatortype_append(dyntopo::SCULPT_OT_dyntopo_detail_size_edit);
  WM_operatortype_append(mask::SCULPT_OT_mask_init);

  WM_operatortype_append(expand::SCULPT_OT_expand);
  WM_operatortype_append(mask::SCULPT_OT_mask_from_cavity);
  WM_operatortype_append(mask::SCULPT_OT_mask_from_boundary);
  WM_operatortype_append(SCULPT_OT_paint_mask_extract);
  WM_operatortype_append(SCULPT_OT_face_set_extract);
  WM_operatortype_append(SCULPT_OT_paint_mask_slice);
}

void keymap_sculpt(wmKeyConfig *keyconf)
{
  filter::modal_keymap(keyconf);
}

}  // namespace blender::ed::sculpt_paint
