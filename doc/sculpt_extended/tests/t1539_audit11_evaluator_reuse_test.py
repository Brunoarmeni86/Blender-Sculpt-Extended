# SPDX-License-Identifier: GPL-2.0-or-later
"""Source contracts for per-topology prepared CPU evaluator reuse."""
import unittest
from pathlib import Path
from t1539_ccg_ownership_contract_test import require_order

ROOT = Path("source/blender/blenkernel")


def check(header, subdiv, layers):
    assert "OpenSubdiv_Evaluator *shape_key_spare_evaluator = nullptr;" in header
    release = subdiv.split("void free(Subdiv *subdiv)", 1)[1].split("/* Topology helpers. */", 1)[0]
    require_order(release, "delete subdiv->shape_key_spare_evaluator;",
                  "subdiv->shape_key_spare_evaluator = nullptr;",
                  "BKE_subsurf_modifier_free_gpu_cache_cb(subdiv);",
                  "return;", "delete subdiv->evaluator;",
                  "release_topology(*subdiv);", "displacement_detach(subdiv);",
                  "MEM_delete(subdiv);")
    # S02 descriptors may alias a refiner owned by a shared topology holder.
    # Only the unshared branch may delete the raw pointer.
    topology = subdiv.split("void release_topology(Subdiv &subdiv)", 1)[1].split(
        "void free(Subdiv *subdiv)", 1)[0]
    require_order(topology, "if (subdiv.shared_cpu_topology_s02)",
                  "subdiv.shared_cpu_topology_s02->refiner.get() == subdiv.topology_refiner",
                  "subdiv.shared_cpu_topology_s02.reset();",
                  "else {", "delete subdiv.topology_refiner;",
                  "subdiv.topology_refiner = nullptr;")
    assert topology.count("delete subdiv.topology_refiner;") == 1
    assert "delete subdiv->topology_refiner;" not in release
    body = layers.split("bool shape_key_fast_update(", 1)[1]
    require_order(body, "bke::subdiv::topology_matches_mesh(",
                  "previous_evaluator = subdiv->evaluator;",
                  "subdiv->shape_key_spare_evaluator == previous_evaluator",
                  "subdiv->shape_key_spare_evaluator->type != OPENSUBDIV_EVALUATOR_CPU",
                  "if (published)", "if (reuse_prepared)",
                  "subdiv->shape_key_spare_evaluator = previous_evaluator;",
                  "delete previous_evaluator;", "delete subdiv->evaluator;",
                  "subdiv->evaluator = previous_evaluator;",
                  "candidate.topology_refiner = subdiv->topology_refiner;",
                  "candidate.evaluator = subdiv->shape_key_spare_evaluator;",
                  "subdiv->shape_key_spare_evaluator = nullptr;",
                  "const auto release_candidate_evaluator = [&]() { delete candidate.evaluator; };",
                  "BLI_SCOPED_DEFER(release_candidate_evaluator);",
                  "eval_begin_from_mesh(",
                  "subdiv->evaluator = candidate.evaluator;",
                  "candidate.evaluator = nullptr;",
                  "BKE_subdiv_ccg_evaluate_faces_existing(", "published = true;")
    assert "setCoarsePositions(" not in body.split("[SHAPEKEY_LOCAL]", 1)[0]


class Contract(unittest.TestCase):
    def setUp(self):
        self.hh = (ROOT / "BKE_subdiv.hh").read_text()
        self.sub = (ROOT / "intern/subdiv.cc").read_text()
        self.layers = (ROOT / "intern/multires_sculpt_layers.cc").read_text()

    def test_owner_reuse(self):
        check(self.hh, self.sub, self.layers)

    def test_reject_broken_ownership(self):
        cases = [
            (self.hh, self.sub.replace("delete subdiv->shape_key_spare_evaluator;", ""), self.layers),
            (self.hh, self.sub.replace("release_topology(*subdiv);", ""), self.layers),
            (self.hh, self.sub.replace("subdiv.shared_cpu_topology_s02.reset();", ""), self.layers),
            (self.hh, self.sub.replace("delete subdiv.topology_refiner;", ""), self.layers),
            (self.hh, self.sub.replace("release_topology(*subdiv);", "delete subdiv->topology_refiner; release_topology(*subdiv);"), self.layers),
            (self.hh, self.sub, self.layers.replace("candidate.evaluator = subdiv->shape_key_spare_evaluator;", "candidate.evaluator = previous_evaluator;")),
            (self.hh, self.sub, self.layers.replace("subdiv->shape_key_spare_evaluator = previous_evaluator;", "")),
            (self.hh, self.sub, self.layers.replace("subdiv->shape_key_spare_evaluator == previous_evaluator", "false")),
            (self.hh, self.sub, self.layers.replace("candidate.evaluator = nullptr;", "")),
            (self.hh, self.sub, self.layers.replace("BLI_SCOPED_DEFER(release_candidate_evaluator);", "")),
            (self.hh, self.sub, self.layers.replace("delete candidate.evaluator;", "")),
        ]
        for case in cases:
            with self.assertRaises((AssertionError, IndexError)):
                check(*case)


if __name__ == "__main__":
    unittest.main()
