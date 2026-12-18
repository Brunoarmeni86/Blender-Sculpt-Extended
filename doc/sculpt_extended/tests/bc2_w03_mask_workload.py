"""Isolated Mask stroke diagnostic, adapted from pinned V17 dense probe."""
import bpy, json, os, sys, time, traceback
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from bc2_w03_fix08_oracle import validated_mask, inversion_report
from mathutils import Quaternion
from bpy_extras import view3d_utils
out = None
timings, state = {}, {}
diagnostic = {}
exports = {}
invariants = ("positions_hash", "colors_hash", "base_color_hash", "layer_hash",
              "sample_count", "level", "master_level", "face_sets_hash")
def finished(result, name):
    if result != {"FINISHED"}:
        raise RuntimeError(f"{name}: {result}")
def timed(name, fn):
    t = time.perf_counter()
    finished(fn(), name)
    timings[name] = (time.perf_counter()-t)*1000
def snapshot(name):
    path = out / (name + ".json")
    finished(bpy.ops.sculpt.polypaint_blur_probe_v01(action="SUMMARY", filepath=str(path)), name)
    raw = json.loads(path.read_text(encoding="utf-8"))
    if raw["sample_count"] <= 0 or raw["level"] <= 0:
        raise RuntimeError("Not a fine Multires surface")
    state[name] = {k: raw[k] for k in invariants + ("mask_hash", "protection_hash", "hidden", "hidden_samples")}
    if name in ("SECOND", "INVERTED", "INVERT_RESTORED"):
        try:
            export_path = out / (name + "_EXPORT.json")
            finished(bpy.ops.sculpt.polypaint_blur_probe_v01(action="EXPORT", filepath=str(export_path)), name + " EXPORT")
            payload = json.loads(export_path.read_text(encoding="utf-8"))
            exports[name] = validated_mask(payload, raw)
            diagnostic.setdefault("exports", {})[name] = {
                "count": len(exports[name]), "native_hash": payload["mask_hash"],
                "retained_hash_matches_live": (
                    payload["multires_hidden_logical_bytes"] == 0
                    and payload["multires_mask_payload_bytes"] == 4 * len(exports[name])
                    and payload["protection_hash"] == payload["mask_hash"]),
                "retained_payload_bytes": payload["multires_mask_payload_bytes"],
                "hidden_logical_bytes": payload["multires_hidden_logical_bytes"],
            }
        except Exception:
            diagnostic.setdefault("export_errors", {})[name] = traceback.format_exc()
    return state[name]
def equal(a,b,keys):
    differences = {k: {"before": a[k], "after": b[k]} for k in keys if a[k] != b[k]}
    if differences:
        raise RuntimeError("Snapshot mismatch: " + json.dumps(differences, sort_keys=True))
