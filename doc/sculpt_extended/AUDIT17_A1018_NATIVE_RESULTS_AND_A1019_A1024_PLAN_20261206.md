# AUDIT17 A10.18 — native L4 results and A10.19–A10.24 implementation proposal
Date: 2026-12-06. Branch: audit/t1539-recovery-screening.
Status: native evidence verified for the stated fixture; implementation proposal, not production admission.

## Evidence identity
- Built source: 3f4cf98dc0c1e8038631dc095c6d4b4d33051592; standalone CI 47625214437 success.
- Windows build.json status: installed. Native binary SHA256: 66670e849116f47cf0096defce16c75f1f1bb4c5293ce99a351806645f89894f.
- Probe source PIN: 71127259e436849bca6ae32fbfa028bef51bdbbf.
- Factory fixture L4 SHA256: 414729abdf901c41469d49408eb593b7db84f8b36b89e72fcfad8f9c76581087.
- Input archive AUDIT17_A1017_20261206_091329_412.rar SHA256: b2135c61f1474a9d255f5620e41dc757b5abade7fc72fca2975f0e695aa5b549.
- Campaign: AUDIT17_SAME_BINARY_20261206_094141. Evidence: identity.json, results.json, mask_publish_sync_validation.json, per-route scalar_phase_summary.json, extended.json, reopen.json, native stdout, build.json. Archive is user-held; this report records derived evidence, not uploaded binary/artist assets.

## A10.18 measured results
All routes exited 0; process exit alone does not determine success. GLOBAL and all four synchronization routes passed extended live, fresh-process reopen/animation and GLOBAL channel parity. ALL_VERIFY_CONTROL failed at the first cumulative scalar with mask_hash changed, and did not reopen. Fixture: 1156 grids x 81 = 93636 samples. Control pre-scalar Mask hash 8702312970592971299; first scalar hash 549602708582678595. Reopen oracle is PASS_REOPEN_ANIMATION, not inferred from console exit. Overall runner deliberately remains REVIEW_REQUIRED / production_authority=false.

| Route | Extended | Reopen / GLOBAL parity | Sync requests | Mask-copy trace rows | Modifier-copy events | Mean setter ms | Mean update ms | Mean total ms |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| GLOBAL | PASS | PASS / true | 0 | 32 | 26 | 0.109 | 26.773 | 26.882 |
| ALL_VERIFY_CONTROL | FAIL mask_hash | NOT_EXERCISED | 0 | 19 | 23 | 4.022 | 27.389 | 31.412 |
| ALL_VERIFY_PUBLISH_SYNC | PASS | PASS / true | 6 | 41 | 29 | 3.641 | 27.409 | 31.050 |
| ALL_VERIFY_PUBLISH_GEOMETRY | PASS | PASS / true | 6 | 41 | 29 | 3.769 | 27.138 | 30.907 |
| ALL_VERIFY_DEFERRED_SYNC | PASS | PASS / true | 1 | 30 | 26 | 3.588 | 27.209 | 30.797 |
| ALL_VERIFY_DEFERRED_GEOMETRY | PASS | PASS / true | 1 | 30 | 26 | 3.673 | 26.825 | 30.498 |

Timing is three cumulative scalar changes per passing route; control only one before failure. Counts are observed across the live route, not bytes or unique copies. No statistically meaningful winner between SYNC and GEOMETRY. Deferred routes each accepted seven commits and queued one request. In deferred SYNC the accepted observed tokens were 40,41,48,49,56,57,64; ticket 64 was queued once. A queued ticket is not a consumer acknowledgement. Negative control hook flag is a runner convention, not proof of a positive hook.

Deferred SYNC vs immediate SYNC: 83.3% fewer tag requests, 26.8% fewer observed Mask copy events, 3 fewer modifier-copy events. End-to-end local routes are still 13.45–15.51% slower than GLOBAL in this diagnostic fixture. The three scalar updates still retire/rebuild CCG and build prepared evaluator. Deferred SYNC scalar trace records 3 graph-retirement events per update (not three CCGs); this is redundant work, not a measured high-resolution speedup.

Limitations: no meaningful layer or Polypaint payload (copy telemetry zero layer/color/face-set bytes); no mixed Visibility publication or layer-cache sync exercise; no mandatory discard refusal observed (not proof of recovery); no regional nonuniform Mask, L6/L7 or old-project validation. No evidence that every writer is observed or every consumer acknowledges revisions. Preserve Other Layers is a functional requirement, not a verified UI label. No DNA/file-format changes or production authority from this campaign.

