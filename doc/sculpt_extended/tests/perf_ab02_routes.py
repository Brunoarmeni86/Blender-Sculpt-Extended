"""Native trace census. Presence is observation, not correctness or authority."""
import argparse
import collections
import json
import re
from pathlib import Path

TAGS = {
    "LAYER_COMMIT_ROUTE", "STABLE01_SCRATCH_RESHAPE",
    "STABLE01_RETAIN_EXACT_PAGES", "PERF06_KEEP_IMPLICIT_ZERO",
    "OPENSUBDIV_S02_ASSETS", "LAYER_WEIGHT_HOT_DELTA",
    "LAYER_SUPPORT_INDEX", "LAYER_CACHE_ADAPTIVE", "LAYER_CACHE_BUDGET",
    "SHAPEKEY_PBVH_INDEX", "SHAPEKEY_DISPLACEMENT", "SHAPEKEY_SUPPORT_LIMIT",
    "XPERF_WORD_CLEAR", "REDO_B5_CHANNELS", "WITNESS_COST",
    "UNDO_COMPRESSION_ADMISSION", "UNDO_COMPRESSION_RECOVERY",
    "SUBDIV_PROFILE", "LAYER_WEIGHT_CONTEXT"
}
TAG = re.compile(r"\[([A-Z][A-Z0-9_]+)\]")
FIELD = re.compile(r"\b([A-Za-z_][A-Za-z0-9_]*)=([^\s]+)")
def inspect(directory):
    events = []
    missing = []
    for filename in ("stdout.txt", "stderr.txt"):
        path = directory / filename
        if not path.is_file():
            missing.append(filename)
            continue
        for number, line in enumerate(path.read_text(encoding="utf-8-sig", errors="replace").splitlines(), 1):
            match = TAG.search(line)
            if not match:
                continue
            tag = match.group(1)
            if tag not in TAGS and not tag.startswith(("PERF06_", "XPERF_", "SUBDIV_", "LAYER_UNDO_")):
                continue
            fields = dict(FIELD.findall(line[match.end():]))
            events.append(dict(tag=tag, fields=fields, source=filename,
                               line=number, raw=line))
    counts = collections.Counter(e["tag"] for e in events)
    return dict(events=events, counts=dict(counts), missing_logs=missing,
                observation="OBSERVED" if events else "NO_EVIDENCE",
                admission="NOT_CERTIFIED",
                diagnostic_events=sum(e["fields"].get("authority") == "0" for e in events))

def main(root):
    reports = {}
    for directory in sorted(root.iterdir()):
        if directory.is_dir() and (directory / "flags.json").is_file():
            reports[directory.name] = inspect(directory)
    (root / "routes.json").write_text(json.dumps(reports, indent=2), encoding="utf-8")
    print(json.dumps({k: {x:y for x,y in v.items() if x != "events"} for k,v in reports.items()}, indent=2))

if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("root", type=Path)
    main(parser.parse_args().root)
