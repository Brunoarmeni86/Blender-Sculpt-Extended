# AUDIT17 — Second build report: stale source pin
Date: 2026-12-05

## Evidence
Archive: T12_Build_20261205_194024_858.rar
SHA-256: 4943ad5e22fd2edd56a63d980025d298f58f3d9953657827bc1fc626756de88f
Read build.json, build.log, configure.log and stderr files from the supplied archive.

- Source HEAD recorded by build.json: b35763dce193753707451ab7fb275e4a2a30df90 (CONSOLIDATE04, before FIX01).
- Source: C:\BlenderDev\blender-t15-20261202_215757
- Incremental build: C:\BlenderDev\build-t15-20261202_215951
- Requested installation: C:\BlenderDev\install-t153-audit11-20261205_194024_561
- Status failed, native build or INSTALL exit 1. Configure succeeded. No installed executable validation or native test evidence.
- build.log: sculpt_undo.cc(2913,22), C2039, fill_indices is not a member of blender::Array<bool,4,blender::GuardedAllocator>. Same explicit error as the previous report; no second explicit compiler/linker error identified in the supplied log. Not proof other errors are absent.
- FIX01 is already published at 71127259e436849bca6ae32fbfa028bef51bdbbf. Its source contains modified_grids.as_mutable_span().fill_indices(stage.grids.as_span(), true); source-contract CI 47549136774 PASS. The second report did not compile FIX01. The cause of the stale checkout itself is not established.
- configure.log: OptiX include directory missing (minimum 8.0.0), WITH_CYCLES_DEVICE_OPTIX disabled. Not the cause of C2039; separate configuration issue, not a sculpt blocker.
- configure.log: Ceres 2.3.0, absl 20250814 and Eigen 5.0.1 are resolved from C:/BlenderDev/blender/lib/windows_x64. This is a concrete live build dependency; protect it and its parent from the disk cleanup audit. Do not classify the parent clone as removable without dependency migration and separate validation.

## Native continuation
Keep the same incremental build directory and known-good installation. Before invoking the launcher, ensure clean tracked source, fetch audit/t1539-recovery-screening, checkout --detach --no-overwrite-ignore 71127259e436849bca6ae32fbfa028bef51bdbbf, verify rev-parse HEAD equals the full expected SHA and inspect the corrected call in sculpt_undo.cc. Pass that exact SHA as -ExpectedCommit to doc/sculpt_extended/tests/run_t1539_audit11_full.ps1. Do not rerun an old command pinned to b35763d. Documentation-only commits after FIX01 need not be checked out for this build. No clean rebuild, new speculative code changes, deletion or SDK changes are warranted by this report. Native compilation and linking remain unverified. If build fails after the verified source update, return the new build.json, build.log and build.stderr.log; otherwise return the full native campaign evidence.

## Cleanup policy update
The cleanup retention policy and deep-audit mandate explicitly protect the shared windows_x64 dependency and its parent paths. This update changes documentation only; no local disk operation, C++ change, native test or performance claim.
