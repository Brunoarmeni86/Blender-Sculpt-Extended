#!/usr/bin/env python3
"""T153.3C native shadow evidence validator; no authority to publish."""
import argparse
import collections
import json
import re
import sys
import unittest
from pathlib import Path

TAGS = re.compile(r"\[(T1533C_[A-Z_]+|T1533_INDEX_AUDIT|T1533_EXPANSION|T1533_PAYLOAD|T15_NATIVE_STAGE|T15_NATIVE_CLEAN_AUDIT)\]")
FIELDS = re.compile(r"([A-Za-z0-9_\-]+)=([^\s]+)")

def validate(logs):
    counts = collections.Counter()
    errors = []
    observed = []
    for name, lines in logs:
        builds = set()
        pending_numeric = None
        shared_interval = False
        for line in lines:
            m = TAGS.search(line)
            if not m:
                continue
            tag = m.group(1)
            f = dict(FIELDS.findall(line[m.end():]))
            status = f.get("result", "")
            counts[tag + ":" + status] += 1
            if f.get("authority") != "0":
                errors.append(f"{name}: {tag} missing shadow authority=0")
            if status == "MISMATCH":
                errors.append(f"{name}: {tag} MISMATCH")
            if tag == "T1533C_CACHE":
                key = (f.get("owner"), f.get("view"))
                if any(v in (None, "0") for v in key):
                    errors.append(f"{name}: invalid cache identity")
                if status == "BUILT":
                    builds.add(key)
                elif status == "HIT" and key not in builds:
                    errors.append(f"{name}: cache HIT without preceding BUILD for owner/view")
            elif tag == "T1533_EXPANSION" and status == "EXPANDED":
                if f.get("reached") != "1" or f.get("synthetic_underseed") != "1":
                    errors.append(f"{name}: expansion proof incomplete")
            elif tag == "T1533_PAYLOAD" and status == "SCRATCH_MATCH":
                if any(f.get(k) != v for k, v in
                       {"component_diff":"0", "sharing_stable":"1", "live_write":"0"}.items()):
                    errors.append(f"{name}: incomplete scratch match")
            elif tag == "T1533C_PREFLIGHT" and status == "SHADOW_READY":
                if any(f.get(k) != v for k, v in
                       {"scope_stable":"1", "sharing_stable":"1", "scratch_diff":"0",
                        "coverage":"unverified", "live_write":"0"}.items()):
                    errors.append(f"{name}: invalid preflight")
            elif tag == "T15_NATIVE_STAGE" and status == "MATCH":
                if f.get("bit_changed") != "0" or f.get("nonfinite") != "0":
                    errors.append(f"{name}: native stage mismatch despite MATCH")
            elif tag == "T1533C_STORAGE":
                if pending_numeric is not None:
                    errors.append(f"{name}: numeric audit missing same-interval fingerprint")
                    pending_numeric = None
                shared_interval = status == "OBSERVED" and f.get("unique_before") == "0"
                if shared_interval:
                    counts["shared_storage_observed"] += 1
                    observed.append({"log":name, "sharing":f})
            elif tag == "T1533C_NUMERIC" and status == "OBSERVED":
                if f.get("nonfinite") != "0" or f.get("space") != "tangent":
                    errors.append(f"{name}: numeric audit not finite or wrong space")
                if pending_numeric is not None:
                    errors.append(f"{name}: overlapping numeric audits")
                pending_numeric = (f.get("excluded_changed"), shared_interval)
                observed.append({"log":name, "numeric":f})
            elif tag == "T15_NATIVE_CLEAN_AUDIT":
                if pending_numeric is not None:
                    expected, shared = pending_numeric
                    if status != "OBSERVED" or expected is None or expected != f.get("excluded_changed"):
                        errors.append(f"{name}: exact numeric and fingerprint counts disagree")
                    elif shared:
                        counts["shared_numeric_correlated"] += 1
                    pending_numeric = None
                shared_interval = False
        if pending_numeric is not None:
            errors.append(f"{name}: unfinished numeric/fingerprint interval")
    required = (
        "T1533_INDEX_AUDIT:MATCH", "T1533_EXPANSION:EXPANDED",
        "T1533_PAYLOAD:SCRATCH_MATCH", "T15_NATIVE_STAGE:MATCH",
        "T1533C_CACHE:BUILT", "T1533C_CACHE:HIT",
        "T1533C_PREFLIGHT:SHADOW_READY", "T1533C_STORAGE:OBSERVED",
        "T1533C_NUMERIC:OBSERVED", "shared_storage_observed", "shared_numeric_correlated",
    )
    missing = [k for k in required if not counts[k]]
    return {"result":"PASS_SHADOW" if not errors and not missing else "FAIL_OR_INCOMPLETE",
            "authority":0, "live_write":0, "counts":dict(counts), "missing":missing,
            "errors":errors, "observed":observed}

