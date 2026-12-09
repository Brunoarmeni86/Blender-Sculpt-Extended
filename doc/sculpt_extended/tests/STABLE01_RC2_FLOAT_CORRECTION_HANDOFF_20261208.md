# STABLE01 RC2 native float proof and correction handoff

The diagnostic build at `edb789b26a8ca3299332d431e5e25d6fee61867a` completed both Full Direct fixture runs with exit 0. The native trace contains 77 strict-interior samples across three commits, with zero untested entries or bit mismatches in the forward replay. The maximum Z difference in these records was `9.313225746154785e-10`. The [first-divergence review](STABLE01_RC2_FIRST_DIVERGENCE_20261208.md) records 45 ordinary and 36 protected reopen differences overall, including sites outside this proof. The previous [launcher handoff](STABLE01_RC2_FLOAT_TRACE_HANDOFF_20261208.md) describes the build and fixture pinning.

## Reproduce the offline proof

Extract `RC2_FLOAT_20261208_162327_842.rar`. It contains the native report and both stdout traces. Archive SHA256 is `544a9150d1c0c353ed9e49d3d7e97793d16f74eff3d5521088bf228211890807`. Blender binary SHA256 is `3570a4934e7941f4a9b0718146cccd9508d8dfe5d8a50a55d5f64e99103c1b36`.

Run from the audit checkout with Python and NumPy. The diagnostic install's bundled Python also works.

```powershell
python .\doc\sculpt_extended\tests\rc2_float_axis_proof.py C:\BlenderDev\RC2_FLOAT_20261208_162327_842\native
```

The script verifies the native intermediate bits and matches trace coverage against the original report. For each sample the basis maps tangent Z directly to object Z, the limit Z is zero and target X/Y already match. With the base, other layers, weights and basis fixed, rounded Z composition is monotone in the active payload. Binary search brackets the target with adjacent finite float32 inputs across the full domain. Their outputs straddle the target in all 77 cases. For example, ordinary grid 576 offset 47 at commit 3 maps payloads `3b520821` and `3b520822` to Z bits `3b54a660` and `3b54a662`, skipping target `3b54a661`.

| Fixture | Commit | Traced | Current Z reachable | Wide step Z reachable | Wide stack Z reachable | Corrected XYZ exact |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Ordinary | 1 | 18 | 0 | 11 | 11 | 18 |
| Ordinary | 2 | 21 | 0 | 16 | 15 | 21 |
| Ordinary | 3 | 11 | 0 | 5 | 8 | 11 |
| Protected | 1 | 9 | 0 | 3 | 6 | 9 |
| Protected | 2 | 12 | 0 | 7 | 9 | 12 |
| Protected | 3 | 6 | 0 | 5 | 4 | 6 |

Wide step uses float64 multiplication and addition with float32 rounding after each layer. Wide stack rounds at the end of the stack. Both experiments retain float32 payloads. The correction adds a separate float32 term in tangent space after composing the stack and before transforming the displacement. In these fixtures its Z is `float32((target_z - composed_z) / active_strength)`, and reconstruction adds `float32(correction_z * active_strength)` to the composed Z. The corrected column checks all three reconstructed coordinates bitwise. Both fixtures exercised strength 0.75. The existing radius-eight replay still returns the same results on both traces. This is offline evidence for these axis-aligned records. The engine path, general frames, seams and the full edited surface still require validation.

## Resume in native Blender

1. Reuse the pre-publication detached witness and keep the correction in private scratch at first. Associate it with the edited layer and the validated grid, sample and layout. Evaluate it at the displacement composition boundary in `source/blender/blenkernel/intern/subdiv_displacement_multires.cc`. The F22 forward trace in `source/blender/blenkernel/intern/multires.cc` provides the existing inputs and target.
2. Run the same ordinary and protected Full Direct fixtures. Compare the edited surface against the full independent reconstruction immediately before publication and after the level round-trip. Include all interior and boundary samples, check protected channels and unchanged samples, and exercise an off-weight case. Keep the existing bitwise gates. The canonical oracle is a comparison path and its agreement with its own inputs alone does not establish parity to the edited surface.
3. After the whole-surface witness passes, test reopen, Undo/Redo, strength changes and Preserve Other Layers. Decide whether the correction can be regenerated from persisted state or must be stored with the layer. The offline result does not specify persistence semantics or a Blender file format change.

The original proof checkpoint contained only the offline replay. The managed session could replay the captured logs with bundled Python, but launching Blender returned Windows `0xC0000022`. The diagnostic build and successful fixture runs came from the workstation.

## Native axis correction shadow

The audit branch now includes an opt-in implementation in the detached pre-publication witness. It collects at most 128 strictly interior selected sites per commit with the axis-aligned frame established by the proof. A site must pass the existing mask and hide checks and reconstruct exactly in the local compensated replay. The fresh evaluator owns the sorted correction list, checks the active layer and exact-level grid layout, and applies the weighted correction after layer composition. The private evaluator has no publication authority. The ordinary stage, layer payloads and serialized project data are unchanged.

The full independent CCG runs from the same private staged pages and records `STABLE01_RC2_AXIS_SHADOW` for each observed commit. Compare `selected_exact` to `selected`, `target_before` to `target_after`, and inspect `boundary_after`, `outside_changed`, `unchanged_changed` and `protected_changed`. A `MISMATCH` still produces usable diagnostic evidence. The runner flags missing, unexercised and inconclusive records. The shadow itself does not survive the level cycle and does not address unselected interior sites or seam writers.

From a clean checkout of this audit revision on the workstation:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\doc\sculpt_extended\tests\Run-RC2-Float-Trace.ps1 -NativeAxisShadow
```

Collect `native\float_trace_review.json`, both fixture stdout logs and the build identity. The report's `axis_shadow` entries are the comparison to review first. Both modified C++ translation units compiled to objects using the existing VS2022 Release flags. The PowerShell launcher and the Python parser were checked, and the original 77-sample offline proof still passes. A linked build and native fixture execution of this new shadow are pending. The managed session still receives `0xC0000022` when launching the prior Blender binary.

## Native axis result and combined interior checkpoint

The workstation completed both Full Direct fixture runs at `e7d8ebd59c4beaf731b89a8376e3e31d0ce2b590`. The two native evaluators reconstructed all 77 selected samples bitwise across the three commits. The six observations report zero changes outside the selected samples, zero changes at previously unchanged samples and zero changes in protected positions. The shadow stayed private.

Evidence archive `RC2_FLOAT_20261208_164926_559.rar`, SHA256 `cc34ddd6830ce76c1523fa9c7a938601a99a8820c7dc92121c9b03fdd3c12449`. Blender SHA256 `a8c9159265efbb7e0f44cf122130d22469aab19217bf5dadf484a84783daad65`.

| Fixture | Commit | Before | Axis exact | After axis | Interior left | Boundary left |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Ordinary | 1 | 58 | 18 | 40 | 4 | 36 |
| Ordinary | 2 | 55 | 21 | 34 | 6 | 28 |
| Ordinary | 3 | 45 | 11 | 34 | 10 | 24 |
| Protected | 1 | 36 | 9 | 27 | 1 | 26 |
| Protected | 2 | 33 | 12 | 21 | 1 | 20 |
| Protected | 3 | 36 | 6 | 30 | 2 | 28 |

The next revision uses the same launcher switch. It first evaluates the axis-only shadow, then reuses the already validated S02b payload candidates on the private pages and runs one independent CCG evaluation with both mechanisms present. `axis_payload_shadow` is reported separately from `axis_shadow`. The combined witness checks that the two selected sets are disjoint, counts exact samples per set, and measures remaining interior and boundary differences and changes outside the union. Compare `selected_exact == selected`, `payload_exact == payload_selected`, `interior_after == 0`, and the three protection and outside counters. `MISMATCH` remains expected if boundary differences persist. Neither the scope of the seam solver nor publication or persistence changes in this revision.

The independent prior runs make zero remaining interior differences a testable hypothesis. The combined C++ translation unit compiled with the existing VS2022 Release flags, the parser accepts both tags and the original 77-sample offline proof passes. Linking and native execution of the combined revision remain pending.

## Combined result and seam test

The workstation completed both fixtures at `02df731661b16b288f0414edb020f8d29b3ceefa`. All six combined observations had zero interior differences. Across three commits the axis and payload lanes made 101 selected samples exact with zero overlap, no changes outside their union, and no changes to protected or previously unchanged samples. The third commit has 24 ordinary and 28 protected boundary differences. The archive is `RC2_FLOAT_20261208_170134_612.rar` with SHA256 `8a59125c5c3fc53cfa7ba527460af187f069d0cb42b11325519c20c5c2bd274c`. Blender SHA256 is `02e4654769056bb8c55e0b0775eb094ecbb567f2f66e252a8893d6cc57c4c9ae`.

Use the next revision of the same launcher from a clean audit checkout:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\doc\sculpt_extended\tests\Run-RC2-Float-Trace.ps1 -NativeSeamShadow
```

This switch also runs the axis and payload shadows. The new seam trial starts from the same corrected private pages and applies the same tangent correction to the baseline, every full numeric probe, proposal rebuild and final retained-group replay. It requires exact interiors and unchanged protected positions before searching. Regional probes are disabled for the new trial because they do not carry the tangent correction. Existing writer selection, dependency closure, bounded group search and rollback are reused. The new trial keeps its retained proposals separate from the existing diagnostics.

Review `axis_payload_seam_shadow` in the native report. `boundary_before` must match the combined shadow. `IMPROVED` means that at least one residual got smaller without regression, even if the remaining count is unchanged. Check `boundary_after` and the interior, protection, unchanged and outside counters. `EXACT` requires zero boundary residuals and no regressions. `NO_RETAINED_WRITES` records a bounded search with no retained proposal. It does not establish that no exact solution exists. No persistent data writes are part of this test.

The C++ translation unit builds with the existing VS2022 Release flags. The launcher parsed and the report parser passed a synthetic seam result and the two previous native fixture logs. A linked build and a workstation run are pending.

## Native seam result and per-stage trace

The workstation completed both fixtures at `e8ac89be7ace3851b9ae6f43ce788cde96a35697`. The seam trial reduced the distance to the target in all six observations with no regressions. Remaining boundary counts by commit are ordinary 34, 28, 24 and protected 24, 18, 26. Interiors, protected samples, previously unchanged samples and outputs outside the admitted footprint stayed exact. The archive is `RC2_FLOAT_20261208_172100_176.rar` with SHA256 `3658cf2cac6fe1462e2d5d16cc5a7a9d6f95d7a7a9abaa97dbd6d159e0c6dba2`. Blender SHA256 is `b1ae51255ea804bcdd2411d6ab7a81f782923d48797755b49175dca51a01d1e5`.

The same `-NativeSeamShadow` launcher now records `axis_payload_seam_stages` for the retained seam trial. It traces each original boundary residual from raw object-space displacement evaluation through all six replay stages. Baseline positions are evaluated before trial payloads are installed, because the evaluator borrows those private pages. The trial uses its own freshly built evaluator. Both final traced position streams must match their respective full native reconstructions bit for bit before the samples are recorded. The runner checks unique coverage, both final counts and phase pairing.

Stage zero is raw. Stages one and two are inner grid stitching, three is edges, four is vertices, five is edges again and six is vertices again. Each sample has the target and both position sequences as float32 bit triplets. `first_trial_effect` identifies where the baseline and trial first differ at that output, with null for no observed local effect. The sculpted target is a final stitched position. An intermediate value differing from it is expected in some groups, so this trace does not by itself identify an incorrect stage or prove that an exact writer payload is impossible.

The changed C++ translation unit builds with VS2022 Release flags. The parser accepts complete traces and rejects duplicated samples, missing native parity and count discrepancies. Linking and native trace collection for this revision remain pending.

## Native stage result and writer coverage

The workstation completed both fixtures at `b74752e9d31476bee0b18dd6025189a317de2802`. The stage replay matched the final native positions for all 162 boundary samples. All 16 samples affected by the retained trials first differed at raw stage zero. The third commit has 50 residuals: 20 ordinary and 24 protected samples had no observable local change at any stage, and the other 6 changed without becoming exact. The archive is `RC2_FLOAT_20261208_173020_883.rar` with SHA256 `cd9b0281d338258e3c20518064f4f218f0d241ecc72254578a1958c1cda00737`. Blender SHA256 is `d43fc9178e2144ce64469ebd65c334aac99835af1d8eff8dfa2a74958639c561`.

