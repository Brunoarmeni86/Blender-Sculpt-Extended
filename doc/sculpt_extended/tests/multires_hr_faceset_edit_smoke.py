"""Native V17 smoke: legacy HR master, not RC1/RC10. Run with candidate flags."""
import bpy

bpy.context.preferences.edit.use_global_undo = True
bpy.context.preferences.edit.undo_steps = 32

def fixture(with_materials=False, with_sharp=False, levels=2):
    if bpy.context.object and bpy.context.object.mode != "OBJECT":
        assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete(use_global=False)
    bpy.ops.mesh.primitive_cube_add()
    ob = bpy.context.object
    ids = ob.data.attributes.new(".sculpt_face_set", "INT", "FACE")
    for i, item in enumerate(ids.data):
        item.value = 2 if i == 0 else 1
    if with_materials:
        ob.data.materials.append(bpy.data.materials.new("HR Init A"))
        ob.data.materials.append(bpy.data.materials.new("HR Init B"))
        for i, face in enumerate(ob.data.polygons):
            face.material_index = 0 if i == 0 else 1
    if with_sharp:
        sharp = ob.data.attributes.get("sharp_edge") or ob.data.attributes.new("sharp_edge", "BOOLEAN", "EDGE")
        for value in sharp.data:
            value.value = True
    mod = ob.modifiers.new("Multires", "MULTIRES")
    for _ in range(levels):
        assert bpy.ops.object.multires_subdivide(modifier=mod.name, mode="CATMULL_CLARK") == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
    # Background Blender does not initialize its Undo stack on startup.
    # Establish a fresh baseline for every independent procedural fixture.
    assert bpy.ops.ed.undo_push(message="V17 HR edit fixture ready") == {"FINISHED"}
    print("HR_EDIT_FIXTURE_READY", flush=True)
    return ob

source = fixture()
assert bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT", True, mode="VALUE", value=1.0) == {"FINISHED"}
assert bpy.ops.sculpt.face_sets_create("EXEC_DEFAULT", True, mode="MASKED") == {"FINISHED"}
assert bpy.ops.sculpt.multires_hr_extract_v05("EXEC_DEFAULT", True, source="FACE_SET", active_face_set=3) == {"FINISHED"}
assert len(bpy.context.object.data.polygons) == 96
assert all(v.value == 3 for v in bpy.context.object.data.attributes[".sculpt_face_set"].data)
assert len(source.data.polygons) == 6
print("HR_CREATE_MASKED_PASS", flush=True)

source = fixture()
assert bpy.ops.sculpt.face_set_edit("EXEC_DEFAULT", True, mode="GROW", active_face_set=2) == {"FINISHED"}
assert bpy.ops.sculpt.face_set_edit("EXEC_DEFAULT", True, mode="SHRINK", active_face_set=2) == {"FINISHED"}
assert len(source.data.polygons) == 6
assert bpy.ops.sculpt.multires_hr_extract_v05("EXEC_DEFAULT", True, source="FACE_SET", active_face_set=2) == {"FINISHED"}
assert len(bpy.context.object.data.polygons) > 0
assert all(v.value == 2 for v in bpy.context.object.data.attributes[".sculpt_face_set"].data)
print("HR_GROW_SHRINK_SMOKE_PASS", flush=True)

# Two material slots must generate two distinct categorical groups without
# changing the base geometry. Fresh IDs follow the original face order.
source = fixture(with_materials=True)
assert bpy.ops.sculpt.face_sets_init("EXEC_DEFAULT", True, mode="MATERIALS") == {"FINISHED"}
assert bpy.ops.sculpt.multires_hr_extract_v05("EXEC_DEFAULT", True, source="FACE_SET", active_face_set=3) == {"FINISHED"}
assert len(bpy.context.object.data.polygons) == 16
assert all(v.value == 3 for v in bpy.context.object.data.attributes[".sculpt_face_set"].data)
assert len(source.data.polygons) == 6
print("HR_INIT_MATERIALS_PASS", flush=True)

# Each cube face is separated by sharp base edges. The HR grouping should
# follow those boundaries, rather than generate a single connected group.
source = fixture(with_sharp=True)
assert bpy.ops.sculpt.face_sets_init("EXEC_DEFAULT", True, mode="SHARP_EDGES") == {"FINISHED"}
assert bpy.ops.sculpt.multires_hr_extract_v05("EXEC_DEFAULT", True, source="FACE_SET", active_face_set=3) == {"FINISHED"}
assert len(bpy.context.object.data.polygons) == 16
assert all(v.value == 3 for v in bpy.context.object.data.attributes[".sculpt_face_set"].data)
assert len(source.data.polygons) == 6
print("HR_INIT_SHARP_EDGES_PASS", flush=True)


