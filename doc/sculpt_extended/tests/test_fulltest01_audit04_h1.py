import unittest
from array import array
import math
import py_compile
from pathlib import Path
import run_fulltest01_audit04 as a

def snap(x=0.0, n=1.0, topology="a"):
    return array("f",[x,0,0]),topology,array("f",[n,0,0])

class H1(unittest.TestCase):
    def test_syntax(self):
        import ast
        ast.parse(Path(a.__file__).read_text(encoding="utf-8"))
    def test_bitwise(self):
        self.assertTrue(a.bitwise_equal(snap(),snap()))
        self.assertFalse(a.bitwise_equal(snap(),snap(-0.0)))
        self.assertFalse(a.bitwise_equal(snap(),snap(n=-1)))
        self.assertFalse(a.bitwise_equal(snap(),snap(topology="b")))
    def test_delta(self):
        self.assertEqual(a.delta(snap(),snap(0.5))["max"],0.5)
        self.assertEqual(a.normal_delta(snap(),snap(n=-1))["max"],2)
        with self.assertRaises(RuntimeError):
            a.delta(snap(),snap(topology="b"))
    def test_contribution(self):
        v,t=a.contribution(snap(1),snap(0.5))
        self.assertEqual(list(v),[0.5,0,0])
        self.assertEqual(t,"a")
        with self.assertRaises(RuntimeError):
            a.contribution(snap(),snap(topology="b"))
    def test_aggregation(self):
        for rows,expected in [
            ({"a":a.check(True),"b":a.unknown("disabled","SKIPPED")},"PASS"),
            ({"a":a.check(True),"b":a.unknown("missing")},"NOT_OBSERVABLE"),
            ({"a":a.check(False),"b":a.unknown("missing")},"FAIL"),
            ({"a":a.unknown("disabled","SKIPPED")},"NOT_OBSERVABLE")]:
            self.assertEqual(a.section(rows)["status"],expected)
    def test_guard(self):
        self.assertEqual(a.guarded(lambda:a.delta(snap(),snap(topology="b")))["status"],"FAIL")

if __name__=="__main__":
    unittest.main()
