# BSE optimization registry — PERF-RECOVERY01

Date: 2026-12-18. Frozen binary source: `f2aecc1a7e2fafed6c26c957d97b8e5ff504eeb7` (BUILD08).
This is an incremental comparison ledger, not a runtime certification. No C++ changes authorized by this audit.

## A — Git ancestry (verified using GitHub compare)
| Historical ref | Area | Ahead | Behind |
|---|---|---:|---:|
| af4f61e5099e | Q07E4 | 1007 | 0 |
| 69e26b667c31 | other-layer preservation | 959 | 0 |
| 1cb1871c1e38 | TABLE01 | 870 | 0 |
| 1cb4736a | V09 direct tangent | 211 | 0 |
| 8accbfab7afd | PERF06 convergence | 204 | 0 |
| 61f75664c6f5 | STABLE01 RC2 | 1043 | 0 |
| 3723132a7eff | SYMFINAL01 | 297 | 0 |

Ancestry does not prove implementation survival. Compare file lists are capped at 300.

## B — Subdivision policy (source verified)
Source: [flag policy](../../source/blender/blenkernel/intern/multires_subdivide_flag_policy.hh).
All names below have prefix BLENDER_SCULPT_SUBDIVIDE_. Absent environment value enables these 17 names; an explicit value enables only if exactly "1". Other names default off.
| Flag | Default | Implementation inspected |
|---|---|---|
| PARALLEL_V01 | ON | pending |
| ZERO_V01 | ON | pending |
| MOVE_SCRATCH_V02 | ON | pending |
| COARSE_REUSE_V02 | ON | partial |
| TOPOLOGY_V03 | ON | yes |
| REGIONAL_V03 | ON | yes |
| BASE_PHASE_V03 | ON | yes |
| MASK_SCRATCH_V04 | ON | pending |
| PREPARE_PARALLEL_V04 | ON | pending |
| COMBINED_V05 | ON | yes |
| GRID_OWNER_V06 | ON | yes |
| LAST_WRITER_V07 | ON | yes |
| DETAIL_CACHE_V08 | ON | yes |
| ORIGINAL_XYZ_V08 | ON | yes |
| DIRECT_TANGENT_V09 | ON | yes |
| ZERO_SCAN_V10 | ON | pending |
| SUPPORT_SCRATCH_V10 | ON | yes |

Evidence at frozen revision: multires_reshape_smooth.cc blob 46cb1f60494fad81b3bfe41a5c31c9dfaca2c3ac; multires_reshape_util.cc blob 2ecc2a7cdd99b52e1ab9819a5f531ca9c6b32bb9; multires_subdivide_last_writer_v07.hh blob 8a08128476f126785b6a8eb24fb5d0a2c1845d8a.

| Finding | Evidence | Comparison required |
|---|---|---|
| B01 | smooth.cc 1890–1903: V10 support scratch excluded when XYZ and detail requested together | V08 pair vs V10 scratch; memory and timing |
| B02 | smooth.cc 320–337: V03 base cache excludes combined V05 | compare alternative cache routes |
| B03 | util.cc 1066–1100: V09 requires detached, nonregional, single-level, valid grids | regional vs full; do not assume both run simultaneously |
| B04 | smooth.cc 697–795: V07 requires V06, single-level, bounded side and mask-safe route | unique/fallback grids and emitted visits |

## C — OpenSubdiv (partial source audit)
- smooth.cc 285–377: topology lease and detail cache; detail admission <=384 MiB.
- smooth.cc 1387–1488: original XYZ cache, 128 MiB budget.
- smooth.cc 1957–1968, 2058–2067, 2099–2105: topology hit skips geometry/evaluator construction.
- subdiv_eval.cc 88–92: evaluator creation receives request_prepared_cpu_assets_s02. Producer, default and actual reuse remain unverified.
- Open questions: cache lifetime, identity invalidation, Undo/Redo, CCG/PBVH rebuild, multilayer hits and high-resolution budget exclusions.

## J — Sculpt runtime flags (partial)
Verified in multires.cc and multires_sculpt_layers.cc at frozen revision.
Default ON: BLENDER_SCULPT_LOCAL_COMMIT, BLENDER_SCULPT_LAYER_SUPPORT_CACHE, BLENDER_SCULPT_PARALLEL_PUBLISH, BLENDER_SCULPT_COMPACT_COMMIT_STAGING, BLENDER_SCULPT_VISIBLE_DIRECT_DELTA, BLENDER_SCULPT_WEIGHT_HOT_DELTA_CACHE, BLENDER_SCULPT_EXACT_GRID_JOURNAL, BLENDER_SCULPT_EXACT_SAMPLE_JOURNAL.
Opt-in: BLENDER_SCULPT_FAST_TANGENT_SOLVE, BLENDER_SCULPT_COMMIT_FRAME_CACHE, BLENDER_SCULPT_COMMIT_PROGRESSIVE_CACHE, BLENDER_SCULPT_COMMIT_WORK_PARALLEL, BLENDER_SCULPT_WEIGHT_MULTI_CACHE, BLENDER_SCULPT_POLYPAINT_LAZY_MASTER, BLENDER_MULTIRES_FACESETS_DRAW_V01.
Conditional: BLENDER_SCULPT_LAYER_READONLY_WEIGHT; frame batch build depends on frame cache and fast tangent. Exact batch default still to inspect.
Do not enable fault injection or shadow/diagnostic flags indiscriminately.

## Comparison protocol
For each optimization record historical commit, current source symbol/blob, default, dependencies, admission/refusal, native route evidence, numerical equivalence, kernel timing, memory, and verdict. Distinguish missing, overwritten, disabled, ineligible, redundant, and verified active. Compare identical input and binary with isolated flags; record actual route counters, not merely environment values. Preserve original blend hash. No release promotion based on source presence alone.

## Pending
D sparse storage and retained pages; E PBVH/CCG; F Angelo CORE PERF; G Undo compression; H Shape Keys/Draw Transport; I Mask/Face Sets/Polypaint; J remaining flags; K selective recovery only after evidence; M runtime qualification.
PERF-AB01 report must be independently re-read before recording numerical results. No native test was run as part of this source audit.

## D — Sparse storage and retained pages (2026-12-18)
Frozen multires.cc blob dc71219ca9821f975de612f690862189d2edcc0c.
| ID | Mechanism | Evidence | Status |
|---|---|---|---|
| D01 | Compact staging | 3320–3355: exact journal, top-level only, no dense hot grids, savings >=12.5% | default ON, conditional |
| D02 | Sparse dirty-grid publication | 3628–3700: selected destinations, replacement budget and alias checks | present, runtime pending |
| D03 | Implicit zero preservation | 18735–18765, 19219–19243: BLENDER_MULTIRES_LAYER_KEEP_IMPLICIT_ZERO_PERF06 defaults to ordinary_sparse; preserves null pages | conditional default |
| D04 | Exact page retention | 18749–18759, 18816–18829, 19219–19249: BLENDER_SCULPT_COMMIT_RETAIN_EXACT_PAGES default ON within strict ordinary geometry-only admission; exact memcmp | present, runtime pending |
| D05 | Retained evaluator assets PERF06 | 4733, 11018, 18339: BLENDER_MULTIRES_LAYER_RETAINED_ASSETS_PERF06 exact 1 | opt-in |
| D06 | Sparse factor RC2C | 4867: BLENDER_MULTIRES_LAYER_SPARSE_RC2C exact 1 | opt-in, authority unverified |
| D07 | Shared raw preview PERF06 | 11132: BLENDER_MULTIRES_LAYER_SHARED_RAW_PERF06 exact 1 | opt-in, authority unverified |

D03/D04 ordinary_sparse excludes diagnostic/repair routes, lower levels, dirty masks/hidden, live displacement, correction stages and external MDISPS. D04 further requires original single-user local mesh, main thread, no active stroke/filter/expand cache, no shape key, single modifier, no sculpt base mesh or shrinkwrap. Exact page retention avoids pointer replacement but still performs full candidate extraction and exact comparison; master generations, evaluator invalidation and full sync deliberately unchanged. It is not proof of sparse computation. D02 staged publication checks allocation extents and disjointness; do not remove safety checks for speed. Native counters: PERF06_KEEP_IMPLICIT_ZERO and STABLE01_RETAIN_EXACT_PAGES (route, retained grids, bytes). Compare local commit vs global candidate, correction stage vs ordinary layer, top vs lower level, and full sync cost. No missing implementation established in this subset; historical PERF03 L5–L7 storage coverage remains open. No native test executed.

