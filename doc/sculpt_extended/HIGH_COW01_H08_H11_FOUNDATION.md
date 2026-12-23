# HIGH-COW01 H08–H11 foundation — 2026-12-23

Parent eef1330affa11c3aecd0afc4e254f8727b304f83. BUILD10 and the M05 candidate remain protected; no merge or release.

| Stage | Implemented in this checkpoint | Still required |
| --- | --- | --- |
| H08 | Explicit detached immutable reader retains already-managed High pages; validates layer identity; optional ordinary Subdiv snapshot (BLENDER_MULTIRES_HIGH_READ_SNAPSHOT_H08=1, default off). Stages all sampled descriptors before changing the binding; no corrected RC2 or external storage. | Native evaluation oracle, source/mesh retirement and invalidation barriers, evaluator/CCG lifetime and concurrency proof. |
| H09 | Reusable detached read-copy API and identity refusal; ordinary modifier copy remains deep, no automatic master/evaluated sharing. | Safe live master admission, evaluated copy/CCG transitions and production ownership propagation. |
| H10 | Managed active layer blocks global legacy Commit fallback and final raw exchange; legacy symmetry rejects a managed stack. Previous H07 regional/structural handoff remains. | Full writer matrix, transaction correctness, structural handoff integration in live paths. |
| H11 | Persistent position Undo/Redo legacy raw exchange blocked for managed layers, including early deferred route; existing deep Undo clones and transient runtime serialization behavior unchanged. | Real managed Undo/Redo transactions, MemFile save/reopen, group/symmetry/Separate, Shape Keys, Draw Transport qualification. |

Scope: read-copy only for already managed uncorrected layers with no base payload; optional evaluator snapshot only for all sampled, top-level layers. No implicit live ownership adoption, no reader promotion, no new concurrency mechanism. Snapshot admission failure preserves existing borrowed evaluation; it does not certify retirement. Base cage, mesh, CCG and texture storage are not retained by this feature. Pointer-identity reuse and correction binding cannot treat the new snapshot as the live modifier. H08 native tests exercise read-copy retention across source COW and disposal and foreign-runtime refusal; not evidence of evaluator integration or production memory gains. Existing source-exclusion contract still applies.

Native compilation, 88-test suite (86 previous plus 2 new), exact private A/B and optional L5 copy diagnostics pending. The user manually launches benchmarks. No native results claimed from this source, no productive COW enabled.

## Qualification registration

Source checkpoint: aab559b3039f007b99a7b1344f91ed85e672398c. Infrastructure main: 0739222c568f04218bb7a8c5783b942024b56de1. Verified active manual-only workflow: https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/workflows/high-cow01-h08-h11-native.yml (ID 465371423). The C01 run 51321231962 succeeded. C02-C run 51324230327 was in progress at registration, pinned infra SHA 25deb3b5b923c859449901823f5add3580fe4026; it must succeed before H08-H11 can compile. No new workflow dispatch. Optional L5 copy diagnostic defaults to false and does not measure live master COW.


## Continuity execution — 2026-12-23 (post H08-H11 workflow dispatch)

Read-only connector verification:
- [H07-C01 51321231962](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51321231962): workflow **success**, native job 158551422029 success; artifact `high-cow01-h07-c01-51321231962-1` (5161 bytes) present. This checkpoint does not reparse its ZIP into test receipts.
- [H07-C02-C 51324230327](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51324230327): **in_progress** when queried; native job 158559696939 still in its isolated build/exact A/B step, artifact list empty. Live log download returned a 404 (temporary log blob unavailable), not an observed test failure.
- [H08-H11 51326223070](https://github.com/Brunoarmeni86/BSE-Build-Infrastructure/actions/runs/51326223070): **pending**, no jobs or artifacts; its workflow explicitly gates the build on H07-C02-C completing successfully at pinned infrastructure SHA `25deb3b5b923c859449901823f5add3580fe4026`. No additional run was dispatched. Native 88-test result is **NOT YET AVAILABLE**.
- Experimental branch head before this tranche: `a1a08192df41ae9cb8196774cc798c18f60bfa88`, containing only the documentation update over H08-H11 source `aab559b3039f007b99a7b1344f91ed85e672398c`. Both pending campaigns remain pinned to their original source SHAs.

H09 incremental source tranche (NOT in the pending native runs):
- `ScopedNativeHighOwner::share_read_only` now explicitly refuses a destination scope already in a non-empty mode, before its descriptor overlap checks. Existing `valid()` and `bind_read_only` permit read-only sources, so a detached immutable reader can share its independently retained High tokens into a second empty detached reader. No new mutable access, promotion, implicit master adoption or production copy optimization.
- Added native `H09ImmutableReaderCanShareAnotherDetachedReader` test: source -> first reader -> second reader; duplicate destination refusal; identical shared High address, sparse slot, zero writable transaction admission, source retirement and intermediate reader retirement with the final reader preserving its value. This is a staged test, not a PASS until a later manually launched cumulative build compiles and executes it.
- Pending H08-H11 run uses the **earlier pinned source** and cannot qualify the H09 additional test. Next cumulative test count must be at least 89 (88 prior + this test), with exact `MultiresNativeHighOwnerV02.H09ImmutableReaderCanShareAnotherDetachedReader` receipt and native build identity checks.

Further work remains gated: independent CCG/PBVH/evaluator alias retirement; live master adoption; evaluated copy replacement with explicit shared reader ownership; PERF02 and every external writer boundary; serialization/MemFile/Undo; exact geometry and process-memory A/B. BUILD10 and M05 candidate unchanged. Do not equate this new reader-chain test with live production RAM reduction.


### FINAL-A01/A02 — 2026-12-23

- `26d202217de3be85fac4f6561f4121c14fde466e`: idempotent writable-master admission; immutable readers are refused.
- `10e8bd60270dc2e63d23e33cf06001c007b64d21`: experimental admission in `add()` before list publication, gated by `BLENDER_MULTIRES_HIGH_ADOPT_NEW_FINAL_A=1` (default off).
- Evaluated sharing remains independently gated by `BLENDER_MULTIRES_HIGH_SHARE_FINAL_A=1`.
- Existing master adoption is not implemented. Downstream initialization, legacy writer compatibility, CCG alias retirement and cumulative native tests remain open. Do not enable for production before qualification.
- H07-C01 and H07-C02-C jobs succeeded; H08–H11 job was in progress at last inspection. These runs do not qualify FINAL-A commits. No measured memory or performance benefit yet.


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
