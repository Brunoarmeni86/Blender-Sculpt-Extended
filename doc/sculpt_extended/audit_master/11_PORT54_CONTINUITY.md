# 11 — Port54 continuity (2026-12-22)
Documentation only; approved scope freeze in PERF54_MEMORY_M04.md limits implementation to M05 until M05-FINAL and explicit review. No port implementation authorized here.
## Verified refs
Live branch heads from commits API: audit/port54-00 e61d6c339600d6521d11f52f16836949c9072365; migration/blender-5.4-alpha e92c1207f4a3dfd49e1b397915401acff05e0923; migration/blender-5.4-alpha-release-baseline 03f1ea00dab3d4926d1477d8183491906418083f; experiment/perf54-memory-m04 c4b611c61cfd3c3661bd4536e6dca6c4db3c28ea. M05 C04 tested source 2a4b0c85b93e8a0087bcc0306bb5fe8e803074eb is a distinct pin, not assumed branch HEAD. BUILD10 86b6f5c8fc13375db8c7e46ddaa4bc770cd5e36d remains protected.
## Existing authoritative material
At audit/port54-00: PORT54_00_MIGRATION_AUDIT_20261212.md, PORT54_COMPLETE_PRESERVATION_CONTRACT_20261212.md, PORT54_03_NATIVE_INTERFACES_20261212.md, PORT54_04_S06_NATIVE_PILOT_20261212.md, PORT54_DELTA01_BUILD10_HANDOFF_20261219.md. At experiment/perf54-memory-m04: PORT54_ENGINEERING_REGISTER.md, PRODUCTION01_PORT54_HANDOFF.md, PORT54_AUDIT01_DONOR_DELTA.md. At tested C04 pin: PERF54_MEMORY_M04.md. All paths relative to doc/sculpt_extended. DELTA01 and engineering register read directly.
Historical donor 361abc4c6c830cef81088fc4953ddbbe53566430, historical upstream 5.2.3 e13b728c6880d3084d9d57c30031ed5df8b39dee and target cb2693cfa64ec17e028002694d11d864c3442bce from DELTA01; ancestry not independently verified here. Historical compare 1043 ahead/0 behind capped at 300 files. Obtain full local git diff --name-status --find-renames and --stat, git log --no-merges and merge-base before port decisions. Do not equate branch labels with upstream provenance.
## M05 boundary
C02 36 tests, C03 39 tests, C04 47 tests plus scale benchmark passed per source register and 10B logs. C04A legacy fixture lane deferred, HIGH AB incomplete; C04B–E incomplete. Private readers not live master or Depsgraph integration. Resolve generation, descriptor lifetime, writer exclusion, pointer provenance and recoverable teardown. No production sharing, M06–M12 or further port implementation before explicit review.
## Preservation
Reuse 08J and engineering register dependency order: DNA/identity/lifetime, storage and serialization, evaluator, transactions/Undo, CCG/PBVH, channels, CORE PERF, animation/Draw Transport/remesh. Physical/deformation brushes excluded initially. Each delta gets PORT / REPLACE_WITH_EQUIVALENCE / RESEARCH_ISOLATED / SUPERSEDED_WITH_PROOF / BLOCKED / OUT_OF_SCOPE and exact evidence. No silent loss or duplicate upstream mechanism.


## ARCHIVE01-FINAL-A21 — post-TITAN port continuity (2027-01-01)
Documentation only. Preserve historical migration pins above; branch existence checked again, current head and upstream ancestry not re-certified. TITAN source 57164299d0893e30e6023f3180c2da5081a09178 is a separate release pin, not automatically the port donor. BUILD10 tested pin remains protected. Select donor explicitly after comparing BUILD10, TITAN and experimental candidates.

### Port decision ledger
Use [BSE_OPTIMIZATION_MATRIX.json](BSE_OPTIMIZATION_MATRIX.json), [BSE_BENCHMARK_CATALOG.json](BSE_BENCHMARK_CATALOG.json), [BSE_REGRESSION_CATALOG.json](BSE_REGRESSION_CATALOG.json), and [BSE_DEPENDENCY_MANIFEST.json](BSE_DEPENDENCY_MANIFEST.json). For each optimization record donor commit, target upstream commit, changed files/functions, ownership and persistence contract, upstream equivalent if any, decision, test evidence and rollback. Unknown inclusion in TITAN or target remains unknown. Preserve default-off experimental paths and negative results; do not promote them by copying.

### Ordered migration gates
P0: verify upstream source provenance, merge base, complete uncapped local tree diff and license/asset rights.
P1: establish clean upstream build and stock reference; record dependency/SDK changes.
P2: migrate DNA/RNA, identity, lifetime, sparse storage and serialization; check file compatibility and MemFile.
P3: migrate evaluator, depsgraph, regional writer/commit/journal and Undo/Redo; require independent authority and rollback checks.
P4: migrate subdivision CCG/PBVH, viewport/object mode and channels; compare native geometry and performance on matched fixtures.
P5: migrate structural operations, shape keys, animation, Draw Transport and remesh; check cancellation and save/reopen.
P6: reconcile TITAN baking, FUSION, FIX16/FIX17, UDIM, Polypaint and asynchronous UI; separate numerical parity, coverage, performance and cancellation. Do not assume historical FUSION failures remain current.
P7: verify CUDA/OptiX/HIP/HIPRT individually on appropriate hardware; build flags are not runtime qualification.
P8: cumulative regression, packaging, independent restore and explicit release approval.

Physical/deformation brushes remain outside initial scope. M05-FINAL and the explicit scope freeze remain in force unless user authorizes a new plan. No port implementation, build, merge or workflow dispatch performed by A21.
