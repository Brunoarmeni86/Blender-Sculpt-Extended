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

## M05-A/B01 and C01 — isolated resident ownership implementation (2026-12-21)
- Hardened V00: typed exclusive allocation adoption, size/overflow validation, allocate-before-retire detach, exact bitwise cloning without zero-filling the replacement. Native BLI generic make_trivial_data_mutable is not used for this detach: its implementation copies and releases before creating replacement sharing metadata. New page sharing info uses BLI strong-user lifecycle with a small nothrow C++ control allocation; typed MEM payload remains guarded. No raw legacy MDisps adoption allowed without allocator and transfer proof.
- V01 directory: independently owned directory, absent payloads, page-copy pinning, explicit page retirement and directory exchange. Snapshot captures UID, level, flags and strength by value and pins High pages independently, but does not yet own native cage/hidden/correction data.
- Regional transaction validates sorted unique edit addresses, prepares only changed shared or missing pages, publishes without further allocation, leaves exclusive pages in place, retains bit-identical pages, preserves signed zero and explicit sparse state. Full replacement directly copies new bytes, not old shared bytes. No whole-directory scan during regional edit or per-sample atomics. Caller must hold a proven exclusive publication boundary. Allocation failures returned by the allocator and throwing staging allocations leave the original unchanged; native allocator fatal OOM policy is not overridden.
- Verification: local C++17 -Wall -Wextra -Werror ASan/UBSan harness 16/16 (six V00 + ten V01). Actual BLI header used, stand-in MEM allocator and assertion/test harness; leak sanitizer disabled due to sandbox ptrace limitation. This is NOT a native Blender run. Native CMake registration added.
- M05 status: A partial (isolated resident owner/directory), B partial (isolated High snapshot only), C partial (isolated regional transaction), D open (native Undo/topology/persistence), E pending native compilation and A/B. The native writer census, runtime owner placement, evaluated-copy integration and CPU/GPU/CCG retirement gates remain open. No production call site changed, no feature enabled, no measured Blender RAM/performance benefit. BUILD10 untouched. No virtualization or persistent DNA change.


## M05-V02 AUDIT06 — implementation handoff (2026-12-21)
Planning closure only. V01 source checkpoint d4d363469b5c4916a9550855a2edd94c2260924d; 16 isolated tests previously reported passing ASan/UBSan, native V01 result not verified here. BUILD10 frozen. All operational files C:/BSE-Release; runner BRUNO-BSE-01. No virtualization, streaming, lossy compression, persistent format change or per-sample synchronization.

### Findings and source anchors
- V00 SharedDisplacementPage and V01 ResidentDisplacementDirectory are experimental references. Reuse BLI implicit sharing; reference count is not a write lock. Adoption requires known allocator provenance and exclusive ownership, not MEM_allocN_len as pointer classifier. Verify weak-owner contract, identity plus generation, recoverable staging failure versus fatal native OOM. Measure sizeof, control-block allocation overhead and fragmentation.
- multires_sculpt_layers.cc 5904–5968 copy_layer already supports omit_high, omit_corrections, retained corners and Separate journal. Introduce explicit copy policy preserving existing combinations. 6644–6680 grid_ensure_impl materializes sparse grids but returns escaping mutable pointer; a region lifetime boundary is required. 3002–3055 free_layer/allocate_layer_grids must release managed pages exactly once. Candidate sidecar associated with native MDisps directory, independent of geometry cache lifetime; no global pointer registry authority. Physical placement not yet proven.
- multires.cc 9630–9795 PERF02 staged validation and seal before publication: extend rather than duplicate. 19770–19845 exact retain, implicit zero and pointer swaps: transfer ownership with pointer, preserve existing comparisons and arithmetic. BKE_subdiv_ccg.hh 203–260 dirty journal observes actual changes, not preventive authorization; distinguish candidate write set from observed dirty set. Where stroke writes only temporary CCG, defer persistent detach until commit.
- MOD_multires.cc 207–227 copy_data currently deep copies all layers; generic copy shallow struct then clears list links. Observed COW flags are classification evidence only, not lifetime proof. 230–260 free runtime before clear is not barrier for separately owned CCG.
- subdiv_displacement_multires.cc 1100–1175 sampled_layers holds raw descriptors; High leases alone insufficient. Reuse PERF06-F16 detached RAII binding, preserve native identity and correction rebind. Compare retaining evaluated directory lifetime versus immutable descriptor snapshot. Cage, Axis/Residual, base MDisps, masks, texture and mapping must remain valid. subdiv.cc 380–450 GPU retirement deferred; reuse Draw queue, release leases on actual destruction, not enqueue. Fixture locks and diagnostic census are not production synchronization.
- Undo regional staged swap/rollback from prior audit: swap owners with pointers, preserve sparse null, allocation-free rollback and binding checks. Fresh fetch of sculpt_undo.cc at attempted path returned 404; locate correct path and reconfirm before edits. Structural Undo remains deep initially. Preserve Separate/Join guards and corrected symmetry restrictions.

