# 07 — Validation and benchmarks (07J consolidation)
2026-12-19. Verified 07A–I present on audit/master-bse-continuity. First-pass documentation complete, not release certification.
## Evidence grades
N: reported native exact qualification for specified binary/workload; M: measured native but partial/failing correctness or unmatched comparison; R: detached reference; S: source implementation only; D: design. Grades do not imply default activation or target5.4 compatibility.
| Domain | Grade | Evidence and decision |
|---|---|---|
| Ordinary subdivision V01–V10 | N/M | L5 34.000->7.796s operator,24/24 exact; wall171.021->209.419s; L6 OFF_V06 72/72 reported exact, unequal repeats; full OFF residual. Preserve admitted17 flags and requalify. |
| PP07D | N | L6 6690816 samples,66 fingerprints,28 Undo snapshots exact; Paint cumulative -17.85%, all brushes -0.75%, small Paint p95 and Smear regression. Keep guarded checkpoint. |
| Shared IBO | M | logical255531696->144048 bytes; not physical VRAM. |
| SCP | R | sparse synthetic kernel 224.26x at one changed grid, dense0.967x; not brush speed. |
| Standard Mesh V2/V3/V4 | S | native paths mapped; no end-to-end quantitative parity recovered. |
| Layer Compact solver | M | L3 2.55x but hash mismatch; not V4 draw. |
| Undo compression/parallel | S | 1–8 lanes,128MiB scratch target; native latency and compression ratio missing. |
| Commit C02/STAGED | M | hard invariants true, numeric acceptance false; no default promotion. |
| Mask independent lattice | R/S | standalone oracle, native timing missing; graph reconstruction historical defect needs later reconciliation. |
| ANG01A/02/03 | R/S | boolean reads -42.11% with scheduling model flaw; modeled uploads -99.936%; detached reservation tests; native speed unproven. |
| EXTREME | D/R | S250 uninstrumented observation; S300 target, S1B exploratory. |
| VALID02 | M | 23 executed,0 numeric acceptance; not PASS. |
| ABS01 | S | 28-test workflow defined, execution archives unavailable. |
## Port and benchmark contract
P0 preserve owner/master, exact channels, undo/recovery, admitted subdivision, ordinary Sculpt and existing artist features. P1 selectively integrate guarded performance candidates after native parity. Research only EXTREME, unqualified solver paths and new residency. No blanket merge. Pin actual upstream5.4 before mapping. Compare upstream, BSE off, admitted on, individual ablation; retain exact fixture/replay/binary hashes, flags and activation receipts, cold/warm, repeat variability, p50/p95, operator/wall, peak working set/private/system commit, logical vs physical GPU bytes, independent exact/tolerance verdicts. Mesh/CCG/BMesh separate; 8/16/32GiB actual or constrained tests, no capacity guarantee. Missing evidence INCOMPLETE, not zero or PASS.
Crossrefs 07A BC2 PR29,07B branches,07C ABS01,07D quantitative ledger,07E standard Sculpt,07F Undo Commit,07G Mask Polypaint,07H Angelo,07I EXTREME; 06A12 cumulative gates. No new native runs or functional edits. Next AUDIT08 branch/commit provenance and dependency map, then 09 open issues,10 resume,11 target port.