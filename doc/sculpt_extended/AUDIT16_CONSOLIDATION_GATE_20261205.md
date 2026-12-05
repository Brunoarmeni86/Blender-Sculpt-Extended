# AUDIT16 consolidation gate — 2026-12-05

Baseline e41df198deb7beafd905eaa959f6ec89af22e6bf; FIX04 workflow 47542695587 completed success. AUDIT15 A–D and AUDIT16 FIX01–04 structural CI passed. No native build or benchmark has been run for this cumulative branch.

Priority before advancing: audit combined persistent layer/CCG Position Undo ordering, allocation-free recovery and retained ownership, restore native parallelism only where independent writes are proven, check memory cost of staging, inspect C++ API compatibility. Do not equate local decode status with global UndoStack cursor atomicity. Keep detached Commit, Compact subdivision and other experimental paths opt-in. Avoid further new features until the consolidated baseline is recorded.

Remaining native gates: compile Windows, test previous Subdivide allocation crash with safe admission/fault injection, L7 mode exit and Commit, cumulative Undo/Redo including shape keys and mixed compressed/native nodes, protected layers/Draw Transport, all master payload hashes and save/reopen, legacy parity and timing/peak memory. Global Geometry/Mask/layer publication, external storage and full UndoStack failure semantics are not yet certified.
