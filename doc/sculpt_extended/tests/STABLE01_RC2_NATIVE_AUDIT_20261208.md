# STABLE01 RC2 cumulative native validation

8 December 2026. Release build `61f75664c6f5a0e493cdeabbb27dc3dc2771c34d`, Blender 5.2.3 LTS, Visual Studio 2022. Installed executable SHA256 `06ab13487a8b6a74604e88d7b6cd16e507096373672ad713756160b7f4741afa`. The three campaigns used the same installed executable. The retry used Blender's bundled Python 3.13.13 and NumPy 2.3.4. The earlier dependency failure and successful incremental INSTALL are recorded in the [preflight report](STABLE01_RC2_NATIVE_PREFLIGHT_20261208.md).

## Execution and numerical status

| Suite | Configurations with native results | Hard invariants | Pilot exit | Canonical oracle |
| --- | ---: | ---: | ---: | ---: |
| `stable01-rc2-shadow` | 11/11 | 11/11 | 2 in 11/11 | EXACT in 11/11 |
| `stable01-rc1b-audit` | 19/19 | 19/19 | 2 in 19/19 | EXACT in 19/19 |
| `stable01-xperf-audit` | 12/12 | 12/12 | 2 in 12/12 | EXACT in 12/12 |

All 42 pilots produced reports and passed the hard invariants. Each STAGED lifecycle reported the same failed invariant, `Level cycle changed surface hash`. The pilot requires a complete lifecycle for exit 0. In this build, `numeric_acceptance` is written as `false` by design. The lifecycle failure and the bitwise differences below are direct evidence of the remaining parity gap. The canonical oracle has a narrower scope and remains exact. Its publication readiness is `BLOCKED` in 42/42, with live binding unadmitted and the normal queue incompletely covered.

## Fixture identity

Recomputed the SHA256 of each actual `factory_layer.blend`. Pairing holds within each suite and fixture family. Current and baseline suite hashes differ. Cross-commit findings below compare separate observations.

| Suite | Ordinary | Protected |
| --- | --- | --- |
| RC2 shadow | `491dc9de58f53c147daa27e0890c77b15bf8a3bcf0f1a844bb976128087280c5` | `2a0ef52ed96ede394fb9ac6ccaec957f29abadb99bf52f69554c76dbb6078fcb` |
| RC1B audit on RC2 | `fe78cabab33414078277bf8e4e3d4e5d643bf0bcd24ebf910b2e19ce155e1dcc` | `4195012b3fe73bfc9e88d6426da2925da84feddae98d5718a8020f2a0cefacd6` |
| XPERF audit on RC2 | `c925b50f8471fca1fcd4433e52d71fb36ef5d447ea767c637945669b719935dc` | `af245781e6197151a81a08d8a72da06ad97a06c22d09c39171d6af9d1f13f31b` |

## Native solver exercise

Direct STAGED CHECK log counts. Full reconstructions sum the logged full perturbation probes and full trials. Frame cache stayed off and fast tangent stayed on throughout this suite. Native flag files matched the intended analytic, acceptance shadow, coupled and sparse selections.

| RC2 configuration | Full reconstructions, ordinary / protected | Regional probes, ordinary / protected | Numerical probes avoided, ordinary / protected |
| --- | ---: | ---: | ---: |
| Full | 69 / 69 | 0 / 0 | 0 / 0 |
| Analytic First | 17 / 16 | 18 / 12 | 36 / 42 |
| Acceptance Shadow | 17 / 16 | 18 / 12 | 36 / 42 |
| Coupled | 20 / 22 | 48 / 60 | 60 / 48 |
| Coupled Sparse | 20 / 22 | 48 / 60 | 60 / 48 |
| S03 Protection | — / 69 | — / 0 | — / 0 |

- **Coupled.** Each coupled lane selected nine groups of four writers and exercised 12 Jacobian columns. The ordinary and protected fixtures recorded 14 and 15 completed wide trials per lane, with six and five trials passing the full improvement/rejection gate. Actual retained private group results were six and five per lane. Remaining attempts logged rollback, and the final combined solve also had one ordinary and two protected `NO_COMPATIBLE_LANES` results per coupled variant.
- **Acceptance and raw coverage.** Six shadow-enabled cells produced 54 witnesses, all `joint_exact=1`. The ordered audit tied each raw/scope/closure witness to its analytic trial and checked its outcome. Thirty-one were exact acceptances and 23 exact rejections. All scanned 93,636 reference slots. The 18 two-writer trials matched mask `3/3`, and the 36 four-writer trials matched `15/15`. Zero outside-region raw dependencies and zero regional/full position mismatches or changes in the complement were observed. The independent enumeration of the six seam stages matched the local closure on all 54 trials. The log reports aggregate six-stage equality and the per-writer mask, with individual addresses and per-stage membership left unprinted.
- **Owner and PBVH.** All 54 scopes reported `LOCAL_MATCH`, owner epoch 1, view 2 ordinary or 3 protected, and no exhausted revisions. The native gate checks PBVH channel clocks, CCG identity/layout, ChangeSet and private float32 payload. The log exposes the match result and exhaustion flag. It leaves individual channel clock values unprinted.
- **Sparse.** There were 17 ordinary and 19 protected `PROPOSED` rows, all with 12 columns, 24–80 nonzeros, zero logged dense fallbacks and zero observed factorization reuses. The coupled and coupled-sparse pairs matched all 72 raw surface snapshots per fixture, 144 total. All eight non-S03 pairs in this suite matched all 72 snapshots each, including captured masks and hide bytes. Coupled and sparse changed private solver outcomes and work counts without changing these captured surfaces. All witnesses had zero publication authority and zero master stores.

