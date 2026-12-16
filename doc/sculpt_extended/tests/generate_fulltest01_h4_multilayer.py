"""Run with Blender --background --factory-startup --python-exit-code 1 --python this.py -- OUTPUT.blend.
Candidate fixture for AUDIT04 --populated-fixture; native validation required.
"""
import bpy
import sys
import math
import os
import struct
from mathutils import Quaternion

sys.stdout.reconfigure(line_buffering=True, write_through=True)
out = os.path.abspath(sys.argv[sys.argv.index("--") + 1])
if os.path.exists(out):
    raise RuntimeError("Refusing to overwrite fixture")

def require(condition, message):
    if not condition:
        raise RuntimeError(message)

def finished(result):
    require("FINISHED" in result, str(result))

def fingerprint(label):
    finished(bpy.ops.sculpt.multires_base_fingerprint(
        label=label, include_layer_payloads=True, include_surface=True))

bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete()
finished(bpy.ops.mesh.primitive_cube_add())
obj = bpy.context.object
obj.name = "H4_C1_FIXTURE"
mod = obj.modifiers.new("H4_C1_MULTIRES", "MULTIRES")
for _ in range(3):
    finished(bpy.ops.object.multires_subdivide(modifier=mod.name))
mod.sculpt_levels = 3
mod.levels = 3
bpy.context.preferences.edit.use_global_undo = True
finished(bpy.ops.ed.undo_push(message="H4 initial state"))
finished(bpy.ops.object.mode_set(mode="SCULPT"))
obj.use_mesh_mirror_x = False
obj.use_mesh_mirror_y = False
obj.use_mesh_mirror_z = False
window = bpy.context.window_manager.windows[0]
area = next(a for a in window.screen.areas if a.type == "VIEW_3D")
region = next(r for r in area.regions if r.type == "WINDOW")
specs = [
    ("Broad Volume", 1.0, 0.0, 0.35, 50),
    ("Local Detail", 0.65, 0.22, 0.20, 28),
    ("Overlap Detail", 0.35, -0.10, 0.25, 38),
]
uids = []
with bpy.context.temp_override(window=window, area=area, region=region):
    rv = area.spaces.active.region_3d
    rv.view_rotation = Quaternion((1, 0, 0, 0))
    rv.view_location = (0, 0, 0)
    rv.view_distance = 5.0
    rv.view_perspective = "ORTHO"
    # Never call rv.update() in background.
    fields = {p.identifier for p in bpy.types.OperatorStrokeElement.bl_rna.properties}
    for index, (name, strength, y, pressure, size) in enumerate(specs):
        finished(bpy.ops.sculpt.multires_layer_add())
        mod = obj.modifiers["H4_C1_MULTIRES"]
        layer = mod.sculpt_layers[mod.active_sculpt_layer_index]
        uid = layer.sculpt_uid
        require(uid > 0 and uid not in uids, "Invalid native UID")
        uids.append(uid)
        layer.name = name
        mod.sculpt_layer_recording = True
        brush = bpy.context.scene.tool_settings.sculpt.brush
        require(brush is not None, "No active brush")
        brush.strength = pressure
        brush.size = size
        fingerprint("H4_BEFORE_%d" % index)
        stroke = []
        for i in range(9):
            mouse = (region.width * .5 + i * 2, region.height * .5)
            point = dict(name="", location=(-.3+i*.075,y,.8), mouse=mouse,
                         mouse_event=mouse, pressure=1.0, size=float(size),
                         time=i*.02, is_start=i==0, x_tilt=0., y_tilt=0.)
            stroke.append({k:v for k,v in point.items() if k in fields})
        finished(bpy.ops.sculpt.brush_stroke("EXEC_DEFAULT", stroke=stroke,
                     mode="NORMAL", override_location=True))
        fingerprint("H4_STROKE_%d" % index)
        finished(bpy.ops.sculpt.multires_layer_commit())
        fingerprint("H4_COMMIT_%d" % index)
        mod.sculpt_layer_recording = False
finished(bpy.ops.object.mode_set(mode="OBJECT"))
mod = obj.modifiers["H4_C1_MULTIRES"]
require(len(mod.sculpt_layers)==3, "Wrong layer count")
for layer, spec, uid in zip(mod.sculpt_layers, specs, uids):
    require(layer.sculpt_uid == uid and layer.residual_stage_count == 0,
            "Unexpected identity or residual")
    layer.strength = spec[1]
    require(layer.visible, "Layer hidden")
def positions():
    bpy.context.view_layer.update()
    ev = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    mesh = ev.to_mesh()
    try:
        return [tuple(v.co) for v in mesh.vertices]
    finally:
        ev.to_mesh_clear()
def bits(points):
    return b"".join(struct.pack("<3f", *p) for p in points)
full = positions()
vectors = []
for layer in mod.sculpt_layers:
    strength = layer.strength
    layer.strength = 0.0
    muted = positions()
    layer.strength = strength
    restored = positions()
    require(len(full)==len(muted)==len(restored), "Vertex count changed")
    require(bits(full)==bits(restored), "Non-bitwise restoration")
    delta = [tuple(a-b for a,b in zip(p,q)) for p,q in zip(full,muted)]
    norms = [math.sqrt(sum(x*x for x in d)) for d in delta]
    require(all(math.isfinite(x) for x in norms) and max(norms)>1e-7,
            "Empty or invalid contribution")
    require(delta not in vectors, "Identical contributions")
    vectors.append(delta)
    print("H4_CONTRIBUTION", layer.sculpt_uid, layer.name, max(norms),
          sum(x>1e-7 for x in norms), flush=True)
finished(bpy.ops.object.mode_set(mode="SCULPT"))
fingerprint("H4_FINAL")
finished(bpy.ops.object.mode_set(mode="OBJECT"))
finished(bpy.ops.wm.save_as_mainfile(filepath=out))
require(os.path.isfile(out), "Missing fixture")
print("H4_MULTILAYER_CANDIDATE_COMPLETE", out, flush=True)
