"""Run in fresh Blender processes: -b --factory-startup FILE --python-exit-code 17 --python this.py -- OUTPUT CASE"""
import bpy
import json
import os
import sys
import time
import traceback
from pathlib import Path

output, case = sys.argv[sys.argv.index("--") + 1:]
out = Path(output)
report = {"case": case, "pid": os.getpid(), "events": [], "status": "RUNNING"}
start = time.perf_counter()
def mark(name, **extra):
    report["events"].append(dict(name=name, wall=time.perf_counter()-start,
                                 cpu=time.process_time(), epoch=time.time(), **extra))
    out.write_text(json.dumps(report, indent=2), encoding="utf-8")
def timed(name, fn):
    mark(name+"_BEGIN")
    result = fn()
    mark(name+"_END", result=str(result))
    return result
try:
    ob = bpy.context.view_layer.objects.active
    assert ob and ob.type == "MESH" and ob.mode == "SCULPT", "Expected active Sculpt mesh"
    mods = [m for m in ob.modifiers if m.type == "MULTIRES"]
    assert mods, "Expected Multires"
    report["object"] = ob.name
    report["levels"] = [{"name":m.name,"total":m.total_levels,"viewport":m.levels,"sculpt":m.sculpt_levels} for m in mods]
    report["background"] = bpy.app.background
    report["global_undo_preference"] = bpy.context.preferences.edit.use_global_undo
    mark("START")
    if case == "PREUPDATE":
        timed("PREUPDATE", bpy.context.view_layer.update)
    elif case == "PREEVAL":
        def evaluate():
            dg = bpy.context.evaluated_depsgraph_get()
            ev = ob.evaluated_get(dg)
            mesh = ev.to_mesh()
            try:
                return len(mesh.polygons)
            finally:
                ev.to_mesh_clear()
        timed("PREEVAL", evaluate)
    elif case not in ("OUTER", "DIRECT"):
        raise ValueError(case)
    op = (lambda: bpy.ops.sculpt.sculptmode_toggle()) if case == "DIRECT" else (lambda: bpy.ops.object.mode_set(mode="OBJECT"))
    result = timed("FIRST_EXIT", op)
    assert "FINISHED" in result and ob.mode == "OBJECT", "Exit failed"
    for i in range(2):
        result = timed(f"ENTER_{i}", lambda: bpy.ops.object.mode_set(mode="SCULPT"))
        assert "FINISHED" in result and ob.mode == "SCULPT"
        result = timed(f"EXIT_{i}", op)
        assert "FINISHED" in result and ob.mode == "OBJECT"
    report["status"] = "PASS"
    mark("COMPLETE")
except Exception:
    report["status"] = "FAIL"
    report["error"] = traceback.format_exc()
    mark("FAIL")
    raise
