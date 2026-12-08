import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

import numpy as np

BASELINE = "61f75664c6f5a0e493cdeabbb27dc3dc2771c34d"
FULL_DIRECT = {f"{family}_f22_c02on_11_full_direct" for family in ("ordinary", "protected")}


def decode(bits):
    return np.array([int(value, 16) for value in bits.split(",")], dtype=np.uint32).view(np.float32)


def encode(values):
    return [f"{value:08x}" for value in values.view(np.uint32)]


def forward(sample, layers, candidates):
    composed = np.broadcast_to(decode(sample["base"]), candidates.shape).copy()
    for fields in layers:
        payload = candidates if fields["active"] == "1" else decode(fields["payload"])
        composed += payload * decode(fields["strength"])[0]
    displacement = np.zeros_like(composed)
    for i, key in enumerate(("tx", "ty", "tz")):
        displacement += composed[:, i, None] * decode(sample[key])
    return composed, displacement, decode(sample["limit"]) + displacement


def neighborhood(center, radius):
    axes = []
    for value in center:
        sequence = [value]
        lower = upper = value
        for _ in range(radius):
            lower = np.nextafter(lower, np.float32(-np.inf))
            upper = np.nextafter(upper, np.float32(np.inf))
            sequence.extend((lower, upper))
        axes.append(sequence)
    return np.stack(np.meshgrid(*axes, indexing="ij"), axis=-1).reshape(-1, 3)


def assess(sample, layers, radius):
    if sum(fields["active"] == "1" for fields in layers) != 1:
        raise ValueError("Expected one active layer per sample")
    order = [int(fields["index"]) for fields in layers]
    if order != sorted(set(order)):
        raise ValueError("Layer records are missing their strict stack order")
    stage = decode(sample["stage"])
    expected = ("composed", "displacement", "reconstructed")
    for key, actual in zip(expected, forward(sample, layers, stage[None, :]), strict=True):
        if encode(actual[0]) != sample[key].split(","):
            return {"result": "REPLAY_MISMATCH", "first_field": key}
    target = decode(sample["target"]).view(np.uint32)
    for name in ("stage", "reference_inverse"):
        candidates = neighborhood(decode(sample[name]), radius)
        candidates = candidates[np.isfinite(candidates).all(axis=1)]
        _, _, positions = forward(sample, layers, candidates)
        exact = np.flatnonzero((positions.view(np.uint32) == target).all(axis=1))
        if len(exact):
            return {"result": "EXACT_CANDIDATE", "center": name,
                    "payload": encode(candidates[exact[0]])}
    return {"result": "NO_CANDIDATE_WITHIN_RADIUS", "radius": radius}


def audit_log(path, radius, *, assess_sample=assess):
    groups, rows = [], []
    sample, layers = None, []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if not line.startswith("[PERF06_F22_FLOAT_"):
            continue
        tag, tail = line.split("]", 1)
        fields = dict(pair.split("=", 1) for pair in tail.split())
        if fields.pop("authority") != "0":
            raise ValueError("Unexpected authority in diagnostic record")
        if tag.endswith("_SAMPLE"):
            if sample is not None:
                raise ValueError("Duplicate sample header")
            sample, layers = fields, []
        elif tag.endswith("_LAYER"):
            if sample is None:
                raise ValueError("Orphan layer record")
            layers.append(fields)
        elif tag.endswith("_END"):
            if sample is None or any(sample[k] != fields[k] for k in ("grid", "offset")):
                raise ValueError("Sample footer does not match header")
            rows.append(dict(grid=int(fields["grid"]), offset=int(fields["offset"]),
                             **assess_sample(sample, layers, radius)))
            sample = None
        elif tag.endswith("_SUMMARY"):
            if sample is not None or len(rows) != int(fields["traced"]):
                raise ValueError("Summary does not match sample records")
            groups.append(dict(untested=int(fields["untested"]), rows=rows))
            rows = []
    if sample is not None or rows or len(groups) != 3:
        raise ValueError("Expected three complete commit trace groups")
    return groups


def audit_axis_shadows(path):
    records = {
        "STABLE01_RC2_AXIS_SHADOW": [],
        "STABLE01_RC2_AXIS_PAYLOAD_SHADOW": [],
        "STABLE01_RC2_SEAM_SHADOW": [],
    }
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        tag, _, fields = line.partition("] ")
        if tag.startswith("[") and tag[1:] in records:
            records[tag[1:]].append(dict(pair.split("=", 1) for pair in fields.split()))
    return (records["STABLE01_RC2_AXIS_SHADOW"],
            records["STABLE01_RC2_AXIS_PAYLOAD_SHADOW"],
            records["STABLE01_RC2_SEAM_SHADOW"])


