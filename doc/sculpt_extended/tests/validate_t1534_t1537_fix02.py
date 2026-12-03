#!/usr/bin/env python3
"""Independent FIX02 gates. Diagnostics only; no production/release authority."""
import argparse
import collections
import json
import math
import re
import statistics
import sys
import unittest
from pathlib import Path
from validate_t1534_t1537_campaign import (
    read_json, require, same_fields, parse_routes, check_routes,
    check_fix01_workload, percentile95)

NATIVE = "59c39fb26c8d3f5d83ccc61ecba46dc0692de397"
BINARY = "48B6BFEAE321A689E91C1F05BB55EA94F136DD015F687AB9C753CB20AC5DF59D"
FIXTURE = "7DB6B2DF0198F418BB0568BCE3272B220859A28D569F585A6939D21AA3886FD4"
MODULES = ("core", "mask", "hide", "combined", "transaction", "persistence", "bench")
PAIRS = {
    "core": ("CORE_OFF", "CORE_VERIFY"),
    "mask": ("MASK_OFF", "MASK_VERIFY"),
    "hide": ("HIDE_OFF", "HIDE_VERIFY"),
    "combined": ("COMBINED_OFF", "COMBINED_VERIFY"),
    "persistence": ("PERSIST_OFF", "PERSIST_VERIFY"),
    "bench": ("BENCH_FULL", "BENCH_REGION"),
    "repro": ("REPRO_OFF", "REPRO_VERIFY"),
}

def labels_for(module):
    pilot = ["J01A", "J01B", "J01C"]
    if module == "repro":
        return labels_for("core") + ["J08", "J08B", "J09", "J09B"]
    if module == "core":
        return pilot + ["J02", "J03", "J04", "J05", "J06_OFF", "J06",
                        "J06_ALT_OFF", "J06_ALT", "J07A", "J07B"]
    if module in ("mask", "hide", "combined"):
        return pilot + ["FIX02_PROTECT_%02d" % i for i in range(3)]
    if module == "persistence":
        return pilot + ["T1536_UNDO"] + ["T1536_CUM_%02d" % i for i in range(4)]
    if module == "bench":
        return pilot + ["FIX02_BENCH_%02d" % i for i in range(6)]
    return pilot

def check_labels(module, followup, routes, mode):
    records = followup["records"]
    expected = labels_for(module)
    require(followup.get("fix02_module") == module, "wrong FIX02 module")
    require([x["label"] for x in records] == expected, "missing or reordered workload labels")
    check_fix01_workload(followup, routes, mode, False)
    by_label = collections.defaultdict(list)
    for route in routes:
        if route["label"]:
            by_label[route["label"]].append(route)
    require(set(by_label) == set(expected), "unbound or missing labeled routes")
    require(all(len(by_label[k]) == 1 for k in expected), "ambiguous publication route")
    selected = {k: by_label[k][0]["route"]["result"] for k in expected}
    by_record = {x["label"]:x for x in records}
    if module == "core":
        for k in ("J06", "J06_ALT"):
            require(by_record[k]["symmetry_x"], k + ": symmetry disabled")
        if mode == "verify":
            for k in ("J06", "J06_ALT", "J07A", "J07B"):
                require(selected[k] == "REGIONAL", k + ": no regional evidence")
    if module in ("mask", "hide", "combined"):
        for k in expected[-3:]:
            record = by_record[k]
            require(record["mask_nonzero"] == (module in ("mask", "combined")),
                    k + ": mask state incorrect")
            require((record["hidden_samples"] > 0) == (module in ("hide", "combined")),
                    k + ": visibility state incorrect")
        if mode == "verify":
            require(any(selected[k] == "REGIONAL" for k in expected[-3:]),
                    "protected module did not publish regionally")
    if module == "persistence":
        require(selected["T1536_UNDO"] == ("REGIONAL" if mode == "verify" else "GLOBAL"),
                "Undo seed not published on required route")
        if mode == "verify":
            require(sum(selected[k] == "REGIONAL" for k in expected[-4:]) >= 2,
                    "insufficient cumulative regional publications")
    return selected