# Compare the explicit expansion against the existing synchronous Grow step
# on independent identical fixtures. Extraction provides a native observable
# of the selected HR quads, including their geometry.
def extracted_signature(mode, repeats=1, prime_grow=0, levels=2, allow_empty=False, **kwargs):
    source = fixture(levels=levels)
    before = tuple(tuple(v.co) for v in source.data.vertices)
    if prime_grow:
        assert bpy.ops.sculpt.face_set_edit(
            "EXEC_DEFAULT", True, mode="GROW", active_face_set=2,
            boundary_steps=prime_grow, modify_hidden=False) == {"FINISHED"}
    # Do not inherit the last used RNA operator properties from a previous
    # fixture or the priming Grow. In particular a repeated single-pass
    # Shrink must request exactly one pass on every invocation.
    options = dict(boundary_steps=1, expand_steps=1,
                   expand_max_angle=180.0, modify_hidden=False)
    options.update(kwargs)
    for repeat in range(repeats):
        print("T09_BOUNDARY_CALL level=%d mode=%s repeat=%d/%d boundary_steps=%d expand_steps=%d"
              % (levels, mode, repeat + 1, repeats, options["boundary_steps"],
                 options["expand_steps"]), flush=True)
        assert bpy.ops.sculpt.face_set_edit(
            "EXEC_DEFAULT", True, mode=mode, active_face_set=2, **options) == {"FINISHED"}
    assert tuple(tuple(v.co) for v in source.data.vertices) == before
    try:
        assert bpy.ops.sculpt.multires_hr_extract_v05("EXEC_DEFAULT", True, source="FACE_SET", active_face_set=2) == {"FINISHED"}
    except RuntimeError as exc:
        # An empty complete-quad region is a valid observable only in the
        # explicit extinction regression. Never swallow unrelated errors.
        if not allow_empty or "No complete visible quad matches" not in str(exc):
            raise
        assert bpy.context.object == source
        assert tuple(tuple(v.co) for v in source.data.vertices) == before
        return ()
    mesh = bpy.context.object.data
    quads = []
    for face in mesh.polygons:
        quads.append(tuple(sorted(tuple(round(float(c), 6) for c in mesh.vertices[v].co)
                                  for v in face.vertices)))
    assert all(v.value == 2 for v in mesh.attributes[".sculpt_face_set"].data)
    return tuple(sorted(quads))

grow = extracted_signature("GROW")
expand_one = extracted_signature("EXPAND_TOPOLOGY_HR", expand_steps=1)
assert grow == expand_one
expand_two = extracted_signature("EXPAND_TOPOLOGY_HR", expand_steps=2)
assert set(expand_one).issubset(set(expand_two))
assert extracted_signature("EXPAND_CURVATURE_HR", expand_steps=2,
                           expand_max_angle=180.0) == expand_two
limited = extracted_signature("EXPAND_CURVATURE_HR", expand_steps=2, expand_max_angle=20.0)
assert set(limited).issubset(set(expand_two))
smooth = extracted_signature("SMOOTH_BOUNDARY_HR")
assert smooth
print("HR_EXPAND_SMOOTH_PASS", len(expand_one), len(expand_two), len(limited), len(smooth), flush=True)

# Batched boundary edits must equal repeated independent synchronous passes.
# Starting from a two-step grown patch avoids trivially eroding an empty group.
assert extracted_signature("GROW", boundary_steps=2) == expand_two
# Compare both native paths before asserting; the mathematical invariant
# is equality, not a predetermined number of extractable quads at L2.
# A nonempty L3 control prevents two empty signatures masking a regression.
import hashlib
def compare_shrink(levels):
    batch = extracted_signature("SHRINK", prime_grow=2, boundary_steps=2,
                                levels=levels, allow_empty=True)
    repeated = extracted_signature("SHRINK", prime_grow=2, repeats=2,
                                   levels=levels, allow_empty=True)
    digest = lambda sig: hashlib.sha256(repr(sig).encode("utf-8")).hexdigest()
    print("T09_SHRINK_COMPARE level=%d batch=%d repeated=%d batch_hash=%s repeated_hash=%s"
          % (levels, len(batch), len(repeated), digest(batch), digest(repeated)), flush=True)
    return batch, repeated

