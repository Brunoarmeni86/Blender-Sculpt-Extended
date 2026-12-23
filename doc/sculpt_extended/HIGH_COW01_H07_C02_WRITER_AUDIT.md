# HIGH-COW01 — H07-C02 structural writer admission audit

Date: 2026-12-23. Read-only source review pinned to C01 implementation `b303ea7f2d6dc8f7b9363b8fd67c1b8aa45c7542`. No production code change; master/CoE sharing stays disabled. This companion document deliberately avoids modifying the active H07 ledger while queued builds qualify earlier pins.

## Native continuity (independent verification)

- H06 [run 51310338582](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51310338582), job 158507579949: native compilation/install and 72/72 tests PASS; bounded private exact High A/B including layer-owner receipts PASS. New executable SHA256 ED6FE84F34B9F9F54418AFDC19BBDEB6CFAC3E1C0679EF0D6E751BC4ECAFC388. Original checkout restored; BUILD10, M05, H05 and L5 fixture protected before/after. This is not master COW qualification.
- H07-B01 run 51320770841 job 158543125756 running at review; C01 run 51321231962 pending. Both have independently pinned source and share runner concurrency. No duplicate job requested.
- Earlier FINAL-QUAL-L5 51162118837: all 12 stages PASS, including exact native Undo/Redo/reopen geometry, five memory roundtrips and representative symmetry/Separate. Activation not certified; persistent layer9 grids_hash discrepancy remains open.

## Direct writer audit (source observations)

Line numbers below refer to pinned C01 source, not a moving branch. `layers` = source/blender/blenkernel/intern/multires_sculpt_layers.cc; `multi` = source/blender/blenkernel/intern/multires.cc. Native-layer runtime attachment currently enabled only in the gated private reader. These are prospective blockers of live attachment, not observed production crashes.

| Route | Evidence | Required boundary before live owner admission |
|---|---|---|
| Subdivision / resample | layers 2552–2705: validates all participating grids then allocates/interpolates one replacement at a time; frees old raw High at 2674 and changes descriptor metadata. | Structural ownership materialization before old descriptors can be released or rewritten; preflight every participating layer before any domain publication. Preserve one-grid-at-a-time memory bound, sparse zeros and hidden bitmap resolution. |
| Merge visible / Bake to Base | layers 2718–2825: base writable CustomData at 2784, then layer remove or raw release at 2814. | Removal already flows through free_layer, but reset-in-place does not. Establish attachment clearance on affected layers BEFORE the first base write, not after publication. Distinguish CustomData base ownership from layer High ownership. A refused layer preflight must not leave the base baked and layer payloads still present. |
| Separate / topology remap | layers 3933–4010: legacy_transfer_descriptor at 3988, then free_layer and swap directory. | Materialize or refuse before the first transfer: retirement after descriptors have been disarmed is too late. Keep journal-owned Separate and corrected routes on independent legacy storage. Do not mix owner-token and journal cleanup authorities. |
| Merge layers/groups | layers 5140–5295: validated sparse merge; legacy_release at 5262, allocation at 5274, direct stores at 5282. | Writable destination legacy handoff before publication; retained source pages read-only until their owning layer retires. Do not mutate shared destination first; maintain sparse semantics and source independence. |
| Shrinkwrap bake | layers 6392–6621: Subdiv/CCG and reshape context retain readers through candidate computation; existing pages receive direct memcpy, absent ones legacy_publish_missing at 6607. | Retire or prove retained CCG/reshape readers independently safe before publishing; stage/apply all affected pages via scoped regional transaction or materialize before legacy publication. Reuse existing candidate delta buffer; avoid extra full-layer copies without measurement. |
| Texture displacement bake | layers 6622–6780: finite staging of candidate Z; direct existing-page Z writes and missing-page legacy publication. | Preserve original X/Y, mask and sparse behavior through checked transaction. Do not treat Z-only write as ownership-safe. Retire/invalidate associated readers and preserve shader/texture evaluation ordering. |
| Delete Higher | multi 21016–21140: validates remaining samples; raw release at 21123, descriptor resize / delete and level change. | All participating ownership checks before first base/layer topology mutation; layer runtime must not remain attached to replaced descriptors. Keep independent color/Face Set resolution and L0 deltas. |
| Raw grid_ensure | layers 6785–6839: attached layer refuses mutable alias; legacy path allocates sparse page and may invalidate cache. | Refusal is correct protection but not writer migration. Audit every caller for failure propagation and no fallback raw write. |
| Layer destruction/copy | layers 3003–3025 retires owner before descriptor deletion; 5943 reuse refuses attached layers; 6010+ deep copy independent. | Retain as existing safe baseline, not evidence that preceding structural mutation is covered. |

