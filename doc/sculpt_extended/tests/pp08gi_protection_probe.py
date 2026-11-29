"""PP08G native protected Paint/Blur/Smear and two-step Undo/Redo.
Real mask/hide gestures, exact protected RGBA fingerprint when supported.
Disposable process; never saves or changes the input fixture on disk.
"""
import bpy
import json
import os
import traceback
from pathlib import Path
from mathutils import Quaternion
from bpy_extras import view3d_utils

out = Path(os.environ["PP_OUT"])
run = os.environ.get("PP_RUN", "UNDO")
kind = os.environ.get("PP_AUDIT_BRUSH", "PAINT") or "PAINT"
if kind not in {"PAINT", "BLUR", "SMEAR"}:
    raise ValueError(f"Unknown brush {kind}")
out.mkdir(parents=True, exist_ok=True)
keys = ("colors_hash", "base_color_hash", "positions_hash", "mask_hash",
        "face_sets_hash", "layer_hash", "protection_hash", "present", "sample_count",
        "level", "master_level", "nonuniform")

def check_finished(result, label):
    if result != {"FINISHED"}:
        raise RuntimeError(f"{label}: {result}")

def snapshot(label):
    path = out / (run + "_" + label + "_HR.json")
    check_finished(bpy.ops.sculpt.polypaint_blur_probe_v01(
        action="SUMMARY", filepath=str(path)), label)
    return json.loads(path.read_text(encoding="utf-8"))

def fingerprint(data):
    return {key: data[key] for key in keys}

def verify_protection(before, after, phase):
    for key in ("base_color_hash", "positions_hash", "mask_hash", "face_sets_hash",
                "layer_hash", "protection_hash", "hidden", "hr_mask_full_corners",
                "sample_count", "level", "master_level"):
        if before[key] != after[key]:
            raise RuntimeError(f"{phase}: modified invariant {key}")
    if before.get("protection_probe"):
        for key in ("protected_color_hash", "protected_samples", "full_mask_samples",
                    "partial_mask_samples", "hidden_samples"):
            if before[key] != after[key]:
                raise RuntimeError(f"{phase}: modified protected color/coverage {key}")
    if after["budget_aborts"] != before["budget_aborts"]:
        raise RuntimeError(f"{phase}: budget abort")

