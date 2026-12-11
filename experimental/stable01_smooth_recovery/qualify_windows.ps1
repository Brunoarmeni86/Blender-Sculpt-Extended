param(
  [Parameter(Mandatory=$true)][string]$WarpRoot,
  [Parameter(Mandatory=$true)][string]$Ptx,
  [Parameter(Mandatory=$true)][string]$Python,
  [Parameter(Mandatory=$true)][string]$Out,
  [string]$Blender,
  [string]$SmoothSource,
  [string]$SmoothBrush="Smooth"
)
$ErrorActionPreference="Stop"
$root=(Resolve-Path (Join-Path $PSScriptRoot "../..")).Path
$src=$PSScriptRoot
$WarpRoot=(Resolve-Path $WarpRoot).Path
$Ptx=(Resolve-Path $Ptx).Path
$Python=(Resolve-Path $Python).Path
$Out=[IO.Path]::GetFullPath($Out)
if (Test-Path $Out) { throw "Use a new evidence directory" }
New-Item -ItemType Directory -Path $Out | Out-Null
function Run([string]$Exe,[string[]]$Arguments,[string]$Log) {
  & $Exe @Arguments 2>&1 | Tee-Object -FilePath (Join-Path $Out $Log)
  if ($LASTEXITCODE -ne 0) { throw "$Exe failed ($LASTEXITCODE); see $Log" }
}
$head=(& git -C $root rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0) { throw "Not a Git checkout" }
$head | Set-Content (Join-Path $Out "head.txt")
& git -C $root status --porcelain | Set-Content (Join-Path $Out "git-status.txt")
Get-FileHash $Ptx,$(Join-Path $WarpRoot "warp/bin/warp.dll") -Algorithm SHA256 |
  Format-List | Out-File (Join-Path $Out "dependency-hashes.txt")
$build=Join-Path $Out "build"
Run "cmake" @("-S",$src,"-B",$build,"-G","Visual Studio 17 2022","-A","x64",
  "-DSTABLE01_SMOOTH_NATIVE_BRIDGE=ON","-DSCULPT_WARP_ROOT=$WarpRoot","-DSCULPT_WARP_SMOOTH_PTX=$Ptx") "configure.log"
Run "cmake" @("--build",$build,"--config","Release") "build.log"
Run "ctest" @("--test-dir",$build,"-C","Release","--output-on-failure","-V") "ctest.log"
$env:PYTHONPATH=$WarpRoot
Run $Python @((Join-Path $src "run_cuda_smoke.py"),"--plan-exe",(Join-Path $build "Release/smooth_plan.exe"),"--out",(Join-Path $Out "kernel.json")) "kernel.log"
if ($Blender -and $SmoothSource) {
  $Blender=(Resolve-Path $Blender).Path
  Get-FileHash $Blender -Algorithm SHA256 | Format-List | Out-File (Join-Path $Out "blender-hash.txt")
  $asset=Join-Path $Out "Smooth_Very_Strong.blend"
  Run $Blender @("--background","--factory-startup","--python-exit-code","1","--python",(Join-Path $src "make_smooth_assets.py"),"--","--source",$SmoothSource,"--brush",$SmoothBrush,"--out",$asset) "assets.log"
  Run $Blender @("--background",$asset,"--python-exit-code","1","--python",(Join-Path $src "verify_smooth_assets.py")) "assets-reopen.log"
}
"STANDALONE_SMOKE_COMPLETED; LIVE_SCULPT_NOT_RUN" | Set-Content (Join-Path $Out "status.txt")