### Ordered implementation gates (single coherent Medium session after user authorization)
1. A: inspect V00/V01 and native allocator; fix adoption, failure semantics, weak owner contract, identity; native tests and microbench. Select runtime sidecar only after lifecycle proof; centralize adopt/share/prepare/replace/exchange/transfer/release; preserve legacy and borrowed distinctions.
2. B: classify evaluated copies; implement default-off High-only sharing, independent descriptors/directories, ordinary deep copy. Prove evaluator CPU/GPU/CCG and cage lifetime, use existing RAII and deferred retirement. Do not enable production sharing yet.
3. C: census every direct write/free/transfer including resample, bake, merge, shrinkwrap, texture, subdivide/delete higher, remap, symmetry kernels, grid ensure and commit. Integrate regional prepare with existing PERF02–06; no per-sample Edit staging in hot path. Pin contributors before detach, full overwrite without copying old data, exact retain and sparse null. Native synchronization must cover acquisition through end of write; no fallback after partial publication.
4. D: Undo/Redo, MemFile, Separate, Symmetrize including mask, Join guard, Shape Keys, Global Frame, Draw Transport, keyframes, save/reopen and old files. Preserve correction stages and rollback semantics. Reconfirm all ownership paths before enabling.
5. E: cumulative source audit, native build and A/B same binary OFF/ON. Tests adoption, null, exact bits, owner release order, staged allocation failure, transfer/exchange, concurrent immutable readers, disjoint writes, descriptor lifetime, rollback, continuation stroke. Microbench 1k/10k/100k/300k/1M pages subject to resource budget; measure allocator blocks, metadata, snapshot time, unique live bytes, copied/shared/detached bytes, peak private bytes. LionSculpt L4–L7 where RAM permits, load/stroke/visibility/strength/commit/undo/subdivide/save-reopen, corrected and legacy fixtures. Bitwise deterministic reference, masks/visibility identical, no ownership errors, measurable RAM/copy benefit; proposed regression budgets stroke 2%, others 3% subject to measured noise. Default off until cumulative qualification. Do not claim native pass without logs.
### Performance contract P01–P32 (consolidated)
Eliminate eligible High copies; regional COW; exclusive writes; reuse dirty grids and compact staging; full replacement without old copy; exact retain; progressive release; measure control blocks and batch acquisition before optimizing; reduce temporaries; preserve parallel kernels and arithmetic/frame transport; defer persistent detach for temporary CCG strokes; reuse PERF02–06 and STABLE01 sparse/retain paths; owner-aware swaps; regional invalidation; independent evaluated directories; RAII binding and acquisition at binding time; no reference counting in sample loop; existing GPU retirement; no unnecessary copies on cache invalidation; owner-aware Undo; immutable snapshots and last-owner release. No redundant scans or new allocator without evidence.
### Admission
GO for isolated implementation and default-off integration after user authorizes Medium. NO-GO for activation until complete writer/release/transfer coverage, native synchronization, evaluator/cage lifetime and rollback proven. No new native results or production source changes in AUDIT01–06. Continue M06–M12 only after M05 qualification; port validated work to 5.4. Stop on genuine architectural blocker or local machine requirement, not after each file.

