[CmdletBinding()]
param(
    [string]$Root = 'C:\BlenderDev',
    [string]$SourceDirectory = 'C:\BlenderDev\blender-t15-20261202_215757',
     [string]$Fixture = 'C:\BlenderDev\PP08_L7_FIXTURE.blend',
    [Parameter(Mandatory=$true)][string]$ExpectedCommit,
    [string]$ReuseCampaign = 'C:\BlenderDev\T1534_T1537_CAMPAIGN_20261203_145640',
    [ValidateSet('core','mask','hide','combined','transaction','persistence','bench','repro')]
    [string[]]$Modules = @('core','mask','hide','combined','transaction','persistence','bench')
)

$ErrorActionPreference = 'Stop'
if ($env:T13_PERSISTENCE_PHASE) { throw 'T13 must remain inactive' }
if ($env:BLENDER_MULTIRES_REGION_WRITER_T1534 -and
    $env:BLENDER_MULTIRES_REGION_WRITER_T1534 -ne 'OFF') {
    throw 'Clear inherited experimental writer mode before the campaign'
}
$fixtureHash = '7DB6B2DF0198F418BB0568BCE3272B220859A28D569F585A6939D21AA3886FD4'
foreach ($p in @($SourceDirectory,$Fixture,$ReuseCampaign)) {
    if (!(Test-Path -LiteralPath $p)) { throw "Missing $p" }
}
if ((Get-FileHash -LiteralPath $Fixture -Algorithm SHA256).Hash -ne $fixtureHash) {
    throw 'Incorrect original L7 fixture'
}
$head = (git -C $SourceDirectory rev-parse HEAD)
if ($LASTEXITCODE -ne 0 -or $head -ne $ExpectedCommit) {
    throw "Unexpected source HEAD $head"
}
$dirty = @(git -C $SourceDirectory status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $dirty.Count) { throw 'Tracked source is not clean' }
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$reports = Join-Path $Root "T1534_T1537_FIX02_CAMPAIGN_$stamp"
New-Item -ItemType Directory -Path $reports | Out-Null
$tests = Join-Path $SourceDirectory 'doc\sculpt_extended\tests'
$validator = Join-Path $tests 'validate_t1534_t1537_fix02.py'
$probe = Join-Path $tests 'v17_dense_mask_probe.py'
$exe = $null
$binaryHash = $null
$binarySource = $ExpectedCommit
$status = @()
if (!$ReuseCampaign) { throw 'FIX02 requires the original compiled campaign' }
if ($ReuseCampaign) {
    $old = Get-Content -LiteralPath (Join-Path $ReuseCampaign 'identity.json') -Raw | ConvertFrom-Json
    $binarySource = '59c39fb26c8d3f5d83ccc61ecba46dc0692de397'
    if ($old.source_head -ne $binarySource -or $old.fixture_sha256 -ne $fixtureHash -or
        $old.binary_sha256 -ne '48B6BFEAE321A689E91C1F05BB55EA94F136DD015F687AB9C753CB20AC5DF59D') {
        throw 'Prior campaign identity does not match the compiled FIX01 base'
    }
    # Reuse only if all changed paths are explicitly test-only. Never infer
    # native equivalence from build hash alone.
    $changed = @(git -C $SourceDirectory diff --name-only $binarySource $ExpectedCommit)
    if ($LASTEXITCODE -ne 0) { throw 'Cannot compare binary source and test source' }
    $allowed = @(
        'doc/sculpt_extended/tests/v17_dense_mask_probe.py',
        'doc/sculpt_extended/tests/run_t1534_t1537_campaign.ps1',
        'doc/sculpt_extended/tests/validate_t1534_t1537_campaign.py',
        'doc/sculpt_extended/T1534_T1537_FIX01.md',
        'doc/sculpt_extended/AUDIT01_T12_T1537_FIX02_2026-12-03.md',
        'doc/sculpt_extended/AUDIT02_T1534_T1537_FIX02.md',
        'doc/sculpt_extended/tests/run_t1534_t1537_fix02.ps1',
        'doc/sculpt_extended/tests/validate_t1534_t1537_fix02.py',
        '.github/workflows/t1534-region-transaction.yml'
    )
    if (!$changed.Count -or @($changed | Where-Object { $_ -notin $allowed }).Count) {
        throw "Unexpected binary/test source diff: $changed"
    }
    $exe = [string]$old.binary
    if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Missing prior executable: $exe" }
    $binaryHash = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
    if ($binaryHash -ne $old.binary_sha256) { throw 'Prior binary hash mismatch' }
}

