"""Static profile contract regression; intended for explicit future execution."""
import importlib.util
import pathlib
import unittest

path = pathlib.Path(__file__).resolve().parents[3] / "scripts/startup/sculpt_extended_integrated/titan_unified_profiles.py"
spec = importlib.util.spec_from_file_location("titan_unified_profiles", path)
profiles = importlib.util.module_from_spec(spec)
spec.loader.exec_module(profiles)

class TestProfiles(unittest.TestCase):
    def test_unset_leaves_environment(self):
        env = {"OTHER": "x"}
        self.assertEqual(profiles.apply_requested_profile(env), (None, ()))
        self.assertEqual(env, {"OTHER": "x"})

    def test_parallel_isolation(self):
        env = {profiles.PROFILE_ENV: "PP07_PARALLEL"}
        self.assertEqual(profiles.apply_requested_profile(env), ("PP07_PARALLEL", ()))
        self.assertEqual(env["BLENDER_PP07_AUDIT_GRAPH_PARALLEL_V01"], "1")
        self.assertEqual(env["BLENDER_PP07_AUDIT_COMPACT_GRAPH_V01"], "0")
        self.assertEqual(env["BLENDER_PP08_LOCAL_STENCIL_V01"], "0")

    def test_conflict_no_partial_change(self):
        env = {profiles.PROFILE_ENV: "PP08_STENCIL", "BLENDER_PP09_V01": "1"}
        before = env.copy()
        self.assertEqual(profiles.apply_requested_profile(env), ("PP08_STENCIL", ("BLENDER_PP09_V01",)))
        self.assertEqual(env, before)

    def test_protection_probe_not_part_of_performance_profile(self):
        env = {profiles.PROFILE_ENV: "PP08_STENCIL", "BLENDER_PP08_PROTECTION_PROBE": "1"}
        before = env.copy()
        self.assertEqual(profiles.apply_requested_profile(env),
                         ("PP08_STENCIL", ("BLENDER_PP08_PROTECTION_PROBE",)))
        self.assertEqual(env, before)

    def test_pp08_budget_and_reference(self):
        off = profiles.desired_flags("PP08_REFERENCE")
        on = profiles.desired_flags("PP08_STENCIL")
        self.assertEqual([k for k in on if on[k] != off[k]], ["BLENDER_PP08_LOCAL_STENCIL_V01"])
        self.assertEqual(on["BLENDER_SCULPT_POLYPAINT_WORK_MB"], "512")
        self.assertEqual(on["BLENDER_PP10_SMEAR_PREPARED"], "0")

if __name__ == "__main__":
    program = unittest.main(argv=[__file__], exit=False)
    if not program.result.wasSuccessful():
        raise RuntimeError("TITAN profile regression failed")
