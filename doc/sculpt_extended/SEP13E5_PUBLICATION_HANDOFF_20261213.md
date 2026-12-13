# SEP13E5 — Corrected Separate publication handoff
Date: 2026-12-13. Native checkpoint: SEP13E4B (cada325902e2). This is an implementation handoff, not a release certificate.

## Verified baseline
E3 certified isolated Main rollback and private CCG/PBVH on small L3 fixtures. E4B adds real idle SculptSession reader retirement before owning evaluated Mesh destruction, eight fixtures and 24 rebuilds. No active-reader or global corrected topology publication certificate. E4B C++ stays pinned during CI repair.

## Current source barriers
- editmesh_tools.cc: mesh_separate_correction_preflight refuses corrected modifiers; preserve this until the dedicated transaction can actually publish.
- mesh_separate_prepare_selected_probe constructs valid private Mesh/BMesh/companion candidates but owns them locally and returns a refusal string even on success. A success string is not a transferable candidate.
- mesh_separate_cumulative_transaction_probe performs actual geometry/companion/collection exchanges inside sandbox Main; its Transaction destructor always rolls back. The surrogate borrows old Edit Mesh only to test lifetime. Do not copy this surrogate ownership model into live Main unchanged.
- ED_undo_layered_separate_begin is already used by the ordinary layered selection route. MemFile encoding may flush Edit Mesh; reacquire base, object, modifier, wrapper and identities after checkpoint, before preparing final candidates. Do not re-enter legacy mesh_separate_selected with corrected payloads: generic remap can discard correction arrays.
- object_discard_derived_caches currently has a scoped background idle pre-destruction hook. Mandatory BKE_object_free_derived_caches cannot return refusal. Do not use it as a status-bearing admission gate.

## Implementation order (E5)
1. Return a move-only prepared pair from corrected preparation: owned private Mesh/BMesh candidates, companion ownership ledger and source identity, exact topology and correction witness. Separate successful preparation from refusal; diagnostic default still destroys candidates. Ensure ledger destruction cannot double-free transferred allocation.
2. First live route bounded to disposable background single-object Edit Mode, two disconnected components, one internal single-user Multires, no modifier links/material/shape key/custom-normal procedural dependence; same L3 eight fixtures. Reserve no active session or pending CCG/PBVH writes. Check actual evaluated object/cache ownership and graph idle boundary, not just original Mesh runtime pointer inventory. Refuse all unsupported routes without modifying BMesh. No generalized concurrent reader claim.
3. Establish pre-mutation MemFile checkpoint; reacquire and revalidate source. Publish verified remaining Mesh geometry owners and modifier companions together with its own synchronized Edit Mesh; insert other Mesh/Object and collection link, with exact rollback for each stage. Preserve original Object/Mesh IDs and modifier UID. Journal usercounts, collection membership, selection, BMesh ownership, old geometry/companions. Prepare allocation-bearing work before exchange. Terminal decision releases old state exactly once; no rollback after publication.
4. Only after owner transfer completes, tag graph and notify through normal operator path and automatic MemFile bridge; independently verify resulting Object and Sculpt views, three Undo/Redo cycles and save/reopen. Refuse before commit on unsupported configuration. Do not claim rollback of graph/user-visible state without native witness.
5. Native gate: eight pinned fixtures, Legacy and Direct, success and all fault positions; raw High/Axis/Low and channels exact, stable original IDs, child topology/corner partition, no lost selection or dangling old wrapper, real automatic Undo/Redo. Then qualify multi-node PBVH, connected cuts (different frames), multiple layers, higher levels, active-reader/draw/GPU policy. Ordinary path unchanged until explicit qualification.

## Performance
Production path must not run full diagnostic CCG comparisons or serialize dense words per transition. Use private prepared candidates and ownership validation, no additional dense HR surface retained after commit. No current speedup claimed. FIX02 and prior installers preserved.
