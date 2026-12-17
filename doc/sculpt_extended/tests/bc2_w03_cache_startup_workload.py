"""BC2 R01/R02 isolated GUI diagnostic workload. Never saves the input."""
import bpy
import os
import json
import time
import traceback
from pathlib import Path

OUT = None
CASE = None
def require(ok, message):
    if not ok:
        raise RuntimeError(message)

def finished(result):
    require(result == {"FINISHED"}, str(result))

def snapshot(label):
    path = OUT / (label + ".json")
    require(not path.exists(), "duplicate snapshot")
    finished(bpy.ops.sculpt.polypaint_blur_probe_v01(action="SUMMARY", filepath=str(path)))
    finished(bpy.ops.sculpt.multires_base_fingerprint(label=label,
             include_layer_payloads=True, include_surface=True))
    raw = json.loads(path.read_text(encoding="utf-8"))
    return {k: raw[k] for k in ("positions_hash", "layer_hash", "colors_hash",
        "base_color_hash", "mask_hash", "face_sets_hash", "hidden_samples",
        "sample_count", "level", "master_level")}

def mode(target):
    start = time.perf_counter()
    finished(bpy.ops.object.mode_set(mode=target))
    bpy.context.view_layer.update()
    return (time.perf_counter() - start) * 1000

def execute_case(case, output):
    global OUT, CASE
    OUT, CASE = Path(output), case
    OUT.mkdir(parents=True, exist_ok=True)
    report = {"case": CASE, "status": "INCOMPLETE", "steps": [], "qualification": False}
    try:
        ob = bpy.context.active_object
        require(ob and ob.type == "MESH" and ob.data.users == 1, "invalid owner")
        require(len(ob.modifiers) == 1 and ob.modifiers[0].type == "MULTIRES", "invalid modifier")
        mod = ob.modifiers[0]
        require(mod.sculpt_levels > 0, "missing fine level")
        if ob.mode != "SCULPT":
            mode("SCULPT")
        baseline = snapshot("INITIAL")
        require(baseline["sample_count"] > 0, "empty surface")
        if CASE == "R01":
            require(len(mod.sculpt_layers) >= 3, "requires three populated layers")
            for cycle in range(3):
                for index in range(3):
                    layer = mod.sculpt_layers[index]
                    original = layer.strength
                    alternate = -0.5 if original != -0.5 else 0.75
                    for phase, value in (("change", alternate), ("restore", original)):
                        start = time.perf_counter()
                        layer.strength = value
                        bpy.context.view_layer.update()
                        elapsed = (time.perf_counter() - start) * 1000
                        require(layer.strength == value, "weight rejected")
                        label = f"W{cycle}_{index}_{phase}"
                        state = snapshot(label)
                        require(all(state[k] == baseline[k] for k in baseline
                                    if k not in ("positions_hash", "layer_hash")), "protected channel changed")
                        require((state["positions_hash"] != baseline["positions_hash"]) if phase == "change"
                                else state == baseline, "weight effect or restoration mismatch")
                        report["steps"].append({"label": label, "ms": elapsed, "state": state})
        elif CASE == "R02":
            for cycle in range(5):
                exit_ms = mode("OBJECT")
                enter_ms = mode("SCULPT")
                label = f"ENTRY_{cycle}"
                state = snapshot(label)
                require(state == baseline, "startup parity mismatch")
                report["steps"].append({"label": label, "exit_ms": exit_ms,
                                        "enter_ms": enter_ms, "state": state})
        else:
            raise RuntimeError("unsupported case")
        report["status"] = "COMPLETE_REVIEW_REQUIRED"
    except Exception:
        report.update(status="FAIL", error=traceback.format_exc())
    (OUT / "workload.json").write_text(json.dumps(report, indent=2, allow_nan=False), encoding="utf-8")
    return report

def run():
    try:
        execute_case(os.environ["BC2_WORKLOAD_CASE"], os.environ["BC2_WORKLOAD_OUT"])
    finally:
        bpy.ops.wm.quit_blender()
    return None

if __name__ == "__main__":
    bpy.app.timers.register(run, first_interval=2.0)
