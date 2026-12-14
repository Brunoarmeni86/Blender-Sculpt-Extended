# SPDX-License-Identifier: GPL-2.0-or-later
"""Fail-closed combined qualification gate for one exact disposable build."""
import argparse
import json
from pathlib import Path
import re
from full_bse_sym01_extended_matrix_native import D_CASES, E_CASES, F_CASES
from run_full_bse_sym01_native import build_hash_matches, operator_matrix_cases
from run_full_bse_sym01_corrected_native import PHASES


def validate(ordinary, corrected, source, binary):
    def require(ok, label):
        if not ok:
            raise ValueError(label)
    require(build_hash_matches(source,source),"full source identity")
    require(isinstance(binary,str) and re.fullmatch(r"[0-9a-f]{64}",binary),"binary identity")
    for report,key in ((ordinary,"binary_sha256"),(corrected,"blender_sha256")):
        require(report.get("result")=="PASS" and report.get(key)==binary and
                report.get("expected_build_hash")==source and
                report.get("binary_unchanged") is True and
                report.get("consistent_build_hash") is True and
                report.get("source_revision_verified") is True,"campaign identity/result")
    matrix = operator_matrix_cases()
    expected = ["_".join(row) for row in matrix]
    stages = ordinary["stages"]
    require(ordinary.get("scope")=="bse" and ordinary.get("opmatrix") is True and
            ordinary.get("planned_cases")==len(expected) and
            [s["id"] for s in stages]==expected,"exact OPMATRIX coverage")
    require(len(set(expected))==len(expected),"duplicate OPMATRIX identity")
    require(ordinary.get("native_undo_certified") is True and
            ordinary.get("masked_operator_undo_certified") is True,"ordinary history coverage")
    groups=ordinary.get("extension_groups",{})
    require(set(groups)=={"D","E","F"},"missing extension groups")
    for name,count in (("D",23),("E",12),("F",20)):
        require(groups[name]=={"expected":count,"observed":count,"pass":True},
                "extension group "+name)
    require(all(s.get("result")=="PASS" and s.get("exit_code")==0 and s.get("crash_files")==[] and
                build_hash_matches(s.get("build_hash"),source) for s in stages),
            "OPMATRIX native stage failure")
    membership = {case: group for group, names in (("D", D_CASES), ("E", E_CASES), ("F", F_CASES))
                  for case in names}
    for (case, _, _), stage in zip(matrix, stages):
        require(stage.get("extension_group")==membership.get(case), "extension lane identity")
        if case in E_CASES:
            require(stage.get("fixture_unchanged") is True and
                    stage.get("prepare_build_hash")==stage.get("build_hash") and
                    stage.get("retained_high_l0_hash_exact") is True and
                    stage.get("original_grid_mask_hash_exact") is True and
                    stage.get("active_high_hash_changed") is (not case.endswith(("_full","_hidden","_zero"))),
                    "High-only fixture identity or channel evidence")
        if case=="standard_undo":
            require(stage.get("standard_history_exact") is True, "standard history lane evidence")
        if case.endswith("_operator_undo"):
            require(stage.get("masked_undo_redo_exact") is True, "masked history lane evidence")
    phases=corrected["phases"]
    require(set(phases)==set(PHASES) and corrected.get("prepared_unchanged") is True and
            re.fullmatch(r"[0-9a-f]{64}",corrected.get("prepared_sha256","")) is not None,
            "corrected phase coverage or input identity")
    require(all(row.get("result")=="PASS" and row.get("returncode")==0 and row.get("crash_files")==[] and
                row.get("native",{}).get("phase")==name and row["native"].get("result")=="PASS" and
                build_hash_matches(row["native"].get("build_hash"),source) and
                (name=="prepare" or row.get("input_unchanged") is True)
                for name,row in phases.items()),"corrected native phase failure")
    require(corrected.get("bounded_corrected_undo_certified") is True and
            corrected.get("bounded_corrected_persistence_certified") is True,
            "corrected bounded history/persistence")
    hashes={s["build_hash"] for s in stages} | {r["native"]["build_hash"] for r in phases.values()}
    require(len(hashes)==1,"cross-campaign native build mismatch")
    return {"result":"PASS","source":source,"binary_sha256":binary,
            "opmatrix_cases":len(expected),"corrected_phases":len(PHASES),
            "bounded_native_fixture_qualification":True,
            "interactive_corrected_publication_certified":False,
            "production_recovery_certified":False}


def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--ordinary",type=Path,required=True)
    ap.add_argument("--corrected",type=Path,required=True)
    ap.add_argument("--source",required=True)
    ap.add_argument("--binary",required=True)
    ap.add_argument("--output",type=Path,required=True)
    args=ap.parse_args()
    try:
        result=validate(json.loads(args.ordinary.read_text(encoding="utf-8")),
                        json.loads(args.corrected.read_text(encoding="utf-8")),
                        args.source,args.binary)
    except Exception as exc:
        result={"result":"FAIL","error":repr(exc),"source":args.source,
                "bounded_native_fixture_qualification":False,
                "interactive_corrected_publication_certified":False}
    args.output.write_text(json.dumps(result,indent=2),encoding="utf-8")
    print(json.dumps(result,indent=2))
    return int(result["result"]!="PASS")


if __name__=="__main__":
    raise SystemExit(main())
