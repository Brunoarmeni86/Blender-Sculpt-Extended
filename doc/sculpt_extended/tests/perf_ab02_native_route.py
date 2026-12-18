"""Frozen BUILD08 route receipts. Timings are native observations, not A/B speedups."""
import math
import re
from perf_ab02_native_layers import BEGIN, BASE, LABELS, decode, require

TAGS = ("ROUTE", "LOCAL", "GLOBAL_TOTAL", "PHASE", "TANGENT", "FRAME_CACHE",
        "FRAME_BUILD", "PROGRESSIVE_CACHE", "PUBLISH_POLICY", "HOT_LOOP")
PATTERN = re.compile(r"^\[LAYER_COMMIT_(" + "|".join(TAGS) + r")\] (.*)$")

def fields(raw):
    result = {}
    for token in raw.split():
        key, sep, value = token.partition("=")
        require(sep and key and value and key not in result, "malformed route field")
        result[key] = value
    return result

def count(record, key):
    value = record[key]
    require(value.isascii() and value.isdecimal(), "invalid count: " + key)
    return int(value)

def timing(record, key, suffix=""):
    raw = record[key]
    require(not suffix or raw.endswith(suffix), "invalid timing unit")
    value = float(raw[:-len(suffix)] if suffix else raw)
    require(math.isfinite(value) and value >= 0, "invalid timing")
    return value

def validate_route(lines, expected, baseline):
    require(expected in ("LOCAL", "GLOBAL"), "explicit expected route required")
    events = []
    phase = "before"
    for line in lines:
        line = line.strip()
        if line.startswith(BASE + " "):
            if decode(line[len(BASE):])["label"] == LABELS[0]:
                phase = "stroke"
        elif line.startswith(BEGIN + " "):
            if decode(line[len(BEGIN):]) == LABELS[1]:
                phase = "after"
        match = PATTERN.fullmatch(line)
        if match:
            tag, raw = match.groups()
            if tag in ("ROUTE", "LOCAL", "GLOBAL_TOTAL") and phase != "stroke":
                raise ValueError("publication outside stroke window")
            if phase == "stroke":
                events.append((tag, fields(raw)))
    def one(tag, optional=False):
        rows = [r for t, r in events if t == tag]
        require(len(rows) == 1 or (optional and not rows), "receipt census: " + tag)
        return rows[0] if rows else None
    route = one("ROUTE")
    require(route["route"] == expected, "route mismatch")
    require(count(route, "level") == baseline["sculpt"] and
            count(route, "top") == baseline["top"], "route level mismatch")
    dirty, total = map(int, route["dirty_grids"].split("/"))
    require(0 < dirty <= total == baseline["corners"], "route grid census mismatch")
    local = one("LOCAL", optional=True)
    global_total = one("GLOBAL_TOTAL", optional=True)
    result = {"route": expected, "publication_receipts": 1,
              "admission": {}, "timing_scope": "native diagnostic only"}
    if expected == "LOCAL":
        require(local is not None and global_total is None, "local completion missing or mixed")
        require(events.index(("LOCAL", local)) < events.index(("ROUTE", route)), "local order")
        require(route["reason"] == "local_success", "local success reason absent")
        solved, all_grids = map(int, local["grids"].split("/"))
        require(0 < solved <= all_grids == total, "local grid census mismatch")
        samples, full = map(int, local["samples"].split("/"))
        require(0 < samples <= full and full == solved * count(local, "area"), "sample census")
        result["native_ms"] = timing(route, "total_ms")
        result["local_ms"] = {k: timing(local, k, "ms") for k in
                              ("context", "alloc", "solve", "publish", "total")}
        for key in ("parallel", "publish_parallel"):
            flag = count(local, key)
            require(flag in (0, 1), "invalid parallel flag")
            result["admission"][key] = "PATH_SELECTED" if flag else "NOT_SELECTED"
        tangent = one("TANGENT")
        require(tangent["mode"] in ("FAST_GRAM", "LEGACY_INVERSE"), "unknown tangent mode")
        result["admission"]["tangent"] = tangent["mode"] + "_PATH_SELECTED"
        cache = one("FRAME_CACHE")
        require(cache["mode"] in ("ON", "OFF"), "unknown cache mode")
        hits = count(cache, "hit")
        result["admission"]["frame_reuse"] = "OBSERVED" if hits > 0 else "NOT_OBSERVED"
        progressive = one("PROGRESSIVE_CACHE", optional=True)
        if progressive:
            require(count(progressive, "build_limit") == 2048, "progressive limit mismatch")
            misses, assigned, bypass = (count(progressive, k) for k in ("misses", "assigned", "bypass"))
            require(assigned <= 2048 and assigned + bypass == misses, "progressive census")
            result["admission"]["progressive"] = {"assigned": assigned, "bypass": bypass}
        batch = one("FRAME_BUILD", optional=True)
        result["admission"]["batch_frame"] = (
            "PATH_SELECTED" if batch and batch["mode"] == "GRID_BATCH_FAST"
            and count(cache, "build") > 0 else "NOT_OBSERVED")
    else:
        require(local is None and global_total is not None, "global completion missing or mixed")
        require(events.index(("ROUTE", route)) < events.index(("GLOBAL_TOTAL", global_total)), "global order")
        require(route["local_result"] in ("FAILURE", "NOT_APPLICABLE"), "unknown fallback")
        for key in ("reason", "level", "top"):
            require(route[key] == global_total[key], "global completion mismatch")
        require(count(route, "mask_dirty") == count(route, "hidden_dirty") == 0, "dirty channels")
        phases = [r for t, r in events if t == "PHASE"]
        require(sum(r["phase"] == "publish" for r in phases) == 1, "global publish phase census")
        result["native_ms"] = timing(global_total, "total_ms")
        result["phases_ms"] = [{"phase": r["phase"], "ms": timing(r, "ms")} for r in phases]
    return result

