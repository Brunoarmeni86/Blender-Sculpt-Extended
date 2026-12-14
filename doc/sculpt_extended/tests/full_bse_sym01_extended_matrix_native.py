# SPDX-License-Identifier: GPL-2.0-or-later
"""OPMATRIX D/E/F: isolated reference, legacy detail and Dyntopo witnesses."""
import math
from collections import Counter

ROUTES = ("shape", "topology")
D_CASES = tuple("reference_" + route + "_" + scenario for route in ROUTES
                for scenario in ("translated", "rotated", "combined")) + (
                    "reference_shape_selected", "reference_shape_hidden_destination",
                    "reference_shape_hidden_source")
E_CASES = tuple("detail_high_" + route + "_" + scenario
                for route in ("native", "reference") for scenario in ("unmasked", "half", "full"))
F_CASES = ("dyntopo_history", "dyntopo_refuse_shape", "dyntopo_refuse_topology",
           "topology_transition")


def cases():
    from run_full_bse_sym01_native import DIRECTIONS
    return ([(k, c, "NEGATIVE_X") for k in D_CASES
             for c in (("EDIT", "SCULPT") if k.endswith(("translated", "rotated", "combined"))
                       else ("EDIT",))] +
            [(k, "MULTIRES_L3", "NEGATIVE_X") for k in E_CASES] +
            [("dyntopo_history", "DYNTOPO", d) for d in DIRECTIONS] +
            [(k, "DYNTOPO", "NEGATIVE_X") for k in F_CASES if k.startswith("dyntopo_refuse")] +
            [("topology_transition", "EDIT", d) for d in DIRECTIONS])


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
    from full_bse_sym01_mask_native import script_provenance
    route, scenario = kind.removeprefix("reference_").split("_",1)
    angle = .61 if scenario in ("rotated","combined") else 0.
    offset = (.25,-.375,.5) if scenario in ("translated","combined") else (0.,0.,0.)
    mesh = obj.data
    channels(mesh)
    for i,v in enumerate(mesh.vertices):
        v.co = transform(points[i],angle,offset)
        mesh.attributes[".sculpt_mask"].data[i].value = .5 if points[i][0]>0 else 0.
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
    before=mesh_state(obj.data)
    op,kw=ref_operator(route)
    require(op.poll(),"reference operator poll")
    error=""
    try:
        result=op("EXEC_DEFAULT",**kw)
    except RuntimeError as exc:
        error=str(exc)
        result={"CANCELLED"}
    refused=scenario=="hidden_source"
    require(result==({"CANCELLED"} if refused else {"FINISHED"}),
            "reference outcome "+repr(result)+" "+error)
    require(obj.mode==("EDIT" if context=="EDIT" else "SCULPT"),"reference mode")
    if context=="EDIT":
        require(flags()==flags_before,"reference selection/visibility changed")
        require(obj.update_from_editmode(),"read Edit outcome")
    else:
        require(bpy.ops.object.mode_set(mode="OBJECT")=={"FINISHED"},"flush Sculpt")
    after=mesh_state(obj.data)
    if refused:
        require("Source is hidden" in error and after==before,"hidden-source refusal evidence")
    else:
        expected=tuple(transform((1.25,p[1],p[2]),angle,offset)
                       if p[0]>0 and i not in frozen else before[0][i]
                       for i,p in enumerate(points))
        require(all(near(a,b) for a,b in zip(after[0],expected)) and
                len(after[0])==len(expected),"independent transformed-plane geometry")
        require(any(not near(a,b,1e-4) for a,b in zip(after[0],before[0])),"vacuous reference")
        require(all(after[0][i]==before[0][i] for i,p in enumerate(points)
                    if p[0]<=0 or i in frozen),"source/protected coordinate bits")
        require(after[1:]==before[1:],"reference topology/channels changed")
    return {"extension_exact":True,"extension_group":"D","refused":refused,
            "protected_vertices":sorted(frozen),"installed_script_provenance":script_provenance()}


