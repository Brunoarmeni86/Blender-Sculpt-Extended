"""R08 repeated real sculpt commit workload, adapted from PERF01."""
import bpy, os, json, time, traceback
from pathlib import Path
from mathutils import Quaternion
from bpy_extras import view3d_utils
OUT = None
SIZE=90
REPORT = None
def require(value,message):
    if not value: raise RuntimeError(message)
def finished(result,label):
    require(result=={"FINISHED"},label+": "+str(result))
def obj(): return bpy.context.active_object
def snapshot(label):
    path=OUT/(label+".json")
    finished(bpy.ops.sculpt.polypaint_blur_probe_v01(action="SUMMARY",filepath=str(path)),label)
    raw=json.loads(path.read_text(encoding="utf-8"))
    keys=("positions_hash","layer_hash","colors_hash","base_color_hash","mask_hash","face_sets_hash","protection_hash","hidden_samples","sample_count","level","master_level")
    result={k:raw[k] for k in keys}
    require(result["level"]>0 and result["sample_count"]>0,"invalid Multires domain")
    REPORT["state"][label]=result
    finished(bpy.ops.sculpt.multires_base_fingerprint(label=label,include_layer_payloads=True,include_surface=True),label)
    return result
def setup_brush(area, region, brush_name):
    for axis in ("x", "y", "z"):
        setattr(obj().data, "use_mirror_" + axis, False)
    finished(bpy.ops.wm.tool_set_by_id(name="builtin.brush", space_type="VIEW_3D"),
             "geometry tool")
    finished(bpy.ops.brush.asset_activate(asset_library_type="ESSENTIALS",
        relative_asset_identifier="brushes/essentials_brushes-mesh_sculpt.blend/Brush/" + brush_name),
        brush_name)
    sculpt = bpy.context.tool_settings.sculpt
    brush = sculpt.brush
    expected = {"Draw": "DRAW", "Smooth": "SMOOTH", "Clay Strips": "CLAY_STRIPS"}[brush_name]
    require(brush and brush.sculpt_brush_type == expected, "Native asset not active: " + brush_name)
    ups = getattr(sculpt, "unified_paint_settings", None)
    if ups is None:
        ups = getattr(bpy.context.tool_settings, "unified_paint_settings", None)
    if ups is not None:
        for name in ("use_unified_size", "use_unified_strength"):
            if hasattr(ups, name):
                setattr(ups, name, False)
    brush.size = SIZE
    brush.strength = 0.2
    for name in ("jitter", "jitter_absolute", "use_pressure_size", "use_pressure_strength"):
        if hasattr(brush, name):
            setattr(brush, name, 0)
    rv3d = area.spaces.active.region_3d
    rv3d.view_perspective = "ORTHO"
    rv3d.view_rotation = Quaternion((1.0, 0.0, 0.0, 0.0))
    rv3d.view_location = obj().location
    rv3d.view_distance = 3.2
    bpy.context.view_layer.update()
    rv3d.update()
    REPORT["viewport"] = [region.width, region.height]
    REPORT["brush"] = dict(name=brush.name, kind=brush.sculpt_brush_type,
                           size=brush.size, strength=brush.strength,
                           spacing=brush.spacing, stroke_method=str(brush.stroke_method))
    # Record actual asset settings; do not silently change behavior to make
    # isolation look stronger. RNA properties may differ between builds.
    for name in ("use_smooth_shape_preserve", "auto_smooth_factor", "plane_offset",
                 "tilt_strength_factor", "smooth_deform_type", "use_pressure_offset",
                 "use_original_normal", "use_original_plane", "use_accumulate",
                 "sculpt_preserve_other_layers"):
        if hasattr(brush, name):
            value = getattr(brush, name)
            if isinstance(value, (bool, int, float, str)):
                REPORT["brush"][name] = value
    return rv3d


