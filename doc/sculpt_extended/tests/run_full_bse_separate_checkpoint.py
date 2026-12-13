# SPDX-License-Identifier: GPL-2.0-or-later
"""E5B: real pre-MemFile checkpoint, prepared pair and no-Undo negative control."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from run_full_bse_separate_pinned_replay import FIXTURES


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("blender", "interior-fixtures", "boundary-fixtures", "output"):
        p.add_argument("--" + name, type=Path, required=True)
    p.add_argument("--expected-binary", required=True)
    args = p.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    exe = args.blender.resolve(strict=True)
    manifest = dict(result="INCOMPLETE", blender_sha256=digest(exe), stages=[])
    def write():
        (out / "results.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    env = {k:v for k,v in os.environ.items()
           if not k.upper().startswith(("BLENDER_MULTIRES_SEPARATE_", "BSE_RC2_"))}
    prefix = "BLENDER_MULTIRES_SEPARATE_"
    for flag in ("PREPARE_V01", "SYNC_V01", "FLUSH_V01", "TRANSFER_V01",
                 "CUMULATIVE_V01", "PREPARED_V01", "CHECKPOINT_V01",
                 "CCG_RETIRE_V01", "PBVH_RETIRE_V01"):
        env[prefix + flag] = "1"
    probe = Path(__file__).with_name("full_bse_separate_checkpoint_native.py")
    try:
        require(manifest["blender_sha256"] == args.expected_binary.lower(), "binary hash")
        for (origin, name), (sha, geometry, region) in FIXTURES.items():
            if origin not in ("interior", "d5"):
                continue
            root = args.interior_fixtures if origin == "interior" else args.boundary_fixtures
            fixture = (root / (name + ".blend")).resolve(strict=True)
            label = "interior_" + name if origin == "interior" else name
            for lane in ("legacy", "direct", "no_undo"):
                stage = dict(stage=label+"_"+lane, result="FAIL", fixture_sha256=sha)
                reject = lane == "no_undo"
                try:
                    require(digest(fixture) == sha, "pinned input")
                    config = out / ("config_" + stage["stage"])
                    config.mkdir()
                    receipt = out / (stage["stage"] + ".json")
                    log = out / (stage["stage"] + ".log")
                    local = dict(env, BLENDER_USER_CONFIG=str(config))
                    local[prefix + ("CARRY_V01" if name.endswith("carry") else "LOW_SOLVE_V01")] = "1"
                    if lane != "legacy":
                        local[prefix + "DIRECT_SUBSET_V01"] = "1"
                    command = [str(exe), "--background", "--factory-startup", "--disable-autoexec",
                        str(fixture), "--python-exit-code", "1", "--python", str(probe),
                        "--", "--output", str(receipt)]
                    if reject:
                        command.append("--reject")
                    with log.open("wb") as stream:
                        rc = subprocess.run(command, env=local, stdout=stream, stderr=subprocess.STDOUT,
                                            timeout=600, check=False).returncode
                    require(rc == 0, "native exit " + str(rc))
                    j = json.loads(receipt.read_text(encoding="utf-8"))
                    require(j == dict(result="PASS", rejected=reject, fixture_sha256=sha,
                                     source_semantic_exact=True), "receipt")
                    lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
                    cp = [l.strip() for l in lines if l.startswith("[BSE_SEPARATE_CHECKPOINT]")]
                    pre = "[BSE_SEPARATE_UNDO] pre_memfile=1 publish=0"
                    prepared = "[BSE_SEPARATE_PREPARED] children=2 corners=16,16 source_exact=1 channels_exact=1 bmesh_exact=1 owner_handoff=1 publish=0"
                    if reject:
                        require(cp == ["[BSE_SEPARATE_CHECKPOINT] result=REFUSED reason=memfile publish=0"]
                                and pre not in lines and prepared not in lines
                                and not any("low_solve_child=" in l or "carry_child=" in l for l in lines),
                                "no-Undo refusal did not precede preparation")
                    else:
                        require(len(cp) == 1 and re.fullmatch(
                            r"\[BSE_SEPARATE_CHECKPOINT\] result=MATCH bytes=[1-9]\d* source_exact=1 graph_idle=1 reacquired=1 publish=0",
                            cp[0]), "native checkpoint witness")
                        require(lines.count(pre) == lines.count(prepared) == 1 and
                                lines.index(pre) < lines.index(cp[0]) < lines.index(prepared),
                                "checkpoint/preparation order")
                        require(sum(l.startswith("[BSE_SEPARATE_PBVH_RETIRE]") for l in lines) == 6 and
                                sum(l.startswith("[BSE_SEPARATE_CCG_RETIRE]") for l in lines) == 6,
                                "private reader witness")
                        require("correction_rollback_step=0 source_exact=1 old_exact=1 children_exact=1 publish=0"
                                in "\n".join(lines), "rollback witness")
                        stage["checkpoint_bytes"] = int(re.search(r"bytes=(\d+)", cp[0])[1])
                    require(digest(fixture) == sha, "input changed")
                    stage["result"] = "PASS"
                except Exception as exc:
                    stage["error"] = str(exc)
                manifest["stages"].append(stage)
                write()
                print(stage["stage"], stage["result"], flush=True)
                require(digest(fixture) == sha, "abort after fixture mutation")
        manifest["result"] = "PASS" if len(manifest["stages"]) == 24 and all(
            s["result"] == "PASS" for s in manifest["stages"]) else "FAIL"
    except Exception as exc:
        manifest.update(result="FAIL", error=str(exc))
    write()
    print("BSE SEP13E5B CHECKPOINT: " + manifest["result"], flush=True)
    return 0 if manifest["result"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
