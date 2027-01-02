"""Integrated Sculpt Extended tools and native feature configuration."""
import importlib.util
import os
import sys
from pathlib import Path
from . import titan_unified_profiles

_module = None

# Historical defaults; configuration is not evidence of native execution.
_BASELINE_FLAGS = (
    'BLENDER_SCULPT_LAYER_DELTA_SMOOTH',
    'BLENDER_SCULPT_COARSE_SMOOTH_REFERENCE_V01',
    'BLENDER_MULTIRES_SHARED_INDEX_V01',
    'BLENDER_SCULPT_DELTA_GRID_READ_V01',
    'BLENDER_SCULPT_DRAW_TRANSPORT_V01',
    'BLENDER_SCULPT_SYMMETRY_REFERENCE_V01',
    'BLENDER_SCULPT_MASK_REMESH_V01',
)


def activation_snapshot():
    """Read requested configuration without modifying environment or native state."""
    mode = os.environ.get(titan_unified_profiles.PROFILE_ENV, "PP07_PARALLEL")
    if mode == "OFF":
        mode = ""
    flags = {name: os.environ.get(name) for name in _BASELINE_FLAGS}
    conflicts = ()
    if mode:
        try:
            wanted = titan_unified_profiles.desired_flags(mode)
            flags.update({name: os.environ.get(name) for name in wanted})
            conflicts = tuple(name for name, value in wanted.items()
                              if flags[name] != value)
        except ValueError:
            conflicts = ("unknown_profile",)
    return {"requested_profile": mode, "flags": flags,
            "profile_mismatches": conflicts, "native_execution": "UNVERIFIED"}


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
    for name in _BASELINE_FLAGS:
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
