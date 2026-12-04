# SPDX-License-Identifier: GPL-2.0-or-later
"""Disposable factory scene, UI process only. No .blend saves."""
import bpy
import os
import sys
import traceback


def finished(result):
    if result != {"FINISHED"}:
        raise RuntimeError(f"Unexpected operator result: {result}")


def run():
    try:
        if os.environ.get("BLENDER_T1539_MEMFILE_LATE_FIXTURE") != "1":
            raise RuntimeError("Explicit fixture flag required")
        if bpy.data.filepath or bpy.context.mode != "OBJECT":
            raise RuntimeError("Use only --factory-startup in a new disposable process")
        cube = bpy.data.objects.get("Cube")
        if cube is None or any(o.modifiers for o in bpy.data.objects):
            raise RuntimeError("Expected factory scene without modifiers")
        bpy.context.preferences.edit.use_global_undo = True
        bpy.context.preferences.edit.undo_steps = 32
        bpy.context.preferences.edit.undo_memory_limit = 0

        def value():
            return bpy.data.objects["Cube"].location.x

        def push(x, label):
            bpy.data.objects["Cube"].location.x = x
            bpy.context.view_layer.update()
            finished(bpy.ops.ed.undo_push(message=label))

        push(1.0, "T1539 A")
        push(2.0, "T1539 B")
        push(3.0, "T1539 C")
        finished(bpy.ops.ed.undo())
        if value() != 2.0 or not bpy.ops.ed.redo.poll():
            raise RuntimeError("No exact active B/redo C state")
        finished(bpy.ops.ed.undo_push(message="T1539_LATE_MEMFILE_REFUSAL_PROBE"))
        if value() != 2.0 or not bpy.ops.ed.redo.poll():
            raise RuntimeError("Failed push changed active scene or redo availability")
        finished(bpy.ops.ed.redo())
        if value() != 3.0:
            raise RuntimeError("Redo C lost")
        finished(bpy.ops.ed.undo())
        if value() != 2.0:
            raise RuntimeError("Undo B lost")
        push(4.0, "T1539 D")
        if bpy.ops.ed.redo.poll():
            raise RuntimeError("Successful branch did not retire old redo")
        finished(bpy.ops.ed.undo())
        if value() != 2.0:
            raise RuntimeError("New branch undo mismatch")
        finished(bpy.ops.ed.redo())
        if value() != 4.0:
            raise RuntimeError("New branch redo mismatch")
        # At tail, old pre-limit would remove history even if encoding fails.
        # Keep at least four entries so the old limit would actually trim.
        push(5.0, "T1539 E")
        push(6.0, "T1539 F")
        bpy.context.preferences.edit.undo_steps = 2
        bpy.context.preferences.edit.undo_memory_limit = 1
        finished(bpy.ops.ed.undo_push(message="T1539_LATE_MEMFILE_LIMIT_PROBE"))
        if value() != 6.0:
            raise RuntimeError("Late limit refusal changed scene")
        # Successful publication may now prune history. Disable byte cap
        # for deterministic step-count testing, retain the two-step cap.
        bpy.context.preferences.edit.undo_memory_limit = 0
        push(7.0, "T1539 G")
        finished(bpy.ops.ed.undo())
        if value() != 6.0:
            raise RuntimeError("Post-limit undo F mismatch")
        finished(bpy.ops.ed.undo())
        if value() != 5.0:
            raise RuntimeError("Post-limit undo E mismatch")
        if bpy.ops.ed.undo.poll():
            raise RuntimeError("Step limit did not prune earlier history")
        finished(bpy.ops.ed.redo())
        if value() != 6.0:
            raise RuntimeError("Post-limit redo F mismatch")
        finished(bpy.ops.ed.redo())
        if value() != 7.0:
            raise RuntimeError("Post-limit redo G mismatch")
        print("T1539_MEMFILE_LATE_NATIVE_COMPLETE", flush=True)
        sys.stdout.flush()
        sys.stderr.flush()
        os._exit(0)
    except Exception:
        traceback.print_exc()
        sys.stdout.flush()
        sys.stderr.flush()
        os._exit(1)


bpy.app.timers.register(run, first_interval=1.0)
