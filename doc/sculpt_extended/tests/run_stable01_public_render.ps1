# Run on an already installed binary, not a running build tree.
param(
    [Parameter(Mandatory=$true)][string]$BlenderExe,
    [Parameter(Mandatory=$true)][string]$ExpectedCommit,
    [Parameter(Mandatory=$true)][string]$ExpectedBinarySha256,
    [Parameter(Mandatory=$true)][string]$Out,
    [ValidateSet('CPU','CUDA','OPTIX','HIP','HIPRT','ONEAPI','METAL')]
    [string[]]$Backends = @('CPU','CUDA','OPTIX'),
    [hashtable]$DeviceIds = @{}
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 't12_native_process.ps1')
$Exe=(Resolve-Path -LiteralPath $BlenderExe).Path
if ($ExpectedCommit -notmatch '^[0-9a-f]{40}$' -or
    $ExpectedBinarySha256 -notmatch '^[0-9a-fA-F]{64}$') { throw 'Require full source and binary pins' }
if ((Get-FileHash $Exe -Algorithm SHA256).Hash -ne $ExpectedBinarySha256) { throw 'Binary hash mismatch' }
$Out=[IO.Path]::GetFullPath($Out)
if (Test-Path -LiteralPath $Out) { throw 'Require new output directory' }
if (@($Backends | Select-Object -Unique).Count -ne $Backends.Count) { throw 'Duplicate backend' }
New-Item -ItemType Directory -Path $Out | Out-Null
$Script=Join-Path $PSScriptRoot 'stable01_public_render_smoke.py'
$Results=@()
foreach ($Backend in $Backends) {
    $Folder=Join-Path $Out $Backend
    if ((Get-FileHash $Exe -Algorithm SHA256).Hash -ne $ExpectedBinarySha256) { throw 'Binary changed' }
    $Args='--background --factory-startup --debug-cycles --python-exit-code 1 --python "{0}" -- --backend {1} --out "{2}" --expect-commit {3} --expect-binary-sha256 {4}' -f $Script,$Backend,$Folder,$ExpectedCommit,$ExpectedBinarySha256
    if ($DeviceIds.ContainsKey($Backend)) {
        $Id=[string]$DeviceIds[$Backend]
        if (!$Id -or $Id -match '["\r\n]') { throw 'Invalid device ID' }
        $Args+=' --device-id "'+$Id+'"'
    }
    $Exit=Invoke-T12NativeProcess -FilePath $Exe -ArgumentLine $Args -LogBase (Join-Path $Out $Backend) -Live
    $Receipt=Join-Path $Folder 'receipt.json'
    $Status='NO_RECEIPT'
    if (Test-Path -LiteralPath $Receipt) {
        try {
            $R=Get-Content -LiteralPath $Receipt -Raw | ConvertFrom-Json
            $Status=$R.result
            if ($R.backend -ne $Backend -or $R.binary_sha256 -ne $ExpectedBinarySha256) { $Status='IDENTITY_MISMATCH' }
        } catch { $Status='INVALID_RECEIPT' }
    }
    if ($Exit -ne 0) { $Status='PROCESS_FAILED' }
    $Results += [pscustomobject]@{backend=$Backend; status=$Status; exit=$Exit}
    [pscustomobject]@{binary=$Exe; expected_commit=$ExpectedCommit; binary_sha256=$ExpectedBinarySha256; results=$Results; release_authorized=$false} |
        ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $Out 'summary.json') -Encoding UTF8
}
$Results | Format-Table
if (@($Results | Where-Object {$_.status -ne 'RENDER_SMOKE_PASS'}).Count) { throw 'One or more requested render smoke cases not passed; inspect receipts and process logs' }
