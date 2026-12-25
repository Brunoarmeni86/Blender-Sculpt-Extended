/* SPDX-FileCopyrightText: 2023 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup edundo
 *
 * Wrapper between `ED_undo.hh` and `BKE_undo_system.hh` API's.
 */

#include "BLI_sys_types.h"

#include "BLI_ghash.h"
#include "BLI_listbase.h"
#include "BLI_memory_utils.hh"
#include "BLI_time.h"
#include <cstdlib>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
#include <algorithm>
#include <unordered_set>
#include "MEM_guardedalloc.h"

#include "DNA_ID.h"
#include "DNA_collection_types.h"
#include "DNA_mesh_types.h"
#include "DNA_node_types.h"
#include "DNA_object_types.h"
#include "DNA_scene_types.h"

#include "BKE_blender_undo.hh"
#include "BKE_context.hh"
#include "BKE_lib_query.hh"
#include "BKE_main.hh"
#include "BKE_global.hh"
#include "BKE_multires.hh"
#include "BKE_multires_sculpt_layers.hh"
#include "BKE_mesh.hh"
#include "BKE_multires_undo_cache_guard.hh"
#include "BKE_paint.hh"
#include "BKE_object_types.hh"
#include "BKE_object.hh"
#include "BKE_subdiv_ccg.hh"
#include "DNA_modifier_types.h"
#include <cstdio>
#include "BKE_node.hh"
#include "BKE_preview_image.hh"
#include "BKE_scene.hh"
#include "BKE_scene_runtime.hh"
#include "BKE_undo_system.hh"

#include "../depsgraph/DEG_depsgraph.hh"

#include "WM_api.hh"
#include "WM_types.hh"

#include "ED_render.hh"
#include "ED_object.hh"
#include "ED_sculpt.hh"
#include "ED_undo.hh"
#include "ED_util.hh"

#include "../blenloader/BLO_undofile.hh"

#include "undo_intern.hh"

namespace blender {

/* -------------------------------------------------------------------- */
/** \name Implements ED Undo System
 * \{ */

struct MemFileUndoStep {
  UndoStep step;
  MemFileUndoData *data;
  uint64_t high_payload_fingerprint;
  bool high_payload_fingerprint_valid;
  /* Historical diagnostic only; not a current Main authority token. */
  bool high_payload_decode_verified;
  /* SEP12I: only explicitly paired Separate checkpoints restore Edit Mode.
   * Blender intentionally serializes MemFile objects outside Edit Mode.
   * These POD identities belong to the history step, not to the scene. */
  unsigned int separate_edit_object_uid;
  unsigned int separate_edit_mesh_uid;
  /* Disposable corrected Symmetry checkpoint; independent of Edit mode. */
  unsigned int symmetry_sculpt_object_uid;
  unsigned int symmetry_sculpt_mesh_uid;
};

bool ED_memfile_high_diagnostic(const UndoStep *step, MemFileHighDiagnostic &result)
{
  result = {};
  if (!step || step->type != BKE_UNDOSYS_TYPE_MEMFILE) {
    return false;
  }
  const auto &mem = *reinterpret_cast<const MemFileUndoStep *>(step);
  if (!mem.data) {
    return false;
  }
  result.reference_valid = mem.high_payload_fingerprint_valid;
  result.decode_verified = mem.high_payload_decode_verified;
  if (result.reference_valid) {
    result.reference_fingerprint = mem.high_payload_fingerprint;
  }
  return true;
}

bool ED_memfile_mark_separate_edit(bContext *C, UndoStep *step)
{
  const Object *ob = CTX_data_active_object(C);
  if (!step || step->type != BKE_UNDOSYS_TYPE_MEMFILE || !ob ||
      ob->type != OB_MESH || ob->mode != OB_MODE_EDIT || !ob->data ||
      !ob->id.session_uid || !ob->data->session_uid || !BKE_object_is_in_editmode(ob))
  {
    return false;
  }
  auto &mem = *reinterpret_cast<MemFileUndoStep *>(step);
  if (!mem.data) {
    return false;
  }
  mem.separate_edit_object_uid = ob->id.session_uid;
  mem.separate_edit_mesh_uid = ob->data->session_uid;
  return true;
}

/* Recreate only the active Edit Mesh from the already-restored Main.
 * Never retain an Object/BMesh pointer across the MemFile decode, and
 * never restore a mode while loading a checkpoint solely for ID lookup. */
static bool memfile_separate_restore_edit(bContext *C, const MemFileUndoStep &step)
{
  Main *bmain = CTX_data_main(C);
  Scene *scene = CTX_data_scene(C);
  Object *ob = CTX_data_active_object(C);
  if (!bmain || !scene || !ob || ob->type != OB_MESH || !ob->data ||
      ob->id.session_uid != step.separate_edit_object_uid ||
      ob->data->session_uid != step.separate_edit_mesh_uid ||
      ob->mode != OB_MODE_OBJECT || BKE_object_is_in_editmode(ob))
  {
    return false;
  }
  return ed::object::editmode_enter_ex(bmain, scene, ob, 0) &&
         ob->mode == OB_MODE_EDIT && BKE_object_is_in_editmode(ob);
}

static bool memfile_symmetry_restore_sculpt(bContext *C, const MemFileUndoStep &step)
{
  Main *main=CTX_data_main(C);
  Scene *scene=CTX_data_scene(C);
  Object *ob=CTX_data_active_object(C);
  if (!G.background || !main || !scene || !ob || ob->type!=OB_MESH || !ob->data ||
      ob->id.session_uid!=step.symmetry_sculpt_object_uid ||
      ob->data->session_uid!=step.symmetry_sculpt_mesh_uid ||
      std::strcmp(ob->id.name+2,"SYM01_CORRECTED_DISPOSABLE") ||
      (ob->mode!=OB_MODE_OBJECT && ob->mode!=OB_MODE_SCULPT) ||
      (id_cast<Mesh *>(ob->data)->flag & ME_SCULPT_DYNAMIC_TOPOLOGY) ||
      multires_publication_recovery_required(*ob)) return false;
  if (!ob->runtime->sculpt_session) {
    ob->mode=OB_MODE_OBJECT;
    DEG_id_tag_update(&ob->id,ID_RECALC_SYNC_TO_EVAL);
    Depsgraph *depsgraph=CTX_data_ensure_evaluated_depsgraph(C);
    if (!depsgraph) return false;
    ed::sculpt_paint::object_sculpt_mode_enter(*main,*depsgraph,*scene,*ob,false,nullptr);
  }
  Depsgraph *depsgraph=CTX_data_ensure_evaluated_depsgraph(C);
  if (!depsgraph || ob->mode!=OB_MODE_SCULPT) return false;
  BKE_sculpt_update_object_for_edit(depsgraph,ob,false);
  const auto *ss=ob->runtime->sculpt_session;
  return ss && ss->subdiv_ccg && ss->pbvh && ss->multires_ccg_view_valid();
}

static bool memfile_undosys_poll(bContext *C)
{
  /* other poll functions must run first, this is a catch-all. */

  if ((U.uiflag & USER_GLOBALUNDO) == 0) {
    return false;
  }

  /* Allow a single memfile undo step (the first). */
  UndoStack *ustack = ED_undo_stack_get();
  if ((ustack->step_active != nullptr) && (ED_undo_is_memfile_compatible(C) == false)) {
    return false;
  }
  return true;
}

static bool memfile_undosys_step_preflight(Main *bmain)
{
  if (!ED_editors_flush_edits_checked(bmain, false, true).success) {
    std::printf("[AUDIT04_UNDO_REFUSED] phase=preflight pending_retained=1 authority=0\n");
    std::fflush(stdout);
    return false;
  }
  return true;
}

/* Scoped, validated identity for the pending corrected Separate step. */
struct SeparatePendingEditMark {
  unsigned int object_uid = 0, mesh_uid = 0;
};
static thread_local SeparatePendingEditMark separate_pending_edit_mark;
/* Same existing MemFile encode lane, separate mode metadata only. */
static thread_local SeparatePendingEditMark symmetry_pending_sculpt_mark;

/* Diagnostic fingerprint of logical HIGH samples, not allocation padding.
 * Object traversal order is canonicalized; internal stack order remains significant. */
static bool memfile_high_fingerprint(const Main &bmain, uint64_t &result)
try {
  uint64_t hash = 14695981039346656037ULL;
  const auto mix = [&](const void *data, size_t size) {
    const auto *bytes = static_cast<const unsigned char *>(data);
    for (size_t i = 0; i < size; ++i) {
      hash = (hash ^ bytes[i]) * 1099511628211ULL;
    }
  };
  std::vector<uint64_t> object_hashes;
  for (const Object &object : bmain.objects) {
    hash = 14695981039346656037ULL;
    bool has_high = false;
    if (object.type != OB_MESH || !object.data) continue;
    const Mesh &mesh = *id_cast<const Mesh *>(object.data);
    for (const ModifierData &md : object.modifiers) {
      if (md.type != eModifierType_Multires) continue;
      const auto &mmd = reinterpret_cast<const MultiresModifierData &>(md);
      if (mmd.sculpt_layers.is_empty()) continue;
      const auto inventory = bke::multires_layers::inspect_storage(mmd, mesh, true);
      if (inventory.rejected || inventory.binding != bke::multires_owner::Binding::Matched ||
          !bke::multires_layers::legacy_high_stack_write_allowed(mmd)) return false;
      has_high = true;
      mix(&object.id.session_uid, sizeof(object.id.session_uid));
      mix(&mesh.id.session_uid, sizeof(mesh.id.session_uid));
      mix(md.name, std::strlen(md.name) + 1);
      mix(object.id.name, std::strlen(object.id.name) + 1);
      mix(mesh.id.name, std::strlen(mesh.id.name) + 1);
      for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
        mix(layer.name, std::strlen(layer.name) + 1);
        mix(&layer.level, sizeof(layer.level));
        mix(&layer.grids_num, sizeof(layer.grids_num));
        const bool present = layer.disps != nullptr;
        mix(&present, sizeof(present));
        if (!present) continue;
        if (layer.grids_num < 0 ||
            MEM_allocN_len(layer.disps) / sizeof(MDisps) < size_t(layer.grids_num)) return false;
        for (int i = 0; i < layer.grids_num; ++i) {
          const MDisps &grid = layer.disps[i];
          mix(&grid.level, sizeof(grid.level));
          mix(&grid.totdisp, sizeof(grid.totdisp));
          const bool materialized = grid.disps != nullptr;
          mix(&materialized, sizeof(materialized));
          if (!materialized) continue;
          if (grid.totdisp <= 0 ||
              MEM_allocN_len(grid.disps) / sizeof(float[3]) < size_t(grid.totdisp)) return false;
          mix(grid.disps, size_t(grid.totdisp) * sizeof(float[3]));
        }
      }
    }
    if (has_high) object_hashes.push_back(hash);
  }
  std::sort(object_hashes.begin(), object_hashes.end());
  hash = 14695981039346656037ULL;
  const size_t count = object_hashes.size();
  mix(&count, sizeof(count));
  for (const uint64_t value : object_hashes) mix(&value, sizeof(value));
  result = hash;
  return true;
}
catch (...) {
  return false;
}

