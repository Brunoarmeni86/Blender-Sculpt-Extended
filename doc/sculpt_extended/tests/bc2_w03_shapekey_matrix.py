"""R09 isolated eight-way Shape Key diagnostic matrix; no release promotion."""
import argparse, itertools, json, os, re, subprocess
from pathlib import Path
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
    a.output=a.output.resolve()
    a.output.mkdir(parents=True,exist_ok=False)
    report={"qualification":False,"rows":[]}
    for bits in itertools.product((0,1),repeat=3):
        name="R09_"+"".join(map(str,bits))
        folder=a.output/name
        folder.mkdir()
        env={k:v for k,v in os.environ.items() if not k.startswith(("BLENDER_SHAPEKEY_","BLENDER_T1539_","BLENDER_SCULPT_","BLENDER_MULTIRES_","BLENDER_LAYER_","BLENDER_PP","BLENDER_FACESETS_","BLENDER_DRAW_","BLENDER_OSD_"))}
        env.update(dict(zip(FLAGS,map(str,bits))))
        env.update(BLENDER_SHAPEKEY_LOCAL_TRACE="1",BC2_SHAPEKEY_OUT=str(folder))
        cmd=[str(a.blender),"--factory-startup","--disable-autoexec",str(a.fixture),"--python-exit-code","1","--python",str(a.workload)]
        row=dict(case=name,flags=dict(zip(FLAGS,bits)),status="PLANNED")
        report["rows"].append(row)
        if a.execute:
            try:
                with (folder/"native.log").open("wb") as log:
                    result=subprocess.run(cmd,cwd=folder,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=a.timeout)
                row["trace"]=inspect((folder/"native.log").read_text(encoding="utf-8",errors="replace"),bits)
                row["workload"]=json.loads((folder/"shape_report.json").read_text(encoding="utf-8"))
                row["status"]="FAIL" if result.returncode or row["workload"].get("status")!="COMPLETE_REVIEW_REQUIRED" else ("REVIEW_REQUIRED" if row["trace"]["witnessed"] else "INCOMPLETE")
            except subprocess.TimeoutExpired: row["status"]="TIMEOUT"
            except (OSError,ValueError): row["status"]="INCOMPLETE"
        (a.output/"manifest.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    if a.execute and all(r["status"]=="REVIEW_REQUIRED" for r in report["rows"]):
        base=report["rows"][0]["workload"]
        report["parity"]=bool(base.get("state")) and all(r["workload"].get("state")==base["state"] and r["workload"].get("build")==base.get("build") for r in report["rows"])
    (a.output/"manifest.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
    return 2 if a.execute and not report.get("parity") else 0
if __name__=="__main__": raise SystemExit(main())
