# SPDX-License-Identifier: GPL-2.0-or-later
#Requires -Version 5.1
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidatePattern('^[0-9a-f]{40}$')]
    [string] $ExpectedCommit,
    [string] $DevelopmentRoot = 'C:\BlenderDev',
    [string] $SourceRepository = 'C:\BlenderDev\blender-github',
    [string] $Libraries,
    [string] $PythonExe,
    [string] $CudaRoot = "$env:ProgramFiles\NVIDIA GPU Computing Toolkit\CUDA\v12.8",
    [ValidateRange(1, 128)]
    [int] $Jobs = 4,
    [switch] $PreflightOnly
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$ExpectedCommit = $ExpectedCommit.ToLowerInvariant()
$remote = 'https://github.com/Brunoarmeni86/Blender-Sculpt-Extended.git'
$branchRef = 'refs/heads/fix/sym01-native-allocator-ownership'
$root = (Resolve-Path -LiteralPath $DevelopmentRoot).ProviderPath
$stamp = [DateTime]::UtcNow.ToString('yyyyMMdd_HHmmss_fff')
$run = Join-Path $root "SYMFINAL01_$($stamp)_$($ExpectedCommit.Substring(0,12))"
New-Item -ItemType Directory -Path $run -ErrorAction Stop | Out-Null
$evidence = (New-Item -ItemType Directory -Path (Join-Path $run 'evidence')).FullName
$source = Join-Path $run 'source'
$build = Join-Path $run 'build'
$install = Join-Path $run 'install'
$zip = "$run.zip"
$commands = New-Object 'System.Collections.Generic.List[object]'
$result = [ordered]@{
    result = 'FAIL'
    expected_commit = $ExpectedCommit
    phase = 'preflight'
    commands = $commands
}

# ProcessStartInfo.Arguments receives one string escaped with the Windows
# CRT rules, with no intermediate shell.
function Quote-Argument([string] $Value) {
    if ($Value.Length -gt 0 -and $Value -notmatch '[\s"]') { return $Value }
    $escaped = [regex]::Replace($Value, '(\\*)"', '$1$1\"')
    $escaped = [regex]::Replace($escaped, '(\\+)$', '$1$1')
    return '"' + $escaped + '"'
}

function Invoke-Logged {
    param(
        [string] $Name,
        [string] $Exe,
        [string[]] $Arguments,
        [string] $At = $run,
        [switch] $AllowFailure
    )
    $stdout = Join-Path $evidence "$Name.stdout.log"
    $stderr = Join-Path $evidence "$Name.stderr.log"
    Write-Host "SYMFINAL01 $Name"
    $timer = [Diagnostics.Stopwatch]::StartNew()
    # Own the process from creation. Start-Process -PassThru can return a
    # Process whose ExitCode is null for a fast child on Windows PowerShell.
    # Drain both redirected streams concurrently to avoid pipe deadlocks.
    $info = New-Object Diagnostics.ProcessStartInfo
    $info.FileName = $Exe
    $info.Arguments = (($Arguments | ForEach-Object { Quote-Argument $_ }) -join ' ')
    $info.WorkingDirectory = $At
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $process = New-Object Diagnostics.Process
    $process.StartInfo = $info
    $outFile = $null
    $errFile = $null
    $code = $null
    $peak = $null
    try {
        $outFile = [IO.File]::Create($stdout)
        $errFile = [IO.File]::Create($stderr)
        if (-not $process.Start()) { throw 'Process did not start.' }
        $outCopy = $process.StandardOutput.BaseStream.CopyToAsync($outFile)
        $errCopy = $process.StandardError.BaseStream.CopyToAsync($errFile)
        while (-not $process.WaitForExit(300)) {
            try {
                $process.Refresh()
                $sample = $process.PeakWorkingSet64
                if ($sample -gt 0 -and ($null -eq $peak -or $sample -gt $peak)) { $peak = $sample }
            }
            catch [InvalidOperationException] {}
            catch [ComponentModel.Win32Exception] {}
        }
        $process.WaitForExit()
        # Keep the function's success stream reserved for the integer exit code.
        $null = $outCopy.GetAwaiter().GetResult()
        $null = $errCopy.GetAwaiter().GetResult()
        $code = $process.ExitCode
        if ($null -eq $code) { throw 'Child exit code is unavailable.' }
    }
    catch {
        throw "${Name}: process execution or log collection failed. $($_.Exception.Message)"
    }
    finally {
        $timer.Stop()
        if ($null -ne $outFile) { $outFile.Dispose() }
        if ($null -ne $errFile) { $errFile.Dispose() }
        $commands.Add([ordered]@{
            step = $Name
            exe = $Exe
            arguments = $Arguments
            seconds = [Math]::Round($timer.Elapsed.TotalSeconds, 3)
            direct_process_peak_working_set_bytes = $peak
            exit_code = $code
        })
        $process.Dispose()
    }
    if ($code -ne 0 -and -not $AllowFailure) {
        Get-Content -LiteralPath $stderr -Tail 18 | ForEach-Object { Write-Host $_ }
        throw "$Name failed with exit code $code. See $stdout and $stderr."
    }
    return $code
}

