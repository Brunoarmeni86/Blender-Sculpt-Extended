# STABLE01 — clean build through qualified XPERF convergence
Status: ACTIVE; scope decision 2026-12-10. Starting head 9cfe19aa43cf8cebaa5a1bacfe8cc033b199f9d3. User decision: finish existing optimization recovery through previously validated XPERF, then deliver a clean build. Freeze new features, not validated performance recovery. This is the controlling convergence roadmap; STABLE01_RELEASE_CONTRACT.md remains the mandatory release gate.

## Read before every checkpoint
Open this file, STABLE01_RELEASE_CONTRACT.md, the latest TABLE checkpoint and relevant historical audit before proposing or implementing the next block. Check current branch HEAD, CI and exact native evidence. Update this ledger (or link a new dated checkpoint here) with source SHA, prior evidence, implementation location, overlap, test results, flags/defaults, fallback, performance, blockers and next gate. Do not silently skip a previously qualified XPERF item, nor promote on historical evidence alone. Distinguish standalone, native shadow, native operational parity, trace-off benefit and release admission. If evidence unavailable label it as such. No blanket branch merges, duplicate authorities, weakened tolerance or removal of independent oracles. Keep existing fallback. No new persistent format for this release. Work in cumulative blocks with independently controlled changes.

## Pinned sources to consult
- STABLE01_RC1B_PREBUILD_AUDIT_20261208.md at e3cddefaa7d8379091acf442199ddda156a9d47e; historical source reconciliation and XP03–XP05 scope.
- STABLE01_RC2_CONVERGENCE_20261208.md; coupled solver, sparse factor and regional acceptance limitations.
- STABLE01_D4D5_PUBLICATION_CHECKPOINT_20261209.md; TABLE01 publication and binding work.
- STABLE01_TABLE01_E9_NATIVE_E10A_F2D_20261210.md and STABLE01_TABLE02_F1AB_20261210.md; reported prior native receipts.
- PERF06_F14_CONSOLIDATION_AUDIT.md, PERF06_F15_REGIONAL_S04.md, PERF06_F16_FREEZE_GATE.md, PERF06_F18_NATIVE_EVIDENCE.md; review latest implementations before importing.
- Ordinary XPERF reference ff485d6fc555464dc001ba6de6895f940e00da96; EXTREME reference 4982132b3082 for research comparison only.
- Existing native runners run_stable01_xperf_combined.ps1 and run_perf06_f20_campaign.py; reuse, do not create competing campaigns without a concrete reason.

## Convergence order / status
| Block | Scope | Current status and gate |
|---|---|---|
| TABLE01 | High/Axis/Low, persistent ownership, reader reuse, regional witness and scratch | Historical native diagnostic parity reported; requalify operational path; no production admission |
| TABLE02 | Corrected CPU batch and S08 | F1a/b implemented; native shadow pending; full point coverage and independent candidate normals before publication; trace-off timing before promotion |
| TABLE03 | PERF06 CCG/OpenSubdiv reuse and final rebuild | Reconcile existing retained assets, seam order, lifecycle, no duplicate evaluators |
| TABLE04 | XPERF storage and journal | Word-clear and shadow journal already ported; immutable store and sparse prewrite shared infrastructure; native writer/lifetime gates before activation |
| TABLE05 | Solver | Reuse analytic-first, coupled/sparse and S03 where independently confirmed; full acceptance/union/combined oracles retained |
| TABLE06 | XPERF PBVH/normal/GPU | Recover validated face bounds and normal kernels; qualify actual node/draw updates, channel clocks, partial uploads and native consumers |
| TABLE07 | Live integration | Real Sculpt strokes, Undo/Redo, levels, Preserve Other Layers, Shape Keys, Mask/Polypaint/Face Sets/Visibility; persistence and legacy |
| STABLE | Audit, cleanup and scale | Remove only superseded/unused paths after equivalent coverage; no invasive default diagnostics; resource-aware L5–L8 and higher where feasible |
| RELEASE | Clean Release build | Mandatory existing release contract; exact pinned source, fresh install, native CI/regressions, release default performance, user acceptance |

