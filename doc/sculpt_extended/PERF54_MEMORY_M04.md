# PERF54 memory audit — M04
Donor f31c49406887e183cd534bbc4db211cbd1bdc2b4 (5.2.3 RNA-FIX01). BUILD10 remains frozen. Experimental work here before selective 5.4 port.
## M03 measured baseline
Background LionSculpt L7, 7024 base faces, 10 layers, nine visible. Private bytes are committed process memory, not physical RAM.
| Profile | Peak private bytes | Stable private bytes | File bytes |
|---|---:|---:|---:|
| Original |22481584128|22431457280|5920650567|
| Hidden |22477938688|22429777920|5920650336|
| L1 |18906173440|18905853952|5920650349|
| Empty |6727892992|6725820416|965674527|
| Consolidated |7287021568|7237861376|1532824533|
Infrastructure runs 50797611977 (7 successful profiles, consolidation poll failed), 50800490587 (Object Mode passed, Undo checkpoint refused), 50801362796 (FIX04 both consolidation profiles PASS). Native bake retained one hidden layer. Original SHA256 unchanged. Preparation peak 33381642240 bytes, elapsed 262151 ms. No numerical surface equivalence or Undo/Redo round-trip certification yet. Deletion changes geometry; consolidation changes editability. These are diagnostic variants, not proposed optimizations.
## M04 gates
A: inventory allocation owners and lifetimes; B: persistent vs transient; C: original/evaluated copies; D: hidden layer materialization; E: dense/sparse representations; F: quantitative attribution with non-overlapping accounting; G: select changes only after measured evidence.
Measure logical size, allocated capacity, shared ownership and allocator overhead separately; avoid counting shared buffers twice. Capture load, level transition, visibility, commit, undo and save/reopen. Compare process private bytes and working set, report unattributed residual. Preserve native checks, layer identity, numerical surfaces, Undo/Redo and original files. All local operational files under C:\BSE-Release. No algorithm changes yet.

## M04-A — source census, first pass (2026-12-21)
Inspected exact experimental donor sources, no functional changes.
- DNA_modifier_types.h:1238ff: MultiresSculptLayer owns MDisps directory, per-grid displacement payloads, base_deltas, residual_stage and axis_stage. Layer visibility and UID are metadata; legacy UID zero is not unique.
- MOD_multires.cc:154–171: copy_data clears destination, generic shallow struct copy, discards borrowed list links, then calls multires_layers::copy. Copy flag is available, but this call does not select a reduced layer copy based on it.
- MOD_multires.cc:188–198: free_data retires runtime Subdiv readers before clearing layer owners; separately owned evaluated CCG is not covered by that barrier.
- multires_sculpt_layers.cc:5892–5968: copy_measured_payload uses MEM_dupalloc; copy_layer allocates a fresh directory and duplicates base, residual, axis, high displacement and hidden payloads where present. Existing omit_high/omit_corrections/retained_corners options are not evidence that normal evaluated copies use them.
- multires_sculpt_layers.cc:5970–6013: detached Undo clone and user duplicate use copy_layer; user duplicate assigns new UID. Do not weaken independence.
- MOD_multires.cc:1101–1154: blend_read eagerly reads all present layer arrays and per-grid displacement arrays regardless of visibility or active sculpt level. Lines 1163ff explicitly preserve float bits and reject unconditional legacy zero-grid compaction as unproven.
### Existing instrumentation
MOD_multires.cc:110–150 AUDIT14_MODIFIER_COPY reports descriptors, layer_base, layer_disp, layer_hidden, color, facesets, copy flag and elapsed time. Gate native_lifetime_probe_enabled() must be inspected before running. This counter does not separately account for residual/axis arrays. multires_sculpt_layers.cc:6022–6029 gates copy trace on BOTH T1539_AUDIT11_FIXTURE=1 and BLENDER_MULTIRES_LAYER_COPY_TRACE_AUDIT17=1; inspect fixture side effects before enabling. sculpt_cold_v01::Scope also exists.
### Next M04-B
Inspect diagnostic gates and fixture mutations; reuse safe existing instrumentation on disposable copies with RNA-FIX01 executable. Record original/evaluated copy count, bytes, lifetimes and phase markers; distinguish cumulative copied bytes from simultaneously live allocations. Measure against M03 baseline. No attribution of the entire 14.63 GiB difference to copies yet. No ownership changes before reader/writer census and regression tests (Undo/Redo, Separate/Join, save/reopen, layer visibility and strength, geometry comparison).
Owner scope: maximize practical improvements within current architecture on 5.2.3; full virtual geometry/out-of-core redesign deferred. Preserve BUILD10 and exact numerical semantics; no lossy compression. Retain compact reports and original benchmark fixture before removing generated large test copies.

