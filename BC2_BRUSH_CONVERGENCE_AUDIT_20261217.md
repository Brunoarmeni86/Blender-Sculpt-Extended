# BC2 brush convergence audit — 2026-12-17

Source pin: 28ef5e143fea. Static source inspection, not runtime qualification. Freeze unchanged; no flags promoted.

| Feature | Policy / evidence |
|---|---|
| Adaptive Stroke V1/V2, uniform accumulation | paint_stroke.cc:59–76,799–819; brush flag, SPACE, no scene spacing, Draw/Draw Sharp/Clay/Clay Strips; presets unverified |
| Preserve Shape, Delta Smooth | brushes/smooth.cc:97,1049; conditional routing |
| Delta Smooth compact buffers | sculpt_layer_delta_smooth_v01.hh:59; default on area>=25 unless env starts 0 |
| Prepare reuse | same:433; default on unless env starts 0 |
| Coarse reference | same:377–385; explicit 1, lower CCG level, evaluator, single modifier; startup sets 1 |
| Mask Direct | brushes/mask.cc:149–179; explicit BLENDER_MULTIRES_MASK_DIRECT_V01=1, valid mask extent; fallback gather/scatter |
| Sparse Undo PERF04 | sculpt_undo.cc:4952–4975; process-start opt-in, dense control; absent grids omitted only packed |
| ZSTD Undo | sculpt_undo.cc:549–667,949–951,1520–1527; raw/compressed, bounded scratch estimate, up to 8 lanes; runtime pending |
| PBVH sparse journal / local normals | pbvh.cc:820,849,1482–1581; source present |
| Compact Draw / Halo | draw_pbvh.cc:3108–3129,3155–3165; explicit opt-in, separate caches |
| Shared index | draw_pbvh.cc:3059–3095; explicit 1, OpenGL, no hidden grids; startup sets 1 |
| SampleRunBuilder / prewrite | sculpt.cc:11007–11064; exact encounter-order runs and conditional shadow capture; production authority not established |
| XPERF journal | BKE_multires_xperf_journal.hh: experimental shadow only, ticket and bounded page allocation; not production authority |
| PP01 factor stream | sculpt_polypaint_v04.hh:174–195,253,444; explicit BLENDER_PP_FACTOR_STREAM_V01=1, paint, non-cage, wet_mix<=0; sorted first-insertion semantics |
| PP02 direct grid | same:176–179; explicit BLENDER_PP_DIRECT_GRID_V01=1, paint, non-cage, no adjusted positions |
| PP04 factor cache | same:180–195; explicit BLENDER_PP_FACTOR_CACHE_V01=1 and PP01 or PP08 stream; retained capacity bounded to 8 MiB |
| PP08/09 | same:132–173; opt-in graph/stencil dependencies, same resolution, side>=17, unique grid owners, resident master; fallback map; no blanket enable |
| CPU Polypaint V3 | sculpt_paint_color.cc:735–805; outer CPU flag requires 1; parallel/local redraw/prepared default on within route; ownership checks; all three V3 control flags off routes to prepared V2 |

Startup scripts/startup/sculpt_extended_integrated/__init__.py sets seven flags via setdefault: LAYER_DELTA_SMOOTH, COARSE_SMOOTH_REFERENCE_V01, MULTIRES_SHARED_INDEX_V01, DELTA_GRID_READ_V01, DRAW_TRANSPORT_V01, SYMMETRY_REFERENCE_V01, MASK_REMESH_V01 (full prefixes in source). Installed registration and external launch overrides not verified.

Next: recover historical benchmark and equivalence evidence; compare November release 09a16d4b8482200101cb30728881ca4524edf019; inspect preset defaults, remaining prewrite gates and incremental evaluation. Prioritize Mask Direct and Undo PERF04 for qualification, not automatic promotion. PP07/08/09 flags need separate dependency audit. No claim that all historical optimizations are present or that any brush speedup is measured. E01 subdivision results do not qualify brush latency. Preserve this inventory for PORT54; no C++ changes.

## Historical evidence and release comparison — AUDIT06/07
Historical documents at BC2 source pin: BRUSH_SAMPLE_RUNS_20261023.md reports MSVC O2 exact expansion of 1,230,080 IDs, not brush latency; LAYER_PERFORMANCE_OPTIMIZATION_TRACKER_20261102.md records local commit, layer selection/strength and support index, with opt-in weight cache/region/skip stitch. POLYPAINT_PERFORMANCE_CHECKPOINT_20261115.md reports native L0–L4 integrity matrix PASS, regional Undo, 32 MiB retained staging, not released at that checkpoint. PP07_CONSOLIDATION.md reports V10 3301fed5121d L6 6,690,816 samples, 66 exact fingerprints and 28 extended Undo snapshots; Paint radius 90 45.58→34.87 ms, radius 180 98.59→79.27 ms, cumulative 802.032567→658.845733 ms (-17.85%); all brushes ~-0.75%, radius45 p95 worsened. PP01–PP07C fixed ON, topology OFF; no global promotion. AUDIT16_CONSOLIDATE03_UNDO_PERFORMANCE.md has no native timing evidence. Original archives not independently inspected.

