"""Integrated Sculpt Extended tools and native feature configuration."""
import importlib.util
import os
import sys
from pathlib import Path
from . import titan_unified_profiles

_module = None

def register():
    global _module
    try:
        mode, conflicts = titan_unified_profiles.apply_requested_profile(os.environ)
        if conflicts:
            print("[TITAN_POLYPAINT_PROFILE] refused=" + mode + " conflicts=" + ",".join(conflicts))
        elif mode:
            print("[TITAN_POLYPAINT_PROFILE] configured=" + mode + " runtime_qualification=PENDING")
    except ValueError as exc:
        print("[TITAN_POLYPAINT_PROFILE] refused: " + str(exc))
    for name in (
        'BLENDER_SCULPT_LAYER_DELTA_SMOOTH',
        'BLENDER_SCULPT_COARSE_SMOOTH_REFERENCE_V01',
        'BLENDER_MULTIRES_SHARED_INDEX_V01',
        'BLENDER_SCULPT_DELTA_GRID_READ_V01',
        'BLENDER_SCULPT_DRAW_TRANSPORT_V01',
        'BLENDER_SCULPT_SYMMETRY_REFERENCE_V01',
        'BLENDER_SCULPT_MASK_REMESH_V01',
    ):
        os.environ.setdefault(name, '1')
    spec = importlib.util.spec_from_file_location(
        'sculpt_extended_integrated_tools',
        Path(__file__).with_name('symmetry_reference_preview_transition.py'))
    _module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = _module
    spec.loader.exec_module(_module)
    _module.register()

def unregister():
    global _module
    if _module is not None:
        _module.unregister()
        _module = None
