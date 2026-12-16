# FULL-BSE-CORRECTION-CONVERGENCE01
2026-12-16 — audit and implementation preparation; no production admission.
Branch: fix/sub-corr01-bc-preflight. Last known implementation checkpoint 4e5847b65f611e1455160e67eafb0b2553f4c237; verify HEAD before implementation.
Predecessors: FULL_BSE_RETRO01_CONVERGENCE_AUDIT_20261215.md, FULL_BSE_RETRO02_CONVERGENCE_20261216.md, docs/SUB_CORR02_LOW03_SOLVER_RECOVERY_20261216.md.

## Objective
One coordinated integration with internal checkpoints, reusing native High/Axis/Low, persistent ownership, sparse storage, solver and evaluator code. Preserve ordinary subdivision, qualified performance paths and existing refusal until independent native qualification. No blanket branch merges.

## Verified source inventory
- multires_reshape.cc 1280–1610: serial/parallel unit-layer delta staging, sparse/empty paths, hidden bitmap resampling. Retain.
- 2930–3150: LOW03 detached source replay and rounded geometry-only transfer; L2–L9, <=1048576 samples, displacement/shrinkwrap excluded. Snapshots cover base/layer High, Axis/Low and corner IDs, not every companion channel. Rounded carrier is not a sub-ULP oracle.
- 3460–3510: target High layout and coincident sample bounds; mapping is not retained and not a correction transfer. source_unchanged is not a complete bitwise snapshot.
- 4705: shared evaluator extraction; native compile pending.
- 4840–4990: Separate PTEX reader closure, persistent corner mapping, raw RHS, native response columns, hybrid solve, sorted Low records, reader retirement before private installation. Same-level, single effective layer, no Axis; do not remove guards without generalizing area, reader support and ownership.
- multires.cc 13170: Q09 muted-stack independent exact comparison; same-resolution, 2–16 layers, requires corrected others. Generalize reference semantics, not just signatures.
- BKE_multires_hybrid_response.hh: propose and propose_native; latter not called in multires.cc or multires_reshape.cc at audit. Bounded 128 readers/writers; not footprint discovery or write authority.
- multires_sculpt_layers.cc 2910–3005: stage validators, detached setters and destruction. Axis records ordered, unique, finite, interior-only; setters reject live list links, High directories and base deltas. Reuse qualified private installation/ledger; do not bypass format constraints.
- subdiv_eval.cc 409–535: eval_bound_multires_residual_impl and eval_bound_multires_residual_rc2; sparse PTEX ranges, stack/native reader order, response float times Low float accumulated double. Final nonzero residual uses float((double(limit)+double(D))+residual). Preserve zero path and failure propagation. Do not treat Low as direct XYZ or MDisps addition. Binding definitions require further audit in displacement implementation; this file contains evaluation call sites.

## Integration gates
A verify HEAD, CI, compile and recent refactors.
B shared native evaluator and lifetime.
C persistent cross-level identity and actual lattice conventions.
D discover complete target writer/reader support including new samples; distinguish storage interior constraints from seam readers.
E High/Axis transfer with mode-specific reference.
F Low hybrid solve using independent unrounded response oracle, not rounded carrier alone.
G signed weights, hidden and other layers; independent layer/stack checks.
H full stitched geometry, protection, nonfinite and failure tests.
I atomic original publication, rollback, retire/rebuild CCG/PBVH.
J Undo/Redo, save/reopen, legacy compatibility.
K preserve qualified PERF/XPERF and ordinary paths.
L native build and cumulative validation; production admission only after evidence.

## Further audit before implementation
Binding definitions and lifetimes; DNA/versioning/serialization; SEP14/SYMFINAL transactions and alias handling; Undo/Redo; PERF07 reports; donor symbol/caller/default comparison; CI and compilation. Historical RETRO02 branch counts are not current missing-code counts. Object/Render 101 shared-slot mismatch remains open. No new native validation claimed.

