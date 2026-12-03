"""Offline reader of T15 followup stdout. No process launch or file mutation.
A matching hash is evidence, not proof of persistent byte equality.
"""
import argparse
import json
import re
from pathlib import Path
import unittest

SAMPLES = 25958400
FULL_CASES = ("J01A", "J01B", "J01C", "J02", "J03", "J04", "J05", "J06_OFF", "J06", "J06_ALT_OFF", "J06_ALT",
              "J07A", "J07B", "J08", "J08B", "J09", "J09B", "J09C", "J09D",
              "J10", "J10B")
PROFILE_CASES = {
    "pilot": ("J01A", "J01B", "J01C"),
    "full": FULL_CASES,
    "clay": FULL_CASES[:FULL_CASES.index("J07B") + 1],
    "focus": ("J01A", "J01B", "J01C", "J06_OFF", "J06", "J08", "J08B",
              "J09", "J09B", "J09C", "J09D", "J10", "J10B"),
}
PROTECTED = ("mask_base_hash", "mask_master_hash", "mask_live_hash",
             "visibility_base_hash", "visibility_master_hash",
             "cage_hash", "metadata_hash", "surface_hash")
MISSING = ("missing_grids", "missing_pbvh", "missing_samples",
           "outside_pbvh", "nonfinite")
FIELD = re.compile(r"(\w+)=([^\s]+)")


def fields(line):
    return dict(FIELD.findall(line))


def integer(row, key):
    value = row.get(key, "")
    if not re.fullmatch(r"[0-9]+", str(value)):
        raise ValueError("missing or invalid " + key)
    return int(value)


def exact_rebuild(row):
    return (row.get("route") == "HYBRID_VS_FULL" and
            row.get("result") == "OBSERVED" and
            integer(row, "samples") == SAMPLES and
            integer(row, "bit_changed") == integer(row, "nonfinite") == 0 and
            float(row["max"]) == float(row["rms"]) == 0 and
            integer(row, "seam_average") == 1)


def native_boundary(before, after):
    return (before.get("invalid") == after.get("invalid") == 0 and
            before.get("pending_coords") == 1 and after.get("pending_coords") == 0 and
            before.get("mask_dirty") == after.get("mask_dirty") == 0 and
            before.get("surface_read") == after.get("surface_read") == 1 and
            before.get("layers") == after.get("layers") == 0 and
            before.get("native_available") == after.get("native_available") == 1 and
            all(isinstance(r.get("native_hash"), str) and
                re.fullmatch(r"[0-9a-f]{16}", r["native_hash"]) for r in (before, after)) and
            before["native_hash"] != after["native_hash"] and
            before.get("sculpt") == before.get("top") == 7 and
            before.get("corners") == 6144 and
            all(isinstance(before.get(k), str) and
                re.fullmatch(r"[0-9a-f]{16}", before[k]) and
                before[k] == after.get(k) for k in PROTECTED) and
            all(before.get(k) is not None and before[k] == after.get(k)
                for k in ("object", "modifier", "sculpt", "top", "corners", "verts")))


