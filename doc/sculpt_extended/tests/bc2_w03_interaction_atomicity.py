"""Independent comparison of native atomicity snapshot receipts.

No RNA-derived pointer or absent digest qualifies a native invariant.
"""
import re

DOMAINS = ("high", "axis", "low", "other_layers", "mask", "hidden",
           "face_sets", "dirty_journal", "active_layer", "base_displacement")
_SHA = re.compile(r"[0-9a-f]{64}")

def compare_snapshots(before, after):
    """Compare failed-operation snapshots; missing evidence is never PASS."""
    violations, missing = [], []
    for key in ("schema", "source_pin", "transaction_id", "pid"):
        a, b = before.get(key), after.get(key)
        if a is None or b is None:
            missing.append(key)
        elif a != b:
            violations.append(key)
    if before.get("schema") != "bc2-native-atomicity-v1":
        missing.append("native_schema")
    if before.get("phase") != "BEFORE" or after.get("phase") != "AFTER":
        missing.append("phase")
    if after.get("outcome") != "FAILURE":
        missing.append("failure_outcome")
    for domain in DOMAINS:
        a = before.get("digests", {}).get(domain)
        b = after.get("digests", {}).get(domain)
        if not all(isinstance(v, str) and _SHA.fullmatch(v) for v in (a, b)):
            missing.append(domain)
        elif a != b:
            violations.append(domain)
    # Digest equality does not establish allocator ownership or native provenance.
    return {"status": "FAIL" if violations else "REVIEW_REQUIRED",
            "violations": violations, "missing": missing,
            "digest_parity": not violations and not missing,
            "native_ownership_verified": False,
            "release_qualified": False}
