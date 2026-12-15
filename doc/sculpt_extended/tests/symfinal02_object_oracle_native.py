# SPDX-License-Identifier: GPL-2.0-or-later
"""Read-only, pinned-file Object/CCG numerical diagnostic for SYMFINAL02 B1."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import sys

MARK = "[BSE_SYM02_OBJECT_ORACLE]"
ROW = re.compile(
    r"\[BSE_SYM02_OBJECT_ORACLE\] result=(EXACT|MISMATCH|VACUOUS) "
    r"vertices=(\d+) faces=(\d+) samples=(\d+) changed_vertices=(\d+) "
    r"mismatch_slots=(\d+) shared_mismatch_slots=(\d+) first_slot=(-?\d+) "
    r"max_abs=(\S+) publish=0 authority=0")
REFUSAL = re.compile(
    r"\[BSE_SYM02_OBJECT_ORACLE\] result=REFUSED reason=([a-z_]+) publish=0 authority=0")


def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def parse_receipts(lines):
    rows = []
    for line in lines:
        if not line.startswith(MARK):
            continue
        if refusal := REFUSAL.fullmatch(line):
            rows.append({"result": "REFUSED", "reason": refusal[1]})
            continue
        m = ROW.fullmatch(line)
        if not m:
            raise ValueError("malformed Object oracle receipt")
        status = m[1]
        vertices, faces, samples, changed, mismatch, shared, first = map(int, m.groups()[1:8])
        max_abs = float(m[9])
        if not (0 < vertices <= samples == 1000 and faces == 640 and
                0 <= changed <= vertices and 0 <= shared <= mismatch <= samples and
                math.isfinite(max_abs) and max_abs >= 0 and
                ((first == -1) if mismatch == 0 else (0 <= first < samples)) and
                (status == ("VACUOUS" if changed == 0 else "MISMATCH" if mismatch else "EXACT")) and
                (mismatch != 0 or max_abs == 0)):
            raise ValueError("inconsistent Object oracle receipt")
        rows.append(dict(result=status, vertices=vertices, faces=faces, samples=samples,
                         changed_vertices=changed, mismatch_slots=mismatch,
                         shared_mismatch_slots=shared, first_slot=first, max_abs=max_abs))
    if not rows:
        raise ValueError("no native Object oracle receipt")
    return rows


def worker(receipt):
    import bpy
    route = os.environ.get("BSE_SYM02_OBJECT_ORACLE")
    if not bpy.app.background or route not in ("1","RENDER"):
        raise RuntimeError("disposable background oracle only")
    obj = bpy.data.objects.get("SYM01_CORRECTED_DISPOSABLE")
    if obj is None or obj.type != "MESH" or obj.mode != "OBJECT":
        raise RuntimeError("published fixture Object mode required")
    if len(obj.modifiers) != 1 or len(obj.data.vertices) != 12 or len(obj.data.loops) != 40:
        raise RuntimeError("wrong fixture extent")
    m = obj.modifiers[0]
    if (m.name != "RC2_Q09_CORRECTED_FIXTURE" or m.type != "MULTIRES" or
            m.total_levels != 3 or m.levels != 3 or len(m.sculpt_layers) != 2 or
            not any(x.residual_stage_count > 0 for x in m.sculpt_layers)):
        raise RuntimeError("no persisted corrected fixture")
    # The numerical comparison is native and detached; the evaluated
    # RNA mesh must still be the explicitly unsupported coarse fallback.
    bpy.context.view_layer.update()
    ev = obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    if len(ev.data.vertices) != len(obj.data.vertices):
        raise RuntimeError("unexpected publication of Object oracle")
    if route == "RENDER":
        from mathutils import Vector
        # Exercise the actual render graph, not a viewport graph labelled
        # render by Python. The image is intentionally NOT the high-res
        # reference: the detached native receipt is the only oracle.
        scene = bpy.context.scene
        camera = bpy.data.objects.new("SYM02_RENDER_CAMERA", bpy.data.cameras.new("SYM02_RENDER_CAMERA"))
        scene.collection.objects.link(camera)
        camera.location = (4, -6, 3)
        camera.rotation_euler = (Vector((0,0,0))-camera.location).to_track_quat("-Z","Y").to_euler()
        scene.camera = camera
        m.render_levels = 3
        scene.render.engine = "CYCLES"
        scene.cycles.device = "CPU"
        scene.cycles.samples = 1
        scene.render.resolution_x = scene.render.resolution_y = 32
        scene.render.resolution_percentage = 100
        if bpy.ops.render.render("EXEC_DEFAULT", write_still=False) != {"FINISHED"}:
            raise RuntimeError("actual render graph did not finish")
    report = {"result": "PASS", "build_hash": bpy.app.build_hash.decode("ascii"),
              "route": "RENDER" if route == "RENDER" else "OBJECT",
              "object_fallback_vertices": len(obj.data.vertices), "publication": False}
    Path(receipt).write_text(json.dumps(report, indent=2), encoding="utf-8")


def main():
    from full_bse_sym01_process import run_native
    from run_full_bse_sym01_native import build_hash_matches
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--blender", type=Path, required=True)
    ap.add_argument("--fixture", type=Path, required=True,
                    help="published.blend from a successful disposable corrected campaign")
    ap.add_argument("--expected-fixture", required=True, help="SHA256 of that file")
    ap.add_argument("--expected-binary", required=True)
    ap.add_argument("--expected-build-hash", required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--timeout", type=int, default=300)
    ap.add_argument("--route", choices=("OBJECT","RENDER"), default="OBJECT")
    args = ap.parse_args()
    blender = args.blender.resolve(strict=True)
    fixture = args.fixture.resolve(strict=True)
    root = args.out.resolve()
    root.mkdir(parents=True, exist_ok=False)
    report = {"result": "DIAGNOSTIC_FAIL", "native_qualification": False,
              "production_publication_certified": False, "route": args.route}
    try:
        if fixture.name != "published.blend" or digest(fixture) != args.expected_fixture:
            raise RuntimeError("fixture identity mismatch")
        if digest(blender) != args.expected_binary or not build_hash_matches(
                args.expected_build_hash, args.expected_build_hash):
            raise RuntimeError("binary or full source identity mismatch")
        report.update(fixture_sha256=args.expected_fixture, binary_sha256=args.expected_binary,
                      expected_build_hash=args.expected_build_hash)
        clean = {k:v for k,v in os.environ.items() if not k.upper().startswith(
            ("BLENDER_MULTIRES_", "BLENDER_SCULPT_", "T1539_", "BSE_", "BLENDER_LAYER_"))}
        cfg, tmp = root / "config", root / "temp"
        cfg.mkdir()
        tmp.mkdir()
        clean.update(BLENDER_USER_CONFIG=str(cfg), TEMP=str(tmp), TMP=str(tmp), TMPDIR=str(tmp),
                     BSE_RC2_CORRECTED_EVAL="1", T1539_AUDIT11_FIXTURE="1",
                     BLENDER_MULTIRES_READER_CENSUS_RC2="1",
                     BSE_SYM02_OBJECT_ORACLE="RENDER" if args.route == "RENDER" else "1")
        receipt = root / "worker.json"
        command = [str(blender), "--background", "--factory-startup", "--disable-autoexec",
                   str(fixture), "--python-exit-code", "1", "--python",
                   str(Path(__file__).resolve()), "--", "--worker", str(receipt)]
        report["command"] = command
        with (root / "oracle.log").open("wb") as stream:
            report["exit_code"] = run_native(command, stream=stream, env=clean,
                timeout=args.timeout, telemetry=report.setdefault("process", {}))
        lines = (root / "oracle.log").read_text(encoding="utf-8", errors="replace").splitlines()
        report["receipts"] = parse_receipts(lines)
        context = f"[BSE_SYM02_EVAL_CONTEXT] route={args.route} render_flag={int(args.route == 'RENDER')} level=3 topology_exact=1 publish=0 authority=0"
        contexts = [x for x in lines if x.startswith("[BSE_SYM02_EVAL_CONTEXT]")]
        report["contexts"] = contexts
        if not contexts or any(x != context for x in contexts) or len(contexts) != len(
                [x for x in report["receipts"] if x["result"] != "REFUSED"]):
            raise RuntimeError("missing or inconsistent actual modifier evaluation-context receipt")
        report["worker"] = json.loads(receipt.read_text(encoding="utf-8"))
        report["crash_files"] = [str(p.relative_to(root)) for p in tmp.rglob("*")
                                  if p.is_file() and "crash" in p.name.lower()]
        report["binary_unchanged"] = digest(blender) == args.expected_binary
        report["fixture_unchanged"] = digest(fixture) == args.expected_fixture
        if (report["exit_code"] == 0 and report["worker"]["result"] == "PASS" and
                build_hash_matches(report["worker"]["build_hash"], args.expected_build_hash) and
                report["worker"]["publication"] is False and report["worker"]["route"] == args.route and
                report["binary_unchanged"] and
                report["fixture_unchanged"] and not report["crash_files"] and
                all(x["result"] == "EXACT" for x in report["receipts"])):
            report["result"] = "DIAGNOSTIC_PASS"
    except Exception as exc:
        report["error"] = repr(exc)
    finally:
        (root / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))
    return int(report["result"] != "DIAGNOSTIC_PASS")


if __name__ == "__main__":
    if "--" in sys.argv and sys.argv[sys.argv.index("--")+1:sys.argv.index("--")+2] == ["--worker"]:
        worker(sys.argv[sys.argv.index("--")+2])
    else:
        raise SystemExit(main())
