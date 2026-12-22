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

## H01-B — direct access and serialization review
Verified candidate source: DNA_modifier_types.h 1238–1269 has no High runtime owner; MOD_multires.cc 1080–1215 writes raw payloads keyed by pointer and reads arrays into legacy descriptors. Shared persistent aliases must not be admitted until writer/read-map and MemFile ownership semantics are proven. Keep disk representation independent of runtime ownership. multires_sculpt_layers.cc 6648–6695 grid_ensure_impl returns mutable raw pointer, currently only allocates missing page and invalidates cache on allocation. Existing non-null page writes need explicit detach and cache invalidation at publication. Direct write candidates at 2664 (resampling), 2799 (destination), 5277 (merge), 6623 (Z update), descriptor replacement 3993 and base replacement 4995. Classify each destination as private staging, base CD_MDISPS or live High before migration. Separate checks at 3630–3641 explicitly require independent directories and payload pointers; do not share that route. Existing NativeHighDirectory already supplies checked regional publication; do not introduce a second ownership engine. Next audit external grid_ensure callers and direct aliases in multires.cc, reshape, sculpt undo, modifier copy and serialization. No production change or native validation yet. H01 remains partial.

## H01-C — external writer and Undo census
multires.cc 9760–9870: PERF02 validated publication invalidates master and hot cache before legacy_publish_missing or store_validated_grid on precomputed destinations. Detach must precede destination pointer capture, or rebuild destination bindings after staged detach; grid_ensure alone cannot protect this route. Historical parallel publication uses grid_ensure_deferred_cache_invalidation. Other legacy exchange at 19879 and release at 21082 require separate review. Detached clones at 7148/7470. sculpt_undo.cc 6241/6270 group delete/merge captures clone_detached; these are real deep-copy consumers but their snapshots may later transfer into live ownership. No immutable lifetime assumption without restore audit. multires_shared_page_v00.hh already uses BLI ImplicitSharingInfo, typed MEM deletion, two-phase adoption, compact refcount token and ensure_mutable. Reuse these primitives. First integration must not share live persistent aliases or bypass PERF02 transaction. Audit remains partial; no code change or native benchmark. Next inspect evaluated copy and bounded private-reader consumers; measure actual copy bytes before choosing first live route.

## H01-D — evaluated modifier copy target
MOD_multires.cc 207–230 copy_data clears destination, generic shallow struct copy, discards list links, calls multires_layers::copy (deep High). 244–258 free_data retires runtime Subdiv readers then clears layer storage; explicitly not a barrier for separately owned evaluated CCGs. Existing M04 diagnostic at 151–205 logs per-layer allocated High bytes, owner address, copy flags and timestamps on COPY/FREE_BEFORE. Reuse this on candidate with BLENDER_MULTIRES_MEMORY_AUDIT_M04=1; distinguish cumulative copied bytes from concurrent live bytes and process private memory. Do not claim largest consumer until measured. First live sharing requires proof of evaluated-copy flag, reader lifetime including external CCG, writer isolation and serialization. No production modification yet.
