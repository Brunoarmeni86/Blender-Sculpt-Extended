"""Read a relocated STABLE01 campaign without modifying it or requiring Blender."""
import argparse
import json
import math
from pathlib import Path
import tempfile
from run_perf01_layer_pilot import sha, timing_summary, layer_commit_evidence, STABLE_PROFILES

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

def checked_timing_summary(native):
    steps = native.get("steps")
    if not isinstance(steps, list) or not steps:
        return None
    for row in steps:
        if not isinstance(row, dict):
            return None
        if not all(type(row.get(k)) in (int, float) and
                   math.isfinite(row[k]) and row[k] >= 0 for k in METRICS):
            return None
        if not math.isclose(row["total_ms"], sum(row[k] for k in METRICS[:3]),
                            rel_tol=1e-12, abs_tol=1e-9):
            return None
    return timing_summary(steps)

def operational_flags(path):
    if not path.is_file():
        return None
    flags = load(path)
    if not flags:
        return None
    return {k:v for k,v in flags.items() if k.upper().startswith("BLENDER_")}

def raw_profile_flags(run, profile, reconstruction):
    if profile not in STABLE_PROFILES:
        return False
    expected = dict(STABLE_PROFILES[profile])
    phases = ["CHECK", "TIMING"] + (["REOPEN"] if reconstruction else [])
    for phase in phases:
        flags = dict(expected)
        if phase == "CHECK":
            flags["BLENDER_LAYER_RESP_TRACE"] = "1"
        if reconstruction and phase in ("CHECK", "REOPEN"):
            flags["BLENDER_MULTIRES_SURFACE_AUDIT03"] = "1"
        if operational_flags(run/("GLOBAL_"+phase)/"flags.json") != flags:
            return False
    return True