## M05-V02 implementation checkpoint — 2026-12-21
- Compact V00 strong token: one pointer to PageSharingInfo; payload address and extent stored once in the control block. Local x64 layout 8-byte token/40-byte block. Implements delete_data_only and avoids allocating on exclusive_mutable. Preserves allocate-before-retire and typed allocation provenance. No global pointer registry.
- V02 write_region on isolated directory: sorted unique grid requests (Partial / FullOverwrite / Clear), prepare changed shared or missing pages only, no old payload read or copy for full overwrite, no copy for exclusive pages, no payload allocation for clear, O(requested grids) metadata. Existing V01 sample-level apply retained as reference. Errors before publication leave existing contents untouched; explicit noexcept callback must write all samples for FullOverwrite and join all workers before returning, with external publication/acquisition exclusion. No generic rollback after entering this infallible callback. Reuse this only where native kernel contract proves these constraints.
- Concrete native MDisps bridge header: layout and pointer/token match, explicit typed exclusive adoption, share into independent empty descriptor, single-page detach, swap/replace prepared payload and owner, managed release. Preserves hidden/level/totdisp, rejects non-null unmanaged pointers in managed operations. Pointer fields are borrowed mirrors once managed. This is a type-level bridge, not attached to any live modifier. Physical sidecar placement and all native caller boundaries still need proof. Do not mix with raw native deletion or shallow owner transfer.
- Local diagnostics: 27/27 isolated C++17 tests, -Wall -Wextra -Werror ASan/UBSan, real BLI header, stand-in MEM allocator/test macros and matching minimal MDisps declaration; leak detection disabled due to sandbox restrictions. Native CMake registration includes 27 regular tests and 1 opt-in benchmark.
- Stand-in allocator O3 benchmark (not Blender or Windows): 81 float3 samples/page, three repeats, 1% region. 300k pages median deep snapshot 139.364 ms, shared snapshot 2.836 ms, region 1.550 ms; logical deep copy 291600000 bytes vs detached payload 2916000 bytes, exact 100x lower payload in this synthetic pattern. Individual release times varied; no claims of measured Blender or process RAM gains. 100k median deep 41.692 ms, shared 0.992 ms, regional 0.400 ms. Native benchmark disabled by default; run explicitly after the regular tests.
- A partial (compact token + native-type bridge); B partial (snapshot only, native evaluation not connected); C partial (grid-batch transaction + bridge, no native writers changed); D partial (transfer primitive, no native Undo/topology/persistence changes); E native build/A-B pending. BUILD10 untouched, no persistent DNA changes, no virtualization, no live-source activation. Next: native compile, choose explicit runtime token placement independent of geometry cache, migrate all owner paths and prove reader lifetime before any share-on-copy activation.

## M05-V03 — Native exclusive ownership convergence (2026-12-21)

- Native layer compaction, resampling, bake reset, free and merge now route High payload release through the explicit legacy-exclusive boundary. Topology remap transfers the whole descriptor, including Hidden; staged Shrinkwrap, texture displacement and PERF02 Commit publish missing pages through the same boundary. Commit exchange preserves per-grid metadata. Delete Higher uses the explicit release path.
- Deep versus omitted High copies are explicit at the layer copy boundary. No managed alias is published by any native caller; the base CD_MDISPS path is deliberately unchanged.
- Merge allocates an uninitialized grid only after collecting its contributors: the existing dense loop writes all three components of every sample before publication completes. No arithmetic change. This removes one redundant initialization pass when a new page is needed.
- Local isolated GCC C++20 harness with stand-in MEM allocator/DNA/test registration: 30/30 PASS under ASan/UBSan (leak detection disabled). The three additional tests cover legacy publication/release, payload exchange and full descriptor transfer. This is not a native Blender build.
- Admission remains blocked: native descriptors carry no ownership token, and modifier runtime backup/replacement lifetime is not equivalent to layer lifetime. A runtime-only attachment must prove copy, free, remap, persistence and writer lifetime before any managed sharing is enabled. No persistent DNA change, virtualization, global pointer registry, or default sharing in V03. Depsgraph CPU/GPU, CCG, remaining direct writers and undo qualification still open.


