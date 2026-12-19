"""RESTORE02-A pilot: run separately for each policy in frozen BUILD08.
Background context admission is tested, not assumed. No original file writes.
"""
import bpy
import os
import sys
import json
import time
import traceback
import hashlib
import random
import statistics
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from abs01_regression_capture import capture

out = Path(os.environ["BSE_TEST_REPORT"]).resolve()
out.mkdir(parents=True, exist_ok=True)
report = {"status": "FAIL", "checkpoints": [], "profile": os.environ["BSE_ABS_PROFILE"]}
def require(result):
    if result != {"FINISHED"}:
        raise RuntimeError(str(result))
try:
    fixture = Path(os.environ["BSE_INPUT_BLEND"]).resolve(strict=True)
    report["input_sha256"] = hashlib.sha256(fixture.read_bytes()).hexdigest()
    report["policy"] = os.environ.get("BLENDER_SCULPT_STRENGTH_RECONSTRUCT_PERF04", "DEFAULT")
    target = int(os.environ.get("BSE_TARGET_LEVEL", "2"))
    limit = int(os.environ.get("BSE_RESTORE_EDITS", "100"))
    if target not in range(2, 6) or limit != 100 or report["policy"] != "DEFAULT":
        raise ValueError("unsupported pilot extent")
    require(bpy.ops.wm.open_mainfile(filepath=str(fixture), load_ui=False))
    if Path(bpy.data.filepath).resolve() != fixture:
        raise RuntimeError("fixture mismatch")
    if bpy.context.object and bpy.context.object.mode != "OBJECT":
        require(bpy.ops.object.mode_set(mode="OBJECT"))
    obj = bpy.context.view_layer.objects["Cube"]
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    mods = [m for m in obj.modifiers if m.type == "MULTIRES"]
    if len(mods) != 1:
        raise RuntimeError("one Multires required")
    m = mods[0]
    if m.total_levels > target:
        raise RuntimeError("target below fixture level")
    while m.total_levels < target:
        old = m.total_levels
        require(bpy.ops.object.multires_subdivide(modifier=m.name))
        if m.total_levels != old + 1:
            raise RuntimeError("subdivision refused")
    m.levels = m.sculpt_levels = target
    bpy.context.view_layer.update()
    require(bpy.ops.object.mode_set(mode="SCULPT"))
    bpy.context.view_layer.update()
    idx = m.active_sculpt_layer_index
    if not 0 <= idx < len(m.sculpt_layers):
        raise RuntimeError("invalid active layer")
    layer = m.sculpt_layers[idx]
    if not layer.visible or layer.strength != 1.0 or layer.residual_stage_count:
        raise RuntimeError("pilot requires visible ordinary layer at unit strength")
    baseline = capture(out, "S00000")
    report["baseline"] = baseline
    sequence = "SIGNED_ZERO"
    if sequence not in ("SYMMETRIC", "RANDOM_POSITIVE", "SIGNED_ZERO"):
        raise ValueError("unsupported sequence")
    rng = random.Random(20261219)
    report["sequence"] = sequence
    report["seed"] = 20261219
    timings = []
    start = time.perf_counter()
    for i in range(1, limit + 1):
        if sequence == "SYMMETRIC":
            value = 0.5 if i % 2 else 1.0
        elif i in (100, 1000, 10000):
            value = 1.0
        else:
            choices = (0.125, 0.375, 0.625, 0.875, 1.25) if sequence == "RANDOM_POSITIVE" else (-0.75, -0.25, 0.0, 0.25, 0.75)
            value = rng.choice([v for v in choices if v != layer.strength])
        if value == layer.strength:
            raise RuntimeError("no-op edit at "+str(i))
        tick = time.perf_counter_ns()
        layer.strength = value
        bpy.context.view_layer.update()
        timings.append((time.perf_counter_ns() - tick) / 1e6)
        if layer.strength != value or obj.mode != "SCULPT":
            raise RuntimeError("edit refused at "+str(i))
        if i in (100, 1000, 10000):
            elapsed = time.perf_counter() - start
            state = capture(out, "S%05d" % i)
            for key in ("object","mesh","modifier","topology","identities","corners",
                        "total_levels","sculpt_levels","active_layer","layers"):
                if state[key] != baseline[key]:
                    raise RuntimeError("metadata changed: "+key)
            report["checkpoints"].append({"edits": i, "elapsed_s_including_prior_captures": elapsed,
                                          "state": state})
    report["timings_ms"] = timings
    report["median_ms"] = statistics.median(timings[10:])
    report["status"] = "CAPTURED_NOT_CERTIFIED"
except Exception:
    report["error"] = traceback.format_exc()
    raise
finally:
    (out/"summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("ABS01_REG01_RESULT", report["status"], flush=True)
