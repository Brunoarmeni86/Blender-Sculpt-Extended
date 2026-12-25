# HIGH-COW01 — H01 recovered native ownership infrastructure
Baseline candidate cf64d0dfe09a597ed5176801e2f1529146b8b2c8. BUILD10 protected. Goal: measured reduction in accumulated private memory, not synthetic speed alone.

## Verified source inventory
multires_native_high_owner_v02.hh already implements SharedDisplacementPage bridge, NativeHighDirectory, exclusive adoption/return, private reader binding, checked regional staging/publication and rollback exchange. It explicitly forbids attaching managed descriptors to legacy destructors. Reuse rather than duplicate. No live master attachment exists in this bridge.
multires_sculpt_layers.cc legacy boundaries at candidate pin:
- 390,442,2674,2814,3014,5257: legacy_release.
- 2636,5269,6677: legacy_allocate_missing.
- 3983: legacy_transfer_descriptor (topology remap).
- 5964: legacy_copy_high (copy_layer).
- 6467,6627: legacy_publish_missing.
- 3003–3017: free_layer destroys directory; must not receive borrowed payload.
- 5977,6000: detached Undo clone and duplicate use copy_layer.
- 6019–6139: copy_impl copies descriptors and High independently; Separate omission and journal paths remain distinct.

This is a partial boundary census, not proof of writer coverage. Direct disps indexing, aliases, memcpy, serialization, undo, topology remap, CCG and depsgraph consumers still require audit.

## Admission sequence
H02: choose explicit runtime ownership attached to layer lifetime, not modifier runtime alone or global raw-pointer registry. Preserve DNA format and sparse null semantics. Verify allocator capacity and lifetime; no live adoption until all readers/writers are excluded or migrated.
H03: regional transaction stages all detach allocations, validates pinned owner identity, publishes atomically, supports rollback; no mutable raw aliases outside serialized interval.
H04: first integrate a proven bounded consumer, then evaluated copies and Undo only after lifetime, invalidation and serialization checks. Keep Separate journal and corrected routes on legacy fallback until proven. Default OFF.
H05: compare BUILD10, candidate default and High ON using same L5/L6 fixtures, identical strokes and mode cycles, ABBA repeat order; private baseline, peak, settled and first-to-last growth, copied bytes and page detach counts. Exact within-lane Undo/Redo/reopen and independent source isolation. Reject benefit claims from synthetic benchmark alone.

FINAL-QUAL-L5 12/12 passed; no new native run or production patch in H01. Remaining release gates not waived. Baking multipass BAKEMASTER01 follows High ownership work, reusing existing operator.

## H01-B — direct access and serialization review
Verified candidate source: DNA_modifier_types.h 1238–1269 has no High runtime owner; MOD_multires.cc 1080–1215 writes raw payloads keyed by pointer and reads arrays into legacy descriptors. Shared persistent aliases must not be admitted until writer/read-map and MemFile ownership semantics are proven. Keep disk representation independent of runtime ownership. multires_sculpt_layers.cc 6648–6695 grid_ensure_impl returns mutable raw pointer, currently only allocates missing page and invalidates cache on allocation. Existing non-null page writes need explicit detach and cache invalidation at publication. Direct write candidates at 2664 (resampling), 2799 (destination), 5277 (merge), 6623 (Z update), descriptor replacement 3993 and base replacement 4995. Classify each destination as private staging, base CD_MDISPS or live High before migration. Separate checks at 3630–3641 explicitly require independent directories and payload pointers; do not share that route. Existing NativeHighDirectory already supplies checked regional publication; do not introduce a second ownership engine. Next audit external grid_ensure callers and direct aliases in multires.cc, reshape, sculpt undo, modifier copy and serialization. No production change or native validation yet. H01 remains partial.

## H01-C — external writer and Undo census
multires.cc 9760–9870: PERF02 validated publication invalidates master and hot cache before legacy_publish_missing or store_validated_grid on precomputed destinations. Detach must precede destination pointer capture, or rebuild destination bindings after staged detach; grid_ensure alone cannot protect this route. Historical parallel publication uses grid_ensure_deferred_cache_invalidation. Other legacy exchange at 19879 and release at 21082 require separate review. Detached clones at 7148/7470. sculpt_undo.cc 6241/6270 group delete/merge captures clone_detached; these are real deep-copy consumers but their snapshots may later transfer into live ownership. No immutable lifetime assumption without restore audit. multires_shared_page_v00.hh already uses BLI ImplicitSharingInfo, typed MEM deletion, two-phase adoption, compact refcount token and ensure_mutable. Reuse these primitives. First integration must not share live persistent aliases or bypass PERF02 transaction. Audit remains partial; no code change or native benchmark. Next inspect evaluated copy and bounded private-reader consumers; measure actual copy bytes before choosing first live route.

## H01-D — evaluated modifier copy target
MOD_multires.cc 207–230 copy_data clears destination, generic shallow struct copy, discards list links, calls multires_layers::copy (deep High). 244–258 free_data retires runtime Subdiv readers then clears layer storage; explicitly not a barrier for separately owned evaluated CCGs. Existing M04 diagnostic at 151–205 logs per-layer allocated High bytes, owner address, copy flags and timestamps on COPY/FREE_BEFORE. Reuse this on candidate with BLENDER_MULTIRES_MEMORY_AUDIT_M04=1; distinguish cumulative copied bytes from concurrent live bytes and process private memory. Do not claim largest consumer until measured. First live sharing requires proof of evaluated-copy flag, reader lifetime including external CCG, writer isolation and serialization. No production modification yet.

## H02–H04A — bounded private High interning (opt-in)
Actual integration in `rc2_prepare_high_leases`: BSE_RC2_HIGH_INTERN=1 enables byte-exact sharing between pages of the same detached immutable evaluator snapshot. Existing previous-generation sharing remains preferred; the master and all CoE copies still own independent writable storage. The new temporary index retains only borrowed addresses from page tokens already owned by the staging snapshot and is destroyed before publication. Hash collisions require exact byte comparison and equal extent; UID/corner/level descriptors, sparse nulls, auxiliary payloads and serialization remain independent. Existing teardown unlinks all retained addresses before clearing native descriptors. No admission expansion: existing corrected RC2 fixture/name, 131072 sample and 32 MiB logical guards remain. Default OFF. No claim of production High COW or L5 memory savings. 
Counters: HIGH_COW01_PRIVATE_INTERN pages, bytes, newly_copied_bytes; interned counts are a subset of shared counts, separate from legacy-UID previous-generation sharing. Summed bytes indicate avoided copy requests, not process private bytes or simultaneous retained memory.
Validation: standalone high_cow01_intern_test checks distinct buffers, exact same bits, forced collisions, signed zero, NaN payload differences, null and length mismatch. Local C++17 -Wall -Wextra -Werror ASan/UBSan PASS (leak detection unavailable under sandbox tracing); Python runner syntax PASS. Native Blender compilation and exact corrected A/B remain pending. The optional high_intern_only runner reuses Q08/Q09 preparation, pilot and pending baseline, then runs four native cases OFF and ON with retained/lean readers, checks exact carry and logical page totals and captures evidence. No L5 coverage: original/evaluated master integration, writer isolation, persistent file/Undo ownership, and process memory improvement remain open. BUILD10 and M05 candidate are not modified.

## H04B — ordinary evaluated copy lifetime + exclusive allocation reuse
`MOD_multires::copy_data` previously called clear(dst) before generic copy. BKE_modifier_copydata_generic itself calls free_data, whose required order is runtime Subdiv retirement then layer cleanup. Removed the early clear and delegated to copy_after_generic; the generic free hook is the lifetime boundary. No claim that it retires separately owned evaluated CCGs. The ordinary copy remains deep by default.
Opt-in BLENDER_MULTIRES_HIGH_REUSE_EXCLUSIVE_H02=1, only LIB_ID_COPY_SET_COPIED_ON_WRITE: for a destination already owning legacy High and with no modifier runtime, stage reuse of matching retired pages (same layer UID/order/level/grid extent and allocation byte length). Reject ambiguous source/destination High aliases or malformed directories; all map allocations precede transfer. Clear old descriptors normally after disarming only those transferred; overwrite entire retired allocations from the independent source; sparse pages and unmatched sizes use the original path. No persistent aliases, new DNA field, extra global cache or changes to Separate/Undo. Reuse does not reduce required live payload bytes; it avoids allocation requests and can reduce allocator churn. Fresh destinations report zero; the applied CoE route and actual process impact must be measured, not inferred.
`NativeHighDirectory::materialize_to_empty_legacy` adds transactional mixed exit: validate whole destination; copy shared pages with full allocator length; transfer exclusive pages zero-copy; preserve hidden and sparse slots; consume managed ownership and invalidate transaction identity. No live descriptor attachment yet. Native tests added for mixed exit (shared/exclusive/sparse, failed layout, capacity, retained reader isolation) and actual ordinary copy reuse (matched, mismatched and sparse destination pages, source isolation). Native compilation/test execution pending. Master High regional COW and serialization writer coverage remain open.

## H04 qualification receipt (2026-12-22)
Native infrastructure run [51181057804](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51181057804), job 158078387976: 60/60 native ownership tests and bounded exact A/B passed on source c1ff01183709 with fixed oracle bc5c94addd75. Initial runs 51177588148 and 51180449614 failed the legacy UID fixture predicate; the fixed oracle accepts nonnegative UIDs with unique positive IDs only for this qualification. Bounded interning avoided a summed 99,144 bytes of copy requests, not process memory. L5: 26 observed ordinary copies, 134,696 High pages / 467,125,728 bytes per copy; exclusive reuse admitted 0/26. Private bytes baseline 7,353,987,072, peak sampled 11,229,884,416, settled 8,716,607,488; first/fifth sculpt cycles 8,697,397,248 / 8,960,598,016 bytes. No demonstrated L5 COW gain. Do not equate repeated copying with concurrent retained allocations.

## H05 — explicit private layer ownership and detached write boundary
- Detached owner can now retain another detached owner's High without copying payloads. Both raw directories stay sparse. Share refuses incompatible identity/layout; checked regional staging and publication refuse stale descriptor metadata; sparse writers materialize zero pages only upon request. Shared pages are copied before mutation, and raw legacy ownership is restored transactionally before handoff.
- Preserve the full allocator extent in typed MEM-backed detach, regional staging and managed-to-legacy copy. General external-buffer copy continues to copy logical bytes only. No change to persistent DNA or original master ownership.
- The existing RC2 immutable private evaluator now optionally attaches one explicit retained directory per private layer, held by its evaluator deleter. Existing leased page receipts remain for reverse-view matching. The bindings are cleared before native layer destruction, including partial setup failures. No global pointer ownership registry. `BSE_RC2_HIGH_LAYER_OWNER=1` is default OFF and constrained to the existing RC2 shared/live fixture gate. The native oracle ON lane enables it together with exact interning, requires per-layer receipts, and compares against the old private owner path OFF. This is a combined compatibility experiment, not an isolated measurement of the layer-owner overhead or savings.
- Four new native tests: full allocator capacity on detach; two detached layer owners with regional/sparse mutation, stale refusal and independent legacy handoff; retained private layer reader through source token retirement; incorrect token/layout refusal before mutation. The three prior H05 adoption tests are also required in the next native suite (minimum 67 total). Local C++17 -Wall -Wextra -Werror UBSan probe with stand-in allocator/refcount/DNA types and both Python syntax checks passed; this is not a native Blender build. The fixed legacy UID preparation is included with the source oracle.
- **Release admission remains CLOSED.** Ordinary evaluated modifier copies retain exclusive deep-copy semantics. The adapter's checked writer is a detached ownership API, not a migrated live PERF02/native Sculpt writer. Production master/CoE sharing, real brush/reshape/merge/Undo/Redo/Separate/Symmetrize writer coverage, CCG reader retirement, native file/MemFile ownership, and L5/L6 memory A/B under actual master COW remain open. No .blend format change, no release candidate or BUILD10 modification, no default activation. A green bounded native campaign is necessary but does not close these production gates.