def main():
    window = bpy.context.window
    area = next(a for a in window.screen.areas if a.type == "VIEW_3D")
    region = next(r for r in area.regions if r.type == "WINDOW")
    with bpy.context.temp_override(window=window, area=area, region=region):
        ob = bpy.context.active_object
        if not ob or ob.type != "MESH":
            raise RuntimeError("Expected the existing HR Multires fixture")
        if ob.mode != "SCULPT":
            check_finished(bpy.ops.object.mode_set(mode="SCULPT"), "Sculpt mode")
        prefs = bpy.context.preferences.edit
        prefs.use_global_undo = True
        prefs.undo_steps = max(prefs.undo_steps, 32)
        prefs.undo_memory_limit = 0
        print(f"[PP07_AUDIT_UNDO] global_undo={prefs.use_global_undo} steps={prefs.undo_steps} memory_limit={prefs.undo_memory_limit} initial_poll={bpy.ops.ed.undo.poll()}", flush=True)
        check_finished(bpy.ops.sculpt.polypaint_blur_probe_v01(action="PAINT"), "Paint brush")
        sculpt = bpy.context.tool_settings.sculpt
        brush = sculpt.brush
        if brush.sculpt_brush_type != "PAINT":
            raise RuntimeError("Paint brush not active")
        ups = getattr(sculpt, "unified_paint_settings", None)
        if ups is None:
            ups = getattr(bpy.context.tool_settings, "unified_paint_settings", None)
        if ups is None:
            raise RuntimeError("Unified paint settings RNA unavailable")
        for prop in ("use_unified_size", "use_unified_strength", "use_unified_color"):
            if hasattr(ups, prop):
                setattr(ups, prop, False)
        brush.size = 180
        brush.strength = 0.5
        brush.flow = 1.0
        brush.density = 1.0
        brush.wet_mix = 0.0
        brush.wet_persistence = 0.0
        brush.color = (0.8, 0.15, 0.05)
        rv3d = area.spaces.active.region_3d
        rv3d.view_perspective = "ORTHO"
        rv3d.view_rotation = Quaternion((1.0, 0.0, 0.0, 0.0))
        rv3d.view_location = ob.location
        rv3d.view_distance = 3.2
        bpy.context.view_layer.update()
        rv3d.update()
        inv = ob.matrix_world.inverted()
        dg = bpy.context.evaluated_depsgraph_get()
        cx, cy = region.width / 2, region.height / 2
        stroke = []
        for i in range(32):
            mouse = (cx - 80 + 160 * i / 31, cy)
            origin = inv @ view3d_utils.region_2d_to_origin_3d(region, rv3d, mouse)
            direction = (inv.to_3x3() @ view3d_utils.region_2d_to_vector_3d(
                region, rv3d, mouse)).normalized()
            hit, co, _, _ = ob.ray_cast(origin, direction, depsgraph=dg)
            if not hit:
                raise RuntimeError(f"Raycast miss at dab {i}")
            stroke.append(dict(name="", location=tuple(co), mouse=mouse, mouse_event=mouse,
                               pressure=1.0, size=180.0, time=i * 0.01,
                               is_start=(i == 0), x_tilt=0.0, y_tilt=0.0))
        # Seed the same local region with a real, Undo-enabled Paint stroke
        # before testing Blur/Smear. This guarantees a color gradient and
        # does not insert synthetic Undo steps. The seed is our BEFORE state.
        check_finished(bpy.ops.sculpt.brush_stroke("EXEC_DEFAULT", True, stroke=stroke, mode="NORMAL",
                       ignore_background_click=False), "Seed Paint stroke")
        if kind == "PAINT":
            brush.color = (0.12, 0.63, 0.8)
        # Native gestures use the same screen projection as the stroke.
        for axis in ("x", "y", "z"):
            name = "use_mirror_" + axis
            if hasattr(ob.data, name):
                setattr(ob.data, name, False)
        check_finished(bpy.ops.paint.hide_show_all("EXEC_DEFAULT", True, action="SHOW"), "Show all")
        check_finished(bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT", True, mode="VALUE", value=0.0), "Clear mask")
        path = out / (run + "_PROTECTION_SETUP.json")
        check_finished(bpy.ops.sculpt.polypaint_blur_probe_v01(action="SUMMARY", filepath=str(path)), "Setup")
        clean = json.loads(path.read_text(encoding="utf-8"))
        def rect(x0, y0, x1, y1):
            box = dict(xmin=int(cx+x0), ymin=int(cy+y0), xmax=int(cx+x1), ymax=int(cy+y1),
                       use_front_faces_only=False)
            if not (0 <= box["xmin"] < box["xmax"] < region.width and
                    0 <= box["ymin"] < box["ymax"] < region.height):
                raise RuntimeError("VIEW_3D too small for protection gesture")
            return box
        check_finished(bpy.ops.paint.mask_box_gesture("EXEC_DEFAULT", True, mode="VALUE", value=1.0,
                       **rect(-90, 12, -20, 66)), "Full mask band")
        check_finished(bpy.ops.paint.mask_box_gesture("EXEC_DEFAULT", True, mode="VALUE", value=0.375,
                       **rect(-10, 12, 58, 66)), "Partial mask band")
        check_finished(bpy.ops.paint.hide_show("EXEC_DEFAULT", True, action="HIDE", area="INSIDE",
                       **rect(20, -66, 90, -12)), "Hidden band")
        bpy.context.view_layer.update()
        rv3d.update()
        if kind != "PAINT":
            check_finished(bpy.ops.sculpt.polypaint_blur_probe_v01(action=kind), f"Activate {kind}")
            brush = bpy.context.tool_settings.sculpt.brush
            if brush.sculpt_brush_type != kind:
                raise RuntimeError(f"Expected {kind} brush")
            brush.size = 180
            brush.strength = 0.5
            if kind == "SMEAR":
                brush.smear_deform_type = "DRAG"
        print(f"[PP07_AUDIT_UNDO] BEFORE brush={kind}", flush=True)
        before = snapshot("BEFORE")
        if not before["hidden"] or before["mask_hash"] == clean["mask_hash"]:
            raise RuntimeError("Protection setup did not create actual hide and mask coverage")
        if before["protection_hash"] == clean["protection_hash"]:
            raise RuntimeError("Persistent protection hash unchanged")
        if before.get("protection_probe"):
            if min(before["full_mask_samples"], before["partial_mask_samples"],
                   before["hidden_samples"], before["protected_samples"]) <= 0:
                raise RuntimeError("Expected actual full, fractional and hidden protection")
            if before["protected_samples"] >= before["sample_count"]:
                raise RuntimeError("No unprotected master samples")
        elif os.environ.get("PP08_REQUIRE_PROTECTION_HASH") == "1":
            raise RuntimeError("Candidate protection fingerprint not enabled")
        check_finished(bpy.ops.sculpt.brush_stroke("EXEC_DEFAULT", True, stroke=stroke, mode="NORMAL",
                       ignore_background_click=False), "First test stroke")
        print(f"[PP07_AUDIT_UNDO] FIRST undo_poll={bpy.ops.ed.undo.poll()}", flush=True)
        first = snapshot("FIRST")
        verify_protection(before, first, "FIRST")
        if first["colors_hash"] == before["colors_hash"]:
            raise RuntimeError("First test stroke did not change colors")
        check_finished(bpy.ops.sculpt.brush_stroke("EXEC_DEFAULT", True, stroke=stroke, mode="NORMAL",
                       ignore_background_click=False), "Second test stroke")
        print(f"[PP07_AUDIT_UNDO] SECOND undo_poll={bpy.ops.ed.undo.poll()}", flush=True)
        second = snapshot("SECOND")
        verify_protection(before, second, "SECOND")
        if second["colors_hash"] == first["colors_hash"]:
            raise RuntimeError("Second test stroke did not change colors")
        if before.get("protection_probe") and second.get("pp08g_seam_delta_samples", 0) <= before.get("pp08g_seam_delta_samples", 0):
            raise RuntimeError("Protected replay did not exercise CCG boundary deltas")
        if second["budget_aborts"] != before["budget_aborts"]:
            raise RuntimeError("Brush aborted")
        if not bpy.ops.ed.undo.poll():
            raise RuntimeError(f"Native Sculpt Undo unavailable after two undo-enabled strokes: window={bpy.context.window is not None} screen={bpy.context.screen is not None} mode={bpy.context.mode}")
        check_finished(bpy.ops.ed.undo("EXEC_DEFAULT", True), "Undo second stroke")
        print("[PP07_AUDIT_UNDO] UNDONE", flush=True)
        undone = snapshot("UNDONE")
        verify_protection(before, undone, "UNDONE")
        if fingerprint(undone) != fingerprint(first):
            raise RuntimeError("Undo differs from first stroke checkpoint")
        if not bpy.ops.ed.undo.poll():
            raise RuntimeError("First stroke Undo unavailable")
        check_finished(bpy.ops.ed.undo("EXEC_DEFAULT", True), "Undo first stroke")
        print("[PP07_AUDIT_UNDO] UNDONE_FIRST", flush=True)
        undone_first = snapshot("UNDONE_FIRST")
        verify_protection(before, undone_first, "UNDONE_FIRST")
        if fingerprint(undone_first) != fingerprint(before):
            raise RuntimeError("Undo first differs from BEFORE checkpoint")
        if not bpy.ops.ed.redo.poll():
            raise RuntimeError("First stroke Redo unavailable")
        check_finished(bpy.ops.ed.redo("EXEC_DEFAULT", True), "Redo first stroke")
        print("[PP07_AUDIT_UNDO] REDONE_FIRST", flush=True)
        redone_first = snapshot("REDONE_FIRST")
        verify_protection(before, redone_first, "REDONE_FIRST")
        if fingerprint(redone_first) != fingerprint(first):
            raise RuntimeError("Redo first differs from first stroke checkpoint")
        if not bpy.ops.ed.redo.poll():
            raise RuntimeError("Native Sculpt Redo unavailable after first Redo")
        check_finished(bpy.ops.ed.redo("EXEC_DEFAULT", True), "Redo second stroke")
        print("[PP07_AUDIT_UNDO] REDONE", flush=True)
        redone = snapshot("REDONE")
        verify_protection(before, redone, "REDONE")
        if fingerprint(redone) != fingerprint(second):
            raise RuntimeError("Redo differs from second stroke checkpoint")
        if kind == "PAINT" and os.environ.get("BLENDER_PP07B_SPARSE_UNDO_V01") == "1":
            if second.get("pp07b_undo_indices", 0) <= before.get("pp07b_undo_indices", 0):
                raise RuntimeError("Sparse Undo route not exercised")
        if kind == "PAINT" and os.environ.get("BLENDER_PP07D_FUSED_V01") == "1":
            if second.get("pp07d_fused_dabs", 0) <= before.get("pp07d_fused_dabs", 0):
                raise RuntimeError("Fused Paint route not exercised")
            if second.get("pp07d_interior_samples", 0) <= before.get("pp07d_interior_samples", 0):
                raise RuntimeError("Resident interior samples not exercised")
        if kind != "PAINT" and os.environ.get("BLENDER_PP07_AUDIT_COMPACT_GRAPH_V01") == "1":
            if second.get("pp07audit_graph_dabs", 0) <= before.get("pp07audit_graph_dabs", 0):
                raise RuntimeError("Compact graph route not exercised")
        report = {"run": run, "brush": kind, "status": "COMPLETE", "build": bpy.app.build_hash.decode(),
                  "before": fingerprint(before), "first": fingerprint(first),
                  "second": fingerprint(second), "undone": fingerprint(undone),
                  "redone": fingerprint(redone),
                  "undone_first": fingerprint(undone_first),
                  "redone_first": fingerprint(redone_first),
                  "protected": bool(before.get("protection_probe")), "protected_samples": before.get("protected_samples"),
                  "hidden_samples": len(before["hidden"]), "full_mask_samples": before.get("full_mask_samples"),
                  "partial_mask_samples": before.get("partial_mask_samples"),
                  "boundary_delta_visits": second.get("pp08g_seam_delta_samples", 0) - before.get("pp08g_seam_delta_samples", 0)}
        (out / (run + "_undo_report.json")).write_text(json.dumps(report), encoding="utf-8")
        print("[PP08G_PROTECTION] PASS", flush=True)

def execute():
    try:
        main()
    except Exception:
        traceback.print_exc()
        import sys
        sys.stderr.flush()
        os._exit(1)
    bpy.ops.wm.quit_blender()
    return None

bpy.app.timers.register(execute, first_interval=5.0)
