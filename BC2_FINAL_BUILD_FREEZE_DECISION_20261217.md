# BC2 — Final build freeze decision (2026-12-17)

User-approved consolidation policy. E01-A/B/C at 34/36 completed runs; L6 10/12. Await DEFAULT R3, OFF R3 and final campaign integrity report. This is a configuration decision, not release certification.

## Preserve all 17 default-enabled subdivision flags
Prefix BLENDER_SCULPT_SUBDIVIDE_:
- PARALLEL_V01
- ZERO_V01
- MOVE_SCRATCH_V02
- COARSE_REUSE_V02
- TOPOLOGY_V03
- REGIONAL_V03
- BASE_PHASE_V03
- MASK_SCRATCH_V04
- PREPARE_PARALLEL_V04
- COMBINED_V05
- GRID_OWNER_V06 (priority: numerical repeatability and integrated performance)
- LAST_WRITER_V07
- DETAIL_CACHE_V08
- ORIGINAL_XYZ_V08
- DIRECT_TANGENT_V09
- ZERO_SCAN_V10
- SUPPORT_SCRATCH_V10

Preserve diagnostic flags, fallback paths, ownership and transaction safeguards. Freeze subdivision algorithms and architecture; change only for demonstrated functional defects, regressions or data-integrity failures. Carry these optimizations and validation evidence into Blender 5.4 porting. Integrated campaign does not isolate all individual flag effects.

## Evidence at decision
Previous checkpoint b9c9fdf9cfd18532a342ccea85a7424117d8eaee. L4/L5 median integrated operator speedups 4.45x/4.37x vs internal BSE OFF baseline, not official Blender. L6 DEFAULT R1/R2 29.033/27.577 s. OFF_V06 R1/R2/R3 121.207/398.714/121.126 s, all 72/72 comparisons bitwise equal, 6,213,943,728 scalar components, zero coordinate/normal residuals. DEFAULT_NO_V06 R1/R2/R3 39.900/40.162/185.908 s, median 40.162 s. All completed L6 runs topology-match and pass automated gates. Sporadic timing anomalies retained; external contention/autosave is an unverified hypothesis, not a proven cause. Defer root-cause performance investigation; do not alter runner or RAM guards.

## Remaining release gates
1. Finish E01-C and verify final source hashes/report; publish final consolidated results.
2. E02 save/reopen persistence.
3. E03 HR Mask/Hidden.
4. F01 interactive Undo/Redo and functional checks.
5. RNA01 four startup RNA errors: identify and assess.
6. Clean native build and final verification.

Non-V06 numerical residual acceptance remains open. No source changes authorized by this decision. No additional speculative optimization before final build. Await current test completion.

### E01 final checkpoint — 2026-12-17
B/C completed 24/24, cumulative with earlier L4 36/36. L6 final median DEFAULT 27.900 s vs OFF 155.476 s (5.57x internal); V06 isolated 144/144 exact across L5/L6. Source fixtures unchanged per report. Supersedes provisional 34/36 and L6 two-run medians above. Non-V06 residual review, persistence, HR Mask/Hidden, interactive Undo/Redo and RNA startup/clean build remain open. See [final report](BC2_E01_BC_FINAL_VALIDATION_20261217.md). Freeze unchanged.
