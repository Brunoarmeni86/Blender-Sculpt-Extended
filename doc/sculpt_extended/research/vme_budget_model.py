#!/usr/bin/env python3
"""VME research capacity model; no native allocations, no performance claim."""
import argparse
import json
import math
import unittest

GIB = 1 << 30

def estimate(base_quads=1536, level=9, tile_cells=32, halo=1, resident_percent=2.0):
    if base_quads <= 0 or not 1 <= level <= 13 or tile_cells <= 0 or halo < 0:
        raise ValueError("invalid layout")
    if not math.isfinite(resident_percent) or not 0 <= resident_percent <= 100:
        raise ValueError("invalid residency")
    side = (1 << (level - 1)) + 1
    cells = side - 1
    grids = base_quads * 4
    samples = grids * side * side
    # Fixed slots: pad edge tiles in small/nondivisible grids.
    axis = (cells + tile_cells - 1) // tile_cells
    tiles = grids * axis * axis
    slot_samples = (tile_cells + 1 + 2 * halo) ** 2
    resident = math.ceil(tiles * resident_percent / 100)
    return dict(level=level, base_quads=base_quads, grids=grids,
                grid_side=side, quads=base_quads * 4 ** level, samples=samples,
                tile_cells=tile_cells, halo=halo, tiles=tiles,
                slot_samples=slot_samples, resident_tiles=resident,
                master_float3_bytes=samples * 12,
                dense_eval_bytes=samples * 28,
                dense_subtotal_bytes=samples * 56,
                tile_full_eval_bytes=tiles * slot_samples * 28,
                resident_eval_bytes=resident * slot_samples * 28,
                metadata_32B_example_bytes=tiles * 32,
                triangle_u32_indices_bytes=base_quads * 4 ** level * 6 * 4,
                signed32_samples_fit=samples <= (1 << 31)-1,
                signed32_xyz_elements_fit=samples * 3 <= (1 << 31)-1,
                production_authority=False)

class TestModel(unittest.TestCase):
    def test_reference(self):
        for level, count in ((7,25958400),(8,102242304),(9,405805056),(10,1616910336),(11,6455040000)):
            self.assertEqual(estimate(level=level)["samples"], count)
        r=estimate()
        self.assertEqual(r["quads"],402653184)
        self.assertEqual(r["tiles"],393216)
        self.assertEqual(r["slot_samples"],1225)
        self.assertEqual(r["resident_tiles"],7865)
        self.assertEqual(r["resident_eval_bytes"],269769500)
    def test_padded_and_zero(self):
        r=estimate(base_quads=1,level=1,tile_cells=32,resident_percent=0)
        self.assertEqual(r["tiles"],4)
        self.assertEqual(r["resident_eval_bytes"],0)
        self.assertEqual(estimate(resident_percent=100)["resident_eval_bytes"],
                         estimate(resident_percent=100)["tile_full_eval_bytes"])
    def test_overflow_and_invalid(self):
        self.assertTrue(estimate(level=10)["signed32_samples_fit"])
        self.assertFalse(estimate(level=10)["signed32_xyz_elements_fit"])
        self.assertFalse(estimate(level=11)["signed32_samples_fit"])
        for kw in (dict(level=0),dict(tile_cells=0),dict(halo=-1),
                   dict(base_quads=0),dict(resident_percent=float("nan")),dict(resident_percent=101)):
            with self.assertRaises(ValueError):
                estimate(**kw)
if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--base-quads",type=int,default=1536)
    p.add_argument("--level",type=int,default=9)
    p.add_argument("--tile-cells",type=int,default=32)
    p.add_argument("--halo",type=int,default=1)
    p.add_argument("--resident-percent",type=float,default=2)
    p.add_argument("--self-test",action="store_true")
    args=p.parse_args()
    if args.self_test:
        unittest.main(argv=[__file__])
    else:
        r=estimate(args.base_quads,args.level,args.tile_cells,args.halo,args.resident_percent)
        r["gib"]={k.removesuffix("_bytes"):round(v/GIB,6) for k,v in r.items() if k.endswith("_bytes")}
        print(json.dumps(r,indent=2))
