param(
    [string]$Root = 'C:\BlenderDev',
    [string]$BuildDirectory = 'C:\BlenderDev\build-t15-20261202_215951',
    [switch]$NativeAxisShadow,
    [switch]$NativeSeamShadow,
    [switch]$FP32LowShadow,
    [switch]$RequireBoundResiduals,
    [switch]$ResidualIO,
    [switch]$ResidualIOOnly,
    [string]$ExistingInstallDirectory = '',
    [string]$ExpectedCommit = '',
    [string]$Campaign = 'C:\BlenderDev\STABLE01_RC2_NATIVE_20261208_132055_017\stable01-rc2-shadow\PERF06_F20_NATIVE_20261208_132056'
)

$ErrorActionPreference = 'Stop'
if ($FP32LowShadow -and (!$NativeSeamShadow -or $ResidualIOOnly)) {
    throw 'FP32LowShadow needs NativeSeamShadow and cannot be combined with ResidualIOOnly'
}
if ($RequireBoundResiduals -and (!$NativeSeamShadow -or $ResidualIOOnly)) {
    throw 'RequireBoundResiduals needs NativeSeamShadow and cannot be combined with ResidualIOOnly'
}
$PSNativeCommandUseErrorActionPreference = $false
. (Join-Path $PSScriptRoot 't12_native_process.ps1')
$source = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$probeCommit = 'e735ccc48af26f0b51ad4643cc05d8f6265f6211'
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss_fff'
$output = Join-Path $Root "RC2_FLOAT_$stamp"
$install = Join-Path $Root "install-rc2-float-$stamp"

$changes = @(git --no-optional-locks -C $source status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $changes.Count) { throw 'Require a clean tracked checkout' }
$commit = git -C $source rev-parse HEAD
if ($LASTEXITCODE -ne 0 -or $commit -notmatch '^[0-9a-f]{40}$') { throw 'Cannot identify source HEAD' }
if ($ExpectedCommit -and ($ExpectedCommit -notmatch '^[0-9a-f]{40}$' -or $commit -ne $ExpectedCommit)) {
    throw "Source HEAD $commit does not match expected commit $ExpectedCommit"
}
git -C $source merge-base --is-ancestor $probeCommit $commit
if ($LASTEXITCODE -ne 0) { throw 'The checked-out commit must contain the reviewed float probe' }
$Campaign = (Resolve-Path -LiteralPath $Campaign -ErrorAction Stop).Path
if (!(Test-Path -LiteralPath (Join-Path $Campaign 'campaign.json') -PathType Leaf)) {
    throw 'The original RC2 shadow campaign is missing campaign.json'
}

New-Item -ItemType Directory -Path $output | Out-Null
$manifest = [ordered]@{
    source_head=$commit; source=$source; build=$BuildDirectory; campaign=$Campaign
    install=$install; reused_install=[bool]$ExistingInstallDirectory
    strict=[bool]$RequireBoundResiduals; residual_io=[bool]$ResidualIO
    residual_io_only=[bool]$ResidualIOOnly; native_axis=[bool]$NativeAxisShadow; fp32_low_shadow=[bool]$FP32LowShadow
    native_seam=[bool]$NativeSeamShadow; status='started'; exit=$null; error=$null; binary_sha256=$null
}
function Save-RC2LaunchStatus {
    $manifest | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $output 'launch.json') -Encoding UTF8
}
Save-RC2LaunchStatus
try {
    if ($ExistingInstallDirectory) {
        $install = (Resolve-Path -LiteralPath $ExistingInstallDirectory).Path
        $manifest.install = $install
    } else {
        & (Join-Path $PSScriptRoot 'build_and_run_t12_candidate.ps1') -BuildDirectory $BuildDirectory `
            -InstallDirectory $install -Root $output -BuildOnly -SkipWintab
    }
    $exe = Join-Path $install 'blender.exe'
    $python = Join-Path $install '5.2\python\bin\python.exe'
    foreach ($file in @($exe,$python)) {
        if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Required installed executable missing: $file" }
    }
    $manifest.status = 'native_running'
    $manifest.binary_sha256 = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLowerInvariant()
    Save-RC2LaunchStatus
    $native = Join-Path $output 'native'
    $replayOptions = @()
    if ($NativeAxisShadow) { $replayOptions += '--native-axis-shadow' }
    if ($NativeSeamShadow) { $replayOptions += '--native-seam-shadow' }
    if ($FP32LowShadow) { $replayOptions += '--fp32-low-shadow' }
    if ($RequireBoundResiduals) { $replayOptions += '--require-bound-residuals' }
    if ($ResidualIO) { $replayOptions += '--residual-io' }
    if ($ResidualIOOnly) { $replayOptions += '--residual-io-only' }
    $arguments = '"{0}" --blender "{1}" --source "{2}" --commit {3} --campaign "{4}" --root "{5}" {6}' -f `
        (Join-Path $PSScriptRoot 'rc2_float_replay.py'),$exe,$source,$commit,$Campaign,$native,($replayOptions -join ' ')
    $rc = Invoke-T12NativeProcess -FilePath $python -ArgumentLine $arguments -LogBase (Join-Path $output 'replay') -Live
    $manifest.exit = $rc
    $now = git -C $source rev-parse HEAD
    if ($LASTEXITCODE -ne 0 -or $now -ne $commit) { throw 'Source HEAD changed during replay' }
    $changes = @(git --no-optional-locks -C $source status --porcelain --untracked-files=no)
    if ($LASTEXITCODE -ne 0 -or $changes.Count) { throw 'Tracked source changed during replay' }
    $shaNow = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($shaNow -ne $manifest.binary_sha256) { throw 'Installed binary changed during replay' }
    if ($rc -ne 0) { throw "RC2 campaign needs review. Exit $rc" }
    $manifest.status = if ($RequireBoundResiduals) { 'private_qualified' } elseif ($ResidualIOOnly) { 'io_pass' } else { 'diagnostic_complete' }
} catch {
    $manifest.status = 'failed'
    $manifest.error = $_.ToString()
    throw
} finally {
    Save-RC2LaunchStatus
    Write-Host "REPORTS $output"
    Write-Host "INSTALL $install"
}
