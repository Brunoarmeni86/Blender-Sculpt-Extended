# STABLE01 — native scratch/compose and file-load replay 2026-12-11

Archive STABLE01_XPERF_20261211_125622_431.zip SHA256 d05436a8fbb8f8ade1bb9f02c9380d48e94e07882d994a7fbace80b70dea3f4b; 942 ZIP entries, CRC check clean. Windows install succeeded, source b0b39f56c96f48c02729242db46d668c003b189f, executable SHA256 601a1edb9ebe7a0ddc9757239d27ab5559e7c36b661802a3c0720480c3c3bf59. Both suites exit 0, bake not run. 16 COMPLETE_REVIEW_REQUIRED cells, eight matched pairs, all identity/profile/fixture checks true. 24 scratch route receipts, 24 compose route receipts.

## L4 persistence diagnosis confirmed in these fixtures
Two independent same-published-file reopens: scratch_default and compose_default. Preservation lane changed no captured channel; legacy compaction changed only layer_hash. Each legacy reopen freed 2974 allocated zero grids; expanded exact and logical grid hashes, L0 and metadata equal in both lanes. Cross-reopen raw geometry/protection exact, zero changed samples. Preservation lane: zero allocation changes. Cause of previous raw layer hash failure reproduced and corrected in both L4 fixtures. No evidence of negative-zero loss in these particular cases. All four L4 hard invariants true. Each L4 lane has the same 54/59/45 changed samples at commit, max 9.317772109982395e-10; zero geometry differences at save/reopen/roundtrip. numeric_acceptance remains false. Not a blanket release PASS or proof of protected staged publication.

## Timing, same binary and matched fixture within each pair
Warm total median ms (off/default); p95 ms (off/default).
| Level | Scratch median | Scratch p95 | Compose median | Compose p95 |
|---|---|---|---|---|
| L4 | 33.782/33.572 | 38.169/35.989 | 33.459/32.572 | 35.790/34.386 |
| L5 | 90.606/90.339 | 92.813/99.099 | 91.421/91.744 | 93.851/103.352 |
| L6 | 81.760/81.780 | 89.490/83.557 | 85.607/82.155 | 97.199/86.099 |
| L7 | 297.773/299.551 | 322.146/335.542 | 304.518/289.848 | 347.678/312.905 |

Scratch: no substantial latency gain, L7 regression in this ordered sample. Retain as bounded experimental memory candidate; measure actual RSS and repeat before stable admission. Compose: L7 total median -4.82%, p95 -10.0%; commit median 298.0514 -> 283.41685 ms; L5 p95 regression, repeat needed. Ten warm observations per lane, not randomized. L7 default compose total 289.848 ms still ~75% below earlier Word-only 1177.17 ms cross-build (not isolated attribution). No GPU latency or measured memory claim.

## Next
Current separate direct assignment HEAD 1c75403b14e9c0f3a50114b1b3b149149fba966e standalone CI run 48778321401 success. New direct assignment not in this native archive. Focus -AssignOperationalOnly; preserve tested branch and installs. Next audit exact tangent conversion and safe implicit-zero omission at commit, particularly on multilayer fixtures; no silent load-time compaction. Remaining STAGED/reconstruction, protected fallback, mixed channels, lifecycle, legacy, release and Smooth Very Strong Classic gates remain open.
