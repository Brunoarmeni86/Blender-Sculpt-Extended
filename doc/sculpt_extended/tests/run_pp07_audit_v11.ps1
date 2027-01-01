# PP07 Audit V11: PP07D baseline; grouped and isolated graph optimization routes.
param(
    [string]$Root = 'C:\BlenderDev',
    [string]$Exe = '',
    [string]$Replay = '',
    [string]$Fixture = '',
    [string]$UndoBrush = '',
    [string[]]$Configurations = @('OFF','ON'),
    [ValidateRange(1,10)][int]$Repetitions = 3,
    [switch]$Profile,
    [switch]$NoMemory
)
$ErrorActionPreference = 'Stop'
if ($UndoBrush -and $UndoBrush -notin @('PAINT','BLUR','SMEAR')) { throw "Unknown Undo brush: $UndoBrush" }
$UndoBrush = $UndoBrush.ToUpperInvariant()
if (!$Exe) { $Exe = Join-Path $Root 'install-polypaint-pp07audit\blender.exe' }
if (!$Replay) {
    if ($UndoBrush) { $Replay = Join-Path $PSScriptRoot 'pp07audit_undo_probe.py' }
    else { $Replay = Join-Path $Root 'test_polypaint_pp05_v4.py' }
}
if (!$Fixture) { $Fixture = Join-Path $Root 'PP05_HR_FIXTURE.blend' }
$required = @($Exe,$Replay,$Fixture)
foreach ($mode in $Configurations) {
    if ($mode -notin @('OFF','ON','RING','SMEAR','COMPACT','PARALLEL','STAGE')) { throw "Unknown configuration: $mode" }
}
if (($Configurations | Select-Object -Unique).Count -ne $Configurations.Count) { throw 'Duplicate configurations' }
foreach ($p in $required) {
    if (!(Test-Path -LiteralPath $p -PathType Leaf)) { throw "Missing input: $p" }
}
$runRoot = Join-Path $Root ('PP07_AUDIT_V11_' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff'))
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
$pp07 = @(
    'BLENDER_PP07_PAINT_DELTA_V01',
    'BLENDER_PP07_PARALLEL_PAINT_V01',
    'BLENDER_PP07_DIRECT_PROJECT_V01'
)
$topologyFlag = 'BLENDER_PP07_TOPOLOGY_V01'
$pp07b = @(
    'BLENDER_PP07B_GRID_PAINT_V01',
    'BLENDER_PP07B_PARALLEL_FACTORS_V01',
    'BLENDER_PP07B_PARALLEL_STAGE_V01',
    'BLENDER_PP07B_TIGHT_STAGE_V01',
    'BLENDER_PP07B_SPARSE_UNDO_V01',
    'BLENDER_PP07B_DIRTY_NODES_V01'
)
$pp07c = @(
    'BLENDER_PP07C_ADAPTIVE_V01',
    'BLENDER_PP07C_FACTOR_GUARD_V01',
    'BLENDER_PP07C_DIRECT_VALUES_V01',
    'BLENDER_PP07C_SIMD_V01'
)
$pp07d = @(
    'BLENDER_PP07D_FUSED_V01',
    'BLENDER_PP07D_WORKER_SCRATCH_V01'
)
$audit = @(
    'BLENDER_PP07_AUDIT_RING_V01',
    'BLENDER_PP07_AUDIT_SMEAR_V01',
    'BLENDER_PP07_AUDIT_COMPACT_GRAPH_V01',
    'BLENDER_PP07_AUDIT_GRAPH_PARALLEL_V01',
    'BLENDER_PP07_AUDIT_GRAPH_STAGE_V01'
)
$envNames = $fixed + $graph + $pp07 + @($topologyFlag) + $pp07b + $pp07c + $pp07d + $audit + @('PP_AUDIT_BRUSH','BLENDER_SCULPT_POLYPAINT_V04_DIAGNOSTICS','PP_OUT','PP_RUN')
$saved = @{}
foreach ($name in $envNames) { $saved[$name] = [Environment]::GetEnvironmentVariable($name,'Process') }
function Run-PP([string]$RunName,[string]$Binary,[string]$Mode) {
    foreach ($flagName in (@($topologyFlag) + $audit)) { [Environment]::SetEnvironmentVariable($flagName,'0','Process') }
    $enabled = switch ($Mode) {
        'ON' { $audit }
        'RING' { $audit[0] }
        'SMEAR' { $audit[1] }
        'COMPACT' { $audit[2] }
        'PARALLEL' { $audit[3] }
        'STAGE' { $audit[4] }
    }
    foreach ($flagName in $enabled) { [Environment]::SetEnvironmentVariable($flagName,'1','Process') }
    $dir = Join-Path $runRoot $RunName
    New-Item -ItemType Directory -Path $dir | Out-Null
    $env:PP_OUT = $dir
    $env:PP_RUN = $RunName
    $actualFlags = [ordered]@{}
    foreach ($flagName in ($fixed + $graph + $pp07 + @($topologyFlag) + $pp07b + $pp07c + $pp07d + $audit + @('BLENDER_SCULPT_POLYPAINT_V04_DIAGNOSTICS'))) {
        $actualFlags[$flagName] = [Environment]::GetEnvironmentVariable($flagName,'Process')
    }
    $actualFlags['PP_AUDIT_BRUSH'] = $UndoBrush
    $actualFlags | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dir 'flags.json') -Encoding UTF8
    $processArgs = @('--factory-startup', ('"' + $Fixture + '"'), '--python-exit-code','1','--python', ('"' + $Replay + '"'))
    Write-Host "Running $RunName ($Mode)"
    $peakWorking = [int64]0
    $peakPrivate = [int64]0
    $samples = 0
    if ($NoMemory) {
        $p = Start-Process -FilePath $Binary -ArgumentList $processArgs -RedirectStandardOutput (Join-Path $dir 'stdout.log') -RedirectStandardError (Join-Path $dir 'stderr.log') -Wait -PassThru
    } else {
        $p = Start-Process -FilePath $Binary -ArgumentList $processArgs -RedirectStandardOutput (Join-Path $dir 'stdout.log') -RedirectStandardError (Join-Path $dir 'stderr.log') -PassThru
        # Keep the native process handle open before polling; otherwise Windows
        # PowerShell can lose access to ExitCode after the process has terminated.
        $null = $p.Handle
        while (!$p.WaitForExit(500)) {
            try {
                $p.Refresh()
                $peakWorking = [Math]::Max($peakWorking,[int64]$p.PeakWorkingSet64)
                $peakPrivate = [Math]::Max($peakPrivate,[int64]$p.PrivateMemorySize64)
                $samples++
            } catch {}
        }
        $p.WaitForExit()
    }
    $exitCode = $p.ExitCode
    $p.Dispose()
    [ordered]@{peak_working_set_sampled_bytes=$peakWorking;peak_private_sampled_bytes=$peakPrivate;sample_count=$samples;interval_ms=500;memory_monitoring=(-not [bool]$NoMemory);exit_code=$exitCode} |
        ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dir 'memory.json') -Encoding UTF8
    if ($null -eq $exitCode) { throw "$RunName exit code unavailable; inspect $dir and retry with -NoMemory" }
    if ($exitCode -ne 0) {
        Get-Content -LiteralPath (Join-Path $dir 'stderr.log') -Tail 60 | Write-Host
        Get-Content -LiteralPath (Join-Path $dir 'stdout.log') -Tail 30 | Write-Host
        throw "$RunName failed: exit $exitCode; see $dir"
    }
    $reports = @(Get-ChildItem -LiteralPath $dir -Filter '*.json' -File | ForEach-Object {
        try { $obj = Get-Content -LiteralPath $_.FullName -Raw | ConvertFrom-Json; if ($obj.status -eq 'COMPLETE') { $_.FullName } } catch {}
    })
    if ($reports.Count -ne 1) { throw "${RunName}: expected exactly one COMPLETE replay report; found $($reports.Count)" }
    Start-Sleep -Seconds 5
}
try {
    $env:PP_AUDIT_BRUSH = $UndoBrush
    foreach ($flagName in ($fixed + $graph + $pp07 + $pp07b + $pp07c + $pp07d)) { [Environment]::SetEnvironmentVariable($flagName,'1','Process') }
    $env:BLENDER_SCULPT_POLYPAINT_V04_DIAGNOSTICS = if ($Profile) { '1' } else { '0' }
    $meta = [ordered]@{
        fixture = (Get-FileHash -LiteralPath $Fixture -Algorithm SHA256).Hash
        replay = (Get-FileHash -LiteralPath $Replay -Algorithm SHA256).Hash
        current = (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash
        fixed_flags = $fixed
        graph_flags = $graph
        fixed_pp07_flags = $pp07
        topology_flag = $topologyFlag
        fixed_pp07b_flags = $pp07b
        fixed_pp07c_flags = $pp07c
        fixed_pp07d_flags = $pp07d
        audit_flags = $audit
        undo_brush = $UndoBrush
        configurations = $Configurations
        repetitions = $Repetitions
        profile = [bool]$Profile
        memory_monitoring = (-not [bool]$NoMemory)
        note = 'PP01-PP07D fixed ON except topology OFF. OFF disables optional Audit routes; ON enables all five. Both include shared correctness and allocation fixes. Compare V10 separately for shared changes. Profile runs are not latency baselines.'
    }
    $meta | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $runRoot 'manifest.json') -Encoding UTF8
    for ($rep=1; $rep -le $Repetitions; $rep++) {
        $order = @($Configurations)
        if ($rep % 2 -eq 0) { [array]::Reverse($order) }
        foreach ($mode in $order) { Run-PP ("${mode}_${rep}") $Exe $mode }
    }
    # Compare every deterministic HR checkpoint across configurations and repetitions.
    # Route counters and timing fields intentionally differ and are not compared.
    $hashKeys = @('colors_hash','positions_hash','mask_hash','face_sets_hash','layer_hash','protection_hash','base_color_hash','sample_count','level','master_level','budget_aborts','present','nonuniform')
    $reference = @{}
    $referenceName = ''
    $mismatches = @()
    $snapshotCount = 0
    $expectedRuns = @()
    foreach ($mode in $Configurations) {
        for ($rep=1; $rep -le $Repetitions; $rep++) { $expectedRuns += "${mode}_${rep}" }
    }
    $runDirs = @(Get-ChildItem -LiteralPath $runRoot -Directory | Sort-Object Name)
    if ($runDirs.Count -ne $expectedRuns.Count -or @($runDirs | Where-Object { $_.Name -notin $expectedRuns }).Count -ne 0) {
        $mismatches += "Unexpected replay session population"
    }
    foreach ($directory in $runDirs) {
        $phases = @{}
        foreach ($file in @(Get-ChildItem -LiteralPath $directory.FullName -Filter '*_HR.json' -File)) {
            $prefix = $directory.Name + '_'
            if (!$file.Name.StartsWith($prefix)) { continue }
            $phase = $file.Name.Substring($prefix.Length)
            try {
                $obj = Get-Content -LiteralPath $file.FullName -Raw | ConvertFrom-Json
                $fingerprint = [ordered]@{}
                foreach ($key in $hashKeys) {
                    if ($null -eq $obj.PSObject.Properties[$key]) { throw "Missing field $key" }
                    $fingerprint[$key] = $obj.$key
                }
                if ($obj.budget_aborts -ne 0) { $mismatches += "$($directory.Name)/${phase}: budget abort" }
                $phases[$phase] = ($fingerprint | ConvertTo-Json -Depth 5 -Compress)
                $snapshotCount++
            } catch { $mismatches += "$($directory.Name)/${phase}: $($_.Exception.Message)" }
        }
        $expectedPhases = if ($UndoBrush) { 7 } else { 11 }
        if ($phases.Count -ne $expectedPhases) { $mismatches += "$($directory.Name): $($phases.Count) phases, expected $expectedPhases" }
        if ($phases.Count -eq 0) { continue }
        if (!$referenceName) { $reference = $phases; $referenceName = $directory.Name; continue }
        foreach ($phase in $reference.Keys) {
            if (!$phases.ContainsKey($phase)) { $mismatches += "$($directory.Name)/${phase}: missing" }
            elseif ($reference[$phase] -cne $phases[$phase]) { $mismatches += "$($directory.Name)/${phase}: fingerprint mismatch" }
        }
        foreach ($phase in $phases.Keys) {
            if (!$reference.ContainsKey($phase)) { $mismatches += "$($directory.Name)/${phase}: extra phase" }
        }
    }
    [ordered]@{status=if($mismatches.Count -eq 0){'PASS'}else{'FAIL'}; reference=$referenceName; snapshot_count=$snapshotCount; phases=$reference.Count; mismatches=$mismatches} |
        ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $runRoot 'validation.json') -Encoding UTF8
    Compress-Archive -Path (Join-Path $runRoot '*') -DestinationPath ($runRoot + '.zip')
    Write-Host "Results: $runRoot.zip"
    if ($mismatches.Count -ne 0) { throw "HR fingerprint validation failed; see validation.json in $runRoot.zip" }
    Write-Host "HR fingerprint validation PASS ($snapshotCount snapshots)"
} finally {
    foreach ($name in $envNames) { [Environment]::SetEnvironmentVariable($name,$saved[$name],'Process') }
}
