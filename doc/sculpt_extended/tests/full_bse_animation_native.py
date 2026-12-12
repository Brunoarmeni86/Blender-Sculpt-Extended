"""Native FULL BSE animation probe; run with Blender --background --factory-startup
--python-exit-code 1 --python this_file.py. Disposable scene, no artist file.
Requires integrated L0/HR Shrinkwrap bake. Results are not a CI-only certificate.
"""
import bpy
import json
import math
import os
from pathlib import Path
import tempfile

def require(condition, message):
    if not condition:
        raise RuntimeError(message)

def done(result, label):
    require(result == {"FINISHED"}, f"{label}: {result}")

def positions(ob):
    bpy.context.view_layer.update()
    ev = ob.evaluated_get(bpy.context.evaluated_depsgraph_get())
    me = ev.to_mesh()
    try:
        return [tuple(v.co) for v in me.vertices]
    finally:
        ev.to_mesh_clear()

def distance(a, b):
    require(len(a) == len(b) and len(a) > 0, "evaluated topology mismatch")
    return max(math.dist(x, y) for x, y in zip(a, b))

def run_case(level, output):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.context.preferences.edit.use_global_undo = True
    done(bpy.ops.mesh.primitive_plane_add(size=8, location=(0, 0, 1)), "target")
    target = bpy.context.object
    target.name = "AnimationTarget"
    done(bpy.ops.mesh.primitive_grid_add(x_subdivisions=5, y_subdivisions=5, size=2), "source")
    ob = bpy.context.object
    ob.name = "AnimationSource"
    m = ob.modifiers.new('Multires "Animation"', "MULTIRES")
    for _ in range(level):
        done(bpy.ops.object.multires_subdivide(modifier=m.name), "subdivide")
    m.levels = level
    m.sculpt_levels = level
    done(bpy.ops.object.mode_set(mode="SCULPT"), "sculpt")
    done(bpy.ops.sculpt.multires_layer_add(), "add")
    m.sculpt_shrinkwrap_target = target
    m.sculpt_shrinkwrap_wrap_method = "NEAREST_SURFACEPOINT"
    m.sculpt_shrinkwrap_strength = 1.0
    m.use_sculpt_shrinkwrap = True
    done(bpy.ops.sculpt.multires_shrinkwrap_bake(respect_mask=True), "seed real layer")
    done(bpy.ops.object.mode_set(mode="OBJECT"), "object")
    require(not m.use_sculpt_shrinkwrap, "live projection still active")
    layer = m.sculpt_layers[0]
    layer.name = 'Animated "Detail"'
    layer.visible = True
    base = None
    references = {}
    for frame, weight, visible in ((1, 0., True), (11, .5, True), (21, 1., True),
                                   (31, -1., True), (41, 1., False)):
        layer.strength = weight
        layer.visible = visible
        references[frame] = positions(ob)
        require(layer.keyframe_insert(data_path="strength", frame=frame), "strength key")
        require(layer.keyframe_insert(data_path="visible", frame=frame), "visibility key")
    base = references[1]
    require(distance(base, references[21]) > 1e-4, "vacuous layer payload")
    require(distance(base, references[41]) < 1e-5, "hidden layer geometry")
    layer.name = "Renamed Animated Detail"
    path = layer.path_from_id("strength")
    require(ob.path_resolve(path) is not None, "rename path")
    scene = bpy.context.scene
    def check_frames():
        errors = {}
        for frame, ref in references.items():
            scene.frame_set(frame)
            errors[frame] = distance(ref, positions(ob))
            require(errors[frame] < 2e-5, f"frame {frame}: {errors[frame]}")
        return errors
    before = check_frames()
    filepath = output / f"animation_l{level}.blend"
    done(bpy.ops.wm.save_as_mainfile(filepath=str(filepath)), "save")
    done(bpy.ops.wm.open_mainfile(filepath=str(filepath)), "reopen")
    ob = bpy.data.objects["AnimationSource"]
    scene = bpy.context.scene
    after = check_frames()
    return dict(level=level, before=before, after=after, nonzero=distance(base, references[21]))

def main():
    directory = os.environ.get("BSE_ANIMATION_OUT")
    output = Path(directory) if directory else Path(tempfile.mkdtemp(prefix="bse-animation-"))
    output.mkdir(parents=True, exist_ok=True)
    report = {"result": "INCOMPLETE", "cases": []}
    try:
        for level in (0, 2):
            report["cases"].append(run_case(level, output))
        report["result"] = "PASS"
    finally:
        (output / "animation_probe.json").write_text(json.dumps(report, indent=2), encoding="utf-8")

if __name__ == "__main__":
    main()
