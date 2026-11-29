"""Parse EB01 Multires stage timings; nested timings are not additive."""
import argparse
import csv
import re
import statistics
from pathlib import Path

PATTERN = re.compile(r"\[EB01\] stage=([a-z_]+) ms=([0-9]+(?:\.[0-9]+)?)")

def parse(path):
    raw = path.read_bytes()
    encoding = "utf-16" if raw.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
    groups = {}
    for stage, ms in PATTERN.findall(raw.decode(encoding, errors="replace")):
        groups.setdefault(stage, []).append(float(ms))
    return groups

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="+", type=Path)
    parser.add_argument("--output", type=Path, default=Path("eb01_summary.csv"))
    args = parser.parse_args()
    rows = []
    for path in args.logs:
        groups = parse(path)
        if not groups:
            parser.error(f"No EB01 records in {path}")
        for stage, values in sorted(groups.items()):
            rows.append((str(path), stage, len(values), min(values),
                         statistics.median(values), max(values), sum(values)))
    with args.output.open("w", newline="", encoding="utf-8") as handle:
        writer = csv.writer(handle)
        writer.writerow(("log", "stage", "count", "min_ms", "median_ms", "max_ms", "sum_ms"))
        writer.writerows(rows)
    print(f"Wrote {args.output}; nested stage totals must not be added.")

if __name__ == "__main__":
    main()
