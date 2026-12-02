# T12.3-B — Native writer audit (2026-12-02)

Pinned source: `4eee0ec92838b7ea1b74eaba28b725fdb8e7ff01`. 120 reviewed candidate anchors in 17 source files. This is a prioritized static census, not an exhaustive call graph or native coverage proof. Lines are hints at the pinned revision (some are publication statements within the named function). No native writer hooks enabled.

## Original owners

- Mesh.corner_data CD_MDISPS (displacement + hidden bitmap), CD_GRID_PAINT_MASK (float mask).
- Modifier MultiresSculptLayer (HR disps and L0 base_deltas), active sculpt_color_grids and retained MultiresColorAttribute.grids, sculpt_face_set_grids (versioned categories), sculpt_corner_ids.
- Original Mesh positions, .sculpt_face_set, .sculpt_mask, visibility and named color attributes are L0 storage, not merely CCG cache.
- Evaluated CCG, PBVH, GPU, temporary reshape meshes and staging descriptors are not original owner. Some APIs accept either original or scratch/evaluated targets; establish ownership at call site.

## High-risk observations

1. multires_flush_sculpt_updates publishes mask before position reshape; subsequent failure can leave mask already changed. It is not a heterogeneous atomic transaction. Native scratch reshape writes must not advance original revisions until the final exchange.
2. Face Sets HR boundary, RC10 grow/shrink and L0 gesture directly reset grid descriptors. Existing faceset_quad_write_shadow is not a persistent Quad writer. Route all direct writers through one staged categorical adapter, not only brush.
3. Lazy allocation/accessors return writable pointers. Do not equate ensure with confirmed value mutation; record a scoped commit after worker completion and compare actual changes. Allocation/compaction may have independent representation generation.
4. Undo swaps master arrays directly (color, mask, layer, face sets), not necessarily through the ordinary brush paths. Memfile restore, blend read and copied modifier/mesh lifetimes must invalidate owner epoch. Never infer identity from names, addresses or ordinal slots.
5. Layer weight/visibility/order changes composed positions without necessarily changing stored deltas. Active color attribute transfers ownership slots without changing the attribute's logical identity. Distinguish composition/selection metadata from content generation.

## Registry event policy

| Event | Policy |
|---|---|
| WRITE | Increment exact payload content revision after confirmed publication; no increment for confirmed no-op. |
| SYNC | Record destination only if persistent logical values changed; derived projection invalidates view only. |
| ALLOCATE/RESIZE | Track representation; logical content revision additionally if samples or semantics change. |
| CREATE/DELETE/TRANSFER | Allocate/retire/move identity explicitly; rename and active-slot transfer preserve identity if proven. |
| METADATA | Track composition and selection dependencies separately. |
| RESTORE | Native scoped restore advances generations; global or untracked restore invalidates owner and coverage. |
| TOPOLOGY | Require ordered corner and orientation proof, remap all participating channels; revoke old bindings. |
| STAGING/VIEW/SERIALIZE | No original value revision by itself. |

## Candidate register

### blenkernel/intern/multires.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `multires_flush_mask_updates_impl` | 383 | Mask | SYNC/WRITE | CCG -> GridPaintMask; subset or full; validate partial failure and exact changed grids |
| `multires_mask_sync_from_base` | 499 | Mask | SYNC/WRITE | L0 -> retained mask; check coarse ownership |
| `multires_mask_fill_base` | 574 | Mask | WRITE/SYNC | L0 fill/invert then retained synchronization |
| `multires_mask_sync_to_base` | 601 | Mask | SYNC/WRITE | retained -> L0 attribute |
| `multires_sculpt_layer_commit_top_level_local` | 1709 | Positions | WRITE | local layer solver; distinguish evaluated geometry from committed layer |
| `multires_flush_sculpt_updates` | 2669 | Positions/Mask/Visibility | SYNC/WRITE | multiple branches; visibility-only fast path, separate mask publication, scratch geometry and final pointer swaps at 3065/3072; failure after mask publication is possible |
| `multires_flush_visibility_for_extract` | 3093 | Visibility/Mask | SYNC/WRITE | imports CCG visibility; may flush masks first |
| `multires_flush_mask_brush_updates` | 3144 | Mask | SYNC/WRITE | L0 vs grid route |
| `multires_force_external_reload` | 3229 | Positions | RESTORE/VIEW | reload boundary; establish external data version |
| `multires_del_higher` | 3366 | Positions/Mask/Visibility | RESIZE/WRITE | base grids and hidden data; level change |
| `multires_sculpt_layers_delete_higher` | 3516 | Positions | RESIZE/WRITE | layer grids |
| `multiresModifier_del_levels` | 3554 | All | TOPOLOGY/RESIZE | orchestrates delete higher; cross-channel preflight |
| `multires_topology_changed` | 3797 | Positions/Topology | TOPOLOGY/ALLOCATE | creates missing displacement storage after topology change |
| `multires_ensure_external_read` | 3830 | Positions | RESTORE/ALLOCATE | external displacement materialization |

