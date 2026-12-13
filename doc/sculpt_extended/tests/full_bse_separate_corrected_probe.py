"""Native read-only corrected Separate preparation regression.

Run with BLENDER_MULTIRES_SEPARATE_PREPARE_V01=1 set before launching Blender:
 blender --background INPUT.blend --python-exit-code 1 --python this.py -- \
   --object Object --faces 0,1 --output receipt.json
Input must be a saved, bounded corrected HR fixture with canonical vertex IDs,
one internal single-user Multires modifier, no base deltas/shape keys.
A successful probe MUST refuse before publishing topology. No file save.
Default checks partition only. With --numeric and the additional environment
flag BLENDER_MULTIRES_SEPARATE_LOW_SOLVE_V01=1, require both children to
pass the native Low-only raw and stitched oracle before refusal. Use a single
effective Low-only layer with records on quad faces. Exercise interior and
same-face boundary readers separately; connected cuts may legitimately refuse
when exact stitched parity cannot be reached. HR companion payload and
independent page checks are required in numeric mode.
With --carry and BLENDER_MULTIRES_SEPARATE_CARRY_V01=1, require exact
High/Axis/Low carry and full, muted, omitted and isolated +/-1 native
witnesses for up to four layers on bounded quad fixtures. Use disconnected
islands first, then exercise expected refusal for changed frames separately.
A numerical refusal is not PASS.
Use --edit-crease VERT or EDGE for a negative source/live cage witness; the
probe must refuse before any private candidate construction or publication.
For fault campaigns use --copy-fail-after or --remap-fail-after on ordinary
fixtures, or --solver-fail-after with --numeric/--carry. Require the exact
matching clone_fault_after/remap_fault_after/solver_fault_after log marker
in addition to the receipt; generic numeric refusal alone is not evidence.
Use --direct-subset on an ordinary disconnected fixture, with the direct
subset environment flag set; require the direct_subset=1 native log marker.
Use --direct-reject for a connected cut or another unsupported direct input.
Both must refuse publication, preserving the original Edit Mode state.
Use --flush with --sync or --ordinary-sync and
BLENDER_MULTIRES_SEPARATE_FLUSH_V01=1 for the independent native detached
Edit Mesh tessellation and flush witness. Require detached_native_flush=1
in the native log, not just the operator refusal receipt.
Use --transfer with --flush and BLENDER_MULTIRES_SEPARATE_TRANSFER_V01=1
for the native no-Main owner exchange and rollback/handoff witness.
Use --transfer-fail-after 1 or 2 with matching environment flag for a
fault case; require the exact native log marker, not generic refusal.
Use --isolated-main with --transfer and BLENDER_MULTIRES_SEPARATE_MAIN_V01=1
for the actual two-Mesh, two-object, collection/user-count rehearsal in a
non-global Main. Fixtures must have no external ID references.
Use --main-fail-after 1..6 with matching environment flag for fault cases.
Use --material-refs with --transfer (not --isolated-main) and
BLENDER_MULTIRES_SEPARATE_MATERIAL_V01=1 on a saved local-material fixture.
Use --material-fail-after 1 or 2 with the matching environment flag.
Use --object-materials with --material-refs and
BLENDER_MULTIRES_SEPARATE_OBJECT_MATERIAL_V01=1 on a fixture with at least
one non-null Object override. --object-material-fault requires matching
BLENDER_MULTIRES_SEPARATE_OBJECT_MATERIAL_FAIL=1.

"""
import argparse
import json
import os
from pathlib import Path
import sys

