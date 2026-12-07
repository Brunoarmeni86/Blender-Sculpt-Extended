#!/usr/bin/env python3
"""AUDIT03 exact sampled CCG comparisons. No tolerance implies release authority."""
import argparse
import hashlib
import json
import math
import re
import struct
import sys
import tempfile
import unittest
from pathlib import Path
import numpy as np

MAGIC=b"MRGEO03\0"
HEADER=40
BUDGET=512*1024*1024

def require(ok, msg):
    if not ok:
        raise ValueError(msg)

def file_sha256(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1024*1024), b""):
            h.update(chunk)
    return h.hexdigest()

def require_save_reconstruction(drift):
    # Existing fixture-specific save bound, not a production tolerance.
    require(drift.get("exact_protection") is True and
            drift.get("nonfinite_samples") == 0 and
            drift.get("protected_changed") == 0 and
            0 <= drift.get("max_distance", float("inf")) <= 1e-8,
            "save reconstruction exceeds fixture diagnostic bound")

def load_surface(path):
    with path.open("rb") as f:
        header=f.read(HEADER)
    require(len(header)==HEADER and header[:8]==MAGIC, "invalid header: "+str(path))
    level,grids,area,count=struct.unpack("<4Q",header[8:])
    side=math.isqrt(area)
    require(1<=level<=13 and grids>0 and side>1 and side*side==area and
            side==(1<<(level-1))+1 and count==grids*area and count*17<=BUDGET,
            "invalid/budgeted surface layout")
    require(path.stat().st_size==HEADER+count*17, "truncated/extra surface bytes")
    dt=np.dtype([("positions","<f4",(area,3)),("masks","<f4",(area,)),("hidden","u1",(area,))])
    data=np.memmap(path,mode="r",offset=HEADER,dtype=dt,shape=(grids,))
    return (level,grids,area,count),data

