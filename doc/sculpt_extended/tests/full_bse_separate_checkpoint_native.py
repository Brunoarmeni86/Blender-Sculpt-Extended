# SPDX-License-Identifier: GPL-2.0-or-later
"""Native pre-MemFile qualification on disposable corrected Separate fixtures."""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import bpy
import bmesh
sys.path.insert(0, str(Path(__file__).resolve().parent))
from full_bse_separate_corrected_probe import snapshot, require


def semantic(obj):
    s = snapshot(obj)
    # Native MemFile encoding can refresh index caches. Preserve semantics,
    # including selection history/active element identities, not cache indices.
    return s[:5] + (tuple(x[:-1] for x in s[6]),
                     s[7][:-1] if s[7] else None) + s[8:]


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--reject", action="store_true")
    p.add_argument("--live-main", action="store_true")
    p.add_argument("--fault", type=int, choices=range(1, 7))
    args = p.parse_args(sys.argv[sys.argv.index("--") + 1:])
    fixture = Path(bpy.data.filepath)
    initial = hashlib.sha256(fixture.read_bytes()).hexdigest()
    obj = bpy.data.objects["SeparateSource"]
    require(len(bpy.context.scene.objects) == 1 and obj.mode == "OBJECT" and
            len(obj.modifiers) == 1 and len(obj.data.polygons) == 8,
            "pinned source scope")
    prefs = bpy.context.preferences.edit
    prefs.use_global_undo = True
    prefs.undo_steps = 32
    prefs.undo_memory_limit = 0
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    require(bpy.ops.ed.undo_push(message="BSE E5B object baseline") == {"FINISHED"}, "undo init")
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
    require(bpy.ops.ed.undo_push(message="BSE E5B selected baseline") == {"FINISHED"}, "edit undo baseline")
    bpy.context.view_layer.update()
    if args.reject:
        prefs.use_global_undo = False
    require(args.fault is None or args.live_main, "fault requires live Main rehearsal")
    before = semantic(obj)
    expected = ("Separate live Main rehearsal rolled back; publication is not yet available"
                if args.live_main else "Separate corrected checkpoint refused" if args.reject else
                "Separate detached native transfer and rollback validated; publication is not yet available")
    try:
        bpy.ops.mesh.separate("EXEC_DEFAULT", True, type="SELECTED")
    except RuntimeError as exc:
        require(expected in str(exc), f"unexpected refusal: {exc}")
    else:
        raise RuntimeError("no publication is permitted in E5B")
    obj = bpy.data.objects["SeparateSource"]
    require(semantic(obj) == before, "source semantic snapshot changed")
    if args.live_main:
        bpy.context.view_layer.update()
        require(semantic(obj) == before, "source semantic snapshot changed after graph rebuild")
    require(hashlib.sha256(fixture.read_bytes()).hexdigest() == initial, "fixture changed")
    receipt = dict(result="PASS", rejected=args.reject,
                   fixture_sha256=initial, source_semantic_exact=True)
    if args.live_main:
        receipt.update(live_main=True, fault=args.fault, graph_rebuild_exact=True)
    args.output.write_text(json.dumps(receipt, indent=2), encoding="utf-8")
    print("BSE SEP13E5B NATIVE PASS", flush=True)


if __name__ == "__main__":
    main()
