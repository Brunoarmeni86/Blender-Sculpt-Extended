# SPDX-License-Identifier: GPL-2.0-or-later
"""Fail-closed combined qualification gate for one exact disposable build."""
import argparse
import json
from pathlib import Path
import re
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
    expected = ["_".join(row) for row in operator_matrix_cases()]
    stages = ordinary["stages"]
    require(ordinary.get("scope")=="bse" and ordinary.get("opmatrix") is True and
            ordinary.get("planned_cases")==len(expected) and
            [s["id"] for s in stages]==expected,"exact OPMATRIX coverage")
    require(len(set(expected))==len(expected),"duplicate OPMATRIX identity")
    require(ordinary.get("native_undo_certified") is True and
            ordinary.get("masked_operator_undo_certified") is True,"ordinary history coverage")
    groups=ordinary.get("extension_groups",{})
    require(set(groups)=={"D","E","F"},"missing extension groups")
    for name,count in (("D",23),("E",6),("F",20)):
        require(groups[name]=={"expected":count,"observed":count,"pass":True},
                "extension group "+name)
    require(all(s.get("result")=="PASS" and s.get("crash_files")==[] and
                build_hash_matches(s.get("build_hash"),source) for s in stages),
            "OPMATRIX native stage failure")
    for s in stages:
        if s["id"].startswith("detail_high_"):
            require(s.get("fixture_unchanged") is True and
                    s.get("prepare_build_hash")==s.get("build_hash"),
                    "High-only fixture identity")
    phases=corrected["phases"]
    require(set(phases)==set(PHASES) and corrected.get("prepared_unchanged") is True and
            re.fullmatch(r"[0-9a-f]{64}",corrected.get("prepared_sha256","")) is not None,
            "corrected phase coverage or input identity")
    require(all(row.get("result")=="PASS" and row.get("crash_files")==[] and
                row.get("native",{}).get("phase")==name and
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
