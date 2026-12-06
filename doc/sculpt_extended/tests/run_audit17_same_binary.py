# SPDX-License-Identifier: GPL-2.0-or-later
"""AUDIT17 isolated L4 Mask/ShapeKey and Subdivide Undo diagnostics.
No rebuild, no source checkout, no original fixture edits. Windows UI-native.
"""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
import time

PIN = "71127259e436849bca6ae32fbfa028bef51bdbbf"
BASE = "doc/sculpt_extended/tests/"
ROUTES = ("GLOBAL", "LOCAL_BASE", "REUSE", "NUMERIC", "BINDING",
          "INDEX_VERIFY", "ALL_VERIFY")

def sha(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1024*1024), b""):
            h.update(chunk)
    return h.hexdigest()

def dump(path, obj):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(obj, indent=2, allow_nan=False)+"\n", encoding="utf-8")
    tmp.replace(path)

def replace_once(text, old, new):
    if text.count(old) != 1:
        raise ValueError("Pinned probe mismatch: "+old[:100])
    return text.replace(old, new)

def load_pinned(source, name):
    return subprocess.check_output(["git", "-C", str(source), "show",
                                    PIN+":"+BASE+name]).decode("utf-8")

def scalar_marker_probe(original):
    """Bracket scalar setter and graph update without new reads, tags or asserts."""
    return replace_once(original, '''    for i,target in enumerate((0.125,0.375,0.25)):
        key().value=target
        bpy.context.view_layer.update()
''', '''    for i,target in enumerate((0.125,0.375,0.25)):
        print("AUDIT17_SCALAR_SET_BEGIN",i,flush=True)
        setter_begin=time.perf_counter()
        key().value=target
        setter_ms=(time.perf_counter()-setter_begin)*1000
        print("AUDIT17_SCALAR_SET_END",i,flush=True)
        print("AUDIT17_SCALAR_UPDATE_BEGIN",i,flush=True)
        update_begin=time.perf_counter()
        bpy.context.view_layer.update()
        update_ms=(time.perf_counter()-update_begin)*1000
        print("AUDIT17_SCALAR_UPDATE_END",i,flush=True)
        print("AUDIT17_SCALAR_TIME",i,setter_ms,update_ms,flush=True)
''')


def scalar_phase_summary(lines):
    """Count observed events, never infer authority from pointers or absent rows."""
    records={}
    timings={}
    active=None
    for line in lines:
        if line.startswith("AUDIT17_SCALAR_TIME "):
            parts=line.split()
            if len(parts)==4 and parts[1].isdigit():
                try:
                    setter,update=map(float,parts[2:])
                    if 0<=setter<float("inf") and 0<=update<float("inf"):
                        timings[parts[1]]={"setter_ms":setter,"update_ms":update,"total_ms":setter+update}
                except ValueError:
                    pass
            continue
        if line.startswith("AUDIT17_SCALAR_"):
            parts=line.split()
            if len(parts)!=2 or not parts[1].isdigit():
                continue
            marker,index=parts
            phase=marker.removeprefix("AUDIT17_SCALAR_")
            if phase.endswith("_BEGIN"):
                active=index+":"+phase[:-6]
                if active in records:
                    records[active]["duplicate_begin"]=True
                else:
                    records[active]={"complete":False,"events":{}}
            elif phase.endswith("_END"):
                key=index+":"+phase[:-4]
                if active==key:
                    records[key]["complete"]=True
                    active=None
            continue
        if active is not None:
            for marker in ("AUDIT17_MASK_MASTER","AUDIT17_MASK_COPY","AUDIT17_MASK_INPUT",
                           "AUDIT12_GRAPH_RETIRE","AUDIT12_GRAPH_OUTPUT",
                           "AUDIT12_GRAPH_PUBLICATION","AUDIT12_CCG_LIFETIME",
                           "AUDIT12_SHAPE_LIFETIME","SHAPEKEY_LOCAL","SHAPEKEY_OSD"):
                if "["+marker+"]" in line:
                    events=records[active]["events"]
                    events[marker]=events.get(marker,0)+1
    return {"phases":records,"timings":timings,"authority":False,
            "note":"Observed counts only; missing phase or event is not proof of no work."}


