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

def axis_evidence(path):
    records = {"READ": [], "WRITE": []}
    headers = {"READ": [], "WRITE": []}
    record_re = re.compile(r"^\[RC2_AXIS_IO_RECORD\] phase=(READ|WRITE) uid=(\d+) corner=(\d+) sample=(\d+) high=([0-9a-f]{8},[0-9a-f]{8},[0-9a-f]{8}) axis=([0-9a-f]{8})$")
    header_re = re.compile(r"^\[RC2_AXIS_IO\] phase=(READ|WRITE) uid=(\d+) level=(\d+) count=(-?\d+) valid=([01])$")
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("[RC2_AXIS_IO_RECORD]"):
            match = record_re.fullmatch(line)
            if not match:
                raise RuntimeError("Malformed Axis record")
            records[match[1]].append(match.groups()[1:])
        elif line.startswith("[RC2_AXIS_IO]"):
            match = header_re.fullmatch(line)
            if not match:
                raise RuntimeError("Malformed Axis header")
            headers[match[1]].append(tuple(map(int, match.groups()[1:])))
    return records, headers


def validate_axis_phase(phase, uid, row, expected=None):
    records, headers = row["axis_records"], row["axis_headers"]
    read, write = records["READ"], records["WRITE"]
    if phase == "prepare":
        if read or write or not headers["WRITE"] or any(
                h[0] != uid or h[2:] != (0, 1) for h in headers["WRITE"]):
            raise RuntimeError("Prepared Axis staging is not empty")
        return None
    if phase == "seed":
        if row.get("axis_seed_count") != 1 or len(read) != 1 or len(write) < 2:
            raise RuntimeError("Missing Axis seed or copy evidence")
        expected = read[0]
        if (int(expected[0]) != uid or int(expected[1]) <= 0 or
                expected[4] != "b3800000"):
            raise RuntimeError("Unexpected Axis seed bits")
    elif phase == "reopen" and len(read) != 2:
        raise RuntimeError("Missing source/copy Axis read")
    elif phase == "undo" and len(read) < 3:
        raise RuntimeError("Missing memfile Axis reads")
    if expected is None or not read or not write or any(r != expected for r in read + write):
        raise RuntimeError("Axis staging bitwise mismatch: " + phase)
    for key in ("READ", "WRITE"):
        if len(headers[key]) != len(records[key]) or any(
                h[0] != uid or not 1 <= h[1] <= 13 or h[2:] != (1, 1) or
                int(expected[2]) != (1 << (h[1] - 1)) + 2
                for h in headers[key]):
            raise RuntimeError("Invalid Axis header or interior sample: " + phase)
    return expected


