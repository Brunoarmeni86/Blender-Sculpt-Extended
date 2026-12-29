# FIX16-B2 — Fusion error propagation and partial outputs

Static review, 2026-12-29. Source: `source/blender/render/intern/multires_bake.cc` at commit `765fa3c3`. No build/tests/Actions executed.

## Confirmed from source

- `bake_passes_impl` calls `try_fusion_group` and `try_fusion_pair`; in both cases `FusionPairStatus::Failed` returns `false` immediately. It does not enter the ordinary single-pass fallback. Only a `Refused` status permits the subsequent route.
- Both fusion functions have a scoped `ReferenceExitCleanup` guard after reference preparation, intended to clear the reference after local raster scopes unwind. The early tiled path is before the guard and retains explicit cleanup.
- Pair and group image tiles can be cleared before pixel pointers are validated. A failure at that point can leave an image partially modified; `Failed` is **not** a transaction rollback.
- Group finishing is sequential; an earlier consumer may already have completed when a later `finish_images` fails.
- Existing cancellation detection in group happens after raster work. Cancellation is not proof of output restoration.

## Qualification blockers

1. **P1: partial-output semantics.** Determine whether the public caller marks or discards images on `false`; if not, preserve failure state explicitly and test visible output after cancellation and injected buffer failure.
2. **P2: before-clear admission.** Consider moving pixel availability and alias checks ahead of `clear_bake_tile` where safe, preserving `initialize_images` requirements. Do not claim atomicity from such a change.
3. **P3: ownership.** Check scoped reference destruction against every borrowed mesh view, `raster_mesh` and result pointer. Native ASan/diagnostics or equivalent required for proof.
4. **P4: compilation.** Validate C++ type/constructor APIs and MSVC Release paths, including tiled/deferred-scalar and prepared.
5. **P5: Q01 performance.** Compare legacy, compact shadow and compact release using actual peak commit/RSS and output parity.

No automatic rollback, no merge, and no claim of native qualification. Require explicit approval before running Q01.