def analyze_dependency(lines):
    """Separate synthetic native dependency evidence from brush intervals."""
    begin = [line.split()[-1] for line in lines
             if line.startswith("T1532_DEPENDENCY_BEGIN ")]
    end = [line.split()[-1] for line in lines
           if line.startswith("T1532_DEPENDENCY_COMPLETE ")]
    if not begin:
        return None
    d = [fields(line) for line in lines if line.startswith("[T1532_DEPENDENCY] ")]
    p = [fields(line) for line in lines if line.startswith("[T1532_PUBLICATION] ")]
    sync = [fields(line) for line in lines if line.startswith("[T1532_FALLBACK_SYNC] ")]
    result = {"status": "INCOMPLETE", "dependency": d, "publication": p,
              "fallback_sync": sync, "release_acceptance": False}
    if any(row.get("result") == "FAIL" for row in d + p):
        result["status"] = "FAIL"
        return result
    if len(begin) != 1 or begin != end or len(d) != 1 or len(p) != 1:
        return result
    mode = begin[0]
    if mode not in ("0", "1", "2", "3") or any(
            row.get("result") != "OBSERVED" or row.get("case") != mode
            for row in d + p):
        result["status"] = "FAIL"
        return result
    row, pub = d[0], p[0]
    fingerprints = [json.loads(line.split(" ", 1)[1]) for line in lines
                    if line.startswith("[MULTIRES_BASE_AUDIT] ")]
    before = [r for r in fingerprints if r.get("label") == "T1532_before"]
    after = [r for r in fingerprints if r.get("label") == "T1532_after"]
    if len(before) != 1 or len(after) != 1:
        return result
    a, b = before[0], after[0]
    try:
        pos, mask = integer(row, "changed_pos"), integer(row, "changed_mask")
        stable = ("object", "modifier", "sculpt", "top", "verts", "corners",
                  "native_words", "cage_hash", "metadata_hash", "mask_base_hash",
                  "visibility_base_hash", "visibility_master_hash")
        fp_ok = (all(k in a and a[k] == b.get(k) for k in stable) and
                 all(r.get("invalid") == r.get("pending_coords") ==
                     r.get("mask_dirty") == 0 and r.get("native_available") ==
                     r.get("surface_read") == 1 for r in (a, b)) and
                 a.get("sculpt") == a.get("top") == 7 and a.get("corners") == 6144 and
                 all(isinstance(r.get(k), str) and re.fullmatch(r"[0-9a-f]{16}", r[k])
                     for k in ("native_hash", "surface_hash", "mask_master_hash",
                               "mask_live_hash") for r in (a, b)) and
                 (a["native_hash"] != b["native_hash"]) == bool(pos) and
                 (a["surface_hash"] != b["surface_hash"]) == bool(pos) and
                 (a["mask_master_hash"] != b["mask_master_hash"]) == bool(mask) and
                 (a["mask_live_hash"] != b["mask_live_hash"]) == bool(mask))
        oracle_ok = (integer(row, "node_a") != integer(row, "node_b") and
                     all(integer(row, k) == 0 for k in
                         ("missing_pos_node", "missing_mask_node", "bad_bounds",
                          "mask_outside_pair", "nonfinite")) and
                     integer(row, "mask_flags_ok") == 1 and
                     integer(pub, "clean") == 1 and
                     all(integer(pub, k) == 0 for k in
                         ("live_diff", "mask_diff", "master_mask_diff")) and
                     (not pos or integer(pub, "preserved") == 1))
        if mode == "3":
            route_ok = (pos > 0 and mask == 2 and
                        all(integer(row, k) == 1 for k in
                            ("target_pos", "target_mask", "fallback", "all_leaves_pos",
                             "all_leaves_mask", "pos_overflow", "mask_overflow")) and
                        bool(sync) and all(all(integer(r, k) == 1 for k in
                            ("positions_full", "masks_full", "coords_pending", "masks_pending"))
                            for r in sync))
        else:
            route_ok = (not sync and all(integer(row, k) == 0 for k in
                        ("fallback", "pos_overflow", "mask_overflow",
                         "missing_sample", "missing_grid_slots")) and
                        (mode == "1" or (pos > 0 and integer(row, "target_pos") == 1)) and
                        (mask == 0 if mode == "0" else
                         mask == 2 and integer(row, "target_mask") == 1))
        if not (fp_ok and oracle_ok and route_ok):
            result["status"] = "FAIL"
        elif mode == "1" and pos:
            result["status"] = "MASK_WITH_GEOMETRY"
        else:
            result["status"] = "OBSERVED"
    except (ValueError, KeyError, TypeError):
        result["status"] = "INCOMPLETE"
    return result


