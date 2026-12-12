"""Native Separate regression on a real, saved layered Multires fixture.

Run:
 blender --background INPUT.blend --python-exit-code 1 --python this.py -- \
   --object Object --faces 0,1 --layer-index 0 --output NEW.blend
The input is never saved over. Fixture: one mesh, one Multires modifier,
one or more nonempty layers, a chosen visible layer affecting BOTH subsets;
no animated controls or compensated residuals in this first test.
General surface comparison is nearest evaluated vertex. With --disconnected,
require a bijective vertex match across both outputs for full, muted, negative
and fractional strength states; also verify the exact stable corner partition.
This bounded surface test is still not a raw CCG grid identity certificate.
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


def corner_ids(obj):
    attr = obj.data.attributes.get(".sculpt_layer_corner_id_v2")
    require(attr is not None and attr.domain == "CORNER" and attr.data_type == "INT",
            "persistent corner identity attribute missing")
    ids = [row.value for row in attr.data]
    require(len(ids) == len(obj.data.loops) and all(i > 0 for i in ids)
            and len(set(ids)) == len(ids), "invalid or duplicate corner identity")
    return set(ids)


def face_identity(obj):
    """Stable oriented cycles, independent of face ordering and cyclic start."""
    corner_ids(obj)
    ids = obj.data.attributes[".sculpt_layer_corner_id_v2"].data
    result = set()
    for poly in obj.data.polygons:
        cycle = tuple(ids[i].value for i in poly.loop_indices)
        require(len(cycle) >= 3, "degenerate source polygon")
        start = cycle.index(min(cycle))
        result.add(cycle[start:] + cycle[:start])
    require(len(result) == len(obj.data.polygons), "duplicate face identity")
    return result


def make_tree(values):
    require(len(values) > 0 and len(values) % 3 == 0, "invalid reference surface")
    tree = KDTree(len(values)//3)
    for i in range(len(values)//3):
        tree.insert(values[i*3:i*3+3], i)
    tree.balance()
    return tree


def verify_bijective_surface(reference, surfaces, tolerance):
    # A missing vertex cannot be hidden behind duplicated nearest matches.
    # This intentionally refuses ambiguous/coincident vertex matches; use
    # nondegenerate disconnected fixtures for the strict lane.
    tree = make_tree(reference)
    require(sum(len(v) for v in surfaces) == len(reference),
            "evaluated vertex inventory mismatch")
    seen = set()
    error = 0.0
    for surface in surfaces:
        require(surface and len(surface) % 3 == 0, "invalid child surface")
        for i in range(0, len(surface), 3):
            _, index, distance = tree.find(surface[i:i+3])
            require(index not in seen and math.isfinite(distance) and distance <= tolerance,
                    "non-bijective or out-of-tolerance vertex correspondence")
            seen.add(index)
            error = max(error, distance)
    require(len(seen) == len(reference)//3, "missing source vertices")
    return error


def set_strength(obj, index, value):
    layer = modifier(obj).sculpt_layers[index]
    layer.strength = value
    require(layer.strength == value, "strength setter refused")
    bpy.context.view_layer.update()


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
    parser.add_argument("--disconnected", action="store_true")
    parser.add_argument("--object-mode", action="store_true")
    args = parser.parse_args(sys.argv[sys.argv.index("--")+1:])
    require(bpy.data.filepath, "saved source fixture required")
    output = args.output.resolve()
    require(output != Path(bpy.data.filepath).resolve() and not output.exists(),
            "choose a new output file, never overwrite fixture")
    require(math.isfinite(args.tolerance) and args.tolerance > 0, "positive tolerance required")
    require(not args.object_mode or args.type != "SELECTED", "Object Mode selection unsupported")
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
    top_level = m.total_levels
    original_strength = m.sculpt_layers[args.layer_index].strength
    before = coords(obj)
    tree = make_tree(before)
    states = {}
    if args.disconnected:
        source_faces = face_identity(obj)
        m.levels = 0
        reference_l0 = coords(obj)
        m.levels = top_level
        require(digest(coords(obj)) == digest(before), "source level restore failed")
        # Retain independent source oracles before any topology mutation.
        for label, strength, visible in (("muted", original_strength, False),
                                         ("negative", -1.0, True),
                                         ("fractional", 0.5, True),
                                         ("zero", 0.0, True)):
            set_strength(obj, args.layer_index, strength)
            set_visibility(obj, args.layer_index, visible)
            states[label] = (strength, visible, coords(obj))
        set_strength(obj, args.layer_index, original_strength)
        set_visibility(obj, args.layer_index, True)
        require(digest(coords(obj)) == digest(before), "source state restore failed")
        require(digest(states["muted"][2]) != digest(before), "vacuous source layer")
        require(digest(states["negative"][2]) != digest(states["muted"][2]),
                "vacuous negative strength")
        require(digest(states["fractional"][2]) != digest(states["muted"][2]) and
                digest(states["fractional"][2]) != digest(before),
                "vacuous fractional strength")
        require(digest(states["zero"][2]) == digest(states["muted"][2]),
                "zero strength differs from muted state")
        original_ids = corner_ids(obj)

    original_faces = len(obj.data.polygons)
    old_objects = set(bpy.data.objects.keys())
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    if not args.object_mode:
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
    if not args.object_mode:
        require(bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}, "leave Edit")
    names = [obj.name] + sorted(set(bpy.data.objects.keys()) - old_objects)
    require(len(names) == 2, "fixture must produce exactly two outputs")
    outputs = [bpy.data.objects[name] for name in names]
    require(outputs[0].data != outputs[1].data, "shared mesh ownership")
    require(sum(len(o.data.polygons) for o in outputs) == original_faces, "face inventory changed")
    # Inspect original metadata BEFORE changing any controls. Otherwise a
    # bad separation could be hidden by the test's own strength restoration.
    for o in outputs:
        require(layers(o) == metadata, "layer metadata changed on separation")
        require(modifier(o).total_levels == top_level and modifier(o).levels == top_level,
                "level metadata changed on separation")
    strict = {}
    if args.disconnected:
        a, b = [corner_ids(o) for o in outputs]
        require(not a.intersection(b) and a.union(b) == original_ids,
                "corner identities do not form an exact partition")
        af, bf = [face_identity(o) for o in outputs]
        require(not af.intersection(bf) and af.union(bf) == source_faces,
                "oriented face identity partition changed")
        strict["corner_partition"] = True
        strict["oriented_face_partition"] = True
        for o in outputs:
            modifier(o).levels = 0
        strict["l0"] = verify_bijective_surface(reference_l0, [coords(o) for o in outputs],
                                                args.tolerance)
        for o in outputs:
            modifier(o).levels = top_level
        strict["full"] = verify_bijective_surface(before, [coords(o) for o in outputs],
                                                  args.tolerance)
        for label, (strength, visible, reference) in states.items():
            for o in outputs:
                set_strength(o, args.layer_index, strength)
                set_visibility(o, args.layer_index, visible)
            strict[label] = verify_bijective_surface(reference, [coords(o) for o in outputs],
                                                       args.tolerance)
        for o in outputs:
            set_strength(o, args.layer_index, original_strength)
            set_visibility(o, args.layer_index, True)
        verify_bijective_surface(before, [coords(o) for o in outputs], args.tolerance)
    result = []
    for o in outputs:
        require(layers(o) == metadata, "layer metadata changed")
        require(modifier(o).total_levels == top_level, "level mismatch")
        modifier(o).levels = top_level
        surface = coords(o)
        require(len(surface) > 0, "empty output surface")
        max_error = max(tree.find(surface[i:i+3])[2] for i in range(0,len(surface),3))
        require(max_error <= args.tolerance, f"separated surface drift {o.name}: {max_error}")
        result.append(dict(name=o.name, hr_hash=digest(surface), max_source_vertex_distance=max_error,
                           strict_disconnected=dict(strict), corner_ids=sorted(corner_ids(o)) if args.disconnected else [],
                           face_cycles=sorted(face_identity(o)) if args.disconnected else []))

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
        modifier(o).levels = top_level
        require(digest(coords(o)) == item["hr_hash"], "level switch changed HR")
    require(bpy.ops.wm.save_as_mainfile(filepath=str(output)) == {"FINISHED"}, "save failed")
    require(bpy.ops.wm.open_mainfile(filepath=str(output)) == {"FINISHED"}, "reopen failed")
    for item in result:
        o = bpy.data.objects[item["name"]]
        require(layers(o) == metadata, "reopen metadata changed")
        if args.disconnected:
            require(sorted(corner_ids(o)) == item["corner_ids"], "reopen corner identity changed")
            require(sorted(face_identity(o)) == [tuple(f) for f in item["face_cycles"]],
                    "reopen oriented face identities changed")
        require(digest(coords(o)) == item["hr_hash"], "reopen changed HR")
        modifier(o).levels = 0
        require(digest(coords(o)) == item["l0_hash"], "reopen changed L0")
    output.with_suffix(".separate.json").write_text(json.dumps(result,indent=2),encoding="utf-8")
    print("PASS: native fixture subset geometry, independent layer effect and reopen")


if __name__ == "__main__":
    main()