Direct Git blob comparison: historical ref 09a16d4b8482200101cb30728881ca4524edf019 versus BC2 28ef5e143fea.

| File | Historical → BC2 | Result |
|---|---|---|
| paint_stroke.cc | 0b21cda82eecaf60d337fa8c32224161634e13a0 identical | Adaptive V1/V2 unchanged in this file |
| sculpt_sample_runs.hh | 679bf2379cb425c809c23d9a14cca4f741b66105 identical | exact builder retained |
| sculpt_layer_delta_smooth_v01.hh | 079a15c2d25b33947b806794bef6ce42a4eb601f → 61f5707f4d41e39ac5ea9eefa813677fcb3fdf12 | 523→695 lines, compact/reuse markers retained |
| draw_pbvh.cc | 7591d14bc18bda5583de0a520271142b69a8b964 → b1cf4a7afe5ccdf5caf6506347a93ff44a2e6e6d | 3106→3771 lines, shared index and compact retained, halo/avoid duplicate markers added |
| brushes/mask.cc | 0882aec9994bafab3fa76ff7f44b5b4920288673 → ce6751716cf62a8d2776fe77fed9b4145c6ad6b1 | 283→306 lines, Mask Direct flag new |

Identical blobs establish file identity, not complete call graph or preset identity. Changed files require semantic diff; line counts are not performance metrics. Five-file comparison only, not complete release ancestry audit. Freeze unchanged.

## AUDIT08 / AUDIT09A — Brush UI and Smooth dispatch
At 28ef5e143fea DNA_brush_enums.h:421ff retains adaptive flags in flag2; rna_brush.cc:3762–3810 exposes STANDARD/ADAPTIVE, pressure interpolation, uniform accumulation, adaptive spacing and stabilization. properties_paint_common.py:570–592 exposes controls in Sculpt; Draw/Draw Sharp/Clay/Clay Strips, SPACE and VIEW required, stabilization UI disabled with ordinary smooth stroke. paint_stroke.cc:59–76 enforces adaptive flag, SPACE and no scene spacing; uniform accumulation additionally requires absence of negative flag. Asset preset defaults not verified (guessed DNA_brush_defaults.h absent). Port54 must check flag collisions and versioning.

Smooth: rna_brush.cc:2831–2852 exposes Preserve Shape and NATIVE/CLASSIC/A3 solver choices; Classic and A3 explicitly experimental historical one-/two-ring CUDA. smooth_preserve_shape.hh reduces normal component by 80%, retains tangential component, guards nonfinite/near-zero normal; not volume preservation. smooth.cc:1035–1128 Grids dispatch tries Stable01 solver only under WITH_STABLE01_SMOOTH_WARP, then Delta Smooth, then optional T1539 Jacobi, then legacy. Jacobi requires explicit env=1 and nonempty node mask, caps additional float3 translation buffer at 64 MiB (not total scratch), joins read phase before writes per iteration, falls back on budget/empty; no lifetime/publication guarantee. Native default iteration order retained. CUDA binary inclusion and runtime eligibility not verified; do not promote based on RNA alone. No source changes.

## AUDIT09B/C — Shared brush cost and future research
Source pin 28ef5e143fea. sculpt.cc:10986–11086 CCG apply_translations skips zero deltas, collects exact dirty grids and ordered sample runs locally, merges under mutex subject to footprint admission; shadow capture before first nonzero store under grid lease. Nonzero delta is not necessarily a bitwise position change. Not universal writer coverage. pbvh.cc:1482–1581 clean-cache early return, full recalculation for dirty caches, local face/vertex and boundary normals otherwise, regional draw invalidation. draw_pbvh.cc:3358ff optional BLENDER_SCULPT_V4_COMPACT_AVOID_DUPLICATE=1 admission policy, no eviction of borrowed legacy buffers, partition/layout/identity checks; not default.

Draw/Clay/Clay Strips/Smooth LocalData respectively 4/4/6/8 vectors; TLS lifetime local to operation, persistent reuse across dabs not established. gather_grids_positions calls draw.cc:92, clay.cc:114, clay_strips.cc:218, smooth.cc:526. Theoretical per-sample payload of full primary arrays 32/32/44/56 bytes respectively (Smooth excludes adjacency indices); not simultaneous measured peak. Direct position access requires independent read/write and layer identity qualification. gather_grids_normals sculpt.cc:9971 copies from normal_grid_for_read. Exact position gather definition still unresolved.

