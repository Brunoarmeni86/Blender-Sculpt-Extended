"""Run in Blender GUI, one domain per process, with --domain and --output."""
import argparse
import hashlib
import json
import math
import sys
import traceback
from pathlib import Path
import bpy

sys.path.insert(0, str(Path(__file__).resolve().parent))
import bc2_w03_commit_workload as brush

def require(ok, msg):
    if not ok:
        raise RuntimeError(msg)

def done(result):
    require(result == {"FINISHED"}, str(result))

def generate(domain, output):
    output.mkdir(parents=True, exist_ok=True)
    target = output / ("BC2_" + domain + ".blend")
    require(not target.exists(), "fixture already exists")
    if bpy.context.object and bpy.context.object.mode != "OBJECT":
        done(bpy.ops.object.mode_set(mode="OBJECT"))
    bpy.ops.object.select_all(action="SELECT")
    done(bpy.ops.object.delete())
    done(bpy.ops.mesh.primitive_cube_add(size=2))
    ob = bpy.context.object
    ob.name = "BC2_" + domain
    done(bpy.ops.object.mode_set(mode="EDIT"))
    done(bpy.ops.mesh.subdivide(number_cuts=63 if domain=="MESH" else 7))
    done(bpy.ops.object.mode_set(mode="OBJECT"))
    for v in ob.data.vertices:
        v.co = v.co.normalized()
    for p in ob.data.polygons:
        p.use_smooth = True
    ob.data.update()
    colors = ob.data.color_attributes.new(name="BC2Color", type="FLOAT_COLOR", domain="POINT")
    for v, c in zip(ob.data.vertices, colors.data):
        c.color = (0.4+0.2*v.co.x, 0.4+0.2*v.co.y, 0.4+0.2*v.co.z, 1)
    ob.data.color_attributes.active_color = colors
    fs = ob.data.attributes.new(".sculpt_face_set", "INT", "FACE")
    for p in ob.data.polygons:
        fs.data[p.index].value = 1 if p.center.x >= 0 else 2
    if domain == "SHAPEKEY":
        ob.shape_key_add(name="Basis")
        key = ob.shape_key_add(name="BC2Deform")
        for v in key.data:
            v.co.z += 0.06 * math.cos(v.co.x * 2)
        key.value = 0
    if domain != "MESH":
        mod = ob.modifiers.new("Multires", "MULTIRES")
        for _ in range(4):
            done(bpy.ops.object.multires_subdivide(modifier=mod.name))
        mod.sculpt_levels = mod.total_levels
    window = bpy.context.window
    area = next(a for a in window.screen.areas if a.type == "VIEW_3D")
    region = next(r for r in area.regions if r.type == "WINDOW")
    evidence = []
    with bpy.context.temp_override(window=window, area=area, region=region):
        done(bpy.ops.object.mode_set(mode="SCULPT"))
        if domain != "MESH":
            brush.OUT = output
            brush.REPORT = {"state": {}}
            for i in range(3):
                done(bpy.ops.sculpt.multires_layer_add())
                mod.active_sculpt_layer_index = i
                mod.sculpt_layer_recording = True
                bpy.context.view_layer.update()
                rv = brush.setup_brush(area, region, "Draw")
                before = brush.snapshot(f"{domain}_before_{i}")
                stroke = brush.stroke_points(region, rv, dx=(i-1)*35, dy=35)
                done(bpy.ops.sculpt.brush_stroke("EXEC_DEFAULT", True, stroke=stroke,
                     mode="NORMAL", ignore_background_click=False))
                done(bpy.ops.sculpt.multires_layer_commit("EXEC_DEFAULT"))
                bpy.context.view_layer.update()
                after = brush.snapshot(f"{domain}_after_{i}")
                require(before["positions_hash"] != after["positions_hash"], "ineffective stroke")
                require(before["layer_hash"] != after["layer_hash"], "unchanged layer payload")
            require(len(mod.sculpt_layers)==3, "unexpected layer count")
            baseline = brush.snapshot(domain+"_baseline")
            for i, layer in enumerate(mod.sculpt_layers):
                old = layer.strength
                layer.strength = 0 if old != 0 else 1
                bpy.context.view_layer.update()
                changed = brush.snapshot(f"{domain}_weight_{i}")
                require(changed["positions_hash"] != baseline["positions_hash"], "empty layer")
                layer.strength = old
                bpy.context.view_layer.update()
                require(brush.snapshot(f"{domain}_restore_{i}") == baseline, "restore mismatch")
                evidence.append(i)
        done(bpy.ops.object.mode_set(mode="OBJECT"))
    done(bpy.ops.wm.save_as_mainfile(filepath=str(target)))
    return {"status":"GENERATED_REVIEW_REQUIRED", "domain":domain,
            "build":bpy.app.build_hash.decode(), "file":str(target),
            "sha256":hashlib.sha256(target.read_bytes()).hexdigest(),
            "effective_layers":evidence, "reopen_verified":False}

def main():
    p = argparse.ArgumentParser()
    p.add_argument("--domain", choices=("MULTIRES","MESH","SHAPEKEY"), required=True)
    p.add_argument("--output", type=Path, required=True)
    a = p.parse_args(sys.argv[sys.argv.index("--")+1:])
    def run():
        import os
        try:
            result = generate(a.domain, a.output.resolve())
            (a.output / (a.domain+"_manifest.json")).write_text(json.dumps(result, indent=2))
        except Exception:
            traceback.print_exc()
            os._exit(1)
        bpy.ops.wm.quit_blender()
        return None
    bpy.app.timers.register(run, first_interval=5.0)

if __name__ == "__main__":
    main()
