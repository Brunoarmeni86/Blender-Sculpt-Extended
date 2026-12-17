# BC2 E01-B — L5 R1 preliminary checkpoint (2026-12-17)

Source: user-pasted console output from E01-BC RETRY01, first four L5 runs. Final archive and R2/R3 pending. Build expected 28ef5e143fea, LionSculpt ten layers, L4→L5. Previous numerical checkpoint: BC2_E01_A2_NUMERICAL_VALIDATION_20261217.md.

| Mode | Operator s | Child wall s | Initial free RAM GiB | Minimum free RAM GiB | Bitwise /24 | Topology match |
|---|---:|---:|---:|---:|---:|---|
| DEFAULT | 7.7962477 | 209.4188294 | 23.79 | 18.37966 | 24 | true |
| OFF | 33.8115998 | 196.0740272 | 23.78 | 13.13329 | 0 | true |
| OFF_V06 | 34.0002653 | 171.0206821 | 23.66 | 15.26069 | 24 | true |
| DEFAULT_NO_V06 | 48.6271680 | 313.1144667 | 23.54 | 17.29371 | 0 | true |

All four runs report exit 0, 12 surfaces, no timeout/memory/disk abort, pass=true. 96 comparisons, 2,071,315,008 scalar components including reference self-comparison. DEFAULT/OFF_V06 agreement: 517,828,752 components, zero residuals. Topology match is relative to DEFAULT_R1.

| Mode | Property | Max abs | RMS | Changed components |
|---|---|---:|---:|---:|
| OFF | co | 4.76837158203125e-7 | 8.36120479760344e-11 | 281 |
| OFF | normal | 0.005145013332366943 | 9.619736178404523e-7 | 2594 |
| DEFAULT_NO_V06 | co | 4.172325134277344e-7 | 9.529269097983295e-11 | 346 |
| DEFAULT_NO_V06 | normal | 0.012486934661865234 | 2.3621750533171842e-6 | 3196 |

Each mode/property covers 258,914,376 components. DEFAULT and OFF_V06 zero for both properties.

## Significant preliminary finding

DEFAULT operator speedup 4.34x versus OFF (76.94% reduction). DEFAULT_NO_V06 is 6.24x slower than DEFAULT and 1.44x slower than OFF. At L4 R1 the corresponding V06-enabled optimized-path speedup was 1.39x (3.606/2.592 s). This suggests resolution-dependent interaction between V06 and the other optimizations, not yet a demonstrated causal mechanism. R2/R3 required to distinguish persistent effect from timing variability. Do not equate operator speedup with end-to-end wall time; DEFAULT child wall time is longer than OFF in R1. RAM availability is system-wide, not per-process peak.

Keep current default policy and running campaign unchanged. Non-V06 residual acceptance remains open; normal differences are scalar components, not angular errors. L5 gate pending 8 runs, L6 pending, source integrity final gate pending. No C++ changes, no clean release certification. Final report should supersede this preliminary checkpoint without discarding R1 anomaly.
