# SPDX-License-Identifier: GPL-2.0-or-later
"""OPMATRIX D/E/F: isolated reference, legacy detail and Dyntopo witnesses."""
import math
from collections import Counter
import json

ROUTES = ("shape", "topology")
D_CASES = tuple("reference_" + route + "_" + scenario for route in ROUTES
                for scenario in ("translated", "rotated", "combined")) + (
                    "reference_shape_selected", "reference_shape_hidden_destination",
                    "reference_shape_hidden_source", "reference_topology_selected",
                    "reference_topology_hidden_destination") + tuple(
                        "reference_rebuild_"+s for s in ("translated","rotated","combined"))
E_CASES = tuple("detail_high_" + route + "_" + scenario
                for route in ("native", "reference")
                for scenario in ("unmasked", "half", "full", "hidden", "zero", "negative"))
F_CASES = ("dyntopo_history", "dyntopo_refuse_shape", "dyntopo_refuse_topology",
           "topology_transition", "topology_band_local", "topology_band_reference",
           "topology_band_open")


def cases():
    from run_full_bse_sym01_native import DIRECTIONS
    return ([(k, c, "NEGATIVE_X") for k in D_CASES
             for c in (("EDIT", "SCULPT") if k.endswith(("translated", "rotated", "combined"))
                       else ("EDIT",))] +
            [(k, "MULTIRES_L3", "NEGATIVE_X") for k in E_CASES] +
            [("dyntopo_history", "DYNTOPO", d) for d in DIRECTIONS] +
            [(k, "DYNTOPO", "NEGATIVE_X") for k in F_CASES if k.startswith("dyntopo_refuse")] +
            [("topology_transition", "EDIT", d) for d in DIRECTIONS] +
            [(k,c,"NEGATIVE_X") for k in ("topology_band_local","topology_band_reference","topology_band_open")
             for c in ("EDIT","SCULPT")])


def require(ok, label):
    if not ok:
        raise RuntimeError(label)


def near(a, b, tol=2e-5):
    return len(a) == len(b) and all(math.isfinite(x) and math.isfinite(y) and
                                   abs(x-y) <= tol for x, y in zip(a,b))


def transform(point, angle, offset):
    x,y,z = point
    c,s = math.cos(angle),math.sin(angle)
    return (c*x-s*y+offset[0], s*x+c*y+offset[1], z+offset[2])


def channels(mesh):
    # All allocations precede use of RNA data handles.
    for name, kind, domain in (("sym01_d_point","FLOAT","POINT"),
                               ("sym01_d_edge","FLOAT","EDGE"),
                               ("sym01_d_face","INT","FACE"),
                               (".sculpt_mask","FLOAT","POINT")):
        mesh.attributes.new(name,kind,domain)
    mesh.uv_layers.new(name="sym01_d_uv")
    mesh.color_attributes.new(name="sym01_d_color",type="FLOAT_COLOR",domain="POINT")
    for name in ("sym01_d_point","sym01_d_edge","sym01_d_face"):
        for i,v in enumerate(mesh.attributes[name].data):
            v.value = i+1 if name.endswith("face") else (i+1)/128.
    for i,v in enumerate(mesh.uv_layers["sym01_d_uv"].data):
        v.uv = ((i+1)/128.,.25)
    for i,v in enumerate(mesh.color_attributes["sym01_d_color"].data):
        v.color = ((i+1)/128.,.25,.75,1.)


def mesh_state(mesh):
    for name, count in (("sym01_d_point",len(mesh.vertices)),
                        ("sym01_d_edge",len(mesh.edges)),
                        ("sym01_d_face",len(mesh.polygons)),
                        (".sculpt_mask",len(mesh.vertices))):
        attr=mesh.attributes.get(name)
        require(attr is not None and len(attr.data)==count, "reference channel cardinality: "+name)
    require(len(mesh.uv_layers["sym01_d_uv"].data)==len(mesh.loops) and
            len(mesh.color_attributes["sym01_d_color"].data)==len(mesh.vertices),
            "reference UV/color cardinality")
    return (tuple(tuple(v.co) for v in mesh.vertices),
            tuple(tuple(e.vertices) for e in mesh.edges),
            tuple(tuple(f.vertices) for f in mesh.polygons),
            tuple(tuple(x.value for x in mesh.attributes[name].data) for name in
                  ("sym01_d_point","sym01_d_edge","sym01_d_face",".sculpt_mask")),
            tuple(tuple(x.uv) for x in mesh.uv_layers["sym01_d_uv"].data),
            tuple(tuple(x.color) for x in mesh.color_attributes["sym01_d_color"].data))


def ref_operator(route):
    import bpy
    if route == "shape":
        return bpy.ops.mesh.symmetrize_reference_shape_preview, dict(
            space="REFERENCE",method="TOPOLOGY",distance=.1)
    return bpy.ops.mesh.symmetrize_reference_preview, dict(space="REFERENCE",respect_mask=True)


