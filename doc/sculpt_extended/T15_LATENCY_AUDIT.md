# T15.1 — Initial latency audit (read-only)
Baseline: native T12 Test 08, archive PP10_Interactive_20261202_182156_733. No changes to native runtime in this checkpoint.

## Observations
- Draw→Mask 2352.364 ms; geometry Undo 7391.317 ms; Mask Redo 2041.055 ms. Single instrumented run, not p50/p95. Cold first Mask 5384.093 ms is a separate operation.
- source/blender/editors/sculpt_paint/mesh/sculpt.cc, SculptPaintStroke::test_start: before Mask undo, pending coordinates trigger multires_flush_sculpt_updates, optionally multires_refresh_sculpt_ccg. T12 boundary audit copies the complete positions array then compares all positions twice. At 25,958,400 float3 samples, the snapshot alone is about 297.1 MiB (assuming 12-byte float3), plus repeated reads and arithmetic. This is diagnostic overhead, not a measured runtime attribution.
- source/blender/blenkernel/intern/multires.cc, multires_sculpt_changes_sync: exact geometry grid journal is already validated against PBVH candidate grids. This is the natural starting point for local native publication, not a new unrelated journal.
- multires_flush_sculpt_updates: native-base branch calls multiresModifier_reshapeFromCCG over the CCG and invalidates weight cache; the guarded keep-view route then reattaches displacement evaluator. Existing layer-local path is distinct and cannot be assumed valid for native tangent displacement.
- multires_refresh_sculpt_ccg: reattaches evaluator, evaluates existing CCG, tags all PBVH positions, updates bounds and clears derived change tags. This is a separate operation from actual persistent mutation.
- source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc, step_decode: existing BLENDER_LAYER_RESP_TRACE emits [LAYER_SCULPT_DECODE] total, records state, ensures evaluated depsgraph and Sculpt mode. Position boundary-frame restore can skip unchanged frame, use metadata-only path with guards, or flush/release and rebuild on actual level/weight changes. Trace shows route, not a measured breakdown for this fixture.
- push_multires_mesh_begin flushes before geometry snapshot; distinct from ordinary stroke undo and must not be conflated.

## Proposed measurement phases
1. At Mask entry: separate audit allocation/copy, first hash comparison, second hash comparison, native flush, refresh fallback, actual brush and undo boundary cost. Existing cold trace and boundary markers may be reused where appropriate.
2. Inside native flush: scope sync/footprint, layout validation, native reshape, layer cache invalidation, evaluator rebind, journal clear. Capture grid count and actual route.
3. Inside Undo decode: depsgraph ensure, mode/CCG readiness, restore payload by type, coordinate publication, boundary-frame decision, view invalidation, draw scheduling. Separate native undo from Python snapshot/oracle time and GUI completion.
4. Record CPU wall time, private/working-set memory and page faults, dirty grids, level, route, build identity and audit settings. Do not mix GPU completion with synchronous CPU operator duration.
5. Native equivalence gates remain T12 exact in-memory state, T13 persistence/reconstruction, and no loss of dirty data. Run repeated same-fixture tests with audits enabled/disabled after security resolution; record p50/p95 and raw observations. Never use disabled audit as evidence of correctness.
6. Only then prototype native local reshape; tangent-space neighborhood and seam dependencies must be established, including face/corner ordering, boundary vertices, base cage and level dependencies. Preserve full native fallback and reject stale exact journals.

## Status
Source audit only. No instrumentation added, no timings claimed for individual subphases, no native build. T13 runner blocked by AMSI; do not bypass detection. T14 observation-only reference is independently testable in hosted CI.

## T15.2 — First native timing candidate
Published diagnostic-only additions: 854ebecdc722fd9df8c757723f35a78902092efc (Mask boundary), 265306af288a0328d52c5b4820f7ae809346c4bf (native flush/refresh), 5de1b11d87da0a33965e25e310e53e3697fae202 (Undo decode). GitHub compare against 4105964f42e8 shows 26 added lines, no deletions, across three native files. Uses existing BKE_sculpt_cold_start_profile.hh Scope and BLENDER_SCULPT_COLD_START_LOG activation; no new flag, storage format, control flow, or data mutation. Native compile and runtime behavior are not verified.
- t15.mask_entry_boundary: audit_snapshot, native_flush, audit_compare_published, keep_view/refresh_view, audit_compare_final.
- t15.flush_sculpt_updates: sync_footprints, native_base_preflight, native_reshape/native_reshape_failed, invalidate_weight_cache, rebind_evaluator (native keep-view branch). Other routes may terminate without these stage marks; END is scope lifetime, not a success verdict.
- t15.refresh_sculpt_ccg: rebind_evaluator, evaluate_existing/evaluate_failed, pbvh_bounds_invalidation.
- t15.undo_decode: reset_and_trace, ensure_depsgraph, ensure_sculpt_mode, prepare_step, position_boundary_check, undo_steps/redo_steps.
Existing logger has per-event file open/write/close, mutex and optional allocator census. Stage timing is diagnostic CPU wall time, nested scopes overlap, no GPU completion guarantee; do not sum overlapping scopes. Failure or no-op must be classified from native result/route evidence, not END alone. Markers do not yet break down individual Undo restore payload types. Future T14 shadow validator must independently establish writer eligibility/publication, not infer successful writes from timing labels.
Keep the accepted T12 binary unchanged. This C++ candidate requires a separate build when native validation resumes; the previous T13 hard-pinned binary/checkout contract must not be silently changed. T13 AMSI blocker still unresolved; no alternate launcher or execution requested.