## M05-V04-B — continuation checkpoint (2026-12-21)
- Source V03 checkpoint 90679247ee7a79a3e76e04ee6358f6b72d7a9ec9: native exclusive High ownership boundaries; previously reported 30 isolated tests, native qualification still pending.
- V04 implementation 5907c23ae05ab4ba00aeaf5c479082bcc37676ab; tests 525f26aeff85f0ac6b3a50b78e82004191ec8754. NativeHighDirectory in multires_native_high_owner_v02.hh owns independent MDisps descriptors and compact strong page tokens. Snapshot copies descriptors and shares payloads; existing-page write detaches; sparse entries remain null. Legacy initialization stages a deep copy before exchange, rejects Hidden and invalid layouts. No live modifier attachment, no production sharing activation. Two new tests cover snapshot/detach and rejection before publication; not executed.
- Open audit: verify explicit vector include, moved-from invariants, allocation exceptions, descriptor pointer lifetime and mutable pointer escape. Native MDisps layout and allocator provenance must be verified by native compilation. Initial deep copy is not the final zero-copy adoption path. Do not install managed descriptors into legacy raw-free paths.
- Next V04-C: integrate ownership placement and transfer with native directory lifecycle, reuse PERF02–06 regional staging, cover all direct writers/releases and Undo rollback, then eligible Depsgraph copies and CPU/GPU/CCG reader lifetime. Avoid additional parallel infrastructure. Preserve Hidden, Axis/Low, base, masks and exact bits. No production activation until cumulative proof.
- User explicitly requests Instant. BUILD10 frozen; all operational files C:/BSE-Release; BRUNO-BSE-01. No virtualization, persistent DNA change, lossy compression or artificial memory limits. Native V02/V03/V04 results and actual Blender memory/performance savings remain unverified. Update native workflow to exact candidate and actual test count before running.

## M05-V04-C01 — regional exchange checkpoint
Implementation 5db49c6dfc9d6788fe810fa0811c8aa4d1d823e5; test 1fae4f13c2a37bee544b931d1901996cc4abe7d6. NativeHighDirectory::exchange_region validates sorted unique destinations and page extents before exchanging owners and mirroring descriptors. Staging retains old owners for reverse exchange without allocation; rollback requires unchanged binding and external exclusion throughout. Test written, not executed. C02 production PERF02 integration remains blocked on native directory ownership placement and complete raw-free/writer migration. No C02 source change yet. BUILD10 frozen; Instant; no production sharing activation. Native compilation and actual performance qualification pending.

## M05-V04-C02 — partial integration and native qualification candidate (2026-12-21)
- The real PERF02 staged-publish route (existing explicit opt-in, exact-level only) uses a common validated grid writer for missing and existing pages. Full coverage under the locked journal uses a contiguous byte copy, and new fully overwritten pages are allocated uninitialized; partial coverage retains exact sample stores and zero initialization for missing pages. The prepublication seal, all alias/extent checks, native invalidation, failure injection, arithmetic and historical fallback are unchanged. No sharing is enabled by this change.
- NativeHighDirectory can now consume a proven exclusively owned typed MEM legacy directory without copying High bytes. Prepare all control blocks before transferring any pointer; reject duplicate addresses, bad extent and Hidden; source High slots become null only on success. Explicitly scoped detached transfer, not live master attachment. Allocation exceptions during preparation leave source slots unchanged. Move leaves the source directory empty. Region reverse exchange retains previous ownership as before and tests reject wrong extent and duplicate grid index.
- Local cumulative 36/36 PASS under GCC C++20 with warnings-as-errors and ASan/UBSan, real BLI sharing header, stand-in MEM allocator/DNA/test registration; leak detection disabled. Not a native Blender build. Native test target and performance evidence pending. The PERF02 translation unit was not compiled locally.
- Remaining production blocker: no lifetime-safe owner field on live native descriptors, and no global pointer registry or persistent DNA change admitted. Destructive transfer is intentionally not called on a live master; it would clear native slots. All native raw writers, Separate/Symmetrize and Undo/Redo, evaluated-copy and CPU/GPU/CCG retirement still require coordinated integration. Do not mark C02 A–F complete or activate production sharing. No measured Blender memory savings yet. BUILD10 frozen, no virtualization.

