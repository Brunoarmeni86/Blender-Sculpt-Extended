# CINC V05 standalone native validation. Requires an x64 VS Developer shell.
# Does not configure or compile Blender; does not change repository files.
[CmdletBinding()]
param(
    [string]$SourceRoot = (Join-Path $PSScriptRoot '..\..\..'),
    [string]$OutputRoot = (Join-Path $env:TEMP 'CINC1848_NATIVE'),
    [string]$Architecture = 'sm_86',
    [string]$CyclesTrace,
    [string]$Python = 'python'
)
$ErrorActionPreference = 'Stop'
if ($Architecture -notmatch '^sm_[0-9]{2,3}$') { throw 'Invalid CUDA architecture' }
$SourceRoot = (Resolve-Path -LiteralPath $SourceRoot).Path
$fixture = Join-Path $SourceRoot 'doc\sculpt_extended\tests\cinc1848_relief_gpu_v03.cu'
$reference = Join-Path $SourceRoot 'doc\sculpt_extended\tests\cinc1848_reference_v01.py'
if (!(Test-Path -LiteralPath $fixture -PathType Leaf)) { throw 'Missing CUDA fixture' }
if (!(Test-Path -LiteralPath $reference -PathType Leaf)) { throw 'Missing Python reference' }
$nvcc = (Get-Command nvcc.exe -ErrorAction Stop).Source
$null = Get-Command cl.exe -ErrorAction Stop
$git = (Get-Command git.exe -ErrorAction Stop).Source
$py = (Get-Command $Python -ErrorAction Stop).Source
$head = (& $git -C $SourceRoot rev-parse HEAD)
if ($LASTEXITCODE -ne 0) { throw 'Cannot identify source HEAD' }
$head = ($head | Select-Object -First 1).Trim()
if ($head -notmatch '^[0-9a-f]{40,64}$') { throw 'Invalid source HEAD' }
$dir = Join-Path $OutputRoot ("CINC1848_{0}_{1}" -f (Get-Date -Format 'yyyyMMdd_HHmmss_fff'), ([Guid]::NewGuid().ToString('N').Substring(0,8)))
$null = New-Item -ItemType Directory -Path $dir -Force
$dir = (Resolve-Path -LiteralPath $dir).Path
$exe = Join-Path $dir 'cinc_relief.exe'
$report = [ordered]@{
    schema = 'bse.cinc1848-native/1'
    source = $SourceRoot
    head = $head
    fixture_sha256 = (Get-FileHash -LiteralPath $fixture -Algorithm SHA256).Hash
    reference_sha256 = (Get-FileHash -LiteralPath $reference -Algorithm SHA256).Hash
    nvcc = $nvcc
    architecture = $Architecture
    standalone_python = 'NOT_RUN'
    standalone_cuda = 'NOT_RUN'
    cycles_trace = 'NOT_REQUESTED'
    native_blender_build = 'NOT_TESTED'
    performance = 'NOT_TESTED'
}
function Invoke-Logged([string]$Program, [string]$Arguments, [string]$Label) {
    $p = Start-Process -FilePath $Program -ArgumentList $Arguments -WorkingDirectory $dir -NoNewWindow -Wait -PassThru -RedirectStandardOutput (Join-Path $dir "$Label.stdout.txt") -RedirectStandardError (Join-Path $dir "$Label.stderr.txt")
    return $p.ExitCode
}
function Quote-Arg([string]$Value) {
    if ($Value.Contains('"')) { throw 'Unsupported quote in path' }
    return ('"' + $Value + '"')
}
try {
    $report.nvcc_version_exit = Invoke-Logged $nvcc '--version' 'nvcc-version'
    $report.standalone_python = 'FAIL'
    if ((Invoke-Logged $py ((Quote-Arg $reference) + ' -v') 'python') -ne 0) { throw 'Python reference failed' }
    $report.standalone_python = 'PASS'
    $report.standalone_cuda = 'FAIL'
    $args = '-std=c++17 -arch=' + $Architecture + ' --fmad=false ' + (Quote-Arg $fixture) + ' -o ' + (Quote-Arg $exe)
    if ((Invoke-Logged $nvcc $args 'cuda-compile') -ne 0) { throw 'CUDA fixture compilation failed' }
    # Start-Process requires no argument list for the executable itself.
    $p = Start-Process -FilePath $exe -WorkingDirectory $dir -NoNewWindow -Wait -PassThru -RedirectStandardOutput (Join-Path $dir 'cuda-run.stdout.txt') -RedirectStandardError (Join-Path $dir 'cuda-run.stderr.txt')
    if ($p.ExitCode -ne 0) { throw "CUDA fixture exit $($p.ExitCode)" }
    $report.executable_sha256 = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
    $report.standalone_cuda = 'PASS'
    if ($CyclesTrace) {
        $report.cycles_trace = 'FAIL'
        $trace = (Resolve-Path -LiteralPath $CyclesTrace).Path
        $report.trace_sha256 = (Get-FileHash -LiteralPath $trace -Algorithm SHA256).Hash
        if ((Invoke-Logged $py ((Quote-Arg $reference) + ' --trace ' + (Quote-Arg $trace)) 'cycles-trace') -ne 0) { throw 'Trace parse failed' }
        $rows = @(Get-Content -LiteralPath (Join-Path $dir 'cycles-trace.stdout.txt') -Raw | ConvertFrom-Json)
        $report.trace_rows = $rows.Count
        $report.trace_update_rows = @($rows | Where-Object { $_.plan.mode -eq 'update' }).Count
        $report.trace_issue_rows = @($rows | Where-Object { @($_.issues).Count -gt 0 }).Count
        $report.cycles_trace = if ($rows.Count -eq 0) { 'NO_RECORDS' } elseif ($report.trace_issue_rows -gt 0) { 'ISSUES' } else { 'PARSED' }
    }
}
catch {
    $report.error = $_.Exception.Message
    throw
}
finally {
    $report | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $dir 'manifest.json') -Encoding UTF8
    Write-Host "CINC1848 evidence: $dir"
}