def reference_case(obj, points, kind, context):
    import bpy
    import bmesh
    from run_full_bse_sym01_native import configure, initialize_background_undo
    from full_bse_sym01_mask_native import script_provenance, read_mesh_state
    route, scenario = kind.removeprefix("reference_").split("_",1)
    angle = .61 if scenario in ("rotated","combined") else 0.
    offset = (.25,-.375,.5) if scenario in ("translated","combined") else (0.,0.,0.)
    mesh = obj.data
    channels(mesh)
    for i,v in enumerate(mesh.vertices):
        v.co = transform(points[i],angle,offset)
        mesh.attributes[".sculpt_mask"].data[i].value = .5 if points[i][0]>0 and route!="rebuild" else 0.
    mesh.update()
    settings = obj.sculpt_symref_preview
    settings.edit_direction="-X"
    settings.edit_selected_only=scenario=="selected"
    settings.anchored=False
    obj.sculpt_symmetry_reference_location=offset
    obj.sculpt_symmetry_reference_rotation=(0.,0.,angle)
    obj.sculpt_symmetry_reference_valid=True
    obj.sculpt_symmetry_routing_valid=True
    initialize_background_undo()
    configure(obj,context)
    frozen=set()
    flags_before=None
    def flags():
        bm=bmesh.from_edit_mesh(obj.data)
        bm.verts.index_update()
        return tuple(sorted((v.index,v.select,v.hide) for v in bm.verts))
    if context=="EDIT":
        bm=bmesh.from_edit_mesh(obj.data)
        bm.verts.ensure_lookup_table()
        bm.verts.index_update()
        if scenario=="selected":
            # Use vertex selection; no hidden/source selection ambiguity.
            bpy.context.tool_settings.mesh_select_mode=(True,False,False)
            for i in (8,9):
                bm.verts[i].select_set(False)
            bm.select_flush_mode()
        elif scenario.startswith("hidden_"):
            bpy.ops.mesh.select_all(action="DESELECT")
            bpy.context.tool_settings.mesh_select_mode=(True,False,False)
            bm.verts[0 if scenario=="hidden_source" else 8].select_set(True)
            bmesh.update_edit_mesh(obj.data,loop_triangles=False,destructive=False)
            require(bpy.ops.mesh.hide(unselected=False)=={"FINISHED"},"hide fixture vertex")
            bpy.ops.mesh.select_all(action="SELECT")
        bmesh.update_edit_mesh(obj.data,loop_triangles=False,destructive=False)
        require(obj.update_from_editmode(),"read Edit baseline")
        flags_before=flags()
        frozen={i for i,selected,hidden in flags_before if hidden or
                (scenario=="selected" and not selected)}
        if scenario in ("selected","hidden_destination"):
            require(0 < len(frozen.intersection(range(8,12))) < 4,"nonvacuous destination protection")
        if scenario=="hidden_source":
            require(0 in frozen and not frozen.intersection(range(8,12)),"hidden donor fixture")
        if route=="topology" and scenario in ("selected","hidden_destination"):
            # Any face touching the hidden/unselected cap is frozen.
            bm=bmesh.from_edit_mesh(obj.data)
            frozen.update(v.index for f in bm.faces if f.hide or
                          (scenario=="selected" and not f.select) for v in f.verts)
            require(set(range(8,12)).issubset(frozen),"entire target cap protected")
    before=read_mesh_state(obj,mesh_state)
    op,kw=ref_operator("topology" if route=="rebuild" else route)
    require(op.poll(),"reference operator poll")
    error=""
    try:
        result=op("EXEC_DEFAULT",**kw)
    except RuntimeError as exc:
        error=str(exc)
        result={"CANCELLED"}
    refused=scenario=="hidden_source" or (route=="topology" and scenario in ("selected","hidden_destination"))
    require(result==({"CANCELLED"} if refused else {"FINISHED"}),
            "reference outcome "+repr(result)+" "+error)
    require(obj.mode==("EDIT" if context=="EDIT" else "SCULPT"),"reference mode")
    if context=="EDIT":
        if route!="rebuild":
            require(flags()==flags_before,"reference selection/visibility changed")
        require(obj.update_from_editmode(),"read Edit outcome")
    else:
        require(bpy.ops.object.mode_set(mode="OBJECT")=={"FINISHED"},"flush Sculpt")
    after=read_mesh_state(obj,mesh_state)
    if refused:
        if scenario=="hidden_source":
            require("Source is hidden" in error,"hidden-source refusal reason")
        else:
            require(not error,"protected no-op unexpectedly reported an error")
        require(after==before,"reference refusal changed observed state")
    elif route=="rebuild":
        from run_full_bse_sym01_native import axis_fixture, oracle, cycle
        raw,faces=axis_fixture(0)
        expected_points,expected_faces=oracle(raw,faces,0,-1)
        canonical=[]
        for p in after[0]:
            hits=[q for q in expected_points if near(p,transform(q,angle,offset))]
            require(len(hits)==1,"transformed rebuild correspondence")
            canonical.append(hits[0])
        require(Counter(canonical)==expected_points and
                Counter(cycle([canonical[i] for i in f]) for f in after[2])==expected_faces,
                "transformed rebuild oriented topology")
        require(before!=after and all(v==0. for v in after[3][-1]),
                "nonvacuous unmasked rebuild")
    else:
        expected=tuple(transform((1.25,p[1],p[2]),angle,offset)
                       if p[0]>0 and i not in frozen else before[0][i]
                       for i,p in enumerate(points))
        require(all(near(a,b) for a,b in zip(after[0],expected)) and
                len(after[0])==len(expected),"independent transformed-plane geometry")
        require(any(not near(a,b,1e-4) for a,b in zip(after[0],before[0])),"vacuous reference")
        require(all(after[0][i]==before[0][i] for i,p in enumerate(points)
                    if p[0]<0 or i in frozen),"source/protected coordinate bits")
        require(after[1:]==before[1:],"reference topology/channels changed")
    return {"extension_exact":True,"extension_group":"D","refused":refused,
            "protected_vertices":sorted(frozen),"installed_script_provenance":script_provenance()}


