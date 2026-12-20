"""PERF01 initial Windows UI-native pilot. Disposable factory grid and one active layer.
Run through run_perf01_layer_pilot.py. No artist file is opened or overwritten.
The check lane uses native read-only fingerprints; timing lane excludes them per stroke.
"""
import ctypes
import json
import os
from pathlib import Path
import time
import traceback

import bpy
from mathutils import Quaternion
from bpy_extras import view3d_utils

OUT = Path(os.environ["BSE_PERF01_OUT"])
FIXTURE = Path(os.environ["BSE_PERF01_FIXTURE"])
PHASE = os.environ["BSE_PERF01_PHASE"]
RECONSTRUCTION = os.environ.get("BSE_PERF01_RECONSTRUCTION") == "1"
VERIFY_TIMING = PHASE == "TIMING" and os.environ.get("BSE_PERF21_VERIFY_TIMING") == "1"
TIMING_PATH = os.environ.get("BSE_PERF22_TIMING_PATH", "fixed") if VERIFY_TIMING else "fixed"
BASE = os.environ.get("BSE_PERF01_BASE") == "1"
LAYERS = 0 if BASE else int(os.environ.get("BSE_PERF03_LAYERS", "1"))
BRUSH = os.environ.get("BSE_PERF03_BRUSH", "Draw")
LIFECYCLE = os.environ.get("BSE_PERF03_LIFECYCLE") == "1"
STAGED_LOW_AUDIT = os.environ.get("BSE_PERF01_STAGED_LOW_AUDIT") == "1"
ISOLATION = os.environ.get("BSE_PERF04_ISOLATION", "default")
TOGGLE_PROBE = os.environ.get("BSE_PERF04_TOGGLE_PROBE") == "1"
SUBDIV_FIXTURE = os.environ.get("BSE_SUBDIV_FIXTURE", "grid")
PROTECTED_FIXTURE = os.environ.get("BSE_PERF06_PROTECTED_FIXTURE") == "1"
LEVEL = int(os.environ["BSE_PERF01_LEVEL"])
GRID = int(os.environ["BSE_PERF01_GRID"])
REPEATS = int(os.environ["BSE_PERF01_REPEATS"])
SIZE = int(os.environ["BSE_PERF01_SIZE"])
EXPECTED = os.environ["BSE_PERF01_BINARY_COMMIT"]
REPORT = dict(phase=PHASE, steps=[], result="INCOMPLETE",
              per_stroke_effect_verified=False,
              timing_effect_probe="CHANNEL_HASHES_OUTSIDE_TIMERS" if VERIFY_TIMING else "OFF",
              timing_path=TIMING_PATH, requested_steps=REPEATS)


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def finished(result, name):
    require(result == {"FINISHED"}, name + ": " + str(result))


def dump():
    (OUT / "native.json").write_text(json.dumps(REPORT, indent=2, allow_nan=False),
                                    encoding="utf-8")


def peak_rss():
    # Same Windows counter used by the existing F2G native probe.
    if os.name != "nt":
        return None
    class Counters(ctypes.Structure):
        _fields_ = [("cb", ctypes.c_ulong), ("PageFaultCount", ctypes.c_ulong)] + [
            (n, ctypes.c_size_t) for n in ("PeakWorkingSetSize", "WorkingSetSize",
            "QuotaPeakPagedPoolUsage", "QuotaPagedPoolUsage", "QuotaPeakNonPagedPoolUsage",
            "QuotaNonPagedPoolUsage", "PagefileUsage", "PeakPagefileUsage")]
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    psapi = ctypes.WinDLL("psapi", use_last_error=True)
    kernel.GetCurrentProcess.restype = ctypes.c_void_p
    psapi.GetProcessMemoryInfo.argtypes = [ctypes.c_void_p, ctypes.POINTER(Counters), ctypes.c_ulong]
    psapi.GetProcessMemoryInfo.restype = ctypes.c_int
    c = Counters()
    c.cb = ctypes.sizeof(c)
    if not psapi.GetProcessMemoryInfo(kernel.GetCurrentProcess(), ctypes.byref(c), c.cb):
        return None
    return int(c.PeakWorkingSetSize)


def obj():
    ob = bpy.context.active_object
    require(ob and ob.type == "MESH", "Missing active fixture mesh")
    return ob


def mod():
    ob = obj()
    require(len(ob.modifiers) == 1 and ob.modifiers[0].type == "MULTIRES",
            "Expected single Multires")
    return ob.modifiers[0]


def timed(fn, label):
    start = time.perf_counter()
    result = fn()
    elapsed = (time.perf_counter() - start) * 1000
    if isinstance(result, set):
        finished(result, label)
    return elapsed


