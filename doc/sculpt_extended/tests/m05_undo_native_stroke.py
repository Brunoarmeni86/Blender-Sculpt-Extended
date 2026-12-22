"""M05 AUTO01 pilot: native operator replay in GUI context."""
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

def phase(name):
    report["phase"] = name
    with (OUT / "phases.jsonl").open("a", encoding="utf-8") as stream:
        stream.write(json.dumps({"phase": name, "epoch_ns": time.time_ns()}) + "\n")

def stroke():
    with view():
        from bpy_extras.view3d_utils import location_3d_to_region_2d
        from mathutils import Vector
        obj = bpy.context.object
        region = bpy.context.region
        rv = bpy.context.region_data
        brush = bpy.context.tool_settings.sculpt.brush
        if brush is None or brush.sculpt_brush_type != "DRAW":
            raise RuntimeError("fixture requires active Draw brush")
        if not bpy.ops.sculpt.brush_stroke.poll():
            raise RuntimeError("native brush poll failed")
        center = obj.matrix_world @ (sum((Vector(v) for v in obj.bound_box), Vector()) / 8)
        point = location_3d_to_region_2d(region, rv, center)
        if point is None:
            raise RuntimeError("fixture center not visible")
        print(f"M05_STROKE_CONTEXT object={obj.name!r} brush={brush.name!r} viewport={region.width}x{region.height} center={tuple(point)}", flush=True)
        samples = []
        wide = os.environ.get("BSE_M05_WIDE") == "1"
        count = 80 if wide else 12
        radius = 120.0 if wide else 35.0
        brush.size = int(radius)
        for i in range(count):
            x = float(point.x + (-160 + i * 4 if wide else -24 + i * 4))
            y = float(point.y + (30 * __import__("math").sin(i * 0.12) if wide else 0))
            if not (0 <= x < region.width and 0 <= y < region.height):
                raise RuntimeError("stroke outside viewport")
            samples.append(dict(name="", mouse=(x,y), mouse_event=(x,y),
                                location=(0,0,0), pressure=1.0, size=radius,
                                time=i*0.02, is_start=i==0, x_tilt=0.0, y_tilt=0.0))
        props = bpy.ops.sculpt.brush_stroke.get_rna_type().properties
        print("M05_STROKE_RNA", list(props.keys()), flush=True)
        stroke_props = props["stroke"].fixed_type.properties
        allowed = set(stroke_props.keys())
        print("M05_STROKE_SAMPLE_RNA", sorted(allowed), flush=True)
        if not {"mouse", "pressure", "is_start"}.issubset(allowed):
            raise RuntimeError("required native stroke sample RNA missing")
        samples = [{k: v for k, v in sample.items() if k in allowed} for sample in samples]
        for sample in samples:
            missing = allowed - {"rna_type"} - set(sample)
            if missing:
                raise RuntimeError("incomplete stroke sample: " + str(sorted(missing)))
        result = bpy.ops.sculpt.brush_stroke("EXEC_DEFAULT", True, stroke=samples, mode="NORMAL", override_location=True)
        if result != {"FINISHED"}:
            raise RuntimeError("native stroke refused: "+str(result))

def run():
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
    report["phase"] = "brush_setup"
    for attempt in range(30):
        with view():
            brush = bpy.context.tool_settings.sculpt.brush
            if brush is not None and brush.sculpt_brush_type == "DRAW":
                break
            try:
                result = bpy.ops.brush.asset_activate(
                    asset_library_type="ESSENTIALS",
                    relative_asset_identifier="brushes/essentials_brushes-mesh_sculpt.blend/Brush/Draw")
                print("M05_DRAW_ACTIVATE", attempt, result, flush=True)
            except RuntimeError as exc:
                print("M05_DRAW_RETRY", attempt, str(exc), flush=True)
        yield 1.0
    else:
        raise RuntimeError("Draw asset activation timed out")
    report["phase"] = "level_setup"
    with view():
        md, = [m for m in bpy.context.object.modifiers if m.type == "MULTIRES"]
        if os.environ.get("BSE_M05_TOP_LEVEL") == "1":
            md.sculpt_levels = md.total_levels
    yield 2.0
    report["phase"] = "recording_setup"
    with view():
        obj = bpy.context.object
        md, = [m for m in obj.modifiers if m.type == "MULTIRES"]
        md.sculpt_layer_recording = True
        brush = bpy.context.tool_settings.sculpt.brush
        brush.strength = 0.1
    yield 1.0
    with view():
        md, = [m for m in bpy.context.object.modifiers if m.type == "MULTIRES"]
        if not md.sculpt_layer_recording:
            raise RuntimeError("REC activation failed")
        if not bpy.ops.sculpt.brush_stroke.poll():
            raise RuntimeError("native stroke poll failed after setup")
        if os.environ.get("BSE_M05_TOP_LEVEL") == "1" and md.sculpt_levels != md.total_levels:
            raise RuntimeError("top level setup failed")
        report["sculpt_level"] = md.sculpt_levels
        report["top_level"] = md.total_levels
        index = md.active_sculpt_layer_index
        layer = md.sculpt_layers[index]
        if layer.name != "skin layer" or not layer.visible:
            raise RuntimeError("unexpected active layer: " + layer.name)
        print("M05_SETUP_READY", index, layer.name, md.sculpt_layer_recording, flush=True)
        if bpy.ops.ed.undo_push(message="M05 baseline") != {"FINISHED"}:
            raise RuntimeError("baseline undo push failed")
    yield 1.0
    report["phase"] = "S0_baseline"
    a = capture(OUT, "S0_baseline")
    phase("first_stroke")
    started = time.perf_counter()
    stroke()
    report["stroke_seconds"] = time.perf_counter() - started
    phase("first_stroke_end")
    yield 1.0
    report["phase"] = "S1_stroke"
    b = capture(OUT, "S1_stroke")
    d = compare_states(a,b)
    report["comparisons"]["stroke"] = d
    if d["max_euclidean_delta"] <= 1e-5 or not d["mask_bitwise"] or not d["visibility_bitwise"]:
        raise RuntimeError("stroke signal absent or unrelated channel changed")
    phase("undo_begin")
    started = time.perf_counter()
    with view():
        assert bpy.ops.ed.undo() == {"FINISHED"}
    report["undo_seconds"] = time.perf_counter() - started
    phase("undo_end")
    yield 1.0
    report["phase"] = "S2_undo"
    c = capture(OUT, "S2_undo")
    d = compare_states(a,c)
    report["comparisons"]["undo"] = d
    if not exact(d):
        raise RuntimeError("Undo not bitwise exact")
    phase("redo_begin")
    started = time.perf_counter()
    with view():
        assert bpy.ops.ed.redo() == {"FINISHED"}
    report["redo_seconds"] = time.perf_counter() - started
    phase("redo_end")
    yield 1.0
    report["phase"] = "S3_redo"
    e = capture(OUT, "S3_redo")
    d = compare_states(b,e)
    report["comparisons"]["redo"] = d
    if not exact(d):
        raise RuntimeError("Redo not bitwise exact")
    stroke()
    yield 1.0
    report["phase"] = "S4_continuation"
    f = capture(OUT, "S4_continuation")
    d = compare_states(e,f)
    report["comparisons"]["continuation"] = d
    if d["max_euclidean_delta"] <= 1e-5 or not d["mask_bitwise"] or not d["visibility_bitwise"]:
        raise RuntimeError("continuation signal absent or unrelated channel changed")
    report.update(status="REVIEW_REQUIRED", geometry="PASS",
                  admission="NOT_CERTIFIED",
                  reason="native log must confirm two stroke publications and commit routes")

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
