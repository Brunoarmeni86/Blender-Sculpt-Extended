import unittest
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from bc2_w03_fix08_oracle import f32, mask_hash, inversion_report, validated_mask, vector_delta

class Fix08Tests(unittest.TestCase):
    def test_float32_formula_and_dyadic(self):
        a=[f32(0.1),f32(.25),f32(0),f32(1)]
        b=[f32(1-x) for x in a]
        c=[f32(1-x) for x in b]
        r=inversion_report(a,b,c)
        self.assertEqual(r["status"],"FLOAT32_FORMULA_MATCH")
        self.assertEqual(r["changed_after_double"],1)
        self.assertGreater(r["max_abs_residual"],0)
    def test_wrong_operation(self):
        self.assertEqual(inversion_report([.25],[.5],[.5])["status"],"FORMULA_MISMATCH")
    def test_incomplete(self):
        with self.assertRaises(ValueError): inversion_report([.25],[],[.25])
    def test_nonfinite(self):
        with self.assertRaises(ValueError): inversion_report([float("nan")],[0],[1])
    def test_hash_and_export_validation(self):
        data=dict(sample_count=2,mask=[.25,.5],level=4,master_level=4,
                  mask_hash=mask_hash([.25,.5]),protection_hash="p",positions_hash="a",
                  layer_hash="b",face_sets_hash="c",colors_hash="d",base_color_hash="e",
                  hidden=[],hidden_samples=0)
        self.assertEqual(validated_mask(data,data),[.25,.5])
        altered=dict(data,mask=[.25,.75])
        with self.assertRaises(ValueError): validated_mask(altered,data)
        with self.assertRaises(ValueError): validated_mask(dict(data,hidden=[0]),dict(data,hidden=[0]))
    def test_vector_delta(self):
        self.assertEqual(vector_delta([(0,0,1)],[(0,0,1)])["changed"],0)
        self.assertAlmostEqual(vector_delta([(0,0,1)],[(0,1,0)])["max_vector_delta"],2**.5)

    def test_tail_dry_run(self):
        with tempfile.TemporaryDirectory() as temp:
            root=Path(temp)
            executable=root/"blender.exe"
            fixture=root/"multires.blend"
            executable.write_bytes(b"INERT")
            fixture.write_bytes(b"INERT")
            subprocess.run([sys.executable,str(Path(__file__).with_name("bc2_w03_fix08_tail.py")),
                            "--blender",str(executable),"--multires",str(fixture),
                            "--output",str(root/"out")],check=True,capture_output=True,timeout=30)
            report=json.loads((root/"out"/"tail_campaign.json").read_text())
            self.assertEqual(report["status"],"PLANNED")
            self.assertFalse(report["qualification"])
            self.assertFalse(report["shared_session"])
            self.assertEqual([x["case"] for x in report["runs"]],["POLYPAINT","COMMIT"])
            for row in report["runs"]:
                self.assertEqual(set(row["flags"].values()),{"0"})
                self.assertEqual(len(row["flags"]),13)