def channels(label, expected_level=LEVEL):
    path = OUT / (label + ".json")
    require(not path.exists(), "Duplicate snapshot")
    finished(bpy.ops.sculpt.polypaint_blur_probe_v01(
        action="SUMMARY", filepath=str(path)), label)
    raw = json.loads(path.read_text(encoding="utf-8"))
    fields = ("positions_hash", "layer_hash", "colors_hash", "base_color_hash",
              "mask_hash", "face_sets_hash", "hidden_samples",
              "sample_count", "level", "master_level")
    result = {k: raw[k] for k in fields}
    # master_level is the independent color master, not the geometry level.
    require(result["level"] == expected_level, "Unexpected geometry level")
    require(0 <= result["master_level"] <= mod().total_levels, "Invalid color master level")
    require(result["sample_count"] > 0, "Empty CCG")
    return result


def fingerprint(label, capture_surface=False):
    kwargs = dict(label=label, include_layer_payloads=True, include_surface=True)
    if capture_surface and RECONSTRUCTION:
        kwargs["audit03_dump_path"] = str(OUT / (label + ".mrgeo"))
    finished(bpy.ops.sculpt.multires_base_fingerprint(**kwargs), label)


def setup_brush(area, region, brush_name):
    for axis in ("x", "y", "z"):
        setattr(obj().data, "use_mirror_" + axis, False)
    finished(bpy.ops.wm.tool_set_by_id(name="builtin.brush", space_type="VIEW_3D"),
             "geometry tool")
    finished(bpy.ops.brush.asset_activate(asset_library_type="ESSENTIALS",
        relative_asset_identifier="brushes/essentials_brushes-mesh_sculpt.blend/Brush/" + brush_name),
        brush_name)
    sculpt = bpy.context.tool_settings.sculpt
    brush = sculpt.brush
    expected = {"Draw": "DRAW", "Smooth": "SMOOTH", "Clay Strips": "CLAY_STRIPS"}[brush_name]
    require(brush and brush.sculpt_brush_type == expected, "Native asset not active: " + brush_name)
    ups = getattr(sculpt, "unified_paint_settings", None)
    if ups is None:
        ups = getattr(bpy.context.tool_settings, "unified_paint_settings", None)
    if ups is not None:
        for name in ("use_unified_size", "use_unified_strength"):
            if hasattr(ups, name):
                setattr(ups, name, False)
    brush.size = SIZE
    brush.strength = 0.2
    for name in ("jitter", "jitter_absolute", "use_pressure_size", "use_pressure_strength"):
        if hasattr(brush, name):
            setattr(brush, name, 0)
    rv3d = area.spaces.active.region_3d
    rv3d.view_perspective = "ORTHO"
    rv3d.view_rotation = Quaternion((1.0, 0.0, 0.0, 0.0))
    rv3d.view_location = obj().location
    rv3d.view_distance = 3.2
    bpy.context.view_layer.update()
    rv3d.update()
    REPORT["viewport"] = [region.width, region.height]
    REPORT["brush"] = dict(name=brush.name, kind=brush.sculpt_brush_type,
                           size=brush.size, strength=brush.strength,
                           spacing=brush.spacing, stroke_method=str(brush.stroke_method))
    # Record actual asset settings; do not silently change behavior to make
    # isolation look stronger. RNA properties may differ between builds.
    for name in ("use_smooth_shape_preserve", "auto_smooth_factor", "plane_offset",
                 "tilt_strength_factor", "smooth_deform_type", "use_pressure_offset",
                 "use_original_normal", "use_original_plane", "use_accumulate",
                 "sculpt_preserve_other_layers"):
        if hasattr(brush, name):
            value = getattr(brush, name)
            if isinstance(value, (bool, int, float, str)):
                REPORT["brush"][name] = value
    return rv3d


def stroke_points(region, rv3d, dx=0, dy=0):
    cx, cy = region.width / 2 + dx, region.height / 2 + dy
    length = min(50, region.width / 8)
    inv = obj().matrix_world.inverted()
    dg = bpy.context.evaluated_depsgraph_get()
    points = []
    for j in range(12):
        mouse = (cx - length / 2 + length * j / 11, cy)
        origin = inv @ view3d_utils.region_2d_to_origin_3d(region, rv3d, mouse)
        direction = (inv.to_3x3() @ view3d_utils.region_2d_to_vector_3d(
            region, rv3d, mouse)).normalized()
        hit, co, _, _ = obj().ray_cast(origin, direction, depsgraph=dg)
        require(hit, "Draw path missed fixture")
        points.append(dict(name="", location=tuple(co), mouse=mouse, mouse_event=mouse,
                           pressure=1.0, size=float(SIZE), time=j * 0.02,
                           is_start=j == 0, x_tilt=0.0, y_tilt=0.0))
    return points


