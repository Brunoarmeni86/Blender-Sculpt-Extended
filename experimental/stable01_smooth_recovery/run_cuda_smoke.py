"""Run the pinned A3 Warp kernel on CUDA only; no Blender or XPBD fallback."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import time

import numpy as np
import warp as wp

sys.path.insert(0, str(Path(__file__).resolve().parent / "historical"))
import prototype_warp_smooth as historical


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def make_fixture(side=32):
    initial = np.zeros((side * side, 3), dtype=np.float32)
    offsets, neighbors, active = [0], [], []
    for y in range(side):
        for x in range(side):
            vertex = y * side + x
            initial[vertex] = (x, y, 0)
            for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1)):
                xx, yy = x + dx, y + dy
                if 0 <= xx < side and 0 <= yy < side:
                    neighbors.append(yy * side + xx)
            offsets.append(len(neighbors))
            if abs(x - side // 2) <= 3 and abs(y - side // 2) <= 3:
                active.append(vertex)
    center = (side // 2) * side + side // 2
    initial[center, 2] = 1.0
    return initial, np.array(offsets, np.int32), np.array(neighbors, np.int32), np.array(active, np.int32), center


def run(plan_exe, policy, device):
    initial, offsets, neighbors, active, center = make_fixture()
    # The historical native adapter scaled its input factors by 1.75.
    weights = np.full(len(active), min(1.0, 0.5 * 1.75), np.float32)
    normals = np.tile(np.array([[0, 0, 1]], dtype=np.float32), (len(active), 1))
    # Both policies consume the actual pinned C++ plan, not a second formula.
    # This fixture has a unit nominal reference edge and radius ratio 50.
    mode, requested, passes = map(int, subprocess.check_output(
        [str(plan_exe), policy, "50", str(len(active))], text=True).split())
    require((mode, requested, passes) == ((0, 24, 24) if policy == "classic" else (4, 10, 10)),
            "Unexpected historical dispatch")
    positions = wp.array(initial, dtype=wp.vec3, device=device)
    d_offsets = wp.array(offsets, dtype=wp.int32, device=device)
    d_neighbors = wp.array(neighbors, dtype=wp.int32, device=device)
    d_active = wp.array(active, dtype=wp.int32, device=device)
    d_weights = wp.array(weights, dtype=wp.float32, device=device)
    d_normals = wp.array(normals, dtype=wp.vec3, device=device)
    output = wp.zeros(len(active), dtype=wp.vec3, device=device)
    wp.synchronize()
    start = time.perf_counter()
    for _ in range(passes):
        wp.launch(historical.sculpt_smooth_laplacian, dim=len(active),
                  inputs=[positions, d_offsets, d_neighbors, d_active, d_weights, d_normals,
                          mode, 1.0, 1.0], outputs=[output], device=device)
        wp.launch(historical.sculpt_smooth_scatter, dim=len(active),
                  inputs=[d_active, output, positions], device=device)
    wp.synchronize()
    elapsed = (time.perf_counter() - start) * 1000
    actual = positions.numpy()
    outside = np.ones(len(initial), dtype=bool)
    outside[active] = False
    require(np.isfinite(actual).all(), "Nonfinite output")
    require(actual[outside].tobytes() == initial[outside].tobytes(), "Read-only collar changed")
    require(0 <= actual[center, 2] < 0.5, "Peak did not relax")
    return dict(policy=policy, mode=mode, requested=requested, executed=passes,
                active=len(active), vertices=len(initial), collar_exact=True,
                peak_z=float(actual[center, 2]), output_sha256=hashlib.sha256(actual.tobytes()).hexdigest(),
                elapsed_ms=elapsed)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--plan-exe", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    require(args.plan_exe.is_file(), "Missing compiled historical plan")
    require(wp.__version__ == "1.19.0", "Use the historical pinned Warp 1.19.0")
    wp.config.cuda_output = "ptx"
    wp.config.ptx_target_arch = 75
    wp.init()
    wp.set_module_options({"fast_math": True}, module=historical.__name__)
    device = wp.get_device("cuda:0")
    require(device.is_cuda, "CUDA required")
    results = []
    for policy in ("classic", "original"):
        a = run(args.plan_exe.resolve(), policy, device)
        b = run(args.plan_exe.resolve(), policy, device)
        require(a["output_sha256"] == b["output_sha256"], "Repeat differs: " + policy)
        a["repeat_exact"] = True
        a["second_elapsed_ms"] = b["elapsed_ms"]
        results.append(a)
    require(results[0]["output_sha256"] != results[1]["output_sha256"], "Classic and A3 collapsed")
    args.out.write_text(json.dumps(dict(result="CUDA_KERNEL_SMOKE_OK", warp=wp.__version__,
                                         device=str(device), results=results,
                                         blender_runtime=False, production_authority=False), indent=2),
                        encoding="utf-8")
    print("STABLE01_SMOOTH_CUDA_KERNEL_SMOKE_OK")


if __name__ == "__main__":
    main()
