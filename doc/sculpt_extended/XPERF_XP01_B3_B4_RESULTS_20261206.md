# XP01-B3/B4/B4b — persistent clearing, private merge and compact page pool

2026-12-06. All experiments remain standalone; no native publication permission. Linux Intel Xeon Platinum 8573C, cgroup CPU quota 4 cores, g++ 14.2.0, -std=c++17 -O3 -Wall -Wextra -Werror (B3/B4 also -pthread). 13 iterations, discard first two, median of remaining 11. Fixed synthetic ranges, N=300,000,000 logical samples. Mark and clear in timed section; constructors and reference parity outside. B3/B4 sparse clears nodes but retains hash buckets; four-worker case creates and joins threads each iteration, so this is not a test of Blender's persistent task scheduler. No p95, real stroke, GPU, allocator/RSS or native Windows results.

## B3/B4
Source commit 04734c68608696c7199844fbebd069bf9066a8bb, exact compiled blob c3ab377839cd9564b35e702aeb528d343fdd57c1.
Full word parity on boundary/overlap and final workload outputs; stale/invalid merge rejected, budget and nonempty-destination conversion refusal, reset tested. Allocation failure during merge/import, atomic multi-source merge and automatic adaptive switching NOT implemented. Conversion destination already allocated; budget is conservative logical word count, not peak memory. Clear must be tied to native verified retirement, not called blindly.

```csv
workload,dense_reuse_us,sparse_reuse_us,parallel_4_spawn_merge_us,pages,dirty_words
clustered,5.386,8.807,302.238,3,136
scattered,83.581,1347.04,5512.08,7766,8188
broad_3M,127.822,160.983,516.382,750,48000
```

## B4b
Source commit 9882429d3ace6ff18281feb371fc5a96f36ebd8a, exact compiled blob db1c7e2a84b2f00fd5520c060293a2e8687e77b0.
Directory uint32 slot index per logical page, zero=unallocated, 4096 samples/page, active page ID list, reusable contiguous backing pool. O(N/4096) directory setup once, O(active pages) reset; range mark uses 64-bit masks. Dense competitor clears only active pages. Full word parity, overlap, final sample, invalid address, sticky page-cap refusal, prior evidence retention and reset passed. Capacity-based retained bytes exclude allocator metadata and allocation peak. Each workload uses a fresh instance; pool retains high-water capacity across strokes; vector growth may exceed logical active page cap. Allocation failure not injected. Page-slot address bounds fixed N; runtime sizing, version/lifetime and thread safety need implementation. A very scattered workload can make dense dirty-word clearing faster than both page paths.

```csv
workload,pool_us,dense_pages_us,pool_retained_bytes,dense_retained_bytes,active_pages
clustered,3.919,3.915,295036,37573259,3
scattered,240.856,397.402,4520044,37606011,7766
broad_3M,83.026,81.678,821356,37577339,750
```

## Decision and next gate
Prefer compact pool and persistent dense dirty-word baseline as two candidates, rather than tree/hash or unconditional parallelism. 127.35x local retained-byte ratio vs dense-pages comparator, not geometry memory savings or end-to-end speedup. No universal selection threshold. Next B4c: portable runtime-sized bounded slab allocator with explicit retained/peak cap, reuse after mixed broad/local strokes, fail injection, exact word-mask import, owner/view/publication generation ticket. Native B5: inventory all producers/consumers of sculpt_dirty_position_sample_flags, shadow only with independent reference; audit reset/resize/publish/Undo/Redo/unknown writers, no widening exact mask to bounding interval. Compare Blender existing task arena rather than per-dab thread creation. Default unchanged. No promotion until native build, parity and performance campaigns.
