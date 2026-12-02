# T12 Native PC campaign

Run after incremental build/install of a clean matching candidate, not on a known-good older binary. Keep known-good install and original L7 fixture unchanged. One command runs isolated suites, records failures without stopping subsequent independent cases, and writes campaign.json after every suite.

```powershell
.\doc\sculpt_extended\tests\run_t12_native_campaign.ps1 -Exe "C:\BlenderDev\install-polypaint-t12\blender.exe" -Mode Full -SkipWintab
```

Add -Benchmark for the existing controlled T11 CCG A/B (5 repetitions each). Quick runs native smoke plus dense baseline. The example install path is illustrative; supply actual installed exe. No automatic checkout/build, deletion, or upload. Exact source/binary hash required.

Full includes native extract/edit/topology smoke, dense baseline, L0/Quad bridge, repeated stroke, protection/all-level roundtrip, retained protection, cell-pick, mixed five-channel history (including Mask writer trace and synthetic preflight refusal), isolated Quad shadow oracle and CCG memory diagnostics. Reuses existing strict marker assertions, one process at a time. Results appear in C:\BlenderDev\T12_Native_Campaign_*; share campaign.json and failing suite logs first, not massive blend files. T11 benchmark is optional and slower; no GPU completion guarantee. Windows PowerShell parse check in CI is not runtime verification.

Still missing authoritative native T12 mutation-ledger integration beyond the scope-local Mask pilot, actual nonfinite native source injection and post-acquisition/allocation failure tests (source preflight is reference-tested and synthetic boundary fault is now required in the native campaign), exhaustive external writers and all-layer/color master lifecycle, standard Blender file matrix, manual visual/viewport tests, real GPU residency/transfer metrics. No claim that every desired group is implemented. Do not weaken existing strict gates. Preserve full logs locally for diagnosis.


## Incremental build + campaign

Use the existing configured VS2022 build directory belonging to this exact checkout; inspect CMakeCache.txt if uncertain. No dependency reinstallation or fresh GPU SDK configuration. Keep the prior installed binary and fixture unchanged. The new install directory must not exist; the example build directory is illustrative.

```powershell
.\doc\sculpt_extended\tests\build_and_run_t12_candidate.ps1 `
  -BuildDirectory "C:\BlenderDev\build-polypaint-t09" `
  -InstallDirectory "C:\BlenderDev\install-polypaint-t12" `
  -Mode Full -SkipWintab
```

Use -BuildOnly to stop after installation and startup hash verification, or -Benchmark to add T11 A/B. Build logs under T12_Build_*; native reports under T12_Native_Campaign_*. If configure or compilation fails send build.json and configure.log/build.log. If tests fail send campaign.json and logs for failing cases. Do not retry into a partially created install directory; select a fresh path. CI parser check is not execution on the workstation.

### Native process logging on Windows PowerShell 5.1
CMake and Blender startup run with separate stdout/stderr files and actual exit-code checks. A warning on stderr alone is not a failure. The runner prints log paths before each process; inspect `configure.log`, `configure.stderr.log`, `build.log`, `build.stderr.log`, and startup logs. Use a second PowerShell window with Get-Content -Wait to follow the build log if desired. Prior failed attempts may leave a partially created install directory; use a fresh path, never delete an existing installation automatically.

### Native build retry
The first cumulative build failed in sculpt_face_set.cc at the Cell Pick call to subdiv::grid_size_from_level (MSVC C2039/C3861). Add the explicit BKE_subdiv.hh include. Configuration and bf_blenkernel completed. Preserve the existing build tree. Configure and build now mirror redirected native streams to the terminal by default while retaining original logs and actual process exit codes. CI tests both quiet and live native process execution. The live display follows available log data (child buffering may delay lines); no full native compilation is claimed.

### Native campaign report fix (2026-12-02)
The feaf6f568f1f native build and installed startup succeeded. Windows PowerShell 5.1 marshals a null backup path in File.Replace as an invalid path; use an explicit same-directory backup. CI exercises the actual Save-Manifest function for initial publication and repeated replacement, checking both current and previous reports. This changes only the test runner and documentation/CI; the installed native binary need not be rebuilt when the matching source checkout is retained and a corrected runner is invoked as an untracked sibling. Never bypass source/binary hash validation.

### Targeted retry of failing suites
Both entrypoints accept -Suite as an optional array of exact suite names or two-digit prefixes, e.g. -Mode Full -Suite 05,06,08,09 (quote the prefixes: '05','06','08','09'). The runner validates selections, refuses duplicates/unavailable suites, preserves canonical order, and records the explicit selection and subset flag. Source HEAD/clean state and binary/fixture hashes are checked before and after each suite. A subset pass is not a full campaign pass. After targeted validation run all ten suites on the same installed binary without -Suite. CI exercises the actual selection function; no native retry claimed.
