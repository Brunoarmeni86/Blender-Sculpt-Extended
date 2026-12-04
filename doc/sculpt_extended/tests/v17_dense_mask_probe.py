"""V17 L7 viewport Mask/Hide probe. Never saves the input file.
Times cover operator execution, not GPU completion; snapshots are untimed.
"""
import bpy
import json
import os
import sys
import time
import traceback
from pathlib import Path
from mathutils import Quaternion
from bpy_extras import view3d_utils

out = Path(os.environ["V17_DENSE_OUT"])
timings = {}
state = {}
oracle = os.environ.get("BLENDER_MULTIRES_FACESETS_ORACLE_T09") == "1"
ccg_oracle = os.environ.get("BLENDER_MULTIRES_CCG_ORACLE_T11") == "1"
category_keys = ("face_sets_hash",)
if oracle:
    category_keys += ("base_face_sets_hash", "retained_face_sets_hash",
                      "retained_face_sets_grid_hashes", "retained_face_sets_present",
                      "retained_face_sets_level", "retained_face_sets_samples",
                      "retained_face_sets_categories")
invariants = ("positions_hash", "colors_hash", "base_color_hash",
              "layer_hash", "sample_count", "level", "master_level") + category_keys

def finished(result, name):
    if result != {"FINISHED"}:
        raise RuntimeError(f"{name}: {result}")

def timed(name, fn):
    print(f"[V17_DENSE_BEGIN] {name}", flush=True)
    t = time.perf_counter()
    finished(fn(), name)
    timings[name] = (time.perf_counter() - t) * 1000
    print(f"[V17_DENSE_TIME] {name} ms={timings[name]:.3f}", flush=True)

def snapshot(name, expected_level=7):
    path = out / (name + "_HR.json")
    finished(bpy.ops.sculpt.polypaint_blur_probe_v01(action="SUMMARY", filepath=str(path)), name)
    data = json.loads(path.read_text(encoding="utf-8"))
    if (data["level"], data["master_level"], data["sample_count"], len(data["present"])) != (expected_level, 7, 6144 * 65 * 65, 6144):
        raise RuntimeError("Not the original L7 fixture")
    if data["hidden_samples"] != len(data["hidden"]):
        raise RuntimeError(f"{name}: hidden_samples differs from visibility list")
    if oracle:
        if data["retained_face_sets_categories_truncated"] or data["retained_face_sets_invalid_ids"]:
            raise RuntimeError(name + ": invalid or truncated retained category inventory")
        if data["retained_face_sets_present"] and (
            data["retained_face_sets_level"] != 7 or
            data["retained_face_sets_samples"] != 6144 * 65 * 65 or
            len(data["retained_face_sets_grid_hashes"]) != 6144):
            raise RuntimeError(name + ": invalid retained Face Set domain")
    state[name] = {k: data[k] for k in invariants + ("mask_hash", "protection_hash", "hidden", "hidden_samples")}
    if oracle:
        for k in ("face_sets_live_protection_probe", "face_sets_protected_samples",
                  "face_sets_protected_hash", "retained_face_sets_dense_grids",
                  "retained_face_sets_protection_valid", "retained_face_sets_protected_grids"):
            state[name][k] = data[k]
    if os.environ.get("BLENDER_MULTIRES_SHARED_AUDIT") == "1":
        owner_keys = ("shared_owner_epoch", "shared_view_epoch", "shared_binding",
                      "shared_descriptor_rejected", "shared_payload_bytes",
                      "shared_descriptor_counts", "shared_materialized_counts",
                      "shared_owner_notifications", "shared_owner_exhausted")
        for k in owner_keys:
            state[name][k] = data[k]
        # An absent legacy binding is recorded, not silently initialized.
        # Native registry is observational and never a cache acceptance gate.
        if (int(data["shared_owner_epoch"]) <= 0 or int(data["shared_view_epoch"]) <= 0 or
                int(data["shared_descriptor_rejected"]) != 0 or data["shared_binding"] == 2 or
                data["shared_owner_exhausted"]):
            raise RuntimeError(name + ": shared owner/storage audit rejected; inspect raw snapshot")
        for k in owner_keys[4:-1]:
            if len(data[k]) != 6 or any(int(v) < 0 for v in data[k]):
                raise RuntimeError(name + ": invalid shared inventory array: " + k)
    if ccg_oracle:
        if not data["ccg_oracle_valid"] or data["ccg_normal_count"] != 6144 * 65 * 65:
            raise RuntimeError(name + ": CCG normals/displacement layout invalid")
        for k in ("ccg_normals_hash", "ccg_normal_count", "retained_displacement_hash",
                  "retained_displacement_count"):
            state[name][k] = data[k]
    return state[name]

def equal(a, b, keys):
    for k in keys:
        if a[k] != b[k]:
            raise RuntimeError(f"State differs: {k}")

# T13 is opt-in. Export only after the existing mixed-history gates.
audit09_case = os.environ.get("T1539_AUDIT09_CASE", "")
if audit09_case not in ("", "layer_refusal"):
    raise RuntimeError("Unknown AUDIT09 fixture")
t13_phase = os.environ.get("T13_PERSISTENCE_PHASE", "")
if t13_phase not in ("", "export", "reopen"):
    raise RuntimeError("Unknown T13 persistence phase")
audit03 = os.environ.get("T153_AUDIT03_MODE", "")
if audit03 not in ("", "repeat", "save", "reopen", "repro", "coverage", "savefault", "undofault"):
    raise RuntimeError("Unknown AUDIT03 mode")
audit03_native_ray = os.environ.get("T153_AUDIT03_NATIVE_RAY") == "1"
audit03_fixed_input = os.environ.get("T153_AUDIT03_FIXED_INPUT") == "1"

def audit03_dump(label):
    if not audit03:
        return
    root = Path(os.environ["T153_AUDIT03_RAW_DIR"])
    root.mkdir(parents=True, exist_ok=True)
    target = root / (label + ".mrgeo")
    if target.exists():
        raise RuntimeError("AUDIT03 refuses to overwrite a raw surface")
    finished(bpy.ops.sculpt.multires_base_fingerprint(
        label=label, include_layer_payloads=True, include_surface=True,
        audit03_dump_path=str(target)), label)
    expected = 40 + 6144 * 65 * 65 * 17
    if not target.is_file() or target.stat().st_size != expected:
        raise RuntimeError("AUDIT03 surface capture incomplete")
    print("AUDIT03_CAPTURE_COMPLETE", label, expected, flush=True)

fix02 = os.environ.get("T1534_CAMPAIGN_FIX02", "")
if fix02 not in ("", "core", "mask", "hide", "combined", "transaction", "persistence", "bench", "repro"):
    raise RuntimeError("Unknown FIX02 module")
fix01 = os.environ.get("T1534_CAMPAIGN_FIX01") == "1" or bool(fix02)
t1536_phase = os.environ.get("T1536_ROUNDTRIP_PHASE", "")
if t1536_phase not in ("", "export", "reopen") or (t1536_phase and t13_phase):
    raise RuntimeError("Invalid isolated T153.6 persistence phase")

def t13_fingerprint(label):
    finished(bpy.ops.sculpt.multires_base_fingerprint(
        label=label, include_layer_payloads=True, include_surface=True), label)

def t13_compare(before, after):
    # Compare persistent summaries separately from evaluated channels.
    # Native geometry storage still requires the separate fingerprint trace.
    persistent = ("base_color_hash", "base_face_sets_hash",
                  "retained_face_sets_hash", "retained_face_sets_grid_hashes",
                  "retained_face_sets_present", "retained_face_sets_level",
                  "retained_face_sets_samples", "retained_face_sets_categories",
                  "layer_hash", "protection_hash")
    evaluated = ("positions_hash", "colors_hash", "mask_hash", "face_sets_hash",
                 "hidden_samples", "hidden", "sample_count", "level", "master_level")
    return {group: [k for k in keys if before[k] != after[k]]
            for group, keys in (("persistent_summaries", persistent),
                                ("evaluated_channels", evaluated))}

def t13_export():
    if not oracle or os.environ.get("BLENDER_MULTIRES_SHARED_AUDIT") != "1":
        raise RuntimeError("T13 requires T09 and shared inventory audit")
    target = out / "T13_roundtrip.blend"
    if target.exists() or target.resolve() == Path(bpy.data.filepath).resolve():
        raise RuntimeError("T13 refuses to overwrite a file")
    before = snapshot("T13_BEFORE_SAVE")
    t13_fingerprint("t13_before_save")
    finished(bpy.ops.wm.save_as_mainfile(filepath=str(target), copy=True,
                                       check_existing=False), "T13 save copy")
    if not target.is_file() or target.stat().st_size == 0:
        raise RuntimeError("T13 save missing")
    after = snapshot("T13_AFTER_SAVE")
    t13_fingerprint("t13_after_save")
    diff = t13_compare(before, after)
    (out / "t13_export.json").write_text(json.dumps({
        "build_hash": bpy.app.build_hash.decode("ascii", "replace"),
        "object": bpy.context.active_object.name,
        "saved_file": str(target.resolve()), "differences": diff
    }, indent=2), encoding="utf-8")
    print("T13_EXPORT_COMPLETE", json.dumps(diff), flush=True)