shrink_l2 = compare_shrink(2)
shrink_l3 = compare_shrink(3)
assert shrink_l2[0] == shrink_l2[1], "L2 batch and repeated Shrink differ"
assert shrink_l3[0] and shrink_l3[0] == shrink_l3[1], "L3 nonempty Shrink comparison failed"
print("T09_NATIVE_SHRINK_EQUIVALENCE_PASS", flush=True)
assert extracted_signature("SMOOTH_BOUNDARY_HR", prime_grow=1, boundary_steps=3) == extracted_signature(
    "SMOOTH_BOUNDARY_HR", prime_grow=1, repeats=3)
print("T09_NATIVE_BOUNDARY_MULTISTEP_PASS", flush=True)



# T03 native persistence probe: compare extracted HR geometry and category
# across a real blend roundtrip. This is not a fault-injection rollback test.
import os
import tempfile

def persistence_signature():
    ob = bpy.context.object
    assert bpy.ops.sculpt.multires_hr_extract_v05(
        "EXEC_DEFAULT", True, source="FACE_SET", active_face_set=2) == {"FINISHED"}
    mesh = bpy.context.object.data
    ids = mesh.attributes[".sculpt_face_set"]
    return tuple(sorted(
        (ids.data[face.index].value,
         tuple(sorted(tuple(round(float(c), 6) for c in mesh.vertices[v].co)
                      for v in face.vertices)))
        for face in mesh.polygons))

source = fixture()
assert bpy.ops.sculpt.face_set_edit(
    "EXEC_DEFAULT", True, mode="GROW", active_face_set=2) == {"FINISHED"}
assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
base_before = tuple(tuple(v.co) for v in source.data.vertices)
with tempfile.TemporaryDirectory(prefix="t03_native_") as folder:
    path = os.path.join(folder, "persistence.blend")
    assert bpy.ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
    expected = persistence_signature()
    assert expected
    assert bpy.ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
    assert tuple(tuple(v.co) for v in bpy.context.object.data.vertices) == base_before
    assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
    assert persistence_signature() == expected
print("T03_NATIVE_FACESET_PERSISTENCE_PASS", flush=True)


# T03: identity topology roundtrip with simultaneous base color and HR categories.
# This probes an actual Edit Mode roundtrip, not a destructive topology remap.
source = fixture()
assert bpy.ops.sculpt.face_set_edit("EXEC_DEFAULT", True, mode="GROW", active_face_set=2) == {"FINISHED"}
assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
mesh = source.data
color = mesh.color_attributes.new(name="T03ProbeColor", type="FLOAT_COLOR", domain="POINT")
for i, item in enumerate(color.data):
    item.color = (i / 8.0, 0.25, 0.75, 1.0)

def base_payload_signature(ob):
    me = ob.data
    return (tuple(tuple(v.co) for v in me.vertices),
            tuple(tuple(p.vertices) for p in me.polygons),
            tuple(tuple(v.color) for v in me.color_attributes["T03ProbeColor"].data),
            tuple(v.value for v in me.attributes[".sculpt_face_set"].data))

before = base_payload_signature(source)
with tempfile.TemporaryDirectory(prefix="t03_edit_roundtrip_") as folder:
    path = os.path.join(folder, "before.blend")
    assert bpy.ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
    expected = persistence_signature()
    assert expected
    assert bpy.ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="EDIT") == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
    assert base_payload_signature(bpy.context.object) == before
    assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
    assert persistence_signature() == expected
print("T03_NATIVE_EDIT_IDENTITY_PAYLOAD_PASS", flush=True)


# T03 nonidentity probe: append a disconnected quad, then remove it.
# Existing surface geometry should not change. Base color is not HR Polypaint.
import bmesh
assert bpy.ops.wm.read_factory_settings(use_empty=True) == {"FINISHED"}
source = fixture()
assert bpy.ops.sculpt.face_set_edit("EXEC_DEFAULT", True, mode="GROW", active_face_set=2) == {"FINISHED"}
assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
color = source.data.color_attributes.new(name="T03ProbeColor", type="FLOAT_COLOR", domain="POINT")
for i, item in enumerate(color.data):
    item.color = (i / 8.0, 0.25, 0.75, 1.0)
