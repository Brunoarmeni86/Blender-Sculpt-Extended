# SPDX-License-Identifier: GPL-2.0-or-later
"""SEP13E4: pin eight fixtures and require actual idle SculptSession retirement/rebuild."""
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


def verify(log, region, axis, samples=800, records=2):
    lines = log.splitlines()
    require(not any(l.startswith("[BSE_SEPARATE_SESSION] phase=REFUSED") for l in lines),
            "native session refusal")
    ready = re.compile(r"\[BSE_SEPARATE_SESSION\] phase=READY ccg=([1-9]\d*) pbvh=([1-9]\d*) samples=" + str(samples) + r" publish=0")
    retired = re.compile(r"\[BSE_SEPARATE_SESSION\] phase=PBVH_RETIRED ccg=([1-9]\d*) pbvh=([1-9]\d*) publish=0")
    words_prefix = "[BSE_SEPARATE_SESSION_WORDS] "
    oracle_prefix = "[BSE_SEPARATE_SESSION_ORACLE]"
    aliases = 1 if region == 1 else 4 if region == 4 else 2
    oracle = (f"{oracle_prefix} result=MATCH region={region} samples={samples} "
              f"positions_diff=0 normals_diff=0 axis_changed={axis} "
              f"low_changed={records*aliases} axis_outside=0 targets=1 publish=0")
    oracle_rows = [line for line in lines if line.startswith(oracle_prefix)]
    require(oracle_rows and all(line == oracle for line in oracle_rows),
            "independent corrected CCG oracle failed")
    reference = None
    ids = set()
    last = None
    count = 0
    for phase in ("ENTER", "1", "2", "3", "EXIT"):
        start, end = "BSE_SESSION_BEGIN " + phase, "BSE_SESSION_END " + phase
        require(lines.count(start) == lines.count(end) == 1, "phase markers " + phase)
        a, b = lines.index(start), lines.index(end)
        require(a < b, "phase order")
        block = lines[a+1:b]
        if phase == "EXIT":
            continue
        builds = []
        for i, line in enumerate(block):
            match = ready.fullmatch(line)
            if not match:
                continue
            pair = tuple(map(int, match.groups()))
            require(i+1 < len(block) and block[i+1].startswith(words_prefix), "missing native words")
            words = block[i+1][len(words_prefix):]
            require(re.fullmatch(rf"[0-9a-f]{{{samples*6*8}}}", words) is not None, "invalid native words")
            if reference is None:
                reference = words
            require(words == reference, "positions or normals differ")
            builds.append(pair)
            count += 1
        require(builds, "no actual rebuilt session in " + phase)
        require(block.count(oracle) >= len(builds), "missing reference for rebuilt session " + phase)
        if last is not None:
            marker = f"[BSE_SEPARATE_SESSION] phase=PBVH_RETIRED ccg={last[0]} pbvh={last[1]} publish=0"
            dead = f"[AUDIT12_CCG_LIFETIME] phase=RETIRE generation={last[0]}"
            require(block.count(marker) == 1 and block.count(dead) == 1
                    and block.index(marker) < block.index(dead),
                    "old PBVH/CCG retirement order " + phase)
            first_ready = next(i for i, line in enumerate(block) if ready.fullmatch(line))
            require(block.index(dead) < first_ready, "old CCG not retired before rebuild " + phase)
            require(builds[-1][0] != last[0] and builds[-1][1] != last[1],
                    "old session reused " + phase)
        for pair in builds:
            require(pair[0] != pair[1], "generation collision")
        final = builds[-1]
        require(not (set(final) & ids), "repeated final generation")
        ids.update(final)
        last = final
    return dict(ready=count, cycles=3, exact_words=samples*6,
                geometry_sha256=hashlib.sha256(bytes.fromhex(reference)).hexdigest())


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
    env.update(BLENDER_MULTIRES_SEPARATE_SESSION_V01="1", BSE_RC2_CORRECTED_EVAL="1")
    probe = Path(__file__).with_name("full_bse_separate_session_lifetime.py")
    try:
        require(manifest["blender_sha256"] == args.expected_binary.lower(), "binary hash")
        for (origin, name), (sha, geometry, region) in FIXTURES.items():
            if origin not in ("interior", "d5"):
                continue
            root = args.interior_fixtures if origin == "interior" else args.boundary_fixtures
            fixture = (root / (name + ".blend")).resolve(strict=True)
            label = "interior_" + name if origin == "interior" else name
            stage = dict(stage=label, result="FAIL", fixture_sha256=sha)
            try:
                require(digest(fixture) == sha, "pinned input")
                config = out / ("config_" + label)
                config.mkdir()
                receipt = out / (label + ".json")
                log = out / (label + ".log")
                with log.open("wb") as stream:
                    code = subprocess.run([str(exe), "--background", "--factory-startup",
                        "--disable-autoexec", str(fixture), "--python-exit-code", "1",
                        "--python", str(probe), "--", "--output", str(receipt)],
                        stdout=stream, stderr=subprocess.STDOUT, timeout=600, check=False,
                        env=dict(env, BLENDER_USER_CONFIG=str(config),
                                 BLENDER_MULTIRES_SEPARATE_SESSION_REGION=str(region))).returncode
                require(code == 0, "native exit " + str(code))
                j = json.loads(receipt.read_text(encoding="utf-8"))
                require(j == dict(result="PASS", cycles=3, fixture_sha256=sha,
                                  source_snapshot_exact=True) and digest(fixture) == sha, "receipt")
                stage.update(verify(log.read_text(encoding="utf-8", errors="replace"),
                                    region, 2 if name.endswith("carry") else 0))
                stage["result"] = "PASS"
            except Exception as exc:
                stage["error"] = str(exc)
            manifest["stages"].append(stage)
            write()
            print(label, stage["result"], flush=True)
        manifest["result"] = "PASS" if len(manifest["stages"]) == 8 and all(
            s["result"] == "PASS" for s in manifest["stages"]) else "FAIL"
    except Exception as exc:
        manifest.update(result="FAIL", error=str(exc))
    write()
    print("BSE SEP13E4 SESSION LIFETIME: " + manifest["result"], flush=True)
    return 0 if manifest["result"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
