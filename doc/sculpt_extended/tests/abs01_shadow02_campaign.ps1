param(
    [Parameter(Mandatory=$true)][string]$Blender,
    [Parameter(Mandatory=$true)][string]$Fixture,
    [Parameter(Mandatory=$true)][string]$ReportRoot,
    [Parameter(Mandatory=$true)][string]$ExpectedSha256,
    [string]$Python = "python"
)
$ErrorActionPreference = "Stop"
$Blender = (Resolve-Path $Blender).Path
$Fixture = (Resolve-Path $Fixture).Path
$ReportRoot = [IO.Path]::GetFullPath($ReportRoot)
if (Test-Path $ReportRoot) { throw "Report directory already exists" }
$binaryHash = (Get-FileHash $Blender -Algorithm SHA256).Hash
$fixtureHash = (Get-FileHash $Fixture -Algorithm SHA256).Hash
if ($binaryHash -ne $ExpectedSha256) { throw "Binary SHA256 mismatch" }
$drive = [IO.DriveInfo]::new([IO.Path]::GetPathRoot($ReportRoot))
if ($drive.AvailableFreeSpace -lt 16GB) { throw "At least 16 GiB free required" }
New-Item -ItemType Directory -Path $ReportRoot | Out-Null
$saved = @{}
Get-ChildItem Env: | Where-Object Name -Match '^(BLENDER_|BSE_|T1539_)' | ForEach-Object { $saved[$_.Name] = $_.Value }
function Clear-TestEnv {
    Get-ChildItem Env: | Where-Object Name -Match '^(BLENDER_|BSE_|T1539_)' | ForEach-Object { Remove-Item ("Env:" + $_.Name) }
}
function Invoke-Logged($Program, [string[]]$Arguments, $Log) {
    $old = $ErrorActionPreference
    try {
        $ErrorActionPreference = "Continue"
        & $Program @Arguments 2>&1 | Out-File -FilePath $Log -Encoding utf8
        $code = $LASTEXITCODE
    } finally { $ErrorActionPreference = $old }
    if ($code -ne 0) { throw "Native exit $code : $Log" }
}
$completed = @()
$status = "FAIL"
try {
    Clear-TestEnv
    $env:BSE_SHADOW02_BINARY_SHA256 = $binaryHash
    $env:BSE_INPUT_BLEND = $Fixture
    $env:BLENDER_MULTIRES_SURFACE_AUDIT03 = "1"
    $env:BLENDER_LAYER_RESP_TRACE = "1"
    foreach ($level in 2..5) {
        foreach ($profile in @("A","B","C","D")) {
            $dir = Join-Path $ReportRoot "L$level\$profile"
            New-Item -ItemType Directory -Path $dir -Force | Out-Null
            $env:BSE_TEST_REPORT = $dir
            $env:BSE_TARGET_LEVEL = "$level"
            $env:BSE_ABS_PROFILE = $profile
            $shadow = if ($profile -in @("B","D")) { "1" } else { "0" }
            $env:BLENDER_SCULPT_WEIGHT_ABSOLUTE_V01 = $shadow
            $env:BLENDER_SCULPT_WEIGHT_ABSOLUTE_SHADOW01 = $shadow
            $env:BLENDER_SCULPT_STRENGTH_RECONSTRUCT_PERF04 = if ($profile -in @("A","B")) { "1" } else { "0" }
            Invoke-Logged $Blender @("--background","--factory-startup","--disable-autoexec","--python-exit-code","17","--python",(Join-Path $PSScriptRoot "abs01_shadow02_run.py")) (Join-Path $dir "run.log")
            $receipt = Get-Content (Join-Path $dir "summary.json") -Raw | ConvertFrom-Json
            if ($receipt.status -ne "CAPTURED_NOT_CERTIFIED" -or $receipt.checkpoints.Count -ne 8) { throw "Incomplete capture $dir" }
            $completed += "L$level/$profile"
        }
    }
    if ((Get-FileHash $Blender).Hash -ne $binaryHash -or (Get-FileHash $Fixture).Hash -ne $fixtureHash) { throw "Input changed" }
    Invoke-Logged $Python @((Join-Path $PSScriptRoot "abs01_shadow02_compare.py"),$ReportRoot) (Join-Path $ReportRoot "compare.log")
    $status = "COMPARED_NOT_CERTIFIED"
} finally {
    Clear-TestEnv
    foreach ($key in $saved.Keys) { [Environment]::SetEnvironmentVariable($key,$saved[$key],"Process") }
    @{status=$status; completed=$completed; binary_sha256=$binaryHash; fixture_sha256=$fixtureHash} | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $ReportRoot "campaign.json") -Encoding utf8
    $compact = $ReportRoot + "_COMPACT"
    New-Item -ItemType Directory -Path $compact | Out-Null
    Get-ChildItem $ReportRoot -Recurse -File | Where-Object Extension -In @(".json",".log") | ForEach-Object {
        $relative = $_.FullName.Substring($ReportRoot.Length).TrimStart('\')
        $dest = Join-Path $compact $relative
        New-Item -ItemType Directory -Path (Split-Path $dest) -Force | Out-Null
        Copy-Item $_.FullName $dest
    }
    Compress-Archive -Path (Join-Path $compact "*") -DestinationPath ($compact + ".zip")
}
