# 16 — Independent handover acceptance
Status: NOT RUN. Independent developer with no chat history should locate current source and restrictions, clone with dependencies, build/install, run smoke and targeted native tests, reproduce a known issue, identify relevant code and submit a small reviewed patch using only repository docs. Record elapsed time, missing permissions/assets, commands, hashes, failures and questions. Use synthetic fixtures where possible. No changes to protected BUILD10 or production assets.
Acceptance: all required instructions discoverable, source and binary identities verified, clean build and tests reproducible, ownership and fallback rules understood, known issues accurately classified, patch and rollback demonstrated, license/asset permissions recorded. A successful onboarding does not certify release correctness; T01–T08 and M05-FINAL remain independent gates. Fix documentation gaps and repeat with another developer before marking PASS.


## ARCHIVE01-FINAL-A20 — independent restoration runbook (2027-01-01)

Status: NOT EXECUTED. Read [BSE_ARCHIVE_MANIFEST.json](BSE_ARCHIVE_MANIFEST.json), [10_PROJECT_RESUME.md](10_PROJECT_RESUME.md), [13_BUILD_CI_REPRODUCIBILITY.md](13_BUILD_CI_REPRODUCIBILITY.md), and the optimization, benchmark, regression and dependency catalogs before selecting a source pin.

### R0 — access and isolation
Obtain authorized access to source, private infrastructure and any archive assets; review public/private boundaries. On Windows use a short workspace under C:\BSE-Release, separate from protected installations. Never use C:\BlenderDev. Do not copy credentials or restricted fixtures into public archives. No automatic dispatch.

### R1 — source restoration
Select BUILD10 tested source 86b6f5c8fc13375db8c7e46ddaa4bc770cd5e36d or TITAN source 57164299d0893e30e6023f3180c2da5081a09178; fetch exact commit, checkout detached in a new clone, verify git rev-parse HEAD and git status --porcelain. Run git fsck --full and inspect Git LFS pointers, materialize required assets with authorized remotes, verify SHA256 and size. For offline restoration use the verified bundle inventory and qualification receipt 51418227350; reverify each bundle hash and refs before use. A historical Git PASS does not certify LFS or a build. Missing historical OIDs must be reported, not silently discarded.

### R2 — portable release verification
Obtain the authorized TITAN v1.0 ZIP from the release URL in the manifest. Compare Get-FileHash -Algorithm SHA256 with the manifest, extract into a fresh directory, scan for unresolved LFS pointers, verify resource layout and run headless and graphical smoke when authorized. Never replace the protected BUILD10 or TITAN installation. A ZIP hash match verifies identity, not all features.

### R3 — toolchain and dependencies
Use VS2022/v143 and the source-pinned dependency manifest. Verify installed SDKs, prebuilt library bundle provenance, exact compiler/CMake versions and hashes. The source script defaults to obsolete C:\BlenderDev: override LibraryDirectory explicitly with a verified directory under C:\BSE-Release. Supply actual HIP and OptiX SDK paths. Use new BuildDirectory and InstallDirectory. Follow section 13; record exact invocation and CMakeCache. Do not infer installed versions from source recipes.

### R4 — clean build and functional acceptance
Only after explicit approval, configure/build/install from the selected pin, capture exit codes and raw logs, hash installed executable and test binary. Smoke tests alone are insufficient. Run canonical T01–T08 where applicable and selected native geometry, Undo/Redo, save/reopen, GPU and baking tests using pinned fixtures and comparators. Record flags and actual activation, memory, timings and numeric gates. No post-hoc tolerance changes. Distinguish reproducible functional build from bit-identical binary.

### R5 — resume development
Create a new branch from the selected functional pin, never from the audit-only branch. Use the optimization and regression catalogs to select an issue; retain rejected experiments and default-off restrictions. Verify current behavior before treating a historical failure as a present defect. No merge to main or promotion without approval.

### R6 — independent receipt
Record operator, machine/toolchain, source SHA, bundle and LFS verification, dependency hashes, commands, fixture hashes, test results, failures, missing assets and elapsed time. Each stage must be PASS, FAIL, PARTIAL or NOT EXECUTED. Independent acceptance remains NOT CERTIFIED until a fresh machine actually completes the required gates. This runbook is documentation only; no commands executed in A20.
