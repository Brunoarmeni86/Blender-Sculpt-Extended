"""MEM03-A: native Delete Higher, independent reopen; no manual payload mutation."""
import bpy
import json
import os
import sys
import traceback
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from m05_undo_native_capture import capture
from perf_ab02_native_surface import compare

OUT = Path(os.environ["BSE_TEST_REPORT"]).resolve()
OUT.mkdir(parents=True, exist_ok=True)
TARGET = int(os.environ["BSE_MEM03_LEVEL"])
MODE = os.environ["BSE_MEM03_MODE"]
DEST = Path(os.environ["BSE_MEM03_DEST"]).resolve()
assert TARGET in (3, 4, 5) and MODE in ("generate", "reopen")
report = dict(status="FAIL", target=TARGET, mode=MODE)

def view():
    w = bpy.context.window
    a = next(a for a in w.screen.areas if a.type == "VIEW_3D")
    r = next(r for r in a.regions if r.type == "WINDOW")
    return bpy.context.temp_override(window=w, area=a, region=r)

def master():
    ob = bpy.context.object
    if not ob or ob.type != "MESH" or ob.name != "WildAnimal.005":
        raise RuntimeError("expected LionSculpt active mesh")
    md, = [m for m in ob.modifiers if m.type == "MULTIRES"]
    if len(md.sculpt_layers) != 10 or len(ob.data.loops) != 28094:
        raise RuntimeError("unexpected layer or corner count")
    if any(m.is_external for obj in bpy.data.objects for m in obj.modifiers
           if m.type == "MULTIRES"):
        raise RuntimeError("external Multires storage: refusing to risk original sidecar")
    if ob.library or ob.data.library:
        raise RuntimeError("linked fixture: native reduction unsafe")
    if ob.data.users != 1:
        raise RuntimeError("shared mesh: native reduction unsafe")
    if any(l.residual_stage_count for l in md.sculpt_layers):
        raise RuntimeError("corrections present: native reduction not admitted")
    return ob, md

def snap(label):
    state = capture(OUT, label)
    _, md = master()
    state["recording"] = bool(md.sculpt_layer_recording)
    state["viewport_level"] = md.levels
    state["render_level"] = md.render_levels
    state["polypaint_level"] = md.polypaint_level
    state["polypaint_attributes"] = [[a.name, a.level] for a in md.polypaint_attributes]
    (OUT / (label + ".json")).write_text(json.dumps(state, indent=2), encoding="utf-8")
    if state["surface"]["samples"] != 28094 * (2**(TARGET-1)+1)**2:
        raise RuntimeError("native sample count mismatch")
    return state

def equal_identity(a, b):
    for k in ("object", "mesh", "modifier", "topology", "identities", "corners",
              "sculpt_levels", "active_layer", "layers", "recording",
              "polypaint_level", "polypaint_attributes"):
        if a[k] != b[k]:
            raise RuntimeError("identity/metadata mismatch: " + k)

def exact(a, b):
    d = compare(a["path"], b["path"])
    report["surface_comparison"] = d
    if not all(d[k] for k in ("xyz_bitwise", "mask_bitwise", "visibility_bitwise")):
        raise RuntimeError("surface not bitwise exact; review required, no admission")

def run():
    bpy.context.preferences.use_preferences_save = False
    bpy.context.preferences.edit.use_global_undo = False
    bpy.context.preferences.filepaths.save_version = 0
    ob, md = master()
    if md.total_levels != (6 if MODE == "generate" else TARGET):
        raise RuntimeError("unexpected initial maximum level")
    with view():
        if ob.mode == "OBJECT":
            assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
        elif ob.mode != "SCULPT":
            raise RuntimeError("unexpected mode")
    yield 2.0
    if MODE == "generate":
        with view():
            _, md = master()
            md.sculpt_levels = TARGET
        yield 2.0
        a = snap("before")
        with view():
            _, md = master()
            if md.sculpt_levels != TARGET or md.total_levels != 6:
                raise RuntimeError("incorrect native deletion target")
            op = bpy.ops.object.multires_higher_levels_delete
            if not op.poll() or op(modifier=md.name) != {"FINISHED"}:
                raise RuntimeError("native Delete Higher refused")
        yield 2.0
        _, md = master()
        if md.total_levels != TARGET or md.sculpt_levels != TARGET or md.levels > TARGET or md.render_levels > TARGET:
            raise RuntimeError("native maximum level not reduced")
        if bpy.context.object.mode != "SCULPT":
            with view():
                assert bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}
            yield 2.0
        b = snap("after")
        equal_identity(a, b)
        exact(a, b)
        if DEST.exists():
            raise FileExistsError(DEST)
        with view():
            assert bpy.ops.wm.save_as_mainfile(filepath=str(DEST), check_existing=False, relative_remap=True) == {"FINISHED"}
        if not DEST.is_file():
            raise RuntimeError("missing derived fixture")
    else:
        if Path(bpy.data.filepath).resolve() != DEST:
            raise RuntimeError("wrong reopened file")
        _, md = master()
        if md.sculpt_levels != TARGET or md.levels > TARGET or md.render_levels > TARGET:
            raise RuntimeError("reopen level mismatch")
        b = snap("reopened")
        a = json.loads((OUT.parent / "generate" / "after.json").read_text(encoding="utf-8"))
        equal_identity(a, b)
        exact(a, b)
    report["status"] = "PASS"

steps = run()
def tick():
    try:
        return next(steps)
    except StopIteration:
        pass
    except Exception:
        report["error"] = traceback.format_exc()
    (OUT / "fixture_result.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("MEM03_FIXTURE_RESULT=" + report["status"], flush=True)
    bpy.ops.wm.quit_blender()
    return None

bpy.app.timers.register(tick, first_interval=2.0, persistent=True)
