# R08 Global Convergence — G01

Pinned source: 28ef5e143feaba111a67edddfe31a4f4127f59a8, multires.cc:18495–18960.

Global route phases already traced by LAYER_COMMIT_PHASE: scratch_copy, reference_compose, native_reshape, extract_active_layer. BLENDER_LAYER_RESP_TRACE=1 is sufficient to request these markers.

Scratch Mesh is copied for evaluation and freed by scoped defer; base deltas are applied to scratch vertices. Effective layer descriptors are checked before parallel composition. Equal-level reference composition may be skipped; ordinary default excludes dirty masks/hidden, correction stage and external MDisps; live displacement excludes skip. Composition already uses parallel_for over independent corners with grain 1.

The main reshape entry is multiresModifier_reshapeFromCCG_disposable(mmd->totlvl, *scratch, *ccg), line 18713. Audit its implementation before proposing a frame cache. Do not transplant local solver arithmetic blindly.

Extraction subtracts base and other effective layers in stack order, removes procedural displacement and divides by active strength. Nonfinite candidates abort before publication. Extraction already uses parallel_for over corners with grain 1 except live procedural texture evaluation, which remains serial. R08B should therefore investigate scheduling and native reshape, not merely add parallel_for. Preserve signed zero, implicit zero prefix equivalence and exact memcmp page retention.

Existing regional shadow (18848 onward) uses multires_reshape_stage_native_grids and compares selected results and all outside-region pages against global output. It is read-only, bounded to 16 MiB regional scratch, excludes base deltas, and reports authority=0. It is not a publication permit.

Next G02: inspect disposable reshape implementation and native tangent conversion, ownership and evaluator dependencies; use existing phase logs to identify actual bottleneck. No C++ modification, benchmark or native qualification performed. AUDIT04 remains unchanged.
