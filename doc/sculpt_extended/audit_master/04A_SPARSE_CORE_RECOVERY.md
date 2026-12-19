# AUDIT04A — Shared sparse core recovery
2026-12-19. User-confirmed central project priority alongside CPU performance. This is a recovery mandate, not proof of completed integration.

## Recover existing mechanisms first
- Sculpt geometry: sparse dirty journal, regional closure, compact geometry and halo, native sparse owned exchange, High/Axis/Low storage.
- Polypaint: historical HR sparse overlapping Undo, one-bit coverage, bounded scratch, parallel projection, sample spans.
- Mask: direct mask access, sparse dirty tracking, fine mask delta, implicit/default representations, Undo and original Mesh authority.
- Shared candidates: region/sample indexing, page allocation and ownership, dirty tracking, worker partitioning, lifetime and revision contracts, sparse history, bounded scratch.
- Companion domains: Hidden and Face Sets; preserve categorical semantics and exact padding where required.
- Separate Mesh, CCG and Dyntopo coverage. Do not equate common abstractions with common physical storage.

## Evidence anchors
See 01_FEATURE_INVENTORY.md F04/F05/F14/F22/F23/F31/F36/F37 and 03_ARCHITECTURE.md. The immutable page store is detached in the pinned historical baseline; native exchange requires external admission. Historical Polypaint and Mask claims require actual source and test recovery.

## Audit gates
For each domain locate allocation, read/write, dirty marking, evaluation, draw, undo, serialization and topology invalidation paths. Identify actual common types/callers versus duplicate implementations. Recover branch/commit history and default flags. Benchmark sparse and dense workloads separately, including mixed-domain strokes and Undo/Redo; measure latency, touched samples, peak private/commit memory, allocation count, and output parity. Compare against same-build feature-off and upstream Blender separately. No forced unification of incompatible representations; preserve exact behavior and fallback. Assess applicability to 8 GiB systems without promising a polygon limit.

## Deliverables
Shared core source map; domain integration matrix; missing or duplicate mechanisms; benchmark evidence; current-build reconciliation; PORT54 dependency order; XPERF/EXTREME reuse plan.

No native edits or tests in this checkpoint. The user identified this architecture as fundamental; it is now an explicit audit priority.
