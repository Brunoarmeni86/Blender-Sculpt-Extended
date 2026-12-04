# SPDX-License-Identifier: GPL-2.0-or-later
"""Source contract regression gate; not a native execution test."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3]

def require_order(source, *tokens):
    start = 0
    for token in tokens:
        pos = source.find(token, start)
        if pos < 0:
            raise AssertionError(f"Missing/out-of-order lifetime boundary: {token}")
        start = pos + len(token)

def check(ccg, mod):
    helper = ccg.split("Mesh *BKE_subdiv_to_ccg_mesh(", 1)[1].split("SubdivCCG::~SubdivCCG()", 1)[0]
    require_order(helper, "owned_subdiv(&subdiv, bke::subdiv::free)",
                  "eval_begin_from_mesh(", "stats_end(", "if (!evaluator_ready && coarse_mesh.faces_num)",
                  "return nullptr;", "*owned_subdiv.release()", "if (!subdiv_ccg)", "return nullptr;",
                  "result->runtime->subdiv_ccg = std::move(subdiv_ccg)")
    builder = mod.split("static Mesh *multires_as_ccg(", 1)[1].split("static Mesh *modify_mesh(", 1)[0]
    require_order(builder, "if (ccg_settings.resolution < 3)", "return result;",
                  "runtime_data->subdiv = nullptr;", "BKE_subdiv_to_ccg_mesh(")
    caller = mod.split("result = multires_as_ccg(mmd, ctx, mesh, subdiv);", 1)[1]
    require_order(caller, "if (!result)", "result = mesh;", "return result;",
                  "if (!result->runtime->subdiv_ccg)", "return result;",
                  "result->runtime->subdiv_ccg_tot_level", "multires_bind_ccg_view(")

def check_descriptor_entry(ccg):
    entry = ccg.split("std::unique_ptr<SubdivCCG> BKE_subdiv_to_ccg(", 1)[1].split(
        "Mesh *BKE_subdiv_to_ccg_mesh(", 1)[0]
    require_order(entry, "owned_subdiv(&subdiv, bke::subdiv::free)", "#ifdef WITH_OPENSUBDIV",
                  "std::make_unique<SubdivCCG>()", "subdiv_ccg->subdiv = owned_subdiv.release()",
                  "#else", "return {};")

def check_l0_cage(ccg, mod):
    destructor = ccg.split("SubdivCCG::~SubdivCCG()", 1)[1].split("CCGKey BKE_subdiv_ccg_key", 1)[0]
    require_order(destructor, "sculpt_lifetime_witness.retire()", "free(this->subdiv)",
                  "BKE_id_free(nullptr, this->owned_l0_evaluation_cage)")
    caller = mod.split("result = multires_as_ccg(mmd, ctx, mesh, subdiv);", 1)[1]
    require_order(caller, "if (!result)", "return result;", "if (!result->runtime->subdiv_ccg)",
                  "return result;", "if (cage_copy && result != cage_copy)",
                  "owned_l0_evaluation_cage = cage_copy;", "cage_copy = nullptr;",
                  "smooth_l0_reference_prepare(", "multires_bind_ccg_view(")

class Contract(unittest.TestCase):
    def setUp(self):
        self.ccg = (ROOT / "source/blender/blenkernel/intern/subdiv_ccg.cc").read_text()
        self.mod = (ROOT / "source/blender/modifiers/intern/MOD_multires.cc").read_text()

    def test_checked_out_sources(self):
        check(self.ccg, self.mod)

    def test_descriptor_entry(self):
        check_descriptor_entry(self.ccg)

    def test_reject_unguarded_no_opensubdiv(self):
        bad = self.ccg.replace(
            "owned_subdiv(&subdiv, bke::subdiv::free);\n#ifdef WITH_OPENSUBDIV",
            "owned_subdiv(&subdiv, bke::subdiv::free);")
        with self.assertRaises(AssertionError):
            check_descriptor_entry(bad)

    def test_l0_cage_boundary(self):
        check_l0_cage(self.ccg, self.mod)

    def test_reject_missing_cage_transfer(self):
        with self.assertRaises(AssertionError):
            check_l0_cage(self.ccg, self.mod.replace("owned_l0_evaluation_cage = cage_copy;", ""))

    def test_reject_double_owner(self):
        with self.assertRaises(AssertionError):
            check_l0_cage(self.ccg, self.mod.replace("cage_copy = nullptr;", ""))

    def test_reject_early_cage_free(self):
        early = self.ccg.replace("free(this->subdiv);", "/* omitted */")
        with self.assertRaises(AssertionError):
            check_l0_cage(early, self.mod)

    def test_reject_missing_transfer(self):
        with self.assertRaises(AssertionError):
            check(self.ccg.replace("*owned_subdiv.release()", "subdiv"), self.mod)

    def test_reject_missing_cache_retirement(self):
        with self.assertRaises(AssertionError):
            check(self.ccg, self.mod.replace("runtime_data->subdiv = nullptr;", "/* omitted */"))

    def test_reject_missing_null_guard(self):
        with self.assertRaises(AssertionError):
            check(self.ccg, self.mod.replace("if (!result) {", "if (false) {"))

if __name__ == "__main__":
    unittest.main()
