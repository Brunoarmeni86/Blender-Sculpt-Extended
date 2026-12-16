#!/usr/bin/env python3
"""LOW03 source-level contract: dormant Low evidence must not become geometry."""
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
DNA = ROOT / "source/blender/makesdna/DNA_modifier_types.h"
RESHAPE = ROOT / "source/blender/blenkernel/intern/multires_reshape.cc"
LAYERS = ROOT / "source/blender/blenkernel/intern/multires_sculpt_layers.cc"


class Low03ProvenanceContract(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dna = DNA.read_text(encoding="utf-8")
        cls.reshape = RESHAPE.read_text(encoding="utf-8")
        cls.layers = LAYERS.read_text(encoding="utf-8")

    def test_dna_explicitly_marks_low_as_unevaluated_evidence(self):
        start = self.dna.index("/* Q07E3b: staged residual evidence")
        end = self.dna.index("struct MultiresLayerAxisStage", start)
        section = self.dna[start:end]
        self.assertIn("NOT evaluated as geometry", section)
        self.assertIn("struct MultiresLayerResidualStage", section)
        self.assertIn("float low[3]", section)

    def test_detached_low_storage_is_metadata_only(self):
        start = self.layers.index("bool residual_stage_set_detached(")
        end = self.layers.index("bool axis_stage_present(", start)
        section = self.layers[start:end]
        self.assertIn("diagnostic metadata owner", section)
        self.assertIn("layer.disps || layer.grids_num", section)
        self.assertIn("layer.residual_stage = copy", section)

    def test_low_probe_remains_diagnostic_and_refusal_present(self):
        start = self.reshape.index("/* SUB-CORR02-LOW02:")
        end = self.reshape.index("native_layers_valid &= records_bound;", start)
        section = self.reshape[start:end]
        self.assertIn("native_surface=0 published=0", section)
        self.assertNotIn("multires_subdivide_layer_surface(", section)
        self.assertIn(
            "Cannot subdivide compensated Sculpt Layers: correction-aware rebase required",
            self.reshape[end:])


if __name__ == "__main__":
    unittest.main()
