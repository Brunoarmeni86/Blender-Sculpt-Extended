# Sparse lineage — recovery pass 02
2026-12-19. Branch tips resolved through GitHub and three historical documents read directly.

| Branch | Pinned tip | Evidence |
|---|---|---|
| experiment/sculpt-sparse-blocks-20261021 | 021af81e9c053ec98cbc202ae8db21b9eddccfae | SPARSE_BLOCKS_ARCHITECTURE_V01.md, design only |
| feature/sculpt-polypaint-undo-20261014 | cea35a4f31f575c3f1d4a3eb767b11e56707db7b | source snapshot, prepared paint and undo cache headers |
| integration/sculpt-extended-multires-polypaint-v15 | 8e65ede16fad8832ea462c4968e9a7f23fb2f350 | CONTINUE_V15_MULTIRES_POLYPAINT_20261128.md |
| experiment/polypaint-compute-performance-v01 | 7f7c30cd220326e5e094b813dd35d8190c460856 | AUDIT02_T1534_T1537_FIX02.md |
| audit/t1539-sparse-prewrite | 8a19469f253d39d1ca43314f11cf9fb6b6da4a03 | native RAW failure audit, not yet read |
| experiment/xperf-virtual-sculpt-core | 1b46a787e07b57b22c3aed24f4a6368a3c7a9181 | virtual core convergence, not yet read |
| experiment/xperf-s300-extreme | ff485d6fc555464dc001ba6de6895f940e00da96 | STABLE01 convergence, not yet read |
| experiment/core-perf-ang01a | fe40d8dd0a1d23ec5ee9da1471da0a58e81d1b7c | boolean parent reference |
| experiment/core-perf-ang02 | 36c61f632a76a4eff5e07aaf863a5a33263bd400 | source scope audit |
| experiment/core-perf-ang03 | 4059030c80381b690ee74d0d475645e29faace43 | native telemetry memo |

## October design
Frozen V05 b63dd98c27ae8d636046cf18cd54b7ed967f9cc8 already had null layer grid payloads and active grid index according to design memo. Proposed intra-grid immutable 16/32/64 square blocks, 3/12/48 KiB float3 payloads, exact zero semantics including subnormals, separate hidden/mask metadata, stable layer/corner/level/reference keys, sparse/dense hysteresis, COW root publication and Undo. Dense native base/evaluator/display remain possible. Runtime-first, no DNA change initially; save adapter then versioned format. Not implemented by this design commit. Do not confuse absent-zero delta with unknown key in later detached recovery store.

## November native Polypaint
Handoff reports tested V15 executable embedded 5fee98cdeeda modified; source integration 39fb5570376. Allocation/factor commits 4e09313ab6a, 944d0fd43f0, 5fee98cdeed. Source paths editors/sculpt_paint/mesh/sculpt_polypaint_v04.hh, sculpt_polypaint_local_v04.hh, sculpt_undo.cc. Historical L0–L4, >1M master samples, ~148k changed samples, color/master and Undo/Redo. Earlier factor phase 0.17–0.19 to 0.12 ms, first dab 5.74 to 4.38 ms; not exact final executable benchmark. HR Mask/Face Set extraction and Separate native passes reported, save/reopen and Undo coverage as specified in handoff. Dense paint matrix and cursor-driven Face Set extraction pending there.

## December regional diagnostic
Native binary 59c39fb26c8d3f5d83ccc61ecba46dc0692de397: 72 native dabs across six attempts, no geometry change; entry is not effect. L7 full 25,958,400 samples, diagnostic baseline ~297 MiB. Coverage ledger sees net coordinate changes only; not arbitrary persistent writes. Writer off by default at checkpoint. Rebind after selected-byte transaction and unchecked flush in geometry Undo were audit concerns, not proven causes. Separate core/mask/hide/combined/rollback/persistence/bench modules proposed. No release authorization.

## Next
Read sparse-prewrite failure and later fixes, inspect native paint headers and shared sample types, recover CORE PERF and virtual core docs. Resolve whether intra-grid blocks advanced beyond design and which channels actually share physical storage. No new native test or code change; historical evidence only.
