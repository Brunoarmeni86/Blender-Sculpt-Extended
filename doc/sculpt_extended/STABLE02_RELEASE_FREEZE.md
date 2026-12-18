# STABLE02 — Production Preview 1

Decision approved 2026-12-18. Freeze feature expansion; prioritize a usable Windows build, data integrity, regression qualification and cleanup. This is a release plan, not a released or validated build.

## Release gates

- BUILD07 exact target 0a12aa19a3959619cca4662fe0da91bacdfc8ef7: compile, install, smoke, build hash and SHA256.
- Qualify FIX02 V01–V08 as documented in UNDO_META01_A08_FIX02_PYTHON_BOUNDARY.md.
- Exercise Multires, multiple Sculpt Layers, groups, Mask, Face Sets, Polypaint, Undo/Redo, save/reopen and real mesh interactive sessions including LionSculpt.
- Reject release on reproducible data corruption, crashes or blocking workflow regressions. Record known nonblocking limitations and performance baseline.
- Preserve verified executable, configuration, reports and source commit; create stable branch/tag only after qualification.

## Cleanup after qualification

Use a separate cleanup branch. Preserve stable binaries and source references before deleting obsolete local builds. Consolidate diagnostics, regression fixtures, workflows and documentation. Remove only demonstrably unused experimental code, with regression comparisons. Repair missing remote LFS objects separately. No destructive cleanup is authorized by this plan alone.

## Deferred improvements

Residual Undo/MemFile hardening, Multires performance, Sculpt Layers refinements, symmetry/correction, Face Sets/Mask/Polypaint improvements, physical brushes and Blender 5.4 porting. Promote any issue to the current release only if it blocks safe practical use.

## Current blockers

BUILD07 native compile and qualification pending; ZERO_CHECK workaround unverified; remote LFS 404 unresolved; Linux cancellation unconfirmed. No stable tag or release has been created.
