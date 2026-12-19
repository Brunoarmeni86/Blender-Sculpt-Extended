# BSE — Overall status and resume checkpoint
2026-12-19. Audit branch audit/master-bse-continuity; historical source pin 9cb538916151f50f1bc98ca985ce2c40664fb042; latest audit before this checkpoint 7fe1ccbc6d5f64eba01f26b2ecf8acbec6887b8d. Not a release certification.
## Audit progress
00_PROJECT_INDEX, 01_FEATURE_INVENTORY (F01–F39), 02_NATIVE_CODE_MAP, 03_ARCHITECTURE: initial versions published.
04A sparse core supplements 04A through 04A08: historical lineage, SCP, XPERF/EXTREME, PP01–PP10 partial, Mask Direct, sparse prewrite, exact SampleRunBuilder, common factor interfaces. Shared physical multichannel storage not established.
04B01–04B04: native Mesh dirty journal, local normals, Compact Geometry/Halo/Avoid Duplicate, Adaptive Stroke V1/V2 partial, Preserve Shape kernel, Undo RAW/ZSTD and bounded lanes, ANG01 reference.
Pending master chapters 04_CPU_PERFORMANCE, 05_MEMORY_GPU, 06_CORRECTNESS_UNDO, 07_VALIDATION_BENCHMARKS, 08_BRANCH_COMMIT_MAP, 09_OPEN_ISSUES. This 10 checkpoint is provisional.
## Product workstreams
| Domain | Recovered state | Remaining gate |
|---|---|---|
| Standard Sculpt | V2/V3/V4 native source verified; compact admission and halo fallback | current defaults, native A/B, upstream comparison |
| Sparse core | sample runs, factor streams, direct spans, sparse publication/prewrite and regional Undo components recovered | PP06/PP09, call sites, shared ownership and storage convergence |
| Sculpt Layers/Multires | High Axis Low, owner/master/views, mutation and recovery contracts, RC2 historical | current corrected evaluator and publication qualification |
| Subdivision | V01–V10 historical flags, BC2 campaigns | reconcile current reports and cumulative interactions |
| Undo/Redo | raw/zstd, 1–8 lanes, 128 MiB scratch target, staged position restore | structural MemFile and shape key regression, current candidate |
| Symmetry/Separate | historical native audit and ownership fixes | reconcile SYMFINAL01 and corrected interactive routes |
| HR Polypaint/Mask/Face Sets | native regional components and historical tests | current defaults, dense and mixed workload parity |
| Draw Transport/animation | historical feature inventory | native code map and cumulative validation |
| Guided remesh | protected BMesh route and GuidedQuad historical inventory | native quality, topology and memory validation |
| CORE PERF Angelo | ANG01 boolean reference, ANG02 upload batching, ANG03 remesh telemetry recovered | native integration and measurements |
| XPERF/EXTREME | regional provider architecture and historical prototypes | no production-scale certification; reuse existing core |
| Blender 5.4 | preservation scope and historical inventory | upstream pin, donor freeze, dependency map, incremental port |
## Historical reported evidence (not newly verified in this checkpoint)
BC2 L5 DEFAULT R1 24/24 bitwise, operator 7.796s; OFF_V06 R1 24/24, 34.000s (internal comparison, not upstream). L6 OFF R1 0/24 bitwise but pass reported, 167 changed components / 1,035,657,288; OFF_V06 R3 24/24, 121.126s. Need exact reports, matching workloads and acceptance criteria. SYMFINAL01 native build reported pass, VALID02 23/23, OPMATRIX 151/214; not full matrix pass. SUB-CORR01 High evaluated, Axis candidate published, Low and atomic rebase/Undo pending at historical checkpoint. Later developments must be reconciled.
## Resume order
1. Recover BC2 exact report paths and PR29 current head/default initialization; distinguish admitted vs enabled vs tested.
2. Finish standard Sculpt and sparse call-site gaps; recover ANG01 native patch.
3. Map subdivision, Commit/Global Frame, evaluator and Undo current branches; reconcile latest native results.
4. Consolidate master chapters, preservation contract and port dependency order.
5. Keep physical/deformation brushes in historical research inventory, exclude from initial 5.4 port. Include production Draw Transport, animation, symmetry, guided remesh, ordinary Sculpt and CORE PERF.
No functional source changes or new native tests in audit branch. No percentage of product completion inferred. 8 GiB suitability and upstream speedups unqualified. Update this checkpoint after each major evidence reconciliation.

