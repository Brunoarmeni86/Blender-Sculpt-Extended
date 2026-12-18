"""TEST09 recovery: isolated diagnostics, never shared-session qualification."""
import argparse, json, os, shutil, subprocess, sys, traceback
from pathlib import Path
ROOT=Path(__file__).resolve().parent
sys.path.insert(0,str(ROOT))
from bc2_w03_e2_coordinator import clean_env,digest,terminate_tree,write_json
from bc2_w03_interaction_session import expected_flags,validate_environment,module_for,OUTPUT,REGISTRY
from bc2_w03_interaction_boundary import observe,compare
CASES={
"R01":("MULTIRES","bc2_w03_cache_startup_workload.py","R01",4),
"R02":("MULTIRES","bc2_w03_cache_startup_workload.py","R02",4),
"MASK":("MULTIRES","bc2_w03_mask_workload.py",None,4),
"POLYPAINT":("MULTIRES","pp07b_undo_probe.py","UNDO",5),
"COMMIT":("MULTIRES","bc2_w03_commit_workload.py",None,5),
"COMPACT":("MESH","bc2_w03_compact_workload.py",None,4)}
def native(key,out):
    import bpy
    domain,path,case,_=CASES[key]
    r=dict(case=key,pid=os.getpid(),build=bpy.app.build_hash.decode(),qualification=False,shared_session=False,status="FAIL")
    try:
        env=validate_environment(domain)
        if domain=="MESH": os.environ["BC2_DRAW_DOMAIN"]="MESH"
        before=observe(bpy)
        mod=module_for(path,key)
        folder=out/"workload"
        result=mod.execute_case(case,folder) if key in ("R01","R02") else mod.execute_case(folder,case) if key=="POLYPAINT" else mod.execute_case(folder)
        r["workload_status"]=result.get("status")
        r["receipt_sha256"]=digest(folder/OUTPUT[path])
        r["boundary"]=compare(before,observe(bpy))
        r["environment_unchanged"]=validate_environment(domain)==env
        if result.get("status") in ("COMPLETE","COMPLETE_REVIEW_REQUIRED","REVIEW_REQUIRED") and not r["boundary"]["errors"] and r["environment_unchanged"]:
            r["status"]="REVIEW_REQUIRED"
    except Exception:
        r["error"]=traceback.format_exc()
    write_json(out/"recovery_receipt.json",r)
    if r["status"]!="REVIEW_REQUIRED": os._exit(1)
    bpy.ops.wm.quit_blender()
    return None
def host():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ("blender","multires","mesh","output"): p.add_argument("--"+k,type=Path,required=True)
    p.add_argument("--execute",action="store_true")
    a=p.parse_args()
    inputs={k:getattr(a,k).resolve() for k in ("blender","multires","mesh")}
    hashes={k:digest(v) for k,v in inputs.items()}
    out=a.output.resolve()
    out.mkdir(parents=True,exist_ok=False)
    report=dict(schema="BC2-TEST09-RECOVERY-v1",qualification=False,shared_session=False,inputs=hashes,runs=[])
    target=out/"recovery_campaign.json"
    for key,(domain,path,case,count) in CASES.items():
        for i in range(count):
            if any(digest(v)!=hashes[k] for k,v in inputs.items()):
                report["status"]="INPUT_CHANGED"
                write_json(target,report)
                return 2
            folder=out/f"{key}_{i+1:02d}"
            folder.mkdir()
            copy=folder/"fixture.blend"
            fixture=inputs[domain.lower()]
            env,_=clean_env()
            env.update({k:"0" for k in expected_flags(domain)})
            cmd=[str(inputs["blender"]),"--factory-startup","--disable-autoexec",str(copy),"--python-exit-code","1","--python",str(Path(__file__).resolve()),"--","--bc2-recovery-case",key,"--bc2-recovery-output",str(folder)]
            row=dict(case=key,repeat=i+1,status="PLANNED",command=cmd)
            report["runs"].append(row)
            write_json(target,report)
            if not a.execute: continue
            try:
                shutil.copyfile(fixture,copy)
                if digest(copy)!=hashes[domain.lower()]: raise RuntimeError("copy mismatch")
                with (folder/"stdout.log").open("wb") as stdout,(folder/"stderr.log").open("wb") as stderr:
                    kw={"creationflags":subprocess.CREATE_NEW_PROCESS_GROUP} if os.name=="nt" else {"start_new_session":True}
                    proc=subprocess.Popen(cmd,env=env,cwd=folder,stdout=stdout,stderr=stderr,**kw)
                    try: row["exit_code"]=proc.wait(timeout=900)
                    except subprocess.TimeoutExpired:
                        terminate_tree(proc)
                        raise RuntimeError("timeout")
                r=json.loads((folder/"recovery_receipt.json").read_text())
                build=r.get("build","")
                valid=(row["exit_code"]==0 and r.get("status")=="REVIEW_REQUIRED" and r.get("pid")==proc.pid and r.get("case")==key and r.get("qualification") is False and r.get("shared_session") is False and r.get("environment_unchanged") is True and 12<=len(build)<=40 and REGISTRY["source_pin"].startswith(build.lower()) and r.get("receipt_sha256")==digest(folder/"workload"/OUTPUT[path]))
                row["status"]="REVIEW_REQUIRED" if valid else "FAIL"
            except Exception:
                row.update(status="FAIL",error=traceback.format_exc())
            write_json(target,report)
    report["inputs_unchanged"]=all(digest(v)==hashes[k] for k,v in inputs.items())
    report["status"]="FAIL" if not report["inputs_unchanged"] or any(r["status"]=="FAIL" for r in report["runs"]) else "REVIEW_REQUIRED" if a.execute else "PLANNED"
    write_json(target,report)
    return 2 if report["status"]=="FAIL" else 0
if __name__=="__main__":
    if "--bc2-recovery-case" in sys.argv:
        import bpy
        p=argparse.ArgumentParser()
        p.add_argument("--bc2-recovery-case",choices=CASES,required=True)
        p.add_argument("--bc2-recovery-output",type=Path,required=True)
        a=p.parse_args(sys.argv[sys.argv.index("--")+1:])
        bpy.app.timers.register(lambda:native(a.bc2_recovery_case,a.bc2_recovery_output),first_interval=5.0)
    else:
        raise SystemExit(host())