def analyze(lines):
    lines = list(lines)
    fingerprints, captures, intervals, records = {}, set(), {}, {}
    current = None
    completed = None
    clean_rejection = False
    stroke_contexts = {}
    producers, late_producers = {}, {}
    active_case = None
    for line in lines:
        if line.startswith("T15_FOLLOWUP_CASE_BEGIN "):
            if active_case is not None:
                raise ValueError("nested case")
            active_case = line.split()[-1]
        elif line.startswith("T15_FOLLOWUP_CASE_END "):
            if active_case != line.split()[-1]:
                raise ValueError("unmatched case end")
            active_case = None
        elif line.startswith("[T1531_SEAM_PRODUCER] ") and active_case is not None:
            rows = late_producers if intervals.get(active_case, {}).get("ended") else producers
            rows.setdefault(active_case, []).append(fields(line))
        elif line.startswith("[MULTIRES_BASE_AUDIT] "):
            row = json.loads(line.split(" ", 1)[1])
            label = row["label"]
            if label.endswith(("_before_publish", "_after_publish")):
                if label in fingerprints:
                    raise ValueError("duplicate fingerprint " + label)
                fingerprints[label] = row
        elif line.startswith("T15_FOLLOWUP_PUBLISH_BEGIN "):
            if current is not None:
                raise ValueError("nested publication interval")
            current = line.split()[-1]
            if current in intervals:
                raise ValueError("duplicate interval " + current)
            intervals[current] = {"coverage": [], "stage": [], "rebuild": [],
                                  "ended": False, "boundary": [], "native_probe": [],
                                  "seam_oracle": [], "missing_detail": [], "region_plan": []}
        elif line.startswith("T15_FOLLOWUP_PUBLISH_END "):
            if current != line.split()[-1]:
                raise ValueError("unmatched publication end")
            intervals[current]["ended"] = True
            current = None
        elif line.startswith("[T15_JOURNAL_BASELINE] "):
            row = fields(line)
            if integer(row, "status") == 0 and integer(row, "samples") == SAMPLES:
                captures.add(integer(row, "window"))
        elif current is not None:
            interval = intervals[current]
            if line.startswith("[T15_JOURNAL_COVERAGE] "):
                row = fields(line)
                if "window" in row:
                    row["captured_before"] = integer(row, "window") in captures
                interval["coverage"].append(row)
            elif line.startswith("[T153_SEAM_ORACLE] "):
                interval["seam_oracle"].append(fields(line))
            elif line.startswith("[T153_MISSING_SAMPLE] "):
                interval["missing_detail"].append(fields(line))
            elif line.startswith("[T1532_PLAN] "):
                interval["region_plan"].append(fields(line))
            elif line.startswith("[T15_NATIVE_STAGE] "):
                interval["stage"].append(fields(line))
            elif line.startswith("[T15_NATIVE_REBUILD] "):
                interval["rebuild"].append(fields(line))
            elif line.startswith("[T151_GEOMETRY_PROBE] "):
                interval["native_probe"].append(fields(line))
            elif line.startswith("[T12_NATIVE_BASE_BOUNDARY] "):
                interval["boundary"].append(fields(line))
        if line.startswith("T15_FOLLOWUP_COMPLETE "):
            if completed is not None:
                raise ValueError("duplicate completion marker")
            _, profile, count = line.split()
            completed = {"profile": profile, "count": int(count)}
        if line == "T151_CLEAN_REJECTION_PASS":
            clean_rejection = True
        if line.startswith("T153_STROKE_CONTEXT "):
            context = json.loads(line.split(" ", 1)[1])
            if context["label"] in stroke_contexts:
                raise ValueError("duplicate stroke context")
            stroke_contexts[context["label"]] = context
        if line.startswith("T15_FOLLOWUP_RESULT "):
            row = json.loads(line.split(" ", 1)[1])
            if row["label"] in records:
                raise ValueError("duplicate result")
            records[row["label"]] = row
    report = {}
    for label, interval in intervals.items():
        record = records.get(label, {})
        before = fingerprints.get(label + "_before_publish", {})
        after = fingerprints.get(label + "_after_publish", {})
        stable = (interval["ended"] and record.get("geometry_changed") is True and
                  record.get("same_view") is True and
                  record.get("edit_other_domains") == [] and
                  record.get("publish_changed_fields") == [])
        direct = record.get("publish_mode") == "native_t151"
        native = interval["native_probe"]
        hook_ok = (len(native) == 1 and native[0].get("result") == "OBSERVED" and
                   all(native[0].get(k) == "1" for k in
                       ("invoked_flush", "flush_ok", "preserved", "same_view", "clean")) and
                   integer(native[0], "owner") > 0 and integer(native[0], "view") > 0)
        domain_ok = stable and native_boundary(before, after) and (not direct or hook_ok)
        # A nonzero change from an observed prior capture is indispensable.
        positive = []
        bad = []
        for row in interval["coverage"]:
            if "window" not in row:
                continue
            if integer(row, "status") == 2:
                bad.append(row)
            if (row.get("captured_before") and integer(row, "status") == 1 and
                    integer(row, "reason") == 0 and
                    integer(row, "samples") == SAMPLES and
                    integer(row, "changed_samples") > 0 and
                    integer(row, "changed_grids") > 0 and
                    integer(row, "coords_pending") == integer(row, "sample_checked") == 1 and
                    all(integer(row, k) == 0 for k in MISSING)):
                positive.append(integer(row, "window"))
        stage = any(r.get("result") == "MATCH" and integer(r, "samples") > 0 and
                    integer(r, "grids") > 0 and integer(r, "bit_changed") == 0 and
                    integer(r, "nonfinite") == 0 for r in interval["stage"])
        stage_bad = any(r.get("result") == "MISMATCH" for r in interval["stage"])
        comparable_rebuilds = [r for r in interval["rebuild"]
                               if r.get("route") == "HYBRID_VS_FULL" and
                               r.get("result") == "OBSERVED"]
        rebuild = bool(comparable_rebuilds) and all(exact_rebuild(r) for r in comparable_rebuilds)
        rebuild_bad = any(integer(r, "bit_changed") > 0 or integer(r, "nonfinite") > 0
                          or float(r["max"]) != 0 or float(r["rms"]) != 0
                          for r in comparable_rebuilds)
        expected_condition = {
            "J06": record.get("symmetry_x") is True,
            "J06_ALT": record.get("symmetry_x") is True,
            "J06_OFF": record.get("symmetry_x") is False,
            "J06_ALT_OFF": record.get("symmetry_x") is False,
            "J08": bool(record.get("hidden_samples")),
            "J08B": bool(record.get("hidden_samples")),
            "J09": record.get("mask_nonzero") is True,
            "J09B": record.get("mask_nonzero") is True,
            "J09C": record.get("mask_nonzero") is True and bool(record.get("hidden_samples")),
            "J09D": record.get("mask_nonzero") is True and bool(record.get("hidden_samples")),
        }.get(label, True)
        producer = producers.get(label, [])
        late = late_producers.get(label, [])
        fallback = any(r.get("result") != "RECORDED" for r in producer + late)
        traced_positive = any(
            r.get("window") in {str(w) for w in positive} and
            r.get("trace_available") == "1" and
            integer(r, "seam_position_events") > 0 and
            integer(r, "missing_samples") == 0
            for r in interval["seam_oracle"])
        new_samples = sum(integer(r, "new_samples") for r in producer
                          if r.get("result") == "RECORDED")
        seam_covered = (domain_ok and not bad and bool(positive) and traced_positive
                        and new_samples > 0 and not fallback and not late)
        report[label] = {
            "domain_fingerprints": "MATCH" if domain_ok else "INCONCLUSIVE",
            "geometry_effect": ("NONZERO" if record.get("geometry_changed") is True else
                                "NO_EFFECT" if record.get("geometry_changed") is False else "UNOBSERVED"),
            "journal": "MISMATCH" if bad else
                       ("NONZERO_COVERED" if domain_ok and positive else "INCONCLUSIVE"),
            "windows": sorted(set(positive)),
            "native_hook": "OBSERVED" if hook_ok else "NOT_VERIFIED",
            "baseline_active_after": hook_ok and native[0].get("baseline_active") == "1",
            "stage": "MISMATCH" if stage_bad else ("MATCH" if domain_ok and stage else "INCONCLUSIVE"),
            "rebuild": "MISMATCH" if rebuild_bad else ("MATCH" if domain_ok and rebuild else "INCONCLUSIVE"),
            "scenario_condition_observed": expected_condition,
            "record": record, "coverage_rows": interval["coverage"],
            "stage_rows": interval["stage"], "rebuild_rows": interval["rebuild"],
            "seam_oracle_rows": interval["seam_oracle"],
            "missing_sample_details": interval["missing_detail"],
            "region_plan_rows": interval["region_plan"],
            "seam_producer_rows": producer, "late_seam_producer_rows": late,
            "seam_producer_gate": ("MISMATCH" if bad else
                                   "FALLBACK" if fallback else
                                   "SEAM_COVERED" if seam_covered else "INCONCLUSIVE"),
        }
    expected = PROFILE_CASES.get(completed["profile"], ()) if completed else ()
    complete = bool(expected) and current is None and active_case is None and completed["count"] == len(expected) and (
        tuple(report) == expected and set(records) == set(expected))
    symmetry_pairs = {}
    for off, on in (("J06_OFF", "J06"), ("J06_ALT_OFF", "J06_ALT")):
        a, b = stroke_contexts.get(off + "_0"), stroke_contexts.get(on + "_0")
        if not a or not b:
            continue
        same_path = (a["screen_path"] == b["screen_path"] and
                     all(a[k] == b[k] for k in ("kind", "size", "strength")) and
                     a["symmetry_x"] is False and b["symmetry_x"] is True)
        symmetry_pairs[on] = {
            "same_screen_path_and_brush_settings": same_path,
            "off_effect": report.get(off, {}).get("geometry_effect", "UNOBSERVED"),
            "on_effect": report.get(on, {}).get("geometry_effect", "UNOBSERVED"),
            "off_journal": report.get(off, {}).get("journal", "UNOBSERVED"),
            "on_journal": report.get(on, {}).get("journal", "UNOBSERVED"),
            "identical_starting_geometry": False,
            "reflected_contribution_proven": False
        }
    return {"cases": report, "complete": complete, "completion_marker": completed,
            "clean_rejection_marker": clean_rejection,
            "symmetry_pairs": symmetry_pairs, "dependency_test": analyze_dependency(lines),
            "release_acceptance": False}