static bool memfile_undosys_step_encode(bContext * /*C*/, Main *bmain, UndoStep *us_p)
{
  MemFileUndoStep *us = reinterpret_cast<MemFileUndoStep *>(us_p);

  /* Important we only use 'main' from the context (see: BKE_undosys_stack_init_from_main). */
  UndoStack *ustack = ED_undo_stack_get();

  /* Do not encode stale persistent data, even if the historical Main
   * scheduling flag missed a dirty CCG. A failed encode is supported by
   * the generic Undo system. No MemFile payload has been allocated yet. */
  if (!ED_editors_flush_edits_checked(bmain, false, true).success) {
    std::printf("[AUDIT04_UNDO_REFUSED] phase=encode pending_retained=1 authority=0\n");
    std::fflush(stdout);
    return false;
  }

  /* Resolve the previous MemFile from the active history, not the list
   * tail: redo can still be linked while a new MemFile is being encoded. */
  UndoStep *previous = ustack->step_active;
  while (previous && previous->type != BKE_UNDOSYS_TYPE_MEMFILE) {
    previous = previous->prev;
  }
  MemFileUndoStep *us_prev = reinterpret_cast<MemFileUndoStep *>(previous);
  us->data = BKE_memfile_undo_encode(bmain, us_prev ? us_prev->data : nullptr);
  if (!us->data) {
    bmain->is_memfile_undo_flush_needed = true;
    return false;
  }
  us->step.data_size = us->data->undo_size;
  const char *high_audit = std::getenv("BLENDER_MULTIRES_MEMFILE_HIGH_AUDIT");
  us->high_payload_fingerprint_valid = high_audit && std::strcmp(high_audit, "1") == 0 &&
      memfile_high_fingerprint(*bmain, us->high_payload_fingerprint);
  /* Set the Edit restoration identity before this step is linked into
   * history. No fallible post-mark after the redo tail is retired. */
  if (separate_pending_edit_mark.object_uid) {
    us->separate_edit_object_uid = separate_pending_edit_mark.object_uid;
    us->separate_edit_mesh_uid = separate_pending_edit_mark.mesh_uid;
  }

  if (symmetry_pending_sculpt_mark.object_uid) {
    us->symmetry_sculpt_object_uid=symmetry_pending_sculpt_mark.object_uid;
    us->symmetry_sculpt_mesh_uid=symmetry_pending_sculpt_mark.mesh_uid;
  }

  /* Store the fact that we should not re-use old data with that undo step, and reset the Main
   * flag. */
  us->step.use_old_bmain_data = !bmain->use_memfile_full_barrier;
  bmain->use_memfile_full_barrier = false;

  return true;
}

