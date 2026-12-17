"""Two independent BASE diagnostics, never a shared-session or release pass."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import traceback

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT))
from bc2_w03_e2_coordinator import clean_env, digest, terminate_tree, write_json
from bc2_w03_interaction_session import expected_flags, validate_environment, module_for, REGISTRY
from bc2_w03_interaction_boundary import observe, compare

CASES = {"POLYPAINT": ("pp07b_undo_probe.py", "UNDO_undo_report.json"),
         "COMMIT": ("bc2_w03_commit_workload.py", "commit_report.json")}

def native(case, output):
    import bpy
    report = {"case":case,"status":"RUNNING","qualification":False,
              "shared_session":False,"build":bpy.app.build_hash.decode(),"pid":os.getpid()}
    file = output / "tail_receipt.json"
    try:
        start_env = validate_environment("MULTIRES")
        before = observe(bpy)
        script, receipt = CASES[case]
        module = module_for(script, case)
        folder = output / "workload"
        result = (module.execute_case(folder, "UNDO") if case == "POLYPAINT"
                  else module.execute_case(folder))
        report["workload_status"] = result.get("status")
        report["workload_sha256"] = digest(folder / receipt)
        report["boundary"] = compare(before, observe(bpy))
        report["environment_unchanged"] = validate_environment("MULTIRES") == start_env
        if report["boundary"]["errors"] or not report["environment_unchanged"]:
            raise RuntimeError("boundary or environment mismatch")
        if result.get("status") not in ("COMPLETE","COMPLETE_REVIEW_REQUIRED","REVIEW_REQUIRED"):
            raise RuntimeError("workload failed")
        if result.get("build") != report["build"]:
            raise RuntimeError("workload build mismatch")
        report["status"] = "REVIEW_REQUIRED"
    except Exception:
        report.update(status="FAIL",error=traceback.format_exc())
    write_json(file,report)
    if report["status"] != "REVIEW_REQUIRED":
        os._exit(1)
    bpy.ops.wm.quit_blender()
    return None

def host():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("blender","multires","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--timeout",type=int,default=900)
    p.add_argument("--execute",action="store_true")
    a=p.parse_args()
    blender,fixture,output=(getattr(a,k).resolve() for k in ("blender","multires","output"))
    if not blender.is_file() or not fixture.is_file() or fixture.suffix.lower()!=".blend" or not 10<=a.timeout<=1800:
        p.error("invalid inputs or timeout")
    output.mkdir(parents=True,exist_ok=False)
    hashes={"blender":digest(blender),"fixture":digest(fixture)}
    report={"schema":"BC2-FIX08-independent-tail-v1","qualification":False,
            "release_allowed":False,"shared_session":False,"inputs":hashes,"runs":[]}
    target=output/"tail_campaign.json"
    for case,(_,receipt) in CASES.items():
        folder=output/case
        folder.mkdir()
        copy=folder/"fixture.blend"
        command=[str(blender),"--factory-startup","--disable-autoexec",str(copy),
                 "--python-exit-code","1","--python",str(Path(__file__).resolve()),"--",
                 "--bc2-tail-case",case,"--bc2-tail-output",str(folder)]
        env,suppressed=clean_env()
        flags={k:"0" for k in expected_flags("MULTIRES")}
        env.update(flags)
        row={"case":case,"status":"PLANNED","command":command,"flags":flags,
             "suppressed_inherited_keys":sorted(suppressed)}
        report["runs"].append(row)
        write_json(target,report)
        if not a.execute:
            continue
        try:
            shutil.copyfile(fixture,copy)
            if digest(copy)!=hashes["fixture"]:
                raise RuntimeError("fixture copy hash mismatch")
            with (folder/"stdout.log").open("xb") as stdout,(folder/"stderr.log").open("xb") as stderr:
                kwargs={"start_new_session":True} if os.name!="nt" else {"creationflags":subprocess.CREATE_NEW_PROCESS_GROUP}
                proc=subprocess.Popen(command,env=env,cwd=folder,stdout=stdout,stderr=stderr,**kwargs)
                row["pid"]=proc.pid
                try:
                    row["exit_code"]=proc.wait(timeout=a.timeout)
                except subprocess.TimeoutExpired:
                    terminate_tree(proc)
                    raise RuntimeError("native timeout")
            result=json.loads((folder/"tail_receipt.json").read_text(encoding="utf-8"))
            build=result.get("build")
            valid=(row["exit_code"]==0 and result.get("status")=="REVIEW_REQUIRED"
                   and result.get("case")==case and result.get("pid")==proc.pid
                   and result.get("qualification") is False and result.get("shared_session") is False
                   and result.get("environment_unchanged") is True
                   and isinstance(build,str) and 12<=len(build)<=40 and REGISTRY["source_pin"].startswith(build.lower())
                   and result.get("workload_sha256")==digest(folder/"workload"/receipt))
            row["status"]="REVIEW_REQUIRED" if valid else "FAIL"
        except Exception:
            row.update(status="FAIL",error=traceback.format_exc())
        write_json(target,report)
    report["inputs_unchanged"] = digest(blender)==hashes["blender"] and digest(fixture)==hashes["fixture"]
    expected="REVIEW_REQUIRED" if a.execute else "PLANNED"
    report["status"]=expected if report["inputs_unchanged"] and all(r["status"]==expected for r in report["runs"]) else "FAIL"
    write_json(target,report)
    print(target)
    return 0 if report["status"]==expected else 2

if __name__=="__main__":
    if "--" in sys.argv and "--bc2-tail-case" in sys.argv:
        import bpy
        parser=argparse.ArgumentParser()
        parser.add_argument("--bc2-tail-case",choices=tuple(CASES),required=True)
        parser.add_argument("--bc2-tail-output",type=Path,required=True)
        args=parser.parse_args(sys.argv[sys.argv.index("--")+1:])
        bpy.app.timers.register(lambda: native(args.bc2_tail_case,args.bc2_tail_output),first_interval=5.0)
    else:
        raise SystemExit(host())
