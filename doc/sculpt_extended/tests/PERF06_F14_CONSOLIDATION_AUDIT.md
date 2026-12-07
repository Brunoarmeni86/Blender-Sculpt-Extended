# PERF06-F14 — consolidation audit and corrections (2026-12-07)

Pinned source: 3eb9fd5bb4ede1b6433171fc8eeffb73cc4b2b82, CI 47836928258 PASS.
Scope: comparison of 65 recent commits, selected historic AUDIT09–17 and
PERF/S300 documents, and the directly relevant checked-out native paths.
Not an exhaustive audit of the full Blender tree or native proof.
No XPERF/Physics merge. Preserve stable installation and persistent formats.

## Stop repeating completed work

| Area | Existing implementation | Remaining work |
| --- | --- | --- |
| PBVH regional journal | pbvh.cc journal_mask, sparse bounds and normals | exact ownership and queue lifetime, not a second journal |
| PBVH inverse | AUDIT11-D5A; Tree::grid_to_node_ | writer census, topology invalidation (F12-C), same-partition parity |
| Shape Key prepared evaluator | AUDIT11-D1 | measure spare memory; no second evaluator pool |
| Displacement binding | AUDIT11-D4A; current Shape Key matcher | F13-B shadow uses same matcher; numeric and owner proof pending |
| Sparse support | AUDIT11-D2A; region_v01 visit_ring | sparse metadata/coverage only where useful; no new ring algorithm |
| Layer membership | AUDIT09-I3B, F03 | verify zero/near-zero/negative transitions; F03 candidate default is not native certified |
| Regional coverage | AUDIT09-I2, AUDIT11A | same exact footprint before stores, shared proof; F12-A only coverage scratch |
| Journal writer evidence | AUDIT04/13E2, PERF02 | finish complete writer admission, not another registry |
| Parallel reconstruction | regional V261 + T11 schedule | existing per-worker scratch, autotuning; no duplicate worker pool |
| Intra-face tiles | SUBDIV S04/S05 full CCG, common prepared batch | adapt to regional face-mask ranges; preserve local derivative policy for A/B |
| Undo staging | AUDIT16 CONSOLIDATE03/04 | native exact replay and peak paired memory, not new staging |
| Texture scalar binding | AUDIT14-D2/D3 | native lifetime, UV/texture coverage; already hoisted |
| GPU staging | S300-D1, AUDIT03H/H2 | native backend/residency and node limit, not duplicate staging |
| Canonical publication | PERF06 A/B/F02/F05/F10 | diagnostic only, never confuse with operational R4/native base transactions |

F01/F04 persistence gates and bounded L5 audit, F02/F05 derived previews,
F03 Strength reconstruction, F06/F07 binding/protection, F08/F09 scratch and
focused launcher, F10/F11 phase protocol and native diagnostic exception
isolation, F12/F13 coverage/profile/shadow/invalidation are already committed.
CI passing only proves standalone tests/source contracts, not MSVC/native.
Do not start another architecture or redefine the same milestones.

## Corrections in this checkpoint

1. The native Tree::update_bounds_grids already flushes bounds to parents and
   clears its journal. Three callers (RNA weight/visibility, Shape Key and
   layer-stack refresh) immediately repeated this call. Remove the redundant
   empty pass. Preserve initial-build face-bounds-reuse path, which explicitly
   needs to flush without calling update_bounds_grids.
2. F13-B optional topology/binding observation may allocate. Catch
   std::bad_alloc locally and continue the unchanged attachment/reevaluation;
   a refused diagnostic cannot abandon an already prospective scalar edit.
   Does not repair exceptions in the operational evaluator attachment.
3. Regional whole-face batching previously allowed forced batch sizes up to
   32 regardless of scratch fit, and parsed them with atoi (out-of-range
   inputs unsafe). Reuse the T11 scheduling header, safely parse decimal
   and saturate at 32, share checked scratch-fit arithmetic between forced
   and auto scheduling. Preserve auto policy for valid inputs, bound forced
   batches to fit when possible. A single oversized face still uses the
   existing singleton, explicitly diagnosed; the logical scratch target is
   not a hard memory cap. Widen ceiling division. Existing S04 full tiled
   evaluation should be extended rather than reimplemented, but requires
   validated regional ranges, unchanged local floating-point policy and
   exact parity before promotion.

## Additional unresolved issues (no speculative runtime changes)

- Full S04 batch uses preserve_native_derivatives=true, regional V261 false;
  compare singular/degenerate tangent fixtures against detached full
  reconstruction before changing local numeric policy. Tiling is not proof
  of exact reconstruction.
- Bounds ancestor propagation is already sparse; a priority ordering might
  avoid revisits but must preserve merge order, signed zero and queue union.
- F12-B checks index against full scan and F13-B checks binding only.
  No operational fast path or canonical publication permit. Public mutable
  PBVH node spans and borrowed evaluator descriptors still need writer proof.
- S300 per-node GPU counts, residency/eviction and failed-upload dirty
  retention remain open. No 300M performance claim.
- Legacy descriptor scan and cross-channel Mask/Hide/Face Sets/Polypaint
  isolation need actual older files, not inferred schema compatibility.
- Existing build-only and focused launcher (AUDIT03F/F09) should be reused.
  No new build/test framework. New source gates and arithmetic assertions
  extend the current CI; native correctness and timing still required.

After CI: freeze feature expansion, run prebuild source screening and one
native build on exact HEAD, then default smoke, focused lanes, remaining
19 layer groups, legacy/multichannel/Undo and progressive S300. Compare flags
on same binary, separate diagnostic and timing runs; only optimize further
from measured bottlenecks or correctness failures.