## H05 native qualification and replay (2026-12-23)
Native run 51188916315, source 26385818c2771d4fd143903c76cbe7ddae3f9c69: compilation/install and 67/67 native tests passed; final oracle rejected unequal receipt populations. Replay 51198147256 stopped at byte provenance. Corrected replay [51213989996](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51213989996), job 158187380882, infra 09275bb84deb5c572670af1487baa85615534a83: PASS. Raw oracle blob efe48e395f8f24aa92de90ca2ad2e9e5ce60e3b6, 107404 bytes, 1507 CRLF; LF normalization matches pinned 0056f3947dd5232017479162664cd01cc8be10fe. Four exact private A/B cases 0,1,3,4; 24 attachments, eight phase rebinds, sixteen other attachments. Cases 0/1 share 261 of 262 pages per rebind; cases 3/4 reverse shares all 262. Summed interned copy requests avoided 99144 bytes, not process memory. Protected executable/fixture hashes unchanged. No rebuild or new native execution in replay. Main oracle consolidation pending; bounded private reader qualification PASS, production admission CLOSED.

## H06 staged production integration gates
H06-A: consolidate oracle and inventory live master ownership, all raw High writers, descriptor replacement and destruction. H06-B: opt-in master/CoE immutable ownership and reader retirement, with legacy fallback. H06-C: checked regional detach before PERF02 destination capture; migrate remaining writers before enabling sharing. H06-D: Undo/MemFile, persistence, Separate/Symmetrize and structural writer qualification. H06-E: native build and controlled L5/L6 memory A/B, exact geometry and source isolation. No default activation until gates pass. BUILD10 and M05 remain protected.

## H06-A/B/C scoped ownership tranche (2026-12-23)

Audit provenance: [H06-A run 51305481528](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51305481528), job 158490951473; H06-A2 source export 191 files. Source hashes for the three edited native files independently matched the pinned branch da5b4bc1ff5a7b37ed7d069a7dfb56e517a88f42 after UTF-8 BOM/CRLF normalization. Main oracle now uses the replay's full attachment/phase correlation: ordered owner/install/intern triples, byte/count checks, last installed donor in each REVERSE/REINSTALL apply-to-retirement interval, exact saved native receipts, and synthetic negative controls. Historical H05 results above are unchanged.

ScopedNativeHighOwner implements a native readable mirror (not a sparse detached directory) with explicit exclusive adoption, independently retained immutable readers, checked regional staging and non-allocating final publication to dirty mirrors, abort by destruction, stale/foreign transaction refusal, overlapping native array refusal, unique legacy handoff (copy only shared pages, move exclusive), and teardown before native descriptor destruction. Hidden stays independent; full MEM allocation extent preserved. The already gated RC2 private layer evaluator now exercises the new read-only binding in place of its H05 guard. No new environment flag, master admission, DNA layout change or raw ownership registry. External writer exclusion and cache invalidation remain prerequisites; the scope does not provide synchronization.

Five additional native tests (72 minimum total): shared/sparse regional mutation and stale refusal, legacy handoff and abandoned staging, overlapping arrays and foreign transactions, read-only retirement, five cycles with 15/16 untouched page addresses shared each cycle and one dirty page detached. Isolated C++17 harness using stand-in MEM/refcount/DNA types passed all five under ASan (leak detection disabled because ptrace sandbox prevents LeakSanitizer) and UBSan with -Wall -Wextra -Werror. Python syntax and receipt self-test passed. Real Blender compilation, CCG integration and native tests pending; the H06 workflow must be dispatched manually.

Remaining release blockers: ordinary CoE still deep-copies High; master native PERF02 writers capture raw pointers before writes, and other paths (merge, shrinkwrap, texture displacement, remap, subdivision, undo swap, structural operators and serialization) can mutate/replace/free raw descriptors. Neither standalone CCG retirement nor persistence is established by private-reader tests. Do not mount writable scopes on production DNA until the full ownership and invalidation boundary is migrated. L5 five-cycle diagnostic is optional and still only measures ordinary copy traffic; no new L5 process-memory gain claimed. BUILD10 and existing M05/H05 builds are untouched. H06-A oracle consolidation complete; H06-B/C scoped foundation implemented, production writer migration and H06-D/E remain open. No workflow launched.

## H06 continuity checkpoint — 2026-12-23

- Source implementation commit: `bd6dadf0d427ee91466fb716ec00c0c81908c072` on `experiment/high-cow01`.
- Infrastructure commit: `78a074c6e6bb2fc4fdfa90be66173bb8bfdfd3bd`; [H06 native workflow](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/workflows/high-cow01-h06-native.yml). No workflow_dispatch runs returned for this infrastructure commit at checkpoint. Native qualification remains pending.
- Next: dispatch on BRUNO-BSE-01; require compilation, embedded source identity, at least 72 native tests including five named H06 cases, exact bounded private A/B and unchanged protected hashes. Optional L5 diagnostic is not master COW qualification.
- After PASS, migrate live ownership and writer boundaries in coordinated tranches; do not activate sharing until raw pointer capture, mutation, replacement, destruction, CCG lifetime and persistence are covered. Then qualify native Undo/Redo, structural operations and controlled L5/L6 memory A/B against protected baseline. No release promotion or demonstrated production memory saving yet.
- All operational material under `C:\BSE-Release`; preserve BUILD10 and previous candidates. BAKEMASTER01 follows High qualification; Blender 5.4 port remains subsequent work.

## H07 cycle I — first published tranche, 2026-12-23

- Checkpoint independently verified at `0d0e1173a21d10c96c0f9c6a1ec0451562c3fbd1` before edits. Experimental branch only. BUILD10 untouched.
- Commit `c4342144014a638b0f7a243e018b42b24f7798c9`: `ScopedLayerHighOwner` now exposes explicit `materialize_for_structural_write()` and `retire_before_descriptor_release()`. Both delegate to the established H06/H07 checked ownership transitions: refusal on layer/descriptor identity drift, legacy materialization before structural mutation, retirement before descriptors are destroyed. No new allocator, global registry, DNA format or automatic sharing introduced.
- Commit `b4ab7ba5aef1aa21c60db1b6acdd0128cc9f4d6d`: two gtests exercise a shared reader surviving structural materialization, safe release order, and drift rejection before descriptor teardown.
- **Qualification:** published source and test changes only. Native Blender compilation, gtest execution and production memory improvement **not yet demonstrated** for H07. No tests marked PASS on the basis of source inspection. Prior H06 72/72 validation remains historical, not a validation of new commits.
- **Scope:** this tranche implements the owner-side B01 structural handoff API, NOT the live owner attachment to all layer creation/copy/destroy routes. Ordinary master/depsgraph copies still deep-copy High; legacy raw writer paths remain unchanged; B01/B02/C01/C02 are NOT complete. The opt-in fast path is not production-enabled. Keep reader retirement, PERF02 pre-capture detach, structural fallback, and native qualification as mandatory gates before admitting shared High in the master.


## H07-B01 — Native layer runtime attachment (implementation checkpoint)

- Added an explicitly owned runtime binding to the native layer. It reuses ScopedLayerHighOwner and the H06 directory; no global address registry. The additive DNA slot is null on construction and explicitly cleared in file/MemFile read and write. File interoperability still requires native qualification.
- The existing opt-in RC2 private-reader path now binds to the layer itself instead of an evaluator-owned vector. Native clear/free retires the binding before descriptors and hidden arrays, including reallocation and detached destruction. Partial admission failure still uses the legacy retained-index cleanup for unattached layers.
- Legacy allocation reuse refuses attached layers; clone/copy still creates independent storage. The raw grid_ensure boundary refuses attached mirrors until a regional transaction is wired in.
- Added native tests for real detached clone/destruction and private-layer clear while an independent token survives.
- **Not enabled:** ordinary master/depsgraph sharing, PERF02 regional publication, structural writers, Undo/Redo compatibility. No new native compilation, memory measurement or validated production saving at this checkpoint. BUILD10 untouched.


## H07-C01 — PERF02 staged regional writer (not yet admitted on live masters)

B01 native qualification workflow: BSE-Build-Infrastructure commit c1c4748415f5885f71dea486706427fdc3112542; run 51320770841, job 158543125756, pinned source d61cfe3e43fbaf15648d08b9ba931c1d5657732d. Running when recorded. This run does not include C01.

- PERF02 can stage an attached writable layer's dirty region using the same H06 checked transaction; absent pages are initialized and existing allocation capacity is included in the existing budget. Old destination addresses are used only to validate identity, never to store after exchange.
- Partial coverage retains untouched samples; refusal/injected rollback abandons staged pages before any live store. A reader attachment refuses regional preparation. Legacy unbound behavior is retained.
- Added attached-region test for abandonment, sparse allocation, reader refusal, unchanged page identity and preserved untouched samples.
- **Gate remains closed:** no code admits a writable live master; CCG/PBVH/evaluator reader exclusion and structural fallbacks remain mandatory. Not compiled or benchmarked.


C01 cumulative native qualification: source b303ea7f2d6dc8f7b9363b8fd67c1b8aa45c7542; infrastructure f1f92cfd75857f716f00c5031b245d9c82b5e893; run 51321231962 (pending at checkpoint). Both workflows use the same local-machine concurrency group, isolated installs under C:\BSE-Release, historical protected hashes and exact private A/B. C01 requires at least 81 native tests including its new attached-region case. This is a staged writer checkpoint, not a productive High-COW benchmark.


### FINAL-A01/A02 — 2026-12-23

- `26d202217de3be85fac4f6561f4121c14fde466e`: idempotent writable-master admission; immutable readers are refused.
- `10e8bd60270dc2e63d23e33cf06001c007b64d21`: experimental admission in `add()` before list publication, gated by `BLENDER_MULTIRES_HIGH_ADOPT_NEW_FINAL_A=1` (default off).
- Evaluated sharing remains independently gated by `BLENDER_MULTIRES_HIGH_SHARE_FINAL_A=1`.
- Existing master adoption is not implemented. Downstream initialization, legacy writer compatibility, CCG alias retirement and cumulative native tests remain open. Do not enable for production before qualification.
- H07-C01 and H07-C02-C jobs succeeded; H08–H11 job was in progress at last inspection. These runs do not qualify FINAL-A commits. No measured memory or performance benefit yet.


## FINAL-AB native checkpoint — 2026-12-23

Verified GitHub Actions run 51334193443, job 158589294682, source 5964eb164d99180207338a4379a7db6cee876232, infrastructure 8a5c57f781388f040959229f661d90e5cec514c6. Build hash 5964eb164d99. Logs report 93/93 tests passed: NativeHighOwnerV02 67, ResidentDirectoryV02 8, ResidentDirectoryV01 10, SharedPageV00 8. Explicit A01/A04/B04/B05 tests passed. Artifact 17663792238. This qualifies native primitives only, not production admission, real stroke alias retirement, Undo/Redo, structural operators or memory savings. Keep experimental flags disabled by default and BUILD10/M05 protected. FINAL-C must preserve legacy guards until caller quiescence is proven; FINAL-D requires native OFF/ON comparisons.


## 2026-12-23 — FINAL-C02.4 continuity checkpoint

- Last verified native foundation: source `3d1b0766ec11a3ba5dbdec864ed4950e3eb497a9`, infrastructure run [51340661941](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51340661941), job 158610787874: 94/94 PASS (68 native owner, 8 directory V02, 10 directory V01, 8 shared page). C02 payload exchange lifetime test passed. No actual Separate operator or performance qualification.
- C02.4a `a5318b32921c87572b4a3061a773c1da2131c57a`: managed source writable authority in Separate allocation census.
- C02.4b `189ed66a3f4b78d914af886c4d35544e94f3627b`, `a674c85e1854d69829ffd6b89d40a5e27d867eb4`: transfer authority API declaration and implementation.
- C02.4b `af2f9602101df816accb8de0066ba7e2e1d83b6c`: bounded background Separate rehearsal admission, opt-in `BLENDER_MULTIRES_HIGH_SEPARATE_FINAL_C=1`, default off; candidate legacy guards retained. Idle checks are not a general reader lease. These changes are published but not yet compiled or qualified.
- Infrastructure `1e6afdcfe21d22d9b53b65f583dfd53db495df5a`: [manual native foundation workflow](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/workflows/high-cow01-final-a06.yml), pinned to af2f960, cumulative minimum 94 tests. Dispatch not confirmed. No heavy benchmark automatically.
- Next: verify workflow run and logs; fix compile/regression failures; C02.5 real Separate with managed master and independent candidates, rollback and terminal commit, exact payload/ownership and persistence checks, L3 before L5. Explicitly establish alias retirement before productive activation. Remaining FINAL-C compatibility and FINAL-D performance qualification remain open.
- Protect BUILD10 and M05. All operational materials under `C:\BSE-Release`; runner BRUNO-BSE-01. No measured memory or speed benefit claimed for C02.4.


