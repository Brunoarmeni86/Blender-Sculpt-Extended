# EXTERNAL09 — media, simulations, I/O and CORE PERF register (2026-12-12)

Targeted source inspection of migration/blender-5.4-alpha as retrieved today. No source patches, native execution or full current upstream comparison. CLEAN unchanged.

## CORE28 — Compositor transfer scratch
compositor/intern/result.cc blob be431d7c0f05b985b77f12dd2a705b28c3945a31 lines 594–742: Float3/Int3 CPU/GPU conversion allocates full Float4/Int4 temporary; Float4x4 packs four rows in full-size temporary. Existing Result refcounts, share_data, pool allocation and operation.cc release_inputs (blob f6625479dc8369c46fd7dd26b5e8e74268477152) already handle lifetime. Candidate bounded row-band upload for 3->4 component transfer using existing GPU_texture_update_sub, preserve channel padding/format/orientation/precision/domain. 7680x4320 float4 staging ~506.25 MiB, 64 rows ~7.5 MiB, theoretical scratch only; GPU allocation unchanged. Readback region support not established by GPU_texture.hh (blob 23a136d3dd323e225b37deced5b31729afe0b2e2 exposes full mip read): separately audit backend/subregion readback. Measure transfers before optimization, preserve reference tests. No blanket tiling of neighborhood/global operations.

## CORE29 — VSE cache accounting and eviction
source_image_cache.cc blob 09a3892b8292c0dbd843d8c4f28a5c7e06877e1b and final_image_cache.cc blob 4e5384c6932f24266ae653eb534a0e1b687b391c: memory size queries scan cached images under global mutex per cache type; eviction scans all entries to select farthest from playhead, 2x penalty behind, protected prefetch intervals including wrap-around. Source keys depend on strip start/current time and fractional frame representation. Candidate counters for logical cache bytes after auditing ImBuf size changes, sharing and invalidation; physical unique-memory accounting separate. Ordered frame index supports extreme eligible frame queries, preserve exact tie policy/protected windows, multiple views, retiming, strip move, cache identity. Shadow scan equality first; no assume LRU equivalent. prefetch.cc blob f425c0b021e2ca0bd3e8a0ada0f6cb8cef16c186 already prefetches with budget and suspends while scrubbing; profile lock hold time and actual eviction frequency before changing scheduler. render.cc already parallelizes pixel processing and supports proxies. Tests playback/seek, forward/backward loops, speed effects, cache invalidation, image parity and memory ceiling.

## CORE30 — Grease Pencil regional fill cache
grease_pencil.cc blob 8399eb553e8266b2d4e8814a7def6f2123dd9c44: existing IndexMask regional position/topology tags and fill/normal caches, half-curve cutoff and full lazy fallback. update_triangle_and_offsets_changed ~1051–1112 computes changed fills but reconstructs size/offset arrays and copies unchanged triangle groups. Candidate same-count fast path: if exact per-fill counts and point numbering unchanged, preserve offsets and update only dirty groups in uniquely owned cache, COW if shared; must ensure changed curve/fill grouping and point-index shifts, multiple contours/holes and storage lifetime. No claim GP lacks incremental update. Measure cost when editing few curves in large drawing. Longer-term chunked derived fill storage only if profiler warrants.

## CORE31 — native simulation compression and exact storage reuse
pointcache.cc blob cf354489e6c8f2ebe94bfa15e6ebabf708900d11 lines 1510–1595 already uses PTCACHE_COMPRESS_ZSTD_FILTERED with level 3 and native filter_transpose_delta / unfilter_transpose_delta. BLI_compression.hh blob 28cbff524c5d65d7b918465eef1c4afdc26307a0 and intern/compression.cc blob 023c5670939f79b6e82ae885969578391483975a expose native byte transpose + modulo-256 delta (not identical to EXTERNAL04 XOR filter). IMPORTANT: reuse existing filter as baseline for MEM01, benchmark real BSE payload against raw, native filter, XOR/shuffle. No new required codec. Pointcache reads allocate filtered output and compressed input; write allocates compressBound and filtered arrays. Audit checked size multiplication (uint product in code), exact decompressed length, failed reads/writes, ZSTD_isError before conversion to uint and unfilter; do not infer exploitable bug without full callsite context. Candidate bounded scratch reuse per job, Zstd contexts, optional raw fallback only if existing format supports exact legacy semantics. Preserve cache format/read old caches and simulation result; no physical simulation changes. Native tests malformed/truncated data, incompressible, sizes/overflow, cache roundtrip and deterministic replay.

