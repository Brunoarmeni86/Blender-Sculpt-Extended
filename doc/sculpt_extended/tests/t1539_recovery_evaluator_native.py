# SPDX-License-Identifier: GPL-2.0-or-later
"""Fresh evaluator test after verified detached replay. Never saves a blend."""
import bpy
import hashlib
import json
import os
import sys
import traceback
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from audit03_surface_compare import compare, fresh_recovery_mask_coverage


def sha(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1024*1024), b""):
            h.update(chunk)
    return h.hexdigest()


def run():
    try:
        if os.environ.get("BLENDER_T1539_RECOVERY_EVALUATOR_FIXTURE") != "1":
            raise RuntimeError("Explicit disposable evaluator fixture required")
        root = Path(os.environ["T1539_RECOVERY_EVALUATOR_CAMPAIGN"]).resolve()
        identity = json.loads((root/"identity.json").read_text(encoding="utf-8-sig"))
        build = bpy.app.build_hash.decode("ascii")
        if identity["source_head"] != identity["binary_source_head"] or not identity["source_head"].startswith(build):
            raise RuntimeError("Evaluator binary identity mismatch")
        if sha(bpy.app.binary_path).lower() != identity["binary_sha256"].lower():
            raise RuntimeError("Evaluator executable differs from campaign")
        gate = json.loads((root/"AUDIT04_VALIDATION.json").read_text(encoding="utf-8-sig"))
        recovery = gate["phases"]["RECOVERY_FATAL"]
        replay = recovery["detached_replay"]
        if recovery["result"] != "PASS_DIAGNOSTIC" or replay["result"] != "PASS_DETACHED_REPLAY":
            raise RuntimeError("No verified detached replay")
        raw = Path(os.environ["T1539_RECOVERY_EVALUATOR_RAW"]).resolve()
        template = raw/"RECOVERY_CONTROL/recovery-template.blend"
        candidate = raw/"RECOVERY_FATAL/detached-replay/candidate.mdm"
        metadata = json.loads((root/"RECOVERY_CONTROL/recovery_template.json").read_text(encoding="utf-8"))
        if (Path(bpy.data.filepath).resolve() != template or sha(candidate) != replay["candidate_sha256"]
                or sha(template) != metadata["sha256"] or metadata["build_hash"] != build
                or bpy.context.active_object is None
                or bpy.context.active_object.name != metadata["object"]):
            raise RuntimeError("Template or candidate identity mismatch")
        if bpy.context.mode != "OBJECT":
            if bpy.ops.object.mode_set(mode="OBJECT") != {"FINISHED"}:
                raise RuntimeError("Cannot enter Object mode on disposable template")
        out = raw/"RECOVERY_EVALUATOR"
        out.mkdir(exist_ok=False)
        reference, recovered = out/"reference.mrgeo", out/"recovered.mrgeo"
        result = bpy.ops.sculpt.multires_base_fingerprint(
            label="detached_evaluator", recovery_evaluator_input=str(candidate),
            recovery_evaluator_reference=str(reference), recovery_evaluator_candidate=str(recovered))
        if result != {"FINISHED"}:
            raise RuntimeError("Detached evaluator refused")
        metrics = compare(reference,recovered)
        if not metrics["exact_geometry"] or not metrics["exact_protection"]:
            raise RuntimeError("Fresh evaluator coordinate/mask mismatch")
        report = {"result":"PASS_FRESH_EVALUATOR", "metrics":metrics,
                  "build_hash":bpy.app.build_hash.decode("ascii"),
                  "candidate_sha256":sha(candidate), "visibility_scope":"not_evaluated",
                  "channels": {
                      "geometry": "PASS_EXACT",
                      "mask": fresh_recovery_mask_coverage(metrics),
                      "visibility": "NOT_TESTED",
                      "polypaint": "NOT_TESTED",
                      "face_sets": "NOT_TESTED",
                      "fresh_sculpt_session": "NOT_TESTED",
                  },
                  "native_owner_replaced":False,"recovery_authorized":False,
                  "production_authority":False}
        report["template_sha256"] = sha(template)
        (root/"RECOVERY_EVALUATOR/evaluator.json").write_text(
            json.dumps(report,indent=2,allow_nan=False),encoding="utf-8")
        print("T1539_RECOVERY_EVALUATOR_COMPLETE",flush=True)
        sys.stdout.flush()
        sys.stderr.flush()
        os._exit(0)
    except Exception:
        traceback.print_exc()
        sys.stdout.flush()
        sys.stderr.flush()
        os._exit(1)


if __name__=="__main__":
    bpy.app.timers.register(run,first_interval=1.0)
