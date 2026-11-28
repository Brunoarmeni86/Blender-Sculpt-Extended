# PP06 V6 native benchmark launcher. Requires the existing V4 Python replay and fixture.
param(
    [string]$Root = 'C:\BlenderDev',
    [string]$Exe = '',
    [string]$Replay = '',
    [string]$Fixture = '',
    [string]$PreR6Exe = ''
)
$ErrorActionPreference = 'Stop'
if (!$Exe) { $Exe = Join-Path $Root 'install-polypaint-pp06\blender.exe' }
if (!$Replay) { $Replay = Join-Path $Root 'test_polypaint_pp05_v4.py' }
if (!$Fixture) { $Fixture = Join-Path $Root 'PP05_HR_FIXTURE.blend' }
$required = @($Exe,$Replay,$Fixture)
if ($PreR6Exe) { $required += $PreR6Exe }
foreach ($p in $required) {
    if (!(Test-Path -LiteralPath $p -PathType Leaf)) { throw "Missing input: $p" }
}
$runRoot = Join-Path $Root ('PP06_V6_' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff'))
New-Item -ItemType Directory -Path $runRoot | Out-Null
$fixed = @(
    'BLENDER_SCULPT_POLYPAINT_V04',
    'BLENDER_SCULPT_POLYPAINT_BLUR_V01',
    'BLENDER_SCULPT_POLYPAINT_MULTI_ATTRIBUTE',
    'BLENDER_SCULPT_POLYPAINT_CPU',
    'BLENDER_PP_FACTOR_STREAM_V01',
    'BLENDER_PP_DIRECT_GRID_V01',
    'BLENDER_PP_DELTA_RUN_V01',
    'BLENDER_PP_FACTOR_CACHE_V01',
    'BLENDER_PP_INTERIOR_NEIGHBORS_V01'
)
$graph = @(
    'BLENDER_PP_DENSE_GRAPH_V01',
    'BLENDER_PP_PAGED_OWNER_V01',
    'BLENDER_PP_CONTIGUOUS_SOURCE_V01',
    'BLENDER_PP_REUSE_ADJACENCY_V01',
    'BLENDER_PP_GRAPH_SCRATCH_V01',
    'BLENDER_PP_GRAPH_DELTA_STREAM_V01',
    'BLENDER_PP_ADAPTIVE_OWNER_V01'
)
$envNames = $fixed + $graph + @('BLENDER_SCULPT_POLYPAINT_V04_DIAGNOSTICS','PP_OUT','PP_RUN')
$saved = @{}
foreach ($name in $envNames) { $saved[$name] = [Environment]::GetEnvironmentVariable($name,'Process') }
function Run-PP([string]$RunName,[string]$Binary,[string]$Mode) {
    foreach ($name in $graph) { [Environment]::SetEnvironmentVariable($name,'0','Process') }
    if ($Mode -eq 'ON' -or $Mode -eq 'PRE') {
        $count = if ($Mode -eq 'PRE') { 5 } else { $graph.Count }
        for ($i=0; $i -lt $count; $i++) {
            [Environment]::SetEnvironmentVariable($graph[$i],'1','Process')
        }
    }
    $dir = Join-Path $runRoot $RunName
    New-Item -ItemType Directory -Path $dir | Out-Null
    $env:PP_OUT = $dir
    $env:PP_RUN = $RunName
    $processArgs = @('--factory-startup', ('"' + $Fixture + '"'), '--python-exit-code','1','--python', ('"' + $Replay + '"'))
    Write-Host "Running $RunName ($Mode)"
    $p = Start-Process -FilePath $Binary -ArgumentList $processArgs -RedirectStandardOutput (Join-Path $dir 'stdout.log') -RedirectStandardError (Join-Path $dir 'stderr.log') -Wait -PassThru
    if ($p.ExitCode -ne 0) { throw "$RunName failed: exit $($p.ExitCode); see $dir" }
    $reports = @(Get-ChildItem -LiteralPath $dir -Filter '*.json' -File | ForEach-Object {
        try { $obj = Get-Content -LiteralPath $_.FullName -Raw | ConvertFrom-Json; if ($obj.status -eq 'COMPLETE') { $_.FullName } } catch {}
    })
    if ($reports.Count -ne 1) { throw "${RunName}: expected exactly one COMPLETE replay report; found $($reports.Count)" }
    Start-Sleep -Seconds 5
}
try {
    foreach ($name in $fixed) { [Environment]::SetEnvironmentVariable($name,'1','Process') }
    $env:BLENDER_SCULPT_POLYPAINT_V04_DIAGNOSTICS = '0'
    $meta = [ordered]@{
        fixture = (Get-FileHash -LiteralPath $Fixture -Algorithm SHA256).Hash
        replay = (Get-FileHash -LiteralPath $Replay -Algorithm SHA256).Hash
        current = (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash
        pre_r6 = if ($PreR6Exe) { (Get-FileHash -LiteralPath $PreR6Exe -Algorithm SHA256).Hash } else { $null }
        fixed_flags = $fixed
        graph_flags = $graph
        note = 'Current OFF is not a pre-R6 baseline. PRE uses the older five PP06 flags ON.'
    }
    $meta | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $runRoot 'manifest.json') -Encoding UTF8
    for ($i=1; $i -le 3; $i++) {
        if ($PreR6Exe -and $i -ne 2) { Run-PP "PRE_$i" $PreR6Exe 'PRE' }
        if ($i -eq 2) { Run-PP "ON_$i" $Exe 'ON'; Run-PP "OFF_$i" $Exe 'OFF' }
        else { Run-PP "OFF_$i" $Exe 'OFF'; Run-PP "ON_$i" $Exe 'ON' }
        if ($PreR6Exe -and $i -eq 2) { Run-PP "PRE_$i" $PreR6Exe 'PRE' }
    }
    Compress-Archive -Path (Join-Path $runRoot '*') -DestinationPath ($runRoot + '.zip')
    Write-Host "Results: $runRoot.zip"
} finally {
    foreach ($name in $envNames) { [Environment]::SetEnvironmentVariable($name,$saved[$name],'Process') }
}