## Audit 03 — Native displacement binding (verified source)
source/blender/blenkernel/intern/subdiv_displacement_multires.cc:
- 799 displacement_raw_layer_response_stable01: exact active directory identity, initialized evaluator, quad-only native mapping, side <=257, response basis multiplied by signed strength/count. Native 1/2/4 reader averaging. Null base disables averaging; implicit interior hypothetical zero-page response is opt-in and only single-reader interior. Preserve sparse path; hypothetical response is not actual reader or write authority.
- 895 displacement_raw_read_slots_rc2: exact native reader slots, excludes null base/layer pages, validates grid level/area; max four slots. Do not infer cross-level reader equality.
- 1464 displacement_bind_staged_corrections: pre-init only; L2–L9; <=1048576 samples; no external MDisps, Displacement UV, Shrinkwrap, base deltas, preexisting shadow/bindings. Typed Axis admits only one owner even if another is hidden. Validates persistent IDs, quad mapping, allocation extents and exact High witnesses. Multi-Axis admission needs actual binding generalization, not merely solver changes.
- 1628 displacement_retarget_staged_corrections: same level/settings/mesh/UID/flags/strength, <=16 layers, <=131072 samples, identical High and hidden page addresses, exact corner IDs, initialized complete binding. Prepare all ordinal mappings before pointer exchange. Not a cross-level transfer; build fresh target evaluator for Subdivide. Retarget only under original same-level contract.
- Next: inspect remaining bind/retarget commit tails, reader locks and teardown; audit DNA serialization and native transaction ledgers. No source modification or native certification.

## Audit 04 — DNA and persistence
DNA_modifier_types.h 1220–1266: Axis {corner_id,sample,high[3],tangent_z}, Low {corner_id,sample,high[3],low[3]}, nominal 24/32 bytes with 32-bit int/float. UID and level inherited from owning layer; update level, High and both correction arrays in one transaction. Historical dormant comments are not current evaluator authority.
MOD_multires.cc 1014–1085 blend_write: fixture read lock, modifier/corner IDs/list, bounded structurally readable Axis/Low arrays, base deltas, High, color and face-set payloads. No new DNA format assumed necessary. Invalid but structurally readable correction evidence is retained.
1086 onward blend_read: absent legacy null/zero distinct from invalid null/-1 for corner IDs and correction stages; failed array reads must not silently erase correction semantics. Preserve exact allocations and signed zeros; legacy zero compaction opt-in and excluded from memfile Undo. Fixture seed/import paths require separate admission audit. Per-layer hidden bitmap explicit IO not visible in inspected loops: investigate other handlers and native save/reopen before claiming defect or complete persistence. Versioning and deep-copy/Undo ownership still pending. No new native validation.

## Audit 05A — Transaction primitives (verified source)
MOD_multires.cc 630–710 q09_carry_replace: validates old state and retained correction High witnesses; reserves byte budget, allocates High/Axis/Low, seals PageSwap/AxisSwap/LowSwap, invalidates payload and weight caches, exchanges pointers and counts in noexcept lambda. Same exchange restores previous state, verifies restoration; abort on failed restoration in disposable file reader. mark_published/release_binding after successful validation. Scope FILE_LOAD, live_readers=0; not production Sculpt or cross-level publication.
multires_reshape.cc 4350 onward SeparateSolverStageGuard: protected source and child ownership inventory; rejects preexisting child correction stages; track_fresh before descriptor attachment; fault injection BLENDER_MULTIRES_SEPARATE_SOLVER_FAIL_AFTER; destructor detaches only installed lanes and disposes proven ledger allocations; commit retains lanes in pair-wide ledger. Fixed array of eight lanes constrains general multilayer reuse. Evaluators must be scoped inside guard and retired before disposal. Recover allocation-site ledger and reversible exchange, not diagnostic admission. Cross-level transaction must include level/area, directories, companion channels and derived view lifetime. Next audit Symmetrize original-master writer and Undo integration. No new native validation.

