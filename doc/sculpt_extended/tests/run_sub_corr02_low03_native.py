# SPDX-License-Identifier: GPL-2.0-or-later
"""Native LOW03 probe runner. Requires a built Blender and a persisted corrected fixture.

This qualifies actual probe execution/refusal, not exact corrected subdivision.
Never saves the input file or promotes the geometry-only carrier.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def worker():
    import bpy
    obj = bpy.data.objects.get("SeparateSource")
    require(obj is not None and obj.type == "MESH" and obj.mode == "OBJECT",
            "expected corrected Object-mode fixture SeparateSource")
    require(len(obj.modifiers) == 1, "single modifier required")
    mod = obj.modifiers[0]
    require(mod.type == "MULTIRES", "Multires required")

    def snapshot():
        attr = obj.data.attributes.get(".sculpt_layer_corner_id_v2")
        require(attr is not None and attr.domain == "CORNER", "corner IDs absent")
        return {
            "levels": [mod.total_levels, mod.levels, mod.sculpt_levels, mod.render_levels],
            "layers": [(layer.name, layer.sculpt_uid, layer.residual_stage_count)
                       for layer in mod.sculpt_layers],
            "ids": [item.value for item in attr.data],
            "vertices": [tuple(v.co) for v in obj.data.vertices],
            "polygons": [tuple(p.vertices) for p in obj.data.polygons],
        }

    before = snapshot()
    require(sum(layer[2] for layer in before["layers"]) > 0, "Low seed absent")
    require(2 <= mod.total_levels < 9, "fixture outside bounded native probe")
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    try:
        result = sorted(bpy.ops.object.multires_subdivide(
            modifier=mod.name, mode="CATMULL_CLARK"))
    except RuntimeError as err:
        result = ["REFUSED", str(err)]
    require(snapshot() == before, "RNA-visible original changed despite refusal")
    print("[LOW03_NATIVE_WORKER] original_unchanged=1 result=" + json.dumps(result),
          flush=True)


def marker(log, tag):
    lines = re.findall(r"^\[" + re.escape(tag) + r"\] ([^\r\n]*)", log, re.M)
    require(len(lines) == 1, f"expected one {tag}, found {len(lines)}")
    fields = dict(re.findall(r"(\w+)=(-?\d+)", lines[0]))
    return {key: int(value) for key, value in fields.items()}


def evaluate(log, transfer, reader_probe=False, high_stage=False, residual_probe=False,
             full_probe=False, solve_probe=False, stack_probe=False):
    source = marker(log, "SUBCORR02_LOW03_SOURCE")
    target = marker(log, "SUBCORR02_LOW03_TRANSFER")
    require(source.get("valid") == 1 and source.get("snapshots_valid") == 1 and
            source.get("samples", 0) > 0 and
            source.get("expected_low", 0) > 0 and
            source.get("bound_low") == source.get("expected_low") and
            source.get("published") == 0, "source probe not qualified")
    require(target.get("requested") == int(transfer) and
            target.get("valid") == int(transfer) and
            target.get("geometry_only") == 1 and target.get("rebase") == 0 and
            target.get("published") == 0 and
            target.get("target_level") == source.get("level", -2) + 1,
            "transfer marker invalid")
    require("[LOW03_NATIVE_WORKER] original_unchanged=1" in log,
            "missing RNA refusal witness")
    report = {"source": source, "transfer": target, "publication_allowed": False}
    if reader_probe:
        require(transfer, "reader probe requires target transfer")
        layer_summary = marker(log, "SUBCORR02_NATIVE_LAYERS")
        lines = re.findall(r"^\[SUBCORR04_B43_READERS\] ([^\r\n]*)", log, re.M)
        receipts = [{key: int(value) for key, value in re.findall(r"(\w+)=(-?\d+)", line)}
                    for line in lines]
        require(layer_summary.get("valid") == 1 and
                layer_summary.get("published") == 0 and
                len(receipts) == layer_summary.get("corrected_layers_skipped", -1) and
                len(receipts) > 0, "missing or incomplete native layer reader census")
        source_level = source["level"]
        target_level = target["target_level"]
        require(2 <= source_level < target_level <= 9, "invalid reader lattice levels")
        source_side = (1 << (source_level - 1)) + 1
        target_side = (1 << (target_level - 1)) + 1
        corners, remainder = divmod(source["samples"], source_side ** 2)
        require(corners > 0 and remainder == 0, "invalid reader lattice extent")
        seen = set()
        for item in receipts:
            uid = item.get("uid", 0)
            require(uid > 0 and uid not in seen and item.get("valid") == 1 and
                    item.get("source_level") == source_level and
                    item.get("target_level") == target_level and
                    item.get("source_samples") == source["samples"] and
                    item.get("target_samples") == corners * target_side ** 2 and
                    item.get("rebase") == 0 and item.get("published") == 0,
                    "invalid reader census receipt")
            seen.add(uid)
        report["reader_probe"] = receipts
    if high_stage:
        require(transfer, "High staging requires target transfer")
        layer_summary = marker(log, "SUBCORR02_NATIVE_LAYERS")
        summary = marker(log, "SUBCORR04_B43_HIGH_STAGE")
        lines = re.findall(r"^\[SUBCORR04_B43_HIGH\] ([^\r\n]*)", log, re.M)
        high = [{key: int(value) for key, value in re.findall(r"(\w+)=(-?\d+)", line)}
                for line in lines]
        expected = layer_summary.get("evaluated", -1) + layer_summary.get(
            "corrected_layers_skipped", -1)
        require(layer_summary.get("valid") == 1 and layer_summary.get("published") == 0 and
                summary.get("valid") == 1 and summary.get("published") == 0 and
                expected > 0 and summary.get("layers") == expected == len(high),
                "incomplete detached High stage")
        uids = set()
        for item in high:
            uid = item.get("uid", 0)
            require(uid > 0 and uid not in uids and item.get("valid") == 1 and
                    item.get("target_level") == target["target_level"] and
                    item.get("rebase") == 0 and item.get("published") == 0,
                    "invalid High staging receipt")
            uids.add(uid)
        if reader_probe:
            require({item["uid"] for item in report["reader_probe"]} <= uids,
                    "reader UID absent from High stage")
        report["high_stage"] = high
    if residual_probe:
        require(high_stage and transfer, "residual probe requires detached High transfer")
        layer_summary = marker(log, "SUBCORR02_NATIVE_LAYERS")
        lines = re.findall(r"^\[SUBCORR04_B43_RESIDUAL\] ([^\r\n]*)", log, re.M)
        residual = [{key: int(value) for key, value in re.findall(r"(\w+)=(-?\d+)", line)}
                    for line in lines]
        require(len(residual) == layer_summary.get("corrected_layers_skipped", -1)
                and len(residual) > 0, "missing corrected-layer residual census")
        high_uids = {item["uid"] for item in report["high_stage"]}
        seen = set()
        for item in residual:
            uid = item.get("uid", 0)
            require(uid in high_uids and uid not in seen and item.get("valid") == 1 and
                    0 <= item.get("axis", -1) <= 512 and
                    item.get("samples") == source["samples"] and
                    item.get("coincident_only") == 1 and item.get("low_solved") == 0 and
                    item.get("published") == 0, "invalid coincident residual receipt")
            seen.add(uid)
        if reader_probe:
            require(seen == {item["uid"] for item in report["reader_probe"]},
                    "residual and reader UID census differ")
        report["coincident_residual"] = residual
    if full_probe or solve_probe:
        require(full_probe and residual_probe and high_stage and transfer,
                "full residual or solve requires detached native transfer")
        require(2 <= source["level"] < target["target_level"] <= 9,
                "invalid full residual lattice levels")
        source_side = (1 << (source["level"] - 1)) + 1
        target_side = (1 << (target["target_level"] - 1)) + 1
        corners, remainder = divmod(source["samples"], source_side ** 2)
        require(corners > 0 and remainder == 0, "invalid source extent")
        expected = corners * target_side ** 2
        lines = re.findall(r"^\[SUBCORR04_B43_FULL_RESIDUAL\] ([^\r\n]*)", log, re.M)
        full = [{key: int(value) for key, value in re.findall(r"(\w+)=(-?\d+)", line)}
                for line in lines]
        expected_uids = {item["uid"] for item in report["coincident_residual"]}
        seen = set()
        for item in full:
            uid = item.get("uid", 0)
            require(uid in expected_uids and uid not in seen and item.get("valid") == 1 and
                    item.get("samples") == expected and
                    item.get("inserted") == expected - source["samples"] and
                    item.get("low_solved") == int(solve_probe) and
                    0 <= item.get("low", -1) <= 512 and
                    (solve_probe or item["low"] == 0) and item.get("published") == 0,
                    "invalid full residual or native Low replay receipt")
            seen.add(uid)
        require(seen == expected_uids, "incomplete full residual census")
        report["full_residual"] = full
        report["isolated_low_replay"] = bool(solve_probe)
    if stack_probe:
        require(solve_probe and full_probe and residual_probe and high_stage and transfer,
                "stack probe requires complete isolated Low replay")
        summary = marker(log, "SUBCORR04_B43_STACK")
        count = len(report["high_stage"])
        source_side = (1 << (source["level"] - 1)) + 1
        target_side = (1 << (target["target_level"] - 1)) + 1
        corners, remainder = divmod(source["samples"], source_side ** 2)
        expected_states = 4 + 7 * count
        expected_samples = expected_states * corners * target_side ** 2
        require(1 <= count <= 4 and corners > 0 and remainder == 0 and
                summary.get("valid") == 1 and summary.get("layers") == count and
                summary.get("states") == expected_states and
                summary.get("samples") == expected_samples and
                summary.get("stitched") == 1 and summary.get("published") == 0,
                "incomplete independent native stack witness")
        report["stack_probe"] = summary
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blender", type=Path, required=True)
    parser.add_argument("--blend", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=300)
    parser.add_argument("--b43-reader-probe", action="store_true",
                        help="also measure bounded dense High-only native reader footprints")
    parser.add_argument("--b43-high-stage", action="store_true",
                        help="require independent native High outputs for every layer")
    parser.add_argument("--b43-residual-probe", action="store_true",
                        help="measure native isolated High/Axis residual at coincident samples")
    parser.add_argument("--b43-full-residual-probe", action="store_true",
                        help="include all inserted target samples via native geometry carriers")
    parser.add_argument("--b43-solve-probe", action="store_true",
                        help="attempt bounded isolated native Low solving and replay")
    parser.add_argument("--b43-stack-probe", action="store_true",
                        help="require isolated solves and independent stitched strength/visibility witnesses")
    args = parser.parse_args()
    blender = args.blender.resolve(strict=True)
    blend = args.blend.resolve(strict=True)
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    initial = hashlib.sha256(blend.read_bytes()).hexdigest()
    report = {"fixture_sha256": initial, "production_authority": False, "cases": {}}
    try:
        for name, transfer in (("SOURCE", False), ("TRANSFER", True)):
            env = dict(os.environ)
            for key in list(env):
                if key.startswith("BLENDER_SUBCORR_"):
                    env.pop(key)
            env["BLENDER_SUBCORR_VERIFY02_TRACE"] = "1"
            env["BLENDER_SUBCORR_LOW03_SOURCE_PROBE"] = "1"
            if transfer:
                env["BLENDER_SUBCORR_LOW03_TRANSFER_PROBE"] = "1"
            reader_probe = args.b43_reader_probe and transfer
            stack_probe = args.b43_stack_probe and transfer
            solve_probe = (args.b43_solve_probe or stack_probe) and transfer
            full_probe = (args.b43_full_residual_probe or solve_probe) and transfer
            residual_probe = (args.b43_residual_probe or full_probe) and transfer
            high_stage = (args.b43_high_stage or args.b43_reader_probe or residual_probe) and transfer
            if high_stage:
                env["BLENDER_SUBCORR_NATIVE_SURFACE_PROBE"] = "1"
                env["BLENDER_SUBCORR_B43_HIGH_STAGE"] = "1"
            if reader_probe:
                env["BLENDER_SUBCORR_B43_READER_PROBE"] = "1"
            if residual_probe:
                env["BLENDER_SUBCORR_B43_RESIDUAL_PROBE"] = "1"
            if full_probe:
                env["BLENDER_SUBCORR_B43_FULL_RESIDUAL_PROBE"] = "1"
            if solve_probe:
                env["BLENDER_SUBCORR_B43_SOLVE_PROBE"] = "1"
            if stack_probe:
                env["BLENDER_SUBCORR_B43_STACK_PROBE"] = "1"
            command = [str(blender), "-b", str(blend), "--python-exit-code", "17",
                       "--python", str(Path(__file__).resolve()), "--", "--worker"]
            result = subprocess.run(command, env=env, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, timeout=args.timeout,
                                    encoding="utf-8", errors="replace")
            (output / (name + ".log")).write_text(result.stdout, encoding="utf-8")
            require(result.returncode == 0, f"{name}: Blender exit {result.returncode}")
            report["cases"][name] = evaluate(result.stdout, transfer, reader_probe, high_stage,
                                               residual_probe, full_probe, solve_probe, stack_probe)
            require(hashlib.sha256(blend.read_bytes()).hexdigest() == initial,
                    "input blend modified")
        report["status"] = "DIAGNOSTIC_PASS"
    except Exception as err:
        report["status"] = "DIAGNOSTIC_FAIL"
        report["error"] = str(err)
        raise
    finally:
        (output / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")


if __name__ == "__main__":
    if "--" in sys.argv and sys.argv[sys.argv.index("--") + 1:] == ["--worker"]:
        worker()
    else:
        main()
