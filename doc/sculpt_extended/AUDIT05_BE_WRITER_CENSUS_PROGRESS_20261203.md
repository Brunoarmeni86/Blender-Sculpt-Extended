# AUDIT05-B–E — Writer census and integrity review, progress checkpoint
2026-12-03. Reviewed source pinned at aa8c4a1fab2cc4c44a8c6d38afdfb3cbe682d84d on audit/t1539-sparse-prewrite. Documentation only; no runtime, launcher, release-gate or roadmap changes. Current native campaign remains pinned independently at 2f3f665df0927289558924cae70feec170c886eb per AUDIT04H. The newly supplied T153_AUDIT04_CAMPAIGN_20261203_225912.rar is not analyzed in this report; no native result inferred from filename. Prior standalone CI 47213553960 succeeded; AUDIT04H records 69/69 standalone C++ cases, 12 E1 cases. Not full Blender compilation or new native validation.

## Priority and scope
Finish T153.9D3/D4/E1/E2/E3 and T153.10 before production release; retain full baseline and no sparse authority until all gates pass. Audit in parallel as read-only work. Then complete retrospective audit, address critical issues, prepare a Stable 1.0 release candidate and native artist validation. Future performance design (T153.11 transitions, T16 incremental Undo etc.) remains a proposal, not an approved runtime change. Findings below are static code observations or conditional risks, not newly reproduced native failures. P0 blocks relevant authority/release gate; P1 follow-up unless evidence escalates it. References are to reviewed source, not a complete compiled call graph.

## D4 — native batch contract
- D4-A01 P0: sculpt.cc:10912–11007 apply_translations and sculpt_cloth.cc:1440–1507 write_simulation_grids_positions release destination grid leases before merging grid/sample metadata. Outer callers tag PBVH, bounds and dirty state later. A lock on individual coordinate stores cannot protect compare-to-publication.
- D4-A02 P0: BKE_multires_sparse_shadow_locks.hh and BKE_multires_sparse_write_coordinator.hh provide diagnostic/standalone exclusion, not native owner/layout/storage lifetime proof. multires.cc:742–994 compare holds metadata lock, not entire writer batch. Native concurrency safety is currently dependent on task dispatch/join and caller ownership.
- D4-A03 P0: subdiv_ccg.cc:1380–1468 seam trace reads occur outside destination lease; accumulator and normal/mask operations also rely on caller ownership. multires.cc:5806–5840 unsupported stitch route records untracked observation without locally invalidating sparse proof. Inspect nested producers and phase exclusion; no assertion of a reproduced race.
- Proposal: outer RAII mutation batch with explicit inherited task token; pin original object/mesh/modifier, view, layout, buffer identity and lifetime. Keep batch open from before mutable access until all tasks, seam dependencies, journal/PBVH/bounds and dirty metadata are complete. Exclusive nonblocking publication across compare, prepare, commit, evaluator rebind, revision update and snapshot retirement. Lock order epoch -> shard (sorted) -> metadata; no worker reacquisition of incompatible outer lock, no recursive flush or waiting for task join under a worker-required lock. Check actual native call graph, including multipass brushes and flush_update_step. Unknown/structural writer must invalidate or refuse before mutation. Failed publish retains originals and pending edits, rolls back external mutations or enters explicit recovery. Busy is not success. No authority from count agreement or dirty flags alone.
- Tests: forced flush between coordinate store and journal merge; after journal but before PBVH tag; active seam and nested tasks; owner/storage replacement; unsupported writer; publication failure/retry; empty/no-op, signed zero, nonfinite, exact serial/sharded geometry and persistent parity. TSAN where supported, native Blender build and fault injection required.

