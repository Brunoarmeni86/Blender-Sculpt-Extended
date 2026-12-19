"""Parse native AUDIT03 receipts; ordinary displacement coverage only."""
import json
from pathlib import Path

BASE_KEYS = ("native_hash","native_words","cage_hash","mask_base_hash",
             "mask_master_hash","visibility_base_hash","visibility_master_hash")
LAYER_KEYS = ("index","name","level","grids_hash","l0_hash")

def parse(path):
    raw = Path(path).read_bytes()
    encoding = "utf-16" if raw.startswith((b"\xff\xfe",b"\xfe\xff")) else "utf-8-sig"
    result = {}
    pending = None
    layers = []
    for line in raw.decode(encoding).splitlines():
        if line.startswith("[MULTIRES_AUDIT_BEGIN] "):
            if pending is not None:
                raise ValueError("unfinished audit")
            pending = json.loads(line.split("] ",1)[1])
            layers = []
        elif line.startswith("[MULTIRES_LAYER_AUDIT] "):
            if pending is None:
                raise ValueError("orphan layer receipt")
            item = json.loads(line.split("] ",1)[1])
            if item["index"] != len(layers) or item["invalid"] != 0 or item["payload_read"] != 1:
                raise ValueError("invalid layer receipt")
            layers.append({k:item[k] for k in LAYER_KEYS})
        elif line.startswith("[MULTIRES_BASE_AUDIT] "):
            b = json.loads(line.split("] ",1)[1])
            if (pending is None or b["label"] != pending or pending in result
                or b["invalid"] != 0 or b["layers"] != len(layers)
                or b["native_available"] != 1 or b["surface_read"] != 1
                or b["pending_coords"] != 0 or b["mask_dirty"] != 0):
                raise ValueError("invalid base receipt")
            result[pending] = dict(base={k:b[k] for k in BASE_KEYS},layers=layers,
                                   metadata=b["metadata_hash"],surface=b["surface_hash"])
            pending = None
    if pending is not None or not result:
        raise ValueError("missing or incomplete audit")
    return result

def require_equal(receipts, labels, metadata=False):
    if not labels:
        raise ValueError("no requested labels")
    first = receipts[labels[0]]
    for label in labels[1:]:
        other = receipts[label]
        for key in ("base","layers") + (("metadata",) if metadata else ()):
            if first[key] != other[key]:
                raise ValueError("fingerprint mismatch: "+label+" "+key)
