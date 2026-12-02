# T14.1 — Dirty domains: source audit and shadow contract
Date: 2026-12-02. Source baseline 130a1f6655fa68f753b19d283be44294147dd2df; T12 native PASS archive PP10_Interactive_20261202_182156_733. Initial audit, not a complete call graph or native behavior change.

## Observed architecture
Source paths below are relative to the repository; line ranges are from the baseline inspection (verify symbols if line numbers shift).

| Boundary | Source | Current behavior / risk |
| --- | --- | --- |
| Stroke updates | source/blender/editors/sculpt_paint/mesh/sculpt.cc:7506–7525 | Position, Mask, Visibility mark independent CCG flags; Color/Image/FaceSet do not. Existing dispatch already models independent domains. |
| Stroke end | sculpt.cc:8255–8281, 8418–8473 | V18 ID-only uses actual all-step evidence and excludes gravity/cloth/alternative modes; general else marks Position. Do not equate every Face Set brush with pure categories. |
| Mask entry | sculpt.cc:8040–8110 | Pending coordinates must publish before Mask Undo starts; refresh CCG unless native publication preserves view. Time includes possible reshape/evaluation and audit copy/comparison. |
| CCG flags | source/blender/blenkernel/intern/multires.cc:349–384 | Marking goes through evaluated mesh runtime; historical coupling to depsgraph evaluation. |
| ChangeSet | multires.cc:850–895 | Existing SculptChangeSet collects per-domain footprints and revisions; owner/view registry notifications are explicitly authoritative=0. Dirty flag with no PBVH subset promotes that domain to full. |
| General publication | multires.cc:2700–2827 | Early exit on three CCG flags; resolves actual original modifier; routes visibility-only, mask-only and coordinate/layer commit separately. Legacy and RC2 conditions differ. |
| Visibility | multires.cc:3167–3213 | Extract publication rejects pending geometry, validates layout/level, may publish masks then visibility. Exact legacy top level only; RC2 has coarse delta semantics. |
| Mask | multires.cc:3217–3346 | Exact-level mixed pending can publish independently; coarse mixed pending rejects; preflight fault oracle; shared PBVH tags retained when other domains still pending. |
| Re-evaluation | multires.cc:3352–3408 | Existing CCG refresh rebinds evaluator, updates all-node bounds and clears evaluation changes; force rebuild first flushes then frees PBVH. Must not confuse evaluation invalidation with persistent edits. |

## Consequences
1. Extend existing SculptChangeSet / owner observations; do not introduce a parallel authoritative registry or second full geometry cache.
2. CCG dirty flags are intent to publish, PBVH changes are footprints, storage revisions describe content/publication, and evaluator/draw invalidations describe derived view. These are four distinct notions, not interchangeable.
3. Mask and visibility publication can be sequential partial successes. A single atomic cross-domain commit is not established by existing code. A shadow model must represent independently committed/pending domains and preserve unresolved journals after failure.
4. Dirty tags alone cannot prove geometric mutation. The T12 categorical false-positive demonstrates why operation eligibility and actual writes matter.
5. The existing keep-view route is limited to exact native base, no layers, single local modifier, clean other domains; it is not proof of reload equivalence.

## T14.2 proposed observation-only contract
Observe, at stroke start/end, flush entry/exit, undo/redo and rebuild:
- Object/mesh/modifier identity and owner/view generations; level, grid count/area and topology revision.
- Per-domain mutation intent and actual writer route, CCG flags, PBVH node footprint (none/partial/full/unknown), persistent revision, evaluated revision and result (committed, partial, deferred, rejected, no-op).
- Distinguish derived dependencies: geometry invalidates bounds/normals/draw; visibility invalidates draw/selection; color/mask/categories have distinct storage and view policies. Map actual dependencies before changing code.
- Unknown footprint promotes only affected domain conservatively. Stale identity/epoch refuses shadow agreement, never changes native behavior.
- Record native observations and candidate predicted transitions side by side; no tag clearing or publication in shadow path.
- Collect scoped event sequence numbers, not pointers as identity across sessions; bounded trace, opt-in and disabled by default.
- Cover clean no-op, Draw→Color→Mask→FaceSets→Hide, cancelled and alt-mode strokes, pending mixed mask/coords, failed writer preflight, lower-level fallback, undo/redo, mode switch, save/reopen, real rebuild and layer paths.
- Gates: no unexpected native hash changes, existing T12 matrix unchanged, no dropped dirty domain after rejection, compare predictions to observed transitions, memory/time overhead measured separately.

## Open work
Complete call-site inventory of color/category writer, PBVH tags, save and Undo paths, L0 handling and owner/view lifecycle. Add a reference model and test matrix before native telemetry. Profile Draw→Mask and geometry Undo separately from diagnostic snapshot cost. T13 persistence probe currently compares exact channel summary hashes and emits native fingerprints; a hash mismatch is reported, not converted to numeric error. Native displacement fingerprint equality and actual reconstruction route evidence require inspection. Numeric cross-process position comparison, same-process forced rebuild and layer/level cases still to implement. No C++ modification or native build/test performed in this checkpoint.

## T14.2 — Reference implementation checkpoint
The standalone Python contract in tests/t14_dirty_domain_reference.py models three native CCG publication flags only (coords/masks/hidden), not the entirety of the five-channel storage system. Color and ID-only Face Set tag routes are explicitly surface-neutral in this limited model. It compares same-scope observations, requires independently observed native eligibility and published-domain evidence, rejects unexpected tag clearing and distinguishes partial publication from total rejection. Inconclusive is never a PASS. Exact grid selection falls back to PBVH candidates if the supplied exact journal is absent or not a valid subset; no footprint is inferred from a clean flag. 21 unit test methods cover positive, negative, partial, no-op and stale-view cases. Hosted workflow .github/workflows/t14-dirty-domain-reference.yml runs only the standalone tests, not the blocked PowerShell runner. CI result not yet observed; no native shadow integration or independent writer telemetry implemented. Full color/category/persistent revision, topology and derived-view observations remain future work.
The native position journal already exists (multires.cc multires_sculpt_changes_sync, SCULPT_EXACT_DIRTY_GRIDS_CONSUMER_V1_2): it validates exact grid indices as a subset of PBVH candidate grids and falls back to expanded PBVH footprints if validation fails. Preserve that contract. T15 initial latency audit is in T15_LATENCY_AUDIT.md.
