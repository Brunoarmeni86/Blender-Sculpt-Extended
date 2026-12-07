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
