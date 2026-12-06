# XP01-B1/B2 — directory and range marking microbenchmark

2026-12-06. Source commit 981ed489ddcb00a773d22166e6d3712f4455c5e6; tested Git blob d848645f9b01cb8a646d5faf527a6d43f03b8773 verified after publication. Standalone synthetic C++17, Linux x86_64 virtual Intel Xeon Platinum 8573C, g++ -std=c++17 -O3 -Wall -Wextra -Werror. No native Blender or Windows performance claim. Correctness PASS: word-level equality with dense reference at page/word boundaries, overlap, partial tail, sticky budget and invalid-address refusal. Benchmark checks exact union cardinality; it does not independently compare all bits in every timed workload.

11 cold-lifecycle trials per workload, including construction, marking, count check and destruction. Fixed seed. Median and maximum in microseconds, not p95. Dense baseline allocates and zeros 37.5 MB every trial; a persistent dense bitmap may behave very differently. Sparse variants share a separate seen hash for admission accounting; its memory and lookup overhead are not negligible. Radix uses a hash directory of 256-slot blocks, not a pure radix tree. Logical payload only is not allocator/RSS measurement. No concurrency yet. The code uses GCC popcount; replace with Blender portable primitive or C++20 std::popcount after checking build standard before MSVC integration. Range markers must only include truly changed samples; cannot widen a sparse dirty mask to its bounding interval and call that exact. Native fallback remains authoritative.

```csv
workload,variant,median_us,max_us
local_scalar,tree,86.958,402.422
local_scalar,hash,86.844,101.837
local_scalar,radix,90.415,412.955
local_scalar,dense,15429,18534.1
local_range,tree,1.33,5.067
local_range,hash,1.366,95.505
local_range,radix,1.399,4.705
local_range,dense,15083.5,16185.5
scattered,tree,2901.26,4166.81
scattered,hash,1865.28,3217.04
scattered,radix,1549.11,1788.85
scattered,dense,15327.9,18059.7
overlap,tree,18.794,79.803
overlap,hash,16.324,22.548
overlap,radix,13.722,86.481
overlap,dense,15765.8,18855.8
broad_3M,tree,297.956,498.379
broad_3M,hash,264.836,339.074
broad_3M,radix,246.067,277.778
broad_3M,dense,16090.7,17386.2
full_300M,tree,39575.3,53337.7
full_300M,hash,33108,41334
full_300M,radix,33331.1,54738.9
full_300M,dense,36466.6,73712.9
```

Local range tree median 65.38x lower than scalar tree; radix strongest in these particular scattered/overlapping/broad runs. No universal winner. Full coverage sparse advantage largely disappears, with higher metadata overhead. No adoption threshold inferred from these results alone.

Next XP01-B3/B4: persistent dense with dirty-word clear, persistent sparse with page pool, integrated directory admission (remove redundant seen map), exact word-mask producer, thread-private journals OR merge with explicit generation and writer barrier, compare clustered/dispersed/high-coverage cases, allocated bytes and peak memory, deterministic full word parity. Adaptive conversion must preserve old evidence on failure, avoid duplicate peak memory where possible, and never authorize native publication. Inspect real mark producers before shadow wiring; existing public positions permit unknown writers and sparse agreement cannot prove completeness.
