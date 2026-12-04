# SPDX-License-Identifier: GPL-2.0-or-later
"""VME01 standalone read-only addressing oracle; not Blender runtime code."""
from dataclasses import dataclass
from itertools import product

U64_MAX = (1 << 64) - 1

def checked_product(*values):
    result = 1
    for v in values:
        if type(v) is not int or v < 0 or v > U64_MAX:
            raise ValueError("invalid unsigned integer")
        if v and result > U64_MAX // v:
            raise OverflowError("uint64 product")
        result *= v
    return result

@dataclass(frozen=True, order=True)
class Sample:
    grid: int
    x: int
    y: int

@dataclass(frozen=True, order=True)
class Tile:
    grid: int
    x: int
    y: int

@dataclass(frozen=True)
class Binding:
    owner: int
    modifier: int
    layout_epoch: int
    storage_epoch: int
    payload_epoch: int
    channel: str
    layer: int = 0

    def __post_init__(self):
        for v in (self.owner, self.modifier, self.layout_epoch, self.storage_epoch,
                  self.payload_epoch):
            if type(v) is not int or not 0 < v <= U64_MAX:
                raise ValueError("invalid binding identity")
        if type(self.layer) is not int or not 0 <= self.layer <= U64_MAX or not self.channel:
            raise ValueError("invalid channel/layer")

