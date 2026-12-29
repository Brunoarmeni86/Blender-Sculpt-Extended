# FIX16-B2 — cumulative static audit before native Q01

Date: 2026-12-29. Branch: `experiment/bakemaster01-fix16-b2`. Inspected current `source/blender/render/intern/multires_bake.cc` after commit `4c6fc0f5`. **Static inspection only; no native build, test, benchmark or GitHub Action.**

## Implemented and inspected

- Individual shadow allocation products and checked sum; incremental shadow budget is not a process-wide peak memory cap.
- `bake_reference_raster_view_checked` selects legacy or verified compact reference and rejects invalid sizes before raster dispatch.
- Preflight is present once each in prepared, fusion-pair and fusion-group paths; all specialized raster callbacks use the selected view.
- Selected post-clear and finish/cancellation failure paths return `Failed` and invalidate the reference. They do **not** restore images already modified.

## Remaining correctness risks — block qualification/promotion

1. **R1 — lifetime on failure (HIGH).** Some `reference.clear()` calls execute while local `MeshArrays arrays(raster_mesh,...)` or other borrowed mesh-derived objects remain in scope. Because `reference.clear()` can free `highres_bake_mesh`, destructor and cleanup ordering require a native/source-level proof. Safer follow-up: defer cache destruction until all mesh-borrowing locals have been destroyed, while preserving immediate invalidation semantics.
2. **R2 — post-clear output partiality (HIGH).** `clear_bake_tile` mutates images before pixel-buffer validation. `FusionPairStatus::Failed` prevents a `Refused` fallback but does not restore prior pixel data. Explicitly document partial-output behavior; evaluate a pre-clear validation where possible, without silently introducing an unsafe rollback.
3. **R3 — compact reader invariants (HIGH).** The checked reader verifies payload sizes and `compact_shadow_verified`, not each per-face index again. The producer's exact comparison and reference ownership must remain intact through all multipass paths.
4. **R4 — C++ API and Release compilation (HIGH).** The new helper passes `GridCoordRasterView &` and assigns temporary views. Verify constructor/assignment availability and all overloads using MSVC Release. Static inspection is not compilation.
5. **R5 — peak memory and perf (MEDIUM).** The budget is incremental, not peak RSS/commit. Capture measured peak and throughput for legacy, shadow, compact-read, and compact-release.
6. **R6 — cancellation and image commit (HIGH).** Validate stop requests at preflight, worker join and image finish; distinguish before/after image mutation and check callers never treat `Failed` as retryable.

## Q01 gate

Before native campaign: resolve R1, review R2, and re-audit all returns after image mutation. Then seek explicit authorization for the existing Q01 cumulative MSVC/fixture/peak-memory qualification. **Do not mark B2 qualified or merge into main.**
