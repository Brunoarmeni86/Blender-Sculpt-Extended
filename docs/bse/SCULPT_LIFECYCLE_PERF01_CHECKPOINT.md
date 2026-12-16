# SCULPT-LIFECYCLE-PERF01 — Consolidated checkpoint
2026-12-16. Source baseline ef0be9876ca73d24fa7095eae109bed5062d27a9. Dedicated branch fix/sculpt-exit-perf09c.

## Measured evidence
PERF09B partial campaign 53/84: 42 compensated fixture subdivision refusals (native correction rebase required), 11 Lion B3 passes without new subdivision. Observed coordinate hashes consistent within fixture/operation; not full payload equivalence. Inputs unchanged.
C1 FIX01 Lion B3: first Sculpt exit 70.379 s wall / 17.328 s CPU; subsequent exits ~1.206 s; L6 evaluation 2.668 s, 28,768,256 polygons. First-exit cause unresolved. Do not bypass SUBCORR gates.
## Audit index
- dcefd2ac1ae0: [Campaign plan](SCULPT_LIFECYCLE_PERF01.md).
- 353fcb5ccc38: [WM/operator/autosave](SCULPT_LIFECYCLE_A01_02.md). Outer mode operator can synchronously autosave and ignores mode_set_ex failure in some branches. Generic Sculpt exit also ignores refusal. Safety audit separate from latency.
- daffe4b25958: differential probe tools/bse/sculpt_exit_probe.py (OUTER/DIRECT/PREUPDATE/PREEVAL); native execution pending.
- e4bcded63f21: [Session, flush, evaluator](SCULPT_LIFECYCLE_A03_A04_A08.md). Clean flush early return, PBVH retirement, derived-cache teardown, CPU/GPU evaluator retirement.
- ae4e062350ec: [Boundary/recovery](SCULPT_LIFECYCLE_A04_02.md). Repeated recovery admission; diagnostic gate conditional.
- 2e31edc76ffe: [S02 topology cache](SCULPT_LIFECYCLE_A08_02.md). Ordinary CPU CCG only; noneligible requests invalidate; base face cap 4096 vs observed Lion base 7024 (actual refiner input pending).
- 66c8b86be607: [Runtime ownership](SCULPT_LIFECYCLE_CORE01_AB.md). Depsgraph backup/restore by modifier persistent UID; survival across full graph recreation unproven.
- 2185166b4531: [Topology validation and copy](SCULPT_LIFECYCLE_CORE01_CD.md). Converter comparison on cache hit; deep modifier payload copies.
- e96aacc95859: [Lock and copy](SCULPT_LIFECYCLE_CORE01_D01_D03.md). RC2 fixture lock conditional; deep High/Axis/Low/base/hidden/color/Face Set/binding copies; existing payload counters exclude some overhead.
- 6f8f89245358: [Teardown](SCULPT_LIFECYCLE_CORE01_D04.md). Repeated weight cache invalidation; exclusive raw page ownership; lazy zero High pages already supported.
## Decisions
Prefer existing runtime transfer and immutable topology assets over a global cache. Separate retention from consumption; byte-aware budget, identity/settings checks, selective invalidation and pressure eviction. No blind limit increase. COW is a candidate, not approved implementation: independent directories, explicit page ownership, detach before writes, lifetime-safe readers. Preserve corrected-layer exclusion, rollback, original master, Undo and serialization.
## Next gates
1. Inventory writer/free/read paths: sculpt, strength, mask, hidden, polypaint, Face Sets, symmetry, Separate, subdivision, Undo, save/load, animation.
2. Passive profiling independent of fixture flags: outer/direct operator, autosave, flush, session/PBVH/CCG, copy/free calls and bytes by channel, allocator and wait times, cache admission reason and graph/runtime identity.
3. Run differential probe on saved Sculpt/Object, small and Lion fixtures, clean/dirty, 0/1/2/4/8 layers, up to 30M polygons, GUI/background. Record wall/CPU/RSS/private/page faults/I/O and hashes.
4. Implement small independently validated changes, beginning with instrumentation and safe cache retention; failure propagation separately. Full writer audit before COW.
5. Native correctness, memory and performance regression, save/reopen, Undo/Redo, corrected cases after SUBCORR qualification. Port findings to Blender 5.4.
## Status
Documentation and Python probe published; no functional C++ change, no demonstrated speedup, no established root cause. Target first exit 3–5 s is aspirational, not acceptance evidence.