def detail_case(obj, kind):
    import bpy
    import os
    from full_bse_sym01_mask_native import script_provenance
    from pathlib import Path
    import tempfile
    import struct
    from full_bse_sym01_multires_matrix_native import snapshot
    from run_full_bse_sym01_native import initialize_background_undo
    route,scenario=kind.removeprefix("detail_high_").split("_",1)
    require(obj.name=="SYM01_CORRECTED_DISPOSABLE" and obj.mode=="OBJECT",
            "decoded disposable detail fixture")
    m=obj.modifiers["RC2_Q09_CORRECTED_FIXTURE"]
    require(len(m.sculpt_layers)==2 and m.total_levels==m.sculpt_levels==3,
            "two-layer L3 fixture")
    active=m.sculpt_layers[m.active_sculpt_layer_index]
    other=next(x for x in m.sculpt_layers if x.name=="SYM01_OTHER")
    require(active.name=="SYM01_ACTIVE" and all(x.residual_stage_count==0 for x in m.sculpt_layers),
            "legacy-only layer stack")
    require(active.visible and other.visible and (active.strength,other.strength)==(1.,1.),
            "visible unit-strength fixture layers")
    if scenario=="hidden":
        active.visible=False
    elif scenario=="zero":
        active.strength=0.
    elif scenario=="negative":
        active.strength=-1.
    visibility=active.visible
    weights=(active.strength,other.strength)
    refused=scenario in ("full","hidden","zero")
    # Read independent evaluated layers, not a second invocation of the transfer kernel.
    def evaluated(a,o):
        active.strength=a
        other.strength=o
        bpy.context.view_layer.update()
        data=obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
        return tuple(tuple(v.co) for v in data.vertices)
    def lanes():
        require(active.visible is visibility and (active.strength,other.strength)==weights,
                "active layer visibility or weights changed")
        both=evaluated(*weights)
        try:
            if not visibility:
                active.visible=True
            base=evaluated(0.,0.)
            only_active=evaluated(1.,0.)
            only_other=evaluated(0.,1.)
        finally:
            if not visibility:
                active.visible=False
            evaluated(*weights)
        require(len(base)==len(only_active)==len(only_other)==len(both)>40,"evaluated lanes")
        return base,only_active,only_other,both
    base,old,old_other,old_both=lanes()
    require(any(not near(a,b,1e-4) for a,b in zip(base,old)) and
            any(not near(a,b,1e-4) for a,b in zip(base,old_other)),
            "nonzero independent active and retained detail")
    # A reciprocal mirror of the unchanged limit surface defines the correspondence.
    pairs=[]
    for p in base:
        target=(-p[0],p[1],p[2])
        hits=[i for i,q in enumerate(base) if near(q,target,2e-5)]
        require(len(hits)==1,"unique evaluated mirror correspondence")
        pairs.append(hits[0])
    require(all(pairs[j]==i for i,j in enumerate(pairs)),"reciprocal evaluated correspondence")
    def fingerprint(label):
        require(bpy.ops.sculpt.multires_base_fingerprint(
            label=label,include_layer_payloads=True,include_surface=False)=={"FINISHED"},
            "read-only original master fingerprint "+label)
    before=snapshot(obj)
    if scenario not in ("half","full"):
        fingerprint("OPMATRIX_E_BEFORE")
    initialize_background_undo()
    settings=obj.sculpt_symref_preview
    settings.edit_direction="-X"
    settings.anchored=False
    obj.sculpt_symmetry_reference_location=(0.,0.,0.)
    obj.sculpt_symmetry_reference_rotation=(0.,0.,0.)
    obj.sculpt_symmetry_reference_valid=True
    obj.sculpt_symmetry_routing_valid=True
    require(bpy.ops.object.mode_set(mode="SCULPT")=={"FINISHED"},"enter detail Sculpt")
    if scenario in ("half","full"):
        require(bpy.ops.paint.mask_flood_fill(mode="VALUE",value=.5 if scenario=="half" else 1.)
                =={"FINISHED"},"actual grid-mask flood")
        require(bpy.ops.object.mode_set(mode="OBJECT")=={"FINISHED"},"flush grid mask")
        before=snapshot(obj)
        fingerprint("OPMATRIX_E_BEFORE")
        require(bpy.ops.object.mode_set(mode="SCULPT")=={"FINISHED"},"reenter detail Sculpt")
    bpy.context.view_layer.update()
    obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    root=Path(tempfile.mkdtemp(prefix="sym01-grid-mask-"))
    expected_mask={"half":.5,"full":1.}.get(scenario,0.)
    def live_grid_mask(label):
        path=root/(label+".bin")
        os.environ["BLENDER_MULTIRES_SURFACE_AUDIT03"]="1"
        try:
            require(bpy.ops.sculpt.multires_base_fingerprint(
                label=label,include_layer_payloads=False,include_surface=True,
                audit03_dump_path=str(path))=={"FINISHED"},"native CCG mask capture")
        finally:
            os.environ.pop("BLENDER_MULTIRES_SURFACE_AUDIT03",None)
        data=path.read_bytes()
        require(data[:8]==b"MRGEO03\x00","CCG mask format")
        level,grids,area,count=struct.unpack_from("<4Q",data,8)
        require(level==3 and grids==40 and area>0 and count==grids*area and
                len(data)==40+17*count,"CCG mask layout")
        masks=[]
        for g in range(grids):
            masks.extend(struct.unpack_from("<"+"f"*area,data,40+g*area*17+area*12))
        require(len(masks)==count and all(v==expected_mask for v in masks),
                "actual grid sample values")
        return tuple(masks)
    masks_before=live_grid_mask("OPMATRIX_E_LIVE_BEFORE")
    # No corrected-payload or publication opt-in during actual legacy route.
    os.environ.pop("BSE_SYM01_CORRECTED_SEED",None)
    os.environ.pop("T1539_AUDIT11_FIXTURE",None)
    os.environ.pop("BSE_RC2_CORRECTED_EVAL",None)
    kw=dict(distance=.1,respect_mask=True,base_surface=False)
    if route=="native":
        op=bpy.ops.sculpt.multires_detail_symmetrize_preview
        kw.update(plane_origin=(0.,0.,0.),plane_normal=(1.,0.,0.),positive_source=False)
    else:
        op=bpy.ops.sculpt.symmetrize_reference_multires_detail
    require(op.poll(),"detail operator poll")
    error=""
    try:
        result=op("EXEC_DEFAULT",**kw)
    except RuntimeError as exc:
        error=str(exc)
        result={"CANCELLED"}
    require(result==({"CANCELLED"} if refused else {"FINISHED"}),
            "legacy detail outcome "+repr(result)+" "+error)
    require(obj.mode=="SCULPT","detail mode preserved")
    bpy.context.view_layer.update()
    obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    require(live_grid_mask("OPMATRIX_E_LIVE_AFTER")==masks_before,"live grid mask changed")
    require(bpy.ops.object.mode_set(mode="OBJECT")=={"FINISHED"},"flush detail")
    after=snapshot(obj)
    fingerprint("OPMATRIX_E_AFTER")
    new_base,new,new_other,new_both=lanes()
    require(new_base==base and new_other==old_other,"base or independent other layer changed")
    require(all(before[k]==after[k] for k in ("cage","faces","mask","layers","levels")),
            "legacy detail metadata changed")
    if refused:
        expected_reason = ("No unmasked destination", "fully masked") if scenario=="full" else (
            "visible, non-zero-strength Multires detail layer",)
        require(any(reason.lower() in error.lower() for reason in expected_reason) and
                after==before and new==old and new_both==old_both,"exact detail refusal")
    else:
        weight=.5 if scenario=="half" else 1.
        changed=0
        for i,p in enumerate(base):
            if p[0]<=1e-6:
                require(near(new[i],old[i]),"source detail changed")
                continue
            j=pairs[i]
            desired=(- (old[j][0]-base[j][0]),old[j][1]-base[j][1],old[j][2]-base[j][2])
            expected=tuple(old[i][k]+weight*(base[i][k]+desired[k]-old[i][k]) for k in range(3))
            require(near(new[i],expected,5e-5),"independent mirrored active detail mismatch")
            changed+=not near(new[i],old[i],1e-4)
        require(changed>0 and new_both!=old_both,"nonvacuous destination detail")
        if scenario=="negative":
            for i in range(len(base)):
                expected_delta=tuple(-(new[i][k]-old[i][k]) for k in range(3))
                actual_delta=tuple(new_both[i][k]-old_both[i][k] for k in range(3))
                require(near(actual_delta,expected_delta,5e-5),"negative strength contribution")
    return {"extension_exact":True,"extension_group":"E","other_evaluated_exact":True,
            "live_grid_mask_samples_exact":True,"live_grid_samples":len(masks_before),
            "grid_mask_bytes_certified":False,"active_high_bytes_certified":False,
            "refused":refused,"installed_script_provenance":script_provenance()}