def prepare(area, region):
    require(not bpy.data.filepath and not FIXTURE.exists(), "Fresh factory fixture only")
    if bpy.context.object and bpy.context.object.mode != "OBJECT":
        finished(bpy.ops.object.mode_set(mode="OBJECT"), "object mode")
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete(use_global=False)
    if SUBDIV_FIXTURE == "cube-mask":
        finished(bpy.ops.mesh.primitive_cube_add(size=2), "factory irregular cube")
    else:
        require(SUBDIV_FIXTURE == "grid", "Unknown factory geometry")
        finished(bpy.ops.mesh.primitive_grid_add(x_subdivisions=GRID, y_subdivisions=GRID, size=2),
                 "factory grid")
    ob = obj()
    ob.name = "PERF01_FACTORY"
    if SUBDIV_FIXTURE == "cube-mask":
        # Non-planar cage with extraordinary vertices, native UVs and
        # deliberately nonuniform base-domain Mask and Face Sets.
        ob.data.vertices[0].co.z += 0.125
        mask = ob.data.attributes.new(".sculpt_mask", "FLOAT", "POINT")
        for i, value in enumerate(mask.data):
            value.value = (i % 5) * 0.125
        facesets = ob.data.attributes.new(".sculpt_face_set", "INT", "FACE")
        for i, value in enumerate(facesets.data):
            value.value = 1 + i % 3
        ob.data.update()
    if PROTECTED_FIXTURE:
        # Seed base Face Sets before subdivision; the normal channel checks
        # subsequently guard their observed hash throughout the campaign.
        facesets = ob.data.attributes.new(".sculpt_face_set", "INT", "FACE")
        for i, value in enumerate(facesets.data):
            value.value = 1 + (i % 3)
        ob.data.update()
    marker = ("PERF01_STAGED_LOW" if os.environ.get("BLENDER_MULTIRES_STAGED_LOW_FIXTURE") == "1"
              else "PERF01 Multires")
    m = ob.modifiers.new(name=marker, type="MULTIRES")
    if SUBDIV_FIXTURE == "cube-mask":
        m.use_creases = True
    for _ in range(LEVEL):
        finished(bpy.ops.object.multires_subdivide(modifier=m.name), "subdivide")
    m.sculpt_levels = LEVEL
    finished(bpy.ops.object.mode_set(mode="SCULPT"), "sculpt mode")
    if not BASE:
        finished(bpy.ops.sculpt.multires_layer_add("EXEC_DEFAULT", True), "add sparse layer")
        bpy.context.view_layer.update()
        mod().sculpt_layer_recording = True
        require(len(mod().sculpt_layers) == 1 and mod().sculpt_layer_recording,
                "Recording layer not established")
        if LAYERS > 1:
            # Populate each layer on the disposable fixture, using the normal
            # global writer. Overlapping but offset strokes exercise composition.
            rv3d = setup_brush(area, region, "Draw")
            for index in range(LAYERS):
                if index:
                    finished(bpy.ops.sculpt.multires_layer_add("EXEC_DEFAULT", True), "add layer")
                    bpy.context.view_layer.update()
                    mod().active_sculpt_layer_index = index
                    mod().sculpt_layer_recording = True
                require(mod().active_sculpt_layer_index == index and
                        mod().sculpt_layer_recording, "Seed active layer mismatch")
                before = channels("seed_before_" + str(index))
                points = stroke_points(region, rv3d, dx=(index % 3 - 1) * 9,
                                       dy=(index % 2) * 9)
                finished(bpy.ops.sculpt.brush_stroke("EXEC_DEFAULT", True, stroke=points,
                         mode="NORMAL", ignore_background_click=False,
                         override_location=False), "seed Draw")
                finished(bpy.ops.sculpt.multires_layer_commit("EXEC_DEFAULT"), "seed commit")
                bpy.context.view_layer.update()
                after = channels("seed_after_" + str(index))
                require(after["layer_hash"] != before["layer_hash"] and
                        after["positions_hash"] != before["positions_hash"], "Ineffective seed")
                fingerprint("SEEDED_" + str(index))
            # Non-unit, negative, zero and hidden contributions. All weights
            # are assigned after seeding, so zero/hidden layers retain data.
            for index, value in enumerate((0.65, -0.5, 0.0, 0.8, 0.75)[:LAYERS]):
                mod().sculpt_layers[index].strength = value
                bpy.context.view_layer.update()
            if LAYERS == 5:
                mod().sculpt_layers[3].visible = False
                bpy.context.view_layer.update()
            mod().active_sculpt_layer_index = LAYERS - 1
            mod().sculpt_layers[LAYERS - 1].strength = 0.75
            bpy.context.view_layer.update()
            mod().sculpt_layer_recording = True
            require(len(mod().sculpt_layers) == LAYERS and mod().sculpt_layer_recording,
                    "Multilayer fixture not established")
    else:
        require(not len(mod().sculpt_layers), "Base fixture must not have layers")
    fingerprint("PREPARED")
    finished(bpy.ops.object.mode_set(mode="OBJECT"), "prepare object mode")
    finished(bpy.ops.wm.save_as_mainfile(filepath=str(FIXTURE), copy=True,
                                       check_existing=False), "save disposable fixture")
    require(FIXTURE.is_file() and FIXTURE.stat().st_size > 0, "Fixture save missing")


