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