The same `-NativeSeamShadow` launcher now adds `axis_payload_seam_writers`. The map expands each boundary target backward through the native stitch groups and collects the active-layer payload addresses read by those raw points, including same-face neighbor reads. It shares the direct quad, exact-level reader with the existing RC2 structural census. A row is `INCONCLUSIVE` if that reader, the dependency traversal or the query budget refuses scope.

Each complete row records the native read addresses, the subset writable under the solver's existing ownership and protection rules, the addresses selected in a trial group, the ones for which a full numerical probe completed, and the addresses retained for the final trial. `responded` contains writers whose full probe changed the target position bitwise, regardless of whether that group's proposal was accepted. `seed` records whether the target itself passed the solver's existing seed eligibility gate. The parser pairs these rows with the stage trace when available and exposes `probe_outside_map` when a numerical response falls outside its predicted probed addresses.

For each remaining residual, inspect whether there was a writable address, whether a candidate was selected and probed, whether the actual probe changed the target, and whether a proposal reached the final trial. A structural read shows potential influence. It does not show that an admissible perturbation improves the target or that an exact solution exists. This revision adds diagnostics to the private trial and introduces no persistent writes.

Both changed C++ translation units compiled with the existing VS2022 Release flags. The parser checks passed for a complete witness, duplicate rows and inconsistent sets. The previous native stage logs still parse. A linked build and native collection of the new writer map remain pending.

## Writer map result and correction search

The workstation completed both fixtures at `854effae6d7a538ab762c2f212885cddfe9e7d20`. Of the 44 third-commit samples with no final trial effect, 34 had writable candidates with no numeric probe. They form 7 unique ordinary and 8 unique protected writer groups. Eight samples responded to the numeric probes, four per fixture, without a retained proposal. Two protected output slots read the same pair of writer addresses, neither of which passed the existing write gate. The archive is `RC2_FLOAT_20261208_174236_103.rar`, SHA256 `805ea4127a97222b3199216b4d8647c7d32ac1f6ecdb930b5e8bf682188ebded`. Blender SHA256 is `116ce05c7261c83ef249fe1446bccfb431d624772060221a8a2b8c5756a77f9f`.

On this revision run the same `-NativeSeamShadow` command. Its private combined seam correction now uses deduplicated writable groups from the structural read map. It tries smaller groups before larger ones, with a ceiling of 24 numeric group attempts and four writers per group. The original seam path retains its three-attempt search. The wider private test checks each addition on a fresh full reconstruction, preserving improvements from prior retained groups and rejecting regressions on the complete surface. Existing write gates and the final full validation still apply. The test restores all trial payloads before returning.

Compare the new `axis_payload_seam_group_search` counters and `axis_payload_seam_shadow` against the previous ordinary/protected third-commit counts of 24/26. Check the writer map for coverage of the previously unprobed groups, the zero-regression counters and the final native trace parity. Numerical refusal under this bounded solver does not establish that an exact correction is impossible. The two outputs with no admissible writer remain outside this correction search.

The changed C++ translation unit builds with VS2022 Release flags. The parser accepts ordered search summaries, rejects inconsistent counts and still reads both existing native writer maps. The workstation results for the linked build follow below.

## Native mapped-group correction result

The workstation completed both Full Direct fixtures at `4662172292b5eed13f3b033c834fcd402cc48b4e`, with exit 0. Final seam traces matched the native reconstruction bit for bit in all six trials. Interiors, protected samples, previously unchanged samples and outputs outside the admitted footprint remained exact. All available mapped groups were attempted within the 24-attempt budget. No rejected group addition was retained and no persistent data was written.

| Fixture | Commit | Boundary before | Boundary after | Groups attempted | Groups retained |
| --- | ---: | ---: | ---: | ---: | ---: |
| Ordinary | 1 | 36 | 30 | 16 | 4 |
| Ordinary | 2 | 28 | 24 | 13 | 5 |
| Ordinary | 3 | 24 | 16 | 10 | 5 |
| Protected | 1 | 26 | 18 | 12 | 6 |
| Protected | 2 | 20 | 10 | 8 | 6 |
| Protected | 3 | 28 | 22 | 11 | 5 |

On commit 3, the previous trial left 24 ordinary and 26 protected differences. The mapped-group trial leaves 16 and 22, a reduction from 50 to 38. All 16 ordinary and 20 of the 22 protected remaining samples responded to at least one numerical probe. Eight of these 36 had a final trial effect and remained inexact. The two remaining protected addresses without writable inputs are `576:63` and `579:7`, the aliases of one seam point.

The next experiment is a bounded search for combinations of adjacent float32 payload values around each continuous solver proposal, on the 36 responsive samples. Validate proposed combinations against the full independent reconstruction, preserving the existing admission and protection gates and all accepted improvements. Treat the two aliases without writable inputs separately. The current native result verifies a private trial. Persistence through level changes, Undo/Redo and reopen still requires validation.

- Evidence archive `RC2_FLOAT_20261208_175457_235.rar`, SHA256 `4577b8d2fbe564da4283ee3036e6c9e2d1a550546be11f967ca494f1820ff731`.
- Report `native/float_trace_review.json`, SHA256 `b7f70117b33e433eb683ee0a32646836ca7be9882978c199fde11c346a36d1ed`.
- Blender SHA256 `a894aa5763cbe53beccd1205e3e44fc3c3a72a5598fd50147543fd91796a8329`.

## Quantized seam correction checkpoint

In the mapped-group native report, every remaining third-commit residual has the same trial position bits at raw stage zero and after every stitching pass. The defect at these observed sites survives stitching from the raw displacement output. The two aliases without third-commit write access were both writable and responded to probes in commit 1. Their masks were zero and they were visible. The MRGeo captures show the edit from `INITIAL` to `AFTER_0`. Both aliases retain the same edited position through `AFTER_1`, `EDITED_2` and `AFTER_2`. The fine rebuild changes Y by one ULP. Any fix for that point belongs to commit 1 and must eventually survive subsequent commits and reconstruction.

The `-NativeSeamShadow` test now searches adjacent float32 payload combinations around each rounded numerical proposal. It enumerates the complete one-ULP neighborhood for groups of up to two writers, adds single-axis moves of two ULPs, and tries sparse one- and two-axis moves in wider groups. The search uses the compensated detached baseline binding and a seam replay restricted to mapped residuals affected by the group. It first verifies local baseline parity against the native reconstruction. An exact local candidate is accepted only if an independent full reconstruction reproduces the local targets bit for bit and preserves the existing whole-surface gates. At most four such full checks run per group. Existing numerical proposals remain available when the bounded float search returns no exact candidate. The existing accumulated union gate still checks all retained corrections together.

Review `axis_payload_seam_group_search` for `quantized_groups`, `quantized_replays`, `quantized_full_checks` and `quantized_hits`. A hit is an independently validated group proposal before the accumulated union test. Check the final writer map and both no-writer aliases in commit 1. A private hit cannot carry forward into commits 2 and 3 because the trial restores the detached pages. Separate persistence work is required once the correction is validated.

VS2022 Release compiled the changed translation unit. An executable test verified unique enumeration of 741 candidates for six columns and 313 for twelve, and that the small search finds a two-axis combination. The report parser accepts valid search counters and rejects inconsistent ones. The linked Blender build and native exactness results remain pending.

## Run the exact-payload checkpoint

The most recent verified native run is `RC2_FLOAT_20261208_175457_235` at `4662172292b5eed13f3b033c834fcd402cc48b4e`. Its third commit leaves 16 ordinary and 22 protected boundary residuals. Native output for `38ef02c91b8ae8f787ebdbe42b62e73c9d65bae7` has not been collected yet. The quantized neighborhood executable and VS2022 Release compilation passed.

From a clean source checkout on the Windows workstation:

```powershell
Set-Location 'C:\BlenderDev\blender-t15-20261202_215757'
git fetch --no-tags origin refs/heads/audit/stable01-rc2-native-preflight
if ($LASTEXITCODE -ne 0) { throw 'Fetch failed' }
git switch --detach 38ef02c91b8ae8f787ebdbe42b62e73c9d65bae7
if ($LASTEXITCODE -ne 0) { throw 'Checkout failed' }
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\doc\sculpt_extended\tests\Run-RC2-Float-Trace.ps1 -NativeSeamShadow
```

Read `quantized_hits` together with `boundary_after` and the zero-regression counters. For the protected fixture, inspect `576:63` and `579:7` in commit 1. Corrections found by the detached trial are restored when the trial ends. An exact native trial therefore precedes any persistence change.


## Native quantized result and Q02/Q03 bounded extension

The native report from archive RC2_FLOAT_20261208_181040_638.rar confirms the 38ef02c91b8a build, both fixture exits 0 and six matching native stage traces. Third-commit boundary residuals are 6 ordinary and 8 protected; the six observations total 42 (previous mapped solver: 120). All interior, protected, unchanged and outside counters remain zero. The report records 53 quantized hits in 70 groups, 21,618 local replays and 61 retained groups. These are private shadow results, not persistent corrections.

- Archive SHA256: d4ddb00004e684aa3cca535e4fe1e500292acb588814caa5e1106d975506a381
- Report SHA256: ea6568d9328c799f50d5a25fb1cdc74699663537e95c669ff20333c73c7e5594
- Blender SHA256: 8def846f288eb7e9dae9e3519f4daf8ed8edf0a81557585d79fd34c6be740060

Q02/Q03 adds a separate bounded proposal generator after the existing quantized neighborhood fails. It tries radius-2 pairs, three-axis moves for wide groups, all same-coordinate four-writer sign patterns, and radius-4/8 singles and pairs. It is not an exhaustive lattice solver. An 8192 additional finite proposal budget applies per group across rounded centers. The existing per-group maximum of four independent full checks, local parity, trust bounds, write eligibility, full-surface gate, union gate and rollback remain in force. New counters distinguish extended visits, replays and hits; older reports are still accepted by the parser.

Standalone C++17 generator test passed with GCC using -Wall -Wextra -Werror -pedantic -O2: 564, 2004, 4232 distinct proposals for 6, 9, 12 columns, budget and finite-value checks, four-writer and radius-8 witnesses. Compile the committed test with the blenkernel include directory and assertions enabled. Blender integration and MSVC/native testing remain pending. Run the existing Run-RC2-Float-Trace.ps1 -NativeSeamShadow on this revision and compare boundary_after, extended counters, protection and trace parity against this native report.

Q04 remains a separate transactional carry-forward experiment: validate identity, exact layout, layer/strength and original payload provenance, cumulative full witness and rollback before any publication. Do not copy private corrections blindly into the live master. Q05 compensated boundary fallback remains experimental until residual reachability and alias ownership are established. Neither Q04 nor Q05 is implemented by this checkpoint.


## Q02/Q03 native result, Q04A journal and Q05A raw-position witness

The workstation archive RC2_FLOAT_20261208_182628_331.rar reproduces 8/12/6 ordinary and 4/4/8 protected boundary residuals over three commits. The extended search executed 29,356 additional local replays with zero extended hits. All six native stage comparisons match, with zero interior, protected, unchanged and outside changes. Both fixture exits are zero.

- Archive SHA256: 3870f561144c315fc71ec8438c2b6a284446a6d8c8c60e5cc6f04c372cf37f8c
- Report SHA256: dfd1acb5b9b78bc65822d3d483af75bd6d40e90112a36b192a831b787bf059ef
- Blender SHA256: cc40588fa0f76fe7645e5f588ce56e9a86a078878d8623bf2c6c6d3da9b11d0b

An offline replay of the actual 42 remaining raw position triplets verified that float32(target - raw), added to raw on nonzero axes, reaches the target bitwise in every case. All residuals are stable across the recorded stitch stages. Thirty-eight output slots have complete, fully writable mapped readers and pass seed eligibility; the four remaining observations are the two protected aliases in commits 2 and 3. This is not a tangent-space reachability proof.

Q05A now exercises that fixed-state post-sum compensation on a fresh independent CCG descriptor. It keys corrections by exact ptex/u/v, deduplicates aliases with identical expected bits and delta, refuses conflicting keys, requires all mapped readers to be admissible, checks the raw reference bits before adding the delta, and checks the entire independently rebuilt surface against the retained union. It retains no descriptor or state. The original seam report is unchanged. The additional raw_position_shadow reports actual eligibility, exactness and all protection/outside counters. This is an upper-bound diagnostic, not a production proposal: the strength and lifecycle semantics of a persistent residual representation have not been established. A post-sum correction is deliberately distinct from the existing Z tangent shadow.

