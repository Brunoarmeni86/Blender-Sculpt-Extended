# BC2 W03 — D6 cumulative audit register

Status: STATIC AUDIT / NATIVE VALIDATION PENDING. Branch: audit/bc2-w03-e2-runner. D6.1 implementation: 531ae7d3364c1acb5d1e19ff9c2ce2badf3e8ebb (21 synthetic tests passed locally; native execution not established). This register consolidates 122 candidate checks, not 122 executed tests. Some checks overlap and should share fixtures.

## Evidence and boundaries

- multires.cc: 506–666 exact dirty journal sync/clear; 920–1316 frame/hot caches and base fingerprint; 1510–2105 frame slots, solve and publish; 2175–2383 local failure fallback and global staging; 2385–2463 refresh and PBVH retirement.
- multires_sculpt_layers.cc: 3369–3402 grid_ensure rejects invalid metadata and materializes sparse payloads, invalidating weight cache.
- subdiv_ccg.cc: 216–255 existing evaluation returns true unconditionally; 949–994 construction; 1023–1028 CCG destructor frees Subdiv.
- subdiv_displacement_multires.cc: 450–553 user data destruction, borrowed mesh/modifier/layer pointers, detach before attach.
- subdiv_displacement.cc: 15–25 detach frees user data and evaluator, clears pointer.
- subdiv.cc: 190–208 CPU destruction and deferred GPU path.
- paint.cc: 2106–2128 PBVH retirement; 2397–2430 evaluated mesh CCG borrowed by SculptSession; 2518–2561 idle retirement vs active stroke/filter/expand preservation.

## Risk register

Local publish writes before checking all publish_ok entries; grid_ensure can reject metadata. Reachability after preflight remains unproven. Failure and NotApplicable both reach global fallback; fallback reads current layer payloads. Global displacement swap precedes acquisition of writable mask destination. Verify preconditions and failure recovery before production fixes. Frame cache lock and weight/payload invalidation lock ordering remain open. Fingerprint hashes cage coordinates/topology but external invalidations for crease/settings/payload must be checked. Existing CCG evaluation has no explicit false path; test preconditions and finite output rather than inventing a reachable false return. Evaluator holds borrowed references; verify generations and retirement. PBVH destruction is not CCG destruction. Active operations preserve PBVH; compatibility with replacement CCG remains open. pbvh_ensure definition retrieval failed (404); do not infer its implementation.

## Candidate checks

All rows: NOT_EXECUTED. P0 correctness/ownership before performance; exact native evidence required. No route qualification from pointers or log counts alone.

### CACHE (60)

