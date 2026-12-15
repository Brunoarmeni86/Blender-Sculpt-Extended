# SPDX-License-Identifier: GPL-2.0-or-later
"""Actual native L0 Multires baking on a disposable persisted corrected stack.

No save, no production admission, no claim of an independent pixel oracle.
The visibility response and repeat are necessary controls, not sufficient
to certify Axis/Low pixel accuracy. The native binder must admit R05.
"""
import argparse
from array import array
import hashlib
import json
import math
import os
from pathlib import Path
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parent))
from symfinal02_object_oracle_native import digest

PASSES = (("NORMALS","OBJECT",True),
          ("VECTOR_DISPLACEMENT","OBJECT",True),
          ("VECTOR_DISPLACEMENT","TANGENT",False),
          ("DISPLACEMENT","OBJECT",False))


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def worker(output):
    import bpy
    require(bpy.app.background and os.environ.get("BLENDER_MULTIRES_BAKE_CORRECTED_L0_R05") == "1",
            "isolated background R05 required")
    obj = bpy.data.objects.get("SYM01_CORRECTED_DISPOSABLE")
    require(obj is not None and obj.mode == "OBJECT" and len(obj.modifiers) == 1,
            "published fixture in Object mode")
    mesh = obj.data
    m = obj.modifiers[0]
    require(m.name == "RC2_Q09_CORRECTED_FIXTURE" and m.total_levels == 3 and
            len(m.sculpt_layers) == 2 and len(mesh.vertices) == 12 and len(mesh.loops) == 40,
            "pinned fixture extent")
    active = m.sculpt_layers[m.active_sculpt_layer_index]
    require(active.name == "SYM01_ACTIVE" and active.visible and active.residual_stage_count > 0,
            "persisted active corrected layer")
    identity = [(x.name,x.sculpt_uid,x.residual_stage_count,x.strength) for x in m.sculpt_layers]
    for ob in bpy.context.selected_objects:
        ob.select_set(False)
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    # Distinct UV islands, no overlaps, no output outside the disposable
    # process. Original correction keys use corner identity, not UV values.
    uv = mesh.uv_layers.new(name="SYM02_BAKE_UV")
    uv.active = True
    uv.active_render = True
    for face in mesh.polygons:
        require(len(face.loop_indices) == 4, "quad UV fixture")
        col,row = face.index % 4,face.index // 4
        for loop,(u,v) in zip(face.loop_indices,((.1,.1),(.9,.1),(.9,.9),(.1,.9))):
            uv.data[loop].uv = ((col+u)/4,(row+v)/4)
        face.use_smooth = True
    mesh.materials.clear()
    material = bpy.data.materials.new("SYM02_BAKE")
    material.use_nodes = True
    mesh.materials.append(material)
    node = material.node_tree.nodes.new("ShaderNodeTexImage")
    material.node_tree.nodes.active = node
    node.select = True
    for face in mesh.polygons:
        face.material_index = 0
    m.levels = 0
    m.render_levels = 3
    require(m.levels == 0, "R05 L0 admission")
    settings = bpy.context.scene.render.bake
    settings.use_multires = True
    settings.use_clear = True
    settings.margin = 0
    rows = []
    results = {}
    for label,visible in (("visible",True),("hidden",False),("restored",True)):
        active.visible = visible
        require(active.visible == visible, "corrected layer visibility refused")
        require([(x.name,x.sculpt_uid,x.residual_stage_count,x.strength) for x in m.sculpt_layers] == identity,
                "layer metadata changed")
        bpy.context.view_layer.update()
        for kind,space,lores in PASSES:
            key = (kind,space,lores)
            settings.type = kind
            settings.displacement_space = space
            settings.use_lores_mesh = lores
            image = bpy.data.images.new(f"SYM02_{label}_{kind}_{space}",width=256,height=256,
                                        alpha=True,float_buffer=True)
            image.colorspace_settings.name = "Non-Color"
            image.alpha_mode = "STRAIGHT"
            node.image = image
            start = time.perf_counter()
            require(bpy.ops.object.bake_image("EXEC_DEFAULT") == {"FINISHED"},
                    f"native bake {label} {key}")
            pixels = array("f",[0])*len(image.pixels)
            image.pixels.foreach_get(pixels)
            require(len(pixels) == 256*256*4 and all(math.isfinite(x) for x in pixels),
                    "finite complete pixel buffer")
            covered = sum(x>.5 for x in memoryview(pixels)[3::4])
            if kind != "DISPLACEMENT":
                require(covered>0,"nonvacuous alpha coverage")
            raw = pixels.tobytes()
            row = dict(state=label,kind=kind,space=space,lores=lores,covered=covered,
                       sha256=hashlib.sha256(raw).hexdigest(),
                       seconds=round(time.perf_counter()-start,6))
            rows.append(row)
            results[label,key] = raw
            node.image = None
            bpy.data.images.remove(image)
            # Save each receipt before the next operator, for failures.
            Path(output).write_text(json.dumps({"result":"INCOMPLETE","passes":rows},indent=2),
                                    encoding="utf-8")
    checks = []
    for key in PASSES:
        before,hidden,after = (results[label,key] for label in ("visible","hidden","restored"))
        checks.append(dict(pass_id=key,repeat_exact=before==after,visibility_response=before!=hidden))
    require(all(x["repeat_exact"] and x["visibility_response"] for x in checks),
            "pixel repeat or layer response failed")
    Path(output).write_text(json.dumps({"result":"PASS","build_hash":bpy.app.build_hash.decode("ascii"),
        "passes":rows,"checks":checks,"scope":"R05_L0_VISIBILITY_REPEAT_ONLY",
        "production_baking_certified":False,"independent_pixel_oracle":False},indent=2),
        encoding="utf-8")


