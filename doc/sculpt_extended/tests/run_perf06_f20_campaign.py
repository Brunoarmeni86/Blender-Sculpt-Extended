"""Pinned same-binary F20 native evidence campaign. No production authorization."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[3]
PILOT = Path(__file__).with_name("run_perf01_layer_pilot.py")
FLOOR = "1e9e0ff75a5a1e613ddf5c089202a3cbbcdee02a"
CHECK = ("--candidate-ab", "--keep-ccg", "--reconstruction",
         "--layer-grid-audit", "--lifecycle", "--canonical-replay",
         "--canonical-oracle-perf06")
TAGS = ("PERF06_F18_TANGENT", "PERF06_F18_HISTORY", "PERF06_F18_NORMAL_BAND",
        "PERF06_F19_RAW_TILE", "PERF06_F19_STITCHED_INTERIOR",
        "PERF06_F20_HYBRID", "PERF06_F20_NORMAL_PRODUCER",
        "PERF06_F21_HOT_NORMALS", "PERF06_KEEP_IMPLICIT_ZERO",
        "PERF06_F22_FORWARD", "PERF06_F22_FORWARD_SAMPLE",
        "PERF06_F22_GLOBAL_PROTECTION", "PERF06_F22_GLOBAL_PROTECTION_SAMPLE",
        "PERF06_F22_SHADOW_NORMALS", "PERF06_F22_SHADOW_GRID",
        "STABLE01_S02_PREPUBLICATION", "STABLE01_S02_CORRECTED", "STABLE01_S02_CORRECTIONS", "STABLE01_S03_REPAIR",
        "STABLE01_S02_ANCHORED", "STABLE01_S02_ANCHORED_COUNTS", "STABLE01_S02_ITERATION", "STABLE01_S02_SELECTIVE", "STABLE01_S02_SEAM_SCOPE", "STABLE01_S02_SEAM_TRIAL", "STABLE01_S02_SEAM_SOLVER", "STABLE01_S02_SEAM_CONSTRAINT", "STABLE01_S02_COMBINED", "STABLE01_S02_COMBINED_METRICS", "STABLE01_S02_REGIONAL_BASELINE", "STABLE01_S02_REGIONAL_WORK", "STABLE01_S02_WRITER_CLOSURE", "STABLE01_S02_REGIONAL_PERTURBATION", "STABLE01_S02_SHARED_FRAMES", "STABLE01_S02_GROUP_TRIAL", "STABLE01_S02_ANALYTIC_RESPONSE", "STABLE01_S02_GROUP_UNION", "STABLE01_S02_GROUP_UNION_METRICS", "STABLE01_UNIFY03_RECEIPT", "STABLE01_S02_ADAPTIVE_MODEL", "STABLE01_S02_SOLVER_WORK", "STABLE01_S02_REGIONAL_TRIAL", "STABLE01_S02_ANALYTIC_FIRST", "STABLE01_S02_COMPONENT_CENSUS", "STABLE01_RC2A_COUPLED", "STABLE01_RC2B_ACCEPTANCE_SHADOW", "STABLE01_RC2C_RAW_COVERAGE", "STABLE01_RC2C_SCOPE", "STABLE01_RC2C_SPARSE")

def matrix(suite):
    rows = []
    if suite in ("all", "check"):
        for protected in (False, True):
            for mode in ("strict", "adaptive"):
                name = ("protected" if protected else "ordinary") + "_" + mode
                options = CHECK + ("--level", "4", "--grid", "17", "--layers", "3",
                                    "--xperf-normal-mode", mode, "--xperf-producer-census")
                if protected:
                    options += ("--protected-fixture-perf06",)
                rows.append((name, options))
    if suite in ("all", "scale"):
        for level in (5, 6, 7):
            rows.append(("scale_L" + str(level),
                         ("--candidate-ab", "--keep-ccg", "--scale-study",
                          "--level", str(level), "--grid", "17", "--layers", "1")))
    if suite == "f21":
        for protected in (False, True):
            for c02 in (False, True):
                for rebuild in (False, True):
                    name = ("protected" if protected else "ordinary") + "_adaptive_c02" + str(int(c02)) + ("_rebuild" if rebuild else "_keep")
                    opts = tuple(x for x in CHECK if x != "--keep-ccg") + (
                        "--level","4","--grid","17","--layers","3",
                        "--xperf-normal-mode","adaptive","--xperf-producer-census",
                        "--xperf-rebuild-ccg" if rebuild else "--keep-ccg")
                    if c02:
                        opts += ("--keep-implicit-zero",)
                    if protected:
                        opts += ("--protected-fixture-perf06",)
                    rows.append((name,opts))
        for level in (5,6,7):
            rows.append(("verified_scale_L"+str(level),("--candidate-ab","--keep-ccg",
                         "--scale-study","--level",str(level),"--grid","17","--layers","1",
                         "--verify-timing-effects")))
    if suite == "f22":
        for protected in (False, True):
            for pair, refresh in (("11", ("--keep-ccg",)), ("00", ("--xperf-rebuild-ccg",)),
                                  ("10", ("--xperf-refresh-pair", "10")),
                                  ("01", ("--xperf-refresh-pair", "01"))):
                name = ("protected" if protected else "ordinary") + "_f22_c02on_" + pair
                opts = tuple(x for x in CHECK if x != "--keep-ccg") + (
                    "--level", "4", "--grid", "17", "--layers", "3", "--keep-implicit-zero",
                    "--xperf-normal-mode", "adaptive", "--xperf-producer-census",
                    "--xperf-shadow-normals") + refresh
                if protected:
                    opts += ("--protected-fixture-perf06",)
                rows.append((name, opts))
        for level in (5, 6, 7):
            for path in ("fixed", "offset"):
                rows.append(("verified_scale_L" + str(level) + "_" + path,
                             ("--candidate-ab", "--keep-ccg", "--scale-study", "--level", str(level),
                              "--grid", "17", "--layers", "1", "--verify-timing-effects",
                              "--timing-path", path)))
    if suite == "stable01-repair":
        control = next(opts for name, opts in matrix("f22") if name == "protected_f22_c02on_11")
        rows += [("protected_s03_control", control),
                 ("protected_s03_repair", control + ("--stable-protected-repair",))]
    if suite == "stable01-rc0-probe":
        f22 = matrix("f22")
        rows += [(name,opts) for name,opts in f22 if name in
                 ("ordinary_f22_c02on_11", "protected_f22_c02on_11")]
        rows += [("protected_s03_repair", next(opts for name,opts in f22
                  if name == "protected_f22_c02on_11") + ("--stable-protected-repair",))]
    if suite == "stable01-rc1-recovery":
        for name, opts in matrix("f22"):
            if name in ("ordinary_f22_c02on_11", "protected_f22_c02on_11"):
                for regional in (False, True):
                    for frame in (False, True):
                        suffix = "_regional" if regional else "_full"
                        suffix += "_frame" if frame else "_direct"
                        extra = ("--retained-assets-perf06",) if regional else ()
                        if frame:
                            extra += ("--shared-frame-cache-perf06",)
                        rows.append((name+suffix,opts+extra+("--shared-receipt-probe", "--rc1-shared-fixture")))
    if suite == "stable01-xperf-audit":
        for name, opts in matrix("f22"):
            if name in ("ordinary_f22_c02on_11", "protected_f22_c02on_11"):
                common = opts + ("--shared-receipt-probe", "--rc1-shared-fixture", "--rc1-isolated-controls")
                for mode in ("control","pbvh","word","journal","topology","combined"):
                    suffix = "full_direct" if mode == "control" else "xp_"+mode
                    rows.append((name+"_"+suffix, common+("--xperf-recovery-probe",mode)))
    if suite == "stable01-rc2-shadow":
        for name, opts in matrix("f22"):
            if name not in ("ordinary_f22_c02on_11", "protected_f22_c02on_11"):
                continue
            common = opts + ("--shared-receipt-probe", "--rc1-shared-fixture", "--rc1-isolated-controls")
            regional = common + ("--retained-assets-perf06", "--rc1-prefilter", "--rc1-analytic-first")
            rows += [(name+"_full_direct",common),
                     (name+"_analytic_direct",regional),
                     (name+"_certificate_direct",regional+("--rc2-certificate-shadow",)),
                     (name+"_coupled_direct",regional+("--rc2-certificate-shadow","--rc2-coupled")),
                     (name+"_sparse_direct",regional+("--rc2-certificate-shadow","--rc2-coupled","--rc2-sparse"))]
            if name.startswith("protected_"):
                rows.append((name+"_s03_repair",common+("--stable-protected-repair",)))
    if suite == "stable01-rc1b-audit":
        # One neutral source per fixture family for ALL paired controls.
        for name, opts in matrix("f22"):
            if name not in ("ordinary_f22_c02on_11", "protected_f22_c02on_11"):
                continue
            common = opts + ("--shared-receipt-probe", "--rc1-shared-fixture", "--rc1-isolated-controls")
            for mode in ("full", "regional", "prefilter", "analytic"):
                for frame in (False, True):
                    extra = ("--shared-frame-cache-perf06",) if frame else ()
                    if mode != "full":
                        extra += ("--retained-assets-perf06",)
                    if mode in ("prefilter","analytic"):
                        extra += ("--rc1-prefilter",)
                    if mode == "analytic":
                        extra += ("--rc1-analytic-first",)
                    rows.append((name+"_"+mode+("_frame" if frame else "_direct"),common+extra))
            if name.startswith("protected_"):
                rows.append((name+"_s03_repair",common+("--stable-protected-repair",)))
            # Separate diagnostic census; no performance comparison against this cell.
            rows.append((name+"_component_census", common+("--retained-assets-perf06","--rc1-component-census")))
    if suite in ("stable01-subdiv-operational", "stable01-normals-operational"):
        feature = "subdiv" if suite == "stable01-subdiv-operational" else "normals"
        option = "--" + feature + "-operational-only"
        for level in (4, 5, 6, 7):
            rows.append((feature + "_operational_L" + str(level),
                         (option, "--level", str(level), "--grid", "17", "--layers", "1")))
        rows.append((feature + "_operational_cube_mask",
                     (option, "--level", "4", "--grid", "17", "--layers", "1", "--subdiv-fixture", "cube-mask")))
    if suite in ("stable01-word-operational", "stable01-pbvh-operational", "stable01-scratch-operational", "stable01-compose-operational", "stable01-assign-operational", "stable01-tangent-operational", "stable01-sparse-operational", "stable01-page-operational", "stable01-domain-operational"):
        feature = suite.split("-")[1]
        for level in ((4,) if feature == "sparse" else (4, 5, 6, 7)):
            for profile in (feature + "_off", feature + "_default"):
                opts = ("--stable-profile", profile, "--level", str(level), "--grid", "17",
                        "--layers", "3" if level == 4 else "1",
                        "--verify-timing-effects", "--timing-path", "offset")
                if level == 4:
                    opts += ("--reconstruction",)
                rows.append(("stable_" + profile + "_L" + str(level), opts))
    if suite in ("stable01", "stable01-all"):
        for level in (4, 5, 6, 7):
            for profile in ("legacy", "default", "optimized"):
                opts = ("--stable-profile", profile, "--level", str(level), "--grid", "17",
                        "--layers", "3" if level == 4 else "1",
                        "--verify-timing-effects", "--timing-path", "offset")
                if level == 4:
                    opts += ("--reconstruction",)
                rows.append(("stable_" + profile + "_L" + str(level), opts))
        if suite == "stable01-all":
            rows += matrix("f22")
    return rows

def refresh_sequence(events, protected, expected=None):
    # Only the single observed pre-fixture setup event may be excluded.
    normalized = events[1:] if protected and events[:1] == ["NO_PENDING"] else events[:]
    # Native sculpt_ops.cc emits SYNC_ONLY when KEEP_CCG is admitted but
    # DEFER_SYNC is disabled. Observe it in mixed controls; fixed 00/11
    # still require their exact expected sequence.
    valid = len(normalized) == 3 and all(x in ("GEOMETRY", "DEFERRED", "SYNC_ONLY") for x in normalized)
    return dict(raw=events, commits=normalized, expected=expected,
                observed=valid and (expected is None or normalized == [expected] * 3),
                mixed_request=expected is None)

def parse_evidence(log):
    result = {tag: [] for tag in TAGS}
    for line in log.splitlines():
        m = re.search(r"\[((?:PERF06|STABLE01)_[A-Z0-9_]+)\]\s+(.*)", line)
        if not m or m[1] not in result:
            continue
        row = dict(re.findall(r"(\w+)=([^\s]+)", m[2]))
        result[m[1]].append(row)
    return result

def xperf_recovery_evidence(log, mode):
    tags = ("S300_P1_BOUNDS","S300_P1_BOUNDS_VERIFY","XPERF_WORD_CLEAR",
            "XPERF_JOURNAL_REPLAY","VSE01_TOPOLOGY")
    rows = {tag:[] for tag in tags}
    for line in log.splitlines():
        m = re.search(r"\[([A-Z0-9_]+)\]\s+(.*)",line)
        if m and m[1] in rows:
            rows[m[1]].append(dict(re.findall(r"(\w+)=([^\s]+)",m[2])))
    wanted = {"S300_P1_BOUNDS": mode in ("pbvh","combined"),
              "S300_P1_BOUNDS_VERIFY": mode in ("pbvh","combined"),
              "XPERF_WORD_CLEAR": mode in ("word","combined"),
              "XPERF_JOURNAL_REPLAY": mode in ("journal","combined"),
              "VSE01_TOPOLOGY": mode in ("topology","combined")}
    exercised = {}
    valid = True
    try:
        valid = all(x.get("authority") == "0" for rr in rows.values() for x in rr)
        valid = valid and all(wanted[k] or not rr for k,rr in rows.items())
        valid = valid and all(x.get("route") in ("VERIFY","FALLBACK_LAYOUT","FALLBACK_BUDGET")
                              for x in rows["S300_P1_BOUNDS"])
        valid = valid and all(x.get("result") == "EXACT" and int(x["nodes"]) > 0 and
                              int(x["mismatch_nodes"]) == 0 for x in rows["S300_P1_BOUNDS_VERIFY"])
        valid = valid and all(x.get("route") in ("WORD","LEGACY") and int(x["grids"]) >= 0 and
                              int(x["slots"]) >= int(x["grids"]) for x in rows["XPERF_WORD_CLEAR"])
        valid = valid and all(x.get("result") in ("MATCH","REFUSED","SKIP_LAYOUT","SKIP_BUDGET","SKIP_WORK_BUDGET")
                              and (x.get("result") != "MATCH" or int(x["mismatch_words"]) == 0)
                              for x in rows["XPERF_JOURNAL_REPLAY"])
        valid = valid and all(x.get("result") in ("OBSERVED","REFUSED_LAYOUT","REFUSED_BUDGET","REFUSED_ALLOCATION")
                              and (x.get("result") != "OBSERVED" or
                                   (int(x["grids"]) > 0 and int(x["slots"]) == int(x["grids"])*int(x["side"])**2))
                              for x in rows["VSE01_TOPOLOGY"])
        exercised = {
            "S300_P1_BOUNDS":any(x.get("route")=="VERIFY" for x in rows["S300_P1_BOUNDS"]),
            "S300_P1_BOUNDS_VERIFY":bool(rows["S300_P1_BOUNDS_VERIFY"]),
            "XPERF_WORD_CLEAR":any(x.get("route")=="WORD" and int(x["grids"])>0 for x in rows["XPERF_WORD_CLEAR"]),
            "XPERF_JOURNAL_REPLAY":any(x.get("result")=="MATCH" and int(x["pages"])>0 for x in rows["XPERF_JOURNAL_REPLAY"]),
            "VSE01_TOPOLOGY":any(x.get("result")=="OBSERVED" for x in rows["VSE01_TOPOLOGY"])}
    except (KeyError,ValueError,TypeError):
        valid = False
    return dict(complete=bool(valid), requested_exercised=all(not v or exercised.get(k,False) for k,v in wanted.items()),
                mode=mode, rows=rows, exercised=exercised, production_authority=False,timing_authority=False)


def rc1_ordered_trial_evidence(log):
    """Verify group-local prefilter witness ordering and full trial accounting.
    Failure to reconstruct is incomplete evidence, never a successful skip."""
    witness = False
    disabled = False
    pending = False
    full_rows = 0
    union_rows = 0
    commits = 0
    group_rows = 0
    errors = []
    interesting = {"STABLE01_S02_REGIONAL_TRIAL", "STABLE01_S02_SEAM_TRIAL",
                   "STABLE01_S02_GROUP_TRIAL", "STABLE01_S02_GROUP_UNION_METRICS",
                   "STABLE01_S02_SOLVER_WORK"}
    for line in log.splitlines():
        m = re.search(r"\[(STABLE01_[A-Z0-9_]+)\]\s+(.*)", line)
        if not m or m[1] not in interesting:
            continue
        row = dict(re.findall(r"(\w+)=([^\s]+)",m[2]))
        tag = m[1]
        if tag == "STABLE01_S02_REGIONAL_TRIAL":
            pending = True
            result = row.get("result")
            if result == "REJECT_ONLY" and (not witness or disabled):
                errors.append("regional rejection without group-local full match")
            elif result == "FULL_MATCH":
                if disabled:
                    errors.append("regional match after fallback/mismatch")
                witness = True
            elif result in ("FALLBACK","FULL_MISMATCH"):
                witness = False
                disabled = True
        elif tag == "STABLE01_S02_SEAM_TRIAL":
            full_rows += 1
        elif tag == "STABLE01_S02_GROUP_TRIAL":
            witness = disabled = pending = False
            group_rows += 1
        elif tag == "STABLE01_S02_GROUP_UNION_METRICS":
            union_rows += 1
        elif tag == "STABLE01_S02_SOLVER_WORK":
            try:
                if int(row["full_trials"]) != full_rows + union_rows:
                    errors.append("full trial count not explained by completed trial/union rows")
                if not 1 <= group_rows <= 3 or pending:
                    errors.append("group scope incomplete")
            except (KeyError,ValueError,TypeError):
                errors.append("invalid work row")
            full_rows = union_rows = group_rows = 0
            witness = disabled = pending = False
            commits += 1
    if pending or full_rows or union_rows or group_rows or commits != 3:
        errors.append("incomplete solver work boundaries")
    return dict(complete=not errors, commits=commits, errors=errors,
                production_authority=False)


def rc0_probe_evidence(evidence, repair, repair_requested):
    previews = evidence.get("STABLE01_S02_PREPUBLICATION", [])
    choices = evidence.get("STABLE01_S02_CORRECTIONS", [])
    anchored = evidence.get("STABLE01_S02_ANCHORED_COUNTS", [])
    corrected = evidence.get("STABLE01_S02_CORRECTED", [])
    anchored_preview = evidence.get("STABLE01_S02_ANCHORED", [])
    iterations = evidence.get("STABLE01_S02_ITERATION", [])
    def measured(row):
        try:
            return (row.get("result") in ("EXACT", "MISMATCH") and
                    row.get("authority") == "0" and row.get("master_stores") == "0" and
                    int(row["samples"]) > 0 and int(row["invalid_masks"]) == 0 and
                    int(row["nonfinite"]) == 0 and
                    int(row["target_changed"]) == int(row["interior"]) + int(row["boundary"]))
        except (KeyError, ValueError, TypeError):
            return False
    try:
        complete = (len(previews) == len(choices) == len(anchored) == 3 and
                    all(measured(r) for r in previews) and
                    all(r.get("authority") == "0" and 0 <= int(r["selected"]) <= 128 and
                        int(r["selected"]) == sum(int(r[k]) for k in
                            ("reverse","double","double_reverse","neighbor")) for r in choices) and
                    all(r.get("authority") == "0" and
                        0 <= int(r["candidates"]) <= int(r["attempted"]) <= 128 and
                        int(r["attempted"]) <= int(r["eligible"]) for r in anchored) and
                    len(corrected) == sum(int(r["selected"]) > 0 for r in choices) and
                    len(anchored_preview) == sum(int(r["candidates"]) > 0 for r in anchored) and
                    all(measured(r) for r in corrected + anchored_preview) and
                    3 <= len(iterations) <= 36 and
                    all(r.get("authority") == "0" and r.get("result") in
                        ("STALLED","SKIP_SCOPE","ACCEPTED_PRIVATE","ROLLED_BACK") for r in iterations))
        if repair_requested:
            complete = complete and all(
                len(repair.get(route, [])) == 3 and all(
                    r.get("authority") == "0" and r.get("master_stores") == "0" and
                    r.get("result") in ("ACCEPTED_SCRATCH","REFUSED_LEGACY") and
                    (r["result"] != "ACCEPTED_SCRATCH" or
                     (int(r["selected"]) > 0 and int(r["protected"]) > 0 and
                      int(r["repaired_changed"]) == int(r["other_changed"]) == 0))
                    for r in repair[route]) for route in ("GLOBAL","REJECT"))
    except (KeyError, TypeError, ValueError):
        complete = False
    return dict(complete=bool(complete), preview_count=len(previews),
                corrected_count=len(corrected), anchored_count=len(anchored_preview),
                iteration_rows=len(iterations), repair_requested=repair_requested,
                production_authority=False)

def rc1_recovery_evidence(evidence, regional_requested, frame_requested, protected, analytic_requested=False,
                          prefilter_requested=None, census_requested=None, coupled_requested=False):
    max_writers = 4 if coupled_requested else 2
    prefilter_requested = regional_requested if prefilter_requested is None else prefilter_requested
    census_requested = regional_requested if census_requested is None else census_requested
    """Distinguish observation completeness from actual feature exercise."""
    rows = lambda tag: evidence.get(tag, [])
    work = rows("STABLE01_S02_SOLVER_WORK")
    scopes = rows("STABLE01_S02_SEAM_SCOPE")
    groups = rows("STABLE01_S02_GROUP_TRIAL")
    union = rows("STABLE01_S02_GROUP_UNION")
    combined = rows("STABLE01_S02_COMBINED")
    solver = rows("STABLE01_S02_SEAM_SOLVER")
    receipts = rows("STABLE01_UNIFY03_RECEIPT")
    frames = rows("STABLE01_S02_SHARED_FRAMES")
    regional = rows("STABLE01_S02_REGIONAL_WORK")
    accepted = rows("STABLE01_S02_SEAM_TRIAL")
    trial_prefilter = rows("STABLE01_S02_REGIONAL_TRIAL")
    analytic_first = rows("STABLE01_S02_ANALYTIC_FIRST")
    components = rows("STABLE01_S02_COMPONENT_CENSUS")
    total = dict(full_probes=0, regional_probes=0, full_trials=0, shared_frames=0)
    complete = False
    try:
        diagnostic = work + scopes + groups + union + combined + solver + receipts + frames + regional + accepted + trial_prefilter + analytic_first + components
        no_stores = work + groups + union + combined + solver + regional + accepted + trial_prefilter + analytic_first + components
        complete = (rc0_probe_evidence(evidence, {}, False)["complete"] and
                    len(work) == len(scopes) == len(union) == len(combined) == len(solver) == len(frames) == 3 and
                    3 <= len(groups) <= 9 and 3 <= len(receipts) <= (4 if protected else 3) and
                    all(x.get("authority") == "0" for x in diagnostic) and
                    all(x.get("master_stores") == "0" for x in no_stores) and
                    all(0 <= int(x["retained_groups"]) <= 3 and
                        int(x["retained_groups"]) <= int(x["retained_writes"]) <= max_writers*int(x["retained_groups"])
                        for x in union) and
                    all(x["receipt_issued"] == "0" and int(x["copy_shadow"]) == 255 and
                        0 <= int(x["changed"]) <= 255 and 0 <= int(x["unknown"]) <= 255 and
                        not (int(x["changed"]) & int(x["unknown"])) for x in receipts))
        for key, bound in (("full_probes",9*max_writers),("regional_probes",9*max_writers),("full_trials",22 if analytic_requested else 19)):
            values = [int(x[key]) for x in work]
            total[key] = sum(values)
            complete = complete and all(0 <= x <= bound for x in values)
        total["shared_frames"] = sum(int(x["shared"]) for x in frames)
        complete = complete and all(0 <= int(x["shared"]) and 0 <= int(x["local"]) and
                                    0 <= int(x["builds"]) <= 128 for x in frames)
        complete = complete and all(total[k] == sum(int(x[k]) for x in regional)
                                    for k in ("full_probes","regional_probes"))
        complete = complete and all(0 <= int(x["improved"]) and 0 <= int(x["rejected"]) and
                                    x.get("model") in ("ANALYTIC","NUMERIC") for x in accepted)
        total["regional_trial_checks"] = sum(x.get("result") == "FULL_MATCH" for x in trial_prefilter)
        total["regional_trial_skips"] = sum(x.get("result") == "REJECT_ONLY" for x in trial_prefilter)
        total["regional_trial_mismatches"] = sum(x.get("result") == "FULL_MISMATCH" for x in trial_prefilter)
        complete = complete and len(trial_prefilter) <= 54 and all(
            x.get("result") in ("FULL_MATCH","FULL_MISMATCH","REJECT_ONLY","FALLBACK") and
            (x.get("result") != "REJECT_ONLY" or
             (int(x["improved"]) >= 0 and int(x["rejected"]) >= 0 and
              (int(x["rejected"]) > 0 or int(x["improved"]) == 0)))
            for x in trial_prefilter)
        complete = complete and (prefilter_requested or not trial_prefilter)
        total["analytic_first_attempts"] = len(analytic_first)
        total["analytic_first_accepted"] = sum(x.get("result") == "ACCEPTED" for x in analytic_first)
        total["analytic_first_trials"] = sum(x.get("result") in ("ACCEPTED","REJECTED","REBUILD_FAILED","REFUSED") for x in analytic_first)
        total["analytic_first_skipped_probes"] = sum(int(x["skipped_probes"]) for x in analytic_first)
        complete = complete and len(analytic_first) <= 9 and all(
            x.get("result") in ("ACCEPTED","REJECTED","REBUILD_FAILED","REFUSED","NO_PROPOSAL") and
            (int(x["skipped_probes"]) in range(3,3*max_writers+1,3) if x.get("result") == "ACCEPTED" else int(x["skipped_probes"]) == 0)
            for x in analytic_first) and (analytic_requested or not analytic_first)
        complete = complete and total["analytic_first_trials"] <= total["full_trials"]
        complete = complete and len(components) == (3 if census_requested else 0) and all(
            x.get("result") in ("COMPLETE_CONSERVATIVE","REFUSED") and
            (1 <= int(x["components"]) <= int(x["targets"]) <= 128 and
             1 <= int(x["largest"]) <= int(x["targets"]) and
             1 <= int(x["unique_slots"]) <= 65536 and
             int(x["unique_slots"]) <= int(x["visits"]) <= 262144
             if x.get("result") == "COMPLETE_CONSERVATIVE" else
             all(int(x[k]) == 0 for k in ("components","largest","unique_slots","visits")))
            for x in components)
        # A control exercising a requested-off feature is a configuration leak.
        complete = complete and (regional_requested or total["regional_probes"] == 0)
        complete = complete and (frame_requested or total["shared_frames"] == 0)
    except (KeyError, ValueError, TypeError):
        complete = False
    census_complete = sum(x.get("result") == "COMPLETE_CONSERVATIVE" for x in components)
    exercised = ((not regional_requested or total["regional_probes"] > 0 or
                  total.get("analytic_first_accepted",0) > 0) and
                 (not frame_requested or total["shared_frames"] > 0) and
                 (not analytic_requested or total.get("analytic_first_trials",0) > 0) and
                 (not prefilter_requested or total.get("regional_trial_checks",0) > 0) and
                 (not census_requested or census_complete > 0))
    return dict(complete=bool(complete), requested_exercised=bool(exercised),
                regional_requested=regional_requested, frame_requested=frame_requested,
                analytic_requested=analytic_requested,
                counters=total, receipt_rows=len(receipts), group_rows=len(groups),
                 prefilter_requested=prefilter_requested, census_requested=census_requested,
                 component_census_complete=census_complete,
                 prefilter_exercised=total.get("regional_trial_checks",0) > 0,
                 prefilter_saved_full_trials=total.get("regional_trial_skips",0),
                protected=protected, production_authority=False)

def rc2_shadow_evidence(evidence, coupled, certificate):
    groups = evidence.get("STABLE01_RC2A_COUPLED", [])
    witnesses = evidence.get("STABLE01_RC2B_ACCEPTANCE_SHADOW", [])
    accepted = evidence.get("STABLE01_S02_ANALYTIC_FIRST", [])
    proposals = sum(x.get("result") in ("ACCEPTED","REJECTED","REFUSED") for x in accepted)
    wide = exact = wide_trials = wide_gate_passes = exact_acceptance = 0
    complete = True
    try:
        complete = ((coupled or not groups) and (certificate or not witnesses) and
                    len(groups) <= 9 and len(witnesses) <= 9 and
                    all(x.get("authority") == x.get("master_stores") == "0" for x in groups+witnesses))
        complete = complete and all(int(x["limit"]) == 4 and 1 <= int(x["writes"]) <= 4 for x in groups)
        wide = sum(int(x["writes"]) > 2 for x in groups)
        trials = evidence.get("STABLE01_S02_SEAM_TRIAL", [])
        wide_rows = [x for x in trials if int(x["writes"]) > 2]
        wide_trials = len(wide_rows)
        wide_gate_passes = sum(int(x["improved"]) > 0 and int(x["rejected"]) == 0 for x in wide_rows)
        complete = complete and (coupled or not wide_rows) and all(3 <= int(x["writes"]) <= 4 for x in wide_rows)
        exact = sum(x.get("result") == "EXACT" for x in witnesses)
        complete = complete and all(
            x.get("result") in ("EXACT","REFUSED","MISMATCH") and
            x.get("closure_exact") in ("0","1") and
            0 < int(x["slots"]) <= 4096 and
            all(int(x[k]) >= 0 for k in ("inside_mismatch","outside_changed","local_improved","local_rejected","full_improved","full_rejected")) and
            (x.get("result") != "EXACT" or
             (x["closure_exact"] == "1" and int(x["inside_mismatch"]) == int(x["outside_changed"]) == 0 and
              int(x["local_improved"]) == int(x["full_improved"]) and
              int(x["local_rejected"]) == int(x["full_rejected"]))) for x in witnesses)
        complete = complete and (not certificate or len(witnesses) == proposals)
        exact_acceptance = sum(x.get("result") == "EXACT" and int(x["full_improved"])>0 and
                               int(x["full_rejected"])==0 for x in witnesses)
    except (KeyError, ValueError, TypeError):
        complete = False
    return dict(complete=bool(complete), requested_exercised=bool(
                    (not coupled or (wide>0 and wide_trials>0)) and (not certificate or exact>0)),
                wide_groups=wide, wide_trials=wide_trials, wide_gate_passes=wide_gate_passes,
                exact_witnesses=exact, exact_acceptance_witnesses=exact_acceptance,
                all_proposals_exact=bool(certificate and proposals>0 and exact==proposals and complete),
                independent_closure_matches=sum(x.get("closure_exact")=="1" for x in witnesses),
                refused_witnesses=sum(x.get("result")=="REFUSED" for x in witnesses),
                mismatched_witnesses=sum(x.get("result")=="MISMATCH" for x in witnesses),
                group_rows=len(groups), witness_rows=len(witnesses),
                production_authority=False)


def rc2_ordered_acceptance(log, requested):
    """Match the shadow to the exact analytic-first trial in the same group."""
    pending = None
    trial_seen = False
    errors = []
    matched = 0
    for line in log.splitlines():
        m = re.search(r"\[(STABLE01_[A-Z0-9_]+)\]\s+(.*)",line)
        if not m:
            continue
        tag = m[1]
        row = dict(re.findall(r"(\w+)=([^\s]+)",m[2]))
        if tag == "STABLE01_RC2B_ACCEPTANCE_SHADOW":
            if not requested or pending is not None:
                errors.append("unexpected or repeated acceptance witness")
            pending = row
            trial_seen = False
        elif tag == "STABLE01_S02_SEAM_TRIAL":
            first = row.get("model") == "ANALYTIC" and row.get("probes") == "0"
            if pending is not None:
                if not first or trial_seen or pending.get("full_improved") != row.get("improved") or pending.get("full_rejected") != row.get("rejected"):
                    errors.append("witness does not match the analytic-first full trial")
                trial_seen = True
            elif requested and first:
                errors.append("analytic-first full trial missing acceptance witness")
        elif tag == "STABLE01_S02_ANALYTIC_FIRST":
            completed = row.get("result") in ("ACCEPTED","REJECTED","REFUSED")
            if requested and completed:
                if pending is None or not trial_seen:
                    errors.append("completed proposal without matched witness")
                else:
                    matched += 1
            elif pending is not None:
                errors.append("witness without completed proposal")
            pending = None
            trial_seen = False
        elif tag in ("STABLE01_S02_GROUP_TRIAL","STABLE01_S02_SOLVER_WORK") and pending is not None:
            errors.append("acceptance witness crossed group or commit boundary")
            pending = None
            trial_seen = False
    if pending is not None:
        errors.append("unfinished acceptance witness")
    return dict(complete=not errors, matched=matched, errors=errors,
                production_authority=False)


def rc2c_evidence(evidence, certificate, sparse):
    raw = evidence.get("STABLE01_RC2C_RAW_COVERAGE", [])
    scope = evidence.get("STABLE01_RC2C_SCOPE", [])
    factors = evidence.get("STABLE01_RC2C_SPARSE", [])
    witness = evidence.get("STABLE01_RC2B_ACCEPTANCE_SHADOW", [])
    complete = False
    try:
        complete = (certificate or not (raw or scope)) and (sparse or not factors)
        complete = complete and len(raw)==len(scope)==len(witness) and len(factors)<=27
        complete = complete and all(x.get("authority")==x.get("master_stores")=="0" for x in raw+scope+factors)
        complete = complete and all(
            x.get("result") in ("COVERED","REFUSED","MISMATCH") and
            0<=int(x["escapes"])<=int(x["hits"])<=int(x["scanned"])<=int(x["extent"])<=262144 and
            int(x["expected_mask"]) in (1,3,7,15) and
            0<=int(x["writer_mask"])<=int(x["expected_mask"]) and
            (x.get("result")!="COVERED" or
             (int(x["scanned"])==int(x["extent"]) and int(x["hits"])>0 and int(x["escapes"])==0 and
              x["writer_mask"]==x["expected_mask"]))
            for x in raw)
        complete = complete and all(
            x.get("result") in ("LOCAL_MATCH","REFUSED") and x.get("revisions_exhausted") in ("0","1") and
            1<=int(x["writes"])<=4 and int(x["owner"])>=0 and int(x["view"])>=0 and
            (x.get("result")!="LOCAL_MATCH" or
             (x.get("revisions_exhausted")=="0" and int(x["owner"])>0 and int(x["view"])>0))
            for x in scope)
        complete = complete and all(
            x.get("result") in ("PROPOSED","FALLBACK") and x.get("reused") in ("0","1") and
            1<=int(x["rows"])<=384 and int(x["columns"]) in (3,6,9,12) and
            0<=int(x["nonzeros"])<=int(x["rows"])*int(x["columns"]) and
            (x.get("result")!="PROPOSED" or int(x["nonzeros"])>0)
            for x in factors)
    except (KeyError,ValueError,TypeError):
        complete=False
    joint=0
    if complete:
        for a,b,c in zip(raw,scope,witness):
            same = (a["expected_mask"]==str((1<<int(b["writes"]))-1) and
                    a["result"]=="COVERED" and b["result"]=="LOCAL_MATCH" and c.get("result")=="EXACT")
            if c.get("joint_exact") not in ("0","1") or (c["joint_exact"]=="1")!=same:
                complete=False
            joint+=same
    covered=sum(x.get("result")=="COVERED" for x in raw)
    local_matches=sum(x.get("result")=="LOCAL_MATCH" for x in scope)
    proposals=sum(x.get("result")=="PROPOSED" for x in factors)
    return dict(complete=bool(complete),
                requested_exercised=bool((not certificate or joint>0) and
                                        (not sparse or proposals>0)),
                raw_rows=len(raw), raw_covered=covered,
                raw_mismatches=sum(x.get("result")=="MISMATCH" for x in raw),
                local_scope_matches=local_matches, sparse_proposals=proposals,
                sparse_factor_reuses=sum(x.get("reused")=="1" and x.get("result")=="PROPOSED" for x in factors),
                joint_exact_witnesses=joint,
                all_local_witnesses=bool(certificate and witness and complete and joint==len(witness)),
                production_authority=False)


def rc2c_ordered_witness(log, requested):
    """One raw census and one scope observation per analytic acceptance witness."""
    stage=0
    matched=0
    errors=[]
    for line in log.splitlines():
        m=re.search(r"\[(STABLE01_[A-Z0-9_]+)\]",line)
        if not m:
            continue
        tag=m[1]
        if tag in ("STABLE01_RC2C_RAW_COVERAGE","STABLE01_RC2C_SCOPE","STABLE01_RC2B_ACCEPTANCE_SHADOW"):
            expected=("STABLE01_RC2C_RAW_COVERAGE","STABLE01_RC2C_SCOPE","STABLE01_RC2B_ACCEPTANCE_SHADOW")[stage]
            if not requested or tag!=expected:
                errors.append("unexpected C1/C4 observation sequence")
                stage=0
                continue
            stage+=1
            if stage==3:
                matched+=1
                stage=0
        elif stage and tag in ("STABLE01_S02_SEAM_TRIAL","STABLE01_S02_ANALYTIC_FIRST",
                               "STABLE01_S02_GROUP_TRIAL","STABLE01_S02_SOLVER_WORK"):
            errors.append("C1/C4 observation crossed trial boundary")
            stage=0
    if stage:
        errors.append("unfinished C1/C4 observation")
    return dict(complete=not errors,matched=matched,errors=errors,production_authority=False)


def rc1b_pairwise_review(cells, rc2=False):
    """Same fixture diagnostic comparisons, no timing or release authority."""
    by_name = {row["cell"]:row for row in cells}
    output = []
    fields = ("seam_solver","seam_group_union","seam_group_union_metrics",
              "combined_solver","combined_metrics","residuals","persistence","hard_invariants")
    for family in ("ordinary","protected"):
        base = family+"_f22_c02on_11"
        pairs = []
        if rc2:
            for old,new in (("full","analytic"),("analytic","certificate"),("certificate","coupled"),("coupled","sparse")):
                pairs.append((base+"_"+old+"_direct",base+"_"+new+"_direct"))
        else:
            for frame in ("direct","frame"):
                for old,new in (("full","regional"),("regional","prefilter"),("prefilter","analytic")):
                    pairs.append((base+"_"+old+"_"+frame,base+"_"+new+"_"+frame))
            for mode in ("full","regional","prefilter","analytic"):
                pairs.append((base+"_"+mode+"_direct",base+"_"+mode+"_frame"))
            pairs.append((base+"_regional_direct",base+"_component_census"))
        if family == "protected":
            pairs.append((base+"_full_direct",base+"_s03_repair"))
        for old,new in pairs:
            a,b = by_name.get(old,{}),by_name.get(new,{})
            matched = bool(a.get("fixture_sha256") and a.get("fixture_sha256")==b.get("fixture_sha256")
                and all(x.get("fixture_provenance_match") and x.get("rc1_flags_match")
                        and x.get("rc1_ordered_trials",{}).get("complete")
                        and x.get("rc1_recovery",{}).get("complete") for x in (a,b)))
            if rc2:
                matched = matched and all(x.get("rc2_shadow",{}).get("complete") and
                                          x.get("rc2_shadow",{}).get("requested_exercised") and
                                          not x.get("rc2_shadow",{}).get("mismatched_witnesses") and
                                          x.get("rc2c",{}).get("complete") and
                                          x.get("rc2c",{}).get("requested_exercised") and
                                          not x.get("rc2c",{}).get("raw_mismatches")
                                          for x in (a,b))
            row = dict(reference=old,candidate=new,comparable=matched,
                       production_authority=False,timing_authority=False)
            if matched:
                ac=a["rc1_recovery"]["counters"]; bc=b["rc1_recovery"]["counters"]
                row["full_reconstructions_delta"]=sum(bc[k]-ac[k] for k in ("full_probes","full_trials"))
                row["regional_probes_delta"]=bc["regional_probes"]-ac["regional_probes"]
                row["changed_diagnostic_fields"]=[k for k in fields if a.get(k)!=b.get(k)]
                row["candidate_status"]=b.get("status")
                row["reference_status"]=a.get("status")
            output.append(row)
    return output


def hybrid_state(rows, expected_mode):
    if not rows:
        return "NOT_EXERCISED"
    # Exact replay is observational only; reject malformed/incomplete claims.
    exact, refused, failed = 0, 0, 0
    for row in rows:
        if row.get("result") == "EXACT_PRECHECK_REPLAY":
            try:
                valid = (row["authority"] == "0" and row["live_stores"] == "0" and
                         row["dense_released"] == "1" and row["digest_match"] == "1" and
                         row["adaptive"] == str(int(expected_mode == "adaptive")) and
                         0 < int(row["hybrid_bytes"]) < int(row["dense_bytes"]) and
                         0 < int(row["samples"]) and
                         0 <= int(row["explicit_samples"]) <= int(row["samples"]))
            except (KeyError, ValueError):
                valid = False
            exact += int(valid)
            failed += int(not valid)
        elif row.get("result", "").startswith(("REFUSED_", "SKIP_")):
            refused += 1
        else:
            failed += 1
    if failed:
        return "FAIL_OR_INCOMPLETE"
    if not exact:
        return "REFUSED_OR_SKIPPED"
    return "OBSERVED_EXACT_WITH_REFUSALS" if refused else "OBSERVED_EXACT"

def f22_observation(evidence, global_protection, protected):
    # Observation completeness is independent of geometry acceptance.
    # A fallback or numerical mismatch is evidence; missing/malformed rows are not.
    forward = evidence["PERF06_F22_FORWARD"]
    shadow = evidence["PERF06_F22_SHADOW_NORMALS"]
    samples = evidence["PERF06_F22_FORWARD_SAMPLE"]
    try:
        forward_ok = len(forward) == 3 and all(
            r["authority"] == "0" and r["result"] in ("EXACT", "MISMATCH")
            and int(r["samples"]) > 0 and int(r["skipped"]) == 0
            and int(r["nonfinite"]) == 0
            and 0 <= int(r["neighbor_exact"]) <= int(r["neighbor_tested"]) <= 128
            and int(r["changed"]) == int(r["neighbor_tested"]) + int(r["neighbor_omitted"])
            for r in forward)
        forward_ok = forward_ok and len(samples) == sum(int(r["neighbor_tested"]) for r in forward)
        forward_ok = forward_ok and all(
            r["authority"] == "0" and r["neighbor_exact"] in ("0", "1")
            and r["reverse_exact"] in ("0", "1")
            and r["double_exact"] in ("-1", "0", "1")
            and r["double_reverse_exact"] in ("-1", "0", "1") for r in samples)
    except (KeyError, ValueError):
        forward_ok = False
    try:
        grids = evidence["PERF06_F22_SHADOW_GRID"]
        shadow_ok = len(shadow) == 3 and all(
            r["result"] == "OBSERVED" and r["authority"] == "0"
            and r["dense_stores"] == "0" and int(r["generation"]) > 0
            and 0 < int(r["replayed"]) + int(r["primed"]) ==
                int(r["exact"]) + int(r["failed"])
            and 0 <= int(r["retried"]) <= int(r["replayed"]) + int(r["primed"])
            for r in shadow)
        shadow_ok = shadow_ok and len(grids) == sum(
            int(r["replayed"]) + int(r["primed"]) for r in shadow)
        shadow_ok = shadow_ok and all(
            r["authority"] == "0" and r["result"] in ("EXACT", "FALLBACK")
            and r["phase"] in ("PRIME", "REPLAY") for r in grids)
    except (KeyError, ValueError):
        shadow_ok = False
    try:
        protection_ok = not protected or all(
            len(global_protection.get(route, [])) == 3 and all(
                r["authority"] == "0" and r["result"] in ("EXACT", "MISMATCH")
                and int(r["samples"]) > 0 for r in global_protection[route])
            for route in ("GLOBAL", "REJECT"))
    except (KeyError, ValueError):
        protection_ok = False
    return dict(forward_complete=forward_ok, shadow_complete=shadow_ok,
                global_protection_complete=protection_ok,
                complete=forward_ok and shadow_ok and protection_ok,
                production_authority=False)

def residual_summary(comparisons):
    out = {}
    for key in ("STAGED_commit_0","STAGED_commit_1","STAGED_commit_2",
                "STAGED_save","STAGED_reopen","STAGED_roundtrip",
                "GLOBAL_commit_0","REJECT_commit_0"):
        row = comparisons.get(key)
        if not isinstance(row,dict):
            out[key]={"status":"NOT_AVAILABLE"}
            continue
        detail=row.get("sample_detail",{})
        records=detail.get("records",[])
        counts={}
        for sample in records:
            grid=str(sample["grid"])
            counts[grid]=counts.get(grid,0)+1
        out[key]={"changed_samples":row.get("changed_samples"),
                  "protected_changed":row.get("protected_changed"),
                  "changed_boundary":row.get("changed_boundary"),
                  "changed_interior":row.get("changed_interior"),
                  "max_distance":row.get("max_distance"),
                  "grid_counts":counts,"detail_complete":detail.get("omitted")==0 and
                    len(records)==row.get("changed_samples")}
    return out

def load(path):
    if not path.is_file():
        return None
    return json.loads(path.read_text(encoding="utf-8"))

def write(path, data):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, indent=2, allow_nan=False)+"\n", encoding="utf-8")
    tmp.replace(path)

def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024*1024), b""):
            h.update(chunk)
    return h.hexdigest()

def git(*args):
    return subprocess.check_output(["git", "-C", str(ROOT), *args], text=True).strip()

def regional_domain_evidence(lines):
    """Complete receipts are evidence only, not a local publication permit."""
    rows = []
    pattern = (r"\[STABLE01_REGIONAL_DOMAIN\] result=(BLOCKED|OBSERVED_EXACT) "
               r"selected=(\d+) grids=(\d+) area=(\d+) selected_mismatch=(\d+) "
               r"nonfinite=(\d+) outside_grids=(\d+) outside_payload=(\d+) "
               r"outside_alloc=(\d+) outside_samples=(\d+) required_union=(\d+) authority=0")
    for line in lines:
        match = re.fullmatch(pattern, line.strip())
        if not match:
            rows.append(dict(measured=False, exact=False, receipt=line, production_authority=False))
            continue
        result, *values = match.groups()
        selected, grids, area, mismatch, nonfinite, outside, payload, alloc, samples, union = map(int, values)
        consistent = (0 < selected <= grids // 2 and area > 0 and
                      0 <= nonfinite <= mismatch <= selected * area and
                      0 <= outside <= grids - selected and
                      0 <= payload <= outside and 0 <= alloc <= outside and
                      outside <= payload + alloc and
                      payload <= samples <= payload * area and
                      union == selected + outside and
                      (result == "OBSERVED_EXACT") == (mismatch == outside == 0))
        rows.append(dict(measured=consistent, exact=consistent and result == "OBSERVED_EXACT",
                         selected=selected, grids=grids, area=area,
                         selected_mismatch=mismatch, nonfinite=nonfinite,
                         outside_grids=outside, outside_payload=payload, outside_alloc=alloc,
                         outside_samples=samples, required_union=union,
                         required_fraction=union/grids if grids else None,
                         production_authority=False))
    return rows

def word_operational_review(cells, repeats, feature="word"):
    """Same-binary, same-fixture review; never certify production from hashes alone."""
    fields = ("positions_hash", "layer_hash", "colors_hash", "base_color_hash",
              "mask_hash", "face_sets_hash", "hidden_samples", "sample_count",
              "level", "master_level")
    result = {}
    by_name = {r["cell"]: r for r in cells}
    for level in ((4,) if feature == "sparse" else (4, 5, 6, 7)):
        row = dict(matched=False, production_authority=False)
        result[str(level)] = row
        try:
            a, b = (by_name["stable_" + p + "_L" + str(level)]
                    for p in (feature + "_off", feature + "_default"))
            if not all(r.get("identity_matches") and r.get("profile_identity_matches")
                       and r.get("profile_flags_match") and r.get("fixture_provenance_match")
                       and r.get("operational_check_valid") and
                       r.get("timing_evidence", {}).get("per_stroke_effect_verified") is True
                       and r.get("timing_evidence", {}).get("timing_complete") is True
                       for r in (a, b)):
                raise ValueError("Missing or incomplete paired controls")
            if not a.get("fixture_sha256") or a["fixture_sha256"] != b["fixture_sha256"]:
                raise ValueError("Different fixture bytes")
            paths = [Path(r["output"]) for r in (a,b)]
            for phase, count in (("CHECK", 3), ("TIMING", repeats)):
                labels = ["initial", "final"] + [f"{kind}_{i}" for i in range(count)
                                                   for kind in ("edited", "after")]
                for label in labels:
                    snapshots = [load(p/("GLOBAL_"+phase)/(label+".json")) for p in paths]
                    if any(not isinstance(s,dict) or not all(k in s for k in fields) for s in snapshots):
                        raise ValueError("Missing channel snapshot: " + phase + "/" + label)
                    compare_fields = tuple(k for k in fields if not (feature == "sparse" and k == "layer_hash" and label != "initial"))
                    if any(snapshots[0][k] != snapshots[1][k] for k in compare_fields):
                        raise ValueError("Channel hash mismatch: " + phase + "/" + label)
            if level == 4:
                from audit03_surface_compare import compare
                labels = ["INITIAL", "BEFORE_SAVE", "AFTER_SAVE"] + [
                    f"{kind}_{i}" for i in range(3) for kind in ("EDITED", "AFTER")]
                boundaries = [("GLOBAL_CHECK", label) for label in labels] + [("GLOBAL_REOPEN", "REOPEN")]
                for phase, label in boundaries:
                    evidence = compare(*(p/phase/(label+".mrgeo") for p in paths))
                    if not (evidence.get("exact_geometry") is True and
                            evidence.get("exact_protection") is True and
                            evidence.get("nonfinite_samples") == 0):
                        raise ValueError("Raw surface mismatch: " + phase + "/" + label)
                if feature == "sparse":
                    from run_perf01_layer_pilot import layer_grid_snapshots, layer_grid_compare
                    audit = {}
                    for phase, label in boundaries:
                        snaps = [layer_grid_snapshots((p/phase/"stdout.log").read_text(
                            encoding="utf-8", errors="replace")).get(label) for p in paths]
                        evidence = layer_grid_compare(*snaps)
                        if not (evidence.get("result") == "MEASURED" and
                                evidence.get("logical_changed") == [] and evidence.get("exact_changed") == [] and
                                evidence.get("metadata_equal") is True and evidence.get("l0_equal") is True):
                            raise ValueError("Sparse expanded grid mismatch: " + phase + "/" + label)
                        allocation = evidence["allocation_changed"]
                        if len(allocation) != evidence["allocated_zero_compactions"] or (label == "INITIAL" and allocation):
                            raise ValueError("Unexpected sparse allocation difference: " + label)
                        # Every differing allocation is zero in both expanded hashes,
                        # and only the candidate can retain a null grid.
                        for key in map(tuple, allocation):
                            if snaps[0]["rows"][key]["allocated"] != "1" or snaps[1]["rows"][key]["allocated"] != "0":
                                raise ValueError("Unexpected sparse allocation direction")
                        audit[label] = evidence
                    if not audit["REOPEN"]["allocation_changed"]:
                        raise ValueError("Sparse retention not exercised at reopen")
                    row["expanded_grid_audit"] = audit
                    row["timing_layer_hash_comparison"] = "NOT_REQUIRED_REPRESENTATION_DIFFERS; expanded grid evidence CHECK only"
                if not all(r.get("hard_invariants") is True for r in (a,b)):
                    raise ValueError("L4 hard invariants not satisfied")
                row["numeric_acceptance"] = [r.get("numeric_acceptance") for r in (a,b)]
            row.update(matched=True, fixture_sha256=a["fixture_sha256"],
                       timing={p: r["timing_evidence"]["timing"]
                               for p,r in (("off",a),("default",b))},
                       scope="SPARSE_EXPANDED_CHECK_PARITY" if feature == "sparse" else "SAME_BINARY_DRAW_CHANNEL_PARITY",
                       raw_surface_parity=(level == 4))
        except (KeyError, TypeError, ValueError, OSError, RuntimeError) as exc:
            row["error"] = str(exc)
    return result


def self_test():
    from perf05_canonical_replay import localization_summary
    observation=dict(exact_protection=True,nonfinite_samples=0,changed_samples=2,
                     protected_changed=1,sample_detail=dict(omitted=0))
    boundaries={k:dict(observation) for k in ("saved_to_reopen","fine_to_reopen","repeat","commit_1")}
    strokes=[dict(index=0,commit_protected=0,brush_protected=0),
             dict(index=1,commit_protected=1,brush_protected=0)]
    summary=localization_summary(strokes,boundaries)
    assert summary["first_protected_commit"]==1 and summary["observation_complete"]
    assert summary["protected_counts"]["commit_1"]==1 and not summary["production_authority"]
    boundaries["repeat"]["exact_protection"]=False
    assert not localization_summary(strokes,boundaries)["observation_complete"]
    del boundaries["repeat"]
    assert not localization_summary(strokes,boundaries)["observation_complete"]
    from perf05_canonical_replay import staged_commit_localization
    ordinary = [dict(index=i, samples=9, commit_samples=(2 if i == 1 else 0),
                     commit_protected=0) for i in range(3)]
    def commit_observation(n):
        return dict(samples=9, changed_samples=n, protected_changed=0,
                    changed_interior=n, changed_boundary=0, exact_protection=True,
                    nonfinite_samples=0,
                    sample_detail=dict(records=[{}] if n else [], omitted=max(0,n-1)))
    observed = {"commit_"+str(i):commit_observation(row["commit_samples"])
                for i,row in enumerate(ordinary)}
    result = staged_commit_localization(ordinary, observed)
    assert result["observation_complete"] and result["first_commit"] == 1
    assert result["events"][1]["omitted"] == 1 and not result["production_authority"]
    missing = dict(observed)
    del missing["commit_0"]
    assert not staged_commit_localization(ordinary,missing)["observation_complete"]
    assert staged_commit_localization(ordinary,missing)["first_commit"] is None
    for bad in (dict(observed["commit_1"],changed_samples=3),
                dict(observed["commit_1"],changed_boundary=1),
                dict(observed["commit_1"],protected_changed=1),
                dict(observed["commit_1"],sample_detail=dict(records=[],omitted=0)),
                dict(observed["commit_1"],nonfinite_samples=1)):
        assert not staged_commit_localization(ordinary,dict(observed,commit_1=bad))["observation_complete"]
    exact = [dict(row,commit_samples=0) for row in ordinary]
    assert staged_commit_localization(exact,{k:commit_observation(0) for k in observed})["first_commit"] is None
    assert not staged_commit_localization(ordinary[::-1],observed)["observation_complete"]
    assert len(matrix("all")) == 7
    assert len(matrix("check")) == 4 and len(matrix("scale")) == 3
    assert len(matrix("f21")) == 11
    assert len(matrix("f22")) == 14
    assert len(matrix("stable01")) == 12 and len(matrix("stable01-all")) == 26
    word = matrix("stable01-word-operational")
    pbvh = matrix("stable01-pbvh-operational")
    assert len(pbvh) == 8
    scratch = matrix("stable01-scratch-operational")
    assert len(scratch) == 8
    compose = matrix("stable01-compose-operational")
    assert len(compose) == 8
    assign = matrix("stable01-assign-operational")
    assert len(assign) == 8
    assert len(matrix("stable01-tangent-operational")) == 8
    assert len(matrix("stable01-sparse-operational")) == 2
    assert len(matrix("stable01-page-operational")) == 8
    assert len(matrix("stable01-domain-operational")) == 8
    exact = "[STABLE01_REGIONAL_DOMAIN] result=OBSERVED_EXACT selected=2 grids=10 area=81 selected_mismatch=0 nonfinite=0 outside_grids=0 outside_payload=0 outside_alloc=0 outside_samples=0 required_union=2 authority=0"
    assert regional_domain_evidence([exact])[0]["exact"]
    assert not regional_domain_evidence([exact.replace("required_union=2", "required_union=3")])[0]["measured"]
    assert not regional_domain_evidence(["[STABLE01_REGIONAL_DOMAIN] result=REFUSED authority=0"])[0]["measured"]
    assert all(w[1][2:] == a[1][2:] for w,a in zip(word,assign))
    assert all(w[1][2:] == c[1][2:] for w,c in zip(word,compose))
    assert all(w[1][2:] == s[1][2:] for w,s in zip(word,scratch))
    topology = matrix("stable01-subdiv-operational")
    assert len(topology) == 5
    assert all("--subdiv-operational-only" in opts for _,opts in topology)
    assert topology[-1][1][-2:] == ("--subdiv-fixture", "cube-mask")
    normals = matrix("stable01-normals-operational")
    assert len(normals) == 5
    assert all("--normals-operational-only" in opts for _,opts in normals)
    assert [opts[1:] for _,opts in normals] == [opts[1:] for _,opts in topology]
    assert all(w[1][2:] == p[1][2:] for w,p in zip(word,pbvh))
    assert len(word) == 8
    for i, level in enumerate((4, 5, 6, 7)):
        assert word[2*i][0] == "stable_word_off_L" + str(level)
        assert word[2*i+1][0] == "stable_word_default_L" + str(level)
        assert word[2*i][1][2:] == word[2*i+1][1][2:]
    assert len({name for name, _ in matrix("stable01-all")}) == 26
    from run_perf01_layer_pilot import stable_profile_flags, rc1_control_flags
    assert rc1_control_flags({"BLENDER_TEST":"1","BSE_TEST":"1"}, "PREPARE", "GLOBAL", True, True) == {"BSE_TEST":"1"}
    for frame in (False, True):
        for regional in (False, True):
            flags = rc1_control_flags({}, "CHECK", "STAGED", frame, regional)
            assert flags["BLENDER_SCULPT_FAST_TANGENT_SOLVE"] == str(int(frame))
            assert flags["BLENDER_SCULPT_COMMIT_FRAME_CACHE"] == str(int(frame))
            assert flags["BLENDER_MULTIRES_LAYER_RETAINED_ASSETS_PERF06"] == str(int(regional))
            assert flags["BLENDER_MULTIRES_LAYER_REGIONAL_TRIAL_PREFILTER_STABLE01"] == str(int(regional))
            assert flags["BLENDER_MULTIRES_LAYER_ANALYTIC_FIRST_STABLE01"] == "0"
            assert flags["BLENDER_MULTIRES_LAYER_COMPONENT_CENSUS_STABLE01"] == str(int(regional))
            assert rc1_control_flags({}, "CHECK", "STAGED", frame, regional, True)["BLENDER_MULTIRES_LAYER_ANALYTIC_FIRST_STABLE01"] == str(int(regional))
            assert rc1_control_flags({}, "TIMING", "STAGED", frame, regional) == {}
            assert rc1_control_flags({}, "CHECK", "GLOBAL", frame, regional) == {}
    inherited = {"BSE_PERF01_PHASE": "TIMING", "BLENDER_SCULPT_LOCAL_COMMIT": "0",
                 "BLENDER_MULTIRES_LAYER_STAGED_PUBLISH_PERF02": "1"}
    assert stable_profile_flags(inherited, "default", "TIMING", True) == {"BSE_PERF01_PHASE": "TIMING"}
    assert stable_profile_flags(inherited, "legacy", "TIMING", True)["BLENDER_SCULPT_COMMIT_KEEP_CCG"] == "0"
    assert stable_profile_flags(inherited, "optimized", "TIMING", True)["BLENDER_MULTIRES_LAYER_KEEP_IMPLICIT_ZERO_PERF06"] == "1"
    assert stable_profile_flags(inherited, "default", "CHECK", True)["BLENDER_MULTIRES_SURFACE_AUDIT03"] == "1"
    assert "BLENDER_LAYER_RESP_TRACE" not in stable_profile_flags(inherited, "default", "TIMING", True)
    assert stable_profile_flags(inherited, "word_off", "TIMING", True) == {
        "BSE_PERF01_PHASE": "TIMING", "BLENDER_MULTIRES_XPERF_WORD_CLEAR": "0"}
    assert stable_profile_flags(inherited, "word_default", "TIMING", True) == {
        "BSE_PERF01_PHASE": "TIMING"}
    assert stable_profile_flags(inherited, "word_default", "CHECK", True)["BLENDER_MULTIRES_XPERF_TRACE"] == "1"
    assert "BLENDER_MULTIRES_XPERF_WORD_CLEAR" not in stable_profile_flags(inherited, "word_default", "CHECK", True)
    assert stable_profile_flags(inherited, "pbvh_off", "TIMING", True) == {
        "BSE_PERF01_PHASE": "TIMING", "BLENDER_MULTIRES_PBVH_REUSE_FACE_BOUNDS_S300": "0"}
    assert stable_profile_flags(inherited, "pbvh_default", "TIMING", True) == {
        "BSE_PERF01_PHASE": "TIMING"}
    assert stable_profile_flags(inherited, "pbvh_default", "CHECK", True)["BLENDER_MULTIRES_PBVH_REUSE_FACE_BOUNDS_VERIFY_S300"] == "1"
    assert stable_profile_flags(inherited, "scratch_off", "TIMING", True) == {
        "BSE_PERF01_PHASE": "TIMING", "BLENDER_SCULPT_COMMIT_SCRATCH_NO_SNAPSHOT": "0",
        "BLENDER_SCULPT_COMMIT_DIRECT_ASSIGN": "0", "BLENDER_SCULPT_COMMIT_DIRECT_TANGENT": "0"}
    assert stable_profile_flags(inherited, "scratch_default", "TIMING", True) == {"BSE_PERF01_PHASE": "TIMING", "BLENDER_SCULPT_COMMIT_DIRECT_ASSIGN": "0", "BLENDER_SCULPT_COMMIT_DIRECT_TANGENT": "0"}
    assert stable_profile_flags(inherited, "compose_off", "TIMING", True) == {
        "BSE_PERF01_PHASE": "TIMING", "BLENDER_SCULPT_COMMIT_SKIP_COMPOSE": "0"}
    assert stable_profile_flags(inherited, "compose_default", "TIMING", True) == {"BSE_PERF01_PHASE": "TIMING"}
    assert stable_profile_flags(inherited, "compose_default", "REOPEN", True)["BLENDER_MULTIRES_LAYER_GRID_AUDIT_PERF03"] == "1"
    assert stable_profile_flags(inherited, "assign_off", "TIMING", True) == {"BSE_PERF01_PHASE": "TIMING", "BLENDER_SCULPT_COMMIT_DIRECT_ASSIGN": "0"}
    assert stable_profile_flags(inherited, "assign_default", "TIMING", True) == {"BSE_PERF01_PHASE": "TIMING"}
    assert stable_profile_flags(inherited, "tangent_off", "TIMING", True)["BLENDER_SCULPT_COMMIT_DIRECT_TANGENT"] == "0"
    assert stable_profile_flags(inherited, "sparse_off", "TIMING", True)["BLENDER_MULTIRES_LAYER_KEEP_IMPLICIT_ZERO_PERF06"] == "0"
    assert stable_profile_flags(inherited, "page_off", "TIMING", True) == {"BSE_PERF01_PHASE": "TIMING", "BLENDER_SCULPT_COMMIT_RETAIN_EXACT_PAGES": "0", "BLENDER_MULTIRES_LAYER_KEEP_IMPLICIT_ZERO_PERF06": "0"}
    assert stable_profile_flags(inherited, "page_default", "TIMING", True) == {"BSE_PERF01_PHASE": "TIMING", "BLENDER_MULTIRES_LAYER_KEEP_IMPLICIT_ZERO_PERF06": "0"}
    assert stable_profile_flags(inherited, "domain_default", "CHECK", True)["BLENDER_SCULPT_COMMIT_REGIONAL_DOMAIN_SHADOW"] == "1"
    assert "BLENDER_SCULPT_COMMIT_REGIONAL_DOMAIN_SHADOW" not in stable_profile_flags(inherited, "domain_default", "TIMING", True)
    assert "BLENDER_SCULPT_COMMIT_REGIONAL_DOMAIN_SHADOW" not in stable_profile_flags(inherited, "domain_off", "CHECK", True)
    for profile in ("legacy", "default", "optimized", "word_off", "word_default", "pbvh_off", "pbvh_default", "scratch_off", "scratch_default", "compose_off", "compose_default", "assign_off", "assign_default", "tangent_off", "tangent_default", "sparse_off", "sparse_default", "page_off", "page_default", "domain_off", "domain_default"):
        assert stable_profile_flags(inherited, profile, "PREPARE", True) == {"BSE_PERF01_PHASE": "TIMING"}
    assert parse_evidence("[STABLE01_S02_PREPUBLICATION] result=MISMATCH master_stores=0 authority=0")["STABLE01_S02_PREPUBLICATION"] == [dict(result="MISMATCH", master_stores="0", authority="0")]
    assert not f22_observation(parse_evidence(""), {}, True)["complete"]
    assert not f22_observation(parse_evidence("[PERF06_F22_FORWARD] result=EXACT authority=0"), {}, False)["complete"]
    # Complete evidence can contain numeric mismatches and safe fallbacks.
    observation = parse_evidence("")
    observation["PERF06_F22_FORWARD"] = [
        dict(authority="0", result="MISMATCH", samples="10", skipped="0",
             nonfinite="0", neighbor_exact="1", neighbor_tested="1",
             changed="1", neighbor_omitted="0") for _ in range(3)]
    observation["PERF06_F22_FORWARD_SAMPLE"] = [
        dict(authority="0", neighbor_exact="1", reverse_exact="0",
             double_exact="-1", double_reverse_exact="1") for _ in range(3)]
    observation["PERF06_F22_SHADOW_NORMALS"] = [
        dict(result="OBSERVED", authority="0", dense_stores="0", generation="7",
             replayed="1", primed="1", exact="1", failed="1", retried="1")
        for _ in range(3)]
    observation["PERF06_F22_SHADOW_GRID"] = [
        dict(authority="0", result=result, phase=phase)
        for _ in range(3) for result, phase in (("EXACT", "REPLAY"), ("FALLBACK", "PRIME"))]
    protection = {route: [dict(authority="0", result="MISMATCH", samples="2")
                          for _ in range(3)] for route in ("GLOBAL", "REJECT")}
    assert f22_observation(observation, protection, True)["complete"]
    assert not f22_observation(observation, {"GLOBAL": protection["GLOBAL"]}, True)["complete"]
    observation["PERF06_F22_SHADOW_GRID"].pop()
    assert not f22_observation(observation, protection, True)["complete"]
    assert not rc0_probe_evidence({}, {}, True)["complete"]
    sample_group = ("[STABLE01_S02_REGIONAL_TRIAL] result=FULL_MATCH\n"
                    "[STABLE01_S02_SEAM_TRIAL] improved=1\n"
                    "[STABLE01_S02_REGIONAL_TRIAL] result=REJECT_ONLY\n"
                    "[STABLE01_S02_GROUP_TRIAL] group=0\n"
                    "[STABLE01_S02_SOLVER_WORK] full_trials=1\n")
    assert rc1_ordered_trial_evidence(sample_group*3)["complete"]
    assert not rc1_ordered_trial_evidence(sample_group.replace("FULL_MATCH","FALLBACK")*3)["complete"]
    assert not rc1_ordered_trial_evidence(sample_group.replace("full_trials=1","full_trials=2")*3)["complete"]
    assert not rc1_ordered_trial_evidence(sample_group*2)["complete"]
    assert not rc1_recovery_evidence({},True,True,False)["complete"]
    assert not rc1_recovery_evidence({},True,True,False)["requested_exercised"]
    assert rc1_recovery_evidence({},False,False,False)["requested_exercised"]
    probe = matrix("stable01-rc0-probe")
    assert len(probe) == 3 and sum("--stable-protected-repair" in o for _,o in probe) == 1
    recovery = matrix("stable01-rc1-recovery")
    assert len(recovery) == 8
    audit = matrix("stable01-rc1b-audit")
    assert len(audit) == len({n for n,_ in audit}) == 19
    rc2 = matrix("stable01-rc2-shadow")
    assert len(rc2) == len({n for n,_ in rc2}) == 11
    assert len(rc1b_pairwise_review([dict(cell=n) for n,_ in rc2], rc2=True)) == 9
    assert sum("--rc2-coupled" in o for _,o in rc2) == 4
    assert sum("--rc2-sparse" in o for _,o in rc2) == 2
    assert rc2c_evidence({},False,False)["complete"]
    assert not rc2c_evidence({},True,True)["requested_exercised"]
    raw_good = dict(result="COVERED",scanned="10",extent="10",hits="2",escapes="0",writer_mask="15",expected_mask="15",authority="0",master_stores="0")
    scope_good = dict(result="LOCAL_MATCH",revisions_exhausted="0",owner="1",view="2",writes="4",authority="0",master_stores="0")
    factor_good = dict(result="PROPOSED",rows="12",columns="12",nonzeros="12",reused="0",authority="0",master_stores="0")
    cproof = {"STABLE01_RC2C_RAW_COVERAGE":[raw_good],"STABLE01_RC2C_SCOPE":[scope_good],
              "STABLE01_RC2C_SPARSE":[factor_good],"STABLE01_RC2B_ACCEPTANCE_SHADOW":[dict(result="EXACT",joint_exact="1")]}
    assert rc2c_evidence(cproof,True,True)["all_local_witnesses"]
    ordered_c="[STABLE01_RC2C_RAW_COVERAGE]\n[STABLE01_RC2C_SCOPE]\n[STABLE01_RC2B_ACCEPTANCE_SHADOW]"
    assert rc2c_ordered_witness(ordered_c,True)["matched"]==1
    assert not rc2c_ordered_witness(ordered_c,False)["complete"]
    assert not rc2c_ordered_witness(ordered_c.replace("[STABLE01_RC2C_SCOPE]\n",""),True)["complete"]
    assert rc2c_evidence(cproof,True,True)["sparse_factor_reuses"] == 0
    assert not rc2c_evidence(cproof,False,False)["complete"]
    cproof["STABLE01_RC2C_RAW_COVERAGE"]=[dict(raw_good,writer_mask="7")]
    assert not rc2c_evidence(cproof,True,True)["complete"]
    cproof["STABLE01_RC2C_RAW_COVERAGE"]=[dict(raw_good,escapes="1")]
    assert not rc2c_evidence(cproof,True,True)["complete"]
    assert not rc2_shadow_evidence({},True,True)["requested_exercised"]
    assert rc2_shadow_evidence({},False,False)["complete"]
    good = {"result":"EXACT","closure_exact":"1","slots":"12","inside_mismatch":"0",
            "outside_changed":"0","local_improved":"2","local_rejected":"0",
            "full_improved":"2","full_rejected":"0","authority":"0","master_stores":"0"}
    proof = {"STABLE01_RC2B_ACCEPTANCE_SHADOW":[good],
             "STABLE01_S02_ANALYTIC_FIRST":[{"result":"ACCEPTED"}]}
    assert rc2_shadow_evidence(proof,False,True)["all_proposals_exact"]
    proof["STABLE01_RC2B_ACCEPTANCE_SHADOW"] = [dict(good,closure_exact="0")]
    assert not rc2_shadow_evidence(proof,False,True)["complete"]
    proof["STABLE01_RC2B_ACCEPTANCE_SHADOW"] = [dict(good,result="REFUSED",closure_exact="0")]
    assert not rc2_shadow_evidence(proof,False,True)["all_proposals_exact"]
    ordered = ("[STABLE01_RC2B_ACCEPTANCE_SHADOW] full_improved=2 full_rejected=0\n"
               "[STABLE01_S02_SEAM_TRIAL] model=ANALYTIC probes=0 improved=2 rejected=0\n"
               "[STABLE01_S02_ANALYTIC_FIRST] result=ACCEPTED\n")
    assert rc2_ordered_acceptance(ordered,True)["matched"] == 1
    assert rc2_ordered_acceptance(ordered,True)["complete"]
    assert not rc2_ordered_acceptance(ordered,False)["complete"]
    assert not rc2_ordered_acceptance(ordered.replace("improved=2 rejected","improved=1 rejected"),True)["complete"]
    from perf05_canonical_replay import reconstruction_classification
    support = dict(saved_vs_live=0, saved_to_reopen=43, saved_to_fine=43,
                   fine_vs_reopen=0, canonical_repeat_diff=0, saved_reopen_protected=0)
    assert reconstruction_classification(support,True,True,True,True) == "SHARED_DETERMINISTIC_RECONSTRUCTION_DRIFT"
    assert reconstruction_classification(support,True,True,True,False) == "PAYLOAD_DIFFERENCE_OR_INCOMPLETE"
    assert reconstruction_classification(dict(support,saved_reopen_protected=1),True,True,True,True) == "PROTECTED_RECONSTRUCTION_DRIFT"
    assert reconstruction_classification(dict(support,fine_vs_reopen=1),True,True,True,True) == "DISTINCT_RECONSTRUCTION_BOUNDARIES"
    assert reconstruction_classification({},True,True,True,True) == "SAVE_BOUNDARY_INCOMPLETE"
    assert not rc2_shadow_evidence({"STABLE01_RC2A_COUPLED":[{"writes":"4","limit":"4","authority":"0","master_stores":"0"}]},False,False)["complete"]
    xp = matrix("stable01-xperf-audit")
    assert len(xp) == len({n for n,_ in xp}) == 12
    assert xperf_recovery_evidence("", "control")["complete"]
    assert not xperf_recovery_evidence("", "combined")["requested_exercised"]
    word_log="[XPERF_WORD_CLEAR] route=WORD grids=1 slots=289 authority=0"
    assert xperf_recovery_evidence(word_log,"word")["requested_exercised"]
    assert not xperf_recovery_evidence(word_log,"control")["complete"]
    assert not xperf_recovery_evidence("[S300_P1_BOUNDS_VERIFY] result=MISMATCH nodes=1 mismatch_nodes=1 authority=0","pbvh")["complete"]
    pair_review = rc1b_pairwise_review([dict(cell=n) for n,_ in audit])
    assert len(pair_review) == 23 and not any(x["comparable"] for x in pair_review)
    assert sum("--rc1-analytic-first" in o for _,o in audit) == 4
    assert sum("--rc1-prefilter" in o for _,o in audit) == 8
    assert sum("--rc1-component-census" in o for _,o in audit) == 2
    assert sum("--stable-protected-repair" in o for _,o in audit) == 1
    assert all("--rc1-isolated-controls" in o for _,o in audit)
    assert [n for n,_ in audit if n.endswith("_full_direct")] == ["ordinary_f22_c02on_11_full_direct","protected_f22_c02on_11_full_direct"]
    isolated = rc1_control_flags({}, "CHECK", "STAGED", False, True, prefilter=False, component_census=False, isolated_frame=True)
    assert isolated["BLENDER_SCULPT_FAST_TANGENT_SOLVE"] == "1"
    assert isolated["BLENDER_SCULPT_COMMIT_FRAME_CACHE"] == "0"
    assert isolated["BLENDER_MULTIRES_LAYER_REGIONAL_TRIAL_PREFILTER_STABLE01"] == "0"
    assert isolated["BLENDER_MULTIRES_LAYER_COMPONENT_CENSUS_STABLE01"] == "0"
    assert all("--shared-receipt-probe" in o for _,o in recovery)
    assert sum("--retained-assets-perf06" in o for _,o in recovery) == 4
    assert sum("--shared-frame-cache-perf06" in o for _,o in recovery) == 4
    assert sum("--retained-assets-perf06" in o and "--shared-frame-cache-perf06" in o
               for _,o in recovery) == 2
    assert sum("--xperf-shadow-normals" in o for _, o in matrix("f22")) == 8
    assert sum("--xperf-refresh-pair" in o for _, o in matrix("f22")) == 4
    assert sum("--verify-timing-effects" in o for _, o in matrix("f22")) == 6
    assert refresh_sequence(["NO_PENDING", "DEFERRED", "DEFERRED", "DEFERRED"], True, "DEFERRED")["observed"]
    assert not refresh_sequence(["NO_PENDING", "DEFERRED", "DEFERRED", "DEFERRED"], False, "DEFERRED")["observed"]
    assert not refresh_sequence(["DEFERRED", "NO_PENDING", "DEFERRED"], True, "DEFERRED")["observed"]
    assert refresh_sequence(["GEOMETRY", "DEFERRED", "GEOMETRY"], False)["observed"]
    assert refresh_sequence(["NO_PENDING", "SYNC_ONLY", "SYNC_ONLY", "SYNC_ONLY"], True)["observed"]
    assert not refresh_sequence(["SYNC_ONLY"] * 3, False, "GEOMETRY")["observed"]
    assert not refresh_sequence(["SYNC_ONLY"] * 3, False, "DEFERRED")["observed"]
    assert not refresh_sequence(["GEOMETRY", "DEFERRED", "GEOMETRY"], False, "GEOMETRY")["observed"]
    checks=[o for n,o in matrix("f21") if not n.startswith("verified_scale")]
    assert len(checks)==8 and sum("--keep-implicit-zero" in o for o in checks)==4
    assert sum("--xperf-rebuild-ccg" in o for o in checks)==4
    assert all(("--keep-ccg" in o) != ("--xperf-rebuild-ccg" in o) for o in checks)
    assert all("--verify-timing-effects" in o for n,o in matrix("f21") if n.startswith("verified_scale"))
    assert residual_summary({})["STAGED_roundtrip"]["status"]=="NOT_AVAILABLE"
    assert all("--reconstruction" not in o for _,o in matrix("scale"))
    assert all("--xperf-producer-census" in o for _,o in matrix("check"))
    log = ("[PERF06_F20_HYBRID] result=EXACT_PRECHECK_REPLAY samples=1000 "
           "dense_bytes=12000 hybrid_bytes=5000 dense_released=1 digest_match=1 "
           "adaptive=1 explicit_samples=20 live_stores=0 authority=0\n"
           "[PERF06_F20_HYBRID] result=SKIP_SCOPE authority=0\n")
    rows = parse_evidence(log)["PERF06_F20_HYBRID"]
    assert hybrid_state(rows,"adaptive") == "OBSERVED_EXACT_WITH_REFUSALS"
    assert hybrid_state(rows,"strict") == "FAIL_OR_INCOMPLETE"
    assert hybrid_state([], "adaptive") == "NOT_EXERCISED"
    assert hybrid_state(rows[1:], "adaptive") == "REFUSED_OR_SKIPPED"
    assert hybrid_state([{"result":"EXACT_PRECHECK_REPLAY"}],"adaptive") == "FAIL_OR_INCOMPLETE"
    print("F20 CAMPAIGN SELFTEST PASS")

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--self-test", action="store_true")
    p.add_argument("--analytic-first", action="store_true", help="Separate RC1 experimental analytic-first lane")
    p.add_argument("--blender", type=Path)
    p.add_argument("--binary-commit")
    p.add_argument("--root", type=Path)
    p.add_argument("--suite", choices=("all","check","scale","f21","f22","stable01","stable01-all","stable01-repair","stable01-rc0-probe","stable01-rc1-recovery","stable01-rc1b-audit","stable01-xperf-audit","stable01-rc2-shadow","stable01-word-operational","stable01-pbvh-operational","stable01-subdiv-operational","stable01-normals-operational","stable01-scratch-operational","stable01-compose-operational","stable01-assign-operational","stable01-tangent-operational","stable01-sparse-operational","stable01-page-operational","stable01-domain-operational"), default="all")
    p.add_argument("--repeats", type=int, default=11, choices=range(2,33))
    p.add_argument("--timeout", type=int, default=1800)
    args = p.parse_args()
    if args.self_test:
        self_test()
        return 0
    if args.analytic_first and args.suite != "stable01-rc1-recovery":
        p.error("--analytic-first requires stable01-rc1-recovery")
    if not args.blender or not args.root or not args.binary_commit:
        p.error("--blender, --root, --binary-commit required")
    exe = args.blender.resolve()
    head = git("rev-parse","HEAD")
    if args.binary_commit != head or not re.fullmatch(r"[a-f0-9]{40}",head):
        p.error("exact source HEAD SHA required")
    if git("status","--porcelain","--untracked-files=no"):
        p.error("tracked source is dirty")
    if subprocess.run(["git","-C",str(ROOT),"merge-base","--is-ancestor",FLOOR,head]).returncode:
        p.error("F20 source floor not present")
    if not exe.is_file():
        p.error("Blender executable not found")
    env = {k:v for k,v in os.environ.items() if not k.upper().startswith(
        ("BLENDER_","BSE_","T153","T13_","T15_","T12_","T09_","AUDIT17_"))}
    version = subprocess.check_output([str(exe),"--version"],env=env,text=True,
                                      errors="replace",timeout=60)
    match = re.search(r"build hash:\s*([0-9a-f]{7,40})\b",version,re.I)
    if not match or not head.startswith(match[1].lower()):
        p.error("Blender --version build hash does not match source HEAD")
    binary_sha = digest(exe)
    out = args.root.resolve()/time.strftime("PERF06_F20_NATIVE_%Y%m%d_%H%M%S")
    out.mkdir(parents=True,exist_ok=False)
    report = {"source_head":head,"binary_sha256":binary_sha,"blender":str(exe),
              "version":version,"suite":args.suite,"analytic_first":args.analytic_first,
              "production_authority":False,"cells":[]}
    write(out/"campaign.json",report)
    stable_origins = {}
    recovery_origins = {}
    for name,options in matrix(args.suite):
        cell = out/name
        cell.mkdir()
        cmd = [sys.executable,str(PILOT),"--blender",str(exe),"--binary-commit",head,
               "--root",str(cell),"--repeats",str(args.repeats),"--timeout",str(args.timeout),
               *options]
        stable_profile = None
        origin = None
        if name.startswith("stable_"):
            stable_profile = options[options.index("--stable-profile")+1]
            level = options[options.index("--level")+1]
            if stable_profile not in ("legacy", "word_off", "pbvh_off", "scratch_off", "compose_off", "assign_off", "tangent_off", "sparse_off", "page_off", "domain_off"):
                origin = stable_origins.get(level)
                if origin is None:
                    report["cells"].append(dict(cell=name, status="COMMON_FIXTURE_UNAVAILABLE"))
                    write(out/"campaign.json",report)
                    continue
                cmd += ["--stable-fixture-origin", str(origin)]
        recovery_key = None
        isolated = args.suite in ("stable01-rc1b-audit","stable01-xperf-audit","stable01-rc2-shadow")
        regional_requested = "--retained-assets-perf06" in options
        analytic_requested = ("--rc1-analytic-first" in options if isolated else
                              args.analytic_first and regional_requested)
        prefilter_requested = "--rc1-prefilter" in options if isolated else regional_requested
        census_requested = "--rc1-component-census" in options if isolated else regional_requested
        if analytic_requested and not isolated:
            cmd += ["--rc1-analytic-first"]
        if args.suite in ("stable01-rc1-recovery","stable01-rc1b-audit","stable01-xperf-audit","stable01-rc2-shadow"):
            recovery_key = name.split("_",1)[0]
            if not name.endswith("_full_direct"):
                origin = recovery_origins.get(recovery_key)
                if origin is None:
                    report["cells"].append(dict(cell=name,status="COMMON_FIXTURE_UNAVAILABLE"))
                    write(out/"campaign.json",report)
                    continue
                cmd += ["--stable-fixture-origin",str(origin)]
        print("F20 CELL",name,flush=True)
        started = time.monotonic()
        with (cell/"runner.log").open("w",encoding="utf-8") as log:
            code = subprocess.run(cmd,env=env,stdout=log,stderr=subprocess.STDOUT).returncode
        outputs = sorted(cell.glob("PERF01_LAYER_*"))
        row = {"cell":name,"exit":code,"elapsed_s":time.monotonic()-started,
               "command":cmd,"output_count":len(outputs)}
        if len(outputs)==1:
            run = outputs[0]
            row["output"] = str(run)
            identity = load(run/"identity.json") or {}
            row["identity_matches"] = (identity.get("source_head")==head and
                                       identity.get("binary_sha256")==binary_sha)
            results = load(run/"results.json")
            row["results_available"] = results is not None
            if name.startswith(("ordinary_","protected_")):
                reconstruction = load(run/"reconstruction.json") or {}
                canonical = load(run/"canonical_oracle_perf06.json") or {}
                row.update(hard_invariants=reconstruction.get("hard_invariants"),
                           numeric_acceptance=reconstruction.get("numeric_acceptance"),
                           canonical_result=canonical.get("result"))
                path = run/"STAGED_CHECK"/"stdout.log"
                staged_log = path.read_text(encoding="utf-8",errors="replace") if path.is_file() else ""
                evidence = parse_evidence(staged_log)
                mode=options[options.index("--xperf-normal-mode")+1]
                row["hybrid_state"] = hybrid_state(evidence["PERF06_F20_HYBRID"],mode)
                row["prepublication"] = evidence["STABLE01_S02_PREPUBLICATION"]
                row["corrected_preview"] = evidence["STABLE01_S02_CORRECTED"]
                row["correction_choices"] = evidence["STABLE01_S02_CORRECTIONS"]
                row["anchored_preview"] = evidence["STABLE01_S02_ANCHORED"]
                row["anchored_choices"] = evidence["STABLE01_S02_ANCHORED_COUNTS"]
                row["residual_iterations"] = evidence["STABLE01_S02_ITERATION"]
                row["selective_iterations"] = evidence["STABLE01_S02_SELECTIVE"]
                row["seam_scope"] = evidence["STABLE01_S02_SEAM_SCOPE"]
                row["seam_trial"] = evidence["STABLE01_S02_SEAM_TRIAL"]
                row["seam_solver"] = evidence["STABLE01_S02_SEAM_SOLVER"]
                row["seam_constraints"] = evidence["STABLE01_S02_SEAM_CONSTRAINT"]
                row["combined_solver"] = evidence["STABLE01_S02_COMBINED"]
                row["combined_metrics"] = evidence["STABLE01_S02_COMBINED_METRICS"]
                row["regional_baseline"] = evidence["STABLE01_S02_REGIONAL_BASELINE"]
                row["regional_work"] = evidence["STABLE01_S02_REGIONAL_WORK"]
                row["writer_closure"] = evidence["STABLE01_S02_WRITER_CLOSURE"]
                row["regional_perturbation"] = evidence["STABLE01_S02_REGIONAL_PERTURBATION"]
                row["shared_frames"] = evidence["STABLE01_S02_SHARED_FRAMES"]
                row["seam_group_trials"] = evidence["STABLE01_S02_GROUP_TRIAL"]
                row["analytic_response"] = evidence["STABLE01_S02_ANALYTIC_RESPONSE"]
                row["seam_group_union"] = evidence["STABLE01_S02_GROUP_UNION"]
                row["seam_group_union_metrics"] = evidence["STABLE01_S02_GROUP_UNION_METRICS"]
                row["publication_receipt_shadow"] = evidence["STABLE01_UNIFY03_RECEIPT"]
                row["adaptive_model"] = evidence["STABLE01_S02_ADAPTIVE_MODEL"]
                row["solver_work"] = evidence["STABLE01_S02_SOLVER_WORK"]
                row["regional_trial_prefilter"] = evidence["STABLE01_S02_REGIONAL_TRIAL"]
                row["analytic_first"] = evidence["STABLE01_S02_ANALYTIC_FIRST"]
                row["component_census"] = evidence["STABLE01_S02_COMPONENT_CENSUS"]
                if args.suite in ("stable01-rc1-recovery","stable01-rc1b-audit","stable01-xperf-audit","stable01-rc2-shadow"):
                    row["rc1_recovery"] = rc1_recovery_evidence(
                        evidence, "--retained-assets-perf06" in options,
                        "--shared-frame-cache-perf06" in options,
                        "--protected-fixture-perf06" in options, analytic_requested,
                        prefilter_requested, census_requested, "--rc2-coupled" in options)
                    row["rc1_ordered_trials"] = rc1_ordered_trial_evidence(staged_log)
                    row["fixture_sha256"] = identity.get("fixture_sha256")
                    row["fixture_hash_verified"] = (
                        bool(row["fixture_sha256"]) and (run/"factory_layer.blend").is_file() and
                        digest(run/"factory_layer.blend") == row["fixture_sha256"])
                    prepared = origin if origin is not None else run
                    prep_identity = load(prepared/"identity.json") or {}
                    prep_phase = prep_identity.get("fixture_prepare_phase")
                    prep_results = load(prepared/"results.json") or {}
                    prep_flags = (load(prepared/prep_phase/"flags.json")
                                  if prep_phase in ("GLOBAL_PREPARE","GLOBAL_PREPARE_RETRY1","GLOBAL_PREPARE_RETRY2") else None)
                    row["fixture_provenance_match"] = bool(
                        row["identity_matches"] and row["fixture_hash_verified"] and
                        identity.get("stable_fixture_policy") == "rc1-neutral-shared-v1" and
                        identity.get("fixture_origin") == ("VERIFIED_COPY" if origin is not None else "PREPARED_NEUTRAL") and
                        prep_identity.get("source_head") == head and prep_identity.get("binary_sha256") == binary_sha and
                        prep_identity.get("fixture_origin") == "PREPARED_NEUTRAL" and
                        prep_identity.get("fixture_sha256") == row["fixture_sha256"] and
                        prep_results.get(prep_phase,{}).get("result") == "COMPLETE_REVIEW_REQUIRED" and
                        isinstance(prep_flags,dict) and not any(k.upper().startswith("BLENDER_") for k in prep_flags) and
                        prep_flags.get("BSE_PERF06_PROTECTED_FIXTURE","0") == str(int(recovery_key=="protected")) and
                        prep_flags.get("BSE_PERF01_RECONSTRUCTION") == "1" and
                        (prepared/"factory_layer.blend").is_file() and
                        digest(prepared/"factory_layer.blend") == row["fixture_sha256"])
                    if origin is None and row["fixture_provenance_match"]:
                        recovery_origins[recovery_key] = run
                    actual_flags = load(run/"STAGED_CHECK"/"flags.json") or {}
                    frame = str(int("--shared-frame-cache-perf06" in options))
                    region = str(int("--retained-assets-perf06" in options))
                    row["rc1_flags_match"] = (actual_flags.get("BLENDER_SCULPT_FAST_TANGENT_SOLVE") == ("1" if isolated else frame) and
                        actual_flags.get("BLENDER_SCULPT_COMMIT_FRAME_CACHE") == frame and
                        actual_flags.get("BLENDER_MULTIRES_LAYER_RETAINED_ASSETS_PERF06") == region and
                        actual_flags.get("BLENDER_MULTIRES_LAYER_REGIONAL_TRIAL_PREFILTER_STABLE01") == str(int(prefilter_requested)) and
                        actual_flags.get("BLENDER_MULTIRES_LAYER_ANALYTIC_FIRST_STABLE01") == str(int(analytic_requested)) and
                        actual_flags.get("BLENDER_MULTIRES_LAYER_COMPONENT_CENSUS_STABLE01") == str(int(census_requested)) and
                        (not isolated or actual_flags.get("BLENDER_OPENSUBDIV_PREPARED_ASSETS_S02") == region) and
                        actual_flags.get("BLENDER_MULTIRES_LAYER_COUPLED_RC2A") == str(int("--rc2-coupled" in options)) and
                        actual_flags.get("BLENDER_MULTIRES_LAYER_RC2_CERTIFICATE_SHADOW") == str(int("--rc2-certificate-shadow" in options)) and
                        actual_flags.get("BLENDER_MULTIRES_LAYER_SPARSE_RC2C") == str(int("--rc2-sparse" in options)))
                    row["rc2c"] = rc2c_evidence(evidence,"--rc2-certificate-shadow" in options,"--rc2-sparse" in options)
                    row["rc2c_ordered_witness"] = rc2c_ordered_witness(staged_log,"--rc2-certificate-shadow" in options)
                    if (not row["rc2c_ordered_witness"]["complete"] or
                            row["rc2c_ordered_witness"]["matched"]!=row["rc2c"]["raw_rows"]):
                        row["rc2c"]["complete"]=False
                        row["rc2c"]["all_local_witnesses"]=False
                    row["rc2_shadow"] = rc2_shadow_evidence(evidence, "--rc2-coupled" in options,
                                                            "--rc2-certificate-shadow" in options)
                    row["rc2_ordered_acceptance"] = rc2_ordered_acceptance(staged_log,"--rc2-certificate-shadow" in options)
                    if (not row["rc2_ordered_acceptance"]["complete"] or
                            row["rc2_ordered_acceptance"]["matched"] != row["rc2_shadow"]["witness_rows"]):
                        row["rc2_shadow"]["complete"] = False
                    if args.suite == "stable01-xperf-audit":
                        from run_perf01_layer_pilot import xperf_probe_flags
                        xp_mode = options[options.index("--xperf-recovery-probe")+1]
                        row["xperf_recovery"] = xperf_recovery_evidence(staged_log,xp_mode)
                        row["xperf_flags_match"] = all(actual_flags.get(k)==v for k,v in xperf_probe_flags(xp_mode).items())
                row["residuals"]=residual_summary(reconstruction.get("comparisons",{}))
                row["persistence"]={k:v.get("result") for k,v in reconstruction.get("persistence",{}).items()}
                if args.suite == "stable01-rc2-shadow":
                    replay = load(run/"canonical_replay.json") or {}
                    row["rc2_reconstruction"] = {
                        route: {key: value.get(key) for key in
                                ("result","reconstruction_signature","support","repeat_payload_exact",
                                 "fine_payload_exact","saved_payload_exact","localization","commit_localization")}
                        for route,value in replay.get("routes",{}).items()
                    }
                row["refresh"]={}
                row["c02"]={}
                row["global_protection"]={}
                row["protected_repair"]={}
                for route in ("GLOBAL","STAGED","REJECT"):
                    logpath=run/(route+"_CHECK")/"stdout.log"
                    log=logpath.read_text(encoding="utf-8",errors="replace") if logpath.is_file() else ""
                    row["refresh"][route]=re.findall(r"\[LAYER_COMMIT_REFRESH\] request=(\w+)",log)
                    parsed = parse_evidence(log)
                    row["c02"][route]=parsed["PERF06_KEEP_IMPLICIT_ZERO"]
                    row["global_protection"][route]=parsed["PERF06_F22_GLOBAL_PROTECTION"]
                    row["protected_repair"][route]=parsed["STABLE01_S03_REPAIR"]
                if args.suite in ("f21", "f22", "stable01-all", "stable01-rc0-probe", "stable01-rc1-recovery", "stable01-rc1b-audit", "stable01-xperf-audit", "stable01-rc2-shadow"):
                    expected = (None if "--xperf-refresh-pair" in options else
                                "GEOMETRY" if "--xperf-rebuild-ccg" in options else "DEFERRED")
                    row["refresh_control"] = refresh_sequence(row["refresh"]["STAGED"],
                        "--protected-fixture-perf06" in options, expected)
                    row["refresh_control_observed"] = row["refresh_control"]["observed"]
                    # No inferred numerical acceptance from process exit or refresh evidence.
                if args.suite in ("f22", "stable01-all", "stable01-rc0-probe", "stable01-rc1-recovery", "stable01-rc1b-audit", "stable01-xperf-audit", "stable01-rc2-shadow"):
                    row["f22_observation"] = f22_observation(evidence, row["global_protection"],
                        "--protected-fixture-perf06" in options)
                if args.suite in ("stable01-rc0-probe","stable01-rc1b-audit","stable01-rc2-shadow"):
                    row["rc0_probe"] = rc0_probe_evidence(evidence, row["protected_repair"],
                        "--stable-protected-repair" in options)
                write(cell/"xperf_evidence.json",evidence)
            elif name.startswith("stable_"):
                profile = options[options.index("--stable-profile")+1]
                row["stable_profile"] = profile
                row["profile_identity_matches"] = identity.get("stable_profile") == profile
                row["fixture_sha256"] = identity.get("fixture_sha256")
                row["fixture_origin"] = identity.get("fixture_origin")
                prepared = run if origin is None else origin
                prep_identity = load(prepared/"identity.json") or {}
                prep_phase = prep_identity.get("fixture_prepare_phase")
                prep_results = load(prepared/"results.json") or {}
                row["fixture_provenance_match"] = (
                    bool(row["fixture_sha256"]) and
                    identity.get("stable_fixture_policy") == "neutral-shared-v1" and
                    prep_identity.get("fixture_origin") == "PREPARED_NEUTRAL" and
                    prep_phase in ("GLOBAL_PREPARE", "GLOBAL_PREPARE_RETRY1", "GLOBAL_PREPARE_RETRY2") and
                    prep_results.get(prep_phase, {}).get("result") == "COMPLETE_REVIEW_REQUIRED" and
                    row["fixture_sha256"] == prep_identity.get("fixture_sha256") and
                    row["fixture_origin"] == ("PREPARED_NEUTRAL" if origin is None else "VERIFIED_COPY") and
                    (run/"factory_layer.blend").is_file() and
                    digest(run/"factory_layer.blend") == row["fixture_sha256"] and
                    (prepared/"factory_layer.blend").is_file() and
                    digest(prepared/"factory_layer.blend") == row["fixture_sha256"])
                if profile in ("legacy", "word_off", "pbvh_off", "scratch_off", "compose_off", "assign_off", "tangent_off", "sparse_off", "page_off", "domain_off") and row["fixture_provenance_match"]:
                    stable_origins[level] = run
                row["timing_evidence"] = (results or {}).get("GLOBAL_TIMING", {})
                row["route_evidence"] = (results or {}).get("GLOBAL_CHECK", {}).get("route_evidence")
                flag_records = {}
                for phase in ("PREPARE", "CHECK", "TIMING", "REOPEN"):
                    flag_file = (prepared / prep_phase / "flags.json"
                                 if phase == "PREPARE" and prep_phase in
                                 ("GLOBAL_PREPARE", "GLOBAL_PREPARE_RETRY1", "GLOBAL_PREPARE_RETRY2")
                                 else run / ("GLOBAL_" + phase) / "flags.json")
                    actual = load(flag_file)
                    if actual is not None:
                        flag_records[phase] = {k:v for k,v in actual.items() if k.startswith("BLENDER_")}
                from run_perf01_layer_pilot import stable_profile_flags
                expected = {phase: {k:v for k,v in stable_profile_flags(
                    {}, profile, phase, "--reconstruction" in options).items() if k.startswith("BLENDER_")}
                    for phase in ("PREPARE", "CHECK", "TIMING", "REOPEN")}
                required = ("PREPARE", "CHECK", "TIMING", "REOPEN") if "--reconstruction" in options else ("PREPARE", "CHECK", "TIMING")
                row["profile_flags"] = flag_records
                row["profile_flags_match"] = all(flag_records.get(p) == expected[p] for p in required)
                if profile in ("word_off", "word_default", "pbvh_off", "pbvh_default"):
                    check_log = run/"GLOBAL_CHECK"/"stdout.log"
                    log = check_log.read_text(encoding="utf-8", errors="replace") if check_log.is_file() else ""
                    # Explicit-off emits no marker. Default needs positive native exercise.
                    mode = profile.split("_")[0] if profile.endswith("_default") else "control"
                    xp = xperf_recovery_evidence(log, mode)
                    row["operational_check"] = xp
                    row["operational_check_valid"] = check_log.is_file() and xp["complete"] and xp["requested_exercised"]
                if profile in ("scratch_off", "scratch_default"):
                    check_log = run/"GLOBAL_CHECK"/"stdout.log"
                    log = check_log.read_text(encoding="utf-8", errors="replace") if check_log.is_file() else ""
                    receipts = re.findall(r"\[STABLE01_SCRATCH_RESHAPE\] route=(\S+) result=(\S+) level=(\d+) top=(\d+) samples=(\d+)", log)
                    expected_route = "NO_SNAPSHOT" if profile == "scratch_default" else "LEGACY"
                    row["operational_check"] = receipts
                    row["operational_check_valid"] = len(receipts) >= 3 and all(
                        route == expected_route and result == "OK" and int(level) == int(top) and int(samples) > 0
                        for route, result, level, top, samples in receipts)
                if profile in ("compose_off", "compose_default"):
                    check_log = run/"GLOBAL_CHECK"/"stdout.log"
                    log = check_log.read_text(encoding="utf-8", errors="replace") if check_log.is_file() else ""
                    receipts = re.findall(r"\[LAYER_COMMIT_REFERENCE\] mode=(\S+) reshape=(\d+) top=(\d+) live=(\d+) skipped_samples=(\d+)", log)
                    expected_route = "SKIP_EQUAL_LEVEL" if profile == "compose_default" else "COMPOSE"
                    row["operational_check"] = receipts
                    row["operational_check_valid"] = len(receipts) >= 3 and all(
                        route == expected_route and int(level) == int(top) and live == "0"
                        for route, level, top, live, skipped in receipts)
                    if profile == "compose_default":
                        row["operational_check_valid"] &= sum(int(r[4]) for r in receipts) > 0
                if profile in ("assign_off", "assign_default"):
                    check_log = run/"GLOBAL_CHECK"/"stdout.log"
                    log = check_log.read_text(encoding="utf-8", errors="replace") if check_log.is_file() else ""
                    receipts = re.findall(r"\[STABLE01_DIRECT_ASSIGN\] route=(\S+) result=(\S+) samples=(\d+)", log)
                    expected_route = "DIRECT" if profile == "assign_default" else "LEGACY"
                    row["operational_check"] = receipts
                    row["operational_check_valid"] = len(receipts) >= 3 and all(
                        route == expected_route and result == "OK" and int(samples) > 0
                        for route, result, samples in receipts)
                if profile in ("tangent_off", "tangent_default", "sparse_off", "sparse_default"):
                    check_log = run/"GLOBAL_CHECK"/"stdout.log"
                    log = check_log.read_text(encoding="utf-8", errors="replace") if check_log.is_file() else ""
                    if profile.startswith("tangent_"):
                        receipts = re.findall(r"\[STABLE01_DIRECT_TANGENT\] route=(\S+) samples=(\d+)", log)
                        expected_route = "DIRECT" if profile == "tangent_default" else "LEGACY"
                        valid = len(receipts) >= 3 and all(route == expected_route and int(samples) > 0 for route, samples in receipts)
                    else:
                        receipts = re.findall(r"\[PERF06_KEEP_IMPLICIT_ZERO\] grids=(\d+) authority=0", log)
                        valid = (len(receipts) >= 3 and sum(map(int, receipts)) > 0) if profile == "sparse_default" else not receipts
                    row["operational_check"] = receipts
                    row["operational_check_valid"] = check_log.is_file() and valid
                if profile in ("page_off", "page_default"):
                    check_log = run/"GLOBAL_CHECK"/"stdout.log"
                    log = check_log.read_text(encoding="utf-8", errors="replace") if check_log.is_file() else ""
                    receipts = re.findall(r"\[STABLE01_RETAIN_EXACT_PAGES\] route=(\S+) retained=(\d+) grids=(\d+) bytes=(\d+) authority=0", log)
                    expected = "COMPARE" if profile == "page_default" else "LEGACY"
                    valid = len(receipts) >= 3 and all(
                        route == expected and 0 <= int(retained) <= int(grids) and int(grids) > 0
                        and (int(retained) > 0) == (int(size) > 0)
                        for route, retained, grids, size in receipts)
                    total = sum(int(r[1]) for r in receipts)
                    row["operational_check"] = receipts
                    row["operational_check_valid"] = check_log.is_file() and valid and (
                        total > 0 if profile == "page_default" else total == 0)
                    row["retained_payload_bytes_across_commits"] = sum(int(r[3]) for r in receipts)
                if profile in ("domain_off", "domain_default"):
                    check_log = run/"GLOBAL_CHECK"/"stdout.log"
                    log = check_log.read_text(encoding="utf-8", errors="replace") if check_log.is_file() else ""
                    domain_lines = [line for line in log.splitlines() if "[STABLE01_REGIONAL_DOMAIN]" in line]
                    observations = regional_domain_evidence(domain_lines)
                    row["regional_domain"] = observations
                    row["operational_check_valid"] = check_log.is_file() and (
                        len(observations) == 3 and all(x["measured"] for x in observations)
                        if profile == "domain_default" else not domain_lines)
                    row["regional_domain_exact"] = profile == "domain_default" and bool(observations) and all(x["exact"] for x in observations)
                    row["production_authority"] = False
                if "--reconstruction" in options:
                    reconstruction = load(run/"reconstruction.json") or {}
                    row["layer_grid_audit"] = load(run/"layer_grid_audit.json") or {}
                    if profile in ("scratch_default", "compose_default"):
                        row["layer_load_ab"] = load(run/"layer_load_ab.json") or {}
                    row["hard_invariants"] = reconstruction.get("hard_invariants")
                    row["numeric_acceptance"] = reconstruction.get("numeric_acceptance")
                    row["residuals"] = reconstruction.get("comparisons", {})
                    row["persistence"] = reconstruction.get("persistence", {})
            elif name.startswith(("subdiv_operational_", "normals_operational_")):
                row["subdiv_operational"] = load(run/"subdiv_comparison.json") or {}
                row["subdiv_timing"] = {route: (results or {}).get(route+"_SUBDIV_TIMING", {})
                                         for route in ("SCALAR", "SCALAR_ASSETS_DEFAULT", "SCALAR_ROWS_DEFAULT",
                                                       "SCALAR_GRAIN_DEFAULT", "SCALAR_NORMALS_DEFAULT")
                                         if route+"_SUBDIV_TIMING" in (results or {})}
            elif name.startswith("verified_scale") and results is not None:
                row["timing_evidence"] = {route: {k: results.get(route+"_TIMING", {}).get(k)
                    for k in ("result", "timing", "completed_steps", "requested_steps", "timing_complete",
                              "per_stroke_effect_verified", "timing_path", "failed_stroke", "native_error")}
                    for route in ("GLOBAL", "STAGED")}
            # Existing pilot owns timing extraction and integrity semantics.
            # Do not label exit 2 or absent evidence PASS.
            row["status"] = ("COMPLETE_REVIEW_REQUIRED" if code==0 and row["identity_matches"]
                             and row["results_available"] else "FAIL_OR_REVIEW_REQUIRED")
            if name.startswith("stable_") and not (
                row.get("profile_identity_matches") and row.get("profile_flags_match") and
                row.get("fixture_provenance_match") and
                row.get("timing_evidence", {}).get("per_stroke_effect_verified") is True):
                row["status"] = "STABLE_PROFILE_INCOMPLETE"
            if name.startswith(("subdiv_operational_", "normals_operational_")) and not (
                row.get("subdiv_operational", {}).get("result") == "REVIEW_REQUIRED" and
                row.get("subdiv_operational", {}).get("operational_flags_match") is True):
                row["status"] = "SUBDIV_OPERATIONAL_INCOMPLETE"
            if row.get("operational_check_valid") is False:
                row["status"] = "OPERATIONAL_CHECK_NOT_EXERCISED_OR_INCOMPLETE"
            if row.get("refresh_control_observed") is False:
                row["status"]="REFRESH_CONTROL_NOT_EXERCISED"
            elif row.get("f22_observation", {}).get("complete") is False:
                row["status"]="F22_OBSERVATION_INCOMPLETE"
            if row.get("rc0_probe", {}).get("complete") is False:
                row["status"]="RC0_PROBE_INCOMPLETE"
            if recovery_key is not None and not (row.get("fixture_provenance_match") and row.get("rc1_flags_match")):
                row["status"]="RC1_CONTROL_INCOMPLETE"
            elif row.get("rc1_ordered_trials", {}).get("complete") is False:
                row["status"]="RC1_TRIAL_ACCOUNTING_INCOMPLETE"
            elif row.get("rc1_recovery", {}).get("complete") is False:
                row["status"]="RC1_RECOVERY_INCOMPLETE"
            elif row.get("rc1_recovery", {}).get("requested_exercised") is False:
                row["status"]="RC1_FEATURE_NOT_EXERCISED"
            if recovery_key is not None:
                shadow = row.get("rc2_shadow",{})
                if not shadow.get("complete") or shadow.get("mismatched_witnesses",0):
                    row["status"]="RC2_SHADOW_INCOMPLETE_OR_MISMATCH"
                elif not shadow.get("requested_exercised"):
                    row["status"]="RC2_FEATURE_NOT_EXERCISED"
                cproof = row.get("rc2c",{})
                if not cproof.get("complete") or cproof.get("raw_mismatches",0):
                    row["status"]="RC2C_EVIDENCE_INCOMPLETE_OR_MISMATCH"
                elif not cproof.get("requested_exercised"):
                    row["status"]="RC2C_FEATURE_NOT_EXERCISED"
                if args.suite == "stable01-rc2-shadow" and (set(row.get("rc2_reconstruction",{})) != {"GLOBAL","STAGED","REJECT"} or any(not v.get("reconstruction_signature") or
                        (not (v.get("localization") or {}).get("observation_complete") or
                          not (v.get("commit_localization") or {}).get("observation_complete"))
                        for v in row["rc2_reconstruction"].values())):
                    row["status"]="RC2_RECONSTRUCTION_EVIDENCE_INCOMPLETE"
            if args.suite == "stable01-xperf-audit":
                if not row.get("xperf_flags_match") or not row.get("xperf_recovery",{}).get("complete"):
                    row["status"]="XPERF_CONTROL_OR_EVIDENCE_INCOMPLETE"
                elif not row["xperf_recovery"]["requested_exercised"]:
                    row["status"]="XPERF_FEATURE_NOT_EXERCISED"
        else:
            row["status"] = "INCOMPLETE"
        report["cells"].append(row)
        write(out/"campaign.json",report)
        # Fail closed if executable or tracked source changed mid-campaign.
        if digest(exe)!=binary_sha or git("rev-parse","HEAD")!=head or git(
                "status","--porcelain","--untracked-files=no"):
            report["aborted"]="binary or source changed"
            write(out/"campaign.json",report)
            return 2
    if args.suite in ("stable01-rc1-recovery","stable01-rc1b-audit","stable01-xperf-audit","stable01-rc2-shadow"):
        report["fixture_pairing"] = {}
        for prefix in ("ordinary_", "protected_"):
            cells = [c for c in report["cells"] if c["cell"].startswith(prefix)]
            hashes = {c.get("fixture_sha256") for c in cells}
            expected_cells = sum(n.startswith(prefix) for n,_ in matrix(args.suite))
            matched = (len(cells) == expected_cells and len(hashes) == 1 and
                       all(c.get("fixture_hash_verified") and c.get("fixture_provenance_match") for c in cells))
            report["fixture_pairing"][prefix.rstrip("_")] = dict(
                byte_identical=bool(matched), hashes=sorted(h for h in hashes if h),
                cells=len(cells), production_authority=False)
        # RC1 diagnostics do not imply a paired timing benchmark.
        report["paired_timing_authorized"] = False
        if args.suite in ("stable01-rc1b-audit","stable01-rc2-shadow"):
            report["paired_diagnostic_review"] = rc1b_pairwise_review(report["cells"],
                rc2=args.suite=="stable01-rc2-shadow")
        write(out/"campaign.json",report)
        if not all(x["byte_identical"] for x in report["fixture_pairing"].values()):
            return 2
    if args.suite in ("stable01-word-operational", "stable01-pbvh-operational", "stable01-scratch-operational", "stable01-compose-operational", "stable01-assign-operational", "stable01-tangent-operational", "stable01-sparse-operational", "stable01-page-operational", "stable01-domain-operational"):
        feature = args.suite.split("-")[1]
        key = feature + "_operational_review"
        report[key] = word_operational_review(report["cells"], args.repeats, feature)
        if feature == "domain":
            report["paired_timing_authorized"] = False
            report["regional_publication_authorized"] = False
            report["regional_domain_exact"] = all(
                row.get("regional_domain_exact") is True for row in report["cells"]
                if row.get("stable_profile") == "domain_default") and sum(
                row.get("stable_profile") == "domain_default" for row in report["cells"]) == 4
        write(out/"campaign.json",report)
        if not all(v["matched"] for v in report[key].values()):
            return 2
    print("F20 REPORT:",out,flush=True)
    return 0 if all(c["status"]=="COMPLETE_REVIEW_REQUIRED" for c in report["cells"]) else 2

if __name__ == "__main__":
    raise SystemExit(main())
