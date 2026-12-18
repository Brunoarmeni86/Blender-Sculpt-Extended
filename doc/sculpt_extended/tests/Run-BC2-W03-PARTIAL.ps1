param(
 [Parameter(Mandatory=$true)][string]$Blender,
 [Parameter(Mandatory=$true)][string]$Fixture,
 [string]$OutputRoot = "$env:USERPROFILE\Documents\BC2-tests",
 [switch]$Execute
)
$ErrorActionPreference = 'Stop'
$runner = Join-Path $PSScriptRoot 'bc2_w03_e2_coordinator.py'
foreach ($p in @($Blender,$Fixture,$runner)) {
 if (-not (Test-Path -LiteralPath $p -PathType Leaf)) { throw "Missing file: $p" }
}
$stamp = (Get-Date -Format 'yyyyMMdd_HHmmss') + '_' + [guid]::NewGuid().ToString('N').Substring(0,8)
$out = Join-Path $OutputRoot "BC2_$stamp"
$zip = "$out.zip"
$cases = @('--case','R00','--case','R03','--case','R06','--pair-undo')
$runArgs = @($runner,'--blender',$Blender,'--fixture',$Fixture,'--output',$out,'--timeout','600') + $cases
if ($Execute) { $runArgs += '--execute' }
& python -B -m py_compile $runner (Join-Path $PSScriptRoot 'multires_mask_transition_probe.py') (Join-Path $PSScriptRoot 'pp07b_undo_probe.py')
if ($LASTEXITCODE -ne 0) { throw 'Python syntax check failed' }
& python -B @runArgs
$code = $LASTEXITCODE
if (Test-Path -LiteralPath $out) {
 Compress-Archive -LiteralPath $out -DestinationPath $zip
 Write-Host "Report: $zip"
}
Write-Host "Partial diagnostic campaign only: R00, R03 transition, R06 pair. R01/R02/R04/R05/R07/R08/R09/R10 not executed."
exit $code
