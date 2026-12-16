# FULLTEST01 — cumulative experimental qualification (2026-12-16)

Branch: `experiment/fulltest01-cumulative`. Code baseline: `9cb538916151f50f1bc98ca985ce2c40664fb042`. Runner: `doc/sculpt_extended/tests/run_fulltest01.py`.

## Branch reconciliation
Compared against integration/full-bse-convergence at c01c89a05e89f1b3d3b3c726ba72df0d23c9af42:
- audit baseline already contains fix/sym01-native-allocator-ownership and fix/sub-corr01-bc-preflight by ancestry.
- audit/valid03-subdivide-performance differs from baseline by six donor-only documentation files, not missing code in that direction.
- experiment/sep14-final-qualification diverges (10 ahead / 24 behind relative to integration); experiment/xperf-s300-extreme (33 / 865); experiment/core-perf-ang03 (275 / 2408). Do not merge these branches wholesale. Donor-port admission remains open.
- No production guards removed; no functional C++ change in FULLTEST01.

## Native campaign
P00 baseline, P01 compact V01–V05, P02 V08–V10 (without V07), P03 adds V07, P04 adds automatic CCG and limit cache selectors, P05 scratch alternative, P06 dense tangent alternative. All only subprocess environment switches. V10 support scratch cannot execute with both original XYZ and detail cache enabled; direct tangent cannot execute while the regional route is active. Each lane still has native eligibility and fallback. Requesting a selector does not establish that it was exercised. No fault injection in the profile matrix; existing corrected fixture runner owns its isolated diagnostics.

Default 7 profiles x 3 repeats = 21 independent background processes, rotated order; ordinary layered L1–L5 synthetic cube with asymmetric cage, 2 empty layers and mask fill, or a copied ordinary artist file and named single-Multires Object-mode mesh. L2–L7 target available. Coordinates are hashed as exact float array; checks cover layer identity within a process, geometry and layer metadata after save/reopen, and profile parity of the sampled state. No exact grid mask, hidden, color, Face Sets, populated layer or per-path reachability certificate in the synthetic lane. Artist mode replaces (does not add to) the synthetic lane and can be run separately.

Then existing SYMFINAL02: 214 ordinary stages, 24 corrected fixture phases, 36 GUI history cases, Object/Render/Bake consumers conditional on successful persisted fixture and independent qualification. GUI cases need native desktop. Corrected fixtures are bounded diagnostics, not interactive production certification. Optional LOW03 source/transfer refusal on a copied compatible fixture (SeparateSource). Native runner exit codes/receipts are preserved; any failed or incomplete lane remains non-PASS.

## Windows invocation
Fetch and checkout this branch without changing current working tree; verify clean tracked state and compile a fresh pinned Blender 5.2.3 installation with the existing Windows VS2022 dependency/toolchain setup. Do not reuse a binary from another revision. Use ordinary Python 3.10+ and a new output directory outside the source tree.

```powershell
$src = 'C:\BlenderDev\fulltest01-src'
$exe = 'C:\BlenderDev\install-fulltest01\blender.exe'
$sha = (git -C $src rev-parse HEAD).Trim()
$binsha = (Get-FileHash $exe -Algorithm SHA256).Hash.ToLowerInvariant()
$out = 'C:\BlenderDev\FULLTEST01_' + (Get-Date -Format yyyyMMdd_HHmmss)
python "$src\doc\sculpt_extended\tests\run_fulltest01.py" --blender $exe --source $src --commit $sha --sha256 $binsha --out $out --level 5 --repeats 3
```

For a separate artist-file run, choose a new output directory and append `--artist-fixture <path> --artist-object <exact name>`; select a target level strictly above the existing top level and sustainable on available RAM. Relative external asset paths may not resolve in the detached copy. Leave the original unchanged. Use `--low-fixture <path>` only for the existing LOW03 corrected fixture contract.

## Verification to date
- Python compilation and CLI help: PASS.
- Matrix gate tests: exact matching states PASS; missing repeat, failed lane, mismatching state rejected.
- Wrong native binary rejection: actual system stock Blender 4.3.2 returned exit 19 with native build hash mismatch and produced no receipt. This is a preflight test, not BSE native validation.
- Windows BSE build and actual campaign: NOT RUN.
- Driver currently records process elapsed time; existing SYMFINAL02 records some working-set telemetry. No VRAM measurement or performance claim. Full profile reachability, actual populated multilayer, Separate integration, large artist scene, Polypaint, Animation, Draw Transport, interactive performance, and divergent XPERF/CORE PERF donors remain explicit coverage gaps. A scoped diagnostic PASS is never a full application qualification.
