# SPDX-License-Identifier: GPL-2.0-or-later
"""AUDIT07E-G static contracts, not native execution or concurrency tests."""
from pathlib import Path
import unittest
from t1539_ccg_ownership_contract_test import require_order

ROOT = Path(__file__).resolve().parents[3] / "source/blender"

def check_remove(ed):
    guard = ed.split("static bool multires_modifier_removal_admitted(", 1)[1].split("bool modifier_remove(", 1)[0]
    require_order(guard, "multires_publication_recovery_required(*ob)", "bmain->objects.first",
                  "owner->data != ob->data", "object_has_modifier(owner",
                  "multires_publication_recovery_required(*owner)", "ss->subdiv_ccg",
                  "ss->cache", "ss->filter_cache",
                  "ss->expand_cache", "native_batch_probe_enabled()", "batch_active()")
    remove = ed.split("bool modifier_remove(ReportList", 1)[1].split("static bool modifiers_clear_impl", 1)[0]
    require_order(remove, "if (!multires_modifier_removal_admitted(bmain, ob))", "return false;", "object_modifier_remove(")
    clear = ed.split("static bool modifiers_clear_impl(", 1)[1].split("void modifiers_clear(", 1)[0]
    require_order(clear, "!multires_modifier_removal_admitted(bmain, ob)", "return false;", "while (md)", "object_modifier_remove(")

def check_cache(obj):
    copy = obj.split("static void copy_ccg_data(", 1)[1].split("static bool object_update_from_subsurf_ccg", 1)[0]
    require_order(copy, "if (mesh_dst == mesh_src)", "return;", "CustomData_free_layer(")
    flush = obj.split("static bool object_update_from_subsurf_ccg(", 1)[1].split("void BKE_object_eval_assign_data", 1)[0]
    require_order(flush, "md_eval.persistent_uid == md.persistent_uid",
                  "if (mmd_eval && multires_flush_sculpt_updates(object_orig))",
                  "bke::multires_layers::copy(*mmd_eval, mmd)")
    require_order(flush, "if (!mesh_orig || !data_orig", "return false;", "mesh_cow->corners_num != mesh_orig->corners_num",
                  "mesh_cow->faces_num != mesh_orig->faces_num", "mesh_cow->corner_verts().begin()",
                  "return false;", "multires_flush_mask_updates(", "if (!multiresModifier_reshapeFromCCG(",
                  'report_refusal("Multires cache reshape failed")', "return false;",
                  "copy_ccg_data(mesh_cow, mesh_orig, CD_MDISPS)", "subdiv_ccg->dirty.coords = false")

def check_optional_eviction(obj):
    checked = obj.split("bool BKE_object_try_free_derived_caches(", 1)[1].split(
        "void BKE_object_free_caches(", 1)[0]
    require_order(checked, "BLI_thread_is_main()", "ss->subdiv_ccg", "return false;",
                  "if (!object_update_from_subsurf_ccg(ob))", "return false;",
                  "object_discard_derived_caches(ob)", "return true;")
    purge = obj.split("void BKE_object_free_caches(", 1)[1]
    require_order(purge, "BKE_object_try_free_derived_caches(object)",
                  "update_flag |= ID_RECALC_GEOMETRY")

def check_external_path(multi, rna):
    reload = multi.split("bool multires_force_external_reload(", 1)[1].split(
        "/* reset the multires levels", 1)[0]
    require_order(reload, "BLI_thread_is_main()", "ID_REAL_USERS(&mesh->id) > 1",
                  "ss->subdiv_ccg", "UnboundNativeBoundary boundary", "sculpt_layers.is_empty()",
                  "multires_flush_sculpt_updates_impl(object, nullptr)",
                  "if (!CustomData_external_path_has_layers(", "return false;",
                  "multires_retire_sculpt_view_after_flush(object)",
                  "STRNCPY(mesh->corner_data.external->filepath, filepath)",
                  "CustomData_external_reload(", "return true;")
    setter = rna.split("static void rna_MultiresModifier_filepath_set(", 1)[1].split(
        "static int rna_MultiresModifier_filepath_length", 1)[0]
    require_order(setter, "if (!multires_force_external_reload(ob, value))", "return;",
                  "DEG_id_tag_update(")
    assert "STRNCPY" not in setter
    property_def = rna.split('"rna_MultiresModifier_filepath_set");', 1)[1].split(
        'prop = RNA_def_property(srna, "show_only_control_edges"', 1)[0]
    assert "RNA_def_property_update" not in property_def

