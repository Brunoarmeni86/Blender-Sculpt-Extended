param(
    [string]$Root = 'C:\BlenderDev\PORT54_BASELINE_cb2693cfa64e',
    [switch]$Build
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$Target = 'cb2693cfa64ec17e028002694d11d864c3442bce'
function Invoke-Checked {
    param([string]$Exe, [string[]]$Arguments)
    & $Exe @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Exe failed: $LASTEXITCODE" }
}
$Root = [IO.Path]::GetFullPath($Root)
if ($Root -match '\s') { throw 'Official Windows build requires paths without spaces.' }
$Source = Join-Path $Root 'source'
$BuildDir = Join-Path $Root 'build-release'
if (Test-Path $Root) { throw 'Choose a new directory; this script never reuses or deletes existing trees.' }
Invoke-Checked git @('lfs','version')
New-Item -ItemType Directory -Path $Root | Out-Null
Invoke-Checked git @('init',$Source)
Invoke-Checked git @('-C',$Source,'remote','add','origin','https://github.com/blender/blender.git')
Invoke-Checked git @('-C',$Source,'fetch','--depth=1','--no-tags','origin',$Target)
Invoke-Checked git @('-C',$Source,'checkout','--detach',$Target)
$Actual = (& git -C $Source rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $Actual -ne $Target) { throw 'Wrong upstream source revision.' }
$Dirty = & git -C $Source status --porcelain
if ($LASTEXITCODE -ne 0 -or $Dirty) { throw 'Upstream checkout is not clean.' }
Invoke-Checked git @('-C',$Source,'submodule','update','--init','--checkout','--','lib/windows_x64')
$Lib = Join-Path $Source 'lib\windows_x64'
Invoke-Checked git @('-C',$Lib,'lfs','pull')
Invoke-Checked git @('-C',$Lib,'lfs','fsck')
$ExpectedLib = ((& git -C $Source ls-tree HEAD -- lib/windows_x64) -split '\s+')[2]
$ActualLib = (& git -C $Lib rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $ActualLib -ne $ExpectedLib) { throw 'Dependency pin mismatch.' }
$Info = [ordered]@{
    source = $Source
    source_sha = $Actual
    library_sha = $ActualLib
    build_dir = $BuildDir
    profile = 'official release VS2022 x64'
    build_result = 'NOT_RUN'
}
$Receipt = Join-Path $Root 'port54_baseline.json'
$Info | ConvertTo-Json | Set-Content -Encoding UTF8 $Receipt
if ($Build) {
    Push-Location $Source
    try {
        Invoke-Checked (Join-Path $Source 'make.bat') @('release','2022','builddir',$BuildDir)
        $Exe = Join-Path $BuildDir 'bin\Release\blender.exe'
        if (!(Test-Path $Exe)) { throw "Expected Blender executable missing: $Exe" }
        Invoke-Checked $Exe @('--version')
        Invoke-Checked $Exe @('--background','--factory-startup','--python-exit-code','1','--python-expr','import bpy; assert bpy.app.version[:2] == (5,4)')
        $Info['build_result'] = 'STARTUP_PASS'
        $Info['binary_sha256'] = (Get-FileHash -Algorithm SHA256 $Exe).Hash
    } catch {
        $Info['build_result'] = 'FAIL'
        throw
    } finally {
        Pop-Location
        $Info | ConvertTo-Json | Set-Content -Encoding UTF8 $Receipt
    }
}
Write-Output "PORT54 baseline receipt: $Receipt"
