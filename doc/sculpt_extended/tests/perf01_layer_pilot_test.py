"""Host-side tests for PERF01 pilot reporting, not Blender runtime tests."""
import json
import unittest
from run_perf01_layer_pilot import layer_commit_evidence, timing_summary


def fixture_log(route="GLOBAL", changed=True, protected=True, pending=True):
    rows = []
    def fp(label, grid_hash, pending_coords, native_hash="base"):
        rows.extend(("[MULTIRES_AUDIT_BEGIN] " + json.dumps(label),
                     "[MULTIRES_LAYER_AUDIT] " + json.dumps({"grids_hash": grid_hash}),
                     "[MULTIRES_BASE_AUDIT] " + json.dumps(dict(
                         label=label, native_hash=native_hash, cage_hash="cage",
                         mask_base_hash="mb", mask_master_hash="mm",
                         visibility_base_hash="vb", visibility_master_hash="vm",
                         pending_coords=int(pending_coords), invalid=0))))
    fp("INITIAL", "before", False)
    fp("EDITED_0", "before", pending)
    rows.append("PERF01_COMMIT_BEGIN 0")
    if route == "STAGED":
        rows.append("[PERF02_LAYER_PUBLISH] result=COMMITTED")
    else:
        if route == "REJECT":
            rows.append("[PERF02_LAYER_PUBLISH] result=REFUSED")
        rows.append("[LAYER_COMMIT_ROUTE] route=GLOBAL")
    rows.append("PERF01_COMMIT_END 0")
    fp("AFTER_0", "after" if changed else "before", False,
       "base" if protected else "changed")
    return "\n".join(rows)


