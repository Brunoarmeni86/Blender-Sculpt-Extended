"""Offline T13 evidence validator, intentionally independent of process launch.

Consumes already-generated JSON reports. Does not launch Blender, PowerShell,
change environment variables, or make security/antivirus decisions.
"""
import json
from pathlib import Path
import re
import unittest

GRID_COUNT = 6144
SAMPLES = GRID_COUNT * 65 * 65
PERSISTENT = (
    "base_color_hash", "base_face_sets_hash", "retained_face_sets_hash",
    "retained_face_sets_grid_hashes", "retained_face_sets_present",
    "retained_face_sets_level", "retained_face_sets_samples",
    "retained_face_sets_categories", "layer_hash", "protection_hash",
)
EVALUATED = (
    "positions_hash", "colors_hash", "mask_hash", "face_sets_hash",
    "hidden_samples", "hidden", "sample_count", "level", "master_level",
)
HASH_FIELDS = (
    "base_color_hash", "base_face_sets_hash", "retained_face_sets_hash",
    "layer_hash", "protection_hash", "positions_hash", "colors_hash",
    "mask_hash", "face_sets_hash",
)
PHASES = ("save", "reopen_vs_before_save", "reopen_vs_after_save")
GROUPS = {"persistent_summaries": PERSISTENT, "evaluated_channels": EVALUATED}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def strict_json(path):
    def pairs(items):
        result = {}
        for key, value in items:
            require(key not in result, "duplicate JSON key: " + key)
            result[key] = value
        return result

    def invalid_constant(value):
        raise ValueError("nonfinite JSON constant: " + value)

    return json.loads(Path(path).read_text(encoding="utf-8-sig"),
                      object_pairs_hook=pairs, parse_constant=invalid_constant)


def uint64(value):
    return type(value) is int and 0 <= value < 2**64


def flag(value, expected):
    return type(value) in (bool, int) and value == expected


def validate_snapshot(data):
    require(type(data) is dict, "snapshot must be an object")
    required = set(PERSISTENT + EVALUATED + HASH_FIELDS + (
        "present", "retained_face_sets_categories_truncated",
        "retained_face_sets_invalid_ids", "shared_descriptor_rejected",
        "shared_owner_epoch", "shared_view_epoch", "shared_owner_exhausted",
        "shared_binding",
    ))
    require(required <= data.keys(), "missing snapshot keys: " +
            ", ".join(sorted(required - data.keys())))
    for key in HASH_FIELDS:
        require(uint64(data[key]), "invalid uint64 hash: " + key)
    for key, expected in (("level", 7), ("master_level", 7),
                          ("sample_count", SAMPLES)):
        require(type(data[key]) is int and data[key] == expected, "wrong " + key)
    require(type(data["present"]) is list and len(data["present"]) == GRID_COUNT,
            "wrong grid inventory length")
    hidden = data["hidden"]
    require(type(hidden) is list and type(data["hidden_samples"]) is int and
            len(hidden) == data["hidden_samples"] <= SAMPLES,
            "hidden inventory mismatch")
    require(flag(data["retained_face_sets_present"], True),
            "missing retained Face Sets after mixed sequence")
    require(type(data["retained_face_sets_level"]) is int and
            data["retained_face_sets_level"] == 7 and
            type(data["retained_face_sets_samples"]) is int and
            data["retained_face_sets_samples"] == SAMPLES,
            "invalid retained Face Set layout")
    hashes = data["retained_face_sets_grid_hashes"]
    require(type(hashes) is list and len(hashes) == GRID_COUNT and
            all(uint64(item) for item in hashes), "invalid retained grid hashes")
    require(type(data["retained_face_sets_categories"]) is list,
            "invalid retained category inventory")
    for key in ("retained_face_sets_categories_truncated",
                "retained_face_sets_invalid_ids", "shared_descriptor_rejected",
                "shared_owner_exhausted"):
        require(flag(data[key], False), "nonzero or invalid " + key)
    for key in ("shared_owner_epoch", "shared_view_epoch"):
        require(uint64(data[key]) and data[key] > 0, "invalid " + key)
    require(type(data["shared_binding"]) is int and data["shared_binding"] in (0, 1),
            "invalid shared binding")


def differences(a, b):
    return {group: [key for key in fields if a[key] != b[key]]
            for group, fields in GROUPS.items()}


def validate_roundtrip(before, saved, reopened, reported):
    """Return exact summary agreement, not native displacement acceptance."""
    for snapshot in (before, saved, reopened):
        validate_snapshot(snapshot)
    actual = {
        "save": differences(before, saved),
        "reopen_vs_before_save": differences(before, reopened),
        "reopen_vs_after_save": differences(saved, reopened),
    }
    require(type(reported) is dict and reported == actual,
            "reported differences disagree with independent recomputation")
    matches = not any(fields for phase in actual.values() for fields in phase.values())
    return {
        "summary_status": "MATCH" if matches else "MISMATCH",
        "differences": actual,
        "native_displacement_status": "NOT_VERIFIED",
        "numeric_surface_status": "NOT_VERIFIED",
        "reconstruction_route_status": "NOT_VERIFIED",
        "release_acceptance": False,
    }


