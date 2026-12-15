# SPDX-License-Identifier: GPL-2.0-or-later
"""Native disposable SYM01 corrected fixture worker; invoked by host runner."""
from array import array
import hashlib
import json
import os
from pathlib import Path
import sys
import bpy

sys.path.insert(0, str(Path(__file__).resolve().parent))
from run_full_bse_sym01_corrected_native import PUBLICATION_FAULTS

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

def surface_digest(obj):
    graph = bpy.context.evaluated_depsgraph_get()
    evaluated = obj.evaluated_get(graph)
    positions = array("f", [0.0]) * (3 * len(evaluated.data.vertices))
    check(bool(positions), "evaluated surface samples")
    # Q09 deliberately refuses corrected Object/Render evaluation. This
    # RNA mesh is the coarse fallback, not an oracle of the Sculpt CCG.
    check(obj.mode == "OBJECT" and len(evaluated.data.vertices) == len(obj.data.vertices),
          "Q09 Object fallback cage extent")
    evaluated.data.vertices.foreach_get("co", positions)
    return hashlib.sha256(positions.tobytes()).hexdigest()


def layer_identity(obj):
    return [(name, uid, strength) for name, uid, _, strength in metadata(obj)]


def logical_snapshot(label, anchor=False):
    obj = bpy.context.active_object
    check(obj is not None and obj.name == OBJ and obj.mode == "SCULPT",
          label + " original owner and mode")
    bpy.context.view_layer.update()
    obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    path = ROOT / (PHASE + "_" + label + ".bytes")
    os.environ["BSE_SYM01_SNAPSHOT_PATH"] = str(path)
    finish(bpy.ops.sculpt.multires_sym01_snapshot_probe("EXEC_DEFAULT", anchor, prepare_undo=anchor),
           label + " logical master snapshot")
    data = path.read_bytes()
    check(0 < len(data) <= 32*1024*1024, label + " bounded logical bytes")
    report.setdefault("logical_digests", {})[label] = {
        "bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}
    return data


def undo_fixture_finish(result, baseline):
    os.environ.pop("BSE_SYM01_CORRECTED_SEED", None)
    if PHASE == "publish_undo_fault":
        check(result == {"CANCELLED"}, "late MemFile fault refuses operator")
        check(logical_snapshot("fault_restored") == baseline, "late fault restores exact master")
        check("sym01_redo_marker" not in bpy.context.scene and bpy.ops.ed.redo.poll(),
              "preexisting Redo remains available")
        finish(bpy.ops.ed.redo("EXEC_DEFAULT", True), "redo preserved future checkpoint")
        check(bpy.context.scene.get("sym01_redo_marker") == 1 and
              logical_snapshot("preserved_redo") == baseline,
              "preexisting Redo scene and master restored")
        report["late_history_exact"] = True
        return
    finish(result, "terminal corrected Undo publication")
    after = logical_snapshot("published")
    check(after != baseline, "nonvacuous corrected master change")
    # No extra push or mode toggle between the native Undo and Redo.
    for cycle in range(2):
        finish(bpy.ops.ed.undo("EXEC_DEFAULT", True), f"native Undo {cycle}")
        check(logical_snapshot(f"undo_{cycle}") == baseline, "Undo exact High Axis Low and channels")
        finish(bpy.ops.ed.redo("EXEC_DEFAULT", True), f"native Redo {cycle}")
        check(logical_snapshot(f"redo_{cycle}") == after, "Redo exact High Axis Low and channels")
    report["undo_native_exact"] = True
    published = ROOT / "undo_published.blend"
    finish(bpy.ops.wm.save_as_mainfile(filepath=str(published), copy=True), "save Redo state")
    finish(bpy.ops.wm.open_mainfile(filepath=str(published), load_ui=False), "reopen Redo state")
    obj = bpy.data.objects[OBJ]
    bpy.context.view_layer.objects.active = obj
    if obj.mode != "SCULPT":
        finish(bpy.ops.object.mode_set(mode="SCULPT"), "enter Sculpt on reopened file")
    check(logical_snapshot("reopen") == after, "reopened exact master and derived surface")
    report["persistence_exact"] = True


def probe():
    obj = bpy.data.objects[OBJ]
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    m = obj.modifiers[MOD]
    before = metadata(obj)
    check(len(before) == 2 and before[1][0] == "SYM01_ACTIVE" and
          before[1][2] == 1, "decoded corrected fixture")
    publication = PHASE in PUBLICATION_FAULTS
    undo_fixture = PHASE in ("publish_undo", "publish_undo_fault")
    if publication:
        if undo_fixture:
            from run_full_bse_sym01_native import initialize_background_undo
            bpy.context.preferences.edit.undo_steps = 32
            bpy.context.preferences.edit.undo_memory_limit = 0
            initialize_background_undo()
        else:
            bpy.context.preferences.edit.use_global_undo = False
        bpy.context.view_layer.update()
        baseline = surface_digest(obj)
        original_layers = layer_identity(obj)
    finish(bpy.ops.object.mode_set("EXEC_DEFAULT", undo_fixture, mode="SCULPT"), "enter Sculpt")
    bpy.context.view_layer.update()
    obj = bpy.context.active_object
    # Ensure a real PBVH without sculpting or seeding pending edits. The
    # operator may still refuse if background evaluation has not made it.
    obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    check(obj.mode == "SCULPT", "Sculpt context")
    if undo_fixture:
        logical_base = logical_snapshot("anchor", anchor=True)
        check(logical_snapshot("anchor_check") == logical_base, "anchor leaves master unchanged")
        if PHASE == "publish_undo_fault":
            bpy.context.scene["sym01_redo_marker"] = 1
            check(logical_snapshot("future", anchor=True) == logical_base, "future unrelated checkpoint")
            os.environ.pop("BSE_SYM01_CORRECTED_SEED", None)
            finish(bpy.ops.ed.undo("EXEC_DEFAULT", True), "create actual Redo tail")
            check("sym01_redo_marker" not in bpy.context.scene and
                  bpy.ops.ed.redo.poll() and logical_snapshot("tail_base") == logical_base,
                  "native Redo tail and baseline")
            os.environ["BSE_SYM01_CORRECTED_SEED"] = "1"
    bounded_publication = publication and not undo_fixture and PHASE != "publish_recovery"
    if bounded_publication:
        publication_base = logical_snapshot("publication_base")
    op = bpy.ops.sculpt.multires_detail_symmetrize_preview
    check(op.poll(), "native corrected symmetry operator poll")
    checkpoint("CALL corrected symmetry rehearsal")
    try:
        # The anchor expects op_undo_depth=0 and the terminal expects 1.
        # The explicit Python Undo boolean is needed for both native calls.
        result = op("EXEC_DEFAULT", undo_fixture, plane_origin=(0, 0, 0), plane_normal=(1, 0, 0),
                    positive_source=False, respect_mask=True,
                    base_surface=False, distance=0.1)
    except RuntimeError as exc:
        # The diagnostic intentionally reports RPT_ERROR on cancellation.
        # Only the host's exact native receipts can distinguish success.
        report["operator_error"] = str(exc)
        print("[BSE_SYM01_OPERATOR_ERROR]", str(exc), flush=True)
        result = {"CANCELLED"}
    if undo_fixture:
        undo_fixture_finish(result, logical_base)
        return
    if PHASE == "publish_recovery":
        check(result == {"CANCELLED"}, "quarantined corrected operator refusal")
        poisoned = ROOT / "quarantine_must_not_save.blend"
        try:
            save_result = bpy.ops.wm.save_as_mainfile(filepath=str(poisoned), copy=True)
        except RuntimeError as exc:
            report["save_error"] = str(exc)
            save_result = {"CANCELLED"}
        check(save_result == {"CANCELLED"} and not poisoned.exists(),
              "existing recovery quarantine blocks Save")
        report["recovery_save_refused"] = True
        return
    if publication:
        check(result == ({"FINISHED"} if PHASE == "publish" else {"CANCELLED"}),
              "fixture publication outcome")
        check(bounded_publication, "bounded Sculpt publication scope")
        observed = logical_snapshot("publication_result")
        check((observed != publication_base) if PHASE == "publish" else
              (observed == publication_base),
              "nonvacuous exact Sculpt publication or rollback bytes")
        finish(bpy.ops.object.mode_set(mode="OBJECT"), "leave Sculpt after publication")
        bpy.context.view_layer.update()
        obj = bpy.context.active_object
        check(layer_identity(obj) == original_layers, "persistent layer identity and strength")
        check(surface_digest(obj) == baseline, "Q09 Object fallback cage unchanged")
        if PHASE != "publish":
            check(metadata(obj) == before, "rollback restores layer metadata")
        finish(bpy.ops.object.mode_set(mode="SCULPT"), "reenter Sculpt after publication")
        check(logical_snapshot("publication_reentered") == observed,
              "mode roundtrip preserves exact master and derived Sculpt surface")
        report["publication_sculpt_exact"] = True
        report["object_evaluation_scope"] = "Q09_COARSE_FALLBACK_ONLY"
        if PHASE != "publish":
            return
        finish(bpy.ops.object.mode_set(mode="OBJECT"), "leave Sculpt before save")
        published = ROOT / "published.blend"
        os.environ.pop("BSE_SYM01_CORRECTED_SEED", None)
        finish(bpy.ops.wm.save_as_mainfile(filepath=str(published), copy=True), "save published fixture")
        finish(bpy.ops.wm.open_mainfile(filepath=str(published), load_ui=False), "reopen published fixture")
        obj = bpy.data.objects[OBJ]
        bpy.context.view_layer.objects.active = obj
        obj.select_set(True)
        check(layer_identity(obj) == original_layers and surface_digest(obj) == baseline,
              "reopened fixture keeps layer identity and Object fallback cage")
        finish(bpy.ops.object.mode_set(mode="SCULPT"), "enter Sculpt on reopened publication")
        check(logical_snapshot("publication_reopen") == observed,
              "reopened exact master and derived Sculpt surface")
        report["publication_sculpt_persistence_exact"] = True
        return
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
    elif PHASE in ("private", "original", "refused", "pending", "rebuild", "original_rebuild", "support", "boundary", "sparse", "seam_low", "seam_high", *PUBLICATION_FAULTS):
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