## FINAL-C02.5 cumulative adoption — 2026-12-23

- Source implementation: `9d990ba51f69861415e7e75d3ea9aba37c1d633b`.
- Alias preflight and deterministic preparation limit: `bc9ade9c545abb195059e0c7a084d77218c9f240`.
- Twelve C025Stack tests: `23269a72420382e030b8fcb90b6124a44b7229f6`.
- Infrastructure: `9ff4993b0c7b7b93c526ad840de2ef7a5ba9f17e`, workflow `high-cow01-final-c025.yml`.
- Status: published, native compilation and execution pending; target at least 106 tests. Previous C02.4 94/94 remains the qualified checkpoint.
- Preparation limit simulates intermediate refusal, not allocator failure. Exclusive allocation provenance and reader retirement remain caller obligations. Separate post-load admission and L3/L5 qualification remain pending.


## 2026-12-23 — C02.5 qualified; C02.6 implementation checkpoint

- C02.5 source: `23269a72420382e030b8fcb90b6124a44b7229f6`; infrastructure `9ff4993b0c7b7b93c526ad840de2ef7a5ba9f17e`.
- Verified native run [51354460332](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51354460332), job 158658264133: 106/106 PASS, five suites, all twelve C025Stack tests executed. Protected BUILD10, M05, H05 and L5 fixture hashes unchanged; original source checkout restored.
- Candidate: `C:\BSE-Release\install_windows_x64_high_cow01_final_c025_51354460332_1\blender.exe`; SHA256 `63A3E9C4C6C8D94A38F227838DECF0258C356E2D8B8800860E0DC0DAD7CDD0A4`.
- C02.6 source commits: API c73b2c2fcd06; bridge c7b3de4f28783; diagnostic disk-load admission 3342bb5fadd5; mandatory High census 8729ee51b19d; terminal receipt validator 35de174edabb; edit-undo launcher 3ebbb9764b99.
- C02.6 infrastructure: `db8559d6fb898434f5e1f9023a28606ad9b7e82c`, [manual workflow](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/workflows/high-cow01-final-c026.yml). Published, execution not verified. Pins source 3ebbb9764b9905befee5d1c10dafa222b0da3c7a.
- Diagnostic only, default off. Disk-load admission excludes MemFile Undo and legacy compaction. Exclusive allocation provenance and reader quiescence remain caller obligations; arbitrary-file safety not qualified. Strict receipt validator requires exactly one admission, one qualified census, and one terminal commit. Undo/Redo exact geometry does not itself prove restored High ownership.
- Closure decision: freeze feature expansion; qualify L3 terminal Separate and three Undo/Redo cycles, then disk save/reopen, L5 correctness and memory/performance, then cumulative M05 final qualification. Fix only reproduced blockers. No claim of production readiness or measured C02.6 benefit. BUILD10 remains protected. All operational materials under C:\BSE-Release.


## FINAL-C02.6 — L3 terminal qualification (2026-12-23)

PASS: [run 51372944574](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51372944574), job 158722327405, infrastructure 2282a1f4b891c995c8b73002b9a4b9c23184ac55, launcher b2795073c196452c6b0e46d86e25ca4fdf2c8ea3. Binary cc73c8eda4ec, SHA256 128CD020B19D3F23EBD5C80EB58DA590A60B86783E8F0202358C994A890298A5. Prior 106 native tests reused, not rerun. One admitted and qualified High master; terminal committed=1, old_edit_retired=1, owners_transferred=1, publish=1; duplicate_wm_push_skipped=1. Three exact Undo/Redo cycles and six restored snapshots passed strict validator. Input unchanged; stable BUILD10, M05, H05 and L5 fixture protected; original checkout restored.

Earlier failures: 51361623176 campaign failed; 51364981528 corrected partition reached but Low Solve flag absent; 51369545056 terminal and Undo passed but historical post-MemFile marker expectation failed. P05 enabled Low Solve; P06 distinguishes terminal checkpoint sequence from legacy MemFile without relaxing snapshot checks.

Scope: diagnostic corrected L3 fixture, one master, not general production admission or performance qualification. Keep flags opt-in. Remaining gates: save/reopen, representative L5, memory/time comparison, cumulative M05; change core only for reproduced blockers. All local operational material under C:\\BSE-Release.


## Approved consolidated FINAL-QUAL campaign — 2026-12-23

User approved a single coordinated qualification block in Instant mode, one workflow dispatch and one cumulative report. Status: planned, not implemented or executed. C02.5 and diagnostic C02.6 L3 are qualified as recorded above.

1. C02.7: L3 save/reopen and exact geometry, layer, mask, visibility and persisted correction comparison.
2. C02.8: representative L5 Separate, Undo/Redo and save/reopen. Preflight actual fixture and route eligibility; existing corrected terminal path is restricted to L3, so do not claim L5 support or bypass guards. Record any reproduced blocker.
3. C02.9: five memory cycles; compare BUILD10 and candidate on identical inputs/settings, measuring peak/resident/residual RAM, operation time and copied payload bytes; report unavailable metrics explicitly.
4. Cumulative M05 regression qualification, including outstanding native operation coverage; distinguish prior receipts from newly executed tests.
5. Consolidated manifest: source and binary hashes, fixture hashes, commands, per-stage PASS/FAIL/BLOCKED, exactness witnesses, performance data, protection checks and remaining gaps.

Use BRUNO-BSE-01 and C:\\BSE-Release exclusively for operational files. Reuse verified binary where compatible; preserve BUILD10, M05 and H05 candidates and original fixtures. Stop dependent stages on critical failures, retain diagnostics, restore checkout and verify protected hashes in finally. No feature expansion; core changes only for reproduced blockers. Diagnostic High admission remains opt-in and does not establish production-wide provenance or reader lifetime safety. No final release declaration until all required gates pass.


## 2026-12-24 — PERF02 F2 QUAL02 checkpoint and F3 continuation

Source qualified: f337cb54bedd96bbd7ced4ffcf58c627caa6bc38. Infrastructure 31305281504255541a22b375db560ae7403ff59d. Run 51619809463 / job 159552567207 SUCCESS: 99/99 native tests, 11/11 LionSculpt L5 direct diagnostic cases (normal plus fault before each of ten layer bindings). All Python topology/identity/metadata checks and native rollback=1 publish=0 receipts passed. BUILD10, M05, H05, FIX02-B and fixture hashes protected; original checkout restored. Artifact 17783311563, 24 files. Master ledger infrastructure commit 7d08cd8f911c0cc558cedb6a53a6085d88018ebd.

This is diagnostic qualification, not productive Separate admission. Live-face order is not destination Mesh order; real payload fingerprints are not exhaustive bitwise comparison. L3/L4 direct qualification and comparative memory/time measurements remain open. No performance gain claimed.

F3-A audit: LayerHighRuntime::materialize_writable_stack allocates staging vectors and structural handoff entries. Temporary legacy admission restoration currently calls this fallible path with zero copy budget and terminates on failure. Required: prevalidated exclusive-page transfer with no allocation during rollback, preserving original descriptors, addresses, payloads and existing masters. No F3-A implementation yet. F3-B REC, F3-C masks/visibility, F3-D orientation and destination ordering follow; F4 transactional publication only after these gates. P03 regional remapping follows F4. Keep cumulative compilation policy, protected builds and C:/BSE-Release root. No merge or release.


## P02-F3 — diagnostic implementation checkpoint (2026-12-24)

Source checkpoint b7bdda6cd28a7964a3d56a2ae23c2371fd8e675e. F3-A exclusive rollback (be1e34a, 9c6b9c5, 57a6cc8, 2f012da); F3-B REC plan and negative identity witness (8fa78c8, e7b6541, ce657ff, 9232af3, b7bdda6); F3-C detached visibility/mask companions and fault tests (512d8fe, 9b44935, 34498c6, 53cafed, f245f92, f6cf70e, 4fb4586); F3-D converted Mesh orientation witness (d1b378e, 5480fcf).

Status: implementation only; no F3 build, qualification or measured benefit. Expected native suite 106 tests (verify discovery). Direct path still uses BMesh order; converted Mesh witness is separate. REC plan does not transfer destination payloads. Visibility and masks are temporary companions, not published CustomData. Fault injection is deterministic, not actual allocator exhaustion. No production Separate authority.

Qualification gate: native regression, L3/L4/L5 fixtures, normal and per-layer fault cases, exact source addresses/content, REC identity, masks/visibility, orientation, snapshot lifetime, private peak RAM, residual time and copied bytes. Preserve BUILD10 and prior qualified source; all runner work under C:\\BSE-Release. No merge or release. F2 baseline remains qualified only for its documented diagnostic scope.


## P02-F3 QUAL04 — 2026-12-24
Run 51644921782 / job 159636401453 SUCCESS; artifact 17793626052. Source f329bc8f62a820e157f06ddc9928d4e8b3fa8719; infra 9cdf1b68e3c79e72db5a2136d094dfdbc3825596. Native 106/106; diagnostic F2/F3 L4/L5 faults 0..10: 44/44. Protected BUILD10/M05/H05/FIX02-B/L5 and original checkout PASS. L3 excluded due distinct duplicate fixtures. Fault-0 operator seconds F2/F3 L4 0.308521/0.318614, L5 1.073041/0.993352. Median across 11 distinct fault scenarios per variant: private peak bytes L4 1750999040/1755979776, L5 4262158336/4285566976; wall seconds L4 3.500/3.748, L5 7.023/7.689. No repeated identical benchmark, no demonstrated overall memory reduction. Diagnostic rollback only, no production Separate qualification. F4 requires transactional publication, REC payload, final corner ordering, Undo/Redo and save/reopen. L3 and copied-byte instrumentation remain open.


## P02-F4-A — reversible HIGH authority journal (2026-12-24)

Implemented the owner-level transaction primitive in `multires_native_high_owner_v02.hh`. An all-layer preflight verifies a complete disjoint partition, independent descriptor extents and matching native page identities. A scoped journal freezes the source and both destination branches (no writable authority, materialization, new sharing or retirement through the owner API while pending). On rollback, including destruction without publication, the original retains writable authority and the children become readers again. On publication, the original remains an attached read-only owner until normal retirement; the two destination owners become writable. Resolution does not allocate or copy HIGH payloads. The caller must guarantee serialized access, native alias retirement and lifetime of all participants. Existing terminal handoff remains separate.

Added two native test cases for exact multi-layer rollback, refusal while pending, sparse pages, final promotion and retained originals. Status: implemented, not compiled or run. This journal is not yet attached to the live Main/MemFile operation. REC transfer, final converted Mesh order, tangent-frame eligibility, visibility/mask persistence, exact Undo/Redo and save/reopen still require implementation and qualification. Do not remove current production guards, claim memory savings, or alter protected builds. Single cumulative native build after F4-A–D integration, followed by matched qualification on BRUNO-BSE-01. No automatic dispatch here.

F4-A follow-up: detached HIGH staging now exercises the pending journal and checks that all participants are non-writable while pending, then restores source/reader modes before normal reader retirement. The existing F2/F3 source-address and fingerprint witnesses remain. This is diagnostic only; it is not the live Main/MemFile commit and may add metadata validation time to fault-0 measurements. Source implementation commits 5ceb990d10104d1d926672be5c0c4782dd11742c and d897263f21ecd475ec2039f26d697774bc3ed737. No native build or run yet.


## P02-F4-B/C/D — coordinated implementation checkpoint (2026-12-24)

