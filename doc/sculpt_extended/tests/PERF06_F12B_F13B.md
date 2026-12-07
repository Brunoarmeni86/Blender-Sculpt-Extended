# PERF06 F12-B / F13-B — shadow admission observations

Baseline 7af087e69c978af2096e75e53e48f5bc2306f115, CI 47835918303 PASS.
The prior CI failure was a literal test anchor for the dense bitmap, not a
native compile result. The updated contract verifies both duplicate and
missing-coverage paths before coordinate writes.

F12-B: the existing PBVH inverse is constructed at Tree::from_grids only
when BLENDER_SHAPEKEY_PBVH_INDEX=1. The Tree has a partition generation but
its mutable GridsNode spans and public nodes_ prevent assuming immutable
ownership solely from generation identity. With that existing build flag and
BLENDER_LAYER_PBVH_INDEX_SHADOW_PERF06=1, observe requested grid-to-leaf
identity against the unchanged native full scan. Exact coverage validation
continues to reject duplicate, missing and out-of-range grid IDs.
Report UNAVAILABLE, EXACT or MISMATCH with partition generation; a mismatch
does not bypass or alter the existing operational full-scan route. No new
persistent index allocation, no native scan elimination yet.

F13-B: the existing Multires evaluator reads current layer strengths through
sampled layer pointers; membership is captured at attachment. Therefore a
same-membership nonzero-to-nonzero change is a plausible reuse candidate, but
pointer equality alone cannot prove numeric equivalence or lifetime. The
existing Shape Key binding check validates current mapping, mesh, mask,
displacement, texture and sampled layer list. With
BLENDER_LAYER_BINDING_SHADOW_PERF06=1, verify topology first, then observe
binding compatibility and cost prior to the unchanged attach/init/reconstruct
sequence. Membership changes must not be silently treated as cache hits.
No reuse, no altered reconstruction, no new canonical live publication.

Next: native A/B with sparse/dense, nonzero/zero/negative, Undo/Redo,
active-layer switch, old files, topology/level transitions, Mask/Hide and
Polypaint. Measure scan cost separately; prove all partition writers and
evaluator ownership before making either diagnostic operational.