def check_mode_exit(sculpt):
    exit_body = sculpt.split("bool object_sculpt_mode_exit(Main &bmain", 1)[1].split(
        "bool object_sculpt_mode_exit(bContext", 1)[0]
    require_order(exit_body, "ss->subdiv_ccg", "ss->cache", "ss->filter_cache",
                  "ss->expand_cache", "return false;", "multires_flush_sculpt_updates(&ob)",
                  "BKE_sculptsession_free(&ob)")

def check_extract_exit(extract):
    body = extract.split("static wmOperatorStatus geometry_extract_apply(", 1)[1]
    require_order(body, "if (!ed::sculpt_paint::object_sculpt_mode_exit(C, depsgraph))",
                  "return OPERATOR_CANCELLED;", "CTX_data_ensure_evaluated_depsgraph(C)",
                  "BKE_id_copy(")

def check_borrows(multi, disp):
    if "== &ss.multires_modifier->modifier" in multi or "== &ss->multires_modifier->modifier" in multi:
        raise AssertionError("Dereference of cached modifier before stack membership")
    init = disp.split("static void initialize(Displacement *displacement)", 1)[1].split("static void eval_displacement", 1)[0]
    require_order(init, "if (!data.borrowed_native_shadow)", "multiresModifier_ensure_external_read(",
                  "data.mdisps = static_cast<const MDisps *>",
                  "data.masks = static_cast<const GridPaintMask *>", "data.is_initialized = true;")

def check_layer_weight_refusal(rna):
    setter = rna.split("static void rna_MultiresSculptLayer_strength_set(", 1)[1].split(
        "/* LAYER_VISIBLE_INCREMENTAL_V1", 1)[0]
    require_order(setter, "const bool prepared", "if (!prepared)",
                  "BKE_modifier_set_error(ob, &md", "return;", "layer->strength=value;")
    refusal = setter.split("if (!prepared)", 1)[1].split("layer->strength=value;", 1)[0]
    if "multires_force_sculpt_rebuild(" in refusal or "DEG_id_tag_update(" in refusal:
        raise AssertionError("A refused Layer Weight cannot schedule cache eviction")

    callback = rna.split("static void rna_MultiresSculptLayer_strength_animation_update(", 1)[1].split(
        "static void rna_MultiresSculptLayer_strength_update(", 1)[0]
    require_order(callback, "if (ob && (ob->mode & OB_MODE_SCULPT) == 0)",
                  "DEG_id_tag_update(", "WM_main_add_notifier(")
    property_def = rna.split('RNA_def_property_float_funcs(prop, nullptr, '
                             '"rna_MultiresSculptLayer_strength_set", nullptr);', 1)[1].split(
        'prop = RNA_def_property(srna, "visible"', 1)[0]
    require_order(property_def, "PROP_FORCE_GEOMETRY_EVAL | PROP_NO_DEG_UPDATE",
                  '"rna_MultiresSculptLayer_strength_animation_update"')