| ID | Check | Status |
|---|---|---|
| CACHE01 | Repeated weight | NOT_EXECUTED |
| CACHE02 | Mask interleave | NOT_EXECUTED |
| CACHE03 | Sculpt interleave | NOT_EXECUTED |
| CACHE04 | Base edit | NOT_EXECUTED |
| CACHE05 | A/B/A | NOT_EXECUTED |
| CACHE06 | Undo | NOT_EXECUTED |
| CACHE07 | Delete higher | NOT_EXECUTED |
| CACHE08 | Object switch | NOT_EXECUTED |
| CACHE09 | Failure retry | NOT_EXECUTED |
| CACHE10 | Five cycles | NOT_EXECUTED |
| CACHE11 | In-place payload | NOT_EXECUTED |
| CACHE12 | Allocator reuse | NOT_EXECUTED |
| CACHE13 | Same-count topology | NOT_EXECUTED |
| CACHE14 | Hit/bypass parity | NOT_EXECUTED |
| CACHE15 | Base geometry | NOT_EXECUTED |
| CACHE16 | Visibility/strength | NOT_EXECUTED |
| CACHE17 | Budget | NOT_EXECUTED |
| CACHE18 | Object/modifier alternation | NOT_EXECUTED |
| CACHE19 | Offsets/dimensions | NOT_EXECUTED |
| CACHE20 | Accumulation | NOT_EXECUTED |
| CACHE21 | Edge crease | NOT_EXECUTED |
| CACHE22 | Vertex crease | NOT_EXECUTED |
| CACHE23 | Subdivision settings | NOT_EXECUTED |
| CACHE24 | Evaluator rebuild | NOT_EXECUTED |
| CACHE25 | In-place payload fingerprint | NOT_EXECUTED |
| CACHE26 | Cross-cache invalidation | NOT_EXECUTED |
| CACHE27 | Fingerprint cost | NOT_EXECUTED |
| CACHE28 | Independent geometry | NOT_EXECUTED |
| CACHE29 | Bidirectional slot map | NOT_EXECUTED |
| CACHE30 | Pin hits | NOT_EXECUTED |
| CACHE31 | Overwrite | NOT_EXECUTED |
| CACHE32 | Allocation reuse | NOT_EXECUTED |
| CACHE33 | Zero capacity | NOT_EXECUTED |
| CACHE34 | Footprint exceeds capacity | NOT_EXECUTED |
| CACHE35 | Ring replacement | NOT_EXECUTED |
| CACHE36 | Ready state | NOT_EXECUTED |
| CACHE37 | Interrupted commit | NOT_EXECUTED |
| CACHE38 | Parity | NOT_EXECUTED |
| CACHE39 | Cross-cache | NOT_EXECUTED |
| CACHE40 | Memory | NOT_EXECUTED |
| CACHE41 | Unique slots | NOT_EXECUTED |
| CACHE42 | Pinning | NOT_EXECUTED |
| CACHE43 | Failed frame builder | NOT_EXECUTED |
| CACHE44 | Counters | NOT_EXECUTED |
| CACHE45 | Repeated ring | NOT_EXECUTED |
| CACHE46 | Compact staging | NOT_EXECUTED |
| CACHE47 | Exact samples | NOT_EXECUTED |
| CACHE48 | Staging parity | NOT_EXECUTED |
| CACHE49 | Procedural displacement | NOT_EXECUTED |
| CACHE50 | Atomicity | NOT_EXECUTED |
| CACHE51 | Materialization failure | NOT_EXECUTED |
| CACHE52 | No partial publication | NOT_EXECUTED |
| CACHE53 | Bitwise failure preservation | NOT_EXECUTED |
| CACHE54 | Retry | NOT_EXECUTED |
| CACHE55 | Dirty journal preservation | NOT_EXECUTED |
| CACHE56 | Serial/parallel parity | NOT_EXECUTED |
| CACHE57 | Independent grid ownership | NOT_EXECUTED |
| CACHE58 | Solver failure recovery | NOT_EXECUTED |
| CACHE59 | Frame validity after failure | NOT_EXECUTED |
| CACHE60 | Cache/payload/Undo | NOT_EXECUTED |

### LIFE (24)

| ID | Check | Status |
|---|---|---|
| LIFE01 | In-place CCG refresh | NOT_EXECUTED |
| LIFE02 | PBVH preservation | NOT_EXECUTED |
| LIFE03 | Evaluator replacement | NOT_EXECUTED |
| LIFE04 | Evaluation failure contract | NOT_EXECUTED |
| LIFE05 | Recovery | NOT_EXECUTED |
| LIFE06 | Bounds | NOT_EXECUTED |
| LIFE07 | Normals | NOT_EXECUTED |
| LIFE08 | Pending mask | NOT_EXECUTED |
| LIFE09 | Hidden/Face Sets | NOT_EXECUTED |
| LIFE10 | Flush failure retains PBVH | NOT_EXECUTED |
| LIFE11 | Rebuild | NOT_EXECUTED |
| LIFE12 | Repeated refresh/rebuild | NOT_EXECUTED |
| LIFE13 | Topology compatibility | NOT_EXECUTED |
| LIFE14 | Finite coordinates | NOT_EXECUTED |
| LIFE15 | Normals after attach | NOT_EXECUTED |
| LIFE16 | Absent MDisps | NOT_EXECUTED |
| LIFE17 | Repeated attach/detach | NOT_EXECUTED |
| LIFE18 | Selective PBVH retirement | NOT_EXECUTED |
| LIFE19 | CCG after retirement | NOT_EXECUTED |
| LIFE20 | Topology maps | NOT_EXECUTED |
| LIFE21 | Residual node references | NOT_EXECUTED |
| LIFE22 | Memory stability | NOT_EXECUTED |
| LIFE23 | Refresh/rebuild parity | NOT_EXECUTED |
| LIFE24 | Undo/Redo | NOT_EXECUTED |

