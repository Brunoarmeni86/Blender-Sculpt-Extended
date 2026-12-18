"""R07 viewport workload; disposable process, no save."""
import bpy, os, sys, json, hashlib, traceback, struct
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from bc2_w03_fix08_oracle import vector_delta
from mathutils import Quaternion
from bpy_extras import view3d_utils
out = None
report = None
normal_samples = {}
def check(r):
    if r != {"FINISHED"}: raise RuntimeError(str(r))
def snapshot(label):
    ob = bpy.context.active_object
    mesh = ob.data
    h = hashlib.sha256()
    normals = hashlib.sha256()
    for v in mesh.vertices:
        h.update(struct.pack("<3f", *v.co))
        normals.update(struct.pack("<3f", *v.normal))
    report["states"][label] = {"positions":h.hexdigest(),"vertex_normals":normals.hexdigest(),"vertices":len(mesh.vertices)}
    # Preserve the original raw RNA observation before evaluating new reads.
    try:
        coords = [tuple(v.co) for v in mesh.vertices]
        faces = [tuple(p.vertices) for p in mesh.polygons]
        raw = [tuple(v.normal) for v in mesh.vertices]
        temporary = bpy.data.meshes.new("BC2_FIX08_detached_normal_oracle")
        try:
            temporary.from_pydata(coords, [], faces)
            temporary.update()
            reference = [tuple(v.normal) for v in temporary.vertices]
        finally:
            bpy.data.meshes.remove(temporary)
        bpy.context.view_layer.update()
        current = bpy.context.active_object
        fresh = [tuple(v.normal) for v in current.data.vertices]
        evaluated = current.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
        evaluated_coords = [tuple(v.co) for v in evaluated.vertices]
        evaluated_normals = [tuple(v.normal) for v in evaluated.vertices]
        evidence = {"raw_vs_detached": vector_delta(raw, reference),
                    "updated_vs_detached": vector_delta(fresh, reference),
                    "raw_vs_updated": vector_delta(raw, fresh),
                    "evaluated_coordinates_match": evaluated_coords == coords}
        if evaluated_coords == coords:
            evidence["evaluated_vs_detached"] = vector_delta(evaluated_normals, reference)
        report.setdefault("normal_diagnostics", {})[label] = evidence
        normal_samples[label] = {"raw":raw,"updated":fresh,"detached":reference}
        pair = {"UNDO":"BEFORE","REDO":"AFTER"}.get(label)
        if pair in normal_samples:
            evidence["paired_checkpoint"] = {
                k: vector_delta(normal_samples[pair][k], normal_samples[label][k])
                for k in normal_samples[label]}
    except Exception:
        report.setdefault("normal_diagnostics", {})[label] = {"error":traceback.format_exc()}