def run_q09_pilot(exe, script, prepared, root, clean):
    root.mkdir(exist_ok=False)
    report = {"result": "INCOMPLETE", "phases": {}}
    expected = None
    uid = None
    expected_axis = None
    expected_low = None
    master_re = re.compile(
        r"^\[RC2_Q09_MASTER\] result=COMMITTED pages=1 axis=1 low=1 corner=(\d+) "
        r"uid=(\d+) level=(\d+) high_sample=(\d+) low_sample=(\d+) live_readers=0 scope=FILE_LOAD$")
    ccg_re = re.compile(
        r"^\[RC2_Q09_CCG\] result=MATCH samples=(\d+) mismatch=0 axis_changed=1 "
        r"low_changed=1 outside=0 hash=([0-9a-f]{16}) scope=MODIFIER_CCG$")
    view_re = re.compile(
        r"^\[RC2_Q09_VIEW\] samples=(\d+) level=(\d+) session_bound=([01]) scalar=1$")
    low_re = re.compile(
        r"^\[RC2_RESIDUAL_IO_RECORD\] phase=(READ|WRITE) uid=(\d+) corner=(\d+) sample=(\d+) "
        r"high=([0-9a-f,]+) low=([0-9a-f,]+)$")
    phases = [
        ("q09_prepare", prepared),
        ("q09_seed", root/"q09_prepared.blend"),
        ("q09_reopen", root/"q09_published.blend"),
    ]
    try:
        for phase, input_path in phases:
            env = dict(clean, BSE_RC2_IO_ROOT=str(root), BSE_RC2_IO_PHASE=phase,
                       BSE_RC2_RESIDUAL_IO="TRACE", BSE_RC2_CORRECTED_EVAL="1",
                       BLENDER_MULTIRES_CCG_FULL_BATCH="1")
            original_sha = digest(input_path)
            stdout, stderr = root/(phase+".stdout.log"), root/(phase+".stderr.log")
            row = report["phases"][phase] = {}
            with stdout.open("wb") as out, stderr.open("wb") as err:
                row["exit"] = subprocess.run(
                    [str(exe), "--background", "--factory-startup", "--disable-autoexec",
                     str(input_path), "--python-exit-code", "1", "--python", str(script)],
                    env=env, stdout=out, stderr=err, timeout=600).returncode
            native = root/(phase+".json")
            if native.is_file():
                row["native"] = json.loads(native.read_bytes())
            if row["exit"] or row.get("native", {}).get("result") != "PASS":
                raise RuntimeError("Q09 native phase failed: " + phase)
            if digest(input_path) != original_sha:
                raise RuntimeError("Q09 input fixture modified")
            lines = stdout.read_text(encoding="utf-8", errors="replace").splitlines()
            masters = [master_re.fullmatch(s) for s in lines if s.startswith("[RC2_Q09_MASTER]")]
            views = [ccg_re.fullmatch(s) for s in lines if s.startswith("[RC2_Q09_CCG]")]
            if any(m is None for m in masters + views):
                raise RuntimeError("Q09 native refusal or malformed evidence: " + phase)
            published = [view_re.fullmatch(s) for s in lines if s.startswith("[RC2_Q09_VIEW]")]
            if any(m is None for m in published):
                raise RuntimeError("Q09 malformed published view")
            row["published"] = [m.groups() for m in published]
            row["masters"] = [m.groups() for m in masters]
            row["views"] = [m.groups() for m in views]
            axis_records, _ = axis_evidence(stdout)
            low_records = {"READ": [], "WRITE": []}
            for line in lines:
                match = low_re.fullmatch(line)
                if match:
                    low_records[match[1]].append(match.groups()[1:])
            row["axis_records"], row["low_records"] = axis_records, low_records
            if phase == "q09_prepare":
                uid = row["native"]["uid"]
                if uid <= 0 or masters or views or any(axis_records.values()) or any(low_records.values()):
                    raise RuntimeError("Q09 prepare must start empty")
                continue
            if row["native"]["uid"] != uid or not views or not published:
                raise RuntimeError("Q09 original UID or actual CCG evidence missing")
            if not any(m[3] == "1" for m in published):
                raise RuntimeError("Q09 actual SculptSession binding missing")
            if phase == "q09_seed":
                if len(masters) != 1:
                    raise RuntimeError("Q09 requires one original master transaction")
                corner, actual_uid, level, high_sample, low_sample = map(int, masters[0].groups())
                if (corner <= 0 or actual_uid != uid or not 3 <= level <= 9 or
                        high_sample != (1 << (level-1)) + 2 or low_sample != high_sample+1):
                    raise RuntimeError("Q09 wrong original master identity")
                expected_axis = (str(uid), str(corner), str(high_sample),
                                 "00000000,00000000,3d000000", "3c800000")
                expected_low = (str(uid), str(corner), str(low_sample),
                                "00000000,00000000,00000000", "00000000,00000000,3c000000")
                expected = views[0].groups()
                if not axis_records["WRITE"] or not low_records["WRITE"]:
                    raise RuntimeError("Q09 corrected save missing")
            elif masters:
                raise RuntimeError("Q09 reopen must not reseed")
            if (not axis_records["READ"] or not low_records["READ"] or
                    any(r != expected_axis for r in axis_records["READ"] + axis_records["WRITE"]) or
                    any(r != expected_low for r in low_records["READ"] + low_records["WRITE"])):
                raise RuntimeError("Q09 corrected record persistence mismatch")
            if any(int(m[1]) != int(expected[0]) or int(m[2]) != level for m in published):
                raise RuntimeError("Q09 published view layout mismatch")
            if int(expected[0]) <= 0 or any(m.groups() != expected for m in views):
                raise RuntimeError("Q09 real CCG reconstruction hash changed")
        report["result"] = "PASS"
    except (RuntimeError, ValueError, OSError, KeyError, TypeError, subprocess.TimeoutExpired) as exc:
        report["error"] = str(exc)
    finally:
        (root/"q09_review.json").write_text(json.dumps(report, indent=2)+"\n", encoding="utf-8")
    return report["result"] == "PASS"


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
    axis_expected = None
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
            row["axis_records"], row["axis_headers"] = axis_evidence(stdout)
            row["axis_seed_count"] = stdout.read_text(
                encoding="utf-8", errors="replace").count(
                    "[RC2_AXIS_IO_SEED] rejected=4 attached=1 authority=0")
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
            axis_expected = validate_axis_phase(phase, uid, row, axis_expected)
        if digest(fixture) != fixture_sha:
            raise RuntimeError("Input fixture was modified")
        report["q08_io"] = "PASS"
        report["q09_pilot"] = "PASS" if run_q09_pilot(
            exe, script, root/"prepared.blend", root/"q09", clean) else "FAIL"
        if report["q09_pilot"] != "PASS":
            raise RuntimeError("Q09 original-owner/CCG pilot failed")
        report["result"] = "PASS"
    except (RuntimeError, ValueError, OSError, subprocess.TimeoutExpired) as exc:
        report["error"] = str(exc)
    finally:
        (root/"residual_io_review.json").write_text(json.dumps(report, indent=2)+"\n",
                                                     encoding="utf-8")
    return report["result"] == "PASS"
