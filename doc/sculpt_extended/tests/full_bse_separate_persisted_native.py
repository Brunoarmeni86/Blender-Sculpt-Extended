# SPDX-License-Identifier: GPL-2.0-or-later
"""Bounded corrected Separate publication and actual late MemFile refusal.
Native markers certify the pending raw payload; this script checks topology,
selection, metadata, correction counts and Undo/Redo, not evaluated HR parity.
"""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import bpy
import bmesh
sys.path.insert(0, str(Path(__file__).resolve().parent))
from full_bse_separate_checkpoint_native import semantic, require
from full_bse_separate_edit_undo_native import mesh_rows
from full_bse_separate_layer_fixture import layers


def state():
    rows = {}
    for ob in bpy.context.scene.objects:
        require(ob.type == "MESH" and len(ob.modifiers) == 1, "mesh/modifier")
        rows[ob.name] = dict(mesh=ob.data.name, mode=ob.mode, selected=ob.select_get(),
            collections=sorted(c.name for c in ob.users_collection), users=ob.data.users,
            layers=layers(ob), records=[l.residual_stage_count for l in ob.modifiers[0].sculpt_layers],
            **mesh_rows(ob))
    active = bpy.context.view_layer.objects.active
    return dict(objects=rows, active=active.name if active else None,
                meshes=sorted(bpy.data.meshes.keys()), all_objects=sorted(bpy.data.objects.keys()))


