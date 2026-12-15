# SPDX-License-Identifier: GPL-2.0-or-later
"""SYM01A/B: isolated runtime RNA inventory and signed-axis topology baseline.

Run with ordinary Python, not the user's running Blender. Every case starts
a separate factory-startup process. No production code, project files or
preferences are changed. Optional matrix lanes test bounded masked transfer,
standard Edit/Sculpt history and legacy Multires; corrected publication is separate.
"""
import argparse
from collections import Counter
import hashlib
import json
import math
import os
import re
from pathlib import Path
import sys
import traceback

DIRECTIONS = tuple(sign + "_" + axis for axis in "XYZ"
                   for sign in ("NEGATIVE", "POSITIVE"))
CONTEXTS = ("OBJECT", "EDIT", "SCULPT", "DYNTOPO",
            "MULTIRES_L0", "MULTIRES_L1", "MULTIRES_L3")
STANDARD = {"mesh.symmetrize", "sculpt.symmetrize"}
CUSTOM = {"mesh.symmetrize_reference_preview",
          "mesh.symmetrize_reference_shape_preview",
          "sculpt.symmetrize_reference_multires_detail",
          "sculpt.multires_detail_symmetrize_preview"}


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def build_hash_matches(observed, expected):
    # Blender records an abbreviated Git hash; never accept an arbitrary
    # nonempty string, a dirty suffix, or a hash from another revision.
    return (isinstance(observed, str) and isinstance(expected, str) and
            re.fullmatch(r"[0-9a-f]{7,40}", observed) is not None and
            re.fullmatch(r"[0-9a-f]{40}", expected) is not None and
            expected.startswith(observed))


def write(path, value):
    path.write_text(json.dumps(value, indent=2, allow_nan=False),
                    encoding="utf-8")


def axis_fixture(axis):
    # Closed asymmetric box, two quad strips sharing an exact plane ring.
    # Rotate cyclically (orientation-preserving) to exercise all axes.
    points = []
    for x in (-1.0, 0.0, 1.5):
        for y, z in ((-1., -1.), (1., -1.), (1., 1.), (-1., 1.)):
            co = [0., 0., 0.]
            for j, v in enumerate((x, y, z)):
                co[(axis + j) % 3] = v
            points.append(tuple(co))
    faces = [(0, 3, 2, 1)]
    for offset in (0, 4):
        for i in range(4):
            j = (i + 1) % 4
            faces.append((offset+i, offset+j, offset+j+4, offset+i+4))
    faces.append((8, 9, 10, 11))
    return points, faces


def cycle(face):
    return min(tuple(face[i:] + face[:i]) for i in range(len(face)))


def reflect(point, axis):
    return tuple(-v if i == axis else v for i, v in enumerate(point))


def oracle(points, faces, axis, sign):
    source = [p for p in points if p[axis] * sign >= 0.]
    target = [reflect(p, axis) for p in source if p[axis] != 0.]
    original_faces = [[points[i] for i in f] for f in faces
                      if all(points[i][axis]*sign >= 0 for i in f)]
    reflected_faces = [[reflect(p, axis) for p in reversed(f)]
                       for f in original_faces]
    return Counter(source + target), Counter(cycle(f) for f in
                                              original_faces + reflected_faces)


def create_fixture(axis):
    import bpy
    require(bpy.app.background and "--factory-startup" in sys.argv and
            not bpy.data.filepath, "disposable factory-startup process required")
    # Keep the actual startup registrations alive; a second factory reset
    # could change the very runtime operator registry being inventoried.
    for existing in list(bpy.data.objects):
        bpy.data.objects.remove(existing, do_unlink=True)
    # Do not import/register arbitrary scripts. Observe the actual installed
    # startup integration, and report missing custom operators as failure.
    points, faces = axis_fixture(axis)
    mesh = bpy.data.meshes.new("SYM01_DIAGNOSTIC")
    mesh.from_pydata(points, [], faces)
    mesh.update()
    obj = bpy.data.objects.new("SYM01_DIAGNOSTIC", mesh)
    bpy.context.scene.collection.objects.link(obj)
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    return obj, points, faces


def configure(obj, context, *, history=False):
    import bpy
    if context.startswith("MULTIRES_"):
        mod = obj.modifiers.new("SYM01_DIAGNOSTIC_MULTIRES", "MULTIRES")
        for _ in range(3):
            require(bpy.ops.object.multires_subdivide(modifier=mod.name)
                    == {"FINISHED"}, "Multires subdivision")
        level = int(context[-1])
        mod.levels = level
        mod.sculpt_levels = level
        require(mod.total_levels == 3, "Multires fixture level")
    phase("MODE_BEGIN_"+context)
    if context == "EDIT":
        require(bpy.ops.object.mode_set("EXEC_DEFAULT", history, mode="EDIT") == {"FINISHED"},
                "enter Edit")
        bpy.ops.mesh.select_all("EXEC_DEFAULT", history, action="SELECT")
    elif context != "OBJECT":
        require(bpy.ops.object.mode_set("EXEC_DEFAULT", history, mode="SCULPT") == {"FINISHED"},
                "enter Sculpt")
        if context == "DYNTOPO":
            phase("DYNTOPO_ENABLE_BEGIN")
            require(bpy.ops.sculpt.dynamic_topology_toggle("EXEC_DEFAULT", history) == {"FINISHED"},
                    "enter Dyntopo")
            require(obj.use_dynamic_topology_sculpting, "Dyntopo actual state")
            phase("DYNTOPO_ENABLE_END")
    bpy.context.view_layer.update()
    expected = "EDIT" if context == "EDIT" else (
        "OBJECT" if context == "OBJECT" else "SCULPT")
    require(obj.mode == expected, "actual context mismatch")
    phase("MODE_END_"+context)


