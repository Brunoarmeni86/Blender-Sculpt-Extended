# BC2 E01-B complete / E01-C R1 checkpoint — 2026-12-17

Evidence: user-supplied console transcript Testo incollato(20261217-130311).txt, 549 lines. Final campaign ZIP pending. Supersedes the preliminary timing interpretation in BC2_E01_B_L5_R1_PRELIMINARY_20261217.md (70a7f44619e6f53ec29f1503d02b97cdfea4277f), preserving all observations.

## L5 completed

| Mode | R1 s | R2 s | R3 s | Median s | Bitwise /72 |
|---|---:|---:|---:|---:|---:|
| DEFAULT | 7.796248 | 7.742203 | 7.682349 | 7.742203 | 72 |
| OFF | 33.811600 | 117.118138 | 33.806178 | 33.811600 | 4 |
| OFF_V06 | 34.000265 | 33.987062 | 33.879658 | 33.987062 | 72 |
| DEFAULT_NO_V06 | 48.627168 | 10.881986 | 10.825404 | 10.881986 | 0 |

L5_PASS printed; 12/12 runs, 144 surfaces, 288 comparisons, 6,213,945,024 scalar components including reference self-comparison. All topology matches, no aborts or nonzero exits. V06-enabled 144/144 exact. DEFAULT/OFF median speedup 4.37x, 77.1% time reduction. DEFAULT_NO_V06/DEFAULT median 1.41x, 28.9% reduction. R1 6.24x V06 effect is not representative; preserve anomalous 48.627 s and OFF R2 117.118 s. No causal mechanism established.

Maximum observed L5 component residuals: OFF coordinates 4.76837158203125e-7, normals 0.009013116359710693; DEFAULT_NO_V06 coordinates 4.172325134277344e-7, normals 0.012486934661865234. V06-enabled zero.

## L6 first round

| Mode | Operator s | Child wall s | Initial free RAM GiB | Minimum free RAM GiB | Bitwise /24 |
|---|---:|---:|---:|---:|---:|
| DEFAULT | 29.0329604 | 575.3858025 | 23.51 | 11.094910 | 24 |
| OFF | 120.9794917 | 742.5268188 | 23.46 | 6.009659 | 0 |
| OFF_V06 | 121.2074862 | 679.6796968 | 23.54 | 5.810032 | 24 |
| DEFAULT_NO_V06 | 39.9002897 | 589.1955206 | 23.52 | 10.834938 | 0 |

4/12 completed, 48 surfaces, 96 comparisons, 8,285,258,304 scalar components. All topology matches and exit 0, no aborts. DEFAULT/OFF_V06 exact agreement over 2,071,314,576 components. OFF max coordinate 9.5367431640625e-7, normal 0.021557211875915527; DEFAULT_NO_V06 max coordinate 2.980232238769531e-7, normal 0.012071967124938965. Normal differences are component differences, not angular errors.

L6 R1 operator speedup 4.17x vs OFF, 76.0% reduction. V06 optimized-path speedup 1.37x. System free RAM drop DEFAULT 12.42 GiB vs OFF 17.45 GiB; not per-process peak. All modes completed within existing resource guards; no reason to remove them now.

## Scaling and remaining gates

L4 median 4.45x; L5 median 4.37x; L6 R1 4.17x. Approximately 16x vertex-count increase from L4 to L6. OFF is internal BSE flag-disabled baseline, not official Blender. Operator timings not end-to-end speedup. 28/36 subdivision runs across E01-A/B/C complete. L6 OFF R2 started, eight L6 runs pending. Final archive and source integrity gate pending; non-V06 residual acceptance remains open. E02 persistence, E03 HR Mask/Hidden, F01 Undo/Redo, RNA01 and clean build remain open. No source changes. Keep current defaults and running campaign unchanged.
