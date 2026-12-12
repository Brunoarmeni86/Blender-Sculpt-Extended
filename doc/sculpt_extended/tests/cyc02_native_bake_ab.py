"""Native Cycles CPU baseline/candidate bake comparison; no Multires CPU baker.

Run outside Blender: python cyc02_native_bake_ab.py --baseline OLD_BLENDER
--candidate NEW_BLENDER --output DIR --size 64
Use matching Release builds, dependencies, CPU and thread settings.
Test source and diagnostic receipts, not an already completed native run.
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


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def native(output, size):
    import bpy
    require(bpy.app.background, "background required")
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = 4
    scene.cycles.seed = 13
    scene.cycles.use_adaptive_sampling = False
    scene.cycles.use_denoising = False
    scene.render.threads_mode = "FIXED"
    scene.render.threads = 1
    settings = scene.render.bake
    settings.use_multires = False
    settings.use_clear = True
    settings.margin = 0

    def add_mesh(name, location, scale):
        bpy.ops.mesh.primitive_cube_add(size=2, location=location)
        ob = bpy.context.object
        ob.name = name
        ob.scale = scale
        mat = bpy.data.materials.new(name + "_Mat")
        mat.use_nodes = True
        nodes = mat.node_tree.nodes
        nodes.clear()
        geo = nodes.new("ShaderNodeNewGeometry")
        emit = nodes.new("ShaderNodeEmission")
        surface = nodes.new("ShaderNodeOutputMaterial")
        mat.node_tree.links.new(geo.outputs["Pointiness"], emit.inputs["Color"])
        mat.node_tree.links.new(emit.outputs["Emission"], surface.inputs["Surface"])
        ob.data.materials.append(mat)
        image = bpy.data.images.new(name + "_Bake", width=size, height=size,
                                    alpha=True, float_buffer=True)
        image.colorspace_settings.name = "Non-Color"
        node = nodes.new("ShaderNodeTexImage")
        node.image = image
        nodes.active = node
        node.select = True
        return ob, image

    a, ia = add_mesh("A", (0,0,0), (1,1,1))
    b, ib = add_mesh("B", (5,0,0), (1.0,0.65,1.3))
    # A separate high source for the ordinary selected-to-active route.
    high, _ = add_mesh("High", (0,0,0), (1.02,1.02,1.02))
    high.hide_render = True

    def select(target, source=None):
        for ob in (a,b,high):
            ob.select_set(ob == target or ob == source)
        bpy.context.view_layer.objects.active = target

    def read_image(im):
        data = array.array("f", [0]) * len(im.pixels)
        require(len(data) == size*size*4, "image extent")
        im.pixels.foreach_get(data)
        require(all(math.isfinite(x) for x in data), "nonfinite image")
        covered = sum(x > 0.5 for x in memoryview(data)[3::4])
        require(covered > 0, "empty image")
        return dict(sha256=hashlib.sha256(memoryview(data).cast("B")).hexdigest(),
                    covered=covered)

    results = []
    for target, image, kind in ((a,ia,"EMIT"), (b,ib,"EMIT"), (a,ia,"NORMAL"),
                                (b,ib,"NORMAL"), (a,ia,"EMIT")):
        select(target)
        settings.use_selected_to_active = False
        bpy.context.view_layer.update()
        require(bpy.ops.object.bake("EXEC_DEFAULT", type=kind) == {"FINISHED"}, "bake " + kind)
        results.append(dict(target=target.name, kind=kind, selected_to_active=False,
                            **read_image(image)))
    high.hide_render = False
    select(a, high)
    settings.use_selected_to_active = True
    settings.cage_extrusion = 0.1
    settings.max_ray_distance = 0.2
    bpy.context.view_layer.update()
    require(bpy.ops.object.bake("EXEC_DEFAULT", type="NORMAL") == {"FINISHED"},
            "selected-to-active normal")
    results.append(dict(target=a.name, kind="NORMAL", selected_to_active=True, **read_image(ia)))
    output.write_text(json.dumps(dict(size=size, results=results), indent=2), encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline")
    parser.add_argument("--candidate")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--size", type=int, choices=(64,512), default=64)
    parser.add_argument("--native", action="store_true")
    args = parser.parse_args(sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else sys.argv[1:])
    if args.native:
        native(args.output,args.size)
        return
    require(args.baseline and args.candidate,"both build paths required")
    args.output.mkdir(parents=True,exist_ok=True)
    summary = args.output/"summary.json"
    if summary.exists():
        summary.unlink()
    reports = {}
    for name, executable in (("baseline",args.baseline),("candidate",args.candidate),
                             ("candidate_profile",args.candidate)):
        env = os.environ.copy()
        env["BLENDER_CYCLES_BAKE_PROFILE_V01"] = "1" if name.endswith("_profile") else "0"
        env["BLENDER_CYCLES_BAKE_DETAIL_V01"] = env["BLENDER_CYCLES_BAKE_PROFILE_V01"]
        report = args.output/(name+".json")
        if report.exists():
            report.unlink()
        with (args.output/(name+".log")).open("w") as log:
            subprocess.run([executable,"--background","--factory-startup","--python-exit-code","1",
                            "--python",str(Path(__file__).resolve()),"--","--native",
                            "--output",str(report),"--size",str(args.size)],
                           env=env,stdout=log,stderr=subprocess.STDOUT,check=True)
        reports[name] = json.loads(report.read_text())
    require(reports["baseline"] == reports["candidate"],"CPU candidate pixel difference")
    require(reports["candidate"] == reports["candidate_profile"],"diagnostics changed output")
    summary.write_text(json.dumps(dict(size=args.size, result="exact raw image parity",
                                       cases=len(reports["baseline"]["results"])),indent=2))
    print("PASS: native CPU bake fixture parity; separate GPU and large-scene tests required.")


if __name__ == "__main__":
    main()
