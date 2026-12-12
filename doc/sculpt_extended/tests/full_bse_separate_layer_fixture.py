"""Native Separate regression on a real, saved layered Multires fixture.

Run:
 blender --background INPUT.blend --python-exit-code 1 --python this.py -- \
   --object Object --faces 0,1 --layer-index 0 --output NEW.blend
The input is never saved over. Fixture: one mesh, one Multires modifier,
one or more nonempty layers, a chosen visible layer affecting BOTH subsets;
no animated controls or compensated residuals in this first test.
Surface comparison is nearest evaluated vertex, not a proof of grid identity.
"""
import argparse
import array
import hashlib
import json
import math
from pathlib import Path
import sys

import bpy
import bmesh
from mathutils.kdtree import KDTree


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def modifier(obj):
    mods = list(obj.modifiers)
    require(len(mods) == 1 and mods[0].type == "MULTIRES", "one Multires modifier required")
    return mods[0]


def layers(obj):
    return [(l.name, l.sculpt_uid, l.strength, l.visible, l.group_id, l.group_hidden)
            for l in modifier(obj).sculpt_layers]


def coords(obj):
    bpy.context.view_layer.update()
    ev = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    mesh = ev.to_mesh()
    try:
        values = array.array("f", [0]) * (3 * len(mesh.vertices))
        mesh.vertices.foreach_get("co", values)
        require(all(math.isfinite(x) for x in values), "nonfinite surface")
        return values
    finally:
        ev.to_mesh_clear()


def digest(values):
    return hashlib.sha256(memoryview(values).cast("B")).hexdigest()


def set_visibility(obj, index, state):
    layer = modifier(obj).sculpt_layers[index]
    layer.visible = state
    require(layer.visible == state, "visibility setter refused")
    bpy.context.view_layer.update()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--object", required=True)
    parser.add_argument("--faces", default="")
    parser.add_argument("--type", choices=("SELECTED", "MATERIAL", "LOOSE"), default="SELECTED")
    parser.add_argument("--layer-index", type=int, default=0)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--tolerance", type=float, default=1e-4)
    args = parser.parse_args(sys.argv[sys.argv.index("--")+1:])
    require(bpy.data.filepath, "saved source fixture required")
    output = args.output.resolve()
    require(output != Path(bpy.data.filepath).resolve() and not output.exists(),
            "choose a new output file, never overwrite fixture")
    require(math.isfinite(args.tolerance) and args.tolerance > 0, "positive tolerance required")
    obj = bpy.data.objects[args.object]
    require(obj.type == "MESH" and obj.mode == "OBJECT", "Object Mode mesh fixture")
    m = modifier(obj)
    require(m.total_levels > 0 and 0 <= args.layer_index < len(m.sculpt_layers), "HR layer required")
    require(not obj.animation_data and not obj.data.shape_keys, "first fixture excludes animation and keys")
    require(all(l.residual_stage_count == 0 for l in m.sculpt_layers), "corrected stacks need separate qualification")
    require(m.sculpt_layers[args.layer_index].visible and m.sculpt_layers[args.layer_index].strength != 0,
            "visible nonzero layer required")
    m.levels = m.total_levels
    m.sculpt_layer_recording = False
    metadata = layers(obj)
    before = coords(obj)
    require(len(before) > 0, "empty reference surface")
    tree = KDTree(len(before)//3)
    for i in range(len(before)//3):
        tree.insert(before[i*3:i*3+3], i)
    tree.balance()

    original_faces = len(obj.data.polygons)
    old_objects = set(bpy.data.objects.keys())
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    require(bpy.ops.object.mode_set(mode="EDIT") == {"FINISHED"}, "enter Edit")
    if args.type == "SELECTED":
        chosen = {int(i) for i in args.faces.split(",") if i}
        require(chosen and len(chosen) < original_faces and min(chosen)>=0 and max(chosen)<original_faces,
                "proper face subset required")
        bpy.ops.mesh.select_mode(type="FACE")
        bpy.ops.mesh.select_all(action="DESELECT")
        bm = bmesh.from_edit_mesh(obj.data)
        bm.faces.ensure_lookup_table()
        for i in chosen:
            bm.faces[i].select_set(True)
        bm.select_flush_mode()
        bmesh.update_edit_mesh(obj.data)
    require(bpy.ops.mesh.separate(type=args.type) == {"FINISHED"}, "Separate failed")
    require(bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}, "leave Edit")
    names = [obj.name] + sorted(set(bpy.data.objects.keys()) - old_objects)
    require(len(names) == 2, "fixture must produce exactly two outputs")
    outputs = [bpy.data.objects[name] for name in names]
    require(outputs[0].data != outputs[1].data, "shared mesh ownership")
    require(sum(len(o.data.polygons) for o in outputs) == original_faces, "face inventory changed")
    result = []
    for o in outputs:
        require(layers(o) == metadata, "layer metadata changed")
        require(modifier(o).total_levels == m.total_levels, "level mismatch")
        modifier(o).levels = m.total_levels
        surface = coords(o)
        require(len(surface) > 0, "empty output surface")
        max_error = max(tree.find(surface[i:i+3])[2] for i in range(0,len(surface),3))
        require(max_error <= args.tolerance, f"separated surface drift {o.name}: {max_error}")
        result.append(dict(name=o.name, hr_hash=digest(surface), max_source_vertex_distance=max_error))

    # Toggle the chosen layer independently on both outputs. Verify nonvacuous
    # deformation and that the sibling remains bitwise unchanged.
    for i,o in enumerate(outputs):
        other = outputs[1-i]
        before_toggle = coords(o)
        sibling = digest(coords(other))
        set_visibility(o,args.layer_index,False)
        hidden = coords(o)
        require(digest(hidden) != digest(before_toggle), "chosen layer has no effect in subset")
        require(digest(coords(other)) == sibling, "layer visibility changed sibling")
        set_visibility(o,args.layer_index,True)
        require(digest(coords(o)) == digest(before_toggle), "restoring visibility changed surface")
        require(layers(o) == metadata, "metadata not restored")
    for item,o in zip(result,outputs):
        modifier(o).levels = 0
        item["l0_hash"] = digest(coords(o))
        modifier(o).levels = m.total_levels
        require(digest(coords(o)) == item["hr_hash"], "level switch changed HR")
    bpy.ops.wm.save_as_mainfile(filepath=str(output))
    bpy.ops.wm.open_mainfile(filepath=str(output))
    for item in result:
        o = bpy.data.objects[item["name"]]
        require(layers(o) == metadata, "reopen metadata changed")
        require(digest(coords(o)) == item["hr_hash"], "reopen changed HR")
        modifier(o).levels = 0
        require(digest(coords(o)) == item["l0_hash"], "reopen changed L0")
    output.with_suffix(".separate.json").write_text(json.dumps(result,indent=2),encoding="utf-8")
    print("PASS: native fixture subset geometry, independent layer effect and reopen")


if __name__ == "__main__":
    main()