## XPERF decision ledger (historical source review, not new native certification)
| Item | Existing implementation / reference | Required decision before release |
|---|---|---|
| PBVH face bounds | Existing S300-P1, reconciled d012877fd33a106aa91e04d97cdccc6dcd591a91 | Native bitwise nodes, signed-zero/finite/empty refusal, actual draw/visibility and trace-off benefit |
| Word clear | 6d58ce2041246db9aac6a904def6dcdab4a7f973 / 91af21b48f8cbbb07ae16b35756a771490b9fd75 | Exact partial words, dirty retention, Mask/Hide and failed flush, Undo/Redo, no authority changes |
| XP03 sparse journal | 283ce6ca4ed2649f867526835f01a7cad6f9bc8d / e94438a23787fd7bad5d56918359087a4ce15dfa | Existing scratch replay is shadow only; no dense retirement without full writer coverage |
| Normal tile / hybrid | Existing BKE_multires_xperf_normal_tile.hh; historical audit notes identical blob | Reuse current native producer/consumer path; no global dense retirement or read lease claim |
| Immutable store / sparse prewrite | Stable includes later sealing semantics; do not overwrite with older XPERF | Converge TABLE01 ownership, native writer/lease and budget evidence |
| Analytic-first / coupled sparse solver | RC1B and RC2 convergence audits | Native protected acceptance, save/reopen, real factor hits, net trace-off gain; no tolerance relaxation |
| XP04/XP05 bake memory | Existing VSE03 opt-ins e90e318cd3727fe94f4ac950423d573e74043db4 and documented scratch release | Separate bake exactness/cancel and memory campaign; not historically native-certified; no forced inclusion without evidence |
| VSE01 topology census | ea061f37b1d473dc66467477b32ceeb7dc519121 | Diagnostic only; no acceleration claim |
| GPU regional updates | Regional PBVH plan is not upload certification | Actual buffer ranges, generation/consumer and channel isolation; keep fallback |
Historical aggregate counts reported in conversations must be tied to original native archives before relying on them for promotion. Re-run existing 19-cell RC1B/12-cell XPERF suite on the converged binary, or justify an equivalent superset. Preserve ordinary/protected and materialized controls, all reports and failures. Compare actual strokes and memory with pinned baseline, tracing/verification disabled for timing. No release blocker from unqualified EXTREME 100–300M, out-of-core, new physical brushes, cage sharing (low measured cost), or new architecture. Existing functionality must not regress. Unqualified optimizations are retained for research, disabled or omitted with documented reason, not represented as validated defaults.

## Current checkpoint
TABLE02 F1a/b at 9cfe19aa43cf8cebaa5a1bacfe8cc033b199f9d3: prior CI 48429756179 PASS; native build not confirmed. Continue with hardened F lane receipt validation, then run pinned Run-RC2-Float-Trace.ps1 -ResidualIOOnly; no S08 promotion before evidence. No new native archive inspected at this checkpoint. The final clean build is not yet available.

## Macroblock 1 — TABLE02–03 checkpoint (2026-12-10)
Read roadmap/release contract/TABLE02/PERF06 F15/F18 at 9bec6a9f1277090226fe0cd250c5cae28906641c; CI 48432242264 PASS. No new native archive available. F1c native-map shadow: candidate now writes only bounded private raw array, initialized nonfinite; independent native regular/special-grid scalar traversal owns the CCG and masks. Check every slot and exact written count; no candidate publication or change to normal stitching. Additional diagnostic scratch at most 131072 * sizeof(float3) = 1.5 MiB logical for float3=12; no peak RSS or speed claim. Candidate timing excludes coordinate prep and compare, scalar time includes native mapping and mask; not an apples-to-apples speedup. F3: split existing full transition into retirement, graph evaluation, sculpt/PBVH re-entry and verification (includes existing COW check). Require both receipts to match native transition route and timing budget; SAME_VIEW has zero retirement/graph/sculpt rebuild work. Reuse existing S04 scheduler and retained assets. No S08 cache promotion, new ownership, rebuild skip, or independent candidate normal field yet. Native verification required before closing macroblock 1. Next: pinned -ResidualIOOnly campaign, examine full native-map exactness, F3 costs and decide independent candidate normals/S08 reuse with existing PERF06 oracle. Then macroblock 2 XPERF convergence. No default changes.

## Native checkpoint — TABLE02 F1c / TABLE03 F3
See [STABLE01_TABLE02_F1C_TABLE03_F3_NATIVE_20261210.md](STABLE01_TABLE02_F1C_TABLE03_F3_NATIVE_20261210.md). Native source b3ee57bda9f5cccbb808fc9fe12081fdc27f98dc PASS, 204/204 complete independent raw-map comparisons exact, all 16 D/E paired comparisons exact. Isolated batch has no consistent timing advantage; do not promote it alone. Graph evaluation dominates measured final rebuild components. Prioritize bounded S08 limit-only cache reuse with independent scalar oracle, preserve final synchronization and avoid duplicate infrastructure. Macroblock 1 remains open for cache/normal qualification or explicit deferral; then TABLE04–06. No release authorization.
