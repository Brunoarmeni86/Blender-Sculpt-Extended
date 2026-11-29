import bpy
import os

bpy.context.preferences.edit.use_global_undo = True
bpy.context.preferences.edit.undo_steps = 32

bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete(use_global=False)
bpy.ops.mesh.primitive_cube_add()
source = bpy.context.object
source.name = "HR Face Set source"
face_sets = source.data.attributes.new(".sculpt_face_set", "INT", "FACE")
for index, item in enumerate(face_sets.data):
    item.value = 2 if index == 0 else 1
modifier = source.modifiers.new("Multires", "MULTIRES")
for _ in range(2):
    assert bpy.ops.object.multires_subdivide(modifier=modifier.name, mode="CATMULL_CLARK") == {"FINISHED"}
print("HR_FACESET_SUBDIVIDED", flush=True)
assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
print("HR_FACESET_PREPARED", flush=True)
# Optional additional native regression: hide other HR regions, create a
# visible-region Face Set, then extract without leaving Sculpt Mode.
selected_id = 2
assert bpy.ops.ed.undo_push(message="Before HR extraction") == {"FINISHED"}
pending_visibility = os.environ.get("HR_EXTRACT_TEST_PENDING_VISIBILITY") == "1"
if pending_visibility:
    # Python operator calls normally suppress automatic Undo registration.
    # Publish each native Sculpt step as a top-level UI action, without
    # inserting a Memfile checkpoint or leaving Sculpt Mode before Extract.
    assert bpy.ops.sculpt.face_set_change_visibility("EXEC_DEFAULT", True, mode="HIDE_ACTIVE", active_face_set=1) == {"FINISHED"}
    assert bpy.ops.sculpt.face_sets_create("EXEC_DEFAULT", True, mode="VISIBLE") == {"FINISHED"}
    selected_id = 3
    print("HR_CREATE_VISIBLE_PASS", flush=True)
    # Do not push another explicit memfile checkpoint here: Extract must
    # consume the visibility changes without a manual Sculpt Mode exit.

# New default is uncapped by user limits, while the native mesh index guard remains.
props = bpy.ops.sculpt.multires_hr_extract_v05.get_rna_type().properties
assert props["max_vertices"].default == 0
assert props["max_faces"].default == 0
# In the pending-visibility case exercise the ordinary operator Undo
# registration; a manual post-extraction push would duplicate that step.
result = bpy.ops.sculpt.multires_hr_extract_v05("EXEC_DEFAULT", pending_visibility,
                                               source="FACE_SET", active_face_set=selected_id)
assert result == {"FINISHED"}, result
extracted = [ob for ob in bpy.data.objects if ob != source and ob.type == "MESH"]
assert len(extracted) == 1 and len(extracted[0].data.polygons) == 16
assert all(face_set.value == selected_id for face_set in extracted[0].data.attributes[".sculpt_face_set"].data)
assert len(source.data.polygons) == 6
print("MULTIRES_HR_FACESET_EXTRACT_PASS", len(extracted[0].data.vertices), len(extracted[0].data.polygons), flush=True)
if not pending_visibility:
    assert bpy.ops.ed.undo_push(message="After HR extraction") == {"FINISHED"}
print("HR_BEFORE_UNDO", bpy.context.mode, bpy.context.object.name, flush=True)
assert bpy.ops.ed.undo() == {"FINISHED"}
print("HR_AFTER_UNDO", [ob.name for ob in bpy.data.objects], flush=True)
assert bpy.data.objects.get("HR Face Set Extract") is None, "One Undo must remove only the extracted object"
assert bpy.ops.ed.redo() == {"FINISHED"}
print("HR_AFTER_REDO", [ob.name for ob in bpy.data.objects], flush=True)
restored = bpy.data.objects.get("HR Face Set Extract")
assert restored is not None and len(restored.data.polygons) == 16
assert all(v.value == selected_id for v in restored.data.attributes[".sculpt_face_set"].data)
print("MULTIRES_HR_FACESET_UNDO_REDO_PASS", flush=True)
path = os.environ.get("HR_EXTRACT_TEST_BLEND")
if path:
    bpy.ops.wm.save_as_mainfile(filepath=path)
    bpy.ops.wm.open_mainfile(filepath=path)
    assert "HR Face Set source" in bpy.data.objects
    reopened = bpy.data.objects.get("HR Face Set Extract")
    assert reopened is not None and len(reopened.data.polygons) == 16
    print("MULTIRES_HR_FACESET_REOPEN_PASS", flush=True)