class ReferenceTests(unittest.TestCase):
    def fixture(self, changed=17, status=1):
        a = dict.fromkeys(PROTECTED, "a" * 16)
        a.update(invalid=0, pending_coords=1, mask_dirty=0, surface_read=1,
                 layers=0, native_available=1, native_hash="1"*16,
                 object="fixture", modifier="Multires", sculpt=7, top=7,
                 corners=6144, verts=1538, label="J01B_before_publish")
        b = dict(a, pending_coords=0, native_hash="2"*16,
                 label="J01B_after_publish")
        row = dict(label="J01B", geometry_changed=True, same_view=True,
                   edit_other_domains=[], publish_changed_fields=[])
        return [
            "[T15_JOURNAL_BASELINE] window=4 status=0 samples=25958400",
            "[MULTIRES_BASE_AUDIT] " + json.dumps(a),
            "T15_FOLLOWUP_PUBLISH_BEGIN J01B",
            f"[T15_JOURNAL_COVERAGE] window=4 status={status} reason=0 samples={SAMPLES} "
            f"changed_samples={changed} changed_grids=1 coords_pending=1 sample_checked=1 "
            "missing_grids=0 missing_pbvh=0 missing_samples=0 outside_pbvh=0 nonfinite=0",
            "T15_FOLLOWUP_PUBLISH_END J01B",
            "[MULTIRES_BASE_AUDIT] " + json.dumps(b),
            "T15_FOLLOWUP_RESULT " + json.dumps(row),
        ]

    def test_positive(self):
        r = analyze(self.fixture())
        self.assertEqual(r["cases"]["J01B"]["journal"], "NONZERO_COVERED")
        self.assertFalse(r["release_acceptance"])

    def test_vacuous(self):
        self.assertEqual(analyze(self.fixture(0))["cases"]["J01B"]["journal"], "INCONCLUSIVE")

    def test_unobserved_capture(self):
        self.assertEqual(analyze(self.fixture()[1:])["cases"]["J01B"]["journal"], "INCONCLUSIVE")

    def test_mismatch(self):
        self.assertEqual(analyze(self.fixture(status=2))["cases"]["J01B"]["journal"], "MISMATCH")

    def direct_fixture(self, hook=True):
        lines = self.fixture()
        row = json.loads(lines[-1].split(" ", 1)[1])
        row["publish_mode"] = "native_t151"
        lines[-1] = "T15_FOLLOWUP_RESULT " + json.dumps(row)
        if hook:
            lines.insert(4, "[T151_GEOMETRY_PROBE] result=OBSERVED invoked_flush=1 "
                         "flush_ok=1 preserved=1 same_view=1 clean=1 baseline_active=1 "
                         "owner=2 view=3 authority=0")
        return lines

    def test_direct_native_hook(self):
        r = analyze(self.direct_fixture())["cases"]["J01B"]
        self.assertEqual(r["journal"], "NONZERO_COVERED")
        self.assertTrue(r["baseline_active_after"])

    def test_direct_missing_hook(self):
        r = analyze(self.direct_fixture(False))["cases"]["J01B"]
        self.assertEqual(r["journal"], "INCONCLUSIVE")

    def test_direct_inconclusive_hook(self):
        lines = self.direct_fixture()
        lines[4] = lines[4].replace("preserved=1", "preserved=0")
        self.assertEqual(analyze(lines)["cases"]["J01B"]["journal"], "INCONCLUSIVE")

    def test_shadow_mismatch_not_hidden(self):
        lines = self.direct_fixture()
        lines.insert(4, "[T15_NATIVE_STAGE] result=MISMATCH grids=8 samples=33800 "
                        "bit_changed=1 nonfinite=0")
        lines.insert(5, "[T15_NATIVE_REBUILD] route=HYBRID_VS_FULL result=OBSERVED "
                        "samples=25958400 bit_changed=1 nonfinite=0 max=1e-8 rms=1e-10 seam_average=1")
        r = analyze(lines)["cases"]["J01B"]
        self.assertEqual(r["stage"], "MISMATCH")
        self.assertEqual(r["rebuild"], "MISMATCH")

    def test_incomplete_cannot_claim_full(self):
        r = analyze(self.direct_fixture() + ["T15_FOLLOWUP_COMPLETE full 18"])
        self.assertFalse(r["complete"])

    def test_no_geometry_effect_not_covered(self):
        lines = self.direct_fixture()
        row = json.loads(lines[-1].split(" ", 1)[1])
        row["geometry_changed"] = False
        lines[-1] = "T15_FOLLOWUP_RESULT " + json.dumps(row)
        r = analyze(lines)["cases"]["J01B"]
        self.assertEqual(r["geometry_effect"], "NO_EFFECT")
        self.assertEqual(r["journal"], "INCONCLUSIVE")

    def seam_fixture(self, result="RECORDED", events=63, missing=0, late=False):
        lines = self.direct_fixture()
        lines[3] = lines[3].replace("missing_samples=0", f"missing_samples={missing}")
        if missing:
            lines[3] = lines[3].replace("status=1", "status=2")
        producer = (f"[T1531_SEAM_PRODUCER] result={result} position_events={events} "
                    "mask_events=0 new_samples=57 new_grids=0 authority=0")
        lines.insert(4, f"[T153_SEAM_ORACLE] window=4 trace_available=1 "
                     f"seam_position_events={events} missing_samples={missing} authority=0")
        lines.insert(2, producer)
        lines.insert(1, "T15_FOLLOWUP_CASE_BEGIN J01B")
        if late:
            lines.append(producer)
        lines.append("T15_FOLLOWUP_CASE_END J01B")
        return lines

    def test_seam_producer_nonzero_gate(self):
        r = analyze(self.seam_fixture())["cases"]["J01B"]
        self.assertEqual(r["seam_producer_gate"], "SEAM_COVERED")

    def test_seam_producer_still_missing(self):
        r = analyze(self.seam_fixture(missing=1))["cases"]["J01B"]
        self.assertEqual(r["seam_producer_gate"], "MISMATCH")

    def test_seam_producer_vacuous(self):
        r = analyze(self.seam_fixture(events=0))["cases"]["J01B"]
        self.assertEqual(r["seam_producer_gate"], "INCONCLUSIVE")

    def test_seam_producer_fallback(self):
        r = analyze(self.seam_fixture(result="FULL_FALLBACK"))["cases"]["J01B"]
        self.assertEqual(r["seam_producer_gate"], "FALLBACK")

    def test_seam_producer_late_write(self):
        r = analyze(self.seam_fixture(late=True))["cases"]["J01B"]
        self.assertEqual(r["seam_producer_gate"], "INCONCLUSIVE")

    def dependency_fixture(self, mode=3, with_geometry=True):
        pos = 2 if with_geometry else 0
        mask = 0 if mode == 0 else 2
        before = json.loads(self.fixture()[1].split(" ", 1)[1])
        before.update(label="T1532_before", pending_coords=0, native_words=777)
        after = dict(before, label="T1532_after")
        if pos:
            after.update(native_hash="2"*16, surface_hash="b"*16)
        if mask:
            after.update(mask_master_hash="b"*16, mask_live_hash="b"*16)
        overflow = int(mode == 3)
        row = dict(result="OBSERVED", case=mode, changed_pos=pos, changed_mask=mask,
                   node_a=3, node_b=5, missing_pos_node=0, missing_mask_node=0,
                   bad_bounds=0, mask_outside_pair=0, nonfinite=0, mask_flags_ok=1,
                   target_pos=int(bool(pos)), target_mask=int(bool(mask)),
                   missing_sample=overflow, missing_grid_slots=overflow,
                   fallback=overflow, all_leaves_pos=overflow, all_leaves_mask=overflow,
                   pos_overflow=overflow, mask_overflow=overflow)
        pub = dict(result="OBSERVED", case=mode, clean=1, preserved=int(bool(pos)),
                   live_diff=0, mask_diff=0, master_mask_diff=0)
        def record(tag, row):
            return tag + " " + " ".join(f"{k}={v}" for k, v in row.items())
        lines = [f"T1532_DEPENDENCY_BEGIN {mode}",
                 "[MULTIRES_BASE_AUDIT] " + json.dumps(before),
                 record("[T1532_DEPENDENCY]", row)]
        if overflow:
            lines.append("[T1532_FALLBACK_SYNC] positions_full=1 masks_full=1 "
                         "coords_pending=1 masks_pending=1")
        lines.extend([record("[T1532_PUBLICATION]", pub),
                      "[MULTIRES_BASE_AUDIT] " + json.dumps(after),
                      f"T1532_DEPENDENCY_COMPLETE {mode}"])
        return lines

    def test_dependency_overflow(self):
        lines = self.dependency_fixture()
        self.assertEqual(analyze_dependency(lines)["status"], "OBSERVED")
        self.assertEqual(analyze_dependency([x for x in lines if
                         not x.startswith("[T1532_FALLBACK_SYNC]")])["status"], "FAIL")

    def test_dependency_mask_only(self):
        self.assertEqual(analyze_dependency(self.dependency_fixture(1, False))["status"],
                         "OBSERVED")
        self.assertEqual(analyze_dependency(self.dependency_fixture(1, True))["status"],
                         "MASK_WITH_GEOMETRY")

    def test_dependency_geometry_and_mixed(self):
        for mode in (0, 2):
            self.assertEqual(analyze_dependency(self.dependency_fixture(mode))["status"],
                             "OBSERVED")

    def test_dependency_incomplete(self):
        r = analyze_dependency(["T1532_DEPENDENCY_BEGIN 3"])
        self.assertEqual(r["status"], "INCOMPLETE")

    def test_dependency_failure(self):
        r = analyze_dependency(["T1532_DEPENDENCY_BEGIN 3",
                                "[T1532_DEPENDENCY] result=FAIL reason=scope"])
        self.assertEqual(r["status"], "FAIL")

    def test_dependency_missing_fingerprints(self):
        r = analyze_dependency(["T1532_DEPENDENCY_BEGIN 0",
                                "[T1532_DEPENDENCY] result=OBSERVED case=0",
                                "[T1532_PUBLICATION] result=OBSERVED case=0",
                                "T1532_DEPENDENCY_COMPLETE 0"])
        self.assertEqual(r["status"], "INCOMPLETE")

    def test_mask_drift(self):
        lines = self.fixture()
        row = json.loads(lines[5].split(" ", 1)[1])
        row["mask_master_hash"] = "b" * 16
        lines[5] = "[MULTIRES_BASE_AUDIT] " + json.dumps(row)
        self.assertEqual(analyze(lines)["cases"]["J01B"]["journal"], "INCONCLUSIVE")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stdout", nargs="?")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        unittest.main(argv=[__file__])
    elif args.stdout:
        print(json.dumps(analyze(Path(args.stdout).read_text(
            encoding="utf-8-sig", errors="strict").splitlines()), indent=2))
    else:
        parser.error("provide stdout or --self-test")