## C01 integration findings

The C01 patch introduces a managed-only path inside multires_sculpt_layer_commit_top_level_local: legacy route refuses attached High if PERF02 is not selected; attached existing page allocation extent added to stage budget; sorted dirty page list, staged_write before publish, descriptor identity revalidation, existing master-write invalidation, all-or-nothing managed publish. Raw legacy writes remain only in the unbound branch. The current native added test exercises the owner transaction, not a live brush pipeline with a master attached. Caller fallback, reader exclusion, destination alias lifetime and failure after invalidation still require a native witness. Do not enable live adoption simply because private A/B and new owner gtests pass.

## Recommended next coordinated implementation (not yet implemented)

1. C02-A: establish a common structural-write preflight over the **entire affected layer set**, including owner identity, writable/reader classification, descriptor identity, and reader retirement contract. A per-layer loop that materializes a prefix and then refuses is not an all-layer atomic guarantee. Keep attachment OFF until this boundary is implemented and tested. Prefer explicit refusal where no safe materialization path is proven. Distinguish logical data unchanged from representation unchanged.
2. C02-B: migrate structural publication boundaries (resample, truncate, remap, merge, Bake to Base) above. Retain numerical preflight, existing ownership helpers, correction journals and cache hooks; no new global pointer registry.
3. C02-C: migrate Shrinkwrap/texture displacement using staged candidate buffers and scoped regional publication or explicit safe legacy fallback; test reader retirement including separately owned CCG and invalidated evaluated meshes.
4. C02-D: audit remaining external reshape, Undo swap, Symmetrize, persistence/MemFile and grid_ensure callers before master attachment. H07-B01 runtime pointer clearing by itself does not certify serialization of live aliased payloads.

## Native acceptance matrix

Run first on disposable L2/L3 fixtures, with protected prior binaries and fixtures, then L5 if exact gates pass. For each enabled route compare legacy OFF and candidate ON using common stored input, actual registered operator and complete receipts. Require non-vacuous mutation, correct sparse/hidden semantics, exact expected geometry or existing documented oracle tolerance, source/retained-reader isolation, unchanged untouched page identities where promised, correct retirement, fault-before-publication no-op, validUndo/Redo plus independent save/reopen, protected file hashes. Inject refusal at first and last participating layer; specifically test that Bake to Base produces no partial base publication, and remap performs no partial descriptor transfer. Measure process private/working memory and allocation/copy counts independently, not summed avoided allocations as RAM saved.

Status: **AUDIT_PARTIAL / NATIVE_C02_NOT_RUN / MASTER_ADMISSION_CLOSED**. No release promotion, no new compilation or test dispatch from this audit.


## C02-A — fail-closed implementation checkpoint (2026-12-23)

Implemented a read-only common `LayerHighRuntime::legacy_write_allowed` / `legacy_stack_write_allowed` predicate. An attached owner is refused regardless of reader/writer mode; this is intentionally a containment step, not an automatic materialization or a synchronization primitive. The stack scan does not materialize any layer, so first/last-layer refusal cannot detach a prefix.

