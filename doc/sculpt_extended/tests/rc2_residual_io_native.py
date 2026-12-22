"""Disposable Q07E3d Blender background test. Never save an input file."""
import json
import os
from pathlib import Path
import bpy

ROOT = Path(os.environ["BSE_RC2_IO_ROOT"]).resolve()
PHASE = os.environ["BSE_RC2_IO_PHASE"]
MARK = "RC2_RESIDUAL_IO_FIXTURE"
LAYER = "RC2_RESIDUAL_IO_LAYER"
COPY = "RC2_RESIDUAL_IO_COPY"
SOURCE = "RC2_RESIDUAL_IO_SOURCE"
report = {"phase": PHASE, "result": "INCOMPLETE", "checks": []}

def checkpoint(label):
    # Flush before native calls so an access violation still leaves the last
    # attempted operation and all previously completed checks on disk.
    report["checkpoint"] = label
    print("[RC2_RESIDUAL_IO_CHECKPOINT]", PHASE, label, flush=True)
    (ROOT / (PHASE + ".json")).write_text(json.dumps(report, indent=2), encoding="utf-8")

def check(value, label):
    if not value:
        raise RuntimeError(label)
    report["checks"].append(label)
    checkpoint("PASS " + label)

def finish(result, label):
    check("FINISHED" in result, label)

def modifier(obj):
    m = obj.modifiers.get(MARK)
    if m is None:
        m = next((m for m in obj.modifiers if m.type == "MULTIRES"), None)
    if m is None:
        raise RuntimeError("Missing modifier")
    return m

def layer_state(m):
    return [(x.name, x.sculpt_uid, x.residual_stage_count) for x in m.sculpt_layers]

def marker(obj):
    return modifier(obj).sculpt_layers[LAYER]

def save(name):
    path = ROOT / name
    check(not path.exists(), "new output " + name)
    checkpoint("CALL save " + name)
    finish(bpy.ops.wm.save_as_mainfile(filepath=str(path), copy=True), "save " + name)

def active():
    obj = bpy.context.active_object
    if obj is None or obj.type != "MESH":
        raise RuntimeError("Missing active mesh")
    return obj

def set_active(obj):
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)

def layer_op(name, **kwargs):
    op = getattr(bpy.ops.sculpt, name)
    if not op.poll() and active().mode != "SCULPT":
        finish(bpy.ops.object.mode_set(mode="SCULPT"), "enter Sculpt for " + name)
    check(op.poll(), name + " poll")
    checkpoint("CALL " + name)
    finish(op("EXEC_DEFAULT", **kwargs), name)
    bpy.context.view_layer.update()

def prepare():
    obj = active()
    m = modifier(obj)
    before = layer_state(m)
    if os.environ.get("BSE_RC2_HIGH_INTERN_FIXTURE") == "1":
        # High qualification accepts an already identified, uncorrected fixture.
        # Keep the historical zero-UID migration oracle strict in all other lanes.
        positive = [uid for _, uid, _ in before if uid > 0]
        report["input_layers"] = before
        check(len(before) >= 1 and all(uid >= 0 and n == 0 for _, uid, n in before)
              and len(positive) == len(set(positive)),
              "High fixture has unique positive or legacy zero UIDs and no staging")
    else:
        check(len(before) >= 1 and all(uid == 0 and n == 0 for _, uid, n in before),
              "legacy fixture has zero UID and no staging")
    if obj.mode != "OBJECT":
        finish(bpy.ops.object.mode_set(mode="OBJECT"), "object mode")
    obj.name = SOURCE
    m.name = MARK
    m.active_sculpt_layer_index = len(m.sculpt_layers) - 1
    layer_op("multires_layer_duplicate")
    obj = active()
    m = modifier(obj)
    uid = m.sculpt_layers[m.active_sculpt_layer_index].sculpt_uid
    check(uid > 0 and uid not in [old_uid for _, old_uid, _ in before] and
          len(m.sculpt_layers) == len(before) + 1, "duplicate gets fresh UID")
    m.sculpt_layers[m.active_sculpt_layer_index].name = LAYER
    check(m.sculpt_layers[LAYER].sculpt_uid == uid, "rename retains UID")
    layer_op("multires_layer_add")
    m = modifier(active())
    second = m.sculpt_layers[m.active_sculpt_layer_index].sculpt_uid
    check(second > uid, "add allocates higher UID")
    layer_op("multires_layer_delete")
    m = modifier(active())
    check(second not in [x.sculpt_uid for x in m.sculpt_layers], "delete removes UID")
    layer_op("multires_layer_add")
    m = modifier(active())
    third = m.sculpt_layers[m.active_sculpt_layer_index].sculpt_uid
    check(third > second, "deleted UID not reused")
    layer_op("multires_layer_delete")
    obj = active()
    m = modifier(obj)
    index = list(m.sculpt_layers.keys()).index(LAYER)
    m.active_sculpt_layer_index = index
    # RNA enum identifiers are obtained from the real operator definition.
    op = bpy.ops.sculpt.multires_layer_move
    enum = op.get_rna_type().properties["direction"].enum_items
    direction = next((x.identifier for x in enum if x.value == -1), None)
    check(direction is not None, "move-up enum")
    layer_op("multires_layer_move", direction=direction)
    m = modifier(active())
    check(m.sculpt_layers[LAYER].sculpt_uid == uid and
          list(m.sculpt_layers.keys()).index(LAYER) != index, "move retains UID")
    if active().mode != "OBJECT":
        finish(bpy.ops.object.mode_set(mode="OBJECT"), "leave Sculpt")
    report["uid"] = uid
    report["layers"] = layer_state(modifier(active()))
    save("prepared.blend")

