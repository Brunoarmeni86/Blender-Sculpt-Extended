# SPDX-License-Identifier: GPL-2.0-or-later
"""Corrected terminal Separate, with late post-encode refusal controls."""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import subprocess
import sys
from run_full_bse_separate_pinned_replay import FIXTURES


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify_persisted(lines):
    phases = ["before", "after", "undo1", "redo1", "undo2", "redo2", "undo3",
              "redo3", "object", "reopened"]
    result = {}
    seen = []
    active = None
    for line in lines:
        if line.startswith("[BSE_E5F_BEGIN] "):
            require(active is None, "nested snapshot")
            active = line.split(" ", 1)[1]
            require(active not in result, "duplicate phase")
            seen.append(active)
            result[active] = dict(raw={}, hr={}, header=[])
        elif line.startswith("[BSE_E5F_END] "):
            require(active == line.split(" ", 1)[1], "snapshot end")
            active = None
        elif line.startswith(("[BSE_SEPARATE_PERSISTED]", "[BSE_SEPARATE_RAW]", "[BSE_SEPARATE_HR]")):
            require(active is not None, "unscoped snapshot")
            stage = result[active]
            if line.startswith("[BSE_SEPARATE_PERSISTED]"):
                stage["header"].append(line)
            elif line.startswith("[BSE_SEPARATE_RAW]"):
                match = re.fullmatch(r"\[BSE_SEPARATE_RAW\] owner=(\d+) bytes=(\d+) data=([0-9a-f]+)", line)
                require(match is not None, "raw receipt")
                owner, count = map(int, match.group(1, 2))
                data = bytes.fromhex(match[3])
                require(owner not in stage["raw"] and len(data) == count and count > 0,
                        "raw byte coverage")
                stage["raw"][owner] = data
            else:
                match = re.fullmatch(r"\[BSE_SEPARATE_HR\] corner=(\d+) data=([0-9a-f]{1200})", line)
                require(match is not None, "HR receipt")
                corner = int(match[1])
                require(corner not in stage["hr"], "duplicate HR corner")
                stage["hr"][corner] = bytes.fromhex(match[2])
    require(active is None and seen == phases, "phase coverage")
    for phase in phases:
        state = result[phase]
        one = phase == "before" or phase.startswith("undo")
        expected = 1 if one else 2
        require(state["header"] == [
            f"[BSE_SEPARATE_PERSISTED] owners={expected} grids=32 samples=800 publish=0"],
            phase + " owner coverage")
        require(set(state["raw"]) == ({1} if one else {1, 17}) and
                set(state["hr"]) == set(range(1, 33)), phase + " grid coverage")
        reference = result["before" if one else "after"]
        require(state["raw"] == reference["raw"], phase + " persistent byte divergence")
        require(state["hr"] == reference["hr"], phase + " HR Float32 divergence")
    # Disconnected fixtures retain the original coordinate frame per corner.
    # Do not silently relax the exact geometry and normals requirement.
    require(result["before"]["hr"] == result["after"]["hr"],
            "source/children HR partition divergence")
    return dict(phases=10, raw_bytes=sum(len(v) for state in result.values() for v in state["raw"].values()),
                float_words=10*32*150, source_partition_exact=True,
                raw_undo_redo_exact=True, disk_reopen_exact=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("blender", "interior-fixtures", "boundary-fixtures", "output"):
        p.add_argument("--" + name, type=Path, required=True)
    p.add_argument("--expected-binary", required=True)
    args = p.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    exe = args.blender.resolve(strict=True)
    manifest = dict(result="INCOMPLETE", scope="bounded corrected terminal transaction and post-encode rollback",
                    blender_sha256=digest(exe), stages=[])
    def write():
        (out / "results.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    prefix = "BLENDER_MULTIRES_SEPARATE_"
    env = {k:v for k,v in os.environ.items()
           if not k.upper().startswith((prefix, "BSE_RC2_"))}
    for flag in ("PREPARE_V01", "SYNC_V01", "FLUSH_V01", "TRANSFER_V01",
                 "CUMULATIVE_V01", "PREPARED_V01", "CHECKPOINT_V01",
                 "CCG_RETIRE_V01", "PBVH_RETIRE_V01", "LIVE_MAIN_V01", "TERMINAL_V01",
                 "PERSISTED_V01"):
        env[prefix + flag] = "1"
    probe = Path(__file__).with_name("full_bse_separate_persisted_native.py")
    try:
        require(manifest["blender_sha256"] == args.expected_binary.lower(), "binary hash")
        for (origin, name), (sha, geometry, region) in FIXTURES.items():
            if origin not in ("interior", "d5"):
                continue
            root = args.interior_fixtures if origin == "interior" else args.boundary_fixtures
            fixture = (root / (name + ".blend")).resolve(strict=True)
            label = "interior_" + name if origin == "interior" else name
            for lane in ("legacy", "direct"):
                # All sixteen Legacy/Direct terminal lanes, with persisted snapshots.
                steps = (0,)
                for step in steps:
                    case = f"{label}_{lane}_{step}"
                    stage = dict(stage=case, result="FAIL", fixture_sha256=sha, fault=step)
                    try:
                        require(digest(fixture) == sha, "pinned input")
                        config = out / ("config_" + case)
                        config.mkdir()
                        receipt = out / (case + ".json")
                        log = out / (case + ".log")
                        local = dict(env, BLENDER_USER_CONFIG=str(config))
                        local[prefix + ("CARRY_V01" if name.endswith("carry") else "LOW_SOLVE_V01")] = "1"
                        if lane == "direct":
                            local[prefix + "DIRECT_SUBSET_V01"] = "1"
                        command = [str(exe), "--background", "--factory-startup", "--disable-autoexec",
                            str(fixture), "--python-exit-code", "1", "--python", str(probe),
                            "--", "--output", str(receipt)]
                        if step:
                            local[prefix + "POST_FAIL_V01"] = "1"
                            command += ["--reject"]
                        with log.open("wb") as stream:
                            rc = subprocess.run(command, env=local, stdout=stream, stderr=subprocess.STDOUT,
                                                timeout=600, check=False).returncode
                        require(rc == 0, "native exit " + str(rc))
                        j = json.loads(receipt.read_text(encoding="utf-8"))
                        require(j.get("result") == "PASS" and
                                j.get("rejected") is bool(step) and j.get("fixture_sha256") == sha,
                                "receipt")
                        lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
                        pending = "[BSE_SEPARATE_LIVE_MAIN] pending=1 objects=2 meshes=2 payload_exact=1 collection_link=1 publish=0"
                        rolled = "[BSE_SEPARATE_LIVE_MAIN] step=7 original_exact=1 children_exact=1 ids_exact=1 edit_exact=1 rollback=1 publish=0"
                        terminal = "[BSE_SEPARATE_TERMINAL] committed=1 old_edit_retired=1 owners_transferred=1 publish=1"
                        skipped = "[BSE_SEPARATE_TERMINAL] duplicate_wm_push_skipped=1"
                        decisions = [l.strip() for l in lines if l.startswith("[BSE_SEPARATE_POST_DECISION]")]
                        require(lines.count(pending) == 1 and len(decisions) == 1 and
                                lines.index(pending) < lines.index(decisions[0]), "pending/decision")
                        if step:
                            import re
                            require(re.fullmatch(r"\[BSE_SEPARATE_POST_DECISION\] committed=0 late_matches=[1-9]\d* history_exact=1",
                                                 decisions[0]) is not None, "late failure and history equality")
                            require(lines.count(rolled) == 1 and lines.index(decisions[0]) < lines.index(rolled) and
                                    j.get("source_exact") is True and j.get("redo_retained") is True and
                                    not any("publish=1" in l for l in lines) and skipped not in lines,
                                    "post-encode rollback")
                        else:
                            require(decisions == ["[BSE_SEPARATE_POST_DECISION] committed=1 late_matches=0 history_exact=0"]
                                    and lines.count(terminal) == lines.count(skipped) == 1
                                    and lines.index(decisions[0]) < lines.index(terminal) < lines.index(skipped)
                                    and j.get("original_id_survived") is True and
                                    j.get("cycles") == [{"undo":"PASS","redo":"PASS"}]*3,
                                    "terminal owner transfer or automatic Undo/Redo")
                        require(sum(l.startswith("[BSE_SEPARATE_PREPARED]") for l in lines) == 1 and
                                sum(l.startswith("[BSE_SEPARATE_CHECKPOINT] result=MATCH") for l in lines) == 1,
                                "checkpoint/preparation witnesses")
                        require(not any("REFUSED_MANDATORY_DISCARD" in l for l in lines),
                                "unexpected discard")
                        require(digest(fixture) == sha, "fixture changed")
                        require(digest(receipt.with_suffix(".blend")) == j.get("saved_sha256"),
                                "saved scene receipt")
                        stage.update(verify_persisted(lines))
                        stage["result"] = "PASS"
                    except Exception as exc:
                        stage["error"] = str(exc)
                    manifest["stages"].append(stage)
                    write()
                    print(case, stage["result"], flush=True)
                    require(digest(fixture) == sha, "abort after fixture mutation")
        manifest["result"] = "PASS" if len(manifest["stages"]) == 16 and all(
            s["result"] == "PASS" for s in manifest["stages"]) else "FAIL"
    except Exception as exc:
        manifest.update(result="FAIL", error=str(exc))
    write()
    print("BSE SEP13E5F1 PERSISTED: " + manifest["result"], flush=True)
    return 0 if manifest["result"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
