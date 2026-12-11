import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

import numpy as np

from rc2_carry_discovery import derive_pair_manifest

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


def audit_raw_position_and_carry(path, seam):
    """Validate opt-in private witness records, not carry-forward authority."""
    raw, journal = [], []
    raw_pending, journal_pending, payloads = None, None, []
    triplet = re.compile(r"[0-9a-f]{8}(,[0-9a-f]{8}){2}|-")
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        tag, _, tail = line.partition("] ")
        if tag not in {"[STABLE01_RC2_RAW_POSITION_SHADOW",
                       "[STABLE01_RC2_CARRY_PAYLOAD", "[STABLE01_RC2_CARRY_PAYLOAD_SUMMARY",
                       "[STABLE01_RC2_SEAM_SHADOW"}:
            continue
        fields = dict(pair.split("=", 1) for pair in tail.split())
        if tag == "[STABLE01_RC2_RAW_POSITION_SHADOW":
            if raw_pending is not None:
                raise ValueError("Duplicate raw position witness")
            raw_pending = fields
        elif tag == "[STABLE01_RC2_CARRY_PAYLOAD":
            if journal_pending is not None:
                raise ValueError("Payload after journal summary")
            payloads.append(fields)
        elif tag == "[STABLE01_RC2_CARRY_PAYLOAD_SUMMARY":
            if journal_pending is not None:
                raise ValueError("Duplicate carry summary")
            journal_pending = fields
        else:
            raw.append(raw_pending)
            journal.append((journal_pending, payloads))
            raw_pending, journal_pending, payloads = None, None, []
    if raw_pending is not None or journal_pending is not None or payloads or len(raw) != len(seam):
        raise ValueError("Unpaired raw/carry witness")
    # Historical traces predate these optional diagnostics.
    if all(row is None for row in raw) and all(summary is None and not rows for summary, rows in journal):
        return [], []
    output = []
    for r, (summary, rows), parent in zip(raw, journal, seam, strict=True):
        if "writes" not in parent:
            if r is not None or summary is not None or rows:
                raise ValueError("Unexpected raw/carry witness without seam trial")
            output.append({"summary": None, "rows": []})
            continue
        if r is None or summary is None:
            raise ValueError("Missing raw/carry witness")
        if any(x.get("authority") != "0" or x.get("master_stores") != "0"
               for x in (r, summary)):
            raise ValueError("Unexpected raw/carry publication authority")
        keys = ("boundary_before", "boundary_after", "eligible", "exact", "keys",
                "blocked", "unstable", "unreachable", "interior_after", "outside_changed",
                "protected_changed", "unchanged_changed")
        counts = {k: int(r[k]) for k in keys}
        if (min(counts.values()) < 0 or r["boundary_before"] != parent["boundary_after"]
                or not counts["exact"] <= counts["eligible"] <= counts["boundary_before"]
                or counts["keys"] > counts["eligible"]):
            raise ValueError("Inconsistent raw witness counts")
        if r["result"] not in {"INCONCLUSIVE", "REFUSED_ALIAS_CONFLICT", "NO_ADMITTED",
                                "REBUILD_FAILED", "REJECTED", "IMPROVED_PRIVATE", "EXACT_PRIVATE"}:
            raise ValueError("Invalid raw witness status")
        if r["result"] != "INCONCLUSIVE" and sum(counts[k] for k in (
                "eligible", "blocked", "unstable", "unreachable")) != counts["boundary_before"]:
            raise ValueError("Incomplete raw position coverage")
        if r["result"] in {"IMPROVED_PRIVATE", "EXACT_PRIVATE"}:
            if (counts["exact"] != counts["eligible"] or counts["exact"] == 0
                    or counts["exact"] + counts["boundary_after"] != counts["boundary_before"]
                    or any(counts[k] for k in ("interior_after", "outside_changed",
                                               "protected_changed", "unchanged_changed"))
                    or (r["result"] == "EXACT_PRIVATE") != (counts["boundary_after"] == 0)):
                raise ValueError("Raw witness acceptance violates full surface gate")
        if summary["result"] not in {"CAPTURED", "INCONCLUSIVE"} or int(summary["rows"]) != len(rows):
            raise ValueError("Inconsistent carry summary")
        if (summary["result"] == "CAPTURED" and not rows) or len(rows) > 512:
            raise ValueError("Empty or over-budget carry witness")
        if summary["result"] == "INCONCLUSIVE" and rows:
            raise ValueError("Partial carry journal")
        seen = set()
        for row in rows:
            key = (int(row["grid"]), int(row["offset"]))
            side, grids = int(row["side"]), int(row["grids"])
            if (key in seen or side < 3 or not 0 <= key[0] < grids or not 0 <= key[1] < side*side
                    or row["authority"] != "0" or row["admitted"] not in {"0", "1"}
                    or row["retained"] not in {"0", "1"}
                    or not re.fullmatch(r"[0-9a-f]{8}", row["strength"])
                    or any(not triplet.fullmatch(row[k]) for k in ("master", "stage", "proposal"))
                    or (row["retained"] == "1" and (row["admitted"] != "1"
                        or "-" in (row["stage"], row["proposal"])))
                    or (row["retained"] == "0" and row["stage"] != row["proposal"])):
                raise ValueError("Invalid carry payload row")
            seen.add(key)
        output.append({"summary": summary, "rows": rows})
    return raw, output