class Contract(unittest.TestCase):
    def setUp(self):
        self.ed = (ROOT / "editors/object/object_modifier.cc").read_text()
        self.obj = (ROOT / "blenkernel/intern/object.cc").read_text()
        self.rna = (ROOT / "makesrna/intern/rna_modifier.cc").read_text()
        self.sculpt = (ROOT / "editors/sculpt_paint/mesh/sculpt_ops.cc").read_text()
        self.extract = (ROOT / "editors/sculpt_paint/mesh/sculpt_mask_extract.cc").read_text()
        self.multi = (ROOT / "blenkernel/intern/multires.cc").read_text()
        self.disp = (ROOT / "blenkernel/intern/subdiv_displacement_multires.cc").read_text()

    def test_source(self):
        check_remove(self.ed)
        check_cache(self.obj)
        check_optional_eviction(self.obj)
        check_borrows(self.multi, self.disp)

    def test_layer_weight_refusal(self):
        check_layer_weight_refusal(self.rna)

    def test_layer_weight_refuses_rebuild_after_commit_failure(self):
        with self.assertRaises(AssertionError):
            check_layer_weight_refusal(self.rna.replace(
                "if (!prepared) {", "if (!prepared) { multires_force_sculpt_rebuild(ob);", 1))

    def test_layer_weight_refuses_implicit_geometry_invalidation(self):
        with self.assertRaises(AssertionError):
            check_layer_weight_refusal(self.rna.replace(
                "PROP_FORCE_GEOMETRY_EVAL | PROP_NO_DEG_UPDATE", "PROP_FORCE_GEOMETRY_EVAL"))


    def test_external_path(self):
        check_external_path(self.multi, self.rna)

    def test_external_rejects_unconditional_eval_tag(self):
        with self.assertRaises(AssertionError):
            check_external_path(self.multi, self.rna.replace(
                "/* The setter tags geometry only after the external path change is admitted. */",
                'RNA_def_property_update(prop, 0, "rna_Modifier_update");'))

    def test_external_rejects_unchecked_replacement_file(self):
        with self.assertRaises(AssertionError):
            check_external_path(self.multi.replace(
                "if (!CustomData_external_path_has_layers(", "if (CustomData_external_path_has_layers("),
                self.rna)

    def test_external_rejects_early_path_mutation(self):
        write = "STRNCPY(mesh->corner_data.external->filepath, filepath);"
        with self.assertRaises(AssertionError):
            check_external_path(self.multi.replace(write, "").replace(
                "  if (!BLI_thread_is_main() || !object || !filepath",
                f"  {write}\n  if (!BLI_thread_is_main() || !object || !filepath"), self.rna)

    def test_mode_exit(self):
        check_mode_exit(self.sculpt)

    def test_extract_exit(self):
        check_extract_exit(self.extract)

    def test_extract_rejects_ignored_mode_exit(self):
        with self.assertRaises(AssertionError):
            check_extract_exit(self.extract.replace(
                "if (!ed::sculpt_paint::object_sculpt_mode_exit(C, depsgraph))",
                "ed::sculpt_paint::object_sculpt_mode_exit(C, depsgraph);"))

    def test_mode_exit_rejects_missing_filter_guard(self):
        with self.assertRaises(AssertionError):
            check_mode_exit(self.sculpt.replace(
                "ss->subdiv_ccg && (ss->cache || ss->filter_cache || ss->expand_cache)",
                "ss->subdiv_ccg && (ss->cache || ss->expand_cache)"))

    def test_layer_copy_rejects_name_only(self):
        with self.assertRaises(AssertionError):
            check_cache(self.obj.replace("md_eval.persistent_uid == md.persistent_uid",
                                         "STREQ(md_eval.name, md.name)"))

    def test_missing_shared_scan(self):
        with self.assertRaises(AssertionError):
            check_remove(self.ed.replace("owner->data != ob->data", "false"))

    def test_ignored_reshape(self):
        with self.assertRaises(AssertionError):
            check_cache(self.obj.replace("if (!multiresModifier_reshapeFromCCG(", "if (multiresModifier_reshapeFromCCG("))

    def test_unchecked_eviction(self):
        with self.assertRaises(AssertionError):
            check_optional_eviction(self.obj.replace(
                "if (!object_update_from_subsurf_ccg(ob))", "object_update_from_subsurf_ccg(ob);"))

    def test_bound_shared_owner(self):
        with self.assertRaises(AssertionError):
            check_remove(self.ed.replace("ss->subdiv_ccg ||", ""))

    def test_missing_external_rebind(self):
        with self.assertRaises(AssertionError):
            check_borrows(self.multi, self.disp.replace("data.mdisps = static_cast<const MDisps *>", "/* missing */"))

    def test_stale_modifier(self):
        with self.assertRaises(AssertionError):
            check_borrows(self.multi + " == &ss.multires_modifier->modifier", self.disp)

if __name__ == "__main__":
    unittest.main()
