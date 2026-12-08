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
                       "REFUSED_MULTI", "MULTI_MISMATCH"):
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

    def test_historical_only_cannot_qualify(self):
        self.assertEqual(qualify_bound_residuals([[lane("HISTORICAL")]])["result"], "FAIL")

    def test_empty(self):
        self.assertEqual(qualify_bound_residuals([])["result"], "FAIL")

    def test_one_failed_lane_refuses_whole_fixture(self):
        self.assertEqual(qualify_bound_residuals(
            [[lane(), lane("HISTORICAL", bound_states="0")]])["result"], "FAIL")


if __name__ == "__main__":
    unittest.main()