def compare_carry_payloads(journal):
    """Compare adjacent captures only; matching bits do not grant write authority."""
    transitions = []
    identity = ("layer", "strength", "level", "side", "grids", "corner_id")
    for prior, current in zip(journal, journal[1:]):
        observed = {(row["grid"], row["offset"]): row for row in current["rows"]}
        matches = []
        for before in prior["rows"]:
            if before["retained"] != "1" or before["stage"] == before["proposal"]:
                continue
            key = (before["grid"], before["offset"])
            after = observed.get(key)
            if after is None:
                state = "NOT_OBSERVED"
            elif any(before[k] != after[k] for k in identity):
                state = "IDENTITY_DIFFERS"
            elif after["master"] == before["stage"]:
                state = "MASTER_MATCHES_UNCORRECTED_STAGE"
            elif after["master"] == before["proposal"]:
                state = "MASTER_MATCHES_PROPOSAL"
            else:
                state = "MASTER_DIFFERS"
            matches.append({"grid": key[0], "offset": key[1], "state": state,
                            "corner_id": before["corner_id"],
                            "next_admitted": after["admitted"] if after else None,
                            "authority": 0})
        transitions.append(matches)
    return transitions


def audit_carry_pair(path, raw, requested):
    tag = "[STABLE01_RC2_CARRY_PAIR] "
    rows = [dict(pair.split("=", 1) for pair in line[len(tag):].split())
            for line in path.read_text(encoding="utf-8", errors="replace").splitlines()
            if line.startswith(tag)]
    if len(rows) != len(raw) or any(row is None for row in raw):
        raise ValueError("Missing or unpaired Q04B carry witness")
    statuses = {"NOT_REQUESTED", "NOT_APPLICABLE", "REFUSED_SCOPE", "REFUSED_INPUT",
                "REFUSED_IDENTITY", "REFUSED_PROVENANCE", "REFUSED_DEPENDENCY",
                "REBUILD_FAILED", "REJECTED_ROLLBACK", "EXACT_PRIVATE"}
    for row, parent in zip(rows, raw, strict=True):
        counts = {key: int(row[key]) for key in ("boundary_before", "boundary_after",
                   "exact_aliases", "interior_after", "outside_changed", "protected_changed")}
        status = row["result"]
        if (status not in statuses or min(counts.values()) < 0
                or row["authority"] != "0" or row["master_stores"] != "0"
                or row["boundary_before"] != parent["boundary_after"]
                or counts["exact_aliases"] > 2
                or (not requested) != (status == "NOT_REQUESTED")):
            raise ValueError("Invalid Q04B carry witness")
        if requested and (counts["boundary_before"] == 0) != (status == "NOT_APPLICABLE"):
            raise ValueError("Invalid carry exercise status")
        if status == "EXACT_PRIVATE" and (
                counts["boundary_before"] != 2 or counts["exact_aliases"] != 2
                or any(counts[key] for key in ("boundary_after", "interior_after",
                                              "outside_changed", "protected_changed"))):
            raise ValueError("Carry pair violates full-surface gate")
        if status not in {"EXACT_PRIVATE", "REJECTED_ROLLBACK"} and (
                counts["boundary_before"] != counts["boundary_after"] or counts["exact_aliases"]
                or counts["outside_changed"] or counts["protected_changed"]):
            raise ValueError("Unexecuted carry witness changed counters")
    return rows


