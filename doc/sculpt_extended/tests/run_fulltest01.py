# SPDX-License-Identifier: GPL-2.0-or-later
"""FULLTEST01: isolated native qualification and opt-in subdivision A/B matrix."""
import argparse
from array import array
import hashlib
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys
import time

# Explicit experimental selectors, never a global enable of getenv flags.
P = "BLENDER_SCULPT_SUBDIVIDE_"
BASE = {P+s: "1" for s in (
    "COMPACT", "PARALLEL_V01", "COARSE_REUSE_V02", "MOVE_SCRATCH_V02",
    "MASK_SCRATCH_V04", "PREPARE_PARALLEL_V04", "TOPOLOGY_V03",
    "REGIONAL_V03", "COMBINED_V05", "ZERO_V01")}
NEW = {P+s: "1" for s in ("DETAIL_CACHE_V08", "ORIGINAL_XYZ_V08",
                           "DIRECT_TANGENT_V09", "ZERO_SCAN_V10")}
LAST = {P+"LAST_WRITER_V07": "1"}
CCG = {"BLENDER_MULTIRES_CCG_AUTO_BATCH_S05": "1",
       "BLENDER_SUBDIV_LIMIT_CACHE_S08": "1"}
PROFILES = {"P00_REFERENCE": {}, "P01_COMPACT": BASE,
            "P02_V08_V10": {**BASE, **NEW},
            "P03_V07_V10": {**BASE, **NEW, **LAST},
            "P04_CCG_AUTO": {**BASE, **NEW, **LAST, **CCG},
            # Scratch explicitly excludes simultaneous XYZ and detail caches.
            "P05_SUPPORT_SCRATCH": {**BASE, P+"SUPPORT_SCRATCH_V10":"1"},
            # Direct tangent is ineligible when the regional route is active.
            "P06_DENSE_TANGENT": {**BASE, **NEW, P+"REGIONAL_V03":"0"}}
FLAGS = set().union(*PROFILES.values())
# Avoid inherited selectors including fixture fault injection. Native Blender
# configuration is scoped to the case, never persisted in the artist profile.
def environment(case, flags):
    env = {k:v for k,v in os.environ.items() if not k.upper().startswith(
        ("BLENDER_", "BSE_", "T153", "T13_", "T15_", "T12_", "T09_", "AUDIT17_"))}
    for key in ("config","scripts","datafiles","tmp"):
        (case/key).mkdir()
    env.update(BLENDER_USER_CONFIG=str(case/"config"), BLENDER_USER_SCRIPTS=str(case/"scripts"),
               BLENDER_USER_DATAFILES=str(case/"datafiles"), TMP=str(case/"tmp"),
               TEMP=str(case/"tmp"), TMPDIR=str(case/"tmp"))
    env.update(flags)
    return env

def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda:f.read(1024*1024), b""):
            h.update(chunk)
    return h.hexdigest()

def save(path, data):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, indent=2, allow_nan=False)+"\n", encoding="utf-8")
    tmp.replace(path)

def require(condition, message):
    if not condition:
        raise RuntimeError(message)

def finished(result, label):
    require(result == {"FINISHED"}, label+": "+repr(result))

def snapshot(obj):
    import bpy
    bpy.context.view_layer.update()
    mod = next(m for m in obj.modifiers if m.type == "MULTIRES")
    mesh = obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
    coords = array("f",[0])* (3*len(mesh.vertices))
    mesh.vertices.foreach_get("co",coords)
    require(all(math.isfinite(x) for x in coords), "nonfinite surface")
    return dict(levels=[mod.total_levels, mod.levels, mod.sculpt_levels],
                layers=[[l.name,l.sculpt_uid,l.strength,l.residual_stage_count]
                        for l in mod.sculpt_layers],
                vertices=len(mesh.vertices), polygons=len(mesh.polygons),
                surface_sha256=hashlib.sha256(coords.tobytes()).hexdigest())

