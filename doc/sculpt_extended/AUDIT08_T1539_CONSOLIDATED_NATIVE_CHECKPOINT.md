# AUDIT08 — Consolidated cache ownership and native admission checkpoint

Source fc9d9c7cfc1e5ecb20a92b40977e7786f351bce8. The mandate base 78484c0daec2b8ddc9524bf9502ba58accc9c047 is 13 commits ahead of the installed baseline fcefe6e9248b022fb34de28e0f41e7858dc1e0f0. Verified on disk: baseline executable SHA256 D81646A117E8017E41168F302D54D150A7867ACFDA8961F76D4AAE97ECFFA5FC and L7 fixture SHA256 7DB6B2DF0198F418BB0568BCE3272B220859A28D569F585A6939D21AA3886FD4. Existing baseline manifest is PASS_SELECTED_DIAGNOSTICS for the previous pair/recovery campaign only. Verified existing VS2022 build cache source directory and WITH_OPENSUBDIV=ON. Local Git direct network is unavailable here; GitHub writes and CI use the connector. Native compile was not run in this session. The execution sandbox could read local Git HEAD and CMake but not obtain working tree status. The PC block verifies tracked cleanliness before switching.

## Findings and changes

The optional purge uses the checked path. It preserves derived caches on refusal, but it does not roll back persistent writes already made by lower-level publishers. Existing mandatory teardown is still deliberately separate. COW synchronization checks vertex/face/corner counts, ordered face offsets and corner indices before legacy base/mask publication. Layer copy skips a self-alias and uses the paired modifier. The coarse topology check has linear cost on the legacy route and is not a storage-generation check.

| Audit area | Change and current limit |
|---|---|
| 06F–H | Reviewed encode/final flush, staged predecessor flags, deferred redo retirement and editor limit ordering. AUDIT08 runs the native factory-scene late refusal and history-limit fixture, plus the existing Multires undofault. Companion, grouped/initialized pushes, disk Undo and Main/override rollback remain open. |
| 06I / R3 | AUDIT08 runs the pinned fresh evaluator after detached replay. Current template checks exact fresh geometry/mask path within existing fixture constraints. New-session hidden/PP/Face Sets proof remains open. |
| 06J / 07A | CCG construction consumes Subdiv on entry, including unsupported OpenSubdiv builds and failure before CCG allocation. The Mesh wrapper transfers once. Paint test tears down CCG before its borrowed cage. Opt-in BLENDER_T1539_CCG_BUILD_FAULT=early/late exercises return before evaluator initialization and after CCG creation but before Mesh publication. |
| 07B–D | Reviewed evaluated MeshRuntime ownership, private L0 cage ownership, witness and before-eval order. Optional purge refuses while original SculptSession has a CCG binding or active operation. It does not dereference the witness or wait. Mandatory evaluation/free still requires a genuine admission/defer protocol. |
| 07E | Editor Remove/Clear checks all matching shared-mesh Multires owners for recovery or live SculptSession bindings. It refuses even a potentially clean bound view because the raw CCG pointer does not prove lifetime. No selection-wide atomicity or reservation. |
| 07F | Split publication result from cache destruction. The optional checked purge preserves derived caches on refusal; legacy void evaluation/teardown still discards after an attempted publish. Layer path requires matching live CCG and modifier identity and avoids evaluated-layer self-copy. Native base/mask synchronization verifies matching original/COW counts, ordered corner vertices and face offsets before persistent writes. This is layout compatibility, not rollback or generation proof. |
| 07G | Reviewed native external descriptor refresh and shadow non-rebind. Modifier membership and the ordered layout guard prevent selected mismatches. Remaining writers can replace storage at the same address; authoritative owner/layout/storage generations and worker synchronization are still open. |

Local tracked-source census covered derived-cache and direct Subdiv-to-CCG callers at the installed source pin. Compared the 13 remote commits and inspected the changed boundaries. Derived-cache callers include BKE object free/update, mesh evaluation, COW runtime backup, geometry conversion, modifier editing, mode exit, render and non-mesh evaluators. Mandatory vs recoverable lifetime is not proven across the full native call graph. Direct CCG paths include native publication oracle, detail-symmetry helpers, layer evaluation, bake, paint test and the detached evaluator. Void depsgraph callbacks still cannot refuse and leave the evaluated ID half-built. No automatic R4, no E3, independent global baseline retained.

## Automated native suite

