"""Native Multires multipass qualification; not a completed native test.

Run with ordinary Python:
  python full_bse_bake_multipass_ab.py --blender PATH --output DIR --size 64
Repeat at 512. Independent Blender processes for each candidate combination.
Checks exact raw tile parity against native single-map bake, destination
preflight, active node preservation and across-process candidate parity.
Does not certify high-resolution memory, asynchronous cancel or all modes.
"""
import argparse
import array
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import sys

FLAGS = (
    "BLENDER_MULTIRES_BAKE_REUSE_REFERENCE_V01",
    "BLENDER_MULTIRES_BAKE_REUSE_MESH_ARRAYS_V01",
    "BLENDER_MULTIRES_BAKE_RELEASE_HIGH_NORMALS_VSE03",
)
CASES = (
    ("Normal", "NORMALS", "OBJECT", True, "normal_node", None),
    ("Tangent", "VECTOR_DISPLACEMENT", "TANGENT", True, "vector_tangent_node", "vector_tangent_lowres"),
    ("Vector", "VECTOR_DISPLACEMENT", "OBJECT", False, "vector_object_node", "vector_object_lowres"),
    ("Scalar", "DISPLACEMENT", "OBJECT", False, "displacement_node", "displacement_lowres"),
)


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def tile_hash(im, size):
    pixels = array.array("f", [0]) * len(im.pixels)
    require(len(pixels) == size * size * 4, "tile extent")
    im.pixels.foreach_get(pixels)
    require(all(math.isfinite(x) for x in pixels), "nonfinite output")
    return dict(sha256=hashlib.sha256(memoryview(pixels).cast("B")).hexdigest(),
                covered=sum(x > 0.5 for x in memoryview(pixels)[3::4]))


def image_hashes(im, size):
    # Image.pixels reads the first tile, not active_index. Disposable fixture.
    result = []
    for number in (1001, 1002):
        tile = im.tiles[0]
        require(tile.number == number, "tile identity")
        result.append(dict(tile=number, **tile_hash(im, size)))
        if number == 1001:
            im.tiles.remove(tile)
            require(len(im.tiles) == 1 and im.tiles[0].number == 1002, "second tile retained")
    return result


