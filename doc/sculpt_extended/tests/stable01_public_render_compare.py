"""PUBLIC02 paired EXR-derived float comparison. No automatic release admission."""
import argparse
import array
import hashlib
import json
import math
import re
import sys
import tempfile
from pathlib import Path

def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def load(folder, expected_commit, expected_binary):
    r = json.loads((folder/"receipt.json").read_text(encoding="utf-8-sig"))
    if not re.fullmatch(r"[0-9a-fA-F]{40}", expected_commit) or not re.fullmatch(r"[0-9a-fA-F]{64}",expected_binary):
        raise ValueError("invalid pins")
    if r["result"] != "RENDER_SMOKE_PASS" or r["binary_sha256"].lower() != expected_binary.lower():
        raise ValueError("failed render or binary mismatch")
    if len(r["build_hash"]) < 7 or not expected_commit.lower().startswith(r["build_hash"].lower()):
        raise ValueError("source mismatch")
    if r["pixel_layout"] != "RGBA_F32LE_96x96":
        raise ValueError("layout mismatch")
    p = folder/"pixels.f32le"
    if p.stat().st_size != 96*96*4*4 or sha(p) != r["pixels_sha256"] or sha(folder/"smoke.exr") != r["image_sha256"]:
        raise ValueError("image integrity mismatch")
    pixels = array.array("f")
    pixels.frombytes(p.read_bytes())
    if sys.byteorder != "little":
        pixels.byteswap()
    if not all(math.isfinite(x) for x in pixels):
        raise ValueError("nonfinite samples")
    return r,pixels

def metrics(a,b):
    if len(a) != len(b) or len(a) == 0 or len(a)%4 or not all(math.isfinite(x) for x in a) or not all(math.isfinite(x) for x in b):
        raise ValueError("invalid pair")
    rgb = sorted(abs(x-y) for i,(x,y) in enumerate(zip(a,b)) if i%4 != 3)
    alpha = [abs(x-y) for i,(x,y) in enumerate(zip(a,b)) if i%4 == 3]
    reference = math.sqrt(sum(x*x for i,x in enumerate(a) if i%4 != 3)/len(rgb))
    rmse = math.sqrt(sum(x*x for x in rgb)/len(rgb))
    return {"rgb_mae":sum(rgb)/len(rgb), "rgb_rmse":rmse, "rgb_nrmse":rmse/reference if reference else None,
            "rgb_p95":rgb[math.ceil(.95*len(rgb))-1],"rgb_max":rgb[-1],
            "alpha_max":max(alpha),"rgb_changed_samples":sum(x!=0 for x in rgb)}

def compare(ref, cand, ref_commit, cand_commit, ref_binary, cand_binary):
    r,a = load(ref,ref_commit,ref_binary)
    c,b = load(cand,cand_commit,cand_binary)
    if r["settings"] != c["settings"] or r["harness_sha256"] != c["harness_sha256"] or r["backend"] != c["backend"]:
        raise ValueError("incomparable scene/settings/backend")
    if r.get("selected") != c.get("selected"):
        raise ValueError("incomparable device selections")
    return {"result":"METRICS_RECORDED_REVIEW_REQUIRED","reference_commit":ref_commit,"candidate_commit":cand_commit,
            "reference_binary":ref_binary,"candidate_binary":cand_binary,"backend":r["backend"],
            "settings":r["settings"],"harness_sha256":r["harness_sha256"],"metrics":metrics(a,b),
            "actual_device_verified":False,"release_authorized":False}

def selftest():
    assert metrics([0,1,2,1],[0,1,2,1])["rgb_rmse"] == 0
    m = metrics([0,1,2,1],[1,1,2,.5])
    assert abs(m["rgb_rmse"]-math.sqrt(1/3)) < 1e-12 and m["alpha_max"] == .5
    for a,b in [([],[]),([0]*4,[0]*8),([float("nan")]*4,[0]*4)]:
        try:
            metrics(a,b)
        except ValueError:
            continue
        raise AssertionError("invalid pair accepted")
    with tempfile.TemporaryDirectory() as d:
        folder=Path(d)
        raw=array.array("f",[0,1,2,1]*9216)
        if sys.byteorder != "little":
            raw.byteswap()
        (folder/"pixels.f32le").write_bytes(raw.tobytes())
        (folder/"smoke.exr").write_bytes(b"synthetic fixture only")
        receipt={"result":"RENDER_SMOKE_PASS","binary_sha256":"a"*64,"build_hash":"b"*12,
                 "pixel_layout":"RGBA_F32LE_96x96","pixels_sha256":sha(folder/"pixels.f32le"),
                 "image_sha256":sha(folder/"smoke.exr"),"settings":{"profile":"basic"},"harness_sha256":"c"*64,"backend":"CPU"}
        (folder/"receipt.json").write_text(json.dumps(receipt))
        assert compare(folder,folder,"b"*40,"b"*40,"a"*64,"a"*64)["metrics"]["rgb_max"] == 0
        (folder/"pixels.f32le").write_bytes(b"corrupt")
        try:
            load(folder,"b"*40,"a"*64)
        except ValueError:
            pass
        else:
            raise AssertionError("corrupted pixels accepted")
    print("PUBLIC02_PAIR_CONTRACT_OK")

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--self-test",action="store_true")
    for x in ("reference","candidate","out"):
        p.add_argument("--"+x,type=Path)
    for x in ("reference-commit","candidate-commit","reference-binary","candidate-binary"):
        p.add_argument("--"+x)
    a=p.parse_args()
    if a.self_test:
        selftest()
        return
    if not all((a.reference,a.candidate,a.out,a.reference_commit,a.candidate_commit,a.reference_binary,a.candidate_binary)):
        p.error("all paths and pins required")
    result=compare(a.reference,a.candidate,a.reference_commit,a.candidate_commit,a.reference_binary,a.candidate_binary)
    with a.out.open("x",encoding="utf-8") as f:
        json.dump(result,f,indent=2)
    print(json.dumps(result,indent=2))

if __name__=="__main__":
    main()
