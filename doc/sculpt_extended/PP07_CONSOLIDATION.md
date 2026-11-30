# PP07 CPU Paint consolidation — PP07D / V10

## Current handoff — 2026-11-29

### Native validation update — V10
- Build 3301fed5121d, executable SHA256 4C6E57481D8700DA9ABC50F9B60DB6C0434E28C21E6071A5D3D61D2233194717; fixture SHA256 163E41047FED89FCFFF46E25E92256008145B93B27B3EED74A397A954EC2C996.
- Performance archive PP07D_V10_20261129_091145_933.zip: six COMPLETE reports, 66 exact same-phase HR fingerprints, validation PASS, exit 0 and empty stderr. 6,690,816 samples at L6/master L6; final color hash 8488552297024360753. Identical replay paths hash 1acab140e5ed880a8219e1ab9ef0bb978d9f755090dc67e4a6f12b7080a4b3d4.
- Same binary, PP01–PP07C fixed ON, topology OFF. Median of run medians Paint 45: 14.86 -> 14.78 ms; 90: 45.58 -> 34.87 ms; 180: 98.59 -> 79.27 ms. Mean cumulative Paint 802.032567 -> 658.845733 ms (-17.85%); all brushes 11572.772167 -> 11485.926433 ms (~-0.75%). Paint 45 p95 19.51 -> 22.23 ms; investigate variability. Blur/Smear not directly optimized, Smear 90 median 303.63 -> 318.42 ms. Median sampled peak WS 2.553 -> 2.553 GiB; private 4.446 -> 4.501 GiB.
- Each ON performance run: 309 fused dabs, 9,107,858 interior sample visits, 1,220,533 serial factors, 308 scratch reuses, 279,168 retained scratch bytes. OFF counters zero. Counts are cumulative visits, not unique vertices.
- Extended Undo archives PP07D_V10_20261129_091531_848.zip and PP07D_V10_20261129_091635_074.zip: same binary and fixture; four COMPLETE reports, 28 exact phase snapshots, zero aborts, exit 0, empty stderr. All seven phase fingerprints match between OFF/ON and repeats. BEFORE == UNDONE_FIRST; FIRST == UNDONE == REDONE_FIRST; SECOND == REDONE. Resident grid count 251 -> 339 -> 339 -> 339 -> 251 -> 339 -> 339, including restoration of presence of 88 newly allocated grids (initial fixture is partially resident, not entirely cold). Hashes BEFORE 16308060565763623695, FIRST 9132119757102872386, SECOND 18337365814110691927. Both ON runs: 64 fused dabs, 1,821,556 interior sample visits, 277,720 serial factors, 63 scratch reuses, 279,168 retained bytes, 2,037,771 sparse Undo index requests. OFF fused counters zero.
- **Native V10 L6 benchmark and extended Undo/Redo PASS.** Keep PP07D as validated reference checkpoint for the tested configuration. Additional native coverage and full PP01–PP07 audit remain open; do not enable flags globally, remove fallback paths, or advance to PP08 yet.

### Original handoff context (superseded where noted)

- Source checkpoint `3301fed5121db3daf718a88eaeb52865314b1455`.
- Latest CI for that checkpoint: [run 46240632037](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46240632037), five of five jobs passed. Logs explicitly contain `PP07_REFERENCE_PASS`, `PP07B_REFERENCE_PASS`, `PP07C_REFERENCE_PASS`, `PP07D_REFERENCE_PASS` for Windows MSVC, Linux GCC, ASan, UBSan and TSan.
- Native PP07D build, benchmark and extended Undo/Redo were pending at the original handoff; now PASS as recorded above.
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

## Original native gates and remaining coverage
1. [PASS] Full Blender Release compilation and run V10 OFF/ON with identical L6 fixture and replay. Review medians, p95, each phase fingerprint, activation and memory. Profile time for fused compute is attributed to collect.
2. [PASS] Run pp07d_undo_probe.py via V10 launcher. Test full cold/warm Undo/Redo sequence; require exact phase fingerprints. No claim of pass until actual run.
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

- [x] Native build and install succeed; record exact build hash.
- [x] Performance: six COMPLETE reports, normally 66 HR snapshots (11 per run), validation.json PASS; same fixture/replay/binary hashes across OFF/ON.
- [x] Compare hashes of colors, geometry, masks, face sets, layers, protection, base color and grid presence; sample count and levels unchanged; zero budget aborts. Compare against V9 checkpoints where inputs match.
- [x] Undo: two COMPLETE reports, 14 HR snapshots (7 per run), validation.json PASS, two native Undo operations followed by two native Redo operations. BEFORE == UNDONE_FIRST; FIRST == UNDONE == REDONE_FIRST; SECOND == REDONE. Both strokes must change colors. Verify ON actually exercises fused interior samples and sparse Undo. Inspect whether initial grids were cold rather than assuming it.
- [x] Compare median per-run medians and p95 for Paint, Blur, Smear at radii 45/90/180; cumulative time, memory, repeat variability. Do not attribute unrelated brush noise to PP07D.
- [x] Check pp07d_fused_dabs, pp07d_interior_samples, pp07d_serial_factors, pp07d_scratch_reused, pp07d_scratch_bytes. Expect OFF to have zero PP07D activations; ON must exercise the intended route. Retained scratch target <=16 MiB, not peak process memory.
- [ ] If performance regresses, isolate FUSED vs SCRATCH (invoke the PS1 directly with -Configurations @('OFF','FUSED','SCRATCH','ON') from PowerShell; use -Profile separately, not as the timing baseline).
- [ ] After native gates, audit PP01–PP07 end-to-end: remove demonstrably redundant allocations, review factor and topology cache lifetime, stage/Undo invariants, parallel read/write ownership and guard fallbacks, redraw coverage, memory accounting and signed index limits. Retain bisectable reference routes until coverage is sufficient.
- [ ] Expand native regression coverage for masks, hidden grids, seam boundaries, custom curves, wet/non-MIX paint, texture and automasking, symmetry, different display/master levels, attribute changes and longer histories. Assess measured benefits before consolidating default flags.
- [ ] Publish final PP07 checkpoint and measured results. Only then consider PP08 L7/L8 and later GPU work.



## PP07 Audit V11 — integrated checkpoint, 2026-11-29

Baseline: native PP07D V10 source 3301fed5121d. Audit optional routes fixed OFF vs all ON in the same V11 binary, PP01–PP07D fixed ON and topology OFF. Shared safety/allocator changes apply in both modes. Keep the historical V10 results for detecting common-path regressions. Do not equate V11 OFF with the historical V10 executable.

Implemented:
- A: range checks in sampling and staging; reference-position guard for contiguous PBVH reads and parallel factors; overflow-safe staging budget; preflight snapshot header.
- B/C: compact graph delta output (RGBA difference rather than before/after pair), constant-time removal from scratch pool and retained block-count limit; Undo accounting uses allocated capacities (conservative, may count inline storage twice).
- D: deduplicate repeated first-ring groups before Smear two-ring expansion; cache root position/motion/normal but preserve legacy Smear weighting arithmetic; optional bounded parallel reduction on immutable graph groups (serial graph build, ordered serial emission, independent weight copies); extend direct equal-level warm unhidden staging to Blur/Smear. Keep all existing seam/hidden/cold/lower-level fallback paths. Graph batch limits are logical counts (4096 jobs and 262144 neighbor IDs), not an overall memory cap. Parallel Smear reduction does not parallelize topology resolution or source gathering.
- E: five optional flags grouped in the V11 launcher ON mode, individually isolatable RING/SMEAR/COMPACT/PARALLEL/STAGE; not globally enabled. No premature deletion of legacy/reference paths.
- F: differential reference tests including protected groups, duplicate first-ring representatives, mixed factors and four-worker deterministic output. Native Paint/Blur/Smear two-stroke Undo/Redo probe; Blur/Smear use a real seed Paint stroke before the BEFORE checkpoint to establish local variation.
- Prepared tangent math was rejected: optimized GCC reference run 46242940837 found a 4-ULP difference at input 4 (0x1.f797bf94ee365p-1 vs 0x1.f797bf94ee369p-1). Reverted to the original weighting arithmetic rather than relaxing numerical acceptance. Only cache root inputs.
- Code/reference checkpoint 43dd067ec819: CI run 46243081729, five jobs PASS (Windows MSVC, Linux GCC, ASan, UBSan, TSan), explicit PP07_AUDIT_REFERENCE_PASS and PP07D_REFERENCE_PASS in each log. This is standalone C++ validation, not full Blender runtime validation.

### Windows V11 reproduction

Build once from the same existing source/build directories. Use a new installation prefix; never overwrite PP07D V10.

```powershell
$root = "C:\BlenderDev"
Set-Location "$root\blender-physics-v15"
if ((git branch --show-current) -ne "experiment/polypaint-compute-performance-v01") { throw "Wrong branch" }
git pull --ff-only
if ($LASTEXITCODE -ne 0) { throw "Git pull failed" }
$vswhere = Join-Path ([Environment]::GetEnvironmentVariable('ProgramFiles(x86)')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw "Visual Studio not found" }
$cmake = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
& $cmake --build "$root\build-physics-v15" --config Release --target blender --parallel 8
if ($LASTEXITCODE -ne 0) { throw "Build failed" }
& $cmake --install "$root\build-physics-v15" --config Release --prefix "$root\install-polypaint-pp07audit"
if ($LASTEXITCODE -ne 0) { throw "Install failed" }
& "$root\install-polypaint-pp07audit\blender.exe" --version
$launcher = ".\doc\sculpt_extended\tests\run_pp07_audit_v11.ps1"
powershell -NoProfile -ExecutionPolicy Bypass -File $launcher
foreach ($brush in @('PAINT','BLUR','SMEAR')) {
    powershell -NoProfile -ExecutionPolicy Bypass -File $launcher -UndoBrush $brush -Repetitions 1 -NoMemory
}
```

Expected output: four separate PP07_AUDIT_V11_* ZIP archives (performance, Paint Undo, Blur Undo, Smear Undo). If the script stops, inspect the printed logs and preserve the failed run directory. Acceptance: exact same-phase hashes and presence, no budget aborts, zero exit codes, actual route counters, no meaningful regression in medians/p95 or memory. Compare V11 OFF to V10 separately for shared changes. If an ON regression occurs, isolate flags with -Configurations @('OFF','RING','SMEAR','COMPACT','PARALLEL','STAGE','ON'). Do not use profiling runs as latency baselines.

### Remaining gates
- [PASS] Native build, V11 performance replay, all three brush-specific Undo/Redo probes, graph staging and parallel reduction activation (see verified results below).
- Graph-stage and parallel batch counters confirmed. The seeded graph Undo test is not comprehensive coverage of multi-attribute, texture, masks, wet paint, different Multires levels or longer histories.
- Recheck high-valence topology, mixed hidden/masked grids, texture and automasking, different display/master levels and attribute switches before default enablement or removal of legacy paths. No claim of exhaustive absence of bugs.
- No PP08, GPU compute, partial GPU draw uploads or Blender 5.4 port introduced by V11.

## PP07 Audit V11 — native results (verified 2026-11-29)

