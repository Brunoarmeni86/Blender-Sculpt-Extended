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


REFERENCE_LOG_SHA256 = {
    "edge_carry_direct_0": "f44b178bad9ac928a18b5de1e33063f5b5222fef6f268124d0872437e6e6c9f0",
    "edge_carry_legacy_0": "ecb5100f01039be654b68038aa03c45960394ebbbf992e934e9112a7cea83e79",
    "edge_numeric_direct_0": "fd8110843d7bfb40f4f1f1579073bcc4d1a26f3810866cf5ed8ee877b54f6037",
    "edge_numeric_legacy_0": "f9075602c7c51842dd72b158b0477c499a904e0f245f363bea7c90761b233315",
    "interior_carry_direct_0": "23146a1389c4ac18883fb7a0b86f62defa835ebc1e4a9f9aa3908cc2e891f7f4",
    "interior_carry_legacy_0": "c4a042bae20300293f3054cb85c49fe6d0be3f5c9b7ab1ab87d86fcf2cdc0439",
    "interior_numeric_direct_0": "72456064647cdc5e39064fa085c04a3034126d432494aa4b94ea79d317ea7285",
    "interior_numeric_legacy_0": "680769fe65593b6f9a60cbe574267f34e88028c6b2e89ce9a308e173ff9649b6",
    "seam_carry_direct_0": "b726c59d7cfc9655b238453c5c2e30b10efc68c750a0d5a11b8f5e1df818a83d",
    "seam_carry_legacy_0": "70e65411b8960f0225986dd3b7102cb53322d8e7bf2a556607d3f67dd074b6d3",
    "seam_numeric_direct_0": "307263fc4f9835ba6c1c54bea7106f74694a20efb294559813b8e8b1f17dff8f",
    "seam_numeric_legacy_0": "f03c5ad39747078feaa30369aca0526f675476a84ce14aa628f12203c3f7b646",
    "vertex_carry_direct_0": "62863d91ea17c39e19b7469ae663d941e3f3695858eb326aea74c6a8874c3eff",
    "vertex_carry_legacy_0": "8c04426dcb183f8b2316c7f5aa7db42e03ac3a9abd53a405a4dacbca7f09ec32",
    "vertex_numeric_direct_0": "0ef1f24bffae0ef5cd8c0e2deb4e09b1c0591f85110933280f7bf4a126702e7d",
    "vertex_numeric_legacy_0": "e68c2ab51b3db32868a726d7637edb85050d9c53ac73129ec26b54868121defc",
}


def child_block(text, owner):
    lines = text.splitlines()
    start, end = f"BSE_CHILD_BEGIN {owner}", f"BSE_CHILD_END {owner}"
    require(lines.count(start) == lines.count(end) == 1, "child phase")
    a, b = lines.index(start), lines.index(end)
    require(a < b, "child phase order")
    block = lines[a+1:b]
    require(not any(l.startswith(("BSE_CHILD_BEGIN ", "BSE_CHILD_END ")) for l in block),
            "nested child phase")
    return "\n".join(block)


def verify_stage_words(block, expected, ready):
    # Compare each ordered pre/post/actual triple, never accept a position-only
    # result or a tolerance-based normal comparison.
    rows = re.findall(r"^\[BSE_SEPARATE_SESSION_(PRE_WORDS|POST_WORDS|WORDS)\] ([0-9a-f]{19200})$", block, re.M)
    require(len(rows) == 3*ready, "stage word coverage")
    for i in range(0, len(rows), 3):
        (a, pre), (b, post), (c, actual) = rows[i:i+3]
        require((a,b,c) == ("PRE_WORDS","POST_WORDS","WORDS"), "stage order")
        require(pre == expected, "pre-PBVH reference differs from E5F1")
        require(post[:9600] == pre[:9600], "normal update changed position bits")
        require(actual == post, "post-PBVH actual differs from independently updated reference")
    return sum(pre[i:i+8] != post[i:i+8] for i in range(9600,19200,8))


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
                    require(ref_hash == REFERENCE_LOG_SHA256[case], "pinned reference log")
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
                    covered, generations, ready, normal_updates = [], set(), 0, 0
                    for row in j["children"]:
                        ids = row["ids"]
                        require(len(ids) == len(set(ids)) == 16 and row["owner"] == min(ids)
                                and row["cycles"] == 3, "child identity")
                        covered.extend(ids)
                        block = child_block(text, row["owner"])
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
                        normal_updates += verify_stage_words(block, expected, v["ready"])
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
                                 persisted_exact=True, post_normal_exact=True,
                                 normal_words_updated=normal_updates, reference_log_sha256=ref_hash)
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