def run():
    window = bpy.context.window
    area = next(a for a in window.screen.areas if a.type=="VIEW_3D")
    region = next(r for r in area.regions if r.type=="WINDOW")
    with bpy.context.temp_override(window=window,area=area,region=region):
        ob = bpy.context.active_object
        if not ob or ob.type!="MESH": raise RuntimeError("mesh required")
        if os.environ["BC2_DRAW_DOMAIN"]!="MESH" or any(m.type=="MULTIRES" for m in ob.modifiers):
            raise RuntimeError("only ordinary mesh workload implemented")
        if ob.mode!="SCULPT": check(bpy.ops.object.mode_set(mode="SCULPT"))
        if any(not p.use_smooth for p in ob.data.polygons): raise RuntimeError("flat faces outside compact admission")
        sharp=ob.data.attributes.get("sharp_face")
        if sharp and any(v.value for v in sharp.data): raise RuntimeError("sharp faces outside compact admission")
        if ob.use_dynamic_topology_sculpting: raise RuntimeError("BMesh unsupported")
        area.spaces.active.shading.type="SOLID"
        area.spaces.active.shading.color_type="SINGLE"
        area.spaces.active.overlay.show_overlays=False
        check(bpy.ops.wm.tool_set_by_id(name="builtin.brush",space_type="VIEW_3D"))
        check(bpy.ops.brush.asset_activate(asset_library_type="ESSENTIALS",relative_asset_identifier="brushes/essentials_brushes-mesh_sculpt.blend/Brush/Draw"))
        brush=bpy.context.tool_settings.sculpt.brush
        if not brush or brush.sculpt_brush_type != "DRAW":
            raise RuntimeError("Native Draw brush not active")
        ups = getattr(bpy.context.tool_settings.sculpt, "unified_paint_settings", None)
        if ups is None:
            ups = getattr(bpy.context.tool_settings, "unified_paint_settings", None)
        if ups is not None:
            for prop in ("use_unified_size", "use_unified_strength"):
                if hasattr(ups, prop): setattr(ups, prop, False)
        for axis in ("x", "y", "z"):
            setattr(ob.data, "use_mirror_" + axis, False)
        for prop in ("jitter", "jitter_absolute", "use_pressure_size", "use_pressure_strength"):
            if hasattr(brush, prop): setattr(brush, prop, 0)
        brush.size=60
        brush.strength=0.25
        rv=area.spaces.active.region_3d
        rv.view_perspective="ORTHO"
        rv.view_rotation=Quaternion((1,0,0,0))
        rv.view_location=ob.location
        rv.view_distance=max(ob.dimensions)*2
        rv.update()
        bpy.context.view_layer.update()
        snapshot("BEFORE")
        def poll_context(label):
            ctx = bpy.context
            active = ctx.active_object
            brush = ctx.tool_settings.sculpt.brush
            report.setdefault("stroke_context", {})[label] = {
                "poll": bpy.ops.sculpt.brush_stroke.poll(),
                "mode": ctx.mode,
                "object_mode": active.mode if active else None,
                "area": ctx.area.type if ctx.area else None,
                "region": ctx.region.type if ctx.region else None,
                "brush": brush.name if brush else None,
                "brush_type": brush.sculpt_brush_type if brush else None,
            }
        poll_context("after_setup")
        # A forced redraw can change operator context inside the override.
        # Execute first, as in the working Commit workload; record poll separately.
        dg = bpy.context.evaluated_depsgraph_get()
        stroke=[]
        inv=ob.matrix_world.inverted()
        for i in range(16):
            mouse=(region.width/2-20+40*i/15,region.height/2)
            origin=inv@view3d_utils.region_2d_to_origin_3d(region,rv,mouse)
            direction=(inv.to_3x3()@view3d_utils.region_2d_to_vector_3d(region,rv,mouse)).normalized()
            hit,co,_,_=ob.ray_cast(origin,direction,depsgraph=dg)
            if not hit: raise RuntimeError("ray miss")
            stroke.append(dict(name="",location=tuple(co),mouse=mouse,mouse_event=mouse,pressure=1.,size=60.,time=i*.01,is_start=i==0,x_tilt=0.,y_tilt=0.))
        poll_context("before_stroke")
        if not bpy.ops.sculpt.brush_stroke.poll():
            raise RuntimeError("Draw stroke poll failed before execution")
        check(bpy.ops.sculpt.brush_stroke("EXEC_DEFAULT",True,stroke=stroke,mode="NORMAL",ignore_background_click=False))
        bpy.context.view_layer.update()
        snapshot("AFTER")
        if report["states"]["BEFORE"]["positions"]==report["states"]["AFTER"]["positions"]: raise RuntimeError("no geometry change")
        check(bpy.ops.ed.undo("EXEC_DEFAULT",True))
        snapshot("UNDO")
        check(bpy.ops.ed.redo("EXEC_DEFAULT",True))
        snapshot("REDO")
        report["coordinate_parity"] = all(report["states"][a]["positions"] == report["states"][b]["positions"]
                                          for a,b in (("UNDO","BEFORE"),("REDO","AFTER")))
        report["raw_normal_parity"] = all(report["states"][a]["vertex_normals"] == report["states"][b]["vertex_normals"]
                                          for a,b in (("UNDO","BEFORE"),("REDO","AFTER")))
        if report["states"]["UNDO"]!=report["states"]["BEFORE"] or report["states"]["REDO"]!=report["states"]["AFTER"]: raise RuntimeError("undo parity")
        poll_context("before_final_redraw")
        check(bpy.ops.wm.redraw_timer(type="DRAW_WIN_SWAP",iterations=3))
        poll_context("after_final_redraw")
def execute_case(output):
    global out, report, normal_samples
    normal_samples = {}
    out = Path(output)
    out.mkdir(parents=True, exist_ok=True)
    report = {"qualification": False, "states": {}, "build": bpy.app.build_hash.decode(), "domain": "MESH"}
    try:
        run()
        report["status"]="REVIEW_REQUIRED"
    except Exception:
        report.update(status="FAIL",error=traceback.format_exc())
    (out/"draw_report.json").write_text(json.dumps(report,indent=2))
    return report

def execute():
    result = execute_case(os.environ["BC2_DRAW_OUT"])
    if result["status"] == "FAIL": os._exit(1)
    bpy.ops.wm.quit_blender()
    return None

if __name__ == "__main__":
    bpy.app.timers.register(execute, first_interval=5.0)