## 2026-12-21 — M04-B01/B02 native evidence and M05 entry

- Diagnostic source b7888e150d49; independent BLENDER_MULTIRES_MEMORY_AUDIT_M04=1; default OFF. Native build run 50806953942 succeeded.
- Infrastructure workflow FIX02 38d73e09571a; run 50810432470 PASS 4/4. Earlier failures: missing fixture, then fixture level mismatch. Persistent fixture C:/BSE-Release/fixtures/LionSculpt.blend, 1516673515 bytes, SHA256 CBEA55B276005E8CB97E433A3DB38898C3244FB94E2B1C8B7A3D8AAF06FA5E30. Original hash check passed. WildAnimal.005 total L6, initial Sculpt L4, ten layers, nine visible; secondary Sphere L5 one layer. This is a new baseline, not identical to M03 L7.

| Profile | Peak private bytes | Lion payload COPY events | Result |
|---|---:|---:|---|
| A05 | 5976309760 | 4 | PASS |
| B05 | 6013194240 | 5 | PASS |
| A06 | 5923704832 | 3 | PASS |
| B06 | 5968232448 | 5 | PASS |

Each Lion COPY inventories 1442761264 bytes, 17 copies total, 24526941488 cumulative bytes (not simultaneous residency). Sphere excluded. FREE_BEFORE is not proof of actual release. Copy flags 2491655; decode against source before attributing exact semantics. Hide phase L5 1.2102 s, L6 3.6473 s. Peaks include restoration to L6. Report C:/BSE-Release/reports/PERF54_M04_B02_50810432470_1. Detailed archive-derived statistics require independent verification before admission; only Actions log evidence admitted here.

### M05-A01/A02 — initial source census, not complete

BLI_implicit_sharing.hh provides ImplicitSharingInfo, add_user, is_mutable, remove_user_and_delete_if_last, ImplicitSharedValue. Candidate reuse, not yet proven compatible. multires_sculpt_layers.cc: copy_layer 5904, directory allocation 5954, deep displacement copy 5962, detached clone 5973, user duplicate 5996, copy_impl 6015, ordinary copy 6134, sparse allocation 6674. Pointer independence checks 3608–3640 require preservation of semantics. Census all direct and indirect writers, frees, ownership transfers, serialization, subdivision, Separate/Join, Undo and concurrent readers before enabling sharing. First candidate restricted to proven eligible evaluated Depsgraph copies, independent directories, page-level detach before mutation, last-owner release, default-off fallback; no .blend format change or lossy representation. Keep deep copies for user duplication, detached Undo and topology operations initially. No functional patch yet. BUILD10 frozen. Validate bitwise geometry, lifetime, Undo/Redo, save/reopen, memory and timings; separate Axis/Residual fixtures required. Owner direction: optimize 5.2.3 experimentally then port to 5.4.

## M05-A16 — Candidate architecture and admission gates (2026-12-21)

