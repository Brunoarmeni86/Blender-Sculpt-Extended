# PERF01/PERF02 first cumulative native checkpoint. No destructive Git commands.
param(
    [string]$Source = 'C:\BlenderDev\blender-t15-20261202_215757',
    [string]$Build = 'C:\BlenderDev\build-t15-20261202_215951',
    [string]$OldExe = 'C:\BlenderDev\install-audit17-a1017-20261206_091329_412\blender.exe',
    [string]$Root = 'C:\BlenderDev',
    [string]$Python = 'python',
    [switch]$SkipBaseline
)
$ErrorActionPreference = 'Stop'
$Branch = 'audit/t1539-recovery-screening'
$Minimum = '81f9901d53a7a690a2a8cb8400553245162a5dab'
$Source = (Resolve-Path -LiteralPath $Source).Path
$Build = (Resolve-Path -LiteralPath $Build).Path
$ScriptSource = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if ($ScriptSource -ne $Source) { throw 'Launcher must belong to selected source checkout' }
# Historical native builds use a pinned detached HEAD. Accept it only
# when the source is exactly the fetched development branch tip.
# Empty native output is valid for detached HEAD. Join an array rather
# than invoking a method on a potentially null pipeline result.
$BranchLines = @(& git -C $Source branch --show-current)
if ($LASTEXITCODE -ne 0) { throw 'Cannot identify checkout branch' }
$CurrentBranch = $BranchLines -join ''
if ($CurrentBranch -and $CurrentBranch -ne $Branch) {
    throw 'Wrong branch; inspect checkout without discarding local work'
}
$Dirty = @(& git -C $Source status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $Dirty.Count) {
    throw 'Cannot verify clean tracked source; preserve and inspect'
}
$HeadLines = @(& git -C $Source rev-parse --verify HEAD)
if ($LASTEXITCODE -ne 0) { throw 'Cannot identify source HEAD' }
$Commit = $HeadLines -join ''
if ($Commit -notmatch '^[0-9a-f]{40}$') { throw 'Invalid source HEAD' }
$RemoteLines = @(& git -C $Source rev-parse --verify "refs/remotes/origin/$Branch")
if ($LASTEXITCODE -ne 0) { throw 'Cannot identify fetched development branch' }
$RemoteTip = $RemoteLines -join ''
if ($Commit -ne $RemoteTip) {
    throw 'HEAD does not match fetched development branch; inspect or fast-forward first'
}
$CheckoutMode = if ($CurrentBranch) { $CurrentBranch } else { 'detached HEAD' }
Write-Host "SOURCE: $Commit ($CheckoutMode)"
& git -C $Source merge-base --is-ancestor $Minimum $Commit
if ($LASTEXITCODE -ne 0) { throw 'Required checkpoint missing; update checkout first' }
& $Python -B -c "import numpy; print(numpy.__version__)"
if ($LASTEXITCODE -ne 0) { throw 'Host Python with numpy is required' }
if (!$SkipBaseline -and !(Test-Path -LiteralPath $OldExe -PathType Leaf)) {
    throw 'Previous verified executable missing; locate it or use -SkipBaseline explicitly'
}
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss_fff'
$Campaign = Join-Path $Root "PERF02_NATIVE_$stamp"
$Install = Join-Path $Root "install-perf02-$stamp"
New-Item -ItemType Directory -Path $Campaign -ErrorAction Stop | Out-Null
$Pilot = Join-Path $PSScriptRoot 'run_perf01_layer_pilot.py'
$State = [ordered]@{
    source_head=$Commit; checkout_mode=$CheckoutMode; source=$Source; build=$Build; install=$Install
    prior_executable=$OldExe; prior_binary_commit='3f4cf98dc0c1e8038631dc095c6d4b4d33051592'
    status='started'; baseline_exit=$null; layer_exit=$null; base_sparse_exit=$null
}
function Save-State {
    $State | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $Campaign 'checkpoint.json') -Encoding UTF8
}
function Confirm-Source {
    $NowLines = @(& git -C $Source rev-parse --verify HEAD)
    if ($LASTEXITCODE -ne 0 -or ($NowLines -join '') -ne $Commit) {
        throw 'Source HEAD changed or cannot be verified'
    }
    $DirtyNow = @(& git -C $Source status --porcelain --untracked-files=no)
    if ($LASTEXITCODE -ne 0 -or $DirtyNow.Count) {
        throw 'Source changed during checkpoint or cannot be verified'
    }
}
Save-State
try {
    if (!$SkipBaseline) {
        & $Python -B $Pilot --blender $OldExe --binary-commit $State.prior_binary_commit --root (Join-Path $Campaign 'BASELINE') --level 4 --grid 17 --repeats 11 --reconstruction
        $State.baseline_exit = $LASTEXITCODE
        Save-State
        Write-Host "Baseline exit: $($State.baseline_exit); retain evidence even if incomplete."
    }
    Confirm-Source
    & (Join-Path $PSScriptRoot 'build_and_run_t12_candidate.ps1') -Root $Campaign -BuildDirectory $Build -InstallDirectory $Install -BuildOnly -SkipWintab
    $Exe = Join-Path $Install 'blender.exe'
    if (!(Test-Path -LiteralPath $Exe -PathType Leaf)) { throw 'Native install missing' }
    $State.executable = $Exe
    $State.binary_sha256 = (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash
    $State.status = 'installed'
    Save-State
    Confirm-Source
    & $Python -B $Pilot --blender $Exe --binary-commit $Commit --root (Join-Path $Campaign 'LAYERS') --level 4 --grid 17 --repeats 11 --candidate-ab --reconstruction
    $State.layer_exit = $LASTEXITCODE
    Save-State
    Confirm-Source
    & $Python -B $Pilot --blender $Exe --binary-commit $Commit --root (Join-Path $Campaign 'BASE_SPARSE') --level 4 --grid 17 --base-sparse
    $State.base_sparse_exit = $LASTEXITCODE
    $State.status = 'diagnostics_complete_review_required'
    if ((!$SkipBaseline -and $State.baseline_exit -ne 0) -or
        $State.layer_exit -ne 0 -or $State.base_sparse_exit -ne 0) {
        $State.status = 'diagnostics_incomplete_or_failed'
    }
} catch {
    $State.status = 'failed'
    $State.error = $_.ToString()
    throw
} finally {
    Save-State
    Write-Host "INSTALLAZIONE: $Install"
    Write-Host "RISULTATI: $Campaign"
    Write-Host "STATO: $($State.status)"
}
# Even exit 0 does not certify performance, numeric parity or writer closure.
if ($State.status -ne 'diagnostics_complete_review_required') { exit 2 }
