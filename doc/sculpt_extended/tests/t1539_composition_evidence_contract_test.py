# SPDX-License-Identifier: GPL-2.0-or-later
"""Source contracts for evidence retirement, without claiming native admission."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "source/blender/blenkernel/intern"
INVALIDATE = "BKE_subdiv_ccg_invalidate_sculpt_publication"


def check_direct_delta(source):
    start = source.index("bool bke::multires_layers::weight_direct_delta(")
    end = source.index("bool bke::multires_layers::visible_direct_delta(", start)
    body = source[start:end]
    call = body.index(INVALIDATE + "(*ccg)")
    first_write = body.index("ccg->positions.as_mutable_span()")
    if call >= first_write or body.count(INVALIDATE + "(*ccg)") != 1:
        raise ValueError("Coordinate evidence must retire once before either direct write route")


def check_invalidation(source):
    start = source.index("void " + INVALIDATE)
    end = source.index("#ifdef WITH_OPENSUBDIV", start)
    body = source[start:end]
    for token in ("sculpt_region_index.reset()", "sculpt_journal_baseline.retire()",
                  "sculpt_sparse_prewrite.unknown_before_write()",
                  "sculpt_region_publication.reset()", "sculpt_region_covered_window = 0",
                  "sculpt_region_changed_samples = 0", "sculpt_region_verified_owner = 0",
                  "sculpt_region_verified_view = 0"):
        if token not in body:
            raise ValueError("Missing frame invalidation: " + token)
    for forbidden in ("sculpt_dirty_position_grids.clear()", "dirty.coords =", "dirty.masks ="):
        if forbidden in body:
            raise ValueError("Frame invalidation must preserve pending edits")


class CompositionEvidenceContracts(unittest.TestCase):
    def setUp(self):
        self.multi = (ROOT / "multires.cc").read_text(encoding="utf-8")
        self.ccg = (ROOT / "subdiv_ccg.cc").read_text(encoding="utf-8")

    def test_checked_out_sources(self):
        check_direct_delta(self.multi)
        check_invalidation(self.ccg)

    def test_missing_direct_invalidation(self):
        with self.assertRaises(ValueError):
            check_direct_delta(self.multi.replace(INVALIDATE + "(*ccg)", "skip()"))

    def test_missing_baseline_retirement(self):
        with self.assertRaises(ValueError):
            check_invalidation(self.ccg.replace("sculpt_journal_baseline.retire()", "skip()"))

    def test_dirty_footprint_must_survive(self):
        with self.assertRaises(ValueError):
            check_invalidation(self.ccg.replace(
                "sculpt_region_index.reset()", "sculpt_region_index.reset(); subdiv_ccg.dirty.coords = false"))


if __name__ == "__main__":
    unittest.main()
