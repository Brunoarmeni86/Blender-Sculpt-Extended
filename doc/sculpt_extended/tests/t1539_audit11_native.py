# SPDX-License-Identifier: GPL-2.0-or-later
"""Disposable UI-native Shape Key experiment. Never save the input."""
import bpy
from mathutils import Vector
from array import array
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

def coarse_output():
    # Capture raw RNA mesh words without converting the CCG to a dense mesh.
    # This read is outside the setter/update timing. Never call to_mesh().
    ob=bpy.context.object
    evaluated=ob.evaluated_get(bpy.context.evaluated_depsgraph_get())
    require(evaluated.is_evaluated and evaluated.type=="MESH","Missing evaluated mesh")
    mesh=evaluated.data
    sizes=(len(mesh.vertices),len(mesh.edges),len(mesh.polygons),len(mesh.loops))
    require(sizes[0]==len(ob.data.vertices) and sizes[3]==len(ob.data.loops),
            "Expected coarse CCG carrier, not dense evaluated mesh")
    coordinates=array("f",[0])* (sizes[0]*3)
    corners=array("i",[0])*sizes[3]
    edges=array("i",[0])*(sizes[1]*2)
    face_starts=array("i",[0])*sizes[2]
    face_sizes=array("i",[0])*sizes[2]
    mesh.vertices.foreach_get("co",coordinates)
    mesh.loops.foreach_get("vertex_index",corners)
    mesh.edges.foreach_get("vertices",edges)
    mesh.polygons.foreach_get("loop_start",face_starts)
    mesh.polygons.foreach_get("loop_total",face_sizes)
    return dict(sizes=list(sizes),positions=coordinates.tobytes().hex(),
                corners=corners.tobytes().hex(),edges=edges.tobytes().hex(),
                face_starts=face_starts.tobytes().hex(),face_sizes=face_sizes.tobytes().hex())

def finished(result, label):
    require(result == {"FINISHED"}, label + ": " + str(result))

CHANNEL_FIELDS=("positions_hash","colors_hash","base_color_hash","layer_hash",
                "mask_hash","protection_hash","face_sets_hash","hidden_samples",
                "multires_hidden_logical_bytes","sample_count","level","master_level")
def channel_snapshot(out,label):
    path=out/(label+"_channels.json")
    require(not path.exists(),"Duplicate channel snapshot")
    finished(bpy.ops.sculpt.polypaint_blur_probe_v01(action="SUMMARY",filepath=str(path)),label)
    row=json.loads(path.read_text(encoding="utf-8"))
    return {k:row[k] for k in CHANNEL_FIELDS}

