"""Review detached Low arithmetic observations; never grant publication authority."""
import argparse
import json
from pathlib import Path

TAG = "[STABLE01_FP32_LOW_SHADOW] "
REASONS = ("refuse_fastmath","refuse_rounding","refuse_underflow","refuse_product","refuse_final")
COUNTS = ("expected","visited","active","terms","exact","mismatch","refused","invalid") + REASONS


def review(lines):
    lanes = {lane: dict(builds=0, exercised=0, active=0, terms=0,
                        exact=0, mismatch=0, refused=0, invalid=0, incomplete=0, **dict.fromkeys(REASONS, 0))
             for lane in ("PRIVATE","BOUND")}
    rows = []
    for line in lines:
        if not line.startswith(TAG):
            continue
        fields = dict(word.split("=", 1) for word in line[len(TAG):].split())
        if fields.get("authority") != "0" or fields.get("master_stores") != "0":
            raise ValueError("Unexpected write authority")
        if fields.get("lane") not in lanes or fields.get("result") not in {
                "INCOMPLETE","NOT_EXERCISED","MISMATCH","EXACT_RAW"}:
            raise ValueError("Invalid shadow receipt")
        if any(k not in fields for k in COUNTS):
            raise ValueError("Missing B4 refusal counters; use pinned B3 parser for historical logs")
        n = {k:int(fields[k]) for k in COUNTS}
        if (min(n.values()) < 0 or n["active"]+n["invalid"] > n["visited"] or
                n["active"] != n["exact"]+n["mismatch"]+n["refused"] or n["terms"] < n["active"] or
                n["refused"] != sum(n[k] for k in REASONS)):
            raise ValueError("Invalid shadow counters")
        complete = (0 < n["expected"] <= 131072 and n["expected"] == n["visited"]
                    and not n["invalid"])
        inferred = ("INCOMPLETE" if not complete else "NOT_EXERCISED" if not n["active"]
                    else "MISMATCH" if n["mismatch"] or n["refused"] else "EXACT_RAW")
        if fields["result"] != "INCOMPLETE" and fields["result"] != inferred:
            raise ValueError("Contradictory shadow result")
        lane = lanes[fields["lane"]]
        lane["builds"] += 1
        lane["exercised"] += int(bool(n["active"]))
        lane["incomplete"] += int(fields["result"] == "INCOMPLETE")
        for key in ("active","terms","exact","mismatch","refused","invalid") + REASONS:
            lane[key] += n[key]
        rows.append(dict(lane=fields["lane"],result=fields["result"],**n))
    result = ("INCOMPLETE" if not rows or any(l["incomplete"] for l in lanes.values())
              else "MISMATCH" if any(l["mismatch"] or l["refused"] for l in lanes.values())
              else "NOT_EXERCISED" if any(not l["exercised"] for l in lanes.values())
              else "EXACT_RAW")
    return dict(result=result, lanes=lanes, builds=len(rows), rows=rows,
                diagnostic_only=True, production_authority=False)


def self_test():
    line = TAG + ("lane=PRIVATE result=EXACT_RAW expected=9 visited=9 active=2 "
                  "terms=3 exact=2 mismatch=0 refused=0 invalid=0 "
                  "refuse_fastmath=0 refuse_rounding=0 refuse_underflow=0 "
                  "refuse_product=0 refuse_final=0 authority=0 master_stores=0")
    bound = line.replace("PRIVATE","BOUND")
    assert review([line,bound])["result"] == "EXACT_RAW"
    assert review([line])["result"] == "NOT_EXERCISED"
    assert review([])["result"] == "INCOMPLETE"
    bad = bound.replace("EXACT_RAW","MISMATCH").replace("exact=2","exact=1").replace("mismatch=0","mismatch=1")
    assert review([line,bad])["result"] == "MISMATCH"
    try:
        review([line.replace("visited=9","visited=8")])
    except ValueError:
        pass
    else:
        raise AssertionError("Incomplete coverage accepted")
    assert review([line, bound.replace("EXACT_RAW","INCOMPLETE")])["result"] == "INCOMPLETE"
    refusal = bound.replace("EXACT_RAW","MISMATCH").replace("exact=2","exact=1").replace("refused=0","refused=1").replace("refuse_underflow=0","refuse_underflow=1")
    out = review([line, refusal])
    assert out["result"] == "MISMATCH" and out["lanes"]["BOUND"]["refuse_underflow"] == 1
    for invalid in (refusal.replace("refuse_underflow=1","refuse_underflow=0"),
                    line.replace("refuse_final=0 ","")):
        try:
            review([invalid])
        except ValueError:
            pass
        else:
            raise AssertionError("Invalid refusal receipt accepted")
    print("FP32_LOW_REVIEW SELFTEST PASS")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--self-test", action="store_true")
    p.add_argument("--log", action="append", type=Path)
    args = p.parse_args()
    if args.self_test:
        self_test()
        return 0
    if not args.log:
        p.error("Supply native log(s)")
    result = review(line for path in args.log for line in
                    path.read_text(encoding="utf-8",errors="replace").splitlines())
    print(json.dumps(result,indent=2))
    return int(result["result"] != "EXACT_RAW")


if __name__ == "__main__":
    raise SystemExit(main())