def check_dabs(followup, trace):
    """Native DAB entry is stronger than Python ray hit, not a factor oracle."""
    lookup = collections.defaultdict(list)
    for row in trace:
        lookup[(row["label"], row["attempt"])].append(row)
    result = {"attempts":0, "native_dab_entries":0, "no_effect_with_dabs":0,
              "no_effect_without_dabs":0}
    for record in followup["records"]:
        for i, attempt in enumerate(record["stroke_attempts"]):
            rows = lookup.pop((record["label"], i), [])
            require(bool(rows), "missing native dab interval for " + record["label"])
            counts = [row["native_dabs"] for row in rows]
            require(all(isinstance(x, int) and x >= 0 for x in counts), "invalid native dab count")
            count = sum(counts)
            result["attempts"] += 1
            result["native_dab_entries"] += count
            if attempt["geometry_changed"]:
                require(count > 0, "effective stroke has no native dab evidence")
            else:
                result["no_effect_with_dabs" if count else "no_effect_without_dabs"] += 1
    require(not lookup, "unassociated native dab intervals")
    return result

def check_boundaries(lines):
    opened = None
    seen = set()
    for line in lines:
        if line.startswith("T15_FOLLOWUP_PUBLISH_BEGIN "):
            label = line.split()[-1]
            require(opened is None and label not in seen, "nested/repeated publication boundary")
            opened = label
        elif line.startswith("T15_FOLLOWUP_PUBLISH_END "):
            label = line.split()[-1]
            require(opened == label, "mismatched publication boundary")
            seen.add(label)
            opened = None
    require(opened is None, "unfinished publication boundary")
    return seen

def check_independent_windows(lines, routes):
    # The writer's COVERED claim alone is not independent proof. Bind each
    # positive route to the preceding exact net-coordinate scan in its window.
    last = None
    used = set()
    for line in lines:
        if "[T15_JOURNAL_COVERAGE]" in line:
            last = dict(re.findall(r"([a-z_]+)=([^\s]+)", line))
        elif "[T1534_COVERAGE]" in line:
            claim = dict(re.findall(r"([a-z_]+)=([^\s]+)", line))
            require(last and claim.get("window") == last.get("window") and
                    claim.get("changed_samples") == last.get("changed_samples") and
                    last.get("status") == "1" and last.get("sample_checked") == "1" and
                    last.get("coords_pending") == "1" and last.get("samples") == "25958400" and
                    int(last.get("changed_samples",0)) > 0 and
                    all(last.get(k) == "0" for k in ("missing_grids","missing_pbvh",
                        "missing_samples","outside_pbvh","nonfinite")),
                    "regional coverage claim lacks same-window independent scan")
            window = claim["window"]
            require(window not in used, "reused regional coverage window")
            used.add(window)
            last = None
    require(len(used) == sum(r["route"]["result"] == "REGIONAL" for r in routes),
            "coverage claim/committed route count differs")
    return len(used)

