"""NumPy implementation of the MRGEO03 offline comparator."""
import hashlib
import struct
from pathlib import Path
import numpy as np

def load(path):
    path = Path(path)
    with path.open("rb") as f:
        magic, level, grids, side, area = struct.unpack("<8s4Q", f.read(40))
    if (magic != b"MRGEO03\0" or not 1 <= level <= 13 or grids < 1
        or side != 2**(level-1)+1 or area != side*side
        or grids*area*17 > 512*1024**2 or path.stat().st_size != 40+grids*area*17):
        raise ValueError("invalid native surface: "+str(path))
    dtype = np.dtype([("xyz","<f4",(area,3)),("mask","<f4",(area,)),("vis","u1",(area,))])
    return (level,grids,area), np.memmap(path, dtype=dtype, mode="r", offset=40, shape=(grids,))

def compare(left,right):
    h,a = load(left)
    k,b = load(right)
    if h != k:
        raise ValueError("surface extent mismatch")
    level,grids,area = h
    maximum = squares = 0.0
    changed = masks = vis = 0
    ha,hb = hashlib.sha256(),hashlib.sha256()
    step = max(1, 262144//area)
    for i in range(0,grids,step):
        x,y = a[i:i+step],b[i:i+step]
        ha.update(x.tobytes()); hb.update(y.tobytes())
        for v in (x,y):
            if not np.isfinite(v["xyz"]).all() or not np.isfinite(v["mask"]).all() or (v["vis"]>1).any():
                raise ValueError("invalid sample")
        changed += int(np.count_nonzero(np.any(x["xyz"].view("<u4") != y["xyz"].view("<u4"),axis=-1)))
        masks += int(np.count_nonzero(x["mask"].view("<u4") != y["mask"].view("<u4")))
        vis += int(np.count_nonzero(x["vis"] != y["vis"]))
        d = x["xyz"].astype(np.float64)-y["xyz"].astype(np.float64)
        q = np.sum(d*d,axis=-1)
        maximum = max(maximum,float(q.max()))
        squares += float(q.sum())
    return dict(level=level,grids=grids,area=area,samples=grids*area,
                xyz_bitwise=changed==0,mask_bitwise=masks==0,visibility_bitwise=vis==0,
                changed_samples=changed,max_euclidean_delta=maximum**0.5,
                rms_euclidean_delta=(squares/(grids*area))**0.5,
                mask_changed_samples=masks,visibility_changed_samples=vis,
                payload_sha256=[ha.hexdigest(),hb.hexdigest()],
                scope="native XYZ, mask, visibility; vectorized offline comparison")