def dyntopo_case(obj,points,faces,kind,direction):
    import bpy
    import json
    from pathlib import Path
    import tempfile
    from run_full_bse_sym01_native import configure, initialize_background_undo, oracle, cycle, reflect
    mask=obj.data.attributes.new(".sculpt_mask","FLOAT","POINT")
    seeded={p:(i+1)/32. for i,p in enumerate(points)}
    for i,item in enumerate(mask.data):
        item.value=seeded[points[i]]
    initialize_background_undo()
    bpy.context.preferences.edit.undo_steps=32
    bpy.context.preferences.edit.undo_memory_limit=0
    configure(obj,"DYNTOPO",history=kind=="dyntopo_history")
    name=obj.name
    root=Path(tempfile.mkdtemp(prefix="sym01-bmesh-"))
    sequence=0
    def live():
        nonlocal sequence
        current=bpy.context.active_object
        require(current.name==name and current.mode=="SCULPT" and
                current.use_dynamic_topology_sculpting,"live Dyntopo owner/mode")
        bpy.context.view_layer.update()
        sequence+=1
        path=root/("bm_%02d.json"%sequence)
        # Native read directly from SculptSession::bm, not evaluated Mesh.
        require(bpy.ops.sculpt.sym01_dyntopo_snapshot_probe(filepath=str(path))=={"FINISHED"},
                "authoritative BMesh snapshot")
        data=json.loads(path.read_text(encoding="utf-8"))
        require(data.get("schema")=="bse.sym01-bmesh/1","BMesh snapshot schema")
        co=tuple(tuple(v[:3]) for v in data["vertices"])
        require(len(set(co))==len(co)==12,"unique live BMesh coordinates")
        fs=tuple(cycle([co[i] for i in f[:3]]) for f in data["faces"])
        require(len(fs)==20 and len(data["edges"])==30,"live triangle topology")
        edges=Counter((f[i],f[(i+1)%3]) for f in fs for i in range(3))
        require(all(n==1 and edges[(b,a)]==1 for (a,b),n in edges.items()),
                "Dyntopo oriented manifold")
        flags=tuple(sorted((tuple(sorted((co[e[0]],co[e[1]]))),e[2])
                           for e in data["edges"]))
        face_flags=tuple(sorted((k,f[3]) for k,f in zip(fs,data["faces"])))
        verts=tuple(sorted((p,v[3],v[4]) for p,v in zip(co,data["vertices"])))
        return tuple(sorted(co)),tuple(sorted(fs)),verts,flags,face_flags
    def flush(expected):
        require(bpy.ops.sculpt.dynamic_topology_toggle("EXEC_DEFAULT",kind=="dyntopo_history")=={"FINISHED"},"Dyntopo exit")
        require(not bpy.context.active_object.use_dynamic_topology_sculpting,"Dyntopo disabled")
        require(bpy.ops.object.mode_set(mode="OBJECT")=={"FINISHED"},"flush transition")
        m=bpy.context.active_object.data
        co=tuple(tuple(v.co) for v in m.vertices)
        fs=tuple(sorted(cycle([co[i] for i in f.vertices]) for f in m.polygons))
        attr=m.attributes.get(".sculpt_mask")
        require(attr is not None and len(attr.data)==len(co),"persistent mask")
        persisted=tuple(sorted((p,item.value) for p,item in zip(co,attr.data)))
        require((tuple(sorted(co)),fs)==expected[:2] and
                persisted==tuple((p,mask) for p,mask,_ in expected[2]),
                "Dyntopo exit lost final topology or mask")
    before=live()
    require(dict((p,w) for p,w,_ in before[2])==seeded,"nonvacuous actual Dyntopo mask seed")
    if kind.startswith("dyntopo_refuse"):
        route=kind.rsplit("_",1)[1]
        op,kw=ref_operator(route)
        kw["space"]="LOCAL"
        error=""
        try:
            result=op("EXEC_DEFAULT",**kw)
        except RuntimeError as exc:
            error=str(exc)
            result={"CANCELLED"}
        marker="Dyntopo" if route=="topology" else "Usa una mesh"
        require(result=={"CANCELLED"} and marker in error and live()==before,
                "Dyntopo route-specific refusal changed authoritative BMesh")
        flush(before)
        return {"extension_exact":True,"extension_group":"F","refused":True,
                "dyntopo_bmesh_mask_exact":True,"persistent_refusal_exact":True}
    require(bpy.ops.ed.undo_push("EXEC_DEFAULT",True,message="SYM01 Dyntopo history baseline")=={"FINISHED"},
            "Dyntopo baseline")
    axis="XYZ".index(direction[-1])
    sign=-1 if direction.startswith("NEGATIVE") else 1
    expected,_=oracle(points,faces,axis,sign)
    bpy.context.scene.tool_settings.sculpt.symmetrize_direction=direction
    require(bpy.ops.sculpt.symmetrize("EXEC_DEFAULT",True,merge_tolerance=.0001)=={"FINISHED"},"Dyntopo Symmetrize")
    after=live()
    require(after!=before and Counter(after[0])==expected,"nonvacuous live Dyntopo reflection")
    new_masks={p:w for p,w,_ in after[2]}
    for p,w,_ in before[2]:
        if p[axis]*sign>0:
            require(new_masks[p]==w and new_masks[reflect(p,axis)]==w,
                    "independent Dyntopo forward donor mask mapping")
    from symfinal01_native02_history_trace import require_equal
    labels = ("coordinates", "oriented_faces", "vertex_mask_hidden", "edge_hidden", "face_hidden")
    for n in range(2):
        require(bpy.ops.ed.undo.poll(), "Dyntopo native Undo poll")
        require(bpy.ops.ed.undo("EXEC_DEFAULT",True)=={"FINISHED"}, "Dyntopo native Undo result")
        require_equal(before, live(), labels, "Dyntopo native Undo " + str(n))
        require(bpy.ops.ed.redo.poll(), "Dyntopo native Redo poll")
        require(bpy.ops.ed.redo("EXEC_DEFAULT",True)=={"FINISHED"}, "Dyntopo native Redo result")
        require_equal(after, live(), labels, "Dyntopo native Redo " + str(n))
    flush(after)
    return {"extension_exact":True,"extension_group":"F","undo_cycles":2,"redo_cycles":2,
            "dyntopo_bmesh_mask_exact":True,"persistent_exit_exact":True}


