# EXTERNAL20 — reproducible campaign (2026-12-12)
Research only. STABLE closure precedes implementation alongside port54. All changes in doc/sculpt_extended on research/external01-sculpt-engines. No native runtime, CI workflow or build edits.

## Reproducible corpus
Runner tests/external20_campaign.py commit 24238621e2d2f88bd91955cdd1e30ff5f4635e99, blob 180398e3ffc4f484bd74e62449a691379fbe3408, SHA256 f77c8392d04097cc6c384cc3573175030d5ba94ee9d2d90e92824bf46f5e427a.
Run from repository root:
python doc/sculpt_extended/tests/external20_campaign.py --report EXTERNAL20_RESULT.json
Requires Python (tested 3.13.5), NumPy and discoverable libzstd for EX04, GCC-compatible C++17 compiler and x86 AVX2 for EX12. These are research harness requirements, not new Blender dependencies. GCC-specific AVX2 probe not MSVC-ready. Use fresh output path; --only selects explicit subset, --cxx and --timeout configurable. Missing source, build/run failure, missing witness, timeout or unsupported AVX2 cannot yield PASS_FULL. Native qualification always false. Records source/runner/binary SHA256, command, compiler, host, stdout/stderr, wall times; exact check counts separate from benchmark output. This is a trusted-probe runner, not proof of semantic correctness from output strings alone. Historical EX18 intentionally superseded by EX19.

Consolidated formerly attachment-only EX13/15/16/17/19 and verified local/Git blob equality for each plus runner. Existing EX04/11/12 copied into local test corpus with exact Git blob identity before execution.
| Probe | Git blob | Detached result |
|---|---|---|
|04|ce805e87c5a5945af988ce09317930b7e428b8f1|24 exact codec roundtrips (8 fixtures x3)|
|11|9da1edab568bc3353a0e2e0f0246977d65baf7f8|126 exact filter cases|
|12|a31dcdec212328835ff5c5e6c1c2132d6c623bbc|112 exact AVX2 decode cases|
|13|cd5fe1bcb962f6fffe87c051008f8eb411bb40e0|234 index model cases|
|15|4d51b00136b4a6136a20920118e0c11d106c4964|1536 raw seam replay cases; 1536 mixed-stage differences|
|16|f69f2d8a4689883cb095f7121c3227a5c4fdfd6c|1750 order/query cases, 695 incomplete admissions|
|17|20ff28f77e8184e4b54990a76760d870444ffc2c|1000 ordered sequences; 2000 refusals; 736 merged-pass differences|
|19|fc57e6df4b35ecfd92fda28c5ac761c1dac05623|3000 publication rounds|
Actual full campaign PASS_FULL 8/8 on Linux x86_64 Intel Xeon Platinum 8573C, GCC 14.2.0, Python 3.13.5, libzstd 1.5.7. 9/9 negative gate checks (SKIP, nonzero exit, missing witness, incomplete secondary witness, missing timed output, subprocess exception, unexpected output, timeout, report overwrite); earlier 3 missing files returned INCOMPLETE_OR_FAILED and exit1, subset explicitly PASS_SUBSET. Full JSON supplied in chat, SHA256 b006230292a744e9809b7d21b4658b7a351d6f0e1da47b27f8d9a8823c351eed. Report not committed. No native run or actual RAM/VRAM residency measurement.

## Retest performance and priority correction
New host differs from earlier EPYC runs; unpinned VM measurements, no direct platform-to-platform comparison.
EX11 8M x12 bytes reference encode55.367ms/decode46.158ms; tile256 47.516/43.706, tile16384 50.792/39.893. Less gain than earlier runs, variable optimal tile.
EX12 8M x12 reference47.711ms, blocked45.535, AVX2 47.203. AVX2 slower than blocked. 8M x4 reference10.565, blocked11.680, AVX2 13.815. 8M x16 reference115.125, blocked79.592, AVX2 73.962. Keep scalar reference and width/size/hardware qualification; no unconditional SIMD or locality optimization. EX04 codec byte counts repeat historical EX04, not extended native-equivalent delta EX09 (that 32-case probe is not part of this suite).
EX16 4096 random legacy .498 -> .248ms, ascending13.877 -> .045, equal14.098 -> .061. Sorting only, not full raycast. Strong candidate for native isolated A/B.

## Proposed native acceptance matrix (not yet executed)
Gate N0: pin final FULL BSE source and native binary sha256, exact upstream/port base, compiler flags/VS2022 toolchain, dependencies, RTX3080 driver/backend, fixture file hashes and exact enabled/default switches; keep FIX02 independently.
Gate N1 correctness: ordinary mesh, Dyntopo, Multires levels L0/L4/L5/L6/L7 if fits, regular/nonmanifold/seam/flat/hidden cases, 0/1/3/5 layers incl negative/animated weights, all independent protected channels, UV displacement, shrinkwrap, normal/vector baking, original/current raycast, symmetry planes/radial, draw transport with valid rollback, Smooth Very Strong. Same inputs and event sequence; compare stable master bits where exact contract required, explicit tolerances only for separately approved numeric paths. Undo/Redo, cancel, save/reopen, stale generation and allocation refusal.
Gate N2 performance: paired baseline/candidate A/B and B/A, warmed and cold separated; at least 20 independent timed samples per short operation, median/p95/raw samples; expensive open/build/bake fewer repeats explicitly labeled. Trace-off user latency and separate trace-on stage attribution. No aggregate speed multiplier or promotion on noise. Use actual candidate scope and same scene, flags, camera, input, quality.
Gate N3 memory: process working set/peak commit, native logical payload vs unique physical allocation/retained root, driver-reported dedicated VRAM vs logical VBO/IBO, staging/codec peak, allocation failure and residency. Avoid summing borrowed index subranges with owners. Record measurement mechanism and sampling frequency; no claim of captured true peak from low-rate sampling. Scale 1/10/30/100/300M stored CCG samples when supported, report unique vertices and quads separately. Stop safely before resource exhaustion; no silent quality downgrade.
Gate N4 independent native release build, rollback/reopen, cross-backend where supported, repeat and investigate regressions. Promote default-on only after scope-correct native results. Research branch remains isolated; no declaration STABLE closed.
