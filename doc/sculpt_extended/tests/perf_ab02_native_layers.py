"""Strict BUILD08 native layer receipt parser (diagnostic hashes, not byte equality)."""
import json
import math
import re
import struct

LABELS = ("S0_baseline", "S1_stroke", "S2_undo", "S3_redo")
BEGIN = "[MULTIRES_AUDIT_BEGIN]"
LAYER = "[MULTIRES_LAYER_AUDIT]"
BASE = "[MULTIRES_BASE_AUDIT]"
HASH = re.compile(r"[0-9a-f]{16}")
BASE_HASHES = ("native_hash", "cage_hash", "metadata_hash", "mask_base_hash",
               "mask_master_hash", "mask_live_hash", "visibility_base_hash",
               "visibility_master_hash", "surface_hash")

def require(ok, message):
    if not ok:
        raise ValueError(message)

def unique_object(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, "duplicate JSON key: " + key)
        result[key] = value
    return result

def decode(raw):
    def reject(value):
        raise ValueError("nonfinite JSON: " + value)
    return json.loads(raw, object_pairs_hook=unique_object, parse_constant=reject)

def integer(record, key, minimum=0):
    value = record[key]
    require(type(value) is int and value >= minimum, "invalid integer: " + key)
    return value

def hashes(record, keys):
    for key in keys:
        require(isinstance(record[key], str) and HASH.fullmatch(record[key]),
                "invalid hash: " + key)

def validate_layer(record):
    require(type(record) is dict, "layer must be object")
    integer(record, "index")
    integer(record, "level")
    require(integer(record, "visible") in (0, 1), "invalid visibility")
    require(integer(record, "payload_read") == 1, "payload not read")
    require(integer(record, "invalid") == 0, "invalid layer payload")
    require(isinstance(record["name"], str), "invalid name")
    strength = record["strength"]
    require(type(strength) in (int, float) and math.isfinite(strength), "invalid strength")
    hashes(record, ("grids_hash", "l0_hash"))

def validate_base(record, label, layers):
    require(type(record) is dict and record["label"] == label, "base label mismatch")
    for key in ("object", "modifier"):
        require(isinstance(record[key], str) and record[key], "invalid " + key)
    for key in ("sculpt", "top", "verts", "corners", "native_words"):
        integer(record, key)
    require(record["sculpt"] <= record["top"], "invalid level extent")
    for key in ("native_available", "surface_read", "recording"):
        require(integer(record, key) == 1, "missing native evidence: " + key)
    for key in ("pending_coords", "mask_dirty", "invalid"):
        require(integer(record, key) == 0, "dirty or invalid state: " + key)
    count = integer(record, "layers", 1)
    require(count == len(layers) and set(layers) == set(range(count)), "layer census mismatch")
    require(integer(record, "active") < count, "active index out of range")
    require(integer(record, "visible") == sum(x["visible"] for x in layers.values()),
            "visible census mismatch")
    hashes(record, BASE_HASHES)
    t = record["milliseconds"]
    require(type(t) in (int, float) and math.isfinite(t) and t >= 0, "invalid timing")

def parse(lines):
    receipts = {}
    label = None
    layers = {}
    for number, line in enumerate(lines, 1):
        line = line.strip()
        markers = [m for m in (BEGIN, LAYER, BASE) if m in line]
        if not markers:
            continue
        require(len(markers) == 1 and line.startswith(markers[0] + " "),
                "ambiguous audit marker at line " + str(number))
        marker = markers[0]
        record = decode(line[len(marker):].strip())
        if marker == BEGIN:
            require(label is None and len(receipts) < len(LABELS), "unexpected BEGIN")
            require(record == LABELS[len(receipts)], "unexpected snapshot order")
            label, layers = record, {}
        elif marker == LAYER:
            require(label is not None, "orphan layer")
            validate_layer(record)
            index = record["index"]
            require(index not in layers, "duplicate layer index")
            layers[index] = record
        else:
            require(label is not None, "orphan base")
            validate_base(record, label, layers)
            receipts[label] = {"base": record, "layers": layers}
            label = None
    require(label is None and tuple(receipts) == LABELS, "incomplete audit sequence")
    return receipts
