"""PUBLIC03 functional smoke, two separate Blender processes for persistence.

Only deterministic small fixtures. No UI, broad format, or release claim.
"""
import argparse
import hashlib
import json
import math
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import stable01_public_functional_extra as extra
CASES = ("geometry", "animation", "rig", "obj", "compositor_vse", "eevee") + extra.CASES

def require(condition, message):
    if not condition:
        raise ValueError(message)

def near(a,b,tol=1e-5):
    return len(a)==len(b) and all(math.isfinite(x) and math.isfinite(y) and abs(x-y)<=tol for x,y in zip(a,b))

def sha(path):
    h=hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda:f.read(1024*1024),b""):
            h.update(chunk)
    return h.hexdigest()

def coordinates(mesh):
    return sorted(tuple(round(float(x),6) for x in v.co) for v in mesh.vertices)

def mesh_snapshot(bpy, obj):
    bpy.context.view_layer.update()
    ev=obj.evaluated_get(bpy.context.evaluated_depsgraph_get())
    mesh=ev.to_mesh()
    try:
        coords=coordinates(mesh)
        require(bool(coords) and all(math.isfinite(x) for v in coords for x in v),"bad evaluated mesh")
        return {"vertices":len(coords),"faces":len(mesh.polygons),
                "coords":[list(v) for v in coords]}
    finally:
        ev.to_mesh_clear()

def quad(bpy,name="PUBLIC03 Quad"):
    mesh=bpy.data.meshes.new(name)
    mesh.from_pydata([(-1,-1,0),(1,-1,0),(1,1,0),(-1,1,0)],[],[(0,1,2,3)])
    mesh.update()
    obj=bpy.data.objects.new(name,mesh)
    bpy.context.scene.collection.objects.link(obj)
    return obj

def active(bpy,obj):
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active=obj

def create(bpy,case,out):
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete(use_global=False)
    scene=bpy.context.scene
    if case in extra.CASES:
        extra.create(bpy,case,out)
    elif case=="geometry":
        obj=quad(bpy)
        mod=obj.modifiers.new("PUBLIC03 Simple","SUBSURF")
        mod.subdivision_type="SIMPLE"
        mod.levels=1
        mod.render_levels=1
        group=bpy.data.node_groups.new("PUBLIC03 Geometry","GeometryNodeTree")
        group.interface.new_socket(name="Geometry",in_out="INPUT",socket_type="NodeSocketGeometry")
        group.interface.new_socket(name="Geometry",in_out="OUTPUT",socket_type="NodeSocketGeometry")
        inp=group.nodes.new("NodeGroupInput")
        transform=group.nodes.new("GeometryNodeTransform")
        transform.inputs["Translation"].default_value=(2,3,4)
        output=group.nodes.new("NodeGroupOutput")
        group.links.new(inp.outputs["Geometry"],transform.inputs["Geometry"])
        group.links.new(transform.outputs["Geometry"],output.inputs["Geometry"])
        mod=obj.modifiers.new("PUBLIC03 Nodes","NODES")
        mod.node_group=group
    elif case=="animation":
        obj=quad(bpy)
        obj.shape_key_add(name="Basis")
        key=obj.shape_key_add(name="Lift")
        for p in key.data:
            p.co.z+=2
        for frame,value in ((1,0.0),(20,1.0)):
            key.value=value
            require(key.keyframe_insert(data_path="value",frame=frame),"shape key animation insertion failed")
            obj.location.x=3*value
            require(obj.keyframe_insert(data_path="location",frame=frame),"object animation insertion failed")
    elif case=="rig":
        obj=quad(bpy)
        data=bpy.data.armatures.new("PUBLIC03 Armature")
        rig=bpy.data.objects.new("PUBLIC03 Rig",data)
        scene.collection.objects.link(rig)
        active(bpy,rig)
        bpy.ops.object.mode_set(mode="EDIT")
        bone=data.edit_bones.new("Drive")
        bone.head=(0,0,0)
        bone.tail=(0,1,0)
        bpy.ops.object.mode_set(mode="OBJECT")
        group=obj.vertex_groups.new(name="Drive")
        group.add(list(range(4)),1.0,"REPLACE")
        mod=obj.modifiers.new("PUBLIC03 Skin","ARMATURE")
        mod.object=rig
        rig.pose.bones["Drive"].location=(1,0,0)
    elif case=="obj":
        obj=quad(bpy)
        active(bpy,obj)
        path=out/"fixture.obj"
        result=bpy.ops.wm.obj_export(filepath=str(path),export_selected_objects=True)
        require("FINISHED" in result and path.is_file() and path.stat().st_size>0,"OBJ export failed")
        bpy.data.objects.remove(obj,do_unlink=True)
        require("FINISHED" in bpy.ops.wm.obj_import(filepath=str(path)),"OBJ import failed")
        objects=[o for o in scene.objects if o.type=="MESH"]
        require(len(objects)==1,"OBJ import object count")
        objects[0].name="PUBLIC03 Quad"
    elif case=="compositor_vse":
        group=bpy.data.node_groups.new("PUBLIC03 Compositor","CompositorNodeTree")
        group.interface.new_socket(name="Image",in_out="OUTPUT",socket_type="NodeSocketColor")
        layers=group.nodes.new("CompositorNodeRLayers")
        output=group.nodes.new("NodeGroupOutput")
        group.links.new(layers.outputs["Image"],output.inputs["Image"])
        scene.compositing_node_group=group
        editor=scene.sequence_editor_create()
        strip=editor.strips.new_effect(name="PUBLIC03 Color",type="COLOR",channel=1,frame_start=1,length=24)
        strip.color=(.2,.4,.6)
    elif case=="eevee":
        from stable01_public_render_smoke import scene_setup
        scene=scene_setup(bpy,"basic")
        scene.render.engine="BLENDER_EEVEE"
        scene.render.use_sequencer=False
    else:
        raise ValueError(case)

