"""PUBLIC03-B small interchange, compositor, video and addon fixtures."""
import math
import sys
import hashlib
from pathlib import Path

CASES=("fbx","gltf","usd","compositor_render","vse_video","python_addon")
FORMATS=("fbx","gltf","usd")
POINTS=((-1.,0.,0.),(1.,0.,0.),(.25,1.5,.5))
ADDON_NAME="bse_public03_fixture_addon"
ADDON_SOURCE="""bl_info = {"name":"PUBLIC03 Fixture","version":(1,0,0),"blender":(5,0,0),"category":"Object"}
import bpy
class PUBLIC03_OT_probe(bpy.types.Operator):
    bl_idname="object.public03_probe"
    bl_label="PUBLIC03 Probe"
    def execute(self, context):
        context.scene["public03_addon_value"]=37
        return {"FINISHED"}
def register():
    bpy.utils.register_class(PUBLIC03_OT_probe)
def unregister():
    bpy.utils.unregister_class(PUBLIC03_OT_probe)
"""

def require(value,message):
    if not value:
        raise ValueError(message)

def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def close(a,b,tol=2e-5):
    return len(a)==len(b) and all(math.isfinite(x) and math.isfinite(y) and abs(x-y)<=tol for x,y in zip(a,b))

def addon_probe(bpy,out,create):
    import addon_utils
    path=out/(ADDON_NAME+".py")
    if create:
        path.write_text(ADDON_SOURCE,encoding="utf-8")
    require(path.read_text(encoding="utf-8")==ADDON_SOURCE,"addon fixture changed")
    sys.path.insert(0,str(out.resolve()))
    try:
        require(addon_utils.enable(ADDON_NAME,default_set=False,persistent=False) is not None,"addon enable failed")
        try:
            require(addon_utils.check(ADDON_NAME)[1],"addon not registered")
            require("FINISHED" in bpy.ops.object.public03_probe(),"addon operator failed")
            require(bpy.context.scene.get("public03_addon_value")==37,"addon result wrong")
        finally:
            addon_utils.disable(ADDON_NAME,default_set=False)
        require(not addon_utils.check(ADDON_NAME)[1],"addon remained enabled")
    finally:
        sys.path.remove(str(out.resolve()))

def format_fixture(bpy,case,out):
    import addon_utils
    scene=bpy.context.scene
    mesh=bpy.data.meshes.new("PUBLIC03 Interchange")
    mesh.from_pydata(POINTS,[],[(0,1,2)])
    mesh.update()
    uv=mesh.uv_layers.new(name="UVMap")
    for item,value in zip(uv.data,((.1,.2),(.8,.3),(.45,.9))):
        item.uv=value
    obj=bpy.data.objects.new("PUBLIC03 Interchange",mesh)
    scene.collection.objects.link(obj)
    bpy.context.view_layer.objects.active=obj
    obj.select_set(True)
    if case=="fbx":
        require(addon_utils.enable("io_scene_fbx",default_set=False) is not None,"FBX addon unavailable")
        path=out/"fixture.fbx"
        export=bpy.ops.export_scene.fbx(filepath=str(path),use_selection=True)
    elif case=="gltf":
        require(addon_utils.enable("io_scene_gltf2",default_set=False) is not None,"glTF addon unavailable")
        path=out/"fixture.glb"
        export=bpy.ops.export_scene.gltf(filepath=str(path),export_format="GLB",use_selection=True)
    else:
        path=out/"fixture.usdc"
        export=bpy.ops.wm.usd_export(filepath=str(path),selected_objects_only=True)
    require("FINISHED" in export and path.is_file() and path.stat().st_size>0,"export failed")
    bpy.data.objects.remove(obj,do_unlink=True)
    if case=="fbx":
        imported=bpy.ops.import_scene.fbx(filepath=str(path))
    elif case=="gltf":
        imported=bpy.ops.import_scene.gltf(filepath=str(path))
    else:
        imported=bpy.ops.wm.usd_import(filepath=str(path))
    require("FINISHED" in imported,"import failed")
    objects=[o for o in scene.objects if o.type=="MESH"]
    require(len(objects)==1,"interchange mesh count")
    objects[0].name="PUBLIC03 Interchange"