sculpt.cc:10178ff common grid factors: hide/mask, clip, optional frontface, distances, radius, hardness, falloff, automask, texture. AUDIT03 extra scans gated by explicit flag. sculpt_automasking.cc:940ff and 1795ff: disabled returns nullptr; topology islands, conditional global factor/cavity/occlusion arrays; original normals when available, otherwise CCG normal provider; brush normal depends on symmetry pass and is not folded into cache; Draw Face Sets HR boundary freeze before first dab. One float array costs 4*N bytes, 30M samples ~114.4 MiB; not actual process peak. sculpt.cc:10835–10940 texture skips absent texture and zero factors; anchored normal-guided/geodesic area projection uses direct normal grid reads subject to extent checks; generic fallback. Existing comment warns sampling call not thread-safe; investigate implementation before changing parallelism, not proven race.

PORT54 research backlog (not BC2 release requirements): persistent bounded scratch, direct CCG read, selective factor fusion preserving FP order, direct normal reads, adjacency cache, texture transform reuse and thread safety, journal contention, sparse automask cache and protected-sample early rejection. Consolidate overlapping BR-PERF01–16 proposals into these families before implementation. Next audit end-to-end stroke/Undo/journal/normals/PBVH/Draw/layer commit, then layer cache and branch inventory. No native timing or upstream comparison performed in this audit; no production flags or C++ changed.

## AUDIT09D / 10A-B checkpoint
sculpt.cc:8356–8456 opt-in stroke profiler prepare/brush_symmetry/tear_fix/flush/callback; CPU callback not GPU completion. 4015ff typed Undo; sculpt_undo.cc:5310ff ensure_node newly_added only, parallel fill Mesh/Grids. sculpt.cc:4142ff Windows process/system memory calls; 7502ff initial sample unconditional even if logging disabled, >=1M base verts auto probe; measure overhead before change. 8307ff V05B and V18 exact env=1; V18 HR Multires and !supports_gravity, both exclude cloth/gravity/alt modes. draw_pbvh.cc:336–420 per-channel node dirty tags, 3207ff bounded compact halo with full invalidation fallback; not proven sub-node GPU uploads. multires_sculpt_layers.cc:2482 commit rejects stroke/filter/expand cache, delegates flush; compatible descriptor-only. 465ff support index default ON, identity layer/directory/count/level/UID, occupied descriptor checks, full support only lifetime probe; invalidation coverage open. multires.cc:2352–2645 Hot Delta Cache default ON unless first char 0, corrects historical opt-in status; optional bounded multi LRU exact1, default half general budget, explicit 0–8192 MiB; cache identity includes evaluated base fingerprint, layout, layer and support; parallel tangent transform on miss, pos+=delta*weight_delta on hit; mutex spans parallel work. Read-only context conditional. Native timings and repeated strength parity open. Next regional commit and selection/visibility. Freeze unchanged.


## AUDIT10C — Regional layer commit (2026-12-17)
Source pin: 28ef5e143fea, multires.cc.
- 1884–1907: LOCAL_COMMIT defaults on, but 18285–18315 passes false for independent layer coverage to layer_local_route; legacy control explicitly diagnostic. Do not promote by flag alone.
- 2835–2910: local solver rejects full positions, topology, dirty masks/hidden, mismatched levels/layout, ineffective layer, and regions exceeding half the grids. Lower-level path exists; PERF02 has narrower scope.
- 18421–18464: successful local publication can preserve live CCG; diagnostic observation failure does not invalidate committed master.
- 1314–1375: independent sparse prewrite excludes dense baseline, requires clean valid owner/view/layout; observation has authority=0. 1418–1510 binds recipe and layout/displacement/layer epochs; mismatch retires evidence. Never reuse layer witness as base evidence.
- 5500–5565: STABLE01 regional trial is rejection-only; potentially accepted trials require full oracle; mismatch disables prefilter.
- 18516–18844: global route uses disposable reshape, grid-major parallel composition and extraction; ordinary sparse branch exists. 18848–18961: regional domain witness stages selected native grids and compares against global result. Inspect full admission, kernel and publication before claiming parity or authority.
- 19371–19389: flush boundary and native CCG witness gate.
Decision: BC2 frozen; PORT54 priority candidate for regional commit, independent coverage, seam closure, transactional publication, CCG/PBVH preservation. No measured speedup or new native certification. Next REG01 inspect native staging implementation, then REG02–08 dependencies, equivalence, other layers, protection, rollback, undo and view invalidation.
