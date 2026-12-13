# SPDX-License-Identifier: GPL-2.0-or-later
"""Native L3 interior, intra-face seam and coarse shared boundary parity."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blender", type=Path, required=True)
    parser.add_argument("--fixtures", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    blender = args.blender.resolve(strict=True)
    fixtures = args.fixtures.resolve(strict=True)
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    here = Path(__file__).resolve().parent
    flag = "BLENDER_MULTIRES_SEPARATE_FIXTURE_SEED_V01"
    eval_flag = "BLENDER_MULTIRES_SEPARATE_MESH_EVAL_V01"
    env = {k:v for k,v in os.environ.items()
           if not k.upper().startswith(("BLENDER_MULTIRES_SEPARATE_", "BSE_RC2_"))}
    base = [str(blender), "--background", "--factory-startup", "--disable-autoexec"]
    manifest = dict(result="INCOMPLETE", blender_sha256=digest(blender), stages=[])
    def write():
        (out / "results.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    def run(label, fixture, script, arguments, extra):
        config = out / ("config_" + label)
        config.mkdir()
        cmd = base + ([] if fixture is None else [str(fixture)]) + [
            "--python-exit-code", "1", "--python", str(here / script), "--"] + arguments
        log = out / (label + ".log")
        with log.open("wb") as stream:
            code = subprocess.run(cmd, stdout=stream, stderr=subprocess.STDOUT,
                                  env=dict(env, BLENDER_USER_CONFIG=str(config), **extra),
                                  timeout=600, check=False).returncode
        require(code == 0, label + " exit " + str(code))
        return log.read_text(encoding="utf-8", errors="replace")
    def evaluate(label, fixture, mode, region, expected=None):
        receipt_path = out / (label + ".json")
        before = digest(fixture)
        log = run(label, fixture, "full_bse_separate_corrected_mesh_eval.py",
                  ["--output", str(receipt_path)], {eval_flag: str(region)})
        receipt = read(receipt_path)
        require(receipt.get("result") == "PASS" and receipt.get("repeated_exact") is True
                and receipt.get("fixture_sha256") == before and digest(fixture) == before
                and receipt.get("vertices") == 578 and receipt.get("faces") == 512,
                label + " receipt")
        require(expected is None or receipt.get("evaluated_sha256") == expected,
                label + " geometry regression")
        require("REFUSED" not in log, label + " refusal")
        prefix = {1: "[BSE_SEPARATE_MESH_EVAL]", 2: "[BSE_SEPARATE_MESH_SEAM_EVAL]",
                  3: "[BSE_SEPARATE_MESH_EDGE_EVAL]", 4: "[BSE_SEPARATE_MESH_VERTEX_EVAL]"}[region]
        records = 2 if mode == "numeric" else 4
        axis = 0 if mode == "numeric" else 2
        aliases = 4 if region == 4 else 2
        field = f"low_seam=2 axis_interior={axis} aliases={aliases}" if region != 1 else "exact_interior=1"
        pattern = re.escape(prefix) + rf" vertices=578 faces=512 records={records} {field} untouched_exact=1 max_surface_error=([^ ]+) publish=0"
        markers = [line for line in log.splitlines() if line.startswith(prefix)]
        require(len(markers) >= 3, label + " missing native evaluations")
        if region in (3, 4):
            reference = f"[BSE_SEPARATE_SHARED_REFERENCE] region={region} native_normals=1 samples=800 publish=0"
            require(log.splitlines().count(reference) == len(markers),
                    label + " missing stitched native reference")
        errors = []
        for line in markers:
            match = re.fullmatch(pattern, line)
            require(match is not None, label + " bad marker")
            error = float(match.group(1))
            require(math.isfinite(error) and 0 <= error <= 1e-5, label + " parity")
            errors.append(error)
        return dict(native_evaluations=len(markers), max_surface_error=max(errors),
                    evaluated_sha256=receipt["evaluated_sha256"])
    def stage(label, work):
        try:
            manifest["stages"].append(dict(stage=label, result="PASS", **work()))
        except Exception as exc:
            manifest["stages"].append(dict(stage=label, result="FAIL", error=str(exc)))
        write()
    old = {
        "numeric": ("2a8773b6d69b2b80d93b00c185cd3613666796fa607bb1aec4b9546113c39b72",
                    "94a825c06a2741b10d2bf5b4c24d1b92b302abbc4ec214c4b037858a58fc2938"),
        "carry": ("4bf12744e131d5922e2b5dd2b0e783dd007e2050e731b641b870655309fc24e3",
                  "c92b22a0157deee05536b79cdcc6bdc27a917212a708479b99ae927eb4a857a2"),
    }
    for mode in old:
        def interior():
            fixture = fixtures / (mode + ".blend")
            require(digest(fixture) == old[mode][0], "pinned fixture")
            return evaluate("interior_" + mode, fixture, mode, 1, old[mode][1])
        stage("interior_" + mode, interior)
    template = out / "template.blend"
    def prepare():
        log = run("template", None, "full_bse_separate_seed_native.py",
                  ["--output", str(template), "--reference-free", "--level", "3",
                   "--corrected-template"], {})
        receipt = read(template.with_suffix(".seed.json"))
        require("BSE_SEPARATE_SEED PASS" in log and receipt.get("result") == "PASS"
                and receipt.get("corrected_template") is True
                and receipt.get("sha256") == digest(template), "template seed")
        return dict(template_sha256=digest(template))
    stage("template", prepare)
    seam_expected = {
        "numeric": "4fd2629e52f41e1d9b2e2cafb9ff0d42cdac29176c0efee8f2b1a6ce09f851f6",
        "carry": "2c4ca4c34f5f98f4b2d57ebca2fd53256c13c31da92e36cebf64a4645adbf8aa",
    }
    for kind, region, offset in (("seam", 2, 0), ("edge", 3, 1), ("vertex", 4, 2)):
        for mode in old:
            def boundary():
                name = kind + "_" + mode
                fixture = out / (name + ".blend")
                initial = digest(template)
                helper = "full_bse_separate_corrected_fixture.py"
                seed_mode = "seed_" + name
                extra = ["--corner-offset", str(offset)]
                log = run(seed_mode, template, helper, ["--output", str(fixture)] + extra,
                          {flag:seed_mode})
                receipt = read(fixture.with_suffix(".seed.json"))
                corners = receipt["corners"]
                axis = 0 if mode == "numeric" else 2
                suffix = f"low=2 axis={axis} high_exact=1 corners={corners[0]},{corners[1]} level=3 publish=0"
                def witness(log, phase):
                    return [line for line in log.splitlines()
                            if line.startswith("[BSE_SEPARATE_FIXTURE] ")] == [
                                f"[BSE_SEPARATE_FIXTURE] mode={phase} " + suffix]
                require(log.splitlines().count("[BSE_SEPARATE_AXIS_SEAM_REJECT] rejected=1 publish=0")
                        == (1 if mode == "carry" else 0), "axis boundary negative gate")
                require(witness(log, seed_mode) and receipt.get("result") == "PASS"
                        and receipt.get("low") == 2 and receipt["sha256"] == digest(fixture)
                        and digest(template) == initial, "boundary seed witness")
                phase = "verify_" + name
                verified = out / (phase + ".json")
                log = run(phase, fixture, helper, ["--output", str(verified), "--verify"] + extra,
                          {flag:phase})
                require(witness(log, phase) and read(verified) == receipt
                        and digest(fixture) == receipt["sha256"], "boundary reopen witness")
                return evaluate(name, fixture, mode, region,
                                seam_expected[mode] if region == 2 else None)
            stage(kind + "_" + mode, boundary)
    manifest["result"] = "PASS" if len(manifest["stages"]) == 9 and all(
        s["result"] == "PASS" for s in manifest["stages"]) else "FAIL"
    write()
    print("BSE SEP13D5: " + manifest["result"], flush=True)
    return 0 if manifest["result"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