def detail_case(obj, kind):
    import bpy
    import os
    from full_bse_sym01_mask_native import script_provenance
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
    weights=(active.strength,other.strength)
    require(weights==(1.,1.),"unit fixture layer strengths")
    # Read independent evaluated layers, not a second invocation of the transfer kernel.
    def evaluated(a,o):
        active.strength=a
        other.strength=o
        bpy.context.view_layer.update()
        data=obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
        return tuple(tuple(v.co) for v in data.vertices)
    def lanes():
        base=evaluated(0.,0.)
        only_active=evaluated(1.,0.)
        only_other=evaluated(0.,1.)
        both=evaluated(*weights)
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
    before=snapshot(obj)
    initialize_background_undo()
    settings=obj.sculpt_symref_preview
    settings.edit_direction="-X"
    settings.anchored=False
    obj.sculpt_symmetry_reference_location=(0.,0.,0.)
    obj.sculpt_symmetry_reference_rotation=(0.,0.,0.)
    obj.sculpt_symmetry_reference_valid=True
    obj.sculpt_symmetry_routing_valid=True
    require(bpy.ops.object.mode_set(mode="SCULPT")=={"FINISHED"},"enter detail Sculpt")
    if scenario!="unmasked":
        require(bpy.ops.paint.mask_flood_fill(mode="VALUE",value=.5 if scenario=="half" else 1.)
                =={"FINISHED"},"actual grid-mask flood")
        require(bpy.ops.object.mode_set(mode="OBJECT")=={"FINISHED"},"flush grid mask")
        before=snapshot(obj)
        require(bpy.ops.object.mode_set(mode="SCULPT")=={"FINISHED"},"reenter detail Sculpt")
    bpy.context.view_layer.update()
    obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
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
    require(result==({"CANCELLED"} if scenario=="full" else {"FINISHED"}),
            "legacy detail outcome "+repr(result)+" "+error)
    require(obj.mode=="SCULPT","detail mode preserved")
    require(bpy.ops.object.mode_set(mode="OBJECT")=={"FINISHED"},"flush detail")
    after=snapshot(obj)
    new_base,new,new_other,new_both=lanes()
    require(new_base==base and new_other==old_other,"base or independent other layer changed")
    require(all(before[k]==after[k] for k in ("cage","faces","mask","layers","levels")),
            "legacy detail metadata changed")
    if scenario=="full":
        require(("No unmasked destination" in error or "fully masked" in error.lower()) and
                after==before and new==old and new_both==old_both,"full-mask detail refusal")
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
    return {"extension_exact":True,"extension_group":"E","other_evaluated_exact":True,
            "grid_mask_bytes_certified":False,"active_high_bytes_certified":False,
            "refused":scenario=="full","installed_script_provenance":script_provenance()}


def dyntopo_case(obj,points,faces,kind,direction):
    import bpy
    from run_full_bse_sym01_native import configure, initialize_background_undo, oracle, cycle
    initialize_background_undo()
    bpy.context.preferences.edit.undo_steps=32
    bpy.context.preferences.edit.undo_memory_limit=0
    configure(obj,"DYNTOPO")
    name=obj.name
    def live():
        current=bpy.context.active_object
        require(current.name==name and current.mode=="SCULPT" and
                current.use_dynamic_topology_sculpting,"live Dyntopo owner/mode")
        bpy.context.view_layer.update()
        m=current.evaluated_get(bpy.context.evaluated_depsgraph_get()).data
        co=tuple(tuple(v.co) for v in m.vertices)
        fs=tuple(cycle([co[i] for i in f.vertices]) for f in m.polygons)
        require(len(fs)==20 and all(len(f)==3 for f in fs),"evaluated live triangle witness")
        edges=Counter((f[i],f[(i+1)%3]) for f in fs for i in range(3))
        require(all(n==1 and edges[(b,a)]==1 for (a,b),n in edges.items()),
                "Dyntopo oriented manifold")
        return tuple(sorted(co)),tuple(sorted(fs))
    before=live()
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
                "Dyntopo route-specific refusal changed observed state")
        return {"extension_exact":True,"extension_group":"F","refused":True,
                "dyntopo_attribute_bytes_certified":False}
    require(bpy.ops.ed.undo_push(message="SYM01 Dyntopo history baseline")=={"FINISHED"},
            "Dyntopo baseline")
    axis="XYZ".index(direction[-1])
    sign=-1 if direction.startswith("NEGATIVE") else 1
    expected,_=oracle(points,faces,axis,sign)
    bpy.context.scene.tool_settings.sculpt.symmetrize_direction=direction
    require(bpy.ops.sculpt.symmetrize(merge_tolerance=.0001)=={"FINISHED"},"Dyntopo Symmetrize")
    after=live()
    require(after!=before and Counter(after[0])==expected,"nonvacuous live Dyntopo reflection")
    for _ in range(2):
        require(bpy.ops.ed.undo.poll() and bpy.ops.ed.undo()=={"FINISHED"} and live()==before,
                "Dyntopo native Undo")
        require(bpy.ops.ed.redo.poll() and bpy.ops.ed.redo()=={"FINISHED"} and live()==after,
                "Dyntopo native Redo")
    require(bpy.ops.sculpt.dynamic_topology_toggle()=={"FINISHED"},"Dyntopo exit")
    require(not bpy.context.active_object.use_dynamic_topology_sculpting,"Dyntopo disabled")
    require(bpy.ops.object.mode_set(mode="OBJECT")=={"FINISHED"},"flush transition")
    m=bpy.context.active_object.data
    co=tuple(tuple(v.co) for v in m.vertices)
    fs=tuple(sorted(cycle([co[i] for i in f.vertices]) for f in m.polygons))
    require((tuple(sorted(co)),fs)==after,"Dyntopo exit lost final topology")
    return {"extension_exact":True,"extension_group":"F","undo_cycles":2,"redo_cycles":2,
            "dyntopo_attribute_bytes_certified":False}


def topology_transition(obj,points,faces,direction):
    import bpy
    from run_full_bse_sym01_native import configure, oracle, cycle, reflect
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
    require(obj.update_from_editmode(),"read transitioned mesh")
    after=records(obj.data)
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


def run(obj,points,faces,kind,context,direction):
    require((kind,context,direction) in cases(),"extension lane identity")
    if kind in D_CASES:
        return reference_case(obj,points,kind,context)
    if kind in E_CASES:
        return detail_case(obj,kind)
    if kind=="topology_transition":
        return topology_transition(obj,points,faces,direction)
    return dyntopo_case(obj,points,faces,kind,direction)
