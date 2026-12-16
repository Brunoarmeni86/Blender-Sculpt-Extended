#!/usr/bin/env python3
"""SUB-CORR02-LOW01: read-only, fail-closed comparisons of native CCG exports.

This is a diagnostic gate, NOT authority to publish a compensated rebase.
Input files must be exported by a native Blender harness using the MRGEO03
format (level, grid count, samples per grid, sample count; XYZ/mask/hidden).
"""
import argparse
import json
from pathlib import Path
from audit03_surface_compare import compare, load_surface, file_sha256


def inspect(high: Path, axis: Path, low: Path) -> dict:
    paths = (high, axis, low)
    resolved = [path.resolve(strict=True) for path in paths]
    if len(set(resolved)) != 3 or any(
        resolved[i].samefile(resolved[j])
        for i in range(3) for j in range(i + 1, 3)
    ):
        raise ValueError("High, Axis and Low must be distinct evidence files")
    initial_hashes = [file_sha256(path) for path in paths]
    layouts = [load_surface(path)[0] for path in paths]
    if not (layouts[0] == layouts[1] == layouts[2]):
        raise ValueError("High/Axis/Low binary grid layouts differ")
    high_axis = compare(high, axis)
    axis_low = compare(axis, low)
    high_low = compare(high, low)
    final_hashes = [file_sha256(path) for path in paths]
    if initial_hashes != final_hashes:
        raise ValueError("High/Axis/Low evidence changed during comparison")
    checks = (high_axis, axis_low, high_low)
    safe = all(
        item["nonfinite_samples"] == 0
        and item["invalid_protection_samples"] == 0
        and item["exact_protection"]
        and item["protected_changed"] == 0
        for item in checks
    )
    return {
        "schema": "SUB-CORR02-LOW01-DIAGNOSTIC-1",
        "production_authority": False,
        "publish_allowed": False,
        "status": "DIAGNOSTIC_PASS" if safe else "DIAGNOSTIC_FAIL",
        "inputs": {name: {"path": str(path.resolve()), "sha256": digest}
                   for name, path, digest in zip(("high", "axis", "low"), paths, final_hashes)},
        "layout": {"level": layouts[0][0], "grids": layouts[0][1],
                   "samples_per_grid": layouts[0][2]},
        "high_to_axis": high_axis,
        "axis_to_low": axis_low,
        "high_to_low": high_low,
        "limitations": [
            "Files must come from three independently evaluated native surfaces",
            "Same grid layout is not proof of persistent corner-ID correspondence",
            "Input hashes identify evidence files, not their native provenance",
            "Distinct paths do not establish independently evaluated native geometry",
            "No world-space equivalence, Catmull-Clark seam, ownership or undo proof",
            "No production tolerances or rebase publication are authorized",
        ],
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--high", type=Path, required=True)
    parser.add_argument("--axis", type=Path, required=True)
    parser.add_argument("--low", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        report = inspect(args.high, args.axis, args.low)
    except (ValueError, OSError) as exc:
        report = {"schema": "SUB-CORR02-LOW01-DIAGNOSTIC-1",
                  "production_authority": False, "publish_allowed": False,
                  "status": "INVALID", "error": str(exc)}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(report["status"])
    return 0 if report["status"] == "DIAGNOSTIC_PASS" else 2


if __name__ == "__main__":
    raise SystemExit(main())
