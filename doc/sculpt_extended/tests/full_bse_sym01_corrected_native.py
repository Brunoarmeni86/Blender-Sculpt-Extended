# SPDX-License-Identifier: GPL-2.0-or-later
"""Native disposable SYM01 corrected fixture worker; invoked by host runner."""
import json
import os
from pathlib import Path
import sys
import bpy

ROOT = Path(os.environ["BSE_SYM01_ROOT"])
PHASE = os.environ["BSE_SYM01_PHASE"]
REPORT = ROOT / (PHASE + ".json")
OBJ = "SYM01_CORRECTED_DISPOSABLE"
MOD = "RC2_Q09_CORRECTED_FIXTURE"
build_hash = bpy.app.build_hash
report = {"phase": PHASE, "result": "INCOMPLETE", "checks": [],
          "version": bpy.app.version_string,
          "build_hash": build_hash.decode("ascii", "replace")
                        if isinstance(build_hash, bytes) else str(build_hash)}

def checkpoint(label):
    report["checkpoint"] = label
    REPORT.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("[BSE_SYM01_NATIVE_CHECKPOINT]", PHASE, label, flush=True)

def check(value, label):
    if not value:
        raise RuntimeError(label)
    report["checks"].append(label)
    checkpoint("PASS " + label)

def finish(result, label):
    check(result == {"FINISHED"}, label)

def prepare():
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from run_full_bse_sym01_native import create_fixture, configure, initialize_background_undo
    obj, _, _ = create_fixture(0)
    # Exact reflection cage, not the asymmetric standard topology fixture.
    for v in obj.data.vertices:
        if v.co.x > 0:
            v.co.x = 1.0
    obj.data.update()
    obj.name = OBJ
    configure(obj, "MULTIRES_L3")
    initialize_background_undo()
    for name in ("SYM01_OTHER", "SYM01_ACTIVE"):
        finish(bpy.ops.sculpt.multires_layer_add(), "add " + name)
        obj = bpy.context.active_object
        m = next(m for m in obj.modifiers if m.type == "MULTIRES")
        m.sculpt_layers[m.active_sculpt_layer_index].name = name
    finish(bpy.ops.object.mode_set(mode="OBJECT"), "leave Sculpt")
    obj = bpy.context.active_object
    m = next(m for m in obj.modifiers if m.type == "MULTIRES")
    m.name = MOD
    check(len(m.sculpt_layers) == 2 and
          m.sculpt_layers[m.active_sculpt_layer_index].name == "SYM01_ACTIVE",
          "active fixture identity")
    check(len(obj.data.loops) == 40 and m.total_levels == 3 and
          m.sculpt_levels == 3, "pinned topology and level")
    finish(bpy.ops.wm.save_as_mainfile(filepath=str(ROOT / "prepared.blend"),
                                     copy=True), "save disposable uncorrected fixture")

def metadata(obj):
    m = obj.modifiers[MOD]
    return [[x.name, x.sculpt_uid, x.residual_stage_count, x.strength]
            for x in m.sculpt_layers]

def probe():
    obj = bpy.data.objects[OBJ]
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    m = obj.modifiers[MOD]
    before = metadata(obj)
    check(len(before) == 2 and before[1][0] == "SYM01_ACTIVE" and
          before[1][2] == 1, "decoded corrected fixture")
    finish(bpy.ops.object.mode_set(mode="SCULPT"), "enter Sculpt")
    bpy.context.view_layer.update()
    obj = bpy.context.active_object
    # Ensure a real PBVH without sculpting or seeding pending edits. The
    # operator may still refuse if background evaluation has not made it.
    obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    check(obj.mode == "SCULPT", "Sculpt context")
    op = bpy.ops.sculpt.multires_detail_symmetrize_preview
    check(op.poll(), "native corrected symmetry operator poll")
    checkpoint("CALL corrected symmetry rehearsal")
    try:
        result = op(plane_origin=(0, 0, 0), plane_normal=(1, 0, 0),
                    positive_source=False, respect_mask=True,
                    base_surface=False, distance=0.1)
    except RuntimeError as exc:
        # The diagnostic intentionally reports RPT_ERROR on cancellation.
        # Only the host's exact native receipts can distinguish success.
        report["operator_error"] = str(exc)
        print("[BSE_SYM01_OPERATOR_ERROR]", str(exc), flush=True)
        result = {"CANCELLED"}
    check(result == {"CANCELLED"}, "no permanent publication")
    check(metadata(bpy.context.active_object) == before,
          "layer metadata restored")
    report["metadata"] = before
    if PHASE in ("rebuild", "original_rebuild"):
        # Actual mode/graph lifecycle, after the first exchange has been
        # restored and its exclusive diagnostic reservation released.
        # Never save, and never reuse a Python handle to an evaluated ID.
        print("[BSE_SYMMETRY_REBUILD] phase=BEGIN", flush=True)
        finish(bpy.ops.object.mode_set(mode="OBJECT"), "rebuild leave Sculpt")
        bpy.context.view_layer.update()
        obj = bpy.context.active_object
        check(metadata(obj) == before, "metadata after mode exit")
        finish(bpy.ops.object.mode_set(mode="SCULPT"), "rebuild enter Sculpt")
        bpy.context.view_layer.update()
        obj = bpy.context.active_object
        obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
        check(metadata(obj) == before and op.poll(), "rebuild context")
        print("[BSE_SYMMETRY_REBUILD] phase=REENTERED", flush=True)
        try:
            result = op(plane_origin=(0, 0, 0), plane_normal=(1, 0, 0),
                        positive_source=False, respect_mask=True,
                        base_surface=False, distance=0.1)
        except RuntimeError as exc:
            print("[BSE_SYM01_OPERATOR_ERROR]", str(exc), flush=True)
            result = {"CANCELLED"}
        check(result == {"CANCELLED"} and metadata(bpy.context.active_object) == before,
              "rebuilt rehearsal remains reversible")
        print("[BSE_SYMMETRY_REBUILD] phase=END", flush=True)
    # Never save the corrected input.

try:
    check(bpy.app.background and ROOT.is_dir(), "disposable background worker")
    if PHASE == "prepare":
        check(not bpy.data.filepath, "factory startup")
        prepare()
    elif PHASE in ("private", "original", "refused", "pending", "rebuild", "original_rebuild", "support", "boundary", "sparse", "seam_low", "seam_high"):
        probe()
    else:
        raise RuntimeError("unknown phase " + PHASE)
    report["result"] = "PASS"
except Exception as exc:
    report["result"] = "FAIL"
    report["error"] = repr(exc)
    raise
finally:
    checkpoint("END")