class TestEvidence(unittest.TestCase):
    def evidence(self):
        return [
            "[T1533C_CACHE] result=BUILT owner=1 view=2 authority=0",
            "[T1533C_CACHE] result=HIT owner=1 view=2 authority=0",
            "[T1533_INDEX_AUDIT] result=MATCH authority=0",
            "[T1533_EXPANSION] result=EXPANDED reached=1 synthetic_underseed=1 authority=0",
            "[T1533C_PREFLIGHT] result=SHADOW_READY scope_stable=1 sharing_stable=1 scratch_diff=0 coverage=unverified live_write=0 authority=0",
            "[T1533_PAYLOAD] result=SCRATCH_MATCH component_diff=0 sharing_stable=1 live_write=0 authority=0",
            "[T1533C_STORAGE] result=OBSERVED unique_before=0 authority=0",
            "[T1533C_NUMERIC] result=OBSERVED excluded_changed=1239 nonfinite=0 space=tangent authority=0",
            "[T15_NATIVE_STAGE] result=MATCH bit_changed=0 nonfinite=0 authority=0",
            "[T15_NATIVE_CLEAN_AUDIT] result=OBSERVED excluded_changed=1239 authority=0",
        ]
    def check(self, lines):
        return validate([("synthetic", lines)])["result"]
    def test_complete(self):
        self.assertEqual(self.check(self.evidence()), "PASS_SHADOW")
    def test_mismatch(self):
        self.assertNotEqual(self.check(self.evidence()+["[T1533_INDEX_AUDIT] result=MISMATCH authority=0"]), "PASS_SHADOW")
    def test_missing_hit(self):
        self.assertNotEqual(self.check(self.evidence()[:1]+self.evidence()[2:]), "PASS_SHADOW")
    def test_false_hit(self):
        self.assertNotEqual(self.check(self.evidence()[1:]), "PASS_SHADOW")
    def test_fingerprint_mismatch(self):
        a=self.evidence()
        a[-1]=a[-1].replace("1239","1238")
        self.assertNotEqual(self.check(a), "PASS_SHADOW")
    def test_no_shared_case(self):
        a=[l.replace("unique_before=0","unique_before=1") for l in self.evidence()]
        self.assertNotEqual(self.check(a), "PASS_SHADOW")
    def test_live_write(self):
        a=[l.replace("live_write=0","live_write=1") for l in self.evidence()]
        self.assertNotEqual(self.check(a), "PASS_SHADOW")
    def test_refused_expansion(self):
        a=[l.replace("result=EXPANDED","result=REFUSED") for l in self.evidence()]
        self.assertNotEqual(self.check(a), "PASS_SHADOW")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("campaign", nargs="?", type=Path)
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.self_test:
        suite = unittest.defaultTestLoader.loadTestsFromTestCase(TestEvidence)
        return 0 if unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful() else 1
    if not args.campaign:
        parser.error("campaign directory or individual log required")
    paths = ([args.campaign] if args.campaign.is_file() else
             sorted(args.campaign.rglob("dense.stdout.log")))
    if not paths:
        parser.error("no dense.stdout.log found; use the raw campaign logs")
    result = validate([(str(p), p.read_text(encoding="utf-8-sig",errors="replace").splitlines()) for p in paths])
    report = json.dumps(result, indent=2)
    if args.output:
        args.output.write_text(report+"\n", encoding="utf-8")
    print(report)
    return 0 if result["result"] == "PASS_SHADOW" else 1

if __name__ == "__main__":
    sys.exit(main())
