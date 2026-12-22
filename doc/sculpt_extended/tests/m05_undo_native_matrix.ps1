param(
 [Parameter(Mandatory=$true)][string]$Fixture,
 [ValidateSet('RAW','AUTO')][string[]]$StorageModes = @('RAW','AUTO'),
 [ValidateSet('A','B','C','D')][string[]]$Lanes = @('A','B','C','D'),
 [string]$Root = 'C:\BSE-Release',
 [string]$Blender = 'C:\BSE-Release\install_windows_x64_m05_undo_50978778448_1\blender.exe'
)
$ErrorActionPreference = 'Stop'
$expected = 'DF8D5D16A9AC56A4340BFE773E43191BFD9A2D72A1110F3B60CAD143A5B3B475'
if ((Get-FileHash -LiteralPath $Blender -Algorithm SHA256).Hash -ne $expected) { throw 'Candidate hash mismatch' }
$Fixture = (Resolve-Path -LiteralPath $Fixture).Path
if (Get-Process blender -ErrorAction SilentlyContinue) { throw 'Close Blender before running' }
$report = Join-Path $Root ('reports\M05_UNDO_MATRIX_' + [DateTime]::UtcNow.ToString('yyyyMMdd_HHmmss'))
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
  Write-Host "Lane $id : draw one stroke when INSTRUCTIONS.txt appears; acknowledge with New-Item -ItemType File -Path '$out\STROKE_DONE'"
  $p = Start-Process -FilePath $Blender -ArgumentList @('--factory-startup', ('"' + $Fixture + '"'), '--python-exit-code','1','--python', ('"' + $driver + '"')) -RedirectStandardOutput (Join-Path $out 'stdout.log') -RedirectStandardError (Join-Path $out 'stderr.log') -PassThru
  if (!$p.WaitForExit(600000)) { Stop-Process -Id $p.Id; throw "Timeout $id" }
  $receipt = Join-Path $out 'summary.json'
  if (!(Test-Path $receipt)) { throw "Missing receipt $id" }
  $s = Get-Content -Raw -LiteralPath $receipt | ConvertFrom-Json
  $log = Get-Content -Raw -LiteralPath (Join-Path $out 'stdout.log')
  $raw = 0; $decode = 0
  foreach ($m in [regex]::Matches($log,'direct_raw_nodes=(\d+) direct_decode_nodes=(\d+)')) { $raw += [long]$m.Groups[1].Value; $decode += [long]$m.Groups[2].Value }
  $coverage = ($raw -gt 0) -or ($decode -gt 0)
  if ($p.ExitCode -ne 0 -or $s.geometry -ne 'PASS') { Write-Warning "Geometry or process failure: $id" }
  if ($storage -eq 'RAW' -and $lane -in @('B','D') -and $raw -eq 0) { Write-Warning "RAW direct path not exercised: $id" }
  $results += [pscustomobject]@{lane=$id;exit=$p.ExitCode;geometry=$s.geometry;status=$s.status;raw_nodes=$raw;decode_nodes=$decode;direct_coverage=$coverage;undo_seconds=$s.undo_seconds;redo_seconds=$s.redo_seconds}
  ConvertTo-Json -InputObject @($results) -Depth 6 | Set-Content -Encoding UTF8 (Join-Path $report 'matrix.json')
 }
}
Write-Host "M05_MATRIX_REVIEW_REQUIRED $report"