static int memfile_undosys_step_id_reused_cb(LibraryIDLinkCallbackData *cb_data)
{
  ID *self_id = cb_data->self_id;
  ID *owner_id = cb_data->owner_id;
  ID **id_pointer = cb_data->id_pointer;
  /* Embedded IDs do not get tagged with #ID_TAG_UNDO_OLD_ID_REUSED_UNCHANGED currently (could be,
   * but would add extra processing, and by definition they always share that state with their
   * owner, as they are stored as 'regular data' in blend-files, not as independent IDs).
   *
   * NOTE: It seems that local IDs using embedded ones are never 'reused unchanged', this was
   * never caught before. However, if using `self_id` here, this assert gets triggered with
   * upcoming packed data. Probably because while packed data remains unchanged, it is handled like
   * regular local data by undo code, and like regular linked data. */
  BLI_assert((owner_id->tag & ID_TAG_UNDO_OLD_ID_REUSED_UNCHANGED) != 0);
  UNUSED_VARS_NDEBUG(owner_id);

  ID *id = *id_pointer;
  if (id != nullptr && !ID_IS_LINKED(id) && (id->tag & ID_TAG_UNDO_OLD_ID_REUSED_UNCHANGED) == 0) {
    bool do_stop_iter = true;
    if (GS(self_id->name) == ID_OB) {
      Object *ob_self = id_cast<Object *>(self_id);
      if (ob_self->type == OB_ARMATURE) {
        if (ob_self->data == id) {
          BLI_assert(GS(id->name) == ID_AR);
          if (ob_self->pose != nullptr) {
            /* We have a changed/re-read armature used by an unchanged armature object: our beloved
             * Bone pointers from the object's pose need their usual special treatment. */
            ob_self->pose->flag |= POSE_RECALC;
          }
        }
        else {
          /* Cannot stop iteration until we checked ob_self->data pointer... */
          do_stop_iter = false;
        }
      }
    }

    return do_stop_iter ? IDWALK_RET_STOP_ITER : IDWALK_RET_NOP;
  }

  return IDWALK_RET_NOP;
}

