"""Installed Blender device discovery; no render certification from enumeration."""
import bpy
import _cycles
import json
import sys
from pathlib import Path
out=Path(sys.argv[sys.argv.index("--")+1])
report={"build_hash":bpy.app.build_hash.decode("ascii"),"version":bpy.app.version_string,
        "backend_devices":{},"native_render_verified":False,"release_authorized":False}
for backend in ("CPU","CUDA","OPTIX","HIP","ONEAPI"):
    try:
        devices=_cycles.available_devices(backend)
        report["backend_devices"][backend]={"devices":[list(x) for x in devices]}
    except Exception as exc:
        report["backend_devices"][backend]={"error":str(exc)}
out.write_text(json.dumps(report,indent=2,default=str),encoding="utf-8")
print("CLEAN_DEVICE_ENUMERATION_RECORDED")
