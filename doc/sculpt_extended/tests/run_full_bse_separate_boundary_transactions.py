# SPDX-License-Identifier: GPL-2.0-or-later
"""SEP13E1: qualify actual private child split/rollback for pinned boundary fixtures.

Uses the already compiled D5 executable. Every lane runs the existing native
transaction campaign, checks the exact child and rollback witnesses again,
and preserves original fixture bytes. This is NOT a live Separate test.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

from run_full_bse_separate_pinned_replay import BINARIES, FIXTURES
from run_full_bse_separate_native_campaign import validate_case


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("blender", "interior-fixtures", "boundary-fixtures", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=600)
    parser.add_argument("--ccg-retirement", action="store_true")
    parser.add_argument("--pbvh-retirement", action="store_true")
    parser.add_argument("--prepared-handoff", action="store_true")
    parser.add_argument("--expected-binary",
                        help="SHA256 of a newly built E2 binary (required for retirement lane)")
    args = parser.parse_args()
    require(args.timeout > 0, "positive timeout required")
    require(not args.prepared_handoff or args.pbvh_retirement,
            "prepared pair requires PBVH retirement")
    require(not args.pbvh_retirement or args.ccg_retirement,
            "PBVH retirement requires CCG retirement")
    require(bool(args.expected_binary) == args.ccg_retirement,
            "new binary SHA required only for CCG retirement lane")
    expected_binary = args.expected_binary.lower() if args.ccg_retirement else BINARIES["d5"]
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    blender = args.blender.resolve(strict=True)
    here = Path(__file__).resolve().parent
    manifest = dict(result="INCOMPLETE", scope="private disconnected L3 transactions only",
                    stages=[], blender_sha256=digest(blender),
                    ccg_retirement=args.ccg_retirement,
                    pbvh_retirement=args.pbvh_retirement,
                    prepared_handoff=args.prepared_handoff)
    def write():
        (out / "results.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    env = {k:v for k,v in os.environ.items()
           if not k.upper().startswith(("BLENDER_MULTIRES_SEPARATE_", "BSE_RC2_"))}
    try:
        require(manifest["blender_sha256"] == expected_binary, "pinned executable")
        jobs = []
        for (origin, name), (sha, geometry, region) in FIXTURES.items():
            if origin not in ("interior", "d5"):
                continue
            root = args.interior_fixtures if origin == "interior" else args.boundary_fixtures
            fixture = (root / (name + ".blend")).resolve(strict=True)
            require(digest(fixture) == sha, "pinned input: " + name)
            mode = "carry" if name.endswith("carry") else "numeric"
            label = "interior_" + name if origin == "interior" else name
            jobs.append((label, fixture, sha, mode, region))
        require(len(jobs) == 8, "eight pinned geometry fixtures")
        for label, fixture, sha, mode, region in jobs:
            for direct in (False, True):
                name = label + ("_direct" if direct else "_legacy")
                stage = dict(stage=name, result="FAIL", fixture_sha256=sha,
                             region=region, mode=mode, direct_copy=direct)
                dest = out / name
                try:
                    require(digest(fixture) == sha, "input changed before lane")
                    command = [sys.executable, str(here / "run_full_bse_separate_native_campaign.py"),
                               "--blender", str(blender), "--fixture", str(fixture),
                               "--object", "SeparateSource", "--faces", "0,1,2,3",
                               "--mode", mode, "--output", str(dest),
                               "--timeout", str(args.timeout)]
                    if direct:
                        command.append("--direct-copy")
                    if args.ccg_retirement:
                        command.append("--ccg-retirement")
                    if args.pbvh_retirement:
                        command.append("--pbvh-retirement")
                    if args.prepared_handoff:
                        command.append("--prepared-handoff")
                    with (out / (name + ".log")).open("wb") as stream:
                        rc = subprocess.run(command, env=env, stdout=stream,
                                            stderr=subprocess.STDOUT, check=False,
                                            timeout=8 * (args.timeout + 30) + 60).returncode
                    campaign = read(dest / "campaign.json")
                    require(campaign.get("blender_sha256") == expected_binary and
                            campaign.get("ccg_retirement") is args.ccg_retirement and
                            campaign.get("pbvh_retirement") is args.pbvh_retirement and
                            campaign.get("prepared_handoff") is args.prepared_handoff and
                            campaign.get("fixture_sha256") == sha and
                            campaign.get("mode") == mode and
                            campaign.get("direct_copy") is direct and
                            campaign.get("scope") == "full_isolated_campaign",
                            "campaign provenance")
                    cases = campaign.get("cases", [])
                    require([c.get("case") for c in cases] ==
                            ["success"] + [f"fault_{i}" for i in range(1,8)],
                            "exact eight-case order")
                    passed = 0
                    errors = []
                    for i, case in enumerate(cases):
                        log = (dest / (case["case"] + ".log")).read_text(
                            encoding="utf-8", errors="replace")
                        receipt_path = dest / (case["case"] + ".json")
                        receipt = read(receipt_path) if receipt_path.is_file() else None
                        issues = validate_case(case["exit_code"], receipt, log,
                                               None if i == 0 else i, direct, False, mode,
                                               args.ccg_retirement, args.pbvh_retirement,
                                               args.prepared_handoff)
                        if (issues or case.get("result") != "PASS" or
                                case.get("input_unchanged") is not True):
                            errors.append(dict(case=case["case"], errors=issues or case.get("errors", [])))
                        else:
                            passed += 1
                    stage.update(passed=passed, cases=len(cases), failures=errors)
                    require(digest(fixture) == sha, "input changed after lane")
                    require(rc == 0 and campaign.get("result") == "PASS" and
                            passed == 8, "native transaction or rollback failure")
                    stage["result"] = "PASS"
                except Exception as exc:
                    stage["error"] = str(exc)
                manifest["stages"].append(stage)
                write()
                print(name + ": " + stage["result"], flush=True)
                require(digest(fixture) == sha, "input changed; abort further lanes")
        manifest["result"] = "PASS" if len(manifest["stages"]) == 16 and all(
            s["result"] == "PASS" and s.get("passed") == 8
            for s in manifest["stages"]) else "FAIL"
    except Exception as exc:
        manifest.update(result="FAIL", error=str(exc))
    write()
    label = ("SEP13E5A PREPARED PAIR HANDOFF" if args.prepared_handoff else
             "SEP13E3 PRIVATE PBVH RETIREMENT" if args.pbvh_retirement else
             "SEP13E2 PRIVATE CCG RETIREMENT" if args.ccg_retirement else
             "SEP13E1 PRIVATE BOUNDARY TRANSACTIONS")
    print("BSE " + label + ": " + manifest["result"], flush=True)
    return 0 if manifest["result"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