def worker(args):
    import bpy
    observed=bpy.app.build_hash.decode()
    require(bool(re.fullmatch(r"[0-9a-f]{7,40}",observed)) and
            args.commit.startswith(observed), "native build hash mismatch")
    require(bpy.app.background and not bpy.data.filepath, "disposable factory startup required")
    if args.artist_fixture:
        bpy.ops.wm.open_mainfile(filepath=str(args.artist_fixture),load_ui=False)
        obj=bpy.data.objects.get(args.artist_object)
        require(obj is not None and obj.type=="MESH" and obj.mode=="OBJECT",
                "artist fixture needs named Object-mode mesh")
        require(obj.name in bpy.context.view_layer.objects and len(obj.modifiers)==1 and
                obj.modifiers[0].type=="MULTIRES", "single Multires fixture in active view layer")
        bpy.context.view_layer.objects.active=obj
        for other in bpy.context.selected_objects:
            other.select_set(False)
        obj.select_set(True)
        mod=obj.modifiers[0]
        require(0 < mod.total_levels < args.level, "artist fixture target must exceed current level")
        require(len(mod.sculpt_layers)>0 and all(l.residual_stage_count==0 for l in mod.sculpt_layers),
                "ordinary layered artist fixture required")
        return subdiv_roundtrip(args,obj,mod,observed)
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete()
    finished(bpy.ops.mesh.primitive_cube_add(), "cube")
    obj=bpy.context.object
    obj.name="FULLTEST01"
    obj.data.vertices[0].co.x-=0.125
    mod=obj.modifiers.new("FULLTEST01_MULTIRES","MULTIRES")
    finished(bpy.ops.object.multires_subdivide(modifier=mod.name), "initial subdivision")
    if not args.probe_missing_undo:
        # Blender intentionally leaves the Undo stack uninitialized in background.
        # Seed history in Object Mode, as in the existing SYM01 native harness.
        print("FULLTEST01_PHASE UNDO_INIT_BEGIN", flush=True)
        bpy.context.preferences.edit.use_global_undo = True
        finished(bpy.ops.ed.undo_push("EXEC_DEFAULT", True,
                                     message="FULLTEST01 diagnostic initial state"), "Undo initialization")
        print("FULLTEST01_PHASE UNDO_INIT_END", flush=True)
    finished(bpy.ops.object.mode_set(mode="SCULPT"), "enter Sculpt")
    for _ in range(2):
        finished(bpy.ops.sculpt.multires_layer_add(), "add layer")
    if args.probe_missing_undo:
        print("FULLTEST01_PHASE MISSING_UNDO_PROBE", flush=True)
        try:
            result = bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT", True, mode="VALUE", value=0.25)
        except RuntimeError as exc:
            require("requires an initialized Undo stack" in str(exc), "unexpected refusal: "+str(exc))
        else:
            require(False, "expected explicit missing Undo refusal, got "+repr(result))
        save(args.receipt, dict(result="PASS", build_hash=observed, missing_undo_refused=True))
        return
    print("FULLTEST01_PHASE MASK_FILL_BEGIN", flush=True)
    finished(bpy.ops.paint.mask_flood_fill("EXEC_DEFAULT", True, mode="VALUE", value=0.25), "mask fill")
    print("FULLTEST01_PHASE MASK_FILL_END", flush=True)
    finished(bpy.ops.object.mode_set(mode="OBJECT"), "flush Sculpt")
    obj=bpy.context.active_object
    mod=obj.modifiers[0]
    require(len(mod.sculpt_layers)==2 and mod.total_levels==1, "initial layer fixture")
    return subdiv_roundtrip(args,obj,mod,observed)

def subdiv_roundtrip(args,obj,mod,observed):
    import bpy
    object_name=obj.name
    before=snapshot(obj)
    rows=[]
    for level in range(mod.total_levels+1,args.level+1):
        start=time.monotonic()
        finished(bpy.ops.object.multires_subdivide(modifier=mod.name), "subdivide")
        seconds=time.monotonic()-start
        require(mod.total_levels==level, "level mismatch")
        mod.levels=level
        mod.sculpt_levels=level
        row=snapshot(obj)
        require(row["layers"]==before["layers"], "layer identity changed")
        require(row["vertices"]>before["vertices"], "surface did not grow")
        rows.append(dict(seconds=seconds,state=row))
    path=args.receipt.parent/"roundtrip.blend"
    finished(bpy.ops.wm.save_as_mainfile(filepath=str(path)), "save")
    finished(bpy.ops.wm.open_mainfile(filepath=str(path),load_ui=False), "reopen")
    reopened=snapshot(bpy.data.objects[object_name])
    require(reopened==rows[-1]["state"], "save/reopen geometry or layer metadata mismatch")
    save(args.receipt,dict(result="PASS", build_hash=observed, before=before,
                           levels=rows,reopened=reopened,
                           requested_flags={k:os.environ[k] for k in FLAGS if k in os.environ}))

def checked_source(source, commit):
    require(re.fullmatch(r"[0-9a-f]{40}",commit), "expected full source SHA")
    def git(*args):
        return subprocess.check_output(["git","-C",str(source),*args],text=True).strip()
    require(git("rev-parse","HEAD")==commit,"wrong checkout")
    require(not git("status","--porcelain","--untracked-files=no"),"tracked modifications")
    inventory=(source/"doc/sculpt_extended/tests/stable01_flag_inventory.py")
    require(inventory.is_file(),"missing flag inventory")
    # Verify literal presence, not native reachability.
    scan_paths=["source/blender/blenkernel/intern/"+n for n in
                ("multires_reshape.cc","multires_reshape_smooth.cc","multires_reshape_util.cc","subdiv_ccg.cc")]
    code="\n".join((source/p).read_text(encoding="utf-8") for p in scan_paths)
    require(all('"'+flag+'"' in code for flag in FLAGS),"profile selector missing from source")

