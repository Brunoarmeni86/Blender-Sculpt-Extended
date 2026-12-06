"""PERF02-A1 source-order checks; not a native Blender correctness test."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "source/blender/blenkernel/intern/multires.cc"


class LayerPublishContract(unittest.TestCase):
    def setUp(self):
        self.source = SOURCE.read_text(encoding="utf-8")
        start = self.source.index("/* PERF02-A1: exact-level diagnostic only.")
        end = self.source.index("/* Historical diagnostic comparison only;", start)
        self.stage = self.source[start:end]

    def test_prepare_before_first_master_store(self):
        first = self.stage.index("layer.disps[g].disps = replacements[dirty_i]")
        for token in ("perf02_selected_alias", "perf02_base_alias", "perf02_layer_alias",
                      "exact_stage_slice_valid", "MEM_new_array_zeroed<Grid>",
                      "perf02_destination_changed", "perf02_injected_before_publish",
                      "perf02_plan.seal(true)", "before_layer_payload_write",
                      "weight_hot_delta_cache_invalidate(&layer)"):
            self.assertLess(self.stage.index(token), first, token)
        after = self.stage[first:]
        for token in ("MEM_new", "grid_ensure", "return failure", "parallel_for",
                      "multires_reshape_evaluate"):
            self.assertNotIn(token, after)
        self.assertIn("replacements[dirty_i] = nullptr", after)
        self.assertIn("perf02_plan.mark_published()", after)

    def test_narrow_scope_and_no_production_admission(self):
        start = self.source.index("const bool perf02_scope =")
        end = self.source.index("if (layer_route ==", start)
        scope = self.source[start:end]
        for token in ("t1532_geometry_only", "BLI_thread_is_main()", "!ss.cache",
                      "!DEG_is_evaluated_id(&object->id)", "ID_REAL_USERS(&mesh->id) == 1",
                      "object->modifiers.is_single()", "ccg->level == mmd->totlvl",
                      "!CustomData_external_test", "multires_sculpt_local_commit_enabled(), false",
                      "perf02_scope && legacy_control"):
            self.assertIn(token, scope)
        self.assertIn("if (staged_publish && (ccg.level != mmd.totlvl", self.source)


    def test_untracked_restore_revokes_before_mutable_span(self):
        root = SOURCE.parents[2]
        header = (root / "blenkernel/BKE_subdiv_ccg.hh").read_text()
        start = header.index("MutableSpan<float3> positions_for_untracked_sculpt_write(")
        end = header.index("return positions.as_mutable_span();", start)
        accessor = header[start:end]
        for token in ("BLENDER_MULTIRES_LAYER_STAGED_PUBLISH_PERF02",
                      "sculpt_sparse_prewrite.unknown_before_write()",
                      "sculpt_seam_footprint_invalid = true",
                      "sculpt_region_covered_window = 0"):
            self.assertIn(token, accessor)
        sculpt = (root / "editors/sculpt_paint/mesh/sculpt.cc").read_text()
        undo = (root / "editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        self.assertIn("subdiv_ccg.positions_for_untracked_sculpt_write(", sculpt)
        self.assertEqual(undo.count("positions_for_untracked_sculpt_write("), 2)
        self.assertIn("*recorded_layer, storage, &grid, restore_positions, modified_grids", undo)
        self.assertIn("restore_positions, key, *step_data.position_step_storage", undo)


if __name__ == "__main__":
    unittest.main()
