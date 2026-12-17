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
import platform
import signal
import subprocess
import sys
import time

SCHEMA = "BC2-W03-E2-v1"
DEFAULT_CASES = ("R00", "R03", "R06")
RUNNERS = {
    "R03": "multires_mask_transition_probe.py",
    "R06": "pp07b_undo_probe.py",
}
# Controls not independently qualified are NEVER switched on by this runner.
# Restrict process environment rather than inheriting experimental overrides.
CANDIDATE_PREFIXES = ("BLENDER_PP", "BLENDER_MULTIRES_", "BLENDER_SCULPT_",
                      "BLENDER_LAYER_", "BLENDER_DRAW_", "BLENDER_OSD_")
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

def run_one(case, args, folder, executable, fixture):
    runner = Path(__file__).with_name(RUNNERS[case]).resolve()
    if not runner.is_file():
        return {"case": case, "status": "UNSUPPORTED", "reason": "historical runner missing locally"}
    if case == "R06" and fixture is None:
        return {"case": case, "status": "UNSUPPORTED", "reason": "--fixture required"}
    env, suppressed = clean_env()
    # Do NOT turn experimental candidates on here. Qualification needs explicit
    # compatibility review and a separate campaign with paired ON/OFF processes.
    if case == "R03":
        env["SCULPT_MASK_TRANSITION_PROBE"] = str(folder)
    elif case == "R06":
        env["PP_OUT"] = str(folder)
        env["PP_RUN"] = "BASE"
        env["BLENDER_PP07B_SPARSE_UNDO_V01"] = "0"
    cmd = [str(executable), "--factory-startup"]
    if fixture is not None and case == "R06":
        cmd.append(str(fixture))
    cmd += ["--python-exit-code", "1", "--python", str(runner)]
    record = {
        "case": case, "status": "PLANNED" if not args.execute else "RUNNING",
        "qualification": False, "command": cmd, "candidate_override": "NO_PROMOTION",
        "runner_sha256": digest(runner), "executable_sha256": digest(executable),
        "fixture_sha256": digest(fixture) if case == "R06" and fixture else None,
        "controlled_environment": {k: v for k, v in env.items()
                                   if k.startswith(CANDIDATE_PREFIXES) or k in CONTROLLED_KEYS
                                   or k in ("PP_RUN", "PP_OUT", "SCULPT_MASK_TRANSITION_PROBE")},
        "scrubbed_environment_keys": sorted(suppressed),
    }
    if not args.execute:
        return record
    folder.mkdir(parents=True, exist_ok=True)
    with (folder / "stdout.log").open("wb") as stdout, (folder / "stderr.log").open("wb") as stderr:
        kwargs = {"start_new_session": True} if os.name != "nt" else {
            "creationflags": getattr(subprocess, "CREATE_NEW_PROCESS_GROUP", 0)}
        proc = subprocess.Popen(cmd, cwd=str(folder), env=env, stdout=stdout, stderr=stderr, **kwargs)
        deadline = time.monotonic() + args.timeout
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
    elif case == "R06":
        report = folder / "BASE_undo_report.json"
        if report.is_file():
            try:
                payload = json.loads(report.read_text(encoding="utf-8"))
                record["status"] = ("REVIEW_REQUIRED" if payload.get("status") == "COMPLETE"
                                    else "INCOMPLETE")
            except (ValueError, OSError):
                record["status"] = "INCOMPLETE"
        else:
            record["status"] = "INCOMPLETE"
    return record

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blender", type=Path, required=True)
    parser.add_argument("--fixture", type=Path, help="existing HR Multires .blend for R06")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--case", action="append", choices=("R00", "R03", "R06", "R07"))
    parser.add_argument("--timeout", type=int, default=300)
    parser.add_argument("--execute", action="store_true", help="explicitly run native processes")
    args = parser.parse_args()
    cases = args.case or list(DEFAULT_CASES)
    if args.timeout < 10 or args.timeout > 1800:
        parser.error("--timeout must be within 10..1800 seconds")
    executable = args.blender.resolve()
    fixture = args.fixture.resolve() if args.fixture else None
    if not executable.is_file():
        parser.error("Blender executable not found")
    if fixture is not None and not fixture.is_file():
        parser.error("fixture not found")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    report = {"schema": SCHEMA, "source_pin": "28ef5e143fea",
              "mode": "native" if args.execute else "dry-run", "platform": platform.platform(),
              "production_flags_changed": False, "qualification": False, "results": []}
    for case in cases:
        if case == "R00":
            row = {"case": case, "status": "PREFLIGHT_ONLY", "qualification": False,
                   "executable_sha256": digest(executable)}
        elif case == "R07":
            row = {"case": case, "status": "UNSUPPORTED",
                   "reason": "GUI Compact Draw witness not implemented", "qualification": False}
        else:
            row = run_one(case, args, out / case, executable, fixture)
        report["results"].append(row)
        write_json(out / "manifest.json", report)
    print(json.dumps(report, indent=2))
    if args.execute and any(x["status"] in ("FAIL", "INCOMPLETE", "TIMEOUT") for x in report["results"]):
        return 2
    return 0

if __name__ == "__main__":
    sys.exit(main())
