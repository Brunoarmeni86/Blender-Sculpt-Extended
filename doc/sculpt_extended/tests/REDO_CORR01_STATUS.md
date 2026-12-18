# REDO-CORR01 — Status 2026-12-18

## Verified synthetic qualification B3-F5
Source commit: 91204585211d5e66e6aa34ca9d73e14bcfc48d45
Local Windows report: REDO_CORR01_B3F5_20261218_105356_REPORT.zip.
RESULT.txt: TEST_EXIT=0, HELPER_EXISTS=True.
TEST.log: two unittest cases passed in 0.135 s (OK).
The report contains the compiled standalone helper and source files.
Coverage: bitwise identity, adjacent positive/negative floats, signed zero,
corner/edge/interior classification, NaN/Inf, truncated dump, invalid region,
and native helper comparison as configured by the runner.
This is synthetic diagnostic qualification, not Blender native qualification.

## Current gates
- B1: Redo divergence reproduced with R08 disabled; root cause remains open.
- B2/B3: opt-in native checkpoints and raw XYZ export published.
- F1/F2/F4: checkpoint validation, streaming C++ helper and tests published.
- F3: full topology identity remains incomplete.
- BUILD01: incremental Windows build requested for source commit above;
  result pending. Preserve previous installation.
- VERIFY01: LionSculpt L6 pending native build; compare COMMIT_3/REDO,
  selected/excluded regions and BEFORE_SWAP/AFTER_SWAP/AFTER_TAG versus
  post-update snapshot. Post-update interval is not isolated depsgraph execution.
- B4/B5: identify cause before changing Undo/Redo or numerical tolerances.

No native correctness or performance claim is made from the synthetic tests.
R08 retention and subsequent optimization remain gated on Redo correctness.

## B4 diagnostic implementation and BUILD02 recovery (2026-12-18)
This update supersedes the pending-build wording above for the current B4 work.
Published source checkpoints:
- H1 e523b82ab4d196647b98af71b9527d13fc193353: targeted restore entry/commit/sculpt update/PBVH checkpoints.
- H2/H3 594bc576bb487c99a78cb9d393f53a003f376a54: regional/global normal averaging checkpoints.
- H4 8b972981efc90657ae350968cf50a08b7ca7e37b: per-call L6 coordinate bit comparison, bounded detailed output (64 changes per checkpoint).
- H5 db5a8a1cfb692ccfcc83b8e33a7eb75926c58b59: coarse face/corner/vertex/edge mapping; not full shared-sample identity.

Diagnostic flag: BLENDER_SCULPT_REDO_ENTRY_AUDIT_V01=1.
Target grids 9038 and 22977 are fixture-specific. H4 uses a fixed-size stack snapshot.
No intended geometry or tolerance changes. Native compilation and causal validation remain pending.

BUILD02 initially stopped at dirty-source preflight. FIX02 report
REDO_CORR01_BUILD02_FIX02_20261218_111742_REPORT.zip was inspected:
RESULT.txt = CHECKOUT_COMPLETE; HEAD_AFTER.txt = db5a8a1cfb692ccfcc83b8e33a7eb75926c58b59.
LFS_VERIFIED.txt contains 360 verification records. TARGET_CHANGES.txt lists only
this status document, subdiv_ccg.cc and sculpt_undo.cc.
The runner checks full SHA256 against LFS OIDs before and after checkout.
No reset or clean requested. BUILD02-FIX03 incremental build with protected LFS
preflight and separate installation has been provided; result not yet received.

Next gates: native compile/install/smoke, VERIFY02 causal trace on LionSculpt L6,
shared-sample identity if needed, then B5 correction and regression testing.
R08 optimization remains gated. Do not treat publication or checkout as native PASS.

## Continuation handoff — 2026-12-18, after VERIFY02
Latest native source: db5a8a1cfb692ccfcc83b8e33a7eb75926c58b59.
Reports supplied in chat: REDO_CORR01_BUILD02_FIX03_20261218_111838_REPORT.zip
and REDO_CORR01_VERIFY02_20261218_112232_REPORT.zip.
Prior session reported build/install/smoke PASS and workload FAIL (Redo did not
restore committed state). These are session-reported findings; re-open original
reports before certifying them. No raw XYZ dumps in VERIFY02.
Windows executable:
C:\BlenderDev\R08_GLOBAL_FRAME_V01\install_REDO_CORR01_B4_20261218_111838\blender.exe
Fixture: %USERPROFILE%\Documents\work\LionSculpt.blend (copy before testing).
Workload: C:\BlenderDev\BC2_D6_TEST\BSE\doc\sculpt_extended\tests\bc2_w03_commit_workload.py.
R08 flags disabled; diagnostic flags REDO_ENTRY_AUDIT_V01 and REDO_GRID_AUDIT_V01
with BLENDER_SCULPT_ prefix enabled. 