def audit_correction_registry(path, raw, carry, combined, *, evidence=None):
    tag = "[STABLE01_RC2_CORRECTION_REGISTRY] "
    end_tag = "[STABLE01_RC2_CARRY_PAIR] "
    groups, pending = [], []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith(tag):
            pending.append(dict(pair.split("=", 1) for pair in line[len(tag):].split()))
        elif line.startswith(end_tag):
            groups.append(pending)
            pending = []
    if pending or len(groups) != len(raw) or len(groups) != len(carry) or len(groups) != len(combined):
        raise ValueError("Unpaired registry witness")
    if evidence is not None:
        evidence.extend(groups)
    for group, r, c, a in zip(groups, raw, carry, combined, strict=True):
        expected = ["CURRENT", "HISTORICAL"] if c["result"] == "EXACT_PRIVATE" else ["CURRENT"]
        if [row.get("lane") for row in group] != expected:
            raise ValueError("Missing or duplicated correction registry witness")
        for row in group:
            counts = {k: int(row[k]) for k in ("payload", "tangent", "raw", "mismatch",
                      "payload_replayed", "replay_pages", "page_mismatch", "semantic_states",
                      "semantic_failures", "zero_changed", "tiny_changed", "hidden_changed",
                      "negative_changed", "low_keys", "low_solved", "low_mismatch",
                      "private_exchange", "stale_refused", "master_unobserved",
                      "master_observed", "master_exhausted", "tangent_low_writers",
                      "tangent_low_mismatch", "tangent_low_outside", "tangent_low_protected",
                      "tangent_controls_states", "tangent_controls_changed",
                      "tangent_controls_outside", "tangent_controls_protected",
                      "tangent_controls_inactive", "tangent_controls_nonfinite",
                      "tangent_controls_restore", "tangent_closure", "tangent_overlap_changed",
                      "sparse_roundtrip", "sparse_owned_roundtrip", "bound_states",
                      "bound_mismatch", "bound_faces", "bound_multi_changed", "bound_multi_outside",
                      "bound_multi_protected", "bound_multi_hidden_mismatch", "bound_multi_rejected",
                      "joint_high_axis", "joint_low", "joint_exchange", "joint_abort",
                      "joint_axis", "axis_rejected", "carry_private", "geometry_abort",
                      "geometry_exchange", "geometry_restore", "geometry_changed",
                      "geometry_mismatch", "multi_oracle_samples", "multi_oracle_mismatch",
                      "multi_oracle_overlap", "undo_clone_pages", "undo_clone_states",
                      "undo_clone_mismatch", "typed_pages", "typed_exchange", "typed_restore",
                      "typed_abort", "typed_rejected", "typed_mismatch",
                      "owned_pages", "owned_states", "owned_mismatch",
                      "handoff_pages", "handoff_samples", "handoff_mismatch")}
            if (min(counts.values()) < 0 or row.get("authority") != "0"
                    or row.get("master_stores") != "0"):
                raise ValueError("Invalid correction registry counters")
            if row["result"] != "MATCH_PRIVATE":
                raise ValueError("Correction registry needs review: " + row["result"]
                                 + " at " + row.get("detail", "unknown"))
            if (row.get("detail") != "complete"
                    or counts["master_exhausted"]
                    or counts["master_unobserved"] + counts["master_observed"] != 6
                    or counts["mismatch"] or not (counts["payload"] + counts["tangent"] + counts["raw"])
                    or counts["tangent"] != int(a["selected"])
                    or counts["raw"] != int(r["eligible"])
                    or counts["payload_replayed"] != counts["payload"]
                    or not counts["replay_pages"] or counts["page_mismatch"]):
                raise ValueError("Incomplete or mismatching registry replay")
            if (counts["semantic_states"] != (4 if row["lane"] == "CURRENT" else 0)
                    or any(counts[key] for key in ("semantic_failures", "zero_changed",
                                                 "tiny_changed", "hidden_changed"))
                    or (row["lane"] == "HISTORICAL" and counts["negative_changed"])):
                raise ValueError("Correction semantics witness failed")
            if counts["private_exchange"] != 1 or counts["stale_refused"] != 1:
                raise ValueError("Private transaction contract not exercised")
            status = row["low_result"]
            if (status not in {"NOT_NEEDED", "BASELINE_MISMATCH", "UNREACHABLE",
                               "REBUILD_FAILED", "MISMATCH", "MATCH_PRIVATE"}
                    or counts["low_keys"] != int(r["keys"])
                    or not 0 <= counts["low_solved"] <= counts["low_keys"] <= counts["raw"]
                    or (status == "NOT_NEEDED") != (counts["low_keys"] == 0)
                    or (status == "MATCH_PRIVATE" and
                        (not counts["low_keys"] or counts["low_solved"] != counts["low_keys"]
                         or counts["low_mismatch"]))
                    or (status == "MISMATCH" and not counts["low_mismatch"])
                    or (status in {"NOT_NEEDED", "BASELINE_MISMATCH", "REBUILD_FAILED",
                                   "UNREACHABLE"} and counts["low_mismatch"])):
                raise ValueError("Invalid weighted low witness")
            tangent_status = row["tangent_low_result"]
            if (tangent_status not in {"NOT_NEEDED", "REFUSED_SCOPE", "REFUSED_DEPENDENCY",
                                       "BASELINE_MISMATCH", "NO_CANDIDATE", "REBUILD_FAILED",
                                       "REFUSED_IDENTITY", "REFUSED_STORAGE", "MISMATCH", "MATCH_PRIVATE"}
                    or (tangent_status == "NOT_NEEDED") != (counts["low_keys"] == 0)
                    or counts["tangent_low_writers"] > 128
                    or counts["tangent_low_outside"] > counts["tangent_low_mismatch"]
                    or (tangent_status == "MATCH_PRIVATE" and
                        (not counts["tangent_low_writers"] or counts["tangent_low_mismatch"]
                         or counts["tangent_low_protected"]))
                    or (tangent_status == "MISMATCH" and not
                        (counts["tangent_low_mismatch"] or counts["tangent_low_protected"]))
                    or (tangent_status not in {"MATCH_PRIVATE", "MISMATCH"} and
                        any(counts[k] for k in ("tangent_low_mismatch", "tangent_low_outside",
                                                "tangent_low_protected")))):
                raise ValueError("Invalid tangent low witness")
            identity = row["sparse_identity"]
            if (identity not in {"NOT_RUN", "REFUSED", "PERSISTENT_ID", "LEGACY_PRIVATE"}
                    or not 0 <= counts["sparse_roundtrip"] <= counts["sparse_owned_roundtrip"]
                        <= counts["tangent_low_writers"]
                    or (tangent_status == "REFUSED_IDENTITY" and identity != "REFUSED")
                    or (tangent_status in {"MATCH_PRIVATE", "MISMATCH"} and
                        (identity not in {"PERSISTENT_ID", "LEGACY_PRIVATE"}
                         or counts["sparse_roundtrip"] != counts["tangent_low_writers"]
                         or counts["sparse_owned_roundtrip"] != counts["tangent_low_writers"]))):
                raise ValueError("Invalid sparse residual roundtrip")
            controls = row["tangent_controls_result"]
            failures = sum(counts[k] for k in ("tangent_controls_outside",
                "tangent_controls_protected", "tangent_controls_inactive",
                "tangent_controls_nonfinite", "tangent_controls_restore"))
            states = counts["tangent_controls_states"]
            if (controls not in {"NOT_ADMITTED", "HISTORICAL_ONLY", "REFUSED_SCOPE",
                                 "REFUSED_DEPENDENCY", "REBUILD_FAILED", "NO_OVERLAP_LAYER",
                                 "NO_OVERLAP_EFFECT", "MISMATCH", "MATCH_PRIVATE"}
                    or not 0 <= states <= 8
                    or any(counts[k] > counts["tangent_controls_changed"] for k in
                           ("tangent_controls_outside", "tangent_controls_protected",
                            "tangent_controls_inactive"))
                    or (controls == "NOT_ADMITTED") != (tangent_status != "MATCH_PRIVATE")
                    or (controls == "HISTORICAL_ONLY") !=
                        (tangent_status == "MATCH_PRIVATE" and row["lane"] == "HISTORICAL")
                    or (controls in {"NOT_ADMITTED", "HISTORICAL_ONLY"} and
                        (states or failures or counts["tangent_closure"]
                         or counts["tangent_controls_changed"] or counts["tangent_overlap_changed"]))
                    or (controls == "MATCH_PRIVATE" and
                        (states != 8 or failures or not counts["tangent_closure"]
                         or not counts["tangent_overlap_changed"]))
                    or (controls == "MISMATCH" and (states != 8 or not failures))):
                raise ValueError("Invalid tangent-low controls witness")
            bound = row["bound_result"]
            if (bound not in {"NOT_RUN", "REFUSED_BINDING", "MISMATCH",
                              "REFUSED_MULTI", "MULTI_MISMATCH", "REFUSED_GEOMETRY",
                              "REFUSED_UNDO_CLONE", "REFUSED_TYPED_EXCHANGE", "MATCH_PRIVATE"}
                    or not 0 <= counts["bound_states"] <= 9
                    or counts["bound_faces"] > 512
                    or counts["bound_multi_rejected"] > 3
                    or any(counts[k] > counts["bound_multi_changed"] for k in
                           ("bound_multi_outside", "bound_multi_protected"))
                    or (bound == "NOT_RUN" and any(counts[k] for k in
                         ("bound_states", "bound_mismatch", "bound_faces", "bound_multi_changed",
                          "bound_multi_rejected", "bound_multi_hidden_mismatch")))
                    or (bound == "MATCH_PRIVATE" and
                        (counts["bound_mismatch"] or not counts["bound_faces"]
                         or not counts["bound_states"]))
                    or (bound == "MATCH_PRIVATE" and row["lane"] == "CURRENT" and
                        controls == "MATCH_PRIVATE" and
                        (counts["bound_states"] != 9 or not counts["bound_multi_changed"]
                         or counts["bound_multi_rejected"] != 3
                         or any(counts[k] for k in ("bound_multi_outside",
                              "bound_multi_protected", "bound_multi_hidden_mismatch"))))
                    or (bound == "MATCH_PRIVATE" and row["lane"] == "HISTORICAL" and
                        counts["bound_states"] != 1)):
                raise ValueError("Invalid bound residual witness")
            joint_expected = (bound == "MATCH_PRIVATE" and tangent_status == "MATCH_PRIVATE"
                              and controls in {"MATCH_PRIVATE", "HISTORICAL_ONLY"})
            if (counts["axis_rejected"] > 3 or counts["carry_private"] > 2
                    or not 0 <= counts["geometry_restore"] <= counts["geometry_exchange"]
                        <= counts["geometry_abort"] <= 1):
                raise ValueError("Invalid Q07F Axis/carry/geometry exercise counters")
            if bound == "MATCH_PRIVATE" and (
                    counts["geometry_abort"] != 1 or counts["geometry_exchange"] != 1
                    or counts["geometry_restore"] != 1 or counts["geometry_mismatch"]
                    or not counts["geometry_changed"]):
                raise ValueError("Detached geometry exchange/restore not qualified")
            if (not 0 <= counts["typed_restore"] <= counts["typed_exchange"]
                    <= counts["typed_abort"] <= 1 or counts["typed_rejected"] > 2
                    or counts["typed_pages"] > counts["replay_pages"]):
                raise ValueError("Invalid Q08 typed exchange counters")
            if bound == "MATCH_PRIVATE" and (
                    counts["typed_abort"] != 1 or counts["typed_exchange"] != 1
                    or counts["typed_restore"] != 1 or counts["typed_rejected"] != 2
                    or counts["typed_mismatch"] or not counts["typed_pages"]
                    or counts["typed_pages"] != counts["replay_pages"]):
                raise ValueError("Typed sparse page exchange not qualified")
            if counts["owned_states"] > 3 or counts["owned_pages"] > counts["typed_pages"]:
                raise ValueError("Invalid owned exchange counters")
            if bound == "MATCH_PRIVATE" and (
                    counts["owned_states"] != 3 or counts["owned_mismatch"]
                    or not counts["owned_pages"] or counts["owned_pages"] != counts["typed_pages"]):
                raise ValueError("Owned sparse exchange/undo/redo not qualified")
            if bound == "MATCH_PRIVATE" and (
                    counts["handoff_pages"] != counts["replay_pages"]
                    or not 0 < counts["handoff_samples"] <= 131072
                    or counts["handoff_mismatch"]):
                raise ValueError("Owned candidate handoff not qualified")
            if (counts["undo_clone_states"] > 1
                    or counts["multi_oracle_samples"] > 131072
                    or counts["multi_oracle_mismatch"] > counts["multi_oracle_samples"]
                    or counts["multi_oracle_overlap"] > counts["multi_oracle_samples"]):
                raise ValueError("Invalid Q07F oracle/clone counters")
            if bound == "MATCH_PRIVATE" and (
                    counts["undo_clone_states"] != 1 or not counts["undo_clone_pages"]
                    or counts["undo_clone_mismatch"]):
                raise ValueError("Detached Undo clone not qualified")
            if bound == "MATCH_PRIVATE" and row["lane"] == "CURRENT" and (
                    not counts["multi_oracle_samples"] or not counts["multi_oracle_overlap"]
                    or counts["multi_oracle_mismatch"]):
                raise ValueError("Unindexed multilayer raw oracle not qualified")
            if row["lane"] == "HISTORICAL" and any(counts[key] for key in
                    ("multi_oracle_samples", "multi_oracle_overlap", "multi_oracle_mismatch")):
                raise ValueError("Unexpected historical multilayer oracle")
            if joint_expected:
                if (counts["joint_exchange"] != 1 or counts["joint_abort"] != 1
                        or counts["joint_axis"] != counts["tangent"]
                        or counts["axis_rejected"] != 3 or counts["carry_private"] != 2
                        or counts["joint_high_axis"] != counts["payload"] + counts["tangent"]
                        or counts["joint_low"] != counts["tangent_low_writers"]):
                    raise ValueError("Missing or incomplete Q07F private joint exchange")
            elif any(counts[key] for key in ("joint_high_axis", "joint_low",
                                              "joint_exchange", "joint_abort", "joint_axis")):
                raise ValueError("Unqualified Q07F private joint exchange")
    return groups


