# SPDX-License-Identifier: GPL-2.0-or-later
"""Read-only, repeat native corrected Object mesh evaluation of a pinned fixture."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import sys
import bpy


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    require(not args.output.exists(), "new receipt required")
    require(os.environ.get("BLENDER_MULTIRES_SEPARATE_MESH_EVAL_V01") in ("1", "2", "3", "4"), "probe flag")
    obj = bpy.data.objects["SeparateSource"]
    require(obj.mode == "OBJECT" and len(obj.modifiers) == 1, "Object-mode fixture")
    mod = obj.modifiers[0]
    require(mod.name == "BSE_SEPARATE_CORRECTED_FIXTURE" and mod.total_levels == 3 and
            len(mod.sculpt_layers) == 1 and mod.sculpt_layers[0].residual_stage_count == 2,
            "corrected fixture metadata")
    fixture = Path(bpy.data.filepath)
    digest = hashlib.sha256(fixture.read_bytes()).hexdigest()
    def evaluated():
        obj.update_tag(refresh={"DATA"})
        bpy.context.view_layer.update()
        evaluated_obj = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
        mesh = evaluated_obj.to_mesh()
        try:
            require(len(mesh.vertices) == 578 and len(mesh.polygons) == 512, "corrected evaluation refused")
            values = [x for vert in mesh.vertices for x in vert.co]
            require(all(math.isfinite(x) for x in values), "nonfinite mesh")
            return hashlib.sha256(struct.pack("<" + "f" * len(values), *values)).hexdigest()
        finally:
            evaluated_obj.to_mesh_clear()
    first = evaluated()
    second = evaluated()
    require(first == second, "reevaluation changed geometry")
    require(hashlib.sha256(fixture.read_bytes()).hexdigest() == digest, "fixture changed")
    args.output.write_text(json.dumps(dict(result="PASS", fixture_sha256=digest,
        evaluated_sha256=first, vertices=578, faces=512, repeated_exact=True),
        indent=2), encoding="utf-8")
    print("BSE CORRECTED OBJECT MESH PROBE PASS", flush=True)


if __name__ == "__main__":
    main()
