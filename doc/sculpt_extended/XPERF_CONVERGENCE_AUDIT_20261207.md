# BSE — XPERF/PERF06/SCP convergence audit
2026-12-07. Read-only source/ancestry audit followed by this documentation commit on ordinary XPERF only. No source merges, cherry-picks, new binaries or performance claims.

## Pinned inputs
- PERF06 audit/t1539-recovery-screening: 4f6949fd7ec20c19a030f92514ca0935b4848b69
- XPERF experiment/xperf-s300-extreme: 5cd751794024b7b38904f970e8d30601760a362b
- EXTREME experiment/xperf-virtual-sculpt-core: 826d21843bd48ad7ba7ffa18f8359015c6cee214
- SCP experiment/sculpt-compute-performance-v01: 55d549ff7bad3358642d1fce291ec0f3e84cb465
- Sparse Blocks: 021af81e9c053ec98cbc202ae8db21b9eddccfae
- VME: 1f422e8548adfeef288ae2fc42215d4bc2a7c457
- T153 sparse prewrite: 8a19469f253d39d1ca43314f11cf9fb6b6da4a03
- Polypaint Compute: 7f7c30cd220326e5e094b813dd35d8190c460856
- Layer cache budget: a41f84d1ca0994b515c72a30dc4258a3317a4123
- Undo CCG authority: 4031e4d3c2c10d99c28f5aba20a6bc94d0b7070b

## Ancestry verified via GitHub compare
PERF06 and XPERF diverge from c5d7332f482417422a23d0836007d683a757acda: 24 PERF06-only and 31 XPERF-only commits. EXTREME and XPERF diverge from b83dad2164346b8a52a2588b729ffefcecb11d42: 1 EXTREME-only charter and 5 XPERF-only commits. Polypaint Compute and T153 sparse prewrite are ancestors of PERF06 (639 and 528 commits respectively); ancestry does not guarantee every earlier behavior remains enabled. SCP diverges from 4489fd423db5fab18989333978184475c6fde078, 18 SCP-only and 1558 PERF06-only commits. Common-base to SCP diff contains 11 files: 2 workflows, 3 docs, 5 standalone tests, one 22-line native addition to sculpt_smooth.cc. Do not blanket merge. Large GitHub comparisons return at most 300 files; no claim of exhaustive history.

## Shared code verified by matching exact Git blob SHA at both PERF06 and XPERF pins
All under source/blender/blenkernel unless noted:
- BKE_multires_immutable_page_store.hh 1fc4d4f692fbc0ca192a798a9ff8348451ef1024
- BKE_multires_multichannel_recovery_stage.hh 2dd321ba718fca0b461308fdad738b2bb10c6fc1
- BKE_multires_mutation_batch.hh 527d30db1f2091d0fb48abb1396db73050b67742
- BKE_multires_local_publication_receipt.hh 742d802c1327a2cc3fbf16f9dcbf602e777a3ec2
- BKE_multires_sparse_prewrite.hh 57919df1b19d043806931b9dc3b427c295b2d7d7
- source/blender/editors/sculpt_paint/mesh/sculpt_smooth.cc 6b8dee27f7baafbbdc9ecf4ae6584e039416353b (SCP opt-in marker absent at both pins).
LifetimeWitness reviewed at PERF06; no independent matching blob check at XPERF in this audit.

