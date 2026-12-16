# BSE symbol register — Multires first pass
Pinned source ef0be9876ca73d24fa7095eae109bed5062d27a9, source/blender/blenkernel/intern/multires_reshape.cc. Automated declaration-line extraction from GitHub source response (297422 characters); not an exhaustive parser or verified call graph. Multiline declarations and other translation units need follow-up. Line numbers refer only to pinned source.

```text
73: struct MultiresSubdivisionPhaseTimer {
116: static bool multires_subdivide_flag_v01(const char *name)
122: static int multires_subdivide_lanes_v01(const int grids, const int area)
141: static void multires_subdivide_grids_v01(const int grids, const int area, Fn &&fn)
166: static bool multires_reshape_snapshot_valid(const MultiresReshapeContext &r,
206: static void multires_reshape_restore_snapshot(MultiresReshapeContext &r)
236: static bool multires_reshape_reject_after_assign()
446: static bool multires_reshape_ccg_input_valid(const int top, const Mesh &mesh, const SubdivCCG &ccg)
462: static bool multires_reshape_assign_disposable_equal_level(
501: static bool multires_reshape_from_ccg_impl(const int tot_level,
626: static bool multires_reshape_ccg_detached(const int top, Mesh &mesh, SubdivCCG &ccg)
817: static bool multires_subdivide_base_staged(Object *object,
822: static bool multires_subdivide_initial_staged(Object *object,
868: static bool multires_preserve_retained_samples(const MDisps &base,
929: static bool multires_subdivide_move_original_v02(MultiresReshapeContext &context)
986: static void multires_subdivide_trace_grids_audit17(const char *phase,
1037: static Mesh *multires_subdivide_layer_surface(Object *object,
1286: static bool multires_stage_subdivided_layer_serial_v01(const MultiresSculptLayer &layer,
1356: static bool multires_stage_subdivided_layer(const MultiresSculptLayer &layer,
1483: static bool multires_subcorr04_coincident_residual(
1823: static bool multires_subcorr04_verify_stack(const Mesh &source_mesh,
2037: static bool multires_subcorr04_reader_probe(const Mesh &source_mesh,
2206: static void multires_subdivide_prune_zero_v01(MDisps *grids,
2261: static void multires_publish_subdivided_layer(MultiresSculptLayer &layer,
2274: static bool multires_layer_can_keep_empty_subdivide(const MultiresSculptLayer &layer)
2299: static void multires_publish_empty_subdivided_layer(MultiresSculptLayer &layer,
2313: static bool multires_compact_layer_is_empty(const MultiresSculptLayer &layer)
2362: struct MultiresSubdivisionWriteTargets {
2402: static bool multires_subdivide_compact_layers(Object *object,
2557: static bool multires_subdivide_source_storage_valid(const MultiresModifierData &mmd,
2602: static bool multires_subdivide_mask_storage_valid(const Mesh &mesh)
2636: static bool multires_subdivide_finite_base_output(const MDisps *grids,
2663: static bool multires_subdivide_base_staged(Object *object,
2733: static bool multires_subdivide_initial_staged(Object *object,
2852: struct MultiresSubdivisionFaceSets {
2983: static const char *multires_subdivide_admission_v01(const Mesh &mesh,
5203: static bke::multires_layers::conform::Frame multires_conform_frame(
5394: class SeparateSolverStageGuard {
5487: bool bke::multires_layers::separate_corrected_carry_probe(
5749: bool bke::multires_layers::separate_corrected_low_probe(
```

## Critical contracts
See PRODUCTION01_PORT54_HANDOFF.md and PORT54_ENGINEERING_REGISTER.md. B43 coincident residual, full Low replay and stack verification are experimental; no original publication. SeparateSolverStageGuard is ownership reference, not proof of B43 rollback. Preserve native evaluator and layer identity semantics. Next inspect definitions and callers, DNA/RNA, serialization, undo and PBVH. Native build pending.
