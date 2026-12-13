# SPDX-License-Identifier: GPL-2.0-or-later
"""Native ordinary Separate -> Sculpt/Object -> evaluation -> save/reopen.

Input is the disposable two-island ordinary layered seed. Exercise real mode
transitions after the normal Separate, not an isolated corrected publication.
No direct PBVH/CCG pointer or raw HR-page certificate is implied.
"""
import argparse
import json
from pathlib import Path
import sys

import bpy
import bmesh

sys.path.insert(0, str(Path(__file__).resolve().parent))
from full_bse_separate_layer_fixture import (require, modifier, layers, coords,
    digest, corner_ids, verify_bijective_surface)


def done(result, label):
    require(result == {"FINISHED"}, f"{label}: {result}")


def activate(obj):
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--object", required=True)
    parser.add_argument("--faces", required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    out = args.output.resolve()
    receipt = out.with_suffix(".json")
    require(bpy.data.filepath and out != Path(bpy.data.filepath).resolve()
            and not out.exists() and not receipt.exists(), "new output required")
    report = dict(result="INCOMPLETE", cycles=[])
    try:
        require(len(bpy.context.scene.objects) == 1, "one-object fixture required")
        obj = bpy.data.objects[args.object]
        m = modifier(obj)
        require(obj.mode == "OBJECT" and m.total_levels > 0 and
                m.levels == m.total_levels and m.sculpt_levels == m.total_levels and
                len(m.sculpt_layers) > 0 and all(l.residual_stage_count == 0 for l in m.sculpt_layers),
                "ordinary top-level layered seed required")
        require(m.sculpt_layers[0].visible and m.sculpt_layers[0].strength != 0,
                "effective first layer required")
        reference = coords(obj)
        source_ids = corner_ids(obj)
        metadata = layers(obj)
        chosen = {int(i) for i in args.faces.split(",") if i}
        require(chosen and min(chosen) >= 0 and max(chosen) < len(obj.data.polygons)
                and len(chosen) < len(obj.data.polygons), "proper face subset")
        activate(obj)
        done(bpy.ops.object.mode_set(mode="EDIT"), "enter Edit")
        bpy.context.tool_settings.mesh_select_mode = (False, False, True)
        done(bpy.ops.mesh.select_all(action="DESELECT"), "deselect")
        bm = bmesh.from_edit_mesh(obj.data)
        bm.faces.ensure_lookup_table()
        for i in chosen:
            bm.faces[i].select_set(True)
        bm.select_flush_mode()
        bmesh.update_edit_mesh(obj.data)
        del bm
        done(bpy.ops.mesh.separate(type="SELECTED"), "Separate")
        done(bpy.ops.object.mode_set(mode="OBJECT"), "leave Edit")
        names = sorted(o.name for o in bpy.context.scene.objects)
        require(len(names) == 2, "two children required")
        del obj, m
        outputs = [bpy.data.objects[n] for n in names]
        a, b = [corner_ids(o) for o in outputs]
        require(a.isdisjoint(b) and a | b == source_ids, "corner partition")
        require(all(layers(o) == metadata for o in outputs), "metadata mismatch")
        report["surface_error"] = verify_bijective_surface(reference, [coords(o) for o in outputs], 1e-4)
        hashes = {o.name: digest(coords(o)) for o in outputs}
        for cycle in range(3):
            for name in names:
                obj = bpy.data.objects[name]
                other = bpy.data.objects[next(n for n in names if n != name)]
                activate(obj)
                done(bpy.ops.object.mode_set(mode="SCULPT"), "enter Sculpt")
                require(obj.mode == "SCULPT", "Sculpt mode unavailable")
                layer = modifier(obj).sculpt_layers[0]
                layer.visible = False
                require(not layer.visible, "mute refused")
                bpy.context.view_layer.update()
                done(bpy.ops.object.mode_set(mode="OBJECT"), "leave Sculpt")
                require(digest(coords(obj)) != hashes[name], "vacuous layer mute")
                require(digest(coords(other)) == hashes[other.name], "sibling changed")
                done(bpy.ops.object.mode_set(mode="SCULPT"), "reenter Sculpt")
                modifier(obj).sculpt_layers[0].visible = True
                bpy.context.view_layer.update()
                done(bpy.ops.object.mode_set(mode="OBJECT"), "restore Object")
                require(digest(coords(obj)) == hashes[name] and layers(obj) == metadata,
                        "surface or metadata changed after mode roundtrip")
                report["cycles"].append(dict(cycle=cycle+1, object=name, result="PASS"))
        done(bpy.ops.wm.save_as_mainfile(filepath=str(out)), "save")
        del outputs, obj, other, layer
        done(bpy.ops.wm.open_mainfile(filepath=str(out)), "reopen")
        for name in names:
            obj = bpy.data.objects[name]
            require(digest(coords(obj)) == hashes[name] and layers(obj) == metadata,
                    "reopen mismatch")
        report.update(result="PASS_NATIVE_SCULPT_ROUNDTRIP", hashes=hashes)
    except Exception as exc:
        report.update(result="FAIL", error=f"{type(exc).__name__}: {exc}")
        raise
    finally:
        receipt.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("BSE_SEPARATE_SCULPT_ROUNDTRIP PASS", flush=True)


if __name__ == "__main__":
    main()
