"""TITAN UV01 geometry-map selection and UDIM smoke; run only on authorization.

Creates synthetic mesh and images in a fresh Blender. No project files saved.
Checks output identities/tile sets and unchanged original active UV, not pixel equivalence.
"""
import bpy

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.render.bake.use_multires = True
mesh = bpy.data.meshes.new("UV01_Mesh")
mesh.from_pydata(
    [(0,0,0),(1,0,0),(1,1,0),(0,1,0),
     (2,0,0),(3,0,0),(3,1,0),(2,1,0)],
    [], [(0,1,2,3),(4,5,6,7)])
mesh.update()
obj = bpy.data.objects.new("UV01_Probe", mesh)
scene.collection.objects.link(obj)
bpy.context.view_layer.objects.active = obj
obj.select_set(True)
mesh.uv_layers.new(name="Base1001")
mesh.uv_layers.new(name="AlternateUDIM")
base = mesh.uv_layers["Base1001"]
alternate = mesh.uv_layers["AlternateUDIM"]
coords = [(0.15,0.15),(0.85,0.15),(0.85,0.85),(0.15,0.85)]
for poly in mesh.polygons:
    for corner, loop in enumerate(poly.loop_indices):
        u,v = coords[corner]
        base.uv[loop].vector = (u,v)
        alternate.uv[loop].vector = (u+1,v) if poly.index == 0 else (u,v+1)
mesh.uv_layers.active = base
mod = obj.modifiers.new("UV01_Multires", "MULTIRES")
assert bpy.ops.object.multires_subdivide(modifier=mod.name) == {"FINISHED"}

before = {im.name for im in bpy.data.images}
result = bpy.ops.object.bake_multires_multipass(
    use_map_selection=True, create_new_images=True, auto_udim=True,
    geometry_uv_map=alternate.name, geometry_resolution=64,
    bake_normal=True, bake_vector_tangent=False, bake_vector_object=False,
    bake_displacement=False, polypaint=False)
assert result == {"FINISHED"}, result
created = [im for im in bpy.data.images if im.name not in before]
assert len(created) == 1, [im.name for im in created]
assert created[0].name.startswith("UV01_Probe - Normal")
assert created[0].source == "TILED"
assert {t.number for t in created[0].tiles} == {1002,1011}
assert mesh.uv_layers.active.name == base.name

# Explicit 1001-only request retains the legacy non-tiled destination path.
before = {im.name for im in bpy.data.images}
result = bpy.ops.object.bake_multires_multipass(
    use_map_selection=True, create_new_images=True, auto_udim=False,
    geometry_uv_map=base.name, geometry_resolution=64,
    bake_normal=True, bake_vector_tangent=False, bake_vector_object=False,
    bake_displacement=False, polypaint=False)
assert result == {"FINISHED"}, result
created = [im for im in bpy.data.images if im.name not in before]
assert len(created) == 1 and created[0].source != "TILED", [im.name for im in created]
assert mesh.uv_layers.active.name == base.name

# Explicit existing-image selection cannot silently drop required tiles.
material = bpy.data.materials.new("UV01_Material")
material.use_nodes = True
obj.data.materials.append(material)
node = material.node_tree.nodes.new("ShaderNodeTexImage")
node.image = created[0]
before = {im.name for im in bpy.data.images}
try:
    result = bpy.ops.object.bake_multires_multipass(
        use_map_selection=True, create_new_images=False,
        protect_existing_images=False,
        geometry_uv_map=alternate.name, bake_normal=True, normal_node=node.name,
        bake_vector_tangent=False, bake_vector_object=False,
        bake_displacement=False, polypaint=False)
except RuntimeError as error:
    assert "Missing UDIM" in str(error), str(error)
else:
    assert result == {"CANCELLED"}, result
assert {im.name for im in bpy.data.images} == before
assert mesh.uv_layers.active.name == base.name
# Numerically compare native and detached geometry, with two reference classes.
# The workflow checks the real routing receipt and repeats with a zero budget.
import math
import os

mod.levels = 0
bpy.context.view_layer.update()
for poly in mesh.polygons:
    for corner, loop in enumerate(poly.loop_indices):
        u, v = coords[corner]
        base.uv[loop].vector = (0.5 * u + 0.5 * poly.index, v)
mesh.update()
labels = ("Normal", "Vector Tangent", "Vector Object", "Displacement")

def group_pixels(detached):
    before = {im.name for im in bpy.data.images}
    result = bpy.ops.object.bake_multires_multipass(
        use_map_selection=True, create_new_images=True, auto_udim=False,
        geometry_uv_map=base.name, geometry_resolution=64,
        bake_normal=True, bake_vector_tangent=True, bake_vector_object=True,
        bake_displacement=True, vector_tangent_lowres=False,
        vector_object_lowres=False, displacement_lowres=False,
        experimental_detached_group=detached, experimental_gui_fusion=False,
        polypaint=False)
    assert result == {"FINISHED"}, result
    fresh = [im for im in bpy.data.images if im.name not in before]
    assert len(fresh) == len(labels), [im.name for im in fresh]
    snapshots = {}
    for label in labels:
        matches = [im for im in fresh if im.name.startswith("UV01_Probe - " + label)]
        assert len(matches) == 1, (label, [im.name for im in fresh])
        im = matches[0]
        assert im.use_fake_user and tuple(im.size) == (64, 64), im.name
        pixels = list(im.pixels)
        assert len(pixels) == 64 * 64 * 4 and all(math.isfinite(x) for x in pixels), label
        snapshots[label] = pixels
    for im in fresh:
        bpy.data.images.remove(im)
    assert mesh.uv_layers.active.name == base.name
    return snapshots

native = group_pixels(False)
detached = group_pixels(True)
for label in labels:
    delta = max(abs(a - b) for a, b in zip(native[label], detached[label]))
    print("TITAN_DETACHED_AB", label, "max_delta", delta)
    assert delta <= 1e-5, (label, delta)
print("TITAN_DETACHED_AB_PASS")

print("TITAN_UV01_SMOKE_PASS")
