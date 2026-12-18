"""Strict comparison of native PERF01 audit snapshots; diagnostic only."""
import json, re, math

CHANNELS = ("native_hash", "cage_hash", "mask_base_hash", "mask_master_hash",
            "visibility_base_hash", "visibility_master_hash", "metadata_hash", "mask_live_hash", "surface_hash")

def valid_hash(value):
    return isinstance(value,str) and re.fullmatch(r"[0-9a-f]{16}",value) is not None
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
            if row["surface_read"] != 1 or row["native_available"] != 1:
                raise ValueError("native surface unavailable")
            if not all(valid_hash(row[k]) for k in CHANNELS):
                raise ValueError("invalid base hash")
            for layer in layers:
                if not all(valid_hash(layer[k]) for k in ("grids_hash","l0_hash")):
                    raise ValueError("invalid layer hash")
                if not isinstance(layer["strength"],(int,float)) or not math.isfinite(layer["strength"]):
                    raise ValueError("invalid layer strength")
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
