# BAKEMASTER FIX17 — cumulative implementation and qualification checkpoint

Date: 2026-12-30. Status: **compiled and retained as experimental performance reference; Q01 512px passed, broader qualification pending**.
No promotion or merge. No benchmark dispatch. Preserve BUILD10 and the previous candidate.

## Immutable references

- Candidate starting point: `a67b171f0010bf761fc5b1ed3a23ffafede0a8ce`.
- FIX17-A01: `52be88a0ab189ec08b07cb79f66e4275ae5aa808`.
- FIX17-A02/B01/C01: `77bbeaed2acab75050e63d69031f789b16979638`.
- Source blob verified after publishing: `e06d792c8d530157d1c6f4f636bb44621a286272`.
- All source changes isolated to `source/blender/render/intern/multires_bake.cc`.

## Independent switches (default off)

| Block | Environment variable (=1) | Implementation |
|---|---|---|
| A01 | BLENDER_MULTIRES_BAKE_ROW_EDGE_REUSE_FIX17 | Reuse triangle edge differences in HQ row bounds; keep arithmetic and clipping order. |
| A02 | BLENDER_MULTIRES_BAKE_CACHE_FLAGS_FIX17 | Snapshot twelve existing hot switches on first relevant use in a fresh process. Covers grid sampling, fusion evaluation, scalar sample and owner paths. Disabled path retains live reads. Existing FIX04 collector cache stays independent. |
| B01 | BLENDER_MULTIRES_BAKE_COVERAGE_UV_REUSE_FIX17 | Prepare native scalar coverage barycentric coefficients once per triangle, across center and subpixel passes. Preserve float differences, double calculations, native epsilon guard, and native fallback for non-finite/degenerate coefficients. |
| C01 | BLENDER_MULTIRES_BAKE_GRID_COORD_REUSE_FIX17 | Reuse the first corner and each decoded immutable grid coordinate for the subdivided face reader. Works with either reader representation, without changing its selection. |

A02 requires fixed environment before launching Blender; restart the process for any changed switch. Do not mix in new quality, UV coverage, margin, supersampling, compression, thread, or resolution settings during A/B. The FIX04 SIMD conditioning threshold is unchanged; B01 is a separate scalar path, not SIMD. Compiler FP contraction/vectorization and real numerical equivalence still need verification.

## Safety decisions

- No early rejection of covered scalar samples: even a losing sample can contribute to height_min/height_max and displacement normalization.
- No changes to lock ownership, coverage publication, raster visit order, mask semantics, sample accumulation order, compact owner layout, staging budgets, or output commit/rollback policy.
- No new global geometry storage, persistent pointers or extra output-sized buffers.
- Preserve the original paths when FIX17 flags are unset. Existing FIX04/FIX16 flags retain their independent meaning.

## Previous campaign evidence (not FIX17 qualification)

Previous interrupted campaign: BSE-Build-Infrastructure run 52772846997. Read-only recovery: run 52802462842, job 163443180672. Recovered 424 files, 24/36 full individual reports; sessions.json contained 32 rows, including eight 600-second timeouts at 2048 overlap/mixed (including baseline). Of 240 numerical comparisons, 216 completed and passed, with zero max error/coverage mismatch in valid comparisons. Breakdown: 512 144/144; 2048 seam 48/48, overlap 8/24, mixed 16/24. Missing/timeout comparisons are not passes. Preserve recovered reports; do not rerun this entire campaign just to fill the missing rows.

## D/E — qualification plan (Q01 initial screening completed; remaining gates pending)

