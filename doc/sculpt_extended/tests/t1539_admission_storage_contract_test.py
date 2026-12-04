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
                  "multires_publication_recovery_required(*owner)", "ccg->dirty.coords",
                  "ccg->dirty.hidden", "ccg->dirty.masks", "ss->cache", "ss->filter_cache",
                  "ss->expand_cache", "native_batch_probe_enabled()", "batch_active()")
    remove = ed.split("bool modifier_remove(ReportList", 1)[1].split("static bool modifiers_clear_impl", 1)[0]
    require_order(remove, "if (!multires_modifier_removal_admitted(bmain, ob))", "return false;", "object_modifier_remove(")
    clear = ed.split("static bool modifiers_clear_impl(", 1)[1].split("void modifiers_clear(", 1)[0]
    require_order(clear, "!multires_modifier_removal_admitted(bmain, ob)", "return false;", "while (md)", "object_modifier_remove(")

def check_cache(obj):
    copy = obj.split("static void copy_ccg_data(", 1)[1].split("static bool object_update_from_subsurf_ccg", 1)[0]
    require_order(copy, "if (mesh_dst == mesh_src)", "return;", "CustomData_free_layer(")
    flush = obj.split("static void object_update_from_subsurf_ccg(", 1)[1].split("void BKE_object_eval_assign_data", 1)[0]
    require_order(flush, "if (!mesh_orig || !data_orig", "return false;", "mesh_cow->corners_num != mesh_orig->corners_num",
                  "mesh_cow->faces_num != mesh_orig->faces_num", "mesh_cow->corner_verts().begin()",
                  "return false;", "multires_flush_mask_updates(", "if (!multiresModifier_reshapeFromCCG(",
                  'report_refusal("Multires cache reshape failed")', "return false;",
                  "copy_ccg_data(mesh_cow, mesh_orig, CD_MDISPS)", "subdiv_ccg->dirty.coords = false")

def check_optional_eviction(obj):
    checked = obj.split("bool BKE_object_try_free_derived_caches(", 1)[1].split(
        "void BKE_object_free_caches(", 1)[0]
    require_order(checked, "ss->subdiv_ccg", "return false;",
                  "if (!object_update_from_subsurf_ccg(ob))", "return false;",
                  "object_discard_derived_caches(ob)", "return true;")
    purge = obj.split("void BKE_object_free_caches(", 1)[1]
    require_order(purge, "BKE_object_try_free_derived_caches(object)",
                  "update_flag |= ID_RECALC_GEOMETRY")

def check_borrows(multi, disp):
    if "== &ss.multires_modifier->modifier" in multi or "== &ss->multires_modifier->modifier" in multi:
        raise AssertionError("Dereference of cached modifier before stack membership")
    init = disp.split("static void initialize(Displacement *displacement)", 1)[1].split("static void eval_displacement", 1)[0]
    require_order(init, "if (!data.borrowed_native_shadow)", "multiresModifier_ensure_external_read(",
                  "data.mdisps = static_cast<const MDisps *>",
                  "data.masks = static_cast<const GridPaintMask *>", "data.is_initialized = true;")

class Contract(unittest.TestCase):
    def setUp(self):
        self.ed = (ROOT / "editors/object/object_modifier.cc").read_text()
        self.obj = (ROOT / "blenkernel/intern/object.cc").read_text()
        self.multi = (ROOT / "blenkernel/intern/multires.cc").read_text()
        self.disp = (ROOT / "blenkernel/intern/subdiv_displacement_multires.cc").read_text()

    def test_source(self):
        check_remove(self.ed)
        check_cache(self.obj)
        check_optional_eviction(self.obj)
        check_borrows(self.multi, self.disp)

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

    def test_dirty_shared_owner(self):
        with self.assertRaises(AssertionError):
            check_remove(self.ed.replace("ccg->dirty.hidden", "false"))

    def test_missing_external_rebind(self):
        with self.assertRaises(AssertionError):
            check_borrows(self.multi, self.disp.replace("data.mdisps = static_cast<const MDisps *>", "/* missing */"))

    def test_stale_modifier(self):
        with self.assertRaises(AssertionError):
            check_borrows(self.multi + " == &ss.multires_modifier->modifier", self.disp)

if __name__ == "__main__":
    unittest.main()