- Legacy zero-payload compaction skips attached mirrors (both single-grid and stack routines).
- Resample rejects the affected stack before touching layer payloads or cache.
- HR Merge/Bake to Base rejects an attached visible participant before the first base displacement publication.
- Corner remap public entry, preflight, raw transfer and tracked Separate transfer reject an attached stack before their publication; retain journal-only cleanup ownership.
- Merge/group flatten excludes attached participants before destination stores.
- Shrinkwrap and texture-displacement bake refuse attached active destinations before computing/publishing their candidate.
- Delete Higher checks the whole layer stack before flushing sculpt edits and again at descriptor validation before truncation, covering the public entry and the native payload mutation boundary.
- Added real layer-stack gtest `H07LegacyStructuralRefusalPrecedesStackMutation`: managed layer first/last, resample/remap/merge refusal, unchanged descriptors and payload values, successful legacy resample after explicit owner materialization. Requires native execution; not a passed native test yet.

Limitations: this is guard coverage of the audited functions, NOT completed C02 migration. Outer subdivision caller ordering, CCG reader retirement, remaining raw writers, Undo/MemFile/serialization, full operation-level rollback and master-wide admission remain open. No automatic handoff inserted, no master adoption enabled, no default change, no measured memory improvement. Source review only; B01/C01 were already queued on BRUNO-BSE-01 and this tranche must be qualified on its own source pin later. BUILD10 untouched.


## C02-B — whole-stack structural handoff primitive (2026-12-23)

Implemented `LayerHighRuntime::materialize_writable_stack` as a separate, explicitly invoked two-phase operation. No production writer invokes it yet; C02-A fail-closed guards remain intact. Caller must prove external serialization, retired mutable/evaluated alias consumers and cache invalidation; immutable independent retained page owners may survive. No automatic reader promotion.

- Stage a private copy only for each shared allocation, including full allocator extent; preserve sparse nulls and move exclusive pages without copying. Explicit aggregate payload copy budget applies across the complete participating stack; metadata/allocator overhead is not included.
- Refuse null/duplicate participants, overlapping attached descriptor ranges, foreign owner identity, reader attachment, stale directory identity or mirror layout, and newly shared formerly exclusive pages. Stage all owners before checking every commit witness. No owner slot or native descriptor changes before whole-set validation; final transfer/retirement is non-allocating under the existing external exclusion contract.
- On staging refusal or allocation/length exception, temporary copies are destroyed and the entire native layer set remains unchanged; copied-byte receipt is updated only on success. A zero-byte handoff of exclusive pages is possible without copying payloads.
- Added three native tests: `H07StackStructuralHandoffCopiesOnlySharedPages` (aggregate budget, duplicate/reader refusal, exclusive pointer transfer, shared capacity, sparse pages and retained reader isolation); `H07StackStructuralHandoffRejectsLastLayerDrift` (first/last stale layout never materializes a prefix); `H07StructuralHandoffRejectsNewReaderAndStaleRegion` (new sharing and regional publish invalidate the staged handoff). Tests are published but not yet compiled/run.
- Next: prove outer operator mutation/reader-exclusion boundaries (especially subdivision and base writes), integrate the stack handoff transactionally into a selected structural operator only after native qualification, then migrate the remaining audited routes. This is not a master/CoE attachment admission, not durable Undo/MemFile certification, and not an observed RAM improvement. No production flags or previous installed binaries modified.


### Native receipts and next workflow checkpoint

