"""T15.3I: offline model of a bounded whole-grid staging plan.

The inputs represent independently established evidence, not production
journal flags or trusted proof from an arbitrary caller. A candidate is
never publication authority. No Blender API or storage mutation.
"""
from dataclasses import dataclass
import unittest


@dataclass(frozen=True)
class Scope:
    owner: int
    view: int
    publication: int
    level: int
    grids: int
    area: int

    def valid(self):
        return all(type(v) is int and v > 0 for v in (
            self.owner, self.view, self.publication, self.level, self.grids, self.area))


@dataclass(frozen=True)
class Plan:
    status: str
    reason: str
    grids: tuple = ()
    payload_bytes: int = 0
    sample_evidence_complete: bool = False
    authority: bool = False


def plan(scope, observed_scope, *, direct, actual, pbvh, missing_samples, sample_checked,
         producers_complete, domains_clean, topology_valid,
         groups, staged_boundary_changes, budget=64 * 1024 * 1024):
    """Expand only seam groups whose boundary payloads change in staging.

    Every member is a grid ID, not a sample ID. Native implementation
    must use exact seam-slot groups, validate actual staged values and
    compare reconstructed surfaces; this model does not generate groups.
    """
    def reject(reason):
        return Plan("FALLBACK", reason)

    if not scope.valid() or scope != observed_scope:
        return reject("stale_scope")
    if not producers_complete or not domains_clean or not topology_valid:
        return reject("unproved_preconditions")
    if (type(sample_checked) is not bool or type(missing_samples) is not int or
            missing_samples < 0 or (not sample_checked and missing_samples)):
        return reject("invalid_sample_evidence")
    if type(budget) is not int or budget <= 0:
        return reject("invalid_budget")
    def valid_grid(g):
        return type(g) is int and 0 <= g < scope.grids

    direct, actual, pbvh = map(set, (direct, actual, pbvh))
    if not all(valid_grid(g) for g in direct | actual | pbvh):
        return reject("invalid_grid")
    if not actual <= direct or not direct <= pbvh:
        return reject("missing_grid_coverage")
    if not actual:
        if missing_samples:
            return reject("contradictory_sample_evidence")
        return Plan("NO_EFFECT", "independent_no_change")
    # Account for staged tangent triples only. A real allocator must also
    # budget backups, descriptor ownership, evaluation and diagnostics.
    bytes_per_grid = scope.area * 3 * 4
    selected = set(direct)
    pending = list(sorted(selected))
    if len(selected) > budget // bytes_per_grid:
        return reject("payload_budget")
    seen = set()
    while pending:
        grid = pending.pop()
        if grid not in staged_boundary_changes:
            return reject("missing_stage_evidence")
        for group in staged_boundary_changes[grid]:
            if group not in groups:
                return reject("unknown_seam_group")
            members = tuple(groups[group])
            if (not members or len(set(members)) != len(members) or
                    grid not in members or not all(valid_grid(g) for g in members)):
                return reject("invalid_seam_group")
            if group in seen:
                continue
            seen.add(group)
            for member in members:
                if member not in selected:
                    selected.add(member)
                    if len(selected) > budget // bytes_per_grid:
                        return reject("payload_budget")
                    pending.append(member)
    return Plan("CANDIDATE", "modeled_closure", tuple(sorted(selected)),
                len(selected) * bytes_per_grid,
                sample_evidence_complete=(sample_checked and missing_samples == 0))


class Reference(unittest.TestCase):
    def setUp(self):
        self.scope = Scope(1, 2, 3, 7, 8, 4225)
        self.args = dict(direct={0}, actual={0}, pbvh={0, 1},
                         missing_samples=0, sample_checked=True, producers_complete=True,
                         domains_clean=True, topology_valid=True,
                         groups={"a": (0, 1), "b": (1, 2)},
                         staged_boundary_changes={0: ("a",), 1: ("b",), 2: ()})

    def run_plan(self, **kw):
        args = dict(self.args, **kw)
        return plan(self.scope, self.scope, **args)

    def test_closure(self):
        p = self.run_plan()
        self.assertEqual(p.grids, (0, 1, 2))
        self.assertEqual(p.payload_bytes, 3 * 4225 * 12)
        self.assertFalse(p.authority)

    def test_no_unrelated_expansion(self):
        self.assertEqual(self.run_plan(staged_boundary_changes={0: ()}).grids, (0,))

    def test_missing_grid(self):
        self.assertEqual(self.run_plan(actual={0, 2}).reason, "missing_grid_coverage")

    def test_outside_pbvh(self):
        self.assertEqual(self.run_plan(pbvh=set()).reason, "missing_grid_coverage")

    def test_sample_only_mismatch(self):
        p = self.run_plan(missing_samples=67)
        self.assertEqual(p.status, "CANDIDATE")
        self.assertFalse(p.sample_evidence_complete)
        self.assertFalse(p.authority)

    def test_missing_sample_oracle(self):
        p = self.run_plan(sample_checked=False)
        self.assertEqual(p.status, "CANDIDATE")
        self.assertFalse(p.sample_evidence_complete)
        self.assertFalse(p.authority)

    def test_untracked_writer(self):
        self.assertEqual(self.run_plan(producers_complete=False).status, "FALLBACK")

    def test_stale(self):
        self.assertEqual(plan(self.scope, Scope(1, 9, 3, 7, 8, 4225),
                              **self.args).reason, "stale_scope")

    def test_budget(self):
        self.assertEqual(self.run_plan(budget=2 * 4225 * 12).reason, "payload_budget")

    def test_unknown_group(self):
        self.assertEqual(self.run_plan(groups={}).reason, "unknown_seam_group")

    def test_missing_stage(self):
        self.assertEqual(self.run_plan(staged_boundary_changes={0: ("a",)}).reason,
                         "missing_stage_evidence")

    def test_bad_group(self):
        self.assertEqual(self.run_plan(groups={"a": (0, 8)}).reason, "invalid_seam_group")

    def test_no_effect(self):
        self.assertEqual(self.run_plan(actual=set(), direct=set()).status, "NO_EFFECT")

    def test_dirty_attributes(self):
        self.assertEqual(self.run_plan(domains_clean=False).status, "FALLBACK")

    def test_no_effect_with_missing_samples_is_contradictory(self):
        self.assertEqual(self.run_plan(actual=set(), missing_samples=1).status, "FALLBACK")


if __name__ == "__main__":
    unittest.main()
