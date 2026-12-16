# BSE 5.2 PRODUCTION01 / PORT54 handoff
Date: 2026-12-16. Source checkpoint under native build: ef0be9876ca73d24fa7095eae109bed5062d27a9.
This is a documentation checkpoint, not a production qualification or source-code change.

## Native build recovery
Windows x64, VS2022 BuildTools MSVC 14.44.35207, CUDA 12.8.93, RTX 3080 sm_86.
Use direct CMake Visual Studio 17 2022 generator, forward-slash typed CUDA paths, explicit CUDA_NVCC_EXECUTABLE, existing compatible library bundle libs-windows-x64-60d6e96b. Ceres 2.3.0, Eigen 5.0.1, OCIO 2.5.0 detected. Use a short temporary PATH (Windows system directories, CUDA bin, Git cmd) before vcvars64.bat; restore environment afterward. Unrestricted inherited PATH caused CMD length errors; isolated environment resolved CUDA custom build failure. Do not treat stderr warnings as fatal PowerShell errors; check native exit codes.
FIX10 log confirms sm_86 cubin and zstd output generation, zero errors/warnings, 218.26 seconds. Full Release build/install FIX11 pending. Existing build objects may be reused. LFS regression fixtures unavailable (404); standard regression coverage incomplete. WITH_GTESTS=OFF for this build. Do not infer native correctness from static CI or CUDA success.

## Code map and contracts
- source/blender/blenkernel/intern/multires_reshape.cc: detached B43 High staging, Axis candidate, full geometric residual, coupled Low solver and stack verification. Keep original Mesh/Modifier unchanged until qualification.
- multires_subcorr04_coincident_residual: isolated layer native marginals, coincident source samples and transferred inserted samples; inserted reference is not independently qualified. Reader/writer incidence and hybrid::propose_native solve; sparse Low cap 512; reject unsupported or unsolved cases. Rebind and replay native evaluator.
- multires_subcorr04_verify_stack: independent Axis/Low staging, native CCG, original/all-off/isolated strengths 0,.25,.5,1,-1,1.5, visibility and combined states. Max four layers in current probe; strict equality may reject valid numerical cases. Do not relax without numerical evidence.
- SeparateSolverStageGuard: ownership/rollback reference; separate_corrected_carry_probe assumes equal level and unchanged High, not a general subdivision rebase.
- doc/sculpt_extended/tests/run_sub_corr02_low03_native.py: --b43-stack-probe implies solve/full/residual/high/transfer probes. Require complete UID census and native receipts, published=0.
- doc/sculpt_extended/tests/test_sub_corr02_low03_provenance_contract.py: static/diagnostic contracts, not native proof.
- Checkpoints: 8eda89227bc3 Axis/coincident residual; 83b3146ba705 full residual/Low solver; ef0be9876ca73d24fa7095eae109bed5062d27a9 stack probe checkpoint. Static CI run 49837362764 reported success.
- No new DNA required for experimental path. Ownership D1 partial; atomic publication remains disabled. Do not advertise compensated subdivision as production-ready.

## PRODUCTION01 gates
Full native build/install, verify executable hash and embedded source hash, actual background Python smoke, real multilayer assets including LionSculpt, save/reopen, strength/visibility, sculpt/object transitions, mask/polypaint/face sets, separate/symmetry, repeated undo/redo, render/baking, RAM and timing. Record per-operation PASS/FAIL/NOT RUN and exact fixture/build. Test on copies. Block release on data loss, corruption, destructive undo, ordinary-operation crash or unintended geometry changes. Unsupported experimental operations must refuse safely. Performance/UI defects may be deferred with explicit known-issues register. Freeze only after gates pass; retain binary, source SHA, configuration and reports.

## PORT54 migration
Use an independent branch from verified upstream 5.4 source; audit actual upstream differences before choosing patches. Preserve stable 5.2 reference. Migrate by dependency: persistent owner/master identities and data lifecycle; Sculpt/Polypaint layers; Multires High/Axis/Low and native evaluator; Separate/symmetry/Undo transaction boundaries; CORE PERF and audited Angelo optimizations; Draw Transport and layer animation; guided Vixel Remesh; remaining defects. Initially exclude experimental physical brushes/deformation. Preserve existing file compatibility or explicitly version/migrate it; never silently drop correction lanes. Requalify each block with native tests, rollback and performance comparison. Audit upstream and external licenses before importing code. No claim that 5.4 APIs have already been inspected.

## Next action
Finish FIX11, inspect first actual C++ diagnostics if any, run native B43 probes, then production gate matrix. Keep publication locked until independent geometry and ownership checks pass.