### blenkernel/intern/multires_sculpt_layers.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `compact_legacy_zero_grid` | 291 | Positions | RESIZE | implicit zero representation; verify exact equality |
| `base_remap_after_topology_edit` | 668 | Positions/Topology | TOPOLOGY | L0 vertex binding |
| `base_deltas_ensure` | 699 | Positions | ALLOCATE | L0 layer payload |
| `base_deltas_record` | 730 | Positions | WRITE | L0 layer direct recording |
| `base_deltas_remap` | 743 | Positions/Topology | TOPOLOGY/WRITE | L0 delta remap |
| `polypaint_clear` | 1090 | Colors | DELETE | active master destruction; distinguish transfer |
| `polypaint_attribute_activate` | 1147 | Colors | METADATA/TRANSFER | active/inactive ownership switch; do not identify by current slot |
| `polypaint_attribute_remove` | 1195 | Colors | DELETE | retire specific attribute only |
| `polypaint_attribute_rename` | 1216 | Colors | METADATA | rename must not create new identity |
| `polypaint_attributes_clear` | 1237 | Colors | DELETE | inactive masters |
| `polypaint_ensure` | 1255 | Colors | ALLOCATE | master descriptor creation |
| `polypaint_stage_master` | 1281 | Colors | STAGING | separate staged owner; no original commit |
| `polypaint_swap_master` | 1362 | Colors | EXCHANGE | generic swap; classify actual caller and ownership |
| `polypaint_grid_ensure_master` | 1369 | Colors | ALLOCATE | lazy materialization; return writable pointer, not itself proof of final write |
| `polypaint_grid_discard` | 1465 | Colors | RESIZE | dense -> implicit; verify logical equivalence or mark content change |
| `polypaint_resample` | 1477 | Colors | RESIZE/WRITE | level change |
| `polypaint_grid_ensure_from_base` | 1664 | Colors | ALLOCATE/SYNC | lazy seed from base attribute |
| `polypaint_write_coarse_sample` | 1741 | Colors | WRITE | coarse sample updates retained master |
| `faceset_quad_write_shadow` | 1835 | FaceSets | STAGING | existing shadow path; not persistent authority |
| `faceset_paint_grid` | 1889 | FaceSets | WRITE/RESIZE | actual point master assignment and uniform compaction |
| `faceset_grid_swap` | 1963 | FaceSets | RESTORE/WRITE | Undo exchange incl uniform/dense |
| `faceset_clear` | 2010 | FaceSets | DELETE | master destruction |
| `faceset_ensure_from_mesh` | 2024 | FaceSets | CREATE/SYNC | seed from L0 category |
| `faceset_grid_ensure_dense` | 2080 | FaceSets | ALLOCATE | writable pointer escape |
| `faceset_resample_up` | 2095 | FaceSets | RESIZE/WRITE | level refinement |
| `merge_visible_to_base` | 2358 | Positions | WRITE/DELETE | merge layers into base |
| `bake_visible_to_base` | 2467 | Positions | WRITE | base bake |
| `free_layer` | 2521 | Positions | DELETE | layer payload destruction |
| `allocate_layer_grids` | 2537 | Positions | ALLOCATE | descriptor creation |
| `corner_storage_binding_set` | 2593 | Topology | TOPOLOGY | ordered binding replacement |
| `remap_surviving_corners_prevalidated` | 2949 | All | TOPOLOGY/EXCHANGE | heterogeneous remap publication |
| `remap_after_topology_edit` | 3194 | All | TOPOLOGY/EXCHANGE | validate orientation and ordered corner ids |
| `add` | 3693 | Positions | CREATE | new logical layer |
| `remove` | 3721 | Positions | DELETE | retire layer |
| `merge_layers_validated` | 3764 | Positions | WRITE/DELETE | merge destination/source identities |
| `move` | 4000 | Positions | METADATA | stack order, not identity |
| `group_delete` | 4272 | Positions | DELETE/METADATA | multiple layer lifetimes |
| `group_toggle_visibility` | 4322 | Positions | METADATA | composed geometry dependency |
| `set_solo` | 4434 | Positions | METADATA | composition |
| `set_visible` | 4444 | Positions | METADATA | composition |
| `copy_layer` | 4473 | Positions | CREATE/ALLOCATE | copy vs restore depends on caller |
| `detach` | 4516 | Positions | TRANSFER | undo detached ownership; not ordinary delete |
| `duplicate` | 4522 | Positions | CREATE | new logical layer |
| `copy` | 4547 | All | CREATE/COPY | original vs evaluated or Undo copy must be distinguished |
| `bake_texture_displacement_to_active` | 4755 | Positions | WRITE | direct layer bake |
| `grid_ensure_impl` | 4856 | Positions | ALLOCATE | writable pointer escape |
| `grid_ensure` | 4895 | Positions | ALLOCATE | public writable accessor |

