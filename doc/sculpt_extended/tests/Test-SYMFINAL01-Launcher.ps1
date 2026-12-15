# SPDX-License-Identifier: GPL-2.0-or-later
#Requires -Version 5.1
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$tokens = $null
$errors = $null
$launcher = Join-Path $PSScriptRoot 'Run-SYMFINAL01-Windows.ps1'
$ast = [System.Management.Automation.Language.Parser]::ParseFile($launcher, [ref]$tokens, [ref]$errors)
if ($errors.Count) { throw "Launcher parse errors: $errors" }
foreach ($name in @('Quote-Argument', 'Invoke-Logged', 'Read-Step', 'Restore-RuntimeLfs', 'Convert-CMakePath')) {
    $fn = $ast.Find({ param($n)
        $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq $name
    }, $true)
    if (-not $fn) { throw "Missing $name" }
    . ([scriptblock]::Create($fn.Extent.Text))
}
$run = Join-Path ([IO.Path]::GetTempPath()) ('symfinal01 launcher ' + [guid]::NewGuid())
$null = New-Item -ItemType Directory -Path $run
$evidence = $run
$commands = New-Object 'System.Collections.Generic.List[object]'
$exeName = if ($PSVersionTable.PSEdition -eq 'Desktop') { 'powershell.exe' } else { 'pwsh.exe' }
$exe = Join-Path $PSHOME $exeName
function Child-Args([string] $Body) {
    $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($Body))
    return @('-NoProfile', '-NonInteractive', '-EncodedCommand', $encoded)
}
try {
    for ($i = 0; $i -lt 3; ++$i) {
        $name = "quick-$i"
        $code = Invoke-Logged $name $exe (Child-Args '[Console]::Out.WriteLine("OK"); exit 0')
        if ($code -isnot [int] -or $code -ne 0 -or $commands[$commands.Count-1].exit_code -ne 0) {
            throw 'Successful child exit code was lost.'
        }
        if ((Get-Content (Join-Path $evidence "$name.stdout.log") -Raw).Trim() -ne 'OK') {
            throw 'Child output was lost.'
        }
    }
    $code = Invoke-Logged 'nonzero' $exe (Child-Args '[Console]::Error.WriteLine("ERR"); exit 7') -AllowFailure
    if ($code -isnot [int] -or $code -ne 7 -or $commands[$commands.Count-1].exit_code -ne 7) { throw 'Nonzero exit lost.' }
    if ((Get-Content (Join-Path $evidence 'nonzero.stderr.log') -Raw).Trim() -ne 'ERR') { throw 'Stderr lost.' }
    $refused = $false
    try { $null = Invoke-Logged 'required' $exe (Child-Args 'exit 9') }
    catch { $refused = $_.Exception.Message -like '*exit code 9*' }
    if (-not $refused) { throw 'Required failure was not rejected.' }
    $code = Invoke-Logged 'pipes' $exe (Child-Args '[Console]::Out.Write("x" * 131072); [Console]::Error.Write("y" * 131072); exit 0')
    if ($code -isnot [int] -or $code -ne 0 -or (Get-Item (Join-Path $evidence 'pipes.stdout.log')).Length -ne 131072 -or
        (Get-Item (Join-Path $evidence 'pipes.stderr.log')).Length -ne 131072) { throw 'Pipe drain failed.' }
    $null = Invoke-Logged 'empty' $exe (Child-Args 'exit 0')
    if ((Read-Step 'empty') -ne '') { throw 'Empty stdout was not handled.' }
    $cudaPath = Convert-CMakePath 'C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v12.8'
    if ($cudaPath -cne 'C:/Program Files/NVIDIA GPU Computing Toolkit/CUDA/v12.8') {
        throw 'CMake CUDA path normalization failed.'
    }
    if ((Convert-CMakePath $cudaPath) -cne $cudaPath) { throw 'CMake path conversion is not idempotent.' }
    Write-Host 'SYMFINAL01_LAUNCHER_PROCESS_PASS'
}
finally {
    Get-ChildItem -LiteralPath $run -File -Filter '*.log' | ForEach-Object {
        Remove-Item -LiteralPath $_.FullName
    }
    [IO.Directory]::Delete($run)
}
