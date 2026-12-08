"""Q07E3d separate native persistence campaign on a pinned disposable copy."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()

def run_residual_io(exe, source, fixture, fixture_sha, root):
    root.mkdir(exist_ok=False)
    report = {"result": "INCOMPLETE", "fixture_sha256": fixture_sha, "phases": {}}
    script = source / "doc/sculpt_extended/tests/rc2_residual_io_native.py"
    phases = [
        ("prepare", fixture, "TRACE", "prepared.blend"),
        ("seed", root/"prepared.blend", "SEED", "staged.blend"),
        ("reopen", root/"staged.blend", "TRACE", "copy_only.blend"),
        ("undo", root/"copy_only.blend", "TRACE", "redo.blend"),
    ]
    clean = {k:v for k,v in os.environ.items()
             if not k.upper().startswith(("BLENDER_", "BSE_", "T153", "T13_", "T15_", "T12_", "T09_", "AUDIT17_"))}
    def records(path):
        result = {"READ": [], "WRITE": []}
        pattern = re.compile(r"^\[RC2_RESIDUAL_IO_RECORD\] phase=(READ|WRITE) uid=(\d+) corner=(\d+) sample=(\d+) high=([0-9a-f,]+) low=([0-9a-f,]+)$")
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            match = pattern.fullmatch(line)
            if match:
                result[match[1]].append(match.groups()[1:])
        return result
    def headers(path):
        pattern = re.compile(r"^\[RC2_RESIDUAL_IO\] phase=(READ|WRITE) uid=(\d+) level=(\d+) count=(-?\d+) valid=([01])$")
        result = {"READ": [], "WRITE": []}
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            match = pattern.fullmatch(line)
            if match:
                result[match[1]].append(tuple(map(int, match.groups()[1:])))
        return result
    expected = None
    try:
        if digest(fixture) != fixture_sha:
            raise RuntimeError("Input fixture hash changed")
        for phase, input_path, mode, output in phases:
            env = dict(clean, BSE_RC2_IO_ROOT=str(root), BSE_RC2_IO_PHASE=phase,
                       BSE_RC2_RESIDUAL_IO=mode)
            stdout, stderr = root/(phase+".stdout.log"), root/(phase+".stderr.log")
            row = report["phases"][phase] = {}
            with stdout.open("wb") as out, stderr.open("wb") as err:
                row["exit"] = subprocess.run(
                    [str(exe), "--background", "--factory-startup", "--disable-autoexec",
                     str(input_path), "--python-exit-code", "1", "--python", str(script)],
                    env=env, stdout=out, stderr=err, timeout=600).returncode
            result = root/(phase+".json")
            if result.is_file():
                row["native"] = json.loads(result.read_bytes())
            row["records"] = records(stdout)
            row["headers"] = headers(stdout)
            row["background_no_stack_scopes"] = stdout.read_text(
                encoding="utf-8", errors="replace").count(
                    "[LAYER_METADATA_UNDO_SCOPE] mode=BACKGROUND_NO_STACK")
            if row["exit"] or row.get("native", {}).get("result") != "PASS":
                raise RuntimeError("Residual IO phase failed: " + phase)
            row["output_sha256"] = digest(root/output)
            if phase == "prepare":
                if any(row["records"].values()):
                    raise RuntimeError("Unexpected nonempty legacy staging")
                uid = row["native"]["uid"]
                if not row["headers"]["WRITE"] or any(
                        h[0] != uid or h[2:] != (0, 1)
                        for h in row["headers"]["WRITE"]):
                    raise RuntimeError("Prepared marker did not serialize as empty staging")
            else:
                if row["native"]["uid"] != uid:
                    raise RuntimeError("UID changed across file boundary")
                read, write = row["records"]["READ"], row["records"]["WRITE"]
                if phase == "seed":
                    if stdout.read_text(encoding="utf-8", errors="replace").count(
                            "[RC2_RESIDUAL_IO_SEED] rejected=4 attached=1 authority=0") != 1:
                        raise RuntimeError("Missing unique native seed and negative tests")
                    if len(read) != 1:
                        raise RuntimeError("Expected one seed record")
                    expected = read[0]
                    if (int(expected[0]) != uid or int(expected[1]) <= 0 or
                            expected[2] != "0" or expected[4] != "33000000,b2800000,00000000"):
                        raise RuntimeError("Unexpected seed bits")
                    if len(write) < 2:
                        raise RuntimeError("Copy did not serialize both owners")
                if phase == "reopen" and (len(read) != 2 or not write):
                    raise RuntimeError("Missing source/copy file records")
                if phase == "undo" and (len(read) < 3 or not write):
                    raise RuntimeError("Memfile read witnesses not exercised")
                if any(len(row["headers"][key]) != len(row["records"][key]) or
                       any(h[0] != uid or h[2:] != (1, 1) for h in row["headers"][key])
                       for key in ("READ", "WRITE")):
                    raise RuntimeError("Invalid or missing staged owner header: " + phase)
                if not read or not write or any(r != expected for r in read + write):
                    raise RuntimeError("Staging bitwise mismatch: " + phase)
        if digest(fixture) != fixture_sha:
            raise RuntimeError("Input fixture was modified")
        report["result"] = "PASS"
    except (RuntimeError, ValueError, OSError, subprocess.TimeoutExpired) as exc:
        report["error"] = str(exc)
    finally:
        (root/"residual_io_review.json").write_text(json.dumps(report, indent=2)+"\n",
                                                     encoding="utf-8")
    return report["result"] == "PASS"
