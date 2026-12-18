import json
import tempfile
import unittest
from pathlib import Path
import numpy as np
from redo_corr01_compare import compare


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


if __name__ == "__main__":
    unittest.main()
