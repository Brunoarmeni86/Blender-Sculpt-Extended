# Artistic and volumetric roadmap — 2026-11-29
Status: design checkpoint only. Keep PR #27 experimental; no merge or production behavior changes. Do not equate reference CI with Blender runtime validation.

## Decisions
Reuse existing D11–D15 code where verified, not a new brush framework. Keep Smooth Very Strong and a single ZBrush-like Clay Strip as artistic baseline; add directional Chisel. Flesh/Melt are dedicated material experiments, not a proliferation of near-identical surface brushes. Keep the volumetric solver independent.
 
## Existing foundation (PR #27)
- artistic_plane_v31d1111.hh already adapts SculptGL Flatten (MIT attribution), captures fixed plane and computes subtractive dose response. Extend with directional tool frame, swept flat/bevel/V/gouge profiles, edge hardness, controlled progressive removal. Do not double apply falloff or pressure.
- artistic_swept_v31d1111.hh integrates motion/time exposure on fixed patch; 8192 vertices / 256 substep budget; host supplies seeds/visibility. Integrate actual swept PBVH selection, stable deduplication, surface component/visibility filtering, thin features and variable radius/pressure. Keep CPU reference. No missed surface or backside changes.
- artistic_workset_v31d1112.hh packs SoA and CSR host-side; artistic_csr_smooth_v31d1112.hh is reference candidate. Reuse shared contact, workset, geometry acceptance, undo and sparse writer. Avoid double masking.
- Warp pressure and paired flux are partial GPU offload; CPU chart/geometric acceptance remains. See D11_12_13_ARTISTIC_GPU_PLASTIC_HANDOFF_20261126.md. Preserve fallback and native undo.
- D11.13 scalar compaction is not a deformation tensor or volumetric strain. Do not claim real elasticity or mass conservation.
 
## Implementation sequence
B01 audit current branch and unified build before integration. Keep baseline fixtures and verify native compile.
B02 shared stroke-lifetime context, swept PBVH, geodesic/visibility guards, stable overlap and dose. Preserve native baseline.
B03 Clay Strip: directional plane/stamp, stable buildup, overlap without plateau/edge steps. Compare with native and SculptGL. Chisel: reuse plane and swept contact; one-sided subtractive response, orientation via stroke/pen, attack angle, edge profile; mesh mode must not pretend to support cutting topology.
B04 GPU: persistent device workset/adjacency, dirty index writes, bounded allocations, adaptive dispatch measured end-to-end, coalesced SoA, reduce dispatch and readback only when correctness permits. Preserve CPU reference and native Blender ownership. Compare CPU/Warp/native compute feasibility; no claim of zero-copy interop without verification.
B05 Smooth Very Strong/A3: preserve working behavior, investigate C9 normal motion loss and UV corner discontinuities. UV Preserve must not mean freezing normal displacement. Run identical stroke tests with/without UV preserve.
B06 Flesh/Melt: only after stable artistic baseline; compare XPBD/Kelvinlets and surface flux against dedicated volumetric materials.

## Original volumetric goal (V25-B/V31)
Not just voxel remeshing or SDF booleans. Represent actual interior matter and persistent material state to enable plasticity, viscosity, flow, deformation, contact/collision and genuine shape/topology changes: Liquify, Melt, tearing/fracture, fusion, growth, material separation. Explicitly distinguish SDF geometry from constitutive material simulation.
V01 sparse narrow-band SDF, local GPU updates, add/subtract/smooth CSG, reconstruction quality and memory benchmark.
V02 mesh-to-particles/grid and local MLS-MPM/APIC or PBD baseline with persistent state, controlled contact, mass/volume diagnostics, no full mesh conversion each dab; verify robustness for thin/open surfaces.
V03 surface bridge: topology-preserving deformation while feasible; explicitly opt-in local reconstruction for topology changes; preserve unaffected mesh, transport UV corners, masks, color, Face Sets and details where meaningful. New topology cannot promise exact existing UV. Test Undo/Redo; Multires, layers and posed symmetry are future compatibility gates, not current claims.
V04 actual material tools (Melt/Liquify/Tear/Flesh), collision and fracture with explicit topology/attribute ownership. Keep solver and sculpt UI separable. Consider cross-topology morph/transition attribute export as adjacent research, not a validated feature or confirmed original volumetric requirement.
 
## External reference audit queue (verify source and license before copying)
- https://github.com/khanhha/digital_sculpting — Clay Strip and adaptive topology; compare orientation and stamp falloff.
- https://github.com/stephomi/sculptgl — Brush.js, Flatten.js, Smooth.js, Crease.js, Pinch.js; compare proxy accumulation, planar tools, smoothing. Existing attributed adaptation is retained.
- https://github.com/joeedh/sculptcore — inspect actual GPU execution, topology/attribute interpolation, not just README.
- https://github.com/CyberdyneCorp/ClayCore — independently verify claimed architecture, source, benchmarks and licenses.
- https://github.com/fbsamples/sculpting-and-simulations-sample — regularized Kelvinlets; elastic displacement, not persistent plasticity or collision.
- https://github.com/chamchi0809/clay-engine and https://docs.swmansion.com/typegpu-kit/source/sph-sculpt/ — assess SDF + local material simulation separately; verify actual code.
- https://github.com/NVIDIA/gvdb-voxels and https://github.com/AcademySoftwareFoundation/openvdb — sparse GPU volume representation options; check dynamic updates and licensing.
 
## Acceptance
Matched strokes at different event rates, overlap, radius, density, pressure, masks, thin geometry, symmetry and UV seams; compare p50/p95 total dab/first dab/warm latency, transfers, allocation, dirty nodes, positions, UV movement and Undo/Redo. Measure GPU on actual CUDA hardware (skip is not pass). Full host compile and runtime are separate gates. Do not merge main or enable unvalidated features by default.

## Follow-up source inspection and broader representation research
Directly read SculptGL Brush.js (current vs proxy positions for radial brush; clay uses area normal/center and radius-relative plane offset), Crease.js (radial pinch plus concentrated normal displacement), Smooth.js (full Laplacian, tangent projection, normal-only projection); inspect licenses before further adaptation. In Oculus Medium code/deformation.h the CPU prepares motion/deformation/Kelvinlet parameters once and the per-vertex integrators are suitable for GLSL. Use this separation as an architectural reference, not a claim of tested speedup. Digital Sculpting's README confirms brush list and adaptive topology; source subdirectory access blocked in web retrieval, so do not claim inspected Clay Strip implementation. Sculptcore, ClayCore and Clay Engine require deeper source audit.
 
Broader representation goal to investigate (related to earlier Sculpt Extended multiscale discussions; not yet confirmed as original V25-B requirement): coarse active geometric proxy or adaptive narrow-band field for large-scale edits, original high-res mesh and/or compressed microdetail carried separately; transport displacement/detail and attributes, refine only affected regions, avoid global conversion. Compare against conventional multires and virtual resolution without requiring volumetric storage. For fixed topology, preserve mesh identity; for free topology, local reconstruction plus provenance and confidence attributes. Research cross-topology morph with controllable local transition field as a separate optional application; validate correspondence rather than simply interpolating SDFs. No claim that a volumetric representation alone is more memory efficient or automatically preserves UVs.