## E — PBVH / CCG / journal audit (partial)
Frozen blobs: pbvh.cc 2c7105c2d1e8543bb927c08eba6096d532378031; subdiv_ccg.cc da834222a008d6b60e0883e1961183d36a014b05.
| ID | Mechanism | Evidence | Status |
|---|---|---|---|
| E01 | XPERF word clear | multires.cc 1817–1845, BLENDER_MULTIRES_XPERF_WORD_CLEAR | default ON, clean coords and exact extent required |
| E02 | Journal replay | multires.cc 1680, BLENDER_MULTIRES_XPERF_JOURNAL_REPLAY | exact 1, opt-in, route authority pending |
| E03 | Normal-only refresh | pbvh.cc 1790–1845, BLENDER_SCULPT_REDO_NORMALS_ONLY_B5 | exact 1, opt-in |
| E04 | Regional native derivatives | subdiv_ccg.cc 1945–1956, BLENDER_MULTIRES_CCG_REGIONAL_NATIVE_DERIVATIVES_PERF06 | exact 1, opt-in |
| E05 | Regional tiled evaluation | subdiv_ccg.cc 1947–1956, BLENDER_MULTIRES_CCG_REGIONAL_TILED_PERF06 | exact 1, opt-in, requires can_batch_displaced |
| E06 | Reused stitch adjacency | subdiv_ccg.cc 2105–2117, 4370–4425, BLENDER_SHAPEKEY_REUSE_ADJACENCY | default ON, regional path |
| E07 | Adaptive normals | multires.cc 10823, BLENDER_MULTIRES_XPERF_ADAPTIVE_NORMALS | exact 1, opt-in, authority pending |

E03 is restricted to clean published top-level layer views with single modifier, valid CCG/PBVH, no active brush/filter/expand, no deformation or shape key, no pending channel edits or mutation transaction. Legacy route remains otherwise. PBVH normal update avoids averaging clean Mask while idle and records seam writes without clearing geometry/Mask journals. E06 computes and sorts affected adjacency once for position stitching and normal averaging, not persistent across calls. E05 fallback is face batching with auto tuning. E08: multires.cc 19772–19790 force rebuild validates witness, flushes, then retires derived view; this is a correctness boundary, not evidence of redundant rebuild by itself. Trace REDO_B5_CHANNELS, XPERF_WORD_CLEAR, PERF06_REGIONAL_EVAL and native rebuild counts; compare coordinates, normals, mask and bounds before timing. No native run; historical PERF06 G–K PBVH allocation/copy audit still pending. No C++ changes.

## F — Angelo CORE PERF genealogy
All three experimental heads diverge from frozen BUILD08; merge base 1c2b000a9bc1e97df2e9eff6d221f5bfe0ed883d, BUILD08 ahead 2776 in each comparison.
| Branch | Head | Behind |
|---|---|---:|
| experiment/core-perf-ang01a | fe40d8dd0a1d23ec5ee9da1471da0a58e81d1b7c | 266 |
| experiment/core-perf-ang02 | 36c61f632a76a4eff5e07aaf863a5a33263bd400 | 271 |
| experiment/core-perf-ang03 | 4059030c80381b690ee74d0d475645e29faace43 | 275 |

ANG01A parent-count boolean reference; ANG02 bounded loose geometry GPU uploads (positions a6cf5227a744c2730cd36a73759474002c8cf060, normals 4343311b03029c89b27890bab82bcad298b0260f, paint flags 3961fe92c8f973a7e0865761cc0874eb5c1cc214, edge factors ca7a950e56d0ecca8abfb4bed0615ff0ae878c57); ANG03 voxel memory estimation and native telemetry (50ae462d9ad27412ad2c054ed68f3688dceba8b2, a0022c6ffdf359bcd9c1a4703b3d4e3d288a331c, fa69e3c81df75cd54f10e8aa9d42b020234e2091, 942ef4c8510512e3002d4f08546829bb89c9dec6).
Historical evidence: ANG02 branch head audit reports 1000 synthetic fixtures, modeled calls 2130941 vs 1372, scratch <=65532 bytes; not measured GPU speedup. ANG03 head audit reports detached sanitizer tests, not native Blender qualification. Branch divergence does not prove individual patches absent. Compare exact implementation commits and current symbols before selective port. These branches derive from 5.4 preparation; no wholesale merge into frozen STABLE02. Preserve provenance and SPDX. No native run or C++ change.

### F2 — ANG02 exact patch comparison
Fetched four original implementation diffs and corresponding frozen BUILD08 files. All four inspected loose geometry paths retain scalar GPU_vertbuf_update_sub calls, without extract_mesh_vbo_update batch call:
- extract_mesh_vbo_pos.cc lines 114/122: original per-segment/vertex uploads; ANG02 adds bounded contiguous float3 batches preserving duplicated endpoints.
- extract_mesh_vbo_lnor.cc line 306: scalar zero float3 normal; ANG02 fills bounded ranges.
- extract_mesh_vbo_paint_overlay_flag.cc line 126: scalar zero int; ANG02 fills bounded ranges.
- extract_mesh_vbo_edge_fac.cc line 207: per-edge pair; ANG02 fills bounded float ranges with 1.0.
Classification: ANG02 specific batch paths absent in BUILD08 inspected extractors, experimental separate migration branch, not a proven regression or lost production optimization. Keep deferred to 5.4 selective port; native GPU parity and timing pending. No C++ change. ANG01A/ANG03 exact comparisons remain pending.

## G — Undo compression and bounded staging
Frozen sculpt_undo.cc blob 3ab2e31c51231a4c9dc1c9557bef601758e17e5a; undo_system.cc blob 7e8ecef0c0dc8a1321986cfd6610c5333f72d6c0.
| ID | Mechanism | Evidence | Status |
|---|---|---|---|
| G01 | Transpose/delta + ZSTD level 3 | 565–611 | default |
| G02 | Raw exact fallback on error or no retained-byte gain | 596–609 | default |
| G03 | Empty payload bypass | 575–580, 1044–1049 | default |
| G04 | Compression up to 8 lanes | 942–964, 1028–1031 | bounded by node count and estimated scratch |
| G05 | Bounded parallel Undo staging | 1285–1310, 1543–1570 | serial below 512 KiB or explicit override |
| G06 | Native fallback ownership | 1053–1089, 1568 onward | complete node released only after all payloads owned; partial encoded duplicates discarded; raw incoming span reused |
| G07 | Deferred redo retirement | undo_system.cc 519–549, 627–636, 706–720 | preserved until successful candidate publication |

Controls: BLENDER_SCULPT_UNDO_FORCE_RAW_V01=1 bypasses compression; BLENDER_SCULPT_UNDO_STAGE_SERIAL=1 forces serial staging, not serial compression. Both default off. Scratch estimate 128 MiB is not a hard process-memory cap: at least one lane even if largest node exceeds budget; retained payloads, allocator capacity and ZSTD workspace excluded from staging estimate. Raw selection after compression saves retained bytes, not attempted compression time. Compare default/raw and default/serial separately with real stroke and layer payloads, exact Undo/Redo, memory and timings; trace UNDO_COMPRESSION_ADMISSION and UNDO_COMPRESSION_RECOVERY. No missing mechanism identified in inspected subset. Historical patch equivalence and native performance remain pending. No C++ changes.

## H — Shape Key local update (partial; Draw Transport pending)
Frozen multires_sculpt_layers.cc blob 13aad424971e26201f08f3da09caa1cfdf9d0a7a.
| ID | Mechanism | Evidence | Status |
|---|---|---|---|
| H01 | Local shape update | 6753–6799 | conditional: relative nonbasis key, clean CCG, grids PBVH, single-user mesh, no active stroke/filter/expand, no external MDISPS |
| H02 | Topology-aware support | 6860–6905 | default auto; DIRTY_SUPPORT=1 forces one ring, =2 two rings |
| H03 | Local coverage limit | 6940–6978 | LOCAL_MAX_PERCENT defaults 100, valid numeric override clamped 1–100 |
| H04 | PBVH inverse index | 7037–7100 | default ON |
| H05 | PBVH index cross-check | 7070–7100 | default ON; full node scan still performed on indexed route |
| H06 | Prepared spare evaluator | 7160–7214 | default ON; Subdiv-owned CPU evaluator, previous evaluator retained on success, restored on failure |
| H07 | Displacement binding reuse | 7215–7235 | opt-in first character 1 plus binding match |

All H flags above use BLENDER_SHAPEKEY_ prefix. H05 disabling VERIFY is explicitly benchmark-only, not production admission proof. H06 reuploads numeric coarse positions/UV/vertex data; reuse is not numeric continuity. H07 fallback attaches and initializes displacement evaluator; scoped cleanup restores previous on failure. Native traces SHAPEKEY_SUPPORT_LIMIT, SHAPEKEY_PBVH_INDEX, SHAPEKEY_DISPLACEMENT. Compare small/large support, regular/pole topology, repeated key changes, fallback and exact geometry. Draw Transport search on default branch returned no results; not evidence of absence on frozen revision. Exact source location and historical comparison pending. No native run or C++ change.

