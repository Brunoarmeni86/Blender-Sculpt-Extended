"""Independent R09 persistence probe; never writes the reopened blend."""
import bpy, os, json, traceback
from pathlib import Path
out=Path(os.environ["BC2_SHAPEKEY_OUT"])
def run():
    expected=json.loads((out/"shape_report.json").read_text(encoding="utf-8"))
    window=bpy.context.window
    area=next(a for a in window.screen.areas if a.type=="VIEW_3D")
    region=next(r for r in area.regions if r.type=="WINDOW")
    with bpy.context.temp_override(window=window,area=area,region=region):
        ob=bpy.context.active_object
        if not ob or ob.type!="MESH" or ob.data.users!=1: raise RuntimeError("invalid reopened mesh")
        if ob.mode!="SCULPT" and bpy.ops.object.mode_set(mode="SCULPT")!={"FINISHED"}: raise RuntimeError("sculpt reentry failed")
        bpy.context.view_layer.update()
        target=out/"reopen_summary.json"
        if bpy.ops.sculpt.polypaint_blur_probe_v01(action="SUMMARY",filepath=str(target))!={"FINISHED"}: raise RuntimeError("summary failed")
        raw=json.loads(target.read_text(encoding="utf-8"))
        base=expected["state"]["UNDO_RESTORED"]
        state={k:raw[k] for k in base}
        if state!=base or bpy.app.build_hash.decode()!=expected["build"]: raise RuntimeError("reopen parity mismatch")
        if bpy.ops.sculpt.multires_base_fingerprint(label="REOPEN",include_layer_payloads=True,include_surface=True)!={"FINISHED"}: raise RuntimeError("native fingerprint failed")
        return {"status":"REVIEW_REQUIRED","state":state,"qualification":False}
def execute():
    try: result=run()
    except Exception: result={"status":"FAIL","error":traceback.format_exc()}
    (out/"reopen_report.json").write_text(json.dumps(result,indent=2),encoding="utf-8")
    if result["status"]=="FAIL": os._exit(1)
    bpy.ops.wm.quit_blender()
    return None
bpy.app.timers.register(execute,first_interval=5.0)
