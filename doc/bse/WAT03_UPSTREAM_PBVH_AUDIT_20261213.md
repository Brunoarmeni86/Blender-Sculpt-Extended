# WAT03 — upstream PBVH drawing audit, 2026-12-13

Research only, no production changes. Read official design and code from the GitHub mirror pinned to upstream main 19b49268ac05cb5f3acdecb16927c0342a6836f8 (2026-12-12 09:43 UTC).
- Design https://projects.blender.org/blender/blender/issues/160654
- Prototype https://projects.blender.org/blender/blender/pulls/159614 (closed; benchmark not final)
- Shared buffer refactor 63250e3a1f (2026-10-15), PR 162144; Dyntopo range reclamation fix 3ecb76132d, PR 165239.
- Earlier MDI attempt https://projects.blender.org/blender/blender/pulls/162959 (do not assume merged)
- Meshlet design https://projects.blender.org/blender/blender/issues/163926 and PR https://projects.blender.org/blender/blender/pulls/164606 (open in indexed snapshot).
- Occlusion design https://projects.blender.org/blender/blender/issues/166061; WIP sculpt meshlets PR 166181.
- Source https://github.com/blender/blender/blob/19b49268ac05cb5f3acdecb16927c0342a6836f8/source/blender/draw/intern/draw_pbvh.cc
- Allocator https://github.com/blender/blender/blob/19b49268ac05cb5f3acdecb16927c0342a6836f8/source/blender/draw/intern/draw_pbvh_allocator.hh
- Submission https://github.com/blender/blender/blob/19b49268ac05cb5f3acdecb16927c0342a6836f8/source/blender/draw/intern/draw_sculpt.cc

## Actual source comparison
| Ref | SHA | shared GPU range allocator / IBOFamily in draw_pbvh.cc | BSE shared_grid_tri_indices_ | coarse/fine binary |
|---|---|---|---|---|
| upstream main | 19b49268ac05 | yes | not observed in inspected markers | yes |
| migration/blender-5.4-alpha | e92c1207f4a3 | not observed | not observed | yes |
| migration/blender-5.4-alpha-release-baseline | 03f1ea00dab3 | not observed | yes | yes |
| integration/full-bse-convergence | f52551c7fc3e | not observed | yes | yes |

Upstream has RangeAllocator with first-fit free range reuse, deferred adjacent range merge and high-water growth, Buffer with per-node offsets/sizes/acquired/dirty bits, one shared vertex allocation layout and IBOFamily for coarse/fine triangles and lines. IBO growth copies old data on device and rebuilds subranges. Dyntopo internal nodes are processed to release retired leaf allocations. Source still emits per-visible-node SculptBatch and uses CPU frustum culling in draw_sculpt.cc. Thus shared allocation is actual code; full sculpt MDI / meshlet culling / Hi-Z not demonstrated by this checkout. Binary coarse display still in current main. A shared whole-object buffer is not necessarily lower payload bytes than repeated local patterns; test BSE shared topology vs upstream packed indices.

## Migration order
UPB01: establish a new pinned upstream baseline, preserve existing migration refs and FULL/FIX02. Audit changes between old/new baselines by subsystem. No blind cherry-picks of stale WIP.
UPB02: port existing BSE attribute generation and conservative invalidation into upstream ranges, including layer edits, Polypaint, Face Sets, hide/mask, wire/flat layouts, original/evaluated data and device lifetime. No duplicate geometry authority.
UPB03: validate split/rejoin and visibility/undo/redo/Separate under range reuse; test bounds and checked byte/element conversions, GPU limits, fragmentation, delayed submission, buffer growth and all batches borrowing old storage. Inspect potential narrowing in RangeAllocator::optimize_merge/validate (int last_value vs int64 ranges) as a review candidate, not confirmed defect.
UPB04: adopt final upstream MDI and meshlet designs only after verifying landed revision; preserve resource identity, material/view buckets, shadow/probe correctness, batch ownership. No reliance on camera-only culling for picking or editing. GPU culling fallback.
UPB05: WAT01 derived per-view multi-level CCG drawing, seam-aware, exact overlays or full-resolution fallback; keep sculpt master independent. Evaluate sparse compact representations only after parity.
UPB06: native benchmark on RTX 3080, Vulkan/OpenGL if supported, Workbench and EEVEE, L4-L7, view rotation, small/large brush, overlay, sculpt layer toggles, hide/reveal, Undo/Redo, Dyntopo, separate, repeated GPU range growth. Record p50/p95 frame and stroke latency, CPU/GPU timing, resident/peak VRAM/RAM, upload bytes, actual draw commands, visible/culled triangles and image/attribute parity. Compare stock upstream, frozen BSE and rebased BSE using identical fixtures.

Prototype !159614 June 2026 reported on its fixture EEVEE Vulkan 10.981 -> 18.960 FPS, Workbench Vulkan 40.913 -> 76.892 FPS, Workbench OpenGL 72.639 -> 110.582 FPS, EEVEE OpenGL 18.948 -> 15.141 FPS. These are historical experimental numbers with known normal/attribute issues, not BSE or final 5.4 measurements. No native compile or benchmark performed in this audit.
