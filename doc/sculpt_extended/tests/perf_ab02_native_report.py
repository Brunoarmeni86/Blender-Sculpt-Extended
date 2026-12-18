"""Offline validation after Blender exits and its stdout log is complete."""
import argparse
import json
from pathlib import Path
import traceback
from perf_ab02_native_layers import LABELS, decode, parse, bind, compare_bound, require

from perf_ab02_native_route import publication_windows, validate_explicit_window
from perf_ab02_native_layers import G02_LABELS, compare_publication
from perf_ab02_native_surface import compare

def validate(directory, log, expected_route):
    directory = Path(directory)
    report = {"status": "FAIL", "layers": "NOT_CERTIFIED",
              "admission": "NOT_CERTIFIED", "release": "FROZEN"}
    try:
        summary = decode((directory / "summary.json").read_text(encoding="utf-8"))
        require(summary["scenario"] in ("NATIVE_STROKE", "EXPLICIT_PUBLICATION"), "unexpected scenario")
        explicit = summary["scenario"] == "EXPLICIT_PUBLICATION"
        labels = G02_LABELS if explicit else LABELS
        require(summary["status"] == "REVIEW_REQUIRED" and summary["geometry"] == "PASS",
                "geometry prerequisite failed")
        snapshots = {label: decode((directory / (label + ".json")).read_text(encoding="utf-8"))
                     for label in labels}
        with Path(log).open(encoding="utf-8", errors="strict") as stream:
            receipts = parse(stream, labels)
        bound = bind(receipts, snapshots, labels)
        report["layers"] = compare_publication(bound) if explicit else compare_bound(bound)
        pairs = ((0,1),(1,2)) if explicit else ((0,1),(0,2),(1,3))
        for i,j in pairs:
            delta = compare(directory / (labels[i]+".mrgeo"), directory / (labels[j]+".mrgeo"))
            require(delta["mask_bitwise"] and delta["visibility_bitwise"], "protected surface changed")
            require(delta["max_euclidean_delta"] > 1e-5 if j == 1 else delta["xyz_bitwise"], "offline geometry mismatch")
        with Path(log).open(encoding="utf-8", errors="strict") as stream:
            lines = list(stream)
        report["publication_trace"] = [line.strip() for line in lines if line.startswith(("[LAYER_COMMIT_ROUTE]", "[LAYER_COMMIT_GLOBAL_TOTAL]", "[LAYER_COMMIT_LOCAL]"))]
        report["publication_windows"] = publication_windows(lines, labels)
        # Natural Undo may publish outside the stroke window. Do not certify route here.
        report["admission"] = (validate_explicit_window(report["publication_windows"], receipts[labels[0]]["base"], receipts[labels[1]]["base"]["pending_coords"], expected_route) if explicit else "NOT_CERTIFIED_NATURAL_HISTORY")
        report["geometry"] = "PASS_OFFLINE_SURFACE"
        report["status"] = "REVIEW_REQUIRED"
        report["reason"] = "surface and diagnostic hashes checked; native route and rebuild require review"
    except Exception:
        report["error"] = traceback.format_exc()
    return report

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    parser.add_argument("log", type=Path)
    parser.add_argument("--expected-route", required=True, choices=("LOCAL", "GLOBAL"))
    args = parser.parse_args()
    result = validate(args.directory, args.log, args.expected_route)
    with (args.directory / "native_validation.json").open("x", encoding="utf-8") as stream:
        json.dump(result, stream, indent=2, allow_nan=False)
    print(result["status"])
    return 1 if result["status"] == "FAIL" else 0

if __name__ == "__main__":
    raise SystemExit(main())
