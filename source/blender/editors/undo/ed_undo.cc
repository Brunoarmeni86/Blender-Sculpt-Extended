/* SPDX-FileCopyrightText: 2004 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup edundo
 */

#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <cmath>
#include <string>
#include <utility>

#include "CLG_log.h"

#include "DNA_object_types.h"
#include "DNA_modifier_types.h"
#include "DNA_scene_types.h"

#include "BLI_listbase.h"
#include "BLI_memory_utils.hh"
#include "BLI_time.h"
#include "BLI_vector.hh"
#include "BLI_utildefines.h"

#include "BKE_blender_undo.hh"
#include "BKE_callbacks.hh"
#include "BKE_context.hh"
#include "BKE_global.hh"
#include "BKE_layer.hh"
#include "BKE_main.hh"
#include "BKE_mesh.hh"
#include "BKE_object_types.hh"
#include "BKE_paint_types.hh"
#include "BKE_subdiv_ccg.hh"
#include "BKE_multires.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "../../depsgraph/DEG_depsgraph.hh"
#include "BKE_paint.hh"
#include "BKE_report.hh"
#include "BKE_scene.hh"
#include "BKE_screen.hh"
#include "BKE_undo_system.hh"
#include "BKE_workspace.hh"

#include "BLO_blend_validate.hh"

#include "ED_asset.hh"
#include "ED_gpencil_legacy.hh"
#include "ED_object.hh"
#include "ED_outliner.hh"
#include "ED_render.hh"
#include "ED_screen.hh"
#include "ED_sculpt.hh"
#include "ED_undo.hh"

#include "WM_api.hh"
#include "WM_toolsystem.hh"
#include "WM_types.hh"

#include "RNA_access.hh"
#include "RNA_define.hh"
#include "RNA_enum_types.hh"
#include "undo_intern.hh"

