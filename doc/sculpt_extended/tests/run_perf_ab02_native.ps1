param(
 [Parameter(Mandatory=$true)][ValidateSet('GLOBAL')][string]$Route,
 [Parameter(Mandatory=$true)][ValidatePattern('^[0-9a-fA-F]{64}$')][string]$InputSHA256,
 [string]$Exe='C:\BlenderDev\R08_GLOBAL_FRAME_V01\install_UNDO_META01_BUILD08_20261218_183818\blender.exe',
 [string]$InputBlend='C:\BlenderDev\test2.blend',
 [string]$Python='python',
 [ValidateSet('G01','G02')][string]$Scenario='G01',
 [string]$OutputRoot='C:\BlenderDev\PERF_AB02_NATIVE',
 [int]$TimeoutSeconds=900
)
$ErrorActionPreference='Stop'
$expected='03C6BC185E2032199069F374FD94E81BF0E5CD15D3738455068AFE5C9CA7AB4F'
if ((Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash -ne $expected) { throw 'BUILD08 hash mismatch' }
if ((Get-FileHash -LiteralPath $InputBlend -Algorithm SHA256).Hash -ne $InputSHA256) { throw 'Fixture hash mismatch' }
$out=Join-Path $OutputRoot ((Get-Date -Format 'yyyyMMdd_HHmmss')+'_'+$Route+'_'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $out | Out-Null
$fixture=Join-Path $out 'fixture.blend'
Copy-Item -LiteralPath $InputBlend -Destination $fixture
if ((Get-FileHash -LiteralPath $fixture -Algorithm SHA256).Hash -ne $InputSHA256) { throw 'Copied fixture mismatch' }
$stdout=Join-Path $out 'stdout.log'
$stderr=Join-Path $out 'stderr.log'
$script=Join-Path $PSScriptRoot 'perf_ab02_native_stroke.py'
$psi=New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName=$Exe
$psi.Arguments='--factory-startup --disable-autoexec "'+$fixture+'" --python "'+$script+'"'
$psi.UseShellExecute=$false
$psi.RedirectStandardOutput=$true
$psi.RedirectStandardError=$true
foreach ($key in @($psi.EnvironmentVariables.Keys)) {
 if ($key -match '^(BLENDER_|BSE_|T1539_)') { $psi.EnvironmentVariables.Remove($key) }
}
$psi.EnvironmentVariables['BLENDER_MULTIRES_SURFACE_AUDIT03']='1'
$psi.EnvironmentVariables['BLENDER_LAYER_RESP_TRACE']='1'
$psi.EnvironmentVariables['BLENDER_SCULPT_LOCAL_COMMIT']= '0'
$psi.EnvironmentVariables['BSE_TEST_REPORT']=$out
$psi.EnvironmentVariables['BSE_NATIVE_SCENARIO']=$Scenario
@{route=$Route;exe_sha256=$expected;input_sha256=$InputSHA256;profile=$Scenario;route_certified=$false;source='f2aecc1a7e2fafed6c26c957d97b8e5ff504eeb7'} | ConvertTo-Json | Set-Content -Encoding UTF8 (Join-Path $out 'manifest.json')
$p=New-Object System.Diagnostics.Process
$p.StartInfo=$psi
$failure=$null
$so=[IO.File]::Create($stdout)
$se=[IO.File]::Create($stderr)
try {
 if (-not $p.Start()) { throw 'Blender launch failed' }
 $ot=$p.StandardOutput.BaseStream.CopyToAsync($so)
 $et=$p.StandardError.BaseStream.CopyToAsync($se)
 Write-Host "Wait for INSTRUCTIONS.txt in $out, then draw exactly one stroke."
 Write-Host "After mouse release, in another PowerShell window run:"
 Write-Host ("New-Item -ItemType File -Path '"+(Join-Path $out 'STROKE_DONE')+"'")
 if (-not $p.WaitForExit($TimeoutSeconds*1000)) { $p.Kill(); $p.WaitForExit(); throw 'Pilot timeout' }
 $ot.GetAwaiter().GetResult()
 $et.GetAwaiter().GetResult()
 if ($p.ExitCode -ne 0) { throw "Blender exit code $($p.ExitCode)" }
} catch {
 $failure=$_.Exception.Message
 try { if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit() } } catch {}
} finally {
 $so.Dispose()
 $se.Dispose()
 $p.Dispose()
}
if ($failure) {
 $failure | Set-Content -Encoding UTF8 (Join-Path $out "runner_failure.txt")
 $validationExit=1
} else {
 try {
 & $Python (Join-Path $PSScriptRoot 'perf_ab02_native_report.py') $out $stdout --expected-route $Route
$validationExit=$LASTEXITCODE
 } catch {
 $_.Exception.Message | Set-Content -Encoding UTF8 (Join-Path $out "runner_failure.txt")
 $validationExit=1
 }
}
$zip=$out+'_REPORT.zip'
$reportFiles=Get-ChildItem -LiteralPath $out -File | Where-Object { $_.Name -ne 'fixture.blend' }
Compress-Archive -LiteralPath $reportFiles.FullName -DestinationPath $zip
Write-Host "Report: $zip"
if ($validationExit -ne 0) { throw 'Native validation failed; inspect report' }
