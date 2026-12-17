# FIX05 — Native reduction / Sync / Join audit memo
Date: 2026-12-17. Audited source ref: `28ef5e143fea`. Static audit only; no native regression certification or source fixes.

## Source evidence
All line numbers refer to the audited ref, not necessarily current main.
- `source/blender/makesdna/DNA_modifier_types.h:1257`: sculpt_uid=0 denotes legacy.
- `source/blender/blenkernel/BKE_multires_layer_residual_stable01.hh:26-54`: inspect_ids accepts repeated zero, rejects negative IDs and duplicate positive IDs; next_id checks overflow; legacy name matching requires caller-side uniqueness. Do not assign new IDs merely to prepare reduced fixtures.
- `source/blender/blenkernel/intern/multires_sculpt_layers.cc:2494+`: compatible checks base directory/payload extents, levels, layer directory, base delta extent, finite strength and correction absence. Full alias and bitmap extent audit remains open.
- Same file:2910-2999: correction_stage_present includes residual and Axis stages. Zero residual count alone does not establish correction absence.
- `source/blender/blenkernel/intern/multires.cc:20198-20223`: copy_grid uses coincident lattice samples; master and layer reduction use same helper. Direct vs progressive reduction expected bitwise equivalent for finite retained displacement samples; evaluated surface not yet certified.
- Same file:257-277: Hidden downsample selects coincident bits, no aggregation; direct/progressive equivalence expected for valid bitmaps.
- Same file:20227-20243: Mask uses paint_grid_paint_mask; helper semantics and extent checks pending.
- Same file:20247-20304: master reduction replaces grids sequentially, downsamples Hidden and Mask, updates total level. No detached global rollback evident in this body.
- Same file:20308-20323: alternate reduction reserves Native Boundary and forces sculpt rebuild, then invokes master-only helper.
- Same file:20328-20413: public reduction preflight checks compatible, companion descriptors and retained finite displacement samples.
- Same file:20415-20451: layer reduction preserves sparse null payloads, downsamples Hidden, retains L0 deltas, identity, strength, visibility, groups and REC. Polypaint and Face Set masters retain independent resolution.
- Same file:20453-20523: public Delete Higher rejects unresolved corrections, shared mesh, multiple Multires modifiers, busy boundary, failed CCG witness/flush, L0 with companion storage, invalid storage; retires view, reduces layers then master, clamps viewport level.
- Same file:406-416: total/sculpt/render level synchronization; viewport skipped in Sculpt mode.
- Same file:20606-20658: sync_levels_ex logs correction presence only when BLENDER_SUBCORR_VERIFY02_TRACE=1; equal level returns; increase subdivides; decrease calls alternate master-only reduction.
- Same file:20660-20675,20743-20755: prepare_join calls sync_levels then applies displacement scale matrix. These functions return void; explicit failure propagation not evident locally.

## Risk register
| ID | Priority | Finding | Evidence status |
|---|---|---|---|
| REDUCE-01 | P0 | Divergent public and sync reduction paths | Static confirmed |
| REDUCE-02 | P0 | Alternate branch omits explicit layer reduction | Static confirmed locally; caller reachability open |
| REDUCE-03 | P0 | Sync correction checks diagnostic only | Static confirmed locally; upstream gates open |
| REDUCE-04 | P0 | Void chain lacks explicit failure propagation | Static confirmed locally |
| REDUCE-05 | P0 | Join scale transformation may follow failed sync | Candidate; external operator guards open |
| REDUCE-06 | P1 | Viewport clamp differs in alternate path | Candidate |
| REDUCE-07 | P1 | Sequential replacement, global rollback not established | Candidate |
| REDUCE-08 | P2 | Per-grid allocations and sequential loops | Static observed; performance unmeasured |

## Fixture plan
LionSculpt WildAnimal.005: reported 7025 vertices, 7024 faces, 28094 corners, ten legacy layers, L6. Treat inventory as prior report, not native certification. Verify Axis absence, storage extents, single-user mesh, one modifier, hidden and base delta ownership. Never overwrite original. Independent copies L6->L5/L4/L3; compare direct vs progressive retained samples, each layer, metadata, Hidden, Mask, evaluated surface, save/reopen, Undo/Redo. Measure memory/time. Avoid L6->L7 until resource preflight. Dense layer High theoretical maximum at L6: 28094*10*1089*12 bytes = 3.42 GiB, not measured.

## Resume order
K: external Join callers and gates, error propagation.
L: multires_apply_smat and High/Axis/Low/base deltas.
M: complete compatible, Hidden/Mask extent and alias validation.
N: Undo/Redo and serialization.
O: assess shared reduction transaction and detached staging; avoid changing API until call graph complete.
P: native regression and performance campaigns.
No code fix or native test is claimed by this memo. Preserve legacy behavior and carry findings into Blender 5.4 porting.
