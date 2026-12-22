param([string]$Root='C:\BSE-Release',[string]$FixtureDir='C:\BSE-Release\fixtures\M05_MEM03_51096103518-1',[int]$Repeats=3)
$ErrorActionPreference='Stop'
$exe="$Root\install_windows_x64_m05_mem02_51082542207_1\blender.exe"
$hash='A7F8166364DDD73044AC51EDD607BB876A9A8AB70704B04EDD72ED5164B4E600'
if ((Get-FileHash $exe).Hash -ne $hash) { throw 'Candidate mismatch' }
if (Get-Process blender -ErrorAction SilentlyContinue) { throw 'Blender running' }
$report="$Root\reports\MEM03B_$([guid]::NewGuid().ToString('N'))"
New-Item -ItemType Directory $report | Out-Null
$env:BSE_M05_TOP_LEVEL='1'
$env:BSE_M05_WIDE='1'
$env:BLENDER_SCULPT_UNDO_SPARSE_PAYLOAD_PERF04='1'
$env:BLENDER_SCULPT_UNDO_FAIL_COMPRESS_NODE='0'
foreach ($name in @('BLENDER_MULTIRES_SURFACE_AUDIT03','BLENDER_LAYER_RESP_TRACE','BLENDER_SCULPT_UNDO_COMPRESSION_PROFILE','BLENDER_SCULPT_METADATA_UNDO_AUDIT_V01','BLENDER_MULTIRES_UNDO_ALLOC_TRACE','BLENDER_SCULPT_UNDO_FORCE_RAW_V01')) { Remove-Item "Env:$name" -ErrorAction SilentlyContinue }
$results=@()
foreach ($level in @(3,4)) {
 $fixture="$FixtureDir\LionSculpt_L$level.blend"
 $expected=@{3='74D41F67E881A9E7BA78D3851BF247861982970847011396FC37755087CD8C2D';4='08923109C479DD1B93B3068FD663DA02593EB68800132BB6779F47C02417C213'}[$level]
 if ((Get-FileHash $fixture).Hash -ne $expected) { throw 'Fixture mismatch' }
 for ($rep=0;$rep -lt $Repeats;$rep++) {
  for ($i=0;$i -lt 4;$i++) {
   $lane=@('A','B','C','D')[($i+$rep)%4]
   $id="L$level-R$rep-$lane"
   $out="$report\$id"
   New-Item -ItemType Directory $out | Out-Null
   $env:BSE_TEST_REPORT=$out
   $env:BSE_M05_LANE=$id
   $env:BLENDER_MULTIRES_UNDO_RAW_DIRECT=[string][int]($lane -in @('B','D'))
   $env:BLENDER_MULTIRES_UNDO_DECODE_DIRECT=[string][int]($lane -in @('C','D'))
   $driver="$PSScriptRoot\m05_mem03_perf_stroke.py"
   $p=Start-Process $exe -ArgumentList @('--factory-startup',('"'+$fixture+'"'),'--python-exit-code','1','--python',('"'+$driver+'"')) -RedirectStandardOutput "$out\stdout.log" -RedirectStandardError "$out\stderr.log" -PassThru
   $null=$p.Handle
   $watch=[Diagnostics.Stopwatch]::StartNew()
   $writer=[IO.StreamWriter]::new("$out\memory.csv")
   $writer.WriteLine('epoch_ms,elapsed_ms,private_bytes,working_bytes,peak_working_bytes')
   $peak=0L
   try {
    while (!$p.WaitForExit(5)) {
     if ($watch.Elapsed.TotalSeconds -gt 1200) { Stop-Process -Id $p.Id; throw "Timeout $id" }
     $p.Refresh()
     $private=$p.PrivateMemorySize64
     $peak=[Math]::Max($peak,$private)
     $writer.WriteLine("$([DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()),$($watch.Elapsed.TotalMilliseconds),$private,$($p.WorkingSet64),$($p.PeakWorkingSet64)")
    }
   } finally { $writer.Dispose() }
   $p.WaitForExit()
   $s=Get-Content "$out\summary.json" -Raw | ConvertFrom-Json
   if ($p.ExitCode -ne 0 -or $s.status -ne 'PERFORMANCE_COMPLETE') { throw "Failed $id" }
   $results += [pscustomobject]@{id=$id;level=$level;lane=$lane;repeat=$rep;peak_private_sampled=$peak;timing=$s}
   ConvertTo-Json -InputObject @($results) -Depth 8 | Set-Content "$report\matrix.json"
   Write-Host ("MEM03B "+($results[-1] | ConvertTo-Json -Depth 8 -Compress))
  }
 }
 if ((Get-FileHash $fixture).Hash -ne $expected) { throw 'Fixture changed' }
}
if ((Get-FileHash $exe).Hash -ne $hash) { throw 'Candidate changed' }
Write-Host "MEM03B_PERFORMANCE_COMPLETE $report"