def fixture_evidence(root, run, identity):
    path = run/"factory_layer.blend"
    digest = identity.get("fixture_sha256")
    if not path.is_file() or not digest or sha(path) != digest:
        return "MISSING_OR_MISMATCHED"
    if identity.get("stable_fixture_policy") != "neutral-shared-v1":
        return "INDEPENDENT_PREPARATION"
    level = identity.get("level")
    if type(level) is not int or level not in (4,5,6,7):
        return "INVALID_ORIGIN"
    origins = list((root/("stable_legacy_L"+str(level))).glob("PERF01_LAYER_*"))
    if len(origins) != 1 or not origins[0].is_dir():
        return "INVALID_ORIGIN"
    origin = origins[0]
    oi = load(origin/"identity.json")
    phase = oi.get("fixture_prepare_phase")
    if (oi.get("stable_profile") != "legacy" or
            oi.get("stable_fixture_policy") != "neutral-shared-v1" or
            oi.get("fixture_origin") != "PREPARED_NEUTRAL" or
            phase not in ("GLOBAL_PREPARE", "GLOBAL_PREPARE_RETRY1", "GLOBAL_PREPARE_RETRY2") or
            oi.get("fixture_sha256") != digest or
            not (origin/"factory_layer.blend").is_file() or
            sha(origin/"factory_layer.blend") != digest or
            operational_flags(origin/phase/"flags.json") != {} or
            load(origin/"results.json").get(phase,{}).get("result") != "COMPLETE_REVIEW_REQUIRED"):
        return "INVALID_ORIGIN"
    from run_perf01_layer_pilot import STABLE_FIXTURE_KEYS
    if not equal(identity,oi,STABLE_FIXTURE_KEYS):
        return "INVALID_ORIGIN"
    expected = "PREPARED_NEUTRAL" if run == origin else "VERIFIED_COPY"
    if identity.get("fixture_origin") != expected:
        return "INVALID_ORIGIN"
    return "VERIFIED_SHARED"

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
    raw_results = load(run/"results.json")
    raw_timing = raw_results.get("GLOBAL_TIMING", {})
    recomputed = checked_timing_summary(native)
    try:
        log = (run/"GLOBAL_CHECK"/"stdout.log").read_text(encoding="utf-8",errors="replace")
        route = layer_commit_evidence(log, "GLOBAL", 3)
    except (OSError, ValueError, KeyError, TypeError):
        route = dict(result="INCOMPLETE")
    raw_route_ok = (route.get("result") == "OBSERVED_REVIEW_REQUIRED" and
                    route == raw_results.get("GLOBAL_CHECK", {}).get("route_evidence") and
                    route == cell.get("route_evidence"))
    raw_flags_ok = raw_profile_flags(run, identity.get("stable_profile"), identity.get("level") == 4)
    fixture_state = fixture_evidence(root, run, identity)
    valid = (bool(campaign.get("source_head")) and bool(campaign.get("binary_sha256"))
             and identity.get("source_head") == campaign["source_head"]
             and identity.get("binary_sha256") == campaign["binary_sha256"]
             and identity.get("stable_profile") == cell.get("stable_profile")
             and cell.get("identity_matches") is True
             and cell.get("profile_identity_matches") is True
             and cell.get("profile_flags_match") is True)
    valid_timing = (timing_ok(timing, native) and timing == raw_timing and
                    native.get("requested_steps") == timing.get("requested_steps") and
                    native.get("timing_path") == identity.get("timing_path") and
                    recomputed is not None and recomputed == timing.get("timing"))
    return dict(identity=identity, valid_identity=valid and raw_flags_ok and raw_route_ok,
                timing=timing, valid_timing=valid_timing,
                raw_flags_ok=raw_flags_ok, raw_route_ok=raw_route_ok,
                fixture_state=fixture_state,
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
    matched_observation = (a["valid_identity"] and b["valid_identity"] and
                a["valid_timing"] and b["valid_timing"] and same_workload and same_initial
                and bool(boundaries) and all(all(r[k] for k in ("before_equal","edited_equal","after_equal")) for r in boundaries))
    shared = (a["fixture_state"] == b["fixture_state"] == "VERIFIED_SHARED" and
              equal(a["identity"], b["identity"], ("fixture_sha256",)))
    eligible = matched_observation and shared
    ratios = {}
    if matched_observation:
        for metric in METRICS:
            for stat in ("median","p95"):
                x = (a["timing"].get("timing") or {}).get(metric) or {}
                y = (b["timing"].get("timing") or {}).get(metric) or {}
                v,w = x.get(stat),y.get(stat)
                if (type(v) in (float,int) and type(w) in (float,int)
                        and math.isfinite(v) and math.isfinite(w) and v>0 and w>0):
                    ratios[metric+"_"+stat] = v/w
    return dict(state=("MATCHED_TIMING_OBSERVATION" if eligible else
                       "INDEPENDENT_FIXTURE_OBSERVATION" if matched_observation and
                       a["fixture_state"] == b["fixture_state"] == "INDEPENDENT_PREPARATION"
                       else "NOT_COMPARABLE"),
                same_workload=same_workload, same_initial=same_initial,
                shared_fixture_verified=shared, fixture_states=[a["fixture_state"],b["fixture_state"]],
                raw_flags_verified=[a["raw_flags_ok"],b["raw_flags_ok"]],
                raw_route_verified=[a["raw_route_ok"],b["raw_route_ok"]],
                both_identity_valid=a["valid_identity"] and b["valid_identity"],
                both_timing_valid=a["valid_timing"] and b["valid_timing"],
                boundaries=boundaries, speedup=ratios if eligible else {},
                observational_speedup=ratios if matched_observation and not eligible else {},
                cell_status=[a["status"], b["status"]],
                note="CHECK verifies persistent visibility hashes; TIMING only compares hidden counts. No payload, full visibility or release certification.")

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
    good = dict(steps=[dict(index=i, effective=True, stroke_ms=1.0, commit_ms=2.0,
                            update_ms=3.0, total_ms=6.0) for i in range(2)])
    assert checked_timing_summary(good)["commit_ms"]["median"] == 2.0
    good["steps"][1]["total_ms"] = 5.0
    assert checked_timing_summary(good) is None
    good["steps"][1]["total_ms"] = float("nan")
    assert checked_timing_summary(good) is None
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