### H2 — Draw Transport located and inspected
Frozen source source/blender/editors/sculpt_paint/mesh/sculpt_draw_transport_v01.hh blob 1684dfe31a99858c569e8091d46113ce13569c3b (1168 lines); sculpt.cc 7270–7290, 8980–8987, 9219–9326; sculpt_ops.cc 5970/6046 registration.
Feature opt-in BLENDER_SCULPT_DRAW_TRANSPORT_V01 exact 1 plus brush/operator request and preflight. Within feature, region reuse, source cull, coherence and parallel execution default ON (header 288–300); respective BLENDER_SCULPT_DRAW_TRANSPORT_NO_REGION_REUSE, NO_SOURCE_CULL, NO_COHERENCE, SERIAL first character 1 disables. REFERENCE and PROFILE first character 1 enable reference/profiling.
Header 968–1098: parallel region capture, retained nearest seeds for overlapping grids, mapping reuse requires cached mapping, reused region, same angle and footprint scale; parallel mapping blocks of 1024 samples and grid writes. Header 1120–1150 validates object/data identity and session UID, stroke cache, PBVH identity/partition generation, CCG identity/layout or Mesh backend layout. sculpt.cc modal confirmation/adjustment checks binding; failed move/capture cancels; bad_alloc and length_error caught. No proof of exact cancellation restoration or native timing in this audit. Compare reference, serial, individual reuse/cull/coherence overrides, move/rotate/scale/strength and cancel/confirm with exact geometry and Undo. Earlier search gap resolved. No C++ change.

## I — Mask, Face Sets and Polypaint (partial)
Frozen multires_sculpt_layers.cc 13aad424971e26201f08f3da09caa1cfdf9d0a7a.
I01 Face Sets empty footprint bypass, uniform full-grid storage, inverse owner rectangles for partial lower-level writes: faceset_paint_grid 2190–2250. Present in point writer (storage_version==0); avoids dense materialization for empty/uniform full selection. I02 BLENDER_MULTIRES_FACESETS_DRAW_V01 exact 1 (2056), feature opt-in. I03 BLENDER_MULTIRES_FACESETS_QUAD_WRITE_SHADOW_V18 exact 1 (2115–2186), shadow comparison only; point writer calls shadow before uniform/partial update. Storage census 3298 onward recognizes point/cell layouts, not proof of native cell writer authority. I04 BLENDER_SCULPT_POLYPAINT_LAZY_MASTER exact 1 (1517–1520), staged master validates old extents and finite colors, owns new buffers until Undo boundary (1522–1575). I05 BLENDER_SCULPT_POLYPAINT_MULTI_ATTRIBUTE exact 1 sculpt_ops.cc 1985, operator admission. I06 BLENDER_MULTIRES_TEXTURE_MASK_COMMIT_R12 exact 1 multires.cc 3295/18674, live displacement trial with lower-level/dirty Mask/shrinkwrap exclusions. I07 MASK_WRITER_T12 audit, MASK_PREFLIGHT_FAULT_T12 fault injection (19496/19516), MASK_INPUT_TRACE_AUDIT17 diagnostic (19587), MASK_OWNER_SYNC_AUDIT17 fixture gated (19615): do not promote as performance flags. I08 FACESETS_VISIBILITY_V02 legacy exact visibility opt-in, excludes RC2 route, top level only (17906). Historical V18-FIX02 performance regression not yet reproduced or mapped to exact commit. Native Mask/Face Sets/Polypaint timings and authoritative writers remain pending; no C++ change.

## J — Flag admission and isolated performance profiles
Frozen multires.cc: 1680 JOURNAL_REPLAY exact 1; 1817 WORD_CLEAR default on only unset or exact 1; 2885/18292 STAGED_PUBLISH_PERF02 exact 1 with top-level and ownership/idle scope; 9272 PUBLISH_SMALL_GRIDS exact 1; 10410 LOCAL_SEAM_PERF06 exact 1; 10823 ADAPTIVE_NORMALS exact 1. Authority of latter candidates must be traced before production use.
11305 REGION_CACHE_T1533C requires indexed+owner+view; 11655 REGION_EXPANSION_T1533 requires supported seam producer; 11739 SHARING exact 1 and NUMERIC accepts 1 or 2; 11967 PREFLIGHT audit; 12185 REGION_WRITER_T1534 accepts VERIFY/ROLLBACK/BENCH, not 1. Keep isolated from ordinary performance profile. CANONICAL_INTERIOR/FULL_ORACLE at 10970/11087 are comparison candidates, not assumed production writers.
RC2 15235–15275: REGIONAL_INTERIM_WITNESS requires SHARED_HIGH and LEAN_READER both exact 1 plus patch admission. LIVE_PUBLISH 16878 explicitly gates publication and rejects nested target; ORIGINAL_REHEARSAL 16894 and CHANNELS 17473 background fixture gates. Do not mix with generic launch profile.
Proposed AB02: P0 clean defaults; P1 previous CORE PERF controls; P2 isolated journal replay; P3 isolated normal-only refresh; P4 regional derivatives/tiled factorial; P5 isolated displacement binding reuse; P6 subdivision default vs individual disable (V03/V05 and V08/V10 exclusions); P7 Undo raw/serial factorial. P8 feature-specific Face Sets/Polypaint/Draw Transport separate. RC2, regional writer, staged publish, shadow/oracle/fault and index verification disable remain separate qualification campaigns. MAX PERF is not yet a certified configuration. Require route evidence and exact geometry/channel/Undo/persistence parity before timing or combining. No C++ changes or native tests.

## K1 — Historical recovery: Q07E4 and RC2 witness
Historical af4f61e5099e diff confirms detached reference-only sparse PTEX binding, not ordinary live authority. Frozen subdiv_eval.cc 430–490 retains and extends it: lower_bound on PTEX ranges, per-layer reader census only for matching face, lower_bound on slot, skip zero Low components, double accumulation of float response and float Low. Optional compensated shadow. Do not describe Low storage as F64: verified arithmetic accumulator is double, operands shown are float. Live binding admission and High/Low precision variants remain to trace.
Historical 1cb1871c1e38 diff actually implements RC2 regional interim witness (not sufficient evidence for separate TABLE01 sample-table claim). Frozen multires.cc 15274–15320 and 15432–15435 retain shared+lean gate, sorted unique bounded raw slots, full donor capture and final-full receipt. F2d additionally reuses scratch capacity across private reverse/reinstall, clears values and recaptures every point. Historical checkpoint reports 99.52% High reuse in D lane but D median 277.9941 ms vs C 274.27975 ms; not peak RAM or production speedup. No missing mechanism in these inspected paths. TABLE01 exact sample table, PERF03 and PERF06 G–K/F10/F11 still pending. No C++ change or runtime test.

### K2–K3 — Sparse ownership and PBVH admission mismatch
Frozen multires_sculpt_layers.cc 2541/2585 null payload valid; 3980 ownership transfer via one-to-one remap without high payload copy; multires.cc 3628 dirty-only allocation; 10260–10305 F08 reuses exclusively owned diagnostic coordinate/normal buffers, still copies values, no live scratch. PERF03 observation 1387–1467 diagnostic only.
PBVH producer pbvh.cc 700–724 builds inverse only when env BLENDER_SHAPEKEY_PBVH_INDEX starts with 1; rejects duplicate/missing/out-of-range ownership, catches bad_alloc. Consumer multires_sculpt_layers.cc 7034–7091 reads existing span, defaults enabled but requires nonempty exact extent; no lazy construction in inspected consumer gate. Thus unset flag does not enable this producer; default consumer falls back if no index exists. pbvh.cc 932 clears index on topology notification. Other producers and partition invalidation census pending. Benchmark unset vs explicit 1 with verification retained; do not promote default before native parity. S300 face bounds reuse 552–689 default unset or exact 1, metadata budget 16 MiB, all faces valid, parallel leaf reduction, fallback full grid scan; verification independently recomputes bounds. Seam footprint 1645 rejects position/mask overflow and invalid layout, full fallback trace 1760. F10/F11 historical exact patches still unidentified. No C++ changes, no native tests.

### K6-A — OpenSubdiv S02 actual backend
Located via frozen intern/opensubdiv/CMakeLists.txt. evaluator_impl.cc 496–518 immutable Far assets: vertex/varying/face-varying stencils, PatchTable and PatchMap; weak refiner entry, evaluator shared ownership. 649–670 CPU only, env exact 1 overrides descriptor request (unset follows request); reuse requires already refined, same refiner, level, adaptive mode, refined level count and face-varying channel count. Trace OPENSUBDIV_S02_ASSETS REUSE on explicit enable. 816–840 optional retention, bad_alloc falls back to completed evaluator. eval_output.h 397–441 backend buffers and converted tables separately owned, constructor RAII and destructor cleanup; Far reuse does not imply numeric buffer reuse. Native hit rate, descriptor request callers, refiner invalidation and retention budget still pending. Historical commit search PERF06/F10/F11/TABLE01 returned empty, not proof of absence. K4 solver regional traces remain diagnostic/conditional, S08 and corrected batch shadow. No C++ changes or native tests.

