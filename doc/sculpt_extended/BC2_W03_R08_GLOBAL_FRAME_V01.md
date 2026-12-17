# R08 Global Commit Frame Cache — E1–E4 shadow screening

Base: `28ef5e143feaba111a67edddfe31a4f4127f59a8`. Experimental branch only; no merge.
This is not the authoritative acceleration, and it does not qualify R08.

## Implemented

- Descriptor-owned revision and cache, invalidated before evaluator settings, refinement,
  Shape Key replacement/rollback, direct smoothing refinement, topology release and destruction.
  Epoch saturation disables admission. Topology-only descriptors start empty.
- Owner, evaluator, epoch, level, grid side/count and exact ordered covered-grid PTex,
  corner, vertex and quad identity. Cache stores only limit position and inverse tangent.
- Complete contiguous prefix of grids, bounded by an aggregate 8 MiB *shadow payload*
  reservation (includes cache object and identity arrays, excludes allocator/control-block
  overhead). Allocation refusal falls back to native; no unbounded legacy budget.
  This allowance is not yet unified with the production Weight/local-frame 50/50 budget.
- Opt-in only: `BLENDER_SCULPT_COMMIT_GLOBAL_FRAME_SHADOW_V01=1`. Restricted to the
  existing direct disposable equal-level commit route. V09 and AUDIT04 remain outside
  the shadow. The disabled kernel specialization has no per-sample shadow branch.
- BUILD records frames from the native kernel; HIT evaluates every frame again and
  compares all twelve float components bitwise. REJECT discards storage on mismatch,
  nonfinite values or changed revision. BYPASS leaves the original computation authoritative.
  Every route computes and publishes displacement using the original arithmetic.

## Validation

Standalone C++17 policy test:

```sh
g++ -std=c++17 -Wall -Wextra -Werror -pedantic -I source/blender/blenkernel \
  doc/sculpt_extended/tests/test_r08_global_frame_cache_v01.cc -o r08_policy
./r08_policy
```

Local GCC 14.2: passed with AddressSanitizer and UndefinedBehaviorSanitizer,
with leak detection disabled because the executor uses ptrace. Full Blender build,
native hit/reject evidence, geometry equivalence and timing remain pending.

## Native gate (mandatory before authoritative reuse)

1. Build the exact experiment revision on Windows and capture binary hash.
2. Run R08 same-session direct commits with shadow OFF and ON, keeping fixture,
   operations, toggles, levels and binary identical. Capture original R08 geometry,
   layer, Mask, Undo/Redo and native lifetime receipts.
3. Require BUILD then HIT with positive samples, no mismatches/nonfinite values,
   and authority=0. A sequence containing only BUILD/BYPASS does not establish reuse.
4. Force numeric refinement, Shape Key success/rollback, descriptor replacement,
   topology and level change; require a new BUILD or BYPASS, never stale HIT.
5. Exercise budget exhaustion, mixed quad/nonquad topology, and concurrent descriptors.
6. Audit any evaluator mutations outside the provided source snapshot. Confirm
   descriptor serialization and integrate shared production budget before using
   stored frames as authority. Only after native qualification benchmark speedup.
