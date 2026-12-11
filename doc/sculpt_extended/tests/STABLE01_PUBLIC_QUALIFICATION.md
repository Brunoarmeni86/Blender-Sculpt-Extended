# PUBLIC01 — public distribution qualification (OPEN)

User decision: a complete general-purpose Blender distribution, not a machine-specific Sculpt build. Extend, never relax, [STABLE01_RELEASE_CONTRACT.md](STABLE01_RELEASE_CONTRACT.md). Base f2e03bf23fa6ceaa1769ddb21e083c3b71e9dc37, current local build stays on its pinned source. Separate qualification branch; do not checkout or update during active build. No runtime source/defaults changed.

## First deliverable: actual render smoke

Existing device probe is enumeration only. PUBLIC01 adds a real 96x96 EXR Cycles render with explicit CPU or one selected GPU, seed and scene fixed, 32 samples, no denoising/adaptive sampling. Fresh process per backend with --factory-startup and --debug-cycles; capture stdout/stderr, process exit, source hash, executable SHA256, output hash and nonblank/finite pixels. GPU preference excludes CPU in the selection; actual execution and HIP RT/oneAPI hardware paths must be confirmed from logs and hardware validation, not preference flags. Missing hardware/device is recorded, never counted as a pass. Multiple matching GPUs require explicit device ID. This is a small smoke, not parity, performance, HIPRT proof, stack correctness or complete render suite. No release authorization. No automatic changes to IGC stack size.

Run after the current INSTALL is complete (from a separate qualification checkout or extracted scripts, not the active source). Example PowerShell: run_stable01_public_render.ps1 -BlenderExe <installed blender.exe> -ExpectedCommit <full compiled SHA> -ExpectedBinarySha256 <recorded SHA256 from original build> -Out <new directory> -Backends CPU,CUDA,OPTIX. AMD tester: CPU,HIP,HIPRT; Intel tester: CPU,ONEAPI. Retain all results including failures. Do not mix receipts for different executable hashes as same candidate. Confirm actual GPU device through debug logs; compare with CPU image and upstream baseline in subsequent PUBLIC02. Never publish personal paths or machine serials in public artifacts without review.

## Public gates

| Gate | Required evidence | Status |
|---|---|---|
| Build and package | Full release config, actual GPU kernels, installed binary, SDK and source provenance, asset integrity | Pending; user reports ongoing compile |
| CPU / NVIDIA | PUBLIC01 smoke then upstream comparison, representative Cycles scenes, render correctness and device logs | Pending |
| AMD / Intel | Matching candidate on real supported hardware, HIP/HIPRT/oneAPI, stack warning regression tests | External hardware pending |
| General Blender | Eevee, geometry nodes, animation/rig, import/export, compositor, VSE, Python addons, viewport and UI | Pending |
| Sculpt | All existing geometry, persistence, mixed channel, fallback and native Smooth gates | Pending |
| Performance | Trace-off matched native strokes and general Blender baselines; no regression or unqualified XPERF promotion | Pending |
| Portable | Clean-machine startup, full manifest, dependencies/licensing review, source and build instructions, checksum | Pending |
| Public beta | Known limitations, supported platforms and hardware, issue templates, no misleading compatibility claims | Pending |

Next PUBLIC02: actual image comparison to pinned upstream baseline using same scenes and tolerances decided from evidence; explicit tests of hair/curves, transparency, volume, denoising, HIP RT and oneAPI AOT. PUBLIC03: functional general-Blender and file roundtrip tests. PUBLIC04: package provenance, licenses and clean machine validation. PUBLIC05: consolidate native XPERF and Smooth release acceptance plus cross-vendor fallback. No Linux/macOS binary compatibility inferred from Windows; separate qualification. Public beta is an explicit decision after blockers reviewed, not automatic after smoke tests.

## PUBLIC02-A — paired rendering diagnostics
PUBLIC01 CI 48843109099 PASS (synthetic checks and parser, not native render). Four profiles in the same pinned harness: basic, curve_transparency (legacy beveled paths and transparent BSDF; NOT native hair/curve intersection kernel coverage), volume (volume scatter), denoise (CPU OpenImageDenoise explicitly requested, not GPU OIDN coverage). Run -Profiles basic,curve_transparency,volume,denoise; one process per backend/profile. Both installed binaries must use the same harness SHA, profile/settings/backend and selected device identity. EXR-derived RGBA float32 little-endian arrays and original EXR separately hashed; compare offline using stable01_public_render_compare.py --reference <case folder> --candidate <case folder> --reference-commit <full SHA> --candidate-commit <full SHA> --reference-binary <SHA256> --candidate-binary <SHA256> --out <new JSON>. Reports linear RGB MAE/RMSE/normalized RMSE/p95/max, changed samples, alpha max. No numerical acceptance threshold without pinned upstream baseline repeatability, no automatic GPU runtime proof, no performance claim. Native hair/curve kernel stress, oneAPI stack detection on supported Intel hardware, GPU denoiser and production scenes remain open. No runtime source changes. Do not update the active CLEAN checkout.