def json_value(value):
    # RNA can legitimately expose NaN/infinity defaults. Preserve that
    # fact explicitly without allowing invalid JSON or hiding the property.
    if isinstance(value,float) and not math.isfinite(value):
        return {"nonfinite_float": "nan" if math.isnan(value) else
                ("+inf" if value>0 else "-inf")}
    if value is None or isinstance(value, (str, bool, int, float)):
        return value
    if isinstance(value, set):
        value=sorted(value)
    return [json_value(v) for v in value]


def check_multires_plane_defaults(operators):
    row=operators.get("sculpt.multires_detail_symmetrize_preview")
    require(row is not None,"native Multires symmetry operator missing")
    props={p["id"]:p for p in row["properties"]}
    for name,expected in (("plane_origin",[0.,0.,0.]),
                          ("plane_normal",[1.,0.,0.])):
        prop=props.get(name,{})
        require(prop.get("type")=="FLOAT" and prop.get("default")==expected,
                "Invalid Multires RNA default "+name+": "+repr(prop.get("default")))
    return True


def phase(name):
    print("SYM01_PHASE "+name,flush=True)


def initialize_background_undo():
    import bpy
    require(bpy.app.background,"background Undo initialization only")
    phase("UNDO_INIT_BEGIN")
    bpy.context.preferences.edit.use_global_undo=True
    require(bpy.ops.ed.undo_push("EXEC_DEFAULT", True, message="SYM01 diagnostic initial state")
            == {"FINISHED"}, "explicit Undo initialization")
    phase("UNDO_INIT_END")


def inventory(obj, scope):
    import bpy
    rows = {}
    for namespace in ("mesh", "sculpt"):
        module = getattr(bpy.ops, namespace)
        for name in sorted(dir(module)):
            if not any(term in name.lower() for term in
                       ("symmetr", "symref", "reference_native")):
                continue
            op = getattr(module, name)
            rna = op.get_rna_type()
            row = {"rna": rna.identifier, "properties": [], "poll": None}
            try:
                row["poll"] = bool(op.poll())
            except Exception as exc:
                row["poll_error"] = repr(exc)
            for prop in rna.properties:
                if prop.identifier == "rna_type":
                    continue
                entry = {"id": prop.identifier, "type": prop.type,
                         "description": prop.description}
                try:
                    if getattr(prop, "is_array", False):
                        entry["default"] = json_value(prop.default_array)
                    elif hasattr(prop, "default"):
                        entry["default"] = json_value(prop.default)
                except (AttributeError, TypeError, ValueError):
                    entry["default_unavailable"] = True
                if prop.type == "ENUM":
                    entry["enum_items"] = [i.identifier for i in prop.enum_items]
                row["properties"].append(entry)
            rows[namespace + "." + name] = row
    required = STANDARD | (CUSTOM if scope == "bse" else set())
    missing = sorted(required - set(rows))
    return {"operators": rows, "missing_required": missing,
            "object_mode": obj.mode, "dyntopo": obj.use_dynamic_topology_sculpting,
            "multires": [{"total": m.total_levels, "sculpt": m.sculpt_levels,
                          "base_mesh": m.use_sculpt_base_mesh}
                         for m in obj.modifiers if m.type == "MULTIRES"]}


def geometry(obj):
    mesh = obj.data
    points = [tuple(v.co) for v in mesh.vertices]
    faces = [list(p.vertices) for p in mesh.polygons]
    return points, faces