def mask_probe(original):
    original=replace_once(original, '''    def snap(label):
        return channel_snapshot(out,label)
''', '''    def snap(label):
        row=channel_snapshot(out,label)
        if label in ("ext_mask_after","ext_mask_redo_repeat_1") or label.startswith(("ext_shape_","ext_graph_")):
            # Read-only, bounded L4 export. Never export L7 sample arrays.
            if row["sample_count"]<=1048576:
                target=out/(label+"_export.json")
                try:
                    result=bpy.ops.sculpt.polypaint_blur_probe_v01(action="EXPORT",filepath=str(target))
                    if result!={"FINISHED"}:
                        print("AUDIT17_EXPORT_REFUSED",label,sorted(result),flush=True)
                except Exception:
                    traceback.print_exc()
            # Separate native fingerprints; failure is diagnostic, not a bypass.
            try:
                result=bpy.ops.sculpt.multires_base_fingerprint(label="a17_"+label,
                    include_layer_payloads=True,include_surface=True)
                print("AUDIT17_MASTER_PROBE",label,sorted(result),flush=True)
            except Exception:
                traceback.print_exc()
        return row
''')
    return replace_once(original, '''    # Keep accumulated mask while changing the scalar composition several times.
    for i,target in enumerate((0.125,0.375,0.25)):
        key().value=target
        bpy.context.view_layer.update()
''', '''    # Disposable graph A/B: keep the original assertions and compare the
    # same read probes with and without explicitly tagging the Mesh ID.
    graph_mode=os.environ.get("AUDIT17_GRAPH_MASK_PROBE","")
    if graph_mode:
        print("AUDIT19_GRAPH_PRE_TAG",graph_mode,flush=True)
        pre_tag=snap("ext_graph_before_tag")
        if graph_mode=="MESH_TAG":
            ob().data.update_tag()
        elif graph_mode=="OBJECT_TAG":
            ob().update_tag(refresh={"DATA"})
        print("AUDIT19_GRAPH_UPDATE_BEGIN",graph_mode,flush=True)
        bpy.context.view_layer.update()
        print("AUDIT19_GRAPH_UPDATE_END",graph_mode,flush=True)
        post_tag=snap("ext_graph_after_tag")
        (out/"graph_pre_scalar.json").write_text(json.dumps(dict(mode=graph_mode,
            before=pre_tag,after=post_tag,expected=after),indent=2),encoding="utf-8")
    # Keep accumulated mask while changing the scalar composition several times.
    for i,target in enumerate((0.125,0.375,0.25)):
        print("AUDIT17_SCALAR_SET_BEGIN",i,flush=True)
        key().value=target
        print("AUDIT17_SCALAR_SET_END",i,flush=True)
        if graph_mode:
            snap("ext_graph_after_set_"+str(i))
        print("AUDIT17_SCALAR_UPDATE_BEGIN",i,flush=True)
        bpy.context.view_layer.update()
        print("AUDIT17_SCALAR_UPDATE_END",i,flush=True)
''')

def mask_refusal_probe(original):
    # This route intentionally stops at a refused Mask Undo. It must not be
    # interpreted as completion of the normal extended campaign.
    return replace_once(original, '''    finished(bpy.ops.ed.undo("EXEC_DEFAULT",True),"mask undo")
''', '''    refusals=[]
    for attempt in range(2):
        try:
            status=bpy.ops.ed.undo("EXEC_DEFAULT",True)
        except RuntimeError as exc:
            status={"CANCELLED"}
            print("AUDIT17_MASK_REFUSAL_REPORT",str(exc),flush=True)
        require(status=={"CANCELLED"},"Mask Undo refusal did not cancel")
        require(snap("ext_mask_refusal_"+str(attempt))==after,
                "Refused Undo changed channels or the applied Mask")
        refusals.append(sorted(status))
    return dict(result="MASK_REFUSAL_OBSERVED",attempts=refusals,channels=after,
                production_authority=False)
''')

def undo_probe(original):
    # The pinned fixture omitted the Python undo argument: retain that
    # behavior as control, compare explicit operator-owned Undo recording.
    original=replace_once(original, 'status=sorted(bpy.ops.object.multires_subdivide(modifier=mod().name,mode=MODE))',
        'status=sorted(bpy.ops.object.multires_subdivide("EXEC_DEFAULT",os.environ.get("AUDIT17_UNDO_OPERATOR_PUSH")=="1",modifier=mod().name,mode=MODE))')
    original=replace_once(original, '''                        finished(bpy.ops.ed.undo(),"undo subdivision")
''', '''                        # Record the entire scene, not only the active object.
                        def state(label):
                            active=bpy.context.object
                            REPORT.setdefault("undo_states",[]).append(dict(
                                label=label,active=active.name if active else None,
                                context_mode=bpy.context.mode,
                                filepath=bpy.data.filepath,
                                objects=[dict(name=o.name,mode=o.mode,type=o.type,
                                    selected=o.select_get() if o.name in bpy.context.view_layer.objects else None,
                                    modifiers=[dict(name=m.name,type=m.type,
                                        top=m.total_levels if m.type=="MULTIRES" else None)
                                        for m in o.modifiers]) for o in bpy.data.objects]))
                            dump()
                        state("before_optional_checkpoint")
                        if os.environ.get("AUDIT17_UNDO_POST_PUSH")=="1":
                            finished(bpy.ops.ed.undo_push(message="Audit17 L3 checkpoint"),"L3 checkpoint")
                        state("before_undo")
                        result=bpy.ops.ed.undo("EXEC_DEFAULT",True) if os.environ.get(
                            "AUDIT17_UNDO_OPERATOR_PUSH")=="1" else bpy.ops.ed.undo()
                        state("after_undo")
                        finished(result,"undo subdivision")
''')
    return replace_once(original, '''                        finished(bpy.ops.ed.redo(),"redo subdivision")
''', '''                        result=bpy.ops.ed.redo("EXEC_DEFAULT",True) if os.environ.get(
                            "AUDIT17_UNDO_OPERATOR_PUSH")=="1" else bpy.ops.ed.redo()
                        state("after_redo")
                        finished(result,"redo subdivision")
''')

