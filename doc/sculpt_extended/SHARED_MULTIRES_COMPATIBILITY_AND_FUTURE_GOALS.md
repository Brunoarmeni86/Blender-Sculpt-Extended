# Shared Multires — compatibility and future development objectives

Decision recorded 2026-12-02, following T12.3-B. Scope: BSE Sculpt/Multires core; preserve Blender interoperability and reduce upstream coupling before the planned 5.4 port. These are design requirements and research enablers, not implemented features, guaranteed compatibility or measured speedups.

## Compatibility contract

- Retain native Mesh, Multires modifier, CD_MDISPS, GridPaintMask, standard attributes and evaluation paths wherever possible. Do not replace native persistent storage merely to unify the registry. Common ownership/transaction interfaces wrap specialized payloads.
- Runtime identities, generations, caches and diagnostic accounting must not require a DNA change or be serialized as valid runtime tokens. Preserve standard CPU paths; GPU/CUDA optional, no mandatory dependency.
- Keep existing RNA/Python APIs and standard operator semantics unless an explicitly documented extension is required; audit external changes, generic attribute writers, mesh replacement and memfile Undo. Default unknown coverage to invalidation, not cache reuse.
- Preserve older BSE schema readers (including legacy point-domain Face Sets); any new persistent extension must be versioned, validated and fail safely. Do not silently downgrade or overwrite retained high-resolution data.
- Compatibility is directional: standard -> BSE, BSE -> BSE across versions, BSE -> standard (native data), and standard save/reopen of a BSE file are separate gates. Unknown extended fields may be discarded, so do not promise lossless round-trip through standard Blender.
- Design an explicit Export Standard Blender workflow on a separate copy: consolidate visible sculpt layers to native displacement when validated; convert retained color/category data into representable native attributes on an explicitly selected target mesh/level; preserve native mask and supported visibility where representable. Report precision, level, topology, layer editability and category losses; keep source file untouched. Refuse conversion when integrity cannot be established. This is a future feature, not an available exporter.

## Architecture and performance constraints

Keep BSE Core portable where feasible (identity, domain/projection contracts, sparse transaction planning, protection, revision dependencies, tests). Isolate version-specific adapters for DNA/RNA, original/evaluated ownership, CCG/PBVH, Undo, draw/GPU and file I/O. Avoid a parallel independent storage, undo or cache engine for each feature. No direct merge of experimental branches into upstream/main.

Separate payload identity from content, representation/storage, composition/metadata, topology and evaluation/view revisions. Distinguish name change from value change and active-slot transfer from creation. Establish exact lifecycle and external mutation coverage before any cache reuse. For independent consumers use explicit dependency masks and dirty-region acknowledgements; do not clear pending persistent work when acknowledging a view.

No unconditional whole-mesh scans, full copies, new global locks, mandatory GPU synchronization or per-dab heap allocation introduced in the interactive hot path. Use sparse staging and native payload ownership, budget for allocation/metadata/Undo/staging and measure CPU RAM plus VRAM separately. Conservative invalidation is acceptable until authority is proven. Compare against both standard Blender where features overlap and the known-good BSE baseline; establish thresholds from measured variance and do not claim gains from reference-only CI.

## Future work dependency map

| Existing or planned stream | Benefit of shared core | Additional work still required |
|---|---|---|
| Polypaint Compute / Paint Blur Smear | Direct: attribute identity, exact dirty ranges, resident GPU buffers, selective transfers | Native CPU/GPU parity, sync completion, buffer lifetime and benchmarks |
| Sculpt Layers HR and L0 | Direct: sparse payloads, composition revisions, selective Undo | Stable layer IDs, weights, topology remap, native visual verification |
| Quad Face Sets / Mask / Visibility | Direct: common resolver, protection, transaction and persistence | Cell migration policy, all operators and levels, seams, extraction and Undo |
| Physical brushes / XPBD / Warp | High: persistent contact identity, protected footprints, local edits, CPU/GPU sync | Solver, material plasticity, narrow contact, collision and continuity validation |
| Quick Pose / Posed Symmetry | High: stable topology separate from evaluated deformation | Pose representation, rest/deformed correspondence, tangent-frame transforms, layer interaction |
| Shared Microgeometry / LOD / microdisplacement | High potential: explicit payload ownership and residency | Adaptive evaluation, crack-free transitions, streaming, Cycles adapter |
| Baking at HR | High potential: selective reuse of geometry/attribute evaluations | Raycast/acceleration structures, UV correctness, actual baking timing |
| Mesh Wrap / detail transfer | Useful: stable bindings and non-destructive selective transfers | Cross-topology correspondence, landmarks, reprojection and error metrics |
| NanoMesh / instances | Indirect: dirty updates and memory/accounting principles | Separate instance representation and benchmarks; no forced dependency on Multires |
| General Cycles performance | Indirect; possible shared geometry interfaces | Renderer-specific work, profiling and memory/quality validation |

Future research (not new pre-port mandatory scope): sparse/compressed sculpt layers; independent layer masks; Polypaint Layers; adaptive sparse Undo budget; GPU-resident buffers and optional out-of-core streaming; incremental checkpoints; non-destructive multichannel composition; async staging with explicit ownership/cancellation; selective detail transfer. Keep these deferred until the relevant core gates pass; no speculative implementation in T12.3.

## Acceptance matrix

| Gate | Evidence required |
|---|---|
| Standard baseline | Open unmodified standard files in BSE; compare original/evaluated positions, native displacement, UVs, native attributes/masks, modifiers and topology; exercise normal Sculpt/edit/save/reopen and RNA scripts. |
| BSE compatibility | Open previous supported BSE fixtures, all retained levels and layers/color masters; save/reopen; check exact discrete IDs/bitmaps and agreed numerical tolerances for geometry/color; unknown schemas safely refused or preserved. |
| Standard export | Open a separately exported copy in the target standard version, inspect geometry and standard attributes, report losses and compare source before/after; test standard re-save as a separate directional case. |
| Native stability | Windows and Linux builds, mixed channel native Undo/Redo, external edits, topology changes, file restore, fault injection, no-op/failed operation and stale owner/view tests; no silent mutations on refusal before commit. |
| Scalability | L0/L1/L3/L5/L7 and representative dense fixtures; Paint/Blur/Smear, geometry, masks, hide and extract; measure p50/p95 latency, commit/undo time, allocated/staged/dirty bytes, peak RAM/VRAM, CPU/GPU completion. Report variance and regression versus pinned baselines. |
| Portable boundary | Inventory all core/adapters and upstream API deltas, compile reference tests independently, validate a coherent 5.2.3 candidate, then selective port on isolated 5.4 branch. |

### Implementation order remains unchanged

T12.3-C/D: revisions and indirect writer audit; T12.3-E/F: native scoped writer contract and Mask pilot; T10.3-B: real Quad staging only; T12.4: native atomic transaction publication; T10.4: common resolver integration; T12.5/T10.5: sparse Undo, memory and versioned persistence; T11: measured CCG/CPU/GPU improvements; T12.6: compatibility and cumulative validation; then port. Do not block the port on unrelated future research, but do block it on core integrity, compatibility and known-good native validation.

Status at this checkpoint: reference Actions at 95bb4d24e389, 4eee0ec92838 and 340da28b568b completed successfully. No new native build, compatibility matrix, performance gain, export implementation or exhaustive writer coverage proven. This decision changes documentation only.
