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
mesh.uv_layers.new(name="Base1001")
mesh.uv_layers.new(name="HighRows")
base = mesh.uv_layers["Base1001"]
alternate = mesh.uv_layers["HighRows"]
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
    # Multipass receives unpublished outputs directly and adopts only after
    # every group succeeds. A group on a different manual tile must fail
    # after the first group; check rollback both with and without geometry.
    bpy.context.scene.render.bake.use_multires = True
    multipass = bpy.ops.object.bake_multires_multipass
    sentinel = bpy.data.images.new("UV04_Preexisting", width=4, height=4)
    sentinel.use_fake_user = True
    original = {im.as_pointer() for im in bpy.data.images}
    original_users = sentinel.users

    def multipass_args(geometry=False, **overrides):
        args = dict(
            use_map_selection=True, create_new_images=True,
            geometry_uv_map="Base1001", geometry_resolution=64,
            bake_normal=geometry, bake_vector_tangent=False,
            bake_vector_object=False, bake_displacement=False,
            polypaint=True, polypaint_attribute="ColorA",
            polypaint_enabled_2=True, polypaint_attribute_2="ColorB",
            polypaint_uv_map="Base1001", polypaint_resolution=64,
            polypaint_samples=4, polypaint_margin=0,
            polypaint_auto_udim=False, polypaint_tile=1001)
        args.update(overrides)
        return args

    def assert_original():
        assert {im.as_pointer() for im in bpy.data.images} == original
        assert sentinel.use_fake_user and sentinel.users == original_users
        assert mesh.uv_layers.active.name == "Base1001"

    for geometry in (False, True):
        # Same group, then two groups (different margin, unchanged interior).
        for settings in ({}, {"polypaint_margin_2": 1}):
            result = multipass(**multipass_args(geometry, **settings))
            assert result == {"FINISHED"}, result
            images = [im for im in bpy.data.images if im.as_pointer() not in original]
            assert len(images) == 2 + int(geometry), [im.name for im in images]
            assert all(im.use_fake_user and im.users == 1 for im in images)
            # Single-tile primary images intentionally have generic names,
            # including the primary of a second group. Match color by pixels.
            color_images = [im for im in images if im.name.startswith("PolypaintBake.")]
            assert len(color_images) == 2, [im.name for im in images]
            data = [snapshot(im) for im in color_images]
            center = (32*64+32)*4
            data.sort(key=lambda pixels: pixels[center])
            assert_pixels(data[0], (0.25,0.5,0.75,1.0))
            assert_pixels(data[1], (0.8,0.2,0.4,1.0))
            cleanup(images)
            assert_original()

        # The second group's tile has no covered subpixel for Base1001.
        # This is deliberately not a malformed UV rejected by preflight.
        try:
            result = multipass(**multipass_args(geometry, polypaint_tile_2=1002))
        except RuntimeError as error:
            assert "Multipass phase" in str(error), str(error)
        else:
            assert result == {"CANCELLED"}, result
        assert_original()

    result = multipass(**multipass_args(
        polypaint_auto_udim=True, polypaint_uv_map="HighRows"))
    assert result == {"FINISHED"}, result
    images = [im for im in bpy.data.images if im.as_pointer() not in original]
    assert len(images) == 2
    for image in images:
        assert image.use_fake_user and image.users == 1
        assert image.source == "TILED"
        assert {tile.number for tile in image.tiles} == {1002,1901}
    cleanup(images)
    assert_original()
    bpy.data.images.remove(sentinel)
finally:
    for key, value in saved.items():
        if value is None:
            os.environ.pop(key, None)
        else:
            os.environ[key] = value
print("TITAN_UV03_SYNTHETIC_SCREEN_PASS")