def run(root, identity, status, name, module, mode):
    phase = status.get(name, {})
    require(phase.get("status") == "COMPLETED" and phase.get("module") == module,
            name + ": phase incomplete/failed")
    require(phase.get("mode") == {"full":"OFF","verify":"VERIFY","rollback":"ROLLBACK","bench":"BENCH"}[mode],
            name + ": phase mode mismatch")
    folder = root / name
    binary = read_json(folder / "binary.json")
    provenance = read_json(folder / "source_provenance.json")
    require(binary["Hash"].upper() == identity["binary_sha256"].upper(), name + ": binary mismatch")
    require(provenance["source_head"] == identity["source_head"] and
            not provenance["tracked_changes"] and
            provenance["script_sha256"].upper() == identity["probe_sha256"].upper(),
            name + ": probe provenance mismatch")
    lines = (folder / "dense.stdout.log").read_text(encoding="utf-8-sig",errors="replace").splitlines()
    require(any("V17_DENSE_MASK_HIDE_PASS" in l for l in lines) and
            any("T15_FOLLOWUP_COMPLETE" in l for l in lines) and
            any("T151_CLEAN_REJECTION_PASS" in l for l in lines), name + ": incomplete native smoke")
    followup = read_json(folder / "t15_followup.json")
    require(check_boundaries(lines) == set(labels_for(module)), "publication boundaries incomplete")
    routes, errors = parse_routes(lines)
    counts = check_routes(routes, errors, mode)
    counts["independent_windows"] = check_independent_windows(lines, routes)
    selected = check_labels(module, followup, routes, mode)
    report = read_json(folder / "dense_report.json")
    require(report["build_hash"] == followup["build_hash"], "inconsistent runtime identity")
    result = {"counts":counts, "labels":selected, "routes":routes,
              "report":report, "followup":followup}
    if module != "bench":
        result["dabs"] = check_dabs(followup, read_json(folder / "fix02_dabs.json"))
    if module == "persistence":
        for marker in ("T1536_UNDO_REDO_PASS","T1536_CUMULATIVE_PASS","T1536_EXPORT_COMPLETE"):
            require(any(marker in l for l in lines), name + ": missing " + marker)
        state = report["state"]
        same_fields(state["T1536_UNDO_BEFORE"],state["T1536_UNDONE"],name + " Undo")
        same_fields(state["T1536_UNDO_PUBLISHED"],state["T1536_REDONE"],name + " Redo")
        export = read_json(folder / "t1536_export.json")
        require(export["build_hash"] == report["build_hash"] and
                not any(export["differences"].values()), name + ": save changed state")
        reopened = root / (name + "_REOPEN")
        meta = read_json(reopened / "identity.json")
        require(meta["binary_sha256"].upper() == BINARY, "reopen binary mismatch")
        saved = read_json(reopened / "t1536_reopen.json")
        log = (reopened / "dense.stdout.log").read_text(encoding="utf-8-sig",errors="replace")
        require(saved["nongeometry_match"] and "T1536_REOPEN_COMPLETE" in log,
                name + ": reopen evidence incomplete")
        result["reopened"] = read_json(reopened / "T1536_REOPEN_HR.json")
    return result

def compare(full, regional, module):
    a,b = full["report"],regional["report"]
    for k in ("build_hash","resolution","gpu_identity"):
        require(a[k] == b[k], module + ": execution context differs: " + k)
    records = full["followup"]["records"]
    require(records == regional["followup"]["records"], module + ": effective stroke history differs")
    for record in records:
        for suffix in ("_BEFORE","_EDITED","_PUBLISHED"):
            key = record["label"] + suffix
            same_fields(a["state"][key],b["state"][key],module + " " + key)
    if module == "persistence":
        same_fields(full["reopened"],regional["reopened"],"reopened global/regional")
    if module != "bench":
        require(full["dabs"] == regional["dabs"], module + ": native dab aggregates differ")

def benchmark(full, regional):
    # Compare identical evaluated input/output before any timing claim.
    compare(full, regional, "bench")
    a = {r["label"]:r for r in full["routes"] if r["label"]}
    b = {r["label"]:r for r in regional["routes"] if r["label"]}
    pairs, all_a, all_b = [],[],[]
    for label in labels_for("bench"):
        x = full["report"]["timings_ms"][label+"_publish"]
        y = regional["report"]["timings_ms"][label+"_publish"]
        require(all(math.isfinite(v) and v > 0 for v in (x,y)), "invalid operator timing")
        all_a.append(x); all_b.append(y)
        left,right = a[label],b[label]
        if right["route"]["result"] != "REGIONAL" or right["route"]["oracle"] != "0":
            continue
        pairs.append(dict(label=label,grids=int(right["route"]["grids"]),
                          full_operator_ms=x, regional_operator_ms=y,
                          full_flush_ms=float(left["timing"]["flush_ms"]),
                          regional_flush_ms=float(right["timing"]["flush_ms"]),
                          regional_copy_ms=float(right["timing"]["copy_ms"])))
    require(len(pairs) >= 3, "fewer than three matched fast regional intervals")
    def stats(x,y):
        require(all(math.isfinite(v) and v > 0 for v in x+y), "invalid timing")
        return dict(n=len(x),full_p50_ms=statistics.median(x),
                    regional_p50_ms=statistics.median(y),full_p95_ms=percentile95(x),
                    regional_p95_ms=percentile95(y),total_speedup=sum(x)/sum(y))
    return dict(pairs=pairs,
                flush=stats([p["full_flush_ms"] for p in pairs],[p["regional_flush_ms"] for p in pairs]),
                operator=stats([p["full_operator_ms"] for p in pairs],[p["regional_operator_ms"] for p in pairs]),
                all_publish=stats(all_a,all_b), production_authority=False,
                note="Single workload per route; diagnostic only. No local protection factor proof.")