Q04A records master, pre-trial staged and proposed payload triplets for the mapped readers, including the currently non-writable aliases. The parser compares adjacent captures by grid/sample, corner ID, layer ordinal, strength and layout. The journal and transitions are observational only; a matching ordinal and payload is not a durable identity or permission to write. The two aliases 576:63 and 579:7 must be checked in both transitions. Actual private carry-forward and publication are deferred until the journal establishes the baseline and a lifetime/identity contract is implemented.

Run the existing -NativeSeamShadow launcher with this revision. Native MSVC compilation and full validation of Q04A/Q05A are pending. The 42-sample offline proof used the extracted report, not this new C++ path.


## Q04B: private pair carry witness

The actual workstation archive RC2_FLOAT_20261208_184321_569.rar at 800c338d44a0 confirms the Q05A native result. Both fixtures exit zero. All 38 eligible observations are exact with no outside, protected, unchanged or interior changes; remaining boundary counts are ordinary 0/0/0, protected 0/2/2. All six Q04A journals are captured (162 rows in total). The adjacent-transition summary is 42 matches to the uncorrected stage and 29 not observed. These observations do not prove durable identity.

- Archive SHA256: 858d2575bc4cc25b619c9dd40d26634a602771c8fe295891f676263acf10cc8c
- Report SHA256: 6da8b74913953bc82abafd26324e909831aaa30c01f7b2d1df471cb1bc752939
- Blender SHA256: 0244b7d5b6961bdfbbaf51ccb886c93a9244091f2fb485f17aba9000026872bb

Protected grid 576 sample 63 (corner ID 577) and grid 579 sample 7 (corner ID 580) read exactly the same two payload addresses. Both were writable in commit 1; both are not writable in commits 2 and 3. Only the second retained payload differs from the original stage (Y 384a0c14 -> 384a0c13). The target bits are bd52e862,37d6e652,3aee19f3 in all three observations. Both later trials stay at bd52e862,37d6e653,3aee19f3 through every stitch stage. Their current master and stage bits match the prior uncorrected payloads. The ordinary fixture is not the same witness.

Q04B is deliberately a narrow retrospective experiment: the runner supplies a fixed-width manifest only for the exact protected fixture SHA256. The native trial validates both corner IDs (including uniqueness), exact layout, strength, layer ordinal, both historical stage payloads, the target, raw/stitch trace, current read dependency set and non-selection. It refuses hidden or fully masked samples. It makes a second independent full reconstruction by temporarily replacing a detached directory entry with a newly copied page containing the prior one-ULP proposal. The existing raw corrections are also supplied. All positions must equal the already validated raw witness except the two historical aliases, which must now be exact. The page and directory pointer are restored before returning; the master and live CCG are untouched. This is NOT a persistent registry, actual carry across transactions, or permission to write a previously protected point.

Run the existing -NativeSeamShadow launcher. Review carry_pair_shadow. Expected ordinary records are NOT_REQUESTED; protected commit 1 NOT_APPLICABLE and commits 2/3 EXACT_PRIVATE with boundary_before=2, boundary_after=0 and zero regressions. Refusal or rejection is useful evidence and must not be interpreted as success. MSVC compilation and native execution remain pending. The 29 unobserved historical transitions still require a general monitor; strength/visibility semantics, cumulative lifecycle, and a durable correction representation remain unresolved.


## Q04C: discovery-driven private carry

Native archive RC2_FLOAT_20261208_185937_367.rar confirms the f533a347221e historical witness: both fixture exits zero, protected commits 2 and 3 EXACT_PRIVATE, all six final private surfaces exact. The operational level-cycle mismatch is still unresolved.

- Archive SHA256: 912215fe21db154f1776ca80c40c21c39aeacd5807b6b899007f8e6766e2eaa3
- Report SHA256: ec7c57eca32214b77f5a54a6c9c4ca85661a1acc014680a639df68b2ef2a2bc7
- Blender SHA256: fe86a4c97cffe61be8f141164a115bd093b90e525c46f4162514704275a48bda

Remove the fixture SHA/address/payload constants from the runner. First execute each original fixture with no carry request; validate its native trace, raw and payload evidence. Derive a unique compatible historical two-reader pair with exactly one changed writer, earlier exact result, identical target and stable raw bits, matching corner IDs/layout/layer/strength and original payload provenance. Every unresolved epoch must derive the same manifest. A missing or ambiguous history, differing dependency or unsupported residual requests no replay and requires review. A fully corrected discovery lane needs no second run. Otherwise execute a fresh process on the unchanged fixture with the derived manifest and separate output folder carry_replay. Require identical pre-carry evidence and native EXACT_PRIVATE in every remaining epoch. The C++ independent oracle and rollback are unchanged.

Offline verification on the extracted native report derived exactly the previous 28-word manifest from commit 1 for both later protected epochs, and no request for ordinary. Four mutations (master bits, corner ID, strength, dependency set) refused the manifest. This is report-level testing, not native execution of the revised runner.

Report keys carry_discovery, discovery_exit and native_run identify the two-pass flow. Run the existing -NativeSeamShadow command. No C++ changes in this checkpoint; build/runner execution pending. The discovery and replay still implement only one stable two-alias witness within a fixture, not a general in-process journal, persistent registry, or layer-semantic compensation. Do not use the historical word tuple as a publication contract. Q06 must establish stable owner identity, versioned provenance, active stack/weight and level semantics, invalidation and transaction integration before any operational use. The level-cycle hash is still a separate required gate.


## Q04C native validation and Q06A/B private registry foundation

Evidence archive RC2_FLOAT_20261208_191525_937.rar, build source d29d3258a20d7929057daed57eb5a6bafa93f589, installed. SHA256:
- Archive: 754f1539f9c3d5639d7fe4f482ef04ebbe0168e98afd1c1e5d93ff879f37ee75
- Report native/float_trace_review.json: 52191d0d72a21daf64586d17f9db76b3cec00cf8980c0c6d07056ebd4a1cce71
- Blender: 3922dc8c1a0345170b7d8bdc9ef253a0d4bedfb220a099de182ffcc9d2642e73

Ordinary discovery NO_RESIDUAL, raw final counts 0/0/0. Protected discovery UNIQUE_PAIR from commit 1 for commits 2 and 3. Both discovery and replay exit zero; raw final counts 0/2/2; pair replay exact in commits 2 and 3, final counts 0/0/0. Runner enforced identical discovery/replay evidence and all native protection gates. No master stores or authority. The operational lifecycle still requires review.

Q06A/B adds a private, pointer-free sparse evidence registry. It reuses the existing XPERF Ticket, per-channel Revisions and transaction Plan checked budget. Separate domains distinguish payload replacement, tangent evidence, and raw position evidence; none is silently converted into another. RawPosition remains a fixed-state witness, never an additive layer. Keys require owner-resolved nonzero layer/corner identities and sample address. Scope includes owner/view/publication/layout plus stack/cage epochs and position/mask/visibility/topology revisions. Duplicate keys, nonfinite or no-op records, zero strength and over-budget input are refused. Group closure/provenance and independent native verification remain external mandatory preconditions. An exact-scope read before and after the verifier is required. Failed preparation leaves prior evidence intact; it cannot be used with a different scope. All reads copy evidence, not live pointers. No live writer, serialized DNA, publication or implicit cross-epoch carry exists.

Standalone test source rc2_correction_registry_test.cc exercises budget, duplicate keys, nonfinite, group verification refusal, copy ownership, owner/view/publication/stack/cage epochs, channel invalidation and stale preparation. Compile as C++17 with assertions enabled and include source/blender/blenkernel. This checkpoint introduces the header and test; integration and executable test are pending. Existing native solver and runner are unchanged.

Q06 next: audit actual runtime owner identity and mutation coverage (including undo/reload, layer controls, levels and legacy binding); map admitted native evidence into this registry without inventing identities; independently verify full CCG output; define strength/visibility semantics for each domain before considering RegionTransaction/ChannelPlan integration. Do not serialize raw position overrides or promise compatibility until these contracts are established. Keep level-cycle exactness as a required release gate.


## Q06C ownership audit and native registry binding

Source audit: BKE_multires_owner_registry.hh allocates non-reused process epochs and exposes an original object/mesh/modifier session key; Ledger explicitly does not certify external edits or memfile decode. BKE_paint.hh owns the Ledger in SculptSession, paint.cc observe_multires_owner/pbvh_ensure binds it to the original object and retires it at PBVH replacement/free. MOD_multires.cc copy_data deep-copies layer storage; runtime Subdiv is distinct. multires_sculpt_layers.cc inspect_storage validates serialized corner bindings against the actual Mesh attribute without repairing data. MultiresSculptLayer DNA has no individual durable ID. Neither ordinal, pointer, name nor the runtime ledger is a persistent layer identity.

Q06C binds a Registry only inside the existing serialized detached review. Owner/view come from the actual SculptSession, original mesh and modifier session identities must match, corner inventory must be Matched with no rejected descriptors, and PBVH clocks must match the captured change set. A fresh process-unique local layer/snapshot/stack/cage epoch identifies only this single call; no claim of cross-commit or cross-undo mutation coverage. The complete union is one conservative verification group. Records capture original/proposed payload bits (S02b plus seam and historical writer), unweighted tangent correction (zero to term), and raw expected/target bits keyed by corner/sample. The verifier checks the installed private payload bits, reconstructs the evaluator tangent and raw lists from sorted registry records, independently rebuilds the CCG and compares every position to the previous accepted witness. The registry is copied and invalidated before leaving the call. Historical replay is separately checked while its private page remains installed. It does NOT reapply payload records from original storage, does not verify a general durable identity or permit publication. The parser requires MATCH_PRIVATE in CURRENT and any exercised HISTORICAL lane. All original native acceptance gates remain in place.

Semantics: payload replacement belongs to the active native layer and naturally participates in ordered float32 weighted composition; a previously proven exact final position is not guaranteed at another strength. Tangent shadow adds an unweighted residual multiplied by active layer strength after stack composition; because operation order differs from ordinary layer evaluation, it is not equivalent to changing that layer's payload. Raw position shadow is fixed-state post-sum compensation; scaling it as a layer delta, reusing it at another level or another cage, or serializing it as persistent absolute position would be incorrect without further proof. All three are currently evidence only. Q06D must derive/verify a weight/visibility/level contract before binding to master or introducing any DNA change.

Existing -NativeSeamShadow launcher exercises the additional registry lane. Native compilation and execution pending. The previous Q06A/B standalone test remains to be compiled. No modification of native master publication, file schema or ordinary evaluator behavior. Level-cycle mismatch remains the required release gate.

Q06C additionally reuses PERF03 master-write observations (layout, displacement, layer payload) and layer recipe as conservative revocation checks. The bounded private snapshot copies exact coarse coordinates, edges, ordered corner arrays, face offsets and stored corner IDs, and rechecks them before/after the registry verifier. Recipe equality and notification epochs are still not complete mutation coverage. The 16 MiB coarse metadata limit is separate from the record budget; no dense high-resolution surface is retained in the registry.


## Q06E — independent payload reconstruction and fixed-state semantics probe

Q06C's register verifier previously reused the already corrected detached pages. Q06E creates a second independent descriptor directory from the ORIGINAL layer, and private pages from original payload bytes plus the immutable packed/dense stage, using the existing exact_stage_slice_store. Historical writers get an independent page even outside the current dirty set. No source corrected page is copied. Each payload record must match its expected float32 bits on this fresh page and the accepted proposal in the first private directory, and must be an admitted current writer or the separately verified historical writer. Apply exactly once, then compare all active-layer descriptors and materialized payload bytes with the accepted private directory. Rebuild a fresh CCG from the new layer stack and from the registry-derived tangent and raw lists. All positions must match the accepted witness. Extra pages are bounded to 16 MiB (not peak process memory). No live master or previous evaluator is modified.

