# STABLE01 RC2 native preflight

8 December 2026. Source under review: `61f75664c6f5a0e493cdeabbb27dc3dc2771c34d`, the observed HEAD of `stable/stable01-next`. The [standalone CI run](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/actions/runs/48052306773) succeeded. The complete [convergence note](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/61f75664c6f5a0e493cdeabbb27dc3dc2771c34d/doc/sculpt_extended/tests/STABLE01_RC2_CONVERGENCE_20261208.md) was reviewed against the final delta of 32 commits and nine files from the native RC1B baseline.

| Check | Evidence |
| --- | --- |
| Runner self-test | `F20 CAMPAIGN SELFTEST PASS` on Windows Python 3.12.10, using blob-verified files from the pinned commit. The matrix contains 11 RC2-shadow, 19 RC1B and 12 XPERF configurations. |
| Standalone solver | `STABLE01_SEAM_SOLVER_PASS` on MSVC 14.44 with C++20, Release optimization and `/permissive-`. |
| Integration compilation | MSVC emitted objects for `multires.cc` and `subdiv_displacement_multires.cc`, both exit 0. The source and changed headers were verified against pinned Git blobs. The check used Release arguments from the existing build tree with outputs redirected to scratch and local supporting headers and generated files. Checkout cleanliness and full linking remain unverified. |
| Configured build tree | `CMAKE_HOME_DIRECTORY` resolves to the requested source and `CMAKE_GENERATOR` is Visual Studio 17 2022. |
| Native execution | The managed session denied Git access to the checkout and directory creation under `C:\BlenderDev`. Release INSTALL, installed binary identity, RC2 and cumulative native campaigns are pending. |

## Cumulative source review

- **Coupled proposals.** Cross-checked the 4-writer storage ceiling against the 12-column system, private-page write admission, per-attempt expansion caps, rollback and the existing full gates. Control selection remains capped at 2 writers. The control builds with the enlarged arrays, which matters for any performance claim. Native exercise requires wide trial rows and effective Jacobian columns.
- **Raw addresses and closure.** Cross-checked the declaration, definition and invocation of the raw-read census, exact-level directory binding, quad mapping, null base behavior and bounded 32-bit mask. The raw census compares the observed reader slots against the conservative seed. The second closure traversal independently enumerates the six seam stages from that seed. Both paths share the seed derivation. Position and decision equality are checked against the full trial, with complement coverage.
- **Joint witness.** `joint_exact` requires all writer bits, zero escapes, matching geometry and acceptance, and the per-trial owner/view/PBVH-clock/private-payload observation. Audit it in log order. The owner and view observation provides no lifetime reservation or publication authority. Existing full group, union and combined verification continues to gate the transaction.
- **Sparse proposal.** Cross-checked projected rows, coefficient-based factor reuse, fresh RHS/limits, bounded Cholesky and dense fallback. The cache belongs to one private group. The dense system still exists. Count successful sparse proposals, actual factor hits, nonzeros and fallback directly in native logs.
- **Persistence.** RC2-D adds classification of observed support and bit patterns in fine/save/reopen replay. It requires the complete raw snapshots and payload evidence for each route. The classification identifies the observed boundary. The runtime cause remains open.

## Verified native baseline

Baseline binary commit `e3cddefaa7d8379091acf442199ddda156a9d47e`, SHA256 `0fccfdb2004c56587d3868686079a6c41a89ebb6407c2c4ab31e041d49e11c47`. Recomputed all fixture hashes from the actual prepared `factory_layer.blend` files in `STABLE01_XPERF_20261208_105351_381`.

| Suite | Fixture | Cells | SHA256 |
| --- | --- | ---: | --- |
| RC1B | Ordinary | 9 | `39eb8235129eb924218afeae5687cdfb0af891cfb70a94bb9325b40c78180a32` |
| RC1B | Protected | 10 | `b013638963a20ef499d18b2bf26ba9f27f8fe08ba0e48079a2369e3832962606` |
| XPERF | Ordinary | 6 | `1a0325ae13ddd566e6111693ca695fe799b8d5bafae8e921c29e0d163a9cc266` |
| XPERF | Protected | 6 | `a8b389db4d70fee9f89a979d7560b5b8c3f6a8c6fab50d990a250023cacda9f3` |

The baseline report records all 31 cells with exit 2, hard invariants true and numerical acceptance false. Direct RC1B native log counts give 25 accepted analytic-first proposals out of 36, 150 skipped numerical probes, 47 full matches in regional line-search and 82 regional rejection-only skips. S03 recorded six scratch accepts in the protected fixture, three GLOBAL and three REJECT.

| RC1B path | Mean counted full reconstructions per cell |
| --- | ---: |
| Full | 69 |
| Regional | 30.50 |
| Regional prefilter | 20.25 |
| Analytic-first | 16.75 |

Each row aggregates four ordinary/protected and direct/frame cells from STAGED CHECK and sums recorded full probes and full trials. These are scoped operation counts. Whole-sculpting timings and matched baseline-to-RC2 fixture identities remain pending.

## Pending native comparison

Run RC2 shadow, RC1B audit and XPERF audit with the same installed RC2 binary. Recompute fixture hashes independently, compare only eligible matched bytes, and inspect raw stdout, flags and geometry for each route. Resolve actual group exercise, outside-region dependence, joint witnesses, reuse, rollback/protection and lifecycle findings before assessing parity and certification. This preflight supplies no RC2 runtime or performance evidence.

## Native Release installation and campaign startup attempt

The execution archive `STABLE01_RC2_NATIVE_20261208_130653_027.zip` passed a ZIP CRC check. The Release build installed Blender 5.2.3 LTS on the requested tree. The startup log and `--version` identify `61f75664c6f5`. The installed executable SHA256 was independently recomputed as `06ab13487a8b6a74604e88d7b6cd16e507096373672ad713756160b7f4741afa`.

The three drivers listed all 42 configurations. Zero produced native results. The ordinary and protected Full Direct pilot in each suite exited 1 before fixture preparation, with `ModuleNotFoundError: No module named 'numpy'` in `audit03_surface_compare.py`. The remaining 36 report rows are `COMMON_FIXTURE_UNAVAILABLE`. The suite exits of 2 represent incomplete campaign setup in this attempt. Numerical acceptance, exercise, parity, performance and certification remain open.

Recovery uses the unchanged installed RC2 executable and its bundled standalone Python 3.13.13 at `5.2/python/bin/python.exe`. Verified NumPy 2.3.4, successful imports of the surface comparator and canonical replay, and a passing campaign self-test with this interpreter. The managed session still denies Git access to the source checkout. Run all three campaigns from a Windows session with access to the clean pinned checkout, keeping separate roots and logs. A second build is unnecessary.
