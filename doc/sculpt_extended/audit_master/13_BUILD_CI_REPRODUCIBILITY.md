# 13 — Build and CI reproducibility
Existing references: WINDOWS_BUILD_VS2022_GPU.md and PRODUCTION01_PORT54_HANDOFF.md on experiment/perf54-memory-m04; BSE-Build-Infrastructure repository workflows. Historical VS2022/MSVC v143, CUDA 12.8.93, Ceres 2.3.0, Eigen 5.0.1, OCIO 2.5.0. Exact current dependency bundle hashes and full clean 5.4 configuration remain to be verified.
## Existing entry point
tools/sculpt_extended/build_windows_vs2022_gpu.ps1 -BuildDirectory <new-build> -InstallDirectory <new-install> (historical documented entry point; verify existence and arguments at selected pin). Git LFS pull and pointer scan, short paths, fresh output directories for release, SDK preflight, INSTALL target, headless and graphical smoke. Historical script limits compiler/MSBuild parallelism to two workers; resource-dependent, not universal optimum. Check native exit codes rather than stderr alone. Short temporary PATH for vcvars64.bat if CMD length fails. Original workstation root C:/BSE-Release supersedes historical C:/BlenderDev.
## CI portability gap
M05 cumulative uses BRUNO-BSE-01, existing C:/BSE-Release/source and build_windows_x64_release_gpu, VS2022 CMake executable and Release blender_test target. This is incremental validation, not clean clone reproducibility. HIGH AB depends on local prior campaign and installed binaries. Artifact list empty for cumulative run; logs and local report paths in 10B.
## Required independent manifest
Record OS, compiler/SDK versions, Git/LFS, dependency URLs and hashes, source/upstream SHA, CMake generator/cache/options, commands and exit codes, runner requirements, test binary and installed executable SHA256, fixture SHA256 and provenance, test filters, flags, reports and raw logs. Separate public synthetic fixtures from restricted assets. Parameterize root, runner and dependency paths; archive reports with retention and checksums. No credentials in docs. Verify fresh machine build and tests before claiming reproducible. Do not change workflows during documentation-only audit.


## 2027-01-01 — ARCHIVE01-FINAL-A17: pinned build entry point

Verified the actual script at TITAN source pin 57164299d0893e30e6023f3180c2da5081a09178:
[build_windows_vs2022_gpu.ps1](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/57164299d0893e30e6023f3180c2da5081a09178/tools/sculpt_extended/build_windows_vs2022_gpu.ps1), blob df2b130046e355c71599a8ddedb83c07e291d843.

**Critical portability gap:** the script still defaults LibraryDirectory to the obsolete C:\BlenderDev path. Never use that default. Supply an explicitly verified dependency directory under C:\BSE-Release. HIP and OptiX defaults are ROCm 7.2 and OptiX SDK 8.0.0; these are script defaults, not independently verified final build versions.

### Verified script contract
- Mandatory BuildDirectory and InstallDirectory, both nonexistent before execution; optional LibraryDirectory, HipDirectory, OptixDirectory.
- Source root derived from script location; VS2022 BuildTools CMake and MSBuild absolute paths; preflight checks tools and library/HIP/OptiX directories.
- LFS pointer scan of release and scripts using rg or Select-String. This is not a full-tree LFS census.
- Visual Studio 17 2022 generator, x64, LIBDIR and CMAKE_INSTALL_PREFIX explicitly set.
- WITH_CYCLES, WITH_CYCLES_DEVICE_CUDA, WITH_CYCLES_DEVICE_OPTIX, WITH_CYCLES_DEVICE_HIP, WITH_CYCLES_DEVICE_HIPRT, WITH_CYCLES_CUDA_BINARIES and WITH_CYCLES_HIP_BINARIES ON; HIP_ROOT_DIR, HIPRT_ROOT_DIR and OPTIX_ROOT_DIR explicitly set.
- CL_MPCount=2, MSBuild INSTALL.vcxproj /m:2 /p:Configuration=Release /p:Platform=x64 /v:minimal.
- Checks native exit codes after configure, build and headless startup; startup asserts Cycles and OpenVDB. No independent GPU device execution, GUI, baking, Undo or numerical parity gate in this script.

### Identity and clean reproduction requirements
BUILD10 tested source 86b6f5c8fc13375db8c7e46ddaa4bc770cd5e36d; historical executable SHA256 4f43482dba2a48403a34293878a9c6fba9533295b994210f56be40f205e6ad58. Later protected local install hash 14176866FD20725F8D9315D6B9CC204EA168A33397D7BBB600EA77951706FAEE is distinct; do not assume same binary. TITAN release source 57164299d0893e30e6023f3180c2da5081a09178 and distributed ZIP SHA256 772302C0E449C75FED70E92CFF9516616A558CFAA08BC9FB693A07550C41E15C are continuity intake references; release asset and full final build configuration still require independent reconciliation.

A future authorized clean build must use separate checkout and fresh output directories, materialize required LFS and dependencies, capture exact CMake cache/toolchain/SDK hashes and commands, preserve stable binaries, then run smoke and native parity gates. The verified script is an entry point, not proof of bit-identical TITAN reproduction. No build or workflow dispatched by A17.
