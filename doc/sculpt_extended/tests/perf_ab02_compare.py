"""Compare pilot receipts; never infer native route admission from elapsed time."""
import argparse
import csv
import json
import statistics
from pathlib import Path

def signature(report):
    return {
        "build": report["build"], "scenario": report["scenario"],
        "object": report["object"], "level": report["level"],
        "layers": report["layers"], "baseline": report["baseline"],
        "samples": [{k: s[k] for k in ("layer", "rep", "zero", "restored")}
                    for s in report["samples"]]
    }

def compare(root):
    rows = list(csv.DictReader((root / "results.csv").open(encoding="utf-8-sig")))
    groups = {}
    reference = None
    for row in rows:
        name, rep = row["Profile"], int(row["Rep"])
        entry = dict(row)
        entry["correctness"] = "NOT_CERTIFIED"
        entry["admission"] = "NOT_CERTIFIED"
        try:
            if row["Status"] != "PASS" or int(row["ExitCode"]) != 0:
                raise ValueError("unsuccessful process or fixture")
            report = json.loads((root / f"{name}_R{rep}" / "summary.json").read_text(encoding="utf-8-sig"))
            if report["status"] != "PASS" or report["signal_count"] <= 0:
                raise ValueError("no valid geometric signal")
            if not report["samples"]:
                raise ValueError("empty samples")
            entry["signature"] = signature(report)
            entry["operation_seconds"] = sum(s["zero_seconds"] + s["restore_seconds"] for s in report["samples"])
            if name == "A_DEFAULT" and reference is None:
                reference = entry["signature"]
        except (OSError, ValueError, KeyError, TypeError) as exc:
            entry["reason"] = str(exc)
        groups.setdefault(name, []).append(entry)
    integrity = json.loads((root / "input_integrity.json").read_text(encoding="utf-8-sig"))
    result = {"input_unchanged": integrity["Unchanged"] is True, "profiles": {}}
    for name, entries in groups.items():
        for e in entries:
            if reference is not None and "signature" in e:
                e["correctness"] = "PASS" if e["signature"] == reference and result["input_unchanged"] else "FAIL"
            e.pop("signature", None)
        valid = [e for e in entries if e["correctness"] == "PASS"]
        result["profiles"][name] = {
            "runs": entries, "valid": len(valid), "total": len(entries),
            "median_operation_seconds": statistics.median(e["operation_seconds"] for e in valid) if valid else None,
            "median_process_seconds": statistics.median(float(e["Seconds"]) for e in valid) if valid else None,
            "max_sampled_peak_mib": max((float(e["SampledPeakMiB"]) for e in valid), default=None),
            "performance": "NOT_CERTIFIED", "promotion": "BLOCKED"}
    return result

if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("root", type=Path)
    args = p.parse_args()
    result = compare(args.root)
    (args.root / "comparison.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))
