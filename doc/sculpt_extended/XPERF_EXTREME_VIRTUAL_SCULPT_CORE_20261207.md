# XPERF-EXTREME — Virtual Sculpt Core charter (2026-12-07)

Base: XPERF checkpoint b83dad2164346b8a52a2588b729ffefcecb11d42. Isolated branch experiment/xperf-virtual-sculpt-core. PERF and existing XPERF continue independently; no automatic merge. This is a research/design charter, not an implemented engine.

## Scope
Replace internal high-resolution sculpt/Multires working representation, not Blender as a whole. Preserve the authoritative persistent master and exact user edits. Full logical uniform detail must not depend on viewport LOD, VME or cache residency. Start CPU-first; GPU execution and out-of-core storage are later independently gated backends. No global replacement of Mesh, depsgraph, modifier, renderer, GPU or undo infrastructures. Extend them only through narrow interfaces when evidence shows a need.

## Compatibility boundary
- SubdivCCG, SculptSession, sculpt brushes, PBVH, layer evaluation, normals, undo: principal migration surface.
- Draw Manager: new regional upload/residency adapter for sculpt object; do not rewrite general rendering. GPU backend: use existing abstractions where possible; optional feature-gated sparse buffers, fences and staging, portable fallback.
- Depsgraph/modifier stack: explicit versioned view and materialization boundary; other modifiers and Geometry Nodes receive ordinary evaluated Mesh if supported. Never silently substitute viewport approximation for exact evaluation.
- Edit Mode, apply modifier, export, render, Python mesh access, save/reopen, standard undo and mode exit: quiesce in-flight jobs, validate authority, flush dirty state, materialize or stream exact representable data. Resource admission may refuse operation with explicit error; no silent truncation or downsampling. Materialization cost and peak RAM are real constraints at S300/S1B.
- Standard .blend: retain current DNA/persistence initially. Standard Blender can read standard-compatible geometry only; BSE-only layer semantics may require BSE or baked/exported representation. File portability is not the same as preserving custom editable layer semantics in upstream Blender. No new required on-disk sidecar in first phase. Any later format change needs migration and roundtrip tests.
- No direct change planned to animation/rigging/compositing/audio/general Edit Mode or Cycles/EEVEE. Cross-system compatibility must be verified, not assumed.

## Engine contract
Authoritative master separated from evaluated regional views. 64-bit logical addressing; immutable topology identity; owner/view/layout/channel generations; page identities and exact dependency closure. Explicit read leases, transactional write leases, dirty retention, copy-on-write undo, bounded working set, cancellation and stale-completion rejection. GPU owns derived/resident work only until a verified commit; CPU/master authority is not inferred from matching caches. Unknown writers force conservative fallback or explicit refusal. No loss of dirty data on eviction, failed transfer, failed flush or OOM. No cache pointer as identity. Preserve masks, hidden, face sets, polypaint, layers, shape keys and seam semantics.

## Roadmap
E00: interface/consumer inventory and compatibility matrix, source+binary provenance; independent dense reference.
E01: standalone versioned page store, leases, atomic multi-page publication, allocation failure and rollback, exact addressability at S25–S300/S1B without dense allocation.
E02: read-only regional geometry facade with dense adapter; migrate a narrow derived consumer, initially shadow.
E03: exact geometry reconstruction and seam closure; retain historical normal boundary state when required; page cache eviction and COW undo.
E04: independent CPU sculpt brush kernels over bounded pages; shadow compare with native brush and persistent layer/attribute effects.
E05: hierarchical PBVH and draw residency, viewport-only LOD; preserve exact pick/contact where required.
E06: GPU task graph, transfer budget, fences, per-page revisions and fallback; measure on RTX 3080 10 GiB and other supported hardware.
E07: lazy layer graph, cross-level publication, lossless compressed backing and optional out-of-core experiment.
E08: materialization and interoperability campaigns, mode transitions and standard file roundtrip, combined native performance gates. Candidate components may graduate individually into XPERF/PERF after explicit review.

## Acceptance
Separate executable and opt-in flags. OFF baseline unchanged. Exact independent oracle (positions, displacement, layers, masks, hide, face sets, paint), undo/redo, save/reopen, level changes, topology changes, owner/view changes, unknown writers, failed allocation and transfer, cancellation. Separate diagnostics from performance. Report p50/p95 input-to-visible frame and commit latency, touched vs total samples, CPU RAM/VRAM/transfer/staging peak, full export/materialization time and peak. S300 300M logical CCG samples target, S1B exploratory only; no FPS or capacity guarantee. Start with fixed synthetic workloads; native build and actual artist workload are mandatory gates. No geometry detail reduction without explicit user request.

## 2026-12-08 convergence follow-up
See [STABLE01 / XPERF / EXTREME convergence memo](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/ff485d6fc555464dc001ba6de6895f940e00da96/doc/sculpt_extended/XPERF_STABLE01_VIRTUAL_SURFACE_CONVERGENCE_20261208.md). The artist S250 observations prioritize topology-sensitive subdivision, bounded baking memory and exact regional evaluation. Extend the existing E00-E08 charter and shared primitives; no third runtime, no blanket merge, no default promotion without native parity and measured benefit. RC1 remains pinned independently.


## 2026-12-13 upstream PBVH / Watershed convergence
See [EXTREME / XPERF / UPB / WAT convergence](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/814943b123149a1a17cc66e2b9fb4d7d0c8d25f6/doc/sculpt_extended/EXTREME_UPB_WAT_CONVERGENCE_20261213.md). UPB and WAT01 extend E05/E06; WAT02 is an E03/E04 candidate. Preserve the existing charter, exact master and regional authority. The isolated research branch contains an executable admission policy reference, not a native implementation. No production merge or default change.
