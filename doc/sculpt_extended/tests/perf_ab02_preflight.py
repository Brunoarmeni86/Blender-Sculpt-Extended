"""Conservative admission estimate, not a measured Blender allocation bound."""
import ctypes
import json
import argparse

class MemoryStatus(ctypes.Structure):
    _fields_ = [("length", ctypes.c_ulong), ("load", ctypes.c_ulong)] + [
        (name, ctypes.c_ulonglong) for name in
        ("total_phys", "avail_phys", "total_page", "avail_page",
         "total_virtual", "avail_virtual", "avail_extended_virtual")]

def assess(corners, level, layers):
    if corners <= 0 or layers <= 0 or level not in (5, 6, 7):
        raise ValueError("invalid workload")
    status = MemoryStatus()
    status.length = ctypes.sizeof(status)
    if not ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status)):
        raise OSError("GlobalMemoryStatusEx failed")
    dense = corners * (2**(level-1)+1)**2 * 12
    # Deliberately conservative heuristic: dense layer payload plus four
    # coordinate-equivalent working arrays, doubled, and 4 GiB headroom.
    required = 2 * dense * (layers + 4) + 4 * 1024**3
    available = min(status.avail_phys, status.avail_page)
    return dict(level=level, corners=corners, layers=layers,
                dense_bytes_per_layer=dense, estimated_required=required,
                available_physical=status.avail_phys,
                available_commit=status.avail_page,
                admitted=available >= required,
                policy="heuristic; not a peak-memory guarantee")

if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--corners", type=int, required=True)
    p.add_argument("--level", type=int, required=True)
    p.add_argument("--layers", type=int, required=True)
    a = p.parse_args()
    result = assess(a.corners, a.level, a.layers)
    print(json.dumps(result, indent=2))
    raise SystemExit(0 if result["admitted"] else 2)
