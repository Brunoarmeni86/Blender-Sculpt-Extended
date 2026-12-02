# T09.9 candidate validation: installed native build only, no source changes.
param(
    [string]$Root = 'C:\BlenderDev',
    [string]$Exe = '',
    [string]$Fixture = '',
    [switch]$SkipWintab,
    [switch]$NativeOnly,
    [switch]$ExhaustiveT09,
    [switch]$CellAuditT10,
    [switch]$SharedAuditT12,
    [ValidateRange(1,20)][int]$StressRepeats = 5
)
$ErrorActionPreference = 'Stop'
if ($NativeOnly -and ($ExhaustiveT09 -or $CellAuditT10 -or $SharedAuditT12)) { throw 'Extended audits require dense suites' }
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
    & $launch @common -DenseSmoke -DenseFaceSetSmoke -Fixture $Fixture -OracleT09:$ExhaustiveT09
    # Keep the already accepted cumulative fixture sequence isolated.
    & $launch @common -DenseSmoke -DenseFaceSetSmoke -Fixture $Fixture -L0Master -CoarseBoundaryT09 -FaceSetSafeWrites -QuadSharedT09 -OracleT09:$ExhaustiveT09
    if ($ExhaustiveT09) {
        # Separate stress from the seeded coarse boundary fixture.
        & $launch @common -DenseSmoke -DenseFaceSetSmoke -Fixture $Fixture -OracleT09 -StressT09 $StressRepeats
        & $launch @common -DenseSmoke -DenseFaceSetSmoke -Fixture $Fixture -L0Master -CoarseBoundaryT09 -FaceSetSafeWrites -QuadSharedT09 -OracleT09 -ProtectionT09 -RoundtripT09
        & $launch @common -DenseSmoke -DenseFaceSetSmoke -Fixture $Fixture -L0Master -CoarseBoundaryT09 -FaceSetSafeWrites -QuadSharedT09 -OracleT09 -RetainedProtectionT09
        Write-Host 'T09_EXTENDED_NATIVE_MATRIX_PASS'
    }
    if ($CellAuditT10) {
        # Isolate real raycast/selection evidence from the protection fixtures.
        & $launch @common -DenseSmoke -DenseFaceSetSmoke -Fixture $Fixture -L0Master -CoarseBoundaryT09 -FaceSetSafeWrites -QuadSharedT09 -OracleT09 -CellPickT10
        Write-Host 'T10_NATIVE_CELL_AUDIT_MATRIX_PASS'
    }
    if ($SharedAuditT12) {
        & $launch @common -DenseSmoke -DenseFaceSetSmoke -Fixture $Fixture -OracleT09 -SharedT12
        Write-Host 'T12_NATIVE_SHARED_AUDIT_MATRIX_PASS'
    }
}
Write-Host 'T09_CANDIDATE_FUNCTIONAL_PASS (native suite, plus dense suites unless NativeOnly)'
Write-Host 'Manual viewport quad/drag inspection, RC2-specific sparse Undo test and benchmark remain separate gates.'
