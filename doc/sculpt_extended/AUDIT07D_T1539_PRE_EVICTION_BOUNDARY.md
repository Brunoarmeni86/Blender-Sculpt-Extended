# AUDIT07D — observe Depsgraph mutation conflict before cache eviction
Base f7c17e489273b8427bd70abd8b55c82d6c4c0a71.
## Finding
mesh_data_update.cc currently invokes BKE_object_free_derived_caches before BKE_sculpt_update_object_before_eval. The latter's existing EVAL_DURING_BATCH probe therefore runs after possible old CCG destruction. Also object_update_from_subsurf_ccg uses the old session binding for layer publication; moving before_eval ahead of eviction without splitting flush/retire may break publication or destroy a still-needed PBVH. Do not do that.
## Increment
Observe original SculptSession batch state at entry to active Depsgraph mesh update, before old cache eviction, under the existing opt-in lifetime probe. Emit EVICT_DURING_BATCH only on conflict. No success records, no schema relaxation, no waits and no attempt to cancel from a void callback. Extend D4 strict self-test to reject both this event and PBVH_CCG_BINDING_MISMATCH with a valid record number/footer. Add source-order gate with negative test. Existing callback remains unchanged in semantics; diagnostic only.
## Remaining path to true admission
1. Enumerate entry routes (geometry updates, modifier changes, mode/level transitions, undo/redo, save, object free, cache clearing and COW replacement). Separate normal evaluation from teardown; confirm which operate on original vs evaluated IDs.
2. Establish owning main-thread transaction admission before evaluation is scheduled; deny or defer incompatible mutations without waiting on the same thread. Workers must finish and release leases before destructive changes. Shared mesh owners need their own data-generation contract.
3. Split pending publish from irreversible cache eviction. Status-bearing publication; verify all dirty channels and commit success or quarantine/preserve recovery evidence. Keep old view binding until flush finishes.
4. Retire old PBVH and CCG bindings after publication, then release evaluated data; construct new views and validate layout, channels, generations before returning authority. Active stroke/filter/expand cancellation requires explicit protocol.
5. Native fixtures must demonstrate both no-conflict ordinary evaluation and actual rejection/deferral of conflict once admission is implemented. Current probes only detect violations and strict gate rejects the run; they cannot prevent them.
## Limits
No claim of D4.3/D4.4 completion, no runtime protection granted by probe, no native run yet. R4 and E3 remain blocked. Preserve baseline. Previous native build unchanged.
