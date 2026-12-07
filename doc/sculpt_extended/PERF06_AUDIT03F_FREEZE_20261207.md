# PERF06 AUDIT03F — freeze and native release gate (2026-12-07)

Core checkpoint 24984b4b7d75b5c61b62ba5ca8e4bff082040882; Actions 47772959755 success (standalone, not Blender).
Do not merge XPERF or Physics; Polypaint head 7f7c30cd2203 is already an
ancestor. Freeze feature work pending native evidence. The following launcher
change adds a separate build-only stage and same-HEAD default-path smoke.
The smoke is not a blanket all-flags-OFF proof: the pilot strips inherited
experimental environment prefixes, explicitly disables the staged layer
route, but does not disable every default-enabled production path.

## Legacy source screening (not exhaustive)
- multires_sculpt_layers.cc compatible(): descriptor-level validation of
  base and layer allocations, finite strengths, level/count; sparse null
  layer pages are accepted. Missing native base page is refused; external
  displacement/loading behavior must be checked with real files. Do not
  remove the guard to get an old file to pass.
- Legacy zero-page compaction checks allocation extents. Do not claim
  performance parity: compatibility walks corner descriptors per layer.
- No new DNA changes in AUDIT03E/E2/E3; this does not certify historical
  schema handling, external storage, old Face Set domains or stock roundtrip.
- AUDIT03F intentionally makes no further runtime changes. A true legacy
  matrix requires actual fixtures; none supplied in this cycle.

## Single build, staged validation
Run from the existing checkout after fast-forward only (or stop if local
tracked changes exist). Verify latest CI, no active local build/campaign, correct
CMake source directory and enough disk/RAM; preserve previous installation.
The build helper validates embedded SHA and uses a fresh install directory.
PowerShell:

    Set-Location 'C:\BlenderDev\blender-t15-20261202_215757'
    git status --short
    git fetch origin audit/t1539-recovery-screening
    git merge --ff-only origin/audit/t1539-recovery-screening
    if ($LASTEXITCODE -ne 0) { throw 'Cannot fast-forward safely' }
    & '.\doc\sculpt_extended\tests\run_perf03_windows_matrix.ps1' -BuildOnly

Stop on local changes or failed build. Save printed executable path and full
binary source SHA. Then, without updating source, use same binary:

    & '.\doc\sculpt_extended\tests\run_perf03_windows_matrix.ps1' -ConservativeOnly -ExistingExe $Exe -BinaryCommit $Commit
    & '.\doc\sculpt_extended\tests\run_perf03_windows_matrix.ps1' -SubdivOnly -ExistingExe $Exe -BinaryCommit $Commit
    & '.\doc\sculpt_extended\tests\run_perf03_windows_matrix.ps1' -LayerRetryOnly -CanonicalReplay -Perf06Oracle -ExistingExe $Exe -BinaryCommit $Commit

Review reports between stages, stop on correctness failures. D01/D02/D03
independent diagnostic toggles in separate later runs, never infer authority
from a clean exit. No need to rebuild for different flags. A separate true
legacy all-default and A/B matrix is still needed on disposable copies of
actual older projects: L0/HR layers, dense and sparse payloads, independent
Mask/Color, point and quad Face Sets, external displacement (copy dependencies
too), non-unit strengths, protected regions, Undo/Redo, save/reopen, standard
Blender export on copies. Record file hash, source/binary hash, timings, peak
RAM and protected channel fingerprints. No original artist file overwritten.
No production admission or release certification until native acceptance.
