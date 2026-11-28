"""The ordinary Mask Extract command must use Multires mask samples in Sculpt Mode."""

import bpy
import os


bpy.context.preferences.edit.use_global_undo = True
bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete(use_global=False)
bpy.ops.mesh.primitive_cube_add()
source = bpy.context.object
source.name = "Native Mask HR source"
modifier = source.modifiers.new("Multires", "MULTIRES")
mask = source.data.attributes.new(".sculpt_mask", "FLOAT", "POINT")
for value in mask.data:
    value.value = 1.0
for _ in range(2):
    assert bpy.ops.object.multires_subdivide(modifier=modifier.name) == {"FINISHED"}
assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}

assert bpy.ops.ed.undo_push(message="Before native Mask Extract HR") == {"FINISHED"}
assert bpy.ops.sculpt.paint_mask_extract(
    mask_threshold=0.5, add_solidify=False,
    hr_max_vertices=250000, hr_max_faces=250000) == {"FINISHED"}
extracted = bpy.data.objects.get("HR Mask Extract")
assert extracted is not None and len(extracted.data.polygons) == 96
assert len(source.data.polygons) == 6
print("NATIVE_MASK_EXTRACT_HR_PASS", len(extracted.data.vertices),
      len(extracted.data.polygons), flush=True)

assert bpy.ops.ed.undo_push(message="After native Mask Extract HR") == {"FINISHED"}
assert bpy.ops.ed.undo() == {"FINISHED"}
assert bpy.data.objects.get("HR Mask Extract") is None
assert bpy.ops.ed.redo() == {"FINISHED"}
assert bpy.data.objects.get("HR Mask Extract") is not None
print("NATIVE_MASK_EXTRACT_HR_UNDO_REDO_PASS", flush=True)

path = os.environ.get("NATIVE_MASK_EXTRACT_TEST_BLEND")
if path:
    assert bpy.ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
    assert bpy.ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
    assert len(bpy.data.objects["HR Mask Extract"].data.polygons) == 96
    print("NATIVE_MASK_EXTRACT_HR_REOPEN_PASS", flush=True)
