# Shared Multires infrastructure

Status: partially implemented; shared native notification adapter and portable multichannel transaction gate added in T12. Original design baseline f4d4faa09336. Native unified publication and porting gates remain open.

## Shared contracts
- Stable topology identity: ordered corner binding plus cyclic predecessor/successor and face size. Identity alone does not prove orientation.
- Orientation resolver: unchanged, reversed, incompatible; require unique identities and verified neighborhoods. Reversal exchanges local CCG axes for categorical cells. Vector displacement requires its own basis transform; never reuse categorical transform blindly.
- Domain adapters: L0 polygons, CCG points, CCG cells; explicit schema and retained level. No implicit conversion or destructive downsampling. Mixed categorical regions remain explicit.
- Transactions: validate all participating payloads and budget, stage changes, publish together, invalidate caches only on success. Failure preserves prior payload and binding.
- Sparse undo: exact descriptors and ordered identity, bounded capture, committed restoration independent of new capture budget.
- Dirty regions: track geometry, categorical data, color, mask and visibility independently; coalesce updates; flush before consumers.
- Versioned persistence: unknown payloads remain opaque and non-writable; no silent downgrade.

## Consumers
Face Sets first; Polypaint and Mask reuse identity, transactions and dirty regions without changing interpolation semantics. Sculpt Layers and microdisplacement require vector/scalar-specific transforms. Baking may reuse read-only level/domain views and dirty-region generations; no dependency on editor UI.

## Integration gates
1. Pure orientation classifier and exhaustive reference cases.
2. Native CCG mapping proof, including reversed winding and genuine triangles/ngons.
3. Stage topology remap across all companion layers before mutation; preserve legacy behavior until validated.
4. Quad writer, display, pick, smooth, gestures, hide, extract and undo use one resolver.
5. Native compile and runtime tests at L0/L1/L3/L5/L7; save/reopen, protection, mixed levels, undo/redo.
6. Profile memory and latency; only then enable opt-in native writer, followed by cumulative regression audit.

Do not expand scope into baking or displacement implementation until current Face Sets gates pass. Reference CI is not native Blender validation.

## 2026-12-02 — T12 shared data infrastructure checkpoint
**Primary scope for this session and subsequent port:** common Multires data infrastructure for Sculpt/Displacement/Sculpt Layers, Polypaint, Mask, Face Sets and Visibility. Face Sets T09/T10 is one consumer; T11 performance is another integration gate. Preserve payload-specific mathematics and native persistence. Do not equate shared infrastructure with a single interleaved buffer or a categorical Quad master.

### Already present before T12
T03-T07 established ordered corner identity, orientation and domain mapping, descriptor checks, preflight/staging, sparse dirty regions, selective Mask/Visibility flush and Undo cache guard. See MULTIRES_TRANSACTION_CHECKPOINT_2026-11-30.md, T03_TRANSACTION_PROGRESS.md and T09_T10_T11_VALIDATION_MATRIX_20261202.md. Native topology and cumulative Face Set checkpoints exist; they do not establish atomic publication of all channels. Current native accepted binary remains T09.11, not the new source.

