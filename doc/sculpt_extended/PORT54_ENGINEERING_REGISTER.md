# PORT54 engineering register
Baseline: ef0be9876ca73d24fa7095eae109bed5062d27a9. Companion: PRODUCTION01_PORT54_HANDOFF.md.
Initial register, not exhaustive source audit. Unknown paths and upstream compatibility must be resolved from actual Git diffs before migration.

## CODEMAP
| Area | Known entry point | Audit status |
|---|---|---|
| Compensated subdivision | source/blender/blenkernel/intern/multires_reshape.cc | B43 experimental |
| Native probe runner | doc/sculpt_extended/tests/run_sub_corr02_low03_native.py | known |
| Static contracts | doc/sculpt_extended/tests/test_sub_corr02_low03_provenance_contract.py | known |
| Persistent identities, DNA, serialization, undo, PBVH, polypaint, Face Sets, Draw Transport, animation, remesh | resolve from baseline diff and call sites | pending |

Generate full inventory from verified upstream merge base using git diff --name-status, --stat, --find-renames and git log --no-merges. Record path, symbols, introducing commits, upstream counterpart, dependencies, tests, ownership and migration decision. Do not assume a merge base or upstream 5.4 SHA.

## DEPENDENCY
Proposed migration order (validate against call graph):
1. DNA/file compatibility, identity and owner/master lifecycle.
2. Layer storage, sparse pages, strength/visibility and serialization.
3. Native evaluator, High/Axis/Low binding and geometry.
4. Detached transactions, Separate, symmetry, subdivision, undo/redo.
5. CCG/PBVH invalidation and reconstruction, mask, Face Sets, polypaint.
6. CORE PERF and audited Angelo changes, Draw Transport, animation, guided Vixel Remesh.
Physical brushes/deformation deferred. Resolve cycles explicitly; no silent compatibility shims.

## INVARIANTS
- Original mesh and modifier remain unchanged during detached staging; failure frees only candidate-owned allocations.
- Stable layer and corner identities; no duplicate IDs, stale binding or mutable alias across owners.
- Preserve unaffected layers and pages; validate extents and finite values.
- High/Axis/Low bound to correct level, layer and corner; absent optional lanes handled explicitly.
- Compare native geometry per layer and combined stack, strength and visibility, coincident and inserted samples; inserted reference needs independent qualification.
- Atomic publication only after all gates; rollback and undo/redo restore consistent original data, evaluator and identities.
- Save/reopen and mode transitions preserve data. Cache invalidation cannot silently discard master state.
- Numerical tolerance changes require documented evidence; bitwise checks where contract requires them.
- No silent fallback that loses corrections or changes geometry.

## KNOWN_ISSUES
| ID | Issue | Status / policy |
|---|---|---|
| K01 | B43 ownership D1 incomplete | publication blocker |
| K02 | Inserted-sample reference not independently qualified | publication blocker |
| K03 | Sparse Low cap 512, stack cap four layers | experimental limits; safe refusal |
| K04 | Strict equality may reject otherwise acceptable solutions | investigate with native evidence |
| K05 | Legacy layer subdivision performance | benchmark; defer only if safe |
| K06 | Face Sets pick/smooth/hide defects previously reported | reproduce on production candidate; severity pending |
| K07 | Polypaint performance regression previously reported | remeasure |
| K08 | LFS standard fixtures unavailable | coverage limitation |
| K09 | Full native build and production qualification pending | release blocker |
Historical issues are not confirmed regressions on current checkpoint.

## TEST_MATRIX
| Feature | Evidence required | Current status |
|---|---|---|
| Build/install | Release, embedded SHA, executable SHA256, Python smoke | pending; CUDA FIX10 pass |
| B43 High/Axis/Low | native receipts, complete UID census, no publication | static contracts pass; native pending |
| Stack | isolated and combined strength/visibility, native geometry | native pending |
| Ownership | failure injection, alias audit, rollback | partial implementation; pending |
| Persistence | save/reopen, real multilayer assets, mode changes | pending |
| Undo/redo | repeated edits and failures, original mesh integrity | pending |
| Separate/symmetry/subdivision | topology, identities, geometry, masks/Face Sets | pending |
| Polypaint/mask/Face Sets | interactive correctness and timings | pending |
| Draw Transport/animation | confirm/cancel, keyframes, persistence | pending |
| Render/baking | geometry and attribute parity | pending |
| Performance | RAM, timings, repeated runs, same hardware/assets | pending |
Record exact source/build/fixture hashes, command, expected and actual results, raw logs. Distinguish NOT RUN, FAIL, PASS and unsupported safe refusal. Never count static CI as native PASS.

## PORTING_MAP
| Component | Preliminary disposition |
|---|---|
| Identity, ownership, file format | preserve semantics; adapt to upstream |
| Sculpt/Polypaint layers | migrate and requalify |
| High/Axis/Low | migrate validated core; redesign incompatible evaluator bindings |
| Separate/symmetry/Undo | preserve transactional guarantees; adapt APIs |
| PBVH/CCG and CORE PERF | compare upstream first; retain only nonredundant measured improvements |
| Angelo | audit source/license and benchmark individual changes |
| Draw Transport/animation | migrate after data lifecycle |
| Guided Vixel Remesh | migrate after core stability |
| Physical brushes/deformation | defer initial port |
| B43 experimental publication | keep locked until qualified |
| Obsolete compatibility patches | remove only after proof of upstream replacement |

## Completion criteria
Populate exhaustive diff-based CODEMAP and symbol-level dependencies, verify upstream 5.4 baseline, resolve known issues with severity and reproduction, run production matrix, freeze 5.2 reference, then migrate in independent incremental commits. No source changes in this documentation commit.
