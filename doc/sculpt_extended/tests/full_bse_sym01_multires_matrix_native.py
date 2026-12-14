# SPDX-License-Identifier: GPL-2.0-or-later
"""Native OPMATRIX B: actual legacy Multires entry points, not corrected publication."""
from array import array
import hashlib

ROUTES = ("native", "reference")
SCENARIOS = ("base_lower", "detail_lower", "detail_empty", "base_full",
             "base_unmasked", "base_ignore")
MULTIRES_CASES = tuple("multires_" + r + "_" + s for r in ROUTES for s in SCENARIOS)


def cases():
    return [(kind, context, "NEGATIVE_X") for kind in MULTIRES_CASES
            for context in (("MULTIRES_L0", "MULTIRES_L1") if kind.endswith("_lower")
                            else ("MULTIRES_L3",))]


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def snapshot(obj):
    import bpy
    require(obj.mode == "OBJECT", "object snapshot requires flushed Sculpt view")
    bpy.context.view_layer.update()
    mesh = obj.data
    mod = next(m for m in obj.modifiers if m.type == "MULTIRES")
    evaluated = obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
    positions = array("f", [0.]) * (3 * len(evaluated.vertices))
    require(len(positions) > 3 * len(mesh.vertices) or mod.levels == 0,
            "expected evaluated subdivision")
    evaluated.vertices.foreach_get("co", positions)
    mask = mesh.attributes.get(".sculpt_mask")
    return {"cage": tuple(tuple(v.co) for v in mesh.vertices),
            "faces": tuple(tuple(p.vertices) for p in mesh.polygons),
            "mask": tuple(x.value for x in mask.data) if mask else None,
            "layers": tuple((x.name, x.sculpt_uid, x.strength, x.residual_stage_count)
                            for x in mod.sculpt_layers),
            "levels": (mod.total_levels, mod.levels, mod.sculpt_levels),
            "surface": hashlib.sha256(positions.tobytes()).hexdigest()}


def run(obj, kind, context, direction):
    import bpy
    from run_full_bse_sym01_native import configure, initialize_background_undo, phase
    from full_bse_sym01_mask_native import expected_positions, script_provenance
    require((kind, context, direction) in cases(), "unsupported matrix lane")
    provenance = script_provenance()
    route, scenario = kind.removeprefix("multires_").split("_", 1)
    base = scenario.startswith("base_")
    full = scenario in ("base_full", "base_ignore")
    success = scenario in ("base_unmasked", "base_ignore")
    initialize_background_undo()
    settings = obj.sculpt_symref_preview
    settings.edit_direction = "-X"
    settings.anchored = False
    # Pin a real local-origin reference, before taking the baseline.
    obj.sculpt_symmetry_reference_location = (0., 0., 0.)
    obj.sculpt_symmetry_reference_rotation = (0., 0., 0.)
    obj.sculpt_symmetry_reference_valid = True
    obj.sculpt_symmetry_routing_valid = True
    configure(obj, context)
    if scenario == "detail_empty":
        require(bpy.ops.sculpt.multires_layer_add() == {"FINISHED"}, "add empty layer")
    if full:
        require(bpy.ops.paint.mask_flood_fill(mode="VALUE", value=1.) == {"FINISHED"},
                "actual grid mask flood fill")
    require(bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}, "flush baseline")
    obj = bpy.context.active_object
    before = snapshot(obj)
    require(bpy.ops.object.mode_set(mode="SCULPT") == {"FINISHED"}, "reenter Sculpt")
    bpy.context.view_layer.update()
    obj = bpy.context.active_object
    obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    kwargs = dict(distance=.6, respect_mask=scenario != "base_ignore", base_surface=base)
    if route == "native":
        op = bpy.ops.sculpt.multires_detail_symmetrize_preview
        kwargs.update(plane_origin=(0.,0.,0.), plane_normal=(1.,0.,0.), positive_source=False)
    else:
        op = bpy.ops.sculpt.symmetrize_reference_multires_detail
    require(op.poll(), "actual operator poll")
    phase("MULTIRES_MATRIX_CALL_" + kind)
    error = ""
    try:
        result = op("EXEC_DEFAULT", **kwargs)
    except RuntimeError as exc:
        error = str(exc)
        result = {"CANCELLED"}
    require(result == ({"FINISHED"} if success else {"CANCELLED"}),
            "unexpected native outcome: " + repr(result) + " " + error)
    require(bpy.context.active_object.mode == "SCULPT", "operator lost Sculpt mode")
    require(bpy.ops.object.mode_set(mode="OBJECT") == {"FINISHED"}, "flush after operator")
    after = snapshot(bpy.context.active_object)
    if success:
        require(after["cage"] == expected_positions(before["cage"], 1.),
                "independent exact cage mirror")
        require(after["surface"] != before["surface"], "vacuous evaluated surface change")
        require(all(after[k] == before[k] for k in ("faces","mask","layers","levels")),
                "base transfer changed sampled protected metadata")
    else:
        require(after == before, "refusal altered cage/evaluated surface or metadata")
        # A refusal from a dirty-session guard is NOT evidence that the actual
        # empty-layer/full-mask/lower-level policy was reached.
        marker = ("highest Sculpt level" if scenario.endswith("_lower") else
                  "Active layer has no detail" if scenario == "detail_empty" else
                  "fully masked")
        require(marker.lower() in error.lower(), "wrong refusal reason: " + error)
    return {"matrix_route": route, "matrix_scenario": scenario,
            "mode_preserved": True, "base_cage_exact": success,
            "refused_observed_state_exact": not success, "refusal_reason": error,
            "evaluated_surface_changed": success, "actual_grid_mask_flood": full,
            "grid_mask_bytes_certified": False, "undo_certified": False,
            "installed_script_provenance": provenance}
