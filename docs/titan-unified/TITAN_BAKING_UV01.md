# TITAN-BAKING-UV01 — native Multipass UV/UDIM and map table
Parent FINAL03 6378440e7268853d9943c5d482ac821499b87119. Source object_bake.cc original blob 0ab589d0fbfe3cad37818aee723b8697698122a9.

## Changes
- Interactive new-image popup defaults Automatic UDIM on when no explicit override is supplied. Legacy EXEC_DEFAULT default remains false to preserve existing scripts. Explicit off retains tile 1001-only validation. Existing image destinations are not recreated.
- Shared UV resolution for geometry, color and preview: explicit name, active UV, or the sole UV if active metadata is missing. Invalid explicit name does not fall back silently. Private cage selection unchanged; source UV untouched. Render path already reads active UV on the bake mesh.
- Preview lists actual occupied tiles of the resolved layer, inclusive range where enabled. On huge base meshes defer full scan to execution rather than scanning every redraw. Exact triangle clipping retained. Explicit selection of existing images checks occupied tiles per material before invoking raster writes; legacy named-only API retains its partial atlas behavior.
- Four geometry maps and the main Polypaint output in a shared table, enabled with the native RNA flags. Independent size/node cells; disabled maps do not request work. Retain advanced per-color choices and per-output options. Polypaint uses its selected UV with a tile preview but is still one explicitly chosen tile per color output, not automatic multi-tile color generation. No change to experimental fusion, memory guards, native raster math, GPU or physical brushes. Cancel remains scoped to existing experimental single-map job.
- Synthetic smoke script (not run): alternate UV occupies 1002 and 1011, single map only, active UV unchanged, regular 1001 compatibility, missing-tile existing image refusal. Does not verify color pixels, mixed resolution, interactive redraw or numerical equivalence. No user fixture provided; original failure root cause not yet reproduced.

U10 remains manual and suspended. Source and workflow repin only; no compilation/test/Action or merge.


## UV02-B1/B2 — destination ownership foundation

Source commit `7137e05366b83f4a8548fd3cd33e076f13854a30` introduces optional caller-owned tiled destinations in the Polypaint raster kernel, validates tile membership and buffer dimensions, and acquires the requested tile via ImageUser. Legacy execution remains unchanged in its destination selection. Caller-owned images are not freed or announced by the tile kernel; the future job owner must roll back all job-created images on failure. Native tiled image creation, tile discovery, job orchestration and GUI routing remain pending. No compilation, tests or qualification performed. U10 remains suspended.


## UV02 native tiled job foundation

Commit `d99384cb264336fa5d27109f336e65ac7c9ac2c4` adds an internal bake_tiles helper with one native tiled image per attribute, explicit sorted unique tile input, conservative permanent/scratch admission, sequential tile rasterization and job-owned rollback on returned errors. Grouped raster path is retained. Scratch is released per tile, not yet reused across tiles. Helper is not yet called by production operators; automatic UV discovery and GUI wiring remain pending. No compilation or tests performed; U10 remains suspended.


## UV02-B3/B7 — operator and Multipass routing

`704284010da36d12ebb47a21d0c8c099ccf8b807`: opt-in auto_udim on the Polypaint operator, occupied corner-patch clipping and sorted tile dispatch. `c2590efa3b4e7f40f260414136371770c5e15355`: Multipass polypaint_auto_udim checkbox, property forwarding, compatible grouping independent of manual tile in automatic mode, UV range preflight. Default remains legacy single tile. Patch occupancy and subpixel coverage can differ for tiny or folded patches; qualification required. Rollback currently scoped to each color group, not entire Multipass. Scratch reuse, per-attribute preview, full cancellation and cumulative tests remain pending. No compilation or tests performed.


## UV02-B6 cumulative synchronous rollback

`5a8fef9695723b12ad745d0f7c966790456b8977` defers geometry publication and node insertion until color succeeds. `7faec3a4fae02ee8d1c324a1f688bd69f38f7ec8` tracks image identities newly appearing during synchronous child operator calls and rolls back earlier color groups on failure. This assumes exclusive synchronous execution and that child operators create only output images; explicit ownership transfer is preferable for future asynchronous jobs. Existing geometry destinations are not transactional. No compilation or qualification performed. UV03 cancellation and progress remain pending.


