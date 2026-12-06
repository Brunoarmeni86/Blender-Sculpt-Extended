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
if ((git branch --show-current).Trim() -ne $Branch) { throw 'Check intended branch manually' }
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
