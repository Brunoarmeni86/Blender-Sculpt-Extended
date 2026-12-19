param(
    [string]$Root = "C:\BlenderDev\R08_GLOBAL_FRAME_V01",
    [string]$Fixture = "C:\BlenderDev\test2.blend"
)
$ErrorActionPreference = "Stop"
$A = "$Root\install_UNDO_META01_BUILD08_20261218_183818\blender.exe"
$B = "$Root\install_ABS01_REVIEW01_20261219_014544\blender.exe"
$hashA = "03C6BC185E2032199069F374FD94E81BF0E5CD15D3738455068AFE5C9CA7AB4F"
$hashB = "CD960CFDD216D1CAA72CA75B86A5B1E858B0DE1534023B55C78D7F4F40717DA1"
if ((Get-FileHash $A).Hash -ne $hashA -or (Get-FileHash $B).Hash -ne $hashB) {
    throw "Frozen binary identity mismatch"
}
$fixtureHash = (Get-FileHash $Fixture).Hash
$out = "$Root\REPORT_ABS01_REG01A_$(Get-Date -Format yyyyMMdd_HHmmss)"
if ((Get-PSDrive C).Free -lt 8GB) { throw "Insufficient disk space" }
New-Item -ItemType Directory $out | Out-Null
$saved = @{}
Get-ChildItem Env: | Where-Object Name -Match '^(BLENDER_|BSE_|T1539_)' | ForEach-Object {
    $saved[$_.Name] = $_.Value
    Remove-Item "Env:$($_.Name)"
}
try {
    $env:BSE_INPUT_BLEND = $Fixture
    $env:BLENDER_MULTIRES_SURFACE_AUDIT03 = "1"
    $env:BLENDER_LAYER_RESP_TRACE = "1"
    $env:BSE_RESTORE_EDITS = "100"
    foreach ($level in 2..5) {
        foreach ($profile in @("A","B","C")) {
            $dir = "$out\L${level}_$profile"
            New-Item -ItemType Directory $dir | Out-Null
            $env:BSE_TEST_REPORT = $dir
            $env:BSE_TARGET_LEVEL = "$level"
            $env:BSE_ABS_PROFILE = $profile
            $env:BLENDER_SCULPT_WEIGHT_ABSOLUTE_V01 = if ($profile -eq "C") {"1"} else {"0"}
            $exe = if ($profile -eq "A") {$A} else {$B}
            Write-Host "REG01-A L$level $profile"
            $previous = $ErrorActionPreference
            try {
                $ErrorActionPreference = "Continue"
                & $exe --background --factory-startup --disable-autoexec --python-exit-code 17 --python "$PSScriptRoot\abs01_regression_run.py" *> "$dir\blender.log"
                $code = $LASTEXITCODE
            } finally { $ErrorActionPreference = $previous }
            if ($code -ne 0) { throw "Capture failed: $dir ($code)" }
            $s = Get-Content "$dir\summary.json" -Raw | ConvertFrom-Json
            if ($s.status -ne "CAPTURED_NOT_CERTIFIED") { throw "Invalid capture: $dir" }
        }
    }
    if ((Get-FileHash $Fixture).Hash -ne $fixtureHash -or (Get-FileHash $A).Hash -ne $hashA -or (Get-FileHash $B).Hash -ne $hashB) {
        throw "Frozen input changed"
    }
    & python -B "$PSScriptRoot\abs01_regression_compare.py" $out
    if ($LASTEXITCODE -ne 0) { throw "Comparison failed: $out" }
    Write-Host "REG01-A SURFACE BITWISE PASS: $out"
} finally {
    Get-ChildItem Env: | Where-Object Name -Match '^(BLENDER_|BSE_|T1539_)' | ForEach-Object { Remove-Item "Env:$($_.Name)" }
    foreach ($name in $saved.Keys) { Set-Item "Env:$name" $saved[$name] }
    Write-Host "Report: $out"
}
