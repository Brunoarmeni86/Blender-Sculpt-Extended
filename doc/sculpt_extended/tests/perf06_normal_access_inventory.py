"""F20-D1a conservative textual census; not a C++ alias/ownership proof."""
import argparse
import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[3]
ACCESS = re.compile(r"\b(?:[A-Za-z_]\w*ccg\w*|ccg|reference)\s*(?:->|\.)\s*normals\b", re.I)
FACADE = re.compile(r"\bnormal_(?:grid|sample|count|storage_identity)_for_read\s*\(")

def inventory(root):
    result = []
    for path in sorted((root / "source/blender").rglob("*")):
        if path.suffix not in {".cc", ".hh", ".h", ".cpp", ".c"}:
            continue
        direct, facade = [], []
        for i, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            if ACCESS.search(line):
                direct.append({"line": i, "text": line.strip()})
            if FACADE.search(line):
                facade.append({"line": i, "text": line.strip()})
        if direct or facade:
            result.append({"path": path.relative_to(root).as_posix(),
                           "direct": direct, "facade": facade})
    return {"authority": 0, "method": "textual candidate census; aliases and indirect writes may be missing",
            "direct_count": sum(len(r["direct"]) for r in result),
            "facade_count": sum(len(r["facade"]) for r in result), "files": result}

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    result = inventory(ROOT)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print("F20 normal census:", result["direct_count"], "direct candidates;",
          result["facade_count"], "facade candidates; authority=0")
