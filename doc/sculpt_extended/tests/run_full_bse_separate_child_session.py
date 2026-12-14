# SPDX-License-Identifier: GPL-2.0-or-later
"""E5F2B: pin saved children and compare actual Sculpt words to E5F1 persisted oracle."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from run_full_bse_separate_pinned_replay import FIXTURES
from run_full_bse_separate_child_object import SAVED
from run_full_bse_separate_session_lifetime import verify


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def reference(log):
    text = log.read_text(encoding="utf-8", errors="replace")
    require(text.count("[BSE_E5F_BEGIN] after") == 1 and
            text.count("[BSE_E5F_END] after") == 1, "persisted reference phase")
    block = text.split("[BSE_E5F_BEGIN] after", 1)[1].split("[BSE_E5F_END] after", 1)[0]
    rows = re.findall(r"^\[BSE_SEPARATE_HR\] corner=(\d+) data=([0-9a-f]{1200})$", block, re.M)
    require(len(rows) == 32 and {int(k) for k,v in rows} == set(range(1,33)), "reference coverage")
    return {int(k):v for k,v in rows}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("blender", "saved-fixtures", "output"):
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
    env.update(BLENDER_MULTIRES_SEPARATE_SESSION_V01="1",
               BLENDER_MULTIRES_SEPARATE_CHILD_SESSION_V01="1", BSE_RC2_CORRECTED_EVAL="1")
    probe = Path(__file__).with_name("full_bse_separate_child_session_native.py")
    try:
        require(manifest["blender_sha256"] == args.expected_binary.lower(), "binary hash")
        for (origin,name), (_,_,region) in FIXTURES.items():
            if origin not in ("interior","d5"):
                continue
            label = "interior_" + name if origin == "interior" else name
            for lane in ("legacy","direct"):
                case = f"{label}_{lane}_0"
                stage = dict(stage=case, result="FAIL", fixture_sha256=SAVED[label])
                try:
                    fixture = (args.saved_fixtures / (case + ".blend")).resolve(strict=True)
                    require(digest(fixture) == SAVED[label], "pinned saved scene")
                    ref_log = args.saved_fixtures / (case + ".log")
                    ref_hash = digest(ref_log)
                    ref = reference(ref_log)
                    config = out / ("config_" + case)
                    config.mkdir()
                    receipt = out / (case + ".json")
                    log = out / (case + ".log")
                    with log.open("wb") as stream:
                        rc = subprocess.run([str(exe), "--background", "--factory-startup",
                            "--disable-autoexec", str(fixture), "--python-exit-code", "1",
                            "--python", str(probe), "--", "--output", str(receipt)],
                            stdout=stream, stderr=subprocess.STDOUT, timeout=600, check=False,
                            env=dict(env, BLENDER_USER_CONFIG=str(config),
                                BLENDER_MULTIRES_SEPARATE_SESSION_REGION=str(region))).returncode
                    require(rc == 0, "native exit " + str(rc))
                    j = json.loads(receipt.read_text(encoding="utf-8"))
                    require(j.get("result") == "PASS" and j.get("fixture_sha256") == SAVED[label]
                            and j.get("source_snapshot_exact") is True
                            and len(j["children"]) == 2, "receipt")
                    text = log.read_text(encoding="utf-8", errors="replace")
                    require("phase=REFUSED" not in text and "REFUSED_MANDATORY_DISCARD" not in text,
                            "reader refusal")
                    covered, generations, ready = [], set(), 0
                    for row in j["children"]:
                        ids = row["ids"]
                        require(len(ids) == len(set(ids)) == 16 and row["owner"] == min(ids)
                                and row["cycles"] == 3, "child identity")
                        covered.extend(ids)
                        start = "BSE_CHILD_BEGIN " + str(row["owner"])
                        end = "BSE_CHILD_END " + str(row["owner"])
                        require(text.count(start) == text.count(end) == 1, "child phase")
                        block = text.split(start,1)[1].split(end,1)[0]
                        v = verify(block, region, 1 if name.endswith("carry") else 0,
                                   samples=400, records=1)
                        # E5F1 interleaves position/normal per sample;
                        # live witness emits all positions then all normals.
                        positions, normals = [], []
                        for k in ids:
                            for i in range(25):
                                word = ref[k][i*48:(i+1)*48]
                                positions.append(word[:24])
                                normals.append(word[24:])
                        expected = "".join(positions + normals)
                        words = re.findall(r"^\[BSE_SEPARATE_SESSION_WORDS\] ([0-9a-f]+)$", block, re.M)
                        require(len(words) == v["ready"] and all(w == expected for w in words),
                                "actual child CCG differs from persisted corner reference")
                        pairs = re.findall(r"phase=READY ccg=(\d+) pbvh=(\d+) samples=400",block)
                        for pair in pairs:
                            for generation in pair:
                                require(generation not in generations, "generation reused across children")
                                generations.add(generation)
                        ready += v["ready"]
                    require(sorted(covered) == list(range(1,33)), "child partition")
                    require(digest(fixture) == SAVED[label] and digest(ref_log) == ref_hash,
                            "input changed")
                    stage.update(result="PASS", ready=ready, children=2, cycles=6,
                                 persisted_exact=True, reference_log_sha256=ref_hash)
                except Exception as exc:
                    stage["error"] = str(exc)
                manifest["stages"].append(stage)
                write()
                print(case,stage["result"],flush=True)
        manifest["result"] = "PASS" if len(manifest["stages"]) == 16 and all(
            s["result"] == "PASS" for s in manifest["stages"]) else "FAIL"
    except Exception as exc:
        manifest.update(result="FAIL",error=str(exc))
    write()
    print("BSE SEP13E5F2B CHILD SESSION: " + manifest["result"],flush=True)
    return 0 if manifest["result"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