def persisted(phase):
    print("[BSE_E5F_BEGIN] " + phase, flush=True)
    try:
        bpy.ops.mesh.separate("EXEC_DEFAULT", True, type="LOOSE")
    except RuntimeError as exc:
        require("Separate persisted snapshot captured" in str(exc), str(exc))
    else:
        raise RuntimeError("snapshot route must never finish a Separate")
    print("[BSE_E5F_END] " + phase, flush=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--reject", action="store_true")
    args = p.parse_args(sys.argv[sys.argv.index("--") + 1:])
    fixture = Path(bpy.data.filepath)
    initial = hashlib.sha256(fixture.read_bytes()).hexdigest()
    receipt = dict(result="FAIL", rejected=args.reject, fixture_sha256=initial, cycles=[])
    try:
        obj = bpy.data.objects["SeparateSource"]
        require(len(bpy.context.scene.objects) == 1 and obj.mode == "OBJECT" and
                len(obj.modifiers) == 1 and len(obj.data.polygons) == 8, "pinned source scope")
        prefs = bpy.context.preferences.edit
        prefs.use_global_undo = True
        prefs.undo_steps = 32
        prefs.undo_memory_limit = 0
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        require(bpy.ops.ed.undo_push(message="BSE E5E object baseline") == {"FINISHED"}, "undo init")
        require(bpy.ops.object.mode_set("EXEC_DEFAULT", True, mode="EDIT") == {"FINISHED"}, "edit mode")
        bpy.context.tool_settings.mesh_select_mode = (False, False, True)
        bpy.ops.mesh.select_all("EXEC_DEFAULT", True, action="DESELECT")
        bm = bmesh.from_edit_mesh(obj.data)
        bm.faces.ensure_lookup_table()
        for i in range(4):
            bm.faces[i].select_set(True)
        bm.select_flush_mode()
        bmesh.update_edit_mesh(obj.data)
        del bm
        require(bpy.ops.ed.undo_push(message="BSE E5E selected baseline") == {"FINISHED"}, "edit undo baseline")
        if args.reject:
            require(bpy.ops.mesh.select_all("EXEC_DEFAULT", True, action="DESELECT") ==
                    {"FINISHED"}, "create native redo tail")
            del obj
            require(bpy.ops.ed.undo() == {"FINISHED"}, "restore selected predecessor")
            require(bpy.ops.ed.redo.poll(), "no native redo tail")
            obj = bpy.data.objects["SeparateSource"]
        bpy.context.view_layer.update()
        before = state()
        old_semantic = semantic(obj)
        ident = (obj.as_pointer(), obj.data.as_pointer())
        receipt["before"] = before
        require(not args.reject, "E5F uses successful terminal lanes only")
        persisted("before")
        if args.reject:
            try:
                bpy.ops.mesh.separate("EXEC_DEFAULT", True, type="SELECTED")
            except RuntimeError as exc:
                require("Separate post-MemFile refused; scene restored" in str(exc), str(exc))
            else:
                raise RuntimeError("expected actual post-encode failure")
            bpy.context.view_layer.update()
            require(semantic(bpy.data.objects["SeparateSource"]) == old_semantic and
                    state() == before, "failed post-encode changed scene")
            require(bpy.ops.ed.redo.poll(), "rejected post encode retired existing redo")
            receipt.update(source_exact=True, redo_retained=True)
        else:
            require(bpy.ops.mesh.separate("EXEC_DEFAULT", True, type="SELECTED") ==
                    {"FINISHED"}, "terminal Separate")
            del obj
            obj = bpy.data.objects["SeparateSource"]
            require((obj.as_pointer(), obj.data.as_pointer()) == ident, "original IDs changed")
            bpy.context.view_layer.update()
            after = state()
            receipt["after"] = after
            persisted("after")
            rows = list(after["objects"].values())
            source = before["objects"]["SeparateSource"]
            require(len(rows) == 2 and after["objects"]["SeparateSource"]["mode"] == "EDIT",
                    "two outputs, original remains Edit")
            a,b = [set(row["corner_ids"]) for row in rows]
            require(len(a) == len(b) == 16 and not a & b and
                    a | b == set(source["corner_ids"]), "corner partition")
            require(all(row["layers"] == source["layers"] and row["users"] == 1 for row in rows),
                    "layer metadata or Mesh ownership")
            require(sum(sum(row["records"]) for row in rows) == sum(source["records"]) and
                    all(sum(row["records"]) > 0 for row in rows), "correction record partition")
            receipt["original_id_survived"] = True
            del obj
            for i in range(3):
                require(bpy.ops.ed.undo() == {"FINISHED"}, "Undo")
                bpy.context.view_layer.update()
                observed = state()
                require(observed == before, f"Undo {i+1} mismatch: {observed}")
                persisted(f"undo{i+1}")
                require(bpy.ops.ed.redo() == {"FINISHED"}, "Redo")
                bpy.context.view_layer.update()
                observed = state()
                require(observed == after, f"Redo {i+1} mismatch: {observed}")
                persisted(f"redo{i+1}")
                receipt["cycles"].append(dict(undo="PASS", redo="PASS"))
            require(bpy.ops.object.mode_set("EXEC_DEFAULT", True, mode="OBJECT") ==
                    {"FINISHED"}, "exit Edit")
            bpy.context.view_layer.update()
            persisted("object")
            target = args.output.with_suffix(".blend")
            require(target.resolve() != fixture.resolve() and not target.exists(), "save target")
            require(bpy.ops.wm.save_as_mainfile(filepath=str(target), check_existing=False) ==
                    {"FINISHED"}, "save child scene")
            require(target.is_file(), "saved scene missing")
            receipt["saved_sha256"] = hashlib.sha256(target.read_bytes()).hexdigest()
            require(bpy.ops.wm.open_mainfile(filepath=str(target), load_ui=False) ==
                    {"FINISHED"}, "reopen child scene")
            bpy.context.view_layer.update()
            require(len(bpy.context.scene.objects) == 2 and
                    all(ob.mode == "OBJECT" for ob in bpy.context.scene.objects), "reopened owners")
            persisted("reopened")
            require(hashlib.sha256(target.read_bytes()).hexdigest() == receipt["saved_sha256"],
                    "saved scene changed during read")
        require(hashlib.sha256(fixture.read_bytes()).hexdigest() == initial, "fixture changed")
        receipt["result"] = "PASS"
    except Exception as exc:
        receipt["error"] = str(exc)
        raise
    finally:
        args.output.write_text(json.dumps(receipt, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
