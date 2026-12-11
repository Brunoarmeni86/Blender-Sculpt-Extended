# STABLE01 — Smooth Very Strong recovery S01

Historical recovery commit 50ee9fa6e36cc397b26ba60ebdde0aaf79e50531. Exact Warp kernel and D13 policy/test blobs recovered here. Manifest pins original native adapter and backend; their full sources remain accessible in the historical commit. Earlier hashes 8a258bc139e, ef1c762f223 and 74327e6000a did not resolve in the remote. Classic (mode 0, one ring, 4–24 passes) and Original A3 (mode 4, two rings, 3–12 passes) remain separate. No Multiscale replacement. Historical kernel law, not proof of byte-identical pre-D13 binaries.

The current STABLE01 physics_core differs from D13 and the dedicated Warp backend is absent. Do not copy the full old Smooth or overwrite the current physics core. This standalone target isolates the pinned pass policy and actual historical kernel. It is not linked into Blender yet.

## Build and smoke (separate checkout)
```powershell
cmake -S experimental/stable01_smooth_recovery -B C:/BlenderDev/build-stable01-smooth-recovery -G "Visual Studio 17 2022" -A x64
cmake --build C:/BlenderDev/build-stable01-smooth-recovery --config Release
ctest --test-dir C:/BlenderDev/build-stable01-smooth-recovery -C Release --output-on-failure
$env:PYTHONPATH = "C:\BlenderDev\third_party\warp-1.19.0"
python experimental/stable01_smooth_recovery/run_cuda_smoke.py --plan-exe C:/BlenderDev/build-stable01-smooth-recovery/Release/smooth_plan.exe --out C:/BlenderDev/STABLE01_SMOOTH_CUDA.json
```

The Python smoke uses CUDA only and the pinned C++ plan executable. It checks full read-only collar bytes, positive peak relaxation, finite output, exact repeated output, separate kernel modes, and distinct Classic/A3 results on a fixed grid. Nominal edge scale is 1; input factor 0.5*1.75 matches the historical host scaling. This is a kernel qualification, not a native Blender stroke or historical binary parity benchmark. JIT overhead may be present. No CUDA execution claimed in CI.

## Next
Restore a narrow native Mesh-only adapter using the historical compact resident CSR, buffer and dispatch contract (rather than importing the unrelated XPBD engine wholesale). Current StrokeCache lacks the old physical_solver_session. Validate all outputs before native writes, retain standard clip/lock/Undo/PBVH, and explicitly distinguish fallback from GPU success. Multires, Shape Keys, deform modifiers and other unsupported historical scopes remain separate. Do not disturb ongoing regional qualification. Clean release remains gated on actual native Blender integration and tests.

## S02 — optional native Blender adapter

Source ab73455db7f9b249a50ed3b19dede2301c8a8e7b implements the isolated A3-only C++ bridge and explicit ordinary Mesh dispatch. Unlike D13 it does not depend on the Jacobi module or the historical physics_core. Compile full Blender with -DWITH_STABLE01_SMOOTH_WARP=ON -DSCULPT_WARP_ROOT=C:/BlenderDev/third_party/warp-1.19.0. The regular build is unaffected when OFF. Set validated A3 PTX absolute path in BLENDER_SCULPT_WARP_SMOOTH_PTX, BLENDER_SCULPT_GPU_SMOOTH_A1=1, BLENDER_SCULPT_GPU_SMOOTH_MODE=strong, BLENDER_SCULPT_D13_SMOOTH_RECOVERY=classic (or original) and BLENDER_SCULPT_SMOOTH_DIAG=1 before launching the executable. This selects the experimental route for ordinary Smooth in that process, not a separately installed brush asset yet. Unset those flags for ordinary native Smooth.

S02 starts from current Blender positions and factors per dab, uploads the full CSR and coordinate array, executes the pinned A3 kernels, returns compact absolute positions. Native clip/lock and PositionDeformData write only active nonzero finite translations after all staging; PBVH tag and bounds follow the standard dispatcher. Reject hidden topology, layer/L0/Multires, deform modifiers, Shape Keys, Preserve Shape, radial/tile passes, invalid input and oversized worksets. Fallback before writes, explicit diagnostic if enabled. No native GPU persistence/Undo validation yet. Edge scale is recomputed per dab instead of held from the historical stroke start; not historical binary parity. No residency performance claim. The first adapter is correctness-oriented, and global environment dispatch is not the final brush UX.

Build the C++ bridge smoke independently using -DSTABLE01_SMOOTH_NATIVE_BRIDGE=ON -DSCULPT_WARP_ROOT=<pinned SDK> -DSCULPT_WARP_SMOOTH_PTX=<validated A3 PTX>. CTest executes both policies in fresh processes, tests finite peak relaxation, repeatability and invalid duplicate active IDs. The Python kernel smoke is still separate. CI only compiles the historical plan and static wiring; CUDA-enabled MSVC compilation and actual Sculpt strokes remain pending. Do not claim the feature is delivered until those tests pass. Next: stroke-local CSR/position residency with exact native post-clip synchronization, separate brush selection, dense mesh and protected/Undo validation.

## S03A — exact CSR reuse and bounded device allocation residency

The isolated CUDA bridge now retains one serialized process-local scratch cache within the original 512 MiB device budget. Exact host CSR equality gates reuse; different connectivity with the same counts forces uploads. Coordinate, active ID, weight and normal arrays still upload from Blender on every solve; no GPU coordinate authority or post-clip assumption. The historical two-stage compact laplacian/scatter dispatch is unchanged. Capacity for active buffers is a high-water mark for the current mesh dimensions. A dimension change releases and recreates scratch; a failed context join permanently disables this cache for the process rather than reusing possibly in-flight data. Like the existing Runtime, the cache is process-lived; it is not released at stroke end. No writes to Blender are introduced by this change.

Diagnostic success records include csr_hit, allocations, h2d_bytes, d2h_bytes, reserved_bytes. Native smoke adds changed coordinate and changed same-size CSR round trips for each policy. This is S03A only: still builds and validates host CSR per dab, does not transfer regional coordinates, and does not provide Multires or separate brush assets. Native Windows/MSVC/CUDA execution and actual Sculpt/Undo/Mask/clip qualification are required before promotion. Measure actual end-to-end benefit rather than assuming it.
