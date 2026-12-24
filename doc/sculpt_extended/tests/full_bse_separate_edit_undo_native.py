# SPDX-License-Identifier: GPL-2.0-or-later
"""SEP10G native automatic WM Edit Separate checkpoint probe.

One saved ordinary layered mesh with disconnected, nondegenerate face subsets.
Explicit baseline pushes initialize background Undo; the tested Separate must
produce its own post-state. No mode change or undo push between Separate and
Undo/Redo. Never saves the fixture. The launcher validates native log receipts.
Evaluated hashes in Edit Mode certify the evaluated preview, not raw HR pages.
"""
import argparse
import json
import os
from pathlib import Path
import sys

import bpy
import bmesh

sys.path.insert(0, str(Path(__file__).resolve().parent))
from full_bse_separate_layer_fixture import require, modifier, layers, coords, digest

CORNER = ".sculpt_layer_corner_id_v2"


def done(result, label):
    require(result == {"FINISHED"}, f"{label}: {result}")


def canonical(values):
    require(len(values) >= 3 and all(row[0] > 0 for row in values),
            "invalid corner identity")
    start = min(range(len(values)), key=lambda i: values[i][0])
    return values[start:] + values[:start]


def mesh_rows(obj):
    if obj.mode == "EDIT":
        bm = bmesh.from_edit_mesh(obj.data)
        ids = bm.loops.layers.int.get(CORNER)
        require(ids is not None, "missing live BMesh corner IDs")
        rows = [(canonical([(loop[ids], tuple(loop.vert.co)) for loop in face.loops]),
                 face.material_index, face.select, face.hide) for face in bm.faces]
        sizes = [len(bm.verts), len(bm.edges), len(bm.faces)]
        selections = [sum(v.select for v in bm.verts), sum(e.select for e in bm.edges),
                      sum(f.select for f in bm.faces)]
    else:
        require(obj.mode == "OBJECT", "unexpected object mode")
        mesh = obj.data
        ids = mesh.attributes.get(CORNER)
        require(ids is not None and ids.domain == "CORNER" and ids.data_type == "INT",
                "missing Mesh corner IDs")
        rows = [(canonical([(ids.data[i].value, tuple(mesh.vertices[mesh.loops[i].vertex_index].co))
                            for i in face.loop_indices]), face.material_index,
                 face.select, face.hide) for face in mesh.polygons]
        sizes = [len(mesh.vertices), len(mesh.edges), len(mesh.polygons)]
        selections = None
    flat = [row[0] for face in rows for row in face[0]]
    require(len(flat) == len(set(flat)) and len(flat) > 0, "duplicate/empty corner inventory")
    return dict(faces=sorted(rows), sizes=sizes, selections=selections, corner_ids=sorted(flat))


def snapshot():
    bpy.context.view_layer.update()
    rows = {}
    owners = set()
    for obj in bpy.context.scene.objects:
        require(obj.type == "MESH", "mesh-only fixture required")
        m = modifier(obj)
        require(obj.data.as_pointer() not in owners, "shared Mesh owner")
        owners.add(obj.data.as_pointer())
        rows[obj.name] = dict(
            mesh=obj.data.name, mode=obj.mode, selected=obj.select_get(),
            collections=sorted(c.name for c in obj.users_collection),
            mesh_users=obj.data.users, layer_metadata=layers(obj),
            levels=[m.levels, m.sculpt_levels, m.render_levels, m.total_levels],
            materials=[(s.link, s.material.name if s.material else None)
                       for s in obj.material_slots],
            preview_hash=digest(coords(obj)), **mesh_rows(obj))
    active = bpy.context.view_layer.objects.active
    return dict(objects=rows, active=active.name if active else None,
                selection_mode=list(bpy.context.tool_settings.mesh_select_mode),
                all_objects=sorted(bpy.data.objects.keys()),
                all_meshes=sorted(bpy.data.meshes.keys()),
                material_users={m.name: m.users for m in bpy.data.materials})


