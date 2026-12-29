# FIX16-B2-Q01 — cumulative native qualification matrix (NOT EXECUTED)

Source branch: `experiment/bakemaster01-fix16-b2`; checkpoint at preparation: `317a9fdbca8bb39421e5d44f62f328bc93618fbf`.
Baseline: protected BUILD10. No main merge, no BUILD10 edits. **Manual authorization required before running any test, benchmark or Action.**

## Static audit notes (source at checkpoint)
- `source/blender/render/intern/multires_bake.cc`: the shadow gate sums compact UV, face indices and producer scratch using checked uint64 additions. The code only admits the candidate if a positive explicit MiB ceiling is supplied and the flag is enabled.
- This is an admission estimate, not an actual peak-RSS or peak-commit limit. Legacy coordinates are already resident when the candidate is built; mesh/subdivision/cache allocations and allocator overhead are not fully represented by the shadow sum.
- The comparison checks grid indices and UV components for each raster face corner against the legacy array. Native tests must establish callback order, topology validity, ownership, cancellation and repeated-pass lifetime.
- Inspect release-mode invalid-state handling, including the compact reader after legacy storage release and flag changes between passes. Do not rely only on debug assertions.

## Test matrix (run only after explicit approval)
| ID | Fixture / condition | Evidence and gate |
| --- | --- | --- |
| Q01-A | Windows MSVC native candidate compilation | compiler flags, SHA, build log, no compile errors |
| Q01-B | Regular quads, extraordinary vertices, boundaries, triangles and n-gons | exact per-corner grid-index and UV equivalence, topology counts |
| Q01-C | L0 and multires levels; low/high reference | legacy / shadow / compact-reader / compact-release images and mappings |
| Q01-D | Missing, zero, negative, malformed, huge and too-small budget; disabled flags | deterministic legacy fallback; no wrapped byte count |
| Q01-E | Normal, vector displacement, displacement, multi-image and specialized fusion | exact output comparisons and deterministic repeated passes |
| Q01-F | Cancellation, early error, failed tile, cache clear and flag changes | no use-after-free, stale reader, double release or inconsistent fallback |
| Q01-G | Small / medium / large scenes, sequential and multipass | peak RSS, peak committed bytes, steady-state memory, allocations and stage times |
| Q01-H | Diagnostic/fingerprint paths and release configuration | no missing legacy consumers; no assert-only safety |

## Recording and promotion
For every case record: candidate SHA, baseline SHA, branch, environment flags, fixture and dimensions, OS/compiler/hardware, pass count, run status, exact comparison results, timings, peak RSS/commit, log link, and failure category. Separate *compiled*, *native-tested*, *performance-measured* and *qualified*. A passing synthetic/static check is not native qualification.

Fail closed on mismatched topology, invalid compact state, insufficient memory budget, mismatch or interrupted ownership. Do not enable release-by-default until all correctness gates pass and native peak-memory benefit is demonstrated without unacceptable regression.

## Dispatch policy
Preparation and publication of this document do not authorize execution. No workflow_dispatch, push-triggered testing, merge or promotion without separate approval.
