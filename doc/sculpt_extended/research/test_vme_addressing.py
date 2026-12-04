# SPDX-License-Identifier: GPL-2.0-or-later
import dataclasses
import struct
import unittest
from collections import defaultdict
from vme_addressing import Binding, DenseReadAdapter, Layout, Sample, Tile, Topology, checked_product

def topology(faces):
    # Test helper only: explicit edge IDs derived for ordinary polygon meshes.
    edges, ids, face_edges = {}, {}, []
    for face in faces:
        row = []
        for i,v in enumerate(face):
            pair = tuple(sorted((v,face[(i+1)%len(face)])))
            if pair not in ids:
                ids[pair] = len(ids)
                edges[ids[pair]] = pair
            row.append(ids[pair])
        face_edges.append(row)
    return Topology(faces,face_edges,edges)

def native_boundary_groups(t,l):
    # Independent oracle built from native face-center, radial, edge
    # boundary array and coarse-vertex loops (not alias_key/aliases).
    n = l.cells
    groups = []
    edges,verts = defaultdict(list),defaultdict(list)
    for fi,face in enumerate(t.faces):
        start = t.starts[fi]
        groups.append([Sample(start+i,0,0) for i in range(len(face))])
        for i,v in enumerate(face):
            g,nxt = start+i,start+(i+1)%len(face)
            for k in range(1,n):
                groups.append([Sample(g,k,0),Sample(nxt,0,k)])
            verts[v].append(Sample(g,n,n))
            row = [Sample(g,n,k) for k in range(n,-1,-1)] + [Sample(nxt,k,n) for k in range(n+1)]
            if v > face[(i+1)%len(face)]:
                row.reverse()
            edges[t.face_edges[fi][i]].append(row)
    for rows in edges.values():
        for j in range(1,2*(n+1)-1):
            if j == n:
                groups.append([r[k] for r in rows for k in (n,n+1)])
            elif j != n+1:
                groups.append([r[j] for r in rows])
    groups.extend(verts.values())
    result={}
    for group in groups:
        group=tuple(sorted(set(group)))
        for s in group:
            if s in result and result[s] != group:
                raise AssertionError("oracle overlap")
            result[s]=group
    return result

