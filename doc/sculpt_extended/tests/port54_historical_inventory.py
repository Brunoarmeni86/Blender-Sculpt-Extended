#!/usr/bin/env python3
"""Read-only historical coverage inventory; no automatic migration or admission."""
import argparse
import collections
import json
import subprocess
from pathlib import Path

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--repo", type=Path, required=True)
    p.add_argument("--pins", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    repo = a.repo.resolve()
    out = a.out.resolve()
    def git(*args):
        return subprocess.check_output(["git", "-C", str(repo), *args])
    root = Path(git("rev-parse", "--show-toplevel").decode().strip()).resolve()
    if out == root or root in out.parents:
        p.error("Output must be outside source checkout")
    pins = json.loads(a.pins.read_text(encoding="utf-8"))
    donor = pins["donor"]
    refs = [(r["ref"], r["sha"], "branch") for r in pins["branches"]]
    tags = git("for-each-ref", "--format=%(refname)", "refs/tags").decode().splitlines()
    for tag in tags:
        sha = git("rev-parse", tag + "^{}").decode().strip()
        if git("cat-file", "-t", sha).strip() == b"commit":
            refs.append((tag, sha, "tag"))
    out.mkdir(parents=True, exist_ok=False)
    def tree(sha):
        files = {}
        for record in git("ls-tree", "-r", "-z", sha).split(b"\0"):
            if not record:
                continue
            meta, path = record.split(b"\t", 1)
            files[path.decode("utf8", "surrogateescape")] = meta.decode("ascii")
        return files
    donor_tree = tree(donor)
    summaries = []
    errors = []
    with (out / "historical_paths.jsonl").open("w", encoding="utf-8") as f:
        for name, sha, kind in refs:
            if name == "audit/port54-00":
                summaries.append({"ref": name, "sha": sha, "status": "migration-scaffolding-excluded"})
                continue
            try:
                git("cat-file", "-e", sha + "^{commit}")
                merges = git("merge-base", "--all", donor, sha).decode().splitlines()
                if len(merges) != 1:
                    raise RuntimeError("Expected one common ancestor, found " + str(len(merges)))
                base = merges[0]
                bt = tree(base)
                st = tree(sha)
                counts = collections.Counter()
                for path in sorted(set(st) | set(donor_tree)):
                    old, current, other = bt.get(path), donor_tree.get(path), st.get(path)
                    if current == other:
                        continue
                    if other == old:
                        classification = "historical-or-donor-only-review"
                    elif current == old:
                        classification = "branch-only-change"
                    else:
                        classification = "diverged-change"
                    counts[classification] += 1
                    f.write(json.dumps({"ref": name, "kind": kind, "sha": sha,
                                        "merge_base": base, "path": path,
                                        "base": old, "donor": current, "historical": other,
                                        "classification": classification}) + "\n")
                summaries.append({"ref": name, "kind": kind, "sha": sha,
                                  "merge_base": base, "counts": dict(counts)})
            except (subprocess.CalledProcessError, RuntimeError) as exc:
                errors.append({"ref": name, "sha": sha, "error": str(exc)})
    report = {"donor": donor, "target": pins["target"], "branch_pins": len(pins["branches"]),
              "tag_refs_seen": len(tags), "references": summaries, "errors": errors,
              "note": "Snapshot differences, including older versions and upstream drift. Not authored feature counts. Identical current paths and transient historical commits are not exhaustively audited. Requires functional reconciliation."}
    (out / "historical_summary.json").write_text(json.dumps(report, indent=2), encoding="utf8")
    print(json.dumps({"reference_records": len(summaries), "errors": errors}, indent=2))
    if errors:
        raise SystemExit(1)

if __name__ == "__main__":
    main()
