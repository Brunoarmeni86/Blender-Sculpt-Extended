# PERF06 D03 — detached immutable assets and scratch consolidation

Pre-commit full reference already required by B01 CHECK. When explicitly enabled, retain its bounded S02 topology and immutable prepared Far assets (existing narrow S02 admission, e.g. <=4096 coarse faces, <=65536 refined vertices/patches, <=16 MiB logical stencil payload). Destroy the pre-reference CCG, numeric evaluator and displacement binding before persistent master stores. The retained topology-only descriptor owns no mesh or modifier pointer. Post-commit candidate validates current topology/settings through new_from_retained_cpu_topology_s02, creates independent CPU evaluator, attaches current master and refines from current mesh. Require actual shared asset identity, otherwise destroy candidate and rebuild fresh. Full post reference still uses a fresh topology independently; candidate cannot supply its coordinates to the oracle. No live descriptor adoption or reuse, no production authority. Retention temporarily prolongs asset lifetime; no memory savings claimed or hard RSS cap. Prepare_ms includes failed attempt if fallback; not a hot-path benchmark. With S02 prepared assets enabled in CHECK, other evaluator creations in that process may also use S02, so compare fixture/source/binary and do not attribute wall-time differences only to D03.

D01 consolidation: when shared raw enabled, normal query reads through existing per-commit raw provider instead of allocating another raw-coordinate hash table. Quad-normal cache remains. Saturation may increase evaluator calls but not change output; raw finite checks retained. OFF route unchanged. Compare oracle parity and actual calls; no measured performance claim. Explicit --retained-assets-perf06 / -RetainedAssetsPerf06, default off and CHECK only. REUSED means actual asset pointer identity, not proof of numeric correctness; runner combines observed reuse with existing position oracle, derived/protection remain separate. Native build/tests pending.

D03B: explicit binary ancestry gates for D02 and D03; observed reuse requires both REUSED and asset_identity. Added positive and negative parser fixtures for asset fallback, missing identity, live derivative mismatch and omitted samples. These tests are not executed in this checkpoint.

AUDIT03E3: isolate catchable allocation failures in optional pre-commit topology
retention from already captured position/normal/protection snapshots. For a
catchable allocation failure during post-commit retained candidate construction,
release the incomplete candidate and attempt the established fresh route.
Successful fresh reconstruction reports FRESH_FALLBACK, never REUSED.
If the fresh route also fails allocation, the outer post-publication diagnostic
catch remains authoritative; the master commit is not retried. This does not
promise recovery from allocator termination, physical OOM or native errors.
Native fault injection and lifetime validation remain pending.
