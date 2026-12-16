#!/usr/bin/env python3
"""Synthetic MRGEO03 regression for SUB-CORR02-LOW01; no native authority."""
import struct
import hashlib
import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
import sub_corr02_low01_surface_gate as gate
from sub_corr02_low01_surface_gate import inspect


def write_grid(path, positions, mask=0.0, hidden=0):
    # L1: 2x2 samples in one grid; each sample is 3 floats + mask + hidden.
    with path.open("wb") as stream:
        stream.write(b"MRGEO03\0")
        stream.write(struct.pack("<4Q", 1, 1, 4, 4))
        # MRGEO03 stores each grid as SoA: all XYZ, then masks, then hidden.
        for xyz in positions:
            stream.write(struct.pack("<3f", *xyz))
        for _ in positions:
            stream.write(struct.pack("<f", mask))
        for _ in positions:
            stream.write(struct.pack("<B", hidden))


class LowGateTests(unittest.TestCase):
    def test_reject_aliased_evidence_files(self):
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "one.mrgeo"
            write_grid(path, [(0.0, 0.0, 0.0)] * 4)
            with self.assertRaisesRegex(ValueError, "distinct evidence"):
                inspect(path, path, path)

    def test_reject_hardlinked_evidence_files(self):
        with tempfile.TemporaryDirectory() as root:
            high = Path(root) / "high.mrgeo"
            axis = Path(root) / "axis.mrgeo"
            low = Path(root) / "low.mrgeo"
            write_grid(high, [(0.0, 0.0, 0.0)] * 4)
            os.link(high, axis)
            write_grid(low, [(0.0, 0.0, 0.0)] * 4)
            with self.assertRaisesRegex(ValueError, "distinct evidence"):
                inspect(high, axis, low)

    def test_reject_evidence_modified_during_comparison(self):
        with tempfile.TemporaryDirectory() as root:
            paths = [Path(root) / (name + ".mrgeo") for name in ("high", "axis", "low")]
            for path in paths:
                write_grid(path, [(0.0, 0.0, 0.0)] * 4)
            original_compare = gate.compare
            calls = [0]

            def compare_and_mutate(left, right):
                result = original_compare(left, right)
                calls[0] += 1
                if calls[0] == 1:
                    write_grid(paths[2], [(1.0, 0.0, 0.0)] * 4)
                return result

            with patch.object(gate, "compare", side_effect=compare_and_mutate):
                with self.assertRaisesRegex(ValueError, "changed during comparison"):
                    inspect(*paths)

    def test_equal_surfaces_are_diagnostic_only(self):
        with tempfile.TemporaryDirectory() as root:
            paths = [Path(root) / (name + ".mrgeo") for name in ("high", "axis", "low")]
            for path in paths:
                write_grid(path, [(0.0, 0.0, 0.0)] * 4)
            result = inspect(*paths)
            self.assertEqual(result["status"], "DIAGNOSTIC_PASS")
            self.assertFalse(result["publish_allowed"])
            self.assertFalse(result["production_authority"])
            self.assertEqual(set(result["inputs"]), {"high", "axis", "low"})
            for name, path in zip(("high", "axis", "low"), paths):
                self.assertEqual(result["inputs"][name]["sha256"],
                                 hashlib.sha256(path.read_bytes()).hexdigest())

    def test_protected_sample_change_fails(self):
        with tempfile.TemporaryDirectory() as root:
            paths = [Path(root) / (name + ".mrgeo") for name in ("high", "axis", "low")]
            write_grid(paths[0], [(0.0, 0.0, 0.0)] * 4, mask=1.0)
            write_grid(paths[1], [(0.0, 0.0, 0.0)] * 4, mask=1.0)
            write_grid(paths[2], [(1.0, 0.0, 0.0)] * 4, mask=1.0)
            result = inspect(*paths)
            self.assertEqual(result["status"], "DIAGNOSTIC_FAIL")
            self.assertGreater(result["axis_to_low"]["protected_changed"], 0)


    def test_nonfinite_low_rejected(self):
        with tempfile.TemporaryDirectory() as root:
            paths = [Path(root) / (name + ".mrgeo") for name in ("high", "axis", "low")]
            for path in paths[:2]:
                write_grid(path, [(0.0, 0.0, 0.0)] * 4)
            write_grid(paths[2], [(float("nan"), 0.0, 0.0)] * 4)
            result = inspect(*paths)
            self.assertEqual(result["status"], "DIAGNOSTIC_FAIL")
            self.assertGreater(result["axis_to_low"]["nonfinite_samples"], 0)

    def test_hidden_protection_rejects_geometry_drift(self):
        with tempfile.TemporaryDirectory() as root:
            paths = [Path(root) / (name + ".mrgeo") for name in ("high", "axis", "low")]
            for path in paths[:2]:
                write_grid(path, [(0.0, 0.0, 0.0)] * 4, hidden=1)
            write_grid(paths[2], [(0.0, 0.0, 1.0)] * 4, hidden=1)
            result = inspect(*paths)
            self.assertEqual(result["status"], "DIAGNOSTIC_FAIL")
            self.assertEqual(result["axis_to_low"]["protected_changed"], 4)

    def test_unprotected_geometry_drift_is_diagnostic_not_authorized(self):
        with tempfile.TemporaryDirectory() as root:
            paths = [Path(root) / (name + ".mrgeo") for name in ("high", "axis", "low")]
            for path in paths[:2]:
                write_grid(path, [(0.0, 0.0, 0.0)] * 4)
            write_grid(paths[2], [(0.0, 0.0, 0.25)] * 4)
            result = inspect(*paths)
            self.assertEqual(result["status"], "DIAGNOSTIC_PASS")
            self.assertEqual(result["axis_to_low"]["unprotected_changed"], 4)
            self.assertFalse(result["publish_allowed"])

    def test_mask_drift_rejected(self):
        with tempfile.TemporaryDirectory() as root:
            paths = [Path(root) / (name + ".mrgeo") for name in ("high", "axis", "low")]
            for path in paths[:2]:
                write_grid(path, [(0.0, 0.0, 0.0)] * 4, mask=0.0)
            write_grid(paths[2], [(0.0, 0.0, 0.0)] * 4, mask=0.5)
            result = inspect(*paths)
            self.assertEqual(result["status"], "DIAGNOSTIC_FAIL")
            self.assertGreater(result["axis_to_low"]["mask_changed"], 0)


if __name__ == "__main__":
    unittest.main()
