"""Native Blender AB02 weight/composition fixture. Other scenarios remain separate."""
import bpy
import os
import json
import hashlib
import math
import time
import traceback
from array import array
from pathlib import Path

OUT = Path(os.environ["BSE_TEST_REPORT"])
OUT.mkdir(parents=True, exist_ok=True)
EXPECTED = "f2aecc1a7e2f"

def snapshot(obj, mod):
    obj.update_tag()
    bpy.context.view_layer.update()
    ev = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    mesh = ev.to_mesh()
    try:
        coords = array("f", [0.0]) * (3 * len(mesh.vertices))
        mesh.vertices.foreach_get("co", coords)
        if not all(map(math.isfinite, coords)):
            raise ValueError("nonfinite evaluated geometry")
        return {"vertices": len(mesh.vertices),
                "sha256": hashlib.sha256(coords.tobytes()).hexdigest()}
    finally:
        ev.to_mesh_clear()

def run():
    report = {"status": "FAIL", "samples": [], "scenario": "WEIGHT_COMPOSITION"}
    try:
        build = bpy.app.build_hash.decode()
        report["build"] = build
        if not build.startswith(EXPECTED):
            raise RuntimeError("unexpected binary")
        candidates = [(o, m) for o in bpy.context.scene.objects if o.type == "MESH"
                      for m in o.modifiers if m.type == "MULTIRES" and len(m.sculpt_layers)]
        if not candidates:
            raise RuntimeError("no multires layers")
        obj, mod = max(candidates, key=lambda pair: len(pair[1].sculpt_layers))
        if obj.mode != "OBJECT":
            raise RuntimeError("fixture requires Object Mode")
        report["object"] = obj.name
        report["level"] = mod.levels
        report["layers"] = [{"name": l.name, "uid": str(l.sculpt_uid),
                             "strength": l.strength, "visible": l.visible}
                            for l in mod.sculpt_layers]
        baseline = snapshot(obj, mod)
        report["baseline"] = baseline
        signals = 0
        for i, layer in enumerate(mod.sculpt_layers):
            original = layer.strength
            if original == 0 or not layer.visible:
                continue
            try:
                for rep in range(3):
                    t = time.perf_counter()
                    layer.strength = 0.0
                    obj.update_tag()
                    bpy.context.view_layer.update()
                    elapsed = time.perf_counter() - t
                    zero = snapshot(obj, mod)
                    signals += int(zero != baseline)
                    t = time.perf_counter()
                    layer.strength = original
                    obj.update_tag()
                    bpy.context.view_layer.update()
                    restore_elapsed = time.perf_counter() - t
                    restored = snapshot(obj, mod)
                    report["samples"].append({"layer": i, "rep": rep,
                        "zero": zero, "restored": restored,
                        "zero_seconds": elapsed, "restore_seconds": restore_elapsed})
                    if restored != baseline:
                        raise RuntimeError("restoration mismatch")
            finally:
                layer.strength = original
                obj.update_tag()
                bpy.context.view_layer.update()
        report["status"] = "PASS" if signals else "NOT_CERTIFIED"
        report["signal_count"] = signals
    except Exception:
        report["error"] = traceback.format_exc()
    finally:
        (OUT / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print("AB02_RESULT=" + report["status"], flush=True)
        bpy.ops.wm.quit_blender()
    return None

bpy.app.timers.register(run, first_interval=1.0)
