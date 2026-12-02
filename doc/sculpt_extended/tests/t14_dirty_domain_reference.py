"""T14 read-only reference contract, not a Blender runtime implementation.

Only CCG publication flags (coords/masks/hidden) are modeled here.
Color/category writes, PBVH revisions and evaluated invalidations are not
inferred from those flags. A caller must supply independently observed data.
"""
from dataclasses import dataclass
from enum import Enum
from typing import Optional, FrozenSet, Tuple
import unittest


class Domain(Enum):
    COORDS = "coords"
    MASK = "masks"
    HIDDEN = "hidden"


class Route(Enum):
    POSITION_TAG = "position_tag"
    MASK_TAG = "mask_tag"
    HIDDEN_TAG = "hidden_tag"
    COLOR_TAG = "color_tag"
    ID_ONLY_FACESET = "id_only_faceset"
    MASK_FLUSH = "mask_flush"
    VISIBILITY_FLUSH = "visibility_flush"
    GENERAL_FLUSH = "general_flush"


class Result(Enum):
    APPLIED = "applied"
    DEFERRED = "deferred"
    REJECTED = "rejected"
    PARTIAL = "partial"


@dataclass(frozen=True)
class Scope:
    # Tokens are scoped to one process and an observed owner/view lifetime.
    owner: int
    view: int
    level: int
    master_level: int
    grids: int
    grid_area: int

    def valid(self):
        return (self.owner > 0 and self.view > 0 and
                0 <= self.level <= self.master_level and
                self.grids > 0 and self.grid_area > 0)


@dataclass(frozen=True)
class Observation:
    scope: Scope
    dirty: FrozenSet[Domain]


@dataclass(frozen=True)
class Verdict:
    # INCONCLUSIVE is not agreement and cannot authorize publication.
    state: str
    reasons: Tuple[str, ...]


def verify(before: Observation, after: Observation, route: Route, result: Result,
           published: FrozenSet[Domain] = frozenset(),
           eligible: Optional[bool] = None) -> Verdict:
    """Compare native observations against a limited transition contract.

    published must come from actual writer evidence, not from cleared tags.
    eligible means the route-specific native layout/brush checks were observed.
    This model never writes data, clears tags, or makes cache-reuse decisions.
    """
    if not before.scope.valid() or before.scope != after.scope:
        return Verdict("INCONCLUSIVE", ("invalid or changed owner/view/layout",))
    if eligible is None:
        return Verdict("INCONCLUSIVE", ("native eligibility not observed",))
    if not all(isinstance(d, Domain) for d in
               before.dirty | after.dirty | published):
        return Verdict("MISMATCH", ("unknown CCG domain",))
    dirty = before.dirty
    errors = []
    tag_routes = {
        Route.POSITION_TAG: Domain.COORDS,
        Route.MASK_TAG: Domain.MASK,
        Route.HIDDEN_TAG: Domain.HIDDEN,
        Route.COLOR_TAG: None,
        Route.ID_ONLY_FACESET: None,
    }
    if route in tag_routes:
        if result is not Result.APPLIED or not eligible:
            return Verdict("INCONCLUSIVE", ("tag route not proven",))
        if published:
            errors.append("tag-only boundary must not claim publication")
        tag = tag_routes[route]
        expected = dirty if tag is None else dirty | {tag}
    else:
        if not published <= dirty:
            errors.append("publication of non-pending CCG domain")
        if not eligible and (published or result in (Result.APPLIED, Result.PARTIAL)):
            errors.append("publication despite failed eligibility")
        if result in (Result.REJECTED, Result.DEFERRED) and published:
            errors.append("rejected/deferred route claims publication; use PARTIAL")
        if result is Result.PARTIAL and not published:
            errors.append("partial outcome lacks committed domain")
        if route is Route.MASK_FLUSH:
            permitted = dirty & {Domain.MASK}
            if (before.scope.level != before.scope.master_level and
                    dirty & {Domain.COORDS, Domain.HIDDEN}):
                permitted = frozenset()
        elif route is Route.VISIBILITY_FLUSH:
            # Current native extract route refuses pending coordinates.
            permitted = (dirty & {Domain.MASK, Domain.HIDDEN}
                         if Domain.HIDDEN in dirty and Domain.COORDS not in dirty
                         else frozenset())
            if (Domain.HIDDEN in published and Domain.MASK in dirty and
                    Domain.MASK not in published):
                errors.append("visibility imported before pending mask publication")
        elif route is Route.GENERAL_FLUSH:
            # General flush can complete only the actually pending domains.
            permitted = dirty
        else:
            return Verdict("INCONCLUSIVE", ("unsupported route",))
        if not published <= permitted:
            errors.append("route published an unsupported domain")
        if result is Result.APPLIED:
            if route is Route.MASK_FLUSH and Domain.MASK in dirty and not permitted:
                errors.append("coarse mixed mask publication cannot succeed")
            if (route is Route.VISIBILITY_FLUSH and Domain.HIDDEN in dirty and
                    Domain.COORDS in dirty):
                errors.append("visibility flush cannot succeed with pending coordinates")
            if published != permitted:
                errors.append("successful flush lacks required publication evidence")
        if result is Result.PARTIAL and published == permitted:
            errors.append("partial outcome has no remaining route domain")
        expected = dirty - published
    if after.dirty != expected:
        errors.append("dirty transition differs from observed publication/tag")
    return Verdict("MISMATCH" if errors else "MATCH", tuple(errors))


