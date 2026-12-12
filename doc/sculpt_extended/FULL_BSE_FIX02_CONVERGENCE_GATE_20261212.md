# FIX02 — independent equivalence and convergence gate
Status: source inventory only; no native FP32 promotion or claim of release readiness.
Pin CLEAN FIX01 donor 78843a803fdeaddb81bf40a9f6030ca6a6d6391c (protected baseline and disjoint S03 scratch repair). Pin CLEAN FIX02 B3 donor 361abc4c6c830cef81088fc4953ddbbe53566430 (fix/stable01-clean-staged-equivalence). Cumulative comparison bac160f4f74a9bd48b90680311bd42cd18e7d1c5. The audit/t1534-t1537-fix02 branch is a different historical audit and must not be substituted. Exact installed CLEAN/FIX02 executable/fixture archive identity still requires local receipts.

## Verified five-file blob inventory
| Path | Donor blob | Convergence blob |
|---|---|---|
| BKE_multires_fp32_compensated.hh | 7f7a863d455a45865b6d488d854da17f61e636ba | same |
| BKE_multires_fp32_low_shadow.hh | f53ae490b87244ed89afc504528d48767d86a1d4 | dbff9c240f5968eb269bc522e0114b5a685664c6 |
| STABLE01_CLEAN_FIX02_FP32_FIRST.md | 1346e4d34b17e9620f6111fb3644edbf2f7de629 | same |
| Run-RC2-Float-Trace.ps1 | 0d061459091de3d64a44120592a1e29d75ab906b | same |
| rc2_float_replay.py | 86fbfc684ad1cebec11c73da5870c04f3a9a63ec | same |

Four identical files are evidence of recovery, not proof of complete branch equivalence. The differing Low shadow header must be audited function-by-function along with subdiv_eval.cc, multires.cc, ownership, strict FP compiler settings and the native test receipts. Never replace the cumulative file wholesale.

## Mandatory independent gate before release
- Identify actual local FIX02 executable hash/source and recover original FIX01/FIX02 archives and raw traces; do not infer native success from branch name.
- Replay exact original fixtures, protected and ordinary, using existing pinned launcher. Establish native Float64 reference, existing Float32/FMA and compensated Low candidates, including refused cases. No tolerance relaxation.
- Check every stage: complete writer and sample identity, exact original payload authority, High/Axis/Low composition, seams, signed strengths and protected channels. Local pointwise shadow agreement is not a full CCG reconstruction certificate.
- Compare independent full-surface candidate vs reference and target, including Undo/Redo, save/reopen, different Multires levels and multilayer fixture. Qualify actual Windows MSVC strict FP and FTZ/DAZ behavior.
- Profile representative L5-L7 without diagnostic atomic counters. No Float64 removal until qualified; maintain current precision fallback for uncovered domains.
- Keep installed CLEAN/FIX02 immutable; changes only in separately pinned candidate. Record all discrepancies, explicit refusals and unrun cases; integrate qualified changes with cumulative Q0-Q11, not a blind merge.

Reference: doc/sculpt_extended/tests/STABLE01_CLEAN_FIX02_FP32_FIRST.md. Existing B3 shadow is bounded diagnostic, not native production authorization.
