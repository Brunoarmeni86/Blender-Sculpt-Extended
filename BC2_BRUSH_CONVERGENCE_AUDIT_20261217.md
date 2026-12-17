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