def publication_windows(lines, labels):
    """Separate observed publication traces by completed snapshot boundary."""
    windows = {"setup": [], "teardown": []}
    phase = "setup"
    for line in lines:
        line = line.strip()
        if line.startswith(BASE + " "):
            label = decode(line[len(BASE):])["label"]
            if label in labels:
                phase = "teardown" if label == labels[-1] else label + "_to_" + labels[labels.index(label)+1]
                windows.setdefault(phase, [])
        elif line.startswith(BEGIN + " "):
            label = decode(line[len(BEGIN):])
            if label in labels:
                phase = "capture_" + label
                windows.setdefault(phase, [])
        elif PATTERN.fullmatch(line) or line.startswith(("[LAYER_COMMIT_REFRESH]", "[STABLE01_B5_REFRESH]")):
            windows[phase].append(line)
    return windows

def validate_explicit_window(windows, baseline, pending, expected):
    """Certify only the explicit pending commit window, not CCG ownership."""
    rows = windows.get("S1_stroke_to_P2_committed", [])
    refresh = [fields(x.split("] ",1)[1]) for x in rows if x.startswith("[LAYER_COMMIT_REFRESH] ")]
    require(len(refresh) == 1, "explicit refresh census")
    require(count(refresh[0],"pending") == pending, "refresh pending mismatch")
    commits = [x for x in rows if x.startswith(("[LAYER_COMMIT_ROUTE]", "[LAYER_COMMIT_LOCAL]", "[LAYER_COMMIT_GLOBAL_TOTAL]"))]
    if not pending:
        require(not commits and refresh[0]["request"] == "NO_PENDING", "unexpected clean publication")
        return {"status":"NO_PENDING_AT_EXPLICIT_COMMIT", "rebuild":"NOT_CERTIFIED"}
    require(refresh[0]["request"] in ("GEOMETRY","SYNC_ONLY","DEFERRED"), "unknown refresh request")
    # Reuse the strict single-publication validator with a synthetic window envelope.
    envelope = [BASE + ' {"label":"S0_baseline"}'] + rows + [BEGIN + ' "S1_stroke"']
    result = validate_route(envelope, expected, baseline)
    result["refresh_request"] = refresh[0]["request"]
    result["rebuild"] = "NOT_CERTIFIED"
    return result
