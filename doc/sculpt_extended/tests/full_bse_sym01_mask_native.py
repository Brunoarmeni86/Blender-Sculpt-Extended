# SPDX-License-Identifier: GPL-2.0-or-later
"""Bounded SYM01C kernel and installed-operator witnesses; invoked by SYM01 runner."""
import hashlib
import importlib.util
from pathlib import Path
import struct
import sys

MASK_CASES = ("mask_source_half", "mask_destination_half", "mask_full",
              "frozen_without_mask", "frozen_ignore_mask", "hidden_source",
              "nonfinite_mask", "shape_operator_half", "topology_operator_half",
              "surface_bad_width", "surface_hidden_source", "surface_orphan",
              "shape_operator_undo", "topology_operator_undo")
MASK_OPERATOR_CASES = frozenset(k for k in MASK_CASES if "_operator_" in k)
MASK_UNDO_CASES = frozenset(k for k in MASK_OPERATOR_CASES if k.endswith("_undo"))
MATRIX_MASK_CASES = ("shape_operator_full", "topology_operator_full",
                     "shape_operator_source_half", "topology_operator_source_half")
MATRIX_OPERATOR_CASES = tuple(sorted(MASK_OPERATOR_CASES)) + MATRIX_MASK_CASES


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def installed_root():
    # The actual registered integration module is installed by __init__.py
    # under this explicit name. Its directory, not sys.path search order,
    # selects the implementation being tested.
    module = sys.modules.get("sculpt_extended_integrated_tools")
    require(module is not None and getattr(module, "__file__", None),
            "installed Sculpt Extended startup module absent")
    return Path(module.__file__).resolve().parent


def script_provenance():
    expected = Path(__file__).resolve().parents[3] / "scripts/startup/sculpt_extended_integrated"
    installed = installed_root()
    result = {}
    for name in ("__init__.py", "symmetry_reference_preview_transition.py",
                 "symmetry_shape_v2.py", "symmetry_topology_mask.py",
                 "symmetry_surface.py", "symmetry_transition_uv.py",
                 "symmetry_transition_build.py", "symmetry_multires.py"):
        a, b = expected/name, installed/name
        # Compare normalized UTF-8 bytes to tolerate Git's Windows line endings.
        # Also retain the raw installed digest for reproducibility.
        source = a.read_text(encoding="utf-8").encode("utf-8")
        actual = b.read_text(encoding="utf-8").encode("utf-8")
        require(source == actual, "installed symmetry script is stale: " + name)
        result[name] = {"installed": str(b),
                        "sha256": hashlib.sha256(b.read_bytes()).hexdigest(),
                        "normalized_sha256": hashlib.sha256(actual).hexdigest()}
    return result


