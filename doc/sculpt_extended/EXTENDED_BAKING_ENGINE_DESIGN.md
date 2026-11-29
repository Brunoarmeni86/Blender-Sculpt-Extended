# Extended Baking Engine — EB00
Design and initial source audit only. No runtime tests or implementation claims. Separate branch from main; integrate Surface Mapping Engine through an optional shared contract later.

## Verified fork source inventory
- render/intern/multires_bake.cc blob 2264ce55eeb7e325c9ba6786a2293a20bf734068: 2615 lines; HQ 4x4 default and 1/2/8 diagnostic sample sides (705–732); coverage, tangent conventions, face parallelism and spinlocks (1182,1847,2048); high-res mesh creation (2076,2229). Preserve coverage ownership, center scalar displacement and normal/vector conventions. Profile before replacing locks or allocations.
- render/intern/bake.cc blob 1ac97daa199257130b90e68a1887268f8f63a155: high-to-low projection parallelized (544,606), UV population (709). Audit deterministic overlapping UV ownership, per-image triangle loops, ray object traversal and tangent conversion.
- editors/object/object_bake.cc blob bc94963870015eadf33064f8ce10ef0cfcf2392b: dedicated Multires dispatch (327,423,514).
- editors/object/object_bake_api.cc blob 6d0fed6676a1c10583cee18aa074e0c2d12d4e44: UV populate (1343), engine setup (1423), projection (1652), engine execution (1672,1693), tangent conversion (1738,1772), margin (310,404). Instrument each stage.
- intern/cycles/blender/session.cpp blob 66825b562c910c98c976fdc1b94f10ef1b882584: BlenderSession::bake (672+) sets bake target, syncs camera/data, configures pass, loads builtin images, resets session, starts/waits, restores denoiser/shadow state. Existing session reuse may already avoid expensive work; measure actual rebuilds rather than count calls. Audit persistent data lifecycle and cancellation.
- intern/cycles/scene/svm.cpp blob 76c8bf2f8f33d2398dd8c9d33aaaf0da6d6bf05c: derivative stack allocation (201), stack_zero_incomplete_derivatives (504), mark_nodes_requiring_derivatives (999). Missing derivatives zeroed in this path; do not conflate texture footprint derivatives with bump finite differences.
- intern/cycles/kernel/svm/svm.h blob 59ad472e305cb24947825a528ff408ee0f8c4daa: conditional jumps (177,185), AOV output (582–592). Reuse as reference for multi-output; no assumption AOV semantics equal baking.
- intern/cycles/integrator/path_trace.cpp blob 3833fdd86dc82f240aa20572ca8f822d0adf7d82: parallel work scheduling. Detailed kernel and texture cache audit remains open.

## Architecture
BakeRequest: immutable evaluated scene identity, target geometry/UV revision, source geometry, projection/cage settings, sample policy, ordered typed outputs, color space, tangent convention, margin, overlap policy, device budget. BakeSession owns evaluated resources and dependency-keyed caches, cancellation token and transactional output staging. BakeSurfaceSample contains object/primitive/patch identity, barycentric or patch UV, position, normals, tangent frame, derivatives and coverage. Optional Surface Mapping adapter; no dependency on unfinished branch. Shared geometry cache, UV correspondence, ray query service, output tile scheduler and memory pool. Keep Blender core independent of Cycles internals.
Backends: native reference; direct parametric Multires; Cycles expression evaluator for supported pure socket graphs; ray query backend; Cycles transport fallback. Classify dependencies transitively; reject unsupported contexts or fallback explicitly. No silent approximation.

