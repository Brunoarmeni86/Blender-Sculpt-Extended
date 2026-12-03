#!/usr/bin/env python3
"""Gate the isolated T153.4-7 fixture campaign. No production authorization."""
import argparse
import collections
import json
import math
import re
import statistics
import sys
import unittest
from pathlib import Path

TAG = re.compile(r"\[(T1534_ROUTE|T1534_REFERENCE|T1534_COVERAGE|T1535_ROLLBACK|T1537_TIMING|T1533_INDEX_AUDIT|T15_NATIVE_STAGE|T15_NATIVE_CLEAN_AUDIT)\]")
FIELD = re.compile(r"([A-Za-z0-9_\-]+)=([^\s]+)")
KEYS = ("positions_hash", "colors_hash", "base_color_hash", "mask_hash",
        "face_sets_hash", "base_face_sets_hash", "retained_face_sets_hash",
        "retained_face_sets_grid_hashes", "retained_face_sets_present",
        "retained_face_sets_level", "retained_face_sets_samples",
        "retained_face_sets_categories", "hidden", "hidden_samples",
        "layer_hash", "protection_hash", "sample_count", "level", "master_level")

def require(ok, message):
    if not ok:
        raise ValueError(message)

def read_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))

def same_fields(a, b, label):
    bad = [k for k in KEYS if k not in a or k not in b or a[k] != b[k]]
    require(not bad, f"{label}: different or missing fields {bad}")

def parse_routes(lines):
    records, errors = [], []
    label, current, pending = None, None, {}
    for line in lines:
        if line.startswith("T15_FOLLOWUP_PUBLISH_BEGIN "):
            label = line.split()[-1]
        elif line.startswith("T15_FOLLOWUP_PUBLISH_END "):
            label = None
        match = TAG.search(line)
        if not match:
            continue
        tag = match.group(1)
        f = dict(FIELD.findall(line[match.end():]))
        if f.get("result") in ("MISMATCH", "FATAL"):
            errors.append(tag + ":" + f.get("result", ""))
        if tag in ("T1534_REFERENCE", "T1534_COVERAGE", "T1535_ROLLBACK"):
            pending[tag] = f
        elif tag == "T1534_ROUTE":
            if current is not None:
                errors.append("route without preceding complete timing")
            current = {"label": label, "route": f, **pending}
            pending = {}
        elif tag in ("T15_NATIVE_STAGE", "T15_NATIVE_CLEAN_AUDIT") and current is not None:
            current[tag] = f
        elif tag == "T1537_TIMING":
            if current is None:
                errors.append("timing without route")
                continue
            current["timing"] = f
            records.append(current)
            current = None
    if current is not None or pending:
        errors.append("unfinished route or transaction evidence")
    return records, errors