def isolation_probe():
    """Opt-in diagnostic: setter vs synchronous dependency update.
    This is not a measurement of UI event-loop or GPU redraw latency."""
    if BASE or (ISOLATION == "default" and not TOGGLE_PROBE):
        return
    require(ISOLATION in ("default", "on", "off"), "Invalid isolation setting")
    owner = obj() if BRUSH == "Smooth" else bpy.context.tool_settings.sculpt.brush
    prop = ("sculpt_smooth_preserve_other_layers" if BRUSH == "Smooth"
            else "sculpt_preserve_other_layers")
    require(owner is not None and hasattr(owner, prop), "Isolation property unavailable")
    original = bool(getattr(owner, prop))
    target = original if ISOLATION == "default" else ISOLATION == "on"
    probe = dict(property=prop, original=original, target=target, transitions=[],
                 scope="RNA setter and synchronous view_layer.update; excludes UI/redraw")
    REPORT["isolation"] = probe
    if TOGGLE_PROBE and PHASE == "CHECK":
        before = channels("toggle_before")
        for i, value in enumerate((not original, original, not original, original)):
            setter_ms = timed(lambda: setattr(owner, prop, value), "toggle setter")
            update_ms = timed(bpy.context.view_layer.update, "toggle dependency update")
            require(bool(getattr(owner, prop)) == value, "Isolation toggle rejected")
            after = channels("toggle_after_" + str(i))
            changed = [key for key in before if before[key] != after[key]]
            probe["transitions"].append(dict(value=value, setter_ms=setter_ms,
                                               update_ms=update_ms, changed_channels=changed))
            dump()
        # Even if the property update unexpectedly changes payloads, keep
        # the evidence and refuse to interpret later strokes as equivalent.
        require(not any(row["changed_channels"] for row in probe["transitions"]),
                "Isolation toggle changed captured channels")
        before_commit = channels("noop_commit_before")
        probe["prestroke_commit_ms"] = timed(
            lambda: bpy.ops.sculpt.multires_layer_commit("EXEC_DEFAULT"), "prestroke commit")
        probe["prestroke_update_ms"] = timed(bpy.context.view_layer.update, "prestroke update")
        after_commit = channels("noop_commit_after")
        probe["prestroke_commit_changed_channels"] = [
            key for key in before_commit if before_commit[key] != after_commit[key]]
        dump()
        require(not probe["prestroke_commit_changed_channels"],
                "Prestroke commit changed captured channels")
    if bool(getattr(owner, prop)) != target:
        setattr(owner, prop, target)
        bpy.context.view_layer.update()
    require(bool(getattr(owner, prop)) == target, "Requested isolation mode rejected")
    probe["effective"] = bool(getattr(owner, prop))
    dump()



def setup_protected_fixture(region, rv3d):
    """Use native screen-space gestures adjacent to the stroke centerline."""
    cx, cy = region.width / 2, region.height / 2
    clean = channels("protection_clean")
    def rect(x0, y0, x1, y1):
        box = dict(xmin=int(cx + x0), ymin=int(cy + y0),
                   xmax=int(cx + x1), ymax=int(cy + y1),
                   use_front_faces_only=False)
        require(0 <= box["xmin"] < box["xmax"] < region.width and
                0 <= box["ymin"] < box["ymax"] < region.height,
                "VIEW_3D too small for protection gestures")
        return box
    # Leave the raycast centerline visible and editable. The bands lie within
    # the brush radius, but actual coverage must be measured, never inferred.
    finished(bpy.ops.paint.mask_box_gesture("EXEC_DEFAULT", True, mode="VALUE", value=1.0,
             **rect(-32, 5, -5, 24)), "Full Mask band")
    finished(bpy.ops.paint.mask_box_gesture("EXEC_DEFAULT", True, mode="VALUE", value=0.375,
             **rect(5, 5, 32, 24)), "Partial Mask band")
    finished(bpy.ops.paint.hide_show("EXEC_DEFAULT", True, action="HIDE", area="Inside",
             **rect(-32, -24, 32, -5)), "Hide band")
    # Publish pending protection before opening the stroke transaction.
    finished(bpy.ops.sculpt.multires_layer_commit("EXEC_DEFAULT"), "Protection commit")
    bpy.context.view_layer.update()
    rv3d.update()
    mod().sculpt_layer_recording = True
    seeded = channels("protection_seeded")
    require(seeded["hidden_samples"] > 0 and seeded["mask_hash"] != clean["mask_hash"],
            "Protection fixture did not establish Mask and Hide")
    require(mod().sculpt_layer_recording, "Recording not restored")
    REPORT["protected_fixture"] = dict(clean=clean, seeded=seeded,
                                       production_authority=False)


