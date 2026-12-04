# AUDIT06J — D4.3 CCG construction ownership boundary
Base 5587da3ca3c5055c005f3f617abbd13caf6f6e4d; AUDIT06I standalone CI run 47329215040 passed. Native R3 remains unvalidated.

## Actual source findings and fix
- MOD_multires.cc: subdiv_descriptor_ensure records the descriptor in modifier runtime. multires_as_ccg previously cleared that pointer only after the conversion. BKE_subdiv_to_ccg_mesh could return nullptr before taking ownership (CPU evaluator initialization failure); the modifier then dropped the only owner. Once BKE_subdiv_to_ccg allocated a CCG, its destructor already consumed the descriptor on a late failure. Thus early and late failure ownership differed. modify_mesh also unconditionally dereferenced a null result and, on a non-grid result, could dereference a missing CCG.
- Make BKE_subdiv_to_ccg_mesh consume Subdiv from entry, with a unique_ptr custom deleter until transfer to BKE_subdiv_to_ccg. Close stats on early failure. Clear runtime cache before crossing that boundary. In modify_mesh return the coarse input on nullptr (assign result before return to retain cage_copy if used); report modifier error; skip CCG publication on null/no-grid result.
- No changes to the persistent payload, baseline, recovery authorization, or previously compiled checkpoint. No attempt to clear an existing live view from inside a failed modifier call; post-evaluation handling needs separate validation.

## Ownership census (partial)
| Resource | Current holder | Outstanding obligation |
|---|---|---|
| MDisps and mask CustomData | original/coarse Mesh storage | prove storage generation and sharing, not just pointer equality |
| Subdiv before transfer | modifier runtime, then local unique owner | early/late failure native test |
| Subdiv after transfer | SubdivCCG destructor | ensure CPU/GPU cleanup and no borrowed inputs outlive owners |
| CCG | evaluated Mesh runtime unique_ptr | mesh_runtime.cc cache resets can retire CCG; check all borrowed readers |
| CCG faces/grid-to-face | borrowed coarse mesh spans/cache | cage_copy lifetime and shared storage invalidation need proof |
| displacement evaluator user data | Subdiv, borrowed mesh/mmd/grids/masks | check topology, layer, mask and descriptor generations; R3 fixture synchronous only |
| SculptSession CCG pointer | borrowed, witness is opt-in | address reuse and evaluation during batch remain diagnostic |
| PBVH | SculptSession unique_ptr | before-eval frees outside stroke/filter/expand; active-operation replacement not proven safe |

## Validation
Add source-order regression gate with negative tests for missing transfer, cache retirement and result guard. This is not a native execution test. Native campaign must force early evaluator failure and late CCG failure independently, check no leaked/double-freed descriptor under sanitizer or guarded allocator, no null dereference, no new view publication, fallback ownership (including L0 layer cage), and clean subsequent successful reconstruction. Repeat Object/Sculpt mode, level transitions, undo/redo, save/reopen, shared mesh and active stroke/filter/expand paths. No full native build/run at this checkpoint.

R4 automatic replacement remains blocked. E3 remains blocked; retain global baseline. D4.3 is partial. Before changing session binding or cache retirement outside the established boundary, prove actual depsgraph/worker exclusion and borrowed input lifetime. Do not equate witness diagnostics with synchronization.