def standard_case(obj, points, faces, context, direction):
    import bpy
    axis = "XYZ".index(direction[-1])
    sign = -1 if direction.startswith("NEGATIVE") else 1
    expected_points, expected_faces = oracle(points, faces, axis, sign)
    phase("SYMMETRIZE_BEGIN_"+context)
    if context == "EDIT":
        op = bpy.ops.mesh.symmetrize
        require(op.poll(), "Edit operator poll false")
        result = op(direction=direction, threshold=0.0001)
    else:
        op = bpy.ops.sculpt.symmetrize
        require(op.poll(), "Sculpt operator poll false")
        bpy.context.scene.tool_settings.sculpt.symmetrize_direction = direction
        result = op(merge_tolerance=0.0001)
    phase("SYMMETRIZE_END_"+context)
    require(result == {"FINISHED"}, "operator result " + repr(result))
    require(obj.mode == ("EDIT" if context == "EDIT" else "SCULPT"),
            "unexpected mode after operator")
    phase("OBJECT_FLUSH_BEGIN")
    require(bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"},
            "flush to Object")
    phase("OBJECT_FLUSH_END")
    bpy.context.view_layer.update()
    actual_points, actual_faces = geometry(obj)
    require(Counter(points) != expected_points, "vacuous oracle")
    require(Counter(actual_points) == expected_points, "reflected vertex multiset")
    actual_cycles = Counter(cycle([actual_points[i] for i in f])
                            for f in actual_faces)
    # Dyntopo triangulates. Do not equate different triangulations with
    # exact quad cycles. Require closed oriented manifold and signed volume.
    if context != "DYNTOPO":
        require(actual_cycles == expected_faces, "oriented quad cycles")
    else:
        require(len(actual_faces) == 20 and all(len(f) == 3 for f in actual_faces),
                "Dyntopo triangle count")
        for f in actual_faces:
            coords = [actual_points[i] for i in f]
            require(any(all(q[a] == coords[0][a] for q in coords) and
                        coords[0][a] in (min(p[a] for p in expected_points),
                                          max(p[a] for p in expected_points))
                        for a in range(3)), "Dyntopo off-surface triangle")
        volume = 0.0
        for f in actual_faces:
            a, b, c = (actual_points[i] for i in f)
            volume += (a[0]*(b[1]*c[2]-b[2]*c[1]) +
                       a[1]*(b[2]*c[0]-b[0]*c[2]) +
                       a[2]*(b[0]*c[1]-b[1]*c[0])) / 6.0
        expected_volume = 8.0 * (1.0 if sign < 0 else 1.5)
        require(abs(volume-expected_volume) < 1e-6,
                "Dyntopo oriented volume")
    edges = Counter()
    for f in actual_faces:
        for i, a in enumerate(f):
            b = f[(i+1) % len(f)]
            edges[(a,b)] += 1
    require(all(n == 1 and edges[(b,a)] == 1
                for (a,b), n in edges.items()), "oriented manifold")
    return {"vertices": len(actual_points), "faces": len(actual_faces),
            "reflected_vertices_exact": True, "source_retained": True,
            "oriented_manifold": True,
            "oriented_quad_cycles_exact": context != "DYNTOPO",
            "undo_certified": False, "channels_certified": False}


