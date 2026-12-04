# AUDIT11-E2 — borrowed writer screening and fail-closed experiments

## Corrections
- A mutable raw CPU source-buffer escape is now permanent loss of the exact-input/refinement witness for that channel. Full writes cannot re-establish exclusivity while the pointer may survive. GPU accessors do not mutate this witness. Standalone regression covers exposure followed by full upload, refine, repeat upload and invalidation.
- Grid -> PBVH Node experiments compare against the original full scan by default. BLENDER_SHAPEKEY_PBVH_INDEX_VERIFY=0 is explicitly benchmark-only; not an authority certificate. Coverage checks remain mandatory.

## Native owner/writer inventory (targeted source inspection, not complete census)
| Resource | Current owner / writer | Outstanding proof |
|---|---|---|
| CPU source positions | VolatileEvalOutput::updateData; EvalOutputAPI scalar and strided setters | all native raw escapes and successful refinement, now permanently disabled on exposure |
| CPU vertex attributes | updateVertexData, updateSettings reallocation | settings/schema transitions and native parity |
| UV buffers | FaceVaryingVolatileEval::updateData, strided setters | topology/channel layout and native parity |
| PTEX/layer binding | Subdiv displacement, attach/init/free, MDisps/mask/layer/mesh descriptors | native owner lifetime and writer exclusion; exact mapping/member checks are not a lease |
| Grid partition | Tree::from_grids, public nodes_ and GridsNode::prim_indices_ | all mutations/replacements and immutability proof, hence full-scan oracle remains default for experimental index |
| CCG/PBVH view | SculptSession and MeshRuntime; flush/rebuild/level/delete/external reload paths in multires.cc | multires_native_boundary_gate and native_ccg_witness_valid are diagnostic and not a lifetime pin; Shape Key path still lacks admission held through publication |
| Shape Key original scalar | rna_ShapeKey_value_set and deferred update; min/max and direct/animation writers | AUDIT11-C not yet published; failure can still trigger normal dependency graph evaluation |

Do not add new refusal routes that imply a destructive RNA fallback until C is resolved. No production authorization for D2B/D4A/D5A, no E closure, no R4/E3 authorization. Native compiler, parity, dirty-state/refusal and owner replacement tests remain mandatory. Baseline preserved.