before = base_payload_signature(source)
with tempfile.TemporaryDirectory(prefix="t03_nonidentity_") as folder:
    path = os.path.join(folder, "before.blend")
    assert bpy.ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
    expected = persistence_signature()
    assert expected
    assert bpy.ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="EDIT") == {"FINISHED"}
    bm = bmesh.from_edit_mesh(bpy.context.object.data)
    verts = [bm.verts.new(co) for co in ((10,0,0),(11,0,0),(11,1,0),(10,1,0))]
    face = bm.faces.new(verts)
    layer = bm.faces.layers.int.get(".sculpt_face_set")
    assert layer is not None
    face[layer] = 99
    bmesh.update_edit_mesh(bpy.context.object.data, destructive=True)
    assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
    after = base_payload_signature(bpy.context.object)
    assert len(after[0]) == len(before[0]) + 4
    assert len(after[1]) == len(before[1]) + 1
    assert tuple(part[:len(old)] for part, old in zip(after, before)) == before
    added_path = os.path.join(folder, "added.blend")
    assert bpy.ops.wm.save_as_mainfile(filepath=added_path) == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
    assert persistence_signature() == expected
    print("T03_NATIVE_TOPOLOGY_ADD_PASS", flush=True)
    assert bpy.ops.wm.open_mainfile(filepath=added_path) == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="EDIT") == {"FINISHED"}
    bm = bmesh.from_edit_mesh(bpy.context.object.data)
    added = [v for v in bm.verts if v.co.x > 9]
    assert len(added) == 4
    bmesh.ops.delete(bm, geom=added, context="VERTS")
    bmesh.update_edit_mesh(bpy.context.object.data, destructive=True)
    assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
    assert base_payload_signature(bpy.context.object) == before
    assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
    assert persistence_signature() == expected
    print("T03_NATIVE_TOPOLOGY_REMOVE_PASS", flush=True)


# T03: seed nonzero displacement using native Multires Reshape.
source = fixture()
assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
def evaluated_positions(ob):
    ev = ob.evaluated_get(bpy.context.evaluated_depsgraph_get())
    me = ev.to_mesh()
    try:
        return tuple(tuple(round(float(c), 6) for c in v.co) for v in me.vertices)
    finally:
        ev.to_mesh_clear()

flat = evaluated_positions(source)
ev = source.evaluated_get(bpy.context.evaluated_depsgraph_get())
target_mesh = bpy.data.meshes.new_from_object(ev)
target = bpy.data.objects.new("T03 Reshape Target", target_mesh)
bpy.context.collection.objects.link(target)
for v in target_mesh.vertices:
    v.co.z += 0.13 * (1.0 + v.co.x * v.co.y)
target_mesh.update()
target.select_set(True)
source.select_set(True)
bpy.context.view_layer.objects.active = source
assert bpy.ops.object.multires_reshape(modifier="Multires") == {"FINISHED"}
bpy.data.objects.remove(target, do_unlink=True)
bpy.context.view_layer.update()
displaced = evaluated_positions(source)
assert len(displaced) == len(flat)
assert max(abs(a[2]-b[2]) for a,b in zip(displaced,flat)) > 0.05
assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
assert bpy.ops.sculpt.face_set_edit("EXEC_DEFAULT", True, mode="GROW", active_face_set=2) == {"FINISHED"}
assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
with tempfile.TemporaryDirectory(prefix="t03_displacement_") as folder:
    path = os.path.join(folder, "displaced.blend")
    assert bpy.ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
    expected = persistence_signature()
    assert expected
    assert bpy.ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="EDIT") == {"FINISHED"}
    bm = bmesh.from_edit_mesh(bpy.context.object.data)
    verts = [bm.verts.new(co) for co in ((10,0,0),(11,0,0),(11,1,0),(10,1,0))]
    face = bm.faces.new(verts)
    face[bm.faces.layers.int.get(".sculpt_face_set")] = 99
    bmesh.update_edit_mesh(bpy.context.object.data, destructive=True)
    assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
    actual = evaluated_positions(bpy.context.object)
    assert sorted(p for p in actual if p[0] < 5) == sorted(displaced)
    assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
    added_path = os.path.join(folder, "displaced_added.blend")
    assert bpy.ops.wm.save_as_mainfile(filepath=added_path) == {"FINISHED"}
    assert persistence_signature() == expected
    print("T03_NATIVE_NONZERO_DISPLACEMENT_PASS", flush=True)
    assert bpy.ops.wm.open_mainfile(filepath=added_path) == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
    assert bpy.ops.ed.undo_push(message="T03 displaced added baseline") == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="EDIT") == {"FINISHED"}
    bm = bmesh.from_edit_mesh(bpy.context.object.data)
    added = [v for v in bm.verts if v.co.x > 9]
    assert len(added) == 4
    bmesh.ops.delete(bm, geom=added, context="VERTS")
    bmesh.update_edit_mesh(bpy.context.object.data, destructive=True)
    assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
    assert sorted(evaluated_positions(bpy.context.object)) == sorted(displaced)
    assert bpy.ops.ed.undo_push(message="T03 displaced removed") == {"FINISHED"}
    assert bpy.ops.ed.undo() == {"FINISHED"}
    assert len(bpy.context.object.data.polygons) == 7
    assert sorted(p for p in evaluated_positions(bpy.context.object) if p[0] < 5) == sorted(displaced)
    assert bpy.ops.ed.redo() == {"FINISHED"}
    assert len(bpy.context.object.data.polygons) == 6
    assert sorted(evaluated_positions(bpy.context.object)) == sorted(displaced)
    print("T03_NATIVE_DISPLACEMENT_TOPOLOGY_UNDO_PASS", flush=True)
    removed_path = os.path.join(folder, "displaced_removed.blend")
    assert bpy.ops.wm.save_as_mainfile(filepath=removed_path) == {"FINISHED"}
    assert bpy.ops.wm.open_mainfile(filepath=removed_path) == {"FINISHED"}
    assert sorted(evaluated_positions(bpy.context.object)) == sorted(displaced)
    assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
    assert persistence_signature() == expected
    print("T03_NATIVE_DISPLACEMENT_REMOVE_REOPEN_PASS", flush=True)

