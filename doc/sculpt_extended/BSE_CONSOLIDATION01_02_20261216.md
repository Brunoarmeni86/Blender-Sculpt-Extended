# BSE CONSOLIDATION01–02 — 2026-12-16

## Scope and decision
Consolidate Blender 5.2.3 LTS before the 5.4 port. Avoid new experimental optimization tracks. AUTOSAVE-PERF01 is shelved by user decision; no functional autosave change is proposed. Preserve diagnostic branch separately.

## Verified GitHub comparisons
Base integration/full-bse-convergence: c01c89a05e89f1b3d3b3c726ba72df0d23c9af42.

| Head | Ahead | Behind | Changed files in comparison |
|---|---:|---:|---:|
| stable/stable01-next | 0 | 675 | 0 |
| fix/sym01-native-allocator-ownership | 114 | 0 | 59 |
| fix/subdiv-perf06-convergence | 166 | 0 | 84 |
| fix/sub-corr01-bc-preflight | 305 | 0 | 120 |
| fix/sculpt-exit-perf09c | 312 | 0 | 124 |

Pairwise comparisons:
- SYM01 → PERF06: ahead 52, behind 0; SYM01 tip df3fe3538adbf1c1d972521d5aea5b3c5e138024.
- PERF06 → SUB-CORR01: ahead 139, behind 0; PERF06 tip 5c9b97cb872ee7568a9d8f1bb2e4ec6d6ad4b0d8.
- SUB-CORR01 → PERF09C: diverged, ahead 20, behind 13; common ancestor ef0be9876ca73d24fa7095eae109bed5062d27a9.
- Release source candidate before this documentation commit: 777236dc98071ca97120f82e8f7d05ff2a18c97e on fix/sub-corr01-bc-preflight.

Ancestry confirms historical inclusion, not semantic preservation, runtime activation or production qualification. No merge is required merely to recover ancestor commits. Do not merge the diagnostic branch indiscriminately.

## Diagnostic evidence retained
INSTR02 FIX01: 7/7 worker cases passed. Normal traced first exit 2.513 s; memory-audit traced first exit 76.608 s, with autosave stage 72.226 s versus 0.963 s in normal trace. User observed first-transition latency in GUI and improved responsiveness with autosave disabled. These are observations, not proof of compression or I/O causation. Diagnostic branch remains available. No permanent disabling of autosave is recommended.

## Release admission checklist
- [ ] Inspect 13 candidate-exclusive commits since ef0be9876ca7.
- [ ] Verify V07–V10 and topology/prepared-assets flags, defaults, compatibility and actual call paths.
- [ ] Verify corrected High/Axis/Low subdivision, atomic publication, ownership and rollback; do not bypass unresolved admission gates.
- [ ] Verify Sculpt Layers, Polypaint, Face Sets, symmetry, Undo/Redo, Detail Transport, animation, Object Mode, rendering/baking, persistence.
- [ ] Clean native build with production CUDA/OptiX configuration; diagnostic build with precompiled CUDA kernels disabled is not release evidence.
- [ ] Run cumulative native and GUI regression campaigns on real meshes, including LionSculpt.
- [ ] Record exact source SHA, build configuration, binary SHA256, test reports and outstanding failures.
- [ ] Create release branch only after candidate review; prepare 5.4 port handoff.

Status: ancestry audit complete; source/flag audit, clean build and cumulative validation pending. No source changes or merges in this checkpoint.