def standard_undo_case(obj, points, faces, context, direction):
    """Actual operator-owned Undo/Redo, without leaving Edit or Sculpt."""
    import bpy
    require(context in ("EDIT", "SCULPT"), "standard Undo context")
    mesh = obj.data
    specs = (("sym01_history_point", "FLOAT", "POINT"),
             ("sym01_history_edge", "FLOAT", "EDGE"),
             ("sym01_history_face", "INT", "FACE"))
    for name, kind, domain in specs:
        mesh.attributes.new(name, kind, domain)
    mesh.uv_layers.new(name="sym01_history_uv")
    mesh.color_attributes.new(name="sym01_history_color", type="FLOAT_COLOR",
                              domain="POINT")
    # All allocations precede RNA data access.
    for name, kind, _ in specs:
        for i, item in enumerate(mesh.attributes[name].data):
            item.value = i + 1 if kind == "INT" else (i + 1) / 64.
    for i, item in enumerate(mesh.uv_layers["sym01_history_uv"].data):
        item.uv = ((i + 1) / 64., .25)
    for i, item in enumerate(mesh.color_attributes["sym01_history_color"].data):
        item.color = ((i + 1) / 32., .25, .75, 1.)
    name = obj.name
    mode = "EDIT" if context == "EDIT" else "SCULPT"

    from full_bse_sym01_mask_native import read_mesh_state
    from symfinal01_native02_history_trace import require_equal
    labels = ("coordinates", "edges", "oriented_faces", "point_edge_face_attributes", "corner_uv", "point_color")

    def snapshot(current):
        return read_mesh_state(current, snapshot_mesh)

    def snapshot_mesh(m):
        coords = tuple(tuple(v.co) for v in m.vertices)
        require(len(set(coords)) == len(coords), "duplicate fixture coordinates")
        # Canonicalize by geometry, not index order; keep directed face cycles
        # and associate corner UVs with their actual face corners.
        edges = tuple(sorted(tuple(sorted(coords[i] for i in e.vertices)) for e in m.edges))
        polygons = tuple(sorted(cycle([coords[i] for i in f.vertices]) for f in m.polygons))
        attributes = []
        for attr_name, kind, domain in specs:
            attr = m.attributes.get(attr_name)
            require(attr is not None and attr.domain == domain and attr.data_type == kind,
                    "history channel absent: " + attr_name)
            keys = (coords if domain == "POINT" else
                    tuple(tuple(sorted(coords[i] for i in e.vertices)) for e in m.edges)
                    if domain == "EDGE" else
                    tuple(cycle([coords[i] for i in f.vertices]) for f in m.polygons))
            require(len(keys) == len(attr.data), "history attribute cardinality")
            attributes.append(tuple(sorted((key, item.value)
                                           for key, item in zip(keys, attr.data))))
        uv = m.uv_layers.get("sym01_history_uv")
        color = m.color_attributes.get("sym01_history_color")
        require(uv is not None and color is not None, "history UV/color absent")
        require(len(uv.data) == len(m.loops) and len(color.data) == len(coords),
                "history UV/color cardinality")
        corners = tuple(sorted(cycle([(coords[m.loops[i].vertex_index],
                                       tuple(uv.data[i].uv)) for i in f.loop_indices])
                               for f in m.polygons))
        colors = tuple(sorted((co, tuple(item.color)) for co, item in zip(coords, color.data)))
        return (tuple(sorted(coords)), edges, polygons, tuple(attributes), corners, colors)

    def current_state():
        current = bpy.context.active_object
        require(current is not None and current.name == name and current.mode == mode,
                "Undo changed active owner or mode: expected " + repr((name, mode)) +
                " got " + repr((current.name, current.mode) if current else None))
        return snapshot(current)

    original = snapshot(obj)
    bpy.context.preferences.edit.undo_steps = 32
    bpy.context.preferences.edit.undo_memory_limit = 0
    initialize_background_undo()
    configure(obj, context, history=True)
    require(current_state() == original, "mode entry changed persistent fixture")
    require(bpy.ops.ed.undo_push("EXEC_DEFAULT", True, message="SYM01 standard pre-operation baseline") ==
            {"FINISHED"}, "record native history baseline")
    axis = "XYZ".index(direction[-1])
    sign = -1 if direction.startswith("NEGATIVE") else 1
    expected_points, expected_faces = oracle(points, faces, axis, sign)
    # bpy.ops defaults to undo=False: the WM suppresses Edit automatic pushes
    # and Sculpt manual geometry_end commits at nonzero op_undo_depth.
    # Explicit True permits the operator-owned native history; no post push.
    phase("STANDARD_UNDO_FORWARD_BEGIN")
    if context == "EDIT":
        result = bpy.ops.mesh.symmetrize("EXEC_DEFAULT", True, direction=direction, threshold=.0001)
    else:
        bpy.context.scene.tool_settings.sculpt.symmetrize_direction = direction
        result = bpy.ops.sculpt.symmetrize("EXEC_DEFAULT", True, merge_tolerance=.0001)
    require(result == {"FINISHED"}, "standard history operator result")
    bpy.context.view_layer.update()
    after = current_state()
    require(after != original and Counter(after[0]) == expected_points and
            Counter(after[2]) == expected_faces, "non-vacuous exact reflected geometry")
    # No extra Undo push after the operation, and no mode change.
    for n in range(2):
        phase("STANDARD_UNDO_" + str(n))
        require(bpy.ops.ed.undo.poll() and bpy.ops.ed.undo("EXEC_DEFAULT", True) == {"FINISHED"},
                "actual standard Undo")
        bpy.context.view_layer.update()
        require_equal(original, current_state(), labels, "standard Undo " + str(n))
        phase("STANDARD_REDO_" + str(n))
        require(bpy.ops.ed.redo.poll() and bpy.ops.ed.redo("EXEC_DEFAULT", True) == {"FINISHED"},
                "actual standard Redo")
        bpy.context.view_layer.update()
        require_equal(after, current_state(), labels, "standard Redo " + str(n))
    phase("STANDARD_HISTORY_EXACT")
    return {"standard_history_exact": True, "undo_cycles": 2, "redo_cycles": 2,
            "reflected_geometry_exact": True, "mode_preserved": True,
            "history_channels": ["point_float", "edge_float", "face_int", "corner_uv", "point_color"],
            "forward_attribute_mapping_certified": False}


