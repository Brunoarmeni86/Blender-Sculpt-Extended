# SPDX-License-Identifier: GPL-2.0-or-later
"""R3/R4 test-only detached master reconstruction. Never reads/writes a .blend."""
import argparse
import hashlib
import json
import struct
import tempfile
import unittest
from pathlib import Path
import numpy as np
from validate_t1539_recovery_sidecar import validate, digest


def replay(evidence, before, rolled_back, control_before, control_after, output):
    evidence, before, rolled_back, control_before, control_after, output = map(
        Path,(evidence,before,rolled_back,control_before,control_after,output))
    m = validate(evidence)
    g, l, a, n = (m[k] for k in ("grid_count","level","area","selected"))
    if m["proof_flags"] != 3 or m["changed_bytes"] == 0:
        raise ValueError("missing provenance or ineffective candidate")
    header = b"MDMSTR01"+struct.pack("<3Q",l,g,a)
    stride = a*12
    size = 32+g*stride
    if size > 32+512*1024*1024:
        raise ValueError("master budget")
    # Every reference must have the same exact layout. A detached replay is
    # allowed only for explicitly provided independent master captures.
    for p in (before,rolled_back,control_before,control_after):
        if p.stat().st_size != size:
            raise ValueError("master size")
        with p.open("rb") as f:
            if f.read(32) != header:
                raise ValueError("master layout")
    with evidence.open("rb") as f:
        f.seek(128)
        ids=struct.unpack(f"<{n}Q",f.read(n*8))
    index={grid:i for i,grid in enumerate(ids)}
    old_base=128+n*8
    new_base=old_base+n*stride
    h=hashlib.sha256(header)
    original_h=hashlib.sha256(header)
    selected_changed=0
    # First pass validates all masters and builds an independent expected
    # digest. No output exists on any validation failure.
    def walk(write=None):
        nonlocal selected_changed
        with before.open("rb") as orig, rolled_back.open("rb") as restored, \
             control_before.open("rb") as cb, control_after.open("rb") as ca, \
             evidence.open("rb") as ev:
            for f in (orig,restored,cb,ca):
                if f.read(32)!=header: raise ValueError("changed master header")
            for grid in range(g):
                for offset in range(0,stride,65536):
                    k=min(65536,stride-offset)
                    a_bytes,r,b,c=(f.read(k) for f in (orig,restored,cb,ca))
                    if any(len(x)!=k for x in (a_bytes,r,b,c)):
                        raise ValueError("truncated master")
                    if a_bytes!=r or a_bytes!=b:
                        raise ValueError("rollback or starting master mismatch")
                    if not np.isfinite(np.frombuffer(a_bytes,dtype="<f4")).all():
                        raise ValueError("nonfinite master")
                    if grid in index:
                        i=index[grid]
                        ev.seek(old_base+i*stride+offset)
                        if ev.read(k)!=a_bytes:
                            raise ValueError("evidence original mismatch")
                        ev.seek(new_base+i*stride+offset)
                        candidate=ev.read(k)
                        if len(candidate)!=k: raise ValueError("truncated evidence")
                    else:
                        candidate=a_bytes
                    if candidate!=c:
                        raise ValueError("candidate/control mismatch (including excluded grids)")
                    if write is None:
                        h.update(candidate);original_h.update(a_bytes)
                        selected_changed+=sum(x!=y for x,y in zip(a_bytes,candidate)) if grid in index else 0
                    else:
                        write.write(candidate)
            if any(f.read(1) for f in (orig,restored,cb,ca)):
                raise ValueError("trailing bytes")
    walk()
    if selected_changed != m["changed_bytes"]:
        raise ValueError("ineffective or changed evidence")
    # R4 prototype: publish ONLY an independently validated detached file.
    # No native owner replacement, no quarantine unlock. New directory only.
    output.mkdir(exist_ok=False)
    part=output/"candidate.mdm.part"
    with part.open("xb") as f:
        f.write(header)
        walk(f)
    verify=hashlib.sha256()
    with part.open("rb") as f:
        for chunk in iter(lambda:f.read(1024*1024),b""): verify.update(chunk)
    if verify.digest()!=h.digest() or part.stat().st_size!=size:
        raise ValueError("detached readback mismatch")
    part.rename(output/"candidate.mdm")
    return {"result":"PASS_DETACHED_REPLAY","master_bytes":size,
            "original_sha256":original_h.hexdigest(),"candidate_sha256":h.hexdigest(),
            "selected_grids":n,"changed_bytes":selected_changed,
            "exact_rollback":True,"exact_independent_control":True,
            "native_owner_replaced":False,"recovery_authorized":False,
            "production_authority":False}


class Tests(unittest.TestCase):
    def test_exact_and_reject(self):
        with tempfile.TemporaryDirectory() as d:
            root=Path(d)
            header=b"MDMSTR01"+struct.pack("<3Q",1,3,4)
            old=[struct.pack("<12f",*([float(g)]*12)) for g in range(3)]
            new=old.copy()
            new[2]=struct.pack("<12f",*([8.0]*12))
            new[0]=struct.pack("<12f",*([9.0]*12))
            meta=[3,1,4,2,1,2,3,4,5,6,7,8,9,10,3]
            body=(b"BSER0001"+struct.pack("<15Q",*meta)+struct.pack("<2Q",2,0)
                  +old[2]+old[0]+new[2]+new[0])
            ev=root/"evidence.bser";ev.write_bytes(body+struct.pack("<Q",digest(body)))
            paths=[root/name for name in ("before","restored","control_before","control_after")]
            for p in paths[:3]:p.write_bytes(header+b"".join(old))
            paths[3].write_bytes(header+b"".join(new))
            out=root/"out"
            result=replay(ev,*paths,out)
            self.assertTrue(result["exact_independent_control"])
            self.assertEqual((out/"candidate.mdm").read_bytes(),paths[3].read_bytes())
            with self.assertRaises(FileExistsError):replay(ev,*paths,out)
            for i in range(4):
                p=paths[i];prior=p.read_bytes()
                # Alter the excluded grid in each independent source.
                corrupt=bytearray(prior);corrupt[32+48]^=1;p.write_bytes(corrupt)
                target=root/f"bad-{i}"
                with self.assertRaises(ValueError):replay(ev,*paths,target)
                self.assertFalse(target.exists())
                p.write_bytes(prior)
            # Forged but internally consistent checksum: reject wrong originals.
            wrong=bytearray(body);wrong[144]^=1
            ev.write_bytes(wrong+struct.pack("<Q",digest(wrong)))
            with self.assertRaises(ValueError):replay(ev,*paths,root/"bad-evidence")


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test",action="store_true")
    parser.add_argument("paths",nargs="*")
    args=parser.parse_args()
    if args.self_test:
        unittest.main(argv=[__file__])
    elif len(args.paths)==6:
        print(json.dumps(replay(*args.paths),indent=2))
    else:parser.error("six paths required: evidence before rollback control-before control-after output")
