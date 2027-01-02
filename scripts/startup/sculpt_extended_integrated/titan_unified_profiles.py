"""TITAN Unified CPU Polypaint profiles, derived from PP07 V11 / PP08 V12 launchers.

PP07_PARALLEL is the candidate startup default, pending runtime qualification.
No GPU or physical solver activation. A named profile is
applied only when all explicitly supplied constituent flags agree. Native
eligibility, ownership, budget and fallback checks remain authoritative.
"""
PROFILE_ENV = "BLENDER_TITAN_UNIFIED_POLYPAINT_PROFILE"
DEFAULT_PROFILE = "PP07_PARALLEL"
_FIXED = (
    "BLENDER_SCULPT_POLYPAINT_V04",
    "BLENDER_SCULPT_POLYPAINT_BLUR_V01",
    "BLENDER_SCULPT_POLYPAINT_MULTI_ATTRIBUTE",
    "BLENDER_SCULPT_POLYPAINT_CPU",
    "BLENDER_PP_FACTOR_STREAM_V01",
    "BLENDER_PP_DIRECT_GRID_V01",
    "BLENDER_PP_DELTA_RUN_V01",
    "BLENDER_PP_FACTOR_CACHE_V01",
    "BLENDER_PP_INTERIOR_NEIGHBORS_V01",
    "BLENDER_PP_DENSE_GRAPH_V01",
    "BLENDER_PP_PAGED_OWNER_V01",
    "BLENDER_PP_CONTIGUOUS_SOURCE_V01",
    "BLENDER_PP_REUSE_ADJACENCY_V01",
    "BLENDER_PP_GRAPH_SCRATCH_V01",
    "BLENDER_PP_GRAPH_DELTA_STREAM_V01",
    "BLENDER_PP_ADAPTIVE_OWNER_V01",
    "BLENDER_PP07_PAINT_DELTA_V01",
    "BLENDER_PP07_PARALLEL_PAINT_V01",
    "BLENDER_PP07_DIRECT_PROJECT_V01",
    "BLENDER_PP07B_GRID_PAINT_V01",
    "BLENDER_PP07B_PARALLEL_FACTORS_V01",
    "BLENDER_PP07B_PARALLEL_STAGE_V01",
    "BLENDER_PP07B_TIGHT_STAGE_V01",
    "BLENDER_PP07B_SPARSE_UNDO_V01",
    "BLENDER_PP07B_DIRTY_NODES_V01",
    "BLENDER_PP07C_ADAPTIVE_V01",
    "BLENDER_PP07C_FACTOR_GUARD_V01",
    "BLENDER_PP07C_DIRECT_VALUES_V01",
    "BLENDER_PP07C_SIMD_V01",
    "BLENDER_PP07D_FUSED_V01",
    "BLENDER_PP07D_WORKER_SCRATCH_V01",
)
_AUDIT = (
    "BLENDER_PP07_AUDIT_RING_V01",
    "BLENDER_PP07_AUDIT_SMEAR_V01",
    "BLENDER_PP07_AUDIT_COMPACT_GRAPH_V01",
    "BLENDER_PP07_AUDIT_GRAPH_PARALLEL_V01",
    "BLENDER_PP07_AUDIT_GRAPH_STAGE_V01",
)
_MODES = ("PP07_REFERENCE", "PP07_PARALLEL", "PP07_FULL", "PP08_REFERENCE", "PP08_STENCIL")

def desired_flags(mode):
    if mode not in _MODES:
        raise ValueError("Unknown TITAN Polypaint profile: " + mode)
    result = dict.fromkeys(_FIXED, "1")
    result["BLENDER_PP07_TOPOLOGY_V01"] = "0"
    full = mode in {"PP07_FULL", "PP08_REFERENCE", "PP08_STENCIL"}
    result.update({name: "1" if full else "0" for name in _AUDIT})
    if mode == "PP07_PARALLEL":
        result["BLENDER_PP07_AUDIT_GRAPH_PARALLEL_V01"] = "1"
    result["BLENDER_PP08_LOCAL_STENCIL_V01"] = "1" if mode == "PP08_STENCIL" else "0"
    # Isolate the measured groups; later experiments were not in these comparisons.
    for name in ("BLENDER_PP08_GI_V01", "BLENDER_PP08_PROTECTION_PROBE",
                 "BLENDER_PP09_V01", "BLENDER_PP10_SMEAR_PREPARED"):
        result[name] = "0"
    if mode.startswith("PP08_"):
        result["BLENDER_SCULPT_POLYPAINT_LAZY_MASTER"] = "1"
        result["BLENDER_SCULPT_POLYPAINT_WORK_MB"] = "512"
    return result

def resolve_requested_profile(environ):
    """Select a startup profile without mutating raw replay environments."""
    if PROFILE_ENV in environ:
        mode = environ[PROFILE_ENV]
        return (None, "disabled") if mode in ("", "OFF") else (mode, "explicit")
    # Historical replay scripts set constituent and experimental flags directly.
    # Even a compatible partial override must not acquire unrelated defaults.
    if any(name.startswith(("BLENDER_PP", "BLENDER_SCULPT_POLYPAINT_"))
           for name in environ):
        return None, "raw_environment"
    return DEFAULT_PROFILE, "candidate_default"


def apply_requested_profile(environ, selection=None):
    mode, _origin = (resolve_requested_profile(environ)
                     if selection is None else selection)
    if not mode:
        return None, ()
    wanted = desired_flags(mode)
    conflicts = tuple(name for name, value in wanted.items()
                      if name in environ and environ[name] != value)
    if conflicts:
        return mode, conflicts
    # Preflight complete before changing a single key. This is startup-only
    # configuration, not a transaction over concurrent environment writers.
    for name, value in wanted.items():
        environ.setdefault(name, value)
    return mode, ()