## Geometry and Multires
Tile-owned UV rasterization with stable primitive order and reference tie rules; compact valid samples only if measured benefit. Preserve 4x4 HQ default and diagnostic 8x8; adaptive sampling opt-in with error checks. Cache patch/grid coordinates and tangents; avoid high-res materialization only when equivalence proven, including intermediate reference levels. GPU batch CCG sampling with bounded memory, seam and n-gon parity. Share compatible geometry samples across normal, scalar/vector displacement, position, masks, polypaint, face sets and attributes. Evaluate procedural Multires layers consistently with render and sculpt; never double apply. Ray queries: baseline Blender BVH/Cycles OptiX, investigate Embree grid and conservative hierarchical grid BVH. Preserve cage semantics, transforms, thin surfaces and exact leaf intersections.

## Shader and Ucupaint
Persistent session and native socket request API before new compiler. Multi-output dependency DAG with shared subexpressions only under identical context (coordinates, derivatives, color space, object, ray state, random seed). Reuse existing SVM optimizations and conditional jumps; profile stack/dispatch. Direct SVM kernel for pure expressions only after parity tests. Audit upstream Cycles texture cache support for generated/packed/dirty images; distinguish source texture cache from computed graph cache. Graph partitioning by register pressure, texture traffic, reuse and compile cost; optional JIT and superinstructions after profiling. Bump: compare analytic derivatives to reference finite differences; preserve discontinuity semantics. Ucupaint fixtures include transfer_uv RGB/alpha, shared masks, long layer chains and smooth bump. UV reprojection cache for compatible images; normal frame transformation and filtering required. Native API not a Ucupaint fork. Shader Editor Bake Socket, multi-output and reversible bake/replace; explicit output targets and undo.

## Additional maps
AO with documented sampling distribution, radius, bias, sidedness and seed; share first-hit distances for compatible multi-radius AO and bent normal. Thickness separate semantics (open mesh/no hit policy, direction, units). Curvature/cavity multiscale with defined sign and scale. Normal, scalar/vector displacement, position, ID, masks, attributes. Combined/indirect retain Cycles transport. Data maps linear, float reference, explicit export quantization.

## Milestones
EB00 audit/design; EB01 instrumentation and reproducible reference fixtures; EB02 persistent session and invalidation; EB03 UV tile raster/cache and tangent conversion; EB04 Multires CPU optimization; EB05 multi-output API; EB06 GPU parametric sampling; EB07 direct SVM; EB08 ray queries AO/thickness; EB09 shader cache and derivatives; EB10 Ucupaint UV reprojection; EB11 graph partition/JIT; EB12 Shader Editor integration; EB13 optional neural/adaptive experiments; EB14 integration/regression. First implementation EB01 only until baseline collected. Feature gates and legacy default.
AI: conventional adaptive sampling and caching first; optional neural prediction, compression, AO denoising or shader approximation only with measured total cost, error and device support. Never silently substitute inferred displacement or normals. Review external licenses before importing code.

## Benchmark gates
Cold/warm, parameter edit, local mask edit, multi-output, heavy bump, cancellation, undo/invalidation, save/reload. 2/4/8K, 1/4/16 UDIM, 5/20/50/100 layers, 1/6/25/100M quads subject to memory. Measure wall time and per-stage CPU/GPU timings, p50/p95, peak RAM/VRAM, transferred bytes, BVH builds/refits, shader compilation, texture misses, coverage and output writes. Report unsupported/OOM. Compare deterministic coverage/ownership, angular normal error, displacement RMSE/max, seam gaps, ray hit distances, AO convergence with fixed seeds, color/alpha and tangent conventions. Define tolerances per fixture before optimization; no speedup claims without results. RTX 3080 10 GiB reference hardware, not full usable budget. Preserve legacy behavior when disabled. No destructive changes to scene or images on failure.

## External references to audit
https://code.blender.org/2026/05/cycles-texture-cache/
https://github.com/ucupumar/ucupaint
https://github.com/NVIDIA/MDL-SDK
https://github.com/RodZill4/material-maker
https://github.com/RenderKit/embree
https://github.com/NVlabs/neuralappearance
https://materialx.org/
External references are research candidates, not verified compatibility or license approvals.
