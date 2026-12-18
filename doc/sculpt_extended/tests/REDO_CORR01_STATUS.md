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