def extended(out):
    """Run on a disposable scene, after timed scalar matrix. No input save."""
    active_name=bpy.context.object.name
    def ob():
        item=bpy.context.object
        require(item and item.name==active_name and item.mode=="SCULPT","Lost active Sculpt owner")
        return item
    def key():
        return ob().data.shape_keys.key_blocks["AUDIT11_LOCAL"]
    def snap(label):
        return channel_snapshot(out,label)
    def reject(label,fn,read):
        old=read()
        try:
            fn()
        except (RuntimeError, ValueError, AttributeError):
            require(read()==old,label+" mutated on refusal")
        else:
            raise RuntimeError(label+" was not refused")
    original=snap("ext_initial")
    reject("mute",lambda:setattr(key(),"mute",not key().mute),lambda:key().mute)
    reject("vertex_group",lambda:setattr(key(),"vertex_group","AUDIT11_UNKNOWN"),lambda:key().vertex_group)
    reject("relative_mode",lambda:setattr(ob().data.shape_keys,"use_relative",False),
           lambda:ob().data.shape_keys.use_relative)
    reject("point",lambda:setattr(key().data[0],"co",key().data[0].co+Vector((1.0,0.0,0.0))),
           lambda:tuple(key().data[0].co))
    require(snap("ext_refused")==original,"Secondary refusal changed channels")
    # Use native Sculpt Undo nodes; require a nontrivial mask edit and roundtrip.
    bpy.context.preferences.edit.use_global_undo=True
    finished(bpy.ops.paint.hide_show_all("EXEC_DEFAULT",True,action="SHOW"),"show all")
    shown=snap("ext_show_all")
    if original["hidden_samples"]==0 and original["level"]==original["master_level"]:
        require(shown==original,"All-visible Show All changed exact channels/storage")
    finished(bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT",True,mode="VALUE",value=0.0),"clear mask")
    before=snap("ext_mask_before")
    require(before["multires_hidden_logical_bytes"]==shown["multires_hidden_logical_bytes"],
            "Mask clear changed visibility storage")
    finished(bpy.ops.ed.undo_push(message="Audit11 mask baseline"),"undo baseline")
    require(snap("ext_mask_checkpoint")==before,"Undo checkpoint changed exact channels/storage")
    finished(bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT",True,mode="VALUE",value=0.5),"fill mask")
    after=snap("ext_mask_after")
    require(before["mask_hash"]!=after["mask_hash"],"Mask operation did not change data")
    require(all(before[k]==after[k] for k in CHANNEL_FIELDS if k not in ("mask_hash","protection_hash")),
            "Mask edit changed unrelated channels")
    finished(bpy.ops.ed.undo("EXEC_DEFAULT",True),"mask undo")
    require(snap("ext_mask_undo")==before,"Mask Undo mismatch")
    finished(bpy.ops.ed.redo("EXEC_DEFAULT",True),"mask redo")
    require(snap("ext_mask_redo")==after,"Mask Redo mismatch")
    # Repeated restore across a fresh evaluated view, not just one swap.
    for i in range(2):
        bpy.context.view_layer.update()
        print("AUDIT12_MASK_ROUNDTRIP",i,"UNDO_BEGIN",flush=True)
        finished(bpy.ops.ed.undo("EXEC_DEFAULT",True),"repeat mask undo")
        require(snap("ext_mask_undo_repeat_"+str(i))==before,"Repeated Mask Undo mismatch")
        bpy.context.view_layer.update()
        print("AUDIT12_MASK_ROUNDTRIP",i,"REDO_BEGIN",flush=True)
        finished(bpy.ops.ed.redo("EXEC_DEFAULT",True),"repeat mask redo")
        require(snap("ext_mask_redo_repeat_"+str(i))==after,"Repeated Mask Redo mismatch")
    # Keep accumulated mask while changing the scalar composition several times.
    for i,target in enumerate((0.125,0.375,0.25)):
        key().value=target
        bpy.context.view_layer.update()
        require(key().value==target,"Cumulative scalar refused")
        row=snap("ext_shape_"+str(i))
        for field in CHANNEL_FIELDS:
            if field!="positions_hash":
                require(row[field]==after[field],"Scalar changed channel "+field)
    final=snap("ext_save_before")
    target=out/"extended.blend"
    require(not target.exists(),"Refuse to overwrite saved copy")
    finished(bpy.ops.wm.save_as_mainfile(filepath=str(target),copy=True,check_existing=False),"save copy")
    require(target.is_file() and target.stat().st_size>0,"Save missing")
    require(snap("ext_save_after")==final,"Save changed live channel state")
    return dict(result="PASS_EXTENDED_LIVE",saved_sha256=sha(target),channels=final,
                object_name=active_name,value=key().value,
                secondary_refusals=4,mask_undo=True,mask_redo=True)

def reopen(out,expected):
    saved=out/"extended.blend"
    record=json.loads((out/"extended.json").read_text(encoding="utf-8"))
    require(Path(bpy.data.filepath).resolve()==saved.resolve() and
            sha(saved)==record["saved_sha256"],"Reopen identity mismatch")
    item=bpy.data.objects.get(record["object_name"])
    require(item is not None,"Reopened object missing")
    if bpy.context.object != item:
        if bpy.context.object and bpy.context.object.mode!="OBJECT":
            finished(bpy.ops.object.mode_set(mode="OBJECT"),"reopen object mode")
        bpy.context.view_layer.objects.active=item
        item.select_set(True)
    window=bpy.context.window
    area=next(a for a in window.screen.areas if a.type=="VIEW_3D")
    region=next(r for r in area.regions if r.type=="WINDOW")
    with bpy.context.temp_override(window=window,area=area,region=region):
        if item.mode!="SCULPT":
            finished(bpy.ops.object.mode_set(mode="SCULPT"),"reopen sculpt")
        bpy.context.view_layer.update()
        key=item.data.shape_keys.key_blocks["AUDIT11_LOCAL"]
        require(key.value==record["value"],"Reopened scalar mismatch")
        channels=channel_snapshot(out,"ext_reopened")
        require(channels==record["channels"],"Fresh-process channel mismatch")
        # Animation is a separate clean-view diagnostic, not authorization for
        # animation copy-back while pending Sculpt edits exist.
        finished(bpy.ops.object.mode_set(mode="OBJECT"),"animation object mode")
        scene=bpy.context.scene
        for frame,value in ((1,0.125),(2,0.375)):
            scene.frame_set(frame)
            key.value=value
            require(key.keyframe_insert(data_path="value",frame=frame),"Keyframe insertion failed")
        scene.frame_set(1)
        bpy.context.view_layer.update()
        require(key.value==0.125,"Frame 1 copyback mismatch")
        finished(bpy.ops.object.mode_set(mode="SCULPT"),"animated sculpt")
        scene.frame_set(2)
        bpy.context.view_layer.update()
        active=bpy.context.object.data.shape_keys.key_blocks["AUDIT11_LOCAL"]
        require(active.value==0.375,"Frame 2 copyback mismatch")
        animated=channel_snapshot(out,"ext_animated")
        for field in CHANNEL_FIELDS:
            if field!="positions_hash":
                require(animated[field]==channels[field],"Animation changed channel "+field)
    (out/"reopen.json").write_text(json.dumps(dict(result="PASS_REOPEN_ANIMATION",
        source_head=expected,saved_sha256=sha(saved),channels=channels,
        animated_channels=animated),indent=2,allow_nan=False),encoding="utf-8")
    print("AUDIT11_REOPEN_COMPLETE",flush=True)
    bpy.ops.wm.quit_blender()

def run():
    try:
        require(os.environ.get("T1539_AUDIT11_FIXTURE") == "1", "Disposable opt-in required")
        out=Path(os.environ["T1539_AUDIT11_OUT"])
        expected=os.environ["T1539_AUDIT11_HEAD"]
        build=bpy.app.build_hash.decode("ascii")
        require(bool(build) and len(build)>=7 and expected.startswith(build), "Wrong binary source hash")
        require(sha(bpy.app.binary_path).lower()==os.environ["T1539_AUDIT11_BINARY_SHA"].lower(),
                "Wrong binary bytes")
        if os.environ.get("T1539_AUDIT11_REOPEN")=="1":
            reopen(out,expected)
            return
        fixture=os.environ.get("T1539_AUDIT11_INPUT","")
        level=int(os.environ["T1539_AUDIT11_LEVEL"])
        require(2<=level<=7, "Unsupported fixture level")
        if fixture:
            require(Path(bpy.data.filepath).resolve()==Path(fixture).resolve(), "Wrong input")
            require(sha(fixture).lower()==os.environ["T1539_AUDIT11_INPUT_SHA"].lower(), "Fixture changed")
            ob=bpy.context.active_object
            require(ob and ob.type=="MESH", "Select an active mesh in fixture")
            if ob.mode!="OBJECT":
                # Fixture admission is a separate native diagnostic, before
                # any Shape Key creation. Never bypass a refused mode exit.
                window=bpy.context.window
                area=next(a for a in window.screen.areas if a.type=="VIEW_3D")
                region=next(r for r in area.regions if r.type=="WINDOW")
                admission=dict(active=ob.name,mode_before=ob.mode,context_mode=bpy.context.mode,
                               source_head=expected)
                try:
                    with bpy.context.temp_override(window=window,area=area,region=region):
                        admission["poll"]=bpy.ops.object.mode_set.poll()
                        result=bpy.ops.object.mode_set(mode="OBJECT")
                        admission["operator_result"]=sorted(result)
                        finished(result,"fixture object mode")
                        admission["mode_after"]=bpy.context.object.mode
                except Exception:
                    admission["error"]=traceback.format_exc()
                    raise
                finally:
                    (out/"fixture_admission.json").write_text(json.dumps(admission,indent=2),
                                                               encoding="utf-8")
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
        if os.environ.get("T1539_AUDIT11_PREPARE")=="1":
            require(not fixture and not ob.data.shape_keys, "Expected fresh factory fixture")
            target=out/"factory.blend"
            require(not target.exists(),"Refuse to overwrite factory fixture")
            bpy.context.view_layer.update()
            finished(bpy.ops.wm.save_as_mainfile(filepath=str(target),copy=True,
                                                check_existing=False),"save factory fixture")
            require(target.is_file() and target.stat().st_size>0,"Factory save missing")
            print("AUDIT11_FACTORY_COMPLETE",flush=True)
            bpy.ops.wm.quit_blender()
            return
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
        # External consumer, only in the disposable tag A/B submatrix.
        # It reads this Key's scalar from the dependency graph; no driver
        # on the edited Key itself, which would disable the local route.
        consumer_name=None
        if os.environ.get("T1539_AUDIT12_DRIVER_PROBE")=="1":
            require(os.environ.get("T1539_AUDIT11_EXTENDED")!="1",
                    "Do not save an experimental driver probe")
            consumer=bpy.data.objects.new("AUDIT12_DRIVER_CONSUMER",None)
            bpy.context.scene.collection.objects.link(consumer)
            consumer_name=consumer.name
            fcurve=consumer.driver_add("location",0)
            driver=fcurve.driver
            driver.type="SCRIPTED"
            variable=driver.variables.new()
            variable.name="shape_value"
            variable.type="SINGLE_PROP"
            variable.targets[0].id_type="KEY"
            variable.targets[0].id=key
            variable.targets[0].data_path='key_blocks["AUDIT11_LOCAL"].value'
            driver.expression="shape_value"
            # Drop transient RNA references before evaluation.
            del fcurve,driver,variable,consumer
        bpy.context.view_layer.update()
        if consumer_name:
            dg=bpy.context.evaluated_depsgraph_get()
            initial=bpy.data.objects[consumer_name].evaluated_get(dg)
            require(initial.is_evaluated and initial.location.x==0.0,
                    "Driver fixture not initialized")
            del initial,dg
        window=bpy.context.window
        area=next(a for a in window.screen.areas if a.type=="VIEW_3D")
        region=next(r for r in area.regions if r.type=="WINDOW")
        steps=[]
        coarse={}
        coalesced=None
        with bpy.context.temp_override(window=window,area=area,region=region):
            finished(bpy.ops.object.mode_set(mode="SCULPT"),"enter sculpt")
            bpy.context.view_layer.update()
            def fingerprint(label):
                # The carrier must also agree with the independent GLOBAL
                # path; exact bytes, not just high-resolution surface hashes.
                coarse[label]=coarse_output()
                finished(bpy.ops.sculpt.multires_base_fingerprint(
                    label=label,include_layer_payloads=True,include_surface=True),label)
            def value(label,target,root="KEY"):
                # Reacquire RNA after each evaluation; do not retain stale key block pointers.
                active=bpy.context.object
                block=active.active_shape_key if root=="OBJECT" else active.data.shape_keys.key_blocks["AUDIT11_LOCAL"]
                require(block and block.name=="AUDIT11_LOCAL","Active key changed")
                print("AUDIT12_PHASE",label,"SETTER_BEGIN",flush=True)
                before=time.perf_counter()
                block.value=target
                setter_end=time.perf_counter()
                setter_ms=(setter_end-before)*1000
                print("AUDIT12_PHASE",label,"SETTER_END",flush=True)
                update_begin=time.perf_counter()
                bpy.context.view_layer.update()
                update_end=time.perf_counter()
                total_ms=setter_ms+(update_end-update_begin)*1000
                print("AUDIT12_PHASE",label,"UPDATE_END",flush=True)
                actual=bpy.context.object.data.shape_keys.key_blocks["AUDIT11_LOCAL"].value
                require(actual==target,"Requested value refused: "+label)
                # Read the evaluated Key itself, not just the original scalar.
                # This is deliberately outside timing; no extra update between
                # the completed view-layer evaluation and the read.
                original_key=bpy.context.object.data.shape_keys
                evaluated_key=original_key.evaluated_get(bpy.context.evaluated_depsgraph_get())
                evaluated_block=evaluated_key.key_blocks.get("AUDIT11_LOCAL")
                evaluated_valid=bool(evaluated_key.is_evaluated and evaluated_block)
                evaluated_value=evaluated_block.value if evaluated_valid else None
                print("AUDIT12_EVALUATED_KEY",label,evaluated_valid,evaluated_value,flush=True)
                consumer_value=None
                if consumer_name:
                    consumer=bpy.data.objects[consumer_name].evaluated_get(
                        bpy.context.evaluated_depsgraph_get())
                    require(consumer.is_evaluated,"Missing evaluated driver consumer")
                    consumer_value=float(consumer.location.x)
                    print("AUDIT12_DRIVER_CONSUMER",label,consumer_value,flush=True)
                    del consumer
                print("AUDIT12_PHASE",label,"FINGERPRINT_BEGIN",flush=True)
                fingerprint(label)
                print("AUDIT12_PHASE",label,"FINGERPRINT_END",flush=True)
                steps.append(dict(label=label,target=target,actual=actual,
                                  evaluated_valid=evaluated_valid,evaluated_value=evaluated_value,
                                  consumer_value=consumer_value,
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
            if consumer_name:
                # Two genuine source writes before one explicit graph update.
                # No evaluated getter, fingerprint or update between setters.
                print("AUDIT12_COALESCED_BEGIN",flush=True)
                for target in (.375,.5):
                    block=bpy.context.object.data.shape_keys.key_blocks["AUDIT11_LOCAL"]
                    block.value=target
                    require(block.value==target,"Coalesced setter refused")
                    del block
                print("AUDIT12_PHASE coalesced SETTER_END",flush=True)
                bpy.context.view_layer.update()
                print("AUDIT12_PHASE coalesced UPDATE_END",flush=True)
                active=bpy.context.object
                key=active.data.shape_keys
                dg=bpy.context.evaluated_depsgraph_get()
                evaluated=key.evaluated_get(dg)
                driver=bpy.data.objects[consumer_name].evaluated_get(dg)
                coalesced=dict(target=.5,actual=key.key_blocks["AUDIT11_LOCAL"].value,
                               evaluated_valid=bool(evaluated.is_evaluated),
                               evaluated_value=evaluated.key_blocks["AUDIT11_LOCAL"].value,
                               consumer_value=float(driver.location.x),coarse=coarse_output())
                del active,key,dg,evaluated,driver
                print("AUDIT12_COALESCED_END",flush=True)
        report=dict(result="COMPLETE_NATIVE",build_hash=build,source_head=expected,
                    binary_sha256=os.environ["T1539_AUDIT11_BINARY_SHA"].lower(),
                    fixture_sha256=os.environ.get("T1539_AUDIT11_INPUT_SHA",""),
                    level=level,vertex=vertex,steps=steps,refusal=True,production_authority=False,
                    evaluated_key_schema=1,driver_probe=bool(consumer_name),
                    coarse_output_schema=1,coarse_outputs=coarse,
                    coalesced=coalesced)
        (out/"native.json").write_text(json.dumps(report,indent=2,allow_nan=False),encoding="utf-8")
        print("AUDIT11_NATIVE_COMPLETE",flush=True)
        if os.environ.get("T1539_AUDIT11_EXTENDED")=="1":
            # Use a fresh context after reenter; the input file is never saved.
            window=bpy.context.window
            area=next(a for a in window.screen.areas if a.type=="VIEW_3D")
            region=next(r for r in area.regions if r.type=="WINDOW")
            try:
                with bpy.context.temp_override(window=window,area=area,region=region):
                    extension=extended(out)
                (out/"extended.json").write_text(json.dumps(extension,indent=2,allow_nan=False),encoding="utf-8")
                print("AUDIT11_EXTENDED_COMPLETE",flush=True)
            except Exception:
                # A failed extension must not erase a completed scalar matrix.
                failure=dict(result="FAIL_EXTENDED",error=traceback.format_exc())
                (out/"extended.json").write_text(json.dumps(failure,indent=2),encoding="utf-8")
                traceback.print_exc()
        bpy.ops.wm.quit_blender()
    except Exception:
        traceback.print_exc()
        sys.stdout.flush()
        sys.stderr.flush()
        os._exit(1)

bpy.app.timers.register(run,first_interval=1.0)
