"""Offline REG01-A comparison; exact cross-profile surface equality."""
import json
import sys
import zipfile
from pathlib import Path
from perf_ab02_native_surface import compare

root = Path(sys.argv[1]).resolve(strict=True)
keys = ("object","mesh","modifier","topology","identities","corners",
        "total_levels","sculpt_levels","active_layer","layers")
hashes = {"A":"03c6bc185e2032199069f374fd94e81bf0e5cd15d3738455068afe5c9ca7ab4f",
          "B":"cd960cfdd216d1caa72ca75b86a5b1e858b0de1534023b55c78d7f4f40717da1"}
hashes["C"] = hashes["B"]
rows = []
fixture = None
for level in range(2,6):
    row = dict(level=level,status="FAIL",comparisons={})
    rows.append(row)
    try:
        folders = {p:root/f"L{level}_{p}" for p in "ABC"}
        states = {}
        for p,d in folders.items():
            s = json.loads((d/"summary.json").read_text(encoding="utf-8"))
            if fixture is None:
                fixture = s["input_sha256"]
            if (s["status"] != "CAPTURED_NOT_CERTIFIED" or s["profile"] != p
                or s["input_sha256"] != fixture or s["policy"] != "DEFAULT"
                or s["sequence"] != "SIGNED_ZERO" or s["seed"] != 20261219
                or [c["edits"] for c in s["checkpoints"]] != [100]):
                raise ValueError("invalid run receipt "+p)
            for label in ("S00000","S00100"):
                t = json.loads((d/(label+".json")).read_text(encoding="utf-8"))
                if t["profile"] != p or t["build_sha256"] != hashes[p] or t["sculpt_levels"] != level:
                    raise ValueError("invalid capture receipt")
                states[p,label] = t
        def pair(p,a,q,b):
            x,y = states[p,a],states[q,b]
            if any(x[k] != y[k] for k in keys):
                raise ValueError("metadata mismatch")
            return compare(folders[p]/(a+".mrgeo"),folders[q]/(b+".mrgeo"))
        exact = True
        for label in ("S00000","S00100"):
            for p,q in (("A","B"),("B","C")):
                c = pair(p,label,q,label)
                row["comparisons"][label+"_"+p+q] = c
                exact &= all(c[k] for k in ("xyz_bitwise","mask_bitwise","visibility_bitwise"))
        for p in "ABC":
            c = pair(p,"S00000",p,"S00100")
            row["comparisons"][p+"_drift"] = c
            exact &= c["mask_bitwise"] and c["visibility_bitwise"]
        row["status"] = "SURFACE_BITWISE_PASS" if exact else "FAIL"
    except Exception as exc:
        row["error"] = repr(exc)
    print(level,row["status"],flush=True)
dest = root.with_name(root.name+"_COMPACT.zip")
with zipfile.ZipFile(dest,"x",compression=zipfile.ZIP_DEFLATED) as z:
    for p in root.rglob("*"):
        if p.is_file() and p.suffix in (".json",".log"):
            z.write(p,str(p.relative_to(root)))
    z.writestr("comparison.json",json.dumps(rows,indent=2))
print(dest)
sys.exit(0 if all(r["status"]=="SURFACE_BITWISE_PASS" for r in rows) else 1)
