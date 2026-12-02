#!/usr/bin/env python3
"""Read-only lexical inventory. Not a C++ parser or mutation coverage proof."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys

TOKENS = re.compile(
    r"\b(?:CD_MDISPS|CD_GRID_PAINT_MASK|MDisps|GridPaintMask|"
    r"MultiresSculptLayer|MultiresColorGrid|MultiresColorAttribute|MultiresFaceSetGrid|"
    r"sculpt_color_grids|sculpt_color_attributes|sculpt_face_set_grids|sculpt_corner_ids|"
    r"base_deltas|sculpt_layers|polypaint_[A-Za-z0-9_]+|faceset_(?:grid|paint|ensure|clear|resample)[A-Za-z0-9_]*|"
    r"multires_(?:flush|mask_sync|topology_changed|ensure_external|reshape)[A-Za-z0-9_]*|"
    r"multiresModifier_[A-Za-z0-9_]+)\b|"
    r"\.(?:sculpt_face_set|sculpt_mask|hide_poly|hide_vert)\b"
)
WRITE = re.compile(r"(?:\b(?:memcpy|memset|MEM_[A-Za-z0-9_]+|swap|copy_from|finish|lookup_for_write[A-Za-z0-9_]*|fill)\s*\(|(?<![=!<>])=(?!=)|\+=|-=|\+\+|--)")
# Generic accessors are high-recall candidates; named target may be elsewhere.
INDIRECT = re.compile(r"\b(?:lookup_for_write[A-Za-z0-9_]*|positions_for_write|"
                      r"attribute_rename|attribute_remove|attribute_add|"
                      r"tag_any_attribute_changed|tag_positions_changed|"
                      r"BM_mesh_bm_to_me|memfile_undosys_step_decode|"
                      r"foreach_set|color_attribute[A-Za-z0-9_]*)\b")
EXT = {".cc", ".cpp", ".c", ".hh", ".h", ".hpp", ".py"}

def candidates(source):
    for number, line in enumerate(source.splitlines(), 1):
        tokens = sorted(set(TOKENS.findall(line)))
        indirect = sorted(set(INDIRECT.findall(line)))
        if tokens or indirect:
            yield {"line": number, "tokens": tokens, "indirect": indirect, "possible_write": bool(WRITE.search(line)),
                   "text": line.strip()[:240]}

def self_test():
    sample = "MDisps *grid;\ngrid = other;\npolypaint_grid_ensure_master(mmd, 0);\nmesh.lookup_for_write(\".sculpt_mask\");\nCD_MDISPS == type;\n"
    hits = list(candidates(sample))
    assert [h["line"] for h in hits] == [1, 3, 4, 5]
    assert hits[2]["possible_write"] and not hits[3]["possible_write"]
    assert not list(candidates("unrelated_token = 1;"))
    generic = list(candidates("mesh.positions_for_write();\nattribute_remove(owner, name);"))
    assert len(generic) == 2 and generic[0]["indirect"] == ["positions_for_write"]
    print("T12_WRITER_SCAN_SELF_TEST_PASS")

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[3])
    parser.add_argument("--output", type=Path, default=Path("t12_writer_candidates.json"))
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return 0
    root = args.root.resolve()
    raw = subprocess.check_output(["git", "-C", str(root), "ls-files", "-z", "--", "source/blender", "scripts"])
    paths = sorted(p for p in raw.decode("utf-8").split("\0") if p and Path(p).suffix in EXT)
    revision = subprocess.check_output(["git", "-C", str(root), "rev-parse", "HEAD"], text=True).strip()
    inventory = json.loads(Path(__file__).with_name("t12_native_writer_inventory.json").read_text(encoding="utf-8"))
    by_path = {}
    for entry in inventory["entries"]:
        by_path.setdefault(entry["path"], []).append(entry)
    missing, anchor_missing, findings = [], [], []
    for path in paths:
        try:
            source = (root / path).read_text(encoding="utf-8", errors="strict")
        except (OSError, UnicodeError) as error:
            missing.append({"path": path, "error": str(error)})
            continue
        for anchor in by_path.pop(path, []):
            if not re.search(r"\b" + re.escape(anchor["symbol"]) + r"\s*\(", source):
                anchor_missing.append(anchor)
        hits = list(candidates(source))
        if hits:
            findings.append({"path": path, "hits": hits})
    anchor_missing.extend(e for entries in by_path.values() for e in entries)
    report = {"revision": revision, "scanned_files": len(paths) - len(missing),
              "unreadable_files": missing, "missing_anchors": anchor_missing,
              "candidate_files": findings, "coverage_proven": False}
    args.output.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"T12_WRITER_SCAN files={report['scanned_files']} candidate_files={len(findings)} "
          f"hits={sum(len(f['hits']) for f in findings)} missing={len(missing)} "
          f"missing_anchors={len(anchor_missing)} coverage_proven=false")
    return int(bool(missing or anchor_missing))

if __name__ == "__main__":
    sys.exit(main())
