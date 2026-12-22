param(
 [Parameter(Mandatory=$true)][string]$Fixture,
 [ValidateSet('RAW','AUTO','NATIVE')][string[]]$StorageModes = @('RAW','AUTO','NATIVE'),
 [ValidateSet('A','B','C','D')][string[]]$Lanes = @('A','B','C','D'),
 [string]$Root = 'C:\BSE-Release',
 [string]$Blender = 'C:\BSE-Release\install_windows_x64_m05_undo_50978778448_1\blender.exe'
)
$ErrorActionPreference = 'Stop'
$expected = 'A7F8166364DDD73044AC51EDD607BB876A9A8AB70704B04EDD72ED5164B4E600'
if ((Get-FileHash -LiteralPath $Blender -Algorithm SHA256).Hash -ne $expected) { throw 'Candidate hash mismatch' }
$Fixture = (Resolve-Path -LiteralPath $Fixture).Path
if (Get-Process blender -ErrorAction SilentlyContinue) { throw 'Close Blender before running' }
$report = Join-Path $Root ('reports\M05_UNDO_MATRIX_' + [DateTime]::UtcNow.ToString('yyyyMMdd_HHmmss') + '_' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $report | Out-Null
$driver = Join-Path $PSScriptRoot 'm05_undo_native_stroke.py'
$results = @()
foreach ($storage in $StorageModes) {
 foreach ($lane in $Lanes) {
  $id = "$storage-$lane"
  $out = Join-Path $report $id
  New-Item -ItemType Directory -Path $out | Out-Null
  $env:BSE_TEST_REPORT = $out
  $env:BSE_M05_LANE = $id
  $env:BLENDER_MULTIRES_SURFACE_AUDIT03 = '1'
  $env:BLENDER_LAYER_RESP_TRACE = '1'
  $env:BLENDER_SCULPT_UNDO_COMPRESSION_PROFILE = '1'
  $env:BLENDER_MULTIRES_UNDO_RAW_DIRECT = [string][int]($lane -in @('B','D'))
  $env:BLENDER_MULTIRES_UNDO_DECODE_DIRECT = [string][int]($lane -in @('C','D'))
  if ($storage -eq 'RAW') { $env:BLENDER_SCULPT_UNDO_FORCE_RAW_V01 = '1' } else { Remove-Item Env:BLENDER_SCULPT_UNDO_FORCE_RAW_V01 -ErrorAction SilentlyContinue }
  Remove-Item Env:BLENDER_SCULPT_UNDO_FAIL_COMPRESS_NODE -ErrorAction SilentlyContinue
  if ($storage -eq 'NATIVE') { $env:BLENDER_SCULPT_UNDO_FAIL_COMPRESS_NODE = '0' }
  Write-Host "Automatic pilot lane $id"
  $p = Start-Process -FilePath $Blender -ArgumentList @('--factory-startup', ('"' + $Fixture + '"'), '--python-exit-code','1','--python', ('"' + $driver + '"')) -RedirectStandardOutput (Join-Path $out 'stdout.log') -RedirectStandardError (Join-Path $out 'stderr.log') -PassThru
  $null = $p.Handle
  $watch = [Diagnostics.Stopwatch]::StartNew()
  $peakPrivate = 0L; $peakWorking = 0L; $minFree = [long]::MaxValue
  $memory = Join-Path $out "memory.csv"
  "epoch_ms,elapsed_ms,private_bytes,working_set_bytes,peak_working_set_bytes,free_ram_bytes" | Set-Content $memory
  $freeWatch = [Diagnostics.Stopwatch]::StartNew()
  $free = [long](Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory * 1024
  while (!$p.WaitForExit(50)) {
    if ($watch.Elapsed.TotalSeconds -gt 1200) { Stop-Process -Id $p.Id; throw "Timeout $id" }
    $p.Refresh()
    $private = $p.PrivateMemorySize64; $working = $p.WorkingSet64; $peak = $p.PeakWorkingSet64
    if ($freeWatch.ElapsedMilliseconds -ge 1000) { $free = [long](Get-CimInstance Win32_OperatingSystem).FreePhysicalMemory * 1024; $freeWatch.Restart() }
    $peakPrivate = [Math]::Max($peakPrivate,$private); $peakWorking = [Math]::Max($peakWorking,$peak); $minFree = [Math]::Min($minFree,$free)
    "$([DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()),$($watch.ElapsedMilliseconds),$private,$working,$peak,$free" | Add-Content $memory
  }
  $p.WaitForExit()
  Write-Host "M05_MEMORY lane=$id private=$peakPrivate working=$peakWorking free=$minFree"
  $exitCode = $p.ExitCode
  $receipt = Join-Path $out 'summary.json'
  if (!(Test-Path $receipt)) { throw "Missing receipt $id" }
  $s = Get-Content -Raw -LiteralPath $receipt | ConvertFrom-Json
  Write-Host "=== $id receipt ==="
  Get-Content -LiteralPath $receipt -Raw | Write-Host
  foreach ($logName in @('stderr.log','stdout.log')) {
    Write-Host "=== $id/$logName ==="
    Get-Content -LiteralPath (Join-Path $out $logName) -Tail 100 | Write-Host
  }
  $phaseFile = Join-Path $out 'phases.jsonl'
  $markers = @(Get-Content -LiteralPath $phaseFile | ForEach-Object { $_ | ConvertFrom-Json })
  $rows = @(Import-Csv -LiteralPath $memory)
  $phaseStats = @()
  foreach ($pair in @(@('first_stroke','first_stroke_end'),@('undo_begin','undo_end'),@('redo_begin','redo_end'))) {
    $begin = @($markers | Where-Object phase -eq $pair[0])
    $end = @($markers | Where-Object phase -eq $pair[1])
    if ($begin.Count -ne 1 -or $end.Count -ne 1) { continue }
    $lo = [double]$begin[0].epoch_ns / 1000000
    $hi = [double]$end[0].epoch_ns / 1000000
    $before = @($rows | Where-Object { [double]$_.epoch_ms -le $lo } | Select-Object -Last 1)
    $inside = @($rows | Where-Object { [double]$_.epoch_ms -ge $lo -and [double]$_.epoch_ms -le $hi })
    $after = @($rows | Where-Object { [double]$_.epoch_ms -ge $hi } | Select-Object -First 1)
    $base = if ($before.Count) { [long]$before[0].private_bytes } else { $null }
    $peakPhase = if ($inside.Count) { ($inside | ForEach-Object { [long]$_.private_bytes } | Measure-Object -Maximum).Maximum } else { $null }
    $delta = if ($null -ne $base -and $null -ne $peakPhase) { $peakPhase - $base } else { $null }
    $stat = [ordered]@{lane=$id;phase=$pair[0];duration_ms=($hi-$lo);samples=$inside.Count;baseline_private_bytes=$base;sampled_peak_private_bytes=$peakPhase;delta_private_bytes=$delta;after_private_bytes=$(if ($after.Count) { [long]$after[0].private_bytes } else { $null })}
    $phaseStats += [pscustomobject]$stat
    Write-Host ("M05_PHASE_MEMORY " + ($stat | ConvertTo-Json -Compress))
  }
  ConvertTo-Json -InputObject @($phaseStats) -Depth 4 | Set-Content -Encoding UTF8 (Join-Path $out 'phase_memory.json')
  $log = Get-Content -Raw -LiteralPath (Join-Path $out 'stdout.log')
  $allocLines = @($log -split '\r?\n' | Where-Object { $_ -match '\[M05_(ALLOC|POSITION_ALLOC|WORKER_CAPACITY)\]' })
  $allocLines | Set-Content -LiteralPath (Join-Path $out 'allocation_trace.txt')
  $allocLines | ForEach-Object { Write-Host "MEM02 $id $_" }
  if (-not ($allocLines -match '\[M05_ALLOC\] phase=prepared')) { throw "Missing MEM02 layer trace: $id" }
  $raw = 0; $decode = 0
  foreach ($m in [regex]::Matches($log,'direct_raw_nodes=(\d+) direct_decode_nodes=(\d+)')) { $raw += [long]$m.Groups[1].Value; $decode += [long]$m.Groups[2].Value }
  $rawExpected = $storage -eq 'NATIVE' -and $lane -in @('B','D')
  $decodeExpected = $lane -in @('C','D')
  Write-Host "M05_PROCESS lane=$id exit=$exitCode raw=$raw decode=$decode"
  $coverage = (($rawExpected -and $raw -gt 0) -or (!$rawExpected -and $raw -eq 0)) -and (($decodeExpected -and $decode -gt 0) -or (!$decodeExpected -and $decode -eq 0))
  $verdict = if (($null -eq $exitCode -or $exitCode -ne 0) -or $s.geometry -ne 'PASS') { 'FAIL' } elseif (!$coverage) { 'COVERAGE_INCOMPLETE' } else { 'REVIEW_REQUIRED' }
  if (($null -eq $exitCode -or $exitCode -ne 0) -or $s.geometry -ne 'PASS') { Write-Warning "Geometry or process failure: $id" }
  if ($storage -eq 'NATIVE' -and $lane -in @('B','D') -and $raw -eq 0) { Write-Warning "RAW direct path not exercised: $id" }
  $results += [pscustomobject]@{lane=$id;exit=$exitCode;peak_private_bytes_sampled=$peakPrivate;peak_working_set_bytes=$peakWorking;min_free_ram_bytes=$minFree;geometry=$s.geometry;status=$s.status;raw_nodes=$raw;decode_nodes=$decode;direct_coverage=$coverage;verdict=$verdict;stroke_seconds=$s.stroke_seconds;undo_seconds=$s.undo_seconds;redo_seconds=$s.redo_seconds}
  ConvertTo-Json -InputObject @($results) -Depth 6 | Set-Content -Encoding UTF8 (Join-Path $report 'matrix.json')
 }
}
Write-Host "M05_MATRIX_REVIEW_REQUIRED $report"
if (@($results | Where-Object { $_.verdict -ne 'REVIEW_REQUIRED' }).Count -gt 0) { throw "M05 pilot failed or coverage incomplete: $report" }