def format_snapshot(bpy):
    obj=bpy.data.objects["PUBLIC03 Interchange"]
    bpy.context.view_layer.update()
    mesh=obj.data
    require(len(mesh.vertices)==3 and len(mesh.polygons)==1 and len(mesh.polygons[0].vertices)==3,"triangle topology")
    coords=sorted([tuple(obj.matrix_world@v.co) for v in mesh.vertices])
    expected=sorted(POINTS)
    require(all(close(a,b) for a,b in zip(coords,expected)),"world-space coordinate drift")
    require(mesh.uv_layers.active is not None,"UV layer missing")
    # Compare UV per world-space vertex rather than polygon ordering.
    uv=mesh.uv_layers.active
    pairs=[]
    for loop in mesh.loops:
        pos=tuple(obj.matrix_world@mesh.vertices[loop.vertex_index].co)
        pairs.append((pos,tuple(uv.data[loop.index].uv)))
    pairs.sort()
    expected_uv=sorted(zip(POINTS,((.1,.2),(.8,.3),(.45,.9))))
    require(all(close(p,q) and close(u,v) for (p,u),(q,v) in zip(pairs,expected_uv)),"UV drift")
    return {"world_coords":[[round(x,5) for x in p] for p in coords],
            "uv":[[round(x,5) for x in u] for _,u in pairs],"faces":1}

def create(bpy,case,out):
    scene=bpy.context.scene
    if case in FORMATS:
        format_fixture(bpy,case,out)
    elif case=="compositor_render":
        from stable01_public_render_smoke import scene_setup
        scene=scene_setup(bpy,"basic")
        scene.cycles.device="CPU"
        scene.render.use_sequencer=False
        scene.render.use_compositing=True
        scene.render.compositor_device="CPU"
        group=bpy.data.node_groups.new("PUBLIC03 Exposure","CompositorNodeTree")
        group.interface.new_socket(name="Image",in_out="OUTPUT",socket_type="NodeSocketColor")
        layers=group.nodes.new("CompositorNodeRLayers")
        exposure=group.nodes.new("CompositorNodeExposure")
        exposure.inputs["Exposure"].default_value=1.
        output=group.nodes.new("NodeGroupOutput")
        group.links.new(layers.outputs["Image"],exposure.inputs["Image"])
        group.links.new(exposure.outputs["Image"],output.inputs["Image"])
        scene.compositing_node_group=group
    elif case=="vse_video":
        scene.render.resolution_x=96
        scene.render.resolution_y=96
        scene.render.resolution_percentage=100
        scene.render.fps=24
        scene.frame_start=1
        scene.frame_end=4
        scene.render.use_sequencer=True
        scene.render.use_compositing=False
        ed=scene.sequence_editor_create()
        red=ed.strips.new_effect(name="PUBLIC03 Red",type="COLOR",channel=1,frame_start=1,length=2)
        green=ed.strips.new_effect(name="PUBLIC03 Green",type="COLOR",channel=1,frame_start=3,length=2)
        red.color=(.8,.05,.05)
        green.color=(.05,.8,.05)
    elif case=="python_addon":
        addon_probe(bpy,out,True)

def inspect(bpy,case):
    scene=bpy.context.scene
    if case in FORMATS:
        return format_snapshot(bpy)
    if case=="compositor_render":
        group=scene.compositing_node_group
        require(group is not None and len(group.links)==2,"exposure graph")
        exposure=next(n for n in group.nodes if n.bl_idname=="CompositorNodeExposure")
        require(exposure.inputs["Exposure"].default_value==1. and scene.render.use_compositing,"exposure state")
        return {"exposure":1,"links":2,"device":scene.render.compositor_device}
    if case=="vse_video":
        strips=scene.sequence_editor.strips
        result=[]
        for name,start,color in (("PUBLIC03 Red",1,(.8,.05,.05)),("PUBLIC03 Green",3,(.05,.8,.05))):
            strip=strips[name]
            require(strip.frame_final_start==start and strip.frame_final_duration==2 and close(list(strip.color),color),"color strip mismatch")
            result.append({"name":name,"start":start,"length":2,"color":list(color)})
        return {"strips":result,"frames":[scene.frame_start,scene.frame_end]}
    if case=="python_addon":
        require(scene.get("public03_addon_value")==37,"addon result not persisted")
        return {"addon_value":37}
    raise ValueError(case)

