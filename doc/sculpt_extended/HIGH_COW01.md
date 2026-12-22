# HIGH-COW01 — H01 recovered native ownership infrastructure
Baseline candidate cf64d0dfe09a597ed5176801e2f1529146b8b2c8. BUILD10 protected. Goal: measured reduction in accumulated private memory, not synthetic speed alone.

## Verified source inventory
multires_native_high_owner_v02.hh already implements SharedDisplacementPage bridge, NativeHighDirectory, exclusive adoption/return, private reader binding, checked regional staging/publication and rollback exchange. It explicitly forbids attaching managed descriptors to legacy destructors. Reuse rather than duplicate. No live master attachment exists in this bridge.
multires_sculpt_layers.cc legacy boundaries at candidate pin:
- 390,442,2674,2814,3014,5257: legacy_release.
- 2636,5269,6677: legacy_allocate_missing.
- 3983: legacy_transfer_descriptor (topology remap).
- 5964: legacy_copy_high (copy_layer).
- 6467,6627: legacy_publish_missing.
- 3003–3017: free_layer destroys directory; must not receive borrowed payload.
- 5977,6000: detached Undo clone and duplicate use copy_layer.
- 6019–6139: copy_impl copies descriptors and High independently; Separate omission and journal paths remain distinct.

This is a partial boundary census, not proof of writer coverage. Direct disps indexing, aliases, memcpy, serialization, undo, topology remap, CCG and depsgraph consumers still require audit.

## Admission sequence
H02: choose explicit runtime ownership attached to layer lifetime, not modifier runtime alone or global raw-pointer registry. Preserve DNA format and sparse null semantics. Verify allocator capacity and lifetime; no live adoption until all readers/writers are excluded or migrated.
H03: regional transaction stages all detach allocations, validates pinned owner identity, publishes atomically, supports rollback; no mutable raw aliases outside serialized interval.
H04: first integrate a proven bounded consumer, then evaluated copies and Undo only after lifetime, invalidation and serialization checks. Keep Separate journal and corrected routes on legacy fallback until proven. Default OFF.
H05: compare BUILD10, candidate default and High ON using same L5/L6 fixtures, identical strokes and mode cycles, ABBA repeat order; private baseline, peak, settled and first-to-last growth, copied bytes and page detach counts. Exact within-lane Undo/Redo/reopen and independent source isolation. Reject benefit claims from synthetic benchmark alone.

FINAL-QUAL-L5 12/12 passed; no new native run or production patch in H01. Remaining release gates not waived. Baking multipass BAKEMASTER01 follows High ownership work, reusing existing operator.
