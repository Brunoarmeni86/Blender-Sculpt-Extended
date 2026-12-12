"""Host-Python launcher for the frozen FULL BSE native compile checkpoint.

No build or source changes. Run with ordinary Python 3 (not bpy):
  python full_bse_native_sep_campaign.py --blender PATH_TO_BLENDER.exe --output NEW_DIRECTORY
Add --q0-only to check the installed binary and startup first.
All subprocesses are fresh, fixture outputs are disposable, no user .blend
is opened. The corrected Axis/Low probes require different real fixtures
and remain NOT_RUN here.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time

FROZEN_SOURCE = "f2d9c5d69034a80b0d0ae7994f21ebf1c260dbcf"


def sha256(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blender", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--source", default=FROZEN_SOURCE)
    parser.add_argument("--timeout", type=int, default=600)
    parser.add_argument("--q0-only", action="store_true")
    args = parser.parse_args()
    blender = args.blender.resolve(strict=True)
    require(blender.is_file(), "Blender executable required")
    require(re.fullmatch(r"[a-fA-F0-9]{40}", args.source), "full source commit SHA required")
    require(args.timeout > 0, "positive timeout required")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    scripts = Path(__file__).resolve().parent
    seed = scripts / "full_bse_separate_seed_native.py"
    fixture = scripts / "full_bse_separate_layer_fixture.py"
    undo_fixture = scripts / "full_bse_separate_undo_native.py"
    manifest = {
        "result": "INCOMPLETE", "expected_source": args.source.lower(),
        "binary": str(blender), "binary_sha256": sha256(blender),
        "script_sha256": {}, "cases": {},
        "scope": "Q0 startup, noncorrected disconnected Q2-SEP and explicit memfile Undo/Redo only",
        "not_run": ["corrected publication", "Axis/Low numerical probes",
                    "connected cuts", "interactive Edit Mode Undo/Redo", "animated layers", "full qualification"],
    }
    receipt = out / "campaign.json"

    def save():
        receipt.write_text(json.dumps(manifest, indent=2), encoding="utf-8")

    def run(name, argv, extra_env=None):
        env = os.environ.copy()
        for key in list(env):
            # Clear inherited experimental tuning, diagnostic and fixture
            # flags; leave OS/toolchain/GPU configuration intact.
            if key.upper().startswith(("BLENDER_MULTIRES_", "BLENDER_SCULPT_",
                                       "BLENDER_CYCLES_BAKE_", "T1539_", "BSE_")):
                del env[key]
        env.update(extra_env or {})
        command = [str(blender), "--background", "--factory-startup",
                   "--disable-autoexec", "--python-exit-code", "1", *argv]
        case = {"status": "RUNNING", "command": command, "flags": extra_env or {}}
        manifest["cases"][name] = case
        save()
        start = time.monotonic()
        log = out / (name + ".log")
        try:
            with log.open("wb") as stream:
                proc = subprocess.run(command, env=env, stdout=stream, stderr=subprocess.STDOUT,
                                      timeout=args.timeout, cwd=out, check=False)
            case["exit_code"] = proc.returncode
            require(proc.returncode == 0, f"{name}: exit {proc.returncode}; see {log}")
            case["status"] = "EXIT_OK_UNVERIFIED"
            return case, log
        except Exception as exc:
            case.update(status="FAIL", error=str(exc))
            raise
        finally:
            case["seconds"] = time.monotonic() - start
            save()

    try:
        # The installed binary must identify the frozen source, not merely
        # report a plausible Blender version.
        startup_file = out / "startup.json"
        expr = ("import bpy,json,pathlib; "
                "h=bpy.app.build_hash; "
                "d=dict(version=bpy.app.version_string,"
                "build_hash=h.decode() if isinstance(h,bytes) else str(h),"
                "multires_layer_add=bpy.ops.sculpt.multires_layer_add.get_rna_type().identifier,"
                "multires_shrinkwrap_bake=bpy.ops.sculpt.multires_shrinkwrap_bake.get_rna_type().identifier); "
                f"pathlib.Path({str(startup_file)!r}).write_text(json.dumps(d),encoding='utf-8')")
        case, _ = run("Q0_startup", ["--python-expr", expr])
        startup = json.loads(startup_file.read_text(encoding="utf-8"))
        actual = startup["build_hash"].lower()
        require(re.fullmatch(r"[0-9a-f]{7,40}", actual) and
                args.source.lower().startswith(actual), f"native source hash mismatch: {actual}")
        require(startup["multires_layer_add"] == "SCULPT_OT_multires_layer_add" and
                startup["multires_shrinkwrap_bake"] == "SCULPT_OT_multires_shrinkwrap_bake",
                "required BSE RNA operators missing")
        case.update(status="PASS", native=startup)
        save()
        if not args.q0_only:
            for script in (Path(__file__).resolve(), seed, fixture, undo_fixture):
                manifest["script_sha256"][script.name] = sha256(script)
            source = out / "source.blend"
            case, log = run("Q2SEP_seed", ["--python", str(seed), "--", "--output", str(source)])
            seeded = json.loads(source.with_suffix(".seed.json").read_text(encoding="utf-8"))
            require(seeded["result"] == "PASS" and min(seeded["max_effect_per_island"]) > 1e-4
                    and seeded["sha256"] == sha256(source)
                    and "BSE_SEPARATE_SEED PASS" in log.read_text(encoding="utf-8", errors="replace"),
                    "invalid or vacuous seed receipt")
            case.update(status="PASS", seed=seeded)
            save()
            for name, mode, object_mode, flags in (
                ("Q2SEP_selected", "SELECTED", False, {}),
                ("Q2SEP_material", "MATERIAL", False, {}),
                ("Q2SEP_loose", "LOOSE", False, {}),
                ("Q2SEP_object_material", "MATERIAL", True, {}),
                ("Q2SEP_object_loose", "LOOSE", True, {}),
                ("Q2SEP_selected_prepare", "SELECTED", False, {"BLENDER_MULTIRES_SEPARATE_PREPARE_V01": "1"}),
            ):
                target = out / (name + ".blend")
                case, log = run(name, [str(source), "--python", str(fixture), "--",
                                       "--object", seeded["object"], "--faces", "0,1,2,3",
                                       "--type", mode, "--output", str(target),
                                       "--disconnected", *(["--object-mode"] if object_mode else [])], flags)
                rows = json.loads(target.with_suffix(".separate.json").read_text(encoding="utf-8"))
                require(target.is_file() and len(rows) == 2 and
                        len({row["name"] for row in rows}) == 2 and
                        all(re.fullmatch(r"[a-f0-9]{64}", row["hr_hash"]) and
                            re.fullmatch(r"[a-f0-9]{64}", row["l0_hash"]) and
                            row["max_source_vertex_distance"] <= 1e-4 and
                            row["strict_disconnected"]["corner_partition"] is True and
                            row["strict_disconnected"]["oriented_face_partition"] is True and
                            all(0 <= row["strict_disconnected"][state] <= 1e-4
                                for state in ("full", "muted", "negative", "fractional", "zero", "l0"))
                            and len(row["corner_ids"]) == len(set(row["corner_ids"])) > 0
                            for row in rows) and
                        not set(rows[0]["corner_ids"]).intersection(rows[1]["corner_ids"]) and
                        set(rows[0]["corner_ids"]).union(rows[1]["corner_ids"]) ==
                            set(seeded["corner_ids"]) and
                        sorted(tuple(c) for row in rows for c in row["face_cycles"]) ==
                            sorted(tuple(c) for c in seeded["face_cycles"]),
                        f"{name}: missing or invalid parity receipt")
                output = log.read_text(encoding="utf-8", errors="replace")
                require("PASS: native fixture subset geometry" in output, f"{name}: missing PASS marker")
                if flags:
                    require("partition=1 corrected=0 native_rebase=1 channels_exact=1 publish=0" in output,
                            "detached probe did not actually execute")
                require(sha256(source) == seeded["sha256"], "source fixture changed")
                case.update(status="PASS", outputs=rows, blend_sha256=sha256(target))
                save()
            for mode in ("MATERIAL", "LOOSE"):
                name = "Q2SEP_memfile_undo_" + mode.lower()
                target = out / (name + ".json")
                case, log = run(name, [str(source), "--python", str(undo_fixture), "--",
                                       "--object", seeded["object"], "--type", mode,
                                       "--output", str(target)])
                undo = json.loads(target.read_text(encoding="utf-8"))
                require(undo["result"] == "PASS_EXPLICIT_MEMFILE" and undo["mode"] == mode and
                        undo["cycles"] == [{"cycle": i, "undo": "PASS", "redo": "PASS"}
                                            for i in range(1,4)] and
                        0 <= undo["surface_error"] <= 1e-4 and
                        len(undo["before"]["objects"]) == 1 and len(undo["after"]["objects"]) == 2 and
                        "BSE_SEPARATE_MEMFILE_UNDO PASS" in log.read_text(encoding="utf-8", errors="replace"),
                        f"{name}: missing or invalid explicit memfile Undo receipt")
                require(sha256(source) == seeded["sha256"], "source fixture changed")
                case.update(status="PASS", undo_receipt_sha256=sha256(target), cycles=undo["cycles"])
                save()
        else:
            manifest["not_run"].extend(["Q2-SEP seed and Separate modes", "explicit memfile Undo/Redo"])
        require(sha256(blender) == manifest["binary_sha256"], "binary changed during campaign")
        manifest["result"] = "PASS_Q0_ONLY" if args.q0_only else "PASS_BOUNDED_Q0_Q2SEP"
    except Exception as exc:
        manifest.update(result="FAIL", error=f"{type(exc).__name__}: {exc}")
        for case in manifest["cases"].values():
            if case["status"] in ("RUNNING", "EXIT_OK_UNVERIFIED"):
                case["status"] = "FAIL"
        raise
    finally:
        save()
        print(f"Native campaign receipt: {receipt}")


if __name__ == "__main__":
    main()