def inspect(bpy,case):
    scene=bpy.context.scene
    if case in extra.CASES:
        return extra.inspect(bpy,case)
    if case in ("geometry","animation","rig","obj"):
        obj=bpy.data.objects["PUBLIC03 Quad"]
        if case=="geometry":
            s=mesh_snapshot(bpy,obj)
            require(s["vertices"]==9 and s["faces"]==4,"subdivision result")
            expected=sorted([list((x,y,4.0)) for x in (1.,2.,3.) for y in (2.,3.,4.)])
            require(all(near(x,y) for x,y in zip(s["coords"],expected)),"Geometry Nodes translation")
            require([m.type for m in obj.modifiers]==["SUBSURF","NODES"],"modifier order")
            return s
        if case=="animation":
            frames=[]
            for frame,x,z in ((1,0.,0.),(20,3.,2.)):
                scene.frame_set(frame)
                s=mesh_snapshot(bpy,obj)
                require(s["vertices"]==4 and s["faces"]==1,"animated mesh topology")
                require(all(abs(v[2]-z)<1e-5 for v in s["coords"]),"shape key evaluation")
                require(abs(obj.evaluated_get(bpy.context.evaluated_depsgraph_get()).location.x-x)<1e-5,"object animation evaluation")
                require(abs(obj.data.shape_keys.key_blocks["Lift"].value-z/2)<1e-5,"key animation evaluation")
                frames.append({"frame":frame,"location_x":x,"mesh":s})
            return {"frames":frames}
        s=mesh_snapshot(bpy,obj)
        require(s["vertices"]==4 and s["faces"]==1,"mesh topology")
        shift=1. if case=="rig" else 0.
        expected=sorted([[x+shift,y,0.] for x in (-1.,1.) for y in (-1.,1.)])
        require(all(near(x,y) for x,y in zip(s["coords"],expected)),"rig deformation or OBJ coordinates")
        if case=="rig":
            require(obj.modifiers[0].object.name=="PUBLIC03 Rig","armature linkage")
        return s
    if case=="compositor_vse":
        group=scene.compositing_node_group
        require(group is not None and group.bl_idname=="CompositorNodeTree","compositor group missing")
        require(len(group.links)==1,"compositor link count")
        link=group.links[0]
        require(link.from_node.bl_idname=="CompositorNodeRLayers" and link.to_node.bl_idname=="NodeGroupOutput","compositor link")
        strip=scene.sequence_editor.strips["PUBLIC03 Color"]
        require(strip.type=="COLOR" and strip.channel==1 and strip.frame_final_start==1 and strip.frame_final_duration==24,"VSE strip")
        require(near(list(strip.color),[.2,.4,.6]),"VSE color")
        return {"compositor_links":1,"strip_type":strip.type,"duration":int(strip.frame_final_duration),
                "color":[round(x,6) for x in strip.color]}
    if case=="eevee":
        require(scene.render.engine=="BLENDER_EEVEE" and scene.camera is not None,"Eevee scene")
        require(scene.render.resolution_x==96 and scene.render.resolution_y==96,"Eevee extent")
        return {"engine":scene.render.engine,"camera":scene.camera.name,"object_count":len(scene.objects)}
    raise ValueError(case)