## M05-C02 native qualification (2026-12-21)
Source 60e287354340d8b1ffd57c29cbd840b7d99eac40; infrastructure 5c3b5b81be4893090ac710f3b6d56da42f636f27; run 50860537113, job 156980920534. Native build PASS, 36/36 regular tests and 1/1 scale benchmark PASS, BUILD10 hash unchanged. At 300000 pages median deep snapshot 136.999 ms, shared 2.831 ms, regional 1.439 ms; payload 291600000 versus 2916000 bytes at 1% edits. Token 8 bytes, block 48 bytes. Synthetic benchmark, not live Blender RAM qualification. C03 remains open: managed directory lifetime, native free/writer migration, evaluated reader leases and Undo. No production sharing admission.

## M05-C03 native checkpoint (2026-12-21)
Source 30ceec8c02216408e74a7e69432e2898d8785608; infrastructure da6f8a7827d6d4bb4c6c2548db87f583cb670ab4; run 50866063719 job 157000324171. Native build and 39/39 tests plus scale benchmark PASS; BUILD10 unchanged. Exclusive return and independent legacy export tested. RC2 private evaluator leases now use compact SharedDisplacementPage, with exact owner extent checks. Functional RC2 evaluator execution is not established by these unit tests. At 300000 pages median deep 117.954 ms, share 2.154 ms, regional 1.201 ms, deep release 56.268 ms, shared release 2.375 ms; payload 291600000 versus 2916000 bytes. Synthetic, not live RAM. C04 must qualify actual RC2 evaluator and reader retirement before live master sharing.


## 2026-12-21 — Approved scope freeze: finish M05 only

User-approved decision: complete the first memory optimization cycle M05 before opening any further optimization or feature work. M06–M12, additional XPERF work and further porting work are deferred pending explicit review after M05-FINAL. BUILD10 (86b6f5c8fc13) remains frozen.

### Current evidence and next gate
- C02 native: 36 regular tests plus one scale benchmark passed (source 60e287354340d8b1ffd57c29cbd840b7d99eac40).
- C03 native: 39 regular tests plus one scale benchmark passed (source 30ceec8c02216408e74a7e69432e2898d8785608). Production sharing is not yet admitted.
- C04-A candidate 5fdfb3c9515fdd919645cb26fe14d125b2ef54d5: build/install/startup passed; functional campaign failed (infrastructure run 50868706487). Diagnostic run 50872160742: all 11 cells require review; first ordinary cell canonical replay EXACT and hard invariants true, but numeric acceptance false and edited-sample prepublication/preview mismatches. No attribution to M05 established.
- C02 baseline comparison dispatched, infrastructure run 50872921426; outcome pending. Compare identical criteria without relaxing acceptance. If needed, isolate historical divergence or C03 regression before admission.

### Remaining scope
1. C04-A: resolve comparative functional gate and demonstrate actual lease-path coverage.
2. C04-B: persistent High ownership, independent descriptors and lifetime safety.
3. C04-C: eligible Depsgraph copies share immutable High payload; preserve fallback and other data ownership.
4. C04-D: regional copy-on-write, all writer/transfer/release routes and atomic publication.
5. C04-E: Undo/Redo, rollback, continuation and structural operations.
6. C04-F: native cumulative LionSculpt comparison, actual RAM, timing and numerical equivalence.
7. M05-FINAL: cumulative build, compatibility and interactive sculpting review; document results and decide whether to stop or authorize further work.

No new features, lossy compression, precision loss, artificial memory caps or persistent blend format changes. Preserve BUILD10 and use C:/BSE-Release for operational files. Require measured RAM/copy benefit, unchanged numerical and functional behavior, legacy file compatibility and no significant interactive regression. Synthetic page benchmarks are not evidence of actual LionSculpt RAM savings. No production admission until cumulative native qualification. No automatic progression to M06–M12.


## M05 C04 — Regional transactions and private reader checkpoint (2026-12-22)

Source checkpoint: `dfd9be190ca54ba84ad41fb28cdf1302933fe259`.

- Regional staging and checked publication: 44a2f442f474, 3ebf6d4ba832, bfafdfd27474, fcb15f6c500c, 4bc449fdf619, 49adf67e456a.
- RC2 private lease validation and two-pass installation: 6bfe9e0215bc, c82087fb601f.
- High-only snapshot and borrowed-buffer contract: 6abbfa0b77ff, e980ee06f8a2.
- Private descriptor binding, scoped retention and tests: fb56ad5d11f3, 74746a484762, 9525cceea8b0.
- RC2 unlink lifecycle: dfd9be190ca5.

