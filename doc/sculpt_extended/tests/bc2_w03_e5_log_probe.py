"""BC2 E5 diagnostic log extraction; markers alone never qualify a route."""
import argparse
import json
import re
from pathlib import Path

MARKERS = {"R01": "LAYER_WEIGHT_MULTI_V01", "R02": "MULTIRES_STARTUP_REUSE_V02"}
FIELDS = {"R01": ("mode", "entries", "used_mib", "budget_mib", "evicted", "invalidated"),
          "R02": ("stage", "ready", "reason", "mode", "candidate", "live")}
def extract(case, lines):
    rows = []
    for number, line in enumerate(lines, 1):
        if "[" + MARKERS[case] + "]" not in line:
            continue
        fields = dict(re.findall(r"([A-Za-z_][A-Za-z_0-9]*)=([^\s,]+)", line))
        rows.append({"line": number, "fields": {k: fields[k] for k in FIELDS[case] if k in fields},
                     "raw": line.rstrip()})
    return rows

def compare(case, off, on):
    a, b = extract(case, off), extract(case, on)
    violations = []
    if case == "R01":
        for variant, rows in (("OFF", a), ("ON", b)):
            for row in rows:
                f = row["fields"]
                if "used_mib" in f and "budget_mib" in f:
                    try:
                        used, budget = float(f["used_mib"]), float(f["budget_mib"])
                        if not (0 <= used <= budget + 0.001):
                            violations.append({"variant": variant, "line": row["line"], "reason": "budget"})
                    except ValueError:
                        violations.append({"variant": variant, "line": row["line"], "reason": "invalid numeric field"})
    return {"case": case, "qualification": False, "off": a, "on": b,
            "violations": violations, "status": "FAIL" if violations else
            ("REVIEW_REQUIRED" if b else "NO_ON_MARKER"),
            "missing_evidence": ["route semantics", "geometry parity", "invalidation workload", "build identity"]}

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--case", choices=MARKERS, required=True)
    p.add_argument("--off", type=Path, required=True)
    p.add_argument("--on", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    a = p.parse_args()
    result = compare(a.case, a.off.read_text(encoding="utf-8", errors="replace").splitlines(),
                     a.on.read_text(encoding="utf-8", errors="replace").splitlines())
    with a.output.open("x", encoding="utf-8") as f:
        json.dump(result, f, indent=2)
    return 2 if result["status"] != "REVIEW_REQUIRED" else 0

if __name__ == "__main__":
    raise SystemExit(main())
