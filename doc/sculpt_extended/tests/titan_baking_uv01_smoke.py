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
print("TITAN_UV01_SMOKE_PASS")
