# FIX16-B2 — Qualification gate (unexecuted)

Branch: `experiment/bakemaster01-fix16-b2`. Protected baseline: BUILD10 / fusion06. No merge to main.

## Current implementation
- Direct high-reference compact coordinate producer; shadow comparison against legacy for every corner.
- Borrowed raster reader for legacy and compact representations.
- Prepared image baking and specialized fusion raster call sites use the shared reader selection.
- Explicit shadow budget, verification state, topology counts and opt-in legacy-buffer release.
- This is **code implemented only**, not a compiled, tested, benchmarked or qualified optimization.

## Static risks to resolve or test
1. The compact direct producer relies on subdivision callback topology/order. Validate every generated face/corner, including extraordinary vertices, boundary edges and mixed input n-gons.
2. Legacy-buffer release is gated by a shadow comparison, but the shadow path has a transient memory peak. Budget accounting is an estimate, **not** a peak allocation limit.
3. Specialized fusion and prepared passes must keep the reference cache alive until all raster workers join. Verify early returns, cancellation, tile failure and cleanup.
4. The compact selector after legacy release assumes the validated compact payload remains intact. Assert and reject invalid cache states before raster work; an assertion alone is insufficient in release builds.
5. The compact grid index is shared across four corners of each subdivided quad. Verify exact UV and grid index equivalence for all supported geometry modes.
6. Confirm C++ compilation of all overloads and template instantiations with MSVC and the project's supported compiler settings.
7. Audit non-raster consumers of `corner_grid_coords`, particularly geometry fingerprints and diagnostic modes, before any broader release activation.

## Proposed single cumulative campaign — DO NOT RUN WITHOUT USER APPROVAL
1. Compile only the candidate branch; collect compiler diagnostics and fix build blockers.
2. Run native correctness/regression suite, compare legacy/shadow/compact-read/compact-release with exact image and mapping checks.
3. Exercise normal, vector displacement, displacement, L0/non-L0, high-reference, multi-image and specialized fusion paths.
4. Exercise cancellation, early failure, repeated passes, cache clearing and environment-flag changes between passes.
5. Test malformed budgets, insufficient budget, non-quad and invalid topology fallback.
6. Measure peak RSS/commit, allocation count, total runtime and per-stage timing on small, medium and large fixtures. Report both peak and steady-state memory; separate synthetic from native results.
7. Preserve logs, commit SHAs, flags, hardware, baseline and artifacts in the qualification registry. Do not promote until results meet correctness and memory criteria.

## Promotion criteria
- Native compilation succeeds; all applicable correctness tests pass.
- Exact legacy equivalence on representative production fixtures.
- No invalid read or lifetime issue in cancellation and multipass paths.
- Demonstrable end-to-end memory benefit without unacceptable regression.
- Explicit user approval before any GitHub Action, native test, benchmark, merge or promotion.
