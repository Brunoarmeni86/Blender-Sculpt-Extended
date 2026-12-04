# SPDX-License-Identifier: GPL-2.0-or-later
"""Disposable UI-native Shape Key experiment. Never save the input."""
import bpy
import hashlib
import json
import os
from pathlib import Path
import sys
import time
import traceback

def require(ok, message):
    if not ok:
        raise RuntimeError(message)

def sha(path):
    digest=hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1024*1024), b""):
            digest.update(chunk)
    return digest.hexdigest()

def finished(result, label):
    require(result == {"FINISHED"}, label + ": " + str(result))

def run():
    try:
        require(os.environ.get("T1539_AUDIT11_FIXTURE") == "1", "Disposable opt-in required")
        out=Path(os.environ["T1539_AUDIT11_OUT"])
        expected=os.environ["T1539_AUDIT11_HEAD"]
        build=bpy.app.build_hash.decode("ascii")
        require(bool(build) and len(build)>=7 and expected.startswith(build), "Wrong binary source hash")
        require(sha(bpy.app.binary_path).lower()==os.environ["T1539_AUDIT11_BINARY_SHA"].lower(),
                "Wrong binary bytes")
        fixture=os.environ.get("T1539_AUDIT11_INPUT","")
        level=int(os.environ["T1539_AUDIT11_LEVEL"])
        require(2<=level<=7, "Unsupported fixture level")
        if fixture:
            require(Path(bpy.data.filepath).resolve()==Path(fixture).resolve(), "Wrong input")
            require(sha(fixture).lower()==os.environ["T1539_AUDIT11_INPUT_SHA"].lower(), "Fixture changed")
            ob=bpy.context.active_object
            require(ob and ob.type=="MESH", "Select an active mesh in fixture")
            if ob.mode!="OBJECT":
                finished(bpy.ops.object.mode_set(mode="OBJECT"),"fixture object mode")
            require(ob.data.users==1, "Fixture must have one mesh user")
            mods=[m for m in ob.modifiers if m.type=="MULTIRES"]
            require(len(mods)==1, "Fixture must have one Multires modifier")
            m=mods[0]
            require(m.total_levels>=level, "Fixture level unavailable")
        else:
            require(not bpy.data.filepath, "Expected factory startup")
            if bpy.context.object and bpy.context.object.mode!="OBJECT":
                finished(bpy.ops.object.mode_set(mode="OBJECT"),"factory object mode")
            bpy.ops.object.select_all(action="SELECT")
            bpy.ops.object.delete(use_global=False)
            finished(bpy.ops.mesh.primitive_grid_add(x_subdivisions=17,y_subdivisions=17,size=2),
                     "factory grid")
            ob=bpy.context.active_object
            m=ob.modifiers.new(name="Audit11 Multires",type="MULTIRES")
            for _ in range(level):
                finished(bpy.ops.object.multires_subdivide(modifier=m.name),"subdivide")
        m.sculpt_levels=level
        if not ob.data.shape_keys:
            ob.shape_key_add(name="Basis",from_mix=False)
        key=ob.data.shape_keys
        require(key.use_relative and key.animation_data is None,"Unanimated relative keys required")
        require("AUDIT11_LOCAL" not in key.key_blocks,"Reserved fixture key already present")
        basis=key.reference_key
        k=ob.shape_key_add(name="AUDIT11_LOCAL",from_mix=False)
        k.relative_key=basis
        require(len(k.data)==len(basis.data),"Shape Key layout mismatch")
        center=sum((v.co for v in ob.data.vertices),ob.data.vertices[0].co*0)/len(ob.data.vertices)
        vertex=min(range(len(basis.data)),key=lambda i:(basis.data[i].co-center).length_squared)
        for i,p in enumerate(k.data):
            p.co=basis.data[i].co
        k.data[vertex].co.z+=0.125
        k.slider_min=0.0
        k.slider_max=1.0
        k.value=0.0
        ob.active_shape_key_index=key.key_blocks.find("AUDIT11_LOCAL")
        bpy.context.view_layer.update()
        window=bpy.context.window
        area=next(a for a in window.screen.areas if a.type=="VIEW_3D")
        region=next(r for r in area.regions if r.type=="WINDOW")
        steps=[]
        with bpy.context.temp_override(window=window,area=area,region=region):
            finished(bpy.ops.object.mode_set(mode="SCULPT"),"enter sculpt")
            bpy.context.view_layer.update()
            def fingerprint(label):
                finished(bpy.ops.sculpt.multires_base_fingerprint(
                    label=label,include_layer_payloads=True,include_surface=True),label)
            def value(label,target,root="KEY"):
                # Reacquire RNA after each evaluation; do not retain stale key block pointers.
                active=bpy.context.object
                block=active.active_shape_key if root=="OBJECT" else active.data.shape_keys.key_blocks["AUDIT11_LOCAL"]
                require(block and block.name=="AUDIT11_LOCAL","Active key changed")
                before=time.perf_counter()
                block.value=target
                setter_ms=(time.perf_counter()-before)*1000
                bpy.context.view_layer.update()
                total_ms=(time.perf_counter()-before)*1000
                actual=bpy.context.object.data.shape_keys.key_blocks["AUDIT11_LOCAL"].value
                require(actual==target,"Requested value refused: "+label)
                fingerprint(label)
                steps.append(dict(label=label,target=target,actual=actual,
                                  setter_ms=setter_ms,total_ms=total_ms))
            fingerprint("initial")
            for label,target in (("s1",0.25),("s2",0.5),("s3",0.75),("s4",0.25),
                                 ("s5",0.5),("s6",0.75),("repeat",0.75)):
                value(label,target)
            block=bpy.context.object.data.shape_keys.key_blocks["AUDIT11_LOCAL"]
            block.slider_max=0.5
            bpy.context.view_layer.update()
            block=bpy.context.object.data.shape_keys.key_blocks["AUDIT11_LOCAL"]
            require(block.value==0.5 and block.slider_max==0.5,"Range clamp failed")
            fingerprint("range")
            old=block.value
            refused=False
            try:
                block.value=float("nan")
            except (RuntimeError, ValueError):
                refused=True
            require(refused and block.value==old,"Non-finite transaction not refused")
            fingerprint("refused")
            finished(bpy.ops.object.mode_set(mode="OBJECT"),"exit sculpt")
            bpy.context.view_layer.update()
            finished(bpy.ops.object.mode_set(mode="SCULPT"),"reenter sculpt")
            bpy.context.view_layer.update()
            value("reenter",0.25,"OBJECT")
        report=dict(result="COMPLETE_NATIVE",build_hash=build,source_head=expected,
                    binary_sha256=os.environ["T1539_AUDIT11_BINARY_SHA"].lower(),
                    fixture_sha256=os.environ.get("T1539_AUDIT11_INPUT_SHA",""),
                    level=level,vertex=vertex,steps=steps,refusal=True,production_authority=False)
        (out/"native.json").write_text(json.dumps(report,indent=2,allow_nan=False),encoding="utf-8")
        print("AUDIT11_NATIVE_COMPLETE",flush=True)
        bpy.ops.wm.quit_blender()
    except Exception:
        traceback.print_exc()
        sys.stdout.flush()
        sys.stderr.flush()
        os._exit(1)

bpy.app.timers.register(run,first_interval=1.0)
