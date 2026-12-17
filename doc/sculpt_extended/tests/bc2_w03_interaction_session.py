"""R10.4 J5.3-D4: fail-closed, single-Blender-session interaction pilot.

This is a diagnostic runner, NOT an authorization of the 225-run matrix.
The pilot runs one *entire* domain configuration in a single Blender process.
Candidate flags are process-scoped and must be applied BEFORE launching Blender.
Different configurations require different processes; never pretend to toggle
native getenv-derived switches inside an already-running Blender process.

The current pilot deliberately supports only BASE (all candidate flags zero).
Enabling combined experimental flags requires individual qualification and
native route witnesses. No production code is modified.
"""
import argparse
import importlib.util
import json
import os
from pathlib import Path
import sys
import time
import traceback

ROOT = Path(__file__).resolve().parent
REGISTRY = json.loads((ROOT / "bc2_w03_flag_registry.json").read_text(encoding="utf-8"))
WORKLOADS = {
    "MULTIRES": ("bc2_w03_cache_startup_workload.py", "bc2_w03_mask_workload.py",
                 "pp07b_undo_probe.py", "bc2_w03_commit_workload.py"),
    "MESH": ("bc2_w03_compact_workload.py",),
    "SHAPEKEY": ("bc2_w03_cache_startup_workload.py", "bc2_w03_commit_workload.py",
                 "bc2_w03_shapekey_workload.py"),
}
# The same process and loaded .blend are shared; each workload returns a receipt.
# Some workloads deliberately mutate their fixture, so this is a destructive
# disposable-fixture pilot, not yet a parity/qualification test.
CASES = {
    "bc2_w03_cache_startup_workload.py": ("R01", "R02"),
    "bc2_w03_mask_workload.py": (None,),
    "pp07b_undo_probe.py": ("UNDO",),
    "bc2_w03_commit_workload.py": (None,),
    "bc2_w03_compact_workload.py": (None,),
    "bc2_w03_shapekey_workload.py": (None,),
}
OUTPUT = {
    "bc2_w03_cache_startup_workload.py": "workload.json",
    "bc2_w03_mask_workload.py": "mask_report.json",
    "pp07b_undo_probe.py": "UNDO_undo_report.json",
    "bc2_w03_commit_workload.py": "commit_report.json",
    "bc2_w03_compact_workload.py": "draw_report.json",
    "bc2_w03_shapekey_workload.py": "shape_report.json",
}

def expected_flags(domain):
    from bc2_w03_interaction_plan import GROUPS
    if domain not in GROUPS:
        raise ValueError("unknown domain")
    # Explicitly disable every registered candidate, including other domains.
    return sorted({flag for entry in REGISTRY["cases"].values() for flag in entry["flags"]})

