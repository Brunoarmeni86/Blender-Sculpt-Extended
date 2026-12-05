# SPDX-License-Identifier: GPL-2.0-or-later
"""Run the isolated AUDIT11 native matrix and validate exact diagnostic evidence."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import statistics
import subprocess
import sys
import time
import unittest

CASES={
    "GLOBAL":       ("1","0","0","0","0","1"),
    "LOCAL_BASE":   ("0","0","0","0","0","1"),
    "REUSE":        ("0","1","0","0","0","1"),
    "NUMERIC":      ("0","1","1","0","0","1"),
    "BINDING":      ("0","1","0","1","0","1"),
    "INDEX_VERIFY": ("0","1","0","0","1","1"),
    "INDEX_FAST":   ("0","1","0","0","1","0"),
    "ALL":          ("0","1","1","1","1","0"),
    "ALL_VERIFY":   ("0","1","1","1","1","1"),
}
TAG_CASES={"TAG_BOTH_DRIVER":"BOTH","TAG_SYNC_ONLY":"SYNC_ONLY",
           "TAG_PARAMETERS_ONLY":"PARAMETERS_ONLY"}
NAMES=("BLENDER_SHAPEKEY_FORCE_GLOBAL","BLENDER_SHAPEKEY_REUSE_PREPARED",
       "BLENDER_OSD_INCREMENTAL_CPU","BLENDER_SHAPEKEY_REUSE_DISPLACEMENT",
       "BLENDER_SHAPEKEY_PBVH_INDEX","BLENDER_SHAPEKEY_PBVH_INDEX_VERIFY")
FIXED={
    "T1539_AUDIT11_FIXTURE":"1","BLENDER_SHAPEKEY_LOCAL_TRACE":"1",
    "BLENDER_SHAPEKEY_DIRTY_SUPPORT":"0","BLENDER_SHAPEKEY_LOCAL_MAX_PERCENT":"100",
    "BLENDER_MULTIRES_SURFACE_AUDIT03":"1","BLENDER_MULTIRES_REGION_WRITER_T1534":"OFF",
    "BLENDER_MULTIRES_PUBLICATION_T1538":"0","BLENDER_MULTIRES_PUBLICATION_FAULT_T1538":"",
    "BLENDER_MULTIRES_FLUSH_REFUSE_AUDIT04":"0","BLENDER_MULTIRES_SPARSE_PREWRITE_SHADOW_T1539":"0",
    "BLENDER_MULTIRES_SPARSE_PARALLEL_SHADOW_T1539":"0","BLENDER_MULTIRES_SPARSE_COVERAGE_SHADOW_T1539":"0",
    "BLENDER_MULTIRES_RECOVERY_FATAL_FIXTURE_T1539":"0",
    "BLENDER_MULTIRES_MUTATION_BATCH_PROBE_T1539":"1","BLENDER_MULTIRES_MUTATION_BATCH_INJECT_T1539":"0",
    "BLENDER_MULTIRES_LIFETIME_PROBE_T1539":"1","BLENDER_T1539_CCG_BUILD_FAULT":"",
}
LABELS=("initial","s1","s2","s3","s4","s5","s6","repeat","range","refused","reenter")
FIELDS=("native_hash","native_words","cage_hash","metadata_hash","mask_base_hash",
        "mask_master_hash","mask_live_hash","visibility_base_hash","visibility_master_hash",
        "sculpt","top","verts","corners","layers","surface_hash")
PROTECTION=("native_hash","native_words","mask_base_hash","mask_master_hash",
            "mask_live_hash","visibility_base_hash","visibility_master_hash")
def require(ok,msg):
    if not ok: raise ValueError(msg)
def dump(path,obj):
    path.write_text(json.dumps(obj,indent=2,allow_nan=False)+"\n",encoding="utf-8")
def sha(path):
    digest=hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024*1024),b""): digest.update(chunk)
    return digest.hexdigest()
def fingerprints(log):
    rows={}
    for line in log.splitlines():
        if line.startswith("[MULTIRES_BASE_AUDIT] "):
            row=json.loads(line.split(" ",1)[1])
            label=row.get("label")
            if label not in LABELS: continue
            require(label not in rows,"duplicate fingerprint "+label)
            require(row["invalid"]==0 and row["native_available"]==1 and
                    row["pending_coords"]==0 and row["mask_dirty"]==0 and row["surface_read"]==1,
                    "invalid native state "+label)
            rows[label]={k:row[k] for k in FIELDS}
    require(set(rows)==set(LABELS),"missing native fingerprints")
    return rows
def evidence(case,log):
    local=log.count("[SHAPEKEY_LOCAL]")
    tokens={"local":local,"reuse":log.count("[SHAPEKEY_OSD] mode=PREPARED_REUSE"),
            "numeric":log.count("[OSD_EXACT_CPU] upload=SKIP")+log.count("[OSD_EXACT_CPU] upload=RUNS"),
            "binding":log.count("[SHAPEKEY_DISPLACEMENT] mode=REUSE"),
            "index_verify":log.count("[SHAPEKEY_PBVH_INDEX] mode=VERIFY"),
            "index_fast":log.count("[SHAPEKEY_PBVH_INDEX] mode=FAST")}
    wanted={"GLOBAL":[],"LOCAL_BASE":["local"],"REUSE":["local","reuse"],
            "NUMERIC":["local","reuse","numeric"],"BINDING":["local","reuse","binding"],
            "INDEX_VERIFY":["local","reuse","index_verify"],
            "INDEX_FAST":["local","reuse","index_fast"],
            "ALL":["local","reuse","numeric","binding","index_fast"],
            "ALL_VERIFY":["local","reuse","numeric","binding","index_verify"]}[case]
    missing=[k for k in wanted if not tokens[k]]
    if case=="GLOBAL" and local: missing.append("unexpected local route")
    if case in ("LOCAL_BASE","REUSE","NUMERIC","BINDING") and (
            tokens["index_verify"] or tokens["index_fast"]):
        missing.append("unexpected indexed route")
    if case in ("INDEX_VERIFY","ALL_VERIFY") and tokens["index_fast"]:
        missing.append("unexpected unverified index")
    if case in ("INDEX_FAST","ALL") and tokens["index_verify"]:
        missing.append("unexpected verified index")
    return dict(counts=tokens,missing=missing)
def check_lifetime_trace(path):
    lines=path.read_text(encoding="utf-8").splitlines()
    require(bool(lines) and lines[-1].startswith("END,"),"missing native lifetime footer")
    require(lines[-1]=="END,"+str(len(lines)-1),"lifetime count mismatch")
    phases=[]
    for i,line in enumerate(lines[:-1],1):
        fields=line.split(",")
        require(len(fields)==5 and fields[0]=="D4" and fields[1]==str(i)
                and fields[3] in ("0","1") and fields[4]=="0","invalid native lifetime record")
        phases.append(fields[2])
    require(not any(p in phases for p in ("CCG_BIND_DURING_BATCH","EVICT_DURING_BATCH",
        "CCG_BIND_DURING_EXCLUSIVE","EVICT_DURING_EXCLUSIVE","PBVH_CCG_BINDING_MISMATCH",
        "SHAPEKEY_PBVH_WITNESS_INVALID")),"native lifetime conflict")
    require("SHAPEKEY_TRANSACTION" in phases,"no Shape Key transaction evidence")
    return len(phases)

def validate_extended(root,statuses):
    result={}
    baseline=None
    for case in ("GLOBAL","ALL_VERIFY"):
        try:
            d=root/case
            require(statuses.get(case+"_REOPEN")==0,"missing successful fresh-process reopen")
            live=json.loads((d/"extended.json").read_text(encoding="utf-8"))
            reopened=json.loads((d/"reopen.json").read_text(encoding="utf-8"))
            require(live["result"]=="PASS_EXTENDED_LIVE" and live["secondary_refusals"]==4
                    and live["mask_undo"] and live["mask_redo"],"incomplete extended evidence")
            require(reopened["result"]=="PASS_REOPEN_ANIMATION" and
                    reopened["saved_sha256"]==live["saved_sha256"]==sha(d/"extended.blend") and
                    reopened["channels"]==live["channels"],"reopen mismatch")
            require((d/"stdout.log").read_text(encoding="utf-8").count("AUDIT11_EXTENDED_COMPLETE")==1
                    and (d/"reopen_stdout.log").read_text(encoding="utf-8").count("AUDIT11_REOPEN_COMPLETE")==1,
                    "missing extended/reopen completion")
            compared=(live["channels"],reopened["animated_channels"],live["value"])
            if case=="GLOBAL": baseline=compared
            require(compared==baseline,"extended channel mismatch against GLOBAL")
            result[case]=dict(result="PASS_EXTENDED_DIAGNOSTIC",channels=live["channels"])
        except (OSError,ValueError,TypeError,KeyError) as exc:
            result[case]=dict(result="INCOMPLETE_OR_FAILED",error=str(exc))
    return result

def evaluated_key_parity(native):
    if native.get("evaluated_key_schema")!=1:
        return None  # Older archives did not record this evidence.
    return all(s.get("evaluated_valid") is True and s.get("evaluated_value")==s["target"]
               for s in native["steps"])

def tag_lifetime(log):
    """Count complete per-setter UPDATE windows, not pointer-address reuse."""
    import re
    current=None
    retired=0
    ready=0
    sites={}
    publications=[]
    modifier_copies=[]
    customdata_copies=[]
    rows={}
    for line in log.splitlines():
        if line.startswith("AUDIT12_PHASE "):
            _,label,phase=line.split()
            if phase=="SETTER_END":
                current=label
                retired=ready=0
                sites={}
                publications=[]
                modifier_copies=[]
                customdata_copies=[]
            elif phase=="UPDATE_END" and current==label:
                rows[label]=dict(retired=retired,ready=ready,retirement_requests=sites,
                                 publications=publications,modifier_copies=modifier_copies,
                                 customdata_copies=customdata_copies)
                current=None
        elif current is not None:
            if re.match(r"\[AUDIT12_CCG_LIFETIME\] phase=RETIRE ",line): retired+=1
            if re.match(r"\[AUDIT12_CCG_LIFETIME\] phase=READY ",line): ready+=1
            site=re.fullmatch(r"\[AUDIT12_GRAPH_RETIRE\] site=(COPY_BACKUP|MESH_DATA_UPDATE|SCULPT_BEFORE_EVAL) authority=0",line)
            if site:
                key=site.group(1)
                sites[key]=sites.get(key,0)+1
            if line.startswith("[AUDIT12_GRAPH_PUBLICATION] "):
                fields=dict(part.split("=",1) for part in line.split()[1:])
                keys=("graph","relations","batch","serial","owner","source","member",
                      "target_bits","attempts","mixed","external","single_root","active",
                      "viewport","authority")
                require(set(fields)==set(keys),"invalid graph provenance fields")
                record={k:int(fields[k]) for k in keys}
                require(record["authority"]==0 and
                        all(record[k] in (0,1) for k in
                            ("mixed","external","single_root","active","viewport")),
                        "invalid graph provenance authority")
                require(not record["single_root"] or
                        (not record["mixed"] and not record["external"] and
                         all(record[k]>0 for k in
                             ("graph","relations","batch","serial","owner","source","member","attempts"))),
                        "inconsistent single-root evidence")
                publications.append(record)
            if line.startswith("[AUDIT14_MODIFIER_COPY] "):
                import math
                fields=dict(part.split("=",1) for part in line.split()[1:])
                domains=("descriptors","layer_base","layer_disp","layer_hidden","color","facesets")
                require(set(fields)==set(domains+("coe","ms","authority")),
                        "invalid modifier copy record")
                record={k:int(fields[k]) for k in domains+("coe","authority")}
                record["ms"]=float(fields["ms"])
                require(record["authority"]==0 and record["coe"] in (0,1) and
                        all(record[k]>=0 for k in domains) and
                        math.isfinite(record["ms"]) and record["ms"]>=0,
                        "invalid modifier copy measurements")
                record["total_payload_allocation_bytes"]=sum(record[k] for k in domains)
                modifier_copies.append(record)
            if line.startswith("[AUDIT14_CUSTOMDATA_COPY] "):
                import math
                fields=dict(part.split("=",1) for part in line.split()[1:])
                require(set(fields)=={"domain","grids","payload","hidden","ms","authority"},
                        "invalid CustomData copy fields")
                record={k:int(fields[k]) for k in ("grids","payload","hidden","authority")}
                record["domain"]=fields["domain"]
                record["ms"]=float(fields["ms"])
                require(record["authority"]==0 and record["domain"] in ("MDISPS","GRID_MASK")
                        and all(record[k]>=0 for k in ("grids","payload","hidden"))
                        and math.isfinite(record["ms"]) and record["ms"]>=0
                        and (record["domain"]!="GRID_MASK" or record["hidden"]==0),
                        "invalid CustomData copy measurements")
                customdata_copies.append(record)
    return rows

def coarse_outputs(native):
    if native.get("coarse_output_schema")!=1:
        return None
    rows=native["coarse_outputs"]
    require(set(rows)==set(LABELS),"missing exact coarse output")
    for row in rows.values():
        sizes=row["sizes"]
        require(len(sizes)==4 and all(isinstance(v,int) and v>=0 for v in sizes),
                "invalid coarse sizes")
        v,e,f,c=sizes
        for key,count in (("positions",v*3),("corners",c),("edges",e*2),
                          ("face_starts",f),("face_sizes",f)):
            require(len(bytes.fromhex(row[key]))==count*4,"invalid coarse byte length")
    return rows

def compare_coarse(native,baseline):
    now=coarse_outputs(native)
    if now is None or baseline is None:
        return None
    return {label:[key for key in now[label] if now[label][key]!=baseline[label][key]]
            for label in LABELS if now[label]!=baseline[label]}

def validate_tag_routes(root,statuses,baseline,baseline_coarse):
    results={}
    coalesced_reference=None
    for case,route in TAG_CASES.items():
        d=root/case
        if not d.exists(): continue
        try:
            require(statuses.get(case)==0,"tag probe process failed")
            native=json.loads((d/"native.json").read_text(encoding="utf-8"))
            log=(d/"stdout.log").read_text(encoding="utf-8")
            require(native["result"]=="COMPLETE_NATIVE" and
                    log.count("AUDIT11_NATIVE_COMPLETE")==1,"incomplete tag probe")
            require(baseline is not None,"missing GLOBAL scalar reference")
            identity={k:native[k] for k in ("source_head","binary_sha256","fixture_sha256","level","vertex")}
            require(identity==baseline[0],"tag probe identity mismatch")
            f=fingerprints(log)
            diff={label:[k for k in FIELDS if f[label][k]!=baseline[1][label][k]] for label in LABELS}
            diff={k:v for k,v in diff.items() if v}
            expected={"BOTH":"sync=1 parameters=1","SYNC_ONLY":"sync=1 parameters=0",
                      "PARAMETERS_ONLY":"sync=0 parameters=1"}[route]
            require(log.count("[AUDIT12_KEY_TAG] "+expected+" authority=0")>=6,
                    "tag intervention not exercised")
            require(check_lifetime_trace(d/"native_batch.jsonl")>0,"missing lifetime evidence")
            lifetime=tag_lifetime(log)
            require(all(label in lifetime for label in ("s1","s2","s3","s4","s5","s6")),
                    "missing update windows")
            require([s["label"] for s in native["steps"]]==
                    ["s1","s2","s3","s4","s5","s6","repeat","reenter"],
                    "missing driver probe steps")
            parity=evaluated_key_parity(native)
            require(parity is not None,"missing evaluated Key evidence")
            require(native.get("driver_probe") is True,"missing external driver fixture")
            driver_parity=all(s.get("consumer_value")==s["target"] for s in native["steps"])
            coalesced=native.get("coalesced")
            coalesced_result=None
            if coalesced is not None:
                require(log.count("AUDIT12_COALESCED_BEGIN")==1 and
                        log.count("AUDIT12_COALESCED_END")==1,"incomplete coalesced probe")
                phase=log.split("AUDIT12_COALESCED_BEGIN",1)[1].split(
                    "AUDIT12_COALESCED_END",1)[0]
                local_roots=phase.count("[AUDIT12_KEY_TAG]")
                active_records=[r for r in lifetime.get("coalesced",{}).get("publications",[])
                                if r["active"] and r["viewport"]]
                mixed=any(r["mixed"] and not r["single_root"] for r in active_records)
                if route=="BOTH": coalesced_reference=coalesced["coarse"]
                coalesced_result=dict(local_roots=local_roots,active_records=active_records,
                    mixed_observed=mixed,provenance=("MIXED_OBSERVED" if local_roots==2 and mixed else
                        "NOT_EXERCISED" if local_roots!=2 else "MISSING_MIXED_EVIDENCE"),
                    scalar_parity=coalesced["actual"]==coalesced["target"]==
                        coalesced["evaluated_value"]==coalesced["consumer_value"] and
                        coalesced["evaluated_valid"] is True,
                    coarse_parity=coalesced_reference is not None and
                        coalesced["coarse"]==coalesced_reference)
            results[case]=dict(result="OBSERVED_NOT_AUTHORIZED",fingerprint_diff=diff,
                evaluated_key_parity=parity,driver_parity=driver_parity,
                coarse_diff=compare_coarse(native,baseline_coarse),
                coalesced=coalesced_result,
                driver_values={s["label"]:s.get("consumer_value") for s in native["steps"]},
                lifetime=lifetime,production_authority=False)
        except (OSError,ValueError,TypeError,KeyError) as exc:
            results[case]=dict(result="INCOMPLETE_OR_FAILED",error=str(exc),production_authority=False)
    return results

def validate(root):
    results={}
    baseline=None
    baseline_coarse=None
    identity_record=json.loads((root/"identity.json").read_text(encoding="utf-8"))
    statuses=json.loads((root/"process_status.json").read_text(encoding="utf-8"))
    for case in CASES:
        d=root/case
        try:
            native=json.loads((d/"native.json").read_text(encoding="utf-8"))
            log=(d/"stdout.log").read_text(encoding="utf-8",errors="strict")
            require(native["result"]=="COMPLETE_NATIVE" and native["refusal"] and
                    log.count("AUDIT11_NATIVE_COMPLETE")==1,"incomplete native run")
            f=fingerprints(log)
            require(f["initial"]["surface_hash"]!=f["s1"]["surface_hash"],"no geometric response")
            require(f["s6"]==f["repeat"],"same value changed fingerprint")
            require(f["range"]==f["refused"],"refusal changed fingerprint")
            require(all(all(f[label][k]==f["initial"][k] for k in PROTECTION) for label in LABELS),
                    "protected master/mask/visibility changed during scalar control")
            identity={k:native[k] for k in ("source_head","binary_sha256","fixture_sha256","level","vertex")}
            require(all(identity[k]==identity_record[k] for k in ("source_head","binary_sha256","fixture_sha256","level")),
                    "campaign identity mismatch")
            if case=="GLOBAL":
                baseline=(identity,f)
                baseline_coarse=coarse_outputs(native)
            require(baseline is not None and identity==baseline[0],"baseline identity mismatch")
            # A completed scalar reference survives a later extended crash.
            # Do not mark the crashed process PASS or fabricate a lifetime footer.
            if statuses.get(case)!=0:
                results[case]=dict(result="SCALAR_COMPLETE_PROCESS_FAILED",
                    evaluated_key_parity=evaluated_key_parity(native),
                    lifetime=tag_lifetime(log))
                continue
            lifetime_records=check_lifetime_trace(d/"native_batch.jsonl")
            require(evaluated_key_parity(native) is not False,"evaluated Key stale")
            diff={label:[k for k in FIELDS if f[label][k]!=baseline[1][label][k]] for label in LABELS}
            diff={k:v for k,v in diff.items() if v}
            coverage=evidence(case,log)
            coarse_diff=compare_coarse(native,baseline_coarse)
            steps=native["steps"]
            require([s["label"] for s in steps]==["s1","s2","s3","s4","s5","s6","repeat","reenter"],
                    "missing or reordered timing steps")
            require(all(s["target"]==s["actual"] and all(math.isfinite(s[k]) and s[k]>=0
                        for k in ("setter_ms","total_ms")) for s in steps),"invalid timings")
            steady=[s for s in steps if s["label"] in ("s3","s4","s5","s6")]
            results[case]=dict(result="PASS_DIAGNOSTIC" if not diff and not coarse_diff and not coverage["missing"] else
                "BASELINE_MISMATCH" if "initial" in diff or (coarse_diff and "initial" in coarse_diff) else
                "MISMATCH" if diff or coarse_diff else "NOT_EXERCISED",diff=diff,
                coarse_diff=coarse_diff,coverage=coverage,
                lifetime_records=lifetime_records,
                evaluated_key_parity=evaluated_key_parity(native),lifetime=tag_lifetime(log),
                median_setter_ms=statistics.median(s["setter_ms"] for s in steady),
                median_total_ms=statistics.median(s["total_ms"] for s in steady))
        except (OSError,ValueError,KeyError,TypeError) as exc:
            results[case]=dict(result="INCOMPLETE_OR_FAILED",error=str(exc))
    extended=validate_extended(root,statuses)
    return dict(result="PASS_DIAGNOSTIC_MATRIX" if all(v["result"]=="PASS_DIAGNOSTIC"
            for v in results.values()) and all(v["result"]=="PASS_EXTENDED_DIAGNOSTIC"
            for v in extended.values()) else "REVIEW_REQUIRED",production_authority=False,
            cases=results,extended=extended,
            tag_diagnostics=validate_tag_routes(root,statuses,baseline,baseline_coarse),
            limitations=["Exact fingerprint comparison, not direct raw sample comparison",
                         "Mask Undo/Redo and clean animation only; no full writer exclusion or GUI autokey proof",
                         "Polypaint and Face Sets preservation only, not active editing coverage",
                         "INDEX_FAST and ALL are benchmark-only"])
def run(args):
    source=args.source.resolve(strict=True)
    exe=args.blender.resolve(strict=True)
    fixture=args.fixture.resolve(strict=True) if args.fixture else None
    expected=args.commit.lower()
    binary_sha=sha(exe)
    fixture_sha=sha(fixture) if fixture else ""
    def git(*cmd):
        return subprocess.check_output(["git","-C",str(source),*cmd],text=True).strip()
    def check():
        require(git("rev-parse","HEAD")==expected,"source HEAD mismatch")
        require(not git("status","--porcelain","--untracked-files=no"),"tracked source dirty")
        require(sha(exe)==binary_sha and (not fixture or sha(fixture)==fixture_sha),
                "binary or fixture changed")
    check()
    probe=source/"doc/sculpt_extended/tests/t1539_audit11_native.py"
    require(probe.is_file(),"missing native probe")
    out=args.root.resolve()/("T153_AUDIT11_NATIVE_"+time.strftime("%Y%m%d_%H%M%S"))
    out.mkdir(parents=True,exist_ok=False)
    # Materialize a single factory fixture before any matrix case. Every case
    # (including GLOBAL) must load the same immutable bytes in a fresh process.
    if fixture is None:
        prep=out/"FIXTURE_PREP"
        prep.mkdir()
        target=prep/"factory.blend"
        env={k:v for k,v in os.environ.items() if not k.startswith(("BLENDER_","T153","T13_","T15_"))}
        env.update(FIXED,T1539_AUDIT11_HEAD=expected,T1539_AUDIT11_BINARY_SHA=binary_sha,
                   T1539_AUDIT11_INPUT="",T1539_AUDIT11_INPUT_SHA="",
                   T1539_AUDIT11_LEVEL=str(args.level),T1539_AUDIT11_OUT=str(prep),
                   T1539_AUDIT11_PREPARE="1",
                   BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539=str(prep/"native_batch.jsonl"))
        with (prep/"stdout.log").open("wb") as stdout,(prep/"stderr.log").open("wb") as stderr:
            done=subprocess.run([str(exe),"--factory-startup","--disable-autoexec",
                "--python-exit-code","1","--python",str(probe)],
                env=env,stdout=stdout,stderr=stderr,timeout=args.timeout)
        require(done.returncode==0 and target.is_file() and target.stat().st_size>0,
                "factory fixture preparation failed")
        require((prep/"stdout.log").read_text(encoding="utf-8").count(
                "AUDIT11_FACTORY_COMPLETE")==1,"missing factory preparation completion")
        fixture=target.resolve(strict=True)
        fixture_sha=sha(fixture)
        check()
    identity=dict(source_head=expected,binary_sha256=binary_sha,fixture_sha256=fixture_sha,
                  level=args.level,executable=str(exe),fixture=str(fixture or ""),production_authority=False)
    dump(out/"identity.json",identity)
    fixed=dict(FIXED,T1539_AUDIT11_HEAD=expected,T1539_AUDIT11_BINARY_SHA=binary_sha,
               T1539_AUDIT11_INPUT=str(fixture or ""),T1539_AUDIT11_INPUT_SHA=fixture_sha,
               T1539_AUDIT11_LEVEL=str(args.level))
    statuses={}
    cases=dict(CASES)
    if args.tag_ab:
        cases.update({case:CASES["ALL_VERIFY"] for case in TAG_CASES})
    for case, values in cases.items():
        check()
        d=out/case
        d.mkdir()
        flags=dict(fixed,**dict(zip(NAMES,values)))
        if case in TAG_CASES:
            flags["BLENDER_SHAPEKEY_TAG_AB_AUDIT12"]=TAG_CASES[case]
            flags["T1539_AUDIT12_DRIVER_PROBE"]="1"
        flags["T1539_AUDIT11_OUT"]=str(d)
        flags["T1539_AUDIT11_EXTENDED"]="1" if case in ("GLOBAL","ALL_VERIFY") else "0"
        flags["BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539"]=str(d/"native_batch.jsonl")
        dump(d/"flags.json",flags)
        # Strip inherited experiment flags rather than allowing a stale terminal
        # environment to authorize unrelated regional/fault paths.
        env={k:v for k,v in os.environ.items() if not k.startswith(("BLENDER_","T153","T13_","T15_"))}
        env.update(flags)
        cmd=[str(exe),"--factory-startup","--disable-autoexec"]
        if fixture: cmd.append(str(fixture))
        cmd+=["--python-exit-code","1","--python",str(probe)]
        try:
            with (d/"stdout.log").open("wb") as stdout,(d/"stderr.log").open("wb") as stderr:
                result=subprocess.run(cmd,env=env,stdout=stdout,stderr=stderr,timeout=args.timeout)
            statuses[case]=result.returncode
        except subprocess.TimeoutExpired:
            statuses[case]="TIMEOUT"
        except OSError as exc:
            statuses[case]="LAUNCH_ERROR: "+str(exc)
        if (case in ("GLOBAL","ALL_VERIFY") and statuses[case]==0 and
                (d/"extended.blend").is_file() and (d/"extended.json").is_file() and
                json.loads((d/"extended.json").read_text(encoding="utf-8")).get("result")=="PASS_EXTENDED_LIVE"):
            check()
            reopen_env=dict(env,T1539_AUDIT11_REOPEN="1")
            reopen_env["BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539"]=str(d/"reopen_native_batch.jsonl")
            reopen_cmd=[str(exe),"--factory-startup","--disable-autoexec",str(d/"extended.blend"),
                        "--python-exit-code","1","--python",str(probe)]
            try:
                with (d/"reopen_stdout.log").open("wb") as stdout,(d/"reopen_stderr.log").open("wb") as stderr:
                    completed=subprocess.run(reopen_cmd,env=reopen_env,stdout=stdout,stderr=stderr,timeout=args.timeout)
                statuses[case+"_REOPEN"]=completed.returncode
            except subprocess.TimeoutExpired:
                statuses[case+"_REOPEN"]="TIMEOUT"
            except OSError as exc:
                statuses[case+"_REOPEN"]="LAUNCH_ERROR: "+str(exc)
        dump(out/"process_status.json",statuses)
        print(case,statuses[case],flush=True)
    check()
    report=validate(out)
    dump(out/"AUDIT11_VALIDATION.json",report)
    print("AUDIT11 REPORT:",out,flush=True)
    print(report["result"])
    return 0 if report["result"]=="PASS_DIAGNOSTIC_MATRIX" else 1
class Tests(unittest.TestCase):
    def test_lifetime_trace(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/"trace"
            path.write_text("D4,1,SHAPEKEY_TRANSACTION,0,0\nEND,1\n",encoding="utf-8")
            self.assertEqual(check_lifetime_trace(path),1)
            for bad in ("D4,1,SHAPEKEY_TRANSACTION,0,0\n",
                        "D4,1,EVICT_DURING_EXCLUSIVE,0,0\nEND,1\n",
                        "D4,2,SHAPEKEY_TRANSACTION,0,0\nEND,1\n"):
                path.write_text(bad,encoding="utf-8")
                with self.assertRaises(ValueError): check_lifetime_trace(path)
    def test_tag_windows_and_evaluated_key(self):
        log="\n".join(("AUDIT12_PHASE s1 SETTER_BEGIN",
            "[AUDIT12_CCG_LIFETIME] phase=RETIRE generation=1",
            "AUDIT12_PHASE s1 SETTER_END",
            "[AUDIT12_GRAPH_RETIRE] site=COPY_BACKUP authority=0",
            "[AUDIT12_CCG_LIFETIME] phase=RETIRE generation=2",
            "[AUDIT12_GRAPH_RETIRE] site=MESH_DATA_UPDATE authority=0",
            "[AUDIT12_GRAPH_RETIRE] site=SCULPT_BEFORE_EVAL authority=0",
            "[AUDIT12_CCG_LIFETIME] phase=READY generation=3 level=4 grids=4",
            "AUDIT12_PHASE s1 UPDATE_END","AUDIT12_PHASE s1 FINGERPRINT_BEGIN",
            "[AUDIT12_CCG_LIFETIME] phase=READY generation=4"))
        self.assertEqual(tag_lifetime(log),{"s1":{"retired":1,"ready":1,
            "retirement_requests":{"COPY_BACKUP":1,"MESH_DATA_UPDATE":1,"SCULPT_BEFORE_EVAL":1},
            "publications":[],"modifier_copies":[],"customdata_copies":[]}})
        self.assertIsNone(evaluated_key_parity({}))
        n=dict(evaluated_key_schema=1,steps=[dict(target=.5,evaluated_valid=True,evaluated_value=.5)])
        self.assertTrue(evaluated_key_parity(n))
        n["steps"][0]["evaluated_value"]=.25
        self.assertFalse(evaluated_key_parity(n))
    def test_modifier_copy_fields(self):
        line=("[AUDIT14_MODIFIER_COPY] coe=1 descriptors=12 layer_base=24 layer_disp=48 "
              "layer_hidden=4 color=64 facesets=16 ms=0.25 authority=0")
        def parse(line):
            return tag_lifetime("AUDIT12_PHASE s1 SETTER_END\n"+line+
                                "\nAUDIT12_PHASE s1 UPDATE_END")["s1"]["modifier_copies"][0]
        self.assertEqual(parse(line)["total_payload_allocation_bytes"],168)
        self.assertEqual(parse(line)["ms"],.25)
        with self.assertRaises(ValueError): parse(line.replace("ms=0.25","ms=nan"))
        with self.assertRaises(ValueError): parse(line.replace("color=64","color=-1"))
    def test_customdata_copy_fields(self):
        line=("[AUDIT14_CUSTOMDATA_COPY] domain=MDISPS grids=3 payload=108 "
              "hidden=8 ms=0.25 authority=0")
        def parse(line):
            return tag_lifetime("AUDIT12_PHASE s1 SETTER_END\n"+line+
                                "\nAUDIT12_PHASE s1 UPDATE_END")["s1"]["customdata_copies"][0]
        self.assertEqual(parse(line)["hidden"],8)
        self.assertEqual(parse(line)["payload"],108)
        with self.assertRaises(ValueError): parse(line.replace("MDISPS","GRID_MASK"))
        with self.assertRaises(ValueError): parse(line.replace("payload=108","payload=-1"))
    def test_graph_provenance_fields(self):
        line=("[AUDIT12_GRAPH_PUBLICATION] graph=1 relations=2 batch=3 serial=4 "
              "owner=5 source=6 member=7 target_bits=1056964608 attempts=4 mixed=1 "
              "external=0 single_root=0 active=1 viewport=1 authority=0")
        def parse(line):
            return tag_lifetime("AUDIT12_PHASE coalesced SETTER_END\n"+line+
                                "\nAUDIT12_PHASE coalesced UPDATE_END")
        self.assertEqual(parse(line)["coalesced"]["publications"][0]["mixed"],1)
        with self.assertRaises(ValueError): parse(line.replace("single_root=0","single_root=1"))
        with self.assertRaises(ValueError): parse(line.replace("authority=0","authority=1"))
    def test_coarse_exact_bytes(self):
        row=dict(sizes=[1,0,0,0],positions="00"*12,corners="",edges="",
                 face_starts="",face_sizes="")
        n=dict(coarse_output_schema=1,coarse_outputs={label:dict(row) for label in LABELS})
        reference=coarse_outputs(n)
        import copy
        changed=copy.deepcopy(n)
        changed["coarse_outputs"]["s2"]["positions"]="01"+"00"*11
        self.assertEqual(compare_coarse(changed,reference),{"s2":["positions"]})
        changed["coarse_outputs"]["s2"]["positions"]="00"
        with self.assertRaises(ValueError): coarse_outputs(changed)
    def test_routes(self):
        self.assertTrue(evidence("ALL","")["missing"])
        self.assertIn("unexpected indexed route", evidence("LOCAL_BASE",
            "[SHAPEKEY_LOCAL]\n[SHAPEKEY_PBVH_INDEX] mode=VERIFY")["missing"])
        self.assertEqual(evidence("GLOBAL","[SHAPEKEY_LOCAL]")["missing"],["unexpected local route"])
        self.assertFalse(evidence("ALL","[SHAPEKEY_LOCAL]\n[SHAPEKEY_OSD] mode=PREPARED_REUSE\n"
            "[OSD_EXACT_CPU] upload=SKIP\n[SHAPEKEY_DISPLACEMENT] mode=REUSE\n"
            "[SHAPEKEY_PBVH_INDEX] mode=FAST")["missing"])
    def test_fingerprints(self):
        row={k:1 for k in FIELDS}
        row.update(invalid=0,native_available=1,pending_coords=0,mask_dirty=0,surface_read=1)
        log="\n".join("[MULTIRES_BASE_AUDIT] "+json.dumps(dict(row,label=l)) for l in LABELS)
        self.assertEqual(len(fingerprints(log)),len(LABELS))
        for bad in (log.split("\n",1)[1],log+"\n"+log.splitlines()[0]):
            with self.assertRaises(ValueError): fingerprints(bad)
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--source",type=Path)
    p.add_argument("--blender",type=Path)
    p.add_argument("--commit")
    p.add_argument("--fixture",type=Path)
    p.add_argument("--root",type=Path,default=Path.cwd())
    p.add_argument("--level",type=int,choices=range(2,8),default=4)
    p.add_argument("--full",action="store_true",help="Run factory L4 and representative L7 with the same installed binary")
    p.add_argument("--tag-ab",action="store_true",help="Disposable diagnostic tag isolation; never saved or production authorized")
    p.add_argument("--timeout",type=int,default=600)
    p.add_argument("--validate",type=Path)
    p.add_argument("--self-test",action="store_true")
    args=p.parse_args()
    if args.self_test:
        return 0 if unittest.TextTestRunner().run(unittest.defaultTestLoader.loadTestsFromTestCase(Tests)).wasSuccessful() else 1
    if args.validate:
        report=validate(args.validate)
        dump(args.validate/"AUDIT11_VALIDATION.json",report)
        print(report["result"])
        return 0 if report["result"]=="PASS_DIAGNOSTIC_MATRIX" else 1
    if not all((args.source,args.blender,args.commit)) or args.timeout<1:
        p.error("--source, --blender, --commit and positive timeout required")
    if args.full:
        if not args.fixture:
            p.error("--full requires a representative L7 --fixture")
        root=args.root.resolve()
        root.mkdir(parents=True,exist_ok=True)
        full=root/("T153_AUDIT11_FULL_"+time.strftime("%Y%m%d_%H%M%S"))
        full.mkdir(exist_ok=False)
        fixture=args.fixture
        results={}
        for name,level,input_file in (("FACTORY_L4",4,None),("FIXTURE_L7",7,fixture)):
            args.root=full/name
            args.root.mkdir()
            args.level=level
            args.fixture=input_file
            try:
                results[name]=run(args)
            except (OSError,ValueError,subprocess.CalledProcessError) as exc:
                results[name]=str(exc)
        dump(full/"FULL_STATUS.json",dict(results=results,production_authority=False))
        print("AUDIT11 FULL REPORT:",full)
        return 0 if all(value==0 for value in results.values()) else 1
    return run(args)
if __name__=="__main__": raise SystemExit(main())
