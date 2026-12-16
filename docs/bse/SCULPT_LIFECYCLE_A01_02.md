# A01.2 / A16.1 — Mode operator and autosave
Base source ef0be9876ca73d24fa7095eae109bed5062d27a9.
- object_edit.cc:2048–2155: object_mode_set_exec ignores mode_set_ex failure in non-toggle and several toggle branches; returns FINISHED. It also checks WM_autosave_is_scheduled and synchronously invokes WM_autosave_write. This is outside the sculpt exit function.
- wm_files.cc:2333–2367: scheduled flag is direct field; autosave checks editor flush, flushes internal images, calls BLO_write_file with G_FILE_RECOVER_WRITE | G_FILE_COMPRESS, restarts timer, sets scheduled=!success.
- wm_files.cc:2395: timer clears flag then sets it on failed/deferred autosave; ordinary timer attempt skips saved file and checks undo compatibility. No evidence yet that background smoke reaches this timer or scheduled path.
- deg_eval.cc:460 onward: COPY_ON_EVAL, optional DYNAMIC_VISIBILITY, THREADED_EVALUATION, task pool free, single-thread remainder, tag clearing. Each stage needs separate timing if existing logs cannot localize delay.
## Next differential
Compare bpy.ops.object.mode_set(mode='OBJECT') vs bpy.ops.sculpt.sculptmode_toggle() in separate fresh processes with same active sculpt object. Record operator result and actual mode. Direct toggle avoids outer object_mode_set_exec autosave branch, but operator nesting/undo may differ; not proof of autosave alone. Inspect scheduled flag and autosave begin/end via native instrumentation if needed. Record process IO and page faults; do not disable recovery in production.
## Safety
Audit all mode_set_ex and generic exit callers before changing return contracts. Failed flush must retain pending data and not claim successful transition. No code change yet; no causal claim or native qualification.