def t13_reopen():
    if not oracle or os.environ.get("BLENDER_MULTIRES_SHARED_AUDIT") != "1":
        raise RuntimeError("T13 reopen requires T09 and shared inventory audit")
    export = Path(os.environ["T13_EXPORT_DIR"]).resolve()
    meta = json.loads((export / "t13_export.json").read_text(encoding="utf-8"))
    if Path(bpy.data.filepath).resolve() != Path(meta["saved_file"]).resolve():
        raise RuntimeError("T13 wrong reopened file")
    if bpy.app.build_hash.decode("ascii", "replace") != meta["build_hash"]:
        raise RuntimeError("T13 binary build mismatch")
    ob = bpy.context.active_object
    if not ob or ob.name != meta["object"] or ob.type != "MESH":
        raise RuntimeError("T13 wrong active object")
    if ob.mode != "SCULPT":
        finished(bpy.ops.object.mode_set("EXEC_DEFAULT", True, mode="SCULPT"),
                 "T13 reconstruct Sculpt session")
    after = snapshot("T13_REOPEN")
    t13_fingerprint("t13_reopen")
    before = json.loads((export / "T13_BEFORE_SAVE_HR.json").read_text(encoding="utf-8"))
    saved = json.loads((export / "T13_AFTER_SAVE_HR.json").read_text(encoding="utf-8"))
    report = {"save": meta["differences"], "reopen_vs_before_save": t13_compare(before, after),
              "reopen_vs_after_save": t13_compare(saved, after)}
    (out / "t13_reopen.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("T13_ROUNDTRIP_DIFF", json.dumps(report), flush=True)
    if any(fields for comparison in report.values() for fields in comparison.values()):
        raise RuntimeError("T13 exact summary/geometry hash roundtrip differs; inspect report")
    print("T13_ROUNDTRIP_SUMMARY_PASS", flush=True)

def t1536_export():
    target = out / "T1536_roundtrip.blend"
    if target.exists() or target.resolve() == Path(bpy.data.filepath).resolve():
        raise RuntimeError("T153.6 refuses to overwrite a file")
    before = snapshot("T1536_BEFORE_SAVE")
    t13_fingerprint("t1536_before_save")
    if audit03 == "save":
        audit03_dump("BEFORE_SAVE")
    finished(bpy.ops.wm.save_as_mainfile(filepath=str(target), copy=True,
                                       check_existing=False), "T153.6 save copy")
    if not target.is_file() or target.stat().st_size == 0:
        raise RuntimeError("T153.6 save missing")
    after = snapshot("T1536_AFTER_SAVE")
    t13_fingerprint("t1536_after_save")
    if audit03 == "save":
        audit03_dump("AFTER_SAVE")
    diff = t13_compare(before, after)
    if audit03 != "save" and (any(diff.values()) or before["hidden"] != after["hidden"]):
        raise RuntimeError("T153.6 save mutated live state")
    (out / "t1536_export.json").write_text(json.dumps({
        "build_hash": bpy.app.build_hash.decode("ascii", "replace"),
        "object": bpy.context.active_object.name,
        "saved_file": str(target.resolve()), "differences": diff
    }, indent=2), encoding="utf-8")
    if audit03 == "save":
        # Preserve evidence and allow independent reopen even if a numerical
        # discrepancy exists. This is diagnostic, not T1536 acceptance.
        print("AUDIT03_SAVE_CAPTURE_COMPLETE", json.dumps(diff), flush=True)
        if diff["persistent_summaries"] or any(
                k != "positions_hash" for k in diff["evaluated_channels"]):
            raise RuntimeError("AUDIT03 save changed nongeometry state")
    else:
        print("T1536_EXPORT_COMPLETE", flush=True)

def t1536_reopen():
    if not oracle or os.environ.get("BLENDER_MULTIRES_SHARED_AUDIT") != "1":
        raise RuntimeError("T153.6 reopen requires T09 and shared inventory audit")
    export = Path(os.environ["T1536_EXPORT_DIR"]).resolve()
    meta = json.loads((export / "t1536_export.json").read_text(encoding="utf-8"))
    if Path(bpy.data.filepath).resolve() != Path(meta["saved_file"]).resolve():
        raise RuntimeError("T153.6 wrong reopened file")
    if bpy.app.build_hash.decode("ascii", "replace") != meta["build_hash"]:
        raise RuntimeError("T153.6 wrong binary")
    ob = bpy.context.active_object
    if not ob or ob.name != meta["object"] or ob.type != "MESH":
        raise RuntimeError("T153.6 wrong active object")
    if ob.mode != "SCULPT":
        finished(bpy.ops.object.mode_set("EXEC_DEFAULT", True, mode="SCULPT"),
                 "T153.6 reconstruct Sculpt session")
    after = snapshot("T1536_REOPEN")
    t13_fingerprint("t1536_reopen")
    if audit03 == "reopen":
        audit03_dump("REOPEN")
    before = json.loads((export / "T1536_AFTER_SAVE_HR.json").read_text(encoding="utf-8"))
    diff = t13_compare(before, after)
    # Live CCG and a freshly rebuilt CCG are not interchangeable oracles.
    # Require exact cross-route reopened geometry in the campaign validator.
    other = [k for k in diff["evaluated_channels"] if k != "positions_hash"]
    report = {"differences": diff, "nongeometry_match":
              not diff["persistent_summaries"] and not other and before["hidden"] == after["hidden"],
              "reopened_positions_hash": after["positions_hash"]}
    (out / "t1536_reopen.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    if not report["nongeometry_match"]:
        raise RuntimeError("T153.6 reopened nongeometry domains differ")
    print("T1536_REOPEN_COMPLETE", json.dumps(report), flush=True)

def main():
    window = bpy.context.window
    area = next(a for a in window.screen.areas if a.type == "VIEW_3D")
    region = next(r for r in area.regions if r.type == "WINDOW")
    with bpy.context.temp_override(window=window, area=area, region=region):
        if t1536_phase == "reopen":
            t1536_reopen()
            return
        if t1536_phase == "export" and (
                os.environ.get("T12_SHARED_CHANNEL_MATRIX") != "1" or
                (os.environ.get("T15_FOLLOWUP_CASES") != "full" and fix02 != "persistence") or
                os.environ.get("BLENDER_MULTIRES_GEOMETRY_PROBE_T151") != "1"):
            raise RuntimeError("T153.6 export requires the native full followup")
        if t13_phase == "reopen":
            t13_reopen()
            return
        if t13_phase == "export" and os.environ.get("T12_SHARED_CHANNEL_MATRIX") != "1":
            raise RuntimeError("T13 export requires the T12 shared matrix")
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
        if audit09_case == "layer_refusal":
            t13_fingerprint("e2_mask_before")
        timed("warm_mask_stroke_1", dab)
        first = snapshot("FIRST")
        if audit09_case == "layer_refusal":
            t13_fingerprint("e2_mask_after")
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
        box = dict(xmin=int(cx-70), ymin=int(cy-45), xmax=int(cx+70), ymax=int(cy+45),
                   use_front_faces_only=False)
        if not (0 <= box["xmin"] < box["xmax"] < region.width and
                0 <= box["ymin"] < box["ymax"] < region.height):
            raise RuntimeError("Viewport too small for hide gesture")
        timed("hide_box", lambda: bpy.ops.paint.hide_show("EXEC_DEFAULT", True,
                                                           action="HIDE", area="Inside", **box))
        hidden = snapshot("HIDDEN")
        equal(second, hidden, invariants + ("mask_hash",))
        if not hidden["hidden"] or hidden["protection_hash"] == second["protection_hash"]:
            raise RuntimeError("Hide gesture did not change protection")
        timed("hide_undo", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
        equal(second, snapshot("HIDE_UNDONE"), invariants + ("mask_hash", "protection_hash", "hidden"))
        timed("hide_redo", lambda: bpy.ops.ed.redo("EXEC_DEFAULT", True))
        equal(hidden, snapshot("HIDE_REDONE"), invariants + ("mask_hash", "protection_hash", "hidden"))
        timed("show_all", lambda: bpy.ops.paint.hide_show_all("EXEC_DEFAULT", True, action="SHOW"))
        equal(second, snapshot("SHOWN"), invariants + ("mask_hash", "protection_hash", "hidden"))
        if os.environ.get("T09_DENSE_FACESET_PROBE") == "1":
            # Use the same real L7 surface and view as the accepted Mask/Hide
            # probe. Prime the HR master before recording the Undo baseline.
            timed("faceset_clear_mask", lambda: bpy.ops.paint.mask_flood_fill(
                "EXEC_DEFAULT", True, mode="VALUE", value=0.0))
            finished(bpy.ops.wm.tool_set_by_id(name="builtin_brush.draw_face_sets",
                                               space_type="VIEW_3D"), "Face Set tool")
            face_brush = bpy.context.tool_settings.sculpt.brush
            if not face_brush or face_brush.sculpt_brush_type != "DRAW_FACE_SETS":
                raise RuntimeError("Native Draw Face Sets brush not active")
            face_brush.size = 55
            face_brush.strength = 1.0
            face_brush.falloff_shape = "SPHERE"
            face_brush.stroke_method = "SPACE"
            if hasattr(face_brush, "use_frontface"):
                face_brush.use_frontface = True
            sparse_stroke = [dict(stroke[i], size=55.0, is_start=(i == 0))
                             for i in (0, 10, 20, 31)]
            def face_dab():
                return bpy.ops.sculpt.brush_stroke("EXEC_DEFAULT", True, stroke=sparse_stroke,
                                                   mode="NORMAL", ignore_background_click=False)
            if os.environ.get("BLENDER_MULTIRES_FACESETS_QUAD_WRITE_SHADOW_V18") == "1":
                if not oracle:
                    raise RuntimeError("Quad shadow requires independent category oracle")
                # Isolated suite only: explicitly seed a uniform retained master.
                # This mutates the in-memory fixture, never the input .blend.
                seed_before = snapshot("QUAD_SHADOW_SEED_BEFORE")
                timed("quad_shadow_seed", lambda: bpy.ops.sculpt.multires_face_sets_from_base(
                    "EXEC_DEFAULT", True))
                seed = snapshot("QUAD_SHADOW_SEED")
                equal(seed_before, seed, tuple(k for k in invariants if k not in category_keys) +
                      ("mask_hash", "protection_hash", "hidden", "hidden_samples"))
                if not seed["retained_face_sets_present"] or seed["retained_face_sets_dense_grids"] != 0:
                    raise RuntimeError("Quad shadow seed did not create uniform retained grids")
                print("T12_QUAD_SHADOW_UNIFORM_SEED_PASS", flush=True)
            timed("faceset_prime", face_dab)
            base = snapshot("FACESET_BASE")
            unchanged = tuple(k for k in invariants if k not in category_keys) + (
                "mask_hash", "protection_hash", "hidden", "hidden_samples")
            keys = unchanged + category_keys
            retained_protection_keys = ("retained_face_sets_protection_valid",
                                        "retained_face_sets_protected_grids")
            def check_retained_protection(before_state, after_state, label):
                equal(before_state, after_state, retained_protection_keys)
                if not before_state["retained_face_sets_protection_valid"]:
                    raise RuntimeError(label + ": missing retained protection oracle")
                for grid in before_state["retained_face_sets_protected_grids"]:
                    if before_state["retained_face_sets_grid_hashes"][grid] != after_state["retained_face_sets_grid_hashes"][grid]:
                        raise RuntimeError(label + ": protected retained grid changed: " + str(grid))

            def check_category_edit(before_state, after_state, label, base_changes=False):
                if after_state["face_sets_hash"] == before_state["face_sets_hash"]:
                    raise RuntimeError(label + ": no persistent Face Set change")
                if oracle:
                    if after_state["retained_face_sets_hash"] == before_state["retained_face_sets_hash"]:
                        raise RuntimeError(label + ": retained IDs did not change independently")
                    if (after_state["base_face_sets_hash"] != before_state["base_face_sets_hash"]) != base_changes:
                        raise RuntimeError(label + ": unexpected base category change")
                    changed_grids = sum(a != b for a, b in zip(
                        before_state["retained_face_sets_grid_hashes"],
                        after_state["retained_face_sets_grid_hashes"]))
                    if not changed_grids:
                        raise RuntimeError(label + ": no changed retained grid")
                    if (before_state["level"] < 7 and
                        os.environ.get("BLENDER_MULTIRES_FACESETS_SAFE_WRITES_V18") == "1"):
                        check_retained_protection(before_state, after_state, label)
                    print("T09_ORACLE_EDIT", label, "changed_grids", changed_grids, flush=True)
            def verify_edit(label, before_state, operation):
                timed(label, operation)
                after = snapshot(label.upper())
                equal(before_state, after, unchanged)
                check_category_edit(before_state, after, label)
                timed(label + "_undo", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                equal(before_state, snapshot(label.upper() + "_UNDONE"), keys)
                timed(label + "_redo", lambda: bpy.ops.ed.redo("EXEC_DEFAULT", True))
                equal(after, snapshot(label.upper() + "_REDONE"), keys)
                return after
            cell_pick = os.environ.get("BLENDER_MULTIRES_FACESETS_CELL_PICK_T10") == "1"
            def audit_cells(level, label):
                if not cell_pick:
                    return
                before_pick = snapshot(label + "_BEFORE", expected_level=level)
                scene = bpy.context.scene
                selected = getattr(scene, "facesets_rc2_id", None)
                audit = bpy.ops.sculpt.multires_face_sets_hr_pick
                accepted = 0
                for index in (0, 4, 8, 12, 16, 20, 24, 28, 31):
                    x, y = stroke[index]["mouse"]
                    result = audit("EXEC_DEFAULT", False, audit_cell=True,
                                   mouse_x=int(x), mouse_y=int(y))
                    if result == {"FINISHED"}:
                        accepted += 1
                    elif result != {"CANCELLED"}:
                        raise RuntimeError(label + ": unexpected cell query result")
                outside = audit("EXEC_DEFAULT", False, audit_cell=True, mouse_x=-1, mouse_y=-1)
                if outside != {"CANCELLED"} or accepted == 0:
                    raise RuntimeError(label + ": no valid cells or outside query accepted")
                if getattr(scene, "facesets_rc2_id", None) != selected:
                    raise RuntimeError(label + ": read-only query changed Scene selection")
                equal(before_pick, snapshot(label + "_AFTER", expected_level=level), keys)
                print("T10_NATIVE_CELL_QUERY_PASS level=%d hits=%d" % (level, accepted), flush=True)
            painted = verify_edit("faceset_stroke", base, face_dab)
            boxed = verify_edit("faceset_box", painted, lambda: bpy.ops.sculpt.face_set_box_gesture(
                "EXEC_DEFAULT", True, **dict(box, use_front_faces_only=True)))
            path = [dict(name="", loc=(float(x), float(y)), time=0.01 * i)
                    for i, (x, y) in enumerate(((cx-60, cy-25), (cx+55, cy-35),
                                                 (cx+45, cy+30), (cx-45, cy+40),
                                                 (cx-60, cy-25)))]
            lassoed = verify_edit("faceset_lasso", boxed, lambda: bpy.ops.sculpt.face_set_lasso_gesture(
                "EXEC_DEFAULT", True, path=path, use_front_faces_only=True))
            last = verify_edit("faceset_line", lassoed, lambda: bpy.ops.sculpt.face_set_line_gesture(
                "EXEC_DEFAULT", True, xstart=int(cx-60), ystart=int(cy),
                xend=int(cx+60), yend=int(cy), flip=False,
                use_limit_to_segment=True, use_front_faces_only=False))
            audit_cells(7, "T10_CELL_L7")
            stress = int(os.environ.get("T09_FACESET_STRESS_REPEATS", "0"))
            if not 0 <= stress <= 20:
                raise RuntimeError("Invalid stress repeat count")
            for i in range(stress):
                last = verify_edit("faceset_stress_%02d" % i, last, face_dab)
            if stress:
                print("T09_FACESET_STRESS_PASS", stress, flush=True)
            if os.environ.get("T09_FACESET_PROTECTION_MATRIX") == "1":
                if not oracle or os.environ.get("BLENDER_MULTIRES_FACESETS_SAFE_WRITES_V18") != "1":
                    raise RuntimeError("Protection matrix requires oracle and SafeWrites")
                protect_keys = ("face_sets_live_protection_probe", "face_sets_protected_samples",
                                "face_sets_protected_hash")
                modes = ("GROW", "SHRINK", "SMOOTH_BOUNDARY_HR")
                active_ids = sorted(last["retained_face_sets_categories"], reverse=True)
                def boundary(mode, active_id):
                    return bpy.ops.sculpt.face_set_edit(
                        "EXEC_DEFAULT", True, mode=mode, active_face_set=active_id,
                        boundary_steps=1, modify_hidden=False)
                def fill(value):
                    return bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT", True, mode="VALUE", value=value)
                timed("protected_full_mask", lambda: fill(1.0))
                full = snapshot("PROTECTED_FULL")
                equal(last, full, invariants)
                if (not full["face_sets_live_protection_probe"] or
                    full["face_sets_protected_samples"] != full["sample_count"]):
                    raise RuntimeError("Full-mask oracle did not cover all retained samples")
                for mode in modes:
                    label = "protected_full_" + mode.lower()
                    timed(label, lambda: boundary(mode, active_ids[0]))
                    equal(full, snapshot(label.upper()), keys + protect_keys)
                timed("protected_clear_full", lambda: fill(0.0))
                cleared = snapshot("PROTECTED_CLEAR_FULL")
                equal(last, cleared, keys)
                partial_box = dict(box, xmax=int(cx), use_front_faces_only=True)
                timed("protected_partial_mask", lambda: bpy.ops.paint.mask_box_gesture(
                    "EXEC_DEFAULT", True, mode="VALUE", value=0.5, **partial_box))
                partial = snapshot("PROTECTED_PARTIAL")
                equal(last, partial, invariants)
                if not (0 < partial["face_sets_protected_samples"] < partial["sample_count"]):
                    raise RuntimeError("Partial-mask oracle did not establish mixed protection")
                if not partial["face_sets_live_protection_probe"]:
                    raise RuntimeError("Missing exact-level protection oracle")
                for mode in modes:
                    label = "protected_partial_" + mode.lower()
                    for active_id in active_ids:
                        print("T09_PROTECTION_TRY", mode, active_id, flush=True)
                        finished(boundary(mode, active_id), label)
                        after = snapshot(label.upper() + "_" + str(active_id))
                        equal(partial, after, unchanged + protect_keys)
                        if after["face_sets_hash"] == partial["face_sets_hash"]:
                            continue
                        check_category_edit(partial, after, label)
                        timed(label + "_undo", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                        equal(partial, snapshot(label.upper() + "_UNDONE"), keys + protect_keys)
                        timed(label + "_redo", lambda: bpy.ops.ed.redo("EXEC_DEFAULT", True))
                        equal(after, snapshot(label.upper() + "_REDONE"), keys + protect_keys)
                        timed(label + "_reset", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                        equal(partial, snapshot(label.upper() + "_RESET"), keys + protect_keys)
                        break
                    else:
                        raise RuntimeError(label + ": fixture did not exercise a nontrivial protected edit")
                timed("protected_clear_partial", lambda: fill(0.0))
                equal(last, snapshot("PROTECTED_CLEAR_PARTIAL"), keys)
                print("T09_PROTECTED_BOUNDARY_PASS", flush=True)
            def set_level(level):
                finished(bpy.ops.object.mode_set("EXEC_DEFAULT", True, mode="OBJECT"), "exit sculpt")
                obj = bpy.context.active_object
                mod = next(m for m in obj.modifiers if m.type == "MULTIRES")
                mod.sculpt_levels = level
                bpy.context.view_layer.update()
                finished(bpy.ops.object.mode_set("EXEC_DEFAULT", True, mode="SCULPT"), "enter sculpt")
                bpy.context.view_layer.update()
                rv3d.update()
            if os.environ.get("BLENDER_MULTIRES_FACESETS_COARSE_EDIT_T09") == "1":
                top_before = snapshot("COARSE_TOP_BEFORE")
                set_level(3)
                current = snapshot("COARSE_L3_BEFORE", expected_level=3)
                equal(current, top_before, category_keys)
                audit_cells(3, "T10_CELL_L3")
                # HR brush and gestures deliberately leave the base attribute
                # unchanged. This fixed fixture starts at base ID 1 and the
                # two strokes plus Box/Lasso/Line create five new categories.
                # Probe those candidates as well as actual base IDs; do not
                # assume that every candidate survives the last gesture.
                base_ids = {v.value for v in bpy.context.object.data.attributes[".sculpt_face_set"].data
                            if v.value > 0}
                base_max = max(base_ids, default=1)
                active_ids = sorted(
                    set(current["retained_face_sets_categories"]) | base_ids if oracle else
                    base_ids | set(range(base_max + 1, base_max + 6)), reverse=True)
                print("T09_COARSE_CANDIDATES", active_ids, flush=True)
                finished(bpy.ops.ed.undo_push(message="T09 coarse boundary baseline"), "coarse baseline")
                # Smooth the actual painted boundary before Grow/Shrink can
                # erase the irregular feature needed by this regression.
                for mode in ("SMOOTH_BOUNDARY_HR", "GROW", "SHRINK"):
                    label = "coarse_" + mode.lower()
                    changed = False
                    for active_id in active_ids:
                        print("T09_COARSE_TRY", mode, active_id, flush=True)
                        t = time.perf_counter()
                        try:
                            result = bpy.ops.sculpt.face_set_edit("EXEC_DEFAULT", True, mode=mode,
                                                                   active_face_set=active_id, boundary_steps=1,
                                                                   modify_hidden=False)
                        except RuntimeError as exc:
                            if "Choose a Face Set represented at the current level" in str(exc):
                                continue
                            raise
                        elapsed = (time.perf_counter() - t) * 1000
                        if result != {"FINISHED"}:
                            continue
                        after = snapshot(label.upper() + "_" + str(active_id), expected_level=3)
                        equal(current, after, unchanged)
                        if after["face_sets_hash"] == current["face_sets_hash"]:
                            continue
                        check_category_edit(current, after, label)
                        timings[label] = elapsed
                        print(f"[V17_DENSE_TIME] {label} ms={elapsed:.3f} active_id={active_id}", flush=True)
                        timed(label + "_undo", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                        equal(current, snapshot(label.upper() + "_UNDONE", expected_level=3), keys)
                        timed(label + "_redo", lambda: bpy.ops.ed.redo("EXEC_DEFAULT", True))
                        equal(after, snapshot(label.upper() + "_REDONE", expected_level=3), keys)
                        current = after
                        changed = True
                        break
                    if not changed:
                        raise RuntimeError(label + ": fixture did not exercise a nontrivial edit")
                set_level(7)
                top_after = snapshot("COARSE_TOP_AFTER")
                equal(top_after, current, category_keys)
                equal(top_before, top_after, unchanged)
                print("T09_COARSE_BOUNDARY_UNDO_REDO_PASS", flush=True)
            if os.environ.get("BLENDER_MULTIRES_FACESETS_L0_MASTER_V18") == "1":
                top_before = snapshot("L0_ROUNDTRIP_TOP_BEFORE")
                timed("l0_enter", lambda: (set_level(0), {"FINISHED"})[1])
                l0_before = snapshot("L0_BEFORE", expected_level=0)
                equal(l0_before, top_before, category_keys)
                finished(bpy.ops.ed.undo_push(message="T09 L0 gesture baseline"), "L0 baseline")
                timed("l0_faceset_box", lambda: bpy.ops.sculpt.face_set_box_gesture(
                    "EXEC_DEFAULT", True, **dict(box, use_front_faces_only=True)))
                l0_after = snapshot("L0_AFTER", expected_level=0)
                equal(l0_before, l0_after, unchanged)
                check_category_edit(l0_before, l0_after, "L0 gesture", base_changes=True)
                timed("l0_faceset_undo", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                equal(l0_before, snapshot("L0_UNDONE", expected_level=0), keys)
                timed("l0_faceset_redo", lambda: bpy.ops.ed.redo("EXEC_DEFAULT", True))
                equal(l0_after, snapshot("L0_REDONE", expected_level=0), keys)
                if os.environ.get("BLENDER_MULTIRES_FACESETS_COARSE_EDIT_T09") == "1":
                    # The L0 gesture establishes a visible base category. Require
                    # a nontrivial boundary edit and exact restoration in both domains.
                    def base_ids():
                        attr = bpy.context.object.data.attributes[".sculpt_face_set"]
                        return tuple(v.value for v in attr.data)
                    from collections import Counter
                    current_base = base_ids()
                    modes = ("SHRINK", "SMOOTH_BOUNDARY_HR", "GROW")
                    # Each operation starts from the same Box state. A Grow
                    # of the dominant ID can consume the whole seed category.
                    counts = Counter(v for v in current_base if v > 0)
                    print("T09_L0_BASE_COUNTS", sorted(counts.items()), flush=True)
                    for mode in modes:
                        label = "l0_boundary_" + mode.lower()
                        changed = False
                        for active_id in sorted(counts, key=lambda v: (counts[v], -v)):
                            if active_id < 1:
                                continue
                            print("T09_L0_TRY", mode, active_id, flush=True)
                            t = time.perf_counter()
                            try:
                                result = bpy.ops.sculpt.face_set_edit(
                                    "EXEC_DEFAULT", True, mode=mode,
                                    active_face_set=active_id, boundary_steps=1,
                                    modify_hidden=False)
                            except RuntimeError as exc:
                                if "Choose an unprotected Face Set represented at L0" in str(exc):
                                    continue
                                raise
                            elapsed = (time.perf_counter() - t) * 1000
                            finished(result, label)
                            after = snapshot(label.upper() + "_" + str(active_id), expected_level=0)
                            equal(l0_after, after, unchanged)
                            after_base = base_ids()
                            if after["face_sets_hash"] == l0_after["face_sets_hash"]:
                                if after_base != current_base:
                                    raise RuntimeError(label + ": changed base without retained master")
                                continue
                            if after_base == current_base:
                                raise RuntimeError(label + ": changed master without base")
                            check_category_edit(l0_after, after, label, base_changes=True)
                            timings[label] = elapsed
                            print(f"[V17_DENSE_TIME] {label} ms={elapsed:.3f} active_id={active_id}", flush=True)
                            timed(label + "_undo", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                            equal(l0_after, snapshot(label.upper() + "_UNDONE", expected_level=0), keys)
                            if base_ids() != current_base:
                                raise RuntimeError(label + ": base Undo differs")
                            timed(label + "_redo", lambda: bpy.ops.ed.redo("EXEC_DEFAULT", True))
                            equal(after, snapshot(label.upper() + "_REDONE", expected_level=0), keys)
                            if base_ids() != after_base:
                                raise RuntimeError(label + ": base Redo differs")
                            if mode != modes[-1]:
                                timed(label + "_reset", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                                equal(l0_after, snapshot(label.upper() + "_RESET", expected_level=0), keys)
                                if base_ids() != current_base:
                                    raise RuntimeError(label + ": independent baseline reset differs")
                            else:
                                # Keep an actual edit for the final L7 roundtrip.
                                l0_after, current_base = after, after_base
                            changed = True
                            break
                        if not changed:
                            raise RuntimeError(label + ": fixture did not exercise a nontrivial edit")
                    print("T09_L0_BOUNDARY_UNDO_REDO_PASS", flush=True)
                timed("l0_return_l7", lambda: (set_level(7), {"FINISHED"})[1])
                top_after = snapshot("L0_ROUNDTRIP_TOP_AFTER")
                equal(top_after, l0_after, category_keys)
                equal(top_before, top_after, unchanged)
                print("T09_L0_HR_ROUNDTRIP_PASS", flush=True)
            if os.environ.get("T09_ALL_LEVEL_ROUNDTRIP") == "1":
                if not oracle:
                    raise RuntimeError("All-level matrix requires independent oracle")
                top = snapshot("LEVEL_MATRIX_TOP_BEFORE")
                retained_keys = category_keys + (
                    "colors_hash", "base_color_hash", "layer_hash",
                    "protection_hash", "sample_count", "master_level")
                # Traversal is read-only. Live position/mask hashes naturally
                # differ at other resolutions; compare full state on L7 return.
                for level in (1, 2, 3, 4, 5, 6, 0, 7):
                    timed("level_matrix_enter_%d" % level,
                          lambda: (set_level(level), {"FINISHED"})[1])
                    sample = snapshot("LEVEL_MATRIX_L%d" % level, expected_level=level)
                    equal(top, sample, retained_keys)
                    if level == 7:
                        equal(top, sample, keys)
                print("T09_ALL_LEVEL_ROUNDTRIP_PASS", flush=True)
            if os.environ.get("T09_RETAINED_PROTECTION_MATRIX") == "1":
                if not oracle or os.environ.get("BLENDER_MULTIRES_FACESETS_SAFE_WRITES_V18") != "1":
                    raise RuntimeError("Retained protection requires independent oracle and SafeWrites")
                if os.environ.get("BLENDER_MULTIRES_FACESETS_L0_MASTER_V18") != "1" or os.environ.get("BLENDER_MULTIRES_FACESETS_COARSE_EDIT_T09") != "1":
                    raise RuntimeError("Retained protection requires L0 and coarse edit routes")
                # Build a mixed protection state at the retained level. Use
                # small, separate screen regions to leave editable boundaries.
                original = snapshot("RETAINED_PROTECTION_ORIGINAL")
                mask_region = dict(box, xmin=int(cx-30), xmax=int(cx-5),
                                   ymin=int(cy-20), ymax=int(cy+20), use_front_faces_only=True)
                hide_region = dict(box, xmin=int(cx+15), xmax=int(cx+40),
                                   ymin=int(cy-20), ymax=int(cy+20), use_front_faces_only=True)
                timed("retained_partial_mask", lambda: bpy.ops.paint.mask_box_gesture(
                    "EXEC_DEFAULT", True, mode="VALUE", value=0.5, **mask_region))
                masked = snapshot("RETAINED_PROTECTION_MASKED")
                equal(original, masked, invariants)
                if original["mask_hash"] == masked["mask_hash"]:
                    raise RuntimeError("Retained partial mask not exercised")
                timed("retained_hide_island", lambda: bpy.ops.paint.hide_show(
                    "EXEC_DEFAULT", True, action="HIDE", area="Inside", **hide_region))
                protected = snapshot("RETAINED_PROTECTION_TOP")
                equal(masked, protected, invariants + ("mask_hash",))
                if not protected["hidden"]:
                    raise RuntimeError("Retained hidden island not exercised")
                protected_grids = protected["retained_face_sets_protected_grids"]
                if not protected["retained_face_sets_protection_valid"] or not 0 < len(protected_grids) < 6144:
                    raise RuntimeError("Expected both protected and editable retained grids")
                print("T09_RETAINED_PROTECTION_GRIDS", len(protected_grids), flush=True)
                persistent = category_keys + retained_protection_keys + (
                    "colors_hash", "base_color_hash", "layer_hash", "protection_hash", "sample_count", "master_level")
                for level in (3, 0):
                    set_level(level)
                    baseline = snapshot("RETAINED_PROTECTION_L%d_BEFORE" % level, expected_level=level)
                    equal(protected, baseline, persistent)
                    finished(bpy.ops.ed.undo_push(message="T09 retained protection baseline"), "retained baseline")
                    if level == 0:
                        candidates = sorted({v.value for v in bpy.context.object.data.attributes[".sculpt_face_set"].data
                                             if v.value > 0}, reverse=True)
                    else:
                        candidates = sorted(baseline["retained_face_sets_categories"], reverse=True)
                    for mode in ("SHRINK", "SMOOTH_BOUNDARY_HR", "GROW"):
                        label = "retained_protection_l%d_%s" % (level, mode.lower())
                        for active_id in candidates:
                            try:
                                result = bpy.ops.sculpt.face_set_edit(
                                    "EXEC_DEFAULT", True, mode=mode, active_face_set=active_id,
                                    boundary_steps=1, modify_hidden=False)
                            except RuntimeError as exc:
                                if ("Choose an unprotected Face Set represented at L0" in str(exc) or
                                    "Choose a Face Set represented at the current level" in str(exc)):
                                    continue
                                raise
                            finished(result, label)
                            after = snapshot(label.upper() + "_" + str(active_id), expected_level=level)
                            equal(baseline, after, unchanged)
                            check_retained_protection(baseline, after, label)
                            if after["face_sets_hash"] == baseline["face_sets_hash"]:
                                continue
                            check_category_edit(baseline, after, label, base_changes=(level == 0))
                            timed(label + "_undo", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                            equal(baseline, snapshot(label.upper() + "_UNDONE", expected_level=level),
                                  keys + retained_protection_keys)
                            timed(label + "_redo", lambda: bpy.ops.ed.redo("EXEC_DEFAULT", True))
                            equal(after, snapshot(label.upper() + "_REDONE", expected_level=level),
                                  keys + retained_protection_keys)
                            timed(label + "_reset", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                            equal(baseline, snapshot(label.upper() + "_RESET", expected_level=level),
                                  keys + retained_protection_keys)
                            break
                        else:
                            raise RuntimeError(label + ": fixture did not exercise an editable boundary")
                    print("T09_RETAINED_PROTECTION_LEVEL_PASS level=%d" % level, flush=True)
                set_level(7)
                equal(protected, snapshot("RETAINED_PROTECTION_RETURN_L7"), keys + retained_protection_keys)
                print("T09_RETAINED_PROTECTION_PASS", flush=True)
            if os.environ.get("T12_SHARED_CHANNEL_MATRIX") == "1":
                if not oracle:
                    raise RuntimeError("Shared channel matrix requires independent category oracle")
                # Isolated mixed sequence: test the native Undo stack across
                # channels, not a series of independent per-tool Undo tests.
                timed("shared_show", lambda: bpy.ops.paint.hide_show_all("EXEC_DEFAULT", True, action="SHOW"))
                timed("shared_clear", lambda: bpy.ops.paint.mask_flood_fill(
                    "EXEC_DEFAULT", True, mode="VALUE", value=0.0))
                finished(bpy.ops.sculpt.polypaint_blur_probe_v01(action="PAINT"), "shared Paint initialization")
                def select_tool(name, kind, size, strength):
                    finished(bpy.ops.wm.tool_set_by_id(name=name, space_type="VIEW_3D"), name)
                    brush = bpy.context.tool_settings.sculpt.brush
                    if not brush or brush.sculpt_brush_type != kind:
                        raise RuntimeError("Unexpected shared brush: " + kind)
                    brush.size = size
                    brush.strength = strength
                    return brush
                def shared_stroke(size, dx=0, dy=0, length=100, trace_label=None):
                    use_native_ray = audit03_native_ray and (
                        audit03 != "repro" or str(trace_label).startswith("J09B_"))
                    obj = bpy.context.active_object
                    inv = obj.matrix_world.inverted()
                    dg = bpy.context.evaluated_depsgraph_get()
                    points = []
                    for i in range(12):
                        mouse = (cx + dx - length/2 + length*i/11, cy + dy)
                        origin = inv @ view3d_utils.region_2d_to_origin_3d(region, rv3d, mouse)
                        direction = (inv.to_3x3() @ view3d_utils.region_2d_to_vector_3d(
                            region, rv3d, mouse)).normalized()
                        hit, co, _, _ = obj.ray_cast(origin, direction, depsgraph=dg)
                        if not hit:
                            raise RuntimeError("Shared matrix stroke missed fixture")
                        points.append(dict(name="", location=tuple(co), mouse=mouse,
                                           mouse_event=mouse, pressure=1.0, size=float(size),
                                           time=i*0.02, is_start=(i == 0), x_tilt=0.0, y_tilt=0.0))
                    if trace_label or audit03:
                        brush = bpy.context.tool_settings.sculpt.brush
                        print("T153_STROKE_CONTEXT", json.dumps({
                            "label": trace_label, "brush": brush.name,
                            "kind": brush.sculpt_brush_type,
                            "size": brush.size, "strength": brush.strength,
                            "stroke_method": str(getattr(brush, "stroke_method", "unknown")),
                            "spacing": getattr(brush, "spacing", None),
                            "auto_smooth_factor": getattr(brush, "auto_smooth_factor", None),
                            "front_faces_only": getattr(brush, "use_frontface", None),
                            "symmetry_x": bool(obj.data.use_mirror_x),
                            "screen_path": [list(p["mouse"]) for p in points],
                            "ray_hits_object_space": [list(p["location"]) for p in points],
                            "ray_hit_source": "object.ray_cast; not native dab contribution",
                            "override_location": use_native_ray,
                            "jitter": getattr(brush, "jitter", None),
                            "jitter_absolute": getattr(brush, "jitter_absolute", None),
                            "use_pressure_size": getattr(brush, "use_pressure_size", None),
                            "use_pressure_strength": getattr(brush, "use_pressure_strength", None),
                            "sculpt_plane": str(getattr(brush, "sculpt_plane", "unknown"))
                        }, sort_keys=True), flush=True)
                    if audit03 and audit03_fixed_input and brush.sculpt_brush_type == "DRAW":
                        # Only deterministic-input variants change these
                        # replay brush parameters; do not disable protection.
                        brush.jitter = 0.0
                        brush.jitter_absolute = 0
                    return bpy.ops.sculpt.brush_stroke("EXEC_DEFAULT", True, stroke=points,
                        mode="NORMAL", ignore_background_click=False,
                        override_location=use_native_ray)
                # Blender's Sculpt keymap activates Draw from Essentials;
                # the generic brush tool is not named builtin_brush.draw.
                finished(bpy.ops.wm.tool_set_by_id(name="builtin.brush", space_type="VIEW_3D"),
                         "shared generic brush tool")
                finished(bpy.ops.brush.asset_activate(
                    asset_library_type="ESSENTIALS",
                    relative_asset_identifier="brushes/essentials_brushes-mesh_sculpt.blend/Brush/Draw"),
                    "shared Draw asset")
                draw = bpy.context.tool_settings.sculpt.brush
                if not draw or draw.sculpt_brush_type != "DRAW":
                    raise RuntimeError("Shared Draw asset did not activate a native DRAW brush")
                draw.size = 55
                draw.strength = 0.2
                print("T12_SHARED_DRAW_ASSET_PASS", draw.name, flush=True)
                finished(bpy.ops.ed.undo_push(message="T12 shared channel baseline"), "shared baseline")
                history = [snapshot("SHARED_BASE")]
                if audit03 == "repeat":
                    audit03_dump("SHARED_BASE")
                def fingerprint(label):
                    # Existing read-only native operator; no flush, no Undo.
                    finished(bpy.ops.sculpt.multires_base_fingerprint(
                        label=label, include_layer_payloads=True, include_surface=True),
                        label)
                def check_step(label, operation, required, permitted):
                    fingerprint(label + "_before")
                    timed(label, operation)
                    fingerprint(label + "_after")
                    after = snapshot(label.upper())
                    before = history[-1]
                    changed = [k for k in keys if before[k] != after[k]]
                    print("T12_SHARED_CHANNEL_DIFF", label, ",".join(changed), flush=True)
                    equal(before, after, tuple(k for k in keys if k not in permitted))
                    if not all(before[k] != after[k] for k in required):
                        raise RuntimeError(label + ": intended channel did not change")
                    history.append(after)
                if audit09_case == "layer_refusal":
                    if not oracle or os.environ.get("BLENDER_MULTIRES_SHARED_AUDIT") != "1":
                        raise RuntimeError("E2 refusal fixture requires owner/category oracles")
                    if audit03 != "coverage":
                        raise RuntimeError("E2 refusal fixture requires isolated coverage mode")
                    obj = bpy.context.active_object
                    mod = next(m for m in obj.modifiers if m.type == "MULTIRES")
                    if len(mod.sculpt_layers):
                        raise RuntimeError("E2 requires original layer-free disposable fixture")
                    finished(bpy.ops.sculpt.multires_layer_add("EXEC_DEFAULT", True), "E2 layer add")
                    bpy.context.view_layer.update()
                    mod.sculpt_layer_recording = True
                    if not mod.sculpt_layer_recording or len(mod.sculpt_layers) != 1:
                        raise RuntimeError("E2 could not establish recording layer")
                    layer = mod.sculpt_layers[mod.active_sculpt_layer_index]
                    if not layer.visible or not layer.strength:
                        raise RuntimeError("E2 active layer not recordable")
                    clean = snapshot("E2_CLEAN")
                    fingerprint("e2_clean")
                    timed("e2_dirty_stroke", lambda: shared_stroke(55, trace_label="E2_REFUSAL"))
                    dirty = snapshot("E2_DIRTY")
                    if dirty["positions_hash"] == clean["positions_hash"]:
                        raise RuntimeError("E2 stroke did not change surface")
                    fingerprint("e2_dirty")
                    metadata = lambda: (bool(mod.sculpt_layer_recording), int(mod.sculpt_levels),
                                        float(layer.strength), bool(layer.visible),
                                        int(mod.active_sculpt_layer_index), len(mod.sculpt_layers))
                    old = metadata()
                    if not old[0] or old[1] != 7:
                        raise RuntimeError("E2 recording/level changed before refusal")
                    fault = "BLENDER_MULTIRES_FLUSH_REFUSE_AUDIT04"
                    if os.environ.get(fault) not in (None, "", "0"):
                        raise RuntimeError("Unexpected prearmed refusal")
                    def refuse_layer_delete():
                        try:
                            result = bpy.ops.sculpt.multires_layer_delete("EXEC_DEFAULT")
                        except RuntimeError as exc:
                            if "pending sculpt data retained" not in str(exc):
                                raise
                        else:
                            if result != {"CANCELLED"}:
                                raise RuntimeError("E2 Layer Delete was not refused")

                    for label, change in (
                            ("weight", lambda: setattr(layer, "strength", old[2]*0.5)),
                            ("visibility", lambda: setattr(layer, "visible", not old[3])),
                            ("level", lambda: setattr(mod, "sculpt_levels", 0)),
                            ("delete", refuse_layer_delete)):
                        print("AUDIT09_E2_BEGIN", label, flush=True)
                        os.environ[fault] = "1"
                        try:
                            change()
                            # Exercise actual scheduled update, not merely setter readback.
                            bpy.context.view_layer.update()
                            if metadata() != old:
                                raise RuntimeError(label + ": refused metadata changed")
                            after = snapshot("E2_REFUSED_" + label.upper())
                            equal(dirty, after, keys + ("shared_owner_epoch", "shared_view_epoch"))
                            fingerprint("e2_refused_" + label)
                        finally:
                            os.environ.pop(fault, None)
                        print("AUDIT09_E2_END", label, flush=True)
                    # The geometry-only T151 probe explicitly rejects layer stacks.
                    # Exercise the actual artist-facing persistent layer writer.
                    finished(bpy.ops.sculpt.multires_layer_commit("EXEC_DEFAULT"),
                             "E2 retry layer publication")
                    fingerprint("e2_retry")
                    after = snapshot("E2_RETRY")
                    equal(dirty, after, tuple(k for k in keys if k != "layer_hash"))
                    if after["layer_hash"] == clean["layer_hash"]:
                        raise RuntimeError("E2 retry did not record layer payload")
                    # No save/reopen here: the separately validated native logs
                    # require pending=1 before/after each refusal and zero after retry.
                    (out/"audit09_e2.json").write_text(json.dumps({
                        "result": "CAPTURED", "build_hash": bpy.app.build_hash.decode("ascii"),
                        "cases": ["weight", "visibility", "level", "delete"],
                        "metadata_unchanged": True, "view_unchanged": True,
                        "retry_surface_unchanged": True, "production_authority": False
                    }, indent=2), encoding="utf-8")
                    print("AUDIT09_E2_CAPTURE_COMPLETE", flush=True)
                    return
                check_step("shared_geometry", lambda: shared_stroke(55, trace_label=(
                           "AUDIT03_SHARED_GEOMETRY" if audit03 else None)),
                           ("positions_hash",), ("positions_hash", "layer_hash"))
                if audit03 == "undofault":
                    before = snapshot("UNDOFAULT_BEFORE")
                    fingerprint("undofault_before")
                    key = "BLENDER_MULTIRES_FLUSH_REFUSE_AUDIT04"
                    old_flag = os.environ.get(key)
                    try:
                        os.environ[key] = "1"
                        finished(bpy.ops.sculpt.multires_undo_refusal_probe_audit04(
                            "EXEC_DEFAULT"), "native MemFile refusal")
                        fingerprint("undofault_after")
                        after = snapshot("UNDOFAULT_AFTER")
                        equal(before, after, invariants + (
                            "mask_hash", "protection_hash", "hidden", "hidden_samples",
                            "shared_owner_epoch", "shared_view_epoch"))
                        print("AUDIT04_UNDOFAULT_COMPLETE", flush=True)
                    finally:
                        if old_flag is None:
                            os.environ.pop(key, None)
                        else:
                            os.environ[key] = old_flag
                    return
                if audit03 == "savefault":
                    # Dedicated disposable fixture. Never overwrite the input.
                    initial_path = bpy.data.filepath
                    before = snapshot("SAVEFAULT_BEFORE")
                    fingerprint("savefault_before")
                    control = os.environ.get("T153_AUDIT04_SAVEFAULT_CONTROL") == "1"
                    key = "BLENDER_MULTIRES_FLUSH_REFUSE_AUDIT04"
                    old_flag = os.environ.get(key)
                    try:
                        if not control:
                            for label, existing in (("fresh", False), ("existing", True)):
                                target = out / ("savefault_" + label + ".blend")
                                if target.exists() or target.resolve() == Path(initial_path).resolve():
                                    raise RuntimeError("Save fault target must be disposable")
                                sentinel = b"AUDIT04 disposable existing target"
                                if existing:
                                    target.write_bytes(sentinel)
                                os.environ[key] = "1"
                                try:
                                    result = bpy.ops.wm.save_as_mainfile(filepath=str(target),
                                        copy=True, check_existing=False)
                                except RuntimeError as exc:
                                    if "Multires sculpt changes could not be published" not in str(exc):
                                        raise
                                    result = {"CANCELLED"}
                                if result != {"CANCELLED"}:
                                    raise RuntimeError("Fault save was not cancelled")
                                if existing:
                                    if target.read_bytes() != sentinel:
                                        raise RuntimeError("Fault save overwrote existing target")
                                elif target.exists():
                                    raise RuntimeError("Fault save created target")
                                if any(out.glob(target.name + "[0-9]*")):
                                    raise RuntimeError("Fault save touched save versions")
                                if bpy.data.filepath != initial_path:
                                    raise RuntimeError("Fault save changed active filepath")
                                fingerprint("savefault_" + label + "_refused")
                                after = snapshot("SAVEFAULT_" + label.upper() + "_REFUSED")
                                equal(before, after, invariants + (
                                    "mask_hash", "protection_hash", "hidden", "hidden_samples"))
                                print("AUDIT04_SAVE_REFUSAL_PASS", label, flush=True)
                        os.environ.pop(key, None)
                        target = out / "savefault_retry.blend"
                        if target.exists() or target.resolve() == Path(initial_path).resolve():
                            raise RuntimeError("Retry target must be disposable")
                        finished(bpy.ops.wm.save_as_mainfile(filepath=str(target),
                            copy=True, check_existing=False), "savefault retry")
                        if not target.is_file() or target.stat().st_size == 0:
                            raise RuntimeError("Successful retry did not save")
                        fingerprint("savefault_after_retry")
                        snapshot("SAVEFAULT_AFTER_RETRY")
                        audit03_dump("SAVEFAULT_AFTER_RETRY")
                        print("AUDIT04_SAVEFAULT_COMPLETE", flush=True)
                    finally:
                        if old_flag is None:
                            os.environ.pop(key, None)
                        else:
                            os.environ[key] = old_flag
                    return
                if audit03 == "repeat":
                    audit03_dump("SHARED_GEOMETRY")
                    print("AUDIT03_REPEAT_COMPLETE", flush=True)
                    return
                finished(bpy.ops.sculpt.polypaint_blur_probe_v01(action="PAINT"), "shared Paint brush")
                paint = bpy.context.tool_settings.sculpt.brush
                if not paint or paint.sculpt_brush_type != "PAINT":
                    raise RuntimeError("Native Paint brush unavailable")
                if ups is not None and hasattr(ups, "use_unified_color"):
                    ups.use_unified_color = False
                paint.size = 95
                paint.strength = 0.5
                paint.flow = 1.0
                paint.density = 1.0
                paint.wet_mix = 0.0
                paint.wet_persistence = 0.0
                paint.color = (0.13, 0.72, 0.31)
                check_step("shared_color", lambda: shared_stroke(95), ("colors_hash",),
                           ("colors_hash", "base_color_hash"))
                select_tool("builtin_brush.mask", "MASK", 70, 0.35)
                check_step("shared_mask", lambda: shared_stroke(70), ("mask_hash",),
                           ("mask_hash", "protection_hash"))
                select_tool("builtin_brush.draw_face_sets", "DRAW_FACE_SETS", 55, 1.0)
                check_step("shared_facesets", lambda: shared_stroke(55),
                           ("retained_face_sets_hash",),
                           tuple(k for k in category_keys if k != "base_face_sets_hash"))
                check_step("shared_visibility", lambda: bpy.ops.paint.hide_show(
                    "EXEC_DEFAULT", True, action="HIDE", area="Inside", **box),
                    ("hidden_samples", "protection_hash"),
                    ("hidden", "hidden_samples", "protection_hash"))
                for i in range(4, -1, -1):
                    timed("shared_undo_%d" % i, lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                    equal(history[i], snapshot("SHARED_UNDO_%d" % i), keys)
                for i in range(1, 6):
                    timed("shared_redo_%d" % i, lambda: bpy.ops.ed.redo("EXEC_DEFAULT", True))
                    equal(history[i], snapshot("SHARED_REDO_%d" % i), keys)
                print("T12_SHARED_STORAGE_INVENTORY_PASS", flush=True)
                print("T12_SHARED_NATIVE_MATRIX_PASS channels=5 undo=5 redo=5", flush=True)
                followup = os.environ.get("T15_FOLLOWUP_CASES", "")
                if followup:
                    if t13_phase or followup not in ("pilot", "full", "clay", "focus"):
                        raise RuntimeError("Invalid isolated T15 followup profile")
                    # Reuse the established mixed-history initialization.
                    # Never save the input fixture or create a layer.
                    # Keep this separate from the original history assertions.
                    prefs.undo_steps = 8
                    native_publish = os.environ.get("BLENDER_MULTIRES_GEOMETRY_PROBE_T151") == "1"
                    if native_publish and not bpy.ops.sculpt.multires_geometry_probe_t151.poll():
                        raise RuntimeError("T15.1 native publication operator unavailable")
                    results = []
                    nongeometry = tuple(k for k in keys if k != "positions_hash")
                    clear_mask_hash = None
                    def activate_geometry(asset, kind, size, strength):
                        finished(bpy.ops.wm.tool_set_by_id(
                            name="builtin.brush", space_type="VIEW_3D"), "geometry tool")
                        finished(bpy.ops.brush.asset_activate(
                            asset_library_type="ESSENTIALS",
                            relative_asset_identifier=(
                                "brushes/essentials_brushes-mesh_sculpt.blend/Brush/" + asset)),
                            asset)
                        brush = bpy.context.tool_settings.sculpt.brush
                        if not brush or brush.sculpt_brush_type != kind:
                            raise RuntimeError("Unexpected geometry brush: " + kind)
                        brush.size = size
                        brush.strength = strength
                        return brush

                    def mirror_x(value):
                        obj = bpy.context.active_object
                        if not hasattr(obj.data, "use_mirror_x"):
                            raise RuntimeError("Native X symmetry property unavailable")
                        obj.data.use_mirror_x = value
                        if bool(obj.data.use_mirror_x) != value:
                            raise RuntimeError("X symmetry readback failed")

                    recovery_campaign = os.environ.get("T1539_RECOVERY_CAMPAIGN") == "1"
                    recovery_control = os.environ.get("T1539_RECOVERY_CAMPAIGN") == "control"
                    recovery_case = os.environ.get("T1539_RECOVERY_CONTROL_CASE", "")
                    if recovery_control and recovery_case not in ("J01B", "J01C"):
                        raise RuntimeError("Missing selected recovery control case")
                    if recovery_campaign and (
                            not native_publish or followup != "pilot" or fix02 != "transaction" or
                            os.environ.get("BLENDER_MULTIRES_REGION_WRITER_T1534") != "VERIFY" or
                            os.environ.get("BLENDER_MULTIRES_RECOVERY_FATAL_FIXTURE_T1539") != "1"):
                        raise RuntimeError("Invalid isolated recovery fixture configuration")

                    def recovery_master(label):
                        root = Path(os.environ["T153_AUDIT03_RAW_DIR"])
                        root.mkdir(parents=True, exist_ok=True)
                        target = root/(label+".mdm")
                        finished(bpy.ops.sculpt.multires_base_fingerprint(
                            label=label, include_layer_payloads=True, include_surface=True,
                            recovery_master_path=str(target)), label)
                        if target.stat().st_size != 32+6144*65*65*12:
                            raise RuntimeError("Incomplete native master capture")

                    def recovery_publish(label, edited):
                        if not recovery_campaign or label not in ("J01B", "J01C"):
                            return
                        # First normal window establishes independent baseline.
                        # Only arm the injected postcondition for this explicit
                        # native publication, not for warmup or brush dabs.
                        recovery_master(label+"_MASTER_BEFORE")
                        key = "BLENDER_MULTIRES_PUBLICATION_FAULT_T1538"
                        os.environ[key] = "after_restore_verify"
                        try:
                            result = bpy.ops.sculpt.multires_geometry_probe_t151("EXEC_DEFAULT")
                        except RuntimeError as exc:
                            if "Diagnostic publication not verified" not in str(exc):
                                raise
                            result = {"CANCELLED"}
                        finally:
                            os.environ.pop(key, None)
                        if result == {"FINISHED"}:
                            print("RECOVERY_CANDIDATE_NOT_ELIGIBLE", label, flush=True)
                            return False
                        if result != {"CANCELLED"}:
                            raise RuntimeError("Unexpected recovery publication status")
                        evidence = Path(os.environ["BLENDER_MULTIRES_RECOVERY_DIR_T1539"])/"evidence.bser"
                        if not evidence.is_file():
                            raise RuntimeError("Refusal without completed BSER evidence")
                        fingerprint("recovery_after_fatal")
                        recovery_master("MASTER_AFTER_FATAL")
                        audit03_dump("RECOVERY_FATAL_SURFACE")
                        equal(edited, snapshot("RECOVERY_AFTER_FATAL"), keys)
                        os.environ["BLENDER_MULTIRES_REGION_WRITER_T1534"] = "OFF"
                        try:
                            retry = bpy.ops.sculpt.multires_geometry_probe_t151("EXEC_DEFAULT")
                        except RuntimeError as exc:
                            if "Diagnostic publication not verified" not in str(exc):
                                raise
                            retry = {"CANCELLED"}
                        if retry != {"CANCELLED"}:
                            raise RuntimeError("Quarantine failed after region route disabled")
                        fingerprint("recovery_after_retry")
                        equal(edited, snapshot("RECOVERY_AFTER_RETRY"), keys)
                        finished(bpy.ops.sculpt.multires_undo_refusal_probe_audit04("EXEC_DEFAULT"),
                                 "quarantined MemFile refusal")
                        fingerprint("recovery_after_undo")
                        equal(edited, snapshot("RECOVERY_AFTER_UNDO"), keys)
                        initial_path = bpy.data.filepath
                        sentinel = b"T1539 disposable existing recovery target"
                        for kind in ("fresh", "existing"):
                            target = out / ("recovery_" + kind + ".blend")
                            if target.exists() or target.resolve() == Path(initial_path).resolve():
                                raise RuntimeError("Non-disposable recovery save target")
                            if kind == "existing":
                                target.write_bytes(sentinel)
                            try:
                                saved = bpy.ops.wm.save_as_mainfile(filepath=str(target),
                                        copy=True, check_existing=False)
                            except RuntimeError as exc:
                                if not any(msg in str(exc) for msg in (
                                        "Multires sculpt changes could not be published",
                                        "Multires recovery required")):
                                    raise
                                saved = {"CANCELLED"}
                            if saved != {"CANCELLED"} or bpy.data.filepath != initial_path:
                                raise RuntimeError("Quarantine save not refused")
                            if kind == "existing":
                                if target.read_bytes() != sentinel:
                                    raise RuntimeError("Existing recovery sentinel overwritten")
                            elif target.exists():
                                raise RuntimeError("Quarantine created a new blend")
                            if any(out.glob(target.name + "[0-9]*")):
                                raise RuntimeError("Quarantine touched save versions")
                            fingerprint("recovery_after_save_" + kind)
                            equal(edited, snapshot("RECOVERY_AFTER_SAVE_" + kind.upper()), keys)
                        (out/"recovery_fixture.json").write_text(json.dumps({
                            "case":label, "production_authority":False, "recovery_authorized":False,
                            "retry_with_writer_off":True, "undo_refused":True,
                            "fresh_and_existing_save_refused":True,
                            "build_hash":bpy.app.build_hash.decode("ascii")
                        }, indent=2),encoding="utf-8")
                        print("RECOVERY_FATAL_COMPLETE", flush=True)
                        # Intentional disposable process termination: no quit
                        # recovery save, no reuse of a quarantined session.
                        sys.stderr.flush()
                        sys.stdout.flush()
                        os._exit(0)

                    def publish(label, before, edited, dx, dy, attempts=None):
                        fingerprint(label + "_before_publish")
                        if recovery_control and label == recovery_case:
                            recovery_master(label+"_MASTER_BEFORE")
                        recovery_already_published = recovery_publish(label, edited) is False
                        if native_publish:
                            # No extra stroke, mask writer or Undo transaction.
                            print("T15_FOLLOWUP_PUBLISH_BEGIN", label, flush=True)
                            if not recovery_already_published:
                                timed(label + "_publish",
                                      lambda: bpy.ops.sculpt.multires_geometry_probe_t151("EXEC_DEFAULT"))
                        else:
                            # Historical zero-strength Mask pilot, retained for A/B.
                            mask = select_tool("builtin_brush.mask", "MASK", 12, 0.0)
                            if mask.strength != 0.0:
                                raise RuntimeError("Mask strength clamped above zero")
                            print("T15_FOLLOWUP_PUBLISH_BEGIN", label, flush=True)
                            timed(label + "_publish", lambda: shared_stroke(12, dx, dy, 8))
                        print("T15_FOLLOWUP_PUBLISH_END", label, flush=True)
                        fingerprint(label + "_after_publish")
                        after = snapshot(label + "_PUBLISHED")
                        changed = [k for k in keys if edited[k] != after[k]]
                        drift = [k for k in nongeometry if before[k] != edited[k]]
                        same_view = all(before[k] == edited[k] == after[k] for k in
                                        ("shared_owner_epoch", "shared_view_epoch"))
                        record = dict(label=label, geometry_changed=(
                            before["positions_hash"] != edited["positions_hash"]),
                            edit_other_domains=drift, publish_changed_fields=changed,
                            same_view=same_view,
                            publish_mode="native_t151" if native_publish else "mask_zero",
                            mask_strength=None if native_publish else 0.0,
                            hidden_samples=before["hidden_samples"],
                            mask_nonzero=(clear_mask_hash is not None and
                                          before["mask_hash"] != clear_mask_hash),
                            symmetry_x=bool(bpy.context.active_object.data.use_mirror_x),
                            retained_face_sets_present=before["retained_face_sets_present"])
                        if fix01:
                            record["stroke_attempts"] = attempts or []
                        results.append(record)
                        (out / "t15_followup.json").write_text(json.dumps({
                            "profile": followup, "build_hash": bpy.app.build_hash.decode("ascii"),
                            "records": results, "native_evidence_required": True,
                            "release_acceptance": False, "fix02_module": fix02
                        }, indent=2), encoding="utf-8")
                        print("T15_FOLLOWUP_RESULT", json.dumps(record, sort_keys=True), flush=True)
                        if native_publish and not record["geometry_changed"]:
                            # A FINISHED native flush with no coordinate change
                            # is not journal coverage. Preserve subsequent tests
                            # only when all other state invariants still hold.
                            print("T153_NO_GEOMETRY_EFFECT", label, flush=True)
                        if native_publish and not same_view:
                            raise RuntimeError(label + ": native publication changed owner/view")
                        if drift:
                            raise RuntimeError(label + ": geometry edit changed other domains")
                        if changed:
                            raise RuntimeError(label + ": attempted publication changed live domains")
                        if recovery_control and label == recovery_case:
                            recovery_master("MASTER_CONTROL_AFTER")
                            audit03_dump("RECOVERY_CONTROL_SURFACE")
                            if os.environ.get("BLENDER_T1539_RECOVERY_EVALUATOR_FIXTURE") == "1":
                                template = Path(os.environ["T153_AUDIT03_RAW_DIR"])/"recovery-template.blend"
                                if template.exists() or template.resolve() == Path(bpy.data.filepath).resolve():
                                    raise RuntimeError("Refuse to overwrite recovery template")
                                finished(bpy.ops.wm.save_as_mainfile(filepath=str(template),copy=True,
                                           check_existing=False), "recovery clean template")
                                fingerprint("recovery_template_saved")
                                saved = snapshot("RECOVERY_TEMPLATE_SAVED")
                                # Save can rebuild a clean CCG; persistent master
                                # bytes and exact replay are separate oracles.
                                audit03_dump("RECOVERY_TEMPLATE_SAVED_SURFACE")
                                recovery_master("MASTER_TEMPLATE_SAVED")
                                equal(after, saved, tuple(k for k in keys if k != "positions_hash"))
                                import hashlib
                                digest = hashlib.sha256()
                                with template.open("rb") as stream:
                                    for chunk in iter(lambda: stream.read(1024*1024), b""):
                                        digest.update(chunk)
                                (out/"recovery_template.json").write_text(json.dumps({
                                    "sha256":digest.hexdigest(),
                                    "build_hash":bpy.app.build_hash.decode("ascii"),
                                    "object":bpy.context.active_object.name,
                                    "case":label, "production_authority":False
                                },indent=2),encoding="utf-8")
                                print("RECOVERY_EVALUATOR_TEMPLATE_COMPLETE", str(template), flush=True)
                            print("RECOVERY_CONTROL_COMPLETE", label, flush=True)
                            sys.stderr.flush()
                            sys.stdout.flush()
                            os._exit(0)
                        return after

                    dab_records = []
                    cold_path = os.environ.get("BLENDER_SCULPT_COLD_START_LOG")
                    def native_dab_trace(label, attempt, repeat_index, start):
                        if not fix02 or not cold_path:
                            return
                        with open(cold_path, "rb") as stream:
                            stream.seek(start)
                            lines = stream.read().decode("utf-8", "replace").splitlines()
                        data = dict(label=label, attempt=attempt, repeat=repeat_index,
                                    native_dabs=sum(" event=DAB " in l for l in lines),
                                    native_start_hits=sum("scope=sculpt.test_start" in l and
                                                          "stage=raycast_over_mesh" in l for l in lines),
                                    cache_init=sum("scope=sculpt.test_start" in l and
                                                   "stage=stroke_cache_init" in l for l in lines),
                                    source="cold_start byte interval; update_step entry, not nonzero factors")
                        dab_records.append(data)
                        (out / "fix02_dabs.json").write_text(json.dumps(dab_records, indent=2),
                                                              encoding="utf-8")
                        print("T1534_FIX02_DAB", json.dumps(data, sort_keys=True), flush=True)

                    def effective_geometry(label, size, dx, dy, length,
                                           asset="Draw", kind="DRAW", repeat=1):
                        # Deterministic retries with unchanged protection and
                        # symmetry settings. No-op attempts cannot count as
                        # successful coverage. Same attempt history required
                        # across VERIFY, OFF and BENCH.
                        candidates = list(dict.fromkeys([
                            (size, dx, dy, length, 0.2),
                            (35, 0, 0, 50, 0.2),
                            (70, -25, 0, 60, 0.2),
                            (20, -25, 0, 30, 0.2),
                            (55, 0, -20, 50, 0.35),
                            (70, -25, 20, 60, 0.35),
                            (100, 0, 0, 100, 0.4)]))
                        if fix02 in ("mask", "hide", "combined"):
                            # All candidate strokes stay near the known active
                            # centre/left, away from the deliberately separate
                            # right-hand protection seed. Do not clear protection.
                            candidates = list(dict.fromkeys([
                                (size, dx, dy, length, 0.2),
                                (35, 0, 0, 50, 0.2),
                                (20, -25, 0, 30, 0.2),
                                (30, -35, -20, 25, 0.3),
                                (35, -20, 20, 35, 0.35)]))
                        before = snapshot(label + "_BEFORE")
                        if audit03 == "repro" and label == "J09B":
                            audit03_dump("J09B_BEFORE")
                        attempts = []
                        for i, (sz, x, y, ln, strength) in enumerate(candidates):
                            activate_geometry(asset, kind, sz, strength)
                            hit = True
                            for j in range(repeat):
                                log_start = (Path(cold_path).stat().st_size
                                             if fix02 and cold_path and Path(cold_path).exists() else 0)
                                try:
                                    timed(label + "_attempt_%d_stroke_%d" % (i, j),
                                          lambda: shared_stroke(sz, x, y, ln,
                                              trace_label=label + "_%d_%d" % (i, j)))
                                except RuntimeError as exc:
                                    if str(exc) != "Shared matrix stroke missed fixture" or j:
                                        raise
                                    hit = False
                                    break
                                finally:
                                    if fix02 and cold_path and Path(cold_path).exists():
                                        native_dab_trace(label, i, j, log_start)
                            edited = snapshot(label + "_ATTEMPT_%02d" % i)
                            equal(before, edited, nongeometry)
                            equal(before, edited, ("shared_owner_epoch", "shared_view_epoch"))
                            changed = before["positions_hash"] != edited["positions_hash"]
                            attempt = dict(size=sz, dx=x, dy=y, length=ln, strength=strength,
                                           ray_path_hit=hit, geometry_changed=changed)
                            attempts.append(attempt)
                            print("T1534_FIX01_ATTEMPT", label, json.dumps(attempt, sort_keys=True),
                                  flush=True)
                            if changed:
                                if not hit:
                                    raise RuntimeError(label + ": geometry changed despite missed path")
                                # The successful attempt's preceding state has
                                # the exact same evaluated fields as the original.
                                edited = snapshot(label + "_EDITED")
                                if audit03 == "repro" and label == "J09B":
                                    audit03_dump("J09B_AFTER")
                                return before, edited, x, y, attempts
                            equal(before, edited, keys)
                        if audit03 == "repro" and label == "J09B":
                            audit03_dump("J09B_AFTER")
                        raise RuntimeError(label + ": all deterministic stroke paths ineffective; protection retained")

                    def geometry_case(label, size=55, dx=0, dy=0, length=100,
                                      asset="Draw", kind="DRAW", repeat=1):
                        print("T15_FOLLOWUP_CASE_BEGIN", label, flush=True)
                        if fix01:
                            before, edited, x, y, attempts = effective_geometry(
                                label, size, dx, dy, length, asset, kind, repeat)
                            after = publish(label, before, edited, x, y, attempts)
                            print("T15_FOLLOWUP_CASE_END", label, flush=True)
                            return after
                        before = snapshot(label + "_BEFORE")
                        activate_geometry(asset, kind, size, 0.2)
                        for i in range(repeat):
                            timed(label + "_stroke_" + str(i),
                                  lambda: shared_stroke(size, dx, dy, length,
                                                        trace_label=label + "_" + str(i)))
                        edited = snapshot(label + "_EDITED")
                        publish(label, before, edited, dx, dy)
                        print("T15_FOLLOWUP_CASE_END", label, flush=True)

                    timed("t15_show_all", lambda: bpy.ops.paint.hide_show_all(
                        "EXEC_DEFAULT", True, action="SHOW"))
                    timed("t15_clear_mask", lambda: bpy.ops.paint.mask_flood_fill(
                        "EXEC_DEFAULT", True, mode="VALUE", value=0.0))
                    mirror_x(False)
                    clear_mask_hash = snapshot("T152_CLEAR_MASK_REFERENCE")["mask_hash"]
                    geometry_case("J01A", size=35, length=50)
                    geometry_case("J01B", size=35, length=50)
                    geometry_case("J01C", size=35, length=50)
                    if recovery_campaign or recovery_control:
                        raise RuntimeError("No eligible native recovery route")
                    if followup in ("full", "clay"):
                        geometry_case("J02", size=20, dx=-25, length=30)
                        geometry_case("J03", size=150, length=100)
                        geometry_case("J04", size=55, repeat=2)
                        # Candidate seam-crossing path. Only native seam
                        # evidence can establish which seams were exercised.
                        geometry_case("J05", size=45, length=150)
                        # Same screen paths, sequential states, not a restored
                        # identical starting surface. Ray hits and brush state
                        # are recorded; reflected dabs need native evidence.
                        for suffix, dx, length in (("", 35, 35), ("_ALT", -25, 30)):
                            mirror_x(False)
                            geometry_case("J06" + suffix + "_OFF", size=40, dx=dx, length=length)
                            mirror_x(True)
                            try:
                                geometry_case("J06" + suffix, size=40, dx=dx, length=length)
                            finally:
                                mirror_x(False)
                        geometry_case("J07A", size=55, asset="Smooth", kind="SMOOTH")
                        geometry_case("J07B", size=55, asset="Clay Strips", kind="CLAY_STRIPS")
                    if fix02 in ("mask", "hide", "combined"):
                        # Isolated protection suite: same initial fixture and
                        # warmup per process. Seed on the right, draw at centre.
                        seed_before = snapshot("FIX02_PROTECTION_BEFORE")
                        patch = dict(box, xmin=int(cx+100), xmax=int(cx+140),
                                     ymin=int(cy-45), ymax=int(cy+45))
                        if patch["xmax"] >= region.width:
                            raise RuntimeError("FIX02 protection patch outside viewport")
                        if fix02 in ("mask", "combined"):
                            timed("fix02_mask_seed", lambda: bpy.ops.paint.mask_box_gesture(
                                "EXEC_DEFAULT", True, mode="VALUE", value=1.0, **patch))
                        if fix02 in ("hide", "combined"):
                            # Keep hidden and masked zones separately nontrivial.
                            hide_patch = dict(patch, ymin=int(cy+12))
                            timed("fix02_hide_seed", lambda: bpy.ops.paint.hide_show(
                                "EXEC_DEFAULT", True, action="HIDE", area="Inside", **hide_patch))
                        seed = snapshot("FIX02_PROTECTION_SEED")
                        equal(seed_before, seed, invariants)
                        if fix02 in ("mask", "combined") and seed["mask_hash"] == clear_mask_hash:
                            raise RuntimeError("FIX02 isolated mask seed ineffective")
                        if fix02 in ("hide", "combined") and not seed["hidden_samples"]:
                            raise RuntimeError("FIX02 isolated hide seed ineffective")
                        for i in range(3):
                            geometry_case("FIX02_PROTECT_%02d" % i, size=35, length=50)
                    if fix02 == "bench":
                        # Same deterministic workload in OFF and BENCH. No
                        # cold_start trace or independent detached audit per dab.
                        for i, (sz, dx, length) in enumerate(((20,-25,30),(35,0,50),
                                                              (55,0,70),(70,-25,60),
                                                              (35,0,50),(20,-25,30))):
                            geometry_case("FIX02_BENCH_%02d" % i, size=sz, dx=dx, length=length)
                    if followup == "full" and fix02 in ("", "repro"):
                        # Restrict Hide to a right-side patch, sculpt on left.
                        hide_patch = dict(box, xmin=int(cx+(60 if fix01 else 25)), xmax=int(cx+70))
                        timed("t15_hide_patch", lambda: bpy.ops.paint.hide_show(
                            "EXEC_DEFAULT", True, action="HIDE", area="Inside", **hide_patch))
                        hidden_seed = snapshot("J08_SEED")
                        if not hidden_seed["hidden_samples"]:
                            raise RuntimeError("J08 did not populate Visibility")
                        geometry_case("J08", size=35 if fix01 else 30,
                                      dx=0 if fix01 else -45, length=50 if fix01 else 30)
                        geometry_case("J08B", size=35 if fix01 else 30,
                                      dx=0 if fix01 else -45, length=50 if fix01 else 30)
                        timed("t15_show_again", lambda: bpy.ops.paint.hide_show_all(
                            "EXEC_DEFAULT", True, action="SHOW"))
                        select_tool("builtin_brush.mask", "MASK", 55, 0.35)
                        before_mask = snapshot("J09_UNMASKED")
                        timed("t15_mask_seed", lambda: shared_stroke(55, 0, 0, 50))
                        masked_seed = snapshot("J09_SEED")
                        if before_mask["mask_hash"] == masked_seed["mask_hash"]:
                            raise RuntimeError("J09 did not populate Mask")
                        geometry_case("J09", size=70, dx=-25, length=60)
                        geometry_case("J09B", size=70, dx=-25, length=60)
                        if fix02 != "repro":
                            # Simultaneously nontrivial Mask and Visibility. The
                            # first publication may reseed after Hide; the next
                            # must observe a real nonzero interval on this view.
                            timed("t152_hide_with_mask", lambda: bpy.ops.paint.hide_show(
                                "EXEC_DEFAULT", True, action="HIDE", area="Inside", **hide_patch))
                            combined = snapshot("J09_COMBINED_SEED")
                            if not combined["hidden_samples"] or combined["mask_hash"] == clear_mask_hash:
                                raise RuntimeError("J09 combined protection not populated")
                            geometry_case("J09C", size=70 if fix01 else 30,
                                          dx=-25 if fix01 else -45, length=60 if fix01 else 30)
                            geometry_case("J09D", size=70 if fix01 else 30,
                                          dx=-25 if fix01 else -45, length=60 if fix01 else 30)
                            timed("t152_show_for_undo", lambda: bpy.ops.paint.hide_show_all(
                                "EXEC_DEFAULT", True, action="SHOW"))
                            # Preserve the nontrivial domains; undo a genuine
                            # geometry edit before branching with a new stroke.
                            if fix01:
                                # Reseed after Show and make a real preceding
                                # publication. The stronger published Undo/Redo
                                # assertion follows below, replacing the redundant
                                # unflushed J10 Undo in this isolated profile only.
                                geometry_case("J10", size=70, dx=-25, length=60)
                                geometry_case("J10B", size=70, dx=-25, length=60)
                            else:
                                undo_base = snapshot("J10_UNDO_BASE")
                                activate_geometry("Draw", "DRAW", 40, 0.2)
                                timed("J10_pre_undo_stroke", lambda: shared_stroke(40, -35, 0, 30))
                                undo_edit = snapshot("J10_UNDO_EDIT")
                                if undo_base["positions_hash"] == undo_edit["positions_hash"]:
                                    raise RuntimeError("J10 pre-Undo stroke did not change geometry")
                                timed("J10_undo", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                                equal(undo_base, snapshot("J10_UNDONE"), keys)
                                geometry_case("J10", size=40, dx=-25, length=30)
                                geometry_case("J10B", size=40, dx=-25, length=30)
                    if followup == "focus":
                        # Independent process, known effective small-path
                        # parameters; never declare symmetry from ray hits alone.
                        geometry_case("J06_OFF", size=20, dx=-25, length=30)
                        mirror_x(True)
                        try:
                            geometry_case("J06", size=20, dx=-25, length=30)
                        finally:
                            mirror_x(False)
                        hide_patch = dict(box, xmin=int(cx+60), xmax=int(cx+70))
                        timed("t153_hide_seed", lambda: bpy.ops.paint.hide_show(
                            "EXEC_DEFAULT", True, action="HIDE", area="Inside", **hide_patch))
                        if not snapshot("J08_SEED")["hidden_samples"]:
                            raise RuntimeError("Focus Hide did not populate Visibility")
                        geometry_case("J08", size=35, length=50)
                        geometry_case("J08B", size=35, length=50)
                        timed("t153_show_again", lambda: bpy.ops.paint.hide_show_all(
                            "EXEC_DEFAULT", True, action="SHOW"))
                        select_tool("builtin_brush.mask", "MASK", 55, 0.35)
                        timed("t153_mask_seed", lambda: shared_stroke(55, 0, 0, 50))
                        if snapshot("J09_SEED")["mask_hash"] == clear_mask_hash:
                            raise RuntimeError("Focus Mask did not populate Mask")
                        geometry_case("J09", size=70, dx=-25, length=60)
                        geometry_case("J09B", size=70, dx=-25, length=60)
                        timed("t153_combined_hide", lambda: bpy.ops.paint.hide_show(
                            "EXEC_DEFAULT", True, action="HIDE", area="Inside", **hide_patch))
                        combined = snapshot("J09_COMBINED_SEED")
                        if not combined["hidden_samples"] or combined["mask_hash"] == clear_mask_hash:
                            raise RuntimeError("Focus combined protection not populated")
                        geometry_case("J09C", size=70, dx=-25, length=60)
                        geometry_case("J09D", size=70, dx=-25, length=60)
                        timed("t153_show_for_undo", lambda: bpy.ops.paint.hide_show_all(
                            "EXEC_DEFAULT", True, action="SHOW"))
                        undo_base = snapshot("J10_UNDO_BASE")
                        activate_geometry("Draw", "DRAW", 70, 0.2)
                        timed("J10_pre_undo_stroke",
                              lambda: shared_stroke(70, -25, 0, 60, trace_label="J10_PRE"))
                        undo_edit = snapshot("J10_UNDO_EDIT")
                        if undo_base["positions_hash"] == undo_edit["positions_hash"]:
                            raise RuntimeError("Focus pre-Undo stroke had no effect")
                        timed("J10_undo", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                        equal(undo_base, snapshot("J10_UNDONE"), keys)
                        geometry_case("J10", size=70, dx=-25, length=60)
                        geometry_case("J10B", size=70, dx=-25, length=60)
                    if t1536_phase == "export":
                        # Check the Undo stack AFTER a genuine explicit geometry
                        # publication, not merely after an unflushed stroke.
                        if fix01:
                            undo_base, undo_edit, x, y, attempts = effective_geometry(
                                "T1536_UNDO", 70, -25, 0, 60)
                            undo_published = publish(
                                "T1536_UNDO", undo_base, undo_edit, x, y, attempts)
                        else:
                            undo_base = snapshot("T1536_UNDO_BASE")
                            activate_geometry("Draw", "DRAW", 70, 0.2)
                            timed("T1536_undo_stroke",
                                  lambda: shared_stroke(70, -25, 0, 60, trace_label="T1536_UNDO"))
                            undo_edit = snapshot("T1536_UNDO_EDIT")
                            if undo_base["positions_hash"] == undo_edit["positions_hash"]:
                                raise RuntimeError("T153.6 Undo seed had no geometry effect")
                            undo_published = publish("T1536_UNDO", undo_base, undo_edit, -25, 0)
                        timed("T1536_undo", lambda: bpy.ops.ed.undo("EXEC_DEFAULT", True))
                        equal(undo_base, snapshot("T1536_UNDONE"), keys)
                        timed("T1536_redo", lambda: bpy.ops.ed.redo("EXEC_DEFAULT", True))
                        equal(undo_published, snapshot("T1536_REDONE"), keys)
                        print("T1536_UNDO_REDO_PASS", flush=True)
                        # Repeated actual publications on the restored view.
                        for i in range(4):
                            geometry_case("T1536_CUM_%02d" % i, size=35, length=50)
                            if not results[-1]["geometry_changed"]:
                                raise RuntimeError("T153.6 cumulative stroke had no effect")
                        print("T1536_CUMULATIVE_PASS publications=4", flush=True)
                    if native_publish:
                        # Clean geometry must be rejected before the flush. No
                        # synthetic dirty flags or layer setup in this test.
                        negative_before = snapshot("T151_CLEAN_REJECT_BEFORE")
                        fingerprint("T151_clean_reject_before")
                        result = bpy.ops.sculpt.multires_geometry_probe_t151("EXEC_DEFAULT")
                        if result != {"CANCELLED"}:
                            raise RuntimeError("T15.1 clean geometry should be rejected")
                        fingerprint("T151_clean_reject_after")
                        negative_after = snapshot("T151_CLEAN_REJECT_AFTER")
                        equal(negative_before, negative_after, keys + (
                            "shared_owner_epoch", "shared_view_epoch", "shared_owner_notifications"))
                        print("T151_CLEAN_REJECTION_PASS", flush=True)
                    if os.environ.get("T153_AUDIT04_PARALLEL_PAIR") == "1":
                        fingerprint("parallel_shadow_final")
                        audit03_dump("PARALLEL_SHADOW_FINAL")
                    print("T15_FOLLOWUP_COMPLETE", followup, len(results), flush=True)
                    dependency_case = os.environ.get("T1532_DEPENDENCY_CASE", "")
                    if dependency_case:
                        if (followup != "pilot" or not native_publish or
                                os.environ.get("BLENDER_MULTIRES_JOURNAL_BASELINE_T15") == "1"):
                            raise RuntimeError("Dependency probe requires isolated pilot, baseline off")
                        mode = int(dependency_case)
                        if mode not in (0, 1, 2, 3):
                            raise RuntimeError("Invalid dependency case")
                        if not bpy.ops.sculpt.multires_dependency_probe_t1532.poll():
                            raise RuntimeError("Native dependency probe unavailable")
                        print("T1532_DEPENDENCY_BEGIN", mode, flush=True)
                        before_dependency = snapshot("T1532_BEFORE")
                        fingerprint("T1532_before")
                        timed("t1532_dependency", lambda: bpy.ops.sculpt.multires_dependency_probe_t1532(
                            "EXEC_DEFAULT", test_case=mode))
                        fingerprint("T1532_after")
                        after_dependency = snapshot("T1532_AFTER")
                        allowed = ("positions_hash", "mask_hash", "protection_hash")
                        equal(before_dependency, after_dependency, tuple(
                            k for k in keys if k not in allowed))
                        equal(before_dependency, after_dependency, (
                            "shared_owner_epoch", "shared_view_epoch"))
                        if mode != 1 and before_dependency["positions_hash"] == after_dependency["positions_hash"]:
                            raise RuntimeError("Dependency geometry seed missing")
                        if mode != 0 and before_dependency["mask_hash"] == after_dependency["mask_hash"]:
                            raise RuntimeError("Dependency mask seed missing")
                        print("T1532_DEPENDENCY_COMPLETE", mode, flush=True)
                if t1536_phase == "export":
                    t1536_export()
                if t13_phase == "export":
                    t13_export()
            if oracle:
                print("T09_INDEPENDENT_ORACLE_PASS", flush=True)
            print("T09_DENSE_FACESET_GESTURES_PASS", flush=True)
            print("T09_DENSE_FACESET_PASS", flush=True)
        # Capture runtime identity in the tested process, not an earlier
        # --version process which could load a different configuration.
        import gpu
        gpu_identity = {}
        for name in ("backend_type_get", "device_type_get", "vendor_get", "renderer_get", "version_get"):
            getter = getattr(gpu.platform, name, None)
            try:
                gpu_identity[name] = str(getter()) if getter else "UNAVAILABLE"
            except Exception:
                gpu_identity[name] = "UNAVAILABLE"
        (out / "dense_report.json").write_text(json.dumps({
            "build_hash": bpy.app.build_hash.decode("ascii", "replace"),
            "build_branch": bpy.app.build_branch.decode("ascii", "replace"),
            "blender_version": bpy.app.version_string,
            "gpu_identity": gpu_identity,
            "timings_ms": timings, "state": state,
            "direct_mask": os.environ.get("BLENDER_MULTIRES_MASK_DIRECT_V01"),
            "resolution": [region.width, region.height]
        }, indent=2), encoding="utf-8")
        if ccg_oracle:
            ccg_keys = ("ccg_normals_hash", "ccg_normal_count", "retained_displacement_hash",
                        "retained_displacement_count")
            # At equal geometry, Mask/Hide should not change displacement.
            # Normals may be evaluated lazily before FIRST_TOUCH, so compare
            # corresponding states across A/B, rather than all in-run phases.
            for sample in state.values():
                equal(state["FIRST_TOUCH"], sample, ccg_keys[2:])
            print("T11_CCG_ORACLE_PASS", flush=True)
        print("V17_DENSE_MASK_HIDE_PASS", flush=True)

def execute():
    try:
        main()
    except Exception:
        traceback.print_exc()
        sys.stderr.flush()
        sys.stdout.flush()
        os._exit(1)
    bpy.ops.wm.quit_blender()
    return None

bpy.app.timers.register(execute, first_interval=5.0)
