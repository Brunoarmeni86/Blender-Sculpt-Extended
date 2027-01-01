"""STABLE02 B02: original group regression with explicit Python Undo."""

import bpy
import math
import json
import os
from pathlib import Path
import time
import traceback


OUT = Path(os.environ.get("STABLE02_STROKE_PROBE", "stable02-mixed-probe"))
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


def stroke(offset):
    from bpy_extras.view3d_utils import location_3d_to_region_2d
    from mathutils import Vector
    with view_context():
        region = bpy.context.region
        rv = bpy.context.region_data
        obj = bpy.context.object
        points = []
        sculpt = bpy.context.tool_settings.sculpt
        brush = sculpt.brush
        assert brush is not None, "No active sculpt brush"
        evaluated = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
        diagnostics = dict(brush=brush.name, strength=brush.strength,
                           mode=obj.mode, levels=active_multires().total_levels,
                           sculpt_levels=active_multires().sculpt_levels, hits=[])
        for i in range(12):
            x = offset - 0.18 + i * 0.032
            hit, co, normal, face = evaluated.ray_cast(Vector((x, 0.0, 4.0)), Vector((0.0, 0.0, -1.0)))
            assert hit, ("NO_SURFACE_HIT", x)
            diagnostics["hits"].append(dict(location=list(co), normal=list(normal), face=face))
            xy = location_3d_to_region_2d(region, rv, obj.matrix_world @ co)
            assert xy is not None
            points.append(dict(name="", location=co, mouse=xy, mouse_event=xy,
                               pressure=1.0, size=45.0, time=i*0.02,
                               is_start=i == 0, x_tilt=0.0, y_tilt=0.0))
        diagnostics["mouse"] = [list(p["mouse"]) for p in points]
        (OUT / ("stroke_input_" + str(offset) + ".json")).write_text(json.dumps(diagnostics))
        assert bpy.ops.sculpt.brush_stroke("EXEC_DEFAULT", True, stroke=points) == {"FINISHED"}


def changed(a,b):
    assert len(a["coords"]) == len(b["coords"])
    delta = max(abs(x-y) for v,w in zip(a["coords"],b["coords"]) for x,y in zip(v,w))
    assert delta > 1e-5, ("NO_MEASURABLE_STROKE",delta)
    return delta


def run():
    from mathutils import Quaternion
    with view_context():
        if bpy.context.object:
            bpy.ops.object.mode_set(mode="OBJECT")
        bpy.ops.object.select_all(action="SELECT")
        bpy.ops.object.delete(use_global=False)
        bpy.ops.mesh.primitive_cube_add()
        obj = bpy.context.object
        m = obj.modifiers.new("Multires", "MULTIRES")
        bpy.ops.object.mode_set(mode="SCULPT")
        assert bpy.ops.sculpt.multires_layer_add() == {"FINISHED"}
        for _ in range(3):
            assert bpy.ops.object.multires_subdivide(modifier=m.name) == {"FINISHED"}
        assert bpy.ops.sculpt.multires_layer_add() == {"FINISHED"}
        m.active_sculpt_layer_index = 0
        m.sculpt_levels = m.total_levels
        bpy.context.view_layer.update()
        rv = bpy.context.region_data
        rv.view_rotation = Quaternion((1,0,0,0))
        rv.view_location = (0,0,0)
        rv.view_distance = 5
        rv.view_perspective = "ORTHO"
        assert bpy.ops.ed.undo_push(message="Stroke baseline") == {"FINISHED"}
    yield 0.5
    a = snapshot("00_baseline")
    stroke(-0.25)
    yield 0.5
    b = snapshot("01_stroke_A")
    delta_a = changed(a,b)
    with view_context():
        assert bpy.ops.ed.undo() == {"FINISHED"}
    yield 0.3
    same(a,snapshot("02_undo_A"))
    with view_context():
        assert bpy.ops.ed.redo() == {"FINISHED"}
    yield 0.3
    same(b,snapshot("03_redo_A"))
    active_multires().active_sculpt_layer_index = 1
    yield 0.3
    c = snapshot("04_layer_B_baseline")
    stroke(0.25)
    yield 0.5
    d = snapshot("05_stroke_B")
    delta_b = changed(c,d)
    with view_context():
        assert bpy.ops.ed.undo() == {"FINISHED"}
    yield 0.3
    same(c,snapshot("06_undo_B"))
    with view_context():
        assert bpy.ops.ed.redo() == {"FINISHED"}
    yield 0.3
    same(d,snapshot("07_redo_B"))
    with view_context():
        assert bpy.ops.sculpt.multires_layer_group_create("EXEC_DEFAULT", True) == {"FINISHED"}
    yield 0.3
    e = snapshot("08_group")
    assert e["layers"] != d["layers"]
    with view_context():
        assert bpy.ops.ed.undo() == {"FINISHED"}
    yield 0.3
    same(d,snapshot("09_undo_group"))
    with view_context():
        assert bpy.ops.ed.redo() == {"FINISHED"}
    yield 0.3
    same(e,snapshot("10_redo_group"))
    (OUT / "summary.json").write_text(json.dumps(dict(delta_a=delta_a,delta_b=delta_b)))
    (OUT / "PASS.txt").write_text("PASS two effective strokes and metadata undo/redo\n")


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