def run_trial(area, region):
    require(Path(bpy.data.filepath).resolve() == FIXTURE.resolve(), "Wrong input fixture")
    require(obj().name == "PERF01_FACTORY" and obj().data.users == 1 and not obj().data.shape_keys,
            "Wrong owner")
    require(mod().total_levels == LEVEL and len(mod().sculpt_layers) == LAYERS,
            "Wrong layer/layout")
    bpy.context.preferences.edit.use_global_undo = True
    bpy.context.preferences.edit.undo_steps = min(32, REPEATS + 8)
    REPORT["enter_sculpt_ms"] = timed(lambda: bpy.ops.object.mode_set(
        "EXEC_DEFAULT", True, mode="SCULPT"), "enter Sculpt")
    if not BASE:
        active = mod().active_sculpt_layer_index
        require(active == LAYERS - 1 and mod().sculpt_layer_recording and
                mod().sculpt_layers[active].visible and
                abs(mod().sculpt_layers[active].strength) > 1e-6, "Layer not recordable")
        if BRUSH == "Smooth":
            require(hasattr(obj(), "sculpt_smooth_preserve_other_layers"),
                    "Preserve Other Layers property unavailable")
            obj().sculpt_smooth_preserve_other_layers = True
            require(obj().sculpt_smooth_preserve_other_layers, "Isolation not enabled")
    rv3d = setup_brush(area, region, BRUSH)
    # Fix initial protected-domain representation before taking reference.
    finished(bpy.ops.paint.hide_show_all("EXEC_DEFAULT", True, action="SHOW"), "show all")
    finished(bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT", True, mode="VALUE", value=0.0),
             "clear mask")
    if PROTECTED_FIXTURE:
        setup_protected_fixture(region, rv3d)
    finished(bpy.ops.ed.undo_push(message="PERF01 baseline"), "baseline Undo")
    bpy.context.view_layer.update()
    isolation_probe()
    initial = channels("initial")
    REPORT["initial"] = initial
    if PHASE == "CHECK":
        fingerprint("INITIAL", capture_surface=True)
    previous = initial
    for i in range(REPEATS):
        # F22: independent diagnostic lane, never retry or hide ineffective strokes.
        dy = (0, 1, -1)[i % 3] * min(12.0, region.height / 32.0) if TIMING_PATH == "offset" else 0
        if VERIFY_TIMING:
            REPORT["active_stroke"] = dict(index=i, dy=dy, stage="raycast",
                                           previous_positions_hash=previous["positions_hash"])
        points = stroke_points(region, rv3d, dy=dy)
        if VERIFY_TIMING:
            REPORT["active_stroke"].update(stage="brush", points=points)
        print("PERF01_STROKE_BEGIN", i, flush=True)
        stroke_ms = timed(lambda: bpy.ops.sculpt.brush_stroke(
            "EXEC_DEFAULT", True, stroke=points, mode="NORMAL",
            ignore_background_click=False, override_location=False), BRUSH)
        print("PERF01_STROKE_END", i, flush=True)
        if PHASE == "CHECK" or VERIFY_TIMING:
            edited = channels("edited_" + str(i))
            if VERIFY_TIMING:
                REPORT["active_stroke"].update(stage="edited", stroke_ms=stroke_ms,
                                               edited_positions_hash=edited["positions_hash"])
            require(edited["positions_hash"] != previous["positions_hash"],
                    "Stroke did not change surface")
            if PHASE == "CHECK":
                fingerprint("EDITED_" + str(i), capture_surface=True)
        if VERIFY_TIMING:
            REPORT["active_stroke"]["stage"] = "commit"
        print("PERF01_COMMIT_BEGIN", i, flush=True)
        if BASE:
            commit_ms = timed(lambda: bpy.ops.sculpt.multires_geometry_probe_t151("EXEC_DEFAULT"),
                              "native base retained-view publication")
        else:
            try:
                commit_ms = timed(lambda: bpy.ops.sculpt.multires_layer_commit("EXEC_DEFAULT"),
                                  "explicit layer commit")
            except RuntimeError:
                if PHASE == "CHECK" and os.environ.get("BLENDER_MULTIRES_LAYER_EXACT_COMMIT_STABLE01") == "1":
                    refused_label = "REFUSED_" + str(i)
                    REPORT["refused_commit"] = {"index": i, "edited": edited,
                                                "retained": channels("refused_" + str(i))}
                    fingerprint(refused_label, capture_surface=True)
                raise
        print("PERF01_COMMIT_END", i, flush=True)
        update_ms = timed(bpy.context.view_layer.update, "dependency update")
        row = dict(index=i, first=i == 0, stroke_ms=stroke_ms, commit_ms=commit_ms,
                   update_ms=update_ms, total_ms=stroke_ms + commit_ms + update_ms)
        if PHASE == "CHECK" or VERIFY_TIMING:
            after = channels("after_" + str(i))
            if VERIFY_TIMING:
                REPORT["active_stroke"].update(stage="published", published_positions_hash=after["positions_hash"])
            if PHASE == "CHECK":
                fingerprint("AFTER_" + str(i), capture_surface=True)
            for field in ("colors_hash", "base_color_hash", "mask_hash", "face_sets_hash",
                          "hidden_samples", "sample_count", "level", "master_level"):
                require(after[field] == initial[field] == edited[field],
                        "Unrelated channel changed: " + field)
            require(after["positions_hash"] != previous["positions_hash"],
                    "Published stroke had no visible effect")
            previous = after
            if STAGED_LOW_AUDIT and PHASE == "CHECK":
                path = OUT / f"stroke_{i}.blend"
                require(not path.exists(), f"Stroke {i} snapshot already exists")
                finished(bpy.ops.wm.save_as_mainfile(filepath=str(path), copy=True,
                                                   check_existing=False), f"save stroke {i}")
                row["saved_channels"] = channels(f"stroke_{i}_saved")
                require(row["saved_channels"] == after, f"Save changed stroke {i} channels")
            row["effective"] = True
        REPORT["steps"].append(row)
        if VERIFY_TIMING:
            REPORT.pop("active_stroke", None)
        dump()
    final = channels("final")
    require(final["positions_hash"] != initial["positions_hash"], "No net sculpt change")
    if BASE:
        require(final["layer_hash"] == initial["layer_hash"], "Base fixture acquired layer data")
    else:
        require(final["layer_hash"] != initial["layer_hash"], "No net recorded layer change")
    REPORT["final"] = final
    if PHASE == "CHECK" and RECONSTRUCTION:
        # Save/reopen uses fresh evaluation, not the live retained view.
        fingerprint("BEFORE_SAVE", capture_surface=True)
        target = OUT / "published.blend"
        require(not target.exists(), "Refuse to overwrite published fixture")
        finished(bpy.ops.wm.save_as_mainfile(filepath=str(target), copy=True,
                                           check_existing=False), "save published fixture")
        require(target.is_file() and target.stat().st_size > 0, "Published fixture missing")
        fingerprint("AFTER_SAVE", capture_surface=True)
        REPORT["after_save"] = channels("saved_channels")
        if LIFECYCLE:
            lifecycle_check()
    REPORT["timing_scope"] = (
        "CPU wall times: brush operator incl. undo, explicit layer commit, view_layer.update; "
        "excludes raycasts, snapshots, fixture creation, startup and GPU completion")
    REPORT["per_stroke_effect_verified"] = (PHASE == "CHECK" or VERIFY_TIMING) and all(
        row.get("effective") is True for row in REPORT["steps"]) and len(REPORT["steps"]) == REPEATS
    REPORT["timing_effect_probe"] = "CHANNEL_HASHES_OUTSIDE_TIMERS" if VERIFY_TIMING else "OFF"


