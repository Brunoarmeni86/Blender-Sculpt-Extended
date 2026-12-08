# STABLE01 RC2 first-divergence review

Pinned release source `61f75664c6f5a0e493cdeabbb27dc3dc2771c34d`, installed binary SHA256 `06ab13487a8b6a74604e88d7b6cd16e507096373672ad713756160b7f4741afa`. Input evidence is the original RC2 shadow campaign `PERF06_F20_NATIVE_20261208_132056`, ordinary and protected Full Direct controls.

## The interior divergence precedes stitching

Joined the third-commit native tangent and forward replay rows to changed samples in the raw AFTER_SAVE/REOPEN surfaces by grid and offset. The independent detached evaluator also found the same strict-interior count immediately after publication. Its strict-interior loop calls the native final-point evaluator directly, without seam stitching.

| Evidence | Ordinary | Protected |
| --- | ---: | ---: |
| Reopen position residuals | 45 | 36 |
| Strict-interior residuals | 21 | 8 |
| Strict-interior residuals also present in native forward replay | 21 | 8 |
| Strict-interior residuals also differing in staged versus reference tangent solve | 1 | 1 |
| Interior samples with an exact result from at least one existing alternative inverse candidate | 10/21 | 2/8 |

The pre-publication detached witness already reports 45/36 target changes at the third commit, before any master store. The forward replay on the strict-interior sites composes base and layer displacements in native order, applies the tangent frame in float32 and adds the limit position. This isolates an existing discrepancy in representing and replaying the staged target. The overlap rules out the fast-vs-reference tangent difference as the sole explanation. It leaves the precise split between float storage rounding, layer composition, and the final transform/add unresolved. Per-stage boundary attribution is still open. The existing bounded alternative probes leave 11/21 and 6/8 interior sites without an exact candidate. Expanding solver scope or accepting tolerance would not establish an exact publication contract.

## Targeted native replay

The supplied `rc2_first_divergence.py` runs the existing native CHECK and two REOPEN processes on the same Full Direct fixture bytes, regenerates the same raw comparison and records the D4 trace with its footer. It runs both fixture families with the original flags, with the fast tangent solver disabled, and with KEEP_CCG/DEFER_SYNC disabled. Captured original edited surfaces are compared after each stroke so downstream stroke input changes remain visible. Exactness after immediate rebuild must be interpreted together with EDITED versus AFTER, since the drift may simply move to the commit boundary.

The managed session received Windows `0xC0000022` starting the executable, including for `--version`. The targeted native arms therefore remain unmeasured. Python syntax checks passed. The pinned checkout and binary are required by the replay script.

## D4 diagnostic fix

The previous runner enabled the batch probe without assigning `BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539`. The native writer then fails before opening a file. On MSVC 2022, a standalone execution reproduced the exact warning with the variable unset and wrote one record plus `END,1` when the variable pointed to a writable file. The audit branch assigns a separate path per enabled native subprocess in commit [dd033896e2f9](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/commit/dd033896e2f9942861677bfaf76c9848a7ae8322). The campaign runner's self-test passes with that change. Full Blender D4 events remain to be collected.

The original RC2 runtime and release branch retain the pinned build. This investigation changes neither the numerical gate nor publication authority.
