# SPDX-License-Identifier: GPL-2.0-or-later
"""Run the native SEP10 cumulative gate with an existing compiled Blender.

Run with ordinary Python 3, not inside Blender. The input must be a saved
reference-free, bounded, layered Multires fixture with canonical identities,
a proper face partition and no linked IDs or external displacement.
Use --mode carry or numeric for their respective corrected fixtures.
Each case uses a fresh Blender process and never saves the input.
This is isolated native qualification, NOT live publication/undo validation.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

PREFIX = "BLENDER_MULTIRES_SEPARATE_"
SUCCESS = "cumulative_transaction=6 stable_original=1 native_modifiers=2 editmesh_borrow=1 rollback=1 publish=0"
OLD = "cumulative_old_payload=1 dual_ledger=1 rollback=1 publish=0"
TRANSFER = "native_exchange_rollback=2 publish=0"
HANDOFF = "native_exchange_handoff=1 editmesh_handoff=1 publish=0"
FLUSH = "detached_native_flush=1 publish=0"
REFUSAL = "Separate detached native transfer or rollback witness failed"
EXPECTED_SUCCESS = "Separate detached native transfer and rollback validated; publication is not yet available"


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def validate_case(code, receipt, log, step):
    """Do not trust a generic CANCELLED/refusal or a self-reported PASS."""
    errors = []
    if code != 0:
        errors.append("Blender exit code " + str(code))
    if not isinstance(receipt, dict):
        return errors + ["missing/invalid JSON receipt"]
    if receipt.get("visible_state_unchanged") is not True:
        errors.append("visible state not certified")
    if receipt.get("cumulative_fail_after") != step:
        errors.append("fault step mismatch")
    expected = EXPECTED_SUCCESS if step is None else REFUSAL
    if receipt.get("result") != expected:
        errors.append("wrong operator outcome")
    lines = set(line.strip() for line in log.splitlines())
    def has(marker):
        return "[BSE_SEPARATE] " + marker in lines
    expected_markers = [TRANSFER, FLUSH]
    if step is None:
        expected_markers.extend([SUCCESS, OLD, HANDOFF])
        if receipt.get("required_cumulative_log") != SUCCESS or receipt.get("required_old_payload_log") != OLD:
            errors.append("incorrect success receipt requirements")
    else:
        fault = f"cumulative_fault_after={step} rollback=1 publish=0"
        expected_markers.append(fault)
        if receipt.get("required_fault_log") != fault:
            errors.append("incorrect fault receipt requirement")
        for marker in (SUCCESS, OLD, HANDOFF):
            if has(marker):
                errors.append("fault executed a success-only path: " + marker)
    for marker in expected_markers:
        if not has(marker):
            errors.append("missing native marker: " + marker)
    for line in lines:
        if line.startswith("[BSE_SEPARATE] ") and "publish=1" in line:
            errors.append("unexpected publication")
    return errors


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blender", type=Path, required=True)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--object", required=True)
    parser.add_argument("--faces", required=True)
    parser.add_argument("--mode", choices=("ordinary", "numeric", "carry"), default="ordinary")
    parser.add_argument("--output", type=Path, required=True, help="new directory, never overwrite evidence")
    parser.add_argument("--timeout", type=int, default=600, help="seconds per process")
    args = parser.parse_args()
    blender = args.blender.resolve(strict=True)
    fixture = args.fixture.resolve(strict=True)
    if not blender.is_file() or not fixture.is_file() or args.timeout <= 0:
        parser.error("existing executable, fixture and positive timeout required")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    probe = Path(__file__).with_name("full_bse_separate_corrected_probe.py").resolve(strict=True)
    fixture_before = sha256(fixture)
    manifest = dict(blender=str(blender), blender_sha256=sha256(blender),
                    fixture=str(fixture), fixture_sha256=fixture_before,
                    probe_sha256=sha256(probe), mode=args.mode, object=args.object,
                    faces=args.faces, cases=[])
    # Do not let inherited diagnostic or failure flags change a case.
    env_base = {k: v for k, v in os.environ.items() if not k.startswith(PREFIX)}
    for flag in ("PREPARE_V01", "SYNC_V01", "FLUSH_V01", "TRANSFER_V01", "CUMULATIVE_V01"):
        env_base[PREFIX + flag] = "1"
    mode_args = ["--ordinary-sync"] if args.mode == "ordinary" else ["--" + args.mode, "--sync"]
    if args.mode != "ordinary":
        env_base[PREFIX + ("LOW_SOLVE_V01" if args.mode == "numeric" else "CARRY_V01")] = "1"
    for step in (None, 1, 2, 3, 4, 5, 6):
        label = "success" if step is None else f"fault_{step}"
        receipt_path = output / (label + ".json")
        log_path = output / (label + ".log")
        env = env_base.copy()
        env["BLENDER_USER_CONFIG"] = str(output / ("config_" + label))
        Path(env["BLENDER_USER_CONFIG"]).mkdir()
        command = [str(blender), "--background", "--factory-startup", "--disable-autoexec",
                   str(fixture), "--python-exit-code", "1", "--python", str(probe), "--",
                   "--object", args.object, "--faces", args.faces, "--output", str(receipt_path),
                   *mode_args, "--flush", "--transfer", "--cumulative"]
        if step is not None:
            env[PREFIX + "CUMULATIVE_FAIL_AFTER"] = str(step)
            command += ["--cumulative-fail-after", str(step)]
        start = time.monotonic()
        code = -1
        launch_error = None
        with log_path.open("wb") as stream:
            try:
                result = subprocess.run(command, env=env, stdout=stream, stderr=subprocess.STDOUT,
                                        timeout=args.timeout, check=False)
                code = result.returncode
            except (OSError, subprocess.TimeoutExpired) as exc:
                launch_error = str(exc)
        receipt = None
        try:
            receipt = json.loads(receipt_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            pass
        errors = validate_case(code, receipt, log_path.read_text(encoding="utf-8", errors="replace"), step)
        if launch_error:
            errors.append(launch_error)
        unchanged = sha256(fixture) == fixture_before
        if not unchanged:
            errors.append("input fixture changed; abort remaining cases")
        manifest["cases"].append(dict(case=label, exit_code=code, seconds=time.monotonic()-start,
                                      log=log_path.name, receipt=receipt_path.name,
                                      input_unchanged=unchanged, errors=errors,
                                      result="PASS" if not errors else "FAIL"))
        (output / "campaign.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        print(label + ": " + manifest["cases"][-1]["result"], flush=True)
        if not unchanged:
            break
    manifest["result"] = "PASS" if len(manifest["cases"]) == 7 and all(
        case["result"] == "PASS" for case in manifest["cases"]) else "FAIL"
    (output / "campaign.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    print("CUMULATIVE NATIVE ISOLATED: " + manifest["result"])
    return 0 if manifest["result"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
