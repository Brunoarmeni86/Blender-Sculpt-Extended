import unittest
from bc2_w03_e5_log_probe import extract, compare

class DiagnosticTests(unittest.TestCase):
    def test_budget_violation(self):
        result = compare("R01", [], ["[LAYER_WEIGHT_MULTI_V01] used_mib=9 budget_mib=8"])
        self.assertEqual(result["status"], "FAIL")
        self.assertFalse(result["qualification"])
    def test_missing_marker(self):
        self.assertEqual(compare("R02", [], ["unrelated"])["status"], "NO_ON_MARKER")
    def test_startup_marker_not_qualification(self):
        result = compare("R02", [], ["[MULTIRES_STARTUP_REUSE_V02] stage=RESTORE_PREFLIGHT ready=1"])
        self.assertEqual(result["status"], "REVIEW_REQUIRED")
        self.assertFalse(result["qualification"])
    def test_extract_fields(self):
        rows = extract("R01", ["noise", "[LAYER_WEIGHT_MULTI_V01] entries=2 invalidated=1"])
        self.assertEqual(rows[0]["line"], 2)
        self.assertEqual(rows[0]["fields"], {"entries":"2", "invalidated":"1"})
    def test_valid_budget(self):
        result = compare("R01", [], ["[LAYER_WEIGHT_MULTI_V01] used_mib=4 budget_mib=8"])
        self.assertEqual(result["status"], "REVIEW_REQUIRED")
        self.assertFalse(result["qualification"])

if __name__ == "__main__":
    unittest.main()