### Detached follow-up to EXTERNAL04
Executed NumPy equivalent of native byte transpose and modulo-256 delta with libzstd 1.5.7 level 1 in Linux container, same deterministic fixtures/seed 42 as EXTERNAL04. Not native Blender execution. 32 byte-identical roundtrips across four filters, two grid sizes and four data patterns.
Columns: side, pattern, original, raw Zstd, shuffle, XOR/shuffle, native-equivalent delta.
65 smooth_coords 50700 21006 13573 13437 13263
65 sparse_delta 50700 1448 1206 1275 1269
65 noisy_delta 50700 46956 46746 47649 47753
65 all_bits 50700 50710 50710 50710 50710
129 smooth_coords 199692 79932 51729 51558 49160
129 sparse_delta 199692 5432 3508 3826 3918
129 noisy_delta 199692 184887 182244 186798 188078
129 all_bits 199692 199707 199707 199707 199707
Native-equivalent filter wins smooth coordinates (~4.06x), byte shuffle wins sparse/noisy. Random bits expand slightly. No universal best codec; deterministic raw fallback including header costs. No measured codec timings, real payloads, native allocations or peak RSS.
Reproduce by extending EXTERNAL04 probe: shuffle each 12-byte float3 sample into 12 byte lanes; d[:,0]=sh[:,0]; d[:,1:]=sh[:,1:]-sh[:,:-1] in uint8; inverse cumulative sum per lane with uint8 modulo 256, transpose back, compare raw bytes.

## CORE32 — blend loading and save memory
readfile.cc blob 934b9ea3aad53830a563f4a9ca8d0cd1dbbe3442: existing delayed BHead read on seekable file, SDNA equal path reads directly into destination when delayed (avoids copy), otherwise memcpy; unequal DNA reconstruction separate. Do not duplicate existing lazy loading. Candidate stage profiler bytes read/retained/copied, DNA conversion, linked libraries, versioning, UI setup, depsgraph, GPU startup; identify avoidable resident BHead buffers and seek patterns only after profiling. No memory-map mutable ID data, no skip versioning, no incompatible format change. Angelo metadata scan and bytecode packaging separate CORE12. No full I/O audit yet.

## CORE33 — allocator/scheduling qualification
guardedalloc/intern/mallocn_lockfree_impl.cc blob cc0f11845ccd1ca252e70986ad191a0ab0ff0b88: existing lockfree front-end with allocation metadata, alignment and malloc/calloc. task_pool.cc blob 6198eddac76f7969e685b4d70eb65c628b3f7887 already uses TBB task groups/arenas. Candidate allocation profiling by subsystem (count, bytes, lifetime, fragmentation, cross-thread free), reuse scoped arenas/scratch with ownership, sweep grain sizes and nested parallelism; no global allocator replacement or unconditional max thread scheduling. Keep MEM bookkeeping/debug/destructors/alignment. Evaluate optional allocator A/B only after baseline and build/license checks.

