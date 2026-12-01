# Flo-Dynamics / Sculpt Extended integration research

Status: research only; no external source imported, no runtime changes. Source candidate: Flo-Dynamics demo 1.0.0 Windows x64, https://drive.google.com/file/d/1dJVXj-K4D7BnRrwNqjLpCHoYcjkf_uaw/view . Prior audit observations require independent source verification before implementation. Verify GPL-3.0-or-later headers and third-party notices, record archive SHA256 and exact source locations before copying any code.

## Preserve existing baselines
Keep Smooth Very Strong and artistic Clay Strip independent. Compare against D11–D15 and XPBD Grab; do not replace working paths. Native sculpt integration must respect PBVH Mesh/Grids/BMesh, masks, face sets, symmetry, UVs and undo. No topology changes in Multires deformation path.

## Research tracks
- FD01: inventory source, dependency graph, provenance and licenses; compare native sculpt_cloth.cc, elastic deform, clay strips, existing artistic pressure/flux kernels and digital_sculpting.
- FD02: isolate FEM corotational shape/volume constraints and plastic rest-state update; compare shape matching and XPBD. Test rigid rotation invariance, inversion, volume error, residual deformation.
- FD03: topology-aware tetrahedral embedding, independent physical resolution, differential detail transport; prevent coupling across nearby disconnected sheets. Continuous surface mask constraints using barycentric weights.
- FD04: swept stroke coverage, continuous contact, inverse-mass-aware collision constraints; test thin sheets and coincident particles. Explicit pool exhaustion fallback.
- FD05: local MPM/APIC, constitutive models, sparse tiles, fixed-point accumulation overflow and boundary normalization. Compare with FEM for Clay; reserve MPM for actual flow.
- FD06: artistic target fields, pressure/falloff separated from material state, persistent stroke context, adaptive substeps and deterministic undo of geometry AND material state.
- FD07: GPU residency, CUDA graphs, batched dirty-region transfers, CPU fallback, profiling on RTX 3080. Measure p50/p95 including readback and PBVH update; no claimed speedups before tests.
- FD08: optional Cloth/Melt/Tear; topology edits separate from Multires; transfer corner attributes and UVs explicitly.

## Acceptance gates
Compare native Blender, existing artistic engine, isolated reference and hybrid on identical fixtures: sphere compression, permanent imprint, overlapping dabs, swept coverage, thin membranes, nearby sheets, gradient masks, Multires L7 details, dab-frequency invariance, exact undo/redo. Record volume error, penetration, displacement continuity, UV distortion, p50/p95 latency, VRAM and failures. Initial aspirational latency 8–16 ms; not measured. Keep experimental flags off by default until gates pass.

## Implementation order
First standalone CPU reference and tests for FEM plasticity and embedding; then GPU parity, then guarded sculpt adapter. Do not copy demo restrictions or redistribute bundled binaries without license review.
