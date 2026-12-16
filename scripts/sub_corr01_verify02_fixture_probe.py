"""SUB-CORR01 VERIFY02-B: non-destructive Blender RNA fixture qualification.

Usage:
 blender --background fixture.blend --python scripts/sub_corr01_verify02_fixture_probe.py -- output.json

This is a PARTIAL RNA audit, NOT native High/Axis/Low validation.
"""
import bpy
import hashlib
import json
import os
import sys
import traceback


def digest(values):
    import struct
    h = hashlib.sha256()
    for value in values:
        h.update(struct.pack("<d", float(value)))
    return h.hexdigest()


def inspect():
    report = {
        "schema": "SUB-CORR01-VERIFY02-B-RNA-1",
        "classification": "RNA_ONLY_UNQUALIFIED",
        "file": bpy.data.filepath,
        "blender": bpy.app.version_string,
        "objects": [],
        "limitations": [
            "RNA attributes do not prove correction_stage_present in native storage",
            "High/Axis/Low pages and native pointer ownership are not exposed",
            "No subdivision, save, undo or mutation is performed",
        ],
    }
    for obj in bpy.data.objects:
        if obj.type != "MESH":
            continue
        mesh = obj.data
        multires = []
        for mod in obj.modifiers:
            if mod.type == "MULTIRES":
                multires.append({
                    "name": mod.name,
                    "levels": mod.levels,
                    "sculpt_levels": mod.sculpt_levels,
                    "render_levels": mod.render_levels,
                    "total_levels": mod.total_levels,
                })
        attrs = []
        for attr in mesh.attributes:
            if "sculpt_layer" in attr.name.lower():
                attrs.append({
                    "name": attr.name,
                    "domain": attr.domain,
                    "data_type": attr.data_type,
                    "length": len(attr.data),
                })
        report["objects"].append({
            "name": obj.name,
            "mesh": mesh.name,
            "vertices": len(mesh.vertices),
            "edges": len(mesh.edges),
            "polygons": len(mesh.polygons),
            "base_coordinate_sha256": digest(
                component for v in mesh.vertices for component in v.co
            ),
            "multires": multires,
            "sculpt_layer_identity_attributes": attrs,
            "has_identity_attributes": bool(attrs),
            "native_correction_stage_present": None,
            "native_correction_status": "NOT_OBSERVABLE_VIA_RNA",
        })
    return report


def main():
    argv = sys.argv
    args = argv[argv.index("--") + 1:] if "--" in argv else []
    if len(args) != 1:
        raise ValueError("Expected output JSON path after --")
    out = os.path.abspath(args[0])
    report = inspect()
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with open(out, "w", encoding="utf-8") as handle:
        json.dump(report, handle, indent=2, ensure_ascii=False)
    print("SUBCORR_VERIFY02_B_RNA_REPORT", out)
    print("SUBCORR_VERIFY02_B_STATUS RNA_ONLY_UNQUALIFIED")


if __name__ == "__main__":
    try:
        main()
    except Exception:
        traceback.print_exc()
        sys.exit(20)
