# Cumulative interactive launcher; -NativeSmoke runs isolated factory-startup functional tests.
param(
    [string]$Root = 'C:\BlenderDev',
    [string]$Exe = '',
    [ValidateSet('NEW_OFF','PP10_COMBINED')][string]$Mode = 'PP10_COMBINED',
    [ValidateRange(1,8192)][int]$WorkMB = 512,
    [switch]$Profile,
    [switch]$FaceSetsAudit,
    [switch]$LegacyMask,
    [switch]$InPlaceMaskInit,
    [switch]$QuadPreview,
    [switch]$QuadLayoutT09,
    [switch]$QuadSharedT09,
    [ValidateRange(1,134217728)][long]$QuadLayoutMaxVertices = 16777216,
    [switch]$QuadWriteShadow,
    [switch]$LocalFaceSetRedraw,
    [switch]$L0Footprint,
    [switch]$L0Master,
    [switch]$CoarseBoundaryT09,
    [switch]$OracleT09,
    [switch]$ProtectionT09,
    [switch]$RoundtripT09,
    [switch]$CellPickT10,
    [switch]$SharedT12,
    [switch]$NativeBaseKeepT12,
    [switch]$NativeBaseBoundaryAuditT12,
    [switch]$RetainedProtectionT09,
    [ValidateRange(0,20)][int]$StressT09 = 0,
    [switch]$FaceSetSweep,
    [switch]$FaceSetIDFlush,
    [switch]$FaceSetSafeWrites,
    [switch]$LegacyFaceSetsAutomask,
    [switch]$LegacyFaceSetsUndo,
    [switch]$NativeSmoke,
    [switch]$DenseSmoke,
    [switch]$DenseFaceSetSmoke,
    [switch]$SkipWintab,
    [switch]$CcgGrainT11,
    [switch]$CcgOracleT11,
    [switch]$CcgMemoryT11,
    [switch]$CcgFullBatchT11,
    [string]$OutputDirectory = '',
    [string]$Fixture = '',
    [string]$DenseProbeOverride = ''
)
$ErrorActionPreference = 'Stop'
if (($NativeBaseKeepT12 -or $NativeBaseBoundaryAuditT12) -and !$SharedT12) { throw 'Native base boundary experiments require SharedT12' }
if ($DenseProbeOverride -and (!$DenseSmoke -or !$SharedT12)) { throw 'Probe override only permitted for isolated SharedT12 retry' }
if ($NativeSmoke -and $DenseSmoke) { throw 'Choose NativeSmoke or DenseSmoke, not both' }
if ($QuadSharedT09 -and ($QuadLayoutT09 -or $QuadPreview)) { throw 'QuadSharedT09 must be isolated from duplicated-layout and preview experiments' }
if ($DenseFaceSetSmoke -and !$DenseSmoke) { throw 'DenseFaceSetSmoke requires DenseSmoke' }
if (($OracleT09 -or $StressT09 -gt 0) -and !$DenseFaceSetSmoke) { throw 'OracleT09/StressT09 require DenseFaceSetSmoke' }
if (($StressT09 -gt 0 -or $RoundtripT09) -and !$OracleT09) { throw 'StressT09/RoundtripT09 require the independent oracle' }
if ($ProtectionT09 -and (!$OracleT09 -or !$FaceSetSafeWrites)) { throw 'ProtectionT09 requires OracleT09 and FaceSetSafeWrites' }
if ($SharedT12 -and (!$OracleT09 -or !$DenseFaceSetSmoke -or $ProtectionT09 -or $RetainedProtectionT09 -or $StressT09 -gt 0)) {
    throw 'SharedT12 requires independent oracle and an isolated dense Face Set sequence'
}
if ($CellPickT10 -and $DenseSmoke -and (!$OracleT09 -or !$DenseFaceSetSmoke)) { throw 'Dense CellPickT10 requires OracleT09 and DenseFaceSetSmoke' }
if ($RetainedProtectionT09 -and (!$OracleT09 -or !$FaceSetSafeWrites -or !$L0Master -or !$CoarseBoundaryT09)) {
    throw 'RetainedProtectionT09 requires OracleT09, FaceSetSafeWrites, L0Master and CoarseBoundaryT09'
}
if ($CoarseBoundaryT09 -and $DenseSmoke -and !$DenseFaceSetSmoke) { throw 'CoarseBoundaryT09 dense validation requires DenseFaceSetSmoke' }
if (!$Exe) { $Exe = Join-Path $Root 'install-polypaint-pp10\blender.exe' }
if (!(Test-Path -LiteralPath $Exe -PathType Leaf)) { throw "Missing executable: $Exe" }
if ($CcgGrainT11 -and $CcgFullBatchT11) { throw 'Isolate CCG scalar grain and full-batch paths' }
if ($CcgFullBatchT11 -and $DenseSmoke -and !$Profile) { throw 'Dense CcgFullBatchT11 requires Profile to prove L7 route' }
if ($CcgOracleT11 -and (!$DenseSmoke -or $DenseFaceSetSmoke)) { throw 'CcgOracleT11 requires isolated dense Mask/Hide suite' }
if ($CcgMemoryT11 -and (!$DenseSmoke -or !$Profile -or $DenseFaceSetSmoke)) { throw 'CcgMemoryT11 requires isolated dense Mask/Hide with Profile' }
if ($CcgMemoryT11 -and -not ('PP10.VmProbe' -as [type])) { Add-Type -Path (Join-Path $PSScriptRoot 'pp10_vm_probe.cs') }
$dir = if ($OutputDirectory) { $OutputDirectory } else { Join-Path $Root ('PP10_Interactive_' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff')) }
if (Test-Path -LiteralPath $dir) { throw "Output directory already exists: $dir" }
New-Item -ItemType Directory -Path $dir | Out-Null
$dir = (Resolve-Path -LiteralPath $dir).Path
$flags = [ordered]@{}
# Process-local opt-in; the finally block restores the parent environment.
$flags['BLENDER_TEST_SKIP_WINTAB'] = if ($SkipWintab) { '1' } else { '0' }
$flags['T09_DENSE_FACESET_PROBE'] = if ($DenseFaceSetSmoke) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_FACESETS_ORACLE_T09'] = if ($OracleT09) { '1' } else { '0' }
$flags['T09_FACESET_STRESS_REPEATS'] = [string]$StressT09
$flags['T09_FACESET_PROTECTION_MATRIX'] = if ($ProtectionT09) { '1' } else { '0' }
$flags['T09_ALL_LEVEL_ROUNDTRIP'] = if ($RoundtripT09) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_FACESETS_CELL_PICK_T10'] = if ($CellPickT10) { '1' } else { '0' }
$flags['T09_RETAINED_PROTECTION_MATRIX'] = if ($RetainedProtectionT09) { '1' } else { '0' }
$flags['T12_SHARED_CHANNEL_MATRIX'] = if ($SharedT12) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_SHARED_AUDIT'] = if ($SharedT12) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_NATIVE_BASE_KEEP_CCG_T12'] = if ($NativeBaseKeepT12) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_NATIVE_BASE_BOUNDARY_AUDIT_T12'] = if ($NativeBaseBoundaryAuditT12) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_MASK_WRITER_T12'] = if ($SharedT12) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_MASK_PREFLIGHT_FAULT_T12'] = if ($SharedT12) { '1' } else { '0' }
$flags['BLENDER_SCULPT_POLYPAINT_V04'] = '1'
$flags['BLENDER_SCULPT_POLYPAINT_BLUR_V01'] = '1'
$flags['BLENDER_SCULPT_POLYPAINT_MULTI_ATTRIBUTE'] = '1'
$flags['BLENDER_SCULPT_POLYPAINT_CPU'] = '1'
$flags['BLENDER_SCULPT_POLYPAINT_LAZY_MASTER'] = '1'
$flags['BLENDER_PP_FACTOR_STREAM_V01'] = '1'
$flags['BLENDER_PP_DIRECT_GRID_V01'] = '1'
$flags['BLENDER_PP_DELTA_RUN_V01'] = '1'
$flags['BLENDER_PP_FACTOR_CACHE_V01'] = '1'
$flags['BLENDER_PP_INTERIOR_NEIGHBORS_V01'] = '1'
$flags['BLENDER_PP_DENSE_GRAPH_V01'] = '1'
$flags['BLENDER_PP_PAGED_OWNER_V01'] = '1'
$flags['BLENDER_PP_CONTIGUOUS_SOURCE_V01'] = '1'
$flags['BLENDER_PP_REUSE_ADJACENCY_V01'] = '1'
$flags['BLENDER_PP_GRAPH_SCRATCH_V01'] = '1'
$flags['BLENDER_PP_GRAPH_DELTA_STREAM_V01'] = '1'
$flags['BLENDER_PP_ADAPTIVE_OWNER_V01'] = '1'
$flags['BLENDER_PP07_PAINT_DELTA_V01'] = '1'
$flags['BLENDER_PP07_PARALLEL_PAINT_V01'] = '1'
$flags['BLENDER_PP07_DIRECT_PROJECT_V01'] = '1'
$flags['BLENDER_PP07B_GRID_PAINT_V01'] = '1'
$flags['BLENDER_PP07B_PARALLEL_FACTORS_V01'] = '1'
$flags['BLENDER_PP07B_PARALLEL_STAGE_V01'] = '1'
$flags['BLENDER_PP07B_TIGHT_STAGE_V01'] = '1'
$flags['BLENDER_PP07B_SPARSE_UNDO_V01'] = '1'
$flags['BLENDER_PP07B_DIRTY_NODES_V01'] = '1'
$flags['BLENDER_PP07C_ADAPTIVE_V01'] = '1'
$flags['BLENDER_PP07C_FACTOR_GUARD_V01'] = '1'
$flags['BLENDER_PP07C_DIRECT_VALUES_V01'] = '1'
$flags['BLENDER_PP07C_SIMD_V01'] = '1'
$flags['BLENDER_PP07D_FUSED_V01'] = '1'
$flags['BLENDER_PP07D_WORKER_SCRATCH_V01'] = '1'
$flags['BLENDER_PP07_AUDIT_RING_V01'] = '1'
$flags['BLENDER_PP07_AUDIT_SMEAR_V01'] = '1'
$flags['BLENDER_PP07_AUDIT_COMPACT_GRAPH_V01'] = '1'
$flags['BLENDER_PP07_AUDIT_GRAPH_PARALLEL_V01'] = '1'
$flags['BLENDER_PP07_AUDIT_GRAPH_STAGE_V01'] = '1'
$flags['BLENDER_PP07_TOPOLOGY_V01'] = '0'
$flags['BLENDER_PP08_LOCAL_STENCIL_V01'] = '1'
$flags['BLENDER_PP08_GI_V01'] = '0'
$flags['BLENDER_PP09_V01'] = if ($Mode -eq 'PP10_COMBINED') { '1' } else { '0' }
$flags['BLENDER_PP09_CACHE'] = $flags['BLENDER_PP09_V01']
$flags['BLENDER_PP09_WAVE_ROOTS'] = if ($Mode -eq 'PP10_COMBINED') { 'ADAPTIVE_REUSE' } else { '0' }
$flags['BLENDER_PP09_DELTA_ALLOC'] = '0'
$flags['BLENDER_PP09_RELEASE'] = '0'
$flags['BLENDER_PP10_SMEAR_PREPARED'] = $flags['BLENDER_PP09_V01']
$flags['BLENDER_SCULPT_POLYPAINT_WORK_MB'] = [string]$WorkMB
$flags['BLENDER_PP08_PROTECTION_PROBE'] = '0'
$flags['PP08_REQUIRE_PROTECTION_HASH'] = '0'
$flags['BLENDER_PP09_MEMORY_AUDIT'] = if ($CcgMemoryT11) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_CCG_SCALAR_GRAIN_T11'] = if ($CcgGrainT11) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_CCG_ORACLE_T11'] = if ($CcgOracleT11) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_CCG_FULL_BATCH'] = if ($CcgFullBatchT11) { '1' } else { '0' }
$flags['BLENDER_SCULPT_COLD_START_LOG'] = if ($Profile) { Join-Path $dir 'cold_start.log' } else { $null }
$flags['BLENDER_SCULPT_POLYPAINT_V04_DIAGNOSTICS'] = if ($Profile) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_DRAW_PROFILE_LOG'] = if ($Profile) { Join-Path $dir 'multires_draw.log' } else { $null }
$flags['BLENDER_MULTIRES_MASK_DIRECT_V01'] = if ($LegacyMask) { '0' } else { '1' }
$flags['BLENDER_MULTIRES_MASK_INPLACE_INIT_V17'] = if ($InPlaceMaskInit -and !$LegacyMask) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_MASK_PARALLEL_INIT_V01'] = $flags['BLENDER_MULTIRES_MASK_DIRECT_V01']
$flags['BLENDER_MULTIRES_FACESETS_DRAW_V01'] = '1'
$flags['BLENDER_MULTIRES_FACESETS_VISIBILITY_V02'] = '1'
$flags['BLENDER_MULTIRES_FACESETS_GESTURES_V03'] = '1'
$flags['BLENDER_MULTIRES_FACESETS_EDIT_V17'] = '1'
$flags['BLENDER_MULTIRES_FACESETS_COARSE_EDIT_T09'] = if ($CoarseBoundaryT09) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_FACESETS_COMPACT_UNDO_V17'] = if ($LegacyFaceSetsUndo) { '0' } else { '1' }
$flags['BLENDER_MULTIRES_FACESETS_AUTOMASK_V17'] = if ($LegacyFaceSetsAutomask) { '0' } else { '1' }
$flags['BLENDER_MULTIRES_HR_EXTRACT_V05'] = '1'
$flags['BLENDER_FACESETS_VISIBILITY_RC2'] = '0'
$flags['BLENDER_FACESETS_GESTURES_RC5'] = '0'
$flags['BLENDER_FACESETS_TOOLS_RC10'] = '0'
$flags['BLENDER_FACESETS_RC1'] = '0'
$flags['BLENDER_FACESETS_BRUSH_V05'] = '0'
$flags['BLENDER_FACESETS_DISPLAY_V05'] = '0'
$flags['BLENDER_FACESETS_QUAD_DISPLAY_V06C'] = '0'
$flags['BLENDER_MULTIRES_FACESETS_QUAD_PREVIEW_V18'] = if ($QuadPreview) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_FACESETS_QUAD_LAYOUT_T09'] = if ($QuadLayoutT09) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_FACESETS_QUAD_SHARED_T09'] = if ($QuadSharedT09) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_FACESETS_QUAD_LAYOUT_MAX_VERTS'] = [string]$QuadLayoutMaxVertices
$flags['BLENDER_MULTIRES_FACESETS_QUAD_WRITE_SHADOW_V18'] = if ($QuadWriteShadow) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_FACESETS_LOCAL_REDRAW_V18'] = if ($LocalFaceSetRedraw) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_FACESETS_L0_FOOTPRINT_V18'] = if ($L0Footprint) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_FACESETS_L0_MASTER_V18'] = if ($L0Master) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_FACESETS_SWEEP_V18'] = if ($FaceSetSweep) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_FACESETS_ID_FLUSH_V18'] = if ($FaceSetIDFlush -or $SharedT12) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_FACESETS_SAFE_WRITES_V18'] = if ($FaceSetSafeWrites) { '1' } else { '0' }
$flags['BLENDER_FACESETS_AUDIT_V01'] = if ($FaceSetsAudit -or $DenseFaceSetSmoke) { '1' } else { '0' }
if ($NativeSmoke) {
    $flags['HR_EXTRACT_TEST_PENDING_VISIBILITY'] = '0'
    $flags['HR_EXTRACT_TEST_BLEND'] = $null
    $flags['NATIVE_MASK_EXTRACT_TEST_BLEND'] = $null
}
if ($DenseSmoke) {
    if (!$Fixture) { $Fixture = Join-Path $Root 'PP08_L7_FIXTURE.blend' }
    if (!(Test-Path -LiteralPath $Fixture -PathType Leaf)) { throw "Missing L7 fixture: $Fixture" }
    $Fixture = (Resolve-Path -LiteralPath $Fixture).Path
    $flags['V17_DENSE_OUT'] = $dir
    $fixtureHash = (Get-FileHash -LiteralPath $Fixture -Algorithm SHA256).Hash
    @{ path = $Fixture; sha256 = $fixtureHash } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dir 'fixture.json') -Encoding UTF8
}
$flags | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dir 'flags.json') -Encoding UTF8
Get-FileHash -LiteralPath $Exe -Algorithm SHA256 | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dir 'binary.json') -Encoding UTF8
$saved = @{}
foreach ($name in $flags.Keys) { $saved[$name] = [Environment]::GetEnvironmentVariable($name,'Process') }
try {
    foreach ($name in $flags.Keys) { [Environment]::SetEnvironmentVariable($name,$flags[$name],'Process') }
    if ($NativeSmoke) {
        # Isolated procedural functional smoke; never open or overwrite artist fixtures.
        $cases = @(
            @{ Name='mask_extract'; Script='multires_native_mask_extract_smoke.py'; Pending='0'; Markers=@('NATIVE_MASK_EXTRACT_HR_PASS','NATIVE_MASK_EXTRACT_HR_UNDO_REDO_PASS','NATIVE_MASK_EXTRACT_HR_REOPEN_PASS') },
            @{ Name='faceset_extract'; Script='multires_hr_faceset_extract_smoke.py'; Pending='0'; Markers=@('MULTIRES_HR_FACESET_EXTRACT_PASS','MULTIRES_HR_FACESET_UNDO_REDO_PASS','MULTIRES_HR_FACESET_REOPEN_PASS') },
            @{ Name='pending_visibility'; Script='multires_hr_faceset_extract_smoke.py'; Pending='1'; Markers=@('HR_CREATE_VISIBLE_PASS','MULTIRES_HR_FACESET_EXTRACT_PASS','MULTIRES_HR_FACESET_UNDO_REDO_PASS') },
            @{ Name='faceset_edit'; Script='multires_hr_faceset_edit_smoke.py'; Pending='0'; Markers=@('HR_CREATE_MASKED_PASS','HR_GROW_SHRINK_SMOKE_PASS','HR_INIT_MATERIALS_PASS','HR_INIT_SHARP_EDGES_PASS','HR_EXPAND_SMOOTH_PASS','T09_NATIVE_BOUNDARY_MULTISTEP_PASS','T03_NATIVE_FACESET_PERSISTENCE_PASS','T03_NATIVE_EDIT_IDENTITY_PAYLOAD_PASS','T03_NATIVE_TOPOLOGY_ADD_PASS','T03_NATIVE_TOPOLOGY_REMOVE_PASS','T03_NATIVE_NONZERO_DISPLACEMENT_PASS','T03_NATIVE_DISPLACEMENT_TOPOLOGY_UNDO_PASS','T03_NATIVE_DISPLACEMENT_REMOVE_REOPEN_PASS','T03_NATIVE_CONNECTED_FACE_REMOVE_PASS','T03_NATIVE_HR_MASTER_METADATA_PASS') }
        )
        $cases | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $dir 'smoke_plan.json') -Encoding UTF8
        foreach ($case in $cases) {
            $script = Join-Path $PSScriptRoot $case.Script
            if (!(Test-Path -LiteralPath $script -PathType Leaf)) { throw "Missing native smoke script: $script" }
            $env:HR_EXTRACT_TEST_PENDING_VISIBILITY = $case.Pending
            [Environment]::SetEnvironmentVariable('HR_EXTRACT_TEST_BLEND', $null, 'Process')
            [Environment]::SetEnvironmentVariable('NATIVE_MASK_EXTRACT_TEST_BLEND', $null, 'Process')
            if ($case.Name -eq 'mask_extract') { $env:NATIVE_MASK_EXTRACT_TEST_BLEND = Join-Path $dir 'mask_extract.blend' }
            if ($case.Name -eq 'faceset_extract') { $env:HR_EXTRACT_TEST_BLEND = Join-Path $dir 'faceset_extract.blend' }
            $stdout = Join-Path $dir ($case.Name + '.stdout.log')
            $stderr = Join-Path $dir ($case.Name + '.stderr.log')
            $quoted = '"' + $script + '"'
            $p = Start-Process -FilePath $Exe -ArgumentList @('--background','--factory-startup','--python-exit-code','1','--python',$quoted) -Wait -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
            if ($p.ExitCode -ne 0) { throw "Native smoke $($case.Name) failed ($($p.ExitCode)); logs: $dir" }
            $output = Get-Content -LiteralPath $stdout -Raw
            foreach ($marker in $case.Markers) {
                if (!$output -or !$output.Contains($marker)) { throw "Native smoke $($case.Name) missing $marker; logs: $dir" }
            }
            Write-Host "PASS $($case.Name)"
        }
        Write-Host "V17_NATIVE_SMOKE_PASS | logs: $dir"
    } elseif ($DenseSmoke) {
        $script = if ($DenseProbeOverride) { (Resolve-Path -LiteralPath $DenseProbeOverride).Path } else { Join-Path $PSScriptRoot 'v17_dense_mask_probe.py' }
        if (!(Test-Path -LiteralPath $script -PathType Leaf)) { throw "Missing dense probe: $script" }
        $stdout = Join-Path $dir 'dense.stdout.log'
        $stderr = Join-Path $dir 'dense.stderr.log'
        $repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
        $sourceHead = (& git -C $repoRoot rev-parse HEAD)
        if ($LASTEXITCODE -ne 0 -or !$sourceHead) { throw 'Cannot identify probe source HEAD' }
        $tracked = @(& git -C $repoRoot status --porcelain --untracked-files=no)
        if ($LASTEXITCODE -ne 0) { throw 'Cannot identify source state' }
        [ordered]@{
            source_head = $sourceHead.Trim()
            tracked_changes = $tracked
            script_path = $script
            probe_override = [bool]$DenseProbeOverride
            script_sha256 = (Get-FileHash -LiteralPath $script -Algorithm SHA256).Hash
            launcher_sha256 = (Get-FileHash -LiteralPath $PSCommandPath -Algorithm SHA256).Hash
        } | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $dir 'source_provenance.json') -Encoding UTF8
        Write-Host "V17 L7 dense probe | logs: $dir"
        $startedUtc = [DateTime]::UtcNow
        $processArgs = @('--factory-startup', ('"' + $Fixture + '"'), '--python-exit-code','1','--python', ('"' + $script + '"'))
        if (!$CcgMemoryT11) {
            $p = Start-Process -FilePath $Exe -ArgumentList $processArgs -Wait -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
        } else {
            # Isolated diagnostics: do not use these durations as uninstrumented
            # A/B timing results. Virtual allocation census is not device VRAM.
            $clock = [Diagnostics.Stopwatch]::StartNew()
            $memoryCsv = Join-Path $dir 'memory_timeline.csv'
            $vmPath = Join-Path $dir 'vm_timeline.jsonl'
            'unix_ms,elapsed_ms,working_set_bytes,private_bytes' | Set-Content -LiteralPath $memoryCsv -Encoding ASCII
            $samples = 0; $vmSamples = 0; $vmComplete = 0; $lastVmSample = 0
            $peakWorking = [int64]0; $peakPrivate = [int64]0
            $p = Start-Process -FilePath $Exe -ArgumentList $processArgs -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
            $null = $p.Handle
            while (!$p.WaitForExit(500)) {
                try {
                    $p.Refresh()
                    $peakWorking = [Math]::Max($peakWorking,[int64]$p.PeakWorkingSet64)
                    $peakPrivate = [Math]::Max($peakPrivate,[int64]$p.PrivateMemorySize64)
                    $samples++
                    ('{0},{1},{2},{3}' -f [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds(),$clock.ElapsedMilliseconds,$p.WorkingSet64,$p.PrivateMemorySize64) | Add-Content -LiteralPath $memoryCsv -Encoding ASCII
                } catch {}
                if ($samples -gt 0 -and $samples % 4 -eq 1 -and $samples -ne $lastVmSample) {
                    $lastVmSample = $samples; $vmSamples++
                    $stamp = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds()
                    try {
                        $census = [PP10.VmProbe]::Capture($p.Handle,[uint64]0)
                        if ($census.complete) { $vmComplete++ }
                        $record = [ordered]@{unix_ms=$stamp;elapsed_ms=$clock.ElapsedMilliseconds;census=$census}
                    } catch {
                        $record = [ordered]@{unix_ms=$stamp;elapsed_ms=$clock.ElapsedMilliseconds;error=$_.Exception.Message}
                    }
                    $record | ConvertTo-Json -Depth 6 -Compress | Add-Content -LiteralPath $vmPath -Encoding UTF8
                }
            }
            $p.WaitForExit()
            $clock.Stop()
            [ordered]@{peak_working_set_sampled_bytes=$peakWorking;peak_private_sampled_bytes=$peakPrivate;
                sample_count=$samples;interval_ms=500;wall_seconds=$clock.Elapsed.TotalSeconds;
                vm_samples=$vmSamples;vm_complete=$vmComplete;exit_code=$p.ExitCode;
                note='diagnostic only; overlapping memory domains; no VRAM or allocator stack attribution'} |
                ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dir 'memory.json') -Encoding UTF8
        }
        # Preserve the native stack trace before reporting failure. Never copy a
        # stale crash report from a previous invocation or unrelated blend.
        if ($p.ExitCode -ne 0) {
            $crashName = [IO.Path]::GetFileNameWithoutExtension($Fixture) + '.crash.txt'
            $crashPath = Join-Path ([IO.Path]::GetTempPath()) $crashName
            if (Test-Path -LiteralPath $crashPath -PathType Leaf) {
                $report = Get-Item -LiteralPath $crashPath
                if ($report.LastWriteTimeUtc -ge $startedUtc) {
                    Copy-Item -LiteralPath $crashPath -Destination (Join-Path $dir $crashName)
                    Write-Host "Fresh native crash report copied: $crashName"
                } else { Write-Warning "Crash report predates current probe: $crashPath" }
            } else { Write-Warning "Native crash report not found: $crashPath" }
        }
        if ((Get-FileHash -LiteralPath $Fixture -Algorithm SHA256).Hash -ne $fixtureHash) { throw "Original fixture hash changed; logs: $dir" }
        if ($p.ExitCode -ne 0) { throw "Dense smoke failed ($($p.ExitCode)); logs: $dir" }
        $output = Get-Content -LiteralPath $stdout -Raw
        if (!$output -or !$output.Contains('V17_DENSE_MASK_HIDE_PASS') -or !(Test-Path -LiteralPath (Join-Path $dir 'dense_report.json'))) {
            throw "Dense smoke missing PASS marker or report; logs: $dir"
        }
        if ($DenseFaceSetSmoke) {
            if (!$output.Contains('T09_DENSE_FACESET_PASS') -or
                !$output.Contains('T09_DENSE_FACESET_GESTURES_PASS') -or
                $output -notmatch 'route=HR[^\r\n]*changed_master_grids=[1-9][0-9]*' -or
                $output -notmatch '\[FACESETS_GESTURE_T09\][^\r\n]*captured=[1-9][0-9]*') {
                throw "Dense Face Set smoke missing native HR stroke or gesture proof; logs: $dir"
            }
            if ($L0Master -and (!$output.Contains('T09_L0_HR_ROUNDTRIP_PASS') -or
                $output -notmatch '\[FACESETS_L0_GESTURE_T09\][^\r\n]*changed_nodes=[1-9][0-9]*')) {
                throw "L0 master bridge regression missing actual gesture and roundtrip proof; logs: $dir"
            }
            if ($L0Master -and $CoarseBoundaryT09 -and (
                !$output.Contains('T09_L0_BOUNDARY_UNDO_REDO_PASS') -or
                $output -notmatch '\[FACESETS_L0_BOUNDARY_T09\][^\r\n]*corners=[1-9][0-9]*')) {
                throw "L0 boundary regression missing actual master edits or exact Undo/Redo proof; logs: $dir"
            }
            if ($CoarseBoundaryT09 -and !$output.Contains('T09_COARSE_BOUNDARY_UNDO_REDO_PASS')) {
                throw "Coarse boundary regression missing retained master Undo/Redo roundtrip proof; logs: $dir"
            }
            if ($ProtectionT09 -and !$output.Contains('T09_PROTECTED_BOUNDARY_PASS')) {
                throw "Requested protected-boundary matrix missing PASS; logs: $dir"
            }
            if ($CellPickT10) {
                $levels = if ($CoarseBoundaryT09) { @(7,3) } else { @(7) }
                foreach ($level in $levels) {
                    if ($output -notmatch ('T10_NATIVE_CELL_QUERY_PASS level=' + $level + ' hits=[1-9]\d*') -or
                        $output -notmatch ('\[FACESETS_CELL_PICK_T10\] level=' + $level + ' grid=\d+ x=\d+ y=\d+ kind=UNIFORM preview=([1-9]\d*) authoritative=\1 nearest_point=\d+')) {
                        throw "T10 cell raycast lacks valid uniform evidence at level $level; logs: $dir"
                    }
                }
            }
            if ($RetainedProtectionT09 -and (!$output.Contains('T09_RETAINED_PROTECTION_PASS') -or
                !$output.Contains('T09_RETAINED_PROTECTION_LEVEL_PASS level=3') -or
                !$output.Contains('T09_RETAINED_PROTECTION_LEVEL_PASS level=0'))) {
                throw "Requested retained protection matrix missing PASS; logs: $dir"
            }
            if ($RoundtripT09 -and !$output.Contains('T09_ALL_LEVEL_ROUNDTRIP_PASS')) {
                throw "Requested all-level roundtrip missing PASS; logs: $dir"
            }
            if ($SharedT12 -and (!$output.Contains('T12_SHARED_STORAGE_INVENTORY_PASS') -or
                !$output.Contains('T12_SHARED_NATIVE_MATRIX_PASS channels=5 undo=5 redo=5'))) {
                throw "Mixed sculpt/color/mask/category/visibility history missing PASS; logs: $dir"
            }
            if ($SharedT12) {
                # Evidence must belong to the mixed-channel Face Set step, not a prime stroke.
                if ($output -notmatch '(?s)\[V17_DENSE_BEGIN\] shared_facesets\s.*?\[FACESETS_ID_FLUSH_V18\] ID-only stroke finished; FaceSet flush, no coordinate dirty tag.*?\[V17_DENSE_TIME\] shared_facesets ') {
                    throw "Shared Face Sets ID-only flush route missing; logs: $dir"
                }
                if ($NativeBaseKeepT12 -and $output -notmatch '\[T12_NATIVE_BASE_KEEP_CCG\] level=7 grids=6144 authority=0') {
                    throw "Native base keep-view route missing; logs: $dir"
                }
                if ($NativeBaseBoundaryAuditT12 -and $NativeBaseKeepT12 -and
                    ($output -notmatch '\[T12_NATIVE_BASE_BOUNDARY\] phase=kept samples=25958400 bit_changed=0 nonfinite=0 max=0 rms=0' -or
                     $output -notmatch '\[T12_NATIVE_BASE_BOUNDARY\] phase=published samples=25958400 bit_changed=0 nonfinite=0 max=0 rms=0')) {
                    throw "Native base boundary did not preserve exact live positions; logs: $dir"
                }
                if ($output -notmatch '\[T12_MASK_PREFLIGHT_FAULT\] result=PASS selected=[1-9]\d* authoritative=0' -or
                    $output -match '\[T12_MASK_PREFLIGHT_FAULT\] result=FAIL') {
                    throw "Mask preflight fault evidence missing or changed persistent fingerprint; logs: $dir"
                }
                if ($output -notmatch '(?m)^\[T12_MASK_WRITER\] outcome=committed axes=[1357] owner=[1-9]\d* scope_payload=[1-9]\d* content=2 storage=[12] authoritative=0\r?$' -or
                    $output -match '\[T12_MASK_WRITER\] outcome=(unknown|invalid)') {
                    throw "Mask writer pilot missing committed content or reported unknown/invalid; logs: $dir"
                }
            }
            if ($QuadWriteShadow) {
                if (!$output.Contains('T12_QUAD_SHADOW_UNIFORM_SEED_PASS')) {
                    throw "Quad shadow uniform native seed missing; logs: $dir"
                }
                $shadowOutput = Get-Content -LiteralPath $stderr -Raw
                if (!$shadowOutput -or $shadowOutput -notmatch '\[T12_QUAD_NATIVE_SHADOW\] result=PASS' -or
                    $shadowOutput -match '\[T12_QUAD_NATIVE_SHADOW\] result=FAIL') {
                    throw "Quad shadow oracle missing uniform-grid evidence or mismatch; logs: $dir"
                }
            }
            if ($OracleT09 -and !$output.Contains('T09_INDEPENDENT_ORACLE_PASS')) {
                throw "Independent Face Set oracle missing PASS; logs: $dir"
            }
            if ($StressT09 -gt 0 -and $output -notmatch ('(?m)^T09_FACESET_STRESS_PASS ' + $StressT09 + '\s*$')) {
                throw "Requested repeated stroke stress missing PASS; logs: $dir"
            }
            if ($FaceSetSweep -and $output -notmatch 'route=HR[^\r\n]*sweep=1') {
                throw "Requested sweep never became active; logs: $dir"
            }
        }
        if ($CcgMemoryT11 -and ($samples -eq 0 -or $vmComplete -eq 0 -or
            !(Test-Path -LiteralPath (Join-Path $dir 'cold_start.log')))) {
            throw "CCG memory diagnostics incomplete; logs: $dir"
        }
        if ($CcgFullBatchT11) {
            $routeTrace = Get-Content -LiteralPath (Join-Path $dir 'cold_start.log') -Raw
            if ($routeTrace -notmatch 'event=CCG_EVAL_ROUTE_T11 route=FULL_BATCH faces=\d+ grids=6144 area=4225' -or
                $routeTrace -match 'event=CCG_EVAL_ROUTE_T11 route=SCALAR faces=\d+ grids=6144 area=4225') {
                throw "Full-batch CCG route not exercised for every L7 full evaluation; inspect fallback reason, not a valid batch result; logs: $dir"
            }
        }
        if ($CcgOracleT11 -and !$output.Contains('T11_CCG_ORACLE_PASS')) {
            throw "CCG normals/displacement oracle missing PASS; logs: $dir"
        }
        Write-Host "V17_DENSE_MASK_HIDE_PASS | original fixture unchanged | logs: $dir"
        if ($DenseFaceSetSmoke) { Write-Host "T09_DENSE_FACESET_PASS | logs: $dir" }
    } else {
        $p = Start-Process -FilePath $Exe -PassThru -RedirectStandardOutput (Join-Path $dir 'stdout.log') -RedirectStandardError (Join-Path $dir 'stderr.log')
        Write-Host "Blender PID $($p.Id) | $Mode | logs: $dir"
    }
} finally {
    foreach ($name in $flags.Keys) { [Environment]::SetEnvironmentVariable($name,$saved[$name],'Process') }
}
