"""Measure cumulative drift without granting shadow production authority.
Usage: python abs01_drift01_compare.py ROOT
ROOT contains L{2..5}/{mode}/{count}/{A,B,C,D}/summary.json and run.log.
"""
import hashlib
import json
import sys
from pathlib import Path
from abs01_persistence_fingerprints import parse, require_equal
from abs01_drift01_sequence import sequence, fingerprint
from perf_ab02_native_surface import compare

def load(directory):
    s = json.loads((directory / "summary.json").read_text(encoding="utf-8-sig"))
    if s["status"] != "CAPTURED_NOT_CERTIFIED":
        raise ValueError("incomplete run: " + str(directory))
    labels = [x["label"] for x in s["checkpoints"]]
    expected = ["INITIAL"] + ["N%05d" % n for n in (100,1000,10000)
                               if n <= s["count"]] + ["RESTORED"]
    if labels != expected:
        raise ValueError("checkpoint mismatch")
    if s["sequence_sha256"] != fingerprint(sequence(s["mode"], s["count"])):
        raise ValueError("sequence mismatch")
    receipts = parse(directory / "run.log")
    if set(receipts) != set(labels):
        raise ValueError("native receipt coverage mismatch")
    require_equal(receipts, labels)
    require_equal(receipts, ["INITIAL","RESTORED"], metadata=True)
    return s, receipts

def surface(directory, label):
    return directory / (label + ".mrgeo")

def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def main(root):
    groups = {}
    for p in sorted(root.rglob("summary.json")):
        d = p.parent
        s, receipts = load(d)
        key = (s["level"], s["mode"], s["count"])
        group = groups.setdefault(key, {})
        if s["profile"] in group:
            raise ValueError("duplicate profile")
        group[s["profile"]] = (d,s,receipts)
    if not groups:
        raise ValueError("no runs")
    results = []
    for key, group in sorted(groups.items()):
        if set(group) != set("ABCD"):
            raise ValueError("missing profile: " + str(key))
        reference = group["A"][1]
        row = dict(level=key[0], mode=key[1], count=key[2], restored={}, paired=[])
        for profile,(d,s,r) in group.items():
            for field in ("input_sha256","sequence_sha256"):
                if s[field] != reference[field]:
                    raise ValueError("input mismatch: " + field)
            row["restored"][profile] = compare(surface(d,"INITIAL"),surface(d,"RESTORED"))
        for left,right in (("A","B"),("C","D"),("A","C"),("B","D")):
            a,x,rx = group[left]
            b,y,ry = group[right]
            for u,v in zip(x["checkpoints"],y["checkpoints"]):
                label = u["label"]
                if label != v["label"]:
                    raise ValueError("checkpoint mismatch")
                for field in ("topology","identities","layers","active_layer","build_sha256"):
                    if u["state"][field] != v["state"][field]:
                        raise ValueError("state mismatch: " + field)
                for field in ("base","layers","metadata"):
                    if rx[label][field] != ry[label][field]:
                        raise ValueError("persistent mismatch: " + field)
                p,q = surface(a,label),surface(b,label)
                exact = sha(p) == sha(q)
                metrics = compare(p,q)
                if (left,right) in (("A","B"),("C","D")) and not exact:
                    raise ValueError("shadow interference: " + str(key) + label)
                row["paired"].append(dict(pair=left+right,label=label,bitwise=exact,metrics=metrics))
        results.append(row)
    (root/"drift01_compare.json").write_text(json.dumps(dict(
        status="MEASURED_NOT_CERTIFIED", groups=results,
        coverage="discovered complete groups only",
        stable_reference="NOT_IMPLEMENTED"),indent=2),encoding="utf-8")

if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve())
