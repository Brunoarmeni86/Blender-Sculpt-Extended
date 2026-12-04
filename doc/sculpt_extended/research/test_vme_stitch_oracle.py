# SPDX-License-Identifier: GPL-2.0-or-later
import math
import random
import struct
import unittest
from vme_addressing import Layout, Sample, Tile
from test_vme_addressing import topology
from vme_stitch_oracle import RegionalStitch

def fl(x):
    return struct.unpack("<f",struct.pack("<f",x))[0]

def bits(value):
    return struct.pack("<4f",*value)

def dense_reference(t,l,raw,mode):
    """Independent literal dense operations, not the regional alias resolver."""
    n=l.cells
    d={l.sample(i):tuple(fl(x) for x in raw(l.sample(i))) for i in range(l.count)}
    def avg(group):
        if len(group)<=1: return
        val=[]
        for c in range(4):
            total=0.
            for s in group: total=fl(total+d[s][c])
            val.append(fl(total*fl(1./len(group))))
        for s in group: d[s]=tuple(val)
    rows,vertices={},{}
    for fi,face in enumerate(t.faces):
        start=t.starts[fi]
        for i,v in enumerate(face):
            g,nxt=start+i,start+(i+1)%len(face)
            vertices.setdefault(v,[]).append(Sample(g,n,n))
            row=[Sample(g,n,k) for k in range(n,-1,-1)]+[Sample(nxt,k,n) for k in range(n+1)]
            if v>face[(i+1)%len(face)]: row.reverse()
            rows.setdefault(t.face_edges[fi][i],[]).append(row)
    # Full displaced normal recomputation does an extra inner-face
    # pass before average_grids. Positions and masks are affected too.
    for _ in range(2 if mode=="full_displaced" else 1):
        for fi,face in enumerate(t.faces):
            start=t.starts[fi]
            for i in range(len(face)):
                g,nxt=start+i,start+(i+1)%len(face)
                for k in range(1,n+1):
                    a,b=Sample(g,k,0),Sample(nxt,0,k)
                    result=tuple(fl(fl(x+y)*0.5) for x,y in zip(d[a],d[b]))
                    d[a]=d[b]=result
            avg([Sample(start+i,0,0) for i in range(len(face))])
    for _ in range(2 if mode in ("average_grids","full_displaced") else 1):
        for edge_rows in rows.values():
            for j in range(1,2*(n+1)-1):
                avg([r[j] for r in edge_rows])
        for group in vertices.values(): avg(group)
    return d

class StitchTests(unittest.TestCase):
    def test_exact_against_independent_dense(self):
        for faces in ([(0,1,2,3)],[(0,1,2,3),(1,0,4,5)],
                      [(0,1,2),(1,0,3,4,5),(0,1,6)],
                      [(0,1,2),(0,2,3),(0,3,4),(0,4,5),(0,5,1)]):
            t=topology(faces)
            for level in (1,3,4):
                l=Layout(len(t.grid_face),level,3)
                rng=random.Random(910+level)
                values=[tuple(fl(rng.uniform(-100,100)) for _ in range(3))+(fl(rng.random()),)
                        for _ in range(l.count)]
                raw=lambda s:values[l.index(s)]
                for mode in ("stitch_faces_all","average_grids","full_displaced"):
                    reference=dense_reference(t,l,raw,mode)
                    engine=RegionalStitch(t,l,raw,mode)
                    for g in range(l.grids):
                        for y in range(l.axis):
                            for x in range(l.axis):
                                tile=Tile(g,x,y)
                                self.assertEqual([bits(v) for v in engine.tile(tile)],
                                                 [bits(reference[s]) for s in l.tile_samples(tile)])

    def test_extra_inner_pass_can_drift(self):
        t=topology([(0,1,2,3,4)])
        l=Layout(5,3)
        s=Sample(0,0,0)
        rng=random.Random(741)
        for _ in range(1000):
            vals={a:fl(rng.uniform(-10,10)) for a in t.aliases(s,l)}
            raw=lambda a:(vals.get(a,0.0),0.0,0.0,0.0)
            a=RegionalStitch(t,l,raw,"average_grids").sample(s)
            b=RegionalStitch(t,l,raw,"full_displaced").sample(s)
            if bits(a)!=bits(b):
                self.assertEqual(bits(b),bits(dense_reference(t,l,raw,"full_displaced")[s]))
                break
        else:
            self.fail("expected finite repeated-center rounding counterexample")

    def test_local_l9_without_dense_allocation(self):
        # Many independent coarse quads; logical fixture matches the
        # reference grid count but this is not its physical geometry.
        t=topology([tuple(range(i*4,i*4+4)) for i in range(1536)])
        l=Layout(6144,9,32)
        raw=lambda s:(fl(s.x/256),fl(s.y/256),fl(s.grid/6144),0.25)
        engine=RegionalStitch(t,l,raw,max_raw_samples=1200)
        data=engine.tile(Tile(1000,3,4))
        self.assertEqual(len(data),1089)
        self.assertEqual(len(engine.raw_cache),1089)
        self.assertEqual(l.count,405805056)
        seam=RegionalStitch(t,l,raw,max_raw_samples=1500)
        seam.tile(Tile(1000,0,0))
        self.assertGreater(len(seam.raw_cache),1089)
        self.assertLessEqual(len(seam.raw_cache),1500)

    def test_refuse_budget_nonfinite_and_bad_mode(self):
        t=topology([(0,1,2,3)])
        l=Layout(4,4,4)
        with self.assertRaises(MemoryError):
            RegionalStitch(t,l,lambda s:(0,0,0,0),max_raw_samples=2).tile(Tile(0,0,0))
        with self.assertRaises(ValueError):
            RegionalStitch(t,l,lambda s:(math.nan,0,0,0)).sample(Sample(0,1,1))
        with self.assertRaises(ValueError):
            RegionalStitch(t,l,lambda s:(0,0,0,0),mode="partial")
        with self.assertRaises(ValueError):
            RegionalStitch(t,l,lambda s:(0,0,0)).sample(Sample(0,1,1))

    def test_repeated_average_can_drift(self):
        t=topology([(0,1,2),(1,0,3),(0,1,4)])
        l=Layout(9,3)
        s=Sample(0,l.cells,1)
        rng=random.Random(724)
        observed=False
        for _ in range(1000):
            vals={a:fl(rng.uniform(-10,10)) for a in t.aliases(s,l)}
            raw=lambda a:(vals.get(a,0.0),0.0,0.0,0.0)
            a=RegionalStitch(t,l,raw,"stitch_faces_all").sample(s)
            b=RegionalStitch(t,l,raw,"average_grids").sample(s)
            if bits(a)!=bits(b):
                observed=True
                break
        self.assertTrue(observed,"expected finite rounding counterexample")

if __name__=="__main__":
    unittest.main()