def differences(expected, observed, path="", limit=64):
    """Report changed fields without weakening exact comparison."""
    result = []
    def visit(a, b, key):
        if len(result) >= limit or a == b:
            return
        if isinstance(a, dict) and isinstance(b, dict):
            for name in sorted(a.keys() | b.keys()):
                sub = f"{key}.{name}" if key else name
                if name not in a or name not in b:
                    result.append(dict(path=sub, missing_in="expected" if name not in a else "observed"))
                else:
                    visit(a[name], b[name], sub)
                if len(result) >= limit:
                    break
        elif isinstance(a, (list, tuple)) and isinstance(b, (list, tuple)):
            # Full sequences are already retained in the receipt. Avoid
            # expanding every changed vertex or corner into the summary.
            result.append(dict(path=key, expected_count=len(a), observed_count=len(b)))
        else:
            result.append(dict(path=key, expected=a, observed=b))
    visit(expected, observed, path)
    return result


def compare_restored(report, expected, direction, index):
    # Capture context and persisted Mesh sizes even if a missing BMesh or
    # modifier prevents the full snapshot from being constructed.
    witness = dict(direction=direction, cycle=index + 1,
                   context_mode=bpy.context.mode,
                   objects={obj.name: dict(mode=obj.mode, type=obj.type,
                                           mesh=obj.data.name if obj.type == "MESH" else None,
                                           base_counts=[len(obj.data.vertices), len(obj.data.edges),
                                                        len(obj.data.polygons)]
                                           if obj.type == "MESH" else None)
                            for obj in bpy.context.scene.objects},
                   all_objects=sorted(bpy.data.objects.keys()),
                   all_meshes=sorted(bpy.data.meshes.keys()))
    report.setdefault("restorations", []).append(witness)
    observed = snapshot()
    witness["observed"] = observed
    witness["differences"] = differences(expected, observed)
    witness["exact"] = observed == expected
    if not witness["exact"]:
        print("[BSE_SEPARATE_UNDO_DIFF] " + json.dumps(
            dict(direction=direction, cycle=index + 1, context_mode=witness["context_mode"],
                 differences=witness["differences"])), flush=True)
    require(witness["exact"], f"{direction} {index + 1}: state mismatch")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--object", required=True)
    parser.add_argument("--faces", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--save-reopen", type=Path)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    out = args.output.resolve()
    require(bpy.data.filepath and out != Path(bpy.data.filepath).resolve()
            and not out.exists(), "saved input and new receipt required")
    report = dict(result="INCOMPLETE", cycles=[], original_id_survived=False,
                  scope="background automatic WM Edit Separate, evaluated preview")
    try:
        high = os.environ.get("BLENDER_MULTIRES_HIGH_SEPARATE_ADOPT_C025") == "1"
        if high:
            require(all(os.environ.get("BLENDER_MULTIRES_SEPARATE_" + flag) == "1"
                        for flag in ("PREPARED_V01", "CHECKPOINT_V01", "LIVE_MAIN_V01", "TERMINAL_V01")),
                    "High terminal opt-in required")
            require(os.environ.get("BLENDER_MULTIRES_SEPARATE_MEMFILE_V01") != "1",
                    "legacy MemFile route forbidden in High lane")
        else:
            require(os.environ.get("BLENDER_MULTIRES_SEPARATE_MEMFILE_V01") == "1",
                    "MemFile opt-in required")
        report["high_terminal_requested"] = high
        require(len(bpy.context.scene.objects) == 1, "one-object seed required")
        obj = bpy.data.objects[args.object]
        m = modifier(obj)
        require(obj.mode == "OBJECT" and obj.data.users == 1, "single-user Object Mode seed")
        require(m.total_levels > 0 and m.levels == m.total_levels and len(m.sculpt_layers) > 0,
                "top-level layered seed required")
        require(not obj.animation_data and not obj.data.shape_keys and
                (any(l.residual_stage_count > 0 for l in m.sculpt_layers) if high else
                 all(l.residual_stage_count == 0 for l in m.sculpt_layers)), "lane-specific residual layout required")
        chosen = {int(i) for i in args.faces.split(",") if i}
        require(chosen and min(chosen) >= 0 and max(chosen) < len(obj.data.polygons)
                and len(chosen) < len(obj.data.polygons), "proper face subset required")
        bpy.context.preferences.edit.use_global_undo = True
        bpy.context.preferences.edit.undo_steps = 32
        bpy.context.preferences.edit.undo_memory_limit = 0
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        done(bpy.ops.ed.undo_push(message="BSE SEP object baseline"), "initialize history")
        done(bpy.ops.object.mode_set("EXEC_DEFAULT", True, mode="EDIT"), "enter Edit")
        bpy.context.tool_settings.mesh_select_mode = (False, False, True)
        done(bpy.ops.mesh.select_all("EXEC_DEFAULT", True, action="DESELECT"), "deselect")
        bm = bmesh.from_edit_mesh(obj.data)
        bm.faces.ensure_lookup_table()
        for i in chosen:
            require(not bm.faces[i].hide, "hidden selected face")
            bm.faces[i].select_set(True)
        bm.select_flush_mode()
        bmesh.update_edit_mesh(obj.data)
        del bm
        done(bpy.ops.ed.undo_push(message="BSE SEP native selected baseline"), "native Edit baseline")
        retry = os.environ.get("BLENDER_MULTIRES_SEPARATE_POST_RETRY_V01") == "1"
        if retry:
            # Create an actual native Edit Redo tail, then return to the
            # selected predecessor before Separate pairs it with MemFile.
            done(bpy.ops.mesh.select_all("EXEC_DEFAULT", True, action="DESELECT"),
                 "create native redo tail")
            del obj, m
            done(bpy.ops.ed.undo(), "return to selected predecessor")
            require(bpy.ops.ed.redo.poll(), "missing native redo tail")
            obj = bpy.data.objects[args.object]
            m = modifier(obj)
        report["retry_requested"] = retry
        before = snapshot()
        source = before["objects"][args.object]
        require(source["selections"][2] == len(chosen), "unexpected live selection")
        identity = (obj.as_pointer(), obj.data.as_pointer())
        # True requests the actual WM Undo push; do not insert an explicit post snapshot.
        done(bpy.ops.mesh.separate("EXEC_DEFAULT", True, type="SELECTED"), "automatic Separate")
        del obj, m
        obj = bpy.data.objects[args.object]
        require((obj.as_pointer(), obj.data.as_pointer()) == identity, "original ID replaced")
        report["original_id_survived"] = True
        if retry:
            require(not bpy.ops.ed.redo.poll(), "successful replacement retained obsolete redo")
        del obj
        after = snapshot()
        require(len(after["objects"]) == 2 and after["objects"][args.object]["mode"] == "EDIT",
                "expected two outputs with original still in Edit Mode")
        rows = list(after["objects"].values())
        a, b = [set(row["corner_ids"]) for row in rows]
        require(a.isdisjoint(b) and a | b == set(source["corner_ids"]), "invalid corner partition")
        require(all(row["layer_metadata"] == source["layer_metadata"] for row in rows),
                "layer metadata changed")
        report["before"] = before
        report["after"] = after
        for index in range(3):
            require(bpy.ops.ed.undo.poll(), "native Undo unavailable")
            done(bpy.ops.ed.undo(), "Undo")
            compare_restored(report, before, "Undo", index)
            require(bpy.ops.ed.redo.poll(), "native Redo unavailable")
            done(bpy.ops.ed.redo(), "Redo")
            compare_restored(report, after, "Redo", index)
            report["cycles"].append(dict(cycle=index + 1, undo="PASS", redo="PASS"))
        if args.save_reopen:
            target = args.save_reopen.resolve()
            require(not target.exists() and target != Path(bpy.data.filepath).resolve()
                    and target != out, "new persistence output required")
            done(bpy.ops.object.mode_set(mode="OBJECT"), "leave Edit for persistence")
            report["persisted_expected"] = snapshot()
            bpy.context.preferences.filepaths.save_version = 0
            done(bpy.ops.wm.save_as_mainfile(filepath=str(target)), "save separated result")
            require(target.is_file(), "missing persisted result")
        report["result"] = "PASS_AUTOMATIC_EDIT_MEMFILE"
    except Exception as exc:
        report.update(result="FAIL", error=f"{type(exc).__name__}: {exc}")
        raise
    finally:
        out.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("BSE_SEPARATE_AUTOMATIC_EDIT_UNDO PASS", flush=True)


if __name__ == "__main__":
    main()
