"""Read MRGEO03 per-grid XYZ, mask and logical visibility without Blender."""
import argparse
import hashlib
import json
import math
import struct
from pathlib import Path
from array import array
import sys

def header(f):
    raw = f.read(40)
    if len(raw) != 40:
        raise ValueError("truncated header")
    magic, level, grids, area, count = struct.unpack("<8s4Q", raw)
    side = math.isqrt(area)
    if (magic != b"MRGEO03\0" or not 1 <= level <= 13 or grids == 0
            or side != 2**(level-1)+1 or side*side != area
            or count != grids*area or count > (512*1024**2)//17):
        raise ValueError("invalid native surface layout")
    return level, grids, area, count

def floats(raw):
    a = array("f")
    a.frombytes(raw)
    if sys.byteorder != "little":
        a.byteswap()
    if not all(map(math.isfinite, a)):
        raise ValueError("nonfinite surface")
    return a

def compare(left, right):
    with Path(left).open("rb") as a, Path(right).open("rb") as b:
        h = header(a)
        if header(b) != h:
            raise ValueError("incompatible surface layouts")
        level, grids, area, count = h
        hashes = [hashlib.sha256(), hashlib.sha256()]
        max_delta = 0.0
        sum_sq = 0.0
        changed = mask_changed = hidden_changed = 0
        xyz_exact = mask_exact = hidden_exact = True
        for _ in range(grids):
            x, y = a.read(area*17), b.read(area*17)
            if len(x) != area*17 or len(y) != area*17:
                raise ValueError("truncated grid")
            hashes[0].update(x)
            hashes[1].update(y)
            p, q = floats(x[:area*12]), floats(y[:area*12])
            m, n = floats(x[area*12:area*16]), floats(y[area*12:area*16])
            u, v = x[area*16:], y[area*16:]
            if any(k > 1 for k in u+v):
                raise ValueError("invalid visibility")
            xyz_exact &= x[:area*12] == y[:area*12]
            mask_exact &= x[area*12:area*16] == y[area*12:area*16]
            hidden_exact &= u == v
            mask_changed += sum(i != j for i,j in zip(m,n))
            hidden_changed += sum(i != j for i,j in zip(u,v))
            for k in range(0,len(p),3):
                d2 = sum((p[k+j]-q[k+j])**2 for j in range(3))
                changed += d2 > 0
                sum_sq += d2
                max_delta = max(max_delta, math.sqrt(d2))
        if a.read(1) or b.read(1):
            raise ValueError("unexpected trailing data")
    return dict(level=level, grids=grids, area=area, samples=count,
                xyz_bitwise=xyz_exact, mask_bitwise=mask_exact,
                visibility_bitwise=hidden_exact, changed_samples=changed,
                max_euclidean_delta=max_delta, rms_euclidean_delta=math.sqrt(sum_sq/count),
                mask_changed_samples=mask_changed, visibility_changed_samples=hidden_changed,
                payload_sha256=[h.hexdigest() for h in hashes],
                scope="corresponding grid slots; caller must verify object and topology identity")

if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("left", type=Path)
    p.add_argument("right", type=Path)
    args = p.parse_args()
    print(json.dumps(compare(args.left,args.right), indent=2))
