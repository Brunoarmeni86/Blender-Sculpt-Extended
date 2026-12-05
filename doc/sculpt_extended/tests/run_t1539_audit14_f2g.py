# SPDX-License-Identifier: GPL-2.0-or-later
"""Run native subdivision fixtures independently; strict process/identity/fingerprint checks."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import time
import unittest

MODES={"BASE_CAT":"CATMULL_CLARK","BASE_LINEAR":"LINEAR","BASE_SIMPLE":"SIMPLE",
       "BASE_L4":"CATMULL_CLARK","LAYER_LEGACY":"CATMULL_CLARK",
       "LAYER_COMPACT":"CATMULL_CLARK","LAYER_COMPACT_EMPTY_EXPERIMENT":"CATMULL_CLARK",
       "L0_REFUSE":"CATMULL_CLARK",
       "L0_LAYER_REFUSE":"CATMULL_CLARK","UNDO":"CATMULL_CLARK",
       "POSITIVE_REFUSE":"CATMULL_CLARK",
       "LAYER_LEGACY_REFUSE":"CATMULL_CLARK","LAYER_COMPACT_REFUSE":"CATMULL_CLARK",
       "REOPEN":"CATMULL_CLARK"}
FIELDS=("native_hash","native_words","cage_hash","metadata_hash","mask_base_hash",
        "mask_master_hash","mask_live_hash","visibility_base_hash","visibility_master_hash",
        "sculpt","top","verts","corners","layers","surface_hash")

def require(ok,msg):
    if not ok:
        raise ValueError(msg)

def dump(path,obj):
    tmp=path.with_suffix(".tmp")
    tmp.write_text(json.dumps(obj,indent=2,allow_nan=False)+"\n",encoding="utf-8")
    tmp.replace(path)

def sha(path):
    h=hashlib.sha256()
    with path.open("rb") as f:
        for part in iter(lambda:f.read(1024*1024),b""):
            h.update(part)
    return h.hexdigest()

def fingerprints(log):
    result={}
    for line in log.splitlines():
        if line.startswith("[MULTIRES_BASE_AUDIT] "):
            row=json.loads(line.split(" ",1)[1])
            label=row["label"]
            require(label not in result,"Duplicate native fingerprint")
            require(row["invalid"]==0 and row["native_available"]==1 and
                    row["pending_coords"]==0 and row["mask_dirty"]==0 and row["surface_read"]==1,
                    "Invalid or incomplete native fingerprint "+label)
            result[label]={k:row[k] for k in FIELDS}
    return result

def parity(a,b):
    return [k for k in FIELDS if a[k]!=b[k]]

def validate_case(folder,case,status,head,binary):
    record=json.loads((folder/"native.json").read_text(encoding="utf-8"))
    require(status==0,"Process failed: "+str(status))
    log=(folder/"stdout.log").read_text(encoding="utf-8")
    require(record["source_head"]==head and record["binary_sha256"]==binary and
            record["case"]==case and record["production_authority"] is False,"Identity mismatch")
    result="PASS_REOPEN" if case=="REOPEN" else "PASS_REFUSAL" if case.endswith("REFUSE") else "PASS_NATIVE"
    require(record["result"]==result and log.count("AUDIT14_F2G_NATIVE_COMPLETE "+case+" "+result)==1,
            "Missing completion")
    fp=fingerprints(log)
    labels={row["label"] for row in record["steps"] if row["top"]>0}
    require(labels==set(fp),"Native fingerprint coverage mismatch")
    ops=record.get("operations",[])
    if case in ("POSITIVE_REFUSE","LAYER_LEGACY_REFUSE","LAYER_COMPACT_REFUSE"):
        require(not parity(fp["before"],fp["after"]),"Native payload changed on refusal")
    elif case=="UNDO":
        require(not parity(fp["L2"],fp["undo"]),"Native Undo mismatch")
        require(not parity(fp["L3"],fp["redo"]),"Native Redo mismatch")
    elif case in ("BASE_CAT","LAYER_LEGACY","LAYER_COMPACT"):
        if case=="BASE_CAT":
            require(not parity(fp["L2"],fp["saved_L2"]),"L2 save changed native payload")
        require(not parity(fp["L3"],fp["saved_L3"]),"L3 save changed native payload")
    if case.endswith("REFUSE"):
        require(len(ops)==1 and ops[0]["after"]==ops[0]["before"],"Missing refusal")
    elif case!="REOPEN":
        target=4 if case=="BASE_L4" else 3
        require([o["after"] for o in ops]==list(range(1,target+1)),"Incomplete subdivision sequence")
    return dict(result=result,fingerprints=fp,operations=ops,
                peak_working_set_bytes=record.get("peak_working_set_bytes"),
                saved=record.get("saved",{}),steps=record["steps"])

def run(args):
    source=args.source.resolve()
    exe=args.blender.resolve()
    head=subprocess.check_output(["git","-C",str(source),"rev-parse","HEAD"],text=True).strip()
    require(head==args.commit,"Wrong source HEAD")
    require(not subprocess.check_output(["git","-C",str(source),"status","--porcelain","--untracked-files=no"],text=True).strip(),"Dirty source")
    binary=sha(exe)
    out=args.root.resolve()/("T153_AUDIT14_F2G_"+time.strftime("%Y%m%d_%H%M%S"))
    out.mkdir(parents=True,exist_ok=False)
    script=source/"doc/sculpt_extended/tests/t1539_audit14_f2g_native.py"
    dump(out/"identity.json",dict(source_head=head,binary_sha256=binary,blender=str(exe)))
    statuses={}
    reports={}
    for case,mode in MODES.items():
        d=out/case
        d.mkdir()
        flags=dict(BSE_F2G_OUT=str(d),BSE_F2G_CASE=case,BSE_F2G_MODE=mode,
                   BSE_F2G_HEAD=head,BSE_F2G_BINARY_SHA=binary,
                   BLENDER_SCULPT_SUBDIVIDE_COMPACT="1" if case.startswith("LAYER_COMPACT") else "0",
                   BLENDER_SCULPT_SUBDIVIDE_COMPACT_EMPTY_EXPERIMENT="1" if case=="LAYER_COMPACT_EMPTY_EXPERIMENT" else "0",
                   BLENDER_SCULPT_SUBDIVIDE_BASE_REJECT_STAGED="1" if case.endswith("REFUSE") else "0")
        cmd=[str(exe),"--factory-startup","--disable-autoexec"]
        input_file=None
        source_case=None
        if case in ("POSITIVE_REFUSE","REOPEN","LAYER_LEGACY_REFUSE","LAYER_COMPACT_REFUSE"):
            source_case=case.removesuffix("_REFUSE") if case.startswith("LAYER_") else "BASE_CAT"
            name="checkpoint_L2.blend" if case=="POSITIVE_REFUSE" else "final_L3.blend"
            input_file=out/source_case/name
            # A native process may have produced a valid saved fixture even
            # if its cross-route parity failed. Use only a verified digest.
            saved_report=reports.get(source_case,{})
            saved_report=saved_report.get("partial") or saved_report
            if not input_file.is_file() or saved_report.get("saved",{}).get(name)!=sha(input_file):
                statuses[case]="DEPENDENCY_FAILED"
                reports[case]=dict(result="NOT_TESTED",error="Missing verified BASE_CAT fixture")
                dump(out/"process_status.json",statuses)
                dump(out/"AUDIT14_F2G_VALIDATION.json",dict(cases=reports,production_authority=False))
                continue
            flags.update(BSE_F2G_INPUT=str(input_file),BSE_F2G_INPUT_SHA=sha(input_file))
            cmd.append(str(input_file))
        env={k:v for k,v in os.environ.items() if not k.startswith(("BLENDER_","T153","T13_","T15_","BSE_F2G_"))}
        env.update(flags)
        cmd+=["--python-exit-code","1","--python",str(script)]
        dump(d/"flags.json",flags)
        try:
            require(sha(exe)==binary,"Binary changed")
            with (d/"stdout.log").open("wb") as stdout,(d/"stderr.log").open("wb") as stderr:
                statuses[case]=subprocess.run(cmd,env=env,stdout=stdout,stderr=stderr,timeout=args.timeout).returncode
            reports[case]=validate_case(d,case,statuses[case],head,binary)
            if input_file:
                source_label="saved_L2" if case=="POSITIVE_REFUSE" else "saved_L3"
                expected=saved_report["fingerprints"][source_label]
                require(not parity(expected,reports[case]["fingerprints"]["before"]),
                        "Fresh-process fingerprint differs from saved source")
            if case in ("LAYER_COMPACT","LAYER_COMPACT_EMPTY_EXPERIMENT") and reports.get("LAYER_LEGACY",{}).get("result")=="PASS_NATIVE":
                old=reports["LAYER_LEGACY"]["fingerprints"]
                new=reports[case]["fingerprints"]
                # Allocation identity and route-specific metadata are not assumed equal.
                fields=("surface_hash","mask_master_hash","visibility_master_hash","top","layers")
                labels=("L1","L2","L3")
                diff={label:[k for k in fields if old[label][k]!=new[label][k]] for label in labels}
                reports[case]["legacy_diff"]=diff
                if case=="LAYER_COMPACT_EMPTY_EXPERIMENT":
                    reports[case]["result"]="OBSERVED_EXPERIMENT"
                else:
                    require(not any(diff.values()),"Compact/legacy parity mismatch: "+str(diff))
        except (OSError,ValueError,TypeError,KeyError,subprocess.TimeoutExpired) as exc:
            statuses.setdefault(case,"TIMEOUT" if isinstance(exc,subprocess.TimeoutExpired) else "ERROR")
            reports[case]=dict(result="FAIL_OR_INCOMPLETE",error=str(exc),partial=reports.get(case))
        dump(out/"process_status.json",statuses)
        dump(out/"AUDIT14_F2G_VALIDATION.json",dict(cases=reports,production_authority=False))
        print("AUDIT14 F2G",case,reports[case]["result"],flush=True)
    passed=all(reports[k]["result"].startswith("PASS_") for k in MODES
               if k!="LAYER_COMPACT_EMPTY_EXPERIMENT")
    report=dict(result="PASS_DIAGNOSTIC" if passed else "REVIEW_REQUIRED",cases=reports,
                production_authority=False,
                not_tested=["direct multi-level C++ call","independent finer Mask setup",
                            "nonzero Sculpt Layer displacement","HR dense Face Sets brush/Visibility edits",
                            "external displacement","L8 memory admission","stock Blender roundtrip"])
    dump(out/"AUDIT14_F2G_VALIDATION.json",report)
    print("AUDIT14 F2G REPORT:",out,flush=True)
    return 0 if passed else 1

class Tests(unittest.TestCase):
    def test_fingerprint_validation(self):
        row={k:1 for k in FIELDS}
        row.update(label="before",invalid=0,native_available=1,pending_coords=0,mask_dirty=0,surface_read=1)
        log="[MULTIRES_BASE_AUDIT] "+json.dumps(row)
        f=fingerprints(log)
        self.assertEqual(parity(f["before"],f["before"]),[])
        changed=dict(f["before"],native_hash=2)
        self.assertEqual(parity(f["before"],changed),["native_hash"])
        with self.assertRaises(ValueError):
            fingerprints(log+"\n"+log)
        row["mask_dirty"]=1
        with self.assertRaises(ValueError):
            fingerprints("[MULTIRES_BASE_AUDIT] "+json.dumps(row))
    def test_matrix(self):
        self.assertEqual(len(MODES),14)
        self.assertEqual({MODES[k] for k in ("BASE_CAT","BASE_LINEAR","BASE_SIMPLE")},
                         {"CATMULL_CLARK","LINEAR","SIMPLE"})

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source",type=Path)
    p.add_argument("--blender",type=Path)
    p.add_argument("--commit")
    p.add_argument("--root",type=Path,default=Path.cwd())
    p.add_argument("--timeout",type=int,default=600)
    p.add_argument("--self-test",action="store_true")
    args=p.parse_args()
    if args.self_test:
        return 0 if unittest.TextTestRunner().run(unittest.defaultTestLoader.loadTestsFromTestCase(Tests)).wasSuccessful() else 1
    if not all((args.source,args.blender,args.commit)) or args.timeout<1:
        p.error("source, blender, commit and positive timeout required")
    return run(args)

if __name__=="__main__":
    raise SystemExit(main())
