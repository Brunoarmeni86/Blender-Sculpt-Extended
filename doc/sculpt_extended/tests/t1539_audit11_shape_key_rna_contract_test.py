# SPDX-License-Identifier: GPL-2.0-or-later
"""Source integration gates, not native RNA/CCG parity."""
import unittest
from pathlib import Path
ROOT = Path("source/blender")
def read(path):
    return (ROOT / path).read_text()
class Contract(unittest.TestCase):
    def test_context_and_deferred_guard(self):
        key = read("makesrna/intern/rna_key.cc")
        access = read("makesrna/intern/rna_access.cc")
        for setter in ("value", "slider_min", "slider_max"):
            body = key.split(f"static void rna_ShapeKey_{setter}_set(", 1)[1].split("\n}", 1)[0]
            self.assertIn("rna_shape_key_controls_require_transaction(ptr)", body)
            definition = key.split(f'RNA_def_property(srna, "{setter}", PROP_FLOAT', 1)[1]
            self.assertIn("PROP_NO_DEG_UPDATE", definition.split("RNA_def_property_update", 1)[0])
        for update in ("value_update", "update_minmax"):
            body = key.split(f"static void rna_ShapeKey_{update}(", 1)[1].split("\n}", 1)[0]
            self.assertLess(body.index("rna_shape_key_controls_require_transaction(ptr)"),
                            body.index("rna_Key_update_data("))
            self.assertIn("return;", body.split("rna_Key_update_data(", 1)[0])
        self.assertIn("BKE_animsys_is_copying_to_original()", key)
        self.assertIn("BLI_findindex(&bmain->shapekeys, key)", key)
        self.assertIn("BLI_findindex(&key->block, key_block)", key)
        self.assertIn("rna_shape_key_control_transaction(bmain, ptr, prop->identifier, value)", access)
        bulk = access.split("static int rna_raw_access(", 1)[1]
        self.assertLess(bulk.index("rna_shape_key_controls_require_transaction(ptr)"),
                        bulk.index("memcpy(outp, inp"))
        self.assertIn("RNA_property_float_set_with_main(bmain, ptr, prop, value)", access)
        self.assertIn("RNA_property_float_set_with_main(C ? CTX_data_main(C) : nullptr",
                      read("editors/interface/interface.cc"))
        self.assertIn("if (!button_value_set(but, data->value, C))",
                      read("editors/interface/interface_handlers.cc"))
        self.assertIn("RNA_property_float_set_with_main(C ? CTX_data_main(C) : nullptr",
                      read("python/intern/bpy_rna.cc"))
    def test_canonical_owner_resolution(self):
        key = read("makesrna/intern/rna_key.cc")
        resolve = key.split("static Key *rna_ShapeKey_find_key(", 1)[1].split("\n}", 1)[0]
        for kind in ("ID_KE", "ID_ME", "ID_OB"):
            self.assertIn(kind, resolve)
        guard = key.split("bool rna_shape_key_controls_require_transaction(", 1)[1].split("\n}", 1)[0]
        self.assertIn("rna_ShapeKey_find_key(ptr->owner_id)", guard)
        self.assertIn("DEG_is_evaluated_id(&key->id)", guard)
        transaction = key.split("bool rna_shape_key_control_transaction(", 1)[1].split(
            "static void rna_ShapeKey_value_update(", 1)[0]
        self.assertIn("rna_ShapeKey_find_key(ptr->owner_id)", transaction)
        self.assertIn("DEG_is_evaluated_id(&key->id)", transaction)
        self.assertIn("BLI_findindex(&bmain->shapekeys, key)", transaction)
        self.assertIn("DEG_id_tag_update(&key->id,", transaction)
        update = key.split("static void rna_Key_update_data(", 1)[1].split("\n}", 1)[0]
        self.assertIn("rna_ShapeKey_find_key(ptr->owner_id)", update)
        self.assertIn("if (!bmain || !key)", update)

    def test_fixture_only_tag_isolation(self):
        key=read("makesrna/intern/rna_key.cc")
        tx=key.split("bool rna_shape_key_control_transaction(",1)[1].split(
            "static void rna_ShapeKey_value_update(",1)[0]
        for marker in ("uint tag = ID_RECALC_SYNC_TO_EVAL | ID_RECALC_PARAMETERS",
                       "T1539_AUDIT11_FIXTURE", "outcome == Outcome::Local && changed && !range_changed",
                       'STREQ(identifier, "value")', 'STREQ(fixture, "1")',
                       'STREQ(probe, "SYNC_ONLY")','STREQ(probe, "PARAMETERS_ONLY")',
                       "DEG_id_tag_update(&key->id, tag)"):
            self.assertIn(marker,tx)
        self.assertLess(tx.index("outcome == Outcome::Local && changed && !range_changed"),
                        tx.index("tag = ID_RECALC_SYNC_TO_EVAL;"))
    def test_range_constant_and_view_admission(self):
        key = read("makesrna/intern/rna_key.cc")
        self.assertIn("static constexpr float SHAPEKEY_SLIDER_TOL", key)
        self.assertNotIn("undef SHAPEKEY_SLIDER_TOL", key)
        source = read("blenkernel/intern/multires.cc")
        guard = source.split("static bool multires_shape_key_view_witness_valid(", 1)[1].split(
            "Outcome multires_try_set_shape_key_value(", 1)[0]
        self.assertIn("multires_native_ccg_witness_valid(&object)", guard)
        self.assertIn("multires_pbvh_ccg_lifetime.matches(ss->subdiv_ccg)", guard)
        tx = source.split("Outcome multires_try_set_shape_key_value(", 1)[1].split(
            "bool multires_try_set_sculpt_level(", 1)[0]
        self.assertGreaterEqual(tx.count("multires_shape_key_view_witness_valid(object)"), 3)
        ui = read("editors/interface/interface_handlers.cc").split("static void apply_but_NUM(", 1)[1].split(
            "static void apply_but_VEC(", 1)[0]
        refusal = ui.split("if (!button_value_set(but, data->value, C))", 1)[1]
        self.assertLess(refusal.index("return;"), refusal.index("apply_but_func(C, but)"))

    def test_secondary_admission(self):
        key = read("makesrna/intern/rna_key.cc")
        body = key.split("bool rna_shape_key_secondary_write_allowed(", 1)[1].split(
            "static void rna_ShapeKey_value_set(", 1)[0]
        for marker in ("rna_shape_key_controls_require_transaction(ptr)", "BLI_thread_is_main()",
                       "BLI_findindex(&bmain->shapekeys, key)", "BLI_findindex(&bmain->meshes, mesh)",
                       "multires_publication_recovery_required(*mesh)", "for (Object &ob : bmain->objects)",
                       "ob.mode & OB_MODE_SCULPT"):
            self.assertIn(marker, body)
        access = read("makesrna/intern/rna_access.cc")
        guard = access.split("static bool rna_shape_key_secondary_property(", 1)[1].split(
            "bool RNA_property_float_set_with_main(", 1)[0]
        for marker in ('"mute"', '"relative_key"', '"vertex_group"', '"use_relative"',
                       '"ShapeKeyPoint"', '"active_shape_key_index"'):
            self.assertIn(marker, guard)
        for path in ("python/intern/bpy_rna.cc", "editors/interface/interface_handlers.cc"):
            self.assertIn("RNA_property_shape_key_secondary_write_allowed(", read(path))
        reset = access.split("bool RNA_property_reset(", 1)[1]
        self.assertLess(reset.index("RNA_property_shape_key_secondary_write_allowed("),
                        reset.index("RNA_property_boolean_set("))

    def test_object_data_compares_canonical_id(self):
        key = read("makesrna/intern/rna_key.cc")
        self.assertNotRegex(key, r"ob\.data\s*!=\s*mesh\b")
        self.assertEqual(key.count("ob.data != &mesh->id"), 2)

    def test_native_evaluator_cleanup_preprocessor_boundary(self):
        src = read("blenkernel/intern/multires_sculpt_layers.cc")
        self.assertIn('#include "BLI_memory_utils.hh"', src)
        body = src.split("bool shape_key_fast_update(", 1)[1]
        cleanup = body.split("const auto restore_or_retire_evaluators = [&]() {", 1)[1].split(
            "BLI_SCOPED_DEFER(restore_or_retire_evaluators);", 1)[0]
        self.assertIn("#ifdef WITH_OPENSUBDIV", cleanup)
        self.assertIn("#endif\n  };", cleanup)
        self.assertIn("subdiv->evaluator = previous_evaluator;", cleanup)
        self.assertIn("subdiv->displacement_evaluator = previous_displacement;", cleanup)
        self.assertIn("subdiv->shape_key_spare_evaluator = previous_evaluator;", cleanup)
        self.assertNotIn("BLI_SCOPED_DEFER([&]", body)
        self.assertIn("const bool verify_index = !verify_index_env || verify_index_env[0] != '0';", body)
        self.assertIn('use_index ? (verify_index ? "VERIFY" : "FAST")', body)

    def test_native_outer_boundary(self):
        src = read("blenkernel/intern/multires.cc").split(
            "Outcome multires_try_set_shape_key_value(", 1)[1].split(
            "\n}\n", 1)[0]
        # Stop at the transaction's own unindented closing brace, not at
        # a later function: RC2 clean rebuild has a separate outer boundary.
        self.assertTrue(src.rstrip().endswith("return outcome;"))
        markers = ("UnboundNativeBoundary boundary(", "if (!boundary)",
                   "multires_shape_key_view_witness_valid(object)", "ss->cache ||",
                   "bke::shape_key_value_transaction::apply(",
                   "multires_flush_sculpt_updates_impl(&object, nullptr)",
                   "shape_key_fast_update(object, key, key_block)",
                   "multires_force_sculpt_rebuild_impl(&object)", "SHAPEKEY_TRANSACTION")
        cursor = 0
        for marker in markers:
            cursor = src.index(marker, cursor) + len(marker)
        self.assertNotIn("multires_force_sculpt_rebuild(&object)", src)
        self.assertNotIn("multires_flush_sculpt_updates(&object", src)
        self.assertNotIn("bke::multires_layers::commit(", src)

if __name__ == "__main__":
    unittest.main()