def lifecycle_check():
    # Run only AFTER the comparison .blend has been saved. Do not write
    # the fixture again; leave all evidence intact if Undo or a setter fails.
    result = dict(result="INCOMPLETE", steps={}, invariant_failures=[])
    REPORT["lifecycle"] = result
    def capture(label):
        row = channels("lifecycle_" + label.lower())
        fingerprint("LIFECYCLE_" + label, capture_surface=True)
        result["steps"][label] = row
        dump()
        return row
    try:
        initial = capture("INITIAL")
        finished(bpy.ops.ed.undo(), "Undo last stroke")
        bpy.context.view_layer.update()
        undone = capture("UNDO")
        require(undone["positions_hash"] != initial["positions_hash"] or
                undone["layer_hash"] != initial["layer_hash"], "Undo did not change state")
        finished(bpy.ops.ed.redo(), "Redo last stroke")
        bpy.context.view_layer.update()
        redone = capture("REDO")
        if redone["layer_hash"] != initial["layer_hash"]:
            result["invariant_failures"].append("Redo layer hash mismatch")
            dump()
        # A visible or protected-domain mismatch makes subsequent lifecycle
        # operations ambiguous. Keep the failure; do not exercise more writes.
        require(redone["positions_hash"] == initial["positions_hash"],
                "Redo surface hash mismatch")
        for field in ("colors_hash", "base_color_hash", "mask_hash", "face_sets_hash",
                      "hidden_samples", "sample_count", "level", "master_level"):
            require(redone[field] == initial[field], "Redo changed " + field)
        # When only the raw layer hash differs, collect downstream evidence
        # against the actual post-Redo state, never waive the earlier failure.
        result["cycle_baseline"] = "REDO"
        # Level changes must not rewrite persistent fine layer data.
        mod().sculpt_levels = LEVEL - 1
        bpy.context.view_layer.update()
        require(mod().sculpt_levels == LEVEL - 1, "Coarse level rejected")
        fingerprint("LIFECYCLE_COARSE", capture_surface=True)
        mod().sculpt_levels = LEVEL
        bpy.context.view_layer.update()
        require(mod().sculpt_levels == LEVEL, "Fine level rejected")
        restored = capture("FINE")
        if restored["layer_hash"] != redone["layer_hash"]:
            result["invariant_failures"].append("Level cycle changed layer hash")
            dump()
        if restored["positions_hash"] != redone["positions_hash"]:
            result["invariant_failures"].append("Level cycle changed surface hash")
            dump()
        active = mod().active_sculpt_layer_index
        strength = mod().sculpt_layers[active].strength
        alternate = -0.5 if strength != -0.5 else 0.75
        result["weight_timings"] = []
        def change_weight(value):
            setter_ms = timed(lambda: setattr(mod().sculpt_layers[active], "strength", value),
                              "Strength setter")
            update_ms = timed(bpy.context.view_layer.update, "Strength dependency update")
            require(mod().sculpt_layers[active].strength == value, "Strength rejected")
            result["weight_timings"].append(dict(value=value, setter_ms=setter_ms, update_ms=update_ms))
            dump()
        change_weight(alternate)
        changed = capture("WEIGHT_CHANGED")
        require(changed["positions_hash"] != restored["positions_hash"], "Weight had no effect")
        change_weight(strength)
        end = capture("WEIGHT_RESTORED")
        if end["layer_hash"] != restored["layer_hash"]:
            result["invariant_failures"].append("Weight cycle changed layer hash")
        if end["positions_hash"] != restored["positions_hash"]:
            result["invariant_failures"].append("Weight cycle changed surface hash")
        dump()
        strength_policy = os.environ.get("BLENDER_SCULPT_STRENGTH_RECONSTRUCT_PERF04")
        result["strength_policy_requested"] = (
            "RECONSTRUCT" if strength_policy == "1" else
            "DIRECT_CONTROL" if strength_policy == "0" else "BINARY_DEFAULT")
        if strength_policy != "0":
            # Distinguish the first reconstruction from subsequent cycles.
            # Do not waive any discrepancy with the original Fine state.
            require(end["layer_hash"] == restored["layer_hash"], "Unsafe Strength payload change")
            change_weight(alternate)
            again = capture("WEIGHT_CHANGED_REPEAT")
            change_weight(strength)
            final_weight = capture("WEIGHT_RESTORED_REPEAT")
            for label, first, second in (
                ("alternate", changed, again), ("restored", end, final_weight)):
                for key in ("positions_hash", "layer_hash"):
                    if first[key] != second[key]:
                        result["invariant_failures"].append("Repeat Strength " + label + " changed " + key)
            # Exact binary fractions below the sampler's 1e-6 threshold.
            # The raw layer hash includes Strength, so compare it only after
            # restoring the original value. Grid/L0 evidence is independent.
            change_weight(0.0)
            zero = capture("WEIGHT_ZERO")
            change_weight(2.0 ** -21)
            tiny = capture("WEIGHT_TINY")
            change_weight(-(2.0 ** -21))
            tiny_negative = capture("WEIGHT_TINY_NEGATIVE")
            change_weight(strength)
            threshold_restored = capture("WEIGHT_THRESHOLD_RESTORED")
            for label, row in (("positive inactive", tiny),
                               ("negative inactive", tiny_negative)):
                if zero["positions_hash"] != row["positions_hash"]:
                    result["invariant_failures"].append("Strength " + label + " changed positions")
            for key in ("positions_hash", "layer_hash"):
                if restored[key] != threshold_restored[key]:
                    result["invariant_failures"].append("Strength threshold restored changed " + key)
        for label, row in result["steps"].items():
            for field in ("colors_hash", "base_color_hash", "mask_hash", "face_sets_hash",
                          "hidden_samples", "sample_count", "level", "master_level"):
                require(row[field] == initial[field], label + " changed " + field)
        result["geometry_exact"] = {label: row["positions_hash"] == initial["positions_hash"]
                                    for label, row in result["steps"].items()
                                    if label in ("REDO", "FINE", "WEIGHT_RESTORED")}
        result["cycle_geometry_exact"] = {
            "fine_vs_redo": restored["positions_hash"] == redone["positions_hash"],
            "weight_restored_vs_fine": end["positions_hash"] == restored["positions_hash"]}
        result["result"] = ("FAIL" if result["invariant_failures"]
                            else "COMPLETE_REVIEW_REQUIRED")
    except Exception:
        result.update(result="FAIL", error=traceback.format_exc())
    dump()