- F4-B: `prepare_separate_rec_proposal` now builds independent native Axis/Low DNA arrays for two detached metadata owners. It merges both ordered plan branches against the original native rows, validates complete coverage and exact HIGH/Low/tangent bits, rejects occupied or invalid destinations and exchanges both companion arrays only after complete preparation. The actual detached HIGH diagnostic retains the REC proposals and numeric rebase keys until the HIGH probe returns; a receipt reports native REC payload bytes (not total allocator or process traffic). Two additional native regressions cover independent ownership, sparse row routing and duplicates, omission, and changed HIGH bits. The records are unresolved numerical proposals, never published or treated as valid destination response.
- F4-C: converted Mesh witness additionally binds persistent vertex IDs and same position bits to each ordered corner, checks cyclic face orientation, and offers opt-in `BLENDER_MULTIRES_HIGH_SEPARATE_CONVERTED_STAGE_ONLY=1` with PREPARE_V01=1 and HIGH_SEPARATE_STAGE_V01=1 (not DIRECT_STAGE). The optional diagnostic checks actual converted base displacement, visibility and paint-mask CustomData bytes and independent allocations across both children/live source and exits without publication. Existing fixture/payload caps remain. This is the copy-based converted diagnostic, not yet a memory-efficient direct conversion or proof of unchanged tangent frames.
- F4-D: strengthen bounded terminal MemFile admission by requiring the marked pre-state to be the active MemFile of the same original object and mesh UIDs. Optional `BLENDER_MULTIRES_HIGH_SEPARATE_HISTORY_V01=1` captures the existing bounded (32 MiB) history witness before encoding and verifies it on ordinary failure as well as injected rejection. This does not connect the HIGH authority journal to live Main/MemFile or prove Undo/Redo/save/reopen for direct HIGH partitions.

Status: source implementation only; no compilation, test execution or performance claim. Expected new native tests: two in F4-A and two in F4-B (verify actual discovery). Prior F3 106 native tests remain the historical baseline. Before cumulative F4-E, still need true destination HIGH/REC ownership in the scene transaction, numeric rebase/frame admission, an explicit serialization strategy for pending owners, and production-safe rollback/lifetime witnesses. Preserve protected builds and existing fixture scope; do not activate the new diagnostic flags in production. No automatic dispatch or release.


## P02-F4 — late native Main/MemFile integration (2026-12-24)

Implemented an explicitly opt-in bounded L3 terminal reuse path (`BLENDER_MULTIRES_HIGH_SEPARATE_TRANSACTION_V01=1` plus the existing FINAL_C/terminal guards). It runs only AFTER the existing fully independent prepared child Mesh/REC/rebase/response and Main witnesses have succeeded. Source and both child modifiers must pass the original ownership census; source must already have writable HIGH authority, and every destination HIGH grid must match the corresponding persistent source corner and displacement bits. Any changed frame/rebase bytes, unavailable master, layer visibility, or unqualified geometry refuses the experimental path and restores the scene. The full copy-based preparation is intentionally retained for this first integration.

The child HIGH allocations are parked, not destroyed; source and both children are frozen by the F4 journal. Actual MemFile encode runs on the clean pending child mirrors, with the original payload parked outside Main. On rejection the HIGH journal rolls back and restores the exact former child allocation addresses before the existing Main transaction restores source; on success the journal promotes both child owners, keeps the parked source read-only until its normal destruction, and frees the redundant child copies without allocating. The receipt reports logical reused bytes; these are not peak RAM savings or avoided preparation copies. The existing native persistence writer serializes runtime owner fields as null; layer hidden is explicitly refused here pending a separate I/O audit. Native Mesh visibility/paint masks follow the existing bounded independent path. Added a new forced-post-failure Python fixture check; native log validation must additionally require pending, late fault, history exact and rollback receipts (a generic CANCELLED is insufficient).

Status: implemented, uncompiled and unqualified. The experiment may refuse if the actual corrected L3 rebase is not bit-identical or the MemFile writer cannot remain read-only. General L4/L5 publication, direct no-copy preparation, layer visibility persistence, memory/time measurements, raw save/reopen and Undo/Redo remain open. No automatic release or source-main merge.


### F4 QUAL01 — 2026-12-24
Run 51652771904 / job 159662636811 SUCCESS; artifact 17796508858. Native 110/110; F3/F4 L4/L5 diagnostic 44/44. Corrected terminal L3 fixture: exact HIGH journal pending, 9600 bytes reused, injected late MemFile fault rollback=1 publish=0; terminal committed=1 publish=1; Undo/Redo/save and fresh reopen passed. Protected candidates and checkout restored. LionSculpt L3 comparative excluded (ambiguous distinct fixtures). REC topology-remap warnings remain to investigate. Fault=0 sampled private peak F3/F4: L4 1659269120/1751207936 bytes; L5 4224438272/3742076928 bytes. Operator seconds L4 0.3679196/0.3550784; L5 1.0128946/1.5473734. Single diagnostic samples, not production benchmark or demonstrated general improvement. Next: audit REC warnings and eliminate preparatory copies only after exact mapping and rollback lifetime proof; qualify terminal L4/L5 and repeated benchmarks.


### PERF02-F5-A — private rebase single pass (2026-12-24)

Implemented, not compiled or native-qualified. Opt-in `BLENDER_MULTIRES_SEPARATE_F5_SINGLE_PASS=1` on the existing detached Separate preparation only. The numeric kernel retains its existing per-sample mapping, finite/preservation checks and publication operations, but omits the redundant global dry run when the caller can discard both private children. The ordinary/live rebase retains both passes. A fresh address census checks the candidate against the protected live Mesh/BMesh/companion graph and the already prepared sibling before the first write. The existing journal, post-rebase witnesses, terminal transaction and undo gates are unchanged. `[BSE_F5_REBASE] passes=1` reports completed grid/sample counts; `BLENDER_MULTIRES_SEPARATE_F5_FAIL_AFTER_GRID` injects refusal after actual private writes on child zero. No live publication is authorized by this switch.

Qualification required: compare F5 off/on on the same binary and fixtures, including exact native evaluated state, F4 corrected L3 terminal transfer, L4/L5 normal and fault matrix, late MemFile failure, three Undo/Redo cycles and fresh-process reopen. Test mid-rebase fault at grid 1 and later valid grid; source scene/history and ownership must remain unchanged. Compare phase receipts, repeated operator wall time and peak private bytes; one fewer numeric traversal is an algorithmic reduction, not a measured total speedup or a claim of early HIGH page sharing. Preserve BUILD10 and F4 binaries. No intermediate Action dispatched.


### PERF02 F5-B2 — compact private Separate directories (2026-12-24)

- Both ordinary and corrected detached Separate callers supply the converted child Mesh. The copy maps the child's actual corner identities to source descriptor indices and proves exact selected-ID coverage before allocating.
- Sculpt Layer High/hidden, active and inactive Polypaint, Face Sets and persistent binding are constructed directly in child order, using the existing allocation journal. No second directory allocation is needed on the identity remap route; retained native base and corner orientation/metadata validation is mandatory. Source corner-ID high-water is preserved. Remap fault injection keeps the legacy staging route.
- Private High payloads are still deep-copied; F5-C/D/E remain open. No native compile, regressions or performance results claimed. F4, BUILD10, M05 and H05 are untouched. Qualify cumulatively on BRUNO-BSE-01 under C:\\BSE-Release.

### PERF02 F5-D/E — first numeric hot-loop reduction (2026-12-24)

- Reuse one small scratch list of materialized layer page pointers per corner instead of traversing the modifier layer list at every sample (including sparse slots).
- In the discardable single-pass route only, after the unchanged frame bits and the strictly identity computed mapping are both proven, normal float components bypass identical arithmetic and writes. Nonidentity frames/mappings, zero/subnormal/nonfinite inputs and injected failure runs retain the existing numerical oracle and validation. No tolerance or approximate frame equality. No claim that entire invariant regions avoid frame evaluation yet.
- F5-C still needs early managed ownership integration: current private ledger and native pre-publication census insist on distinct pages. F5-D/E partial; full regional frame reuse, elimination of preparation High copies and REC warning audit pending. No measured improvement, no compilation/actions in this tranche.


### PERF02 F5-C04-B5 — incremental detached provenance (2026-12-24)

- Full pair census at managed rebase entry and exit. On the first changed sample of a retained page validate the old token, protected source, newly registered independent page, identical extent/layout and private/shared ledger cardinality transition. Subsequent writes to the same admitted private grid do not repeat token lookups or allocation. Unchanged samples do not detach.
- Optional `BLENDER_MULTIRES_SEPARATE_FULL_DETACH_AUDIT=1` restores the complete census after every detach, in addition to the local transition witness. `[BSE_F5_MANAGED_REBASE]` reports census count/time, detach count/bytes/time and remaining shared pages. Expected census scaling is O(N+K), versus O(N*K) for full-per-detach checking; timing is not yet measured. Compare both modes on the identical managed topology and record exact output and source integrity.
- Full managed layer binding is checked once per copied layer; each retained corner still validates its own DNA mirror, token, extent and destination independence. A broken attached source is refused, not deep-copied. Pair admission independently revalidates the full source ID partition, including sparse corners.
- Published code is still neither native-compiled nor qualified. The managed pair remains detached; editor terminal publication and corrected Low/Axis/REC response paths still require mixed-owner handoff support. No claim of production CoW or achieved RAM/time savings. No intermediate Action dispatched. Protected builds and fixtures unchanged.


### PERF02 F5-C05-A/B — bilateral detached preparation (2026-12-25)

Code checkpoint 81523dcb6189813eba57f05fc02a28eb9b88a7cf. Experimental, uncompiled and unqualified. Ordinary detached Separate only: opt in with BLENDER_MULTIRES_SEPARATE_F5_SINGLE_PASS=1 and BLENDER_MULTIRES_SEPARATE_F5_BILATERAL=1. Prepare both candidates before numeric rebase, require pair ledger provenance, then use the existing managed writer with the opposite candidate as peer. Preserve entry/exit provenance and existing ownership/channel witnesses. Default sequencing unchanged; existing grid fault injection disables bilateral mode. Managed fault injection not yet exposed. Corrected path unchanged. Pending: audit shared-page admission in legacy ownership witness, managed fault injection, compile, operator rollback/Undo/Redo/reopen, L3–L5 peak bytes and timing against protected BUILD10/F4. No Action dispatched.


### F5-C05-C — managed fault injection

Commits ed97f0b9a232ddfc9c2790be031b103836859fe9 and b5a4e4465862725ef1a8b401125751cd10728e88. Clarified bilateral admission and exposed BLENDER_MULTIRES_SEPARATE_F5_MANAGED_FAIL_AFTER_GRID to the existing detached kernel fault mechanism, with positive integer validation and kernel corner bound. In bilateral mode the first managed child receives the fault; second-only mode targets the second child. Private publication and legacy ownership gates remain unchanged. Actual retained-page admission and safe transfer are still open; do not claim shared-page savings. Uncompiled, no Action dispatched.


### F5-C06-A/B — retained HIGH detached preparation probe

Commits a049f67c, 5fb7997c, 65f24673. Expose existing managed pair API and connect isolated retention-only diagnostic with BLENDER_MULTIRES_SEPARATE_F5_RETAIN_PROBE=1 plus SINGLE_PASS and BILATERAL flags. Refuse sync/transfer/prepared publication routes. No legacy remap or numeric writer invoked by this probe. Log shared/private page counts; zero shared pages is refusal. Existing RAII disarms candidate descriptors before ledger destruction. Probe intentionally returns diagnostic refusal rather than publishing. Pending: native compilation, independent Mesh ownership witness, managed rebase integration, safe token handoff or materialization, rollback and persistence qualification. No Action dispatched; no measured savings claimed.


### F5-C06-C — retained pair regional writer diagnostic

Commit e613f71d2a04ca4b6e016c918234f62ccee1c07b. Additional flag BLENDER_MULTIRES_SEPARATE_F5_RETAIN_REBASE=1 under the retention probe invokes the existing managed writer for both detached children, checking binding and managed pair provenance after each. Logs remaining shared and private pages. No publication or legacy transfer permitted. Pending independent Mesh ownership witness and full channel/numeric equivalence, token handoff, native compilation and fault/rollback qualification. No Action dispatched.


### F5-C06-D1/D2 — token handoff primitives

Commits c9c71374 and 18aee706. Ledger exposes non-owning token lookup guarded by the registered release function. Native HIGH uses a stable named release function and acquires an independent SharedDisplacementPage reference only after descriptor/layout matching. Ledger ownership is unchanged during acquisition; no raw allocation adoption or publication. Pending mixed-directory staging, atomic private adoption and shared-token consumption, runtime binding and rollback qualification. Uncompiled; no Action dispatched.


