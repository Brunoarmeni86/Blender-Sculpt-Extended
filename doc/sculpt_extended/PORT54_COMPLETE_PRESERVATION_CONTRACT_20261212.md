# PORT54 — complete preservation contract (2026-12-12)
User direction: port the whole Sculpt Extended project, not only XPERF. All production features, validated optimization results, fixes and tools must be accounted for. User scope correction (2026-12-12): physics brushes and experimental deformation systems are explicitly excluded from the 5.4 migration, including any separate qualification lane for this migration. Preserve their historical branches unchanged for possible future work, without integrating them or making them release gates. Keep ordinary native Pose/Grab/Elastic/Move/Rotate/Scale and established detail preservation needed by production Multires; this is a distinction from experimental deformation development. No silent omissions within the revised scope. Other experiments remain separately classified; superseded/rejected implementations remain traceable, not automatically enabled. This is not a declaration of completed porting.

## Sources
- All 122 visible branch refs pinned in port54_all_branch_pins_20261212.json (includes audit branch; deleted refs/tags still need inventory).
- Current donor 361abc4c6c830cef81088fc4953ddbbe53566430 (CLEAN FIX02 shadow).
- Historical release baseline 09a16d4b8482200101cb30728881ca4524edf019 (November 4 release).
- Target cb2693cfa64ec17e028002694d11d864c3442bce, official Blender 5.4 alpha.
- Historical migration/54-source-v30b3 is still 5.2.3 according to its version header; do not assume porting is already done.
- Read MASTER_ROADMAP_CODEX_20261108.md, PRE54_SYMMETRY_REMESH_FIXES_V01_20261108.md and MIGRATION_54_PERFORMANCE_PRESERVATION_20261106.md on their pinned source branches. Current CLEAN alone is not proof of complete coverage.

## Mandatory coverage lanes
| Lane | Scope | Native 5.4 status |
|---|---|---|
| SYM01 | Local/reference plane symmetry, translate/rotate, gizmo, snap, anchor, rebind, independent axes, combined native/reference symmetry, Feather, additive Strength transition | Not ported |
| SYM02 | Multires symmetry of base and layer detail; reciprocal topological cage correspondence, posed geometry, self-mapped grids and sparse pair processing | Not ported |
| SYM03 | Copy shape vs copy topology, protected-mask symmetrize, transition/collar, attribute preservation, masked remesh | Not ported; historical WIP not production-qualified |
| LAY01 | Sculpt Layers, groups, sparse zero, selection/strength/visibility, local commit, preserve other layers, snapshots, merge/flatten/bake visible, hidden layers | Not ported |
| MR01 | Multires stable owner/corner identity, High/Axis/Low, evaluator, persistence, level/mode transitions, edit-mode remap, shape keys, displacement texture, shrinkwrap | Not ported |
| UNDO01 | Local/multilevel Undo/Redo, first stroke, CCG authority, channel-independent recovery, save/reopen, structural operations | Not ported |
| CH01 | Polypaint HR and multichannel, HR Face Sets, Mask, visibility, color undo, bake/UV | Not ported |
| BR01 | Smooth Very Strong Classic, isolated/layer-aware smooth, adaptive stroke, pressure, brush assets/controls and special tools | Not ported |
| TR01 | Ordinary production Pose/Grab/Elastic/Move/Rotate/Scale, existing pivot and validated Multires detail-preservation behavior only | Not ported; experimental deformation, anchored projection/transport research and unqualified geodesic variants excluded |
| PHYS01 | Physics brushes and experimental deformation (Warp/CUDA simulation, contact, plasticity, swept strokes, V12–V33 lineage) | OUT OF SCOPE; historical source retained, no port or qualification required |
| PERF01 | PERF03/PERF06/T11/S02–S08, XPERF/EXTREME, sparse prewrite/journal, regional evaluation, normal provider, PBVH, cache budget, GPU buffers, FP32 shadow | Portable 8/8; S06/S08 patch checks PASS, native build and parity pending |
| IO01 | ZBrush layer import/export, texture paint surface draw, baking engine, UDIM, UI, workflow and packaging | Not ported; reconcile historical implementations |
| OTHER01 | GuidedQuad, surface mapping, Cycles experiments, remesh research, additional tools and docs across all branch refs | Inventory pending; do not confuse unrelated variants with production |
| RESEARCH01 | Virtual sculpt, adaptive regional LOD, microdetail, poseable symmetry, NanoMesh, roll and other design proposals | Preserve code/specs; distinguish implemented from proposed |

