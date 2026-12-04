# AUDIT10 — Native transaction and writer screening
Date: 2026-12-04
Branch: audit/t1539-recovery-screening
Audited source: e3b8147b9f7117fa97b1ab35dbccac59fc564468
CI: https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/47424591341 — completed success, standalone only.
Status: source review, not native reproduction. H2A-C and I1-I3B are candidate changes, not a native release gate. Keep R4 automatic recovery and E3 baseline removal disabled. Preserve the independent global baseline and prior evidence.

## Findings (priorities proposed for correction)
| ID | Priority | Source evidence | Required correction |
|---|---|---|---|
| A01 | P0 | subdiv_ccg.cc:1530-1717, 2530-2569; rna_modifier.cc regional coverage; multires_sculpt_layers.cc Shape Key coverage | I2 covers evaluation grids, not necessarily every destination of inner/edge/corner stitching or seam normal updates. Accumulator copies also write masks. Derive and verify the actual read, evaluation and write footprints by domain, including adjacent grids beyond selected faces. |
| B01 | P0 | multires.cc:2040-2108 versus subdiv_ccg.cc:247-269 | Direct Weight delta only marks sparse prewrite unknown when enabled; the full coordinate-frame invalidation used by reevaluation is absent at that boundary. Invalidate region index, baseline, publication evidence and verification tokens consistently before any accepted derived coordinate write. Do not consume dirty edits or turn diagnostic epochs into authority. |
| B02 | P0 | rna_key.cc:98-103, 725-790 | Shape Key scalar is assigned before local admission; generic fallback tags geometry even after local refusal. Prevent pending-edit eviction or quarantine bypass. Preserve old composition on refusal; shared Key users need coordinated admission. |
| C01 | P1 | multires_sculpt_layers.cc:5000-5064 | Support-cache validity uses addresses and counts; these are not content/layout identity or evaluator continuity. Protect against in-place edits, reuse, Undo/Redo, owner/view replacement and control remapping. |
| C02 | P1 | multires_sculpt_layers.cc:5515-5711 | I3A retains old bindings on the full route, but the incremental route still overwrites controls without independent rollback. Preflight every index and validate continuity; stage compact old controls or use a prepared evaluator, restore/refine on refusal, quarantine if restoration cannot be independently established. |
| D01 | P1 | multires_sculpt_layers.cc:2037-2094; draw_face_sets.cc:749-751 | H2 brush/publication hooks do not cover all retained master initialization, resampling, allocation and clear paths. Census also includes alternative color writers, base attributes, layout and Undo/MemFile. Do not claim quad-domain migration. |

These are source-confirmed missing protections or coverage gaps; actual runtime corruption, performance cost and reachability under all settings have not been established. Recheck exact line numbers after edits.

## Additional review requirements
- I1 fallback must retire the previous view under the old composition before accepting new metadata; verify actual retirement result and no unexpected REC/tag changes on refusal. I3B threshold transitions use effective sampling membership; test positive and negative threshold, hide/show, stale binding, repeated changes and direct versus fresh evaluation.
- Full Shape Key evaluator preparation can cost more memory/time; existing fast route requires valid control continuity, not pointer equality. Test descriptor ownership and destruction, modifier stacks and shared IDs.
- The eight mesh-scoped write-attempt epochs are optional diagnostics, not allocation identities, complete revisions or locks. Equal epochs cannot establish validity. Layer composition metadata is distinct from layer payload, and persistent master state is distinct from CCG/PBVH/evaluator views.
- A clean CCG does not prove a safe lifetime or publication. Native exclusive reservation and fault/recovery integration remain open; no reuse based on stale observations.
- Existing R3 evaluator harness explicitly marks Visibility, Polypaint, Face Sets and fresh SculptSession NOT_TESTED; mask/geometry evidence is fixture-specific. Current E2 validator cases are weight, visibility, level (plus isolated mask evidence); Shape Key and Layer Delete need explicit expansion.

## Ordered work
A: Regional Write Footprint; B: Composition Transaction; C: Shape Key Control Recovery; D: Master Writer Completion. E: compile and execute native matrix; F: R3 multichannel only after E acceptance. See TASK_CODEX_AUDIT10_NATIVE_TRANSACTION_CONSOLIDATION_20261204.md for executable acceptance criteria.

## Validation boundary
Standalone tests, Python source contracts and writer inventory passed at audited HEAD. They cannot establish native compilation, memory safety, numeric parity, real transaction atomicity, performance or recovery completeness. Do not mark native tests PASS until a pinned executable and raw evidence exist. No code change is included in this report.