class AddressingTests(unittest.TestCase):
    def test_roundtrip_partition(self):
        for level,tile_cells in ((1,32),(4,3),(5,8)):
            l=Layout(3,level,tile_cells)
            seen=set()
            for g in range(l.grids):
                for y in range(l.axis):
                    for x in range(l.axis):
                        tile=Tile(g,x,y)
                        owned=set(l.tile_samples(tile,True))
                        self.assertFalse(seen & owned)
                        self.assertTrue(all(l.owner(s)==tile for s in owned))
                        self.assertTrue(owned <= set(l.tile_samples(tile)))
                        seen |= owned
            self.assertEqual(len(seen),l.count)
            self.assertEqual({l.index(s) for s in seen},set(range(l.count)))
            self.assertTrue(all(l.sample(l.index(s))==s for s in seen))

    def test_large_without_dense_allocation(self):
        for level in (7,9,10,11,13):
            l=Layout(6144,level)
            for idx in (0,l.count//2,l.count-1):
                self.assertEqual(l.index(l.sample(idx)),idx)
        self.assertEqual(Layout(6144,9).count,405805056)
        self.assertGreater(Layout(6144,11).count,2**31-1)
        with self.assertRaises(OverflowError): Layout(2**63,13)
        with self.assertRaises(OverflowError): checked_product(2**63,2)
        with self.assertRaises(ValueError): Layout(1,0)
        with self.assertRaises(ValueError): Layout(1,9).index(Sample(0,257,0))

    def test_native_alias_reference(self):
        fixtures = (
            [(0,1,2,3)],
            [(0,1,2,3),(1,0,4,5)],
            [(0,1,2),(1,0,3,4,5),(0,1,6)], # mixed, nonmanifold
            [(0,1,2),(0,2,3),(0,3,4),(0,4,5),(0,5,1)], # valence five
        )
        for faces in fixtures:
            t=topology(faces)
            for level in (1,3,4):
                l=Layout(len(t.grid_face),level,3)
                expected=native_boundary_groups(t,l)
                for i in range(l.count):
                    s=l.sample(i)
                    self.assertEqual(t.aliases(s,l),expected.get(s,(s,)))
                    for a in t.aliases(s,l):
                        self.assertEqual(t.alias_key(s,l),t.alias_key(a,l))

    def test_ptex_quad_nonquad_offsets(self):
        t=topology([(0,1,2,3),(1,0,4),(4,0,3,5)])
        l=Layout(11,4,4)
        n=l.cells
        for g,uv in enumerate(((0,0),(2*n,0),(2*n,2*n),(0,2*n))):
            self.assertEqual(t.ptex(Sample(g,n,n),l),(0,*uv,2*n))
            self.assertEqual(t.ptex(Sample(g,0,0),l),(0,n,n,2*n))
        for g in range(4,7):
            self.assertEqual(t.ptex(Sample(g,2,3),l),(g-3,n-3,n-2,n))
        self.assertEqual(t.ptex(Sample(7,0,0),l),(4,n,n,2*n))
        # Radial aliases within quads have identical parameters.
        for g in range(4):
            for s in l.tile_samples(Tile(g,0,0)):
                for a in t.aliases(s,l):
                    if a.grid < 4:
                        self.assertEqual(t.ptex(s,l),t.ptex(a,l))

    def test_halo_seams_and_budget(self):
        t=topology([(0,1,2,3),(1,0,4,5)])
        l=Layout(8,4,4)
        tile=Tile(0,1,0)
        zero=set(t.halo(l,tile,0))
        one=set(t.halo(l,tile,1))
        two=set(t.halo(l,tile,2))
        self.assertTrue(zero < one < two)
        self.assertTrue(any(s.grid>=4 for s in zero))
        for s in one:
            self.assertTrue(set(t.aliases(s,l)) <= one)
        self.assertTrue(set(l.tile_samples(tile)) <= zero)
        with self.assertRaises(MemoryError): t.halo(l,tile,1,max_samples=3)
        with self.assertRaises(ValueError): t.halo(l,tile,-1)

    def test_exact_bytes_and_stale_identity(self):
        l=Layout(4,3,2)
        b=Binding(1,2,3,4,5,"displacement")
        # Raw words include negative zero and NaN payload; no conversion.
        payload=b"".join(struct.pack("<I",w) for i in range(l.count)
                         for w in (i,0x80000000,0x7fc00000+i))
        a=DenseReadAdapter(l,b,payload,12)
        tiles=[Tile(g,x,y) for g in range(l.grids) for y in range(l.axis) for x in range(l.axis)]
        rebuilt=bytearray(len(payload))
        for tile in tiles:
            data=a.read_tile(b,tile,True)
            for i,s in enumerate(l.tile_samples(tile,True)):
                offset=l.index(s)*12
                rebuilt[offset:offset+12]=data[i*12:(i+1)*12]
        self.assertEqual(rebuilt,payload)
        for field in ("owner","modifier","layout_epoch","storage_epoch","payload_epoch","layer","channel"):
            v="mask" if field=="channel" else getattr(b,field)+1
            with self.assertRaises(RuntimeError):
                a.read(dataclasses.replace(b,**{field:v}),Sample(0,0,0))
        with self.assertRaises(MemoryError): a.read_tile(b,tiles[0],max_bytes=11)
        with self.assertRaises(ValueError): DenseReadAdapter(l,b,payload[:-1],12)
        with self.assertRaises(ValueError): DenseReadAdapter(l,b,bytearray(payload),12)

    def test_explicit_edge_identity(self):
        # Same endpoints, distinct edge IDs must not alias.
        t=Topology([(0,1,2),(1,0,3)],[(0,1,2),(3,4,5)],
                   {0:(0,1),1:(1,2),2:(2,0),3:(1,0),4:(0,3),5:(3,1)})
        l=Layout(6,3)
        self.assertNotEqual(t.alias_key(Sample(0,l.cells,1),l),
                            t.alias_key(Sample(3,l.cells,l.cells-1),l))
        with self.assertRaises(ValueError):
            Topology([(0,1,2)],[(0,1,2)],{0:(0,2),1:(1,2),2:(2,0)})

if __name__=="__main__":
    unittest.main()
