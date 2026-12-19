# 05 — Memory and GPU consolidated audit
Status: first-pass recovery, not release qualification. Native reference 28ef5e143fea; R08 4b14326f8386, XPERF 5cd751794024b7b38904f970e8d30601760a362b and ANG03 research donor separate.
| Evidence | Recovered | Remaining gate |
|---|---|---|
| 05A01 | subdivision admission, cache budget | measured peak and caller coverage |
| 05A02 | channel extents, shared IBO | physical allocation ledger |
| 05A03 | whole-layer CustomData COW | regional native bridge |
| 05A04 | view retirement, escrow | writer/lifetime proof |
| 05A05 | PBVH vs CCG destruction | runtime owner reset and measured release |
| 05A06 | async Undo accounting | R08 integration and native parity |
| 05A07 | transaction OpenSubdiv reuse | cache hit/peak tradeoff |
| 05A08 | sparse face selection, journal | dense marking race proof, retained capacity |
| 05A09 | shared IBO lifetime, draw ledger | batch teardown, Vulkan, driver residency |
| 05A10 | ANG03 checked reservation | calibrated cross-domain policy |
| 05A11 | immutable AVL roots | retained-root ledger, native bridge, backing |
## Preservation contract
P0 preserve exact owner/master semantics, COW isolation, transaction escrow, sparse regional selection, V01–V10 admitted subdivision, raw/ZSTD Undo fallback, compact geometry/halo and shared OpenGL IBO. P1 optional adaptive cache admission and VBO retirement after parity; regional COW native integration after ownership proof. EXTREME backing and streaming experimental. No duplicate page store or coordinator.
## Measurement protocol
Compare pinned upstream, BSE all-off, admitted BSE, individual ablation; separate ordinary Mesh/CCG/BMesh, layer count and occupancy, sparse/dense strokes, mask/hidden/color/FaceSet, subdivision/commit/Undo/Redo/save/reopen. Record exact binary hash, runtime flags, geometry count, channel resolution, peak working set/private commit/system commit headroom, unique owned bytes, retained cache capacities, pending reservations, GPU logical owners vs driver residency, wall/operator time and p50/p95. Sample phases and async Undo overlap; record allocation failures and rollback. 8/16/32 GiB profiles require actual hardware or explicitly constrained tests; no extrapolated guarantees. Historical 255531696→144048 B index payload and 4.45x/4.37x subdivision internal OFF are not total VRAM or upstream speedup. Hard invariants exact where contract requires, numeric acceptance separately, no silent fallback. Never count shared ranges twice. No functional edits or new runs.
Next 06 correctness and Undo: ownership, transaction boundaries, structural MemFile, corrected High/Axis/Low, symmetry, persistence and recovery. Update checkpoint after consolidation.