### K6-B — CCG construction, normal scratch and batch admission
Frozen subdiv_ccg.cc 2305–2385 owns copies of coarse face offsets and corner-to-face map, derives grids from total corners, refuses mismatched layout before allocation. S08 limit cache requires explicit LIMIT_CACHE_S08 and CCG_TOPOLOGY_CACHE_S02 plus batch flag, CPU prepared assets, displacement evaluator, side 5–129 power-of-two intervals, no RC2 residual/shadow lanes; reuse additionally exact cage/corners/offsets and prepared identity, prior side 3–33, shared topology. Rejected prior released before destination allocation; 8 MiB budget constant. 2894–2945 normal scratch two rows instead of square, default operational Sculpt CCG, side>=3; adaptive grain defaults operational, per-worker scratch <=16 MiB / threads; estimates regional grids from average corners without enumerating mask. 1607–1648 full batch explicit exact 1 flags, tiled precedence over face forced over auto; evaluator/layout checks, 1 MiB per-worker /16 MiB target, oversized face scalar fallback. Separate from regional PERF06 flags. Historical F10 exact patch not identified; observed count estimate not proof of equivalence. Native parity and actual hit rates pending. No C++ changes.

### K6-C/D — PBVH journals and sparse layer lifecycle
pbvh.cc 623–650 shared primitive array with node spans, parallel counts and assignment; 827–850 sparse append journals, copy/sort/unique on consumption, three independent position-related journals. Potential repeated allocation/sort cost, not proven regression. 925–932 F12-C partition generation and inverse retirement.
multires_sculpt_layers.cc 350–393 legacy compaction exact opt-in BLENDER_SCULPT_LAYER_LEGACY_COMPACT, excludes correction stages, checks allocation extent and scans once per descriptor identity/level; numerical zero comparison also accepts negative zero, unlike exact-page retention; do not enable as bitwise-equivalent without qualification. 2620–2665 resampling one grid at a time, absent displacement/hidden preserved independently, uninitialized output fully assigned; no recoverable failure exits after mutation starts. 5205–5265 merge prevalidates finite contributions, reuses contributor vector, materializes only nonzero output, releases zero destination pages; two passes intentional validation/publication boundary. 6632–6675 dense descriptor directory, lazy zeroed payload allocation per grid, optional hot delta cache invalidation. Actual cache budget, detached subdivision route and native L5–L7 memory still pending. No C++ changes.

### K6-E — Regional witness and solver rejection boundary
Frozen multires.cc 15235–15295 retained CPU donor with fresh fallback; regional interim requires BSE_RC2_REGIONAL_INTERIM_WITNESS=1 plus SHARED_HIGH=1 and LEAN_READER=1, ready patch and sorted unique bounded nonempty proper subset of raw slots. Full donor capture retained, scratch capacity reused but values recaptured. 15320–15380 two forward interim checks regional only; reverse checks reader identities; mandatory full post-retirement numeric witness and reader retirement. For N total samples and R regional slots, successful witness evaluation count is 2N+2R versus 4N, excluding other evaluator work. 15410–15465 trace WITNESS_COST reports capture/interim/retired separately and final_full_exact=1; invalidates regional observations. 5510–5565 regional trial prefilter only rejects after verified parity; accepted candidates still full rebuild and all-slot assessment, outside affected slots exact check; mismatch disables prefilter. Do not equate this with TABLE01 historical 93636 -> 400–1120 claim: exact TABLE01 patch still unidentified. No production authority or native speedup inferred. No C++ changes.

### K6-F — Configuration lookup and adaptive cache budget
Frozen lexical getenv call-site lines: multires.cc 141, multires_sculpt_layers.cc 19, subdiv_eval.cc 1; counts are not runtime frequencies. multires.cc 1680 journal replay and 1887 local commit static policy; 2379 multi-cache flag and 2388 multi-cache budget static first-use. Fast tangent 1919 called at 2847, frame cache 2201 called at 3057, trace 1900 called at 2846/17980/18283/18527: no per-sample lookup established. Hot delta 2438 called at 2525/2545. Budget 2210–2267 explicit MB 0–32768, invalid returns -1; default physical/50 clamped 128–1024 MiB or 256 MiB unknown. Adaptive available-memory tiers <2GiB zero, <4GiB 64MiB, <8GiB 128MiB, <16GiB 256MiB, else base; mutex-protected hysteresis, immediate downward adjustment and growth headroom. Do not freeze dynamic memory pressure into static config. Calls at 2522/3090/3095 and static multi-cache initial budget 2389; candidate snapshot per operation and avoid duplicate telemetry query, qualify lifetime semantics first. multires_sculpt_layers.cc 7070 documents BLI_getenv static buffer reuse on MSVC; consume/copy immediately. Historical F11 patch not identified. No measured getenv bottleneck, no C++ change.

## K7 — Consolidated recovery matrix (BUILD08 frozen)
Classification is source evidence, not native certification.
| Family | Default / admission | Disposition |
|---|---|---|
| Local commit, exact journals, compact staging, parallel publish | default conditional | baseline preserve |
| Sparse High, implicit zero, exact-page retention | default conditional | baseline preserve |
| Undo compression, raw fallback, bounded lanes | default | baseline preserve; raw/serial factorial |
| Subdivision V01–V10 (17 flags) | default requested | isolate exclusions V03/V05, V09/regional, V10/V08 |
| PBVH S300 bounds, sparse journals | default conditional | preserve; profile journal consumption |
| Shape Key prepared evaluator, adjacency | default conditional | preserve |
| Shape Key inverse index | producer opt-in, consumer default | REC01 priority; verify partition lifetime |
| Fast tangent, frame/progressive/batched cache, parallel commit | opt-in | isolated CORE PERF qualification |
| CCG full/auto/tiled batch | opt-in, mutually prioritized | independent lanes |
| OpenSubdiv S02, topology/limit cache | descriptor/opt-in dependencies | measure hits and memory |
| Regional derivatives/tiled, journal replay, normal-only refresh | opt-in | isolated native parity |
| Weight multi-cache | opt-in, static initial budget | memory-pressure qualification |
| Draw Transport | feature opt-in; internal optimizations default | feature-specific tests |
| Face Sets/Polypaint | feature-specific admission | separate native tests |
| RC2 shared High/lean/regional witness, solver prefilter | conditional diagnostic/rehearsal | separate qualification, not production profile |
| Legacy zero compaction | opt-in, signed zero caveat | separate correctness |
| ANG02/ANG03 | experimental divergent branches | defer selective 5.4 port |
Priority recovery candidates: inverse-index producer/consumer mismatch; subdivision gate exclusions; cache hit-rate and adaptive budget; repeated PBVH journal consumption. None yet proven native regressions. Historical F10/F11/TABLE01 exact patches remain unresolved. Do not remove independent full verification or promote experimental flags on source evidence alone.
AB02 design: clean default control; CORE PERF isolated then combined; CCG scalar/face/tiled/auto and topology/limit cache dependency lanes; index unset/1 with verification retained; subdivision individual exclusions; Undo raw/serial factorial. Each uses fresh process, identical input hash, fixed binary, route admission evidence, numerical/metadata parity and wall time/peak RAM. Feature-specific and RC2 diagnostic campaigns separate. No all-flags-on profile certified. No C++ changes.

## M — PERF-AB02 implementation checkpoint
Frozen binary source f2aecc1a7e2fafed6c26c957d97b8e5ff504eeb7. Matrix 30 profiles at 075db3db82f17e71867b8ea8c6590659ad636f59; fixture at 3d3905dca62179f8884b1dcce23d55f557460cc1. Implemented observation lanes: weight, visibility, subdivision (review), shape key and mode transitions (review), explicit MemFile undo (not Sculpt Undo), save/reopen, sparse-level workload (requires prebuilt L5/L6/L7 fixture; dense reference is theoretical, not measured allocation). Metadata includes UID, group flags and residual stage count. Eight of nine planned scenario families have code, zero native certifications from this campaign. Native brush commit/Sculpt Undo, runner, route admission parser, numerical comparator and report pending. Validate matrix flag spellings against frozen source, syntax and RNA before execution. No C++ changes, no release promotion. Sparse workload must be memory-preflighted before evaluated mesh extraction; do not launch L7 indiscriminately.

