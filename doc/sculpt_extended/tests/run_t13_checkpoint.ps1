# Reuse the exact T12 accepted binary, with untracked pinned test scripts.
param(
    [string]$Root = 'C:\BlenderDev',
    [Parameter(Mandatory=$true)][string]$Exe,
    [Parameter(Mandatory=$true)][string]$Launcher,
    [Parameter(Mandatory=$true)][string]$Probe,
    [string]$Fixture = '',
    [ValidateSet('09','10','Persistence')][string[]]$Suite = @('09','10','Persistence')
)
$ErrorActionPreference = 'Stop'
if (!$Fixture) { $Fixture = Join-Path $Root 'PP08_L7_FIXTURE.blend' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
$Launcher = (Resolve-Path -LiteralPath $Launcher).Path
$Probe = (Resolve-Path -LiteralPath $Probe).Path
$Fixture = (Resolve-Path -LiteralPath $Fixture).Path
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$head = (& git -C $repo rev-parse HEAD)
if ($LASTEXITCODE -ne 0 -or !$head) { throw 'Cannot identify checkout' }
if ($head.Trim() -ne '130a1f6655fa68f753b19d283be44294147dd2df') { throw 'Expected accepted T12 source HEAD; do not pull or reset automatically' }
$dirty = @(& git -C $repo status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $dirty.Count) { throw 'Tracked checkout must be clean' }
$expected = '6F4BCFA2740D5FE9FA04F9AB3EF3D93816FDB7D2B9A51CDF18C8F391E9FA809E'
if ((Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash -ne $expected) { throw 'Not the accepted T12 binary' }
if (@($Suite | Select-Object -Unique).Count -ne $Suite.Count) { throw 'Duplicate suites' }
$dir = Join-Path $Root ('T13_Checkpoint_' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff'))
New-Item -ItemType Directory -Path $dir -ErrorAction Stop | Out-Null
$inputs = [ordered]@{}
foreach ($p in @($Exe,$Launcher,$Probe,$Fixture)) { $inputs[$p] = (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash }
$manifest = [ordered]@{ source_head=$head.Trim(); inputs=$inputs; selection=@($Suite); results=@(); complete=$false }
function Save-Report {
    $manifest | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $dir 't13_campaign.json') -Encoding UTF8
}
function Check-Inputs {
    foreach ($p in $inputs.Keys) {
        if ((Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash -ne $inputs[$p]) { throw "Input changed: $p" }
    }
    $now = (& git -C $repo rev-parse HEAD)
    if ($LASTEXITCODE -ne 0 -or !$now -or $now.Trim() -ne $manifest.source_head) { throw 'Checkout changed' }
    $changes = @(& git -C $repo status --porcelain --untracked-files=no)
    if ($LASTEXITCODE -ne 0 -or $changes.Count) { throw 'Tracked checkout changed' }
}
function Invoke-Persistence {
    $export = Join-Path $dir 'persistence_export'
    $reopen = Join-Path $dir 'persistence_reopen'
    $oldPhase = [Environment]::GetEnvironmentVariable('T13_PERSISTENCE_PHASE','Process')
    try {
        $env:T13_PERSISTENCE_PHASE = 'export'
        & $Launcher @common -DenseSmoke -DenseFaceSetSmoke -OracleT09 -SharedT12 -FaceSetIDFlush -NativeBaseKeepT12 -NativeBaseBoundaryAuditT12 -DenseProbeOverride $Probe -OutputDirectory $export
    } finally {
        [Environment]::SetEnvironmentVariable('T13_PERSISTENCE_PHASE',$oldPhase,'Process')
    }
    $saved = Join-Path $export 'T13_roundtrip.blend'
    $meta = Join-Path $export 't13_export.json'
    if (!(Test-Path -LiteralPath $saved -PathType Leaf) -or !(Test-Path -LiteralPath $meta -PathType Leaf)) { throw 'T13 export missing' }
    $savedHash = (Get-FileHash -LiteralPath $saved -Algorithm SHA256).Hash
    Check-Inputs
    New-Item -ItemType Directory -Path $reopen -ErrorAction Stop | Out-Null
    $flags = @{}
    (Get-Content -LiteralPath (Join-Path $export 'flags.json') -Raw | ConvertFrom-Json).PSObject.Properties | ForEach-Object { $flags[$_.Name] = $_.Value }
    $flags['V17_DENSE_OUT'] = $reopen
    $flags['T13_PERSISTENCE_PHASE'] = 'reopen'
    $flags['T13_EXPORT_DIR'] = $export
    $flags['T12_SHARED_CHANNEL_MATRIX'] = '0'
    $flags['BLENDER_MULTIRES_NATIVE_BASE_KEEP_CCG_T12'] = '0'
    $flags['BLENDER_MULTIRES_NATIVE_BASE_BOUNDARY_AUDIT_T12'] = '0'
    $flags['BLENDER_MULTIRES_MASK_PREFLIGHT_FAULT_T12'] = '0'
    $flags['BLENDER_SCULPT_COLD_START_LOG'] = Join-Path $reopen 'cold_start.log'
    $flags['BLENDER_MULTIRES_DRAW_PROFILE_LOG'] = Join-Path $reopen 'multires_draw.log'
    $prior = @{}
    foreach ($name in $flags.Keys) { $prior[$name] = [Environment]::GetEnvironmentVariable($name,'Process') }
    $flags | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $reopen 'flags.json') -Encoding UTF8
    try {
        foreach ($name in $flags.Keys) { [Environment]::SetEnvironmentVariable($name,$flags[$name],'Process') }
        $stdout = Join-Path $reopen 'reopen.stdout.log'
        $stderr = Join-Path $reopen 'reopen.stderr.log'
        $argsLine = @('--factory-startup', ('"' + $saved + '"'), '--python-exit-code','1','--python', ('"' + $Probe + '"'))
        $p = Start-Process -FilePath $Exe -ArgumentList $argsLine -Wait -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        if ((Get-FileHash -LiteralPath $saved -Algorithm SHA256).Hash -ne $savedHash) { throw 'Reopened file changed' }
        @{ saved_file=$saved; sha256=$savedHash; process_id=$p.Id; exit_code=$p.ExitCode } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $reopen 'reopen_provenance.json') -Encoding UTF8
        if ($p.ExitCode -ne 0) { throw "T13 reopen failed: $($p.ExitCode)" }
        $log = Get-Content -LiteralPath $stdout -Raw
        if (!$log -or !$log.Contains('T13_ROUNDTRIP_SUMMARY_PASS') -or !(Test-Path -LiteralPath (Join-Path $reopen 't13_reopen.json'))) { throw 'T13 missing summary roundtrip evidence' }
    } finally {
        foreach ($name in $flags.Keys) { [Environment]::SetEnvironmentVariable($name,$prior[$name],'Process') }
    }
}
$common = @{ Root=$Root; Exe=$Exe; Fixture=$Fixture; Profile=$true; FaceSetsAudit=$true; SkipWintab=$true }
Save-Report
foreach ($case in @('09','10','Persistence')) {
    if ($Suite -notcontains $case) { continue }
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $status = 'PASS'
    $detail = ''
    try {
        Check-Inputs
        switch ($case) {
            '09' { & $Launcher @common -DenseSmoke -DenseFaceSetSmoke -OracleT09 -QuadWriteShadow -OutputDirectory (Join-Path $dir '09_quad_shadow') }
            '10' { & $Launcher @common -DenseSmoke -CcgMemoryT11 -CcgOracleT11 -OutputDirectory (Join-Path $dir '10_ccg_memory') }
            'Persistence' { Invoke-Persistence }
        }
        Check-Inputs
    } catch { $status = 'FAIL'; $detail = $_.ToString() }
    finally {
        $watch.Stop()
        $manifest.results += [ordered]@{suite=$case; status=$status; detail=$detail; seconds=$watch.Elapsed.TotalSeconds}
        Save-Report
        Write-Host "T13_CHECKPOINT $case $status $detail"
    }
}
$manifest.complete = $true
Save-Report
Write-Host "T13 reports: $dir"
if (@($manifest.results | Where-Object {$_.status -ne 'PASS'}).Count) { throw 'T13 requested suites failed' }
Write-Host 'T13_CHECKPOINT_REQUESTED_SUITES_PASS (summary only; fingerprint review required)'
