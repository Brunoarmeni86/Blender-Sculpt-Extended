# AUDIT17 A3 — Undo fixture admission and Mask allocation ordering

A2 source-contract workflow 47572418768 PASS. Native retest pending.

## Concrete diagnostic defect
The F2G subdivision fixture calls bpy.ops.object.multires_subdivide without the optional Python Undo argument. In this branch bpy_operator_function.cc initializes C_undo=false, and WM_operator_call_py in wm_event_system.cc increments op_undo_depth when false. wm_operator_finished only pushes OPTYPE_UNDO steps at depth zero. Therefore the original Python sequence does not exercise ordinary automatic Subdivide Undo recording; the explicit L2 checkpoint does not replace the missing post-L3 operator-owned step. A FINISHED Undo returning to a scene without Multires is not by itself proof of a native operator defect. The operator already has OPTYPE_UNDO.

Correct the main F2G UNDO fixture to pass EXEC_DEFAULT,True for subdivision and Undo/Redo; unchanged paths for all other cases. Extend same-binary A1 runner with a third UNDO_OPERATOR_PUSH route, preserving pinned original and manual post-push controls. Keep the existing RNA/native parity assertions and process evidence; no relaxation. Run on installed FIX01, no rebuild required for the diagnostic. This is a test correction, not a production Undo implementation change.

## Concrete Mask allocation issue
multires_flush_mask_updates_impl frees the existing mask payload before allocating replacement storage on a level/materialization transition. Allocate replacement first and check it before releasing old data. This prevents loss of the current grid solely due to failed replacement allocation; it does not make the entire multi-grid flush atomic, and other allocation/promotion failures remain a separate audit. No extra allocation or copy on the ordinary same-level path. Native validation pending.

## ALL_VERIFY investigation
Regional Shape Key evaluation already passes update_masks=false through scalar/batch and seam/normal paths. A2 corrected the full in-place refresh path. The current mask fill and exact-level Undo paths publish to original Mesh CustomData and may leave an evaluated dependency-graph copy stale; this is a hypothesis, not a verified cause. ID_RECALC_SYNC_TO_EVAL targets COPY_ON_EVAL for the specific ID; object tagging is not proof of Mesh payload synchronization. Do not blanket-tag geometry or forcibly rebuild on every stroke or disable lifetime checks. A1 L4 route isolation and existing native fingerprints are required to establish whether the changed samples arise from reevaluation, seams, stale input, or another writer. No production graph synchronization change in this checkpoint.

No native compile or benchmark performed; retain FIX01 baseline.