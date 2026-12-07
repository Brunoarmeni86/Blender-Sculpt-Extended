"""Read a relocated STABLE01 campaign without modifying it or requiring Blender."""
import argparse
import json
import math
from pathlib import Path
import tempfile

PROFILES = ("legacy", "default", "optimized")
CHANNELS = ("positions_hash", "colors_hash", "base_color_hash", "mask_hash",
            "face_sets_hash", "hidden_samples", "sample_count", "level", "master_level")
METRICS = ("stroke_ms", "commit_ms", "update_ms", "total_ms")

def load(p):
    try:
        value = json.loads(p.read_text(encoding="utf-8-sig"))
        return value if isinstance(value, dict) else {}
    except (OSError, ValueError):
        return {}

def equal(a, b, keys):
    return all(k in a and k in b and a[k] == b[k] for k in keys)

def timing_ok(t, native):
    steps = native.get("steps", [])
    n = t.get("requested_steps")
    return (type(n) is int and n >= 2 and t.get("completed_steps") == n
            and t.get("timing_complete") is True
            and t.get("per_stroke_effect_verified") is True
            and native.get("per_stroke_effect_verified") is True
            and native.get("result") == "COMPLETE_REVIEW_REQUIRED"
            and t.get("result") == "COMPLETE_REVIEW_REQUIRED"
            and isinstance(steps, list) and len(steps) == n
            and all(isinstance(s, dict) and s.get("index") == i and
                    s.get("effective") is True for i, s in enumerate(steps)))

def profile_run(root, cell, campaign):
    name = cell.get("cell", "")
    if not name or Path(name).name != name or name in (".", ".."):
        return {}
    # Do not follow the original absolute Windows output path after extraction.
    runs = list((root / name).glob("PERF01_LAYER_*"))
    if len(runs) != 1 or not runs[0].is_dir():
        return {}
    run = runs[0]
    identity = load(run / "identity.json")
    timing = cell.get("timing_evidence", {})
    native = load(run / "GLOBAL_TIMING" / "native.json")
    valid = (bool(campaign.get("source_head")) and bool(campaign.get("binary_sha256"))
             and identity.get("source_head") == campaign["source_head"]
             and identity.get("binary_sha256") == campaign["binary_sha256"]
             and identity.get("stable_profile") == cell.get("stable_profile")
             and cell.get("identity_matches") is True
             and cell.get("profile_identity_matches") is True
             and cell.get("profile_flags_match") is True)
    return dict(identity=identity, valid_identity=valid, timing=timing,
                valid_timing=timing_ok(timing, native),
                check=load(run / "GLOBAL_CHECK" / "native.json"),
                timing_native=native, path=run, status=cell.get("status"))

def phase_hashes(run, phase, label):
    return load(run["path"] / ("GLOBAL_" + phase) / (label + ".json"))

def pair(a, b):
    if not a or not b:
        return dict(state="MISSING_PROFILE")
    common = ("level", "grid", "layers", "brush", "size", "repeats",
              "native_script_sha256", "runner_sha256", "timing_path")
    same_workload = equal(a["identity"], b["identity"], common)
    same_initial = equal(a["timing_native"].get("initial", {}),
                         b["timing_native"].get("initial", {}), CHANNELS + ("layer_hash",))
    n = a["timing"].get("requested_steps")
    boundaries = []
    if type(n) is int and 2 <= n <= 32 and n == b["timing"].get("requested_steps"):
        for i in range(n):
            prev = "initial" if i == 0 else "after_" + str(i-1)
            edited, after = "edited_" + str(i), "after_" + str(i)
            boundaries.append(dict(index=i,
                before_equal=equal(phase_hashes(a,"TIMING",prev),phase_hashes(b,"TIMING",prev),CHANNELS),
                edited_equal=equal(phase_hashes(a,"TIMING",edited),phase_hashes(b,"TIMING",edited),CHANNELS),
                after_equal=equal(phase_hashes(a,"TIMING",after),phase_hashes(b,"TIMING",after),CHANNELS)))
    eligible = (a["valid_identity"] and b["valid_identity"] and
                a["valid_timing"] and b["valid_timing"] and same_workload and same_initial
                and bool(boundaries) and all(all(r[k] for k in ("before_equal","edited_equal","after_equal")) for r in boundaries))
    ratios = {}
    if eligible:
        for metric in METRICS:
            for stat in ("median","p95"):
                x = (a["timing"].get("timing") or {}).get(metric) or {}
                y = (b["timing"].get("timing") or {}).get(metric) or {}
                v,w = x.get(stat),y.get(stat)
                if (type(v) in (float,int) and type(w) in (float,int)
                        and math.isfinite(v) and math.isfinite(w) and v>0 and w>0):
                    ratios[metric+"_"+stat] = v/w
    return dict(state="MATCHED_TIMING_OBSERVATION" if eligible else "NOT_COMPARABLE",
                same_workload=same_workload, same_initial=same_initial,
                both_identity_valid=a["valid_identity"] and b["valid_identity"],
                both_timing_valid=a["valid_timing"] and b["valid_timing"],
                boundaries=boundaries, speedup=ratios,
                cell_status=[a["status"], b["status"]],
                note="Matched visible/channel hashes are not payload or release certification")

