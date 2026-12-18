"""Read-only diagnostic oracles. No tolerance-based qualification."""
import math
import struct

def f32(value):
    return struct.unpack("<f", struct.pack("<f", value))[0]

def mask_hash(values):
    h = 1469598103934665603
    for value in values:
        for byte in struct.pack("<f", value):
            h = ((h ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return str(h)

def validated_mask(raw, summary):
    count = raw["sample_count"]
    values = raw["mask"]
    if type(count) is not int or count <= 0 or count > 1048576 or len(values) != count:
        raise ValueError("incomplete or oversized live mask export")
    if any(type(x) not in (int, float) or not math.isfinite(x) or not 0 <= x <= 1 for x in values):
        raise ValueError("invalid mask sample")
    values = [f32(x) for x in values]
    for key in ("sample_count", "level", "master_level", "mask_hash", "protection_hash",
                "positions_hash", "layer_hash", "face_sets_hash", "colors_hash", "base_color_hash",
                "hidden", "hidden_samples"):
        if raw[key] != summary[key]:
            raise ValueError("EXPORT/SUMMARY mismatch: " + key)
    if mask_hash(values) != raw["mask_hash"]:
        raise ValueError("export samples do not reproduce native byte hash")
    if raw["hidden"] or raw["hidden_samples"]:
        raise ValueError("hidden sample mapping not qualified for this control")
    return values

def inversion_report(before, inverted, restored):
    if not before or len(before) != len(inverted) or len(before) != len(restored):
        raise ValueError("mask sample count mismatch")
    mismatch_first = mismatch_second = changed = 0
    maximum = sum_squared = 0.0
    for a,b,c in zip(before, inverted, restored):
        if any(not math.isfinite(x) or not 0 <= x <= 1 for x in (a,b,c)):
            raise ValueError("invalid mask sample")
        mismatch_first += struct.pack("<f", f32(1.0-a)) != struct.pack("<f", b)
        mismatch_second += struct.pack("<f", f32(1.0-b)) != struct.pack("<f", c)
        changed += struct.pack("<f", a) != struct.pack("<f", c)
        delta = abs(a-c)
        maximum = max(maximum, delta)
        sum_squared += delta*delta
    return {"samples":len(before), "formula_mismatches_first":mismatch_first,
            "formula_mismatches_second":mismatch_second, "changed_after_double":changed,
            "max_abs_residual":maximum, "rms_residual":math.sqrt(sum_squared/len(before)),
            "status":"FLOAT32_FORMULA_MATCH" if not (mismatch_first or mismatch_second) else "FORMULA_MISMATCH"}

def vector_delta(a,b):
    if not a or len(a)!=len(b):
        raise ValueError("normal sample count mismatch")
    maximum = sum_squared = 0.0
    changed = 0
    for x,y in zip(a,b):
        if len(x)!=3 or len(y)!=3 or not all(math.isfinite(v) for v in (*x,*y)):
            raise ValueError("invalid normal vector")
        distance = math.sqrt(sum((i-j)**2 for i,j in zip(x,y)))
        changed += struct.pack("<3f", *x)!=struct.pack("<3f", *y)
        maximum=max(maximum,distance)
        sum_squared+=distance*distance
    return {"samples":len(a),"changed":changed,"max_vector_delta":maximum,
            "rms_vector_delta":math.sqrt(sum_squared/len(a))}
