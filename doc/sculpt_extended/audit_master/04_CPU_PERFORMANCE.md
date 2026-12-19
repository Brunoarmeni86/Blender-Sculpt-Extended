# CPU Performance master — 2026-12-19
Consolidates directly inspected supplements 04A01–04A08, 04B01–04B04, 04C01–04C04 and historical validation 07A–07C. Source pins are in each supplement. This is a recovery index, not release qualification.

| Domain | Native mechanism | Dependency / admission | Evidence |
|---|---|---|---|
| Standard Sculpt | PBVH V2 dirty journals | positions/mask/visibility/face sets/topology; color bitmap remains | 04B01 |
| Normals | V3 regional face/vertex closure | clean caches, boundary incidence; global fallback | 04B01 |
| Draw CPU | V4 compact staging, halo, avoid duplicate | Mesh position+normal, no sharp faces, partition generation | 04B02–03 |
| Stroke | adaptive distance sampling, preserve shape | artist semantics; not pure speed | 04B02 |
| Factors | Sample Runs, PP01 sorted stream, PP02 direct CCG | ordered runs not compression; consecutive grids | 04A06–08 |
| Mask | direct contiguous update | CCG, validated extents, same factors | 04A05 |
| Polypaint | PP03 delta lookup, PP05 interior neighbors, PP07 sparse Undo, PP08 stencil, PP10 prepared smear | route-specific gates, seam and hidden protection | 04A04,06–07 |
| Undo | raw/zstd, bounded lanes, staged finite coordinates | expected counts, ownership; 128 MiB scratch target not RSS | 04B04 |
| Layer weights | Hot Delta, opt-in multi LRU | cage fingerprint, explicit invalidation, 12 bytes/occupied sample | 04C01 |
| Commit | grid-major compose, skip compose, direct assign/tangent | equal-level ordinary detached admission; lower-level fallback | 04C01–02 |
| R08 | Global Frame shadow | 8 MiB shared diagnostic budget, no authoritative reuse | 04C02 |
| Subdivision | V01–V10 | dependency graph below | 04C03–04 |
| Angelo | ANG01 scheduling, ANG02 upload batching, ANG03 remesh telemetry | modeled/standalone evidence distinct from native | 04A03–04,04B04 |
| XPERF/EXTREME | regional providers, sparse storage, bounded work | exact master and oracle retained; research not production | 04A02–04 |

## Subdivision dependency graph
V01 parallel -> V04 parallel prepare; V01 zero + V05 combined -> inactive regional staging; V02 coarse reuse -> V03 topology and V08 caches; V03 regional + V05 combined + V06 grid owner + V02 coarse reuse -> V08 detail (single-level detached CatmullClark); V06 -> V07 last writer; V09 independent validated detached full-grid single-level direct tangent; V10 zero scan requires V01 parallel and zero; V10 support scratch disabled when both V08 caches/probes requested. V03 base-phase cache bypassed when combined active. V06 is correctness as well as performance; do not remove based on timing alone. All 17 flags preserved by historical BC2 freeze, runtime activation not independently qualified.

## Evidence and priorities
Historical BC2 L4/L5 median 4.45x/4.37x internal OFF, not upstream; L6 OFF_V06 72/72 exact, other residual cases unresolved. PP07 specific workload -17.85%, all brushes ~-0.75%, small radius p95 regression. No new benchmark. PR29 diagnostic, no promotion. VALID02 0/23 numeric acceptance despite 23/23 hard invariants. ABS01 archives missing.
P0 proposed: preserve ordinary Sculpt, shared regional infrastructure, exact ownership/Undo, subdivision and production commit. P1 research: bounded cache reuse and EXTREME. Port each against pinned upstream target, validate disabled/legacy and enabled paths, then cumulative interactions. Measure CPU wall/operator, peak private/commit/RSS, scratch and GPU separately. Never infer unified physical sparse storage from shared indexing/factors.
Open: exact-zero scan internals, V03 support closure, PP06, ANG01 native patch, current startup activation, corrected High/Axis/Low, native combined matrix, port target pin. No functional edits or new tests.