### editors/sculpt_paint/mesh/sculpt_paint_color.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `do_paint_brush_grids_cpu_prepared_v02` | 694 | Colors | WRITE | prepared stroke calls coarse writer; audit parallel completion |
| `do_paint_brush_grids_cpu` | 794 | Colors | WRITE | alternate direct/prepared route; distinguish fallback and no-op |

### editors/sculpt_paint/mesh/sculpt.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `SculptPaintStroke::done` | 8397 | Mask/Positions | SYNC/VIEW | stroke lifecycle; not a universal writer |
| `sculpt_polypaint_prepare_stroke_master` | 8638 | Colors | ALLOCATE/TRANSFER | attribute activation and preflight |
| `PositionDeformData::deform` | 11133 | Positions | WRITE | L0 base deltas; direct entry |

### editors/sculpt_paint/mesh/sculpt_face_set.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `hr_boundary_edit_v17` | 2840 | FaceSets | WRITE/RESIZE | direct stored.uniform_id / totid changes bypass common writer |
| `rc10_grow_shrink` | 2943 | FaceSets | WRITE/RESIZE | direct descriptor replacement |
| `gesture_apply_mesh` | 4283 | FaceSets | WRITE/RESIZE | direct grid reset in L0 gesture route |
| `delete_geometry` | 3130 | All | TOPOLOGY | geometry deletion; establish remap/restore coverage |

### editors/sculpt_paint/mesh/brushes/draw_face_sets.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `do_draw_face_sets_brush_grids` | 528 | FaceSets | WRITE/VIEW | brush route and PBVH tag; prove per-grid publication |

### blenkernel/BKE_sculpt_facesets_visibility_rc2.hh

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `ensure` | 103 | Visibility | ALLOCATE | MDisps.hidden materialization |
| `project` | 120 | Visibility | VIEW | master -> CCG, no persistent publication intended |
| `change` | 176 | Visibility | WRITE | bitmap modification |
| `project_faces` | 228 | Visibility | SYNC/WRITE | retained -> mesh visibility attribute |
| `import_legacy_exact` | 246 | Visibility | SYNC/WRITE | legacy CCG -> retained bitmap |
| `import_native` | 288 | Visibility | SYNC/WRITE | native import |
| `exchange` | 397 | Visibility | RESTORE/WRITE | snapshot exchange |

### editors/sculpt_paint/mesh/sculpt_undo.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `restore_color_grids` | 1121 | Colors | RESTORE | direct master swap at 1239 |
| `restore_mask_master` | 1268 | Mask | RESTORE | direct GridPaintMask swap at 1296 |
| `restore_face_sets` | 1411 | FaceSets | RESTORE | base attribute swap |
| `restore_face_sets_grids` | 1483 | FaceSets | RESTORE | retained categorical restore |
| `restore_geometry_data` | 1618 | All | RESTORE/TOPOLOGY | mesh data replacement |
| `restore_geometry` | 1657 | All | RESTORE/TOPOLOGY | geometry Undo |
| `sculpt_layer_undo_deleted_group_restore` | 1741 | Positions | RESTORE/CREATE | layer lifecycle restore |
| `sculpt_layer_undo_merged_group_restore` | 1820 | Positions | RESTORE | group merge restoration |
| `sculpt_layer_undo_metadata_restore` | 1921 | Positions | RESTORE/METADATA | metadata restoration |
| `sculpt_layer_undo_persistent_payload_swap` | 2037 | Positions | RESTORE | direct HR layer payload exchange |
| `sculpt_layer_undo_persistent_restore` | 2145 | Positions | RESTORE | persistent restore driver |
| `restore_mask_master_step` | 2630 | Mask | RESTORE/SYNC | master restore and L0 synchronization |
| `restore_list` | 2686 | All | RESTORE | mixed channel driver; direct L0 delta swap 2764; visibility flush 2960 |
| `step_decode_undo_impl` | 4866 | All | RESTORE | Undo boundary |
| `step_decode_redo_impl` | 4876 | All | RESTORE | Redo boundary |

### blenkernel/intern/multires_reshape_util.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `allocate_displacement_grid` | 619 | Positions | ALLOCATE/RESIZE | raw storage allocation |
| `ensure_mask_grids` | 651 | Mask | ALLOCATE | grid mask initialization |
| `multires_reshape_ensure_grids` | 675 | Positions/Mask | ALLOCATE | raw reshape allocation |
| `multires_reshape_object_grids_to_tangent_displacement` | 810 | Positions | WRITE | writes through grid element access; original vs scratch context matters |

