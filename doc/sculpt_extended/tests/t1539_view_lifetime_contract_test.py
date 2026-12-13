# SPDX-License-Identifier: GPL-2.0-or-later
"""D4.3 source contract checks. Native behavior still needs native tests."""
from pathlib import Path
import unittest
from t1539_ccg_ownership_contract_test import require_order

ROOT = Path(__file__).resolve().parents[3] / "source/blender/blenkernel/intern"

def check_pbvh(paint):
    free = paint.split("void BKE_sculptsession_free_pbvh(", 1)[1].split("void BKE_sculptsession_bm_to_me_for_render", 1)[0]
    require_order(free, "ss->pbvh.reset()", "ss->multires_pbvh_ccg_lifetime.bind(nullptr, nullptr)")
    bind = paint.split("void SculptSession::multires_bind_ccg_view(", 1)[1].split("bool SculptSession::multires_ccg_view_valid()", 1)[0]
    if "multires_pbvh_ccg_lifetime.bind(" in bind:
        raise AssertionError("Session rebinding must not renew PBVH witness")
    ensure = paint.split("pbvh::Tree &pbvh_ensure(", 1)[1].split("const pbvh::Tree *pbvh_get(", 1)[0]
    require_order(ensure, "if (pbvh::Tree *pbvh = pbvh_get(object))",
                  "!ss.multires_pbvh_ccg_lifetime.matches(ss.subdiv_ccg)",
                  'native_batch_record("PBVH_CCG_BINDING_MISMATCH", false)',
                  "return *pbvh;", "ss.pbvh = build_pbvh_from_ccg(&object, ccg)",
                  "ss.multires_pbvh_ccg_lifetime.bind(&ccg, &ccg.sculpt_lifetime_witness)")

def check_index(ccg):
    require_order(ccg, "coarse_face_offsets_storage = Array<int>(coarse_mesh.faces().data())",
                  "coarse_grid_to_face_storage = Array<int>(coarse_mesh.corner_to_face_map())",
                  "faces = OffsetIndices<int>(subdiv_ccg->coarse_face_offsets_storage.as_span())",
                  "grid_to_face_map = subdiv_ccg->coarse_grid_to_face_storage.as_span()",
                  "subdiv_ccg_alloc_elements(*subdiv_ccg, subdiv, settings)")

def check_retire(mesh, obj):
    free = mesh.split("static void mesh_free_data(ID *id)", 1)[1].split("static void mesh_foreach_id", 1)[0]
    require_order(free, "mesh->runtime->subdiv_ccg.reset()", "CustomData_free(&mesh->vert_data)",
                  "CustomData_free(&mesh->corner_data)", "delete mesh->runtime")
    eviction = obj.split("void BKE_object_free_derived_caches(Object *ob)", 1)[1].split("bool BKE_object_try_free_derived_caches", 1)[0]
    require_order(eviction, "if (!object_update_from_subsurf_ccg(ob))",
                  "REFUSED_MANDATORY_DISCARD", "object_discard_derived_caches(ob)")
    discard = obj.split("static void object_discard_derived_caches(Object *ob)", 1)[1].split(
        "void BKE_object_free_derived_caches", 1)[0]
    require_order(discard, "if (ob->runtime->is_data_eval_owned)",
                  "Mesh *mesh_eval = id_cast<Mesh *>(data_eval)",
                  'std::getenv("BLENDER_MULTIRES_SEPARATE_SESSION_V01")',
                  "G.background", "ID_TAG_COPIED_ON_EVAL", "mesh_eval->runtime->subdiv_ccg",
                  "DEG_get_original(ob)", "BKE_sculpt_separate_retire_idle_ccg(",
                  "BKE_id_free(nullptr, mesh_eval)")
    flush = obj.split("static bool object_update_from_subsurf_ccg(Object *object)", 1)[1].split("void BKE_object_eval_assign_data", 1)[0]
    require_order(flush, "multires_publication_recovery_required(*object_orig)",
                  "ss->subdiv_ccg != subdiv_ccg", "multires_flush_sculpt_updates(object_orig)")

