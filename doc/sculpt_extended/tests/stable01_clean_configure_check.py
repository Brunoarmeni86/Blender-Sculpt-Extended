"""Check requested cache settings AND generated Cycles target definitions.
A pass is configure evidence only; installed kernels and hardware renders remain separate."""
import argparse
import json
from pathlib import Path
import re
import tempfile

REQUIRED=("WITH_CYCLES","WITH_CYCLES_DEVICE_CUDA","WITH_CYCLES_DEVICE_OPTIX",
          "WITH_CYCLES_DEVICE_HIP","WITH_CYCLES_DEVICE_HIPRT",
          "WITH_CYCLES_CUDA_BINARIES","WITH_CYCLES_HIP_BINARIES",
          "WITH_CYCLES_DEVICE_ONEAPI","WITH_CYCLES_ONEAPI_BINARIES",
          "WITH_PYTHON","WITH_OPENSUBDIV","WITH_OPENVDB","WITH_TBB",
          "WITH_CODEC_FFMPEG","WITH_ALEMBIC","WITH_USD","WITH_MATERIALX",
          "WITH_MOD_FLUID","WITH_BUILDINFO")
DEFINES=("WITH_CUDA","WITH_OPTIX","WITH_HIP","WITH_HIPRT","WITH_ONEAPI")
def evaluate(cache,projects):
    values=dict(re.findall(r"^([^#/:=\s]+):[^=\n]+=(.*)$",cache,re.M))
    missing=[k for k in REQUIRED if values.get(k,"").strip().upper() not in ("ON","TRUE","1","YES")]
    # Only the actual Cycles device target, not a random target with macros.
    definitions=set()
    for path in projects:
        data=path.read_text(encoding="utf-8-sig",errors="replace")
        for group in re.findall(r"<PreprocessorDefinitions[^>]*>(.*?)</PreprocessorDefinitions>",data,re.S):
            definitions.update(x.strip().split("=",1)[0] for x in group.split(";"))
    absent=[d for d in DEFINES if d not in definitions]
    return {"result":"CONFIGURE_PASS" if not missing and not absent and projects else "BLOCKED",
            "missing_cache_options":missing,"missing_device_definitions":absent,
            "device_projects":[str(x) for x in projects],
            "native_render_verified":False,"release_authorized":False}
def selftest():
    cache="\n".join(k+":BOOL=ON" for k in REQUIRED)
    with tempfile.TemporaryDirectory() as tmp:
        p=Path(tmp)/"cycles_device.vcxproj"
        p.write_text("<PreprocessorDefinitions>"+";".join(DEFINES)+"</PreprocessorDefinitions>")
        assert evaluate(cache,[p])["result"]=="CONFIGURE_PASS"
        assert evaluate(cache.replace("WITH_CYCLES_DEVICE_HIP:BOOL=ON","WITH_CYCLES_DEVICE_HIP:BOOL=OFF"),[p])["result"]=="BLOCKED"
        p.write_text("<PreprocessorDefinitions>WITH_CUDA;WITH_HIP;WITH_HIPRT;WITH_ONEAPI</PreprocessorDefinitions>")
        assert evaluate(cache,[p])["missing_device_definitions"]==["WITH_OPTIX"]
        assert evaluate(cache,[])["result"]=="BLOCKED"
    print("CLEAN_CONFIGURE_CONTRACT_OK")
def main():
    p=argparse.ArgumentParser()
    p.add_argument("--self-test",action="store_true")
    p.add_argument("--build",type=Path)
    p.add_argument("--out",type=Path)
    a=p.parse_args()
    if a.self_test:selftest();return
    if not a.build or not a.out:p.error("--build and --out are required")
    cache=(a.build/"CMakeCache.txt").read_text(encoding="utf-8",errors="replace")
    projects=list((a.build/"intern"/"cycles"/"device").rglob("cycles_device.vcxproj"))
    result=evaluate(cache,projects)
    a.out.write_text(json.dumps(result,indent=2),encoding="utf-8")
    print(json.dumps(result,indent=2))
    if result["result"]!="CONFIGURE_PASS":raise SystemExit(2)
if __name__=="__main__":main()
