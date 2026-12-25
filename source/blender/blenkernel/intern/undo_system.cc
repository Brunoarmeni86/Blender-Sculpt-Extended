/* SPDX-FileCopyrightText: 2023 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup bke
 *
 * Used by ED_undo.hh, internal implementation.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "CLG_log.h"

#include "BLI_listbase.h"
#include "BLI_string.h"
#include "BLI_sys_types.h"
#include "BLI_utildefines.h"

#include "BLT_translation.hh"

#include "DNA_listBase.h"
#include "DNA_windowmanager_types.h"

#include "BKE_context.hh"
#include "BKE_global.hh"
#include "BKE_lib_id.hh"
#include "BKE_lib_override.hh"
#include "BKE_library.hh"
#include "BKE_main.hh"
#include "BKE_undo_system.hh"

#include "RNA_access.hh"

#include "MEM_guardedalloc.h"

/* Header to pull symbols from the file which otherwise might get stripped away. */
#include "BKE_blender_undo.hh"

namespace blender {

#define undo_stack _wm_undo_stack_disallow /* pass in as a variable always. */

/** Odd requirement of Blender that we always keep a memfile undo in the stack. */
#define WITH_GLOBAL_UNDO_KEEP_ONE

/** Make sure all ID's created at the point we add an undo step that uses ID's. */
#define WITH_GLOBAL_UNDO_ENSURE_UPDATED

/**
 * Make sure we don't apply edits on top of a newer memfile state, see: #56163.
 * \note Keep an eye on this, could solve differently.
 */
#define WITH_GLOBAL_UNDO_CORRECT_ORDER

/** We only need this locally. */
static CLG_LogRef LOG = {"undo"};

/* -------------------------------------------------------------------- */
/** \name Undo Types
 * \{ */

const UndoType *BKE_UNDOSYS_TYPE_IMAGE = nullptr;
const UndoType *BKE_UNDOSYS_TYPE_MEMFILE = nullptr;
const UndoType *BKE_UNDOSYS_TYPE_PAINTCURVE = nullptr;
const UndoType *BKE_UNDOSYS_TYPE_PARTICLE = nullptr;
const UndoType *BKE_UNDOSYS_TYPE_SCULPT = nullptr;
const UndoType *BKE_UNDOSYS_TYPE_EDIT_MESH = nullptr;
const UndoType *BKE_UNDOSYS_TYPE_TEXT = nullptr;

static ListBaseT<UndoType> g_undo_types = {nullptr, nullptr};

/* An unused function with public linkage just to ensure symbols from the blender_undo.cc are not
 * stripped. */
void bke_undo_system_linker_workaround();
void bke_undo_system_linker_workaround()
{
  BLI_assert_unreachable();
  BKE_memfile_undo_free(nullptr);
}

static const UndoType *BKE_undosys_type_from_context(bContext *C)
{
  for (const UndoType &ut : g_undo_types) {
    /* No poll means we don't check context. */
    if (ut.poll && ut.poll(C)) {
      return &ut;
    }
  }
  return nullptr;
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Internal Nested Undo Checks
 *
 * Make sure we're not running undo operations from 'step_encode', 'step_decode' callbacks.
 * bugs caused by this situation aren't _that_ hard to spot but aren't always so obvious.
 * Best we have a check which shows the problem immediately.
 * \{ */

#define WITH_NESTED_UNDO_CHECK

#ifdef WITH_NESTED_UNDO_CHECK
static bool g_undo_callback_running = false;
#  define UNDO_NESTED_ASSERT(state) BLI_assert(g_undo_callback_running == state)
#  define UNDO_NESTED_CHECK_BEGIN \
    { \
      UNDO_NESTED_ASSERT(false); \
      g_undo_callback_running = true; \
    } \
    ((void)0)
#  define UNDO_NESTED_CHECK_END \
    { \
      UNDO_NESTED_ASSERT(true); \
      g_undo_callback_running = false; \
    } \
    ((void)0)
#else
#  define UNDO_NESTED_ASSERT(state) ((void)0)
#  define UNDO_NESTED_CHECK_BEGIN ((void)0)
#  define UNDO_NESTED_CHECK_END ((void)0)
#endif

/** \} */

/* -------------------------------------------------------------------- */
/** \name Internal Callback Wrappers
 *
 * #UndoRefID is simply a way to avoid in-lining name copy and lookups,
 * since it's easy to forget a single case when done inline (crashing in some cases).
 *
 * \{ */

static void undosys_id_ref_store(void * /*user_data*/, UndoRefID *id_ref)
{
  BLI_assert(id_ref->name[0] == '\0');
  if (id_ref->ptr) {
    STRNCPY(id_ref->name, id_ref->ptr->name);
    if (id_ref->ptr->lib) {
      STRNCPY(id_ref->library_filepath_abs, id_ref->ptr->lib->runtime->filepath_abs);
    }
    else {
      id_ref->library_filepath_abs[0] = '\0';
    }
    /* Not needed, just prevents stale data access. */
    id_ref->ptr = nullptr;
  }
}

static void undosys_id_ref_resolve(void *user_data, UndoRefID *id_ref)
{
  /* NOTE: we could optimize this,
   * for now it's not too bad since it only runs when we access undo! */
  Main *bmain = static_cast<Main *>(user_data);
  id_ref->ptr = BKE_libblock_find_name_and_library_filepath(
      bmain,
      GS(id_ref->name),
      id_ref->name + 2,
      (id_ref->library_filepath_abs[0] ? id_ref->library_filepath_abs : nullptr));
}

static bool undosys_step_encode(bContext *C, Main *bmain, UndoStack *ustack, UndoStep *us)
{
  CLOG_DEBUG(&LOG, "addr=%p, name='%s', type='%s'", us, us->name, us->type->name);
  UNDO_NESTED_CHECK_BEGIN;
  bool ok = us->type->step_encode(C, bmain, us);
  UNDO_NESTED_CHECK_END;
  if (ok) {
    if (us->type->step_foreach_ID_ref != nullptr) {
      /* Don't use from context yet because sometimes context is fake and
       * not all members are filled in. */
      us->type->step_foreach_ID_ref(us, undosys_id_ref_store, bmain);
    }

#ifdef WITH_GLOBAL_UNDO_CORRECT_ORDER
    if (us->type == BKE_UNDOSYS_TYPE_MEMFILE) {
      ustack->step_active_memfile = us;
    }
#endif
  }
  if (ok == false) {
    CLOG_DEBUG(&LOG, "encode callback didn't create undo step");
  }
  return ok;
}

static bool undosys_step_decode(bContext *C,
                                Main *bmain,
                                UndoStack *ustack,
                                UndoStep *us,
                                const eUndoStepDir dir,
                                bool is_final)
{
  CLOG_DEBUG(&LOG, "addr=%p, name='%s', type='%s'", us, us->name, us->type->name);

  if (us->type->step_foreach_ID_ref) {
#ifdef WITH_GLOBAL_UNDO_CORRECT_ORDER
    if (us->type != BKE_UNDOSYS_TYPE_MEMFILE) {
      for (UndoStep *us_iter = us->prev; us_iter; us_iter = us_iter->prev) {
        if (us_iter->type == BKE_UNDOSYS_TYPE_MEMFILE) {
          if (us_iter == ustack->step_active_memfile) {
            /* Common case, we're already using the last memfile state. */
          }
          else {
            /* Load the previous memfile state so any ID's referenced in this
             * undo step will be correctly resolved, see: #56163. */
            const char *trace_env = std::getenv("BLENDER_LAYER_RESP_TRACE");
            if (trace_env && trace_env[0] && trace_env[0] != '0') {
              std::printf("[LAYER_UNDO_MEMFILE_SWITCH] native_step=%s checkpoint=%s "
                          "active_checkpoint=%s\n",
                          us->name, us_iter->name,
                          ustack->step_active_memfile ? ustack->step_active_memfile->name : "NONE");
              std::fflush(stdout);
            }
            undosys_step_decode(C, bmain, ustack, us_iter, dir, false);
            if (us_iter->decode_rejected_at) {
              us_iter->decode_rejected_at = nullptr;
              us->decode_rejected_at = us;
              return false;
            }
            /* May have been freed on memfile read. */
            bmain = G_MAIN;
          }
          break;
        }
      }
    }
#endif
    /* Don't use from context yet because sometimes context is fake and
     * not all members are filled in. */
    us->type->step_foreach_ID_ref(us, undosys_id_ref_resolve, bmain);
  }

  us->decode_rejected_at = nullptr;
  UNDO_NESTED_CHECK_BEGIN;
  us->type->step_decode(C, bmain, us, dir, is_final);
  UNDO_NESTED_CHECK_END;

#ifdef WITH_GLOBAL_UNDO_CORRECT_ORDER
  if (us->type == BKE_UNDOSYS_TYPE_MEMFILE && !us->decode_rejected_at) {
    ustack->step_active_memfile = us;
  }
#endif
  return true; /* The requested decoder was invoked. */
}

/* Initialized steps are not linked into history. Never unlink them. */
static void undosys_step_free_pending(UndoStack *ustack)
{
  UndoStep *us = ustack->step_init;
  BLI_assert(us != nullptr);
  BLI_assert(BLI_findindex(&ustack->steps, us) == -1);
  BLI_assert(ustack->step_active != us);
  ustack->step_init = nullptr;
  UNDO_NESTED_CHECK_BEGIN;
  us->type->step_free(us);
  UNDO_NESTED_CHECK_END;
  MEM_delete(us);
}

static void undosys_step_free_and_unlink(UndoStack *ustack, UndoStep *us)
{
  CLOG_DEBUG(&LOG, "addr=%p, name='%s', type='%s'", us, us->name, us->type->name);
  UNDO_NESTED_CHECK_BEGIN;
  us->type->step_free(us);
  UNDO_NESTED_CHECK_END;

  BLI_remlink(&ustack->steps, us);
  MEM_delete(us);

#ifdef WITH_GLOBAL_UNDO_CORRECT_ORDER
  if (ustack->step_active_memfile == us) {
    ustack->step_active_memfile = nullptr;
  }
#endif
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Undo Stack
 * \{ */

#ifndef NDEBUG
static void undosys_stack_validate(UndoStack *ustack, bool expect_non_empty)
{
  if (ustack->step_active != nullptr) {
    BLI_assert(!ustack->steps.is_empty());
    BLI_assert(BLI_findindex(&ustack->steps, ustack->step_active) != -1);
  }
  if (expect_non_empty) {
    BLI_assert(!ustack->steps.is_empty());
  }
}
#else
static void undosys_stack_validate(UndoStack * /*ustack*/, bool /*expect_non_empty*/) {}
#endif

UndoStack *BKE_undosys_stack_create()
{
  UndoStack *ustack = MEM_new_zeroed<UndoStack>(__func__);
  return ustack;
}

void BKE_undosys_stack_destroy(UndoStack *ustack)
{
  BKE_undosys_stack_clear(ustack);
  MEM_delete(ustack);
}

void BKE_undosys_stack_clear(UndoStack *ustack)
{
  UNDO_NESTED_ASSERT(false);
  CLOG_DEBUG(&LOG, "steps=%d", ustack->steps.count());
  for (UndoStep *us = static_cast<UndoStep *>(ustack->steps.last), *us_prev; us; us = us_prev) {
    us_prev = us->prev;
    undosys_step_free_and_unlink(ustack, us);
  }
  if (ustack->step_init) {
    undosys_step_free_pending(ustack);
  }
  ustack->steps.clear_no_delete();
  ustack->step_active = nullptr;
}

void BKE_undosys_stack_clear_active(UndoStack *ustack)
{
  /* Remove active and all following undo-steps. */
  UndoStep *us = ustack->step_active;

  if (us) {
    ustack->step_active = us->prev;
    bool is_not_empty = ustack->step_active != nullptr;

    while (ustack->steps.last != ustack->step_active) {
      UndoStep *us_iter = static_cast<UndoStep *>(ustack->steps.last);
      undosys_step_free_and_unlink(ustack, us_iter);
      undosys_stack_validate(ustack, is_not_empty);
    }
  }
}

/* Caller is responsible for handling active. */
static void undosys_stack_clear_all_last(UndoStack *ustack, UndoStep *us)
{
  if (us) {
    bool is_not_empty = true;
    UndoStep *us_iter;
    do {
      us_iter = static_cast<UndoStep *>(ustack->steps.last);
      BLI_assert(us_iter != ustack->step_active);
      undosys_step_free_and_unlink(ustack, us_iter);
      undosys_stack_validate(ustack, is_not_empty);
    } while (us != us_iter);
  }
}

static void undosys_stack_clear_all_first(UndoStack *ustack, UndoStep *us, UndoStep *us_exclude)
{
  if (us && us == us_exclude) {
    us = us->prev;
  }

  if (us) {
    bool is_not_empty = true;
    UndoStep *us_iter;
    do {
      us_iter = static_cast<UndoStep *>(ustack->steps.first);
      if (us_iter == us_exclude) {
        us_iter = us_iter->next;
      }
      BLI_assert(us_iter != ustack->step_active);
      undosys_step_free_and_unlink(ustack, us_iter);
      undosys_stack_validate(ustack, is_not_empty);
    } while (us != us_iter);
  }
}

static bool undosys_stack_push_main(UndoStack *ustack, const char *name, Main *bmain)
{
  UNDO_NESTED_ASSERT(false);
  BLI_assert(ustack->step_init == nullptr);
  CLOG_DEBUG(&LOG, "Push main '%s'", name);
  bContext *C_temp = CTX_create();
  CTX_data_main_set(C_temp, bmain);
  eUndoPushReturn ret = BKE_undosys_step_push_with_type(
      ustack, C_temp, name, BKE_UNDOSYS_TYPE_MEMFILE);
  CTX_free(C_temp);
  return (ret & UNDO_PUSH_RET_SUCCESS);
}

void BKE_undosys_stack_init_from_main(UndoStack *ustack, Main *bmain)
{
  UNDO_NESTED_ASSERT(false);
  undosys_stack_push_main(ustack, IFACE_("Original"), bmain);
}

void BKE_undosys_stack_init_from_context(UndoStack *ustack, bContext *C)
{
  const UndoType *ut = BKE_undosys_type_from_context(C);
  if (!ELEM(ut, nullptr, BKE_UNDOSYS_TYPE_MEMFILE)) {
    BKE_undosys_step_push_with_type(ustack, C, IFACE_("Original Mode"), ut);
  }
}

bool BKE_undosys_stack_has_undo(const UndoStack *ustack, const char *name)
{
  if (name) {
    const UndoStep *us = static_cast<UndoStep *>(
        BLI_rfindstring(&ustack->steps, name, offsetof(UndoStep, name)));
    return us && us->prev;
  }

  return !ustack->steps.is_empty();
}

bool BKE_undosys_stack_has_redo(const UndoStack *ustack)
{
  if (!ustack->step_active) {
    return false;
  }
  return ustack->step_active->next != nullptr;
}

UndoStep *BKE_undosys_stack_active_with_type(UndoStack *ustack, const UndoType *ut)
{
  UndoStep *us = ustack->step_active;
  while (us && (us->type != ut)) {
    us = us->prev;
  }
  return us;
}

UndoStep *BKE_undosys_stack_init_or_active_with_type(UndoStack *ustack, const UndoType *ut)
{
  UNDO_NESTED_ASSERT(false);
  if (ustack->step_init && (ustack->step_init->type == ut)) {
    return ustack->step_init;
  }
  return BKE_undosys_stack_active_with_type(ustack, ut);
}

/* UNDO_MEMORY_ASYNC_V01: only the main thread publishes the generic cached size. */
size_t BKE_undosys_step_data_size_get(UndoStep *us)
{
  if (us->type->step_memory_size_get) {
    us->data_size = us->type->step_memory_size_get(us);
  }
  return us->data_size;
}

void BKE_undosys_stack_limit_steps_and_memory(UndoStack *ustack, int steps, size_t memory_limit)
{
  UNDO_NESTED_ASSERT(false);
  if ((steps == -1) && (memory_limit == 0)) {
    return;
  }

  CLOG_DEBUG(&LOG, "Limit steps=%d, memory_limit=%zu", steps, memory_limit);
  UndoStep *us;
  UndoStep *us_exclude = nullptr;
  /* keep at least two (original + other) */
  size_t data_size_all = 0;
  size_t us_count = 0;
  for (us = static_cast<UndoStep *>(ustack->steps.last); us && us->prev; us = us->prev) {
    if (memory_limit) {
      data_size_all += BKE_undosys_step_data_size_get(us);
      if (data_size_all > memory_limit) {
        CLOG_DEBUG(&LOG,
                   "At step %zu: data_size_all=%zu >= memory_limit=%zu",
                   us_count,
                   data_size_all,
                   memory_limit);
        break;
      }
    }
    if (steps != -1) {
      if (us_count == steps) {
        break;
      }
      if (us->skip == false) {
        us_count += 1;
      }
    }
  }

  CLOG_DEBUG(&LOG, "Total steps %zu: data_size_all=%zu", us_count, data_size_all);

  if (us) {
#ifdef WITH_GLOBAL_UNDO_KEEP_ONE
    /* Hack, we need to keep at least one BKE_UNDOSYS_TYPE_MEMFILE. */
    if (us->type != BKE_UNDOSYS_TYPE_MEMFILE) {
      us_exclude = us->prev;
      while (us_exclude && us_exclude->type != BKE_UNDOSYS_TYPE_MEMFILE) {
        us_exclude = us_exclude->prev;
      }
      /* Once this is outside the given number of 'steps', undoing onto this state
       * may skip past many undo steps which is confusing, instead,
       * disallow stepping onto this state entirely. */
      if (us_exclude) {
        us_exclude->skip = true;
      }
    }
#endif
    /* Free from first to last, free functions may update de-duplication info
     * (see #MemFileUndoStep). */
    undosys_stack_clear_all_first(ustack, us->prev, us_exclude);
  }
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Undo Step
 * \{ */

UndoStep *BKE_undosys_step_push_init_with_type(UndoStack *ustack,
                                               bContext *C,
                                               const char *name,
                                               const UndoType *ut,
                                               const bool defer_redo_retirement)
{
  UNDO_NESTED_ASSERT(false);
  if (defer_redo_retirement && (!ustack || ustack->step_init ||
                                ut->step_foreach_ID_ref || ut != BKE_UNDOSYS_TYPE_SCULPT)) {
    return nullptr;
  }
  if (ut->step_encode_init) {
    const bool python_no_undo = ustack->sculpt_python_no_undo &&
                                ut == BKE_UNDOSYS_TYPE_SCULPT;
    const bool preserve_redo = defer_redo_retirement || python_no_undo;
    undosys_stack_validate(ustack, false);

    if (UndoStep *us = ustack->step_init) {
    const char *meta_audit = std::getenv("BLENDER_SCULPT_METADATA_UNDO_AUDIT_V01");
  if (meta_audit && std::strcmp(meta_audit, "1") == 0) {
        std::printf("[METADATA_UNDO_OWNER] phase=REPLACE step=%p name=%s type=%s\n", static_cast<void *>(us), us->name, us->type->name);
        std::fflush(stdout);
      }
      undosys_step_free_pending(ustack);
    }
    if (!preserve_redo && ustack->step_active) {
      undosys_stack_clear_all_last(ustack, ustack->step_active->next);
    }

    UndoStep *us = static_cast<UndoStep *>(MEM_new_zeroed(ut->step_size, __func__));
    if (name != nullptr) {
      STRNCPY(us->name, name);
    }
    us->type = ut;
    us->defer_redo_retirement = preserve_redo;
    us->sculpt_python_no_undo = python_no_undo;
    ustack->step_init = us;
    const char *meta_audit = std::getenv("BLENDER_SCULPT_METADATA_UNDO_AUDIT_V01");
  if (meta_audit && std::strcmp(meta_audit, "1") == 0) {
      std::printf("[METADATA_UNDO_OWNER] phase=INIT stack=%p step=%p name=%s type=%s\n", static_cast<void *>(ustack), static_cast<void *>(us), us->name, ut->name);
      std::fflush(stdout);
    }
    CLOG_INFO(&LOG, "Initialize type='%s'", ut->name);
    CLOG_DEBUG(&LOG, "addr=%p, name='%s', type='%s'", us, us->name, us->type->name);
    ut->step_encode_init(C, us);
    undosys_stack_validate(ustack, false);
    return us;
  }

  return nullptr;
}

bool BKE_undosys_step_cancel_pending(UndoStack *ustack,
                                    const UndoStep *expected,
                                    const UndoType *type)
{
  UNDO_NESTED_ASSERT(false);
  if (!ustack || !expected || !type || ustack->step_init != expected ||
      expected->type != type || ustack->step_active == expected ||
      BLI_findindex(&ustack->steps, expected) != -1)
  {
    return false;
  }
  undosys_step_free_pending(ustack);
  undosys_stack_validate(ustack, false);
  return true;
}

UndoStep *BKE_undosys_step_push_init(UndoStack *ustack, bContext *C, const char *name)
{
  UNDO_NESTED_ASSERT(false);
  const UndoType *ut = BKE_undosys_type_from_context(C);
  if (ut == nullptr) {
    return nullptr;
  }
  return BKE_undosys_step_push_init_with_type(ustack, C, name, ut);
}

eUndoPushReturn BKE_undosys_step_push_with_type(UndoStack *ustack,
                                                bContext *C,
                                                const char *name,
                                                const UndoType *ut)
{
  BLI_assert((ut->flags & UNDOTYPE_FLAG_NEED_CONTEXT_FOR_ENCODE) == 0 || C != nullptr);

  UNDO_NESTED_ASSERT(false);
  undosys_stack_validate(ustack, false);
  bool is_not_empty = ustack->step_active != nullptr;
  eUndoPushReturn retval = UNDO_PUSH_RET_FAILURE;

  if (ustack->step_init && ustack->step_init->type != ut) {
    return retval;
  }

  /* For uninitialized MemFile pushes, refuse before removing redo steps.
   * Initialized native steps have their own lifetime/encode protocol. */
  if (!ustack->step_init && ut->step_encode_preflight &&
      !ut->step_encode_preflight(G_MAIN)) {
    return retval;
  }

  /* Might not be final place for this to be called - probably only want to call it from some
   * undo handlers, not all of them? */
  eRNAOverrideMatchResult report_flags = RNA_OVERRIDE_MATCH_RESULT_INIT;
  BKE_lib_override_library_main_operations_create(
      G_MAIN, false, reinterpret_cast<int *>(&report_flags));
  if (report_flags & RNA_OVERRIDE_MATCH_RESULT_CREATED) {
    retval |= UNDO_PUSH_RET_OVERRIDE_CHANGED;
  }

  /* MemFile and explicitly scoped native metadata encoders retain redo until
   * successful encoding. Other types retain their legacy companion protocol. */
  const bool defer_redo_retirement = ustack->step_init ?
      ustack->step_init->defer_redo_retirement : ut == BKE_UNDOSYS_TYPE_MEMFILE;
  const auto retire_redo = [&]() {
    while (ustack->steps.last != ustack->step_active) {
      UndoStep *us_iter = static_cast<UndoStep *>(ustack->steps.last);
      undosys_step_free_and_unlink(ustack, us_iter);
      undosys_stack_validate(ustack, is_not_empty);
    }
  };
  if (!defer_redo_retirement) {
    retire_redo();
  }

  if (ustack->step_active) {
    BLI_assert(BLI_findindex(&ustack->steps, ustack->step_active) != -1);
  }

#ifdef WITH_GLOBAL_UNDO_ENSURE_UPDATED
  if (ut->step_foreach_ID_ref != nullptr) {
    if (G_MAIN->is_memfile_undo_written == false) {
      const char *name_internal = "MemFile Internal (pre)";
      /* Don't let 'step_init' cause issues when adding memfile undo step. */
      void *step_init = ustack->step_init;
      const char *meta_flag = std::getenv("BLENDER_SCULPT_METADATA_UNDO_AUDIT_V01");
      const bool meta_trace = meta_flag && std::strcmp(meta_flag, "1") == 0;
      if (meta_trace) {
        std::printf("[METADATA_UNDO_OWNER] phase=MEMFILE_SUSPEND stack=%p step=%p\n",
                    static_cast<void *>(ustack), step_init);
        std::fflush(stdout);
      }
      ustack->step_init = nullptr;
      const bool ok = undosys_stack_push_main(ustack, name_internal, G_MAIN);
      /* Restore 'step_init'. */
      ustack->step_init = static_cast<UndoStep *>(step_init);
      if (meta_trace) {
        std::printf("[METADATA_UNDO_OWNER] phase=MEMFILE_RESUME stack=%p step=%p ok=%d\n",
                    static_cast<void *>(ustack), static_cast<void *>(ustack->step_init), int(ok));
        std::fflush(stdout);
      }
      if (ok) {
        UndoStep *us = static_cast<UndoStep *>(ustack->steps.last);
        BLI_assert(STREQ(us->name, name_internal));
        us->skip = true;
#  ifdef WITH_GLOBAL_UNDO_CORRECT_ORDER
        ustack->step_active_memfile = us;
#  endif
      }
    }
  }
#endif

  bool use_memfile_step = false;
  {
    UndoStep *us = ustack->step_init ?
                       ustack->step_init :
                       static_cast<UndoStep *>(MEM_new_zeroed(ut->step_size, __func__));
    const char *meta_audit = std::getenv("BLENDER_SCULPT_METADATA_UNDO_AUDIT_V01");
  if (meta_audit && std::strcmp(meta_audit, "1") == 0) {
      std::printf("[METADATA_UNDO_OWNER] phase=CONSUME stack=%p step=%p initialized=%d name=%s type=%s\n", static_cast<void *>(ustack), static_cast<void *>(us), int(ustack->step_init != nullptr), us->name, ut->name);
      std::fflush(stdout);
    }
    ustack->step_init = nullptr;
    if (us->name[0] == '\0') {
      STRNCPY(us->name, name);
    }
    us->type = ut;
    /* True by default, code needs to explicitly set it to false if necessary. */
    us->use_old_bmain_data = true;
    /* Initialized, not added yet. */

    CLOG_DEBUG(&LOG, "addr=%p, name='%s', type='%s'", us, us->name, us->type->name);

    if (!undosys_step_encode(C, G_MAIN, ustack, us)) {
      if (const char *flag = std::getenv("BLENDER_SCULPT_METADATA_UNDO_AUDIT_V01");
          flag && std::strcmp(flag, "1") == 0) {
        std::printf("[METADATA_UNDO_OWNER] phase=ENCODE_FAILURE stack=%p step=%p name=%s type=%s\n",
                    static_cast<void *>(ustack), static_cast<void *>(us), us->name, ut->name);
        std::fflush(stdout);
      }
      if (us->defer_redo_retirement) {
        UNDO_NESTED_CHECK_BEGIN;
        us->type->step_free(us);
        UNDO_NESTED_CHECK_END;
      }
      MEM_delete(us);
      undosys_stack_validate(ustack, is_not_empty);
      return retval;
    }
    if (defer_redo_retirement) {
      /* The successful candidate references only active history, not redo.
       * Free the old future tail backwards before linking the new step. */
      retire_redo();
    }
    us->defer_redo_retirement = false;
    us->sculpt_python_no_undo = false;
    ustack->step_active = us;
    BLI_addtail(&ustack->steps, us);
      if (const char *flag = std::getenv("BLENDER_SCULPT_METADATA_UNDO_AUDIT_V01");
          flag && std::strcmp(flag, "1") == 0) {
        std::printf("[METADATA_UNDO_OWNER] phase=STEP_PUBLISHED stack=%p step=%p name=%s type=%s\n",
                    static_cast<void *>(ustack), static_cast<void *>(us), us->name, ut->name);
        std::fflush(stdout);
      }
    use_memfile_step = us->use_memfile_step;
  }

  if (use_memfile_step) {
    /* Make this the user visible undo state, so redo always applies
     * on top of the mem-file undo instead of skipping it. see: #67256. */
    UndoStep *us_prev = ustack->step_active;
    const char *name_internal = us_prev->name;
    const bool ok = undosys_stack_push_main(ustack, name_internal, G_MAIN);
    if (ok) {
      UndoStep *us = static_cast<UndoStep *>(ustack->steps.last);
      BLI_assert(STREQ(us->name, name_internal));
      us_prev->skip = true;
#ifdef WITH_GLOBAL_UNDO_CORRECT_ORDER
      ustack->step_active_memfile = us;
#endif
      ustack->step_active = us;
    }
  }

  if (ustack->group_level > 0) {
    /* Temporarily set skip for the active step.
     * This is an invalid state which must be corrected once the last group ends. */
    ustack->step_active->skip = true;
  }

  undosys_stack_validate(ustack, true);
  return (retval | UNDO_PUSH_RET_SUCCESS);
}

/* SCULPT_LAYER_UNDO_CONTROLS_V36
 * Give the last native Sculpt step a Memfile companion BEFORE a control or
 * global operator mutates its frame. The companion replaces that same visible
 * history entry; no extra user action and no snapshot per brush is introduced.
 * Temporarily detach redo so encoding compares against the preceding Memfile,
 * then restore it immediately, also on encode failure. No transaction survives
 * this function. Inserted snapshots require barriers for the old redo chain. */
static bool undosys_native_step_pair_memfile(UndoStack *ustack, bContext *C,
                                               const UndoType *native_type)
{
  UNDO_NESTED_ASSERT(false);
  if (!native_type || !BKE_UNDOSYS_TYPE_MEMFILE || !ustack || !C ||
      ustack->step_init || ustack->group_level != 0 ||
      !ustack->step_active || ustack->step_active->type != native_type ||
      ustack->step_active->skip || ustack->step_active->use_memfile_step)
  {
    return false;
  }
  UndoStep *native = ustack->step_active;
  UndoStep *previous_memfile = ustack->step_active_memfile;
  char name[sizeof(native->name)];
  STRNCPY(name, native->name);
  ListBaseT<UndoStep> future = {nullptr, nullptr};
  while (native->next) {
    UndoStep *us = native->next;
    BLI_remlink(&ustack->steps, us);
    BLI_addtail(&future, us);
  }
  const eUndoPushReturn ret = BKE_undosys_step_push_with_type(
      ustack, C, name, BKE_UNDOSYS_TYPE_MEMFILE);
  const bool paired = (ret & UNDO_PUSH_RET_SUCCESS) &&
                      ustack->step_active != native &&
                      ustack->step_active->type == BKE_UNDOSYS_TYPE_MEMFILE;
  if (paired) {
    native->skip = true;
    native->use_memfile_step = true;
    ustack->step_active->use_old_bmain_data = false;
    if (future.first) {
      /* Undo onto the new companion must not reuse an ID based on the old
       * immediate successor. Redo onto the old next Memfile also needs a
       * complete read: its identical-chunk flags predate this insertion. */
      static_cast<UndoStep *>(future.first)->use_old_bmain_data = false;
      for (UndoStep *us = static_cast<UndoStep *>(future.first); us; us = us->next) {
        if (us->type == BKE_UNDOSYS_TYPE_MEMFILE) {
          us->use_old_bmain_data = false;
          break;
        }
      }
    }
  }
  else {
    ustack->step_active_memfile = previous_memfile;
  }
  while (future.first) {
    UndoStep *us = static_cast<UndoStep *>(future.first);
    BLI_remlink(&future, us);
    BLI_addtail(&ustack->steps, us);
  }
  undosys_stack_validate(ustack, true);
  return paired;
}

bool BKE_undosys_sculpt_step_pair_memfile(UndoStack *ustack, bContext *C)
{
  return undosys_native_step_pair_memfile(ustack, C, BKE_UNDOSYS_TYPE_SCULPT);
}

bool BKE_undosys_editmesh_step_pair_memfile(UndoStack *ustack, bContext *C)
{
  return undosys_native_step_pair_memfile(ustack, C, BKE_UNDOSYS_TYPE_EDIT_MESH);
}

const UndoType *BKE_undosys_step_push_type(UndoStack *ustack, bContext *C)
{
  UNDO_NESTED_ASSERT(false);
  return ustack->step_init ? ustack->step_init->type : BKE_undosys_type_from_context(C);
}

eUndoPushReturn BKE_undosys_step_push(UndoStack *ustack, bContext *C, const char *name)
{
  UNDO_NESTED_ASSERT(false);
  const UndoType *ut = BKE_undosys_step_push_type(ustack, C);
  if (ut == nullptr) {
    return UNDO_PUSH_RET_FAILURE;
  }
  return BKE_undosys_step_push_with_type(ustack, C, name, ut);
}

UndoStep *BKE_undosys_step_same_type_next(UndoStep *us)
{
  if (us) {
    const UndoType *ut = us->type;
    while ((us = us->next)) {
      if (us->type == ut) {
        return us;
      }
    }
  }
  return us;
}

UndoStep *BKE_undosys_step_same_type_prev(UndoStep *us)
{
  if (us) {
    const UndoType *ut = us->type;
    while ((us = us->prev)) {
      if (us->type == ut) {
        return us;
      }
    }
  }
  return us;
}

UndoStep *BKE_undosys_step_find_by_name_with_type(UndoStack *ustack,
                                                  const char *name,
                                                  const UndoType *ut)
{
  for (UndoStep &us : ustack->steps.items_reversed()) {
    if (us.type == ut) {
      if (STREQ(name, us.name)) {
        return &us;
      }
    }
  }
  return nullptr;
}

UndoStep *BKE_undosys_step_find_by_name(UndoStack *ustack, const char *name)
{
  return static_cast<UndoStep *>(BLI_rfindstring(&ustack->steps, name, offsetof(UndoStep, name)));
}

UndoStep *BKE_undosys_step_find_by_type(UndoStack *ustack, const UndoType *ut)
{
  for (UndoStep &us : ustack->steps.items_reversed()) {
    if (us.type == ut) {
      return &us;
    }
  }
  return nullptr;
}

eUndoStepDir BKE_undosys_step_calc_direction(const UndoStack *ustack,
                                             const UndoStep *us_target,
                                             const UndoStep *us_reference)
{
  if (us_reference == nullptr) {
    us_reference = ustack->step_active;
  }

  BLI_assert(us_reference != nullptr);

  /* Note that we use heuristics to make this lookup as fast as possible in most common cases,
   * assuming that:
   *  - Most cases are just undo or redo of one step from active one.
   *  - Otherwise, it is typically faster to check future steps since active one is usually close
   *    to the end of the list, rather than its start. */
  /* NOTE: in case target step is the active one, we assume we are in an undo case... */
  if (ELEM(us_target, us_reference, us_reference->prev)) {
    return STEP_UNDO;
  }
  if (us_target == us_reference->next) {
    return STEP_REDO;
  }

  /* Search forward, and then backward. */
  for (UndoStep *us_iter = us_reference->next; us_iter != nullptr; us_iter = us_iter->next) {
    if (us_iter == us_target) {
      return STEP_REDO;
    }
  }
  for (UndoStep *us_iter = us_reference->prev; us_iter != nullptr; us_iter = us_iter->prev) {
    if (us_iter == us_target) {
      return STEP_UNDO;
    }
  }

  BLI_assert_msg(0,
                 "Target undo step not found, this should not happen and may indicate an undo "
                 "stack corruption");
  return STEP_INVALID;
}

/**
 * When reading undo steps for undo/redo,
 * some extra checks are needed when so the correct undo step is decoded.
 */
static UndoStep *undosys_step_iter_first(UndoStep *us_reference, const eUndoStepDir undo_dir)
{
  if (us_reference->type->flags & UNDOTYPE_FLAG_DECODE_ACTIVE_STEP) {
    /* Reading this step means an undo action reads undo twice.
     * This should be avoided where possible, however some undo systems require it.
     *
     * Redo skips the current state as this represents the currently loaded state. */
    return (undo_dir == -1) ? us_reference : us_reference->next;
  }

  /* Typical case, skip reading the current undo step. */
  return (undo_dir == -1) ? us_reference->prev : us_reference->next;
}

bool BKE_undosys_step_load_data_ex(UndoStack *ustack,
                                   bContext *C,
                                   UndoStep *us_target,
                                   UndoStep *us_reference,
                                   const bool use_skip)
{
  UNDO_NESTED_ASSERT(false);
  if (us_target == nullptr) {
    CLOG_ERROR(&LOG, "called with a nullptr target step");
    return false;
  }
  undosys_stack_validate(ustack, true);

  if (us_reference == nullptr) {
    us_reference = ustack->step_active;
  }
  if (us_reference == nullptr) {
    CLOG_ERROR(&LOG, "could not find a valid initial active target step as reference");
    return false;
  }

  /* This considers we are in undo case if both `us_target` and `us_reference` are the same. */
  const eUndoStepDir undo_dir = BKE_undosys_step_calc_direction(ustack, us_target, us_reference);
  BLI_assert(undo_dir != STEP_INVALID);

  /* This will be the active step once the undo process is complete.
   *
   * In case we do skip 'skipped' steps, the final active step may be several steps backward from
   * the one passed as parameter. */
  UndoStep *us_target_active = us_target;
  if (use_skip) {
    while (us_target_active != nullptr && us_target_active->skip) {
      us_target_active = (undo_dir == -1) ? us_target_active->prev : us_target_active->next;
    }
    if (us_target_active == nullptr) {
      CLOG_DEBUG(&LOG,
                 "undo/redo did not find a step after stepping over skip-steps "
                 "(undo limit exceeded)");
      return false;
    }
  }

  CLOG_DEBUG(&LOG,
             "addr=%p, name='%s', type='%s', undo_dir=%d",
             us_target,
             us_target->name,
             us_target->type->name,
             undo_dir);

  /* Undo/Redo steps until we reach given target step (or beyond if it has to be skipped),
   * from given reference step. */
  bool is_processing_extra_skipped_steps = false;
  for (UndoStep *us_iter = undosys_step_iter_first(us_reference, undo_dir); us_iter != nullptr;
       us_iter = (undo_dir == -1) ? us_iter->prev : us_iter->next)
  {
    BLI_assert(us_iter != nullptr);

    const bool is_final = (us_iter == us_target_active);

    if (!is_final && is_processing_extra_skipped_steps) {
      BLI_assert(us_iter->skip == true);
      CLOG_DEBUG(&LOG,
                 "undo/redo continue with skip addr=%p, name='%s', type='%s'",
                 us_iter,
                 us_iter->name,
                 us_iter->type->name);
    }

    const bool decoder_invoked = undosys_step_decode(
        C, G_MAIN, ustack, us_iter, undo_dir, is_final);
    if (UndoStep *rejected = us_iter->decode_rejected_at) {
      us_iter->decode_rejected_at = nullptr;
      /* An accumulating decoder may have completed earlier steps in this
       * callback. Stop at the last applied boundary rather than at target. */
      UndoStep *last_applied = undo_dir == STEP_UNDO ? rejected : rejected->prev;
      /* A failed MemFile read has not confirmed any new applied flags.
       * Keep the last confirmed cursor rather than claiming the target. */
      if (decoder_invoked && us_iter->type != BKE_UNDOSYS_TYPE_MEMFILE &&
          last_applied && BLI_findindex(&ustack->steps, last_applied) >= 0) {
        ustack->step_active = last_applied;
      }
      CLOG_WARN(&LOG, "Undo decode refused; stopped before target '%s'", us_target->name);
      return false;
    }
    ustack->step_active = us_iter;

    if (us_iter == us_target) {
      is_processing_extra_skipped_steps = true;
    }

    if (is_final) {
      /* Undo/Redo process is finished and successful. */
      return true;
    }
  }

  BLI_assert_msg(
      false,
      "This should never be reached, either undo stack is corrupted, or code above is buggy");
  return false;
}

bool BKE_undosys_step_load_data(UndoStack *ustack, bContext *C, UndoStep *us_target)
{
  /* Note that here we do not skip 'skipped' steps by default. */
  return BKE_undosys_step_load_data_ex(ustack, C, us_target, nullptr, false);
}

void BKE_undosys_step_load_from_index(UndoStack *ustack, bContext *C, const int index)
{
  UndoStep *us_target = static_cast<UndoStep *>(BLI_findlink(&ustack->steps, index));
  BLI_assert(us_target->skip == false);
  if (us_target == ustack->step_active) {
    return;
  }
  BKE_undosys_step_load_data(ustack, C, us_target);
}

bool BKE_undosys_step_undo_with_data_ex(UndoStack *ustack,
                                        bContext *C,
                                        UndoStep *us_target,
                                        bool use_skip)
{
  /* In case there is no active step, we consider we just load given step, so reference must be
   * itself (due to weird 'load current active step in undo case' thing, see comments in
   * #BKE_undosys_step_load_data_ex). */
  UndoStep *us_reference = ustack->step_active != nullptr ? ustack->step_active : us_target;

  BLI_assert(BKE_undosys_step_calc_direction(ustack, us_target, us_reference) == -1);

  return BKE_undosys_step_load_data_ex(ustack, C, us_target, us_reference, use_skip);
}

bool BKE_undosys_step_undo_with_data(UndoStack *ustack, bContext *C, UndoStep *us_target)
{
  return BKE_undosys_step_undo_with_data_ex(ustack, C, us_target, true);
}

bool BKE_undosys_step_undo(UndoStack *ustack, bContext *C)
{
  if (ustack->step_active != nullptr) {
    return BKE_undosys_step_undo_with_data(ustack, C, ustack->step_active->prev);
  }
  return false;
}

bool BKE_undosys_step_redo_with_data_ex(UndoStack *ustack,
                                        bContext *C,
                                        UndoStep *us_target,
                                        bool use_skip)
{
  /* In case there is no active step, we consider we just load given step, so reference must be
   * the previous one. */
  UndoStep *us_reference = ustack->step_active != nullptr ? ustack->step_active : us_target->prev;

  BLI_assert(BKE_undosys_step_calc_direction(ustack, us_target, us_reference) == 1);

  return BKE_undosys_step_load_data_ex(ustack, C, us_target, us_reference, use_skip);
}

bool BKE_undosys_step_redo_with_data(UndoStack *ustack, bContext *C, UndoStep *us_target)
{
  return BKE_undosys_step_redo_with_data_ex(ustack, C, us_target, true);
}

bool BKE_undosys_step_redo(UndoStack *ustack, bContext *C)
{
  if (ustack->step_active != nullptr) {
    return BKE_undosys_step_redo_with_data(ustack, C, ustack->step_active->next);
  }
  return false;
}

UndoType *BKE_undosys_type_append(void (*undosys_fn)(UndoType *))
{
  UndoType *ut = MEM_new_zeroed<UndoType>(__func__);

  undosys_fn(ut);

  BLI_addtail(&g_undo_types, ut);

  return ut;
}

void BKE_undosys_type_free_all()
{
  while (UndoType *ut = static_cast<UndoType *>(BLI_pophead(&g_undo_types))) {
    MEM_delete(ut);
  }
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Undo Stack Grouping
 *
 * This enables skip while group-level is set.
 * In general it's not allowed that #UndoStack.step_active have 'skip' enabled.
 *
 * This rule is relaxed for grouping, however it's important each call to
 * #BKE_undosys_stack_group_begin has a matching #BKE_undosys_stack_group_end.
 *
 * - Levels are used so nesting is supported, where the last call to #BKE_undosys_stack_group_end
 *   will set the active undo step that should not be skipped.
 *
 * - Correct begin/end is checked by an assert since any errors here will cause undo
 *   to consider all steps part of one large group.
 *
 * - Calls to begin/end with no undo steps being pushed is supported and does nothing.
 *
 * \{ */

void BKE_undosys_stack_group_begin(UndoStack *ustack)
{
  BLI_assert(ustack->group_level >= 0);
  ustack->group_level += 1;
}

void BKE_undosys_stack_group_end(UndoStack *ustack)
{
  ustack->group_level -= 1;
  BLI_assert(ustack->group_level >= 0);

  if (ustack->group_level == 0) {
    if (LIKELY(ustack->step_active != nullptr)) {
      ustack->step_active->skip = false;
    }
  }
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name ID Reference Utilities
 *
 * Unfortunately we need this for a handful of places.
 * \{ */

static void UNUSED_FUNCTION(BKE_undosys_foreach_ID_ref(UndoStack *ustack,
                                                       UndoTypeForEachIDRefFn foreach_ID_ref_fn,
                                                       void *user_data))
{
  for (UndoStep &us : ustack->steps) {
    const UndoType *ut = us.type;
    if (ut->step_foreach_ID_ref != nullptr) {
      ut->step_foreach_ID_ref(&us, foreach_ID_ref_fn, user_data);
    }
  }
}

/** \} */

/* -------------------------------------------------------------------- */
/** \name Debug Helpers
 * \{ */

void BKE_undosys_print(UndoStack *ustack)
{
  if (!ustack) {
    printf("No undo steps recorded yet.\n");
    return;
  }
  printf("Undo %d Steps (*: active, #=applied, M=memfile-active, S=skip)\n",
         ustack->steps.count());
  int index = 0;
  for (UndoStep &us : ustack->steps) {
    printf("[%c%c%c%c] %3d {%p} type='%s', name='%s'\n",
           (&us == ustack->step_active) ? '*' : ' ',
           us.is_applied ? '#' : ' ',
           (&us == ustack->step_active_memfile) ? 'M' : ' ',
           us.skip ? 'S' : ' ',
           index,
           static_cast<void *>(&us),
           us.type->name,
           us.name);
    index++;
  }
}

/** \} */

}  // namespace blender
