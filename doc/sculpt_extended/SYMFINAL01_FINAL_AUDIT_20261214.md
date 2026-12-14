# SYMFINAL01 — cumulative final audit: source review and release gate

Baseline before this audit: 1af8e0cfcb9146ca8f1375bc02a9d380af8b2bd6 (standalone CI PASS). Integration c01c89a05e89f1b3d3b3c726ba72df0d23c9af42 unchanged. Audit A 1f8005ab9cc666bff8eb5610aa5e381d4650c288; audit B 6b0f207133bc7b30690ca831a6bbb726b2c1049c; this audit C follows B. All conclusions below are source-level or planned native evidence, not a claim that native Blender compiled or passed.

## Findings and disposition

| Domain | Source-level result | Release disposition |
|---|---|---|
| Ownership of original High, Axis, Low and implicit pages | Corrected fixture uses staged exchange, independent original/candidate bytes and disjoint census. Legacy previously checked extents without cross-owner alias rejection; A reuses the strict inventory and one allocation census, retaining explicit legacy-absent binding support. | Native compiler and fault tests required. No claim of arbitrary allocator corruption recovery. |
| Writer admission | R07B covers participating filters, Expand and selected Face Set routes; existing brush reservations remain. Dirty journal/mask/visibility is refused rather than implicitly committed. A rejects nonfinite respected masks across all stored samples. | Not a general retained writer lease; RNA, Edit Mesh, async and uninstrumented graph writers remain release blockers for corrected interactive use. |
| Undo and legacy owner continuity | Existing legacy call paired native step then used borrowed Object/Modifier unconditionally. C rejects a failed required pair, checks active Object/Mesh/Modifier pointer and UID plus stack identity, checks clean grid view again before tagging. Linked/shared/shape-key/external sources refused before the encoder. | Does not undo a successful companion insertion if later staging refuses; exact legacy history refusal and GUI Undo remain to qualify. |
| Reader lifetime / depsgraph / CoW | R01–R06 add deferred retirement, optional batch census, owner gate and fresh view witness for corrected fixture. Legacy stages exchange and frees replaced pages within kernel before editor PBVH retirement; source inventory does not establish that all evaluated/cache consumers have retired. | Do not promote legacy ownership audit to global reader exclusion. Need reader escrow/quiescence protocol and actual graph/worker lifecycle tests; keep corrected production off. |
| Recovery | R09A only quarantines after independently verified storage reversal and reader retirement. Ambiguous authority still fatal in the disposable fixture. | Real interactive recovery, reload and quarantine clearance not certified. Never suppress the guard or replace a fatal path with ordinary cancellation without proof. |
| Persistence / history | UNDO01–04 bounded real MemFile anchor/terminal encode, deferred redo handling, full logical witness, save/reopen. | Native 23-phase campaign pending; no claim of ordinary session history or file compatibility across all project variants. |
| Operators and channels | 208 OPMATRIX lanes cover signed standard/weighted/shape/protected operators, reference frames, Multires legacy detail, BMesh authority, visibility and mask, transitions. | Spatially mixed Multires masks, generic Dyntopo CustomData, arbitrary levels, shared/multi-object inputs, interactive GUI and actual pending strokes not covered exhaustively. |
| Qualification infrastructure | B changes Linux workflow from the short masked profile to complete OPMATRIX, pins both campaigns to executable hash and source build hash, validates exact lane/phase coverage and input immutability. C verifies tracked source clean after dependency update and avoids uninitialized exception-path fixture variables. | No native run dispatched; source CI is not Blender integration or Windows qualification. |

## Ordered remaining gates

1. Complete standalone checks on audit HEAD. Inspect failures rather than overwriting evidence.
2. Build exact audited revision on an isolated candidate path, preserve FIX02 and integration. Run full 208 OPMATRIX and 23 corrected phases; combine via verify_full_bse_sym01_qualification.py. Any failed or missing lane blocks bounded qualification.
3. Exercise native failure/refusal history, legacy reader escrow, mixed masks, independent other-layer byte witness, generic Dyntopo attributes, real GUI pending-stroke and Undo; record platform/compiler/driver.
4. Only after native evidence and ownership/lifetime review, decide whether to promote audited uncorrected functionality to CLEAN. Corrected interactive publication remains disabled; passing disposable fixtures is necessary but not sufficient.

No merge or release authorization is implied by this audit.

### C1 type and pointer lifetime screening

DNA Object::data is ID*, not Mesh*. Capture the original ID address before the encoder and compare that exact typed pointer afterwards; do not form the old mesh member address after potential destruction. Native compilation remains pending.

### D1–D2 — legacy detached-page escrow

The active detail and base transfer kernels now reserve detached-page bookkeeping before publication and hand the old allocations to a non-copyable outer owner. Local correspondence evaluators finish destruction before the kernel returns; the owner persists through `multires_retire_sculpt_view_after_flush` while the existing boundary remains held. No descriptor addresses are retained in the escrow. The old staging destructors no longer release the exchanged pages. This fixes ordering for the synchronous local Sculpt view; it does not prove that other CoW/depsgraph readers are absent or establish exclusion for uninstrumented writers. Native compiler, lifetime/fault tests and D3 global reader admission remain outstanding. Corrected interactive publication remains disabled.
