# Sculpt Extended — 5.4 Master Porting Memo
2026-11-28 | Codex handoff | Documentation only, no source port or build certified.

## Authority and provenance
This memo supplements [migration start](MIGRATION_54_START_20261125.md), [master roadmap](MASTER_ROADMAP_CODEX_20261108.md) and the [performance preservation contract](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/03f1ea00dab3d4926d1477d8183491906418083f/doc/sculpt_extended/MIGRATION_54_PERFORMANCE_PRESERVATION_20261106.md). Do not supersede their safety contracts. All three existing migration branches are preparation/source inventories, NOT compiled 5.4 ports.
- Authoritative distributed baseline: v5.2.3-sculpt-extended-20261104, 09a16d4b8482200101cb30728881ca4524edf019.
- Experimental V30B3 source: 6aac2da6b01481fd71b83132882e6ee4e1193bfc.
- main snapshot in prior memo: cd1ecee302c1ef85113a524fab46802d88bfe372.
- Official pinned 5.4 alpha: https://github.com/blender/blender/commit/668b05cf77f45b0b599d9aab730f30efd28e7705 (version verified in prior memo, not independently reverified today).
- Prior upstream ref creation failed HTTP 422; fetch object from real Git checkout using prepare_migration54.ps1, verify version and publish only explicitly. Create actual port branch from upstream, never rename 5.2.3 as 5.4.
- Prior compare: V30B3 752 ahead/59 behind main; 545 ahead/4 behind release migration branch. These are historical ancestry counts, not feature counts. Recompute locally.
- Review scope today: branch listings, PR descriptions and selected technical documents, not exhaustive source diff or local unpushed changes. No build/test run today.

## Inventory and disposition
KEEP means preserve behavior after verification; ADAPT means reconcile with upstream; CANDIDATE means isolated, not default; BACKLOG means not delivered. Every row requires exact source SHA/file/flag/test evidence before promotion.