static void memfile_undosys_step_decode(
    bContext *C, Main *bmain, UndoStep *us_p, const eUndoStepDir undo_direction, bool is_final)
{
  const char *trace_env = std::getenv("BLENDER_LAYER_RESP_TRACE");
  const bool trace = trace_env && trace_env[0] && trace_env[0] != '0';
  const double trace_start = trace ? BLI_time_now_seconds() : 0.0;
  BLI_SCOPED_DEFER([&]() {
    if (trace) {
      std::printf("[LAYER_MEMFILE_DECODE] direction=%d step=%s total=%.3fms\n",
                  int(undo_direction), us_p->name, (BLI_time_now_seconds() - trace_start) * 1000.0);
      std::fflush(stdout);
    }
  });
  BLI_assert(undo_direction != STEP_INVALID);
  reinterpret_cast<MemFileUndoStep *>(us_p)->high_payload_decode_verified = false;
  /* D7-C05C: invalidate old live views before Main decode, including
   * reused depsgraphs and failed decodes. No old pointers survive this loop.
   * Deferred evaluator destruction remains owned by the native lifetime. */
  if (SubdivCCG::absolute_observation_enabled()) {
    for (Object &object : bmain->objects) {
      SculptSession *ss = object.runtime ? object.runtime->sculpt_session : nullptr;
      if (ss && ss->subdiv_ccg) {
        SubdivCCG &ccg = *ss->subdiv_ccg;
        {
          std::lock_guard lock(ccg.sculpt_dirty_position_grids_mutex);
          ccg.sculpt_absolute_external_write_locked();
        }
        /* The serialized editor decode boundary owns this live view.
         * Release detached storage outside the journal lock. */
        ccg.sculpt_absolute_coordinator_clear();
      }
    }
  }
  /* LAYER_CCG_UNDO_CACHE_GUARD_V1: remains active through scene/depsgraph
   * restoration, including destruction of evaluated meshes on workers. */
  const bke::multires_layers::undo_cache::ScopedDiscardCacheWrites layer_cache_restore_guard;
  if (bke::multires_layers::undo_cache::discard_active()) {
    /* Depsgraphs can be reused and cleaned up lazily AFTER decode returns.
     * Drop only the pending-write flags of obsolete, live layer CCGs now;
     * no persistent mesh, mask or layer payload is changed here. */
    for (Object &object : bmain->objects) {
      SculptSession *ss = object.runtime->sculpt_session;
      if (!ss || !ss->subdiv_ccg) {
        continue;
      }
      bool has_layers = false;
      for (const ModifierData &md : object.modifiers) {
        if (md.type == eModifierType_Multires &&
            !reinterpret_cast<const MultiresModifierData &>(md).sculpt_layers.is_empty())
        {
          has_layers = true;
          break;
        }
      }
      SubdivCCG &ccg = *ss->subdiv_ccg;
      if (!has_layers || (!ccg.dirty.coords && !ccg.dirty.hidden && !ccg.dirty.masks)) {
        continue;
      }
      std::printf("[LAYER_CCG_UNDO_GUARD] mode=DISCARD_PENDING direction=%d level=%d "
                  "dirty=%d/%d/%d\n", int(undo_direction), ccg.level,
                  int(ccg.dirty.coords), int(ccg.dirty.hidden), int(ccg.dirty.masks));
      std::fflush(stdout);
      ccg.dirty.coords = false;
      ccg.dirty.hidden = false;
      ccg.dirty.masks = false;
    }
  }

  bool use_old_bmain_data = true;

  if (USER_DEVELOPER_TOOL_TEST(&U, use_undo_legacy) || !(U.uiflag & USER_GLOBALUNDO)) {
    use_old_bmain_data = false;
  }
  else if (undo_direction == STEP_REDO) {
    /* The only time we should have to force a complete redo is when current step is tagged as a
     * redo barrier.
     * If previous step was not a memfile one should not matter here, current data in old bmain
     * should still always be valid for unchanged data-blocks. */
    if (us_p->use_old_bmain_data == false) {
      use_old_bmain_data = false;
    }
  }
  else if (undo_direction == STEP_UNDO) {
    /* Here we do not care whether current step is an undo barrier, since we are coming from
     * 'the future' we can still re-use old data. However, if *next* undo step
     * (i.e. the one immediately in the future, the one we are coming from)
     * is a barrier, then we have to force a complete undo.
     * Note that non-memfile undo steps **should** not be an issue anymore, since we handle
     * fine-grained update flags now.
     */
    UndoStep *us_next = us_p->next;
    if (us_next != nullptr) {
      if (us_next->use_old_bmain_data == false) {
        use_old_bmain_data = false;
      }
    }
  }

  /* Extract depsgraphs from current bmain (which may be freed during undo step reading),
   * and store them for re-use. */
  GHash *depsgraphs = nullptr;
  if (use_old_bmain_data) {
    depsgraphs = BKE_scene_undo_depsgraphs_extract(bmain);
  }

  ED_editors_exit(bmain, false);
  /* Ensure there's no preview job running. Unfinished previews will be scheduled for regeneration
   * via #PRV_TAG_RESTART_RENDERING in BKE_previewimg_blend_read. */
  ED_preview_kill_jobs(CTX_wm_manager(C), bmain);

  MemFileUndoStep *us = reinterpret_cast<MemFileUndoStep *>(us_p);
  const bool decoded = BKE_memfile_undo_decode(us->data, undo_direction, use_old_bmain_data, C);

  if (decoded) {
    for (UndoStep *us_iter = us_p->next; us_iter; us_iter = us_iter->next) {
      if (BKE_UNDOSYS_TYPE_IS_MEMFILE_SKIP(us_iter->type)) {
        continue;
      }
      us_iter->is_applied = false;
    }
    for (UndoStep *us_iter = us_p; us_iter; us_iter = us_iter->prev) {
      if (BKE_UNDOSYS_TYPE_IS_MEMFILE_SKIP(us_iter->type)) {
        continue;
      }
      us_iter->is_applied = true;
    }
  }
  else {
    us_p->decode_rejected_at = us_p;
    std::fprintf(stderr, "[BSE_MEMFILE_DECODE] rejected=1\n");
  }

  /* bmain has been freed. */
  bmain = CTX_data_main(C);
  ED_editors_init_for_undo(bmain);

  if (use_old_bmain_data) {
    /* Restore previous depsgraphs into current bmain. */
    BKE_scene_undo_depsgraphs_restore(bmain, depsgraphs);

    /* We need to inform depsgraph about re-used old IDs that would be using newly read
     * data-blocks, at least evaluated copies need to be updated... */
    ID *id = nullptr;
    FOREACH_MAIN_ID_BEGIN (bmain, id) {
      if (id->tag & ID_TAG_UNDO_OLD_ID_REUSED_UNCHANGED) {
        BKE_library_foreach_ID_link(
            bmain, id, memfile_undosys_step_id_reused_cb, nullptr, IDWALK_READONLY);
      }

      if (GS(id->name) == ID_SCE) {
        Scene *scene = reinterpret_cast<Scene *>(id);
        /* TODO: We should be able to restore these depsgraphs properly as part of
         * #BKE_scene_undo_depsgraphs_restore but this is currently only done for depsgraphs in the
         * scene.depsgraph_hash map. So the safest option is to just delete the following
         * depsgraphs for now. */
        if (scene->compositing_node_group) {
          /* Ensure undo calls from the UI update the interactive compositor preview depsgraph, see
           * #compo_initjob. */
          bke::CompositorRuntime &compositor_runtime = scene->runtime->compositor;
          DEG_graph_free(compositor_runtime.preview_depsgraph);
          compositor_runtime.preview_depsgraph = nullptr;
        }

        if (scene->runtime->sequencer.depsgraph) {
          /* Ensure that the depsgraph created in #get_depsgraph_for_scene_strip are updated. */
          bke::SequencerRuntime &seq_runtime = scene->runtime->sequencer;
          DEG_graph_free(seq_runtime.depsgraph);
          seq_runtime.depsgraph = nullptr;
        }
      }

      /* NOTE: Tagging `ID_RECALC_SYNC_TO_EVAL` here should not be needed in practice, since
       * modified IDs should already have other depsgraph update tags anyway.
       * However, for the sake of consistency, it's better to effectively use it,
       * since content of that ID pointer does have been modified. */
      uint recalc_flags = id->recalc | ((id->tag & ID_TAG_UNDO_OLD_ID_REREAD_IN_PLACE) ?
                                            ID_RECALC_SYNC_TO_EVAL :
                                            IDRecalcFlag(0));
      /* Tag depsgraph to update data-block for changes that happened between the
       * current and the target state, see direct_link_id_restore_recalc(). */
      if (recalc_flags != 0) {
        DEG_id_tag_update_ex(bmain, id, recalc_flags);
      }

      bNodeTree *nodetree = bke::node_tree_from_id(id);
      if (nodetree != nullptr) {
        recalc_flags = nodetree->id.recalc;
        if (id->tag & ID_TAG_UNDO_OLD_ID_REREAD_IN_PLACE) {
          recalc_flags |= ID_RECALC_SYNC_TO_EVAL;
        }
        if (recalc_flags != 0) {
          DEG_id_tag_update_ex(bmain, &nodetree->id, recalc_flags);
        }
      }
      if (GS(id->name) == ID_SCE) {
        Scene *scene = id_cast<Scene *>(id);
        if (scene->master_collection != nullptr) {
          recalc_flags = scene->master_collection->id.recalc;
          if (id->tag & ID_TAG_UNDO_OLD_ID_REREAD_IN_PLACE) {
            recalc_flags |= ID_RECALC_SYNC_TO_EVAL;
          }
          if (recalc_flags != 0) {
            DEG_id_tag_update_ex(bmain, &scene->master_collection->id, recalc_flags);
          }
        }
      }
    }
    FOREACH_MAIN_ID_END;

    FOREACH_MAIN_ID_BEGIN (bmain, id) {
      /* Clear temporary tag. */
      id->tag &= ~(ID_TAG_UNDO_OLD_ID_REUSED_UNCHANGED | ID_TAG_UNDO_OLD_ID_REUSED_NOUNDO |
                   ID_TAG_UNDO_OLD_ID_REREAD_IN_PLACE);

      /* We only start accumulating from this point, any tags set up to here
       * are already part of the current undo state. This is done in a second
       * loop because DEG_id_tag_update may set tags on other datablocks. */
      id->recalc_after_undo_push = 0;
      bNodeTree *nodetree = bke::node_tree_from_id(id);
      if (nodetree != nullptr) {
        nodetree->id.recalc_after_undo_push = 0;
      }
      if (GS(id->name) == ID_SCE) {
        Scene *scene = id_cast<Scene *>(id);
        if (scene->master_collection != nullptr) {
          scene->master_collection->id.recalc_after_undo_push = 0;
        }
      }
      else if (GS(id->name) == ID_OB) {
        /* In some cases when using memfile undo in sculpt mode, the object but not the
         * corresponding mesh will be tagged for an update, leading to invalid data and crashes.
         *
         * This is a band-aid mitigation for the 5.1 release, not a proper fix of the underlying
         * problem.
         *
         * See #152087 for more details. */
        Object *object = reinterpret_cast<Object *>(id);
        if (object->type == OB_MESH) {
          Mesh *mesh = id_cast<Mesh *>(object->data);
          if (object->mode == OB_MODE_SCULPT && mesh) {
            DEG_id_tag_update_ex(bmain, &mesh->id, ID_RECALC_GEOMETRY);
          }
        }
      }
    }
    FOREACH_MAIN_ID_END;
  }

  /* Diagnostic only: a successful read is not proof of recovered HIGH ownership.
   * Do not change cursor semantics after Main has already been replaced. */
  const char *high_audit = std::getenv("BLENDER_MULTIRES_MEMFILE_HIGH_AUDIT");
  if (decoded && high_audit && high_audit[0] == '1' && high_audit[1] == '\0') {
    try {
      uint64_t actual = 0;
      const bool comparable = us->high_payload_fingerprint_valid &&
                              memfile_high_fingerprint(*bmain, actual);
      std::fprintf(stderr, "[BSE_MEMFILE_HIGH_FINGERPRINT] comparable=%d match=%d quarantine_clear=0\n",
                   int(comparable), int(comparable && actual == us->high_payload_fingerprint));
      size_t checked = 0, rejected = 0;
      size_t duplicate_pages = 0;
      std::unordered_set<const void *> high_pages;
      for (const Object &object : bmain->objects) {
        if (object.type != OB_MESH || !object.data) {
          continue;
        }
        const Mesh &mesh = *id_cast<const Mesh *>(object.data);
        for (const ModifierData &md : object.modifiers) {
          if (md.type != eModifierType_Multires) {
            continue;
          }
          const auto &mmd = reinterpret_cast<const MultiresModifierData &>(md);
          if (mmd.sculpt_layers.is_empty()) {
            continue;
          }
          ++checked;
          const auto inventory = bke::multires_layers::inspect_storage(mmd, mesh, true);
          if (inventory.rejected ||
              inventory.binding != bke::multires_owner::Binding::Matched ||
              !bke::multires_layers::legacy_high_stack_write_allowed(mmd)) {
            ++rejected;
            continue;
          }
          for (const MultiresSculptLayer &layer : mmd.sculpt_layers) {
            if (!layer.disps) {
              continue;
            }
            if (layer.grids_num < 0 ||
                MEM_allocN_len(layer.disps) / sizeof(MDisps) < size_t(layer.grids_num)) {
              ++rejected;
              continue;
            }
            for (int i = 0; i < layer.grids_num; ++i) {
              const MDisps &grid = layer.disps[i];
              if (grid.disps && !high_pages.insert(grid.disps).second) {
                ++duplicate_pages;
              }
            }
          }
        }
      }
      us->high_payload_decode_verified = comparable &&
          actual == us->high_payload_fingerprint && rejected == 0 && duplicate_pages == 0;
      std::fprintf(stderr, "[BSE_MEMFILE_HIGH_CHECKPOINT] verified=%d quarantine_clear=0\n",
                   int(us->high_payload_decode_verified));
      std::fprintf(stderr, "[BSE_MEMFILE_HIGH_ALIAS] unique=%zu duplicates=%zu quarantine_clear=0\n",
                   high_pages.size(), duplicate_pages);
      std::fprintf(stderr, "[BSE_MEMFILE_HIGH_AUDIT] checked=%zu rejected=%zu quarantine_clear=0\n",
                   checked, rejected);
    }
    catch (...) {
      /* Optional diagnostics must never unwind an already committed Main decode. */
      std::fprintf(stderr, "[BSE_MEMFILE_HIGH_AUDIT] incomplete=1 quarantine_clear=0\n");
    }
  }

  if (is_final && us->symmetry_sculpt_object_uid) {
    const bool restored=decoded && memfile_symmetry_restore_sculpt(C,*us);
    std::fprintf(stderr,"[BSE_SYMMETRY_UNDO_MODE] direction=%d restored=%d\n",
                 int(undo_direction),int(restored));
  }

  if (is_final && us->separate_edit_object_uid) {
    const bool restored = decoded && memfile_separate_restore_edit(C, *us);
    /* A mode refusal is not an atomic rollback of the already-read Main.
     * Keep the diagnostic explicit; exact native campaign must reject it. */
    std::fprintf(stderr, "[BSE_SEPARATE_EDIT_RESTORE] direction=%d restored=%d\n",
                 int(undo_direction), int(restored));
  }

  WM_event_add_notifier(C, NC_SCENE | ND_LAYER_CONTENT, CTX_data_scene(C));
}