def native(argv):
    import bpy
    # Blender --python does not guarantee the script directory on sys.path.
    sys.path.insert(0,str(Path(__file__).resolve().parent))
    ap = argparse.ArgumentParser()
    from full_bse_sym01_mask_native import MASK_CASES, MATRIX_MASK_CASES
    from full_bse_sym01_multires_matrix_native import MULTIRES_CASES
    from full_bse_sym01_extended_matrix_native import D_CASES, E_CASES, F_CASES
    ap.add_argument("--native-case", required=True, choices=("inventory", "standard", "standard_undo") + MASK_CASES + MATRIX_MASK_CASES + MULTIRES_CASES + D_CASES + E_CASES + F_CASES)
    ap.add_argument("--context", required=True, choices=CONTEXTS)
    ap.add_argument("--direction", choices=DIRECTIONS, default="NEGATIVE_X")
    ap.add_argument("--scope", required=True, choices=("bse", "stock"))
    ap.add_argument("--receipt", required=True, type=Path)
    args = ap.parse_args(argv)
    build_hash = bpy.app.build_hash
    row = {"result": "FAIL", "case": args.native_case, "context": args.context,
           "direction": args.direction,
           "version": bpy.app.version_string,
           "build_hash": build_hash.decode("ascii", "replace")
                         if isinstance(build_hash, bytes) else str(build_hash)}
    try:
        axis = "XYZ".index(args.direction[-1])
        if args.native_case in E_CASES:
            obj = bpy.data.objects["SYM01_CORRECTED_DISPOSABLE"]
            bpy.context.view_layer.objects.active = obj
            obj.select_set(True)
            points, faces = [], []
        else:
            obj, points, faces = create_fixture(axis)
        if args.native_case in D_CASES + E_CASES + F_CASES:
            from full_bse_sym01_extended_matrix_native import run
            row.update(run(obj,points,faces,args.native_case,args.context,args.direction))
        elif args.native_case in MULTIRES_CASES:
            from full_bse_sym01_multires_matrix_native import run
            row.update(run(obj,args.native_case,args.context,args.direction))
        elif args.native_case in MASK_CASES or args.native_case in MATRIX_MASK_CASES:
            from full_bse_sym01_mask_native import run
            row.update(run(obj,args.native_case,args.context,args.direction))
        elif args.native_case == "standard_undo":
            row.update(standard_undo_case(obj, points, faces, args.context, args.direction))
        elif args.native_case == "inventory":
            configure(obj, args.context)
            row.update(inventory(obj, args.scope))
            require(not row["missing_required"], "required operator registration missing")
            if args.scope=="bse":
                row["multires_plane_defaults_exact"]=check_multires_plane_defaults(row["operators"])
                if args.context.startswith("MULTIRES_"):
                    require(row["operators"]["sculpt.symmetrize"]["poll"] is False,
                            "standard Sculpt topology Symmetrize admitted Multires")
                    row["standard_topology_multires_refused"]=True
        else:
            # Blender intentionally leaves the Undo stack uninitialized in
            # background. Both native Sculpt symmetrize routes assume it
            # exists; Dyntopo enable must also record its own begin step.
            if args.context in ("SCULPT","DYNTOPO"):
                initialize_background_undo()
                row["explicit_background_undo_init"]=True
            configure(obj, args.context)
            row.update(standard_case(obj, points, faces, args.context, args.direction))
        row["result"] = "PASS"
    except Exception as exc:
        row["error"] = repr(exc)
        row["traceback"] = traceback.format_exc()
    write(args.receipt, row)
    require(row["result"] == "PASS", row.get("error", "native case"))


def operator_matrix_cases():
    from full_bse_sym01_mask_native import MASK_CASES, MASK_OPERATOR_CASES, MATRIX_OPERATOR_CASES
    cases = [("inventory", c, "NEGATIVE_X") for c in CONTEXTS]
    cases += [("standard", c, d) for c in ("EDIT", "SCULPT", "DYNTOPO") for d in DIRECTIONS]
    cases += [(k, "OBJECT", "NEGATIVE_X") for k in MASK_CASES if k not in MASK_OPERATOR_CASES]
    cases += [(k, c, d) for k in MATRIX_OPERATOR_CASES for c in ("EDIT", "SCULPT")
              for d in DIRECTIONS]
    from full_bse_sym01_multires_matrix_native import cases as multires_cases
    cases += [("standard_undo", c, d) for c in ("EDIT", "SCULPT") for d in DIRECTIONS]
    from full_bse_sym01_extended_matrix_native import cases as extension_cases
    return cases + multires_cases() + extension_cases()