def compare(a_path,b_path,detail_limit=0):
    """Optional bounded sample localization; aggregate gates are unchanged."""
    require(isinstance(detail_limit, int) and 0 <= detail_limit <= 1024,
            "invalid sample detail limit")
    details=[]
    la,a=load_surface(a_path);lb,b=load_surface(b_path)
    require(la==lb,"surface index layout differs")
    level,grids,area,count=la
    side=math.isqrt(area)
    i=np.arange(area)
    boundary=(i%side==0)|(i%side==side-1)|(i//side==0)|(i//side==side-1)
    result=dict(level=level,grids=grids,samples=count,changed_samples=0,
                changed_components=0,changed_grids=0,changed_boundary=0,changed_interior=0,
                nonfinite_samples=0,invalid_protection_samples=0,mask_changed=0,hidden_changed=0,
                partially_masked_before=0,fully_masked_before=0,hidden_before=0,protected_before=0,protected_changed=0,
                protected_boundary_changed=0,protected_interior_changed=0,unprotected_changed=0,
                finite_changed=0,gt_1e_7=0,gt_1e_6=0,gt_1e_5=0,gt_1e_4=0,
                max_distance=0.0,protected_max_distance=0.0)
    squared_sum=0.0; finite_count=0; changed_sq=0.0
    for start in range(0,grids,32):
        x=a[start:start+32];y=b[start:start+32]
        p=x["positions"];q=y["positions"]
        # Compare float bits including signed zero; use float64 for distances.
        bits=(p.view("<u4")!=q.view("<u4"));changed=np.any(bits,axis=-1)
        finite=np.all(np.isfinite(p)&np.isfinite(q),axis=-1)
        delta=q.astype(np.float64)-p.astype(np.float64)
        with np.errstate(invalid="ignore",over="ignore"):
            sq=np.sum(delta*delta,axis=-1)
        fx=x["masks"];fy=y["masks"];hx=x["hidden"];hy=y["hidden"]
        valid_p=np.isfinite(fx)&np.isfinite(fy)&(fx>=0)&(fx<=1)&(fy>=0)&(fy<=1)&(hx<=1)&(hy<=1)
        protected=(fx>=1.0)|(hx!=0)
        pc=protected&changed
        fc=finite&changed
        c=lambda z:int(np.count_nonzero(z))
        result["changed_samples"]+=c(changed)
        result["changed_components"]+=c(bits)
        result["changed_grids"]+=c(np.any(changed,axis=-1))
        result["changed_boundary"]+=c(changed&boundary)
        result["changed_interior"]+=c(changed&~boundary)
        result["nonfinite_samples"]+=c(~finite)
        result["invalid_protection_samples"]+=c(~valid_p)
        result["mask_changed"]+=c(fx.view("<u4")!=fy.view("<u4"))
        result["hidden_changed"]+=c(hx!=hy)
        result["partially_masked_before"]+=c((fx>0)&(fx<1))
        result["fully_masked_before"]+=c(fx>=1.0)
        result["hidden_before"]+=c(hx!=0)
        result["protected_before"]+=c(protected)
        result["protected_changed"]+=c(pc)
        result["protected_boundary_changed"]+=c(pc&boundary)
        result["protected_interior_changed"]+=c(pc&~boundary)
        result["unprotected_changed"]+=c(changed&~protected)
        result["finite_changed"]+=c(fc)
        if detail_limit and len(details)<detail_limit and changed.any():
            # Traverse grid/sample order deterministically; never build a
            # whole-surface list of differences. Bits preserve NaNs and -0.
            for g in range(len(x)):
                if len(details)>=detail_limit:
                    break
                for off in np.flatnonzero(changed[g])[:detail_limit-len(details)]:
                    k=int(off)
                    before=p[g,k].view("<u4")
                    after=q[g,k].view("<u4")
                    details.append(dict(grid=start+g,offset=k,x=k%side,y=k//side,
                        boundary=bool(boundary[k]),protected=bool(protected[g,k]),
                        finite=bool(finite[g,k]),
                        axes=[axis for axis in range(3) if bits[g,k,axis]],
                        before_bits=[f"{int(v):08x}" for v in before],
                        after_bits=[f"{int(v):08x}" for v in after],
                        distance=math.sqrt(float(sq[g,k])) if finite[g,k] else None))
        for key,threshold in (("gt_1e_7",1e-7),("gt_1e_6",1e-6),("gt_1e_5",1e-5),("gt_1e_4",1e-4)):
            result[key]+=c(finite&(sq>threshold*threshold))
        if finite.any():
            vals=sq[finite]
            finite_count+=len(vals);squared_sum+=float(vals.sum(dtype=np.float64))
            result["max_distance"]=max(result["max_distance"],math.sqrt(float(vals.max())))
        if fc.any():
            changed_sq+=float(sq[fc].sum(dtype=np.float64))
        if (pc&finite).any():
            result["protected_max_distance"]=max(result["protected_max_distance"],
                                                 math.sqrt(float(sq[pc&finite].max())))
    result["rms_all_finite"]=math.sqrt(squared_sum/finite_count) if finite_count else None
    result["rms_changed_finite"]=math.sqrt(changed_sq/result["finite_changed"]) if result["finite_changed"] else 0.0
    result["exact_geometry"]=not result["changed_samples"] and not result["nonfinite_samples"]
    result["exact_protection"]=not any(result[k] for k in ("mask_changed","hidden_changed","invalid_protection_samples"))
    result["diagnostic_only"]=True
    if detail_limit:
        result["sample_detail"]=dict(limit=detail_limit,records=details,
            omitted=result["changed_samples"]-len(details))
    return result

def fresh_recovery_mask_coverage(metrics):
    """Claim diagnostic mask coverage only if both protection cases were exercised."""
    if (metrics.get("exact_protection") is True
            and metrics.get("partially_masked_before", 0) > 0
            and metrics.get("fully_masked_before", 0) > 0):
        return "PASS_EXACT_COMPARISON"
    return "NOT_TESTED"


def campaign(raw, reports):
    result={"production_authority":False,"comparisons":{},"coverage":[]}
    pairs=[
        ("repeat_auto_base","AUTO_A/SHARED_BASE","AUTO_B/SHARED_BASE"),
        ("repeat_auto_geometry","AUTO_A/SHARED_GEOMETRY","AUTO_B/SHARED_GEOMETRY"),
        ("repeat_serial_base","SERIAL_A/SHARED_BASE","SERIAL_B/SHARED_BASE"),
        ("repeat_serial_geometry","SERIAL_A/SHARED_GEOMETRY","SERIAL_B/SHARED_GEOMETRY"),
        ("repeat_ordered_base","ORDERED_A/SHARED_BASE","ORDERED_B/SHARED_BASE"),
        ("repeat_ordered_geometry","ORDERED_A/SHARED_GEOMETRY","ORDERED_B/SHARED_GEOMETRY"),
        ("serial_vs_ordered","SERIAL_A/SHARED_GEOMETRY","ORDERED_A/SHARED_GEOMETRY"),
        ("j09b_initial","REPRO_LEGACY/J09B_BEFORE","REPRO_NATIVE/J09B_BEFORE"),
        ("j09b_legacy_effect","REPRO_LEGACY/J09B_BEFORE","REPRO_LEGACY/J09B_AFTER"),
        ("j09b_native_effect","REPRO_NATIVE/J09B_BEFORE","REPRO_NATIVE/J09B_AFTER"),
        ("save_off","SAVE_OFF/BEFORE_SAVE","SAVE_OFF/AFTER_SAVE"),
        ("save_verify","SAVE_VERIFY/BEFORE_SAVE","SAVE_VERIFY/AFTER_SAVE"),
        ("reopen_off","SAVE_OFF/AFTER_SAVE","SAVE_OFF_REOPEN/REOPEN"),
        ("reopen_verify","SAVE_VERIFY/AFTER_SAVE","SAVE_VERIFY_REOPEN/REOPEN"),
        ("roundtrip_off","SAVE_OFF/BEFORE_SAVE","SAVE_OFF_REOPEN/REOPEN"),
        ("roundtrip_verify","SAVE_VERIFY/BEFORE_SAVE","SAVE_VERIFY_REOPEN/REOPEN"),
    ]
    for name,left,right in pairs:
        a=raw/(left+".mrgeo");b=raw/(right+".mrgeo")
        if not (a.is_file() and b.is_file()):
            result["comparisons"][name]={"status":"NOT_AVAILABLE"}
            continue
        try:
            result["comparisons"][name]={"status":"MEASURED",**compare(a,b)}
        except (ValueError,OSError) as exc:
            result["comparisons"][name]={"status":"INVALID","error":str(exc)}
    log=reports/"COVERAGE"/"dense.stdout.log"
    if log.is_file():
        for line in log.read_text(encoding="utf-8-sig",errors="replace").splitlines():
            if "[T1539_COVERAGE_AUDIT]" in line or "[T1539_CAPTURE]" in line:
                result["coverage"].append(dict(re.findall(r"([a-z_]+)=([^\s]+)",line)))
    result["result"]="DIAGNOSTIC_ONLY"
    return result

def audit04_records(lines, tag):
    return [dict(re.findall(r"([a-z_]+)=([^\s]+)", line))
            for line in lines if "["+tag+"]" in line]

def audit04_check_phase(name, lines):
    """Require positive native evidence, never just completion or marker presence."""
    routes = audit04_records(lines,"T1534_ROUTE")
    coverage = audit04_records(lines,"T1539_COVERAGE_AUDIT")
    sparse = audit04_records(lines,"T1539_PREWRITE_SHADOW")
    pub = audit04_records(lines,"T1538_PUBLICATION")
    regional = sum(r.get("result")=="REGIONAL" for r in routes)
    require(not any(r.get("result")=="FATAL" for r in routes),"fatal route")
    require(not any(r.get("result")=="MISMATCH" for r in coverage+sparse),
            "coverage or sparse mismatch")
    if name in ("COVERAGE","SHADOW","FAULT","ROLLBACK"):
        require(len(coverage)>=2 and all(r.get("result")=="MATCH" for r in coverage),
                "insufficient exact coverage parity")
    if name=="COVERAGE":
        require(regional>=2,"missing regional publications")
    elif name=="SHADOW":
        positive=[r for r in sparse if r.get("result")=="MATCH_NET_SHADOW" and
                  int(r.get("changed_samples",0))>0]
        require(len(positive)>=2,"insufficient positive sparse windows")
        require(all(int(r["original_mismatch"])==0 and
                    r["changed_samples"]==r["reference_samples"] and
                    r["changed_grids"]==r["reference_grids"] for r in positive),
                "sparse original/net mismatch")
        require(regional>=2,"missing regional publications")
        require(sum(p.get("result")=="1" and p.get("rebound")=="1" for p in pub)==regional,
                "missing evaluator commit evidence")
    elif name in ("FAULT","ROLLBACK"):
        require(regional==0,"rollback experiment published regionally")
        positive=[p for p in pub if p.get("result")=="2" and p.get("restored")=="1"
                  and p.get("injected")==("1" if name=="FAULT" else "0")]
        reason="evaluator_rollback" if name=="FAULT" else "injected_rollback"
        require(bool(positive) and len(positive)==sum(r.get("result")=="GLOBAL" and
                r.get("reason")==reason for r in routes),"rollback/fallback evidence mismatch")
    elif name=="SAVE_VERIFY":
        require(regional>=3 and
                sum(p.get("result")=="1" and p.get("rebound")=="1" for p in pub)==regional,
                "insufficient transactional regional persistence")
    elif name=="SAVE_OFF":
        require(regional==0 and not pub,"unexpected experimental publication in control")
    return dict(regional=regional,coverage=coverage,sparse=sparse,publication=pub)

def audit04_fingerprint(lines,label,pending=0,include_surface=False):
    candidates=[]
    for line in lines:
        if line.startswith("[MULTIRES_BASE_AUDIT] "):
            row=json.loads(line.split(" ",1)[1])
            if row.get("label")==label:
                candidates.append(row)
    require(len(candidates)==1,"missing/duplicate persistent fingerprint: "+label)
    row=candidates[0]
    require(row["invalid"]==0 and row["native_available"]==1 and
            row["pending_coords"]==pending and row["mask_dirty"]==0,"invalid or unexpected pending persistent state")
    fields=("native_hash","native_words","cage_hash","metadata_hash",
        "mask_base_hash","mask_master_hash","mask_live_hash","visibility_base_hash",
        "visibility_master_hash","sculpt","top","verts","corners","layers")
    if include_surface:
        require(row["surface_read"]==1,"missing live surface fingerprint")
        fields+=("surface_hash",)
    return {k:row[k] for k in fields}

def audit04_check_savefault(fault,control):
    require(sum("[AUDIT04_FLUSH_REFUSAL]" in l for l in fault)>=2,
            "missing native pre-publication refusal")
    require(not any("[AUDIT04_FLUSH_REFUSAL]" in l for l in control),
            "fault leaked into control")
    a=audit04_fingerprint(fault,"savefault_before",pending=1,include_surface=True)
    b=audit04_fingerprint(control,"savefault_before",pending=1,include_surface=True)
    require(a==b,"fault/control initial state mismatch")
    for label in ("fresh","existing"):
        require(any("AUDIT04_SAVE_REFUSAL_PASS "+label in l for l in fault),
                "missing target-integrity evidence: "+label)
        require(a==audit04_fingerprint(fault,"savefault_"+label+"_refused",
                pending=1,include_surface=True),"refusal mutated pending or persistent state")
    after=audit04_fingerprint(fault,"savefault_after_retry",include_surface=True)
    expected=audit04_fingerprint(control,"savefault_after_retry",include_surface=True)
    require(after==expected,"retry/control fingerprint mismatch")
    require(after["native_hash"]!=a["native_hash"],"retry did not publish displacement")
    return dict(result="PASS_DIAGNOSTIC",native_refusals=sum(
        "[AUDIT04_FLUSH_REFUSAL]" in l for l in fault),retry=after)


def audit04_check_undofault(lines):
    probes=audit04_records(lines,"AUDIT04_UNDO_REFUSAL_PROBE")
    refusals=audit04_records(lines,"AUDIT04_UNDO_REFUSED")
    require(len(probes)==1 and probes[0].get("result")=="PASS" and
            probes[0].get("same_stack")=="1" and probes[0].get("pending")=="1",
            "missing exact native Undo refusal evidence")
    require(any(p.get("phase")=="preflight" for p in refusals),
            "MemFile refusal did not occur at preflight")
    require(any("[AUDIT04_FLUSH_REFUSAL]" in l for l in lines),
            "missing injected flush refusal")
    before=audit04_fingerprint(lines,"undofault_before",pending=1,include_surface=True)
    after=audit04_fingerprint(lines,"undofault_after",pending=1,include_surface=True)
    require(before==after,"Undo refusal changed pending/persistent fingerprint")
    return dict(result="PASS_DIAGNOSTIC",redo_present=probes[0].get("redo_present"),
                entries=probes[0].get("entries"),fingerprint=after)

def audit04_check_parallel(control,parallel):
    records=[]
    for mode,lines in (("0",control),("1",parallel)):
        evidence=audit04_check_phase("SHADOW",lines)
        require(evidence["sparse"] and all(r.get("parallel")==mode and
                r.get("result")=="MATCH_NET_SHADOW" for r in evidence["sparse"]),
                "missing or refused native Shadow mode")
        # Publication IDs may differ; compare actual ordered window outcomes.
        fields=("captured","changed_grids","reference_grids","changed_samples",
                "reference_samples","original_mismatch","bytes")
        records.append([tuple(r[k] for k in fields) for r in evidence["sparse"]])
    require(records[0]==records[1],"serial/parallel sparse window footprint mismatch")
    a=audit04_fingerprint(control,"parallel_shadow_final",include_surface=True)
    b=audit04_fingerprint(parallel,"parallel_shadow_final",include_surface=True)
    require(a==b,"serial/parallel persistent fingerprint mismatch")
    return dict(result="PASS_DIAGNOSTIC",windows=len(records[0]),fingerprint=a)

def audit04_check_sparsecoverage(lines):
    evidence=audit04_check_phase("SHADOW",lines)
    candidates=audit04_records(lines,"T1539_SPARSE_COVERAGE_CANDIDATE")
    shadow=evidence["sparse"]
    require(len(candidates)==len(shadow) and len(candidates)>=2,
            "missing sparse candidate windows")
    require(len({r.get("window") for r in candidates})==len(candidates),
            "duplicate sparse candidate windows")
    for candidate,original in zip(candidates,shadow):
        require(candidate.get("result")=="MATCH" and
                original.get("result")=="MATCH_NET_SHADOW" and
                candidate.get("window")==original.get("window") and
                candidate.get("captured")==original.get("captured") and
                candidate.get("changed")==original.get("changed_samples") and
                candidate.get("authority")=="0",
                "sparse candidate/reference mismatch")
    return dict(result="PASS_DIAGNOSTIC",windows=len(candidates),candidate=candidates)

def audit04_gate(raw,reports):
    identity=json.loads((reports/"identity.json").read_text(encoding="utf-8-sig"))
    status=json.loads((reports/"phase_status.json").read_text(encoding="utf-8-sig"))
    modules=identity["modules"]
    report={"production_authority":False,"modules":{},"phases":{},
            "note":"Fixture-specific diagnostic gate; no sparse-only publication authority."}
    require(identity["source_head"]==identity["binary_source_head"],"source/binary mismatch")
    require(status["PREFLIGHT"]["status"]=="COMPLETED","preflight incomplete")
    numeric=json.loads((reports/"AUDIT03_NUMERIC.json").read_text(encoding="utf-8-sig"))
    def lines(name):
        require(status[name]["status"]=="COMPLETED",name+": incomplete")
        return (reports/name/"dense.stdout.log").read_text(encoding="utf-8-sig",errors="replace").splitlines()
    def phase(name):
        data=lines(name)
        report["phases"][name]=audit04_check_phase(name,data)
        return data
    def exact(result):
        require(result.get("exact_geometry") and result.get("exact_protection"),
                "cross-route exact geometry/protection mismatch")
    for module in modules:
        try:
            if module in ("coverage","shadow","fault","rollback"):
                phase(module.upper())
            elif module=="save":
                states=[]
                for name in ("SAVE_OFF","SAVE_VERIFY"):
                    log=phase(name)
                    reopen=lines(name+"_REOPEN")
                    require(any("T1536_UNDO_REDO_PASS" in l for l in log) and
                            any("T1536_CUMULATIVE_PASS" in l for l in log),
                            "Undo or cumulative marker missing")
                    a=audit04_fingerprint(log,"t1536_before_save")
                    b=audit04_fingerprint(log,"t1536_after_save")
                    c=audit04_fingerprint(reopen,"t1536_reopen")
                    require(a==b==c,"persistent fingerprint changed")
                    states.append(a)
                    suffix=name.lower().replace("save_","")
                    drift=numeric["comparisons"]["save_"+suffix]
                    # Fixture-specific conservative diagnostic bound, not a
                    # general geometry tolerance. Persistent hashes stay exact.
                    require(drift["status"]=="MEASURED","save reconstruction missing")
                    require_save_reconstruction(drift)
                    exact(numeric["comparisons"]["reopen_"+suffix])
                require(states[0]==states[1],"persistent OFF/VERIFY mismatch")
                for label in ("BEFORE_SAVE","AFTER_SAVE"):
                    exact(compare(raw/("SAVE_OFF/"+label+".mrgeo"),
                                  raw/("SAVE_VERIFY/"+label+".mrgeo")))
                exact(compare(raw/"SAVE_OFF_REOPEN/REOPEN.mrgeo",
                              raw/"SAVE_VERIFY_REOPEN/REOPEN.mrgeo"))
            elif module=="savefault":
                fault=lines("SAVEFAULT")
                control=lines("SAVEFAULT_CONTROL")
                report["phases"]["SAVEFAULT"]=audit04_check_savefault(fault,control)
                for name in ("SAVEFAULT","SAVEFAULT_CONTROL"):
                    target=reports/name/"savefault_retry.blend"
                    require(target.is_file() and target.stat().st_size>0,"retry file missing")
                require(not (reports/"SAVEFAULT"/"savefault_fresh.blend").exists(),
                        "refused fresh file exists")
                require((reports/"SAVEFAULT"/"savefault_existing.blend").read_bytes()==
                        b"AUDIT04 disposable existing target","refused existing file overwritten")
                exact(compare(raw/"SAVEFAULT/SAVEFAULT_AFTER_RETRY.mrgeo",
                              raw/"SAVEFAULT_CONTROL/SAVEFAULT_AFTER_RETRY.mrgeo"))
            elif module=="sparsecoverage":
                report["phases"]["SPARSE_COVERAGE"]=audit04_check_sparsecoverage(
                    lines("SPARSE_COVERAGE"))
            elif module=="parallel":
                report["phases"]["PARALLEL"]=audit04_check_parallel(
                    lines("SHADOW_CONTROL"),lines("SHADOW_PARALLEL"))
                exact(compare(raw/"SHADOW_CONTROL/PARALLEL_SHADOW_FINAL.mrgeo",
                              raw/"SHADOW_PARALLEL/PARALLEL_SHADOW_FINAL.mrgeo"))
            elif module=="recoveryfatal":
                log=lines("RECOVERY_FATAL")
                root=reports/"RECOVERY_FATAL"
                sys.path.insert(0,str(Path(__file__).resolve().parent))
                from validate_t1539_recovery_sidecar import validate
                evidence=validate(root/"recovery-evidence/evidence.bser")
                fixture=json.loads((root/"recovery_fixture.json").read_text(encoding="utf-8"))
                require(fixture["case"] in ("J01B","J01C") and
                        identity["source_head"].startswith(fixture["build_hash"]),
                        "fixture identity or case mismatch")
                require(all(fixture[k] is True for k in (
                    "retry_with_writer_off","undo_refused","fresh_and_existing_save_refused")),
                    "fixture assertions incomplete")
                for marker in ("[T1539_RECOVERY_FIXTURE] postcondition_refused=1 authority=0",
                               "[T1539_RECOVERY_EVIDENCE] retained=1",
                               "[T1539_RECOVERY_SIDECAR] exported=1 authority=0",
                               "[T1534_ROUTE] result=FATAL reason=rollback_failed",
                               "[T1539_RECOVERY] result=REFUSED reason=rollback_quarantine",
                               "[AUDIT04_UNDO_REFUSAL_PROBE] result=PASS same_stack=1 pending=1",
                               "RECOVERY_FATAL_COMPLETE"):
                    require(any(marker in l for l in log),"missing recovery marker "+marker)
                require(evidence["proof_flags"]==3 and evidence["changed_bytes"]>0,
                        "missing provenance or ineffective candidate")
                baseline=audit04_fingerprint(log,fixture["case"]+"_before_publish",
                                              pending=1,include_surface=True)
                for label in ("recovery_after_fatal","recovery_after_retry",
                              "recovery_after_undo","recovery_after_save_fresh",
                              "recovery_after_save_existing"):
                    require(baseline==audit04_fingerprint(log,label,pending=1,include_surface=True),
                            "recovery fingerprint mismatch "+label)
                require(not (root/"recovery_fresh.blend").exists() and
                        (root/"recovery_existing.blend").read_bytes()==
                            b"T1539 disposable existing recovery target" and
                        not list(root.glob("recovery_*.blend[0-9]*")),
                        "recovery save target modified")
                control=lines("RECOVERY_CONTROL")
                case=fixture["case"]
                require(any("RECOVERY_CONTROL_COMPLETE "+case in l for l in control),
                        "missing paired control completion")
                require(not any("[T1539_RECOVERY_FIXTURE]" in l for l in control),
                        "fault leaked into recovery control")
                require(baseline==audit04_fingerprint(control,case+"_before_publish",
                            pending=1,include_surface=True),"recovery/control initial mismatch")
                expected=audit04_fingerprint(control,case+"_after_publish",
                                             pending=0,include_surface=True)
                require(expected["native_hash"]!=baseline["native_hash"],
                        "control did not change master")
                require(all(expected[k]==baseline[k] for k in baseline if k!="native_hash"),
                        "control changed non-displacement fingerprint")
                # Require the selected case, not an earlier warmup, to use
                # the actual regional writer and evaluator publication.
                starts=[i for i,l in enumerate(control)
                        if l.strip()=="T15_FOLLOWUP_CASE_BEGIN "+case]
                require(len(starts)==1,"missing/duplicate selected recovery case")
                selected=control[starts[0]:]
                require(any("[T1534_ROUTE] result=REGIONAL" in l for l in selected)
                        and any("[T1538_PUBLICATION] result=1 rebound=1" in l for l in selected)
                        and not any("[T1534_ROUTE] result=GLOBAL" in l for l in selected),
                        "paired regional publication not proven")
                surface=compare(raw/"RECOVERY_FATAL/RECOVERY_FATAL_SURFACE.mrgeo",
                                raw/"RECOVERY_CONTROL/RECOVERY_CONTROL_SURFACE.mrgeo")
                exact(surface)
                # Compare independently emitted category and color summaries,
                # not process-local owner/view numbers. Hashes are diagnostics;
                # no claim of byte-level master equality for these domains.
                fatal_hr=json.loads((root/"RECOVERY_AFTER_FATAL_HR.json").read_text(encoding="utf-8"))
                control_hr=json.loads((reports/"RECOVERY_CONTROL"/(case+"_PUBLISHED_HR.json")).read_text(encoding="utf-8"))
                for key in ("colors_hash","base_color_hash","layer_hash","face_sets_hash",
                            "base_face_sets_hash","retained_face_sets_hash",
                            "retained_face_sets_grid_hashes","retained_face_sets_present",
                            "mask_hash","protection_hash","hidden_samples"):
                    require(fatal_hr[key]==control_hr[key],"recovery control channel mismatch "+key)
                control_dir=reports/"RECOVERY_CONTROL"
                control_raw=raw/"RECOVERY_CONTROL"
                flags=json.loads((control_dir/"flags.json").read_text(encoding="utf-8-sig"))
                template_check=None
                if flags.get("BLENDER_T1539_RECOVERY_EVALUATOR_FIXTURE") == "1":
                    require(sum("RECOVERY_EVALUATOR_TEMPLATE_COMPLETE" in l for l in control)==1,
                            "missing/duplicate recovery template completion")
                    meta=json.loads((control_dir/"recovery_template.json").read_text(encoding="utf-8"))
                    require(meta["case"]==case and
                            identity["source_head"].startswith(meta["build_hash"]) and
                            meta["production_authority"] is False and
                            file_sha256(control_raw/"recovery-template.blend")==meta["sha256"],
                            "recovery template identity mismatch")
                    saved=audit04_fingerprint(control,"recovery_template_saved")
                    require(saved=={k:v for k,v in expected.items() if k!="surface_hash"},
                            "recovery template persistent fingerprint changed")
                    require(file_sha256(control_raw/"MASTER_CONTROL_AFTER.mdm")==
                            file_sha256(control_raw/"MASTER_TEMPLATE_SAVED.mdm"),
                            "recovery template master bytes changed")
                    template_check=compare(control_raw/"RECOVERY_CONTROL_SURFACE.mrgeo",
                                           control_raw/"RECOVERY_TEMPLATE_SAVED_SURFACE.mrgeo")
                    require_save_reconstruction(template_check)
                from replay_t1539_recovery import replay
                detached=replay(root/"recovery-evidence/evidence.bser",
                    raw/"RECOVERY_FATAL"/(case+"_MASTER_BEFORE.mdm"),
                    raw/"RECOVERY_FATAL/MASTER_AFTER_FATAL.mdm",
                    raw/"RECOVERY_CONTROL"/(case+"_MASTER_BEFORE.mdm"),
                    raw/"RECOVERY_CONTROL/MASTER_CONTROL_AFTER.mdm",
                    raw/"RECOVERY_FATAL/detached-replay")
                report["phases"]["RECOVERY_FATAL"]={"result":"PASS_DIAGNOSTIC",
                    "evidence":evidence,"fingerprint":baseline,
                    "detached_replay":detached,"exact_surface_control":surface,
                    "template_save_reconstruction":template_check,
                    "protected_channel_fingerprints_match":True,"recovery_authorized":False}
            elif module=="undofault":
                report["phases"]["UNDOFAULT"]=audit04_check_undofault(lines("UNDOFAULT"))
            elif module=="repeat":
                for key in ("repeat_serial_base","repeat_serial_geometry",
                            "repeat_ordered_base","repeat_ordered_geometry"):
                    exact(numeric["comparisons"][key])
                for name in ("AUTO_A","AUTO_B","SERIAL_A","SERIAL_B","ORDERED_A","ORDERED_B"):
                    lines(name)
            elif module=="repro":
                lines("REPRO_NATIVE")
                result=numeric["comparisons"]["j09b_native_effect"]
                require(result["status"]=="MEASURED" and result["changed_samples"]>0 and
                        result["exact_protection"] and not result["nonfinite_samples"],
                        "native ray control ineffective")
            else:
                raise ValueError("unknown module "+module)
            report["modules"][module]={"result":"PASS_DIAGNOSTIC"}
        except (ValueError,OSError,KeyError,TypeError) as exc:
            report["modules"][module]={"result":"FAIL_OR_INCOMPLETE","error":str(exc)}
    report["result"]="PASS_SELECTED_DIAGNOSTICS" if modules and all(
        v["result"]=="PASS_DIAGNOSTIC" for v in report["modules"].values()) else "INCOMPLETE_OR_FAILED"
    return report

class TestSurface(unittest.TestCase):
    def write(self,path,positions,masks,hidden):
        with path.open("wb") as f:
            f.write(MAGIC+struct.pack("<4Q",1,1,4,4))
            f.write(np.asarray(positions,dtype="<f4").tobytes())
            f.write(np.asarray(masks,dtype="<f4").tobytes())
            f.write(np.asarray(hidden,dtype="u1").tobytes())
    def test_numeric(self):
        with tempfile.TemporaryDirectory() as root:
            a=Path(root)/"a";b=Path(root)/"b"
            p=np.zeros((4,3),dtype=np.float32);q=p.copy()
            q[0,0]=1e-5;q[1,2]=-0.0;q[2,0]=1e-3
            self.write(a,p,[1,0,0,0],[0,0,1,0]);self.write(b,q,[1,0,0,0],[0,0,1,0])
            r=compare(a,b)
            self.assertEqual(r["changed_samples"],3)
            self.assertEqual(r["protected_changed"],2)
            self.assertEqual(r["unprotected_changed"],1)
            self.assertEqual(r["changed_boundary"],3)
            self.assertEqual(r["changed_interior"],0)
            self.assertTrue(r["exact_protection"])
            self.assertAlmostEqual(r["max_distance"],0.001)
            self.assertTrue(compare(a,a)["exact_geometry"])
    def test_sample_detail(self):
        with tempfile.TemporaryDirectory() as root:
            a=Path(root)/"a";b=Path(root)/"b"
            p=np.zeros((4,3),dtype=np.float32);q=p.copy()
            q[0,0]=1e-5;q[1,2]=-0.0;q[2,0]=np.nan
            self.write(a,p,[1,0,0,0],[0,0,1,0]);self.write(b,q,[1,0,0,0],[0,0,1,0])
            full=compare(a,b,detail_limit=4)
            detail=full.pop("sample_detail")
            self.assertEqual(full,compare(a,b))
            self.assertEqual(detail["omitted"],0)
            rows=detail["records"]
            self.assertEqual([v["offset"] for v in rows],[0,1,2])
            self.assertEqual([v["protected"] for v in rows],[True,False,True])
            self.assertEqual(rows[1]["axes"],[2])
            self.assertEqual(rows[1]["before_bits"][2],"00000000")
            self.assertEqual(rows[1]["after_bits"][2],"80000000")
            self.assertEqual(rows[1]["distance"],0.0)
            self.assertIsNone(rows[2]["distance"])
            self.assertEqual(compare(a,b,detail_limit=1)["sample_detail"]["omitted"],2)
            self.assertEqual(compare(a,a,detail_limit=1)["sample_detail"]["records"],[])
            json.dumps(detail,allow_nan=False)
            with self.assertRaises(ValueError):
                compare(a,b,detail_limit=1025)

    def test_sample_detail_interior_and_grid_index(self):
        with tempfile.TemporaryDirectory() as root:
            a=Path(root)/"a";b=Path(root)/"b"
            for path,modified in ((a,False),(b,True)):
                with path.open("wb") as f:
                    f.write(MAGIC+struct.pack("<4Q",2,33,9,297))
                    for g in range(33):
                        p=np.zeros((9,3),dtype="<f4")
                        if modified and g==32:
                            p[4,1]=1.0
                        f.write(p.tobytes())
                        f.write(np.zeros(9,dtype="<f4").tobytes())
                        f.write(np.zeros(9,dtype="u1").tobytes())
            row=compare(a,b,detail_limit=1)["sample_detail"]["records"][0]
            self.assertEqual((row["grid"],row["offset"],row["x"],row["y"]),(32,4,1,1))
            self.assertFalse(row["boundary"])

    def test_fresh_recovery_mask_coverage(self):
        with tempfile.TemporaryDirectory() as root:
            a = Path(root) / "a"
            b = Path(root) / "b"
            p = np.zeros((4, 3), dtype=np.float32)
            for masks in ([0, 0, 0, 0], [1, 0, 0, 0], [0.5, 0, 0, 0]):
                self.write(a, p, masks, [0, 0, 0, 0])
                self.assertEqual(fresh_recovery_mask_coverage(compare(a, a)), "NOT_TESTED")
            self.write(a, p, [0.5, 1, 0, 0], [0, 0, 0, 0])
            self.assertEqual(fresh_recovery_mask_coverage(compare(a, a)), "PASS_EXACT_COMPARISON")
            self.write(b, p, [0.25, 1, 0, 0], [0, 0, 0, 0])
            self.assertEqual(fresh_recovery_mask_coverage(compare(a, b)), "NOT_TESTED")

    def test_save_reconstruction_bound(self):
        valid=dict(exact_protection=True,nonfinite_samples=0,protected_changed=0,max_distance=1.862645149230957e-9)
        require_save_reconstruction(valid)
        for key,value in (("exact_protection",False),("nonfinite_samples",1),
                          ("protected_changed",1),("max_distance",1e-7),
                          ("max_distance",float("nan")),("max_distance",-1)):
            with self.assertRaises(ValueError):
                require_save_reconstruction(dict(valid, **{key:value}))
        with self.assertRaises(ValueError):
            require_save_reconstruction({})
    def test_audit04_rollback(self):
        rows=["[T1539_COVERAGE_AUDIT] result=MATCH"]*2+[
            "[T1538_PUBLICATION] result=2 rebound=0 injected=1 restored=1",
            "[T1534_ROUTE] result=GLOBAL reason=evaluator_rollback"]
        self.assertEqual(audit04_check_phase("FAULT",rows)["regional"],0)
        with self.assertRaises(ValueError):
            audit04_check_phase("FAULT",[r.replace("restored=1","restored=0") for r in rows])
        with self.assertRaises(ValueError):
            audit04_check_phase("FAULT",rows+["[T1534_ROUTE] result=REGIONAL"])
    def test_audit04_shadow(self):
        rows=["[T1539_COVERAGE_AUDIT] result=MATCH"]*2+[
            "[T1539_PREWRITE_SHADOW] result=MATCH_NET_SHADOW changed_samples=5 reference_samples=5 changed_grids=1 reference_grids=1 original_mismatch=0",
            "[T1538_PUBLICATION] result=1 rebound=1 injected=0 restored=0",
            "[T1534_ROUTE] result=REGIONAL"]*2
        self.assertEqual(audit04_check_phase("SHADOW",rows)["regional"],2)
        with self.assertRaises(ValueError):
            audit04_check_phase("SHADOW",[r.replace("original_mismatch=0","original_mismatch=1") for r in rows])
    def test_savefault_gate(self):
        def row(label,pending,native):
            keys=("native_words","cage_hash","metadata_hash","mask_base_hash",
                  "mask_master_hash","mask_live_hash","visibility_base_hash",
                  "visibility_master_hash","sculpt","top","verts","corners","layers",
                  "surface_hash")
            data=dict.fromkeys(keys,1)
            data.update(label=label,pending_coords=pending,native_hash=native,
                        native_available=1,invalid=0,mask_dirty=0,surface_read=1)
            return "[MULTIRES_BASE_AUDIT] "+json.dumps(data)
        before=row("savefault_before",1,"a")
        after=row("savefault_after_retry",0,"b")
        fault=[before,"[AUDIT04_FLUSH_REFUSAL] pending_retained=1",
               row("savefault_fresh_refused",1,"a"),"AUDIT04_SAVE_REFUSAL_PASS fresh",
               "[AUDIT04_FLUSH_REFUSAL] pending_retained=1",
               row("savefault_existing_refused",1,"a"),"AUDIT04_SAVE_REFUSAL_PASS existing",after]
        control=[before,after]
        self.assertEqual(audit04_check_savefault(fault,control)["result"],"PASS_DIAGNOSTIC")
        with self.assertRaises(ValueError):
            audit04_check_savefault(fault[:2]+[row("savefault_fresh_refused",0,"a")]+fault[3:],control)
        with self.assertRaises(ValueError):
            audit04_check_savefault(fault,[before,row("savefault_after_retry",0,"c")])
        with self.assertRaises(ValueError):
            audit04_check_savefault(fault[:-1]+[row("savefault_after_retry",0,"a")],
                                    [before,row("savefault_after_retry",0,"a")])
    def test_undofault_gate(self):
        def row(label):
            keys=("native_words","cage_hash","metadata_hash","mask_base_hash",
                  "mask_master_hash","mask_live_hash","visibility_base_hash",
                  "visibility_master_hash","sculpt","top","verts","corners","layers",
                  "surface_hash","native_hash")
            data=dict.fromkeys(keys,1)
            data.update(label=label,pending_coords=1,native_available=1,
                        invalid=0,mask_dirty=0,surface_read=1)
            return "[MULTIRES_BASE_AUDIT] "+json.dumps(data)
        lines=[row("undofault_before"),"[AUDIT04_FLUSH_REFUSAL] pending_retained=1",
               "[AUDIT04_UNDO_REFUSED] phase=preflight",
               "[AUDIT04_UNDO_REFUSAL_PROBE] result=PASS same_stack=1 pending=1 redo_present=0 entries=4",
               row("undofault_after")]
        self.assertEqual(audit04_check_undofault(lines)["result"],"PASS_DIAGNOSTIC")
        with self.assertRaises(ValueError):
            audit04_check_undofault([l.replace("same_stack=1","same_stack=0") for l in lines])
        with self.assertRaises(ValueError):
            audit04_check_undofault([l.replace("phase=preflight","phase=encode") for l in lines])
    def test_parallel_gate(self):
        def log(mode):
            keys=("native_words","cage_hash","metadata_hash","mask_base_hash",
                  "mask_master_hash","mask_live_hash","visibility_base_hash",
                  "visibility_master_hash","sculpt","top","verts","corners","layers",
                  "surface_hash","native_hash")
            data=dict.fromkeys(keys,1)
            data.update(label="parallel_shadow_final",pending_coords=0,native_available=1,
                        invalid=0,mask_dirty=0,surface_read=1)
            return ["[T1539_COVERAGE_AUDIT] result=MATCH",
                    "[T1539_PREWRITE_SHADOW] result=MATCH_NET_SHADOW captured=1 changed_grids=1 reference_grids=1 changed_samples=5 reference_samples=5 original_mismatch=0 bytes=24 parallel="+mode,
                    "[T1538_PUBLICATION] result=1 rebound=1",
                    "[T1534_ROUTE] result=REGIONAL"]*2+[
                    "[MULTIRES_BASE_AUDIT] "+json.dumps(data)]
        self.assertEqual(audit04_check_parallel(log("0"),log("1"))["windows"],2)
        with self.assertRaises(ValueError):
            audit04_check_parallel(log("0"),log("0"))
        with self.assertRaises(ValueError):
            audit04_check_parallel(log("0"),[l.replace("bytes=24","bytes=48") for l in log("1")])
    def test_sparsecoverage_gate(self):
        rows=[]
        for window in (1,2):
            rows.extend(["[T1539_COVERAGE_AUDIT] result=MATCH",
                f"[T1539_PREWRITE_SHADOW] result=MATCH_NET_SHADOW window={window} captured=1 changed_grids=1 reference_grids=1 changed_samples=5 reference_samples=5 original_mismatch=0 bytes=24",
                f"[T1539_SPARSE_COVERAGE_CANDIDATE] result=MATCH window={window} captured=1 changed=5 authority=0",
                "[T1538_PUBLICATION] result=1 rebound=1",
                "[T1534_ROUTE] result=REGIONAL"])
        self.assertEqual(audit04_check_sparsecoverage(rows)["windows"],2)
        with self.assertRaises(ValueError):
            audit04_check_sparsecoverage([r.replace("authority=0","authority=1") for r in rows])
        with self.assertRaises(ValueError):
            audit04_check_sparsecoverage([r for r in rows if "CANDIDATE" not in r])
    def test_invalid(self):
        with tempfile.TemporaryDirectory() as root:
            a=Path(root)/"a";b=Path(root)/"b"
            p=np.zeros((4,3));q=p.copy();q[0,0]=np.nan
            self.write(a,p,[0]*4,[0]*4);self.write(b,q,[0]*4,[0]*4)
            self.assertEqual(compare(a,b)["nonfinite_samples"],1)
            with b.open("ab") as f:f.write(b"x")
            with self.assertRaises(ValueError):compare(a,b)

def blender_preflight(expected):
    import bpy
    actual = bpy.app.build_hash.decode("ascii", "replace")
    require(len(actual) in (12, 40) and expected.startswith(actual),
            "Native build mismatch: " + actual)
    fingerprint = bpy.ops.sculpt.multires_base_fingerprint.get_rna_type().properties
    stroke = bpy.ops.sculpt.brush_stroke.get_rna_type().properties
    require("audit03_dump_path" in fingerprint, "Native audit03_dump_path RNA property missing")
    require(fingerprint["audit03_dump_path"].type == "STRING", "Invalid capture property type")
    require("override_location" in stroke, "Native override_location property missing")
    print("AUDIT03_PREFLIGHT", json.dumps({
        "build_hash": actual, "numpy": np.__version__, "python": sys.version,
        "capture_property": True, "override_location": True,
    }), flush=True)

def main(argv=None):
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test",action="store_true")
    parser.add_argument("--raw",type=Path)
    parser.add_argument("--reports",type=Path)
    parser.add_argument("--output",type=Path)
    parser.add_argument("--expected-native-hash")
    parser.add_argument("--audit04",action="store_true")
    args=parser.parse_args(argv)
    if args.expected_native_hash:
        blender_preflight(args.expected_native_hash)
    if args.self_test:
        ok = unittest.TextTestRunner(verbosity=2).run(
            unittest.defaultTestLoader.loadTestsFromTestCase(TestSurface)).wasSuccessful()
        if ok:
            print("AUDIT03_COMPARATOR_SELFTEST_PASS", flush=True)
        return 0 if ok else 1
    if not args.raw or not args.reports or not args.output:parser.error("--raw --reports --output required")
    result=audit04_gate(args.raw,args.reports) if args.audit04 else campaign(args.raw,args.reports)
    args.output.write_text(json.dumps(result,indent=2,allow_nan=False)+"\n",encoding="utf-8")
    print(json.dumps(result,indent=2,allow_nan=False))
    print("AUDIT04_VALIDATION_COMPLETE" if args.audit04 else "AUDIT03_COMPARATOR_RESULT_COMPLETE", flush=True)
    return 0

if __name__=="__main__":
    if "--" in sys.argv:
        # Blender passes its own command line before the separator.
        # Let --python-exit-code handle any exception; no embedded SystemExit.
        code = main(sys.argv[sys.argv.index("--") + 1:])
        if code:
            raise RuntimeError("AUDIT03 comparator failed: " + str(code))
    else:
        raise SystemExit(main())
