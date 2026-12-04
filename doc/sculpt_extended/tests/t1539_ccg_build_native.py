# SPDX-License-Identifier: GPL-2.0-or-later
"""Small disposable UI fixture for the CCG construction fault boundary."""
import os
import sys
import traceback

import bpy


def run():
    try:
        if os.environ.get("T1539_AUDIT08_CCG_FIXTURE") != "1":
            raise RuntimeError("Explicit CCG fixture opt-in required")
        obj = bpy.context.active_object
        if bpy.data.filepath or obj is None or obj.type != "MESH" or obj.modifiers:
            raise RuntimeError("Expected unmodified factory mesh")
        modifier = obj.modifiers.new(name="Audit08 Multires", type="MULTIRES")
        for _ in range(2):
            if bpy.ops.object.multires_subdivide(modifier=modifier.name) != {"FINISHED"}:
                raise RuntimeError("Multires subdivision failed")
        modifier.sculpt_levels = modifier.total_levels
        bpy.context.view_layer.update()
        if bpy.ops.sculpt.multires_base_fingerprint(label="audit08_ccg_before") != {"FINISHED"}:
            raise RuntimeError("Baseline fingerprint failed")
        if bpy.ops.object.mode_set(mode="SCULPT") != {"FINISHED"}:
            raise RuntimeError("Cannot enter Sculpt Mode")
        if bpy.ops.sculpt.multires_base_fingerprint(label="audit08_ccg_after") != {"FINISHED"}:
            raise RuntimeError("Post-construction fingerprint failed")
        print("AUDIT08_CCG_FIXTURE_COMPLETE", flush=True)
        bpy.ops.wm.quit_blender()
    except Exception:
        traceback.print_exc()
        sys.stdout.flush()
        sys.stderr.flush()
        os._exit(1)
    return None


bpy.app.timers.register(run, first_interval=1.0)
