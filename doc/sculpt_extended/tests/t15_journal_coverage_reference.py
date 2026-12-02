"""Read-only, synthetic reference for exact-grid and sample journal coverage.

Inputs are independent per-grid position byte snapshots. The reference does
not infer changes from PBVH flags, hash equality, or journal membership.
It does not drive Blender or authorize regional publication.
"""
from dataclasses import dataclass
import struct
import math
import unittest


@dataclass(frozen=True)
class Scope:
    owner: int
    view: int
    epoch: int  # publication interval, not a single dab
    level: int
    grids: int
    area: int

    def valid(self):
        return all(type(x) is int and x > 0 for x in
                   (self.owner, self.view, self.epoch, self.level,
                    self.grids, self.area))


def coverage(before_scope, after_scope, before, after, journal, pbvh,
             sample_journal=None, *, budget=384 * 1024 * 1024):
    """Compare raw float32 triples with stable indexing and little endian bytes.

    Input snapshots must be independently captured at quiescent boundaries;
    this function cannot establish their provenance or topology identity.
    Budget bounds combined input payload, not Python process overhead.
    """
    def result(status, reason, **extra):
        return dict(status=status, reason=reason, publication_authorized=False,
                    **extra)

    if not isinstance(before_scope, Scope) or not before_scope.valid() or before_scope != after_scope:
        return result("INCONCLUSIVE", "scope_changed_or_invalid")
    if type(budget) is not int or budget <= 0:
        return result("INCONCLUSIVE", "invalid_budget")
    n, area = before_scope.grids, before_scope.area
    size = area * 12
    if n * size * 2 > budget:
        return result("INCONCLUSIVE", "payload_budget")
    for snap in (before, after):
        if type(snap) is not tuple or len(snap) != n or any(
                type(g) is not bytes or len(g) != size for g in snap):
            return result("INCONCLUSIVE", "invalid_snapshot_layout")
    for indices in (journal, pbvh):
        if type(indices) is not frozenset or any(
                type(g) is not int or g < 0 or g >= n for g in indices):
            return result("INCONCLUSIVE", "invalid_grid_indices")
    if sample_journal is not None and (type(sample_journal) is not frozenset or
            any(type(i) is not int or i < 0 or i >= n * area
                for i in sample_journal)):
        return result("INCONCLUSIVE", "invalid_sample_indices")
    changed = set()
    changed_samples = 0
    missing_samples = 0
    for g, (a, b) in enumerate(zip(before, after)):
        # Nonfinite data invalidates numeric equivalence even when identical.
        for i, (p, q) in enumerate(zip(struct.iter_unpack("<fff", a),
                                        struct.iter_unpack("<fff", b))):
            if not all(math.isfinite(x) for x in p + q):
                return result("INCONCLUSIVE", "nonfinite")
            offset = i * 12
            if a[offset:offset+12] != b[offset:offset+12]:
                changed.add(g)
                changed_samples += 1
                if sample_journal is not None and g * area + i not in sample_journal:
                    missing_samples += 1
    missing_grids = sorted(changed - journal)
    missing_pbvh = sorted(changed - pbvh)
    outside_pbvh = sorted(journal - pbvh)
    mismatch = bool(missing_grids or missing_pbvh or outside_pbvh or missing_samples)
    return result("MISMATCH" if mismatch else "COVERED",
                  "independent_snapshot_comparison",
                  changed_grids=sorted(changed), missing_grids=missing_grids,
                  missing_pbvh=missing_pbvh, journal_outside_pbvh=outside_pbvh,
                  conservative_extra_grids=sorted(journal - changed),
                  changed_samples=changed_samples,
                  missing_samples=missing_samples if sample_journal is not None else None,
                  sample_status=("NOT_VERIFIED" if sample_journal is None else
                                 "MISMATCH" if missing_samples else "COVERED"))


class Tests(unittest.TestCase):
    def setUp(self):
        self.scope = Scope(1, 2, 3, 7, 3, 2)
        self.zero = struct.pack("<fff", 0, 0, 0)
        self.one = struct.pack("<fff", 1, 0, 0)
        self.before = (self.zero * 2,) * 3

    def run_coverage(self, after, journal, pbvh, samples=None, **kw):
        return coverage(self.scope, kw.pop("after_scope", self.scope),
                        self.before, after, frozenset(journal), frozenset(pbvh),
                        None if samples is None else frozenset(samples), **kw)

    def test_exact(self):
        a = (self.one + self.zero, *self.before[1:])
        r = self.run_coverage(a, [0], [0, 1], [0])
        self.assertEqual(r["status"], "COVERED")
        self.assertFalse(r["publication_authorized"])

    def test_subset_is_not_coverage(self):
        a = (self.one + self.zero, self.one + self.zero, self.before[2])
        r = self.run_coverage(a, [0], [0, 1])
        self.assertEqual(r["missing_grids"], [1])
        self.assertEqual(r["status"], "MISMATCH")

    def test_seam_duplicate_omitted(self):
        a = (self.zero + self.one, self.before[1], self.one + self.zero)
        r = self.run_coverage(a, [0], [0, 2], [1])
        self.assertEqual(r["missing_grids"], [2])
        self.assertEqual(r["missing_samples"], 1)

    def test_missing_pbvh(self):
        a = (self.one + self.zero, *self.before[1:])
        self.assertEqual(self.run_coverage(a, [0], [])["missing_pbvh"], [0])

    def test_sample_only_gap(self):
        a = (self.one * 2, *self.before[1:])
        r = self.run_coverage(a, [0], [0], [0])
        self.assertEqual(r["missing_samples"], 1)

    def test_conservative_extra(self):
        r = self.run_coverage(self.before, [0], [0])
        self.assertEqual(r["status"], "COVERED")
        self.assertEqual(r["conservative_extra_grids"], [0])
        self.assertEqual(r["sample_status"], "NOT_VERIFIED")

    def test_stale_view(self):
        self.assertEqual(self.run_coverage(self.before, [], [],
            after_scope=Scope(1, 99, 3, 7, 3, 2))["status"], "INCONCLUSIVE")

    def test_stale_epoch(self):
        self.assertEqual(self.run_coverage(self.before, [], [],
            after_scope=Scope(1, 2, 4, 7, 3, 2))["status"], "INCONCLUSIVE")

    def test_budget(self):
        self.assertEqual(self.run_coverage(self.before, [], [], budget=1)["reason"],
                         "payload_budget")

    def test_invalid_layout(self):
        self.assertEqual(self.run_coverage((b"",) * 3, [], [])["status"],
                         "INCONCLUSIVE")

    def test_nonfinite(self):
        a = (struct.pack("<fff", float("nan"), 0, 0) + self.zero, *self.before[1:])
        self.assertEqual(self.run_coverage(a, [0], [0])["reason"], "nonfinite")

    def test_signed_zero_bits(self):
        a = (struct.pack("<fff", -0.0, 0, 0) + self.zero, *self.before[1:])
        self.assertEqual(self.run_coverage(a, [], [0])["missing_grids"], [0])

    def test_invalid_grid(self):
        self.assertEqual(self.run_coverage(self.before, [3], [0])["status"],
                         "INCONCLUSIVE")

    def test_invalid_sample(self):
        self.assertEqual(self.run_coverage(self.before, [0], [0], [6])["status"],
                         "INCONCLUSIVE")


if __name__ == "__main__":
    unittest.main()
