# Native code map — pass 01
2026-12-19. Direct source reads at 9cb538916151f50f1bc98ca985ce2c40664fb042. Historical audit baseline, not latest integration. See 01_FEATURE_INVENTORY.md.

## Directly verified
All paths relative to source/blender.
| Path | Blob | Anchor | Observed contract |
|---|---|---|---|
| blenkernel/intern/multires.cc | dc71219ca9821f975de612f690862189d2edcc0c | 19708–19778, multires_retire_sculpt_view_after_flush, multires_symmetry_legacy_transfer | Retires regional proof and PBVH; CCG dereference only with PBVH; legacy transfer holds boundary and retired pages through retirement; no post-publication flush |
| blenkernel/intern/multires_sculpt_layers.cc | 83ca58d13948d348924312d528690bfc03739fac | 5894–5965, copy_layer, clone_detached | Deep copies UID, strength, flags, Axis/Low, base deltas, High/hidden; invalid correction sentinel -1; optional retained corner filtering and allocation journal |
| blenkernel/intern/multires_reshape.cc | 2e5e699ca746746ce14615e0ab849bc20fb19ae2 | 2368–2445, multiresModifier_subdivide_to_level | Level cap 13, admission before mutation; compensated branch validates binding, ownership and Axis/Low; detached eval mesh may share COW pages; no corrected rebase admission inferred |
| editors/sculpt_paint/mesh/sculpt_undo.cc | 0dba8a74458b497c10804786764092a94271b27c | 3138–3180, sculpt_layer_undo_persistent_restore | Lower-level Position route before persistent-only gate; matching frame/topology, clean mask/hidden, idle caches; deferred native swap then detail-preserving Commit; env default unless disabled |
| blenkernel/BKE_multires_transaction.hh | 6dff9c56d3e0a18e5b64cc6afd73e5c5382beabb | header 1–25 | Non-owning staging contract; no-fail exchanges after seal; no synchronization or rollback supplied by contract itself |

## Recovered anchors (prior audit, not independently reread here)
- multires.cc: 20030–20155 level transition; 20450–20640 Delete Higher; 16660–16855 fixture exchange/recovery.
- multires_reshape.cc: 1636 WriteTargets.prepare; 2126 Face Sets staging; 2203 L0 layer staging; 4140–4175 ordinary structural publication.
- multires_sculpt_layers.cc: 6122 onward private Separate subset.
- sculpt_undo.cc: 2761 onward persistent_payload_swap; High staging not proof of Axis/Low stroke Undo.
- MOD_multires.cc: 154–195 copy/free; customdata.cc: 637–800 nested MDisps/mask copy/free, 3399 writable access.
- sculpt_ops.cc: 3283–3425 detail symmetry preview; 4357–4463 standard Mesh/Dyntopo symmetry.
- PORT54 historical anchors: pbvh.cc f3dd5c1429eb 830–910 sparse journal, 1450–1565 normals; draw_pbvh.cc e1d8cece735f 3087 onward compact draw; paint_stroke.cc 0b21cda82eec 799–819 adaptive stroke; object_remesh.cc f3e7d732b5a0 112–150 protected remesh dispatch.

## Dependency and verification queue
Original storage -> detached staging -> owner/binding/exclusion checks -> publication -> view retirement/rebuild -> history and verification. This is a recovered architectural pattern, not a proof that every operator implements it.
Next reconcile corrected subdivision, SYMFINAL and Undo candidate against pinned baseline; identify editor entry points, depsgraph readers, Shape Keys, BC2 and ordinary Sculpt paths. Preserve old audit anchors; record moved lines and changed blobs separately. No native edits or tests.
