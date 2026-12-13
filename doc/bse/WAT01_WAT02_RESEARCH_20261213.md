# BSE WAT01/WAT02 — independent feasibility research (2026-12-13)

Base: f52551c7fc3eacd67a0884106f939ee04a2df1d4 (integration/full-bse-convergence). Isolated research branch; no production changes and no merge. Target future Blender 5.4 migration after stable qualification.

## Sources and license
- https://github.com/Leonxlnx/watershed/blob/main/src/world.py (terrain tiles, 2:1 balancing, reusable topology, camera trajectory)
- https://github.com/Leonxlnx/watershed/blob/main/src/hydrology.py (coarse-to-fine weighted stream function, not a residual-correcting multigrid)
- https://github.com/Leonxlnx/procedural-fire/blob/main/src/sim.js (MIT, actual V-cycle with restriction and prolongation, pressure solve)
- https://projects.blender.org/blender/blender/issues/160654 (upstream PBVH drawing design; avoid duplicate GPU culling/batching work)
- https://github.com/Leonxlnx/procedural-alpine-lake (no detected license; algorithmic study only)
- https://github.com/Leonxlnx/verdant-forest (no detected license; algorithmic study only)
- https://github.com/Leonxlnx/open-water (README says MIT code, audio separate; verify exact files)
- https://github.com/Leonxlnx/room-at-dawn (MIT; per-vertex irradiance bake)
- https://github.com/Leonxlnx/shanshui (MIT; 2.5D ink painting and deterministic composition)
- https://github.com/Leonxlnx/golden-temple (MIT; deterministic procedural scene)
- https://github.com/Leonxlnx/napali (MIT; procedural environments)
- https://github.com/Leonxlnx/halo-above-the-clouds (license metadata NOASSERTION; verify per file)
No third-party source copied. Verify specific revision, license and provenance before future port.

## WAT01 adaptive draw
Existing BSE source/blender/draw/intern/draw_pbvh.cc at base already has shared_grid_tri_indices_, separate coarse IBOs, create_tri_index_grids and create_lines_index_grids with binary display_level = do_coarse ? 0 : key.level. draw_sculpt.cc already has visible_nodes and overlay-aware filtering. Extend existing cache/selection, not duplicate.
Stage A: compute draw-only per-grid levels from projected geometric error, view, stroke proximity, silhouette, attribute and visibility requirements. Use actual CCG adjacency including rotated seams, not spatial AABB neighbors. Balance to 2:1; handle corners and boundaries. Use hysteresis, full resolution when metadata unknown.
Stage B: independently generate crack-free transition indices, preserve winding and avoid degenerate triangles; verify edge/corner combinations, face sets, mask, hidden quads, polypaint, flat shading and wire overlays. Fail closed to full resolution for unsupported cases.
Stage C: reuse topology-only IBOs keyed by level, transition flags, visibility/layout and device lifetime. A dense VBO remains initially; triangle reduction is not VBO memory reduction. Only after parity introduce compact derived VBOs.
Stage D: separate per-view LOD state and authoritative generation; publish/invalidate caches after geometry, visibility, layer, undo, topology or device changes. Brush raycasts and writes stay on full authoritative CCG/PBVH. No persistence of derived data. Compare upstream 5.4 design first.
Synthetic local probe: 32x32 regions, max level 6, radial selection, promotion until neighbor level difference <= 1. 8,388,608 full triangles vs 690,560 estimated adaptive triangles, -91.77% before seam topology. Finest region preserved. No GPU/render/quality benchmark.

## WAT02 hierarchical solver
Start with separate experimental solver for large-radius Smooth Very Strong. Define operator and boundary conditions matching intended smoothing semantics. Positive definite screened Laplacian where suitable; restriction/prolongation preserving constraints and coarse/fine identity; residual-correcting V-cycle, with deterministic reference and convergence threshold. Preserve mask/face set barriers, symmetries, disconnected components, thin surfaces, active vs other layer authority. Avoid coarse shortcuts that bridge unrelated surfaces. Keep full-resolution transaction and fallback. Never replace local brushes indiscriminately.
Independent NumPy Poisson probe: zero Dirichlet boundaries, analytic discrete reference, float64, 3 pre/post weighted Jacobi sweeps, full-weighting restriction, bilinear prolongation, 100 coarsest sweeps. Relative L2 residual after 10 V-cycles: 65x65 4.7594e-9; 129x129 7.4022e-9; 257x257 8.2977e-9. 60 fine Jacobi sweeps: 0.29738, 0.66943, 0.90185. Different total computational work; no speedup claim. Not a CCG or Blender test. Prototype SHA256 8450674eec2567b4dfeb354785925873a6cd731dafcf968978e8ecbf24aebefc.
Next: reproduce actual native Smooth reference on CCG with masks and layer tests; compare residual, displacement, boundary, memory, CPU/GPU timings. Evaluate FP32 with appropriate normalization and mixed residual checks only as needed. Native build, CI, and GPU qualification pending.

## Other author candidates
Prioritize procedural-fire (multigrid and GPU compute), procedural-alpine-lake (shader specialization, GPU budget, erosion), verdant-forest (instancing and LOD), room-at-dawn (baking), open-water (FFT and normal-to-BRDF LOD), shanshui (NPR). Keep environment generators, procedural simulation and rendering research separate from stable BSE integration.