def topology_transition(obj,points,faces,direction):
    import bpy
    from run_full_bse_sym01_native import configure, oracle, cycle, reflect
    from full_bse_sym01_mask_native import read_mesh_state
    axis="XYZ".index(direction[-1])
    sign=-1 if direction.startswith("NEGATIVE") else 1
    expected_points,expected_faces=oracle(points,faces,axis,sign)
    # Poke the destination cap only, forcing a real change in cardinality.
    cap=next(f for f in faces if all(points[i][axis]*sign<0 for i in f))
    center=tuple(sum(points[i][j] for i in cap)/len(cap) for j in range(3))
    pts=points+[center]
    fs=[f for f in faces if f!=cap]+[(cap[i],cap[(i+1)%4],len(points)) for i in range(4)]
    mesh=obj.data
    mesh.clear_geometry()
    mesh.from_pydata(pts,[],fs)
    mesh.update()
    channels(mesh)
    def records(m):
        co=tuple(tuple(v.co) for v in m.vertices)
        facekeys=[cycle([co[i] for i in f.vertices]) for f in m.polygons]
        point={p:(m.attributes["sym01_d_point"].data[i].value,
                  tuple(m.color_attributes["sym01_d_color"].data[i].color))
               for i,p in enumerate(co)}
        edge={tuple(sorted(co[i] for i in e.vertices)):m.attributes["sym01_d_edge"].data[e.index].value
              for e in m.edges}
        face={k:m.attributes["sym01_d_face"].data[i].value for i,k in enumerate(facekeys)}
        uv={(facekeys[f.index],co[m.loops[i].vertex_index]):tuple(m.uv_layers["sym01_d_uv"].data[i].uv)
            for f in m.polygons for i in f.loop_indices}
        return co,facekeys,point,edge,face,uv
    before=records(mesh)
    configure(obj,"EDIT")
    require(bpy.ops.mesh.symmetrize(direction=direction,threshold=.0001)=={"FINISHED"},
            "topology transition Symmetrize")
    require(obj.mode=="EDIT","topology transition mode preserved")
    after=read_mesh_state(obj,records)
    require(Counter(after[0])==expected_points and Counter(after[1])==expected_faces and
            len(after[0])==len(before[0])-1,"independent topology transition")
    checked=[0,0,0,0]
    for p,v in before[2].items():
        if p[axis]*sign>0:
            require(after[2][p]==v and after[2][reflect(p,axis)]==v,"point/color forward mapping")
            checked[0]+=1
    for edge,v in before[3].items():
        if all(p[axis]*sign>0 for p in edge):
            mirror=tuple(sorted(reflect(p,axis) for p in edge))
            require(after[3][edge]==v and after[3][mirror]==v,"edge forward mapping")
            checked[1]+=1
    for face,v in before[4].items():
        if all(p[axis]*sign>0 for p in face):
            mirror=cycle([reflect(p,axis) for p in reversed(face)])
            require(after[4][face]==v and after[4][mirror]==v,"face forward mapping")
            checked[2]+=1
            for p in face:
                uv=before[5][face,p]
                require(after[5][face,p]==uv and after[5][mirror,reflect(p,axis)]==uv,
                        "corner UV forward mapping")
                checked[3]+=1
    require(checked==[4,4,1,4],"nonvacuous forward mapping coverage")
    return {"extension_exact":True,"extension_group":"F","forward_cap_channels":checked}