def stroke_points(region, rv3d, dx=0, dy=0):
    cx, cy = region.width / 2 + dx, region.height / 2 + dy
    length = min(50, region.width / 8)
    inv = obj().matrix_world.inverted()
    dg = bpy.context.evaluated_depsgraph_get()
    points = []
    for j in range(12):
        mouse = (cx - length / 2 + length * j / 11, cy)
        origin = inv @ view3d_utils.region_2d_to_origin_3d(region, rv3d, mouse)
        direction = (inv.to_3x3() @ view3d_utils.region_2d_to_vector_3d(
            region, rv3d, mouse)).normalized()
        hit, co, _, _ = obj().ray_cast(origin, direction, depsgraph=dg)
        require(hit, "Draw path missed fixture")
        points.append(dict(name="", location=tuple(co), mouse=mouse, mouse_event=mouse,
                           pressure=1.0, size=float(SIZE), time=j * 0.02,
                           is_start=j == 0, x_tilt=0.0, y_tilt=0.0))
    return points



def main():
    window=bpy.context.window
    area=next(a for a in window.screen.areas if a.type=="VIEW_3D")
    region=next(r for r in area.regions if r.type=="WINDOW")
    with bpy.context.temp_override(window=window,area=area,region=region):
        require(obj() and obj().type=="MESH" and obj().data.users==1,"single-owner mesh required")
        mods=[m for m in obj().modifiers if m.type=="MULTIRES"]
        require(len(mods)==1 and len(mods[0].sculpt_layers)>=2,"multilayer fixture required")
        if obj().mode!="SCULPT": finished(bpy.ops.object.mode_set(mode="SCULPT"),"enter")
        rv=setup_brush(area,region,"Draw")
        previous=snapshot("BASE")
        for i in range(4):
            stroke=stroke_points(region,rv)
            finished(bpy.ops.sculpt.brush_stroke("EXEC_DEFAULT",True,stroke=stroke,mode="NORMAL",ignore_background_click=False),"stroke")
            t=time.perf_counter()
            finished(bpy.ops.sculpt.multires_layer_commit("EXEC_DEFAULT"),"commit")
            REPORT["timings_ms"][str(i)]=(time.perf_counter()-t)*1000
            bpy.context.view_layer.update()
            current=snapshot("COMMIT_"+str(i))
            require(current["positions_hash"]!=previous["positions_hash"],"ineffective stroke")
            for k in ("colors_hash","base_color_hash","mask_hash","face_sets_hash","protection_hash","hidden_samples","sample_count","level","master_level"):
                require(current[k]==previous[k],"protected channel changed: "+k)
            previous=current
        # Reacquire RNA after Undo/Redo and mode transitions.
        finished(bpy.ops.ed.undo("EXEC_DEFAULT",True),"undo commit")
        bpy.context.view_layer.update()
        undone=snapshot("UNDO")
        finished(bpy.ops.ed.redo("EXEC_DEFAULT",True),"redo commit")
        bpy.context.view_layer.update()
        require(snapshot("REDO")==previous,"redo did not restore committed state")
        REPORT["undo_changed_state"]=undone!=previous
        finished(bpy.ops.object.mode_set(mode="OBJECT"),"exit sculpt")
        bpy.context.view_layer.update()
        finished(bpy.ops.object.mode_set(mode="SCULPT"),"reenter sculpt")
        bpy.context.view_layer.update()
        require(snapshot("REENTER")==previous,"mode transition changed committed state")
        mod=next(m for m in obj().modifiers if m.type=="MULTIRES")
        level=mod.sculpt_levels
        REPORT["level_transition_exercised"]=False
        if level>1:
            mod.sculpt_levels=level-1
            bpy.context.view_layer.update()
            snapshot("LOWER_LEVEL")
            mod.sculpt_levels=level
            bpy.context.view_layer.update()
            require(snapshot("RESTORED_LEVEL")==previous,"level restoration changed committed state")
            REPORT["level_transition_exercised"]=True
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
    (OUT/"commit_report.json").write_text(json.dumps(REPORT,indent=2),encoding="utf-8")
    return REPORT

def execute():
    result = execute_case(os.environ["BC2_COMMIT_OUT"])
    if result["status"] == "FAIL": os._exit(1)
    bpy.ops.wm.quit_blender()
    return None

if __name__ == "__main__":
    bpy.app.timers.register(execute, first_interval=5.0)