def selftest():
    assert near([1,2],[1,2.000001])
    assert not near([1],[float("nan")])
    assert not near([1],[1,2])
    assert not near([1],[1.1])
    print("PUBLIC03_NUMERIC_CONTRACT_OK")

def run(a):
    import bpy
    require(all((a.case,a.phase,a.out,a.expect_commit,a.expect_binary_sha256)),"missing arguments")
    if a.phase=="create":
        a.out.mkdir(parents=True,exist_ok=False)
    else:
        require(a.out.is_dir(),"missing case directory")
    receipt=a.out/(a.phase+".json")
    require(not receipt.exists(),"receipt already exists")
    result={"case":a.case,"phase":a.phase,"result":"FAILED","release_authorized":False}
    try:
        result["build_hash"]=bpy.app.build_hash.decode("ascii")
        result["binary_sha256"]=sha(bpy.app.binary_path)
        result["harness_sha256"]=sha(__file__)
        result["extra_harness_sha256"]=sha(extra.__file__)
        result["render_harness_sha256"]=sha(Path(__file__).with_name("stable01_public_render_smoke.py"))
        require(len(result["build_hash"])>=7 and a.expect_commit.lower().startswith(result["build_hash"].lower()),"source mismatch")
        require(result["binary_sha256"].lower()==a.expect_binary_sha256.lower(),"binary mismatch")
        blend=a.out/"fixture.blend"
        if a.phase=="create":
            create(bpy,a.case,a.out)
            result["snapshot"]=inspect(bpy,a.case)
            bpy.context.preferences.filepaths.save_version=0
            require("FINISHED" in bpy.ops.wm.save_as_mainfile(filepath=str(blend.resolve())),"save failed")
            result["blend_sha256"]=sha(blend)
            result["result"]="CREATE_PASS"
        else:
            before=json.loads((a.out/"create.json").read_text(encoding="utf-8"))
            require(before["result"]=="CREATE_PASS" and before["case"]==a.case,"create receipt missing")
            for key in ("build_hash","binary_sha256","harness_sha256","extra_harness_sha256","render_harness_sha256"):
                require(before[key]==result[key],"identity mismatch "+key)
            require(sha(blend)==before["blend_sha256"],"fixture modified")
            require("FINISHED" in bpy.ops.wm.open_mainfile(filepath=str(blend.resolve()),load_ui=False),"reopen failed")
            result["snapshot"]=inspect(bpy,a.case)
            require(before["snapshot"]==result["snapshot"],"persistence snapshot mismatch")
            if a.case=="eevee":
                from stable01_public_render_smoke import validate_pixels
                output=a.out/"eevee.exr"
                bpy.context.scene.render.filepath=str(output.resolve())
                start=time.perf_counter()
                require("FINISHED" in bpy.ops.render.render(write_still=True) and output.is_file(),"Eevee render failed")
                result["render_seconds"]=time.perf_counter()-start
                img=bpy.data.images.load(str(output.resolve()),check_existing=False)
                result["image"]=validate_pixels(list(img.pixels),*img.size)
                result["image_sha256"]=sha(output)
            if a.case in extra.CASES:
                result["native_checks"]=extra.native_after_reopen(bpy,a.case,a.out)
            result["blend_sha256"]=sha(blend)
            require(result["blend_sha256"]==before["blend_sha256"],"fixture changed during reopen")
            result["result"]="REOPEN_PASS"
    except Exception as exc:
        result["error"]=repr(exc)
        raise
    finally:
        receipt.write_text(json.dumps(result,indent=2),encoding="utf-8")
        print("PUBLIC03_RECEIPT",result["result"])

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--self-test",action="store_true")
    p.add_argument("--case",choices=CASES)
    p.add_argument("--phase",choices=("create","reopen"))
    p.add_argument("--out",type=Path)
    p.add_argument("--expect-commit")
    p.add_argument("--expect-binary-sha256")
    a=p.parse_args(sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else sys.argv[1:])
    if a.self_test:
        selftest()
    else:
        run(a)

if __name__=="__main__":
    main()
