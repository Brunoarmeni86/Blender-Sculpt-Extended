param(
    [string]$Root = 'C:\BlenderDev',
    [string]$BuildDirectory = 'C:\BlenderDev\build-t15-20261202_215951',
    [switch]$NativeAxisShadow,
    [switch]$NativeSeamShadow,
    [switch]$RequireBoundResiduals,
    [switch]$ResidualIO,
    [switch]$ResidualIOOnly,
    [string]$Campaign = 'C:\BlenderDev\STABLE01_RC2_NATIVE_20261208_132055_017\stable01-rc2-shadow\PERF06_F20_NATIVE_20261208_132056'
)

$ErrorActionPreference = 'Stop'
if ($RequireBoundResiduals -and (!$NativeSeamShadow -or $ResidualIOOnly)) {
    throw 'RequireBoundResiduals needs NativeSeamShadow and cannot be combined with ResidualIOOnly'
}
$PSNativeCommandUseErrorActionPreference = $false
$source = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$probeCommit = 'e735ccc48af26f0b51ad4643cc05d8f6265f6211'
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss_fff'
$output = Join-Path $Root "RC2_FLOAT_$stamp"
$install = Join-Path $Root "install-rc2-float-$stamp"

$changes = @(git --no-optional-locks -C $source status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $changes.Count) { throw 'Require a clean tracked checkout' }
$commit = git -C $source rev-parse HEAD
if ($LASTEXITCODE -ne 0 -or $commit -notmatch '^[0-9a-f]{40}$') { throw 'Cannot identify source HEAD' }
git -C $source merge-base --is-ancestor $probeCommit $commit
if ($LASTEXITCODE -ne 0) { throw 'The checked-out commit must contain the reviewed float probe' }
$Campaign = (Resolve-Path -LiteralPath $Campaign -ErrorAction Stop).Path
if (!(Test-Path -LiteralPath (Join-Path $Campaign 'campaign.json') -PathType Leaf)) {
    throw 'The original RC2 shadow campaign is missing campaign.json'
}

New-Item -ItemType Directory -Path $output | Out-Null
& (Join-Path $PSScriptRoot 'build_and_run_t12_candidate.ps1') -BuildDirectory $BuildDirectory `
    -InstallDirectory $install -Root $output -BuildOnly -SkipWintab

$exe = Join-Path $install 'blender.exe'
$python = Join-Path $install '5.2\python\bin\python.exe'
$native = Join-Path $output 'native'
$replayOptions = @()
if ($NativeAxisShadow) { $replayOptions += '--native-axis-shadow' }
if ($NativeSeamShadow) { $replayOptions += '--native-seam-shadow' }
if ($RequireBoundResiduals) { $replayOptions += '--require-bound-residuals' }
if ($ResidualIO) { $replayOptions += '--residual-io' }
if ($ResidualIOOnly) { $replayOptions += '--residual-io-only' }
& $python (Join-Path $PSScriptRoot 'rc2_float_replay.py') --blender $exe --source $source `
    --commit $commit --campaign $Campaign --root $native @replayOptions
$rc = $LASTEXITCODE
Write-Host "REPORTS $output"
if ($rc -ne 0) { throw "RC2 campaign needs review. Exit $rc" }