def render_image(bpy,scene,path):
    scene.render.image_settings.media_type="IMAGE"
    scene.render.image_settings.file_format="OPEN_EXR"
    scene.render.image_settings.color_mode="RGBA"
    scene.render.image_settings.color_depth="32"
    scene.render.filepath=str(path.resolve())
    require("FINISHED" in bpy.ops.render.render(write_still=True) and path.is_file(),"render failed")
    image=bpy.data.images.load(str(path.resolve()),check_existing=False)
    require(tuple(image.size)==(96,96),"image extent")
    pixels=list(image.pixels)
    require(len(pixels)==96*96*4 and all(math.isfinite(x) for x in pixels),"invalid pixels")
    bpy.data.images.remove(image)
    return pixels

def exposure_metrics(a,b):
    require(len(a)==len(b) and len(a)>0 and len(a)%4==0,"invalid exposure pair")
    rgb=[abs(y-2*x) for i,(x,y) in enumerate(zip(a,b)) if i%4!=3]
    scale=max(abs(x) for i,x in enumerate(a) if i%4!=3)
    alpha=max(abs(y-x) for i,(x,y) in enumerate(zip(a,b)) if i%4==3)
    require(scale>.05 and all(math.isfinite(x) for x in a+b),"degenerate exposure reference")
    # This is an analytical 2x relation on the same scene/device, not general image parity.
    require(max(rgb)<=max(1e-3,.002*scale) and alpha<=1e-4,"compositor exposure relation failed")
    return {"rgb_max_abs":max(rgb),"rgb_mean_abs":sum(rgb)/len(rgb),"alpha_max_abs":alpha}

def video_check(bpy,out):
    scene=bpy.context.scene
    scene.render.image_settings.media_type="VIDEO"
    scene.render.image_settings.file_format="FFMPEG"
    scene.render.ffmpeg.format="MPEG4"
    scene.render.ffmpeg.codec="H264"
    scene.render.filepath=str((out/"movie").resolve())
    require("FINISHED" in bpy.ops.render.render(animation=True),"video encode failed")
    movies=list(out.glob("movie*.mp4"))
    require(len(movies)==1 and movies[0].stat().st_size>0,"encoded movie missing")
    movie=movies[0]
    ed=scene.sequence_editor
    for strip in list(ed.strips):
        ed.strips.remove(strip)
    strip=ed.strips.new_movie(name="PUBLIC03 Decode",filepath=str(movie.resolve()),channel=1,frame_start=1)
    require(strip.frame_final_duration==4,"decoded frame count")
    means=[]
    for frame,channel in ((1,0),(4,1)):
        scene.frame_set(frame)
        pixels=render_image(bpy,scene,out/("decoded-%d.exr"%frame))
        rgb=[sum(pixels[i::4])/(96*96) for i in range(3)]
        require(rgb[channel]>.05 and all(rgb[channel]>2*rgb[i] for i in range(3) if i!=channel),"decoded frame color/order")
        means.append({"frame":frame,"rgb_mean":rgb})
    return {"movie_sha256":sha(movie),"bytes":movie.stat().st_size,"decoded_frames":4,"samples":means}

def native_after_reopen(bpy,case,out):
    if case=="compositor_render":
        scene=bpy.context.scene
        scene.render.use_compositing=False
        a=render_image(bpy,scene,out/"raw.exr")
        scene.render.use_compositing=True
        b=render_image(bpy,scene,out/"exposure.exr")
        return exposure_metrics(a,b)
    if case=="vse_video":
        return video_check(bpy,out)
    if case=="python_addon":
        addon_probe(bpy,out,False)
        return {"register_invoke_unregister":True,"module_sha256":sha(out/(ADDON_NAME+".py"))}
    return {}

def selftest():
    assert close([1],[1.000001])
    assert not close([1],[1.1])
    assert exposure_metrics([.2,.3,.4,1],[.4,.6,.8,1])["rgb_max_abs"]==0
    try:
        exposure_metrics([.2,.3,.4,1],[.2,.3,.4,1])
    except ValueError:
        pass
    else:
        raise AssertionError("unchanged compositor output accepted")
    print("PUBLIC03_B_CONTRACT_OK")

if __name__=="__main__":
    selftest()
