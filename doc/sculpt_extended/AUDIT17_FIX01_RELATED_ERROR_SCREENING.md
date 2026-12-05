# AUDIT17 FIX01 — related-error screening and native continuation gate

2026-12-05. Baseline 71127259e436849bca6ae32fbfa028bef51bdbbf; workflow 47549136774 completed successfully (source-contract CI, not native compilation).

Following the first cumulative native build failure and FIX01, screened the related Array/MutableSpan calls in sculpt_undo.cc against BLI_array.hh and BLI_span.hh. The concrete Array<bool>::fill_indices misuse in the paired layer/CCG path is corrected via as_mutable_span(). The other fill_indices calls examined operate on MutableSpan parameters. No additional concrete compile error was identified by this limited source screening; this is not a guarantee of successful compilation or linking.

## Outstanding native checks
- Complete the incremental VS2022 Release INSTALL build from FIX01, verify installed executable identity and preserve prior installation.
- Undo HR: unique grid ownership, shared vertices, mixed compressed/native fallback, rejected stage, retry, repeated Undo/Redo and exact payload/redo parity.
- Mesh/Shape Keys: exact correspondence between saved indices and position arrays, dependent key translations, basis and deformed cases.
- Global UndoStack: cursor and applied-state consistency after refusal, including intermediate steps, skipped steps and mixed memfile boundaries.
- Commit/Reshape: pointer bindings after reallocations, recovery after failed refresh, geometry/mask/layer consistency, legacy files and external storage.
- OpenSubdiv: allocation failures, admission checks and rollback; reproduce the earlier failure only with safe bounded fixtures/fault injection.
- Performance: regional versus full scans, Undo staging memory and latency, serial/parallel A/B, L4/L7, compare previous native build. Preserve Other Layers and Draw Transport also require interactive regression checks.
- Full linking, installed startup, save/reopen and independent native matrix remain outstanding.

## Decision
Do not introduce further speculative C++ changes before the next native build result. This record changes documentation only; the previously supplied FIX01 compilation command remains valid at its pinned source commit. If compiling this documentation-only successor instead, set ExpectedCommit to its exact full SHA. No native build, test, or benchmark is claimed here.