def audit_seam_stages(path, seam):
    tag = "[STABLE01_RC2_SEAM_STAGE] "
    end_tag = "[STABLE01_RC2_SEAM_SHADOW] "
    triplet = re.compile(r"[0-9a-f]{8}(,[0-9a-f]{8}){2}")
    groups = []
    pending = []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith(tag):
            pending.append(dict(pair.split("=", 1) for pair in line[len(tag):].split()))
        elif line.startswith(end_tag):
            groups.append(pending)
            pending = []
    if pending or len(groups) != len(seam):
        raise ValueError("Unpaired seam stage trace")
    for group, summary in zip(groups, seam, strict=True):
        if "writes" not in summary:
            if group:
                raise ValueError("Stage trace has no corresponding seam trial")
            continue
        if summary.get("stage_trace") != "MATCH_NATIVE":
            raise ValueError("Stage replay does not have native final parity")
        if (len(group) != int(summary["boundary_before"])
                or len({(row["grid"], row["offset"]) for row in group}) != len(group)):
            raise ValueError("Incomplete or duplicated seam stage coverage")
        remaining = 0
        for row in group:
            baseline, trial = (row[key].split("/") for key in ("baseline", "trial"))
            target = row["target"]
            if (row["authority"] != "0" or len(baseline) != 7 or len(trial) != 7
                    or any(not triplet.fullmatch(value) for value in [target, *baseline, *trial])
                    or baseline[-1] == target):
                raise ValueError("Invalid seam stage sample")
            row["first_trial_effect"] = next(
                (step for step, (a, b) in enumerate(zip(baseline, trial, strict=True)) if a != b),
                None,
            )
            row["trial_final_exact"] = trial[-1] == target
            remaining += not row["trial_final_exact"]
        if remaining != int(summary["boundary_after"]):
            raise ValueError("Traced final boundary count disagrees with native result")
    return groups


def audit_seam_writers(path, seam, stages):
    tag = "[STABLE01_RC2_SEAM_WRITERS] "
    end_tag = "[STABLE01_RC2_SEAM_SHADOW] "
    slot = re.compile(r"[0-9]+:[0-9]+")
    groups, pending = [], []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith(tag):
            pending.append(dict(pair.split("=", 1) for pair in line[len(tag):].split()))
        elif line.startswith(end_tag):
            groups.append(pending)
            pending = []
    if pending or len(groups) != len(seam):
        raise ValueError("Unpaired seam writer map")
    for group, summary, samples in zip(groups, seam, stages, strict=True):
        keys = {(row["grid"], row["offset"]) for row in group}
        if (len(group) != int(summary["boundary_before"]) or len(keys) != len(group)
                or (samples and keys != {(row["grid"], row["offset"]) for row in samples})):
            raise ValueError("Incomplete, duplicated or mismatched seam writer coverage")
        stage_by_slot = {(row["grid"], row["offset"]): row for row in samples}
        for row in group:
            if row["authority"] != "0" or row["seed"] not in {"0", "1"}:
                raise ValueError("Invalid seam writer record")
            for name in ("read", "writable", "selected", "probed", "responded", "retained"):
                ids = [] if row[name] == "-" else row[name].split(",")
                if len(set(ids)) != len(ids) or any(not slot.fullmatch(value) for value in ids):
                    raise ValueError(f"Invalid writer addresses in {name}")
                row[name] = ids
            if row["status"] not in {"COMPLETE", "INCONCLUSIVE"}:
                raise ValueError("Invalid seam writer status")
            if row["status"] == "COMPLETE":
                names = ("read", "writable", "selected", "probed", "responded", "retained")
                read, writable, selected, probed, responded, retained = (set(row[name]) for name in names)
                if not probed <= selected <= writable <= read or not retained <= selected:
                    raise ValueError("Inconsistent seam writer coverage")
                row["probe_outside_map"] = sorted(responded - probed)
            sample = stage_by_slot.get((row["grid"], row["offset"]))
            if sample:
                row["trial_final_exact"] = sample["trial_final_exact"]
                row["first_trial_effect"] = sample["first_trial_effect"]
    return groups


