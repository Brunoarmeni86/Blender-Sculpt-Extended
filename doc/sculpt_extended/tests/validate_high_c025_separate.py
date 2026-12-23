"""Validate an isolated successful C02.6 terminal Separate log.
This is an additional gate, not a replacement for the historical geometry oracle.
"""
import argparse
import re
from pathlib import Path

def validate(log):
    lines = [line.strip() for line in log.splitlines()]
    load = re.compile(r"\[BSE_HIGH_C025_LOAD\] admitted=1 masters=([1-9][0-9]*) undo=0")
    high = re.compile(r"\[BSE_HIGH_C025_SEPARATE\] qualified=1 masters=([1-9][0-9]*) eligible=([1-9][0-9]*)")
    terminal = "[BSE_SEPARATE_TERMINAL] committed=1 old_edit_retired=1 owners_transferred=1 publish=1"
    admissions = [(i, load.fullmatch(line)) for i, line in enumerate(lines) if line.startswith("[BSE_HIGH_C025_LOAD]")]
    checks = [(i, high.fullmatch(line)) for i, line in enumerate(lines) if line.startswith("[BSE_HIGH_C025_SEPARATE]")]
    commits = [i for i, line in enumerate(lines) if line == terminal]
    if len(admissions) != 1 or len(checks) != 1 or len(commits) != 1:
        raise ValueError("expected one admission, one High checkpoint and one terminal commit")
    a, am = admissions[0]
    b, bm = checks[0]
    if not am or not bm or not a < b < commits[0]:
        raise ValueError("failed or out-of-order High receipts")
    if am.group(1) != bm.group(1) or bm.group(1) != bm.group(2):
        raise ValueError("master census mismatch")
    return int(am.group(1))

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    print("C025_HIGH_TERMINAL PASS masters=" + str(validate(args.log.read_text(encoding="utf-8", errors="replace"))))