## UV03-A/B synchronous job control

`01fb9b733dd88270b4665d1ee8ed26a9d369b6b7` adds optional atomic cooperative cancellation and tile completion accounting. `173d62d72245333dfc740633bad19ad23dc50615` connects a per-invocation BakeControl to the synchronous operator, records discovery/allocation/raster/publication/terminal phases and total/current/completed tiles, and checks cancellation during discovery and allocation. No external stop producer or progress UI is connected. Context, mesh, RNA and Main remain synchronous; do not move this adapter to a worker thread. Explicit ownership transfer and immutable prepared payload are required for WM Jobs. No compilation or tests performed.


## UV03-C1/C2 raster input capture

`1fa997c84028ec6a4267a3ff2df6467acb435e5e` captures raster settings once per tiled group. `c1223a4a92776172b077273be7151c3b32e5134d` adds owned UV and face-offset vectors shared by occupied-patch discovery and tile rasterization. Snapshot adds memory proportional to corner and face counts; admission must explicitly account for this before qualification. Live mesh/modifier color sampling and RNA/context/image management remain synchronous. No worker safety or performance improvement claimed. No compilation or tests performed.


## UV03-C3-A/B color ownership audit

Inspected BKE_multires_sculpt_layers.hh and intern/multires_sculpt_layers.cc. PolypaintBakePatch borrows a MultiresColorGrid descriptor or owns a 4x4 base patch. polypaint_swap_master swaps active grid pointer/count/level, not a reader lease. polypaint_grid_ensure_master returns mutable raw color storage; geometric High RC2 reader leases cannot be assumed to protect color. Do not send borrowed patches to asynchronous workers. Next: implement bounded owned color patch capture with sparse base fallback and explicit memory admission; preserve synchronous fallback. A zero-copy color lease requires a separate complete writer/lifetime audit including attribute switching, undo, topology and destruction. No source changes or tests in this audit.


## UV03-C3-C/D/E implementation

Owned patch API: 8e2984c18e110d8be46236ec4f9cb34953dcb30b, 3ab3f27c1d375a557f912ee06d71c2ec9fc9f774. Experimental UDIM integration: 5f33a37028d11a47cb22f9a2d20f36f4b9b84159, opt-in BLENDER_POLYPAINT_OWNED_SNAPSHOT_V01=1. Unified admission: 8ac5acc7e54654d9a1d56f0a155a48b51a0601e5. Capture budget before geometry allocation, charge actual vector capacity, reserve estimated permanent images and scratch, then charge owned color descriptors and payloads. Tile raster no longer recalculates a smaller budget from already committed memory. This is conservative logical admission, not a global memory reservation; allocator overhead, external concurrent allocations and actual peak RSS remain qualification items. No compilation or tests. Next C4: isolate pure raster inputs/outputs from Blender context and image publication.


## UV03-C4/C5 cumulative audit — D3/D4

Source commits: C4-A b4514440e94c, C4-B 91e8705e0d8f, C4-C fbdeb463e869, C4-D be19e59a4022, C4-E 62c373bbe5d1, C5-A 53ce62a0622f, C5-B 0e92b8826b87, C5-C b68785bc53c1, D1 6b97a1c035f1, D2 9a0b1b063d30. All uncompiled/unqualified.

Main-thread preparation: CTX_data_active_object/main, RNA property reads, active attribute/UV resolution, modifier lookup, mesh attribute/face access, owned color capture (no concurrent writers established), image ID creation/tile allocation. Main-thread completion: image acquire/write/release until thread contract audited, dirty flags, ID user changes, notifiers, reports and rollback. Worker-eligible with exclusive job-owned buffers: raster_geometry_band, raster_dispatch_bands, raster_finalize_pixels, raster_expand_margin and owned patch sampling. Borrowed patch preparation and legacy sampling still depend on live mesh/modifier; mutex only serializes preparation, not external writers. Do not schedule bake_tile or execute_job wholesale on worker. Current direct image mode is not admitted for async until image buffer lifetime/locking is proven. First async implementation must use staging, immutable owned UV/color snapshots, no context/RNA/Main/Image access on worker, bounded memory, main-thread commit/rollback, stop token and join before destruction. Existing synchronous route remains fallback. Verify ColorPatchConsumer pointer constness, optional UV lookup before dereference, allocation exceptions and actual peak memory in qualification. Retained-byte checks are post-allocation, not hard reservations. Regional fallback retains outer vector capacity. RNA attribute_2/3/4 names verified in source. No Actions/tests/builds launched.


