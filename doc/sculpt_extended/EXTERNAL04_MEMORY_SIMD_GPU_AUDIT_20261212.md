# EXTERNAL04 — memory, SIMD, GPU and subdivision (2026-12-12)

Targeted audit and detached synthetic codec probe; no native modifications or benchmarks. BSE FIX02 pin 361abc4c6c830cef81088fc4953ddbbe53566430.

## Dependencies already declared at FIX02
build_files/build_environment/cmake/versions.cmake blob 07735a6045a26031ee69246387a026a1991da905: OpenSubdiv v3_7_0, TBB v2022.3.0, Zstd 1.5.7, meshoptimizer 1.1. blenloader CMake already links bf::dependencies::zstd. Native linking in other components and actual installed libraries still to check. No new third-party dependencies necessary for these experiments.

## MEM01 bit-exact codec
BKE_multires_immutable_page_store.hh blob 5192713e13842613c4afe6899a5c6c9e32409926: Absent, Uniform, Dense; not general lossless compression. Preserve existing master authority and absence semantics. SculptForge src/core/MicroStore.cpp blob c3253b3a6fa5e1cbd3015faecdb7ff2e0afbf244 (pin ad271b03215cdaaa5cfb76614a9413fec93be7b8): int16 min/range bitpacking, 3-byte tile header, POSIX mmap; do not copy quantized representation for protected FP32 payload. MicroTiles.h blob 13798cedf4dd04bd6e35a2be639da7813208c158: opt-in sparse hierarchical delta tiles, per-triangle sorted directory, parking and LRU; dense coverage can exceed dense storage. Adapt directory and eviction policies, not triangle identity or quantization.
Detached synthetic test external04_codec_probe.py, commit 9765c52a0089217120a07dfcd1595ce97d90714e. Run in Linux container with NumPy and libzstd 1.5.7; Zstd level 1; deterministic seed 42. Byte-wise roundtrip all 24 encoded cases exact. Raw sizes and compressed bytes (raw Zstd / byte-shuffle Zstd / previous-word XOR then byte-shuffle Zstd):
65 smooth_coords 50700 21006 13573 13437
65 sparse_delta 50700 1448 1206 1275
65 noisy_delta 50700 46956 46746 47649
65 all_bits 50700 50710 50710 50710
129 smooth_coords 199692 79932 51729 51558
129 sparse_delta 199692 5432 3508 3826
129 noisy_delta 199692 184887 182244 186798
129 all_bits 199692 199707 199707 199707
No timing or native fixture data. Sparse delta results largely reflect zeros, compare existing sparse/absent pages before claiming incremental gain. Payload sizes omit headers, scratch and metadata. No compression of live master. Next: codec envelope with exact size/hash, raw fallback if not smaller including metadata, bounded decode and refusal on corruption, independently test signed zero/NaN payloads, sparse/absent distinct, malformed data, concurrent leases and retained roots. Benchmark actual High/Axis/Low, Mask, Paint and Undo pages separately.

## GPU01 subrange updates
Existing BSE GPU_vertex_buffer.hh blob 007bc03e811de022dae3b510197e935b726b08ee and gpu_vertex_buffer.cc blob 657f4685724c302e0469dfc26ba68aa1e4c8a406 expose GPU_vertbuf_update_sub; byte offsets and lengths, returns void. GL gl_vertex_buffer.cc blob d4f7920fa02503320052b7da2fdffc833cb15ebf update_sub uses glBufferSubData on bound GL_ARRAY_BUFFER: require correct binding/context. Vulkan vk_vertex_buffer.cc blob 3e2c0326d7a8560a292dc8c451c8da51d55c04ac update_sub checks allocation, bounds assertion, mapped direct or per-call staging buffer. Unallocated buffer can return without copy; cannot interpret void return as success. Need checked allocation/layout/conversion, offset overflow, queue and synchronization, no dirty acknowledgment before success. BSE SC03 subgrid bands plus range coalescing from exact journal; compare full node refill, bands, contiguous partial ranges; fallback when visibility/format/topology changes, dense dirty or too many ranges. Do not equate API existence with persistent GPU residency.

## OS03 SIMD and parallel stencil
OpenSubdiv v3_7_0 cpuKernel.cpp blob 3929af6617bac4d1c02e0a9c938c110422e7db9e: length AND stride 4 or 8 fast path, generic path otherwise. TbbKernel.cpp blob b8132e788f3b2ed32580f67cff571ad560645123: TBB parallel stencil/patch kernels, 200 grain. BSE opensubdiv.cmake NO_TBB=OFF; existing CPU wrapper eval_output_cpu.h blob 97be35e1b8e1b968e85277cc1b3b1659160 explicitly uses Osd::CpuEvaluator (not TbbEvaluator). Inspect nested caller parallelism and library build flags, benchmark TbbEvaluator or selective batching before changing. FP32 SIMD across independent samples with unchanged operation order, no fast-math/FMA contraction changes; no assumption that padding float3 to float4 is free (33% extra bytes). Test regular grid interior first, seams/extraordinary/attributes separately. Bfr surfaceFactory.h at actual v3_7_0 tag matches previously inspected blob e47915edf751e20c0e4e90b45dc5c6464b1bebd7; API present in declared version, actual link qualification pending.

## DRAW01 meshlets
Bundled meshoptimizer 1.1 header verified blob 7d951192b8a12f93d176dc193e7d459ff0e8b91d: buildMeshlets, Scan/Flex/Spatial, computeMeshletBounds, vertex codec. Keep canonical CCG topology and sample IDs. For regular grids use implicit rectangular partition baseline vs generic clusterizer, avoid full-mesh indices for this experiment. Derived bounds need updates after affected deformation; no stale normal cone cull, no omission of visible geometry; hide/flat/material/wire/attributes preserved. Upstream PR #166181 remains draft in retrieved source, #164606 culling and #160654 design. Use upstream draw architecture first, do not duplicate meshlet engine or promise native FPS. Upstream resync commit 6429d04b6cdf370e12dedb5272eabd9dc8080d65 documents need to refresh meshlets after PBVH geometry fill. Source: https://projects.blender.org/blender/blender/pulls/166181 ; https://projects.blender.org/blender/blender/pulls/164606 ; https://projects.blender.org/blender/blender/issues/160654 .

## Next
MEM01 native payload corpus, GPU01 checked subrange planner, OS03 CPU evaluator benchmark, DRAW01 upstream convergence. No verified AVX2-specific Sculptcore kernel found in search (not proof none exists). No native Windows execution, no runtime source imports, no current 5.4 full-tree comparison. Keep CLEAN unchanged.
