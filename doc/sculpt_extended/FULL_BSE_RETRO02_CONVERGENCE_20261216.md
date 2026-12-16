# FULL BSE RETRO02 — 2026-12-16
Continuation of FULL_BSE_RETRO01_CONVERGENCE_AUDIT_20261215.md and FULL_BSE_CONVERGENCE_20261212.md. Source pin 13f8c88dd0cd3207153fe6fd3552a666eabad5ad. No native certification or production admission change.

## Recovery inventory
142 branch entries retrieved in two pages. Donor-only commit counts relative to source pin (not missing code counts):
| Donor | Exclusive commits | Decision |
|---|---:|---|
| stable/stable01-next | 0 | inherited |
| integration/full-bse-convergence | 0 | inherited |
| fix/sym01-native-allocator-ownership | 0 | inherited |
| fix/subdiv-perf06-convergence | 0 | inherited |
| experiment/sep14-final-qualification | 10 | compare editmesh_tools.cc and six qualification files |
| experiment/core-perf-ang03 | 275 | separate core changes from physics |
| experiment/xperf-s300-extreme | 33 | recover qualified journal/normal/PBVH/CCG paths |
| experiment/extended-baking-engine-v01 | 62 | compare baking implementation |
| experiment/cycles-extended-performance-v01 | 64 | independent renderer qualification |
| experiment/guidedquad-standalone-v01 | 73 | inspect production eligibility |
| research/watershed-bse | 34 | research |
| experiment/physics-v33-sculpt-integration | 279 | separate research |
| migration/54-source-v30b3 | 264 | separate port |
Counts overlap; ancestry does not prove behavioral equivalence.

## First implementation lane: shared correction proposals
Existing multires.cc:4360 component census is diagnostic only; 5435–5480 quantized/extended search with independent reconstruction; 13765–13850 native response matrix, tangent solve and reconciliation. multires_reshape.cc:4900–4975 Separate native response RHS, coupled solve, detached installation and replay. Existing BKE_multires_separate_low_response.hh and BKE_multires_tangent_low_stable01.hh are reuse anchors.
1. Extract/reuse proposal-only local and coupled Low response helpers; finite/bounded inputs, unchanged output on refusal, independent residual validation. No new persistent owner.
2. Recover conservative dependency closure; census is not a partition or write authority. Test overlap and refusal before grouping.
3. Build target-level native responses for compensated Subdivide, preserving each layer's identity, High bits, signed weights, hidden layers and protection. Geometry-only transfer is not correction rebase.
4. Reconstruct independently, verify seam/protection and unaffected layers; only then integrate atomic publication, rollback, CCG/PBVH and Undo/persistence. Existing refusal remains mandatory until native gates pass.
5. Reconcile SEP14 donor individually; do not overwrite newer editmesh source.

## Remaining convergence
Retain RETRO01 evidence and release gates. Recover qualified PERF/TABLE/XPERF/Angelo changes by symbol, caller, default/admission, fallback and native A/B evidence. Complete operator, baking, compatibility and packaging gates before stable release. Keep physics, speculative virtual core and 5.4 migration isolated; no blanket merges. Do not equate static CI with native Blender validation.
