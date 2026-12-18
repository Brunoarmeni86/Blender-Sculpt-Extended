"""Native Blender AB02 weight/composition fixture. Other scenarios remain separate."""
import bpy
import os
import json
import hashlib
import math
import time
import traceback
from array import array
from pathlib import Path

OUT = Path(os.environ["BSE_TEST_REPORT"])
OUT.mkdir(parents=True, exist_ok=True)
EXPECTED = "f2aecc1a7e2f"

def snapshot(obj, mod):
    obj.update_tag()
    bpy.context.view_layer.update()
    ev = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    mesh = ev.to_mesh()
    try:
        coords = array("f", [0.0]) * (3 * len(mesh.vertices))
        mesh.vertices.foreach_get("co", coords)
        if not all(map(math.isfinite, coords)):
            raise ValueError("nonfinite evaluated geometry")
        return {"vertices": len(mesh.vertices),
                "sha256": hashlib.sha256(coords.tobytes()).hexdigest()}
    finally:
        ev.to_mesh_clear()

def run():
    report = {"status": "FAIL", "samples": [], "scenario": "WEIGHT_COMPOSITION"}
    try:
        build = bpy.app.build_hash.decode()
        report["build"] = build
        if not build.startswith(EXPECTED):
            raise RuntimeError("unexpected binary")
        candidates = [(o, m) for o in bpy.context.scene.objects if o.type == "MESH"
                      for m in o.modifiers if m.type == "MULTIRES" and len(m.sculpt_layers)]
        if not candidates:
            raise RuntimeError("no multires layers")
        obj, mod = max(candidates, key=lambda pair: len(pair[1].sculpt_layers))
        if obj.mode != "OBJECT":
            raise RuntimeError("fixture requires Object Mode")
        report["object"] = obj.name
        report["level"] = mod.levels
        report["layers"] = [{"name": l.name, "uid": str(l.sculpt_uid),
                             "strength": l.strength, "visible": l.visible,
                             "group_id": l.group_id, "group_name": l.group_name,
                             "group_hidden": l.group_hidden, "group_collapsed": l.group_collapsed,
                             "residual_stage_count": l.residual_stage_count}
                            for l in mod.sculpt_layers]
        baseline = snapshot(obj, mod)
        report["baseline"] = baseline
        scenario = os.environ.get("BSE_AB02_SCENARIO", "WEIGHT_COMPOSITION")
        report["scenario"] = scenario
        if scenario == "SPARSE_LEVEL":
            level = int(os.environ["BSE_AB02_LEVEL"])
            if level not in (5, 6, 7):
                raise ValueError("expected L5-L7")
            if mod.total_levels != level:
                report["status"] = "NOT_CERTIFIED"
                report["reason"] = "Requires prebuilt real fixture at requested total level; no implicit subdivision."
                return None
            report["total_levels"] = mod.total_levels
            report["base_corners"] = len(obj.data.loops)
            report["dense_reference_bytes_per_layer"] = len(obj.data.loops) * (2**(level-1)+1)**2 * 12
            report["scope"] = "Evaluated geometry and weight timings; sparse allocation requires native counters."
            scenario = "WEIGHT_COMPOSITION"
        if scenario == "SAVE":
            destination = OUT / "roundtrip.blend"
            t = time.perf_counter()
            result = bpy.ops.wm.save_as_mainfile(filepath=str(destination), copy=True)
            report["seconds"] = time.perf_counter() - t
            if "FINISHED" not in result or not destination.is_file():
                raise RuntimeError("save copy failed")
            report["file_bytes"] = destination.stat().st_size
            report["status"] = "REVIEW_REQUIRED"
            return None
        if scenario == "REOPEN":
            expected = json.loads(Path(os.environ["BSE_AB02_SAVE_SUMMARY"]).read_text(encoding="utf-8"))
            if expected["scenario"] != "SAVE" or expected["build"] != build:
                raise RuntimeError("invalid save receipt")
            if expected["baseline"] != baseline or expected["layers"] != report["layers"]:
                raise RuntimeError("roundtrip geometry or layer identity mismatch")
            report["status"] = "PASS"
            return None
        if scenario == "UNDO_METADATA":
            bpy.context.view_layer.objects.active = obj
            obj.select_set(True)
            layer_index = next(i for i, l in enumerate(mod.sculpt_layers)
                               if l.visible and l.strength != 0)
            def resolve():
                o = bpy.data.objects[report["object"]]
                return o, next(m for m in o.modifiers if m.type == "MULTIRES")
            if "FINISHED" not in bpy.ops.ed.undo_push(message="AB02 baseline"):
                raise RuntimeError("baseline checkpoint failed")
            mod.sculpt_layers[layer_index].strength = 0.0
            changed = snapshot(obj, mod)
            if changed == baseline:
                raise RuntimeError("no geometric signal")
            if "FINISHED" not in bpy.ops.ed.undo_push(message="AB02 weight"):
                raise RuntimeError("weight checkpoint failed")
            for rep in range(3):
                t = time.perf_counter()
                result = bpy.ops.ed.undo()
                undo_seconds = time.perf_counter() - t
                if "FINISHED" not in result:
                    raise RuntimeError("undo failed")
                o, m = resolve()
                undone = snapshot(o, m)
                t = time.perf_counter()
                result = bpy.ops.ed.redo()
                redo_seconds = time.perf_counter() - t
                if "FINISHED" not in result:
                    raise RuntimeError("redo failed")
                o, m = resolve()
                redone = snapshot(o, m)
                report["samples"].append({"rep": rep, "undo_seconds": undo_seconds,
                    "redo_seconds": redo_seconds, "undone": undone, "redone": redone})
                if undone != baseline or redone != changed:
                    raise RuntimeError("undo/redo geometry mismatch")
            report["status"] = "PASS"
            report["scope"] = "Explicit Object Mode MemFile checkpoints only; not native Sculpt Undo."
            return None
        if scenario in ("SHAPE_KEY", "CCG_REBUILD"):
            bpy.context.view_layer.objects.active = obj
            obj.select_set(True)
            key = None
            if scenario == "SHAPE_KEY":
                if obj.data.shape_keys is not None:
                    raise RuntimeError("requires fixture without existing shape keys")
                obj.shape_key_add(name="Basis")
                key = obj.shape_key_add(name="AB02_Local")
                key.data[0].co.z += 0.01
                key.value = 0.0
                baseline = snapshot(obj, mod)
                report["baseline"] = baseline
            for rep in range(3):
                t = time.perf_counter()
                bpy.ops.object.mode_set(mode="SCULPT")
                bpy.context.view_layer.update()
                enter = time.perf_counter() - t
                change = None
                if key is not None:
                    t = time.perf_counter()
                    key.value = 1.0
                    bpy.context.view_layer.update()
                    change = time.perf_counter() - t
                t = time.perf_counter()
                bpy.ops.object.mode_set(mode="OBJECT")
                bpy.context.view_layer.update()
                leave = time.perf_counter() - t
                changed = snapshot(obj, mod)
                if key is not None:
                    key.value = 0.0
                restored = snapshot(obj, mod)
                report["samples"].append({"rep": rep, "enter_seconds": enter,
                    "change_seconds": change, "leave_seconds": leave,
                    "changed": changed, "restored": restored})
                if restored != baseline:
                    raise RuntimeError("mode/key restoration mismatch")
            report["status"] = "REVIEW_REQUIRED"
            report["route_requirement"] = "Native CCG/PBVH admission must be verified from logs; mode transition alone is insufficient."
            return None
        if scenario == "SUBDIVISION":
            bpy.context.view_layer.objects.active = obj
            obj.select_set(True)
            old_total = mod.total_levels
            t = time.perf_counter()
            result = bpy.ops.object.multires_subdivide(modifier=mod.name, mode="CATMULL_CLARK")
            report["seconds"] = time.perf_counter() - t
            if "FINISHED" not in result or mod.total_levels != old_total + 1:
                raise RuntimeError("subdivision did not advance")
            report["old_total"] = old_total
            report["new_total"] = mod.total_levels
            mod.levels = mod.total_levels
            report["subdivided"] = snapshot(obj, mod)
            mod.levels = report["level"]
            report["previous_level"] = snapshot(obj, mod)
            report["previous_level_exact"] = report["previous_level"] == baseline
            report["status"] = "REVIEW_REQUIRED"
            return None
        if scenario not in ("WEIGHT_COMPOSITION", "VISIBILITY"):
            raise ValueError("unsupported scenario: " + scenario)
        signals = 0
        for i, layer in enumerate(mod.sculpt_layers):
            original = layer.strength
            if original == 0 or not layer.visible:
                continue
            try:
                for rep in range(3):
                    t = time.perf_counter()
                    if scenario == "VISIBILITY":
                        layer.visible = False
                    else:
                        layer.strength = 0.0
                    obj.update_tag()
                    bpy.context.view_layer.update()
                    elapsed = time.perf_counter() - t
                    zero = snapshot(obj, mod)
                    signals += int(zero != baseline)
                    t = time.perf_counter()
                    layer.strength = original
                    layer.visible = True
                    obj.update_tag()
                    bpy.context.view_layer.update()
                    restore_elapsed = time.perf_counter() - t
                    restored = snapshot(obj, mod)
                    report["samples"].append({"layer": i, "rep": rep,
                        "zero": zero, "restored": restored,
                        "zero_seconds": elapsed, "restore_seconds": restore_elapsed})
                    if restored != baseline:
                        raise RuntimeError("restoration mismatch")
            finally:
                layer.strength = original
                layer.visible = True
                obj.update_tag()
                bpy.context.view_layer.update()
        report["status"] = "PASS" if signals else "NOT_CERTIFIED"
        report["signal_count"] = signals
    except Exception:
        report["error"] = traceback.format_exc()
    finally:
        (OUT / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print("AB02_RESULT=" + report["status"], flush=True)
        bpy.ops.wm.quit_blender()
    return None

bpy.app.timers.register(run, first_interval=1.0)
