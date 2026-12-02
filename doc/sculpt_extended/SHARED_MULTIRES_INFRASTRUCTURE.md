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

## T12.2 checkpoint — owner and storage inventory (2026-12-02)
- 4693acaa33c8 / df08947c2aa8 / 69fbccca42f1: portable owner ledger and typed inventory, original Object and Mesh session_uid plus Modifier persistent_uid; process-unique epochs and fresh view epochs. Revisions are conservative notification observations, not authoritative persistent mutation generations. The owner is SculptSession-scoped, not serialized. View replacement, retirement and counter rollback conservatively invalidate or refuse.
- 6977703cc0ec / bc8ea63ec7f8 / 675c13444123 / 2eb7458d65c6: native SculptSession adapter, observes PBVH ensure and Multires sync, retires PBVH/observed CCG replacements, validates cached modifier membership. No caching authorization.
- e290406c9365 / ac7e03a74b9e: inspect_storage diagnostic for base MDisps, layer HR and L0 deltas, active/inactive color masters, GridPaintMask, point/cell Face Sets descriptors and hidden bitmaps. Distinguishes LegacyAbsent/Matched/Mismatch ordered corner binding. Aggregate logical payload bytes, not allocator or VRAM accounting; base attributes, RC2 visibility, per-layer/attribute identity, alias proof, allocation size and orientation validation remain open.
- 62eb5b73b062 / 15df00f0aa0f / e2d4bebdfc0f / 7280e8aa18e8 / 4923fcbf3ca5 / a15b98dc7e08: shared snapshots expose inventory, epochs, notification counts and exhaustion. Strict candidate runner -SharedAuditT12 checks T12_SHARED_STORAGE_INVENTORY_PASS and mixed native history marker. Runtime epochs and representation metadata are not Undo equality fields.
- c2fb20b221a0, run 46864198873 completed success; Linux reference log job 143401110022: SHARED_MULTIRES_OWNER_PASS cases=220, SHARED_MULTIRES_CHANNELS_PASS cases=4107, FACESETS_T10_SHARED_TRANSACTION_PASS cases=216 sites=1015752. Latest completed runs checked: 7280e8aa18e8, 15df00f0aa0f, c2fb20b221a0, 62eb5b73b062, ac7e03a74b9e, e290406c9365 success. Four newer/in-flight runs observed at the checkpoint. No native build/test on this new source.

## Integrated T10/T12/T11 path to the port
User clarified that the target of this session is the shared data infrastructure for Sculpt/Displacement/Layers, Polypaint, Mask, Face Sets and Visibility, AND the Quad Face Sets consolidation before porting. Quad is a first full client of the shared infrastructure, not an independent storage/Undo/cache system.

### Ordered implementation
1. T12.3: complete owner binding, per-payload identity (layer and color attribute), explicit committed mutation revisions separate from PBVH notification counters, ordered corner and orientation proof. Audit actual native publication sites, external edits, replacement, memfile Undo. Do not equate identity/name/address with revision or authorize caching from incomplete coverage.
2. T10.3: integrate existing shared categorical Point/Cell staging with the common transaction Plan in shadow mode. One actual fine cell owns one category; a coarse cell owns a dyadic region. Distinguish a mixed summary from its visual representative; no destructive point-to-cell migration or silent overwrite of unrelated fine IDs. Use explicit protected footprints, source-matching boundary commands and intentional brush overwrite commands. No persistent publication yet.
3. T12.4: native transactional adapter, first one channel then heterogeneous topology remap. All fallible allocation/descriptor validation before exchange; inject failures per stage, verify no published changes and no orphan Undo. After no-fail commit, undo is a separately validated operation; do not claim rollback of arbitrary post-commit failures.
4. T10.4: one cell resolver for actual hit, display, brush/gestures, automasking, Hide/Extract and boundary editing. Audit exact vs coarse draw tessellation, hidden cells, seams, orientation, triangles/ngons. Distinguish coarse mixed read from user-authorized edits; verify GPU readback/manual output. Strict uniform-cell Pick is experimental, not complete UX.
5. T12.5: shared sparse Undo capture contract and budgets, native channel-specific payload exchanges, per-consumer invalidation acknowledgement, pending persistence vs cache dirtiness separation. Fine protection including partial masks and hidden cells. Geometry/normal and mask/visibility dependencies explicit.
6. T10.5: versioned non-destructive Quad master migration ONLY after mixed conversion policy, file compatibility, topology remap, subdivision, Delete Higher, save/reopen, Undo/Redo, extract and all-level tests. Keep schema0 readable and known-good installation. Shared overlay is not proof of persistent Quad authority.
7. T11: controlled CCG scalar grain A/B, full-batch actual route, current Paint/Blur/Smear benchmark, allocator attribution, CPU/GPU dirty bytes, completion timing and safe cache reuse only with complete validity contract. Avoid adding new caching before revision proof.
8. T12.6: native cumulative validation and portable core/adapter inventory. Freeze clean 5.2.3 candidate and compare actual upstream 5.4 API and features before isolated selective port. No direct merge main.