function Read-Step([string] $Name) {
    # Empty stdout is a valid result (e.g. a clean Git status). Windows
    # PowerShell can return null from Get-Content -Raw for an empty file.
    $path = Join-Path $evidence "$Name.stdout.log"
    $value = [IO.File]::ReadAllText($path)
    if ([string]::IsNullOrEmpty($value)) { return '' }
    return $value.Trim()
}

function Restore-RuntimeLfs {
    # GitHub forks may contain LFS pointers but not the original objects.
    # Blender's own make_update.py uses this official fallback repository.
    # Only configure it in the isolated candidate, not in the user's checkout.
    $null = Invoke-Logged 'lfs-fallback-remote' $git @('remote', 'add', 'lfs-fallback',
        'https://projects.blender.org/blender/blender.git') -At $source
    $null = Invoke-Logged 'lfs-fallback-no-push' $git @('remote', 'set-url', '--push',
        'lfs-fallback', 'no_push') -At $source
    $filter = @('--include=', '--exclude=tests/files/**')
    $originExit = Invoke-Logged 'runtime-lfs' $git (@('lfs', 'pull') + $filter + @('origin')) -At $source -AllowFailure
    $null = Invoke-Logged 'runtime-lfs-origin-check' $git @('lfs', 'ls-files') -At $source
    $pattern = '^[0-9a-f]+ - (?!tests/files/)'
    if ($originExit -ne 0 -or (Select-String -LiteralPath (Join-Path $evidence 'runtime-lfs-origin-check.stdout.log') -Pattern $pattern -Quiet)) {
        $fallbackExit = Invoke-Logged 'runtime-lfs-upstream' $git (@('lfs', 'pull') + $filter + @('lfs-fallback')) -At $source -AllowFailure
        if ($fallbackExit -ne 0) {
            Write-Host "Official Blender LFS fallback exited $fallbackExit; checking materialization."
        }
    }
    $null = Invoke-Logged 'runtime-lfs-check' $git @('lfs', 'ls-files') -At $source
    $missing = @(Select-String -LiteralPath (Join-Path $evidence 'runtime-lfs-check.stdout.log') -Pattern $pattern)
    if ($missing.Count -gt 0) {
        $missing | ForEach-Object { $_.Line } | Set-Content -LiteralPath (Join-Path $evidence 'runtime-lfs-missing.txt') -Encoding UTF8
        throw "Unresolved build/runtime Git LFS payloads: $($missing.Count). See runtime-lfs-missing.txt."
    }
    # Do not silently accept failed transport even when the pointer listing is
    # empty: the final local checkout must itself complete successfully.
    $null = Invoke-Logged 'runtime-lfs-checkout' $git @('lfs', 'checkout') -At $source
}

