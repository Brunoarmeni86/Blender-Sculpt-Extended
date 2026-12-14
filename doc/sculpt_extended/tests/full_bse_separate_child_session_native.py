# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise each saved separated child through the actual Sculpt session."""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import bpy


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    fixture = Path(bpy.data.filepath)
    initial = digest(fixture)
    require(len(bpy.context.scene.objects) == 2, "two saved children")
    rows = []
    def snapshot(obj):
        mod = obj.modifiers[0]
        return (obj.data.as_pointer(), tuple(tuple(v.co) for v in obj.data.vertices),
                tuple(tuple(p.vertices) for p in obj.data.polygons),
                tuple((l.name, l.sculpt_uid, l.strength, l.visible, l.residual_stage_count)
                      for l in mod.sculpt_layers),
                tuple(row.value for row in obj.data.attributes[".sculpt_layer_corner_id_v2"].data))
    objects = sorted(bpy.context.scene.objects, key=lambda ob: ob.name)
    original = [snapshot(obj) for obj in objects]
    for obj in objects:
        mod = obj.modifiers[0]
        require(obj.mode == "OBJECT" and len(obj.modifiers) == 1 and
                mod.name == "BSE_SEPARATE_CORRECTED_FIXTURE" and mod.total_levels == 3 and
                mod.sculpt_levels == 3 and len(mod.sculpt_layers) == 1 and
                mod.sculpt_layers[0].residual_stage_count == 1, "child metadata")
        ids = snapshot(obj)[-1]
        require(len(ids) == len(set(ids)) == 16, "child corner IDs")
        print("BSE_CHILD_BEGIN " + str(min(ids)), flush=True)
        bpy.ops.object.select_all(action="DESELECT")
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        mod.name = "RC2_Q09_CORRECTED_FIXTURE"
        print("BSE_SESSION_BEGIN ENTER", flush=True)
        require(bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}, "enter Sculpt")
        bpy.context.view_layer.update()
        print("BSE_SESSION_END ENTER", flush=True)
        for i in range(1, 4):
            print(f"BSE_SESSION_BEGIN {i}", flush=True)
            obj.update_tag(refresh={"DATA"})
            bpy.context.view_layer.update()
            require(obj.mode == "SCULPT" and [snapshot(o) for o in objects] == original,
                    "persistent child data changed")
            print(f"BSE_SESSION_END {i}", flush=True)
        print("BSE_SESSION_BEGIN EXIT", flush=True)
        require(bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}, "exit Sculpt")
        mod.name = "BSE_SEPARATE_CORRECTED_FIXTURE"
        require([snapshot(o) for o in objects] == original, "persistent data changed after exit")
        print("BSE_SESSION_END EXIT", flush=True)
        print("BSE_CHILD_END " + str(min(ids)), flush=True)
        rows.append(dict(owner=min(ids), ids=ids, cycles=3))
    require(digest(fixture) == initial, "saved scene changed")
    args.output.write_text(json.dumps(dict(result="PASS", fixture_sha256=initial,
        children=rows, source_snapshot_exact=True), indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
