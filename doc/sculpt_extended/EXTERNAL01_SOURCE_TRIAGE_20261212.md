# EXTERNAL01 — source triage, 2026-12-12

Status: read-only targeted source/document inspection and Git ancestry checks; no native patches, builds or benchmarks. Branch is isolated from CLEAN/FIX02.

## Pinned sources
- BSE FIX02: 361abc4c6c830cef81088fc4953ddbbe53566430 (fix/stable01-clean-staged-equivalence).
- Angelo release 2.4.0: d10dbd620bf402987c5c112574bd4bf80047216d. Its commit identifies Blender upstream d76c863a8a2d6d34d4d0e4efff0c03ea88d36981. GitHub compare of that pair returned 404; release snapshot vs upstream needs actual tree/blob comparison, not release-parent diff. Search hits for undo/depsgraph/workbench/remesh were upstream PR commits, not proof of Angelo-specific optimizations.
- Sculptcore: ed86efb93f56c481d29bce39a5b014fda86ce27f (MIT).
- SculptForge: abb16e93da533499e3984e240a5a2f85bcbad743 (FocusDetail.h GPL-3.0-or-later).
- Sculta: c8e10bdbbe44dae6b3c7df70f66eb10a92963fb7 (GPL-3.0 repository).
- OpenSubdiv Bfr/Far/Osd: https://opensubdiv.org/docs/bfr_overview.html and https://opensubdiv.org/docs/osd_overview.html; installed BSE library version and exact API still to verify.

## Existing work, no duplication
Read previous BSE COMPARATIVE_AUDIT_SCULPTFORGE_ZBRUSH_FORUMS_20261104.md, PBVH_DRAW_54_MEMO_20261106.md (migration/blender-5.4-alpha), XPERF_CONVERGENCE_AUDIT_20261207.md (experiment/xperf-s300-extreme), STABLE01_CLEAN_FIX02_FP32_FIRST.md (FIX02). Existing immutable page store, recovery contracts, sparse journals, normal tiles, OpenSubdiv asset reuse are starting points, not proof of production residency. FIX02 versus xperf-s300-extreme compare: 33 ahead, 462 behind, 28 files in merge-base diff, including multires.cc, pbvh.cc, subdiv_ccg.cc and journal/normal tile headers. Compare is not direct tree equivalence. No blanket merge.

## Candidates in execution order
1. SC01: Sculptcore source/subdiv/multires_tuning.cc inspected. Separate grid leaf and draw-node sizing, scale draw triangles approximately with square root of total triangles, bounded settings; materialized-slot settings explicitly lack benchmark backing. Port only independent sizing policy as experiment; existing BSE PBVH ownership and layout unchanged. Sweep per-level grid/leaf/draw work, node visits, dirty samples, upload bytes, RAM/VRAM, p50/p95. Do not copy external constants as universal optimum.
2. SC02: Sculptcore source/subdiv/multires.h inspected: canonical grids, materialized mesh LRU, bit-identical skip on writeback, derived generation, separate pending downward propagation per channel, undo switch without propagation, restriction vs least-squares refit. Adapt the residency/dirty-generation idea, not displacement pyramid or wholesale solver. Existing BSE High/Axis/Low, master identities, protected layer closure, independent oracle and Undo lifecycle remain authority. Never rely on stale pointer or key identity. No new second master.
3. SF01: SculptForge src/core/FocusDetail.h inspected at pin. Prototype off by default; camera/brush-based promotion, time and memory limits, dirty tile parking and promotion before writes or undo. Coarse representation must never become BSE edit authority; start with exact derived cache and prefetch only; no quantization or new serialization. Its current design scans all tiles for scoring and uses triangle microgrids, unlike CCG. Benchmark scoring itself. Prior BSE audit covers MicroStore, MicroSculpt and renderer, not re-audited here.
4. OS01: Bfr lazy per-face limit evaluation vs existing reused Far/Osd evaluator. Build read-only harness with same PTEX coordinates, crease, boundary, UV, extraordinary corners, derivatives; compare exact raw output where current contract requires it, otherwise keep existing path. Measure asset build and evaluation separately, no production substitution.
5. AN01: Angelo source provenance and upstream tree compare blocked by 404. Fetch exact upstream ref separately, enumerate changed native blobs in depsgraph, blenkernel undo/memfile, draw, GPU, sculpt and remesh; distinguish upstream fixes and project-specific changes. Scene-scale benchmark does not imply single dense sculpt improvement. No importing until provenance established.
6. ST01: Sculta crates/sculta-core/src/features.rs inspected: planar regions, cylinders, axial symmetry and opposite-wall thickness reports. Candidate geometric diagnostic or plane fitting reference, not new sculpt engine. No Rust runtime required; do not copy f64 storage or relax BSE precision.
7. SF02: density-invariant Smooth (SculptForge README 0.16.7 claim; kernel not yet isolated). Compare with existing Smooth Very Strong and SCP V04 before porting. Test identical physical smoothing at different densities, boundaries, mask/visibility, layer isolation, seams and volume loss. No iteration-only speed claim.

## Gates
No physical brush or experimental deformation port. FP32-first with current FIX02 numeric reference retained until exact qualification, no new mandatory dependency. Native A/B using same binary flags, same driver/scene/brush inputs, L4-L7 subject to memory preflight; track load/level switch, brush CPU, CCG, PBVH, uploads, frame latency, undo, memory peak. Exact protected channels and layer persistence, save/reopen, hidden faces, symmetry, seam closure and fallback. Enable by default only after native parity and reproducible benefit. File-level license and attribution check before source import; GPL-3.0 compatibility is not automatic for every dependency. No code copied here.

## Links
https://github.com/call-me-sensei-app/angelo/commit/d10dbd620bf402987c5c112574bd4bf80047216d
https://github.com/joeedh/sculptcore/blob/ed86efb93f56c481d29bce39a5b014fda86ce27f/source/subdiv/multires.h
https://github.com/joeedh/sculptcore/blob/ed86efb93f56c481d29bce39a5b014fda86ce27f/source/subdiv/multires_tuning.cc
https://github.com/islandmed/SculptForge/blob/abb16e93da533499e3984e240a5a2f85bcbad743/src/core/FocusDetail.h
https://github.com/wrong-nebula/sculta/blob/c8e10bdbbe44dae6b3c7df70f66eb10a92963fb7/crates/sculta-core/src/features.rs
