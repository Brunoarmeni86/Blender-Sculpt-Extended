"""Strict comparison of native PERF01 audit snapshots; diagnostic only."""
import json

CHANNELS = ("native_hash", "cage_hash", "mask_base_hash", "mask_master_hash",
            "visibility_base_hash", "visibility_master_hash")
def snapshots(lines):
    result = {}
    pending = None
    for line in lines:
        if line.startswith("[MULTIRES_AUDIT_BEGIN] "):
            if pending is not None:
                raise ValueError("unfinished snapshot")
            pending = (json.loads(line.split("] ", 1)[1]), [])
        elif line.startswith("[MULTIRES_LAYER_AUDIT] "):
            if pending is None:
                raise ValueError("unbound layer")
            pending[1].append(json.loads(line.split("] ", 1)[1]))
        elif line.startswith("[MULTIRES_BASE_AUDIT] "):
            row = json.loads(line.split("] ", 1)[1])
            label = row["label"]
            if pending is None or pending[0] != label or label in result:
                raise ValueError("invalid snapshot boundary")
            layers = pending[1]
            if row["invalid"] != 0 or len(layers) != row["layers"]:
                raise ValueError("invalid snapshot")
            if [x["index"] for x in layers] != list(range(len(layers))):
                raise ValueError("invalid layer order")
            if any(x["invalid"] != 0 or x["payload_read"] != 1 for x in layers):
                raise ValueError("invalid layer payload")
            result[label] = {"base": {k: row[k] for k in CHANNELS}, "layers": layers}
            pending = None
    if pending is not None or not result:
        raise ValueError("missing or incomplete snapshots")
    return result

def compare(off, on, expected_labels):
    try:
        a, b = snapshots(off), snapshots(on)
        if not expected_labels or list(a) != list(expected_labels) or list(b) != list(expected_labels):
            raise ValueError("unexpected snapshot sequence")
        differences = [k for k in a if a[k] != b[k]]
        return {"status": "MISMATCH" if differences else "HASH_PARITY",
                "differences": differences, "qualification": False}
    except (ValueError, KeyError, TypeError) as exc:
        return {"status": "INCOMPLETE", "reason": str(exc), "qualification": False}
