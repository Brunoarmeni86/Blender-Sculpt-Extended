# SPDX-License-Identifier: GPL-2.0-or-later
"""Persist or reopen a native-seeded correction fixture; no live correction writes."""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import bpy


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--verify", action="store_true")
    parser.add_argument("--corner-offset", type=int, choices=(0, 1, 2), default=0)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    output = args.output.resolve()
    require(not output.exists(), "new output required")
    obj = bpy.data.objects.get("SeparateSource")
    require(obj is not None and obj.mode == "OBJECT" and obj.type == "MESH",
            "expected original Object-mode mesh")
    require(len(bpy.context.scene.objects) == 1 and len(obj.modifiers) == 1 and
            len(obj.data.polygons) == 8 and len(obj.data.loops) == 32 and
            len(obj.data.materials) == 0, "fixture admission")
    mod = obj.modifiers[0]
    require(mod.name == "BSE_SEPARATE_CORRECTED_FIXTURE" and mod.type == "MULTIRES" and
            mod.total_levels == 3 and mod.sculpt_levels == 3 and len(mod.sculpt_layers) == 1,
            "corrected template metadata")
    layer = mod.sculpt_layers[0]
    require(layer.name == "BSE_SEPARATE_CORRECTED_LAYER" and layer.sculpt_uid > 0 and
            layer.residual_stage_count == 2, "native correction seed absent")
    attr = obj.data.attributes.get(".sculpt_layer_corner_id_v2")
    require(attr is not None and attr.domain == "CORNER" and attr.data_type == "INT",
            "missing stable corner IDs")
    ids = [row.value for row in attr.data]
    require(len(ids) == 32 and min(ids) > 0 and len(set(ids)) == 32,
            "invalid stable corner IDs")
    a, b = args.corner_offset, 16 + args.corner_offset
    corners = sorted((ids[a], ids[b]))
    require(ids[a] in {ids[i] for p in list(obj.data.polygons)[:4] for i in p.loop_indices}
            and ids[b] in {ids[i] for p in list(obj.data.polygons)[4:] for i in p.loop_indices},
            "seed records must span both child partitions")
    if not args.verify:
        require(output.suffix == ".blend", "new blend output required")
        require(bpy.ops.wm.save_as_mainfile(filepath=str(output), copy=True) == {"FINISHED"},
                "save corrected fixture")
        path = output
        receipt = output.with_suffix(".seed.json")
    else:
        path = Path(bpy.data.filepath)
        receipt = output
    receipt.write_text(json.dumps(dict(result="PASS", corners=corners,
        sha256=hashlib.sha256(path.read_bytes()).hexdigest(),
        uid=layer.sculpt_uid, low=layer.residual_stage_count), indent=2), encoding="utf-8")
    print("BSE_SEPARATE_CORRECTED_FIXTURE PASS", flush=True)


if __name__ == "__main__":
    main()
