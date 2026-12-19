"""Compare production surfaces independently of shadow numerical diagnostics.
Expected layout: ROOT/L{2..5}/{A,B,C,D}/summary.json, run.log, Sxx.mrgeo.
"""
import hashlib
import json
import re
import sys
from pathlib import Path
from perf_ab02_native_surface import compare
from abs01_persistence_fingerprints import parse, require_equal

def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()

def load(directory, level, profile):
    data = json.loads((directory / "summary.json").read_text(encoding="utf-8-sig"))
    if (data["status"], data["level"], data["profile"]) != ("CAPTURED_NOT_CERTIFIED", level, profile):
        raise ValueError("invalid run: " + str(directory))
    labels = [x["label"] for x in data["checkpoints"]]
    if labels != ["S%02d" % i for i in range(8)]:
        raise ValueError("incomplete checkpoints")
    raw = (directory / "run.log").read_bytes()
    log = raw.decode("utf-16" if raw.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig", errors="strict")
    receipts = [line for line in log.splitlines() if "[ABS01_SHADOW01_" in line]
    if profile in ("A", "C") and receipts:
        raise ValueError("shadow receipts in OFF profile")
    if profile in ("B", "D"):
        for marker in ("CAPTURE] result=CAPTURED", "COMPOSE] result=COMPOSED", "COMPARE]"):
            if not any(marker in line for line in receipts):
                raise ValueError("missing receipt: " + marker)
        if any(int(n) != 0 for line in receipts for n in re.findall(r"nonfinite=(\d+)", line)):
            raise ValueError("nonfinite shadow comparison")
    fingerprints = parse(directory / "run.log")
    if set(fingerprints) != set(labels):
        raise ValueError("fingerprint coverage mismatch")
    require_equal(fingerprints, labels)
    steps = {}
    current = None
    for line in log.splitlines():
        if line.startswith("ABS01_SHADOW02_STEP "):
            current = int(line.split()[1])
            if current in steps:
                raise ValueError("duplicate step")
            steps[current] = []
        elif "[ABS01_SHADOW01_" in line and current is not None:
            steps[current].append(line)
    if set(steps) != set(range(8)):
        raise ValueError("step coverage mismatch")
    coverage = {}
    if profile in ("B", "D"):
        for i in range(1, 8):
            lines = steps[i]
            captured = any("CAPTURE] result=CAPTURED" in l for l in lines)
            composed = any("COMPOSE] result=COMPOSED" in l for l in lines)
            compared = any("COMPARE]" in l for l in lines)
            coverage[str(i)] = dict(captured=captured, composed=composed, compared=compared,
                                    receipts=lines)
            if not (captured and composed and compared):
                raise ValueError("incomplete shadow observation at step " + str(i))
    data["fingerprints"] = fingerprints
    data["receipt_coverage"] = coverage
    return data, receipts

def main(root):
    results = []
    for level in range(2, 6):
        for off, on in (("A", "B"), ("C", "D")):
            a, b = (root / ("L%d" % level) / p for p in (off, on))
            x, _ = load(a, level, off)
            y, receipts = load(b, level, on)
            if x["input_sha256"] != y["input_sha256"]:
                raise ValueError("fixture mismatch")
            for u, v in zip(x["checkpoints"], y["checkpoints"]):
                label = u["label"]
                for key in ("label", "weight", "visible"):
                    if u[key] != v[key]:
                        raise ValueError("sequence mismatch")
                for key in ("object","mesh","modifier","topology","identities","corners",
                            "total_levels","sculpt_levels","active_layer","layers","build_sha256"):
                    if u["state"][key] != v["state"][key]:
                        raise ValueError("metadata mismatch: " + key)
                if x["fingerprints"][label] != y["fingerprints"][label]:
                    raise ValueError("cross-profile fingerprint mismatch: " + label)
                p, q = a / (label+".mrgeo"), b / (label+".mrgeo")
                metrics = compare(p, q)
                if digest(p) != digest(q):
                    raise ValueError("production surface mismatch: %s %s %s" % (level, off, label))
                results.append(dict(level=level, pair=off+on, label=label, metrics=metrics))
            (b / "shadow_receipts.json").write_text(json.dumps(receipts, indent=2), encoding="utf-8")
    (root / "shadow02_compare.json").write_text(json.dumps({
        "status": "SURFACE_BITWISE_PASS_NOT_CERTIFIED",
        "persistent_payload_gate": "PASS",
        "per_edit_receipt_gate": "PASS",
        "comparisons": results}, indent=2), encoding="utf-8")
    print("SHADOW02 surface comparisons:", len(results))

if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve())
