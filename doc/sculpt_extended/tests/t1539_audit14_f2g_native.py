# SPDX-License-Identifier: GPL-2.0-or-later
"""Native F2G subdivision probes on disposable factory scenes and saved copies."""
import bpy
import ctypes
import hashlib
import json
import os
from pathlib import Path
import sys
import time
import traceback
from array import array

OUT = Path(os.environ["BSE_F2G_OUT"])
CASE = os.environ["BSE_F2G_CASE"]
MODE = os.environ["BSE_F2G_MODE"]
EXPECTED = os.environ["BSE_F2G_HEAD"]
REPORT = dict(case=CASE, mode=MODE, source_head=EXPECTED, steps=[], result="STARTED",
              production_authority=False)

def require(condition, message):
    if not condition:
        raise RuntimeError(message)

def sha(path):
    digest=hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1024*1024),b""):
            digest.update(chunk)
    return digest.hexdigest()

def dump():
    tmp=OUT/"native.tmp"
    tmp.write_text(json.dumps(REPORT,indent=2,allow_nan=False),encoding="utf-8")
    tmp.replace(OUT/"native.json")

def peak_rss():
    if os.name!="nt":
        return None
    class Counters(ctypes.Structure):
        _fields_=[("cb",ctypes.c_ulong),("PageFaultCount",ctypes.c_ulong)]+[
            (n,ctypes.c_size_t) for n in ("PeakWorkingSetSize","WorkingSetSize",
            "QuotaPeakPagedPoolUsage","QuotaPagedPoolUsage","QuotaPeakNonPagedPoolUsage",
            "QuotaNonPagedPoolUsage","PagefileUsage","PeakPagefileUsage")]
    kernel=ctypes.WinDLL("kernel32",use_last_error=True)
    psapi=ctypes.WinDLL("psapi",use_last_error=True)
    kernel.GetCurrentProcess.restype=ctypes.c_void_p
    psapi.GetProcessMemoryInfo.argtypes=[ctypes.c_void_p,ctypes.POINTER(Counters),ctypes.c_ulong]
    psapi.GetProcessMemoryInfo.restype=ctypes.c_int
    c=Counters()
    c.cb=ctypes.sizeof(c)
    if not psapi.GetProcessMemoryInfo(kernel.GetCurrentProcess(),ctypes.byref(c),c.cb):
        return None
    return int(c.PeakWorkingSetSize)

def finished(result,label):
    require(result=={"FINISHED"},label+": "+str(result))

def obj():
    ob=bpy.context.object
    require(ob is not None and ob.type=="MESH","No active mesh")
    return ob

def mod():
    ob=obj()
    m=next((m for m in ob.modifiers if m.type=="MULTIRES"),None)
    if m is None:
        REPORT["missing_modifier"]=dict(active=ob.name,mode=ob.mode,
            objects=[dict(name=o.name,modifiers=[m.type for m in o.modifiers])
                     for o in bpy.data.objects])
        dump()
        raise RuntimeError("Missing Multires modifier after state transition")
    return m

def layers():
    return [dict(name=l.name,strength=l.strength,visible=l.visible) for l in mod().sculpt_layers]

def base_hash():
    mesh=obj().data
    h=hashlib.sha256()
    components={}
    for seq,prop,kind,n in ((mesh.vertices,"co","f",3),(mesh.loops,"vertex_index","i",1),
                            (mesh.edges,"vertices","i",2),(mesh.polygons,"loop_total","i",1)):
        a=array(kind,[0])*(len(seq)*n)
        seq.foreach_get(prop,a)
        raw=a.tobytes()
        h.update(raw)
        components[prop]=hashlib.sha256(raw).hexdigest()
    for attr in sorted(mesh.attributes,key=lambda a:a.name):
        if attr.data_type in ("INT","FLOAT","BOOLEAN"):
            a=array("f" if attr.data_type=="FLOAT" else "i",[0])*len(attr.data)
            # BOOLEAN uses individual reads for RNA type portability.
            if attr.data_type=="BOOLEAN":
                a=array("i",(int(x.value) for x in attr.data))
            else:
                attr.data.foreach_get("value",a)
            identity=attr.name+":"+attr.domain+":"+attr.data_type
            raw=a.tobytes()
            h.update(identity.encode())
            h.update(raw)
            components[identity]=hashlib.sha256(raw).hexdigest()
    return h.hexdigest(),components

