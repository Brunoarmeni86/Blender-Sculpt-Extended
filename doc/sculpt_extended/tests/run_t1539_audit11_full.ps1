[CmdletBinding()]
param(
    [string]$Root = 'C:\BlenderDev',
    [string]$SourceDirectory = 'C:\BlenderDev\blender-t15-20261202_215757',
    [string]$BuildDirectory = 'C:\BlenderDev\build-t15-20261202_215951',
    [string]$Fixture = 'C:\BlenderDev\PP08_L7_FIXTURE.blend',
    [Parameter(Mandatory=$true)][string]$ExpectedCommit,
    [ValidateRange(60,3600)][int]$TimeoutSeconds = 1200,
    [string]$Python = 'python',
    [switch]$TagAB
)
$ErrorActionPreference = 'Stop'
$source = (Resolve-Path -LiteralPath $SourceDirectory).Path
$fixturePath = (Resolve-Path -LiteralPath $Fixture).Path
$head = (git -C $source rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0 -or $head -ne $ExpectedCommit) { throw "Wrong source HEAD: $head" }
$dirty = @(git -C $source status --porcelain --untracked-files=no)
if ($LASTEXITCODE -ne 0 -or $dirty.Count) { throw 'Tracked source is not clean' }
if (!(Get-Command $Python -ErrorAction SilentlyContinue)) { throw "Python not found: $Python" }
$tests = Join-Path $source 'doc\sculpt_extended\tests'
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss_fff'
$campaign = Join-Path $Root "T153_AUDIT11_BUILD_AND_TEST_$stamp"
$install = Join-Path $Root "install-t153-audit11-$stamp"
New-Item -ItemType Directory -Path $campaign | Out-Null
& (Join-Path $tests 'build_and_run_t12_candidate.ps1') -Root $campaign -BuildDirectory $BuildDirectory -InstallDirectory $install -Fixture $fixturePath -BuildOnly -SkipWintab
$exe = Join-Path $install 'blender.exe'
$probeArgs = @('--source', $source, '--blender', $exe, '--commit', $ExpectedCommit, '--root', $campaign, '--full', '--fixture', $fixturePath, '--timeout', $TimeoutSeconds)
if ($TagAB) { $probeArgs += '--tag-ab' }
# F2G probes run independently first; preserve their evidence even if AUDIT11 fails.
& $Python (Join-Path $tests 'run_t1539_audit14_f2g.py') --source $source --blender $exe --commit $ExpectedCommit --root $campaign --timeout $TimeoutSeconds
$f2gCode = $LASTEXITCODE
& $Python (Join-Path $tests 'run_t1539_audit11.py') @probeArgs
$code = $LASTEXITCODE
Write-Host "AUDIT14 F2G status: $f2gCode"
Write-Host "AUDIT11 COMPLETE REPORT: $campaign"
Write-Host "AUDIT11 INSTALL: $install"
if ($code -ne 0 -or $f2gCode -ne 0) { throw "Native matrix requires review (AUDIT11=$code F2G=$f2gCode); preserve reports" }