### F5-C06-D3 — mixed HIGH directory staging

Commit dd3a1bcf2616edcaabaf55224042e3a8502ffb81. NativeHighDirectory stages retained shared references, private adoption metadata and sparse slots without consuming ledger entries. Rejects duplicate addresses, invalid layout, protected private pointers and missing ledger provenance. Hidden remains external. Failure destroys staging only. Pending D4: revalidate exact descriptor identity across both stacks and perform allocation-free commit with ledger consumption, runtime binding and rollback. Not connected to publication; uncompiled; no Action dispatched.


### F5-C06-D4 — mixed directory commit primitives

Commit 8b1f0ecd9409bbe516cbaab69ff6b23685de7a17. Staging records exact per-slot addresses. Preflight checks address/layout identity and ledger membership. Internal prevalidated commit consumes retained tokens only after independent references exist, transfers private allocations without copying, and clears source mirrors. Requires pair-wide disjointness and preflight under exclusion before first commit. Unexpected ledger mismatch terminates; not a recoverable public entry point. Runtime binding, pair orchestration and rollback remain pending. No native build or Action dispatched.


### F5-C06-D5 — mixed stack staging

Commit d1efde0e4ea17b6e654d93112e14368a0e798ffc. Stage all supplied directories before exchanging outputs. Cross-directory census rejects duplicate slots/pages and requires complete shared-ledger coverage. No ledger consumption. Caller must supply both complete child stacks, independent detached outputs and exclusion. Pending final pair-wide preflight/commit orchestration, runtime attachment and rollback. Uncompiled; no Action dispatched.


### F5-C06-D6 — cumulative detached commit gate

Commit 7defe8a881a53f5f1983287706c1157b56ddaf48. Final stack preflight checks per-slot witnesses, duplicate descriptors/pages/outputs, source/output descriptor overlap and complete shared-token coverage before any ownership transfer. Census allocations precede commit. Requires exclusive access and unchanged staged owners; no runtime attachment or publication. Preflight refusal leaves ledger unchanged; post-commit rollback and runtime binding remain pending. Native compilation and qualification not run.


### F5-C06-E1 — detached native owner binding

Commit 86fec40637d59fa629d6580de23a0ba5192c6289. ScopedNativeHighOwner and ScopedLayerHighOwner accept a committed mixed directory, validate sparse descriptor binding and move the directory into writable native ownership without payload copies. Refusal leaves prepared ownership intact. Runtime slot publication, pair-wide owner preallocation and cleanup ordering, CoW writer audit and rollback remain pending. No native build or Action dispatched.


### F5-C06-E2/E3 — cumulative detached runtime attachment

Commit c3316d7300de2ca0d34dde93be6863bff149e6fb. Preallocates every runtime owner and stages mixed directories before consuming ledger entries. Rejects duplicate layers, attached owners and invalid extents; preparation limit supports refusal injection. Commits stack, binds all owners, then installs detached runtime slots. No Main publication. Unexpected post-commit binding refusal terminates under the exclusion contract. Pending ledger-aware destruction/rollback, complete pair caller integration and writer audit. Uncompiled; no Action dispatched.


### F5-C06-E4 — detached mixed stack retirement

Commit e12ca51b938b84c77de1411e242030e09ff538bd. Adds discard_mixed_separate_stack: validates all writable bindings, ledger-owned layer/descriptor allocations and absence of ledger-owned HIGH payloads before retiring any owner. Retirement unlinks mirrors before companion disposal. Caller must disarm candidate graphs and dispose remaining ledger only after success, under exclusion. This is detached discard, not restoration of the pre-commit candidate or Main rollback. Unexpected retirement failure terminates. Pending RAII caller integration and writer audit. Uncompiled; no Action dispatched.


### F5-C06-E5 — scoped detached cleanup

Commit 03b0f8340808f53ddd0ad61e429e2de4aeebe897. MixedSeparateDiscardScope records candidate layers before adoption, checks ledger provenance and retires native owners on scope exit without allocating. Must be declared after ledger and candidate guards; no publication escape. Cleanup preflight refuses changed bindings or duplicate ledger ownership; destructor terminates on invariant violation. Pending actual diagnostic caller integration and writer audit. No build or Action dispatched.


### F5-C06-E6 — end-to-end detached runtime diagnostic

Commits 39686d5d, b21570f5, dc454fc0. Under retained rebase diagnostic, BLENDER_MULTIRES_SEPARATE_F5_RETAIN_RUNTIME=1 invokes scoped mixed adoption, validates writable bindings and zero outstanding shared ledger tokens, retires owners, then checks remaining companion provenance. No scene publication; successful diagnostic returns a deliberate refusal string. Pending native compilation, independent mesh witness, numerical/channel equivalence, writer audit and production rollback. No Action dispatched.


### F5-C06-F2 — independent base ownership witness

Commits a03f6026, 31182c70, 7ac06c46, c8f26a00. Retained diagnostic now checks both Mesh identities, CD_MDISPS and grid mask directories and payload addresses against live census, sibling allocations and companion ledger, before and after managed rebase. This is a base multires CustomData witness, not a census of every Mesh attribute or numerical equivalence. F1 writer audit and F3 channel equivalence remain pending. No native build or Action dispatched.


### F5-C06-F3A — retained channel witness

Commits bec91dd9, 90212f94, 968acc07. Reuses existing strict channel subset comparator with optional ledger admission only for identical HIGH payload addresses with valid layout and shared registration. Ordinary callers remain strict. Retained path checks both children after rebase and before runtime adoption. Hidden, masks, colors and face sets retain existing exact comparisons; displacement numerical equivalence is not established by this structural witness. Pending F3B numeric comparison and F1 writer audit. No build or Action dispatched.


### F5-C06-F3B1 — exact rebased payload comparator

Commit a4a4d2c0. Adds exact base and HIGH displacement comparator for two independently rebased candidates in identical final corner order. Checks storage binding, corner IDs, layer UIDs, sparse layout and allocation extents before byte comparison. Reference generation and invocation remain pending; no numerical equivalence result claimed. No build or Action dispatched.


### F5-C06-F3B2 — opt-in A/B reference path

Commit 30a7e4f0. BLENDER_MULTIRES_SEPARATE_F5_RETAIN_AB=1 stages reference Mesh copies before retained rebase, creates private reference companions with independent ledger and ordinary two-pass rebase, then compares both displacement payloads exactly. Diagnostic only; additional memory is expected. Native qualification must establish Mesh copy independence and reference cleanup/provenance correctness before interpreting results. No build or Action dispatched.


### F5-C06-F1A — runtime writer admission witness

Commit 41e74a4a. Mixed runtime diagnostic now requires writable native binding AND legacy writer refusal for every adopted layer. Static inspection confirms legacy_write_allowed rejects attached owners; before attachment retained raw mirrors are not protected by that predicate, so detached diagnostic isolation remains mandatory. This does not establish coverage of all legacy call sites or actual CoW mutation correctness. Pending F1B writer call-site audit and pre-attachment authority controls. No build or Action dispatched.


### F5-C06-F1B — detached per-grid writer admission

Commit ccbe9481. Managed rebase now explicitly admits each materialized grid only if exactly one ledger ownership class applies, shared status matches protected source membership, and no runtime owner is attached. Admission is outside the sample loop; existing first-change detach and incremental witness remain intact. This is local writer hardening, not a global legacy call-site audit. No build or Action dispatched.


### F5-C06-F1C1 — early detached authority gate

Commit fcc28ea0. Managed rebase refuses source modifier aliases and attached runtime owners in either candidate before evaluator creation, including sparse layers. Per-grid ledger admission remains in place. This is an early entry gate, not a global legacy writer barrier; detached candidate isolation remains required. Pending broader call-site audit and detach verification. No build or Action dispatched.


### F5-C06-F1D1 — detach rollback hardening

Commit 055ddafe. Detached HIGH writer rejects ambiguous private/shared membership, protected private pages and undersized shared extents. If shared token release refuses, restores original mirror, removes replacement from ledger and frees it. Unexpected replacement removal failure terminates rather than risking double free. External serialization remains mandatory. Native fault injection and allocation failure qualification pending; no build or Action dispatched.


### F5-C06-F1D2 — explicit detach fault stages

Commit 19fdd902. Optional fault_stage parameter defaults to zero. Stages 1–4 refuse before allocation, after allocation before registration, after registration before mirror publication, and after mirror publication before token consumption. Each injected refusal preserves the original token and mirror and removes any replacement. Invalid stages refuse. Hooks are not yet wired to operator diagnostics or exercised by tests. No build or Action dispatched.


### F5-C06-F1D3 — managed detach fault diagnostic

Commit 5dad7ccf. BLENDER_MULTIRES_SEPARATE_F5_DETACH_FAULT accepts stages 1–4 in managed rebase. At the first required shared-page detach, injected refusal checks original pointer, level, sample count, ledger membership and counts, and full pair census. Emits rollback=1 only on these checks; no publication. If no detach is required, the hook is not exercised. Payload byte preservation and native fault qualification remain pending. No build or Action dispatched.


### F5-C06-F1D4 — exact original payload rollback witness

Commit 6407bdaa. Fault-only snapshot captures complete original allocation extent before detach, including trailing capacity. Refusal verifies original allocation length and byte equality in addition to pointer, layout, ledger counts and pair census. Snapshot allocation failure refuses without attempting detach. Normal path creates no payload snapshot. This is a per-page witness, not whole-source or operator rollback qualification. No build or Action dispatched.


### F5-C06-F1E1 — legacy mutable grid admission audit

Commit 22c572e4. Inspected legacy release/allocation/publication and stack admission sites in multires_sculpt_layers.cc. grid_ensure_impl now uses centralized legacy_write_allowed and checks descriptor allocation extent and existing payload extent before returning mutable raw alias. Both public grid ensure variants inherit the guard. free_layer already retires attached owners before raw release; detached ledger mirrors must never reach free_layer. Remaining audit: callers of raw grid APIs, direct writes outside this translation unit, and productive transaction lifetime. No global coverage claim, build or Action dispatched.


### F5-C06-F1E2B — external Undo writer admission

Commit 9e4b67b1. Direct branch audit of sculpt_paint/mesh/sculpt.cc, sculpt_undo.cc, sculpt_ops.cc, sculpt_filter_mesh.cc and multires_reshape.cc identified legacy Undo swap as a mutation boundary. Recheck runtime absence, directory identity, level, grid count and directory extent after staging and before paired CCG exchange. This is not a synchronization primitive or managed Undo implementation. Per-page identity and alias lifetime audit remain open. No build or Action dispatched.


### F5-C06-F1E2C — touched Undo page identity witness

Commit b32c322d. Staged nodes capture raw page addresses including null sparse slots. Before paired CCG exchange, validate exact address, level, sample count and minimum allocation extent for each touched grid. Allocation trace includes witness metadata. O(touched grids) pointer metadata and validation, no additional geometry payload copy. This does not detect same-address reuse or concurrent mutation; external serialization remains mandatory. Native qualification pending. No build or Action dispatched.


### F5-C06-F1E3A — Undo refresh rollback authority

Commit 5f241f3f. Existing recovery resolves live modifier/layer membership and published page addresses after refresh refusal. Added runtime absence and directory extent checks before dereferencing bound directory, and payload extent checks before rollback writes. Refusal uses existing recovery_failed path; does not restore state if binding changed. No additional payload copies. Successful refresh lifetime and managed Undo remain separate audit gates. No build or Action dispatched.


### F5-C06-F1E3B — successful refresh binding witness

Commit c2491da0. Move successful refresh return after existing live membership, legacy authority, directory and touched-page validation. Binding changes now use existing recovery_failed path even if refresh reports success. Conservative refusal may reject legitimate storage replacement; caller recovery and native refresh behavior require qualification. No extra payload copies, no build or Action dispatched.


### F5-C06-F1E3D — uncertain Undo publication quarantine

