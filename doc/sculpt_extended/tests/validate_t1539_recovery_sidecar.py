# SPDX-License-Identifier: GPL-2.0-or-later
"""Independent BSER0001 evidence reader. Never restores native data."""
import argparse
import json
import math
import struct
import tempfile
import unittest
from pathlib import Path

CAP = 64 * 1024 * 1024
MAX_FILE = 136 + 262144 * 8 + 2 * CAP
FIELDS = ("grid_count", "level", "area", "selected", "object_uid", "mesh_uid",
          "owner_epoch", "view_epoch", "window", "modifier_uid", "revision_before",
          "revision_acquired", "coarse_digest", "settings_digest", "proof_flags")


def digest(data, h=14695981039346656037):
    for b in data:
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def validate(path):
    path = Path(path)
    size = path.stat().st_size
    if not 136 <= size <= MAX_FILE:
        raise ValueError("file bounds")
    with path.open("rb") as f:
        header = f.read(128)
        if len(header) != 128 or header[:8] != b"BSER0001":
            raise ValueError("header")
        h = digest(header)
        m = dict(zip(FIELDS, struct.unpack("<15Q", header[8:])))
        g, l, a, n = (m[k] for k in FIELDS[:4])
        if not (1 <= g <= 262144 and 1 <= l <= 13 and a == ((1 << (l-1))+1)**2
                and 1 <= n <= g and n*a*12 <= CAP):
            raise ValueError("layout")
        if not all(m[k] for k in ("mesh_uid", "owner_epoch", "view_epoch", "window", "modifier_uid")):
            raise ValueError("identity")
        if not (m["revision_before"] < 2**63-1 and
                m["revision_acquired"] == m["revision_before"]+1):
            raise ValueError("revision")
        if m["proof_flags"] not in (0, 3):
            raise ValueError("unknown provenance")
        if m["proof_flags"] == 0 and (m["coarse_digest"] or m["settings_digest"]):
            raise ValueError("inconsistent provenance")
        if size != 136 + n*8 + n*a*24:
            raise ValueError("size mismatch")
        data = f.read(n*8)
        h = digest(data, h)
        ids = struct.unpack(f"<{n}Q", data)
        if len(set(ids)) != n or any(i >= g for i in ids):
            raise ValueError("grid ids")
        # Streaming validation, no full snapshot allocation.
        for _ in range(2):
            remaining = n*a*12
            while remaining:
                chunk = f.read(min(remaining, 65536))
                if not chunk or len(chunk)%4:
                    raise ValueError("truncated samples")
                if any(not math.isfinite(v[0]) for v in struct.iter_unpack("<f", chunk)):
                    raise ValueError("nonfinite")
                h = digest(chunk, h)
                remaining -= len(chunk)
        if f.read(8) != struct.pack("<Q", h) or f.read(1):
            raise ValueError("checksum/footer")
    # Independent byte comparison of selected original/candidate arrays;
    # preserves signed zero distinctions. No native restore authorization.
    changed = 0
    with path.open("rb") as old, path.open("rb") as new:
        old.seek(128+n*8)
        new.seek(128+n*8+n*a*12)
        remaining = n*a*12
        while remaining:
            k=min(remaining,65536)
            a_bytes,b_bytes=old.read(k),new.read(k)
            if len(a_bytes)!=k or len(b_bytes)!=k:
                raise ValueError("truncated comparison")
            changed += sum(x!=y for x,y in zip(a_bytes,b_bytes))
            remaining-=k
    return dict(m, payload_bytes=n*a*24, changed_bytes=changed,
                checksum=f"{h:016x}", production_authority=False,
                recovery_authorized=False)


class Tests(unittest.TestCase):
    def test_roundtrip_and_negative(self):
        meta = [3,1,4,2,1,2,3,4,5,6,7,8,9,10,3]
        body = b"BSER0001" + struct.pack("<15Q", *meta) + struct.pack("<2Q",2,0) + bytes(192)
        def seal(b):
            return b+struct.pack("<Q",digest(b))
        with tempfile.TemporaryDirectory() as d:
            p = Path(d)/"evidence.bser"
            p.write_bytes(seal(body))
            self.assertEqual(validate(p)["payload_bytes"],192)
            invalid = [seal(body)[:-1], seal(body)+b"x",
                       seal(body[:128]+struct.pack("<2Q",2,2)+body[144:]),
                       seal(body[:144]+struct.pack("<f",float("nan"))+body[148:]),
                       seal(body[:16]+struct.pack("<Q",2)+body[24:]),
                       seal(body)[:-9]+b"x"+seal(body)[-8:]]
            for sample in invalid:
                p.write_bytes(sample)
                with self.assertRaises(ValueError):
                    validate(p)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path", nargs="?")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        unittest.main(argv=[__file__])
    elif args.path:
        print(json.dumps(validate(args.path), indent=2))
    else:
        parser.error("path or --self-test required")