function Convert-CMakePath([string] $Path) {
    # FindCUDA expands CUDA_TOOLKIT_ROOT_DIR inside CMake code. Native
    # Windows backslashes in that value can become invalid escapes.
    return $Path.Replace('\', '/')
}

function Assert-CleanSource([string] $Label) {
    $null = Invoke-Logged "$Label-head" $git @('rev-parse', 'HEAD') -At $source
    if ((Read-Step "$Label-head") -cne $ExpectedCommit) { throw 'Candidate source commit changed.' }
    $null = Invoke-Logged "$Label-tree" $git @('status', '--porcelain', '--untracked-files=no') -At $source
    if (Read-Step "$Label-tree") { throw 'Candidate has tracked source changes.' }
}

$exitCode = 1
try {
    $git = (Get-Command git.exe -CommandType Application | Select-Object -First 1).Source
    $python = if ($PythonExe) { (Resolve-Path -LiteralPath $PythonExe).ProviderPath } else {
        $pythonCommand = Get-Command python.exe -CommandType Application -ErrorAction SilentlyContinue |
            Where-Object Source -NotLike '*\Microsoft\WindowsApps\*' | Select-Object -First 1
        if (-not $pythonCommand) { throw 'Python 3.10+ is required. Pass its executable with -PythonExe.' }
        $pythonCommand.Source
    }
    $vswhere = Join-Path $([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    $null = Invoke-Logged 'vs2022' $vswhere @('-latest', '-products', '*',
        '-version', '[17.0,18.0)', '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
        '-property', 'installationPath')
    $vs = Read-Step 'vs2022'
    if (-not $vs) { throw 'Visual Studio 2022 with the x64 C++ toolset is required.' }
    $cmakeCommand = Get-Command cmake.exe -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1
    $cmake = if ($cmakeCommand) { $cmakeCommand.Source } else {
        Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
    }
    $cuda = (Resolve-Path -LiteralPath $CudaRoot).ProviderPath
    $null = Invoke-Logged 'cuda' (Join-Path $cuda 'bin\nvcc.exe') @('--version')
    if ((Read-Step 'cuda') -notmatch 'release 12\.8[,\s]') { throw 'CUDA Toolkit 12.8 is required.' }
    $null = Invoke-Logged 'cmake-version' $cmake @('--version')
    $null = Invoke-Logged 'python-version' $python @('-c', 'import sys; assert sys.version_info >= (3, 10); print(sys.version)')
    $null = Invoke-Logged 'git-lfs' $git @('lfs', 'version')
    $smi = Get-Command nvidia-smi.exe -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($smi) {
        $null = Invoke-Logged 'gpu' $smi.Source @('--query-gpu=name,driver_version,memory.total', '--format=csv') -AllowFailure
    }
    $result.os = [Environment]::OSVersion.VersionString
    $result.free_bytes_before = [IO.DriveInfo]::new([IO.Path]::GetPathRoot($root)).AvailableFreeSpace

    $originForCommit = $remote
    if ((Test-Path -LiteralPath (Join-Path $SourceRepository '.git')) -and
        (Invoke-Logged 'local-commit' $git @('cat-file', '-e', "$ExpectedCommit^{commit}") -At $SourceRepository -AllowFailure) -eq 0) {
        $originForCommit = (Resolve-Path -LiteralPath $SourceRepository).ProviderPath
    } else {
        $null = Invoke-Logged 'remote-branch' $git @('ls-remote', '--exit-code', $remote, $branchRef)
        if ((Read-Step 'remote-branch').Split([char]9)[0] -cne $ExpectedCommit) {
            throw 'The requested commit is absent locally and differs from the remote operational HEAD.'
        }
    }

    $null = Invoke-Logged 'git-init' $git @('init', '--quiet', $source)
    $null = Invoke-Logged 'git-origin' $git @('remote', 'add', 'origin', $remote) -At $source
    $null = Invoke-Logged 'git-fetch' $git @('fetch', '--depth=1', '--no-tags', $originForCommit, $ExpectedCommit) -At $source
    $null = Invoke-Logged 'source-pin' $git @('rev-parse', 'FETCH_HEAD') -At $source
    if ((Read-Step 'source-pin') -cne $ExpectedCommit) { throw 'Fetched source SHA differs from the requested SHA.' }
    $null = Invoke-Logged 'libraries-pin' $git @('ls-tree', $ExpectedCommit, 'lib/windows_x64') -At $source
    if ((Read-Step 'libraries-pin') -notmatch '^160000 commit ([0-9a-f]{40})\slib/windows_x64$') {
        throw 'The source does not identify a Windows x64 precompiled library commit.'
    }
    $librariesCommit = $Matches[1]
    if (-not $Libraries) {
        $candidates = @(Join-Path $SourceRepository 'lib\windows_x64')
        $candidates += @(Get-ChildItem -LiteralPath $root -Directory -Filter 'libs-windows-x64-*' |
            Select-Object -ExpandProperty FullName)
        $found = @()
        $index = 0
        foreach ($candidate in $candidates) {
            if (-not (Test-Path -LiteralPath (Join-Path $candidate '.git'))) { continue }
            $step = 'library-candidate-' + (++$index)
            if ((Invoke-Logged $step $git @('rev-parse', 'HEAD') -At $candidate -AllowFailure) -eq 0 -and
                (Read-Step $step) -ceq $librariesCommit) { $found += $candidate }
        }
        if ($found.Count -ne 1) { throw "Specify -Libraries for the Windows x64 libraries at $librariesCommit." }
        $Libraries = $found[0]
    }
    $libs = (Resolve-Path -LiteralPath $Libraries).ProviderPath
    if (-not (Test-Path -LiteralPath (Join-Path $libs '.git'))) { throw 'Library directory must be its own Git checkout.' }
    $null = Invoke-Logged 'libraries-head' $git @('rev-parse', 'HEAD') -At $libs
    if ((Read-Step 'libraries-head') -cne $librariesCommit) { throw 'Precompiled Windows library commit differs from the source pin.' }
    $null = Invoke-Logged 'libraries-files' $git @('lfs', 'ls-files') -At $libs
    if (Select-String -LiteralPath (Join-Path $evidence 'libraries-files.stdout.log') -Pattern '^[0-9a-f]+ - ' -Quiet) {
        throw 'The pinned Windows library checkout contains unmaterialized Git LFS files.'
    }
    $null = Invoke-Logged 'libraries-tracked' $git @('-c', 'core.fsmonitor=false', '--no-optional-locks',
        'status', '--porcelain', '--untracked-files=no') -At $libs
    if (Read-Step 'libraries-tracked') { throw 'The pinned Windows library checkout has tracked modifications.' }
    $result.source_commit = $ExpectedCommit
    $result.libraries = $libs
    $result.libraries_commit = $librariesCommit

    if ($PreflightOnly) {
        $result.result = 'PREFLIGHT_PASS'
        $exitCode = 0
    } else {
        $result.phase = 'checkout'
        $priorSmudge = [Environment]::GetEnvironmentVariable('GIT_LFS_SKIP_SMUDGE', 'Process')
        try {
            $env:GIT_LFS_SKIP_SMUDGE = '1'
            $null = Invoke-Logged 'checkout' $git @('checkout', '--detach', $ExpectedCommit) -At $source
        }
        finally {
            [Environment]::SetEnvironmentVariable('GIT_LFS_SKIP_SMUDGE', $priorSmudge, 'Process')
        }
        # The campaign generates its own .blend files. Fetch all build/runtime
        # assets, excluding the separate tests/files corpus.
        Restore-RuntimeLfs
        Assert-CleanSource 'prebuild'
        $result.phase = 'configure-build-install'
        $preset = Join-Path $source 'build_files\cmake\config\blender_release.cmake'
        $cmakeCuda = Convert-CMakePath $cuda
        $null = Invoke-Logged 'configure' $cmake @('-S', (Convert-CMakePath $source),
            '-B', (Convert-CMakePath $build), '-G', 'Visual Studio 17 2022', '-A', 'x64',
            '-C', (Convert-CMakePath $preset), "-DCMAKE_GENERATOR_INSTANCE=$(Convert-CMakePath $vs)",
            "-DLIBDIR:PATH=$(Convert-CMakePath $libs)", "-DCMAKE_INSTALL_PREFIX:PATH=$(Convert-CMakePath $install)",
            "-DCUDAToolkit_ROOT:PATH=$cmakeCuda", "-DCUDA_TOOLKIT_ROOT_DIR:PATH=$cmakeCuda",
            "-DCUDA_NVCC_EXECUTABLE:FILEPATH=$cmakeCuda/bin/nvcc.exe",
            '-DWITH_CYCLES_CUDA_BINARIES=ON',
            '-DCYCLES_CUDA_BINARIES_ARCH=sm_86', '-DWITH_OPENSUBDIV=ON')
        $null = Invoke-Logged 'compile' $cmake @('--build', $build, '--config', 'Release', '--parallel', "$Jobs")
        $null = Invoke-Logged 'install' $cmake @('--install', $build, '--config', 'Release')
        Assert-CleanSource 'postbuild'
        Copy-Item -LiteralPath (Join-Path $build 'CMakeCache.txt') -Destination $evidence
        $blender = (Resolve-Path -LiteralPath (Join-Path $install 'blender.exe')).ProviderPath
        $hash = (Get-FileHash -LiteralPath $blender -Algorithm SHA256).Hash.ToLowerInvariant()
        $result.binary = $blender
        $result.binary_sha256 = $hash
        $result.phase = 'native'
        $tests = Join-Path $source 'doc\sculpt_extended\tests'
        $ordinary = Join-Path $evidence 'ordinary'
        $corrected = Join-Path $evidence 'corrected'
        $null = Invoke-Logged 'blender-version' $blender @('--version')
        $ordinaryExit = Invoke-Logged 'opmatrix' $python @((Join-Path $tests 'run_full_bse_sym01_native.py'),
            '--blender', $blender, '--expected-binary', $hash, '--expected-build-hash', $ExpectedCommit,
            '--output', $ordinary, '--scope', 'bse', '--opmatrix') -AllowFailure
        $correctedExit = Invoke-Logged 'corrected' $python @((Join-Path $tests 'run_full_bse_sym01_corrected_native.py'),
            '--blender', $blender, '--expected-binary', $hash, '--expected-build-hash', $ExpectedCommit,
            '--out', $corrected, '--timeout', '600') -AllowFailure
        $gateExit = Invoke-Logged 'qualification' $python @((Join-Path $tests 'verify_full_bse_sym01_qualification.py'),
            '--ordinary', (Join-Path $ordinary 'results.json'), '--corrected', (Join-Path $corrected 'summary.json'),
            '--source', $ExpectedCommit, '--binary', $hash,
            '--output', (Join-Path $evidence 'qualification.json')) -AllowFailure
        if ($ordinaryExit -or $correctedExit -or $gateExit -or
            (Get-FileHash -LiteralPath $blender -Algorithm SHA256).Hash.ToLowerInvariant() -cne $hash) {
            throw 'Native campaign failed, evidence is incomplete, or the executable changed.'
        }
        $result.result = 'BOUNDED_NATIVE_PASS'
        $exitCode = 0
    }
}
catch {
    $result.error = $_.Exception.Message
    $result.error_id = $_.FullyQualifiedErrorId
    $result.error_position = $_.InvocationInfo.PositionMessage
    $result.error_stack = $_.ScriptStackTrace
    [Console]::Error.WriteLine($result.error)
    [Console]::Error.WriteLine($result.error_position)
}
finally {
    try {
        $result.free_bytes_after = [IO.DriveInfo]::new([IO.Path]::GetPathRoot($root)).AvailableFreeSpace
        $result | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $evidence 'windows-run.json') -Encoding UTF8
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        [IO.Compression.ZipFile]::CreateFromDirectory($evidence, $zip, [IO.Compression.CompressionLevel]::Optimal, $true)
        Write-Host "SYMFINAL01 evidence: $zip"
    }
    catch {
        [Console]::Error.WriteLine("Evidence packaging failed; directory: $evidence. $($_.Exception.Message)")
        $exitCode = 1
    }
}
exit $exitCode
