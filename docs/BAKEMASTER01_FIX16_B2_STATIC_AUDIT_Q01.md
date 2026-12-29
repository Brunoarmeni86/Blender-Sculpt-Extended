# FIX16-B2 — targeted static audit (2026-12-29)

Branch: `experiment/bakemaster01-fix16-b2`. Inspected `source/blender/render/intern/multires_bake.cc` at checkpoint `f89d8129`. **No compilation or native test executed.**

## Findings

**A1 — release-only invalid state is not fail-closed (HIGH).** `bake_reference_raster_view()` calculates `legacy_released` from empty legacy coordinates and a positive verified corner count; it checks compact shape and verified flag but only uses `BLI_assert(!legacy_released || compact_valid)`. In release builds an invalid compact payload may fall through to an empty legacy span. This helper is called in the prepared pass and four specialized fusion raster paths. A single call-site check is insufficient. Fix: introduce a shared validated selection API returning a failure state, validate before raster worker dispatch in every caller, and abort cleanly rather than rasterizing an empty view. Preserve pinned compact selection across flag changes.

**A2 — shadow admission is not a process memory cap (HIGH).** The checked sum covers compact corner UVs, per-face indices and bake-level producer scratch. Legacy mapping and raster mesh are already resident; intermediate subdivision state, other caches, allocator overhead and any temporary peak are not included. Fix: distinguish `additional_shadow_bytes` from `estimated_concurrent_peak_bytes`, document resident components and checked arithmetic, and add native peak RSS/commit instrumentation. Do not claim hard cap from the estimate.

**A3 — count multiplication and casts (MEDIUM).** The sum is checked, but individual byte products rely on nonnegative int counts fitting the multiplication range; verify these invariants and all conversions. The current 65536 MiB cap makes the shift safe. Add checked-multiply helper if the types or counts can change.

**A4 — topology and ownership (HIGH).** Per-corner shadow comparison checks grid index and UV equality; does not by itself prove face callback order, index lifetime, cancellation cleanup or all non-raster consumers after legacy release. Native fixture and call-path audit required.

## Correction plan (not yet implemented)

1. Define `bake_reference_raster_view_checked(reference, expected_faces, expected_corners, out_view)` returning bool; reject invalid verified state, inconsistent sizes and empty legacy view when mapping is required.
2. Make all five raster entry paths perform preflight *before* scheduling parallel workers; do not make a per-face check the only guard.
3. Preserve existing reference ownership and flag-pinning semantics; never silently reconstruct a released legacy array.
4. Refactor shadow memory estimate into explicitly named incremental and concurrent components with checked operations and report the distinction in diagnostics.
5. Compile and qualify under the already prepared Q01 matrix, only after explicit user approval.

**Status:** audit documented; source corrections pending. No merge, BUILD10 change, test, benchmark or Action.
