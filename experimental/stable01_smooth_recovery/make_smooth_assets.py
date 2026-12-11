"""Generate an installable local brush library from an existing Smooth asset.
Run with the patched Blender in background mode. Does not modify source .blend.
"""
import argparse
from pathlib import Path
import sys
import bpy

parser=argparse.ArgumentParser()
parser.add_argument("--source",type=Path,required=True)
parser.add_argument("--brush",default="Smooth")
parser.add_argument("--out",type=Path,required=True)
args=parser.parse_args(sys.argv[sys.argv.index("--")+1:])
source=args.source.resolve()
out=args.out.resolve()
if not source.is_file() or source==out or out.exists():
    raise RuntimeError("Need existing source and a new distinct output file")
if out.suffix.lower()!=".blend":
    raise RuntimeError("Output must be a .blend file")
if "stable01_smooth_solver" not in bpy.types.Brush.bl_rna.properties:
    raise RuntimeError("Patched Blender RNA is required")
with bpy.data.libraries.load(str(source),link=False) as (available,loaded):
    if args.brush not in available.brushes:
        raise RuntimeError("Source brush not found: "+repr(available.brushes))
    loaded.brushes=[args.brush]
original=loaded.brushes[0]
if original is None or original.sculpt_brush_type!="SMOOTH":
    raise RuntimeError("Source must be a Smooth brush")
presets=set()
for suffix,solver in (("Classic","CLASSIC"),("A3","A3")):
    brush=original.copy()
    brush.name="Smooth Very Strong "+suffix
    brush.smooth_deform_type="LAPLACIAN"
    brush.use_smooth_shape_preserve=False
    brush.stable01_smooth_solver=solver
    brush.asset_mark()
    brush.asset_data.description="Experimental historical CUDA Smooth "+suffix+"; native fallback on unsupported scopes."
    presets.add(brush)
if original.stable01_smooth_solver!="NATIVE":
    raise RuntimeError("Source Smooth should use the native solver")
out.parent.mkdir(parents=True,exist_ok=True)
bpy.data.libraries.write(str(out),presets,fake_user=True,compress=True)
print("STABLE01_SMOOTH_ASSET_LIBRARY_WRITTEN",out)
