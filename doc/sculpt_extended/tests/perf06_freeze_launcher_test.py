"""Source contract for staged native build and conservative matrix; not a PowerShell runtime test."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parent
SCRIPT = ROOT / "run_perf03_windows_matrix.ps1"


class FreezeLauncher(unittest.TestCase):
    def test_build_only_excludes_existing_binary_and_diagnostics(self):
        source = SCRIPT.read_text(encoding="utf-8")
        gate = source.split("if ($BuildOnly -and (", 1)[1].split(
            "throw 'BuildOnly is a separate fresh-build stage'", 1)[0]
        for token in ("$ExistingExe", "$BinaryCommit", "$ConservativeOnly",
                      "$Perf06Oracle", "$RemainingOnly", "$RetainedAssetsPerf06"):
            self.assertIn(token, gate)
        post = source.split("$State.binary_sha256 =", 1)[1]
        self.assertLess(post.index("Confirm-Source"), post.index("if ($BuildOnly)"))
        block = post.split("if ($BuildOnly)", 1)[1].split("if ($ConservativeOnly)", 1)[0]
        self.assertIn("'installed_not_tested'", block)
        self.assertIn("return", block)
        self.assertNotIn("Invoke-Cell", block)

    def test_conservative_only_exact_binary_and_no_candidate_flags(self):
        source = SCRIPT.read_text(encoding="utf-8")
        self.assertIn("if ($ConservativeOnly -and (!$ExistingExe -or $BinaryCommit -ne $Head))", source)
        block = source.split("# GLOBAL route, clean inherited environment", 1)[1].split(
            "} elseif ($Perf06FocusedOnly)", 1)[0]
        self.assertEqual(block.count("Invoke-Cell"), 3)
        for token in ("--candidate-ab", "--keep-ccg", "--canonical-oracle-perf06",
                      "--packed-undo", "--strength-reconstruct"):
            self.assertNotIn("'" + token + "'", block)


    def test_l5_smooth_audit_and_implicit_zero_share_bounded_lane(self):
        source = SCRIPT.read_text(encoding="utf-8")
        line = next(line for line in source.splitlines() if "$SmoothAB = @(" in line)
        self.assertIn("'--layer-grid-audit'", line)
        self.assertIn("'--candidate-ab'", line)
        self.assertIn("'--reconstruction'", line)
        self.assertIn("$Extra -contains '--layer-grid-audit'", source)
        native = (ROOT.parents[2] / "source/blender/editors/sculpt_paint/mesh/sculpt_ops.cc"
                  ).read_text(encoding="utf-8")
        block = native.split("static void multires_perf03_layer_grid_audit(", 1)[1].split(
            "static void multires_audit_json_string", 1)[0]
        self.assertIn("layer.level > 5", block)
        self.assertIn("size_t(8192) * 81", block)
        self.assertLess(block.index("max_grid_samples / size_t(area)"),
                        block.index("for (int grid = 0; grid < expected_grids; grid++)"))

    def test_strength_default_preserves_explicit_legacy_control(self):
        root = ROOT.parents[2]
        rna = (root / "source/blender/makesrna/intern/rna_modifier.cc").read_text(
            encoding="utf-8")
        setter = rna.split("static void rna_MultiresSculptLayer_strength_set(", 1)[1].split(
            "/* LAYER_VISIBLE_INCREMENTAL_V1", 1)[0]
        self.assertIn('std::strcmp(reconstruct_env, "0") == 0', setter)
        self.assertIn("!direct_control && effective_delta != 0.0f", setter)
        self.assertLess(setter.index("bke::multires_layers::commit(*ob)"),
                        setter.index("layer->strength=value;"))
        self.assertIn("old_sampled != new_sampled || reconstruct_strength", setter)
        self.assertLess(setter.index("layer->strength = old_value;"),
                        setter.index("multires_force_sculpt_rebuild(ob)"))
        pilot = (ROOT / "run_perf01_layer_pilot.py").read_text(encoding="utf-8")
        self.assertIn("if args.strength_reconstruct or args.strength_direct_control:", pilot)
        self.assertNotIn('BLENDER_SCULPT_STRENGTH_RECONSTRUCT_PERF04="1" if', pilot)
        self.assertIn('"--strength-direct-control"', pilot)

    def test_restitch_counterfactual_covers_existing_queue(self):
        src = (ROOT.parents[2] / "source/blender/blenkernel/intern/multires.cc").read_text(
            encoding="utf-8")
        block = src.split("static bool multires_perf06_preview_nodes(", 1)[1].split(
            "struct Perf06LiveEvaluatorAudit", 1)[0]
        self.assertIn("pbvh.pending_normal_nodes_perf06(pending_memory)", block)
        self.assertIn("refresh_nodes.insert(int(i))", block)
        self.assertIn("for (int i : refresh_nodes)", block)
        self.assertIn("scope=QUEUE_UNION", block)
        self.assertIn("consumed=0 authority=0", block)
        self.assertIn("BKE_subdiv_ccg_update_normals(reference", block)

    def test_perf06_focused_isolates_candidate_flags(self):
        source = SCRIPT.read_text(encoding="utf-8")
        self.assertIn("if ($Perf06FocusedOnly -and (!$ExistingExe -or $BinaryCommit -ne $Head))", source)
        block = source.split("} elseif ($Perf06FocusedOnly) {", 1)[1].split(
            "} elseif ($ScaleOnly)", 1)[0]
        self.assertEqual(block.count("Invoke-Cell"), 6)
        for token in ("--shared-raw-perf06", "--retained-assets-perf06",
                      "--live-compare-perf06", "--protected-fixture-perf06",
                      "--strength-direct-control"):
            self.assertEqual(block.count("'" + token + "'"), 1)
        self.assertIn("Invoke-Cell 'F06_BASELINE' $Focus", block)
        self.assertIn("'--keep-implicit-zero'", block)
        self.assertIn("'--canonical-oracle-perf06'", block)

if __name__ == "__main__":
    unittest.main()
