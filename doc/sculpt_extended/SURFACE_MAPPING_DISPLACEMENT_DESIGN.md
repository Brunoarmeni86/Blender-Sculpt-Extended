# Surface Mapping & Displacement Engine — SM00 / SD00
Status: design only, no implementation or performance claims. Base: main.

## Verified fork audit
- MOD_displace.cc blob 120f5b1126919f5792dac51f4830dba96929320b: MOD_get_texture_coords (273), BKE_texture_get_value_ex (181), image pool (310), legacy texture dependency tracking (115). Preserve existing behavior; audit corner-to-vertex UV ambiguity before new mappings.
- MOD_multires.cc blob 966628659efae7d2aeade10d5b03140e22c2a3af: existing texture displacement UI (1118), bake operator (1140), mapping dependencies (151–160), evaluator attachment (602,651,845), grid averaging and normals (669–670). Extend existing implementation, do not introduce a duplicate modifier.
- subdiv_displacement_multires.cc blob f0cfc07973e61f272eb3683bcdc21fc89e00e96a: existing visible sculpt layers are filtered during initialization; native MDisps and layer contributions are transformed to object space and averaged across adjacent grids; procedural scalar displacement is added afterwards with nearest grid-mask sampling. Texture contribution is deliberately not seam-averaged at this stage. Audit final CCG stitching versus mesh evaluation for seam parity. Attachment currently requires CD_MDISPS. Review behavior with absent grids before changes.
- Remaining audit: locate multires_texture_displacement_sample implementation, sculpt bake operator, reshape/undo, RNA/DNA serialization, render mesh versus CCG and GPU shaders. No assumption of completeness.

## Shared contract
SurfaceSample: surface identity/revision, base face and patch index, local parametric uv, rest and current position, normal, dPdu/dPdv, optional chart ID and chart UV/Jacobian. Separate immutable mapping descriptor, geometry-dependent mapping cache, and texture sampler. CPU reference first; batched SoA GPU adapter later. No Cycles dependency in BKE. Consumer-specific adapters for legacy texture, image, supported pure shader expressions, Cycles and viewport. Unsupported or cyclic dependencies rejected explicitly. Preserve color/data space, filtering and units. Normal maps transform from mapping tangent frame to output frame.

## Mapping modes
Legacy unchanged; Rest Position (persistent attribute with explicit reset); adaptive projection (exact triplanar baseline first, approximate plane pruning opt-in); Surface Flow (2-RoSy field from curvature and artist guides, confidence near umbilics, constrained smoothing, Poisson integration into charts); Patch mapping (OpenSubdiv/Ptex local coordinates plus adjacency and chart transforms); geodesic distance/direction as separate outputs, not promise of global bijective UV. Periodic seamless mapping distinct from export atlas. Nonperiodic images require chart seams and padding. Evaluate fields at coarse/intermediate level, refine only where error warrants. Track orientation, foldovers, singularities and distortion. No remeshing guarantee: invalidate or explicit reprojection on topology edits.

## Displacement
Existing Displace: add opt-in shared mapping adapter first, explicit corner ownership policy for UV discontinuities, preserve old enum values. Existing Multires: reuse procedural evaluator and sculpt layers; introduce procedural layer descriptors only after audit of ownership/serialization. Canonical geometric seam policy independent of texture chart seams; compare existing behavior, continuous mode reconciles object-space displacement at shared points. Sharp boundaries require explicit policy. Scalar uses defined pre-procedural normal; vectors use documented local frame; sum in common object space. Masks and filtering documented. No per-layer full-resolution coordinate arrays.
Define base S, native sculpt D, procedural contributions P. Evaluated surface S+D+P. Sculpt writes must not silently accumulate P into D. Audit inverse/reshape and undo; initial prototype read-only during sculpt or disable procedural preview during destructive operations until safe. Explicit Apply/Bake operation transactional and undoable. Prevent double application at lower levels and between shading and geometry. Frequency filtering based on local sample footprint; LOD optional later.

## Milestones
SM00 audit/design; SM01 CPU contract and fixtures; SM02 rest coordinates and legacy parity; SM03 shared Displace/Multires adapter; SM04 patch adjacency and seam tests; SM05 field/guide solver; SM06 chart integration and distortion diagnostics; SM07 derivative-aware sampling; SM08 GPU batches and memory budget; SM09 procedural layer stack and safe sculpt/undo; SM10 shader editor/Cycles/EEVEE/GN adapters; SM11 Ucupaint and UV/UDIM baking; SM12 Microdetail/LOD integration after validation.
First implementation scope SM01–03 only, feature gated. Do not copy external code without license audit.

## Test gates
Fixtures: plane, cube, sphere, torus, poles, n-gons, mirrored UV, UV seams, thin shell, nonmanifold, deforming creature, multires levels 1–7. Compare analytic height and vector samples, scalar/normal error, edge gap, chart Jacobian and foldovers; test identity/rest motion, grid orientation, mask, save/reload, undo, reshape, subdivision changes, disabled mode parity and CPU/GPU tolerances. Resolution ladder 1/6/25/100M quads as hardware allows; 2/4/8K textures; 1/8/32 layers. Measure cold/warm evaluation, p50/p95 update, peak RAM/VRAM, transferred bytes, cache invalidation, preparation and shader sampling separately. Report OOM/unsupported explicitly. No speedup promises.

## References
https://geometry-central.net/surface/algorithms/direction_fields/
https://geometry-central.net/surface/algorithms/stripes/
https://libigl.github.io/libigl/tutorial/
https://www.cs.cmu.edu/~kmcrane/Projects/StripePatterns/
https://vis.uib.no/wp-content/papercite-data/pdfs/lichtenberg_2018.pdf
https://projects.blender.org/blender/blender/src/branch/main/source/blender/blenkernel/intern/subdiv_displacement_multires.cc
