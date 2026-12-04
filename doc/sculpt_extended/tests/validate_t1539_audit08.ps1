[CmdletBinding(DefaultParameterSetName='Gate')]
param(
    [Parameter(Mandatory=$true, ParameterSetName='Gate')][object]$Gate,
    [Parameter(Mandatory=$true, ParameterSetName='Gate')][string[]]$Modules,
    [Parameter(Mandatory=$true, ParameterSetName='CCG')][AllowEmptyString()][string]$Log,
    [Parameter(Mandatory=$true, ParameterSetName='CCG')][AllowEmptyString()][string]$ErrorLog,
    [Parameter(Mandatory=$true, ParameterSetName='CCG')][ValidateSet('control','early','late')][string]$Case,
    [Parameter(Mandatory=$true, ParameterSetName='Test')][switch]$SelfTest
)
$ErrorActionPreference = 'Stop'

function Assert-Modules($Report, [string[]]$Expected) {
    $actual = @($Report.modules.PSObject.Properties.Name)
    if ($Report.result -cne 'PASS_SELECTED_DIAGNOSTICS' -or
        $Report.production_authority -isnot [bool] -or $Report.production_authority -or
        $actual.Count -ne $Expected.Count -or
        (Compare-Object $actual $Expected -CaseSensitive)) {
        throw 'AUDIT08 module or authority evidence incomplete'
    }
    foreach ($name in $Expected) {
        if ($Report.modules.$name.result -cne 'PASS_DIAGNOSTIC') {
            throw "AUDIT08 module failed: $name"
        }
    }
}

function Assert-CCG([string]$Output, [string]$Errors, [string]$Mode) {
    $faults = [regex]::Matches($Errors, '(?m)^\[AUDIT08_CCG_BUILD\] fault=(early|late)\r?$')
    $prefixCount = [regex]::Matches($Errors, '\[AUDIT08_CCG_BUILD\]').Count
    if ($prefixCount -ne $faults.Count -or
        ($Mode -eq 'control' -and $faults.Count -ne 0) -or
        ($Mode -ne 'control' -and ($faults.Count -eq 0 -or
            ($faults | Where-Object { $_.Groups[1].Value -cne $Mode })))) {
        throw 'Unexpected CCG fault activation'
    }
    if ([regex]::Matches($Output, '(?m)^AUDIT08_CCG_FIXTURE_COMPLETE\r?$').Count -ne 1) {
        throw 'CCG fixture completion missing or duplicate'
    }
    $fingerprints = @{}
    foreach ($stage in @('before','after')) {
        $pattern = '(?m)^\[MULTIRES_BASE_AUDIT\] (\{"label":"audit08_ccg_' + $stage + '".*\})\r?$'
        $records = [regex]::Matches($Output, $pattern)
        if ($records.Count -ne 1) { throw "Missing or duplicate CCG fingerprint: $stage" }
        $fingerprints[$stage] = $records[0].Groups[1].Value | ConvertFrom-Json
    }
    foreach ($key in @('native_hash','cage_hash','mask_base_hash','mask_master_hash',
                      'visibility_base_hash','visibility_master_hash')) {
        if ($fingerprints.before.$key -cnotmatch '^[0-9a-f]{16}$' -or
            $fingerprints.before.$key -cne $fingerprints.after.$key) {
            throw "CCG fixture changed persistent fingerprint: $key"
        }
    }
    $surface = if ($Mode -eq 'control') { 1 } else { 0 }
    foreach ($stage in @('before','after')) {
        $f = $fingerprints[$stage]
        if ($f.native_available -ne 1 -or $f.native_words -le 0 -or
            $f.invalid -ne 0 -or $f.pending_coords -ne 0 -or $f.mask_dirty -ne 0) {
            throw "Invalid CCG fingerprint state: $stage"
        }
    }
    if ($fingerprints.before.surface_read -ne 0 -or $fingerprints.after.surface_read -ne $surface) {
        throw 'Unexpected CCG publication state'
    }
}

function Assert-Rejected([scriptblock]$Action) {
    try { & $Action } catch { return }
    throw 'Invalid AUDIT08 evidence accepted'
}

if ($SelfTest) {
    $pass = '{"result":"PASS_SELECTED_DIAGNOSTICS","production_authority":false,"modules":{"parallel":{"result":"PASS_DIAGNOSTIC"}}}'
    Assert-Modules ($pass | ConvertFrom-Json) @('parallel')
    Assert-Rejected { Assert-Modules ($pass | ConvertFrom-Json) @('parallel','save') }
    Assert-Rejected { Assert-Modules ($pass.Replace('PASS_DIAGNOSTIC"', 'FAILED"') | ConvertFrom-Json) @('parallel') }
    Assert-Rejected { Assert-Modules ($pass.Replace('false','true') | ConvertFrom-Json) @('parallel') }
    $record = '{"label":"audit08_ccg_STATE","native_hash":"0000000000000001","cage_hash":"0000000000000002","mask_base_hash":"0000000000000003","mask_master_hash":"0000000000000004","visibility_base_hash":"0000000000000005","visibility_master_hash":"0000000000000006","native_available":1,"native_words":30,"invalid":0,"pending_coords":0,"mask_dirty":0,"surface_read":VIEW}'
    $before = '[MULTIRES_BASE_AUDIT] ' + $record.Replace('STATE','before').Replace('VIEW','0')
    $after = '[MULTIRES_BASE_AUDIT] ' + $record.Replace('STATE','after')
    $lf = [string][char]10
    $control = @($before,$after.Replace('VIEW','1'),'AUDIT08_CCG_FIXTURE_COMPLETE') -join $lf
    $fault = @($before,$after.Replace('VIEW','0'),'AUDIT08_CCG_FIXTURE_COMPLETE') -join $lf
    Assert-CCG $control '' 'control'
    Assert-CCG $fault '[AUDIT08_CCG_BUILD] fault=early' 'early'
    Assert-Rejected { Assert-CCG $fault '' 'early' }
    Assert-Rejected { Assert-CCG $fault '[AUDIT08_CCG_BUILD] fault=ear' 'early' }
    Assert-Rejected { Assert-CCG $control '[AUDIT08_CCG_BUILD] fault=early' 'early' }
    Assert-Rejected { Assert-CCG "$control$lf$before" '' 'control' }
    Assert-Rejected { Assert-CCG $control.Replace('AUDIT08_CCG_FIXTURE_COMPLETE','') '' 'control' }
    Write-Host 'AUDIT08_GATE_SELF_TEST_PASS cases=11'
} elseif ($PSCmdlet.ParameterSetName -eq 'CCG') {
    Assert-CCG $Log $ErrorLog $Case
} else {
    Assert-Modules $Gate $Modules
}
