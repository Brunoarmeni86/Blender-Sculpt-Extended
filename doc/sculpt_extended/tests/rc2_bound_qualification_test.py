"""Q07F: qualification regression tests (no Blender executable needed)."""
import unittest

from rc2_float_replay import qualify_bound_residuals


def lane(kind="CURRENT", **changes):
    historical = kind == "HISTORICAL"
    row = {
        "lane": kind,
        "result": "MATCH_PRIVATE",
        "tangent_low_result": "MATCH_PRIVATE",
        "tangent_controls_result": "HISTORICAL_ONLY" if historical else "MATCH_PRIVATE",
        "bound_result": "MATCH_PRIVATE",
        "bound_states": "1" if historical else "9",
        "joint_exchange": "1",
        "joint_abort": "1",
        "joint_low": "3",
        "joint_axis": "2",
        "joint_high_axis": "6",
        "payload": "4",
        "tangent": "2",
        "tangent_low_writers": "3",
        "axis_rejected": "3",
        "carry_private": "2",
        "geometry_abort": "1",
        "geometry_exchange": "1",
        "geometry_restore": "1",
        "geometry_changed": "12",
        "geometry_mismatch": "0",
        "undo_clone_states": "1",
        "undo_clone_pages": "8",
        "undo_clone_mismatch": "0",
        "replay_pages": "8",
        "typed_pages": "8",
        "typed_abort": "1",
        "typed_exchange": "1",
        "typed_restore": "1",
        "typed_rejected": "2",
        "typed_mismatch": "0",
        "owned_pages": "8",
        "owned_states": "3",
        "owned_mismatch": "0",
        "handoff_pages": "8",
        "handoff_samples": "100",
        "handoff_mismatch": "0",
        "multi_oracle_samples": "0" if historical else "100",
        "multi_oracle_overlap": "0" if historical else "3",
        "multi_oracle_mismatch": "0",
    }
    row.update(changes)
    return row


class QualificationTest(unittest.TestCase):
    def test_complete(self):
        result = qualify_bound_residuals([[lane(), lane("HISTORICAL")], [lane()]])
        self.assertEqual(result, {"result": "MATCH_PRIVATE", "current": 2,
                                  "historical": 1, "reasons": []})

    def test_research_failures_are_not_qualification(self):
        for status in ("NOT_RUN", "REFUSED_BINDING", "MISMATCH",
                       "REFUSED_MULTI", "MULTI_MISMATCH", "REFUSED_GEOMETRY",
                       "REFUSED_UNDO_CLONE", "REFUSED_TYPED_EXCHANGE"):
            with self.subTest(status=status):
                self.assertEqual(qualify_bound_residuals(
                    [[lane(bound_result=status)]])["result"], "FAIL")

    def test_incomplete_joint_or_control(self):
        for change in ({"joint_exchange": "0"}, {"joint_abort": "0"},
                       {"joint_low": "0"}, {"bound_states": "8"},
                       {"tangent_controls_result": "REBUILD_FAILED"},
                       {"tangent_low_result": "NOT_NEEDED"},
                       {"result": "REFUSED_TRANSACTION"}):
            with self.subTest(change=change):
                self.assertEqual(qualify_bound_residuals(
                    [[lane(**change)]])["result"], "FAIL")

    def test_geometry_oracle_and_clone_evidence(self):
        for change in ({"geometry_abort": "0"}, {"geometry_restore": "0"},
                       {"geometry_mismatch": "1"}, {"geometry_changed": "0"},
                       {"undo_clone_states": "0"}, {"undo_clone_pages": "0"},
                       {"undo_clone_mismatch": "1"}, {"multi_oracle_samples": "0"},
                       {"multi_oracle_overlap": "0"}, {"multi_oracle_overlap": "101"},
                       {"multi_oracle_mismatch": "1"}, {"axis_rejected": "2"},
                       {"carry_private": "1"}, {"joint_axis": "1"},
                       {"joint_high_axis": "5"}, {"joint_low": "2"}):
            with self.subTest(change=change):
                self.assertEqual(qualify_bound_residuals(
                    [[lane(**change)]])["result"], "FAIL")

    def test_typed_exchange_evidence(self):
        for change in ({"typed_pages": "0"}, {"typed_pages": "7"},
                       {"replay_pages": "9"}, {"typed_abort": "0"},
                       {"typed_exchange": "0"}, {"typed_restore": "0"},
                       {"typed_rejected": "1"}, {"typed_mismatch": "1"}):
            with self.subTest(change=change):
                self.assertEqual(qualify_bound_residuals(
                    [[lane(**change)]])["result"], "FAIL")

    def test_owned_exchange_evidence(self):
        for change in ({"owned_pages": "0"}, {"owned_pages": "7"},
                       {"owned_states": "2"}, {"owned_states": "4"},
                       {"owned_mismatch": "1"}):
            with self.subTest(change=change):
                self.assertEqual(qualify_bound_residuals(
                    [[lane(**change)]])["result"], "FAIL")

    def test_handoff_evidence(self):
        for change in ({"handoff_pages": "0"}, {"handoff_pages": "7"},
                       {"handoff_samples": "0"}, {"handoff_samples": "131073"},
                       {"handoff_mismatch": "1"}):
            with self.subTest(change=change):
                self.assertEqual(qualify_bound_residuals(
                    [[lane(**change)]])["result"], "FAIL")

    def test_missing_owned_counter(self):
        row = lane()
        del row["owned_states"]
        self.assertEqual(qualify_bound_residuals([[row]])["result"], "FAIL")

    def test_missing_typed_counter(self):
        row = lane()
        del row["typed_pages"]
        self.assertEqual(qualify_bound_residuals([[row]])["result"], "FAIL")

    def test_missing_counter(self):
        row = lane()
        del row["undo_clone_pages"]
        self.assertEqual(qualify_bound_residuals([[row]])["result"], "FAIL")

    def test_historical_oracle_must_not_be_invented(self):
        self.assertEqual(qualify_bound_residuals(
            [[lane(), lane("HISTORICAL", multi_oracle_samples="100")]])["result"], "FAIL")

    def test_historical_only_cannot_qualify(self):
        self.assertEqual(qualify_bound_residuals([[lane("HISTORICAL")]])["result"], "FAIL")

    def test_empty(self):
        self.assertEqual(qualify_bound_residuals([])["result"], "FAIL")

    def test_one_failed_lane_refuses_whole_fixture(self):
        self.assertEqual(qualify_bound_residuals(
            [[lane(), lane("HISTORICAL", bound_states="0")]])["result"], "FAIL")


if __name__ == "__main__":
    unittest.main()
