# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate and independently reopen two disposable corrected L3 fixtures.
Then qualify native private transactions only; no corrected live publication."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
from run_full_bse_separate_native_campaign import sha256


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blender", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=600)
    args = parser.parse_args()
    blender = args.blender.resolve(strict=True)
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    here = Path(__file__).resolve().parent
    env = {k:v for k,v in os.environ.items()
           if not k.upper().startswith(("BLENDER_MULTIRES_SEPARATE_", "BSE_RC2_"))}
    manifest = dict(result="INCOMPLETE", blender_sha256=sha256(blender),
                    scope="synthetic corrected L3 private transactions only", stages=[])
    def write():
        (out / "bootstrap.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    def run(label, command, extra=None, timeout=None):
        config = out / ("config_" + label)
        config.mkdir()
        lane_env = dict(env, BLENDER_USER_CONFIG=str(config))
        lane_env.update(extra or {})
        with (out / (label + ".log")).open("wb") as stream:
            try:
                code = subprocess.run(command, env=lane_env, stdout=stream, stderr=subprocess.STDOUT,
                                      timeout=timeout or args.timeout, check=False).returncode
            except (OSError, subprocess.TimeoutExpired) as exc:
                code = -1
                stream.write(str(exc).encode("utf-8"))
        return code, (out / (label + ".log")).read_text(encoding="utf-8", errors="replace")
    def check(ok, label):
        manifest["stages"].append(dict(stage=label, result="PASS" if ok else "FAIL"))
        write()
        if not ok:
            raise RuntimeError(label)
    def read(path):
        return json.loads(path.read_text(encoding="utf-8"))
    base = [str(blender), "--background", "--factory-startup", "--disable-autoexec"]
    template = out / "template.blend"
    try:
        code, log = run("template", base + ["--python-exit-code", "1", "--python",
            str(here / "full_bse_separate_seed_native.py"), "--", "--output", str(template),
            "--reference-free", "--level", "3", "--corrected-template"])
        check(code == 0 and log.splitlines().count("BSE_SEPARATE_SEED PASS") == 1, "template native seed")
        meta = read(template.with_suffix(".seed.json"))
        check(meta.get("result") == "PASS" and meta.get("corrected_template") is True
              and meta.get("reference_free") is True and meta.get("level") == 3
              and meta.get("faces") == [0,1,2,3] and meta.get("sha256") == sha256(template),
              "template metadata")
        template_hash = sha256(template)
        failed_modes = []
        for mode in ("numeric", "carry"):
            try:
                fixture = out / (mode + ".blend")
                flag = "BLENDER_MULTIRES_SEPARATE_FIXTURE_SEED_V01"
                axis = 0 if mode == "numeric" else 2
                stage = "seed_" + mode
                helper = str(here / "full_bse_separate_corrected_fixture.py")
                code, log = run(stage, base + [str(template), "--python-exit-code", "1",
                    "--python", helper, "--", "--output", str(fixture)], {flag:stage})
                check(code == 0 and log.splitlines().count("BSE_SEPARATE_CORRECTED_FIXTURE PASS") == 1,
                      stage + " script")
                receipt = read(fixture.with_suffix(".seed.json"))
                corners = receipt.get("corners", [])
                check(receipt.get("result") == "PASS" and receipt.get("low") == 2
                      and len(corners) == 2 and corners[0] < corners[1]
                      and receipt.get("sha256") == sha256(fixture), stage + " receipt")
                suffix = f"low=2 axis={axis} high_exact=1 corners={corners[0]},{corners[1]} level=3 publish=0"
                def witness(text, phase):
                    return [line for line in text.splitlines()
                            if line.startswith("[BSE_SEPARATE_FIXTURE] ")] == [
                                f"[BSE_SEPARATE_FIXTURE] mode={phase} " + suffix]
                check(witness(log, stage), stage + " native record witness")
                before = sha256(fixture)
                stage = "verify_" + mode
                verified = out / (stage + ".json")
                code, log = run(stage, base + [str(fixture), "--python-exit-code", "1",
                    "--python", helper, "--", "--output", str(verified), "--verify"], {flag:stage})
                check(code == 0 and witness(log, stage) and
                      log.splitlines().count("BSE_SEPARATE_CORRECTED_FIXTURE PASS") == 1
                      and read(verified) == receipt and sha256(fixture) == before,
                      stage + " independent reopen")
                dest = out / (mode + "_campaign")
                code, log = run(mode + "_campaign", [sys.executable,
                    str(here / "run_full_bse_separate_native_campaign.py"),
                    "--blender", str(blender), "--fixture", str(fixture),
                    "--object", meta["object"], "--faces", "0,1,2,3", "--mode", mode,
                    "--output", str(dest), "--timeout", str(args.timeout)],
                    timeout=args.timeout * 9 + 60)
                result = read(dest / "campaign.json")
                check(code == 0 and result.get("result") == "PASS" and result.get("mode") == mode
                      and result.get("blender_sha256") == manifest["blender_sha256"]
                      and result.get("fixture_sha256") == before and sha256(fixture) == before
                      and len(result.get("cases", [])) == 8 and
                      all(c.get("result") == "PASS" and c.get("input_unchanged") is True
                          for c in result["cases"]), mode + " private transaction campaign")
            except Exception as exc:
                failed_modes.append(mode)
                manifest["stages"].append(dict(stage=mode + " lane", result="FAIL", error=str(exc)))
                write()
        check(sha256(template) == template_hash, "template unchanged")
        manifest["failed_modes"] = failed_modes
        manifest["result"] = "FAIL" if failed_modes else "PASS"
    except Exception as exc:
        manifest.update(result="FAIL", error=str(exc))
    write()
    print("BSE CORRECTED PRIVATE BOOTSTRAP: " + manifest["result"], flush=True)
    return 0 if manifest["result"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