- Binary build 7356a785e9ea; SHA256 1DDA2A56517263F29D39532CDAD1FCFF102D13C04BBDC6ED1C51F83DB2BA0573. All four archives share fixture SHA256 163E41047FED89FCFFF46E25E92256008145B93B27B3EED74A397A954EC2C996. Performance replay SHA256 02BABA08A10F04814A90CDF898C5B26CDF0DBA51A239EE28A4546897CF1EE60A; Undo replay 81B3057ADA7051720886D83EDC4384469AF51BF43BFA5C268809B8A9A0A6875E.
- Performance archive PP07_AUDIT_V11_20261129_094845_653.zip: 6 complete sessions, 66 same-phase fingerprints identical, validation PASS, exit 0, empty stderr, no budget aborts. L6/master L6 6,690,816 samples. Final color hash 8488552297024360753.
- Audit OFF/ON mean cumulative ms: Paint 638.3353 -> 648.4840 (+1.59% time); Blur 2458.6313 -> 2419.1646 (-1.61%); Smear 8346.2841 -> 4535.4027 (-45.66%); total 11443.2508 -> 7603.0513 (-33.56%, 1.505x). These are sums of recorded stroke timings, not total wall-clock session time.
- Median of run medians ms (OFF -> ON): Paint45 14.912 -> 14.768; Paint90 34.711 -> 35.183; Paint180 79.487 -> 79.471; Blur45 23.973 -> 24.808; Blur90 84.197 -> 85.147; Blur180 392.242 -> 379.527; Smear45 80.101 -> 80.855; Smear90 309.760 -> 159.631; Smear180 1303.652 -> 668.337. Smear180 p95 1317.480 -> 678.516 ms (median of run p95 values).
- Median sampled peak WS 2.549 -> 2.567 GiB; private 4.301 -> 4.324 GiB. Every ON run: 945 compact graph dabs, 7,012,168 compact delta emissions, 2,454 parallel batches, 13,732 direct graph stage grids. Audit OFF counters zero, PP07D fused dabs 309 in both. Parallel reduction activated only on Smear90/180 in this replay. Counts are cumulative visits/emissions, not unique samples.
- Historical V10 ON vs V11 OFF (different binaries, not a paired flag experiment): total mean cumulative 11485.9264 -> 11443.2508 ms (-0.37%). Blur45/90/180 medians increased 6.75%, 8.05%, 5.34% respectively. Cause not isolated; investigate shared-path changes vs measurement variability. V11 ON compared with historical V10 ON is not a controlled single-variable comparison.
- Undo archives: Paint 095222_577, Blur 095302_572, Smear 095342_764 (full prefix PP07_AUDIT_V11_20261129_). Each has 2 COMPLETE reports and 14 exact fingerprints (7 phases per run), exit 0, empty stderr, no budget aborts. BEFORE == UNDONE_FIRST; FIRST == UNDONE == REDONE_FIRST; SECOND == REDONE for all six sessions; distinct initial/first/second color hashes. Paint grid presence 251 -> 339 -> 339 -> 339 -> 251 -> 339 -> 339. Blur and Smear seeded 339 grids throughout. Paint ON 64 fused dabs and 2,037,771 sparse Undo requests; Blur ON 64 compact graph dabs, 2,055,492 delta emissions/sparse requests, 2,832 graph stage grids; Smear ON 62 compact graph dabs, 2,016,043 delta emissions/sparse requests, 496 parallel batches and 2,742 graph stage grids (counts relative to BEFORE). All audit counters zero for OFF.
- **Native correctness gates PASS for tested L6 scenarios (12 sessions, 108 snapshots).** Retain V11 as candidate optimized baseline, including all five optional routes for this tested fixture. Do not remove fallbacks or globally enable untested combinations. Before final default flag consolidation, isolate the small-brush regressions and investigate cross-build Blur slowdown. No need to rebuild for isolated flag replay; use existing V11 binary. Further coverage and L7/L8 remain separate gates; no GPU claims.


## PP07 Audit V11 — isolated flag benchmark, 2026-11-29

Archive PP07_AUDIT_V11_20261129_100014_411.zip, build 7356a785e9ea, same binary/fixture/replay hashes as the preceding V11 performance benchmark. 21 COMPLETE sessions (three per mode), 231 independently checked HR snapshots (11 phases, 21 runs each), exact equality on all 13 fingerprint fields per phase, validation PASS, exit 0 for all runs, empty stderr, no budget aborts. Final color hash 8488552297024360753; 6,690,816 samples. Per-run flags verified: PP01–PP07D fixed ON, topology OFF, only named audit flag enabled in isolated modes, all five ON in ON. Paths hash 1acab140e5ed880a8219e1ab9ef0bb978d9f755090dc67e4a6f12b7080a4b3d4.

Mean cumulative recorded stroke time (ms; smaller is better):
| Mode | Paint | Blur | Smear | Total | Total reduction vs OFF |
|---|---:|---:|---:|---:|---:|
| OFF | 667.47 | 2475.89 | 8427.95 | 11571.30 | 0% |
| RING | 655.23 | 2426.52 | 8442.31 | 11524.06 | 0.41% |
| SMEAR | 651.09 | 2436.27 | 8172.89 | 11260.25 | 2.69% |
| COMPACT | 653.89 | 2412.09 | 8387.29 | 11453.27 | 1.02% |
| PARALLEL | 649.39 | 2441.71 | 4561.31 | 7652.41 | 33.87% |
| STAGE | 654.65 | 2443.75 | 8391.84 | 11490.24 | 0.70% |
| ON | 651.57 | 2413.62 | 4488.35 | 7553.54 | 34.72% |

OFF/ON median of run medians (ms): Paint 45 15.11/15.14, 90 36.18/34.87, 180 80.44/78.87; Blur 45 24.45/24.66, 90 83.55/85.17, 180 388.10/376.45; Smear 45 80.08/80.01, 90 308.82/158.38, 180 1299.93/668.38. Smear 180 median p95 1314.95/680.41 ms. Median sampled peak WS OFF/ON 2.566/2.549 GiB; private 4.483/4.465 GiB. PARALLEL alone recorded 2454 reduction batches, COMPACT alone 945 graph dabs and 7012168 compact delta emissions, STAGE alone 13732 direct stage grids; ON recorded all three counters. No claim that RING/SMEAR route activation was separately counted.

Decision: parallel reduction alone accounts for 97.5% of the absolute total time savings of the full bundle. ON is still 1.29% faster than PARALLEL alone by mean cumulative time; retain full ON as the best tested L6 candidate (including compact delta storage and direct staging), with PARALLEL as the essential optimization. Small standalone gains are not established beyond measurement variation; don't remove fallback or force defaults based on this evidence. Blur's cross-build slowdown versus V10 was not isolated by this same-binary experiment; no claim it is fixed. Full native coverage remains limited to tested L6 scenarios; V11 Undo/Redo separately validated for all three brushes in preceding archives. PP07 performance experiment is complete for this fixture; next PP08 scalability work can use the reproducible full ON configuration while preserving PP07D and reference routes. Begin with L7, measure memory and budget handling before L8; keep additional native coverage gates open. No GPU work or new source changes in this documentation commit.


## PP08A — native L7 reference baseline, 2026-11-29

Archive PP08_L7_V12_20261129_110330_073.zip, launcher 7bd1438d26c2, executable build 7356a785e9ea, SHA256 1DDA2A56517263F29D39532CDAD1FCFF102D13C04BBDC6ED1C51F83DB2BA0573. Fixture SHA256 7DB6B2DF0198F418BB0568BCE3272B220859A28D569F585A6939D21AA3886FD4; replay 02BABA08A10F04814A90CDF898C5B26CDF0DBA51A239EE28A4546897CF1EE60A; paths hash 132270286fb62f5e5b32f0bce38d7fc74b8ee8a9cbbf3aeb696d4a8a8b5044d8. L7/master L7, 6144 grids, side 65, 25,958,400 samples. The fixture was promoted from L6 using lazy master stroke entry and saved before benchmarking. Initial resident grids 749, final 823; initial/final color hashes 13100599396749556095 / 13901125795408583571. This is a different fixture/path from L6, so cross-level timing comparisons are indicative rather than a controlled density-only experiment.

All six sessions COMPLETE (three OFF, three ON), 66 HR snapshots (11 per run), all 15 fingerprint fields independently compared exactly by phase. Exit 0, stderr empty, zero budget aborts. Geometry, base color, masks, hidden, protection, Face Sets and Layers unchanged throughout. Fixed 512 MiB work budget, no profiling, PP08 stencil flag OFF in every run, five Audit flags OFF vs ON. Both modes use the same V11 binary and fixed PP01–PP07D flags; no PP08 kernel is measured yet.

Mean cumulative stroke times ms OFF/ON: Paint 1577.3164 / 1410.4272; Blur 10426.4895 / 10175.2056; Smear 31885.1184 / 16998.6392; total 43888.9243 / 28584.2720 (-34.8713%, 1.5354x). Smear reduction 46.6879% (1.8757x). OFF_1 Paint total 1916.1 ms vs OFF_2 1410.5 and OFF_3 1405.4; do not attribute the aggregate Paint difference to the Audit graph flags. Median of run medians OFF/ON (ms): Paint45 34.45/34.31,90 64.99/64.97,180 174.68/174.05; Blur45 76.89/76.86,90 291.14/292.69,180 1680.51/1635.69; Smear45 279.20/143.21,90 1095.71/560.26,180 4870.26/2652.47. Median of run p95 values Smear180 4930.80/2690.51 ms. Median sampled peak WS 6.2156/6.2383 GiB; private 11.0618/11.0458 GiB; process wall time 79.1620/64.7186 s. Sampled peaks are not a complete allocation trace.

Every run: fused Paint 480 dabs. Every ON run: 945 compact graph dabs, 21,240,446 compact delta emissions, 8,896 parallel reduction batches, 11,872 direct graph stage grids. OFF Audit counters zero. 480 Paint,480 Blur,465 Smear dabs. These are counts of operations/visits, not unique samples.

Decision: full V11 ON is the measured PP08 control. Target local interior graph bypass, bounded read-only stencil jobs and seam/hidden/cold fallback; retain exact arithmetic order and all-or-nothing publication. Do not relax the 512 MiB budget until actual memory accounting and native correctness are validated. L7 Undo/Redo, masks/hidden variation, L8 and PP08 candidate tests remain outstanding. No claim that V12 launcher already contains the PP08 kernel or that single-fixture results cover all sculpt scenarios.


## PP08B-F — integrated L7 candidate, 2026-11-29

The PP08 candidate is opt-in via BLENDER_PP08_LOCAL_STENCIL_V01=1; keep the validated V11 installation and the old path. No default enablement or L8 claim. PP08 is a specialized CPU path; no GPU implementation in this checkpoint.