## Decision and sequencing
Prefer DEFERRED_SYNC as architecture candidate because it requests narrower synchronization; DEFERRED_GEOMETRY remains an explicit comparison/fallback candidate, not an unconditional second tag. Immediate SYNC is a correctness reference. GLOBAL remains the mandatory safe fallback and performance baseline; do not assume GLOBAL alone refreshes stale Mask in every untested route. Correctness lane must not wait for retention optimization. Keep experiments opt-in until native acceptance.

### A10.19 — original-owner Mask publication contract (correctness lane)
1. Audit every successful writer (brush, flood, region, L0/fine bridge, exact and retained-level Undo/Redo, reshape, level transitions, external reload, topology changes, file loading). Distinguish invalidation attempt, committed revision, submitted tag and acknowledged evaluated input.
2. Scope runtime state to original Mesh identity and relevant owner/modifier/layout epoch; no borrowed CCG pointers in tickets. Refused/partial writes do not publish successful revisions. Missing coverage, shared Mesh, concurrent or ambiguous ownership, stale lifetime, exhaustion and failed rollback route to existing checked global synchronization/refusal; never consume unacknowledged tickets. Coalesce only proved committed revisions. Do not mark synchronized based on tag enqueue alone.
3. Attach synchronization to actual original-Mesh publication, not just Shape Key setter or Undo diagnostic. Evaluate whether deferred submission is valid before every consumer (including non-Shape-Key evaluation, save, switch level, exit Sculpt, animation and multi-graph). Verify ID_RECALC_SYNC_TO_EVAL semantics; if unavailable or insufficient, select the existing checked full path. Do not invent a dependency closure.
4. Stage retained fine Mask Undo across the whole step; validate all indices, extents and promotions before first exchange, propagate status to Undo cursor, preserve Redo samples. No silent dirty clearing. Test invalid/no-op/failed writes, repeated writes, repeated reads, layout invalidation, shared owners and unrelated graph tags.
Acceptance: same-binary control and candidates; nonuniform regional Mask exact sample parity through ordinary and repeated undo/redo, level changes, fresh save/reopen, animation. Native exercise required. No known data regression. Remove fixture gating only after coverage and ownership reviewed and native matrix passes.

### A10.20 — eliminate double computation before retaining CCG (performance lane)
At RNA scalar admission/graph scheduling establish the real dependency closure. If a global geometry rebuild is required, skip local prepared/evaluation work before mutating live geometry; preserve normal key notification, Mask synchronization and fallback semantics. Do not suppress legitimate depsgraph tags or return success on a stale view. Compare existing GLOBAL, current local+global and global-only early routing on same binary. Mixed causes, unproved inputs and external consumers stay global. Acceptance: no duplicate local evaluation on known global route, exact output and protected payload parity, no time regression vs GLOBAL within measured variability.

### A10.21 — independent prepared evaluator cache
Inventory prepared evaluator construction and ownership in multires_sculpt_layers.cc. Separate immutable topology/stencil recipe from mutable evaluated surface, key by stable owner/topology/subdivision settings/deformation dependency identity. Explicit invalidation for topology, levels, modifier order/settings, shape-key recipe, transform dependencies and external changes. Avoid retaining evaluated pointers across graph retirement; only independently owned data, bounded memory and clear eviction. Measure builds/hits, retained bytes, peak RAM and end-to-end latency. Cache reuse must never substitute for input proof.

### A10.22 — graph-owned CCG/PBVH retention
Start with shadow receipt proof and native graph closure inventory; do not activate from dirty flags or equal observed prewrite tokens. Require exclusive lifetime/owner lease, verified committed and consumed revisions for all protected domains, same layout/evaluator recipe, no conflicting dependencies or active brush/filter/expand, and graph-level publication acknowledgement. Separate ownership transfer from in-place mutation; preserve all downstream consumers, PBVH normals/bounds/visibility/GPU invalidation. Failure before mutation follows native global path; failure after mutation requires validated rollback or quarantine. Address mandatory cache-retirement loss risk via status-bearing boundary or owned recovery before destruction; never skip mandatory graph work or leave dangling view. Stress cancellation, parallel graph, shared owners, delete/Undo/load, stale generations and mixed pending writes. No retention default until native proof.

