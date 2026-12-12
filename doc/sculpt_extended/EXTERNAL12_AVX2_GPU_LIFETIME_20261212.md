# EXTERNAL12 — AVX2 decoder and GPU staging lifetime
2026-12-12. Research only; STABLE closure precedes implementation alongside 5.4 port. No changes to production code.

## CORE36/37 follow-up
Detached C++ probe tests/external12_avx2_filter_probe.cpp, commit 312d1f5641f3c9894d2123524dc7dde8811d326e. Compiled with g++ 14.2 -O3 -std=c++17 -fno-fast-math on Linux x86_64 AMD EPYC 9V74 VM, no CPU pinning. Uses runtime AVX2 check and function-specific target attribute (GCC, not MSVC-ready). Decoder only: inclusive byte prefix sums modulo 256 in 128-bit lanes, bridge carries between lanes and blocks, scatter original interleaved records; scalar tail. Same byte format and exact output as Blender-equivalent reference; compares scalar cache-blocked 256-sample path too. 112/112 cases in each of two runs (7 record widths, 16 sample counts), plus all timed outputs equal. Timings median 7 after warmup, ms:
| samples | width B | ref run1/2 | blocked run1/2 | AVX2 run1/2 |
|---:|---:|---|---|---|
|1000000|4|1.826/1.875|1.760/1.622|1.614/1.520|
|1000000|12|8.020/6.031|5.904/5.347|5.219/4.863|
|1000000|16|8.407/7.984|7.253/6.989|6.792/6.438|
|8000000|4|14.783/14.029|13.132/12.599|12.899/13.054|
|8000000|12|58.752/61.658|41.074/40.838|39.578/39.501|
|8000000|16|75.431/83.749|57.282/56.347|55.581/53.159|
12-byte 8M decoder ~1.48–1.56x vs original, only ~3.4–3.8% latency reduction vs blocked scalar. 4B large case regresses relative to blocked in second run. Most gain is locality, not SIMD. Prioritize portable blocked scalar, keep AVX2 experimental; no mandatory CPU ISA or FMA changes. No Zstd timing, Windows/MSVC test, native Blender execution, compression of real Multires data or full pipeline gain. Next specialize fixed record width and SIMD interleave before assuming further benefit; test real page sizes, tails, sanitizers, compiler dispatch and cache compatibility.

## CORE39 follow-up — Vulkan staging
Migration branch targeted reads: vk_buffer.cc blob 5158b437fb14bd85aa5974ff277dae971c11178f lines 252–264 free() unmaps then passes buffer/allocation to VKDiscardPool, not immediate reuse. vk_device.hh blob cbc9a1a6f8da9589c6a8b3091930706c8ff95353 exposes finished submission timeline and wait; vk_context.hh blob fcc8923f6f75d393fcf644416595841332f97009 contains context discard pool and flush_render_graph returning timeline. EXTERNAL11 established per-transfer staging and queued copy. Distinguish pending (recorded, not yet assigned submission), submitted (timeline), retired (completion confirmed), and reusable; retirement of a Vulkan object is not proof host memory can be overwritten before completion. Candidate bounded per-context staging arena with slices, commit records and reclaim only after confirmed completion; no master writes. For unsubmitted copies don't assume previous timeline protects region. VMA coherence, flush alignment, draw dependencies, overlapping updates, thread ownership, teardown/device loss and allocation error fallback are required gates. Missing guessed discard pool and copy-node header paths (404); implementation and lifecycle consumers still need retrieval. No GPU prototype, VRAM measurements, native test or performance claim. Next detached range planner and staging lifetime state machine with adversarial tests, then inspect actual existing pooling and render graph paths before integration.