### blenkernel/intern/multires_reshape.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `multiresModifier_reshapeFromCCG` | 220 | Positions/Mask | WRITE/SYNC | may target scratch mesh; classify destination |
| `multires_stage_subdivided_layer` | 713 | Positions | STAGING | prepublication |
| `multires_publish_subdivided_layer` | 841 | Positions | RESIZE/EXCHANGE | publish new layer grid descriptors |
| `multires_publish_empty_subdivided_layer` | 879 | Positions | RESIZE | empty representation |

### modifiers/intern/MOD_multires.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `copy_data` | 84 | All | COPY | original/evaluated copy distinguish |
| `free_data` | 109 | All | DELETE | owner lifetime boundary |
| `blend_write` | 178 | All | SERIALIZE | not persistent in-memory mutation by itself |
| `blend_read` | 234 | All | RESTORE/CREATE | fresh runtime identities after read; validation may replace invalid descriptors |

### blenkernel/intern/customdata.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `layerSwap_mdisps` | 593 | Positions/Visibility | TOPOLOGY | corner orientation swap |
| `layerCopy_mdisps` | 623 | Positions/Visibility | COPY | deep copy |
| `layerFree_mdisps` | 644 | Positions/Visibility | DELETE | free descriptors |
| `layerRead_mdisps` | 659 | Positions | RESTORE | external payload read |
| `blend_read_layer_data` | 4965 | Positions/Mask/Visibility | RESTORE | CustomData read |

### bmesh/intern/bmesh_mesh_convert.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `BM_mesh_bm_to_me` | 1889 | All | TOPOLOGY | topology conversion calls multires_topology_changed |

### editors/undo/memfile_undo.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `memfile_undosys_step_decode` | 151 | All | RESTORE | global Undo; revoke old owner/payload epochs |

### makesrna/intern/rna_modifier.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `rna_MultiresSculptLayer_strength_set` | 1533 | Positions | METADATA | strength composition and pending commit |
| `rna_MultiresSculptLayer_visible_set` | 2014 | Positions | METADATA | visibility composition and pending commit |
| `rna_MultiresModifier_active_layer_set` | 2047 | Positions | METADATA | active layer transition |
| `rna_MultiresModifier_sculpt_levels_set` | 2154 | Positions/Mask | VIEW/SYNC | level switch commits then mask synchronization |

### editors/sculpt_paint/mesh/sculpt_ops.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `multires_face_sets_from_base_exec` | 323 | FaceSets | SYNC/WRITE | explicit base->master initialization |
| `sculpt_multires_polypaint_attribute_exec` | 645 | Colors | TRANSFER/METADATA | attribute transaction; inspect failure paths |
| `object_sculpt_mode_exit` | 3100 | All | SYNC/VIEW | exit flush; do not treat as sole commit |

### editors/sculpt_paint/mesh/paint_mask.cc

| Anchor | Line hint | Channel | Event | Audit note |
|---|---:|---|---|---|
| `publish_exact_mask_operator` | 725 | Mask | SYNC/WRITE | mask operator publication |

## Open coverage (block cache and authoritative native generations)

- Whole-tree alias/call-graph audit of base attributes through RNA/Python, generic attribute writers, BMesh, mesh copy/replace, modifier application, external CustomData, versioning, import and global Undo. Need all topology operators, split/separate/extract/join, subdivision/unsubdivision, delete higher, symmetry, geometry replacement.
- Paint/Blur/Smear CPU/GPU, filters, fill, vertex paint, named attribute removal/rename, mask gestures/expand/filter, hide gestures, Sculpt Layers strength/symmetry/bake and all worker completion paths; inspect direct writes through aliases and spans.
- Resolve real functions for all scanner candidates, classify original vs evaluated/staged destination and lifecycle, verify exact success/failure/no-op contract. Scanner is lexical and can miss indirect writes and generate false positives.
- Native hooks should begin with one well-bounded writer and a scoped owner token, with fault injection, no-op test, attribute switching, layer creation/delete/Undo and stale-owner test. Keep coverage zero until evidence, and T10.3/T12.4 publication disabled.

## Reproduce

From repository root: `python doc/sculpt_extended/tests/audit_t12_native_writers.py --output t12_writer_candidates.json`. It validates anchor presence and scans tracked C/C++/Python source for direct storage and API references. Run `--self-test` for lexical matcher tests. The resulting candidates are NOT authoritative coverage, even when anchor checks succeed. Full checkout required for complete lexical scope; use pinned revision to reproduce source line hints (script added in following commit).