def seed():
    obj = bpy.data.objects[SOURCE]
    check(marker(obj).residual_stage_count == 1, "native seed present")
    uid = marker(obj).sculpt_uid
    check(uid > 0, "positive UID on seed")
    # Real ID copy invokes native modifier deep-copy, not a shallow RNA reference.
    copy = obj.copy()
    copy.data = obj.data.copy()
    copy.name = COPY
    bpy.context.collection.objects.link(copy)
    check(marker(copy).sculpt_uid == uid and marker(copy).residual_stage_count == 1,
          "copied modifier identity and staging")
    report["uid"] = uid
    report["layers"] = layer_state(modifier(obj))
    report["copy_layers"] = layer_state(modifier(copy))
    check(report["layers"] == report["copy_layers"], "copy layer metadata parity")
    save("staged.blend")

def reopen():
    obj, copy = bpy.data.objects[SOURCE], bpy.data.objects[COPY]
    report["layers"] = layer_state(modifier(obj))
    report["copy_layers"] = layer_state(modifier(copy))
    check(report["layers"] == report["copy_layers"], "reopened source/copy parity")
    check(marker(obj).residual_stage_count == marker(copy).residual_stage_count == 1,
          "reopened nonempty staged storage")
    report["uid"] = marker(obj).sculpt_uid
    check(report["uid"] > 0, "reopened identity")
    # Remove the source owner and save only the independent copy.
    bpy.data.objects.remove(obj, do_unlink=True)
    check(marker(bpy.data.objects[COPY]).residual_stage_count == 1,
          "copy survives source destruction")
    save("copy_only.blend")

def undo():
    obj = bpy.data.objects[COPY]
    set_active(obj)
    uid = marker(obj).sculpt_uid
    original = layer_state(modifier(obj))
    check(uid > 0 and marker(obj).residual_stage_count == 1, "copy-only reopened")
    bpy.context.preferences.edit.use_global_undo = True
    finish(bpy.ops.ed.undo_push(message="RC2 IO baseline"), "memfile baseline")
    # Object name changes do not touch layer data but require native memfile restore.
    obj.name = COPY + "_RENAMED"
    finish(bpy.ops.ed.undo_push(message="RC2 IO rename"), "memfile edited")
    checkpoint("CALL memfile undo")
    finish(bpy.ops.ed.undo(), "memfile undo")
    check(COPY in bpy.data.objects and COPY + "_RENAMED" not in bpy.data.objects,
          "undo actually restored object name")
    check(layer_state(modifier(bpy.data.objects[COPY])) == original, "undo layer parity")
    checkpoint("CALL memfile redo")
    finish(bpy.ops.ed.redo(), "memfile redo")
    check(COPY + "_RENAMED" in bpy.data.objects and COPY not in bpy.data.objects,
          "redo actually restored edited state")
    check(layer_state(modifier(bpy.data.objects[COPY + "_RENAMED"])) == original,
          "redo layer parity")
    report["uid"] = uid
    report["layers"] = original
    save("redo.blend")

def q09_prepare():
    obj = bpy.data.objects[SOURCE]
    set_active(obj)
    m = modifier(obj)
    m.sculpt_layers[LAYER].name = "RC2_Q09_PREVIOUS"
    layer_op("multires_layer_add")
    m = modifier(active())
    fresh = m.sculpt_layers[m.active_sculpt_layer_index]
    fresh.name = LAYER
    check(fresh.sculpt_uid > 0 and fresh.residual_stage_count == 0,
          "Q09 fresh implicit layer")
    check(m.sculpt_levels == m.total_levels and m.total_levels >= 3, "Q09 exact level")
    if active().mode != "OBJECT":
        finish(bpy.ops.object.mode_set(mode="OBJECT"), "Q09 leave Sculpt")
    report["uid"] = marker(active()).sculpt_uid
    modifier(active()).name = "RC2_Q09_CORRECTED_FIXTURE"
    if os.environ.get("BSE_RC2_CHANNELS") == "1":
        # Actual named mesh color attributes, with distinct HR masters.
        for name in ("RC2_CHANNEL_A", "RC2_CHANNEL_B"):
            active().data.color_attributes.new(name=name, type="FLOAT_COLOR", domain="POINT")
        channels(True)
    save("q09_prepared.blend")