static void memfile_undosys_step_free(UndoStep *us_p)
{
  /* To avoid unnecessary slow down, free backwards
   * (so we don't need to merge when clearing all). */
  MemFileUndoStep *us = reinterpret_cast<MemFileUndoStep *>(us_p);
  /* A refused encoder may leave no payload. Never merge/free it as a
   * successfully encoded snapshot. */
  if (!us->data) {
    return;
  }
  if (us_p->next != nullptr) {
    UndoStep *us_next_p = BKE_undosys_step_same_type_next(us_p);
    if (us_next_p != nullptr) {
      MemFileUndoStep *us_next = reinterpret_cast<MemFileUndoStep *>(us_next_p);
      BLO_memfile_merge(&us->data->memfile, &us_next->data->memfile);
    }
  }

  BKE_memfile_undo_free(us->data);
}

/* Explicit fixture-only negative control for an uninitialized MemFile
 * push with a live Redo tail. Compare existing chunks and exact bytes.
 * Small ordinary scene only. */
bool ED_memfile_late_failure_probe(bContext *C, bool test_editor_limits)
{
  const char *enabled = std::getenv("BLENDER_T1539_MEMFILE_LATE_FIXTURE");
  UndoStack *stack = ED_undo_stack_get();
  if (!enabled || std::strcmp(enabled, "1") != 0 || !stack ||
      !stack->step_active || stack->step_init || stack->group_level != 0 ||
      stack->step_active->type != BKE_UNDOSYS_TYPE_MEMFILE ||
      (test_editor_limits ? stack->step_active->next != nullptr :
                            stack->step_active->next == nullptr)) {
    return false;
  }
  if (test_editor_limits &&
      (U.undosteps != 2 || U.undomemory != 1 ||
       BKE_undosys_step_push_type(stack, C) != BKE_UNDOSYS_TYPE_MEMFILE ||
       BLI_listbase_count(&stack->steps) < 4)) {
    return false;
  }

  struct Snapshot {
    std::vector<uint64_t> fields;
    std::vector<unsigned char> bytes;
  };
  const auto capture = [&](Snapshot &out) {
    constexpr size_t budget = size_t(32) * 1024 * 1024;
    const auto ptr = [&](const void *p) { out.fields.push_back(uint64_t(uintptr_t(p))); };
    ptr(stack->step_active);
    ptr(stack->step_active_memfile);
    ptr(stack->step_init);
    for (const UndoStep &step : stack->steps) {
      if (step.type != BKE_UNDOSYS_TYPE_MEMFILE) {
        return false;
      }
      ptr(&step);
      ptr(step.next);
      ptr(step.prev);
      out.fields.insert(out.fields.end(), {uint64_t(step.skip), uint64_t(step.is_applied),
          uint64_t(step.use_memfile_step), uint64_t(step.use_old_bmain_data),
          uint64_t(step.data_size)});
      const auto &us = reinterpret_cast<const MemFileUndoStep &>(step);
      if (!us.data) {
        return false;
      }
      ptr(us.data);
      const MemFile &mf = us.data->memfile;
      ptr(mf.shared_storage);
      out.fields.push_back(mf.size);
      out.fields.push_back(us.data->undo_size);
      for (const MemFileChunk &chunk : mf.chunks) {
        if (!chunk.buf || chunk.size > budget - out.bytes.size() ||
            out.fields.size() > 1024 * 1024) {
          return false;
        }
        ptr(&chunk);
        ptr(chunk.buf);
        out.fields.insert(out.fields.end(), {uint64_t(chunk.size), uint64_t(chunk.id_session_uid),
            uint64_t(chunk.is_identical), uint64_t(chunk.is_identical_future)});
        const auto *bytes = reinterpret_cast<const unsigned char *>(chunk.buf);
        out.bytes.insert(out.bytes.end(), bytes, bytes + chunk.size);
      }
    }
    return true;
  };

  Snapshot before, after;
  if (!capture(before) || before.bytes.empty()) {
    return false;
  }
  BLO_memfile_late_failure_probe_begin();
  struct Disarm {
    ~Disarm() { BLO_memfile_late_failure_probe_end(); }
  } disarm;
  eUndoPushReturn result = UNDO_PUSH_RET_FAILURE;
  if (test_editor_limits) {
    /* Real ED wrapper, including both limit decisions. It is void: the
     * positive injected-failure marker and exact stack equality are required. */
    ED_undo_push(C, "T1539 rejected late MemFile with limits");
  }
  else {
    result = BKE_undosys_step_push_with_type(
        stack, C, "T1539 rejected late MemFile", BKE_UNDOSYS_TYPE_MEMFILE);
  }
  const size_t matches = BLO_memfile_late_failure_probe_end();
  const bool same = capture(after) && before.fields == after.fields &&
                    before.bytes == after.bytes;
  const bool pass = !(result & UNDO_PUSH_RET_SUCCESS) && matches > 0 && same;
  std::printf("[T1539_MEMFILE_LATE] result=%s matches=%zu history_exact=%d bytes=%zu "
              "editor_limits=%d authority=0\n",
              pass ? "PASS" : "FAIL", matches, int(same), before.bytes.size(),
              int(test_editor_limits));
  std::fflush(stdout);
  return pass;
}