def check_routes(records, errors, mode):
    require(not errors, str(errors))
    require(bool(records), "no completed native geometry publication")
    counts = collections.Counter()
    for rec in records:
        route, t = rec["route"], rec["timing"]
        kind = route.get("result")
        require(kind in ("GLOBAL", "REGIONAL"), "unknown route")
        counts[kind] += 1
        require(t.get("route") == kind and
                all(t.get(k) == route.get(k) for k in ("reason", "grids", "oracle")),
                "route and timing disagree")
        for k in ("writer_ms", "copy_ms", "flush_ms"):
            v = float(t[k])
            require(math.isfinite(v) and v >= 0, "invalid timing " + k)
        require(float(t["flush_ms"]) + 0.002 >= float(t["writer_ms"]), "invalid flush interval")
        require(route.get("oracle") in ("0", "1"), "invalid oracle flag")
        if route.get("reason") == "shared_or_invalid_storage":
            counts["shared_fallback"] += 1
        if route.get("oracle") == "1":
            ref = rec.get("T1534_REFERENCE", {})
            require(ref.get("result") == "MATCH" and
                    all(ref.get(k) == "0" for k in ("selected_diff", "rebuilt_diff", "nonfinite")) and
                    ref.get("rebuilt") == "1", "reference oracle refused or incomplete")
            counts["oracle_match"] += 1
        if kind == "REGIONAL":
            cov = rec.get("T1534_COVERAGE", {})
            require(cov.get("result") == "COVERED" and
                    int(cov.get("window", 0)) > 0 and int(cov.get("changed_samples", 0)) > 0 and
                    cov.get("grids") == route.get("grids"), "no same-interval independent coverage")
            require(int(route["grids"]) > 0, "empty regional write")
            if mode == "verify":
                require(route["oracle"] == "1", "unverified live write in VERIFY")
                stage = rec.get("T15_NATIVE_STAGE", {})
                clean = rec.get("T15_NATIVE_CLEAN_AUDIT", {})
                require(stage.get("result") == "MATCH" and stage.get("bit_changed") == "0" and
                        stage.get("nonfinite") == "0", "selected stage mismatch")
                require(clean.get("result") == "OBSERVED" and clean.get("excluded_changed") == "0" and
                        clean.get("selected") == route.get("grids") and
                        clean.get("nonfinite_before") == clean.get("nonfinite_after") == "0",
                        "excluded persistent grids not proven unchanged")
            if route["oracle"] == "0":
                counts["fast_regional"] += 1
        if "T1535_ROLLBACK" in rec:
            rb = rec["T1535_ROLLBACK"]
            require(rb.get("result") == "RESTORED" and rb.get("revision_advanced") == "1" and
                    kind == "GLOBAL" and route.get("reason") == "injected_rollback",
                    "rollback did not restore before legacy fallback")
            counts["rollback"] += 1
    if mode == "verify":
        require(counts["REGIONAL"] >= 1 and counts["shared_fallback"] >= 1,
                "VERIFY lacks regional write or shared-layer fallback")
    elif mode == "rollback":
        require(counts["rollback"] >= 1 and not counts["REGIONAL"], "ROLLBACK not exercised")
    elif mode == "full":
        require(not counts["REGIONAL"], "legacy control contains regional publication")
    elif mode == "bench":
        require(counts["fast_regional"] >= 3 and counts["oracle_match"] >= 1,
                "not enough fast regional publications or no verified warmup")
    return dict(counts)

def check_fix01_workload(followup, routes, mode, roundtrip):
    records = followup["records"]
    labels = [r["label"] for r in records]
    require(bool(labels), "empty FIX01 workload")
    require(len(labels) == len(set(labels)), "duplicate FIX01 workload label")
    for record in records:
        label = record["label"]
        attempts = record.get("stroke_attempts", [])
        require(attempts and record["geometry_changed"] and
                attempts[-1]["ray_path_hit"] and attempts[-1]["geometry_changed"] and
                not any(a["geometry_changed"] for a in attempts[:-1]),
                label + ": no proven effective deterministic stroke")
        require(not record["edit_other_domains"] and not record["publish_changed_fields"] and
                record["same_view"], label + ": geometry publication invariant failed")
    if roundtrip:
        by_label = {r["label"]: r for r in records}
        required = ("J06", "J06_ALT", "J08", "J08B", "J09", "J09B",
                    "J09C", "J09D", "J10", "J10B", "T1536_UNDO",
                    "T1536_CUM_00", "T1536_CUM_01", "T1536_CUM_02", "T1536_CUM_03")
        require(all(k in by_label for k in required), "FIX01 workload incomplete")
        for label in ("J06", "J06_ALT"):
            require(by_label[label]["symmetry_x"], label + ": symmetry not enabled")
        for label in ("J08", "J08B", "J09C", "J09D"):
            require(by_label[label]["hidden_samples"] > 0, label + ": no hidden domain")
        for label in ("J09", "J09B", "J09C", "J09D"):
            require(by_label[label]["mask_nonzero"], label + ": no nontrivial mask")
        undo_routes = [r for r in routes if r["label"] == "T1536_UNDO"]
        expected = "GLOBAL" if mode == "full" else "REGIONAL"
        require(len(undo_routes) == 1 and undo_routes[0]["route"]["result"] == expected,
                "Undo/Redo seed did not use required writer " + expected)
        if mode in ("verify", "bench"):
            cumulative = [r for r in routes if (r["label"] or "").startswith("T1536_CUM_") and
                          r["route"]["result"] == "REGIONAL"]
            require(len(cumulative) >= 2, "fewer than two actual cumulative regional publications")

