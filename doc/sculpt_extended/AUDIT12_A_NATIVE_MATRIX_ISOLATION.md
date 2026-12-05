# AUDIT12-A — Native matrix isolation corrections

Parent e60ae647be70e27f7588d2dae6c4208ec39be01b. Evidence: AUDIT11 native 20261205_003237 and full 20261205_003201. Build succeeded, matrix REVIEW_REQUIRED. L4 initial native/surface fingerprints differ, L7 equal but reuse not exercised. Mask Undo protection hash and persistent hidden allocation differ, hidden sample count unchanged. No R4/E3 authority.

Code inspection: run_t1539_audit11.py previously passes no fixture for factory L4, rebuilding and subdividing in every scenario. Generate one immutable factory blend in a separate process, hash and check it before every case; native probe prepares before shape key creation. This isolates initial state but does not prove deterministic evaluator arithmetic. Initial mismatch remains a hard failure, separately classified. No fingerprint removed.

The inverse PBVH index path previously ignored BLENDER_SHAPEKEY_PBVH_INDEX even though matrix sets it explicitly. Honor explicit zero, preserve default indexed behavior if unset, retain scan verification and grid coverage. Reject unexpected index routes in comparison. Update stale source contract for FIX02 boolean snapshot and add switch assertions.

Next: trace Key metadata tag through depsgraph and CCG retirement, distinguish evaluation from fingerprint side effects, do not suppress invalidation globally. Investigate protection hash in sculpt_polypaint_v04_probe.hh: hashes stored hidden bits only when allocated; absence and all-visible explicit bits have different hashes. Determine storage and semantic equivalence separately, preserve actual master and strict comparator. Native Undo/Redo, save/reopen, animated dependency checks still required. No runtime proof in this commit.
