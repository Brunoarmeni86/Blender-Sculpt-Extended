# SUB-CORR02-LOW03 — verified DNA contract and next implementation boundary

## Verified in source

`source/blender/makesdna/DNA_modifier_types.h` declares:

> Q07E3b: staged residual evidence, deliberately NOT evaluated as geometry.

`MultiresLayerResidualStage` stores `corner_id`, `sample`,
`high[3]`, and `low[3]`. Its declaration does not specify a world,
object, or tangent frame. The adjacent Axis stage explicitly describes
float32 tangent arithmetic before object-space transformation; the
two domains therefore must remain separate.

`residual_stage_set_detached` in
`source/blender/blenkernel/intern/multires_sculpt_layers.cc` permits
only diagnostic metadata owners without live High grids. LOW02 in
`multires_reshape.cc` reconstructs and validates sparse Low values
without generating a native Low surface.

## Consequence

There is no source-backed conversion from these stored Low records to
evaluated positions in the inspected implementation. Adding `low[3]`
to `MDisps`, `Mesh::vert_positions`, or evaluated CCG coordinates
would introduce an unproven semantic assumption.

## Next implementation dependency

Define a new, explicit residual producer/evaluator contract:
reference level and surface, coordinate frame, corner-ID mapping,
sample index convention, arithmetic precision, and correction order.
Implement its producer and detached evaluator together, then verify
against non-axis-aligned native fixtures. Keep existing dormant records
uninterpreted unless migrated by an independently validated procedure.

Static guard: `python -B doc/sculpt_extended/tests/test_sub_corr02_low03_provenance_contract.py`

No native compile, test PASS, or compensated publication is claimed.
