# UNDO-META01 A08 FIX02: Python no-Undo ownership

Source candidate: 5103ddb23b7cf1b271716b0475403193c2e33535.

BUILD06 compiled the previous A08 candidate. VALIDATION01 reproduced an orphaned
Sculpt pending step after the default Python Mask Flood Fill, while explicit
Python Undo and the group transaction checks passed.

FIX02 tracks the outer no-Undo call only when the stack starts without a pending
step. Sculpt captures opened within it defer redo retirement. A terminal return
releases its still-pending Sculpt capture; a running modal operation keeps it.
Metadata confirmation in that scope releases its capture rather than forcing a
nested publication. A normal interactive or explicit Python Undo call retains
its native publication protocol. The first-stroke anchor is suppressed only
inside that same scope.

The dedicated native workflow builds the exact candidate and runs both existing
GUI checkpoint fixtures, including a log assertion that Mask Flood Fill leaves
no Sculpt pending step. Linux is a compile and regression gate; Windows and the
full multires Undo/Redo campaign still require native qualification.
No successful native build or test is claimed by this document.

The cancellation releases undo storage, not the already applied live edit.
Retaining redo storage is not a guarantee that a historical redo remains
semantically applicable after an intentionally unrecorded mutation.

## 2026-12-18 — BUILD07 Windows qualification checkpoint

Exact build target: `0a12aa19a3959619cca4662fe0da91bacdfc8ef7`.
Reuse the BUILD06 source/build directories under `C:\BlenderDev\R08_GLOBAL_FRAME_V01`
and create a separate timestamped installation and report directory.

| Gate | Status |
| --- | --- |
| FIX02 implementation | Published |
| Exact source checkout | Passed in local preflight |
| Runtime LFS asset SHA256 checks | Passed outside tests/files/ |
| Remote LFS | HTTP 404; unresolved |
| CMake configuration and generation | Passed (35.1 s generation) |
| MSBuild ZERO_CHECK | Failed, MSB8066 |
| Native C++ build, install, smoke | Pending |
| FIX02 functional qualification | Pending |

The remote LFS object 11e6bad45e9c6d46a68f5d935b7af8b7d32bef3beab88e40472a4fad0326d67a
was unavailable. Local recovery left test fixtures with hash mismatches,
including USD volume-data fluid_noise_0015 through 0019.vdb.
The Windows build preflight excludes tests/files/ only, verifies remaining
LFS payloads, and disables WITH_GTESTS. This is not full repository LFS
qualification. WITH_TESTS was reported unused and is removed from the next
configuration.

PowerShell Stop handling initially treated CMake stderr warnings as fatal;
the revised runner logs warnings and checks native exit codes.
MSBuild subsequently failed in ZERO_CHECK: CMake reported the source directory
missing during automatic regeneration, despite successful explicit configuration.
The underlying cause is not established.

Next attempt: explicitly configure with CMAKE_SUPPRESS_REGENERATION=ON,
WITH_GTESTS=OFF and -UWITH_TESTS, then build Release with eight parallel jobs
from the existing build directory. Preserve the cache and previous installs.
Verify the executable build hash and SHA256 after installation.
This workaround has not yet been validated. Explicit configuration is required
before subsequent builds while automatic regeneration is suppressed.

Windows is the current qualification priority. Linux workflow cancellation
was requested but is not confirmed here.

### Acceptance gates after successful native smoke

- V01: default Python calls leave no orphan Sculpt capture.
- V02: explicit Python Undo publishes correctly.
- V03: group operations, explicit Undo/Redo, independent visibility state.
- V04: MemFile late-failure integrity.
- V05: redo storage retention and separate semantic applicability checks.
- V06: nested and modal ownership boundaries.
- V07: interactive Sculpt operations.
- V08: duplicate history entries and regression checks.

Record actual process exit codes and fixture markers; do not infer success
from a missing exit code. The earlier FIX01 report is diagnostic baseline,
not evidence of FIX02 correctness. No additional C++ changes are planned
before native validation unless compilation exposes a source defect.