### A10.23 — selective master copy
Inventory real allocation and copy sites including native MDisps (displacement and Visibility coupled), GridPaintMask, base Mask, layer payload, colors, Face Sets, binding metadata and external storage. Start with safe no-change proof / independently owned immutable sharing where actual CustomData ownership permits; never alias writable original memory into evaluated output. Unknown revision/layout/coverage falls back full copy. Account for absence/materialization and Undo swaps. Measure copy bytes, allocations and latency on populated layers. Require no lost data or modified unrelated domains.

### A10.24 — cumulative native and performance campaign
Use disposable factory and representative project copies; pin source, binary and fixture hash. L4 quick correctness first, then L6 and L7; include populated active/inactive layers with non-unit strengths, nonuniform Mask, fine Mask retained across coarse edit, partial Hide/Face Sets, Polypaint, Shape Keys, mixed geometry+Mask+Visibility, repeated Undo/Redo, save/reopen, animation, old/external storage, shared mesh and failure/refusal routes. Explicitly record NOT_EXERCISED separately from PASS. Include Preserve Other Layers invariants. Compare diagnostic-on correctness and diagnostic-off timings; fixed seed/input/actions, warm-up, repeated runs, median and p95 setter+graph update, stroke latency, CCG/PBVH rebuild counts, prepared builds, actual bytes copied, peak RAM. Compare same-level Blender standard where equivalent and prior working BSE build; do not demand equality for intentionally extended features. Proposed performance gate: no material regression versus safe baseline after accounting for variability; publish actual speedup only with measured evidence. Keep old install and original .blend intact. No full Linux build requested; Windows native checkpoint after coherent increments, standalone CI at each checkpoint.

## Immediate execution order
A10.19 and A10.20 first (independent preparation but coordinated owner contract); A10.21 after recipe inventory; A10.22 and A10.23 after revision/lifetime authority proven; A10.24 progressively at each native checkpoint. Prioritize a correct, usable build over speculative new subsystems. Do not enable all experiments together or treat one passing uniform fixture as release certification.

## A10.19–A10.20 first implementation increment
- 3e346c5d87b28214b3bfae7a6513815ada612d64: fixture-gated early-global selection at the actual RNA admission point, before shape_key_fast_update; normal global flush/rebuild and canonical tags remain. Existing deferred ticket can be submitted on this experimental global route.
- 86203004c673910b9b2cfa7b4f24a9c1667925cc and a9e1766b81968affc89090027dc7b3b884b5a995: exact-level successful original-owner Mask brush publication sync experiment. Main-thread, single-user, original local IDs, no mixed pending coordinates/visibility; tag after dirty bookkeeping. No generic worker/scratch writer tag.
- 1f494a5d6757584bd7a33cb0ce9c03aedb86e0ac: --mask-publish-sync --owner-sync-ab extends the six-route matrix with ALL_VERIFY_OWNER_SYNC, ALL_VERIFY_EARLY_GLOBAL_DEFERRED_SYNC and ALL_VERIFY_EARLY_GLOBAL_OWNER_SYNC. Reopen disables new flags. Explicit owner and early-global exercise evidence, local/prepared build counts, parity and timings. Binary floor a9e1766b81968affc89090027dc7b3b884b5a995.
- 7efeb5942a8330e727c821cf0a53a63078ff3871: retained-level Mask Undo refuses before swaps when existing grid is finer than the saved snapshot. Prevents irreversible downgrade; this is a conservative refusal, not full support of per-grid snapshot levels. Capture still uses uniform retained geometry level. Full staged reversible exchange and status propagation remain required.
- Source tests added in 3bf60db79a49ec2e7cfb8715f5750a463e0e4210 and 085da02897f25d3135508128ba1df0f925f776a3.

Both experimental switches default off. No proof of complete writer coverage, consumed revision acknowledgement, dependency closure or cache retention. Owner-sync immediate tag cost must be measured on actual strokes; early-global is an A/B route, not a measured improvement. Native compile/reopen and new route exercise remain pending. A10.21–24 not yet implemented.

## Roadmap priority update (2026-12-06)
The active execution order is now [performance-first roadmap](PERFORMANCE_ROADMAP_20261206.md). PERF01/02 take precedence over a Shape-Key-centered A10.21 expansion. Existing A10 correctness obligations and evidence remain valid; complete them as part of the relevant operational block. Audits verify performance work, not replace it.