- B: split eligible positive-factor roots into per-grid blocks (up to 1024 roots), and send all other candidates through the complete V11 residual graph. No whole-mesh auxiliary array.
- C: compact graph factor stream, stable first-insertion semantics, grid ownership validation before collecting, no per-sample hash allocation for strict singleton roots. Convert back to the original factor map when required; the residual graph still uses its existing owner/cache data structures.
- D/E: read-only parallel stencil jobs for Blur (one ring, four neighbors) and Smear (two rings, up to twelve neighbors), sorted physical-index order and original Smear weighting arithmetic. A halo must remain strictly inside the same grid: margin 2 for Blur, 3 for Smear. A hidden first-ring sample stops expansion through that sample, but its source is validated. Cold grids, seams, cage and different display/master levels remain on the existing path. The generic residual graph and final publication are not made fully parallel.
- F: retained root/work scratch capped at 4+4 MiB per invoking thread; the existing shared factor-stream cache retains up to 8 MiB. Conservative per-grid support bound plus residual source count (overlap intentionally double counted) and preflight full-grid staging upper bound; if they do not fit, retry the original entire dab before publication. This remains an estimated local-work budget (640 bytes/sample), not a precise process memory limit. Keep 512 MiB fixed for the initial experiment; near-budget work may use fallback. No partial master writes or relaxed budget. Cold-only dabs and small graph dabs use the reference calculation. Existing sparse Undo, stage validation and atomic color publication are retained.
- Source review: validate CCG area and hidden bitmap layout, unique grid ownership for the factor stream, bounded index arithmetic, no worker cold base sampling, independent mutable weight copies, serial deterministic merge, invalid/duplicate factor rejection. Support/group counts for the hybrid route are conservative estimates, not unique counts. Root/brush/batch/fallback/retention/factor-stream counters are exported.
- Standalone differential tests: 32 combinations (17/65 side, mixed resident/cold, sparse/dense, hidden, Blur/Smear with actual directional weight), byte-identical compact deltas against V11, serial vs four workers, signed zeros/subnormal input, duplicate, index, nonfinite, hidden-path and budget rejection. Fixed an MSVC lambda-capture test compile failure. Run 46252379346 at ffffa102ac7e: Windows, GCC, ASan, UBSan, TSan all PASS, explicit PP08_STENCIL_REFERENCE_PASS verified in all five logs. Later native glue adds cold/layout checks and per-brush counters. Full Blender build and real fixture tests remain required.
- Benchmark launcher V12 now compares BASE (old V11 full ON), NEW_OFF (new executable with PP08 disabled), NEW (same new executable with PP08 enabled). Three repeats, identical fixture/replay/budget; require 11 snapshot phases per run, exact fingerprint including hidden and mask fields, no aborts, actual Blur and Smear route activation and compact stream counters in NEW, no activation in NEW_OFF, bounded retained scratch. Failure archive retained. A launcher string replacement error was corrected; Windows PowerShell parse check added to CI.

### Native test commands (one compilation, separate prefix)

```powershell
$ErrorActionPreference = 'Stop'
$root = "C:\BlenderDev"
Set-Location "$root\blender-physics-v15"
if ((git branch --show-current) -ne "experiment/polypaint-compute-performance-v01") { throw "Wrong branch" }
git pull --ff-only
if ($LASTEXITCODE -ne 0) { throw "Git pull failed" }
$vswhere = Join-Path ([Environment]::GetEnvironmentVariable('ProgramFiles(x86)')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw "Visual Studio not found" }
$cmake = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
& $cmake --build "$root\build-physics-v15" --config Release --target blender --parallel 8
if ($LASTEXITCODE -ne 0) { throw "Build failed" }
& $cmake --install "$root\build-physics-v15" --config Release --prefix "$root\install-polypaint-pp08"
if ($LASTEXITCODE -ne 0) { throw "Install failed" }
Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass -Force
$launcher = ".\doc\sculpt_extended\tests\run_pp08_l7_v12.ps1"
$base = "$root\install-polypaint-pp07audit\blender.exe"
$new = "$root\install-polypaint-pp08\blender.exe"
& $launcher -Exe $base -CandidateExe $new -Repetitions 3 -WorkMB 512
foreach ($brush in @('PAINT','BLUR','SMEAR')) {
    & $launcher -Exe $base -CandidateExe $new -Configurations @('BASE','NEW') -UndoBrush $brush -Repetitions 1 -WorkMB 512
}
& $launcher -Exe $base -CandidateExe $new -Configurations @('BASE','NEW') -Fixture "$root\PP05_HR_FIXTURE.blend" -ExpectedLevel 6 -Repetitions 1 -WorkMB 512
```

Acceptance: 9 L7 performance sessions (99 checkpoints), 6 L7 Undo sessions (42 checkpoints), 2 L6 regression sessions (22 checkpoints). Paint is a control; graph routes must be active in Blur and Smear. Compare NEW vs NEW_OFF for actual flag gain and BASE vs NEW_OFF for common code regressions; inspect p50/p95, sampled working/private peaks, wall time, stencil coverage, fallback count and actual per-brush changes. Use separate profiled runs only if needed. No L8 test until L7 correctness, performance and memory review is complete. Further native mask, texture, unequal-level and multi-attribute coverage remains open.


## PP08 native partial acceptance — 2026-11-29

Four archives received: L6 performance PP08_L6_V12_20261129_120410_653.zip; L7 Undo Paint 120023_535, Blur 120141_187, Smear 120253_458. Baseline build 7356a785e9ea; candidate 13c25d6d68bd, executable SHA256 AA96578F9107AFBD106A6BF137B27477552B1567CEE2F49925D452D6AA124168. All use 512 MiB work budget, no profiling. All eight sessions COMPLETE, exit 0, empty stderr, zero budget aborts. Independently compared 15 fingerprint fields across 64 snapshots and all four Undo/Redo transitions per brush. All exact. The native fixtures have empty hidden lists and zero fully masked HR corners; this is not native coverage of nontrivial masking/visibility. Synthetic coverage remains separate.

L6 paired BASE/NEW single repetition, same fixture/replay/path as previous L6: total stroke ms 7557.2411 / 5075.9375 (-32.83%); Paint 647.9170 / 647.5704, Blur 2391.0935 / 1376.9962, Smear 4518.2306 / 3051.3709. Medians (ms) BASE/NEW: Paint45 15.304/14.970,90 34.958/34.471,180 80.755/77.253; Blur45 25.018/25.696,90 84.627/53.049,180 375.438/200.413; Smear45 79.241/81.012,90 159.248/145.169,180 676.482/390.721. p95 Blur180 384.644/203.573, Smear180 680.338/395.526. Sampled peaks WS 2.595/2.546 GiB, private 4.558/4.388 GiB; wall 25.22/22.41 s. Final color hash 8488552297024360753 matches V11. Candidate accepted 631 stencil dabs (321 Blur,310 Smear), 14,813,904 local root visits, 5,697,079 residual visits, 25,411 blocks, 0 attempted-stencil fallbacks. Compact factor stream used 945 dabs, 314 map fallbacks (not stencil failures), 21,516,097 factor visits. Last retained stencil scratch 1,836,076 bytes. Small-radius latency differences and aggregate gains remain single-pair observations, not isolated same-binary measurements.

L7 Undo: Paint resident grid count 749 -> 837 -> 837 -> 749 -> 837; two changes and exact double Undo/Redo. Blur and Smear seed Paint, resident grids 837 throughout; exact colors and all fingerprints. NEW Blur 64 stencil dabs, 7,168,048 local roots, 976,256 residual, 8,448 blocks, last retained 3,360,760 bytes; NEW Smear 62 dabs, 6,492,672 roots, 1,395,468 residual, 7,992 blocks, last retained 4,261,800 bytes. No stencil or map fallback in these graph Undo tests. Paint NEW stencil counters zero as intended. Sampled peak WS/private GiB BASE/NEW: Paint 8.039/12.168 vs 8.086/12.289; Blur 6.212/11.037 vs 6.246/11.100; Smear 6.245/11.062 vs 6.256/11.156. Wall s BASE/NEW: Paint 32.09/31.33, Blur 29.72/28.31, Smear 31.22/29.13; these include initialization, snapshots and Undo/Redo, not isolated stroke latency.

Outstanding: the main L7 nine-session BASE/NEW_OFF/NEW performance archive was not among the four uploaded archives. Do not claim final performance acceptance, same-binary isolation, native masked/hidden coverage, or L8 readiness yet. No recompilation required for the missing L7 comparison; rerun only if the archive is unavailable.


## PP08 native L7 performance acceptance — 2026-11-29

Archive PP08_L7_V12_20261129_115015_671.zip completes the previously missing main experiment. Manifest: fixture SHA256 7DB6B2DF0198F418BB0568BCE3272B220859A28D569F585A6939D21AA3886FD4, replay 02BABA08A10F04814A90CDF898C5B26CDF0DBA51A239EE28A4546897CF1EE60A, paths 132270286fb62f5e5b32f0bce38d7fc74b8ee8a9cbbf3aeb696d4a8a8b5044d8, BASE executable 1DDA2A56517263F29D39532CDAD1FCFF102D13C04BBDC6ED1C51F83DB2BA0573 (7356a785e9ea), candidate AA96578F9107AFBD106A6BF137B27477552B1567CEE2F49925D452D6AA124168 (13c25d6d68bd). Three runs each BASE, NEW_OFF, NEW; fixed V11 flags ON, topology OFF, stencil OFF/OFF/ON respectively, 512 MiB estimated work budget, no profiling. All nine COMPLETE, exit zero, empty stderr. Independently compared 15 fingerprint fields across 99 snapshots and checked invariant geometry/base color/mask/Face Sets/layers/protection/hidden. Exact across all phases, zero budget aborts. Resident grids 749 to 823; final color hash 13901125795408583571. Hidden lists empty, mask/protection hashes equal empty-seed value; actual masked/hidden native coverage remains outstanding.

Mean cumulative stroke times ms BASE / NEW_OFF / NEW: Paint 1436.1423 / 1392.3759 / 1397.6756; Blur 10266.8199 / 10090.0564 / 3201.9108; Smear 17091.4293 / 17118.7749 / 6842.3036; overall 28794.3915 / 28601.2072 / 11441.8900. Same-binary NEW_OFF to NEW: -59.9951%, 2.4997x. BASE to NEW: -60.2635%, 2.5166x. BASE to NEW_OFF: -0.6709% overall, no meaningful aggregate regression observed. Paint effectively unchanged in same-binary comparison.

Median of three run medians ms BASE / NEW_OFF / NEW: Paint45 34.172/34.330/34.316, Paint90 66.422/65.310/65.962, Paint180 175.795/171.519/172.018; Blur45 76.809/75.047/40.925, Blur90 297.851/292.498/114.809, Blur180 1648.034/1630.721/476.686; Smear45 142.958/147.478/102.611, Smear90 559.967/569.298/246.280, Smear180 2678.916/2676.384/1007.049. Median of run p95 values for Blur180 1677.244/1643.507/483.870 ms; Smear180 2705.424/2707.609/1020.309 ms. These are replay stroke times, not individual dab latencies or interactive FPS.

Median sampled peak working set GiB 6.2248/6.2692/6.2333; private GiB 11.0709/11.0647/11.0920; wall seconds 65.0179/64.6405/47.3113. No meaningful process-memory reduction or increase demonstrated; peaks sampled at 500 ms. Every NEW run identical counters: 945 accepted stencil dabs (480 Blur,465 Smear), 63,577,905 local root visits (85.2756% of 74,555,779 positive-factor visits), 10,977,874 residual visits, 76,168 stencil blocks, 76,474,159 conservative support bound sum, zero stencil or factor-map fallbacks, last retained stencil scratch 5,339,516 bytes. NEW_OFF counters all zero. These are cumulative visits, not distinct samples.

