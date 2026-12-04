# SPDX-License-Identifier: GPL-2.0-or-later
"""VME02-A synthetic regional stitch oracle, not the native evaluator."""
import math
import struct
from vme_addressing import Sample

def f32(value):
    """Round every arithmetic stage as binary32; reject nonfinite/overflow."""
    try:
        rounded = struct.unpack("<f",struct.pack("<f",value))[0]
    except (OverflowError,struct.error) as error:
        raise ValueError("float32 overflow") from error
    if not math.isfinite(rounded):
        raise ValueError("nonfinite stitch value")
    return rounded

def pair(a,b):
    return tuple(f32(f32(x+y)*0.5) for x,y in zip(a,b))

def accumulate(values):
    if not values:
        raise ValueError("empty accumulator")
    total = (0.0,)*len(values[0])
    for v in values:
        total = tuple(f32(a+b) for a,b in zip(total,v))
    weight = f32(1.0/len(values))
    return tuple(f32(a*weight) for a in total)

class RegionalStitch:
    """One coherent immutable raw callback per request.

    Values are (x,y,z,mask); raw samples are native grid identities,
    including seam duplicates. Only finite binary32 values supported.
    'stitch_faces_all' = inner, edge, vertex.
    'average_grids' = inner, edge, vertex, edge, vertex.
    'full_displaced' = inner, inner, edge, vertex, edge, vertex.
    Partial native face-mask stitching and normal evaluation are distinct.
    """
    def __init__(self, topology, layout, raw, mode="average_grids", max_raw_samples=100000):
        if layout.grids != len(topology.grid_face):
            raise ValueError("layout/topology mismatch")
        if mode not in ("stitch_faces_all","average_grids","full_displaced"):
            raise ValueError("unsupported stitch mode")
        if type(max_raw_samples) is not int or max_raw_samples <= 0:
            raise ValueError("invalid raw sample budget")
        self.topology,self.layout,self.raw=topology,layout,raw
        self.mode,self.max_raw_samples=mode,max_raw_samples
        self.raw_cache={}
        self.result_cache={}

    def _inner_pair(self,a,b):
        value=pair(a,b)
        return pair(value,value) if self.mode=="full_displaced" else value

    def _inner_center(self,values):
        value=accumulate(values)
        return accumulate([value]*len(values)) if self.mode=="full_displaced" else value

    def _raw(self,s):
        if s not in self.raw_cache:
            if len(self.raw_cache) == self.max_raw_samples:
                raise MemoryError("raw sample budget exceeded")
            value = tuple(self.raw(s))
            if len(value) != 4:
                raise ValueError("expected position and mask")
            self.raw_cache[s]=tuple(f32(v) for v in value)
        return self.raw_cache[s]

    def _result(self,s,key):
        t,l=self.topology,self.layout
        n=l.cells
        kind=key[0]
        if kind=="sample":
            return self._raw(s)
        if kind=="radial":
            _,face,i,k=key
            start=t.starts[face]
            return self._inner_pair(self._raw(Sample(start+i,k,0)),
                        self._raw(Sample(start+(i+1)%len(t.faces[face]),0,k)))
        if kind=="center":
            fi=key[1]
            return self._inner_center([self._raw(Sample(t.starts[fi]+i,0,0))
                               for i in range(len(t.faces[fi]))])
        if kind=="vertex":
            values=[self._raw(Sample(g,n,n)) for g in t.vertex_grids[key[1]]]
            if len(values)==1:
                return values[0]
        else:
            _,edge,u=key
            values=[]
            for g,nxt,forward in t.edge_grids[edge]:
                local=u if forward else 2*n-u
                if local==n:
                    # Inner radial averaging precedes edge averaging.
                    values.append(self._inner_pair(self._raw(Sample(g,n,0)),
                                       self._raw(Sample(nxt,0,n))))
                elif local<n:
                    values.append(self._raw(Sample(g,n,n-local)))
                else:
                    values.append(self._raw(Sample(nxt,local-n,n)))
            if len(values)==1:
                return values[0]
        value=accumulate(values)
        if self.mode in ("average_grids","full_displaced"):
            # The full native wrapper invokes edge/corner averaging again.
            # Do not simplify repeated float32 sums to an identity.
            value=accumulate([value]*len(values))
        return value

    def sample(self,s):
        key=self.topology.alias_key(s,self.layout)
        if key not in self.result_cache:
            self.result_cache[key]=self._result(s,key)
        return self.result_cache[key]

    def tile(self,tile):
        # No output is exposed if the requested tile fails.
        return tuple(self.sample(s) for s in self.layout.tile_samples(tile))