def matrix_gate(rows, repeats):
    ref=rows.get("P00_REFERENCE",[])
    if len(ref)!=repeats or not ref or any(r.get("result")!="PASS" for r in ref):
        return False
    def cross_process_states(row):
        # Layer UIDs must survive each operation and file round-trip, but
        # independently generated fixtures need not allocate the same UIDs.
        return [{**x["state"],"layers":[[l[0],l[2],l[3]]
                                      for l in x["state"]["layers"]]}
                for x in row["receipt"]["levels"]]
    oracle=cross_process_states(ref[0])
    return all(len(rows.get(p,[]))==repeats and all(
        r.get("result")=="PASS" and cross_process_states(r)==oracle
        for r in rows[p]) for p in PROFILES)

def main(args):
    source=args.source.resolve(strict=True)
    exe=args.blender.resolve(strict=True)
    checked_source(source,args.commit)
    sha=digest(exe)
    require(sha==args.sha256.lower(),"binary digest mismatch")
    root=args.out.resolve()
    require(not root.is_relative_to(source),"output must be outside source checkout")
    root.mkdir(parents=True,exist_ok=False)
    report=dict(schema="bse.fulltest01/1",commit=args.commit,binary_sha256=sha,
                production_qualification=False,profiles=PROFILES,matrix={p:[] for p in PROFILES},
                other={},status="INCOMPLETE",scope="ordinary empty-layer subdivision/mask smoke and existing bounded symmetry suite")
    target=root/"FULLTEST01.json"
    save(target,report)
    def run(case, command, env, timeout):
        start=time.monotonic()
        try:
            require(digest(exe)==sha,"binary changed")
            with (case/"process.log").open("xb") as log:
                code=subprocess.run(command,cwd=case,env=env,stdout=log,stderr=subprocess.STDOUT,
                                    timeout=timeout).returncode
            return dict(exit_code=code,seconds=time.monotonic()-start)
        except Exception as exc:
            return dict(exit_code=-1,error=repr(exc),seconds=time.monotonic()-start)

    # A separate unseeded process proves the native refusal without contaminating
    # the initialized matrix fixtures or timing measurements.
    case=root/"missing_undo_probe"
    case.mkdir()
    receipt=case/"receipt.json"
    row=run(case,[str(exe),"--background","--factory-startup","--disable-autoexec",
                  "--python-exit-code","19","--python",str(Path(__file__).resolve()),"--",
                  "--worker","--probe-missing-undo","--commit",args.commit,
                  "--receipt",str(receipt)],environment(case,{k:"0" for k in FLAGS}),args.timeout)
    try:
        row["receipt"]=json.loads(receipt.read_text(encoding="utf-8"))
    except Exception as exc:
        row["receipt_error"]=repr(exc)
    row["result"]="PASS" if (row["exit_code"]==0 and
        row.get("receipt",{}).get("result")=="PASS" and
        row.get("receipt",{}).get("missing_undo_refused") is True) else "FAIL"
    report["other"]["missing_undo_probe"]=row
    save(target,report)
    if row["result"]!="PASS":
        report["status"]="FAIL_MISSING_UNDO_PREFLIGHT"
        save(target,report)
        return 1

    artist=None
    if args.artist_fixture:
        import shutil
        require(bool(args.artist_object),"--artist-object required")
        artist=args.artist_fixture.resolve(strict=True)
        artist_hash=digest(artist)
        artist_copy=root/"artist_input.blend"
        shutil.copy2(artist,artist_copy)
        require(digest(artist_copy)==artist_hash and digest(artist)==artist_hash,"fixture copy mismatch")
        report["artist_fixture_sha256"]=artist_hash
        report["scope"]="ordinary artist fixture subdivision and existing bounded symmetry suite"
    for repeat in range(args.repeats):
        # Rotate profile order to reduce systematic warm-up effects.
        order=list(PROFILES)
        order=order[repeat%len(order):]+order[:repeat%len(order)]
        for profile in order:
            case=root/(profile+"_%02d"%repeat)
            case.mkdir()
            print("FULLTEST01",case.name,flush=True)
            receipt=case/"receipt.json"
            flags={k:"0" for k in FLAGS}
            flags.update(PROFILES[profile])
            worker_options=[]
            if artist:
                worker_options=["--artist-fixture",str(artist_copy),"--artist-object",args.artist_object]
            row=run(case,[str(exe),"--background","--factory-startup","--disable-autoexec",
                          "--python-exit-code","19","--python",str(Path(__file__).resolve()),"--",
                          "--worker","--commit",args.commit,"--level",str(args.level),
                          "--receipt",str(receipt),*worker_options],environment(case,flags),args.timeout)
            row["result"]="FAIL"
            try:
                row["receipt"]=json.loads(receipt.read_text(encoding="utf-8"))
                if row["exit_code"]==0 and row["receipt"]["result"]=="PASS" and row["receipt"]["requested_flags"]==flags:
                    row["result"]="PASS"
            except Exception as exc:
                row["receipt_error"]=repr(exc)
            report["matrix"][profile].append(row)
            save(target,report)
    report["matrix_exact_parity"]=matrix_gate(report["matrix"],args.repeats)
    tests=source/"doc/sculpt_extended/tests"
    if not args.skip_symmetry:
        case=root/"symfinal02"
        case.mkdir()
        options=[sys.executable,str(tests/"run_symfinal02_native.py"),"--blender",str(exe),
                 "--source",str(source),"--commit",args.commit,"--sha256",sha,
                 "--out",str(case/"campaign"),"--timeout",str(args.timeout)]
        if args.skip_gui:
            options.append("--skip-gui")
        row=run(case,options,environment(case,{}),args.campaign_timeout)
        report["other"]["symfinal02"]=row
        try:
            row["gate"]=json.loads((case/"campaign/SYMFINAL02_GATE.json").read_text(encoding="utf-8"))
        except Exception as exc:
            row["gate_error"]=repr(exc)
    if args.low_fixture:
        case=root/"low03"
        case.mkdir()
        fixture=args.low_fixture.resolve(strict=True)
        copied=case/"fixture.blend"
        import shutil
        shutil.copy2(fixture,copied)
        original_hash=digest(fixture)
        row=run(case,[sys.executable,str(tests/"run_sub_corr02_low03_native.py"),
                      "--blender",str(exe),"--blend",str(copied),"--output",str(case/"campaign"),
                      "--timeout",str(args.timeout)],environment(case,{}),args.campaign_timeout)
        row["original_unchanged"]=digest(fixture)==original_hash
        report["other"]["low03"]=row
    report["artist_input_unchanged"]=artist is None or (
        digest(artist)==artist_hash and digest(artist_copy)==artist_hash)
    report["binary_unchanged"]=digest(exe)==sha
    report["uncovered"]=["grid-mask exact persistence, native flag reachability and populated-layer coverage not certified","Separate SEP14 donor",
        "XPERF Extreme and CORE PERF Angelo divergent donors","large artist mesh",
        "animation/draw transport","polypaint","interactive brush performance","VRAM telemetry"]
    if not args.low_fixture:
        report["uncovered"].append("LOW03 corrected refusal (fixture not supplied)")
    # A matrix PASS is not equivalent to qualification of the whole application.
    sym=report["other"].get("symfinal02",{})
    low=report["other"].get("low03")
    report["status"]="SCOPED_DIAGNOSTIC_PASS" if (
        report["matrix_exact_parity"] and report["binary_unchanged"] and report["artist_input_unchanged"] and
        sym.get("exit_code")==0 and sym.get("gate",{}).get("status")=="DIAGNOSTIC_PASS" and
        (low is None or (low.get("exit_code")==0 and low.get("original_unchanged")))) else "FAIL_OR_INCOMPLETE"
    save(target,report)
    return int(report["status"]!="SCOPED_DIAGNOSTIC_PASS")