namespace blender {

/** We only need this locally. */
static CLG_LogRef LOG = {"undo"};

/* -------------------------------------------------------------------- */
/** \name Generic Undo System Access
 *
 * Non-operator undo editor functions.
 * \{ */

bool ED_undo_is_state_valid(bContext *C)
{
  wmWindowManager *wm = CTX_wm_manager(C);

  /* Currently only checks matching begin/end calls. */
  if (wm->runtime->undo_stack == nullptr) {
    /* No undo stack is valid, nothing to do. */
    return true;
  }
  if (wm->runtime->undo_stack->group_level != 0) {
    /* If this fails #ED_undo_grouped_begin, #ED_undo_grouped_end calls don't match. */
    return false;
  }
  if (wm->runtime->undo_stack->step_active != nullptr) {
    if (wm->runtime->undo_stack->step_active->skip == true) {
      /* Skip is only allowed between begin/end calls,
       * a state that should never happen in main event loop. */
      return false;
    }
  }
  return true;
}

void ED_undo_group_begin(bContext *C)
{
  wmWindowManager *wm = CTX_wm_manager(C);
  BKE_undosys_stack_group_begin(wm->runtime->undo_stack);
}

void ED_undo_group_end(bContext *C)
{
  wmWindowManager *wm = CTX_wm_manager(C);
  BKE_undosys_stack_group_end(wm->runtime->undo_stack);
}

/* SCULPT_LAYER_UNDO_CONTROLS_V36: main-thread action boundary only. */
bool ED_undo_sculpt_controls_begin(bContext *C)
{
  const char *enabled = std::getenv("BLENDER_SCULPT_LAYER_UNDO_CONTROLS");
  if (!enabled || enabled[0] != '1' || U.undosteps <= 0 ||
      !(U.uiflag & USER_GLOBALUNDO))
  {
    return false;
  }
  wmWindowManager *wm = CTX_wm_manager(C);
  Object *ob = CTX_data_active_object(C);
  if (!wm || wm->op_undo_depth != 0 || !ob || ob->type != OB_MESH ||
      !(ob->mode & OB_MODE_SCULPT) || ob->id.lib)
  {
    return false;
  }
  bool has_layers = false;
  for (const ModifierData &md : ob->modifiers) {
    if (md.type == eModifierType_Multires) {
      const auto &mmd = *reinterpret_cast<const MultiresModifierData *>(&md);
      has_layers |= !mmd.sculpt_layers.is_empty();
    }
  }
  UndoStack *ustack = wm->runtime->undo_stack;
  if (!has_layers || !BKE_undosys_sculpt_step_pair_memfile(ustack, C)) {
    return false;
  }
  const char *trace = std::getenv("BLENDER_LAYER_RESP_TRACE");
  if (trace && trace[0] && trace[0] != '0') {
    std::printf("[LAYER_UNDO_CONTROLS] v=36 mode=PAIR action=%s redo_preserved=%d\n",
                ustack->step_active->name, ustack->step_active->next != nullptr);
  }
  return true;
}

bool ED_undo_layered_separate_begin(bContext *C)
{
  wmWindowManager *wm = CTX_wm_manager(C);
  if (!wm || !wm->runtime || wm->op_undo_depth != 1 || U.undosteps < 2 ||
      !(U.uiflag & USER_GLOBALUNDO))
  {
    return false;
  }
  UndoStack *ustack = wm->runtime->undo_stack;
  if (!BKE_undosys_editmesh_step_pair_memfile(ustack, C)) return false;
  if (!ED_memfile_mark_separate_edit(C, ustack->step_active)) {
    std::fprintf(stderr, "[BSE_SEPARATE_EDIT_RESTORE] pre_mark=0\n");
    return false;
  }
  std::fprintf(stderr, "[BSE_SEPARATE_UNDO] pre_memfile=1 publish=0\n");
  return true;
}

bool ED_undo_layered_separate_commit(bContext *C, const char *name, bool inject_late_failure)
{
  wmWindowManager *wm = CTX_wm_manager(C);
  if (!G.background || !wm || !wm->runtime || wm->op_undo_depth != 1 ||
      U.undosteps < 2 || U.undomemory != 0 || !(U.uiflag & USER_GLOBALUNDO))
    return false;
  UndoStack *stack = wm->runtime->undo_stack;
  /* Do not trim history on this bounded path; require room for the post step. */
  if (!stack || stack->steps.count() >= U.undosteps) return false;
  return ED_memfile_separate_commit(C, name, inject_late_failure);
}

static void ed_undo_push_typed(bContext *C, const char *str, const UndoType *forced_type,
                               ReportList *reports)
{
  /* Trace the cost outside the Commit operator as well: it includes editor
   * flush, Undo encoding and memory limits. Do not change Undo semantics. */
  const char *trace_env = std::getenv("BLENDER_LAYER_RESP_TRACE");
  const bool trace_commit = trace_env && trace_env[0] && trace_env[0] != '0' && str &&
                            (std::strcmp(str, "Commit Pending Layer Changes") == 0 ||
                             std::strcmp(str, "Sculpt Commit Refresh Test") == 0);
  const double trace_start = trace_commit ? BLI_time_now_seconds() : 0.0;
  BLI_SCOPED_DEFER([&]() {
    if (trace_commit) {
      std::printf("[LAYER_COMMIT_UNDO_PUSH] total=%.3fms action=%s\n",
                  (BLI_time_now_seconds() - trace_start) * 1000.0, str);
      std::fflush(stdout);
    }
  });
  CLOG_INFO(&LOG, "Push '%s'", str);
  WM_file_tag_modified();

  wmWindowManager *wm = CTX_wm_manager(C);
  const bool separate_post = forced_type && forced_type == BKE_UNDOSYS_TYPE_MEMFILE;
  const auto separate_post_failure = [&]() {
    BKE_report(reports, RPT_ERROR, "Separate changed the scene but its global Undo checkpoint failed");
    std::fprintf(stderr, "[BSE_SEPARATE_UNDO] post_memfile=0\n");
  };
  if (separate_post) {
    /* A paired visible pre-state must still be the active predecessor.
     * Never fall through to a native Edit step or silently skip a forced post-state.
     * This is a diagnostic failure boundary, not a scene rollback. */
    UndoStack *stack = wm && wm->runtime ? wm->runtime->undo_stack : nullptr;
    if (!stack || !stack->step_active || stack->step_init || stack->group_level != 0 ||
        stack->step_active->skip || stack->step_active->type != BKE_UNDOSYS_TYPE_MEMFILE ||
        U.undosteps < 2 || !(U.uiflag & USER_GLOBALUNDO))
    {
      separate_post_failure();
      return;
    }
  }
  if (G.background) {
    /* Python developers may have explicitly created the undo stack in background mode,
     * otherwise allow it to be nullptr, see: #60934.
     * Otherwise it must never be nullptr, even when undo is disabled. */
    if (wm->runtime->undo_stack == nullptr) {
      return;
    }
  }

  int steps = U.undosteps;

  /* Ensure steps that have been initialized are always pushed,
   * even when undo steps are zero.
   *
   * Note that some modes (paint, sculpt) initialize an undo step before an action runs,
   * then accumulate changes there, or restore data from it in the case of 2D painting.
   *
   * For this reason we need to handle the undo step even when undo steps is set to zero.
   */
  if ((steps <= 0) && wm->runtime->undo_stack->step_init != nullptr) {
    steps = 1;
  }
  if (steps <= 0) {
    return;
  }

  eUndoPushReturn push_retval;
  double trace_phase_start = trace_commit ? BLI_time_now_seconds() : 0.0;
  const auto trace_phase = [&](const char *phase) {
    if (trace_commit) {
      const double now = BLI_time_now_seconds();
      std::printf("[LAYER_COMMIT_UNDO_PHASE] phase=%s ms=%.3f\n",
                  phase, (now - trace_phase_start) * 1000.0);
      std::fflush(stdout);
      trace_phase_start = now;
    }
  };

  UndoStack *ustack = wm->runtime->undo_stack;
  const UndoType *ut = forced_type ? forced_type : BKE_undosys_step_push_type(ustack, C);
  if (!ut) {
    return;
  }
  const bool defer_limits = !ustack->step_init && ustack->group_level == 0 &&
                            ut == BKE_UNDOSYS_TYPE_MEMFILE;
  /* Retain legacy ordering for initialized and grouped/non-MemFile steps.
   * For standalone MemFile, keep the old history intact during encoding,
   * even when a preference was just lowered or the stack is at capacity. */
  if (!defer_limits && ustack->step_active && !ustack->step_active->next) {
    BKE_undosys_stack_limit_steps_and_memory(ustack, steps - 1, 0);
  }
  trace_phase("pre_limit");

  const char *retry_probe = separate_post ? std::getenv(
      "BLENDER_MULTIRES_SEPARATE_POST_RETRY_V01") : nullptr;
  if (retry_probe && std::strcmp(retry_probe, "1") == 0) {
    push_retval = ED_memfile_separate_post_retry_probe(C, str);
  }
  else {
    push_retval = BKE_undosys_step_push_with_type(ustack, C, str, ut);
  }
  trace_phase("encode");

  const bool encoded = (push_retval & UNDO_PUSH_RET_SUCCESS) != 0;
  if (separate_post) {
    if (encoded && ED_memfile_mark_separate_edit(C, ustack->step_active)) {
      std::fprintf(stderr, "[BSE_SEPARATE_UNDO] post_memfile=1\n");
    }
    else {
      /* A failed post encode is not a successful Undo transaction. The
       * operation has already happened; report instead of claiming rollback. */
      separate_post_failure();
    }
  }
  if (defer_limits && encoded) {
    /* New step is linked and now owns/references its chunks. The existing
     * oldest-first limiter transfers shared-buffer ownership as usual.
     * Count includes the newly committed step, hence steps, not steps-1. */
    BKE_undosys_stack_limit_steps_and_memory(ustack, steps, 0);
  }
  if ((!defer_limits || encoded) && U.undomemory != 0) {
    const size_t memory_limit = size_t(U.undomemory) * 1024 * 1024;
    BKE_undosys_stack_limit_steps_and_memory(ustack, -1, memory_limit);
  }
  trace_phase("memory_limit");

  if (CLOG_CHECK(&LOG, CLG_LEVEL_DEBUG)) {
    BKE_undosys_print(wm->runtime->undo_stack);
  }

  if (push_retval & UNDO_PUSH_RET_OVERRIDE_CHANGED) {
    WM_main_add_notifier(NC_WM | ND_LIB_OVERRIDE_CHANGED, nullptr);
  }
}

void ED_undo_push(bContext *C, const char *str)
{
  ed_undo_push_typed(C, str, nullptr, nullptr);
}

/**
 * Common pre management of undo/redo (killing all running jobs, calling pre handlers, etc.).
 */
static void ed_undo_step_pre(bContext *C,
                             wmWindowManager *wm,
                             const enum eUndoStepDir undo_dir,
                             ReportList *reports)
{
  BLI_assert(ELEM(undo_dir, STEP_UNDO, STEP_REDO));

  Main *bmain = CTX_data_main(C);
  Scene *scene = CTX_data_scene(C);

  /* undo during jobs are running can easily lead to freeing data using by jobs,
   * or they can just lead to freezing job in some other cases */
  WM_jobs_kill_all(wm);

  if (G.debug & G_DEBUG_IO) {
    if (bmain->lock != nullptr) {
      BKE_report(
          reports, RPT_DEBUG, "Checking validity of current .blend file *BEFORE* undo step");
      BLO_main_validate_libraries(bmain, reports);
    }
  }

  /* App-Handlers (pre). */
  {
    /* NOTE: ignore grease pencil for now. */
    wm->op_undo_depth++;
    BKE_callback_exec_id(
        bmain, &scene->id, (undo_dir == STEP_UNDO) ? BKE_CB_EVT_UNDO_PRE : BKE_CB_EVT_REDO_PRE);
    wm->op_undo_depth--;
  }
}

/**
 * Common post management of undo/redo (calling post handlers, adding notifiers etc.).
 *
 * \note Also check #undo_history_exec in bottom if you change notifiers.
 */
static void ed_undo_step_post(bContext *C,
                              wmWindowManager *wm,
                              const enum eUndoStepDir undo_dir,
                              ReportList *reports)
{
  using namespace blender::ed;
  BLI_assert(ELEM(undo_dir, STEP_UNDO, STEP_REDO));

  Main *bmain = CTX_data_main(C);
  Scene *scene = CTX_data_scene(C);

  /* App-Handlers (post). */
  {
    wm->op_undo_depth++;
    BKE_callback_exec_id(
        bmain, &scene->id, (undo_dir == STEP_UNDO) ? BKE_CB_EVT_UNDO_POST : BKE_CB_EVT_REDO_POST);
    wm->op_undo_depth--;
  }

  if (G.debug & G_DEBUG_IO) {
    if (bmain->lock != nullptr) {
      BKE_report(reports, RPT_INFO, "Checking validity of current .blend file *AFTER* undo step");
      BLO_main_validate_libraries(bmain, reports);
    }
  }

  /* Undo/redo may have invalidated a lot of data, ensure UI has also been fully updated before
   * handling next events. */
  WM_event_handling_break(*C);

  WM_event_add_notifier(C, NC_WINDOW, nullptr);
  WM_event_add_notifier(C, NC_WM | ND_UNDO, nullptr);

  WM_toolsystem_refresh_active(C);
  WM_toolsystem_refresh_screen_all(bmain);

  asset::list::storage_tag_main_data_dirty();

  if (CLOG_CHECK(&LOG, CLG_LEVEL_DEBUG)) {
    BKE_undosys_print(wm->runtime->undo_stack);
  }
}

/**
 * Undo or redo one step from current active one.
 * May undo or redo several steps at once only if the target step is a 'skipped' one.
 * The target step will be the one immediately before or after the active one.
 */
/* SCULPT_LAYER_UNDO_BOUNDARY_V1
 * Sculpt-mode layer controls do not create property undo steps. Preserve them
 * across the entire operation, including Memfile decode and post callbacks.
 * Never retain ID/layer pointers across undo: identities are checked again.
 * Coordinate undo remains the responsibility of Undo Frame v1. */
struct SculptLayerBoundaryItem {
  std::string name;
  float strength;
  bool visible;
};
struct SculptLayerBoundaryModifier {
  std::string name;
  int level;
  int top_level;
  int active;
  Vector<SculptLayerBoundaryItem> layers;
};
struct SculptLayerBoundaryState {
  std::string object_name;
  int verts_num = 0;
  int corners_num = 0;
  Vector<SculptLayerBoundaryModifier> modifiers;
};

static SculptLayerBoundaryState sculpt_layer_boundary_capture(bContext *C)
{
  SculptLayerBoundaryState state;
  const char *env = std::getenv("BLENDER_SCULPT_LAYER_UNDO_BOUNDARY");
  const char *frame = std::getenv("BLENDER_SCULPT_LAYER_UNDO_FRAME");
  const char *ui = std::getenv("BLENDER_SCULPT_LAYER_UI_UNDO");
  const char *metadata = std::getenv("BLENDER_SCULPT_LAYER_UNDO_METADATA");
  if (!env || env[0] != '1' || !frame || frame[0] != '1' ||
      (ui && ui[0] == '1') || (metadata && metadata[0] == '1'))
  {
    return state;
  }
  Object *ob = CTX_data_active_object(C);
  if (!ob || ob->type != OB_MESH || !(ob->mode & OB_MODE_SCULPT) || ob->id.lib) {
    return state;
  }
  const Mesh &mesh = *id_cast<const Mesh *>(ob->data);
  state.object_name = ob->id.name;
  state.verts_num = mesh.verts_num;
  state.corners_num = mesh.corners_num;
  for (const ModifierData &md : ob->modifiers) {
    if (md.type != eModifierType_Multires) {
      continue;
    }
    const auto &mmd = *reinterpret_cast<const MultiresModifierData *>(&md);
    if (mmd.sculpt_layers.is_empty()) {
      continue;
    }
    SculptLayerBoundaryModifier saved;
    saved.name = md.name;
    saved.level = mmd.sculptlvl;
    saved.top_level = mmd.totlvl;
    saved.active = mmd.sculpt_layer_active;
    for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
      saved.layers.append({layer.name, layer.strength,
                           (layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0});
    }
    state.modifiers.append(std::move(saved));
  }
  return state;
}

static void sculpt_layer_boundary_restore(bContext *C, const SculptLayerBoundaryState &state)
{
  if (state.modifiers.is_empty()) {
    return;
  }
  const auto report_skip = [](const char *reason) {
    std::printf("[LAYER_UNDO_BOUNDARY] mode=SKIP reason=%s\n", reason);
  };
  Main *bmain = CTX_data_main(C);
  Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  if (!bmain || !scene || !view_layer) {
    report_skip("CONTEXT_CHANGED");
    return;
  }
  BKE_view_layer_synced_ensure(*bmain, scene, view_layer);
  Object *ob = BKE_view_layer_active_object_get(view_layer);
  if (!ob || ob->id.name != state.object_name || ob->type != OB_MESH ||
      !(ob->mode & OB_MODE_SCULPT) || ob->id.lib)
  {
    report_skip("OBJECT_CHANGED");
    return;
  }
  const Mesh &mesh = *id_cast<const Mesh *>(ob->data);
  if (mesh.verts_num != state.verts_num || mesh.corners_num != state.corners_num) {
    report_skip("TOPOLOGY_CHANGED");
    return;
  }
  Vector<MultiresModifierData *> targets;
  int modifier_count = 0;
  for (ModifierData &md : ob->modifiers) {
    if (md.type == eModifierType_Multires &&
        !reinterpret_cast<MultiresModifierData *>(&md)->sculpt_layers.is_empty())
    {
      modifier_count++;
    }
  }
  if (modifier_count != state.modifiers.size()) {
    report_skip("MODIFIER_COUNT_CHANGED");
    return;
  }
  int changed_values = 0;
  /* Validate every target before writing any values. Stack-changing undo
   * intentionally follows Blender's own restored state instead of an overlay. */
  for (const SculptLayerBoundaryModifier &saved : state.modifiers) {
    MultiresModifierData *mmd = nullptr;
    for (ModifierData &md : ob->modifiers) {
      if (md.type == eModifierType_Multires && md.name == saved.name) {
        mmd = reinterpret_cast<MultiresModifierData *>(&md);
        break;
      }
    }
    if (!mmd || mmd->sculptlvl != saved.level || mmd->totlvl != saved.top_level ||
        mmd->sculpt_layers.count() != saved.layers.size() || saved.active < 0 ||
        saved.active >= saved.layers.size())
    {
      report_skip("STACK_OR_LEVEL_CHANGED");
      return;
    }
    int i = 0;
    for (const MultiresSculptLayer &layer : mmd->sculpt_layers) {
      const SculptLayerBoundaryItem &item = saved.layers[i++];
      if (item.name != layer.name || !std::isfinite(item.strength) ||
          !std::isfinite(layer.strength))
      {
        report_skip("LAYER_CHANGED");
        return;
      }
      changed_values += (layer.strength != item.strength);
      changed_values += (((layer.flag & MULTIRES_SCULPT_LAYER_VISIBLE) != 0) != item.visible);
    }
    changed_values += (mmd->sculpt_layer_active != saved.active);
    targets.append(mmd);
  }
  if (changed_values == 0) {
    std::printf("[LAYER_UNDO_BOUNDARY] mode=UNCHANGED values=0\n");
    return;
  }
  if (const SculptSession *ss = ob->runtime->sculpt_session) {
    if (ss->cache || ss->filter_cache ||
        (ss->subdiv_ccg && (ss->subdiv_ccg->dirty.coords || ss->subdiv_ccg->dirty.masks ||
                            ss->subdiv_ccg->dirty.hidden)))
    {
      report_skip("PENDING_SCULPT_DATA");
      return;
    }
  }
  for (const int modifier_i : targets.index_range()) {
    MultiresModifierData &mmd = *targets[modifier_i];
    const SculptLayerBoundaryModifier &saved = state.modifiers[modifier_i];
    int i = 0;
    for (MultiresSculptLayer &layer : mmd.sculpt_layers) {
      const SculptLayerBoundaryItem &item = saved.layers[i++];
      if (layer.strength != item.strength) {
        std::printf("[LAYER_UNDO_BOUNDARY] layer=%s strength_before=%.6f strength_after=%.6f\n",
                    layer.name, layer.strength, item.strength);
      }
      layer.strength = item.strength;
      if (item.visible) {
        layer.flag |= MULTIRES_SCULPT_LAYER_VISIBLE;
      }
      else {
        layer.flag &= ~MULTIRES_SCULPT_LAYER_VISIBLE;
      }
      bke::multires_layers::weight_hot_delta_cache_invalidate(&layer);
    }
    mmd.sculpt_layer_active = saved.active;
  }
  /* Do not call RNA setters: their commit would interpret decoded coordinates
   * as another sculpt stroke. No pending data passed validation above.
   * Rebuild from restored persistent payloads using the preserved controls. */
  const bool released = multires_force_sculpt_rebuild(ob);
  DEG_id_tag_update(&ob->id, ID_RECALC_GEOMETRY);
  WM_event_add_notifier(C, NC_OBJECT | ND_MODIFIER, ob);
  std::printf("[LAYER_UNDO_BOUNDARY] mode=RESTORE values=%d rebuild=%s\n",
              changed_values, released ? "READY" : "FAILED");
}


static wmOperatorStatus ed_undo_step_direction(bContext *C,
                                               enum eUndoStepDir step,
                                               ReportList *reports)
{
  const char *trace_env = std::getenv("BLENDER_LAYER_RESP_TRACE");
  const bool trace = trace_env && trace_env[0] && trace_env[0] != '0';
  const double trace_start = trace ? BLI_time_now_seconds() : 0.0;
  BLI_SCOPED_DEFER([&]() {
    if (trace) {
      std::printf("[LAYER_UNDO_ACTION] direction=%d total=%.3fms\n",
                  int(step), (BLI_time_now_seconds() - trace_start) * 1000.0);
      std::fflush(stdout);
    }
  });
  BLI_assert(ELEM(step, STEP_UNDO, STEP_REDO));

  CLOG_INFO(&LOG, "Step direction=%s", (step == STEP_UNDO) ? "STEP_UNDO" : "STEP_REDO");

  wmWindowManager *wm = CTX_wm_manager(C);

  const SculptLayerBoundaryState layer_boundary = sculpt_layer_boundary_capture(C);
  ed_undo_step_pre(C, wm, step, reports);

  const bool loaded = step == STEP_UNDO ?
                          BKE_undosys_step_undo(wm->runtime->undo_stack, C) :
                          BKE_undosys_step_redo(wm->runtime->undo_stack, C);

  ed_undo_step_post(C, wm, step, reports);
  if (!loaded) {
    BKE_report(reports, RPT_WARNING, "Undo/Redo could not complete the requested step");
    return OPERATOR_CANCELLED;
  }
  sculpt_layer_boundary_restore(C, layer_boundary);

  return OPERATOR_FINISHED;
}

/**
 * Undo the step matching given name.
 * May undo several steps at once.
 * The target step will be the one immediately before given named one.
 */
static int ed_undo_step_by_name(bContext *C, const char *undo_name, ReportList *reports)
{
  BLI_assert(undo_name != nullptr);

  wmWindowManager *wm = CTX_wm_manager(C);
  UndoStep *undo_step_from_name = BKE_undosys_step_find_by_name(wm->runtime->undo_stack,
                                                                undo_name);
  if (undo_step_from_name == nullptr) {
    CLOG_ERROR(&LOG, "Step name='%s' not found in current undo stack", undo_name);

    return OPERATOR_CANCELLED;
  }

  UndoStep *undo_step_target = undo_step_from_name->prev;
  if (undo_step_target == nullptr) {
    CLOG_ERROR(&LOG, "Step name='%s' cannot be undone", undo_name);

    return OPERATOR_CANCELLED;
  }

  const int undo_dir_i = BKE_undosys_step_calc_direction(
      wm->runtime->undo_stack, undo_step_target, nullptr);
  BLI_assert(ELEM(undo_dir_i, -1, 1));
  const enum eUndoStepDir undo_dir = (undo_dir_i == -1) ? STEP_UNDO : STEP_REDO;

  CLOG_INFO(&LOG,
            "Step name='%s', found direction=%s",
            undo_name,
            (undo_dir == STEP_UNDO) ? "STEP_UNDO" : "STEP_REDO");

  const SculptLayerBoundaryState layer_boundary = sculpt_layer_boundary_capture(C);
  ed_undo_step_pre(C, wm, undo_dir, reports);

  const bool loaded = BKE_undosys_step_load_data_ex(
      wm->runtime->undo_stack, C, undo_step_target, nullptr, true);

  ed_undo_step_post(C, wm, undo_dir, reports);
  if (!loaded) {
    BKE_report(reports, RPT_WARNING, "Undo could not complete the requested history step");
    return OPERATOR_CANCELLED;
  }
  sculpt_layer_boundary_restore(C, layer_boundary);

  return OPERATOR_FINISHED;
}

/**
 * Load the step matching given index in the stack.
 * May undo or redo several steps at once.
 * The target step will be the one indicated by the given index.
 */
static int ed_undo_step_by_index(bContext *C, const int undo_index, ReportList *reports)
{
  BLI_assert(undo_index >= 0);

  wmWindowManager *wm = CTX_wm_manager(C);
  const int active_step_index = BLI_findindex(&wm->runtime->undo_stack->steps,
                                              wm->runtime->undo_stack->step_active);
  if (undo_index == active_step_index) {
    return OPERATOR_CANCELLED;
  }
  const enum eUndoStepDir undo_dir = (undo_index < active_step_index) ? STEP_UNDO : STEP_REDO;

  CLOG_INFO(&LOG,
            "Step index='%d', found direction=%s",
            undo_index,
            (undo_dir == STEP_UNDO) ? "STEP_UNDO" : "STEP_REDO");

  const SculptLayerBoundaryState layer_boundary = sculpt_layer_boundary_capture(C);
  ed_undo_step_pre(C, wm, undo_dir, reports);

  UndoStack *stack = wm->runtime->undo_stack;
  UndoStep *target = static_cast<UndoStep *>(BLI_findlink(&stack->steps, undo_index));
  const bool loaded = target && !target->skip && BKE_undosys_step_load_data(stack, C, target);

  ed_undo_step_post(C, wm, undo_dir, reports);
  if (!loaded) {
    BKE_report(reports, RPT_WARNING, "Undo/Redo could not reach the requested history step");
    return OPERATOR_CANCELLED;
  }
  sculpt_layer_boundary_restore(C, layer_boundary);

  return OPERATOR_FINISHED;
}

void ED_undo_grouped_push(bContext *C, const char *str)
{
  /* do nothing if previous undo task is the same as this one (or from the same undo group) */
  wmWindowManager *wm = CTX_wm_manager(C);
  UndoStack *ustack = wm->runtime->undo_stack;
  /* See matching check in #ED_undo_push. */
  if (G.background) {
    if (ustack == nullptr) {
      return;
    }
  }
  const UndoStep *us = ustack->step_active;
  if (us && STREQ(str, us->name)) {
    BKE_undosys_stack_clear_active(ustack);
  }

  /* push as usual */
  ED_undo_push(C, str);
}

void ED_undo_pop(bContext *C)
{
  ed_undo_step_direction(C, STEP_UNDO, nullptr);
}
void ED_undo_redo(bContext *C)
{
  ed_undo_step_direction(C, STEP_REDO, nullptr);
}

void ED_undo_push_op(bContext *C, wmOperator *op)
{
  auto audit = [&](const char *phase) {
    const char *flag = std::getenv("BLENDER_SCULPT_METADATA_UNDO_AUDIT_V01");
    if (!flag || std::strcmp(flag, "1") != 0) {
      return;
    }
    const UndoStack *stack = ED_undo_stack_get();
    const UndoStep *step = stack ? stack->step_init : nullptr;
    std::printf("[METADATA_UNDO_OWNER] phase=%s op=%s step=%p name=%s\n",
                phase, op->type->idname, static_cast<const void *>(step),
                step ? step->name : "");
    std::fflush(stdout);
  };
  audit("ED_PUSH_ENTRY");
  /* in future, get undo string info? */
  if (op->flag & OP_BSE_SCULPT_METADATA_COMMITTED) {
    op->flag &= ~OP_BSE_SCULPT_METADATA_COMMITTED;
    audit("ED_PUSH_SKIP_SCULPT_METADATA");
    if (UndoStack *stack = ED_undo_stack_get()) {
      BKE_undosys_stack_limit_steps_and_memory_defaults(stack);
    }
    WM_file_tag_modified();
    return;
  }
  if (op->flag & OP_BSE_SYMMETRY_COMMITTED) {
    audit("ED_PUSH_SKIP_SYMMETRY");
    op->flag &= ~OP_BSE_SYMMETRY_COMMITTED;
    WM_file_tag_modified();
    std::fprintf(stderr,"[BSE_SYMMETRY_UNDO] duplicate_wm_push_skipped=1\n");
    return;
  }
  if (op->flag & OP_BSE_SEPARATE_COMMITTED) {
    audit("ED_PUSH_SKIP_SEPARATE");
    op->flag &= ~OP_BSE_SEPARATE_COMMITTED;
    WM_file_tag_modified();
    std::fprintf(stderr, "[BSE_SEPARATE_TERMINAL] duplicate_wm_push_skipped=1\n");
    return;
  }
  if (op->flag & OP_BSE_SEPARATE_MEMFILE) {
    audit("ED_PUSH_FORCE_MEMFILE");
    op->flag &= ~OP_BSE_SEPARATE_MEMFILE;
    Main *bmain = CTX_data_main(C);
    bmain->use_memfile_full_barrier = true;
    ed_undo_push_typed(C, op->type->name, BKE_UNDOSYS_TYPE_MEMFILE, op->reports);
    audit("ED_PUSH_MEMFILE_EXIT");
    return;
  }
  ED_undo_push(C, op->type->name);
  audit("ED_PUSH_EXIT");
}

void ED_undo_grouped_push_op(bContext *C, wmOperator *op)
{
  if (op->type->undo_group[0] != '\0') {
    ED_undo_grouped_push(C, op->type->undo_group);
  }
  else {
    ED_undo_grouped_push(C, op->type->name);
  }
}

void ED_undo_pop_op(bContext *C, wmOperator *op)
{
  /* search back a couple of undo's, in case something else added pushes */
  ed_undo_step_by_name(C, op->type->name, op->reports);
}

bool ED_undo_is_valid(const bContext *C, const char *undoname)
{
  wmWindowManager *wm = CTX_wm_manager(C);
  UndoStack *ustack = wm->runtime->undo_stack;
  return ustack && BKE_undosys_stack_has_undo(ustack, undoname);
}

bool ED_undo_has_redo_step(const bContext *C)
{
  const wmWindowManager *wm = CTX_wm_manager(C);
  UndoStack *ustack = wm->runtime->undo_stack;
  return ustack && BKE_undosys_stack_has_redo(ustack);
}

bool ED_undo_is_memfile_compatible(const bContext *C)
{
  /* Some modes don't co-exist with memfile undo, disable their use: #60593
   * (this matches 2.7x behavior). */
  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  if (view_layer != nullptr) {
    BKE_view_layer_synced_ensure(*bmain, scene, view_layer);
    Object *obact = BKE_view_layer_active_object_get(view_layer);
    if (obact != nullptr) {
      if (obact->mode & OB_MODE_EDIT) {
        return false;
      }
    }
  }
  return true;
}

bool ED_undo_is_legacy_compatible_for_property(bContext *C, ID *id, PointerRNA &ptr)
{
  if (!RNA_struct_undo_check(ptr.type)) {
    return false;
  }
  /* If the whole ID type doesn't support undo there is no need to check the current context. */
  if (id && !ID_CHECK_UNDO(id)) {
    return false;
  }

  const Main *bmain = CTX_data_main(C);
  const Scene *scene = CTX_data_scene(C);
  ViewLayer *view_layer = CTX_data_view_layer(C);
  if (view_layer != nullptr) {
    BKE_view_layer_synced_ensure(*bmain, scene, view_layer);
    Object *obact = BKE_view_layer_active_object_get(view_layer);
    if (obact != nullptr) {
      if (obact->mode & OB_MODE_SCULPT) {
        /* Changing properties while in sculpt mode is expensive due to the paint BVH rebuild.
         * Avoid pushing such undo steps for now. */
        CLOG_DEBUG(&LOG, "skipping undo for sculpt-mode");
        return false;
      }
      if (obact->mode & OB_MODE_EDIT) {
        if ((id == nullptr) || (obact->data == nullptr) ||
            (GS(id->name) != GS(((ID *)obact->data)->name)))
        {
          /* No undo push on id type mismatch in edit-mode. */
          CLOG_DEBUG(&LOG, "skipping undo for edit-mode");
          return false;
        }
      }
    }
  }
  return true;
}

UndoStack *ED_undo_stack_get()
{
  wmWindowManager *wm = static_cast<wmWindowManager *>(G_MAIN->wm.first);
  return wm->runtime->undo_stack;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Undo, Undo Push & Redo Operators
 * \{ */

/**
 * Refresh to run after user activated undo/redo actions.
 */
static void ed_undo_refresh_for_op(bContext *C)
{
  /* The "last operator" should disappear, later we can tie this with undo stack nicer. */
  WM_operator_stack_clear(CTX_wm_manager(C));

  /* Keep button under the cursor active. */
  WM_event_add_mousemove(CTX_wm_window(C));

  ED_outliner_select_sync_from_all_tag(C);
}

static wmOperatorStatus ed_undo_exec(bContext *C, wmOperator *op)
{
  /* "last operator" should disappear, later we can tie this with undo stack nicer */
  WM_operator_stack_clear(CTX_wm_manager(C));
  wmOperatorStatus ret = ed_undo_step_direction(C, STEP_UNDO, op->reports);
  if (ret & OPERATOR_FINISHED) {
    ed_undo_refresh_for_op(C);
  }
  return ret;
}

static wmOperatorStatus ed_undo_push_exec(bContext *C, wmOperator *op)
{
  if (G.background) {
    /* Exception for background mode, see: #60934.
     * NOTE: since the undo stack isn't initialized on startup, background mode behavior
     * won't match regular usage, this is just for scripts to do explicit undo pushes. */
    wmWindowManager *wm = CTX_wm_manager(C);
    if (wm->runtime->undo_stack == nullptr) {
      wm->runtime->undo_stack = BKE_undosys_stack_create();
    }
  }
  char str[BKE_UNDO_STR_MAX];
  RNA_string_get(op->ptr, "message", str);
  const bool limit_probe = std::strcmp(str, "T1539_LATE_MEMFILE_LIMIT_PROBE") == 0;
  if (limit_probe || std::strcmp(str, "T1539_LATE_MEMFILE_REFUSAL_PROBE") == 0) {
    const char *enabled = std::getenv("BLENDER_T1539_MEMFILE_LATE_FIXTURE");
    if (enabled && std::strcmp(enabled, "1") == 0) {
      return ED_memfile_late_failure_probe(C, limit_probe) ? OPERATOR_FINISHED :
                                                           OPERATOR_CANCELLED;
    }
  }
  ED_undo_push(C, str);
  return OPERATOR_FINISHED;
}

static wmOperatorStatus ed_redo_exec(bContext *C, wmOperator *op)
{
  wmOperatorStatus ret = ed_undo_step_direction(C, STEP_REDO, op->reports);
  if (ret & OPERATOR_FINISHED) {
    ed_undo_refresh_for_op(C);
  }
  return ret;
}

static wmOperatorStatus ed_undo_redo_exec(bContext *C, wmOperator * /*op*/)
{
  wmOperator *last_op = WM_operator_last_redo(C);
  wmOperatorStatus ret = ED_undo_operator_repeat(C, last_op) ? OPERATOR_FINISHED :
                                                               OPERATOR_CANCELLED;
  if (ret & OPERATOR_FINISHED) {
    /* Keep button under the cursor active. */
    WM_event_add_mousemove(CTX_wm_window(C));
  }
  return ret;
}

/* Disable in background mode, we could support if it's useful, #60934. */

static bool ed_undo_is_init_poll(bContext *C)
{
  wmWindowManager *wm = CTX_wm_manager(C);
  if (wm->runtime->undo_stack == nullptr) {
    /* This message is intended for Python developers,
     * it will be part of the exception when attempting to call undo in background mode. */
    CTX_wm_operator_poll_msg_set(
        C,
        "Undo disabled at startup in background-mode "
        "(call `ed.undo_push()` to explicitly initialize the undo-system)");
    return false;
  }
  return true;
}

static bool ed_undo_is_init_and_screenactive_poll(bContext *C)
{
  if (ed_undo_is_init_poll(C) == false) {
    return false;
  }
  return ED_operator_screenactive(C);
}

static bool ed_undo_redo_poll(bContext *C)
{
  wmOperator *last_op = WM_operator_last_redo(C);
  return (last_op && ed_undo_is_init_and_screenactive_poll(C) &&
          WM_operator_check_ui_enabled(C, last_op->type->name));
}

static bool ed_undo_poll(bContext *C)
{
  if (!ed_undo_is_init_and_screenactive_poll(C)) {
    return false;
  }
  UndoStack *undo_stack = CTX_wm_manager(C)->runtime->undo_stack;
  return (undo_stack->step_active != nullptr) && (undo_stack->step_active->prev != nullptr);
}

void ED_OT_undo(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Undo";
  ot->description = "Undo previous action";
  ot->idname = "ED_OT_undo";

  /* API callbacks. */
  ot->exec = ed_undo_exec;
  ot->poll = ed_undo_poll;
}

void ED_OT_undo_push(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Undo Push";
  ot->description = "Add an undo state (internal use only)";
  ot->idname = "ED_OT_undo_push";

  /* API callbacks. */
  ot->exec = ed_undo_push_exec;
  /* Unlike others undo operators this initializes undo stack. */
  ot->poll = ED_operator_screenactive;

  ot->flag = OPTYPE_INTERNAL;

  RNA_def_string(ot->srna,
                 "message",
                 "Add an undo step *function may be moved*",
                 BKE_UNDO_STR_MAX,
                 "Undo Message",
                 "");
}

static bool ed_redo_poll(bContext *C)
{
  if (!ed_undo_is_init_and_screenactive_poll(C)) {
    return false;
  }
  UndoStack *undo_stack = CTX_wm_manager(C)->runtime->undo_stack;
  return (undo_stack->step_active != nullptr) && (undo_stack->step_active->next != nullptr);
}

void ED_OT_redo(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Redo";
  ot->description = "Redo previous action";
  ot->idname = "ED_OT_redo";

  /* API callbacks. */
  ot->exec = ed_redo_exec;
  ot->poll = ed_redo_poll;
}

void ED_OT_undo_redo(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Undo and Redo";
  ot->description = "Undo and redo previous action";
  ot->idname = "ED_OT_undo_redo";

  /* API callbacks. */
  ot->exec = ed_undo_redo_exec;
  ot->poll = ed_undo_redo_poll;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Operator Repeat
 * \{ */

bool ED_undo_operator_repeat(bContext *C, wmOperator *op)
{
  bool success = false;

  if (op) {
    CLOG_INFO(&LOG, "Operator repeat idname='%s'", op->type->idname);
    wmWindowManager *wm = CTX_wm_manager(C);
    const ScrArea *area = CTX_wm_area(C);
    Scene *scene = CTX_data_scene(C);

    /* keep in sync with logic in view3d_panel_operator_redo() */
    ARegion *region_orig = CTX_wm_region(C);
    /* If the redo is called from a HUD, this knows about the region type the operator was
     * initially called in, so attempt to restore that. */
    ARegion *redo_region_from_hud = (region_orig->regiontype == RGN_TYPE_HUD) ?
                                        ui::ED_area_type_hud_redo_region_find(area, region_orig) :
                                        nullptr;
    ARegion *region_repeat = redo_region_from_hud ? redo_region_from_hud :
                                                    BKE_area_find_region_active_win(area);

    if (region_repeat) {
      CTX_wm_region_set(C, region_repeat);
    }

    if (WM_operator_repeat_check(C, op) && WM_operator_poll(C, op->type) &&
        /* NOTE: undo/redo can't run if there are jobs active,
         * check for screen jobs only so jobs like material/texture/world preview
         * (which copy their data), won't stop redo, see #29579.
         *
         * NOTE: WM_operator_check_ui_enabled() jobs test _must_ stay in sync with this. */
        (WM_jobs_test(wm, scene, WM_JOB_TYPE_ANY) == 0))
    {
      if (G.debug & G_DEBUG) {
        printf("redo_cb: operator redo %s\n", op->type->name);
      }

      WM_operator_free_all_after(wm, op);

      ED_undo_pop_op(C, op);

      if (op->type->check) {
        if (op->type->check(C, op)) {
          /* check for popup and re-layout buttons */
          ARegion *region_popup = CTX_wm_region_popup(C);
          if (region_popup) {
            ED_region_tag_refresh_ui(region_popup);
          }
        }
      }

      const wmOperatorStatus retval = WM_operator_repeat(C, op);
      if ((retval & OPERATOR_FINISHED) == 0) {
        if (G.debug & G_DEBUG) {
          printf("redo_cb: operator redo failed: %s, return %d\n", op->type->name, retval);
        }
        ED_undo_redo(C);
      }
      else {
        success = true;
      }
    }
    else {
      if (G.debug & G_DEBUG) {
        printf("redo_cb: WM_operator_repeat_check returned false %s\n", op->type->name);
      }
    }

    /* set region back */
    CTX_wm_region_set(C, region_orig);
  }
  else {
    CLOG_WARN(&LOG, "called with nullptr 'op'");
  }

  return success;
}

void ED_undo_operator_repeat_cb(bContext *C, void *arg_op, void * /*arg_unused*/)
{
  ED_undo_operator_repeat(C, static_cast<wmOperator *>(arg_op));
}

void ED_undo_operator_repeat_cb_evt(bContext *C, void *arg_op, int /*arg_unused*/)
{
  ED_undo_operator_repeat(C, static_cast<wmOperator *>(arg_op));
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Undo History Operator
 *
 * See `TOPBAR_MT_undo_history` which is used to access this operator.
 * \{ */

/* NOTE: also check #ed_undo_step() in top if you change notifiers. */
static wmOperatorStatus undo_history_exec(bContext *C, wmOperator *op)
{
  PropertyRNA *prop = RNA_struct_find_property(op->ptr, "item");
  if (RNA_property_is_set(op->ptr, prop)) {
    const int item = RNA_property_int_get(op->ptr, prop);
    const int ret = ed_undo_step_by_index(C, item, op->reports);
    if (ret & OPERATOR_FINISHED) {
      ed_undo_refresh_for_op(C);

      WM_event_add_notifier(C, NC_WINDOW, nullptr);
      return OPERATOR_FINISHED;
    }
  }
  return OPERATOR_CANCELLED;
}

static wmOperatorStatus undo_history_invoke(bContext *C, wmOperator *op, const wmEvent * /*event*/)
{
  PropertyRNA *prop = RNA_struct_find_property(op->ptr, "item");
  if (RNA_property_is_set(op->ptr, prop)) {
    return undo_history_exec(C, op);
  }

  WM_menu_name_call(C, "TOPBAR_MT_undo_history", wm::OpCallContext::InvokeDefault);
  return OPERATOR_FINISHED;
}

void ED_OT_undo_history(wmOperatorType *ot)
{
  /* identifiers */
  ot->name = "Undo History";
  ot->description = "Undo or redo specific action in history";
  ot->idname = "ED_OT_undo_history";

  /* API callbacks. */
  ot->invoke = undo_history_invoke;
  ot->exec = undo_history_exec;
  ot->poll = ed_undo_is_init_and_screenactive_poll;

  RNA_def_int(ot->srna, "item", 0, 0, INT_MAX, "Item", "", 0, INT_MAX);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Undo Helper Functions
 * \{ */

void ED_undo_object_set_active_or_warn(const Main &bmain,
                                       Scene *scene,
                                       ViewLayer *view_layer,
                                       Object *ob,
                                       const char *info,
                                       CLG_LogRef *log)
{
  using namespace blender::ed;
  BKE_view_layer_synced_ensure(bmain, scene, view_layer);
  Object *ob_prev = BKE_view_layer_active_object_get(view_layer);
  if (ob_prev != ob) {
    Base *base = BKE_view_layer_base_find(view_layer, ob);
    if (base != nullptr) {
      view_layer->basact = base;
      object::base_active_refresh(G_MAIN, scene, view_layer);
    }
    else {
      /* Should never fail, may not crash but can give odd behavior. */
      CLOG_WARN(log, "'%s' failed to restore active object: '%s'", info, ob->id.name + 2);
    }
  }
}

void ED_undo_object_editmode_validate_scene_from_windows(wmWindowManager *wm,
                                                         const Scene *scene_ref,
                                                         Scene **scene_p,
                                                         ViewLayer **view_layer_p)
{
  if (*scene_p == scene_ref) {
    return;
  }
  for (wmWindow &win : wm->windows) {
    if (win.scene == scene_ref) {
      *scene_p = win.scene;
      *view_layer_p = WM_window_get_active_view_layer(&win);
      return;
    }
  }
}

void ED_undo_object_editmode_restore_helper(Scene *scene,
                                            ViewLayer *view_layer,
                                            Object **object_array,
                                            uint object_array_len,
                                            uint object_array_stride)
{
  using namespace blender::ed;
  Main *bmain = G_MAIN;
  /* Don't request unique data because we want to de-select objects when exiting edit-mode
   * for that to be done on all objects we can't skip ones that share data. */
  Vector<Base *> bases = ED_undo_editmode_bases_from_view_layer(*bmain, scene, view_layer);
  for (Base *base : bases) {
    (base->object->data)->tag |= ID_TAG_DOIT;
  }
  Object **ob_p = object_array;
  for (uint i = 0; i < object_array_len;
       i++, ob_p = static_cast<Object **>(POINTER_OFFSET(ob_p, object_array_stride)))
  {
    Object *obedit = *ob_p;
    object::editmode_enter_ex(bmain, scene, obedit, object::EM_NO_CONTEXT);
    (obedit->data)->tag &= ~ID_TAG_DOIT;
  }
  for (Base *base : bases) {
    const ID *id = base->object->data;
    if (id->tag & ID_TAG_DOIT) {
      object::editmode_exit_ex(bmain, scene, base->object, object::EM_FREEDATA);
      /* Ideally we would know the selection state it was before entering edit-mode,
       * for now follow the convention of having them unselected when exiting the mode. */
      object::base_select(base, object::BA_DESELECT);
    }
  }
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Undo View Layer Helper Functions
 *
 * Needed because view layer functions such as
 * #BKE_view_layer_array_from_objects_in_edit_mode_unique_data also check visibility,
 * which is not reliable when it comes to object undo operations,
 * since hidden objects can be operated on in the properties editor,
 * and local collections may be used.
 * \{ */

Vector<Object *> ED_undo_editmode_objects_from_view_layer(const Main &bmain,
                                                          const Scene *scene,
                                                          ViewLayer *view_layer)
{
  BKE_view_layer_synced_ensure(bmain, scene, view_layer);
  Base *baseact = BKE_view_layer_active_base_get(view_layer);
  if ((baseact == nullptr) || (baseact->object->mode & OB_MODE_EDIT) == 0) {
    return {};
  }
  Set<const ID *> object_data;
  const short object_type = baseact->object->type;
  Vector<Object *> objects(object_data.size());
  /* Base iteration, starting with the active-base to ensure it's the first item in the array.
   * Looping over the active-base twice is OK as the tag check prevents it being handled twice. */
  for (Base *base = baseact,
            *base_next = static_cast<Base *>(BKE_view_layer_object_bases_get(view_layer)->first);
       base;
       base = base_next, base_next = base_next ? base_next->next : nullptr)
  {
    Object *ob = base->object;
    if ((ob->type == object_type) && (ob->mode & OB_MODE_EDIT)) {
      if (object_data.add(static_cast<const ID *>(ob->data))) {
        objects.append(ob);
      }
    }
  }
  BLI_assert(!object_data.is_empty());
  BLI_assert(objects[0] == baseact->object);
  return objects;
}

Vector<Base *> ED_undo_editmode_bases_from_view_layer(const Main &bmain,
                                                      const Scene *scene,
                                                      ViewLayer *view_layer)
{
  BKE_view_layer_synced_ensure(bmain, scene, view_layer);
  Base *baseact = BKE_view_layer_active_base_get(view_layer);
  if ((baseact == nullptr) || (baseact->object->mode & OB_MODE_EDIT) == 0) {
    return {};
  }
  Set<const ID *> object_data;
  const short object_type = baseact->object->type;
  Vector<Base *> bases;
  /* Base iteration, starting with the active-base to ensure it's the first item in the array.
   * Looping over the active-base twice is OK as the tag check prevents it being handled twice. */
  for (Base *base = BKE_view_layer_active_base_get(view_layer),
            *base_next = static_cast<Base *>(BKE_view_layer_object_bases_get(view_layer)->first);
       base;
       base = base_next, base_next = base_next ? base_next->next : nullptr)
  {
    Object *ob = base->object;
    if ((ob->type == object_type) && (ob->mode & OB_MODE_EDIT)) {
      if (object_data.add(static_cast<const ID *>(ob->data))) {
        bases.append(base);
      }
    }
  }

  BLI_assert(!object_data.is_empty());
  BLI_assert(bases[0] == baseact);
  return bases;
}

size_t ED_undosys_total_memory_calc(UndoStack *ustack)
{
  size_t total_memory = 0;

  for (UndoStep *us = static_cast<UndoStep *>(ustack->steps.first); us != nullptr; us = us->next) {
    /* Same non-blocking count as history trimming, including Sculpt metadata. */
    total_memory += BKE_undosys_step_data_size_get(us);
  }

  return total_memory;
}

/** \} */

}  // namespace blender