def audit_q09_boundary_lines(lines):
    """Separate evidence: a private solver match is not a boundary handoff."""
    selection = re.compile(
        r"^\[STABLE01_RC2_CANDIDATE_SELECT\] lane=(CURRENT|HISTORICAL) eligible=([01]) "
        r"selected=([01]) target_mismatch=(\d+) protected_mismatch=(\d+) master_stores=0 authority=0$")
    boundary = re.compile(
        r"^\[STABLE01_RC2_CANDIDATE_BOUNDARY\] result=(OBSERVED_PRIVATE|STALE_PRIVATE) "
        r"lane=(CURRENT|HISTORICAL) pages=(\d+) samples=(\d+) master_stores=0 authority=0$")
    pending = None
    selected = observed = 0
    reasons = []
    for line in lines:
        if line.startswith("[STABLE01_RC2_CANDIDATE_SELECT]"):
            m = selection.fullmatch(line)
            if not m:
                reasons.append("malformed selection")
                continue
            lane, eligible, choose, mismatch, protected = m.groups()
            if (eligible == "1") != (int(mismatch) == int(protected) == 0):
                reasons.append("inconsistent eligibility")
            if choose == "1":
                selected += 1
                if eligible != "1" or pending is not None:
                    reasons.append("invalid or duplicate selection")
                pending = lane
        elif line.startswith("[STABLE01_RC2_CANDIDATE_BOUNDARY]"):
            m = boundary.fullmatch(line)
            if not m:
                reasons.append("malformed boundary")
                continue
            state, lane, pages, samples = m.groups()
            if pending != lane or state != "OBSERVED_PRIVATE" or not (
                    0 < int(pages) <= int(samples) <= 131072):
                reasons.append("invalid/stale boundary")
            else:
                observed += 1
            pending = None
    if pending is not None or selected != observed:
        reasons.append("selection without matching boundary")
    return dict(result="FAIL" if reasons else "OBSERVED_PRIVATE" if observed else "NOT_EXERCISED",
                selected=selected, observed=observed, reasons=reasons)