def main():
    window = bpy.context.window
    area = next(a for a in window.screen.areas if a.type == "VIEW_3D")
    region = next(r for r in area.regions if r.type == "WINDOW")
    with bpy.context.temp_override(window=window, area=area, region=region):
        ob = bpy.context.active_object
        if not ob or ob.type != "MESH":
            raise RuntimeError("Select the original L7 Multires mesh in the fixture")
        prefs = bpy.context.preferences.edit
        prefs.use_global_undo = True
        prefs.undo_steps = 16
        prefs.undo_memory_limit = 0
        if ob.mode != "SCULPT":
            timed("enter_sculpt", lambda: bpy.ops.object.mode_set("EXEC_DEFAULT", True, mode="SCULPT"))
        finished(bpy.ops.ed.undo_push(message="V17 Dense baseline"), "baseline")
        finished(bpy.ops.wm.tool_set_by_id(name="builtin_brush.mask", space_type="VIEW_3D"), "Mask tool")
        sculpt = bpy.context.tool_settings.sculpt
        brush = sculpt.brush
        if not brush or brush.sculpt_brush_type != "MASK":
            raise RuntimeError("Native Mask brush not active")
        ups = getattr(sculpt, "unified_paint_settings", None)
        if ups is None:
            ups = getattr(bpy.context.tool_settings, "unified_paint_settings", None)
        if ups is not None:
            for prop in ("use_unified_size", "use_unified_strength"):
                if hasattr(ups, prop):
                    setattr(ups, prop, False)
        brush.size = 180
        brush.strength = 0.35
        for axis in ("x", "y", "z"):
            name = "use_mirror_" + axis
            if hasattr(ob.data, name):
                setattr(ob.data, name, False)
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
            direction = (inv.to_3x3() @ view3d_utils.region_2d_to_vector_3d(region, rv3d, mouse)).normalized()
            hit, co, _, _ = ob.ray_cast(origin, direction, depsgraph=dg)
            if not hit:
                raise RuntimeError(f"Raycast miss at dab {i}")
            stroke.append(dict(name="", location=tuple(co), mouse=mouse, mouse_event=mouse,
                               pressure=1.0, size=180.0, time=i * 0.01,
                               is_start=(i == 0), x_tilt=0.0, y_tilt=0.0))
        def dab():
            return bpy.ops.sculpt.brush_stroke("EXEC_DEFAULT", True, stroke=stroke, mode="NORMAL",
                                               ignore_background_click=False)
        # No mask fill before the first stroke. The fixture may already own
        # mask storage: cold_start.log decides whether creation occurred.
        timed("first_mask_stroke", dab)
        first_touch = snapshot("FIRST_TOUCH")
        timed("show_all_initial", lambda: bpy.ops.paint.hide_show_all("EXEC_DEFAULT", True, action="SHOW"))
        timed("clear_mask", lambda: bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT", True, mode="VALUE", value=0.0))
        before = snapshot("BEFORE")
        if before["mask_hash"] != first_touch["mask_hash"] and before["protection_hash"] == first_touch["protection_hash"]:
            raise RuntimeError("Clear Mask changed live values but not retained protection")
        timed("warm_mask_stroke_1", dab)
        first = snapshot("FIRST")
        equal(before, first, invariants)
        if before["mask_hash"] == first["mask_hash"]:
            raise RuntimeError("First warm stroke did not change mask")
        timed("warm_mask_stroke_2", dab)
        second = snapshot("SECOND")
        equal(first, second, invariants)
        if first["mask_hash"] == second["mask_hash"]:
            raise RuntimeError("Second warm stroke did not change mask")
        timed("mask_undo", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
        equal(first, snapshot("UNDONE"), invariants + ("mask_hash", "protection_hash", "hidden"))
        timed("mask_redo", lambda: bpy.ops.ed.redo("EXEC_DEFAULT", True))
        equal(second, snapshot("REDONE"), invariants + ("mask_hash", "protection_hash", "hidden"))
        timed("invert", lambda: bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT", True, mode="INVERT"))
        inverted = snapshot("INVERTED")
        equal(second, inverted, invariants)
        if inverted["mask_hash"] == second["mask_hash"]:
            raise RuntimeError("Inversion had no effect")
        timed("invert_restore", lambda: bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT", True, mode="INVERT"))
        restored = snapshot("INVERT_RESTORED")
        if all(k in exports for k in ("SECOND", "INVERTED", "INVERT_RESTORED")):
            diagnostic["numeric_inversion"] = inversion_report(
                exports["SECOND"], exports["INVERTED"], exports["INVERT_RESTORED"])
        else:
            diagnostic["numeric_inversion"] = {"status": "UNAVAILABLE"}
        strict_keys = invariants + ("mask_hash", "protection_hash", "hidden", "hidden_samples")
        try:
            equal(second, restored, strict_keys)
        except RuntimeError as original:
            # Collect a separate control without weakening the original failed oracle.
            diagnostic["original_failure"] = str(original)
            diagnostic["summary_keys"] = sorted(json.loads(
                (out / "INVERT_RESTORED.json").read_text(encoding="utf-8")))
            diagnostic["scope"] = "exact dyadic control; not numerical parity of arbitrary stroke"
            try:
                timed("inverse_undo_control", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                equal(inverted, snapshot("INVERSE_UNDO_CONTROL"), strict_keys)
                timed("inverse_redo_control", lambda: bpy.ops.ed.redo("EXEC_DEFAULT", True))
                equal(restored, snapshot("INVERSE_REDO_CONTROL"), strict_keys)
                timed("dyadic_fill", lambda: bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT", True, mode="VALUE", value=0.25))
                quarter = snapshot("DYADIC_QUARTER")
                equal(restored, quarter, invariants + ("hidden", "hidden_samples"))
                timed("dyadic_invert", lambda: bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT", True, mode="INVERT"))
                three_quarters = snapshot("DYADIC_INVERTED")
                equal(quarter, three_quarters, invariants + ("hidden", "hidden_samples"))
                if quarter["mask_hash"] == three_quarters["mask_hash"]:
                    raise RuntimeError("dyadic inversion had no effect")
                timed("dyadic_restore", lambda: bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT", True, mode="INVERT"))
                equal(quarter, snapshot("DYADIC_RESTORED"), strict_keys)
                timed("dyadic_undo", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                equal(three_quarters, snapshot("DYADIC_UNDO"), strict_keys)
                timed("dyadic_redo", lambda: bpy.ops.ed.redo("EXEC_DEFAULT", True))
                equal(quarter, snapshot("DYADIC_REDO"), strict_keys)
                diagnostic["status"] = "EXACT_CONTROL_MATCH"
            except Exception:
                diagnostic.update(status="CONTROL_FAIL", error=traceback.format_exc())
            raise original
        return [region.width, region.height]
def execute_case(output):
    global out, timings, state, diagnostic, exports
    out = Path(output)
    out.mkdir(parents=True, exist_ok=True)
    timings, state, diagnostic, exports = {}, {}, {}, {}
    report = {"qualification": False, "build": bpy.app.build_hash.decode(), "state": state, "timings_ms": timings, "inversion_diagnostic": diagnostic}
    try:
        report["resolution"] = main()
        report["status"] = "COMPLETE_REVIEW_REQUIRED"
    except Exception:
        report.update(status="FAIL", error=traceback.format_exc())
    (out / "mask_report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    return report

def execute():
    try:
        execute_case(os.environ["BC2_MASK_OUT"])
    finally:
        bpy.ops.wm.quit_blender()
    return None

if __name__ == "__main__":
    bpy.app.timers.register(execute, first_interval=5.0)

