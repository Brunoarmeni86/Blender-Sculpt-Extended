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

## 2026-12-17 — BC2 consolidation and mandatory PORT54 carry-forward

Separate tested candidate: `28ef5e143fea`; do not confuse it with the historical B43 baseline above. E01-A/B/C 34/36 completed; L4/L5 complete, L6 10/12. Final source-integrity report pending. LionSculpt ten legacy layers; L4/L5 median DEFAULT/OFF operator speedups 4.45x/4.37x; L6 first two DEFAULT 29.033/27.577 s versus OFF 120.979/155.476 s. L6 OFF_V06 all three runs 72/72 bitwise, 6,213,943,728 scalar components, zero coordinate/normal residuals. Topology matches on completed L5/L6 runs. OFF is same BSE binary with flags disabled, not upstream Blender. System available RAM is not process peak. Timing anomalies retained, cause unverified; investigation deferred.

Preserve all default-enabled flags (prefix BLENDER_SCULPT_SUBDIVIDE_): PARALLEL_V01, ZERO_V01, MOVE_SCRATCH_V02, COARSE_REUSE_V02, TOPOLOGY_V03, REGIONAL_V03, BASE_PHASE_V03, MASK_SCRATCH_V04, PREPARE_PARALLEL_V04, COMBINED_V05, GRID_OWNER_V06, LAST_WRITER_V07, DETAIL_CACHE_V08, ORIGINAL_XYZ_V08, DIRECT_TANGENT_V09, ZERO_SCAN_V10, SUPPORT_SCRATCH_V10. Priority GRID_OWNER_V06 for reproducibility. Integrated evidence does not isolate all individual effects. Preserve diagnostics, fallback and transaction safeguards; adapt to upstream only after equivalent behavior is demonstrated. Freeze 5.2 architecture; fix demonstrated defects only.

### Additional CODEMAP / migration checks
- source/blender/blenkernel/intern/multires_subdivide_flag_policy.hh: default policy and explicit overrides; port policy with tests.
- source/blender/blenkernel/intern/multires.cc: multiresModifier_del_levels, multires_delete_higher_validate, multires_sculpt_layers_delete_higher, multires_del_higher_impl, multires_set_tot_level; preserve reduction semantics, coincident sampling, level clamping, master lifecycle. Audit in-place failure boundaries separately.
- source/blender/blenkernel/intern/multires_sculpt_layers.cc: has_persistent_companions, storage compatibility and correction validation; preserve sparse ownership and safe refusal.
- source/blender/editors/mesh/mesh_join.cc: companion guard before destructive Join; do not silently discard registered layers/color/Face Sets. Ordinary synchronization and shared mesh edge cases remain audit targets.
- Legacy zero layer UIDs are supported; do not impose positive UID uniqueness on legacy zero entries or silently migrate them. Preserve identity semantics and temporary UID restoration.

### Updated gates
K05 legacy subdivision performance: substantially qualified on tested fixture, final E01-C pending. K09 release remains blocked pending final E01 integrity, E02 save/reopen, E03 HR Mask/Hidden, F01 interactive Undo/Redo, RNA01 four startup RNA errors, clean native build. Non-V06 residual acceptance remains open. BC2 does not qualify B43 compensated publication; historical B43 blockers remain unchanged. Preserve CORE PERF/Angelo, Draw Transport, animation and guided Vixel Remesh migration scope; physical brushes/deformation deferred.

Evidence on main: [freeze decision](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/5aa5cce3ce28bbfd5e91e6c5f3956fc4cd9ded22/BC2_FINAL_BUILD_FREEZE_DECISION_20261217.md), [L5/L6 checkpoint](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/b9c9fdf9cfd18532a342ccea85a7424117d8eaee/BC2_E01_B_COMPLETE_C_R1_20261217.md), [reduction/Join audit](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/12d6554610ad296c676f6b77edeb0b8eb1bd1fed/FIX05_NATIVE_REDUCTION_SYNC_JOIN_AUDIT.md). No source changes.
