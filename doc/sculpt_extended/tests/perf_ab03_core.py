"""Run in Blender background on a disposable fixture. No brush simulation."""
import bpy
import json
import os
import time
import statistics
import traceback
from pathlib import Path

out = Path(os.environ["BSE_TEST_REPORT"])
out.mkdir(parents=True, exist_ok=True)
target = int(os.environ.get("BSE_TARGET_LEVEL", "2"))
reps = int(os.environ.get("BSE_REPS", "20"))
results = []
report = dict(target=target, repetitions=reps, results=results, status="FAIL")
def timed(name, fn, n=reps):
    values = []
    for i in range(n+1):
        t = time.perf_counter()
        fn()
        bpy.context.view_layer.update()
        ms = (time.perf_counter()-t)*1000
        if i: values.append(ms)
    ordered = sorted(values)
    results.append(dict(operation=name, samples_ms=values, median_ms=statistics.median(values),
                        p95_ms=ordered[max(0,(95*len(values)+99)//100-1)], max_ms=max(values)))
    print("AB03",json.dumps(results[-1]),flush=True)
def require(result):
    if result != {"FINISHED"}: raise RuntimeError(str(result))
try:
    fixture = Path(os.environ["BSE_INPUT_BLEND"]).resolve(strict=True)
    t = time.perf_counter()
    require(bpy.ops.wm.open_mainfile(filepath=str(fixture), load_ui=False))
    if Path(bpy.data.filepath).resolve() != fixture:
        raise RuntimeError("fixture identity mismatch")
    report["input"] = str(fixture)
    results.append(dict(operation="open_fixture",ms=(time.perf_counter()-t)*1000))
    report["objects"] = [{"name": o.name, "type": o.type, "modifiers": [{"name": m.name, "type": m.type} for m in o.modifiers]} for o in bpy.context.view_layer.objects]
    obj = bpy.context.view_layer.objects.get("Cube")
    if obj is None or obj.type != "MESH": raise RuntimeError("Cube mesh not in active view layer")
    current = bpy.context.object
    if current and current.mode != "OBJECT": require(bpy.ops.object.mode_set(mode="OBJECT"))
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    report["selected_object"] = obj.name
    mods = [m for m in obj.modifiers if m.type=="MULTIRES"]
    if len(mods)!=1: raise RuntimeError("one Multires required")
    m=mods[0]
    report["modifier_rna"] = [p.identifier for p in m.bl_rna.properties]
    if len(m.sculpt_layers):
        report["layer_rna"] = [p.identifier for p in m.sculpt_layers[0].bl_rna.properties]
    report["base_faces"]=len(obj.data.polygons)
    report["initial_level"]=m.total_levels
    report["layers"]=len(m.sculpt_layers)
    if target<m.total_levels: raise RuntimeError("target below existing top level")
    while m.total_levels<target:
        t=time.perf_counter()
        old=m.total_levels
        require(bpy.ops.object.multires_subdivide(modifier=m.name))
        bpy.context.view_layer.update()
        if m.total_levels!=old+1: raise RuntimeError("subdivision did not advance")
        results.append(dict(operation="subdivision",level=m.total_levels,ms=(time.perf_counter()-t)*1000))
    m.levels=target
    m.sculpt_levels=target
    bpy.context.view_layer.update()
    if len(m.sculpt_layers)<2: raise RuntimeError("two layers required for this fixture")
    idx=m.active_sculpt_layer_index
    if not 0<=idx<len(m.sculpt_layers): raise RuntimeError("invalid active layer")
    other=(idx+1)%len(m.sculpt_layers)
    def switch():
        m.active_sculpt_layer_index=other if m.active_sculpt_layer_index==idx else idx
    timed("object_active_layer",switch)
    m.active_sculpt_layer_index=idx
    layer=m.sculpt_layers[idx]
    visible=layer.visible
    strength=layer.strength
    timed("object_visibility",lambda:setattr(layer,"visible",not layer.visible))
    layer.visible=visible
    timed("object_strength",lambda:setattr(layer,"strength",strength*0.5 if layer.strength==strength else strength))
    layer.strength=strength
    timed("object_level",lambda:setattr(m,"levels",target-1 if m.levels==target else target))
    m.levels=target
    bpy.context.view_layer.update()
    t=time.perf_counter()
    require(bpy.ops.object.mode_set(mode="SCULPT"))
    bpy.context.view_layer.update()
    results.append(dict(operation="sculpt_enter",ms=(time.perf_counter()-t)*1000))
    timed("sculpt_active_layer",switch)
    m.active_sculpt_layer_index=idx
    timed("sculpt_visibility",lambda:setattr(layer,"visible",not layer.visible))
    layer.visible=visible
    timed("sculpt_strength",lambda:setattr(layer,"strength",strength*0.5 if layer.strength==strength else strength))
    layer.strength=strength
    timed("sculpt_level",lambda:setattr(m,"sculpt_levels",target-1 if m.sculpt_levels==target else target))
    m.sculpt_levels=target
    bpy.context.view_layer.update()
    t=time.perf_counter()
    require(bpy.ops.wm.save_as_mainfile(filepath=str(out/"benchmark.blend"),copy=True))
    results.append(dict(operation="save_copy",ms=(time.perf_counter()-t)*1000,bytes=(out/"benchmark.blend").stat().st_size))
    report["status"]="MEASURED_NOT_CERTIFIED"
except Exception:
    report["error"]=traceback.format_exc()
finally:
    (out/"summary.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    print("AB03_RESULT",report["status"],flush=True)