Q06E also performs four independent same-state A/B comparisons on CURRENT only: zero strength, subthreshold 5e-7, hidden active layer, negative strength -abs(original). Baseline = immutable staged payload without corrections, corrected = registry payload plus weighted tangent correction when the layer is effective. The raw list is intentionally never attached to a changed-weight/visibility evaluation. At zero, subthreshold and hidden, the two full surfaces must be bitwise identical. At negative weight the two surfaces must be finite and comparable; the changed count is reported, not required to be nonzero or equal to the original target. The original private layer strength/visibility and corrected payloads are then restored, the original raw terms reattached to a fresh evaluator, and full positional parity must be recovered. Every temporary evaluator is released before altering the pages/stack it borrows. HISTORICAL is separately rebuilt from master/stage but does not repeat the weight matrix. The runner gates the new counters and compares CURRENT discovery/replay evidence. These tests are scoped to the existing native equal-level fixtures and are not an operational strength/visibility/Preserve Other Layers implementation.

Semantics decision: payload replacement is the only current representation with ordinary native layer arithmetic, but exact target parity at another strength remains unproven. Tangent residual is an additional unweighted term scaled after composition; it cannot be folded into payload without a new reachability proof. Raw is an exact-state diagnostic only. Do not treat raw expected bits as sufficient proof of owner/stack/level identity. Q06F must study a compensated layer representation with an explicit reference evaluator and lifecycle contract before introducing persistent storage; no raw override publication. Current Preserve Other Layers coverage is only the existing recording/selection fixture; alternate layer controls and level transitions require separate native tests.

MSVC and runner execution pending. The standalone Q06 registry contract test is not yet executed. This checkpoint intentionally adds diagnostic reconstruction cost only, not a new interactive path.


## Q06F–J cumulative checkpoint: bounded weighted low witness and private exchange

Q06F/G adds an experimental weighted low term in object space before the last float32 rounding, rather than a post-round position addition. For the same exact snapshot only, compute L and D from a fresh native evaluator with the registry-derived tangent terms and independently replayed payloads. Require float32(L+D) to match the original raw expected bits. Solve low = (target - (double(L)+double(D)))/weight per component, checking the rounded low and up to four adjacent floats on each side. Evaluate float32(double(L)+double(D)+double(low)*double(weight)) only at the admitted PTEX key and exact baseline, with zero terms preserving the native addition. Require full CCG parity to the accepted raw/carry witness; report low_result, low_keys, low_solved, low_mismatch. Refusal/mismatch is a legitimate research outcome and does not invalidate the original raw reference; it does not authorize the alternative. The alternative is STILL an object-space fixed-state witness, not a proven per-layer tangent low component, nor a cross-weight or cross-level representation. The ordinary evaluator path is unchanged except for the empty shadow check already present.

Q06H: the existing strength/visibility matrix continues to exclude raw and weighted-low overrides at changed state. The standalone contract test adds explicit level/layout refusal; no resampling of residuals or real level-cycle fix is claimed. Preserve Other Layers remains scoped to the existing protected recording fixture; a separate native matrix is required for alternate layer controls and overlapping edits. Do not equate that fixture with exhaustive Preserve Other Layers coverage.

Q06I exercises ChannelPlan on private evidence only: reserve bounded record bytes, verify and seal the exact snapshot, exchange an owned record array via a no-throw callback, increment only a private revision copy. Deliberately change Mask revision and require stale plan refusal before callback. The parser gates both counters. No live master transaction or serialization is added. RegionTransaction integration requires a mathematically sound native layer representation and complete ownership/rollback/lifecycle proof, not a fixed-state object-space witness.

Q06J static cumulative review: registry shadow scope remains one detached call; original master and the earlier solver pages remain read-only during independent reconstruction; raw and low evaluators are destroyed before changing private stack/pages; duplicate key and full surface gate remain; diagnostics remain bounded and only in the opt-in RC2 path. Standalone test adds positive/negative weighted-low witness and subthreshold refusal. Native build, standalone compilation, MSVC and runner tests have not been executed in this checkpoint. Run the existing NativeSeamShadow campaign first, then inspect registry/semantic/low/transaction counters and original level-cycle invariant. Publication, durable layer identity, actual lifecycle correction and production performance remain separate gates.


## Q06K — master observation contract and cumulative admission screening

Native archive RC2_FLOAT_20261208_195950_668.rar, build c2447c6d0baa:
- archive SHA256 9316f5f01a15121da9b98b3168949c73fe018b093c9f436e7808483cacd177c6
- report SHA256 9e6da189899acf7cfe8fd9383eb6e9d005955db3a0acafa060eba5df492a7cd3
- binary SHA256 136a913c3285fd5f3a8b7380afd32200c63d897309dbd9ec65b53b585459cf81

Both native processes exit zero; all six CURRENT registry rows REFUSED_MASTER before replay. Both runner entries have an error; no historical second run. Raw oracle still gives 0/0/0 and 0/2/2 (38 admitted exact, no protected/outside/unchanged changes). Probe flag enabled. Layout/displacement remain unobserved, first layer token zero, subsequent AFTER_0/1/2 layer observations ordinary 188/336/468 and protected 160/270/412.

ObservedWriteEpoch::snapshot exposes distinct Unobserved (0), Observed (nonzero non-sentinel) and Exhausted (UINT64_MAX). Existing read() behavior and all old consumers remain unchanged. The private registry requires enabled observation, rejects exhaustion, accepts stable unobserved tokens only within the existing quiescent independent diagnostic, and checks raw snapshots across the same boundary. Capture six dependency observations (layout, base displacement, layer payload, grid/base mask, visibility); refuse any transition including zero-to-nonzero. No artificially advanced counter, no authority or claim that unchanged observations certify master equality.

Additional source-screening corrections: historical page replacement can invalidate admitted(slot) for other selected samples on the same grid; preserve previous private-page identity for that one grid and re-check current selection/mask/visibility, never use it to admit the old writer. Sequential payload records at one key are coalesced only if exact intermediate bits join; cancellation removes the record; conflicting chains or duplicate tangent/raw records still refuse. Keep independent page byte equality and all-position parity. Report diagnostic stage, master state counts and separate weighted-low baseline mismatch/rebuild failure/no-work from numerical unreachability. Parser permits empty individual domains, still requires a nonempty union, verified raw cardinality and unique-key count, exact replay and private transaction gates; preserve observed registry rows in JSON even when validation raises. Other identity, corner inventory, geometry/topology, budget, mask/visibility, lifecycle and master-store protections unchanged.

The standalone test extends existing registry tests with unobserved/observed/exhausted transitions, sticky exhaustion and visibility invalidation. Q06K does not weaken any operational publication gate. Native execution and full MSVC compilation of the new checkpoint still pending; weighted low, strength and transaction probes were not exercised in the failed archive.

Additional verification: a standalone C++17 reproduction of the exact new observation type, atomic epoch implementation, lifetime allocator and six-slot snapshot passed assertions under GCC and Clang with -Wall -Wextra -Werror -pedantic -O2. Tests cover legacy zero read, zero-to-observed, monotonic transition, Visibility dependency, independent Colors observation and sticky exhaustion. This isolated reproduction is not a full build of the repository header or native Blender. The runner now checks tangent cardinality against the actual earlier combined axis witness rather than requiring an arbitrary positive number. Native compile/replay remains pending.


## Q06K native acceptance / Q07A-B tangent-low shared writer candidate

Archive RC2_FLOAT_20261208_201425_417.rar verified from actual file:
- archive SHA256 c958f7762bfea95d683f1cc8039296d0d44f1f7966d7021b8c12b648c65ef519
- report native/float_trace_review.json SHA256 0801e6afb0cc4b03643ad498db8dcbe8d5ffb5201739b9c16063ac595bd98f10
- binary SHA256 785e7009d5a3a6bdde49cfc00d0a95d3fd8d0f2811bd130824bda155b6b3f834
Both fixture entries exit zero, discovery/replay match. Eight registry lanes MATCH_PRIVATE, 168 payload records replayed, 95 axis terms, 46 raw records, 20 unique PTEX-key observations (17 CURRENT, 3 HISTORICAL) solved by weighted low, zero surface/page mismatch, 8/8 private exchanges and stale refusals. 24/24 changed-weight/visibility tests on payload+axis terms, no raw/low attached in that matrix. No master stores or authority; level cycle still fails.

Q07A/B adds a bounded separate tangent-low candidate. Use the existing native quad raw reader census and analytic response (tangent basis times active strength divided by seam averaging count). Only admitted current writers may participate; aliases share columns keyed by the native corner/sample slot. Form three equations per raw target key from the independent native limit and displacement, using zero RHS on already exact axes. Solve a small coupled double system by bounded successive orthogonal projections (256 passes; at most 384 rows/columns), then quantize to sparse float32 low components. This is a proposal, not an exhaustive solver; refusal cannot prove unreachability. The new fresh descriptor contains only writer slots and tangent residuals, not raw target positions or PTEX corrections. During every raw evaluation resolve the native reader set, use the same transformed/weighted seam-response coefficients and accumulate the separate low contribution in double before final rounding; keep the native high displacement path unchanged. Unsupported read mapping fails with nonfinite output, and independent full CCG parity, outside and protection checks decide admission. No raw override allowed simultaneously. This is a parallel linear low path, not yet integrated into the high path's native layer arithmetic, or a proof for nonquads, lower levels, arbitrary weight or persistent storage.

Report tangent_low_result, tangent_low_writers, tangent_low_mismatch, tangent_low_outside, tangent_low_protected; a failed candidate is a legitimate research outcome and never authorizes publication. Original Q06 witnesses/gates remain mandatory. New standalone solver assertions prepared, native compilation and execution pending. Q07C onward: after results, refine coupled constraints if necessary (including non-target dependent raw points), test actual low under alternate layer controls, establish durable identity, preserve other layers and lifecycle, before any master transaction/DNA change. No operational master mutation in this checkpoint.


## Q07C/D — native control and overlap matrix (private tangent-low candidate only)

Q07A/B has not yet been compiled or run. Q07C/D runs only after its full original-state tangent-low oracle comparison is exact. CURRENT performs an independent complete raw-reader census, then computes the global six-stage forward closure of the actual nonzero tangent-low writer set. The same candidate is evaluated without re-solving at eight states: active zero, subthreshold, hidden, negative, half original strength, another effective layer muted, reversed private stack, and a synthetic overlapping payload edit in a second effective layer. Inactive-state policy omits both axis and tangent-low terms; active states use the unchanged writer residuals and the native response for that state. All comparisons are to the high evaluator at the SAME state, not to the previous sculpt target. Count nonfinite outputs and every changed sample outside the conservative closure or on a protected sample. At negative/half strength no requirement of nonzero change (rounding may erase a low contribution). Reversal updates the private stack links and active ordinal, then restores. Overlap copies only a second layer's descriptor directory and one materialized page, changes an existing low writer's Z payload by 1e-4, and requires an actual high-path change inside the low closure. It does not execute the interactive Preserve Other Layers operator, nor prove its general semantics. After restoring controls and private payloads, require full original oracle parity again. All temporary evaluators are destroyed before changing their borrowed descriptors. Original master, existing native registry gates and the Q06 weight matrix remain unchanged.

Report tangent_controls_result, states, changed, outside, protected, inactive, nonfinite, restore, closure and overlap_changed. A candidate that fails the original-state oracle is NOT_ADMITTED; HISTORICAL_ONLY denotes the historical original-state witness with no extra matrix. Partial/refused or mismatch controls are reported distinctly and grant no authority. The parser verifies consistency but does not turn a research failure into successful tangent-low admission. MATCH_PRIVATE requires all eight cases, actual overlap, nonempty closure, zero failures, and exact restoration. These are preparation for Preserve Other Layers tests, not full lifecycle or persistence validation. Native build and runtime testing pending; no DNA changes or writes to master. Next run the cumulative NativeSeamShadow campaign before designing persistent storage.


## Q07A-D native acceptance and Q07E1/E2 foundation

Archive RC2_FLOAT_20261208_211714_997.rar reopened and verified:
- archive SHA256 43533273086c834d80264e71de87db04f9cbc15089fa7e382edccb0894d3ba6d
- report SHA256 5f9bf4ec61e4d8ff468a3ddaf428246e27ecd41de9c8c37c9e57d58acfe92d38
- binary SHA256 29ebf73ccc2054e7ff9f9756a63a36e7af5954eb7f0061873cadd075252b9a2b
Build source 102d5a3108da364216e9cd8411650e9303d111c2, status installed. Both fixture entries/discovery exit zero, no runner error. Eight final lanes MATCH_PRIVATE tangent low, 46 writer observations (38 CURRENT + 8 HISTORICAL); six CURRENT lanes all eight control states MATCH_PRIVATE, 156 changed observations, 16 overlap observations, zero outside/protected/inactive/nonfinite/restoration differences. These are private quad L4 proofs, not production publication.

