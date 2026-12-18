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


## Status update — 2026-12-18

V01 native Windows build reported PASS, source 7cc7daae0436, SHA256
029DCB83D8AFE5090D1D1C9BEE35AA93B952EBE22A8DC536FCB6C4B3249F9FC3.
VERIFY01 report review remains open: reported BUILD-only shadow sequence does not
qualify reuse; process exit classification and cross-process parity need resolution.
No authoritative reuse or production merge.

### V02 source audit

- subdiv.cc:205–223: topology_matches_mesh checks settings and delegates to
  isEqualToConverter. Crease coverage inside that implementation remains open.
- subdiv.cc:258–361: S02 retains shared CPU refiner/prepared assets, with
  conservative admission limits; no evaluator or displacement ownership.
- MOD_multires.cc:1307–1328 and 1993–2011: S02 retention is published after CCG
  construction, not after global commit. Simply extending the S08 transfer
  does not establish persistence for later R08 frames.
- subdiv_eval.cc:113–129 and 264–285: capture the effective packed positions
  supplied to OpenSubdiv, including removal of isolated vertices, and stage
  before refine; publish only after successful refine.

### V02 implementation status

| Stage | Status |
| --- | --- |
| F1-A bounded CageSnapshot primitive | Published 0647b442e15404ba086569984930cb90691e921c |
| F1-B effective evaluator input capture | Pending |
| F1-C publication after refine | Pending |
| F1-D invalidation and rollback | Pending |
| F1-E standalone tests | Source added; execution pending |
| F2 topology/crease/PTEX identity | Pending |
| F3 persistent owner and Undo/Redo lifetime | Pending |
| F4 cross-evaluator shadow comparison | Pending |
| G native build and qualification | Pending |

F1-A adds BKE_multires_global_frame_snapshot_v02.hh and
test_r08_global_frame_snapshot_v02.cc. Packed XYZ storage is owned, finite-only,
bitwise compared, and shares the V01 8 MiB nominal reservation ledger.
No evaluator integration yet. No native arithmetic or publication changes.
S02 is a candidate identity witness, not a mandatory dependency. Original
MeshRuntime ownership is provisional pending lifetime audit.