def audit_mapped_groups(path, seam):
    tag = "[STABLE01_RC2_MAPPED_GROUPS] "
    end_tag = "[STABLE01_RC2_SEAM_SHADOW] "
    count_names = ("available", "visited", "attempted", "retained", "rejected_additions", "budget",
                   "quantized_groups", "quantized_replays", "quantized_full_checks", "quantized_hits")
    extended_names = ("quantized_extended_visits", "quantized_extended_replays",
                      "quantized_extended_hits")
    records, pending = [], None
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith(tag):
            if pending is not None:
                raise ValueError("Duplicated seam group search summary")
            fields = dict(pair.split("=", 1) for pair in line[len(tag):].split())
            if fields.get("authority") != "0":
                raise ValueError("Invalid seam group search summary")
            pending = {key: int(fields[key]) for key in count_names}
            if any(key in fields for key in extended_names):
                if not all(key in fields for key in extended_names):
                    raise ValueError("Incomplete extended quantized counters")
                pending.update({key: int(fields[key]) for key in extended_names})
        elif line.startswith(end_tag):
            if pending is None:
                raise ValueError("Missing seam group search summary")
            records.append(pending)
            pending = None
    if pending is not None or len(records) != len(seam):
        raise ValueError("Unpaired seam group search summary")
    for record in records:
        n = record
        if not (0 <= n["retained"] + n["rejected_additions"] <= n["attempted"]
                <= n["visited"] <= n["available"] and n["attempted"] <= n["budget"]):
            raise ValueError("Inconsistent mapped seam group search counts")
        if not (0 <= n["quantized_hits"] <= n["quantized_groups"] <= n["attempted"]
                and n["quantized_hits"] <= n["quantized_full_checks"]
                <= min(n["quantized_replays"], 4 * n["quantized_groups"])):
            raise ValueError("Inconsistent quantized seam search counts")
        if "quantized_extended_visits" in n and not (
                0 <= n["quantized_extended_hits"] <= min(n["quantized_hits"], n["quantized_extended_replays"])
                and n["quantized_extended_replays"] <= min(n["quantized_replays"], n["quantized_extended_visits"])
                and n["quantized_extended_visits"] <= 8192 * n["quantized_groups"]):
            raise ValueError("Inconsistent extended quantized counts")
    return records


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--blender", required=True, type=Path)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--root", required=True, type=Path)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--campaign", required=True, type=Path)
    parser.add_argument("--native-axis-shadow", action="store_true")
    parser.add_argument("--native-seam-shadow", action="store_true")
    parser.add_argument("--radius", default=8, type=int, choices=range(1, 17))
    args = parser.parse_args()
    if not re.fullmatch(r"[a-f0-9]{40}", args.commit):
        parser.error("--commit requires the full build commit SHA")
    campaign_dir = args.campaign.resolve(strict=True)
    campaign = json.loads((campaign_dir/"campaign.json").read_bytes())
    if campaign.get("source_head") != BASELINE or campaign.get("suite") != "stable01-rc2-shadow":
        parser.error("--campaign requires the original pinned RC2 shadow campaign")
    cells = [cell for cell in campaign["cells"] if cell["cell"] in FULL_DIRECT]
    if len(cells) != 2 or {cell["cell"] for cell in cells} != FULL_DIRECT:
        parser.error("--campaign requires one Full Direct cell per fixture family")
    exe = args.blender.resolve()
    root = args.root.resolve()
    root.mkdir(exist_ok=False)
    version = subprocess.check_output([str(exe), "--version"], text=True, timeout=60)
    match = re.search(r"build hash:\s*([a-f0-9]{7,40})\b", version, re.I)
    if not match or not args.commit.startswith(match[1].lower()):
        raise RuntimeError("Blender build hash does not match the probe commit")
    with exe.open("rb") as stream:
        binary_sha = hashlib.file_digest(stream, "sha256").hexdigest()
    (root/"blender_version.txt").write_text(version, encoding="utf-8")
    (root/"binary_sha256.txt").write_text(binary_sha+"\n", encoding="ascii")
    native = args.source.resolve()/"doc/sculpt_extended/tests/perf01_layer_native.py"
    report = {}
    for cell in cells:
        original = campaign_dir/cell["cell"]/Path(cell["output"]).name
        fixture = original/"factory_layer.blend"
        with fixture.open("rb") as stream:
            fixture_sha = hashlib.file_digest(stream, "sha256").hexdigest()
        if fixture_sha != cell["fixture_sha256"]:
            raise RuntimeError(f"Original fixture changed: {fixture}")
        folder = root/cell["cell"].split("_", 1)[0]
        folder.mkdir()
        flags = json.loads((original/"STAGED_CHECK/flags.json").read_bytes())
        flags.update(BSE_PERF01_OUT=str(folder), BSE_PERF01_FIXTURE=str(fixture),
                     BSE_PERF01_BINARY_COMMIT=args.commit,
                     BLENDER_SCULPT_COLD_START_LOG=str(folder/"cold.log"),
                     BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539=str(folder/"d4.csv"),
                     BLENDER_MULTIRES_LAYER_F22_FLOAT_TRACE="1")
        if args.native_axis_shadow or args.native_seam_shadow:
            flags["BLENDER_MULTIRES_LAYER_AXIS_SHADOW_STABLE01"] = "1"
        if args.native_seam_shadow:
            flags["BLENDER_MULTIRES_LAYER_COMBINED_SEAM_STABLE01"] = "1"
        (folder/"flags.json").write_text(json.dumps(flags, indent=2), encoding="utf-8")
        inherited = ("BLENDER_", "BSE_", "T153", "T13_", "T15_", "T12_", "T09_", "AUDIT17_")
        env = {k:v for k,v in os.environ.items() if not k.upper().startswith(inherited)}
        env.update(flags)
        command = [str(exe), "--factory-startup", "--disable-autoexec", str(fixture),
                   "--python-exit-code", "1", "--python", str(native)]
        stdout, stderr = folder/"stdout.log", folder/"stderr.log"
        entry = {"fixture_sha256": fixture_sha}
        report[folder.name] = entry
        try:
            with stdout.open("wb") as out, stderr.open("wb") as err:
                entry["exit"] = subprocess.run(command, env=env, stdout=out, stderr=err,
                                               timeout=1800).returncode
            if entry["exit"]:
                raise RuntimeError(f"Native CHECK exit {entry['exit']}")
            entry["commits"] = audit_log(stdout, args.radius)
            if args.native_axis_shadow or args.native_seam_shadow:
                axis, combined, seam = audit_axis_shadows(stdout)
                if args.native_seam_shadow:
                    entry["axis_payload_seam_shadow"] = seam
                    if len(seam) != len(entry["commits"]) or any(
                        row.get("result") in {"INCONCLUSIVE", "REFUSED_BASELINE"}
                        or row.get("master_stores") != "0"
                        or row.get("authority") != "0"
                        for row in seam
                    ):
                        raise ValueError("Combined seam shadow missing or inconclusive")
                    stages = audit_seam_stages(stdout, seam)
                    entry["axis_payload_seam_stages"] = stages
                    entry["axis_payload_seam_writers"] = audit_seam_writers(stdout, seam, stages)
                    entry["axis_payload_seam_group_search"] = audit_mapped_groups(stdout, seam)
                entry["axis_shadow"] = axis
                entry["axis_payload_shadow"] = combined
                if any(len(rows) != len(entry["commits"]) for rows in (axis, combined)):
                    raise ValueError("Missing axis or axis/payload shadow records")
                for axis_row, combined_row in zip(axis, combined, strict=True):
                    for row in (axis_row, combined_row):
                        if (row.get("result") not in {"EXACT", "MISMATCH"}
                                or int(row.get("selected", "0")) <= 0
                                or row.get("overlap") != "0"
                                or row.get("master_stores") != "0"
                                or row.get("authority") != "0"):
                            raise ValueError("Axis or axis/payload shadow inconclusive")
                    if (axis_row["selected"] != combined_row["selected"]
                            or axis_row["target_before"] != combined_row["target_before"]
                            or int(combined_row["payload_selected"]) <= 0):
                        raise ValueError("Axis/payload shadow comparison not exercised")
                if args.native_seam_shadow and any(
                    a["boundary_after"] != s["boundary_before"]
                    for a, s in zip(combined, seam, strict=True)
                ):
                    raise ValueError("Seam shadow baseline differs from the combined witness")
        except (ValueError, RuntimeError, subprocess.TimeoutExpired) as exc:
            entry["error"] = str(exc)
        print(folder.name, entry.get("error", "trace captured"), flush=True)
        (root/"float_trace_review.json").write_text(json.dumps(report, indent=2)+"\n",
                                                   encoding="utf-8")
    return int(any("error" in row for row in report.values()))


if __name__ == "__main__":
    raise SystemExit(main())
