# Extended audit EA01–EA12

Scope: PP01 through V18, native Multires/CCG/PBVH/Draw integration. Companion: V18_PRE_NATIVE_CUMULATIVE_AUDIT.md (b9aa3bb62b5389c1dc5ecdf5d122bea58a5ee018). This is a plan and partial static evidence, not completed implementation or native validation.

## Work packages
| ID | Review | Acceptance |
|---|---|---|
| EA01 | Inventory flags, owners, legacy paths, call graph and dependencies | Exact baseline SHA; map default vs experimental paths; no removal without parity |
| EA02 | Multires CCG master/live ownership, topology identity, dirty domains, level mapping | Round-trip L0/L3/L7; unchanged unrelated domains |
| EA03 | PBVH and Draw node tags, buffer lifetime, multiple viewports | Local edits invalidate only necessary nodes; no stale draw; profile uploads and VRAM |
| EA04 | Polypaint Paint/Blur/Smear, PP06–PP10, duplicate/seam/hidden, cache lifetime and fallback | Exact reference parity; native repeatability; cold/warm timing |
| EA05 | Mask direct, factors, automasking, first allocation, gesture and Undo | Native parity and first-stroke profile |
| EA06 | Hide/visibility projection, local/global paths, protected regions | Correct fine/coarse bits and changed-node propagation |
| EA07 | Face Sets IDs, quad adjacency/domain, swept stroke, gesture depth, protection | Exhaustion rejection; no ID collision; continuous stroke; correct front/back policy |
| EA08 | Undo/Redo preflight, ownership, sparse/whole snapshot and memory | No partial writes on refusal; exact round trips; actual retained bytes and budget |
| EA09 | Extract and pending geometry/visibility, layers | Coherent live snapshot or explicit safe refusal; no source mutation on failure |
| EA10 | Parallel read/write ownership, thread-local state, counters, scheduling | Sanitizers for reference and native where supported; deterministic outputs |
| EA11 | Persistence, modifier changes, save/reopen, level switching | Native round trips, cache invalidation, compatibility |
| EA12 | Consolidated build and benchmark, portability | Windows native compile and smoke, Linux where available; documented regression comparison before manual test |

## Additional static evidence
- draw/intern/draw_pbvh.cc 130–308: per-attribute node dirty bits already separate positions/normals and visibility topology. Audit producers rather than redesigning indiscriminately. Attribute VBO map documents lack of stale-attribute eviction; profile long sessions and multiple viewports before changing ownership.
- sculpt_polypaint_pp08_stencil.hh 200–213: stable wave capacity retains high-water allocation; eviction checks existing capacity against 131072, reservation doubles until needed. Verify upstream bounds and post-reserve invariant; no demonstrated overflow or excessive allocation yet.
- sculpt_undo.cc 783–805: existing memory callback counts master snapshots and current grid snapshot sizes. Integrate with existing accounting; do not duplicate it.
- draw_face_sets.cc 795–820: stroke ID <=0 is rejected; base maximum still conditional on Safe Writes for some HR paths. Audit remaining callers.

## Execution protocol
Pin SHA for each pass; record file/line evidence, severity, reproduced vs suspected, proposed minimal fix, regression test and benchmark. Keep reference equivalence as mandatory gate. No speculative algorithm replacement. Use separate reviewable commits and a cumulative native build. Baseline dense fixtures at L0/L3/L5/L7; compare same flags, topology and input stroke. Capture p50/p95, first dab, CPU/RAM/VRAM, touched nodes, cache hit/fallback and upload bytes. Native smoke before manual artistic tests. Do not equate reference CI with full Blender build or runtime.

Priority: P0 integrity/transaction/concurrency, P1 local scaling and usability, P2 tuning. EA01–EA12 are proposed work packages, not completed milestones.
