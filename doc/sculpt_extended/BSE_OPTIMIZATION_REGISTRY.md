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
