# SPDX-License-Identifier: GPL-2.0-or-later
"""Bounded F4 forced post-MemFile rejection; source fixture is never saved."""
import argparse
import json
import os
from pathlib import Path
import sys
import bpy
import bmesh

sys.path.insert(0, str(Path(__file__).resolve().parent))
from full_bse_separate_edit_undo_native import snapshot, differences, done
from full_bse_separate_layer_fixture import require, modifier

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--object", required=True)
    parser.add_argument("--faces", required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    out = args.output.resolve()
    require(bpy.data.filepath and out != Path(bpy.data.filepath).resolve()
            and not out.exists(), "saved input and new receipt required")
    report = {"result": "INCOMPLETE"}
    try:
        require(os.environ.get("BLENDER_MULTIRES_HIGH_SEPARATE_TRANSACTION_V01") == "1"
                and os.environ.get("BLENDER_MULTIRES_SEPARATE_POST_FAIL_V01") == "1",
                "actual F4 terminal and post fault flags required")
        require(len(bpy.context.scene.objects) == 1, "single-object fixture")
        obj = bpy.data.objects[args.object]
        m = modifier(obj)
        require(obj.mode == "OBJECT" and obj.data.users == 1 and m.total_levels == 3,
                "bounded L3 source")
        chosen = {int(i) for i in args.faces.split(",") if i}
        require(chosen and min(chosen) >= 0 and max(chosen) < len(obj.data.polygons)
                and len(chosen) < len(obj.data.polygons), "proper subset")
        bpy.context.preferences.edit.use_global_undo = True
        bpy.context.preferences.edit.undo_steps = 32
        bpy.context.preferences.edit.undo_memory_limit = 0
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        done(bpy.ops.ed.undo_push(message="BSE F4 object baseline"), "initialize history")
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
        done(bpy.ops.ed.undo_push(message="BSE F4 selected baseline"), "native Edit baseline")
        before = snapshot()
        identity = (obj.as_pointer(), obj.data.as_pointer())
        try:
            result = bpy.ops.mesh.separate("EXEC_DEFAULT", True, type="SELECTED")
        except RuntimeError as exc:
            result = {"CANCELLED"}
            report["operator_error"] = str(exc)
        require(result == {"CANCELLED"}, "fault must reject actual operator")
        del obj, m
        obj = bpy.data.objects[args.object]
        require((obj.as_pointer(), obj.data.as_pointer()) == identity, "original ID replaced")
        after = snapshot()
        report.update(before=before, after=after, differences=differences(before, after))
        require(before == after, "post failure changed scene or evaluated preview")
        report["result"] = "PASS_F4_ROLLBACK"
    except Exception as exc:
        report.update(result="FAIL", error=f"{type(exc).__name__}: {exc}")
        raise
    finally:
        out.write_text(json.dumps(report, indent=2), encoding="utf-8")

if __name__ == "__main__":
    main()
