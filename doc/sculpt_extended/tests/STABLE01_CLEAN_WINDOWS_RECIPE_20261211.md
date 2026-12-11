# STABLE01 CLEAN — Windows reproducible build recipe (2026-12-11)

## Status and immutable inputs

User reports full compilation in progress after the last configure command. Actual final configure/build/campaign logs have not yet been received. Do not mark INSTALL, XPERF, live Sculpt, render or release as passed. The active local source stays at 2f78a3e3c8362c7140504496236d573cbda3e9f2 (CLEAN04-FIX03). This documentation-only checkpoint must not change the active checkout or build. Stable branch unchanged.

- Windows 11 / VS2022 BuildTools x64, MSVC 19.44.35230.0, Windows SDK 10.0.26100.0.
- Source: C:\BlenderDev\blender-clean-20261211_155956; parent checkout used for LFS recovery: C:\BlenderDev\blender-t15-20261202_215757.
- CMake: C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe (add parent directory to PATH for configure).
- LIBDIR: C:\BlenderDev\blender\lib\windows_x64. Required source gitlink 60d6e96b917568278d400a4024c98da0fb777338; actual library checkout has broken .git reference, revision NOT verified. Do not modify the shared library during the active build. Diagnostic candidate only until dependency provenance verified.
- Python: use the same NumPy-enabled interpreter used for successful standalone qualification (session variable Python); original Blender bundled interpreter candidate C:\BlenderDev\blender\lib\windows_x64\python\313\bin\python.exe.
- Warp 1.19.0: C:\BlenderDev\third_party\warp-1.19.0; requires warp/native/warp.h, warp/bin/warp.lib and warp/bin/warp.dll.
- Historical Smooth PTX: C:\BlenderDev\STABLE01_SMOOTH_FEATURE_20261211_011219_471\gpu_20261211_093023\install\5.2\datafiles\sculpt_warp\blender_smooth_a3.sm75.ptx. Record actual SHA256 and compare with qualified evidence, not merely a hash of whatever file is present. Hash not supplied in conversation.
- CUDA Toolkit 12.8 at C:\Program Files\NVIDIA GPU Computing Toolkit\CUDA\v12.8; HIP ROCm 7.2 at C:\Program Files\AMD\ROCm\7.2; HIPRT 02005 found under LIBDIR; SYCL 8.0.0 and LevelZero found under LIBDIR.
- OptiX 8.0.0: C:\ProgramData\NVIDIA Corporation\OptiX SDK 8.0.0; optix.h defines OPTIX_VERSION 80000. Pass OPTIX_ROOT_DIR explicitly.
- OCLOC: C:\BlenderDev\third_party\ocloc-fresh-20261211_164655\bin. Verified user receipt: zip 101411672 bytes; SHA256 dacbba2842d547b21990a98fa4cb6a52d46238d349b2075b01f5e361728fe627, exact match; ocloc.exe --help successful. Archive download URL: https://registrationcenter-download.intel.com/akdlm/IRC_NAS/c3528524-71ec-4ef5-9622-f0fc3b205951/w_ocloc_p_2025.3.7.zip . Old archive failed hash, old w_ocloc_p_2026.1.4.4 directory lacked executable. Fresh archive downloaded with curl.exe --location --fail --retry 3 --header "Cache-Control: no-cache"; never bypass hash. Keep bin and sibling directories intact; --help is not AOT compilation proof.

## Source and LFS recovery

Create a separate detached worktree from pinned SHA. The initial Git LFS checkout failed with server 404 on tests/files/alembic/T52022-inheritance.abc. Temporary GIT_LFS_SKIP_SMUDGE=1 enabled worktree creation; restore prior environment value afterwards. Do not distribute product LFS pointers. For release/asset/script and other build-required LFS files, recover matching bytes from an existing checkout or local LFS cache. Verify SHA256 against full oid in git lfs ls-files -l HEAD. Missing test fixtures remain a separate limitation; do not claim upstream regression tests using unavailable data.

After copying 359 product assets verified against their OIDs, Windows git status reported modified despite matching hashes. git diff --name-only was not a reliable selector; git add/renormalize and update-index --really-refresh did not clear it. checkout-index --stdin from PowerShell failed with "is not in the cache"; use explicit argv batches instead. Successful recovery: enumerate git status --porcelain --untracked-files=no; require each dirty entry to be an unstaged LFS file and hash to exact HEAD oid; refuse staged/non-LFS changes; retain backup; resolve LocalMediaDir from git lfs env; populate missing objects in <LocalMediaDir>/<oid[0:2]>/<oid[2:4]>/<oid> using verified bytes, verify cache object hash; unset GIT_LFS_SKIP_SMUDGE; git checkout-index -f -u -- @Batch (20 paths at a time); verify all recovered bytes again and require empty git status. No reset --hard, assume-unchanged or skip-worktree. User reported success. Do not repeat this on active checkout during build.

## Native bridge evidence

CLEAN04-FIX02 fe9461331ce0 corrected C2664 at Warp C ABI, preserving const host inputs outside a single H2D boundary. Standalone MSVC Release 11/11 CTest passed, total 1.57 s; remote CI 48809749849 success. Evidence C:\BlenderDev\CLEAN_SMOOTH_20261211_160426. Historical Python CUDA smoke was requested and user said done, but JSON/explicit output not received. No live brush certification. FIX03 changes runners/docs only since tested C++.

