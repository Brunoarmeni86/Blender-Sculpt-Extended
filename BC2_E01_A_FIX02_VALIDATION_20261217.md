# BC2 E01-A FIX02 — 2026-12-17

Evidence: E01_FIX02_20261217_110426_REPORT.zip, SHA256 ed2f5138e95cdddf53b050982eb68f8e7a5914ae1f648b2a68d6cfee3f98183b. Gate, performance and twelve worker JSON records inspected directly. Source build 28ef5e143fea; LionSculpt / WildAnimal.005, L3→L4, ten legacy layers. Previous checkpoint: BC2_FINAL_VALIDATION_C06_D01_20261217.md.

Execution gate PASS 12/12, 144 evaluated surfaces, 288 coordinate/normal arrays recorded. Each surface has 1,798,018 vertices, 1,798,016 faces and 7,192,064 corners. Source SHA256 unchanged: 95DA1AAAEE64B0610C358613DC13E3F1695C9FE857CB2963550C1D00E41D56CA.

## Performance

| Mode | Operator seconds R1/R2/R3 | Median s | Mean s | Peak working MiB | Peak private MiB |
|---|---|---:|---:|---:|---:|
| DEFAULT | 2.592/9.669/2.630 | 2.630 | 4.964 | 1859.83 | 1949.84 |
| OFF | 12.164/11.704/11.464 | 11.704 | 11.777 | 2681.37 | 2767.57 |
| OFF_V06 | 11.633/11.711/11.464 | 11.633 | 11.603 | 2959.48 | 3050.57 |
| DEFAULT_NO_V06 | 3.606/3.393/3.425 | 3.425 | 3.475 | 1774.68 | 1868.07 |

DEFAULT median speedup 4.45x vs OFF, 77.5% time reduction, 30.6% lower sampled peak working set and 29.5% lower sampled peak private bytes. Retain DEFAULT R2 outlier; only three repetitions. V06 median speedup 1.30x in optimized configuration. Peaks include evaluation, not isolated subdivision.

## Numerical hash evidence

Each run records BASE, ten isolated layer surfaces and ORIGINAL_STACK; twelve distinct coordinate hashes per run. DEFAULT R1 is reference. DEFAULT R1/R2/R3 and OFF_V06 R1/R2/R3 each match all 24 coordinate/normal hashes. All six OFF and DEFAULT_NO_V06 runs match 0/24 against reference. This establishes observed cross-configuration bitwise hash agreement with V06 enabled, not general determinism or numerical failure without V06. Keep V06 enabled by default.

## Policy and runner

Native policy explicitly defaults 17 admitted flags V01–V10 to on; absent means native default, explicit 1 enables, any other explicit value disables. DEFAULT clears subdivision prefix; OFF sets all 17 to 0; OFF_V06 additionally sets GRID_OWNER_V06=1; DEFAULT_NO_V06 sets only GRID_OWNER_V06=0. Diagnostics and experiments remain opt-in. FIX01 process handle and async output capture addressed null exit code; FIX02 Int64 counters address overflow above 2 GiB. FIX02 completed all twelve runs.

## Open gates

ExecutionPass=true; NumericalComparisonComplete=false; PersistenceCertified=false. Raw NPY arrays remain on local Windows machine, not in ZIP. E01-A2 must calculate max absolute and RMS differences for mismatching hashes using bounded chunks; compare topology connectivity separately (counts alone are insufficient). E01-B L4→L5 and E01-C L5→L6: four modes, three repetitions each, conditional on correctness and memory. Use progressive comparisons to bound disk usage. E02 save/reopen, HR Mask/Hidden, interactive Undo/Redo and RNA01 remain open. No L7. No source changes or new build justified by this report alone. Clean release not yet certified.
