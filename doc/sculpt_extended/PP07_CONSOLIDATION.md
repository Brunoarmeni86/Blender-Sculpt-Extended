# PP07 CPU Paint consolidation — PP07D / V10

## Current handoff — 2026-11-29
- Source checkpoint `3301fed5121db3daf718a88eaeb52865314b1455`.
- Latest CI for that checkpoint: [run 46240632037](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46240632037), five of five jobs passed. Logs explicitly contain `PP07_REFERENCE_PASS`, `PP07B_REFERENCE_PASS`, `PP07C_REFERENCE_PASS`, `PP07D_REFERENCE_PASS` for Windows MSVC, Linux GCC, ASan, UBSan and TSan.
- **Native PP07D build and benchmark PENDING.** User is about to compile locally and run the benchmark and extended Undo/Redo. Do not mark native PP07D validated based on CI alone.
- Freeze implementation while the user runs V10; this update is documentation only. Do not start PP08 until V10 evidence is reviewed and PP07 audit is completed.

## Verified checkpoints
- V8 PP07B native L6 benchmark and two-stroke Undo/Redo passed on the local Windows build.
- V9 PP07C native L6 benchmark: 6,690,816 samples. Uploaded V9 Undo/Redo archive (build 5d2357ea3453): both OFF/ON reports COMPLETE; each of five phase fingerprints identical, Undo restores first stroke and Redo restores second. ON: 64 parallel factor dabs, 2,768 direct-value grids, 2,037,771 direct pixels. No budget aborts. This is not a general validation of every brush/level.
- PP07D standalone differential tests: Linux GCC, Windows MSVC, ASan, UBSan, TSan passed in run 46240414534, including the four-worker mixed resident/cold grid comparison. Does not compile or exercise Blender integration.

## Implementation
- PP07 / PP07B: compact delta stream, grid-owned deltas, bounded topology cache, parallel factors with strict guards, parallel master staging, tight ROI, sparse Undo and selective PBVH dirty nodes.
- PP07C: adaptive small dabs, initialized custom curve table evaluation, in-place final RGBA staging, SSE2 projection with scalar fallback.
- PP07D: plain dry MIX, same display/master level, density 1, parallel-factor eligible. Preflight unique grid ownership. Each worker calculates node factors and directly consumes resident interior samples; serial stream contains only seam and non-resident factors. Original serial closure and cold-source sampling remain authoritative. No live master writes before all staging and Undo capture succeed. Persistent factor scratch uses eight independent slots; each slot retains <=2 MiB after the dab. Batch budget is separate; this is not a total memory cap.
- Flags: BLENDER_PP07D_FUSED_V01, BLENDER_PP07D_WORKER_SCRATCH_V01. OFF remains the common current binary with PP07C enabled and topology cache disabled. Shared cleanup is not an historical binary comparison.

## Audit changes
- Reject out-of-range signed physical indices and unsafe projection dimensions before arithmetic.
- Verify unique/valid grid ownership for fused path, avoid redundant resident preflight.
- Retained scratch counter only counts previously used slots; overflow-safe byte accounting.
- Validate all live/stored grid payloads and sparse pixel indices before Undo payload exchange. Attribute activation/ensure precedes this preflight; this is not a global metadata transaction.
- Preserve exact floating-point delta arithmetic, seam closure and source immutability.
- Four prior C4100 warnings were corrected in PP07B.
- V10 launcher prints failed logs and compares same-phase HR fingerprints automatically, writing validation.json and retaining ZIP on fingerprint mismatch.
- Extended V10 Undo probe: Undo both strokes including initial cold master, Redo both, require actual fused/resident path use in ON.

## Native gates still open
1. Full Blender Release compilation and run V10 OFF/ON with identical L6 fixture and replay. Review medians, p95, each phase fingerprint, activation and memory. Profile time for fused compute is attributed to collect.
2. Run pp07d_undo_probe.py via V10 launcher. Test full cold/warm Undo/Redo sequence; require exact phase fingerprints. No claim of pass until actual run.
3. Isolate FUSED and SCRATCH if combined change regresses. PP07B/C adaptive thresholds remain empirical.
4. Additional native coverage: custom curve + masks/hidden seams, automasking/texture fallback, wet and non-MIX fallback, lower-level projection, topology changes, memory pressure, multi-object and multiple attribute Undo/Redo. Standalone TSan does not validate Blender native worker dependencies.
5. Native drawing remains PBVH node tagging, not partial GPU buffer writes. Full Factors/Paint/Stage kernel fusion across all brush modes and GPU compute are future work. L7/L8 scalability and higher-resolution fixtures belong to PP08.

