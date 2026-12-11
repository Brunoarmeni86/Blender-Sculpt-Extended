"""PUBLIC01: small real-render smoke on one explicitly configured Cycles device.

Invoke in a new factory-startup Blender process with --python-exit-code 1.
No production authorization, performance ranking or proof of actual GPU use
from preferences alone. Preserve --debug-cycles process logs for review.
"""
import argparse
import hashlib
import json
import math
import sys
import time
from pathlib import Path

BACKENDS = ("CPU", "CUDA", "OPTIX", "HIP", "HIPRT", "ONEAPI", "METAL")

def sha256(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()

def validate_pixels(pixels, width, height):
    if len(pixels) != width * height * 4 or width != 96 or height != 96:
        raise ValueError("unexpected image extent")
    if not all(math.isfinite(x) for x in pixels):
        raise ValueError("nonfinite image")
    luminance = [0.2126*pixels[i] + 0.7152*pixels[i+1] + 0.0722*pixels[i+2]
                 for i in range(0, len(pixels), 4)]
    span = max(luminance) - min(luminance)
    if span < 0.05 or max(luminance) < 0.05:
        raise ValueError("blank/degenerate image")
    return {"luminance_min": min(luminance), "luminance_max": max(luminance),
            "luminance_mean": sum(luminance)/len(luminance), "pixel_count": len(luminance)}

def selftest():
    assert validate_pixels([0,0,0,1,1,1,1,1]*(96*96//2),96,96)["pixel_count"] == 9216
    for p,w,h in [([0,0,0,1]*(96*96),96,96),([float("nan"),0,0,1]*(96*96),96,96),
                  ([1,1,1,1],1,1)]:
        try:
            validate_pixels(p,w,h)
        except ValueError:
            continue
        raise AssertionError("invalid image accepted")
    print("PUBLIC01_PIXEL_CONTRACT_OK")

def scene_setup(bpy):
    from mathutils import Vector
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete(use_global=False)
    scene = bpy.context.scene
    scene.render.engine = "CYCLES"
    scene.cycles.samples = 32
    scene.cycles.seed = 13
    scene.cycles.use_adaptive_sampling = False
    scene.cycles.use_denoising = False
    scene.render.resolution_x = 96
    scene.render.resolution_y = 96
    scene.render.resolution_percentage = 100
    scene.render.image_settings.file_format = "OPEN_EXR"
    scene.render.image_settings.color_mode = "RGBA"
    scene.render.image_settings.color_depth = "32"
    scene.render.film_transparent = False
    scene.world = bpy.data.worlds.new("PUBLIC01 World")
    scene.world.use_nodes = True
    scene.world.node_tree.nodes["Background"].inputs["Color"].default_value = (.12,.12,.12,1)
    scene.world.node_tree.nodes["Background"].inputs["Strength"].default_value = .35
    def material(obj, color, roughness, metallic=0):
        mat = bpy.data.materials.new(obj.name)
        mat.use_nodes = True
        bsdf = mat.node_tree.nodes.get("Principled BSDF")
        bsdf.inputs["Base Color"].default_value = color
        bsdf.inputs["Roughness"].default_value = roughness
        bsdf.inputs["Metallic"].default_value = metallic
        obj.data.materials.append(mat)
    bpy.ops.mesh.primitive_plane_add(size=12)
    material(bpy.context.object, (.35,.35,.35,1), .65)
    bpy.ops.mesh.primitive_uv_sphere_add(segments=32, ring_count=16, radius=.9, location=(-.95,0,.9))
    material(bpy.context.object, (.08,.35,.65,1), .25, .15)
    bpy.ops.mesh.primitive_cube_add(size=1.35, location=(.95,0,.675), rotation=(0,0,.3))
    material(bpy.context.object, (.65,.15,.06,1), .42)
    def aim(obj, point):
        obj.rotation_euler = (Vector(point)-obj.location).to_track_quat("-Z","Y").to_euler()
    bpy.ops.object.camera_add(location=(4,-7,4.2))
    scene.camera = bpy.context.object
    scene.camera.data.lens = 48
    aim(scene.camera,(0,0,.6))
    bpy.ops.object.light_add(type="AREA", location=(0,-2,5))
    light = bpy.context.object
    light.data.energy = 850
    light.data.shape = "DISK"
    light.data.size = 3
    aim(light,(0,0,0))
    return scene

def run(a):
    import bpy
    if not a.out or not a.backend or not a.expect_commit or not a.expect_binary_sha256:
        raise ValueError("out, backend, source pin and binary pin required")
    a.out.mkdir(parents=True, exist_ok=False)
    receipt = a.out / "receipt.json"
    result = {"backend":a.backend, "result":"FAILED", "actual_device_verified":False,
              "release_authorized":False, "build_hash":bpy.app.build_hash.decode("ascii"),
              "version":bpy.app.version_string, "binary_sha256":sha256(bpy.app.binary_path)}
    def save():
        receipt.write_text(json.dumps(result, indent=2),encoding="utf-8")
    try:
        if len(result["build_hash"]) < 7 or not a.expect_commit.lower().startswith(result["build_hash"].lower()):
            raise ValueError("binary source mismatch")
        if result["binary_sha256"].lower() != a.expect_binary_sha256.lower():
            raise ValueError("binary hash mismatch")
        scene = scene_setup(bpy)
        prefs = bpy.context.preferences.addons["cycles"].preferences
        if a.backend == "CPU":
            scene.cycles.device = "CPU"
        else:
            backend = "HIP" if a.backend == "HIPRT" else a.backend
            available = {x[0] for x in prefs.get_device_types(bpy.context)}
            if backend not in available:
                result["result"] = "BACKEND_UNAVAILABLE"
                return
            prefs.compute_device_type = backend
            prefs.get_devices_for_type(backend)
            devices = [d for d in prefs.devices if d.type == backend]
            result["discovered"] = [{"id":d.id,"name":d.name,"type":d.type} for d in devices]
            if not devices:
                result["result"] = "NO_DEVICE"
                return
            if a.device_id:
                devices = [d for d in devices if d.id == a.device_id]
            if len(devices) != 1:
                result["result"] = "DEVICE_SELECTION_REQUIRED"
                return
            selected = devices[0].id
            for device in prefs.devices:
                device.use = device.type == backend and device.id == selected
            result["selected"] = [{"id":d.id,"type":d.type,"name":d.name}
                                  for d in prefs.devices if d.use]
            if len(result["selected"]) != 1 or result["selected"][0]["id"] != selected:
                raise ValueError("device selection not exclusive")
            if backend == "HIP":
                prefs.use_hiprt = a.backend == "HIPRT"
                result["hiprt_requested"] = bool(prefs.use_hiprt)
            scene.cycles.device = "GPU"
        result["scene_device"] = scene.cycles.device
        result["result"] = "RENDER_STARTED"
        save()
        image_path = a.out / "smoke.exr"
        scene.render.filepath = str(image_path.resolve())
        start = time.perf_counter()
        status = bpy.ops.render.render(write_still=True)
        result["render_seconds"] = time.perf_counter() - start
        if "FINISHED" not in status or not image_path.is_file():
            raise ValueError("render did not finish")
        image = bpy.data.images.load(str(image_path.resolve()),check_existing=False)
        result["image"] = validate_pixels(list(image.pixels),*image.size)
        result["image_sha256"] = sha256(image_path)
        result["result"] = "RENDER_SMOKE_PASS"
    except Exception as exc:
        result["result"] = "FAILED"
        result["error"] = repr(exc)
        raise
    finally:
        save()
        print("PUBLIC01_RECEIPT", result["result"])

def main():
    p = argparse.ArgumentParser()
    p.add_argument("--self-test", action="store_true")
    p.add_argument("--backend", choices=BACKENDS)
    p.add_argument("--device-id")
    p.add_argument("--out",type=Path)
    p.add_argument("--expect-commit")
    p.add_argument("--expect-binary-sha256")
    args = sys.argv[sys.argv.index("--")+1:] if "--" in sys.argv else sys.argv[1:]
    a = p.parse_args(args)
    if a.self_test:
        selftest()
    else:
        run(a)

if __name__ == "__main__":
    main()
