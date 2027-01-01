"""U10 final evaluated-surface witness; NOT a full CCG/Undo or viewport test.

Run only after time measurement, in a fresh Blender with the immutable L4 fixture.
No file saves. The diagnostic evaluates L4, not the full L6 grid.
"""
import array
import hashlib
import json
import os
import time
import bpy

obj = bpy.context.view_layer.objects.active
assert obj is not None and obj.type == "MESH" and obj.mode == "OBJECT"
mods = [m for m in obj.modifiers if m.type == "MULTIRES"]
assert len(mods) == 1 and mods[0].total_levels == 4
mod = mods[0]
# Bound the diagnostic separately from the benchmark. Refuse rather than allocate
# a high-density evaluated mesh when the fixture exceeds this scope.
assert len(obj.data.loops) <= 32768, "Fixture too large for bounded L4 witness"
for level in (5, 6):
    assert bpy.ops.object.multires_subdivide(modifier=mod.name) == {"FINISHED"}
    assert mod.total_levels == level
mod.levels = 4
start = time.perf_counter()
bpy.context.view_layer.update()
depsgraph = bpy.context.evaluated_depsgraph_get()
evaluated = obj.evaluated_get(depsgraph)
mesh = evaluated.to_mesh()
try:
    evaluation_seconds = time.perf_counter() - start
    assert len(mesh.vertices) <= 3_000_000 and len(mesh.loops) <= 12_000_000
    def digest(collection, prop, typecode, width=1):
        values = array.array(typecode, [0]) * (len(collection) * width)
        collection.foreach_get(prop, values)
        # Windows x64 little-endian arrays; keep the representation explicit.
        import sys
        assert values.itemsize == 4 and sys.byteorder == "little"
        return hashlib.sha256(memoryview(values).cast("B")).hexdigest()
    result = {
        "scope": "evaluated_object_L4_after_L6",
        "source": bpy.app.build_hash.decode(),
        "level": mod.levels,
        "total_levels": mod.total_levels,
        "vertices": len(mesh.vertices),
        "edges": len(mesh.edges),
        "loops": len(mesh.loops),
        "polygons": len(mesh.polygons),
        "positions_sha256": digest(mesh.vertices, "co", "f", 3),
        "edges_sha256": digest(mesh.edges, "vertices", "i", 2),
        "loop_vertices_sha256": digest(mesh.loops, "vertex_index", "i"),
        "polygon_starts_sha256": digest(mesh.polygons, "loop_start", "i"),
        "polygon_sizes_sha256": digest(mesh.polygons, "loop_total", "i"),
        "evaluation_seconds_diagnostic_only": evaluation_seconds,
    }
finally:
    evaluated.to_mesh_clear()
with open(os.environ["BSE_U10_SURFACE"], "w", encoding="utf-8") as f:
    json.dump(result, f, indent=2)