def run_report(root, name, mode, roundtrip=True):
    folder = root / name
    lines = (folder / "dense.stdout.log").read_text(encoding="utf-8-sig", errors="replace").splitlines()
    require(any("V17_DENSE_MASK_HIDE_PASS" in l for l in lines), name + " launcher incomplete")
    require(any("T15_FOLLOWUP_COMPLETE" in l for l in lines), name + " followup incomplete")
    rec, errs = parse_routes(lines)
    counts = check_routes(rec, errs, mode)
    result = {"counts": counts, "routes": rec}
    identity = read_json(root / "identity.json")
    if identity.get("fix01"):
        require(identity.get("binary_source_head") == "59c39fb26c8d3f5d83ccc61ecba46dc0692de397",
                "FIX01 binary source mismatch")
        require(identity.get("binary_sha256") == "48B6BFEAE321A689E91C1F05BB55EA94F136DD015F687AB9C753CB20AC5DF59D",
                "FIX01 binary identity mismatch")
        binary = read_json(folder / "binary.json")
        require(binary["Hash"].upper() == identity["binary_sha256"].upper(),
                name + " FIX01 executed binary mismatch")
        provenance = read_json(folder / "source_provenance.json")
        require(provenance["source_head"] == identity["source_head"] and
                not provenance["tracked_changes"] and
                provenance["script_sha256"].upper() == identity["probe_sha256"].upper(),
                name + " FIX01 probe provenance mismatch")
        check_fix01_workload(read_json(folder / "t15_followup.json"), rec, mode, roundtrip)
    if roundtrip:
        for marker in ("T1536_UNDO_REDO_PASS", "T1536_CUMULATIVE_PASS", "T1536_EXPORT_COMPLETE"):
            require(any(marker in l for l in lines), name + " missing " + marker)
        export = read_json(folder / "t1536_export.json")
        require(not any(export["differences"].values()), name + " save changed live state")
        reopened = root / (name + "_REOPEN")
        report = read_json(reopened / "t1536_reopen.json")
        log = (reopened / "dense.stdout.log").read_text(encoding="utf-8-sig", errors="replace")
        require("T1536_REOPEN_COMPLETE" in log and report["nongeometry_match"],
                name + " reopen incomplete or inconsistent")
        result["reopened"] = read_json(reopened / "T1536_REOPEN_HR.json")
        result["report"] = read_json(folder / "dense_report.json")
        result["followup"] = read_json(folder / "t15_followup.json")
        require(result["followup"]["profile"] == "full", name + " wrong workload")
        require(result["report"]["build_hash"] == export["build_hash"], name + " build mismatch")
    return result

def compare_runs(full, other, label):
    require(full["report"]["build_hash"] == other["report"]["build_hash"], label + " different binary")
    require(full["report"]["resolution"] == other["report"]["resolution"], label + " viewport differs")
    require(full["report"]["gpu_identity"] == other["report"]["gpu_identity"], label + " GPU differs")
    a, b = full["followup"]["records"], other["followup"]["records"]
    require([r["label"] for r in a] == [r["label"] for r in b], label + " workload labels differ")
    for x, y in zip(a,b):
        require(x == y, label + " differing followup record " + x["label"])
        for suffix in ("_BEFORE", "_EDITED", "_PUBLISHED"):
            key = x["label"] + suffix
            same_fields(full["report"]["state"][key], other["report"]["state"][key], label + " " + key)
    same_fields(full["reopened"], other["reopened"], label + " final reopened state")

