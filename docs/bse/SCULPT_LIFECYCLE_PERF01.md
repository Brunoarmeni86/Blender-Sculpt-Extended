# SCULPT-LIFECYCLE-PERF01 / PERF09C-C1B

Base: ef0be9876ca73d24fa7095eae109bed5062d27a9. Separate from SUBCORR04; no bypass of publication or ownership guards.

## Observations (Windows FIX01, single successful smoke)
LionSculpt_B3, WildAnimal.005, total level 6: first Sculpt exit 70.379 s wall / 17.328 s process CPU; subsequent exits ~1.206 s; L6 evaluation 2.668 s, 28,768,256 polygons. First-exit density itself not independently established. Cause unqualified. PERF09B partial 53/84; compensated subdivision refused; no new Lion subdivision. V07–V10 activation not proven.

## Source audit ledger
| ID | Scope | Status / evidence |
|---|---|---|
| A01 | WM operator / undo | inspected wm_event_system.cc:1300, ed_undo.cc:179,746; background null undo stack skips push; actual stack unknown |
| A02 | Sculpt enter/exit | inspected sculpt_ops.cc:4832; unconditional geometry tag, session free, derived cache free, sync tag |
| A03 | Session | inspected paint.cc:2168; PBVH retirement then MEM_delete |
| A04 | Multires flush | inspected multires.cc:17591,19371; boundary/witness/recovery before clean fast path |
| A05 | Layers | pending |
| A06 | PBVH | partial paint.cc:2113, pbvh.cc:815; pixels_free and member teardown pending |
| A07 | CCG | partial subdiv_ccg.cc:2710; evaluator before owned cage |
| A08 | OpenSubdiv | partial subdiv.cc:381; CPU delete, GPU deferred retirement |
| A09 | Depsgraph | partial deg_eval.cc:351,421; task wait, serial remainder, empty tags fast path |
| A10 | MemFile | pending; conditional on undo stack |
| A11 | Allocator | pending |
| A12 | Scheduler | pending |
| A13 | File load | pending |
| A14 | GPU Draw | pending |
| A15 | CustomData | pending |
| A16 | Safety | object_modes.cc generic exit ignores bool; object_edit.cc mode_set_exec also ignores mode_set_ex result in non-toggle branch; audit full callers before patch |

Derived cache path object.cc:1729,1988,2052: second CCG update has clean/no-owned/no-eval fast paths; actual double publication not established. Mandatory discard on refusal is separate safety concern.

## Test sequence
B01 cold immediate exit vs explicit view-layer update vs evaluated mesh before exit; repeat >=3 in fresh processes. B02 saved Sculpt vs Object copy (save may change payload). B03 levels 3–6, 0/1/2/4/8 layers, clean/dirty channels. B04 undo absent/present, background/UI. B05 threads 1/2/4/8/16. B06 actual subdivision on eligible noncompensated fixtures, V07–V10 differential. B07 persistence, undo/redo, 50–100 transitions. Density targets 0.5/2/8/15/30M subject to memory. Preserve input SHA, record actual active object/levels, operator result, exit code, wall/CPU, memory, page faults and IO where observable. Separate diagnostics from clean timings.

Existing native logger: BLENDER_SCULPT_COLD_START_LOG; BLENDER_PP09_MEMORY_AUDIT=1 adds allocator counters and epoch. Logger mutex and per-event file open can perturb timing. Do not infer causality from missing scopes. No diagnostic fault injection or gate bypass.

## Acceptance
Identify dominant interval before optimization. Target first exit 3–5 s (aspirational), preserve subsequent ~1.21 s and all geometry/layer/mask/visibility/Face Set/Undo semantics. Compare independent payloads and geometry, not coordinates alone. Record blocked/not observable separately. No production qualification until native validation.