### Implemented in T12
- 4b9afcf395b8: BKE_multires_change_contract.hh defines six channels (Positions, Colors, Masks, FaceSets, Visibility, Topology), independent notification revisions, topology invalidation closure, None/Subset/Full footprint and saturation refusal. No serialization or payload conversion.
- e60d96096377 / ddfe1a2d975d: PBVH notification ledger, explicit tag_colors_changed and bounded deduplicated color-node bitmap. Existing position/mask/visibility/face-set/topology tags advance their channel revisions. Generic attributes do not implicitly count as colors. The ledger records conservative notifications, not a complete mutation revision. Same serialization assumptions as existing PBVH journals; no claim of native race-proofing.
- 7341859cb1e2, 9648bd7a11ef, 3e7794eef2bf, 63e6b7b2fc5d, 1447cccaa74c: 15 explicit existing color notification sites (sculpt color Paint/Blur/Smear, PP04 writer, PP01 Blur, Undo, color filter) routed through the shared ledger. Other attribute and external mutation paths remain to audit.
- 97fc4dfcf68d / 0fb4cb9359cf: existing SculptChangeSet receives color grid footprint and revision snapshot. Mask/geometry/visibility full-fallback semantics unchanged. Color writes already persist; color footprint is observational and is cleared with the existing journal, not a new pending-flush requirement. Revisions survive journal consumption but are local to the PBVH lifetime. Do not use them alone for cache reuse, across tree replacement or as serialized owner revisions.
- 503cc29e6b48: extend existing BKE_multires_transaction.hh Plan with ChannelPlan (declared write/read sets, owner epoch, all participating descriptor gates, checked budget, revision preflight and noexcept publication callback). Topology write requires all six channel gates. No native multi-payload publication adapter yet. Caller must establish stable ordered topology, exclusive ownership, complete revision coverage, staging and non-failing exchanges; this does not implement rollback of arbitrary native writes.
- 321774972246: reference matrix 4,107 cases (all 64 change masks x 64 dependency masks plus heterogeneous publication and stale/refused plans, other direct assertions); Linux reference job 143395307420 logs SHARED_MULTIRES_CHANNELS_PASS; Windows reference job 143395306932 PASS; thread and undefined sanitizer jobs PASS; address job in progress when first checked. Prior T10 reference transaction marker 216 cases/1,015,752 sites; Quad/Point logical category 58,504; T11 grain 1,176. None constitutes native Blender execution.
- 80e2a137ce60 / 60fdf3aeab85 / e4c45e520061 / 8348f0d4e17c: opt-in native mixed sequence after standard L7 Face Set suite: geometry -> Paint -> Mask -> Face Sets -> Hide, require actual changes and unchanged unrelated fingerprints, undo all five and redo all five, strict marker T12_SHARED_NATIVE_MATRIX_PASS. Native sync trace MULTIRES_SHARED_T12 reports observed grid counts and revisions. New script and tool selection need native validation. Strict runner requires actual matching binary; do not lower nontrivial edit gates if fixture fails.

### Remaining shared infrastructure gates (before port)
1. Owner and storage registry: explicit object/mesh/modifier identity and ordered corner binding; descriptor per channel/layer, domain, schema, retained level, sparse allocation and ownership; generation survives evaluated CCG/PBVH replacement. Separate authoritative data revision from notification revision. Audit external writes, imports, memfile Undo, topology and layer-stack changes.
2. Common transactions: adapt actual T03 topology remap and native displacement/color/mask/visibility/categorical publishers to the existing shared Plan. Stage all changed payloads and attributes; preflight every fallible step before ownership exchange; fail injection for each channel and publication boundary. Validate actual native Undo and save/reopen, not only reference callbacks.
3. Dirty regions: unify exact footprints and conservative fallback; distinguish persistent pending publication, cache invalidation and GPU notifications, per-consumer acknowledgement (no global clear losing pending work). Record per-attribute color identity; actual geometry->normals, protection->selection, topology->all dependencies. Cover low-level edits and CCG rebuilds.
4. Common sparse Undo and memory accounting: preserve channel-specific payloads and representation, stable binding, independently restorable committed capture; preflight budget including staging and metadata, not process-RAM cap. Measure allocator lifetime, cache ownership, CPU/GPU buffers. Never use notification counters alone to enable CCG reuse.
5. Native integration: T09/T10/T11 gates plus mixed sequence at L0/L1/L3/L5/L7, edit/reopen/topology, per-channel fingerprints (including native displacement, masks, color layers), cross-channel fault injection, reversed winding basis transforms, protection and seam cases, A/B performance. Verify Windows native and Linux native build, separate UI/visual gates.
6. Porting: freeze portable core contract and adapter map, compile and validate 5.2.3 candidate, compare upstream 5.4 actual APIs and existing changes, then migrate by subsystem into an isolated branch. Preserve old file and old build compatibility; no direct merge of divergent experimental branch, no premature default promotion.

After cumulative rebuild, isolated mixed suite (use the actual newly installed executable; do not overwrite known-good binary):
```powershell
.\doc\sculpt_extended\tests\start_pp10_interactive.ps1 -Exe "C:\BlenderDev\install-polypaint-t09\blender.exe" -DenseSmoke -DenseFaceSetSmoke -OracleT09 -SharedT12 -Profile -FaceSetsAudit -SkipWintab
```
