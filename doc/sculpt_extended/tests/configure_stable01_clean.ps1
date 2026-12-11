# Fresh full Release configure. Does not overwrite or alter a previous build.
param(
    [Parameter(Mandatory=$true)][string]$ExpectedCommit,
    [Parameter(Mandatory=$true)][string]$BuildDirectory,
    [Parameter(Mandatory=$true)][string]$InstallDirectory,
    [Parameter(Mandatory=$true)][string]$EvidenceDirectory,
    [Parameter(Mandatory=$true)][string]$PythonExe,
    [string]$WarpRoot,
    [string]$SmoothPtx,
    [string]$SmoothPtxSha256,
    [string[]]$SdkArgs=@()
)
$ErrorActionPreference='Stop'
$source=(Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$head=(& git -C $source rev-parse HEAD)
if ($LASTEXITCODE -ne 0 -or !$head -or $head.Trim() -ne $ExpectedCommit -or $ExpectedCommit -notmatch '^[0-9a-f]{40}$') { throw 'Require pinned source SHA' }
$dirty=@(& git -C $source status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $dirty.Count) { throw 'Tracked source is dirty' }
$dirs=@($BuildDirectory,$InstallDirectory,$EvidenceDirectory) | ForEach-Object { [IO.Path]::GetFullPath($_).TrimEnd('\') }
foreach($p in $dirs) {
    if (Test-Path -LiteralPath $p) { throw "Require fresh directory: $p" }
    if ($p -eq $source -or $p.StartsWith($source.TrimEnd('\')+'\',[StringComparison]::OrdinalIgnoreCase)) { throw 'Directories must be outside source' }
    foreach($q in $dirs) { if($p -ne $q -and $p.StartsWith($q+'\',[StringComparison]::OrdinalIgnoreCase)){throw 'Directories must be separate'} }
}
if (@($dirs | Sort-Object -Unique).Count -ne 3) {throw 'Directories must be distinct'}
$BuildDirectory,$InstallDirectory,$EvidenceDirectory=$dirs
New-Item -ItemType Directory -Path $EvidenceDirectory | Out-Null
$ExpectedCommit | Set-Content (Join-Path $EvidenceDirectory 'head.txt')
$profile=Join-Path $source 'build_files/cmake/config/blender_stable01_clean.cmake'
# SDK paths can be supplied, not switches disabling official release features.
foreach($arg in $SdkArgs) {
    if ($arg -notmatch '^-D[A-Za-z0-9_]+(:PATH|:FILEPATH)?=.+$' -or
        $arg -match '^-D(WITH_|SCULPT_WARP_|CYCLES_.*ARCH|CMAKE_INSTALL_PREFIX|CMAKE_BUILD_TYPE|CMAKE_HOME_DIRECTORY|CMAKE_GENERATOR)') {throw "Disallowed SDK argument: $arg"}
}
# Full Cycles does not depend on Warp. Explicit candidate Smooth build is optional
# until its native qualification.
$SmoothArgs=@()
if ($SmoothPtx -or $SmoothPtxSha256) { if (!$WarpRoot) { throw 'Smooth PTX requires WarpRoot' } }
if ($WarpRoot) {
    if (!$SmoothPtx -or $SmoothPtxSha256 -notmatch '^[0-9a-fA-F]{64}    $WarpRoot=(Resolve-Path -LiteralPath $WarpRoot).Path
    foreach($part in @('warp/native/warp.h','warp/bin/warp.lib','warp/bin/warp.dll')) {
        if (!(Test-Path -LiteralPath (Join-Path $WarpRoot $part) -PathType Leaf)) { throw "Missing Warp SDK file: $part" }
    }
    $SmoothArgs=@('-DWITH_STABLE01_SMOOTH_WARP=ON',"-DSCULPT_WARP_ROOT=$WarpRoot","-DSCULPT_WARP_SMOOTH_PTX=$SmoothPtx","-DSCULPT_WARP_SMOOTH_PTX_SHA256=$SmoothPtxSha256")
}
& cmake -S $source -B $BuildDirectory -G 'Visual Studio 17 2022' -A x64 -C $profile "-DCMAKE_INSTALL_PREFIX=$InstallDirectory" @SdkArgs @SmoothArgs 2>&1 | Tee-Object -FilePath (Join-Path $EvidenceDirectory 'configure.log')
if ($LASTEXITCODE -ne 0) {throw 'Full release configure failed; inspect dependencies'}
& $PythonExe (Join-Path $PSScriptRoot 'stable01_clean_configure_check.py') --build $BuildDirectory --out (Join-Path $EvidenceDirectory 'configure-check.json')
if ($LASTEXITCODE -ne 0) {throw 'Full release configuration incomplete'}
'CONFIGURE_PASS; BUILD_AND_RENDER_NOT_RUN' | Set-Content (Join-Path $EvidenceDirectory 'status.txt')
) { throw 'Supply qualified PTX and its SHA256' }
    $SmoothPtx=(Resolve-Path -LiteralPath $SmoothPtx).Path
    if ((Get-FileHash -LiteralPath $SmoothPtx -Algorithm SHA256).Hash -ne $SmoothPtxSha256) { throw 'PTX hash mismatch' }
    $WarpRoot=(Resolve-Path -LiteralPath $WarpRoot).Path
    foreach($part in @('warp/native/warp.h','warp/bin/warp.lib','warp/bin/warp.dll')) {
        if (!(Test-Path -LiteralPath (Join-Path $WarpRoot $part) -PathType Leaf)) { throw "Missing Warp SDK file: $part" }
    }
    $SmoothArgs=@('-DWITH_STABLE01_SMOOTH_WARP=ON',"-DSCULPT_WARP_ROOT=$WarpRoot")
}
& cmake -S $source -B $BuildDirectory -G 'Visual Studio 17 2022' -A x64 -C $profile "-DCMAKE_INSTALL_PREFIX=$InstallDirectory" @SdkArgs @SmoothArgs 2>&1 | Tee-Object -FilePath (Join-Path $EvidenceDirectory 'configure.log')
if ($LASTEXITCODE -ne 0) {throw 'Full release configure failed; inspect dependencies'}
& $PythonExe (Join-Path $PSScriptRoot 'stable01_clean_configure_check.py') --build $BuildDirectory --out (Join-Path $EvidenceDirectory 'configure-check.json')
if ($LASTEXITCODE -ne 0) {throw 'Full release configuration incomplete'}
'CONFIGURE_PASS; BUILD_AND_RENDER_NOT_RUN' | Set-Content (Join-Path $EvidenceDirectory 'status.txt')