/* SEP10H1: bounded history witness for the actual forced Separate post push.
 * The native Edit steps may coexist with MemFile steps. Capture their list
 * metadata, and exact chunk identity/bytes for every MemFile, before any
 * injected failure. Never interpret a native step as MemFileUndoStep. */
struct SeparatePostHistoryWitness {
  std::vector<uint64_t> fields;
  std::vector<unsigned char> bytes;

  bool capture(const UndoStack &stack)
  {
    constexpr size_t budget = size_t(32) * 1024 * 1024;
    const auto ptr = [&](const void *p) { fields.push_back(uint64_t(uintptr_t(p))); };
    ptr(stack.step_active);
    ptr(stack.step_active_memfile);
    ptr(stack.step_init);
    fields.push_back(uint64_t(stack.group_level));
    for (const UndoStep &step : stack.steps) {
      if (fields.size() > 1024 * 1024) {
        return false;
      }
      ptr(&step);
      ptr(step.next);
      ptr(step.prev);
      ptr(step.type);
      fields.insert(fields.end(), {uint64_t(step.skip), uint64_t(step.is_applied),
          uint64_t(step.use_memfile_step), uint64_t(step.use_old_bmain_data),
          uint64_t(step.data_size)});
      if (step.type != BKE_UNDOSYS_TYPE_MEMFILE) {
        continue;
      }
      const auto &us = reinterpret_cast<const MemFileUndoStep &>(step);
      if (!us.data) {
        return false;
      }
      ptr(us.data);
      const MemFile &mf = us.data->memfile;
      ptr(mf.shared_storage);
      fields.push_back(us.separate_edit_object_uid);
      fields.push_back(us.separate_edit_mesh_uid);
      fields.push_back(us.symmetry_sculpt_object_uid);
      fields.push_back(us.symmetry_sculpt_mesh_uid);
      fields.push_back(mf.size);
      fields.push_back(us.data->undo_size);
      for (const MemFileChunk &chunk : mf.chunks) {
        if (!chunk.buf || chunk.size > budget - bytes.size() ||
            fields.size() > 1024 * 1024)
        {
          return false;
        }
        ptr(&chunk);
        ptr(chunk.buf);
        fields.insert(fields.end(), {uint64_t(chunk.size), uint64_t(chunk.id_session_uid),
            uint64_t(chunk.is_identical), uint64_t(chunk.is_identical_future)});
        const auto *data = reinterpret_cast<const unsigned char *>(chunk.buf);
        bytes.insert(bytes.end(), data, data + chunk.size);
      }
    }
    return !bytes.empty();
  }
};

/* SEP13E5E: caller retains the old owners until this actual writer returns.
 * A successful push is terminal; a rejected push permits scene rollback. */