Reported causal finding: clean regional normal refresh before Redo exchange
changes four Z components on grids 9038 and 22977 during
REGIONAL_AFTER_BOUNDARY, not REGIONAL_AFTER_INNER. Earlier VERIFY01 reported
max absolute difference 2.3283064365386963e-10. Do not relax equality.
Inspect original logs for exact bit patterns, sample IDs and topology before
using them as test expectations. Global normal averaging also reportedly
changes coordinates. Root kernel within boundary averaging remains to isolate.

### Resume here: B5 (not implemented)
1. Audit BKE_subdiv_ccg.hh and intern/subdiv_ccg.cc callsites, including
   BKE_subdiv_ccg_update_normals, BKE_subdiv_ccg_recalc_normals,
   BKE_subdiv_ccg_average_grids, subdiv_ccg_average_faces_boundaries_and_corners,
   average_grid_element, GridElementAccumulator and seam journal.
2. Introduce explicit channel policy with legacy-compatible defaults.
   Proposed policies: NormalsOnly, GeometryAndNormals, MasksOnly, AllChannels;
   exact representation to be decided after auditing all combinations.
3. Propagate policy through inner/boundary/global averaging; protect coordinate
   stores and coordinate journal/shadow capture, retain legitimate stitching.
4. Migrate PBVH Tree::update_normals and sculpt refresh/Undo callers only after
   checking producer contracts. Do not blanket-disable stitching on clean flags.
5. Verify masks, normals, hidden data, ownership, persistent layers and
   legitimate geometry operations. Compile incrementally and repeat VERIFY01
   full raw comparison plus VERIFY02 trace, then repeated Undo/Redo regressions.
6. Keep R08 retention/R09 optimization gated until correctness is demonstrated.

User workflow: incremental actual GitHub commits on experiment/r08-global-frame-v01,
compare-and-swap branch updates, Instant unless user consents to higher effort.
Windows build root C:\BlenderDev\R08_GLOBAL_FRAME_V01 (source/build).
Preserve prior installs; verify LFS SHA256 rather than reset/clean.
Use PowerShell & { ... } wrapper and report ZIP even on failure.
Do not claim stable release or native correctness from diagnostic success.

## B5 — Experimental explicit CCG destination channels (2026-12-18)
This supersedes the earlier "B5 not implemented" entry. Source base:
982e99679e43e16415fcdd3b096afd885363dc7e. No tolerance change, no stable merge.