## Cumulative register
R = concrete source candidate, P = needs profiling or consumer/contract proof, X = invasive experiment. All unvalidated natively; dependencies within each group must be preserved.
| ID | Topic | Status |
|---|---|---|
|01|Depsgraph tag-first / sparse scheduling|R/X|
|02|Graph construction inline maps|R|
|03|Incremental standalone object deletion|R/X|
|04|Memfile descriptor slabs / UID manifest|R|
|05|GPU subrange uploads / loose subdiv|R|
|06|Remesh memory budget|R|
|07|Shader warmup|R|
|08|Persistent bake session|R|
|09|Native glTF extraction/encoding|R|
|10|Cycles kernel optimizations|R|
|11|EXR bands / baked image lifetime|R|
|12|Metadata I/O/startup|P|
|13|Backend-specific idle/VRAM|P|
|14|VDB adapter copy reduction|R|
|15|Mesh regional caches|X|
|16|Modifier intermediate sharing|P|
|17|GN no-op/sparse fields|R/X|
|18|Realize Instances scheduling/budget|P|
|19|Mirror/Array parallel loops|R/P|
|20|BMesh partial updates|P/X|
|21|Image upload COW/mip batching|R|
|22|Solidify adjacency index|R/X|
|23|Shrinkwrap lazy normals/BVH|P/X|
|24|Armature mapping/envelope lists|R/P|
|25|UV chart parallelism|R/P|
|26|Boolean/Decimate conversion|P|
|27|Outliner rebuild reduction|P/X|
|28|Compositor transfer bands|R/P|
|29|VSE accounting/eviction|R/X|
|30|GP same-count fill update|R/P|
|31|Simulation cache codec/scratch and hardening|R/P|
|32|Blend loading/save profiling|P|
|33|Allocator/scheduler qualification|P|

## Integration roadmap (proposal, not implemented)
- CP0: pin migration target and official upstream, check provenance/licenses, compile immutable reference, define benchmark fixtures and collect CPU/GPU time, peak RSS/VRAM, allocation counts, copies, p50/p95 latencies.
- CP1: isolated low-scope changes CORE01-A, CORE19 no-merge loops, CORE21-A, CORE10-A, CORE17-A only after semantic proof. Preserve exact data and default settings.
- CP2: memory CORE04 slabs, CORE11-A EXR, CORE14 VDB, CORE06 budget, CORE28 bounded transfers, CORE31 scratch/codec native baseline. Keep per-format compatibility.
- CP3: independent throughput CORE02, CORE21-B, CORE24, CORE25, CORE30, CORE05, CORE07. CPU/GPU parity and lifecycle.
- CP4: larger structural candidates CORE01-B/03, CORE15/16/18/20/22/23/26/27/29/32/33 plus rendering/export CORE08/09/10 remainder/12/13; profiling, shadow parity and fail-closed paths before default enablement.
- Parallel BSE/XPERF/EXTREME lanes: preserve verified functionality and persistent master authority, FP32-first with reference paths, no physics brush/deformation prototypes; exact tiles and journals remain separate from ordinary mesh caches. All candidate branches converge only after native regression and cumulative build.
Qualification: Windows VS2022 RTX3080, GL/Vulkan, CPU/CUDA/OptiX as appropriate; scene rigs, edit mesh, modifiers, GN, render/export, EXR, textures, VSE, GP, simulations, linked files, Undo, save/reopen, protected multires channels. Compare same fixtures and settings, no aggregate speed estimate. Always-on only once validated. No production code, compilation, native benchmark, or full current upstream comparison yet.

## User decision — sequencing (2026-12-12)
Stable release qualification and closure take precedence. CORE PERF research/inventory may continue without production changes; do not extend STABLE's scope with CORE PERF experiments. Start CORE PERF implementation only after STABLE is closed and its native baseline/checkpoint is recorded. Then develop CORE PERF on separate integration branches in parallel with the already-started 5.4 port of validated BSE, XPERF and EXTREME. The exact upstream target revision must be pinned at implementation start; do not assume the current migration tree is the latest official upstream. Keep migration, general optimization and experimental scalability changes independently buildable/revertible, and converge via tested small groups only. No physical brushes or experimental deformation in this port. Validated optimizations should be default-on; preserve standard behavior and file compatibility. Do not equate research status with implementation or native validation. Proposed branch structure and ordering above are planning only; no source branch or build changed by this record.
