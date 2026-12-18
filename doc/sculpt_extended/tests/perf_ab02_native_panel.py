"""Manual BUILD08 G01 diagnostic. No timers, no scripted Undo, no save."""
import bpy
import json
import os
import sys
import traceback
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from perf_ab02_native_capture import capture, compare_states

OUT = Path(os.environ["BSE_TEST_REPORT"]).resolve()
OUT.mkdir(parents=True, exist_ok=True)
G02 = os.environ.get("BSE_NATIVE_SCENARIO") == "G02"
LABELS = ("S0_baseline", "S1_stroke", "P2_committed") if G02 else ("S0_baseline", "S1_stroke", "S2_undo", "S3_redo")
published = False
states = []
status = "Capture baseline before drawing"

class AB02_OT_capture_manual(bpy.types.Operator):
    bl_idname = "wm.ab02_capture_manual"
    bl_label = "Capture AB02 state"
    label: bpy.props.StringProperty()
    def execute(self, context):
        global status
        if len(states) >= len(LABELS) or self.label != LABELS[len(states)]:
            return {"CANCELLED"}
        if self.label == "P2_committed" and not published:
            return {"CANCELLED"}
        try:
            states.append(capture(OUT, self.label))
            status = "Captured " + self.label
        except Exception:
            status = "Capture failed; restart in a fresh output directory"
            (OUT / "capture_error.txt").write_text(traceback.format_exc(), encoding="utf-8")
            self.report({"ERROR"}, status)
            return {"CANCELLED"}
        return {"FINISHED"}

class AB02_OT_publish_manual(bpy.types.Operator):
    bl_idname = "wm.ab02_publish_manual"
    bl_label = "Publish active layer"
    def execute(self, context):
        global published, status
        if not G02 or len(states) != 2 or published:
            return {"CANCELLED"}
        try:
            w = context.window
            a = context.area
            r = next(r for r in a.regions if r.type == "WINDOW")
            with context.temp_override(window=w, area=a, region=r):
                result = bpy.ops.sculpt.multires_layer_commit()
            if result != {"FINISHED"}:
                raise RuntimeError("publication refused")
            published = True
            status = "Published; capture P2 separately"
            return {"FINISHED"}
        except Exception:
            (OUT / "publication_error.txt").write_text(traceback.format_exc(), encoding="utf-8")
            self.report({"ERROR"}, "Publication failed")
            return {"CANCELLED"}

class AB02_OT_export_manual(bpy.types.Operator):
    bl_idname = "wm.ab02_export_manual"
    bl_label = "Export comparison"
    def execute(self, context):
        global status
        report = dict(scenario="NATIVE_STROKE", status="FAIL", comparisons={})
        try:
            if G02:
                a,b,p = states
                report["scenario"] = "EXPLICIT_PUBLICATION"
                pairs = (("stroke",a,b),("publication",b,p))
            else:
                a,b,c,d = states
                pairs = (("stroke",a,b),("undo",a,c),("redo",b,d))
            for key,x,y in pairs:
                report["comparisons"][key] = compare_states(x,y)
            s = report["comparisons"]["stroke"]
            if s["max_euclidean_delta"] <= 1e-5 or not s["mask_bitwise"] or not s["visibility_bitwise"]:
                raise RuntimeError("stroke absent or unrelated channel changed")
            for key in (("publication",) if G02 else ("undo","redo")):
                if not all(report["comparisons"][key][k] for k in ("xyz_bitwise","mask_bitwise","visibility_bitwise")):
                    raise RuntimeError(key+" not bitwise exact")
            report.update(status="REVIEW_REQUIRED",geometry="PASS",admission="NOT_CERTIFIED")
        except Exception:
            report["error"] = traceback.format_exc()
        (OUT / "summary.json").write_text(json.dumps(report,indent=2),encoding="utf-8")
        status = report["status"]
        print("AB02_RESULT="+status,flush=True)
        return {"FINISHED"}

class AB02_PT_manual(bpy.types.Panel):
    bl_label = "AB02 Manual Validation"
    bl_idname = "AB02_PT_manual"
    bl_space_type = "VIEW_3D"
    bl_region_type = "UI"
    bl_category = "AB02"
    def draw(self, context):
        layout = self.layout
        layout.label(text=status)
        titles = ("S0 Baseline","S1 After Draw","P2 After Publish") if G02 else ("S0 Baseline","S1 After Draw","S2 After Ctrl-Z","S3 After Redo")
        for i,(label,title) in enumerate(zip(LABELS,titles)):
            if G02 and i == 2:
                row = layout.row()
                row.enabled = len(states)==2 and not published
                row.operator("wm.ab02_publish_manual")
            row = layout.row()
            row.enabled = len(states)==i and (label != "P2_committed" or published)
            row.operator("wm.ab02_capture_manual",text=title).label=label
        row = layout.row()
        row.enabled = len(states)==len(LABELS)
        row.operator("wm.ab02_export_manual")
        layout.label(text="G02 explicit publication" if G02 else "Undo/Redo manually in viewport")

for cls in (AB02_OT_capture_manual,AB02_OT_publish_manual,AB02_OT_export_manual,AB02_PT_manual):
    bpy.utils.register_class(cls)
print("AB02_MANUAL_READY",str(OUT),flush=True)