Decision: PP08 native performance gate PASS on L7; combined five supplied archives cover 17 completed sessions and 163 exact phase snapshots (including L6 performance and L7 Paint/Blur/Smear double Undo/Redo). Retain PP08 opt-in as validated experimental candidate, not universal default. Next: native fixture with nonempty masks/hidden and seam-crossing strokes; then profile residual graph and prepare memory-safe L8 feasibility (102,242,304 samples, no automatic L8 full replay before process-memory check). GPU not implemented. No claim that 512 MiB limits total Blender process memory.


## PP08G-I — protection, residual adjacency and temporary memory candidate

Source checkpoint 17b8bf4c3970. Keep native validated PP08 build 13c25d6d68bd installed separately. All existing PP08 flags remain enabled in the benchmark. New BLENDER_PP08_GI_V01 defaults off.

G: disposable native replay uses actual mask flood and box gestures (full and 0.375 fractional bands) plus a hide box inside the brush footprint but away from the stroke center. Require nonempty persistent protection and hidden data; on candidate require full, fractional and hidden sample counts, unchanged exact protected RGBA hash, unchanged geometry/attributes/protection, actual CCG boundary delta visits during the two tested strokes, changed unprotected color, zero budget abort and exact double Undo/Redo. BASE uses the original exported fields because its executable predates the new protected-color probe. Candidate NEW_OFF/NEW both export and compare protected fingerprints. Native gesture execution has not yet been tested; a failing setup is not a passed protection test. No input fixture is saved or overwritten.

H: optional per-dab direct-mapped cache for residual two-ring physical neighbors: 2048 slots, up to 16 neighbors per slot; preserve original traversal order, do not cache oversized fans, no cross-dab references. Only the serial graph builder owns the cache. Immutable source and original reduction/publication contracts retained.

I: bound temporary stencil work to waves of <=8192 roots, serial deterministic emission into a private result, no publication until all waves succeed. Preserve root and residual order. Release redundant global compact delta vector and factor map after per-grid delta collection, before staging/Undo; large factor streams are released instead of retained. Retention and released-byte counters are estimates/cumulative capacity, not net process RAM savings. Existing 512 MiB estimated-work gate and whole-dab fallback unchanged. New probe reports logical payload sizes of resident master, CCG positions/normals/masks, persistent displacement/mask/hidden; these are not total heap, Undo, PBVH, GPU or allocator measurements. Reviewed subdiv_ccg_alloc_elements and displaced face-batch scratch: full-resolution arrays remain needed; do not change geometric storage until measured. No L8-ready claim.

Standalone differential run 46257780079 (e1f92453107e) passed all five jobs with the new cache/wave kernel. Exact comparisons retain previous 32 combinations, sorted stream, hidden paths, seams, fractional factors, invalid input and serial/parallel results, plus actual cache hits/misses, work cap and multi-wave gate. Later CI at 17b8bf4c3970 checks Windows PowerShell V12/V13 parser and Python py_compile. See run 46258219623 for latest status. Standalone CI does not compile full Blender or run bpy operators.

### Native V13 single-build protocol

```powershell
$ErrorActionPreference = 'Stop'
$root = "C:\BlenderDev"
Set-Location "$root\blender-physics-v15"
if ((git branch --show-current) -ne "experiment/polypaint-compute-performance-v01") { throw "Wrong branch" }
git pull --ff-only
if ($LASTEXITCODE -ne 0) { throw "Git pull failed" }
$vswhere = Join-Path ([Environment]::GetEnvironmentVariable('ProgramFiles(x86)')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw "Visual Studio not found" }
$cmake = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
& $cmake --build "$root\build-physics-v15" --config Release --target blender --parallel 8
if ($LASTEXITCODE -ne 0) { throw "Build failed" }
& $cmake --install "$root\build-physics-v15" --config Release --prefix "$root\install-polypaint-pp08gi"
if ($LASTEXITCODE -ne 0) { throw "Install failed" }
Set-ExecutionPolicy -Scope Process -ExecutionPolicy Bypass -Force
$launcher = ".\doc\sculpt_extended\tests\run_pp08gi_v13.ps1"
& $launcher -Repetitions 3 -WorkMB 512
& $launcher -Fixture "$root\PP05_HR_FIXTURE.blend" -ExpectedLevel 6 -Repetitions 1 -WorkMB 512
foreach ($brush in @('PAINT','BLUR','SMEAR')) {
    & $launcher -Protection -UndoBrush $brush -Repetitions 1 -WorkMB 512
}
```

Acceptance: BASE validated PP08 ON, NEW_OFF same candidate GI disabled, NEW same candidate GI enabled; all full previous PP08 flags ON. Nine L7 perf sessions (99 checkpoints), three L6 regression sessions (33 checkpoints), nine protected L7 sessions (63 checkpoints), total 21 sessions / 195 expected HR checkpoints, five archives with PP08_L*_V13 prefix. Compare same-binary NEW_OFF/NEW and historical BASE independently; examine protected hashes, seam coverage, activation, cache hit ratio, bounded work peak, release bytes, p50/p95, sampled private/working set and wall time. Do not equate logical payload estimates or cumulative release counter with process RAM savings. If any test fails, preserve its automatically archived diagnostics. L8 remains deferred until this native gate and memory analysis.


## V13 native results — performance regression; protection setup blocked

Archives L7 142234_167 (9 complete sessions, 99 exact snapshots), L6 143115_431 (3 complete, 33 exact), protection 143233_026_FAILED. BASE build 13c25d6d68bd, NEW_OFF/NEW ee75191ae9e5 candidate SHA256 DE20CB4454D38BE074141B523515A20806DEFB5FCEB8A2A7145D1FE4B333FED6. Independently checked 15 fingerprint fields in all 132 snapshots, all exact by phase, zero budget abort, 12 COMPLETE with empty stderr. Final L6/L7 colors 8488552297024360753 / 13901125795408583571. Unprotected fixtures only.

L7 mean cumulative ms BASE/NEW_OFF/NEW: Paint 1399.495/1538.514/1592.336; Blur 3246.269/3474.285/4011.386; Smear 10255.509/8669.822/10638.538; total 14901.273/13682.620/16242.259 (+18.7% NEW vs NEW_OFF). Smear totals vary substantially between repeats: BASE 12025.9/11874.8/6865.9; NEW_OFF 12121.5/6953.6/6934.4; NEW 8669.0/9305.2/13941.4 ms. Do not treat this as clean isolation of individual cache/wave/release effects. Median-of-run-medians Blur180 480.816/477.172/572.506; Smear180 1760.497/1026.491/1392.962 ms. L6 total 5044.659/5167.890/5418.935 ms (+4.9% same-binary; one repeat only). Keep PP08 baseline, GI opt-in OFF; separate H cache and I waves/release before considering default adoption. No claim of demonstrated speedup.

L7 median sampled WS GiB 6.2335/6.2747/6.2253; private 11.0378/11.1179/11.0606. L6 private 4.3947/4.5661/4.4746. L7 NEW 945 GI dabs, 17,751,133 cache hits / 8,911,812 misses, 8763 waves, max work 163840 bytes, cumulative released vector capacity 518892940 bytes, retained stencil scratch 1822896 vs 5339516 bytes in NEW_OFF. Payload diagnostics L7: CCG positions, normals, persistent displacement each 311500800 bytes; resident color master 55634800 bytes; combined logical 0.922 GiB, masks zero. These counters do not explain all private process memory and must not be added as total allocation or interpreted as cumulative release savings. L6 NEW 631 GI dabs, 9428191 hits/4170417 misses, 2217 waves, work peak 163840, released capacity 173865640. No demonstrated material process RAM reduction.

Protection failed on first BASE Paint setup before any protected checkpoint: TypeError enum "INSIDE" not found in ('OUTSIDE', 'Inside'). This is an operator argument error, not a protected-color failure. Corrected exact case to "Inside" in ed24f1aa9d38. No recompilation needed to rerun protection. Blur/Smear protection not reached. L8 remains blocked pending real protection coverage and memory feasibility.


## PP09 — scalability and memory engine (approved 2026-11-29)

Conversation checkpoint: protection reruns reported 9/9 sessions, 63/63 exact snapshots, giving V13 aggregate 21/21 sessions and 195/195 snapshots. Archive IDs 144213_340, 144435_099, 144655_784; raw archives must be independently rechecked before treating this report as a verified release gate. The previous performance regression remains unresolved. Preserve PP08 baseline and GI default OFF.

### PP09A — repeatable fixtures
- QUICK: deterministic procedural quad fixtures at L3–4; STANDARD: L5–6, regular and irregular base meshes with configurable base face count; STRESS: original L7 fixture unchanged for historical comparisons. L8 remains explicit and blocked pending memory feasibility.
- Record seed, base topology, subdivision level, sample count, geometry/color/protection hashes, executable hash and feature flags. Never overwrite user fixtures.
- Exercise Paint, Blur, Smear, masks (full/fractional), hidden regions, boundary crossing and double Undo/Redo. Require nonempty coverage and exact expected fingerprints before accepting performance data.
- Distinguish geometric resolution from resident color density/coverage where supported; do not silently change color representation.

### PP09B — isolated ablation
- Independent opt-in switches for residual adjacency cache, stencil waves and early temporary release. Preserve current baseline and existing GI compatibility semantics; no default activation.
- Compare same executable with all off, each switch individually, and all on; sweep 8192, 32768, 131072 roots and a budget-aware adaptive size. Include interactions only after individual measurements. Deterministic order, transactional publication and fallback must remain unchanged.
- Interleave paired repeats (minimum three, more when noisy); report median, p95, per-brush and total stroke times, counters and exact snapshots. No speedup claim from mixed-build comparisons alone.

### PP09C — memory attribution
- Sample process private bytes and working set by lifecycle phase: load, subdivision, sculpt entry, first stroke, repeated strokes, Undo/Redo, exit. Track peaks and retained capacity separately.
- Attribute Undo, evaluated mesh/depsgraph, CCG/PBVH, persistent displacement, color master, GPU/staging and scratch where instrumentation supports it. Avoid double-counting aliases and distinguish logical payload, allocated capacity and process commit.
- Report bytes per million geometric and resident color samples. Do not equate 512 MiB estimated-work cap with process RAM cap. Investigate dominant allocations before further scratch reductions.
- Gate L8 on measured memory headroom, safe cancellation and correctness; do not automatically run it.

Status: roadmap approved; PP09 implementation, native fixture validation and isolated performance/memory measurements pending. No C++ or launcher changes in this documentation checkpoint.


### PP09 V14 implementation checkpoint — same original L7 fixture

User decision supersedes procedural fixture plan: retain original L7 file and same stroke replay for direct comparisons; procedural fixture generator deferred. Native PP09 options default OFF; legacy GI behavior preserved unless PP09 override enabled. V14 launcher `run_pp09_v14.ps1` isolates CACHE, WAVE8, WAVE32, WAVE128, ADAPTIVE, DELTA, RELEASE and combined NEW against NEW_OFF. 512 MiB estimated-work cap unchanged. Adaptive selects a bounded wave size from actual roots and source budget; not a process RAM limit. Native performance not yet measured. CI run 46271316655 passed all seven jobs (Linux/Windows isolated reference, PowerShell parse, three sanitizers and commit status publication) before PP09C native instrumentation. Full Blender compilation is not covered by that workflow.