def reopen():
    require(RECONSTRUCTION, "Reopen requires numeric reconstruction mode")
    require(Path(bpy.data.filepath).resolve() == FIXTURE.resolve(), "Wrong reopen input")
    require(obj().name == "PERF01_FACTORY" and obj().data.users == 1 and
            not obj().data.shape_keys, "Wrong reopened owner")
    if obj().mode != "SCULPT":
        finished(bpy.ops.object.mode_set(mode="SCULPT"), "reopen Sculpt")
    bpy.context.view_layer.update()
    require(mod().total_levels == LEVEL and len(mod().sculpt_layers) == LAYERS,
            "Reopen layer/layout mismatch")
    REPORT["reopened"] = channels("reopened_channels")
    fingerprint("REOPEN", capture_surface=True)
    if STAGED_LOW_AUDIT:
        mod().sculpt_levels = LEVEL - 1
        bpy.context.view_layer.update()
        require(mod().sculpt_levels == LEVEL - 1, "Coarse level rejected")
        REPORT["coarse"] = channels("reopened_coarse", LEVEL - 1)
        fingerprint("REOPEN_COARSE", capture_surface=True)
        mod().sculpt_levels = LEVEL
        bpy.context.view_layer.update()
        require(mod().sculpt_levels == LEVEL, "Fine level rejected")
        REPORT["fine"] = channels("reopened_fine")
        fingerprint("REOPEN_FINE", capture_surface=True)


