# T09.9 candidate validation: installed native build only, no source changes.
param(
    [string]$Root = 'C:\BlenderDev',
    [string]$Exe = '',
    [string]$Fixture = '',
    [switch]$SkipWintab,
    [switch]$NativeOnly
)
$ErrorActionPreference = 'Stop'
if (!$Exe) { $Exe = Join-Path $Root 'install-polypaint-t09\blender.exe' }
if (!$Fixture) { $Fixture = Join-Path $Root 'PP08_L7_FIXTURE.blend' }
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if (!(Test-Path -LiteralPath $Exe -PathType Leaf)) { throw "Missing installed candidate: $Exe" }
if (!$NativeOnly -and !(Test-Path -LiteralPath $Fixture -PathType Leaf)) { throw "Missing original L7 fixture: $Fixture" }
$head = (& git -C $repo rev-parse HEAD)
if ($LASTEXITCODE -ne 0 -or !$head) { throw 'Cannot identify source HEAD' }
$changes = (& git -C $repo status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $changes) { throw 'Source tree has tracked changes; require a reproducible candidate' }
$hash = (& $Exe --background --factory-startup --python-expr "import bpy; print('T09_BUILD_HASH=' + bpy.app.build_hash.decode('ascii'))" 2>&1 | Out-String)
if ($LASTEXITCODE -ne 0 -or $hash -notmatch 'T09_BUILD_HASH=([0-9a-fA-F]{7,40})') { throw "Cannot identify candidate build hash: $hash" }
$built = $Matches[1]
if (!$head.Trim().StartsWith($built, [StringComparison]::OrdinalIgnoreCase)) { throw "Candidate hash $built does not match source HEAD $head" }
Write-Host "T09 source HEAD $head / binary $built"
$launch = Join-Path $PSScriptRoot 'start_pp10_interactive.ps1'
$common = @{ Root=$Root; Exe=$Exe; Profile=$true; FaceSetsAudit=$true; SkipWintab=[bool]$SkipWintab }
# First validate the baseline native path in isolated subprocesses.
& $launch @common -NativeSmoke
if (!$NativeOnly) {
    # Establish a dense baseline before enabling new boundary/overlay flags.
    & $launch @common -DenseSmoke -DenseFaceSetSmoke -Fixture $Fixture
    # Test the cumulative legacy V17 path, isolated from the duplicated draw layout.
    & $launch @common -DenseSmoke -DenseFaceSetSmoke -Fixture $Fixture -L0Master -CoarseBoundaryT09 -FaceSetSafeWrites -QuadSharedT09
}
Write-Host 'T09_CANDIDATE_FUNCTIONAL_PASS (native suite, plus dense suites unless NativeOnly)'
Write-Host 'Manual viewport quad/drag inspection, RC2-specific sparse Undo test and benchmark remain separate gates.'
