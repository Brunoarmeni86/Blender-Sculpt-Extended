# Interactive V15: reproduce PP10 reference flags; no factory reset or fixture replay.
param(
    [string]$Root = 'C:\BlenderDev',
    [string]$Exe = '',
    [ValidateSet('NEW_OFF','PP10_COMBINED')][string]$Mode = 'PP10_COMBINED',
    [ValidateRange(1,8192)][int]$WorkMB = 512,
    [switch]$Profile,
    [switch]$FaceSetsAudit,
    [switch]$LegacyMask,
    [switch]$LegacyFaceSetsAutomask,
    [switch]$LegacyFaceSetsUndo
)
$ErrorActionPreference = 'Stop'
if (!$Exe) { $Exe = Join-Path $Root 'install-polypaint-pp10\blender.exe' }
if (!(Test-Path -LiteralPath $Exe -PathType Leaf)) { throw "Missing executable: $Exe" }
$dir = Join-Path $Root ('PP10_Interactive_' + (Get-Date -Format 'yyyyMMdd_HHmmss_fff'))
New-Item -ItemType Directory -Path $dir | Out-Null
$flags = [ordered]@{}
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
$flags['BLENDER_PP09_MEMORY_AUDIT'] = '0'
$flags['BLENDER_SCULPT_COLD_START_LOG'] = if ($Profile) { Join-Path $dir 'cold_start.log' } else { $null }
$flags['BLENDER_SCULPT_POLYPAINT_V04_DIAGNOSTICS'] = if ($Profile) { '1' } else { '0' }
$flags['BLENDER_MULTIRES_DRAW_PROFILE_LOG'] = if ($Profile) { Join-Path $dir 'multires_draw.log' } else { $null }
$flags['BLENDER_MULTIRES_MASK_DIRECT_V01'] = if ($LegacyMask) { '0' } else { '1' }
$flags['BLENDER_MULTIRES_MASK_PARALLEL_INIT_V01'] = $flags['BLENDER_MULTIRES_MASK_DIRECT_V01']
$flags['BLENDER_MULTIRES_FACESETS_DRAW_V01'] = '1'
$flags['BLENDER_MULTIRES_FACESETS_VISIBILITY_V02'] = '1'
$flags['BLENDER_MULTIRES_FACESETS_GESTURES_V03'] = '1'
$flags['BLENDER_MULTIRES_FACESETS_EDIT_V17'] = '1'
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
$flags['BLENDER_FACESETS_AUDIT_V01'] = if ($FaceSetsAudit) { '1' } else { '0' }
$flags | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dir 'flags.json') -Encoding UTF8
Get-FileHash -LiteralPath $Exe -Algorithm SHA256 | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dir 'binary.json') -Encoding UTF8
$saved = @{}
foreach ($name in $flags.Keys) { $saved[$name] = [Environment]::GetEnvironmentVariable($name,'Process') }
try {
    foreach ($name in $flags.Keys) { [Environment]::SetEnvironmentVariable($name,$flags[$name],'Process') }
    $p = Start-Process -FilePath $Exe -PassThru -RedirectStandardOutput (Join-Path $dir 'stdout.log') -RedirectStandardError (Join-Path $dir 'stderr.log')
    Write-Host "Blender PID $($p.Id) | $Mode | logs: $dir"
} finally {
    foreach ($name in $flags.Keys) { [Environment]::SetEnvironmentVariable($name,$saved[$name],'Process') }
}