Status: source audit partial; no functional sharing enabled. BUILD10 frozen.
Evidence on this branch:
- MOD_multires.cc dba5a42baa65fe817610d7de6343a58aa0125286: copy_data 207–227 deep copies layers; free_data retires modifier runtime before clear; blend read 1195–1237 preserves Undo payloads, legacy compaction excludes MemFile.
- multires_sculpt_layers.cc c15b61fe966e0753743f2e39607c07a642f9ccc5: free_layer 3002; copy_layer 5904–5968; clone_detached 5970; grid_ensure_impl 6644–6680. Direct writers bypass ensure: resample 2627–2678, bake 2806–2817, remap transfer 3972–3994, merge 5254–5278, Shrinkwrap 6456–6464, texture 6614–6625. Preserve staged publication without allocations; pin merge contributors before detach; transfer ownership with directory entries.
- sculpt_undo.cc 3092910019aa8589a04523196090bedb8b2af02f: packed regional validation 879–897; structural clones 6066/6095. Keep deep Undo initially.
- subdiv_displacement_multires.cc 79d96d693ba03d671bdb50465939a0b53c42fc30: RC2 private leases 106–240, owner transfer before binding 1295–1301, actual destruction 1021–1030. RC2 rejects master alias; do not silently relax this contract.
- BLI implicit sharing native strong owners, version and detach are reusable; atomic counts alone do not serialize publication. CustomData sharing is whole-layer, not nested MDisps pages.
- BKE_multires_master_write_observations.hh c958cae135e74320681825d439dfa358ab0bc09e: 151–179 diagnostic gated mesh-scoped observation, caller requires quiescence.
- BKE_multires_reader_census_stable01.hh fa93c22eec800f84fb40962b00a10bc07c89f658: 16–20, 73–76, 189–242 explicitly no pin or concurrent destruction guarantee.
- BKE_subdiv_ccg.hh 8992761697f825604b86ba9bf59f9c1e113377e2: 182–187 cage destroyed after Subdiv; 203–249 journal observations not authority. subdiv_ccg.cc 3a39d0ebdddb5b0481f12fce8c92758c0e1bb89a: 200–224 invalidates publication while retaining dirty footprint; 267–288 dense positions and conditional normals/mask.
- multires_reshape_subdivide.cc d72f44faa9939f5de5bf5f1ddad98c4a02f17a0a: 30–52 base CD_MDISPS write path distinct from modifier layers.

V00: isolated native ownership primitive and unit tests, no production call sites. V01 admission only after exact evaluated-copy flag/call-chain classification, complete writer/release/transfer census, native quiescence proof and evaluator lifetime proof. Independent directories; share high float3 pages only; keep hidden, base, axis, residual, color, Face Sets and structural Undo deep. No persistent DNA format change. Null remains null; preserve float bits; no per-sample synchronization. No fallback after partial publication. No global pointer registry as authority. Runtime metadata location unresolved.
Tests: exclusive/shared mutation, null, signed zero/bit preservation, independent owners, destruction order, transfer, staged replacement, allocation failure, concurrent immutable readers under native boundary, level/visibility/strength, merge/bake, Undo/Redo, Separate/Join, save/reload, GPU retirement, bitwise surface and LionSculpt A/B. No claimed savings until measured. Remaining gaps: external writers, Join, PBVH/GPU quiescence, exact copy flags and correction restore paths. 

## M05-V00 native qualification and V01-A01 copy classification (2026-12-21)
Native Release target blender_test built successfully at f1678002d279883e4e6d49e40358cd521b01151b. Infrastructure FIX02 05b02b1574eb01dd445ae75e4544356099edcb63, run 50845690046, job 156929210163: six MultiresSharedPageV00 tests PASS, LIST_EXIT=0, TEST_EXIT=0, BUILD10 unchanged. Initial RAM preflight failure and subsequent STATUS_DLL_NOT_FOUND resolved; no production integration or memory savings certified.
Observed M04 flags 2491655 = bits 0,1,2,8,10,17,18,21, exactly LIB_ID_COPY_LOCALIZE | LIB_ID_CREATE_NO_ALLOCATE | LIB_ID_COPY_SET_COPIED_ON_WRITE. BKE_lib_id.hh defines these bits; deg_eval_copy_on_write.cc:269–273,299–303 passes that combination to BKE_id_copy_ex. object.cc:211,257–260 propagates flag_subdata to BKE_object_modifier_stack_copy; modifier.cc:321,359–370 forwards flags to modifier callback; MOD_multires.cc:207–227 currently deep copies layer storage regardless of flag. Ordinary BKE_modifier_copydata passes zero (modifier.cc:383–385). This identifies the observed CoW copy class, not an exclusive lifetime or mutation guarantee. Next inspect stack-copy implementation, all evaluated writers and ownership/release paths before enabling shared pages. Keep production behavior unchanged.

