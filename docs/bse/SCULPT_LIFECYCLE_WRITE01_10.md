# WRITE01–10 — Initial source inventory and qualification gates
Baseline ef0be9876ca73d24fa7095eae109bed5062d27a9. This is a source inventory, not exhaustive call graph qualification.
## WRITE01 High
multires_sculpt_layers.cc:348 compact_legacy_zero_grid, 396 compact_legacy_zero_payloads, 3022 allocate_layer_grids, 3387 initialize_layer_grids. Audit actual sculpt commit writers in multires.cc next; null page means implicit zero. Detach before in-place write or compaction.
## WRITE02 metadata
5817 set_visible modifies flag only; 5094 remove, 5137 merge_layers_validated, 5322 group_extract_to_border, 5391 group_assign identified. Distinguish metadata-only from payload mutation. Strength RNA/animation callers pending.
## WRITE03 channels
1497 polypaint_ensure, 1712 polypaint_grid_discard, 1889 polypaint_fill_grid_from_base, 2190 faceset_paint_grid, 2267 faceset_grid_swap, 2317 faceset_clear, 2331 faceset_ensure_from_mesh. Mask and hidden writers outside this file pending. Do not share mutable color or ID pages yet.
## WRITE04 correction/base
862 base_deltas_ensure allocates zero buffer; 893 base_deltas_record passes mutable buffer to base_math::record. 2921 residual_stage_set_detached and 2981 axis_stage_set_detached require no linked list/high/base storage and validate records before independent allocation. These are narrow detached setters, not general live mutation APIs.
## WRITE05 topology
3927 remap_surviving_corners_prevalidated, 4143 remap_separate_corners_tracked, 4223 remap_surviving_corners, 4471 remap_after_topology_edit. Separate allocation ledger and symmetry publication must remain independent; actual call graph pending.
## WRITE06 subdivision
2551 resample_all, 798 base_remap_for_l0_subdivision, 4335 prepare_l0_subdivision_corner_binding. Native corrected rebase remains gated. Audit staging/publication and rollback before sharing.
## WRITE07 Undo
sculpt_undo.cc:2408 deleted group restore, 2504 merged group restore, 2636 metadata restore, 3138 persistent restore, 3330 frame restore. At 3138 lower-level native position swap requires matching frame/topology, clean mask/hidden, correct levels and idle session; returns DeferredPositionSwap. Persistent path checks identity and level. Full swap/write inventory pending.
## WRITE08 persistence
MOD_multires.cc:1014 blend_write serializes modifier, corner IDs, layer list, validated Axis/Low arrays, base deltas, High directories/pages; blend_read at 1086 identified. Keep runtime ownership out of serialized format; verify MemFile and animation paths independently.
## WRITE09 readers
multires_sculpt_layers.cc:884 base_deltas_apply builds views of effective layer data; 6683 sample_tangent identified. Existing displacement reader census is diagnostic, not production lifetime authority. Audit evaluated CCG, render and asynchronous readers before COW.
## WRITE10 design gate
Independent mutable headers/directories; explicit page ownership; immutable shared bytes; detach before every write; lifetime-safe readers; rollback and serialization compatibility. No raw pointer sharing with existing free_layer. Start with passive metrics and topology-only cache; COW remains blocked until complete writer/free/read inventory and native tests.
## Status
All ten domains mapped at initial level, not completed audits. No functional patch or native tests. Remaining exact call sites include RNA, brush commit, Mask, symmetry, subdivision publication, Undo swaps, blend_read, animation and evaluator readers.
