#!/usr/bin/env python3
"""LOW03 source-level contract: dormant Low evidence must not become geometry."""
import unittest
from run_sub_corr02_low03_native import evaluate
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

    def native_source_probe(self):
        start = self.reshape.index("/* SUB-CORR02 LOW03-C1/C2:")
        end = self.reshape.index("/* SUB-CORR02-NATIVE01:", start)
        return self.reshape[start:end]

    def test_native_binding_is_exact_source_level_and_explicit(self):
        probe = self.native_source_probe()
        self.assertIn('BLENDER_SUBCORR_LOW03_SOURCE_PROBE', probe)
        self.assertIn("level = detached_modifier.totlvl", probe)
        self.assertIn("level >= 2 && level <= 9", probe)
        self.assertIn("count <= 1048576", probe)
        self.assertLess(probe.index("displacement_attach_from_multires("),
                        probe.index("displacement_bind_staged_corrections("))
        self.assertLess(probe.index("displacement_bind_staged_corrections("),
                        probe.index("eval_begin_from_mesh("))
        self.assertIn("eval->rc2_force_scalar", probe)
        self.assertIn("uint64_t(eval->rc2_bound_residuals.size()) != expected_low", probe)
        self.assertIn("BKE_subdiv_to_ccg(*eval.release()", probe)

    def test_replay_and_snapshot_checks(self):
        probe = self.native_source_probe()
        self.assertIn("auto source_surface = reconstruct();", probe)
        self.assertIn("auto replay = reconstruct();", probe)
        self.assertIn("std::memcmp(&a, &b, sizeof(float3)) == 0", probe)
        self.assertIn("matches_snapshot(*mesh, *mmd)", probe)
        self.assertIn("matches_snapshot(*candidate_mesh, detached_modifier)", probe)
        self.assertIn("source_valid &= snapshots_valid", probe)

    def test_transfer_is_disposable_and_not_a_rebase(self):
        probe = self.native_source_probe()
        self.assertIn("BLENDER_SUBCORR_LOW03_TRANSFER_PROBE", probe)
        self.assertIn("BKE_mesh_copy_for_eval(*candidate_mesh)", probe)
        self.assertIn("multires_reshape_from_ccg_impl(level, carrier", probe)
        self.assertLess(probe.index("source_surface.reset();"),
                        probe.index("multires_subdivide_layer_surface("))
        self.assertIn("geometry_only=1 rebase=0 published=0", probe)
        self.assertIn("!source_valid || (transfer && !transfer_valid)", probe)
        for forbidden in ("multires_set_tot_level(", "BKE_mesh_nomain_to_mesh",
                          "multires_flush_sculpt_updates(", "publish = true"):
            self.assertNotIn(forbidden, probe)
        self.assertIn("Cannot subdivide compensated Sculpt Layers: native correction rebase required",
                      self.reshape)


    def test_b43_reader_receipt_is_opt_in_and_fail_closed(self):
        log = (
            "[SUBCORR02_LOW03_SOURCE] valid=1 level=3 samples=800 expected_low=2 "
            "bound_low=2 snapshots_valid=1 published=0\n"
            "[SUBCORR02_LOW03_TRANSFER] requested=1 valid=1 target_level=4 "
            "geometry_only=1 rebase=0 published=0\n"
            "[LOW03_NATIVE_WORKER] original_unchanged=1\n"
            "[SUBCORR02_NATIVE_LAYERS] valid=1 evaluated=0 corrected_layers_skipped=1 "
            "axis_terms=2 low_terms=2 published=0\n"
            "[SUBCORR04_B43_READERS] uid=1 valid=1 source_level=3 target_level=4 "
            "source_samples=800 target_samples=2592 rebase=0 published=0\n"
        )
        self.assertNotIn("reader_probe", evaluate(log, True))
        result = evaluate(log, True, True)
        self.assertEqual(result["reader_probe"][0]["target_samples"], 2592)
        self.assertFalse(result["publication_allowed"])
        for bad in (
            log.replace("target_samples=2592", "target_samples=2591"),
            log.replace("uid=1 valid=1", "uid=1 valid=0"),
            log.replace("corrected_layers_skipped=1", "corrected_layers_skipped=2"),
            log.split("[SUBCORR04_B43_READERS]")[0],
            log.replace("source_samples=800 target_samples=2592 rebase=0",
                        "source_samples=800 target_samples=2592 rebase=1"),
            log + log[log.index("[SUBCORR04_B43_READERS]"):],
        ):
            with self.assertRaises(RuntimeError):
                evaluate(bad, True, True)


    def test_b43_high_stage_census_and_refusal(self):
        log = (
            "[SUBCORR02_LOW03_SOURCE] valid=1 level=3 samples=800 expected_low=2 "
            "bound_low=2 snapshots_valid=1 published=0\n"
            "[SUBCORR02_LOW03_TRANSFER] requested=1 valid=1 target_level=4 "
            "geometry_only=1 rebase=0 published=0\n"
            "[LOW03_NATIVE_WORKER] original_unchanged=1\n"
            "[SUBCORR02_NATIVE_LAYERS] valid=1 evaluated=1 corrected_layers_skipped=1 "
            "axis_terms=2 low_terms=2 published=0\n"
            "[SUBCORR04_B43_READERS] uid=1 valid=1 source_level=3 target_level=4 "
            "source_samples=800 target_samples=2592 rebase=0 published=0\n"
            "[SUBCORR04_B43_HIGH] uid=1 valid=1 target_level=4 rebase=0 published=0\n"
            "[SUBCORR04_B43_HIGH] uid=2 valid=1 target_level=4 rebase=0 published=0\n"
            "[SUBCORR04_B43_HIGH_STAGE] valid=1 layers=2 published=0\n"
        )
        result = evaluate(log, True, True, True)
        self.assertEqual([item["uid"] for item in result["high_stage"]], [1, 2])
        self.assertFalse(result["publication_allowed"])
        for bad in (
            log.replace("uid=2 valid=1", "uid=1 valid=1"),
            log.replace("uid=2 valid=1", "uid=2 valid=0"),
            log.replace("uid=2 valid=1 target_level=4", "uid=2 valid=1 target_level=3"),
            log.replace("uid=1 valid=1 source_level=3", "uid=3 valid=1 source_level=3"),
            log.replace("layers=2 published=0", "layers=1 published=0"),
            log.replace("layers=2 published=0", "layers=2 published=1"),
            log.replace("[SUBCORR04_B43_HIGH] uid=2", "[OTHER] uid=2"),
        ):
            with self.assertRaises(RuntimeError):
                evaluate(bad, True, True, True)


    def test_b43_residual_receipt_is_not_a_low_solve(self):
        log = (
            "[SUBCORR02_LOW03_SOURCE] valid=1 level=3 samples=800 expected_low=2 "
            "bound_low=2 snapshots_valid=1 published=0\n"
            "[SUBCORR02_LOW03_TRANSFER] requested=1 valid=1 target_level=4 "
            "geometry_only=1 rebase=0 published=0\n"
            "[LOW03_NATIVE_WORKER] original_unchanged=1\n"
            "[SUBCORR02_NATIVE_LAYERS] valid=1 evaluated=0 corrected_layers_skipped=1 "
            "axis_terms=2 low_terms=2 published=0\n"
            "[SUBCORR04_B43_HIGH] uid=1 valid=1 target_level=4 rebase=0 published=0\n"
            "[SUBCORR04_B43_HIGH_STAGE] valid=1 layers=1 published=0\n"
            "[SUBCORR04_B43_RESIDUAL] uid=1 valid=1 axis=7 samples=800 "
            "coincident_only=1 low_solved=0 published=0\n"
        )
        result = evaluate(log, True, False, True, True)
        self.assertEqual(result["coincident_residual"][0]["samples"], 800)
        self.assertFalse(result["publication_allowed"])
        for bad in (
            log.replace("axis=7", "axis=513"),
            log.replace("axis=7 samples=800", "axis=7 samples=799"),
            log.replace("coincident_only=1", "coincident_only=0"),
            log.replace("low_solved=0", "low_solved=1"),
            log.replace("low_solved=0 published=0", "low_solved=0 published=1"),
            log.replace("[SUBCORR04_B43_RESIDUAL] uid=1", "[SUBCORR04_B43_RESIDUAL] uid=2"),
            log.split("[SUBCORR04_B43_RESIDUAL]")[0],
        ):
            with self.assertRaises(RuntimeError):
                evaluate(bad, True, False, True, True)

    def test_b43_residual_uses_native_marginals_without_publication(self):
        start = self.reshape.index("static bool multires_subcorr04_coincident_residual(")
        end = self.reshape.index("/* SUBCORR04-B43-B:", start)
        probe = self.reshape[start:end]
        self.assertIn("axis_stage_set_detached(", probe)
        self.assertIn("displacement_bind_staged_corrections(", probe)
        self.assertIn("response::native_marginal(a, am", probe)
        self.assertIn("response::native_marginal(b, bm", probe)
        self.assertIn("old_delta[k] - new_delta[k]", probe)
        self.assertIn("old_muted.sculpt_layers = {}", probe)
        self.assertIn("new_muted.sculpt_layers = {}", probe)
        self.assertNotIn("multires_set_tot_level(", probe)
        self.assertNotIn("publish(", probe)


    def test_b43_full_residual_and_low_replay_receipt(self):
        log = (
            "[SUBCORR02_LOW03_SOURCE] valid=1 level=3 samples=800 expected_low=2 "
            "bound_low=2 snapshots_valid=1 published=0\n"
            "[SUBCORR02_LOW03_TRANSFER] requested=1 valid=1 target_level=4 "
            "geometry_only=1 rebase=0 published=0\n"
            "[LOW03_NATIVE_WORKER] original_unchanged=1\n"
            "[SUBCORR02_NATIVE_LAYERS] valid=1 evaluated=0 corrected_layers_skipped=1 "
            "axis_terms=2 low_terms=2 published=0\n"
            "[SUBCORR04_B43_HIGH] uid=1 valid=1 target_level=4 rebase=0 published=0\n"
            "[SUBCORR04_B43_HIGH_STAGE] valid=1 layers=1 published=0\n"
            "[SUBCORR04_B43_RESIDUAL] uid=1 valid=1 axis=7 samples=800 "
            "coincident_only=1 low_solved=0 published=0\n"
            "[SUBCORR04_B43_FULL_RESIDUAL] uid=1 valid=1 samples=2592 "
            "inserted=1792 low_solved=1 low=9 published=0\n"
        )
        result = evaluate(log, True, False, True, True, True, True)
        self.assertEqual(result["full_residual"][0]["inserted"], 1792)
        self.assertTrue(result["isolated_low_replay"])
        self.assertFalse(result["publication_allowed"])
        unsolved = log.replace("low_solved=1 low=9", "low_solved=0 low=0")
        self.assertFalse(evaluate(unsolved, True, False, True, True, True, False)
                         ["isolated_low_replay"])
        for bad in (
            log.replace("samples=2592", "samples=2591"),
            log.replace("inserted=1792", "inserted=1791"),
            log.replace("low_solved=1 low=9", "low_solved=0 low=9"),
            log.replace("low=9", "low=513"),
            log.replace("low=9 published=0", "low=9 published=1"),
            log.replace("FULL_RESIDUAL] uid=1", "FULL_RESIDUAL] uid=2"),
            log.split("[SUBCORR04_B43_FULL_RESIDUAL]")[0],
        ):
            with self.assertRaises(RuntimeError):
                evaluate(bad, True, False, True, True, True, True)

    def test_b43_solver_reuses_native_reference_and_reader_graph(self):
        start = self.reshape.index("static bool multires_subcorr04_coincident_residual(")
        end = self.reshape.index("/* SUBCORR04-B43-B:", start)
        probe = self.reshape[start:end]
        for required in ("transfer(old_view)", "transfer(old_muted)",
                         "multires_reshape_from_ccg_impl(", "displacement_raw_read_slots_rc2(",
                         "hybrid::propose_native(", "displacement_raw_layer_response_stable01(",
                         "residual_stage_set_detached(", "response_matches(full_rhs[r], actual)",
                         "response::exact(reader.expected_final"):
            self.assertIn(required, probe)
        self.assertLess(probe.index("after.reset();"), probe.index("auto replay = evaluator("))
        self.assertNotIn("multires_set_tot_level(", probe)
        self.assertNotIn("publish(", probe)


    def test_b43_stack_requires_complete_strength_and_visibility_census(self):
        log = (
            "[SUBCORR02_LOW03_SOURCE] valid=1 level=3 samples=800 expected_low=2 "
            "bound_low=2 snapshots_valid=1 published=0\n"
            "[SUBCORR02_LOW03_TRANSFER] requested=1 valid=1 target_level=4 "
            "geometry_only=1 rebase=0 published=0\n"
            "[LOW03_NATIVE_WORKER] original_unchanged=1\n"
            "[SUBCORR02_NATIVE_LAYERS] valid=1 evaluated=1 corrected_layers_skipped=1 "
            "axis_terms=2 low_terms=2 published=0\n"
            "[SUBCORR04_B43_HIGH] uid=1 valid=1 target_level=4 rebase=0 published=0\n"
            "[SUBCORR04_B43_HIGH] uid=2 valid=1 target_level=4 rebase=0 published=0\n"
            "[SUBCORR04_B43_HIGH_STAGE] valid=1 layers=2 published=0\n"
            "[SUBCORR04_B43_RESIDUAL] uid=1 valid=1 axis=7 samples=800 "
            "coincident_only=1 low_solved=0 published=0\n"
            "[SUBCORR04_B43_FULL_RESIDUAL] uid=1 valid=1 samples=2592 "
            "inserted=1792 low_solved=1 low=9 published=0\n"
            "[SUBCORR04_B43_STACK] valid=1 layers=2 states=18 samples=46656 "
            "stitched=1 published=0\n"
        )
        result = evaluate(log, True, False, True, True, True, True, True)
        self.assertEqual(result["stack_probe"]["states"], 18)
        self.assertFalse(result["publication_allowed"])
        for bad in (
            log.replace("states=18", "states=17"),
            log.replace("samples=46656", "samples=46655"),
            log.replace("stitched=1", "stitched=0"),
            log.replace("stitched=1 published=0", "stitched=1 published=1"),
            log.replace("STACK] valid=1", "STACK] valid=0"),
            log.replace("STACK] valid=1 layers=2", "STACK] valid=1 layers=1"),
            log.split("[SUBCORR04_B43_STACK]")[0],
        ):
            with self.assertRaises(RuntimeError):
                evaluate(bad, True, False, True, True, True, True, True)

    def test_b43_stack_reconstructs_each_state_and_never_publishes(self):
        start = self.reshape.index("static bool multires_subcorr04_verify_stack(")
        end = self.reshape.index("/* SUBCORR04-B43-B:", start)
        probe = self.reshape[start:end]
        for required in ("axis_stage_set_detached(", "residual_stage_set_detached(",
                         "BKE_subdiv_to_ccg(", "displacement_bind_staged_corrections(",
                         "multires_reshape_from_ccg_impl(", "response::exact(a, b)",
                         "0.0f, 0.25f, 0.5f, 1.0f, -1.0f, 1.5f",
                         "controls[i].visible = false", "!verify(original)"):
            self.assertIn(required, probe)
        self.assertNotIn("multires_set_tot_level(", probe)
        self.assertNotIn("publish(", probe)


if __name__ == "__main__":
    unittest.main()
