# PERF06 F17 — prebuild regional layout and optional index screening

Base a08f4d7b86430f43702334b7bdca7ce2037475f6; CI 47840945068 PASS.

Strengthen the existing regional CCG preflight (also used by Shape Key
before evaluator preparation). Check the signed sample domain, coordinate
and mask/normal storage extents, adjacency counts, selected face grid
ranges and coarse corner/PTEX counts. Check the actual evaluator at the
sampling entry, not during the earlier Shape Key layout-only preflight.
Cost is proportional to the selected faces, not HR samples. This is
structural admission, not proof of all adjacency destinations, current
cage identity or numeric parity. No new cache. Existing false return
occurs before coordinate writes, preserving caller refusal semantics.

Optional PBVH inverse construction now isolates std::bad_alloc and leaves
the index absent; ordinary full scans remain available. Not a guarantee
against fatal allocator errors. Index admission still experimental.

F15/F16 follow-up: do not activate regional tiling or native derivative
repair by default; do not activate canonical live publication. Worker
failures after first write, borrowed evaluator lifetime, native MSVC,
legacy compatibility and GPU residency remain native acceptance boundaries.
No further speculative features before compile. Follow F16 freeze gate,
using exact HEAD after CI, preserve previous executable, and run staged
same-binary campaigns. Source-contract tests extend existing CI.
