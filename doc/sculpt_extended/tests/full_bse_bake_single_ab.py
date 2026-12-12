"""Run normal single-map Multires Bake in isolated Blender processes.

Usage: python full_bse_bake_single_ab.py --blender /path/to/blender --output /path/to/results
Tests candidate flags individually and cumulatively, keeping HQ sampling fixed.
Native test kit, not a certificate of a completed native run.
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
import time

FLAGS = (
    "BLENDER_MULTIRES_BAKE_COMPACT_OWNER_V01",
    "BLENDER_MULTIRES_BAKE_RELEASE_SCRATCH_VSE03",
    "BLENDER_MULTIRES_BAKE_RELEASE_HIGH_NORMALS_VSE03",
    "BLENDER_MULTIRES_BAKE_REUSE_TANGENTS_V01",
    "BLENDER_MULTIRES_BAKE_IMAGE_INDEX_V01",
    "BLENDER_MULTIRES_BAKE_BATCH_REDUCE_V01",
    "BLENDER_MULTIRES_BAKE_UV_CULL_V01",
    "BLENDER_MULTIRES_BAKE_REUSE_OWNER_V01",
    "BLENDER_MULTIRES_BAKE_DETACH_EVALUATOR_V01",
    "BLENDER_MULTIRES_BAKE_RELEASE_SAMPLED_CCG_V01",
    "BLENDER_MULTIRES_BAKE_STAGE_OUTPUT_V01",
    "BLENDER_MULTIRES_BAKE_PARALLEL_NORMALIZE_V01",
    "BLENDER_MULTIRES_BAKE_SINGLE_INIT_V01",
    "BLENDER_MULTIRES_BAKE_REUSE_CPU_ASSETS_V01",
)

def require(condition, message):
    if not condition:
        raise RuntimeError(message)

def native(output, size):
    import bpy
    require(bpy.app.background, "Run in background")
    bpy.ops.wm.read_factory_settings(use_empty=True)
    mesh = bpy.data.meshes.new("BakeAB")
    vertices = [(-1,-1,0),(0,-1,.1),(1,-1,0),(-1,1,.15),(0,1,.35),(1,1,-.12)]
    mesh.from_pydata(vertices, [], [(0,1,4,3),(1,2,5,4)])
    mesh.update()
    ob = bpy.data.objects.new("BakeAB", mesh)
    bpy.context.collection.objects.link(ob)
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob
    uv = mesh.uv_layers.new(name="UVMap")
    uv_values = [.1,.1,.8,.1,.8,.8,.1,.8,1.1,.1,1.8,.1,1.8,.8,1.1,.8]
    if hasattr(uv,"uv"):
        uv.uv.foreach_set("vector", uv_values)
    else:
        uv.data.foreach_set("uv", uv_values)
    nodes = []
    for i in range(2):
        mat = bpy.data.materials.new(f"ABMaterial{i}")
        mat.use_nodes = True
        mesh.materials.append(mat)
        node = mat.node_tree.nodes.new("ShaderNodeTexImage")
        mat.node_tree.nodes.active = node
        node.select = True
        nodes.append(node)
        mesh.polygons[i].material_index = i
        mesh.polygons[i].use_smooth = True
    m = ob.modifiers.new("Multires","MULTIRES")
    for _ in range(3):
        require(bpy.ops.object.multires_subdivide(modifier=m.name)=={"FINISHED"}, "subdivide")
    m.render_levels=3
    # A non-flat procedural field exercises actual high/low displacement;
    # persistent sculpted HR payloads are covered by separate Q5 fixtures.
    tex=bpy.data.textures.new("BakeAB_Clouds",type="CLOUDS")
    tex.noise_scale=0.37
    m.sculpt_displacement_texture=tex
    m.sculpt_displacement_strength=0.19
    m.sculpt_displacement_midlevel=0.5
    m.use_sculpt_displacement=True
    settings=bpy.context.scene.render.bake
    settings.use_multires=True
    settings.use_clear=True
    settings.margin=0
    results=[]
    for level in (0,1,2):
        m.levels=level
        for kind,space,lores in (("NORMALS","OBJECT",True),
                                 ("VECTOR_DISPLACEMENT","OBJECT",True),
                                 ("VECTOR_DISPLACEMENT","TANGENT",False),
                                 ("DISPLACEMENT","OBJECT",False)):
            settings.type=kind
            settings.displacement_space=space
            settings.use_lores_mesh=lores
            images=[]
            for i,node in enumerate(nodes):
                im=bpy.data.images.new(f"AB_{level}_{kind}_{i}",width=size,height=size,
                                       alpha=True,float_buffer=True,tiled=True)
                im.alpha_mode="STRAIGHT"
                im.colorspace_settings.name="Non-Color"
                # Collection.new creates only a descriptor. Fill explicitly
                # using the native operator and verify both resident extents.
                require(len(im.pixels)==size*size*4,"first tile extent")
                with bpy.context.temp_override(edit_image=im):
                    require(bpy.ops.image.tile_add(number=1002, count=1, fill=True,
                            width=size, height=size, color=(0,0,0,0))=={"FINISHED"},
                            "fill second tile")
                require([tile.number for tile in im.tiles]==[1001,1002],"tile inventory")
                require(all(tuple(tile.size)==(size,size) and tile.channels==4
                            for tile in im.tiles),"tile layout")
                node.image=im
                images.append(im)
            bpy.context.view_layer.update()
            start=time.perf_counter()
            require(bpy.ops.object.bake_image("EXEC_DEFAULT")=={"FINISHED"},f"bake {kind} L{level}")
            elapsed=time.perf_counter()-start
            tiles=[]
            for i,im in enumerate(images):
                # RNA Image.pixels passes a null ImageUser, so it always
                # reads the first tile, regardless of active_index. This
                # disposable fixture removes the first tile AFTER hashing it,
                # leaving the second cached tile as first; no EXR conversion.
                for tile_number in (1001,1002):
                    tile=im.tiles[0]
                    require(tile.number==tile_number,"readback tile identity")
                    pixels=array.array("f",[0])*len(im.pixels)
                    im.pixels.foreach_get(pixels)
                    require(len(pixels)==size*size*4,f"tile buffer extent {tile_number}")
                    require(all(math.isfinite(x) for x in pixels),"non-finite output")
                    covered=sum(x>0.5 for x in pixels[3::4])
                    # The occupied tile must be nonempty; an unoccupied tile must remain clear.
                    expected=(tile_number==1001+i)
                    # Alpha conventions for scalar images require native inspection; record coverage,
                    # and require nonvacuous alpha for HQ normal/vector routes only.
                    if kind!="DISPLACEMENT":
                        require((covered>0)==expected,"unexpected island coverage")
                    tiles.append(dict(material=i,tile=tile_number,covered=covered,
                                      sha256=hashlib.sha256(memoryview(pixels).cast("B")).hexdigest()))
                    del pixels
                    if tile_number==1001:
                        im.tiles.remove(tile)
                        require(len(im.tiles)==1 and im.tiles[0].number==1002,
                                "second tile retained")
                bpy.data.images.remove(im)
            results.append(dict(level=level,kind=kind,space=space,lores=lores,tiles=tiles,seconds=elapsed))
    output.write_text(json.dumps(dict(version=bpy.app.version_string,size=size,results=results),indent=2))

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--blender")
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--native",action="store_true")
    parser.add_argument("--size",type=int,default=64,choices=(64,512,1024,2048,4096,8192))
    args=parser.parse_args(sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else sys.argv[1:])
    if args.native:
        native(args.output,args.size)
        return
    require(args.blender,"--blender required")
    args.output.mkdir(parents=True,exist_ok=True)
    reports={}
    for name,enabled in [("reference",()),*((flag,(flag,)) for flag in FLAGS),("combined",FLAGS)]:
        env=os.environ.copy()
        for flag in FLAGS:
            env[flag]="1" if flag in enabled else "0"
        env["BLENDER_MULTIRES_BAKE_SS"]="4"
        for flag in ("BLENDER_MULTIRES_BAKE_UV_COVERAGE","BLENDER_MULTIRES_BAKE_NORMAL_CYCLES_TBN",
                     "BLENDER_MULTIRES_BAKE_VECTOR_CYCLES_TBN"):
            env[flag]="1"
        env["BLENDER_MULTIRES_BAKE_REUSE_REFERENCE_V01"]="0"
        env["BLENDER_EXTENDED_BAKE_PROFILE"]="1"
        # Four float RGBA tiles in one pass. Budget only staged pixels,
        # not total memory; large cases require explicit host headroom.
        env["BLENDER_MULTIRES_BAKE_STAGE_MIB"]=str(max(128,4*16*args.size**2//(1024**2)))
        path=args.output/(name+".json")
        if path.exists():
            path.unlink()
        with (args.output/(name+".log")).open("w") as log:
            subprocess.run([args.blender,"--background","--factory-startup","--python-exit-code","1",
                            "--python",str(Path(__file__).resolve()),"--","--native","--output",str(path),"--size",str(args.size)],
                           env=env,stdout=log,stderr=subprocess.STDOUT,check=True)
        reports[name]=json.loads(path.read_text())
    require(all(report["size"]==args.size for report in reports.values()),"size mismatch")
    reference=reports["reference"]["results"]
    differences=[]
    for name,report in reports.items():
        require(len(report["results"])==len(reference),"case count mismatch")
        for a,b in zip(reference,report["results"]):
            if {k:v for k,v in a.items() if k!="seconds"}!={k:v for k,v in b.items() if k!="seconds"}:
                differences.append(dict(candidate=name,level=a["level"],kind=a["kind"],space=a["space"],lores=a["lores"]))
    (args.output/"summary.json").write_text(json.dumps(dict(differences=differences,
        seconds={k:sum(r["seconds"] for r in v["results"]) for k,v in reports.items()}),indent=2))
    require(not differences,f"Native exact output differences: {differences}")
    print("PASS: native single-map raw tile hash parity; inspect timings and memory separately.")

if __name__=="__main__":
    main()
