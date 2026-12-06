# PERF01/PERF02 — next native checkpoint
Branch: audit/t1539-recovery-screening. Implementation checkpoint: 84b920d98318b475e3629de0f473cb73b2db8cda.
Read AGENTS.md and PERFORMANCE_ROADMAP_20261206.md first. The objective remains region-proportional sculpt cost, not expanding audits. This is a proposed execution handoff, not evidence that these commands ran.

## Current evidence
- Previous source/standalone CI at 6d3d749b265e90cc279b4837619a82fc5fc2d70e: SUCCESS (47634270687).
- A2/B1 CI at 84b920d98318b475e3629de0f473cb73b2db8cda: run 47634939538, in progress when checked. Recheck before compiling.
- Last native binary: 3f4cf98dc0c1e8038631dc095c6d4b4d33051592; A10.17 L4 campaign. New A1/A2/B1 native build pending. Source/standalone tests do not compile Blender.
- Known previous paths: source C:\BlenderDev\blender-t15-20261202_215757; build C:\BlenderDev\build-t15-20261202_215951; executable C:\BlenderDev\install-audit17-a1017-20261206_091329_412\blender.exe. Verify existence, clean source and build-tree ownership locally. VS2022/v143 required; existing GPU configuration retained. Do not remove or overwrite prior install.

## 1. Update checkout safely and measure old baseline
PowerShell, using the existing source checkout only if already on the intended branch and clean. Stop on any local changes; never reset or clean user work. No new build required for baseline.

```powershell
$ErrorActionPreference = 'Stop'
$Source = 'C:\BlenderDev\blender-t15-20261202_215757'
$Build = 'C:\BlenderDev\build-t15-20261202_215951'
$OldExe = 'C:\BlenderDev\install-audit17-a1017-20261206_091329_412\blender.exe'
$Branch = 'audit/t1539-recovery-screening'
Set-Location $Source
$BranchLines = @(git branch --show-current)
if ($LASTEXITCODE -ne 0) { throw 'Cannot identify checkout' }
$CurrentBranch = $BranchLines -join ''
if ($CurrentBranch -and $CurrentBranch -ne $Branch) { throw 'Wrong branch; inspect checkout' }
if (@(git status --porcelain).Count) { throw 'Local changes present; preserve and inspect' }
git pull --ff-only origin $Branch
if ($LASTEXITCODE -ne 0) { throw 'Git update failed' }
$Commit = (git rev-parse HEAD).Trim()
git merge-base --is-ancestor 84b920d98318b475e3629de0f473cb73b2db8cda $Commit
if ($LASTEXITCODE -ne 0) { throw 'Required checkpoint missing' }
$Tests = Join-Path $Source 'doc\sculpt_extended\tests'
$Pilot = Join-Path $Tests 'run_perf01_layer_pilot.py'
$Root = Join-Path 'C:\BlenderDev' ('PERF_NATIVE_' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff'))
New-Item -ItemType Directory -Path $Root | Out-Null
if (!(Test-Path -LiteralPath $OldExe)) { throw 'Prior executable missing; locate verified baseline' }
python -c "import numpy; print(numpy.__version__)"
if ($LASTEXITCODE -ne 0) { throw 'Host Python requires numpy for reconstruction' }
python $Pilot --blender $OldExe --binary-commit 3f4cf98dc0c1e8038631dc095c6d4b4d33051592 --root (Join-Path $Root 'BASELINE') --level 4 --grid 17 --repeats 11 --reconstruction
$BaselineExit = $LASTEXITCODE
Write-Host "Baseline exit: $BaselineExit; reports: $Root"
```

Pilot creates a disposable factory file and compares real Draw, explicit commit and graph update. Review baseline result and raw evidence before continuing. Exit 2 means incomplete/unexercised/hard invariant failure; do not call it a performance pass. Diagnostic numeric drift still needs review even on exit 0. No GPU completion measurement.

## 2. New incremental build and candidate comparison
Run only after checking latest source CI and baseline. Same PowerShell session, same pinned clean checkout. Use a fresh install directory. No full Linux build.

```powershell
if ((git rev-parse HEAD).Trim() -ne $Commit) { throw 'Source changed' }
if (@(git status --porcelain).Count) { throw 'Source is not clean' }
$Install = Join-Path 'C:\BlenderDev' ('install-perf02-' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff'))
& (Join-Path $Tests 'build_and_run_t12_candidate.ps1') -Root $Root -BuildDirectory $Build -InstallDirectory $Install -BuildOnly -SkipWintab
$Exe = Join-Path $Install 'blender.exe'
if (!(Test-Path -LiteralPath $Exe)) { throw 'Native install missing' }
python $Pilot --blender $Exe --binary-commit $Commit --root (Join-Path $Root 'CANDIDATE') --level 4 --grid 17 --repeats 11 --candidate-ab --reconstruction
$CandidateExit = $LASTEXITCODE
Write-Host "Candidate exit: $CandidateExit; reports: $Root; install: $Install"
```

