# PERF06 AUDIT03E — CCG index admission

Baseline d1f30c022f8d: standalone CI green. The dense CCG arrays allocate with
64-bit counts but existing SubdivCCGCoord::to_index, grid_xy_to_vert,
grid_range, and evaluator element arguments still use int. Reject invalid
power-of-two resolution, unrepresentable short coordinate, or sample extent
greater than INT_MAX before allocating CCG storage. Validate the refiner's
corner count against the mesh grid directory before allocating sample arrays.
Both refusal routes preserve the existing consuming descriptor ownership;
they do not publish a partial CCG. No saved DNA format change.

The guard accepts an arithmetic example at 300,003,948 samples (18,028
corner grids, side 129), without allocating that memory in the test. The
test is not a native capacity or performance result. For 300 million
samples, position + normal arrays alone occupy 7.2 GB (decimal), plus
1.2 GB when mask is present, before master, layer deltas, undo, draw buffers,
and allocation overhead. D03 retained asset caps and full oracle caps are
separate. No hard RSS budget or recovery from physical OOM is implied.

Remaining: topology counters expose int faces/edges/loops and may overflow
before the signed sample-index ceiling, especially 4 loops per quad.
Audit callers before widening or imposing additional limits. Native compile,
large-scale draw/PBVH, old project reopen and memory measurements remain
required. Do not equate 64-bit VBO tracking with actual VRAM residency.

## E2 — reporting counters

The identified caller `stats_mesheval` already accumulates into uint64_t SceneStats,
but used int locals and int poly_to_tri_count. Widen BKE_subdiv_ccg_topology_counters
outputs and the stats locals/triangle identity to int64_t; the shared arithmetic
helper refuses invalid CCG layouts and computes logical counts without allocating.
For S300 at side 129 the counts are 300003948 vertices, 295370752 quads,
1181483008 loops and 590741504 triangles (duplicated grid representation).
The test also covers an admitted sample extent near INT_MAX whose edges, loops
and triangles exceed INT_MAX. No extra sample-index limit or DNA change.
Repository search did not establish an exhaustive caller list on this branch;
the native compile must verify the API migration. GPU per-node draw/index counts
remain a separate issue. The test validates arithmetic only, not native capacity.
