import bpy
import os

bpy.context.preferences.edit.use_global_undo = True
bpy.context.preferences.edit.undo_steps = 32

print("HR_STEP_START", flush=True)

bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete(use_global=False)
bpy.ops.mesh.primitive_cube_add()
print("HR_STEP_CUBE", flush=True)
source = bpy.context.object
source.name = "HR extraction source"
modifier = source.modifiers.new("Multires", "MULTIRES")
mask_attribute = source.data.attributes.new(".sculpt_mask", "FLOAT", "POINT")
for item in mask_attribute.data:
    item.value = 1.0
for _ in range(2):
    assert bpy.ops.object.multires_subdivide(modifier=modifier.name, mode="CATMULL_CLARK") == {"FINISHED"}
print("HR_STEP_SUBDIVIDED", flush=True)
assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
print("HR_STEP_SCULPT", flush=True)
print("HR_STEP_MASK", flush=True)
source_vertices = len(source.data.vertices)
assert bpy.ops.ed.undo_push(message="Before HR mask extraction") == {"FINISHED"}
result = bpy.ops.sculpt.multires_hr_extract_v05(source="MASK", mask_threshold=0.5)
print("HR_STEP_EXTRACT", result, flush=True)
assert result == {"FINISHED"}, result
extracted = [ob for ob in bpy.data.objects if ob != source and ob.type == "MESH"]
assert len(extracted) == 1
assert len(extracted[0].data.polygons) > 0
assert len(source.data.vertices) == source_vertices
print("MULTIRES_HR_MASK_EXTRACT_PASS", len(extracted[0].data.vertices), len(extracted[0].data.polygons))
assert bpy.ops.ed.undo_push(message="After HR mask extraction") == {"FINISHED"}
assert bpy.ops.ed.undo() == {"FINISHED"}
assert bpy.data.objects.get("HR Mask Extract") is None
assert bpy.ops.ed.redo() == {"FINISHED"}
assert bpy.data.objects.get("HR Mask Extract") is not None
print("MULTIRES_HR_MASK_UNDO_REDO_PASS", flush=True)
path = os.environ.get("HR_EXTRACT_TEST_BLEND")
if path:
    bpy.ops.wm.save_as_mainfile(filepath=path)
    bpy.ops.wm.open_mainfile(filepath=path)
    assert "HR extraction source" in bpy.data.objects
    reopened = bpy.data.objects.get("HR Mask Extract")
    assert reopened is not None and len(reopened.data.polygons) == 96
    print("MULTIRES_HR_MASK_REOPEN_PASS", flush=True)
