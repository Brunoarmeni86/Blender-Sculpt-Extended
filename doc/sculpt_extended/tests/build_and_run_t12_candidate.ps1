# Reuse an existing configured VS2022 build tree; never overwrite a prior install.
param(
    [Parameter(Mandatory=$true)][string]$BuildDirectory,
    [Parameter(Mandatory=$true)][string]$InstallDirectory,
    [string]$Root = 'C:\BlenderDev',
    [string]$Fixture = '',
    [ValidateSet('Quick','Full')][string]$Mode = 'Full',
    [switch]$Benchmark,
    [string[]]$Suite = @(),
    [switch]$SkipWintab,
    [switch]$BuildOnly
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 't12_native_process.ps1')
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$BuildDirectory = (Resolve-Path -LiteralPath $BuildDirectory).Path
$InstallDirectory = [IO.Path]::GetFullPath($InstallDirectory)
if (Test-Path -LiteralPath $InstallDirectory) { throw 'Require a new install directory; never overwrite prior build' }
if (!$Fixture) { $Fixture = Join-Path $Root 'PP08_L7_FIXTURE.blend' }
if (!$BuildOnly) { $Fixture = (Resolve-Path -LiteralPath $Fixture).Path }
$head = (& git -C $repo rev-parse HEAD)
if ($LASTEXITCODE -ne 0 -or !$head) { throw 'Cannot identify source HEAD' }
$head = $head.Trim()
$dirty = @(& git -C $repo status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $dirty.Count) { throw 'Require clean tracked source' }
$cache = Join-Path $BuildDirectory 'CMakeCache.txt'
if (!(Test-Path -LiteralPath $cache -PathType Leaf)) { throw 'Select existing configured build directory containing CMakeCache.txt' }
$lines = Get-Content -LiteralPath $cache
$cacheHomeEntry = @($lines | Where-Object { $_ -like 'CMAKE_HOME_DIRECTORY:INTERNAL=*' })
$generator = @($lines | Where-Object { $_ -like 'CMAKE_GENERATOR:INTERNAL=*' })
if ($cacheHomeEntry.Count -ne 1 -or $generator.Count -ne 1) { throw 'Invalid CMake cache' }
$homePath = (Resolve-Path -LiteralPath ($cacheHomeEntry[0].Split('=',2)[1])).Path
if ($homePath -ne $repo) { throw "Build tree belongs to $homePath, not $repo" }
if ($generator[0] -ne 'CMAKE_GENERATOR:INTERNAL=Visual Studio 17 2022') { throw 'Expected existing Visual Studio 2022 build tree' }
foreach ($parent in @($repo,$BuildDirectory)) {
    if ($InstallDirectory.TrimEnd('\').StartsWith($parent.TrimEnd('\') + '\',[StringComparison]::OrdinalIgnoreCase) -or $InstallDirectory -eq $parent) {
        throw 'Install directory must be outside source and build trees'
    }
}
$cmake = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
if (!(Test-Path -LiteralPath $cmake)) {
    $cmd = Get-Command cmake.exe -ErrorAction SilentlyContinue
    if (!$cmd) { throw 'CMake not found in VS2022 or PATH' }
    $cmake = $cmd.Source
}
$log = Join-Path $Root ('T12_Build_' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff'))
New-Item -ItemType Directory -Path $log -ErrorAction Stop | Out-Null
$info = [ordered]@{source_head=$head; source=$repo; build=$BuildDirectory; install=$InstallDirectory; cmake=$cmake; status='started'}
function Save-BuildStatus { $info | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $log 'build.json') -Encoding UTF8 }
Save-BuildStatus
$oldMP = $env:CL_MPCount
try {
    $env:CL_MPCount = '2'
    # Existing SDK/library/backend settings stay in CMakeCache.
    $configureArgs = '-S "{0}" -B "{1}" "-DCMAKE_INSTALL_PREFIX={2}"' -f $repo,$BuildDirectory,$InstallDirectory
    $configureExit = Invoke-T12NativeProcess -FilePath $cmake -ArgumentLine $configureArgs -LogBase (Join-Path $log 'configure') -Live
    if ($configureExit -ne 0) { throw "CMake reconfigure failed (exit $configureExit); inspect configure.log and configure.stderr.log" }
    $buildArgs = '--build "{0}" --config Release --target INSTALL --parallel 2' -f $BuildDirectory
    $buildExit = Invoke-T12NativeProcess -FilePath $cmake -ArgumentLine $buildArgs -LogBase (Join-Path $log 'build') -Live
    if ($buildExit -ne 0) { throw "Native build or INSTALL failed (exit $buildExit); inspect build.log and build.stderr.log" }
    $exe = Join-Path $InstallDirectory 'blender.exe'
    if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw 'Installed blender.exe missing' }
    $startupArgs = '--background --factory-startup --python-expr "import bpy; print(''T12_BUILD_HASH='' + bpy.app.build_hash.decode(''ascii''))"'
    $startupExit = Invoke-T12NativeProcess -FilePath $exe -ArgumentLine $startupArgs -LogBase (Join-Path $log 'startup')
    $version = Get-Content -LiteralPath (Join-Path $log 'startup.log') -Raw
    if ($startupExit -ne 0 -or $version -notmatch 'T12_BUILD_HASH=([0-9a-fA-F]{7,40})' -or
        !$head.StartsWith($Matches[1],[StringComparison]::OrdinalIgnoreCase)) { throw 'Installed binary startup or source hash mismatch' }
    $now = (& git -C $repo rev-parse HEAD).Trim()
    $changes = @(& git -C $repo status --porcelain --untracked-files=no)
    if ($now -ne $head -or $changes.Count) { throw 'Source changed during build' }
    $info.status = 'installed'
    Save-BuildStatus
    if (!$BuildOnly) {
        & (Join-Path $PSScriptRoot 'run_t12_native_campaign.ps1') -Root $Root -Exe $exe -Fixture $Fixture -Mode $Mode -Benchmark:$Benchmark -Suite $Suite -SkipWintab:$SkipWintab
        $info.status = 'requested_suites_pass'
    }
} catch {
    $info.status = 'failed'
    $info.error = $_.ToString()
    throw
} finally {
    $env:CL_MPCount = $oldMP
    Save-BuildStatus
    Write-Host "Build reports: $log"
}