| Module | Inventory | Disposition / evidence |
|---|---|---|
| Native Sculpt Layers | L0/HR deltas, sparse implicit zero, REC, strength including zero, animated strength, visibility, groups, merge, bake visible to base preserving hidden, hidden layer handling | KEEP; release + PR4; audit hidden-layer branch separately |
| Multires detail | low/high transport, detail transfer, topology binding, low-level smooth HR reference, layer isolation, preserve nonactive layers, layer-aware CCG writeback | KEEP/ADAPT; checkpoint docs, fix/preserve-other-layers-smooth-contract-v01 |
| Edit topology | stable one-based corner identities, cyclic neighbor checks, base interpolation, sparse remap, new ambiguous corners zero, save/render synchronization | KEEP/ADAPT; PR1 candidate; test topology changes |
| Structural safety | Apply Scale, Join, duplicate, conversion, apply modifiers, merge errors, undo mode boundaries, CCG authority, first stroke | KEEP; distinguish supported/blocked; do not reopen old bugs without reproduction |
| HR Face Sets | high-res extraction, visibility/isolation, masks, detail transfer, sparse selection | KEEP validated portions; PR4; HR extraction experiments separate |
| Polypaint HR | master max resolution, cage projection, multiple attributes, Paint/Blur/Smear, masks/hidden samples, blend modes, wet mix/persistence, Fill toolbar and undo | KEEP/ADAPT; Nov15 and Nov19 checkpoints; final no-cap Paint compile-only |
| Polypaint performance | rectangle staging, parallel init/projection, sparse exact regional Undo, one-bit coverage, 32 MiB staging cap, local validation, interior seam bypass, exact sample reads, avoid neighbor graph/sort for Paint | CANDIDATE with runtime evidence for earlier versions; no claim final cap removal runtime tested |
| Layer performance | metadata-only selection, local strength delta, zero transition, occupied grid index, local commit, cached frame/tangent solve, parallel publish, RAM budget/hysteresis, bounded delta cache | KEEP validated; tracker Nov2 and performance contract; distinguish opt-in flags |
| Layer multicache | up to four hot payload indices, matching invalidation, bounded eviction | CANDIDATE; Nov15 small fixture runtime pass; verify actual source availability, >4 layers, large mesh, Undo/save |
| Undo | local same/cross-level, anchor, async memory accounting B06, B07 animated strength avoids stroke commit/REC loss, native Polypaint regional undo | KEEP/ADAPT; PR4 and checkpoints; memfile bottlenecks historically present |
| Shape keys | SHAPEKEY_SUPPORT_CACHE_V2_1B, SHAPEKEY_BROAD_FAST_V271 | ADAPT with invalidation and topology tests |
| Viewport | dirty nodes/normals/bounds, compact mesh node data, Multires geometry buffer, local attribute uploads, sparse blocks | ADAPT; compare upstream PBVH drawing before replacing; never blindly transplant old cache |
| Stroke | Adaptive Stroke V1/V2, controlled accumulation, Draw Transport V06 user reference, V07 experimental | KEEP/ADAPT; PR5 archive is not native integration proof |
| Surface transport | anchored projection V1–V5.3, geodesic, normal guided, transport V4, UV preservation, Smooth Very Strong/A3/C9, Delta Smooth Coarse | audit branch-only variants; retain validated A3/Very Strong, C9/UV boundary and thin support issues open; no blanket merge |
| Pose/transform | reference frames, gizmos, regional falloff, cached weights, detail transport, partial symmetry | KEEP validated; Quick Pose/posed symmetry incomplete; issues 6,12–15 |
| Remesh | masked surface split/collapse, symmetry remesh WIP, protected gradient target | CANDIDATE; m=1 exact protection, m=0 full remesh, continuous intermediate; not voxel remesh |
| Bake | Multires Normal/Vector HQ CPU, conservative UV edge coverage, 4x4 sampling, Cycles tangent frame, UDIM checks | ADAPT; PR2 candidate; compare normal/vector and seams separately |
| Texture paint | Surface Draw branch, Polypaint undo, upstream experimental 3D Texture Paint | separate from HR Polypaint; audit branch-only changes |
| ZBrush exchange | Multires layer export branch | audit independently, no release claim |
| UI and assets | unified startup, shareable UI, layer controls, brush assets, custom gizmos, conform paths | audit release and branch-only assets; preserve shortcuts |
| Physics | XPBD CPU reference, Grab V12–V14, V15 native brush assist, V16 dense symmetry/CUDA, Warp optional, granular/volume proxies | CANDIDATE; PR21/23/24; CPU oracle and exact native factors; Multires writeback separate |
| Physical engine V25–V33 | continuous stroke, contact reach, thin support, volumetric preview, D11 hybrid and recovery | CANDIDATE; PR25/26; archive obsolete generations |
| Artistic engine | D11.10–13 standalone response/dose, D12 dedicated Clay Buildup/Flesh Flow, D13/D15 research | CANDIDATE; PR27/28 not production; prioritize usable dedicated brushes, Clay Strip and Very Strong; no forced solver selector |
| Future | MicroDetail, Adaptive LOD, NanoMesh, full posed symmetry, graphic mask engine, global self-collision, persistent plasticity, swept PBVH | BACKLOG or partial prototypes; do not label implemented |
| Independent | GuidedQuad, Mesh Wrap, Photo Sculpt, Photogrammetry, Unified Modeling | independent projects; no merge into core by default |

## Historical evidence (not universal, rerun)
Performance contract: low-level Smooth second-stroke commit 58.8 s -> 30.8 ms; cold/hot commit 161.8/107.4 ms; working set 23/15 GB and private 39/29 GB in specific tests; local transform commit 395.439 ms, historical Polypaint memfile Undo 58.3 s. Dense Strength 3291 vs 3228 ms did not show improvement. Progressive first commit 342.6 vs 161.8 ms regressed.
Nov15 Polypaint runtime candidate: L0-L4, >1M samples, masks/hidden, multiple attributes, exact Undo/Redo, budget abort; save/reopen on regional Undo checkpoint. Nov19 first dab 5.74 -> 4.38 ms; calculate 0.17–0.19 -> ~0.12 ms before final cap removal. CUDA/OptiX compiled, rendering runtime not tested.
Nov15 multicache: 2 BUILD + 14 HIT vs 16 OFF, 0.1862 vs 0.2297 ms mean on tiny fixture, noisy. /Z7 workaround for stale PDB, not clean distribution.
Do not enable rejected progressive cache, hot-path legacy compaction/migration, or unvalidated skip-stitch. Do not equate opt-in with shipped.

