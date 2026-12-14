# SYM01 — comprehensive operator audit after SEP13E5F2B

User directive, 2026-12-14: after the current Separate tranche, audit every Symmetrize and Symmetrize with Mask operator. This is a queued implementation/audit priority, not a test result.

## Inventory first
- Enumerate registered operators, RNA properties, UI/menu/keymap entry points, wrappers, native C/C++ implementations and any bundled Python operators in the actual FULL BSE branch. Include native Edit Mesh and Sculpt Symmetrize, Dyntopo, Multires, masked variants, axis/reference-plane variants, and any layer-specific versions actually found. Do not infer implemented operators from names or roadmap.
- Distinguish topology-changing symmetrize, correspondence-only reflection, brush symmetry, and mirror modifier. Trace sharing of kernels and actual operator routes.
- Audit original Mesh/BMesh/Multires master ownership, topology changes and corner IDs, displacement tangent-frame reflection (not a naive sign flip), High/Axis/Low, mask/visibility/color/Face Sets, UV/crease/shape-key behavior, layer strength/visibility and Preserve Other Layers, journal invalidation and PBVH/CCG retirement.
- Verify mask semantics from actual UI/code: source versus target, protected mask=1, unmasked=0, fractional transition, inversion, hidden vertices, plane seam and selected subset. Test documented behavior, not an assumed shared mask convention.

## Qualification gates
1. Compare standard behavior with pinned CLEAN/FIX02 and unmodified Blender where applicable; test all six axis directions, plane offsets/reference orientations where supported, exact source retention and target reflection, seam welding/topology, normals.
2. Ordinary mesh, Edit Mesh, Dyntopo, Multires L0-L7 (higher only where feasible), multiple layers with distinct data, zero/full/partial masks, disconnected and connected regions. Include boundary cases, hidden geometry, per-channel witnesses and active layer versus other layers.
3. Exercise Undo/Redo, cancel/rollback, save/reopen, change level, layer strength/visibility, repeated symmetrize; ensure no lost residual corrections or stale cache pointers. Verify unsupported operations refuse before mutation.
4. Benchmark warmed runs, CPU time, memory peaks and GPU upload/invalidation on matching fixtures, compare normal and optimized paths, track XPERF/EXTREME and porting 5.4 compatibility. Do not claim performance without native measurements.
5. Native interactive and background qualification before ordinary enablement. Keep verified builds and FIX02 immutable. Separate production qualification (connected cuts, multi-layer, high resolution, readers) remains open rather than being silently declared complete.