## M05 continuation handoff — 2026-12-21
V01-A02 partial source audit: multires.cc blob 5a54d900b08208c2a680d5a273b06c880210dfe4 lines 9734–9752 publishes replacement pointers or writes existing destinations after invalidation; shared-page detach must be staged before publication. Lines 9760–9788 historical diagnostic uses grid_ensure_deferred_cache_invalidation. Lines 16267–16315 reversible RC2 rehearsal exchanges High/Axis/Low ownership, validates old readers and reconstructs new reference; preserve rollback semantics. Lines 21000–21036 delete higher levels allocates downsampled pages and directly frees old disps/hidden; must release shared ownership correctly. sculpt_undo.cc blob 3092910019aa8589a04523196090bedb8b2af02f lines 2930–3010 stages redo samples and missing pages, pairs CCG exchange, swaps sparse retired pointers; 3040–3124 retains original payload/encoded undo until refresh succeeds and validates binding before rollback. Audit remaining rollback body, staging destructors, all direct writers, Separate/Join, stack-copy implementation, evaluated reader lifetime and correction ownership. No production code changed in A01/A02; V00 six tests passed only in isolation.
### Next session operating plan
User wants fewer micro-interventions and asks whether Medium can complete the bulk. Proposed Medium for A: finish source audit; B: design and implement guarded M05-V01; C: native tests, regressions and workflow preparation; then local runner compile/validate, Instant for log checks, Medium if substantial corrections. User requested GitHub handoff to another chat; confirm Medium selection there if needed. Work autonomously in coherent blocks, stop only for material blockers/architecture decisions. Do not claim all integration can finish in one session. Preserve frozen BUILD10, experiment/perf54-memory-m04, no lossy compression, no functionality loss, no artificial memory caps, no per-sample synchronization, no persistent format change. All BSE local files under C:\\BSE-Release. No deletion authorized. Runner BRUNO-BSE-01 private infrastructure main; workflow perf54-m05-v00.yml FIX02 run 50845690046 success. V01 must prove safe detach/lifetime before enabling sharing; if proof incomplete, keep feature disabled and report exact blockers. Validate bitwise geometry, Undo/Redo, visibility, commit, topology, save/reload and memory/performance on LionSculpt. M04 observed 1442761264 bytes per full layer payload copy, not measured savings. Continue M06–M12 only after M05 qualification; port to 5.4 after experimental improvements are validated.


## M05-V01 audit checkpoint A02–A09 (2026-12-21)

Status: source audit, NOT production qualification. BUILD10 frozen. V00 isolated native tests 6/6 PASS (f1678002d279883e4e6d49e40358cd521b01151b); no new native run.

### Source findings
- modifier.cc 300–390: generic copy resets runtime; callback receives copy flags. Ordinary copies remain deep.
- multires_sculpt_layers.cc 2990–3060: free_layer directly deletes pages and directories; allocate_layer_grids preserves base deltas. 3900–4020 remap transfers descriptors and clears source; transfer ownership together. 5190–5310 merge gathers raw contributors before output allocation; pin inputs before detach, preserve exact summation order. 2590–2695 resampling validates first and replaces one grid at a time; preserve coordinate tables, sparse pages and progressive memory behavior. 350–460 legacy zero compaction directly frees pages; do not extend compaction or alter signed zeros.
- sculpt_undo.cc 2700–3220: staged missing/published/retired pointers, direct deletion and rollback swaps/memcpy. Stage ownership before publication, preserve binding validation and allocation-free rollback. Structural Undo remains deep initially.
- multires.cc 19770–19845: exact-page retention, implicit-zero retention and scratch pointer exchange; exchange owner tokens alongside pointers. 20965–21065 Delete Higher downsamples pages, retains L0 and layer identity; release old owners safely. 14480–14565 temporary borrowed descriptor stacks must not become owners implicitly. 16240–16335 RC2 reversible exchange is a diagnostic rehearsal, not general concurrency authority.
- mesh_join.cc 538–845 (blob 5c91ff872321028ae6d7e2cd662965971d8b4ff9): existing SCULPT_JOIN_COMPANIONS_GUARD_V01 rejects persistent companions before geometry changes; preserve guard, native CD_MDISPS join unchanged. Separate ownership ledger requires further semantic review.
- MOD_multires.cc 1160–1245: load reconstructs pages; MemFile excludes legacy compaction. No persistent format change.
- sculpt_ops.cc 3365 onward (4994940ef51c36d61a2ad67c9ebb38bfe487d595): detail symmetry preview validates inputs, clean view, Undo baseline, rebinds object/mesh/modifier after MemFile pairing. Corrected Axis/Low restricted to existing experimental routes. Backend transfer still needs review.
- subdiv.cc 407 onward (60ba7ba1886d54362f363a1f2c1dde355c7b5c67): CPU destruction synchronous; GPU queues and returns before displacement_detach.
- subdiv_ccg.cc 2786 onward: retires diagnostic witness, frees Subdiv, then owned cage; verify CPU-only assumption or deferred cage lifetime.
- draw_cache_impl_subdivision.cc 1758–1833 (527ed319d8fd48e30ca06940677cab77253a05d4): mutex-protected GPU retirement queue; drain sets evaluator type CPU then calls subdiv::free. Retain any required page ownership until actual detach, not enqueue. Queue mutex is not a general master-write barrier.
- deg_eval_copy_on_write.cc 996–1001 (a5ae380ee5729d53bfc2d0d1bbd1182c2a198ca5): discards borrowed edit pointers then frees datablock/data and marks unexpanded. This does not itself prove concurrent reader quiescence.

