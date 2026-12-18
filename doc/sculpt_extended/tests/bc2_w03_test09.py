"""Diagnostic screening only; preserve failures, never qualify candidates."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import hashlib

ROOT = Path(__file__).resolve().parent

def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("blender", "multires", "mesh", "shapekey", "output"):
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--repeats", type=int, default=5, choices=range(1,6))
    p.add_argument("--cycles", type=int, default=5, choices=range(1,6))
    p.add_argument("--execute", action="store_true")
    a = p.parse_args()
    inputs = {k:getattr(a,k).resolve() for k in ("blender","multires","mesh","shapekey")}
    if not all(v.is_file() for v in inputs.values()):
        p.error("missing input")
    out = a.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    hashes = {k:digest(v) for k,v in inputs.items()}
    report = {"schema":"BC2-TEST09-v1","qualification":False,"release_allowed":False,
              "inputs":hashes,"runs":[],"status":"RUNNING"}
    target = out/"test09_report.json"
    def save():
        target.write_text(json.dumps(report,indent=2),encoding="utf-8")
    def run(name, script, args):
        command = [sys.executable,str(ROOT/script),*args,"--output",str(out/name)]
        if a.execute:
            command.append("--execute")
        row = {"name":name,"command":command,"status":"RUNNING"}
        report["runs"].append(row)
        save()
        try:
            with (out/(name+".log")).open("wb") as log:
                result = subprocess.run(command,stdout=log,stderr=subprocess.STDOUT)
            row.update(exit_code=result.returncode,status="REVIEW_REQUIRED" if result.returncode==0 and a.execute else "PLANNED" if result.returncode==0 else "FAIL")
        except Exception as exc:
            row.update(status="FAIL",error=repr(exc))
        save()
    common = ["--blender",str(inputs["blender"]),"--multires",str(inputs["multires"])]
    for i in range(a.repeats):
        run("A_%02d"%(i+1),"bc2_w03_fix08_tail.py",common)
    run("B_SHARED_STRESS","bc2_w03_interaction_campaign.py",common+
        ["--mesh",str(inputs["mesh"]),"--shapekey",str(inputs["shapekey"]),
         "--repeats","1","--cycles",str(a.cycles)])
    report["inputs_unchanged"] = all(digest(v)==hashes[k] for k,v in inputs.items())
    report["status"] = "FAIL" if not report["inputs_unchanged"] or any(r["status"]=="FAIL" for r in report["runs"]) else "REVIEW_REQUIRED" if a.execute else "PLANNED"
    save()
    return 2 if report["status"]=="FAIL" else 0

if __name__=="__main__":
    raise SystemExit(main())
