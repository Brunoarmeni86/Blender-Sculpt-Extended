# FULL BSE CONVERGENCE — CONV00 — 2026-12-12

User-approved recovery of historical production features and optimizations, independent of FIX02 and Blender 5.4 migration. Base 361abc4c6c830cef81088fc4953ddbbe53566430, CI 48891767386 success (standalone/shadow checks, not full Windows qualification). Do not alter FIX02, previous installations or port54 branches. No blanket merges.

References: PORT54_SCULPT_MESH_REMESH_FEATURE_AUDIT_20261212.md at 47c849fdd201a34e7e7fabe2ec4213c28f8a8c17; historical snapshot inventory run 48905122213 (136 refs); current tests/STABLE01_CLEAN_BUILD_XPERF_ROADMAP.md and STABLE01_CLEAN_FIX02_FP32_FIRST.md. Snapshot/ancestry evidence does not establish feature or runtime equivalence.

| Lane | Recovery scope | Initial status |
|---|---|---|
| CONV01 | Ordinary Mesh Sculpt V2 sparse journal, V3 normal caches, adaptive stroke, V4 compact draw | V2/V3 and adaptive source documented; V4 opt-in, position/normal only. Audit actual default paths and channel coverage. |
| CONV02 | PBVH, draw uploads, shared indices, CPU/GPU memory | Historical integrated and experimental paths; verify actual uploads and ownership. |
| CONV03 | Arbitrary symmetry planes, topology/surface/Multires/mask symmetry, pivot and guided protected remesh | Python modules present; distinguish local BMesh protected remesh from true volumetric OpenVDB. Compare f35df76e0772 one divergent commit, exact mask/topology/attributes and UI. |
| CONV04 | HR Polypaint, Mask, Face Sets, visibility, HR Mask Extract | Historical implementation; check actual active paths, avoid dense copies, independent channel authority. |
| CONV05 | Undo/Redo, parallel compression, bounded scratch | Historical implementation; exercise Mesh, Dyntopo, CCG separately. |
| CONV06 | Smooth Very Strong Classic/A3, Preserve Shape, ordinary Smooth | Classic/A3 standalone bridge historical pass, native strokes/CPU/GPU/fallback and packaging unqualified. No silent Multiscale substitution. |
| CONV07 | Sculpt Layers, strength/drivers, Preserve Other Layers, bake visible/hidden, shape keys, export | Verify persistence and native UI; ZBrush export branch 51 divergent commits, not proof of missing functionality. |
| CONV08 | Remaining qualified XPERF S02–S08, scratch, regional journals, prepared evaluator, sparse storage | Reconcile existing source and operational switches; no diagnostic-only promotion. EXTREME virtual core is research, separate. |
| CONV09 | Other historical production tools, advanced baking, Surface Draw, GuidedQuad | Inventory only; distinguish standalone/prototype from production tools. No blanket promotion. |

Explicitly excluded: physical brushes, experimental deformation/Draw Transport recovery, new virtual-core architecture. Existing code may remain for provenance; do not activate or import excluded paths. Audit existing default startup flags, including historical Draw Transport activation, before any removal; avoid changing existing files or unrelated user workflows without regression evidence.

Historical ancestry: 50a305d73447 and 7f7c30cd2203 are ancestors; 55d549ff7bad has 18 divergent commits, f35df76e0772 has 1, ee766c74199d 51, 5dbcabad15ae 62, 3bbf05f1ab08 73. These numbers are lineage only, not code completeness.

## Required ledger per feature
Record pinned historical and current source locations, exact symbol and caller, compiled target and runtime admission/default, observed behavior, fallback, independent tests, trace-off p50/p95 and peak RAM/VRAM where relevant, and explicit final decision. Distinguish source presence, compiled presence, opt-in, default, native correctness and measured performance. Do not invent a global completeness percentage.

## First implementation gate
CONV01: inspect pbvh.cc dirty journal and normal cache, draw_pbvh.cc compact gate and unsupported attribute fallback, paint_stroke.cc adaptive weighting and symmetry. Inventory actual source call sites and compare historical blobs, then add narrow regressions before enabling any default. Color bitmap is not sparse journal. Do not confuse upstream local normals with BSE fast return. Baseline Mesh with no Multires, Dyntopo, CCG separately; Draw/Clay/Smooth/Mask/Face Sets/Polypaint/Hide and Undo; compare geometry/channel bits, redraw and timing on identical scenes. If evidence unavailable leave flags unchanged.

Every source patch must preserve authority, fallback, protected samples, serialization and numerical tolerances. Compare same binary controls and exact native build receipts; compile cumulatively only after reviewing a coherent source block. Retain all backend Release settings, verified dependency provenance, existing XPERF and FIX02 gates. CONV00 is documentation only, no code changes or native certification.
