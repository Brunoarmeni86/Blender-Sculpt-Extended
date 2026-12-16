# SPDX-License-Identifier: GPL-2.0-or-later
"""Native LOW03 probe runner. Requires a built Blender and a persisted corrected fixture.

This qualifies actual probe execution/refusal, not exact corrected subdivision.
Never saves the input file or promotes the geometry-only carrier.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def worker():
    import bpy
    obj = bpy.data.objects.get("SeparateSource")
    require(obj is not None and obj.type == "MESH" and obj.mode == "OBJECT",
            "expected corrected Object-mode fixture SeparateSource")
    require(len(obj.modifiers) == 1, "single modifier required")
    mod = obj.modifiers[0]
    require(mod.type == "MULTIRES", "Multires required")

    def snapshot():
        attr = obj.data.attributes.get(".sculpt_layer_corner_id_v2")
        require(attr is not None and attr.domain == "CORNER", "corner IDs absent")
        return {
            "levels": [mod.total_levels, mod.levels, mod.sculpt_levels, mod.render_levels],
            "layers": [(layer.name, layer.sculpt_uid, layer.residual_stage_count,
                        layer.strength, bool(layer.visible)) for layer in mod.sculpt_layers],
            "ids": [item.value for item in attr.data],
            "vertices": [tuple(v.co) for v in obj.data.vertices],
            "polygons": [tuple(p.vertices) for p in obj.data.polygons],
        }

    before = snapshot()
    require(sum(layer[2] for layer in before["layers"]) > 0, "Low seed absent")
    require(2 <= mod.total_levels < 9, "fixture outside bounded native probe")
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    try:
        result = sorted(bpy.ops.object.multires_subdivide(
            modifier=mod.name, mode="CATMULL_CLARK"))
    except RuntimeError as err:
        result = ["REFUSED", str(err)]
    require(snapshot() == before, "RNA-visible original changed despite refusal")
    print("[SUBCORR03_WORKER] build="+bpy.app.build_hash.decode()+
          " layers="+str(len(before["layers"]))+" low="+str(sum(l[2] for l in before["layers"])), flush=True)
    print("[LOW03_NATIVE_WORKER] original_unchanged=1 result=" + json.dumps(result),
          flush=True)


def marker(log, tag):
    lines = re.findall(r"^\[" + re.escape(tag) + r"\] ([^\r\n]*)", log, re.M)
    require(len(lines) == 1, f"expected one {tag}, found {len(lines)}")
    fields = dict(re.findall(r"(\w+)=(-?\d+)", lines[0]))
    return {key: int(value) for key, value in fields.items()}


def evaluate(log, transfer):
    source = marker(log, "SUBCORR02_LOW03_SOURCE")
    target = marker(log, "SUBCORR02_LOW03_TRANSFER")
    require(source.get("valid") == 1 and source.get("snapshots_valid") == 1 and
            source.get("samples", 0) > 0 and
            source.get("expected_low", 0) > 0 and
            source.get("bound_low") == source.get("expected_low") and
            source.get("published") == 0, "source probe not qualified")
    require(target.get("requested") == int(transfer) and
            target.get("valid") == int(transfer) and
            target.get("geometry_only") == 1 and target.get("rebase") == 0 and
            target.get("published") == 0 and
            target.get("target_level") == source.get("level", -2) + 1,
            "transfer marker invalid")
    require("[LOW03_NATIVE_WORKER] original_unchanged=1" in log,
            "missing RNA refusal witness")
    return {"source": source, "transfer": target, "publication_allowed": False}


def evaluate_retained(log, commit):
    worker_info = re.findall(r"^\[SUBCORR03_WORKER\] build=([0-9a-f]{7,40}) layers=(\d+) low=(\d+)$",log,re.M)
    require(len(worker_info)==1 and commit.startswith(worker_info[0][0]),"native commit mismatch")
    _, count, expected_low = worker_info[0]
    count, expected_low = int(count), int(expected_low)
    require(count>0 and expected_low>0,"invalid corrected fixture witness")
    result = marker(log,"SUBCORR03_RETAINED_CANDIDATE")
    errors = re.findall(r"^\[SUBCORR03_RETAINED_CANDIDATE\][^\n]*?\bmax_error=([^\s]+)",log,re.M)
    require(len(errors)==1,"missing native error metric")
    result["max_error"] = float(errors[0])
    require(math.isfinite(result["max_error"]) and result["max_error"]>=0,"invalid native error metric")
    states = re.findall(r"^\[SUBCORR03_RETAINED_STATE\] isolated=(-?\d+) strength=(-?\d+(?:\.\d+)?) plain=([01]) valid=([01])$",log,re.M)
    expected = {(-2,0.0,0),(-1,0.0,0),(-1,0.0,1)}
    expected.update((i,w,p) for i in range(count) for w in (-1.0,1.0) for p in (0,1))
    seen = [(int(i),float(w),int(p),int(ok)) for i,w,p,ok in states]
    refusal = marker(log,"SUBCORR_VERIFY02_ROLLBACK_WITNESS")
    checks = {
        "native_candidate": result.get("valid")==1 and result.get("published")==0,
        "low_record_count": result.get("low")==expected_low,
        "state_coverage": len(seen)==len(expected) and {(i,w,p) for i,w,p,_ in seen}==expected and result.get("states")==len(expected),
        "native_geometry": bool(seen) and all(ok==1 for _,_,_,ok in seen) and result.get("samples",0)>0,
        "source_rollback": refusal.get("unchanged")==1 and refusal.get("checked_layers")==count and refusal.get("old_level")==refusal.get("current_level"),
        "rna_refusal": "[LOW03_NATIVE_WORKER] original_unchanged=1" in log,
    }
    return {"checks":{key:"PASS" if ok else "FAIL" for key,ok in checks.items()},
            "states":[{"layer":i,"weight":w,"plain":p,"status":"PASS" if ok else "FAIL"} for i,w,p,ok in seen],
            "candidate":result,"publication_allowed":False,
            "inserted_samples":"NOT_OBSERVABLE","undo_redo":"NOT_OBSERVABLE",
            "companion_storage":"NOT_OBSERVABLE","axis_count_independent":"NOT_OBSERVABLE"}

def evaluate_target_reference(log, retained, source):
    """Rounded carrier comparison, not a Low solver or seam continuity proof."""
    expected = {(r["layer"],r["weight"],r["plain"]) for r in retained["states"]}
    side = (1 << (source["level"]-1)) + 1
    target_side = 2*side-1
    require(source["samples"]>0 and source["samples"]%(side*side)==0,"invalid source lattice")
    corners = source["samples"]//(side*side)
    counts = (corners*side*side, corners*(target_side*target_side-side*side),
              corners*(4*target_side-4))
    records = {}
    for line in log.splitlines():
        if not line.startswith("[SUBCORR04_TARGET_REFERENCE] "):
            continue
        fields = dict(re.findall(r"(\w+)=([^\s]+)",line))
        key = (int(fields["isolated"]),float(fields["strength"]),int(fields["plain"]))
        require(key not in records,"duplicate target reference state")
        require(fields["published"]=="0" and fields["rounded_geometry"]=="1" and
                fields["low_rhs"]=="0","invalid reference authority")
        for metric in ("roundtrip_error","retained_error","inserted_error","boundary_error"):
            value = float(fields[metric])
            require(math.isfinite(value) and value>=0,"invalid reference metric")
            fields[metric] = value
        for flag in ("roundtrip","reference","retained_match","inserted_match","boundary_match"):
            require(fields[flag] in ("0","1"),"invalid reference flag")
        complete = (fields["roundtrip"]=="1" and fields["reference"]=="1" and
                    tuple(int(fields[k]) for k in ("retained","inserted","boundary"))==counts)
        records[key] = {"metrics":fields,"reference":"PASS" if complete else "FAIL",
                        **{name:"PASS" if complete and fields[name+"_match"]=="1" else
                           "FAIL" if complete else "NOT_OBSERVABLE"
                           for name in ("retained","inserted","boundary")}}
    coverage = bool(expected) and set(records)==expected and retained["checks"]["state_coverage"]=="PASS"
    def result(name):
        return "PASS" if coverage and all(r[name]=="PASS" for r in records.values()) else "FAIL"
    return {"coverage":"PASS" if coverage else "FAIL",
            "reference":result("reference"),"retained":result("retained"),
            "inserted":result("inserted"),"boundary":result("boundary"),
            "states":[{"layer":k[0],"weight":k[1],"plain":k[2],**r} for k,r in records.items()],
            "scope":"rounded geometric reference only",
            "native_seam_continuity":"NOT_OBSERVABLE","unrounded_low_rhs":"NOT_OBSERVABLE",
            "publication_allowed":False}

def evaluate_local_low(log, retained, source):
    expected = {r["layer"] for r in retained["states"]
                if r["layer"]>=0 and r["weight"]==1.0 and r["plain"]==0}
    old_side = (1 << (source["level"]-1))+1
    side = 2*old_side-1
    require(source["samples"]>0 and source["samples"]%(old_side*old_side)==0,"invalid source lattice")
    corners = source["samples"]//(old_side*old_side)
    states = {}
    for line in log.splitlines():
        if not line.startswith("[SUBCORR04_LOCAL_LOW] "):
            continue
        row = dict(re.findall(r"(\w+)=([^\s]+)",line))
        layer = int(row["isolated"])
        require(layer not in states and layer in expected,"duplicate or unexpected local layer")
        require(row["published"]=="0" and row["rounded_carrier"]=="1","invalid solver authority")
        attempted,solved,replay = (int(row[k]) for k in ("attempted","solved","replay"))
        g,i,outside,examined = (int(row[k]) for k in ("grid","sample","outside","examined"))
        rhs = float(row["rhs_max"])
        require(0<=replay<=solved<=attempted<=1 and outside>=0 and 0<=examined<=33 and
                math.isfinite(rhs) and rhs>=0,"invalid solver counters")
        if attempted:
            x,y = i%side,i//side
            require(0<=g<corners and 0<x<side-1 and 0<y<side-1 and
                    (x%2 or y%2) and rhs>0 and examined>0,"invalid inserted singleton address")
        else:
            require(g==i==-1 and rhs==0 and outside==0,"invalid unexercised witness")
        status = ("PASS" if replay and outside==0 else "FAIL" if attempted else "NOT_EXERCISED")
        states[layer] = {"status":status,"grid":g,"sample":i,"attempted":attempted,
                         "solved":solved,"replay":replay,"outside":outside,"rhs_max":rhs,
                         "examined":examined}
    for layer in expected-set(states):
        states[layer]={"status":"NOT_OBSERVABLE"}
    coverage = bool(expected) and all(v["status"]!="NOT_OBSERVABLE" for v in states.values())
    statuses = {v["status"] for v in states.values()}
    status = ("FAIL" if "FAIL" in statuses else "NOT_OBSERVABLE" if not coverage else
              "PASS" if "PASS" in statuses else "NOT_EXERCISED")
    return {"status":status,"coverage":"PASS" if coverage else "NOT_OBSERVABLE",
            "states":states,"scope":"bounded singleton proposal against rounded carrier",
            "all_inserted_samples":"NOT_OBSERVABLE","coupled_seams":"NOT_OBSERVABLE",
            "publication_allowed":False}

def evaluate_coupled_low(log, retained):
    expected = {r["layer"] for r in retained["states"]
                if r["layer"] >= 0 and r["weight"] == 1.0 and r["plain"] == 0}
    states = {}
    for line in log.splitlines():
        if not line.startswith("[SUBCORR04_COUPLED_LOW] "):
            continue
        row = dict(re.findall(r"(\w+)=([^\s]+)", line))
        layer = int(row["isolated"])
        require(layer in expected and layer not in states, "unexpected or duplicate coupled layer")
        require(all(row[k] == v for k,v in (("internal_seam","1"),
                    ("rounded_carrier","1"),("published","0"))), "invalid coupled authority")
        keys = ("attempted","solved","replay","writers","readers","shared","installed","outside","scanned")
        values = {k:int(row[k]) for k in keys}
        a,s,r,w,n,h,i,o,c = (values[k] for k in keys)
        rhs = float(row["rhs_max"])
        require(0 <= r <= s <= a <= 1 and 0 <= c <= 32 and o >= 0 and
                0 <= i <= 2*s and math.isfinite(rhs) and rhs >= 0,
                "invalid coupled counters")
        if a:
            require(w == 2 and 2 <= h <= n <= 128 and c > 0 and rhs > 0,
                    "missing shared reader closure")
            require(not r or (i == 2 and o == 0), "invalid coupled replay")
        else:
            require(w == n == h == i == o == 0 and rhs == 0, "invalid unexercised witness")
        status = "PASS" if r else "FAIL" if a else "NOT_EXERCISED"
        states[layer] = {"status":status, **values, "rhs_max":rhs}
    for layer in expected-set(states):
        states[layer] = {"status":"NOT_OBSERVABLE"}
    coverage = bool(expected) and all(v["status"] != "NOT_OBSERVABLE" for v in states.values())
    statuses = {v["status"] for v in states.values()}
    status = ("FAIL" if "FAIL" in statuses else "NOT_OBSERVABLE" if not coverage else
              "PASS" if statuses == {"PASS"} else "NOT_EXERCISED")
    return {"status":status, "coverage":"PASS" if coverage else "NOT_OBSERVABLE",
            "states":states, "scope":"two-writer internal PTEX patch seam against rounded carrier",
            "all_inserted_samples":"NOT_OBSERVABLE", "outer_seams":"NOT_OBSERVABLE",
            "publication_allowed":False}

def evaluate_external_seam(log, retained):
    expected = {r["layer"] for r in retained["states"]
                if r["layer"] >= 0 and r["weight"] == 1.0 and r["plain"] == 0}
    states = {}
    keys = ("attempted", "solved", "replay", "readers", "closure",
            "perturbations", "installed", "outside", "scanned")
    for line in log.splitlines():
        if not line.startswith("[SUBCORR04_EXTERNAL_SEAM] "):
            continue
        fields = re.findall(r"(\w+)=([^\s]+)", line)
        row = dict(fields)
        require(len(row) == len(fields), "duplicate external seam field")
        layer = int(row["isolated"])
        require(layer in expected and layer not in states,
                "unexpected or duplicate external seam layer")
        require(all(row[k] == v for k, v in (("external_seam", "1"),
                    ("rounded_carrier", "1"), ("published", "0"))),
                "invalid external seam authority")
        values = {k:int(row[k]) for k in keys}
        a,s,r,n,c,p,i,o,q = (values[k] for k in keys)
        rhs = float(row["rhs_max"])
        require(0 <= r <= s <= a <= 1 and 0 <= q <= 32 and
                0 <= p <= 6*a and 0 <= i <= 2*s and o >= 0 and
                math.isfinite(rhs) and rhs >= 0, "invalid external seam counters")
        if a:
            require(2 <= n <= 128 and c == 2 and q > 0 and rhs > 0,
                    "missing two-face native/canonical closure")
            require(not s or p == 6, "solver ran before six independent perturbations")
            require(not r or (i == 2 and p == 6 and o == 0),
                    "invalid external seam replay")
        else:
            require(n == c == p == i == o == 0 and rhs == 0,
                    "invalid unexercised external seam witness")
        status = "PASS" if r else "FAIL" if a else "NOT_EXERCISED"
        states[layer] = {"status":status, **values, "rhs_max":rhs}
    for layer in expected-set(states):
        states[layer] = {"status":"NOT_OBSERVABLE"}
    coverage = bool(expected) and all(v["status"] != "NOT_OBSERVABLE" for v in states.values())
    statuses = {v["status"] for v in states.values()}
    status = ("FAIL" if "FAIL" in statuses else "NOT_OBSERVABLE" if not coverage else
              "PASS" if statuses == {"PASS"} else "NOT_EXERCISED")
    return {"status":status, "coverage":"PASS" if coverage else "NOT_OBSERVABLE",
            "states":states, "scope":"two-writer external quad PTEX seam against rounded carrier",
            "all_inserted_samples":"NOT_OBSERVABLE", "vertices_nonmanifold_ngons":"NOT_OBSERVABLE",
            "publication_allowed":False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blender", type=Path, required=True)
    parser.add_argument("--blend", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=300)
    parser.add_argument("--retained-candidate", action="store_true")
    parser.add_argument("--target-reference", action="store_true")
    parser.add_argument("--local-low", action="store_true")
    parser.add_argument("--coupled-low", action="store_true")
    parser.add_argument("--external-seam", action="store_true")
    parser.add_argument("--native-commit")
    parser.add_argument("--native-sha256")
    args = parser.parse_args()
    blender = args.blender.resolve(strict=True)
    if args.retained_candidate or args.target_reference or args.local_low or args.coupled_low or args.external_seam:
        require(args.native_commit and re.fullmatch(r"[0-9a-f]{40}",args.native_commit) and
                args.native_sha256 and re.fullmatch(r"[0-9a-f]{64}",args.native_sha256),
                "candidate requires a pinned native commit and SHA256")
        require(hashlib.sha256(blender.read_bytes()).hexdigest()==args.native_sha256,"binary digest mismatch")
    blend = args.blend.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    initial = hashlib.sha256(blend.read_bytes()).hexdigest()
    report = {"fixture_sha256": initial, "production_authority": False, "cases": {},
              "native_commit":args.native_commit,"native_sha256":args.native_sha256}
    try:
        profiles = [("SOURCE", False), ("TRANSFER", True)]
        if args.retained_candidate:
            profiles.append(("RETAINED", False))
        if args.target_reference:
            profiles.append(("TARGET_REFERENCE", False))
        if args.local_low:
            profiles.append(("LOCAL_LOW", False))
        if args.coupled_low:
            profiles.append(("COUPLED_LOW", False))
        if args.external_seam:
            profiles.append(("EXTERNAL_SEAM", False))
        for name, transfer in profiles:
            try:
                env = dict(os.environ)
                for key in list(env):
                    if key.upper().startswith(("BLENDER_SUBCORR_", "BLENDER_SCULPT_SUBDIVIDE_")):
                        env.pop(key)
                env["BLENDER_SUBCORR_VERIFY02_TRACE"] = "1"
                env["BLENDER_SUBCORR_LOW03_SOURCE_PROBE"] = "1"
                if transfer:
                    env["BLENDER_SUBCORR_LOW03_TRANSFER_PROBE"] = "1"
                if name in ("RETAINED","TARGET_REFERENCE","LOCAL_LOW","COUPLED_LOW","EXTERNAL_SEAM"):
                    env["BLENDER_SUBCORR_RETAINED_CANDIDATE_PROBE"] = "1"
                    env["BLENDER_SCULPT_SUBDIVIDE_PRESERVE_RETAINED"] = "1"
                if name in ("TARGET_REFERENCE","LOCAL_LOW","COUPLED_LOW","EXTERNAL_SEAM"):
                    env["BLENDER_SUBCORR_TARGET_REFERENCE_PROBE"] = "1"
                if name == "LOCAL_LOW":
                    env["BLENDER_SUBCORR_LOCAL_LOW_PROBE"] = "1"
                if name == "COUPLED_LOW":
                    env["BLENDER_SUBCORR_COUPLED_LOW_PROBE"] = "1"
                if name == "EXTERNAL_SEAM":
                    env["BLENDER_SUBCORR_EXTERNAL_SEAM_PROBE"] = "1"
                command = [str(blender), "-b", str(blend), "--python-exit-code", "17",
                           "--python", str(Path(__file__).resolve()), "--", "--worker"]
                result = subprocess.run(command, env=env, stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT, timeout=args.timeout,
                                        encoding="utf-8", errors="replace")
                (output / (name + ".log")).write_text(result.stdout, encoding="utf-8")
                # Preserve raw native evidence even if a later strict parser refuses it.
                report["cases"][name] = {
                    "native_evidence": [line for line in result.stdout.splitlines()
                                        if line.startswith(("[SUBCORR", "[LOW03_NATIVE_WORKER]"))],
                    "native_exit": result.returncode,
                }
                require(result.returncode == 0, f"{name}: Blender exit {result.returncode}")
                report["cases"][name].update(evaluate(result.stdout, transfer))
                if name in ("RETAINED","TARGET_REFERENCE","LOCAL_LOW","COUPLED_LOW","EXTERNAL_SEAM"):
                    retained = evaluate_retained(result.stdout,args.native_commit)
                    report["cases"][name]["retained"] = retained
                    if name in ("TARGET_REFERENCE","LOCAL_LOW","COUPLED_LOW","EXTERNAL_SEAM"):
                        target = evaluate_target_reference(result.stdout,retained,report["cases"][name]["source"])
                        report["cases"][name]["target_reference"] = target
                        if name == "LOCAL_LOW":
                            local = evaluate_local_low(result.stdout,retained,report["cases"][name]["source"])
                            report["cases"][name]["local_low"] = local
                            require(local["status"]=="PASS","singleton solver failed or not exercised")
                        elif name == "COUPLED_LOW":
                            coupled = evaluate_coupled_low(result.stdout,retained)
                            report["cases"][name]["coupled_low"] = coupled
                            require(coupled["status"]=="PASS","coupled solver failed or not exercised on every isolated layer")
                        elif name == "EXTERNAL_SEAM":
                            external = evaluate_external_seam(result.stdout,retained)
                            report["cases"][name]["external_seam"] = external
                            require(external["status"]=="PASS",
                                    "external seam failed or not exercised on every isolated layer")
                        else:
                            require(all(target[k]=="PASS" for k in ("coverage","reference","retained","inserted","boundary")),"target reference mismatch or incomplete coverage")
                    require(all(s=="PASS" for s in retained["checks"].values()),"retained candidate not qualified")
                require(hashlib.sha256(blend.read_bytes()).hexdigest() == initial,
                        "input blend modified")
            except Exception as err:
                report["cases"].setdefault(name,{})["error"] = str(err)
            require(hashlib.sha256(blend.read_bytes()).hexdigest()==initial,"input blend modified")
        require(all("error" not in case for case in report["cases"].values()),"one or more diagnostic cases failed")
        report["status"] = "DIAGNOSTIC_PASS"
    except Exception as err:
        report["status"] = "DIAGNOSTIC_FAIL"
        report["error"] = str(err)
        raise
    finally:
        (output / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    if "--" in sys.argv and sys.argv[sys.argv.index("--") + 1:] == ["--worker"]:
        worker()
    else:
        main()