- H07-B01 [run 51320770841](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51320770841), job 158543125756: **SUCCESS**, 80/80 native tests and bounded private exact A/B, source d61cfe3e43fbaf15648d08b9ba931c1d5657732d, executable SHA256 DFCAB35B05175E0CF2B2B1DB4A1E48A578570817E4E7306E5DE3E93ED9044D27. Protected baseline/candidates/L5 and restored checkout verified in logs. No production master sharing proof.
- C01 run 51321231962 job 158551422029 in progress; no result asserted.
- C02-A manual workflow infra 631c2b0ce0a6bc76ab7682c15531994a48df10b9; C02-B cumulative manual workflow infra f1073e657e82b0b5415b88f1f188d188176750b1 pins fdd4f80a34e2171279afd3ecbcd4456c5df8bcec and requires at least 85 tests including all three new C02-B cases. After C01 review, prefer cumulative C02-B qualification instead of recompiling separately for C02-A. Neither manual workflow dispatched in this checkpoint.


## C02-C — real subdivision/conform publisher containment and detached structural integration (2026-12-23)

Pinned C02-B review found that native subdivision does **not** go through `resample_all` for its principal Legacy/Compact routes. In `multires_reshape.cc` at 2302–2312 the publisher swaps each live layer descriptor with scratch, at 2340–2351 it changes empty descriptor extent, at 2570–2584 Compact releases old empty page allocations and exchanges staged layers, at 2970–3018 L0 exchanges directories, and at 5213–5229 Legacy exchanges staged layer grids. These paths bypass the earlier guard on the separate resample helper. The entry at 3135 invokes admission before flush/remap; however this alone must not be interpreted as a reader retirement contract.

- Added common stack refusal in actual subdivision admission, Compact entry, L0 directory staging, post-flush entry, and immediately before Legacy/Compact writable target preparation. Debug assertions at descriptor publication document the invariant. Numerical kernels, optimized subdivision flags and legacy scratch lifetimes remain unchanged.
- Layer-aware Conform at 6414–6425 directly swaps source/staged directories after base/cage publication. Added early whole-stack refusal and prepublication recheck before cache invalidation or writable base access. Moved its diagnostic print after null validation to avoid dereferencing a null modifier on refusal.
- Level synchronization has its own `multires_del_higher` entry (multires.cc 20996) that bypasses the interactive Delete Higher entry: added guard before and after the flush/rebuild boundary.
- Reader exclusion finding: `multires_native_boundary_gate` (multires.cc 13337) is opt-in and not a CCG/PBVH lifetime pin. `multires_retire_sculpt_view_after_flush` (20396) invalidates proof and frees PBVH but explicitly does not destroy independently MeshRuntime-owned CCG. Therefore attaching the stack materialization primitive automatically to live subdivision/Conform/Delete Higher would not yet be justified. Shrinkwrap and texture-displacement live writer guards remain; their independent reader retirement is not certified.
- Added real detached-layer native integration test `H07DetachedStackHandoffEnablesRemapResampleAndMerge`: C02-B two-layer batch handoff, one independently retained reader, transfer of exclusive page, actual remap with nontrivial reversed corners, resample to L2, actual merge, sparse preservation and exact numerical witness (4+9=13), original reader remains unchanged after source stack destruction. This invokes native layer functions on isolated stack data, not the registered UI subdivision or Conform operator, and not a real master attachment. Native test not yet run.

Status: **C02-C partial implementation / live admission CLOSED**. Next work: qualify cumulative C02, prove full reader census and reader retirement, then admit explicitly bounded live routes. No claimed process-memory benefit or release-build promotion.


### Cumulative C02-C qualification schedule

Infrastructure commit `25deb3b5b923c859449901823f5add3580fe4026`, workflow [H07-C02-C native](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/workflows/high-cow01-h07-c02c-native.yml), pin `e4bf773b4d322722a017f0914a489c7668b5ba26`. Requires 86+ native tests and all four C02-B/C named cases in addition to C02-A. Workflow push trigger uses same non-cancelling local machine concurrency, isolated install and prior binary/fixture protection. New first step verifies the exact C01 run is completed SUCCESS before compiling C02; no C02 build on an unqualified C01. Prefer this cumulative campaign to separate C02-A/B manual builds. Observed run(s): 51324230327 (pending). No native C02 results asserted.
