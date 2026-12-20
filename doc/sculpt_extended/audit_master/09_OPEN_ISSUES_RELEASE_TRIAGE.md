# 09 — Open issues and release triage (2026-12-20)
Evidence synthesis, not new reproduction. Donor 86b6f5c8fc13375db8c7e46ddaa4bc770cd5e36d. Re-read 06A12,07F,08A,08I08. Historical failure != current BUILD10 defect. Status H historical FAIL, I incomplete, R restricted research, V verification risk.
| ID | Status | Evidence / next discriminating test | Gate |
|---|---|---|---|
| O01 | H | AB02 continuation 1541 changed samples, max Euclidean .01086707; pin report and rerun restore-only then continuation on BUILD10 | T05 |
| O02 | H | BC2 FIX08 double Mask inversion 216/124416 changed max2.98e-8; separate arithmetic involution from exact Undo, verify current contract without retroactive tolerance | T06 |
| O03 | H | VALID02 23 executed/0 numeric acceptance despite hard invariants; F18 six exit2; F21/F22 route-dependent residuals. Reproduce ordinary and corrected commit separately with independent persistent and surface oracle | T04/T05 |
| O04 | H | BC2 TEST09 Compact25 FAIL; recover raw report and distinguish rendering, geometry, activation and harness failure; A00–04 on current binary | T07 |
| O05 | I | BC2 Commit20 INCOMPLETE, ShapeKey10 REVIEW_REQUIRED/30 INCOMPLETE; current native transactions, animation, refusal and persistence | T04/T08 |
| O06 | V | Four reported RNA startup errors despite build/smoke PASS; capture exact stderr and registration identifiers, current binary SHA | T01/T02 |
| O07 | V | SEP02/SYM01/EXTRACT01/REMESH01–02 terminal history and recovery; inject allocation/publication/MemFile failure, compare source, history cursor and redo | T05 |
| O08 | V | Independent Mask lattice/presence, hidden, FaceSet, paint and metadata exact roundtrip; unaffected channels | T06 |
| O09 | V | Draw Transport stale binding/cancel and native restore lifetime; interactive confirm/cancel, topology/owner invalidation | T05 |
| O10 | I | Effective 15/17 expected startup controls, V03 precedence; actual receipts, explicit override, L4–L6 parity | T02/T03 |
| O11 | I | Native ordinary Mesh/Grids timing, unique allocation/commit/VRAM, 8GiB real hardware; same binary A/B, matched stock baseline separately | T07 |
| O12 | I | Full cumulative save/reopen, mixed operations and exact identities, binary/fixture hashes and archives | T08 |
| O13 | R | Corrected High/Axis/Low, local active-layer commit proof false, ABS01 authority0, Global Frame V02, live hybrid normals, EXTREME, pending brush flags. Preserve restrictions; no promotion required for stable release | scope |
| O14 | I | Actual upstream 5.4 pin/merge base, full donor diff beyond 300-file API cap | port only |
Prioritize O06 identity/startup, O01/O02/O03 correctness, O07–09 fault/ownership, O05/O08/O12 cumulative, then O10/O04/O11 performance. A historical experimental route failure is not a stable-release blocker if route remains inaccessible and fallback qualified. Any reproduced failure in admitted persistent data/history or required startup is blocker until corrected or explicitly safe restriction validated. No test threshold relaxed post hoc. T01–T08 remain canonical. Build10 provisional donor; no BUILD11 authorized, no port implementation. Next 10 checkpoint with evidence retrieval and execution order; final freeze only after native qualification. No source changes or tests.