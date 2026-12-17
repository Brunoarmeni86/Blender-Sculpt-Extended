"""Run all BASE shared-session domains, sequentially; never enable candidates."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
from bc2_w03_interaction_launch import FIXTURES, MAX_CYCLES
from bc2_w03_interaction_verify import expected_steps
from bc2_w03_e2_coordinator import digest, write_json

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--blender", type=Path, required=True)
    for name in FIXTURES.values():
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--repeats", type=int, default=5)
    p.add_argument("--cycles", type=int, choices=range(1, MAX_CYCLES+1), default=1)
    p.add_argument("--timeout", type=int, default=900)
    p.add_argument("--execute", action="store_true")
    a = p.parse_args()
    if not 1 <= a.repeats <= 5 or not 10 <= a.timeout <= 1800:
        p.error("repeats 1..5, timeout 10..1800 seconds")
    paths = {k: getattr(a, k).resolve() for k in ("blender", *FIXTURES.values())}
    for k, path in paths.items():
        if not path.is_file() or (k != "blender" and path.suffix.lower() != ".blend"):
            p.error("invalid input: " + str(path))
    hashes = {k: digest(v) for k,v in paths.items()}
    root = a.output.resolve()
    root.mkdir(parents=True, exist_ok=False)
    report = {"schema": "BC2-J5.3-BASE-campaign-v1", "status": "RUNNING",
              "execution": a.execute, "qualification": False, "release_allowed": False,
              "input_sha256": hashes, "expected_runs": a.repeats * len(FIXTURES),
              "cycles_per_session": a.cycles,
              "expected_workloads": a.repeats * sum(len(expected_steps(d, a.cycles)) for d in FIXTURES), "runs": []}
    target = root/"campaign_receipt.json"
    write_json(target, report)
    domains = list(FIXTURES)
    script = Path(__file__).with_name("bc2_w03_interaction_launch.py")
    for repeat in range(1, a.repeats+1):
        order = domains[(repeat-1)%len(domains):] + domains[:(repeat-1)%len(domains)]
        for domain in order:
            folder = root/f"{repeat:02d}_{domain}"
            row = {"domain": domain, "repeat": repeat, "status": "RUNNING"}
            report["runs"].append(row)
            write_json(target, report)
            cmd = [sys.executable, str(script), "--domain", domain, "--output", str(folder), "--timeout", str(a.timeout), "--cycles", str(a.cycles)]
            for k, path in paths.items():
                cmd += ["--"+k, str(path)]
            if a.execute:
                cmd.append("--execute")
            try:
                code = subprocess.run(cmd, check=False).returncode
                entry = json.loads((folder/"launch_manifest.json").read_text(encoding="utf-8"))
                expected = "REVIEW_REQUIRED" if a.execute else "PLANNED"
                ok = (code == 0 and entry.get("status") == expected and entry.get("domain") == domain
                      and entry.get("cycles") == a.cycles and entry.get("execution") is a.execute and entry.get("qualification") is False
                      and entry.get("fixture_sha256") == hashes[FIXTURES[domain]]
                      and entry.get("blender_sha256") == hashes["blender"])
                row.update(status=expected if ok else "FAIL", exit_code=code,
                           manifest=str(folder/"launch_manifest.json"))
            except (OSError, ValueError, TypeError, AttributeError) as exc:
                row.update(status="FAIL", error=str(exc))
            write_json(target, report)
    unchanged = all(digest(v) == hashes[k] for k,v in paths.items())
    report["inputs_unchanged"] = unchanged
    expected = "REVIEW_REQUIRED" if a.execute else "PLANNED"
    report["status"] = expected if unchanged and all(r["status"] == expected for r in report["runs"]) else "FAIL"
    write_json(target, report)
    print(target)
    return 0 if report["status"] == expected else 2

if __name__ == "__main__":
    raise SystemExit(main())
