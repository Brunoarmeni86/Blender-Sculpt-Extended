"""Run the actual native margin panel methods with minimal Python mocks.
Checks UI property routing, not rendered screenshots or bake output.
"""
import ast
from pathlib import Path
from types import SimpleNamespace as NS

root = Path(__file__).resolve().parents[3]
source = (root / "intern/cycles/blender/addon/ui.py").read_text()
tree = ast.parse(source)
panel = next(n for n in tree.body if isinstance(n, ast.ClassDef)
             and n.name == "CYCLES_RENDER_PT_bake_output_margin")
panel.bases = []
scope = {}
exec(compile(ast.Module(body=[panel], type_ignores=[]), "<actual margin panel>", "exec"), scope)
cls = scope[panel.name]

class Layout:
    def __init__(self):
        self.calls = []
    def prop(self, owner, prop, **kwargs):
        self.calls.append(prop)

cases = 0
for multi in (False, True):
    for multitype in ("NORMALS", "DISPLACEMENT", "VECTOR_DISPLACEMENT"):
        for cycletype in ("NORMAL", "UV", "COMBINED"):
            for target in ("IMAGE_TEXTURES", "VERTEX_COLORS"):
                for space in ("TANGENT", "OBJECT"):
                    cbk = NS(use_multires=multi, type=multitype, target=target, normal_space=space)
                    context = NS(scene=NS(render=NS(bake=cbk), cycles=NS(bake_type=cycletype)))
                    assert cls.poll(context) == (multi or target == "IMAGE_TEXTURES")
                    obj = cls()
                    obj.layout = Layout()
                    obj.draw(context)
                    if multi:
                        expected = ["margin"] if multitype == "NORMALS" else ["margin_type", "margin"]
                    elif target != "IMAGE_TEXTURES":
                        expected = []
                    elif cycletype == "UV" or (cycletype == "NORMAL" and space == "TANGENT"):
                        expected = ["margin"]
                    else:
                        expected = ["margin_type", "margin"]
                    assert obj.layout.calls == expected, (multi, multitype, cycletype, target, space)
                    cases += 1
print(f"PASS: {cases} actual native margin panel routing cases")
