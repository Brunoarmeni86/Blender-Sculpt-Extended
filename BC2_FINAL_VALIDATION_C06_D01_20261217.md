# BC2 native final validation — 2026-12-17

Validated executable source hash: `28ef5e143fea`. Real fixture: LionSculpt, object WildAnimal.005, 7025 base vertices, 7024 faces, 28094 corners, ten legacy Sculpt Layers. This is a validation record, not a release certification.

## Results

| Campaign | Result |
|---|---|
| VERIFY03A FIX01 | L6 to L3/L4/L5: 3/3 successful, 11.394/11.770/13.200 seconds end-to-end; source unchanged |
| C01 | Reopen and RNA inventory of all three reduced fixtures; ten layers retained |
| C02 L3 | 24/24 bitwise, 32,364,432 scalar components |
| C03 L4 | 24/24 bitwise, 129,457,296 components |
| C04 L5 | 24/24 bitwise, 517,828,752 components |
| C05 | A direct L6→L3 versus B L6→L5→L3, C L6→L5→L4→L3, D L6→L4→L3: 72/72 bitwise, 97,093,296 components |
| C06 | A/B, A/C, A/D observable inventory equal; 17 attributes hashed |
| D01 | 3/3: protected active and source Join rejected, ordinary Join positive control successful |

Total reported numerical comparisons: 144/144, 776,743,776 scalar components, maximum absolute difference zero. C02–C05 compare evaluated coordinates and normals in 12 configurations (base, ten individually enabled layers, original stack). Metadata and topology counts equal. C03/C04 and C05 protected file hashes unchanged. C06/D01 gate confirms all five protected files unchanged.

C06 verifies base coordinates, edge connectivity, corner indices, polygon starts/sizes and observable attribute hashes including .sculpt_layer_vertex_id, .sculpt_layer_corner_id_v2, .sculpt_layer_corner_prev_v2, .sculpt_layer_corner_next_v2, .sculpt_layer_face_size_v2, .sculpt_mask, UVMap, .corner_vert and .corner_edge. custom_normal and .edge_verts were not read directly; edge connectivity was separately hashed.

D01 exact rejection: “Cannot join 'WildAnimal.005': Multires layer/color/Face Set data requires explicit migration; use a baked duplicate without these masters”. Both rejected cases preserved object/mesh pointers, datablock counts, evaluated geometry and observable inventory. Ordinary Join returned FINISHED.

## Qualification and open gates

- Reports were inspected; raw numerical arrays are not retained in the report archives. Bitwise claims are based on recorded comparison results, not independent recalculation.
- Layer contribution effectiveness, internal High/Axis/Low payloads, HR Mask and Hidden are not directly certified. C05 and C06/D01 explicitly mark internal payload certification false.
- Join coverage is limited to tested real-mesh active/source cases and ordinary positive control; shared-mesh users and other companion variants remain unqualified.
- Four recurring startup RNA errors: .normal_node, .vector_tangent_node, .vector_object_node, .displacement_node (empty string passed). Origin and impact not established.
- C03/C04 end-to-end timing asymmetry warrants recording, not an isolated performance conclusion.
- Earlier VERIFY03A attempts failed; FIX01 preparation and reduction tests supersede only the preparation objective, not subdivision qualification.
- No new C++ changes warranted by these reduction results. Keep architecture/secondary optimization work for Blender 5.4 unless a release-blocking defect is demonstrated.

## Next steps

E01-A L3→L4 DEFAULT/OFF, then E01-B L4→L5 and E01-C L5→L6 conditional on correctness and memory. Record actual subdivision time, peak memory, geometry/normals, layer metadata, identities, persistence and failure handling. Complete HR Mask/Hidden, interactive Undo/Redo, RNA01 classification, then clean build and binary verification. Do not mark release complete before these gates.

## Evidence manifest

Original archives retained locally; only this textual record is committed. SHA256 identifies the exact reviewed archive.

| Archive | SHA256 |
|---|---|
| BC2_VERIFY03A_FIX01_20261217_094617_REPORT.zip | 24dea837c22b555eacc4b1f7136f68cd3345220d07a3e277e3325e7e12be299f |
| BC2_VERIFY03A_FIX01_20261217_094617_C01_REPORT.zip | 47a62f64f24beefb7daa087b777d51a5542f7b0edfef60fcaf8943fb0c918fea |
| BC2_VERIFY03A_FIX01_20261217_094617_C02_REPORT.zip | 8d2373c969fb94ef0e850e23f0326b612007ade5bf7b3ee238ab285acf6714ab |
| C03_C04_FIX01_20261217_095408_FULL_REPORT.zip | bd25ac351de23f70122b8126e9356215a1bde1a9da5fe4969ff460c38650c02a |
| C05_C06_20261217_102915_REPORT.zip | 505d36e8672528c1f988338d90b824374e68077cd8551d9712309cacc9ea62e8 |
| C06_D01_20261217_103752_REPORT.zip | 7da96ee3255ee206cc5465156ee6cf19b55ace9daea7a703dedf3d7f0e163364 |

Related static audit: FIX05_NATIVE_REDUCTION_SYNC_JOIN_AUDIT.md.
