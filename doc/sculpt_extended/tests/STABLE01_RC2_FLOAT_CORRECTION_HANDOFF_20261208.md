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
