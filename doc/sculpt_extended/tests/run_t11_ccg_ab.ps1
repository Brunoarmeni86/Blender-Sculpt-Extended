# T11 controlled native A/B: same binary, fixture, script and viewport.
param(
    [string]$Root = 'C:\BlenderDev',
    [string]$Exe = '',
    [string]$Fixture = '',
    [ValidateRange(5,20)][int]$Repetitions = 5,
    [switch]$SkipWintab
)
$ErrorActionPreference = 'Stop'
if (!$Exe) { $Exe = Join-Path $Root 'install-polypaint-t09\blender.exe' }
if (!$Fixture) { $Fixture = Join-Path $Root 'PP08_L7_FIXTURE.blend' }
$Exe = (Resolve-Path -LiteralPath $Exe).Path
$Fixture = (Resolve-Path -LiteralPath $Fixture).Path
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$head = (& git -C $repo rev-parse HEAD)
if ($LASTEXITCODE -ne 0 -or !$head) { throw 'Cannot identify source HEAD' }
$head = $head.Trim()
$dirty = @(& git -C $repo status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $dirty.Count) { throw 'Require clean source' }
$runRoot = Join-Path $Root ('T11_CCG_AB_' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff'))
if (Test-Path -LiteralPath $runRoot) { throw 'Output already exists' }
New-Item -ItemType Directory -Path $runRoot | Out-Null
$launch = Join-Path $PSScriptRoot 'start_pp10_interactive.ps1'
$probe = Join-Path $PSScriptRoot 'v17_dense_mask_probe.py'
$exeHash = (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash
$fixtureHash = (Get-FileHash -LiteralPath $Fixture -Algorithm SHA256).Hash
$probeHash = (Get-FileHash -LiteralPath $probe -Algorithm SHA256).Hash
[ordered]@{
    source_head=$head; binary_sha256=$exeHash; fixture_sha256=$fixtureHash
    script_sha256=$probeHash; repetitions=$Repetitions
    modes=@('LEGACY','ADAPTIVE'); profile=$true
    measurement='CPU operator times, fresh process (not cold OS cache), no GPU completion guarantee'
} | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $runRoot 'manifest.json') -Encoding UTF8
$results = @()
$reference = $null
$gpuReference = $null
$viewportReference = $null
$timingReference = $null
$evalCountReference = $null
try {
    for ($rep=1; $rep -le $Repetitions; $rep++) {
        $order = if ($rep % 2 -eq 1) { @('LEGACY','ADAPTIVE') } else { @('ADAPTIVE','LEGACY') }
        foreach ($mode in $order) {
            $name = $mode + '_' + $rep
            $dir = Join-Path $runRoot $name
            $common = @{
                Root=$Root; Exe=$Exe; Fixture=$Fixture; DenseSmoke=$true; Profile=$true
                SkipWintab=[bool]$SkipWintab; OutputDirectory=$dir
                CcgGrainT11=($mode -eq 'ADAPTIVE'); CcgOracleT11=$true
            }
            & $launch @common
            $report = Get-Content -LiteralPath (Join-Path $dir 'dense_report.json') -Raw | ConvertFrom-Json
            $prov = Get-Content -LiteralPath (Join-Path $dir 'source_provenance.json') -Raw | ConvertFrom-Json
            $flags = Get-Content -LiteralPath (Join-Path $dir 'flags.json') -Raw | ConvertFrom-Json
            if ($prov.source_head -ne $head -or @($prov.tracked_changes).Count -ne 0 -or
                $prov.script_sha256 -ne $probeHash) { throw "$name source changed" }
            if ($report.build_hash -notmatch '^[0-9a-fA-F]{7,40}$' -or
                !$head.StartsWith($report.build_hash,[StringComparison]::OrdinalIgnoreCase)) {
                throw "$name binary build hash does not match clean HEAD"
            }
            if ((Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash -ne $exeHash -or
                (Get-FileHash -LiteralPath $Fixture -Algorithm SHA256).Hash -ne $fixtureHash) {
                throw "$name input changed"
            }
            $expectAdaptive = if ($mode -eq 'ADAPTIVE') { '1' } else { '0' }
            if ($flags.BLENDER_MULTIRES_CCG_SCALAR_GRAIN_T11 -ne $expectAdaptive -or
                $flags.BLENDER_MULTIRES_CCG_FULL_BATCH -ne '0' -or
                $flags.BLENDER_MULTIRES_CCG_ORACLE_T11 -ne '1') { throw "$name flag mismatch" }
            $trace = Get-Content -LiteralPath (Join-Path $dir 'cold_start.log')
            $grains = @($trace | ForEach-Object {
                if ($_ -match ('event=CCG_SCALAR_GRAIN_T11 adaptive=' + $expectAdaptive +
                    ' faces=\d+ grids=6144 area=4225 threads=\d+ grain=(\d+)')) { [int]$Matches[1] }
            })
            if (!$grains.Count -or @($grains | Where-Object {
                if ($mode -eq 'ADAPTIVE') { $_ -ge 1024 -or $_ -lt 1 } else { $_ -ne 1024 }
            }).Count) { throw "$name expected L7 scalar scheduling route not exercised" }
            $evalStages = @($trace | ForEach-Object {
                if ($_ -match 'scope=subdiv\.ccg_storage .*stage=evaluate_existing dt_ms=([0-9.]+)') {
                    [double]::Parse($Matches[1],[Globalization.CultureInfo]::InvariantCulture)
                }
            })
            if (!$evalStages.Count) { throw "$name missing CCG evaluation stage" }
            if ($null -eq $evalCountReference) { $evalCountReference = $evalStages.Count }
            elseif ($evalStages.Count -ne $evalCountReference) {
                throw "$name evaluation count differs; separate lifecycle analysis required"
            }
            $state = $report.state | ConvertTo-Json -Depth 12 -Compress
            $gpu = $report.gpu_identity | ConvertTo-Json -Compress
            $viewport = $report.resolution | ConvertTo-Json -Compress
            $timingKeys = @($report.timings_ms.PSObject.Properties.Name | Sort-Object) -join ','
            if (!$reference) {
                $reference=$state; $gpuReference=$gpu; $viewportReference=$viewport; $timingReference=$timingKeys
            } elseif ($reference -cne $state -or $gpuReference -cne $gpu -or
                      $viewportReference -cne $viewport -or $timingReference -cne $timingKeys) {
                throw "$name state, backend, viewport or phase set differs from first run"
            }
            foreach ($value in $report.timings_ms.PSObject.Properties.Value) {
                if ([double]::IsNaN([double]$value) -or [double]::IsInfinity([double]$value) -or
                    [double]$value -lt 0) { throw "$name invalid operator duration" }
            }
            $results += [pscustomobject]@{
                name=$name; mode=$mode; repeat=$rep; grains=$grains
                ccg_eval_stage_ms=$evalStages; timings_ms=$report.timings_ms
            }
            $results | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $runRoot 'runs.json') -Encoding UTF8
        }
    }
    function Stats([double[]]$Values) {
        $sorted = @($Values | Sort-Object)
        $n = $sorted.Count
        $mid = [int][Math]::Floor($n/2)
        $median = if ($n % 2) { $sorted[$mid] } else { ($sorted[$mid-1]+$sorted[$mid])/2.0 }
        [ordered]@{count=$n; min=$sorted[0]; p50=$median; p95=$sorted[[int][Math]::Ceiling($n*0.95)-1]; max=$sorted[-1]}
    }
    $summary = [ordered]@{}
    foreach ($phase in ($timingReference -split ',')) {
        $summary[$phase] = [ordered]@{}
        foreach ($mode in @('LEGACY','ADAPTIVE')) {
            $values = @($results | Where-Object mode -eq $mode | ForEach-Object { [double]$_.timings_ms.$phase })
            $summary[$phase][$mode] = Stats $values
        }
    }
    # A separate summary for each evaluation occurrence avoids merging cold
    # and later rebuild timings into one misleading distribution.
    $ccgSummary = [ordered]@{}
    for ($i=0; $i -lt $evalCountReference; $i++) {
        $ccgSummary["evaluation_$i"] = [ordered]@{}
        foreach ($mode in @('LEGACY','ADAPTIVE')) {
            $values = @($results | Where-Object mode -eq $mode | ForEach-Object { [double]$_.ccg_eval_stage_ms[$i] })
            $ccgSummary["evaluation_$i"][$mode] = Stats $values
        }
    }
    [ordered]@{status='PASS'; exact_state_equivalence=$true; normals_displacement_oracle=$true; run_count=$results.Count; gpu=$gpuReference;
              ccg_eval_stage_ms=$ccgSummary;
              viewport=$viewportReference; timings_ms=$summary; note='Timing statistics are observations, not an automatic speedup/release decision.'} |
        ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $runRoot 'summary.json') -Encoding UTF8
    Write-Host "T11_CCG_AB_PASS | $runRoot"
} catch {
    [ordered]@{status='FAIL'; error=$_.ToString(); completed_runs=$results.Count} |
        ConvertTo-Json | Set-Content -LiteralPath (Join-Path $runRoot 'failure.json') -Encoding UTF8
    throw
}
