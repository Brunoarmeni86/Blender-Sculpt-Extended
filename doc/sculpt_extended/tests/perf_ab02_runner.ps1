param(
 [Parameter(Mandatory=$true)][string]$Blender,
 [Parameter(Mandatory=$true)][string]$InputBlend,
 [string]$Python = "python",
 [string]$OutputRoot = "C:\BlenderDev\PERF_AB02",
 [ValidateRange(1,10)][int]$Repeats = 1,
 [ValidateRange(30,3600)][int]$TimeoutSeconds = 600
)
$ErrorActionPreference = "Stop"
$Blender = (Resolve-Path -LiteralPath $Blender).Path
$InputBlend = (Resolve-Path -LiteralPath $InputBlend).Path
$expected = "03C6BC185E2032199069F374FD94E81BF0E5CD15D3738455068AFE5C9CA7AB4F"
if ((Get-FileHash -LiteralPath $Blender -Algorithm SHA256).Hash -ne $expected) { throw "BUILD08 binary mismatch" }
$before = (Get-FileHash -LiteralPath $InputBlend -Algorithm SHA256).Hash
$root = Join-Path $OutputRoot (Get-Date -Format "yyyyMMdd_HHmmss_fff")
New-Item -ItemType Directory -Path $root | Out-Null
$matrix = & $Python (Join-Path $PSScriptRoot "perf_ab02_matrix.py")
if ($LASTEXITCODE -ne 0) { throw "Matrix failed" }
$profiles = ($matrix -join "`n") | ConvertFrom-Json
$fixture = Join-Path $PSScriptRoot "perf_ab02_fixture.py"
$rows = @()
try {
 for ($rep=1; $rep -le $Repeats; $rep++) {
  foreach ($name in @("A_DEFAULT","B_TANGENT","B_FRAME")) {
   $dir = Join-Path $root ("{0}_R{1}" -f $name,$rep)
   New-Item -ItemType Directory -Path $dir | Out-Null
   $psi = New-Object System.Diagnostics.ProcessStartInfo
   $psi.FileName = $Blender
   $psi.Arguments = '--factory-startup "' + $InputBlend + '" --python-exit-code 1 --python "' + $fixture + '"'
   $psi.UseShellExecute = $false
   $psi.RedirectStandardOutput = $true
   $psi.RedirectStandardError = $true
   foreach ($k in @($psi.EnvironmentVariables.Keys)) {
    if ($k -match '^(BLENDER_(SCULPT_|MULTIRES_|LAYER_|SHAPEKEY_|OPENSUBDIV_|SUBDIV_)|BSE_|T1539_|SCULPT_MASK_|SCULPT_LAYER_)') { $psi.EnvironmentVariables.Remove($k) }
   }
   foreach ($prop in $profiles.$name.PSObject.Properties) { $psi.EnvironmentVariables[$prop.Name] = [string]$prop.Value }
   $psi.EnvironmentVariables["BSE_TEST_REPORT"] = $dir
   $psi.EnvironmentVariables["BSE_AB02_SCENARIO"] = "WEIGHT_COMPOSITION"
   $profiles.$name | ConvertTo-Json | Set-Content -Encoding UTF8 (Join-Path $dir "flags.json")
   $p = New-Object System.Diagnostics.Process
   $p.StartInfo = $psi
   $sw = [Diagnostics.Stopwatch]::StartNew()
   $null = $p.Start()
   $stdout = $p.StandardOutput.ReadToEndAsync()
   $stderr = $p.StandardError.ReadToEndAsync()
   $peak = 0L
   $timedOut = $false
   while (-not $p.WaitForExit(200)) {
    try { $p.Refresh(); $peak = [Math]::Max($peak,$p.WorkingSet64) } catch {}
    if ($sw.Elapsed.TotalSeconds -gt $TimeoutSeconds) { $timedOut=$true; $p.Kill(); break }
   }
   $p.WaitForExit()
   $sw.Stop()
   $stdout.GetAwaiter().GetResult() | Set-Content -Encoding UTF8 (Join-Path $dir "stdout.txt")
   $stderr.GetAwaiter().GetResult() | Set-Content -Encoding UTF8 (Join-Path $dir "stderr.txt")
   $summary = Join-Path $dir "summary.json"
   $status = "MISSING_REPORT"
   if ($timedOut) { $status="TIMEOUT" }
   elseif ($p.ExitCode -ne 0) { $status="PROCESS_FAIL" }
   elseif (Test-Path $summary) { $status=(Get-Content -Raw $summary | ConvertFrom-Json).status }
   $rows += [pscustomobject]@{Profile=$name;Rep=$rep;Status=$status;ExitCode=$p.ExitCode;Seconds=$sw.Elapsed.TotalSeconds;SampledPeakMiB=$peak/1MB}
   $rows | Export-Csv -NoTypeInformation (Join-Path $root "results.csv")
   $p.Dispose()
  }
 }
} finally {
 $after = (Get-FileHash -LiteralPath $InputBlend -Algorithm SHA256).Hash
 @{Before=$before;After=$after;Unchanged=($before -eq $after)} | ConvertTo-Json | Set-Content (Join-Path $root "input_integrity.json")
 if ($before -ne $after) { throw "Original input changed" }
}
Write-Host "Pilot report: $root"