def percentile95(values):
    return sorted(values)[math.ceil(0.95 * len(values)) - 1]

def bench(full, region):
    compare_runs(full, region, "BENCH")
    def by_label(run):
        out = collections.defaultdict(list)
        for r in run["routes"]:
            if r["label"]:
                out[r["label"]].append(r)
        return out
    a, b = by_label(full), by_label(region)
    pairs, all_full, all_region = [], [], []
    for record in full["followup"]["records"]:
        label = record["label"]
        if not record["geometry_changed"]:
            continue
        timing = label + "_publish"
        x = full["report"]["timings_ms"][timing]
        y = region["report"]["timings_ms"][timing]
        require(all(math.isfinite(v) and v > 0 for v in (x,y)), "invalid operator timing")
        all_full.append(x)
        all_region.append(y)
        if len(a[label]) != 1 or len(b[label]) != 1:
            continue
        left, right = a[label][0], b[label][0]
        if (left["route"]["result"] != "GLOBAL" or right["route"]["result"] != "REGIONAL" or
                right["route"]["oracle"] != "0"):
            continue
        pairs.append({"label":label, "grids":int(right["route"]["grids"]),
                      "full_flush_ms":float(left["timing"]["flush_ms"]),
                      "regional_flush_ms":float(right["timing"]["flush_ms"]),
                      "full_operator_ms":x, "regional_operator_ms":y,
                      "regional_copy_ms":float(right["timing"]["copy_ms"])})
    require(len(pairs) >= 3, "fewer than three comparable fast regional pairs")
    def stats(x,y):
        require(all(v > 0 for v in x+y), "zero benchmark duration")
        return {"full_p50_ms":statistics.median(x), "regional_p50_ms":statistics.median(y),
                "full_p95_ms":percentile95(x), "regional_p95_ms":percentile95(y),
                "p50_speedup":statistics.median(x)/statistics.median(y),
                "total_speedup":sum(x)/sum(y)}
    return {"paired_count":len(pairs), "pairs":pairs,
            "flush":stats([p["full_flush_ms"] for p in pairs],[p["regional_flush_ms"] for p in pairs]),
            "operator":stats([p["full_operator_ms"] for p in pairs],[p["regional_operator_ms"] for p in pairs]),
            "all_effective_publish_operators":stats(all_full,all_region),
            "note":"One workload per route; p95 across strokes, not independent run confidence. Warmup/fallback excluded only from paired fast result."}