Audit08 builds once into a fresh timestamped install. It runs the lifetime-instrumented D4 pair, Native/Sparse coverage, Shadow, publication fault/rollback, save/reopen, save/undo refusal, fatal/control replay, R3 and the standalone native MemFile UI fixture. Success requires AUDIT08_AUTOMATED_DIAGNOSTICS_PASS, the independent AUDIT04 PASS_SELECTED_DIAGNOSTICS, MEMFILE_LATE and RECOVERY_EVALUATOR completed, and production_authority=false. Positive D4 CSV accepts no unexpected PBVH_CCG_BINDING_MISMATCH, EVICT_DURING_BATCH or CACHE_PUBLICATION_REFUSED. The apply/replay controls exercise selected routes only. Keep the report and RAW directories.

```powershell
$ErrorActionPreference = 'Stop'
$root = 'C:\BlenderDev'
$src = Join-Path $root 'blender-t15-20261202_215757'
$build = Join-Path $root 'build-t15-20261202_215951'
$commit = 'fc9d9c7cfc1e5ecb20a92b40977e7786f351bce8'
$baseline = Join-Path $root 'install-t153-audit04-20261204_122958\blender.exe'
$baselineHash = 'D81646A117E8017E41168F302D54D150A7867ACFDA8961F76D4AAE97ECFFA5FC'

if ((Get-FileHash -LiteralPath $baseline -Algorithm SHA256).Hash -ne $baselineHash) {
    throw 'Validated baseline binary does not match the recorded hash'
}
$tracked = @(git -C $src status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $tracked.Count) { throw 'Checkout unavailable or tracked changes present' }

git -C $src fetch origin refs/heads/audit/t1539-recovery-screening
if ($LASTEXITCODE -ne 0) { throw 'Fetch failed' }

git -C $src switch --detach $commit
if ($LASTEXITCODE -ne 0) { throw 'Switch to AUDIT08 failed' }

$launcher = Join-Path $src 'doc\sculpt_extended\tests\run_t153_audit04.ps1'
& $launcher -Root $root -SourceDirectory $src -BuildDirectory $build -ExpectedCommit $commit -Audit08

if ((Get-FileHash -LiteralPath $baseline -Algorithm SHA256).Hash -ne $baselineHash) {
    throw 'Validated baseline binary changed'
}
```

## Remaining native matrix on the same installed binary

Run each on disposable copies and retain pre/post identities, exact geometry and protection snapshots, dirty/journal state, master bytes, history, timings and peak working set. Missing activation or evidence is incomplete. Keep negative runs separate from the positive pair.

| Fixture | Required evidence |
|---|---|
| Early and late descriptor faults | Launch independent UI processes with BLENDER_T1539_CCG_BUILD_FAULT=early or late and a visible L0 layer. Trigger a Multires CCG build, require its matching stderr fault marker and modifier fallback, no CCG publication, then a fresh clean process on the same fixture and successful reconstruction. Use guarded allocator or sanitizer for leak/double-free proof. |
| Shared mesh and optional eviction | Keep one original object's Multires view bound, attempt editor removal/clear from a sharing owner, verify refusal before any modifier/storage destruction. Repeat after exiting Sculpt and verify normal removal. For direct optional-purge failure, instrument BKE_object_try_free_derived_caches in a debug harness and prove both refusal and retained view/cache. |
| Mode/level, Layer Delete, weight and Shape Key | Use visible L0 and HR layer fixtures; exercise Object/Sculpt and level changes, then regional Delete/weight/Shape Key routes per AUDIT05L. Check CCG/PBVH binding and cache lifecycle, Undo/Redo and save/reopen. |
| External data and storage | Use native external displacement and mask fixtures plus separately borrowed shadow CTRL. Compare descriptor ownership and full bytes before/after reload and across Undo/save. Address reuse alone is not generation proof. |
| R3 channels and L8 | A new nontrivial masked/hidden/PP/Face Sets fixture and new SculptSession are required to certify these channels. For stress use L8 with a bounded coarse grid count and one dense CCG at a time; measure memory and latency. Current R3 driver is pinned to L7. L8 requires its own fixture. |

No broad native acceptance until the remaining fixtures are completed. Grouped/initialized Undo, no-OpenSubdiv full build, worker races, mandatory cache eviction on publication refusal, complete cross-domain rollback and persistent resource generations remain open.

## CI

[Actions 47346808553](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/47346808553) completed successfully on the pinned source. Standalone ASan/UBSan, ownership/lifetime/admission source contracts, Python validators, PowerShell syntax and writer census passed. Previous runs caught two stale source contracts after splitting the wrappers and changing the publication signature. Both were corrected. The PC command block parsed locally and positive/negative MemFile marker smoke checks passed in PowerShell. CI does not compile Blender or exercise the native lifetime paths.
