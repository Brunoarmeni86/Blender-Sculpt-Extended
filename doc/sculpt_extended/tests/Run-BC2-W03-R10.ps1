param(
 [Parameter(Mandatory=$true)][string]$Blender,
 [Parameter(Mandatory=$true)][string]$Multires,
 [Parameter(Mandatory=$true)][string]$Mesh,
 [Parameter(Mandatory=$true)][string]$ShapeKey,
 [string]$OutputRoot="$env:USERPROFILE\Documents\BC2-tests",
 [ValidateRange(10,1800)][int]$Timeout=900,
 [switch]$Execute
)
$ErrorActionPreference='Stop'
$runner=Join-Path $PSScriptRoot 'bc2_w03_campaign.py'
$planner=Join-Path $PSScriptRoot 'bc2_w03_interaction_plan.py'
foreach($p in @($Blender,$Multires,$Mesh,$ShapeKey,$runner,$planner)){
 if(-not (Test-Path -LiteralPath $p -PathType Leaf)){throw "Missing file: $p"}
}
$Blender=(Resolve-Path -LiteralPath $Blender).Path
$Multires=(Resolve-Path -LiteralPath $Multires).Path
$Mesh=(Resolve-Path -LiteralPath $Mesh).Path
$ShapeKey=(Resolve-Path -LiteralPath $ShapeKey).Path
$null=New-Item -ItemType Directory -Force -Path $OutputRoot
$stamp=(Get-Date -Format 'yyyyMMdd_HHmmss')+'_'+[guid]::NewGuid().ToString('N').Substring(0,8)
$root=Join-Path $OutputRoot "BC2_R10_$stamp"
$null=New-Item -ItemType Directory -Path $root
$plan=Join-Path $root 'interaction_plan.json'
& python -B $planner --output $plan
if($LASTEXITCODE -ne 0){throw 'Interaction planning failed'}
$out=Join-Path $root 'isolated'
$runArgs=@($runner,'--blender',$Blender,'--multires',$Multires,'--mesh',$Mesh,'--shapekey',$ShapeKey,'--output',$out,'--timeout',"$Timeout")
if($Execute){$runArgs+='--execute'}
& python -B @runArgs
$code=$LASTEXITCODE
$zip="$root.zip"
Compress-Archive -LiteralPath $root -DestinationPath $zip
Write-Host "Report: $zip"
Write-Host 'Isolated diagnostics only. Combined interaction execution and production promotion remain blocked.'
exit $code