### Required joint release gates
- Same logical categories across L0-L7 (mixed coarse footprints explicitly represented); both triangles same displayed cell category; Pick, Hide, Extract, automask use the same cell address and policy. Include thin surfaces, seams, nonplanar cells, topology edits and both draw densities.
- Mixed native Sculpt -> Paint -> Mask -> Face Sets -> Hide history, Undo/Redo every step, exact independent channel fingerprints, save/reopen, retained data and topology invariants; extend from existing L7 suite to lower levels and all layers/color masters.
- Fault injection, stale owners/views, unknown schemas, allocation/transaction budget refusals, hidden and partially masked fine footprints, no mutation on refusal.
- Native compile and tests Windows/Linux plus standalone reference sanitizers. Actual native visual gates and performance/memory comparison; no promotion solely from CI.
- Preserve previous T09.11 binary and fixture. Cumulative strict runner after one coherent build: run_t09_candidate.ps1 -ExhaustiveT09 -CellAuditT10 -SharedAuditT12 -StressRepeats 5 -SkipWintab; run_t11_ccg_ab.ps1 -Repetitions 5 -SkipWintab. New code has not been compiled natively; the prepared scripts can require fixture/API corrections, never weaken correctness gates.

## T12.3 / T10.3 — first portable integration checkpoint
- New BKE_multires_payload_shadow.hh: independent runtime payload identities and generations, explicit writer coverage (default none), unknown-write/restore invalidation and retirement. Channel revisions are independent from PBVH notification counters.
- QuadShadow connects existing categorical staging with ChannelPlan, requires cell schema, exact ordered binding, separately established orientation and protection proof, and covered FaceSets/Mask/Visibility/Topology revisions. Replacement payload budget only. No publish API or native writer change.
- Existing cross-platform facesets reference executable runs the new test across all 64 coverage masks; tests stale stamps, independent color identities, unknown writes, protection, budget and no source mutation. CI pending at publication.
- This is a portable reference contract, not native authority: real layer/attribute lifecycle, external writers, ordered orientation proof and protection acquisition are still unconnected. Native adapter must serialize and prove them; no cache authorization, no file format or Undo change. Do not mark T12.3/T10.3 complete or start porting.

## T12.3-B native writer audit
- 120 reviewed source anchors across 17 files; see T12_3_NATIVE_WRITER_AUDIT.md and machine-readable tests/t12_native_writer_inventory.json. Includes direct writers, synchronization, lifecycle, resize, Undo and topology. Lexical discovery script audits tracked source, not a proof of coverage. Existing reference Actions for 340da28b568b and 4eee0ec92838 both passed. Native hooks and caching remain disabled. Full-tree scan and alias review still required.

## Compatibility and future development objectives (2026-12-02)
- See [SHARED_MULTIRES_COMPATIBILITY_AND_FUTURE_GOALS.md](SHARED_MULTIRES_COMPATIBILITY_AND_FUTURE_GOALS.md) for the interoperability contract, directional .blend acceptance matrix, explicit standard export research, portable core/adapter boundaries, performance constraints and dependency map for the existing BSE roadmap (physical brushes, Quick Pose/Posed Symmetry, Shared Microgeometry, baking, Mesh Wrap, instances and Cycles).
- Native storage and standard APIs are the default compatibility target; extended data may require explicit lossy conversion on a separate copy. Runtime registry must not require DNA changes. No cache authority before complete relevant writer coverage; CPU fallback required. Avoid global scans/copies/locks in the dab path.
- Future features are enabled by shared infrastructure, not claimed delivered and not additional pre-port implementation requirements. Maintain the T12/T10/T11 sequence and native gates. Audit reference Action 46867165364 passed; this does not prove a native build or compatibility.