def review(path):
    campaign = load(path)
    if campaign.get("suite") not in ("stable01","stable01-all"):
        raise ValueError("Expected STABLE01 campaign.json")
    rows = campaign.get("cells",[])
    cells = {}
    for c in rows:
        name = c["cell"]
        if name in cells:
            raise ValueError("Duplicate cell: "+name)
        cells[name] = c
    levels = {}
    for level in (4,5,6,7):
        profiles = {p: profile_run(path.parent,cells.get("stable_"+p+"_L"+str(level),{}),campaign)
                    for p in PROFILES}
        levels[str(level)] = dict(default_vs_legacy=pair(profiles["legacy"],profiles["default"]),
                                 optimized_vs_default=pair(profiles["default"],profiles["optimized"]))
    f22 = []
    for name,c in cells.items():
        if not name.startswith(("ordinary_","protected_")):
            continue
        f22.append(dict(cell=name,status=c.get("status"),
                        identity_matches=c.get("identity_matches"),
                        canonical_result=c.get("canonical_result"),
                        hard_invariants=c.get("hard_invariants"),
                        numeric_acceptance=c.get("numeric_acceptance"),
                        residuals=c.get("residuals"),persistence=c.get("persistence"),
                        refresh=c.get("refresh_control"),observations=c.get("f22_observation"),
                        protection=c.get("global_protection"),c02=c.get("c02")))
    expected = 26 if campaign["suite"]=="stable01-all" else 12
    return dict(source_head=campaign.get("source_head"),binary_sha256=campaign.get("binary_sha256"),
                expected_cells=expected,observed_cells=len(cells),aborted=campaign.get("aborted"),
                profile_comparisons=levels,f22=f22,
                status="REVIEW_REQUIRED",production_authority=False,
                note="No automatic promotion. Ratios are CPU operator timings, not FPS.")

def self_test():
    assert not timing_ok({}, {})
    t=dict(requested_steps=2,completed_steps=2,timing_complete=True,
           per_stroke_effect_verified=True,result="COMPLETE_REVIEW_REQUIRED")
    n=dict(steps=[dict(index=i,effective=True) for i in range(2)],
           per_stroke_effect_verified=True,result="COMPLETE_REVIEW_REQUIRED")
    assert timing_ok(t,n)
    n["steps"][1]["effective"]=False
    assert not timing_ok(t,n)
    assert pair({}, {})["state"]=="MISSING_PROFILE"
    with tempfile.TemporaryDirectory() as temp:
        path=Path(temp)/"campaign.json"
        path.write_text(json.dumps(dict(suite="stable01-all",cells=[])),encoding="utf-8")
        r=review(path)
        assert r["expected_cells"]==26 and r["observed_cells"]==0 and not r["production_authority"]
        assert r["profile_comparisons"]["4"]["optimized_vs_default"]["state"]=="MISSING_PROFILE"
    print("STABLE01 REVIEW SELFTEST PASS")

if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--self-test",action="store_true")
    p.add_argument("--campaign",type=Path)
    p.add_argument("--out",type=Path)
    args=p.parse_args()
    if args.self_test: self_test()
    if args.campaign:
        report=review(args.campaign.resolve())
        data=json.dumps(report,indent=2,allow_nan=False)+"\n"
        if args.out:
            with args.out.open("x",encoding="utf-8") as f: f.write(data)
        else: print(data)
    if not args.self_test and not args.campaign: p.error("Specify --campaign or --self-test")
