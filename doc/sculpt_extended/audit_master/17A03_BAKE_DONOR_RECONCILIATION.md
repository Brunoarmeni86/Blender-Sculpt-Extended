# 17A03 — Baking donor reconciliation
Direct source inspection 2026-12-22, source/blender/render/intern/multires_bake.cc:
| Pin | Blob | Lines (split count) |
|---|---|---:|
| Historical bake 3b054bfa95fb1cd3361bd444f507f346a49c2c64 | 08e0e05414d21e75ace972b998a56b17e83f7666 | 2616 |
| BUILD10 86b6f5c8fc13375db8c7e46ddaa4bc770cd5e36d | 154db117c611a7603b5fc564dbc7dc6aef837c4a | 3897 |
| M05 C04 2a4b0c85b93e8a0087bcc0306bb5fe8e803074eb | 154db117c611a7603b5fc564dbc7dc6aef837c4a | 3897 |
| 5.4 migration e92c1207f4a3dfd49e1b397915401acff05e0923 | 2264ce55eeb7e325c9ba6786a2293a20bf734068 | 2615 |
| 5.4 baseline 03f1ea00dab3d4926d1477d8183491906418083f | 2264ce55eeb7e325c9ba6786a2293a20bf734068 | 2615 |

Normal/Vector Cycles TBN helpers and flags, SS, TRACE and UV_COVERAGE present in all inspected pins. Presence does not establish semantic equality or runtime qualification. BUILD10 and M05 identical file; migration and baseline identical file.

BUILD10 contains additional native infrastructure absent by symbol/flag in both inspected 5.4 pins: bake_passes_impl, bake_prepared_pass, prepare_bake_reference, build_bake_image_faces, bake_quad_outside_tile. Additional flag suffixes (BLENDER_MULTIRES_BAKE_ prefix): CORRECTED_L0_R05, BATCH_REDUCE_V01, UV_CULL_V01, IMAGE_INDEX_V01, REUSE_OWNER_V01, COMPACT_OWNER_V01, RELEASE_SCRATCH_VSE03, MEMORY_TRACE_VSE03, PARALLEL_NORMALIZE_V01, SINGLE_INIT_V01, REUSE_CPU_ASSETS_V01, STAGE_OUTPUT_V01, STAGE_MIB, REUSE_MESH_ARRAYS_V01, REUSE_TANGENTS_V01, RELEASE_SAMPLED_CCG_V01, RELEASE_HIGH_NORMALS_VSE03, DETACH_EVALUATOR_V01, REUSE_REFERENCE_V01. Also BLENDER_EXTENDED_BAKE_PROFILE.
This is direct evidence of advanced multipass and memory infrastructure in the donor, not merely a design. Do not infer simultaneous map execution, extreme mesh qualification, default admission or speedup from symbols. Recover call sites, headers, RNA/operator integration, native tests and reports next. Port gap applies only to inspected pins/file, not every 5.4 branch. No source changes; M05 scope freeze remains.