## E2 — geometric writer register
Paths relative to source/blender/editors/sculpt_paint/mesh unless stated. A common writer is not evidence that every call site has a complete batch.
| Family | Reviewed path | Current disposition |
|---|---|---|
| Common translations | sculpt.cc:10912; brushes/smooth.cc:321,452; sculpt_pose.cc:282; sculpt_boundary.cc:1223,1519,1800,2075,2360,2725; sculpt_project.cc:107; sculpt_filter_mesh.cc; sculpt_transform.cc | Capture hook at common writer; outer batch still open |
| Cloth | sculpt_cloth.cc:1440,1587,1631 | Absolute copy, bitwise change detection and prewrite capture; journal merge later; preserve original arithmetic |
| Smear | brushes/multires_displacement_smear.cc:43–196 | Direct interpolation, invalidates Shadow before task dispatch; migrate or fail closed |
| Seams/normals | blenkernel/intern/subdiv_ccg.cc:1380+, pbvh.cc:1439+ | Destination capture/observation partial contract; close neighbor dependencies and batch |
| Restore originals and Undo | sculpt.cc:1489+, sculpt_undo.cc:2826–2844 | Direct restore, Shadow invalidation; separate restore transaction |
| Layer weight | blenkernel/intern/multires.cc:2043+ | Direct CCG delta, Shadow invalidation; composition revision and exclusive lifecycle required |
| Full evaluator | blenkernel/intern/subdiv_ccg.cc:246+ | Retires baseline, invalidates sparse proof, resets region state; structural boundary |
| Regional evaluator | blenkernel/intern/subdiv_ccg.cc:722–957 | Direct parallel writes and stitching; missing equivalent local invalidation; inspect all callers |
| Layer Delete | sculpt_ops.cc:2244–2322 | Partial face reevaluation; verify actual seam destination PBVH closure and clean semantics |
| Diagnostic seam seed | sculpt_ops.cc:1058 | Direct test-only mutation; isolate from authority or explicitly invalidate |
| Physics V15 | brushes/physics_brush_v15.hh:65–292 | Reviewed CPU preview rejects Multires/Grids; not a CCG writer in this route; other GPU paths unverified |
| CCG reshape consumer | blenkernel/intern/multires_reshape_ccg.cc | Reads CCG positions; may write persistent target via downstream reshape, classify original vs scratch |

## E2 issue register
| ID | Priority | Static finding / required disposition |
|---|---|---|
| E2-01 | P0 | apply_translations and Cloth reinitialize mismatched grid/sample flags, potentially discarding pending evidence if an inconsistent live interval occurs. pbvh.cc:1491+ seam producer already refuses inconsistent prior footprints; unify fail-closed behavior, test stale nonempty metadata. |
| E2-02 | P0 | BKE_subdiv_ccg_evaluate_faces_existing lacks local full-evaluator-style baseline/sparse/publication invalidation. Verify callers, ensure frame/revision invalidation even with same address; test retained view after partial re-evaluation. |
| E2-03 | P1 | Layer Delete partial refresh marks nodes derived from dirty input faces; verify all seam-expanded destinations, normals, bounds, draw buffers and persistent parity. Escalate if data loss demonstrated. |
| E2-04 | P0 for CCG authority | Complete GPU/optional configuration/writeback census, including indirect aliases and asynchronous completion; V15 exclusion alone is not coverage. |
| E2-05 | P0 | SubdivCCG::positions remains public mutable storage. Migrate toward controlled mutable access (tracked, unknown, structural); no borrowed writable pointer escaping scope. |
| E2-06 | P1 | Diagnostic direct writers must be isolated or invalidate prior to mutation. |
| E2-07 | P1 | Cloth temporary int64 sample list scales with affected samples; evaluate SculptSampleRunBuilder or local bitmap, retain exact order/coverage. |
| E2-08 | P1 | Smear uses two full float3 arrays; investigate regional caches with neighbor closure, preserving sampling and brush behavior. |
| E2-09 | P0 | CI inventory for new mutable accesses; supplement lexical scan with compiled configurations/AST or access API enforcement, review aliases, memcpy/swaps, GPU readback, external paths. |
| E2-10 | P0 | sculpt_undo.cc:1980–2023 metadata restore and 2744–2770 L0 delta swap change master before unchecked multires_force_sculpt_rebuild. Existing open AUDIT04F issue reconfirmed; preflight + transaction + rollback, test injected failure. |
| E2-11 | P1 | polypaint_attribute_activate (multires_sculpt_layers.cc:1148–1195) moves ownership across active/inactive slots; logical attribute identity must survive transfer/rename. |
| E2-12 | P1 | sculpt_face_set.cc:2840,2944,3011,3465,4284 direct descriptor mutations bypass faceset_paint_grid; shared categorical writer, protection and Undo contract needed. |
| E2-13 | P1 | BKE_sculpt_facesets_visibility_rc2.hh:288+ import_native visits all grids even when only a region is changed; preserves untouched fine detail by checking projection; investigate verified subset route. |
| E2-14 | P0 contract | multires.cc:4513–4532 publishes masks before coordinates; later refusal can leave partial cross-domain publication. Explicit independent-domain semantics vs operations requiring atomic commit; preserve pending state, test mixed failure. Not inherently data loss. |

