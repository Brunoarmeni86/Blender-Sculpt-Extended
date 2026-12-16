# SUB-CORR02 LOW02 — native integration checkpoint

Branch: `fix/sub-corr01-bc-preflight`.

## What exists

- Corrected High source witness: native subdivision evaluator, detached, no publication.
- Axis-only candidate: opt-in, tangent-Z, detached, no publication.
- Low02: opt-in independent sparse residual reconstruction and finite/identity checks, **not** a geometric surface.
- LOW01: diagnostic MRGEO03 High/Axis/Low comparison script and synthetic tests.
- Fail-closed compensated subdivision remains mandatory.

## Execute static checks

From the repository root:

```powershell
python -B doc/sculpt_extended/tests/sub_corr01_preflight_contract.py
python -B doc/sculpt_extended/tests/test_sub_corr02_low02_source_contract.py
python -B doc/sculpt_extended/tests/test_sub_corr02_low01_surface_gate.py
```

These checks do not prove a native build or compensated correctness.

## Native test sequence

1. Confirm `git rev-parse HEAD`, clean worktree and CMakeCache source directory.
2. Build `bf_blenkernel`, then `blender`; run the installed Blender executable.
3. Identify a genuine compensated fixture with native Axis and Low records.
4. Set `BLENDER_SUBCORR_VERIFY02_TRACE=1` and `BLENDER_SUBCORR_LOW_CANDIDATE_PROBE=1` only for this fixture.
5. Check `[SUBCORR02_LOW_CANDIDATE]` for `valid=1`, expected nonzero sample count, finite norms and `native_surface=0 published=0`.
6. Confirm the compensated operation refuses publication, original MDisps and correction pages remain bitwise unchanged, and save/reopen does not mutate them.
7. Do not feed LOW01 comparison with three copies of the same High surface. High/Axis/Low must be independently exported from actual native evaluation, with persistent corner mapping checked separately.

## Next implementation gate

Low is an independent residual domain. It must not be added directly to tangent MDisps or passed to the ordinary unit-layer evaluator. Before producing a Low world-space surface, identify the native evaluator's correction-domain frame and conversion semantics; then implement a detached geometric evaluation with explicit grid identity, seam and preservation checks. No atomic publication or Undo/Redo integration until these native gates pass.
