"""Exercise Edit Mode split/separate with a Multires Sculpt Layer on both outputs."""

import bpy
import bmesh
import os


bpy.context.preferences.edit.use_global_undo = True
bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete(use_global=False)
bpy.ops.mesh.primitive_cube_add()
source = bpy.context.object
source.name = "Split source"
modifier = source.modifiers.new("Multires", "MULTIRES")
for _ in range(2):
    assert bpy.ops.object.multires_subdivide(modifier=modifier.name) == {"FINISHED"}
assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
assert bpy.ops.sculpt.multires_layer_add() == {"FINISHED"}
assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
assert len(modifier.sculpt_layers) == 1

# Isolate one face with Split, then separate the disconnected pieces.
assert bpy.ops.object.mode_set(mode="EDIT") == {"FINISHED"}
assert bpy.ops.mesh.select_all(action="DESELECT") == {"FINISHED"}
edit_mesh = bmesh.from_edit_mesh(source.data)
for face in edit_mesh.faces:
    face.select_set(face.normal.z > 0.5)
bmesh.update_edit_mesh(source.data)
if os.environ.get("MULTIRES_TEST_SPLIT", "1") == "1":
    assert bpy.ops.mesh.split() == {"FINISHED"}
assert bpy.ops.mesh.separate(type="SELECTED") == {"FINISHED"}
assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}

parts = [obj for obj in bpy.data.objects if obj.type == "MESH"]
assert len(parts) == 2, len(parts)
assert sorted(len(obj.data.polygons) for obj in parts) == [1, 5]
for obj in parts:
    mods = [mod for mod in obj.modifiers if mod.type == "MULTIRES"]
    assert len(mods) == 1
    assert mods[0].total_levels == 2
    assert len(mods[0].sculpt_layers) == 1
    assert obj.data.is_editmode is False
    evaluated_obj = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    evaluated = evaluated_obj.to_mesh()
    assert len(evaluated.polygons) > len(obj.data.polygons)
    evaluated_obj.to_mesh_clear()
print("MULTIRES_SPLIT_SEPARATE_PASS", sorted(len(obj.data.polygons) for obj in parts), flush=True)

path = os.environ.get("MULTIRES_SPLIT_TEST_BLEND")
if path:
    assert bpy.ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
    assert bpy.ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
    parts = [obj for obj in bpy.data.objects if obj.type == "MESH"]
    assert len(parts) == 2
    assert sorted(len(obj.data.polygons) for obj in parts) == [1, 5]
    assert all(len(next(mod for mod in obj.modifiers if mod.type == "MULTIRES").sculpt_layers) == 1
               for obj in parts)
    print("MULTIRES_SPLIT_SEPARATE_REOPEN_PASS", flush=True)
