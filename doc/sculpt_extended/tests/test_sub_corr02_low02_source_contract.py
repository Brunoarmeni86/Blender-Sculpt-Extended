#!/usr/bin/env python3
"""Static regression for SUB-CORR02-LOW02's non-publishing native probe.

Source contract only: native build and compensated fixtures remain mandatory.
"""
import unittest
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[3] / "source/blender/blenkernel/intern/multires_reshape.cc"


class Low02SourceContract(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = SOURCE.read_text(encoding="utf-8")
        cls.start = cls.source.index("/* SUB-CORR02-LOW02:")
        cls.end = cls.source.index("native_layers_valid &= records_bound;", cls.start)
        cls.probe = cls.source[cls.start:cls.end]

    def test_explicit_opt_in_and_fail_closed(self):
        self.assertIn('BLENDER_SUBCORR_LOW_CANDIDATE_PROBE', self.probe)
        self.assertIn("low_probe_env[0] == '1'", self.probe)
        self.assertIn("low_probe_env[1] == '\\0'", self.probe)
        self.assertIn("native_layers_valid &= low_valid", self.probe)
        refusal = self.source.index(
            "Cannot subdivide compensated Sculpt Layers: correction-aware rebase required",
            self.end)
        self.assertGreater(refusal, self.end)

    def test_low_stays_out_of_tangent_displacements(self):
        self.assertIn("CorrectionDomain::LowResidual", self.probe)
        self.assertIn("record.low[axis]", self.probe)
        self.assertIn("record.corner_id != corner_id", self.probe)
        self.assertIn("matches == 1", self.probe)
        self.assertIn("native_surface=0 published=0", self.probe)
        self.assertNotIn("multires_subdivide_layer_surface(", self.probe)
        self.assertNotIn("axis_pages[", self.probe)
        self.assertNotIn("grid.disps[", self.probe)

    def test_source_geometry_not_published_by_probe(self):
        for forbidden in ("BKE_mesh_nomain_to_mesh", "BKE_mesh_copy_parameters",
                          "multires_flush_sculpt_updates(", "publish = true"):
            self.assertNotIn(forbidden, self.probe)


if __name__ == "__main__":
    unittest.main()
