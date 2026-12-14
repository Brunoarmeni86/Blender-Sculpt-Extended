/* SPDX-FileCopyrightText: 2023 Blender Authors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later */

/** \file
 * \ingroup edundo
 */

#pragma once

#include "BKE_undo_system.hh"

namespace blender {

/* internal exports only */

struct UndoType;
struct bContext;


/* memfile_undo.cc */

/** Export for ED_undo_sys. */
void ED_memfile_undosys_type(UndoType *ut);
/** Attach active Edit Mesh identities to an explicitly paired Separate checkpoint. */
bool ED_memfile_mark_separate_edit(bContext *C, UndoStep *step);
bool ED_memfile_separate_commit(bContext *C, const char *name, bool inject_late_failure);
bool ED_memfile_late_failure_probe(bContext *C, bool test_editor_limits);
/* Diagnostic only: force a late writer refusal, prove old history unchanged,
 * then retry encoding the already-published ordinary Separate exactly once. */
eUndoPushReturn ED_memfile_separate_post_retry_probe(bContext *C, const char *name);

}  // namespace blender
