# 17 — Full fork coverage mandate (2026-12-22)
User requires comprehensive coverage, not only Sculpt/Multires. This is a scope register, not a completed census. Preserve existing AUDIT_MASTER and extend it without duplication.

## Coverage lanes
17A Cycles/rendering: CPU/GPU kernels, CUDA/OptiX/HIP, BVH, geometry synchronization, displacement, memory, scheduling, denoising, build flags and benchmarks. Recover historical experiments before proposing changes.
17B Core: allocator, threading, task scheduling, depsgraph, RNA/DNA, serialization, undo, caching, I/O.
17C GPU/Draw/viewport: buffers, shaders, retirement, overlays, rendering backends.
17D Geometry: mesh, BMesh, modifiers, subdivision, remesh, geometry nodes, attributes.
17E Sculpt/paint: reuse existing 01–08, physical brushes, deformation, experimental branches.
17F Animation, rigging, shape keys, Draw Transport, sequencer, compositor, UI, Python/add-ons, import/export and interoperability.
17G Build, dependencies, packaging, CI, tests, licenses and assets; reuse 13 and 15.
17H Historical branches, rejected experiments, superseded patches, unmerged work, flags, defaults and recovery.

## Census method
Inventory all refs and exact upstream bases, full rename-aware diffs, commit history, unique blobs and paths, classify native code/tests/docs/assets and generated files. For every changed component record source path/symbol, commit, upstream counterpart, intent, dependencies, ownership, flags, default, tests, benchmark, known failures, provenance and disposition. Distinguish unchanged upstream components from modified components; do not imply changes exist in every lane. Include abandoned or disabled code with reason and recovery instructions. Track coverage by actual enumerated changes, not subjective percentages. Cross-link existing audit chapters. Cycles-specific modifications are not yet established by this register.

## Gates
Documentation-only scope expansion. BUILD10 protected; M05-only implementation freeze unchanged. No new optimization, port implementation, flag promotion or release certification. Independent build and handover remain NOT RUN. Next: full ref/diff census and Cycles historical recovery, then remaining lanes; publish evidence and unresolved gaps.

## Recovered evidence
[17A Cycles](17A_CYCLES_RENDER_PERFORMANCE_AUDIT.md), [17A01 baking/mapping](17A01_BAKING_MAPPING_MICROGEOMETRY.md), [17H01 historical refs](17H01_HISTORICAL_BRANCH_DISCOVERY.md). Partial census; no implementation or release admission.

[17A02 native bake/Cycles frame](17A02_NATIVE_BAKE_CYCLES_FRAME.md) recovers implemented fixes and limited native results. [17H02 branch pins](17H02_BRANCH_PINS_20261222.json): 162 refs, 158 unique heads. [17H03 tags](17H03_TAG_PINS_20261222.json): BLOCKED by connector, not evidence of zero tags. Full diffs pending.

## Expanded preservation evidence — 2026-12-22
19A–H ownership, viewport, GPU, core, DNA/RNA and Undo; 20A–B Sculpt/topology/animation/data; 20C–D Cycles core native source differences; 20E_CROSS_SUBSYSTEM_PRESERVATION.md dependency order and qualification limits. Cycles design-only experiment does not imply donor core is unmodified. Native evidence and full ancestry remain open.