bool ED_memfile_separate_commit(bContext *C, const char *name, bool inject_late_failure)
{
  UndoStack *stack = ED_undo_stack_get();
  Main *main = CTX_data_main(C);
  const Object *ob = CTX_data_active_object(C);
  if (!stack || !main || !stack->step_active ||
      stack->step_active->type != BKE_UNDOSYS_TYPE_MEMFILE ||
      stack->step_active->skip || stack->step_init || stack->group_level ||
      !ob || ob->mode != OB_MODE_EDIT || ob->type != OB_MESH || !ob->data ||
      !ob->id.session_uid || !ob->data->session_uid || !BKE_object_is_in_editmode(ob) ||
      separate_pending_edit_mark.object_uid) return false;
  /* F4-D: the paired pre-state must really be the active checkpoint of
   * these same persistent IDs, never a merely compatible MemFile step. */
  const auto &pre = *reinterpret_cast<const MemFileUndoStep *>(stack->step_active);
  if (!pre.data || stack->step_active_memfile != stack->step_active ||
      pre.separate_edit_object_uid != ob->id.session_uid ||
      pre.separate_edit_mesh_uid != ob->data->session_uid) {
    std::fprintf(stderr, "[BSE_SEPARATE_POST_PREFLIGHT] paired_ids=0 publish=0\n");
    return false;
  }
  /* Opt-in exact history witness also for real, non-injected rejection.
   * Keep the existing 32 MiB diagnostic budget; refuse before encoding
   * when a complete witness cannot be captured. */
  const char *history_flag = std::getenv("BLENDER_MULTIRES_HIGH_SEPARATE_HISTORY_V01");
  const bool verify_history = inject_late_failure ||
                              (history_flag && std::strcmp(history_flag, "1") == 0);
  SeparatePostHistoryWitness before, after;
  if (verify_history) {
    try {
      if (!before.capture(*stack)) {
        std::fprintf(stderr, "[BSE_SEPARATE_POST_PREFLIGHT] history_capture=0 publish=0\n");
        return false;
      }
    }
    catch (...) {
      return false;
    }
  }
  struct ScopedMark {
    ~ScopedMark() { separate_pending_edit_mark = {}; }
  } mark;
  separate_pending_edit_mark = {ob->id.session_uid, ob->data->session_uid};
  const bool old_barrier = main->use_memfile_full_barrier;
  main->use_memfile_full_barrier = true;
  main->is_memfile_undo_flush_needed = true;
  struct ScopedFault {
    bool armed;
    ~ScopedFault() { if (armed) BLO_memfile_late_failure_probe_end(); }
  } fault{inject_late_failure};
  if (fault.armed) BLO_memfile_late_failure_probe_begin();
  const eUndoPushReturn result = BKE_undosys_step_push_with_type(
      stack, C, name, BKE_UNDOSYS_TYPE_MEMFILE);
  const size_t matches = fault.armed ? BLO_memfile_late_failure_probe_end() : 0;
  fault.armed = false;
  if (!(result & UNDO_PUSH_RET_SUCCESS)) {
    main->use_memfile_full_barrier = old_barrier;
    main->is_memfile_undo_flush_needed = true;
    bool exact = false;
    if (verify_history) {
      try {
        exact = after.capture(*stack) && before.fields == after.fields &&
                before.bytes == after.bytes;
      }
      catch (...) {
        exact = false;
      }
    }
    std::fprintf(stderr,
        "[BSE_SEPARATE_POST_DECISION] committed=0 late_matches=%zu history_exact=%d\n",
        matches, int(exact));
    return false;
  }
  /* A successful writer must not be followed by scene rollback, even if a
   * requested fault failed to arm. The runner rejects that latter outcome. */
  std::fprintf(stderr,
      "[BSE_SEPARATE_POST_DECISION] committed=1 late_matches=%zu history_exact=0\n", matches);
  return true;
}

/* Reuse the deferred-redo MemFile writer and its actual chunk witness.
 * The caller holds the corrected original escrow for the terminal call.
 * No parallel history or manual snapshot is introduced. */
static bool memfile_symmetry_checkpoint(bContext *C,bool anchor,bool inject_late_failure)
{
  const char *enabled=std::getenv("BSE_SYM01_UNDO_FIXTURE");
  auto *stack=ED_undo_stack_get();
  Main *main=CTX_data_main(C);
  auto *ob=CTX_data_active_object(C);
  const auto *wm=CTX_wm_manager(C);
  if (!G.background || !enabled || std::strcmp(enabled,"1") || !stack || !main || !ob ||
      !wm || wm->op_undo_depth!=(anchor?0:1) || !(U.uiflag & USER_GLOBALUNDO) ||
      U.undosteps<3 || U.undomemory!=0 || stack->steps.count()>=U.undosteps ||
      !stack->step_active || stack->step_active->skip || stack->step_init || stack->group_level ||
      ob->type!=OB_MESH || ob->mode!=OB_MODE_SCULPT || !ob->data ||
      std::strcmp(ob->id.name+2,"SYM01_CORRECTED_DISPOSABLE") ||
      !ob->id.session_uid || !ob->data->session_uid ||
      multires_publication_recovery_required(*ob) ||
      separate_pending_edit_mark.object_uid || symmetry_pending_sculpt_mark.object_uid)
    return false;
  for (const Object &other:main->objects) {
    if (&other!=ob && (other.mode!=OB_MODE_OBJECT || other.id.lib || other.id.override_library))
      return false;
  }
  const auto *ss=ob->runtime->sculpt_session;
  if (!ss || !ss->subdiv_ccg || !ss->multires_ccg_view_valid() ||
      ss->cache || ss->filter_cache || ss->expand_cache || ss->bm ||
      ss->subdiv_ccg->dirty.coords || ss->subdiv_ccg->dirty.masks ||
      ss->subdiv_ccg->dirty.hidden || (!anchor && ss->needs_flush_to_id)) return false;
  if (!anchor) {
    if (stack->step_active->type!=BKE_UNDOSYS_TYPE_MEMFILE ||
        stack->step_active_memfile!=stack->step_active ||
        std::strcmp(stack->step_active->name,"SYM01 Corrected Baseline")) return false;
    const auto &pre=*reinterpret_cast<const MemFileUndoStep *>(stack->step_active);
    if (pre.symmetry_sculpt_object_uid!=ob->id.session_uid ||
        pre.symmetry_sculpt_mesh_uid!=ob->data->session_uid) return false;
  }
  SeparatePostHistoryWitness before,after;
  if (!anchor && !before.capture(*stack)) return false;
  struct ScopedMark {
    ~ScopedMark() { symmetry_pending_sculpt_mark={}; }
  } mark;
  symmetry_pending_sculpt_mark={ob->id.session_uid,ob->data->session_uid};
  const bool old_barrier=main->use_memfile_full_barrier;
  main->use_memfile_full_barrier=true;
  main->is_memfile_undo_flush_needed=true;
  struct ScopedFault {
    bool armed;
    ~ScopedFault() { if (armed) BLO_memfile_late_failure_probe_end(); }
  } fault{inject_late_failure};
  if (fault.armed) BLO_memfile_late_failure_probe_begin();
  const eUndoPushReturn result=BKE_undosys_step_push_with_type(
      stack,C,anchor?"SYM01 Corrected Baseline":"SYM01 Corrected Symmetry",BKE_UNDOSYS_TYPE_MEMFILE);
  const size_t matches=fault.armed?BLO_memfile_late_failure_probe_end():0;
  fault.armed=false;
  if (!(result & UNDO_PUSH_RET_SUCCESS)) {
    main->use_memfile_full_barrier=old_barrier;
    main->is_memfile_undo_flush_needed=true;
    bool exact=anchor;
    if (!anchor) {
      try { exact=after.capture(*stack) && before.fields==after.fields && before.bytes==after.bytes; }
      catch (...) { exact=false; }
    }
    std::fprintf(stderr,"[BSE_SYMMETRY_UNDO_DECISION] anchor=%d committed=0 late_matches=%zu history_exact=%d\n",
                 int(anchor),matches,int(exact));
    /* Only the disposable fault lane: ambiguous history must not be
     * reported as an ordinary rollback of an unlinked post-step. */
    if (!exact) std::abort();
    return false;
  }
  std::fprintf(stderr,"[BSE_SYMMETRY_UNDO_DECISION] anchor=%d committed=1 late_matches=%zu history_exact=0\n",
               int(anchor),matches);
  return true;
}

