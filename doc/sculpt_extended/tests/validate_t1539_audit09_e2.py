# SPDX-License-Identifier: GPL-2.0-or-later
"""Strict evidence gate for the isolated E2 writer-refusal fixture.
Native fingerprints are diagnostic hashes, not a byte-level recovery oracle.
Missing, malformed, duplicate or unexercised records fail closed.
"""
import argparse
import copy
import json
from pathlib import Path
import re
import sys
import unittest

CASES = ("weight", "visibility", "level", "delete")
MASK_LABELS = ("e2_mask_before", "e2_mask_after")
LABELS = ("e2_clean", "e2_dirty") + tuple("e2_refused_"+s for s in CASES) + ("e2_retry",)
FIELDS = ("object", "modifier", "sculpt", "top", "verts", "corners", "native_available",
          "active", "recording", "layers", "visible", "pending_coords", "native_hash",
          "native_words", "cage_hash", "metadata_hash", "mask_base_hash",
          "mask_master_hash", "mask_live_hash", "mask_dirty", "visibility_base_hash",
          "visibility_master_hash", "surface_read", "surface_hash", "invalid")
HASHES = tuple(k for k in FIELDS if k.endswith("_hash"))
LAYER_FIELDS = ("index", "name", "level", "visible", "strength", "payload_read",
                "grids_hash", "l0_hash", "invalid")


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def validate(log, capture, expected_build):
    require(capture.get("result") == "CAPTURED" and
            capture.get("cases") == list(CASES) and capture.get("build_hash") == expected_build
            and capture.get("production_authority") is False
            and all(capture.get(k) is True for k in
                    ("metadata_unchanged", "view_unchanged", "retry_surface_unchanged")),
            "Missing fixture identity or assertions")
    records, layers, epochs = {}, {}, {}
    current = None
    for line in log.splitlines():
        if line.startswith("[MULTIRES_AUDIT_BEGIN] "):
            require(current is None, "Nested or incomplete audit")
            current = json.loads(line.split("] ",1)[1])
            require(isinstance(current,str), "Malformed label")
            layers.setdefault(current, [])
        elif line.startswith("[MULTIRES_LAYER_AUDIT] "):
            require(current is not None, "Orphan layer record")
            layers[current].append(json.loads(line.split("] ",1)[1]))
        elif line.startswith("[MULTIRES_BASE_AUDIT] "):
            record = json.loads(line.split("] ",1)[1])
            require(current is not None and record.get("label") == current
                    and current not in records, "Missing, duplicate or mismatched fingerprint")
            records[current] = record
            current = None
        elif line.startswith("[T1539_MASTER_WRITE_GENERATIONS] "):
            row = json.loads(line.split("] ",1)[1])
            label = row.get("label")
            require(isinstance(label,str) and label in records and label not in epochs,
                    "Orphan or duplicate master generation")
            require(set(row) == {"label","grid_mask","base_mask","layout","displacement","layer_payload",
                                     "colors","face_sets","visibility","authority"}
                    and all(type(row[k]) is int and 0 <= row[k] < 2**64-1
                            for k in ("grid_mask","base_mask","layout","displacement","layer_payload",
                                      "colors","face_sets","visibility","authority"))
                    and row["authority"] == 0, "Invalid generation record")
            epochs[label] = tuple(row[k] for k in ("grid_mask","base_mask","layout","displacement","layer_payload",
                                                  "colors","face_sets","visibility"))
    require(current is None, "Incomplete final record")
    for label in MASK_LABELS + LABELS:
        require(label in epochs and label in records, "Missing generation evidence: "+label)
    a,b=(records[k] for k in MASK_LABELS)
    ea,eb=(epochs[k] for k in MASK_LABELS)
    require(a.get("mask_master_hash") != b.get("mask_master_hash") and
            a.get("mask_live_hash") != b.get("mask_live_hash") and
            b.get("mask_dirty") == 0 and a.get("invalid") == b.get("invalid") == 0 and
            a.get("native_hash") == b.get("native_hash") and
            a.get("surface_hash") == b.get("surface_hash") and
            eb[0] > ea[0] and eb[1:] == ea[1:],
            "No isolated committed native mask write with epoch advance")
    for label in LABELS:
        require(label in records, "Missing " + label)
        a = records[label]
        require(all(k in a for k in FIELDS), "Incomplete " + label)
        require(all(isinstance(a[k],str) and re.fullmatch(r"[0-9a-f]{16}",a[k])
                    for k in HASHES), "Malformed hash " + label)
        require(all(type(a[k]) is int for k in FIELDS
                    if k not in HASHES and k not in ("object","modifier")),
                "Malformed native counts")
        require(a["sculpt"] == a["top"] == 7 and a["corners"] == 6144 and
                a["native_available"] == 1 and a["surface_read"] == 1
                and a["layers"] == a["visible"] == 1 and a["invalid"] == 0,
                "Invalid native fixture " + label)
        layer = layers[label]
        require(len(layer)==1 and all(k in layer[0] for k in LAYER_FIELDS)
                and layer[0]["payload_read"]==1 and layer[0]["invalid"]==0,
                "Missing layer payload evidence " + label)
    clean,dirty,retry=(records[k] for k in ("e2_clean","e2_dirty","e2_retry"))
    require(clean["pending_coords"]==0 and dirty["pending_coords"]==1
            and retry["pending_coords"]==0 and dirty["recording"]==1
            and clean["surface_hash"]!=dirty["surface_hash"]
            and clean["native_hash"]==dirty["native_hash"],
            "Fixture did not exercise unpublished geometry")
    for case in CASES:
        begin="AUDIT09_E2_BEGIN "+case
        end="AUDIT09_E2_END "+case
        require(log.count(begin)==log.count(end)==1,"Missing or duplicate refusal interval")
        start=log.index(begin);stop=log.index(end)
        require(start<stop and "[AUDIT04_FLUSH_REFUSAL] pending_retained=1 before_sync=1 authority=0"
                in log[start:stop],"Native fault was not reached: "+case)
        label="e2_refused_"+case
        require(all(records[label][k]==dirty[k] for k in FIELDS) and
                layers[label]==layers["e2_dirty"] and
                epochs[label]==epochs["e2_dirty"],"Refusal mutated state: "+case)
    require(retry["surface_hash"]==dirty["surface_hash"] and
            retry["native_hash"]==dirty["native_hash"] and
            layers["e2_retry"][0]["grids_hash"]!=layers["e2_dirty"][0]["grids_hash"],
            "Retry did not preserve surface and publish layer data")
    require(epochs["e2_retry"][:4]==epochs["e2_dirty"][:4] and
            epochs["e2_retry"][4]>epochs["e2_dirty"][4] and
            epochs["e2_retry"][5:]==epochs["e2_dirty"][5:],
            "Layer retry did not isolate and advance layer payload epoch")
    require(log.count("AUDIT09_E2_CAPTURE_COMPLETE")==1,"Missing completion")
    return {"result":"PASS_E2_REFUSAL_DIAGNOSTIC","cases":list(CASES),
            "build_hash":expected_build,"production_authority":False,
            "mask_write_epoch_advanced":True,"refused_epochs_unchanged":True}


