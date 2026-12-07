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
            "} elseif ($ScaleOnly)", 1)[0]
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

if __name__ == "__main__":
    unittest.main()