## UV03-D1/D2 and D3-A WM lifecycle audit

D1-A dbe8dfd12258, D1-B e497d1ecb694, D1-C bb7438ceac8b; D2-A 38273538e285, D2-B 835dc395b1c6, D2-C1 e10732170dc2, D2-C2 d59ad2cec3ec, D2-C3 e5fd85b8e822, D2-D 76e46aeb7b20. Source-only, uncompiled.

Audited object/object_bake.cc multipass_prepared_enqueue/start/completed/free and windowmanager/intern/wm_jobs.cc WM_jobs_callbacks_ex, wm_jobs_timer, wm_jobs_handle_finished, wm_jobs_kill_job, wm_job_end. Existing geometry job uses scene owner, WM_JOB_TYPE_OBJECT_BAKE_TEXTURE, WM_JOB_EXCL_RENDER|WM_JOB_PROGRESS, timer 0.2 s, render interface exclusion, generated-image ownership. Reuse exclusion policy, not its borrowed image worker path. Timer_step runs on main thread while worker runs; use it for Ready-slot copies and acknowledgement. Critical deadlock: kill sets worker_status.stop and joins BEFORE end/canceled/free callbacks; a producer waiting indefinitely on condition_variable for main-thread acknowledgement cannot rely on those callbacks to wake it. D3-B must use bounded wait with worker stop polling and stop polling during raster, following native worker status contract. Normal finished path calls end/completed/free after ready, before threadpool_end; do not claim literal OS join there. Verify ready is set only after start callback returns; use producer-return lifetime boundary or explicit join if additional threads are introduced. No extra thread needed: WM worker is producer. Publish only in completed callback after all copies and no cancellation; canceled/free discard job-owned IDs. Timer copies must not acknowledge failed copies. Do not start a job until stop/kill path is safe. Progress must reflect acknowledged tiles, not merely computed tiles. No tests/actions launched.


## UV03 D3–D5 continuity audit (2027-01-01)

Source commits: D3-C 95ab9653, 81d67182; D3-D b26a0788; D3-E 8bf4e2db; D4-A 0a2a4e96; D4-B ca71f68e; D4-C 03c3464b; D4-D d73c39dc; D4-E 20c0098b, 8f9d5b33, 0e99f217; D5-A 3974a352; D5-B 401391b9; D5-C 216c39d3; D5-D1 3439d310.

Static inspection verified WM callback signatures and const ColorPatchConsumer patch pointer. Found missing secondary accumulation in non-grouped raster adapter; restored all-attribute validation and accumulation in D5-D1. No compilation or runtime qualification.

Open audit gates: native worker stop/global break synchronization; modal identity and terminal outcome/undo semantics; interface lock ownership; null image-buffer release contract; active attribute resolution and duplicate admission parity; UV optional lookup safety; scratch peak accounting and snapshot capture costs; native tiled image flags and persistence; grouped/non-grouped equivalence; failure reporting; Multipass nested synchronous behavior and rollback of existing geometry pixels. Do not enable async by default or integrate nested async calls until these gates are addressed. No Actions launched.


## UV03-D6-D3 — native geometry reuse audit

Static source audit of source/blender/render/intern/multires_bake.cc, bake_passes_impl: one composed L0 cage, one SubdivCCG, one high shrinkwrap projection and one bake-level mesh per admitted batch. Reference reuse is gated by BLENDER_MULTIRES_BAKE_REUSE_REFERENCE_V01 and strict ownership FIX16; adjacent passes must agree on high-resolution reference semantics. Fusion group/pair admission remains guarded by GUI synchronous context, private geometry or experimental editor contract, and renderer checks. FUSION05 numerical qualification remains open; do not enable by default. Existing mixed API sequences geometry then color, not a transaction. No new build/test executed.

