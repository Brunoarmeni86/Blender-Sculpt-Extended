import json
import math
import statistics as st
import sys
import zipfile
from pathlib import Path

root = Path(sys.argv[1]).resolve(strict=True)
rows = []
fixture = None
hashes = {"A":"03c6bc185e2032199069f374fd94e81bf0e5cd15d3738455068afe5c9ca7ab4f",
          "B":"cd960cfdd216d1caa72ca75b86a5b1e858b0de1534023b55c78d7f4f40717da1"}
hashes["C"] = hashes["B"]
for level in range(2,6):
    row = {"level":level,"profiles":{},"status":"FAIL"}
    rows.append(row)
    try:
        for p in "ABC":
            runs = []
            for rep in range(1,4):
                d = root/f"L{level}_R{rep}_{p}"
                s = json.loads((d/"summary.json").read_text(encoding="utf-8"))
                if fixture is None:
                    fixture = s["input_sha256"]
                if (s["status"] != "CAPTURED_NOT_CERTIFIED" or s["profile"] != p
                    or s["input_sha256"] != fixture or s["policy"] != "DEFAULT"
                    or s["sequence"] != "SIGNED_ZERO" or s["seed"] != 20261219
                    or [c["edits"] for c in s["checkpoints"]] != [100]):
                    raise ValueError("invalid run receipt")
                for label in ("S00000","S00100"):
                    t = json.loads((d/(label+".json")).read_text(encoding="utf-8"))
                    if t["profile"] != p or t["build_sha256"] != hashes[p] or t["sculpt_levels"] != level:
                        raise ValueError("invalid capture receipt")
                values = s["timings_ms"]
                if len(values) != 100 or not all(math.isfinite(v) and v > 0 for v in values):
                    raise ValueError("invalid timing samples")
                v = sorted(values[10:])
                runs.append(dict(rep=rep,median_ms=st.median(v),p95_ms=v[math.ceil(.95*len(v))-1]))
            med = [v["median_ms"] for v in runs]
            row["profiles"][p] = dict(runs=runs,median_ms=st.median(med),
                median_p95_ms=st.median(v["p95_ms"] for v in runs),
                min_process_median_ms=min(med),max_process_median_ms=max(med),
                process_median_cv=st.stdev(med)/st.mean(med))
        a,b,c = (row["profiles"][p]["median_ms"] for p in "ABC")
        row["overhead_B_A_pct"] = 100*(b/a-1)
        row["overhead_C_B_pct"] = 100*(c/b-1)
        row["status"] = "MEASURED_NOT_CERTIFIED"
    except Exception as exc:
        row["error"] = repr(exc)
    print(json.dumps(row),flush=True)
dest = root.with_name(root.name+"_COMPACT.zip")
with zipfile.ZipFile(dest,"x",compression=zipfile.ZIP_DEFLATED) as z:
    for p in root.rglob("*"):
        if p.is_file() and p.suffix in (".json",".log"):
            z.write(p,str(p.relative_to(root)))
    z.writestr("performance.json",json.dumps(rows,indent=2))
print(dest)
sys.exit(0 if all(r["status"]=="MEASURED_NOT_CERTIFIED" for r in rows) else 1)
