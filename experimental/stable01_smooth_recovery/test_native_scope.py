"""Static scope/ownership checks; not a native compile."""
from pathlib import Path
root=Path(__file__).resolve().parents[2]
src=(root/"source/blender/editors/sculpt_paint/mesh/brushes/smooth.cc").read_text()
body=src.split("static bool try_stable01_smooth_cuda(",1)[1].split("#endif",1)[0]
for token in ("base_modifier(object)", "ss.shapekey_active", "ss.deform_modifiers_active",
              "BRUSH_SCULPT_SMOOTH_SHAPE_PRESERVE", "attr.mask[v] < 0.999f",
              "attr.hide_poly", "stable01_smooth::solve_cuda", "clip_and_lock_translations",
              "pos.deform(write_translations.as_mutable_span(),write_vertices.as_span())"):
    assert token in body, token
assert body.index("catch (...)") < body.index("pos.deform(")
assert body.count("pos.deform(")==1
assert "multiscale" not in body
assert "csr.prepare(" in body
assert "solve_cuda(work,policy,result,csr.offsets,csr.neighbors)" in body
assert "work.offsets.resize" not in body
assert "if (p!=float3(0))" in body
cmake=(root/"source/blender/editors/sculpt_paint/CMakeLists.txt").read_text()
assert 'option(WITH_STABLE01_SMOOTH_WARP "Build isolated Stable01 Smooth Very Strong CUDA adapter" OFF)' in cmake
print("STABLE01_SMOOTH_NATIVE_SCOPE_OK")

# S04B-D restricted live preview: no capture-after-action and no bypass writer.
grid=src.split("static bool try_stable01_smooth_grids(",1)[1].split("#endif",1)[0]
for token in ("BLENDER_STABLE01_SMOOTH_GRIDS", "gpu::CanonicalAliases", "state.reference.lookup_ptr", "mask>=0.999f", "gpu::solve_cuda", "clip_layer_delta_translations", "apply_translations(Span<float3>"):
    assert token in grid, token
assert "delta::capture(" not in grid and "ccg.positions[" in grid
assert grid.index("catch (...)") < grid.index("apply_translations(Span<float3>")
assert grid.count("apply_translations(Span<float3>")==1
assert "alias_factor_or_undo" in grid and "alias_position" in grid and "alias_reference" in grid
assert "aliases.members(targets[i].id)" in grid
sc=(root/"source/blender/editors/sculpt_paint/mesh/sculpt.cc").read_text()
assert sc.index("layer_delta_smooth_v01::prepare_region(ob, node_mask)") < sc.index("layer_delta_smooth_v01::prepare_gpu_halo_before_action(ob,brush,node_mask)") < sc.index("layer_detail_v01::prepare(ob, node_mask)")
layer=(root/"source/blender/editors/sculpt_paint/mesh/sculpt_layer_delta_smooth_v01.hh").read_text()
assert "gpu_halo_disabled" in layer and "capture(raw)" in layer
print("STABLE01_SMOOTH_GRIDS_INTERIOR_SCOPE_OK")

assert "stable01_smooth_policy::requested(brush)" in layer
assert "stable01_smooth_policy::requested(brush)" in grid
assert "stable01_smooth_policy::requested(brush)" in body
dna=(root/"source/blender/makesdna/DNA_brush_types.h").read_text()
assert "stable01_smooth_solver = BRUSH_STABLE01_SMOOTH_NATIVE" in dna
policy=(root/"experimental/stable01_smooth_recovery/smooth_brush_policy.hh").read_text()
assert "BLENDER_STABLE01_SMOOTH_LEGACY_GLOBAL" in policy
assert "BRUSH_STABLE01_SMOOTH_CLASSIC:return recovery::Policy::Classic" in policy
assert "BRUSH_STABLE01_SMOOTH_A3:return recovery::Policy::Original" in policy

assert 'SCULPT_WARP_SMOOTH_PTX_SHA256' in cmake
assert 'RENAME "bse_smooth_a3.ptx"' in cmake
bridge=(root/"experimental/stable01_smooth_recovery/smooth_cuda.cc").read_text()
assert 'blender::BKE_appdir_program_dir()' in bridge
assert 'BLENDER_SCULPT_WARP_SMOOTH_PTX' in bridge