## Audit 05B — D4D7 original master exchange
multires.cc 15640–15790: captures old raw reads, observes registered reader generation and disjoint mesh/modifier/page bindings, rebinds sealed swaps to actual original slots, rehearses fault after High-only exchange, restores before full noexcept High/Axis/Low and count exchange. Invalidates payload and weight caches. Independent full reference from exchanged master compares finite exact geometry, optionally captures normals; reference retired before reversal. D4D7 retains old original allocations in outer escrow until rebuilt view qualification. On ordinary forward refusal/exception reverse exchange and verify original plus old reader. Fatal abort only in disposable rehearsal if binding/restoration unsafe. Logs authority=0; not general production or cross-level admission. Recover reader-disjoint checks, sealed exchange and escrow semantics; add cross-level metadata, view retirement and Undo coordination. SYMFINAL operator writer not yet located: editmesh_tools.cc search for SYMFINAL/SYM01 and symmetrize correction publication names returned no matches; search actual callers/other files next. No native build or source changes.

## Audit 06A — Sculpt Undo
Actual path source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc (old parent path returns 404).
3138–3329 sculpt_layer_undo_persistent_restore: lower-level unchanged-frame native CCG exchange deferred to detail-preserving Commit; requires matching topology/frame and clean masks/hidden, no active caches. Persistent Position route rejects changed top level, resolves layer UID/name, commits live stroke once, reacquires descriptor, stages GridPositionExchange before paired persistent swap, tags changed PBVH nodes/bounds/normals/depsgraph. Changed frame retains transaction through refresh; rejected transaction suppresses fallback. This is same-top-level stroke Undo, not structural subdivision Undo. No direct axis_stage/residual_stage references found in this file; inspect delegated payload swap and structural memfile operator before claiming corrected Undo coverage. Preserve lower-level pending authority semantics; do not mark already synced prematurely. Further audit: payload swap, memfile boundary, modifier deep-copy, corrected structural Undo and CCG/PBVH retirement. No native validation or functional changes.

## Audit 06B — Deep copy and Undo staging
MOD_multires.cc 154–195: copy_data locks fixture read, clears destination, generic shallow copy then clears borrowed list links and delegates deep copy. free_data retires runtime Subdiv and retained CPU topology before clearing payloads; explicitly not a barrier for separately owned evaluated CCGs.
multires_sculpt_layers.cc 5894–5965 copy_layer: copies UID, Axis/Low with bounded allocation checks and invalid -1 sentinel, base deltas, group metadata, grid directory, sparse High and hidden pages. clone_detached uses this path. omit_high/omit_corrections and retained corner mask support private Separate staging. 6122 onward copy_separate_private_subset requires disarmed destination and exact identity subset; journal tracks allocations and disarms partial graph on exception. Ordinary copy is not journaled.
sculpt_undo.cc 2761 onward persistent_payload_swap: waits compression, validates same level/area and directory extents, rejects duplicate grid indices, stages sparse presence, incoming pages, raw/compressed redo and retired pages before publication. This path stages High only in inspected section; no direct Axis/Low references in file. Do not assume corrected stroke Undo safe from this evidence. Structural memfile Undo must be audited separately. Hidden pages are explicitly deep-copied, but explicit blend IO remains unresolved. No functional changes or native qualification.

## Audit 07A — Native view retirement
multires.cc 19708–19778: multires_retire_sculpt_view_after_flush clears region index under mutex, retires journal baseline and observation/publication proof under dirty-grid mutex, invalidates sparse prewrite shadow when enabled, frees PBVH. Only dereferences CCG when PBVH still exists. multires_symmetry_legacy_transfer holds UnboundNativeBoundary across readiness recheck, detached transfer and retirement; LegacySymmetryRetiredPages escrow keeps old pages alive until retirement. No flush after new original publication. This is a legacy symmetry route, not proof of corrected SYMFINAL admission.
20030–20155: sculpt-level transition validates original membership, recovery admission, idle session, refuses shared mesh L0 mask transitions, holds native boundary across old-level flush/retirement and mask synchronization. Failure keeps old selected level; allocation rollback explicitly separate. External reload refuses live CCG, shared mesh and layers; retires view and calls before_layout_change before storage reload.
20245 onward multires_del_higher_impl: caller owns outer reservation and prior flush/retirement; before_layout_change precedes MDisps/mask changes, hidden downsampling independent of displacement presence. Not a cross-level corrected transaction template by itself.
Integration: reuse existing boundary and retirement helper; stage all fallible work before publication, retain old resources until readers retired and new view qualified; never flush stale CCG after new master installed. Audit master epoch definitions and actual subdivision caller next. No source changes/native validation.
