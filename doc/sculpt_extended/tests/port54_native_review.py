#!/usr/bin/env python3
"""Compare pinned trees and generate non-authoritative native merge candidates.

No tracked edits, no checkout switches, no automatic patch application.
The official 5.2.3 tag is a comparison snapshot, not an asserted donor ancestor.
"""
import argparse
import csv
import hashlib
import json
import subprocess
import tempfile
from pathlib import Path

BASE = "e13b728c6880d3084d9d57c30031ed5df8b39dee"
DONOR = "361abc4c6c830cef81088fc4953ddbbe53566430"
TARGET = "cb2693cfa64ec17e028002694d11d864c3442bce"
PATHS = [
    "source/blender/makesdna/DNA_modifier_types.h",
    "source/blender/makesrna/intern/rna_modifier.cc",
    "source/blender/modifiers/intern/MOD_multires.cc",
    "source/blender/blenkernel/BKE_subdiv.hh",
    "source/blender/blenkernel/BKE_subdiv_eval.hh",
    "source/blender/blenkernel/intern/subdiv_eval.cc",
    "source/blender/blenkernel/intern/subdiv_displacement_multires.cc",
    "source/blender/blenkernel/intern/subdiv_ccg.cc",
    "source/blender/blenkernel/intern/multires.cc",
    "source/blender/blenkernel/intern/pbvh.cc",
    "source/blender/draw/intern/draw_pbvh.cc",
    "source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc",
    "source/blender/editors/sculpt_paint/mesh/brushes/smooth.cc",
]
SYMBOLS = ["eval_final_point", "eval_final_points", "eval_limit_points",
           "eval_limit_points_and_derivatives", "eval_displacement_averaged",
           "evaluatePatchesLimit"]

def git(repo, *args):
    return subprocess.check_output(["git", "-C", str(repo), *args])

def tree(repo, ref):
    result = {}
    for entry in git(repo, "ls-tree", "-r", "-z", ref).split(b"\0"):
        if entry:
            meta, path = entry.split(b"\t", 1)
            result[path.decode("utf8", "surrogateescape")] = meta.decode("ascii")
    return result

def classify(a, b, c):
    if b == a:
        return "unchanged-donor"
    if b == c:
        return "same-result"
    if c == a:
        return "donor-only"
    if a is None:
        return "both-added-differently"
    if b is None or c is None:
        return "delete-modify-review"
    return "both-changed-review"

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--donor", type=Path, required=True)
    parser.add_argument("--target", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    a = parser.parse_args()
    donor, target, out = (x.resolve() for x in (a.donor, a.target, a.out))
    for repo in (donor, target):
        root = Path(git(repo, "rev-parse", "--show-toplevel").decode().strip()).resolve()
        if out == root or root in out.parents:
            parser.error("output must be outside source trees")
    if git(target, "rev-parse", "HEAD").decode().strip() != TARGET:
        parser.error("wrong target HEAD")
    if git(target, "status", "--porcelain"):
        parser.error("target must be clean")
    for repo, ref in [(donor, DONOR), (target, BASE), (target, TARGET)]:
        git(repo, "cat-file", "-e", ref + "^{commit}")
    base, old, new = tree(target, BASE), tree(donor, DONOR), tree(target, TARGET)
    out.mkdir(parents=True, exist_ok=False)
    counts = {}
    with (out / "inventory.tsv").open("w", encoding="utf8", errors="backslashreplace", newline="") as f:
        writer = csv.writer(f, delimiter="\t")
        writer.writerow(["path", "classification", "base", "donor", "target"])
        for path in sorted(set(base) | set(old) | set(new)):
            items = (base.get(path), old.get(path), new.get(path))
            category = classify(*items)
            if category == "unchanged-donor":
                continue
            counts[category] = counts.get(category, 0) + 1
            writer.writerow([path, category, *items])
    report = {"base": BASE, "donor": DONOR, "target": TARGET,
              "base_ancestor_verified": False, "snapshot_counts": counts,
              "native_candidates": [], "runtime_qualified": False}
    for path in PATHS:
        item = {"path": path, "classification": classify(base.get(path), old.get(path), new.get(path))}
        if not all(path in t for t in (base, old, new)):
            item["status"] = "missing-path-review"
            report["native_candidates"].append(item)
            continue
        with tempfile.TemporaryDirectory() as tmp:
            d = Path(tmp)
            for name, repo, ref in [("target", target, TARGET), ("base", target, BASE), ("donor", donor, DONOR)]:
                (d / name).write_bytes(git(repo, "show", ref + ":" + path))
            result = subprocess.run(["git", "merge-file", "-p", "--diff3", "-L", "UPSTREAM54",
                                     "-L", "BASE52", "-L", "BSE52",
                                     str(d / "target"), str(d / "base"), str(d / "donor")],
                                    capture_output=True)
            if result.returncode < 0 or result.returncode > 127:
                raise RuntimeError("merge-file error for " + path + ": " + result.stderr.decode(errors="replace"))
            suffix = ".conflicts.txt" if result.returncode else ".candidate.txt"
            candidate = out / "review" / (path + suffix)
            candidate.parent.mkdir(parents=True, exist_ok=True)
            candidate.write_bytes(result.stdout)
            item.update(status="manual-conflict-review" if result.returncode else "text-merge-only",
                        conflict_markers=sum(line.startswith(b"<<<<<<< UPSTREAM54") for line in result.stdout.splitlines()),
                        sha256=hashlib.sha256(result.stdout).hexdigest(),
                        artifact=str(candidate.relative_to(out)))
        report["native_candidates"].append(item)
    with (out / "evaluator_callers.txt").open("wb") as f:
        for symbol in SYMBOLS:
            result = subprocess.run(["git", "-C", str(target), "grep", "-n", "-w", symbol,
                                     TARGET, "--", "source/blender", "intern/opensubdiv"],
                                    capture_output=True)
            if result.returncode not in (0, 1):
                raise RuntimeError("git grep failed for " + symbol)
            f.write(("\n=== " + symbol + " ===\n").encode())
            f.write(result.stdout)
    if git(target, "status", "--porcelain"):
        raise RuntimeError("target unexpectedly changed")
    (out / "port54_native_review.json").write_text(json.dumps(report, indent=2))
    print(json.dumps(report, indent=2))

if __name__ == "__main__":
    main()
