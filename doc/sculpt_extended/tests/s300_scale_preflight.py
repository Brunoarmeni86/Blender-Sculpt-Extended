"""Uniform Multires S300 preflight: integer capacity model, NOT native allocation."""
import argparse
import json
import re
from pathlib import Path

MIB = 1024 ** 2
GIB = 1024 ** 3
STAGES = ((25, 39, 7), (50, 27, 8), (100, 39, 8), (150, 24, 9), (300, 34, 9))


def model(target, quad_side, level):
    # Explicit cage faces, not a promise about a particular Blender operator.
    grids = 4 * quad_side ** 2
    side = (1 << (level - 1)) + 1
    samples = grids * side ** 2
    quads = grids * (side - 1) ** 2
    return dict(target_millions=target, cage_quad_side=quad_side, level=level,
                grids=grids, grid_side=side, samples=samples, quads=quads,
                signed_sample_index_fits=samples <= 2**31 - 1,
                ccg_position_bytes=12*samples, ccg_normal_bytes=12*samples,
                ccg_mask_bytes=4*samples, ccg_three_arrays_bytes=28*samples,
                one_extra_positions_copy_bytes=12*samples,
                nominal_smooth_pos_normal_vbo_bytes=20*samples,
                nominal_flat_pos_normal_vbo_bytes=20*4*quads,
                nominal_unshared_uint32_triangle_indices_bytes=24*quads,
                brush_0_1_percent_samples=samples//1000,
                diagnostic_only=True, production_authority=False)


def read_draw(path):
    events = []
    for line in Path(path).read_text(encoding="utf-8", errors="replace").splitlines():
        if "[MULTIRES_DRAW_CHUNK_S300]" not in line:
            continue
        r = {k:int(v) for k,v in re.findall(r"(\w+)=([0-9]+)", line)}
        required = ("enabled", "batches", "payload_bytes", "peak_batch_payload_bytes",
                    "nominal_budget_bytes", "oversized_nodes")
        if not all(k in r for k in required):
            raise ValueError("Incomplete chunk marker")
        if not (r["enabled"] in (0,1) and r["batches"] > 0 and
                0 < r["peak_batch_payload_bytes"] <= r["payload_bytes"]):
            raise ValueError("Invalid chunk marker")
        r["observed_budget_exceeded"] = r["peak_batch_payload_bytes"] > r["nominal_budget_bytes"]
        events.append(r)
    return dict(result="OBSERVED_REVIEW_REQUIRED" if events else "NOT_EXERCISED",
                events=len(events), enabled_events=sum(r["enabled"] for r in events),
                max_payload_per_batch=max((r["peak_batch_payload_bytes"] for r in events),default=0),
                total_payload=sum(r["payload_bytes"] for r in events),
                oversized_nodes=sum(r["oversized_nodes"] for r in events),
                budget_exceeded_events=sum(r["observed_budget_exceeded"] for r in events),
                rows=events, diagnostic_only=True, production_authority=False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--draw-log", type=Path)
    args = parser.parse_args()
    result = dict(stages=[model(*v) for v in STAGES],
                  note="Logical payload estimates only; no allocation, no FPS, no full VRAM/RAM budget.",
                  production_authority=False)
    if args.draw_log:
        result["draw"] = read_draw(args.draw_log)
    print(json.dumps(result, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
