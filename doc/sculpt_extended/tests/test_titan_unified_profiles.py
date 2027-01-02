"""Static profile contract regression; intended for explicit future execution."""
import importlib.util
import pathlib
import unittest

path = pathlib.Path(__file__).resolve().parents[3] / "scripts/startup/sculpt_extended_integrated/titan_unified_profiles.py"
spec = importlib.util.spec_from_file_location("titan_unified_profiles", path)
profiles = importlib.util.module_from_spec(spec)
spec.loader.exec_module(profiles)

class TestProfiles(unittest.TestCase):
    def test_unset_applies_candidate_default(self):
        env = {"OTHER": "x"}
        selection = profiles.resolve_requested_profile(env)
        self.assertEqual(selection, ("PP07_PARALLEL", "candidate_default"))
        self.assertEqual(profiles.apply_requested_profile(env, selection), ("PP07_PARALLEL", ()))
        self.assertEqual(env, {"OTHER": "x", **profiles.desired_flags("PP07_PARALLEL")})

    def test_explicit_off_and_empty_are_inert(self):
        for value in ("OFF", ""):
            env = {profiles.PROFILE_ENV: value, "OTHER": "x"}
            before = env.copy()
            self.assertEqual(profiles.resolve_requested_profile(env), (None, "disabled"))
            self.assertEqual(profiles.apply_requested_profile(env), (None, ()))
            self.assertEqual(env, before)

    def test_raw_replay_is_not_mixed_with_candidate_default(self):
        for name, value in (("BLENDER_PP07_AUDIT_GRAPH_PARALLEL_V01", "1"),
                            ("BLENDER_SCULPT_POLYPAINT_CPU", "0"),
                            ("BLENDER_SCULPT_POLYPAINT_LAZY_MASTER", "1"),
                            ("BLENDER_SCULPT_POLYPAINT_WORK_MB", "512"),
                            ("BLENDER_PP08_PROTECTION_PROBE", "1")):
            env = {name: value}
            self.assertEqual(profiles.resolve_requested_profile(env), (None, "raw_environment"))
            self.assertEqual(profiles.apply_requested_profile(env), (None, ()))
            self.assertEqual(env, {name: value})

    def test_explicit_profile_with_compatible_raw_override(self):
        env = {profiles.PROFILE_ENV: "PP07_PARALLEL", "BLENDER_SCULPT_POLYPAINT_CPU": "1"}
        self.assertEqual(profiles.apply_requested_profile(env), ("PP07_PARALLEL", ()))
        self.assertEqual(env["BLENDER_PP07_AUDIT_GRAPH_PARALLEL_V01"], "1")

    def test_invalid_profile_is_inert(self):
        env = {profiles.PROFILE_ENV: "TYPO"}
        before = env.copy()
        with self.assertRaises(ValueError):
            profiles.apply_requested_profile(env)
        self.assertEqual(env, before)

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