def topology_band(obj,kind,context):
    """Actual protected transition wrapper, independent frozen-face/channel witness."""
    import bpy
    import bmesh
    from mathutils import Matrix, Vector
    from run_full_bse_sym01_native import configure, initialize_background_undo, cycle, phase
    from full_bse_sym01_mask_native import script_provenance, read_mesh_state
    reference=kind=="topology_band_reference"
    refused=kind=="topology_band_open"
    frame=(Matrix.Translation((.2,-.15,.1))@Matrix.Rotation(.35,4,"Z")
           if reference else Matrix.Identity(4))
    bm=bmesh.new()
    try:
        bmesh.ops.create_uvsphere(bm,u_segments=40,v_segments=24,radius=1.)
        uv=bm.loops.layers.uv.new("SYM01_BAND_UV")
        mask=bm.verts.layers.float.new(".sculpt_mask")
        point=bm.verts.layers.float.new("sym01_band_point")
        face=bm.faces.layers.int.new("sym01_band_face")
        for v in bm.verts:
            v[mask]=1. if v.co.x>0 and v.co.z>.35 else 0.
            v[point]=v.co.z*.123
            if v.co.x>0:
                v.co.x*=1.+.1*math.sin(v.co.z*15.)
        bmesh.ops.triangulate(bm,faces=[f for f in bm.faces
                                      if all(v.co.x<-.2 and v.co.z<-.3 for v in f.verts)])
        if refused:
            opened=next(f for f in bm.faces if all(v.co.x<-.2 for v in f.verts))
            bm.faces.remove(opened)
            require(any(e.is_boundary for e in bm.edges),"open fixture")
        for v in bm.verts:
            v.co=frame@v.co
            v.select_set(True)
        for i,f in enumerate(bm.faces):
            f[face]=i+1
            f.select_set(True)
            f.smooth=True
            for loop in f.loops:
                loop[uv].uv=(loop.vert.co.y*.3,loop.vert.co.z*.4)
        bm.to_mesh(obj.data)
    finally:
        bm.free()
    obj.data.update()
    settings=obj.sculpt_symref_preview
    settings.edit_direction="X"
    settings.edit_selected_only=False
    settings.anchored=False
    obj.sculpt_symmetry_reference_location=frame.translation+(
        frame.to_3x3()@Vector((.035,0.,0.)) if reference else Vector((0.,0.,0.)))
    obj.sculpt_symmetry_reference_rotation=frame.to_euler("XYZ")
    obj.sculpt_symmetry_reference_valid=True
    obj.sculpt_symmetry_routing_valid=True
    def state():
        return read_mesh_state(obj, state_mesh)

    def state_mesh(m):
        co=tuple(tuple(v.co) for v in m.vertices)
        masks=tuple(v.value for v in m.attributes[".sculpt_mask"].data)
        marks=tuple(v.value for v in m.attributes["sym01_band_point"].data)
        face_values=m.attributes["sym01_band_face"].data
        uvs=m.uv_layers["SYM01_BAND_UV"].data
        require(len(masks)==len(marks)==len(co) and
                len(face_values)==len(m.polygons) and len(uvs)==len(m.loops),
                "band channel cardinality")
        require(len(set(co))==len(co),"unique band fixture coordinates")
        fs=[]
        fixed=[]
        for f in m.polygons:
            key=cycle([co[i] for i in f.vertices])
            record=(cycle([(co[m.loops[i].vertex_index],
                            masks[m.loops[i].vertex_index],marks[m.loops[i].vertex_index],
                            tuple(uvs[i].uv)) for i in f.loop_indices]),
                    face_values[f.index].value,bool(f.use_smooth))
            fs.append((key,record))
            if any(masks[i]>1e-6 for i in f.vertices):
                fixed.append(record)
        return tuple(sorted(co)),tuple(sorted(fs)),tuple(sorted(fixed))
    before=state()
    inverse=frame.inverted()
    target_cap={p for p in before[0] if (inverse@Vector(p)).x<-.1
                and (inverse@Vector(p)).z>.7}
    require(before[2] and target_cap,"nonvacuous protected band fixture")
    initialize_background_undo()
    configure(obj,context)
    if context=="EDIT":
        require(state()==before,"band Edit entry changed fixture")
    phase("TOPOLOGY_BAND_BEGIN")
    error=""
    try:
        result=bpy.ops.mesh.symmetrize_reference_preview("EXEC_DEFAULT",
              space="REFERENCE" if reference else "LOCAL",respect_mask=True,transition_width=.25)
    except RuntimeError as exc:
        error=str(exc)
        result={"CANCELLED"}
    require(result==({"CANCELLED"} if refused else {"FINISHED"}),
            "protected band outcome "+repr(result)+" "+error)
    require(obj.mode==("EDIT" if context=="EDIT" else "SCULPT"),"band mode preserved")
    require(bpy.ops.object.mode_set(mode="OBJECT")=={"FINISHED"},"flush protected band")
    bpy.context.view_layer.update()
    after=state()
    if refused:
        require("closed manifold" in error and after==before,
                "open-band specific refusal changed persistent state")
    else:
        require(after[0]!=before[0] and after[1]!=before[1],"nonvacuous band topology change")
        require(after[2]==before[2],"protected faces/point values/masks/corner UV changed")
        require(target_cap.issubset(set(after[0])),"masked donor overwritten destination")
        edges=Counter((k[i],k[(i+1)%len(k)]) for k,_ in after[1] for i in range(len(k)))
        require(all(n==1 and edges[(b,a)]==1 for (a,b),n in edges.items()),
                "band oriented closed manifold")
        require(all(record[2] for _,record in after[1]),"band smooth shading lost")
    phase("TOPOLOGY_BAND_END")
    return {"extension_exact":True,"extension_group":"F","band_refused":refused,
            "band_protected_faces":len(before[2]),"band_target_cap":len(target_cap),
            "band_channels_exact":True,"installed_script_provenance":script_provenance()}


