"""CINC-B01/B03 isolated numerical reference. Not linked into Blender.
Independent allocation arithmetic and bounded height-field intersection.
No external source code or constants. Run with Python 3 -m unittest or directly.
"""
from dataclasses import dataclass
import math
import unittest

@dataclass(frozen=True)
class Budget:
    build_peak: int
    compact_peak: int
    build_fits: bool
    compact_fits: bool

def budget(resident, scratch, output, compacted, limit, reserve=0):
    """Resident includes every live allocation except the new output/scratch.
    Scratch is released before compaction. No predicted size is a reservation.
    """
    args = (resident, scratch, output, compacted, limit, reserve)
    if any(type(x) is not int or x < 0 for x in args):
        raise ValueError("nonnegative byte counts required")
    if compacted > output or output == 0:
        raise ValueError("invalid acceleration sizes")
    build = resident + scratch + output
    compact = resident + output + compacted
    usable = max(0, limit - reserve)
    fits = build <= usable
    return Budget(build, compact, fits, fits and 0 < compacted < output and compact <= usable)

def relief(height, bound, slope_bound, ray_tangent, footprint, tolerance=1e-8):
    """Reference scalar intersection z=height(ray_tangent*z).
    Bound and global Lipschitz certificate are caller obligations.
    Returns (status, z); ambiguous cases request original shading fallback.
    No geometry writes or true displacement replacement.
    """
    if not all(math.isfinite(x) for x in (bound, slope_bound, ray_tangent, footprint, tolerance)):
        raise ValueError("nonfinite parameters")
    if min(bound, slope_bound, footprint) < 0 or tolerance <= 0:
        raise ValueError("invalid bounds")
    if bound == 0:
        return "flat", 0.0
    if slope_bound * abs(ray_tangent) >= 1:
        return "fallback", 0.0
    if bound * abs(ray_tangent) <= footprint * 0.125 and bound <= tolerance:
        return "subpixel", 0.0
    def residual(z):
        h = height(ray_tangent * z)
        if not math.isfinite(h) or abs(h) > bound:
            raise ValueError("height violates supplied bound")
        return z - h
    lo, hi = -bound, bound
    if residual(lo) > 0 or residual(hi) < 0:
        return "fallback", 0.0
    for _ in range(128):
        mid = lo + (hi-lo)*0.5
        if hi-lo <= 2*tolerance:
            return "resolved", mid
        if residual(mid) < 0:
            lo = mid
        else:
            hi = mid
    return "fallback", 0.0

class Tests(unittest.TestCase):
    def test_build_and_compaction_are_distinct(self):
        a = budget(100, 40, 60, 30, 205)
        self.assertEqual((a.build_peak, a.compact_peak), (200, 190))
        self.assertTrue(a.compact_fits)
        b = budget(100, 5, 60, 50, 180)
        self.assertTrue(b.build_fits)
        self.assertFalse(b.compact_fits)
    def test_reserve_and_no_savings(self):
        self.assertFalse(budget(100, 40, 60, 30, 205, 6).build_fits)
        self.assertFalse(budget(0, 0, 60, 60, 500).compact_fits)
    def test_large_counts(self):
        self.assertEqual(budget(2**63, 2**63, 1, 0, 2**65).build_peak, 2**64+1)
        with self.assertRaises(ValueError):
            budget(0, -1, 2, 1, 4)
    def test_analytic_root(self):
        status, z = relief(lambda x: .2+.1*x, .4, .1, 2, .01)
        self.assertEqual(status, "resolved")
        self.assertAlmostEqual(z, .25, places=7)
    def test_sine_root(self):
        h = lambda x: .1*math.sin(x)+.1
        status, z = relief(h, .2, .1, 3, .01)
        self.assertEqual(status, "resolved")
        self.assertLess(abs(z-h(3*z)), 2e-8)
    def test_fallback_and_bound(self):
        self.assertEqual(relief(lambda x: x, 1, 1, 1, 0)[0], "fallback")
        with self.assertRaises(ValueError):
            relief(lambda x: 2, 1, 0, 0, 0)
    def test_subpixel(self):
        self.assertEqual(relief(lambda x: 1e-10, 1e-10, 0, 1, .01)[0], "subpixel")

# V02: a 2D chart is sampled along the projected ray; uniqueness is certified
# by the caller's Euclidean gradient bound. No claim about occluded silhouettes.
def relief_chart(height, bound, gradient_bound, direction, footprint, tolerance=1e-8):
    if len(direction) != 2 or not all(math.isfinite(x) for x in direction):
        raise ValueError("invalid chart direction")
    dx, dy = direction
    norm = math.hypot(dx, dy)
    if norm == 0:
        return relief(lambda _: height(0.0, 0.0), bound, gradient_bound,
                      0.0, footprint, tolerance)
    return relief(lambda q: height(q*dx/norm, q*dy/norm),
                  bound, gradient_bound, norm, footprint, tolerance)

class ChartTests(unittest.TestCase):
    def test_plane(self):
        h = lambda x,y: .1+.1*x-.05*y
        status,z = relief_chart(h,.4,.12,(2,1),.01)
        self.assertEqual(status,"resolved")
        self.assertAlmostEqual(z,.1/(1-.2+.05),places=7)
    def test_radial(self):
        h = lambda x,y: .1+.03*math.sin(math.hypot(x,y))
        status,z = relief_chart(h,.15,.03,(2,3),.01)
        self.assertEqual(status,"resolved")
        self.assertLess(abs(z-h(2*z,3*z)),2e-8)
    def test_uncertainty(self):
        self.assertEqual(relief_chart(lambda x,y: 0.,1.,1.,(1.,1.),0.)[0],"fallback")
    def test_normal_ray(self):
        self.assertAlmostEqual(relief_chart(lambda x,y:.1,.2,0.,(0.,0.),.1)[1],.1,places=7)

if __name__ == "__main__":
    unittest.main()
