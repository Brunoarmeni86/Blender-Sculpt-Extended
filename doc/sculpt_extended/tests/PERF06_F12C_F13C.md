# PERF06 F12-C / F13-C — native audit and bounded cleanup

Base b4cfaabee9e712c7d518ca062a247c8e077cfd97.
CI 47836459899 had reached the final writer inventory when inspected.

F12-C: Tree::update_bounds_grids already uses the sparse dirty journal,
parallel leaf updates and sparse parent propagation. Do not replace it
with a full-node walk or claim new parallelism. Parent processing can
revisit ancestors depending on Set iteration order; defer ordered
propagation until a bit-exact reference (including signed zero) and
mixed pending-queue tests exist.

The topology notification previously advanced partition_generation_ without
retiring grid_to_node_. Clear the inverse on any nonempty topology tag;
this is conservative and may reduce index availability after tags that
do not actually repartition. Shape Key scan fallback remains available.
This does not prove all partition writers notify; public mutable node
spans remain a blocker to eliminating the global scan.

F13-C: BKE_subdiv_ccg_evaluate_faces_existing already evaluates disjoint
face batches in parallel, uses per-worker scratch, and autotunes batch
sizes under memory limits. Fuse the max-grids-per-face reduction into the
existing ordered dirty-face materialization; same initial bound (1),
same max reduction, same batch policy, evaluation order and seam/normals.
No extra worker allocation, no changed floating-point arithmetic.
Existing forced batch controls remain unchanged. Single high-resolution
face workloads may still be under-parallelized; splitting into smaller
jobs requires separate scratch and seam ownership proofs.

Source-contract tests added; native MSVC and performance evidence pending.
No canonical live publication, index fast-path activation or evaluator
reuse authorization. F14 must check cumulative native failure boundaries,
writer census, legacy and cross-channel matrices before compile acceptance.
