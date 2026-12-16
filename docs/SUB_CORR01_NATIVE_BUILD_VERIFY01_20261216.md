# SUB-CORR01 — Native build checkpoint and verification procedure (2026-12-16)

## Status (reported from local Windows console)

Repository: `Brunoarmeni86/Blender-Sculpt-Extended`
Branch: `fix/sub-corr01-bc-preflight`
Last known branch tip before native build: `b169dcfd0704e272e440b8adf2ccabf7f77fb3bd`.

| Stage | Status | Evidence |
| --- | --- | --- |
| BUILD01 / `bf_blenkernel` | PASS | MSBuild compiled `multires_reshape.cc`, generated `bf_blenkernel.lib`; exit code 0 |
| BUILD01 repeated | PASS | Incremental rebuild reported target up to date |
| BUILD02 / `blender` | PASS | Linked `build/bin/Release/blender.exe`; exit code 0 |
| VERIFY01 | NOT YET EXECUTED | Runner found, but PowerShell execution policy blocked its first launch |
| Compensated subdivision rebase | NOT IMPLEMENTED | Current correction path intentionally fails closed after detached snapshot preflight |

The build outputs above are user-reported, not independently collected CI artifacts. Confirm actual local checkout commit with `git rev-parse HEAD` before attributing them to a particular commit. Successful compile/link is **not** functional validation.

## Existing Windows environment

- Root: `C:\BlenderDev\SYMFINAL01_20261215_000742_801_3723132a7eff`
- Source: `<root>\source`
- Build: `<root>\build`
- Executable: `<root>\build\bin\Release\blender.exe`
- CMake for Visual Studio 2022: `C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`
- Alternative CMake found: `C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe` (4.3.1-msvc1).
- Runner found: `C:\Users\olias\Downloads\sub_corr01_checks\Run-SUBCORR01-VERIFY01.ps1`.

CMake may not be on PATH; invoke by quoted full path using PowerShell's call operator `&`. Avoid pasting PowerShell prompts, console output, or error messages back into the shell.

## Reproduce BUILD01 / BUILD02

Run these commands individually in PowerShell:

```powershell
$root = "C:\BlenderDev\SYMFINAL01_20261215_000742_801_3723132a7eff"
$cmake = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
git -C "$root\source" rev-parse HEAD
& $cmake --build "$root\build" --config Release --target bf_blenkernel --parallel 8
Write-Host "BUILD01 EXIT CODE: $LASTEXITCODE"
& $cmake --build "$root\build" --config Release --target blender --parallel 8
Write-Host "BUILD02 EXIT CODE: $LASTEXITCODE"
```

Preserve existing installations, source checkpoints and active builds. Before updating source, ensure working tree is clean, branch history allows fast-forward, and `CMakeCache.txt` points to the intended source. Do not reset or clean an active worktree.

## VERIFY01 — launch and evidence

The runner was extracted and discovered successfully, but the first attempt to invoke it using `& $runner.FullName` failed with `UnauthorizedAccess`: script execution disabled. This is **not** a failed Blender test.

Run in a separate PowerShell process without changing machine-wide policy:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "C:\Users\olias\Downloads\sub_corr01_checks\Run-SUBCORR01-VERIFY01.ps1"
```

Review the runner contents before executing if not already trusted. Record the runner exit status, Blender background output, report JSON and test logs. Confirm which tests really executed and do not equate a runner launch with PASS.

### Verification matrix

1. **V01 ordinary multires subdivision**: L1→L2 succeeds without compensation.
2. **V02 persistence**: save/reopen preserves multires topology and level.
3. **V03 compensated input**: real High/Axis/Low storage reaches guarded admission; rejection is explicit until rebase implemented.
4. **V04 ownership**: detached snapshots and layer pages do not alias live storage; inspect sparse/hidden grid cases.
5. **V05 fail-closed rollback**: compare master topology, geometry, multires payloads, layer identities, and serialized data before/after rejected subdivide.
6. **V06 undo/redo**: ensure rejection leaves no undo-visible mutation; separately test ordinary multires undo/redo.

**Coverage warning:** only V01–V02 were described as prepared in VERIFY01. V03–V06 require real compensated fixtures, independent checks and instrumentation; do not mark PASS without evidence. The test scripts are currently local to the user and are not claimed to be committed to this repository.

## Next actions

1. Execute VERIFY01; preserve logs and machine-readable report.
2. Add compensated fixture(s) and bytewise/identity comparisons for V03–V06.
3. Fix any discovered regression in small reviewed commits and rerun incremental build/link.
4. Only after validated fail-closed invariants, implement correction-aware rebase and atomic publication in a separate gated change.
