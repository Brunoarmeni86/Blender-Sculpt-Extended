"""Bounded native memfile Undo/Redo after Object Mode Separate.

This is an explicit background undo-stack test, not the interactive Edit
Mode undo transaction certificate. Load a disposable two-island seed.
Never save the input. All bpy references are reacquired after undo/redo.
"""
import argparse
import json
from pathlib import Path
import sys

import bpy

sys.path.insert(0, str(Path(__file__).resolve().parent))
from full_bse_separate_layer_fixture import (require, modifier, layers, coords,
    digest, corner_ids, face_identity, verify_bijective_surface)


def done(result, label):
    require(result == {"FINISHED"}, f"{label}: {result}")


def snapshot():
    bpy.context.view_layer.update()
    rows = {}
    owners = set()
    for obj in bpy.context.scene.objects:
        require(obj.type == "MESH" and obj.mode == "OBJECT",
                "disposable Object Mode mesh-only scene required")
        m = modifier(obj)
        require(m.total_levels > 0 and m.levels == m.total_levels,
                "top level required")
        require(obj.data.as_pointer() not in owners, "shared Mesh owner")
        owners.add(obj.data.as_pointer())
        rows[obj.name] = {
            "mesh": obj.data.name, "layer_metadata": layers(obj),
            "levels": [m.levels, m.sculpt_levels, m.render_levels, m.total_levels],
            "corner_ids": sorted(corner_ids(obj)),
            "face_cycles": sorted(face_identity(obj)),
            "hr_hash": digest(coords(obj)),
            "materials": [slot.material.name if slot.material else None
                          for slot in obj.material_slots],
            "face_materials": [p.material_index for p in obj.data.polygons],
            "base_positions": [tuple(v.co) for v in obj.data.vertices],
            "mesh_users": obj.data.users,
        }
    return {"objects": rows, "all_object_names": sorted(bpy.data.objects.keys()),
            "all_mesh_names": sorted(bpy.data.meshes.keys())}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--object", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--type", choices=("MATERIAL", "LOOSE"), default="LOOSE")
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    out = args.output.resolve()
    require(bpy.data.filepath and out != Path(bpy.data.filepath).resolve()
            and not out.exists(), "saved disposable input and new receipt required")
    report = {"result": "INCOMPLETE", "mode": args.type,
              "scope": "explicit background memfile snapshots, not interactive Edit Undo",
              "cycles": []}
    try:
        require(len(bpy.context.scene.objects) == 1, "one-object seed required")
        obj = bpy.data.objects[args.object]
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        m = modifier(obj)
        require(len(m.sculpt_layers) > 0, "layered seed required")
        require(m.levels == m.total_levels, "seed must be at top level")
        before = snapshot()
        reference = coords(obj)
        # Background startup has no automatic undo stack; explicitly initialize.
        bpy.context.preferences.edit.use_global_undo = True
        bpy.context.preferences.edit.undo_steps = 32
        done(bpy.ops.ed.undo_push(message="BSE SEP before"), "initial undo push")
        # Python operator False suppresses the implicit WM undo push. The two
        # explicit snapshots bound the memfile test, not UI undo semantics.
        done(bpy.ops.mesh.separate("EXEC_DEFAULT", False, type=args.type), "Separate")
        del obj, m
        after = snapshot()
        require(len(after["objects"]) == 2, "expected exactly two children")
        rows = list(after["objects"].values())
        require(set(rows[0]["corner_ids"]).isdisjoint(rows[1]["corner_ids"]) and
                set(rows[0]["corner_ids"]).union(rows[1]["corner_ids"]) ==
                set(before["objects"][args.object]["corner_ids"]), "invalid corner partition")
        require(all(row["layer_metadata"] == before["objects"][args.object]["layer_metadata"]
                    for row in rows), "metadata lost on separation")
        report["surface_error"] = verify_bijective_surface(reference,
            [coords(bpy.data.objects[name]) for name in after["objects"]], 1e-4)
        report["before"] = before
        report["after"] = after
        done(bpy.ops.ed.undo_push(message="BSE SEP after"), "split undo push")
        for index in range(3):
            require(bpy.ops.ed.undo.poll(), "native background Undo unavailable")
            done(bpy.ops.ed.undo(), "Undo")
            require(snapshot() == before, f"Undo {index}: source state mismatch")
            require(bpy.ops.ed.redo.poll(), "native background Redo unavailable")
            done(bpy.ops.ed.redo(), "Redo")
            require(snapshot() == after, f"Redo {index}: split state mismatch")
            report["cycles"].append({"cycle": index + 1, "undo": "PASS", "redo": "PASS"})
        report["result"] = "PASS_EXPLICIT_MEMFILE"
    except Exception as exc:
        report.update(result="FAIL", error=f"{type(exc).__name__}: {exc}")
        raise
    finally:
        out.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("BSE_SEPARATE_MEMFILE_UNDO PASS")


if __name__ == "__main__":
    main()