def runner(argv):
    from full_bse_sym01_process import run_native
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--blender", type=Path, required=True)
    ap.add_argument("--expected-binary", required=True)
    ap.add_argument("--expected-build-hash", help="full source commit SHA for native build provenance")
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument("--scope", choices=("bse", "stock"), default="bse")
    ap.add_argument("--inventory-only", action="store_true")
    ap.add_argument("--masked", action="store_true",
                    help="include bounded SYM01C cases on installed BSE")
    ap.add_argument("--masked-only", action="store_true")
    ap.add_argument("--retry-standard", action="store_true",
                    help="run seven inventory and twelve Sculpt/Dyntopo cases only")
    ap.add_argument("--opmatrix", action="store_true",
                    help="all signed axes for installed masked operators, with full mask and source mask controls")
    ap.add_argument("--history-only", action="store_true",
                    help="diagnostic subset of --opmatrix: 36 Edit/Sculpt and six Dyntopo history lanes")
    args = ap.parse_args(argv)
    if args.history_only and not args.opmatrix:
        ap.error("history-only requires --opmatrix")
    if args.expected_build_hash and not build_hash_matches(args.expected_build_hash,args.expected_build_hash):
        ap.error("expected build hash must be a full lowercase Git SHA")
    if args.opmatrix and (args.scope != "bse" or args.masked or args.masked_only or
                          args.inventory_only or args.retry_standard):
        ap.error("opmatrix is a separate BSE profile")
    if args.retry_standard and (args.masked or args.masked_only or args.inventory_only):
        ap.error("retry-standard is a separate profile")
    if (args.masked or args.masked_only) and (args.scope != "bse" or args.inventory_only):
        ap.error("masked cases require BSE and cannot combine with inventory-only")
    exe = args.blender.resolve(strict=True)
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    initial = digest(exe)
    manifest = {"schema": "bse.sym01-native/1", "result": "INCOMPLETE",
                "blender": str(exe), "binary_sha256": initial,
                "script_sha256": digest(__file__), "scope": args.scope,
                "expected_build_hash": args.expected_build_hash,
                "stages": [], "native_undo_certified": False,
                "masked_geometry_certified": False, "masked_operator_undo_certified": False,
                "multires_publication_certified": False}
    write(out / "results.json", manifest)
    require(initial == args.expected_binary.lower(), "binary hash mismatch")
    # Isolate prior experimental diagnostic lanes, preserve installed default
    # feature initialization and record precisely which inherited keys changed.
    removed = sorted(k for k in os.environ if k.upper().startswith(
        ("BLENDER_MULTIRES_", "BLENDER_SCULPT_", "T1539_", "BLENDER_LAYER_", "BSE_RC2_", "BSE_")))
    env = {k:v for k,v in os.environ.items() if k not in removed}
    manifest["removed_environment_keys"] = removed
    cases = [("inventory", c, "NEGATIVE_X") for c in CONTEXTS]
    if not args.inventory_only:
        cases += [("standard", c, d) for c in ("EDIT", "SCULPT", "DYNTOPO")
                  for d in DIRECTIONS]
    if args.retry_standard:
        cases = [case for case in cases if case[0]=="inventory" or case[1]!="EDIT"]
    if args.masked_only:
        cases = []
    if args.masked or args.masked_only:
        from full_bse_sym01_mask_native import MASK_CASES, MASK_OPERATOR_CASES
        manifest["mask_probe_sha256"] = digest(Path(__file__).with_name("full_bse_sym01_mask_native.py"))
        cases += [(kind,c,"NEGATIVE_X") for kind in MASK_CASES
                  for c in (("EDIT","SCULPT") if kind in MASK_OPERATOR_CASES else ("OBJECT",))]
    if args.opmatrix:
        cases = operator_matrix_cases()
        manifest["mask_probe_sha256"] = digest(Path(__file__).with_name("full_bse_sym01_mask_native.py"))
    if args.opmatrix:
        manifest["multires_matrix_sha256"] = digest(Path(__file__).with_name(
            "full_bse_sym01_multires_matrix_native.py"))
    if args.opmatrix:
        manifest["extension_matrix_sha256"] = digest(Path(__file__).with_name(
            "full_bse_sym01_extended_matrix_native.py"))
        manifest["detail_prepare_worker_sha256"] = digest(Path(__file__).with_name(
            "full_bse_sym01_corrected_native.py"))
    if args.history_only:
        cases = [c for c in cases if c[0] in ("standard_undo", "shape_operator_undo",
                                              "topology_operator_undo", "dyntopo_history")]
        require(len(cases) == 42, "history-only matrix cardinality")
    manifest["opmatrix"] = args.opmatrix and not args.history_only
    manifest["history_only"] = args.history_only
    manifest["history_trace_sha256"] = digest(Path(__file__).with_name("symfinal01_native02_history_trace.py"))
    manifest["planned_cases"] = len(cases)
    require(len(set(cases)) == len(cases), "duplicate case identity")
    for kind, context, direction in cases:
        label = kind + "_" + context + "_" + direction
        receipt, log = out / (label+".json"), out / (label+".log")
        cfg = out / ("config_"+label)
        cfg.mkdir()
        temp = out / ("temp_"+label)
        temp.mkdir()
        stage = {"id": label, "result": "FAIL"}
        input_hash = None
        prepared = None
        try:
            cmd = [str(exe), "--background", "--factory-startup", "--disable-autoexec",
                   "--python-exit-code", "1", "--python", str(Path(__file__).resolve()),
                   "--", "--native-case", kind, "--context", context, "--direction", direction,
                   "--scope", args.scope, "--receipt", str(receipt)]
            if args.history_only:
                # The existing binary already exposes native Undo encode/decode logs.
                cmd[4:4] = ["--log", "undo,undo.*", "--log-level", "debug"]
            case_env = dict(env, BLENDER_USER_CONFIG=str(cfg), TEMP=str(temp),
                            TMP=str(temp), TMPDIR=str(temp))
            if kind.startswith(("multires_", "reference_", "detail_high_", "dyntopo_refuse_", "topology_band_")):
                case_env["BLENDER_SCULPT_SYMMETRY_REFERENCE_V01"] = "1"
            if kind.startswith("dyntopo_"):
                case_env["BSE_SYM01_DYNTOPO_SNAPSHOT"] = "1"
            if kind.startswith("detail_high_"):
                # Separate clean preparation process, then a single explicit fixture load.
                worker = Path(__file__).with_name("full_bse_sym01_corrected_native.py")
                prep_env = dict(case_env,BSE_SYM01_ROOT=str(temp),BSE_SYM01_PHASE="prepare")
                prep = [str(exe),"--background","--factory-startup","--disable-autoexec",
                        "--python-exit-code","1","--python",str(worker)]
                with (out / (label+"_prepare.log")).open("wb") as stream:
                    preparation_exit = run_native(prep, stream=stream, env=prep_env, timeout=180,
                                                  telemetry=stage.setdefault("prepare_process", {}))
                prepared = temp / "prepared.blend"
                preparation = json.loads((temp/"prepare.json").read_text(encoding="utf-8"))
                require(preparation_exit==0 and preparation.get("result")=="PASS" and
                        prepared.is_file(),"detail preparation failed")
                input_hash = digest(prepared)
                stage["fixture_sha256"] = input_hash
                stage["prepare_build_hash"] = preparation.get("build_hash")
                if args.expected_build_hash:
                    require(build_hash_matches(stage["prepare_build_hash"],args.expected_build_hash),
                            "detail preparation source revision mismatch")
                cmd.insert(4,str(prepared))
                case_env.update(BSE_SYM01_CORRECTED_SEED="HIGH_ONLY",
                                T1539_AUDIT11_FIXTURE="1",BSE_RC2_CORRECTED_EVAL="1")
            with log.open("wb") as stream:
                exit_code = run_native(cmd, stream=stream, env=case_env, timeout=180,
                                       telemetry=stage.setdefault("process", {}))
            stage["exit_code"] = exit_code
            if receipt.is_file():
                row = json.loads(receipt.read_text(encoding="utf-8"))
                stage["receipt"] = receipt.name
                stage["build_hash"] = row.get("build_hash")
                if args.expected_build_hash:
                    require(build_hash_matches(stage["build_hash"],args.expected_build_hash),
                            "native source revision mismatch")
                require((row.get("case"),row.get("context"),row.get("direction"))
                        == (kind,context,direction), "receipt identity")
                require(row.get("result") == "PASS", row.get("error", "native receipt"))
                from full_bse_sym01_extended_matrix_native import D_CASES, E_CASES, F_CASES
                if kind in D_CASES + E_CASES + F_CASES:
                    group = "D" if kind in D_CASES else "E" if kind in E_CASES else "F"
                    require(row.get("extension_exact") is True and
                            row.get("extension_group")==group,"missing extension evidence")
                    stage["extension_group"] = group
                    if kind in E_CASES:
                        seed = "[BSE_SYM01_HIGH_ONLY_SEED] result=SEEDED active_pages=40 other_pages=1 axis=0 low=0 level=3 scope=FILE_LOAD"
                        require(log.read_text(encoding="utf-8",errors="replace").splitlines().count(seed)==1 and
                                digest(prepared)==input_hash and
                                stage["prepare_build_hash"]==row.get("build_hash") and
                                row.get("other_evaluated_exact") is True and
                                row.get("live_grid_mask_samples_exact") is True and
                                row.get("refused") is kind.endswith(("_full","_hidden","_zero")) and
                                row.get("live_grid_samples",0)>0,"missing High-only fixture evidence")
                        from full_bse_sym01_extended_matrix_native import detail_fingerprint_evidence
                        stage.update(detail_fingerprint_evidence(log.read_text(encoding="utf-8",errors="replace").splitlines(),kind.rsplit("_",1)[1]))
                    if kind=="dyntopo_history":
                        require(row.get("undo_cycles")==2 and row.get("redo_cycles")==2 and
                                row.get("dyntopo_bmesh_mask_exact") is True and
                                row.get("persistent_exit_exact") is True,"missing Dyntopo history evidence")
                    if kind.startswith("dyntopo_refuse_"):
                        require(row.get("dyntopo_bmesh_mask_exact") is True and
                                row.get("persistent_refusal_exact") is True,"missing Dyntopo refusal evidence")
                    if kind=="topology_transition":
                        require(row.get("forward_cap_channels")==[4,4,1,4],
                                "missing forward attribute evidence")
                    if kind.startswith("topology_band_"):
                        require(row.get("band_channels_exact") is True and row.get("band_protected_faces",0)>0 and
                                row.get("band_target_cap",0)>0 and row.get("band_refused") is (kind=="topology_band_open"),
                                "missing protected topology band evidence")
                        if kind!="topology_band_open":
                            require("protected faces during stitching" in log.read_text(encoding="utf-8",errors="replace"),
                                    "actual topology-band route not witnessed")
                if kind == "standard_undo":
                    require(row.get("standard_history_exact") is True and
                            row.get("undo_cycles") == 2 and row.get("redo_cycles") == 2 and
                            row.get("mode_preserved") is True and
                            row.get("reflected_geometry_exact") is True and
                            row.get("history_channels") == ["point_float", "edge_float", "face_int",
                                                            "corner_uv", "point_color"],
                            "missing standard Undo/Redo evidence")
                    stage["standard_history_exact"] = True
                if kind.startswith("multires_"):
                    from full_bse_sym01_multires_matrix_native import MULTIRES_CASES
                    require(kind in MULTIRES_CASES and row.get("mode_preserved") is True
                            and ("multires_" + row.get("matrix_route","") + "_" +
                                 row.get("matrix_scenario","")) == kind,
                            "missing Multires route identity")
                    success = kind.endswith(("base_unmasked", "base_ignore"))
                    require(row.get("base_cage_exact") is success and
                            row.get("evaluated_surface_changed") is success and
                            row.get("refused_observed_state_exact") is (not success),
                            "missing Multires matrix evidence")
                    if kind.endswith(("base_full","base_ignore")):
                        require(row.get("actual_grid_mask_flood") is True, "missing grid flood")
                if kind.endswith("_operator_undo"):
                    require(row.get("undo_certified") is True and row.get("redo_certified") is True
                            and row.get("topology_mask_channels_exact") is True
                            and row.get("source_exact") is True and row.get("changed") == 4
                            and row.get("undo_cycles") == 2 and row.get("redo_cycles") == 2,
                            "missing exact masked Undo/Redo evidence")
                    stage["masked_undo_redo_exact"] = True
                if kind.endswith("_operator_full"):
                    require(row.get("full_mask_noop") is True and row.get("changed") == 0
                            and row.get("topology_mask_channels_exact") is True
                            and row.get("mode_preserved") is True, "missing full mask no-op evidence")
                if kind.endswith("_operator_source_half") or kind.endswith("_operator_half"):
                    require(row.get("changed") == 4 and row.get("source_exact") is True
                            and row.get("topology_mask_channels_exact") is True,
                            "missing weighted transfer evidence")
            else:
                raise RuntimeError("native receipt missing")
            require(exit_code == 0, "native exit " + str(exit_code))
            stage["result"] = "PASS"
        except Exception as exc:
            stage["error"] = str(exc)
        finally:
            if input_hash is not None:
                try:
                    stage["fixture_unchanged"] = prepared.is_file() and digest(prepared)==input_hash
                except OSError:
                    stage["fixture_unchanged"] = False
                if not stage["fixture_unchanged"]:
                    stage["result"] = "FAIL"
                    stage["error"] = "detail input fixture changed"
        if log.is_file():
            lines=log.read_text(encoding="utf-8",errors="replace").splitlines()
            stage["last_phase"]=next((l for l in reversed(lines)
                                      if l.startswith("SYM01_PHASE ")),None)
        stage["crash_files"]=[str(q.relative_to(out)) for q in sorted(temp.rglob("*"))
                              if q.is_file() and "crash" in q.name.lower()]
        manifest["stages"].append(stage)
        write(out / "results.json", manifest)
        print(label, stage["result"], flush=True)
    manifest["binary_unchanged"] = digest(exe) == initial
    builds = {s.get("build_hash") for s in manifest["stages"]}
    manifest["consistent_build_hash"] = len(builds) == 1 and None not in builds
    manifest["source_revision_verified"] = bool(args.expected_build_hash and
        manifest["consistent_build_hash"] and all(build_hash_matches(b,args.expected_build_hash) for b in builds))
    undo_stages = [s for s in manifest["stages"] if "_operator_undo_" in s["id"]]
    manifest["masked_operator_undo_certified"] = (
        manifest["binary_unchanged"] and manifest["consistent_build_hash"] and
        len(undo_stages) == (24 if args.opmatrix else 4) and all(s["result"] == "PASS" and
            s.get("masked_undo_redo_exact") is True and not s["crash_files"]
            for s in undo_stages))
    history = [s for s in manifest["stages"] if s["id"].startswith("standard_undo_")]
    manifest["native_undo_certified"] = (
        args.opmatrix and manifest["binary_unchanged"] and manifest["consistent_build_hash"] and
        len(history) == 12 and all(s["result"] == "PASS" and
            s.get("standard_history_exact") is True and not s["crash_files"] for s in history))
    manifest["native_undo_scope"] = ["EDIT", "SCULPT"] if args.opmatrix else []
    manifest["extension_groups"] = {}
    if args.opmatrix:
        for group,count in (("D",23),("E",12),("F",20)):
            stages = [s for s in manifest["stages"] if s.get("extension_group")==group]
            manifest["extension_groups"][group] = {"expected":count,"observed":len(stages),
                "pass":manifest["binary_unchanged"] and manifest["consistent_build_hash"] and
                len(stages)==count and all(s["result"]=="PASS" and not s["crash_files"] for s in stages)}
    manifest["result"] = "PASS" if (manifest["binary_unchanged"] and
        manifest["consistent_build_hash"] and len(manifest["stages"]) == len(cases)
        and (not args.expected_build_hash or manifest["source_revision_verified"])
        and all(s["result"] == "PASS" and not s["crash_files"] for s in manifest["stages"])) else "FAIL"
    success = manifest["result"] == "PASS"
    if args.history_only:
        # Keep the exact case receipts but never qualify a complete matrix.
        manifest["result"] = "DIAGNOSTIC_PASS" if success else "DIAGNOSTIC_FAIL"
        manifest["native_undo_certified"] = False
        manifest["masked_operator_undo_certified"] = False
    write(out / "results.json", manifest)
    return 0 if success else 1


if __name__ == "__main__":
    if "--" in sys.argv and "--native-case" in sys.argv:
        native(sys.argv[sys.argv.index("--")+1:])
    else:
        sys.exit(runner(sys.argv[1:]))
