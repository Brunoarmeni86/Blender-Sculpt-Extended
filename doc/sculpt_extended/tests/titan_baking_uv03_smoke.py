"""UV03-FINAL synthetic Polypaint coverage and grouped raster screening.

Run only after authorization, on an isolated candidate executable with
--background --factory-startup --disable-autoexec --python-exit-code 1.
No files are saved; no real sculpt master, WM async or release qualification.
"""
import bpy
import math
import os

bpy.ops.wm.read_factory_settings(use_empty=True)
mesh = bpy.data.meshes.new("UV03_Mesh")
mesh.from_pydata(
    [(0,0,0),(1,0,0),(1,1,0),(0,1,0),
     (2,0,0),(3,0,0),(3,1,0),(2,1,0)],
    [], [(0,1,2,3),(4,5,6,7)])
mesh.update()
obj = bpy.data.objects.new("UV03_Probe", mesh)
bpy.context.scene.collection.objects.link(obj)
bpy.context.view_layer.objects.active = obj
obj.select_set(True)
base = mesh.uv_layers.new(name="Base1001")
alternate = mesh.uv_layers.new(name="HighRows")
for poly in mesh.polygons:
    for corner, loop in enumerate(poly.loop_indices):
        u, v = [(0.125,0.125),(0.875,0.125),(0.875,0.875),(0.125,0.875)][corner]
        base.uv[loop].vector = (u, v)
        alternate.uv[loop].vector = (u+1, v) if poly.index == 0 else (u, v+90)
mesh.uv_layers.active = base
mod = obj.modifiers.new("UV03_Multires", "MULTIRES")
assert bpy.ops.object.multires_subdivide(modifier=mod.name) == {"FINISHED"}
for name, rgba in (("ColorA",(0.25,0.5,0.75,1.0)), ("ColorB",(0.8,0.2,0.4,1.0))):
    attr = mesh.color_attributes.new(name=name, type="FLOAT_COLOR", domain="CORNER")
    for value in attr.data:
        value.color = rgba

operator = bpy.ops.sculpt.multires_polypaint_uv_bake_v01
flags = ("BLENDER_POLYPAINT_DIRECT_V01", "BLENDER_POLYPAINT_PREPARED_V01",
         "BLENDER_POLYPAINT_GROUP_V01", "BLENDER_POLYPAINT_REGIONAL_V01",
         "BLENDER_POLYPAINT_OWNED_SNAPSHOT_V01")
saved = {key: os.environ.get(key) for key in flags}

def configure(*enabled):
    for key in flags:
        os.environ[key] = "1" if key in enabled else "0"

def invoke(**kwargs):
    before = {im.as_pointer() for im in bpy.data.images}
    result = operator(resolution=64, samples=4, margin=0, **kwargs)
    assert result == {"FINISHED"}, result
    assert mesh.uv_layers.active.name == "Base1001"
    return [im for im in bpy.data.images if im.as_pointer() not in before]

def snapshot(image):
    assert image.source != "TILED"
    data = tuple(image.pixels[:])
    assert len(data) == 64*64*4 and all(math.isfinite(x) for x in data)
    return data

def assert_pixels(data, rgba):
    center = (32*64+32)*4
    assert max(abs(a-b) for a,b in zip(data[center:center+4], rgba)) < 2e-5
    assert data[3] == 0.0, "Outside UV must remain transparent"

def cleanup(images):
    for image in images:
        bpy.data.images.remove(image)

def assert_equal(a, b):
    assert len(a) == len(b)
    delta = max(abs(x-y) for x,y in zip(a,b))
    assert delta <= 2e-6, delta

try:
    expected = {}
    configure()
    for name, rgba in (("ColorA",(0.25,0.5,0.75,1.0)), ("ColorB",(0.8,0.2,0.4,1.0))):
        images = invoke(attribute=name, uv_map="Base1001", auto_udim=False, tile=1001)
        assert len(images) == 1
        expected[name] = snapshot(images[0])
        assert_pixels(expected[name], rgba)
        cleanup(images)
    for lane in ((), ("BLENDER_POLYPAINT_DIRECT_V01",),
                 ("BLENDER_POLYPAINT_PREPARED_V01","BLENDER_POLYPAINT_REGIONAL_V01")):
        configure(*lane)
        images = invoke(attribute="ColorA", attribute_2="ColorB",
                        uv_map="Base1001", auto_udim=False, tile=1001)
        assert len(images) == 2
        secondary = [im for im in images if "ColorB" in im.name]
        assert len(secondary) == 1, [im.name for im in images]
        primary = next(im for im in images if im != secondary[0])
        assert_equal(expected["ColorA"], snapshot(primary))
        assert_equal(expected["ColorB"], snapshot(secondary[0]))
        cleanup(images)
    for lane in ((), ("BLENDER_POLYPAINT_OWNED_SNAPSHOT_V01",
                      "BLENDER_POLYPAINT_REGIONAL_V01")):
        configure(*lane)
        images = invoke(attribute="ColorA", attribute_2="ColorB",
                        uv_map="HighRows", auto_udim=True)
        assert len(images) == 2
        for image in images:
            assert image.source == "TILED"
            assert {tile.number for tile in image.tiles} == {1002,1901}
        cleanup(images)
    configure()
    before = {im.as_pointer() for im in bpy.data.images}
    try:
        result = operator(attribute="ColorA", uv_map="MissingUV",
                          resolution=64, auto_udim=True)
    except RuntimeError as error:
        assert "UV" in str(error), str(error)
    else:
        assert result == {"CANCELLED"}, result
    assert {im.as_pointer() for im in bpy.data.images} == before
    assert mesh.uv_layers.active.name == "Base1001"
finally:
    for key, value in saved.items():
        if value is None:
            os.environ.pop(key, None)
        else:
            os.environ[key] = value
print("TITAN_UV03_SYNTHETIC_SCREEN_PASS")