## Ownership and reuse decisions
1. ImmutablePageStore is a detached, persistent AVL directory with shared sealed PageImage payloads, CAS root publication, same-store historical restore as new revision, bounded cumulative requested staging bytes, stale and allocation refusal. Reuse its semantics and existing tests for COW/master recovery; do not build a competing authoritative store. It is not a resident tile cache. Missing means unknown, not zero. RecoveryDomain has no derived normal or evaluated position domain. Encoding Absent/Uniform/Dense is not general lossless compression. Budget excludes retained roots, allocator overhead and shared_ptr control blocks. Independent page equality and pointer distinction do not prove independent native writer coverage. Do not use this API as a native authority or add derived normals to recovery domains just to reuse it.
2. Multichannel recovery: use existing RecoveryScope/RecoveryPageKey for master data, explicit closure and independent input, preserve rollback/fatal semantics. Derived views need distinct domain and scope, not interchangeable with recovery pages.
3. MutationBatchGate: shared reservation state, batch/exclusive exclusion, BUSY refusal. Native probe explicitly unbound; does not pin native arrays or establish ownership. LifetimeWitness weak observation likewise does not close check-use race. Any future tile cache must use actual read lease/quiescent interval independently, and invalidate on unknown writers.
4. LocalPublicationReceipt: reuse protected payload domain vocabulary and independent committed/consumed proof for graph-side decisions. Never synthesize proof from notification epochs, equal cache keys or pointer identity.
5. XPERF journal is exact touched-sample representation, not a second master or copy-on-write store. SparsePrewrite captures before writes for verification, not equivalent to native Undo. Keep these functions separate. Derived normal band and tile cache remain nonauthoritative and read-only until native parity and producer/revision closure.
6. SCP V04: only isolated native addition to sculpt_smooth.cc, guarded by BLENDER_SCP_GRID_INTERIOR_V04. Absent in PERF06 and XPERF pins. Re-evaluate actual current interior neighbor order and boundary/factor behavior; transfer as isolated candidate only, preserve mask/hide/UV and native seam semantics. Existing V06/V07 synthetic tests useful regression reference, not measured stroke performance. The source change has not been validated in native Blender here.
7. Sparse Blocks design from October is a design reference, not implementation. Already has adaptive sparse/dense blocks, COW, bounded cache and exact closure concepts. Retain distinction between absent-zero layer payload and uncaptured recovery page. VME R24 telemetry/policy is relevant to residency thresholds, but no dependency on adaptive geometry or detail reduction for S300. Polypaint and T153 ancestry makes reimport inappropriate.
8. S300-P1 already independently caches PBVH face bounds in PERF06; converge on its existing flag, preserve order of incoming minima/maxima, reject nonfinite/empty, include budget and separate exact verify mode; no competing runtime implementation. XPERF word-clear is separate low-risk candidate. Normals S06 two-row scratch already in main; N3 band/tile is a different optimization. Compact staging and PERF04 sparse layer Undo already present; do not count as new.
9. GPU resident execution, full asynchronous scheduling and lossless compressed backing remain open. Chunked VBO staging and GPU research are infrastructure, not proof of full residency or GPU brush speed.

## Next work in dependency order
C01 (ordinary XPERF): N3C derived normal tile cache with explicit owner/view/layout/producer and independently established source generation; no persistent master writes; compare actual tile hits with dense fallback. Use shared lifetime and mutation semantics but no false lease. Enforce retained bytes and transient admission independently. No buffer retirement yet.
C02: prepare separately reviewed word-clear and S300-P1 hardening on a fresh integration branch from current PERF06, preserve existing flag semantics and native changes. Build OFF/ON separately from diagnostics. Do not overwrite active local builds.
C03: recover SCP V04 isolated delta and test corpus; actual native parity, then timing. Check current code and flag collisions first.
C04 (EXTREME): extend existing immutable store contract rather than recreate COW root publication. Design total retained-root budget, multi-page lease/eviction and backend adapters separately; do not change native authority. Import only missing, reviewed source/test changes after comparing exact blob hashes. EXTREME remains separate.
C05: actual native campaign for combined changes, then normal draw reader migration, exact producer-specific fallback and only later dense retirement. Same binary flags OFF/ON, independent oracles, masks/visibility/face sets/polypaint/layers, seam, shape keys, undo, save/reopen, broad workloads; log CPU/GPU peaks and latency separately. All future gates conditional on native correctness, not a schedule.

Audit limitations: targeted file/branch checks, not complete repository-wide call graph or local PC inspection. No native build/test performed in this audit. No blanket merging, no automatic promotion. Sources are pinned; recheck current heads before applying patches.