@dataclass(frozen=True)
class Layout:
    grids: int
    level: int
    tile_cells: int = 32

    def __post_init__(self):
        if (type(self.grids) is not int or self.grids <= 0 or
                type(self.level) is not int or not 1 <= self.level <= 13 or
                type(self.tile_cells) is not int or not 1 <= self.tile_cells <= 256):
            raise ValueError("invalid layout")
        checked_product(self.grids, self.side, self.side)
        checked_product(self.grids, self.axis, self.axis)

    @property
    def cells(self):
        return 1 << (self.level - 1)

    @property
    def side(self):
        return self.cells + 1

    @property
    def count(self):
        return self.grids * self.side ** 2

    @property
    def axis(self):
        return (self.cells + self.tile_cells - 1) // self.tile_cells

    def index(self, s):
        if (type(s.grid) is not int or type(s.x) is not int or type(s.y) is not int or
                not 0 <= s.grid < self.grids or
                not 0 <= s.x < self.side or not 0 <= s.y < self.side):
            raise ValueError("sample outside layout")
        return (s.grid * self.side + s.y) * self.side + s.x

    def sample(self, index):
        if type(index) is not int or not 0 <= index < self.count:
            raise ValueError("index outside layout")
        grid, local = divmod(index, self.side ** 2)
        y, x = divmod(local, self.side)
        return Sample(grid, x, y)

    def owner(self, s):
        self.index(s)
        return Tile(s.grid, min(s.x // self.tile_cells, self.axis - 1),
                    min(s.y // self.tile_cells, self.axis - 1))

    def tile_samples(self, tile, owned=False):
        if (type(tile.grid) is not int or type(tile.x) is not int or type(tile.y) is not int or
                not 0 <= tile.grid < self.grids or
                not 0 <= tile.x < self.axis or not 0 <= tile.y < self.axis):
            raise ValueError("tile outside layout")
        x0, y0 = tile.x * self.tile_cells, tile.y * self.tile_cells
        x1 = min(x0 + self.tile_cells, self.cells)
        y1 = min(y0 + self.tile_cells, self.cells)
        # Shared evaluated border; persistent ownership is half-open,
        # except the final tile includes the terminal grid sample.
        if owned:
            x1 -= int(tile.x != self.axis - 1)
            y1 -= int(tile.y != self.axis - 1)
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                yield Sample(tile.grid, x, y)

class Topology:
    """Coarse face-corner ordering with explicit edge IDs, as in native CCG.

    O(coarse corners) metadata; no per-HR-sample table. Edge orientation
    is canonicalized by endpoint IDs; native comparison may remap it.
    """
    def __init__(self, faces, face_edges, edge_vertices):
        self.faces = tuple(tuple(f) for f in faces)
        self.face_edges = tuple(tuple(e) for e in face_edges)
        self.edges = dict(edge_vertices)
        if not self.faces or len(self.faces) != len(self.face_edges):
            raise ValueError("invalid faces")
        for edge, ends in self.edges.items():
            if (type(edge) is not int or edge < 0 or len(ends) != 2 or
                    any(type(v) is not int or v < 0 for v in ends) or ends[0] == ends[1]):
                raise ValueError("invalid edge")
        self.grid_face = []
        self.starts = []
        self.ptex_starts = []
        self.vertex_grids = {}
        self.edge_grids = {}
        ptex = 0
        for fi, (face, edges) in enumerate(zip(self.faces, self.face_edges)):
            if (len(face) < 3 or len(face) != len(edges) or len(set(face)) != len(face) or
                    any(type(v) is not int or v < 0 for v in face)):
                raise ValueError("degenerate or invalid face")
            start = len(self.grid_face)
            self.starts.append(start)
            self.ptex_starts.append(ptex)
            ptex += 1 if len(face) == 4 else len(face)
            for i, vertex in enumerate(face):
                other = face[(i+1) % len(face)]
                edge = edges[i]
                if edge not in self.edges or set(self.edges[edge]) != {vertex, other}:
                    raise ValueError("edge/face mismatch")
                grid = start + i
                nxt = start + (i+1) % len(face)
                self.grid_face.append((fi,i))
                self.vertex_grids.setdefault(vertex, []).append(grid)
                self.edge_grids.setdefault(edge, []).append((grid,nxt,vertex < other))

    def _face(self, s, layout):
        layout.index(s)
        if layout.grids != len(self.grid_face):
            raise ValueError("layout/topology mismatch")
        return self.grid_face[s.grid]

    def alias_key(self, s, layout):
        fi,i = self._face(s, layout)
        face = self.faces[fi]
        n,x,y = layout.cells,s.x,s.y
        if x == n and y == n:
            return ("vertex",face[i])
        if x == n or y == n:
            if x == n:
                k,t = i,n-y
            else:
                k,t = (i-1)%len(face),n+x
            edge = self.face_edges[fi][k]
            if face[k] > face[(k+1)%len(face)]:
                t = 2*n-t
            return ("edge",edge,t)
        if x == 0 and y == 0:
            return ("center",fi)
        if x == 0:
            return ("radial",fi,(i-1)%len(face),y)
        if y == 0:
            return ("radial",fi,i,x)
        return ("sample",s)

    def aliases(self, s, layout):
        key = self.alias_key(s, layout)
        n = layout.cells
        kind = key[0]
        if kind == "sample":
            return (s,)
        if kind == "vertex":
            out = [Sample(g,n,n) for g in self.vertex_grids[key[1]]]
        elif kind == "center":
            fi = key[1]
            out = [Sample(self.starts[fi]+i,0,0) for i in range(len(self.faces[fi]))]
        elif kind == "radial":
            _,fi,i,t = key
            start = self.starts[fi]
            out = [Sample(start+i,t,0),Sample(start+(i+1)%len(self.faces[fi]),0,t)]
        else:
            _,edge,t = key
            out = []
            for g,nxt,forward in self.edge_grids[edge]:
                local = t if forward else 2*n-t
                if local <= n:
                    out.append(Sample(g,n,n-local))
                if local >= n:
                    out.append(Sample(nxt,local-n,n))
        return tuple(sorted(set(out)))

    def ptex(self, s, layout):
        """Exact dyadic/rational parameters (patch, u numerator, v numerator, denominator).
        Quad: rotate_grid_to_quad; nonquad: special-grid mapping.
        """
        fi,i = self._face(s, layout)
        n,x,y = layout.cells,s.x,s.y
        p = self.ptex_starts[fi]
        if len(self.faces[fi]) != 4:
            return p+i,n-y,n-x,n
        u,v = ((n-y,n-x),(n+x,n-y),(n+y,n+x),(n-x,n+y))[i]
        return p,u,v,2*n

    def halo(self, layout, tile, steps=1, max_samples=100000):
        """Conservative cardinal graph closure incl. geometric aliases.
        This is a dependency set, NOT the native ordered averaging stencil.
        """
        if (type(steps) is not int or steps < 0 or
                type(max_samples) is not int or max_samples <= 0):
            raise ValueError("invalid halo budget")
        seen = set()
        def add(group, frontier):
            for sample in group:
                if sample not in seen:
                    if len(seen) == max_samples:
                        raise MemoryError("halo sample budget exceeded")
                    seen.add(sample)
                    frontier.add(sample)
        frontier = set()
        for s in layout.tile_samples(tile):
            add(self.aliases(s,layout),frontier)
        for _ in range(steps):
            next_frontier = set()
            for s in frontier:
                for dx,dy in ((-1,0),(1,0),(0,-1),(0,1)):
                    x,y = s.x+dx,s.y+dy
                    if 0 <= x < layout.side and 0 <= y < layout.side:
                        add(self.aliases(Sample(s.grid,x,y),layout),next_frontier)
            frontier = next_frontier
            if not frontier:
                break
        return tuple(sorted(seen))

class DenseReadAdapter:
    """Immutable bytes oracle; native storage pin and channel schema not implemented."""
    def __init__(self, layout, binding, payload, stride):
        if type(stride) is not int or stride <= 0 or type(payload) is not bytes:
            raise ValueError("immutable fixed stride payload required")
        if len(payload) != checked_product(layout.count,stride):
            raise ValueError("payload size mismatch")
        self.layout,self.binding,self.payload,self.stride = layout,binding,payload,stride

    def read(self, expected, s):
        if expected != self.binding:
            raise RuntimeError("stale binding")
        start = checked_product(self.layout.index(s),self.stride)
        return self.payload[start:start+self.stride]

    def read_tile(self, expected, tile, owned=False, max_bytes=8*1024*1024):
        if expected != self.binding:
            raise RuntimeError("stale binding")
        if type(max_bytes) is not int or max_bytes < 0:
            raise ValueError("invalid byte budget")
        result = bytearray()
        for s in self.layout.tile_samples(tile,owned):
            if len(result)+self.stride > max_bytes:
                raise MemoryError("tile byte budget exceeded")
            result.extend(self.read(expected,s))
        return bytes(result)
