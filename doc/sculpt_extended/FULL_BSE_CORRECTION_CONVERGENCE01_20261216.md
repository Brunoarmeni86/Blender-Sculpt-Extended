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