Q07E1 adds scalar SDNA fields sculpt_uid per logical layer and sculpt_layer_uid_high_water per modifier. Add/duplicate allocate a fresh positive ID above high-water and every existing nonzero ID; copy_layer preserves ID for evaluated copies and detached Undo clones, explicit duplicate replaces it, copy preserves modifier counter. Removal/clear do not lower counter. Zero remains legacy/unassigned; no read/eval or implicit migration of old layers. Duplicate/negative IDs and exhaustion leave new ordinary layers unbound rather than break existing authoring; residual admission must refuse ambiguous IDs. IDs are local to logical modifier history, not global; memfile Undo may restore counter and reuse IDs on a new branch, so runtime owner/view and mutation checks remain mandatory. SDNA scalar write/read expected to follow existing struct/list serialization; old-file defaulting, full save/reopen and Undo behavior not yet tested. Existing focused Undo locates some layer snapshots by name and directly reattaches detached layers: before residual publication, audit and upgrade those bindings, never infer persistent identity solely from a name.

Q07E2 introduces a bounded pointer-free record contract (layer uid, corner id, level, sample, expected high bits, low bits). The current native private candidate encodes records then resolves them using verified corner identities, exact level/layout, current private high payload bits and original admission, rebuilds sorted runtime slots and requires bitwise roundtrip before full evaluation. Legacy UID is a private proposed ID only and is logged LEGACY_PRIVATE, not written to the original modifier. PERSISTENT_ID records have an assigned scalar ID, not a persistent residual array. No record arrays serialized or attached to the live layer/evaluator yet. No raw target coordinates stored. Record order is canonical, duplicate/invalid/nonfinite keys refused. The 128-record cap is a diagnostic budget, not the eventual file format limit. New counters sparse_identity/sparse_roundtrip are independently checked by the runner. Existing Q07 control and Q06 transaction gates retained.

Next audit writer coverage before any persistent residual array: clear/free_layer (also used by topology remap), allocation, COW, duplicate, merge/flatten, transfer/remap/orientation, level changes, Undo metadata/deleted group/frame, SDNA read/write corruption and old file behavior. Establish update/revocation on every mutation and real Preserve Other Layers operator test. Only then enable sparse array storage and evaluator consumption. Do not silently drop residuals in old-build save or during topology/level migration. No master displacement writes or persistent residual publication in this checkpoint. MSVC/DNA generation and native test execution pending.


## Q07E3a — identity-aware Undo and mutation audit

Audit at 4ca80a133bdc: sculpt_undo.cc focused metadata and frame capture/restore, L0 base restore, deleted group and merged group exchanges formerly selected by name. Deleted group redo could detach some entries before detecting a missing later one. Added UID to metadata/frame/detached item and active identities; assigned layers match by UID only, legacy zero IDs match by name only when both sides are legacy. Validate positive ID and legacy-name uniqueness inside the resolved modifier. Group restore/detach targets and incoming identity collisions checked before exchange; merge original indices recorded before detach and sorted for the next reinsertion. Merge live snapshot tracks UID alongside name. No changes to existing CCG/payload undo algebra or name-based modifier resolution; those are not yet sufficient for persistent residual authority. Commit/rebuild failure and allocation rollback paths still need separate transaction audit; do not claim group exchanges are universally transactional. Existing name-based metadata does not implement rename undo; this change does not add it.

Mutation inventory: add/duplicate allocate logical identity; clone/copy preserve it; move/group metadata retain it; remove/detach/clear release or transfer layer owner. merge_layers_validated folds high payload and resets destination strength: cannot merely copy low terms; needs compensated merge and full oracle or explicit refusal. free_layer/allocate_layer_grids and remap_surviving_corners_prevalidated can destroy/rebuild directories; corner remap must transform low frames/orientation or refuse; topology remap, transfer and reshape need independent remapping/re-solving contract. Normal lower-level flush/level rebuild must not reuse fixed-level records without a sampling proof. Legacy compaction must not free a high zero page that has low contributions. SDNA scalar identity in previous checkpoint does not yet serialize residual arrays. Next: bounded residual storage lifecycle contract with explicit operation policy, and native identity/Undo test (add, duplicate, rename, move, remove, group exchange, memfile save/reopen, legacy fixture). No actual residual storage/publication enabled. Static source review only, no MSVC or standalone test execution claimed in this checkpoint.

Additional screening before publication: merge preflight now follows the pending Commit, all outgoing snapshot names and incoming identity arrays are allocated before detachment, and staged outgoing items remain non-owning until transferred. Group reinsertion raises the modifier high-water to any restored UID. Metadata restore rechecks resolved layer addresses after pending Commit. This reduces partial exchange exposure but is not a full native transaction/rollback proof; notably post-exchange rebuild and metadata allocation failure still require coverage.


## Q07E3b/c — dormant DNA staging ownership and conservative mutation guards

Add typed SDNA MultiresLayerResidualStage (corner ID, sample, high XYZ, low XYZ; 32 nominal bytes; UID/level inherited from owning layer) and pointer/count in layer. Empty legacy null/zero, invalid structural read null/-1. Bounded 128-record diagnostic storage. Set only accepts a detached metadata owner with empty high/base storage and no links; caller must still prove native binding/high payload. Validate finite bits, nonzero low, ordered unique keys and exact sample domain. Deep copy via copy_layer and free via free_layer, so focused Undo clone and modifier copy use the same ownership primitives. MOD blend_write/read add typed array IO, preserve valid-sized invalid-content staging for review; malformed read becomes explicit invalid sentinel. No evaluator reads the stage, no live publication and no file with nonempty stage produced by this code. Ordinary legacy geometry unchanged by empty fields.

Native private solver now creates actual DNA staging owner, clones with clone_detached(), verifies separate pointer and exact bytes, destroys original, reconstructs pointer-free records from clone, rechecks previous full binding/high gates and reconstructs native CCG. sparse_owned_roundtrip must equal admitted writer count. This exercises allocation/copy/free, NOT actual save/reopen or memfile serialization. A future test must attach staging only to a disposable controlled fixture to test IO, and must never label it operational correction.

Conservative guards skip zero compaction on staged layers, refuse compatible()/recording/merge-to-base, layer merge and topology remap, and refuse legacy void initialize_layer_grids when staging is present. The void refusal is not sufficient for all caller semantics; this is a blocker for live attachment. Delete/clear still destroy the owning layer intentionally. Additional mutation paths (reshape, transfer, actual native writeback, undo payload swaps, raw descriptor copy, lower-level evaluation, modifier application and older-build file save) are NOT certified. Dormant staging is not a second geometry authority; any externally crafted file containing it still evaluates only the high path. Before enabling operational storage, complete caller audit and status propagation, actual SDNA save/reopen and Undo tests, robust malformed-file handling, and evaluator semantics. Native build and tests pending.


## Q07E3d — native file/identity/ownership campaign

Add read-only RNA sculpt_uid and residual_stage_count. Optional -ResidualIO flag on the existing cumulative runner launches a separate background campaign after the geometry lanes, using the original SHA-pinned ordinary legacy fixture as READ-ONLY input. Prepare tests legacy zero IDs/staging, duplicate/add/delete/re-add high-water, rename and move. Save a newly named disposable fixture. Seed process has an explicit BSE_RC2_RESIDUAL_IO=SEED, background-only exact modifier/layer marker. Native read hook rejects bad sample/nonfinite/duplicate/zero records on an independently allocated detached owner, then transfers one test-only residual allocation to the marker layer. No seed in normal files/runs or other phases. Trace records use exact float bits. Copy real object and mesh IDs to exercise modifier deep copy, save source+copy, reopen in new process, remove source owner, save surviving copy, reopen and exercise actual global memfile Undo/Redo with changed object name and exact layer metadata. Every phase has exit, JSON, logs and output SHA; original fixture digest rechecked, explicit failure if no actual memfile read evidence or bit parity. No production geometric consumption. This is a staged-storage test, not sculpt payload Undo or operational publication.

Actual malformed file read (structural pointer/count corruption), focused Sculpt Layer group Undo/Redo, reshape/detail transfer, and production evaluator still need separate tests/implementation. The native seed is test-only and never called by the geometry runner; -ResidualIO intentionally produces dormant staging files that must not be used as artist projects or opened/saved in older builds. The new test is not run yet; background operator poll/context and memfile support must be verified, as well as native SDNA compile. A failed phase remains explicit, not marked as passed. No changes to master geometry.

Final static screening: separate RNA flag calls avoid enum bitmask ambiguity. Seed requires both SEED and seed-phase environment values; geometry replay explicitly strips these flags from inherited campaign settings. Runner verifies every native marker header, including UID, valid flag, record cardinality, and exact high/low bits, not only the presence of a record line. No MSVC build or native file/Undo execution yet.


## Q07E3d-FIX01 — background metadata Undo null-stack crash

Native crash file Q07E3d_crash.txt SHA256 cadd15a1875daf657c3fdcc1ee609faab92d887e21ed3fd80c1d0cd39d8f3e34, build 43e27386b10a. Exception 0xc0000005 reading 0x10, stack sculpt_layer_first_stroke_anchor_eligible line 5378 -> anchor_ensure -> push_begin_ex -> sculpt_multires_layer_move_exec line 3004. At pinned source line 5378 reads ustack.step_active; ED_undo_stack_get returns wm->runtime->undo_stack, and ed_undo_push_exec explicitly documents background stack not initialized until an explicit push. The metadata scope unconditionally opens/closes focused Sculpt Undo. The observed fault is consistent with the null stack, not a DNA load fault. Pointer value not directly captured by dump.

Fix scope at the call boundary: in background with absent stack, allow simple metadata operation without starting or closing Sculpt Undo (log BACKGROUND_NO_STACK). With stack, require scene, valid sculpt session, PBVH and no step_init, otherwise cancel before metadata mutation. All 12 scope callers check allowed(); destructive group delete/merge require captured() and cancel otherwise. get_active_step guards null stack. No changes to stroke Undo algebra, no global enabling/disabling Undo, no pretend successful snapshot. Other push_begin_ex callers are not certified by this fix. The residual IO script writes flushed progress checkpoints before native layer ops, save and memfile Undo/Redo. Runner records scope traces. New -ResidualIOOnly runs build/install then pinned ordinary persistence campaign without repeating the geometry lanes; binary commit and fixture hash remain validated. Prior private reconstruction evidence is unchanged but not a validation of the new binary. Native MSVC and runtime regression test pending; memfile background capability still uncertain. No residual publication or evaluator changes.


## Q07E4A-F — detached native residual binding, multilayer and sparse face index

The previous FIX01 native campaign was reported PASS on the uploaded RC2_FLOAT_20261208_224749_603 archive: prepare/seed/reopen/memfile 4/4 exit zero, one BACKGROUND_NO_STACK scope, one dormant L4 record, 6 reads/6 writes exact, four structural negative tests. This is not a geometry correction or focused stroke Undo proof. Re-run cumulative geometry on the new binary.

Add explicit bind_staged_residuals option to independent full-reference builder ONLY. Resolve actual mesh corner binding, unique positive layer identities for staged owners, exact level and materialized high/base descriptors, finite sorted records and exact high XYZ bits. The binding is owned by a fresh Subdiv descriptor, borrows only the replay stack and never consumes dormant staging in ordinary Blender. At most 512 records overall (128 per layer), quads L4 fixture scope; stage owners with zero/tiny strength or hidden/group-hidden are validated but excluded from the effective index. No automatic live consumption. Sort entries by PTEX face, layer ordinal and writer slot; binary search face then use native reader order and linear tangent response for affected layers only, double accumulation then single float rounding. Empty face has no reader census. Keep old explicit tangent lane as independent comparison of binding/index and ordering (same underlying native response algebra).

Private accepted tangent candidate attaches its independently owned clone to private layer descriptor, restoring original fields via scope guard. Compare indexed reconstruction with original explicit lane for original state, all eight CURRENT control states, and HISTORICAL original state. Two-layer witness uses a synthetic nonzero low at an existing overlapping materialized writer on a second layer; confirm second directory is actually bound, compare entire surface to single lane, report changes/outside/protected and require nonzero exercise. Test group-hidden second layer against explicit single-lane oracle with the same hidden high state; reject three deliberate invalid bindings (stale high, duplicate UID, zero corner). This is an interaction/locality test, not yet independent numerical oracle for arbitrary two-layer sums. Diagnostic statuses are not admission of master authority. No changes to DNA in this checkpoint or activation in the operational modifier. No automatic cross-level resampling, no support proof for nonquads, no runtime binding-cache reuse, no production performance measurement; current face index still uses native response per contributing writer. MSVC and all tests pending. Q07F must unify ALL high payload, axis and low terms in the actual transaction (axis still supplied by diagnostic witness); audit actual mutation/rollback, focused Undo, level and legacy compatibility before enabling ordinary evaluation.