def installed_module(name):
    path = installed_root() / (name + ".py")
    require(path.is_file(), "installed helper absent " + name)
    spec = importlib.util.spec_from_file_location("sym01_" + name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def bm_state(bm):
    bm.verts.index_update()
    mask = bm.verts.layers.float.get(".sculpt_mask")
    return (tuple(tuple(v.co) for v in bm.verts),
            tuple(tuple(v.index for v in f.verts) for f in bm.faces),
            tuple(struct.pack("<f", v[mask]) for v in bm.verts) if mask else None,
            tuple((v.hide, v.select) for v in bm.verts),
            tuple((f.hide, f.select) for f in bm.faces))


def expected_positions(before, weight, frozen=(), axis=0, sign=-1):
    # The donor cap lies at -1 or +1.5 along the selected axis.
    donor = min(p[axis] for p in before) if sign < 0 else max(p[axis] for p in before)
    return tuple(tuple(v + (-donor-v)*weight if j == axis else v
                       for j,v in enumerate(p))
                 if p[axis]*sign < 0 and i not in frozen else p
                 for i,p in enumerate(before))


def kernel_case(obj, name):
    import bmesh
    from mathutils import Matrix
    shape = installed_module("symmetry_shape_v2")
    topology = installed_module("symmetry_topology_mask")
    bm = bmesh.new()
    try:
        bm.from_mesh(obj.data)
        bm.verts.ensure_lookup_table()
        bm.faces.ensure_lookup_table()
        bm.verts.index_update()
        selected = name.startswith("frozen_")
        protect = name != "frozen_ignore_mask"
        mask = None
        if name != "frozen_without_mask":
            mask = bm.verts.layers.float.new(".sculpt_mask")
            for v in bm.verts:
                if name in ("mask_full","frozen_ignore_mask"):
                    v[mask] = 1.
                elif name == "mask_source_half":
                    v[mask] = .5 if v.co.x < 0 else 0.
                elif name == "mask_destination_half":
                    v[mask] = .5 if v.co.x > 0 else 0.
                elif name == "hidden_source":
                    v[mask] = .5 if v.co.x > 0 else 0.
                else:
                    v[mask] = 0.
        frozen = set()
        if selected:
            for f in bm.faces:
                f.select = True
            for v in bm.verts:
                v.select = True
            face = next(f for f in bm.faces if
                        sum(v.co.x > 0 for v in f.verts) == 2 and
                        all(v.co.x >= 0 for v in f.verts))
            face.select = False
            frozen = {v.index for v in face.verts}
            require(sum(bm.verts[i].co.x > 0 for i in frozen) == 2,
                    "frozen fixture")
        if name == "hidden_source":
            next(v for v in bm.verts if v.co.x < 0).hide = True
        if name == "nonfinite_mask":
            next(v for v in bm.verts if v.co.x > 0)[mask] = float("nan")
        before = bm_state(bm)
        if name in ("hidden_source", "nonfinite_mask"):
            marker = "hidden" if name == "hidden_source" else "Non-finite mask"
            for execute in (
                lambda: topology.reconstruct(bm, Matrix.Identity(4),
                                             "-X", .1, True, False),
                lambda: shape.transfer_checked(bm, Matrix.Identity(4), 0, -1,
                                               .1, False, "AUTO")):
                try:
                    execute()
                except ValueError as exc:
                    require(marker in str(exc), "unexpected refusal " + str(exc))
                    require("different topology" not in str(exc),
                            "unsafe fallback classification")
                else:
                    raise RuntimeError("invalid input accepted")
                require(bm_state(bm) == before, "refusal mutated data")
            return {"refused_unchanged": True, "fallback_not_admitted": True}
        count, method = topology.reconstruct(bm, Matrix.Identity(4),
                                             "-X", .1, protect, selected)
        after = bm_state(bm)
        weight = 1. if selected else (0. if name == "mask_full" else .5)
        expected = expected_positions(before[0], weight, frozen)
        require(method == "shape" and after[0] == expected, "mask geometry")
        require(after[1:] == before[1:], "topology/mask/flags changed")
        expected_count = sum(a != b for a,b in zip(before[0], expected))
        require(count == expected_count, "changed vertex count")
        return {"changed": count, "topology_mask_flags_exact": True,
                "source_exact": True, "protected_exact": True,
                "method": method}
    finally:
        bm.free()


def surface_case(obj,name):
    import bmesh
    from mathutils import Matrix
    surface=installed_module("symmetry_surface")
    stitch=installed_module("symmetry_transition_uv")
    bm=bmesh.new()
    try:
        bm.from_mesh(obj.data)
        if name=="surface_hidden_source":
            next(v for v in bm.verts if v.co.x<0).hide=True
        elif name=="surface_orphan":
            bm.verts.new((2.,0.,0.))
        mask=bm.verts.layers.float.new(".sculpt_mask")
        for v in bm.verts:v[mask]=.5 if v.co.x>0 else 0.
        before=bm_state(bm)
        if name=="surface_bad_width":
            executions=[(lambda:surface.candidate(bm,0,-1,transition_width=float("nan")),
                         "Invalid transition width"),
                        (lambda:stitch.transition(bm,Matrix.Identity(4),0,-1,0.),
                         "Invalid transition width")]
        elif name=="surface_hidden_source":
            executions=[(lambda:surface.candidate(bm,0,-1),"Source is hidden"),
                        (lambda:stitch.transition(bm,Matrix.Identity(4),0,-1,.25),
                         "Source is hidden")]
        else:
            executions=[(lambda:surface.candidate(bm,0,-1),
                         "Destination vertex has no coordinates")]
        for execute,marker in executions:
            try:execute()
            except ValueError as exc:
                require(marker in str(exc),"unexpected surface refusal "+str(exc))
            else:raise RuntimeError("invalid surface accepted")
            require(bm_state(bm)==before,"surface refusal mutated coordinates or channels")
        return {"refused_unchanged":True,"executions":len(executions),
                "scope":"invalid_surface_input_only"}
    finally:
        bm.free()


def read_mesh_state(obj, reader):
    """Read live Edit authority without mode switching or writing it back.

    Mesh RNA attribute data is intentionally inaccessible in Edit Mode.
    Export only a detached copy of the authoritative BMesh to a temporary
    unlinked Mesh; never change the original Mesh, BMesh or Undo stack.
    The reader must return ordinary Python values, not borrowed RNA handles.
    """
    if obj.mode != "EDIT":
        return reader(obj.data)
    import bpy
    import bmesh
    copy = bmesh.from_edit_mesh(obj.data).copy()
    temporary = None
    try:
        temporary = bpy.data.meshes.new("SYM01_READ_ONLY_EDIT_WITNESS")
        copy.to_mesh(temporary)
        return reader(temporary)
    finally:
        copy.free()
        if temporary is not None:
            bpy.data.meshes.remove(temporary)


def persistent_state(obj):
    return read_mesh_state(obj, persistent_mesh_state)


def persistent_mesh_state(m):
    mask = m.attributes.get(".sculpt_mask")
    mark = m.attributes.get("sym01_point")
    color = m.color_attributes.get("sym01_color")
    uv = m.uv_layers.get("sym01_uv")
    face = m.attributes.get("sym01_face")
    require(all(x is not None for x in (mask,mark,color,uv,face)),
            "fixture channel missing")
    require(len(mask.data)==len(mark.data)==len(color.data)==len(m.vertices) and
            len(uv.data)==len(m.loops) and len(face.data)==len(m.polygons),
            "fixture channel cardinality")
    return (tuple(tuple(v.co) for v in m.vertices),
            tuple(tuple(p.vertices) for p in m.polygons),
            tuple(x.value for x in mask.data), tuple(x.value for x in mark.data),
            tuple(tuple(x.color) for x in color.data),
            tuple(tuple(x.uv) for x in uv.data), tuple(x.value for x in face.data))


def operator_case(obj, name, context, direction="NEGATIVE_X"):
    import bpy
    from run_full_bse_sym01_native import configure, initialize_background_undo, phase
    undo = name in MASK_UNDO_CASES
    full = name.endswith("_full")
    source_half = name.endswith("_source_half")
    axis = "XYZ".index(direction[-1])
    sign = -1 if direction.startswith("NEGATIVE") else 1
    m = obj.data
    mask = m.attributes.new(".sculpt_mask","FLOAT","POINT")
    mark = m.attributes.new("sym01_point","FLOAT","POINT")
    color = m.color_attributes.new(name="sym01_color",type="FLOAT_COLOR",domain="POINT")
    uv = m.uv_layers.new(name="sym01_uv")
    face = m.attributes.new("sym01_face","INT","FACE")
    # Creating attributes can relocate CustomData layers. Reacquire RNA
    # handles after the final allocation rather than using stale references.
    mask = m.attributes[".sculpt_mask"]
    mark = m.attributes["sym01_point"]
    color = m.color_attributes["sym01_color"]
    uv = m.uv_layers["sym01_uv"]
    face = m.attributes["sym01_face"]
    for v in m.vertices:
        mask.data[v.index].value = (1. if full else .5 if
            v.co[axis]*sign*(1 if source_half else -1) > 0 else 0.)
        mark.data[v.index].value = v.index / 16.
        color.data[v.index].color = (v.index/16., .25, .75, 1.)
    for i, item in enumerate(uv.data):
        item.uv = (i/64., .5)
    for i, item in enumerate(face.data):
        item.value = i+1
    before = persistent_state(obj)
    settings = obj.sculpt_symref_preview
    settings.edit_direction = ("-" if sign < 0 else "") + direction[-1]
    settings.edit_selected_only = False
    if undo or full:
        initialize_background_undo()
    configure(obj, context, history=undo)
    mode = "EDIT" if context=="EDIT" else "SCULPT"
    object_name = obj.name

    def current_state():
        # Undo may replace the whole ID graph. Never read old RNA handles.
        current = bpy.context.active_object
        require(current is not None and current.name == object_name and current.mode == mode,
                "active owner or mode changed: expected " + repr((object_name, mode)) +
                " got " + repr((current.name, current.mode) if current else None))
        return persistent_state(current)

    if undo or full:
        require(current_state() == before, "initial mode entry altered fixture")
        require(bpy.ops.ed.undo_push("EXEC_DEFAULT", True, message="SYM01 masked operator baseline") == {"FINISHED"},
                "record explicit pre-operation baseline")
    if name.startswith("shape_operator_"):
        op = bpy.ops.mesh.symmetrize_reference_shape_preview
        kwargs = dict(space="LOCAL",method="TOPOLOGY",distance=.1)
    else:
        op = bpy.ops.mesh.symmetrize_reference_preview
        kwargs = dict(space="LOCAL",respect_mask=True)
    require(op.poll(), "operator poll")
    # Top-level history calls must not inherit bpy.ops default undo=False.
    result = op("EXEC_DEFAULT", undo, **kwargs)
    if full:
        require(result == {"CANCELLED"}, "fully masked no-op must not publish")
        require(current_state() == before, "fully masked no-op changed geometry or channels")
        return {"changed": 0, "source_exact": True, "topology_mask_channels_exact": True,
                "full_mask_noop": True, "mode_preserved": True, "space": "LOCAL"}
    require(result == {"FINISHED"}, "operator result")
    if undo:
        # Keep the original mode throughout Undo/Redo; leaving Sculpt or
        # Edit first could insert a different Undo step. No post-op push:
        # the registered operator itself must supply the actual step.
        after = current_state()
        require(after[0] == expected_positions(before[0], .5, axis=axis, sign=sign) and after != before,
                "non-vacuous weighted forward geometry")
        require(after[1:] == before[1:], "forward channels changed")
        # Match the standard and Dyntopo history contracts: two real cycles.
        # Keep the original strict persistent state comparison.
        from symfinal01_native02_history_trace import require_equal
        labels = ("coordinates", "oriented_index_topology", "mask", "point_float",
                  "point_color", "corner_uv", "face_int")
        for n in range(2):
            phase("MASK_UNDO_BEGIN_" + str(n))
            require(bpy.ops.ed.undo.poll() and bpy.ops.ed.undo("EXEC_DEFAULT", True) == {"FINISHED"}, "operator Undo")
            bpy.context.view_layer.update()
            require_equal(before, current_state(), labels, "masked Undo " + str(n))
            phase("MASK_REDO_BEGIN_" + str(n))
            require(bpy.ops.ed.redo.poll() and bpy.ops.ed.redo("EXEC_DEFAULT", True) == {"FINISHED"}, "operator Redo")
            bpy.context.view_layer.update()
            require_equal(after, current_state(), labels, "masked Redo " + str(n))
            phase("MASK_REDO_END_" + str(n))
        return {"changed": 4, "source_exact": True, "topology_mask_channels_exact": True,
                "channels": ["mask","point_float","point_color","corner_uv","face_int"],
                "undo_certified": True, "redo_certified": True, "space": "LOCAL",
                "undo_cycles": 2, "redo_cycles": 2}
    require(obj.mode == mode, "operator mode not restored")
    require(bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}, "flush Object")
    bpy.context.view_layer.update()
    after = persistent_state(obj)
    require(after[0] == expected_positions(before[0], .5, axis=axis, sign=sign), "weighted geometry")
    require(after[1:] == before[1:], "persistent topology or channel changed")
    return {"changed":4, "source_exact":True, "topology_mask_channels_exact":True,
            "channels":["mask","point_float","point_color","corner_uv","face_int"],
            "undo_certified":False, "space":"LOCAL"}


def run(obj, name, context, direction="NEGATIVE_X"):
    require(name in MASK_CASES or name in MATRIX_MASK_CASES, "unknown mask case")
    provenance = script_provenance()
    if name.startswith("surface_"):
        row=surface_case(obj,name)
    else:
        row = (operator_case(obj,name,context,direction) if name in MATRIX_OPERATOR_CASES
               else kernel_case(obj,name))
    row["installed_script_provenance"] = provenance
    return row
