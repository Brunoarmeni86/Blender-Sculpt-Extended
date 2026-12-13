# SPDX-License-Identifier: GPL-2.0-or-later
"""One-command native Separate campaign; never builds Blender or modifies inputs.

JSON config: keys ordinary, numeric, carry, live; each value contains
fixture (path), object (name), faces (comma-separated selection).
ordinary/numeric/carry must be reference-free disconnected fixtures,
live must be an ordinary layered two-island fixture (materials allowed).
All lanes are separate processes. PASS means only the enumerated gates,
NOT corrected live publication or persistent-failure scene rollback.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

from run_full_bse_separate_native_campaign import sha256

LANES = [(m, direct) for m in ("ordinary", "numeric", "carry") for direct in (False, True)]
LANES += [("edit-undo", False), ("edit-undo-retry", False), ("sculpt-roundtrip", False)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blender", type=Path, required=True)
    parser.add_argument("--config", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=600)
    parser.add_argument("--ordinary-only", action="store_true",
                        help="bootstrap ordinary lanes without corrected fixtures")
    args = parser.parse_args()
    blender = args.blender.resolve(strict=True)
    config_path = args.config.resolve(strict=True)
    config = json.loads(config_path.read_text(encoding="utf-8"))
    fixtures = {}
    keys = ("ordinary", "live") if args.ordinary_only else ("ordinary", "numeric", "carry", "live")
    lanes = [(m, direct) for m, direct in LANES if not args.ordinary_only or m not in ("numeric", "carry")]
    for key in keys:
        item = config[key]
        fixture = Path(item["fixture"]).expanduser().resolve(strict=True)
        if not fixture.is_file() or not item["object"] or not item["faces"]:
            parser.error("invalid fixture: " + key)
        fixtures[key] = dict(fixture=str(fixture), sha256=sha256(fixture),
                             object=item["object"], faces=str(item["faces"]))
    if not blender.is_file() or args.timeout <= 0:
        parser.error("existing Blender executable and positive timeout required")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    here = Path(__file__).resolve().parent
    runner = here / "run_full_bse_separate_native_campaign.py"
    sculpt = here / "full_bse_separate_sculpt_roundtrip.py"
    manifest = dict(result="INCOMPLETE", scope="enumerated native lanes only",
                    blender_sha256=sha256(blender), config_sha256=sha256(config_path),
                    fixtures=fixtures, lanes=[], memory_comparisons={},
                    ordinary_only=args.ordinary_only, expected_lanes=len(lanes))
    env = {k:v for k,v in os.environ.items() if not k.startswith("BLENDER_MULTIRES_SEPARATE_")}
    for mode, direct in lanes:
        key = mode if mode in fixtures else "live"
        item = fixtures[key]
        label = mode + ("-direct" if direct else "")
        dest = out / label
        common = ["--object", item["object"], "--faces", item["faces"]]
        log = out / (label + ".log")
        if mode == "sculpt-roundtrip":
            dest.mkdir()
            config_dir = dest / "config"
            config_dir.mkdir()
            lane_env = dict(env, BLENDER_USER_CONFIG=str(config_dir))
            result_path = dest / "split.blend"
            command = [str(blender), "--background", "--factory-startup", "--disable-autoexec",
                       item["fixture"], "--python-exit-code", "1", "--python", str(sculpt),
                       "--", *common, "--output", str(result_path)]
            receipt_path = result_path.with_suffix(".json")
            timeout = args.timeout
        else:
            lane_env = env
            command = [sys.executable, str(runner), "--blender", str(blender),
                       "--fixture", item["fixture"], *common, "--mode", mode,
                       "--output", str(dest), "--timeout", str(args.timeout)]
            if key != "live":
                command += ["--memory"]
            if direct:
                command += ["--direct-copy"]
            receipt_path = dest / "campaign.json"
            timeout = args.timeout * (9 if key != "live" else 2) + 60
        errors = []
        code = -1
        with log.open("wb") as stream:
            try:
                code = subprocess.run(command, env=lane_env, stdout=stream, stderr=subprocess.STDOUT,
                                      timeout=timeout, check=False).returncode
            except (OSError, subprocess.TimeoutExpired) as exc:
                errors.append(str(exc))
        receipt = {}
        try:
            receipt = json.loads(receipt_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            errors.append("missing receipt")
        if code != 0:
            errors.append("exit code " + str(code))
        if mode == "sculpt-roundtrip":
            if (receipt.get("result") != "PASS_NATIVE_SCULPT_ROUNDTRIP" or
                    len(receipt.get("cycles", [])) != 6 or
                    any(c.get("result") != "PASS" for c in receipt.get("cycles", [])) or
                    log.read_text(encoding="utf-8", errors="replace").splitlines().count(
                        "BSE_SEPARATE_SCULPT_ROUNDTRIP PASS") != 1):
                errors.append("missing complete native Sculpt roundtrip evidence")
        elif receipt.get("result") != "PASS":
            errors.append("child campaign failed")
        if key != "live" and (len(receipt.get("cases", [])) != 8 or
                any(c.get("result") != "PASS" for c in receipt.get("cases", []))):
            errors.append("incomplete eight-case fault campaign")
        unchanged = all(sha256(Path(i["fixture"])) == i["sha256"] for i in fixtures.values())
        if not unchanged:
            errors.append("input fixture changed")
        manifest["lanes"].append(dict(lane=label, result="PASS" if not errors else "FAIL",
                                     errors=errors, receipt=str(receipt_path.relative_to(out))))
        if key != "live" and not errors:
            success = next(c for c in receipt["cases"] if c["case"] == "success")
            manifest["memory_comparisons"].setdefault(mode, {})[
                "direct" if direct else "legacy"] = success["guarded_memory"]
        (out / "all_campaign.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        print(label + ": " + manifest["lanes"][-1]["result"], flush=True)
        if not unchanged:
            break
    for comparison in manifest["memory_comparisons"].values():
        if "legacy" in comparison and "direct" in comparison:
            comparison["additional_peak_delta_bytes"] = (
                comparison["direct"]["additional_peak_bytes"] - comparison["legacy"]["additional_peak_bytes"])
    manifest["result"] = "PASS" if len(manifest["lanes"]) == len(lanes) and all(
        lane["result"] == "PASS" for lane in manifest["lanes"]) else "FAIL"
    (out / "all_campaign.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    return 0 if manifest["result"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