The runner compares GLOBAL, STAGED and REJECT, checks route exercise, reports numerical distances and captured channel parity after save/reopen, and separates minimally instrumented timings. REJECT is refusal before candidate stores with global fallback, not refusal of the whole operation. Retain all identity/results/native JSON, stdout/stderr, reconstruction.json and build logs. Keep raw MRGEO03 and disposable .blend locally until analysis confirms no further need. Do not publish binaries or artist assets to Git.

## 3. Development priority after evidence
- Check first native build for compilation/API issues and all native failures. Do not assume new candidate works.
- If STAGED is unexercised, inspect scope revocation, actual commit boundary, pending geometry and solver fallback reasons; never loosen authority just to hit fast path.
- PERF02-B1: finish actual mutable writer inventory and prewrite revocation for direct brushes, filters, cloth and evaluator/seam routes. Current three migrated paths are partial. Then B2 independent sparse arming with dense diagnostic oracle, followed by guarded C. No production activation until correctness and real performance evidence.
- Keep ordinary sculpt responsiveness, layer composition and memory/copy traffic primary. Shape Key A10 follow-up remains secondary; maintain previous correctness obligations.

## Current cumulative launcher (supersedes the manual execution sequence above)
B2 implementation checkpoint 0c439985c97d7602ae8c4e4ecc57860b38572365: CI 47636528253 SUCCESS. Prior A2/B1 CI also SUCCESS. New test preparation: 93692fefcd9ca100618dac02cd353b1f78b76402 corrects Polypaint master-level assertion (unpainted master level can be zero); 960eda43550131389e3fc986fb72c51ca5869196 and 91a4d821b17151a44fdcf464e9c85a0b3ed1c300 add native-base mode reusing Draw, T15.1 retained-view publication and independent sparse telemetry. Host parser test 81f9901d53a7a690a2a8cb8400553245162a5dab. Launcher c5682f9b47a133b134c1b9382ef7d48b903c6dc5: tests/run_perf02_windows_checkpoint.ps1. Run from a clean correct-branch checkout after fast-forward update and latest CI verification. It preserves the previous install, verifies the source identity, reuses the configured VS2022 build and creates a fresh install and PERF02_NATIVE timestamped campaign. Baseline failure is recorded, not silently discarded; subsequent candidate build and diagnostic cells remain useful for diagnosis. BASE_OFF/BASE_SPARSE are separate small L4 diagnostic checks, not clean timings and not coverage authority; the existing T15.1 operator must actually retain a clean CCG. No full Linux build; no native test executed here. Retain checkpoint.json, build logs, results.json, reconstruction.json and child logs. Keep MRGEO and disposable blends locally for comparison.

```powershell
$Source = 'C:\BlenderDev\blender-t15-20261202_215757'
$Branch = 'audit/t1539-recovery-screening'
Set-Location $Source
$BranchLines = @(git branch --show-current)
if ($LASTEXITCODE -ne 0) { throw 'Cannot identify checkout' }
$CurrentBranch = $BranchLines -join ''
if ($CurrentBranch -and $CurrentBranch -ne $Branch) { throw 'Wrong branch; inspect checkout' }
if (@(git status --porcelain --untracked-files=no).Count) { throw 'Tracked local changes; preserve them' }
git pull --ff-only origin $Branch
if ($LASTEXITCODE -ne 0) { throw 'Git update failed' }
& '.\doc\sculpt_extended\tests\run_perf02_windows_checkpoint.ps1'
```

## Detached checkout fix
The Windows checkout was observed to return no branch name while fast-forwarding cleanly from 3f4cf98dc0c to 799cc6f09a9. The original launcher called Trim() on null. Commit 6d2621cc177790958b2d2dcec56ed17f328d082e accepts a detached HEAD only when it exactly matches the fetched origin development branch, still checks tracked changes and minimum checkpoint, and pins source identity throughout the campaign. Do not switch branches or reset the worktree merely to fix this. CI at 799cc6f09a98596f3083aacd712b5bba05064b44 SUCCESS (47637563807); this script-only correction has not yet been executed on the Windows PC.

Second detached-checkout fix: 8ed1f26138b08e60eacc7ba6fdfa32c556ac3c0f replaces all launcher Trim() calls on Git output with explicit array capture and join, checks native exit status and validates the HEAD hash. Previous string-cast fix still failed on Windows PowerShell when Git returned no branch name. Source identity and clean tracked-worktree checks remain mandatory. No native build or benchmark has started in the reported attempt.
