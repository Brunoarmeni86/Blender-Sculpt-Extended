# SPDX-License-Identifier: GPL-2.0-or-later
"""E5F2A: actual corrected Object evaluator on the E5F1 pinned saved children."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from run_full_bse_separate_pinned_replay import FIXTURES

# Exact saved E5F1 child scenes. Legacy and Direct were byte-identical.
SAVED = {
    "interior_numeric": "83c5f21f19da18b0678cf83545a0c27d595ecc37cfbb4bdd39738145e1c772b9",
    "interior_carry": "85be370430acb5b08635f5907071cbe63158dca43ac739044261edf460d66ccb",
    "seam_numeric": "b34bf141abfc026f0e34f49363f2b4fbdf33b5ce59fbf2c511c7e29d455e48ec",
    "seam_carry": "afa20cca9e501e1403f54d95e69ee10fac46f319f433bdab92b07ae32f74a8b2",
    "edge_numeric": "fb740f891d8486704b42e08e1035fd1232c1c503ae96921c3a3de7085e820083",
    "edge_carry": "33e2ede59bd9c9418b21211a0b7bef075a6934a88eb43ad6f7e1f60600b786e6",
    "vertex_numeric": "67fa8d2b293b5edd12daacef5840553bf5b361dfa36b0a9eb0dfa715cb43630c",
    "vertex_carry": "de727a33dc6dfd548658928289991adde742c40ac7feb09c21670f37b04402f9",
}


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("blender", "interior-fixtures", "boundary-fixtures", "saved-fixtures", "output"):
        p.add_argument("--" + name, type=Path, required=True)
    p.add_argument("--expected-binary", required=True)
    args = p.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    exe = args.blender.resolve(strict=True)
    manifest = dict(result="INCOMPLETE", blender_sha256=digest(exe), stages=[])
    def write():
        (out / "results.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    prefix = "BLENDER_MULTIRES_SEPARATE_"
    env = {k:v for k,v in os.environ.items()
           if not k.upper().startswith((prefix, "BSE_RC2_"))}
    probe = Path(__file__).with_name("full_bse_separate_child_object_native.py")
    try:
        require(manifest["blender_sha256"] == args.expected_binary.lower(), "binary hash")
        for (origin, name), (sha, geometry, region) in FIXTURES.items():
            if origin not in ("interior", "d5"):
                continue
            root = args.interior_fixtures if origin == "interior" else args.boundary_fixtures
            fixture = (root / (name + ".blend")).resolve(strict=True)
            label = "interior_" + name if origin == "interior" else name
            for lane in ("legacy", "direct"):
                case = f"{label}_{lane}_0"
                child = (args.saved_fixtures / (case + ".blend")).resolve(strict=True)
                stage = dict(stage=case, result="FAIL", source_sha256=sha, child_sha256=SAVED[label])
                try:
                    require(digest(fixture) == sha and digest(child) == SAVED[label], "pinned input")
                    config = out / ("config_" + case)
                    config.mkdir()
                    receipt = out / (case + ".json")
                    log = out / (case + ".log")
                    local = dict(env, BLENDER_USER_CONFIG=str(config))
                    local[prefix + "MESH_EVAL_V01"] = str(region)
                    local[prefix + "CHILD_MESH_V01"] = "1"
                    command = [str(exe), "--background", "--factory-startup", "--disable-autoexec",
                        str(fixture), "--python-exit-code", "1", "--python", str(probe),
                        "--", "--child", str(child), "--output", str(receipt),
                        "--source-sha", sha, "--child-sha", SAVED[label], "--geometry-sha", geometry]
                    with log.open("wb") as stream:
                        rc = subprocess.run(command, env=local, stdout=stream, stderr=subprocess.STDOUT,
                                            timeout=600, check=False).returncode
                    require(rc == 0, "native exit " + str(rc))
                    j = json.loads(receipt.read_text(encoding="utf-8"))
                    require(j == dict(result="PASS", source_sha256=sha, child_sha256=SAVED[label],
                        vertices=578, faces=512, children=2, source_geometry_sha256=geometry,
                        repeated_exact=True, positions_exact=True, oriented_faces_exact=True), "receipt")
                    lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
                    markers = [l.strip() for l in lines if l.startswith("[BSE_SEPARATE_CHILD_MESH]")]
                    axis = 1 if name.endswith("carry") else 0
                    pattern = (rf"\[BSE_SEPARATE_CHILD_MESH\] region={region} vertices=289 faces=256 "
                               rf"grids=16 low=1 axis={axis} max_surface_error=([0-9.eE+\-]+) publish=0")
                    require(len(markers) >= 4, "actual child evaluator coverage")
                    errors = []
                    for line in markers:
                        match = re.fullmatch(pattern, line)
                        require(match is not None, "native child layout")
                        err = float(match[1])
                        require(0 <= err <= 1e-5, "Object/CCG surface error")
                        errors.append(err)
                    require(not any("[BSE_SEPARATE_MESH_EVAL] result=REFUSED" in l for l in lines),
                            "unexpected evaluator refusal")
                    require(digest(fixture) == sha and digest(child) == SAVED[label], "input changed")
                    stage.update(result="PASS", child_evaluations=len(markers),
                                 max_surface_error=max(errors), positions_exact=True, oriented_faces_exact=True)
                except Exception as exc:
                    stage["error"] = str(exc)
                manifest["stages"].append(stage)
                write()
                print(case, stage["result"], flush=True)
                require(digest(fixture) == sha and digest(child) == SAVED[label], "abort after input mutation")
        manifest["result"] = "PASS" if len(manifest["stages"]) == 16 and all(
            s["result"] == "PASS" for s in manifest["stages"]) else "FAIL"
    except Exception as exc:
        manifest.update(result="FAIL", error=str(exc))
    write()
    print("BSE SEP13E5F2A CHILD OBJECT: " + manifest["result"], flush=True)
    return 0 if manifest["result"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