def run(obj,points,faces,kind,context,direction):
    require((kind,context,direction) in cases(),"extension lane identity")
    if kind in D_CASES:
        return reference_case(obj,points,kind,context)
    if kind in E_CASES:
        return detail_case(obj,kind)
    if kind=="topology_transition":
        return topology_transition(obj,points,faces,direction)
    if kind.startswith("topology_band_"):
        return topology_band(obj,kind,context)
    return dyntopo_case(obj,points,faces,kind,direction)

def detail_fingerprint_evidence(lines, scenario):
    """Parse two ordered native original-master audit groups; no evaluated proxy."""
    wanted=("OPMATRIX_E_BEFORE","OPMATRIX_E_AFTER")
    groups={}
    current=None
    for line in lines:
        if line.startswith("[MULTIRES_AUDIT_BEGIN] "):
            label=json.loads(line.split(" ",1)[1])
            require(current is None,"nested native fingerprint")
            if label in wanted:
                require(label not in groups,"duplicate native fingerprint")
                current=label
                groups[label]={"layers":{}}
        elif current is not None and line.startswith("[MULTIRES_LAYER_AUDIT] "):
            row=json.loads(line.split(" ",1)[1])
            require(row["name"] not in groups[current]["layers"],"duplicate native layer")
            require(row["payload_read"]==1 and row["invalid"]==0,"invalid native payload")
            groups[current]["layers"][row["name"]]=row
        elif current is not None and line.startswith("[MULTIRES_BASE_AUDIT] "):
            row=json.loads(line.split(" ",1)[1])
            require(row["label"]==current and row["invalid"]==0 and row["layers"]==2
                    and row["top"]==3 and row["corners"]==40,"native base audit identity")
            groups[current]["base"]=row
            current=None
    require(current is None and tuple(groups)==wanted,"incomplete ordered native fingerprints")
    a,b=(groups[k] for k in wanted)
    require(set(a["layers"])==set(b["layers"])=={"SYM01_ACTIVE","SYM01_OTHER"},
            "native retained layer identities")
    for key in ("native_hash","native_words","cage_hash","metadata_hash",
                "mask_base_hash","mask_master_hash","visibility_base_hash","visibility_master_hash"):
        require(a["base"][key]==b["base"][key],"native master changed: "+key)
    require(a["layers"]["SYM01_OTHER"]==b["layers"]["SYM01_OTHER"],
            "retained original layer payload fingerprint changed")
    old,new=(z["layers"]["SYM01_ACTIVE"] for z in (a,b))
    require(all(old[k]==new[k] for k in old if k!="grids_hash"),"active metadata/L0 changed")
    refused=scenario in ("full","hidden","zero")
    require((old["grids_hash"]==new["grids_hash"]) is refused,
            "active High fingerprint change/refusal")
    return {"retained_high_l0_hash_exact":True,"original_grid_mask_hash_exact":True,
            "active_high_hash_changed":not refused}
