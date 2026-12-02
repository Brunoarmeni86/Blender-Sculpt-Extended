# One installed native candidate, independent suites, persistent failure reports.
param(
    [string]$Root = 'C:\BlenderDev',
    [Parameter(Mandatory=$true)][string]$Exe,
    [string]$Fixture = '',
    [ValidateSet('Quick','Full')][string]$Mode = 'Full',
    [ValidateRange(1,20)][int]$StressRepeats = 5,
    [ValidateRange(5,20)][int]$BenchmarkRepeats = 5,
    [switch]$Benchmark,
    [string[]]$Suite = @(),
    [switch]$SkipWintab
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 't12_native_process.ps1')
if (!$Fixture) { $Fixture = Join-Path $Root 'PP08_L7_FIXTURE.blend' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
$Fixture = (Resolve-Path -LiteralPath $Fixture).Path
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$head = (& git -C $repo rev-parse HEAD)
if ($LASTEXITCODE -ne 0 -or !$head) { throw 'Cannot identify source HEAD' }
$head = $head.Trim()
$dirty = @(& git -C $repo status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $dirty.Count) { throw 'Require clean tracked source' }
$dir = Join-Path $Root ('T12_Native_Campaign_' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff'))
New-Item -ItemType Directory -Path $dir -ErrorAction Stop | Out-Null
$startupArgs = '--background --factory-startup --python-expr "import bpy; print(''T12_BUILD_HASH='' + bpy.app.build_hash.decode(''ascii''))"'
$startupExit = Invoke-T12NativeProcess -FilePath $Exe -ArgumentLine $startupArgs -LogBase (Join-Path $dir 'startup')
$build = Get-Content -LiteralPath (Join-Path $dir 'startup.log') -Raw
if ($startupExit -ne 0 -or $build -notmatch 'T12_BUILD_HASH=([0-9a-fA-F]{7,40})') { throw 'Cannot identify installed binary' }
if (!$head.StartsWith($Matches[1],[StringComparison]::OrdinalIgnoreCase)) { throw 'Binary does not match source HEAD' }
$exeHash = (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash
$fixtureHash = (Get-FileHash -LiteralPath $Fixture -Algorithm SHA256).Hash
$launch = Join-Path $PSScriptRoot 'start_pp10_interactive.ps1'
$ab = Join-Path $PSScriptRoot 'run_t11_ccg_ab.ps1'
$common = @{ Root=$Root; Exe=$Exe; Fixture=$Fixture; Profile=$true; FaceSetsAudit=$true; SkipWintab=[bool]$SkipWintab }
$cases = @(
    @{ Name='01_native_smoke'; Options=@{NativeSmoke=$true} },
    @{ Name='02_dense_baseline'; Options=@{DenseSmoke=$true; DenseFaceSetSmoke=$true; OracleT09=$true} }
)
$quad = @{DenseSmoke=$true; DenseFaceSetSmoke=$true; OracleT09=$true; L0Master=$true; CoarseBoundaryT09=$true; FaceSetSafeWrites=$true; QuadSharedT09=$true}
if ($Mode -eq 'Full') {
    $cases += @(
        @{ Name='03_quad_l0'; Options=$quad },
        @{ Name='04_stress'; Options=@{DenseSmoke=$true; DenseFaceSetSmoke=$true; OracleT09=$true; StressT09=$StressRepeats} },
        @{ Name='05_protection_roundtrip'; Options=($quad + @{ProtectionT09=$true; RoundtripT09=$true}) },
        @{ Name='06_retained_protection'; Options=($quad + @{RetainedProtectionT09=$true}) },
        @{ Name='07_cell_pick'; Options=($quad + @{CellPickT10=$true}) },
        @{ Name='08_shared_history'; Options=@{DenseSmoke=$true; DenseFaceSetSmoke=$true; OracleT09=$true; SharedT12=$true; FaceSetIDFlush=$true; NativeBaseKeepT12=$true; NativeBaseBoundaryAuditT12=$true} },
        @{ Name='09_quad_shadow'; Options=@{DenseSmoke=$true; DenseFaceSetSmoke=$true; OracleT09=$true; QuadWriteShadow=$true} },
        @{ Name='10_ccg_memory'; Options=@{DenseSmoke=$true; CcgMemoryT11=$true; CcgOracleT11=$true} }
    )
}
if ($Benchmark) { $cases += @{Name='11_ccg_ab'; Options=@{}; Benchmark=$true} }
function Select-T12CampaignCases {
    param([array]$Available,[string[]]$Requested)
    if (!$Requested -or $Requested.Count -eq 0) { return $Available }
    $names = @()
    foreach ($item in $Requested) {
        $matchesForItem = @($Available | Where-Object {
            $_.Name -eq $item -or ($item -match '^\d{2}$' -and $_.Name.StartsWith($item + '_'))
        })
        if ($matchesForItem.Count -ne 1) { throw "Unknown or unavailable suite: $item (check Mode and Benchmark)" }
        if ($names -contains $matchesForItem[0].Name) { throw "Duplicate requested suite: $item" }
        $names += $matchesForItem[0].Name
    }
    # Keep the canonical suite order, irrespective of argument order.
    return @($Available | Where-Object { $names -contains $_.Name })
}
$allPlannedCount = $cases.Count
$cases = @(Select-T12CampaignCases -Available $cases -Requested $Suite)
if ($cases.Count -eq 0) { throw 'No requested suites' }
$manifest = [ordered]@{ source_head=$head; binary=$Exe; binary_sha256=$exeHash; fixture=$Fixture; fixture_sha256=$fixtureHash; mode=$Mode; benchmark=[bool]$Benchmark; selection=@($Suite); subset=($cases.Count -ne $allPlannedCount); planned=@($cases | ForEach-Object {$_.Name}); results=@(); complete=$false }
function Save-Manifest {
    $target = Join-Path $dir 'campaign.json'
    $temp = Join-Path $dir 'campaign.json.tmp'
    $manifest | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $temp -Encoding UTF8
    if (Test-Path -LiteralPath $target) {
        [IO.File]::Replace($temp,$target,($target + '.bak'))
    } else {
        [IO.File]::Move($temp,$target)
    }
}
Save-Manifest
foreach ($case in $cases) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $status = 'PASS'
    $detail = ''
    try {
        $now = (& git -C $repo rev-parse HEAD).Trim()
        $changes = @(& git -C $repo status --porcelain --untracked-files=no)
        if ($now -ne $head -or $changes.Count -or
            (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash -ne $exeHash -or
            (Get-FileHash -LiteralPath $Fixture -Algorithm SHA256).Hash -ne $fixtureHash) { throw 'Campaign input changed' }
        if ($case.Benchmark) {
            & $ab -Root $dir -Exe $Exe -Fixture $Fixture -Repetitions $BenchmarkRepeats -SkipWintab:$SkipWintab
        } else {
            $options = $case.Options
            & $launch @common @options -OutputDirectory (Join-Path $dir $case.Name)
        }
        $afterHead = (& git -C $repo rev-parse HEAD)
        if ($LASTEXITCODE -ne 0 -or !$afterHead -or $afterHead.Trim() -ne $head) { throw 'Source HEAD changed during suite' }
        $afterDirty = @(& git -C $repo status --porcelain --untracked-files=no)
        if ($LASTEXITCODE -ne 0 -or $afterDirty.Count -or
            (Get-FileHash -LiteralPath $Fixture -Algorithm SHA256).Hash -ne $fixtureHash -or
            (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash -ne $exeHash) { throw 'Campaign input changed during suite' }
    } catch {
        $status = 'FAIL'
        $detail = $_.ToString()
    } finally {
        $watch.Stop()
        $manifest.results += [ordered]@{name=$case.Name; status=$status; elapsed_seconds=$watch.Elapsed.TotalSeconds; detail=$detail}
        Save-Manifest
        Write-Host ("T12_CAMPAIGN " + $case.Name + " " + $status + " " + $detail)
    }
}
$manifest.complete = $true
Save-Manifest
Write-Host "Campaign reports: $dir"
if (@($manifest.results | Where-Object {$_.status -ne 'PASS'}).Count) { throw 'T12_NATIVE_CAMPAIGN_FAIL: inspect individual reports' }
Write-Host 'T12_NATIVE_CAMPAIGN_REQUESTED_SUITES_PASS (not full release acceptance)'
