"""Parse sequential CYC01 native Cycles bake logs (not CPU Multires EB01 logs).

Use one Blender process/workload per log; reject truncated or interleaved calls.
No speedup, GPU memory or device-kernel timing is inferred from host stage data.
"""
import argparse
import json
import math
from pathlib import Path
import re
import statistics

PREFIX = "[BSE_CYCLES_BAKE] "
STAGES = ("setup", "scene_sync", "pass_setup", "builtin_images", "target_lookup",
          "session_reset", "session_run", "restore")
STAGE = re.compile(r"stage=([a-z_]+) executed=([01]) ms=([0-9.]+)")
TOTAL = re.compile(r"total_ms=([0-9.]+) type=([A-Z_]+) filter=(-?\d+) cancelled=([01]) target=([01]) "
                   r"width=(\d+) height=(\d+) tracked_bytes=(\d+) session_peak_bytes=(\d+)")


def parse(text):
    calls = []
    pending = []
    for line in text.splitlines():
        if PREFIX not in line:
            continue
        record = line.split(PREFIX, 1)[1].strip()
        stage = STAGE.fullmatch(record)
        if stage:
            name, executed, elapsed = stage.groups()
            if len(pending) >= len(STAGES) or name != STAGES[len(pending)]:
                raise ValueError("unexpected stage order or interleaved calls")
            elapsed = float(elapsed)
            if not math.isfinite(elapsed) or elapsed < 0:
                raise ValueError("invalid stage time")
            pending.append(dict(name=name, executed=bool(int(executed)), ms=elapsed))
            continue
        total = TOTAL.fullmatch(record)
        if not total or len(pending) != len(STAGES):
            raise ValueError("malformed or incomplete bake receipt")
        elapsed, kind, filt, cancelled, target, width, height, used, peak = total.groups()
        elapsed = float(elapsed)
        if not math.isfinite(elapsed) or elapsed < 0:
            raise ValueError("invalid total time")
        calls.append(dict(type=kind, filter=int(filt), cancelled=bool(int(cancelled)),
                          target=bool(int(target)), width=int(width), height=int(height),
                          total_ms=elapsed, tracked_bytes=int(used),
                          session_peak_bytes=int(peak), stages=pending))
        pending = []
    if pending or not calls:
        raise ValueError("missing or truncated bake receipt")
    return calls


def summarize(calls):
    groups = {}
    for call in calls:
        # Keep refused/cancelled calls in raw output, never include them in
        # successful timing aggregates.
        if call["cancelled"] or not call["target"] or not call["stages"][6]["executed"]:
            continue
        key = (call["type"], call["filter"], call["width"], call["height"])
        groups.setdefault(key, []).append(call)
    summary = []
    for (kind, filt, width, height), rows in sorted(groups.items()):
        stage_medians = {}
        for stage in STAGES:
            times = [s["ms"] for row in rows for s in row["stages"]
                     if s["name"] == stage and s["executed"]]
            stage_medians[stage] = statistics.median(times) if times else None
        summary.append(dict(type=kind, filter=filt, width=width, height=height,
                            count=len(rows), median_total_ms=statistics.median(r["total_ms"] for r in rows),
                            median_stage_ms=stage_medians,
                            max_reported_session_peak_bytes=max(r["session_peak_bytes"] for r in rows)))
    return summary


def self_test():
    sample = "\n".join(PREFIX + f"stage={s} executed=1 ms=1.000000" for s in STAGES)
    sample += "\n" + PREFIX + ("total_ms=9.000000 type=NORMAL filter=0 cancelled=0 target=1 "
                               "width=64 height=64 tracked_bytes=100 session_peak_bytes=200")
    calls = parse(sample)
    assert len(calls) == 1 and summarize(calls)[0]["median_total_ms"] == 9
    assert not summarize(parse(sample.replace("cancelled=0", "cancelled=1")))
    for broken in (sample.rsplit("\n", 1)[0], sample.replace("stage=setup", "stage=restore"), ""):
        try:
            parse(broken)
        except ValueError:
            pass
        else:
            raise AssertionError("invalid receipt admitted")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="*", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        print("PASS: synthetic receipt parsing")
        if not args.logs:
            return
    if not args.logs or not args.output:
        parser.error("logs and --output required")
    result = []
    for log in args.logs:
        raw = log.read_bytes()
        encoding = "utf-16" if raw.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
        calls = parse(raw.decode(encoding, errors="replace"))
        result.append(dict(log=str(log), calls=calls, summary=summarize(calls)))
    args.output.write_text(json.dumps(result, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