Commit 41eed913. Sticky per-StepData quarantine set on persistent payload recovery_failed; both decode directions refuse before resetting transient rejection or restoring payload. Existing decode_rejected_at propagates refusal. No automatic clearing or MemFile recovery implemented; this is a conservative per-step barrier, not global recovery. Native qualification pending. No build or Action dispatched.


### F5-C06-F1E3E1/E2 — MemFile decode refusal propagation

Commits 1b7de6bb and 4abab894. Gate applied flags on successful MemFile decode, report refusal through decode_rejected_at, preserve editor/depsgraph cleanup, refuse nested native decode when prerequisite MemFile fails, and only advance active MemFile on success. Global cursor semantics for failed target MemFile and nested prerequisite failure still require audit; failed decode may already invalidate live views or dirty flags. No automatic quarantine clearing. No build or Action dispatched.


### F5-C06-F1E3E3A — direct MemFile cursor refusal

Commit 41384784. Preserve the previously confirmed global active step on direct MemFile decode refusal; retain existing accumulating decoder boundary behavior for other step types. Nested prerequisite refusal and actual Main recovery remain separate gates. No native build or Action.


### F5-C06-F1E3E3B — nested prerequisite refusal

Commit ca31332d. Internal decoder returns whether requested callback was invoked; prerequisite MemFile refusal returns false and preserves last confirmed global cursor instead of applying accumulating decoder boundary rules. Direct MemFile refusal remains guarded. No proof of Main rollback or storage reconstruction; quarantine remains sticky. No build or Action.


### F5-C06-F1E3E3C — reconstructed HIGH inventory

Commit 9d34a048. Opt-in BLENDER_MULTIRES_MEMFILE_HIGH_AUDIT=1 audits nonempty Multires layer stacks on current Main after successful decode, strict extents, matched binding and legacy write authority. Diagnostic counts only; no cursor change or quarantine clearing. Does not prove payload equivalence, cross-stack allocation uniqueness or recovery of exchanged undo payload. Native qualification pending. No Action.


### F5-C06-F1E3E3D — reconstructed HIGH alias census

Commit 71649da7. Under existing opt-in MemFile audit, census raw HIGH payload addresses across accepted legacy stacks, check descriptor extent, report duplicate addresses separately. Expected O(N) time and O(N) pointer metadata; no payload copies. Diagnostic only; excludes rejected stacks and does not prove allocation non-overlap or numerical equivalence. Allocation-failure handling and native qualification pending. Quarantine unchanged. No Action.


### F5-C06-F1E3E3E — diagnostic exception containment

Commit b6fc7e85. Catch exceptions within optional reconstructed HIGH inventory and alias census; emit incomplete=1 and retain quarantine. Do not unwind a successful Main decode due to diagnostic metadata allocation failure. Exact payload reference and undo history reconciliation remain pending. No native build or Action.


### F5-C06-F1E3E3F — checkpoint HIGH fingerprint

Commit e9c50c9b. Existing opt-in audit captures a 64-bit FNV-1a logical HIGH payload fingerprint after successful MemFile encode and compares after decode. Includes traversal order, object/mesh names, layer/grid extent and sparse presence. No payload copies; linear byte scan, constant fingerprint storage per step. Diagnostic only: collisions, traversal ordering, incomplete identity coverage and serialization equivalence remain limitations. Missing reference or exceptions refuse comparability. Quarantine unchanged; native build pending. No Action.


### F5-C06-F1E3E3G — canonical object fingerprints

Commit 2232f70b. Sort per-object HIGH fingerprints before folding into checkpoint witness; include object/mesh session UID and modifier/layer names, preserve internal stack order. O(payload bytes + objects log objects), O(objects) metadata. Session UID stability and identity coverage require native verification. Hash collisions remain possible; no history reconciliation or quarantine clearing. No build or Action.


### F5-C06-F1E3E3H — combined checkpoint verdict

Commit 35ab872d. Reset historical per-step diagnostic verdict at every decode attempt; set only when reference is comparable, fingerprint matches, inventory rejects zero and duplicate HIGH addresses zero. Not a current Main authority token; no history reconciliation or quarantine release. Native UID stability and payload qualification remain pending. No Action.


### F5-C06-F1E3E4A — quarantined history direction

Commit e27ce937. Capture expected applied flag at uncertain Undo/Redo exchange; log expected and actual flags on quarantined retry. No automatic release; direction agreement alone cannot establish payload consistency. Native qualification pending. No Action.


### F5-C06-F1E3E4B — compressed undo representation witness

Commit 449c739e. Opt-in fingerprint before changed-frame persistent exchange and compare on uncertain recovery; includes compressed indices, positions, layer deltas and sparse presence. Waits for compression completion; raw fallback nodes incomparable. Representation equality is not semantic equality, hash collisions possible, no quarantine release. Native build and exception audit pending. No Action.


### F5-C06-F1E3E4B2 — raw/compressed Undo representation witness

Commit f13e9bf042a27cb71bde0a48d9dd1c58f7b3e1c4. Extends the optional changed-frame Undo payload fingerprint to retained raw nodes, using node representation tags, raw index/position/layer arrays, compressed arrays for compressed nodes, and sparse presence per node. Checks storage-array counts and raw index/position extents before comparison. Contains exceptions from the optional fingerprint and reports incomparable rather than unwinding uncertain recovery. The fingerprint is representation-specific and does not establish compression-independent geometry equivalence; hash collisions remain possible. Sticky quarantine is unchanged and cannot be cleared by a match. F1E3E4C MemFile correlation, F1E3E4D controlled recovery, and F1E3E5 cumulative Undo/Redo qualification remain pending. No native build, test, benchmark or Action dispatched.


### F5-C06-F1E3E4C1 — history-local MemFile checkpoint correlation

Commit b77f0fd57dee5aa8f1744bad172f09d25eee041c. On uncertain Sculpt Undo recovery, diagnostic-only traversal checks whether the active MemFile checkpoint remains linked in the current UndoStack and reports its history ordinal and label. No checkpoint pointer is retained across Main replacement; no geometry payload copy, recovery action, or quarantine release. This is not a fingerprint correlation or proof that the checkpoint matches the failed Sculpt Undo payload. F1E3E4C2 must establish explicit checkpoint/step identity and comparable witness semantics without relying on names or ordinals as durable identities. F1E3E4D controlled recovery and F1E3E5 native cumulative qualification remain pending. No compilation, test, benchmark or Action dispatched.


### F5-C06-F1E3E4C2a — live Undo/MemFile history pair validation

Commit 2e5dd902b0fc4ea2d32a6df84c9d9f179442626c. Strengthens the optional uncertain-recovery diagnostic: traverse the current UndoStack to validate pointer identity and membership of both active step and active MemFile checkpoint, then verify the checkpoint does not occur after the active step. Ordinals and names are emitted for diagnostics only, never treated as identity. No pointers retained after the check, no payload copies, no quarantine release. This is only structural history-pair validation; MemFile-private HIGH fingerprint and successful decode verdict are not yet correlated with Sculpt Undo. F1E3E4C2b, F1E3E4D, and F1E3E5 remain pending. No compilation or Action dispatched.


### F5-C06-F1E3E4C2b — read-only MemFile HIGH verdict correlation

Commits f2bddcab, e22c933e, 136a40c3. Adds ED_memfile_high_diagnostic to expose reference validity and historical decode-verification status for a currently linked MemFile step, without exposing private MemFileUndoStep layout to sculpt_undo.cc. On uncertain Sculpt Undo recovery, report this status alongside the Undo representation witness and validated history-pair membership. MemFile HIGH fingerprint and Undo representation fingerprint are deliberately not compared: they cover different representations and do not establish geometric equivalence. The accessor is read-only and does not retain pointers across Main replacement, allocate payload copies, or clear quarantine. F1E3E4D controlled recovery and F1E3E5 native cumulative qualification remain pending. Source published but not compiled or tested; no Action dispatched.


### F5-C06-F1E3E4D1 — fail-closed recovery eligibility census

Commit 544c7d9a2a1d7c0c2339526a197ba694f3dd3867. Adds an explicit diagnostic gate at uncertain persistent Sculpt Undo recovery. It records before/after representation comparability and unchanged status, while independent geometry equivalence, post-failure ownership verification, and atomic history reconciliation are conservatively unavailable (false). Consequently eligibility remains false and sticky quarantine is never cleared. This is a preparatory fail-closed gate, **not** an implemented recovery procedure. Future D2+ work must obtain independently qualified native receipts and preserve transaction atomicity before any recovery decision. No build, test, benchmark, or Action dispatched.


### F5-C06-F1E3E4D2a — post-failure HIGH structural ownership inspection

Commit 9c017bd484240b851dc33fa3efa4277801442313. On uncertain Sculpt Undo recovery, inspect the current Multires storage with the existing inspect_storage() inventory, matched binding requirement, and legacy HIGH write admissibility. Report ownership_structure_valid separately from ownership_verified: the former is a structural observation, not a proof of lifetime, page provenance, alias freedom, or successful rollback. Exceptions in this optional diagnostic are contained. Geometry equivalence and atomic history reconciliation remain unverified; eligibility is always false and sticky quarantine cannot be cleared. Source published but not compiled or native-tested; no benchmark or Action dispatched. D2b must add a provenance/lifetime receipt and independent geometry comparator before controlled recovery is considered.


### F5-C06-F1E3E4D2b — live HIGH page extent and alias census

Commit f2a92f64b622e76516798a54ac886fadd94ac424. Adds a bounded diagnostic census of currently bound Multires HIGH page descriptors after an uncertain Undo payload recovery: level/area consistency, allocated extents, and duplicate live page addresses. It deliberately does not dereference retired pages. Passing this census is not proof of allocation provenance, exclusive ownership, safe lifetime, or geometry equivalence. Ownership verification and recovery eligibility remain false; sticky Undo quarantine is unchanged. No native build, test, benchmark or Action dispatched. Next: independent geometry witness and authoritative ownership/lifetime receipts before any recovery enablement.


### F5-C06-F1E3E4D2c — independent live HIGH byte witness

Commit 7aa5e4ce6475f92751dd2f80384119a20e4525e3. Under the existing BLENDER_MULTIRES_MEMFILE_HIGH_AUDIT=1 diagnostic gate, computes a validated, sparse-aware FNV byte witness over the bound Multires HIGH layer directory before and after the uncertain persistent Undo swap. This is separate from the compressed/raw Undo representation witness and reports comparability and byte equality. It is not a full geometric equivalence proof, evaluator/CCG comparison, page provenance receipt or ownership lifetime guarantee. It cannot authorize recovery; quarantine remains sticky. No build, test, benchmark or Action dispatched. Next: review and qualify the new witness, then design an authoritative page lifetime receipt and semantic geometry comparator.


### F5-C06-F1E3E4D2d — opt-in cost containment for recovery diagnostics

Commit 4a8bac9d6dbea79054ec5ac9ebd5164d1c4fa8d3. Gate the additional post-failure HIGH storage inspection and live-page alias census on the existing valid audit witness (BLENDER_MULTIRES_MEMFILE_HIGH_AUDIT=1). Avoids the vector allocation and directory traversal in ordinary non-audit failure paths; the existing recovery failure and sticky quarantine decisions are unchanged. This is a source-level cost containment change, not measured performance improvement. D2c live witness remains opt-in. Pending: native compilation, regression and benchmark qualification; independent geometry/CCG comparator; authoritative lifetime/provenance receipt; history reconciliation. No Action dispatched.


### F5-C06-F1E3E4D2e — source audit and diagnostic formatting correction

Commit 8ff8b9ead6fd4f945883dcbb46116edca97ed0a3 corrects C++ diagnostic log newline escapes for the history-pair, recovery-gate, live-page-census and live-HIGH-witness reports. Existing BKE_multires_owner_registry.hh Ledger tracks session key/epoch/view and notifications, but explicitly is not an authoritative persistent-data revision. It does not certify individual HIGH page allocation provenance or lifetime across uncertain Undo recovery. Therefore no lifetime_verified receipt can be issued from Ledger or inspect_storage alone. Next implementation must attach authoritative generation/provenance evidence to the page exchange/escrow transaction and validate it after failure; independent geometry/CCG equivalence and atomic history reconciliation remain pending. No compilation, test, benchmark, or Action dispatched. Quarantine remains sticky.


### F5-C06-F1E3E4D3a — transaction-local HIGH page identity receipt

