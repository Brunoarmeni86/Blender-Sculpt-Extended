import json
import tempfile
import unittest
from pathlib import Path
import numpy as np
from redo_corr01_compare import compare, checkpoint_positions


class NumericComparisonTests(unittest.TestCase):
    def test_identity_and_one_ulp(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            a = np.ones((2, 9, 3), dtype="<f4")
            b = a.copy()
            def save(label, values):
                p = root / (label + ".json")
                p.write_text(json.dumps(dict(redo_coord_dump_valid=True,
                    redo_coord_dump_samples=18, redo_coord_dump_grids=2,
                    redo_coord_dump_area=9)), encoding="utf-8")
                values.tofile(str(p) + ".xyz.f32")
            save("A", a)
            save("B", b)
            self.assertTrue(compare(root, "A", "B")["bitwise_equal"])
            b[1, 0, 0] = np.nextafter(np.float32(1), np.float32(2))
            save("B", b)
            result = compare(root, "A", "B")
            self.assertEqual(result["changed_grids"], [1])
            self.assertEqual(result["max_ulp"], 1)
            self.assertEqual(result["changed_by_grid_location"]["corner"], 1)
            b[0, 4, 1] = np.nan
            save("B", b)
            self.assertFalse(compare(root, "A", "B")["comparable"])
            (root / "B.json.xyz.f32").write_bytes(b"")
            with self.assertRaises(ValueError):
                compare(root, "A", "B")


    def test_signed_values_regions_and_native_hash(self):
        import os
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            a = np.zeros((2, 9, 3), dtype="<f4")
            a[0, 1, 0] = -1
            b = a.copy()
            b[0, 1, 0] = np.nextafter(np.float32(-1), np.float32(-2))
            b[1, 4, 1] = -0.0
            for label, values in (("A", a), ("B", b)):
                p = root / (label + ".json")
                p.write_text(json.dumps(dict(redo_coord_dump_valid=True,
                    redo_coord_dump_samples=18, redo_coord_dump_grids=2,
                    redo_coord_dump_area=9)), encoding="utf-8")
                values.tofile(str(p) + ".xyz.f32")
            result = compare(root, "A", "B")
            self.assertEqual(result["changed_components"], 2)
            self.assertEqual(result["max_ulp"], 1)
            self.assertEqual(result["changed_by_grid_location"]["edge"], 1)
            self.assertEqual(result["changed_by_grid_location"]["interior"], 1)
            expected = []
            for grid in a:
                h = 14695981039346656037
                for byte in grid.tobytes():
                    h = ((h ^ byte) * 1099511628211) % (2 ** 64)
                expected.append(h)
            self.assertEqual(checkpoint_positions(root, "A", {1}), expected)
            with self.assertRaises(ValueError):
                checkpoint_positions(root, "A", {2})
            helper = os.environ.get("REDO_CORR01_HASH_HELPER")
            if helper:
                self.assertEqual(checkpoint_positions(root, "A", {1}, Path(helper)), expected)
                self.assertEqual(checkpoint_positions(root, "B", {0}, Path(helper)),
                                 checkpoint_positions(root, "B", {0}))
            b[1, 4, 2] = np.inf
            b.tofile(str(root / "B.json.xyz.f32"))
            self.assertFalse(compare(root, "A", "B")["comparable"])


if __name__ == "__main__":
    unittest.main()
