# ABS01 — D7 validation checkpoint
Date: 2026-12-19. Tested source: b047856ba911d9fdad8fdf7db2d8df8efc969d0a.
Documentation-only checkpoint; no production activation or BUILD08 changes.

## Evidence recorded from session reports
- D6-FINAL02-FIX01: 25/25 native unit tests reported passing, including three coordinator tests and 10,000 synthetic transitions.
- D6-FINAL03: build/install/background launch reported passing. Binary SHA256 7A647383DEDC237650A6B1F1AA4DB2E61818E3FB78CFF375430B4BCEA167000F. Source working tree cleanliness not certified.
- REPORT_D7A_CUMULATIVE01_20261219_124533.zip: L2 native shadow comparator reported max error 8.94e-8, max RMS 2.58e-8, eight continuity receipts; L3–L5 skipped for lack of eligible fixture. Evaluated mesh reads in Sculpt Mode were not a reliable live CCG observation.
- REPORT_D7A_ALT01_20261219_124859.zip: session analysis reported 18/18 final Object Mode comparisons bitwise equal, 6,600 cyclic assignments, 6,621 continuity receipts, authority=0, original fixture hash unchanged. Geometry responds to strength in independent evaluation. These figures are transcribed from the session analysis, not a fresh archive audit in this commit.

## Qualification limits
Final Object Mode equality does not prove absence of transient CCG drift. One-shot Shadow reference is not persistent coordinator publication. Payload integrity, concurrent writer exclusion and L3–L5 remain unqualified. Interleaved native/Python logs limit receipt completeness.

## Next gates
1. D7-B01 runner supplied in session, awaiting report: two-layer alternation (skip if unavailable), composition restore, 20 session rebuilds, 20 L1/L2 transitions, temporary save/reload.
2. D7-B remaining: actual sculpt payload edits, active-layer changes, Undo/Redo, native invalidation evidence.
3. D7-C: wire persistent coordinator to interactive transaction boundary, conservative revocation, no authority until qualified.
4. D8: live CCG drift against independent stable reference, 100/1,000/10,000 transitions, multilayer and L2–L5.
5. PERF01/MEM01 and final regression campaign.

Keep BUILD08 untouched. Do not mark D7-B or persistent reference as passed until evidence exists. No new build required for current D7-B01 runner.

## D7-B01 result — 2026-12-19
Archive REPORT_D7B01_20261219_125130.zip reopened: six files. JSON confirms five completed tests and six bitwise-equal comparisons, each 98,306 vertices, zero max/RMS/changed. Two-layer alternation, composition restore, 20 session rebuilds, 20 level transitions and save/reload completed; four metadata checks true. D7-B01 geometry PASS. Persistent runtime qualification remains open. Next: D7-C source audit and integration; D7-B02 payload/undo tests in next native campaign.


## AUDIT01–07 checkpoint (2026-12-19)

Static inspection only; all post-D6 changes require cumulative native compilation and runtime validation. BUILD08 remains untouched. Shadow authority remains zero.

| Fix | Commit | Scope |
|---|---|---|
| FIX01–02 | b8308beb1a86 | Effective zero transitions and finite direct evidence |
| FIX03 | b7ae5fad2ee3c | Explicit normals-only opt-in, legacy default preserved |
| FIX04 | f017f49992c9 | MemFile invalidation and detached storage release outside journal lock |
| FIX05 | e21b5b13c897 | Charge resident weight cache during preparation |
| FIX06 | c22c9129f43f | Capture lock wait/hold instrumentation; synchronization unchanged |

### Remaining constraints

- CCG positions remain public; observed receipts do not prove exclusive writers.
- Persistent shadow is single-layer, one initial capture per qualified CCG lifetime. No automatic recapture after incompatible edits.
- Global payload revision conservatively invalidates unrelated owners. Budget is per transaction, not process-wide; reshape scratch and aggregate resident memory need measurement.
- Native capture holds the global cache mutex through reshape and delta generation. Measure before changing lock scope.
- MemFile release assumes serialized editor lifetime; test failed decode and reused depsgraph.
- True normals-only requires both BLENDER_SCULPT_WEIGHT_HOT_SKIP_STITCH=1 and BLENDER_SCULPT_WEIGHT_HOT_NORMALS_ONLY_V01=1; compare seam coordinates against legacy.
- Finite comparison is not a numeric tolerance certificate. Direct and reconstruction shadow completions must remain diagnostic only.
- Verify zero crossings, visibility, repeated shadow reuse, strict promotion refusal, replay, coverage mismatch, memory refusal, payload edit and Undo/Redo. Then run live CCG drift and L2–L5 campaigns. No production publication or performance claim yet.

Next: FIX08 native tests, AUDIT08 cumulative build, runtime campaign. Prior report summaries are not substitutes for new runtime evidence.


## Handoff checkpoint — resume in a new session

Branch: `checkpoint/abs01-d7-validation`. Documentation predecessor: `e1962bf31b6dffec5bbc89cb79b3c5a4db7bed1b`. Last code commit: `c22c9129f43f6ec1951e240567c9eef91f524725`.

AUDIT07: FIX01–07 published; FIX08 pending. Resume by locating the D6 native tests from commit b047856ba911d9fdad8fdf7db2d8df8efc969d0a and adding shadow transition, strict promotion refusal, replay, coverage, zero-weight and budget refusal tests. Inspect actual signatures before editing. Then compile the checkpoint branch in a separate install directory; do not overwrite BUILD08. Run native tests before interactive campaigns.

Last previously reported native baseline: D6 25/25 tests; D7-A L2 18/18 final Object Mode comparisons bitwise equal. These do not validate live CCG drift or the post-D6 code. D7-B reported results require original archive verification if used as certification. Runtime validation of FIX01–06 is outstanding. In particular verify zero normalization at both setter and prepare call, finite comparison gate, seam preservation, MemFile lifetime, budget refusals and lock timings.

Production admission remains blocked on native writer exclusion, live surface equivalence, rollback and performance/memory evidence. Do not merge or enable production publication on the basis of diagnostic receipts. Keep authority=0. Continue incrementally, recording actual commit hashes and test evidence.
