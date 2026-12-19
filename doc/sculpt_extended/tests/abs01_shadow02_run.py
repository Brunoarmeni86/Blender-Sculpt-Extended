import bpy
import os
import sys
import json
import time
import traceback
import hashlib
import random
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
    if target not in range(2, 6):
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
    profile = report["profile"]
    if profile not in ("A", "B", "C", "D"):
        raise ValueError("invalid profile")
    shadow = os.environ.get("BLENDER_SCULPT_WEIGHT_ABSOLUTE_SHADOW01")
    policy = os.environ.get("BLENDER_SCULPT_STRENGTH_RECONSTRUCT_PERF04")
    if shadow != ("1" if profile in ("B", "D") else "0"):
        raise RuntimeError("shadow profile mismatch")
    if policy != ("0" if profile in ("C", "D") else "1"):
        raise RuntimeError("reconstruction profile mismatch")
    if len(m.sculpt_layers) < 2:
        raise RuntimeError("multilayer fixture required")
    report["level"] = target
    sequence = [(1.0, True), (0.375, True), (-0.75, True),
                (0.0, True), (0.75, True), (0.75, False),
                (0.75, True), (1.0, True)]
    for i, (weight, visible) in enumerate(sequence):
        print("ABS01_SHADOW02_STEP", i, weight, visible, flush=True)
        if layer.strength != weight:
            layer.strength = weight
        if layer.visible != visible:
            layer.visible = visible
        bpy.context.view_layer.update()
        if layer.strength != weight or layer.visible != visible or obj.mode != "SCULPT":
            raise RuntimeError("edit refused at step "+str(i))
        label = "S%02d" % i
        state = capture(out, label)
        report["checkpoints"].append({"label": label, "weight": weight,
                                      "visible": visible, "state": state})
    report["status"] = "CAPTURED_NOT_CERTIFIED"
except Exception:
    report["error"] = traceback.format_exc()
    raise
finally:
    (out/"summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("ABS01_SHADOW02_RESULT", report["status"], flush=True)