## T12.3-C/D — revision axes and indirect writer discovery
- Reference MutationLedger now separates content, storage and metadata stamps and per-channel axis revisions; retains conservative union for existing ChannelPlan and QuadShadow. Identity stable across confirmed changes; creation/retirement affect all axes. Unknown changes invalidate all and revoke coverage. Topology/restore still require invalidation and a fresh binding; view epochs remain in T12.2 Ledger. No native hooks, cache reuse or fine-grained consumer authorization introduced.
- Added 35 channel/axis matrix cases plus no-op, stale stamp, invalid axes, retirement and unknown change assertions. Reference tests pending.
- Added 26 indirect candidate anchors to inventory (RNA, generic attributes, filters, expand, hide, blur/smear). Total 146; no coverage proof. Whole-tree lexical scan (source/blender and scripts) now separate Linux CI job with JSON artifact and required summary gate. Alias/dataflow and native ownership review remain open; generic matches can be false positives and indirect writes may evade the scanner.

## T12 native campaign / first Mask preflight hardening
- T12.3-C/D reference and writer-audit jobs passed: 7,272 files, 412 candidate files, 3,596 lexical hits, no missing anchors. 35 revision-axis and 64 shadow cases passed. No coverage proof.
- Mask flush now preflights the entire selected CCG source before writable CustomData acquisition; previously a late non-finite value could leave earlier grids written. Signed-zero copy policy retained via per-grid bitmap; only selected grids scanned. This is a bounded native source correction, NOT full atomic publication, allocation failure handling or authoritative revision integration. Native compilation and A/B required.
- See T12_NATIVE_CAMPAIGN.md and tests/run_t12_native_campaign.ps1 for single installed candidate, independent suites, incremental JSON outcomes, optional CCG A/B. Full release gates remain open. Next T12.3-E/F: scoped writer outcome contract and actual Mask ledger integration, with fault injection; T10.3-B after that.

## T12.3-E/F — scoped native Mask writer pilot
- Prior Mask preflight/campaign CI completed all eight jobs successfully. Native execution still pending.
- New BKE_multires_writer_scope.hh distinguishes rejected-before-writable, unchanged, committed axes and unknown/abandoned writable outcomes; unknown effects invalidate coverage, no rollback. 18 reference scenarios added to existing matrix (CI pending).
- Opt-in BLENDER_MULTIRES_MASK_WRITER_T12 diagnostic in multires_flush_mask_brush_updates, verified original modifier membership and owner key. Uses a fresh scope-local payload identity with coverage=0, not persistent identity across calls. Observe content via bitwise comparisons on selected grids; materialization/level replacement conservatively records content+storage, writable layer pointer replacement records storage. Scope trace reports authoritative=0. Existing untracked L0, Undo, other flushes and generic writers remain open. No cache authorization.
- SharedT12 launcher enables this diagnostic. Native compile and mixed history required; marker proof and fault injection pending. Do not equate reference success with Blender native validation. Next: route-specific fault injection and Quad native staging, then cumulative campaign.

## T10.3-B — diagnostic native bridge (partial)
- Existing opt-in uniform legacy import/brush shadow now stages actual selected cells through shared categorical stage_transaction and ChannelPlan using a private temporary-model epoch. Compares every resulting category to the existing native shadow oracle; never publishes to DNA. Mixed legacy input remains refused. This bridge deliberately does NOT claim native owner, orientation or retained protection proof, and does not authorize QuadShadow persistent staging. Native writes remain legacy.
- 36 level-pair reference cases added. Native campaign adds an isolated QuadWriteShadow suite; strict markers require actual uniform-grid oracle comparison and no mismatch. SharedT12 requires actual Mask content commit trace and no unknown/invalid outcome. A fixture with no uniform candidate fails evidence, not necessarily correctness; do not weaken the gate. Native compile/run and dedicated fault injection remain open.

## Native preflight fault gate
- SharedT12 now injects a synthetic rejection after Mask source preflight and before any writable acquisition, then compares selected persistent descriptor/value fingerprints and scope stamp before running the normal write. Strict launcher requires PASS and rejects any FAIL. This is diagnostic only; it is not actual NaN injection, exhaustive descriptor validation, allocator fault injection or a rollback guarantee. Existing reference checks for NaN/Inf remain. Full campaign now has 10 isolated functional suites and optional CCG A/B. Native compile/run required.

## Cumulative candidate audit — Windows launcher correction
- CI 46870279778 and 46870536093 Windows failed in PowerShell parser before reference C++ execution. Linux reference, audit and completed sanitizers succeeded. Root cause: an escaped replacement expanded the regex end anchor/quote and duplicated the launcher tail. Restored from 1cae75787923 and reinserted strict Mask/Quad evidence gates literally. No gate removed. Added direct Quad edit header dependency; campaign manifest uses same-directory temporary file and atomic replacement. New CI must be green before native compilation. No native build executed.
