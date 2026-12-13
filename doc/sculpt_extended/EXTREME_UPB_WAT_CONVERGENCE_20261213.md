# EXTREME / XPERF / UPB / WAT convergence — 2026-12-13

Research-only branch research/watershed-bse based on FULL BSE f52551c7fc3e. Do not merge into stable, FIX02, FULL or migration until independent gates. Existing E00-E08 and C01-C05 are canonical; no third runtime.
Pinned branches: experiment/xperf-s300-extreme ff485d6fc555464dc001ba6de6895f940e00da96; experiment/xperf-virtual-sculpt-core 4982132b3082481d04ecbc0b453d4b9defd6ff02; migration/54-source-v30b3 27fad3eb1a93943c3b54594b765b98ba4ec21152; upstream 19b49268ac05cb5f3acdecb16927c0342a6836f8.
Read original charter, STABLE01 convergence memo and porting memo, PERF02 and existing S300 P1/M1. See doc/bse/WAT01_WAT02_RESEARCH_20261213.md and WAT03_UPSTREAM_PBVH_AUDIT_20261213.md.

## Shared architecture and work order
- E01/E02: reuse existing immutable master store, recovery and regional transaction semantics. Separate derived CPU/GPU pages, actual leases and complete dependencies. No duplicate authoritative store. E02 exact read adapter serves draw, bake, solver, normals; exact requests cannot use LOD.
- E03/E04: WAT02 coarse-to-fine / multigrid as independently qualified solver candidate; independent full-resolution residual, protected channels and publication. Keep local brushes and current Smooth semantics as reference.
- E05/E06: WAT01 derived draw-only LOD; UPB shared range allocator, index buffers and eventual MDI/meshlet/Hi-Z after verified upstream landing. Actual CCG seams, full-detail picking, exact overlays or fallback, per-view keys. CPU/GPU residency is orthogonal to logical subdivision.
- E07: bounded, lossless compressed backing and COW Undo, budget retained roots, dirty state, staging and device overlap. No dirty-page eviction without durable verified publication.
- E08: exact materialization or explicit refusal; native baking, file and mode compatibility, no silent reduction.
- Ordinary XPERF: existing normal bands/tiles, sparse journal, P1 bounds, M1 ledger, compact staging; inspect current consumers before importing. S300 P1 is initial bounds reuse not per-dab acceleration; M1 is logical byte accounting not physical VRAM. Shared IBO subranges must not be double counted.
- Port actual upstream 5.4 from pinned upstream checkout, then selectively recover validated BSE behavior. Existing migration branches are preparation inventories, not certified 5.4 ports.

## First executable reference
tests/sculpt_extended/extreme_upb_admission_reference.mjs (b9b0c32ca1d22256c2cf735cd7b24a8a65e54991) is detached ECMAScript policy reference. Executed its function in V8: 12 directed assertions and 2000 deterministic generated cases passed. Tests compare admission to independent sum oracle; 64-bit IDs above JS safe integer, limit and overflow, stale epoch, duplicates, exact priority, byte accounting and atomic refusal. Not a real allocator, no GPU or Blender execution, no timing claim. Run with node; native translation should use checked uint64 and existing BLI data structures.
Costs are incremental and caller-certified; caller supplies coherent snapshot, complete working set and overlap bytes. Exact requests have one permitted representation. Only optional derived requests with proven alternative or legitimately omittable work may be omitted. Never make visible geometry disappear due to budget; visible draw must have certified fallback or refuse transition and retain coherent previous frame. No eviction or actual leases in this reference. A scalar epoch models only one check, not real multi-domain identity. No claim this is a complete runtime contract. Do not promote.
Next native candidate: adapter around UPB buffer ownership and E02 read lease, accounting separate logical/physical resident and transient old/new/staging/fenced retirement, without adding global per-dab scans. Test allocation rejection, stale completion, cross-view reuse, unsupported overlays, device teardown. Use existing P1/M1 telemetry and native gates.

## Qualification
S25/S50/S100 then S250/S300 if safe; S500 and S1B exploratory. Exact sample/face/vertex definitions, cold/warm, same flags and scene; record per-stage timings, p50/p95 input-to-visible/commit, CPU peak, VRAM and staging, upload bytes, fallback/actual exercise, seam/attribute parity and save/reopen/undo. Windows VS2022 RTX3080; no native build or benchmark in this increment. FULL/FIX02 unaffected.
