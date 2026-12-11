# BSE accelerator architecture — G01
Base regional XPERF: 1051f2ed7576cc6787436714b6c19d5bfa19c2e5 (ancestor of Smooth S05/S06 3bfb6c0c3f3e208e6813850d206fdf11b84e4cdf).
Do not merge into stable/stable01-next until native qualification. Existing Warp CUDA is historical reference, not a portable runtime.

## Separation
- Geometry authority: original Mesh/layer master, CCG evaluation and native journal; never owned by an accelerator.
- Compute contract: validated CSR or compact regional graph, explicit active IDs/weights, policy, positions, staged compact output; CPU reference, Warp CUDA, native CUDA, HIP. Backend failure returns no candidate and never authorizes a partial native write.
- Spatial query contract: CPU PBVH/BVH reference, optional OptiX on NVIDIA for rays and candidate intersections; HIP RT may later supply analogous AMD queries after separate evaluation. Not a Laplacian compute backend. No acceleration structure is a geometry authority; update/rebuild keyed by validated native topology and geometry revisions, never raw pointer alone.
- Memory: common budget accounting, scratch and residency, immutable input snapshots and synchronized publication; no duplicate dense HR surface. Backend device/context separate from Cycles and viewport; no implicit selection based on render preferences.
- Auto device: choose qualified backend at runtime based on hardware/capabilities, report actual backend and fallback. Explicit backend for tests. CPU reference must preserve requested law or report failure, not silently report native Smooth as historical parity.

## Implementation stages
G01 portable modes 0/4 law and two-stage device kernels, standalone CPU test, opt-in CUDA/HIP compile probes. No runtime dispatch changes.
G02 native CUDA allocation/launch/transfer and parity against pinned Warp, then HIP equivalent from shared kernels; actual hardware tests with numerical tolerance, mask/collar exactness, deterministic repeat and timing. Compile probes require installed toolchains and explicit architecture. Example CMake flags STABLE01_SMOOTH_CUDA_PROBE=ON, CMAKE_CUDA_ARCHITECTURES=86; HIP separate supported ROCm host and CMAKE_HIP_ARCHITECTURES=<actual gfx target>.
G03 backend selection and integration into existing native staging and journal path; preserve existing Warp until parity. Remove Warp runtime dependency only after proven replacement.
G04 OptiX query prototype for swept brushes, ray picking, visibility and collision candidates, compare native CPU PBVH; nearest-point or continuous collision requires specific algorithm and separate validation. Consider HIP RT separately. Do not mix with Smooth acceptance.
G05 native Windows CUDA and supported AMD HIP qualification; CPU-only build with no SDK; memory, Undo, save/reopen, mask and layer invariance, L3-L7, fallback and time.
Sources: https://nvidia.github.io/warp/v1.19/user_guide/compatibility.html ; https://rocm.docs.amd.com/projects/HIP/en/latest/how-to/hip_porting_guide.html ; https://developer.nvidia.com/rtx/ray-tracing/optix .
