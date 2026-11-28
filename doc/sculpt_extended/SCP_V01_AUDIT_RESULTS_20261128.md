# SCP V01 — audit and results, 2026-11-28

Scope: experimental branch only. Preserve native PBVH, SubdivCCG, DNA/RNA and draw interfaces; do not duplicate Blender 5.4 meshlets, MDI, culling or graphics buffer work. Compatibility with actual 5.4 source remains to be verified.

## Verified CI evidence

[Reference run 46155274962](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46155274962), head b1d2c404a667: Ubuntu and Windows 2022 both passed SCP_FACTOR_STREAM_PASS, SCP_GRID_SPAN_PASS, SCP_FUSED_PAINT_PASS, SCP_SMOOTH_CACHE_PASS and SCP_INCREMENTAL_LAYERS_PASS.

V06/V07 synthetic model: 512 grids, 4225 samples/grid (2,163,200 samples), one-dimensional neighbor halo.

| Changed grids | Dirty grids | Windows full ms | Windows local ms | Windows ratio | Linux full ms | Linux local ms | Linux ratio | Output journal bytes |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|
|1|2|1.6595|0.0074|224.257|0.966822|0.003645|265.246|33800|
|8|23|1.6612|0.0838|19.8234|0.965761|0.041421|23.3157|388700|
|64|191|1.6615|0.6911|2.40414|0.943938|0.368676|2.56035|3227900|
|512|512|1.6584|1.7152|0.966884|0.945691|0.932992|1.01361|8652800|

These are kernel-only synthetic timings, not Blender stroke latency or FPS. Dirty halo construction, journal capture, model copying and publication are excluded. The journal restores derived output only, not authoritative layer data; it is not a complete Undo implementation. Global strength test compares equivalent full evaluation paths, not an incremental strength algorithm. Dense coverage warrants adaptive dispatch, but no universal crossover threshold is established.

## Native integration status

- 559e22a87f44: correctness and integration blockers memo.
- 55ab86fb13bd: opt-in native interior CCG averaging in sculpt_smooth.cc, BLENDER_SCP_GRID_INTERIOR_V04=1. Retains original path for grid boundaries and zero-factor samples. Verify actual neighbor order, boundary classification, floating-point equivalence, mask/hidden behavior, UV Preserve and all callers before enabling by default. Synthetic explicit adjacency baseline is not representative of all native CCG paths.
- b1d2c404a667: native Linux compile workflow.
- [Native run 46155275060](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/46155275060) failed at CMake configuration: GCC 13.3.0 below minimum 14.0.0. No native translation unit compiled in this run.
- 7ebcba7eb822d407188e9729d5c4932847a13388: install GCC/G++ 14 and select both compilers explicitly. Outcome not yet verified at time of audit. Do not claim native build/runtime success.

## Correctness audit and next actions

1. V01 factor stream: preserve first valid insertion and duplicate handling, audit consumer iteration and seam accumulation order. Unsorted dense input can regress; measure native hash consumer, not artificial sorted output.
2. V02 direct grid spans: audit native factor API, masks, hidden samples, texture, pressure, falloff, frontface and symmetry. Avoid bypassing semantics.
3. V03 fused Paint: validate blending, wet paint, density, seam ownership and capture-before-write. Blur/Smear require separate neighbor-dependent paths.
4. V04 Smooth: compare against actual native neighbor traversal, not synthetic explicit adjacency. Test edges, corners, masks, UV Preserve and numerical equivalence.
5. V05 cache: bound memory, define generation keys, lifetime and concurrency; invalidate on topology, level, layer, mask, hidden and Undo changes as applicable.
6. V06 incremental evaluation: derive real dependency closure, including CCG seams, normals, layer support and publication. Benchmark dirty construction and end-to-end costs. Full evaluation fallback for broad changes.
7. V07 regional Undo: journal authoritative state before first write, preserve seam ownership, redo, abort and save/reopen; test repeated overlapping dabs and structural changes.

## Priority by expected potential (not measured native gains)

Highest: Polypaint factor collection, incremental Multires evaluation, incremental layer Strength. High: authoritative regional Undo, fused Paint, interior CCG specialization, scratch reuse and grid parallelism. SIMD after profiling. Persistent GPU compute only after CPU baseline and transfer/synchronization accounting, with CPU fallback.

Proposed shared infrastructure: dirty-region dependency engine, generation-keyed persistent cache, adaptive CPU/GPU dispatcher, authoritative regional transactions. Reuse existing native facilities where possible; avoid a new geometry authority or renderer. Introduce only independently tested opt-in changes, with same-fixture A/B p50/p95, memory and exact correctness checks. Include first/warm dab, narrow/broad coverage, seam cases, Undo/Redo and save/reopen. No native performance gain is established yet.

Next gate: verify corrected native CI, then native Smooth equivalence and profiling; prioritize actual Polypaint/Multires integration over additional synthetic-only benchmarks. Stable/main untouched.
