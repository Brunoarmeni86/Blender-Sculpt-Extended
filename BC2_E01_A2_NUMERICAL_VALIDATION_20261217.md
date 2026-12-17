# BC2 E01-A2 — numerical validation, 2026-12-17

Continuation of BC2_E01_A_FIX02_VALIDATION_20261217.md (182f95ff1b9c3d3d414ff4c8507dc7b1c188e8a0).

Evidence archive inspected: E01_A2_20261217_113612_REPORT.zip.
SHA256: 7e1b28a55721dcd2c536db3ccbc1f132c4a7eb6ef357f4279f128a18e9811144.
Archive contains compare.py, comparisons.json, execution.log and gate.json. Raw NPY files remain local; this record transcribes the native runner's gate, not an independent rerun of the arrays.

Build 28ef5e143fea; LionSculpt / WildAnimal.005; L3→L4; ten Sculpt Layers; reference DEFAULT_R1. 288/288 comparisons, 288 verified array files, 1,553,487,552 scalar components (including reference self-comparison). comparison_complete=true; v06_bitwise_pass=true; zero V06 bitwise errors.

| Mode | Property | Bitwise matches /36 | Max absolute | Global RMS | Changed components |
|---|---|---:|---:|---:|---:|
| DEFAULT | co | 36 | 0 | 0 | 0 |
| DEFAULT | normal | 36 | 0 | 0 | 0 |
| OFF | co | 0 | 1.9073486328125e-6 | 4.668818770785662e-10 | 2792 |
| OFF | normal | 0 | 0.005094587802886963 | 1.9370167913730755e-6 | 23712 |
| OFF_V06 | co | 36 | 0 | 0 | 0 |
| OFF_V06 | normal | 36 | 0 | 0 | 0 |
| DEFAULT_NO_V06 | co | 0 | 1.0728836059570312e-6 | 2.361185760428166e-10 | 2847 |
| DEFAULT_NO_V06 | normal | 0 | 0.004968881607055664 | 1.5250256233410194e-6 | 24758 |

Each mode/property covers 194,185,944 components. Normal residuals are scalar component differences, not angular errors. Non-V06 residual acceptance remains REVIEW_REQUIRED; small global RMS does not establish local correctness. V06-enabled configurations show exact agreement on this fixture; retain current default policy pending higher-level checks. No C++ change required by this evidence alone.

## Next gates

- E01-B L4→L5 and E01-C L5→L6: four configurations, three repetitions each; progressive bounded-memory comparisons, source integrity, connectivity hashes, stop on V06 mismatch; L6 conditional on RAM/disk and L5 results.
- E02 save/reopen persistence; E03 HR Mask/Hidden; F01 interactive Undo/Redo; RNA01 startup diagnostic classification.
- evaluated_topology_connectivity_certified=false; persistence_certified=false. Clean build/release not yet certified. No L7 campaign planned.
