# BUILD10 — A06.3 PBVH and MEM-STRESS03 partial results

Source pin: 86b6f5c8fc13375db8c7e46ddaa4bc770cd5e36d. Documentation only. Continue from BUILD10_MEMORY_AUDIT_A04_A06_20261220.md.

## Verified runtime evidence (user supplied M05 REPORT.json and M06 PROGRESS.json)
Run MEM_STRESS03_20261220_112534, LionSculpt L4. M05 regional 500 cycles/6000 ops, report pass=true (outer process exit and fixture integrity not yet checked). Sculpt baseline private 1286.7305 MiB, final 2694.3867 (+1407.6562); GC and 10s idle unchanged; Object exit 3072.7578 (+378.3711), unchanged after 10s. Median 84.6893 ms, stress elapsed 526.443s. M06 global partial 300 cycles/3600 ops: baseline 1297.9297, 300 ops 3545.0664, 3600 ops 3548.0234 MiB; plateau provisional (+2.957 MiB over 3300 ops). M05 at same checkpoints 1262.5078 and 2449.8516 MiB. M06 median 449.0012 ms, elapsed 1641.136s. Regional median ~5.30x faster. M07 global undo off, M08 BUILD09 regional, M09 mode transitions, M10 idle pending. Do not equate private bytes with live allocations or diagnose leak yet.

## A06.3.1–4 source findings
- pbvh.cc 826–830 journal_nodes reserves size+mask size and appends duplicate indices intentionally. tag_positions_changed 853–855 feeds bounds_dirty_, normals_dirty_, change_positions_. clear_changes 897–907 clears change journals, retains capacity, does not clear bounds/normals.
- bounds consumed by flush_bounds_to_parents (1908–1942). Normal consumption at 1748–1749 (selective remaining nodes), 1841 (before seam tagging), 1853 (ordinary update). Runtime invocation not established.
- rna_modifier.cc 2674 vicinity: regional strength/visibility final path tags positions, update_bounds_grids, clear_changes, ccg dirty.coords=false. No explicit normal journal consumption in this block. Need follow subsequent depsgraph/draw callers. A06-C06 candidate: repeated already-reconstructed normal work may accumulate if no downstream consumption. At 1137 nodes/op x 6000 x 4 bytes, logical payload ~26.02 MiB (~1.85% of M05 growth), excluding capacity/transients. Not sufficient alone to explain growth. Do not clear all normals indiscriminately; preserve preexisting and outside-region work. Candidate selective consumption only after correctness proof.
- Header BKE_pbvh.hh guessed path returned 404; resolve correct header. Tree destructor calls pixels_free; draw ownership and pixel release pending.

## Next
A06.3.5 Draw Cache, A06.3.6 Pixel resources, A07 Global Frame, A08 Undo/MemFile, A09 MeshRuntime/Depsgraph, A10 native allocator balance. Candidate BUILD11 items: selective normal consumption, journal capacity diagnostics, adaptive cache release, generation balance, stitching stability, regional allocation audit. No candidate authorized for production. Preserve BUILD10 defaults and binary; await complete stress campaign. No C++ changes, build or new runtime test in this documentation step.