### Candidate architecture (not approved for activation)
Independent MDisps directories; share only eligible High float3 pages between original and evaluated copies. Explicit owned/shared/borrowed distinctions. Reuse BLI implicit sharing and V00, add adoption, staged detach, transfer/exchange/release. Runtime ownership location remains unresolved; no global pointer registry as authority, no persistent DNA format changes, no per-sample synchronization. Preserve RC2 private leases, sparse nulls, exact bits, all existing operator guards. No fallback after partial publication. Axis/Residual/base/hidden/color/Face Sets and ordinary copies remain deep initially.

### Open gates and next work
A09B: prove evaluator acquisition/release boundaries, CCG CPU-only or cage lifetime, depsgraph scheduling and reader pinning. A09C: select runtime owner location after checking shallow copies, serialization and directory transfer. A08B: finish symmetry backend and Separate transaction review. Complete writer census including diagnostic paths and failure behavior; preserve progressive resampling without promising lower peak when old readers pin pages. A10: cumulative audit and implementation admission. B01–B07: primitive adaptation, lifecycle, writers, Undo, topology, evaluator leases, then default-off activation. C01–C03 native regression, LionSculpt A/B and cumulative qualification. Use BRUNO-BSE-01 and C:/BSE-Release only. Remain Instant during audit; obtain user confirmation before switching Medium for implementation.


## M05-V01 A10 discovery closure (2026-12-21)
Discovery audit closed as a planning milestone, NOT safety qualification or activation approval.
- MOD_multires.cc:84 runtime currently contains only Subdiv and retained topology. Keep payload ownership logically independent of cache lifecycle; physical storage choice remains a B01 design gate.
- subdiv_displacement_multires.cc:242–315, 443–451, 1108–1155: sampled_layers stores raw layer pointers and reads directory, level, count, strength and samples directly. Pinning float3 pages alone is insufficient. Independent immutable descriptor snapshots or a proven lifetime reservation are mandatory. RC2 owns private cage and layer stack (1156–1310), diagnostic only; do not promote automatically. Preserve native directory identity comparisons (819–829, 911–921) and corrected residual rebind (1831–1840).
- multires.cc:20324 onward: LegacySymmetryRetiredPages survives transfer and Sculpt view retirement. BKE_multires_sculpt_layers.hh:101–119 explicitly says it is not a reader lease/global barrier; reserve before adoption. Kernel implementations not located in inspected multires_sculpt_layers.cc; remain a writer census gate.
- editmesh_tools.cc:6800–6860, 7020–7070: unique native layers and protected allocation census, shallow-copy shells disarmed, receiving bundle prepared before ledger handoff. This is a bounded transaction/rehearsal; production Separate coverage remains open. Do not weaken alias checks.
- No new native tests; no production edits; BUILD10 unchanged.

### Admission decision
GO for isolated B01 primitive design/tests after user authorizes implementation mode. NO-GO for production sharing activation until physical ownership placement, all writer/release/transfer paths, descriptor and cage lifetime, native synchronization, failure/rollback and topology paths are proven. Keep default-off and ordinary deep copy. B01 must test adoption, null, exact bits, owner release order, staged detach failure, move/exchange and immutable readers; no new persistent format, global pointer registry or per-sample synchronization. B02+ integration only after B01 evidence. Native validation via BRUNO-BSE-01, C:/BSE-Release. No claimed RAM savings. Resume M06–M12 only after M05 qualification.
