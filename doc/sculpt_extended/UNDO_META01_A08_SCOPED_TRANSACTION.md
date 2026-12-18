# UNDO-META01 A08 scoped metadata transaction

Candidate branch; source audit only, native validation pending.

- Scoped Sculpt metadata captures target the selected Multires modifier without stroke anchors, base-delta materialization or PBVH node ownership.
- Pending native candidates retain redo until successful encode. Rejected operators cancel by default; successful exits explicitly confirm.
- Group visibility exchanges the saved individual visibility flag as well as current visibility and folder flags.
- Group remove restores the previous active index on refusal. Delete and merge check snapshot ownership before mutation; merge prepares its retained destination identity before publication.
- Scoped metadata-only restore terminates before generic PBVH restore. Metadata changes mark the MemFile state dirty for later serialization.

Native regression acceptance (not yet executed):
1. Undo then invalid move/rename/group operation: redo tail and visible active history unchanged.
2. Successful new operation after undo: redo retired only when candidate publishes, exactly one visible undo entry.
3. Group hide/show, undo/redo repeated with mixed individual visibility; all flags and layer order identical to reference.
4. Delete/merge with sparse High, Axis/Low and L0 payloads: rejected cases preserve originals; successful cases exchange retained payloads and active identity without alias.
5. Multiple Multires modifiers: metadata target is the modifier selected by the operator.
6. L0, intermediate and top level; verify no extra base-delta allocation, no stroke anchor on rejected metadata action.
7. Native Windows build, interactive and background fixture tests; cross MemFile boundaries and save/reopen.

Scope limitation: an already applied operator whose final native publication unexpectedly fails reports an error and remains a completed mutation; this is not yet a full rollback guarantee. Generic MemFile companion and history decode refusal contracts are separate from this scoped change.