def summarize(result):
    return {k:result[k] for k in ("counts","labels","dabs") if k in result}

def partial_diagnostics(root, name):
    """Report partial observations, never use them as a completed gate."""
    folder = root / name
    result = {}
    try:
        traces = read_json(folder / "fix02_dabs.json")
        groups = collections.defaultdict(list)
        for row in traces:
            groups[(row["label"],row["attempt"])].append(row)
        attempts = []
        for (label, i), rows in groups.items():
            entry = dict(label=label, attempt=i,
                         native_dab_entries=sum(row["native_dabs"] for row in rows),
                         cache_inits=sum(row["cache_init"] for row in rows))
            before = folder / (label+"_BEFORE_HR.json")
            after = folder / (label+"_ATTEMPT_%02d_HR.json" % i)
            if before.is_file() and after.is_file():
                a,b = read_json(before),read_json(after)
                entry["geometry_changed"] = a["positions_hash"] != b["positions_hash"]
            attempts.append(entry)
        result["attempts"] = attempts
    except (OSError,ValueError,TypeError,KeyError):
        pass
    return result

def audit(root):
    identity = read_json(root / "identity.json")
    require(identity.get("fix02") and identity["binary_source_head"] == NATIVE and
            identity["binary_sha256"].upper() == BINARY and identity["fixture_sha256"].upper() == FIXTURE,
            "wrong FIX02 identity")
    status = read_json(root / "phase_status.json")
    output = {"result":"INCOMPLETE_OR_FAILED", "production_authority":False,
              "modules":{}, "limitations":["native DAB entry is not factor/translation proof",
              "global protection hashes are not protected-sample geometry proof",
              "symmetry flag is not reflected-dab coverage",
              "post-copy evaluator transaction and exhaustive writer census remain open"]}
    requested = tuple(dict.fromkeys(identity.get("modules", MODULES)))
    require(all(m in MODULES or m == "repro" for m in requested), "unknown requested module")
    for module in MODULES + (("repro",) if "repro" in requested else ()):
        item = {"result":"NOT_RUN","phases":{}}
        output["modules"][module] = item
        names = ("ROLLBACK",) if module == "transaction" else PAIRS[module]
        if not any(n in status for n in names):
            continue
        results = {}
        for i,name in enumerate(names):
            try:
                mode = "rollback" if module == "transaction" else (
                    "full" if i == 0 else "bench" if module == "bench" else "verify")
                results[name] = run(root, identity, status, name, module, mode)
                item["phases"][name] = {"result":"PASS",**summarize(results[name])}
            except (OSError,ValueError,TypeError,KeyError,IndexError) as exc:
                item["phases"][name] = {"result":"FAIL_OR_INCOMPLETE","error":str(exc),
                                        "partial":partial_diagnostics(root,name)}
        if len(results) != len(names):
            item["result"] = "FAIL_OR_INCOMPLETE"
            continue
        try:
            if module == "bench":
                item["benchmark"] = benchmark(results[names[0]],results[names[1]])
            elif module != "transaction":
                compare(results[names[0]],results[names[1]],module)
            item["result"] = "PASS_DIAGNOSTIC"
        except (ValueError,TypeError,KeyError,IndexError) as exc:
            item["result"] = "FAIL_OR_INCOMPLETE"; item["error"] = str(exc)
    if all(x["result"] == "PASS_DIAGNOSTIC" for x in output["modules"].values()):
        output["result"] = "PASS_FIX02_DIAGNOSTIC"
    elif requested and all(output["modules"][m]["result"] == "PASS_DIAGNOSTIC" for m in requested):
        output["result"] = "PASS_SELECTED_MODULES_DIAGNOSTIC"
    return output

