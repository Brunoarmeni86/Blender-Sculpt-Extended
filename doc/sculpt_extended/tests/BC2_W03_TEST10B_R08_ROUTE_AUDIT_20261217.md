# TEST10-B — R08 route audit

Source pin: `28ef5e143feaba111a67edddfe31a4f4127f59a8`.

## Verified source findings

- `bc2_w03_commit_matrix.py` sets `BLENDER_LAYER_RESP_TRACE=1` before launch and explicitly sets both R08 flags. `multires_layer_commit_trace_enabled()` reads that same variable. Missing requested logging is not an explanation at source level.
- `multires.cc:18280–18320`: AUDIT04 passes false for independent layer coverage to `layer_local_route`. Ordinary layer publication uses the global staged solver; legacy control is diagnostic only (`authority=0`). The explicit control is `BLENDER_MULTIRES_LAYER_LEGACY_CONTROL_AUDIT04=1`; do not enable it in production or qualification runs.
- `multires.cc:18360–18366`: Full route bypasses the local kernel. Around line 18500 the route trace reports GLOBAL, reason and local result.
- `multires.cc:2850–2880`: local exclusions include disabled, full positions, topology change, dirty hidden/masks, level mismatch, no levels, no dirty grids, more than half dirty grids.
- `multires.cc:3057`: R08A requires frame cache AND fast tangent solve. Cache identity includes Mesh, modifier, fingerprint, level, side, area, grid count and capacity.
- `multires.cc:3586–3622`: R08B requires no live displacement, at least eight grids and at least 65536 full grid samples when enabled; legacy threshold is area >=64. Trace records actual parallel decision and grain.
- R01 multi-cache enable and budget are process-static; exact enable value is 1. Explicit budget 0–8192 MiB; invalid input disables budget.

## Disposition

R08A/B remain unqualified for ordinary production route. Prior timing screens cannot establish activation. Confirm actual route in archived logs; source presence and binary strings do not prove execution. Do not weaken AUDIT04. Audit global staged solver for reusable frame construction and independent solve jobs, preserving master ownership, coverage, rollback and exact publication. No C++ changes or native execution in this audit.