## N — AB02 tooling checkpoint (2026-12-18)
| Module | Commit | Qualification |
|---|---|---|
| Windows memory preflight | 91b233382773034c4a41c57cc17cb3c2532eebf6 | Conservative heuristic; not executed or wired into runner |
| Pilot runner | b71acff279205d1aae68ab5da77adeaeac020339 | Weight composition only; A_DEFAULT/B_TANGENT/B_FRAME; not executed |
| Comparator | cacdb55c9a0d918924036d71756acaab2c1e2f27 | Bitwise receipts; not executed |
| Route census | e63282696a82f110e15c63dd809f712cd74cc8f6 | Observations only; no route certification |
| Statistics | 73e4d5749fe25e082657ea2657158aea2d7761cc | Exploratory paired thresholds; not executed |
| Consolidated report | 8bbe92de1766de80ce5d69dabef6b27c0e60ec08 | Promotion blocked; not executed |

Native stroke observer investigation: historical fixture doc/sculpt_extended/tests/stable02_b03_manual_strokes.py at e0420b7f6af02e75959314d88132dd5df07569fa uses evaluated_get/to_mesh in Sculpt Mode. Historical B03 manual run observed eight base vertices despite native commit trace. This is insufficient to establish Multires geometry parity. Do not treat native publication trace alone as proof of geometric change or Undo correctness. Next: identify non-mutating native Multires surface observation, validate sample extent and signal, compare before/after/undo/redo and independent layer identities. Avoid mode transitions inside measured stroke history. No observer correction published yet.

Outstanding integration: audit flag spelling and trace gates against frozen source; preflight before sparse extraction; runner/report wiring; pilot syntax and runtime tests; workload-specific admission; native stroke qualification. Weight composition cannot certify Fast Tangent Solve or Frame Cache commit paths. All AB02 native certifications remain pending. BUILD08 frozen; no C++ changes or release promotion.

## O — Native stroke continuation checkpoint (2026-12-18)
Resume here in a new conversation. Branch fix/undo-meta01-a08-candidate. Frozen BUILD08 source f2aecc1a7e2fafed6c26c957d97b8e5ff504eeb7; executable C:\BlenderDev\R08_GLOBAL_FRAME_V01\install_UNDO_META01_BUILD08_20261218_183818\blender.exe; SHA256 03C6BC185E2032199069F374FD94E81BF0E5CD15D3738455068AFE5C9CA7AB4F; input C:\BlenderDev\test2.blend. Keep Instant, incremental commits, no C++ changes or release promotion until evidence.

### Implemented, not executed
- N01: frozen sculpt_ops.cc lines 460–511 native audit03_surface_dump writes MRGEO03 (8-byte magic, four little-endian uint64 level/grids/area/count, per-grid XYZ float32, mask float32, visibility byte). Limit 512 MiB payload. Lines 695–740 reject active stroke/filter, stale CCG, expand cache, existing file; require BLENDER_MULTIRES_SURFACE_AUDIT03=1. Lines 981–1000 register sculpt.multires_base_fingerprint, no REGISTER/UNDO flags. This supersedes the earlier to_mesh observer that returned only eight base vertices in Sculpt Mode.
- N02 dd6fe7d93dfaa06777425ffef59f05fa32eb3257: tests/perf_ab02_native_surface.py streaming grid comparator, finite checks, layout, exact XYZ/mask/visibility, max/RMS Euclidean delta, changed sample count, SHA256.
- N03 d88e956a21e4d6967266ede3a4b393d272a8485c: tests/perf_ab02_native_capture.py checks exact build, Sculpt Mode, one Multires modifier, topology and five persistent identity attributes, layer metadata, native extent. compare_states requires matching identities and metadata.
- N04/N05 601874755457feedc64548de7ebdcebfa9630a2b: tests/perf_ab02_native_stroke.py GUI timer, S0_baseline, one manual geometry stroke, external empty STROKE_DONE file acknowledgement within 180 seconds, S1_stroke, Undo S2_undo, Redo S3_redo. Requires delta >1e-5, unchanged mask/visibility, bitwise Undo/Redo. No mode transition during measured history. REVIEW_REQUIRED even if geometry passes. Native publication count and route still unverified.
- N06-A/B 40cf347432bec7d831339f710391b5f845b59369: capture now passes label, include_layer_payloads=True, include_surface=True. Frozen sculpt_ops.cc 850–949 emits MULTIRES_AUDIT_BEGIN label, MULTIRES_LAYER_AUDIT JSON (index/name/level/visible/strength/payload_read/grids_hash/l0_hash/invalid), MULTIRES_BASE_AUDIT JSON (label/object/modifier/active/recording/layers/pending_coords/native_hash/cage_hash/metadata_hash/mask/visibility/surface/invalid). These hashes cover ordinary displacement and L0, not complete corrected Axis/Low. Diagnostic hashes are not proof of bytewise payload equality.

### Resume tasks in order
1. N06-C implement strict log parser grouping by BEGIN and matching BASE label; require exactly S0/S1/S2/S3, complete unique layer indices, payload_read=1, invalid=0, matching snapshot metadata/active UID, nonactive hashes unchanged; active payload signal; Undo/Redo hashes restored. Reject incomplete/duplicate receipts, pending coordinates, absent evidence. Do not certify corrected layers from ordinary hashes; initially restrict to residual_stage_count=0.
2. N07 inspect frozen native commit trace gates and actual fields, require exactly one native stroke publication and matching LOCAL/GLOBAL route; certify fast tangent/frame/progressive/batched/parallel only with positive admission evidence. Separate timing from manual wait and snapshot I/O. No speed claims from manual wall time.
3. N08 wire native runner with exact executable/input hashes, clean environment, audit flag, trace flags verified from source, unique output dirs, explicit acknowledgement instructions, timeout, log capture, report/zip. Weight pilot should use F profiles; B profiles require native commit workload. Manual strokes are not identical replay; no controlled A/B speedup claim without deterministic input.
4. N09 unit-test parser/comparator with synthetic fixtures (malformed/truncated/nonfinite/signed-zero/identity mismatch); then run actual Windows BUILD08 pilot and inspect reports. Audit native level convention, operator RNA properties, exact build hash runtime, active layer recording and fixture identity availability. Fix sparse preflight placement before baseline extraction; verify C_LIMIT flag spelling, strict expected census, report missing-baseline handling. All earlier tooling remains unexecuted.
5. Update registry with actual results and commit hashes, not just planned work. STABLE02 remains frozen; native geometry, layer isolation, corrected lanes, Mask/Face Sets/Polypaint and release gates are not certified by these commits.

### N06-C1 progress (2026-12-18)
- a7e6ddd787f067afd70e7e13c540793a4f393383: added strict native receipt parser `tests/perf_ab02_native_layers.py`. Verified frozen emitter at `source/blender/editors/sculpt_paint/mesh/sculpt_ops.cc` lines 850–949. Checks ordered four snapshots, unique JSON keys and layer indices, census, finite values, hash syntax, recording, native/surface availability, clean coordinates/masks and invalid counts. Not executed; strict marker and recording assumptions require pilot verification. Next: bind receipts to snapshot UIDs/metadata, reject corrected lanes, compare active/nonactive hashes and Undo/Redo, synthetic tests. BUILD08 unchanged.

### N06-C2–C4 progress (2026-12-18)
- a1fc7b9e011b898e507de7ef2637ad40f03395a8: bind native receipts to RNA persistent UIDs, match native/RNA census and metadata, compare float32 strength, reject corrected lanes and duplicate UIDs.
- 86aff658c38b1f86f4b7c17fb514ab17def78aab: require active payload signal, nonactive isolation, stable mask/visibility and metadata, restore all ordinary layer hashes and native/cage/surface fingerprints for Undo/Redo. Diagnostic hashes only; no bytewise payload or corrected-lane certification. Unexecuted; UID format and strict native state assumptions need validation.
- Next N06-C5 offline report integration, N07 trace audit, N08 runner, N09 synthetic and native pilot. BUILD08 frozen.

### N06-C5 / N07 progress (2026-12-18)
- 5cda04ed946d61f2f438e496aeb14670b1a8778e: offline report integration.
- 09d8d53aebb8c2e8bffa9f82efe87d7692afdb80: route validator, explicit expected LOCAL/GLOBAL, one completion within S0 BASE–S1 BEGIN, native timing and conservative admission observations. Frozen multires.cc 1900 trace gate BLENDER_LAYER_RESP_TRACE=1; 3156–3278 progressive limit 2048; 9282–9375 local receipts; 18360–18510 route; 19250–19340 global publish and completion. FAST_GRAM and parallel flags indicate selected paths, not per-sample execution or actual worker concurrency. Progressive assigned/bypass are observations, not speedup. Staged local alternate route may lack ordinary LOCAL receipt and remains unsupported pending audit.
- 7dbf2351b8bc93771f6f897322825994f8d76aed: integrated route validator with offline report, explicit --expected-route. All unexecuted. Next N08 runner, N09 synthetic tests, verify local sample census and staged route, actual pilot. BUILD08/STABLE02 frozen.

