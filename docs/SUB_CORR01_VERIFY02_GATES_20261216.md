# SUB-CORR01 VERIFY02 — fixture-gated native verification

This checkpoint follows the Windows native BUILD01/BUILD02/STARTUP01 success for `b169dcfd0704` and the user-reported VERIFY01 results (ordinary L1→L2 and save/reopen PASS). The previous VERIFY01 Python test was fixed by saving `object_name = ob.name` before `bpy.ops.wm.open_mainfile`; never dereference an old RNA handle after reload.

## Scope and acceptance gates

VERIFY02 must use a **genuine** compensated Multires fixture. An ordinary Multires mesh cannot stand in for High/Axis/Low correction storage. Until that fixture is identified and its native admission is observed, V03–V05 remain NOT_RUN.

1. **Fixture qualification:** record absolute blend path, object and Multires modifier names, correction-stage marker read from the native data, Blender commit, and baseline total/sculpt levels. A user-defined property named `correction_stage_present` is not proof of actual native storage.
2. **Fail-closed:** request subdivision via the same operator/context used in production; verify the operation explicitly rejects pending the correction-aware rebase. An unrelated context error or crash is FAIL, not successful fail-closed.
3. **Rollback:** compare pre/post base topology (vertex coordinates, edge pairs, polygon loops), modifier levels, layer inventory, and **native** correction pages byte-for-byte; repeat after save/reopen where supported. Python RNA-only comparisons are partial and must not be reported as proof of High/Axis/Low preservation.
4. **Ownership:** native instrumentation must compare original vs detached master, MDisps, and High/Axis/Low page addresses, with page-content hashes and per-page ownership. Unmodified pages may be shared only if proven immutable and protected by lifetime guarantees. Ensure destructor paths do not free original allocations.
5. **Undo/Redo:** use an interactive/native undo harness; ensure rejected operation introduces no undo-visible state change, then check successful ordinary multires as control.

## Instrumentation points (proposed; not yet implemented)

- At compensated admission: log immutable fixture identity and correction-stage status.
- After detached candidate construction: log counts, page ownership, alias classification and content hashes.
- Before returning fail-closed: assert original mesh/master and layer pages unchanged, with zero publish events.
- At teardown: verify detached candidate destruction cannot release live-owned pointers.

Use an opt-in diagnostic switch, avoid storing raw addresses in public reports, and make any failed invariant terminate the test with nonzero exit status. Avoid creating a test fixture by toggling a marker alone.

## Native execution

Use the verified installed executable:
`C:\BlenderDev\SYMFINAL01_20261215_000742_801_3723132a7eff\install_SUB_CORR01_VERIFY01\blender.exe`

Do **not** use `build\bin\Release\blender.exe` directly: its private `blender.crt` assembly is absent and it fails Windows SideBySide activation. The installed copy has passed `--background --factory-startup --version`.

## Current evidence

| Check | Status | Evidence |
| --- | --- | --- |
| Native compile/link | PASS | User-provided Windows output |
| Installed Blender startup | PASS | Version output reports `b169dcfd0704`, exit 0 |
| Ordinary subdivision L1→L2 | PASS (user-reported) | VERIFY01 console: 100 base vertices, 2 levels |
| Ordinary save/reopen | PASS (user-reported) | User's subsequent VERIFY01 report, after Python RNA fix |
| Compensated fail-closed | NOT_RUN | No qualified native fixture |
| Detached ownership and alias checks | NOT_RUN | No native instrumentation output |
| Compensated rollback | NOT_RUN | No qualified fixture or native hashes |
| Compensated undo/redo | NOT_RUN | No native harness |

## Implementation order

A. Qualify an existing compensated .blend and identify its real native correction data without mutating it.

B. Introduce read-only instrumentation behind a debug flag; validate no-alias and rollback checks on the fixture.

C. Run native VERIFY02 and archive structured report and hashes.

D. Only then implement correction-aware rebase and atomic publication, in small separately reviewed commits.

**Safety:** preserve all SYMFINAL01, PERF, and previous installations. No destructive cleanup or source reset.