Original VERIFY02 receipt and STDOUT were re-read: internal FAIL ("redo did not
restore committed state"); process status EXITED, exit code absent. Before
paired exchange, clean regional boundary averaging changes four Z words:
9038/1063 b95f11f8 -> b95f1208 (16 ULP);
9038/1064 39dade90 -> 39dade94 (4 ULP);
22977/329 3a89522b -> 3a89522c (1 ULP);
22977/461 3b6931b1 -> 3b6931b0 (1 ULP).
The same boundary route changes two further words after workload end.
Global evaluation also performs legitimate geometry stitching; it is not
globally disabled.

B5 implementation:
- CCGUpdateChannels separates positions, normals and masks. Bool entry points
  retain the legacy channel combination and averaging order, including full
  evaluation and the Shape Key adjacency reuse path.
- Pair and accumulator stores, seam journal events and sparse position
  prewrite acquisition respect independent destination authority. Normal
  recalculation may read coordinates without writing them.
- BLENDER_SCULPT_REDO_NORMALS_ONLY_B5=1 opts in to normals-only PBVH refresh
  for a narrow candidate: idle, clean, top-level Sculpt Layers CCG in Sculpt
  Mode, single modifier, no Shape Key/deform/base/shrinkwrap/displacement
  mode, no filter/expand/stroke or active mutation transaction, valid session
  binding. The route logs [REDO_B5_CHANNELS] policy=NORMALS_ONLY or LEGACY.
  The candidate predicate is experimental, not proof of geometry authority.
- BLENDER_SCULPT_MASK_ONLY_STITCH_B5=1 opts in to masks-only averaging in
  Expand Mask, Mask Filter and Mask Init. It is independent of the Redo flag.
- With both flags unset or 0, legacy callsites remain unchanged. No change
  to persistent Undo payload exchange, topology, or numerical tolerance.
- The standalone test compiles the actual pair/accumulator kernel bodies
  against minimal substitute arrays, vector math and journal/lease storage.
  Local Linux C++17 PASS, 192 combinations (8 policies x 4 optional-channel
  layouts x 3 pair/accumulator/alias routes x 2 sparse-shadow modes), plus
  dispatch source checks. This is synthetic, not a Blender-native compile.

### Resume: BUILD03 / VERIFY03
1. Incrementally build this commit on Windows, retain BUILD02 installation.
   Record exact HEAD, executable SHA256, smoke and compiler results.
2. Run the same LionSculpt L6 workload with R08 disabled and both B5 flags
   off as control. Then enable only REDO_NORMALS_ONLY_B5, retain the two
   diagnostic flags, and compare complete COMMIT_3/REDO raw coordinates
   and all channel/persistent digests. Require observed NORMALS_ONLY on the
   offending pass, zero position-bit changes, correct Undo/Redo, no missing
   snapshots or topology mismatch. If the policy logs LEGACY at that pass,
   classify as non-activation, not successful qualification.
3. Repeat with Mask flag independently, then jointly; test Mask Init,
   Filter and Expand including undo, redo, hidden data and seam masks.
4. Test geometry-positive stroke, shape key, full evaluation, modifier
   changes, multi-layer and lower-level operations; force fallback with
   an active cache, dirty coordinates and disabled flags. Confirm geometry
   seam stitching and normal correctness. Repeat save/reopen and Undo/Redo.
5. Native compile, full topology identity, independent numerical/normals
   validation and regression/performance qualification remain open. No
   general clean-refresh policy or stable release is approved. R08/R09
   retention stays gated until native evidence succeeds.


## BUILD03 / VERIFY03 / UNDO-META01 checkpoint (2026-12-18)
Tested source: f1f97baf163ecdd57a6377e3a31a15902e5cf203. Native Windows B5 executable ran the workload.
Original VERIFY03 receipts and NUMERIC_RESULTS.json were re-opened for this
documentation update. Reports retained locally:
- REDO_CORR01_BUILD03_20261218_120259_REPORT.zip (build success session-reported).
- REDO_CORR01_VERIFY03_20261218_122633_REPORT.zip.
- REDO_CORR01_VERIFY03_20261218_122633_REPORT_NUMERIC.zip.
- REDO_CORR01_VERIFY0405_PREFLIGHT_20261218_123920_REPORT.zip.
- REDO_CORR01_VERIFY0405A_20261218_124134_REPORT.zip.
- REDO_CORR01_VERIFY0405A_FIX01_20261218_124316_REPORT.zip.

### B5-H: LionSculpt L6 numerical acceptance
R08 disabled. A legacy (0/0) reproduces Redo failure: 2 grids (9038,22977),
4 edge samples / 4 XYZ components, max absolute 2.3283064365386963e-10,
max 16 ULP, no nonfinite components. B normals-only (1/0) and C combined
(1/1) receipts COMPLETE_REVIEW_REQUIRED with no internal error.
For each B/C, COMMIT_3 -> REDO, REENTER and RESTORED_LEVEL are BITWISE_EQUAL
in the independent local NumPy comparison report: 91,783,098 components
per comparison, zero changed components, zero nonfinite, zero ULP.
Six successful comparisons, 550,698,588 component comparisons in total.
All six pairs and A COMMIT_3 share SHA256:
2cfc00aa4f1a425fe8a3da0957c6ee46f8e4e8554e72a3a0b1a4df5001c9ad92.
Raw dumps remain on Windows; the uploaded numeric report is evidence of
the local comparison, not a second execution against raw bytes here.
A reentry/restored snapshots are missing because its workload failed.
B5-H accepted for this fixture only. Mask-specific operator activation,
full topology identity, independent normals accuracy, repeated stress,
save/reopen and performance remain unqualified. Do not enable by default.

### VERIFY0405-A / FIX01: separate metadata Undo blocker
Both original and timer-separated FIX01 reports have four FAIL receipts
(A legacy, B normals-only, C mask-only, D combined), all at
bpy.ops.sculpt.multires_layer_group_create(), with:
"Sculpt layer metadata Undo context is unavailable".
FIX01 summary confirms 4/8 checkpoints for every configuration.
Original test line 72; FIX01 line 92. Timer separation did not resolve it.
Earlier session review reported preserved Mask/visibility/displacement
fingerprints at first four checkpoints, and FIX01 undo.poll False versus
group-create.poll True; recheck full traces before certifying those details.
No evidence of a B5-specific regression from this matrix; common failure
does not establish when the defect originated.

### Resume: UNDO-META01 and independent Mask qualification
- Audit SculptLayerMetadataUndoScope in sculpt_ops.cc, ED_undo_stack_get,
  step_init ownership, scene/runtime/session/PBVH availability, push_begin
  and push_end_ex, rebuild and poll contracts. Identify the exact failed
  precondition before changing behavior. Do not remove guards, bypass
  snapshots, or close another operator's transaction.
- Local read-only extraction runner UNDO_META01_AUDIT01 was supplied;
  report not yet received. No native fix implemented.
- VERIFY0405-B: independent Mask Init/Filter/Expand in 0/0,1/0,0/1,1/1
  matrix; assert actual operator route, mask changes/equivalence, coordinate
  preservation, hidden data and Undo/Redo. Do not require group creation.
- VERIFY0405-C/D/E/F: repeated multilayer Undo/Redo, geometry-positive
  strokes, journal/PBVH/sparse shadow, Shape Keys/symmetry, deterministic
  repeated performance tests. Investigate reported B timing anomaly.
- R08-F5 and R09 remain gated. No stable merge or default flag change.

## UNDO-META01 C4 diagnostic campaign

FIX02 reproduced the Group Create admission failure in all four B5 configurations with a non-null pending step before and after commit. C3 and C4-A–F add opt-in identity, encode, publication, editor skip, MemFile suspension, live ownership and WM begin traces. Enable BLENDER_SCULPT_METADATA_UNDO_AUDIT_V01=1. The new undo_meta01_checkpoints.py is a reduced GUI reproduction ending at Group Create; its markers correlate native traces but do not independently inspect the Undo stack. Run the original FIX02 workload separately for merge/undo/redo coverage. Native build and runtime validation pending. No admission guard removed.

### Development checkpoint — 2026-12-18 (BUILD05 pending)

Source target: `974dcd69153d741a3627fc5e640ccbc527d55c68`.
Branch: `experiment/r08-global-frame-v01`.

| Block | Commit | Status |
| --- | --- | --- |
| C3 native step lifecycle | 5b4859459649 | Published |
| C4-A pending/active step identity | 4eb697b27167 | Published |
| C4-B encode failure/publication | 64799c9d54ab | Published |
| C4-C editor push/early exits | 7e0f385164c4 | Published |
| C4-D internal MemFile suspend/resume | 4b3a2833e914 | Published |
| C4-E live ownership finalization | 154b58616f1a | Published |
| C4-F/G/H operator entry, reduced GUI test, docs | 974dcd69153d | Published |

FIX02 evidence: all four configurations failed at Group Create; pending step remained non-null and unchanged across GROUP_BEFORE_COMMIT, GROUP_AFTER_COMMIT and ENTRY. Scene, runtime, session and PBVH were present. This does not yet identify the originating operator or establish a leaked transaction.

BUILD05/FIX03 PowerShell runner supplied to user; execution not yet reported. Build the exact source target above (this subsequent documentation-only commit is not the binary target). Reuse incremental build, separate install, verify build hash and binary SHA256, syntax-check both Python scripts. Run reduced legacy GUI reproduction from `doc/sculpt_extended/tests/undo_meta01_checkpoints.py`, then original FIX01 workload in A legacy, B normals-only, C mask-only, D combined. Enable metadata audit and preserve complete stdout/stderr and receipts. Expected archive: `UNDO_META01_BUILD05_FIX03_*_REPORT.zip`.

Review native INIT/REPLACE/CONSUME/ENCODE_FAILURE/STEP_PUBLISHED, SCULPT_END, LIVE_FINALIZE, WM_BEGIN/WM_FINISHED, ED_PUSH and MEMFILE events alongside identity and Python checkpoint markers. Reduced test ends at Group Create and does not prove merge/undo/redo correctness; markers do not independently read the Undo stack. WM entry coverage is limited to three Exec/Invoke paths. No native compile or test pass claimed for C3–C4. Do not remove admission guard or force-close an unrelated step. Functional fix pending causal evidence.

### FIX04 — explicit Python Undo comparison

Add a separate reduced workload using `bpy.ops.*('EXEC_DEFAULT', True, ...)` for setup and tested operators. Preserve original reduced workload as control. Run both against BUILD05 with identical environment and fresh GUI processes; compare pending-step identity and WM depth. This tests the Python Undo suppression hypothesis without changing native code or admission guards. Runtime validation pending; no functional fix claimed.
