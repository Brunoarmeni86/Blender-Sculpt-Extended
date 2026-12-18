"""R08 four-way commit diagnostic. Requires a native commit workload."""
import argparse, json, os, re, subprocess
from pathlib import Path
from bc2_w03_telemetry import wait_sampled
from bc2_w03_geometry_oracle import compare as compare_geometry
from bc2_w03_e2_coordinator import clean_env, digest, terminate_tree

FLAGS = ("BLENDER_SCULPT_COMMIT_FRAME_CACHE", "BLENDER_SCULPT_COMMIT_WORK_PARALLEL")
MATRIX = {"BASE":(0,0), "R08A":(1,0), "R08B":(0,1), "R08AB":(1,1)}

def inspect(lines, cache, parallel):
    frames, work, resets = [], [], []
    for line in lines:
        fields = dict(re.findall(r"(\w+)=([^\s]+)", line))
        if "[LAYER_COMMIT_FRAME_CACHE_RESET]" in line: resets.append({"raw":line,"fields":fields})
        if "[LAYER_COMMIT_FRAME_CACHE]" in line: frames.append(fields)
        if "[LAYER_COMMIT_WORK_PARALLEL]" in line: work.append(fields)
    errors = []
    for f in frames:
        if f.get("mode") != ("ON" if cache else "OFF"): errors.append("cache mode mismatch")
        try:
            used, capacity = map(int,f["cached"].split("/"))
            if not 0 <= used <= capacity: errors.append("cache capacity exceeded")
        except (KeyError,ValueError): errors.append("invalid cache counters")
    if not parallel and work: errors.append("unexpected parallel marker")
    witnessed = bool(frames) and (not cache or any(int(f.get("hit","0"))>0 for f in frames)) and (not parallel or any(w.get("parallel")=="1" for w in work))
    return {"frames":frames,"work":work,"resets":resets,"errors":errors,"witnessed":witnessed,"ownership_verified":False,"invalidation_verified":False}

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
    a.output=a.output.resolve()
    a.output.mkdir(parents=True,exist_ok=False)
    report={"qualification":False,"rows":[],"hashes":{k:digest(getattr(a,k)) for k in ("blender","fixture","workload")}}
    for name,(cache,parallel) in MATRIX.items():
        folder=a.output/name
        folder.mkdir()
        env,_=clean_env()
        env.update(dict(zip(FLAGS,map(str,(cache,parallel)))))
        env.update(BLENDER_LAYER_RESP_TRACE="1",BC2_COMMIT_OUT=str(folder))
        cmd=[str(a.blender),"--factory-startup","--disable-autoexec",str(a.fixture),"--python-exit-code","1","--python",str(a.workload)]
        row={"case":name,"status":"PLANNED","command":cmd}
        report["rows"].append(row)
        if a.execute:
            with (folder/"native.log").open("wb") as log:
                kw={"start_new_session":True} if os.name!="nt" else {"creationflags":subprocess.CREATE_NEW_PROCESS_GROUP}
                proc=subprocess.Popen(cmd,cwd=folder,env=env,stdout=log,stderr=subprocess.STDOUT,**kw)
                try: row["exit_code"]=wait_sampled(proc,a.timeout,folder/"telemetry.jsonl")
                except subprocess.TimeoutExpired:
                    terminate_tree(proc)
                    row["status"]="TIMEOUT"
            try:
                row["trace"]=inspect((folder/"native.log").read_text(encoding="utf-8",errors="replace").splitlines(),cache,parallel)
                row["workload"]=json.loads((folder/"commit_report.json").read_text(encoding="utf-8"))
                if row["status"]!="TIMEOUT":
                    row["status"]="FAIL" if row.get("exit_code")!=0 or row["trace"]["errors"] or row["workload"].get("status")!="COMPLETE_REVIEW_REQUIRED" else ("REVIEW_REQUIRED" if row["trace"]["witnessed"] else "INCOMPLETE")
            except (OSError,ValueError,KeyError):
                if row["status"]!="TIMEOUT": row["status"]="INCOMPLETE"
        (a.output/"manifest.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    if a.execute and all(r["status"]=="REVIEW_REQUIRED" for r in report["rows"]):
        base=report["rows"][0]["workload"]
        states=base.get("state")
        report["parity"]=bool(states) and bool(base.get("build")) and all(r["workload"].get("state")==states and r["workload"].get("build")==base.get("build") for r in report["rows"])
        baseline=(a.output/"BASE"/"native.log").read_text(encoding="utf-8",errors="replace").splitlines()
        for row in report["rows"]:
            lines=(a.output/row["case"]/"native.log").read_text(encoding="utf-8",errors="replace").splitlines()
            row["geometry_oracle"]=compare_geometry(baseline,lines,list(states or {}))
        report["native_payload_parity"]=all(r["geometry_oracle"]["status"]=="HASH_PARITY" for r in report["rows"])
        report["parity"]=report["parity"] and report["native_payload_parity"]
    (a.output/"manifest.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    return 2 if a.execute and not report.get("parity") else 0
if __name__=="__main__": raise SystemExit(main())