bool ED_memfile_symmetry_anchor(bContext *C)
{
  return memfile_symmetry_checkpoint(C,true,false);
}

bool ED_memfile_symmetry_commit(bContext *C,bool inject_late_failure)
{
  return memfile_symmetry_checkpoint(C,false,inject_late_failure);
}

eUndoPushReturn ED_memfile_separate_post_retry_probe(bContext *C, const char *name)
{
  UndoStack *stack = ED_undo_stack_get();
  Main *bmain = CTX_data_main(C);
  /* The caller has already checked ordinary Separate post-state admission.
   * Require an actual Redo tail so that retention is not a vacuous witness.
   * If this diagnostic cannot arm, attempt the normal push rather than
   * intentionally leaving a changed scene without any Undo checkpoint. */
  SeparatePostHistoryWitness before, after;
  if (!stack || !bmain) {
    return UNDO_PUSH_RET_FAILURE;
  }
  if (!stack->step_active ||
      stack->step_active->type != BKE_UNDOSYS_TYPE_MEMFILE ||
      !stack->step_active->next || stack->step_init || stack->group_level != 0 ||
      !before.capture(*stack))
  {
    std::fprintf(stderr, "[BSE_SEPARATE_UNDO_RETRY] not_armed=1\n");
    return BKE_undosys_step_push_with_type(stack, C, name, BKE_UNDOSYS_TYPE_MEMFILE);
  }

  UndoStep *const predecessor = stack->step_active;
  BLO_memfile_late_failure_probe_begin();
  struct Disarm {
    ~Disarm() { BLO_memfile_late_failure_probe_end(); }
  };
  eUndoPushReturn first = UNDO_PUSH_RET_FAILURE;
  size_t matches = 0;
  {
    Disarm disarm;
    first = BKE_undosys_step_push_with_type(stack, C, name, BKE_UNDOSYS_TYPE_MEMFILE);
    matches = BLO_memfile_late_failure_probe_end();
  }
  const bool exact = after.capture(*stack) && before.fields == after.fields &&
                     before.bytes == after.bytes;
  const bool refused = !(first & UNDO_PUSH_RET_SUCCESS);
  std::fprintf(stderr,
               "[BSE_SEPARATE_UNDO_RETRY] late_matches=%zu refused=%d history_exact=%d redo_retained=%d\n",
               matches, int(refused), int(exact),
               int(stack->step_active == predecessor && predecessor->next != nullptr));
  /* Never retry an unproven failure or a push which already committed.
   * In particular, do not claim to roll back the scene on writer refusal. */
  if (!refused || !matches || !exact || (first & UNDO_PUSH_RET_OVERRIDE_CHANGED)) {
    return first;
  }
  bmain->use_memfile_full_barrier = true;
  bmain->is_memfile_undo_flush_needed = true;
  const eUndoPushReturn second = BKE_undosys_step_push_with_type(
      stack, C, name, BKE_UNDOSYS_TYPE_MEMFILE);
  const bool committed = (second & UNDO_PUSH_RET_SUCCESS) &&
                         stack->step_active != predecessor &&
                         stack->step_active->type == BKE_UNDOSYS_TYPE_MEMFILE &&
                         stack->step_active->prev == predecessor &&
                         !stack->step_active->next &&
                         !stack->step_active->use_old_bmain_data;
  std::fprintf(stderr, "[BSE_SEPARATE_UNDO_RETRY] retry_committed=%d redo_retired=%d\n",
               int(committed), int(stack->step_active && !stack->step_active->next));
  return second;
}

void ED_memfile_undosys_type(UndoType *ut)
{
  ut->name = "Global Undo";
  ut->poll = memfile_undosys_poll;
  ut->step_encode = memfile_undosys_step_encode;
  ut->step_encode_preflight = memfile_undosys_step_preflight;
  ut->step_decode = memfile_undosys_step_decode;
  ut->step_free = memfile_undosys_step_free;

  ut->flags = 0;

  ut->step_size = sizeof(MemFileUndoStep);
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Utilities
 * \{ */
bool ED_undosys_autosave_compatible(UndoStack *ustack)
{
  if (!ustack->step_active) {
    return false;
  }

  return ELEM(ustack->step_active->type, BKE_UNDOSYS_TYPE_MEMFILE, BKE_UNDOSYS_TYPE_IMAGE);
}

void ED_undosys_stack_memfile_id_changed_tag(UndoStack *ustack, ID *id)
{
  UndoStep *us = ustack->step_active;
  if (id == nullptr || us == nullptr || us->type != BKE_UNDOSYS_TYPE_MEMFILE) {
    return;
  }

  MemFile *memfile = &(reinterpret_cast<MemFileUndoStep *>(us))->data->memfile;
  for (MemFileChunk &mem_chunk : memfile->chunks) {
    if (mem_chunk.id_session_uid == id->session_uid) {
      mem_chunk.is_identical_future = false;
      break;
    }
  }
}

/** \} */

}  // namespace blender
