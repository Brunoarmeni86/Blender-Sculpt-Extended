"""Host-side tests for PERF01 pilot reporting, not Blender runtime tests."""
import json
import unittest
from run_perf01_layer_pilot import evidence, timing_summary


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
    def test_routes(self):
        for route in ("GLOBAL", "STAGED", "REJECT"):
            with self.subTest(route=route):
                row = evidence(fixture_log(route), route, 1)
                self.assertEqual(row["result"], "OBSERVED_REVIEW_REQUIRED")
                self.assertEqual(row["explicit_route_exercised"], 1)
                self.assertFalse(row["full_surface_parity_verified"])
        self.assertEqual(evidence(fixture_log("GLOBAL"), "STAGED", 1)["result"],
                         "NOT_EXERCISED")
        self.assertEqual(evidence(fixture_log(pending=False), "GLOBAL", 1)["result"],
                         "NOT_EXERCISED")

    def test_incomplete_or_corrupt(self):
        self.assertEqual(evidence("", "GLOBAL", 1)["result"], "NOT_EXERCISED")
        self.assertEqual(evidence(fixture_log(), "GLOBAL", 2)["result"], "INCOMPLETE")
        self.assertEqual(evidence(fixture_log(changed=False), "GLOBAL", 1)["result"], "FAIL")
        self.assertEqual(evidence(fixture_log(protected=False), "GLOBAL", 1)["result"], "FAIL")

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


if __name__ == "__main__":
    unittest.main()