### OWN (38)

| ID | Check | Status |
|---|---|---|
| OWN01 | CCG/Subdiv destruction | NOT_EXECUTED |
| OWN02 | No double free | NOT_EXECUTED |
| OWN03 | Delete sampled layer | NOT_EXECUTED |
| OWN04 | Replace MDisps | NOT_EXECUTED |
| OWN05 | Replace mask | NOT_EXECUTED |
| OWN06 | Undo evaluator | NOT_EXECUTED |
| OWN07 | Redo evaluator | NOT_EXECUTED |
| OWN08 | Separate PTex | NOT_EXECUTED |
| OWN09 | Symmetrize topology | NOT_EXECUTED |
| OWN10 | Subdivision dimensions | NOT_EXECUTED |
| OWN11 | Address reuse | NOT_EXECUTED |
| OWN12 | Active object switch | NOT_EXECUTED |
| OWN13 | Repeated session destruction | NOT_EXECUTED |
| OWN14 | Memory stabilization | NOT_EXECUTED |
| OWN15 | Stale references | NOT_EXECUTED |
| OWN16 | New/reused evaluator parity | NOT_EXECUTED |
| OWN17 | MeshRuntime ownership | NOT_EXECUTED |
| OWN18 | Session borrowed CCG | NOT_EXECUTED |
| OWN19 | CPU Subdiv destruction | NOT_EXECUTED |
| OWN20 | Deferred GPU destruction | NOT_EXECUTED |
| OWN21 | Repeated detach | NOT_EXECUTED |
| OWN22 | Depsgraph CCG rebind | NOT_EXECUTED |
| OWN23 | Existing PBVH/new CCG | NOT_EXECUTED |
| OWN24 | Evaluated mesh retirement | NOT_EXECUTED |
| OWN25 | Undo rebuild | NOT_EXECUTED |
| OWN26 | Previous generation references | NOT_EXECUTED |
| OWN27 | Idle reevaluation | NOT_EXECUTED |
| OWN28 | Stroke reevaluation | NOT_EXECUTED |
| OWN29 | Filter reevaluation | NOT_EXECUTED |
| OWN30 | Expand reevaluation | NOT_EXECUTED |
| OWN31 | Topology change during operation | NOT_EXECUTED |
| OWN32 | New CCG/retained PBVH | NOT_EXECUTED |
| OWN33 | Shared meshes | NOT_EXECUTED |
| OWN34 | Concurrent normals | NOT_EXECUTED |
| OWN35 | Pixel cache | NOT_EXECUTED |
| OWN36 | Deform matrices | NOT_EXECUTED |
| OWN37 | Stroke completion | NOT_EXECUTED |
| OWN38 | Undo after depsgraph | NOT_EXECUTED |

## Execution gates

1. D6.4-B: verify local preflight and failure reachability; independent bitwise before/after oracle.
2. D6.4-C: ownership/generation and evaluated mesh/PBVH lifecycle; native evidence, not RNA pointers alone.
3. D6.4-D: diagnostic parser for SCULPT_EXACT_GRIDS, LAYER_WEIGHT_HOT_DELTA, LAYER_COMMIT_FRAME_CACHE, LAYER_COMMIT_LOCAL, MULTIRES_CCG_EVAL/BUILD. stdout/stderr buffering prevents assumed cross-stream ordering; unscoped evidence remains REVIEW_REQUIRED.
4. D6.4-E/F: invalidation, recovery and same-process stress; 1 then 5 cycles; longer endurance deferred.
5. D6.4-G: pinned Windows build, disposable fixtures, independent geometry parity, cumulative receipts. 225-run matrix remains blocked pending qualification.

No production C++ changes, merge, or release approval in this documentation commit.
