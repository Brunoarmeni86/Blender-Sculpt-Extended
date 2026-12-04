[CmdletBinding(DefaultParameterSetName='Validate')]
param(
    [Parameter(Mandatory=$true, ParameterSetName='Validate')][string]$Path,
    [Parameter(Mandatory=$true, ParameterSetName='Test')][switch]$SelfTest,
    [switch]$Lifetime
)
$ErrorActionPreference = 'Stop'

function Get-D4Dabs([string]$Trace, [bool]$CheckLifetime = $false) {
    $events = @('FLUSH_BUSY','BEFORE_RESTORE','FLUSH_BUSY','BEFORE_DIRTY_TAG',
                'FLUSH_BUSY','AFTER_DIRTY_TAG')
    $lines = $Trace.Split([char]10)
    $count = $lines.Length - 2
    if ($count -lt $events.Count -or
        $lines[-1] -cne '' -or $lines[-2] -cne "END,$count") {
        throw 'D4 trace lacks complete dabs or an exact native footer'
    }
    $dabEvents = 0
    $witnessChecks = 0
    for ($i = 0; $i -lt $count; $i++) {
        # Positive observations are allowed only between complete dabs.
        if ($CheckLifetime -and $dabEvents % $events.Count -eq 0 -and
            $lines[$i] -ceq "D4,$($i + 1),CCG_WITNESS_VALID,0,0") {
            $witnessChecks++
            continue
        }
        $event = $events[$dabEvents % $events.Count]
        if ($lines[$i] -cne "D4,$($i + 1),$event,1,0") {
            throw "Unexpected D4 record at line $($i + 1)"
        }
        $dabEvents++
    }
    if ($dabEvents -lt $events.Count -or $dabEvents % $events.Count -ne 0 -or
        ($CheckLifetime -and $witnessChecks -eq 0)) {
        throw 'Incomplete dab or missing positive lifetime witness'
    }
    return [int]($dabEvents / $events.Count)
}

if ($SelfTest) {
    $records = @('D4,1,FLUSH_BUSY,1,0','D4,2,BEFORE_RESTORE,1,0','D4,3,FLUSH_BUSY,1,0',
                 'D4,4,BEFORE_DIRTY_TAG,1,0','D4,5,FLUSH_BUSY,1,0','D4,6,AFTER_DIRTY_TAG,1,0','END,6','')
    $lf = [string][char]10
    $trace = $records -join $lf
    if ((Get-D4Dabs $trace) -ne 1) { throw 'Valid D4 trace failed' }
    $bad = @(
        ('END,0' + $lf),
        (($records[0,1,3,4,5,6,7]) -join $lf),
        (($records[0,1,2,2,3,4,5,6,7]) -join $lf),
        $trace.Replace('AFTER_DIRTY_TAG','AFTE'),
        $trace.Replace('BEFORE_RESTORE','BEFORE_RESTORE[PYTHON]'),
        $trace.Replace('BEFORE_RESTORE,1,0','BEFORE_RESTORE,0,0'),
        $trace.Replace('FLUSH_BUSY,1,0','BEGIN,1,0'),
        $trace.Replace('END,6','END,12'),
        $trace.TrimEnd([char]10),
        (($records[0,1,2,3,4,5,7]) -join $lf)
    )
    foreach ($candidate in $bad) {
        $accepted = $true
        try { $null = Get-D4Dabs $candidate } catch { $accepted = $false }
        if ($accepted) { throw 'Invalid D4 trace accepted' }
    }
    $life = (($records[0..5] + @('D4,7,CCG_WITNESS_VALID,0,0','END,7','')) -join $lf)
    if ((Get-D4Dabs $life $true) -ne 1) { throw 'Valid lifetime trace failed' }
    foreach ($candidate in @($trace, $life.Replace('CCG_WITNESS_VALID','CCG_WITNESS_INVALID'),
          $life.Replace('CCG_WITNESS_VALID,0,0','EVAL_DURING_BATCH,0,0'),
          $life.Replace('CCG_WITNESS_VALID,0,0','CCG_BIND_DURING_BATCH,0,0'),
          $life.Replace('CCG_WITNESS_VALID,0,0','PBVH_CCG_BINDING_MISMATCH,0,0'),
          $life.Replace('CCG_WITNESS_VALID,0,0','EVICT_DURING_BATCH,0,0'),
          $life.Replace('CCG_WITNESS_VALID,0,0','CACHE_PUBLICATION_REFUSED,0,0'))) {
        $accepted = $true
        try { $null = Get-D4Dabs $candidate $true } catch { $accepted = $false }
        if ($accepted) { throw 'Invalid lifetime trace accepted' }
    }
    $accepted = $true
    try { $null = Get-D4Dabs $life } catch { $accepted = $false }
    if ($accepted) { throw 'Lifetime trace accepted by legacy gate' }
    Write-Host 'D4_TRACE_SELF_TEST_PASS cases=20'
    return
}

$tracePath = (Resolve-Path -LiteralPath $Path).Path
Get-D4Dabs ([System.IO.File]::ReadAllText($tracePath, [System.Text.Encoding]::ASCII)) ([bool]$Lifetime)
