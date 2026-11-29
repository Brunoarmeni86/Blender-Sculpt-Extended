"""Static UI regression: brush and gesture tools share a single flyout.
No Blender runtime is needed; actual tool activation requires native smoke.
"""
import ast
from pathlib import Path

root = Path(__file__).resolve().parents[3]
toolbar = ast.parse((root / "scripts/startup/bl_ui/space_toolsystem_toolbar.py").read_text(encoding="utf-8"))
header = ast.parse((root / "scripts/startup/bl_ui/space_view3d.py").read_text(encoding="utf-8"))

groups = [
    ("mask", "mask_border", "mask_lasso", "mask_line", "mask_polyline"),
    ("draw_face_sets", "face_set_box", "face_set_lasso", "face_set_line", "face_set_polyline"),
]

def tool_name(node):
    if isinstance(node, ast.Attribute) and isinstance(node.value, ast.Name) and node.value.id == "_defs_sculpt":
        return node.attr
    return None

sculpt_lists = [
    value for node in ast.walk(toolbar) if isinstance(node, ast.Dict)
    for key, value in zip(node.keys, node.values)
    if isinstance(key, ast.Constant) and key.value == "SCULPT" and isinstance(value, ast.List)
    and any(isinstance(item, ast.Tuple) and tool_name(item.elts[0]) == "mask" for item in value.elts if not isinstance(item, ast.Tuple) or item.elts)
]
assert len(sculpt_lists) == 1
tools = sculpt_lists[0]
for expected in groups:
    matches = [
        item for item in tools.elts
        if isinstance(item, ast.Tuple) and tuple(map(tool_name, item.elts)) == expected
    ]
    assert len(matches) == 1, expected
    for name in expected:
        assert sum(tool_name(node) == name for node in ast.walk(tools)) == 1, name

variants = {
    "VIEW3D_MT_sculpt_mask_tool_variants": (
        "builtin_brush.mask", "builtin.box_mask", "builtin.lasso_mask",
        "builtin.line_mask", "builtin.polyline_mask"),
    "VIEW3D_MT_sculpt_faceset_tool_variants": (
        "builtin_brush.draw_face_sets", "builtin.box_face_set", "builtin.lasso_face_set",
        "builtin.line_face_set", "builtin.polyline_face_set"),
}
for menu, expected in variants.items():
    cls = next(node for node in header.body if isinstance(node, ast.ClassDef) and node.name == menu)
    found = {node.value for node in ast.walk(cls) if isinstance(node, ast.Constant) and isinstance(node.value, str)}
    assert set(expected) <= found, menu
    assert any(isinstance(node, ast.Name) and node.id == menu for node in ast.walk(header)), menu
    assert any(isinstance(node, ast.Constant) and node.value == menu for node in ast.walk(header)), menu
print("V17_SCULPT_TOOL_MENU_REFERENCE_PASS")
