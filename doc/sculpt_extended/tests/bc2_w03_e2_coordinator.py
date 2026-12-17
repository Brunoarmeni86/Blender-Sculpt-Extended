#!/usr/bin/env python3
"""BC2 W03-E2: safe, opt-in orchestration; NOT a release qualification runner.

Historical PERF01/F20 and PP07 audit V11 MUST NOT be launched here:
their original campaigns may force experimental solver/paint options.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
from bc2_w03_telemetry import wait_sampled
import platform
import signal
import subprocess
import sys
import time
from bc2_w03_e5_log_probe import compare as compare_logs

SCHEMA = "BC2-W03-E5-v1"
CACHE_FLAGS = {"R01": "BLENDER_SCULPT_WEIGHT_MULTI_CACHE", "R02": "BLENDER_MULTIRES_STARTUP_REUSE"}
REGISTRY = json.loads(Path(__file__).with_name("bc2_w03_flag_registry.json").read_text(encoding="utf-8"))
ALL_CASES = ("R00", *REGISTRY["cases"], "R07", "R10")
DEFAULT_CASES = ("R00", "R03", "R06")
RUNNERS = {
    **{k: "bc2_w03_cache_startup_workload.py" for k in CACHE_FLAGS},
    "R03": "multires_mask_transition_probe.py",
    "R06": "pp07b_undo_probe.py",
}
# Controls not independently qualified are NEVER switched on by this runner.
# Restrict process environment rather than inheriting experimental overrides.
CANDIDATE_PREFIXES = ("BLENDER_PP", "BLENDER_FACESETS_", "FACESETS_", "BLENDER_MULTIRES_", "BLENDER_SCULPT_",
                      "BLENDER_LAYER_", "BLENDER_DRAW_", "BLENDER_OSD_", "BLENDER_SHAPEKEY_", "BLENDER_T1539_")
CONTROLLED_KEYS = {
    "BLENDER_MULTIRES_MASK_DIRECT_V01", "BLENDER_PP07B_SPARSE_UNDO_V01",
    "BLENDER_SCULPT_V4_COMPACT", "BLENDER_SCULPT_V4_COMPACT_HALO",
    "BLENDER_SCULPT_V4_COMPACT_AVOID_DUPLICATE",
}
def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()

def write_json(path, data):
    path = Path(path)
    tmp = path.with_suffix(path.suffix + ".tmp")
    tmp.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    tmp.replace(path)

def clean_env():
    env = dict(os.environ)
    suppressed = {}
    for key in list(env):
        if key.startswith(CANDIDATE_PREFIXES) or key in CONTROLLED_KEYS:
            suppressed[key] = env.pop(key)
    return env, suppressed

def terminate_tree(proc):
    if proc.poll() is not None:
        return
    if os.name == "nt":
        subprocess.run(["taskkill", "/F", "/T", "/PID", str(proc.pid)],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=False)
    else:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
    try:
        proc.wait(timeout=10)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()

def run_one(case, args, folder, executable, fixture, variant="BASE"):
    if variant not in ("BASE", "OFF", "ON") or (variant != "BASE" and case not in ("R06", *CACHE_FLAGS)):
        raise ValueError("unapproved variant")
    runner = Path(__file__).with_name(RUNNERS[case]).resolve()
    if not runner.is_file():
        return {"case": case, "status": "UNSUPPORTED", "reason": "historical runner missing locally"}
    if case in ("R06", *CACHE_FLAGS) and fixture is None:
        return {"case": case, "status": "UNSUPPORTED", "reason": "--fixture required"}
    env, suppressed = clean_env()
    # Do NOT turn experimental candidates on here. Qualification needs explicit
    # compatibility review and a separate campaign with paired ON/OFF processes.
    if case in CACHE_FLAGS:
        env.update(BC2_WORKLOAD_OUT=str(folder), BC2_WORKLOAD_CASE=case)
        env[CACHE_FLAGS[case]] = "1" if variant == "ON" else "0"
    elif case == "R03":
        env["SCULPT_MASK_TRANSITION_PROBE"] = str(folder)
    elif case == "R06":
        env["PP_OUT"] = str(folder)
        env["PP_RUN"] = variant
        env["BLENDER_PP07B_SPARSE_UNDO_V01"] = "1" if variant == "ON" else "0"
    cmd = [str(executable), "--factory-startup"]
    if fixture is not None and case in ("R06", *CACHE_FLAGS):
        cmd.append(str(fixture))
    cmd += ["--python-exit-code", "1", "--python", str(runner)]
    record = {
        "case": case, "variant": variant, "status": "PLANNED" if not args.execute else "RUNNING",
        "qualification": False, "command": cmd, "candidate_override": "NO_PROMOTION",
        "runner_sha256": digest(runner), "executable_sha256": digest(executable),
        "fixture_sha256": digest(fixture) if case in ("R06", *CACHE_FLAGS) and fixture else None,
        "controlled_environment": {k: v for k, v in env.items()
                                   if k.startswith(CANDIDATE_PREFIXES) or k in CONTROLLED_KEYS
                                   or k.startswith("BC2_WORKLOAD_") or k in ("PP_RUN", "PP_OUT", "SCULPT_MASK_TRANSITION_PROBE")},
        "scrubbed_environment_keys": sorted(suppressed),
    }
    if not args.execute:
        return record
    folder.mkdir(parents=True, exist_ok=False)
    with (folder / "stdout.log").open("wb") as stdout, (folder / "stderr.log").open("wb") as stderr:
        kwargs = {"start_new_session": True} if os.name != "nt" else {
            "creationflags": getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0)}
        proc = subprocess.Popen(cmd, cwd=str(folder), env=env, stdout=stdout, stderr=stderr, **kwargs)
        started = time.monotonic()
        deadline = started + args.timeout
        peak_rss = None
        try:
            import psutil
        except ImportError:
            psutil = None
        timed_out = False
        while proc.poll() is None:
            if time.monotonic() >= deadline:
                timed_out = True
                terminate_tree(proc)
                break
            if psutil is not None:
                try:
                    p = psutil.Process(proc.pid)
                    mem = p.memory_info().rss
                    peak_rss = max(peak_rss or 0, mem)
                except (psutil.Error, OSError):
                    pass
            time.sleep(0.25)
        record["exit_code"] = proc.wait()
        record["elapsed_seconds"] = time.monotonic() - started
        record["timed_out"] = timed_out
        record["peak_rss_sampled_bytes"] = peak_rss
        record["memory_monitor"] = "psutil_optional" if psutil is not None else "UNAVAILABLE"
    if timed_out:
        record["status"] = "TIMEOUT"
    elif record["exit_code"] != 0:
        record["status"] = "FAIL"
    elif case == "R03":
        # PASS.txt is only an operation marker; hashes are in logs and unparsed.
        record["status"] = ("REVIEW_REQUIRED" if (folder / "PASS.txt").is_file()
                            else "INCOMPLETE")
    elif case in CACHE_FLAGS:
        try:
            payload = json.loads((folder / "workload.json").read_text(encoding="utf-8"))
            record["probe_report"] = payload
            record["native_log_lines"] = [line for name in ("stdout.log", "stderr.log")
                                          for line in (folder / name).read_text(encoding="utf-8", errors="replace").splitlines()
                                          if "[LAYER_WEIGHT_MULTI_V01]" in line or "[MULTIRES_STARTUP_REUSE_V02]" in line]
            record["status"] = "REVIEW_REQUIRED" if payload.get("status") == "COMPLETE_REVIEW_REQUIRED" else "FAIL"
        except (ValueError, OSError):
            record["status"] = "INCOMPLETE"
    elif case == "R06":
        report = folder / (variant + "_undo_report.json")
        if report.is_file():
            try:
                payload = json.loads(report.read_text(encoding="utf-8"))
                record["status"] = ("REVIEW_REQUIRED" if payload.get("status") == "COMPLETE"
                                    else "INCOMPLETE")
                record["probe_report"] = payload
            except (ValueError, OSError):
                record["status"] = "INCOMPLETE"
        else:
            record["status"] = "INCOMPLETE"
    return record

FINGERPRINT_KEYS = ("colors_hash", "base_color_hash", "positions_hash", "mask_hash",
                    "face_sets_hash", "layer_hash", "protection_hash", "present", "sample_count")
PHASES = ("before", "first", "second", "undone", "redone")

def compare_undo_pair(off, on):
    """Compare exact native snapshots; never grant production qualification."""
    if any(row.get("status") != "REVIEW_REQUIRED" for row in (off, on)):
        return {"status": "INCOMPLETE", "qualification": False}
    for key in ("runner_sha256", "executable_sha256", "fixture_sha256"):
        if not off.get(key) or off.get(key) != on.get(key):
            return {"status": "INCOMPLETE", "reason": key, "qualification": False}
    a, b = off.get("probe_report", {}), on.get("probe_report", {})
    if not a.get("build") or a.get("build") != b.get("build"):
        return {"status": "INCOMPLETE", "reason": "build", "qualification": False}
    mismatches = []
    for label, payload in (("OFF", a), ("ON", b)):
        for phase in PHASES:
            row = payload.get(phase)
            if not isinstance(row, dict) or any(k not in row or row[k] is None for k in FINGERPRINT_KEYS):
                return {"status": "INCOMPLETE", "reason": label + ":" + phase, "qualification": False}
        if any(payload["first"][k] != payload["undone"][k] or payload["second"][k] != payload["redone"][k] for k in FINGERPRINT_KEYS):
            mismatches.append(label + ":undo_redo")
        if (payload["before"]["colors_hash"] == payload["first"]["colors_hash"] or
                payload["first"]["colors_hash"] == payload["second"]["colors_hash"]):
            mismatches.append(label + ":stroke_not_exercised")
    for phase in PHASES:
        for key in FINGERPRINT_KEYS:
            if a[phase][key] != b[phase][key]:
                mismatches.append(phase + ":" + key)
    return {"status": "FAIL" if mismatches else "EXACT_REVIEW_REQUIRED",
            "mismatches": mismatches, "qualification": False}

def compare_cache_pair(case, off, on):
    result = {"status": "INCOMPLETE", "qualification": False}
    if any(r.get("status") != "REVIEW_REQUIRED" for r in (off, on)):
        return result
    if any(not off.get(k) or off[k] != on.get(k) for k in
           ("runner_sha256", "executable_sha256", "fixture_sha256")):
        return result
    expected = ([f"W{c}_{i}_{p}" for c in range(3) for i in range(3)
                 for p in ("change", "restore")] if case == "R01" else
                [f"ENTRY_{i}" for i in range(5)])
    a, b = [r["probe_report"].get("steps", []) for r in (off, on)]
    if any([x.get("label") for x in rows] != expected for rows in (a, b)):
        return result
    if any(not isinstance(x.get("state"), dict) or not x["state"] for rows in (a,b) for x in rows):
        return result
    result["status"] = "REVIEW_REQUIRED" if all(x["state"] == y["state"] for x,y in zip(a,b)) else "FAIL"
    result["diagnostics"] = compare_logs(case, off.get("native_log_lines", []), on.get("native_log_lines", []))
    if result["diagnostics"]["status"] == "FAIL":
        result["status"] = "FAIL"
    elif result["status"] != "FAIL" and result["diagnostics"]["status"] != "REVIEW_REQUIRED":
        result["status"] = "INCOMPLETE"
    result["route_witness_verified"] = False
    return result

def mask_matrix(args, out, executable, fixture):
    """Four fresh processes, one immutable fixture; diagnostic only."""
    if fixture is None:
        return {"case": "MASK_MATRIX", "status": "UNSUPPORTED", "qualification": False}
    runner = Path(__file__).with_name("bc2_w03_mask_workload.py").resolve()
    if not runner.is_file():
        return {"case": "MASK_MATRIX", "status": "UNSUPPORTED", "qualification": False}
    rows = []
    for name, direct, parallel in (("CONTROL", "0", "0"), ("R03", "1", "0"),
                                   ("R04", "0", "1"), ("R05", "1", "1")):
        folder = out / ("MASK_" + name)
        env, suppressed = clean_env()
        env.update(BC2_MASK_OUT=str(folder), BLENDER_MULTIRES_MASK_DIRECT_V01=direct,
                   BLENDER_MULTIRES_MASK_PARALLEL_INIT_V01=parallel)
        cmd = [str(executable), "--factory-startup", "--disable-autoexec", str(fixture),
               "--python-exit-code", "1", "--python", str(runner)]
        row = {"case": name, "status": "PLANNED", "command": cmd,
               "direct": direct, "parallel": parallel, "qualification": False,
               "runner_sha256": digest(runner), "fixture_sha256": digest(fixture),
               "executable_sha256": digest(executable)}
        rows.append(row)
        if not args.execute:
            continue
        folder.mkdir()
        with (folder / "stdout.log").open("wb") as stdout, (folder / "stderr.log").open("wb") as stderr:
            kwargs = {"start_new_session": True} if os.name != "nt" else {
                "creationflags": getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0)}
            proc = subprocess.Popen(cmd, cwd=str(folder), env=env, stdout=stdout, stderr=stderr, **kwargs)
            try:
                row["exit_code"] = wait_sampled(proc,args.timeout,folder/"telemetry.jsonl")
            except subprocess.TimeoutExpired:
                terminate_tree(proc)
                row["status"] = "TIMEOUT"
                continue
        try:
            row["report"] = json.loads((folder / "mask_report.json").read_text(encoding="utf-8"))
            row["status"] = "REVIEW_REQUIRED" if row["exit_code"] == 0 and row["report"].get("status") == "COMPLETE_REVIEW_REQUIRED" else "FAIL"
        except (ValueError, OSError):
            row["status"] = "INCOMPLETE"
    status = "PLANNED"
    if args.execute:
        status = "INCOMPLETE"
        if all(r["status"] == "REVIEW_REQUIRED" for r in rows):
            base = rows[0]["report"]
            phases = ("FIRST_TOUCH", "BEFORE", "FIRST", "SECOND", "UNDONE", "REDONE", "INVERTED", "INVERT_RESTORED")
            valid = all(base.get("build") and r["report"].get("build") == base["build"]
                        and r["report"].get("resolution") == base.get("resolution")
                        and set(phases) == set(r["report"].get("state", {}))
                        and all(r[k] == rows[0][k] for k in ("runner_sha256", "fixture_sha256", "executable_sha256"))
                        for r in rows)
            if valid:
                status = "REVIEW_REQUIRED" if all(r["report"]["state"] == base["state"] for r in rows) else "FAIL"
        elif any(r["status"] == "FAIL" for r in rows):
            status = "FAIL"
    return {"case": "MASK_MATRIX", "status": status, "rows": rows,
            "route_witness_verified": False, "qualification": False}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blender", type=Path, required=True)
    parser.add_argument("--fixture", type=Path, help="existing HR Multires .blend for R06")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--case", action="append", choices=ALL_CASES)
    parser.add_argument("--all", action="store_true", help="include all registered cases; unsupported routes remain blocked")
    parser.add_argument("--timeout", type=int, default=300)
    parser.add_argument("--mask-matrix", action="store_true", help="explicit four-way Mask diagnostic")
    parser.add_argument("--pair-cache", action="store_true", help="explicit R01/R02 diagnostic pairs")
    parser.add_argument("--pair-undo", action="store_true", help="explicit R06 OFF/ON diagnostic pair")
    parser.add_argument("--execute", action="store_true", help="explicitly run native processes")
    args = parser.parse_args()
    cases = list(dict.fromkeys(c for c in ALL_CASES if c != "R07")) if args.all else (args.case or list(DEFAULT_CASES))
    if len(set(cases)) != len(cases):
        parser.error("duplicate cases")
    if args.timeout < 10 or args.timeout > 1800:
        parser.error("--timeout must be within 10..1800 seconds")
    executable = args.blender.resolve()
    fixture = args.fixture.resolve() if args.fixture else None
    if not executable.is_file():
        parser.error("Blender executable not found")
    if fixture is not None and not fixture.is_file():
        parser.error("fixture not found")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    report = {"schema": SCHEMA, "source_pin": REGISTRY["source_pin"],
              "source_pin_verified_at_runtime": False,
              "registry_sha256": digest(Path(__file__).with_name("bc2_w03_flag_registry.json")),
              "mode": "native" if args.execute else "dry-run", "platform": platform.platform(),
              "production_flags_changed": False, "qualification": False, "results": []}
    for case in cases:
        if case == "R00":
            row = {"case": case, "status": "PREFLIGHT_ONLY", "qualification": False,
                   "executable_sha256": digest(executable)}
        elif case not in RUNNERS:
            row = {"case": case, "status": "UNSUPPORTED",
                   "reason": "candidate route witness not implemented or combination not qualified",
                   "registered_flags": REGISTRY["cases"].get(case, {}).get("flags", []), "qualification": False}
        elif case in CACHE_FLAGS:
            if not args.pair_cache:
                row = {"case": case, "status": "UNSUPPORTED", "reason": "--pair-cache required", "qualification": False}
            else:
                off = run_one(case, args, out / (case + "_OFF"), executable, fixture, "OFF")
                on = run_one(case, args, out / (case + "_ON"), executable, fixture, "ON")
                comparison = compare_cache_pair(case, off, on)
                row = {"case": case, "status": "PLANNED" if not args.execute else comparison["status"],
                       "pair": [off, on], "comparison": comparison}
        elif case == "R06" and args.pair_undo:
            off = run_one(case, args, out / "R06_OFF", executable, fixture, "OFF")
            on = run_one(case, args, out / "R06_ON", executable, fixture, "ON")
            row = {"case": case, "status": "PLANNED" if not args.execute else compare_undo_pair(off, on)["status"],
                   "pair": [off, on], "comparison": compare_undo_pair(off, on)}
        else:
            row = run_one(case, args, out / case, executable, fixture)
        report["results"].append(row)
        write_json(out / "manifest.json", report)
    if args.mask_matrix:
        report["results"].append(mask_matrix(args, out, executable, fixture))
        write_json(out / "manifest.json", report)
    print(json.dumps(report, indent=2))
    if args.execute and any(x["status"] in ("FAIL", "INCOMPLETE", "TIMEOUT", "UNSUPPORTED") for x in report["results"]):
        return 2
    return 0

if __name__ == "__main__":
    sys.exit(main())