## Full Release launch — successful procedure to reproduce

Do not run again until current build is finished. Reuse the exact current session's verified dependency paths; for later sessions resolve/verify them before launch. Use a fresh build/install/report directory, exact pinned HEAD and no tracked modifications. Native process wrapper t12_native_process.ps1 preserves stdout/stderr separately and checks actual exit codes. A CMP0146 developer warning previously caused PowerShell 5.1 NativeCommandError; FIX03 avoids false abort. Do not suppress missing dependencies or disable backends. First configure at CLEAN_RELEASE_20261211_162447 generated VS projects but failed qualification because OptiX and ocloc missing; final Blender option summary falsely showed both ON. Check effective generated target definitions and log for disabled backends.

~~~powershell
& {
    $ErrorActionPreference = 'Stop'
    $Root = 'C:\BlenderDev'
    $Source = "$Root\blender-clean-20261211_155956"
    $Head = '2f78a3e3c8362c7140504496236d573cbda3e9f2'
    $LibDir = "$Root\blender\lib\windows_x64"
    $Optix = 'C:\ProgramData\NVIDIA Corporation\OptiX SDK 8.0.0'
    $OclocDir = "$Root\third_party\ocloc-fresh-20261211_164655\bin"
    $WarpRoot = "$Root\third_party\warp-1.19.0"
    $Ptx = "$Root\STABLE01_SMOOTH_FEATURE_20261211_011219_471\gpu_20261211_093023\install\5.2\datafiles\sculpt_warp\blender_smooth_a3.sm75.ptx"
    # $Python must be the previously qualified NumPy-enabled interpreter.
    if (!$Python -or !(Test-Path -LiteralPath $Python)) { throw 'Set verified Python path' }
    $CMakeBin = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
    $env:PATH = "$CMakeBin;$env:PATH"
    $Scripts = "$Source\doc\sculpt_extended\tests"
    $Stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
    $Build = "$Root\build-clean-$Stamp"
    $Install = "$Root\install-clean-$Stamp"
    $Report = "$Root\CLEAN_RELEASE_$Stamp"
    $PtxHash = (Get-FileHash $Ptx -Algorithm SHA256).Hash
    # Diagnostic pin only until compared with historical qualification hash.
    Set-Location $Source
    & "$Scripts\configure_stable01_clean.ps1" -ExpectedCommit $Head -BuildDirectory $Build -InstallDirectory $Install -EvidenceDirectory $Report -PythonExe $Python -WarpRoot $WarpRoot -SmoothPtx $Ptx -SmoothPtxSha256 $PtxHash -SdkArgs @("-DLIBDIR=$LibDir","-DOPTIX_ROOT_DIR=$Optix","-DOCLOC_INSTALL_DIR=$OclocDir")
    Get-Content "$Report\configure-check.json"
    $Disabled = @(Select-String -Path "$Report\configure.log","$Report\configure.stderr.log" -Pattern 'disabling WITH_CYCLES|skipping spir64_gen')
    if ($Disabled.Count) { $Disabled; throw 'Backend Cycles incompleto' }
    & "$Scripts\run_stable01_xperf_combined.ps1" -ExpectedCommit $Head -BuildDirectory $Build -Root $Root -PythonExe $Python -CleanRelease
}
~~~

Last actually issued launch used stdout-only warning scan; both streams are recommended in this recipe. The campaign runner selects a separate new installation path and records it in the reports. Do not assume configure InstallDirectory is final install location.

## Qualification gates and handoff

Preserve generated configure logs/check JSON, full native build and stderr logs, installed binary SHA256, Warp DLL/PTX hashes, Cycles device JSON and hashed kernel inventory, full STABLE01_XPERF archive. Native compile is in progress per user, not independently verified. Validate actual build hash, LIBDIR gitlink/provenance, historical PTX pin, actual oneAPI AOT and CUDA/HIP artifacts, native CPU/CUDA/OptiX renders on RTX 3080, HIP/HIPRT/oneAPI runtime on suitable hardware, live Classic/A3 sculpt and multires/layer authority, persistence raw-bit residuals and cumulative XPERF performance. Promote only qualified optimizations; no silent feature disablement and no release admission based on configure alone.

## CLEAN04-FIX04 — oneAPI host linker environment

Inspected STABLE01_XPERF_20261211_165411_271.zip: CONFIGURE_PASS, zero missing options/target definitions; build tree C:\BlenderDev\build-clean-20261211_165345, source 2f78a3e3c8362c7140504496236d573cbda3e9f2. OptiX PTX, HIP and HIPRT architecture binaries and compression reached generation. oneAPI AOT custom build failed: Clang Wmsvc-not-found, program not executable, linker exit 1 / MSB8066. Also emitted Wsycl-target for expected spir64_gen vs spir64; not yet resolved or qualified. No INSTALL or XPERF tests. Root cause candidate: upstream Windows oneAPI command replaces PATH with OCLOC/SYCL only. Preserve inherited developer PATH, prepend SYCL/OCLOC with cmake -E env --modify (>=3.25), older supported CMake fallback uses escaped configure-time PATH. No GPU backend or architecture changes. Initialize VsDevCmd x64 in parent environment before CMake reconfigure/build; check link.exe/cl.exe and LIB/INCLUDE. Reuse build tree, use fresh campaign/install directory; do not clean successful kernels. Native validation pending. LIBDIR provenance remains unverified.
