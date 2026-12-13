# SPDX-License-Identifier: GPL-2.0-or-later
"""SEP13D6: cross-replay exact prior fixtures on D4 and D5; never rebaseline a failure."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys


BINARIES = {
    "d4": "99df64a0e7ef2755c284310fce7d47b9f6e3f99dfa76066291c8d4374d23d4d7",
    "d5": "7ec40f9a0c3c832f3a92507be6d93b073f7b4f136c6856123bf55d40ccdeb952",
}
# Each pair is the archived fixture SHA and the recorded evaluated geometry SHA.
FIXTURES = {
    ("interior", "numeric"): ("2a8773b6d69b2b80d93b00c185cd3613666796fa607bb1aec4b9546113c39b72", "94a825c06a2741b10d2bf5b4c24d1b92b302abbc4ec214c4b037858a58fc2938", 1),
    ("interior", "carry"): ("4bf12744e131d5922e2b5dd2b0e783dd007e2050e731b641b870655309fc24e3", "c92b22a0157deee05536b79cdcc6bdc27a917212a708479b99ae927eb4a857a2", 1),
    ("d4", "seam_numeric"): ("e0ebaea50bb6a47bbfd91502a3ed402934d923de688d485db2db87e2d4fe3666", "4fd2629e52f41e1d9b2e2cafb9ff0d42cdac29176c0efee8f2b1a6ce09f851f6", 2),
    ("d4", "seam_carry"): ("10d0c8cfceb6d5970beadb48f4cd143b39dd2b018dd69e2067d83aae2bab96f3", "2c4ca4c34f5f98f4b2d57ebca2fd53256c13c31da92e36cebf64a4645adbf8aa", 2),
    ("d5", "seam_numeric"): ("b9eda5e986ba4242e4eb9506fdb1d64703d01000f35c3e578c8beaf650909fdc", "02021462b32829f21907ea84bf655db123b53c2e3249a058f8874d7dc8aab3ac", 2),
    ("d5", "seam_carry"): ("8f12a5182e95be0f2171636adaa5321f6e549b289e20edc7cbc5587d19c8872a", "91d5a7ab4b1158afe7e80c85d53752d521bb69d2ae178a2f9b47f8177d6a98f9", 2),
    ("d5", "edge_numeric"): ("6f5a57a909bccd06fb52d8cf411844678a9fb2429d98e4816aa9b5142c243998", "db0c33a7a6387bea50814c4b594e99976762675108059882e672e201e32ba7a6", 3),
    ("d5", "edge_carry"): ("e39650af0f76246476d588c3a9aba137ac7a1afe2b52497252543209c34df233", "db417fa642d5fb9b29046e1b3aef54b88cc5d7dcb98d65550043963c404f1df2", 3),
    ("d5", "vertex_numeric"): ("f9a3c6163b263b92041c05a99b6c187c97facd9671ceeb21cbca77a32e6ae781", "edf8c83f265d72a443aa454bd7a4f13eea1ed7ee2934c2ad83968637cd784d89", 4),
    ("d5", "vertex_carry"): ("aa3836ac3997db918e4d1c7feb811fa24aa0563bb765b5212193fccda3c3478b", "05d25143e12821d21cd742f11ad324ce7fd871dc42a1f9d4f7256c77915cb3fa", 4),
}


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("d4-exe", "d5-exe", "d4-fixtures", "d5-fixtures", "interior-fixtures", "output"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    exe = {"d4": args.d4_exe, "d5": args.d5_exe}
    dirs = {"d4": args.d4_fixtures, "d5": args.d5_fixtures,
            "interior": args.interior_fixtures}
    manifest = dict(result="INCOMPLETE", stages=[], binaries={})
    def write():
        (out / "results.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    env = {k:v for k,v in os.environ.items()
           if not k.upper().startswith(("BLENDER_MULTIRES_SEPARATE_", "BSE_RC2_"))}
    probe = Path(__file__).resolve().with_name("full_bse_separate_corrected_mesh_eval.py")
    try:
        for name, path in exe.items():
            actual = digest(path)
            require(actual == BINARIES[name], name + " binary hash mismatch")
            manifest["binaries"][name] = actual
        for (origin, name), (sha, expected, region) in FIXTURES.items():
            fixture = dirs[origin] / (name + ".blend")
            require(digest(fixture) == sha, origin + "/" + name + " fixture hash mismatch")
            for binary in (("d4", "d5") if region == 2 else ("d5",)):
                label = binary + "_" + origin + "_" + name
                stage = dict(stage=label, result="FAIL", fixture_sha256=sha,
                             expected_geometry=expected)
                try:
                    config = out / ("config_" + label)
                    config.mkdir()
                    receipt = out / (label + ".json")
                    log = out / (label + ".log")
                    cmd = [str(exe[binary]), "--background", "--factory-startup",
                           "--disable-autoexec", str(fixture), "--python-exit-code", "1",
                           "--python", str(probe), "--", "--output", str(receipt)]
                    child_env = dict(env, BLENDER_USER_CONFIG=str(config),
                                     BLENDER_MULTIRES_SEPARATE_MESH_EVAL_V01=str(region))
                    with log.open("wb") as stream:
                        rc = subprocess.run(cmd, env=child_env, stdout=stream, stderr=subprocess.STDOUT,
                                            timeout=600, check=False).returncode
                    require(rc == 0, "native exit " + str(rc))
                    j = json.loads(receipt.read_text(encoding="utf-8"))
                    stage["actual_geometry"] = j.get("evaluated_sha256")
                    require(j.get("result") == "PASS" and j.get("repeated_exact") is True
                            and j.get("fixture_sha256") == sha and digest(fixture) == sha
                            and j.get("vertices") == 578 and j.get("faces") == 512, "receipt")
                    lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
                    prefix = {1:"[BSE_SEPARATE_MESH_EVAL]",2:"[BSE_SEPARATE_MESH_SEAM_EVAL]",
                              3:"[BSE_SEPARATE_MESH_EDGE_EVAL]",4:"[BSE_SEPARATE_MESH_VERTEX_EVAL]"}[region]
                    axis = 2 if name.endswith("carry") else 0
                    field = "exact_interior=1" if region == 1 else (
                        f"low_seam=2 axis_interior={axis} aliases={4 if region == 4 else 2}")
                    pattern = re.escape(prefix) + (
                        f" vertices=578 faces=512 records={2+axis} {field} "
                        "untouched_exact=1 max_surface_error=0 publish=0")
                    markers = [line for line in lines if line.startswith(prefix)]
                    require(len(markers) >= 3 and all(re.fullmatch(pattern, line) for line in markers)
                            and not any("REFUSED" in line for line in lines), "native marker")
                    if region in (3,4):
                        witness = f"[BSE_SEPARATE_SHARED_REFERENCE] region={region} native_normals=1 samples=800 publish=0"
                        require(lines.count(witness) == len(markers), "reference witness")
                    stage["native_evaluations"] = len(markers)
                    require(j["evaluated_sha256"] == expected, "geometry mismatch on identical input")
                    stage["result"] = "PASS"
                except Exception as exc:
                    stage["error"] = str(exc)
                manifest["stages"].append(stage)
                write()
                print(label, stage["result"], flush=True)
        manifest["result"] = "PASS" if len(manifest["stages"]) == 14 and all(
            s["result"] == "PASS" for s in manifest["stages"]) else "FAIL"
    except Exception as exc:
        manifest.update(result="FAIL", error=str(exc))
    write()
    print("BSE SEP13D6 PINNED REPLAY: " + manifest["result"], flush=True)
    return 0 if manifest["result"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