def main():
    from full_bse_sym01_process import run_native
    from run_full_bse_sym01_native import build_hash_matches
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--blender",type=Path,required=True)
    ap.add_argument("--fixture",type=Path,required=True)
    ap.add_argument("--expected-fixture",required=True)
    ap.add_argument("--expected-binary",required=True)
    ap.add_argument("--expected-build-hash",required=True)
    ap.add_argument("--out",type=Path,required=True)
    ap.add_argument("--timeout",type=int,default=300)
    args=ap.parse_args()
    blender=args.blender.resolve(strict=True)
    fixture=args.fixture.resolve(strict=True)
    root=args.out.resolve()
    root.mkdir(parents=True,exist_ok=False)
    report=dict(result="DIAGNOSTIC_FAIL",production_baking_certified=False,
                expected_source=args.expected_build_hash)
    try:
        require(fixture.name=="published.blend" and digest(fixture)==args.expected_fixture,
                "fixture pin")
        require(digest(blender)==args.expected_binary and
                build_hash_matches(args.expected_build_hash,args.expected_build_hash),"binary/source pin")
        env={k:v for k,v in os.environ.items() if not k.upper().startswith(
            ("BLENDER_MULTIRES_","BLENDER_SCULPT_","BSE_","T1539_","BLENDER_LAYER_"))}
        cfg,tmp=root/"config",root/"temp"
        cfg.mkdir()
        tmp.mkdir()
        env.update(BLENDER_USER_CONFIG=str(cfg),TEMP=str(tmp),TMP=str(tmp),TMPDIR=str(tmp),
                   BSE_RC2_CORRECTED_EVAL="1",T1539_AUDIT11_FIXTURE="1",
                   BLENDER_MULTIRES_BAKE_CORRECTED_L0_R05="1",
                   BLENDER_MULTIRES_BAKE_SS="1",BLENDER_MULTIRES_BAKE_TRACE="1")
        receipt=root/"worker.json"
        command=[str(blender),"--background","--factory-startup","--disable-autoexec",str(fixture),
                 "--python-exit-code","1","--python",str(Path(__file__).resolve()),"--","--worker",str(receipt)]
        report["command"]=command
        with (root/"bake.log").open("wb") as stream:
            report["exit_code"]=run_native(command,stream=stream,env=env,timeout=args.timeout,
                                           telemetry=report.setdefault("process",{}))
        report["worker"]=json.loads(receipt.read_text(encoding="utf-8"))
        report["binary_unchanged"]=digest(blender)==args.expected_binary
        report["fixture_unchanged"]=digest(fixture)==args.expected_fixture
        report["crash_files"]=[str(p.relative_to(root)) for p in tmp.rglob("*")
                               if p.is_file() and "crash" in p.name.lower()]
        w=report["worker"]
        if (report["exit_code"]==0 and w["result"]=="PASS" and
            build_hash_matches(w["build_hash"],args.expected_build_hash) and
            len(w["passes"])==12 and len(w["checks"])==4 and
            all(x["repeat_exact"] and x["visibility_response"] for x in w["checks"]) and
            report["binary_unchanged"] and report["fixture_unchanged"] and not report["crash_files"]):
            report["result"]="DIAGNOSTIC_PASS"
    except Exception as exc:
        report["error"]=repr(exc)
    finally:
        (root/"summary.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    return int(report["result"]!="DIAGNOSTIC_PASS")


if __name__=="__main__":
    if "--" in sys.argv and sys.argv[sys.argv.index("--")+1:sys.argv.index("--")+2]==["--worker"]:
        worker(sys.argv[sys.argv.index("--")+2])
    else:
        raise SystemExit(main())
