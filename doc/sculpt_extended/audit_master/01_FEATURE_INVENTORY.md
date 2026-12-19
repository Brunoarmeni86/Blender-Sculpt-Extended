# BSE feature inventory — recovery pass 01 (2026-12-19)

Sources: pinned general convergence (9cb538916151), PORT54 feature audit (cf579abe7f82), STABLE01 RC2 (61f75664c6f5); see [index](00_PROJECT_INDEX.md). This is a documentary recovery pass, not fresh source or native qualification. IDs are new inventory labels, not historical campaign IDs. Activation unknown unless explicitly documented. All rows require reconciliation with later branches.

| ID | Feature / domain | Historical source anchor | Recovered state / limitation |
|---|---|---|---|
| F01 | Sculpt Layers, High/Axis/Low, CCG | multires_sculpt_layers.cc; multires.cc | Native storage and exchange; corrected structural publication coverage incomplete in audit |
| F02 | Owner/master/view identity | BKE_multires_owner_registry.hh; BKE_multires_master_write_observations.hh | Diagnostic generations and registry; not universal write authority |
| F03 | Mutation exclusion and recovery | BKE_multires_mutation_batch.hh; BKE_multires_publication_recovery.hh | Native mechanisms; complete participant census unproven |
| F04 | Reversible payload exchange | intern/multires_native_layer_exchange.hh; BKE_multires_sparse_owned_exchange.hh | Implemented; external alias and reader proof required |
| F05 | Immutable snapshots | BKE_multires_immutable_page_store.hh | Detached CAS store and High shadow; not production native DNA |
| F06 | Transaction channel plan | BKE_multires_transaction.hh | Revision and channel checks; external exclusion required |
| F07 | Subdivision staging | multires_reshape.cc | Ordinary compact and L0 implicit-zero staging; corrected atomic route requires reconciliation |
| F08 | Subdivision V01–V10 | 28ef5e143fea, PORT54 Dec 17 addendum | 17 flags default-enabled in candidate; CCG evidence only; final gates pending in cited snapshot |
| F09 | Sculpt Undo | mesh/sculpt_undo.cc, cde36e36f42d | Parallel bounded ZSTD, staged High swap; structural and corrected coverage separate |
| F10 | Structural MemFile Undo | memfile_undo.cc; object_modifier.cc | Follow-up audit required; do not infer from stroke Undo |
| F11 | Multires symmetry | sculpt_ops.cc; multires.cc | Legacy native route; corrected fixture vs interactive authority separate |
| F12 | Arbitrary plane, masked topology/shape symmetry | scripts/startup/sculpt_extended_integrated; 50a305d73447 | Historical implementation; December reconciliation required |
| F13 | Separate and Extract | multires_sculpt_layers.cc; sculpt_mask_extract.cc; 39fb55703761,29791d8719e1,d964433b1e0b,75af8b8cc6e3 | Private subset staging, HR extraction and rebase; atomic coverage pending reconciliation |
| F14 | Ordinary Mesh sparse dirty journal V2 | pbvh.cc f3dd5c1429eb | Positions/bounds/normals/mask/visibility/face sets/topology; color bitmap |
| F15 | Ordinary Mesh local normals V3 | pbvh.cc f3dd5c1429eb | Clean-cache early return; distinguish upstream regional algorithm |
| F16 | Compact Draw V4 | draw_pbvh.cc e1d8cece735f | Opt-in position/normal-only viewport path |
| F17 | Adaptive Stroke V1/V2 | paint_stroke.cc 0b21cda82eec; sculpt.cc | Eligibility, pressure, spacing and symmetry must be preserved |
| F18 | Smooth Preserve Shape | brushes/smooth_preserve_shape.hh 1815ae23de36 | 80% normal attenuation, not volume conservation; Mesh/CCG |
| F19 | Protected guided remesh | cd0c653f83ee; object_remesh.cc f3e7d732b5a0; masked_remesh.py c5422821f480 | Surface BMesh, not volumetric OpenVDB fusion; intersection rejection not universally proven |
| F20 | GuidedQuad | 3bbf05f1ab08 | Separate contour/guide prototype |
| F21 | Shared pivot and transforms | FEATURE_DEEP_DIVE_20261030 | Historical automated pass; linked/independent pivot, G/R/S, constraints, snap/cancel/lock |
| F22 | Polypaint HR | checkpoint 20261115 | Sparse overlapping Undo, one-bit coverage, bounded scratch, parallel initialization/projection; historical candidate |
| F23 | HR Mask/Hidden/Face Sets | multires_reshape.cc; multires.cc | Staging and sparse paths; verify each domain and operator |
| F24 | Draw Transport | sculpt_draw_transport_mesh_v01.hh 296f3a670b3a | Stable-topology Mesh backend; historical opt-in; production vs experimental variants separate |
| F25 | Layer animation / Strength / drivers | 3b4428624b7e; PORT54 additional recovery | Historical references; current native paths and tests to locate |
| F26 | Delete Higher, L0 interpolation, topology edit | multires.cc; multires_reshape.cc | Existing routes and corrected refusal; migration and current correction status unknown |
| F27 | Shape Keys, conform Undo/cache | PORT54 additional recovery | Search target, not qualified |
| F28 | Bake Visible / hidden layers, advanced baking | PORT54; STABLE01 RC2 | Parity/memory qualification pending |
| F29 | ZBrush layer export, assets, presets, menus | PORT54 additional recovery | Historical recovery targets |
| F30 | Shared immutable OpenGL Multires indices | October 28 checkpoint | Historical scene 255531696 to 144048 bytes index residency; not universal RAM/VRAM claim |
| F31 | Sample spans / PP01 / Mask Direct | SculptSampleRunBuilder; PORT54 | Primarily CCG; ordinary Mesh applicability unproven |
| F32 | SCP contiguous traversal / fused paint / Jacobi scratch | 55d549ff7bad | Mostly Multires prototypes; native compilation blocker in audit |
| F33 | RC2 bounded coupled solver | 4dd468b92f3b, e6d1c53d470b, 244a9149afd2, 21495cabf932 | Opt-in, bounded groups; native qualification pending in Dec 8 snapshot |
| F34 | RC2 regional acceptance witness | 24a3a692cb75; 7aecd7acf190 | Shadow only; no full oracle removal |
| F35 | RC2 persistence localization | e047e21ec0df; c00647902913 | Diagnostic, not persistence correction |
| F36 | XPERF PBVH/word-clear/journal | STABLE01 RC2 | Separate trace-off benchmarks and exact tests required |
| F37 | EXTREME / VME L9 | PORT54 | Read-only tile/residency research; native editing not completed in cited audit |
| F38 | Physics brushes and experimental deformation | historical project scope | Inventory placeholder; recover actual branches and code before classifying |
| F39 | Ordinary Mask/Hide/Face Sets/paint/redraw | PORT54 MESH07 | Audit individual operators; no blanket GPU or speed claim |

## Reconciliation queue
1. Retrieve PORT54 preservation contract and historical inventory artifact or its manifest.
2. Reconcile BC2 E01 and PR29, corrected subdivision, SYMFINAL, Undo candidate and latest comparison tests.
3. Locate missing animation, physics, baking, export and EXTREME source references.
4. Record per-domain activation and exact test evidence, not just feature names.
5. Produce native code map with pinned paths and actual callers.

No source edits or new tests. The general inventory includes research excluded from initial PORT54 migration. Historical evidence is not a claim about current HEAD.