1. Compile the exact source commit above on the runner BRUNO-BSE-01 in isolated BSE-Release work/build/output paths; preserve and verify hashes of BUILD10 and previous candidate; require no residual processes.
2. Run reference/candidate comparison with identical existing FIX16/FUSION configuration in fresh processes. First compare prior candidate versus FIX17 with all four new switches disabled. Then compare FIX17 disabled versus enabled cumulatively. Isolate each new switch in a small case if cumulative correctness fails or performance regresses.
3. Start with 512 seam, overlap and mixed fixtures and all supported baked maps (scalar/vector displacement, normal and other existing campaign outputs); include supersampling 1, 2 and 4 and 8 fallback. Verify native tiny/degenerate, flipped UV, non-finite and out-of-tile cases; compare exact coverage/masks, per-map maximum and RMS numerical deltas, displacement extrema/normalization, and finite outputs. Native fallback and compact/legacy reader need exercise.
4. Only after 512 correctness, run a targeted 2048 set (seam first, then a bounded overlap/mixed case). Use paired baseline/candidate measurements, identical machine state and fixed timeout. Record incomplete pairs separately; don't silently mark pass or repeat long runs without review.
5. Collect wall time per phase and map, peak RSS/VRAM, coverage, hashes, normalization, comparator settings, activation/route evidence when available, timeout and process state. Retain reports and evidence, not redundant build artifacts. Report speedups only for complete valid pairs; no promotion without build correctness, numerical pass and useful measured benefit.
6. If cumulative pass, choose only contributing switches; leave all experimental switches default-off until explicit promotion approval. Roll back by selecting the immutable candidate commit, not by modifying protected branches.

No tests/Actions manually started as part of this source checkpoint. This is a qualification specification, not a new executable CI workflow or a claim that qualification passed.


## Q01 qualification and retention decision — 2026-12-30

- Compile/startup: infrastructure run [52808115153](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/52808115153), PASS; embedded build hash 77bbeaed2aca; original source HEAD restored; BUILD10 unchanged.
- 512px screening: [52809957112](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/52809957112), PASS, nine sessions, 72/72 comparisons, no diagnostics. FIX16 reference and FIX17 OFF/ON used identical FIX16 switches. One repetition per geometry.
- Read-only evidence audit: [52812004224](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/52812004224), PASS; report hashes verified; geometry counts, coverage, reported map hashes and six fused route activations per session match across variants.

| Geometry | FIX16 seconds | FIX17 OFF seconds | FIX17 ON seconds | Speedup vs FIX16 |
|---|---:|---:|---:|---:|
| Seam | 39.3286 | 41.6191 | 4.1379 | 9.50x |
| Overlap | 71.6398 | 73.2196 | 4.2090 | 17.02x |
| Mixed | 52.2781 | 52.5537 | 7.1731 | 7.29x |
| Total | 163.2465 | 167.3924 | 15.5200 | 10.52x |

Times are sums of the three level baking measurements, not end-to-end wall time. Aggregate reduction approximately 90.49%. All four maps at each level have identical reported hashes across variants. Individual switch contributions, repeatability, peak RAM/VRAM, broader edge cases and higher-resolution scaling remain unqualified. A02 is a hypothesis, not an isolated causal finding.

User decision: retain all four FIX17 switches and source commit 77bbeaed2acab75050e63d69031f789b16979638 as the new experimental performance reference. Keep default-off behavior and activate explicitly for candidate testing. Preserve BUILD10 and FIX16. No merge, promotion, new compilation or benchmark authorized by this documentation update. Do not repeat the long D2 campaign; defer broader testing to cumulative qualification.

Evidence directory: `C:\\BSE-Release\\reports\\FIX17_Q01_52809957112_1`.
- sessions.json SHA256: 6A797BB7171BDB3602ADA05AA34558F6185A901BD0874B8E3CD1E903BDE1EC47
- numeric.json SHA256: 7D954225BB7270141DCF1883ECAF6459B3AC6F1289A801FECE948A0EB6453EED
- summary.json SHA256: 5FA7644D40C015093401A7D00C69407C0D1530CC39BC5BE5928B865454F5DBC8

## Development freeze and future handoff — 2026-12-30

User decision: close the current BakeMaster optimization phase at FIX17. Do not start FIX18 or further optimization campaigns. Preserve source candidate 77bbeaed2acab75050e63d69031f789b16979638, all four experimental switches, previous FIX16 reference, BUILD10 and existing reports. Q01 and evidence audit are the accepted 512px checkpoint (10.52x aggregate measured baking speedup versus FIX16; identical reported map hashes; 72/72 comparisons passed).

Future work, only upon explicit authorization: integrate the retained candidate into the final build and perform cumulative qualification, including repeatability, targeted higher-resolution scaling, edge cases, resource telemetry and regression checks. Do not treat Q01 as full production qualification or extrapolate its speedup to untested workloads. No new benchmark, compilation, promotion or merge requested. Resume other development independently of this frozen baker checkpoint.
