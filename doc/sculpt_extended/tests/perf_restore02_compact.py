"""Offline comparison; never modifies original captures."""
import json
import sys
import zipfile
from pathlib import Path
from perf_ab02_native_surface import compare

root = Path(sys.argv[1]).resolve(strict=True)
dest = root.with_name(root.name + "_COMPACT.zip")
results = []
keys = ("object","mesh","modifier","topology","identities","corners",
        "total_levels","sculpt_levels","active_layer","layers")
with zipfile.ZipFile(dest, "x", compression=zipfile.ZIP_DEFLATED) as z:
    for folder in sorted(p for p in root.iterdir() if p.is_dir()):
        for p in folder.iterdir():
            if p.suffix in (".json", ".log"):
                z.write(p, str(p.relative_to(root)))
    for sequence in ("RANDOM_POSITIVE", "SIGNED_ZERO"):
        for level in range(2, 6):
            row = dict(sequence=sequence, level=level, status="FAIL", comparisons={})
            results.append(row)
            try:
                a = root / f"{sequence}_L{level}_A"
                b = root / f"{sequence}_L{level}_B"
                sa, sb = [json.loads((d/"summary.json").read_text(encoding="utf-8")) for d in (a,b)]
                if any(s["status"] != "CAPTURED_NOT_CERTIFIED" for s in (sa,sb)):
                    raise ValueError("incomplete capture")
                if sa["input_sha256"] != sb["input_sha256"]:
                    raise ValueError("fixture mismatch")
                if sa["policy"] != "DEFAULT" or sb["policy"] != "0":
                    raise ValueError("policy mismatch")
                for s in (sa,sb):
                    if s["sequence"] != sequence or s["seed"] != 20261219:
                        raise ValueError("sequence mismatch")
                    if [c["edits"] for c in s["checkpoints"]] != [100,1000]:
                        raise ValueError("checkpoint mismatch")
                def pair(d1,l1,d2,l2):
                    x,y = [json.loads((d/(l+".json")).read_text(encoding="utf-8")) for d,l in ((d1,l1),(d2,l2))]
                    if any(x[k] != y[k] for k in keys):
                        raise ValueError("metadata mismatch")
                    if x["sculpt_levels"] != level:
                        raise ValueError("level mismatch")
                    return compare(d1/(l1+".mrgeo"),d2/(l2+".mrgeo"))
                row["comparisons"]["baseline_AB"] = pair(a,"S00000",b,"S00000")
                for label in ("S00100","S01000"):
                    for name,d1,l1,d2,l2 in (
                        ("A_drift",a,"S00000",a,label),
                        ("B_drift",b,"S00000",b,label),
                        ("AB",a,label,b,label)):
                        row["comparisons"][label+"_"+name] = pair(d1,l1,d2,l2)
                row["status"] = "COMPARED_NOT_CERTIFIED"
            except Exception as exc:
                row["error"] = repr(exc)
    z.writestr("comparison.json",json.dumps(results,indent=2))
print(dest)
print("Compared:",sum(r["status"]=="COMPARED_NOT_CERTIFIED" for r in results),"/",len(results))
if any(r["status"]=="FAIL" for r in results):
    sys.exit(1)