Final source screening: native is_effective() and sampled_layers use the individual visible bit, not group_flag alone. The multilayer test now calls actual group_toggle_visibility on a unique temporary private group, restores flags/group ID/recording and verifies no second bound directory. Destroy single evaluator before attaching second owner and retain only its positions. No native test run yet.


## Q07F1/F2a — publication audit, strict qualification and private joint record exchange

Base af4f61e5099e; branch audit/stable01-rc2-native-preflight. Source audit: multires_sculpt_layer_commit_top_level_local uses PERF02 preallocated replacements and existing-page stores after seal; the outer success path clears dirty state and carries master generation/CCG evidence. Existing Q06 ChannelPlan exchanges only diagnostic records against private revisions. RawPosition is a fixed-state oracle, not a persistent additive term. Q07E4 still supplies Axis via a diagnostic descriptor, and dormant Low has conservative mutation guards. Do not enable live publication or alter the stable branches.

Q07F2a captures the owned, decoded low records only after bound evaluator/control acceptance, filters RawPosition out of the verified Q06 evidence, reserves High/Axis and Low together in the existing Positions ChannelPlan, tests abort before callback, then swaps both owned record arrays in one no-fail private callback. The Q06 evidence and stale probe are retained. The temporary runtime layer epoch in Q06 is not a persistent UID. This is a joint record exchange, NOT a native page/axis/DNA transaction, carry-forward or geometric rollback proof. No master stores, DNA changes, normal evaluator activation or new transaction infrastructure. New counters joint_high_axis/joint_low/joint_exchange/joint_abort. Parser verifies cardinality and zero unqualified exchanges, records bound_qualification for final lanes, and --require-bound-residuals makes refusal/mismatch/missing exercise fail (including missing historical carry). Diagnostic mode remains available for research outcomes. Existing discovery/replay evidence comparison retained.

Next Q07F2b: establish persistent Axis representation and independently bind High/Axis/Low to the SAME layer UID/corner/sample/level under actual owner/view, generation and payload bits; cannot simply fold the axis term into high or low without a bitwise arithmetic proof. Q07F3: capture prior residuals, explicitly replace/revoke only changed authorized keys, preserve untouched records, independently check all retained high bits and full seam closure on consecutive commits. Q07F4: rebuild private face index for affected keys, no borrowed cache reuse before invalidation proof. Q07F5: stage complete owned page replacements plus residual arrays, check owner/generations, exercise allocation/stale/abort injection before any publication; no fallible operation after first store, dirty clear only after success, no live publication until native proof. Q07F6: separate numerical oracle for simultaneous axis/low contributions in multiple layers. Q07F7: focused Undo captures all components together; existing UID-aware snapshots do not establish geometry parity. Q07F8: compile and run cumulative Q06–Q07F on pinned ordinary/protected fixtures, plus old-file IO and mutation matrix. Native MSVC, native execution, actual rollback, nonquad and level migration remain unverified. No production authority.

Q07F1/F2a runner follow-up: Run-RC2-Float-Trace.ps1 -NativeSeamShadow -RequireBoundResiduals -ResidualIO forwards the strict flag (not compatible with -ResidualIOOnly). rc2_bound_qualification_test.py exercises synthetic acceptance/refusal; the test does not run the native parser, carry discovery, evaluator, or C++ transaction. Run with the existing campaign Python environment. Native acceptance remains pending.


## Q07F3a — conservative residual carry reconciliation (standalone)

Extend the existing residual record contract, no new transaction system. reconcile_records takes the previous sorted Low directory, an explicitly supplied conservative residual-relevant affected key set, and exact expected/proposed edits. Affected old records must have explicit edits; unchanged records are retained bit-for-bit and revalidated against proposed High bits. No implicit overwrite, deletion, level resampling or owner rebind. Before/after resolver callbacks are required, not inferred from record bits. A rejected or throwing validation leaves the output untouched. The helper is not yet called by the native commit; it does not compute the dirty footprint, seam closure or actual High/Axis/Low numerical compensation. It remains at the prior 128-record diagnostic cap.

Local isolated tests on a copied qualification function and the C++ residual contract/helper with the standalone fixture: Python unittest 6/6 methods (negative subcases included), g++ C++17 -Wall -Wextra -Werror -pedantic 14/14 assertions. No full repository build, MSVC, actual CCG or native PowerShell execution. Tests model two consecutive record updates, untouched preservation, explicit revoke, stale High/Low, duplicate keys, wrong level, nonfinite values, and failure preserving output. Native integration, persistent Axis binding, independent multi-layer oracle, native geometric Undo, and scale validation still outstanding.


## Q07F2b — stable-key Axis admission in the detached evaluator

Axis and Low have different arithmetic: the original displacement reader adds weighted Axis Z after the native float32 layer composition; Low uses the raw writer linear response and double final accumulation. Keep both paths unchanged. New pointer-free AxisRecord carries owner UID, Corner ID, level, sample, post-High bits and exact unweighted Z bits. The bounded single-owner interior-only validation rejects stale/nonfinite/zero/edge/duplicate records. This is NOT a serialized SDNA field.

The Q07E4 bound lane now resolves the keyed Axis directory against the current detached stack at every control state, validates high bits even while hidden or weight-inactive, rebuilds sorted runtime slots and invokes the original native Axis setter. The explicit oracle retains the original slot-based axis_shadow; all bound comparisons (including second-layer low witness, group-hidden and the existing three negative cases) use the new resolver. Additional native negative probes for stale Axis high bits, invalid owner and edge sample must reject before any candidate qualifies. No new master writes or operational evaluator activation. Axis remains single-owner; simultaneous multilayer Axis arithmetic needs its own independent proof. Native compilation and execution pending. The same UID/corner/sample identity now exists for both private terms; actual persistent DNA, consecutive live commit reconciliation, cache invalidation and geometric transaction still require F2c/F3b/F4/F5.


## Q07F2b/F3b-private — joint stable Axis exchange and native candidate carry exercise

The private Positions ChannelPlan now exchanges three distinct owned arrays: scope-local High evidence, stable-key Axis, stable-key Low. RawPosition remains excluded. Both staged correction arrays must qualify before the callback. Added native counters joint_axis, axis_rejected and carry_private; the parser requires exact Axis cardinality, all three invalid Axis probes refused, and two carry preparation steps for a qualified joint exchange. The actual solver candidate now passes through reconcile_records in two private insertions, retaining the first subset and comparing every resulting record bit-for-bit before DNA-stage cloning. Resolve high against the real detached replay pages. This tests the real native candidate through the helper, but is NOT a second sculpt commit, dirty footprint proof, persistent Axis serialization or master rollback. Additional allocation/layout admission for Axis binding. Standalone Axis test added; native compilation and campaign pending.


## Q07F4a — precompute sparse PTEX/layer spans

The detached descriptor now stores one compact range per affected PTEX face/layer, generated from the existing sorted Low index. The evaluator binary-searches the range table and processes the exact same layer/reader/axis order, without scanning records to discover layer group ends at every raw sample. No dense face/sample allocation, no borrowed cache reuse or changes to Axis arithmetic. Range storage is bounded by the same 512-record diagnostic cap; empty ordinary descriptors remain empty. Existing explicit-vs-bound native parity is the acceptance gate. This is a per-descriptor index optimization, NOT incremental cross-commit index update or a measured performance gain. Native compilation and execution pending.


## Q07F5a — detached geometry exchange and reverse witness

Before the control matrix, the private replay stack now switches to the original High directory (read-only borrow, no residuals or Axis). Capture its independent full reference positions, destroy the evaluator, exercise an aborted ChannelPlan (no callback or revision change), then publish the prepared private High directory pointer, Low stage pointer/count and stable-key Axis vector together through the existing no-fail exchange callback. Reconstruct the accepted candidate and require full bitwise parity and nonzero exercise. Destroy its evaluator, reverse with a fresh private revision plan and reconstruct the original geometry; require full bitwise restoration. Scope guard restores candidate fields on every return for the following control matrix. The existing private page/stage owners retain their allocations; neither the actual master nor its revisions/dirty flags are touched. This proves a detached descriptor/geometry roundtrip only if the native witness passes. It is not ownership transfer to master, rollback after operational publication, real consecutive sculpt commits or persistent Axis SDNA. No additional dense persistent surface. Bounded temporary before positions needed for the oracle. Parser requires abort/exchange/restore counts 1/1/1, nonzero changed samples, zero mismatches for bound MATCH_PRIVATE. Native compilation and actual execution pending.

CI run 48187742416 at d122459ca1701bc33fb1c1723446fcee892bb232 completed successfully: exact checked-out C++ Axis/carry tests under ASan/UBSan, Python qualification and syntax, PowerShell parse. This is standalone CI only, not a Blender native build. Subsequent commits require their own CI and native validation.


## Q07F6a/F7a — unindexed multilayer raw oracle and focused-Undo clone witness

F6a: the two-layer overlap witness now enumerates the explicit original Low writer list and synthetic second-layer record, independently of the bound PTEX record/range index, and accumulates the raw correction at every CCG raw coordinate. Require bitwise comparison with eval_final_point, full coordinate count and actual overlapping readers. Retain the existing full stitched surface locality/protection and group visibility checks. Native raw reader enumeration, derivative response, limit and displacement primitives are shared, so this is an independent composition/index oracle, NOT independent tangent basis/seam algebra or a simultaneous multi-Axis proof. No new operational path.

F7a: bounded private clone of the actual detached High/Low layer via clone_detached (the same primitive used by focused Undo), verify UID, layout, independent allocations, exact High, hidden and Low bytes, independently copy Axis vector, exchange all three into the private descriptor and reconstruct the accepted geometry. Scope guard restores original fields before destroying the clone. This is snapshot ownership/geometry evidence only; not a native Undo/Redo operator test, persistent Axis storage, or a full master rollback. No master writes. 32 MiB diagnostic payload budget; refuse larger fixture clones. New counters and mandatory qualification checks. Native build and execution pending.


### Q07F6a/F7a screening and next native gate

The actual sculpt_undo.cc is under editors/sculpt_paint/mesh. Group deletion and merge snapshots use clone_detached; stroke position Undo uses separate persistent payload/CCG exchange paths, lower-level deferred coordinate exchange, and frame restore with Commit/refresh. These paths must not be assumed to include future Axis/Low state. Before operational admission: add owned keyed correction snapshots to persistent stroke Undo, include their bytes in memory accounting, preflight paired payload and CCG exchange, refuse unsupported cross-level/legacy fallback for nonempty correction states, and preserve rollback/redo on failed Commit. This checkpoint does not modify sculpt_undo.cc or claim actual operator Undo. Strength/visibility changes still use the existing private controls, not a Preserve Other Layers operator test.

Qualification helper now independently checks required joint cardinalities, geometry roundtrip, clone and raw multilayer counters, with negative regression tests (missing evidence, zero exercise, mismatch and invalid historical oracle). Full trace parser remains the first gate. CI 48189376124 at 9185f90dfae25b6670f9a96c514dd46ecd0d38e3 completed PASS (standalone, not native C++ build). Next run exact HEAD with Run-RC2-Float-Trace.ps1 -NativeSeamShadow -RequireBoundResiduals -ResidualIO on the original SHA-pinned campaign. Preserve all logs including failure; do not activate master or save artist files containing dormant correction staging. Persistent Axis DNA, actual multi-Axis algebra, true successive native commits, Preserve Other Layers and focused Undo/Redo remain open.


## Q07F8 preflight — native launcher and evidence retention

CI 48189599835 for 3503cb1555692483f413472e3c9f974d97243be8 passed standalone. No full Blender native build has been performed by that CI. Harden Run-RC2-Float-Trace.ps1 with -ExpectedCommit, -ExistingInstallDirectory (same exact source build only), launch.json, binary SHA checks before/after, tracked source check after execution, and separate replay stdout/stderr logs through the existing T12 native process owner. This allows rerunning the exact same binary without recompilation while retaining evidence on build/replay failure. Python catches per-fixture missing/malformed record keys and writes campaign_qualification.json distinguishing diagnostic completion, strict private qualification, missing historical exercise and independent IO result. Early preflight errors may still occur before the Python summary; launch.json and replay logs cover those once the launch directory exists. No geometry changes in this checkpoint.