def snapshot(label):
    bpy.context.view_layer.update()
    m=mod()
    digest,components=base_hash()
    row=dict(label=label,top=m.total_levels,sculpt=m.sculpt_levels,
             levels=m.levels,render=m.render_levels,layers=layers(),
             base_hash=digest,base_components=components,
             peak_working_set_bytes=peak_rss())
    if m.total_levels>0:
        require(obj().mode=="SCULPT","Native fingerprint requires Sculpt")
        finished(bpy.ops.sculpt.multires_base_fingerprint(
            label=label,include_layer_payloads=True,include_surface=True),label)
    REPORT["steps"].append(row)
    dump()
    return row

def compare_rna(a,b):
    keys=("top","sculpt","levels","render","layers","base_hash")
    return all(a[k]==b[k] for k in keys)

def setup():
    if bpy.context.object and bpy.context.object.mode!="OBJECT":
        finished(bpy.ops.object.mode_set(mode="OBJECT"),"object mode")
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete(use_global=False)
    if CASE=="BASE_L4":
        finished(bpy.ops.mesh.primitive_grid_add(x_subdivisions=17,y_subdivisions=17,size=2),"grid")
    else:
        finished(bpy.ops.mesh.primitive_cube_add(size=2),"cube")
    ob=obj()
    ob.name="F2G_fixture"
    ob.data.vertices[0].co.z+=0.125
    mask=ob.data.attributes.new(".sculpt_mask","FLOAT","POINT")
    for i,value in enumerate(mask.data):
        value.value=(i%5)*0.125
    fs=ob.data.attributes.new(".sculpt_face_set","INT","FACE")
    for i,value in enumerate(fs.data):
        value.value=1+i%3
    ob.data.update()
    ob.modifiers.new("F2G Multires","MULTIRES")
    finished(bpy.ops.object.mode_set(mode="SCULPT"),"sculpt mode")
    if CASE.startswith("LAYER") or CASE=="L0_LAYER_REFUSE":
        for i in range(2):
            finished(bpy.ops.sculpt.multires_layer_add(),"add L0 layer")
            mod().sculpt_layers[i].name="AuditLayer"+str(i)
        mod().sculpt_layers[0].strength=0.5
        mod().sculpt_layers[1].visible=False
    bpy.context.view_layer.update()

def subdivide(label,refuse=False):
    before=mod().total_levels
    start=time.perf_counter()
    status=None
    error=None
    try:
        # Python suppresses automatic WM Undo by default. Only the Undo
        # fixture needs a native operator-owned step; other cases are unchanged.
        status=sorted(bpy.ops.object.multires_subdivide("EXEC_DEFAULT",CASE=="UNDO",
                                                      modifier=mod().name,mode=MODE))
    except RuntimeError as exc:
        error=str(exc)
    elapsed=(time.perf_counter()-start)*1000.0
    REPORT.setdefault("operations",[]).append(dict(label=label,status=status,error=error,
        before=before,after=mod().total_levels,ms=elapsed,peak_working_set_bytes=peak_rss()))
    dump()
    if refuse:
        require(mod().total_levels==before and (status==["CANCELLED"] or error is not None),
                "Fault injection did not refuse")
    else:
        require(status==["FINISHED"] and mod().total_levels==before+1,
                "Unexpected subdivision result")

def save(name):
    target=OUT/name
    require(not target.exists(),"Refuse to overwrite fixture")
    finished(bpy.ops.wm.save_as_mainfile(filepath=str(target),copy=True,check_existing=False),"save")
    REPORT.setdefault("saved",{})[name]=sha(target)
    dump()

