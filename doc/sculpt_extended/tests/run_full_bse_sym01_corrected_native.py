# SPDX-License-Identifier: GPL-2.0-or-later
"""Run the bounded corrected symmetry rehearsal on a native installed Blender.

This campaign does not certify full-layer symmetry, actual publication or Undo.
All outputs are in a fresh directory, never overwrite the input installation.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys

SEED = "[BSE_SYM01_SEED] result=SEEDED active_pages=40 other_pages=1 axis=1 low=1 level=3 scope=FILE_LOAD"
PRIVATE = re.compile(r"\[BSE_SYMMETRY_PRIVATE_EXCHANGE\] result=RESTORED faults=3 pages=(\d+) forward_exact=1 reverse_exact=1 normals_exact=1 master_stores=0 authority=0")
ORIGINAL = re.compile(r"\[BSE_SYMMETRY_ORIGINAL_EXCHANGE\] result=RESTORED faults=3 pages=(\d+) forward_exact=1 reverse_exact=1 normals_exact=1 original_slots_restored=1 master_stores=1 live_commit=0 authority=0")
READER = re.compile(r"\[BSE_SYMMETRY_LIVE_READER\] result=UNCHANGED generation=(\d+) bindings=(\d+) overlap=(\d+) retired=0 master_stores=([01]) authority=0")

def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()

def validate(phase, lines):
    def one(pattern):
        found = [m for line in lines if (m := pattern.fullmatch(line))]
        if len(found) != 1:
            raise RuntimeError("missing or duplicate receipt: " + pattern.pattern)
        return tuple(int(v) for v in found[0].groups())
    if phase == "prepare":
        return {}
    if lines.count(SEED) != 1:
        raise RuntimeError("fixture seed missing or duplicate")
    if any("BSE_SYMMETRY_ORIGINAL_RESTORE_FATAL" in x for x in lines):
        raise RuntimeError("fatal restore")
    if phase == "refused":
        if any(p.fullmatch(x) for x in lines for p in (PRIVATE, ORIGINAL, READER)):
            raise RuntimeError("unexpected admitted exchange on refused control")
        if not any("native diagnostic gate required" in x for x in lines):
            raise RuntimeError("wrong refusal reason")
        return {"expected_refusal": True}
    pattern = PRIVATE if phase == "private" else ORIGINAL
    (pages,) = one(pattern)
    generation, bindings, overlap, stores = one(READER)
    if pages < 1 or generation < 1 or bindings < 1 or stores != int(phase == "original"):
        raise RuntimeError("vacuous or wrong-scope receipt")
    if phase == "original" and (bindings != 1 or overlap):
        raise RuntimeError("original reader overlap")
    if any((ORIGINAL if phase == "private" else PRIVATE).fullmatch(x) for x in lines):
        raise RuntimeError("mixed exchange routes")
    return {"pages": pages, "generation": generation, "bindings": bindings,
            "overlap": overlap, "master_stores": stores}

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--blender", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--timeout", type=int, default=300)
    args = parser.parse_args()
    blender = args.blender.resolve(strict=True)
    root = args.out.resolve()
    root.mkdir(parents=True, exist_ok=False)
    worker = Path(__file__).with_name("full_bse_sym01_corrected_native.py")
    clean = {k:v for k,v in os.environ.items() if not k.startswith(
        ("BLENDER_MULTIRES_", "BLENDER_SCULPT_", "T1539_", "BSE_", "BLENDER_LAYER_"))}
    report = {"result": "INCOMPLETE", "scope": "BOUNDED_CORRECTED_REHEARSAL",
              "blender": str(blender), "blender_sha256": digest(blender), "phases": {},
              "full_symmetry_certified": False, "publication_certified": False,
              "undo_certified": False}
    for phase in ("prepare", "private", "original", "refused"):
        env = dict(clean, BSE_SYM01_ROOT=str(root), BSE_SYM01_PHASE=phase,
                   BLENDER_SCULPT_SYMMETRY_REFERENCE_V01="1")
        command = [str(blender), "--background", "--factory-startup"]
        if phase != "prepare":
            command.append(str(root / "prepared.blend"))
            env.update(BSE_SYM01_CORRECTED_SEED="1", T1539_AUDIT11_FIXTURE="1",
                       BSE_RC2_CORRECTED_EVAL="1", BLENDER_MULTIRES_READER_CENSUS_RC2="1",
                       BLENDER_MULTIRES_LIFETIME_PROBE_T1539="1",
                       BLENDER_MULTIRES_MASTER_GENERATIONS_T1539="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_PREFLIGHT="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_RESPONSE="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_ISOLATE="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_TARGET="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_SOLVE_LOW="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_SOLVE_HIGH="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_WHOLE="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_EXCHANGE=(
                           "ORIGINAL_RESTORE" if phase == "original" else "1"))
            if phase != "refused":
                env["BLENDER_MULTIRES_MUTATION_BATCH_PROBE_T1539"] = "1"
        command += ["--python-exit-code", "1", "--python", str(worker)]
        row = report["phases"][phase] = {"result": "INCOMPLETE", "command": command}
        try:
            input_path = root / "prepared.blend"
            before = digest(input_path) if phase != "prepare" else None
            with (root / (phase + ".log")).open("wb") as stream:
                proc = subprocess.run(command, env=env, stdout=stream, stderr=subprocess.STDOUT,
                                      timeout=args.timeout, check=False)
            row["returncode"] = proc.returncode
            native = json.loads((root / (phase + ".json")).read_text(encoding="utf-8"))
            row["native"] = native
            if proc.returncode or native["result"] != "PASS":
                raise RuntimeError("worker failed")
            row["receipts"] = validate(phase, (root / (phase + ".log")).read_text(
                encoding="utf-8", errors="replace").splitlines())
            if before is not None and digest(input_path) != before:
                raise RuntimeError("fixture input changed")
            row["result"] = "PASS"
        except Exception as exc:
            row["result"] = "FAIL"
            row["error"] = repr(exc)
        (root / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        if phase == "prepare" and row["result"] != "PASS":
            break
    report["result"] = "PASS" if len(report["phases"]) == 4 and all(
        row["result"] == "PASS" for row in report["phases"].values()) else "FAIL"
    (root / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))
    return int(report["result"] != "PASS")

if __name__ == "__main__":
    sys.exit(main())
