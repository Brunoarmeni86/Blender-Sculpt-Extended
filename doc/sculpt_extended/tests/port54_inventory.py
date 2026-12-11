#!/usr/bin/env python3
"""Read-only source comparison after explicitly fetching pinned upstream objects.

Does not check out, merge, build, or modify any tracked file. Output directory
must be outside the source checkout. No assumption of common Git ancestry.
"""
import argparse
import csv
import json
import subprocess
from pathlib import Path

DONOR = "361abc4c6c830cef81088fc4953ddbbe53566430"
BASE = "e13b728c6880d3084d9d57c30031ed5df8b39dee"
TARGET = "cb2693cfa64ec17e028002694d11d864c3442bce"
UPSTREAM = "https://github.com/blender/blender.git"

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--fetch-upstream", action="store_true",
                        help="Fetch the two pinned official commits into this Git object database.")
    args = parser.parse_args()
    repo = args.repo.resolve()
    out = args.out.resolve()

    def git(*args):
        return subprocess.check_output(["git", "-C", str(repo), *args])

    root = Path(git("rev-parse", "--show-toplevel").decode().strip()).resolve()
    if out == root or root in out.parents:
        parser.error("--out must be outside the source checkout")
    if out.exists():
        parser.error("--out must not already exist")
    git("cat-file", "-e", DONOR + "^{commit}")
    for sha in (BASE, TARGET):
        if args.fetch_upstream:
            git("fetch", "--no-tags", "--no-write-fetch-head", UPSTREAM, sha)
        git("cat-file", "-e", sha + "^{commit}")

    def tree(sha):
        result = {}
        for record in git("ls-tree", "-r", "-z", sha).split(b"\0"):
            if not record:
                continue
            meta, path = record.split(b"\t", 1)
            mode, kind, oid = meta.decode("ascii").split()
            result[path.decode("utf-8", "surrogateescape")] = (mode, kind, oid)
        return result

    base, donor, target = map(tree, (BASE, DONOR, TARGET))
    paths = sorted(set(base) | set(donor) | set(target))
    rows = []
    for path in paths:
        a, b, c = base.get(path), donor.get(path), target.get(path)
        if b == a:
            continue
        if b == c:
            status = "same-result"
        elif c == a:
            status = "donor-only"
        elif a is None:
            status = "both-added-differently"
        elif b is None or c is None:
            status = "delete-modify-review"
        else:
            status = "both-changed-review"
        rows.append((path, status, a, b, c))

    out.mkdir(parents=True, exist_ok=False)
    with (out / "port54_inventory.tsv").open("w", encoding="utf-8",
                                           errors="backslashreplace", newline="") as stream:
        writer = csv.writer(stream, delimiter="\t")
        writer.writerow(("path", "classification", "base", "donor", "target"))
        writer.writerows(rows)
    counts = {}
    groups = {}
    for path, status, *_ in rows:
        counts[status] = counts.get(status, 0) + 1
        group = "/".join(path.split("/")[:3])
        groups[group] = groups.get(group, 0) + 1
    summary = {"base": BASE, "donor": DONOR, "target": TARGET,
               "base_ancestor_verified": False, "donor_changes": len(rows),
               "classifications": counts, "groups": groups,
               "note": "Snapshot comparison, not a merge simulation or proof of patch compatibility."}
    check = subprocess.run(["git", "-C", str(repo), "merge-base", "--is-ancestor", BASE, DONOR])
    if check.returncode not in (0, 1):
        raise RuntimeError("Unable to verify donor ancestry")
    summary["base_ancestor_verified"] = check.returncode == 0
    with (out / "port54_summary.json").open("w", encoding="utf-8") as stream:
        json.dump(summary, stream, indent=2)
    print(json.dumps(summary, indent=2))

if __name__ == "__main__":
    main()