def check_separate_idle_retirement(paint):
    body = paint.split("void BKE_sculpt_separate_retire_idle_ccg(", 1)[1].split(
        "static void separate_session_lifetime_ready(", 1)[0]
    require_order(body, "if (!separate_session_lifetime_probe(object)) return;",
                  "ss->subdiv_ccg != &ccg", "ss->multires_ccg_lifetime.generation()",
                  "ss->multires_ccg_lifetime.same_instance(",
                  "ss->multires_pbvh_ccg_lifetime.same_instance(",
                  "!ss->cache && !ss->filter_cache && !ss->expand_cache && !ss->bm",
                  "!ss->multires_mutation_probe.batch_active()",
                  "!ss->multires_mutation_probe.exclusive_active()",
                  "!ccg.dirty.coords && !ccg.dirty.hidden && !ccg.dirty.masks",
                  "changed_nodes(type, memory).is_empty()",
                  "changed_color_nodes(memory).is_empty()",
                  "if (!admitted)", "return;",
                  "ccg.sculpt_lifetime_witness.observe().lock()",
                  "BKE_sculptsession_free_pbvh(object)",
                  "ss->multires_bind_ccg_view(nullptr)",
                  "witness->alive.load(std::memory_order_acquire)",
                  "ss->multires_pbvh_ccg_lifetime.generation() == 0",
                  "ss->multires_ccg_lifetime.generation() == 0")


def check_pre_eviction(update):
    body = update.split("void mesh_data_update(Depsgraph &depsgraph,", 1)[1]
    require_order(body, "const bool active_depsgraph = DEG_is_active(&depsgraph)",
                  "native_lifetime_probe_enabled()", "DEG_get_original(&ob)",
                  "ss->multires_mutation_probe.batch_active()",
                  'native_batch_record("EVICT_DURING_BATCH", false)',
                  "BKE_object_free_derived_caches(&ob)",
                  "BKE_sculpt_update_object_before_eval(&ob)")

class Contract(unittest.TestCase):
    def setUp(self):
        self.p = (ROOT / "paint.cc").read_text()
        self.c = (ROOT / "subdiv_ccg.cc").read_text()
        self.m = (ROOT / "mesh.cc").read_text()
        self.o = (ROOT / "object.cc").read_text()
        self.u = (ROOT / "mesh_data_update.cc").read_text()

    def test_source(self):
        check_pbvh(self.p)
        check_index(self.c)
        check_retire(self.m, self.o)
        check_pre_eviction(self.u)
        check_separate_idle_retirement(self.p)

    def test_missing_separate_retirement(self):
        with self.assertRaises(AssertionError):
            check_retire(self.m, self.o.replace("BKE_sculpt_separate_retire_idle_ccg(", "unrelated_call("))

    def test_missing_separate_idle_guard(self):
        with self.assertRaises(AssertionError):
            check_separate_idle_retirement(self.p.replace(
                "!ccg.dirty.coords && !ccg.dirty.hidden && !ccg.dirty.masks", "true"))

    def test_missing_separate_pending_color_guard(self):
        with self.assertRaises(AssertionError):
            check_separate_idle_retirement(self.p.replace(
                "changed_color_nodes(memory).is_empty()", "nodes_num() == 0"))

    def test_missing_separate_binding_detach(self):
        with self.assertRaises(AssertionError):
            check_separate_idle_retirement(self.p.replace("ss->multires_bind_ccg_view(nullptr);", ""))

    def test_missing_pre_eviction_probe(self):
        with self.assertRaises(AssertionError):
            check_pre_eviction(self.u.replace('native_batch_record("EVICT_DURING_BATCH", false)', ""))

    def test_missing_tree_witness(self):
        with self.assertRaises(AssertionError):
            check_pbvh(self.p.replace("!ss.multires_pbvh_ccg_lifetime.matches(ss.subdiv_ccg)", "false"))

    def test_borrowed_index(self):
        with self.assertRaises(AssertionError):
            check_index(self.c.replace("grid_to_face_map = subdiv_ccg->coarse_grid_to_face_storage.as_span()", "grid_to_face_map = coarse_mesh.corner_to_face_map()"))

    def test_late_retirement(self):
        with self.assertRaises(AssertionError):
            check_retire(self.m.replace("mesh->runtime->subdiv_ccg.reset();", ""), self.o)

    def test_lost_flush(self):
        with self.assertRaises(AssertionError):
            check_retire(self.m, self.o.replace("if (!object_update_from_subsurf_ccg(ob))", "if (false)"))

    def test_silent_refusal_discard(self):
        with self.assertRaises(AssertionError):
            check_retire(self.m, self.o.replace("REFUSED_MANDATORY_DISCARD", "UNREPORTED"))

if __name__ == "__main__":
    unittest.main()
