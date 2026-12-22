"""Interactive M05 Run 7 stroke fixture. One Draw stroke, then external acknowledgement."""
import bpy
import json
import os
import sys
import time
import traceback
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from m05_undo_native_capture import capture, compare_states

OUT = Path(os.environ["BSE_TEST_REPORT"]).resolve()
OUT.mkdir(parents=True, exist_ok=True)
report = {"lane": os.environ.get("BSE_M05_LANE", "UNSPECIFIED"), "scenario": "M05_NATIVE_STROKE", "raw_direct": os.environ.get("BLENDER_MULTIRES_UNDO_RAW_DIRECT", "0"), "decode_direct": os.environ.get("BLENDER_MULTIRES_UNDO_DECODE_DIRECT", "0"), "status": "FAIL", "comparisons": {}}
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
    bpy.context.preferences.edit.use_global_undo = True
    obj = bpy.context.object
    if obj is None or obj.type != "MESH":
        raise RuntimeError("select fixture mesh")
    with view():
        if obj.mode == "OBJECT":
            assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
        elif obj.mode != "SCULPT":
            raise RuntimeError("unexpected mode")
    yield 1.0
    a = capture(OUT, "S0_baseline")
    (OUT / "INSTRUCTIONS.txt").write_text(
        "Draw exactly one geometry stroke on the active layer. Release mouse. "
        "Create empty STROKE_DONE file in this directory from PowerShell. "
        "Do not change tools, layers, mode or history afterwards.\n", encoding="utf-8")
    print("M05_STROKE_READY", str(OUT), flush=True)
    deadline = time.monotonic()+180
    while not ack.exists():
        if time.monotonic() > deadline:
            raise TimeoutError("stroke acknowledgement missing")
        yield 0.5
    b = capture(OUT, "S1_stroke")
    d = compare_states(a,b)
    report["comparisons"]["stroke"] = d
    if d["max_euclidean_delta"] <= 1e-5 or not d["mask_bitwise"] or not d["visibility_bitwise"]:
        raise RuntimeError("stroke signal absent or unrelated channel changed")
    started = time.perf_counter()
    with view():
        assert bpy.ops.ed.undo() == {"FINISHED"}
    report["undo_seconds"] = time.perf_counter() - started
    yield 1.0
    c = capture(OUT, "S2_undo")
    d = compare_states(a,c)
    report["comparisons"]["undo"] = d
    if not exact(d):
        raise RuntimeError("Undo not bitwise exact")
    started = time.perf_counter()
    with view():
        assert bpy.ops.ed.redo() == {"FINISHED"}
    report["redo_seconds"] = time.perf_counter() - started
    yield 1.0
    e = capture(OUT, "S3_redo")
    d = compare_states(b,e)
    report["comparisons"]["redo"] = d
    if not exact(d):
        raise RuntimeError("Redo not bitwise exact")
    report.update(status="REVIEW_REQUIRED", geometry="PASS",
                  admission="NOT_CERTIFIED",
                  reason="native log must confirm exactly one stroke publication and commit route")

steps = run()
def tick():
    try:
        return next(steps)
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
    (OUT / "summary.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    print("M05_STROKE_RESULT="+report["status"],flush=True)
    bpy.ops.wm.quit_blender()
    return None

bpy.app.timers.register(tick,first_interval=1.0,persistent=True)