### N08 / N09-A checkpoint (2026-12-18)
- 3a9472329911d5828771aa2300b03ac78d4e0031: Windows interactive runner, pinned executable and explicit fixture SHA256, isolated environment, LOCAL/GLOBAL controls, stdout/stderr and timeout. Crash/timeout packaging remains incomplete.
- c711bfa40487bb6b6a56502dec126bd678650362 and 2ea0dcc66ba830b513939fcba93690e24a98e877: 11 synthetic test methods covering layer receipts, UID binding, Undo/Redo, LOCAL/GLOBAL routes and invalid timing. Not executed yet.
- Next: run synthetic CI, repair failures, harden runner failure packaging, then Windows interactive pilot. No native results or speedup claims. BUILD08/STABLE02 frozen.

### N09-A verified / N08 hardening (2026-12-18)
- CI workflow 38176fce5275991365274948c1c6b6f5fc48c916, run 50401488732, job 155504836463: completed SUCCESS, actual logs confirm 11/11 unittest methods OK in 0.007s. Synthetic layer and route receipts only; no native Blender validation.
- 9a0d8de1500099b88dc5aa66e6648b95f3c2ad18: runner attempts packaging on process/validation failure, excludes copied fixture from ZIP. Windows execution unverified; preflight failures still precede packaging.
- Next N09-B manual LOCAL pilot on pinned BUILD08, explicit fixture SHA256, ordinary layer recording at top level; N09-C GLOBAL after review. BUILD08/STABLE02 remain frozen.

### REC01 — Pilot suspension and native route audit (2026-12-18)
- FIX01 2760c3732670ae62f866afc85e27646628ce5db2: runtime executable SHA256 and matching 12/40-character Git identity. FIX02 8b0a04d3b808c3a3007204d6d4909ce2b948c84c: forced RNA REC and GUI acknowledgement. FIX02 is superseded as a test strategy, not yet reverted in code.
- User confirms REC UI was deliberately removed and reports recurring stroke problem. Do not restore REC or force recording for ordinary pilot. Earlier pilot reports were discussed as build identity failure then baseline/ack timeout; independently recheck archived ZIPs before treating numeric details as certified.
- Frozen source f2aecc1a7e2fafed6c26c957d97b8e5ff504eeb7, rna_modifier.cc 2231–2355: real active-layer switch commits pending coordinates under old destination, clears legacy recording flag, sets active index and synchronizes evaluated metadata. RNA REC setter remains and invokes commit/can_record; not proof of ordinary stroke admission.
- multires.cc 18250–18470: AUDIT04 layer guard calls layer_local_route(local_enabled, false, perf02_scope && legacy_control). Ordinary active-layer publication is routed to GLOBAL; explicit BLENDER_MULTIRES_LAYER_LEGACY_CONTROL_AUDIT04=1 is required for historical diagnostic LOCAL eligibility, not sufficient proof of success. Previous runner expected LOCAL without this gate.
- Suspend pilots until audit of actual stroke destination, can_record/active layer selection, stroke initialization and native commit dispatch is complete. Then remove forced REC from ordinary runner and revise receipt validation based on actual semantics, not blanket relaxation. First pilot G01 ordinary GLOBAL; L01 historical LOCAL diagnostic separately labeled; L02 staged PERF02 only after scope audit. Do not infer cause of missing deformation from route mismatch alone.
- N09-A synthetic 11/11 remains verified for previous comparator contract only. Re-run after semantic corrections. BUILD08/STABLE02 frozen; no C++ changes. Resume REC01-B through G.

### REC02 — Natural stroke history correction (implementation candidate)
- Frozen multires_sculpt_layers.cc 2495–2713: can_record ignores REC; requires visible active layer, finite abs(strength)>=1e-6, non-base mode, sculpt<=top and compatible full stack. compatible validates directory/page allocation extents and rejects unresolved correction staging; null layer displacement pages are valid sparse zeros. sculpt.cc 8577–8630, 8998/9163: geometric admission before stroke construction. test_start checks recovery; diagnostic mutation batch may refuse dabs.
- sculpt.cc 8473–8568, 7599–7675, 7929 and sculpt_undo.cc 6100–6275: stroke completion, redraw and Undo step finalization do not directly commit layer geometry. Indirect publication remains possible. sculpt_undo.cc 3352 explicitly commits live CCG before persistent Undo exchange. Fingerprint ordinary path reads pending_coords and live/master separately.
- REC02-A c763755c8b7387c043d8028c31fe4769384d22a3 removes forced REC, adds partial RNA preflight. REC02-C 7461c74bb6113e48db93ade08ff8efdcbd216420 permits pending post-stroke snapshots, requires clean baseline, stable native base and nonactive hashes; pending master restoration is not certified. f7aec009f348624ac476ef95cd92ecb1e6a31efd independently compares surface dumps offline and records publication traces without certifying route. 650c583e6ac7c59fa2b60a008ebf3356c23f8650 restricts runner to GLOBAL and 900s timeout.
- G01 candidate only. G02 explicit persistent boundary, phase-aware route validation, updated synthetic tests/CI and Windows pilot remain open. Previous 11/11 CI does not validate changed contract. Do not claim runtime success or root cause. BUILD08/STABLE02 frozen. No C++ edits.

### G02 explicit publication candidate
- REC02 synthetic commit 835a91c5812a87e4a2ec2f47ee866086e111ec25, CI run 50404851903 SUCCESS (15 planned cases).
- Frozen sculpt_ops.cc 2611–2738: sculpt.multires_layer_commit has REGISTER but no UNDO flag; refresh can be NO_PENDING/DEFERRED/SYNC_ONLY/GEOMETRY. G02 does not yet independently prove CCG/PBVH reconstruction.
- 6e0bfe8d75bd2112de5fb8024d1332b2886bd106 adds separate explicit commit capture P2_committed after S0/S1; b40ec00d68e1ddf56f4c97c2dd1e38067aa006a4 validates clean master, active signal, protected hashes; 519d7fe90ccbe8d4b9372f60d8d8e5115b7861ed offline surface validation; 002a6e662142eebe675f7b9cf23ea09bef23b18c runner Scenario G01/G02; c556e62377a78d256787515c63cc94c8a5fd85fe adds three synthetic G02 cases. Latest CI not yet verified. Route traces remain observational; no release promotion or C++ edits. Next verify CI, phase receipts and Windows pilot. BUILD08 frozen.

### G02-E phase receipt checkpoint
- CI 50405066684 job 155516999104 SUCCESS for c556e62377a78d256787515c63cc94c8a5fd85fe (18 planned synthetic cases).
- a28f5680165eb75a29c737f010565d475ce1f84d and 2505492e04d8ddebde7fdd5e73771369bad23bd2 partition traces into setup, capture, stroke, Undo/Redo or explicit commit, teardown. 276727c29c23ab07bfd7fbf6ff836b1d038b54c8 and 645cd937bb0a07f78b8d7be815bfdc7d5029f276 validate explicit commit window: pending requires one matching publication and refresh; clean requires NO_PENDING and no publication. b0d12639a65d8eaee7ae7426a6342b51ec5146e3 adds two synthetic cases (20 planned total). Latest CI not yet verified.
- Refresh request is not proof of actual CCG/PBVH rebuild. Next verify CI and perform G01/G02 Windows pilots; independently inspect native generation receipts before certifying rebuild. No C++ changes, BUILD08/STABLE02 frozen. No runtime root cause established.

### O — FIX03 manual G01 runtime checkpoint (2026-12-19)
FIX03A 1158d95b252dd7d59021bba25b0f423a821c2cc8 suspends polling during stroke; FIX03B 36f6a503a81cbc37c89b0a25297f63bdef203070 adds manual AB02 sidebar, no timers or scripted Undo/Redo. User runtime log confirms pinned BUILD08 SHA256, S0/S1/S2/S3 and REVIEW_REQUIRED (panel geometry comparator passed; raw dumps not independently reviewed here). Surface hashes S0=S2 770e3c9664954dc0, S1=S3 cbc59d790902f62d. Pending coordinates 0/1/0/0. Active Layer 1 grids hashes 670538d15939f0f6 / 670538d15939f0f6 / 199e5eccdcb9f0f6 / dcff4d69b5b5c5b1. Layer 2 unchanged b49cd9a2097a3902; L0, cage, mask, visibility fingerprints unchanged. GLOBAL publication occurs between S1 and S2, 244/24576 dirty grids, 14.604 ms. Undo 19.521 ms, Redo 5.484 ms, CCG_SWAP_CLEAN persistent_synced=1, refresh=0. Active persistent hash S0 != S2 is unresolved; distinguish sparse representation from actual numeric displacement difference. S1 pending is not a valid published payload reference for Redo. Next: inspect frozen hash algorithm and sparse exchange; add manual G02 explicit publication and compare clean states; independently review raw geometry and persistence. No C++ changes, no release promotion. BUILD08 frozen. Manual success does not prove polling caused previous failure; startup configuration also differs.

