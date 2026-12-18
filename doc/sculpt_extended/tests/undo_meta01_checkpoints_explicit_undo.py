"""GUI reproduction with explicit Python Undo enabled; compare against original reduced test."""
import bpy
import os
import traceback
from pathlib import Path

OUT = Path(os.environ["SCULPT_MASK_TRANSITION_PROBE"])
OUT.mkdir(parents=True, exist_ok=True)
bpy.context.preferences.use_preferences_save = False
bpy.context.preferences.edit.use_global_undo = True

def mark(label):
    print("[METADATA_UNDO_CHECKPOINT]", label, flush=True)

def check(label, result):
    mark(label)
    assert result == {"FINISHED"}, (label, result)

def run():
    window = bpy.context.window
    area = next(a for a in window.screen.areas if a.type == "VIEW_3D")
    region = next(r for r in area.regions if r.type == "WINDOW")
    with bpy.context.temp_override(window=window, area=area, region=region):
        if bpy.context.object and bpy.context.object.mode != "OBJECT":
            bpy.ops.object.mode_set("EXEC_DEFAULT", True, mode="OBJECT")
        bpy.ops.object.select_all("EXEC_DEFAULT", True, action="SELECT")
        bpy.ops.object.delete("EXEC_DEFAULT", True, use_global=False)
        bpy.ops.mesh.primitive_cube_add("EXEC_DEFAULT", True, size=2)
        obj = bpy.context.object
        mod = obj.modifiers.new("Multires", "MULTIRES")
        check("T01_SCULPT", bpy.ops.object.mode_set("EXEC_DEFAULT", True, mode="SCULPT"))
        check("T02_LAYER", bpy.ops.sculpt.multires_layer_add("EXEC_DEFAULT", True))
        for i in range(2):
            check(f"T03_SUBDIV_{i+1}", bpy.ops.object.multires_subdivide("EXEC_DEFAULT", True, modifier=mod.name))
        mod.levels = mod.sculpt_levels = mod.total_levels
        check("T05_MASK", bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT", True, mode="VALUE", value=0.375))
        check("T06_LAYER", bpy.ops.sculpt.multires_layer_add("EXEC_DEFAULT", True))
        mod.active_sculpt_layer_index = 0
        mod.sculpt_layers[0].strength = 0.5
        mark("T07_STRENGTH_HALF")
        mod.sculpt_layers[0].strength = 1.0
        mark("T07_STRENGTH_FULL")
        obj.data.use_mirror_x = True
        obj.sculpt_symmetry_reference_valid = True
        obj.sculpt_symmetry_reference_axes = (False, True, False)
        obj.sculpt_symmetry_routing_valid = True
        mark("T08_REFERENCE")
        obj.sculpt_symmetry_combine_local = True
        mark("T09_COMBINE_ON")
        obj.sculpt_symmetry_combine_local = False
        mark("T09_COMBINE_OFF")
        obj.data.update()
        bpy.context.view_layer.update()
        bpy.context.view_layer.update()
        mark("T10_REBUILD")
    yield 0.5
    with bpy.context.temp_override(window=window, area=area, region=region):
        mod = bpy.context.object.modifiers.get("Multires")
        mod.active_sculpt_layer_index = 1
        mark("T11_BEFORE_GROUP")
        check("T11_GROUP", bpy.ops.sculpt.multires_layer_group_create("EXEC_DEFAULT", True))
    (OUT / "PASS.txt").write_text("Group creation completed; ownership review required\n")

steps = run()
def tick():
    try:
        return next(steps)
    except StopIteration:
        pass
    except Exception:
        (OUT / "FAIL.txt").write_text(traceback.format_exc())
        traceback.print_exc()
    bpy.ops.wm.quit_blender()
    return None

bpy.app.timers.register(tick, first_interval=0.5, persistent=True)
