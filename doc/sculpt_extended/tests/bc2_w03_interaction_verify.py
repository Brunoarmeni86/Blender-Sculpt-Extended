"""Fail-closed host verification of BASE pilot receipts (not qualification)."""
import json
import math
from pathlib import Path
from bc2_w03_interaction_session import WORKLOADS, CASES, OUTPUT, REGISTRY, validate_cycles
from bc2_w03_e2_coordinator import digest
from bc2_w03_interaction_boundary import compare

def expected_steps(domain, cycles=1):
    validate_cycles(cycles)
    return [(path.removesuffix(".py") + ("_" + case if case else ""), OUTPUT[path])
            for path in WORKLOADS[domain] for case in CASES[path]] * cycles

def verify_receipt(payload, domain, pid, root, cycles=1):
    errors = []
    root = Path(root).resolve()
    if not isinstance(payload, dict):
        return ["invalid session object"]
    for key, expected in {
        "schema": "BC2-J5.3-D4-pilot-v1", "domain": domain,
        "mode": "BASE_SHARED_SESSION_DIAGNOSTIC", "source_pin": REGISTRY["source_pin"],
        "status": "COMPLETE_REVIEW_REQUIRED", "same_process": pid,
        "qualification": False, "native_route_witness": False,
        "geometry_parity": False, "release_allowed": False,
    }.items():
        if type(payload.get(key)) is not type(expected) or payload.get(key) != expected:
            errors.append("session " + key + (" pid" if key == "same_process" else ""))
    build = payload.get("build")
    if not isinstance(build, str) or not 12 <= len(build) <= 40 or not REGISTRY["source_pin"].startswith(build.lower()):
        errors.append("build does not match source pin")
    rows = payload.get("steps")
    expected = expected_steps(domain, cycles)
    per_cycle = len(expected) // cycles
    # Legacy single-cycle receipts are accepted; stress receipts require explicit counters.
    cycle_metadata = cycles > 1 or "cycles" in payload or "completed_cycles" in payload
    if cycle_metadata and any(type(payload.get(k)) is not int or payload[k] != cycles
                              for k in ("cycles", "completed_cycles")):
        errors.append("cycle count mismatch")
    if not isinstance(rows, list) or len(rows) != len(expected):
        return errors + ["incorrect workload count"]
    previous = None
    for i, (row, (name, filename)) in enumerate(zip(rows, expected)):
        prefix = f"step {i}: "
        if not isinstance(row, dict):
            errors.append(prefix + "invalid step")
            previous = None
            continue
        if cycle_metadata and (type(row.get("cycle")) is not int or row["cycle"] != i // per_cycle + 1):
            errors.append(prefix + "wrong cycle")
        if row.get("name") != name:
            errors.append(prefix + "wrong workload/order")
        if type(row.get("pid")) is not int or row["pid"] != pid:
            errors.append(prefix + "pid mismatch")
        if row.get("status") != "COMPLETE_REVIEW_REQUIRED" or row.get("qualification") is not False:
            errors.append(prefix + "status/qualification")
        elapsed = row.get("elapsed_s")
        if type(elapsed) not in (int, float) or not math.isfinite(elapsed) or elapsed < 0:
            errors.append(prefix + "invalid timing")
        before, after = row.get("before"), row.get("after")
        try:
            boundary = compare(before, after)
            if boundary["errors"] or row.get("boundary") != boundary:
                errors.append(prefix + "boundary mismatch")
        except (KeyError, TypeError, AttributeError):
            errors.append(prefix + "invalid boundary")
        if i == 0:
            if "inter_step_continuity" not in row or row["inter_step_continuity"] is not None:
                errors.append(prefix + "unexpected initial transition")
        elif row.get("inter_step_continuity") is not True or before != previous:
            errors.append(prefix + "inter-step discontinuity")
        previous = after
        folder = root / (f"{i:02d}_" + name)
        file = folder / filename
        if row.get("output") != str(folder) or file.resolve() != file or row.get("receipt_exists") is not True:
            errors.append(prefix + "invalid receipt location")
            continue
        try:
            if digest(file) != row.get("receipt_sha256"):
                errors.append(prefix + "receipt hash mismatch")
            evidence = json.loads(file.read_text(encoding="utf-8"))
            status = evidence.get("status")
            if status not in ("COMPLETE_REVIEW_REQUIRED", "REVIEW_REQUIRED", "COMPLETE") or status != row.get("workload_status"):
                errors.append(prefix + "workload status mismatch")
            if "build" in evidence and evidence["build"] != build:
                errors.append(prefix + "workload build mismatch")
        except (OSError, ValueError, TypeError, AttributeError):
            errors.append(prefix + "missing or invalid receipt")
    return errors
