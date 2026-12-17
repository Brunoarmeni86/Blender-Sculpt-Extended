"""Synthetic tests of actual D6 coordinator control flow; no native claims."""
import contextlib
import copy
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import types
import unittest
from unittest.mock import patch
from bc2_w03_interaction_session import run_domain, validate_cycles, OUTPUT, REGISTRY
from bc2_w03_interaction_verify import expected_steps, verify_receipt

class StressTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.state = dict(object="Obj", mesh="Mesh", topology=[4,4,1], users=1, shape_keys=0,
                          object_pointer=10, mesh_pointer=20, object_uid=1, mesh_uid=2,
                          multires=[], mode="SCULPT")
        self.calls = []
    def run_mock(self, fail_at=None, discontinuity_at=None, environment_drift=False):
        def observe(bpy):
            state = copy.deepcopy(self.state)
            if discontinuity_at is not None and observer.call_count == discontinuity_at:
                state["mesh_pointer"] = 999
            return state
        def factory(path, nonce):
            def execute_case(*args):
                self.calls.append((path, nonce, os.getpid()))
                folder = next(a for a in args if isinstance(a, Path))
                folder.mkdir()
                status = "FAIL" if len(self.calls) == fail_at else "COMPLETE"
                report = {"status": status}
                (folder/OUTPUT[path]).write_text(json.dumps(report), encoding="utf-8")
                return report
            return types.SimpleNamespace(execute_case=execute_case)
        bpy = types.SimpleNamespace(app=types.SimpleNamespace(build_hash=REGISTRY["source_pin"][:12].encode()))
        with patch.dict(sys.modules, {"bpy":bpy}), \
             patch("bc2_w03_interaction_session.validate_environment",
                   side_effect=[{}, {"BLENDER_SCULPT_EXTENDED_NATIVE":"0"}] if environment_drift else None,
                   return_value={}), \
             patch("bc2_w03_interaction_session.module_for", side_effect=factory), \
             patch("bc2_w03_interaction_boundary.observe", side_effect=observe) as observer, \
             contextlib.redirect_stdout(io.StringIO()):
            return run_domain("MULTIRES", self.root/"native", cycles=3)
    def test_exact_native_loop_control_flow(self):
        payload = self.run_mock()
        self.assertEqual(len(self.calls),15)
        self.assertEqual(len({n for _,n,_ in self.calls}),15)
        self.assertEqual({p for _,_,p in self.calls},{os.getpid()})
        self.assertEqual(payload["completed_cycles"],3)
        self.assertEqual([r["cycle"] for r in payload["steps"]],[1]*5+[2]*5+[3]*5)
        self.assertEqual(verify_receipt(payload,"MULTIRES",os.getpid(),self.root/"native",3),[])
    def test_failure_stops_second_cycle(self):
        payload = self.run_mock(fail_at=7)
        self.assertEqual(len(self.calls),7)
        self.assertEqual(payload["status"],"FAIL")
        self.assertEqual(payload["completed_cycles"],1)
        self.assertTrue(verify_receipt(payload,"MULTIRES",os.getpid(),self.root/"native",3))
    def test_cross_cycle_discontinuity_stops_before_execution(self):
        payload = self.run_mock(discontinuity_at=11)
        self.assertEqual(len(self.calls),5)
        self.assertEqual(payload["status"],"FAIL")
        self.assertFalse(payload["steps"][-1]["inter_step_continuity"])
    def test_environment_drift_stops_session(self):
        payload = self.run_mock(environment_drift=True)
        self.assertEqual(len(self.calls), 1)
        self.assertEqual(payload["status"], "FAIL")
        self.assertIn("environment changed", payload["steps"][-1]["error"])
        self.assertEqual(payload["completed_cycles"], 0)

    def test_wrong_cycle_rejected(self):
        payload = self.run_mock()
        payload["steps"][5]["cycle"]=1
        self.assertTrue(verify_receipt(payload,"MULTIRES",os.getpid(),self.root/"native",3))
    def test_incomplete_cycle_count_rejected(self):
        payload = self.run_mock()
        payload["completed_cycles"]=2
        self.assertTrue(verify_receipt(payload,"MULTIRES",os.getpid(),self.root/"native",3))
    def test_shortened_schedule_rejected(self):
        payload = self.run_mock()
        payload["steps"]=payload["steps"][:10]
        self.assertTrue(verify_receipt(payload,"MULTIRES",os.getpid(),self.root/"native",3))
    def test_cycle_limits_and_counts(self):
        for value in (0,6,True,1.5):
            with self.assertRaises(ValueError):
                validate_cycles(value)
        self.assertEqual([len(expected_steps(d,5)) for d in ("MULTIRES","MESH","SHAPEKEY")],[25,5,20])
    def test_stress_campaign_dry_run(self):
        args=[]
        for key in ("blender","multires","mesh","shapekey"):
            path=self.root/(key+(".exe" if key=="blender" else ".blend"))
            path.write_text("INERT")
            args += ["--"+key,str(path)]
        folder=self.root/"dry"
        script=Path(__file__).with_name("bc2_w03_interaction_campaign.py")
        subprocess.run([sys.executable,str(script),*args,"--output",str(folder),
                        "--repeats","1","--cycles","5"],check=True,capture_output=True,timeout=30)
        report=json.loads((folder/"campaign_receipt.json").read_text())
        self.assertEqual(report["status"],"PLANNED")
        self.assertEqual(report["expected_runs"],3)
        self.assertEqual(report["expected_workloads"],50)
        for row in report["runs"]:
            manifest=json.loads(Path(row["manifest"]).read_text())
            self.assertEqual(manifest["cycles"],5)
            self.assertFalse(manifest["execution"])
            self.assertIn("--bc2-cycles",manifest["command"])

if __name__=="__main__":
    unittest.main()
