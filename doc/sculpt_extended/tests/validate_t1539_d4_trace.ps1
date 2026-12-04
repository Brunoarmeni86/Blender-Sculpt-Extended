[CmdletBinding(DefaultParameterSetName='Validate')]
param(
    [Parameter(Mandatory=$true, ParameterSetName='Validate')][string]$Path,
    [Parameter(Mandatory=$true, ParameterSetName='Test')][switch]$SelfTest
)
$ErrorActionPreference = 'Stop'

function Get-D4Dabs([string]$Trace) {
    $events = @('FLUSH_BUSY','BEFORE_RESTORE','FLUSH_BUSY','BEFORE_DIRTY_TAG',
                'FLUSH_BUSY','AFTER_DIRTY_TAG')
    $lines = $Trace.Split([char]10)
    $count = $lines.Length - 2
    if ($count -lt $events.Count -or $count % $events.Count -ne 0 -or
        $lines[-1] -cne '' -or $lines[-2] -cne "END,$count") {
        throw 'D4 trace lacks complete dabs or an exact native footer'
    }
    for ($i = 0; $i -lt $count; $i++) {
        $event = $events[$i % $events.Count]
        if ($lines[$i] -cne "D4,$($i + 1),$event,1,0") {
            throw "Unexpected D4 record at line $($i + 1)"
        }
    }
    return [int]($count / $events.Count)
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
    Write-Host 'D4_TRACE_SELF_TEST_PASS cases=11'
    return
}

$tracePath = (Resolve-Path -LiteralPath $Path).Path
Get-D4Dabs ([System.IO.File]::ReadAllText($tracePath, [System.Text.Encoding]::ASCII))
