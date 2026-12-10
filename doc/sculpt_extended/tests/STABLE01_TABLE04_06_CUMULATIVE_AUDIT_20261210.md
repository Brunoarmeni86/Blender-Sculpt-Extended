# TABLE04–06 cumulative source and native audit — 2026-12-10

## Source overlap and operational boundaries

| Area | Current source and evidence | Gate for operational integration |
| --- | --- | --- |
| TABLE04 | The detached `BKE_multires_immutable_page_store.hh` and `BKE_multires_multichannel_recovery_stage.hh` are newer than their versions on ordinary XPERF `d8d94caaf727`. The sparse prewrite header is byte-identical across those pins. `multires.cc` already contains Word Clear and sparse journal replay. The MSVC standalone immutable-page, categorical storage and sparse-prewrite tests pass, including the detached regional COW lattice and implicit payload representations. | Keep sealed pages and existing ownership. Native reader lifespan, retained-root memory budget and complete writer admission still need direct evidence before dense storage can be retired. |
| TABLE05 | `multires.cc` already has analytic-first, bounded coupled/sparse factors and the S03 scratch repair. The existing seam solver passes its MSVC standalone test. Full independent trial, union and combined verification are still used in their respective proposal paths. | Require exact protected positions, native factor hits and complete lifecycle evidence before any operational promotion. The 19-cell RC1B matrix covers analytic-first, regional prefilter and one S03 case. Native RC2 sparse factor reuse has its own existing `stable01-rc2-shadow` suite. |
| TABLE06 | The normal-tile header matches ordinary XPERF byte for byte. PBVH and Draw code match the historical `e3cddefaa7d8` baseline in `pbvh.cc` and `draw_pbvh.cc`. The existing MSVC normal tile, bounded cache and detached hybrid tests pass. The Draw grid path contains dirty-node selection and bounded chunked staging. | Verify actual submitted buffer ranges, generation, visibility and dirty retention on backend failure. Node-level CPU selection and the headless diagnostic matrix provide no GPU subrange completion evidence. |

### Blob identities

| Header | Ordinary XPERF `d8d94caaf727` | Cumulative source |
| --- | --- | --- |
| Immutable page store | `1fc4d4f692fbc0ca192a798a9ff8348451ef1024` | `5192713e13842613c4afe6899a5c6c9e32409926` |
| Multichannel recovery | `2dd321ba718fca0b461308fdad738b2bb10c6fc1` | `590adfa50f6a282d2678f835a1d46347e95ab1ff` |
| Sparse prewrite | `57919df1b19d043806931b9dc3b427c295b2d7d7` | `57919df1b19d043806931b9dc3b427c295b2d7d7` |
| Normal tile | `16a7c9f83733a32049d84210a381d306635ce3be` | `16a7c9f83733a32049d84210a381d306635ce3be` |

Word Clear limits its reset to `MutableBitSpan::slice` of each recorded dirty grid under the existing successful-publication boundary. The `dirty.coords` and full bitmap extent checks select the existing fallback. The PBVH face-bound reducer preserves incoming-operand order on equal extrema, including signed zeros, and its diagnostic compares the float representations of node extrema. Draw selects nodes by missing and dirty state, fills CPU buffers and calls `GPU_vertbuf_use` on the context thread. That API returns `void`. A successful native draw and fault-path dirty retention need separate verification.

## Native RC1B comparison

All 19 RC1B cells completed with consistent source and binary identity and `hard_invariants=true`. All need numerical review (native exit 2). The observed residual signatures, canonical and hybrid states, persistence and refresh results, ordered-trial completeness, and solver-work counters matched the historical campaign in every cell. Each family shared byte-identical fixtures within the current campaign. The fixture file hashes differ between runs, so the historical comparison is diagnostic.

Ordinary STAGED roundtrip still changes 43–45 positions and protected STAGED roundtrip changes 34–36, with zero observed position differences at the save boundary. The GLOBAL/REJECT protected controls reproduce the two changed full-mask positions. S03 removes that protected fallback change in all six scratch receipts across both routes. A 36-sample STAGED roundtrip difference persists in the S03 cell.