Commit cd8b2e08c37d29dde79ee32cf167da064055e340. Adds opt-in diagnostic at the existing staged exchange's post-refresh binding validation: compares each live directory slot against its staged published page address, counts matching/mismatching slots and detached retired pages. Only runs while stage and binding are live; never dereferences retired pages or retains addresses. This receipt is pointer identity only: allocation generation, exclusive ownership and safe lifetime remain unverified, and cannot be inferred from equality of addresses. Existing rollback and sticky Undo quarantine remain unchanged. D3b needs authoritative page generation/provenance tracking integrated with the allocation/retirement lifecycle, followed by independent geometry and history reconciliation receipts. No native build, test, benchmark or Action dispatched.


### F5-C06-F1E3E4D3b — prepublication page identity witness

Commit c048915d2dc7254b1df755be5409b731ce0c81a0. Under explicit HIGH audit, capture page identities at the final staging authority check and retain them across the paired exchange and refresh. Extend the post-refresh transaction-local receipt with original identity matched/mismatched counts. This checks only pointer continuity within one transaction; it does not prove allocator generation, lifetime, exclusivity, or cross-view provenance. It does not read retired page contents or authorize recovery. Remaining: authoritative allocation/retirement generation tracking, semantic geometry comparison, history reconciliation, native compilation and qualification. No tests, benchmarks or Actions dispatched; BUILD10/F4 protected.


### F5-C06-F1E3E4D3c — custody-aware original page receipt

Commits 3aacc793e12386c00d4cf88e8fc4281a62700dc7 and b22ac98e2430b1d31e9929efec0825c3eea5086a. Correct D3b's tautological comparison of the prepublication address with an unchanged staging snapshot. The audit now checks custody against the actual detached retired pointer when a page was removed, or the currently bound live page when it remained attached; originally sparse grids retain a null original custodian. This is a transaction-local pointer custody observation, not an allocator generation, lifetime, reader lease, or safe retirement guarantee. Recovery eligibility remains fail-closed and sticky quarantine unchanged. Native build/tests/benchmarks/Actions have not been run; compilation and runtime behavior are unqualified. Next: inspect actual page allocation and destruction paths and implement an authoritative generation/retirement receipt before considering release.


### F5-C06-F1E3E4D3d — complete custody census, still fail-closed

Commit 0d89d86493f64b9e38489c63438b3be54ee4a3ea adds a strict transaction-local custody_complete diagnostic requiring a valid binding, one checked post-publication custodian for every prepublication page identity, and zero identity mismatches. It does not claim allocator generation, lifetime or reader retirement and does not influence recovery authorization. D3d remains source-only: no native compilation, regression tests, benchmarks or Actions. Next milestone: authoritative allocation/retirement instrumentation and native qualification, then independent geometry/CCG and history reconciliation. BUILD10 and F4 remain protected.


### F5-C06-F1E3E4D3e — post-rollback HIGH custody receipt

Commits eca658443289d0bf641533bdc9c5451bfae7a232 and c130e2e2ac411bb71c96ae4dc496d9b5e18d87b0. Under explicit HIGH audit, compare original page identities captured before publication against bound directory slots after the failed refresh's payload rollback, before staged storage is destroyed. Report restored/missing original identities separately from detached incoming pages awaiting stage cleanup. Detached incoming pages are expected on some paths and do not by themselves invalidate original-page custody. This remains a pointer identity diagnostic only: no allocation generation, lifetime, reader lease, geometry/CCG equivalence, or history reconciliation proof. Sticky quarantine remains unchanged. No native build, test, benchmark or Action dispatched. Next: authoritative allocator lifecycle receipt and cumulative native qualification.


### F5-C06-F1E3E4D3f — transaction cleanup free receipt

Code commits 3a9c3f7a4c844061d081ee5344a8f8eb62ae6d32 and 5d2b7fc418f65744670d99439ce72dd434ca0541. The existing scoped staging cleanup now optionally counts actual MEM_delete calls for staged missing pages and detached retired pages. This is a local allocator-release observation; it is not an authoritative cross-view lifetime proof, a reader lease, or a generation token. No release gate or quarantine policy changed. Native compilation, tests and benchmark qualification are still pending; no Action launched. Next: ensure reader retirement/view lifetime is represented in an authoritative owner contract before enabling release.


### F5-C06-F1E3E4D3g — fail-closed rollback custody mismatch

Commit 2cc236228e5cbbbdf175afd4ab4fcf13d9fd6e06. When the explicit HIGH audit is enabled and the transaction-local post-rollback original-page custody check fails, set the existing recovery_failed output flag. The calling Sculpt Undo path can then apply sticky quarantine instead of classifying the failed refresh as a benign rejection. This does not turn pointer equality into a lifetime proof; it adds a conservative escalation only when the optional witness detects a mismatch. The current reader/view retirement contract remains insufficient for authoritative release. Native build, test and regression qualification remain pending; no Action launched. Protected BUILD10/F4 unchanged.


### F5-C06-F1E3E4D3h — staged sparse allocation/transfer census

Commit b63c3b01f6a9d52b77ff45e7b64250568d32d4bc. Under the opt-in HIGH audit, count staged sparse page allocations before the paired exchange, then count originally sparse slots with published non-null pages and consumed staging pointers after refresh binding validation. Report count consistency; do not infer global ownership, allocator generation, or reader lifetime from counts. The diagnostic does not change rollback or quarantine eligibility. No native build, tests, benchmarks or Actions were run; BUILD10 and F4 remain protected. Next: verify pointer-level correspondence and integrate authoritative reader retirement before any release gate.


### F5-C06 qualification workflow recovery (2026-12-25)

Confirmed source HEAD d0be1560c7c07580b973bb2c6cc525fe94806973 on experiment/high-cow01. Existing infrastructure workflows high-cow01-native.yml and bse-f5-c04-cumulative-native.yml pin older commits, so they cannot qualify current D3h source. New opt-in workflow in Brunoarmeni86/BSE-Build-Infrastructure: .github/workflows/high-cow01-f5-d3-qualification.yml, infrastructure commit d19180a8ff5d8b634c555098a34b52d04ab6250a. It targets BRUNO-BSE-01 and C:\BSE-Release, checks BUILD10's protected hash and clean source, fetches and pins exact D3h commit, and supports default preflight-only or optional native Blender compilation. It restores the source checkout after compile and does not install over BUILD10. This workflow has been published but not dispatched or validated; no native test/Undo/Redo/benchmark qualification is included yet. A follow-up cumulative functional workflow and actual results are still required before any release decision.


### F5-D3 native compile qualification and benchmark gate (2026-12-25)

Native compile qualification PASS: infrastructure workflow `high-cow01-f5-d3-qualification.yml`, run 51792936930, infrastructure commit 4c612611dc168dd27e9c2f16c2b0c43c4553e101, pinned BSE source commit c70bb56f855e9fa6b97b059275b878274966bae3. The prior run 51790766972 FAILED with MSVC C4002 in sculpt_undo.cc at the BLI_SCOPED_DEFER cleanup receipt. Fix c70bb56 separates the comma-separated size_t declarations; the subsequent native Blender compile job completed SUCCESS. Evidence: https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51792936930 . This qualifies compilation only: it is NOT evidence of Undo/Redo/Separate functional correctness, lifetime safety, geometry equivalence, or performance improvement. The workflow restores the original source checkout and checks the protected BUILD10 executable hash; F4/BUILD10 remain protected.

Benchmark requested by user after compile PASS. Benchmark status: AUTHORIZED BUT NOT EXECUTED as of this documentation update. Before claiming results, run a pinned isolated candidate against unchanged BUILD10/F4 using identical representative fixtures, record per-case timings and peak memory, warmups/repetitions, source/executable hashes, feature flags, and geometry/Undo/Redo/Separate equivalence. Preserve full logs and receipts. Do not equate compile PASS with runtime qualification; no benchmark numbers have been observed yet.


### F5-D3 cumulative qualification and mandatory failure cause ledger (2026-12-25)

User explicitly authorized a single cumulative native qualification with five L5 cycles and required a failure-cause register. Infrastructure commit 60d6c170cba893c9d5ac4611f1e6d977db9c3df3 adds manual workflow `.github/workflows/high-cow01-f5-d3-cumulative.yml`, pinned to source c70bb56f855e9fa6b97b059275b878274966bae3. This reuses the established HIGH-COW01 native test/benchmark driver rather than silently replacing baselines; L5 five-cycle diagnostic defaults to true. Existing baseline/fixture/hash expectations remain strict and may need requalification for the newer checkpoint. Native results, comparative speedups and correctness are NOT yet known.

