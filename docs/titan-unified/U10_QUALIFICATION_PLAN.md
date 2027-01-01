# U10 — manual qualification plan (NOT EXECUTED)
No new workflow dispatch or executable workflow registration. Infrastructure reference: Brunoarmeni86/BSE-Build-Infrastructure, .github/workflows/bse-final-portable.yml at blob b75c1d69dda07b663ba2a6fcc3537a692f498f3d. Do NOT dispatch the old final workflow as-is: it pins a prior TITAN source.

## Before authorization
Pin exact U02–U09 candidate commit, base 57164299d0893e30e6023f3180c2da5081a09178, and verified BUILD10 baseline separately. Prepare independent checkout/build/install directories in C:\BSE-Release; never use C:\BlenderDev or overwrite portable TITAN/BUILD10. Runner BRUNO-BSE-01; record MSVC/CUDA/Warp SDK, configuration/cache, environment, GPU driver, commit and hashes. Require clean checkout, no Blender running, minimum 12 GiB free RAM and 100 GB free disk as prior infrastructure guard. Candidate XPBD options OFF; independent GPU route measured separately, fallback CPU.

## Lanes (manual, after explicit authorization)
1. Baseline BUILD10 and TITAN immutable receipts, matched fixtures/config.
2. Candidate default (both new opt-ins unset), then SCP only, full-grid copy only, both together.
3. Native registered M05 primitive suites and benchmark; verify test counts per actual runner, no presumed PASS.
4. Subdivision V01–V06/FIX02 L5/L6; exact per-channel fingerprints; Undo/Redo 10 layers including historical AB02 failure, compressed/raw history and undo after stroke, separate/symmetrize/shape keys; rollback/failure and reopen persistence. Verify private lease lifetime and fallbacks.
5. SCP border/interior, zero factors, odd grids and same floating point order. Compare exact results and repeat timing/RAM; grid-copy all-sample coverage and partial/invalid fallback.
6. Viewport/object mode: LionSculpt and multi-object angelo fixture if available; median/tails, peak RSS/VRAM, normals, draw and CCG consistency. Baking: same scene/512 px, maps incl. polypaint; numeric comparison and overlap/UV/normal, then higher resolution only with memory budget.
7. GPU independent: optional native CUDA/Warp compiled package vs CPU fallback with exact configuration and runtime invocation receipts. No physical brushes.
8. Clean-profile GUI, presets and packaging portability; record enabled/disabled states and binary hashes.

## Admission and reporting
Record raw timings and repeated paired ratios, exact/floating-point tolerances justified per family, peak RAM/VRAM, output hash/channel deltas, fallback count and failure witnesses. Reject incorrect, slower, ambiguous or unmeasured runtime promotion. Reconcile each REC/OPT as present/compiled/active/qualified/missing individually. Keep actual results and concise diagnostics, not oversized temporary artifacts. No claim that candidate is a qualified build until all selected gates pass. No automatic release/merge.
