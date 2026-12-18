"""Offline validation after Blender exits and its stdout log is complete."""
import argparse
import json
from pathlib import Path
import traceback
from perf_ab02_native_layers import LABELS, decode, parse, bind, compare_bound, require

def validate(directory, log):
    directory = Path(directory)
    report = {"status": "FAIL", "layers": "NOT_CERTIFIED",
              "admission": "NOT_CERTIFIED", "release": "FROZEN"}
    try:
        summary = decode((directory / "summary.json").read_text(encoding="utf-8"))
        require(summary["scenario"] == "NATIVE_STROKE", "unexpected scenario")
        require(summary["status"] == "REVIEW_REQUIRED" and summary["geometry"] == "PASS",
                "geometry prerequisite failed")
        snapshots = {label: decode((directory / (label + ".json")).read_text(encoding="utf-8"))
                     for label in LABELS}
        with Path(log).open(encoding="utf-8", errors="strict") as stream:
            receipts = parse(stream)
        report["layers"] = compare_bound(bind(receipts, snapshots))
        report["geometry"] = "PASS_REPORTED_BY_GUI"
        report["status"] = "REVIEW_REQUIRED"
        report["reason"] = "native publication and optimization admission not certified"
    except Exception:
        report["error"] = traceback.format_exc()
    return report

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    result = validate(args.directory, args.log)
    with (args.directory / "native_validation.json").open("x", encoding="utf-8") as stream:
        json.dump(result, stream, indent=2, allow_nan=False)
    print(result["status"])
    return 1 if result["status"] == "FAIL" else 0

if __name__ == "__main__":
    raise SystemExit(main())
