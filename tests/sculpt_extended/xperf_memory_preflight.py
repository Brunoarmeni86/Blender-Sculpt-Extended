"""XP02-A0: logical memory ledger, not measured allocation or admission guarantee."""
import argparse
import json
import unittest

FIXTURES = {25: (39, 7), 50: (27, 8), 100: (39, 8), 150: (24, 9), 300: (34, 9)}
U64_MAX = (1 << 64) - 1


def mul(*values):
    out = 1
    for n in values:
        if n < 0 or n > U64_MAX or (n and out > U64_MAX // n):
            raise OverflowError("unsigned 64-bit product")
        out *= n
    return out


def ledger(grids, side, normals=True, mask=True, mirrors=0, layer_channels=0):
    if grids <= 0 or side <= 0 or mirrors < 0 or layer_channels < 0:
        raise ValueError("invalid layout/count")
    n = mul(grids, side, side)
    pages = (n - 1) // 4096 + 1
    result = {
        "grids": grids, "grid_side": side, "samples": n,
        "ccg_positions": mul(n, 12),
        "ccg_normals": mul(n, 12) if normals else 0,
        "ccg_mask": mul(n, 4) if mask else 0,
        "position_mirrors": mul(n, 12, mirrors),
        "hypothetical_dense_float3_layer_channels": mul(n, 12, layer_channels),
        "dense_sample_bitmap_logical": (n - 1) // 8 + 1,
        "pool_directory": mul(pages, 4),
    }
    result["ccg_bytes"] = sum(result[k] for k in ("ccg_positions", "ccg_normals", "ccg_mask"))
    result["scenario_bytes"] = sum(result[k] for k in ("ccg_bytes", "position_mirrors", "hypothetical_dense_float3_layer_channels", "dense_sample_bitmap_logical"))
    if result["scenario_bytes"] > U64_MAX:
        raise OverflowError("unsigned 64-bit sum")
    return result


def fixture(stage, **kwargs):
    cage, level = FIXTURES[stage]
    return ledger(4 * cage * cage, (1 << (level - 1)) + 1, **kwargs)


class Tests(unittest.TestCase):
    def test_s300(self):
        d = fixture(300, mirrors=1)
        self.assertEqual(d["samples"], 305410576)
        self.assertEqual(d["ccg_bytes"], 8551496128)
        self.assertEqual(d["position_mirrors"], 3664926912)

    def test_optional_channels(self):
        d = ledger(1, 3, normals=False, mask=False)
        self.assertEqual(d["ccg_bytes"], 108)
        self.assertEqual(d["dense_sample_bitmap_logical"], 2)
        self.assertEqual(d["pool_directory"], 4)

    def test_invalid_and_overflow(self):
        for args in ((0, 3), (3, 0), (-1, 2)):
            with self.assertRaises(ValueError):
                ledger(*args)
        with self.assertRaises(OverflowError):
            ledger(U64_MAX, 2)
        with self.assertRaises(OverflowError):
            ledger(U64_MAX // 12, 1)

    def test_scales(self):
        samples = [fixture(s)["samples"] for s in FIXTURES]
        self.assertEqual(samples, sorted(samples))
        for stage, count in zip(FIXTURES, samples):
            self.assertLess(abs(count / 1e6 - stage) / stage, 0.06)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--test", action="store_true")
    parser.add_argument("--mirrors", type=int, default=1)
    parser.add_argument("--layer-channels", type=int, default=0)
    args = parser.parse_args()
    if args.test:
        unittest.main(argv=["xperf_memory_preflight"])
    else:
        print(json.dumps({s: fixture(s, mirrors=args.mirrors, layer_channels=args.layer_channels) for s in FIXTURES}, indent=2))
