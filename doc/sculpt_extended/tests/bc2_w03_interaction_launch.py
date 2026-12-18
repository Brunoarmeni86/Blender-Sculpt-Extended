"""Host-side opt-in launcher for the fail-closed J5.3-D4 BASE session pilot."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

ROOT=Path(__file__).resolve().parent
from bc2_w03_interaction_session import expected_flags, MAX_CYCLES
from bc2_w03_interaction_verify import verify_receipt
from bc2_w03_e2_coordinator import clean_env, digest, terminate_tree
FIXTURES={"MULTIRES":"multires", "MESH":"mesh", "SHAPEKEY":"shapekey"}

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--blender",type=Path,required=True)
    for name in FIXTURES.values():
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--domain",choices=tuple(FIXTURES),required=True)
    p.add_argument("--output",type=Path,required=True)
    p.add_argument("--timeout",type=int,default=900)
    p.add_argument("--cycles",type=int,choices=range(1,MAX_CYCLES+1),default=1)
    p.add_argument("--execute",action="store_true",help="opt in to disposable BASE diagnostic")
    a=p.parse_args()
    if not 10<=a.timeout<=1800: p.error("timeout must be 10..1800")
    blender=a.blender.resolve()
    fixture=getattr(a,FIXTURES[a.domain]).resolve()
    for path in (blender,fixture):
        if not path.is_file(): p.error("missing: "+str(path))
    if fixture.suffix.lower()!=".blend": p.error("expected .blend fixture")
    output=a.output.resolve()
    output.mkdir(parents=True,exist_ok=False)
    env,suppressed=clean_env()
    # Flags must be fixed before native initialization; never change in-session.
    env.update({flag:"0" for flag in expected_flags(a.domain)})
    script=ROOT/"bc2_w03_interaction_session.py"
    cmd=[str(blender),"--factory-startup","--disable-autoexec",str(fixture),
         "--python-exit-code","1","--python",str(script),"--",
         "--domain",a.domain,"--output",str(output/"native"),"--bc2-cycles",str(a.cycles)]
    report={"schema":"BC2-J5.3-D4-launch-v1","domain":a.domain,"mode":"BASE",
        "qualification":False,"production_promotion":False,"execution":bool(a.execute),
        "status":"PLANNED","command":cmd,"cycles":a.cycles,
        "controlled_flags":{k:env[k] for k in expected_flags(a.domain)},
        "suppressed_inherited_keys":sorted(suppressed),
        "blender_sha256":digest(blender),"fixture_sha256":digest(fixture),
        "script_sha256":digest(script)}
    manifest=output/"launch_manifest.json"
    def save():
        manifest.write_text(json.dumps(report,indent=2),encoding="utf-8")
    save()
    if not a.execute:
        print(str(manifest))
        return 0
    # Work on a private copy; never load the source fixture in Blender.
    import shutil
    copied=output/"fixture.blend"
    shutil.copyfile(fixture,copied)
    if digest(copied)!=report["fixture_sha256"]:
        raise RuntimeError("fixture copy hash mismatch")
    cmd[3]=str(copied)
    report["execution_fixture"]=str(copied)
    save()
    start=time.monotonic()
    with (output/"stdout.log").open("xb") as stdout,(output/"stderr.log").open("xb") as stderr:
        kw={"start_new_session":True} if os.name!="nt" else {"creationflags":getattr(subprocess,"CREATE_NEW_PROCESS_GROUP",0)}
        proc=subprocess.Popen(cmd,cwd=output,env=env,stdout=stdout,stderr=stderr,**kw)
        report["pid"]=proc.pid
        save()
        try:
            code=proc.wait(timeout=a.timeout)
        except subprocess.TimeoutExpired:
            terminate_tree(proc)
            code=proc.wait()
            report["status"]="TIMEOUT"
    report["exit_code"]=code
    report["elapsed_s"]=time.monotonic()-start
    report["fixture_unchanged"]=digest(fixture)==report["fixture_sha256"]
    native=output/"native"/"session_receipt.json"
    if native.is_file():
        try:
            payload=json.loads(native.read_text(encoding="utf-8"))
            report["native_status"]=payload.get("status")
            report["verification_errors"]=verify_receipt(payload,a.domain,proc.pid,native.parent,a.cycles)
            report["same_process"]=not report["verification_errors"]
        except (ValueError,OSError,TypeError,AttributeError,KeyError):
            report["native_status"]="INVALID_RECEIPT"
    if report["status"]!="TIMEOUT":
        report["status"]=("REVIEW_REQUIRED" if code==0 and report["fixture_unchanged"]
           and report.get("native_status")=="COMPLETE_REVIEW_REQUIRED"
           and report.get("verification_errors")==[] else "INCOMPLETE_OR_FAIL")
    save()
    print(str(manifest))
    return 0 if report["status"]=="REVIEW_REQUIRED" else 2

if __name__=="__main__":
    raise SystemExit(main())
