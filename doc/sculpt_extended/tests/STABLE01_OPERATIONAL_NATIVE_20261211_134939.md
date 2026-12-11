# STABLE01 — native assignment/tangent/sparse qualification 2026-12-11

Archive STABLE01_XPERF_20261211_134939_688.zip, SHA256 df755663ce550a3ed2d9efd2b10325548d297d71ee94284cbf654aba25211195; 1080 ZIP entries, CRC check clean. Windows source 7d4bfda3f48ca38524dc17bb8f5aa76140b69cd8, executable SHA256 7e83fb5303dcb74c99dc6e7063b465ae62b0e1e2950c0896d006fcc194796c71. All three suites exit 0; bake NOT_RUN. 18 COMPLETE_REVIEW_REQUIRED cells, nine matched pairs; source/binary identity, profile, fixture provenance and requested exercise true in every cell. Each assignment and tangent pair has three CHECK receipts per lane. All six L4 lanes hard invariants true and raw surface parity across the paired lanes; 54/59/45 changed samples at commit, maximum distance 9.317772109982395e-10, save/reopen/roundtrip exact, numeric_acceptance false. No blanket release certification.

## Same-binary native paired timing
Warm median and p95 of total stroke + commit + view update in ms; ten warm samples per lane, ordered execution, no GPU completion timing.
| Level | Assign median off/default | Assign p95 off/default | Tangent median off/default | Tangent p95 off/default |
|---|---|---|---|---|
| L4 | 34.069/32.973 | 34.781/34.008 | 33.520/32.765 | 34.473/35.024 |
| L5 | 90.411/85.259 | 93.032/87.968 | 85.671/85.634 | 87.851/86.750 |
| L6 | 78.441/64.086 | 80.619/67.245 | 66.642/63.700 | 67.655/65.799 |
| L7 | 282.043/230.391 | 284.570/248.794 | 235.391/232.807 | 245.822/249.812 |

Assignment L7 total median -18.31%, commit median 275.280 -> 223.963 ms; L6 total -18.30%. Tangent L7 median -1.10% and p95 +1.62%, modest gain with ordered-run noise. Do not sum isolated gains. Earlier Word-only L7 default total 1177.170 ms versus current assign default 230.391 ms, observational cross-build ratio 5.11x, not a paired attribution.

## Sparse implicit-page retention
L4 multilayer fixture, 1156 grids of 81 samples per layer. Candidate retains 911 previously implicit active-layer grids on each of three CHECK commits; off lane allocates these, candidate retains null. All differing allocations are zero-only with matching expanded exact and logical hashes, L0 and metadata. No allocation difference at INITIAL and EDITED_0; 911 differences at every subsequent measured boundary including REOPEN. 911/1156 = 78.8% of active-layer grid count; nominal displacement payload not allocated 911*81*12 = 885492 bytes (~0.8445 MiB), not measured RSS and not a saving for the entire stack. Both lanes preserve all captured channel hashes within their own save/reopen. No raw geometry/protection differences across lanes at measured boundaries. Timing median 32.051 -> 33.286 ms (+3.86%), p95 32.608 -> 33.804 (+3.67%). Treat as memory-oriented candidate, not a speedup. Timing phase does not independently compare expanded layer payloads. Need larger-level memory, multiple-layer lifecycle, protected, irregular, and failure qualification before clean release.

## Next
Separate XPERF-11 page-retention HEAD 1a08d774d1cc95a30fcb9436969d8f67849a36aa standalone CI 48782221858 PASS. This archive does not test XPERF-11. Prioritize native -PageOperationalOnly, then domain reduction of regional solver without weakening independent coverage/protected reconstruction or using unproven page skipping. No regional authority yet. Smooth Very Strong Classic/A3 remains mandatory. Preserve earlier source/install.