import bmesh
import bpy


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def snapshot(obj):
    bm = bmesh.from_edit_mesh(obj.data)
    vid = bm.verts.layers.int.get(".sculpt_layer_vertex_id")
    cid = bm.loops.layers.int.get(".sculpt_layer_corner_id_v2")
    require(vid is not None and cid is not None, "stable BMesh identities required")
    vc = bm.verts.layers.float.get("crease_vert")
    ec = bm.edges.layers.float.get("crease_edge")
    verts = sorted((v[vid], tuple(v.co), v.select, v.hide, v[vc] if vc else None) for v in bm.verts)
    faces = sorted(tuple((loop[cid], loop.vert[vid]) for loop in face.loops)
                   for face in bm.faces)
    selection = sorted((tuple(loop[cid] for loop in face.loops), face.select, face.hide)
                       for face in bm.faces)
    edges = sorted((tuple(sorted(v[vid] for v in edge.verts)), edge.select, edge.hide,
                    edge[ec] if ec else None) for edge in bm.edges)
    layers = [(l.name, l.sculpt_uid, l.strength, l.visible, l.residual_stage_count)
              for l in obj.modifiers[0].sculpt_layers]
    def element_key(elem):
        if isinstance(elem, bmesh.types.BMVert):
            return ("VERT", elem[vid], elem.index)
        if isinstance(elem, bmesh.types.BMEdge):
            return ("EDGE", tuple(sorted(v[vid] for v in elem.verts)), elem.index)
        return ("FACE", tuple(loop[cid] for loop in elem.loops), elem.index)

    indices = sorted(element_key(e) for domain in (bm.verts, bm.edges, bm.faces) for e in domain)
    history = tuple(element_key(e) for e in bm.select_history)
    active = element_key(bm.faces.active) if bm.faces.active else None
    ids = tuple(sorted((o.name, o.as_pointer(), o.data.name if o.data else None,
                        o.data.as_pointer() if o.data else None,
                        tuple(sorted(c.name for c in o.users_collection)))
                       for o in bpy.data.objects))
    mesh_users = tuple(sorted((m.name, m.as_pointer(), m.users) for m in bpy.data.meshes))
    materials = tuple(sorted((m.name, m.as_pointer(), m.users) for m in bpy.data.materials))
    slots = tuple(m.as_pointer() if m else None for m in obj.data.materials)
    object_slots = tuple((s.link, s.material.as_pointer() if s.material else None)
                         for s in obj.material_slots)
    face_materials = sorted((tuple(loop[cid] for loop in face.loops), face.material_index)
                            for face in bm.faces)
    return (verts, edges, faces, selection, layers, indices, history, active,
            ids, mesh_users, materials, slots, object_slots, face_materials,
            obj.mode, tuple(sorted(bm.select_mode)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--object", required=True)
    parser.add_argument("--faces", required=True)
    parser.add_argument("--output", type=Path, required=True)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--numeric", action="store_true")
    mode.add_argument("--carry", action="store_true")
    mode.add_argument("--edit-crease", choices=("VERT", "EDGE"))
    mode.add_argument("--ordinary-sync", action="store_true")
    mode.add_argument("--direct-subset", action="store_true")
    mode.add_argument("--direct-reject", action="store_true")
    mode.add_argument("--copy-fail-after", type=int, help="Ordinary fixture: refuse after N journal registrations")
    mode.add_argument("--remap-fail-after", type=int, help="Ordinary fixture: refuse after N tracked directory allocations")
    parser.add_argument("--solver-fail-after", type=int, help="Numeric/carry fixture: refuse after N staged solver lanes")
    parser.add_argument("--sync", action="store_true", help="Require detached Edit Mesh writeback with numeric/carry mode")
    parser.add_argument("--flush", action="store_true", help="Require detached native flush and tessellation witness")
    parser.add_argument("--transfer", action="store_true")
    parser.add_argument("--transfer-fail-after", type=int, choices=(1, 2))
    parser.add_argument("--isolated-main", action="store_true")
    parser.add_argument("--main-fail-after", type=int, choices=range(1, 7))
    parser.add_argument("--material-refs", action="store_true")
    parser.add_argument("--material-fail-after", type=int, choices=(1, 2))
    parser.add_argument("--object-materials", action="store_true")
    parser.add_argument("--object-material-fault", action="store_true")
    parser.add_argument("--stable-identity", action="store_true")
    parser.add_argument("--identity-fault", action="store_true")
    parser.add_argument("--nonempty-identity", action="store_true")
    parser.add_argument("--cumulative", action="store_true")
    parser.add_argument("--cumulative-fail-after", type=int, choices=range(1, 8))
    args = parser.parse_args(sys.argv[sys.argv.index("--")+1:])
    if args.cumulative:
        require(args.transfer and not args.isolated_main and not args.material_refs and
                args.transfer_fail_after is None and not args.identity_fault and
                os.environ.get("BLENDER_MULTIRES_SEPARATE_CUMULATIVE_V01") == "1",
                "cumulative requires native transfer and reference-free candidates")
    if args.cumulative_fail_after is not None:
        require(args.cumulative and os.environ.get("BLENDER_MULTIRES_SEPARATE_CUMULATIVE_FAIL_AFTER") ==
                str(args.cumulative_fail_after), "matching cumulative fault flag required")
    if args.stable_identity:
        require(args.transfer and args.transfer_fail_after is None and
                args.main_fail_after is None and args.material_fail_after is None and
                not args.object_material_fault and
                os.environ.get("BLENDER_MULTIRES_SEPARATE_IDENTITY_V01") == "1",
                "stable identity requires successful preceding rehearsals")
    if args.nonempty_identity:
        require(args.stable_identity and
                os.environ.get("BLENDER_MULTIRES_SEPARATE_NONEMPTY_IDENTITY_V01") == "1",
                "nonempty identity requires stable identity and matching environment flag")
    if args.identity_fault:
        require(args.stable_identity and os.environ.get("BLENDER_MULTIRES_SEPARATE_IDENTITY_FAIL") == "1",
                "matching stable identity fault flag required")
    if args.material_refs:
        require(args.transfer and not args.isolated_main and args.transfer_fail_after is None and
                os.environ.get("BLENDER_MULTIRES_SEPARATE_MATERIAL_V01") == "1",
                "material refs require native transfer without isolated Main")
    if args.material_fail_after is not None:
        require(args.material_refs and os.environ.get("BLENDER_MULTIRES_SEPARATE_MATERIAL_FAIL_AFTER") ==
                str(args.material_fail_after), "matching material fault flag required")
    if args.object_materials:
        require(args.material_refs and args.material_fail_after is None and
                os.environ.get("BLENDER_MULTIRES_SEPARATE_OBJECT_MATERIAL_V01") == "1",
                "Object materials require successful Mesh reference rehearsal")
    if args.object_material_fault:
        require(args.object_materials and os.environ.get("BLENDER_MULTIRES_SEPARATE_OBJECT_MATERIAL_FAIL") == "1",
                "matching Object material fault flag required")
    if args.isolated_main:
        require(args.transfer and args.transfer_fail_after is None and
                os.environ.get("BLENDER_MULTIRES_SEPARATE_MAIN_V01") == "1",
                "isolated Main requires successful private transfer and matching flag")
    if args.main_fail_after is not None:
        require(args.isolated_main and os.environ.get("BLENDER_MULTIRES_SEPARATE_MAIN_FAIL_AFTER") ==
                str(args.main_fail_after), "matching isolated Main fault flag required")
    if args.transfer:
        require(args.flush and os.environ.get("BLENDER_MULTIRES_SEPARATE_TRANSFER_V01") == "1",
                "transfer requires detached flush and native transfer flag")
    if args.transfer_fail_after is not None:
        require(args.transfer and os.environ.get("BLENDER_MULTIRES_SEPARATE_TRANSFER_FAIL_AFTER") ==
                str(args.transfer_fail_after), "matching native transfer fault flag required")
    if args.flush:
        require((args.sync or args.ordinary_sync) and args.solver_fail_after is None and
                os.environ.get("BLENDER_MULTIRES_SEPARATE_FLUSH_V01") == "1",
                "flush requires successful sync mode and native flush environment flag")
    require(not args.sync or args.numeric or args.carry or args.direct_subset,
            "--sync requires numeric, carry or direct-subset mode")
    if args.direct_subset or args.direct_reject:
        require(os.environ.get("BLENDER_MULTIRES_SEPARATE_DIRECT_SUBSET_V01") == "1",
                "direct subset environment flag required")
    if args.copy_fail_after is not None:
        require(1 <= args.copy_fail_after <= 1000000 and
                os.environ.get("BLENDER_MULTIRES_SEPARATE_COPY_FAIL_AFTER") == str(args.copy_fail_after),
                "matching bounded copy fault flag required")
    if args.remap_fail_after is not None:
        require(1 <= args.remap_fail_after <= 1000000 and
                os.environ.get("BLENDER_MULTIRES_SEPARATE_REMAP_FAIL_AFTER") == str(args.remap_fail_after),
                "matching bounded remap fault flag required")
    if args.solver_fail_after is not None:
        require((args.numeric or args.carry) and 1 <= args.solver_fail_after <= 8 and
                os.environ.get("BLENDER_MULTIRES_SEPARATE_SOLVER_FAIL_AFTER") == str(args.solver_fail_after),
                "numeric/carry mode and matching bounded solver fault flag required")
    if args.sync or args.ordinary_sync or args.copy_fail_after is not None or args.remap_fail_after is not None:
        require(os.environ.get("BLENDER_MULTIRES_SEPARATE_SYNC_V01") == "1",
                "detached synchronization environment flag required")
    require(bpy.data.filepath and args.output.resolve() != Path(bpy.data.filepath).resolve()
            and not args.output.exists(), "saved input and new receipt path required")
    obj = bpy.data.objects[args.object]
    require(obj.type == "MESH" and obj.mode == "OBJECT" and len(obj.modifiers) == 1
            and obj.modifiers[0].type == "MULTIRES", "one Multires mesh required")
    # Low count is visible through RNA; Axis-only fixtures may also be used
    # because successful native probe receipt is required below.
    require(len(obj.modifiers[0].sculpt_layers) > 0, "nonempty layers required")
    if args.material_refs:
        require(any(m is not None for m in obj.data.materials), "saved local material slots required")
    if args.object_materials:
        require(any(s.link == "OBJECT" and s.material is not None for s in obj.material_slots),
                "saved non-null Object override required")
    selected = {int(i) for i in args.faces.split(",") if i}
    require(selected and len(selected) < len(obj.data.polygons) and min(selected) >= 0
            and max(selected) < len(obj.data.polygons), "proper face subset required")
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    require(bpy.ops.object.mode_set(mode="EDIT") == {"FINISHED"}, "enter Edit")
    bpy.ops.mesh.select_mode(type="FACE")
    bpy.ops.mesh.select_all(action="DESELECT")
    bm = bmesh.from_edit_mesh(obj.data)
    bm.faces.ensure_lookup_table()
    for i in selected:
        bm.faces[i].select_set(True)
    bm.select_flush_mode()
    crease_refusal = None
    if args.edit_crease:
        domain = bm.verts if args.edit_crease == "VERT" else bm.edges
        name = "crease_vert" if args.edit_crease == "VERT" else "crease_edge"
        layer = domain.layers.float.get(name)
        crease_refusal = ("Separate preparation detected changed vertex crease" if args.edit_crease == "VERT"
                          else "Separate preparation detected changed edge crease")
        if layer is None:
            layer = domain.layers.float.new(name)
            crease_refusal = "Separate preparation requires matching crease storage"
        element = next(iter(domain))
        element[layer] = 0.75 if element[layer] != 0.75 else 0.125
    bmesh.update_edit_mesh(obj.data)
    before = snapshot(obj)
    expected = ("Separate detached native transfer or rollback witness failed" if args.transfer_fail_after is not None or args.main_fail_after is not None or args.material_fail_after is not None or args.object_material_fault or args.identity_fault or args.cumulative_fail_after is not None else
                "Separate detached native transfer and rollback validated; publication is not yet available" if args.transfer else
                "Separate ordinary subset copy refused" if args.copy_fail_after is not None else
                "Separate private companion remap or identity witness failed" if args.remap_fail_after is not None else
                ("Separate carry probe refused exact High or multilayer native response" if args.carry else
                 "Separate Low solve probe refused native reconstruction") if args.solver_fail_after is not None else
                "Separate direct subset requires disconnected fully selected face components without loose geometry or custom normals" if args.direct_reject else
                "Separate direct subset validated; publication is not yet available" if args.direct_subset and not args.sync else
                "Separate detached Edit Mesh synchronized; publication is not yet available" if args.ordinary_sync or args.direct_subset else
                crease_refusal if args.edit_crease else
                "Separate carry probe validated both children; publication is not yet available"
                if args.carry else
                "Separate Low solve probe validated both children; publication is not yet available"
                if args.numeric else
                "Separate corrected partition validated; numeric rebase is not yet available")
    try:
        bpy.ops.mesh.separate(type="SELECTED")
    except RuntimeError as error:
        require(expected in str(error), f"native partition did not reach expected refusal: {error}")
    else:
        raise RuntimeError("expected specific native corrected partition refusal")
    require(snapshot(obj) == before, "refusal changed visible topology, selection or layer metadata")
    required_fault_log = (f"cumulative_fault_after={args.cumulative_fail_after} rollback=1 publish=0" if args.cumulative_fail_after is not None else
                          "stable_identity_fault=1 rollback=1 publish=0" if args.identity_fault else
                          "object_material_fault=1 rollback=1 publish=0" if args.object_material_fault else
                          f"material_refs_fault_after={args.material_fail_after} rollback=1 publish=0" if args.material_fail_after is not None else
                          f"isolated_main_fault_after={args.main_fail_after} rollback=1 publish=0" if args.main_fail_after is not None else
                          f"native_exchange_fault_after={args.transfer_fail_after} rollback=1 publish=0" if args.transfer_fail_after is not None else
                          f"clone_fault_after={args.copy_fail_after}" if args.copy_fail_after is not None else
                          f"remap_fault_after={args.remap_fail_after}" if args.remap_fail_after is not None else
                          f"solver_fault_after={args.solver_fail_after}" if args.solver_fail_after is not None else None)
    args.output.write_text(json.dumps(dict(result=expected,
                                          mode="copy_fault" if args.copy_fail_after is not None else
                                               "remap_fault" if args.remap_fail_after is not None else
                                               "solver_fault" if args.solver_fail_after is not None else
                                               "direct_subset" if args.direct_subset else
                                               "direct_reject" if args.direct_reject else
                                               "ordinary_sync" if args.ordinary_sync else
                                               "edited_crease_" + args.edit_crease.lower() if args.edit_crease else
                                               "carry" if args.carry else "numeric" if args.numeric else "partition",
                                          object=obj.name, faces=sorted(selected),
                                          copy_fail_after=args.copy_fail_after,
                                          remap_fail_after=args.remap_fail_after,
                                          solver_fail_after=args.solver_fail_after,
                                          required_fault_log=required_fault_log,
                                          required_direct_log="direct_subset=1" if args.direct_subset else None,
                                          required_flush_log="detached_native_flush=1" if args.flush else None,
                                          required_transfer_logs=["native_exchange_rollback=2 publish=0",
                                                                  "native_exchange_handoff=1 editmesh_handoff=1 publish=0"]
                                                                 if args.transfer and args.transfer_fail_after is None and args.main_fail_after is None and args.material_fail_after is None and not args.object_material_fault and not args.identity_fault and args.cumulative_fail_after is None else [],
                                          cumulative_fail_after=args.cumulative_fail_after,
                                          required_cache_log="cumulative_private_cache_rebuild=3 full_cache_restored=1 live_reader_inventory_unchanged=1 publish=0"
                                                             if args.cumulative and args.cumulative_fail_after is None else None,
                                          required_cache_rollback_log=f"cumulative_cache_rollback_after={args.cumulative_fail_after} full_cache_rebuilt=1 publish=0"
                                                                      if args.cumulative_fail_after is not None else None,
                                          required_edit_journal_log="cumulative_edit_journal=1 old_wrapper_restored=1 terminal_decision=1 publish=0"
                                                                    if args.cumulative and args.cumulative_fail_after is None else None,
                                          required_edit_rollback_log=f"cumulative_edit_rollback_after={args.cumulative_fail_after} old_wrapper_restored=1 publish=0"
                                                                     if args.cumulative_fail_after is not None and args.cumulative_fail_after >= 2 else None,
                                          required_old_payload_log="cumulative_old_payload=1 dual_ledger=1 rollback=1 publish=0"
                                                                   if args.cumulative and args.cumulative_fail_after is None else None,
                                          required_cumulative_log="cumulative_transaction=7 stable_original=1 native_modifiers=2 editmesh_borrow=1 rollback=1 publish=0"
                                                                  if args.cumulative and args.cumulative_fail_after is None else None,
                                          identity_fault=args.identity_fault,
                                          required_nonempty_identity_log="nonempty_identity_exchange=1 isolated_triangulation_rebuild=3 rollback=1 publish=0"
                                                                         if args.nonempty_identity else None,
                                          required_identity_log="stable_identity=1 geometry_owner_exchange=1 rollback=1 publish=0"
                                                                if args.stable_identity and not args.identity_fault else None,
                                          object_material_fault=args.object_material_fault,
                                          required_object_material_log="face_materials=2 object_material_slots=1 rollback=1 publish=0"
                                                                       if args.object_materials and not args.object_material_fault else None,
                                          material_fail_after=args.material_fail_after,
                                          required_material_log="material_refs=2 material_refs_rollback=1 publish=0"
                                                                if args.material_refs and args.material_fail_after is None else None,
                                          transfer_fail_after=args.transfer_fail_after,
                                          main_fail_after=args.main_fail_after,
                                          required_main_log="isolated_main_link=2 isolated_main_rollback=1 publish=0"
                                                            if args.isolated_main and args.main_fail_after is None else None,
                                          detached_sync=bool(args.sync or args.ordinary_sync),
                                          visible_state_unchanged=True), indent=2), encoding="utf-8")
    print("PASS: expected operator refusal and visible-state equality. Check required_fault_log and BSE_SEPARATE logs for native fault evidence.")
    # Do not flush Edit Mode, save, or reopen: those are separate gates.


if __name__ == "__main__":
    main()