## Evidence reconciliation — 2026-12-19
Directly retrieved root BC2_FINAL_BUILD_FREEZE_DECISION_20261217.md at 5aa5cce3ce28bbfd5e91e6c5f3956fc4cd9ded22. User-approved freeze, 34/36 runs at that checkpoint, not final certification. Preserve all 17 BLENDER_SCULPT_SUBDIVIDE_ flags: PARALLEL_V01, ZERO_V01, MOVE_SCRATCH_V02, COARSE_REUSE_V02, TOPOLOGY_V03, REGIONAL_V03, BASE_PHASE_V03, MASK_SCRATCH_V04, PREPARE_PARALLEL_V04, COMBINED_V05, GRID_OWNER_V06, LAST_WRITER_V07, DETAIL_CACHE_V08, ORIGINAL_XYZ_V08, DIRECT_TANGENT_V09, ZERO_SCAN_V10, SUPPORT_SCRATCH_V10. L4/L5 median 4.45x/4.37x internal OFF; L6 DEFAULT R1/R2 29.033/27.577s; OFF_V06 R1/R2/R3 121.207/398.714/121.126s, 72/72 bitwise, 6,213,943,728 scalar components. DEFAULT_NO_V06 median 40.162s. Timing anomalies retained, cause unverified. Remaining historical gates E01 completion, E02 persistence, E03 HR Mask/Hidden, F01 interactive Undo, RNA01 four startup errors, clean build. Reconcile later results before marking gates complete.
Live branch heads queried via GitHub: stable/stable01-next 61f75664c6f5a0e493cdeabbb27dc3dc2771c34d; fix/undo-meta01-a08-candidate b047856ba911d9fdad8fdf7db2d8df8efc969d0a (weight stable reference test changed); experiment/r08-global-frame-v01 4b14326f83868e89e45b1e94833777fc27ffc470 (sculpt_undo.cc changed). Head identity verified, not native test or integration status. Next inspect exact diffs and latest PR29 release defaults. No functional edits or new tests.

## Consolidated checkpoint — 2026-12-19, after 04C04
New evidence documents (commit prefixes): 07A_BC2_PR29_RECONCILIATION ea233125632b; 07B_LATEST_BRANCH_RECONCILIATION 89548a301e4c; 07C_ABS01_VALIDATION db77dc235ada; 04C01_LAYER_CACHE_GLOBAL_COMPOSE 122b8484c7f4; 04C02_GLOBAL_FRAME_NATIVE 801808ee3f56; 04C03_SUBDIVISION_V01_V05 b9beccec6abe5; 04C04_SUBDIVISION_V06_V10 6c60d134a5ad.
Superseding correction: VALID02 23/23 executed, 23/23 hard invariants, 0/23 numeric acceptance; earlier shorthand PASS is incorrect. PR29 open diagnostic coordinator, 71 configurations/225 planned, 195 historical screening attempts not passes; TEST10A 13/13 source/binary strings not runtime activation. Seven startup setdefault flags recovered; installed runtime unverified. ABS01 f999dfee3775 workflow requires 28 native tests, actual D7–D9 archives unavailable; no inferred outcomes. R08 4b14326f8386 Undo allocation accounting improved; Global Frame V01/V02 diagnostic only, shared 8 MiB nominal allowance. Stable Reference tests recovered, execution and authoritative integration pending.
CPU recovery: Hot Delta Cache XYZ 12 bytes/occupied sample, multi LRU opt-in, grid-major compose and conditional skip. All ten subdivision generations and 17 admitted flags mapped at 28ef5e143fea at first-pass native level. V01 bounded lanes; V02 move scratch/coarse evaluator; V03 topology/regional/base; V04 mask scratch/prepare; V05 combined; V06 grid ownership; V07 last writer; V08 detail/XYZ cache 384+128 MiB; V09 direct tangent; V10 zero scan/support scratch 32 MiB disabled when both V08 caches requested. Bounds not total RSS. BC2 historical L4/L5 4.45x/4.37x internal OFF, not upstream. No current release qualification.
Next: consolidate 04_CPU_PERFORMANCE with dependency matrix and source anchors; then 05_MEMORY_GPU, 06_CORRECTNESS_UNDO, 07_VALIDATION_BENCHMARKS, 08_BRANCH_COMMIT_MAP, 09_OPEN_ISSUES. Preserve sparse shared architecture as P0; distinguish native components from unified physical storage not proven. Port 5.4 donor/target pin and compatibility audit still pending. No source edits, merge, flag promotion or new native tests in audit. No product completion percentage inferred.