D6 source commits: 188dd79a1393 (UV defaults), eb074170917a (map selection UI), a03de0b7a7f5 (secondary color selection), 39ef855bfe2e (color UDIM admission), 15be26781daf (two-dimensional grouping key). All uncompiled. Next: inspect reference cache key and ownership, group raster admission and scratch lifetime; preserve sequential fallback. Memory estimates are not peak reservations. Async ownership and modal terminal semantics remain open.


## UV03-D6-F/G — cumulative ownership and cancellation audit

Source changes: F3 dec0702ee965; F4 9e720f52020b; F5 5b0a627b6ec6; F6 2375200469c4; G1 a2bb04d3ee89; G2 aab5c27a78c6; G3 51755f8b13c4; G4 fb0136e44387. G5 inspection confirms MultipassNewImages::track reserves both journals before appending and frees a private image on reserve failure. No duplicate change needed.

Qualification gates (not executed): verify private image IDs and session UIDs before/after failure, cancellation and repeated runs; verify scratch and owned snapshot release after worker join; check interface lock and native break restoration, including preparation exceptions; compare RAM/VRAM before and after repeated runs, distinguishing allocator retention from leaks. Verify no preexisting image mutation with protection enabled. Legacy overwrite is explicitly nontransactional. Color ownership is inferred from synchronous child-created IDs, not explicit transfer; publication is not fully atomic. Mixed job remains synchronous; weighted color work is an estimate, not live overall progress. Native stop flags and modal terminal identity need further audit. No compilation or Actions authorized.


## UV03-D6-H1 — static API review

H1-A cb3e3f6d37a9 adds direct BLI_set.hh and BKE_main.hh dependencies. DNA_image_types.h confirms ListBaseT<ImageTile> tiles. H1-B inspected WM_api.hh and BKE_image.hh against staged Polypaint call sites: WM_jobs_callbacks_ex (seven arguments), WM_jobs_timer (five arguments including timer callback), WM_jobs_start, WM_event_add_modal_handler, BKE_image_add_generated (final bool tiled), BKE_image_acquire_ibuf and BKE_image_release_ibuf signatures match. No source change required for these signatures. This is static inspection only, not compilation or lifetime validation. Remaining: snapshot APIs, UV lookup and offset views, color grid allocation and sampling, cancellation synchronization, publication and modal lifetime.


## UV03-D6-H2 — concurrency and lifetime consolidation

H1-C 43d626221988 replaces obsolete VArray::ForSpan with from_span. H2-A dfc86284ff01 excludes other running WM jobs; H2-B b9837f489cdb bridges global break on main thread; H2-C 17da1d0453b0 adds explicit Copying slot; H2-D f951ef60ceb1 retires owned source snapshots before notifications; H2-E 8549b5b19d60 separates publication eligibility from terminal success; H2-F b3716eed1ab7 stores 62-bit modal identity using two hidden RNA integers. Remaining limitations: native WM stop flag synchronization, single terminal diagnostic slot, modal destruction and undo lifecycle, mixed synchronous publication, and actual memory/cancellation qualification. No compilation or tests performed. H3 must compare patch coverage, sample coordinates, bilinear interpolation, overlap ordering, margins and tile boundaries against legacy and qualified references.


## TITAN-BAKING-UV03-FINAL / UV04 — consolidated source checkpoint (2027-01-01)

Status: SOURCE_IMPLEMENTED_IN_PART / QUALIFICATION_PENDING. No build, test, workflow dispatch or release performed. Source commits:
- d780ef4224e5f58075957fabd226f86b000cbc07: indexed OffsetIndices traversal, standalone UV resolution matching Multipass (explicit valid UV, active UV, sole UV fallback), interactive automatic UDIM default only; double patch-local Newton evaluation and double subpixel coordinates; immediate failed-sample exit; finite final-pixel guard; additional cancellation polling; image-buffer release handles lock even if buffer is null; modal follows its token rather than the current scene; rejects overlapping active staged jobs.
- b709980a062c80b0cdf1fe446fb81ee295763493: secondary Polypaint outputs 2–4 and per-output resolutions in the main map table; selected secondary settings visible; distinguish triangle preview from actual color-patch occupancy.
- 618d595ca9caf61215465147a32f473a579e56a5: new synthetic UV03 Polypaint screen (not executed). Checks constant color base fallback, ungrouped/grouped/direct/regional equality on single tile, high-row tiled identities for borrowed and owned snapshots, explicit invalid UV refusal, no new images on refusal, active UV preservation. Does not read tiled pixels, exercise real master data, GUI or WM cancellation.