Across four cells per solver mode, the means for scoped full probe plus trial reconstructions were 69 (full), 30.5 (regional), 20.25 (prefilter) and 16.75 (analytic-first), matching history. The 47 regional/full checks had zero mismatches; 82 full trials were skipped by the prefilter. The analytic path accepted 25 of 36 private proposals and avoided 150 numeric probes. These are counts from the diagnostic path. Both historical and current campaigns mark paired performance timing unauthorized.

## Native XPERF comparison

All 12 cells completed with consistent source and binary identity, hard invariants and complete requested exercise. All returned native exit 2 with numerical review required. The comparison matched the historical diagnostic fingerprints for all 31 RC1B and XPERF cells, including roundtrip counts, grid distribution and maximum distance, protected fallback changes, persistence, refresh, solver-work counters and XPERF exercise states. The ordinary XPERF roundtrip counts are 45. The protected counts are 36.

The requested XPERF paths emitted 14 exact PBVH Face Bounds verification receipts, 12 Word Clear `WORD` receipts, 12 matching sparse journal replay receipts, six conservative journal `SKIP_LAYOUT` receipts and 416 topology observations. Controls matched the requested flag and exercise state. Baking is recorded as `NOT_RUN` in the regular combined launcher because pixel-parity fixtures are separate.

## Decision and release gate

The cumulative audit and comparison are complete. Preserve the existing opt-in and verification boundaries. The production integration and clean Release campaign remain gated by the exact independent reopen difference and the two changed protected coordinates in the GLOBAL/REJECT controls. S03 verifies the scoped scratch repair in this fixture. Broader writer/lifecycle proof, the native sparse-factor matrix, actual GPU transfer verification and timed production exercise are still required. Use the existing RC2-D persistence-localization route and independent full reconstruction for the next gate. Keep the existing bitwise acceptance requirements.

## Build provenance

- Cumulative source `0e68cd09af36f58a8e04190c56a91a7b6bad54e1`, destination `audit/stable01-rc2-native-preflight`. The executable embeds `0e68cd09af36`. SHA-256 `727af182622807a5b33b4e5071c930d3ace954a888f45d463a6fb5ce477a36b8`. Independent installation and startup passed for Visual Studio 2022 x64/MSVC v143 `Release`.
- The source differs from `d05450607cd3d45127ea03df5d5835e98a68423d` only by the TABLE02–03 documentation. [Standalone CI for the compiled code](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/48504308135) passed. The documentation-only push did not trigger a workflow. Seven local MSVC standalone tests and the F20 runner self-test passed.
- Existing `run_stable01_xperf_combined.ps1` ran both suites, 11 repeats and a 1,800-second per-cell timeout. A fresh MSBuild worker recovered a transient Git configuration error in the first attempt. RC1B report SHA-256 `6da74606079624cf4e36e79c34c688d99e1c004daeba463e936c98909ff98551`. XPERF report SHA-256 `33a8ea5c6f39a80e7619af18638e976a11cf7dd4b363c24da473603036e46192`.
- Native ZIP `STABLE01_XPERF_20261210_094157_646.zip`, SHA-256 `c91cf6b9d9efb4948be1c18f61bb0f82e042e8a9aae9b88feeecc540924ec8b1`. All 7,275 entries passed the ZIP integrity check. Both archived campaign reports match the live evidence files byte for byte.
- Historical reference `e3cddefaa7d8379091acf442199ddda156a9d47e`, [historical standalone CI 48031704154](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/48031704154), executable SHA-256 `0fccfdb2004c56587d3868686079a6c41a89ebb6407c2c4ab31e041d49e11c47`, evidence `STABLE01_XPERF_20261208_105351_381.zip` SHA-256 `89a9284225a743d1055a5975fef053f80826b5230979f48d38411631f26cf201`.
