# SPDX-License-Identifier: GPL-2.0-or-later
"""Read pinned E5F1 saved scenes in a fresh process and verify actual Object Mesh outputs."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import sys
import bpy


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def eval_mesh(obj, vertices, faces, records):
    mod = obj.modifiers[0]
    require(obj.mode == "OBJECT" and len(obj.modifiers) == 1 and
            mod.name == "BSE_SEPARATE_CORRECTED_FIXTURE" and mod.total_levels == 3 and
            len(mod.sculpt_layers) == 1 and mod.sculpt_layers[0].residual_stage_count == records,
            "corrected owner metadata")
    obj.update_tag(refresh={"DATA"})
    bpy.context.view_layer.update()
    ev = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    mesh = ev.to_mesh()
    try:
        require(len(mesh.vertices) == vertices and len(mesh.polygons) == faces,
                "actual corrected Object evaluator refused")
        values = []
        for v in mesh.vertices:
            require(all(math.isfinite(x) for x in v.co), "nonfinite coordinate")
            values.append(struct.pack("<3f", *v.co))
        # Compare oriented face cycles independent of vertex numbering or
        # cyclic start, retaining winding and multiplicity.
        cycles = []
        for face in mesh.polygons:
            require(len(face.vertices) == 4, "nonquad evaluated face")
            cycle = tuple(values[i] for i in face.vertices)
            cycles.append(min(cycle[i:] + cycle[:i] for i in range(4)))
        return values, sorted(cycles)
    finally:
        ev.to_mesh_clear()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--child", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--source-sha", required=True)
    p.add_argument("--child-sha", required=True)
    p.add_argument("--geometry-sha", required=True)
    args = p.parse_args(sys.argv[sys.argv.index("--") + 1:])
    fixture = Path(bpy.data.filepath)
    receipt = dict(result="FAIL", source_sha256=args.source_sha, child_sha256=args.child_sha)
    try:
        require(digest(fixture) == args.source_sha and digest(args.child) == args.child_sha,
                "pinned inputs")
        require(len(bpy.context.scene.objects) == 1, "source object count")
        obj = bpy.data.objects["SeparateSource"]
        source = eval_mesh(obj, 578, 512, 2)
        require(source == eval_mesh(obj, 578, 512, 2), "source reevaluation")
        require(hashlib.sha256(b"".join(source[0])).hexdigest() == args.geometry_sha,
                "pinned source Object evaluation digest")
        del obj
        require(bpy.ops.wm.open_mainfile(filepath=str(args.child), load_ui=False) ==
                {"FINISHED"}, "reopen saved children")
        require(len(bpy.context.scene.objects) == 2 and len(bpy.data.meshes) == 2,
                "child scene layout")
        child_vertices, child_faces, ids = [], [], []
        for ob in sorted(bpy.context.scene.objects, key=lambda x:x.name):
            attr = ob.data.attributes.get(".sculpt_layer_corner_id_v2")
            require(attr is not None and attr.domain == "CORNER" and len(attr.data) == 16,
                    "stable child corner identities")
            ids.extend(row.value for row in attr.data)
            first = eval_mesh(ob, 289, 256, 1)
            require(first == eval_mesh(ob, 289, 256, 1), "child reevaluation")
            child_vertices.extend(first[0])
            child_faces.extend(first[1])
        require(sorted(ids) == list(range(1,33)), "corner partition")
        require(sorted(child_vertices) == sorted(source[0]), "source/children position bits")
        require(sorted(child_faces) == source[1], "source/children oriented face cycles")
        require(digest(fixture) == args.source_sha and digest(args.child) == args.child_sha,
                "pinned inputs changed")
        receipt.update(result="PASS", vertices=578, faces=512, children=2,
                       source_geometry_sha256=args.geometry_sha,
                       repeated_exact=True, positions_exact=True, oriented_faces_exact=True)
    except Exception as exc:
        receipt["error"] = str(exc)
        raise
    finally:
        args.output.write_text(json.dumps(receipt, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