Recommended exact-source Windows run: use existing VS2022 build cache matching source CMAKE_HOME_DIRECTORY, preserve local changes (no reset/clean), fetch and checkout the reviewed exact commit; launch -NativeSeamShadow -RequireBoundResiduals -ResidualIO -ExpectedCommit <full sha>. Return RC2_FLOAT directory logs, including launch.json, build.json, native/float_trace_review.json, native/campaign_qualification.json if created, residual_io_review.json and raw stdout/stderr. Do not archive the new install or build tree. Existing source and campaign paths are defaults, not verified on the user's PC. No master authority.


## Q07F8 — native Windows qualification PASS (2026-12-09)

Evidence: user-supplied RC2_FLOAT_20261209_005254_390.rar (191 archive entries). Exact native source d0c54cdcb2ed14e654d5e46ce9cc5d480af5dccc; Blender 5.2.3 LTS Windows build hash d0c54cdcb2ed. Build status installed. Binary SHA256 recorded by launch.json and native/binary_sha256.txt: 5dfab81ad608f84a1135e60d389e41dd7d4922395d7ca3335b9e7f6e425767a5. Executable itself is not in the archive; reported hashes agree. launch status private_qualified, exit 0. campaign_qualification.json strict true, authority 0, MATCH_PRIVATE, residual_io PASS. Ordinary and protected discovery processes and protected carry replay exit 0. Final raw STABLE01_RC2_CORRECTION_REGISTRY records independently parsed from ordinary/stdout.log and protected/carry_replay/stdout.log exactly equal the final JSON rows. Discovery protected rows also MATCH_PRIVATE; not counted again in totals below.

| Final evidence (observations, not unique keys) | Ordinary | Protected | Total |
|---|---:|---:|---:|
| CURRENT lanes | 3 | 3 | 6 |
| HISTORICAL lanes | 0 | 2 | 2 |
| High records | 71 | 97 | 168 |
| Axis records | 50 | 45 | 95 |
| Low writer records | 26 | 20 | 46 |
| Bound comparison states | 27 | 29 | 56 |
| Invalid Axis cases refused | 9 | 15 | 24 |
| Private carry insertions | 6 | 10 | 16 |
| Private joint record exchanges / aborts | 3/3 | 5/5 | 8/8 |
| Detached geometry abort/exchange/reverse | 3/3/3 | 5/5/5 | 8/8/8 |
| Geometry changed observations | 420 | 378 | 798 |
| Unindexed multilayer raw sample comparisons | 280908 | 280908 | 561816 |
| Overlapping raw reader observations | 8 | 8 | 16 |
| Clone pages checked | 24 | 40 | 64 |
| Clone geometry states | 3 | 5 | 8 |
| Multi-layer invalid Low cases refused | 9 | 9 | 18 |

All bound, geometry, raw multilayer oracle and clone mismatch counters zero; tangent-low mismatch/outside/protected zero; tangent control outside/protected/inactive/nonfinite/restore zero; bound multi outside/protected/hidden mismatch zero. 156 tangent control changed observations. master_stores=0 and authority=0 in every final lane. Each CURRENT raw oracle enumerated 93636 coordinates; shared native tangent response primitive, independent index/accumulation only. Protected discovery found UNIQUE_PAIR; historical carry replay two residual boundary samples -> zero on each of two subsequent lanes. Ordinary NO_RESIDUAL.

Residual IO: prepare/seed/reopen/undo 4/4 PASS exit 0, six read and six write records, one dormant L4 Low seed with bitwise identity, background no-stack scope exercised. CI 48190364314 at the exact compiled source: completed/success at review. Archive is not uploaded to repository, only evidence summary.

**Admission decision:** close Q07F8 private fixture qualification, not operational authority. Native proof covers small exact-level quad fixtures, single Axis owner, two-layer Low overlap, detached geometry exchanges and clone, dormant Low serialization. No certification of Axis SDNA, real consecutive master commits, corrected-layer stroke Undo/Redo, Preserve Other Layers, cross-level/nonquad, 300M performance, or older Blender file behavior. Next block should extend persistent Axis lifecycle and fail-closed mutation handling, then integrate a bounded real staged transaction and paired stroke Undo with independent native validation. Keep stable branches untouched, ordinary evaluator activation disabled until qualified. Do not equate repeated observations with unique affected vertices or infer performance from diagnostic runs.


## Q08A1 — dormant typed Axis lifecycle

Introduce a separate 24-byte MultiresLayerAxisStage DNA record (corner ID, sample, High xyz, unweighted Axis Z), owned pointer/count in MultiresSculptLayer. Legacy null/zero remains empty; invalid loaded descriptors retain null/-1 sentinel. Typed blend read/write (including memfile), measured deep clone, free, detached allocation and structural admission. Axis interior-only, sorted unique keys, finite exact float values, positive owner UID, exact layer lattice, bounded 128 entries. Low layout unchanged. The existing recording/compatibility, compaction, initialization/remap, merge and duplicate UID guards now check either staged correction domain. No evaluator consumption of persisted Axis, no ordinary attachment, no master publication. This is storage infrastructure, NOT native persistence evidence. The void initializer and other bypass mutation paths still require caller-level audit. Next add combined native seed/IO evidence and audit actual position-Undo/commit entry points before any publication.


## Q08A2 — paired dormant Axis/Low persistence campaign

Extend the existing disposable native IO seed only: attach both validated Low and Axis arrays together, Axis sample side+1 (interior), exact unweighted Z -2^-24, separate four structural negative cases (edge, zero, nonfinite high, duplicate). Separate typed read/write trace for Axis; existing Low traces unchanged. Runner requires empty preparation, unique seed, two copied owners, reopen, source destruction, memfile Undo/Redo with exact Axis bits and owner identity across all phases. The existing marker restriction remains mandatory. Seven standalone Python gate tests added; workflow now includes changed DNA, modifier and layer ownership files. No native test has yet run; neither channel is activated in the regular evaluator. Existing Q07F8 archive predates Axis IO and is not expected to satisfy this new gate.


## Q08B0 / Q08D0 — fail-closed boundaries before operational integration

Direct multires_flush_sculpt_updates_impl had a path to base/legacy reshape without can_record()/compatible() admission. Resolve the actual session modifier before synchronization; refuse dirty coordinate publication if ANY layer has dormant Axis or Low state (including invalid descriptors). Retain CCG/dirty flags, do not invalidate weight cache or publish Mask/Visibility in a mixed coordinate flush; pure independent attribute flushes retain old behavior. This is intentionally conservative for dormant-only fixtures, not a feature for artists. In restore_list, refuse actual Position restore (position storage, nodes, base delta or frame) on an object with dormant corrections, before persistent or deferred/fallback CCG exchange. Scope conservative across all Multires modifiers on that object. Metadata-only and memfile paths unchanged; full Undo decode bookkeeping and caller behavior still need native audit. Guards do NOT establish comprehensive mutation coverage or real corrected stroke undo. Axis persistence seed stays background/marker-only and regular evaluation remains unchanged. Next steps: native A2 IO, explicit writer/caller census including initialize_layer_grids status, prepare full staged operational master exchange and paired undo snapshots. No new live authority.


## Q08B1a — typed correction binding and sparse page-pointer exchange

The explicit detached full reference now resolves actual DNA Axis records directly against current corner IDs, native/base and layer pages, level and exact High bits, with at most one Axis owner (including inactive records). No ordinary evaluation admission and no mixing explicit Axis/raw/Low shadow inputs with typed Axis. Existing Low binding/identity check remains mandatory. Q08B1a adds a native detached witness: preserve the directory address, swap ONLY existing candidate page pointers, Axis DNA pointer/count and Low DNA pointer/count under one ChannelPlan, compare full reconstructed geometry, refuse stale High and implicit evaluation, reverse and compare full before surface. No new High pages are allocated by the exchange; existing private replay pages and original master pages retain their respective ownership. Restore the original private replay candidate on every exit. Native witness is NOT a live master commit; real ownership transfer, master invalidation and operational evaluator remain blocked by Q08B0. Native build pending; counters require follow-up parser gates.


### Q08B1b — qualification gate

Require the typed witness in every CURRENT and HISTORICAL admitted lane, including exact positive page count equal to replay_pages, abort/forward/reverse 1/1/1, two explicit refusals, zero mismatch. Both full native parser and standalone qualification helper enforce it; negative tests reject missing or inconsistent evidence. Older Q07F8 reports remain evidence for their exact source, not for Q08. Native Windows compilation and the paired Axis/Low IO campaign are still required. No operational master store or new authority.


## Q08C1 — paired correction reconciliation
Refactor the existing Low record reconciliation into a common typed algorithm and add Axis-specific identity/bitwise validation, without merging arithmetic semantics. Pair both domains through one preparation function: conservative affected keys shared by both, explicit replace/revoke/retain for affected old records, independent before/after High resolver, no output changes if either domain refuses. Test consecutive record transitions, stale Axis, changed retained High, invalid Axis, failed Low after valid Axis, explicit removal and alias-safe output. This is a standalone preparation contract, not actual consecutive sculpt strokes. No master authority.


## Q08B2/D1a — reusable sparse ownership exchange
Introduce a typed RAII alternate-page owner independent of native evaluator and DNA. Adopts unique allocations only after bookkeeping allocation succeeds; implicit null page supported; duplicate slot/alias and stale pointer preflight; no allocation or free inside the pointer exchange. On forward publication the alternate owner retains the previous installed pages, on reverse it retains the newer pages, and its destructor frees only its current alternate set. This is the intended primitive for sparse paired undo under a fresh ChannelPlan. Standalone sanitizer test exercises abort, real ownership transfer, stale slot refusal, Undo/Redo and exact release counts. Native owner must still validate identities/content/reader lifetime, pair correction counts with pointers, and serialize under the real master boundary; the class is not yet a live master or editor Undo integration. No ordinary evaluator change.


## Q08B2/D1b — native sparse alternate-owner witness
Use the new RAII exchange inside the already admitted typed private replay. Allocate independently owned before/after pages only for the affected page set; clean pages borrowed read-only. Separate owned Axis and Low arrays, with counts swapped in the same no-fail ChannelPlan callback. Reconstruct and bit-compare forward, reverse and redo; destroy alternate allocations and installed private pages separately on exit. This is native private geometric Undo/Redo ownership evidence, not the editor Undo stack or live master transfer. Temporary diagnostics allocate two affected-page sets under a 32 MiB logical admission budget (including correction arrays at plan seal), not a permanent dense snapshot. New owned_pages/states/mismatch counters require runner gating. Real master reader retirement, revision invalidation, cross-level admission and actual StepData ownership remain open.


### Q08B2/D1c — strict ownership witness gate
Require three reconstructed owned states per admitted lane (forward, reverse, redo), exact matching owned/typed/replay page counts, and zero geometry mismatch. Missing evidence cannot qualify; both full parser and summary helper enforce the same counters. New negative tests cover incorrect cardinality, state count, mismatch and absent counter. No actual editor Undo or live publication yet.


## Q08B3a — conservative actual legacy-reader/writer boundaries
Reader audit: MultiresDisplacementData retains borrowed base/mask directories and sampled layer descriptors; Axis shadow stores copied correction records and strength, Low index binds directory identity. Hot weight cache uses layer/directory identity plus fingerprint, and native direct delta reads only High. The existing shape-key binding predicate validates layout/membership, not corrected composition. The optional master generation tokens and native lifetime/batch observations are NOT reader lifetime pins or comprehensive leases. PBVH retirement does not destroy the MeshRuntime-owned CCG. Therefore: use a shared descriptor-only stack predicate (including invalid Axis/Low states), refuse the actual legacy weight/visibility delta path and shape-key binding reuse for any corrected stack, and refuse delete-higher before flush/retirement even when CCG is clean. Ordinary legacy stacks retain their routes. Keep all existing native correction publication guards. No claim that all refresh/depsgraph/reshape paths are covered. Existing regular evaluator still does not evaluate dormant staging; corrected production admission remains disabled. CI 48200683088 at 06e951604d5b0c5efbf8f393a736b52215607139 PASS standalone. Native cumulative build still required.


