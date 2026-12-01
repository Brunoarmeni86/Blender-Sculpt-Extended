# Flo-Dynamics / Sculpt Extended integration research

Status: research only; no external source imported, no runtime changes. Source candidate: Flo-Dynamics demo 1.0.0 Windows x64, https://drive.google.com/file/d/1dJVXj-K4D7BnRrwNqjLpCHoYcjkf_uaw/view . Prior audit observations require independent source verification before implementation. Verify GPL-3.0-or-later headers and third-party notices, record archive SHA256 and exact source locations before copying any code.

## Architecture decision — 2026-12-01

Three independent product tracks, with shared infrastructure but distinct runtime contracts. This decision supersedes any earlier implication that all physical brushes must use a temporal solver.

### A — Physical Sculpting (interactive, artist-directed)
One Universal Physical Brush with independent tool and material presets, editable and saved as Brush Assets. Existing Push, Press, Smear, Scrape, Gather, Melt-like relaxation, Grab and Roll behaviors become presets of shared interaction primitives where feasible, not separate solver forks. Preserve tool geometry, pressure, falloff, continuous swept coverage, persistent plastic deformation, friction, conservative redistribution and local detail transport. Native Brush Adapter is an optional second entry point: native brush produces desired displacement/target field, physical core constrains it. Start with Draw, Clay, Clay Strips, Crease, Pinch, Grab, Flatten and Scrape; expand only after parity. Physical Influence zero must execute the original path exactly; intermediate values adjust constraints rather than blindly blending invalid geometry. No mandatory temporal evolution after stroke, no dependency on full simulation. Use cheap analytic/surface/local constraint methods first.

### B — Simulation Sculpting (genuine temporal material evolution)
Separate runtime and UI, retaining V31 simulation as a distinct development track pending repository audit. FEM elastoplastic Flesh/Clay, MPM flowing Clay/Melt/granular materials, XPBD Cloth/Gel and optional Tear/fracture. Maintain velocity, rest state, constitutive history, time integration and adaptive substeps. Modes: Stroke Simulation (during stroke), Relax Simulation (bounded post-release evolution), Live Simulation (explicit start/stop and commit). Define cancel, pause, commit and undo semantics; no unbounded background evolution by default. Topology-changing fracture is opt-in and excluded from ordinary Multires deformation. Flo-Dynamics numerical research is primarily relevant here, with selective transfer to A only when it improves artist-directed behavior and latency.

### C — Artistic Sculpting (independent)
Keep Smooth Very Strong and ZBrush-like Clay Strip unchanged by default. No mandatory physical solver, no regression in existing assets. Optional adapters must not replace the baseline.

### Shared infrastructure and contracts
Share swept stroke sampling, PBVH region selection, collision queries, GPU pools, profiling, masks, symmetry, face sets, UV/detail transport and undo transactions where compatible. Separate solver state and execution policies. A material state belongs to the object/region with explicit revision and invalidation on native edits, topology change, level change and undo; B has its own temporal state. Do not silently transfer incompatible histories between A and B. Use explicit conversion or reset. CPU fallback must not silently skip affected regions. Preserve Multires topology and corner attributes. Separate user-facing tool presets from material presets and backend selection; backend selection remains internal unless advanced diagnostics require it.

### Work packages and gates
- A01 audit current shared artistic pressure/flux and stroke code; map existing presets and native hooks.
- A02 universal tool/material schema, preset migration and persistent state contract.
- A03 continuous contact, accumulation, conservative flow and thin-surface handling.
- A04 native adapter prototype and exact zero-influence regression tests.
- A05 calibrate all presets, benchmark latency and Multires detail preservation.
- B01 isolated CPU FEM/XPBD/MPM references and numerical tests.
- B02 topology-aware embedding and robust continuous contact.
- B03 temporal lifecycle, state snapshots and GPU parity.
- B04 guarded simulation sculpt integration, Flesh/Clay/Cloth first; Melt/Tear later.
- C01 baseline regression tests independent of A/B.
- Shared gates: compare same fixtures, exact undo/redo including state, no cross-sheet coupling, mask boundaries, UV distortion, p50/p95 and memory. B additionally tests timestep convergence, relaxation, conservation and pause/cancel/commit. A additionally tests dab-frequency invariance and immediate stable release. No implementation or performance claims until verified.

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
Run A01 and B01 independently. For A, prioritize existing core consolidation and native adapter parity. For B, first standalone CPU reference and tests for FEM plasticity and embedding; then GPU parity, then guarded simulation adapter. Keep C regression gates active throughout. Do not copy demo restrictions or redistribute bundled binaries without license review.
