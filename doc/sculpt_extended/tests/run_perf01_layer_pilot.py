"""Same-binary PERF01 pilot; creates and uses only a disposable factory fixture."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import statistics
import shutil
import subprocess
import time

CANDIDATE_FLOOR = "e0f259b52ceab2fe2e58afc478dd8dc0a4be37d2"


def sha(path):
    digest = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def write(path, data):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    tmp.replace(path)


def timing_summary(rows):
    if not rows:
        return None
    warm = rows[1:]
    result = dict(first=rows[0], warm_count=len(warm))
    for k in ("stroke_ms", "commit_ms", "update_ms", "total_ms"):
        values = sorted(float(row[k]) for row in warm)
        result[k] = (dict(median=statistics.median(values),
                          p95=values[math.ceil(0.95 * len(values)) - 1],
                          raw=values) if values else None)
    return result


def layer_commit_evidence(log, route, repeat):
    bases = {}
    layers = {}
    pending_layers = []
    for line in log.splitlines():
        if line.startswith("[MULTIRES_AUDIT_BEGIN] "):
            pending_layers = []
        elif line.startswith("[MULTIRES_LAYER_AUDIT] "):
            pending_layers.append(json.loads(line.split("] ", 1)[1]))
        elif line.startswith("[MULTIRES_BASE_AUDIT] "):
            row = json.loads(line.split("] ", 1)[1])
            bases[row["label"]] = row
            layers[row["label"]] = pending_layers
    protected = ("native_hash", "cage_hash", "mask_base_hash", "mask_master_hash",
                 "visibility_base_hash", "visibility_master_hash")
    if "INITIAL" not in bases:
        return dict(result="NOT_EXERCISED", reason="missing fingerprint")
    initial = bases["INITIAL"]
    checks = []
    for i in range(repeat):
        edit, after = "EDITED_" + str(i), "AFTER_" + str(i)
        before = "INITIAL" if i == 0 else "AFTER_" + str(i - 1)
        if any(k not in bases for k in (before, edit, after)):
            return dict(result="INCOMPLETE", checks=checks)
        begin = re.search(r"(?m)^PERF01_COMMIT_BEGIN " + str(i) + r"\s*$", log)
        end = re.search(r"(?m)^PERF01_COMMIT_END " + str(i) + r"\s*$", log)
        interval = log[begin.end():end.start()] if begin and end and begin.end() < end.start() else ""
        local = "[PERF02_LAYER_PUBLISH] result=COMMITTED" in interval
        refusal = "[PERF02_LAYER_PUBLISH] result=REFUSED" in interval
        global_route = "[LAYER_COMMIT_ROUTE] route=GLOBAL" in interval
        exact_protected = all(bases[k][p] == initial[p]
                              for k in (edit, after) for p in protected)
        previous_layer = layers[before]
        after_layer = layers[after]
        active = int(initial.get("active", 0))
        same_layout = (len(previous_layer) == len(after_layer) == len(layers[edit]) == len(layers["INITIAL"]) and
                       0 <= active < len(after_layer))
        inactive_exact = same_layout and all(
            previous_layer[j] == layers[edit][j] == after_layer[j] == layers["INITIAL"][j]
            for j in range(len(after_layer)) if j != active)
        active_changed = (same_layout and
                          previous_layer[active]["grids_hash"] != after_layer[active]["grids_hash"])
        active_metadata_exact = same_layout and all(
            previous_layer[active].get(k) == after_layer[active].get(k)
            for k in ("index", "name", "level", "visible", "strength", "l0_hash"))
        active_changed = active_changed and inactive_exact and active_metadata_exact
        checks.append(dict(index=i, pending_before_commit=bool(bases[edit]["pending_coords"]),
                           clean_after=not bases[after]["pending_coords"],
                           local=local, refusal=refusal, global_route=global_route,
                           protected=exact_protected, active_changed=active_changed,
                           inactive_exact=inactive_exact, active_metadata_exact=active_metadata_exact,
                           invalid=sum(bases[k]["invalid"] for k in (before, edit, after))))
    exercised = sum(c["pending_before_commit"] and
                    (c["local"] if route == "STAGED" else
                     (c["refusal"] and c["global_route"]) if route == "REJECT" else
                     c["global_route"] and not c["local"] and not c["refusal"])
                    for c in checks)
    safe = all(c["protected"] and c["active_changed"] and c["clean_after"] and
               not c["invalid"] for c in checks)
    return dict(result="OBSERVED_REVIEW_REQUIRED" if repeat > 0 and exercised == repeat and safe else
                "FAIL" if not safe else "INCOMPLETE" if exercised else "NOT_EXERCISED", checks=checks,
                explicit_route_exercised=exercised, requested_route=route,
                full_surface_parity_verified=False, production_authority=False)


def base_sparse_evidence(log, route, repeat):
    # The native probe itself requires a successful retained and clean view.
    # A sparse observation is diagnostic only; it cannot detect missing writers.
    bases = {}
    for line in log.splitlines():
        if line.startswith("[MULTIRES_BASE_AUDIT] "):
            row = json.loads(line.split("] ", 1)[1])
            bases[row["label"]] = row
    if "INITIAL" not in bases:
        return dict(result="NOT_EXERCISED", reason="missing fingerprint")
    initial = bases["INITIAL"]
    protected = ("cage_hash", "mask_base_hash", "mask_master_hash",
                 "visibility_base_hash", "visibility_master_hash")
    checks = []
    for i in range(repeat):
        edit, after = "EDITED_" + str(i), "AFTER_" + str(i)
        before = "INITIAL" if i == 0 else "AFTER_" + str(i - 1)
        if any(k not in bases for k in (before, edit, after)):
            return dict(result="INCOMPLETE", checks=checks)
        begin = re.search(r"(?m)^PERF01_COMMIT_BEGIN " + str(i) + r"\s*$", log)
        end = re.search(r"(?m)^PERF01_COMMIT_END " + str(i) + r"\s*$", log)
        interval = log[begin.end():end.start()] if begin and end and begin.end() < end.start() else ""
        observations = [dict(re.findall(r"(\w+)=([^\s]+)", line))
                        for line in interval.splitlines()
                        if line.startswith("[PERF02_SPARSE_OBSERVE]")]
        arms = [dict(re.findall(r"(\w+)=([^\s]+)", line))
                for line in interval.splitlines()
                if line.startswith("[PERF02_SPARSE_ARM]")]
        checks.append(dict(index=i,
                           pending=bool(bases[edit]["pending_coords"]),
                           clean=not bases[after]["pending_coords"],
                           native_changed=bases[after]["native_hash"] != bases[before]["native_hash"],
                           protected=all(bases[k][p] == initial[p]
                                         for k in (edit, after) for p in protected),
                           invalid=sum(bases[k]["invalid"] for k in (before, edit, after)),
                           retained="[T151_GEOMETRY_PROBE] result=OBSERVED" in interval,
                           arms=arms, observations=observations))
    safe = all(c["protected"] and c["native_changed"] and c["clean"] and not c["invalid"]
               for c in checks)
    observed = sum(c["pending"] and c["retained"] and any(
        o.get("result") == "OBSERVED_UNVERIFIED" and int(o.get("changed_samples", "0")) > 0
        and o.get("dense_baseline") == "0" and o.get("authority") == "0"
        for o in c["observations"]) for c in checks)
    exercised = (observed > 0 and any(a.get("result") == "ARMED" for c in checks for a in c["arms"])
                 if route == "BASE_SPARSE" else
                 all(c["pending"] and c["retained"] and not c["arms"] and not c["observations"]
                     for c in checks))
    return dict(result="OBSERVED_REVIEW_REQUIRED" if safe and exercised else
                "FAIL" if not safe else "NOT_EXERCISED", checks=checks,
                observed_sparse_windows=observed, coverage_verified=False, production_authority=False)


def layer_observation_evidence(log, mode):
    """Observation lane only; a matching window never proves native admission."""
    rows = []
    for line in log.splitlines():
        if line.startswith(("[T1539_PREWRITE_ARM]", "[T1539_PREWRITE_SHADOW]",
                            "[T1539_SPARSE_COVERAGE_CANDIDATE]", "[PERF02_SPARSE_ARM]",
                            "[PERF02_SPARSE_OBSERVE]", "[PERF03_LAYER_OBSERVATION]")):
            row = dict(re.findall(r"(\w+)=([^\s]+)", line))
            row["event"] = line.split("]", 1)[0][1:]
            rows.append(row)
    arms = {r["window"] for r in rows if r["event"] in
            ("T1539_PREWRITE_ARM", "PERF02_SPARSE_ARM") and r.get("result") == "ARMED"}
    if mode == "dense":
        matches = {r["window"] for r in rows if r["event"] == "T1539_PREWRITE_SHADOW" and
                   r.get("result") == "MATCH_NET_SHADOW" and int(r.get("changed_samples", "0")) > 0}
        candidates = {r["window"] for r in rows if r["event"] == "T1539_SPARSE_COVERAGE_CANDIDATE"
                      and r.get("result") == "MATCH"}
        observed = arms & matches & candidates
    else:
        observed = arms & {r["window"] for r in rows if r["event"] == "PERF02_SPARSE_OBSERVE" and
                           r.get("result") == "OBSERVED_UNVERIFIED" and
                           int(r.get("changed_samples", "0")) > 0}
    return dict(result="OBSERVED_REVIEW_REQUIRED" if observed else "NOT_EXERCISED",
                windows=sorted(observed), rows=rows, production_authority=False)


def layer_grid_snapshots(log):
    """Read bounded native per-grid diagnostics; refuse partial/duplicate records."""
    snapshots = {}
    pending = {}
    layer_records = {}
    active = None
    invalid = False
    for line in log.splitlines():
        try:
            if line.startswith("[MULTIRES_AUDIT_BEGIN] "):
                # An unfinished previous block must never become valid evidence.
                if isinstance(active, str):
                    snapshots[active] = dict(complete=False)
                active = json.loads(line.split("] ", 1)[1])
                pending = {}
                layer_records = {}
                invalid = not isinstance(active, str)
            elif line.startswith("[PERF03_LAYER_GRID_INVALID]"):
                invalid = True
            elif line.startswith("[PERF03_LAYER_GRID] "):
                pairs = re.findall(r"(\w+)=([^\s]+)", line)
                row = dict(pairs)
                key = (int(row["layer"]), int(row["grid"]))
                invalid |= (active is None or len(pairs) != len(row) or key in pending or
                            min(key) < 0 or row["valid"] != "1" or row["invalid"] != "0" or
                            row["allocated"] not in ("0", "1") or
                            any(not re.fullmatch(r"[0-9a-f]{16}", row[k])
                                for k in ("logical", "exact")) or
                            any(int(row[k]) < 0 for k in ("nonzero", "negative_zero")) or
                            (row["allocated"] == "0" and
                             (int(row["nonzero"]) != 0 or int(row["negative_zero"]) != 0)))
                pending[key] = row
            elif line.startswith("[MULTIRES_LAYER_AUDIT] "):
                row = json.loads(line.split("] ", 1)[1])
                index = row["index"]
                invalid |= (active is None or type(index) is not int or index < 0 or
                            index in layer_records or row["payload_read"] != 1 or
                            row["invalid"] != 0 or
                            not re.fullmatch(r"[0-9a-f]{16}", row["l0_hash"]))
                layer_records[index] = row
            elif line.startswith("[MULTIRES_BASE_AUDIT] "):
                base = json.loads(line.split("] ", 1)[1])
                label = base["label"]
                layers, corners = base["layers"], base["corners"]
                # Bound host-side expected-key construction even for malformed logs.
                valid_size = (type(layers) is int and type(corners) is int and
                              0 < layers <= 64 and 0 < corners <= 8192)
                expected = ({(layer, grid) for layer in range(layers)
                             for grid in range(corners)} if valid_size else set())
                complete = (not invalid and active == label and label not in snapshots and
                            bool(expected) and set(pending) == expected and
                            set(layer_records) == set(range(layers)) and
                            base["invalid"] == 0 and
                            bool(re.fullmatch(r"[0-9a-f]{16}", base["metadata_hash"])))
                snapshots[label] = dict(rows=pending.copy(), complete=complete,
                                        metadata_hash=base["metadata_hash"],
                                        l0_hashes={k: v["l0_hash"] for k, v in layer_records.items()})
                active = None
                invalid = True
        except (ValueError, KeyError, TypeError, AttributeError):
            invalid = True
    if isinstance(active, str):
        snapshots[active] = dict(complete=False)
    return snapshots


def layer_grid_compare(before, after):
    if not before or not after or not before["complete"] or not after["complete"]:
        return dict(result="NOT_AVAILABLE")
    a, b = before["rows"], after["rows"]
    if set(a) != set(b):
        return dict(result="LAYOUT_MISMATCH")
    logical_changed = [list(k) for k in a if a[k]["logical"] != b[k]["logical"]]
    exact_changed = [list(k) for k in a if a[k]["exact"] != b[k]["exact"]]
    allocation_changed = [list(k) for k in a if a[k]["allocated"] != b[k]["allocated"]]
    metadata_available = all("metadata_hash" in snap and "l0_hashes" in snap
                             for snap in (before, after))
    metadata_equal = (before["metadata_hash"] == after["metadata_hash"]
                      if metadata_available else None)
    l0_equal = (before["l0_hashes"] == after["l0_hashes"] if metadata_available else None)
    return dict(result="MEASURED", logical_changed=logical_changed,
                exact_changed=exact_changed, allocation_changed=allocation_changed,
                metadata_equal=metadata_equal, l0_equal=l0_equal,
                allocated_zero_compactions=sum(
                    a[k]["allocated"] == "1" and b[k]["allocated"] == "0" and
                    a[k]["nonzero"] == b[k]["nonzero"] == "0"
                    for k in a), hash_evidence_only=True)


def protection_classes_exercised(protection):
    """Distinguish a visible full-mask sample, a hidden sample and fractional Mask."""
    try:
        return (0 < int(protection["selected_full"]) <= int(protection["fully_masked"]) and
                0 < int(protection["selected_hidden"]) <= int(protection["hidden"]) and
                0 < int(protection["selected_partial"]) <= int(protection["partial"]) and
                int(protection["selected_full"]) + int(protection["selected_hidden"]) ==
                int(protection["selected_protected"]))
    except (TypeError, KeyError, ValueError):
        return False


def protected_brush_evidence(effects, comparisons):
    """Require actual protected and editable samples; never infer empty as safe."""
    rows = list(effects.values()) + list(comparisons.values())
    return bool(effects) and bool(comparisons) and all(
        row.get("status") == "MEASURED" and row.get("exact_protection") is True and
        row.get("nonfinite_samples") == 0 and row.get("protected_changed") == 0 and
        all(row.get(key, 0) > 0 for key in
            ("fully_masked_before", "hidden_before", "partially_masked_before"))
        for row in rows) and all(row.get("unprotected_changed", 0) > 0
                                 for row in effects.values())


def canonical_publication_readiness(row):
    """Diagnostic gates only; an exact preview is not a write permit."""
    required = ("closure_exact", "position_preview_exact", "normal_oracle_exact",
                "normal_preview_exact", "pbvh_preview_exact", "bounds_preview_exact",
                "normal_queue_fully_covered", "pbvh_restitch_queue_union_exact",
                "protection_exercised_exact", "protection_classes_exercised")
    blockers = [key for key in required if row.get(key) is not True]
    if row.get("result") != "EXACT":
        blockers.insert(0, "core_oracle")
    return dict(result="BLOCKED" if blockers else "DIAGNOSTIC_GATES_MET",
                blockers=blockers, production_authority=False)


def canonical_oracle_evidence(log, repeat):
    """Only explicit commit windows; never grant authority for missing evidence."""
    def record(interval, tag):
        # Match complete records, including malformed duplicates. Never let a
        # later duplicate field silently overwrite an earlier observation.
        found = re.findall(r"(?m)^\[PERF06_CANONICAL_" + tag +
                           r"\][ \t]*([^\r\n]*)\r?$", interval)
        if len(found) != 1:
            return None
        fields = {}
        for token in found[0].split():
            match = re.fullmatch(r"(\w+)=([^\s=]+)", token)
            if match is None or match[1] in fields:
                return None
            fields[match[1]] = match[2]
        return fields if fields.get("authority") == "0" else None

    # A nested, duplicated, reordered or extra commit window cannot be
    # attributed unambiguously to a particular native publication.
    markers = re.findall(r"(?m)^PERF01_COMMIT_(BEGIN|END)[ \t]+([0-9]+)[ \t]*\r?$", log)
    expected = [(kind, str(i)) for i in range(repeat) for kind in ("BEGIN", "END")]
    ordered_windows = markers == expected
    rows = []
    kinds = ("INTERIOR", "SEAM", "COVERAGE")
    for i in range(repeat):
        begins = list(re.finditer(r"(?m)^PERF01_COMMIT_BEGIN " + str(i) + r"[ \t]*\r?$", log))
        ends = list(re.finditer(r"(?m)^PERF01_COMMIT_END " + str(i) + r"[ \t]*\r?$", log))
        row = dict(index=i, result="INCOMPLETE")
        if ordered_windows and len(begins) == len(ends) == 1 and begins[0].end() < ends[0].start():
            interval = log[begins[0].end():ends[0].start()]
            details = {}
            for kind in kinds:
                fields = record(interval, kind + "_ORACLE")
                if fields is None:
                    continue
                try:
                    detail = dict(result=fields["result"], samples=int(fields["samples"]),
                                  bit_changed=int(fields["bit_changed"]),
                                  nonfinite=int(fields["nonfinite"]))
                    if kind == "COVERAGE":
                        detail["changed_inside"] = int(fields["changed_inside"])
                    details[kind] = detail
                except (KeyError, ValueError):
                    continue
            row["probes"] = details
            closure = record(interval, "CLOSURE_ORACLE")
            try:
                closure_exact = (closure is not None and closure["result"] == "EXACT" and
                                 int(closure["local"]) == int(closure["global"]) > 0)
            except (KeyError, ValueError):
                closure_exact = False
            row["closure_exact"] = closure_exact
            preview = record(interval, "PREVIEW")
            row["preview"] = None
            row["position_preview_exact"] = False
            # B02 evidence is a separate gate; no implicit grant of publication.
            for tag in ("NORMAL_ORACLE", "NORMAL_PREVIEW", "PBVH_PREVIEW",
                        "PBVH_RESTITCH", "PROTECTION", "LIVE_BINDING",
                        "QUEUE_PLAN", "BOUNDS_PREVIEW", "RAW_CACHE", "LIVE_EVALUATOR",
                        "RETAINED_ASSETS", "LIVE_ADMISSION"):
                row[tag.lower()] = record(interval, tag)
            def exact_fields(tag, positive, zero):
                data = row.get(tag)
                try:
                    return (data is not None and data["result"] == "EXACT" and
                            all(int(data[k]) > 0 for k in positive) and
                            all(int(data[k]) == 0 for k in zero))
                except (KeyError, ValueError):
                    return False
            row["normal_oracle_exact"] = exact_fields(
                "normal_oracle", ("samples", "excluded"), ("bit_changed", "nonfinite"))
            row["normal_preview_exact"] = exact_fields(
                "normal_preview", ("targets", "samples"),
                ("bit_changed", "nonfinite", "live_stores"))
            row["pbvh_preview_exact"] = exact_fields(
                "pbvh_preview", ("grids", "nodes", "total_nodes"), ("live_stores",))
            if row["pbvh_preview_exact"]:
                v = row["pbvh_preview"]
                row["pbvh_preview_exact"] = int(v["nodes"]) <= int(v["total_nodes"])
            if row["normal_preview_exact"]:
                v = row["normal_preview"]
                row["normal_preview_exact"] = int(v["targets"]) <= int(v["samples"])
            v = row["live_evaluator"]
            try:
                row["live_evaluator_exact_observed"] = (
                    v is not None and v["result"] == "EXACT_OBSERVED" and
                    int(v["samples"]) > 0 and
                    all(int(v[k]) == 0 for k in (
                        "final_changed", "limit_changed", "du_changed", "dv_changed",
                        "nonfinite", "omitted")))
            except (TypeError, KeyError, ValueError):
                row["live_evaluator_exact_observed"] = False
            row["bounds_preview_exact"] = exact_fields(
                "bounds_preview", ("leaves", "samples"),
                ("bit_changed", "nonfinite", "untouched_changed", "live_stores"))
            queue = row["queue_plan"]
            try:
                pending, covered, partial, outside = (
                    int(queue[k]) for k in ("normal_pending", "fully_covered", "partial", "outside"))
                row["normal_queue_fully_covered"] = (
                    queue["result"] == "OBSERVED" and min(pending, covered, partial, outside) >= 0
                    and pending == covered + partial + outside and partial == outside == 0
                    and int(queue["consumed"]) == 0
                    and 0 <= int(queue["bounds_pending"]) <= int(queue["planned_bounds"]))
            except (TypeError, KeyError, ValueError):
                row["normal_queue_fully_covered"] = False
            row["pbvh_restitch_exact"] = exact_fields(
                "pbvh_restitch", ("faces", "samples"),
                ("position_changed", "normal_changed", "nonfinite"))
            restitch = row["pbvh_restitch"]
            try:
                row["pbvh_restitch_queue_union_exact"] = (
                    row["pbvh_restitch_exact"] and restitch["scope"] == "QUEUE_UNION" and
                    0 <= int(restitch["pending"]) <= int(restitch["planned"]) and
                    int(restitch["planned"]) > 0 and int(restitch["consumed"]) == 0 and
                    queue is not None and int(queue["normal_pending"]) == int(restitch["pending"]))
            except (TypeError, KeyError, ValueError):
                row["pbvh_restitch_queue_union_exact"] = False
            protection = row["protection"]
            try:
                row["protection_exercised_exact"] = (
                    protection is not None and protection["result"] == "EXACT_EXERCISED" and
                    0 < int(protection["selected_protected"]) <= int(protection["protected"]) and
                    all(int(protection[k]) == 0 for k in (
                        "live_changed", "master_changed", "mask_changed", "hidden_changed",
                        "nonfinite", "invalid_masks")))
            except (TypeError, KeyError, ValueError):
                row["protection_exercised_exact"] = False
            row["protection_classes_exercised"] = protection_classes_exercised(protection)
            if preview is not None:
                fields = preview
                try:
                    row["preview"] = dict(result=fields["result"], **{
                        k: int(fields[k]) for k in ("targets", "samples", "bit_changed",
                                                   "nonfinite", "live_stores")})
                    v = row["preview"]
                    row["position_preview_exact"] = (
                        v["result"] == "EXACT" and 0 < v["targets"] <= v["samples"] and
                        v["bit_changed"] == v["nonfinite"] == v["live_stores"] == 0)
                except (KeyError, ValueError):
                    pass
            if len(details) == len(kinds) and closure_exact:
                exact = all(v["result"] == "EXACT" and v["samples"] > 0 and
                            v["bit_changed"] == v["nonfinite"] == 0 for v in details.values())
                coverage = details["COVERAGE"]
                exact = exact and 0 < coverage["changed_inside"] <= coverage["samples"]
                row["result"] = "EXACT" if exact else "MISMATCH_OR_INCOMPLETE"
            if "[PERF06_CANONICAL_FULL_ORACLE] result=INCONCLUSIVE" in interval:
                row["result"] = "INCOMPLETE"
        row["publication_readiness"] = canonical_publication_readiness(row)
        rows.append(row)
    result = ("EXACT" if repeat > 0 and all(v["result"] == "EXACT" for v in rows)
              else "MISMATCH_OR_INCOMPLETE")
    return dict(result=result, commits=rows,
                publication_readiness=dict(
                    result=("DIAGNOSTIC_GATES_MET" if repeat > 0 and all(
                        v["publication_readiness"]["result"] == "DIAGNOSTIC_GATES_MET"
                        for v in rows) else "BLOCKED"),
                    production_authority=False),
                position_preview_exact=(result == "EXACT" and all(
                    v.get("position_preview_exact") is True for v in rows)),
                normal_oracle_exact=(result == "EXACT" and all(
                    v.get("normal_oracle_exact") is True for v in rows)),
                derived_preview_exact=(result == "EXACT" and all(
                    v.get("position_preview_exact") is True and
                    v.get("normal_oracle_exact") is True and
                    v.get("normal_preview_exact") is True and
                    v.get("pbvh_preview_exact") is True for v in rows)),
                protection_exercised_exact=(result == "EXACT" and all(
                    v.get("protection_exercised_exact") is True for v in rows)),
                pbvh_restitch_exact=(result == "EXACT" and all(
                    v.get("pbvh_restitch_exact") is True for v in rows)),
                bounds_preview_exact=(result == "EXACT" and all(
                    v.get("bounds_preview_exact") is True for v in rows)),
                normal_queue_fully_covered=(repeat > 0 and all(
                    v.get("normal_queue_fully_covered") is True for v in rows)),
                retained_assets_observed=(result == "EXACT" and all(
                    (v.get("retained_assets") or {}).get("result") == "REUSED" and
                    (v.get("retained_assets") or {}).get("reason") == "asset_identity"
                    for v in rows)),
                live_evaluator_exact_observed=(result == "EXACT" and all(
                    v.get("live_evaluator_exact_observed") is True for v in rows)),
                live_admission_observed=(repeat > 0 and all(
                    (v.get("live_admission") or {}).get("result") == "ADMITTED" and
                    (v.get("live_admission") or {}).get("reason") == "read_only_comparison"
                    for v in rows)),
                live_binding_observed_match=(repeat > 0 and all(
                    (v.get("live_binding") or {}).get("result") == "OBSERVED_MATCH"
                    for v in rows)),
                production_authority=False)


def classify_layer_persistence(changed_channels, grid_evidence):
    """Classify observed hash discrepancies without granting production authority."""
    changed = set(changed_channels)
    if not grid_evidence or grid_evidence.get("result") != "MEASURED":
        return "GRID_EVIDENCE_INCOMPLETE"
    if grid_evidence["logical_changed"]:
        return "LOGICAL_GRID_HASH_MISMATCH"
    if grid_evidence["exact_changed"]:
        return "EXACT_GRID_HASH_MISMATCH"
    if changed - {"layer_hash"}:
        return "OTHER_CAPTURED_CHANNEL_MISMATCH"
    if changed:
        allocation = grid_evidence["allocation_changed"]
        if allocation and grid_evidence["allocated_zero_compactions"] == len(allocation):
            return "RAW_HASH_WITH_ZERO_COMPACTION_OBSERVED"
        if allocation:
            return "RAW_HASH_WITH_ALLOCATION_CHANGE_OBSERVED"
        return "RAW_HASH_UNEXPLAINED"
    if grid_evidence["allocation_changed"]:
        return "ALLOCATION_CHANGED_WITHOUT_RAW_HASH_CHANGE"
    return "OBSERVED_HASHES_MATCH"


def classify_layer_semantics(changed_channels, grid_evidence):
    """Independent observed semantic evidence; never waive the raw hash gate."""
    classification = classify_layer_persistence(changed_channels, grid_evidence)
    if not grid_evidence or grid_evidence.get("result") != "MEASURED":
        return "INCOMPLETE"
    if grid_evidence.get("metadata_equal") is False or grid_evidence.get("l0_equal") is False:
        return "METADATA_OR_L0_MISMATCH"
    if grid_evidence.get("metadata_equal") is not True or grid_evidence.get("l0_equal") is not True:
        return "INCOMPLETE"
    if classification == "RAW_HASH_WITH_ZERO_COMPACTION_OBSERVED":
        return "OBSERVED_ZERO_COMPACTION_EQUIVALENCE"
    if classification == "OBSERVED_HASHES_MATCH":
        return "OBSERVED_SEMANTIC_HASHES_MATCH"
    return classification


def strength_payload_stable(evidence):
    """Strength may change metadata; persistent grid/L0 data must not change."""
    return (evidence.get("result") == "MEASURED" and
            evidence.get("logical_changed") == [] and evidence.get("exact_changed") == [] and
            evidence.get("allocation_changed") == [] and evidence.get("l0_equal") is True)


def reconstruction_integrity(comparisons):
    """Hard invariants only. Numeric displacement tolerances remain reviewable.
    Cross-route cumulative drift is not attributable to the writer unless
    the edited inputs are equivalent."""
    return all(row.get("status") == "MEASURED" and
               row.get("exact_protection") is True and
               row.get("nonfinite_samples") == 0
               for row in comparisons.values()) and bool(comparisons)


def regional_eval_evidence(log, tiled, native_derivatives):
    """Route and scalar-repair observations; not numerical parity."""
    rows = re.findall(
        r"(?m)^\[PERF06_REGIONAL_EVAL\] route=(TILED|FACE_BATCH) "
        r"native_derivatives=([01]) requested_tiles=([01]) repairs=(\d+)\s*$", log)
    expected_route = "TILED" if tiled else "FACE_BATCH"
    exact_route = bool(rows) and all(
        route == expected_route and int(native) == int(native_derivatives) and
        int(requested) == int(tiled) and (native_derivatives or int(repairs) == 0)
        for route, native, requested, repairs in rows)
    repairs = sum(int(row[3]) for row in rows)
    return dict(result="OBSERVED_REVIEW_REQUIRED" if exact_route else "NOT_EXERCISED_OR_MISMATCH",
                calls=len(rows), repairs=repairs, repair_exercised=repairs > 0,
                production_authority=False)


# STABLE01-A4: same-binary controls; never write production preferences.
STABLE_PROFILES = {
    "legacy": {"BLENDER_SCULPT_COMMIT_KEEP_CCG": "0",
               "BLENDER_SCULPT_COMMIT_DEFER_SYNC": "0"},
    "default": {},
    "word_off": {"BLENDER_MULTIRES_XPERF_WORD_CLEAR": "0"},
    "word_default": {},
    "pbvh_off": {"BLENDER_MULTIRES_PBVH_REUSE_FACE_BOUNDS_S300": "0"},
    "pbvh_default": {},
    "scratch_off": {"BLENDER_SCULPT_COMMIT_SCRATCH_NO_SNAPSHOT": "0",
                    "BLENDER_SCULPT_COMMIT_DIRECT_ASSIGN": "0", "BLENDER_SCULPT_COMMIT_DIRECT_TANGENT": "0"},
    "scratch_default": {"BLENDER_SCULPT_COMMIT_DIRECT_ASSIGN": "0", "BLENDER_SCULPT_COMMIT_DIRECT_TANGENT": "0"},
    "compose_off": {"BLENDER_SCULPT_COMMIT_SKIP_COMPOSE": "0"},
    "compose_default": {},
    "assign_off": {"BLENDER_SCULPT_COMMIT_DIRECT_ASSIGN": "0"},
    "assign_default": {},
    "tangent_off": {"BLENDER_SCULPT_COMMIT_DIRECT_TANGENT": "0"},
    "tangent_default": {},
    "sparse_off": {"BLENDER_MULTIRES_LAYER_KEEP_IMPLICIT_ZERO_PERF06": "0"},
    "sparse_default": {},
    "page_off": {"BLENDER_SCULPT_COMMIT_RETAIN_EXACT_PAGES": "0", "BLENDER_MULTIRES_LAYER_KEEP_IMPLICIT_ZERO_PERF06": "0"},
    "page_default": {"BLENDER_MULTIRES_LAYER_KEEP_IMPLICIT_ZERO_PERF06": "0"},
    "domain_off": {},
    "domain_default": {},
    "optimized": {"BLENDER_MULTIRES_LAYER_KEEP_IMPLICIT_ZERO_PERF06": "1"},
}

def stable_profile_flags(flags, profile, phase, reconstruction):
    # Keep only harness variables, not the existing pilot's operational
    # overrides (including explicit zeroes). CHECK may trace; REOPEN may
    # export fingerprints. Neither is an uninstrumented performance lane.
    result = {k: v for k, v in flags.items() if not k.startswith("BLENDER_")}
    if phase != "PREPARE":
        result.update(STABLE_PROFILES[profile])
    if phase == "CHECK":
        result["BLENDER_LAYER_RESP_TRACE"] = "1"
        if profile == "domain_default":
            result["BLENDER_SCULPT_COMMIT_REGIONAL_DOMAIN_SHADOW"] = "1"
        if profile in ("word_off", "word_default"):
            result["BLENDER_MULTIRES_XPERF_TRACE"] = "1"
        if profile in ("pbvh_off", "pbvh_default"):
            result["BLENDER_MULTIRES_PBVH_REUSE_FACE_BOUNDS_VERIFY_S300"] = "1"
    if reconstruction and phase in ("CHECK", "REOPEN"):
        result["BLENDER_MULTIRES_SURFACE_AUDIT03"] = "1"
        result["BLENDER_MULTIRES_LAYER_GRID_AUDIT_PERF03"] = "1"
        result["BLENDER_LAYER_RESP_TRACE"] = "1"
    return result

STABLE_FIXTURE_KEYS = ("source_head", "binary_sha256", "native_script_sha256",
                       "runner_sha256", "level", "grid", "layers", "brush",
                       "size", "repeats", "timing_path", "isolation")

def stable_fixture_origin(origin, identity, fixture):
    original = json.loads((origin / "identity.json").read_text(encoding="utf-8"))
    results = json.loads((origin / "results.json").read_text(encoding="utf-8"))
    phase = original.get("fixture_prepare_phase")
    recovery = identity.get("stable_fixture_policy") == "rc1-neutral-shared-v1"
    policy_ok = (original.get("stable_fixture_policy") == "rc1-neutral-shared-v1" and
                 original.get("stable_profile") is None and
                 original.get("protected_fixture_perf06") is identity.get("protected_fixture_perf06") and
                 original.get("reconstruction") is identity.get("reconstruction")) if recovery else (
                 original.get("stable_profile") == ({"word_default": "word_off", "pbvh_default": "pbvh_off", "scratch_default": "scratch_off", "compose_default": "compose_off", "assign_default": "assign_off", "tangent_default": "tangent_off", "sparse_default": "sparse_off", "page_default": "page_off", "domain_default": "domain_off"}.get(identity.get("stable_profile"), "legacy")) and
                 original.get("stable_fixture_policy") == "neutral-shared-v1")
    if (not policy_ok or
            original.get("fixture_origin") != "PREPARED_NEUTRAL" or
            phase not in ("GLOBAL_PREPARE", "GLOBAL_PREPARE_RETRY1", "GLOBAL_PREPARE_RETRY2") or
            not all(k in original and original[k] == identity[k] for k in STABLE_FIXTURE_KEYS) or
            results.get(phase, {}).get("result") != "COMPLETE_REVIEW_REQUIRED"):
        raise RuntimeError("Invalid common fixture provenance")
    flags = json.loads((origin / phase / "flags.json").read_text(encoding="utf-8"))
    if any(k.upper().startswith("BLENDER_") for k in flags):
        raise RuntimeError("Common fixture preparation was not neutral")
    if recovery and (flags.get("BSE_PERF06_PROTECTED_FIXTURE", "0") !=
                     ("1" if identity["protected_fixture_perf06"] else "0") or
                     flags.get("BSE_PERF01_RECONSTRUCTION") != "1"):
        raise RuntimeError("RC1 fixture preparation flags mismatch")
    source_file = origin / "factory_layer.blend"
    expected = original.get("fixture_sha256")
    if not expected or sha(source_file) != expected or fixture.exists():
        raise RuntimeError("Common fixture digest mismatch")
    shutil.copyfile(source_file, fixture)
    if sha(fixture) != expected or sha(source_file) != expected:
        raise RuntimeError("Common fixture copy mismatch")
    return expected

def rc1_control_flags(flags, phase, route, frame, regional, analytic_first=False,
                      *, prefilter=None, component_census=None, isolated_frame=False):
    result = dict(flags)
    if phase == "PREPARE":
        return {k: v for k, v in result.items() if not k.upper().startswith("BLENDER_")}
    if phase == "CHECK" and route == "STAGED":
        prefilter = regional if prefilter is None else regional and prefilter
        component_census = regional if component_census is None else regional and component_census
        result.update(BLENDER_SCULPT_FAST_TANGENT_SOLVE="1" if frame or isolated_frame else "0",
                      BLENDER_SCULPT_COMMIT_FRAME_CACHE="1" if frame else "0",
                      BLENDER_MULTIRES_LAYER_RETAINED_ASSETS_PERF06="1" if regional else "0",
                      BLENDER_MULTIRES_LAYER_REGIONAL_TRIAL_PREFILTER_STABLE01="1" if prefilter else "0",
                      BLENDER_MULTIRES_LAYER_ANALYTIC_FIRST_STABLE01="1" if regional and analytic_first else "0",
                      BLENDER_MULTIRES_LAYER_COMPONENT_CENSUS_STABLE01="1" if component_census else "0")
        if isolated_frame:
            result["BLENDER_OPENSUBDIV_PREPARED_ASSETS_S02"] = str(int(regional))
    return result


def xperf_probe_flags(mode):
    """Independent diagnostics, not optimized timing or production defaults."""
    return dict(
        BLENDER_MULTIRES_PBVH_REUSE_FACE_BOUNDS_S300=str(int(mode in ("pbvh","combined"))),
        BLENDER_MULTIRES_PBVH_REUSE_FACE_BOUNDS_VERIFY_S300=str(int(mode in ("pbvh","combined"))),
        BLENDER_MULTIRES_XPERF_WORD_CLEAR=str(int(mode in ("word","combined"))),
        BLENDER_MULTIRES_XPERF_JOURNAL_REPLAY=str(int(mode in ("journal","combined"))),
        BLENDER_MULTIRES_XPERF_TRACE=str(int(mode in ("word","combined"))),
        BLENDER_MULTIRES_SUBDIV_TOPOLOGY_TRACE_VSE01=str(int(mode in ("topology","combined"))))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--blender", required=True, type=Path)
    p.add_argument("--binary-commit", required=True)
    p.add_argument("--root", required=True, type=Path)
    p.add_argument("--level", type=int, default=4, choices=range(3, 8))
    p.add_argument("--grid", type=int, default=17, choices=(17, 39))
    p.add_argument("--size", type=int, default=35, choices=(20, 35, 75, 120))
    p.add_argument("--repeats", type=int, default=11, choices=range(2, 33))
    p.add_argument("--timeout", type=int, default=1800)
    p.add_argument("--candidate-ab", action="store_true")
    p.add_argument("--stable-profile", choices=tuple(STABLE_PROFILES),
                   help="STABLE01 defaults, refresh-off, C02-only and isolated Word Clear profiles")
    p.add_argument("--keep-ccg", action="store_true",
                   help="Explicitly request existing retained-view layer commit policy")
    p.add_argument("--base-sparse", action="store_true", help="Native-base independent sparse diagnostic")
    p.add_argument("--layers", type=int, default=1, choices=(1, 3, 5))
    p.add_argument("--brush", choices=("Draw", "Smooth", "Clay Strips"), default="Draw")
    p.add_argument("--layer-oracle", choices=("off", "dense", "sparse"), default="off")
    p.add_argument("--layer-grid-audit", action="store_true")
    p.add_argument("--lifecycle", action="store_true")
    p.add_argument("--subdiv-compare", action="store_true",
                   help="Compare scalar, adaptive scalar, face batch and tiled CCG entry on one immutable fixture")
    p.add_argument("--subdiv-operational-only", action="store_true",
                   help="Compare unset CCG topology/asset defaults with explicit off")
    p.add_argument("--normals-operational-only", action="store_true",
                   help="Compare unset two-row and scheduling defaults with explicit off")
    p.add_argument("--subdiv-fixture", choices=("grid", "cube-mask"), default="grid")
    strength_policy = p.add_mutually_exclusive_group()
    strength_policy.add_argument("--strength-reconstruct", action="store_true",
                                 help="Explicit persistent composition reconstruction")
    strength_policy.add_argument("--strength-direct-control", action="store_true",
                                 help="Explicit legacy incremental Strength A/B control")
    p.add_argument("--smooth-multiscale", choices=("default", "off", "on"), default="default",
                   help="L5 numeric A/B of the experimental isolated two-scale stencil")
    p.add_argument("--packed-undo", action="store_true",
                   help="Opt-in PERF04 layer payload packing; requires new native binary")
    p.add_argument("--undo-raw-fallback", action="store_true",
                   help="Inject compression failure for node zero to exercise native Undo storage")
    p.add_argument("--isolation", choices=("default", "on", "off"), default="default",
                   help="Explicit Preserve Other Layers policy for the selected brush")
    p.add_argument("--toggle-probe", action="store_true",
                   help="Measure four pre-stroke RNA toggles and a separate pre-stroke commit in CHECK")
    p.add_argument("--scale-study", action="store_true",
                   help="Explicit disposable L5-L7 one-layer Draw diagnostic without raw dumps")
    p.add_argument("--reconstruction", action="store_true",
                   help="Small L4 numeric parity and fresh-process reopen (requires numpy)")
    p.add_argument("--canonical-replay", action="store_true",
                   help="PERF05-A: two independent opens of the same published fixture; strict residual localization")
    p.add_argument("--canonical-oracle-perf06", action="store_true",
                   help="Require independent interior/seam reference for every staged commit")
    p.add_argument("--xperf-normal-mode", choices=("strict", "adaptive"), default="adaptive",
                   help="Detached F20 comparison in STAGED CHECK only; no timing override")
    p.add_argument("--xperf-rebuild-ccg", action="store_true",
                   help="F21 control: explicitly disable retained CCG and deferred sync")
    p.add_argument("--xperf-refresh-pair", choices=("10", "01"),
                   help="F22 mixed KEEP_CCG/DEFER_SYNC request; observe actual route, no assumed equivalence")
    p.add_argument("--timing-path", choices=("fixed", "offset"), default="fixed",
                   help="Separate deterministic timing workload; offset is not a retry")
    p.add_argument("--verify-timing-effects", action="store_true",
                   help="F21 separate timing lane: hash each edited/published state outside timers")
    p.add_argument("--xperf-shadow-normals", action="store_true",
                   help="F22-I1 bounded verified borrowed history in STAGED CHECK only")
    p.add_argument("--xperf-producer-census", action="store_true",
                   help="Observe native normal producers in STAGED CHECK only")
    p.add_argument("--keep-implicit-zero", action="store_true",
                   help="Opt-in C02 on global/fallback CHECK and TIMING; separate A/B")
    p.add_argument("--shared-raw-perf06", action="store_true",
                   help="Enable per-commit raw position reuse in canonical CHECK only")
    p.add_argument("--live-compare-perf06", action="store_true",
                   help="Read-only live evaluator A/B with native lifetime and mutation probes")
    p.add_argument("--shared-receipt-probe", action="store_true",
                   help="Capture existing master-write observations in CHECK only")
    p.add_argument("--shared-frame-cache-perf06", action="store_true",
                   help="Enable existing fast tangent solve and Commit Frame Cache in STAGED CHECK")
    p.add_argument("--retained-assets-perf06", action="store_true",
                   help="Reuse detached pre-commit S02 topology/assets in candidate CHECK only")
    p.add_argument("--regional-native-derivatives-perf06", action="store_true",
                   help="Independent local native derivative repair candidate")
    p.add_argument("--regional-tiled-perf06", action="store_true",
                   help="Independent regional S04 tiled evaluation candidate")
    p.add_argument("--protected-fixture-perf06", action="store_true",
                   help="L4 Draw: native full/partial Mask and Hide bands plus base Face Sets")
    p.add_argument("--stable-protected-repair", action="store_true",
                   help="S03 exact scratch repair on protected GLOBAL/REJECT CHECK only")
    p.add_argument("--stable-fixture-origin", type=Path,
                   help="Reuse a verified neutral LEGACY run fixture; no artist files")
    p.add_argument("--rc1-shared-fixture", action="store_true",
                   help="Neutral RC1 fixture and explicit STAGED CHECK controls")
    p.add_argument("--rc1-analytic-first", action="store_true",
                   help="Try a fully verified analytic proposal before numeric probes")
    p.add_argument("--rc1-isolated-controls", action="store_true",
                   help="Keep fast tangent fixed ON; explicit regional prefilter and census gates")
    p.add_argument("--rc1-prefilter", action="store_true")
    p.add_argument("--rc1-component-census", action="store_true")
    p.add_argument("--xperf-recovery-probe", choices=("control","pbvh","word","journal","topology","combined"))
    p.add_argument("--rc2-coupled", action="store_true")
    p.add_argument("--rc2-certificate-shadow", action="store_true")
    p.add_argument("--rc2-sparse", action="store_true")
    args = p.parse_args()
    if args.subdiv_operational_only and args.normals_operational_only:
        p.error("Select a single focused Subdiv comparison")
    if args.subdiv_operational_only or args.normals_operational_only:
        args.subdiv_compare = True
    if args.rc2_sparse and not (args.rc2_coupled and args.rc2_certificate_shadow):
        p.error("RC2 sparse requires the coupled acceptance shadow lane")
    if (args.rc2_coupled or args.rc2_certificate_shadow) and not (
            args.rc1_shared_fixture and args.rc1_isolated_controls and args.rc1_analytic_first and
            args.retained_assets_perf06):
        p.error("RC2 requires isolated regional analytic-first CHECK")
    if args.xperf_recovery_probe and not (args.rc1_shared_fixture and args.rc1_isolated_controls):
        p.error("XPERF recovery probe requires isolated shared-fixture controls")
    if args.rc1_isolated_controls and not args.rc1_shared_fixture:
        p.error("Isolated controls require RC1 shared fixture")
    if (args.rc1_prefilter or args.rc1_component_census) and not (
            args.rc1_isolated_controls and args.retained_assets_perf06):
        p.error("Explicit regional features require isolated RC1 regional controls")
    if args.rc1_analytic_first and not (args.rc1_shared_fixture and args.retained_assets_perf06):
        p.error("Analytic-first requires RC1 regional controls")
    if args.rc1_shared_fixture and (args.stable_profile or not args.candidate_ab or
            not args.reconstruction or not args.canonical_oracle_perf06):
        p.error("RC1 shared fixture requires canonical reconstruction A/B")
    if args.stable_protected_repair and not (args.protected_fixture_perf06 and args.keep_implicit_zero):
        p.error("S03 repair requires protected canonical C02 A/B")
    if args.stable_fixture_origin and not args.rc1_shared_fixture and args.stable_profile not in ("default", "optimized", "word_default", "pbvh_default", "scratch_default", "compose_default", "assign_default", "tangent_default", "sparse_default", "page_default", "domain_default"):
        p.error("Shared fixture reuse requires DEFAULT, OPTIMIZED, WORD_DEFAULT or PBVH_DEFAULT stable profile")
    if args.stable_profile and (
            args.candidate_ab or args.base_sparse or args.subdiv_compare or
            args.keep_ccg or args.keep_implicit_zero or args.xperf_rebuild_ccg or
            args.xperf_refresh_pair or args.xperf_shadow_normals or args.xperf_producer_census or
            args.canonical_oracle_perf06 or args.canonical_replay or args.layer_grid_audit or
            args.layer_oracle != "off" or args.lifecycle or args.scale_study or args.toggle_probe or
            args.regional_native_derivatives_perf06 or args.regional_tiled_perf06 or
            args.strength_reconstruct or args.strength_direct_control or args.packed_undo or
            args.undo_raw_fallback or args.protected_fixture_perf06 or
            args.smooth_multiscale != "default" or args.isolation != "default" or
            args.brush != "Draw" or not args.verify_timing_effects):
        p.error("Stable profile is a separate verified single-route Draw campaign")
    if (args.regional_native_derivatives_perf06 or args.regional_tiled_perf06) and not (
            args.lifecycle and args.reconstruction and args.candidate_ab and
            not args.strength_direct_control):
        p.error("Regional S04/derivative A/B requires reconstructed Strength lifecycle")
    if args.protected_fixture_perf06 and not (
            args.canonical_oracle_perf06 and args.level == 4 and args.grid == 17 and
            args.brush == "Draw" and args.layers == 3 and not args.base_sparse):
        p.error("Protected fixture requires L4/grid17 three-layer Draw canonical A/B")
    if args.retained_assets_perf06 and not args.canonical_oracle_perf06:
        p.error("Retained assets require PERF06 canonical oracle")
    if args.live_compare_perf06 and not args.canonical_oracle_perf06:
        p.error("Live evaluator comparison requires PERF06 canonical oracle")
    if args.shared_raw_perf06 and not args.canonical_oracle_perf06:
        p.error("Shared raw cache requires PERF06 canonical oracle")
    if args.xperf_rebuild_ccg and (args.keep_ccg or not args.canonical_oracle_perf06):
        p.error("F21 rebuild control requires canonical oracle and no --keep-ccg")
    if args.xperf_refresh_pair and (args.keep_ccg or args.xperf_rebuild_ccg or not args.canonical_oracle_perf06):
        p.error("F22 mixed refresh control requires canonical oracle and exclusive flags")
    if args.timing_path != "fixed" and not args.verify_timing_effects:
        p.error("F22 offset timing path requires verified timing")
    if args.verify_timing_effects and (args.subdiv_compare or args.base_sparse):
        p.error("F21 timing effect lane is for layer commits")
    if args.xperf_producer_census and not args.canonical_oracle_perf06:
        p.error("XPERF producer census requires canonical oracle")
    if args.canonical_oracle_perf06 and not (args.canonical_replay and args.candidate_ab):
        p.error("PERF06 oracle requires canonical replay and staged candidate A/B")
    if args.keep_implicit_zero and not (args.reconstruction and args.candidate_ab and args.layer_grid_audit):
        p.error("C02 requires numeric candidate A/B and per-grid evidence")
    if args.canonical_replay and not (args.reconstruction and args.lifecycle and args.layer_grid_audit):
        p.error("Canonical replay requires reconstruction, lifecycle and layer grid audit")
    if not re.fullmatch(r"[a-f0-9]{40}", args.binary_commit):
        p.error("Full binary commit SHA required")
    if args.subdiv_fixture != "grid" and not (
            args.subdiv_compare and args.layers == 1 and args.level == 4):
        p.error("cube-mask requires a separate L4 one-layer Subdiv comparison")
    if args.subdiv_compare and (args.base_sparse or args.candidate_ab or args.keep_ccg or
                                args.reconstruction or args.lifecycle or args.layer_grid_audit or
                                args.layer_oracle != "off" or args.scale_study or args.toggle_probe or
                                args.isolation != "default" or args.brush != "Draw" or
                                args.smooth_multiscale != "default" or args.level < 4):
        p.error("Subdiv comparison is a separate L4-L7 entry-only campaign")
    if args.base_sparse and (args.layers != 1 or args.brush != "Draw" or
                             args.layer_oracle != "off" or args.layer_grid_audit or args.lifecycle):
        p.error("Base pilot is a separate diagnostic")
    if (args.isolation != "default" or args.toggle_probe) and args.base_sparse:
        p.error("Layer isolation probe requires Sculpt Layers")
    if args.toggle_probe and args.layers < 3:
        p.error("Toggle probe requires populated multilayer fixture")
    if args.brush == "Smooth" and args.layers == 1:
        p.error("Isolated Smooth requires a populated multilayer fixture")
    if args.layer_oracle != "off" and not (args.candidate_ab and args.keep_ccg):
        p.error("Layer oracle requires candidate A/B and retained CCG")
    if args.layer_grid_audit and not (args.reconstruction and args.candidate_ab):
        p.error("Per-grid layer audit requires L4 candidate reconstruction")
    if args.lifecycle and not args.reconstruction:
        p.error("Lifecycle check requires reconstruction")
    if (args.packed_undo or args.undo_raw_fallback) and not args.lifecycle:
        p.error("Packed Undo and raw fallback require lifecycle diagnostics")
    if args.keep_ccg and not args.candidate_ab:
        p.error("--keep-ccg requires --candidate-ab")
    if args.base_sparse and (args.candidate_ab or args.reconstruction or args.level != 4 or args.grid != 17):
        p.error("Base sparse pilot is separate, restricted to L4/grid17")
    smooth_ab = args.smooth_multiscale != "default"
    if (args.strength_reconstruct or args.strength_direct_control) and not args.lifecycle:
        p.error("Explicit Strength policy requires lifecycle diagnostics")
    if smooth_ab and not (args.brush == "Smooth" and args.layers in (3, 5) and
                          args.level == 5 and args.grid == 17 and args.reconstruction and
                          args.candidate_ab and args.keep_ccg and args.isolation == "on" and
                          not args.lifecycle and not args.scale_study):
        p.error("Multiscale A/B requires isolated Smooth L5/grid17, 3/5 layers, numeric candidate A/B")
    if args.reconstruction and (args.level != 4 or args.grid != 17) and not smooth_ab:
        p.error("Numeric reconstruction restricted to L4/grid17 or explicit L5 Smooth A/B")
    if args.reconstruction:
        from audit03_surface_compare import compare
    if args.scale_study and not (args.candidate_ab and args.keep_ccg and
                                 args.level in (5, 6, 7) and args.grid == 17 and
                                 args.layers == 1 and args.brush == "Draw" and
                                 not args.reconstruction and not args.lifecycle and
                                 not args.layer_grid_audit and args.layer_oracle == "off"):
        p.error("Scale study is one-layer Draw L5-L7/grid17 only, no dense diagnostics")
    if args.candidate_ab and (args.level != 4 or args.grid != 17) and not (args.scale_study or smooth_ab):
        p.error("Candidate A/B requires small L4 or explicit scale study")
    source = Path(__file__).resolve().parents[3]
    native = Path(__file__).with_name("perf01_layer_native.py").resolve()
    exe = args.blender.resolve()
    if not exe.is_file():
        p.error("Blender executable missing")
    for enabled, minimum, label in (
        (args.strength_reconstruct, "c077d7ddda8aa2bb524b371bd9762cc54cdccdca", "Strength reconstruction"),
        (smooth_ab, "3ba73abf101679dbe5c9bb0004f17b38d26aa5c1", "Multiscale Smooth A/B"),
    ):
        if enabled and subprocess.run(
            ["git", "-C", str(source), "merge-base", "--is-ancestor", minimum,
             args.binary_commit]).returncode != 0:
            p.error(label + " requires PERF04 native binary or descendant")
    if (args.canonical_oracle_perf06 or args.keep_implicit_zero) and subprocess.run(
        ["git", "-C", str(source), "merge-base", "--is-ancestor",
         "e4dbc132e8f247265036eb30fdf16c89ffa78d81", args.binary_commit]).returncode != 0:
        p.error("PERF06 audit requires the audited native binary or descendant")
    if args.canonical_oracle_perf06 and subprocess.run(
        ["git", "-C", str(source), "merge-base", "--is-ancestor",
         "66d71f97202bf4d48e7187915bf942987e256b3f", args.binary_commit]).returncode != 0:
        p.error("PERF06 coverage requires B01-A native binary or descendant")
    for enabled, minimum, label in (
        (args.live_compare_perf06, "d3460a0cf690baf5163706fa9a9572a1c9191388", "D02 live comparison"),
        (args.retained_assets_perf06, "3b66f45e821bfc5a076cc2bd3d47657940614ff0", "D03 retained assets"),
    ):
        if enabled and subprocess.run(
                ["git", "-C", str(source), "merge-base", "--is-ancestor",
                 minimum, args.binary_commit]).returncode != 0:
            p.error(label + " requires its native binary or descendant")
    if args.shared_raw_perf06 and subprocess.run(
        ["git", "-C", str(source), "merge-base", "--is-ancestor",
         "70da82137e693c18128357c931ed5f06d1682e5e", args.binary_commit]).returncode != 0:
        p.error("Shared raw cache requires PERF06-D01 native binary or descendant")
    if args.subdiv_compare and subprocess.run(
        ["git", "-C", str(source), "merge-base", "--is-ancestor",
         "07fa28ea8adbf2b9009b4da523447a3d0a6b88e2", args.binary_commit]).returncode != 0:
        p.error("Subdiv comparison requires S02/S05 native binary or descendant")
    if args.packed_undo and subprocess.run(
        ["git", "-C", str(source), "merge-base", "--is-ancestor",
         "76f2cbfb3f1ed0989f3a8cc8267f640d2b96f2ed", args.binary_commit]).returncode != 0:
        p.error("Packed Undo requires PERF04 native binary or descendant")
    if args.base_sparse and subprocess.run(
        ["git", "-C", str(source), "merge-base", "--is-ancestor",
         "2d467d1544c80105dd5f42b3cd447ec5da70ef1b", args.binary_commit]).returncode != 0:
        p.error("Base sparse requires PERF02-B2 native binary or descendant")
    if (args.layer_oracle != "off" or args.layer_grid_audit) and subprocess.run(
        ["git", "-C", str(source), "merge-base", "--is-ancestor",
         "338d2074b99fcf4842a0364188abc4728de700e9", args.binary_commit]).returncode != 0:
        p.error("PERF03 oracle/grid diagnostics require new native binary")
    if args.candidate_ab and subprocess.run(
        ["git", "-C", str(source), "merge-base", "--is-ancestor", CANDIDATE_FLOOR,
         args.binary_commit]).returncode != 0:
        p.error("Candidate A/B requires PERF02-A1 native binary or descendant")
    head = subprocess.check_output(["git", "-C", str(source), "rev-parse", "HEAD"],
                                   text=True).strip()
    if (args.regional_native_derivatives_perf06 or args.regional_tiled_perf06 or
            args.subdiv_operational_only or args.normals_operational_only) and args.binary_commit != head:
        p.error("Regional candidate requires exact source HEAD binary")
    out = args.root.resolve() / time.strftime("PERF01_LAYER_%Y%m%d_%H%M%S")
    out.mkdir(parents=True, exist_ok=False)
    fixture = out / ("factory_base.blend" if args.base_sparse else "factory_layer.blend")
    binary_hash = sha(exe)
    identity = dict(source_head=head, source_directory=str(source),
                    binary_commit=args.binary_commit, binary_sha256=binary_hash,
                    executable=str(exe), native_script_sha256=sha(native),
                    runner_sha256=sha(Path(__file__)), level=args.level, grid=args.grid,
                    size=args.size, repeats=args.repeats, candidate_ab=args.candidate_ab,
                    stable_profile=args.stable_profile,
                    stable_fixture_policy=("rc1-neutral-shared-v1" if args.rc1_shared_fixture else
                                            "neutral-shared-v1" if args.stable_profile else None),
                     reconstruction=args.reconstruction,
                    base_sparse=args.base_sparse, keep_ccg_requested=args.keep_ccg,
                    layers=args.layers, brush=args.brush, layer_oracle=args.layer_oracle,
                    layer_grid_audit=args.layer_grid_audit, lifecycle=args.lifecycle,
                    isolation=args.isolation, toggle_probe=args.toggle_probe,
                    packed_undo=args.packed_undo, undo_raw_fallback=args.undo_raw_fallback,
                    strength_reconstruct=args.strength_reconstruct,
                    strength_policy=("RECONSTRUCT" if args.strength_reconstruct else
                                     "DIRECT_CONTROL" if args.strength_direct_control else
                                     "BINARY_DEFAULT"),
                    smooth_multiscale=args.smooth_multiscale,
                    scale_study=args.scale_study, subdiv_compare=args.subdiv_compare,
                    subdiv_fixture=args.subdiv_fixture,
                    subdiv_operational_only=args.subdiv_operational_only,
                    normals_operational_only=args.normals_operational_only,
                    canonical_replay=args.canonical_replay,
                    canonical_oracle_perf06=args.canonical_oracle_perf06,
                    shared_raw_perf06=args.shared_raw_perf06,
                    live_compare_perf06=args.live_compare_perf06,
                    retained_assets_perf06=args.retained_assets_perf06,
                    shared_frame_cache_perf06=args.shared_frame_cache_perf06,
                     rc1_analytic_first=args.rc1_analytic_first,
                    shared_receipt_probe=args.shared_receipt_probe,
                    keep_implicit_zero=args.keep_implicit_zero,
                    xperf_normal_mode=args.xperf_normal_mode,
                    xperf_producer_census=args.xperf_producer_census,
                    xperf_rebuild_ccg=args.xperf_rebuild_ccg,
                    xperf_refresh_pair=args.xperf_refresh_pair,
                    timing_path=args.timing_path,
                    verify_timing_effects=args.verify_timing_effects,
                    protected_fixture_perf06=args.protected_fixture_perf06,
                    stable_protected_repair=args.stable_protected_repair,
                    regional_native_derivatives_perf06=args.regional_native_derivatives_perf06,
                    regional_tiled_perf06=args.regional_tiled_perf06,
                    production_authority=False)
    write(out / "identity.json", identity)
    results = {}

    def invoke(phase, route, count, input_file=None, prepare_retry=0, replay=False, legacy_compact=False):
        name = route + "_" + phase
        if prepare_retry:
            if phase != "PREPARE":
                raise RuntimeError("Only fixture preparation may be retried")
            name += "_RETRY" + str(prepare_retry)
        if replay:
            if phase != "REOPEN" or input_file is None:
                raise RuntimeError("Canonical replay must reopen the published fixture")
            name += "_REPLAY"
        if legacy_compact:
            if phase != "REOPEN" or input_file is None or replay or not args.stable_profile:
                raise RuntimeError("Legacy compaction probe requires a stable published fixture")
            name += "_LEGACY_COMPACT"
        d = out / name
        d.mkdir()
        env = {k: v for k, v in os.environ.items() if not k.upper().startswith(
            ("BLENDER_", "T153", "T13_", "T15_", "T12_", "T09_", "AUDIT17_", "BSE_"))}
        input_file = fixture if input_file is None else input_file
        input_hash = sha(input_file) if phase != "PREPARE" else None
        flags = dict(BSE_PERF01_OUT=str(d), BSE_PERF01_FIXTURE=str(input_file),
                     BSE_PERF01_PHASE=phase, BSE_PERF01_LEVEL=str(args.level),
                     BSE_PERF01_GRID=str(args.grid), BSE_PERF01_REPEATS=str(count),
                     BSE_PERF01_SIZE=str(args.size), BSE_PERF01_BINARY_COMMIT=args.binary_commit,
                     BLENDER_MULTIRES_LAYER_LEGACY_CONTROL_AUDIT04="0" if route == "GLOBAL" else "1",
                     BLENDER_MULTIRES_LAYER_STAGED_PUBLISH_PERF02="0" if route == "GLOBAL" else "1",
                     BLENDER_MULTIRES_LAYER_REJECT_STAGE_PERF02="1" if route == "REJECT" else "0",
                     BLENDER_LAYER_RESP_TRACE="1" if phase == "CHECK" else "0",
                     BSE_PERF01_RECONSTRUCTION="1" if args.reconstruction else "0",
                     BLENDER_MULTIRES_SURFACE_AUDIT03="1" if args.reconstruction else "0")
        flags.update(BSE_PERF03_LAYERS=str(args.layers), BSE_PERF03_BRUSH=args.brush,
                     BSE_PERF03_LIFECYCLE="1" if args.lifecycle and phase == "CHECK" else "0",
                     BLENDER_SCULPT_UNDO_SPARSE_PAYLOAD_PERF04="1" if args.packed_undo else "0",
                     BLENDER_SCULPT_DELTA_MULTISCALE_PERF04="1" if args.smooth_multiscale == "on" else "0",
                     BLENDER_SCULPT_UNDO_FAIL_COMPRESS_NODE="0" if args.undo_raw_fallback else "-1",
                     BSE_PERF04_ISOLATION=args.isolation,
                     BSE_PERF04_TOGGLE_PROBE="1" if args.toggle_probe and phase == "CHECK" else "0")
        # Omit the override for the default-path campaign. An older reviewed
        # binary may still have the old default; preserve that provenance.
        if args.strength_reconstruct or args.strength_direct_control:
            flags["BLENDER_SCULPT_STRENGTH_RECONSTRUCT_PERF04"] = (
                "1" if args.strength_reconstruct else "0")
        if args.regional_native_derivatives_perf06 or args.regional_tiled_perf06:
            flags.update(
                BLENDER_MULTIRES_CCG_REGIONAL_NATIVE_DERIVATIVES_PERF06=(
                    "1" if args.regional_native_derivatives_perf06 else "0"),
                BLENDER_MULTIRES_CCG_REGIONAL_TILED_PERF06=(
                    "1" if args.regional_tiled_perf06 else "0"),
                BLENDER_SHAPEKEY_LOCAL_TRACE="1" if phase == "CHECK" else "0")
        if args.protected_fixture_perf06:
            flags["BSE_PERF06_PROTECTED_FIXTURE"] = "1"
            if phase == "CHECK":
                flags["BLENDER_MULTIRES_LAYER_F22_GLOBAL_PROTECTION"] = "1"
                if args.stable_protected_repair and route in ("GLOBAL", "REJECT"):
                    flags["BLENDER_MULTIRES_LAYER_PROTECTED_REPAIR_STABLE01"] = "1"
        if args.brush == "Smooth":
            flags["BLENDER_SCULPT_LAYER_DELTA_SMOOTH"] = "1"
        if args.shared_receipt_probe and phase == "CHECK":
            flags["BLENDER_MULTIRES_MASTER_GENERATIONS_T1539"] = "1"
        if args.layer_grid_audit and phase in ("CHECK", "REOPEN", "PREPARE"):
            flags["BLENDER_MULTIRES_LAYER_GRID_AUDIT_PERF03"] = "1"
        if args.layer_oracle != "off" and route == "STAGED" and phase == "CHECK":
            flags.update(BLENDER_MULTIRES_LAYER_COVERAGE_PERF03="1",
                         BLENDER_MULTIRES_MASTER_GENERATIONS_T1539="1",
                         BLENDER_MULTIRES_SHARED_AUDIT="1",
                         BLENDER_MULTIRES_SPARSE_PREWRITE_SHADOW_T1539="1",
                         BLENDER_MULTIRES_JOURNAL_BASELINE_T15="1" if args.layer_oracle == "dense" else "0",
                         BLENDER_MULTIRES_SPARSE_COVERAGE_SHADOW_T1539="1" if args.layer_oracle == "dense" else "0",
                         BLENDER_MULTIRES_SPARSE_INDEPENDENT_PERF02="1" if args.layer_oracle == "sparse" else "0")
        if args.keep_ccg:
            flags.update(BLENDER_SCULPT_COMMIT_KEEP_CCG="1",
                         BLENDER_SCULPT_COMMIT_DEFER_SYNC="1")
        if args.xperf_rebuild_ccg:
            flags.update(BLENDER_SCULPT_COMMIT_KEEP_CCG="0",
                         BLENDER_SCULPT_COMMIT_DEFER_SYNC="0")
        if args.xperf_refresh_pair:
            flags.update(BLENDER_SCULPT_COMMIT_KEEP_CCG=args.xperf_refresh_pair[0],
                         BLENDER_SCULPT_COMMIT_DEFER_SYNC=args.xperf_refresh_pair[1])
        flags["BSE_PERF21_VERIFY_TIMING"] = "1" if args.verify_timing_effects and phase == "TIMING" else "0"
        flags["BSE_PERF22_TIMING_PATH"] = args.timing_path if phase == "TIMING" else "fixed"
        if args.base_sparse:
            flags.update(BSE_PERF01_BASE="1",
                         BLENDER_MULTIRES_GEOMETRY_PROBE_T151="1",
                         BLENDER_MULTIRES_SHARED_AUDIT="1",
                         BLENDER_MULTIRES_NATIVE_BASE_KEEP_CCG_T12="1",
                         BLENDER_MULTIRES_JOURNAL_BASELINE_T15="0",
                         BLENDER_MULTIRES_LAYER_LEGACY_CONTROL_AUDIT04="0",
                         BLENDER_MULTIRES_LAYER_STAGED_PUBLISH_PERF02="0",
                         BLENDER_MULTIRES_LAYER_REJECT_STAGE_PERF02="0",
                         BLENDER_MULTIRES_SPARSE_PREWRITE_SHADOW_T1539="1" if route == "BASE_SPARSE" else "0",
                         BLENDER_MULTIRES_SPARSE_INDEPENDENT_PERF02="1" if route == "BASE_SPARSE" else "0")
        if phase == "REOPEN":
            flags.update(BLENDER_MULTIRES_LAYER_LEGACY_CONTROL_AUDIT04="0",
                         BLENDER_MULTIRES_LAYER_STAGED_PUBLISH_PERF02="0",
                         BLENDER_MULTIRES_LAYER_REJECT_STAGE_PERF02="0")
        if args.subdiv_compare:
            flags.update(BSE_SUBDIV_FIXTURE=args.subdiv_fixture,
                         BLENDER_MULTIRES_LAYER_LEGACY_CONTROL_AUDIT04="0",
                         BLENDER_MULTIRES_LAYER_STAGED_PUBLISH_PERF02="0",
                         BLENDER_MULTIRES_LAYER_REJECT_STAGE_PERF02="0",
                         BLENDER_MULTIRES_CCG_SCALAR_GRAIN_T11="1" if route == "SCALAR_ADAPTIVE" else "0",
                         BLENDER_MULTIRES_CCG_AUTO_BATCH_S05="1" if route in ("AUTO", "AUTO_CACHE", "AUTO_NORMALS", "AUTO_COMBINED", "AUTO_ROWS", "AUTO_LIMIT") else "0",
                         BLENDER_SUBDIV_NORMAL_GRAIN_S08="1" if route in ("AUTO_NORMALS", "AUTO_COMBINED", "AUTO_ROWS", "AUTO_LIMIT") else "0",
                         BLENDER_SUBDIV_NORMAL_ROWS_S06="1" if route in ("AUTO_ROWS", "AUTO_LIMIT") else "0",
                         BLENDER_SUBDIV_NORMAL_HASH_S06="1" if phase == "SUBDIV_CHECK" else "0",
                         BLENDER_SUBDIV_LIMIT_CACHE_S08="1" if route == "AUTO_LIMIT" else "0",
                         BLENDER_SUBDIV_LIMIT_VERIFY_S08="1" if route == "AUTO_LIMIT" and phase == "SUBDIV_CHECK" else "0",
                         BLENDER_MULTIRES_CCG_FULL_BATCH="1" if route == "FACE_BATCH" else "0",
                         BLENDER_MULTIRES_CCG_TILED_BATCH_S04="1" if route in ("TILED", "TILED_ROOT") else "0",
                         BLENDER_OPENSUBDIV_PATCH_ROOT_FAST_S05="1" if route == "TILED_ROOT" else "0",
                         BLENDER_OPENSUBDIV_PATCH_ROOT_TRACE_S05="1" if route == "TILED_ROOT" and phase == "SUBDIV_CHECK" else "0",
                         BLENDER_OPENSUBDIV_PREPARED_ASSETS_S02="1" if route in ("ASSETS_PROBE", "AUTO_CACHE", "AUTO_COMBINED", "AUTO_ROWS", "AUTO_LIMIT") else "0",
                         BLENDER_MULTIRES_CCG_TOPOLOGY_CACHE_S02="1" if route in ("AUTO_CACHE", "AUTO_COMBINED", "AUTO_ROWS", "AUTO_LIMIT") else "0",
                         BLENDER_SUBDIV_NESTED_PROBE_S08="1" if route == "AUTO" and phase == "SUBDIV_CHECK" else "0",
                         BLENDER_SUBDIV_PREPARED_ASSETS_PROBE_S02="1" if route == "ASSETS_PROBE" else "0")
            if phase in ("SUBDIV_CHECK", "SUBDIV_TIMING"):
                if route == "SCALAR_ASSETS_DEFAULT":
                    flags.pop("BLENDER_OPENSUBDIV_PREPARED_ASSETS_S02")
                    flags.pop("BLENDER_MULTIRES_CCG_TOPOLOGY_CACHE_S02")
                if route in ("SCALAR_ROWS_DEFAULT", "SCALAR_NORMALS_DEFAULT"):
                    flags.pop("BLENDER_SUBDIV_NORMAL_ROWS_S06")
                if route in ("SCALAR_GRAIN_DEFAULT", "SCALAR_NORMALS_DEFAULT"):
                    flags.pop("BLENDER_MULTIRES_CCG_SCALAR_GRAIN_T11")
                    flags.pop("BLENDER_SUBDIV_NORMAL_GRAIN_S08")
            if phase == "SUBDIV_CHECK":
                flags["BLENDER_SCULPT_COLD_START_LOG"] = str(d / "cold.log")
        if args.live_compare_perf06 and route == "STAGED" and phase in ("PREPARE", "CHECK", "REOPEN"):
            flags.update(BLENDER_MULTIRES_MUTATION_BATCH_PROBE_T1539="1",
                         BLENDER_MULTIRES_LIFETIME_PROBE_T1539="1",
                         BLENDER_MULTIRES_MASTER_GENERATIONS_T1539="1")
        flags["BLENDER_MULTIRES_LAYER_F18_COMPARE"] = "0"
        flags["BLENDER_MULTIRES_XPERF_ADAPTIVE_NORMALS"] = "0"
        flags["BLENDER_MULTIRES_XPERF_NORMAL_PRODUCERS"] = "0"
        flags["BLENDER_MULTIRES_LAYER_F22_SHADOW_NORMALS"] = "0"
        if args.canonical_oracle_perf06 and phase == "CHECK" and route == "STAGED":
            flags["BLENDER_MULTIRES_LAYER_F18_COMPARE"] = "1"
            flags["BLENDER_MULTIRES_LAYER_PREPUBLICATION_STABLE01"] = "1"
            if args.xperf_shadow_normals:
                flags.update(BLENDER_MULTIRES_LAYER_F22_SHADOW_NORMALS="1",
                             BLENDER_MULTIRES_MUTATION_BATCH_PROBE_T1539="1",
                             BLENDER_MULTIRES_LIFETIME_PROBE_T1539="1")
            if args.xperf_normal_mode == "adaptive":
                flags["BLENDER_MULTIRES_XPERF_ADAPTIVE_NORMALS"] = "1"
            if args.xperf_producer_census:
                flags.update(BLENDER_MULTIRES_XPERF_NORMAL_PRODUCERS="1",
                             BLENDER_MULTIRES_MUTATION_BATCH_PROBE_T1539="1",
                             BLENDER_MULTIRES_LIFETIME_PROBE_T1539="1")
            flags["BLENDER_MULTIRES_LAYER_CANONICAL_INTERIOR_PERF06"] = "1"
            flags["BLENDER_MULTIRES_LAYER_CANONICAL_FULL_ORACLE_PERF06"] = "1"
            flags["BLENDER_MULTIRES_LAYER_LOCAL_SEAM_PERF06"] = "1"
            flags["BLENDER_MULTIRES_LAYER_SHARED_RAW_PERF06"] = "1" if args.shared_raw_perf06 else "0"
            if args.shared_frame_cache_perf06:
                flags.update(BLENDER_SCULPT_FAST_TANGENT_SOLVE="1",
                             BLENDER_SCULPT_COMMIT_FRAME_CACHE="1")
            if args.retained_assets_perf06:
                flags.update(BLENDER_MULTIRES_LAYER_RETAINED_ASSETS_PERF06="1",
                             BLENDER_OPENSUBDIV_PREPARED_ASSETS_S02="1")
            if args.live_compare_perf06:
                flags.update(BLENDER_MULTIRES_LAYER_LIVE_COMPARE_PERF06="1",
                             BLENDER_MULTIRES_MUTATION_BATCH_PROBE_T1539="1",
                             BLENDER_MULTIRES_LIFETIME_PROBE_T1539="1",
                             BLENDER_MULTIRES_MASTER_GENERATIONS_T1539="1")
        if args.keep_implicit_zero and phase in ("CHECK", "TIMING") and route in ("GLOBAL", "REJECT"):
            flags["BLENDER_MULTIRES_LAYER_KEEP_IMPLICIT_ZERO_PERF06"] = "1"
        if args.canonical_replay and phase in ("CHECK", "REOPEN"):
            flags["BLENDER_SCULPT_COLD_START_LOG"] = str(d / "cold.log")
            flags["BLENDER_PP09_MEMORY_AUDIT"] = "1"
        if prepare_retry:
            flags["BSE_PERF01_PREPARE_RETRY"] = str(prepare_retry)
        if args.stable_profile:
            flags = stable_profile_flags(flags, args.stable_profile, phase, args.reconstruction)
            if legacy_compact:
                flags["BLENDER_SCULPT_LAYER_LEGACY_COMPACT_FILE_LOAD"] = "1"
        if args.rc1_shared_fixture:
            flags = rc1_control_flags(flags, phase, route, args.shared_frame_cache_perf06,
                                      args.retained_assets_perf06, args.rc1_analytic_first,
                                      prefilter=args.rc1_prefilter if args.rc1_isolated_controls else None,
                                      component_census=args.rc1_component_census if args.rc1_isolated_controls else None,
                                      isolated_frame=args.rc1_isolated_controls)
        if args.rc1_shared_fixture and phase == "CHECK" and route == "STAGED":
            flags.update(BLENDER_MULTIRES_LAYER_COUPLED_RC2A=str(int(args.rc2_coupled)),
                         BLENDER_MULTIRES_LAYER_RC2_CERTIFICATE_SHADOW=str(int(args.rc2_certificate_shadow)),
                         BLENDER_MULTIRES_LAYER_SPARSE_RC2C=str(int(args.rc2_sparse)))
        if args.xperf_recovery_probe and phase == "CHECK" and route == "STAGED":
            flags.update(xperf_probe_flags(args.xperf_recovery_probe))
        if flags.get("BLENDER_MULTIRES_MUTATION_BATCH_PROBE_T1539") == "1":
            flags["BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539"] = str(d / "mutation_batch_d4.csv")
        env.update(flags)
        write(d / "flags.json", flags)
        command = [str(exe), "--factory-startup", "--disable-autoexec"]
        if phase != "PREPARE":
            if sha(fixture) != identity["fixture_sha256"]:
                raise RuntimeError("Input fixture modified")
            command.append(str(input_file))
        command += ["--python-exit-code", "1", "--python", str(native)]
        row = dict(result="INCOMPLETE")
        try:
            if sha(exe) != binary_hash:
                raise RuntimeError("Executable changed")
            with (d / "stdout.log").open("wb") as stdout, (d / "stderr.log").open("wb") as stderr:
                row["exit"] = subprocess.run(command, env=env, stdout=stdout, stderr=stderr,
                                               timeout=args.timeout).returncode
            native_report = json.loads((d / "native.json").read_text(encoding="utf-8"))
            row["native_result"] = native_report["result"]
            if native_report["result"] == "FAIL":
                row["native_error"] = native_report.get("error", "")
            if phase == "PREPARE" and native_report["result"] == "FAIL":
                prepare_log = (d / "stdout.log").read_text(encoding="utf-8", errors="replace")
                row["transient_asset_prepare_failure"] = (
                    row["exit"] == 1 and not fixture.exists() and
                    "Warning: Asset loading is unfinished" in prepare_log and
                    "RuntimeError: Draw: {'CANCELLED'}" in row["native_error"])
            row["peak_working_set_bytes"] = native_report.get("peak_working_set_bytes")
            row["result"] = ("COMPLETE_REVIEW_REQUIRED" if row["exit"] == 0 and
                             native_report["result"] == "COMPLETE_REVIEW_REQUIRED" else "FAIL")
            if phase in ("SUBDIV_CHECK", "SUBDIV_TIMING"):
                cycles = native_report["subdiv_cycles"]
                level_cycles = native_report["subdiv_level_cycles"]
                if len(cycles) != count or len(level_cycles) != count:
                    raise RuntimeError("Incomplete Subdiv entry/level cycles")
                row["subdiv_cycles"] = cycles
                row["subdiv_level_cycles"] = level_cycles
                if native_report.get("subdiv_fixture") != args.subdiv_fixture:
                    raise RuntimeError("Subdiv fixture identity mismatch")
                if args.subdiv_fixture == "cube-mask":
                    row["base_mask_range"] = native_report["base_mask_range"]
                    if not row["base_mask_range"][0] < row["base_mask_range"][1]:
                        raise RuntimeError("Nonuniform base Mask not exercised")
                if phase == "SUBDIV_CHECK":
                    cold = (d / "cold.log").read_text(encoding="utf-8", errors="replace")
                    log = (d / "stdout.log").read_text(encoding="utf-8", errors="replace")
                    routes_seen = re.findall(r"event=CCG_EVAL_ROUTE_T11 route=(\S+)", cold)
                    tiled = re.findall(r"\[SUBDIV_S04_TILED_BATCH\] mode=TILED points=(\d+) chunks=(\d+) lanes=(\d+) tile_points=(\d+) scratch_bytes=(\d+)", log)
                    nested = re.findall(
                        r"\[SUBDIV_S08_NESTED\] phase=(RAW|POST) level=(\d+) interior=(\d+) border=(\d+) "
                        r"interior_pos_diff=(\d+) border_pos_diff=(\d+) interior_mask_diff=(\d+) "
                        r"border_mask_diff=(\d+) mask_samples=(\d+) nonfinite=(\d+) max_position_delta=(\S+)", log)
                    nested_rows = []
                    for phase_name, level, interior, border, ip, bp, im, bm, masks, nf, delta in nested:
                        nested_rows.append(dict(phase=phase_name, level=int(level),
                            interior=int(interior), border=int(border), interior_pos_diff=int(ip),
                            border_pos_diff=int(bp), interior_mask_diff=int(im), border_mask_diff=int(bm),
                            mask_samples=int(masks), nonfinite=int(nf), max_position_delta=float(delta)))
                    incremental = re.findall(
                        r"\[SUBDIV_S08_INCREMENTAL\] level=(\d+) grids=(\d+) up_reused=(\d+) "
                        r"up_evaluated=(\d+) down_reused=(\d+) down_evaluated=(\d+) "
                        r"up_diff=(\d+) down_diff=(\d+) repeated_diff=(\d+)", log)
                    incremental_rows = [dict(zip(("level", "grids", "up_reused", "up_evaluated",
                        "down_reused", "down_evaluated", "up_diff", "down_diff", "repeated_diff"),
                        map(int, values))) for values in incremental]
                    row["ccg_evidence"] = dict(routes=routes_seen, nested_samples=nested_rows,
                        incremental_samples=incremental_rows,
                        normal_grains=re.findall(r"event=CCG_NORMAL_GRAIN_S08 faces=(\d+) estimated_grids=(\d+) grain=(\d+) threads=(\d+)", cold),
                        normal_rows=re.findall(r"event=CCG_NORMAL_ROWS_S06 side=(\d+) scratch_elements=(\d+) legacy_elements=(\d+)", cold),
                        normal_hashes=re.findall(r"event=CCG_NORMAL_HASH_S06 level=(\d+) count=(\d+) hash=([0-9a-f]+) nonfinite=(\d+)", cold),
                        limit_cache=re.findall(r"event=CCG_LIMIT_CACHE_S08 level=(\d+) source_level=(-?\d+) source_side=(\d+) reused=(\d+) captured=(\d+) stored=(\d+)", cold),
                        limit_verify=re.findall(r"event=CCG_LIMIT_VERIFY_S08 level=(\d+) checked=(\d+) mismatched=(\d+)", cold),
                        builds=cold.count("event=CCG_BUILD "), tiled=tiled,
                        auto_choices=re.findall(r"event=CCG_AUTO_BATCH_S05 choice=(FACE|TILED) face_points=(\d+) budget=(\d+) threads=(\d+)", cold),
                        face_batches=log.count("[MULTIRES_CCG_FULL_BATCH_V01] mode=BATCH"),
                        asset_probes=re.findall(r"\[SUBDIV_S02_PROBE\] result=(\S+)", log),
                        retained_lifetime_passes=log.count("[SUBDIV_S02B_LIFETIME] result=PASS"),
                        retained_invalidation=re.findall(
                            r"\[SUBDIV_S02B_INVALIDATION\] result=PASS crease_payload=(\d+)", log),
                        asset_reuse=log.count("[OPENSUBDIV_S02_ASSETS] result=REUSE"),
                        topology_cache=re.findall(r"event=CCG_TOPOLOGY_CACHE_S02 result=(\S+)", cold),
                        topology_assets=re.findall(r"event=CCG_TOPOLOGY_ASSETS_S02 result=(\S+)", cold),
                        root_batches=re.findall(r"\[OPENSUBDIV_S05_ROOT\] points=(\d+) root_hits=(\d+) conversion_ms=([\d.]+)", log),
                        grains=re.findall(r"event=CCG_SCALAR_GRAIN_T11 adaptive=(\d+) faces=\d+ grids=\d+ area=\d+ threads=\d+ grain=(\d+)", cold),
                        face_fallback_reasons=re.findall(r"\[MULTIRES_CCG_FULL_BATCH_V01\] mode=LEGACY reason=(\S+)", log))
                else:
                    row["warm_median_ms"] = {
                        k: statistics.median(c[k] for c in cycles[1:])
                        for k in ("enter_ms", "enter_update_ms", "exit_ms", "exit_update_ms")}
                    row["warm_level_median_ms"] = {
                        k: statistics.median(c[k] for c in level_cycles[1:])
                        for k in ("coarse_setter_ms", "coarse_update_ms",
                                  "fine_setter_ms", "fine_update_ms")}
            if phase == "CHECK":
                log = (d / "stdout.log").read_text(encoding="utf-8", errors="replace")
                row["route_evidence"] = (base_sparse_evidence(log, route, count)
                                         if args.base_sparse else layer_commit_evidence(log, route, count))
                if args.regional_native_derivatives_perf06 or args.regional_tiled_perf06:
                    row["regional_eval"] = regional_eval_evidence(
                        log, args.regional_tiled_perf06, args.regional_native_derivatives_perf06)
            if phase == "CHECK" and smooth_ab:
                markers = re.findall(r"(?m)^\[PERF04_DELTA_MULTISCALE\] level=(\d+) step=(\d+) nodes=(\d+)", log)
                positive = sum(int(level) == args.level and int(step) == 2 and int(nodes) > 0
                               for level, step, nodes in markers)
                effects = re.findall(r"(?m)^\[PERF04_DELTA_MULTISCALE_EFFECT\] level=(\d+) wide_samples=(\d+)", log)
                applied = sum(int(count) for level, count in effects if int(level) == args.level)
                row["multiscale_dispatch"] = dict(markers=len(markers), positive=positive,
                    effect_markers=len(effects), wide_samples=applied,
                    observed=(positive > 0 and applied > 0 if args.smooth_multiscale == "on"
                              else not markers and not effects))
                if not row["multiscale_dispatch"]["observed"]:
                    row["result"] = "FAIL"
            if phase == "CHECK" and args.toggle_probe:
                row["isolation"] = native_report.get("isolation", dict(result="NOT_AVAILABLE"))
            if phase == "CHECK" and args.lifecycle:
                row["lifecycle"] = native_report.get("lifecycle", dict(result="NOT_AVAILABLE"))
            if phase == "CHECK" and route == "STAGED" and args.layer_oracle != "off":
                row["layer_observation"] = layer_observation_evidence(log, args.layer_oracle)
            if phase == "TIMING":
                steps = native_report.get("steps", [])
                row["timing"] = timing_summary(steps)
                row["completed_steps"] = len(steps)
                row["requested_steps"] = count
                row["timing_complete"] = len(steps) == count and row["result"] == "COMPLETE_REVIEW_REQUIRED"
                row["per_stroke_effect_verified"] = (native_report.get("per_stroke_effect_verified") is True
                                                      and row["timing_complete"])
                row["timing_effect_probe"] = native_report.get("timing_effect_probe", "OFF")
                row["timing_path"] = native_report.get("timing_path", "fixed")
                row["failed_stroke"] = native_report.get("active_stroke")
                if args.verify_timing_effects and row["per_stroke_effect_verified"] is not True:
                    row["result"] = "FAIL"
            if phase != "PREPARE" and (sha(fixture) != identity["fixture_sha256"] or
                                       sha(input_file) != input_hash):
                raise RuntimeError("Input fixture modified")
        except Exception as exc:
            row.update(result="FAIL", error=str(exc))
        results[name] = row
        write(out / "results.json", results)
        print(name, row["result"], flush=True)
        return row

    if args.stable_fixture_origin:
        origin = args.stable_fixture_origin.resolve()
        identity["fixture_sha256"] = stable_fixture_origin(origin, identity, fixture)
        identity["fixture_origin"] = "VERIFIED_COPY"
        identity["fixture_source_run"] = str(origin)
    else:
        prep = invoke("PREPARE", "GLOBAL", 1)
        # Retry only the identified asynchronous asset-startup failure, with a
        # fresh process, distinct logs, no existing fixture and bounded attempts.
        for attempt in (1, 2):
            if not (prep.get("transient_asset_prepare_failure") and not fixture.exists()):
                break
            prep = invoke("PREPARE", "GLOBAL", 1, prepare_retry=attempt)
        if prep["result"] != "COMPLETE_REVIEW_REQUIRED" or not fixture.is_file():
            raise SystemExit("Fixture preparation failed: " + str(out))
        if args.stable_profile or args.rc1_shared_fixture:
            identity["fixture_origin"] = "PREPARED_NEUTRAL"
            identity["fixture_prepare_phase"] = next(
                k for k, v in results.items() if v is prep)
        identity["fixture_sha256"] = sha(fixture)
    write(out / "identity.json", identity)
    if args.subdiv_compare:
        routes = ("SCALAR", "SCALAR_ADAPTIVE", "FACE_BATCH", "TILED", "TILED_ROOT", "AUTO", "AUTO_CACHE", "AUTO_NORMALS", "AUTO_COMBINED", "AUTO_ROWS", "AUTO_LIMIT")
        if args.subdiv_operational_only:
            routes = ("SCALAR", "SCALAR_ASSETS_DEFAULT")
        elif args.normals_operational_only:
            routes = ("SCALAR", "SCALAR_ROWS_DEFAULT", "SCALAR_GRAIN_DEFAULT", "SCALAR_NORMALS_DEFAULT")
        if args.subdiv_fixture == "cube-mask":
            # Extraordinary-heavy closed cage may contain no uniform root.
            # Root lookup has its own positive-evidence grid test.
            routes = tuple(r for r in routes if r != "TILED_ROOT")
        for route in routes:
            invoke("SUBDIV_CHECK", route, 3)
            invoke("SUBDIV_TIMING", route, args.repeats)
        # The probe intentionally constructs a second evaluator and is not
        # part of the performance comparison. Restrict its first native
        # exercise to the small L4 fixture.
        if args.level == 4 and not (args.subdiv_operational_only or args.normals_operational_only):
            invoke("SUBDIV_CHECK", "ASSETS_PROBE", 3)
        checks = [results[r + "_SUBDIV_CHECK"] for r in routes]
        timing = [results[r + "_SUBDIV_TIMING"] for r in routes]
        complete = all(r["result"] == "COMPLETE_REVIEW_REQUIRED" for r in checks + timing)
        parity = {}
        level_parity = {}
        subdiv_route_evidence = {}
        if complete:
            reference = checks[0]["subdiv_cycles"][0]["channels"]
            for route, row in zip(routes, checks):
                parity[route] = [sorted(k for k in reference if cycle["channels"][k] != reference[k])
                                 for cycle in row["subdiv_cycles"]]
                coarse_reference = checks[0]["subdiv_level_cycles"][0]["coarse"]
                level_parity[route] = [
                    dict(before_vs_initial=sorted(k for k in reference
                                                 if cycle["before"][k] != reference[k]),
                         coarse_vs_scalar=sorted(k for k in coarse_reference
                                                if cycle["coarse"][k] != coarse_reference[k]),
                         fine_vs_before=sorted(k for k in reference
                                              if cycle["fine"][k] != cycle["before"][k]))
                    for cycle in row["subdiv_level_cycles"]]
                e = row["ccg_evidence"]
                seen = e["routes"]
                if route in ("SCALAR", "SCALAR_ADAPTIVE", "SCALAR_ASSETS_DEFAULT",
                             "SCALAR_ROWS_DEFAULT", "SCALAR_GRAIN_DEFAULT", "SCALAR_NORMALS_DEFAULT"):
                    expected_adaptive = "1" if route in ("SCALAR_ADAPTIVE", "SCALAR_GRAIN_DEFAULT", "SCALAR_NORMALS_DEFAULT") else "0"
                    subdiv_route_evidence[route] = (bool(seen) and all(v == "SCALAR" for v in seen) and
                        len(e["grains"]) == len(seen) and all(
                            adaptive == expected_adaptive and int(grain) > 0
                            for adaptive, grain in e["grains"]))
                    if args.normals_operational_only:
                        rows = e["normal_rows"]
                        grains = e["normal_grains"]
                        rows_on = route in ("SCALAR_ROWS_DEFAULT", "SCALAR_NORMALS_DEFAULT")
                        grain_on = route in ("SCALAR_GRAIN_DEFAULT", "SCALAR_NORMALS_DEFAULT")
                        rows_ok = (bool(rows) and all(int(side) >= 3 and
                            int(scratch) == 2 * (int(side) - 1) and
                            int(legacy) == (int(side) - 1) ** 2 for side, scratch, legacy in rows)) if rows_on else not rows
                        grain_ok = (bool(grains) and all(0 < int(grain) <= 512 and
                            int(threads) > 0 for faces, grids, grain, threads in grains)) if grain_on else not grains
                        subdiv_route_evidence[route] &= rows_ok and grain_ok and not e["topology_cache"]
                    if args.subdiv_operational_only:
                        if route == "SCALAR_ASSETS_DEFAULT":
                            hits = e["topology_cache"].count("HIT")
                            reused = e["topology_assets"].count("REUSE")
                            subdiv_route_evidence[route] &= (hits > 0 and reused == hits and
                                "STORE" in e["topology_cache"] and
                                "NOT_REUSED" not in e["topology_assets"])
                        else:
                            subdiv_route_evidence[route] &= not e["topology_cache"] and not e["topology_assets"]
                elif route in ("AUTO", "AUTO_CACHE", "AUTO_NORMALS", "AUTO_COMBINED", "AUTO_ROWS", "AUTO_LIMIT"):
                    choices = e["auto_choices"]
                    face_count = sum(choice == "FACE" for choice, points, budget, threads in choices)
                    tile_count = len(choices) - face_count
                    # The automatic decision must actually dispatch each
                    # accepted batch; a scalar fallback is reported separately.
                    subdiv_route_evidence[route] = (bool(choices) and len(choices) == len(seen) and
                        all(v == "FULL_BATCH" for v in seen) and
                        face_count == e["face_batches"] and tile_count == len(e["tiled"]) and
                        all(int(points) > 0 and int(budget) > 0 and int(threads) > 0
                            for choice, points, budget, threads in choices) and
                        all(0 < int(scratch_bytes) <= 16 * 1024 * 1024
                            for points, chunks, lanes, tile_points, scratch_bytes in e["tiled"]))
                    if route in ("AUTO_NORMALS", "AUTO_COMBINED", "AUTO_ROWS", "AUTO_LIMIT"):
                        normal_grains = e["normal_grains"]
                        subdiv_route_evidence[route] = subdiv_route_evidence[route] and bool(normal_grains) and all(
                            0 < int(grain) <= 512 and int(threads) > 0
                            for faces, grids, grain, threads in normal_grains)
                    if route in ("AUTO_ROWS", "AUTO_LIMIT"):
                        rows = e["normal_rows"]
                        subdiv_route_evidence[route] = subdiv_route_evidence[route] and bool(rows) and all(
                            int(side) >= 3 and int(scratch) == 2 * (int(side) - 1) and
                            int(legacy) == (int(side) - 1) ** 2 and int(scratch) <= int(legacy)
                            for side, scratch, legacy in rows)
                    if route in ("AUTO_CACHE", "AUTO_COMBINED", "AUTO_ROWS", "AUTO_LIMIT"):
                        cache_events = e["topology_cache"]
                        e["topology_cache_hits"] = cache_events.count("HIT")
                        e["topology_cache_stores"] = cache_events.count("STORE")
                        # A runtime that does not survive rebuilds is not proof
                        # of successful reuse; preserve this as a separate gate.
                        e["topology_cache_exercised"] = (
                            e["topology_cache_hits"] > 0 and
                            e["asset_reuse"] >= e["topology_cache_hits"])
                        subdiv_route_evidence[route] = (subdiv_route_evidence[route] and
                            e["topology_cache_stores"] > 0 and e["topology_cache_exercised"])
                    if route == "AUTO_LIMIT":
                        limits = [tuple(map(int, v)) for v in e["limit_cache"]]
                        e["limit_up_reuse"] = sum(hits for level, previous, side, hits, captured, stored
                                                  in limits if previous >= 0 and previous < level)
                        e["limit_down_reuse"] = sum(hits for level, previous, side, hits, captured, stored
                                                    in limits if previous > level)
                        subdiv_route_evidence[route] = (subdiv_route_evidence[route] and len(limits) == len(seen) and
                            all(captured > 0 and stored == 1 for level, previous, side, hits, captured, stored in limits) and
                            e["limit_up_reuse"] > 0 and e["limit_down_reuse"] > 0)
                        verify = [tuple(map(int, v)) for v in e["limit_verify"]]
                        e["limit_verified_hits"] = sum(checked for level, checked, mismatched in verify)
                        subdiv_route_evidence[route] = (subdiv_route_evidence[route] and len(verify) == len(limits) and
                            all(level == vlevel and mismatched == 0 and
                                (0 < checked <= hits if hits else checked == 0)
                                for (level, previous, side, hits, captured, stored),
                                    (vlevel, checked, mismatched) in zip(limits, verify)) and
                            e["limit_verified_hits"] > 0)
                elif route in ("TILED", "TILED_ROOT"):
                    subdiv_route_evidence[route] = bool(e["tiled"]) and len(e["tiled"]) == len(seen) and all(
                        v == "FULL_BATCH" for v in seen) and all(
                        int(points) > 0 and int(chunks) > 0 and int(lanes) > 0 and
                        0 < int(scratch_bytes) <= 16 * 1024 * 1024
                        for points, chunks, lanes, tile_points, scratch_bytes in e["tiled"])
                    if route == "TILED_ROOT":
                        batches = e["root_batches"]
                        subdiv_route_evidence[route] = subdiv_route_evidence[route] and bool(batches) and all(
                            0 <= int(hits) <= int(points) and int(points) > 0
                            for points, hits, ms in batches)
                        e["root_hits_total"] = sum(int(hits) for points, hits, ms in batches)
                        e["root_points_total"] = sum(int(points) for points, hits, ms in batches)
                        # No hit is NOT_EXERCISED, not a successful fast-path test.
                        subdiv_route_evidence[route] = subdiv_route_evidence[route] and e["root_hits_total"] > 0
                else:
                    subdiv_route_evidence[route] = ("FULL_BATCH" in seen or
                                       bool(seen and e["face_fallback_reasons"]))
            # Compare the complete post-stitch normal fingerprint sequence.
            # Hashes are diagnostic evidence, not a proof of cross-build identity.
            normal_reference = checks[0]["ccg_evidence"]["normal_hashes"]
            for route, row in zip(routes, checks):
                e = row["ccg_evidence"]
                hashes = e["normal_hashes"]
                e["normal_hash_parity"] = (bool(normal_reference) and
                    len(hashes) == len(e["routes"]) and hashes == normal_reference and
                    all(int(count) > 0 and int(nonfinite) == 0
                        for level, count, digest, nonfinite in hashes))
                subdiv_route_evidence[route] = subdiv_route_evidence[route] and e["normal_hash_parity"]
            complete = (all(subdiv_route_evidence.values()) and not any(
                diffs for rows in parity.values() for diffs in rows) and not any(
                diffs for rows in level_parity.values() for cycle in rows for diffs in cycle.values()))
        asset_probe = dict(result="NOT_REQUESTED")
        if args.level == 4 and not (args.subdiv_operational_only or args.normals_operational_only):
            row = results["ASSETS_PROBE_SUBDIV_CHECK"]
            ev = row.get("ccg_evidence", {})
            markers = ev.get("asset_probes", [])
            probe_pass = (row["result"] == "COMPLETE_REVIEW_REQUIRED" and bool(markers) and
                          all(v == "PASS" for v in markers) and
                          ev.get("asset_reuse", 0) >= 3 * len(markers) and
                          ev.get("retained_lifetime_passes", 0) == len(markers) and
                          len(ev.get("retained_invalidation", [])) == len(markers) and
                          (args.subdiv_fixture != "cube-mask" or
                           all(v == "1" for v in ev.get("retained_invalidation", []))))
            if probe_pass and checks[0]["result"] == "COMPLETE_REVIEW_REQUIRED":
                reference = checks[0]["subdiv_cycles"][0]["channels"]
                coarse_reference = checks[0]["subdiv_level_cycles"][0]["coarse"]
                probe_pass = (all(c["channels"] == reference for c in row["subdiv_cycles"]) and
                              all(c["before"] == reference and c["fine"] == reference and
                                  c["coarse"] == coarse_reference for c in row["subdiv_level_cycles"]))
            asset_probe = dict(result="PASS" if probe_pass else "FAIL_OR_INCOMPLETE",
                               markers=markers, reuse=ev.get("asset_reuse", 0),
                               retained_lifetime_passes=ev.get("retained_lifetime_passes", 0),
                               invalidation=ev.get("retained_invalidation", []))
            complete = complete and probe_pass
        # S08 is an independent research gate, not evidence that inputs
        # are unchanged across builds. Preserve raw and stitched differences.
        nested = results.get("AUTO_SUBDIV_CHECK", {}).get("ccg_evidence", {}).get("nested_samples", [])
        raw = [v for v in nested if v["phase"] == "RAW"]
        post = [v for v in nested if v["phase"] == "POST"]
        nested_report = dict(
            result="REVIEW_REQUIRED" if raw and len(raw) == len(post) else "NOT_EXERCISED",
            raw_exact=bool(raw) and all(not (v["nonfinite"] or v["interior_pos_diff"] or
                v["border_pos_diff"] or v["interior_mask_diff"] or v["border_mask_diff"]) for v in raw),
            post_interior_exact=bool(post) and all(not (v["nonfinite"] or v["interior_pos_diff"] or
                v["interior_mask_diff"]) for v in post),
            raw=raw, post=post, cross_build_authority=False)
        incremental = results.get("AUTO_SUBDIV_CHECK", {}).get("ccg_evidence", {}).get(
            "incremental_samples", [])
        def complete_incremental(v):
            side = (1 << (v["level"] - 1)) + 1
            coarse = (side + 1) // 2
            grids = v["grids"]
            return (v["up_reused"] == v["down_reused"] == grids * (coarse - 2) ** 2 and
                    v["up_reused"] + v["up_evaluated"] == grids * side ** 2 and
                    v["down_reused"] + v["down_evaluated"] == grids * coarse ** 2 and
                    not (v["up_diff"] or v["down_diff"] or v["repeated_diff"]))
        nested_report["incremental"] = dict(
            result=("PASS" if len(incremental) == len(raw) and all(
                complete_incremental(v) for v in incremental) else "FAIL_OR_INCOMPLETE")
                if incremental else "NOT_EXERCISED",
            rows=incremental, cross_build_authority=False)
        operational_flags_match = None
        if args.subdiv_operational_only or args.normals_operational_only:
            operational_flags_match = True
            keys = ("BLENDER_OPENSUBDIV_PREPARED_ASSETS_S02",
                    "BLENDER_MULTIRES_CCG_TOPOLOGY_CACHE_S02")
            for route in routes:
                for phase in ("SUBDIV_CHECK", "SUBDIV_TIMING"):
                    flags = json.loads((out / (route + "_" + phase) / "flags.json").read_text(encoding="utf-8"))
                    operational_flags_match &= all(k not in flags if route == "SCALAR_ASSETS_DEFAULT"
                                                   else flags.get(k) == "0" for k in keys)
                    if args.normals_operational_only:
                        row_key = "BLENDER_SUBDIV_NORMAL_ROWS_S06"
                        grain_keys = ("BLENDER_MULTIRES_CCG_SCALAR_GRAIN_T11", "BLENDER_SUBDIV_NORMAL_GRAIN_S08")
                        operational_flags_match &= (row_key not in flags if route in ("SCALAR_ROWS_DEFAULT", "SCALAR_NORMALS_DEFAULT") else flags.get(row_key) == "0")
                        operational_flags_match &= all(k not in flags if route in ("SCALAR_GRAIN_DEFAULT", "SCALAR_NORMALS_DEFAULT") else flags.get(k) == "0" for k in grain_keys)
                    operational_flags_match &= flags.get("BLENDER_SUBDIV_LIMIT_CACHE_S08") == "0"
                    if phase == "SUBDIV_TIMING":
                        operational_flags_match &= "BLENDER_SCULPT_COLD_START_LOG" not in flags
            complete &= operational_flags_match
        write(out / "subdiv_comparison.json", dict(
            result="REVIEW_REQUIRED" if complete else "FAIL_OR_INCOMPLETE",
            operational_flags_match=operational_flags_match,
            parity=parity, level_parity=level_parity, route_evidence=subdiv_route_evidence,
            prepared_assets_probe=asset_probe, nested_probe=nested_report,
            production_authority=False))
        print("SUBDIV S04 REPORT:", out, flush=True)
        if not complete:
            raise SystemExit(2)
        return
    routes = (("BASE_OFF", "BASE_SPARSE") if args.base_sparse else
              ("GLOBAL", "STAGED", "REJECT") if args.candidate_ab else ("GLOBAL",))
    for route in routes:
        checked = invoke("CHECK", route, 3)
        if args.reconstruction and checked["result"] == "COMPLETE_REVIEW_REQUIRED":
            published = out / (route + "_CHECK") / "published.blend"
            reopened = invoke("REOPEN", route, 1, published)
            if args.stable_profile in ("scratch_default", "compose_default") and reopened["result"] == "COMPLETE_REVIEW_REQUIRED":
                invoke("REOPEN", route, 1, published, legacy_compact=True)
            if args.canonical_replay and reopened["result"] == "COMPLETE_REVIEW_REQUIRED":
                invoke("REOPEN", route, 1, published, replay=True)
        if (checked["result"] == "COMPLETE_REVIEW_REQUIRED" and
            checked.get("route_evidence", {}).get("result") == "OBSERVED_REVIEW_REQUIRED"
            and route != "REJECT" and not args.base_sparse):
            invoke("TIMING", route, args.repeats)
    grid_audit = args.layer_grid_audit or bool(args.stable_profile and args.reconstruction)
    if grid_audit:
        reports = {}
        snapshots = {}
        for route in routes:
            d = out / (route + "_CHECK") / "stdout.log"
            rr = out / (route + "_REOPEN") / "stdout.log"
            snap = layer_grid_snapshots(d.read_text(encoding="utf-8", errors="replace")) if d.is_file() else {}
            reopened = layer_grid_snapshots(rr.read_text(encoding="utf-8", errors="replace")) if rr.is_file() else {}
            snapshots[route] = reopened.get("REOPEN")
            reports[route] = dict(
                initial_to_final=layer_grid_compare(snap.get("INITIAL"), snap.get("AFTER_2")),
                save=layer_grid_compare(snap.get("BEFORE_SAVE"), snap.get("AFTER_SAVE")),
                reopen=layer_grid_compare(snap.get("AFTER_SAVE"), reopened.get("REOPEN")))
            if args.lifecycle:
                # Evidence only: compare canonical and exact expanded hashes
                # independently of allocation. Never waive the raw hash gate.
                pairs = {
                    "undo_vs_previous_commit": ("AFTER_1", "LIFECYCLE_UNDO"),
                    "redo_vs_initial": ("LIFECYCLE_INITIAL", "LIFECYCLE_REDO"),
                    "fine_vs_initial": ("LIFECYCLE_INITIAL", "LIFECYCLE_FINE"),
                    "fine_vs_redo": ("LIFECYCLE_REDO", "LIFECYCLE_FINE"),
                    "weight_restored_vs_fine": ("LIFECYCLE_FINE", "LIFECYCLE_WEIGHT_RESTORED"),
                }
                reports[route]["lifecycle"] = {
                    name: layer_grid_compare(snap.get(first), snap.get(second))
                    for name, (first, second) in pairs.items()
                }
                strength_labels = ["WEIGHT_CHANGED", "WEIGHT_RESTORED"]
                if not args.strength_direct_control:
                    strength_labels += ["WEIGHT_CHANGED_REPEAT", "WEIGHT_RESTORED_REPEAT",
                                        "WEIGHT_ZERO", "WEIGHT_TINY", "WEIGHT_TINY_NEGATIVE",
                                        "WEIGHT_THRESHOLD_RESTORED"]
                strength_evidence = {
                    name: layer_grid_compare(snap.get("LIFECYCLE_FINE"),
                                             snap.get("LIFECYCLE_" + name))
                    for name in strength_labels
                }
                reports[route]["strength_payload"] = dict(
                    stable=all(strength_payload_stable(v) for v in strength_evidence.values()),
                    comparisons=strength_evidence)
        for route in routes:
            if route != "GLOBAL":
                reports[route]["vs_global_reopen"] = layer_grid_compare(
                    snapshots.get("GLOBAL"), snapshots.get(route))
        write(out / "layer_grid_audit.json", dict(routes=reports, production_authority=False))
    if args.reconstruction and args.stable_profile in ("scratch_default", "compose_default"):
        load_ab = dict(result="INCOMPLETE", production_authority=False)
        try:
            d = out / "GLOBAL_CHECK"
            normal = out / "GLOBAL_REOPEN"
            old = out / "GLOBAL_REOPEN_LEGACY_COMPACT"
            native = lambda p: json.loads((p/"native.json").read_text(encoding="utf-8"))
            logs = lambda p: (p/"stdout.log").read_text(encoding="utf-8", errors="replace")
            saved = native(d)["after_save"]
            new_channels, old_channels = native(normal)["reopened"], native(old)["reopened"]
            saved_grid = layer_grid_snapshots(logs(d)).get("AFTER_SAVE")
            new_grid = layer_grid_compare(saved_grid, layer_grid_snapshots(logs(normal)).get("REOPEN"))
            old_grid = layer_grid_compare(saved_grid, layer_grid_snapshots(logs(old)).get("REOPEN"))
            new_flags = json.loads((normal/"flags.json").read_text(encoding="utf-8"))
            old_flags = json.loads((old/"flags.json").read_text(encoding="utf-8"))
            flag = "BLENDER_SCULPT_LAYER_LEGACY_COMPACT_FILE_LOAD"
            comparable = (results["GLOBAL_REOPEN"]["result"] == results["GLOBAL_REOPEN_LEGACY_COMPACT"]["result"] == "COMPLETE_REVIEW_REQUIRED" and
                new_flags["BSE_PERF01_FIXTURE"] == old_flags["BSE_PERF01_FIXTURE"] == str(d/"published.blend") and
                flag not in new_flags and old_flags.get(flag) == "1" and
                "[STABLE01_LAYER_LOAD] route=PRESERVE undo=0" in logs(normal) and
                "[STABLE01_LAYER_LOAD] route=LEGACY_COMPACT undo=0" in logs(old) and
                new_grid.get("result") == old_grid.get("result") == "MEASURED")
            diffs = lambda actual: [k for k in saved if k != "positions_hash" and saved[k] != actual[k]]
            geometry = compare(normal/"REOPEN.mrgeo", old/"REOPEN.mrgeo")
            load_ab.update(result="MEASURED_REVIEW_REQUIRED" if comparable else "INCOMPLETE",
                published_sha256=sha(d/"published.blend"),
                preserve_changed=diffs(new_channels), legacy_changed=diffs(old_channels),
                preserve_grid=new_grid, legacy_grid=old_grid,
                preserve_classification=classify_layer_persistence(diffs(new_channels), new_grid),
                legacy_classification=classify_layer_persistence(diffs(old_channels), old_grid),
                cross_reopen_surface=geometry)
        except (ValueError, KeyError, TypeError, OSError) as exc:
            load_ab["error"] = str(exc)
        write(out / "layer_load_ab.json", load_ab)
    if args.reconstruction:
        comparisons = {}
        def measure(name, a, b):
            try:
                # F18-B: localize exact sample differences in the existing
                # save/reopen/commit comparisons without changing admission.
                detail = 128 if (args.candidate_ab and name.startswith(
                    ("GLOBAL_", "STAGED_", "REJECT_")) and
                    (name.endswith(("_save", "_reopen", "_roundtrip", "_reopened_vs_global"))
                     or re.search(r"_commit_\d+$", name))) else 0
                comparisons[name] = dict(status="MEASURED", **compare(a, b, detail_limit=detail))
            except Exception as exc:
                comparisons[name] = dict(status="NOT_AVAILABLE", error=str(exc))
        for route in routes:
            d = out / (route + "_CHECK")
            reopened = out / (route + "_REOPEN")
            for i in range(3):
                measure(route + "_commit_" + str(i), d / ("EDITED_" + str(i) + ".mrgeo"),
                        d / ("AFTER_" + str(i) + ".mrgeo"))
            measure(route + "_save", d / "BEFORE_SAVE.mrgeo", d / "AFTER_SAVE.mrgeo")
            measure(route + "_reopen", d / "AFTER_SAVE.mrgeo", reopened / "REOPEN.mrgeo")
            measure(route + "_roundtrip", d / "BEFORE_SAVE.mrgeo", reopened / "REOPEN.mrgeo")
            # Separate lifecycle diagnostics from reconstruction admission.
            # Missing snapshots (e.g. after failed Redo) remain NOT_AVAILABLE.
            if args.lifecycle:
                for name, first, second in (
                    ("undo_vs_previous_commit", "AFTER_1", "LIFECYCLE_UNDO"),
                    ("redo_vs_initial", "LIFECYCLE_INITIAL", "LIFECYCLE_REDO"),
                    ("fine_vs_initial", "LIFECYCLE_INITIAL", "LIFECYCLE_FINE"),
                    ("fine_vs_redo", "LIFECYCLE_REDO", "LIFECYCLE_FINE"),
                    ("weight_restored_vs_fine", "LIFECYCLE_FINE", "LIFECYCLE_WEIGHT_RESTORED"),
                ):
                    measure(route + "_lifecycle_" + name,
                            d / (first + ".mrgeo"), d / (second + ".mrgeo"))
            if route != "GLOBAL":
                control = out / "GLOBAL_CHECK"
                measure(route + "_initial_vs_global", control / "INITIAL.mrgeo", d / "INITIAL.mrgeo")
                for i in range(3):
                    measure(route + "_input_vs_global_" + str(i),
                            control / ("EDITED_" + str(i) + ".mrgeo"),
                            d / ("EDITED_" + str(i) + ".mrgeo"))
                measure(route + "_reopened_vs_global", out / "GLOBAL_REOPEN" / "REOPEN.mrgeo",
                        reopened / "REOPEN.mrgeo")
        # PERF06-A01: isolate the first observed route divergence. Later stroke
        # inputs may already differ; do not attribute such output differences
        # to the current commit without equal inputs.
        route_boundaries = {}
        for route in routes:
            if route == "GLOBAL" or "GLOBAL" not in routes:
                continue
            control, candidate = out / "GLOBAL_CHECK", out / (route + "_CHECK")
            def boundary(label):
                try:
                    return dict(status="MEASURED", **compare(
                        control / (label + ".mrgeo"), candidate / (label + ".mrgeo")))
                except Exception as exc:
                    return dict(status="NOT_AVAILABLE", error=str(exc))
            def exact(row):
                return (row.get("status") == "MEASURED" and
                        row.get("exact_geometry") is True and
                        row.get("exact_protection") is True and
                        row.get("nonfinite_samples") == 0)
            initial = boundary("INITIAL")
            rows = []
            for i in range(3):
                edited, after = boundary("EDITED_" + str(i)), boundary("AFTER_" + str(i))
                if edited["status"] != "MEASURED" or after["status"] != "MEASURED":
                    classification = "INCOMPLETE"
                elif not exact(edited):
                    classification = "INPUT_ALREADY_DIFFERENT"
                elif not exact(after):
                    classification = "OUTPUT_DIVERGENCE_WITH_EQUAL_OBSERVED_INPUT"
                else:
                    classification = "OBSERVED_BOUNDARIES_MATCH"
                rows.append(dict(index=i, edited=edited, after=after,
                                 classification=classification))
            route_boundaries[route] = dict(initial=initial, initial_exact=exact(initial),
                                          strokes=rows, diagnostic_only=True)
        write(out / "route_boundaries_perf06.json",
              dict(routes=route_boundaries, production_authority=False))
        # Measure actual visible brush motion independently of commit drift.
        # These are descriptive metrics, not release thresholds or a proof of
        # active-layer payload attenuation under different protected surfaces.
        brush_effects = {}
        for route in routes:
            d = out / (route + "_CHECK")
            effects = {}
            for i in range(3):
                before = "INITIAL" if i == 0 else "AFTER_" + str(i - 1)
                try:
                    effects["stroke_" + str(i)] = dict(
                        status="MEASURED",
                        **compare(d / (before + ".mrgeo"), d / ("EDITED_" + str(i) + ".mrgeo")))
                except Exception as exc:
                    effects["stroke_" + str(i)] = dict(status="NOT_AVAILABLE", error=str(exc))
            try:
                effects["cumulative"] = dict(
                    status="MEASURED", **compare(d / "INITIAL.mrgeo", d / "AFTER_2.mrgeo"))
            except Exception as exc:
                effects["cumulative"] = dict(status="NOT_AVAILABLE", error=str(exc))
            brush_effects[route] = effects
        write(out / "brush_effects.json", dict(
            brush=args.brush, isolation=args.isolation, smooth_multiscale=args.smooth_multiscale,
            routes=brush_effects,
            diagnostic_only=True, production_authority=False))
        protected_fixture_exact = {}
        if args.protected_fixture_perf06:
            for route in routes:
                keys = [route + "_commit_" + str(i) for i in range(3)] + [
                    route + "_save", route + "_reopen", route + "_roundtrip"]
                protected_fixture_exact[route] = protected_brush_evidence(
                    brush_effects[route], {key: comparisons[key] for key in keys})
            write(out / "protected_fixture_perf06.json", dict(
                routes=protected_fixture_exact, production_authority=False))
        persistence = {}
        for route in routes:
            try:
                live = json.loads((out / (route + "_CHECK") / "native.json").read_text(
                    encoding="utf-8"))
                reopened = json.loads((out / (route + "_REOPEN") / "native.json").read_text(
                    encoding="utf-8"))
                # Positions can differ by roundoff during reconstruction.
                # All other captured channel hashes must remain exact.
                saved = live["after_save"]
                final = reopened["reopened"]
                fields = [k for k in saved if k != "positions_hash"]
                changed_save = [k for k in fields if live["final"][k] != saved[k]]
                changed_reopen = [k for k in fields if saved[k] != final[k]]
                # Keep the existing hard gate. Grid hash classification is
                # explanatory evidence, never a substitute for raw channel parity.
                route_grids = reports.get(route, {}) if grid_audit else {}
                persistence[route] = dict(result="EXACT_CAPTURED_CHANNELS"
                                          if not changed_save and not changed_reopen else
                                          "CHANNEL_MISMATCH", changed_save=changed_save,
                                          changed_reopen=changed_reopen,
                                          save_classification=classify_layer_persistence(
                                              changed_save, route_grids.get("save")),
                                          reopen_classification=classify_layer_persistence(
                                              changed_reopen, route_grids.get("reopen")),
                                          save_semantic_evidence=classify_layer_semantics(
                                              changed_save, route_grids.get("save")),
                                          reopen_semantic_evidence=classify_layer_semantics(
                                              changed_reopen, route_grids.get("reopen")),
                                          classification_diagnostic_only=True)
            except Exception as exc:
                persistence[route] = dict(result="NOT_AVAILABLE", error=str(exc))
        exact_channels = all(row["result"] == "EXACT_CAPTURED_CHANNELS"
                             for row in persistence.values())
        hard_invariants = reconstruction_integrity({k: v for k, v in comparisons.items()
                                                       if "_lifecycle_" not in k}) and exact_channels
        input_equivalence = {}
        for route in routes:
            if route == "GLOBAL":
                continue
            keys = [route + "_initial_vs_global"] + [
                route + "_input_vs_global_" + str(i) for i in range(3)]
            input_equivalence[route] = all(
                comparisons[k].get("exact_geometry") is True and
                comparisons[k].get("exact_protection") is True for k in keys)
        canonical_oracle = None
        if args.canonical_oracle_perf06 and "STAGED" in routes:
            path = out / "STAGED_CHECK" / "stdout.log"
            canonical_oracle = canonical_oracle_evidence(
                path.read_text(encoding="utf-8", errors="replace") if path.is_file() else "", 3)
            write(out / "canonical_oracle_perf06.json", canonical_oracle)
        if args.canonical_replay:
            from perf05_canonical_replay import analyze_route
            canonical = {}
            for route in routes:
                try:
                    canonical[route] = analyze_route(out, route, layer_grid_snapshots, layer_grid_compare)
                except (ValueError, OSError, KeyError, TypeError) as exc:
                    canonical[route] = dict(result="NOT_AVAILABLE", error=str(exc))
            write(out / "canonical_replay.json", dict(routes=canonical, production_authority=False))
            from perf06_memory_ledger import analyze as memory_ledger
            memory = {}
            for route in routes:
                for suffix in ("_CHECK", "_REOPEN", "_REOPEN_REPLAY"):
                    name = route + suffix
                    try:
                        memory[name] = memory_ledger(out / name / "cold.log")
                    except (ValueError, OSError, KeyError) as exc:
                        memory[name] = dict(result="NOT_AVAILABLE", error=str(exc))
            write(out / "memory_ledger.json", dict(processes=memory, production_authority=False))
        write(out / "reconstruction.json", dict(comparisons=comparisons,
              persistence=persistence, hard_invariants=hard_invariants,
              canonical_oracle=canonical_oracle,
              exact_cumulative_edited_inputs=input_equivalence,
              result="REVIEW_REQUIRED" if hard_invariants else "FAIL_OR_INCOMPLETE",
              numeric_acceptance=False, production_authority=False))
    print("PERF01 REPORT:", out, flush=True)
    print("Pilot only; inspect route evidence and correctness before comparing timings.", flush=True)
    complete = all(results.get(route + "_CHECK", {}).get("result")
                   == "COMPLETE_REVIEW_REQUIRED" and
                   results.get(route + "_CHECK", {}).get("route_evidence", {}).get("result")
                   == "OBSERVED_REVIEW_REQUIRED" and
                   (args.base_sparse or route == "REJECT" or results.get(route + "_TIMING", {}).get("result")
                    == "COMPLETE_REVIEW_REQUIRED") for route in routes)
    if args.reconstruction:
        complete = complete and all(results.get(route + "_REOPEN", {}).get("result")
                    == "COMPLETE_REVIEW_REQUIRED" for route in routes) and hard_invariants
    if grid_audit:
        # A requested persistence audit is not optional, even when raw hashes match.
        complete = complete and all(
            reports[route][phase]["result"] == "MEASURED"
            for route in routes for phase in ("save", "reopen"))
        if args.lifecycle:
            complete = complete and all(
                reports[route].get("strength_payload", {}).get("stable") is True
                for route in routes)
    if args.canonical_oracle_perf06 and "STAGED" in routes:
        complete = complete and canonical_oracle["result"] == "EXACT"
        if args.live_compare_perf06:
            complete = complete and canonical_oracle["live_admission_observed"] and (
                canonical_oracle["live_binding_observed_match"] and
                canonical_oracle["live_evaluator_exact_observed"])
        if args.retained_assets_perf06:
            complete = complete and canonical_oracle["retained_assets_observed"]
        if args.protected_fixture_perf06:
            complete = complete and bool(protected_fixture_exact) and all(
                protected_fixture_exact.values()) and all(
                row.get("protection_exercised_exact") is True and
                row.get("protection_classes_exercised") is True
                for row in canonical_oracle["commits"])
    if args.regional_native_derivatives_perf06 or args.regional_tiled_perf06:
        complete = complete and all(
            results.get(route + "_CHECK", {}).get("regional_eval", {}).get("result") ==
            "OBSERVED_REVIEW_REQUIRED" for route in routes)
    if args.lifecycle:
        complete = complete and all(results.get(route + "_CHECK", {}).get("lifecycle", {}).get("result")
                                    == "COMPLETE_REVIEW_REQUIRED" for route in routes)
    if args.layer_oracle != "off":
        complete = complete and results.get("STAGED_CHECK", {}).get("layer_observation", {}).get(
            "result") == "OBSERVED_REVIEW_REQUIRED"
    if not complete:
        raise SystemExit(2)


if __name__ == "__main__":
    main()
