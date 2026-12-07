# PERF03 cumulative native matrix; never opens artist files or overwrites prior installs.
param(
    [string]$Source = 'C:\BlenderDev\blender-t15-20261202_215757',
    [string]$Build = 'C:\BlenderDev\build-t15-20261202_215951',
    [string]$Root = 'C:\BlenderDev',
    [string]$Python = 'python',
    [switch]$BuildOnly,
    [switch]$ConservativeOnly,
    [switch]$Perf06FocusedOnly,
    [switch]$ScaleOnly,
    [switch]$IsolationMatrix,
    [switch]$PackedUndoMatrix,
    [switch]$StrengthSmoothMatrix,
    [switch]$SubdivMatrix,
    [switch]$SubdivOnly,
    [switch]$RemainingOnly,
    [switch]$LayerRetryOnly,
    [switch]$CanonicalReplay,
    [switch]$Perf06Oracle,
    [switch]$SharedRawPerf06,
    [switch]$LiveComparePerf06,
    [switch]$RetainedAssetsPerf06,
    [switch]$KeepImplicitZero,
    [string]$ExistingExe = '',
    [string]$BinaryCommit = ''
)
$ErrorActionPreference = 'Stop'
$Branch = 'audit/t1539-recovery-screening'
$Minimum = '513375a05f00e158d543dd75b762007ac80d2895'
$Source = (Resolve-Path -LiteralPath $Source).Path
$ScriptSource = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if ($ScriptSource -ne $Source) { throw 'Launcher must belong to selected source checkout' }
$HeadLines = @(& git -C $Source rev-parse --verify HEAD)
if ($LASTEXITCODE -ne 0) { throw 'Cannot identify HEAD' }
$Head = $HeadLines -join ''
if ($Head -notmatch '^[0-9a-f]{40}$') { throw 'Invalid HEAD' }
$RemoteLines = @(& git -C $Source rev-parse --verify "refs/remotes/origin/$Branch")
if ($LASTEXITCODE -ne 0 -or ($RemoteLines -join '') -ne $Head) {
    throw 'HEAD does not match fetched development branch'
}
& git -C $Source merge-base --is-ancestor $Minimum $Head
if ($LASTEXITCODE -ne 0) { throw 'Required checkpoint missing' }
function Confirm-Source {
    $Now = @(& git -C $Source rev-parse --verify HEAD)
    if ($LASTEXITCODE -ne 0 -or ($Now -join '') -ne $Head) { throw 'Source changed' }
    $Dirty = @(& git -C $Source status --porcelain --untracked-files=no)
    if ($LASTEXITCODE -ne 0 -or $Dirty.Count) { throw 'Tracked local changes; preserve them' }
}
Confirm-Source
if ($BuildOnly -and ($ConservativeOnly -or $Perf06FocusedOnly -or $ScaleOnly -or $IsolationMatrix -or $PackedUndoMatrix -or
    $StrengthSmoothMatrix -or $SubdivMatrix -or $SubdivOnly -or $RemainingOnly -or $LayerRetryOnly -or
    $CanonicalReplay -or $Perf06Oracle -or $SharedRawPerf06 -or $LiveComparePerf06 -or
    $RetainedAssetsPerf06 -or $KeepImplicitZero -or $ExistingExe -or $BinaryCommit)) {
    throw 'BuildOnly is a separate fresh-build stage'
}
if ($ConservativeOnly -and ($Perf06FocusedOnly -or $ScaleOnly -or $IsolationMatrix -or $PackedUndoMatrix -or
    $StrengthSmoothMatrix -or $SubdivMatrix -or $SubdivOnly -or $RemainingOnly -or $LayerRetryOnly -or
    $CanonicalReplay -or $Perf06Oracle -or $SharedRawPerf06 -or $LiveComparePerf06 -or
    $RetainedAssetsPerf06 -or $KeepImplicitZero)) {
    throw 'ConservativeOnly cannot enable experimental campaign switches'
}
if ($ConservativeOnly -and (!$ExistingExe -or $BinaryCommit -ne $Head)) {
    throw 'ConservativeOnly requires the exact current source binary from BuildOnly'
}
if ($Perf06FocusedOnly -and ($ScaleOnly -or $IsolationMatrix -or $PackedUndoMatrix -or
    $StrengthSmoothMatrix -or $SubdivMatrix -or $SubdivOnly -or $RemainingOnly -or $LayerRetryOnly -or
    $CanonicalReplay -or $Perf06Oracle -or $SharedRawPerf06 -or $LiveComparePerf06 -or
    $RetainedAssetsPerf06 -or $KeepImplicitZero)) {
    throw 'Perf06FocusedOnly selects its own isolated A/B matrix'
}
if ($Perf06FocusedOnly -and (!$ExistingExe -or $BinaryCommit -ne $Head)) {
    throw 'Perf06FocusedOnly requires the exact current source binary from BuildOnly'
}
if ($SubdivOnly -and ($ScaleOnly -or $IsolationMatrix -or $PackedUndoMatrix -or $StrengthSmoothMatrix)) { throw 'SubdivOnly cannot be combined with layer/scale campaigns' }
if ($ScaleOnly -and ($IsolationMatrix -or $PackedUndoMatrix -or $StrengthSmoothMatrix -or $SubdivMatrix)) { throw 'Extended matrices and ScaleOnly are separate campaigns' }
if ($LayerRetryOnly -and ($RemainingOnly -or $ScaleOnly -or $SubdivOnly -or $SubdivMatrix)) { throw 'LayerRetryOnly selects its own matrix' }
if ($CanonicalReplay -and !$LayerRetryOnly -and !$RemainingOnly) { throw 'CanonicalReplay requires a remaining layer campaign' }
if ($RetainedAssetsPerf06 -and !$Perf06Oracle) { throw 'RetainedAssetsPerf06 requires Perf06Oracle' }
if ($LiveComparePerf06 -and !$Perf06Oracle) { throw 'LiveComparePerf06 requires Perf06Oracle' }
if ($SharedRawPerf06 -and !$Perf06Oracle) { throw 'SharedRawPerf06 requires Perf06Oracle' }
if ($Perf06Oracle -and !$CanonicalReplay) { throw 'Perf06Oracle requires CanonicalReplay' }
if ($KeepImplicitZero -and !$LayerRetryOnly -and !$RemainingOnly) { throw 'KeepImplicitZero requires remaining layer campaign' }
if ($LayerRetryOnly) { $RemainingOnly = $true }
if ($RemainingOnly) {
    if ($ScaleOnly -or $SubdivOnly -or $SubdivMatrix) { throw 'RemainingOnly selects its own matrix' }
    if (!$ExistingExe -or !$BinaryCommit) { throw 'RemainingOnly requires reviewed existing binary' }
    $IsolationMatrix = $true
    $PackedUndoMatrix = $true
    $StrengthSmoothMatrix = $true
}
if ($ExistingExe -and !$ScaleOnly -and !$SubdivOnly -and !$RemainingOnly -and !$ConservativeOnly -and !$Perf06FocusedOnly) { throw 'ExistingExe requires a reviewed existing-binary campaign' }
if ($SubdivOnly) { $SubdivMatrix = $true }
& $Python -B -c "import numpy; print(numpy.__version__)"
if ($LASTEXITCODE -ne 0) { throw 'Host Python with NumPy required' }
$Stamp = Get-Date -Format 'yyyyMMdd_HHmmss_fff'
$Campaign = Join-Path $Root "PERF03_NATIVE_$Stamp"
New-Item -ItemType Directory -Path $Campaign -ErrorAction Stop | Out-Null
$State = [ordered]@{source_head=$Head; source=$Source; build=$Build; build_only=[bool]$BuildOnly; conservative_only=[bool]$ConservativeOnly; perf06_focused_only=[bool]$Perf06FocusedOnly; scale_only=[bool]$ScaleOnly; subdiv_only=[bool]$SubdivOnly; remaining_only=[bool]$RemainingOnly; layer_retry_only=[bool]$LayerRetryOnly; canonical_replay=[bool]$CanonicalReplay; perf06_oracle=[bool]$Perf06Oracle; shared_raw_perf06=[bool]$SharedRawPerf06; live_compare_perf06=[bool]$LiveComparePerf06; retained_assets_perf06=[bool]$RetainedAssetsPerf06; keep_implicit_zero=[bool]$KeepImplicitZero; status='started'; cells=[ordered]@{}}
function Save-State {
    $State | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $Campaign 'checkpoint.json') -Encoding UTF8
}
$Pilot = Join-Path $PSScriptRoot 'run_perf01_layer_pilot.py'
function Invoke-Cell([string]$Name,[string[]]$Extra) {
    Confirm-Source
    Write-Host "PERF03 CELL $Name"
    if ($CanonicalReplay -and ($Extra -contains '--lifecycle')) {
        $Extra += '--canonical-replay'
        if ($Perf06Oracle) { $Extra += '--canonical-oracle-perf06' }
        if ($SharedRawPerf06) { $Extra += '--shared-raw-perf06' }
        if ($LiveComparePerf06) { $Extra += '--live-compare-perf06' }
        if ($RetainedAssetsPerf06) { $Extra += '--retained-assets-perf06' }
    }
    if ($KeepImplicitZero -and ($Extra -contains '--layer-grid-audit') -and ($Extra -contains '--candidate-ab')) {
        $Extra += '--keep-implicit-zero'
    }
    & $Python -B $Pilot --blender $Exe --binary-commit $BinaryCommit --root (Join-Path $Campaign $Name) --grid 17 @Extra
    $State.cells[$Name] = $LASTEXITCODE
    Save-State
    # Retain all reports; never classify a nonzero diagnostic automatically.
}
Save-State
try {
    if ($ConservativeOnly -or $Perf06FocusedOnly -or $ScaleOnly -or $RemainingOnly -or ($SubdivOnly -and $ExistingExe)) {
        if (!$ExistingExe -or $BinaryCommit -notmatch '^[0-9a-f]{40}$') {
            throw 'Existing binary campaign requires reviewed executable and full embedded source commit'
        }
        $Exe = (Resolve-Path -LiteralPath $ExistingExe).Path
        & git -C $Source merge-base --is-ancestor $Minimum $BinaryCommit
        if ($LASTEXITCODE -ne 0) { throw 'Binary predates PERF03 checkpoint' }
        & git -C $Source merge-base --is-ancestor $BinaryCommit $Head
        if ($LASTEXITCODE -ne 0) { throw 'Binary source not in selected history' }
        $State.install = Split-Path -Parent $Exe
    } else {
        $Build = (Resolve-Path -LiteralPath $Build).Path
        $Install = Join-Path $Root "install-perf03-$Stamp"
        $State.build = $Build
        $State.install = $Install
        Save-State
        & (Join-Path $PSScriptRoot 'build_and_run_t12_candidate.ps1') -Root $Campaign -BuildDirectory $Build -InstallDirectory $Install -BuildOnly -SkipWintab
        $Exe = Join-Path $Install 'blender.exe'
        $BinaryCommit = $Head
    }
    if (!(Test-Path -LiteralPath $Exe -PathType Leaf)) { throw 'Missing executable' }
    $State.executable = $Exe
    $State.binary_commit = $BinaryCommit
    $State.binary_sha256 = (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash
    Save-State
    Confirm-Source
    if ($BuildOnly) {
        $State.status = 'installed_not_tested'
        Save-State
        return
    }
    if ($ConservativeOnly) {
        # GLOBAL route, clean inherited environment, no candidate/keep-CCG/oracle flags.
        # Default-enabled production paths are NOT overridden; this is a default-path smoke.
        $Default = @('--level','4','--reconstruction','--repeats','5')
        Invoke-Cell 'DEFAULT_SINGLE_DRAW' $Default
        Invoke-Cell 'DEFAULT_THREE_DRAW' ($Default + @('--layers','3','--lifecycle'))
        Invoke-Cell 'DEFAULT_THREE_CLAY' ($Default + @('--layers','3','--brush','Clay Strips'))
    } elseif ($Perf06FocusedOnly) {
        # Fixed disposable fixture and isolated one-factor A/B. The direct
        # control is deliberately independent of the normal 19-cell matrix.
        $Focus = @('--level','4','--layers','3','--candidate-ab','--keep-ccg',
            '--reconstruction','--layer-grid-audit','--lifecycle','--canonical-replay',
            '--canonical-oracle-perf06','--keep-implicit-zero','--repeats','5')
        Invoke-Cell 'F06_BASELINE' $Focus
        Invoke-Cell 'F06_SHARED_RAW' ($Focus + @('--shared-raw-perf06'))
        Invoke-Cell 'F06_RETAINED_ASSETS' ($Focus + @('--retained-assets-perf06'))
        Invoke-Cell 'F06_LIVE_COMPARE' ($Focus + @('--live-compare-perf06'))
        Invoke-Cell 'F07_PROTECTED' ($Focus + @('--protected-fixture-perf06'))
        Invoke-Cell 'F03_DIRECT_CONTROL' ($Focus + @('--strength-direct-control'))
    } elseif ($ScaleOnly) {
        foreach ($Level in 5,6,7) {
            $Cell = 'L{0}_SCALE' -f $Level
            Invoke-Cell $Cell @('--level',"$Level",'--candidate-ab','--keep-ccg','--scale-study','--repeats','11')
            if ($State.cells[$Cell] -ne 0) { break }
        }
    } elseif ($SubdivOnly) {
        Invoke-Cell 'L4_SUBDIV_COMPARE' @('--level','4','--layers','3','--subdiv-compare','--repeats','5')
        Invoke-Cell 'L4_SUBDIV_CUBE_MASK' @('--level','4','--subdiv-compare','--subdiv-fixture','cube-mask','--repeats','5')
        Invoke-Cell 'L6_SUBDIV_COMPARE' @('--level','6','--subdiv-compare','--repeats','5')
        Invoke-Cell 'L7_SUBDIV_COMPARE' @('--level','7','--subdiv-compare','--repeats','5')
    } else {
        if ($RemainingOnly -and !$LayerRetryOnly) {
            Invoke-Cell 'L4_SUBDIV_COMPARE' @('--level','4','--layers','3','--subdiv-compare','--repeats','5')
        }
        $Common = @('--level','4','--candidate-ab','--keep-ccg','--reconstruction','--layer-grid-audit','--repeats','11')
        Invoke-Cell 'L4_SINGLE_DENSE' ($Common + @('--layer-oracle','dense'))
        Invoke-Cell 'L4_SINGLE_SPARSE' ($Common + @('--layer-oracle','sparse'))
        Invoke-Cell 'L4_THREE_DRAW' ($Common + @('--layers','3','--lifecycle'))
        Invoke-Cell 'L4_FIVE_SMOOTH' ($Common + @('--layers','5','--brush','Smooth','--lifecycle'))
        Invoke-Cell 'L4_THREE_CLAY' ($Common + @('--layers','3','--brush','Clay Strips'))
        if (!$LayerRetryOnly) {
            Invoke-Cell 'L4_BASE_SPARSE' @('--level','4','--base-sparse')
        }
        if ($SubdivMatrix) {
            Invoke-Cell 'L4_SUBDIV_COMPARE' @('--level','4','--layers','3','--subdiv-compare','--repeats','5')
            Invoke-Cell 'L4_SUBDIV_CUBE_MASK' @('--level','4','--subdiv-compare','--subdiv-fixture','cube-mask','--repeats','5')
            Invoke-Cell 'L6_SUBDIV_COMPARE' @('--level','6','--subdiv-compare','--repeats','5')
            Invoke-Cell 'L7_SUBDIV_COMPARE' @('--level','7','--subdiv-compare','--repeats','5')
        }
        if ($StrengthSmoothMatrix) {
            Invoke-Cell 'L4_DRAW_STRENGTH_RECONSTRUCT' ($Common + @('--layers','3','--lifecycle','--strength-reconstruct'))
            Invoke-Cell 'L4_SMOOTH_STRENGTH_RECONSTRUCT' ($Common + @('--layers','5','--brush','Smooth','--lifecycle','--strength-reconstruct'))
            $SmoothAB = @('--level','5','--candidate-ab','--keep-ccg','--reconstruction','--layer-grid-audit','--layers','3','--brush','Smooth','--isolation','on','--repeats','11')
            Invoke-Cell 'L5_SMOOTH_MULTISCALE_OFF' ($SmoothAB + @('--smooth-multiscale','off'))
            Invoke-Cell 'L5_SMOOTH_MULTISCALE_ON' ($SmoothAB + @('--smooth-multiscale','on'))
        }
        if ($PackedUndoMatrix) {
            Invoke-Cell 'L4_DRAW_PACKED_UNDO' ($Common + @('--layers','3','--lifecycle','--packed-undo'))
            Invoke-Cell 'L4_DRAW_PACKED_UNDO_RAW' ($Common + @('--layers','3','--lifecycle','--packed-undo','--undo-raw-fallback'))
            Invoke-Cell 'L4_DRAW_DENSE_UNDO_RAW' ($Common + @('--layers','3','--lifecycle','--undo-raw-fallback'))
        }
        if ($IsolationMatrix) {
            # Explicit comparison of isolation policy, using the same build.
            # Separate toggle cell so its failure cannot suppress the brush A/B.
            Invoke-Cell 'L4_CLAY_ISOLATION_ON' ($Common + @('--layers','3','--brush','Clay Strips','--isolation','on'))
            Invoke-Cell 'L4_CLAY_ISOLATION_OFF' ($Common + @('--layers','3','--brush','Clay Strips','--isolation','off'))
            Invoke-Cell 'L4_SMOOTH_ISOLATION_ON' ($Common + @('--layers','5','--brush','Smooth','--isolation','on'))
            Invoke-Cell 'L4_SMOOTH_ISOLATION_OFF' ($Common + @('--layers','5','--brush','Smooth','--isolation','off'))
            Invoke-Cell 'L4_DRAW_TOGGLE' ($Common + @('--layers','3','--brush','Draw','--toggle-probe'))
            Invoke-Cell 'L4_CLAY_TOGGLE' ($Common + @('--layers','3','--brush','Clay Strips','--toggle-probe'))
            Invoke-Cell 'L4_SMOOTH_TOGGLE' ($Common + @('--layers','5','--brush','Smooth','--toggle-probe'))
        }
    }
    $State.status = 'complete_review_required'
    if (@($State.cells.Values | Where-Object { $_ -ne 0 }).Count) {
        $State.status = 'diagnostics_incomplete_or_failed'
    }
} catch {
    $State.status = 'failed'
    $State.error = $_.ToString()
    throw
} finally {
    Save-State
    Write-Host "INSTALLAZIONE: $($State.install)"
    Write-Host "BINARY COMMIT: $($State.binary_commit)"
    Write-Host "RISULTATI: $Campaign"
    Write-Host "STATO: $($State.status)"
}
if ($State.status -ne 'complete_review_required') { exit 2 }
