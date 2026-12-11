# Run against an already installed binary. No source or build changes.
param(
    [Parameter(Mandatory=$true)][string]$BlenderExe,
    [Parameter(Mandatory=$true)][string]$ExpectedCommit,
    [Parameter(Mandatory=$true)][string]$ExpectedBinarySha256,
    [Parameter(Mandatory=$true)][string]$Out,
    [ValidateSet('geometry','animation','rig','obj','compositor_vse','eevee','fbx','gltf','usd','compositor_render','vse_video','python_addon')]
    [string[]]$Cases=@('geometry','animation','rig','obj','compositor_vse','eevee','fbx','gltf','usd','compositor_render','vse_video','python_addon')
)
$ErrorActionPreference='Stop'
. (Join-Path $PSScriptRoot 't12_native_process.ps1')
$Exe=(Resolve-Path -LiteralPath $BlenderExe).Path
if ($ExpectedCommit -notmatch '^[0-9a-f]{40}$' -or $ExpectedBinarySha256 -notmatch '^[0-9a-fA-F]{64}$') { throw 'Require full identity pins' }
if ((Get-FileHash $Exe -Algorithm SHA256).Hash -ne $ExpectedBinarySha256) { throw 'Binary mismatch' }
$Out=[IO.Path]::GetFullPath($Out)
if (Test-Path -LiteralPath $Out) { throw 'Require fresh output directory' }
if (!$Cases.Count -or @($Cases|Select-Object -Unique).Count -ne $Cases.Count) { throw 'Require distinct cases' }
New-Item -ItemType Directory -Path $Out | Out-Null
$Script=Join-Path $PSScriptRoot 'stable01_public_functional.py'
$Results=@()
foreach ($Case in $Cases) {
    $Folder=Join-Path $Out $Case
    foreach ($Phase in @('create','reopen')) {
        if ((Get-FileHash $Exe -Algorithm SHA256).Hash -ne $ExpectedBinarySha256) { throw 'Binary changed' }
        $Args='--background --factory-startup --python-exit-code 1 --python "{0}" -- --case {1} --phase {2} --out "{3}" --expect-commit {4} --expect-binary-sha256 {5}' -f $Script,$Case,$Phase,$Folder,$ExpectedCommit,$ExpectedBinarySha256
        $Exit=Invoke-T12NativeProcess -FilePath $Exe -ArgumentLine $Args -LogBase (Join-Path $Out "$Case-$Phase") -Live
        $Receipt=Join-Path $Folder "$Phase.json"
        $Status='NO_RECEIPT'
        if (Test-Path -LiteralPath $Receipt) {
            try {
                $R=Get-Content -LiteralPath $Receipt -Raw | ConvertFrom-Json
                $Status=$R.result
                if ($R.case -ne $Case -or $R.phase -ne $Phase -or $R.binary_sha256 -ne $ExpectedBinarySha256) { $Status='IDENTITY_MISMATCH' }
            } catch { $Status='INVALID_RECEIPT' }
        }
        if ($Exit -ne 0) { $Status='PROCESS_FAILED' }
        $Results += [pscustomobject]@{case=$Case;phase=$Phase;status=$Status;exit=$Exit}
        [pscustomobject]@{binary=$Exe;expected_commit=$ExpectedCommit;binary_sha256=$ExpectedBinarySha256;results=$Results;release_authorized=$false} |
            ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $Out 'summary.json') -Encoding UTF8
        if ($Phase -eq 'create' -and $Status -ne 'CREATE_PASS') { break }
    }
}
$Results | Format-Table
if ($Results.Count -ne 2*$Cases.Count -or @($Results|Where-Object {($_.phase -eq 'create' -and $_.status -ne 'CREATE_PASS') -or ($_.phase -eq 'reopen' -and $_.status -ne 'REOPEN_PASS')}).Count) { throw 'Functional smoke incomplete or failed' }
