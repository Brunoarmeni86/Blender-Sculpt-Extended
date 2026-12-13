# SPDX-License-Identifier: GPL-2.0-or-later
"""Native qualification bootstrap with freshly generated ordinary fixtures.

One command for Windows/Linux. Run with system Python, not Blender Python.
Creates only a new output directory. Does not compile or change input files.
Corrected numeric/carry fixtures must be independently qualified; do not
substitute synthetic ordinary fixtures for them. The 19 test processes
exclude the two initial seed processes.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

from run_full_bse_separate_native_campaign import sha256


def run(command, env, log, timeout):
    with log.open("wb") as stream:
        try:
            return subprocess.run(command, env=env, stdout=stream, stderr=subprocess.STDOUT,
                                  timeout=timeout, check=False).returncode
        except (OSError, subprocess.TimeoutExpired) as exc:
            stream.write((str(exc) + "\n").encode())
            return -1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blender", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=600)
    parser.add_argument("--level", type=int, choices=range(2, 9), default=2,
                        help="same Multires level for both newly generated ordinary fixtures")
    args = parser.parse_args()
    blender = args.blender.resolve(strict=True)
    if not blender.is_file() or args.timeout <= 0:
        parser.error("existing executable and positive timeout required")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    here = Path(__file__).resolve().parent
    seed = here / "full_bse_separate_seed_native.py"
    suite = here / "run_full_bse_separate_all.py"
    env = {k:v for k,v in os.environ.items()
           if not k.startswith(("BLENDER_MULTIRES_SEPARATE_", "BSE_RC2_"))}
    manifest = dict(result="INCOMPLETE", blender_sha256=sha256(blender),
                    seed_script_sha256=sha256(seed), suite_script_sha256=sha256(suite),
                    seeds=[], level=args.level,
                    scope="ordinary only; excludes corrected live publication")
    def write():
        (out / "bootstrap.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    config = {}
    for key, reference_free in (("ordinary", True), ("live", False)):
        fixture = out / (key + ".blend")
        config_dir = out / ("config_seed_" + key)
        config_dir.mkdir()
        lane_env = dict(env, BLENDER_USER_CONFIG=str(config_dir))
        log = out / ("seed_" + key + ".log")
        command = [str(blender), "--background", "--factory-startup", "--disable-autoexec",
                   "--python-exit-code", "1", "--python", str(seed),
                   "--", "--output", str(fixture), "--level", str(args.level)]
        if reference_free:
            command.append("--reference-free")
        code = run(command, lane_env, log, args.timeout)
        receipt = {}
        try:
            receipt = json.loads(fixture.with_suffix(".seed.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            pass
        valid = (code == 0 and fixture.is_file() and receipt.get("result") == "PASS" and
                 receipt.get("reference_free") is reference_free and
                 receipt.get("level") == args.level and receipt.get("base_faces") == 8 and
                 receipt.get("nominal_quads") == 8 * 4 ** args.level and
                 receipt.get("ccg_samples") == 32 * ((1 << (args.level - 1)) + 1) ** 2 and
                 isinstance(receipt.get("evaluated_vertices"), int) and
                 receipt["evaluated_vertices"] > 0 and
                 receipt.get("sha256") == sha256(fixture) and
                 receipt.get("object") and receipt.get("faces") and
                 log.read_text(encoding="utf-8", errors="replace").splitlines().count(
                     "BSE_SEPARATE_SEED PASS") == 1)
        manifest["seeds"].append(dict(key=key, exit_code=code, result="PASS" if valid else "FAIL",
                                      log=log.name, level=receipt.get("level"),
                                      evaluated_vertices=receipt.get("evaluated_vertices"),
                                      nominal_quads=receipt.get("nominal_quads"),
                                      ccg_samples=receipt.get("ccg_samples")))
        write()
        if not valid:
            manifest["result"] = "FAIL"
            write()
            print("SEED FAILED: " + key, flush=True)
            return 1
        config[key] = dict(fixture=str(fixture), object=receipt["object"],
                           faces=",".join(str(i) for i in receipt["faces"]))
    config_path = out / "fixtures.json"
    config_path.write_text(json.dumps(config, indent=2), encoding="utf-8")
    dest = out / "campaign"
    command = [sys.executable, str(suite), "--blender", str(blender), "--config", str(config_path),
               "--output", str(dest), "--ordinary-only", "--timeout", str(args.timeout)]
    code = run(command, env, out / "campaign.log", args.timeout * 25 + 300)
    result = {}
    try:
        result = json.loads((dest / "all_campaign.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        pass
    valid = (code == 0 and result.get("result") == "PASS" and
             result.get("ordinary_only") is True and len(result.get("lanes", [])) == 5 and
             all(lane.get("result") == "PASS" for lane in result["lanes"]) and
             all(sha256(Path(i["fixture"])) == i["sha256"]
                 for i in result.get("fixtures", {}).values()) and
             len(result.get("fixtures", {})) == 2)
    manifest.update(result="PASS" if valid else "FAIL", campaign_exit_code=code)
    write()
    print("BSE NATIVE ORDINARY BOOTSTRAP: " + manifest["result"], flush=True)
    return 0 if valid else 1


if __name__ == "__main__":
    sys.exit(main())
