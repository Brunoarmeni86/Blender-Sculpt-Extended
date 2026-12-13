"""Native SEP10B regression, one disposable process per case.

Set BLENDER_MULTIRES_EDIT_IDENTITY_FLUSH_V01=1 before launching Blender.
Input: saved internal single-user HR corrected fixture with one Multires,
no L0 deltas, custom normals, shape keys or live displacement/shrinkwrap.
Run with --object NAME --case exit|save|changed_position|changed_crease
--receipt NEW.json. For save also provide --saved NEW.blend.

A receipt alone is not a PASS: capture stdout+stderr and require its
required_log and absence of forbidden_log in the case interval.
Changed-frame cases exercise only refusal of the identity shortcut;
the legacy void flush may still publish cage edits. Never save those cases.
"""
import argparse
from array import array
import hashlib
import json
import os
from pathlib import Path
import sys

import bmesh
import bpy


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


IDENTITIES = (".sculpt_layer_vertex_id", ".sculpt_layer_corner_id_v2",
              ".sculpt_layer_corner_prev_v2", ".sculpt_layer_corner_next_v2",
              ".sculpt_layer_face_size_v2")


def geometry_digest(mesh, identities=False):
    h = hashlib.sha256()
    for seq, prop, kind, width in ((mesh.vertices, "co", "f", 3),
                                   (mesh.edges, "vertices", "i", 2),
                                   (mesh.loops, "vertex_index", "i", 1),
                                   (mesh.loops, "edge_index", "i", 1),
                                   (mesh.polygons, "loop_start", "i", 1),
                                   (mesh.polygons, "loop_total", "i", 1)):
        buf = array(kind, [0]) * (len(seq) * width)
        seq.foreach_get(prop, buf)
        h.update(str((prop, len(seq), width)).encode())
        h.update(buf.tobytes())
    if identities:
        for name in IDENTITIES:
            attr = mesh.attributes.get(name)
            require(attr is not None and attr.data_type == "INT", "missing typed identity " + name)
            buf = array("i", [0]) * len(attr.data)
            attr.data.foreach_get("value", buf)
            h.update(str((name, attr.domain, len(buf))).encode())
            h.update(buf.tobytes())
    return h.hexdigest()


def layers_snapshot(obj):
    mmd = obj.modifiers[0]
    return tuple((l.name, l.sculpt_uid, l.strength, l.visible, l.residual_stage_count)
                 for l in mmd.sculpt_layers)


def snapshot(obj):
    require(obj.mode == "OBJECT", "object-mode snapshot required")
    evaluated = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    evaluated_mesh = evaluated.to_mesh()
    try:
        return dict(cage=geometry_digest(obj.data, identities=True),
                    surface=geometry_digest(evaluated_mesh),
                    surface_vertices=len(evaluated_mesh.vertices),
                    layers=layers_snapshot(obj),
                    mesh_users=obj.data.users,
                    collections=tuple(sorted(c.name for c in obj.users_collection)))
    finally:
        evaluated.to_mesh_clear()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--object", required=True)
    parser.add_argument("--case", required=True,
                        choices=("exit", "save", "changed_position", "changed_crease"))
    parser.add_argument("--receipt", required=True, type=Path)
    parser.add_argument("--saved", type=Path)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    require(os.environ.get("BLENDER_MULTIRES_EDIT_IDENTITY_FLUSH_V01") == "1",
            "identity flush flag required")
    require(bpy.data.filepath and not args.receipt.exists(), "saved input and new receipt required")
    source = Path(bpy.data.filepath).resolve()
    require(args.receipt.resolve() != source, "receipt must not overwrite input")
    if args.case == "save":
        require(args.saved is not None and not args.saved.exists() and
                args.saved.resolve() not in (source, args.receipt.resolve()),
                "new distinct save target required")
    else:
        require(args.saved is None, "only the positive save case may write a blend")
    obj = bpy.data.objects[args.object]
    require(obj.type == "MESH" and obj.mode == "OBJECT" and len(obj.modifiers) == 1
            and obj.modifiers[0].type == "MULTIRES", "one object-mode Multires mesh required")
    require(obj.data.users == 1 and obj.data.shape_keys is None, "independent cage required")
    require(len(obj.modifiers[0].sculpt_layers) > 0, "corrected layer fixture required")
    before = snapshot(obj)
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    print("SEP10B_NATIVE_CASE_BEGIN", args.case, flush=True)
    require(bpy.ops.object.mode_set(mode="EDIT") == {"FINISHED"}, "enter Edit")
    bm = bmesh.from_edit_mesh(obj.data)
    if args.case == "changed_position":
        next(iter(bm.verts)).co.x += 0.125
        bmesh.update_edit_mesh(obj.data)
    elif args.case == "changed_crease":
        crease = bm.edges.layers.float.get("crease_edge")
        if crease is None:
            crease = bm.edges.layers.float.new("crease_edge")
        edge = next(iter(bm.edges))
        edge[crease] = 0.75 if edge[crease] != 0.75 else 0.125
        bmesh.update_edit_mesh(obj.data)

    if args.case == "save":
        require(bpy.ops.wm.save_as_mainfile(filepath=str(args.saved.resolve()),
                                           check_existing=False) == {"FINISHED"}, "save while editing")
    if obj.mode == "EDIT":
        require(bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}, "exit Edit")
    negative = args.case.startswith("changed_")
    result = dict(case=args.case,
                  required_log="corrected_identity_flush_refused=pre" if negative else
                               "corrected_identity_flush=1 free_data=0" if args.case == "save" else
                               "corrected_identity_flush=1 free_data=1",
                  forbidden_log="corrected_identity_flush=1" if negative else
                                "corrected_identity_flush_refused=")
    if negative:
        # Legacy changed-topology flush is not transactional. Only shortcut
        # rejection and retained layer descriptors are expected, not rollback.
        require(layers_snapshot(obj) == before["layers"], "changed-frame path lost layer metadata")
        result["rollback_certified"] = False
    else:
        require(snapshot(obj) == before, "identity flush changed cage, surface or layer metadata")
        if args.case == "save":
            require(bpy.ops.wm.open_mainfile(filepath=str(args.saved.resolve())) == {"FINISHED"},
                    "reopen saved fixture")
            obj = bpy.data.objects[args.object]
            if obj.mode == "EDIT":
                require(bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}, "exit restored Edit")
            require(snapshot(obj) == before, "save/reopen changed corrected surface or metadata")
        result["geometry_and_metadata_equal"] = True
        result["surface_vertices"] = before["surface_vertices"]
        result["reopened"] = args.case == "save"
    print("SEP10B_NATIVE_CASE_END", args.case, flush=True)
    args.receipt.write_text(json.dumps(result, indent=2), encoding="utf-8")
    print("Receipt written; native log gate remains mandatory.")


if __name__ == "__main__":
    main()
