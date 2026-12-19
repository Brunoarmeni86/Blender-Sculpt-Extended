# AUDIT04A.7 — Direct spans, neighbor specialization and Undo
Pinned source 9cb538916151f50f1bc98ca985ce2c40664fb042, sculpt_polypaint_v04.hh blob 4bf5545667bacd1516474598c9966d1ab8e39a7e.
- PP02 BLENDER_PP_DIRECT_GRID_V01 lines 176–179,400–445: Paint non-cage, no adjusted positions; verify consecutive in-range grid IDs, borrow contiguous CCG position span, gather fallback. Same common factor pipeline. Avoids coordinate copy, not all temporary arrays.
- PP03 BLENDER_PP_DELTA_RUN_V01 lines 755–790: reuse last grid delta pointer for consecutive writes, preserve before/after subtraction and per-grid pixel indices. Not run-length compression.
- PP05 BLENDER_PP_INTERIOR_NEIGHBORS_V01 lines 500–510: non-Paint CCG interior four neighbors via arithmetic, boundary/cage topology fallback.
- PP10 BLENDER_PP10_SMEAR_PREPARED lines 511–537: prepared per-root motion/normal weight, reuse across edges; earlier BLENDER_PP07_AUDIT_SMEAR_V01 root cache. Actual math helper and parity pending.
- Undo sculpt_undo.cc blob 0dba8a74458b497c10804786764092a94271b27c lines 185–215: color master side independent of sculpt level, presence bitvector distinguishes implicit color; fine mask master snapshot stores affected grids only, with side/level/grid IDs. Not proof of sparse per-pixel mask Undo.
PP06 and SculptSampleRunBuilder unresolved; current flags and native benchmarks pending. No source modifications or tests. Reuse direct-span and interior specialization concepts only after checking ownership, lifetime, arithmetic and domain parity.