Static API evidence: OffsetIndices has index_range() and operator[] but no range begin/end. AttributeReader<T> has operator* and bool; retain checked dereference. Native BKE_image_release_ibuf accepts null buffer and releases any nonnull lock. The shared sample owner is deterministic by face/corner/subpixel traversal, regional bands have disjoint rows; this is a design property, not runtime equivalence evidence. Patch inverse still uses 16 iterations and legacy acceptance thresholds, and folded/degenerate or very small positive-area patches need explicit qualification. A geometrically occupied tile with no raster subpixel coverage still cancels the group. The higher precision solve intentionally can change boundary coverage versus legacy; do not assume bitwise parity to TITAN.

### UV04 single qualification session (manual only)

Use isolated U10 candidate checkout/build/install under C:\BSE-Release, verified BUILD10/TITAN 1.0/fixture digests before and after, runner BRUNO-BSE-01, no changes to original checkout. Run existing UV01 smoke and new UV03 smoke, retain actual stdout/exit status. Existing historical FUSION05/FIX16 replay must remain hash-gated and off by default for experimental reuse. No default enablement of experimental async, reference reuse, fusion, regional or owned flags before qualified.

| Lane | Evidence and gate |
| --- | --- |
| Compile/startup | exact candidate source and exe SHA; no warnings/errors hidden; RNA registration; existing UV01 and UV03 smoke |
| UV/UDIM | named/active/sole/missing; 1001, 1002, 1011, high rows, crossed tile and edge-only contact; exact tile set, no source UV change, persistence after save/reopen |
| Raster | constant and nonconstant analytic color, alpha 0/partial/1, seam, folded and tiny patches, AA 1–4, overlap first writer, margins 0/8/64; compare coverage and RGBA max/RMS with explicit tolerances, no NaN/Inf |
| Historical reuse | FUSION05/FIX16 baseline/off/on, separate vs grouped geometry maps and same/different resolutions; timings and peak working set, reference ownership and fallback diagnostics |
| Real color | verified sculpt master fixture, grouped/separate and borrowed/owned regional/off/direct/off modes; actual tiled pixels per UDIM; no source mutation; retain numerical evidence |
| GUI | map checkboxes, per-map resolution, UV search, auto/manual UDIM, missing UV and empty selection; color settings independently; real viewport and image editor |
| Lifecycle | experimental WM lane only after screening: Esc during discovery/raster/copy, native kill/join, modal destruction/scene change, repeated jobs, Undo/Redo, no stale IDs or interface lock; no nested async |
| Memory | measured RAM/private bytes/VRAM, 64/512/2048 and admitted larger sizes, repeated jobs, refusal without partial outputs, source and scratch release, no hidden allocator assumptions |
| Mixed jobs | new images rollback on failure, protected existing images unchanged; existing overwrite remains intentionally nontransactional; verify material nodes and image IDs |

Open implementation/qualification boundaries: native WM stop synchronization, single terminal diagnostic slot, modal destruction/undo, transparent policy for no-subpixel occupied tiles, folded patches, precise color-patch tile preview, full mixed-job publication transaction and unified live progress. Historical optimization flags already present and gated; no speculative re-enable or claim of speedup. U10 remains suspended until explicitly authorized. Release promotion requires evidence, not this checkpoint.

### UV04-A — frozen color settings

033fa0279fc40d5dd5c7cfc0fffa1ec2caffc1a9 validates resolved resolution, samples, margin and tile before allocation, rejects invalid secondary overrides instead of clamping, and defaults interactive color UDIM on while preserving explicit overrides and EXEC_DEFAULT behavior. Source only; no build or tests. U10 pin must be refreshed before authorized dispatch.


