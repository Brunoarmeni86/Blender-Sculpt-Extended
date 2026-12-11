"""Replay the captured F22 raw bits through the standalone strict-FP32 probe."""
import argparse
import json
from pathlib import Path
import subprocess

from rc2_float_replay import audit_log

MODES = ("legacy", "fma_stack", "fma_all", "compensated")


def run(log, probe):
    inputs, samples = [], []

    def collect(sample, layers, _radius):
        order = [int(x["index"]) for x in layers]
        if order != sorted(set(order)) or sum(x["active"] == "1" for x in layers) != 1:
            raise ValueError("Invalid layer order/active owner")
        words = [str(len(layers))]
        for name in ("base", "limit", "tx", "ty", "tz"):
            words.extend(sample[name].split(","))
        for layer in layers:
            payload = layer["payload"]
            if layer["active"] == "1" and payload != sample["stage"]:
                raise ValueError("Active payload does not match staged bits")
            words.extend([layer["strength"], *payload.split(",")])
        inputs.append(" ".join(words))
        samples.append(sample)
        return {"row": len(inputs)-1}

    groups = audit_log(log, 8, assess_sample=collect)
    if not samples or any(g["untested"] for g in groups):
        raise ValueError("Missing or incomplete native trace")
    p = subprocess.run([str(probe.resolve())], input="\n".join(inputs)+"\n",
                       text=True, capture_output=True, check=True, timeout=120)
    lines = p.stdout.splitlines()
    if len(lines) != 4*len(samples):
        raise ValueError("Incomplete probe output")
    rows = []
    for i, sample in enumerate(samples):
        expected = [v for k in ("composed","displacement","reconstructed")
                    for v in sample[k].split(",")]
        target = sample["target"].split(",")
        result = {}
        for mode, line in zip(MODES, lines[i*4:i*4+4], strict=True):
            fields = line.split()
            if fields == ["REFUSED"]:
                result[mode] = {"valid": False, "target_exact": False}
                continue
            if len(fields) != 10 or fields[0] != "OK":
                raise ValueError("Invalid probe receipt")
            values = fields[1:]
            if any(len(x)!=8 or any(c not in "0123456789abcdef" for c in x) for x in values):
                raise ValueError("Invalid binary32 output")
            result[mode] = {"valid": True, "target_exact": values[6:] == target,
                            "native_exact": values == expected, "position": values[6:]}
        if not result["legacy"].get("native_exact") or result["legacy"]["target_exact"]:
            raise ValueError("Legacy path does not reproduce traced mismatch; no attribution")
        rows.append(result)
    for group in groups:
        for row in group["rows"]:
            row.update(rows[row.pop("row")])
        group["counts"] = {
            mode: {"exact": sum(r[mode]["target_exact"] for r in group["rows"]),
                   "refused": sum(not r[mode]["valid"] for r in group["rows"])}
            for mode in MODES}
    return {"trace":str(log), "samples":len(samples), "groups":groups,
            "diagnostic_only":True, "production_authority":False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", required=True, type=Path)
    parser.add_argument("--log", required=True, type=Path)
    args = parser.parse_args()
    print(json.dumps(run(args.log,args.probe),indent=2))


if __name__ == "__main__":
    main()