# Native startup keys observed on build 28ef5e143fea; candidates remain independently checked.
NATIVE_STARTUP_KEYS = frozenset({
    "BLENDER_FACESETS_BRUSH_V05",
    "BLENDER_FACESETS_DENSE_V06D",
    "BLENDER_FACESETS_DISPLAY_V05",
    "BLENDER_FACESETS_GESTURES_RC5",
    "BLENDER_FACESETS_MESH_TRIAL_V06E",
    "BLENDER_FACESETS_NATIVE_HIDE_RC4",
    "BLENDER_FACESETS_QUAD_DISPLAY_V06C",
    "BLENDER_FACESETS_RC1",
    "BLENDER_FACESETS_TOOLS_RC10",
    "BLENDER_FACESETS_VISIBILITY_RC2",
    "BLENDER_MULTIRES_FACESETS_DRAW_V01",
    "BLENDER_MULTIRES_FACESETS_GESTURES_V03",
    "BLENDER_MULTIRES_FACESETS_VISIBILITY_V02",
    "BLENDER_MULTIRES_SHARED_INDEX_V01",
    "BLENDER_SCULPT_COARSE_SMOOTH_REFERENCE_V01",
    "BLENDER_SCULPT_COMMIT_BATCHED_FRAME_BUILD",
    "BLENDER_SCULPT_COMMIT_FRAME_CACHE",
    "BLENDER_SCULPT_COMMIT_FRAME_CACHE_GRIDS",
    "BLENDER_SCULPT_COMMIT_KEEP_CCG",
    "BLENDER_SCULPT_DELTA_GRID_READ_V01",
    "BLENDER_SCULPT_DETAIL_TRANSFER_V01",
    "BLENDER_SCULPT_DRAW_TRANSPORT_V01",
    "BLENDER_SCULPT_EMPTY_LAYER_SUBDIVIDE",
    "BLENDER_SCULPT_EXTENDED_NATIVE",
    "BLENDER_SCULPT_FAST_TANGENT_SOLVE",
    "BLENDER_SCULPT_LAYER_BAKE_BASE",
    "BLENDER_SCULPT_LAYER_CACHE_ADAPTIVE",
    "BLENDER_SCULPT_LAYER_DELTA_SMOOTH",
    "BLENDER_SCULPT_LAYER_READONLY_WEIGHT",
    "BLENDER_SCULPT_LAYER_REGION_V01",
    "BLENDER_SCULPT_LAYER_SUPPORT_CACHE",
    "BLENDER_SCULPT_LOCAL_COMMIT",
    "BLENDER_SCULPT_MASK_REMESH_V01",
    "BLENDER_SCULPT_POLYPAINT_BLUR_V01",
    "BLENDER_SCULPT_POLYPAINT_CPU",
    "BLENDER_SCULPT_POLYPAINT_L0_DRAW_V04D",
    "BLENDER_SCULPT_POLYPAINT_L0_TRACE",
    "BLENDER_SCULPT_POLYPAINT_LAZY_MASTER",
    "BLENDER_SCULPT_POLYPAINT_LOCAL_REDRAW_V3",
    "BLENDER_SCULPT_POLYPAINT_MULTI_ATTRIBUTE",
    "BLENDER_SCULPT_POLYPAINT_PARALLEL_V3",
    "BLENDER_SCULPT_POLYPAINT_PREPARED_V2",
    "BLENDER_SCULPT_POLYPAINT_UNDO_COPY_V3",
    "BLENDER_SCULPT_POLYPAINT_V04",
    "BLENDER_SCULPT_POLYPAINT_WORK_MB",
    "BLENDER_SCULPT_SUBDIVIDE_BASE_CACHE_MB_V03",
    "BLENDER_SCULPT_SUBDIVIDE_BASE_PHASE_V03",
    "BLENDER_SCULPT_SUBDIVIDE_COARSE_REUSE_V02",
    "BLENDER_SCULPT_SUBDIVIDE_COMBINED_V05",
    "BLENDER_SCULPT_SUBDIVIDE_COMPACT",
    "BLENDER_SCULPT_SUBDIVIDE_MASK_SCRATCH_V04",
    "BLENDER_SCULPT_SUBDIVIDE_MOVE_SCRATCH_V02",
    "BLENDER_SCULPT_SUBDIVIDE_PARALLEL_V01",
    "BLENDER_SCULPT_SUBDIVIDE_PREPARE_PARALLEL_V04",
    "BLENDER_SCULPT_SUBDIVIDE_PRESERVE_RETAINED",
    "BLENDER_SCULPT_SUBDIVIDE_REGIONAL_V03",
    "BLENDER_SCULPT_SUBDIVIDE_TOPOLOGY_V03",
    "BLENDER_SCULPT_SUBDIVIDE_WORKERS_V01",
    "BLENDER_SCULPT_SUBDIVIDE_ZERO_V01",
    "BLENDER_SCULPT_SYMMETRY_REFERENCE_V01",
    "BLENDER_SCULPT_VISIBLE_DIRECT_DELTA",
    "BLENDER_SCULPT_VISIBLE_INCREMENTAL",
    "BLENDER_SCULPT_WEIGHT_HOT_DELTA_CACHE",
    "BLENDER_SCULPT_WEIGHT_HOT_SKIP_STITCH",
    "FACESETS_RC1_AUTOCLOSE",
    "FACESETS_RC1_PREVIEW",
})

def validate_environment(domain):
    from bc2_w03_e2_coordinator import CANDIDATE_PREFIXES, CONTROLLED_KEYS
    candidate_keys = {k for k in os.environ if k.startswith(CANDIDATE_PREFIXES) or k in CONTROLLED_KEYS}
    # Unlisted experimental flags are forbidden, including a nonzero inherited flag.
    unknown = candidate_keys - set(expected_flags(domain)) - NATIVE_STARTUP_KEYS
    if unknown:
        raise ValueError("unexpected candidate flag keys: " + repr(sorted(unknown)))
    for flag in expected_flags(domain):
        if os.environ.get(flag) != "0":
            raise ValueError("BASE requires explicit zero flag: " + flag)
    return {k: os.environ[k] for k in sorted(candidate_keys | (NATIVE_STARTUP_KEYS & os.environ.keys()))}