## Persistent storage (T12 reconciliation)
Prior T12_3_NATIVE_WRITER_AUDIT.md: 120 reviewed candidate anchors in 17 files, pinned 4eee0ec92838b7ea1b74eaba28b725fdb8e7ff01; not 120 independently verified writers. Rechecked selected paths at current pin:
- MDisps + hidden bitmap and GridPaintMask (mesh corner data); reshape, level changes, external data, storage swap. Distinguish original master from temporary scratch, evaluated data and CCG.
- Sculpt Layers HR and L0 delta, active selection/strength/visibility/order and topology remap. Weight change affects composition even without delta content change.
- Polypaint active/inactive color grids; polypaint_write_coarse_sample:1742–1784 ensures master then writes coarse delta. Allocation/transfer != value mutation. Validate lazy seed and actual publication; color Undo direct exchanges need separate identity events.
- Face Sets uniform/dense representations, direct edit/gesture/Undo, compaction; content vs storage revision. Visibility import/project/change/exchange and Mask L0/HR sync independent channels.
- BKE_multires_owner_registry.hh: Ledger is notification accumulator, not authoritative persistent revision. BKE_multires_payload_shadow.hh MutationLedger distinguishes Content/Storage/Metadata; coverage defaults zero and remains diagnostic; current native mask pilot per-call identity is not persistent authority. Need composition, view, topology dependencies and scoped owner stamps, no reuse based only on pointers/names/ordinals. T12.4 publication remains gated.
- Undo/Redo: direct color/mask/Face Sets/L0 and HR layer swaps, MemFile restoration; pending data and stack/redo preservation must be checked. AUDIT04F notes pre-limit, companion MemFile and later encode failure gaps.
- Remaining: Edit Mode/BMesh/topology and corner orientation; Depsgraph copies/replacement, modifier and mesh owners, RNA/Python/generic attributes, external storage and GPU/optional writers. Review actual compiled call sites; lexical scanner is useful inventory only.

## Scalability notes (not measured end-to-end)
6144 grids; per-grid samples (2^(level-1)+1)^2; 12 bytes XYZ float32. Full coordinate payload L7 ~297.07 MiB, L8 ~1170.07 MiB, L9 ~4644.07 MiB. SparsePrewrite default payload budget 64 MiB; maximum full-grid captures floor(64 MiB/(samples*12)): L7 1323, L8 336, L9 84, L10 21. Metadata excluded. At L8 two Smear arrays ~2340 MiB, normals another ~1170 MiB, optional float32 masks ~390 MiB, sample bitmap ~12.19 MiB. Cloth 1 million int64 IDs ~7.63 MiB. Not additive total resident memory; actual allocation depends on mode/tool. Existing detached oracle and region payload budgets independently constrain L8; do not simply increase caps. Signed 32-bit sample indices require census as total layout grows. Full baseline remains active and E1 candidate is diagnostic only.

## Transition follow-up (proposal, after T153 gates)
rna_modifier.cc:2148–2169 sculpt level setter commits and forces rebuild with no explicit same-level no-op guard; test actual RNA invocation. multires.cc:5343–5403 retains CCG/PBVH for layer refresh but reevaluates all positions and tags all nodes. Later profile T153.11: cold/warm, same-level, clean/local/large dirty, L6–L9 and Sculpt/Object/Edit directions; split flush, evaluate, PBVH, GPU, cache and peak memory. No numerical speed guarantee. Cache reuse only with verified owner/domain/storage/evaluator identities, budget and fallback; no speculative reuse.

## Next steps
1. Analyze the newly supplied native campaign separately, keeping its pinned source/binary identity.
2. D4.1 design batch/lifetime primitive; D4.2 common writer and outer call graph; D4.3 seam, Cloth and filters; D4.4 exclusive publication/fault matrix. Do not merge unsafe changes before evidence.
3. E2 finish remaining writer census and preflight/invalidation guards; native tests for absolute/unknown/structural writers and mixed domains. No E3 sparse-only authorization before complete barrier and independent oracle parity.
4. Address L8/L9 solver and memory budgets; only then stable candidate and later T153.11/T16 design. This checkpoint is documentation, no completed implementation or native certification.
