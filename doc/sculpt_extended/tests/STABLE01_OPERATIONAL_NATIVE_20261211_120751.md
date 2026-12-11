# STABLE01 — native operational cumulative evidence 2026-12-11

Archive STABLE01_XPERF_20261211_120751_871.zip, SHA256 b22512ee59030dd2012d435bb4f7a04dca0b86b388fcc8778d3f0d00c07cd69a; all 1738 ZIP entries pass integrity check. Compiled Windows source d1add9f8363e138e61349a7fa2d83d6a7865feda, executable SHA256 4cc4b36950f3d889accc59fbddd5a66296c42fe9f27d98a47b80846e6aebc0e2. All four report source and binary identities match. No native run of subsequent disposable reshape candidate in this archive.

## Native results
26 cells, 22 COMPLETE_REVIEW_REQUIRED, 4 FAIL_OR_REVIEW_REQUIRED. Suite exits: Word 2, PBVH 2, Subdiv 0, Normals 0; bake NOT_RUN. Word/PBVH L5-L7 matched all paired channel snapshots and complete effective timing. 12 WORD receipts and 16 PBVH EXACT verification receipts. L4 all four lanes passed cross-profile raw surface/protection checks up to the absolute hard-invariant gate, but fail that gate: 54/59/45 changed geometry samples at commits (max distance <=9.318e-10), zero save/reopen/roundtrip geometry differences; layer_hash changes only at reopen, identical failure in both off/default lanes. Grid semantic evidence incomplete. Do not infer the payload change is harmless or caused by either feature. Investigate actual stored-grid descriptors and bytes via existing audit; preserve exact contracts.

| Level | Word off/default total median ms | PBVH off/default total median ms |
|---|---|---|
| L5 | 87.889 / 87.029 | 87.259 / 86.504 |
| L6 | 79.515 / 79.724 | 78.943 / 79.900 |
| L7 | 283.765 / 286.931 | 289.950 / 286.254 |

Word L7 p95 322.055/329.669 ms; PBVH 325.168/316.492 ms. Neither isolated feature demonstrates substantial end-to-end benefit.

Subdiv five cells all positive route evidence and exact compared fingerprints: 25 HIT, 25 retained asset identity REUSE, 30 STORE, 100 normal fingerprint observations across 10 CHECK lanes. Warm coarse/fine level updates L4 12.40/26.59 -> 9.37/24.37 ms; L7 265.67/965.55 -> 261.04/964.20 ms. Entry speed broadly unchanged.

Normals five cells all positive route evidence and matching channels/post-stitch normal fingerprints across 20 CHECK lanes, 200 normal fingerprint observations. Same-binary scalar baseline vs both automatic (topology and S08 sample cache explicitly disabled for isolation):
| Level | Enter ms | Fine update ms |
|---|---|---|
| L4 | 24.065 -> 24.214 | 26.759 -> 26.638 |
| L5 | 75.101 -> 74.177 | 77.171 -> 76.428 |
| L6 | 260.209 -> 35.004 | 264.367 -> 37.748 |
| L7 | 1004.755 -> 149.936 | 972.672 -> 126.999 |
L7 coarse update 265.298 -> 37.458 ms. Grain-only L7 enter 145.086 ms; rows-only 990.849 ms. Strong gain primarily scheduling, not reduced scratch alone. L7 combined entry ~6.70x, fine update ~7.66x. L7 exit 315.86 -> 321.49 ms, not improved. Ten warm observations per route, fixed order, no GPU/RSS or UI FPS certificate. Separate earlier build's L7 Word-default total 1177.170 ms versus current 286.931 ms (observational cross-build comparison, not a paired attribution). Retain automatic candidate scheduling and row scratch in experimental cumulative track. Do not label release PASS or change independent oracle.

## Next
Current separate source 1d84c5a802e797087778054271be10ad3c8e02eb standalone CI 48771058264 PASS. Native scratch A/B still required; prioritize -ScratchOperationalOnly. Keep previous tested branch pinned. Localize L4 layer_hash drift with complete grid evidence; existing S03 protected fallback and STAGED persistence gate remain open. No promotion of regional authority.