class TestEvidence(unittest.TestCase):
    def regional(self):
        return [
            "T15_FOLLOWUP_PUBLISH_BEGIN J01B",
            "[T1534_REFERENCE] result=MATCH selected_diff=0 rebuilt_diff=0 nonfinite=0 rebuilt=1",
            "[T1534_COVERAGE] result=COVERED window=4 changed_samples=7 grids=2",
            "[T1534_ROUTE] result=REGIONAL reason=verified_coverage grids=2 oracle=1 copy_ms=0.1",
            "[T15_NATIVE_STAGE] result=MATCH bit_changed=0 nonfinite=0",
            "[T15_NATIVE_CLEAN_AUDIT] result=OBSERVED selected=2 excluded_changed=0 nonfinite_before=0 nonfinite_after=0",
            "[T1537_TIMING] route=REGIONAL reason=verified_coverage grids=2 oracle=1 writer_ms=1 copy_ms=0.1 flush_ms=2",
            "T15_FOLLOWUP_PUBLISH_END J01B"]
    def fallback(self):
        return ["[T1534_ROUTE] result=GLOBAL reason=shared_or_invalid_storage grids=10 oracle=0 copy_ms=0",
                "[T1537_TIMING] route=GLOBAL reason=shared_or_invalid_storage grids=10 oracle=0 writer_ms=2 copy_ms=0 flush_ms=3"]
    def test_verify(self):
        self.assertEqual(check_routes(*parse_routes(self.fallback()+self.regional()), "verify")["REGIONAL"],1)
    def test_excluded_write(self):
        with self.assertRaises(ValueError):
            check_routes(*parse_routes(self.fallback()+[x.replace("excluded_changed=0","excluded_changed=1") for x in self.regional()]),"verify")
    def test_no_oracle(self):
        with self.assertRaises(ValueError):
            check_routes(*parse_routes(self.fallback()+[x for x in self.regional() if "REFERENCE" not in x]),"verify")
    def test_truncated(self):
        with self.assertRaises(ValueError):
            check_routes(*parse_routes(self.regional()[:-2]),"verify")
    def test_rollback(self):
        lines=["[T1535_ROLLBACK] result=RESTORED revision_advanced=1"]+[x.replace("shared_or_invalid_storage","injected_rollback") for x in self.fallback()]
        self.assertEqual(check_routes(*parse_routes(lines),"rollback")["rollback"],1)
    def test_full_no_region(self):
        with self.assertRaises(ValueError):
            check_routes(*parse_routes(self.fallback()+self.regional()),"full")
    def test_fix01_empty(self):
        with self.assertRaises(ValueError):
            check_fix01_workload({"records":[]}, [], "rollback", False)
    def test_fix01_reject_no_effect(self):
        record = {"label":"J01A", "geometry_changed":False, "stroke_attempts":[
            {"geometry_changed":False, "ray_path_hit":True}]}
        with self.assertRaises(ValueError):
            check_fix01_workload({"records":[record]}, [], "rollback", False)
    def test_fix01_effective_retry(self):
        record = {"label":"J01A", "geometry_changed":True, "stroke_attempts":[
            {"geometry_changed":False, "ray_path_hit":True},
            {"geometry_changed":True, "ray_path_hit":True}],
            "edit_other_domains":[], "publish_changed_fields":[], "same_view":True}
        check_fix01_workload({"records":[record]}, [], "rollback", False)
        record["stroke_attempts"][0]["geometry_changed"] = True
        with self.assertRaises(ValueError):
            check_fix01_workload({"records":[record]}, [], "rollback", False)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("campaign", nargs="?", type=Path)
    parser.add_argument("--gate", choices=("verify","rollback","control","all"), default="all")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return 0 if unittest.TextTestRunner(verbosity=2).run(
            unittest.defaultTestLoader.loadTestsFromTestCase(TestEvidence)).wasSuccessful() else 1
    if not args.campaign:
        parser.error("campaign directory required")
    report = {"result":"FAIL_OR_INCOMPLETE", "gate":args.gate, "production_authority":False}
    try:
        verify = run_report(args.campaign, "VERIFY", "verify")
        report["verify"] = verify["counts"]
        if args.gate in ("rollback","control","all"):
            rollback = run_report(args.campaign, "ROLLBACK", "rollback", False)
            report["rollback"] = rollback["counts"]
        if args.gate in ("control","all"):
            full = run_report(args.campaign, "BENCH_FULL", "full")
            compare_runs(full, verify, "VERIFY")
            report["full"] = full["counts"]
        if args.gate == "all":
            region = run_report(args.campaign, "BENCH_REGION", "bench")
            report["region"] = region["counts"]
            report["benchmark"] = bench(full,region)
        report["result"] = "PASS_" + args.gate.upper()
    except (OSError,ValueError,KeyError,TypeError,IndexError) as e:
        report["error"] = str(e)
    text = json.dumps(report,indent=2)
    if args.output:
        args.output.write_text(text+"\n",encoding="utf-8")
    print(text)
    return 0 if report["result"].startswith("PASS_") else 1

if __name__ == "__main__":
    sys.exit(main())
