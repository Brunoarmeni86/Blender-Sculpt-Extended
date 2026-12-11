# One pinned native build; RC1B and XPERF diagnostics on the same binary.
param(
    [Parameter(Mandatory=$true)][string]$ExpectedCommit,
    [string]$Root = 'C:\BlenderDev',
    [string]$BuildDirectory = '',
    [ValidateRange(2,32)][int]$Repeats = 11,
    [ValidateRange(60,86400)][int]$TimeoutSeconds = 1800,
    [switch]$WordOperationalOnly,
    [switch]$PbvhOperationalOnly,
    [switch]$SubdivOperationalOnly,
    [switch]$NormalsOperationalOnly,
    [switch]$ScratchOperationalOnly,
    [switch]$CommitOperationalOnly,
    [switch]$AssignOperationalOnly,
    [switch]$TangentSparseOperationalOnly,
    [switch]$PageOperationalOnly,
    [switch]$RegionalDomainOnly,
    [switch]$OperationalAll,
    [switch]$CleanRelease,
    [switch]$PersistenceOnly,
    [string]$PythonExe = ''
)
$ErrorActionPreference = 'Stop'
# Windows PowerShell ignores this setting; PS 7 must preserve diagnostic exit 2.
$PSNativeCommandUseErrorActionPreference = $false
. (Join-Path $PSScriptRoot 't12_native_process.ps1')
$Source = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$Root = (Resolve-Path -LiteralPath $Root).Path
$Stamp = Get-Date -Format 'yyyyMMdd_HHmmss_fff'
$Campaign = Join-Path $Root "STABLE01_XPERF_$Stamp"
$Install = Join-Path $Root "install-stable01-xperf-$Stamp"
$Archive = "$Campaign.zip"
New-Item -ItemType Directory -Path $Campaign -ErrorAction Stop | Out-Null
$Failure = $null
Push-Location $Source
try {
    $Head = (& git rev-parse HEAD).Trim()
    if ($LASTEXITCODE -ne 0 -or $ExpectedCommit -notmatch '^[0-9a-f]{40}$' -or
        $Head -ne $ExpectedCommit) { throw 'Require exact reviewed source HEAD' }
    $Dirty = @(& git status --porcelain --untracked-files=no)
    if ($LASTEXITCODE -ne 0 -or $Dirty.Count) { throw 'Tracked source is dirty' }

    if (!$BuildDirectory) {
        $Candidates = @(
            Get-ChildItem -LiteralPath $Root -Directory | ForEach-Object {
                $Cache = Join-Path $_.FullName 'CMakeCache.txt'
                if (Test-Path -LiteralPath $Cache -PathType Leaf) {
                    $Lines = Get-Content -LiteralPath $Cache
                    $CacheHome = @($Lines | Where-Object { $_ -like 'CMAKE_HOME_DIRECTORY:INTERNAL=*' })
                    $Generator = @($Lines | Where-Object { $_ -eq 'CMAKE_GENERATOR:INTERNAL=Visual Studio 17 2022' })
                    if ($CacheHome.Count -eq 1 -and $Generator.Count -eq 1) {
                        $CachedSource = Resolve-Path -LiteralPath ($CacheHome[0].Split('=',2)[1]) -ErrorAction SilentlyContinue
                        if ($CachedSource -and $CachedSource.Path -eq $Source) {
                            Get-Item -LiteralPath $Cache
                        }
                    }
                }
            }
        )
        if ($Candidates.Count -ne 1) {
            $Candidates | Select-Object DirectoryName,LastWriteTime | Format-Table | Out-String |
                Out-File (Join-Path $Campaign 'build_candidates.txt')
            throw "Expected one compatible idle build tree; found $($Candidates.Count). Supply -BuildDirectory explicitly."
        }
        $BuildDirectory = $Candidates[0].DirectoryName
    }

    $Runner = Join-Path $PSScriptRoot 'run_perf06_f20_campaign.py'
    $Python = if ($PythonExe) { (Get-Command $PythonExe -ErrorAction Stop).Source } else { (Get-Command python -ErrorAction Stop).Source }
    $Focused = @(@($WordOperationalOnly, $PbvhOperationalOnly, $SubdivOperationalOnly, $NormalsOperationalOnly, $ScratchOperationalOnly, $CommitOperationalOnly, $AssignOperationalOnly, $TangentSparseOperationalOnly, $PageOperationalOnly, $RegionalDomainOnly, $OperationalAll) | Where-Object { $_.IsPresent })
    if ($PersistenceOnly -and ($CleanRelease -or $Focused.Count)) { throw 'PersistenceOnly is a separate focused suite' }
    if ($CleanRelease -and $Focused.Count) { throw 'CleanRelease includes all focused suites; do not combine switches' }
    if ($Focused.Count -gt 1) { throw 'Select only one focused suite or -OperationalAll' }
    $Suites = if ($PersistenceOnly) { @('stable01-rc2-shadow') } elseif ($WordOperationalOnly) { @('stable01-word-operational') } elseif ($PbvhOperationalOnly) { @('stable01-pbvh-operational') } elseif ($SubdivOperationalOnly) { @('stable01-subdiv-operational') } elseif ($NormalsOperationalOnly) { @('stable01-normals-operational') } elseif ($ScratchOperationalOnly) { @('stable01-scratch-operational') } elseif ($AssignOperationalOnly) { @('stable01-assign-operational') } elseif ($TangentSparseOperationalOnly) { @('stable01-assign-operational','stable01-tangent-operational','stable01-sparse-operational') } elseif ($PageOperationalOnly) { @('stable01-page-operational') } elseif ($RegionalDomainOnly) { @('stable01-domain-operational') } elseif ($CommitOperationalOnly) { @('stable01-scratch-operational','stable01-compose-operational','stable01-assign-operational','stable01-tangent-operational','stable01-sparse-operational','stable01-page-operational') } elseif ($OperationalAll -or $CleanRelease) { @('stable01-word-operational','stable01-pbvh-operational','stable01-subdiv-operational','stable01-normals-operational','stable01-scratch-operational','stable01-compose-operational','stable01-assign-operational','stable01-tangent-operational','stable01-sparse-operational','stable01-page-operational','stable01-domain-operational') } else { @('stable01-rc1b-audit','stable01-xperf-audit') }
    if (!$SubdivOperationalOnly -and !$NormalsOperationalOnly) {
        & $Python -c "import numpy; print(numpy.__version__)"
        if ($LASTEXITCODE -ne 0) { throw "NumPy missing in runner interpreter $Python. Install NumPy there or pass -PythonExe with a NumPy-enabled interpreter." }
    }
    & $Python $Runner --self-test
    if ($LASTEXITCODE -ne 0) { throw 'Campaign self-test failed' }
    if ($CleanRelease) {
        $Suites += @('stable01-rc1b-audit','stable01-xperf-audit','stable01-rc2-shadow')
        & $Python (Join-Path $PSScriptRoot 'stable01_clean_configure_check.py') --build $BuildDirectory --out (Join-Path $Campaign 'clean-configure-before.json')
        if ($LASTEXITCODE -ne 0) { throw 'Incomplete full Release configuration' }
    }
    & (Join-Path $PSScriptRoot 'build_and_run_t12_candidate.ps1') -BuildDirectory $BuildDirectory -InstallDirectory $Install -Root $Campaign -BuildOnly -SkipWintab

    $Exe = Join-Path $Install 'blender.exe'
    if (!(Test-Path -LiteralPath $Exe -PathType Leaf)) { throw 'Installed blender.exe missing' }
    $BinaryHash = (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash
    Get-FileHash -LiteralPath $Exe -Algorithm SHA256 | Format-List | Out-File (Join-Path $Campaign 'binary_sha256.txt')
    & $Exe --version | Out-File (Join-Path $Campaign 'blender_version.txt')
    if ($LASTEXITCODE -ne 0) { throw 'Version check failed' }

    if ($CleanRelease) {
        & $Python (Join-Path $PSScriptRoot 'stable01_clean_configure_check.py') --build $BuildDirectory --out (Join-Path $Campaign 'clean-configure-after.json')
        if ($LASTEXITCODE -ne 0) { throw 'Incomplete full Release configuration after install' }
        $ProbeArgs = '--background --factory-startup --python-exit-code 1 --python "{0}" -- "{1}"' -f (Join-Path $PSScriptRoot 'stable01_clean_device_probe.py'),(Join-Path $Campaign 'cycles-devices.json')
        $ProbeExit = Invoke-T12NativeProcess -FilePath $Exe -ArgumentLine $ProbeArgs -LogBase (Join-Path $Campaign 'cycles-device-probe') -Live
        if ($ProbeExit -ne 0) { throw "Installed Cycles device probe failed (exit $ProbeExit)" }
        $Kernels=@(Get-ChildItem -LiteralPath $Install -Recurse -File |
            Where-Object { $_.Extension -in @('.cubin','.ptx','.zst','.hsaco','.fatbin','.bin') -and $_.FullName -match 'cycles' } |
            ForEach-Object { [pscustomobject]@{path=$_.FullName.Substring($Install.Length); bytes=$_.Length; sha256=(Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash} })
        ConvertTo-Json -InputObject $Kernels -Depth 3 | Set-Content (Join-Path $Campaign 'cycles-kernel-inventory.json')
        $CacheText=Get-Content -LiteralPath (Join-Path $BuildDirectory 'CMakeCache.txt')
        $SmoothEnabled=@($CacheText | Where-Object { $_ -eq 'WITH_STABLE01_SMOOTH_WARP:BOOL=ON' }).Count -eq 1
        if ($SmoothEnabled) {
            $Pin=@($CacheText | Where-Object { $_ -like 'SCULPT_WARP_SMOOTH_PTX_SHA256:STRING=*' })
            $InstalledPtx=Join-Path $Install 'bse_smooth_a3.ptx'
            $InstalledWarp=Join-Path $Install 'warp.dll'
            if ($Pin.Count -ne 1 -or !(Test-Path -LiteralPath $InstalledPtx -PathType Leaf) -or
                !(Test-Path -LiteralPath $InstalledWarp -PathType Leaf)) { throw 'Missing packaged Smooth dependencies' }
            if ((Get-FileHash -LiteralPath $InstalledPtx -Algorithm SHA256).Hash -ne $Pin[0].Split('=',2)[1]) { throw 'Installed Smooth PTX mismatch' }
            Get-FileHash -LiteralPath @($InstalledPtx,$InstalledWarp) -Algorithm SHA256 |
                ConvertTo-Json -Depth 3 | Set-Content (Join-Path $Campaign 'smooth-package-hashes.json')
        }
        else { 'SMOOTH_NOT_BUILT; REQUIRED_FOR_FINAL_RELEASE' | Set-Content (Join-Path $Campaign 'smooth-package-status.txt') }
        'CONFIGURE_AND_ENUMERATION_ONLY; RENDER_NOT_RUN; SMOOTH_NATIVE_NOT_RUN; RELEASE_NOT_AUTHORIZED' |
            Set-Content (Join-Path $Campaign 'clean-gates.txt')
    }
    $NonzeroSuites=@()
    foreach ($Suite in $Suites) {
        if ((Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash -ne $BinaryHash) { throw 'Binary changed' }
        $Now = (& git rev-parse HEAD).Trim()
        $Dirty = @(& git status --porcelain --untracked-files=no)
        if ($LASTEXITCODE -ne 0 -or $Now -ne $Head -or $Dirty.Count) { throw 'Source changed' }
        $RunRoot = Join-Path $Campaign $Suite
        New-Item -ItemType Directory -Path $RunRoot | Out-Null
        Write-Host "START: $Suite"
        & $Python $Runner --blender $Exe --binary-commit $Head --root $RunRoot --suite $Suite --repeats $Repeats --timeout $TimeoutSeconds
        $NativeExit = $LASTEXITCODE
        "$($Suite): $NativeExit" | Out-File (Join-Path $Campaign 'campaign_exits.txt') -Append
        Write-Host "EXIT: $NativeExit"
        if ($NativeExit -ne 0) { $NonzeroSuites += $Suite }
    }
    # Keep bake validation distinct: these suites do not exercise baking.
    "BAKE: NOT_RUN (requires separate pixel-parity fixtures)" |
        Out-File (Join-Path $Campaign 'campaign_exits.txt') -Append
    if (($CleanRelease -or $PersistenceOnly) -and $NonzeroSuites.Count) { throw ('Native suites require review: '+($NonzeroSuites -join ', ')) }
}
catch {
    $Failure = $_
    $_ | Out-String | Out-File (Join-Path $Campaign 'failure.txt')
    Write-Warning $_
}
finally {
    Pop-Location
    # Prefer system tar for ZIP64-capable archives; keep source reports if archiving fails.
    $Tar = Get-Command tar.exe -ErrorAction SilentlyContinue
    if ($Tar) {
        & $Tar.Source -a -cf $Archive -C $Campaign .
        if ($LASTEXITCODE -ne 0) { Write-Warning "Archive creation failed; reports remain in $Campaign" }
    }
    else {
        Compress-Archive -Path "$Campaign\*" -DestinationPath $Archive -CompressionLevel Fastest
    }
    Write-Host "REPORTS: $Campaign"
    if (Test-Path -LiteralPath $Archive -PathType Leaf) { Write-Host "ARCHIVE: $Archive" }
}
if ($Failure) { throw $Failure }