def q09_evaluate(seed):
    obj = bpy.data.objects[SOURCE]
    set_active(obj)
    check(marker(obj).residual_stage_count == 1, "Q09 native master record present")
    report["uid"] = marker(obj).sculpt_uid
    if obj.mode != "SCULPT":
        checkpoint("CALL Q09 enter Sculpt")
        finish(bpy.ops.object.mode_set(mode="SCULPT"), "Q09 enter Sculpt")
    check(active().mode == "SCULPT", "Q09 Sculpt context")
    checkpoint("CALL Q09 depsgraph evaluation")
    bpy.context.view_layer.update()
    active().evaluated_get(bpy.context.evaluated_depsgraph_get())
    check(marker(active()).residual_stage_count == 1, "Q09 original master retained")
    if seed:
        # Keep the actual corrected Sculpt evaluation in the saved file.
        save("q09_published.blend")


def channels(seed=False):
    if os.environ.get("BSE_RC2_CHANNELS") != "1":
        return
    op = bpy.ops.sculpt.multires_rc2_channels_probe
    check(op.poll(), "materialized channel probe poll")
    checkpoint("CALL materialized channel seed" if seed else "CALL persistent channel snapshot")
    finish(op(seed=seed), "materialized channel seed" if seed else "persistent channel snapshot")


def clean_rebuild():
    if os.environ.get("BSE_RC2_CLEAN_REBUILD") != "1":
        return
    op = bpy.ops.sculpt.multires_rc2_clean_rebuild_probe
    check(op.poll(), "clean rebuild poll")
    checkpoint("CALL corrected clean rebuild")
    finish(op(), "corrected clean rebuild")
    check(active().mode == "SCULPT", "rebuilt Sculpt context")


try:
    check(bpy.app.background, "background disposable probe")
    check(ROOT.is_dir(), "probe output root")
    if PHASE == "prepare":
        prepare()
    elif PHASE == "seed":
        seed()
    elif PHASE == "reopen":
        reopen()
    elif PHASE == "undo":
        undo()
    elif PHASE == "q09_prepare":
        q09_prepare()
    elif PHASE == "q09_seed":
        q09_evaluate(True)
    elif PHASE == "q09_reopen":
        q09_evaluate(False)
        clean_rebuild()
    elif PHASE in ("q09_import", "q09_import_reopen", "q09_import_rollback"):
        obj = bpy.data.objects[SOURCE]
        set_active(obj)
        report["uid"] = marker(obj).sculpt_uid
        check(report["uid"] == int(os.environ["BSE_RC2_CARRY_UID"]), "carry owner identity")
        expected_count = int(os.environ["BSE_RC2_CARRY_LOW_COUNT"])
        check(marker(obj).residual_stage_count == expected_count, "carry original master Low count")
        if obj.mode != "SCULPT":
            finish(bpy.ops.object.mode_set(mode="SCULPT"), "carry enter Sculpt")
        check(active().mode == "SCULPT", "carry Sculpt context")
        checkpoint("CALL carry depsgraph evaluation")
        bpy.context.view_layer.update()
        active().evaluated_get(bpy.context.evaluated_depsgraph_get())
        check(marker(active()).residual_stage_count == expected_count, "carry master retained")
        if PHASE == "q09_import":
            save("carry_published.blend")
        elif PHASE == "q09_import_reopen":
            clean_rebuild()
    elif PHASE == "q09_pending":
        q09_evaluate(False)
        case = int(os.environ["BSE_RC2_PENDING_CASE"])
        report["case"] = case
        op = bpy.ops.sculpt.multires_rc2_pending_probe
        check(op.poll(), "Q09 pending probe poll")
        checkpoint("CALL Q09 pending probe")
        finish(op(test_case=case), "Q09 pending guard and master witness")
        if case in (0,1,3,4) and os.environ.get("BSE_RC2_ORIGINAL_REHEARSAL") == "1":
            rehearsal=bpy.ops.sculpt.multires_rc2_original_rehearsal
            check(rehearsal.poll(), "original exchange rehearsal poll")
            publish=os.environ.get("BSE_RC2_LIVE_PUBLISH")=="1"
            checkpoint("CALL original publication" if publish else "CALL original exchange rehearsal")
            finish(rehearsal(publish=publish), "original commit and rebuild" if publish else "original exchange and restore")
            if publish:
                save("live_published.blend")
        # Only the isolated committed lane can save; all other pending
        # processes still forbid save, update, mode exit and Undo.
    else:
        raise RuntimeError("unknown phase")
    if PHASE in ("q09_seed", "q09_reopen", "q09_pending", "q09_import",
                 "q09_import_rollback", "q09_import_reopen"):
        channels()
    report["result"] = "PASS"
except Exception as exc:
    report["error"] = repr(exc)
    raise
finally:
    (ROOT / (PHASE + ".json")).write_text(json.dumps(report, indent=2), encoding="utf-8")
