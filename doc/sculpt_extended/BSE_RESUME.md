# BSE — resume in a new context
Updated 2026-12-16. Read this first. Repository Brunoarmeni86/Blender-Sculpt-Extended; active source branch fix/sub-corr01-bc-preflight. Source being built ef0be9876ca73d24fa7095eae109bed5062d27a9; subsequent documentation commits do not change that source. Verify current refs and local status before any write. Do not reset user work.
 
## Master index
- PRODUCTION01_PORT54_HANDOFF.md: architecture, B43 contracts, build recovery, production gates and porting sequence.
- PORT54_ENGINEERING_REGISTER.md: preliminary code/dependency/invariant/issue/test/porting registers.
- PORT54_AUDIT01_DONOR_DELTA.md: actual 695-commit comparison, 275 file records, historical audit reference.
- BSE_SYMBOL_REGISTER.md: first native source declaration inventory, pinned line numbers.
- audit/port54-00 at 47c849fdd201a34e7e7fabe2ec4213c28f8a8c17: doc/sculpt_extended/PORT54_SCULPT_MESH_REMESH_FEATURE_AUDIT_20261212.md, historical ordinary Sculpt and remesh recovery.
 
## Current work and exact next steps
1. Windows source C:/BlenderDev/fulltest01-native; build C:/BlenderDev/SUBCORR04_B43_BUILD01_20261216_165843. FIX10 CUDA passed (sm_86 cubin and zstd, 218.26 seconds); FIX11 full incremental Release build/install requested, result unknown. Use short temporary PATH before vcvars64.bat, normalized CMake paths; preserve existing objects. Inspect actual first compiler error if failure.
2. On build success verify installed executable, embedded source hash, SHA256 and actual background Python smoke. Run native B43 stack probe using documented runner; inspect receipts and failures. No native B43 qualification yet; static CI only.
3. Production gates on copies of real assets, including LionSculpt.blend. Keep compensated subdivision publication locked until independent geometry and ownership proof. Freeze 5.2 only after safety gates. Defer safe performance/UI defects to 5.4.
4. Continue PORT54 audit without modifying active source: exact stock ancestor, complete diff, symbol callers, DNA/RNA and serialization, ownership/undo, PBVH/CCG, ordinary Sculpt, external optimization provenance and reserve branches. Compare actual upstream 5.4 before migration.
 
## Working rules
Preserve source and test evidence in Git, incremental commits, distinguish implemented/compiled/native tested/production qualified. No claims of tests not run. Record failed approaches and limitations. User prefers Instant and explicit consent before increasing reasoning effort. Preserve ordinary Sculpt optimization, Angelo CORE PERF, guided remesh, symmetry, layer animation and validated Draw Transport; exclude initial experimental physics/deformation. Clarify overlap with historical excluded experimental transport. No silent loss of layer corrections.
 
## Documentation backlog
Expand BSE_ARCHITECTURE, CODEMAP, DEPENDENCY_GRAPH, DATA_MODEL, GEOMETRY_MATHEMATICS, OWNERSHIP_CONTRACTS, OPTIMIZATION_REGISTER, EXTERNAL_RESEARCH, BRANCH_REGISTER, BUILD_GUIDE, TEST_REGISTER, KNOWN_ISSUES, DECISION_LOG and PORT54_ROADMAP from actual pinned sources and reports. This index does not claim those separate files exist. Update this resume after each verified milestone.