class Tests(unittest.TestCase):
    def test_independent_window(self):
        scan = ("[T15_JOURNAL_COVERAGE] window=7 status=1 sample_checked=1 "
                "coords_pending=1 samples=25958400 changed_samples=3 missing_grids=0 "
                "missing_pbvh=0 missing_samples=0 outside_pbvh=0 nonfinite=0")
        claim = "[T1534_COVERAGE] result=COVERED window=7 changed_samples=3 grids=2"
        route = [{"route":{"result":"REGIONAL"}}]
        self.assertEqual(check_independent_windows([scan,claim],route),1)
        with self.assertRaises(ValueError):
            check_independent_windows([scan.replace("window=7","window=8"),claim],route)
        with self.assertRaises(ValueError):
            check_independent_windows([scan.replace("missing_samples=0","missing_samples=1"),claim],route)
    def test_bounds(self):
        self.assertEqual(check_boundaries(["T15_FOLLOWUP_PUBLISH_BEGIN A",
                         "T15_FOLLOWUP_PUBLISH_END A"]), {"A"})
        with self.assertRaises(ValueError):
            check_boundaries(["T15_FOLLOWUP_PUBLISH_BEGIN A","T15_FOLLOWUP_PUBLISH_END B"])
    def test_dabs(self):
        f={"records":[{"label":"A","stroke_attempts":[{"geometry_changed":False},
                                                        {"geometry_changed":True}]}]}
        rows=[{"label":"A","attempt":0,"native_dabs":3},{"label":"A","attempt":1,"native_dabs":12}]
        self.assertEqual(check_dabs(f,rows)["no_effect_with_dabs"],1)
        rows[1]["native_dabs"]=0
        with self.assertRaises(ValueError):
            check_dabs(f,rows)
    def test_missing_dab(self):
        f={"records":[{"label":"A","stroke_attempts":[{"geometry_changed":False}]}]}
        with self.assertRaises(ValueError):
            check_dabs(f,[])
    def test_missing_labels(self):
        with self.assertRaises(ValueError):
            check_labels("core",{"records":[],"fix02_module":"core"},[],"verify")
    def test_protection_requires_region(self):
        labels=labels_for("mask")
        records=[dict(label=k,geometry_changed=True,stroke_attempts=[dict(
            geometry_changed=True,ray_path_hit=True)],edit_other_domains=[],
            publish_changed_fields=[],same_view=True,mask_nonzero=k.startswith("FIX02"),
            hidden_samples=0) for k in labels]
        routes=[dict(label=k,route={"result":"GLOBAL"}) for k in labels]
        with self.assertRaises(ValueError):
            check_labels("mask",{"records":records,"fix02_module":"mask"},routes,"verify")
        routes[-1]["route"]["result"]="REGIONAL"
        self.assertEqual(check_labels("mask",{"records":records,"fix02_module":"mask"},routes,"verify")[labels[-1]],"REGIONAL")

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("campaign",nargs="?",type=Path)
    parser.add_argument("--output",type=Path)
    parser.add_argument("--self-test",action="store_true")
    args=parser.parse_args()
    if args.self_test:
        return 0 if unittest.TextTestRunner(verbosity=2).run(
            unittest.defaultTestLoader.loadTestsFromTestCase(Tests)).wasSuccessful() else 1
    if not args.campaign:
        parser.error("campaign required")
    try:
        result=audit(args.campaign)
    except (OSError,ValueError,TypeError,KeyError,IndexError) as exc:
        result={"result":"INCOMPLETE_OR_FAILED","production_authority":False,"error":str(exc)}
    output=json.dumps(result,indent=2)
    if args.output:
        args.output.write_text(output+"\n",encoding="utf-8")
    print(output)
    return 0 if result["result"] in ("PASS_FIX02_DIAGNOSTIC","PASS_SELECTED_MODULES_DIAGNOSTIC") else 1

if __name__ == "__main__":
    sys.exit(main())
