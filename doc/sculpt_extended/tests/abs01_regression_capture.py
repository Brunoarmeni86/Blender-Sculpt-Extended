"""Native AUDIT03 capture helper for BUILD08, called from idle GUI timers."""
import bpy
import hashlib
import json
import os
import struct
from pathlib import Path
from perf_ab02_native_surface import compare

def capture(directory, label):
    profile = os.environ["BSE_ABS_PROFILE"]
    expected, expected_sha, observation = {
        "A": ("f2aecc1a7e2fafed6c26c957d97b8e5ff504eeb7", "03c6bc185e2032199069f374fd94e81bf0e5cd15d3738455068afe5c9ca7ab4f", "0"),
        "B": ("d848431385ae05016e120271c29707087d104d37", "cd960cfdd216d1caa72ca75b86a5b1e858b0de1534023b55c78d7f4f40717da1", "0"),
        "C": ("d848431385ae05016e120271c29707087d104d37", "cd960cfdd216d1caa72ca75b86a5b1e858b0de1534023b55c78d7f4f40717da1", "1"),
    }[profile]
    if os.environ.get("BLENDER_SCULPT_WEIGHT_ABSOLUTE_V01") != observation:
        raise RuntimeError("observation mismatch")
    actual = bpy.app.build_hash.decode("ascii").lower()
    executable = Path(bpy.app.binary_path)
    digest = hashlib.sha256()
    with executable.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    sha = digest.hexdigest()
    print("AB02_BUILD_ID", json.dumps(dict(expected=expected, actual=actual,
          executable=str(executable), sha256=sha)), flush=True)
    if sha != expected_sha:
        raise RuntimeError("unexpected executable SHA256")
    if len(actual) not in (12, 40) or not expected.startswith(actual):
        raise RuntimeError("unexpected build: expected "+expected+" actual "+actual)
    if os.environ.get("BLENDER_MULTIRES_SURFACE_AUDIT03") != "1":
        raise RuntimeError("AUDIT03 disabled")
    obj = bpy.context.object
    if obj is None or obj.type != "MESH" or obj.mode != "SCULPT":
        raise RuntimeError("active Sculpt mesh required")
    mods = [m for m in obj.modifiers if m.type == "MULTIRES"]
    if len(mods) != 1:
        raise RuntimeError("one Multires modifier required")
    mod = mods[0]
    mesh = obj.data
    topology = hashlib.sha256()
    for poly in mesh.polygons:
        topology.update(struct.pack("<Q", len(poly.vertices)))
        for v in poly.vertices:
            topology.update(struct.pack("<Q", v))
    identities = {}
    for name in (".sculpt_layer_vertex_id", ".sculpt_layer_corner_id_v2",
                 ".sculpt_layer_corner_prev_v2", ".sculpt_layer_corner_next_v2",
                 ".sculpt_layer_face_size_v2"):
        attr = mesh.attributes.get(name)
        if attr is None or attr.data_type != "INT":
            raise RuntimeError("missing identity attribute: "+name)
        digest = hashlib.sha256()
        for value in attr.data:
            digest.update(struct.pack("<q", value.value))
        identities[name] = [attr.domain, len(attr.data), digest.hexdigest()]
    state = dict(object=obj.name, mesh=mesh.name, modifier=mod.name,
                 topology=topology.hexdigest(), identities=identities,
                 corners=len(mesh.loops), total_levels=mod.total_levels,
                 sculpt_levels=mod.sculpt_levels,
                 active_layer=mod.active_sculpt_layer_index,
                 layers=[dict(uid=str(l.sculpt_uid), name=l.name, strength=l.strength,
                              visible=l.visible, group_id=l.group_id,
                              group_name=l.group_name,
                              group_hidden=l.group_hidden,
                              group_collapsed=l.group_collapsed,
                              residual_stage_count=l.residual_stage_count)
                         for l in mod.sculpt_layers])
    directory = Path(directory).resolve()
    directory.mkdir(parents=True, exist_ok=True)
    path = directory / (label+".mrgeo")
    receipt = directory / (label+".json")
    if path.exists() or receipt.exists():
        raise FileExistsError(label)
    window = bpy.context.window
    area = next(a for a in window.screen.areas if a.type == "VIEW_3D")
    region = next(r for r in area.regions if r.type == "WINDOW")
    with bpy.context.temp_override(window=window, area=area, region=region):
        result = bpy.ops.sculpt.multires_base_fingerprint(audit03_dump_path=str(path), label=label,
                                                        include_layer_payloads=True, include_surface=True)
    if result != {"FINISHED"}:
        raise RuntimeError("native capture refused")
    checked = compare(path, path)
    if checked["grids"] != state["corners"] or checked["level"] != state["sculpt_levels"]:
        raise RuntimeError("unexpected native surface extent")
    state["profile"] = profile
    state["build_sha256"] = sha
    state["surface"] = checked
    state["path"] = str(path)
    receipt.write_text(json.dumps(state, indent=2), encoding="utf-8")
    return state

def compare_states(a, b):
    for key in ("object","mesh","modifier","topology","identities","corners",
                "total_levels","sculpt_levels","active_layer","layers"):
        if a[key] != b[key]:
            raise RuntimeError("snapshot identity or metadata mismatch: "+key)
    return compare(a["path"], b["path"])
