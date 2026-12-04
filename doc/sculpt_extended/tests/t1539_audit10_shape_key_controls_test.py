# SPDX-License-Identifier: GPL-2.0-or-later
"""Source contract for AUDIT10-C; native parity is a separate gate."""
import unittest
from pathlib import Path


SOURCE = "source/blender/blenkernel/intern/multires_sculpt_layers.cc"


def require_prepared_shape_key(source):
    start = source.index("bool shape_key_fast_update(")
    end = source.index("[SHAPEKEY_LOCAL]", start)
    body = source[start:end]
    if "ShapeKeySupport support;" not in body or "std::isfinite(control[axis])" not in body:
        raise AssertionError("current support and controls must be validated")
    if "setCoarsePositions(" in body or "shape_key_support_cache_find" in body:
        raise AssertionError("unverified live evaluator or support reuse")
    if "BKE_mesh_copy_for_eval(" in body or "cage->" in body:
        raise AssertionError("Shape Key preparation must not copy or mutate a Mesh")
    stages = [
        "bke::subdiv::topology_matches_mesh(",
        "BKE_subdiv_ccg_region_grid_footprint(",
        "BKE_key_evaluate_object_ex(",
        "base_deltas_apply(*mmd, cage_positions.as_mutable_span())",
        "std::isfinite(control[axis])",
        "BKE_subdiv_ccg_can_evaluate_faces_existing(",
        "auto *previous_evaluator = subdiv->evaluator;",
        "subdiv->evaluator = previous_evaluator;",
        "bke::subdiv::Subdiv candidate{};",
        "candidate.topology_refiner = subdiv->topology_refiner;",
        "candidate.evaluator = subdiv->shape_key_spare_evaluator;",
        "subdiv->shape_key_spare_evaluator = nullptr;",
        "&candidate, mesh, bke::subdiv::SUBDIV_EVALUATOR_TYPE_CPU, cage_positions.as_span()",
        "subdiv->evaluator = candidate.evaluator;",
        "BKE_subdiv_ccg_evaluate_faces_existing(",
        "if (!eval_ok)",
        "published = true;",
    ]
    cursor = 0
    for stage in stages:
        offset = body.find(stage, cursor)
        if offset < 0:
            raise AssertionError(f"missing or out-of-order stage: {stage}")
        cursor = offset + len(stage)


class ShapeKeyControlContractTests(unittest.TestCase):
    def setUp(self):
        self.source = Path(SOURCE).read_text(encoding="utf-8")

    def test_prepared_evaluator(self):
        require_prepared_shape_key(self.source)

    def test_rejects_live_control_upload(self):
        modified = self.source.replace("ShapeKeySupport support;", "ShapeKeySupport support; setCoarsePositions();")
        with self.assertRaises(AssertionError):
            require_prepared_shape_key(modified)

    def test_rejects_lost_position_override_or_mesh_copy(self):
        for modified in (
            self.source.replace("SUBDIV_EVALUATOR_TYPE_CPU, cage_positions.as_span()", "SUBDIV_EVALUATOR_TYPE_CPU"),
            self.source.replace("base_deltas_apply(*mmd, cage_positions.as_mutable_span())", "unchecked()"),
            self.source.replace("Array<float3> cage_positions(mesh->verts_num);", "Array<float3> cage_positions(mesh->verts_num); BKE_mesh_copy_for_eval(*mesh);"),
        ):
            with self.assertRaises(AssertionError):
                require_prepared_shape_key(modified)

    def test_requires_old_binding_restoration(self):
        modified = self.source.replace("subdiv->evaluator = previous_evaluator;", "")
        with self.assertRaises(AssertionError):
            require_prepared_shape_key(modified)


if __name__ == "__main__":
    unittest.main()