class Tests(unittest.TestCase):
    def fixture(self):
        cap=dict(result="CAPTURED",cases=list(CASES),build_hash="abcdef123",
                 production_authority=False,metadata_unchanged=True,view_unchanged=True,
                 retry_surface_unchanged=True)
        a={k:0 for k in FIELDS}
        a.update({k:"a"*16 for k in HASHES})
        a.update(object="Mesh",modifier="Multires",sculpt=7,top=7,corners=6144,
                 native_available=1,surface_read=1,layers=1,visible=1,recording=1)
        lines=[]
        for label in MASK_LABELS + LABELS:
            b=dict(a,label=label)
            if label!="e2_clean":b["surface_hash"]="b"*16
            b["pending_coords"]=int(label not in ("e2_clean","e2_retry",*MASK_LABELS))
            if label in MASK_LABELS:
                b["surface_hash"]="a"*16
                if label == "e2_mask_after":
                    b["mask_master_hash"]=b["mask_live_hash"]="b"*16
            case=label.removeprefix("e2_refused_") if label.startswith("e2_refused_") else None
            if case:
                lines+=["AUDIT09_E2_BEGIN "+case,
                        "[AUDIT04_FLUSH_REFUSAL] pending_retained=1 before_sync=1 authority=0"]
            layer=dict(index=0,name="Layer",level=7,visible=1,strength=1.0,payload_read=1,
                       grids_hash="c"*16 if label=="e2_retry" else "d"*16,l0_hash="e"*16,invalid=0)
            lines+=["[MULTIRES_AUDIT_BEGIN] "+json.dumps(label),
                    "[MULTIRES_LAYER_AUDIT] "+json.dumps(layer),
                    "[MULTIRES_BASE_AUDIT] "+json.dumps(b),
                    "[T1539_MASTER_WRITE_GENERATIONS] "+json.dumps(dict(
                        label=label,grid_mask=1 if label=="e2_mask_before" else 2,
                        base_mask=0,layout=0,displacement=0,
                        layer_payload=3 if label=="e2_retry" else 0,
                        colors=0,face_sets=0,visibility=0,authority=0))]
            if case:lines+=["AUDIT09_E2_END "+case]
        lines+=["AUDIT09_E2_CAPTURE_COMPLETE"]
        return "\n".join(lines),cap

    def test_pass(self):
        log,cap=self.fixture()
        self.assertEqual(validate(log,cap,cap["build_hash"])["result"],"PASS_E2_REFUSAL_DIAGNOSTIC")

    def test_missing_duplicate_and_unexercised(self):
        log,cap=self.fixture()
        for bad in (log.replace("AUDIT09_E2_END weight",""),
                    log.replace("AUDIT09_E2_END delete",""),
                    log.replace("pending_retained=1","pending_retained=0"),
                    log+"\nAUDIT09_E2_CAPTURE_COMPLETE",
                    log.replace('"pending_coords": 1','"pending_coords": 0'),
                    log.replace('[MULTIRES_BASE_AUDIT]','[BROKEN] ',1),
                    log.replace('[T1539_MASTER_WRITE_GENERATIONS]','[BROKEN] ',1),
                    log.replace('"grid_mask": 1','"grid_mask": 2')):
            with self.assertRaises((ValueError,TypeError,KeyError)):validate(bad,cap,cap["build_hash"])

    def test_mutated_refusal_and_identity(self):
        log,cap=self.fixture()
        # Change a single native record, not all references.
        lines=log.splitlines()
        for i,line in enumerate(lines):
            if line.startswith("[MULTIRES_BASE_AUDIT] ") and '"e2_refused_level"' in line:
                a=json.loads(line.split("] ",1)[1]);a["surface_hash"]="f"*16
                lines[i]="[MULTIRES_BASE_AUDIT] "+json.dumps(a)
        with self.assertRaises(ValueError):validate("\n".join(lines),cap,cap["build_hash"])
        other=copy.deepcopy(cap);other["production_authority"]=True
        with self.assertRaises(ValueError):validate(log,other,cap["build_hash"])


if __name__=="__main__":
    parser=argparse.ArgumentParser()
    parser.add_argument("--self-test",action="store_true")
    parser.add_argument("--log",type=Path)
    parser.add_argument("--capture",type=Path)
    parser.add_argument("--build")
    parser.add_argument("--output",type=Path)
    args=parser.parse_args(sys.argv[sys.argv.index('--')+1:] if '--' in sys.argv else None)
    if args.self_test:
        unittest.main(argv=[__file__])
    else:
        result=validate(args.log.read_text(encoding="utf-8",errors="strict"),
                        json.loads(args.capture.read_text(encoding="utf-8")),args.build)
        args.output.write_text(json.dumps(result,indent=2),encoding="utf-8")
        print(result["result"])
