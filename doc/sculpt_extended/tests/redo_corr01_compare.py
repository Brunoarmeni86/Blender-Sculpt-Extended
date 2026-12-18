"""REDO-CORR01 B3: bounded-memory comparison of native little-endian XYZ dumps.
Run with Python and NumPy: python redo_corr01_compare.py REPORT_DIRECTORY
"""
import argparse
import json
import math
from pathlib import Path
import numpy as np


def compare(root, left, right):
    def load(label):
        p = root / (label + ".json")
        meta = json.loads(p.read_text(encoding="utf-8"))
        if not meta.get("redo_coord_dump_valid"):
            raise ValueError(f"{label}: invalid dump")
        n = int(meta["redo_coord_dump_samples"])
        grids = int(meta["redo_coord_dump_grids"])
        area = int(meta["redo_coord_dump_area"])
        raw = Path(str(p) + ".xyz.f32")
        if min(n, grids, area) <= 0 or n != grids * area or raw.stat().st_size != n * 12:
            raise ValueError(f"{label}: invalid extent")
        return np.memmap(raw, dtype="<f4", mode="r", shape=(grids, area, 3)), grids, area

    a, grids, area = load(left)
    b, g2, a2 = load(right)
    if (grids, area) != (g2, a2):
        raise ValueError("layout mismatch")
    side = math.isqrt(area)
    if side * side != area:
        raise ValueError("non-square grid")
    j = np.arange(area)
    x, y = j % side, j // side
    bx, by = (x == 0) | (x == side - 1), (y == 0) | (y == side - 1)
    categories = {"corner": bx & by, "edge": bx ^ by, "interior": ~(bx | by)}
    regions = dict.fromkeys(categories, 0)
    changed_grids = []
    components = samples = nonfinite = finite_count = max_ulp = 0
    sum_abs = sum_sq = max_abs = 0.0
    for start in range(0, grids, max(1, 262144 // area)):
        stop = min(grids, start + max(1, 262144 // area))
        u, v = a[start:stop], b[start:stop]
        ub, vb = u.view("<u4"), v.view("<u4")
        diff = ub != vb
        changed = diff.any(axis=2)
        components += int(diff.sum())
        samples += int(changed.sum())
        changed_grids.extend((start + np.flatnonzero(changed.any(axis=1))).tolist())
        for name, mask in categories.items():
            regions[name] += int(changed[:, mask].sum())
        finite = np.isfinite(u) & np.isfinite(v)
        nonfinite += int((~finite).sum())
        finite_count += int(finite.sum())
        d = np.abs(u[finite].astype(np.float64) - v[finite].astype(np.float64))
        if d.size:
            max_abs = max(max_abs, float(d.max()))
            sum_abs += float(d.sum())
            sum_sq += float(np.dot(d, d))
            def ordered(bits):
                z = bits.astype(np.int64)
                return np.where(z & 0x80000000, 0x80000000 - (z & 0x7fffffff), 0x80000000 + z)
            ulp = np.abs(ordered(ub[finite]) - ordered(vb[finite]))
            max_ulp = max(max_ulp, int(ulp.max()))
    return dict(left=left, right=right, grids=grids, area=area,
                changed_grids=changed_grids, changed_samples=samples,
                changed_components=components, nonfinite_components=nonfinite,
                finite_components=finite_count, max_abs=max_abs if finite_count else None,
                mean_abs=sum_abs / finite_count if finite_count else None,
                rms=math.sqrt(sum_sq / finite_count) if finite_count else None,
                max_ulp=max_ulp if finite_count else None, changed_by_grid_location=regions,
                bitwise_equal=components == 0, comparable=nonfinite == 0)


def checkpoint_positions(root, label, selected, helper=None):
    """Reproduce native regional T15 hashes from the post-update XYZ dump."""
    p = root / (label + ".json")
    meta = json.loads(p.read_text(encoding="utf-8"))
    grids = int(meta["redo_coord_dump_grids"])
    area = int(meta["redo_coord_dump_area"])
    raw = Path(str(p) + ".xyz.f32")
    if not meta.get("redo_coord_dump_valid") or grids <= 0 or area <= 0 or raw.stat().st_size != grids * area * 12:
        raise ValueError("invalid checkpoint dump")
    if not selected or any(g < 0 or g >= grids for g in selected):
        raise ValueError("invalid checkpoint region")
    if int(meta["redo_coord_dump_samples"]) != grids * area:
        raise ValueError("checkpoint sample count mismatch")
    if helper is not None:
        import subprocess
        payload = " ".join(map(str, sorted(selected)))
        proc = subprocess.run([str(helper.resolve()), str(raw.resolve()), str(grids), str(area)],
                              input=payload, text=True, capture_output=True, check=True)
        hashes = [int(x) for x in proc.stdout.split()]
        if len(hashes) != 2 or any(h < 0 or h >= 1 << 64 for h in hashes):
            raise ValueError("invalid native fingerprint receipt")
        return hashes
    data = np.memmap(raw, dtype=np.uint8, mode="r", shape=(grids, area * 12))
    hashes = [14695981039346656037, 14695981039346656037]
    mask = (1 << 64) - 1
    for g in range(grids):
        k = int(g in selected)
        h = hashes[k]
        for byte in data[g].tobytes():
            h = ((h ^ byte) * 1099511628211) & mask
        hashes[k] = h
    return hashes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--undo-log", type=Path, help="Native stdout containing REDO_GRID_INDEX records")
    parser.add_argument("--hash-helper", type=Path, help="Compiled redo_corr01_hash executable")
    args = parser.parse_args()
    pairs = [("COMMIT_3", "REDO"), ("COMMIT_2", "UNDO"), ("COMMIT_3", "UNDO")]
    result = [compare(args.root, a, b) for a, b in pairs]
    if args.undo_log:
        import re
        log = args.undo_log.read_text(encoding="utf-8", errors="replace")
        groups = []
        current = set()
        for line in log.splitlines():
            match = re.search(r"\[REDO_GRID_INDEX\] grid=(\d+)", line)
            if match:
                index = int(match.group(1))
                if index in current:
                    raise ValueError("duplicate undo grid index")
                current.add(index)
            if "[REDO_GRID_AUDIT] phase=BEFORE_SWAP selected=0" in line:
                groups.append(current)
                current = set()
        if len(groups) != 2 or not all(groups) or current:
            raise ValueError("expected exactly two complete paired restore regions")
        checkpoints = []
        active = None
        for line in log.splitlines():
            match = re.search(r"\[REDO_GRID_AUDIT\] phase=(\w+) selected=([01]) grids=(\d+) positions=(\d+) normals=(\d+) nonfinite_positions=(\d+) nonfinite_normals=(\d+)", line)
            if not match:
                continue
            phase, k, count, pos, norm, badp, badn = match.groups()
            if phase == "BEFORE_SWAP" and k == "0":
                active = {}
                checkpoints.append(active)
            if active is None or (phase, k) in active:
                raise ValueError("invalid checkpoint sequence")
            active[phase, k] = dict(grids=int(count), positions=int(pos), normals=int(norm),
                                    nonfinite_positions=int(badp), nonfinite_normals=int(badn))
        expected = {(phase, k) for phase in ("BEFORE_SWAP", "AFTER_SWAP", "AFTER_TAG") for k in ("0", "1")}
        if len(checkpoints) != 2 or any(set(c) != expected for c in checkpoints):
            raise ValueError("incomplete native checkpoint sequence")
        report = []
        for label, region, native in zip(("UNDO", "REDO"), groups, checkpoints):
            meta = json.loads((args.root / (label + ".json")).read_text(encoding="utf-8"))
            grids = int(meta["redo_coord_dump_grids"])
            if any(g < 0 or g >= grids for g in region):
                raise ValueError("checkpoint region outside layout")
            for phase in ("BEFORE_SWAP", "AFTER_SWAP", "AFTER_TAG"):
                for k, count in (("0", grids - len(region)), ("1", len(region))):
                    item = native[phase, k]
                    if item["grids"] != count or item["nonfinite_positions"] or item["nonfinite_normals"]:
                        raise ValueError("invalid native checkpoint extent or nonfinite data")
            post = checkpoint_positions(args.root, label, region, args.hash_helper)
            report.append(dict(label=label, native={phase: [native[phase, k] for k in ("0", "1")]
                                                   for phase in ("BEFORE_SWAP", "AFTER_SWAP", "AFTER_TAG")},
                               post_update_positions=post,
                               post_update_matches_after_tag=[post[i] == native["AFTER_TAG", str(i)]["positions"]
                                                              for i in range(2)]))
        (args.root / "redo_checkpoint_comparison.json").write_text(
            json.dumps(report, indent=2), encoding="utf-8")
        for row in result:
            selected = groups[1] if row["right"] == "REDO" else groups[0]
            if any(g >= row["grids"] for g in selected):
                raise ValueError("undo grid index outside dump layout")
            changed = set(row["changed_grids"])
            row["undo_region"] = sorted(selected)
            row["changed_inside"] = sorted(changed & selected)
            row["changed_outside"] = sorted(changed - selected)
    (args.root / "redo_numeric_comparison.json").write_text(
        json.dumps(result, indent=2, allow_nan=False), encoding="utf-8")
    for row in result:
        print(row["left"], row["right"], "changed grids", len(row["changed_grids"]),
              "samples", row["changed_samples"], "max abs", row["max_abs"], "RMS", row["rms"])


if __name__ == "__main__":
    main()