function Assert-Identity {
    if ((git -C $SourceDirectory rev-parse HEAD) -ne $ExpectedCommit -or $LASTEXITCODE -ne 0) {
        throw 'Source commit changed'
    }
    $tracked = @(git -C $SourceDirectory status --porcelain --untracked-files=no)
    if ($LASTEXITCODE -ne 0 -or $tracked.Count) { throw 'Tracked source changed' }
    if ((Get-FileHash -LiteralPath $Fixture -Algorithm SHA256).Hash -ne $fixtureHash) {
        throw 'Original fixture changed'
    }
    if ($binaryHash -and (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash -ne $binaryHash) {
        throw 'Installed binary changed'
    }
}

function Invoke-ScopedFlags([hashtable]$Flags, [scriptblock]$Action) {
    $saved = @{}
    try {
        foreach ($k in $Flags.Keys) {
            $saved[$k] = [Environment]::GetEnvironmentVariable($k,'Process')
            [Environment]::SetEnvironmentVariable($k,$Flags[$k],'Process')
        }
        & $Action
    } finally {
        foreach ($k in $saved.Keys) {
            [Environment]::SetEnvironmentVariable($k,$saved[$k],'Process')
        }
    }
}

 function New-PhaseFlags([string]$Mode, [string]$Profile, [bool]$Export, [bool]$Audit, [string]$Module = '') {
    $active = $Mode -ne 'OFF'
    return @{
        BLENDER_MULTIRES_REGION_WRITER_T1534 = $Mode
        BLENDER_MULTIRES_REGION_BENCHMARK_T1537 = '1'
        BLENDER_MULTIRES_GEOMETRY_PROBE_T151 = '1'
        BLENDER_MULTIRES_SEAM_PRODUCER_T1531 = '1'
        BLENDER_MULTIRES_DEPENDENCY_PROBE_T1532 = '0'
        BLENDER_MULTIRES_REGION_PLAN_T1532 = '0'
        BLENDER_MULTIRES_REGION_INDEX_T1533 = $(if ($active) {'1'} else {'0'})
        BLENDER_MULTIRES_REGION_INDEX_AUDIT_T1533 = $(if ($Audit) {'1'} else {'0'})
        BLENDER_MULTIRES_REGION_EXPANSION_T1533 = '0'
        BLENDER_MULTIRES_REGION_PAYLOAD_T1533 = '0'
        BLENDER_MULTIRES_REGION_CACHE_T1533C = $(if ($active) {'1'} else {'0'})
        BLENDER_MULTIRES_REGION_SHARING_T1533C = '0'
        BLENDER_MULTIRES_REGION_NUMERIC_T1533C = '0'
        BLENDER_MULTIRES_REGION_PREFLIGHT_T1533C = '0'
        BLENDER_MULTIRES_JOURNAL_BASELINE_T15 = $(if ($active) {'1'} else {'0'})
        BLENDER_MULTIRES_JOURNAL_SEAMS_T153 = $(if ($Audit) {'1'} else {'0'})
        BLENDER_MULTIRES_NATIVE_STAGE_T15 = '0'
        BLENDER_MULTIRES_NATIVE_CLEAN_AUDIT_T15 = $(if ($Audit) {'1'} else {'0'})
        BLENDER_MULTIRES_NATIVE_RECONSTRUCTION_T15 = '0'
        BLENDER_MULTIRES_NATIVE_SEAM_AUDIT_T15 = '0'
        BLENDER_MULTIRES_NATIVE_REBUILD_T15 = '0'
        T1534_CAMPAIGN_FIX01 = '0'
        T1534_CAMPAIGN_FIX02 = $Module
        T15_FOLLOWUP_CASES = $Profile
        T1532_DEPENDENCY_CASE = ''
        T1536_ROUNDTRIP_PHASE = $(if ($Export) {'export'} else {''})
        T1536_EXPORT_DIR = ''
        T13_PERSISTENCE_PHASE = ''
    }
}

function Invoke-MainPhase([string]$Name,[string]$Mode,[string]$Profile,[bool]$Export,[bool]$Audit,[string]$Module) {
    Assert-Identity
    $dir = Join-Path $reports $Name
    $flags = New-PhaseFlags $Mode $Profile $Export $Audit $Module
    $flags | ConvertTo-Json | Set-Content (Join-Path $reports ($Name + '_flags.json'))
    Write-Host "`n=== $Name ===" -ForegroundColor Cyan
    Invoke-ScopedFlags $flags {
        $params = @{
            Root=$reports; Exe=$exe; Fixture=$Fixture; DenseSmoke=$true
            DenseFaceSetSmoke=$true; FaceSetsAudit=$true; OracleT09=$true
            SharedT12=$true; FaceSetIDFlush=$true; NativeBaseKeepT12=$true
            SkipWintab=$true; OutputDirectory=$dir
        }
        if ($Audit) { $params.Profile=$true; $params.NativeBaseBoundaryAuditT12=$true }
        & (Join-Path $tests 'start_pp10_interactive.ps1') @params
    }
    Assert-Identity
}

function Invoke-Reopen([string]$Name) {
    Assert-Identity
    $exportDir = Join-Path $reports $Name
    $savedFile = Join-Path $exportDir 'T1536_roundtrip.blend'
    $meta = Get-Content (Join-Path $exportDir 't1536_export.json') -Raw | ConvertFrom-Json
    if (!(Test-Path -LiteralPath $savedFile) -or
        (Resolve-Path -LiteralPath $savedFile).Path -ne $meta.saved_file) {
        throw "$Name saved copy missing or mismatched"
    }
    $savedHash = (Get-FileHash -LiteralPath $savedFile -Algorithm SHA256).Hash
    $dir = Join-Path $reports ($Name + '_REOPEN')
    New-Item -ItemType Directory -Path $dir | Out-Null
    # Inherit the actual launcher flags, but disable every experimental writer
    # and direct all output to the isolated reopen directory.
    $flags = New-PhaseFlags 'OFF' '' $false $false
    $used = Get-Content (Join-Path $exportDir 'flags.json') -Raw | ConvertFrom-Json
    foreach ($p in $used.PSObject.Properties) {
        $flags[$p.Name] = if ($null -eq $p.Value) {$null} else {[string]$p.Value}
    }
    $flags['BLENDER_MULTIRES_REGION_WRITER_T1534'] = 'OFF'
    $flags['BLENDER_MULTIRES_REGION_BENCHMARK_T1537'] = '0'
    $flags['V17_DENSE_OUT'] = $dir
    $flags['BLENDER_SCULPT_COLD_START_LOG'] = $null
    $flags['BLENDER_MULTIRES_DRAW_PROFILE_LOG'] = $null
    $flags['BLENDER_SCULPT_POLYPAINT_V04_DIAGNOSTICS'] = '0'
    $flags['T1534_CAMPAIGN_FIX02'] = ''
    $flags['T1534_CAMPAIGN_FIX01'] = '0'
    $flags['T1536_ROUNDTRIP_PHASE'] = 'reopen'
    $flags['T1536_EXPORT_DIR'] = $exportDir
    $flags['T15_FOLLOWUP_CASES'] = ''
    $flags['T13_PERSISTENCE_PHASE'] = ''
    $flags | ConvertTo-Json | Set-Content (Join-Path $dir 'flags.json')
    Write-Host "`n=== ${Name}_REOPEN ===" -ForegroundColor Cyan
    Invoke-ScopedFlags $flags {
        $stdout = Join-Path $dir 'dense.stdout.log'
        $stderr = Join-Path $dir 'dense.stderr.log'
        $args = @('--factory-startup', ('"' + $savedFile + '"'), '--python-exit-code','1',
                  '--python', ('"' + $probe + '"'))
        $p = Start-Process -FilePath $exe -ArgumentList $args -Wait -PassThru `
            -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        if ($p.ExitCode -ne 0) { throw "Reopen failed ($($p.ExitCode)); logs: $dir" }
        $log = Get-Content -LiteralPath $stdout -Raw
        if (!$log -or !$log.Contains('T1536_REOPEN_COMPLETE') -or
            !(Test-Path (Join-Path $dir 't1536_reopen.json'))) {
            throw "Reopen evidence incomplete; logs: $dir"
        }
    }
    if ((Get-FileHash -LiteralPath $savedFile -Algorithm SHA256).Hash -ne $savedHash) {
        throw 'Reopened copy was modified on disk'
    }
    @{saved_file=$savedFile;sha256=$savedHash;binary_sha256=$binaryHash} |
        ConvertTo-Json | Set-Content (Join-Path $dir 'identity.json')
    Assert-Identity
}

# Every phase opens the same original .blend in a fresh process. A failure
# preserves its logs and cannot prevent unrelated tests, unless identity fails.
$phaseStatus = [ordered]@{}
function Invoke-Isolated([string]$Name,[string]$Mode,[string]$Profile,
                         [bool]$Export,[bool]$Audit,[string]$Module) {
    Assert-Identity
    try {
        Invoke-MainPhase $Name $Mode $Profile $Export $Audit $Module
        if ($Export) { Invoke-Reopen $Name }
        $phaseStatus[$Name] = @{status='COMPLETED'; module=$Module; mode=$Mode}
    } catch {
        $message = $_.ToString()
        $phaseStatus[$Name] = @{status='FAILED'; module=$Module; mode=$Mode; error=$message}
        $message | Set-Content (Join-Path $reports ($Name + '_error.txt'))
        Write-Warning "$Name failed: $message"
    } finally {
        $phaseStatus | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $reports 'phase_status.json')
    }
    # This is deliberately outside catch: contaminated source/binary/input
    # terminates the campaign, not just one phase.
    Assert-Identity
}

try {
    python $validator --self-test
    if ($LASTEXITCODE -ne 0) { throw 'FIX02 validator self-test failed' }
    [ordered]@{
        source_head=$ExpectedCommit; binary_source_head=$binarySource
        reuse_campaign=$ReuseCampaign; fix02=$true; modules=@($Modules)
        binary=$exe; binary_sha256=$binaryHash
        fixture=$Fixture; fixture_sha256=$fixtureHash
        validator_sha256=(Get-FileHash -LiteralPath $validator -Algorithm SHA256).Hash
        probe_sha256=(Get-FileHash -LiteralPath $probe -Algorithm SHA256).Hash
    } | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $reports 'identity.json')
    Assert-Identity
    foreach ($module in ($Modules | Select-Object -Unique)) {
        switch ($module) {
            'core' {
                Invoke-Isolated 'CORE_OFF' 'OFF' 'clay' $false $true 'core'
                Invoke-Isolated 'CORE_VERIFY' 'VERIFY' 'clay' $false $true 'core'
            }
            {$_ -in @('mask','hide','combined')} {
                $name = $module.ToUpperInvariant()
                Invoke-Isolated "${name}_OFF" 'OFF' 'pilot' $false $true $module
                Invoke-Isolated "${name}_VERIFY" 'VERIFY' 'pilot' $false $true $module
            }
            'repro' {
                Invoke-Isolated 'REPRO_OFF' 'OFF' 'full' $false $true 'repro'
                Invoke-Isolated 'REPRO_VERIFY' 'VERIFY' 'full' $false $true 'repro'
            }
            'transaction' {
                Invoke-Isolated 'ROLLBACK' 'ROLLBACK' 'pilot' $false $true 'transaction'
            }
            'persistence' {
                Invoke-Isolated 'PERSIST_OFF' 'OFF' 'pilot' $true $true 'persistence'
                Invoke-Isolated 'PERSIST_VERIFY' 'VERIFY' 'pilot' $true $true 'persistence'
            }
            'bench' {
                Invoke-Isolated 'BENCH_FULL' 'OFF' 'pilot' $false $false 'bench'
                Invoke-Isolated 'BENCH_REGION' 'BENCH' 'pilot' $false $false 'bench'
            }
        }
        python $validator $reports --output (Join-Path $reports 'FIX02_VALIDATION.json')
        # During the campaign the aggregate may be incomplete. Never use
        # validator exit status to suppress the next independent module.
    }
    python $validator $reports --output (Join-Path $reports 'FIX02_VALIDATION.json')
    if ($LASTEXITCODE -ne 0) {
        Write-Warning 'FIX02 diagnostic incomplete or failed; inspect all module results'
    }
} finally {
    $phaseStatus | ConvertTo-Json -Depth 5 | Set-Content (Join-Path $reports 'phase_status.json')
    Get-ChildItem $reports -Recurse -File -Filter 'dense.stdout.log' |
        Select-String -Pattern '\[T1534_|\[T1535_|\[T1537_|\[T15_NATIVE_STAGE\]|\[T15_NATIVE_CLEAN_AUDIT\]|T1536_|T1534_FIX02_DAB|T1534_FIX01_ATTEMPT' |
        Out-File (Join-Path $reports 'T1534_T1537_FIX02_DIAGNOSTICS.txt') -Encoding UTF8
    Write-Host "REPORTS: $reports" -ForegroundColor Yellow
}