### UV04-D2/D3 — mixed synchronous publication checkpoint (2027-01-01)

Status: SOURCE_IMPLEMENTED / QUALIFICATION_PENDING for the **new-image synchronous** boundary. No build, test, workflow dispatch or release performed.

- f6be4387f51e6d0cb772fe3437880cefdd26a834 exposes the internal synchronous Polypaint producer with a fixed-capacity unpublished image handoff. The standalone operator is unchanged by the parent integration.
- 1ad20b687450e6a1a840538b3313909b3249bc3b: Multipass now consumes the producer's explicit pointer/session-UID output slots instead of inferring ownership from changes to Main. Each group is checked for live identity, exact count, no repeated addresses, and one real allocation user; the journal is fixed capacity and populated before each call. Rollback checks live identity and frees exclusively owned staged outputs on rejection. Image users are converted to fake-user retention only after the entire request succeeds; both color and generated geometry journals are preflighted before adoption, with image notifications after adoption. Existing geometry writes remain nontransactional; protected mode rejects them. Corrects OffsetIndices iteration in color memory admission. A raw Main entry during staging is not isolation from all possible observers; the code avoids publishing fake users/notifiers until adoption. An externally acquired or changed ID is deliberately not freed. Optional node insertion is a distinct, best-effort stage after image adoption.
- 809facd6abf1e6034bbd7e9b312dc5dfd28de2fc: extends the UV03 synthetic screen with grouped/ungrouped color-only and mixed geometry/color success, image retention and pixel witnesses, late second-group empty manual tile refusal with full staged-image rollback, pre-existing image preservation, high-row automatic UDIM, and active-UV preservation. Not executed.
- 8648784a368cdd519800631b7339fb3080cc91ec: explicitly opts into nontransactional legacy geometry destination validation in UV01's missing-tile test rather than unintentionally testing the newer protected-mode refusal. Not executed.

Still pending: native compilation and linkage, actual image user counts/UID lifetime, full image-buffer and source-mesh regression, real sculpt fixtures and GUI, synchronous cancellation latency, staged WM cancellation/lifetime, undo/persistence, measured peak RAM and complete qualified benchmark. The joint adoption is not a transaction over existing destinations or node insertion. No experimental flag becomes default and no protected release is promoted. U10 must pin this final documentation commit on its manual-only workflow before dispatch.

### UV04-FINAL03 — compile candidate

Status: SOURCE_IMPLEMENTED / COMPILE_AND_QUALIFICATION_PENDING. No build, workflow run or performance result is implied.

- The optional `experimental_detached_group` editor route shares owned sampled geometry for two to four newly generated geometry maps. Source pointers are nulled before consumption; a declined preparation may fall back to native, but consumer failure discards staged images, including in mixed requests. Existing destinations never use this route. Color remains synchronous through the explicit transactional handoff from D3.
- Detached references are preflighted for both classes and output slot identity. Admission accounts for the shared mesh, samples and mapping arrays, with an estimated 512 MiB limit (override `BLENDER_MULTIRES_BAKE_DETACHED_GEOMETRY_MIB`, Windows available-RAM cap). The estimator is not a physical peak bound and does not include all CCG construction or image memory.
- Optional detached fusion tries compatible consecutive subgroups on the owning thread. Grid mappings survive retained-reference rasterization/UDIM tiles and first-tile pre-write refusal. Cancellation or failure after writes is not retried. Worker rasterization remains sequential; the explicit cancellable editor job can now own one to four new geometry maps and publishes only on successful completion. No color or material node work crosses the worker boundary. Preparation remains synchronous; cancellation latency and actual WM lifetime require interactive qualification.
- UV01 extends the synthetic screen to native versus detached four-map scalar/vector/normal comparisons at 64px with both reference classes; route receipts must distinguish prepared, fused and forced budget refusal. UV03/04 stays in the cumulative screen. The fixture is synthetic; it does not certify high-level sculpt data, true GUI cancellation, real tiled numeric equivalence, or performance.
- All new behavior is opt-in. The manual U10 candidate must be pinned to this checkpoint. Retain BUILD10 and TITAN 1.0; no main merge or release promotion until independently qualified.
