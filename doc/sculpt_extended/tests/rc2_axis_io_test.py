"""Q08A2: fail closed on missing/corrupt Axis IO evidence."""
import unittest
from rc2_residual_io_runner import validate_axis_phase

R = ("7", "11", "10", "00000000,00000000,00000000", "b3800000")


def phase_row(read, write, seed=0, level=4):
    return {"axis_records": {"READ": read, "WRITE": write},
            "axis_headers": {"READ": [(7, level, 1, 1)] * len(read),
                             "WRITE": [(7, level, 1, 1)] * len(write)},
            "axis_seed_count": seed}


class AxisIOTest(unittest.TestCase):
    def test_roundtrip(self):
        row = phase_row([], [])
        row["axis_headers"]["WRITE"] = [(7, 4, 0, 1)]
        self.assertIsNone(validate_axis_phase("prepare", 7, row))
        expected = validate_axis_phase("seed", 7, phase_row([R], [R, R], 1))
        self.assertEqual(expected, R)
        self.assertEqual(validate_axis_phase("reopen", 7, phase_row([R, R], [R]), expected), R)
        self.assertEqual(validate_axis_phase("undo", 7, phase_row([R, R, R], [R]), expected), R)

    def test_missing_seed(self):
        with self.assertRaises(RuntimeError):
            validate_axis_phase("seed", 7, phase_row([R], [R, R]))

    def test_missing_copy(self):
        with self.assertRaises(RuntimeError):
            validate_axis_phase("seed", 7, phase_row([R], [R], 1))

    def test_stale_bits(self):
        bad = (*R[:-1], "33800000")
        with self.assertRaises(RuntimeError):
            validate_axis_phase("reopen", 7, phase_row([R, bad], [R]), R)

    def test_wrong_level(self):
        with self.assertRaises(RuntimeError):
            validate_axis_phase("seed", 7, phase_row([R], [R, R], 1, 5))

    def test_missing_memfile(self):
        with self.assertRaises(RuntimeError):
            validate_axis_phase("undo", 7, phase_row([R, R], [R]), R)

    def test_missing_empty_header(self):
        with self.assertRaises(RuntimeError):
            validate_axis_phase("prepare", 7, phase_row([], []))


if __name__ == "__main__":
    unittest.main()
