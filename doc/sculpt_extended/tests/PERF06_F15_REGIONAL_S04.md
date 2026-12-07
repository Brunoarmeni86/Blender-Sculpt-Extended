# PERF06 F15 — regional S04 and native derivative correction candidates

Base b0be73eb8ab43681cfba5ae58e2b10a39c644263, CI 47838553120 PASS.
Both new controls default OFF. Do not equate this with native certification.

Reuse the existing S04 tile scratch, coordinate mapping, prepared batch kernel,
and existing regional post-stitch/normals. Optional region creates compact
ordered disjoint sample spans; adjacent faces merge, gaps are untouched by the
evaluation kernel. Existing seam/normal closure may legitimately touch neighbors.
Validate all selected face/grid and PTEX mapping and allocate explicit scratch
before worker stores. Scratch allocation refusal falls back before sample
publication; no worker-level failure retry. OpenSubdiv internal allocations,
thread scheduling, full process/VRAM usage are not bounded by the nominal cap.
Full S04 retains its native derivative policy and full layout scan.
The existing whole-face regional route remains the default.

Native derivative repair is independently selectable: the existing batch helper
calls scalar eval_limit_point_and_derivatives on zero/equal batch tangents, as
the full S04 path does. It is not proof that all batch/scalar values are bit exact.
Prior local policy remains available. No change to persistent storage, layer
membership, evaluator ownership or canonical live publication.

Use existing pilot with identical L4/grid17 three-layer Draw, candidate-ab,
keep-ccg, reconstruction, layer-grid-audit, lifecycle and canonical replay
as applicable. Isolate --regional-native-derivatives-perf06 from
--regional-tiled-perf06, then combine only after exact parity. The pilot requires
source HEAD == binary SHA, records controls and enables Shape Key trace in
CHECK. The host now requires actual [PERF06_REGIONAL_EVAL] route and matching
native_derivatives flag for all observed batch calls in every CHECK lane;
fallback or missing route evidence fails acceptance. The repair counter
records invocations of the existing scalar repair helper (not exact parity);
zero repairs means the degenerate branch was not exercised.
Degenerate topology (Suzanne nose or equivalent), irregular faces, gaps,
single very large face, Mask/Hide, cross-level/legacy and untouched sample
oracles still need native fixtures. L4 pilot is not a high-resolution benchmark.
No performance or native compile claim; source contract plus actual arithmetic
helper coverage are in existing CI. Next freeze and compile only after CI.
