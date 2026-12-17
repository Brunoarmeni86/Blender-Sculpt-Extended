import unittest, tempfile, json
from pathlib import Path
from bc2_w03_statistics import compare, describe
from bc2_w03_telemetry import summarize
from bc2_w03_review_gate import review, REQUIRED

class StatisticsTests(unittest.TestCase):
    def test_matched(self):
        r=compare({1:10,2:12,3:14},{1:5,2:6,3:7})
        self.assertEqual(r["median_speedup"],2)
        self.assertEqual(r["median_reduction_pct"],50)
    def test_mismatch(self):
        with self.assertRaises(ValueError): compare({1:1},{2:1})
    def test_invalid(self):
        with self.assertRaises(ValueError): describe([float("nan")])
    def test_incomplete(self):
        self.assertEqual(compare({1:1},{1:1})["status"],"INCOMPLETE")
    def test_gate(self):
        s=compare({1:10,2:10,3:10},{1:5,2:5,3:5})
        self.assertEqual(review({},s,s)["status"],"BLOCKED")
        r=review(dict.fromkeys(REQUIRED,True),s,s)
        self.assertEqual(r["status"],"ELIGIBLE_FOR_MANUAL_REVIEW")
        self.assertFalse(r["production_promotion"])
    def test_telemetry(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)/"samples.jsonl"
            rows=[dict(monotonic_s=1,rss_bytes=None,gpu_device_mib=None),dict(monotonic_s=3,rss_bytes=100,gpu_device_mib=[20,30])]
            p.write_text("\n".join(map(json.dumps,rows)),encoding="utf-8")
            r=summarize(p)
            self.assertEqual(r["rss_peak_bytes"],100)
            self.assertEqual(r["rss_samples"],1)
            self.assertEqual(r["gpu_device_peak_mib"],[20,30])
            self.assertEqual(r["sample_span_s"],2)
            self.assertIsNone(r["gpu_process_peak_mib"])
if __name__=="__main__": unittest.main()
