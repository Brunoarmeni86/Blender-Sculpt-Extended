import copy
import unittest
from bc2_w03_interaction_atomicity import DOMAINS, compare_snapshots

class AtomicityTests(unittest.TestCase):
    def setUp(self):
        self.before = dict(schema="bc2-native-atomicity-v1", source_pin="abc",
                           transaction_id="tx", pid=42, phase="BEFORE",
                           digests={k: "a"*64 for k in DOMAINS})
        self.after = copy.deepcopy(self.before)
        self.after.update(phase="AFTER", outcome="FAILURE")

    def test_equal_not_qualified(self):
        r = compare_snapshots(self.before, self.after)
        self.assertTrue(r["digest_parity"])
        self.assertEqual(r["status"], "REVIEW_REQUIRED")
        self.assertFalse(r["release_qualified"])

    def test_each_domain_mutation(self):
        for key in DOMAINS:
            with self.subTest(key=key):
                after = copy.deepcopy(self.after)
                after["digests"][key] = "b"*64
                self.assertEqual(compare_snapshots(self.before, after)["status"], "FAIL")

    def test_missing_digest(self):
        del self.after["digests"]["dirty_journal"]
        r = compare_snapshots(self.before, self.after)
        self.assertFalse(r["digest_parity"])
        self.assertIn("dirty_journal", r["missing"])

    def test_invalid_digest(self):
        self.after["digests"]["mask"] = "invalid"
        self.assertFalse(compare_snapshots(self.before, self.after)["digest_parity"])

    def test_process_mismatch(self):
        self.after["pid"] = 43
        self.assertEqual(compare_snapshots(self.before, self.after)["status"], "FAIL")

    def test_wrong_outcome(self):
        self.after["outcome"] = "SUCCESS"
        self.assertFalse(compare_snapshots(self.before, self.after)["digest_parity"])

if __name__ == "__main__":
    unittest.main()
