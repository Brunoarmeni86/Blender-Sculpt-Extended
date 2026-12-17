import copy
import json
from pathlib import Path
import tempfile
import subprocess
import sys
import unittest
from bc2_w03_interaction_verify import expected_steps, verify_receipt
from bc2_w03_interaction_session import REGISTRY, expected_flags
from bc2_w03_interaction_boundary import compare
from bc2_w03_e2_coordinator import digest

class ReceiptTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name).resolve()
        self.state = dict(object="Obj", mesh="Mesh", topology=[4,4,1], users=1, shape_keys=0,
                          object_pointer=10, mesh_pointer=20, object_uid=1, mesh_uid=2,
                          multires=[], mode="SCULPT")
        self.payload = dict(schema="BC2-J5.3-D4-pilot-v1", domain="MULTIRES",
                            mode="BASE_SHARED_SESSION_DIAGNOSTIC", source_pin=REGISTRY["source_pin"],
                            build=REGISTRY["source_pin"][:12], status="COMPLETE_REVIEW_REQUIRED",
                            same_process=123, qualification=False, native_route_witness=False,
                            geometry_parity=False, release_allowed=False, steps=[])
        for i,(name, filename) in enumerate(expected_steps("MULTIRES")):
            folder = self.root / (f"{i:02d}_" + name)
            folder.mkdir()
            path = folder / filename
            path.write_text(json.dumps({"status":"COMPLETE"}), encoding="utf-8")
            self.payload["steps"].append(dict(name=name, pid=123, output=str(folder),
                status="COMPLETE_REVIEW_REQUIRED", qualification=False, elapsed_s=1.0,
                before=copy.deepcopy(self.state), after=copy.deepcopy(self.state),
                boundary=compare(self.state,self.state), inter_step_continuity=True if i else None,
                receipt_exists=True, receipt_sha256=digest(path), workload_status="COMPLETE"))
    def verify(self):
        return verify_receipt(self.payload, "MULTIRES", 123, self.root)
    def test_valid(self):
        self.assertEqual(self.verify(), [])
    def test_counts(self):
        self.assertEqual([len(expected_steps(x)) for x in ("MULTIRES","MESH","SHAPEKEY")], [5,1,4])
    def test_missing(self):
        self.payload["steps"].pop()
        self.assertTrue(self.verify())
    def test_duplicate(self):
        self.payload["steps"][1] = self.payload["steps"][0]
        self.assertTrue(self.verify())
    def test_pid(self):
        self.payload["steps"][1]["pid"] = 456
        self.assertTrue(self.verify())
    def test_build(self):
        self.payload["build"] = "bad"
        self.assertTrue(self.verify())
    def test_discontinuity(self):
        self.payload["steps"][1]["before"]["mesh_pointer"] = 999
        self.assertTrue(self.verify())
    def test_tampering(self):
        step = self.payload["steps"][0]
        (Path(step["output"])/expected_steps("MULTIRES")[0][1]).write_text("{}")
        self.assertTrue(self.verify())
    def test_invalid_timing(self):
        self.payload["steps"][0]["elapsed_s"] = float("nan")
        self.assertTrue(self.verify())
    def test_qualification(self):
        self.payload["qualification"] = True
        self.assertTrue(self.verify())
    def test_all_known_candidates_disabled_in_every_domain(self):
        flags = {f for e in REGISTRY["cases"].values() for f in e["flags"]}
        for domain in ("MULTIRES","MESH","SHAPEKEY"):
            self.assertEqual(set(expected_flags(domain)), flags)
    def test_campaign_dry_run(self):
        args = []
        for key in ("blender","multires","mesh","shapekey"):
            path = self.root / (key + (".exe" if key == "blender" else ".blend"))
            path.write_text("INERT")
            args += ["--"+key, str(path)]
        folder = self.root / "dry"
        cmd = [sys.executable, str(Path(__file__).with_name("bc2_w03_interaction_campaign.py")),
               *args, "--output", str(folder), "--repeats", "2"]
        subprocess.run(cmd, check=True, capture_output=True, timeout=30)
        report = json.loads((folder/"campaign_receipt.json").read_text())
        self.assertEqual(report["status"], "PLANNED")
        self.assertEqual(len(report["runs"]), 6)
        self.assertTrue(report["inputs_unchanged"])
        for row in report["runs"]:
            manifest = json.loads(Path(row["manifest"]).read_text())
            self.assertFalse(manifest["execution"])
            self.assertTrue(all(v=="0" for v in manifest["controlled_flags"].values()))
    def test_native_ownership_not_inferred(self):
        self.assertFalse(compare(self.state,self.state)["native_ownership_verified"])

if __name__ == "__main__":
    unittest.main()
