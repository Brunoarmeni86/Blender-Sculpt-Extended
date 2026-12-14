# SPDX-License-Identifier: GPL-2.0-or-later
"""SEP14: disposable real multilayer native Shrinkwrap-baked scale fixtures.
No synthetic Axis/Low terms; existing corrected fixtures are separately pinned.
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
    parser.add_argument("--layers", type=int, choices=(1, 3, 5), default=3)
    parser.add_argument("--grid-width", type=int, choices=(2, 3, 4), default=2)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    require(args.reference_free and not args.corrected_template and args.level <= 7,
            "SEP14 fixtures are reference-free ordinary layers at L2-L7")
    samples = 8 * args.grid_width**2 * ((1 << (args.level-1))+1)**2
    require(samples <= 1048576, "diagnostic sample cap")
    out = args.output.resolve()
    receipt = out.with_suffix(".seed.json")
    require(out.suffix.lower() == ".blend" and not out.exists() and not receipt.exists(),
            "choose a new disposable output")
    bpy.ops.wm.read_factory_settings(use_empty=True)
    verts, faces = [], []
    for offset in (-3.0, 3.0):
        first = len(verts)
        width = args.grid_width
        for y in range(width + 1):
            for x in range(width + 1):
                verts.append((offset + x - width/2, y - width/2, 0.0))
        for y in range(width):
            for x in range(width):
                k = first + (width+1)*y + x
                faces.append((k, k+1, k+width+2, k+width+1))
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
    for index in range(args.layers):
        old_ids = {l.sculpt_uid for l in mod.sculpt_layers}
        for old in mod.sculpt_layers:
            old.visible = False
        target.location.z = 0.35 + index*0.27
        bpy.context.view_layer.update()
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
        new = [l for l in mod.sculpt_layers if l.sculpt_uid not in old_ids]
        require(len(new) == 1 and len(mod.sculpt_layers) == index+1,
                "layer identity changed")
        layer = new[0]
        layer.visible = True
        layer.strength = 1.0
        layer.name = f"SEP14 Layer {index+1}"
        require(layer.residual_stage_count == 0 and layer.sculpt_uid > 0,
                "ordinary noncorrected stable layer required")
    layers = list(mod.sculpt_layers)
    for layer in layers:
        layer.visible = False
    muted = positions(obj)
    effects = []
    for layer in layers:
        layer.visible = True
        full = positions(obj)
        require(len(full) == len(muted), "layer topology mismatch")
        effect = [0.0, 0.0]
        for x, y in zip(full, muted):
            require((x[0] < 0) == (y[0] < 0), "island assignment changed")
            island = int(x[0] > 0)
            effect[island] = max(effect[island], math.dist(x, y))
        require(min(effect) > 1e-4, f"vacuous individual layer: {effect}")
        effects.append(effect)
        layer.visible = False
        require(positions(obj) == muted, "individual mute restore mismatch")
    for index, layer in enumerate(layers):
        layer.strength = (1.0, 0.5, -0.75, 0.25, 0.8)[index]
        layer.visible = index != len(layers)-1 or len(layers) == 1
    full = positions(obj)
    controls = [(l.name, l.sculpt_uid, l.strength, l.visible) for l in layers]
    require(len({c[1] for c in controls}) == args.layers, "layer UID collision")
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
    require(controls == [(l.name, l.sculpt_uid, l.strength, l.visible)
                         for l in mod.sculpt_layers], "controls changed during identity flush")
    done(bpy.ops.wm.save_as_mainfile(filepath=str(out)), "save fixture")
    require(out.is_file(), "fixture missing")
    receipt.write_text(json.dumps({
        "result": "PASS", "object": obj.name, "layers": controls,
        "grid_width": args.grid_width,
        "reference_free": args.reference_free,
        "corrected_template": args.corrected_template,
        "base_faces": len(obj.data.polygons), "level": mod.total_levels,
        "evaluated_vertices": len(full),
        "nominal_quads": len(obj.data.polygons) * 4 ** mod.total_levels,
        "ccg_samples": len(obj.data.loops) * ((1 << (mod.total_levels - 1)) + 1) ** 2,
        "individual_effects": effects, "corner_ids": ids, "face_cycles": sorted(cycles),
        "sha256": hashlib.sha256(out.read_bytes()).hexdigest(),
    }, indent=2), encoding="utf-8")
    print("BSE_SEPARATE_SEED PASS")


if __name__ == "__main__":
    main()
