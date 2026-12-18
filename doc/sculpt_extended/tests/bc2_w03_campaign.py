"""R10 isolated diagnostic campaign; combined flags remain blocked pending qualification."""
import argparse, hashlib, json, subprocess, sys
from pathlib import Path
ROOT=Path(__file__).resolve().parent
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("blender","multires","mesh","shapekey","output"):
        p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--execute",action="store_true")
    p.add_argument("--timeout",type=int,default=900)
    a=p.parse_args()
    for k in ("blender","multires","mesh","shapekey"):
        v=getattr(a,k).resolve()
        if not v.is_file(): p.error(str(v))
        setattr(a,k,v)
    if not 10<=a.timeout<=1800: p.error("timeout must be 10..1800")
    a.output=a.output.resolve()
    suites=[
      ("R00_R06","bc2_w03_e2_coordinator.py",a.multires,["--case","R00","--case","R01","--case","R02","--case","R03","--case","R06","--pair-cache","--pair-undo","--mask-matrix"]),
      ("R07","bc2_w03_compact_matrix.py",a.mesh,["--domain","MESH","--workload",str(ROOT/"bc2_w03_compact_workload.py")]),
      ("R08","bc2_w03_commit_matrix.py",a.multires,["--workload",str(ROOT/"bc2_w03_commit_workload.py")]),
      ("R09","bc2_w03_shapekey_matrix.py",a.shapekey,["--workload",str(ROOT/"bc2_w03_shapekey_workload.py")])]
    dependencies=("multires_mask_transition_probe.py","pp07b_undo_probe.py","bc2_w03_shapekey_reopen.py","bc2_w03_flag_registry.json")
    for name in dependencies:
        if not (ROOT/name).is_file(): p.error("missing "+name)
    scripts=sorted(set(ROOT.glob("bc2_w03_*.py")) | {ROOT/n for n in dependencies if n.endswith(".py")})
    for _,script,_,_ in suites:
        if not (ROOT/script).is_file(): p.error("missing "+script)
    for script in scripts:
        compile(script.read_bytes(),str(script),"exec")
    a.output.mkdir(parents=True,exist_ok=False)
    report={"qualification":False,"combined_flags_status":"BLOCKED_PENDING_NATIVE_QUALIFICATION","syntax":"PASS","scripts":{s.name:hashlib.sha256(s.read_bytes()).hexdigest() for s in scripts},"suites":[]}
    def save():
        (a.output/"campaign.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    for name,script,fixture,extra in suites:
        folder=a.output/name
        cmd=[sys.executable,"-B",str(ROOT/script),"--blender",str(a.blender),"--fixture",str(fixture),"--output",str(folder),"--timeout",str(a.timeout)]+extra
        if a.execute: cmd.append("--execute")
        row={"suite":name,"command":cmd,"status":"STARTED"}
        report["suites"].append(row)
        save()
        with (a.output/(name+".log")).open("wb") as log:
            result=subprocess.run(cmd,stdout=log,stderr=subprocess.STDOUT)
        row["exit_code"]=result.returncode
        row["status"]="REVIEW_REQUIRED" if a.execute and result.returncode==0 else ("PLANNED" if result.returncode==0 else "FAIL_OR_INCOMPLETE")
        manifest=folder/"manifest.json"
        if manifest.is_file():
            row["manifest"]=str(manifest)
            try:
                payload=json.loads(manifest.read_text(encoding="utf-8"))
                records=payload.get("rows",payload.get("results",[]))
                allowed={"REVIEW_REQUIRED","PREFLIGHT_ONLY"} if a.execute else {"PLANNED","PREFLIGHT_ONLY"}
                row["child_statuses"]=[r.get("status") for r in records]
                if not records or any(x not in allowed for x in row["child_statuses"]):
                    row["status"]="INCOMPLETE"
                if a.execute and name in ("R08","R09") and payload.get("parity") is not True:
                    row["status"]="INCOMPLETE"
            except (OSError,ValueError,TypeError,AttributeError):
                row["status"]="INCOMPLETE"
        else: row["status"]="INCOMPLETE"
        save()
    return 2 if any(r["status"] in ("FAIL_OR_INCOMPLETE","INCOMPLETE") for r in report["suites"]) else 0
if __name__=="__main__": raise SystemExit(main())