These solver counters quantify work. They provide no timing claim for whole sculpting. Shadow witness scans add work and were outside the counted full reconstruction total.

## Protection and RC2-D reconstruction

The protected STAGED route passed the fixture protection checks in all protected cells. In both the RC2-shadow and RC1B audit S03 lanes, all six repair trials were accepted on scratch, three GLOBAL and three REJECT. Each saw 74 protected samples and two changed protected legacy samples, with zero repaired protected changes and zero changes to other previously exact samples. S03 also made the GLOBAL and REJECT fixture protection gates exact. The protected Full controls without S03 still exhibited the known GLOBAL/REJECT discrepancy.

Direct comparisons of raw surface snapshots showed exact Undo, Redo and before/after-save positions, masks and hide across the 126 observed routes. The separate captured-channel hashes, including the layer data and protection data, matched at save, reopen and second reopen across all 126 routes. The STAGED level roundtrip and first reopen reconstruct different positions from the live/saved surface.

| RC2-D boundary | Ordinary | Protected |
| --- | ---: | ---: |
| STAGED samples changed on level cycle and reopen | 45 | 36 |
| Maximum position residual | 9.3314e-10 | 9.3178e-10 |
| Residuals on protected samples or outside the stroke support | 0 | 0 |
| Different bits between fine and reopen, or between two reopens | 0 | 0 |

All 11 STAGED RC2-D routes classify as `SHARED_DETERMINISTIC_RECONSTRUCTION_DRIFT`, with exactly the same residual support and bits at fine and reopen. All 22 GLOBAL/REJECT routes classify as `OBSERVED_EXACT_BOUNDARIES` within their own reconstruction lifecycle. Their per-route lifecycle result is independent from the legacy protection discrepancy during commit. The reconstruction signature locates the failing boundary in re-evaluation after the STAGED commit. The responsible runtime operation remains open.

## Cumulative regression evidence

On `e3cddefaa7d8379091acf442199ddda156a9d47e`, all 31 baseline cells exhibit the same numerical outcome and lifecycle residual ranges in their own fixture families. The 19-cell RC1B audit and the 12-cell XPERF audit reproduced every inspected STAGED full and regional solver count per corresponding configuration. RC1B means remain 69 full, 30.50 regional, 20.25 prefilter and 16.75 analytic-first full reconstructions. The 25/36 analytic-first acceptances and 150 avoided numerical probes also recur. Geometry residual counts remain 43–45 ordinary and 34–36 protected for RC1B, and 45/36 for XPERF, on both binaries.

All 10 XPERF experimental lanes exercised their requested diagnostics and matched all 72 surface snapshots per comparison with their same-fixture Full control. STAGED logs report 14 exact PBVH-bound verifications, 12 word-clear executions, 12 matching journal replays and six journal layout skips, plus 416 topology observations. The matrix uses regular quad fixtures at L4. Performance, broader topology coverage and bake parity remain open.

All 126 native CHECK stderr logs contain a Wintab initialization warning. All 42 STAGED CHECK logs also report `T1539 D4 sidecar write failed`. The native processes produced the geometry and in-log witnesses used here. Evidence from that sidecar is unavailable.

## Deliverables and certification

The native archive `STABLE01_RC2_NATIVE_20261208_132055_017.zip` passed CRC verification across 9,816 entries. SHA256 `75696f045178c6773166493554a0b53cbfcc87a4f0341783be15fa38757a2336`. It contains the incremental build trace as the first-attempt ZIP and the three separate campaigns. This review includes fixture rehashes, ordered native scope witnesses, bitwise surface comparisons and replay of the RC2-D residual comparison.

RC2 has a verified Release build and complete shadow exercise. Full STAGED lifecycle parity and live publication admission remain blocked. Global acceptance, union and combined oracles remain required. No runtime correction, default change or promotion was made in this validation.
