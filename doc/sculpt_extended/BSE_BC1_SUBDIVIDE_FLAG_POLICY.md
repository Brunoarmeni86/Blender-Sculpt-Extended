# BC1.3 / BC1.4 — native subdivision flag policy

Source candidate: `fix/sub-corr01-bc-preflight`. This is a source change, not production admission.

## Default-on allowlist

An unset variable enables only the following 17 switches:

- `BLENDER_SCULPT_SUBDIVIDE_PARALLEL_V01`
- `BLENDER_SCULPT_SUBDIVIDE_ZERO_V01`
- `BLENDER_SCULPT_SUBDIVIDE_MOVE_SCRATCH_V02`
- `BLENDER_SCULPT_SUBDIVIDE_COARSE_REUSE_V02`
- `BLENDER_SCULPT_SUBDIVIDE_TOPOLOGY_V03`
- `BLENDER_SCULPT_SUBDIVIDE_REGIONAL_V03`
- `BLENDER_SCULPT_SUBDIVIDE_BASE_PHASE_V03`
- `BLENDER_SCULPT_SUBDIVIDE_MASK_SCRATCH_V04`
- `BLENDER_SCULPT_SUBDIVIDE_PREPARE_PARALLEL_V04`
- `BLENDER_SCULPT_SUBDIVIDE_COMBINED_V05`
- `BLENDER_SCULPT_SUBDIVIDE_GRID_OWNER_V06`
- `BLENDER_SCULPT_SUBDIVIDE_LAST_WRITER_V07`
- `BLENDER_SCULPT_SUBDIVIDE_DETAIL_CACHE_V08`
- `BLENDER_SCULPT_SUBDIVIDE_ORIGINAL_XYZ_V08`
- `BLENDER_SCULPT_SUBDIVIDE_DIRECT_TANGENT_V09`
- `BLENDER_SCULPT_SUBDIVIDE_ZERO_SCAN_V10`
- `BLENDER_SCULPT_SUBDIVIDE_SUPPORT_SCRATCH_V10`

Explicit `1` enables; every other supplied value (including empty or `0`) disables.
Other flags remain opt-in. On Windows the common reader distinguishes an empty variable
from a missing one using the process environment; it does not use BLI_getenv's shared buffer.
Profile output requires explicit `1` (an explicit phase log path still enables its timer).
Actual recovery and error messages are not suppressed.

## Scope and guardrails

- Existing Compact route selection remains explicitly opt-in (`BLENDER_SCULPT_SUBDIVIDE_COMPACT=1`);
  these defaults do not redirect the legacy route. Compact-scoped optimizations remain conditional
  on that route and existing eligibility predicates.
- V03 base-phase versus V05, V07 eligibility, V08 prerequisites and cache limits,
  V09 detached/full lattice constraints, V10 fused-zero and support-scratch exclusions remain intact.
- No changes to worker counts, budgets, failure recovery, correction-aware rebase admission,
  High/Axis/Low ownership, publication, Face Sets, Undo/Redo, or autosave.
- For an old-policy A/B comparison explicitly set all 17 names to `0` for the baseline;
  use the same route, scene, levels, thread settings and build for both sides.

## Validation

Standalone C++ policy test: `tests/sculpt_extended/test_multires_subdivide_flag_policy.cc`.
Compile from repository root with a C++17 compiler (e.g. `c++ -std=c++17 tests/sculpt_extended/test_multires_subdivide_flag_policy.cc -o bc1_policy_test`).
It covers unset, explicit 1, 0, empty, malformed settings and non-allowlisted probes.
Standalone test executed with C++17, `-Wall -Wextra -Werror`: 330 checks passed.
Native Windows build, process-environment verification, A/B correctness,
performance, memory and production gates are still required.
