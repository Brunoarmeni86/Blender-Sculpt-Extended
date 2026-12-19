# Architecture and dependency contracts — pass 01
2026-12-19. Direct header reads lines 1–85 at 9cb538916151f50f1bc98ca985ce2c40664fb042; additional historical anchors in 02_NATIVE_CODE_MAP.md. Not a current release certification.

## Authority and lifetime
Original Object/Mesh/Multires modifier own persistent data. Evaluated CCG and PBVH are derived views, not independent publication authorities. Native adapter must pin actual owner, CCG, PBVH and buffers separately from diagnostic reservations. Stable identity and generation witnesses do not grant cache reuse.

| Header under source/blender/blenkernel | Verified blob | Contract |
|---|---|---|
| BKE_multires_owner_registry.hh | 2f6043798dc41e334d0e4103dbe5dc50b3232bab | Key original object/mesh/modifier session IDs; process-unique epochs; conservative all-channel invalidation at attach; external edits and MemFile coverage incomplete |
| BKE_multires_mutation_batch.hh | f33044ea1cf798d8339e81534085f15dee71b6fb | Outer reservation before mutable spans; worker copies share reservation; short state mutex; busy does not wait; separate opt-in brush/filter/cloth probes |
| BKE_multires_reader_census_stable01.hh | fa93c22eec800f84fb40962b00a10bc07c89f658 | Diagnostic opaque dependencies, sorted unique keys, overlap merge; 256 readers and 4194304 keys; no lifetime pin or universal quiescence proof |
| BKE_multires_sparse_owned_exchange.hh | 9dbec7eff11b8f2cc7d9e1e22175b77eb8a54b12 | Alternate unique ownership; pre-reserve directory; reject local duplicate/alias slots; release bindings before retirement; external admission required |
| BKE_multires_immutable_page_store.hh | 5192713e13842613c4afe6899a5c6c9e32409926 | Detached absent/uniform/dense encodings; missing key unknown; domain-specific byte checks; 64 MiB page bound, not process budget; not DNA allocator |
| BKE_multires_publication_recovery.hh | 3ec519be2bd57e23ed143a800858e2db579bef3a | Monotonic session latch and process registry, 64 mesh IDs; unknown/exhausted identity fail closed; no reset without verified recovery; serialization quarantine |

## Recovered dependency model (design contract, not universal observed call graph)
1. Editor admission identifies original owner and operation/domain.
2. Native boundary and actual lifetime ownership precede mutable access.
3. Storage inventory, stable corner/layer identity and revision witnesses constrain detached staging.
4. Numeric evaluation and regional closure produce candidate; independent validation checks affected and protected channels.
5. ChannelPlan plus native exclusion authorize no-fail exchanges only after all fallible work is prepared. SparseOwnedExchange is a mechanism, not authorization.
6. Retain old allocations until readers retire; release borrowed slot bindings before descriptor replacement. Never flush stale derived view after master publication.
7. Rebuild evaluated view and verify surface, companion channels and payload; coordinate Undo/Redo at the operator boundary. On failure restore under fresh valid bindings or quarantine if recovery cannot be proven. Fixture fatal paths are not production policy.

## Cross-subsystem dependencies to preserve
- Subdivision, Separate, symmetry and Delete Higher share original storage and layout changes; each needs its own admission and complete companion-channel staging.
- Sculpt stroke and lower-level Undo depend on matching topology/frame and detail-preserving Commit; structural MemFile is a separate route.
- PBVH/CCG dirty journals and normal caches are derived from geometry and channel mutations; conservative invalidation remains fallback.
- Draw Transport, layer animation, Shape Keys and depsgraph evaluation require caller audit before claiming shared transaction coverage.
- Ordinary Mesh/Dyntopo paths must remain independent from Multires-only assumptions.
- Immutable snapshots and reader census are detached/diagnostic in historical evidence; do not promote as native storage or universal synchronization.

## Reuse decisions
Reuse existing owner registry, channel contracts, mutation boundary, sparse exchange, journal and recovery mechanisms before introducing new abstractions. Keep diagnostic flags distinct from production defaults. Potential quadratic duplicate scans in exchange add/rebind need measured workloads before optimization. No native edits, builds or benchmarks. Next: CPU performance inventory and reconcile latest BC2, CORE PERF and PR29 evidence.
