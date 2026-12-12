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
        coords = [tuple(v.co) for v in me.vertices]
        require(all(math.isfinite(c) for v in coords for c in v),
                "non-finite evaluated geometry")
        return coords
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
    samples = ((1, 0., True), (11, .5, True), (21, 1., True),
               (31, -1., True), (41, 1., False))
    references = {}
    scene = bpy.context.scene
    # Establish the unanimated oracle completely before creating any F-curve.
    # Otherwise a graph update may reapply an earlier key to the reference.
    for frame, weight, visible in samples:
        layer.strength = weight
        layer.visible = visible
        references[frame] = positions(ob)
        require(abs(layer.strength - weight) < 1e-6 and layer.visible == visible,
                f"reference scalar {frame}")
    base = references[1]
    require(distance(base, references[21]) > 1e-4, "vacuous layer payload")
    require(distance(base, references[11]) > 1e-5, "vacuous half strength")
    require(distance(references[11], references[21]) > 1e-5, "half equals full")
    require(distance(base, references[31]) > 1e-5, "vacuous negative strength")
    require(distance(references[31], references[21]) > 1e-5, "negative equals positive")
    require(distance(base, references[41]) < 1e-5, "hidden layer geometry")
    for frame, weight, visible in samples:
        scene.frame_set(frame)
        layer.strength = weight
        layer.visible = visible
        require(layer.keyframe_insert(data_path="strength", frame=frame), "strength key")
        require(layer.keyframe_insert(data_path="visible", frame=frame), "visibility key")

    def check_frames(cases, strength_path, visible_path):
        errors = {}
        for frame, weight, visible, ref_frame in cases:
            scene.frame_set(frame)
            actual = positions(ob)
            ev = ob.evaluated_get(bpy.context.evaluated_depsgraph_get())
            require(abs(ev.path_resolve(strength_path) - weight) < 1e-6,
                    f"evaluated strength {frame}")
            require(ev.path_resolve(visible_path) == visible, f"evaluated visibility {frame}")
            errors[frame] = distance(references[ref_frame], actual)
            require(errors[frame] < 2e-5, f"frame {frame}: {errors[frame]}")
        return errors

    keys = [(frame, weight, visible, frame) for frame, weight, visible in samples]
    strength_path = layer.path_from_id("strength")
    visible_path = layer.path_from_id("visible")
    original = check_frames(keys, strength_path, visible_path)
    layer.name = "Renamed Animated Detail"
    strength_path = layer.path_from_id("strength")
    visible_path = layer.path_from_id("visible")
    before = check_frames(list(reversed(keys)), strength_path, visible_path)
    filepath = output / f"animation_l{level}.blend"
    done(bpy.ops.wm.save_as_mainfile(filepath=str(filepath)), "save")
    done(bpy.ops.wm.open_mainfile(filepath=str(filepath)), "reopen")
    ob = bpy.data.objects["AnimationSource"]
    scene = bpy.context.scene
    after = check_frames(keys, strength_path, visible_path)

    # Independent driver case, using a disposable copy of the keyframed scene.
    # Keep the original keyframe .blend intact for diagnosis.
    ob.animation_data_clear()
    m = ob.modifiers['Multires "Animation"']
    layer = m.sculpt_layers[0]
    layer.visible = True
    layer.strength = 0.0
    strength_curve = ob.driver_add(strength_path)
    strength_curve.driver.type = "SCRIPTED"
    strength_curve.driver.expression = "min(1.0, frame / 20.0)"
    visible_curve = ob.driver_add(visible_path)
    visible_curve.driver.type = "SCRIPTED"
    visible_curve.driver.expression = "frame < 30"
    drivers = [(0, 0., True, 1), (10, .5, True, 11),
               (20, 1., True, 21), (-20, -1., True, 31),
               (40, 1., False, 41)]
    driver_before = check_frames(drivers, strength_path, visible_path)
    driver_file = output / f"animation_drivers_l{level}.blend"
    done(bpy.ops.wm.save_as_mainfile(filepath=str(driver_file)), "save drivers")
    done(bpy.ops.wm.open_mainfile(filepath=str(driver_file)), "reopen drivers")
    ob = bpy.data.objects["AnimationSource"]
    scene = bpy.context.scene
    driver_after = check_frames(list(reversed(drivers)), strength_path, visible_path)
    return dict(level=level, original=original, before=before, after=after,
                driver_before=driver_before, driver_after=driver_after,
                nonzero=distance(base, references[21]))

def main():
    directory = os.environ.get("BSE_ANIMATION_OUT")
    output = Path(directory) if directory else Path(tempfile.mkdtemp(prefix="bse-animation-"))
    output.mkdir(parents=True, exist_ok=True)
    report = {"result": "INCOMPLETE", "cases": []}
    try:
        for level in (0, 2):
            report["cases"].append(run_case(level, output))
        report["result"] = "PASS"
    except Exception as exc:
        report["result"] = "FAIL"
        report["error"] = f"{type(exc).__name__}: {exc}"
        raise
    finally:
        (output / "animation_probe.json").write_text(json.dumps(report, indent=2), encoding="utf-8")

if __name__ == "__main__":
    main()
