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
    for key in ("native_available", "surface_read"):
        require(integer(record, key) == 1, "missing native evidence: " + key)
    require(integer(record, "recording") in (0, 1), "invalid legacy recording flag")
    require(integer(record, "pending_coords") in (0, 1), "invalid pending flag")
    if label == LABELS[0]:
        require(record["pending_coords"] == 0, "dirty baseline")
    for key in ("mask_dirty", "invalid"):
        require(integer(record, key) == 0, "dirty or invalid state: " + key)
    count = integer(record, "layers", 1)
    require(count == len(layers) and set(layers) == set(range(count)), "layer census mismatch")
    require(integer(record, "active") < count, "active index out of range")
    require(integer(record, "visible") == sum(x["visible"] for x in layers.values()),
            "visible census mismatch")
    hashes(record, BASE_HASHES)
    t = record["milliseconds"]
    require(type(t) in (int, float) and math.isfinite(t) and t >= 0, "invalid timing")

def parse(lines, labels=LABELS):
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
            require(label is None and len(receipts) < len(labels), "unexpected BEGIN")
            require(record == labels[len(receipts)], "unexpected snapshot order")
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
    require(label is None and tuple(receipts) == labels, "incomplete audit sequence")
    return receipts


def f32(value):
    require(type(value) in (int, float) and math.isfinite(value), "invalid scalar")
    return struct.pack("<f", value)

def bind(receipts, snapshots, labels=LABELS):
    """Bind native index receipts to persistent RNA UIDs; ordinary layers only."""
    require(set(receipts) == set(snapshots) == set(labels), "snapshot census mismatch")
    bound = {}
    reference = snapshots[labels[0]]
    stable = ("object", "mesh", "modifier", "topology", "identities", "corners",
              "total_levels", "sculpt_levels", "active_layer")
    for label in labels:
        state = snapshots[label]
        receipt = receipts[label]
        base = receipt["base"]
        for key in stable:
            require(state[key] == reference[key], "snapshot mismatch: " + key)
        require(state["layers"] == reference["layers"], "RNA layer metadata mismatch")
        for native, rna in (("object", "object"), ("modifier", "modifier"),
                            ("corners", "corners"), ("sculpt", "sculpt_levels"),
                            ("top", "total_levels"), ("active", "active_layer")):
            require(base[native] == state[rna], "native/RNA mismatch: " + native)
        require(len(state["layers"]) == base["layers"], "RNA layer census mismatch")
        by_uid = {}
        for index, layer in enumerate(state["layers"]):
            uid = layer["uid"]
            require(isinstance(uid, str) and uid.isdecimal() and int(uid) > 0,
                    "invalid persistent UID")
            require(uid not in by_uid, "duplicate persistent UID")
            require(type(layer["residual_stage_count"]) is int and
                    layer["residual_stage_count"] == 0, "corrected layer unsupported")
            native = receipt["layers"][index]
            require(native["name"] == layer["name"], "layer name mismatch")
            require(type(layer["visible"]) is bool and
                    native["visible"] == int(layer["visible"]), "layer visibility mismatch")
            require(f32(native["strength"]) == f32(layer["strength"]), "layer strength mismatch")
            by_uid[uid] = native
        active_uid = state["layers"][base["active"]]["uid"]
        require(by_uid[active_uid]["visible"] == 1, "active layer hidden")
        bound[label] = {"active_uid": active_uid, "layers": by_uid, "base": base}
    return bound


def compare_bound(bound):
    """Require isolation and restoration of ordinary native diagnostic hashes."""
    a, b, c, d = (bound[label] for label in LABELS)
    active = a["active_uid"]
    stable_base = ("metadata_hash", "mask_base_hash", "mask_master_hash",
                   "mask_live_hash", "visibility_base_hash", "visibility_master_hash",
                   "verts", "corners", "sculpt", "top", "recording")
    for state in (b, c, d):
        require(state["active_uid"] == active, "active UID changed")
        require(set(state["layers"]) == set(a["layers"]), "UID census changed")
        for key in stable_base:
            require(state["base"][key] == a["base"][key], "base mismatch: " + key)
        for uid, layer in state["layers"].items():
            old = a["layers"][uid]
            for key in ("index", "name", "level", "visible"):
                require(layer[key] == old[key], "native layer metadata changed: " + key)
            require(f32(layer["strength"]) == f32(old["strength"]), "native strength changed")
    def payload(state, uid):
        layer = state["layers"][uid]
        return layer["grids_hash"], layer["l0_hash"]
    for uid in a["layers"]:
        if uid != active:
            require(all(payload(s, uid) == payload(a, uid) for s in (b, c, d)),
                    "nonactive payload changed: " + uid)
    require(all(s["base"]["native_hash"] == a["base"]["native_hash"] and
                s["base"]["cage_hash"] == a["base"]["cage_hash"] for s in (b,c,d)),
            "native base changed")
    require(a["base"]["surface_hash"] != b["base"]["surface_hash"], "live signal absent")
    pending = any(s["base"]["pending_coords"] for s in (b,c,d))
    if not b["base"]["pending_coords"]:
        require(payload(a, active) != payload(b, active), "active payload signal absent")
    for before, after in ((a, c), (b, d)):
        for uid in before["layers"]:
            if not before["base"]["pending_coords"] and not after["base"]["pending_coords"]:
                require(payload(before, uid) == payload(after, uid), "payload restoration failed: " + uid)
        for key in ("native_hash", "native_words", "cage_hash", "surface_hash"):
            require(before["base"][key] == after["base"][key], "base restoration failed: " + key)
    return {"status": "LIVE_REVIEW_PENDING_MASTER" if pending else "PASS_DIAGNOSTIC_HASHES", "active_uid": active,
            "layer_count": len(a["layers"]), "corrected_lanes": "NOT_CERTIFIED",
            "bytewise_payload_equality": "NOT_CERTIFIED"}

G02_LABELS = ("S0_baseline", "S1_stroke", "P2_committed")

def compare_publication(bound):
    a,b,p = (bound[label] for label in G02_LABELS)
    active = a["active_uid"]
    require(p["base"]["pending_coords"] == 0, "publication remains pending")
    require(a["base"]["surface_hash"] != b["base"]["surface_hash"], "stroke signal absent")
    require(b["base"]["surface_hash"] == p["base"]["surface_hash"], "publication surface mismatch")
    stable = tuple(k for k in BASE_HASHES if k != "surface_hash")
    for s in (b,p):
        require(s["active_uid"] == active, "active UID changed")
        for key in stable:
            require(s["base"][key] == a["base"][key], "protected base changed: "+key)
        for uid, old in a["layers"].items():
            now = s["layers"][uid]
            for key in ("index","name","level","visible","strength"):
                require(now[key] == old[key], "layer metadata changed: "+key)
            if uid != active:
                require(all(now[k] == old[k] for k in ("grids_hash","l0_hash")), "nonactive payload changed")
    def payload(s):
        return tuple(s["layers"][active][k] for k in ("grids_hash","l0_hash"))
    require(payload(a) != payload(p), "persistent active payload signal absent")
    if not b["base"]["pending_coords"]:
        require(payload(b) == payload(p), "clean payload changed on explicit commit")
    return {"status":"PASS_DIAGNOSTIC_PUBLICATION", "pending_before":b["base"]["pending_coords"],
            "active_uid":active, "bytewise_payload_equality":"NOT_CERTIFIED",
            "corrected_lanes":"NOT_CERTIFIED"}