### O — G02 publication and PERF-AB03 runtime checkpoint (2026-12-19)
G02 manual panel FIX03-C 3601c45aee818351e69f2e2e2f46a32cd86b0b80: user runtime report AB02_G02_20261219_000512. GLOBAL 232/24576 dirty grids, 9.315 ms publication total, 10.265 ms operator. S1 pending=1, P2 clean. Publication changed 18/221184 XYZ samples, max Euclidean delta 7.276e-12, RMS 4.093e-14; mask/visibility bitwise unchanged. Panel FAIL is strict bitwise publication criterion, not a demonstrated meaningful geometric regression. Nonactive layer and protected fingerprints unchanged in supplied log. Numeric classification FIX03-D remains unimplemented; proposed tolerances not certified. G01 persistent active hash discrepancy remains open.

## P — PERF-AB03 core performance continuation (2026-12-19)
Resume on fix/undo-meta01-a08-candidate, Instant, incremental commits. BUILD08 frozen source f2aecc1a7e2fafed6c26c957d97b8e5ff504eeb7, same executable and test2.blend as section O. Brush tests deferred by user.
- 35e3856200abcaabf100bfe5d890d10a870b1a56: perf_ab03_core.py background benchmark. 804dda5cb21deb009e186a837929004d014e321a FIX01 explicit Cube and RNA census. Initial runs failed preflight on default scene, no measurements. Explicit open_mainfile verified actual fixture Cube 6146 vertices, 6144 quads, one Multires. b4bfe2d312e141e7878ce3384518212d18297613 FIX02 explicit load and filepath check. Four startup RNA warnings remain unresolved.
- Runtime evidence PERF_AB03_FIX02_20261219_001035_REPORT.zip: all four summary.json inspected, L2-L5 MEASURED_NOT_CERTIFIED, two layers, 20 timed repetitions after warmup for repeated operations. Independent background processes, no brush input. Original fixture not intentionally saved over.
- Median ms (L2/L3/L4/L5):
  - Sculpt active: 0.295 / 0.334 / 0.469 / 1.235
  - Sculpt visibility: 1.179 / 1.699 / 3.531 / 9.995
  - Sculpt strength: 1.138 / 1.715 / 3.544 / 9.958
  - Sculpt level toggle: 41.731 / 60.098 / 103.022 / 233.418
  - Object active: 35.399 / 75.995 / 193.066 / 629.180
  - Object visibility: 34.836 / 75.116 / 191.146 / 621.907
  - Object strength: 35.117 / 75.368 / 192.412 / 623.579
  - Object level toggle: 27.184 / 55.733 / 136.319 / 413.764
- Single Sculpt entry ms: 24.446 / 46.564 / 108.328 / 340.420. Single save-copy ms: 68.472 / 64.684 / 69.333 / 86.025. Subdivision L2->L3 mean 336.109 ms (n=3); L3->L4 mean 944.162 ms (n=2); L4->L5 3321.085 ms (n=1). L5 process subdivision sum 4603.261 ms.
- Interpretation: Object active layer change at L5 ~510x Sculpt median, possible unnecessary reevaluation; root cause not yet audited. No comparative speedup claim against older builds. Background timings include view_layer.update, not viewport latency. No per-mutation geometric correctness checks; no RAM/VRAM, no multilayer scaling, no reopen verification, no repeated subdivision statistics beyond stated counts.
- Next PERF-AB04 (not implemented): validate actual mutation effects and stable fixture identity, separate upward/downward level timings, RAM peak and memory budget preflight, 2/4/8 layers, L6 then conditional L7 only if memory permits, save/reopen, comparable baseline. Audit Object Mode active-layer RNA invalidation before any optimization. Publication and Undo/Redo high-resolution performance remain separate open tests. No brush tests until user requests. No C++ changes or release promotion.


## Q — PERF-RESTORE01 historical optimization retention (2026-12-19)
User decision: retain Direct Delta as a recovery candidate; do not remove the correctness-preserving reconstruction policy or promote an unvalidated default. BUILD08 remains frozen; Instant, incremental commits, brush tests deferred.
- Historical source 5742c31e8b3d versus frozen f2aecc1a7e2fafed6c26c957d97b8e5ff504eeb7, rna_modifier.cc: regional evaluation, sparse payload support, hot delta and optional hot skip stitch remain present. New CCG seam write footprint, PBVH coverage validation, evaluator binding and recovery guards must be preserved. PERF06-F03 defaults to reconstruction for nonzero effective strength changes to avoid accumulated rounding drift. BLENDER_SCULPT_STRENGTH_RECONSTRUCT_PERF04=0 retains historical Direct Delta control; membership changes still require rebind. This is a test control, not a certified production setting.
- Evidence PERF_RESTORE01_20261219_003600_REPORT.zip: all eight summary.json inspected, 30 repetitions, L2-L5, all MEASURED_NOT_CERTIFIED. A default reconstruction, B direct control. Sculpt strength median ms A/B: L2 1.147/0.961; L3 1.732/1.199; L4 12.640/2.209; L5 9.598/5.235 (45.5% lower time). L4 A anomalous across operations; repeat before interpreting. L5 logs decoded UTF-16: A 32 RECONSTRUCT policies, 0 DIRECT delta, 64 FALLBACK delta; B 32 DIRECT_CONTROL policies, 32 DIRECT delta, 32 FALLBACK delta. Visibility L5 A/B 9.681/13.955 ms: no visibility recovery established. Sequential runs, no independent process repetition or geometric equivalence certification.
- PERF-RESTORE02 next: repeat interleaved A/B; compare native surfaces after 100/1000/10000 strength edits, against reconstruction at identical final weights; check seams, normals, protected payloads, masks, Face Sets, Undo/Redo, save/reopen, binding and cache invalidation; scale 2/4/8 layers, L6 and memory-gated L7. Explore stable reference composition rather than accumulating rounded deltas; no arbitrary periodic reset accepted without numeric evidence. Keep membership transitions and unsafe binding on protected reconstruction. Audit visibility and Object Mode separately. No C++ changes, no release promotion. 

## R — RESTORE02 numerical evidence and continuation (2026-12-19)
BUILD08 frozen at f2aecc1a7e2fafed6c26c957d97b8e5ff504eeb7. Keep reconstruction default and historical Direct Delta as test control. No C++ changes or release promotion. Brush tests deferred.
- Runner 2602cf7a3c33bebec353c9feeee5703f6d617ef6; deterministic asymmetric/signed sequences 50c3ecf62096a465d4604f5c3ec2de68a2827f2c; compact offline comparator d2e8c2a3b8f09e314a396b2231a7af28e0df9562.
- A/B/C prior reported symmetric L2 results: 100/1000/10000 edits, max 8.94e-8, RMS 2.99e-9, 730 changed samples, no observed growth. Prior reports not independently rechecked in this update.
- D/E evidence: PERF_RESTORE02DE_20261219_004652_COMPACT.zip, comparison.json directly inspected. Eight paired configurations COMPARED_NOT_CERTIFIED, sixteen processes, L2-L5, 100/1000 edits. All baseline A/B max zero; mask and visibility bitwise equal in every comparison; metadata equality enforced by comparator. Raw surfaces retained locally, not independently reprocessed here.
- RANDOM_POSITIVE max A/B at 100 / 1000 edits: L2 4.214685e-7 / 1.838347e-6; L3 4.768372e-7 / 3.979363e-6; L4 4.768372e-7 / 4.589558e-6; L5 5.654593e-7 / 4.702727e-6. Cumulative drift demonstrated in this sequence.
- SIGNED_ZERO max A/B: L2 1.074538e-7 / 8.940697e-8; L3 8.940697e-8 / 8.940697e-8; L4 1.365714e-7 / 1.685874e-7; L5 1.490116e-7 / 1.365714e-7. Membership-triggered reconstruction as explanation remains a hypothesis pending log audit.
- Reconstruction self-drift zero L2/L3; stable 6.664002e-8 L4/L5 in both sequences. No general numerical acceptance threshold certified.
- Compact comparator is slow; NumPy bounded-block memmap module published ea892d96bebc29d6afe32b16ba61e391452a7900, NOT integrated or validated. Next tooling step: parity test against scalar comparator, including signed zero and malformed files, then optional integration with progress. Do not rerun Blender solely to compact existing evidence.
- Next development ABS01-A/B: audit weight_direct_delta and evaluator/cache ownership, identify stable reference and regional write footprint; ABS01-C candidate absolute regional composition without cumulative rounding or full-surface copies; D seams/normals; E invalidation/rollback; F numerical/performance comparison. Absolute composition is a candidate, not implemented or proven faster. Preserve binding, membership transitions, persistent payloads, PBVH coverage, Mask/Hide and transaction guards. Validate multilayer, Face Sets, Undo/Redo, save/reopen, L6 and memory-gated L7 before default change. Visibility and Object Mode performance remain separate open tracks.

