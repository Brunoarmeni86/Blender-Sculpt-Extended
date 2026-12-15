# SUBDIV-PERF03 — V06 native review
Date 2026-12-15. DIAGNOSTIC_COMPLETE_REVIEW_REQUIRED; no production promotion.
Evidence SUBDIV_PERF03_FULL_REPORT_20261215_192327_d0e53386.zip SHA256 14040ad4fa1a1a820fab147e5365035bae02c099135e818a2166466e97e40b1e, outer and nested ZIP CRC valid. Native source 2028519a5a505ee78f4cf07ed658bc36d56535ee; binary SHA256 f5f012359ff44e9007573d9a8c856176015a694dc1dcd64af1aa14c570b5965f. Build manifest reports original and previous binary unchanged. Incremental build/install and smoke exit 0; smoke prints four RNA empty-string errors (normal/vector tangent/vector object/displacement node); separately investigate, no claim of clean startup. All 13 native subdivision processes exit 0, 13 complete, inputs/fingerprints BEFORE identical to reference, coarse data and metadata preserved, worker reports no library inventory change on these original-file runs. Two additional historical surface captures exit 0 and preserve source files. No new .blend saves, no save/reopen/undo qualification of V06.

## Native results
| Cell | Operator seconds | Peak working set GiB | Peak process commit GiB | AFTER_MASTER native hash |
|---|---:|---:|---:|---|
| CONTROL_COMPACT | 87.021 | 11.423 | 12.066 | 1c45069a023e5824 |
| CONTROL_V05 | 46.149 | 10.785 | 11.174 | 7fb8526d44bcd180 |
| V06_COMPACT_01 | 94.734 | 11.143 | 11.694 | 5f8185faf41b76b8 |
| V06_COMPACT_02 | 148.410 | 11.544 | 12.090 | 5f8185faf41b76b8 |
| V06_V05_01 | 46.488 | 11.203 | 11.587 | 5f8185faf41b76b8 |
| V06_V05_02 | 46.240 | 11.197 | 11.589 | 5f8185faf41b76b8 |
| CROSS_V05_T1_GRID4 | 544.509 | 10.357 | 10.727 | 5f8185faf41b76b8 |
| CROSS_V05_AUTO_GRID1 | 130.191 | 10.790 | 11.177 | 29e7fb4c5e28107e |
| SERIAL_V05_OFF | 295.684 | 10.358 | 10.727 | 5f8185faf41b76b8 |
| SERIAL_V05_ON | 473.917 | 10.384 | 10.773 | 5f8185faf41b76b8 |
| BENCH_V06_V05_01 | 45.663 | 10.803 | 11.199 | 5f8185faf41b76b8 |
| BENCH_V06_V05_02 | 46.283 | 10.805 | 11.205 | 5f8185faf41b76b8 |
| BENCH_V06_V05_03 | 47.212 | 11.204 | 11.598 | 5f8185faf41b76b8 |

All seven V06 parallel cases, both serial off/on, and T1_GRID4 match historical serial receipts exactly at BEFORE, AFTER_MASTER, AFTER_SURFACE, FINAL_MASTER, including all eight layer hashes. All three V06-off parallel controls with Blender automatic threads (COMPACT, V05, AUTO_GRID1) differ from serial master and all eight layer hashes. Crossed controls isolate Blender thread scheduling as implicated; disabling BSE grid workers alone insufficient. Strong evidence confirms grid-ownership hazard correction on this fixture. Not a proof of absence of all races or byte-level parity. V06 COMPACT builds partition 9 times; V06 V05 builds once with 8 combined topology hits and regional 6 active/2 fallback. Trace-off benchmarks do not emit owner build witness; flags plus exact receipts support route, not a directly observed owner counter.
Trace-off median 46.283 s vs previous V05 49.148 s = 5.83% faster across campaigns (not a same-run controlled speedup). Median peak WS 10.805 GiB vs historical 10.789; median process commit 11.205 vs 11.175 GiB. Near-neutral median memory; one benchmark reaches 11.204 WS/11.598 commit. Serial V06 slower than serial OFF in single observation; Compact diagnostic timings vary substantially. No universal performance claim.

## Historical raw differential
Two retained OLD parallel COMPACT/V05 L6 results captured using old 4def1839f8b3 binary, one thread, each 520104262 bytes. Evaluated CCG 28094 grids / 30594366 positions. 72 changed samples (0.00023534%), 142 components, 48 grids. Max abs component 8.344650268554688e-7; max Euclidean 9.387731552124023e-7; RMS Euclidean 3.0797205700002835e-10. No nonfinite or signed-zero position differences; masks bitwise identical and visibility identical. Approximate percentile upper bounds 50/95/99/99.9 all zero. Not a raw master/layer comparison or direct V06 raw comparison. Both old copies still show Essentials brush library added on Sculpt entry, consistent with previous runtime asset observation. No tolerance relaxation.

## Regional profiling and next tranche
V06_V05_01 native total 43.489 s; base smooth 8.661 s, layer smooth 25.338 s; grid allocation/assign 5.149 s combined, tangent conversion 2.709 s combined. Eight regional/fallback layer stage totals: original_refine 9.689 s, detail_encode 8.609 s, detail_decode 4.606 s, regional_prepare 1.398 s, edited_refine 0.534 s, detail_allocate 0.486 s. Second diagnostic similar (9.644, 8.565, 4.560, 1.352, 0.535, 0.464 respectively); base not included in these inner totals.
Next V07: retain V06 baseline; investigate exactly one canonical final-writer evaluation per grid sample, preserving serial last-face choice and per-face coordinate arithmetic. At L5->L6, regular grid 16x16 reshape faces with 3x3 visits each vs 33x33 distinct samples (2304 vs 1089); theoretical 52.73% fewer visits for those grids, not measured runtime improvement. Verify all covered samples and same final values for base detail, decode and mask; keep fallback for unsupported layouts, validate no intermediate reads/side effects, no default change before qualification. Then examine original_refine caching only when inputs proven invariant and regional support/fallback correctness; memory budget and ownership required. Add independent raw native master/layer oracle, V06 save/reopen (persistent vs runtime dependency), Undo/Redo, masks, Face Sets, HR color, varied layer/mesh/topology fixtures; V07 compare to V06 exact witnesses and trace-off benchmarks. Do not repeat all 13 unchanged configurations. Keep 2028519a5a50 install as reference; no merge to integration or CLEAN authorization.