def native(output, size):
    import bpy
    require(bpy.app.background, "run in background")
    bpy.ops.wm.read_factory_settings(use_empty=True)
    mesh = bpy.data.meshes.new("Batch")
    mesh.from_pydata([(-1,-1,0),(0,-1,.1),(1,-1,0),(-1,1,.15),(0,1,.35),(1,1,-.12)],
                     [], [(0,1,4,3),(1,2,5,4)])
    mesh.update()
    ob = bpy.data.objects.new("Batch", mesh)
    bpy.context.collection.objects.link(ob)
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    uv = mesh.uv_layers.new(name="UVMap")
    uv_values = [.1,.1,.8,.1,.8,.8,.1,.8,1.1,.1,1.8,.1,1.8,.8,1.1,.8]
    if hasattr(uv, "uv"):
        uv.uv.foreach_set("vector", uv_values)
    else:
        uv.data.foreach_set("uv", uv_values)
    materials = []
    for i in range(2):
        mat = bpy.data.materials.new(f"BatchMat{i}")
        mat.use_nodes = True
        mesh.materials.append(mat)
        mesh.polygons[i].material_index = i
        mesh.polygons[i].use_smooth = True
        materials.append(mat)
    modifier = ob.modifiers.new("Multires", "MULTIRES")
    for _ in range(3):
        require(bpy.ops.object.multires_subdivide(modifier=modifier.name) == {"FINISHED"}, "subdivide")
    modifier.render_levels = 3
    tex = bpy.data.textures.new("BatchClouds", type="CLOUDS")
    tex.noise_scale = 0.37
    modifier.sculpt_displacement_texture = tex
    modifier.sculpt_displacement_strength = 0.19
    modifier.sculpt_displacement_midlevel = 0.5
    modifier.use_sculpt_displacement = True
    settings = bpy.context.scene.render.bake
    settings.use_multires = True
    settings.use_clear = True
    # Exercise filtering as well as geometry mapping. Native normals use EXTEND.
    settings.margin = 2
    settings.margin_type = "ADJACENT_FACES"
    source_positions = [tuple(v.co) for v in mesh.vertices]
    source_uv = tuple(uv_values)

    def add_target(mat, name, suffix):
        im = bpy.data.images.new(name + suffix, width=size, height=size,
                                 alpha=True, float_buffer=True, tiled=True)
        im.alpha_mode = "STRAIGHT"
        im.colorspace_settings.name = "Non-Color"
        with bpy.context.temp_override(edit_image=im):
            require(bpy.ops.image.tile_add(number=1002, count=1, fill=True,
                        width=size, height=size, color=(0,0,0,0)) == {"FINISHED"}, "fill UDIM")
        require([tile.number for tile in im.tiles] == [1001,1002], "tile inventory")
        require(all(tuple(tile.size) == (size,size) and tile.channels == 4 for tile in im.tiles),
                "tile layout")
        node = mat.node_tree.nodes.new("ShaderNodeTexImage")
        node.name = name
        require(node.name == name, "destination name changed")
        node.image = im
        return node, im

    def activate(mat, node):
        for other in mat.node_tree.nodes:
            other.select = False
        node.select = True
        mat.node_tree.nodes.active = node

    def rejected(kwargs, message):
        try:
            status = bpy.ops.object.bake_multires_multipass("EXEC_DEFAULT", **kwargs)
        except RuntimeError as err:
            require(message in str(err), f"unexpected refusal: {err}")
        else:
            require(status == {"CANCELLED"}, "invalid batch accepted")

    results = []
    for level in (0,1,2):
        modifier.levels = level
        targets = {}
        ref_targets = {}
        kwargs = {}
        for label, kind, space, lowres, prop, lowprop in CASES:
            kwargs[prop] = label + "Batch"
            if lowprop:
                kwargs[lowprop] = lowres
            targets[label] = [add_target(mat, label + "Batch", f"_{level}_{i}")
                              for i, mat in enumerate(materials)]
            ref_targets[label] = [add_target(mat, label + "Single", f"_{level}_{i}")
                                  for i, mat in enumerate(materials)]
        # Missing or cross-pass aliased destinations must reject before any write.
        for mat, (node, _) in zip(materials, ref_targets["Normal"]):
            activate(mat, node)
        all_targets = [im for pairs in targets.values() for _, im in pairs]
        active_before = [mat.node_tree.nodes.active.name for mat in materials]
        initial = [tile_hash(im, size) for im in all_targets]
        missing = dict(kwargs, displacement_node="MissingDestination")
        rejected(missing, "Invalid or shared destination")
        alias = dict(kwargs, displacement_node=kwargs["normal_node"])
        rejected(alias, "Invalid or shared destination")
        require(initial == [tile_hash(im, size) for im in all_targets], "refusal wrote first tile")
        require(active_before == [mat.node_tree.nodes.active.name for mat in materials],
                "refusal changed active nodes")

        # Ordinary single-map operator remains the reference route.
        for label, kind, space, lowres, _, _ in CASES:
            for mat, (node, _) in zip(materials, ref_targets[label]):
                activate(mat, node)
            settings.type = kind
            settings.displacement_space = space
            settings.use_lores_mesh = lowres
            bpy.context.view_layer.update()
            require(bpy.ops.object.bake_image("EXEC_DEFAULT") == {"FINISHED"}, "single " + label)
        active_before = [mat.node_tree.nodes.active.name for mat in materials]
        bake_before = (settings.type, settings.displacement_space, settings.use_lores_mesh)
        require(bpy.ops.object.bake_multires_multipass("EXEC_DEFAULT", **kwargs) == {"FINISHED"},
                "multipass")
        require(active_before == [mat.node_tree.nodes.active.name for mat in materials],
                "multipass changed active nodes")
        require(bake_before == (settings.type, settings.displacement_space, settings.use_lores_mesh),
                "multipass changed single-map settings")
        for label, kind, _, _, _, _ in CASES:
            for i, ((_, batch_image), (_, single_image)) in enumerate(
                    zip(targets[label], ref_targets[label])):
                actual = image_hashes(batch_image, size)
                expected = image_hashes(single_image, size)
                require(actual == expected, f"exact parity {label} L{level} material {i}")
                if kind != "DISPLACEMENT":
                    require(actual[i]["covered"] > 0, "empty occupied tile")
                    require(actual[1-i]["covered"] == 0, "unexpected unoccupied tile")
                results.append(dict(level=level, label=label, material=i, tiles=actual))
        for pairs in (*targets.values(), *ref_targets.values()):
            for mat, (node, im) in zip(materials, pairs):
                mat.node_tree.nodes.remove(node)
                bpy.data.images.remove(im)
        require(source_positions == [tuple(v.co) for v in mesh.vertices], "original cage changed")
        uv_after = [0.0] * len(source_uv)
        if hasattr(uv, "uv"):
            uv.uv.foreach_get("vector", uv_after)
        else:
            uv.data.foreach_get("uv", uv_after)
        require(all(abs(a-b) < 1e-6 for a,b in zip(source_uv, uv_after)), "original UV changed")
    output.write_text(json.dumps(dict(size=size, results=results), indent=2))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--blender")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--size", type=int, choices=(64,512), default=64)
    parser.add_argument("--native", action="store_true")
    args = parser.parse_args(sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else sys.argv[1:])
    if args.native:
        native(args.output, args.size)
        return
    require(args.blender, "--blender required")
    args.output.mkdir(parents=True, exist_ok=True)
    summary = args.output / "summary.json"
    if summary.exists():
        summary.unlink()
    runs = {}
    for name, enabled in (("reference", ()), ("reference_reuse", FLAGS[:1]),
                          ("arrays", FLAGS[:2]), ("retire_normals", FLAGS[2:]),
                          ("combined", FLAGS)):
        env = os.environ.copy()
        # Freeze unrelated single-map candidates across independent processes.
        for flag in ("BLENDER_MULTIRES_BAKE_COMPACT_OWNER_V01",
                     "BLENDER_MULTIRES_BAKE_RELEASE_SCRATCH_VSE03",
                     "BLENDER_MULTIRES_BAKE_IMAGE_INDEX_V01",
                     "BLENDER_MULTIRES_BAKE_BATCH_REDUCE_V01",
                     "BLENDER_MULTIRES_BAKE_UV_CULL_V01",
                     "BLENDER_MULTIRES_BAKE_REUSE_OWNER_V01",
                     "BLENDER_MULTIRES_BAKE_DETACH_EVALUATOR_V01",
                     "BLENDER_MULTIRES_BAKE_RELEASE_SAMPLED_CCG_V01",
                     "BLENDER_MULTIRES_BAKE_PARALLEL_NORMALIZE_V01",
                     "BLENDER_MULTIRES_BAKE_SINGLE_INIT_V01",
                     "BLENDER_MULTIRES_BAKE_REUSE_CPU_ASSETS_V01"):
            env[flag] = "0"
        env["BLENDER_MULTIRES_BAKE_REUSE_TANGENTS_V01"] = "1"
        for flag in FLAGS:
            env[flag] = "1" if flag in enabled else "0"
        env["BLENDER_MULTIRES_BAKE_SS"] = "4"
        for flag in ("BLENDER_MULTIRES_BAKE_UV_COVERAGE", "BLENDER_MULTIRES_BAKE_NORMAL_CYCLES_TBN",
                     "BLENDER_MULTIRES_BAKE_VECTOR_CYCLES_TBN"):
            env[flag] = "1"
        env["BLENDER_EXTENDED_BAKE_PROFILE"] = "1"
        env["BLENDER_MULTIRES_BAKE_STAGE_OUTPUT_V01"] = "1"
        env["BLENDER_MULTIRES_BAKE_STAGE_MIB"] = "128"
        report = args.output / (name + ".json")
        if report.exists():
            report.unlink()
        with (args.output / (name + ".log")).open("w") as log:
            subprocess.run([args.blender, "--background", "--factory-startup", "--python-exit-code", "1",
                            "--python", str(Path(__file__).resolve()), "--", "--native",
                            "--output", str(report), "--size", str(args.size)], env=env,
                           stdout=log, stderr=subprocess.STDOUT, check=True)
        runs[name] = json.loads(report.read_text())
        require(runs[name] == runs["reference"], "batch candidate differs: " + name)
    summary.write_text(json.dumps(dict(size=args.size, candidates=list(runs),
                                     result="exact raw tile parity"), indent=2))
    print("PASS: native multipass and single-map parity; inspect logs for candidate activation.")


if __name__ == "__main__":
    main()
