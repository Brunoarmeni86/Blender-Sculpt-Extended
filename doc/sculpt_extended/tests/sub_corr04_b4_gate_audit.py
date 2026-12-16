# SPDX-License-Identifier: GPL-2.0-or-later
"""SUBCORR04-B4: independently audit LOW03 native evidence before correction rebase.

Usage:
 python doc/sculpt_extended/tests/sub_corr04_b4_gate_audit.py --campaign C:/BlenderDev/SUBCORR04_B3_LOW03_...
This audit NEVER qualifies a writable rebase or authorizes publication.
"""
import argparse
import json
from pathlib import Path
import re
import sys


def require(condition, message):
    if not condition:
        raise ValueError(message)


def marker(log, tag):
    matches = re.findall(r"^\[" + re.escape(tag) + r"\] ([^\r\n]*)", log, re.M)
    require(len(matches) == 1, f"{tag}: expected exactly one marker, found {len(matches)}")
    return {key: int(value) for key, value in re.findall(r"(\w+)=(-?\d+)", matches[0])}


def audit_case(folder, transfer):
    log = (folder / ("TRANSFER.log" if transfer else "SOURCE.log")).read_text(
        encoding="utf-8", errors="replace"
    )
    entry = marker(log, "SUBCORR_VERIFY02_ENTRY")
    source = marker(log, "SUBCORR02_LOW03_SOURCE")
    target = marker(log, "SUBCORR02_LOW03_TRANSFER")
    require(entry.get("compensated") == 1, "not a compensated native entry")
    require(entry.get("requested_level") == entry.get("old_level", -100) + 1,
            "unexpected subdivision target")
    require(entry.get("corners", 0) > 0 and entry.get("layers", 0) > 0,
            "empty source")
    require(source.get("valid") == 1 and source.get("snapshots_valid") == 1,
            "source or snapshots invalid")
    require(source.get("samples", 0) > 0 and source.get("expected_low", 0) > 0,
            "no native Low samples")
    require(source.get("bound_low") == source["expected_low"], "Low binding incomplete")
    require(source.get("published") == 0, "source unexpectedly published")
    require(target.get("requested") == int(transfer) and
            target.get("valid") == int(transfer), "transfer state mismatch")
    require(target.get("target_level") == entry["requested_level"],
            "transfer target level mismatch")
    require(target.get("geometry_only") == 1 and target.get("rebase") == 0 and
            target.get("published") == 0, "unqualified correction rebase/publication")
    require("[LOW03_NATIVE_WORKER] original_unchanged=1" in log,
            "missing original preservation witness")
    require("native correction rebase required" in log,
            "missing fail-closed operator refusal")
    return {"entry": entry, "source": source, "transfer": target,
            "status": "DIAGNOSTIC_PASS_NO_REBASE"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--campaign", type=Path, required=True)
    args = parser.parse_args()
    root = args.campaign.resolve(strict=True)
    report = {"schema": "SUBCORR04-B4-GATE-AUDIT-1",
              "native_rebase_qualified": False, "publication_allowed": False,
              "cases": {}, "status": "FAIL"}
    try:
        for fixture in ("CARRY", "NUMERIC"):
            folder = root / fixture
            prior = json.loads((folder / "report.json").read_text(encoding="utf-8"))
            require(prior.get("status") == "DIAGNOSTIC_PASS",
                    f"{fixture}: LOW03 prior report not passing")
            report["cases"][fixture] = {
                name: audit_case(folder, name == "TRANSFER")
                for name in ("SOURCE", "TRANSFER")
            }
        report["status"] = "DIAGNOSTIC_PASS_NO_REBASE"
    except (OSError, ValueError, KeyError, json.JSONDecodeError) as exc:
        report["error"] = str(exc)
    finally:
        out = root / "b4_gate_audit.json"
        out.write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(out)
        print(report["status"])
    return 0 if report["status"] == "DIAGNOSTIC_PASS_NO_REBASE" else 1


if __name__ == "__main__":
    sys.exit(main())
