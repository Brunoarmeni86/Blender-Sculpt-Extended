"""Consolidate pilot receipts without certifying unrelated native paths."""
import argparse
import json
from pathlib import Path
import perf_ab02_compare
import perf_ab02_routes
import perf_ab02_statistics

def run(root):
    comparison = perf_ab02_compare.compare(root)
    statistics = perf_ab02_statistics.summarize(comparison)
    perf_ab02_routes.main(root)
    routes = json.loads((root / "routes.json").read_text(encoding="utf-8"))
    profiles = {}
    for name, profile in comparison["profiles"].items():
        receipts = []
        for row in profile["runs"]:
            key = f'{name}_R{row["Rep"]}'
            evidence = routes.get(key, {})
            receipts.append(dict(run=key, correctness=row["correctness"],
                trace_counts=evidence.get("counts", {}),
                admission="NOT_CERTIFIED",
                reason="Weight composition does not exercise native Sculpt Commit"))
        profiles[name] = dict(correctness="PASS" if profile["total"] and profile["valid"] == profile["total"] else "NOT_CERTIFIED",
            statistics=statistics[name], receipts=receipts,
            promotion="BLOCKED")
    result = dict(scope="WEIGHT_COMPOSITION pilot", input_unchanged=comparison["input_unchanged"],
                  profiles=profiles, release_authority=False)
    for name, data in (("comparison", comparison), ("statistics", statistics), ("consolidated", result)):
        (root / (name + ".json")).write_text(json.dumps(data, indent=2), encoding="utf-8")
    return result

if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("root", type=Path)
    result = run(p.parse_args().root)
    print(json.dumps(result, indent=2))
    raise SystemExit(0 if result["input_unchanged"] and all(p["correctness"] == "PASS" for p in result["profiles"].values()) and result["profiles"] else 2)
