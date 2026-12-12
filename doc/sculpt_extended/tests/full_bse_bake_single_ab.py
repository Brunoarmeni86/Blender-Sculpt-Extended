"""Run normal single-map Multires Bake in isolated Blender processes.

Usage: python full_bse_bake_single_ab.py --blender /path/to/blender --output /path/to/results
Tests candidate flags individually and cumulatively, keeping HQ sampling fixed.
Use separate output directories for --mode parity and --mode profile.
Profile mode skips RNA pixel readback; its lifetime RSS includes setup and all cases.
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

MIB = 1024**2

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

def process_peak_rss_bytes():
    """OS process lifetime peak; never a per-bake allocation measurement."""
    if sys.platform == "win32":
        import ctypes
        from ctypes import wintypes

        class Counters(ctypes.Structure):
            _fields_ = [("cb", wintypes.DWORD), ("PageFaultCount", wintypes.DWORD)] + [
                (name, ctypes.c_size_t) for name in (
                    "PeakWorkingSetSize", "WorkingSetSize", "QuotaPeakPagedPoolUsage",
                    "QuotaPagedPoolUsage", "QuotaPeakNonPagedPoolUsage",
                    "QuotaNonPagedPoolUsage", "PagefileUsage", "PeakPagefileUsage")
            ]

        counters = Counters()
        counters.cb = ctypes.sizeof(counters)
        get_current_process = ctypes.WinDLL("kernel32").GetCurrentProcess
        get_current_process.restype = wintypes.HANDLE
        get_info = ctypes.WinDLL("psapi", use_last_error=True).GetProcessMemoryInfo
        get_info.argtypes = [wintypes.HANDLE, ctypes.POINTER(Counters), wintypes.DWORD]
        get_info.restype = wintypes.BOOL
        if not get_info(get_current_process(), ctypes.byref(counters), counters.cb):
            raise ctypes.WinError(ctypes.get_last_error())
        return int(counters.PeakWorkingSetSize)
    if sys.platform.startswith("linux") or sys.platform == "darwin":
        import resource
        peak = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
        return int(peak if sys.platform == "darwin" else peak * 1024)
    return None


def available_host_bytes():
    if sys.platform == "win32":
        import ctypes
        from ctypes import wintypes

        class MemoryStatus(ctypes.Structure):
            _fields_ = [("dwLength", wintypes.DWORD), ("dwMemoryLoad", wintypes.DWORD)] + [
                (name, ctypes.c_ulonglong) for name in (
                    "ullTotalPhys", "ullAvailPhys", "ullTotalPageFile",
                    "ullAvailPageFile", "ullTotalVirtual", "ullAvailVirtual",
                    "ullAvailExtendedVirtual")
            ]

        status = MemoryStatus()
        status.dwLength = ctypes.sizeof(status)
        query = ctypes.WinDLL("kernel32", use_last_error=True).GlobalMemoryStatusEx
        query.argtypes = [ctypes.POINTER(MemoryStatus)]
        query.restype = wintypes.BOOL
        if not query(ctypes.byref(status)):
            raise ctypes.WinError(ctypes.get_last_error())
        return int(status.ullAvailPhys)
    if sys.platform.startswith("linux"):
        for line in Path("/proc/meminfo").read_text().splitlines():
            if line.startswith("MemAvailable:"):
                return int(line.split()[1]) * 1024
    return None


def admission(size, mode, stage_mib, headroom_mib):
    # Four resident RGBA32F tiles plus one RNA readback in parity mode,
    # requested staging allowance and a conservative fixture margin.
    # This is NOT a hard process/OS memory cap or a full allocation model.
    tile_bytes = size * size * 16
    estimate = (4 + (mode == "parity")) * tile_bytes + (stage_mib + 1024) * MIB
    available = available_host_bytes()
    if size >= 2048:
        require(headroom_mib is not None, "2K+ requires explicit --host-headroom-mib")
        require(available is not None, "2K+ requires supported host memory query")
    if headroom_mib is not None:
        require(headroom_mib * MIB >= estimate, "declared headroom below fixture estimate")
    if available is not None:
        require(available >= estimate, "available host memory below fixture estimate")
    return dict(estimated_fixture_bytes=estimate, available_host_bytes=available)


def native(output, size, mode, stage_mib):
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
            peak_before = process_peak_rss_bytes() if mode == "profile" else None
            start=time.perf_counter()
            require(bpy.ops.object.bake_image("EXEC_DEFAULT")=={"FINISHED"},f"bake {kind} L{level}")
            elapsed=time.perf_counter()-start
            if mode == "profile":
                peak_after = process_peak_rss_bytes()
                for im in images:
                    bpy.data.images.remove(im)
                results.append(dict(level=level,kind=kind,space=space,lores=lores,
                                    seconds=elapsed,peak_before_bytes=peak_before,
                                    peak_after_bytes=peak_after))
                continue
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
                    covered=sum(x>0.5 for x in memoryview(pixels)[3::4])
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
    output.write_text(json.dumps(dict(version=bpy.app.version_string,size=size,mode=mode,
        stage_mib=stage_mib,results=results,
        process_peak_rss_bytes=process_peak_rss_bytes() if mode == "profile" else None),indent=2))

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--blender")
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--native",action="store_true")
    parser.add_argument("--size",type=int,default=64,choices=(64,512,1024,2048,4096,8192))
    parser.add_argument("--mode",choices=("parity","profile"),default="parity")
    parser.add_argument("--stage-mib",type=int,default=None,
                        help="Requested protected staging budget, not total memory")
    parser.add_argument("--host-headroom-mib",type=int,
                        help="Declared available RAM allowance; mandatory at 2K+")
    args=parser.parse_args(sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else sys.argv[1:])
    if args.size >= 2048:
        require(args.stage_mib is not None, "2K+ requires explicit --stage-mib")
    stage_mib = args.stage_mib if args.stage_mib is not None else 128
    require(stage_mib > 0, "positive stage budget required")
    if args.host_headroom_mib is not None:
        require(args.host_headroom_mib > 0, "positive headroom required")
    if args.native:
        require(os.environ.get("BLENDER_MULTIRES_BAKE_STAGE_MIB") == str(stage_mib),
                "native stage budget differs from launcher")
        # Parent checks before launching; recheck after Blender startup.
        admission(args.size,args.mode,stage_mib,args.host_headroom_mib)
        native(args.output,args.size,args.mode,stage_mib)
        return
    require(args.blender,"--blender required")
    args.output.mkdir(parents=True,exist_ok=True)
    reports={}
    admissions={}
    summary_path=args.output/"summary.json"
    if summary_path.exists():
        summary_path.unlink()
    for name,enabled in [("reference",()),*((flag,(flag,)) for flag in FLAGS),("combined",FLAGS)]:
        admissions[name]=admission(args.size,args.mode,stage_mib,args.host_headroom_mib)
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
        env["BLENDER_MULTIRES_BAKE_STAGE_MIB"]=str(stage_mib)
        path=args.output/(name+".json")
        if path.exists():
            path.unlink()
        command=[args.blender,"--background","--factory-startup","--python-exit-code","1",
                 "--python",str(Path(__file__).resolve()),"--","--native","--output",str(path),
                 "--size",str(args.size),"--mode",args.mode,"--stage-mib",str(stage_mib)]
        if args.host_headroom_mib is not None:
            command.extend(["--host-headroom-mib",str(args.host_headroom_mib)])
        with (args.output/(name+".log")).open("w") as log:
            subprocess.run(command,env=env,stdout=log,stderr=subprocess.STDOUT,check=True)
        reports[name]=json.loads(path.read_text())
    require(all(report["size"]==args.size and report["mode"]==args.mode and
                report["stage_mib"]==stage_mib for report in reports.values()),"run configuration mismatch")
    reference=reports["reference"]["results"]
    differences=[]
    for name,report in reports.items():
        require(len(report["results"])==len(reference),"case count mismatch")
        for a,b in zip(reference,report["results"]):
            keys=("level","kind","space","lores")
            require(all(a[k]==b[k] for k in keys),"case identity mismatch")
            if args.mode=="parity" and a["tiles"]!=b["tiles"]:
                differences.append(dict(candidate=name,level=a["level"],kind=a["kind"],space=a["space"],lores=a["lores"]))
    summary_path.write_text(json.dumps(dict(mode=args.mode, size=args.size,
        stage_mib=stage_mib, host_headroom_mib=args.host_headroom_mib,
        admissions=admissions, differences=differences if args.mode=="parity" else None,
        process_peak_rss_bytes={k:v["process_peak_rss_bytes"] for k,v in reports.items()},
        seconds={k:sum(r["seconds"] for r in v["results"]) for k,v in reports.items()}),indent=2))
    if args.mode=="parity":
        require(not differences,f"Native exact output differences: {differences}")
        print("PASS: native single-map raw tile hash parity.")
    else:
        print("PROFILE COMPLETE: process lifetime RSS peaks; no pixel parity checked.")

if __name__=="__main__":
    main()
