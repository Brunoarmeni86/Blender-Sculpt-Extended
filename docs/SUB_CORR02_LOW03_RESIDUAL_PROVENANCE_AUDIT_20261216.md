# SUB-CORR02-LOW03 — residual-domain provenance audit

## Source inspection

In `source/blender/blenkernel/intern/multires_sculpt_layers.cc`, the residual-stage
validation checks the sparse key, source High witness, finite nonzero `low[3]`,
and ordering. `residual_stage_set_detached` copies supplied records to a detached
descriptor. Neither operation specifies how `low[3]` maps to evaluated surface
coordinates. In `multires_reshape.cc`, LOW02 independently reconstructs sparse
record values, but explicitly reports `native_surface=0`.

**Do not assume `low[3]` is a world-space XYZ offset, an object-space delta,
or a tangent displacement.** The current inspected implementation does not
establish such a contract. Native Low evaluation is blocked on this provenance.

## Required implementation contract

1. Identify the producer of `MultiresLayerResidualStage.low` (or establish
   that no production writer exists). Record the input/output frame, reference
   surface, units, and source/target subdivision levels.
2. Identify the exact native surface evaluator and its frame convention;
   prove the conversion with a single-sample, non-axis-aligned fixture.
3. Build a detached Low surface without writing to High, Axis, live Mesh,
   original MDisps, persistent corner IDs, or correction descriptor pages.
4. Validate protected samples, corner identity, seams, finite positions,
   and save/reopen/undo before considering any publication.
5. Keep the existing compensated subdivision fail-closed until native tests
   establish equivalence and atomic publication.

## Current gates

- `LOW01`: diagnostic comparison only; file paths and SHA256 are evidence
  identifiers, not provenance certificates.
- `LOW02`: sparse residual witness only; no evaluated Low surface.
- `LOW03`: blocked pending a proven correction-domain conversion.

No build or runtime PASS is claimed by this document.
