"""R09 native Shape Key value-cycle diagnostic on an existing multilayer fixture."""
import bpy, os, json, time, traceback
from pathlib import Path
OUT = None
REPORT = None
def require(ok,msg):
    if not ok: raise RuntimeError(msg)
def snapshot(label):
    path=OUT/(label+".json")
    require(bpy.ops.sculpt.polypaint_blur_probe_v01(action="SUMMARY",filepath=str(path))=={"FINISHED"},label)
    raw=json.loads(path.read_text(encoding="utf-8"))
    keys=("positions_hash","layer_hash","colors_hash","base_color_hash","mask_hash","face_sets_hash","hidden_samples","sample_count","level","master_level")
    state={k:raw[k] for k in keys}
    require(state["level"]>0 and state["sample_count"]>0,"invalid domain")
    REPORT["state"][label]=state
    require(bpy.ops.sculpt.multires_base_fingerprint(label=label,include_layer_payloads=True,include_surface=True)=={"FINISHED"},label)
    return state
def main():
    window=bpy.context.window
    area=next(a for a in window.screen.areas if a.type=="VIEW_3D")
    region=next(r for r in area.regions if r.type=="WINDOW")
    with bpy.context.temp_override(window=window,area=area,region=region):
        ob=bpy.context.active_object
        require(ob and ob.type=="MESH" and ob.data.users==1,"single-owner mesh required")
        mods=[m for m in ob.modifiers if m.type=="MULTIRES"]
        require(len(mods)==1 and len(mods[0].sculpt_layers)>=2,"multilayer fixture required")
        keys=ob.data.shape_keys
        require(keys and keys.use_relative and len(keys.key_blocks)>1,"relative Shape Key required")
        key=keys.key_blocks[1]
        require(not key.mute and key.slider_min<=0 and key.slider_max>=1,"unmuted 0..1 key required")
        require(not keys.animation_data,"static fixture required for isolated value test")
        if ob.mode!="SCULPT": require(bpy.ops.object.mode_set(mode="SCULPT")=={"FINISHED"},"enter sculpt")
        original=key.value
        base=snapshot("BASE")
        previous=base
        try:
            for i,value in enumerate((0.25,0.75,0.0,1.0,0.25,0.75,original)):
                label="VALUE_"+str(i)
                t=time.perf_counter()
                key.value=value
                bpy.context.view_layer.update()
                REPORT["timings_ms"][label]=(time.perf_counter()-t)*1000
                require(abs(key.value-value)<1e-6,"RNA value mismatch")
                state=snapshot(label)
                for k in ("layer_hash","colors_hash","base_color_hash","mask_hash","face_sets_hash","hidden_samples","sample_count","level","master_level"):
                    require(state[k]==base[k],"protected channel changed: "+k)
                previous=state
            require(REPORT["state"]["VALUE_0"]["positions_hash"]!=REPORT["state"]["VALUE_1"]["positions_hash"],"ineffective key")
            require(REPORT["state"]["VALUE_0"]==REPORT["state"]["VALUE_4"],"repeat mismatch")
            require(REPORT["state"]["VALUE_1"]==REPORT["state"]["VALUE_5"],"repeat mismatch")
            require(previous==base,"restore mismatch")
        finally:
            key.value=original
            bpy.context.view_layer.update()
        # Disposable fixture: create a temporary animation only after static parity.
        scene=bpy.context.scene
        original_frame=scene.frame_current
        try:
            for frame,value in ((1,0.25),(11,0.75),(21,0.25)):
                key.value=value
                require(key.keyframe_insert(data_path="value",frame=frame),"keyframe insertion failed")
            for i,(frame,value,reference) in enumerate(((1,0.25,"VALUE_0"),(11,0.75,"VALUE_1"),(21,0.25,"VALUE_0"),(11,0.75,"VALUE_1"),(1,0.25,"VALUE_0"))):
                t=time.perf_counter()
                scene.frame_set(frame)
                bpy.context.view_layer.update()
                label="ANIM_"+str(i)
                REPORT["timings_ms"][label]=(time.perf_counter()-t)*1000
                require(abs(key.value-value)<1e-6,"animated RNA value mismatch")
                require(snapshot(label)==REPORT["state"][reference],"animated geometry or protected channel mismatch")
        finally:
            keys.animation_data_clear()
            scene.frame_set(original_frame)
            key.value=original
            bpy.context.view_layer.update()
        require(snapshot("ANIM_RESTORED")==base,"animation cleanup mismatch")
        REPORT["animation_exercised"]=True
        # Explicit undo boundaries isolate RNA edits from earlier animation work.
        def push(message):
            require(bpy.ops.ed.undo_push(message=message)=={"FINISHED"},message)
        def active_key():
            return bpy.context.active_object.data.shape_keys.key_blocks[1]
        active_key().value=0.25
        bpy.context.view_layer.update()
        require(snapshot("UNDO_BASE")==REPORT["state"]["VALUE_0"],"undo baseline mismatch")
        push("BC2 Shape Key baseline")
        active_key().value=0.75
        bpy.context.view_layer.update()
        require(snapshot("UNDO_EDIT")==REPORT["state"]["VALUE_1"],"undo edit mismatch")
        push("BC2 Shape Key edit")
        require(bpy.ops.ed.undo("EXEC_DEFAULT",True)=={"FINISHED"},"shape undo")
        bpy.context.view_layer.update()
        require(abs(active_key().value-0.25)<1e-6,"undo RNA mismatch")
        require(snapshot("UNDONE")==REPORT["state"]["UNDO_BASE"],"undo payload mismatch")
        require(bpy.ops.ed.redo("EXEC_DEFAULT",True)=={"FINISHED"},"shape redo")
        bpy.context.view_layer.update()
        require(abs(active_key().value-0.75)<1e-6,"redo RNA mismatch")
        require(snapshot("REDONE")==REPORT["state"]["UNDO_EDIT"],"redo payload mismatch")
        active_key().value=original
        bpy.context.view_layer.update()
        require(snapshot("UNDO_RESTORED")==base,"undo cycle restoration mismatch")
        REPORT["explicit_undo_cycle_exercised"]=True
        REPORT["interactive_undo_verified"]=False
        # Save a disposable copy; reopening is performed by a separate process.
        target=OUT/"persistence.blend"
        require(not target.exists(),"persistence target already exists")
        require(bpy.ops.wm.save_as_mainfile(filepath=str(target),copy=True)=={"FINISHED"},"save copy failed")
        require(target.is_file(),"missing saved copy")
        REPORT["persistence_copy"]=str(target)
        REPORT["persistence_verified"]=False
def execute_case(output):
    global OUT, REPORT
    OUT = Path(output)
    OUT.mkdir(parents=True, exist_ok=True)
    REPORT={"qualification":False,"state":{},"timings_ms":{},"build":bpy.app.build_hash.decode()}
    try:
        main()
        REPORT["status"]="COMPLETE_REVIEW_REQUIRED"
    except Exception:
        REPORT.update(status="FAIL",error=traceback.format_exc())
    (OUT/"shape_report.json").write_text(json.dumps(REPORT,indent=2),encoding="utf-8")
    return REPORT

def execute():
    result = execute_case(os.environ["BC2_SHAPEKEY_OUT"])
    if result["status"] == "FAIL": os._exit(1)
    bpy.ops.wm.quit_blender()
    return None

if __name__ == "__main__":
    bpy.app.timers.register(execute, first_interval=5.0)
