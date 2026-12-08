"""Recheck the RC2 axis-aligned float trace without running Blender."""

import argparse
import json
from pathlib import Path

import numpy as np

from rc2_float_replay import audit_log, decode, encode, forward


# Order all finite float32 bit patterns by value, including both signed zeros.
FIRST_FINITE = 0x00800000
LAST_FINITE = 0xff7fffff


def float_at_rank(rank):
    bits = rank ^ 0x80000000 if rank >= 0x80000000 else rank ^ 0xffffffff
    return np.uint32(bits).view(np.float32)


def float_bits(value):
    return int(np.float32(value).view(np.uint32))


def crossing(evaluate, target, increasing):
    """Find adjacent finite inputs bracketing the first output >= target."""
    def input_at(index):
        rank = index if increasing else FIRST_FINITE + LAST_FINITE - index
        return float_at_rank(rank)

    lo, hi = FIRST_FINITE, LAST_FINITE + 1
    while lo < hi:
        mid = (lo + hi) // 2
        if evaluate(input_at(mid)) < target:
            lo = mid + 1
        else:
            hi = mid
    if not FIRST_FINITE < lo <= LAST_FINITE:
        raise ValueError("Target crossing lacks two finite witnesses")
    before, after = input_at(lo - 1), input_at(lo)
    low_value, high_value = evaluate(before), evaluate(after)
    if not low_value < target <= high_value:
        raise ValueError("Target crossing has invalid witnesses")
    return before, after, low_value, high_value


def assess_axis(sample, layers, _radius):
    target = decode(sample["target"])
    stage = decode(sample["stage"])
    basis = np.stack([decode(sample[key]) for key in ("tx", "ty", "tz")])
    base = decode(sample["base"])
    limit = decode(sample["limit"])
    stack = [(entry["active"] == "1", decode(entry["strength"])[0],
              decode(entry["payload"])[2]) for entry in layers]
    weights = [strength for active, strength, _ in stack if active]
    order = [int(entry["index"]) for entry in layers]
    if len(weights) != 1 or not weights[0] or order != sorted(set(order)):
        raise ValueError("Trace must contain one effective active layer and ordered stack data")
    strength = weights[0]
    composed, displacement, position = [row[0] for row in forward(sample, layers, stage[None, :])]
    for key, actual in (("composed", composed), ("displacement", displacement),
                        ("reconstructed", position)):
        if encode(actual) != sample[key].split(","):
            raise ValueError(f"Native replay mismatch in {key}")
    if (encode(position)[:2] != encode(target)[:2]
            or position[2] == target[2] or target[2] == 0
            or np.any(basis[:2, 2]) or not np.array_equal(basis[2], [0, 0, 1])
            or limit[2] != 0
            or not np.isfinite([target[2], base[2],
                                *(s for _, s, _ in stack),
                                *(p for _, _, p in stack)]).all()):
        raise ValueError("Trace is outside the axis-aligned proof scope")

    def scalar_forward(payload, mode, *, verify_fixed=False):
        value = np.float64(base[2]) if mode == "wide_stack" else base[2]
        for active, weight, fixed in stack:
            source = payload if active else fixed
            product = source * weight if mode == "current" else np.float64(source) * weight
            value += product
            if mode != "wide_stack":
                value = np.float32(value)
            if verify_fixed and (not np.isfinite(product) or not np.isfinite(value)):
                raise ValueError("Fixed stack arithmetic is nonfinite")
        return np.float32(value)

    results = {}
    for mode in ("current", "wide_step", "wide_stack"):
        def evaluate(payload):
            return scalar_forward(payload, mode)

        # Overflow at distant inputs preserves the ordering. The fixed terms are finite.
        with np.errstate(over="ignore"):
            scalar_forward(np.float32(0), mode, verify_fixed=True)
            before, after, low_value, high_value = crossing(evaluate, target[2], strength > 0)
        if mode == "current":
            for payload, scalar in ((before, low_value), (after, high_value)):
                witness = stage.copy()
                witness[2] = payload
                _, _, rebuilt = forward(sample, layers, witness[None, :])
                if float_bits(rebuilt[0, 2]) != float_bits(scalar):
                    raise ValueError("Scalar proof disagrees with the full forward replay")
        results[mode] = {
            "reachable_z": float_bits(high_value) == float_bits(target[2]),
            "input_hex": [f"{float_bits(value):08x}" for value in (before, after)],
            "output_hex": [f"{float_bits(value):08x}" for value in (low_value, high_value)],
        }

    correction = np.float32((target[2] - composed[2]) / strength)
    corrected = composed.copy()
    corrected[2] += correction * strength
    transformed = np.zeros(3, dtype=np.float32)
    for axis, vector in enumerate(basis):
        transformed += corrected[axis] * vector
    return {"target_z_hex": f"{float_bits(target[2]):08x}",
            "composition": results,
            "correction_z_hex": f"{float_bits(correction):08x}",
            "corrected_xyz_exact": encode(limit + transformed) == encode(target)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("native", type=Path, help="Native float trace output directory")
    args = parser.parse_args()
    original = json.loads((args.native / "float_trace_review.json").read_bytes())
    def sites(rows):
        return [(row["grid"], row["offset"]) for row in rows]

    summary = {}
    for fixture in ("ordinary", "protected"):
        entry = original[fixture]
        if entry["exit"] != 0 or "error" in entry:
            raise ValueError(f"Incomplete native trace for {fixture}")
        groups = audit_log(args.native / fixture / "stdout.log", 8, assess_sample=assess_axis)
        for group, original_group in zip(groups, entry["commits"], strict=True):
            if (group["untested"] or original_group["untested"]
                    or sites(group["rows"]) != sites(original_group["rows"])
                    or any(row["result"] != "NO_CANDIDATE_WITHIN_RADIUS"
                           for row in original_group["rows"])):
                raise ValueError(f"Native trace coverage mismatch for {fixture}")
            rows = group["rows"]
            group["corrected_xyz_exact"] = sum(row["corrected_xyz_exact"] for row in rows)
            group["reachable_z"] = {
                mode: sum(row["composition"][mode]["reachable_z"] for row in rows)
                for mode in ("current", "wide_step", "wide_stack")
            }
        summary[fixture] = groups
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
