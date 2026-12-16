"""Batch runner for SUB-CORR01 VERIFY02-B RNA-only fixture inspection.

Run with system Python 3.10+ (not Blender Python):
 python scripts/sub_corr01_verify02_batch.py --blender PATH --inventory PATH --output-dir PATH

Read-only: does not save or modify input .blend files.
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--blender", type=Path, required=True)
    parser.add_argument("--inventory", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()
    probe = Path(__file__).with_name("sub_corr01_verify02_fixture_probe.py")
    inventory = json.loads(args.inventory.read_text(encoding="utf-8-sig"))
    args.output_dir.mkdir(parents=True, exist_ok=True)
    results = []
    for index, item in enumerate(inventory):
        source = Path(item["File"])
        output = args.output_dir / f"fixture_{index:02d}.json"
        log = args.output_dir / f"fixture_{index:02d}.log"
        cmd = [str(args.blender), "--background", "--python-exit-code", "20",
               str(source), "--python", str(probe), "--", str(output)]
        if not source.is_file():
            results.append({"file": str(source), "status": "MISSING"})
            continue
        try:
            completed = subprocess.run(cmd, stdout=subprocess.PIPE,
                                       stderr=subprocess.STDOUT, text=True,
                                       errors="replace", timeout=180)
            log.write_text(completed.stdout, encoding="utf-8")
            valid = completed.returncode == 0 and output.is_file()
            if valid:
                payload = json.loads(output.read_text(encoding="utf-8"))
                valid = payload.get("schema") == "SUB-CORR01-VERIFY02-B-RNA-1"
            results.append({"file": str(source),
                            "status": "RNA_PASS_UNQUALIFIED" if valid else "FAIL",
                            "exit_code": completed.returncode,
                            "report": str(output) if valid else None,
                            "log": str(log)})
        except subprocess.TimeoutExpired:
            results.append({"file": str(source), "status": "TIMEOUT"})
    summary = {"schema": "SUB-CORR01-VERIFY02-B-BATCH-1",
               "native_compensation_qualified": False, "results": results}
    path = args.output_dir / "verify02_b_summary.json"
    path.write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(path)
    return 1 if any(x["status"] != "RNA_PASS_UNQUALIFIED" for x in results) else 0


if __name__ == "__main__":
    sys.exit(main())
