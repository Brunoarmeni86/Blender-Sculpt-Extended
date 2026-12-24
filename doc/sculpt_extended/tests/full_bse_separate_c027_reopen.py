# SPDX-License-Identifier: GPL-2.0-or-later
"""Independent process comparison of the saved C027 Object Mode state."""
import argparse
import json
from pathlib import Path
import sys
import bpy
sys.path.insert(0, str(Path(__file__).resolve().parent))
from full_bse_separate_edit_undo_native import snapshot, differences, require

def main():
    p = argparse.ArgumentParser()
    p.add_argument("--expected", type=Path, required=True)
    p.add_argument("--output", type=Path, required=True)
    a = p.parse_args(sys.argv[sys.argv.index("--")+1:])
    require(not a.output.exists(), "new receipt required")
    source = json.loads(a.expected.read_text(encoding="utf-8"))
    require(source["result"] == "PASS_AUTOMATIC_EDIT_MEMFILE", "unqualified predecessor")
    expected = source["persisted_expected"]
    observed = json.loads(json.dumps(snapshot()))
    diff = differences(expected, observed)
    result = dict(result="PASS" if expected == observed else "FAIL",
                  scope="evaluated preview, topology and layer metadata; not raw High payload",
                  differences=diff, observed=observed)
    a.output.write_text(json.dumps(result, indent=2), encoding="utf-8")
    require(result["result"] == "PASS", "reopen mismatch")

if __name__ == "__main__":
    main()