On failures, a JSONL cause register is written under `C:\BSE-Release\reports\HIGH_COW01_F5_D3_FAILURES\`, with UTC timestamp, run ID, attempt, source SHA, phase, exception reason, category, and UNRESOLVED disposition. An always-run artifact publication step uploads the register and cumulative report directory; preflight failures before the report folder exists still have the dedicated ledger path. The trap records thrown failures, but cannot guarantee a ledger for abrupt runner/power loss; GitHub run status remains authoritative in that case. No new Action has been dispatched by this update. Do not mark the benchmark PASS without inspecting native logs and all evidence. BUILD10/F4 are protected.


### F5-D3 cumulative native evidence review — run 51795920559 (2026-12-25)

Evidence: https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51795920559 ; uploaded artifact high-cow01-f5-d3-cumulative-51795920559 (artifact ID 17853535796). Pinned source c70bb56f855e9fa6b97b059275b878274966bae3. Candidate executable SHA256 001A6CA1EC769BB18A1EFECCDC64308FEDDED8FFD5420C84F63ECB2340440BFD. Workflow SUCCESS, native Blender compilation/install PASS, native ownership GoogleTest XML 95 tests, 0 failures, 0 errors. Private bounded exact synthetic oracle PASS for high_intern_off and high_intern_on, Q09 review PASS, residual I/O review PASS. Protected BUILD10, prior M05 candidate, L5 fixture hash checks PASS; original checkout restored.

L5 five cycles: summary status PERFORMANCE_COMPLETE, correctness=false, geometry=NOT_MEASURED, admission=NOT_CERTIFIED, comparisons empty. Candidate private bytes cycle 1 SCULPT 8,613,347,328, cycle 5 SCULPT 8,972,107,776; +358,760,448 bytes (+342.14 MiB; +4.17%) across those two snapshots. This is not sufficient to diagnose a leak. The 26 HIGH_COW01_EXCLUSIVE_REUSE diagnostic entries each report admitted=0, pages=0, bytes=0: no exclusive page reuse observed, hence no memory benefit demonstrated in this lane. 26 copy diagnostic entries observed. The bounded synthetic live_review cycle_ms medians were 314.948 ms for high_intern_off and 308.731 ms for high_intern_on (four cases per lane); not an equivalent BUILD10/F4 A/B and not evidence of production speedup. No baseline-matched BUILD10/F4 timing and memory series was included in this artifact.

Qualification classification: NATIVE COMPILE PASS; NATIVE OWNERSHIP SUITE PASS; BOUNDED SYNTHETIC EXACT ORACLE PASS; FIVE-CYCLE L5 DIAGNOSTIC COMPLETE; GEOMETRY/REAL STROKE/UNDO/REDO/SEPARATE PRODUCTION ADMISSION NOT CERTIFIED; PERFORMANCE IMPROVEMENT NOT PROVEN. No failure register JSONL was produced because this successful run recorded no trapped failure; runner crashes may bypass trap. Next: isolate why exclusive reuse admitted zero, establish equivalent baseline runs with fixed fixture/flags and repeated samples, perform geometry/Undo/Redo/Separate comparisons, and maintain BUILD10/F4 protection. Do not claim release qualification or speedup.


### H02 rejection-cause instrumentation (2026-12-25)

Code commit 3b3664bb7da14aeddb68d228b12f824b05869636 in `source/blender/blenkernel/intern/multires_sculpt_layers.cc` adds a read-only diagnostic to the existing opt-in HIGH_COW01_EXCLUSIVE_REUSE receipt. It classifies early rejection as same_object, destination_runtime, empty_destination, invalid_or_borrowed_source, invalid_or_borrowed_destination, no_compatible_layers or no_compatible_pages, and records matching layer/page counts plus incompatible layer/page counts. It does not relax reuse admission, ownership checks, retirement, allocation or publication behavior. No benchmark or native compile has been run for this new commit: implementation is UNQUALIFIED. The previous native 95/95 PASS and L5 0/26 reuse apply only to earlier pinned source c70bb56 and must not be transferred to this commit. Next: compile and run opt-in diagnostic with the new pinned commit, collect per-reason counts, then decide whether the L5 fixture exercises a reusable CoW destination. BUILD10/F4 protected.


### H02 rejection-cause native qualification dispatch preparation (2026-12-25)

Infrastructure workflow `.github/workflows/high-cow01-f5-d3-cumulative.yml` updated in commit d2ad45fcd60324b8de551e7ea8208e7406d7647f to pin diagnostic source commit 3b3664bb7da14aeddb68d228b12f824b05869636, replacing the earlier c70bb56 pin in the compile and failure-register metadata. The cumulative workflow retains its default enabled L5 five-cycle diagnostic, native ownership suite, bounded A/B and fail-cause JSONL. It is READY FOR MANUAL DISPATCH, not yet executed at the time of this update. Do not assign prior 95/95 PASS or benchmark results to the new source commit. After execution, classify every H02 reuse rejection reason from the emitted stdout and verify build/tests, fixture provenance and protected baseline hashes.


### H02 rejection-cause native results — run 51799670452 (2026-12-25)

Native cumulative Action: https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51799670452 ; infrastructure head d2ad45fcd60324b8de551e7ea8208e7406d7647f ; source pinned 3b3664bb7da14aeddb68d228b12f824b05869636 ; artifact `high-cow01-f5-d3-cumulative-51799670452` ID 17854985741. GitHub conclusion SUCCESS; native job build/install and cumulative checks SUCCESS; 95/95 native tests PASS; L5 fixture hash protected; L5 process and status PASS; five-cycle L5 enabled. Job log contains 26 H02 L5 receipts, all `admitted=0 pages=0 bytes=0 reason=empty_destination matched_layers=0 matched_pages=0 rejected_layers=0 rejected_pages=0`. Thus L5's zero reuse is specifically due to an empty destination, not evidence of failed compatibility/ownership logic. The native test suite independently emitted `admitted=1 pages=1 bytes=72 reason=none matched_layers=1 matched_pages=1 rejected_layers=0 rejected_pages=2`, proving one controlled H02 reuse event, NOT a meaningful production performance benefit. Next qualification must exercise a pre-populated, exclusively owned destination through the real CoW path, measure matched baseline latency/memory and preserve baseline hashes. No claim of production performance improvement or regional HIGH CoW qualification is warranted.


### H02 repeated pre-populated destination regression (2026-12-25)

Source commit 5aa5540ec099d5d9aaad0fa1222bf4b2ea189c5b adds `MultiresNativeHighOwnerV02.RepeatedPopulatedDestinationReusePreservesIsolation`: one source with one exclusively owned HIGH page and one destination already owning a compatible HIGH page; eight successive `copy_after_generic(..., reuse_high=true)` calls verify destination page address reuse, current source data copied, and absence of source/destination aliasing after independent destination edits. This is a deterministic native unit regression, NOT a production L5 prepopulated-destination benchmark or latency/memory A/B. It is implemented but NOT COMPILED/TESTED/QUALIFIED at this commit. Next: pin a fresh native qualification workflow to this source commit and run manually; separately design a real CoW fixture with populated destination and matched off/on measurements. Prior run 51799670452 remains evidence for previous source 3b3664b only.


### H02 repeated destination native dispatch ready (2026-12-25)

Infrastructure commit 29a75af03dbbe183e157ed4ce032e6867b4fbdf0 updates the existing `high-cow01-f5-d3-cumulative.yml` workflow to pin source 5aa5540ec099d5d9aaad0fa1222bf4b2ea189c5b (both source checkout and failure metadata). It retains isolated build, native 95+ tests, bounded A/B, L5 five-cycle diagnostic, protected fixtures/build checks and failure register. This qualifies the new eight-iteration populated-destination regression if executed successfully. The L5 driver itself still exercises empty destinations and is not a real populated-destination performance benchmark. Workflow is READY FOR MANUAL DISPATCH; no new run or native PASS can be claimed before execution.


### H02 repeated prepopulated destination native PASS — run 51803725151 (2026-12-25)

GitHub Actions https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51803725151 completed SUCCESS on infra head 29a75af03dbbe183e157ed4ce032e6867b4fbdf0, source pin 5aa5540ec099d5d9aaad0fa1222bf4b2ea189c5b. Native job 160152610082: isolated build/install PASS, 96/96 tests PASS (4 suites), including `MultiresNativeHighOwnerV02.RepeatedPopulatedDestinationReusePreservesIsolation` PASS. Its eight consecutive H02 receipts each show `admitted=1 pages=1 bytes=48 aliases=0 reason=none matched_layers=1 matched_pages=1 rejected_layers=0 rejected_pages=0`; the test checks pointer reuse, copied payload and source/destination isolation. Protected L5 fixture check PASS, L5 process/status PASS; 26 L5 H02 receipts still all `reason=empty_destination admitted=0 pages=0 bytes=0`. Artifact `high-cow01-f5-d3-cumulative-51803725151` ID 17855249281 (~10.9 MB). This qualifies repeated reuse in a controlled native test, not production L5 prepopulated destination or a demonstrated latency/memory improvement. BUILD10/F4 are not modified by the isolated workflow.


### H02 bounded populated-destination A/B microbenchmark (2026-12-25)

Native source commit a8a7dfc5fabf209a32313d16a161852baea9ea3c adds `MultiresNativeHighOwnerV02.PopulatedDestinationCopyABMeasurement`. Two independent lanes (`ordinary` and `reuse`) each start with 128 exclusively owned destination pages, 256 float3 samples per page, and perform 12 successive `copy_after_generic` calls against the same source layout. Each lane validates copied payload, non-aliasing and destination isolation; the reuse lane also requires 12 first-page pointer recoveries. A `[HIGH_COW01_POPULATED_AB]` log line reports elapsed microseconds, reused first pages and payload bytes for each lane. This is a bounded *native microbenchmark*, not the full LionSculpt L5 scene, and timings from a single run are descriptive, not statistically conclusive. No claim of peak-memory improvement is made by this fixture. Infra workflow commit 21e71efbe3e99db5ff6a53fdf76116db12d8b0fa pins this source for isolated compilation and native test execution. STATUS: IMPLEMENTED/PUBLISHED, NOT YET COMPILED OR QUALIFIED. Existing L5 five-cycle fixture still produces empty destinations; it is retained for regression checks rather than presented as populated-destination A/B evidence.


### H03 native A/B full-page verification extension (2026-12-25)

Code commit 49f16cd32f987ec2469e305c7af4aa44ce196ee5 extends the bounded 128-grid, 12-copy fixture to snapshot all 128 destination page pointers per iteration; check every page payload against source, count all recovered pages (expected 1536 in reuse lane), and count/assert zero source aliases. The receipt now includes `reused_grid_pages` and `aliases`. Infrastructure commit f3cd695ff3a957e12b5990f8d27825582b4231b0 pins this revision. Native compile, test outcome, elapsed times, and real-world RAM benefit remain UNVERIFIED. H04 production integration remains a separate pending audit because L5 diagnostics still show empty destination; do not infer production reuse from the native fixture. No Actions dispatched by this update.


### H04 read-only evaluated destination provenance (2026-12-25)

Code commit ea931aba29569d41826775228b66e28e106db515 extends the existing H02 receipt with `dst_layers_before`, `dst_pages_before`, `src_layers_before`, and `dst_runtime_before`, captured before generic modifier copy. This distinguishes no destination layers, destination layer directories with zero resident pages, and runtime-bearing destinations, without modifying ownership, lifetime, or copy semantics. The production integration remains blocked pending actual native L5 receipts proving which state occurs and where destination ownership can safely be retained. The 128-page A/B test remains in the same source revision. Infra pin: f6ebcdd1d52dc0dacafa7708fb11316949c66398. Status: CODE PUBLISHED; COMPILE/TEST NOT RUN. No performance or production CoW benefit claimed.


### H04 functional implementation: order-independent exclusive HIGH reuse

Source commit d3d36fdcd02395c985fbdc04eaf844a7bf7b075f changes the production `LegacyHighCopyReuse::prepare` algorithm: instead of matching layers by list position, it searches for an exactly one-to-one matching `sculpt_uid` across source and populated destination, checks level/grid compatibility, and refuses duplicate/ambiguous UIDs. It retains existing page layout, allocation extent, runtime/borrowed-owner, no-alias and ownership-transfer protections. This is a functional C++ copy-path change, not merely logging or documentation. Source commit e2dedc4bf6530b2db797f02198f290f0350c6b69 adds a native regression that reverses destination layer order, requires both old page pointers to be reused in their correct UID layers, verifies payloads and source isolation. Infrastructure pin c1b7118d7bdc005730dbdc78d1fd8f8d9ddff4f4. STATUS: IMPLEMENTED/PUBLISHED, NOT YET COMPILED/TESTED. This improves the *populated* destination case but does not solve the L5 empty-destination condition; no real-scene benefit claimed.


### H04 functional empty-destination managed CoW fallback (2026-12-25)

Production copy-path change 5f788f05e063276567ee391cf9109a5015de2c18: when H02 exclusive reuse is requested, the evaluated destination has zero layers, and managed HIGH sharing is **also explicitly enabled**, the existing `clone_detached_high_reader` CoW path is now eligible instead of being suppressed by H02. It only shares safely managed source layers, and retains deep-copy fallback for ineligible layers. Populated legacy destinations still use the exclusive reuse pool. No unsafe sharing of raw legacy pages is introduced. Native regression commit 776640c0c311868bea5030fe1bb9f5f96bc82e20 creates a managed source and an empty destination, requires shared detached-reader binding, then performs regional source write and checks the reader preserves the old value. Infra pinned commit 79b151bf81eef47b01c271cea7cb8dc66944d961. Status: CODE IMPLEMENTED/PUBLISHED, NOT COMPILED/TESTED. This requires both existing opt-in environment flags; L5 currently enables H02 but not necessarily managed sharing, and source layer adoption is not guaranteed. Therefore production L5 reuse and performance benefit are still UNPROVEN.


### Qualification gate and H04 L5 opt-in (2026-12-25)

Prior run 51807216189 (infra 21e71ef) SUCCESS, 97 native tests passed. H03 single-run populated A/B: ordinary 399 us versus reuse 559 us for 12 copies of 128 grids x 256 float3; pointer coincidences in ordinary lane are not proof of reuse, and this one-shot timing is not statistically conclusive. L5 remains 26/26 empty-destination receipts. This run predates H04 changes and must not qualify them.

Infra commit 5ff1574e29237d1666b01423488125f36dd20911 adds default-OFF workflow_dispatch input `l5_managed_high_cow`, which sets `BLENDER_MULTIRES_HIGH_SHARE_FINAL_A=1` for the L5 diagnostic only when explicitly selected. H02 reuse remains enabled in that diagnostic. This allows a controlled test of the actual empty-destination managed CoW fallback with existing native and protected-build checks. No workflow dispatched automatically. Do not claim production success until native regression, managed-reader receipts, geometry equivalence and L5 qualification are confirmed. If L5 sources lack managed ownership, adoption/lifetime integration remains a separate necessary implementation.


### H04 L5 managed binding receipts (2026-12-25)

Source commit a5a4d67303441a0a7529e50c159bc07a14858308 adds read-only [HIGH_COW01_MANAGED_L5] receipts to the production copy_after_generic empty-destination managed fallback. It reports source_managed_layers using NativeLayerHighRuntime::writable_binding and destination_reader_layers using NativeLayerHighRuntime::attached after copy_impl, alongside source/destination layer counts. This distinguishes a selected fallback from successful native reader attachment; no ownership adoption or mutation is introduced. STATUS: CODE PUBLISHED, NOT COMPILED OR TESTED. Next: pin source in isolated infrastructure workflow, manually qualify native L5, inspect receipts; if source_managed_layers=0, design a quiescence-verified adoption boundary rather than blindly sharing legacy pages. BUILD10 and M05 protected.
