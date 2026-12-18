"""Paired pilot statistics. No promotion without independently certified routes."""
import argparse
import json
import math
import statistics as st
from pathlib import Path

def summarize(comparison):
    profiles = comparison["profiles"]
    def valid(profile):
        return {int(r["Rep"]): r for r in profile["runs"]
                if r["correctness"] == "PASS"}
    baseline = valid(profiles["A_DEFAULT"])
    output = {}
    for name, profile in profiles.items():
        candidate = valid(profile)
        pairs = sorted(baseline.keys() & candidate.keys())
        ratios = []
        memory_deltas = []
        for rep in pairs:
            a, b = baseline[rep], candidate[rep]
            x, y = float(a["operation_seconds"]), float(b["operation_seconds"])
            if math.isfinite(x) and math.isfinite(y) and x > 0 and y > 0:
                ratios.append(x / y)
            memory_deltas.append(float(b["SampledPeakMiB"]) - float(a["SampledPeakMiB"]))
        median = st.median(ratios) if ratios else None
        complete = (len(pairs) == profile["total"] == profiles["A_DEFAULT"]["total"]
                    and len(ratios) == len(pairs))
        # Exploratory thresholds, not statistical significance.
        consistent = len(ratios) >= 5 and complete and sum(r > 1 for r in ratios) >= math.ceil(.8 * len(ratios))
        output[name] = dict(paired_repetitions=len(ratios), complete=complete,
            median_speedup=median,
            median_time_reduction_percent=100 * (1 - 1 / median) if median else None,
            speedup_mad=st.median(abs(r-median) for r in ratios) if ratios else None,
            min_speedup=min(ratios, default=None), max_speedup=max(ratios, default=None),
            median_sampled_memory_delta_mib=st.median(memory_deltas) if memory_deltas else None,
            exploratory_gain=bool(consistent and median >= 1.05),
            promotion="BLOCKED", reason="Native admission and memory qualification pending")
    return output

if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("root", type=Path)
    root = p.parse_args().root
    result = summarize(json.loads((root / "comparison.json").read_text(encoding="utf-8-sig")))
    (root / "statistics.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))