def footprint(dirty: bool, pbvh_count: int, total: int,
              exact: Optional[FrozenSet[int]] = None,
              candidates: Optional[FrozenSet[int]] = None):
    """Conservative geometry footprint contract; no native grid expansion."""
    if total <= 0 or not 0 <= pbvh_count <= total:
        raise ValueError("invalid footprint layout")
    if not dirty:
        return "NONE"
    if pbvh_count == 0:
        return "FULL"
    if exact and candidates is not None and len(candidates) == pbvh_count:
        if exact <= candidates and all(0 <= i < total for i in candidates):
            return "EXACT"
    return "PBVH_FALLBACK"


class ContractTests(unittest.TestCase):
    def setUp(self):
        self.scope = Scope(1, 1, 7, 7, 6144, 4225)
        self.c, self.m, self.h = Domain.COORDS, Domain.MASK, Domain.HIDDEN

    def check(self, before, after, route, result=Result.APPLIED, pub=(),
              eligible=True, expected="MATCH", scope=None, after_scope=None):
        scope = scope or self.scope
        v = verify(Observation(scope, frozenset(before)),
                   Observation(after_scope or scope, frozenset(after)),
                   route, result, frozenset(pub), eligible)
        self.assertEqual(v.state, expected, v.reasons)

    def test_draw(self):
        self.check([], [self.c], Route.POSITION_TAG)

    def test_color_does_not_clear_draw(self):
        self.check([self.c], [self.c], Route.COLOR_TAG)

    def test_id_only_preserves_pending_draw(self):
        self.check([self.c], [self.c], Route.ID_ONLY_FACESET)

    def test_id_only_false_dirty(self):
        self.check([], [self.c], Route.ID_ONLY_FACESET, expected="MISMATCH")

    def test_mask_exact_mixed(self):
        self.check([self.c,self.m,self.h], [self.c,self.h], Route.MASK_FLUSH,
                   pub=[self.m])

    def test_mask_dropped_geometry(self):
        self.check([self.c,self.m], [], Route.MASK_FLUSH, pub=[self.m],
                   expected="MISMATCH")

    def test_coarse_mixed_mask_rejected(self):
        self.check([self.c,self.m], [self.c,self.m], Route.MASK_FLUSH,
                   Result.REJECTED, scope=Scope(1,1,3,7,6144,81))

    def test_coarse_mixed_mask_illegal_success(self):
        self.check([self.c,self.m], [self.c], Route.MASK_FLUSH, pub=[self.m],
                   scope=Scope(1,1,3,7,6144,81), expected="MISMATCH")

    def test_visibility_deferred(self):
        self.check([self.c,self.h], [self.c,self.h], Route.VISIBILITY_FLUSH,
                   Result.DEFERRED)

    def test_visibility_noop_with_pending_geometry(self):
        self.check([self.c], [self.c], Route.VISIBILITY_FLUSH)

    def test_visibility_false_success(self):
        self.check([self.c,self.h], [self.c], Route.VISIBILITY_FLUSH,
                   pub=[self.h], expected="MISMATCH")

    def test_visibility_mask_partial(self):
        self.check([self.m,self.h], [self.h], Route.VISIBILITY_FLUSH,
                   Result.PARTIAL, [self.m])

    def test_visibility_wrong_order(self):
        self.check([self.m,self.h], [self.m], Route.VISIBILITY_FLUSH,
                   Result.PARTIAL, [self.h], expected="MISMATCH")

    def test_visibility_complete(self):
        self.check([self.m,self.h], [], Route.VISIBILITY_FLUSH, pub=[self.m,self.h])

    def test_general_partial(self):
        self.check([self.c,self.m], [self.c], Route.GENERAL_FLUSH,
                   Result.PARTIAL, [self.m])

    def test_preflight_fault_retains_pending(self):
        self.check([self.m], [self.m], Route.MASK_FLUSH, Result.REJECTED)

    def test_preflight_false_publication(self):
        self.check([self.m], [], Route.MASK_FLUSH, Result.REJECTED, [self.m],
                   expected="MISMATCH")

    def test_unknown_eligibility(self):
        self.check([], [], Route.ID_ONLY_FACESET, eligible=None,
                   expected="INCONCLUSIVE")

    def test_changed_view(self):
        self.check([], [], Route.COLOR_TAG, after_scope=Scope(1,2,7,7,6144,4225),
                   expected="INCONCLUSIVE")

    def test_noop(self):
        self.check([], [], Route.GENERAL_FLUSH)

    def test_footprints(self):
        self.assertEqual(footprint(False,2,10), "NONE")
        self.assertEqual(footprint(True,0,10), "FULL")
        self.assertEqual(footprint(True,2,10,frozenset({1}),frozenset({1,2})), "EXACT")
        self.assertEqual(footprint(True,2,10,frozenset({3}),frozenset({1,2})), "PBVH_FALLBACK")
        self.assertEqual(footprint(True,2,10), "PBVH_FALLBACK")
        with self.assertRaises(ValueError):
            footprint(True,11,10)


if __name__ == "__main__":
    unittest.main()