## S — ABS01 continuation checkpoint (2026-12-19)
BUILD08 remains frozen at f2aecc1a7e2fafed6c26c957d97b8e5ff504eeb7. Reconstruction remains default; brush tests deferred. Experimental absolute composition is NOT enabled or certified.
Published candidate commits (branch fix/undo-meta01-a08-candidate):
- F01 b8a9262e558c; F02 654de6483012: detached reference and bounded capture.
- F03 217455dc9b0d: binding and footprint checks; F04 550e41b7a7e3: detached parallel composition candidate. Verify actual header and compile before use.
- F06-A be711f69bbf3: observational surface epoch, zero sticky on overflow.
- B1 fa3c4aa59706: publication invalidation; B2 a72ff3686159: tracked footprint merge; B3 7c08fa1178e4: opt-in untracked writer accessor.
- B4.2 7660c0e628ed: regional stitching and reused adjacency; B4.3 8d9a81201b49: XYZ-capable normal updates. Mask-only and normals-only channels excluded. Global average_grids indirectly observed through regional stitching; audit remaining direct writers and lock ordering.
- C1 audit: paired layer/position restore and ordinary grid restore already use instrumented accessor. C1b b0f0cdc0f0d1: legacy direct GridPositionExchange observation before prepare/exchange; rollback remains unchanged.
- C2a faf46bc5c3a4: independent observational composition epoch under journal mutex; C2b 93541e588f5e: legacy set_frame restore/recovery observation.
No native compilation or tests performed for these 13 commits. Epoch coverage is incomplete; counters are not publication authority or read leases. B1/B2 unconditional versus later opt-in observations require consistency/performance review. Conservative redundant increments allowed for now.
Next integrated block (user requested grouped work): C3/C4 audit lifetime witness and unique view generation; D1/D2 audit payload and composition writers, including RNA and Undo/Redo; verify F04 implementation and binding. F05 integrate only after proving current surface identity, complete footprint, stable composition and expected post-own-write epoch; otherwise retain reconstruction. Never treat pointer identity or diagnostic hash as proof. F07 diagnostics/fallback; F08 native numerical and performance tests, including multilayer, seams, Mask/Hide, Undo/Redo, save/reopen, L2-L6 and memory-gated L7. Preserve existing regional/PBVH optimizations. No release promotion.


## ABS01 REVIEW01 / KERNEL FINAL — 2026-12-19

- REVIEW01 source `d848431385ae05016e120271c29707087d104d37`: composition-only invalidation preserves unit tangent caches. Native FIX07 configure, compile, install, identity and OFF/ON startup smoke PASS (operator report).
- FIX07 executable SHA256 `CD960CFDD216D1CAA72CA75B86A5B1E858B0DE1534023B55C78D7F4F40717DA1`; BUILD08 preserved at `03C6BC185E2032199069F374FD94E81BF0E5CD15D3738455068AFE5C9CA7AB4F` per build report.
- Native test source `cfd36997d91f18508612a92ff9a1d6519e92fc1f`; only test source and CMake registration differ from FIX07.
- Initial test discovery failed with Windows STATUS_DLL_NOT_FOUND (0xC0000135). FIX01 added existing FIX07 runtime DLL directories to process PATH; no recompilation.
- Operator console report `REPORT_ABS01_KERNEL_FIX01_20261219_015645`: discovery exit 0, test exit 0, 8 tests, 0 failures/errors/disabled; all eight named cases passed. Suite 6 ms, overall 36 ms, sparse serial oracle 4 ms. XML not independently inspected.
- Status: KERNEL_TESTS_PASS_NOT_GEOMETRY_CERTIFIED. No live publication, no authoritative reuse, no proof of actual worker count or complete writer coverage. Malformed public Reference internals remain a boundary concern.
- Next: REGRESSION01 frozen BUILD08 versus FIX07 OFF/ON, same fixture and deterministic edits; compare native surfaces, metadata and persistent payload evidence before shadow integration. Then SHADOW01/02, DRIFT01, MEM01, PERF01. Publication remains locked.


## ABS01 REGRESSION01-A — SURFACE_BITWISE_PASS (2026-12-19)

Runner commits: A1 adc73b9f3d92, A2 09aeec8f3c51, A3 cc1483e26abe, A4 dc540e6401fa.
Evidence: REPORT_ABS01_REG01A_20261219_020124_COMPACT.zip, comparison.json inspected.
Profiles A frozen BUILD08, B FIX07 observation OFF, C FIX07 observation ON. L2-L5, 100 SIGNED_ZERO edits per profile, seed 20261219, return to strength 1.0.
- 4/4 level rows SURFACE_BITWISE_PASS; 16/16 cross-profile comparisons XYZ bitwise, maximum delta zero at baseline and final checkpoint.
- 28/28 comparisons Mask and logical visibility bitwise. Comparator identity/metadata checks passed.
- Within-profile drift: L2/L3 zero; L4 14 changed samples, L5 18 changed samples, maximum Euclidean delta 6.664001874625056e-8 in all three profiles. No additional ABS01 drift detected.
- Accept historical residual for this regression gate only; no universal geometric tolerance or long-run stability certification.
- Compact report does not include raw MRGEO03 surfaces; comparisons were not independently recomputed. Persistent payload fingerprints, Undo/Redo, save/reopen and performance remain separate gates.
- Next REG01-B performance overhead (A/B/C, independent repetitions, no capture overhead in timed section), then REG01-C persistence, SHADOW01/02, DRIFT01, MEM01, PERF01. Keep BUILD08 and FIX07 frozen. No production absolute composition or authoritative reference reuse; PUBLISH01 locked.


## ABS01 REGRESSION01-B — preliminary performance acceptance (2026-12-19)

Evidence: REPORT_ABS01_REG01B_20261219_083814_COMPACT.zip; performance.json inspected directly, 145 archive entries. Runner commits 6633ba00c10e, b5096a1ed4a1, 1ac97920d586.
36 process configurations, three repetitions per profile/level, ABC/BCA/CAB rotation, 100 SIGNED_ZERO edits each, first 10 excluded. Timed strength assignment plus view-layer update; native captures outside timed section. BLENDER_LAYER_RESP_TRACE enabled for all profiles.
All four level rows MEASURED_NOT_CERTIFIED.

| Level | A median ms | B median ms | C median ms | B/A overhead % | C/B overhead % |
|---|---:|---:|---:|---:|---:|
| L2 | 1.19145 | 1.13350 | 1.15305 | -4.864 | +1.725 |
| L3 | 1.67015 | 1.68810 | 1.64945 | +1.075 | -2.290 |
| L4 | 3.43930 | 3.48925 | 3.47350 | +1.452 | -0.451 |
| L5 | 10.05980 | 9.94425 | 9.84610 | -1.149 | -0.987 |

Median process P95 A/B/C (ms): L2 1.3641/1.3355/1.4487; L3 2.0321/2.0231/1.9987; L4 4.2456/4.2017/4.3148; L5 10.5659/10.5198/10.1684.
L4 C process medians 3.4598/3.4735/4.18095 ms, CV 11.13%; monitor and repeat if needed. L2 C median P95 increases approximately 8.5% versus B. All positive median overheads below preliminary 3% threshold; no systematic median regression detected in this fixture. Negative overhead is not proof of speedup. Aggregate report inspected; individual timing samples not independently recomputed. No production benchmark or absolute kernel acceleration certification.
Decision: preliminary acceptance, no C++ changes based on this evidence. Next REG01-C persistent payload fingerprints, Undo/Redo, save/reopen; then SHADOW01/02, DRIFT01, MEM01, PERF01. BUILD08/FIX07 frozen; PUBLISH01 locked.


### ABS01 REG01-C — persistence and MemFile regression gate (2026-12-19)

Accepted for the tested fixture and profiles A (BUILD08), B (FIX07 OFF), C (FIX07 ON), L2–L5. C1 fingerprint summary: 16/16 PASS. C2–C7: 12/12 processes exit 0, 132 captures, 84/96 intra-profile surface comparisons bitwise, 88/88 cross-profile bitwise; all persistent fingerprint checks passed. Strength/visibility Redo at L4/L5 accounts for all 12 non-bitwise pairs. C8 initial NumPy reader was invalid (layout assumption); reference comparator FIX01 completed 12/12. L4: 14/1990656 changed samples, RMS 1.2316617612042032e-10; L5: 18/7102464, RMS 6.325874578313198e-11. Maximum 6.664001874625056e-8 in every pair. Mask and visibility bitwise, zero changed samples; corresponding payload SHA256 pairs identical across A/B/C. Evidence: campaign(1).json, comparison.json, REG01_C8_FIX01_RESULTS.json supplied by operator. Historical residual accepted for this gate, not general numerical certification. Raw surfaces not independently inspected here; ordinary displacement fingerprints do not certify full Axis/Low or stroke Undo. No production changes or release promotion. Next SHADOW01: detached candidate only, no live publication or reference reuse until binding and native equivalence are validated.