Status: source changes only, not native-qualified. Expected regular test count 47 (39 previously qualified at C03, eight new), plus existing scale benchmark. Prior qualification does not certify the current HEAD. Private reader binding is not integrated into the master or Depsgraph. No measured LionSculpt RAM improvement. C04-A legacy fixture lane deferred by user; not PASS. C04-B through E remain incomplete. Before enabling production sharing, resolve topology generation, descriptor lifetime, writer exclusion, replacement-pointer provenance, and recoverable teardown (the experimental scoped guard currently terminates on invalid unbinding). Validate native compile and tests before further integration. BUILD10 must remain untouched. M06–M12 and porting remain outside the approved scope.


### C04 cumulative native qualification — PASS (2026-12-22)

Source 2a4b0c85b93e8a0087bcc0306bb5fe8e803074eb; infrastructure e53ae8f76db95d145bb4f703f0256d47be4e98e8; run 50950619742, job 157288799957. Native blender_test build and 47/47 regular tests (23 NativeHighOwner, 8 ResidentV02, 10 ResidentV01, 6 SharedPage) plus 1/1 scale benchmark passed. BUILD10 hash unchanged including final check. Report C:/BSE-Release/reports/M05_C04_CUMULATIVE_50950619742_1.txt.

300000 pages, 81 samples/page, median of three: deep 116.124 ms, share 2.579 ms, regional 1.220 ms, deep release 56.703 ms, shared release 2.363 ms. Logical copied payload 291600000 versus 2916000 bytes for 1% region. Synthetic benchmark only, not process RAM or production qualification. GO for further C04-B integration; no admission of master sharing, no C04-A certification. Resolve guard termination and topology identity before production use.


### M05 C04 cumulative native qualification 02 — 2026-12-22

Source `3fb7a16d5db8e7bb76a123acc05ffcf32eca991f`; infrastructure `5733ec616ade44510b2ebc569d5863239ae2fd87`; run [50956698646](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/50956698646), job 157309047397: native build PASS, 52/52 regular tests, 1/1 scale benchmark, BUILD10 SHA256 unchanged. Median at 300000 pages of 81 samples: deep 122.684 ms, shared 2.727 ms, regional 1.243 ms; copied payload 291600000 versus 2916000 bytes. Synthetic benchmark, not process RAM or production sculpt qualification. High-only transfer and reader recovery tests pass. Persistent master ownership, writer exclusion, Depsgraph and Undo integration remain open; C04-A fixture deferred, C04-F LionSculpt pending. No production admission.


### M05 C04 cumulative runs 3 and 4 — 2026-12-22

- Run 50964109364: source b8eeb00d9ff7677b7d9ad4992a8cb749ab1bf3fb; 54/54 native tests and scale benchmark PASS, including sparse ABA and intervening managed write rejection.
- Run 50967439860: source fae5c9d39056a83b98e67c023f1fc7156ad3e8ab; 54/54 and scale PASS; BUILD10 unchanged in both runs.
- Run 4 median at 300000 pages: deep 123.883 ms, shared 2.316 ms, regional 1.279 ms. Synthetic only.
- RC2 private teardown now preindexes retained addresses before publication, scans current descriptors without allocation, including sparse slots. Foreign pointer provenance and structural lifetime remain prerequisites. Cumulative tests do not establish direct RC2 teardown coverage.
- Next gate: direct RC2 lifecycle tests (normal, sparse alias, cross alias, failed installation), then production master ownership, depsgraph, regional writer and Undo integration. C04-A remains deferred; C04-B–F and FINAL remain open. No scope expansion or BUILD10 changes.

### M05 C04 cumulative native run 5 — 2026-12-22

- Source: `566316a4ce2ebbbf9d610d8a481ebfc053a9ef6e`; infrastructure: `7741f4391e674c2fbbdfb952c5049f78312ee746`.
- Run 50969503384 / job 157351168927: 56 regular tests and 1 scale test passed.
- RetainedIndexUnlinksAliases and RetainedIndexPreservesForeignAndEmpty passed. These exercise the index, not the complete RC2 lifecycle.
- 300000 pages, 81 samples/page, median of three: deep 117.568 ms, shared 2.276 ms, regional 1.295 ms; deep release 56.736 ms, shared release 2.561 ms. Copied payload 291600000 versus 2916000 bytes; synthetic, not process RSS.
- Production admission remains blocked on writer coverage, complete RC2 lifecycle, persistent owner lifetime, Depsgraph and Undo publication. No DNA changes; BUILD10 remains frozen by policy.

