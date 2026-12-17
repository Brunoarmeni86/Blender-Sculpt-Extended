"""R09 isolated eight-way Shape Key diagnostic matrix; no release promotion."""
import argparse, itertools, json, os, re, subprocess
from pathlib import Path
from bc2_w03_telemetry import wait_sampled
from bc2_w03_geometry_oracle import compare as compare_geometry, snapshots
from bc2_w03_e2_coordinator import clean_env, digest, terminate_tree
FLAGS=("BLENDER_SHAPEKEY_REUSE_DISPLACEMENT","BLENDER_SHAPEKEY_REUSE_PREPARED","BLENDER_SHAPEKEY_REUSE_ADJACENCY")
def inspect(log,bits):
    rows=[]
    for line in log.splitlines():
        if any("["+tag+"]" in line for tag in ("SHAPEKEY_DISPLACEMENT","SHAPEKEY_OSD","SHAPEKEY_CCG","SHAPEKEY_LOCAL")):
            rows.append(line)
    displacement=[x for x in rows if "[SHAPEKEY_DISPLACEMENT]" in x]
    evaluator=[x for x in rows if "[SHAPEKEY_OSD]" in x]
    d=any("mode=REUSE" in x for x in displacement)
    e=any("mode=PREPARED_REUSE" in x for x in evaluator)
    return dict(lines=rows,displacement_reuse=d,prepared_reuse=e,
                witnessed=bool(displacement and evaluator) and d==bool(bits[0]) and e==bool(bits[1]),
                adjacency_witnessed=False)
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("blender","fixture","workload","output"): p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--execute",action="store_true")
    p.add_argument("--timeout",type=int,default=900)
    a=p.parse_args()
    for k in ("blender","fixture","workload"):
        v=getattr(a,k).resolve()
        if not v.is_file(): p.error(str(v))
        setattr(a,k,v)
    reopen=Path(__file__).with_name("bc2_w03_shapekey_reopen.py")
    if not reopen.is_file(): p.error("missing reopen probe")
    a.output=a.output.resolve()
    a.output.mkdir(parents=True,exist_ok=False)
    report={"qualification":False,"rows":[],"hashes":{k:digest(getattr(a,k)) for k in ("blender","fixture","workload")}}
    for bits in itertools.product((0,1),repeat=3):
        name="R09_"+"".join(map(str,bits))
        folder=a.output/name
        folder.mkdir()
        env,_=clean_env()
        env.update(dict(zip(FLAGS,map(str,bits))))
        env.update(BLENDER_SHAPEKEY_LOCAL_TRACE="1",BC2_SHAPEKEY_OUT=str(folder))
        cmd=[str(a.blender),"--factory-startup","--disable-autoexec",str(a.fixture),"--python-exit-code","1","--python",str(a.workload)]
        row=dict(case=name,flags=dict(zip(FLAGS,bits)),status="PLANNED")
        report["rows"].append(row)
        if a.execute:
            try:
                with (folder/"native.log").open("wb") as log:
                    kw={"start_new_session":True} if os.name!="nt" else {"creationflags":subprocess.CREATE_NEW_PROCESS_GROUP}
                    proc=subprocess.Popen(cmd,cwd=folder,env=env,stdout=log,stderr=subprocess.STDOUT,**kw)
                    try: code=wait_sampled(proc,a.timeout,folder/"telemetry.jsonl")
                    except subprocess.TimeoutExpired:
                        terminate_tree(proc)
                        raise
                row["trace"]=inspect((folder/"native.log").read_text(encoding="utf-8",errors="replace"),bits)
                row["workload"]=json.loads((folder/"shape_report.json").read_text(encoding="utf-8"))
                row["status"]="FAIL" if code or row["workload"].get("status")!="COMPLETE_REVIEW_REQUIRED" else ("REVIEW_REQUIRED" if row["trace"]["witnessed"] else "INCOMPLETE")
                if row["status"]=="REVIEW_REQUIRED":
                    saved=folder/"persistence.blend"
                    if not saved.is_file(): raise OSError("missing persistence copy")
                    row["persistence_sha256"]=digest(saved)
                    reopen_cmd=[str(a.blender),"--factory-startup","--disable-autoexec",str(saved),"--python-exit-code","1","--python",str(reopen)]
                    with (folder/"reopen.log").open("wb") as log:
                        proc=subprocess.Popen(reopen_cmd,cwd=folder,env=env,stdout=log,stderr=subprocess.STDOUT,**kw)
                        try: reopen_code=wait_sampled(proc,a.timeout,folder/"reopen_telemetry.jsonl")
                        except subprocess.TimeoutExpired:
                            terminate_tree(proc)
                            raise
                    receipt=json.loads((folder/"reopen_report.json").read_text(encoding="utf-8"))
                    before=snapshots((folder/"native.log").read_text(encoding="utf-8",errors="replace").splitlines())
                    after=snapshots((folder/"reopen.log").read_text(encoding="utf-8",errors="replace").splitlines())
                    row["persistence_verified"]=not reopen_code and receipt.get("status")=="REVIEW_REQUIRED" and before["UNDO_RESTORED"]==after["REOPEN"] and digest(saved)==row["persistence_sha256"]
                    if not row["persistence_verified"]: row["status"]="FAIL"
            except subprocess.TimeoutExpired: row["status"]="TIMEOUT"
            except (OSError,ValueError,KeyError,TypeError): row["status"]="INCOMPLETE"
        (a.output/"manifest.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    if a.execute and all(r["status"]=="REVIEW_REQUIRED" for r in report["rows"]):
        base=report["rows"][0]["workload"]
        report["parity"]=bool(base.get("state")) and bool(base.get("build")) and all(r["workload"].get("state")==base["state"] and r["workload"].get("build")==base.get("build") for r in report["rows"])
        baseline=(a.output/report["rows"][0]["case"]/"native.log").read_text(encoding="utf-8",errors="replace").splitlines()
        for row in report["rows"]:
            lines=(a.output/row["case"]/"native.log").read_text(encoding="utf-8",errors="replace").splitlines()
            row["geometry_oracle"]=compare_geometry(baseline,lines,list(base["state"]))
        report["native_payload_parity"]=all(r["geometry_oracle"]["status"]=="HASH_PARITY" for r in report["rows"])
        report["parity"]=report["parity"] and report["native_payload_parity"]
    (a.output/"manifest.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    return 2 if a.execute and not report.get("parity") else 0
if __name__=="__main__": raise SystemExit(main())
