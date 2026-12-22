# ANGELO-AUDIT02 — Object / Viewport / Geometry
Date: 2026-12-22. Documentation only; no runtime changes.
User-approved priorities: Object Mode and viewport performance equal to Sculpt/Multires; native Retopology Remesher to port as independent operator. Audit whole Blender, not just sculpt. Preserve existing BSE optimizations; finish current audit before 5.4 integration.
## Evidence
Angelo repository https://github.com/call-me-sensei-app/angelo ; inspected code-search revision 23a6b4e141b350b1a7490892dfba37db2e1cce10. Changelog reports 3.2.1 / Blender 5.3.1. Not all documentation reads pinned to that revision.
| Candidate | Source anchor | Status |
|---|---|---|
| TransformFastLane | source/blender/depsgraph/intern/eval/deg_eval_transform_fast_lane.cc and .hh | source excerpts verified; opt-in pure transforms, fallback |
| Retained Draw | source/blender/draw/intern/draw_context.cc, draw_view_data.hh, DRW_render.hh; DEG_depsgraph_query.hh | source excerpts verified; per-view cursor, signature invalidation |
| Sparse recalc / incremental ID removal | source/blender/depsgraph/intern/depsgraph_build.cc, node/deg_node_id.hh, DEG_depsgraph_build.hh | source excerpts verified; fail-closed |
| EEVEE shadow/TAA reuse | source/blender/draw/engines/eevee/eevee_shadow.hh | source excerpt verified; benchmark pending |
| Subdivision uploads | tests/python/angelo_agent/test_blender_subdiv_uploads.py | test located; implementation delta pending |
| Cold MemFile Zstd | source/blender/editors/undo/memfile_undo.cc, source/blender/blenloader/BLO_undofile.hh | source excerpts verified; owned non-shared cold chunks, level 1; compare BSE payload compression |
| Retopology | source/blender/geometry/intern/retopology/, source/blender/editors/object/object_retopology.cc, source/blender/geometry/tests/retopo_core_test.cc | core and operator located; approved port target |
| Voxel memory guard | source/blender/blenkernel/BKE_mesh_remesh_voxel_estimate.hh | header inspected; atomic reservations; calibrate Windows |
| Bullet teardown | intern/rigidbody/rb_bullet_api.cpp; doc/angelo/rigid_body_teardown.rst | documented fix, source diff pending |
| UDIM / incremental baking | scripts/addons_core/angelo_agent/pbr_udim_stream.py, bake_maps_steps.py | Python excerpts verified; native Cycles changes not yet established |
| GPU pool / inactive scenes / lazy loading | CHANGELOG.md, doc/angelo/performance.rst | further inspection required; Metal-specific changes not directly portable to NVIDIA |
| Render Region | doc/angelo/render_region.rst | documented multipass preservation, source diff pending |
| GPU subdivision status | doc/angelo/gpu_subdivision_status.rst | diagnostic only, not a new GPU algorithm |
## Retopology
Documented held-out 42 cases each: Angelo 42/42, QuadriFlow 22/42, Voxel 42/42; median face-count error 4.1/16.2/1.7%; irregular vertices 8/8.7/42.6%; silhouette IoU .950/.913/.969; times 6.1/6.8/.1 seconds on shared Linux VM, not Windows performance claims. Angelo weaker feature recall and high-valence poles; possible bridging openings. Preserve original object, attributes and cancellation; test thin shells, open mouths, symmetry, topology and projection. Guided UI not established. GPU field implementation needs verification.
## Native qualification plan
Compare exact upstream 5.4 and BSE changes before cherry-picking. Use independent feature gates and baseline, single-feature and cumulative A/B tests. Preserve GPL notices and attribution. Do not copy agent UI unnecessarily.
Windows RTX 3080 10 GiB, ~32 GiB RAM. Test 1/5/10/25/50/100M vertices (100M experimental, stop safely under memory pressure), single dense object and many objects, shared mesh instances, modifiers, shape keys, Multires layers, multiple windows/scenes. Measure frame-time p50/p95/p99, CPU/GPU timings, peak RAM/VRAM, uploads, graph evaluations, cache hit/invalidation, correctness and image equivalence. Exercise orbit/pan/zoom, transform, select, hide/unhide/local view, duplicate/link, delete, mode changes, modifier changes, undo/redo, save/reload and scene/view-layer switching. Include Workbench and EEVEE; Vulkan/OpenGL as supported. No speedup claimed before measurement.
## Continuation
1. Freeze upstream revision and enumerate complete diffs and dependencies, including upstream overlap.
2. Port independent Retopology and voxel guard on isolated branches after release audit gate.
3. Prioritize retained draw, transform lane, sparse recalc, incremental removal and subdivision upload; test fallback and invalidation under BSE ownership/Undo.
4. Inspect memory, Cycles, baking, texture, IO and GPU backend changes; coordinate XPERF and BAKEMASTER01.
5. Publish native results and admission decisions; no default enablement without qualification.
Blockers: commit keyword searches returned no results; source searches work. No full source diff, compilation or native benchmark yet. No runtime code changed.
