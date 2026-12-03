#!/usr/bin/env python3
"""AUDIT03 exact sampled CCG comparisons. No tolerance implies release authority."""
import argparse
import json
import math
import re
import struct
import sys
import tempfile
import unittest
from pathlib import Path
import numpy as np

MAGIC=b"MRGEO03\0"
HEADER=40
BUDGET=512*1024*1024

def require(ok, msg):
    if not ok:
        raise ValueError(msg)

def load_surface(path):
    with path.open("rb") as f:
        header=f.read(HEADER)
    require(len(header)==HEADER and header[:8]==MAGIC, "invalid header: "+str(path))
    level,grids,area,count=struct.unpack("<4Q",header[8:])
    side=math.isqrt(area)
    require(1<=level<=13 and grids>0 and side>1 and side*side==area and
            side==(1<<(level-1))+1 and count==grids*area and count*17<=BUDGET,
            "invalid/budgeted surface layout")
    require(path.stat().st_size==HEADER+count*17, "truncated/extra surface bytes")
    dt=np.dtype([("positions","<f4",(area,3)),("masks","<f4",(area,)),("hidden","u1",(area,))])
    data=np.memmap(path,mode="r",offset=HEADER,dtype=dt,shape=(grids,))
    return (level,grids,area,count),data

def compare(a_path,b_path):
    la,a=load_surface(a_path);lb,b=load_surface(b_path)
    require(la==lb,"surface index layout differs")
    level,grids,area,count=la
    side=math.isqrt(area)
    i=np.arange(area)
    boundary=(i%side==0)|(i%side==side-1)|(i//side==0)|(i//side==side-1)
    result=dict(level=level,grids=grids,samples=count,changed_samples=0,
                changed_components=0,changed_grids=0,changed_boundary=0,changed_interior=0,
                nonfinite_samples=0,invalid_protection_samples=0,mask_changed=0,hidden_changed=0,
                fully_masked_before=0,hidden_before=0,protected_before=0,protected_changed=0,
                protected_boundary_changed=0,protected_interior_changed=0,unprotected_changed=0,
                finite_changed=0,gt_1e_7=0,gt_1e_6=0,gt_1e_5=0,gt_1e_4=0,
                max_distance=0.0,protected_max_distance=0.0)
    squared_sum=0.0; finite_count=0; changed_sq=0.0
    for start in range(0,grids,32):
        x=a[start:start+32];y=b[start:start+32]
        p=x["positions"];q=y["positions"]
        # Compare float bits including signed zero; use float64 for distances.
        bits=(p.view("<u4")!=q.view("<u4"));changed=np.any(bits,axis=-1)
        finite=np.all(np.isfinite(p)&np.isfinite(q),axis=-1)
        delta=q.astype(np.float64)-p.astype(np.float64)
        with np.errstate(invalid="ignore",over="ignore"):
            sq=np.sum(delta*delta,axis=-1)
        fx=x["masks"];fy=y["masks"];hx=x["hidden"];hy=y["hidden"]
        valid_p=np.isfinite(fx)&np.isfinite(fy)&(fx>=0)&(fx<=1)&(fy>=0)&(fy<=1)&(hx<=1)&(hy<=1)
        protected=(fx>=1.0)|(hx!=0)
        pc=protected&changed
        fc=finite&changed
        c=lambda z:int(np.count_nonzero(z))
        result["changed_samples"]+=c(changed)
        result["changed_components"]+=c(bits)
        result["changed_grids"]+=c(np.any(changed,axis=-1))
        result["changed_boundary"]+=c(changed&boundary)
        result["changed_interior"]+=c(changed&~boundary)
        result["nonfinite_samples"]+=c(~finite)
        result["invalid_protection_samples"]+=c(~valid_p)
        result["mask_changed"]+=c(fx.view("<u4")!=fy.view("<u4"))
        result["hidden_changed"]+=c(hx!=hy)
        result["fully_masked_before"]+=c(fx>=1.0)
        result["hidden_before"]+=c(hx!=0)
        result["protected_before"]+=c(protected)
        result["protected_changed"]+=c(pc)
        result["protected_boundary_changed"]+=c(pc&boundary)
        result["protected_interior_changed"]+=c(pc&~boundary)
        result["unprotected_changed"]+=c(changed&~protected)
        result["finite_changed"]+=c(fc)
        for key,threshold in (("gt_1e_7",1e-7),("gt_1e_6",1e-6),("gt_1e_5",1e-5),("gt_1e_4",1e-4)):
            result[key]+=c(finite&(sq>threshold*threshold))
        if finite.any():
            vals=sq[finite]
            finite_count+=len(vals);squared_sum+=float(vals.sum(dtype=np.float64))
            result["max_distance"]=max(result["max_distance"],math.sqrt(float(vals.max())))
        if fc.any():
            changed_sq+=float(sq[fc].sum(dtype=np.float64))
        if (pc&finite).any():
            result["protected_max_distance"]=max(result["protected_max_distance"],
                                                 math.sqrt(float(sq[pc&finite].max())))
    result["rms_all_finite"]=math.sqrt(squared_sum/finite_count) if finite_count else None
    result["rms_changed_finite"]=math.sqrt(changed_sq/result["finite_changed"]) if result["finite_changed"] else 0.0
    result["exact_geometry"]=not result["changed_samples"] and not result["nonfinite_samples"]
    result["exact_protection"]=not any(result[k] for k in ("mask_changed","hidden_changed","invalid_protection_samples"))
    result["diagnostic_only"]=True
    return result

def campaign(raw, reports):
    result={"production_authority":False,"comparisons":{},"coverage":[]}
    pairs=[
        ("repeat_auto_base","AUTO_A/SHARED_BASE","AUTO_B/SHARED_BASE"),
        ("repeat_auto_geometry","AUTO_A/SHARED_GEOMETRY","AUTO_B/SHARED_GEOMETRY"),
        ("repeat_serial_base","SERIAL_A/SHARED_BASE","SERIAL_B/SHARED_BASE"),
        ("repeat_serial_geometry","SERIAL_A/SHARED_GEOMETRY","SERIAL_B/SHARED_GEOMETRY"),
        ("repeat_ordered_base","ORDERED_A/SHARED_BASE","ORDERED_B/SHARED_BASE"),
        ("repeat_ordered_geometry","ORDERED_A/SHARED_GEOMETRY","ORDERED_B/SHARED_GEOMETRY"),
        ("serial_vs_ordered","SERIAL_A/SHARED_GEOMETRY","ORDERED_A/SHARED_GEOMETRY"),
        ("j09b_initial","REPRO_LEGACY/J09B_BEFORE","REPRO_NATIVE/J09B_BEFORE"),
        ("j09b_legacy_effect","REPRO_LEGACY/J09B_BEFORE","REPRO_LEGACY/J09B_AFTER"),
        ("j09b_native_effect","REPRO_NATIVE/J09B_BEFORE","REPRO_NATIVE/J09B_AFTER"),
        ("save_off","SAVE_OFF/BEFORE_SAVE","SAVE_OFF/AFTER_SAVE"),
        ("save_verify","SAVE_VERIFY/BEFORE_SAVE","SAVE_VERIFY/AFTER_SAVE"),
        ("reopen_off","SAVE_OFF/AFTER_SAVE","SAVE_OFF_REOPEN/REOPEN"),
        ("reopen_verify","SAVE_VERIFY/AFTER_SAVE","SAVE_VERIFY_REOPEN/REOPEN"),
        ("roundtrip_off","SAVE_OFF/BEFORE_SAVE","SAVE_OFF_REOPEN/REOPEN"),
        ("roundtrip_verify","SAVE_VERIFY/BEFORE_SAVE","SAVE_VERIFY_REOPEN/REOPEN"),
    ]
    for name,left,right in pairs:
        a=raw/(left+".mrgeo");b=raw/(right+".mrgeo")
        if not (a.is_file() and b.is_file()):
            result["comparisons"][name]={"status":"NOT_AVAILABLE"}
            continue
        try:
            result["comparisons"][name]={"status":"MEASURED",**compare(a,b)}
        except (ValueError,OSError) as exc:
            result["comparisons"][name]={"status":"INVALID","error":str(exc)}
    log=reports/"COVERAGE"/"dense.stdout.log"
    if log.is_file():
        for line in log.read_text(encoding="utf-8-sig",errors="replace").splitlines():
            if "[T1539_COVERAGE_AUDIT]" in line or "[T1539_CAPTURE]" in line:
                result["coverage"].append(dict(re.findall(r"([a-z_]+)=([^\s]+)",line)))
    result["result"]="DIAGNOSTIC_ONLY"
    return result

class TestSurface(unittest.TestCase):
    def write(self,path,positions,masks,hidden):
        with path.open("wb") as f:
            f.write(MAGIC+struct.pack("<4Q",1,1,4,4))
            f.write(np.asarray(positions,dtype="<f4").tobytes())
            f.write(np.asarray(masks,dtype="<f4").tobytes())
            f.write(np.asarray(hidden,dtype="u1").tobytes())
    def test_numeric(self):
        with tempfile.TemporaryDirectory() as root:
            a=Path(root)/"a";b=Path(root)/"b"
            p=np.zeros((4,3),dtype=np.float32);q=p.copy()
            q[0,0]=1e-5;q[1,2]=-0.0;q[2,0]=1e-3
            self.write(a,p,[1,0,0,0],[0,0,1,0]);self.write(b,q,[1,0,0,0],[0,0,1,0])
            r=compare(a,b)
            self.assertEqual(r["changed_samples"],3)
            self.assertEqual(r["protected_changed"],2)
            self.assertEqual(r["unprotected_changed"],1)
            self.assertEqual(r["changed_boundary"],3)
            self.assertEqual(r["changed_interior"],0)
            self.assertTrue(r["exact_protection"])
            self.assertAlmostEqual(r["max_distance"],0.001)
            self.assertTrue(compare(a,a)["exact_geometry"])
    def test_invalid(self):
        with tempfile.TemporaryDirectory() as root:
            a=Path(root)/"a";b=Path(root)/"b"
            p=np.zeros((4,3));q=p.copy();q[0,0]=np.nan
            self.write(a,p,[0]*4,[0]*4);self.write(b,q,[0]*4,[0]*4)
            self.assertEqual(compare(a,b)["nonfinite_samples"],1)
            with b.open("ab") as f:f.write(b"x")
            with self.assertRaises(ValueError):compare(a,b)

def blender_preflight(expected):
    import bpy
    actual = bpy.app.build_hash.decode("ascii", "replace")
    require(len(actual) in (12, 40) and expected.startswith(actual),
            "Native build mismatch: " + actual)
    fingerprint = bpy.ops.sculpt.multires_base_fingerprint.get_rna_type().properties
    stroke = bpy.ops.sculpt.brush_stroke.get_rna_type().properties
    require("audit03_dump_path" in fingerprint, "Native audit03_dump_path RNA property missing")
    require(fingerprint["audit03_dump_path"].type == "STRING", "Invalid capture property type")
    require("override_location" in stroke, "Native override_location property missing")
    print("AUDIT03_PREFLIGHT", json.dumps({
        "build_hash": actual, "numpy": np.__version__, "python": sys.version,
        "capture_property": True, "override_location": True,
    }), flush=True)

def main(argv=None):
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test",action="store_true")
    parser.add_argument("--raw",type=Path)
    parser.add_argument("--reports",type=Path)
    parser.add_argument("--output",type=Path)
    parser.add_argument("--expected-native-hash")
    args=parser.parse_args(argv)
    if args.expected_native_hash:
        blender_preflight(args.expected_native_hash)
    if args.self_test:
        ok = unittest.TextTestRunner(verbosity=2).run(
            unittest.defaultTestLoader.loadTestsFromTestCase(TestSurface)).wasSuccessful()
        if ok:
            print("AUDIT03_COMPARATOR_SELFTEST_PASS", flush=True)
        return 0 if ok else 1
    if not args.raw or not args.reports or not args.output:parser.error("--raw --reports --output required")
    result=campaign(args.raw,args.reports)
    args.output.write_text(json.dumps(result,indent=2,allow_nan=False)+"\n",encoding="utf-8")
    print(json.dumps(result,indent=2,allow_nan=False))
    print("AUDIT03_COMPARATOR_RESULT_COMPLETE", flush=True)
    return 0

if __name__=="__main__":
    if "--" in sys.argv:
        # Blender passes its own command line before the separator.
        # Let --python-exit-code handle any exception; no embedded SystemExit.
        code = main(sys.argv[sys.argv.index("--") + 1:])
        if code:
            raise RuntimeError("AUDIT03 comparator failed: " + str(code))
    else:
        raise SystemExit(main())