def subdiv_trial():
    """Repeated Sculpt entry on a single immutable fixture; no strokes."""
    require(Path(bpy.data.filepath).resolve() == FIXTURE.resolve(), "Wrong Subdiv fixture")
    require(obj().name == "PERF01_FACTORY" and obj().data.users == 1 and
            not obj().data.shape_keys and obj().mode == "OBJECT", "Wrong Subdiv owner/mode")
    require(mod().total_levels == LEVEL and len(mod().sculpt_layers) == LAYERS,
            "Wrong Subdiv layout")
    REPORT["subdiv_cycles"] = []
    REPORT["subdiv_fixture"] = SUBDIV_FIXTURE
    if SUBDIV_FIXTURE == "cube-mask":
        require(len(obj().data.vertices) == 8 and len(obj().data.polygons) == 6,
                "Unexpected cube cage")
        mask = obj().data.attributes.get(".sculpt_mask")
        require(mask is not None and mask.domain == "POINT", "Missing base Mask")
        values = [float(v.value) for v in mask.data]
        require(len(set(values)) > 1, "Nonuniform base Mask not retained")
        REPORT["base_mask_range"] = [min(values), max(values)]
    # Keep entry-only warm samples separate from the level-transition phase.
    for i in range(REPEATS):
        row = dict(index=i)
        row["enter_ms"] = timed(lambda: bpy.ops.object.mode_set(
            "EXEC_DEFAULT", True, mode="SCULPT"), "Subdiv enter Sculpt")
        row["enter_update_ms"] = timed(bpy.context.view_layer.update, "Subdiv enter update")
        if PHASE == "SUBDIV_CHECK":
            row["channels"] = channels("subdiv_enter_" + str(i))
        row["exit_ms"] = timed(lambda: bpy.ops.object.mode_set(
            "EXEC_DEFAULT", True, mode="OBJECT"), "Subdiv exit Sculpt")
        row["exit_update_ms"] = timed(bpy.context.view_layer.update, "Subdiv exit update")
        REPORT["subdiv_cycles"].append(row)
        dump()
    REPORT["subdiv_level_cycles"] = []
    finished(bpy.ops.object.mode_set("EXEC_DEFAULT", True, mode="SCULPT"),
             "Subdiv level-cycle enter")
    bpy.context.view_layer.update()
    for i in range(REPEATS):
        row = dict(index=i)
        if PHASE == "SUBDIV_CHECK":
            row["before"] = channels("subdiv_level_before_" + str(i))
        for name, target in (("coarse", LEVEL - 1), ("fine", LEVEL)):
            row[name + "_setter_ms"] = timed(
                lambda: setattr(mod(), "sculpt_levels", target), "Subdiv level setter")
            row[name + "_update_ms"] = timed(bpy.context.view_layer.update, "Subdiv level update")
            require(mod().sculpt_levels == target and obj().mode == "SCULPT",
                    "Subdiv level transition rejected")
            if PHASE == "SUBDIV_CHECK":
                row[name] = channels("subdiv_level_" + name + "_" + str(i), target)
        REPORT["subdiv_level_cycles"].append(row)
        dump()
    finished(bpy.ops.object.mode_set("EXEC_DEFAULT", True, mode="OBJECT"),
             "Subdiv level-cycle exit")
    bpy.context.view_layer.update()


def execute():
    try:
        actual = bpy.app.build_hash.decode("ascii", "replace")
        require(len(actual) >= 7 and EXPECTED.startswith(actual), "Unexpected embedded build hash")
        REPORT.update(build_hash=actual, level=LEVEL, grid=GRID, layers=LAYERS,
                      brush_requested=BRUSH, fixture=str(FIXTURE))
        window = bpy.context.window
        area = next(a for a in window.screen.areas if a.type == "VIEW_3D")
        region = next(r for r in area.regions if r.type == "WINDOW")
        with bpy.context.temp_override(window=window, area=area, region=region):
            if PHASE == "PREPARE":
                prepare(area, region)
            elif PHASE == "REOPEN":
                reopen()
            elif PHASE in ("SUBDIV_CHECK", "SUBDIV_TIMING"):
                subdiv_trial()
            else:
                require(PHASE in ("CHECK", "TIMING"), "Unknown phase")
                run_trial(area, region)
        REPORT["peak_working_set_bytes"] = peak_rss()
        REPORT["memory_scope"] = "Entire process including startup, fixture and snapshots"
        REPORT["result"] = "COMPLETE_REVIEW_REQUIRED"
        dump()
        print("PERF01_NATIVE_COMPLETE", PHASE, flush=True)
        bpy.ops.wm.quit_blender()
    except Exception:
        REPORT["result"] = "FAIL"
        REPORT["error"] = traceback.format_exc()
        dump()
        print(REPORT["error"], flush=True)
        os._exit(1)
    return None


# Retry startup only: let Blender's event loop finish loading the asset
# library rather than sleeping inside the main-thread callback.
prepare_retry = os.environ.get("BSE_PERF01_PREPARE_RETRY", "")
first_interval = {"1": 8.0, "2": 15.0}.get(prepare_retry, 3.0) if PHASE == "PREPARE" else 3.0
bpy.app.timers.register(execute, first_interval=first_interval)