class PilotTests(unittest.TestCase):
    def test_regional_route_evidence(self):
        from run_perf01_layer_pilot import regional_eval_evidence
        tiled = "[PERF06_REGIONAL_EVAL] route=TILED native_derivatives=1 requested_tiles=1 repairs=3"
        baseline = "[PERF06_REGIONAL_EVAL] route=FACE_BATCH native_derivatives=1 requested_tiles=0 repairs=0"
        self.assertEqual(regional_eval_evidence(tiled, True, True)["result"], "OBSERVED_REVIEW_REQUIRED")
        self.assertTrue(regional_eval_evidence(tiled, True, True)["repair_exercised"])
        self.assertFalse(regional_eval_evidence(baseline, False, True)["repair_exercised"])
        self.assertEqual(regional_eval_evidence(baseline, False, True)["result"], "OBSERVED_REVIEW_REQUIRED")
        for log in ("", tiled.replace("TILED", "FACE_BATCH"), tiled.replace("native_derivatives=1", "native_derivatives=0"),
                    tiled + "\n" + baseline):
            self.assertEqual(regional_eval_evidence(log, True, True)["result"], "NOT_EXERCISED_OR_MISMATCH")

    def test_routes(self):
        for route in ("GLOBAL", "STAGED", "REJECT"):
            with self.subTest(route=route):
                row = layer_commit_evidence(fixture_log(route), route, 1)
                self.assertEqual(row["result"], "OBSERVED_REVIEW_REQUIRED")
                self.assertEqual(row["explicit_route_exercised"], 1)
                self.assertFalse(row["full_surface_parity_verified"])
        self.assertEqual(layer_commit_evidence(fixture_log("GLOBAL"), "STAGED", 1)["result"],
                         "NOT_EXERCISED")
        self.assertEqual(layer_commit_evidence(fixture_log(pending=False), "GLOBAL", 1)["result"],
                         "NOT_EXERCISED")

    def test_incomplete_or_corrupt(self):
        self.assertEqual(layer_commit_evidence("", "GLOBAL", 1)["result"], "NOT_EXERCISED")
        self.assertEqual(layer_commit_evidence(fixture_log(), "GLOBAL", 2)["result"], "INCOMPLETE")
        self.assertEqual(layer_commit_evidence(fixture_log(changed=False), "GLOBAL", 1)["result"], "FAIL")
        self.assertEqual(layer_commit_evidence(fixture_log(protected=False), "GLOBAL", 1)["result"], "FAIL")

    def test_exclude_first_from_warm(self):
        rows = [dict(stroke_ms=i, commit_ms=i, update_ms=i, total_ms=3*i)
                for i in (100, 1, 2, 3)]
        row = timing_summary(rows)
        self.assertEqual(row["warm_count"], 3)
        self.assertEqual(row["stroke_ms"]["median"], 2)
        self.assertEqual(row["stroke_ms"]["p95"], 3)


    def test_reconstruction_hard_invariants(self):
        from run_perf01_layer_pilot import reconstruction_integrity
        valid = dict(status="MEASURED", exact_protection=True, nonfinite_samples=0)
        self.assertTrue(reconstruction_integrity({"a": valid}))
        self.assertFalse(reconstruction_integrity({}))
        for invalid in (dict(valid, status="NOT_AVAILABLE"),
                        dict(valid, exact_protection=False),
                        dict(valid, nonfinite_samples=1)):
            self.assertFalse(reconstruction_integrity({"a": valid, "b": invalid}))


    def test_base_sparse_observation_is_not_coverage(self):
        from run_perf01_layer_pilot import base_sparse_evidence
        rows = []
        def fp(label, native, pending):
            rows.append("[MULTIRES_BASE_AUDIT] " + json.dumps(dict(
                label=label, native_hash=native, cage_hash="cage",
                mask_base_hash="mb", mask_master_hash="mm",
                visibility_base_hash="vb", visibility_master_hash="vm",
                pending_coords=int(pending), invalid=0)))
        fp("INITIAL", "before", False)
        fp("EDITED_0", "before", True)
        rows.extend(("PERF01_COMMIT_BEGIN 0",
                     "[PERF02_SPARSE_ARM] result=ARMED window=1 dense_baseline=0 authority=0",
                     "[PERF02_SPARSE_OBSERVE] result=OBSERVED_UNVERIFIED changed_samples=2 dense_baseline=0 authority=0",
                     "[T151_GEOMETRY_PROBE] result=OBSERVED",
                     "PERF01_COMMIT_END 0"))
        fp("AFTER_0", "after", False)
        result = base_sparse_evidence("\n".join(rows), "BASE_SPARSE", 1)
        self.assertEqual(result["result"], "OBSERVED_REVIEW_REQUIRED")
        self.assertFalse(result["coverage_verified"])
        self.assertFalse(result["production_authority"])
        off = "\n".join(row for row in rows if not row.startswith("[PERF02_"))
        self.assertEqual(base_sparse_evidence(off, "BASE_OFF", 1)["result"],
                         "OBSERVED_REVIEW_REQUIRED")
        self.assertEqual(base_sparse_evidence(off, "BASE_SPARSE", 1)["result"],
                         "NOT_EXERCISED")


    def test_layer_observation_requires_matching_window(self):
        from run_perf01_layer_pilot import layer_observation_evidence
        arm = "[T1539_PREWRITE_ARM] result=ARMED window=8"
        match = "[T1539_PREWRITE_SHADOW] result=MATCH_NET_SHADOW window=8 changed_samples=3"
        parity = "[T1539_SPARSE_COVERAGE_CANDIDATE] result=MATCH window=8"
        self.assertEqual(layer_observation_evidence("\n".join((arm, match, parity)), "dense")["windows"], ["8"])
        self.assertEqual(layer_observation_evidence("\n".join((arm, match, parity.replace("=8", "=9"))), "dense")["result"], "NOT_EXERCISED")
        sparse = "\n".join(("[PERF02_SPARSE_ARM] result=ARMED window=2",
                            "[PERF02_SPARSE_OBSERVE] result=OBSERVED_UNVERIFIED window=2 changed_samples=4"))
        row = layer_observation_evidence(sparse, "sparse")
        self.assertEqual(row["windows"], ["2"])
        self.assertFalse(row["production_authority"])

    def test_grid_zero_compaction_does_not_hide_changed_values(self):
        from run_perf01_layer_pilot import layer_grid_compare
        a = dict(allocated="1", nonzero="0", exact="old", logical="zero")
        b = dict(allocated="0", nonzero="0", exact="new", logical="zero")
        c = dict(allocated="1", nonzero="1", exact="new", logical="nonzero")
        row = layer_grid_compare(dict(complete=True, rows={(0, 0): a}),
                                 dict(complete=True, rows={(0, 0): b}))
        self.assertEqual(row["allocated_zero_compactions"], 1)
        self.assertEqual(row["logical_changed"], [])
        self.assertEqual(row["exact_changed"], [[0, 0]])
        row = layer_grid_compare(dict(complete=True, rows={(0, 0): a}),
                                 dict(complete=True, rows={(0, 0): c}))
        self.assertEqual(row["logical_changed"], [[0, 0]])
        self.assertEqual(layer_grid_compare(None, None)["result"], "NOT_AVAILABLE")


    def test_strength_payload_excludes_weight_metadata_but_requires_exact_storage(self):
        from run_perf01_layer_pilot import strength_payload_stable
        evidence = dict(result="MEASURED", logical_changed=[], exact_changed=[],
                        allocation_changed=[], l0_equal=True, metadata_equal=False)
        self.assertTrue(strength_payload_stable(evidence))
        for key in ("logical_changed", "exact_changed", "allocation_changed"):
            self.assertFalse(strength_payload_stable(dict(evidence, **{key: [[0, 0]]})))
        self.assertFalse(strength_payload_stable(dict(evidence, l0_equal=False)))
        self.assertFalse(strength_payload_stable(dict(evidence, l0_equal=None)))
        self.assertFalse(strength_payload_stable(dict(evidence, result="NOT_AVAILABLE")))

    def test_protection_classes_need_distinct_exercise(self):
        from run_perf01_layer_pilot import protection_classes_exercised
        row = dict(selected_full=2, selected_hidden=1, selected_partial=3,
                   selected_protected=3, fully_masked=5, hidden=4, partial=10)
        self.assertTrue(protection_classes_exercised(row))
        for key in ("selected_full", "selected_hidden", "selected_partial"):
            self.assertFalse(protection_classes_exercised(dict(row, **{key: 0})))
        self.assertFalse(protection_classes_exercised(dict(row, selected_protected=2)))
        self.assertFalse(protection_classes_exercised(None))

    def test_protected_fixture_requires_actual_motion_and_unchanged_protected_coordinates(self):
        from run_perf01_layer_pilot import protected_brush_evidence
        row = dict(status="MEASURED", exact_protection=True, nonfinite_samples=0,
                   protected_changed=0, fully_masked_before=3, hidden_before=3,
                   partially_masked_before=3, unprotected_changed=5)
        self.assertTrue(protected_brush_evidence({"stroke": row}, {"commit": row}))
        for key, value in (("protected_changed", 1), ("fully_masked_before", 0),
                           ("hidden_before", 0), ("partially_masked_before", 0),
                           ("unprotected_changed", 0), ("exact_protection", False)):
            self.assertFalse(protected_brush_evidence(
                {"stroke": dict(row, **{key: value})}, {"commit": row}))
        self.assertFalse(protected_brush_evidence({}, {"commit": row}))

    def test_publication_readiness_refuses_each_missing_gate(self):
        from run_perf01_layer_pilot import canonical_publication_readiness
        row = dict(result="EXACT", closure_exact=True, position_preview_exact=True,
                   normal_oracle_exact=True, normal_preview_exact=True,
                   pbvh_preview_exact=True, bounds_preview_exact=True,
                   normal_queue_fully_covered=True, pbvh_restitch_queue_union_exact=True,
                   protection_exercised_exact=True, protection_classes_exercised=True)
        self.assertEqual(canonical_publication_readiness(row)["result"],
                         "DIAGNOSTIC_GATES_MET")
        self.assertFalse(canonical_publication_readiness(row)["production_authority"])
        for key in row:
            missing = dict(row)
            del missing[key]
            self.assertEqual(canonical_publication_readiness(missing)["result"], "BLOCKED")
        self.assertEqual(canonical_publication_readiness(
            dict(row, pbvh_restitch_queue_union_exact=False))["result"], "BLOCKED")

    def test_semantic_classification_requires_metadata_and_l0(self):
        from run_perf01_layer_pilot import classify_layer_semantics as classify
        evidence = dict(result="MEASURED", logical_changed=[], exact_changed=[],
                        allocation_changed=[[0, 0]], allocated_zero_compactions=1,
                        metadata_equal=True, l0_equal=True)
        self.assertEqual(classify(["layer_hash"], evidence),
                         "OBSERVED_ZERO_COMPACTION_EQUIVALENCE")
        for key in ("metadata_equal", "l0_equal"):
            self.assertEqual(classify(["layer_hash"], dict(evidence, **{key: False})),
                             "METADATA_OR_L0_MISMATCH")
            self.assertEqual(classify(["layer_hash"], dict(evidence, **{key: None})),
                             "INCOMPLETE")
        self.assertEqual(classify(["layer_hash", "mask_hash"], evidence),
                         "OTHER_CAPTURED_CHANNEL_MISMATCH")
        self.assertEqual(classify(["layer_hash"], dict(evidence, exact_changed=[[0, 0]])),
                         "EXACT_GRID_HASH_MISMATCH")

    def test_grid_snapshot_refuses_duplicate_missing_and_invalid_records(self):
        from run_perf01_layer_pilot import layer_grid_snapshots, layer_grid_compare
        h = "0123456789abcdef"
        begin = '[MULTIRES_AUDIT_BEGIN] "REOPEN"'
        grid = ("[PERF03_LAYER_GRID] layer=0 grid=0 allocated=0 valid=1 "
                f"exact={h} logical={h} nonzero=0 negative_zero=0 invalid=0")
        layer = "[MULTIRES_LAYER_AUDIT] " + json.dumps(
            dict(index=0, payload_read=1, invalid=0, l0_hash=h))
        base = "[MULTIRES_BASE_AUDIT] " + json.dumps(
            dict(label="REOPEN", layers=1, corners=1, invalid=0, metadata_hash=h))
        records = [begin, grid, layer, base]
        snap = layer_grid_snapshots("\n".join(records))["REOPEN"]
        self.assertTrue(snap["complete"])
        self.assertTrue(layer_grid_compare(snap, snap)["metadata_equal"])
        self.assertTrue(layer_grid_compare(snap, snap)["l0_equal"])
        for bad in ([begin, grid, grid, layer, base],
                    [begin, grid, base], [grid, layer, base],
                    records + records, [begin, grid + " allocated=0", layer, base],
                    [begin, grid.replace("nonzero=0", "nonzero=1"), layer, base]):
            self.assertFalse(layer_grid_snapshots("\n".join(bad))["REOPEN"]["complete"])

    def test_persistence_classification_does_not_conflate_hashes(self):
        from run_perf01_layer_pilot import classify_layer_persistence as classify
        base = dict(result="MEASURED", logical_changed=[], exact_changed=[],
                    allocation_changed=[[0, 0]], allocated_zero_compactions=1)
        self.assertEqual(classify(["layer_hash"], base),
                         "RAW_HASH_WITH_ZERO_COMPACTION_OBSERVED")
        self.assertEqual(classify(["layer_hash"], dict(base, exact_changed=[[0, 0]])),
                         "EXACT_GRID_HASH_MISMATCH")
        self.assertEqual(classify(["layer_hash"], dict(base, logical_changed=[[0, 0]])),
                         "LOGICAL_GRID_HASH_MISMATCH")
        self.assertEqual(classify(["layer_hash", "colors_hash"], base),
                         "OTHER_CAPTURED_CHANNEL_MISMATCH")
        self.assertEqual(classify(["layer_hash"], None), "GRID_EVIDENCE_INCOMPLETE")
        self.assertEqual(classify(["layer_hash"], dict(base, allocation_changed=[])),
                         "RAW_HASH_UNEXPLAINED")
        self.assertEqual(classify([], base), "ALLOCATION_CHANGED_WITHOUT_RAW_HASH_CHANGE")
        self.assertEqual(classify([], dict(base, allocation_changed=[])),
                         "OBSERVED_HASHES_MATCH")


    def test_canonical_oracle_requires_every_explicit_commit(self):
        from run_perf01_layer_pilot import canonical_oracle_evidence
        def window(i):
            return ("PERF01_COMMIT_BEGIN %d\n" % i +
                    "[PERF06_CANONICAL_INTERIOR_ORACLE] result=EXACT samples=9 bit_changed=0 nonfinite=0 authority=0\n" +
                    "[PERF06_CANONICAL_SEAM_ORACLE] result=EXACT samples=16 bit_changed=0 nonfinite=0 authority=0\n" +
                    "[PERF06_CANONICAL_COVERAGE_ORACLE] result=EXACT samples=100 bit_changed=0 nonfinite=0 changed_inside=7 authority=0\n" +
                    "[PERF06_CANONICAL_CLOSURE_ORACLE] result=EXACT local=16 global=16 authority=0\n" +
                    "[PERF06_CANONICAL_PREVIEW] result=EXACT targets=25 samples=125 bit_changed=0 nonfinite=0 live_stores=0 authority=0\n" +
                    "PERF01_COMMIT_END %d\n" % i)
        log = window(0) + window(1) + window(2)
        self.assertEqual(canonical_oracle_evidence(log, 3)["result"], "EXACT")
        self.assertTrue(canonical_oracle_evidence(log, 3)["position_preview_exact"])
        bad_preview = log.replace("live_stores=0", "live_stores=1")
        self.assertEqual(canonical_oracle_evidence(bad_preview, 3)["result"], "EXACT")
        self.assertFalse(canonical_oracle_evidence(bad_preview, 3)["position_preview_exact"])
        for invalid in ("", window(0), log + window(0),
                        log.replace("bit_changed=0", "bit_changed=1"),
                        log.replace("samples=16", "samples=0"),
                        log.replace("global=16", "global=15"),
                        log.replace("changed_inside=7", "changed_inside=0"),
                        log.replace("COVERAGE_ORACLE", "MISSING_ORACLE"),
                        log.replace("nonfinite=0", "nonfinite=1"),
                        log.replace("PERF01_COMMIT_END 1", "PERF01_COMMIT_END 7")):
            self.assertNotEqual(canonical_oracle_evidence(invalid, 3)["result"], "EXACT")


    def test_canonical_records_reject_ambiguous_evidence(self):
        from run_perf01_layer_pilot import canonical_oracle_evidence
        body = (
            "[PERF06_CANONICAL_INTERIOR_ORACLE] result=EXACT samples=9 bit_changed=0 nonfinite=0 authority=0\n"
            "[PERF06_CANONICAL_SEAM_ORACLE] result=EXACT samples=16 bit_changed=0 nonfinite=0 authority=0\n"
            "[PERF06_CANONICAL_COVERAGE_ORACLE] result=EXACT samples=100 bit_changed=0 nonfinite=0 changed_inside=7 authority=0\n"
            "[PERF06_CANONICAL_CLOSURE_ORACLE] result=EXACT local=16 global=16 authority=0\n"
            "[PERF06_CANONICAL_RETAINED_ASSETS] result=REUSED reason=asset_identity prepare_ms=0.1 authority=0\n")
        def window(i, payload=body):
            return "PERF01_COMMIT_BEGIN %d\n%sPERF01_COMMIT_END %d\n" % (i, payload, i)
        for log in (window(0), window(0).replace("\n", "\r\n")):
            report = canonical_oracle_evidence(log, 1)
            self.assertEqual(report["result"], "EXACT")
            self.assertTrue(report["retained_assets_observed"])
        for bad in (
                body.replace("samples=9", "samples=0 samples=9"),
                body.replace("authority=0", "authority=1", 1),
                body.replace("authority=0", "", 1),
                body.replace("changed_inside=7", "changed_inside=101"),
                body.replace("local=16", "local=bad"),
                body + "[PERF06_CANONICAL_CLOSURE_ORACLE] malformed\n",
                body + "[PERF06_CANONICAL_INTERIOR_ORACLE]\n"):
            self.assertNotEqual(canonical_oracle_evidence(window(0, bad), 1)["result"], "EXACT")
        nested = "PERF01_COMMIT_BEGIN 0\nPERF01_COMMIT_BEGIN 1\n" + body + "PERF01_COMMIT_END 1\nPERF01_COMMIT_END 0\n"
        for log in (nested, window(1) + window(0), window(0) + window(1) + window(2)):
            self.assertNotEqual(canonical_oracle_evidence(log, 2)["result"], "EXACT")
        for bad in (
                body.replace("reason=asset_identity", "reason=wrong reason=asset_identity"),
                body.replace("prepare_ms=0.1 authority=0", "prepare_ms=0.1 authority=1"),
                body + "[PERF06_CANONICAL_RETAINED_ASSETS]\n"):
            report = canonical_oracle_evidence(window(0, bad), 1)
            self.assertEqual(report["result"], "EXACT")
            self.assertFalse(report["retained_assets_observed"])
            self.assertFalse(report["production_authority"])


    def test_retained_allocation_fallback_keeps_position_evidence_separate(self):
        from run_perf01_layer_pilot import canonical_oracle_evidence
        log = """PERF01_COMMIT_BEGIN 0
[PERF06_CANONICAL_INTERIOR_ORACLE] result=EXACT samples=9 bit_changed=0 nonfinite=0 authority=0
[PERF06_CANONICAL_SEAM_ORACLE] result=EXACT samples=16 bit_changed=0 nonfinite=0 authority=0
[PERF06_CANONICAL_COVERAGE_ORACLE] result=EXACT samples=100 bit_changed=0 nonfinite=0 changed_inside=7 authority=0
[PERF06_CANONICAL_CLOSURE_ORACLE] result=EXACT local=16 global=16 authority=0
[PERF06_CANONICAL_RETAINED_ASSETS] result=FRESH_FALLBACK reason=retained_allocation_failure prepare_ms=0.1 authority=0
PERF01_COMMIT_END 0
"""
        report = canonical_oracle_evidence(log, 1)
        self.assertEqual(report["result"], "EXACT")
        self.assertFalse(report["retained_assets_observed"])
        self.assertFalse(report["production_authority"])

    def test_perf06_audit02_independent_gates(self):
        from run_perf01_layer_pilot import canonical_oracle_evidence
        log = """PERF01_COMMIT_BEGIN 0
[PERF06_CANONICAL_INTERIOR_ORACLE] result=EXACT samples=9 bit_changed=0 nonfinite=0 authority=0
[PERF06_CANONICAL_SEAM_ORACLE] result=EXACT samples=16 bit_changed=0 nonfinite=0 authority=0
[PERF06_CANONICAL_COVERAGE_ORACLE] result=EXACT samples=100 bit_changed=0 nonfinite=0 changed_inside=7 authority=0
[PERF06_CANONICAL_CLOSURE_ORACLE] result=EXACT local=16 global=16 authority=0
[PERF06_CANONICAL_PREVIEW] result=EXACT targets=25 samples=125 bit_changed=0 nonfinite=0 live_stores=0 authority=0
[PERF06_CANONICAL_NORMAL_ORACLE] result=EXACT samples=25 bit_changed=0 nonfinite=0 excluded=100 authority=0
[PERF06_CANONICAL_NORMAL_PREVIEW] result=EXACT targets=25 samples=125 bit_changed=0 nonfinite=0 live_stores=0 authority=0
[PERF06_CANONICAL_PBVH_PREVIEW] result=EXACT grids=4 nodes=2 total_nodes=10 live_stores=0 authority=0
[PERF06_CANONICAL_PBVH_RESTITCH] result=EXACT faces=4 samples=125 position_changed=0 normal_changed=0 nonfinite=0 authority=0
[PERF06_CANONICAL_PROTECTION] result=EXACT_EXERCISED protected=8 selected_protected=2 fully_masked=5 hidden=3 partial=10 live_changed=0 master_changed=0 mask_changed=0 hidden_changed=0 nonfinite=0 invalid_masks=0 authority=0
[PERF06_CANONICAL_LIVE_BINDING] result=OBSERVED_MATCH authority=0
[PERF06_CANONICAL_LIVE_EVALUATOR] result=EXACT_OBSERVED samples=25 final_changed=0 limit_changed=0 du_changed=0 dv_changed=0 nonfinite=0 omitted=0 query_ms=0.1 authority=0
[PERF06_CANONICAL_RETAINED_ASSETS] result=REUSED reason=asset_identity prepare_ms=0.1 authority=0
[PERF06_CANONICAL_QUEUE_PLAN] result=OBSERVED normal_pending=2 fully_covered=2 partial=0 outside=0 bounds_pending=1 planned_bounds=3 consumed=0 authority=0
[PERF06_CANONICAL_BOUNDS_PREVIEW] result=EXACT leaves=3 ancestors=2 samples=18 bit_changed=0 nonfinite=0 untouched_changed=0 live_stores=0 authority=0
PERF01_COMMIT_END 0
"""
        report = canonical_oracle_evidence(log, 1)
        for key in ("derived_preview_exact", "pbvh_restitch_exact",
                    "protection_exercised_exact", "live_binding_observed_match",
                    "bounds_preview_exact", "normal_queue_fully_covered",
                    "live_evaluator_exact_observed", "retained_assets_observed"):
            self.assertTrue(report[key], key)
        self.assertFalse(report["production_authority"])
        for old, new, key in (
            ("selected_protected=2", "selected_protected=0", "protection_exercised_exact"),
            ("master_changed=0", "master_changed=1", "protection_exercised_exact"),
            ("normal_changed=0", "normal_changed=1", "pbvh_restitch_exact"),
            ("total_nodes=10", "total_nodes=1", "derived_preview_exact"),
            ("NORMAL_PREVIEW] result=EXACT targets=25", "NORMAL_PREVIEW] result=EXACT targets=126", "derived_preview_exact"),
            ("OBSERVED_MATCH", "NOT_ADMITTED", "live_binding_observed_match"),
            ("result=REUSED reason=asset_identity", "result=FRESH_FALLBACK reason=asset_identity_mismatch", "retained_assets_observed"),
            ("reason=asset_identity", "reason=unverified", "retained_assets_observed"),
            ("du_changed=0", "du_changed=1", "live_evaluator_exact_observed"),
            ("omitted=0", "omitted=1", "live_evaluator_exact_observed"),
            ("fully_covered=2", "fully_covered=1", "normal_queue_fully_covered"),
            ("partial=0 outside=0", "partial=0 outside=1", "normal_queue_fully_covered"),
            ("consumed=0", "consumed=1", "normal_queue_fully_covered"),
            ("untouched_changed=0", "untouched_changed=1", "bounds_preview_exact"),
            ("BOUNDS_PREVIEW] result=EXACT", "BOUNDS_PREVIEW] result=INCONCLUSIVE", "bounds_preview_exact"),
        ):
            self.assertFalse(canonical_oracle_evidence(log.replace(old, new), 1)[key], key)


if __name__ == "__main__":
    unittest.main()
