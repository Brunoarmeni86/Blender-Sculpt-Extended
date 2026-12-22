"""M05 FINAL candidate: mode-retention timing and independent native exactness."""
import bpy
import ctypes
from ctypes import wintypes
class PMC(ctypes.Structure):
    _fields_ = [("cb", wintypes.DWORD), ("faults", wintypes.DWORD)] + [(n, ctypes.c_size_t) for n in ("peak_ws","ws","quota_peak_paged","quota_paged","quota_peak_nonpaged","quota_nonpaged","pagefile","peak_pagefile","private")]
def memory(label):
    p = PMC(); p.cb = ctypes.sizeof(p)
    k = ctypes.windll.kernel32; k.GetCurrentProcess.restype = wintypes.HANDLE
    get_info = ctypes.windll.psapi.GetProcessMemoryInfo
    get_info.argtypes = [wintypes.HANDLE, ctypes.POINTER(PMC), wintypes.DWORD]
    get_info.restype = wintypes.BOOL
    if not get_info(k.GetCurrentProcess(), ctypes.byref(p), p.cb):
        raise ctypes.WinError()
    row = dict(label=label, private_bytes=p.private, working_bytes=p.ws, epoch_ns=time.time_ns())
    with (OUT / "retained.jsonl").open("a", encoding="utf-8") as f: f.write(json.dumps(row)+"\n")
    print("MEM04_SAMPLE "+json.dumps(row), flush=True)
    return row
import json
import os
import sys
import time
import traceback
import hashlib
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))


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

def check_identity():
    expected = os.environ["BSE_M05_EXPECTED_SOURCE"]
    actual = bpy.app.build_hash.decode()
    if len(actual) < 12 or not expected.startswith(actual):
        raise RuntimeError(f"source mismatch {actual} != {expected}")
    with open(bpy.app.binary_path, "rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest().upper() != os.environ["BSE_M05_EXPECTED_EXE"]:
            raise RuntimeError("executable hash mismatch")

def warm_cache():
    with view():
        md, = [m for m in bpy.context.object.modifiers if m.type == "MULTIRES"]
        layer = md.sculpt_layers[md.active_sculpt_layer_index]
        original = layer.strength
        target = original * 0.9
        if original == 0 or not layer.visible:
            raise RuntimeError("not an effective layer")
        layer.strength = target
        if abs(layer.strength - target) > 1e-6:
            raise RuntimeError("strength warm-up refused")
        layer.strength = original
        if layer.strength != original:
            raise RuntimeError("strength restoration refused")

def capture_exact(label):
    from m05_final_capture import capture
    return capture(OUT, label)

def require_exact(name, a, b):
    from m05_final_capture import compare_states
    comparison = compare_states(a, b)
    report["comparisons"][name] = comparison
    if not exact(comparison) and name not in ("mode_roundtrips",):
        raise RuntimeError("native surface mismatch: " + name)

def run():
    check_identity()
    correctness = os.environ["BSE_M05_CORRECTNESS"] == "1"
    report["correctness"] = correctness
    report["release_idle"] = os.environ["BLENDER_MULTIRES_MEM05_RELEASE_IDLE_CACHES"]
    bpy.context.preferences.use_preferences_save = False
    if os.environ.get("BSE_M05_REOPEN") == "1":
        with view():
            if bpy.context.object.mode != "SCULPT":
                if bpy.ops.object.mode_set(mode="SCULPT") != {"FINISHED"}:
                    raise RuntimeError("reopen Sculpt mode refused")
        yield 2.0
        previous = json.loads((OUT.parent / "after_transitions.json").read_text(encoding="utf-8"))
        require_exact("reopen", previous, capture_exact("reopened"))
        report.update(status="REOPEN_COMPLETE", geometry="REVIEW_REQUIRED",
                      admission="NOT_CERTIFIED")
        return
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
    report["undo_steps"] = bpy.context.preferences.edit.undo_steps
    report["undo_memory_limit"] = bpy.context.preferences.edit.undo_memory_limit
    # Keep the heavy native capture out of the measured performance processes.
    if not correctness:
        warm_cache()
        yield 1.0
    before = capture_exact("before_stroke") if correctness else None
    memory("baseline")
    no_stroke = os.environ.get("BSE_M05_NO_STROKE") == "1"
    if not no_stroke:
        stroke()
    yield 1.0
    memory("after_stroke")
    after = capture_exact("after_stroke") if correctness else None
    if correctness and not no_stroke:
        from perf_ab02_native_surface import compare
        if compare(before["path"], after["path"])["changed_samples"] <= 0:
            raise RuntimeError("stroke did not edit the native surface")
        undo_redo("undo")
        yield 2.0
        require_exact("undo", before, capture_exact("after_undo"))
        undo_redo("redo")
        yield 2.0
        require_exact("redo", after, capture_exact("after_redo"))
    for i in range(1, (4 if correctness else 21)):
        if not correctness:
            warm_cache()
            yield 1.0
        for mode in ("OBJECT", "SCULPT"):
            phase(f"cycle_{i}_{mode}_begin")
            with view():
                if bpy.ops.object.mode_set(mode=mode) != {"FINISHED"}:
                    raise RuntimeError("mode transition failed")
            yield 3.0
            if bpy.context.object.mode != mode:
                raise RuntimeError("mode mismatch")
            memory(f"cycle_{i}_{mode}")
    yield 5.0
    memory("settled")
    if correctness:
        require_exact("mode_roundtrips", after, capture_exact("after_transitions"))
        bpy.context.preferences.filepaths.save_version = 0
        dest = OUT / "reopen.blend"
        if dest.exists():
            raise FileExistsError(dest)
        with view():
            if bpy.ops.wm.save_as_mainfile(filepath=str(dest), check_existing=False) != {"FINISHED"}:
                raise RuntimeError("save refused")
        report.update(status="CORRECTNESS_COMPLETE", geometry="REVIEW_REQUIRED",
                      admission="NOT_CERTIFIED", saved=str(dest))
    else:
        report.update(status="PERFORMANCE_COMPLETE", geometry="NOT_MEASURED", admission="NOT_CERTIFIED")

def undo_redo(name):
    with view():
        if getattr(bpy.ops.ed, name)() != {"FINISHED"}:
            raise RuntimeError(name + " failed")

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
