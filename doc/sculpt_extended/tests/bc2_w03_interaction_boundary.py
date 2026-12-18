"""D5 boundary observations. RNA identity is not proof of native cache ownership."""
def observe(bpy):
    ob = bpy.context.active_object
    if ob is None or ob.type != "MESH":
        raise RuntimeError("active mesh missing")
    mesh = ob.data
    mods = [m for m in ob.modifiers if m.type == "MULTIRES"]
    return {
        "object": ob.name_full, "mesh": mesh.name_full,
        "object_pointer": ob.as_pointer(), "mesh_pointer": mesh.as_pointer(),
        "object_uid": getattr(ob, "session_uid", None),
        "mesh_uid": getattr(mesh, "session_uid", None),
        "users": mesh.users, "mode": ob.mode,
        "topology": [len(mesh.vertices), len(mesh.edges), len(mesh.polygons)],
        "multires": [{"name": m.name, "pointer": m.as_pointer(),
                      "level": m.sculpt_levels, "total": m.total_levels,
                      "layers": len(m.sculpt_layers)} for m in mods],
        "shape_keys": len(mesh.shape_keys.key_blocks) if mesh.shape_keys else 0,
    }

def compare(before, after):
    errors = []
    for key in ("object", "mesh", "topology", "users", "shape_keys"):
        if before[key] != after[key]:
            errors.append(key)
    def logical_mods(state):
        return [{k:v for k,v in m.items() if k != "pointer"} for m in state["multires"]]
    if logical_mods(before) != logical_mods(after):
        errors.append("multires")
    replacements = [k for k in ("object_pointer", "mesh_pointer", "object_uid", "mesh_uid")
                    if before[k] != after[k]]
    if [m["pointer"] for m in before["multires"]] != [m["pointer"] for m in after["multires"]]:
        replacements.append("modifier_pointer")
    return {"errors": errors, "identity_changes": replacements,
            "mode_transition": [before["mode"], after["mode"]],
            "cache_continuity_verified": False,
            "native_ownership_verified": False,
            "status": "FAIL" if errors else "REVIEW_REQUIRED"}
