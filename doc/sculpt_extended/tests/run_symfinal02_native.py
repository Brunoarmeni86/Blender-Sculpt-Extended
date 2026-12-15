# SPDX-License-Identifier: GPL-2.0-or-later
"""One native campaign: qualified baseline, GUI history and detached consumers.
All production flags remain false; failed lanes are retained independently.
"""
import argparse
import itertools
import json
import os
from pathlib import Path
import subprocess
import sys
import time

from full_bse_sym01_process import run_native
from run_full_bse_sym01_native import build_hash_matches
from symfinal02_object_oracle_native import digest

DIRECTIONS = tuple(f"{sign}_{axis}" for axis in "XYZ" for sign in ("NEGATIVE","POSITIVE"))
GUI_CASES = tuple(itertools.product(("EDIT","SCULPT"),("standard","shape","topology"),DIRECTIONS))


def load(path):
    return json.loads(Path(path).read_text(encoding="utf-8-sig"))


def save(path,data):
    temp=path.with_suffix(".tmp")
    temp.write_text(json.dumps(data,indent=2,allow_nan=False)+"\n",encoding="utf-8")
    temp.replace(path)


def bounded_gate(ordinary,corrected,qualification,source,sha):
    # The independent qualification validator is still mandatory.
    phases=corrected.get("phases",{})
    sidecars=[r.get("batch_sidecar") for k,r in phases.items() if k not in ("prepare","refused")]
    return (ordinary.get("result")=="PASS" and ordinary.get("opmatrix") is True and
            ordinary.get("history_only") is False and len(ordinary.get("stages",[]))==214 and
            corrected.get("result")=="PASS" and corrected.get("history_only") is False and
            "surface_stage" in corrected and corrected["surface_stage"] is None and len(phases)==24 and
            len(sidecars)==22 and all(s and s.get("records",0)>0 and s.get("writer_authority") is False
                                     for s in sidecars) and
            qualification.get("result")=="PASS" and qualification.get("source")==source and
            qualification.get("binary_sha256")==sha and
            qualification.get("bounded_native_fixture_qualification") is True and
            qualification.get("interactive_corrected_publication_certified") is False and
            qualification.get("production_recovery_certified") is False)