## Deferred BAKEMASTER01 recovery — user approved 2026-12-22

Finish M05 first; do not start baking implementation or porting now. Preserve and recover existing work rather than rewrite. Verified existing branches: experiment/extended-baking-engine-v01 (3 ahead/33 behind main at inspection), experiment/cycles-extended-performance-v01 (5/33), experiment/xperf-s300-extreme (2067/92), experiment/xperf-virtual-sculpt-core. Inspect integration/full-bse-convergence and audit/master-bse-continuity as well. Historical leads (not verified native evidence): EB01 profiler, image memory, parallel normalization, HQ 4x4, conservative UV, tangent accuracy, CCG/OpenSubdiv reuse, up to eight maps sharing geometry, CP00–CP16, MG00–MG09, MD00–MD13, Q0–Q11. Recover exact commits, binaries, logs and distinguish concurrent map execution from shared preparation. Native multipass build not yet established. Target high-density mesh baking, tile/UDIM streaming, independent map buffers, BVH reuse, CPU/CUDA/OptiX, 1–100M polygon benchmarks and 2K–8K textures; no precision loss. B01 inventory; B02 multipass; B03 Multires; B04 Cycles; B05 microgeometry/displacement; B06 XPERF; B07 build evidence; B08 reconcile BUILD10/M05; B09 benchmark; B10 5.4 port preparation. Deferred until M05 review.


### M05 C04 cumulative native run 6 — 2026-12-22

- Source `fa788f1ca138f44a6543bee1d1d316d1574bf84b`; infrastructure `ff1f22c8cdc1a17fac4bffa05c933843dd17c6de`; [run 50973971263](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/50973971263), job 157365917035.
- Native Windows VS2022 BuildTools incremental blender_test build PASS, 58/58 regular tests, 1/1 scale benchmark PASS, BUILD10 hash unchanged twice. Tests include LegacyCopyPreservesExtentAndHidden and LegacyCopyRegistrationFailureDoesNotPublish.
- At 300000 pages of 81 samples median deep 114.476 ms, share 2.072 ms, regional 1.167 ms, deep release 61.243 ms, shared release 2.286 ms; copied payload 291600000 versus 2916000 bytes, synthetic only.
- Runner BRUNO-BSE-01; source C:/BSE-Release/source; build C:/BSE-Release/build_windows_x64_release_gpu; test executable bin/tests/Release/blender_test.exe; report C:/BSE-Release/reports/M05_C04_CUMULATIVE_50973971263_1.txt. Completed 2026-12-22 04:41 UTC. No new Blender installation or runtime qualification from this test run; frozen BUILD10 installation C:/BSE-Release/install_windows_x64_release_gpu, embedded source 86b6f5c8fc13.

### M05 C04-E — direct regional Undo staging (source candidate, default off)

User asked for a single B–E implementation block through Undo before compiling with Instant. This increment changes the actual persistent layer Undo route, independently of live High sharing. Branch [experiment/perf54-memory-m04](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/tree/experiment/perf54-memory-m04). Candidate code commits `3cf761547f814b36cbf1db33a6239a0ce0bad469`, `4057ece335908b1cf47f7d4b18a34c8bf786875d`; standalone mock test `8aef16882347f1cb82b825f5de02b3f1ee927f09`. No new full native build, install or embedded hash for these commits.