if __name__=="__main__":
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--worker",action="store_true")
    ap.add_argument("--probe-missing-undo",action="store_true",help=argparse.SUPPRESS)
    ap.add_argument("--blender",type=Path)
    ap.add_argument("--source",type=Path)
    ap.add_argument("--commit",required=True)
    ap.add_argument("--sha256")
    ap.add_argument("--out",type=Path)
    ap.add_argument("--receipt",type=Path)
    ap.add_argument("--level",type=int,choices=range(2,8),default=5)
    ap.add_argument("--repeats",type=int,choices=range(1,11),default=3)
    ap.add_argument("--timeout",type=int,default=600)
    ap.add_argument("--campaign-timeout",type=int,default=28800)
    ap.add_argument("--skip-symmetry",action="store_true")
    ap.add_argument("--skip-gui",action="store_true")
    ap.add_argument("--low-fixture",type=Path)
    ap.add_argument("--artist-fixture",type=Path,help="optional ordinary artist file; only a copy is opened")
    ap.add_argument("--artist-object",help="exact mesh object name in artist fixture")
    raw=sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else sys.argv[1:]
    a=ap.parse_args(raw)
    if a.worker:
        require(a.receipt is not None,"worker receipt required")
        worker(a)
    else:
        require(all((a.blender,a.source,a.sha256,a.out)),"source, blender, digest and output required")
        raise SystemExit(main(a))
