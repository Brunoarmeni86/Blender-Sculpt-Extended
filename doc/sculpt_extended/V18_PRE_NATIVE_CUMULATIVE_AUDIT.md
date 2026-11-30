# V18 cumulative pre-native audit

Baseline PP01: `6d5d8afdbec9f85e341ea7f1d8bd84c2fff77eea`. Reviewed checkpoint V18FIX02: `2160c16f331c05302db402e358e7860ac7af9f43`; later targeted reads used the experiment/polypaint-compute-performance-v01 branch. This is a partial static review, not a native build or exhaustive caller/concurrency audit.

## Evidence
Reference CI run https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46400526756: Linux and Windows PP01, PP06–PP10, Mask Direct 524288 samples, V18 sweep math 1377, swept selection 675, adjacency 8415, quad edit/domain (36 pairs), region summary, V17 smooth 768 and Undo/Redo 16 passed; three PP06 sanitizer jobs passed. These are isolated reference tests, not full Blender compilation or runtime validation.

## Findings and proposed work
- P0 integration: audit all callers of find_next_available_id after zero-on-exhaustion contract change; consistently reject zero before writes/Undo. draw_face_sets.cc ~791–803 still makes HR base maximum conditional on safe-writes flag. Unify checked allocation independently of experimental protection. Collision is a risk, not a reproduced bug.
- P1 scale: sculpt_facesets_l0_snapshot_v02.hh 32–124: extend calls full-master validation and sorts accumulated slots. Use validated revision/identity and local checks; benchmark small strokes against total corner count. Keep full validation at transaction boundaries.
- P0 memory: same file 19–20, 61–85, 97–145: 512 MiB cap applies to copied sparse ID payload, not whole-master exchange, temporary allocations or aggregate Undo. Account actual retained bytes and enforce native Undo budget safely; test absent master, redo and refusal before writes.
- P1 usability: draw_face_sets.cc 155–167, 499–575: conservative whole-grid/polygon protection can suppress unprotected regions. Preserve current safety until exact fine-cell protection is proven. Measure skips, cache protection summaries with proper invalidation.
- P0 integration: sculpt_multires_hr_extract_v05.hh 160–168, 233–241 and blenkernel/intern/multires.cc ~3049: dirty geometry plus layers or visibility can cancel Extract; visibility-only publication is limited. Design coherent live snapshot / independent domain publication; do not clear dirty flags or bypass guards without native tests. Test Hide + sculpt + Extract at retained and lower levels.
- P1 Hide: paint_hide.cc 74–89 rc4_finish tags every PBVH leaf; 416–425 local grid update already tags changed_nodes. Audit projection and affected-node propagation, then minimize invalidation only when equivalent. Benchmark local vs global operations; impact not measured.
- P1 Mask: brushes/mask.cc 156–162 has direct in-place factor application. Preserve math; profile first allocation, factors, Undo and PBVH publication separately. No regression proven here.
- PP10 concurrency: sculpt_polypaint_v04.hh 509–534 mutable Weight lambda; sculpt_polypaint_local_v04.hh 626–678 explicitly copies Weight per parallel job and emits serially. Previously suspected shared mutable state is mitigated in this graph path. Audit other call paths, captured reads and static counters before declaring thread safety.
- P2 Polypaint fallback: sculpt_polypaint_v04.hh ~709–717 reconstructs factors_by_index after unsuccessful PP08 path; instrument frequency and allocations before changing. Preserve exact reference equivalence.

## Acceptance gates
1. Full native Windows compilation; Linux if available. Record exact SHA and build flags.
2. Native smoke: FaceSet Edit, HR Extract, Mask Extract, pending geometry/visibility; malformed Undo descriptors, ID exhaustion, low-level protected islands, Box/Lasso/Line front/back policy, level changes and save/reopen.
3. Native deterministic Undo/Redo and hide/mask/seam/duplicate invariants; PP01–PP10 reference suite on both platforms and sanitizers.
4. Dense L7 benchmarks: cold first stroke, large brush, local/global Hide, Paint/Blur/Smear, sparse Undo and Extract; report p50/p95, peak RAM/VRAM, touched nodes and fallback counts. Compare identical fixtures and flags. No performance claims without measurements.
5. Manual artistic validation only after native build and smoke readiness. Remaining audit: all ID callers, PBVH/CCG synchronization, actual cache lifetime/invalidation, protection and Undo integration. No source changes introduced by this document.