Do not remove reference paths or enable new flags globally before the native gates. Preserve PP07C as a bisectable checkpoint.


## Windows reproduction — build once, run both tests

Prerequisites: existing configured Release build in C:\BlenderDev\build-physics-v15, source checkout in C:\BlenderDev\blender-physics-v15, Visual Studio C++ toolchain, original PP05_HR_FIXTURE.blend and test_polypaint_pp05_v4.py. Do not replace the fixture or replay while comparing versions. Run from PowerShell:

```powershell
$root = "C:\BlenderDev"
Set-Location "$root\blender-physics-v15"
if ((git branch --show-current) -ne "experiment/polypaint-compute-performance-v01") { throw "Wrong branch" }
git pull --ff-only
if ($LASTEXITCODE -ne 0) { throw "Git pull failed" }
git log -1 --oneline
$vswhere = Join-Path ([Environment]::GetEnvironmentVariable('ProgramFiles(x86)')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw "Visual Studio C++ toolchain not found" }
$cmake = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if (!(Test-Path -LiteralPath $cmake)) { throw "CMake not found" }
& $cmake --build "$root\build-physics-v15" --config Release --target blender --parallel 8
if ($LASTEXITCODE -ne 0) { throw "Build failed" }
& $cmake --install "$root\build-physics-v15" --config Release --prefix "$root\install-polypaint-pp07d"
if ($LASTEXITCODE -ne 0) { throw "Install failed" }
& "$root\install-polypaint-pp07d\blender.exe" --version
```

Run the normal performance replay (OFF/ON, three repetitions each, sampled memory):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File ".\doc\sculpt_extended\tests\run_pp07d_v10.ps1"
```

Run extended native Undo/Redo (OFF/ON, one repetition each):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File ".\doc\sculpt_extended\tests\run_pp07d_v10.ps1" -Repetitions 1 -Replay "C:\BlenderDev\blender-physics-v15\doc\sculpt_extended\tests\pp07d_undo_probe.py" -NoMemory
```

Both scripts produce separate PP07D_V10_* archives under C:\BlenderDev on successful completion (or fingerprint mismatch). On process failure the launcher prints stderr and stdout tails and preserves the run directory; collect that directory and the compiler error, if any. Do not rebuild just because a Python replay failed: diagnose the traceback first.

## V10 acceptance and audit checklist

- [ ] Native build and install succeed; record exact build hash.
- [ ] Performance: six COMPLETE reports, normally 66 HR snapshots (11 per run), validation.json PASS; same fixture/replay/binary hashes across OFF/ON.
- [ ] Compare hashes of colors, geometry, masks, face sets, layers, protection, base color and grid presence; sample count and levels unchanged; zero budget aborts. Compare against V9 checkpoints where inputs match.
- [ ] Undo: two COMPLETE reports, 14 HR snapshots (7 per run), validation.json PASS, two native Undo operations followed by two native Redo operations. BEFORE == UNDONE_FIRST; FIRST == UNDONE == REDONE_FIRST; SECOND == REDONE. Both strokes must change colors. Verify ON actually exercises fused interior samples and sparse Undo. Inspect whether initial grids were cold rather than assuming it.
- [ ] Compare median per-run medians and p95 for Paint, Blur, Smear at radii 45/90/180; cumulative time, memory, repeat variability. Do not attribute unrelated brush noise to PP07D.
- [ ] Check pp07d_fused_dabs, pp07d_interior_samples, pp07d_serial_factors, pp07d_scratch_reused, pp07d_scratch_bytes. Expect OFF to have zero PP07D activations; ON must exercise the intended route. Retained scratch target <=16 MiB, not peak process memory.
- [ ] If performance regresses, isolate FUSED vs SCRATCH (invoke the PS1 directly with -Configurations @('OFF','FUSED','SCRATCH','ON') from PowerShell; use -Profile separately, not as the timing baseline).
- [ ] After native gates, audit PP01–PP07 end-to-end: remove demonstrably redundant allocations, review factor and topology cache lifetime, stage/Undo invariants, parallel read/write ownership and guard fallbacks, redraw coverage, memory accounting and signed index limits. Retain bisectable reference routes until coverage is sufficient.
- [ ] Expand native regression coverage for masks, hidden grids, seam boundaries, custom curves, wet/non-MIX paint, texture and automasking, symmetry, different display/master levels, attribute changes and longer histories. Assess measured benefits before consolidating default flags.
- [ ] Publish final PP07 checkpoint and measured results. Only then consider PP08 L7/L8 and later GPU work.

