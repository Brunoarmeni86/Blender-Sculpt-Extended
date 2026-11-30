# FIX04c5b — persistent quad master contract

Audit baseline: 7855a54dac68c8113eb30b612c54ccbbe9c15485.

## Native ownership audit
- DNA_modifier_types.h: MultiresFaceSetGrid currently stores ids, totid, level, uniform_id; no domain discriminator.
- MOD_multires.cc: blend write around 223 and read around 322 serialize grid descriptors and payloads.
- multires_sculpt_layers.cc: validation 1699, allocation/paint 1740+, swap 1810+, free 1857+, ensure 1874+, level changes 1940+, corner binding/remap 2461–2850, modifier copy 3916–3950.
- Existing native readers assume point counts. Do not reuse the existing pointer for quad counts until every reader is converted.

## Proposed format (not yet DNA)
Separate optional per-corner quad payload with explicit schema version and retained level; uniform descriptor or dense (side-1)^2 IDs. Legacy remains authoritative for unconverted grids. A converted grid must have one authoritative domain; no dual writes. Mixed legacy grids require explicit conversion policy and preservation of original samples until accepted. Unknown version must refuse edits, not silently reset.

## Integration gates
1. Validate descriptor/count/level and corner binding; checked size arithmetic and allocation budget.
2. Stage copy/free/read/write/remap and versioning together before exposing native writes.
3. Audit level increase/decrease, modifier duplication, topology changes, undo snapshots, memory accounting and ID allocation across both domains.
4. Route display, pick, brush, gestures, smooth, hide and extract through one logical accessor. Mixed coarse regions must not destroy fine IDs.
5. Native tests: save/reopen, copy independence, remap, undo/redo, mixed legacy refusal, L0–L7 round trips, genuine triangles/ngons and both artificial diagonal orientations.
6. Reference tests each commit; native compile and smoke at integration milestone.

No DNA changes or runtime activation in this commit.