- `BLENDER_MULTIRES_UNDO_RAW_DIRECT=1`: raw Undo borrows its already-owned immutable incoming allocation only until publication; directly prepares outgoing raw redo array. Avoids raw input copy to lane scratch, copy to stage, and outgoing scratch-to-redo copy. Existing finite/sparse validation stays. Pre-refresh current bytes are in raw redo, not recomputed; independent outgoing offsets ensure the old presence layout is restored exactly on rejection. No extra sample-level swapping for raw retained allocated pages. Structural Undo remains deep.
- `BLENDER_MULTIRES_UNDO_DECODE_DIRECT=1`: decode compressed incoming into final per-node staging rather than decode-to-scratch then copy-to-stage. Existing compression and rollback exchange are retained. The lane budget is intentionally conservative and unchanged. Actual vector capacity and process peak must be measured, not inferred.
- Both flags remain independently OFF by default; `BLENDER_LAYER_RESP_TRACE=1` reports direct_raw_nodes and direct_decode_nodes for A/B attribution. Test both separately and together. Rejected staging, paired CCG refusal, rejected refresh, rebinding, sparse absent vs allocated-zero, packed/unpacked, signed zero, and actual compressed/RAW storage all require real native tests.
- Standalone source-extraction harness `doc/sculpt_extended/tests/m05_undo_direct_mock.cc`: compiles the actual scoped function against mocked Blender APIs, not real Blender, allocator, ZSTD, threading or CCG. 1536 combinations (raw/compressed-mock, packed/unpacked, OFF/ON, all three-page incoming/outgoing presence masks, success/staging refusal/refresh refusal), with successful exchanges reversed and exact float bytes/presence checked. GCC C++20 AddressSanitizer/UBSan PASS, with leak sanitizer disabled because ptrace environment does not support it; explicit tracked mock allocations empty after all cases. Reproduce in a temporary directory, extracting the function by exact markers:
  ```sh
  tmp=$(mktemp -d)
  python3 - "$tmp" <<'PY'
  from pathlib import Path
  import sys
  s = Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
  a = s.index("static bool sculpt_layer_undo_persistent_payload_swap(")
  b = s.index("static bool sculpt_layer_undo_persistent_frame_matches", a)
  Path(sys.argv[1], "undo_function.inc").write_text(s[a:b])
  PY
  g++ -std=c++20 -O1 -g -fsanitize=address,undefined -I"$tmp" doc/sculpt_extended/tests/m05_undo_direct_mock.cc -o "$tmp/undo_mock"
  ASAN_OPTIONS=detect_leaks=0 "$tmp/undo_mock"
  ```
  This is source-level algorithm qualification only, not a Linux Blender build.
- B/C/D/E are **not closed**. No live master ownership attached; evaluated Depsgraph copies still deep, and live regional writers remain exclusive legacy owners. Do not equate independent Undo optimization with COW admission. The native storage decision still requires a runtime attachment independent of ModifierData::runtime, valid across persistence, structural ownership transfers and GPU/CCG retirement. No persistent DNA change, virtualization, global raw-pointer authority or loss of data. Do not activate shared master pages until all mutation and release paths are covered. C04-A legacy fixture remains deferred, C04-F LionSculpt and M05-FINAL remain pending.
- Next: native incremental full Blender build (not only blender_test) and functional A/B including actual RAW and ZSTD nodes, paired CCG, refresh failure, continuation stroke, save/reopen, real peak private bytes, copied traffic, median/p95. Keep BUILD10 intact and record candidate executable/hash separately. Finish persistent owner integration before claiming completion of B–E; no automatic M06–M12 or baking work.


## M05-E AUTO01 — 2026-12-22
- Historical checkpoint 6a2a6ebaa377 confirms manual GUI acknowledgement, not validated automatic replay. Retain AUDIT03 MRGEO03 and avoid mode transitions.
- abae3d16e388: automatic EXEC_DEFAULT brush stroke pilot, 12 projected samples, Draw/poll checks, S4 continuation. Runtime RNA, viewport hit, recording and native publication remain unverified.
- 5ffc7bcd0f79d: independent direct coverage and unique report directories. AUTO raw eligibility and strict trace parsing pending.
- Infrastructure 6e7f06b31c4c: .github/workflows/perf54-m05-auto01.yml on main; RAW A/D pilot, pinned scripts, existing Run 7 hash, runner and resource checks, before/after BUILD10 and fixture hashes. Requires existing fixture path under C:\BSE-Release. No dispatch action exposed by connector. Local reports only at this stage; artifact upload pending. Matrix review verdict not yet propagated to workflow exit status.
- No native run or certification performed. Next: dispatch pilot with verified ordinary-layer fixture, inspect native logs and geometry, resolve GUI/session or RNA failures, add strict audit parser, fault rollback, repeated runs and performance separation. BUILD10 frozen; no later phases authorized.
