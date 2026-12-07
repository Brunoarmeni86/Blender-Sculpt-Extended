"""Diagnostic memory inventory from existing cold-start events.

A DESTROY_BEGIN marker precedes actual deallocation; the observed live
set is a logical lifetime estimate, not allocator or process accounting.
"""
import re
from pathlib import Path


def analyze(path):
    path = Path(path)
    if not path.is_file():
        return dict(result="NOT_AVAILABLE", production_authority=False)
    active = {}
    totals = dict(positions=0, normals=0, masks=0)
    peak = 0
    peak_count = 0
    peak_components = {}
    guarded_peak = None
    guarded_blocks_peak = None
    builds = retirements = unknown_retirements = duplicate_allocations = 0
    events = 0
    snapshot_move_events = snapshot_move_bytes = 0
    restitch_reuse_events = restitch_reuse_bytes = 0
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        row = dict(re.findall(r"(\w+)=([^\s]+)", line))
        if "guarded_live_bytes" in row:
            guarded = int(row["guarded_live_bytes"])
            blocks = int(row["guarded_live_blocks"])
            guarded_peak = max(guarded_peak or 0, guarded)
            guarded_blocks_peak = max(guarded_blocks_peak or 0, blocks)
        if row.get("event") == "PERF06_CANONICAL_SNAPSHOT_MOVE":
            moved = int(row["pos_bytes"]) + int(row["normal_bytes"])
            if moved < 0:
                raise ValueError("Negative snapshot size")
            snapshot_move_events += 1
            snapshot_move_bytes += moved
        if row.get("event") == "PERF06_RESTITCH_SCRATCH_REUSE":
            pos, normals = int(row["pos_bytes"]), int(row["normal_bytes"])
            if pos <= 0 or normals != pos:
                raise ValueError("Invalid restitch scratch size")
            restitch_reuse_events += 1
            restitch_reuse_bytes += pos + normals
        if row.get("event") != "CCG_LIFECYCLE_T11":
            continue
        events += 1
        key = row["ccg"]
        phase = row["phase"]
        if phase == "ALLOCATED":
            if key in active:
                duplicate_allocations += 1
                continue
            payload = dict(positions=int(row["pos_bytes"]), normals=int(row["normal_bytes"]),
                           masks=int(row["mask_bytes"]))
            if min(payload.values()) < 0:
                raise ValueError("Negative payload size")
            active[key] = payload
            builds += 1
            for k,v in payload.items():
                totals[k] += v
            if sum(totals.values()) > peak:
                peak = sum(totals.values())
                peak_components = totals.copy()
            peak_count = max(peak_count, len(active))
        elif phase == "DESTROY_BEGIN":
            if key not in active:
                unknown_retirements += 1
                continue
            retirements += 1
            for k,v in active.pop(key).items():
                totals[k] -= v
    return dict(result="OBSERVED_REVIEW_REQUIRED" if builds and not duplicate_allocations else
                "INCOMPLETE_OR_NOT_EXERCISED",
                allocated_events=builds, retirement_begin_events=retirements,
                unknown_retirements=unknown_retirements, duplicate_allocations=duplicate_allocations,
                lifecycle_events=events, max_observed_ccg_payload_bytes=peak,
                detached_snapshot_move_events=snapshot_move_events,
                detached_snapshot_transferred_bytes=snapshot_move_bytes,
                restitch_scratch_reuse_events=restitch_reuse_events,
                restitch_scratch_reused_bytes_cumulative=restitch_reuse_bytes,
                payload_components_at_peak=peak_components,
                max_observed_ccg_count=peak_count, unretired_at_log_end=len(active),
                guarded_bytes_max_at_event=guarded_peak, guarded_blocks_max_at_event=guarded_blocks_peak,
                scope="CCG positions/normals/masks only; excludes detached snapshot residency after move, allocator overhead, unobserved lifetime overlap, masters, Undo, PBVH and GPU",
                production_authority=False)
