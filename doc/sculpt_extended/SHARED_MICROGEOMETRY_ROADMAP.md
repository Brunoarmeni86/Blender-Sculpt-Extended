# Shared Microgeometry roadmap — 2026-11-29
Design handoff for Cycles and Polypaint/Multires workstreams. No implementation or measured gains. Do not interrupt PP01 reference validation.
## Shared contracts
Stable patch/CCG identity, topology and attribute revisions, dirty regions, adjacency, conservative bounds, separate CPU/GPU residency and memory budgets. Reuse existing PBVH and Multires ownership; avoid a second authoritative mesh. Polypaint corner/point domains, seams, undo, color precision and partial uploads must remain correct. Render snapshots immutable; renderer LOD must never alter sculpt source.
## Polypaint/Multires
Finish PP01 correctness and performance gates first. Profile dirty attribute uploads, PBVH drawing, CCG memory, normals, synchronization, partial updates, GPU buffers. Audit Blender 5.4 meshlets/MDI before adding duplicates. Then prototype shared patch descriptors, local invalidation, compressed read-only snapshots and Microdetail layers; NanoMesh/LOD adapters later.
## Cycles
CP15 DLSS: static final Combined prototype, jitter/history, motion vectors, buffer conversions, native fallback and exact data passes. RTX3080 user confirms viewport DLSS works; no measured speedup. CP16 research ReSTIR, GPU guiding, adaptive sampling, shader cache and queue optimization; audit existing implementations first.
MD00 audit Cycles dicing/displacement and OptiX capability on RTX3080; MD01 baseline optix-subd; MD02 profiler; MD03 content-aware dicing with conservative error bounds; MD04 GPU tessellation; MD05 persistent patch/cluster cache; MD06 compressed microgrids with shared edge quantization; MD07 VRAM budget; MD08 optional OptiX clusters; MD09 CCG adapter; MD10 streaming; MD11 DLSS output-resolution-aware dicing; MD12 experimental parametric intersections; MD13 shared baking/sculpt adapters. Standard triangles remain reference. Offscreen/secondary rays and seam continuity must be respected.
## External candidates (audit source/license/version before reuse)
https://github.com/NVIDIA/optix-subd
https://github.com/NVIDIA/OSD-Lite
https://github.com/zeux/meshoptimizer
https://github.com/RenderKit/embree
https://github.com/PixarAnimationStudios/OpenSubdiv
OptiX cluster support must be queried at runtime; do not assume Ampere support or reuse deprecated displacement micromaps. External benchmark claims not verified on our hardware.
## Gates
1/6/25/100M quad fixtures as memory permits; cold/warm p50/p95, RAM/VRAM, upload bytes, dirty region coverage, seam gaps, geometric error, image quality, undo/save/reload, disabled parity. Separate render cache from editable source. Integrate only after independent parity and measured benefit. Coordinate with experiment/extended-baking-engine-v01 and experiment/surface-mapping-displacement-v01.
