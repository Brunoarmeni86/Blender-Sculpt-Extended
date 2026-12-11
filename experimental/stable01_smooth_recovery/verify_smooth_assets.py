"""Verify persisted brush policy after reopening the generated library."""
import bpy
expected={"Smooth Very Strong Classic":"CLASSIC","Smooth Very Strong A3":"A3"}
for name,solver in expected.items():
    brush=bpy.data.brushes.get(name)
    if brush is None or brush.asset_data is None or brush.sculpt_brush_type!="SMOOTH" or brush.smooth_deform_type!="LAPLACIAN" or brush.stable01_smooth_solver!=solver:
        raise RuntimeError("Asset round-trip failed: "+name)
print("STABLE01_SMOOTH_ASSET_ROUNDTRIP_OK")