## Execution gates
0. Read AGENTS.md and prior memos; local git fetch exact upstream and release refs, inspect clean worktrees, verify version, compile stock 5.4 with independent VS2022 toolchain/cache/install. Preserve existing binaries. No force push.
1. Inventory all custom changes against true upstream merge base; compare release, main, V30B3 and every divergent feature/checkpoint/physics branch. Use git log --left-right --cherry-pick, git diff --name-status and patch-id; include assets, build flags, tests, local unpushed changes with user help. Produce machine-readable matrix: module, SHA, path, flag, dependencies, evidence, keep/adapt/replace/retire, upstream counterpart, regression fixture. Never cherry-pick whole divergent history.
2. DNA/RNA/versioning + persistence; native layers and sparse storage; CCG ownership and topology; data integrity gates before performance tuning.
3. Local commit, strength, undo, HR Polypaint/Face Sets and detail. Preserve validated performance at every step. Port bake independently.
4. PBVH/draw audit: official https://projects.blender.org/blender/blender/issues/160654 and related #159614 #162144 #162959 #163244 #163926 #164606 #166061. Verify actual merge status and pinned source, not proposal titles. Adopt upstream shared buffers/MDI/culling where available; test custom attributes, dirty ranges, normals and seam ownership. Separate GPU brush compute from drawing. No mandatory Warp.
5. Pose/gizmos/symmetry/remesh issues 12–15, adaptive stroke, UV/transport/smooth, UI/assets. Reproduce current bugs rather than assume old fixes failed. UV fixture: identical A3/C9 strokes, UV on/off, per-corner seams, lost normal/tangent movement, thin features and overlap.
6. Physics in separate opt-in branch after core: compare native vs CPU/GPU, zero influence exact bypass, persistent stroke dose, masks, Undo-covered writes, finite results, cancellation and CPU fallback. Dedicated artistic engines only after runtime/artist validation; archive prior variants.
7. Future LOD/MicroDetail/NanoMesh on validated 5.4 core; shared stable surface address/typed fields/transaction contracts as in migration start. Unified Modeling stays parallel and independent.

## Acceptance matrix
A = distributed Nov4 5.2.3; B = ported 5.4; C = stock pinned 5.4; optionally D = current experimental 5.2.3 to isolate later improvements. Compare same hardware/driver, scenes, brush, flags and level. 100k/1M/10M/60M samples where feasible; 100M+ separate stress. At least five repeats, cold/warm, p50/p95, first dab, commit solve/publish, Undo, mode/level switch, FPS/frame time, CPU/GPU, upload bytes, RAM/VRAM, rebuild count. +10% median/+15% p95 investigation triggers, not approved tolerance. Data loss, seams, incorrect Undo, spikes, mask violations block promotion. Save/reopen on copies, no stock roundtrip guarantee. Distinguish source, compile, standalone tests, Blender runtime, artist validation, release. No stable merge or release without approval.

## Source index
- [PR1](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/pull/1), [PR2](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/pull/2), [PR4](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/pull/4), [PR5](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/pull/5)
- [PR21](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/pull/21), [PR23](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/pull/23), [PR24](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/pull/24), [PR25](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/pull/25), [PR26](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/pull/26), [PR27](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/pull/27), [PR28](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/pull/28)
- [Layer tracker](LAYER_PERFORMANCE_OPTIMIZATION_TRACKER_20261102.md), [multicache](SCULPT_LAYER_MULTICACHE_CHECKPOINT_20261115.md), [Polypaint Nov15](POLYPAINT_PERFORMANCE_CHECKPOINT_20261115.md), [Polypaint Nov19](POLYPAINT_CHECKPOINT_20261119.md), [physics GPU spike](PHYSICS_BRUSH_GPU_MULTRES_GRANULAR_BRANCH_20261122.md)
- Branch audit anchors: checkpoint/pre54-sculpt-gpu-20261111, checkpoint/pre54-strength-validated-20261110, checkpoint/optimized-20261028, checkpoint/stable-20261027, checkpoint/adaptive-commit-foundation-20261102, checkpoint/draw-transport-freeze-20261018, feature/pre54-symmetry-remesh-fixes-v01, feature/native-multires-hidden-layers, feature/zbrush-multires-layer-export-v01, feature/sculpt-isolated-smooth-v01, experiment/delta-smooth-coarse-v01, integration/xpbd-v12-polypaint-20261119.

Next action: actual upstream import and full local inventory, then stock build. This memo is a consolidated planning index, not an exhaustive commit-level audit.