## Q08B3b — release raw slot bindings between view lifetimes
SparseOwnedExchange now supports explicit stable keys and release_binding/rebind. A sealed alternate owner can retain old/new owned allocations without retaining a raw slot address. Rebind resolves every key from the independently admitted current native owner; missing, duplicate/aliased or changed installed allocation refuses the entire binding and leaves it unbound. The current native private ownership witness uses Corner IDs for High and fresh typed Axis/Low slots after each full reconstructed evaluator is destroyed. Standalone test relocates the descriptor slots, refuses a partial/aliased rebind, then performs exact Undo/Redo under fresh ChannelPlan. Pointer identity does NOT prove native lifetime or contents: actual StepData must re-resolve original modifier, UID, topology, layer frame, exact bytes and reader quiescence. Neither native publication nor actual editor Undo is enabled. No permanent dense copy.


## Q08 native cumulative preflight (2026-12-09)
CI 48201324100 at 558618fd890f6671419e146d5db743c10a78fff2 PASS standalone. Re-read native typed and owned witness, Axis/Low clone, staged IO gate and Windows launcher. The owned witness now reserves its new directory, both sparse page sets and correction arrays before allocation; the budget is local scratch, not the total process peak. Extend standalone ownership test with Grid=float[3] and array deleter, matching the native pointer shape, including rebind and reverse. Native MSVC build remains the next acceptance gate. Run pinned exact HEAD using Run-RC2-Float-Trace.ps1 -NativeSeamShadow -RequireBoundResiduals -ResidualIO -ExpectedCommit <full sha>. Required witnesses: paired dormant IO PASS, strict CURRENT/HISTORICAL lanes, typed abort/forward/reverse 1/1/1, two refusals, owned states=3, matching page counts and zero mismatches; no new master authority. No claim of actual editor Undo, actual corrected consecutive strokes or production reader pinning. Stable branches untouched.


## Q08 — strict native Windows qualification PASS (2026-12-09)

Evidence: user-supplied RC2_FLOAT_20261209_100409_543.rar, 191 entries. Archive read locally via libarchive. Exact source 1b85db489eb36739c0dac0f1a3d619a37174f34d; Blender 5.2.3 LTS Windows build hash 1b85db489eb3; build status installed. Binary SHA256 reported by launch and native hash file: 943ead1fbbd9032a45b07268554df54b841d4bcdda17fd9986d70c510441139f. Executable itself not independently hashed from archive. Launch private_qualified, exit 0, strict true, authority 0, residual_io PASS. Ordinary and protected discovery and carry replay exit 0. Independently parsed final native correction registry rows exactly equal flattened float_trace_review.json for ordinary and protected/carry_replay. Protected discovery rows also match privately; do not count them again in totals.

| Final native evidence (observations) | Ordinary | Protected | Total |
|---|---:|---:|---:|
| CURRENT lanes | 3 | 3 | 6 |
| HISTORICAL lanes | 0 | 2 | 2 |
| Typed page exchanges (page observations) | 24 | 32 | 56 |
| Typed abort / forward / reverse | 3/3/3 | 5/5/5 | 8/8/8 |
| Typed negative cases refused | 6 | 10 | 16 |
| Owned sparse pages | 24 | 32 | 56 |
| Owned forward/reverse/redo states | 9 | 15 | 24 |
| Typed / owned geometry mismatch | 0/0 | 0/0 | 0/0 |
| Unindexed multilayer raw comparisons | 280908 | 280908 | 561816 |

Q07 counters retained: High 168, Axis 95, Low writers 46, bound states 56, private carry insertions 16, geometry changed observations 798, clone page observations 64, overlapping raw readers 16. All bound, geometry, multi-oracle, clone, typed and owned mismatch counters zero; tangent-low outside/protected and tangent controls outside/protected/inactive/nonfinite/restore zero. All final lanes master_stores=0 and authority=0 for the experimental correction registry, not for the ordinary legacy commit. Native paired IO prepare/seed/reopen/undo 4/4 PASS, both Axis and Low each six READ and six WRITE records. Axis UID 1, level 4, corner 1, sample 10, High bits all zero, Axis Z b3800000, invariant across copy/save/reopen/source destruction/memfile. Four malformed Axis seed cases rejected, plus original four Low cases. CI 48264972237 at exact compiled source: completed/success at review. Archive not uploaded; evidence summary only.

**Admission decision:** close Q08 detached qualification. Begin Q09 bounded operational integration; do not activate by default. Need actual original master owner/reader exclusion, persistent corrected evaluator for explicitly admitted configuration, actual page ownership transfer and master invalidation, second real stroke on nonempty correction state, editor StepData Undo/Redo and refusal/rollback semantics. Reuse existing recovery/quarantine, T12.2 registry and PERF02 staging. Native private evidence covers small exact-level quad fixtures with single Axis owner and bounded correction count, not live master writes, actual stroke undo or performance at scale. Do not equate memfile metadata IO with actual corrected geometry evaluation after reopening. Do not infer native reader pinning or full legacy mutation coverage. Stable branches untouched.


## Q09A1 — shared persistent correction binder
Move Q08 typed Axis and indexed Low admission into displacement_bind_staged_corrections, before numeric evaluator initialization, using the native mesh corner-to-face mapping and identical arithmetic. The private full reference now uses the same explicit binder (legacy explicit Axis allowed only in that reference). No implicit activation. Bound Low/raw shadow routes refuse full CCG high-only batching, which bypasses eval_final_point; detach clears correction arrays and borrowed directory references before rebinding. Mesh/Render, regional batch, cross-level and ordinary corrected stroke mutation still outside admission. Next connect exact-level marker-only modifier CCG evaluation and original-owner offline pilot; do not enable general writes.


## Q09A2/B1/C1 — first bounded original-owner / modifier integration
Add marker-only background Q09 seed at native file-load boundary: materialize one previously implicit original layer page, install actual High/Axis/Low together with SparseOwnedExchange and preflight; no old allocation freed. Axis and Low at distinct interior samples with nonvacuous synthetic binary values. No reader exclusion is inferred for live Sculpt; this is deliberately not a stroke solver commit. Actual multires_as_ccg explicitly binds persistent records at exact level; compare every real CCG coordinate against independent prior explicit Axis/Low shadows, plus Axis-only and High-only references for each individual effect, require no outside changes. Refuse non-CCG/deform evaluation in pilot, no topology-cache retention on corrected CCG, no legacy in-place refresh for correction stacks. Existing Q08 guards retain dirty geometry on attempted stroke. Ordinary legacy/default evaluation unchanged. Native pilot runner still to wire; source not compiled. Q09 real sculpt commit/Undo remain blocked pending actual live owner synchronization and reader lifetime coverage.


### Q09A-C cumulative native pilot gate
Use explicit scalar marker across full/region CCG and disable limit-sample caching for corrections; clear marker/index on detach. Actual modifier CCG witness uses the same scalar route for its separate High-only/Axis-only/Axis+Low references, even with full batch requested. Q09 load seed is never invoked by memfile Undo. Extend residual IO runner after original Q08 phases: prepare fresh implicit layer on disposable copy, original owner file-load publication, actual Sculpt modifier CCG evaluation and save, reopen without reseeding and evaluate again. Require exactly one original page+Axis+Low transaction, exact record bits, nonvacuous individual Axis and Low effects at distinct interior sites, full geometry parity against explicit reference, equal geometry fingerprint across reconstruction. The new pilot is independent of the existing Q07/Q08 eight-lane evidence, and residual_io PASS now requires both. Still not a live stroke commit, actual PBVH update/reader retirement or real stroke Undo. No default activation. Windows native build/test pending.


### Q09 pilot final preflight
Use a distinct RC2_Q09_CORRECTED_FIXTURE modifier name, not Q08 dormant IO marker. Saved pilot files refuse ordinary High-only modifier evaluation without explicit background opt-in (older binaries cannot guarantee this guard; do not use pilot files for production). No seed on memfile. Add eight standalone runner tests including missing original master store, reseeding, missing real CCG, no Low effect, changed fingerprint, missing Axis, corrupt High; compile native Python script in CI. CI 48273242416 at a497ead1d323298131d46b4d2ee07b4dcf5f617b passed existing standalone checks. Latest native compilation remains outstanding. This completes the bounded first original-owner file-load and evaluated CCG pilot implementation, not general Q09 operational admission. Actual corrected stroke commits, master epoch/reader retirement with active views, PBVH update and editor Undo remain unimplemented.


### Q09 cumulative audit / preflight hardening
CI 48273643560 at b2dee0b49a87b45c9bac2ddc2a8fb60d88f03925 PASS standalone. Harden the shared binder: verify native callback/user-data identity, exact mesh/modifier/Subdiv scope, uninitialized data, no existing Axis or scalar binding, no texture or borrowed native-shadow source before accessing persisted witnesses. Invalidate sparse payload index as well as weight cache before original load-time publication. Refuse retained topology cache on corrected pilot; free an unconsumed refused descriptor and clear its runtime slot. Require explicit evidence after actual SculptSession binding (matching view, level/sample count, scalar path), not merely reference geometry constructed inside modifier. Test missing session binding and wrong published level. No native build yet, and no active-stroke master transfer or PBVH retirement certification. Pilot remains isolated.


## Q09D0 — native solver candidate ownership handoff (2026-12-09)
Q09 A-C exact revision cea3da40a545dc455bf59892cc2b15cd60efb003 standalone CI 48274645400 PASS; native Windows archive not yet available. Do not interrupt a build already pinned to that revision. The PERF02 native correction registry verified a private candidate but released its High allocations inside the verification callback. Q09D0 moves actual already-owned sparse High pages into a RAII vector keyed by stable Corner ID before private descriptor teardown (no additional geometry page copies). After registry verification and joint record exchange, re-resolve the keys and actual High bits, reconstruct typed Axis/Low from owned records, create a fresh detached stack, compare every position to the accepted oracle, and require handoff_pages=replay_pages, positive bounded handoff_samples and zero mismatch. No RawPosition records become native terms. Current and historical lanes both exercise handoff; legacy provisional UID still only private. The owner is local to registry preparation, not a live publication token; it is destroyed before legacy PERF02 publication. Still need pick final accepted CURRENT/HISTORICAL candidate, carry it to actual outer commit, admit real reader retirement/rollback and reconcile prior corrections on second actual stroke. Do not enable live publication. Existing exact Q09 A-C native build remains useful and does not include Q09D0 counters. New cumulative head needs separate native validation later. Stable branches untouched.


## Q09D1/D2 — exact lane selection and boundary observation (2026-12-09)
Q09D0 standalone CI 48276460131 PASS, no native Windows archive. Q09D1 selects a single owned candidate only after full CCG target and protected-position bitwise checks; CURRENT first, otherwise independently exact HISTORICAL. Move pages and typed records without High copies. Q09D2 holds the candidate outside review until the sealed ordinary PERF02 boundary, checks actual owner/view, layout, channel revisions, master observations, recipe, Corner ID mapping and destination addresses, logs OBSERVED_PRIVATE or STALE_PRIVATE, then destroys it before any ordinary store. This is diagnostic only, not a full repeat of coarse snapshot checks or proof of live reader retirement. Provisional UID is not assigned to live layer. No experimental master publication or Undo binding. D3 reconciliation, full publication guard, reader retirement, native test campaign and dedicated qualification of new telemetry remain required.


## Q09D3a — persisted prior snapshot before legacy write guard (2026-12-09)
Q09D1/D2 standalone CI 48277746970 PASS. Actual second-stroke entry is blocked by Q08B0 before footprint sync, so removing that guard is unsafe. Add opt-in BLENDER_MULTIRES_LAYER_PRIOR_CARRY_RC2=1 read-only diagnostic at the guard. Decode DNA Axis/Low into existing typed storage records and resolve every expected High against actual bound Corner IDs, level and allocation. Use existing paired reconcile_corrections with no edits against the same before/after witness; require record equality. Check duplicate IDs, single Axis owner, 512 Low aggregate and bounded scope. Log VERIFIED_BASELINE or REFUSED_BASELINE; always retain pending dirty geometry and preserve legacy refusal. Extend paired standalone tests with no-edit prior snapshot, stale prior and shared-key dual-domain edit admission. This only certifies the prior record baseline, not second-stroke closure, candidate solve, master publication or reader lifetime. D3b must obtain an actual proposed High and complete dependency footprint, solve affected corrections, supply explicit edits, and validate independent whole-surface parity. Native build and runner qualification still required.