## Verified current donor symmetry source anchors
- DNA_object_types.h cea6d9497f4fca4300faa5d21d43059a1d8bfbea and rna_object.cc dea3ff21726cd310fe8c9d35909ad3634bd52294: reference location/rotation, offset, axes, routing, combine setter.
- editors/sculpt_paint/mesh/sculpt.cc 62d2426146ac4b4acd2685a0d22665f4bd5d6b4a: reference_symmetry_read/prepare, point/direction transforms, cached stroke routing.
- blenkernel/intern/multires_detail_symmetry_preview.hh 1844cdef4b16a2e76383326a5c29c99ea1a3e8e2: build_topological_mirror_map, symmetrize_active_detail, symmetrize_multires_base, reciprocal map rejection, staged sparse partner grids, self-map handling.
- scripts/startup/sculpt_extended_integrated/: symmetry_multires.py, symmetry_shape_v2.py, symmetry_topology_mask.py, symmetry_transition_build.py, symmetry_transition_uv.py, symmetry_surface.py, symmetry_reference_preview_transition.py, reference_native_snap.py, reference_hotkeys_v2.py, masked_remesh.py.
- Tests: pre54_symmetry_remesh_regression.py and symmetry_strength_transition_probe.py. The former can skip unavailable native properties: a skip cannot qualify the feature. Require explicit executed-lane receipt, actual strokes and layer state. Test arbitrary translated/rotated plane, native/combined transitions, overlapping passes, Feather, L0/Lmax, layer/base detail, source unchanged, masks, self-paired grids, posed/mismatched topology, undo and reopen. Preserve exact protected geometry; refuse ambiguous matches.

## Process and closure
For each branch: record merge base with donor, unique paths, exact blobs and historical status. Reconcile duplicates and replacements, then assign functional owner. Every distinct feature/optimization requires source ref, target implementation or equivalent upstream replacement, dependency, test evidence, benchmark if relevant, and explicit decision PORT / REPLACE_WITH_EQUIVALENCE / RESEARCH_ISOLATED / SUPERSEDED_WITH_PROOF / BLOCKED. No unresolved in-scope lane may be called complete. Explicitly excluded physics/deformation research is not a migration blocker; label OUT_OF_SCOPE rather than BLOCKED. The historical inventory may include these branches for provenance only. Do not copy all branches over each other: mutually exclusive historical algorithms and failed variants need traceable reconciliation. Do not lose historical validated performance. Keep all release and CLEAN refs intact.

## 2026-12-17 — BC2 donor evidence and preservation decision

Retain historical pins above; additional tested 5.2 candidate `28ef5e143fea` is not yet a certified release or replacement donor. E01 34/36, L4/L5 complete, L6 10/12. LionSculpt ten legacy layers, L4/L5 median integrated operator speedups 4.45x/4.37x vs same BSE binary with flags OFF; L6 first two DEFAULT 29.033/27.577 s vs OFF 120.979/155.476 s. L6 OFF_V06 72/72 bitwise comparisons, 6,213,943,728 scalar components, zero coordinate/normal residuals. Preserve topology checks, exact reference comparisons and raw timing outliers; cause of outliers unverified. No upstream 5.4 performance claim.

Mandatory PERF01/MR01 carry-forward: all 17 default-enabled flags in source/blender/blenkernel/intern/multires_subdivide_flag_policy.hh (prefix BLENDER_SCULPT_SUBDIVIDE_): PARALLEL_V01, ZERO_V01, MOVE_SCRATCH_V02, COARSE_REUSE_V02, TOPOLOGY_V03, REGIONAL_V03, BASE_PHASE_V03, MASK_SCRATCH_V04, PREPARE_PARALLEL_V04, COMBINED_V05, GRID_OWNER_V06, LAST_WRITER_V07, DETAIL_CACHE_V08, ORIGINAL_XYZ_V08, DIRECT_TANGENT_V09, ZERO_SCAN_V10, SUPPORT_SCRATCH_V10. V06 priority for repeatability. Preserve semantics, diagnostics, fallback and ownership safeguards; adapt to native upstream APIs and require equivalent evidence before replacing any optimization. Integrated benchmark does not isolate all individual effects.

MR01/UNDO01/CH01: carry reduction and Join safety audit, coincident sampling, sparse layer storage, legacy zero UID semantics, persistent companions guard, master/evaluator lifecycle. Requalify persistence, HR Mask/Hidden, Undo/Redo, startup RNA diagnostics and clean native build. B43 compensated publication remains separately gated. Preserve ordinary production Draw Transport and layer animation; experimental deformation research remains excluded, as do physical brushes. Freeze 5.2 architecture; only demonstrated functional defects justify changes. Do not start migration from an uncertified candidate without recording its status.

References: [approved freeze](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/5aa5cce3ce28bbfd5e91e6c5f3956fc4cd9ded22/BC2_FINAL_BUILD_FREEZE_DECISION_20261217.md), [E01 checkpoint](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/b9c9fdf9cfd18532a342ccea85a7424117d8eaee/BC2_E01_B_COMPLETE_C_R1_20261217.md), [engineering register](https://github.com/Brunoarmeni86/Blender-Sculpt-Extended/blob/8039ac4abf7767c2b75a2dc19d04285f6100a100/doc/sculpt_extended/PORT54_ENGINEERING_REGISTER.md). Final E01 source-integrity report pending. No C++ changes or new native 5.4 qualification.