def module_for(path, nonce):
    spec = importlib.util.spec_from_file_location("bc2_interaction_" + str(nonce), ROOT / path)
    if spec is None or spec.loader is None:
        raise RuntimeError("unloadable workload " + path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod

MAX_CYCLES = 5  # Initial screening only; endurance requires native qualification.

def validate_cycles(cycles):
    if type(cycles) is not int or not 1 <= cycles <= MAX_CYCLES:
        raise ValueError(f"cycles must be 1..{MAX_CYCLES}")
    return cycles

def run_domain(domain, output, cycles=1):
    import bpy
    if str(ROOT) not in sys.path:
        sys.path.insert(0, str(ROOT))
    if domain not in WORKLOADS:
        raise ValueError("unknown domain")
    validate_cycles(cycles)
    from bc2_w03_interaction_boundary import observe, compare
    startup_environment = validate_environment(domain)
    if domain == "MESH":
        os.environ["BC2_DRAW_DOMAIN"] = "MESH"
    output = Path(output).resolve()
    output.mkdir(parents=True, exist_ok=False)
    report = {
        "schema": "BC2-J5.3-D4-pilot-v1", "domain": domain,
        "mode": "BASE_SHARED_SESSION_DIAGNOSTIC", "source_pin": REGISTRY["source_pin"],
        "build": bpy.app.build_hash.decode(), "qualification": False,
        "same_process": os.getpid(), "status": "RUNNING", "steps": [],
        "cycles": cycles, "completed_cycles": 0,
        "native_route_witness": False, "geometry_parity": False,
        "release_allowed": False, "startup_environment": startup_environment,
    }
    target = output / "session_receipt.json"
    def save():
        temp = target.with_suffix(".json.tmp")
        temp.write_text(json.dumps(report, indent=2, allow_nan=False), encoding="utf-8")
        temp.replace(target)
    save()
    for idx, path in enumerate(WORKLOADS[domain] * cycles):
        cycle = idx // len(WORKLOADS[domain]) + 1
        cases = CASES[path]
        for case in cases:
            name = path.removesuffix(".py") + (("_" + case) if case else "")
            folder = output / ("%02d_" % len(report["steps"]) + name)
            start = time.perf_counter()
            step = {"name": name, "cycle": cycle, "status": "RUNNING", "pid": os.getpid(),
                    "output": str(folder), "qualification": False}
            report["steps"].append(step)
            save()
            try:
                step["before"] = observe(bpy)
                if len(report["steps"]) > 1:
                    previous = report["steps"][-2]["after"]
                    step["inter_step_continuity"] = previous == step["before"]
                    if not step["inter_step_continuity"]:
                        raise RuntimeError("unexplained resource change between workloads")
                else:
                    step["inter_step_continuity"] = None
                save()
                print(f"[BC2_D6] BEGIN cycle={cycle} step={len(report['steps'])-1} {name}", flush=True)
                module = module_for(path, len(report["steps"]))
                if path == "bc2_w03_cache_startup_workload.py":
                    result = module.execute_case(case, folder)
                elif path == "pp07b_undo_probe.py":
                    result = module.execute_case(folder, case)
                else:
                    result = module.execute_case(folder)
                step["workload_status"] = result.get("status")
                receipt_path = folder / OUTPUT[path]
                step["receipt_exists"] = receipt_path.is_file()
                if step["receipt_exists"]:
                    from bc2_w03_e2_coordinator import digest
                    step["receipt_sha256"] = digest(receipt_path)
                if not step["receipt_exists"] or result.get("status") not in ("COMPLETE_REVIEW_REQUIRED", "REVIEW_REQUIRED", "COMPLETE"):
                    raise RuntimeError("workload incomplete/failed: " + str(result.get("status")))
                step["environment_after"] = validate_environment(domain)
                if step["environment_after"] != startup_environment:
                    raise RuntimeError("controlled startup environment changed during workload")
                step["after"] = observe(bpy)
                step["boundary"] = compare(step["before"], step["after"])
                if step["boundary"]["errors"]:
                    raise RuntimeError("logical resource boundary mismatch")
                step["status"] = "COMPLETE_REVIEW_REQUIRED"
            except Exception:
                step["status"] = "FAIL"
                step["error"] = traceback.format_exc()
                report["status"] = "FAIL"
                step["elapsed_s"] = time.perf_counter() - start
                save()
                return report
            step["elapsed_s"] = time.perf_counter() - start
            print(f"[BC2_D6] END cycle={cycle} step={len(report['steps'])-1} {name}", flush=True)
            if idx % len(WORKLOADS[domain]) == len(WORKLOADS[domain])-1 and case == cases[-1]:
                report["completed_cycles"] = cycle
            save()
    report["status"] = "COMPLETE_REVIEW_REQUIRED"
    save()
    return report

def cli():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--domain", choices=tuple(WORKLOADS), required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--bc2-cycles", dest="cycles", type=int, choices=range(1, MAX_CYCLES+1), default=1)
    args = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else sys.argv[1:]
    a = p.parse_args(args)
    # Blender invokes this as a script. Executing a BASE pilot still requires
    # an explicit standalone launcher; without bpy, do not claim a native pass.
    import bpy
    def execute():
        try:
            result = run_domain(a.domain, a.output, a.cycles)
            if result["status"] != "COMPLETE_REVIEW_REQUIRED":
                print("[BC2_J53_D4] FAIL", flush=True)
                os._exit(1)
            print("[BC2_J53_D4] REVIEW_REQUIRED", flush=True)
        except Exception:
            traceback.print_exc()
            os._exit(1)
        bpy.ops.wm.quit_blender()
        return None
    bpy.app.timers.register(execute, first_interval=5.0)

if __name__ == "__main__":
    cli()
