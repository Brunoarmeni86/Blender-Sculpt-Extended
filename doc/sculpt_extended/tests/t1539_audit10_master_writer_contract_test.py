#!/usr/bin/env python3
"""Source contracts for AUDIT10-D. These do not assert native behavior."""

from pathlib import Path
import unittest

from t1539_ccg_ownership_contract_test import require_order

SOURCE = Path(__file__).resolve().parents[3] / "source/blender/editors/sculpt_paint/mesh/sculpt_ops.cc"
GESTURE_SOURCE = SOURCE.with_name("sculpt_face_set.cc")
FACE_SET_HOOK = "mesh.runtime->multires_master_writes.before_face_set_write();"
COLOR_HOOK = "mesh.runtime->multires_master_writes.before_color_write();"


def check_faceset(src):
    body = src.split("static wmOperatorStatus multires_face_sets_from_base_exec(", 1)[1].split(
        "static void SCULPT_OT_multires_face_sets_from_base", 1)[0]
    assert body.count(FACE_SET_HOOK) == 1
    assert body.index(FACE_SET_HOOK) < body.index("faceset_ensure_from_mesh(")
    require_order(body, "ss.expand_cache || multires_publication_recovery_required(object)",
                  "if (!tree || tree->type() != bke::pbvh::Type::Grids)",
                  "return OPERATOR_CANCELLED;", FACE_SET_HOOK,
                  "faceset_ensure_from_mesh(", "MEM_SAFE_DELETE(grid.ids);")


def check_polypaint(src):
    body = src.split("static wmOperatorStatus sculpt_multires_polypaint_attribute_exec(", 1)[1].split(
        "static void SCULPT_OT_multires_polypaint_attribute", 1)[0]
    assert body.count(COLOR_HOOK) == 1
    require_order(body, "multires_publication_recovery_required(*object)",
                  "session->expand_cache", 'ED_undo_push(C, "Before Polypaint Attribute Operation");',
                  "stack->step_active->type != BKE_UNDOSYS_TYPE_MEMFILE",
                  "return OPERATOR_CANCELLED;", COLOR_HOOK,
                  "polypaint_attribute_activate(", "mesh.attributes_for_write()")


def check_gesture_initialization(src):
    prepare = src.split("static bool hr_gesture_prepare(", 1)[1].split(
        "static void gesture_apply_hr(", 1)[0]
    assert prepare.count(FACE_SET_HOOK) == 1
    require_order(prepare, "ss.expand_cache ||", "multires_publication_recovery_required(object)",
                  "return false;", "if (!mmd.sculpt_face_set_grids ||",
                  FACE_SET_HOOK, "faceset_ensure_from_mesh(")
    init = src.split("static bool init_operation(gesture::GestureData", 1)[1].split(
        "static wmOperatorStatus gesture_box_invoke(", 1)[0]
    assert init.count(FACE_SET_HOOK) == 1
    require_order(init, "ss->expand_cache || !pbvh", "multires_publication_recovery_required(object)",
                  "if (!high_resolution && !l0)", "return false;",
                  'if (!mesh.attributes().contains(".sculpt_face_set")',
                  FACE_SET_HOOK, "ensure_face_sets_mesh(", "faceset_ensure_from_mesh(")


class WriterContract(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.src = SOURCE.read_text(encoding="utf-8")
        cls.gesture = GESTURE_SOURCE.read_text(encoding="utf-8")

    def test_explicit_faceset_replacement(self):
        check_faceset(self.src)

    def test_reject_faceset_ensure_before_pbvh_guard(self):
        early = self.src.replace("  bke::pbvh::Tree *tree = bke::object::pbvh_get(object);",
                                 "  faceset_ensure_from_mesh();\n"
                                 "  bke::pbvh::Tree *tree = bke::object::pbvh_get(object);", 1)
        # Compare the first acquisition site, not simply a later matching site.
        body = early.split("static wmOperatorStatus multires_face_sets_from_base_exec(", 1)[1].split(
            "static void SCULPT_OT_multires_face_sets_from_base", 1)[0]
        self.assertLess(body.index("faceset_ensure_from_mesh("), body.index(FACE_SET_HOOK))
        with self.assertRaises(AssertionError):
            check_faceset(early)

    def test_named_polypaint_structural_edits(self):
        check_polypaint(self.src)

    def test_reject_polypaint_without_prewrite_event(self):
        with self.assertRaises(AssertionError):
            check_polypaint(self.src.replace(COLOR_HOOK, ""))

    def test_gesture_initialization_attempt_is_conditional(self):
        check_gesture_initialization(self.gesture)

    def test_reject_unobserved_gesture_initialization(self):
        with self.assertRaises(AssertionError):
            check_gesture_initialization(self.gesture.replace(FACE_SET_HOOK, ""))


if __name__ == "__main__":
    unittest.main()
