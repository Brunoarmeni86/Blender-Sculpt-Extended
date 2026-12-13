"""Create a disposable, noncorrected HR fixture for all three Separate modes.

Run in background with --factory-startup, --python-exit-code 1, and
--python this.py -- --output NEW.blend. Two disconnected, congruent quad
islands, distinct material slots, real sculpt-layer displacement from
the native Shrinkwrap bake. No fabricated residual records.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import sys
import bpy


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def done(result, label):
    require(result == {"FINISHED"}, f"{label}: {result}")


def positions(obj):
    bpy.context.view_layer.update()
    ev = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    mesh = ev.to_mesh()
    try:
        coords = [tuple(v.co) for v in mesh.vertices]
        require(coords and all(math.isfinite(x) for co in coords for x in co),
                "nonfinite or empty evaluated mesh")
        return coords
    finally:
        ev.to_mesh_clear()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--level", type=int, choices=range(2, 9), default=2,
                        help="native Multires level; bounded by Separate diagnostic scope")
    parser.add_argument("--reference-free", action="store_true",
                        help="omit material slots for isolated ownership campaign")
    parser.add_argument("--corrected-template", action="store_true",
                        help="name a reference-free L3 fixture for the isolated native correction seed")
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    require(not args.corrected_template or (args.reference_free and args.level == 3),
            "corrected template requires --reference-free --level 3")
    out = args.output.resolve()
    receipt = out.with_suffix(".seed.json")
    require(out.suffix.lower() == ".blend" and not out.exists() and not receipt.exists(),
            "choose a new disposable output")
    bpy.ops.wm.read_factory_settings(use_empty=True)
    verts, faces = [], []
    for offset in (-3.0, 3.0):
        first = len(verts)
        for y in range(3):
            for x in range(3):
                verts.append((offset + x - 1.0, y - 1.0, 0.0))
        for y in range(2):
            for x in range(2):
                k = first + 3*y + x
                faces.append((k, k+1, k+4, k+3))
    mesh = bpy.data.meshes.new("SeparateCage")
    mesh.from_pydata(verts, [], faces)
    mesh.update()
    obj = bpy.data.objects.new("SeparateSource", mesh)
    bpy.context.collection.objects.link(obj)
    if not args.reference_free:
        for i in range(2):
            mesh.materials.append(bpy.data.materials.new(f"Island_{i}"))
        for face in mesh.polygons:
            face.material_index = face.index // 4
    done(bpy.ops.mesh.primitive_plane_add(size=24, location=(0, 0, 0.75)), "target")
    target = bpy.context.object
    target.name = "SeparateTarget"
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    mod = obj.modifiers.new("SeparateMultires", "MULTIRES")
    for _ in range(args.level):
        done(bpy.ops.object.multires_subdivide(modifier=mod.name), "subdivide")
    require(mod.total_levels == args.level, "requested Multires level not reached")
    mod.levels = mod.sculpt_levels = mod.total_levels
    done(bpy.ops.object.mode_set(mode="SCULPT"), "enter Sculpt")
    done(bpy.ops.sculpt.multires_layer_add(), "add layer")
    mod.sculpt_shrinkwrap_target = target
    mod.sculpt_shrinkwrap_wrap_method = "NEAREST_SURFACEPOINT"
    mod.sculpt_shrinkwrap_strength = 1.0
    mod.use_sculpt_shrinkwrap = True
    done(bpy.ops.sculpt.multires_shrinkwrap_bake(respect_mask=True), "seed layer")
    done(bpy.ops.object.mode_set(mode="OBJECT"), "leave Sculpt")
    require(not mod.use_sculpt_shrinkwrap, "projection still active")
    mod.sculpt_shrinkwrap_target = None
    mod.sculpt_layer_recording = False
    layer = mod.sculpt_layers[0]
    layer.visible = True
    layer.strength = 1.0
    layer.name = "Separate Detail"
    require(layer.residual_stage_count == 0 and layer.sculpt_uid > 0,
            "seed must be noncorrected with stable UID")
    full = positions(obj)
    layer.visible = False
    muted = positions(obj)
    require(len(full) == len(muted), "layer topology mismatch")
    effect = [0.0, 0.0]
    for a, b in zip(full, muted):
        require((a[0] < 0) == (b[0] < 0), "island assignment changed")
        i = int(a[0] > 0)
        effect[i] = max(effect[i], math.dist(a, b))
    require(min(effect) > 1e-4, f"vacuous seed: {effect}")
    layer.visible = True
    require(positions(obj) == full, "seed visibility restore mismatch")
    bpy.data.objects.remove(target, do_unlink=True)
    # Enter Edit once so the native identity initialization path executes.
    # Require the flush to preserve the seeded geometry, not just exit cleanly.
    done(bpy.ops.object.mode_set(mode="EDIT"), "seed stable identities")
    done(bpy.ops.object.mode_set(mode="OBJECT"), "flush stable identities")
    require(positions(obj) == full, "identity initialization changed seed geometry")
    attr = obj.data.attributes.get(".sculpt_layer_corner_id_v2")
    require(attr is not None and attr.domain == "CORNER" and attr.data_type == "INT",
            "seed stable corner IDs missing")
    ids = sorted(row.value for row in attr.data)
    require(len(ids) == len(obj.data.loops) and ids and ids[0] > 0 and
            len(set(ids)) == len(ids), "invalid seed corner IDs")
    cycles = []
    for poly in obj.data.polygons:
        cycle = tuple(attr.data[i].value for i in poly.loop_indices)
        start = cycle.index(min(cycle))
        cycles.append(cycle[start:] + cycle[:start])
    require(len(set(cycles)) == len(obj.data.polygons), "duplicate seed face cycle")
    if args.corrected_template:
        mod.name = "BSE_SEPARATE_CORRECTED_FIXTURE"
        layer.name = "BSE_SEPARATE_CORRECTED_LAYER"
    done(bpy.ops.wm.save_as_mainfile(filepath=str(out)), "save fixture")
    require(out.is_file(), "fixture missing")
    receipt.write_text(json.dumps({
        "result": "PASS", "object": obj.name, "faces": [0,1,2,3],
        "reference_free": args.reference_free,
        "corrected_template": args.corrected_template,
        "base_faces": len(obj.data.polygons), "level": mod.total_levels,
        "evaluated_vertices": len(full),
        "nominal_quads": len(obj.data.polygons) * 4 ** mod.total_levels,
        "ccg_samples": len(obj.data.loops) * ((1 << (mod.total_levels - 1)) + 1) ** 2,
        "max_effect_per_island": effect, "corner_ids": ids, "face_cycles": sorted(cycles),
        "sha256": hashlib.sha256(out.read_bytes()).hexdigest(),
    }, indent=2), encoding="utf-8")
    print("BSE_SEPARATE_SEED PASS")


if __name__ == "__main__":
    main()