PP09C opt-in -MemoryAudit adds timestamped HR snapshots with guarded allocator live bytes/blocks, accounted Undo stack total, sculpt subset, color-master subset, step count, independent cumulative maxima of stage color allocation capacity, per-grid delta vector capacity and factor stream capacity before Undo, plus current retained stage pool. Existing CCG/persistent displacement/master payloads remain. Windows process samples include UTC millisecond timestamps for alignment. Undo totals are existing shared accounting, not allocator totals; subsets overlap. Peaks may occur in distinct dabs. The factor counter excludes map and allocator overhead, and observes post-release/pre-Undo storage only. Guarded allocator excludes untracked allocation domains and GPU VRAM. Process private bytes are neither logical payload nor necessarily resident RAM. No attribution of the remaining evaluated-mesh, depsgraph, PBVH, GPU or allocator fragmentation gap yet; investigate after native data. Do not claim complete process memory reconciliation or L8 feasibility.

Native candidate install prefix: C:\BlenderDev\install-polypaint-pp09. Use existing original L7 fixture and replay. Run performance without MemoryAudit/Profile; run separate audit with -MemoryAudit. Validate exact existing fingerprints and route counters. Protection replays can use -Protection -UndoBrush PAINT/BLUR/SMEAR, with NEW_OFF and NEW at minimum; extend to isolated modes if needed. No automatic L8. Check latest CI status and full native build before running replay. Baseline installation must remain available (launcher still hashes it).


### PP10 V15 — bounded reuse, prepared Smear, memory provenance

PP08/NEW_OFF remains the control. V15 launcher run_pp10_v15.ps1 (candidate install-polypaint-pp10) keeps the original L7 fixture, same replay and 512 MiB estimated-work cap. Default matrix: NEW_OFF, CACHE, ADAPTIVE, ADAPTIVE_REUSE, CACHE_REUSE, SMEAR_PREPARED, PP10_COMBINED. Early RELEASE and WAVE8 remain opt-in historical comparisons, not promoted. All new brush routes are opt-in. Stable adaptive execution retains a bounded capacity (up to 131072 Work elements), rounds growth to powers of two, and preserves wave execution and transactional publication. Native route counters require actual reuse/prepared Smear activity. Reference tests include large-small-large dab sequences and exact delta comparisons.

Prepared Smear originally cached normal length, projected motion and motion length. Optimized Linux reference reported a 2-ULP weight difference (run 46277254051, exit 106). Revised candidate 974667289983 keeps only projected motion and restores the original coupled reduction. Legacy weight() is unchanged; no tolerance relaxation. Linux reference passed at that commit; validate the full latest matrix before local build. The reference now exercises mutable per-worker preparation, exact weights and final deltas.

MemoryAudit V15 adds UTC-aligned cold-start event logs with guarded allocator live counts, CCG allocation/neighborhood/evaluation and PBVH partition/bounds/visibility scopes, and external Windows x64 VirtualQueryEx census every fourth process sample. The census distinguishes committed private/mapped/image regions and reserve-only address space; largest private allocation-base groups are diagnostic, not owner attribution. It is not a GPU VRAM census or a heap-stack profiler. CI checks known 8 MiB reservation with 2 MiB committed. Native evaluation duplication, exact allocation ownership, depsgraph and GPU attribution still require measurement. Do not infer the reported private-vs-guarded gap is Polypaint or automatically enable L8. MemoryAudit must be separate from performance replay. Full native Blender build and real L7 benchmarks remain mandatory.


### PP11–PP20 / Multires — revised integration order (2026-11-29)

PP10 V15 final standalone reference CI 46277713470 at e8f99a468b6c: all seven jobs passed. This does not compile the full Blender application. Complete native V15 build and L7 performance, protection and memory replay before selecting defaults. Keep V14 and PP08 reference, original fixture, 512 MiB estimated-work cap and separate MemoryAudit. L8 remains blocked by memory headroom and correctness.

Approved shared roadmap: [Shared Microgeometry](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/experiment/cycles-extended-performance-v01/doc/sculpt_extended/SHARED_MICROGEOMETRY_ROADMAP.md). Advance the 5.4 migration before deep GPU/drawing integration, not after PP20.

