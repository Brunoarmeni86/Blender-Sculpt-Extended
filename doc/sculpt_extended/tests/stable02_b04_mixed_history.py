"""STABLE02 B02: original group regression with explicit Python Undo."""

import bpy
import math
import json
import os
from pathlib import Path
import time
import traceback


OUT = Path(os.environ.get("STABLE02_MIXED_PROBE", "stable02-mixed-probe"))
OUT.mkdir(parents=True, exist_ok=True)
bpy.context.preferences.use_preferences_save = False
bpy.context.preferences.view.show_splash = False
bpy.context.preferences.edit.use_global_undo = True


def view_context():
    window = bpy.context.window
    area = next(area for area in window.screen.areas if area.type == "VIEW_3D")
    region = next(region for region in area.regions if region.type == "WINDOW")
    return bpy.context.temp_override(window=window, area=area, region=region)


def rows(modifier):
    return [
        {
            "name": layer.name,
            "strength": layer.strength,
            "visible": layer.visible,
            "group_id": layer.group_id,
            "group_name": layer.group_name,
        }
        for layer in modifier.sculpt_layers
    ]


def active_multires():
    obj = bpy.context.object
    modifier = next((item for item in obj.modifiers if item.type == "MULTIRES"), None) if obj else None
    assert modifier is not None, {
        "active_object": obj.name if obj else None,
        "mode": bpy.context.mode,
        "modifiers": [(item.name, item.type) for item in obj.modifiers] if obj else [],
    }
    return modifier


def snapshot(label):
    obj = bpy.context.object
    m = active_multires()
    evaluated = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    mesh = evaluated.to_mesh()
    try:
        coords = [list(v.co) for v in mesh.vertices]
        assert coords and all(math.isfinite(x) for v in coords for x in v)
        state = dict(mode=obj.mode, layers=rows(m), levels=m.total_levels,
                     location=list(obj.location), coords=coords)
    finally:
        evaluated.to_mesh_clear()
    (OUT / (label + ".json")).write_text(json.dumps(state))
    return state


def same(a, b):
    assert {k:v for k,v in a.items() if k != "coords"} == {k:v for k,v in b.items() if k != "coords"}
    assert len(a["coords"]) == len(b["coords"])
    delta = max(abs(x-y) for v,w in zip(a["coords"],b["coords"]) for x,y in zip(v,w))
    assert delta <= 1e-6, delta


def run():
    with view_context():
        bpy.ops.object.mode_set(mode="OBJECT") if bpy.context.object else None
        bpy.ops.object.select_all(action="SELECT")
        bpy.ops.object.delete(use_global=False)
        bpy.ops.mesh.primitive_cube_add()
        obj = bpy.context.object
        m = obj.modifiers.new("Multires", "MULTIRES")
        bpy.ops.object.mode_set(mode="SCULPT")
        assert bpy.ops.sculpt.multires_layer_add() == {"FINISHED"}
        for _ in range(2):
            assert bpy.ops.object.multires_subdivide(modifier=m.name) == {"FINISHED"}
        assert bpy.ops.sculpt.multires_layer_add() == {"FINISHED"}
        m.active_sculpt_layer_index = 1
        assert bpy.ops.ed.undo_push(message="Mixed baseline") == {"FINISHED"}
    yield 0.3
    a = snapshot("00_baseline")
    with view_context():
        assert bpy.ops.sculpt.multires_layer_group_create("EXEC_DEFAULT", True) == {"FINISHED"}
    yield 0.3
    b = snapshot("01_group")
    assert a["layers"] != b["layers"]
    with view_context():
        assert bpy.ops.ed.undo() == {"FINISHED"}
    yield 0.3
    same(a, snapshot("02_undo_group"))
    with view_context():
        assert bpy.ops.ed.redo() == {"FINISHED"}
    yield 0.3
    same(b, snapshot("03_redo_group"))
    with view_context():
        assert bpy.ops.object.mode_set("EXEC_DEFAULT", True, mode="OBJECT") == {"FINISHED"}
    yield 0.3
    c = snapshot("04_object")
    assert c["mode"] == "OBJECT"
    with view_context():
        assert bpy.ops.transform.translate("EXEC_DEFAULT", True, value=(0.25,0,0)) == {"FINISHED"}
    yield 0.3
    d = snapshot("05_translate")
    assert c["location"] != d["location"]
    with view_context():
        assert bpy.ops.ed.undo() == {"FINISHED"}
    yield 0.3
    same(c, snapshot("06_undo_translate"))
    with view_context():
        assert bpy.ops.ed.undo() == {"FINISHED"}
    yield 0.3
    same(b, snapshot("07_undo_mode"))
    with view_context():
        assert bpy.ops.ed.undo() == {"FINISHED"}
    yield 0.3
    same(a, snapshot("08_undo_group_crossing"))
    for label, expected in [("09_redo_group",b),("10_redo_mode",c),("11_redo_translate",d)]:
        with view_context():
            assert bpy.ops.ed.redo() == {"FINISHED"}
        yield 0.3
        same(expected, snapshot(label))
    (OUT / "PASS.txt").write_text("PASS mixed metadata/mode/transform crossing\n")


steps = run()


def tick():
    try:
        return next(steps)
    except StopIteration:
        bpy.ops.wm.quit_blender()
        return None
    except Exception:
        (OUT / "FAIL.txt").write_text(traceback.format_exc())
        traceback.print_exc()
        bpy.ops.wm.quit_blender()
        return None


bpy.app.timers.register(tick, first_interval=0.5, persistent=True)
