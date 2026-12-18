"""Interactive BUILD08 stroke fixture. One Draw stroke, then external acknowledgement."""
import bpy
import json
import math
import os
import sys
import traceback
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from perf_ab02_native_capture import capture, compare_states

OUT = Path(os.environ["BSE_TEST_REPORT"]).resolve()
OUT.mkdir(parents=True, exist_ok=True)
report = {"scenario": "NATIVE_STROKE", "status": "FAIL", "comparisons": {}}
def view():
    w = bpy.context.window
    a = next(a for a in w.screen.areas if a.type == "VIEW_3D")
    r = next(r for r in a.regions if r.type == "WINDOW")
    return bpy.context.temp_override(window=w, area=a, region=r)

def exact(d):
    return all(d[k] for k in ("xyz_bitwise","mask_bitwise","visibility_bitwise"))

def run():
    ack = OUT / "STROKE_DONE"
    if ack.exists():
        raise RuntimeError("stale acknowledgement")
    bpy.context.preferences.use_preferences_save = False
    if not bpy.context.preferences.edit.use_global_undo:
        raise RuntimeError("global undo must be enabled before launch")
    obj = bpy.context.object
    if obj is None or obj.type != "MESH":
        raise RuntimeError("select fixture mesh")
    with view():
        if obj.mode == "OBJECT":
            assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
        elif obj.mode != "SCULPT":
            raise RuntimeError("unexpected mode")
    yield 1.0
    mods = [m for m in bpy.context.object.modifiers if m.type == "MULTIRES"]
    if len(mods) != 1:
        raise RuntimeError("one Multires modifier required")
    mod = mods[0]
    if mod.sculpt_levels != mod.total_levels or not mod.sculpt_layers:
        raise RuntimeError("ordinary top-level layer fixture required")
    if any(l.residual_stage_count != 0 for l in mod.sculpt_layers):
        raise RuntimeError("corrected layers unsupported")
    idx = mod.active_sculpt_layer_index
    if not 0 <= idx < len(mod.sculpt_layers) or not mod.sculpt_layers[idx].visible:
        raise RuntimeError("visible active layer required")
    if mod.sculpt_levels < 1 or mod.use_sculpt_base_mesh:
        raise RuntimeError("high-resolution non-base sculpt required")
    if any(not math.isfinite(l.strength) for l in mod.sculpt_layers):
        raise RuntimeError("nonfinite layer strength")
    if abs(mod.sculpt_layers[idx].strength) < 1e-6:
        raise RuntimeError("active layer strength below native threshold")
    # REC is legacy metadata, not an admission switch. Never write it here.
    report["legacy_recording_observed"] = bool(mod.sculpt_layer_recording)
    a = capture(OUT, "S0_baseline")
    (OUT / "INSTRUCTIONS.txt").write_text(
        "Draw exactly one geometry stroke on the active layer. Release mouse. "
        "Press F3 and search AB02 Confirm Stroke. "
        "Do not change tools, layers, mode or history afterwards.\n", encoding="utf-8")
    print("AB02_STROKE_READY", str(OUT), flush=True)
    yield None  # suspend timer until explicit operator acknowledgement
    b = capture(OUT, "S1_stroke")
    d = compare_states(a,b)
    report["comparisons"]["stroke"] = d
    if d["max_euclidean_delta"] <= 1e-5 or not d["mask_bitwise"] or not d["visibility_bitwise"]:
        raise RuntimeError("stroke signal absent or unrelated channel changed")
    if os.environ.get("BSE_NATIVE_SCENARIO") == "G02":
        report["scenario"] = "EXPLICIT_PUBLICATION"
        with view():
            if bpy.ops.sculpt.multires_layer_commit() != {"FINISHED"}:
                raise RuntimeError("explicit publication refused")
        yield 1.0
        p = capture(OUT, "P2_committed")
        delta = compare_states(b, p)
        report["comparisons"]["publication"] = delta
        if not exact(delta):
            raise RuntimeError("publication changed live surface")
        report.update(status="REVIEW_REQUIRED", geometry="PASS", admission="NOT_CERTIFIED",
                      reason="G02 explicit commit candidate; inspect persistent receipts")
        return
    with view():
        assert bpy.ops.ed.undo() == {"FINISHED"}
    yield 1.0
    c = capture(OUT, "S2_undo")
    d = compare_states(a,c)
    report["comparisons"]["undo"] = d
    if not exact(d):
        raise RuntimeError("Undo not bitwise exact")
    with view():
        assert bpy.ops.ed.redo() == {"FINISHED"}
    yield 1.0
    e = capture(OUT, "S3_redo")
    d = compare_states(b,e)
    report["comparisons"]["redo"] = d
    if not exact(d):
        raise RuntimeError("Redo not bitwise exact")
    report.update(status="REVIEW_REQUIRED", geometry="PASS",
                  admission="NOT_CERTIFIED",
                  reason="live geometry only; pending/master and publication boundaries require REC02 validation")

acknowledged = False

class AB02_OT_confirm(bpy.types.Operator):
    bl_idname = "wm.ab02_confirm_stroke"
    bl_label = "AB02 Confirm Stroke"
    def execute(self, context):
        global acknowledged
        if not (OUT / "INSTRUCTIONS.txt").exists():
            return {"CANCELLED"}
        if acknowledged or not waiting:
            return {"CANCELLED"}
        acknowledged = True
        bpy.app.timers.register(tick, first_interval=0.25)
        return {"FINISHED"}

bpy.utils.register_class(AB02_OT_confirm)
steps = run()
waiting = False
def tick():
    global waiting
    try:
        delay = next(steps)
        waiting = delay is None
        return delay
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
    (OUT / "summary.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    print("AB02_RESULT="+report["status"],flush=True)
    bpy.ops.wm.quit_blender()
    return None

bpy.app.timers.register(tick,first_interval=15.0)