def qualify_bound_residuals(groups):
    """Pinned final fixture qualification, distinct from diagnostic capture."""
    reasons = []
    current = historical = 0
    for group in groups:
        for row in group:
            lane = row["lane"]
            if lane == "CURRENT":
                current += 1
                expected_controls, expected_states = "MATCH_PRIVATE", 9
            elif lane == "HISTORICAL":
                historical += 1
                expected_controls, expected_states = "HISTORICAL_ONLY", 1
            else:
                reasons.append("unknown lane")
                continue
            # Do not qualify incomplete or stale summary records even if
            # this helper is called independently of the full trace parser.
            try:
                required = {
                    "axis_rejected": 3, "carry_private": 2,
                    "geometry_abort": 1, "geometry_exchange": 1, "geometry_restore": 1,
                    "geometry_mismatch": 0, "undo_clone_states": 1,
                    "undo_clone_mismatch": 0, "multi_oracle_mismatch": 0,
                    "typed_abort": 1, "typed_exchange": 1, "typed_restore": 1,
                    "typed_rejected": 2, "typed_mismatch": 0,
                    "owned_states": 3, "owned_mismatch": 0, "handoff_mismatch": 0,
                }
                valid = all(int(row[key]) == value for key, value in required.items())
                valid &= int(row["geometry_changed"]) > 0 and int(row["undo_clone_pages"]) > 0
                valid &= int(row["owned_pages"]) == int(row["typed_pages"]) == int(row["replay_pages"]) > 0
                valid &= int(row["handoff_pages"]) == int(row["replay_pages"]) > 0
                valid &= 0 < int(row["handoff_samples"]) <= 131072
                samples = int(row["multi_oracle_samples"])
                overlap = int(row["multi_oracle_overlap"])
                valid &= (0 < overlap <= samples <= 131072 if lane == "CURRENT"
                          else samples == overlap == 0)
                valid &= int(row["joint_axis"]) == int(row["tangent"]) > 0
                valid &= int(row["joint_high_axis"]) == int(row["payload"]) + int(row["tangent"])
                valid &= int(row["joint_low"]) == int(row["tangent_low_writers"]) > 0
            except (KeyError, TypeError, ValueError):
                valid = False
            if not valid:
                reasons.append(f"{lane}: incomplete Q07F evidence")
            if (row["result"] != "MATCH_PRIVATE"
                    or row["tangent_low_result"] != "MATCH_PRIVATE"
                    or row["tangent_controls_result"] != expected_controls
                    or row["bound_result"] != "MATCH_PRIVATE"
                    or int(row["bound_states"]) != expected_states
                    or int(row["joint_exchange"]) != 1
                    or int(row["joint_abort"]) != 1
                    or int(row["joint_low"]) <= 0):
                reasons.append(f"{lane}: {row['tangent_low_result']}/"
                               f"{row['tangent_controls_result']}/{row['bound_result']}")
    if not current:
        reasons.append("no CURRENT lane exercised")
    return {"result": "FAIL" if reasons else "MATCH_PRIVATE",
            "current": current, "historical": historical, "reasons": reasons}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--blender", required=True, type=Path)
    parser.add_argument("--source", required=True, type=Path)
    parser.add_argument("--root", required=True, type=Path)
    parser.add_argument("--commit", required=True)
    parser.add_argument("--campaign", required=True, type=Path)
    parser.add_argument("--native-axis-shadow", action="store_true")
    parser.add_argument("--native-seam-shadow", action="store_true")
    parser.add_argument("--fp32-low-shadow", action="store_true")
    parser.add_argument("--require-bound-residuals", action="store_true",
                        help="Fail unless the final Q07E4/Q07F private lanes qualify")
    parser.add_argument("--residual-io", action="store_true")
    parser.add_argument("--residual-io-only", action="store_true")
    parser.add_argument("--radius", default=8, type=int, choices=range(1, 17))
    args = parser.parse_args()
    if args.fp32_low_shadow and (not args.native_seam_shadow or args.residual_io_only):
        parser.error("--fp32-low-shadow requires a native seam shadow campaign")
    if args.require_bound_residuals and (not args.native_seam_shadow or args.residual_io_only):
        parser.error("--require-bound-residuals requires a native seam shadow campaign")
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
    if args.residual_io_only:
        from rc2_residual_io_runner import run_residual_io
        cell = next(cell for cell in cells if cell["cell"].startswith("ordinary"))
        original = campaign_dir/cell["cell"]/Path(cell["output"]).name
        return int(not run_residual_io(exe, args.source.resolve(), original/"factory_layer.blend",
                                      cell["fixture_sha256"], root/"residual_io"))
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
        carry_manifest = None
        discovery_evidence = None
        if args.native_seam_shadow:
            flags["BLENDER_MULTIRES_LAYER_COMBINED_SEAM_STABLE01"] = "1"
        flags["BLENDER_MULTIRES_FP32_LOW_SHADOW"] = "1" if args.fp32_low_shadow else "0"
        # Never inherit an arbitrary previous witness from the original flags.
        flags.pop("BLENDER_MULTIRES_LAYER_CARRY_PAIR_RC2", None)
        for key in ("BSE_RC2_RESIDUAL_IO", "BSE_RC2_IO_PHASE", "BSE_RC2_IO_ROOT"):
            flags.pop(key, None)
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
            if args.native_seam_shadow:
                first_commits = audit_log(stdout, args.radius)
                first_axis, first_combined, first_seam = audit_axis_shadows(stdout)
                if (len(first_seam) != len(first_commits)
                        or len(first_axis) != len(first_commits)
                        or len(first_combined) != len(first_commits)
                        or any(row.get("result") not in {"IMPROVED", "EXACT"}
                               or row.get("authority") != "0"
                               or row.get("master_stores") != "0"
                               or any(row.get(k) != "0" for k in (
                                   "interior_after", "outside_changed", "protected_changed",
                                   "unchanged_changed", "rejected"))
                               for row in first_seam)):
                    raise ValueError("Unsafe or incomplete carry discovery seam baseline")
                if any(a["boundary_after"] != b["boundary_before"]
                       for a, b in zip(first_combined, first_seam, strict=True)):
                    raise ValueError("Discovery baseline differs from combined witness")
                first_stages = audit_seam_stages(stdout, first_seam)
                first_writers = audit_seam_writers(stdout, first_seam, first_stages)
                first_groups = audit_mapped_groups(stdout, first_seam)
                first_raw, first_journal = audit_raw_position_and_carry(stdout, first_seam)
                if len(first_raw) != len(first_commits) or any(
                        row is None or row.get("result") not in {"IMPROVED_PRIVATE", "EXACT_PRIVATE"}
                        for row in first_raw):
                    raise ValueError("Unsafe or incomplete raw discovery witness")
                first_carry = audit_carry_pair(stdout, first_raw, False)
                entry["discovery_registry"] = []
                first_registry = audit_correction_registry(
                    stdout, first_raw, first_carry, first_combined,
                    evidence=entry["discovery_registry"])
                discovery = derive_pair_manifest(first_raw, first_journal, first_stages, first_writers)
                entry["carry_discovery"] = discovery
                entry["discovery_exit"] = entry["exit"]
                if discovery["result"] not in {"NO_RESIDUAL", "UNIQUE_PAIR"}:
                    raise ValueError("Carry discovery needs review: " + discovery["result"])
                carry_manifest = discovery["manifest"]
                if carry_manifest:
                    discovery_evidence = (first_commits, first_axis, first_combined, first_seam,
                                          first_stages, first_writers, first_groups,
                                          first_raw, first_journal, first_registry)
                    replay = folder/"carry_replay"
                    replay.mkdir()
                    replay_flags = dict(flags,
                        BSE_PERF01_OUT=str(replay),
                        BLENDER_SCULPT_COLD_START_LOG=str(replay/"cold.log"),
                        BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539=str(replay/"d4.csv"),
                        BLENDER_MULTIRES_LAYER_CARRY_PAIR_RC2=carry_manifest)
                    (replay/"flags.json").write_text(json.dumps(replay_flags, indent=2),
                                                      encoding="utf-8")
                    replay_env = dict(env)
                    replay_env.update(replay_flags)
                    stdout, stderr = replay/"stdout.log", replay/"stderr.log"
                    entry["native_run"] = "carry_replay"
                    with stdout.open("wb") as out, stderr.open("wb") as err:
                        entry["exit"] = subprocess.run(command, env=replay_env, stdout=out,
                                                       stderr=err, timeout=1800).returncode
                    if entry["exit"]:
                        raise RuntimeError(f"Native carry replay exit {entry['exit']}")
            if args.fp32_low_shadow:
                from stable01_fp32_low_review import review
                logs = [folder/"stdout.log"]
                if stdout != logs[0]:
                    logs.append(stdout)
                entry["fp32_low_shadow"] = review(line for log in logs for line in
                    log.read_text(encoding="utf-8",errors="replace").splitlines())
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
                    raw, journal = audit_raw_position_and_carry(stdout, seam)
                    if not raw or not journal:
                        raise ValueError("Q04/Q05 witness missing in this native build")
                    entry["raw_position_shadow"] = raw
                    entry["carry_payload_journal"] = journal
                    entry["carry_payload_transitions"] = compare_carry_payloads(journal)
                    entry["carry_pair_shadow"] = audit_carry_pair(stdout, raw, bool(carry_manifest))
                    entry["correction_registry"] = []
                    audit_correction_registry(stdout, raw, entry["carry_pair_shadow"], combined,
                                              evidence=entry["correction_registry"])
                    if discovery_evidence is not None:
                        replay_evidence = (entry["commits"], axis, combined, seam, stages, 
                                           entry["axis_payload_seam_writers"],
                                           entry["axis_payload_seam_group_search"], raw, journal,
                                           [[row for row in group if row["lane"] == "CURRENT"]
                                            for group in entry["correction_registry"]])
                        if replay_evidence != discovery_evidence:
                            raise ValueError("Carry replay changed the discovery evidence")
                        if any(row["result"] != "EXACT_PRIVATE"
                               for row in entry["carry_pair_shadow"]
                               if int(row["boundary_before"])):
                            raise ValueError("Discovered carry did not pass the native full-surface gate")
                    entry["q09_boundary"] = audit_q09_boundary_lines(
                        stdout.read_text(encoding="utf-8", errors="replace").splitlines())
                    if entry["q09_boundary"]["result"] == "FAIL":
                        raise ValueError("Q09 boundary evidence failed: " +
                                         "; ".join(entry["q09_boundary"]["reasons"]))
                    entry["bound_qualification"] = qualify_bound_residuals(entry["correction_registry"])
                    if args.require_bound_residuals and entry["bound_qualification"]["result"] != "MATCH_PRIVATE":
                        raise ValueError("Q07E4/Q07F qualification failed: " +
                                         "; ".join(entry["bound_qualification"]["reasons"]))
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
        except (ValueError, RuntimeError, KeyError, TypeError, OSError,
                subprocess.TimeoutExpired) as exc:
            entry["error"] = f"{type(exc).__name__}: {exc}"
        if args.fp32_low_shadow and entry.get("fp32_low_shadow", {}).get("result") != "EXACT_RAW":
            entry.setdefault("error", "FP32 Low shadow requires complete exact PRIVATE and BOUND observations")
        print(folder.name, entry.get("error", "trace captured"), flush=True)
        (root/"float_trace_review.json").write_text(json.dumps(report, indent=2)+"\n",
                                                   encoding="utf-8")
    failed = any("error" in row for row in report.values())
    summary = {"source_head": args.commit, "binary_sha256": binary_sha,
               "strict": args.require_bound_residuals, "authority": 0,
               "fixtures": {name: {"error": row.get("error"),
                                  "qualification": row.get("bound_qualification"),
                                  "q09_boundary": row.get("q09_boundary"),
                                  "fp32_low_shadow": row.get("fp32_low_shadow")}
                            for name, row in report.items()},
               "historical_exercised": any(row.get("bound_qualification", {}).get("historical", 0)
                                           for row in report.values()),
               "residual_io": "NOT_REQUESTED", "result": "INCOMPLETE",
               "q09_second_stroke": "NOT_EXERCISED",
               "q09_boundary_exercised": any(
                   row.get("q09_boundary", {}).get("observed", 0) for row in report.values())}
    if args.require_bound_residuals and not summary["historical_exercised"]:
        summary["error"] = "No HISTORICAL lane exercised"
        print("Q07E4/Q07F qualification failed: no HISTORICAL lane exercised", flush=True)
        failed = True
    if args.residual_io:
        from rc2_residual_io_runner import run_residual_io
        # Run against the same SHA-pinned ordinary legacy fixture, independently
        # of numerical solver outcome. Do not mutate original campaign files.
        cell = next(cell for cell in cells if cell["cell"].startswith("ordinary"))
        original = campaign_dir/cell["cell"]/Path(cell["output"]).name
        try:
            io_ok = run_residual_io(exe, args.source.resolve(), original/"factory_layer.blend",
                                    cell["fixture_sha256"], root/"residual_io")
        except (ValueError, RuntimeError, KeyError, TypeError, OSError,
                subprocess.TimeoutExpired) as exc:
            summary["residual_io_error"] = f"{type(exc).__name__}: {exc}"
            io_ok = False
        summary["residual_io"] = "PASS" if io_ok else "FAIL"
        pending_report = root/"residual_io/q09_pending/q09_pending_review.json"
        summary["q09_synthetic_pending"] = (json.loads(pending_report.read_bytes()).get("result", "INCOMPLETE")
                                            if pending_report.is_file() else "NOT_EXERCISED")
        failed |= not io_ok
    summary["result"] = ("FAIL" if failed else "MATCH_PRIVATE" if args.require_bound_residuals
                         else "DIAGNOSTIC_COMPLETE")
    (root/"campaign_qualification.json").write_text(json.dumps(summary, indent=2)+"\n",
                                                     encoding="utf-8")
    return int(failed)


if __name__ == "__main__":
    raise SystemExit(main())
