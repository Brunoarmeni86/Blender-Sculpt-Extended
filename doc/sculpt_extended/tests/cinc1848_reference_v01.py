"""CINC-B01/B03 isolated numerical reference. Not linked into Blender.
Independent allocation arithmetic and bounded height-field intersection.
No external source code or constants. Run with Python 3 -m unittest or directly.
"""
from dataclasses import dataclass
import math
import json
import re
import sys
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
        h = height(0.0)
        if not math.isfinite(h) or h != 0:
            raise ValueError("height violates supplied bound")
        return "flat", 0.0
    if slope_bound * abs(ray_tangent) >= 1:
        return "fallback", 0.0
    if bound * abs(ray_tangent) <= footprint * 0.125 and bound <= tolerance:
        return "subpixel", 0.0
    def sample(z):
        q = ray_tangent * z
        if not math.isfinite(q):
            raise ValueError("nonfinite projected coordinate")
        h = height(q)
        if not math.isfinite(h) or abs(h) > bound:
            raise ValueError("height violates supplied bound")
        return h
    lo, hi = -bound, bound
    if lo > sample(lo) or hi < sample(hi):
        return "fallback", 0.0
    for _ in range(128):
        mid = lo*0.5 + hi*0.5
        h = sample(mid)
        # Numerical acceptance, conditional on the caller's global bounds.
        # Avoid overflow in residual subtraction and interval width.
        if mid == h or hi*0.5-lo*0.5 <= tolerance:
            return "resolved", mid
        if mid == lo or mid == hi:
            return "fallback", 0.0
        if mid < h:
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
    if not math.isfinite(norm):
        raise ValueError("nonfinite chart norm")
    if norm == 0:
        return relief(lambda _: height(0.0, 0.0), bound, gradient_bound,
                      0.0, footprint, tolerance)
    ux, uy = dx/norm, dy/norm
    return relief(lambda q: height(q*ux, q*uy),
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

# V04: workspace model for UPDATE (already-live output), no persistent cache.
def scratch_requirement(build, update, operation):
    if any(type(x) is not int or x < 0 for x in (build,update)):
        raise ValueError("invalid scratch size")
    if operation not in ("build","update"):
        raise ValueError("invalid operation")
    required = update if operation == "update" else build
    allocation = ((required+7)//8)*8+8
    if allocation > (1<<64)-1:
        raise ValueError("64-bit size overflow")
    return required, allocation

class AuditTests(unittest.TestCase):
    def test_scratch_operation(self):
        self.assertEqual(scratch_requirement(1024,65,"update"),(65,80))
        self.assertEqual(scratch_requirement(1024,65,"build"),(1024,1032))
        self.assertEqual(scratch_requirement(5,0,"update"),(0,8))
        with self.assertRaises(ValueError):
            scratch_requirement((1<<64)-1,0,"build")
    def test_flat_and_invalid_midpoint(self):
        with self.assertRaises(ValueError):
            relief(lambda x: 1,0,0,0,0)
        with self.assertRaises(ValueError):
            relief(lambda x: 2 if x==0 else .5,1,0,1,0,2)
    def test_large_finite_interval(self):
        self.assertEqual(relief(lambda x: 0.,1e308,0.,0.,0.),("resolved",0.))
    def test_chart_overflow(self):
        with self.assertRaises(ValueError):
            relief_chart(lambda x,y: 0.,1.,0.,(1.7e308,1.7e308),0.)

# V04 native diagnostic reader. One Blender process per trace file.
# Device-wide free-memory snapshots are observations, not allocator accounting.
def parse_trace(lines):
    builds = {}
    pattern = re.compile(r"CINC_BVH id=(\d+) device=(-?\d+) (.*)")
    for line in lines:
        match = pattern.search(line)
        if not match:
            continue
        seq,device,body = match.groups()
        key=(int(seq),int(device))
        if key[0]==0:
            continue
        row=builds.setdefault(key,{"id":key[0],"device":key[1],
                                   "snapshots":{},"issues":[]})
        fields=dict(re.findall(r"([a-z_]+)=(-?\d+|[a-z_]+)",body))
        def ints(*keys):
            return {k:int(fields[k]) for k in keys}
        if body.startswith("memory phase="):
            phase=fields["phase"]
            if phase in row["snapshots"]:
                raise ValueError("duplicate phase; use one process per trace")
            if "query_error" in fields:
                row["snapshots"][phase]={"query_error":int(fields["query_error"])}
            else:
                memory=ints("free","total")
                if not 0<=memory["free"]<=memory["total"]:
                    raise ValueError("invalid device memory snapshot")
                row["snapshots"][phase]=memory
        elif body.startswith("plan "):
            if "plan" in row:
                raise ValueError("duplicate build ID")
            plan=ints("scratch","update_scratch","selected_scratch","scratch_allocation","output")
            plan["mode"]=fields["mode"]
            required,allocation=scratch_requirement(plan["scratch"],plan["update_scratch"],plan["mode"])
            if (plan["selected_scratch"],plan["scratch_allocation"])!=(required,allocation):
                row["issues"].append("workspace size mismatch")
            row["plan"]=plan
            row["scratch_delta_vs_full_build"]=plan["scratch"]-plan["selected_scratch"]
        elif body.startswith("live "):
            row["live"]=ints("scratch","output")
        elif body.startswith("compact plan "):
            row["compact_plan"]=ints("original","candidate")
        elif body.startswith("compact completed "):
            row["compacted_bytes"]=int(fields["bytes"])
        elif "allocation unavailable" in body:
            row["allocation_failure"]=body
    for row in builds.values():
        snapshots=row["snapshots"]
        used=[v["total"]-v["free"] for v in snapshots.values() if "free" in v]
        row["observed_device_used_max"]=max(used,default=None)
        if "plan" not in row:
            row["issues"].append("missing plan")
        elif "live" in row and row["live"]["scratch"]<row["plan"]["scratch_allocation"]:
            row["issues"].append("live scratch smaller than request")
        row["build_observed_complete"]="build_complete_scratch_live" in snapshots
    return sorted(builds.values(),key=lambda x:(x["id"],x["device"]))

class TraceTests(unittest.TestCase):
    def test_update_trace(self):
        lines=[
            "LOG CINC_BVH id=1 device=0 memory phase=before_build_alloc free=1000 total=2000",
            "CINC_BVH id=1 device=0 plan operation=1 mode=update input=0 scratch=1024 update_scratch=65 selected_scratch=65 scratch_allocation=80 output=512 motion_keys=1",
            "CINC_BVH id=1 device=0 live scratch=80 output=512",
            "CINC_BVH id=1 device=0 memory phase=build_complete_scratch_live free=900 total=2000",
            "CINC_BVH id=2 device=1 memory phase=before_build_alloc query_error=1"]
        a,b=parse_trace(lines)
        self.assertEqual(a["scratch_delta_vs_full_build"],959)
        self.assertEqual(a["observed_device_used_max"],1100)
        self.assertTrue(a["build_observed_complete"])
        self.assertEqual(a["issues"],[])
        self.assertIn("missing plan",b["issues"])
        with self.assertRaises(ValueError):
            parse_trace(lines+lines[:1])
    def test_bad_request(self):
        row=parse_trace(["CINC_BVH id=1 device=0 plan operation=1 mode=update input=0 scratch=1024 update_scratch=65 selected_scratch=1024 scratch_allocation=1032 output=512"])[0]
        self.assertIn("workspace size mismatch",row["issues"])

# V05: offline cache-policy comparison, never a live VRAM reservation.
# Each resident count excludes the simulated scratch allocation and includes
# any existing BVH output. New output is allocated only for a BUILD.
@dataclass(frozen=True)
class WorkspaceStep:
    resident: int
    scratch: int
    new_output: int = 0
    compacted: int = 0
    update: bool = True

def workspace_replay(steps, limit, reserve, cache_cap=0):
    """Single device/context, sequential completed builds.
    Exact-size reuse only. Release before compaction and on pressure/change.
    Report both allocation count and modeled extra resident bytes.
    A trace of free-memory snapshots is NOT sufficient to populate resident.
    """
    if any(type(x) is not int or x<0 for x in (limit,reserve,cache_cap)) or reserve>limit:
        raise ValueError("invalid workspace budget")
    usable=limit-reserve
    held=0
    allocations=reuses=evictions=peak=idle_peak=0
    rows=[]
    for step in steps:
        if len(rows)>=100000:
            raise ValueError("replay step budget")
        if not isinstance(step,WorkspaceStep) or type(step.update) is not bool:
            raise ValueError("invalid workspace step")
        b,w,o,c=step.resident,step.scratch,step.new_output,step.compacted
        if any(type(x) is not int or x<0 for x in (b,w,o,c)):
            raise ValueError("invalid workspace bytes")
        if (step.update and (o or c)) or c>o or (not step.update and not o):
            raise ValueError("invalid operation lifetimes")
        # External residency may change between calls. Count this exposure
        # even if we can evict on entry; it is a risk of keeping memory live.
        idle_peak=max(idle_peak,b+held)
        reuse=bool(held and step.update and held==w and b+o+held<=usable)
        if held and not reuse:
            evictions+=1
            held=0
        if b+o+w>usable:
            rows.append({"fits":False,"reuse":False,"retained":0})
            held=0
            continue
        if reuse:
            reuses+=1
        elif w:
            allocations+=1
        peak=max(peak,b+o+w)
        # Existing scratch must be released before allocating compacted BVH.
        compact=bool(c and c<o and b+o+c<=usable)
        if compact:
            peak=max(peak,b+o+c)
        held=w if step.update and w<=cache_cap else 0
        rows.append({"fits":True,"reuse":reuse,"compact":compact,"retained":held})
    return {"allocations":allocations,"reuses":reuses,"evictions":evictions,
            "modeled_active_peak":peak,"modeled_entry_peak":idle_peak,
            "max_retained":max((r["retained"] for r in rows),default=0),
            "rows":rows}

# V05: exact rectangular-footprint average for separable analytic sinusoids.
# Frequencies are radians per rest-chart unit, footprint is half width.
# The resulting height/gradient bounds apply only to this filtered field.
@dataclass(frozen=True)
class Band:
    amplitude: float
    fx: float
    fy: float

def filtered_bands(bands, footprint, omit_budget=0.0):
    if (not isinstance(bands,(tuple,list)) or not 1<=len(bands)<=16 or
        len(footprint)!=2 or not all(math.isfinite(x) and x>=0 for x in (*footprint,omit_budget))):
        raise ValueError("invalid detail profile")
    def sinc(x):
        return 1.0 if x==0 else math.sin(x)/x
    retained=[]
    omitted=0.0
    for b in bands:
        if not isinstance(b,Band) or not all(math.isfinite(v) for v in (b.amplitude,b.fx,b.fy)):
            raise ValueError("invalid band")
        tx,ty=b.fx*footprint[0],b.fy*footprint[1]
        if not math.isfinite(tx) or not math.isfinite(ty):
            raise ValueError("footprint overflow")
        amp=b.amplitude*sinc(tx)*sinc(ty)
        if omitted+abs(amp)<=omit_budget:
            omitted+=abs(amp)
        else:
            retained.append(Band(amp,b.fx,b.fy))
    height_bound=math.fsum(abs(b.amplitude) for b in retained)
    gradient_bound=math.fsum(abs(b.amplitude)*(abs(b.fx)+abs(b.fy)) for b in retained)
    if not all(math.isfinite(x) for x in (height_bound,gradient_bound,omitted)):
        raise ValueError("detail bound overflow")
    return tuple(retained),height_bound,gradient_bound,omitted

def evaluate_bands(bands,x,y):
    return math.fsum(b.amplitude*math.sin(b.fx*x)*math.sin(b.fy*y) for b in bands)

class V05Tests(unittest.TestCase):
    def test_workspace_reuse_and_release(self):
        steps=[WorkspaceStep(100,80)]*5+[WorkspaceStep(100,40,120,60,False),
                                        WorkspaceStep(100,80)]
        baseline=workspace_replay(steps,400,20)
        candidate=workspace_replay(steps,400,20,80)
        self.assertEqual((baseline["allocations"],candidate["allocations"]), (7,3))
        self.assertEqual(candidate["reuses"],4)
        self.assertEqual(candidate["max_retained"],80)
        self.assertTrue(candidate["rows"][5]["compact"])
        self.assertEqual(candidate["modeled_active_peak"],baseline["modeled_active_peak"])
    def test_pressure_exposure_not_hidden(self):
        steps=[WorkspaceStep(100,80),WorkspaceStep(350,20)]
        a=workspace_replay(steps,400,20,80)
        self.assertEqual(a["modeled_entry_peak"],430)
        self.assertEqual(a["evictions"],1)
        self.assertTrue(a["rows"][1]["fits"])
        self.assertFalse(a["rows"][1]["reuse"])
    def test_no_reuse_across_compaction(self):
        a=workspace_replay([WorkspaceStep(100,80),
            WorkspaceStep(100,80,120,60,False),WorkspaceStep(100,80)],400,0,80)
        self.assertEqual(a["reuses"],0)
        self.assertEqual(a["rows"][1]["retained"],0)
    def test_footprint_average(self):
        b=Band(.1,2.,3.)
        p=(.2,.3)
        f,h,g,e=filtered_bands([b],p)
        n=200
        numeric=math.fsum(evaluate_bands([b],.4+(i+.5-n/2)*2*p[0]/n,
            .7+(j+.5-n/2)*2*p[1]/n) for i in range(n) for j in range(n))/(n*n)
        self.assertAlmostEqual(evaluate_bands(f,.4,.7),numeric,places=6)
        self.assertLess(h,.1)
        self.assertGreater(g,0.)
        self.assertEqual(e,0.)
    def test_omission_bound(self):
        b=[Band(.04,1.,2.),Band(.0001,300.,200.)]
        full,_,_,_=filtered_bands(b,(.01,.01))
        short,h,g,e=filtered_bands(b,(.01,.01),.0001)
        self.assertEqual(len(short),1)
        for k in range(100):
            x=k*.013
            self.assertLessEqual(abs(evaluate_bands(full,x,x)-evaluate_bands(short,x,x)),e+1e-15)
        self.assertLessEqual(abs(evaluate_bands(short,.3,.2)),h)
        self.assertGreater(g,0.)
    def test_filtered_field_root(self):
        f,h,g,e=filtered_bands([Band(.01,2.,3.),Band(.0003,20.,10.)],(.03,.02))
        height=lambda x,y:evaluate_bands(f,.4+x,.7+y)
        status,z=relief_chart(height,h+1e-12,g,(1.,.5),.03)
        self.assertEqual(status,"resolved")
        self.assertLess(abs(z-height(z,.5*z)),2e-8)

if __name__ == "__main__":
    if len(sys.argv)==3 and sys.argv[1]=="--trace":
        with open(sys.argv[2],encoding="utf-8",errors="replace") as stream:
            print(json.dumps(parse_trace(stream),indent=2))
    else:
        unittest.main()
