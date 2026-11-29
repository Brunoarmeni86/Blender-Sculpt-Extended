# PP10 V15: same original L7 fixture and isolated stable adaptive reuse comparison.
param(
    [string]$Root = 'C:\BlenderDev',
    [string]$Exe = '',
    [string]$CandidateExe = '',
    [string]$Replay = '',
    [string]$Fixture = '',
    [string]$UndoBrush = '',
    [string[]]$Configurations = @(),
    [ValidateRange(1,8192)][int]$WorkMB = 512,
    [ValidateRange(6,8)][int]$ExpectedLevel = 7,
    [ValidateRange(1,10)][int]$Repetitions = 3,
    [switch]$Protection,
    [switch]$Profile,
    [switch]$MemoryAudit,
    [switch]$NoMemory
)
$ErrorActionPreference = 'Stop'
if ($MemoryAudit -and $NoMemory) { throw 'MemoryAudit requires process memory monitoring' }
if ($MemoryAudit -and -not ('PP10.VmProbe' -as [type])) { Add-Type -Path (Join-Path $PSScriptRoot 'pp10_vm_probe.cs') }
if ($UndoBrush -and $UndoBrush -notin @('PAINT','BLUR','SMEAR')) { throw "Unknown Undo brush: $UndoBrush" }
$UndoBrush = $UndoBrush.ToUpperInvariant()
if (!$Exe) { $Exe = Join-Path $Root 'install-polypaint-pp08\blender.exe' }
if (!$CandidateExe) { $CandidateExe = Join-Path $Root 'install-polypaint-pp10\blender.exe' }
if ($Protection -and !$UndoBrush) { throw 'Protection requires -UndoBrush PAINT, BLUR or SMEAR' }
if (!$Replay) {
    if ($Protection) { $Replay = Join-Path $PSScriptRoot 'pp08gi_protection_probe.py' }
    elseif ($UndoBrush) { $Replay = Join-Path $PSScriptRoot 'pp07audit_undo_probe.py' }
    else { $Replay = Join-Path $Root 'test_polypaint_pp05_v4.py' }
}
if (!$Fixture) { $Fixture = Join-Path $Root 'PP08_L7_FIXTURE.blend' }
if (!$Configurations.Count) { $Configurations = @('NEW_OFF','CACHE','ADAPTIVE','ADAPTIVE_REUSE','CACHE_REUSE','SMEAR_PREPARED','PP10_COMBINED') }
$required = @($Exe,$Replay,$Fixture)
if ($CandidateExe) { $required += $CandidateExe }
if ($CandidateExe -and ((Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash -eq (Get-FileHash -LiteralPath $CandidateExe -Algorithm SHA256).Hash)) { throw 'Baseline and candidate executable are identical' }
foreach ($mode in $Configurations) {
    $allowed = @('BASE','NEW_OFF','CACHE','WAVE8','WAVE32','WAVE128','ADAPTIVE','ADAPTIVE_REUSE','CACHE_REUSE','SMEAR_PREPARED','PP10_COMBINED','DELTA','RELEASE','NEW')
    if ($mode -notin $allowed) { throw "Unknown configuration: $mode" }
}
if (($Configurations | Select-Object -Unique).Count -ne $Configurations.Count) { throw 'Duplicate configurations' }
foreach ($p in $required) {
    if (!(Test-Path -LiteralPath $p -PathType Leaf)) { throw "Missing input: $p" }
}
$runRoot = Join-Path $Root ('PP08_L' + $ExpectedLevel + '_V15_' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff'))
New-Item -ItemType Directory -Path $runRoot | Out-Null
$fixed = @(
    'BLENDER_SCULPT_POLYPAINT_V04',
    'BLENDER_SCULPT_POLYPAINT_BLUR_V01',
    'BLENDER_SCULPT_POLYPAINT_MULTI_ATTRIBUTE',
    'BLENDER_SCULPT_POLYPAINT_CPU',
    'BLENDER_SCULPT_POLYPAINT_LAZY_MASTER',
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
$envNames = $fixed + $graph + $pp07 + @($topologyFlag) + $pp07b + $pp07c + $pp07d + $audit + @('PP_AUDIT_BRUSH','BLENDER_SCULPT_POLYPAINT_V04_DIAGNOSTICS','BLENDER_SCULPT_POLYPAINT_WORK_MB','BLENDER_PP08_LOCAL_STENCIL_V01','BLENDER_PP08_GI_V01','BLENDER_PP08_PROTECTION_PROBE','PP08_REQUIRE_PROTECTION_HASH','PP_OUT','PP_RUN','BLENDER_PP09_V01','BLENDER_PP09_CACHE','BLENDER_PP09_WAVE_ROOTS','BLENDER_PP09_DELTA_ALLOC','BLENDER_PP09_RELEASE','BLENDER_PP09_MEMORY_AUDIT','BLENDER_PP10_SMEAR_PREPARED','BLENDER_SCULPT_COLD_START_LOG')
$saved = @{}
foreach ($name in $envNames) { $saved[$name] = [Environment]::GetEnvironmentVariable($name,'Process') }
function Run-PP([string]$RunName,[string]$Binary,[string]$Mode) {
    foreach ($flagName in (@($topologyFlag) + $audit)) { [Environment]::SetEnvironmentVariable($flagName,'0','Process') }
    $enabled = switch ($Mode) {
        { $_ -in @('CACHE','WAVE8','WAVE32','WAVE128','ADAPTIVE','ADAPTIVE_REUSE','CACHE_REUSE','SMEAR_PREPARED','PP10_COMBINED','DELTA','RELEASE') } { $audit }
        'ON' { $audit }
        'BASE' { $audit }
        'NEW_OFF' { $audit }
        'NEW' { $audit }
        'RING' { $audit[0] }
        'SMEAR' { $audit[1] }
        'COMPACT' { $audit[2] }
        'PARALLEL' { $audit[3] }
        'STAGE' { $audit[4] }
    }
    foreach ($flagName in $enabled) { [Environment]::SetEnvironmentVariable($flagName,'1','Process') }
    $env:BLENDER_PP08_LOCAL_STENCIL_V01 = '1'
    $env:BLENDER_PP08_GI_V01 = '0'
    $env:BLENDER_PP09_V01 = if ($Mode -in @('BASE','NEW_OFF')) { '0' } else { '1' }
    $env:BLENDER_PP09_CACHE = if ($Mode -in @('CACHE','CACHE_REUSE','PP10_COMBINED','NEW')) { '1' } else { '0' }
    $env:BLENDER_PP09_WAVE_ROOTS = switch ($Mode) { 'WAVE8' {'8192'} 'NEW' {'8192'} 'WAVE32' {'32768'} 'WAVE128' {'131072'} 'ADAPTIVE' {'ADAPTIVE'} 'ADAPTIVE_REUSE' {'ADAPTIVE_REUSE'} 'CACHE_REUSE' {'ADAPTIVE_REUSE'} 'PP10_COMBINED' {'ADAPTIVE_REUSE'} default {'0'} }
    $env:BLENDER_PP09_DELTA_ALLOC = if ($Mode -in @('DELTA','NEW')) { '1' } else { '0' }
    $env:BLENDER_PP09_RELEASE = if ($Mode -in @('RELEASE','NEW')) { '1' } else { '0' }
    $env:BLENDER_PP10_SMEAR_PREPARED = if ($Mode -in @('SMEAR_PREPARED','PP10_COMBINED')) { '1' } else { '0' }
    $env:BLENDER_PP09_MEMORY_AUDIT = if ($MemoryAudit -and $Mode -ne 'BASE') { '1' } else { '0' }
    $env:BLENDER_PP08_PROTECTION_PROBE = if ($Protection) { '1' } else { '0' }
    $env:PP08_REQUIRE_PROTECTION_HASH = if ($Protection -and $Mode -ne 'BASE') { '1' } else { '0' }
    $dir = Join-Path $runRoot $RunName
    New-Item -ItemType Directory -Path $dir | Out-Null
    $env:BLENDER_SCULPT_COLD_START_LOG = if ($MemoryAudit -and $Mode -ne 'BASE') { Join-Path $dir 'cold_start.log' } else { $null }
    $env:PP_OUT = $dir
    $env:PP_RUN = $RunName
    $actualFlags = [ordered]@{}
    foreach ($flagName in ($fixed + $graph + $pp07 + @($topologyFlag) + $pp07b + $pp07c + $pp07d + $audit + @('BLENDER_SCULPT_POLYPAINT_V04_DIAGNOSTICS'))) {
        $actualFlags[$flagName] = [Environment]::GetEnvironmentVariable($flagName,'Process')
    }
    foreach ($name in @('BLENDER_PP09_V01','BLENDER_PP09_CACHE','BLENDER_PP09_WAVE_ROOTS','BLENDER_PP09_DELTA_ALLOC','BLENDER_PP09_RELEASE','BLENDER_PP09_MEMORY_AUDIT','BLENDER_PP10_SMEAR_PREPARED','BLENDER_SCULPT_COLD_START_LOG')) { $actualFlags[$name] = [Environment]::GetEnvironmentVariable($name,'Process') }
    $actualFlags['PP_AUDIT_BRUSH'] = $UndoBrush
    $actualFlags['BLENDER_SCULPT_POLYPAINT_WORK_MB'] = $env:BLENDER_SCULPT_POLYPAINT_WORK_MB
    $actualFlags['BLENDER_PP08_LOCAL_STENCIL_V01'] = $env:BLENDER_PP08_LOCAL_STENCIL_V01
    $actualFlags['BLENDER_PP08_GI_V01'] = $env:BLENDER_PP08_GI_V01
    $actualFlags['BLENDER_PP08_PROTECTION_PROBE'] = $env:BLENDER_PP08_PROTECTION_PROBE
    $actualFlags['PP08_REQUIRE_PROTECTION_HASH'] = $env:PP08_REQUIRE_PROTECTION_HASH
    $actualFlags | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dir 'flags.json') -Encoding UTF8
    $processArgs = @('--factory-startup', ('"' + $Fixture + '"'), '--python-exit-code','1','--python', ('"' + $Replay + '"'))
    Write-Host "Running $RunName ($Mode) with $Binary"
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $peakWorking = [int64]0
    $peakPrivate = [int64]0
    $memoryCsv = Join-Path $dir 'memory_timeline.csv'
    'unix_ms,elapsed_ms,working_set_bytes,private_bytes' | Set-Content -LiteralPath $memoryCsv -Encoding ASCII
    $samples = 0
    $vmSamples = 0
    $vmComplete = 0
    $lastVmSample = 0
    $vmPath = Join-Path $dir 'vm_timeline.jsonl'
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
                ('{0},{1},{2},{3}' -f [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds(),$clock.ElapsedMilliseconds,$p.WorkingSet64,$p.PrivateMemorySize64) | Add-Content -LiteralPath $memoryCsv -Encoding ASCII
            } catch {}
            if ($MemoryAudit -and ($samples -gt 0) -and ($samples % 4 -eq 1) -and ($samples -ne $lastVmSample)) {
                $lastVmSample = $samples
                $vmSamples++
                $stamp = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
                try {
                    $census = [PP10.VmProbe]::Capture($p.Handle,[uint64]0)
                    if ($census.complete) { $vmComplete++ }
                    $record = [ordered]@{unix_ms=$stamp;elapsed_ms=$clock.ElapsedMilliseconds;census=$census}
                } catch {
                    $record = [ordered]@{unix_ms=$stamp;elapsed_ms=$clock.ElapsedMilliseconds;error=$_.Exception.Message}
                }
                $record | ConvertTo-Json -Depth 6 -Compress | Add-Content -LiteralPath $vmPath -Encoding UTF8
            }
        }
        $p.WaitForExit()
    }
    $clock.Stop()
    $exitCode = $p.ExitCode
    $p.Dispose()
    [ordered]@{peak_working_set_sampled_bytes=$peakWorking;peak_private_sampled_bytes=$peakPrivate;sample_count=$samples;interval_ms=500;wall_seconds=$clock.Elapsed.TotalSeconds;memory_monitoring=(-not [bool]$NoMemory);vm_samples=$vmSamples;vm_complete=$vmComplete;exit_code=$exitCode} |
        ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dir 'memory.json') -Encoding UTF8
    if ($MemoryAudit -and $Mode -ne 'BASE' -and !(Test-Path -LiteralPath (Join-Path $dir 'cold_start.log'))) { throw "${RunName}: missing cold-start phase trace" }
    if ($MemoryAudit -and $vmComplete -eq 0) { throw "${RunName}: no complete VM census; inspect vm_timeline.jsonl" }
    if ($null -eq $exitCode) { throw "$RunName exit code unavailable; inspect $dir and retry with -NoMemory" }
    if ($exitCode -ne 0) {
        Get-Content -LiteralPath (Join-Path $dir 'stderr.log') -Tail 60 | Write-Host
        Get-Content -LiteralPath (Join-Path $dir 'stdout.log') -Tail 30 | Write-Host
        throw "$RunName failed: exit $exitCode; see $dir"
    }
    $reports = @(Get-ChildItem -LiteralPath $dir -Filter '*.json' -File | ForEach-Object {
        try { $obj = Get-Content -LiteralPath $_.FullName -Raw | ConvertFrom-Json; if ($obj.status -eq 'COMPLETE') { $_.FullName } } catch {}
    })
    if ($reports.Count -ne 1) {
        Get-Content -LiteralPath (Join-Path $dir 'stderr.log') -Tail 60 | Write-Host
        Get-Content -LiteralPath (Join-Path $dir 'stdout.log') -Tail 60 | Write-Host
        throw "${RunName}: expected exactly one COMPLETE replay report; found $($reports.Count)"
    }
    $report = Get-Content -LiteralPath $reports[0] -Raw | ConvertFrom-Json
    if ($UndoBrush -and $report.brush -ne $UndoBrush) { throw "Wrong Undo brush in $RunName" }
    Start-Sleep -Seconds 5
}
try {
    $env:PP_AUDIT_BRUSH = $UndoBrush
    $env:BLENDER_SCULPT_POLYPAINT_WORK_MB = [string]$WorkMB
    foreach ($flagName in ($fixed + $graph + $pp07 + $pp07b + $pp07c + $pp07d)) { [Environment]::SetEnvironmentVariable($flagName,'1','Process') }
    $env:BLENDER_SCULPT_POLYPAINT_V04_DIAGNOSTICS = if ($Profile) { '1' } else { '0' }
    $meta = [ordered]@{
        fixture = (Get-FileHash -LiteralPath $Fixture -Algorithm SHA256).Hash
        replay = (Get-FileHash -LiteralPath $Replay -Algorithm SHA256).Hash
        current = (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash
        candidate = if ($CandidateExe) { (Get-FileHash -LiteralPath $CandidateExe -Algorithm SHA256).Hash } else { $null }
        fixture_path = $Fixture
        baseline_exe = $Exe
        candidate_exe = $CandidateExe
        expected_level = $ExpectedLevel
        work_mb = $WorkMB
        fixed_flags = $fixed
        graph_flags = $graph
        fixed_pp07_flags = $pp07
        topology_flag = $topologyFlag
        fixed_pp07b_flags = $pp07b
        fixed_pp07c_flags = $pp07c
        fixed_pp07d_flags = $pp07d
        audit_flags = $audit
        undo_brush = $UndoBrush
        protection = [bool]$Protection
        configurations = $Configurations
        repetitions = $Repetitions
        profile = [bool]$Profile
        memory_audit = [bool]$MemoryAudit
        memory_monitoring = (-not [bool]$NoMemory)
        note = 'BASE optional historical binary; NEW_OFF candidate PP08 control; isolated PP09 options and NEW combined on same candidate binary; PP08 stencil and full prior flags ON throughout. Protection runs check actual masks and hidden samples, not timing. Profile runs are not latency baselines.'
    }
    $meta | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $runRoot 'manifest.json') -Encoding UTF8
    for ($rep=1; $rep -le $Repetitions; $rep++) {
        $order = @($Configurations)
        if ($rep % 2 -eq 0) { [array]::Reverse($order) }
        foreach ($mode in $order) {
            $binary = if ($mode -eq 'BASE') { $Exe } else { $CandidateExe }
            Run-PP ("${mode}_${rep}") $binary $mode
        }
    }
    # Compare every deterministic HR checkpoint across configurations and repetitions.
    # Route counters and timing fields intentionally differ and are not compared.
    $hashKeys = @('colors_hash','positions_hash','mask_hash','face_sets_hash','layer_hash','protection_hash','base_color_hash','sample_count','level','master_level','budget_aborts','present','nonuniform','hidden','hr_mask_full_corners')
    $reference = @{}
    $referenceName = ''
    $mismatches = @()
    $snapshotCount = 0
    $protectedReference = @{}
    foreach ($directory in @(Get-ChildItem -LiteralPath $runRoot -Directory | Sort-Object Name)) {
        $phases = @{}
        $stencilDabs = [int64]0
        $stencilRoots = [int64]0
        $stencilBatches = [int64]0
        $stencilBlur = [int64]0
        $stencilSmear = [int64]0
        $factorStreamDabs = [int64]0
        $stencilCounterPresent = $false
        $giCounterPresent = $false
        $giDabs = [int64]0
        $giHits = [int64]0
        $giMisses = [int64]0
        $giWaves = [int64]0
        $giPeak = [int64]0
        $giReleased = [int64]0
        $stableReuses = [int64]0
        $stableGrows = [int64]0
        $preparedDabs = [int64]0
        foreach ($file in @(Get-ChildItem -LiteralPath $directory.FullName -Filter '*_HR.json' -File)) {
            $prefix = $directory.Name + '_'
            if (!$file.Name.StartsWith($prefix)) { continue }
            $phase = $file.Name.Substring($prefix.Length)
            try {
                $obj = Get-Content -LiteralPath $file.FullName -Raw | ConvertFrom-Json
                if ($null -ne $obj.PSObject.Properties['pp08_dabs']) {
                    $stencilCounterPresent = $true
                    $stencilDabs = [Math]::Max($stencilDabs,[int64]$obj.pp08_dabs)
                    $stencilRoots = [Math]::Max($stencilRoots,[int64]$obj.pp08_roots)
                    $stencilBatches = [Math]::Max($stencilBatches,[int64]$obj.pp08_batches)
                    $stencilBlur = [Math]::Max($stencilBlur,[int64]$obj.pp08_blur_dabs)
                    $stencilSmear = [Math]::Max($stencilSmear,[int64]$obj.pp08_smear_dabs)
                    $factorStreamDabs = [Math]::Max($factorStreamDabs,[int64]$obj.pp08_factor_stream_dabs)
                    if ([int64]$obj.pp08_retained_bytes -gt 8MB) { $mismatches += "$($directory.Name)/${phase}: stencil scratch retention exceeded 8 MiB" }
                }
                if ($null -ne $obj.PSObject.Properties['pp08gi_dabs']) {
                    $giCounterPresent = $true
                    $giDabs = [Math]::Max($giDabs,[int64]$obj.pp08gi_dabs)
                    $giHits = [Math]::Max($giHits,[int64]$obj.pp08h_hits)
                    $giMisses = [Math]::Max($giMisses,[int64]$obj.pp08h_misses)
                    $giWaves = [Math]::Max($giWaves,[int64]$obj.pp08i_waves)
                    $giPeak = [Math]::Max($giPeak,[int64]$obj.pp08i_work_peak)
                    $giReleased = [Math]::Max($giReleased,[int64]$obj.pp08i_released_bytes)
                }
                if ($directory.Name -notlike 'BASE_*') {
                    foreach ($key in @('pp10_stable_reuses','pp10_stable_grows','pp10_stable_evictions','pp10_prepared_smear_dabs')) {
                        if ($null -eq $obj.PSObject.Properties[$key]) { throw "Missing PP10 counter $key" }
                    }
                    $stableReuses = [Math]::Max($stableReuses,[int64]$obj.pp10_stable_reuses)
                    $stableGrows = [Math]::Max($stableGrows,[int64]$obj.pp10_stable_grows)
                    $preparedDabs = [Math]::Max($preparedDabs,[int64]$obj.pp10_prepared_smear_dabs)
                }
                if ($Protection -and $directory.Name -notlike 'BASE_*') {
                    if (!$obj.protection_probe -or $obj.full_mask_samples -le 0 -or $obj.partial_mask_samples -le 0 -or $obj.hidden_samples -le 0 -or $obj.protected_samples -le 0) { throw "Missing actual protection coverage" }
                    $protectedFingerprint = @($obj.protected_color_hash,$obj.protected_samples,$obj.full_mask_samples,$obj.partial_mask_samples,$obj.hidden_samples) | ConvertTo-Json -Compress
                    if (!$protectedReference.ContainsKey($phase)) { $protectedReference[$phase] = $protectedFingerprint }
                    elseif ($protectedReference[$phase] -cne $protectedFingerprint) { throw "Protected color fingerprint mismatch" }
                }
                if ($MemoryAudit -and $directory.Name -notlike 'BASE_*') {
                    foreach ($key in @('pp09_phase_unix_ms','pp09_guarded_allocator_live_bytes','pp09_guarded_allocator_live_blocks','pp09_memory_dabs','pp09_stage_peak_bytes','pp09_grid_delta_peak_bytes','pp09_factor_capacity_preundo_peak_bytes','pp09_stage_pool_retained_bytes','pp09_undo_stack_accounted_bytes','pp09_undo_sculpt_accounted_bytes','pp09_undo_color_master_accounted_bytes','pp09_undo_steps')) {
                        if ($null -eq $obj.PSObject.Properties[$key]) { throw "Missing memory diagnostic $key" }
                    }
                    if ($obj.pp09_undo_color_master_accounted_bytes -gt $obj.pp09_undo_sculpt_accounted_bytes -or $obj.pp09_undo_sculpt_accounted_bytes -gt $obj.pp09_undo_stack_accounted_bytes) { throw 'Undo accounting hierarchy invalid' }
                }
                $fingerprint = [ordered]@{}
                foreach ($key in $hashKeys) {
                    if ($null -eq $obj.PSObject.Properties[$key]) { throw "Missing field $key" }
                    $fingerprint[$key] = $obj.$key
                }
                $side = [int64]([Math]::Pow(2,$ExpectedLevel-1)+1)
                $expectedSamples = 6144 * $side * $side
                if ($obj.level -ne $ExpectedLevel -or $obj.master_level -ne $ExpectedLevel -or $obj.sample_count -ne $expectedSamples -or @($obj.present).Count -ne 6144) { throw "Unexpected fixture density: display=$($obj.level), master=$($obj.master_level), samples=$($obj.sample_count) (expected L$ExpectedLevel / $expectedSamples)" }
                if ($obj.budget_aborts -ne 0) { $mismatches += "$($directory.Name)/${phase}: budget abort" }
                $phases[$phase] = ($fingerprint | ConvertTo-Json -Depth 5 -Compress)
                $snapshotCount++
            } catch { $mismatches += "$($directory.Name)/${phase}: $($_.Exception.Message)" }
        }
        if (!$stencilCounterPresent) { $mismatches += "$($directory.Name): missing PP08 counters" }
        if ($directory.Name -notlike 'BASE_*' -and !$giCounterPresent) { $mismatches += "$($directory.Name): missing PP08GI counters" }
        if ($directory.Name -like 'NEW_OFF_*' -and ($giDabs -ne 0 -or $giHits -ne 0 -or $giMisses -ne 0 -or $giWaves -ne 0 -or $giPeak -ne 0 -or $giReleased -ne 0)) { $mismatches += "$($directory.Name): GI disabled but active" }
        if ($directory.Name -match '^NEW_[0-9]+$' -and $UndoBrush -ne 'PAINT') {
            if ($giDabs -le 0 -or $giWaves -le 0 -or $giReleased -le 0 -or $giPeak -le 0 -or $giPeak -gt 256KB) { $mismatches += "$($directory.Name): bounded GI work or buffer release not exercised" }
            if ((!$UndoBrush -or $UndoBrush -eq 'SMEAR') -and ($giHits -le 0 -or $giMisses -le 0)) { $mismatches += "$($directory.Name): residual adjacency cache not exercised" }
        }
        if ($UndoBrush -ne 'PAINT') {
            if ($stencilDabs -le 0 -or $stencilRoots -le 0 -or $stencilBatches -le 0 -or $factorStreamDabs -le 0) { $mismatches += "$($directory.Name): stencil/compact factor route not exercised" }
            if ((!$UndoBrush -or $UndoBrush -eq 'BLUR') -and $stencilBlur -le 0) { $mismatches += "$($directory.Name): Blur stencil not exercised" }
            if ((!$UndoBrush -or $UndoBrush -eq 'SMEAR') -and $stencilSmear -le 0) { $mismatches += "$($directory.Name): Smear stencil not exercised" }
        }
        # Check activation and isolation for every V14 variant.
        $variant = $directory.Name.Substring(0,$directory.Name.LastIndexOf('_'))
        if ($variant -notin @('BASE','NEW_OFF') -and $UndoBrush -ne 'PAINT') {
            if ($giDabs -le 0 -or $giWaves -le 0) { $mismatches += "$($directory.Name): PP09 stencil not exercised" }
            if ($variant -notin @('CACHE','CACHE_REUSE','PP10_COMBINED','NEW') -and ($giHits -ne 0 -or $giMisses -ne 0)) { $mismatches += "$($directory.Name): cache unexpectedly active" }
            if ($variant -in @('CACHE','CACHE_REUSE','PP10_COMBINED','NEW') -and (!$UndoBrush -or $UndoBrush -eq 'SMEAR') -and ($giHits -le 0 -or $giMisses -le 0)) { $mismatches += "$($directory.Name): cache not exercised" }
            if ($variant -notin @('RELEASE','NEW') -and $giReleased -ne 0) { $mismatches += "$($directory.Name): release unexpectedly active" }
            if ($variant -in @('RELEASE','NEW') -and $giReleased -le 0) { $mismatches += "$($directory.Name): release not exercised" }
            $waveLimit = switch ($variant) { 'WAVE8' {8192} 'NEW' {8192} 'WAVE32' {32768} 'WAVE128' {131072} 'ADAPTIVE' {131072} 'ADAPTIVE_REUSE' {131072} 'CACHE_REUSE' {131072} 'PP10_COMBINED' {131072} default {0} }
            if ($waveLimit -gt 0 -and ($giPeak -le 0 -or $giPeak -gt ($waveLimit * 20))) { $mismatches += "$($directory.Name): wave capacity outside expected bound" }
        }
        if ($variant -ne 'BASE') {
            if ($variant -in @('ADAPTIVE_REUSE','CACHE_REUSE','PP10_COMBINED') -and $UndoBrush -ne 'PAINT') {
                if ($stableReuses -le 0) { $mismatches += "$($directory.Name): adaptive capacity reuse not exercised" }
            } elseif ($stableReuses -ne 0 -or $stableGrows -ne 0) { $mismatches += "$($directory.Name): unexpected adaptive reuse activity" }
            if ($variant -in @('SMEAR_PREPARED','PP10_COMBINED') -and (!$UndoBrush -or $UndoBrush -eq 'SMEAR')) {
                if ($preparedDabs -le 0) { $mismatches += "$($directory.Name): prepared Smear not exercised" }
            } elseif ($preparedDabs -ne 0) { $mismatches += "$($directory.Name): unexpected prepared Smear activity" }
        }
        $expectedPhases = if ($UndoBrush) { 7 } else { 11 }
        if ($phases.Count -ne $expectedPhases) { $mismatches += "$($directory.Name): $($phases.Count) phases, expected $expectedPhases"; if ($phases.Count -eq 0) { continue } }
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
} catch {
    $failure = $_
    [ordered]@{status='FAIL';error=$failure.ToString()} | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $runRoot 'failure.json') -Encoding UTF8
    $failedZip = $runRoot + '_FAILED.zip'
    try { Compress-Archive -Path (Join-Path $runRoot '*') -DestinationPath $failedZip -Force; Write-Host "Failure diagnostics: $failedZip" } catch { Write-Warning "Could not archive failure; logs: $runRoot" }
    throw $failure
} finally {
    foreach ($name in $envNames) { [Environment]::SetEnvironmentVariable($name,$saved[$name],'Process') }
}