1. PP11 + M01–M03: measure cold start, evaluation lifetime, CCG/OpenSubdiv/Depsgraph and native allocations using V15 evidence. Do not remove ownership-critical copies based solely on private bytes.
2. G54-00–02: pinned clean upstream Blender 5.4 baseline, audit PBVH drawing, meshlets, MDI, shared partitioning, GPU culling/buffer changes (PRs #162144, #164462, #166181, #164606); verify actual availability on selected SHA and Multires grids. Port validated features incrementally with native parity tests and backward-compatible data migration. No duplicate viewport drawing or meshlet infrastructure.
3. M04–M06: leverage validated upstream drawing/dirty updates, optimize layer compositing/local Commit and Undo; preserve existing batch OpenSubdiv, journal, sparse zero-grid and frame/weight caches. Repeat memory profiling after port.
4. MG00–03: source/license/capability audit and backend-neutral patch identity, revisions, seam adjacency, dirty regions and conservative bounds; isolated CPU/OpenSubdiv vs GPU evaluation experiments may run before port. Native GPU primary for drawing; CUDA/Warp optional compute. OptiX optional renderer only. No dependency adoption or performance claim yet.
5. PP12–PP14 + MG04–05: controlled scaling; sparse/tiled color and MicroDetail storage with lossless baseline, explicit precision, seam/mask/hide correctness, partial publication and transactional Undo. L8 gate only after measured headroom; adaptive color resolution cannot discard source detail.
6. PP15–16 + M07 + MG06–07: GPU compute, persistent buffers and partial synchronization on validated 5.4 infrastructure; display vs editing LOD separated; CPU reference and fallback preserved.
7. PP17–20 + M08 + MG08–09: color layers and artist tools, shared Cycles/Baking adapters, streaming, NanoMesh/LOD, format and regression consolidation. Rendering snapshots immutable; no renderer-owned editable master, no assumption of shared physical buffers.

Use Windows/Linux reference CI, sanitizers, route activation and native hashes for every meaningful stage. On RTX 3080 query optional capabilities; separate VRAM, host commit, residency and logical payload. Record p50/p95, dirty bytes and cold/warm costs. No full port or implementation of PP11+ in this documentation change.


### PP10 V15 — native L7 benchmark checkpoint (2026-11-29)

Native build e8f99a468b6c, original 6144-grid L7 fixture, same candidate executable for ablations, 512 MiB estimated-work cap. Five user-supplied result archives (PP08_L7_V15_20261129_162808_116, 164736_036, 164933_049, 165101_423, 165231_390). Session analysis reports 29/29 completed, 295/295 snapshots validated, no reported fingerprint divergence. Performance 21 sessions (7 configurations x 3), memory audit 2 sessions, protection 6 sessions (Paint/Blur/Smear OFF/combined). Preserve archives locally as evidence; raw ZIPs not uploaded by this documentation commit.

| Configuration | Median total stroke seconds | Relative to NEW_OFF |
|---|---:|---:|
| NEW_OFF | 11.736 | reference |
| CACHE | 11.562 | -1.48% |
| ADAPTIVE | 11.894 | +1.35% |
| ADAPTIVE_REUSE | 11.714 | -0.19% |
| CACHE_REUSE | 11.774 | +0.33% |
| SMEAR_PREPARED | 13.714 | +16.86% |
| PP10_COMBINED | 11.392 | -2.93% |

Combined repeats 11.130/11.392/11.393 s; combined median Paint/Blur/Smear 1.448/3.279/6.670 s versus NEW_OFF 1.437/3.191/7.069 s. Three repeats are insufficient for a robust general speedup claim. Prepared-only mode not promoted; combined preferred experimental candidate, not default. Retain NEW_OFF and previous build references. Combined route reports 942 reuse events, 3 grows, 0 evictions, 465 prepared Smear dabs per replay; no stencil fallback reported in performance replays. Protection checks report 38,262 hidden and 38,262 fully masked samples unchanged, 36,624 partial-mask samples equivalent, exact double Undo/Redo and matching other fingerprint fields across tested modes.

Memory audit: 47 complete VM census samples. Peak process private bytes approx 11.073/11.121 GiB (OFF/combined), peak working set 6.254/6.232 GiB, pre-stroke committed private 10.933/10.901 GiB; guarded live 1.059 GiB before and 1.083 GiB after strokes in both. These measures are not additive. OFF committed private jumps from ~2.027 to ~9.859 GiB between ~6.8 and ~8.9 s. Four largest reported private allocation-base groups ~1019.06, 1014.69, 1011.06, 1010.50 MiB (~3.96 GiB total). Grouping alone does not identify an allocator, library, GPU driver or owner; no attribution without call stacks or controlled isolation. VM census is not device VRAM. Major growth precedes the first stroke, so prioritize startup/evaluation/drawing rather than small Polypaint scratch reductions.

Cold-start trace reports two CCG evaluations, OFF 2525/2498 ms and combined 2419/2372 ms; CPU PBVH build 26.6/27.4 ms. Different CCG/Subdiv identities and guarded memory falling before second allocation do not establish simultaneous retention or prove redundant evaluation; check revision, dependency, mask/displacement and ownership invariants before reuse. Sculpt entry 2667/2548 ms (may overlap other phase timings). No L8 test or scaling claim.

### PP11 / M01–M03 — next implementation gates

- PP11A: attribute large private allocation groups using controlled lifecycle snapshots, Windows allocation-stack/heap tracing where available, modules and allocator evidence; distinguish reserve, commit, residency, guarded totals and device memory. Never subtract overlapping domains as an ownership ledger.
- PP11B: instrument GPU backend/driver, device capabilities, resource creation/free and VRAM accounting where supported; record GPU/backend/build/driver. No NVIDIA-only requirement.
- PP11C: audit PBVH draw VBO/IBO, staging, upload and lifetime; distinguish CPU tree build from drawing. Reuse upstream Blender 5.4 work rather than create a competing drawing engine.
- PP11D: trace CCG evaluator lifecycle and depsgraph invalidation; investigate safe reuse only if topology, geometry, displacement, mask and revision contracts match. Preserve Undo/save/reopen and failure fallback.
- PP11E: controlled original L7 fixture viewport vs background/no draw comparison, identical preparation and explicit phase markers; distinguish unavailable UI operations from equivalent phases. Record cold/warm p50/p95, private committed, working set, guarded and VRAM, dirty bytes. Keep audit separate from timed strokes.
- PP11F / G54-00: pinned clean 5.4 baseline, verify upstream changes and port order as in Shared Microgeometry roadmap; MG00 license/source/capability audit may proceed independently.
- Gate: no default promotion, L8, full merge, or source/renderer ownership change until native correctness, measured benefit and memory headroom are demonstrated. PP11 code not implemented by this checkpoint.


### Release gate — complete 5.2.3 before 5.4 (approved 2026-11-29)

This decision supersedes earlier migration ordering. Finish PP11A–E on the current 5.2.3 baseline. PP11F is now **5.2.3 consolidation and release readiness**, not G54-00. Attribute memory and GPU/draw costs, test viewport/background, and implement only verified safe CCG reuse or other measured fixes. No speculative ownership changes or default promotion. Follow with FIX01 local corrections, FIX02 integrated native regressions (Multires, separation, Polypaint, Sculpt Layers, Undo/Redo, masks/hide, UV and existing sculpt tools), and RELEASE: working production build, reproducible configuration, rollback reference and frozen commit. Batch changes to minimize local compilation, use reference Actions first, then native Windows build and original L7 fixture plus artistic smoke tests. L8 remains optional only with demonstrated headroom. Move G54-00–02 and MG00–09/MicroDetail/Adaptive LOD integration after the stable release gate; do not start a full 5.4 port while fixing 5.2.3. Preserve the previous shared roadmap as the subsequent plan. This is a scheduling decision, not an implementation or release claim.


### Final 5.2.3 stabilization roadmap — V16 through RC1 (approved 2026-11-29)

This expands the release gate above. Keep the existing 5.2.3 integration, PP08/PP10 reference installations and original L7 fixture intact. No 5.4 port, new GPU engine, MicroDetail, NanoMesh, Adaptive LOD or Shared Microgeometry integration until the stable release gate. Use incremental native builds for artist feedback, reference Actions first, and independent correctness/performance gates. Reference CI is not a native Blender build. Milestones below describe planned work unless explicitly identified as existing or user-tested.

**V16 — cumulative working build / FIX01**
- Install separately at C:\BlenderDev\install-polypaint-v16; use the existing build-physics-v15 directory and the experiment/polypaint-compute-performance-v01 branch. The previous integration V15 is an ancestor (comparison at c43ff76392ae: ahead 221, behind 0); no redundant merge.
- Keep PP10_COMBINED candidate and complete interactive launcher flags. User reports better large-brush Polypaint and functioning HR Face Set drawing/display and Mask Extract after enabling the correct flags. These are artistic observations, not quantified benchmarks.
- Include current Face Set stroke/draw audit, HR extraction dispatch, optional extraction caps (zero disables user caps, not mesh index or RAM constraints), explicit-ID menu entry, and changed-node-only Hide invalidation. Relevant commits d09ca4c, 70f8868, 3ec7394, 6ab2120, e512e46, 81f6328, 33f29bc, c43ff76. Native compilation and behavioral validation pending.
- Smoke tests: Paint/Blur/Smear large radii, HR Face Set Draw/Box/Lasso/Line, visibility and Mask by ID, native Mask/Face Set Extract and explicit-ID extraction, Multires Split/Separate, layers Strength, undo/redo and save/reopen. Record remaining unsupported operators separately from regressions.

**V17 — HR Face Sets functional completion**
- Audit native operator semantics and support matrix first. Do not simply remove base-only poll guards or enable RC1/RC10 globally. Retain safe refusal for unsupported contexts; use a single authoritative categorical HR master and valid coarse projection.
- FS17A: create from mask and visible geometry, Face Set-to-mask and mask-to-Face Set conversion, merge/invert categorical selection where semantically defined; respect hidden regions, masks, seams and Undo.
- FS17B: Grow/Shrink on HR grids, inspect RC10 implementation and replace full-domain temporary storage with bounded boundary-frontier processing where equivalent. Remove the experimental 16,777,216-sample cap only after bounded-memory and index-safety tests on original L7; no unconditional removal of safety checks.
- FS17C: native Expand by topology and curvature, active-set expansion and boundary smoothing. Define propagation, tie breaks, categorical IDs, seam ownership and stop/cancel semantics; no interpolation of integer IDs. Geometry-changing operations require a separate correct HR implementation.
- FS17D: Init from materials/base topology where semantics map correctly; HR automasking across brushes, consistent cursor picking, visibility and cross-level persistence. Verify L0/HR transitions, save/reopen and Undo/Redo.
- FS17E: optimize Hide/Show via changed regions, avoid redundant scans and copies, profile Undo and index-buffer recreation. Preserve cross-level visibility and source data. Compare uniform/dense/mixed grids, protected samples, multi-node seams, large selection and no-op paths.
- Gate: supported operator matrix with native tests, explicitly documented remaining unsupported modes, no silent coarse fallback on HR data, deterministic categorical results and no Polypaint regression.

**V18 — PP11A–F / Multires performance**
- PP11A/B: allocation provenance, Windows heap/VM and GPU resource lifecycle, driver/backend metadata, distinct commit/resident/guarded/device budgets.
- PP11C: PBVH draw VBO/IBO, dirty ranges, staging, index-buffer reuse and local uploads. No duplicate drawing architecture.
- PP11D/E: CCG/OpenSubdiv/Depsgraph lifecycle, duplicate evaluation investigation, safe reuse only when revision and ownership invariants match; viewport/background comparison, cold/warm/change-level timings and RAM/VRAM.
- PP11F: consolidate measured improvements. Large-brush Polypaint fast paths for fully covered grids (only when factors/protection/texture semantics permit), stroke-local reusable data, local color uploads, uniform color grids where lossless, Smear collection and sparse Undo. Strength/compositing and Undo optimizations must preserve exact or explicitly approved reference behavior.
- MASK18A — first Paint Mask stroke latency (user-reported, high priority, investigate alongside V16/V17): separately measure mouse-down to first visible mask, first dab and following dabs, after file load, Sculpt entry, level switch, mask clear and Undo. Audit first-touch CCG mask creation/initialization, evaluated mesh invalidation, PBVH mask VBO allocation/fill/upload, Undo capture, brush factors, seam handling and any synchronization. Compare unmasked and already-masked meshes with identical stroke/radius; mask absent versus explicitly present; original L7 plus lower levels. Attribute cost before optimization. Consider lazy zero representation, bounded preparation, local Undo and dirty-mask upload only if native invariants permit; do not move cost blindly to startup or preallocate full masks for every object. Preserve mask values, hidden/protected samples, seams, level changes, Undo/Redo, save/reopen and no-op behavior. Record p50/p95 input latency, peak memory and first vs warm dab; aim for interactive first stroke without worsening entry time or RAM.
- Gates: original L7, same replay and 512 MiB estimated-work cap, radius sweep and representative artist strokes, per-brush p50/p95, phase timings, dirty bytes, private commit/working set/guarded/VRAM, exact hashes, masks/hide, Undo/Redo and save/reopen. No L8 without measured headroom.

**V19 — extraction and local fixes**
- Improve HR Mask/Face Set Extract with optional thickness, boundary-only smoothing and contour interpolation, selectable extraction level, source shape preservation, optional transfer of Polypaint/UV/attributes. Audit seams and topology, reject unsupported data explicitly, avoid modifying the source. Validate Multires Split/Separate preservation of Sculpt Layers and other masters.
- Stabilize Sculpt Layers Strength, local commit, Multires level switching, existing sculpt brushes and remaining artist-reported bugs. Prefer proven fixes over feature expansion.

**RC1 — release gate**
- Freeze a reproducible Windows 5.2.3 production candidate with source SHA, build flags, launcher, rollback installation, known limitations, native smoke/regression results, original L7 performance and memory measurements. Test ordinary menu entry points, repeated operations, Undo/Redo and saved files. Fix blockers before freeze; do not label unimplemented operators complete.
- Resume Blender 5.4 baseline and Shared Microgeometry roadmap only after release acceptance. No code change or completed implementation implied by this roadmap update.


### V17 cumulative checkpoint — HR operator and Mask performance candidates (2026-11-29)

Native user feedback: complete launcher improved large-brush Polypaint; Draw Face Sets and Mask Extract function. Hide remains slow, Face Set/Mask gesture tool selection was problematic, first Mask stroke slow. HR Extract after visibility editing rejected pending visibility; exiting/re-entering Sculpt Mode works around it. No new native timing numbers yet.

- FIX01: 0794aa5/f9c8744 attribute-only visibility publication before successful staged HR extraction, no geometry reshape. Legacy exact retained level only; keep failure guard for pending coordinates/unsupported layouts. Test without manual mode exit.
- FS17A: d9ee5d3/3aaa64e Create Face Set from Masked (>0.5) and Visible uses existing categorical HR writer, hidden protection and affected-node Undo, exact retained highest level only, legacy non-RC10. Visible creates a new group rather than clearing the entire master/default color; All/Selection and lower-level semantics are not implemented. 8d3d6ea fully covered grids stay uniform; 216a0b7 direct uniform/exact-level ID access for Face Set-to-Mask and seam-only iteration preserving traversal order.
- FS17B: 39966c5 synchronous Grow/Shrink on highest retained level, immutable input, direct cardinal neighbors in interiors, native adjacency on boundaries, uniform interior skip, changed-grid staging and changed-node Undo. No RC10 16M fixed cap; estimated staged + dense Undo ID payload budget 512 MiB, not total process-memory limit. Legacy V17 candidate flag BLENDER_MULTIRES_FACESETS_EDIT_V17=1. Explicit-ID menu 8eb0a69. Lower levels/L0 and RC2 coexistence not covered by this path.
- MASK18A: 8f6604a/808208f direct CCG mask write reuses unchanged factor pipeline; 91e3959 same-level publication copies finite values instead of interpolation (signed-zero fallback). a2e58e5 optional parallel first GridPaintMask allocations, with original mandatory reevaluation retained. No claim that first-stroke reevaluation is solved. Interactive candidate enables BLENDER_MULTIRES_MASK_DIRECT_V01 and BLENDER_MULTIRES_MASK_PARALLEL_INIT_V01; -LegacyMask disables both; -Profile captures cold_start.log. Same-level copy remains common.
- Hide: c43ff76 changed-node invalidation; 1f0b9dc/82d8390 uniform visibility fast paths in quad counting and four index builders. Mixed visibility path preserved. Native performance and draw parity not yet verified.
- CI 46285938452 at b115b76: seven jobs PASS; 524,288 scalar Mask comparisons with legacy arithmetic, plus existing Polypaint reference and sanitizer matrix. Later edits need latest CI check. Native Blender code is not compiled by that workflow. Native smoke scripts now include optional Hide/Create Visible/Extract sequence, Create Masked and Grow/Shrink; these have not been executed. Use original L7 for performance and protection; cube smoke is functional only.
- Remaining before 5.2.3 release: native cumulative build and regression, first-touch CCG reevaluation attribution/removal if safe, gesture execution validation, lower-level HR editing/visibility, Init/Expand/other unsupported Face Set operations, PP11A–F and V19. Do not mark the whole V17 or PP11 complete, change stable defaults, enable L8, or port to 5.4 yet.


### V17 follow-up — material initialization, Undo, visibility and menu audit

- 664cc73: HR Create captures all affected node Undo payload before parallel categorical writes; estimated dense Undo cap 512 MiB. Tags PBVH before Undo finalization and re-tags only the same surviving tree.
- f082c5b: Init by Material Slots assigns fresh categorical IDs grouped by base material slot, protects hidden HR samples, preserves base geometry and captures affected-node Undo. Legacy HR only at exact retained highest level; other Init modes still explicitly refused. Fresh IDs intentionally avoid collision with hidden groups, unlike native numeric material-index IDs.
- fe8eece: prefilter HR Hide/Show/Isolate nodes by actual visibility changes; uniform grids use bit-span tests, exact dense grids compare native decisions, lower-level mixed grids fall back conservatively. Avoid allocating per-node scratch/Undo on unaffected nodes. RC2 persistent path retains its existing handling.
- 11b0910: Extract reads uniform and exact-level categorical IDs directly; different levels retain nearest-sample lookup.
- 3608d55: explicit-ID visibility and mask menu operations use EXEC_DEFAULT, avoiding cursor override in header menus; expose Replace/Add/Remove/Others mask modes. Existing toolbar tool identifiers verified for all eight gesture tools, actual viewport execution remains a native test.
- df31fc1: native material-init smoke test; 0375836: CI syntax checks for the two Sculpt Python UI files. Previous checkpoint bad5a14 reference CI run 46286633415 SUCCESS. New native behavior, first stroke latency and memory/performance not verified until cumulative build.
- Expand, true HR boundary automasking, remaining Init modes, lower-level Grow/Shrink and Create, PP11A-F, V19 remain open. No 5.4 migration yet.


### V17 follow-up — brush flyouts, HR initialization and automasking

User requirement: Mask and Face Sets Box/Lasso/Line/Polyline must be selectable from the **brush's own toolbar flyout**, not only separate toolbar icons, ordinary Sculpt menus or F3. Gestures are workspace tools, not brush assets. Return to Paint Mask / Draw Face Sets must work from the same group.

- 583d664: group each native brush with its four gesture tools in the Sculpt toolbar, remove duplicate standalone gesture groups. 91a3651: persistent Mask and Face Sets dropdowns in the tool header, including the brush itself, accessible while a gesture is active. Execute tool selection in header; next viewport interaction runs the existing tool keymap. Test actual click-and-hold/arrow flyout, header selection, viewport gestures, return to brush, switching workspace and re-entering Sculpt Mode. The asset shelf remains a brush asset selector, not a gesture picker.
- 0d24e2f/e347db3: CI static AST regression checks unique flyout membership and header entries, in addition to Python syntax checks. Not a native UI execution test.
- e2d65b3: Init from Loose Parts, base Normals, UV Seams, Sharp Edges, Creases and Bevel Weight reuses base face connectivity and assigns fresh categorical HR IDs to visible samples. Hidden samples preserved; exact retained highest level, same Undo budget. Normals means base face normals, not fine HR curvature. Existing HR Face Set Boundaries initialization remains unsupported. 0c9900b: native sharp-edge smoke scenario, not executed.
- a464576/172037a: opt-in HR Face Set automasking candidate reads retained categorical IDs, direct uniform/exact-level sampling, nearest sampling at other levels, active cursor ID and cached factors. Boundary detection uses cardinal neighbors inside grids and native CCG neighbors including seam duplicates at edges. For Draw Face Sets with boundary automasking, precompute factors before parallel ID writes to avoid cross-grid read/write races; this can add initial latency and dense factor memory. Launcher enables candidate, -LegacyFaceSetsAutomask restores old behavior. Test ordinary sculpt, Paint/Mask/Smear, active group protection, boundary propagation, seams, symmetry, first dab and Undo at original L7. Native correctness and performance unverified; RC2/L0 not covered by this candidate.
- ed2f758: guard legacy HR from native modal Expand which writes only base faces. Real HR modal Expand (topology/curvature/cancel/undo) and boundary smoothing are still open; use HR Grow/Shrink meanwhile. Do not equate this refusal with completed Expand.
- Previous checkpoint db67bdd CI 46294627443 SUCCESS. New UI reference run 46295207349 pending at time of record. Compile and test cumulative V17, keep V15/V16 installations, no stable default switch or 5.4 port. PP11A-F, remaining exact-level/low-level HR functionality and first Mask stroke CCG rebuild remain outstanding.


### V17 follow-up — categorical boundary edit, explicit expansion and compact Undo

- e52da06/5165448/08d378d: Smooth HR Face Set Boundary by ID uses an immutable-input, synchronous binary majority step (ties retain current category; eroded samples take most frequent other positive ID, then lowest ID). Respects hidden samples unless Modify Hidden is requested. Categorical only: no coordinate changes, distinct from Relax or geometric fairing. Same changed-grid staging/Undo and retained highest-level restriction as Grow/Shrink.
- 04b1944/4df426d/51104e8: explicit Expand Active HR Face Set by Steps and Expand with Angle Limit, 1–64 adjacency steps, default 4, local normal-angle cutoff default 45 degrees. Initial boundary scan then sparse per-step frontier, changed-grid staging, single Undo and no live writes before budget checks. Estimated 512 MiB staging/Undo budget remains conservative; frontier buffers released before capture. This expands an existing active categorical group, not a cursor-seeded modal geodesic/curvature preview. Native modal Expand remains guarded, and true interactive preview/cancel is outstanding.
- 01234c2/2aea9e7/a763fd0: compact HR Face Set Undo stores native uniform/dense descriptors with exclusive copied dense ownership; uniform grids allocate no ID array. Undo/Redo exchanges descriptors without allocating; step memory counts current compact payload separately from capture-time node totals. Existing dense path retained; launcher 480e696 enables candidate with -LegacyFaceSetsUndo ablation. Existing conservative operator budget remains unchanged until native measurement; no claim of reduced whole-process RAM yet.
- 2b91a0b/4115a6b: reference CI validates 768 categorical neighborhood combinations (also reversed order), 16 repeated compact Undo/Redo exchanges, allocation counts, live memory accounting and cleanup. Full matrix run 46297381681 SUCCESS on Windows/Linux and ASan/UBSan/TSan; this is not native Blender compilation. ce1d85b adds native Grow vs one-step Expand equality, two-step monotonicity, angle cutoff and Smooth smoke. Native tests not executed yet.
- 99c0d79: cumulative launcher -NativeSmoke runs isolated factory-startup native Mask Extract, Face Set Extract, pending-visibility extraction, HR editing/initialization/Expand/Smooth cases and checks explicit markers/exit codes. Existing interactive launch is unchanged; no artist file touched. Run only on a fresh V17 native binary. V17 UI remains brush flyouts plus header dropdowns; gestures, selecting/returning to brush, Undo/Redo, save/reopen, protected L7 and performance remain required native gates.
- Compile next into separate install-polypaint-v17; preserve V15/V16. No stable default changes or 5.4 port. Remaining: real modal HR Expand, lower-level edit semantics, HR-boundary Init, geometry operators, first Mask stroke CCG rebuild and PP11A-F/V19. Native build and functional tests take priority over adding further unverified code.


### V17 native functional validation — 2026-11-29 21:22 CET

User-supplied logs from PP10_Interactive_20261129_212226_193. Native Windows Blender 5.2.3 binary f4b421b82bde, SHA256 EF7F5AE3E6A861546D39983B44816E12C86B57CBDB8CF26D88B6755090827FE0. Smoke scripts updated by 56350ba and 027f90e (test-only fixes, no recompile). All four stdout logs contain every planned PASS marker and terminate normally. All candidate flags on (direct mask, parallel mask init, compact Undo, HR automask/edit); RC1/RC2/RC5/RC10 off.

- Mask Extract: 98 vertices/96 quads; Undo/Redo and save/reopen PASS.
- Face Set Extract: 25 vertices/16 quads; Undo/Redo and save/reopen PASS.
- Pending visibility: Create Visible ID3, attribute-only visibility flush at level2/top2, reshape=0, extract 25 vertices/16 quads, one Undo removes the extract, Redo restores it. PASS without manual Sculpt Mode exit.
- Face Set edit: Masked Create, Grow/Shrink, Init Materials, Init Sharp Edges, Expand/Smooth all PASS. Grow and one-step Expand give identical extracted signatures (16 quads), two-step Expand 28 quads, 180-degree angle limit matches unrestricted two-step Expand, 20-degree limit 16 quads, Smooth Boundary 12 quads. Base coordinates unchanged in tested expansion/smoothing cases. Fixture L2: 6 base faces, 24 grids, 216 samples, one PBVH leaf. Do not extrapolate performance to L7.
- Cold-start log: first Mask Flood Fill creates grid mask storage (allocation 0.581ms, initialization from base 0.002ms, reevaluation 23.212ms, total ensure 24.589ms). Reevaluation dominates this single L2 profiled sample (~94.4%); confirms the next target, not a native L7 timing or direct brush stroke comparison.
- Previous background crash at sculpt_undo.cc:4297 was null Undo stack during Mask Flood Fill, corrected by explicit per-fixture initialization; native defensive handling still open. Earlier pending visibility Undo failure resolved with UI-equivalent Python operator undo registration.
- Native smoke gate PASS. Still required: viewport flyout and actual gestures, artist L7 comparison of first and warm Mask strokes, Hide/Show, compact Face Set Undo/Redo across mixed/uniform grids (not independently asserted by these smoke cases), HR automasking protection, layer preservation, lower levels, PP11A-F. No stable default change or 5.4 port.


### V17 FIX02 — artistic L7 feedback

User reports slow first Mask stroke, Face Set gestures selecting the opposite surface, and continuing "Commit pending geometry" problems.
- b9743db/f631dc9/4579c26/71e78b4: Box, Lasso, Polyline Face Set default Front Faces Only ON; Line Face Set defaults OFF per user correction. Explicit toggle preserved; Mask defaults unchanged. Old workspace tool properties may retain overrides. Normal-facing is not true occlusion/depth testing; overlapping front-facing sheets remain a separate problem.
- a186e2c: exact-top-level legacy visibility-only Commit/Undo reuses existing attribute-only publication; no coordinate commit claimed. Real pending coordinate edits with sculpt layers must still use the validated geometry commit path. Need exact operator/error and commit-route diagnostics for remaining geometry rejection; do not remove protective guards.
- d11e102/11b07c8: experimental in-place zero Mask CCG initialization, only clean exact-level local single-user single-Multires layout, no nonzero/base signed-zero mask, no shape keys/displacement/shrinkwrap/active stroke/pending CCG edits. Retains persistent native mask allocation; initializes live CCG array and refreshes mask draw data without whole geometry evaluation or global change journal. Otherwise native reevaluation. Opt-in -InPlaceMaskInit, off by default; -LegacyMask disables candidate. Must compile and test first-touch storage creation, subsequent reevaluation, Undo/Redo/save/reopen and L7 parity. No native performance claim yet.
- Existing V17 native binary f4b421b does not include FIX02. Group fixes for next build; do not overwrite validated V17. No 5.4 port.

- FIX02 UI picker (325d23b/1689ba7/da3bcbf/54c0409): new modal native Pick HR Face Set in Mask and Face Sets menus, starts in VIEW_3D window region, waits for click on visible HR surface, Esc/right click cancels, miss does not reuse stale cursor ID. Reads native categorical master and sets existing scene facesets_rc2_id; no mask/geometry change and no Sculpt Undo entry. Same selected ID used by Mask Replace/Add/Remove/Others and existing HR extract/edit/visibility operators. Manual ID remains editable; scene-scoped ID is not a permanent object-specific selection. No highlight overlay yet. Validate picker activation from both menus, click/miss/cancel, hidden/overlapping regions, group changes and object switching, F3 invocation and no accidental dab; full native build and viewport test pending. Do not equate front-facing gesture test with depth occlusion.


### V18 — Unified Mask and Face Set engine (2026-11-30)

Artist V17 FIX02 feedback: first Mask initialization and Mask operators remain slow on original L7; Face Set edit operators are click-only; picker requires an extra click; Smooth Boundary often has little visible effect; HR overlay shows triangular categories; L0 whole-face selection is difficult. Preserve previous installation and original fixture. Do not overwrite or migrate artist master data in place.

- V18A b848eea: publish four native API compile fixes previously applied locally (optional hit check, RNA_Scene pointer); remove redundant WM cursor placement preflight from modal picker; MASK_INIT_GUARD reports outer and inner rejection predicates without relaxing existing safety gates. Native compile and one-click viewport confirmation pending. Next isolate first-mask rebuild, attribute-only Undo/draw invalidation and pending coordinate commits with Sculpt Layers. Do not treat flag enablement as proof of in-place initialization.
- V18B: one logical categorical face-domain engine for L0 through retained Multires top level, with base polygon and CCG quad adapters; a single category per rendered quad, identical display/pick/edit/extract/visibility/automask semantics. Define mixed coarse faces and explicit overwrite semantics; preserve fine IDs on read-only level switches. Versioned migration from legacy sample master, non-destructive rollback, seam and mixed-level tests. Avoid forcing global flat vertex duplication merely to correct overlay; investigate separate compact per-primitive categorical attribute. Swept selection via real face footprint overlap, robust tiny/thin faces and visibility/depth occlusion; preserve Line through-selection default.
- V18C: persistent modal boundary context, immediate pick and optional hover preview, auto-pick at drag start, signed Grow/Shrink steps, reversible Expand/angle-limited expansion, continuous Smooth Boundary with meaningful tie/corner handling, local boundary brushes. Immutable source or reversible delta staging, one Undo per drag, Esc restores exact source; sparse frontier and dirty nodes, no full operator re-execution per mouse event. Preserve hidden data and geometry.
- V18D: profile cold/warm Mask and global/gesture/filter operators separately. Avoid needless CCG reevaluation; prototype implicit uniform zero/one and lazy materialization only after auditing all mask consumers. Direct writes, node classification, sparse changed-node Undo, local stencils, attribute-only GPU updates. Keep fallback for unsupported layouts; validate persistence and signed-zero/float semantics.
- V18E: native tests L0/L1/L2/intermediate/L7, quad overlay/pick equality, seams, mixed-level round trips, Undo/Redo, cancel, save/reopen, hidden and layer protection, unchanged coordinates/colors/other attribute domains, original L7 timings and memory. Performance targets (not measurements): cold Mask <100 ms where eligible, interactive local preview 16–33 ms where feasible. Report p50/p95, CPU and GPU separately; no global redraw of positions/normals for attribute-only edits without a demonstrated dependency. Reference CI alone is not a native build.
- Retain PP11A-F, shared Microgeometry, LOD and NanoMesh roadmap; no 5.4 port until validated 5.2.3 checkpoint. Only initial V18A code is implemented at this point; all later stages are planned.

- V18B1 d396667: add checked CCG quad footprints and legacy representative mapping, reference tests for 36 level pairs L1–L8 (address arithmetic only, no L8 runtime enablement). Opt-in `-QuadPreview` uses one legacy sample color per fine quad on existing flat nodes at exact retained level, with no layout or persistent master change. Smooth-shaded nodes, coarse navigation, L0 adapter, seam ownership, mixed-level IDs and agreement with pick/extract/mask are not solved. Log `NO_CATEGORY_CHANGE` for no-op V17 boundary edits. Reference CI run 46383999681; native build and visual tests pending. Keep preview disabled by default; do not confuse this read-only experiment with authoritative face-domain migration.

- V18B2 reference: repair both sparse-checkout blocks in PP01 CI (V18B1 runs 46383999681 and 46384072970 failed because the new BKE header was not checked out). Add explicit Uniform/Mixed/Invalid quad-region summaries, read-only L0 polygon adapter merging all retained corner grids, and tests for mixed regions, malformed layouts, n-gons and unchanged fine IDs. This is a standalone quad-domain reference contract; the native V17 point master is not migrated or reinterpreted, and native L0 picking/editing still needs integration. No runtime L8 enablement.

- V18B3 reference: staged quad-region assignment and full L0 polygon corner-grid assignment with explicit overwrite semantics, per-cell hidden protection, outside-footprint preservation, uniform recompression, budget refusal before live changes and descriptor exchange for Undo/Redo. Reference tests cover mixed data, untouched grids, hidden cells, no-op, duplicate request and invalid/budget refusal. Reference accepts one request per grid; native batching, revision checks, seam ownership, swept intersection and migration from V17 point master remain open. No native operator wiring or saved-file schema change in this commit.

- V18B4 reference: constant-time cardinal quad adjacency using four reciprocal seam descriptors per grid, no per-cell adjacency graph. Same-face seam convention verified against subdiv_ccg.cc (previous grid y=0 to next grid x=0, same parameter). Cross-face seam pairing supports reversed orientation, tests cover all edge pairs and levels L1–L8, open boundaries, conflicting joins, polygons and n-gons. Native adapter must build topology-derived seam links from CCG adjacent_edges, reject nonmanifold edges before pairing, validate topology generation, and publish graph only when complete. Native boundary operators, mixed-level runtime, and L0 polygon adjacency still not wired. V18B3 CI 46386410657 passed.

- V18B5 reference: audit draw_face_sets.cc confirms mesh/L0 evaluates face centers (calc_faces) while HR CCG uses point factors (calc_grids). Introduce constant-radius screen-space capsule overlap against projected, clipped tessellation, using triangle coverage only to select one logical quad; edge/corner proximity, interior hits without vertex coverage, long between-dab crossings, thin/degenerate projections, invalid inputs and segment subdivision tests. Native PBVH broad phase, perspective clipping, depth occlusion, masks/front-face/falloff, variable radius and stroke context remain required. Not a native brush fix; no V17 data changes. V18B4 CI 46387011395 passed.

- V18B6a native opt-in `-L0Footprint`: spherical L0 dab uses minimum of existing center distance and nearest tessellated polygon surface distance; tessellation obtained before worker dispatch. Original hide/mask/clip/front-face/texture/falloff/automask/Undo code retained. Guard existing HR master unless RC1 master is valid and enabled; standard launcher RC1 off, so retained-master L0 deliberately falls back until unified master writes are integrated. Current PBVH gather remains dab-local, tube falloff unchanged, no screen-space capsule, no depth occlusion, no native HR quad write or L0 migration. V18B5 CI 46391410656 passed. Native compile and small-fixture UI validation required, not exercised by reference CI.

- V18B6b native opt-in `-L0Master`: reuse existing sparse FaceSets L0 Undo snapshot and synchronize base polygon assignments with all retained point-master corner grids on exact-top single local Multires layouts with existing base attribute/master; new ID allocated across base and master. Skip entire coarse polygon if any retained mask sample is nonzero/invalid or hidden bitmap bit set; invert/ID reuse refused until mixed-region picking is coherent. Combine with `-L0Footprint` to test sphere selection on eligible retained masters. No new DNA schema or automatic migration, no cross-level native quad master or native continuous drag yet. Reference CI does not compile native Blender; native parity, save/reopen, Undo/Redo and L0→L7 checks required. Unsupported layouts and missing master do not gain new bridge semantics.

- V18B6c native opt-in `-FaceSetSweep`: shared eligibility for PBVH conservative capsule broad phase and HR sample point-to-segment narrow phase. Uses previous/current symmetry locations and current radius, bounded to nonzero segments <=4 radii; spherical Dots/Space HR Grids only, excludes first dab, alternate smooth/mask, gravity, cloth, custom/radial/tiled passes. Preserves native factors/Undo and existing V17 sample master. Standalone math tests exercise 1377 point bounds and reversal cases. No depth occlusion, continuous variable-radius model, L0 swept face intersection or authoritative quad writing; short bridges across separate surfaces remain possible. Native build/UI/HR protection validation required. V18B6b CI 46394020052 passed.

### V18 cumulative audit checkpoint (2026-11-30)

- V18B6c reference CI 46395058184 succeeded. V18A/B1–B6c reference checks green on cumulative HEAD; earlier B1 sparse-checkout failure resolved. Full native compile still unverified.
- Audit found normal V17/V18 launcher disables V05, leaving ID-only HR stroke flush on Position. Separate opt-in `-FaceSetIDFlush` uses existing FaceSet update route for HR Grids only, tracks all steps and rejects downgrade on cancel, alternate modes, gravity or cloth. Still allows existing depsgraph geometry tag when viewport does not use PBVH. Audit also fixes concave L0 center false hit by using finite nearest tessellated surface distance (fallback only if invalid), and short circuits sweep predicate for unrelated brushes.
- Remaining correctness gates: V18B1 preview is read-only, flat nodes/exact retained level only, no Pick/Extract/Mask parity; B2–B5 reference code not the native storage; B6b coarse assignment uses point master, whole polygon skip for HR masks/hidden, no invert, limited modifier layout, sparse Undo payload not yet bounded; B6c constant current radius bounded segment still can bridge separate surfaces, lacks depth occlusion and actual quad coverage. No unconditional activation or destructive migration.
- Native checkpoint before V18C: build full Windows Release from cumulative branch, run existing NativeSmoke and DenseSmoke separately against previous installation with all new flags OFF first; then isolate `-InPlaceMaskInit`, `-QuadPreview`, `-L0Footprint -L0Master`, `-FaceSetSweep`, `-FaceSetIDFlush` on disposable fixtures. Record MASK_INIT_GUARD, FACESETS_L0_MASTER_V18, FACESETS_L0_FOOTPRINT_V18, FACESETS_ID_FLUSH_V18, FACESETS_EDIT_V17 and attribute upload timing. Verify L0/L2/L7 selection and undo/redo/save/reopen, hidden/masked areas, geometry/color/layer hashes, smooth/alternate modes and front/back surface. Do not call reference CI a native pass. After baseline, prioritize native quad ID adapter, budgeted Undo, continuous boundary transaction and Mask/Commit diagnostics; no 5.4 port yet.

### V18FIX01 / local dirty paths

- Global native FaceSet Undo snapshot preflight before base/HR exchange: validate base face indices and array lengths, PBVH type, live/saved grid layout and indices. Invalid descriptors refuse exchange before writes; this is not a guarantee of transaction rollback on allocator failure or arbitrary topology identity changes. Tag nodes containing restored grids instead of all leaves (conservative per snapshot, not per changed cell).
- Opt-in `-FaceSetSafeWrites`: when painting below retained level, refuse unavailable/stale persistent mask/visibility layout; conservatively skip a whole protected retained grid, not just projected live samples. Keep top-level factor behavior. Tag only HR nodes where faceset_paint_grid reports changes. Allocate HR stroke IDs above both base and master with checked base maximum. L0 bridge uses checked base maximum and refuses unsupported modifier stacks rather than silent coarse fallback. General base/BMesh allocator and other operators still need audit.
- Quad reference staging now checks duplicate grid requests by sorting instead of quadratic scan; existing reference tests cover duplicate rejection, no-op, hidden cells and unchanged outside selection. No native compile/test yet. Pending: native regression for malformed Undo and lower-level protected islands; exact per-cell protection, all other operator paths, L0 snapshot cap, depth occlusion and shared quad domain.

### V18FIX02 / pre-build hardening

- Checked base and BMesh ID allocators refuse INT_MAX without signed overflow; Create cancels before opening Undo on exhausted IDs; HR Create/Initialize/gesture include base maximum. Existing caller audit outside sculpt_face_set.cc remains needed. L0 sparse master snapshot preflights 512 MiB copied ID payload before prepare/extend allocations; an over-budget later dab is refused while previous stroke edits remain undoable. Descriptor/temp/whole-master memory is not covered by this cap. Lower-level protected write refusal now precedes Undo capture; avoid persistent protection scan for unselected grids. No change to mask/geometry commit or quad storage until native baseline. Compile and NativeSmoke/DenseSmoke required.