def scale_plan(quads):
    """Logical lower-bound bytes only, not RSS or native certification."""
    if type(quads) is not int or quads <= 0:
        raise ValueError("positive quad count required")
    grids=4*quads
    rows=[]
    for level in range(3,9):
        side=(1 << (level-1))+1
        samples=grids*side*side
        rows.append(dict(level=level,grids=grids,side=side,samples=samples,
            position_normal_bytes=samples*6*4,
            two_surface_bytes=samples*12*4,
            full_exchange_sample_cap_exceeded=samples>131072,
            staged_binder_sample_cap_exceeded=samples>1048576))
    return rows


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--blender",type=Path,required=True)
    ap.add_argument("--source",type=Path,required=True)
    ap.add_argument("--commit",required=True)
    ap.add_argument("--sha256",required=True)
    ap.add_argument("--out",type=Path,required=True)
    ap.add_argument("--timeout",type=int,default=600)
    ap.add_argument("--skip-gui",action="store_true",help="explicitly incomplete GUI scope")
    ap.add_argument("--scale-quads",type=int,default=24576,
                    help="planning-only base quad count; never allocate this mesh")
    args=ap.parse_args()
    exe=args.blender.resolve(strict=True)
    source=args.source.resolve(strict=True)
    sha=args.sha256.lower()
    if not build_hash_matches(args.commit,args.commit) or digest(exe)!=sha:
        raise RuntimeError("binary/source pin")
    if subprocess.check_output(["git","-C",str(source),"rev-parse","HEAD"],text=True).strip()!=args.commit:
        raise RuntimeError("source checkout pin")
    tests=source/"doc/sculpt_extended/tests"
    root=args.out.resolve()
    root.mkdir(parents=True,exist_ok=False)
    report_path=root/"SYMFINAL02_GATE.json"
    report=dict(schema="bse.symfinal02-native/1",status="INCOMPLETE",source=args.commit,
                binary=str(exe),binary_sha256=sha,bounded_native_fixture_qualification=False,
                production_qualification=False,interactive_corrected_publication_certified=False,
                production_recovery_certified=False,high_resolution_corrected_certified=False,
                production_baking_certified=False,commands={},gui={},driver_sha256=digest(__file__),
                scale_estimate_scope="LOGICAL_DENSE_BYTES_ONLY_NO_NATIVE_ALLOCATION",
                scale_estimates=scale_plan(args.scale_quads))
    save(report_path,report)
    common=["--blender",str(exe),"--expected-binary",sha,"--expected-build-hash",args.commit]
    clean={k:v for k,v in os.environ.items() if not k.upper().startswith(
        ("BLENDER_MULTIRES_","BLENDER_SCULPT_","BSE_","T1539_","BLENDER_LAYER_","BLENDER_SHAPEKEY_"))}

    def run(name,script,options):
        row=report["commands"][name]={"script_sha256":digest(script)}
        command=[sys.executable,str(script),*options]
        row["command"]=command
        start=time.monotonic()
        try:
            if digest(exe)!=sha:
                raise RuntimeError("binary changed before "+name)
            print("SYMFINAL02",name,flush=True)
            with (root/(name+".log")).open("xb") as stream:
                row["exit_code"]=subprocess.run(command,stdout=stream,stderr=subprocess.STDOUT,
                                                cwd=tests,env=clean,check=False).returncode
        except Exception as exc:
            row["error"]=repr(exc)
            row["exit_code"]=-1
        finally:
            row["seconds"]=round(time.monotonic()-start,3)
            save(report_path,report)
        return row["exit_code"]

    def gui_lane(mode,route,direction):
        label=f"{mode}_{route}_{direction}"
        lane=root/"gui"/label
        lane.mkdir(parents=True)
        row=report["gui"][label]={"result":"FAIL"}
        try:
            cfg,tmp=lane/"config",lane/"temp"
            cfg.mkdir()
            tmp.mkdir()
            receipt=lane/"result.json"
            env=dict(clean,BLENDER_USER_CONFIG=str(cfg),TEMP=str(tmp),TMP=str(tmp),TMPDIR=str(tmp),
                     BLENDER_SCULPT_SYMMETRY_REFERENCE_V01="1")
            command=[str(exe),"--factory-startup","--disable-autoexec","--python-exit-code","1",
                     "--python",str(tests/"symfinal01_native02_gui.py"),"--",
                     "--mode",mode,"--route",route,"--direction",direction,"--out",str(receipt),
                     "--expected-binary",sha,"--baseline-push","--quit-after-report"]
            row["command"]=command
            with (lane/"gui.log").open("xb") as stream:
                row["exit_code"]=run_native(command,stream=stream,env=env,timeout=args.timeout,
                                             telemetry=row.setdefault("process",{}))
            native=load(receipt)
            row["native_result"]=native.get("result")
            row["checks"]=native.get("checks",{})
            row["crash_files"]=[str(p.relative_to(lane)) for p in tmp.rglob("*")
                               if p.is_file() and "crash" in p.name.lower()]
            if (row["exit_code"]==0 and native.get("result")=="PASS" and
                build_hash_matches(native.get("build_hash"),args.commit) and
                native.get("binary_unchanged") is True and native.get("binary_sha256")==sha and
                native.get("mode")==mode and native.get("route")==route and
                native.get("direction")==direction and
                native.get("forward_python_undo_enabled") is True and
                set(native.get("states",{})) >= {"before","after","undo1","redo1","undo2","redo2"} and
                row["checks"] and all(row["checks"].values()) and not row["crash_files"]):
                row["result"]="PASS"
        except Exception as exc:
            row["error"]=repr(exc)
        finally:
            save(report_path,report)

    try:
        codes=[run("ordinary",tests/"run_full_bse_sym01_native.py",
                   [*common,"--output",str(root/"ordinary"),"--scope","bse","--opmatrix"]),
               run("corrected",tests/"run_full_bse_sym01_corrected_native.py",
                   [*common,"--out",str(root/"corrected"),"--timeout",str(args.timeout)]),
               run("qualification",tests/"verify_full_bse_sym01_qualification.py",
                   ["--ordinary",str(root/"ordinary/results.json"),"--corrected",str(root/"corrected/summary.json"),
                    "--source",args.commit,"--binary",sha,"--output",str(root/"qualification.json")])]
        corrected={}
        try:
            ordinary=load(root/"ordinary/results.json")
            corrected=load(root/"corrected/summary.json")
            qualification=load(root/"qualification.json")
            report["ordinary_pass"]=sum(x.get("result")=="PASS" for x in ordinary["stages"])
            report["corrected_pass"]=sum(x.get("result")=="PASS" for x in corrected["phases"].values())
            report["bounded_native_fixture_qualification"]=codes==[0,0,0] and bounded_gate(
                ordinary,corrected,qualification,args.commit,sha)
            for name,rows in (("ordinary",ordinary["stages"]),("corrected",corrected["phases"].values())):
                timings=[r.get("process",{}) for r in rows]
                peaks=[r["peak_working_set_bytes"] for r in timings if r.get("peak_working_set_bytes")]
                report[name+"_telemetry"]=dict(seconds=sum(r.get("seconds",0) for r in timings),
                    max_process_peak_working_set_bytes=max(peaks,default=None),samples=len(peaks))
        except Exception as exc:
            report["bounded_gate_error"]=repr(exc)
        save(report_path,report)

        # Only the independently committed and reopened fixture is an
        # input to consumer tests. No seed, no use of an artist file.
        fixture=root/"corrected/published.blend"
        pub=corrected.get("phases",{}).get("publish",{})
        report["consumers"]={}
        if (pub.get("result")=="PASS" and pub.get("native",{}).get("publication_sculpt_persistence_exact") is True
                and corrected.get("source_revision_verified") is True and fixture.is_file()):
            fixture_hash=digest(fixture)
            report["consumer_fixture_sha256"]=fixture_hash
            fargs=[*common,"--fixture",str(fixture),"--expected-fixture",fixture_hash,
                   "--timeout",str(args.timeout)]
            for name,script,extra in (
                    ("object","symfinal02_object_oracle_native.py",["--route","OBJECT"]),
                    ("render","symfinal02_object_oracle_native.py",["--route","RENDER"]),
                    ("bake","symfinal02_bake_native.py",[])):
                code=run(name,tests/script,[*fargs,"--out",str(root/name),*extra])
                try:
                    lane=load(root/name/"summary.json")
                    report["consumers"][name]=dict(exit_code=code,result=lane.get("result"),
                        fixture_unchanged=lane.get("fixture_unchanged"),binary_unchanged=lane.get("binary_unchanged"),
                        process=lane.get("process"))
                except Exception as exc:
                    report["consumers"][name]=dict(exit_code=code,result="FAIL",error=repr(exc))
            report["consumer_fixture_unchanged"]=digest(fixture)==fixture_hash
        else:
            report["consumers"]={k:{"result":"BLOCKED_NO_PERSISTED_PUBLICATION"}
                                 for k in ("object","render","bake")}
            report["consumer_fixture_unchanged"]=False

        if not args.skip_gui:
            for case in GUI_CASES:
                if digest(exe)!=sha:
                    raise RuntimeError("binary changed during GUI campaign")
                gui_lane(*case)
        report["gui_pass"]=sum(r["result"]=="PASS" for r in report["gui"].values())
        report["gui_planned"]=len(GUI_CASES)
        report["gui_scope"]="ORDINARY_AND_MASKED_NOT_CORRECTED"
        all_consumers=(set(report["consumers"])=={"object","render","bake"} and
                       all(r.get("result")=="DIAGNOSTIC_PASS" and r.get("exit_code")==0 and
                           r.get("fixture_unchanged") is True and r.get("binary_unchanged") is True
                           for r in report["consumers"].values()))
        report["status"]="DIAGNOSTIC_PASS" if (
            report["bounded_native_fixture_qualification"] and all_consumers and
            report["consumer_fixture_unchanged"] and report["gui_pass"]==len(GUI_CASES)) else "DIAGNOSTIC_FAIL_OR_INCOMPLETE"
    except Exception as exc:
        report["error"]=repr(exc)
        report["status"]="DIAGNOSTIC_FAIL_OR_INCOMPLETE"
    finally:
        report["binary_unchanged"]=digest(exe)==sha
        if not report["binary_unchanged"]:
            report["status"]="BINARY_CHANGED_INVALID"
            report["bounded_native_fixture_qualification"]=False
        save(report_path,report)
    print(json.dumps({k:v for k,v in report.items() if k not in ("commands","gui")},indent=2),flush=True)
    return int(report["status"]!="DIAGNOSTIC_PASS")


if __name__=="__main__":
    raise SystemExit(main())