# Connected topology: remove one coarse face without deleting its vertices.
# Check surviving base categories and a save/reopen HR extraction signature.
source = fixture()
assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
before_coords = sorted(tuple(v.co) for v in source.data.vertices)
assert bpy.ops.object.mode_set(mode="EDIT") == {"FINISHED"}
bm = bmesh.from_edit_mesh(source.data)
layer = bm.faces.layers.int.get(".sculpt_face_set")
assert layer is not None
victim = next(f for f in bm.faces if f[layer] == 1)
bmesh.ops.delete(bm, geom=[victim], context="FACES_ONLY")
bmesh.update_edit_mesh(source.data, destructive=True)
assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
assert len(source.data.polygons) == 5
assert sorted(tuple(v.co) for v in source.data.vertices) == before_coords
assert sorted(v.value for v in source.data.attributes[".sculpt_face_set"].data) == [1, 1, 1, 1, 2]
with tempfile.TemporaryDirectory(prefix="t03_connected_") as folder:
    path = os.path.join(folder, "connected.blend")
    assert bpy.ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
    expected = persistence_signature()
    assert expected
    assert bpy.ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
    assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
    assert persistence_signature() == expected
print("T03_NATIVE_CONNECTED_FACE_REMOVE_PASS", flush=True)

# Native HR master metadata and preflight rejection (not a sample-value oracle).
source = fixture()
assert bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}
os.environ["BLENDER_SCULPT_POLYPAINT_MULTI_ATTRIBUTE"] = "1"
for name, rgb in (("T03_HR_A", (0.2, 0.4, 0.8)), ("T03_HR_B", (0.8, 0.3, 0.1))):
    assert bpy.ops.sculpt.multires_polypaint_attribute(action="ADD", name=name) == {"FINISHED"}
    assert bpy.ops.sculpt.multires_polypaint_attribute(action="FILL", name=name, fill_color=rgb) == {"FINISHED"}
    mod = bpy.context.object.modifiers["Multires"]
    assert mod.polypaint_attribute == name and mod.polypaint_level == 2

def master_metadata():
    mod = bpy.context.object.modifiers["Multires"]
    return (mod.polypaint_attribute, mod.polypaint_level,
            sorted((a.name, a.level) for a in mod.polypaint_attributes))

expected = master_metadata()
assert ("T03_HR_A", 2) in expected[2]

try:
    result = bpy.ops.sculpt.multires_polypaint_attribute(action="ADD", name="T03_HR_B")
except RuntimeError as exc:
    assert "valid unique" in str(exc), str(exc)
else:
    assert result == {"CANCELLED"}
assert master_metadata() == expected
with tempfile.TemporaryDirectory(prefix="t03_hr_masters_") as folder:
    path = os.path.join(folder, "masters.blend")
    assert bpy.ops.wm.save_as_mainfile(filepath=path) == {"FINISHED"}
    assert bpy.ops.wm.open_mainfile(filepath=path) == {"FINISHED"}
    assert master_metadata() == expected
    # Background file reload discards the explicitly initialized Undo stack.
    # Recreate the baseline using the public Undo operator, not a bypass.
    assert bpy.context.object.mode == "OBJECT"
    assert bpy.ops.ed.undo_push(message="T03 reopened HR masters baseline") == {"FINISHED"}
    assert bpy.ops.sculpt.multires_polypaint_attribute(action="SELECT", name="T03_HR_A") == {"FINISHED"}
    assert master_metadata()[0:2] == ("T03_HR_A", 2)
    assert ("T03_HR_B", 2) in master_metadata()[2]
print("T03_NATIVE_HR_MASTER_METADATA_PASS", flush=True)
