[CmdletBinding()]
param(
    [string]$Root = 'C:\BlenderDev',
    [string]$SourceDirectory = 'C:\BlenderDev\blender-t15-20261202_215757',
    [string]$BuildDirectory = 'C:\BlenderDev\build-t15-20261202_215951',
    [string]$Fixture = 'C:\BlenderDev\PP08_L7_FIXTURE.blend',
    [string]$Previous = 'C:\BlenderDev\T1534_T1537_FIX02_CAMPAIGN_20261203_164746',
    [Parameter(Mandatory=$true)][string]$ExpectedCommit,
    [ValidateSet('repeat','repro','save','coverage','shadow','fault','rollback','savefault','undofault','parallel','sparsecoverage')]
    [string[]]$Modules = @('coverage','shadow','fault','rollback','save'),
    [switch]$SmoothJacobi,
    [switch]$D4Batch,
    [switch]$D4Lifetime,
    [switch]$RecoveryFatal,
    [switch]$RecoveryEvaluator,
    [switch]$Audit08,
    [switch]$Audit09,
    [switch]$RecoveryRetest,
    [switch]$MeasureNative,
    [string]$ReuseBinaryFromCampaign
)
$ErrorActionPreference = 'Stop'

if ($Audit09) { $Audit08 = $true }
if ($Audit08 -and $RecoveryRetest) { throw 'Choose Audit08 or RecoveryRetest' }
if ($RecoveryRetest) {
    $Modules = @('parallel')
    $SmoothJacobi = $true
    $D4Batch = $true
    $D4Lifetime = $true
    $RecoveryFatal = $true
    $RecoveryEvaluator = $true
}
if ($Audit08) {
    $Modules = @('parallel','coverage','shadow','sparsecoverage','fault','rollback','save','savefault','undofault')
    $SmoothJacobi = $true
    $D4Batch = $true
    $D4Lifetime = $true
    $RecoveryFatal = $true
    $RecoveryEvaluator = $true
}
if ($RecoveryEvaluator -and !$RecoveryFatal) { throw 'RecoveryEvaluator requires RecoveryFatal' }
if ($RecoveryFatal -and !$D4Lifetime) { throw 'RecoveryFatal requires focused D4Lifetime pair' }
if ($D4Lifetime -and !$D4Batch) { throw 'D4Lifetime requires D4Batch' }
if ($D4Batch -and !$SmoothJacobi) { throw 'D4Batch requires focused SmoothJacobi pair' }
if (!$Audit08 -and $SmoothJacobi -and ($Modules.Count -ne 1 -or $Modules[0] -ne 'parallel')) {
    throw 'SmoothJacobi is a focused parallel-only diagnostic'
}
if ($env:T13_PERSISTENCE_PHASE) { throw 'T13 must remain inactive' }
$fixtureHash = '7DB6B2DF0198F418BB0568BCE3272B220859A28D569F585A6939D21AA3886FD4'
$priorHead = '7f7c30cd220326e5e094b813dd35d8190c460856'
$prior = Get-Content -LiteralPath (Join-Path $Previous 'identity.json') -Raw | ConvertFrom-Json
if ($prior.source_head -ne $priorHead -or $prior.fixture_sha256 -ne $fixtureHash) {
    throw 'Wrong previous FIX02 campaign'
}
$baseFlagsPath = Join-Path $Previous 'CORE_OFF\flags.json'
$nativeFlagsPath = Join-Path $Previous 'CORE_OFF_flags.json'
$baseFlags = Get-Content -LiteralPath $baseFlagsPath -Raw | ConvertFrom-Json
$nativeFlags = Get-Content -LiteralPath $nativeFlagsPath -Raw | ConvertFrom-Json
$baseFlagsHash = (Get-FileHash -LiteralPath $baseFlagsPath -Algorithm SHA256).Hash
$nativeFlagsHash = (Get-FileHash -LiteralPath $nativeFlagsPath -Algorithm SHA256).Hash
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$reports = Join-Path $Root "T153_AUDIT04_CAMPAIGN_$stamp"
$raw = Join-Path $Root "T153_AUDIT04_RAW_$stamp"
$install = Join-Path $Root "install-t153-audit04-$stamp"
New-Item -ItemType Directory -Path $reports,$raw | Out-Null
$tests = Join-Path $SourceDirectory 'doc\sculpt_extended\tests'
$probe = Join-Path $tests 'v17_dense_mask_probe.py'
$compare = Join-Path $tests 'audit03_surface_compare.py'
$exe = Join-Path $install 'blender.exe'
$binaryHash = $null
$status = [ordered]@{}
$nativeSource = $ExpectedCommit
function Assert-Identity {
    $head = git -C $SourceDirectory rev-parse HEAD
    if ($LASTEXITCODE -ne 0 -or $head -ne $ExpectedCommit) { throw "Unexpected source HEAD $head" }
    $dirty = @(git -C $SourceDirectory status --porcelain --untracked-files=no)
    if ($LASTEXITCODE -ne 0 -or $dirty.Count) { throw 'Tracked source is not clean' }
    if ((Get-FileHash -LiteralPath $Fixture -Algorithm SHA256).Hash -ne $fixtureHash) { throw 'Fixture changed' }
    if ($binaryHash -and (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash -ne $binaryHash) { throw 'Binary changed' }
    if ((Get-FileHash -LiteralPath $baseFlagsPath -Algorithm SHA256).Hash -ne $baseFlagsHash -or
        (Get-FileHash -LiteralPath $nativeFlagsPath -Algorithm SHA256).Hash -ne $nativeFlagsHash) { throw 'Prior configuration changed' }
}
function Set-Flags([hashtable]$Flags,[scriptblock]$Action) {
    $saved = @{}
    try {
        foreach ($k in $Flags.Keys) {
            $saved[$k] = [Environment]::GetEnvironmentVariable($k,'Process')
            [Environment]::SetEnvironmentVariable($k,$Flags[$k],'Process')
        }
        & $Action
    } finally {
        foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k,$saved[$k],'Process') }
    }
}
function New-Flags([string]$Name,[string]$Mode,[string]$Writer,[bool]$Ordered,
                   [bool]$NativeRay,[string]$Profile,[string]$Module,[string]$Roundtrip) {
    $f = @{}
    foreach ($obj in @($baseFlags,$nativeFlags)) {
        foreach ($p in $obj.PSObject.Properties) {
            $f[$p.Name] = if ($null -eq $p.Value) {$null} else {[string]$p.Value}
        }
    }
    $dir = Join-Path $reports $Name
    $f['V17_DENSE_OUT'] = $dir
    $f['BLENDER_SCULPT_COLD_START_LOG'] = Join-Path $dir 'cold_start.log'
    $f['BLENDER_MULTIRES_DRAW_PROFILE_LOG'] = Join-Path $dir 'multires_draw.log'
    $f['BLENDER_SCULPT_DETERMINISTIC_AREA_AUDIT03'] = $(if ($Ordered) {'1'} else {'0'})
    $f['BLENDER_SCULPT_INFLUENCE_AUDIT03'] = $(if ($Mode -in @('repeat','repro')) {'1'} else {'0'})
    $f['BLENDER_MULTIRES_SURFACE_AUDIT03'] = '1'
    $f['T153_AUDIT03_MODE'] = $Mode
    $f['T1539_AUDIT09_CASE'] = $(if ($Name -eq 'E2_LAYER_REFUSAL') {'layer_refusal'} else {''})
    $f['BLENDER_MULTIRES_MASTER_GENERATIONS_T1539'] = $(if ($Name -eq 'E2_LAYER_REFUSAL') {'1'} else {'0'})
    $f['T1539_RECOVERY_MASKED_FIXTURE'] = '0'
    $f['T153_AUDIT03_NATIVE_RAY'] = $(if ($NativeRay) {'1'} else {'0'})
    $f['T153_AUDIT03_FIXED_INPUT'] = $(if ($Mode -in @('repeat','repro','save','coverage','savefault','undofault')) {'1'} else {'0'})
    $f['T153_AUDIT03_RAW_DIR'] = Join-Path $raw $Name
    $f['BLENDER_MULTIRES_COVERAGE_AUDIT_T1539'] = $(if ($Mode -eq 'coverage') {'1'} else {'0'})
    $f['BLENDER_MULTIRES_PUBLICATION_T1538'] = $(if ($Writer -ne 'OFF' -and $Name -ne 'COVERAGE') {'1'} else {'0'})
    $f['BLENDER_MULTIRES_PUBLICATION_FAULT_T1538'] = $(if ($Name -eq 'FAULT') {'after_install'} else {''})
    $f['T1539_RECOVERY_CAMPAIGN'] = $(if ($Name -eq 'RECOVERY_FATAL') {'1'} elseif ($Name -eq 'RECOVERY_CONTROL') {'control'} else {'0'})
    $f['BLENDER_T1539_RECOVERY_EVALUATOR_FIXTURE'] = $(if ($RecoveryEvaluator -and $Name -eq 'RECOVERY_CONTROL') {'1'} else {'0'})
    $f['T1539_RECOVERY_CONTROL_CASE'] = ''
    if ($Name -eq 'RECOVERY_CONTROL') {
        $case = (Get-Content -LiteralPath (Join-Path $reports 'RECOVERY_FATAL\recovery_fixture.json') -Raw | ConvertFrom-Json).case
        if ($case -notin @('J01B','J01C')) { throw 'Invalid recovery control case' }
        $f['T1539_RECOVERY_CONTROL_CASE'] = $case
    }
    $f['BLENDER_MULTIRES_RECOVERY_FATAL_FIXTURE_T1539'] = $(if ($Name -eq 'RECOVERY_FATAL') {'1'} else {'0'})
    $f['BLENDER_MULTIRES_RECOVERY_DIR_T1539'] = $(if ($Name -eq 'RECOVERY_FATAL') {Join-Path $dir 'recovery-evidence'} else {''})
    $f['BLENDER_MULTIRES_SPARSE_PREWRITE_SHADOW_T1539'] = $(if ($Name -in @('SHADOW','SHADOW_CONTROL','SHADOW_PARALLEL','SPARSE_COVERAGE')) {'1'} else {'0'})
    $f['BLENDER_MULTIRES_SPARSE_PARALLEL_SHADOW_T1539'] = $(if ($Name -eq 'SHADOW_PARALLEL') {'1'} else {'0'})
    $f['BLENDER_MULTIRES_SPARSE_COVERAGE_SHADOW_T1539'] = $(if ($Name -eq 'SPARSE_COVERAGE') {'1'} else {'0'})
    $f['T153_AUDIT04_PARALLEL_PAIR'] = $(if ($Name -in @('SHADOW_CONTROL','SHADOW_PARALLEL')) {'1'} else {'0'})
    $f['BLENDER_MULTIRES_SMOOTH_JACOBI_T1539'] = $(if ($SmoothJacobi -and $Name -in @('SHADOW_CONTROL','SHADOW_PARALLEL')) {'1'} else {'0'})
    $f['BLENDER_MULTIRES_MUTATION_BATCH_PROBE_T1539'] = $(if ($D4Batch -and $Name -in @('SHADOW_CONTROL','SHADOW_PARALLEL')) {'1'} else {'0'})
    $f['BLENDER_MULTIRES_MUTATION_BATCH_INJECT_T1539'] = $f['BLENDER_MULTIRES_MUTATION_BATCH_PROBE_T1539']
    $f['BLENDER_MULTIRES_FILTER_BATCH_PROBE_T1539'] = '0'
    $f['BLENDER_MULTIRES_CLOTH_BATCH_PROBE_T1539'] = '0'
    $f['BLENDER_MULTIRES_LIFETIME_PROBE_T1539'] = $(if ($D4Lifetime -and $f['BLENDER_MULTIRES_MUTATION_BATCH_PROBE_T1539'] -eq '1') {'1'} else {'0'})
    $f['BLENDER_MULTIRES_LAYER_LEGACY_CONTROL_AUDIT04'] = '0'
    $f['BLENDER_MULTIRES_FLUSH_REFUSE_AUDIT04'] = '0'
    $f['T153_AUDIT04_SAVEFAULT_CONTROL'] = $(if ($Name -eq 'SAVEFAULT_CONTROL') {'1'} else {'0'})
    $active = $Writer -ne 'OFF'
    $f['BLENDER_MULTIRES_REGION_WRITER_T1534'] = $Writer
    $f['BLENDER_MULTIRES_REGION_BENCHMARK_T1537'] = '1'
    $f['BLENDER_T1539_CCG_BUILD_FAULT'] = ''
    $f['BLENDER_MULTIRES_GEOMETRY_PROBE_T151'] = '1'
    $f['BLENDER_MULTIRES_SEAM_PRODUCER_T1531'] = '1'
    $f['BLENDER_MULTIRES_JOURNAL_BASELINE_T15'] = $(if ($active) {'1'} else {'0'})
    $f['BLENDER_MULTIRES_REGION_INDEX_T1533'] = $(if ($active) {'1'} else {'0'})
    $f['BLENDER_MULTIRES_REGION_CACHE_T1533C'] = $(if ($active) {'1'} else {'0'})
    $f['BLENDER_MULTIRES_REGION_INDEX_AUDIT_T1533'] = $(if ($active) {'1'} else {'0'})
    $f['BLENDER_MULTIRES_NATIVE_CLEAN_AUDIT_T15'] = $(if ($active) {'1'} else {'0'})
    $f['BLENDER_MULTIRES_JOURNAL_SEAMS_T153'] = $(if ($active) {'1'} else {'0'})
    $f['T1534_CAMPAIGN_FIX01'] = '0'
    $f['T1534_CAMPAIGN_FIX02'] = $Module
    $f['T15_FOLLOWUP_CASES'] = $Profile
    $f['T1536_ROUNDTRIP_PHASE'] = $Roundtrip
    $f['T1536_EXPORT_DIR'] = ''
    $f['T13_PERSISTENCE_PHASE'] = ''
    $f['T1532_DEPENDENCY_CASE'] = ''
    return $f
}
function Invoke-Phase([string]$Name,[string]$Mode,[string]$Writer,[int]$Threads,
                      [bool]$Ordered,[bool]$NativeRay,[string]$Profile='',
                      [string]$Module='',[string]$Roundtrip='',[string]$InputFile=$Fixture,
                      [string]$ExportDir='') {
    Assert-Identity
    $dir = Join-Path $reports $Name
    New-Item -ItemType Directory -Path $dir | Out-Null
    $f = New-Flags $Name $Mode $Writer $Ordered $NativeRay $Profile $Module $Roundtrip
    $f['BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539'] = if ($f['BLENDER_MULTIRES_MUTATION_BATCH_PROBE_T1539'] -eq '1') {
        Join-Path $dir 'd4-batch.csv'
    } else { $null }
    $f['T1536_EXPORT_DIR'] = $ExportDir
    $f | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $dir 'flags.json')
    $d4Dabs = $null
    $inputHash = (Get-FileHash -LiteralPath $InputFile -Algorithm SHA256).Hash
    Write-Host "`n=== $Name ($Threads threads; ordered=$Ordered; native ray=$NativeRay) ===" -ForegroundColor Cyan
    try {
        Set-Flags $f {
            $args = @('--factory-startup','--threads',[string]$Threads,
                      ('"' + $InputFile + '"'),'--python-exit-code','1',
                      '--python',('"' + $probe + '"'))
            $processArgs = @{
                FilePath = $exe
                ArgumentList = $args
                PassThru = $true
                RedirectStandardOutput = Join-Path $dir 'dense.stdout.log'
                RedirectStandardError = Join-Path $dir 'dense.stderr.log'
            }
            if ($MeasureNative) {
                $timer = [System.Diagnostics.Stopwatch]::StartNew()
                $p = Start-Process @processArgs
                $peak = $null
                try {
                    $null = $p.Handle
                    while (!$p.HasExited) {
                        try {
                            $p.Refresh()
                            $bytes = $p.PeakWorkingSet64
                            if ($bytes -gt 0 -and ($null -eq $peak -or $bytes -gt $peak)) {
                                $peak = $bytes
                            }
                        } catch [System.InvalidOperationException] {
                            # The process can exit between HasExited and the query.
                        }
                        $null = $p.WaitForExit(250)
                    }
                    $p.WaitForExit()
                    $exitCode = $p.ExitCode
                } finally {
                    $timer.Stop()
                    $p.Dispose()
                }
                [ordered]@{
                    elapsed_ms = $timer.ElapsedMilliseconds
                    sampled_peak_working_set_bytes = $peak
                    scope = 'whole child process including startup and fixture IO'
                    sampling_interval_ms = 250
                    exit_code = $exitCode
                } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dir 'native_process_metrics.json')
                if ($null -eq $exitCode -or $exitCode -ne 0) {
                    throw "Native exit missing or failed: $exitCode"
                }
            } else {
                $p = Start-Process @processArgs -Wait
                if ($p.ExitCode -ne 0) { throw "Native exit $($p.ExitCode)" }
            }
        }
        $log = Get-Content -LiteralPath (Join-Path $dir 'dense.stdout.log') -Raw
        $marker = switch ($Mode) {
            'repeat' {'AUDIT03_REPEAT_COMPLETE'}
            'save' {'AUDIT03_SAVE_CAPTURE_COMPLETE'}
            'savefault' {'AUDIT04_SAVEFAULT_COMPLETE'}
            'undofault' {'AUDIT04_UNDOFAULT_COMPLETE'}
            'reopen' {'T1536_REOPEN_COMPLETE'}
            default {'T15_FOLLOWUP_COMPLETE'}
        }
        if ($Name -eq 'E2_LAYER_REFUSAL') { $marker = 'AUDIT09_E2_CAPTURE_COMPLETE' }
        if ($Name -eq 'RECOVERY_FATAL') { $marker = 'RECOVERY_FATAL_COMPLETE' }
        if ($Name -eq 'RECOVERY_CONTROL') {
            $marker = 'RECOVERY_CONTROL_COMPLETE'
            if ($RecoveryEvaluator -and (!$log -or !$log.Contains('RECOVERY_EVALUATOR_TEMPLATE_COMPLETE'))) {
                throw 'Missing clean recovery evaluator template'
            }
        }
        if (!$log -or !$log.Contains($marker)) { throw "Missing $marker" }
        if ($SmoothJacobi -and $Name -in @('SHADOW_CONTROL','SHADOW_PARALLEL')) {
            $smooth = [regex]::Match($log, '(?s)T15_FOLLOWUP_CASE_BEGIN J07A\b.*?T15_FOLLOWUP_CASE_END J07A\b')
            if (!$smooth.Success -or $smooth.Value -notmatch '\[T1539_SMOOTH_JACOBI\] route=JACOBI samples=[1-9][0-9]* bytes=[1-9][0-9]*' -or
                $log.Contains('[T1539_SMOOTH_JACOBI] route=LEGACY_FALLBACK')) {
                throw 'Jacobi diagnostic route missing in J07A or legacy fallback encountered'
            }
        }
        if ($D4Batch -and $Name -in @('SHADOW_CONTROL','SHADOW_PARALLEL')) {
            $stderr = Get-Content -LiteralPath (Join-Path $dir 'dense.stderr.log') -Raw
            if ($stderr -and $stderr.Contains('T1539 D4 sidecar write failed')) {
                throw 'Native D4 sidecar write failed'
            }
            $trace = Join-Path $dir 'd4-batch.csv'
            $d4Dabs = & (Join-Path $tests 'validate_t1539_d4_trace.ps1') -Path $trace -Lifetime:$D4Lifetime
            Write-Host "D4 validated dabs: $d4Dabs"
        }
        $status[$Name] = @{status='COMPLETED';threads=$Threads;ordered=$Ordered;native_ray=$NativeRay;input_sha256=$inputHash}
        if ($d4Dabs) { $status[$Name]['d4_dabs'] = $d4Dabs }
    } catch {
        $message=$_.ToString()
        $status[$Name] = @{status='FAILED_OR_PARTIAL';error=$message;threads=$Threads;ordered=$Ordered;native_ray=$NativeRay;input_sha256=$inputHash}
        $message | Set-Content (Join-Path $dir 'error.txt')
        Write-Warning "$Name : $message"
    } finally {
        $status | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $reports 'phase_status.json')
    }
    if ((Get-FileHash -LiteralPath $InputFile -Algorithm SHA256).Hash -ne $inputHash) { throw 'Phase input modified' }
    Assert-Identity
}
function Invoke-Comparator([string]$Name,[string[]]$PythonArgs,[string]$Marker) {
    Assert-Identity
    $stdout = Join-Path $reports ($Name + '.stdout.log')
    $stderr = Join-Path $reports ($Name + '.stderr.log')
    $cmd = @('--background','--factory-startup','--python-exit-code','1',
             '--python',('"' + $compare + '"'),'--') + $PythonArgs
    $p = Start-Process -FilePath $exe -ArgumentList $cmd -Wait -PassThru `
        -RedirectStandardOutput $stdout -RedirectStandardError $stderr
    $log = Get-Content -LiteralPath $stdout -Raw
    if ($p.ExitCode -ne 0 -or !$log -or !$log.Contains($Marker)) {
        throw "$Name failed (exit $($p.ExitCode)); read $stdout and $stderr"
    }
    Assert-Identity
}
try {
    Assert-Identity
    if ($ReuseBinaryFromCampaign) {
        # Only reuse when the original native revision and the current
        # test checkout differ exclusively in test scripts/documentation.
        $reuse = Get-Content -LiteralPath (Join-Path $ReuseBinaryFromCampaign 'identity.json') -Raw | ConvertFrom-Json
        $nativeSource = [string]$reuse.binary_source_head
        if ($nativeSource -cnotmatch '^[0-9a-f]{40}$' -or
            $reuse.source_head -cne $nativeSource -or
            $reuse.fixture_sha256 -cne $fixtureHash -or
            $reuse.binary_sha256 -notmatch '^[0-9a-fA-F]{64}$') {
            throw 'Invalid reuse manifest'
        }
        git -C $SourceDirectory merge-base --is-ancestor $nativeSource $ExpectedCommit
        if ($LASTEXITCODE -ne 0) { throw 'Native source not an ancestor of test checkout' }
        $changed = @(git -C $SourceDirectory diff --name-only $nativeSource $ExpectedCommit)
        if ($LASTEXITCODE -ne 0 -or @($changed | Where-Object {
            $_ -notmatch '^doc/sculpt_extended/(tests/[^/]+\.(py|ps1)|[^/]+\.md)$'
        }).Count) { throw 'Native source changed; rebuild required' }
        $exe = (Resolve-Path -LiteralPath $reuse.binary).Path
        $binaryHash = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
        if ($binaryHash -ne $reuse.binary_sha256) { throw 'Reused binary hash mismatch' }
        Write-Host "=== REUSE VERIFIED NATIVE BINARY $nativeSource ===" -ForegroundColor Cyan
    } else {
        Write-Host '=== ONE AUDIT04 NATIVE BUILD ===' -ForegroundColor Cyan
        & (Join-Path $tests 'build_and_run_t12_candidate.ps1') -Root $reports `
            -BuildDirectory $BuildDirectory -InstallDirectory $install -Fixture $Fixture -BuildOnly -SkipWintab
        $binaryHash = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
    }
    [ordered]@{source_head=$nativeSource;binary_source_head=$nativeSource;
        test_source_head=$ExpectedCommit;reused_binary=[bool]$ReuseBinaryFromCampaign;
        binary=$exe;binary_sha256=$binaryHash;
        fixture=$Fixture;fixture_sha256=$fixtureHash;previous=$Previous;
        previous_flags_sha256=$baseFlagsHash;previous_native_flags_sha256=$nativeFlagsHash;
        probe_sha256=(Get-FileHash -LiteralPath $probe -Algorithm SHA256).Hash;
        comparator_sha256=(Get-FileHash -LiteralPath $compare -Algorithm SHA256).Hash;
        raw_directory=$raw;modules=(@($Modules) + @(if ($RecoveryFatal) {'recoveryfatal'}))} |
        ConvertTo-Json -Depth 5 | Set-Content (Join-Path $reports 'identity.json')
    # Never depend on host Python/numpy or PowerShell stderr semantics.
    Invoke-Comparator 'preflight' @('--expected-native-hash',$nativeSource,'--self-test') 'AUDIT03_COMPARATOR_SELFTEST_PASS'
    $status['PREFLIGHT'] = @{status='COMPLETED';native_source=$nativeSource}
    $status | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $reports 'phase_status.json')
    if ($Audit08) {
        $dir = Join-Path $reports 'MEMFILE_LATE'
        New-Item -ItemType Directory -Path $dir | Out-Null
        $undoProbe = Join-Path $tests 't1539_memfile_late_native.py'
        $undoLog = Join-Path $dir 'dense.stdout.log'
        $undoErr = Join-Path $dir 'dense.stderr.log'
        $status['MEMFILE_LATE'] = @{status='STARTED';driver_sha256=(Get-FileHash -LiteralPath $undoProbe -Algorithm SHA256).Hash}
        try {
            Set-Flags @{'BLENDER_T1539_MEMFILE_LATE_FIXTURE'='1'} {
                $args = @('--factory-startup','--python-exit-code','1','--python',('"' + $undoProbe + '"'))
                $p = Start-Process -FilePath $exe -ArgumentList $args -PassThru -Wait -RedirectStandardOutput $undoLog -RedirectStandardError $undoErr
                if ($p.ExitCode -ne 0) { throw "MemFile native exit $($p.ExitCode)" }
            }
            $log = Get-Content -LiteralPath $undoLog -Raw
            if (!$log -or !$log.Contains('T1539_MEMFILE_LATE_NATIVE_COMPLETE')) {
                throw 'Missing native MemFile completion'
            }
            foreach ($mode in @(0,1)) {
                $pattern = '(?m)^\[T1539_MEMFILE_LATE\] result=PASS (?=[^\r\n]*\bmatches=[1-9]\d*\b)(?=[^\r\n]*\bhistory_exact=1\b)[^\r\n]*\beditor_limits=' + $mode + '\b'
                if ([regex]::Matches($log, $pattern).Count -ne 1) {
                    throw "Missing or duplicate native MemFile PASS for editor_limits=$mode"
                }
            }
            $status['MEMFILE_LATE'].status = 'COMPLETED'
        } catch {
            $status['MEMFILE_LATE'].status = 'FAILED_OR_PARTIAL'
            $status['MEMFILE_LATE'].error = $_.ToString()
            Write-Warning $_.ToString()
        }
        Assert-Identity
    }
    if ($Audit08 -or $RecoveryRetest) {
        $ccgProbe = Join-Path $tests 't1539_ccg_build_native.py'
        foreach ($case in @('control','early','late')) {
            Assert-Identity
            $name = 'CCG_BUILD_' + $case.ToUpperInvariant()
            $dir = Join-Path $reports $name
            New-Item -ItemType Directory -Path $dir | Out-Null
            $stdout = Join-Path $dir 'dense.stdout.log'
            $stderr = Join-Path $dir 'dense.stderr.log'
            $status[$name] = @{status='STARTED';driver_sha256=(Get-FileHash -LiteralPath $ccgProbe -Algorithm SHA256).Hash}
            try {
                Set-Flags @{'T1539_AUDIT08_CCG_FIXTURE'='1';'BLENDER_T1539_CCG_BUILD_FAULT'=$case} {
                    $args = @('--factory-startup','--python-exit-code','1','--python',('"' + $ccgProbe + '"'))
                    $p = Start-Process -FilePath $exe -ArgumentList $args -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
                    # Retain the process handle before a timed wait.
                    $null = $p.Handle
                    if (!$p.WaitForExit(120000)) {
                        $p.Kill()
                        throw 'CCG fixture exceeded 120 seconds'
                    }
                    $p.WaitForExit()
                    $exitCode = $p.ExitCode
                    if ($null -eq $exitCode -or $exitCode -ne 0) {
                        throw "CCG fixture native exit unavailable or nonzero: $exitCode"
                    }
                }
                $out = Get-Content -LiteralPath $stdout -Raw
                $err = Get-Content -LiteralPath $stderr -Raw
                & (Join-Path $tests 'validate_t1539_audit08.ps1') -Log ([string]$out) -ErrorLog ([string]$err) -Case $case
                $status[$name].status = 'COMPLETED'
            } catch {
                $status[$name].status = 'FAILED_OR_PARTIAL'
                $status[$name].error = $_.ToString()
                Write-Warning $_.ToString()
            }
        }
        Assert-Identity
    }
    foreach ($module in ($Modules | Select-Object -Unique)) {
        switch ($module) {
            'repeat' {
                Invoke-Phase 'AUTO_A' 'repeat' 'OFF' 0 $false $false
                Invoke-Phase 'AUTO_B' 'repeat' 'OFF' 0 $false $false
                Invoke-Phase 'SERIAL_A' 'repeat' 'OFF' 1 $false $false
                Invoke-Phase 'SERIAL_B' 'repeat' 'OFF' 1 $false $false
                Invoke-Phase 'ORDERED_A' 'repeat' 'OFF' 0 $true $false
                Invoke-Phase 'ORDERED_B' 'repeat' 'OFF' 0 $true $false
            }
            'repro' {
                Invoke-Phase 'REPRO_LEGACY' 'repro' 'OFF' 0 $true $false 'full' 'repro'
                Invoke-Phase 'REPRO_NATIVE' 'repro' 'OFF' 0 $true $true 'full' 'repro'
            }
            'save' {
                foreach ($writer in @('OFF','VERIFY')) {
                    $name = "SAVE_$writer"
                    Invoke-Phase $name 'save' $writer 0 $true $true 'pilot' 'persistence' 'export'
                    $export = Join-Path $reports $name
                    $saved = Join-Path $export 'T1536_roundtrip.blend'
                    if ((Test-Path -LiteralPath $saved) -and (Test-Path -LiteralPath (Join-Path $export 't1536_export.json'))) {
                        Invoke-Phase ($name+'_REOPEN') 'reopen' 'OFF' 0 $true $false '' '' 'reopen' $saved $export
                    }
                }
            }
            'coverage' {
                Invoke-Phase 'COVERAGE' 'coverage' 'VERIFY' 0 $true $true 'pilot' 'transaction'
            }
            'shadow' {
                Invoke-Phase 'SHADOW' 'coverage' 'VERIFY' 0 $true $true 'clay' 'core'
            }
            'fault' {
                Invoke-Phase 'FAULT' 'coverage' 'VERIFY' 0 $true $true 'pilot' 'transaction'
            }
            'rollback' {
                Invoke-Phase 'ROLLBACK' 'coverage' 'ROLLBACK' 0 $true $true 'pilot' 'transaction'
            }
            'savefault' {
                Invoke-Phase 'SAVEFAULT' 'savefault' 'OFF' 0 $true $true
                Invoke-Phase 'SAVEFAULT_CONTROL' 'savefault' 'OFF' 0 $true $true
            }
            'undofault' {
                Invoke-Phase 'UNDOFAULT' 'undofault' 'OFF' 0 $true $true
            }
            'parallel' {
                Invoke-Phase 'SHADOW_CONTROL' 'coverage' 'VERIFY' 0 $true $true 'clay' 'core'
                Invoke-Phase 'SHADOW_PARALLEL' 'coverage' 'VERIFY' 0 $true $true 'clay' 'core'
            }
            'sparsecoverage' {
                Invoke-Phase 'SPARSE_COVERAGE' 'coverage' 'VERIFY' 0 $true $true 'clay' 'core'
            }
        }
    }
    if ($Audit09) {
        Invoke-Phase 'E2_LAYER_REFUSAL' 'coverage' 'OFF' 0 $true $true
        if ($status['E2_LAYER_REFUSAL'].status -ne 'COMPLETED') {
            throw 'AUDIT09 E2 native fixture did not complete'
        }
        $e2 = Join-Path $reports 'E2_LAYER_REFUSAL'
        # Use the pinned Blender Python interpreter, as for the other validators.
        $e2Validator = Join-Path $tests 'validate_t1539_audit09_e2.py'
        $e2Args = @('--background','--factory-startup','--python-exit-code','1',
            '--python',('"' + $e2Validator + '"'),'--','--log',
            ('"' + (Join-Path $e2 'dense.stdout.log') + '"'),'--capture',
            ('"' + (Join-Path $e2 'audit09_e2.json') + '"'),'--build',
            ((Get-Content -LiteralPath (Join-Path $e2 'audit09_e2.json') -Raw | ConvertFrom-Json).build_hash),
            '--output',('"' + (Join-Path $e2 'validation.json') + '"'))
        $capture = Get-Content -LiteralPath (Join-Path $e2 'audit09_e2.json') -Raw | ConvertFrom-Json
        if ($capture.build_hash -notmatch '^[0-9a-f]{7,40}$' -or !$nativeSource.StartsWith($capture.build_hash)) {
            throw 'E2 build mismatch'
        }
        $p = Start-Process -FilePath $exe -ArgumentList $e2Args -PassThru -Wait `
            -RedirectStandardOutput (Join-Path $e2 'validation.stdout.log') `
            -RedirectStandardError (Join-Path $e2 'validation.stderr.log')
        $validated = Get-Content -LiteralPath (Join-Path $e2 'validation.json') -Raw | ConvertFrom-Json
        if ($p.ExitCode -ne 0 -or $validated.result -ne 'PASS_E2_REFUSAL_DIAGNOSTIC' -or
            $validated.mask_write_epoch_advanced -isnot [bool] -or !$validated.mask_write_epoch_advanced -or
            $validated.refused_epochs_unchanged -isnot [bool] -or !$validated.refused_epochs_unchanged) {
            throw 'AUDIT09 E2 independent gate refused'
        }
        $status['E2_LAYER_REFUSAL'].validated = $true
    }
    if ($RecoveryFatal) {
        Invoke-Phase 'RECOVERY_FATAL' 'coverage' 'VERIFY' 0 $true $true 'pilot' 'transaction'
        if ($status['RECOVERY_FATAL'].status -eq 'COMPLETED') {
            Invoke-Phase 'RECOVERY_CONTROL' 'coverage' 'VERIFY' 0 $true $true 'pilot' 'transaction'
        }
    }
    Invoke-Comparator 'numeric_compare' @('--raw',('"' + $raw + '"'),
        '--reports',('"' + $reports + '"'),'--output',
        ('"' + (Join-Path $reports 'AUDIT03_NUMERIC.json') + '"')) 'AUDIT03_COMPARATOR_RESULT_COMPLETE'
    $status['NUMERIC_COMPARE'] = @{status='COMPLETED'}
    $status | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $reports 'phase_status.json')
    # The independent validator is also run through Blender Python; it
    # reports incomplete/refused modules explicitly, never implies release.
    Invoke-Comparator 'audit04_gate' @('--audit04','--raw',('"' + $raw + '"'),
        '--reports',('"' + $reports + '"'),'--output',
        ('"' + (Join-Path $reports 'AUDIT04_VALIDATION.json') + '"')) 'AUDIT04_VALIDATION_COMPLETE'
    if ($RecoveryEvaluator) {
        $gate = Get-Content -LiteralPath (Join-Path $reports 'AUDIT04_VALIDATION.json') -Raw | ConvertFrom-Json
        if ($gate.phases.RECOVERY_FATAL.result -ne 'PASS_DIAGNOSTIC' -or
            $gate.phases.RECOVERY_FATAL.detached_replay.result -ne 'PASS_DETACHED_REPLAY' -or
            $null -eq $gate.phases.RECOVERY_FATAL.template_save_reconstruction) {
            $status['RECOVERY_EVALUATOR'] = @{status='BLOCKED';reason='Detached recovery gate not passed'}
            throw 'Cannot run evaluator on unverified detached recovery'
        }
        Assert-Identity
        $dir = Join-Path $reports 'RECOVERY_EVALUATOR'
        New-Item -ItemType Directory -Path $dir | Out-Null
        $template = Join-Path $raw 'RECOVERY_CONTROL\recovery-template.blend'
        $templateHash = (Get-FileHash -LiteralPath $template -Algorithm SHA256).Hash
        $driver = Join-Path $tests 't1539_recovery_evaluator_native.py'
        $flags = New-Flags 'RECOVERY_EVALUATOR' 'coverage' 'OFF' $true $true '' '' ''
        $flags['BLENDER_T1539_RECOVERY_EVALUATOR_FIXTURE'] = '1'
        $flags['T1539_RECOVERY_EVALUATOR_CAMPAIGN'] = $reports
        $flags['T1539_RECOVERY_EVALUATOR_RAW'] = $raw
        $flags['BLENDER_MULTIRES_GEOMETRY_PROBE_T151'] = '0'
        $flags | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $dir 'flags.json')
        $status['RECOVERY_EVALUATOR'] = @{status='STARTED';input_sha256=$templateHash;driver_sha256=(Get-FileHash -LiteralPath $driver -Algorithm SHA256).Hash}
        try {
            Set-Flags $flags {
                $cmd = @('--factory-startup',('--threads'),'0',('"' + $template + '"'),
                         '--python-exit-code','1','--python',('"' + $driver + '"'))
                $p = Start-Process -FilePath $exe -ArgumentList $cmd -Wait -PassThru `
                    -RedirectStandardOutput (Join-Path $dir 'dense.stdout.log') `
                    -RedirectStandardError (Join-Path $dir 'dense.stderr.log')
                if ($p.ExitCode -ne 0) { throw "Recovery evaluator native exit $($p.ExitCode)" }
            }
            $log = Get-Content -LiteralPath (Join-Path $dir 'dense.stdout.log') -Raw
            $result = Get-Content -LiteralPath (Join-Path $dir 'evaluator.json') -Raw | ConvertFrom-Json
            $partialMasks = $result.metrics.partially_masked_before
            $fullMasks = $result.metrics.fully_masked_before
            $expectedMaskStatus = if ($partialMasks -gt 0 -and $fullMasks -gt 0) {
                'PASS_EXACT_COMPARISON'
            } else { 'NOT_TESTED' }
            if (($partialMasks -isnot [int] -and $partialMasks -isnot [long]) -or
                ($fullMasks -isnot [int] -and $fullMasks -isnot [long]) -or
                $partialMasks -lt 0 -or $fullMasks -lt 0 -or
                !$log.Contains('T1539_RECOVERY_EVALUATOR_COMPLETE') -or
                $result.result -ne 'PASS_FRESH_EVALUATOR' -or
                $result.build_hash -notmatch '^[0-9a-f]{7,40}$' -or
                !$nativeSource.StartsWith($result.build_hash) -or
                $result.template_sha256 -ne $templateHash -or
                $result.metrics.exact_geometry -isnot [bool] -or !$result.metrics.exact_geometry -or
                $result.metrics.exact_protection -isnot [bool] -or !$result.metrics.exact_protection -or
                $result.production_authority -isnot [bool] -or $result.production_authority -or
                $result.native_owner_replaced -isnot [bool] -or $result.native_owner_replaced -or
                $result.channels.geometry -ne 'PASS_EXACT' -or
                $result.channels.mask -cne $expectedMaskStatus -or
                $result.channels.visibility -ne 'NOT_TESTED' -or
                $result.channels.polypaint -ne 'NOT_TESTED' -or
                $result.channels.face_sets -ne 'NOT_TESTED' -or
                $result.channels.fresh_sculpt_session -ne 'NOT_TESTED' -or
                $result.candidate_sha256 -ne $gate.phases.RECOVERY_FATAL.detached_replay.candidate_sha256) {
                throw 'Recovery evaluator result missing or wrong identity'
            }
            $status['RECOVERY_EVALUATOR'].status = 'COMPLETED'
        } catch {
            $status['RECOVERY_EVALUATOR'].status = 'FAILED_OR_PARTIAL'
            $status['RECOVERY_EVALUATOR'].error = $_.ToString()
            throw
        } finally {
            if ((Get-FileHash -LiteralPath $template -Algorithm SHA256).Hash -ne $templateHash) {
                $status['RECOVERY_EVALUATOR'].status = 'FAILED_OR_PARTIAL'
                throw 'Recovery evaluator template was modified'
            }
        }
        Assert-Identity
    }
    if ($Audit09) {
        $phase = 'RECOVERY_EVALUATOR_MASKED'
        $dir = Join-Path $reports $phase
        New-Item -ItemType Directory -Path $dir | Out-Null
        $flags = New-Flags $phase 'coverage' 'OFF' $true $true '' '' ''
        $flags['BLENDER_T1539_RECOVERY_EVALUATOR_FIXTURE'] = '1'
        $flags['T1539_RECOVERY_MASKED_FIXTURE'] = '1'
        $flags['T1539_RECOVERY_EVALUATOR_CAMPAIGN'] = $reports
        $flags['T1539_RECOVERY_EVALUATOR_RAW'] = $raw
        $flags['BLENDER_MULTIRES_GEOMETRY_PROBE_T151'] = '0'
        $flags | ConvertTo-Json -Depth 4 | Set-Content (Join-Path $dir 'flags.json')
        $status[$phase] = @{status='STARTED';input_sha256=$templateHash;driver_sha256=(Get-FileHash -LiteralPath $driver -Algorithm SHA256).Hash}
        try {
            Set-Flags $flags {
                $cmd = @('--factory-startup','--threads','0',('"' + $template + '"'),
                         '--python-exit-code','1','--python',('"' + $driver + '"'))
                $p = Start-Process -FilePath $exe -ArgumentList $cmd -Wait -PassThru `
                    -RedirectStandardOutput (Join-Path $dir 'dense.stdout.log') `
                    -RedirectStandardError (Join-Path $dir 'dense.stderr.log')
                if ($p.ExitCode -ne 0) { throw "Masked evaluator native exit $($p.ExitCode)" }
            }
            $log = Get-Content -LiteralPath (Join-Path $dir 'dense.stdout.log') -Raw
            $result = Get-Content -LiteralPath (Join-Path $dir 'evaluator.json') -Raw | ConvertFrom-Json
            if ($result.result -ne 'PASS_FRESH_EVALUATOR' -or !$log.Contains('T1539_RECOVERY_MASKED_EVALUATOR_COMPLETE') -or
                $result.masked_fixture -isnot [bool] -or !$result.masked_fixture -or
                $result.metrics.samples -ne 25958400 -or
                $result.metrics.partially_masked_before -le 0 -or $result.metrics.fully_masked_before -le 0 -or
                ($result.metrics.partially_masked_before + $result.metrics.fully_masked_before) -ge $result.metrics.samples -or
                $result.metrics.exact_geometry -isnot [bool] -or !$result.metrics.exact_geometry -or
                $result.metrics.exact_protection -isnot [bool] -or !$result.metrics.exact_protection -or
                $result.channels.mask -ne 'PASS_EXACT_COMPARISON' -or
                $result.channels.visibility -ne 'NOT_TESTED' -or $result.channels.polypaint -ne 'NOT_TESTED' -or
                $result.channels.face_sets -ne 'NOT_TESTED' -or $result.channels.fresh_sculpt_session -ne 'NOT_TESTED' -or
                $result.production_authority -isnot [bool] -or $result.production_authority -or
                $result.native_owner_replaced -isnot [bool] -or $result.native_owner_replaced -or
                $result.template_sha256 -ne $templateHash -or $result.build_hash -notmatch '^[0-9a-f]{7,40}$' -or
                !$nativeSource.StartsWith($result.build_hash) -or
                $result.candidate_sha256 -ne $gate.phases.RECOVERY_FATAL.detached_replay.candidate_sha256) {
                throw 'Masked evaluator incomplete or wrong identity'
            }
            $status[$phase].status = 'COMPLETED'
        } catch {
            $status[$phase].status = 'FAILED_OR_PARTIAL'
            $status[$phase].error = $_.ToString()
            throw
        } finally {
            if ((Get-FileHash -LiteralPath $template -Algorithm SHA256).Hash -ne $templateHash) {
                $status[$phase].status = 'FAILED_OR_PARTIAL'
                throw 'Masked evaluator modified input template'
            }
        }
        Assert-Identity
    }
    if ($Audit08 -or $RecoveryRetest) {
        $gate = Get-Content -LiteralPath (Join-Path $reports 'AUDIT04_VALIDATION.json') -Raw | ConvertFrom-Json
        & (Join-Path $tests 'validate_t1539_audit08.ps1') -Gate $gate -Modules ($Modules + 'recoveryfatal')
        $requiredPhases = @('RECOVERY_EVALUATOR','CCG_BUILD_CONTROL','CCG_BUILD_EARLY','CCG_BUILD_LATE')
        if ($Audit08) { $requiredPhases += 'MEMFILE_LATE' }
        if ($Audit09) { $requiredPhases += @('E2_LAYER_REFUSAL','RECOVERY_EVALUATOR_MASKED') }
        foreach ($phase in $requiredPhases) {
            if ($status[$phase].status -cne 'COMPLETED') {
                throw "AUDIT08 phase failed or incomplete: $phase"
            }
        }
        if ($Audit08) {
            Write-Host 'AUDIT08_AUTOMATED_DIAGNOSTICS_PASS'
            if ($Audit09) { Write-Host 'AUDIT09_SELECTED_DIAGNOSTICS_PASS' }
        } else {
            Write-Host 'AUDIT08_RECOVERY_RETEST_PASS'
        }
    }
} catch {
    ($_ | Format-List * -Force | Out-String) + "`nException:`n" +
        $_.Exception.ToString() + "`nScript stack:`n" + $_.ScriptStackTrace |
        Set-Content (Join-Path $reports 'campaign_error.txt')
    throw
} finally {
    $status | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $reports 'phase_status.json')
    Get-ChildItem $reports -Recurse -File -Filter 'dense.stdout.log' |
        Select-String -Pattern '\[AUDIT03_|\[T1539_|\[T1538_|\[T1535_|\[T1534_|AUDIT03_CAPTURE_COMPLETE|AUDIT03_REPEAT_COMPLETE|AUDIT03_SAVE_CAPTURE_COMPLETE|T1536_REOPEN_COMPLETE' |
        Out-File (Join-Path $reports 'AUDIT03_DIAGNOSTICS.txt') -Encoding UTF8
    Write-Host "REPORTS: $reports" -ForegroundColor Yellow
    Write-Host "RAW SURFACES (retain locally; do not archive): $raw" -ForegroundColor Yellow
}
