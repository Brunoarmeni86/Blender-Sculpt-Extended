"""R07 diagnostic launcher: explicit five-way matrix, no release promotion."""
import argparse, os, json, subprocess, re
from pathlib import Path
from bc2_w03_telemetry import wait_sampled
from bc2_w03_e2_coordinator import clean_env, digest, terminate_tree

FLAGS = ("BLENDER_SCULPT_V4_COMPACT", "BLENDER_SCULPT_V4_COMPACT_HALO",
         "BLENDER_SCULPT_V4_COMPACT_AVOID_DUPLICATE")
MATRIX = {"BASE": (0,0,0), "R07A": (1,0,0), "R07B": (1,1,0),
          "R07C": (1,0,1), "R07ABC": (1,1,1)}

def markers(lines):
    rows = []
    for line in lines:
        if "[SculptMeshV4Compact]" in line or "[SculptMeshV4CompactAdmission]" in line:
            rows.append({"raw": line, "fields": dict(re.findall(r"(\w+)=([\d.]+)", line))})
    return rows

def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("blender", "fixture", "workload", "output"):
        p.add_argument("--"+name, type=Path, required=True)
    p.add_argument("--domain", choices=("MESH","CCG","BMESH"), required=True)
    p.add_argument("--timeout", type=int, default=600)
    p.add_argument("--execute", action="store_true")
    a = p.parse_args()
    for name in ("blender","fixture","workload"):
        path = getattr(a,name).resolve()
        if not path.is_file(): p.error(str(path))
        setattr(a,name,path)
    a.output = a.output.resolve()
    a.output.mkdir(parents=True, exist_ok=False)
    report = {"qualification":False,"domain_requested":a.domain,"domain_verified":False,
              "rows":[], "hashes":{k:digest(getattr(a,k)) for k in ("blender","fixture","workload")}}
    for name, values in MATRIX.items():
        folder = a.output/name
        folder.mkdir()
        env,_ = clean_env()
        env.update({k:str(v) for k,v in zip(FLAGS,values)})
        env.update(BLENDER_SCULPT_V4_COMPACT_TRACE="1", BC2_DRAW_OUT=str(folder),
                   BC2_DRAW_DOMAIN=a.domain)
        cmd = [str(a.blender),"--factory-startup","--disable-autoexec",str(a.fixture),
               "--python-exit-code","1","--python",str(a.workload)]
        row = {"case":name,"flags":dict(zip(FLAGS,values)),"status":"PLANNED","command":cmd}
        report["rows"].append(row)
        if a.execute:
            with (folder/"native.log").open("wb") as log:
                kw = {"start_new_session":True} if os.name!="nt" else {"creationflags":subprocess.CREATE_NEW_PROCESS_GROUP}
                proc = subprocess.Popen(cmd,env=env,cwd=folder,stdout=log,stderr=subprocess.STDOUT,**kw)
                try: row["exit_code"] = wait_sampled(proc,a.timeout,folder/"telemetry.jsonl")
                except subprocess.TimeoutExpired:
                    terminate_tree(proc)
                    row["status"]="TIMEOUT"
            row["markers"]=markers((folder/"native.log").read_text(encoding="utf-8",errors="replace").splitlines())
            active=any(float(m["fields"].get("compact",0))>0 for m in row["markers"])
            row["compact_observed"]=active
            if row["status"]!="TIMEOUT":
                row["status"]="FAIL" if row.get("exit_code")!=0 or (active and (name=="BASE" or a.domain!="MESH")) else "REVIEW_REQUIRED"
                if a.domain=="MESH" and name in ("R07A","R07B") and not active and row["status"]!="FAIL":
                    row["status"]="INCOMPLETE"
        if a.execute and row["status"]=="REVIEW_REQUIRED":
            try:
                payload=json.loads((folder/"draw_report.json").read_text(encoding="utf-8"))
                row["workload"]=payload
                states=payload.get("states",{})
                if payload.get("status")!="REVIEW_REQUIRED" or set(states)!={"BEFORE","AFTER","UNDO","REDO"} or states["BEFORE"]!=states["UNDO"] or states["AFTER"]!=states["REDO"] or states["BEFORE"]==states["AFTER"]:
                    row["status"]="FAIL"
            except (OSError,ValueError,KeyError):
                row["status"]="INCOMPLETE"
        (a.output/"manifest.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    if a.execute and all(r["status"]=="REVIEW_REQUIRED" for r in report["rows"]):
        base=report["rows"][0]["workload"]["states"]
        report["coordinate_parity"]=all(r["workload"]["states"]==base for r in report["rows"])
        if not report["coordinate_parity"]:
            report["rows"][0]["status"]="FAIL"
    (a.output/"manifest.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    return 2 if a.execute and any(r["status"] in ("FAIL","TIMEOUT","INCOMPLETE") for r in report["rows"]) else 0

if __name__=="__main__":
    raise SystemExit(main())
