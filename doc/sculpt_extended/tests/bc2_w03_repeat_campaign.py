"""Repeated diagnostic suites; no combined flags or automatic promotion."""
import argparse, json, subprocess, sys, time
from pathlib import Path
from bc2_w03_telemetry import summarize
from bc2_w03_statistics import describe, compare
from bc2_w03_review_gate import review
ROOT=Path(__file__).resolve().parent
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("blender","multires","mesh","shapekey","output"):
        p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--execute",action="store_true")
    p.add_argument("--timeout",type=int,default=900)
    p.add_argument("--repeats",type=int,choices=range(3,6),default=3)
    a=p.parse_args()
    a.output=a.output.resolve()
    a.output.mkdir(parents=True,exist_ok=False)
    report={"qualification":False,"combined_execution":False,"repeats":a.repeats,"runs":[]}
    def save():
        (a.output/"repeated_campaign.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    for i in range(a.repeats):
        folder=a.output/f"repeat_{i+1:02d}"
        cmd=[sys.executable,"-B",str(ROOT/"bc2_w03_campaign.py")]
        for k in ("blender","multires","mesh","shapekey"):
            cmd.extend(["--"+k,str(getattr(a,k).resolve())])
        cmd.extend(["--output",str(folder),"--timeout",str(a.timeout)])
        if a.execute: cmd.append("--execute")
        row={"repeat":i+1,"status":"STARTED"}
        report["runs"].append(row)
        save()
        start=time.monotonic()
        with (a.output/f"repeat_{i+1:02d}.log").open("xb") as log:
            result=subprocess.run(cmd,stdout=log,stderr=subprocess.STDOUT)
        row.update(exit_code=result.returncode,elapsed_s=time.monotonic()-start,
                   status="FAIL_OR_INCOMPLETE" if result.returncode else ("REVIEW_REQUIRED" if a.execute else "PLANNED"))
        row["telemetry"]={}
        for path in sorted(folder.rglob("*telemetry.jsonl")):
            try: row["telemetry"][str(path.relative_to(folder))]=summarize(path)
            except (OSError,ValueError,KeyError,TypeError) as exc:
                row["telemetry"][str(path.relative_to(folder))]={"error":str(exc)}
        save()
    completed=[r for r in report["runs"] if r["status"]=="REVIEW_REQUIRED"]
    report["suite_elapsed_statistics"]=describe([r["elapsed_s"] for r in completed])
    # Explicit baseline mapping only; no inferred comparison across unrelated domains.
    comparisons={}
    for suite,base in (("R07","BASE"),("R08","BASE"),("R09","R09_000")):
        prefix=suite+"/"
        paths=sorted({k for r in completed for k in r["telemetry"] if k.startswith(prefix) and k.endswith("/telemetry.jsonl")})
        baseline=prefix+base+"/telemetry.jsonl"
        for path in paths:
            if path==baseline: continue
            metrics={}
            for metric in ("rss_peak_bytes","sample_span_s"):
                a_values={r["repeat"]:r["telemetry"].get(baseline,{}).get(metric) for r in completed}
                b_values={r["repeat"]:r["telemetry"].get(path,{}).get(metric) for r in completed}
                if len(completed)==a.repeats and all(v is not None for v in list(a_values.values())+list(b_values.values())):
                    metrics[metric]=compare(a_values,b_values)
                else: metrics[metric]={"status":"INCOMPLETE"}
            # Sample span is not elapsed execution time; never use it for promotion.
            comparisons[path]={"baseline":baseline,"metrics":metrics,
                "review":review({},{"status":"INCOMPLETE"},metrics["rss_peak_bytes"])}
    report["comparisons"]=comparisons
    save()
    return 2 if any(r["exit_code"] for r in report["runs"]) else 0
if __name__=="__main__": raise SystemExit(main())