def validate_provenance(expected, actual):
    """Expected hashes must come from an independently trusted manifest.

    Logical roles prevent confusing the original dense probe with T13 probe.
    Caller supplies actual hash values from a separate artifact inspection.
    """
    roles = {"binary", "fixture", "launcher", "dense_probe", "persistence_probe",
             "campaign_runner"}
    for record in (expected, actual):
        require(type(record) is dict and set(record) == roles,
                "missing or unexpected provenance role")
        require(all(type(value) is str and re.fullmatch(r"[0-9a-fA-F]{64}", value)
                    for value in record.values()), "invalid SHA256")
    changed = sorted(role for role in roles
                     if expected[role].lower() != actual[role].lower())
    return {"status": "MISMATCH" if changed else "MATCH", "changed_roles": changed}


class OfflineEvidenceTests(unittest.TestCase):
    def snapshot(self):
        data = dict.fromkeys(HASH_FIELDS, 1)
        data.update(level=7, master_level=7, sample_count=SAMPLES,
                    present=[1] * GRID_COUNT, hidden_samples=1, hidden=[0],
                    retained_face_sets_present=True, retained_face_sets_level=7,
                    retained_face_sets_samples=SAMPLES,
                    retained_face_sets_grid_hashes=[1] * GRID_COUNT,
                    retained_face_sets_categories=[1],
                    retained_face_sets_categories_truncated=False,
                    retained_face_sets_invalid_ids=0, shared_descriptor_rejected=0,
                    shared_owner_epoch=1, shared_view_epoch=1,
                    shared_owner_exhausted=False, shared_binding=0)
        return data

    def test_equal_not_release_acceptance(self):
        a = self.snapshot()
        result = validate_roundtrip(a, a, a, {p: differences(a, a) for p in PHASES})
        self.assertEqual(result["summary_status"], "MATCH")
        self.assertFalse(result["release_acceptance"])

    def test_geometry_drift(self):
        a, b = self.snapshot(), self.snapshot()
        b["positions_hash"] = 2
        report = {"save": differences(a, a), "reopen_vs_before_save": differences(a, b),
                  "reopen_vs_after_save": differences(a, b)}
        self.assertEqual(validate_roundtrip(a, a, b, report)["summary_status"], "MISMATCH")

    def test_forged_clean_report(self):
        a, b = self.snapshot(), self.snapshot()
        b["protection_hash"] = 2
        with self.assertRaises(ValueError):
            validate_roundtrip(a, a, b, {p: differences(a, a) for p in PHASES})

    def test_missing_field(self):
        a = self.snapshot()
        del a["mask_hash"]
        with self.assertRaises(ValueError):
            validate_snapshot(a)

    def test_wrong_grid_count(self):
        a = self.snapshot()
        a["present"].pop()
        with self.assertRaises(ValueError):
            validate_snapshot(a)

    def test_invalid_hash_type(self):
        a = self.snapshot()
        a["positions_hash"] = True
        with self.assertRaises(ValueError):
            validate_snapshot(a)

    def test_invalid_owner(self):
        a = self.snapshot()
        a["shared_view_epoch"] = 0
        with self.assertRaises(ValueError):
            validate_snapshot(a)

    def test_rejected_descriptor(self):
        a = self.snapshot()
        a["shared_descriptor_rejected"] = 1
        with self.assertRaises(ValueError):
            validate_snapshot(a)

    def test_hidden_mismatch(self):
        a = self.snapshot()
        a["hidden_samples"] = 2
        with self.assertRaises(ValueError):
            validate_snapshot(a)

    def test_probe_provenance(self):
        roles = ("binary", "fixture", "launcher", "dense_probe",
                 "persistence_probe", "campaign_runner")
        a = dict.fromkeys(roles, "a" * 64)
        b = dict(a, dense_probe="b" * 64)
        self.assertEqual(validate_provenance(a, b)["changed_roles"], ["dense_probe"])
        self.assertEqual(validate_provenance(a, a)["status"], "MATCH")
        del b["persistence_probe"]
        with self.assertRaises(ValueError):
            validate_provenance(a, b)

    def test_strict_json(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / "report.json"
            for bad in ('{"a":1,"a":2}', '{"a":NaN}'):
                p.write_text(bad, encoding="utf-8")
                with self.assertRaises(ValueError):
                    strict_json(p)


if __name__ == "__main__":
    unittest.main()