def run():
    try:
        bpy.context.preferences.use_preferences_save=False
        bpy.context.preferences.view.show_splash=False
        bpy.context.preferences.edit.use_global_undo=True
        build=bpy.app.build_hash.decode("ascii")
        require(len(build)>=7 and EXPECTED.startswith(build),"Wrong source hash")
        require(sha(bpy.app.binary_path)==os.environ["BSE_F2G_BINARY_SHA"],"Wrong binary bytes")
        REPORT.update(build_hash=build,binary_sha256=os.environ["BSE_F2G_BINARY_SHA"])
        input_path=os.environ.get("BSE_F2G_INPUT","")
        if input_path:
            require(Path(bpy.data.filepath).resolve()==Path(input_path).resolve() and
                    sha(input_path)==os.environ["BSE_F2G_INPUT_SHA"],"Wrong fixture")
            REPORT["input_sha256"]=sha(input_path)
        window=bpy.context.window
        area=next(a for a in window.screen.areas if a.type=="VIEW_3D")
        region=next(r for r in area.regions if r.type=="WINDOW")
        with bpy.context.temp_override(window=window,area=area,region=region):
            if input_path:
                if obj().mode!="SCULPT":
                    finished(bpy.ops.object.mode_set(mode="SCULPT"),"reenter sculpt")
                before=snapshot("before")
                if CASE=="REOPEN":
                    REPORT["result"]="PASS_REOPEN"
                else:
                    subdivide("refuse",True)
                    after=snapshot("after")
                    require(compare_rna(before,after),"RNA/base state changed on refusal")
                    REPORT["result"]="PASS_REFUSAL"
            else:
                setup()
                before=snapshot("before")
                if CASE in ("L0_REFUSE","L0_LAYER_REFUSE"):
                    subdivide("refuse",True)
                    after=snapshot("after")
                    require(compare_rna(before,after),"L0 RNA/base metadata changed on refusal")
                    REPORT["result"]="PASS_REFUSAL"
                else:
                    target=4 if CASE=="BASE_L4" else 3
                    for level in range(1,target+1):
                        if level==target and CASE=="UNDO":
                            finished(bpy.ops.ed.undo_push(message="F2G before subdivision"),"undo checkpoint")
                        subdivide("to_L"+str(level))
                        row=snapshot("L"+str(level))
                        require(row["layers"]==before["layers"],"Layer metadata changed")
                        if level==2 and CASE=="BASE_CAT":
                            save("checkpoint_L2.blend")
                            snapshot("saved_L2")
                    if CASE=="UNDO":
                        after=row
                        REPORT["undo_context_before"]=dict(active=obj().name,mode=obj().mode,
                            top=mod().total_levels,undo_enabled=bpy.context.preferences.edit.use_global_undo,
                            undo_steps=bpy.context.preferences.edit.undo_steps)
                        dump()
                        finished(bpy.ops.ed.undo("EXEC_DEFAULT",True),"undo subdivision")
                        REPORT["undo_context_after"]=dict(
                            active=bpy.context.object.name if bpy.context.object else None,
                            mode=bpy.context.mode,
                            objects=[dict(name=o.name,modifiers=[(m.name,m.type) for m in o.modifiers])
                                     for o in bpy.data.objects])
                        dump()
                        undo=snapshot("undo")
                        expected=next(s for s in REPORT["steps"] if s["label"]=="L2")
                        require(compare_rna(undo,expected),"Undo RNA/base mismatch")
                        finished(bpy.ops.ed.redo("EXEC_DEFAULT",True),"redo subdivision")
                        redo=snapshot("redo")
                        require(compare_rna(redo,after),"Redo RNA/base mismatch")
                    if CASE in ("BASE_CAT","LAYER_LEGACY","LAYER_COMPACT"):
                        save("final_L3.blend")
                        snapshot("saved_L3")
                    REPORT["result"]="PASS_NATIVE"
        REPORT["peak_working_set_bytes"]=peak_rss()
        dump()
        print("AUDIT14_F2G_NATIVE_COMPLETE",CASE,REPORT["result"],flush=True)
        bpy.ops.wm.quit_blender()
    except Exception:
        REPORT["result"]="FAIL_NATIVE"
        REPORT["error"]=traceback.format_exc()
        dump()
        traceback.print_exc()
        sys.stdout.flush()
        sys.stderr.flush()
        os._exit(1)

bpy.app.timers.register(run,first_interval=1.0)
