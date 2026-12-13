# SPDX-License-Identifier: GPL-2.0-or-later
"""Actual corrected SculptSession read-only rebuilds, on a disposable loaded file."""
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
    require(not args.output.exists(), "new receipt required")
    fixture = Path(bpy.data.filepath)
    initial = digest(fixture)
    obj = bpy.data.objects["SeparateSource"]
    mod = obj.modifiers[0]
    require(obj.mode == "OBJECT" and mod.name == "BSE_SEPARATE_CORRECTED_FIXTURE"
            and mod.total_levels == 3 and mod.sculpt_levels == 3
            and len(mod.sculpt_layers) == 1
            and mod.sculpt_layers[0].residual_stage_count == 2, "pinned fixture")
    def snapshot():
        return (obj.data.as_pointer(), tuple(tuple(v.co) for v in obj.data.vertices),
                tuple(tuple(p.vertices) for p in obj.data.polygons),
                tuple((l.name, l.sculpt_uid, l.strength, l.visible, l.residual_stage_count)
                      for l in mod.sculpt_layers))
    before = snapshot()
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    # Use the existing admitted owned corrected reader, not a production bypass.
    mod.name = "RC2_Q09_CORRECTED_FIXTURE"
    print("BSE_SESSION_BEGIN ENTER", flush=True)
    require(bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}, "enter Sculpt")
    bpy.context.view_layer.update()
    print("BSE_SESSION_END ENTER", flush=True)
    for i in range(1, 4):
        print(f"BSE_SESSION_BEGIN {i}", flush=True)
        obj.update_tag(refresh={"DATA"})
        bpy.context.view_layer.update()
        require(obj.mode == "SCULPT" and snapshot() == before, "source changed")
        print(f"BSE_SESSION_END {i}", flush=True)
    print("BSE_SESSION_BEGIN EXIT", flush=True)
    require(bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}, "exit Sculpt")
    mod.name = "BSE_SEPARATE_CORRECTED_FIXTURE"
    require(snapshot() == before and digest(fixture) == initial, "source or disk changed")
    print("BSE_SESSION_END EXIT", flush=True)
    args.output.write_text(json.dumps(dict(result="PASS", cycles=3,
        fixture_sha256=initial, source_snapshot_exact=True), indent=2), encoding="utf-8")
    print("BSE SESSION LIFETIME PASS", flush=True)


if __name__ == "__main__":
    main()
