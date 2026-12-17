import unittest
from bc2_w03_interaction_plan import plan,schedule
from bc2_w03_interaction_bindings import bind
from bc2_w03_interaction_dependencies import audit
from bc2_w03_interaction_results import aggregate

class InteractionTests(unittest.TestCase):
    def test_schedule(self):
        p=plan()
        runs=schedule(p)
        self.assertEqual(len(runs),225)
        self.assertEqual(len(p["rows"]),71)
        self.assertEqual(len({(r["domain"],r["case"],r["repeat"]) for r in runs}),225)
        self.assertFalse(p["execution_allowed"])
    def test_bindings(self):
        rows=bind()["runs"]
        self.assertEqual(len(rows),225)
        self.assertTrue(all(r["workloads"] and not r["missing_scripts"] and not r["execution_allowed"] for r in rows))
    def test_dependencies(self):
        r=audit()
        self.assertFalse(r["issues"])
        self.assertTrue(r["aliases"])
        self.assertFalse(r["execution_allowed"])
    def test_missing(self):
        self.assertEqual(aggregate([])["status"],"INCOMPLETE")
    def test_complete_synthetic(self):
        rows=[dict(r,status="REVIEW_REQUIRED",native_route_witness=True,geometry_parity=True,elapsed_s=1) for r in schedule(plan())]
        result=aggregate(rows)
        self.assertEqual(result["status"],"REVIEW_REQUIRED")
        self.assertFalse(result["qualification"])
        self.assertEqual(aggregate(rows+[rows[0]])["status"],"INCOMPLETE")
        rows[0]["flags"]={}
        self.assertEqual(aggregate(rows)["status"],"INCOMPLETE")
if __name__=="__main__": unittest.main()