def analyze_masks(folder):
    base=folder/"ext_mask_redo_repeat_1_export.json"
    if not base.is_file():
        return {"result":"NO_BASELINE_EXPORT"}
    before=json.loads(base.read_text(encoding="utf-8"))
    a=before.get("mask",[])
    if not a:
        return {"result":"NO_MASK_SAMPLES"}
    comparisons={}
    targets=list(folder.glob("ext_shape_*_export.json"))+list(folder.glob("ext_graph_*_export.json"))
    for target in sorted(targets):
        b=json.loads(target.read_text(encoding="utf-8"))
        values=b.get("mask",[])
        if len(values)!=len(a):
            comparisons[target.stem]={"result":"LENGTH_MISMATCH","before":len(a),"after":len(values)}
            continue
        level=int(before.get("level",0))
        # Blender CCG side is 2^(level-1)+1; use only if layout agrees.
        side=(1<<(level-1))+1 if level>=1 else 0
        area=side*side
        grids=set()
        changed=0
        max_abs=0.0
        examples=[]
        for i,(x,y) in enumerate(zip(a,values)):
            if struct.pack("<f",x)==struct.pack("<f",y):
                continue
            changed+=1
            max_abs=max(max_abs,abs(x-y))
            if area and len(a)%area==0:
                grids.add(i//area)
            if len(examples)<32:
                examples.append({"index":i,"before":x,"after":y,
                                 "grid":i//area if area and len(a)%area==0 else None})
        comparisons[target.stem]={"result":"EQUAL" if not changed else "DIFFERENT",
            "samples":len(a),"changed":changed,"changed_grids":len(grids),
            "grid_mapping":"inferred from live level and divisibility; not native ownership proof",
            "max_abs":max_abs,"first_differences":examples,
            "mask_hash_before":before.get("mask_hash"),"mask_hash_after":b.get("mask_hash"),
            "protection_hash_before":before.get("protection_hash"),
            "protection_hash_after":b.get("protection_hash")}
    return {"result":"COMPARED" if comparisons else "NO_SHAPE_EXPORT","comparisons":comparisons}

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--source",type=Path,required=True)
    p.add_argument("--blender",type=Path,required=True)
    p.add_argument("--root",type=Path,required=True)
    p.add_argument("--timeout",type=int,default=1200)
    p.add_argument("--level",type=int,choices=range(2,8),default=4)
    p.add_argument("--fixture",type=Path,help="Read-only representative BLEND for A10 matrix")
    p.add_argument("--owner-sync-ab",action="store_true",
                   help="Extend Mask matrix with original-owner sync and early-global A/B")
    p.add_argument("--layer-cache-sync-probe",action="store_true",
                   help="Repeat the six-route matrix with experimental evaluated Mesh sync; compare separate control campaign")
    p.add_argument("--binary-commit",default=PIN,
                   help="Exact Git SHA of the installed binary; probe sources stay pinned to FIX01")
    mode=p.add_mutually_exclusive_group()
    mode.add_argument("--graph-only",action="store_true",help="Graph A/B and plain ALL_VERIFY control")
    mode.add_argument("--mask-isolation",action="store_true",
                      help="Independent flag ablations plus graph controls on the same L4 fixture")
    mode.add_argument("--mask-publish-sync",action="store_true",
                      help="A10 native Mask Undo/Redo publication tag A/B; requires A10 executable")
    mode.add_argument("--compact-only",action="store_true",help="Repeat Legacy and Compact in fresh processes")
    mode.add_argument("--mask-refusal",action="store_true",
                      help="Observe two pre-swap Mask Undo refusals on an A7-or-later binary")
    args=p.parse_args()
    source=args.source.resolve(strict=True)
    exe=args.blender.resolve(strict=True)
    if args.owner_sync_ab and (not args.mask_publish_sync or args.layer_cache_sync_probe):
        p.error("--owner-sync-ab requires --mask-publish-sync without layer-cache-sync-probe")
    if args.layer_cache_sync_probe and not args.mask_publish_sync:
        p.error("--layer-cache-sync-probe requires --mask-publish-sync")
    if (args.fixture is not None or args.level!=4) and not args.mask_publish_sync:
        p.error("--fixture and non-default levels require --mask-publish-sync")
    if args.timeout<60:
        p.error("timeout must be at least 60 seconds")
    binary_commit=args.binary_commit.lower()
    if len(binary_commit)!=40 or any(ch not in "0123456789abcdef" for ch in binary_commit):
        p.error("binary commit must be a full Git SHA")
    subprocess.check_call(["git","-C",str(source),"cat-file","-e",binary_commit+"^{commit}"])
    if args.owner_sync_ab:
        owner_gate="a9e1766b81968affc89090027dc7b3b884b5a995"
        if subprocess.run(["git","-C",str(source),"merge-base","--is-ancestor",owner_gate,binary_commit]).returncode:
            p.error("Owner sync A/B requires A10.19-20 native binary or descendant")
    if args.layer_cache_sync_probe:
        sync_gate="4a7d0e3e16e40cc07541546c4102d441a3bcd92a"
        if subprocess.run(["git","-C",str(source),"merge-base","--is-ancestor",sync_gate,binary_commit]).returncode:
            p.error("Layer-cache sync probe requires A10.11-13 native binary or descendant")
    if args.mask_publish_sync:
        gate="7188ca4e452b5bf912a0ce5a916580120a937f9b"
        if subprocess.run(["git","-C",str(source),"merge-base","--is-ancestor",gate,binary_commit]).returncode:
            p.error("A10 cumulative matrix requires a binary built from A10.10 or a descendant")
    if args.mask_refusal:
        gate="386699c555728b97ec499ef3a4bfa2932dc8d490"
        if subprocess.run(["git","-C",str(source),"merge-base","--is-ancestor",gate,binary_commit]).returncode:
            p.error("Mask refusal route requires A7 or a descendant")
    binary=sha(exe)
    out=args.root.resolve()/("AUDIT17_SAME_BINARY_"+time.strftime("%Y%m%d_%H%M%S"))
    out.mkdir(parents=True,exist_ok=False)
    scripts=out/"scripts"
    scripts.mkdir()
    original=load_pinned(source,"t1539_audit11_native.py")
    f2g=load_pinned(source,"t1539_audit14_f2g_native.py")
    for name,code in (("original.py",original),("mask.py",mask_probe(original)),
                      ("scalar_markers.py",scalar_marker_probe(original)),
                      ("mask_refusal.py",mask_refusal_probe(original)),
                      ("undo.py",undo_probe(f2g)),("compact.py",f2g),
                      ("run11.py",load_pinned(source,"run_t1539_audit11.py")),
                      ("runf2g.py",load_pinned(source,"run_t1539_audit14_f2g.py"))):
        compile(code,name,"exec")
        (scripts/name).write_text(code,encoding="utf-8")
    spec=importlib.util.spec_from_file_location("pinned_run11",scripts/"run11.py")
    run11=importlib.util.module_from_spec(spec)
    spec.loader.exec_module(run11)
    identity={"binary_source":binary_commit,"binary_sha256":binary,"executable":str(exe),
              "probe_source":PIN,"production_authority":False}
    dump(out/"identity.json",identity)
    results={}
    def invoke(name,flags,script,fixture=None):
        d=out/name
        d.mkdir()
        flags=dict(flags)
        dump(d/"flags.json",flags)
        env={k:v for k,v in os.environ.items() if not k.startswith(
            ("BLENDER_","T153","T13_","T15_","BSE_F2G_","AUDIT17_"))}
        env.update(flags)
        command=[str(exe),"--factory-startup","--disable-autoexec"]
        if fixture is not None:
            command.append(str(fixture))
        command+=["--python-exit-code","1","--python",str(scripts/script)]
        try:
            if sha(exe)!=binary:
                raise RuntimeError("Binary changed")
            with (d/"stdout.log").open("wb") as stdout,(d/"stderr.log").open("wb") as stderr:
                status=subprocess.run(command,env=env,stdout=stdout,stderr=stderr,
                                      timeout=args.timeout).returncode
            result={"exit":status}
        except Exception as exc:
            result={"error":str(exc)}
        for name2 in ("native","extended"):
            file=d/(name2+".json")
            if file.is_file():
                try:
                    row=json.loads(file.read_text(encoding="utf-8"))
                    result[name2]={"result":row.get("result"),"error":row.get("error")}
                except Exception as exc:
                    result[name2]={"error":str(exc)}
        if script=="mask.py":
            try:
                result["mask_comparison"]=analyze_masks(d)
            except Exception as exc:
                result["mask_comparison"]={"error":str(exc)}
        results[name]=result
        dump(out/"results.json",results)
        print(name,result.get("exit"),result.get("extended",result.get("native")),flush=True)
        return result

    if args.compact_only:
        spec=importlib.util.spec_from_file_location("pinned_f2g",scripts/"runf2g.py")
        f2g_check=importlib.util.module_from_spec(spec)
        spec.loader.exec_module(f2g_check)
        fingerprints={}
        for case in ("LAYER_LEGACY","LAYER_COMPACT"):
            for trial in (1,2):
                name=case+"_"+str(trial)
                d=out/name
                status=invoke(name,dict(BSE_F2G_OUT=str(d),BSE_F2G_CASE=case,
                    BSE_F2G_MODE="CATMULL_CLARK",BSE_F2G_HEAD=binary_commit,
                    BSE_F2G_BINARY_SHA=binary,
                    BLENDER_SCULPT_SUBDIVIDE_COMPACT="1" if case=="LAYER_COMPACT" else "0",
                    BLENDER_SCULPT_SUBDIVIDE_COMPACT_EMPTY_EXPERIMENT="0",
                    BLENDER_SCULPT_SUBDIVIDE_BASE_REJECT_STAGED="0",
                    BLENDER_SCULPT_SUBDIVIDE_TRACE_AUDIT17="1"),"compact.py")
                try:
                    record=f2g_check.validate_case(d,case,status.get("exit"),binary_commit,binary)
                    fingerprints[name]=record["fingerprints"]
                except Exception as exc:
                    results[name]["validation_error"]=str(exc)
                dump(out/"results.json",results)
        comparisons={}
        for a,b in (("LAYER_LEGACY_1","LAYER_LEGACY_2"),
                    ("LAYER_COMPACT_1","LAYER_COMPACT_2"),
                    ("LAYER_LEGACY_1","LAYER_COMPACT_1"),
                    ("LAYER_LEGACY_2","LAYER_COMPACT_2")):
            key=a+"__"+b
            if a not in fingerprints or b not in fingerprints:
                comparisons[key]={"result":"NOT_EXERCISED"}
                continue
            left,right=fingerprints[a],fingerprints[b]
            comparisons[key]={"result":"COMPARED","labels": {
                label:f2g_check.parity(left[label],right[label])
                for label in sorted(set(left)&set(right))},
                "missing_labels":sorted(set(left)^set(right))}
        dump(out/"compact_comparison.json",comparisons)
        if sha(exe)!=binary:
            raise RuntimeError("Binary changed")
        print("AUDIT17 COMPACT REPORT:",out,flush=True)
        return

    # Fresh factory fixture or an explicitly supplied read-only BLEND.
    fixed=dict(run11.FIXED,T1539_AUDIT11_HEAD=binary_commit,T1539_AUDIT11_BINARY_SHA=binary,
               T1539_AUDIT11_LEVEL=str(args.level))
    if args.fixture is None:
        prep=out/"FIXTURE_PREP"
        target=prep/"factory.blend"
        r=invoke("FIXTURE_PREP",dict(fixed,T1539_AUDIT11_INPUT="",T1539_AUDIT11_INPUT_SHA="",
            T1539_AUDIT11_OUT=str(prep),T1539_AUDIT11_PREPARE="1",
            BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539=str(prep/"native_batch.jsonl")),"original.py")
        if r.get("exit")!=0 or not target.is_file() or "AUDIT11_FACTORY_COMPLETE" not in (
                prep/"stdout.log").read_text(encoding="utf-8",errors="replace"):
            raise RuntimeError("Fixture preparation failed; preserve "+str(out))
    else:
        target=args.fixture.resolve(strict=True)
        if not target.is_file() or target.suffix.lower()!=".blend":
            p.error("Expected an existing BLEND fixture")
    fixture_sha=sha(target)
    identity.update(fixture_sha256=fixture_sha,fixture=str(target),level=args.level,
                    factory_fixture=args.fixture is None)
    dump(out/"identity.json",identity)
    if args.mask_refusal:
        name="MASK_REFUSAL"
        d=out/name
        flags=dict(fixed,**dict(zip(run11.NAMES,run11.CASES["GLOBAL"])))
        flags.update(T1539_AUDIT11_INPUT=str(target),T1539_AUDIT11_INPUT_SHA=fixture_sha,
                     T1539_AUDIT11_OUT=str(d),T1539_AUDIT11_EXTENDED="1",
                     BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539=str(d/"native_batch.jsonl"),
                     BLENDER_SCULPT_UNDO_REJECT_MASK_STAGE_AUDIT17="1")
        result=invoke(name,flags,"mask_refusal.py",target)
        log=(d/"stderr.log").read_text(encoding="utf-8",errors="replace")
        count=log.count("[AUDIT12_MASK_RESTORE] refused invalid view or payload before swap")
        passed=(result.get("exit")==0 and count==2 and
                result.get("native",{}).get("result")=="COMPLETE_NATIVE" and
                result.get("extended",{}).get("result")=="MASK_REFUSAL_OBSERVED" and
                sha(target)==fixture_sha and sha(exe)==binary)
        dump(out/"mask_refusal_validation.json",dict(result="PASS_DIAGNOSTIC" if passed else
            "REVIEW_REQUIRED",native_refusal_count=count,production_authority=False))
        print("AUDIT17 MASK REFUSAL REPORT:",out,flush=True)
        if not passed:
            raise RuntimeError("Mask refusal diagnostic failed")
        return

    # Plain ALL_VERIFY control detects any effect of the additional read probes.
    graph_routes=("ALL_VERIFY_GRAPH_CONTROL","ALL_VERIFY_MESH_TAG","ALL_VERIFY_OBJECT_TAG")
    # Single-factor ablations from the failing ALL_VERIFY configuration.
    # Disable the index and its verifier together as one functional unit.
    ablations={"ALL_WITHOUT_REUSE":(1,), "ALL_WITHOUT_NUMERIC":(2,),
               "ALL_WITHOUT_BINDING":(3,), "ALL_WITHOUT_INDEX":(4,5),
               "ALL_WITHOUT_INDEX_VERIFY":(5,)}
    routes=("ALL_VERIFY_CONTROL",)+(() if args.graph_only else ROUTES)+graph_routes
    if args.mask_isolation:
        routes=routes+tuple(ablations)
    publish_routes={"ALL_VERIFY_PUBLISH_SYNC":"SYNC",
                    "ALL_VERIFY_PUBLISH_GEOMETRY":"GEOMETRY"}
    deferred_routes={"ALL_VERIFY_DEFERRED_SYNC":"SYNC",
                     "ALL_VERIFY_DEFERRED_GEOMETRY":"GEOMETRY"}
    if args.mask_publish_sync:
        # Keep the original assertion sequence and avoid extra graph reads/tags.
        routes=("GLOBAL","ALL_VERIFY_CONTROL",*publish_routes,*deferred_routes)
    owner_routes=("ALL_VERIFY_OWNER_SYNC","ALL_VERIFY_EARLY_GLOBAL_OWNER_SYNC") if args.owner_sync_ab else ()
    early_routes=("ALL_VERIFY_EARLY_GLOBAL_DEFERRED_SYNC","ALL_VERIFY_EARLY_GLOBAL_OWNER_SYNC") if args.owner_sync_ab else ()
    if args.owner_sync_ab:
        deferred_routes["ALL_VERIFY_EARLY_GLOBAL_DEFERRED_SYNC"]="SYNC"
        routes=routes+(owner_routes[0],)+early_routes
    baseline_extended=None
    for route in routes:
        if sha(target)!=fixture_sha:
            raise RuntimeError("Factory fixture changed")
        d=out/route
        base_case="ALL_VERIFY" if (route=="ALL_VERIFY_CONTROL" or route in graph_routes or
                                   route in ablations or route in publish_routes or
                                   route in deferred_routes or route in owner_routes or
                                   route in early_routes) else route
        values=list(run11.CASES[base_case])
        for index in ablations.get(route,()):
            values[index]="0"
        # Capture actual modifier input on every route, not only the tag A/B.
        flags=dict(fixed,**dict(zip(run11.NAMES,values)))
        flags["BLENDER_MULTIRES_MASK_INPUT_TRACE_AUDIT17"]="1"
        if args.mask_publish_sync:
            flags["BLENDER_MULTIRES_LAYER_COPY_TRACE_AUDIT17"]="1"
        if args.layer_cache_sync_probe:
            flags["BLENDER_MULTIRES_LAYER_CACHE_MESH_SYNC_AUDIT17"]="1"
        flags.update(T1539_AUDIT11_INPUT=str(target),T1539_AUDIT11_INPUT_SHA=fixture_sha,
                     T1539_AUDIT11_OUT=str(d),T1539_AUDIT11_EXTENDED="1",
                     BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539=str(d/"native_batch.jsonl"))
        if route in graph_routes:
            flags["AUDIT17_GRAPH_MASK_PROBE"]={"ALL_VERIFY_MESH_TAG":"MESH_TAG",
                "ALL_VERIFY_OBJECT_TAG":"OBJECT_TAG","ALL_VERIFY_GRAPH_CONTROL":"CONTROL"}[route]
        if route in publish_routes:
            flags["BLENDER_MULTIRES_MASK_PUBLISH_SYNC_AUDIT17"]=publish_routes[route]
        if route in deferred_routes:
            flags["BLENDER_MULTIRES_MASK_DEFERRED_SYNC_AUDIT17"]=deferred_routes[route]
        if route in owner_routes:
            flags["BLENDER_MULTIRES_MASK_OWNER_SYNC_AUDIT17"]="1"
        if route in early_routes:
            flags["BLENDER_SHAPEKEY_EARLY_GLOBAL_AUDIT17"]="1"
        invoke(route,flags,"scalar_markers.py" if args.mask_publish_sync else
               ("original.py" if route=="ALL_VERIFY_CONTROL" else "mask.py"),target)
        # Keep the original raw trace as evidence, including failed processes.
        log_path=d/"stdout.log"
        log=log_path.read_text(encoding="utf-8",errors="replace") if log_path.is_file() else ""
        markers=("AUDIT17_MASK_INPUT","AUDIT17_MASK_MASTER","AUDIT17_MASK_COPY",
                 "AUDIT17_MASK_PUBLISH_SYNC","AUDIT17_MASK_TICKET","AUDIT17_VISIBILITY_COMMIT",
                 "AUDIT17_LAYER_COPY","AUDIT17_LAYER_CACHE_SYNC",
                 "AUDIT17_MASK_OWNER_SYNC","AUDIT17_EARLY_GLOBAL",
                 "AUDIT19_GRAPH_","AUDIT17_SCALAR_",
                 "AUDIT12_MASK_ROUNDTRIP","AUDIT12_SHAPE_LIFETIME","AUDIT12_CCG_LIFETIME",
                 "AUDIT12_GRAPH","SHAPEKEY_LOCAL","SHAPEKEY_DISPLACEMENT","SHAPEKEY_OSD","OSD_EXACT_CPU")
        trace=[line for line in log.splitlines() if any(token in line for token in markers)]
        (d/"mask_input_timeline.txt").write_text("\n".join(trace)+"\n",encoding="utf-8")
        results[route]["mask_input_trace_rows"]=sum("[AUDIT17_MASK_INPUT]" in line for line in trace)
        results[route]["mask_master_trace_rows"]=sum("[AUDIT17_MASK_MASTER]" in line for line in trace)
        results[route]["mask_copy_trace_rows"]=sum("[AUDIT17_MASK_COPY]" in line for line in trace)
        results[route]["mixed_visibility_publications"]=sum(
            "[AUDIT17_VISIBILITY_COMMIT]" in line and "coords_pending=1 " in line for line in trace)
        results[route]["layer_cache_sync_events"]=sum("[AUDIT17_LAYER_CACHE_SYNC]" in line for line in trace)
        results[route]["layer_copy_events"]=sum("[AUDIT17_LAYER_COPY]" in line for line in trace)
        results[route]["layer_cache_sync_exercised"]=bool(results[route]["layer_cache_sync_events"])
        err_path=d/"stderr.log"
        err=err_path.read_text(encoding="utf-8",errors="replace") if err_path.is_file() else ""
        results[route]["mandatory_retire_after_refusal"]=err.count("REFUSED_MANDATORY_DISCARD")
        phase_summary=scalar_phase_summary(trace)
        dump(d/"scalar_phase_summary.json",phase_summary)
        if args.owner_sync_ab:
            owner_events=sum("[AUDIT17_MASK_OWNER_SYNC]" in line for line in trace)
            early_events=sum("[AUDIT17_EARLY_GLOBAL]" in line for line in trace)
            local_events=sum("[SHAPEKEY_LOCAL]" in line for line in trace)
            prepared_builds=sum("[SHAPEKEY_OSD]" in line and "PREPARED_BUILD" in line for line in trace)
            results[route]["owner_sync_ab"]={"owner_events":owner_events,"early_events":early_events,
                "local_events":local_events,"prepared_builds":prepared_builds,
                "owner_evidence":bool(owner_events) if route in owner_routes else not owner_events,
                "early_evidence":bool(early_events) and not local_events and not prepared_builds
                    if route in early_routes else not early_events}
        if args.mask_publish_sync:
            rows=[line for line in trace if "[AUDIT17_MASK_PUBLISH_SYNC]" in line]
            expected=publish_routes.get(route)
            observed=bool(rows) and all("mode="+str(expected)+" " in line for line in rows)
            evidence=(observed if expected else not rows)
            tickets=[line for line in trace if "[AUDIT17_MASK_TICKET]" in line]
            commits=[line for line in tickets if "event=COMMIT " in line and "accepted=1 " in line]
            queues=[line for line in tickets if "event=QUEUE " in line]
            deferred=deferred_routes.get(route)
            # Ticket identity must originate in a preceding successful publication;
            # repeated queued tickets are invalid evidence, even on a passing route.
            seen=set()
            queued=set()
            valid_queues=bool(queues)
            for line in tickets:
                fields=dict(word.split("=",1) for word in line.split() if "=" in word)
                if fields.get("event")=="COMMIT" and fields.get("accepted")=="1":
                    seen.add(fields.get("observed"))
                elif fields.get("event")=="QUEUE":
                    ticket=fields.get("ticket")
                    valid_queues &= (bool(ticket) and ticket in seen and ticket not in queued
                                     and fields.get("mode")==deferred)
                    queued.add(ticket)
            if deferred:
                evidence=evidence and bool(commits) and valid_queues
            else:
                evidence=evidence and not tickets
            results[route]["publication_probe"]={
                "expected":expected or deferred,"rows":len(rows),"evidence":evidence,
                "ticket_commits":len(commits),"ticket_queues":len(queues)}
            row=results[route]
            row["reopen"]={"result":"NOT_EXERCISED"}
            if row.get("exit")==0 and row.get("extended",{}).get("result")=="PASS_EXTENDED_LIVE":
                try:
                    live=json.loads((d/"extended.json").read_text(encoding="utf-8"))
                    saved=d/"extended.blend"
                    saved_sha=sha(saved)
                    if saved_sha!=live["saved_sha256"] or sha(target)!=fixture_sha:
                        raise ValueError("Saved or input fixture identity mismatch")
                    # Reopen uses the original pinned oracle in a fresh process.
                    # Do not enable either experimental tag during this independent check.
                    reopen_flags=dict(flags,T1539_AUDIT11_REOPEN="1",
                        BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539=str(d/"reopen_native_batch.jsonl"))
                    reopen_flags.pop("BLENDER_MULTIRES_MASK_PUBLISH_SYNC_AUDIT17",None)
                    reopen_flags.pop("BLENDER_MULTIRES_MASK_DEFERRED_SYNC_AUDIT17",None)
                    reopen_flags.pop("BLENDER_MULTIRES_LAYER_CACHE_MESH_SYNC_AUDIT17",None)
                    reopen_flags.pop("BLENDER_MULTIRES_MASK_OWNER_SYNC_AUDIT17",None)
                    reopen_flags.pop("BLENDER_SHAPEKEY_EARLY_GLOBAL_AUDIT17",None)
                    reopened=invoke(route+"_REOPEN",reopen_flags,"original.py",saved)
                    oracle=json.loads((d/"reopen.json").read_text(encoding="utf-8"))
                    good=(reopened.get("exit")==0 and oracle["result"]=="PASS_REOPEN_ANIMATION" and
                          oracle["source_head"]==binary_commit and oracle["saved_sha256"]==saved_sha==sha(saved) and
                          oracle["channels"]==live["channels"] and
                          "AUDIT11_REOPEN_COMPLETE" in
                          (out/(route+"_REOPEN")/"stdout.log").read_text(encoding="utf-8",errors="replace"))
                    if not good:
                        raise ValueError("Fresh-process channel/animation evidence mismatch")
                    compared=(live["channels"],oracle["animated_channels"],live["value"])
                    if route=="GLOBAL":
                        baseline_extended=compared
                    row["reopen"]={"result":"PASS_REOPEN_ANIMATION",
                        "global_parity":baseline_extended is not None and compared==baseline_extended}
                except (OSError,ValueError,TypeError,KeyError) as exc:
                    row["reopen"]={"result":"INCOMPLETE_OR_FAILED","error":str(exc)}
        dump(out/"results.json",results)
    if args.mask_publish_sync:
        # A PASS without the intended native route is not valid evidence.
        # The untagged ALL_VERIFY failure is an expected negative control.
        checks={}
        for route in routes:
            row=results[route]
            checks[route]={"native_hook_exercised":row["publication_probe"]["evidence"],
                "extended_pass":row.get("exit")==0 and
                    row.get("extended",{}).get("result")=="PASS_EXTENDED_LIVE",
                "reopen_pass":row.get("reopen",{}).get("result")=="PASS_REOPEN_ANIMATION",
                "global_parity":row.get("reopen",{}).get("global_parity",False)}
        dump(out/"mask_publish_sync_validation.json",dict(
            result="REVIEW_REQUIRED",routes=checks,production_authority=False))
        if args.owner_sync_ab:
            dump(out/"owner_sync_ab_validation.json",dict(result="REVIEW_REQUIRED",
                routes={route:dict(checks[route],**results[route]["owner_sync_ab"]) for route in routes},
                production_authority=False))
    undo_routes=(("UNDO_ORIGINAL","0","0"),("UNDO_POST_PUSH","1","0"),("UNDO_OPERATOR_PUSH","0","1"))
    for route,post_push,operator_push in (() if args.graph_only or args.mask_isolation or args.mask_publish_sync else undo_routes):
        d=out/route
        invoke(route,dict(BSE_F2G_OUT=str(d),BSE_F2G_CASE="UNDO",
            BSE_F2G_MODE="CATMULL_CLARK",BSE_F2G_HEAD=binary_commit,BSE_F2G_BINARY_SHA=binary,
            BLENDER_SCULPT_SUBDIVIDE_COMPACT="0",
            BLENDER_SCULPT_SUBDIVIDE_COMPACT_EMPTY_EXPERIMENT="0",
            BLENDER_SCULPT_SUBDIVIDE_BASE_REJECT_STAGED="0",
            AUDIT17_UNDO_POST_PUSH=post_push,AUDIT17_UNDO_OPERATOR_PUSH=operator_push),"undo.py")
    if sha(target)!=fixture_sha or sha(exe)!=binary:
        raise RuntimeError("Input identity changed")
    print("AUDIT17 SAME-BINARY REPORT:",out,flush=True)
    print("Diagnostic only; inspect failures and native evidence.",flush=True)

if __name__=="__main__":
    main()
