# SPDX-License-Identifier: GPL-2.0-or-later
"""Source integration gates for experimental binding and inverse index."""
from pathlib import Path
import unittest
ROOT = Path("source/blender/blenkernel")
def read(p): return (ROOT / p).read_text()
class Contract(unittest.TestCase):
    def test_binding_guard(self):
        src = read("intern/subdiv_displacement_multires.cc").split("bool displacement_matches_shape_key_binding(", 1)[1].split("void displacement_free_prepared(", 1)[0]
        for marker in ("data.is_initialized", "data.borrowed_native_shadow", "data.subdiv != &subdiv",
                       "data.mesh != &mesh", "data.mmd != &mmd", "data.mdisps !=",
                       "data.masks !=", "data.faces.data().data()", "data.face_ptex_offset.data()",
                       "data.texture_matrix[col][row]", "offsets[face] != cursor",
                       "data.ptex_face_corner[cursor].face_index != face",
                       "data.sampled_layers[sampled] != &layer"):
            self.assertIn(marker, src)
        # F18 spells the original equality as an explicit refusal.
        self.assertRegex(src, r'if\s*\(sampled != data\.sampled_layers\.size\(\)\)\s*\{\s*return reject\("layer_count"\);\s*\}\s*return true;')
        self.assertNotIn("data.sampled_layers[sampled]->", src)
        shape = read("intern/multires_sculpt_layers.cc").split("bool shape_key_fast_update(", 1)[1]
        self.assertLess(shape.index("displacement_matches_shape_key_binding("), shape.index("if (!reuse_binding)"))
        self.assertLess(shape.index("if (!reuse_binding)"), shape.index("displacement_replaced = true;"))
    def test_tree_index(self):
        build = read("intern/pbvh.cc").split("Tree Tree::from_grids(", 1)[1].split("Tree::Tree(", 1)[0]
        for marker in ("inverse[grid] != -1", "valid && seen == inverse.size()", "pbvh.grid_to_node_ ="):
            self.assertIn(marker, build)
        shape = read("intern/multires_sculpt_layers.cc").split("bool shape_key_fast_update(", 1)[1]
        for marker in ("grid_to_node_index()", "IndexMask::from_indices(indexed_nodes.as_span()", "scan_nodes()", 
                       "scanned[i] != changed_nodes[i]", "if (!covered_grids[grid])"):
            self.assertIn(marker, shape)
        self.assertLess(shape.index("if (!covered_grids[grid])"), shape.index("const double cage_start"))
        self.assertIn("const bool verify_index = !verify_index_env || verify_index_env[0] != '0';", shape)
        self.assertIn("if (use_index && verify_index)", shape)
        self.assertIn("const bool index_enabled = !index_env || index_env[0] != '0';", shape)
        self.assertIn("bool use_index = index_enabled && !inverse.is_empty()", shape)
        self.assertLess(shape.index("const bool index_enabled"), shape.index("const char *verify_index_env"))
    def test_exact_show_noop(self):
        src=Path("source/blender/editors/sculpt_paint/mesh/paint_hide.cc").read_text()
        guard=src.split("static bool exact_show_all_is_noop(",1)[1].split(
            "static wmOperatorStatus hide_show_all_exec(",1)[0]
        for marker in ("rc4_supported(object)", "ccg.dirty.hidden", "ccg.level != mmd.totlvl",
                       "facesets_visibility_rc2::layout", "bits::any_bit_set",
                       "facesets_visibility_rc2::any_hidden", '".hide_poly"', '".hide_vert"', '".hide_edge"'):
            self.assertIn(marker,guard)
        body=src.split("static wmOperatorStatus hide_show_all_exec(",1)[1].split(
            "void PAINT_OT_hide_show_all(",1)[0]
        self.assertLess(body.index("exact_show_all_is_noop(ob)"),body.index("undo::push_begin_ex"))
        self.assertIn("rc4_finish(ob,action==VisAction::Show?1:2)",body)
    def test_mask_restore_view_boundary(self):
        src=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        prepare=src.split("static bool prepare_mask_restore_view(",1)[1].split(
            "static bool restore_mask_master_step(",1)[0]
        for marker in ("multires_layers::commit(object)", "BKE_scene_graph_evaluated_ensure",
                       "BKE_sculpt_mask_layers_ensure", "multires_ccg_view_valid()",
                       "evaluated_mesh->runtime->subdiv_ccg.get() != ss->subdiv_ccg",
                       "ccg.masks.size() != count", "node->mask.size()", "!seen.add(grid)"):
            self.assertIn(marker,prepare)
        body=src.split("static void restore_list(",1)[1]
        self.assertLess(body.index("prepare_mask_restore_view(C"),body.index("bke::object::pbvh_ensure"))
        mask=body.split("case Type::Mask: {",1)[1].split("case Type::FaceSet:",1)[0]
        self.assertNotIn("multires_layers::commit(object)",mask)
        self.assertLess(mask.index("mask_pbvh ="),mask.index("restore_mask_grids"))
        self.assertIn("mask_ss.subdiv_ccg->dirty.masks = true",mask)
    def test_mask_master_promotion_preserves_redo(self):
        src=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        prepare=src.split("static bool prepare_mask_restore_view(",1)[1].split(
            "static bool restore_mask_master_step(",1)[0]
        self.assertIn("!master_seen.add(grid)",prepare)
        self.assertIn("MEM_allocN_len(master_grids)",prepare)
        self.assertIn("MEM_allocN_len(stored.data)",prepare)
        self.assertIn("BLENDER_SCULPT_UNDO_REJECT_MASK_STAGE_AUDIT17",prepare)
        refusal=src.split("if (!prepare_mask_restore_view(C, depsgraph, object, step_data))",1)[1].split("SculptSession &ss",1)[0]
        self.assertIn("step_data.position_restore_rejected = true;",refusal)
        self.assertIn("if (!had_storage) {\n      BKE_sculpt_mask_layers_ensure",prepare)
        body=src.split("static void restore_mask_master(",1)[1].split("static void restore_mask_mesh(",1)[0]
        self.assertLess(body.index("resample_mask_undo_original("),body.index("MEM_SAFE_DELETE(grid.data)"))
        self.assertLess(body.index("grid.data = promoted"),body.index("std::swap(grid.data[j]"))
    def test_modifier_input_cage_ownership(self):
        base=Path("source/blender/blenkernel/intern")
        pipeline=(base/"mesh_data_update.cc").read_text()
        branch=pipeline.split("Mesh *mesh_next = modifier_modify_mesh_and_geometry_set",1)[1]
        branch=branch.split("/* create an orco mesh in parallel */",1)[0]
        self.assertIn("mesh != &mesh_input &&",branch)
        self.assertLess(branch.index("!BKE_subdiv_ccg_adopt_modifier_input"),branch.index("BKE_id_free(nullptr, mesh)"))
        ccg=(base/"subdiv_ccg.cc").read_text()
        adopt=ccg.split("bool BKE_subdiv_ccg_adopt_modifier_input(",1)[1].split("SubdivCCG::~SubdivCCG()",1)[0]
        for marker in ("&result == &temporary_input","temporary_input.runtime->subdiv_ccg",
                       "ccg->owned_l0_evaluation_cage ||","displacement_borrows_multires_mesh",
                       "ccg->owned_l0_evaluation_cage = &temporary_input"):
            self.assertIn(marker,adopt)
        destroy=ccg.split("SubdivCCG::~SubdivCCG()",1)[1].split("CCGKey BKE_subdiv_ccg_key",1)[0]
        self.assertLess(destroy.index("free(this->subdiv)"),destroy.index("BKE_id_free(nullptr, this->owned_l0_evaluation_cage)"))
    def test_native_mdisps_copy_keeps_visibility_independent(self):
        src=Path("source/blender/blenkernel/intern/customdata.cc").read_text()
        body=src.split("static void layerCopy_mdisps(",1)[1].split("static void layerFree_mdisps(",1)[0]
        self.assertIn("d[i].disps = s[i].disps ? MEM_dupalloc(s[i].disps) : nullptr;",body)
        self.assertIn("d[i].hidden = s[i].hidden ? MEM_dupalloc(s[i].hidden) : nullptr;",body)
        self.assertNotIn("if (s[i].disps)",body)
        cmake=Path("source/blender/blenkernel/CMakeLists.txt").read_text()
        self.assertIn("intern/multires_customdata_test.cc",cmake)
    def test_texture_binding_scalar_snapshot(self):
        src=read("intern/subdiv_displacement_multires.cc")
        init=src.split("static void initialize(",1)[1].split("static void eval_displacement(",1)[0]
        self.assertIn("data.top_level",init)
        self.assertNotIn("data.mmd",init)
        sample=src.split("static void eval_displacement(",1)[1].split("static void free_displacement(",1)[0]
        self.assertIn("data.texture.active",sample)
        self.assertIn("data.texture, *data.subdiv",sample)
        self.assertNotIn("data.mmd",sample)
        self.assertIn("data.texture = multires_texture_evaluation(mesh, mmd)",src)
        self.assertEqual(src.count("data.texture.matches(multires_texture_evaluation(mesh, mmd))"),2)
        native=read("intern/multires.cc")
        body=native.split("float multires_texture_displacement_sample(const MultiresTextureEvaluation",1)[1].split(
            "float multires_texture_displacement_sample(const Mesh &mesh",1)[0]
        self.assertNotIn("uv_map_names()",body)
        self.assertIn("(texres.tin - binding.midlevel) * binding.strength",body)
        self.assertIn("std::clamp(delta, -10000.0f, 10000.0f)",body)
        wrapper=native.split("float multires_texture_displacement_sample(const Mesh &mesh",1)[1].split(
            "/* MULTIRES MODIFIER */",1)[0]
        self.assertIn("multires_texture_evaluation(mesh, mmd)",wrapper)
    def test_texture_commit_prepares_once(self):
        src=read("intern/multires.cc")
        self.assertEqual(src.count("const MultiresTextureEvaluation live_texture ="),2)
        self.assertIn("live_texture, *ccg.subdiv, ptex.ptex_face_index",src)
        self.assertIn("live_texture, *ccg->subdiv, ptex.ptex_face_index",src)
        self.assertNotIn("mesh, *ccg.subdiv, mmd, ptex.ptex_face_index",src)
        self.assertNotIn("*mesh, *ccg->subdiv, *mmd, ptex.ptex_face_index",src)
    def test_sparse_layer_resampling(self):
        src=read("intern/multires_sculpt_layers.cc").split("bool resample_all(",1)[1]
        src=src.split("\n}\n",1)[0]
        self.assertIn("if (!grid.disps) {\n        continue;",src)
        self.assertNotIn("if (!grid.disps || grid.level",src)
        self.assertIn("if (old_grid.disps) {\n        new_grid.disps",src)
        self.assertIn("if (!new_grid.disps && !new_grid.hidden)",src)
        self.assertIn("if (new_grid.disps) {\n            for (int axis",src)
        self.assertIn("BLI_BITMAP_SET(new_grid.hidden",src)
        self.assertLess(src.index("grid.totdisp != old_side * old_side"),src.index("MDisps new_grid{}"))
    def test_subdivision_color_preflight_and_no_downsample(self):
        src=read("intern/multires_sculpt_layers.cc")
        body=src.split("bool resample_all(",1)[1].split("\n}\n",1)[0]
        self.assertLess(body.index("!polypaint_resample_validate(mmd, grids_num)"),
                        body.index("MDisps new_grid{}"))
        self.assertIn("mmd.sculpt_color_level < new_level",body)
        self.assertIn("polypaint_resample_prevalidated(mmd, new_level)",body)
        self.assertNotIn("polypaint_resample(mmd, new_level)",body)
        validate=src.split("static bool polypaint_resample_validate(",1)[1].split(
            "static void polypaint_resample_prevalidated(",1)[0]
        self.assertIn("MEM_allocN_len(grid.colors)",validate)
        apply=src.split("static void polypaint_resample_prevalidated(",1)[1].split(
            "bool polypaint_resample(",1)[0]
        self.assertNotIn("return false",apply)
    def test_subdivision_faceset_preflight(self):
        src=read("intern/multires_reshape.cc")
        stage=src.split("struct MultiresSubdivisionFaceSets {",1)[1].split(
            "/* L0 Sculpt Layers need only",1)[0]
        self.assertIn("faceset_master_valid(mmd, mesh.corners_num)",stage)
        self.assertIn("faceset_ensure_from_mesh(staged, mesh, target)",stage)
        self.assertNotIn("faceset_ensure_from_mesh(mmd,",stage)
        self.assertIn("faceset_subdivision_source(",stage)
        self.assertIn("MEM_new_array<MultiresFaceSetGrid>",stage)
        self.assertNotIn("MEM_new_array_zeroed<MultiresFaceSetGrid>",stage)
        self.assertIn("if (mmd.sculpt_face_set_level >= target)",stage)
        self.assertIn("if (!source.ids)",stage)
        publication=stage.split("void publish(",1)[1]
        self.assertNotIn("MEM_new",publication)
        self.assertNotIn("faceset_resample_up",publication)
        self.assertIn("std::swap(mmd.sculpt_face_set_grids, staged.sculpt_face_set_grids)",publication)
        body=src.split("void multiresModifier_subdivide_to_level(",1)[1].split(
            "/** \\} */",1)[0]
        self.assertEqual(body.count("if (!prepare_face_sets())"),3)
        self.assertEqual(body.count("face_sets.publish(*mmd, *mesh, top_level)"),4)
        self.assertNotIn("faceset_resample_up(*mmd",body)
        self.assertLess(body.rindex("if (!prepare_face_sets())"),
                        body.index("multires_subdivide_compact_layers(object"))
    def test_native_subdivision_no_live_materialization(self):
        src=read("intern/multires_reshape.cc")
        body=src.split("void multiresModifier_subdivide_to_level(",1)[1]
        self.assertNotIn("grid_ensure(layer, corner)",body)
        self.assertIn("mode, nullptr, {}, true",body)
        self.assertIn("*layer, base_grids, grids, mesh->corners_num, top_level, true",body)
        self.assertLess(body.index("multires_subdivide_source_storage_valid(*mmd, *mesh)"),
                        body.index("multires_subdivide_compact_layers(object"))
        self.assertIn("else if (layer && legacy_zero_add)",src)
        self.assertIn("prepare_grid(grids[corner], layer_grid, legacy_zero_add)",src)
        self.assertIn("before_layout_change()",body)
    def test_l0_subdivision_prepares_corner_binding(self):
        src=read("intern/multires_reshape.cc")
        body=src.split("if (mmd->totlvl == 0 && !mmd->sculpt_layers.is_empty())",1)[1]
        body=body.split("if (mmd->sculpt_layers.is_empty())",1)[0]
        self.assertIn("multiresModifier_subdivide_to_level_base(object, mmd, top_level, mode, &staged_binding)",body)
        self.assertNotIn("prepare_l0_subdivision_corner_binding",body)
        self.assertIn("std::swap(mmd->sculpt_corner_ids, staged_binding.sculpt_corner_ids)",body)
        self.assertNotIn("bind_initialized_corner_grids",body)
        prepare=read("intern/multires_sculpt_layers.cc").split(
            "bool prepare_l0_subdivision_corner_binding(",1)[1].split(
            "bool bind_initialized_corner_grids(",1)[0]
        self.assertIn("mmd.sculpt_color_attributes",prepare)
        self.assertIn("corner_storage_ids_valid(ids)",prepare)
        self.assertIn("std::equal(ids.begin(), ids.end(), mmd.sculpt_corner_ids)",prepare)
        self.assertLess(prepare.index("!valid_writer(ids)"),prepare.index("ids.span[corner] ="))
        self.assertIn("corner_storage_binding_set(staged, ids.span)",prepare)
    def test_audit17_paired_modified_grid_array_uses_span_api(self):
        undo=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        self.assertIn("modified_grids.as_mutable_span().fill_indices(stage.grids.as_span(), true)",undo)
        self.assertNotIn("modified_grids.fill_indices(stage.grids.as_span(), true)",undo)

    def test_audit16_bounded_mesh_layer_and_ready_commit(self):
        undo=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        helper=undo.split("static bool prepare_undo_nodes_bounded(",1)[1].split(
            "static bool restore_position_mesh(",1)[0]
        self.assertIn("budget / scratch_per_lane",helper)
        self.assertIn("BLENDER_SCULPT_UNDO_STAGE_SERIAL",helper)
        self.assertIn("threading::parallel_for(IndexRange(lanes), 1, work)",helper)
        mesh=undo.split("static bool restore_position_mesh(",1)[1].split("struct GridPositionExchange",1)[0]
        layer=undo.split("static bool sculpt_layer_undo_persistent_payload_swap(",1)[1].split(
            "static bool sculpt_layer_undo_persistent_frame_matches(",1)[0]
        for body,route in ((mesh,"MESH"),(layer,"LAYER")):
            self.assertLess(body.index("seen["),body.index("const auto prepare_node"))
            self.assertLess(body.index('touched_bytes, "'+route+'"'),body.index("BLENDER_SCULPT_UNDO_REJECT_"))
        src=read("intern/multires_reshape.cc")
        self.assertIn("displacements_ready &= grid.disps != nullptr && grid.level == r.top.level",src)
        self.assertIn("if (!displacements_ready || !reshape_context.preserve_paint_mask)",src)
        self.assertIn("skip_originals = detached &&",src)

    def test_audit16_bounded_parallel_ccg_stage(self):
        undo=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        grid=undo.split("struct GridPositionExchange {",1)[1].split(
            "static bool restore_position_grids(",1)[0]
        self.assertLess(grid.index("seen[g].set(true)"),grid.index("const auto prepare_node"))
        self.assertIn("scratch_budget / scratch_per_lane",grid)
        self.assertIn("BLENDER_SCULPT_UNDO_STAGE_SERIAL",grid)
        self.assertIn("threading::parallel_for(IndexRange(lanes), 1, prepare_lanes)",grid)
        self.assertLess(grid.index("if (!valid.load(std::memory_order_relaxed)) { return false; }"),
                        grid.index("bound_positions = const_cast"))
        self.assertIn("if (raw || keep_reverse)",grid)
        self.assertIn("saved_positions = target.as_mutable_span()",grid)
        self.assertIn("std::memcpy(live.data(), saved.data(), live.size_in_bytes())",grid)
        self.assertIn("transaction.exchange(positions, undo_data, modified_grids, false)",undo)
        self.assertIn("paired_grid->exchange(paired_positions, undo_data, paired_modified, false)",undo)

    def test_audit16_refresh_rollback_and_decode_refusal(self):
        undo=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        layer=undo.split("static bool sculpt_layer_undo_persistent_payload_swap(",1)[1].split(
            "static bool sculpt_layer_undo_persistent_frame_matches(",1)[0]
        self.assertIn("BLENDER_SCULPT_UNDO_REJECT_LAYER_REFRESH",layer)
        rollback=layer.split("No new allocation, decode, or recompression",1)[1]
        self.assertNotIn("filter_compress",rollback)
        self.assertNotIn("MEM_new_array",rollback)
        self.assertIn("std::swap(live.disps, stage.missing[j])",rollback)
        self.assertIn("std::swap(undo_data.compressed_layer_disps[node_i], stage.compressed_redo)",rollback)
        self.assertIn("live.disps != stage.published[j]",layer)
        self.assertEqual(undo.count("us->step.decode_rejected_at = &us_iter->step"),2)
        core=read("intern/undo_system.cc")
        load=core.split("bool BKE_undosys_step_load_data_ex(",1)[1]
        self.assertLess(load.index("if (UndoStep *rejected = us_iter->decode_rejected_at)"),
                        load.index("ustack->step_active = us_iter"))
        self.assertIn("undo_dir == STEP_UNDO ? rejected : rejected->prev",load)
        editor=Path("source/blender/editors/undo/ed_undo.cc").read_text()
        self.assertIn("Undo/Redo could not complete the requested step",editor)

    def test_audit16_paired_payload_preparation(self):
        undo=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        layer=undo.split("static bool sculpt_layer_undo_persistent_payload_swap(",1)[1].split(
            "static bool sculpt_layer_undo_persistent_frame_matches(",1)[0]
        self.assertLess(layer.index("BLENDER_SCULPT_UNDO_REJECT_LAYER_STAGE"),
                        layer.index("paired_grid->exchange("))
        self.assertLess(layer.index("paired_grid->exchange("),
                        layer.index("live.disps = stage.missing[grid_i]"))
        self.assertIn("stage.missing = Array<float (*)[3]>(grids.size(), nullptr)",layer)
        body=undo.split("if (paired) {",1)[1].split("  if (!sculpt_layer_undo_persistent_payload_swap(\n          *recorded_layer",1)[0]
        self.assertLess(body.index("grid.prepare("),body.index("*recorded_layer, storage, &grid"))
        self.assertLess(body.index("IndexMask changed_nodes"),body.index("*recorded_layer, storage, &grid"))
        self.assertIn("mode=CCG_SWAP_CLEAN persistent_synced=1",body)
        self.assertIn("return SculptLayerPersistentRestoreResult::Refreshed",body)
        self.assertIn('return reject(recovery_failed ? "LAYER_RECOVERY_FAILED" : "LAYER_STAGE_OR_REFRESH_REJECTED")',undo)

    def test_audit16_position_exchange_stage_and_reversal(self):
        undo=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        grid=undo.split("struct GridPositionExchange {",1)[1].split(
            "static bool restore_position_grids(",1)[0]
        self.assertLess(grid.index("stage.alternate = scratch.as_span()"),
                        grid.index("BLENDER_SCULPT_UNDO_REJECT_POSITION_STAGE"))
        exchange=grid.split("bool exchange(",1)[1]
        self.assertNotIn("filter_compress",exchange)
        self.assertNotIn("filter_decompress",exchange)
        self.assertIn("std::swap(live[k], saved[k])",exchange)
        self.assertIn("positions.data() != bound_positions",exchange)
        self.assertIn("seen[g].test()",grid)
        mesh=undo.split("static bool restore_position_mesh(",1)[1].split("struct GridPositionExchange",1)[0]
        self.assertLess(mesh.index("stage.compressed_redo = scratch.as_span()"),
                        mesh.index("BLENDER_SCULPT_UNDO_REJECT_POSITION_STAGE"))
        self.assertLess(mesh.index("BLENDER_SCULPT_UNDO_REJECT_POSITION_STAGE"),
                        mesh.index("apply_translations(stage.translations"))
        self.assertIn("seen[v].test()",mesh)
        self.assertIn("if (!us->data.position_restore_rejected) { us->step.is_applied = false; }",undo)
        self.assertIn("COMMIT_FAILED_ROLLBACK_BINDING_CHANGED",undo)

    def test_audit16_undo_native_fallback_and_layer_stage(self):
        undo=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        storage=undo.split("struct PositionUndoStorage : NonMovable",1)[1].split("struct SculptUndoStep",1)[0]
        self.assertLess(storage.index("compressed_indices.reinitialize(step_data.nodes.size())"),
                        storage.index("nodes_to_compress = std::move(step_data.nodes)"))
        self.assertIn("BLENDER_SCULPT_UNDO_FAIL_COMPRESS_NODE",storage)
        self.assertIn("if (nodes[i])",storage)
        self.assertIn("data->retained_memory_size()",storage)
        self.assertNotIn("nodes_to_compress.clear_and_shrink()",storage)
        self.assertIn("if (!undo_data.read_positions(i, stage.captured_count, scratch, incoming))",undo)
        self.assertIn("if (!undo_data.read_positions(i, int64_t(grids.size()) * area, scratch, incoming))",undo)
        self.assertEqual(undo.count("if (!undo_data.read_positions("),2)
        self.assertIn("undo_data.raw_node(i)",undo)
        self.assertIn("std::swap(undo_data.compressed_positions[i], stage.alternate)",undo)
        layer=undo.split("static bool sculpt_layer_undo_persistent_payload_swap(",1)[1].split(
            "static bool sculpt_layer_undo_persistent_frame_matches(",1)[0]
        self.assertLess(layer.index("stage.compressed_redo = scratch.as_span()"),
                        layer.index("BLENDER_SCULPT_UNDO_REJECT_LAYER_STAGE"))
        self.assertLess(layer.index("BLENDER_SCULPT_UNDO_REJECT_LAYER_STAGE"),
                        layer.index("live.disps = stage.missing[grid_i]"))
        self.assertIn("seen[g].test()",layer)
        self.assertNotIn("grid_ensure(layer, grid)",layer)
        self.assertIn("MEM_allocN_len(live.disps)",layer)

    def test_audit16_live_reshape_reuses_snapshot_for_rollback(self):
        src=read("intern/multires_reshape.cc")
        rollback=src.split("static void multires_reshape_restore_snapshot(",1)[1].split(
            "static bool multires_reshape_reject_after_assign",1)[0]
        self.assertIn("std::swap(live.disps, old.disps)",rollback)
        self.assertIn("std::swap(mask.data, saved.data)",rollback)
        self.assertIn("live.level = old.level",rollback)
        self.assertNotIn("MEM_new",rollback)
        self.assertNotIn("std::swap(live.hidden",rollback)
        for marker in ("static bool multiresModifier_reshapeFromVertcos(",
                       "static bool multires_reshape_from_ccg_impl("):
            body=src.split(marker,1)[1].split("catch (const std::bad_alloc &)",1)[0]
            self.assertLess(body.index("multires_reshape_store_original_grids"),body.index("multires_reshape_restore_snapshot"))
            self.assertLess(body.index("multires_reshape_restore_snapshot"),body.index("multires_reshape_ensure_grids"))
            self.assertLess(body.index("multires_reshape_reject_after_assign"),body.index("published = true"))
        ccg=src.split("static bool multires_reshape_from_ccg_impl(",1)[1]
        self.assertIn("skip_originals = detached &&",ccg)
        self.assertIn("if (!detached && !published)",ccg)
        self.assertIn("!std::isfinite(mask)",read("intern/multires_reshape_ccg.cc"))
        undo=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        worker=undo.split("static void compress_fn(",1)[1].split("struct SculptUndoStep",1)[0]
        self.assertNotIn("NoInitialization()",worker)
        self.assertIn("compressed_indices[i] = local_data.compressed.as_span()",worker)

    def test_audit16_refiner_buffer_and_undo_error_guards(self):
        backend=Path("intern/opensubdiv/internal/evaluator/eval_output.h").read_text()
        self.assertIn("std::numeric_limits<int>::max() / 3",backend)
        self.assertIn("std::numeric_limits<int>::max() / 2",backend)
        self.assertIn("std::numeric_limits<int>::max() / settings->num_vertex_data",backend)
        subdiv=read("intern/subdiv.cc")
        self.assertIn("std::unique_ptr<opensubdiv::TopologyRefinerImpl>",subdiv)
        self.assertIn("subdiv->topology_refiner = osd_topology_refiner.release()",subdiv)
        source=read("intern/multires_reshape.cc")
        detached=source.split("static bool multires_reshape_ccg_detached(",1)[1].split(
            "bool multiresModifier_reshapeFromCCG(",1)[0]
        self.assertIn("count > uint64_t(std::numeric_limits<int>::max())",detached)
        self.assertIn("grid.hidden && (grid.level != top",detached)
        self.assertIn("MEM_allocN_len(dest_masks)",detached)
        undo=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        compress=undo.split("void filter_compress(",1)[1].split("void filter_decompress(",1)[0]
        error_guard=compress.split("if (ZSTD_isError(dst_size))",1)[1].split("}",1)[0]
        self.assertIn("store_raw_undo(src, compress_buffer)",error_guard)
        self.assertIn("return;",error_guard)
        empty_guard=compress.split("if (src.is_empty()",1)[1].split("}",1)[0]
        self.assertIn("store_raw_undo(src, compress_buffer)",empty_guard)
        self.assertIn("return;",empty_guard)
        self.assertLess(compress.index("if (src.is_empty()"),compress.index("filter_transpose_delta("))
        size_guard=compress.split("if (dst_size >= sizeof(raw_undo_magic) &&",1)[1].split("}",1)[0]
        self.assertIn("dst_size - sizeof(raw_undo_magic) >= size_t(src.size_in_bytes())",size_guard)
        self.assertIn("store_raw_undo(src, compress_buffer)",size_guard)
        self.assertIn("return;",size_guard)
        self.assertIn("BLENDER_SCULPT_UNDO_FORCE_RAW_V01",compress)
        self.assertIn("result != dst_size_in_bytes",undo)
        self.assertIn("std::memcmp(src.data(), raw_undo_magic",undo)

    def test_detached_ccg_commit_and_partition_generation(self):
        src=read("intern/multires_reshape.cc")
        stage=src.split("static bool multires_reshape_ccg_detached(",1)[1].split(
            "bool multiresModifier_reshapeFromCCG(",1)[0]
        self.assertIn("BLI_system_memory_commit_available_bytes",stage)
        self.assertIn("ccg.dirty.masks && old_masks",stage)
        self.assertLess(stage.index("BLENDER_SCULPT_COMMIT_REJECT_STAGED"),stage.index("std::swap(dest[g].disps"))
        self.assertIn("catch (const MultiresReshapeEvaluatorFailure &)",stage)
        self.assertNotIn("std::swap(dest[g].hidden",stage)
        public=src.split("bool multiresModifier_reshapeFromCCG(",1)[1]
        self.assertIn("return multires_reshape_ccg_detached",public)
        self.assertLess(public.index("multires_reshape_ccg_input_valid"),public.index("return multires_reshape_ccg_detached"))
        pbvh=read("BKE_paint_bvh.hh")
        self.assertIn("uint64_t partition_generation_",pbvh)
        self.assertIn("partition_generation_ = multires_journal::allocate_lifetime_generation",
                      read("intern/pbvh.cc"))
        draw=Path("source/blender/editors/sculpt_paint/mesh/sculpt_draw_transport_v01.hh").read_text()
        self.assertIn("partition_generation() != state.source_partition_generation",draw)

    def test_undo_compression_has_bounded_scratch_lanes(self):
        src=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        body=src.split("struct PositionUndoStorage : NonMovable",1)[1].split("struct SculptUndoStep",1)[0]
        self.assertIn("scratch_budget / scratch",body)
        self.assertIn("reservation = undo_memory_add(reservation, scratch)",body)
        self.assertIn("IndexRange(data->compression_lanes)",body)
        self.assertIn("i += data->compression_lanes",body)
        self.assertNotIn("EnumerableThreadSpecific<CompressLocalData>",body)

    def test_undo_position_decode_uses_independent_extents(self):
        src=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        exact=src.split("static bool filter_decompress_exact(",1)[1].split("template void filter_compress",1)[0]
        self.assertIn("size_t(src.size()) - prefix != expected_bytes",exact)
        self.assertIn("expected_count == 0 || src.is_empty()",exact)
        self.assertLess(exact.index("ZSTD_getFrameContentSize"),exact.index("filter_decompress<T>("))
        self.assertIn("return dst.size() == expected_count",exact)
        storage=src.split("struct PositionUndoStorage : NonMovable",1)[1].split("struct SculptUndoStep",1)[0]
        self.assertIn("node_extents[i] = {",storage)
        self.assertLess(storage.index("node_extents[i] = {"),storage.index("nodes_to_compress = std::move"))
        self.assertIn("node_extents.as_span().size_in_bytes()",storage)
        self.assertEqual(storage.count("count > live_limit"),2)
        self.assertEqual(storage.count("values.size() != count"),2)
        self.assertEqual(src.count("if (!undo_data.read_indices("),3)
        self.assertEqual(src.count("if (!undo_data.read_positions("),2)

    def test_mesh_undo_preserves_shared_tail_and_stages_only_raw_prefix(self):
        src=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        body=src.split("static bool restore_position_mesh(",1)[1].split("struct GridPositionExchange",1)[0]
        self.assertIn("staged[i].captured_count = indices.size()",body)
        self.assertIn("values.size() != stage.captured_count",body)
        self.assertIn("stage.raw_redo.reinitialize(count)",body)
        self.assertIn("values.drop_front(count)",body)
        self.assertIn("tail.size_in_bytes()",body)
        self.assertIn("stage.raw_redo.size() == stage.verts.size()",body)
        self.assertNotIn("stage.raw_redo = outgoing.as_span()",body)
        self.assertLess(body.index("BLENDER_SCULPT_UNDO_REJECT_POSITION_STAGE"),
                        body.index("std::memcpy(target.data(), stage.raw_redo.data()"))

    def test_multires_procedural_bake_and_projection_admission(self):
        src=read("intern/multires_sculpt_layers.cc")
        bind=read("intern/multires.cc").split("MultiresTextureEvaluation multires_texture_evaluation(",1)[1]
        self.assertIn("uv_names.index_of_try(uv_name)",bind.split("float multires_texture_displacement_sample(",1)[0])
        bake=src.split("bool bake_texture_displacement_to_active(",1)[1].split("/* V4.5a",1)[0]
        self.assertEqual(bake.count("multires_texture_evaluation("),1)
        self.assertLess(bake.index("if (!texture.active)"),bake.index("staged_z(layer->grids_num)"))
        self.assertLess(bake.index("!std::isfinite(candidate)"),bake.index("grid.disps[i][2] = staged_z[g][i]"))
        self.assertLess(bake.index("MEM_allocN_len(layer->disps)"),bake.index("const MDisps &grid"))
        self.assertIn("staged_pages[g] = nullptr",bake)
        normals=src.split("static Array<float3> shrinkwrap_grid_mesh_normals(",1)[1].split("bool shrinkwrap_ccg(",1)[0]
        self.assertNotIn("ccg.normals[i] =",normals)
        ccg=src.split("bool shrinkwrap_ccg(",1)[1].split("void polypaint_clear(",1)[0]
        self.assertLess(ccg.index("INT_MAX / 4"),ccg.index("shrinkwrap_grid_weights("))
        self.assertIn("projection_normals",ccg)

    def test_multires_shrinkwrap_bake_stages_sparse_pages(self):
        src=read("intern/multires_sculpt_layers.cc")
        bake=src.split("bool bake_shrinkwrap_to_active(",1)[1].split("bool bake_texture_displacement_to_active(",1)[0]
        self.assertIn("correction_stage_present(*mmd)",bake)
        self.assertNotIn("grid_ensure(*layer",bake)
        self.assertIn("MEM_allocN_len(layer->disps)",bake)
        self.assertIn("base_deltas_record(staged",bake)
        self.assertLess(bake.index("!std::isfinite(deltas[i][axis])"),bake.index("staged_pages(layer->grids_num"))
        self.assertLess(bake.index("staged_pages[g] = MEM_new_array_uninitialized"),bake.index("grid.disps = staged_pages[g]"))
        self.assertIn("staged_pages[g] = nullptr",bake)
        self.assertIn("subdiv = nullptr",bake)
        self.assertIn("multires_reshape_context_free(&context)",bake)

    def test_texture_mask_commit_r12_uses_native_binding(self):
        src=read("intern/subdiv_displacement_multires.cc")
        helper=src.split("static bool texture_mask_influence_r12(",1)[1].split("static void eval_displacement(",1)[0]
        self.assertIn("MEM_allocN_len(data.masks)",helper)
        self.assertLess(helper.index("mask_grid.level < 1"),helper.index("grid_size_from_level(mask_grid.level)"))
        self.assertLess(helper.index("MEM_allocN_len(mask_grid.data)"),helper.index("mask_grid.data[my"))
        self.assertIn("1.0f - std::clamp(value, 0.0f, 1.0f)",helper)
        probe=src.split("bool displacement_multires_texture_sample_masked_r12(",1)[1].split("const float4x4 *displacement_multires_texture_matrix(",1)[0]
        self.assertIn("data.masks != CustomData_get_layer",probe)
        self.assertIn("displacement_get_grid_and_coord",probe)
        self.assertIn("data.texture, subdiv, ptex_face_index",probe)
        self.assertIn("raw * influence",probe)
        native=read("intern/multires.cc")
        self.assertEqual(native.count("BLENDER_MULTIRES_TEXTURE_MASK_COMMIT_R12"),2)
        self.assertEqual(native.count("displacement_multires_texture_sample_masked_r12("),2)
        self.assertIn("texture_mask_trial && (lower_level_commit || ccg.dirty.masks",native)
        self.assertIn("texture_mask_trial && (ccg->level != mmd->totlvl || ccg->dirty.masks",native)

    def test_layer_visibility_animation_scalar_admission(self):
        src=Path("source/blender/makesrna/intern/rna_modifier.cc").read_text()
        setter=src.split("static void rna_MultiresSculptLayer_visible_set(",1)[1].split("/* LAYER_SELECT_METADATA",1)[0]
        self.assertLess(setter.index("BKE_animsys_is_copying_to_original()"),
                        setter.index("bke::multires_layers::commit(*ob)"))
        self.assertIn("ID_RECALC_GEOMETRY | ID_RECALC_SYNC_TO_EVAL | ID_RECALC_PARAMETERS",setter)
        definition=src.split("static void rna_def_modifier_multires_sculpt_layer(",1)[1].split('RNA_def_property(srna, "visible", PROP_BOOLEAN, PROP_NONE);',1)[1]
        definition=definition.split('RNA_def_property(srna, "group_id"',1)[0]
        self.assertIn("PROP_ANIMATABLE | PROP_FORCE_GEOMETRY_EVAL | PROP_NO_DEG_UPDATE",definition)

    def test_open_undo_node_binding_is_not_persistent_identity(self):
        src=Path("source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        reader=src.split("static const Node *get_node(",1)[1].split(
            "static void store_vert_visibility_grids(",1)[0]
        lookup=reader.index("undo_nodes_by_pbvh_node.lookup_ptr(node)")
        for guard in ("live_node_owner != &object",
                      "live_node_owner_uid != object.id.session_uid",
                      "live_node_data != object.data",
                      "live_node_data_uid != object.data->session_uid",
                      "live_node_session != object.runtime->sculpt_session",
                      "tree != step_data->live_node_tree",
                      "tree->partition_generation() != step_data->live_node_partition"):
            self.assertLess(reader.index(guard), lookup)
        begin=src.split("void push_begin_ex(",1)[1].split("void push_pivot_begin(",1)[0]
        self.assertIn("live_node_partition = pbvh.partition_generation()",begin)
        end=src.split("void push_end_ex(",1)[1].split("void push_end(",1)[0]
        self.assertLess(end.index("undo_nodes_by_pbvh_node.clear()"),
                        end.index("live_node_tree = nullptr"))
        self.assertLess(end.index("live_node_partition = 0"),
                        end.index("std::make_unique<PositionUndoStorage>"))
        getters=src.split("std::optional<OrigPositionData> orig_position_data_lookup_mesh_all_verts(",1)[1]
        self.assertNotIn("undo::get_node(&node,",getters)
        self.assertEqual(getters.count("undo::get_node(object, &node,"),8)
        self.assertIn("unode->position.size() != node.all_verts().size()",getters)
        self.assertIn("unode->normal.size() != count",getters)
        self.assertIn("unode->grid_color_present.size() != unode->grids.size()",getters)

    def test_draw_transport_modal_owner_and_ablation(self):
        root=Path("source/blender/editors/sculpt_paint/mesh")
        dt=(root/"sculpt_draw_transport_v01.hh").read_text()
        src=(root/"sculpt.cc").read_text()
        self.assertIn("const bool reused_region=state.region_reuse &&",dt)
        self.assertIn("inline bool binding_valid(State &state",dt)
        cancel=src.split("static void sculpt_brush_stroke_cancel(bContext *C, wmOperator *op)\n{",1)[1].split("static wmOperatorStatus brush_stroke_modal",1)[0]
        self.assertIn("Object &ob = *stroke->object",cancel)
        self.assertNotIn("CTX_data_active_object",cancel)
        modal=src.split("static wmOperatorStatus brush_stroke_modal(bContext *C, wmOperator *op, const wmEvent *event)\n{",1)[1]
        self.assertLess(modal.index("draw_transport_v01::binding_valid"),modal.index("stroke->finish(C)"))

    def test_draw_transport_source_admission(self):
        root=Path("source/blender/editors/sculpt_paint/mesh")
        src=(root/"sculpt_draw_transport_v01.hh").read_text()
        mesh=(root/"sculpt_draw_transport_mesh_v01.hh").read_text()
        self.assertIn("Draw Transport requires an active mesh Sculpt session",src)
        self.assertIn("Non-finite source grid sample",src)
        self.assertIn("Duplicate source sample ownership",src)
        self.assertLess(mesh.index("originals.contains(index)"),mesh.index("positions[index]-sample.position"))
        self.assertLess(mesh.index("state.triangles.size() >= size_t(INT_MAX)"),mesh.index("mesh_source_triangle(state,tri);"))

    def test_draw_transport_binding_and_destination_guards(self):
        root=Path("source/blender/editors/sculpt_paint/mesh")
        src=(root/"sculpt_draw_transport_v01.hh").read_text()
        mesh=(root/"sculpt_draw_transport_mesh_v01.hh").read_text()
        binding=src.split("inline bool binding_valid(State &state",1)[1].split("inline bool move(State &state",1)[0]
        self.assertIn("bke::object::pbvh_get(*ob) != state.source_pbvh",binding)
        self.assertIn("!grid_binding_valid(*ccg)",binding)
        self.assertIn("state.source_pbvh->partition_generation() != state.source_partition_generation",binding)
        move=src.split("inline bool move(State &state",1)[1]
        self.assertLess(move.index("!binding_valid(state, CTX_data_active_object(C))"),
                        move.index("move_mesh(state"))
        self.assertLess(src.index("!valid_region.load"),src.index("BLI_bvhtree_new(int(triangle_count)"))
        self.assertIn("!finite(sample.position + delta)",mesh)
        self.assertIn("state.mesh_surface.size() >= size_t(std::numeric_limits<int>::max())",mesh)
        self.assertIn("!finite(triangle[0])",mesh)

    def test_subdivision_stage_ownership_and_backend_construction(self):
        src=read("intern/multires_reshape.cc")
        compact=src.split("static bool multires_subdivide_compact_layers(",1)[1].split(
            "/* Validate actual allocated extents",1)[0]
        self.assertLess(compact.index("if (!grids ||"),compact.index("if (!regional_grids.is_empty()"))
        self.assertIn("MEM_allocN_len(base_grids[g].disps)",compact)
        self.assertIn("if (surface) { BKE_id_free(nullptr, surface); }",compact)
        legacy=src.split("void multiresModifier_subdivide_to_level(",1)[1]
        self.assertLess(legacy.index("surfaces.reserve"),legacy.index("Mesh *base = multires_subdivide_layer_surface"))
        self.assertIn("if (entry.second) { BKE_id_free(nullptr, entry.second); }",legacy)
        backend=Path("intern/opensubdiv/internal/evaluator/eval_output.h").read_text()
        self.assertIn("std::vector<std::unique_ptr<FaceVaryingEval>> channels",backend)
        self.assertIn("throw std::length_error",backend)
        self.assertIn("src_vertex_data_ = replacement.release()",backend)

    def test_draw_transport_rejects_nonfinite_before_grid_writes(self):
        src=Path("source/blender/editors/sculpt_paint/mesh/sculpt_draw_transport_v01.hh").read_text()
        reference=src.split("inline bool move_reference(",1)[1].split("inline ",1)[0]
        self.assertIn("!finite(moved) || !finite(p + moved)",reference)
        self.assertLess(reference.index("if (invalid_delta) { return fail"),reference.index("apply_translations("))
        optimized=src.split("inline bool move_optimized(",1)[1].split("inline bool move(",1)[0]
        self.assertLess(optimized.index("!finite(state.mapped_deltas[i])"),optimized.index("if (!effective_delta(delta))"))
        self.assertLess(optimized.index("!finite(sample.position + delta)"),optimized.index("apply_translations("))

    def test_subdivision_compact_quad_mapping_and_snapshot_ownership(self):
        smooth=read("intern/multires_reshape_smooth.cc")
        self.assertIn("Array<int> face_grid_indices",smooth)
        self.assertIn("face_grid_indices[face.start() / 4]",smooth)
        self.assertIn("if (subdiv_loop_index % 4 == 0)",smooth)
        self.assertIn("if (!loose_edges.is_empty())",smooth)
        self.assertNotIn("Array<Corner> corners",smooth)
        util=read("intern/multires_reshape_util.cc")
        snapshot=util.split("void multires_reshape_store_original_grids(",1)[1].split(
            "using ForeachGridCoordinateCallback",1)[0]
        self.assertIn("MEM_new_array_zeroed<MDisps>",snapshot)
        self.assertLess(snapshot.index("orig.disps = nullptr"),snapshot.index("orig.disps = MEM_dupalloc"))
        self.assertIn("multires_reshape_free_original_grids(reshape_context)",snapshot)
        mask=util.split("static void ensure_mask_grids(",1)[1].split("void multires_reshape_ensure_grids(",1)[0]
        self.assertLess(mask.index("float *new_data ="),mask.index("MEM_delete(grid_paint_mask->data)"))
        osd=Path("intern/opensubdiv/internal/evaluator/evaluator_impl.cc").read_text()
        self.assertLess(osd.index("[OPENSUBDIV_PATCH_INPUT]"),osd.index("patch_owner(PatchTableFactory::Create"))
        self.assertIn("[OPENSUBDIV_PATCH_OUTPUT]",osd)

    def test_layer_brush_grid_storage_extent_and_anchor_failure(self):
        root=Path("source/blender/editors/sculpt_paint/mesh")
        smooth=(root/"sculpt_layer_delta_smooth_v01.hh").read_text()
        detail=(root/"sculpt_layer_detail_v01.hh").read_text()
        self.assertIn("MEM_allocN_len(layer.disps)",smooth)
        self.assertIn("MEM_allocN_len(grid.disps)",smooth)
        raw=smooth.split("inline bool raw_offset(State &s",1)[1]
        self.assertLess(raw.index("validate_grid(s, coord.grid_index)"),raw.index("grid.disps[stored_y"))
        self.assertIn("lookup_or_promote(index)",raw)
        capture=detail.split("inline bool capture(",1)[1].split("inline bool prepare(",1)[0]
        self.assertLess(capture.index("validate_grid(other, alias_grid)"),capture.index("other.layer->disps[alias_grid]"))
        self.assertIn("bind_grid_directory(other, layer, *s.ccg)",detail)
        self.assertIn("ok = false; return;",detail.split("if (!capture(triangle.x)",1)[1].split("const auto offset",1)[0])

    def test_subdivision_cumulative_recovery_and_scratch(self):
        src=read("intern/multires_reshape.cc")
        helper=src.split("static const char *multires_subdivide_admission_v01(",1)[1].split(
            "void multiresModifier_subdivide_to_level(",1)[0]
        self.assertIn("reshape_vertices > int_limit || reshape_edges > int_limit",helper)
        self.assertIn("minimum_bytes += base_output_bytes",helper)
        self.assertIn("minimum_bytes += samples * sizeof(float)",helper)
        self.assertIn("bool(masks) == expected_mask",src)
        self.assertIn("bool(masks) != bool(old_masks)",src)
        smooth=read("intern/multires_reshape_smooth.cc")
        self.assertEqual(smooth.count("shared.completed = true;"),3)
        self.assertIn("cache->saved.reset()",smooth)
        for marker in ("static void evaluate_linear_delta_grids(", "static void propagate_linear_data_delta("):
            body=smooth.split(marker,1)[1]
            self.assertIn("preserve_paint_mask || !reshape_context->grid_paint_masks",body)
        self.assertIn("if (!bke::subdiv::foreach_subdiv_geometry(",smooth)
        self.assertIn("[SUBDIVIDE_RESHAPE_TOPOLOGY]",smooth)

    def test_subdivision_memory_admission_precedes_flush_and_publication(self):
        src=read("intern/multires_reshape.cc")
        helper=src.split("static const char *multires_subdivide_admission_v01(",1)[1].split(
            "void multiresModifier_subdivide_to_level(",1)[0]
        for marker in ("uint64_t samples = corners * side * side",
                       "samples > int_limit", "reshape_loops > int_limit",
                       "BLI_system_memory_commit_available_bytes",
                       "minimum_bytes > available_commit",
                       "BLENDER_SCULPT_SUBDIVIDE_MEMORY_BUDGET_MB"):
            self.assertIn(marker,helper)
        body=src.split("void multiresModifier_subdivide_to_level(",1)[1]
        self.assertLess(body.index("multires_subdivide_admission_v01("),
                        body.index("multires_flush_sculpt_updates("))
        system=Path("source/blender/blenlib/intern/system.cc").read_text()
        commit=system.split("bool BLI_system_memory_commit_available_bytes(",1)[1].split(
            "void BLI_system_max_open_files_ensure(",1)[0]
        self.assertIn("status.ullAvailPageFile",commit)
        self.assertNotIn("status.ullAvailPhys",commit)
        editor=Path("source/blender/editors/object/object_multires_modifier.cc").read_text()
        self.assertIn("mmd->modifier.error ? mmd->modifier.error",editor)

    def test_detached_subdivision_evaluator_failure_unwinds_before_publication(self):
        src=read("intern/multires_reshape.cc")
        body=src.split("static Mesh *multires_subdivide_layer_surface(",1)[1]
        failed=body.split("if (smooth_failure)",1)[1].split('timer("tangent_conversion"',1)[0]
        self.assertIn("catch (const std::bad_alloc &)",body)
        self.assertIn("catch (const std::length_error &)",body)
        self.assertIn("catch (const MultiresReshapeEvaluatorFailure &)",body)
        self.assertIn("if (context_live) { multires_reshape_context_free(&context); }",body)
        self.assertIn("if (!keep_work) { BKE_id_free(nullptr, work); }",body)
        self.assertIn("return nullptr",failed)
        smooth=read("intern/multires_reshape_smooth.cc").split("static void reshape_subdiv_create(",1)[1].split("/* Callback",1)[0]
        self.assertIn("std::unique_ptr<bke::subdiv::Subdiv",smooth)
        self.assertIn("!bke::subdiv::eval_begin",smooth)
        self.assertLess(smooth.index("!bke::subdiv::eval_begin"),smooth.index("reshape_subdiv.release()"))
        self.assertIn("BLENDER_SCULPT_SUBDIVIDE_FAIL_EVALUATOR_ALLOC",smooth)
        osd=Path("intern/opensubdiv/internal/evaluator/evaluator_impl.cc").read_text()
        self.assertIn("StencilOwner vertex_owner",osd)
        self.assertIn("std::vector<StencilOwner> face_varying_owners",osd)
        self.assertIn("std::unique_ptr<const PatchTable> patch_owner",osd)
        self.assertLess(osd.index("evaluator->eval_output = new blender::opensubdiv::EvalOutputAPI"),
                        osd.index("eval_output.release()"))

    def test_subdivision_parallel_finite_output_precedes_publication(self):
        src=read("intern/multires_reshape.cc")
        helper=src.split("static bool multires_subdivide_finite_base_output(",1)[1].split(
            "/* Existing positive-level",1)[0]
        self.assertIn("multires_subdivide_grids_v01(corners, side * side",helper)
        self.assertIn("std::atomic<bool> valid",helper)
        self.assertIn("std::isfinite(grid.disps[i][axis])",helper)
        for marker in ("/* Existing positive-level base-only subdivision","/* A fresh Multires owns no displacement yet."):
            body=src.split(marker,1)[1]
            self.assertLess(body.index("multires_subdivide_source_storage_valid(staged_mmd, *work)"),
                            body.index("multires_subdivide_finite_base_output(result,"))
            self.assertLess(body.index("multires_subdivide_finite_base_output(result,"),
                            body.index("before_layout_change()"))
        timer=src.split("struct MultiresSubdivisionPhaseTimer",1)[1].split("/* SUBDIVIDE_WORK_V01",1)[0]
        self.assertIn("std::string path",timer)
        self.assertIn("std::fopen(path.c_str()",timer)

    def test_base_mask_fill_validates_existing_storage_before_write(self):
        src=read("intern/multires.cc")
        body=src.split("bool multires_mask_fill_base(",1)[1].split(
            "bool multires_mask_sync_to_base(",1)[0]
        self.assertLess(body.index("if (!existing)"),body.index("before_grid_mask_write()"))
        self.assertLess(body.index("MEM_allocN_len(existing)"),
                        body.index("existing[corner]"))
        self.assertLess(body.index("MEM_allocN_len(grid.data)"),
                        body.index("before_grid_mask_write()"))
        self.assertLess(body.index("MEM_allocN_len(grid.data)"),
                        body.index("CustomData_get_layer_for_write"))
        self.assertIn("if (!grids) { return false; }",body)

    def test_subdivision_mask_preflight_and_undo_status(self):
        src=read("intern/multires.cc")
        body=src.split("bool multires_mask_sync_from_base(",1)[1].split(
            "bool multires_mask_fill_base(",1)[0]
        self.assertLess(body.index("multires_mask_sync_from_base_preflight(mesh, level)"),
                        body.index("CustomData_get_layer_for_write"))
        self.assertIn("const bool preserve = grid.data != nullptr",body)
        self.assertIn("std::max(int(grid.level), level)",body)
        self.assertLess(body.index("if (!changed) { return true; }"),
                        body.index("for (const float sample : Span<float>"))
        self.assertLess(body.index("for (const float sample : Span<float>"),
                        body.index("CustomData_get_layer_for_write"))
        self.assertLess(body.index("refine_mask_from_own_lattice("),
                        body.index("MEM_SAFE_DELETE(grid.data)"))
        self.assertIn("else if (change != 0.0f)",body)
        reverse=src.split("bool multires_mask_sync_to_base(",1)[1].split("\n}\n",1)[0]
        self.assertLess(reverse.index("multires_mask_sync_from_base_preflight(mesh, 1)"),
                        reverse.index("grid.data[side * side - 1]"))
        editor=Path("source/blender/editors/object/object_multires_modifier.cc").read_text()
        op=editor.split("static wmOperatorStatus multires_subdivide_exec(",1)[1].split(
            "static wmOperatorStatus multires_subdivide_invoke(",1)[0]
        self.assertLess(op.index("multires_mask_sync_from_base_preflight"),
                        op.index("multiresModifier_subdivide(object"))
        post=op.split("if (mask_from_base) {",1)[1]
        self.assertNotIn("return OPERATOR_CANCELLED",post)
        self.assertIn("RPT_WARNING",post)
        self.assertIn("iter_other(",post)
        self.assertIn("return OPERATOR_FINISHED",post)
    def test_reshape_independent_mask_lattice(self):
        src=read("intern/multires_reshape_util.cc")
        body=src.split("ReshapeGridElement multires_reshape_grid_element_for_grid_coord(",1)[1].split(
            "ReshapeGridElement multires_reshape_grid_element_for_ptex_coord(",1)[0]
        self.assertIn("!reshape_context->preserve_paint_mask",body)
        self.assertIn("grid_paint_mask->data && grid_paint_mask->level == reshape_context->top.level",body)
        self.assertIn("mask_sample_index(",body)
        self.assertNotIn("grid_paint_mask->data[grid_element_index]",body)
        ensure=src.split("void multires_reshape_ensure_grids(",1)[1].split("\n}\n",1)[0]
        self.assertIn("if (!preserve_mask)",ensure)
        ccg=read("intern/multires_reshape_ccg.cc")
        self.assertIn("!reshape_context->preserve_paint_mask && !masks.is_empty()",ccg)
    def test_fine_mask_independent_publication(self):
        src=read("intern/multires_reshape.cc")
        stage=src.split("struct MultiresFineMaskUpdate {",1)[1].split(
            "static bool multires_reshape_from_ccg_impl(",1)[0]
        self.assertIn("!has_finer || !ccg.dirty.masks",stage)
        self.assertIn("MEM_allocN_len(mask.data)",stage)
        self.assertIn("source.reinitialize(side*side)",stage)
        self.assertIn("delta.reinitialize(side*side)",stage)
        self.assertIn("apply_fine_mask_delta(",stage)
        body=src.split("static bool multires_reshape_from_ccg_impl(",1)[1].split(
            "void multiresModifier_subdivide(",1)[0]
        self.assertLess(body.index("fine_masks.prepare("),body.index("multires_reshape_ensure_grids("))
        self.assertLess(body.index("multires_reshape_object_grids_to_tangent_displacement"),
                        body.index("fine_masks.publish("))
        self.assertIn("before_grid_mask_write()",body)
    def test_mask_only_retains_independent_finer_master(self):
        src=read("intern/multires.cc")
        body=src.split("static bool multires_flush_mask_updates_impl(",1)[1].split(
            "bool multires_flush_mask_updates(",1)[0]
        self.assertIn("MEM_allocN_len(mask.data)",body)
        self.assertLess(body.index("MEM_allocN_len(mask.data)"),
                        body.index("CustomData_get_layer_for_write"))
        self.assertLess(body.index("delta.reinitialize(ccg.grid_area)"),
                        body.index("CustomData_get_layer_for_write"))
        self.assertIn("preserve_detail && mask.data && ccg.level < level && mask.level < level",body)
        self.assertIn("mask.level >= level && mask.level > ccg.level",body)
        self.assertLess(body.index("apply_fine_mask_delta("),
                        body.index("if (!mask.data || mask.level != level)"))
        self.assertNotIn("const bool apply_delta",body)
        self.assertLess(body.index("staged multires mask replacement"),
                        body.index("CustomData_get_layer_for_write"))
        publication=body.split("Replacement allocations are complete",1)[1]
        self.assertNotIn("MEM_new_array",publication)
        self.assertEqual(publication.count("std::swap(mask.data, replacements[grid])"),2)
        self.assertIn("BLI_SCOPED_DEFER(free_replacements)",body)
        self.assertIn("needs_replacements |= mask.level < level;",body)
        self.assertIn("needs_replacements && grid < ccg.grids_num",body)
    def test_clean_mask_no_reshape_cow_or_promotion(self):
        util=read("intern/multires_reshape_util.cc")
        ccg=util.split("bool multires_reshape_context_create_from_ccg(",1)[1].split(
            "bool multires_reshape_context_create_from_ccg_evaluation(",1)[0]
        self.assertLess(ccg.index("preserve_paint_mask = !subdiv_ccg->dirty.masks"),
                        ccg.index("context_init_common("))
        pointers=util.split("static void context_init_grid_pointers(",1)[1].split(
            "static void context_init_common(",1)[0]
        self.assertLess(pointers.index("if (!reshape_context->preserve_paint_mask)"),
                        pointers.index("CD_GRID_PAINT_MASK"))
        reshape=read("intern/multires_reshape.cc").split(
            "static bool multires_reshape_from_ccg_impl(",1)[1].split(
            "void multiresModifier_subdivide(",1)[0]
        self.assertNotIn("preserve_paint_mask = false",reshape)
        self.assertNotIn("preserve_paint_mask =",reshape)
        self.assertIn("reshape_context.top.level, reshape_context.preserve_paint_mask",reshape)
    def test_existing_base_subdivision_uses_detached_stage(self):
        src=read("intern/multires_reshape.cc")
        base=src.split("static void multiresModifier_subdivide_to_level_base(",1)[1].split(
            "/* Apply the same object-space subdivision",1)[0]
        self.assertIn("multires_subdivide_base_staged(object, mmd, top_level, mode)",base)
        self.assertNotIn("multires_reshape_assign_final_elements_from_orig_mdisps",base)
        stage=src.split("/* Existing positive-level base-only subdivision",1)[1].split(
            "/* Stage every changed Face Set descriptor",1)[0]
        self.assertLess(stage.index("multires_force_sculpt_rebuild"),
                        stage.index("multires_subdivide_layer_surface("))
        self.assertLess(stage.index("multires_subdivide_mask_storage_valid(mesh)"),
                        stage.index("multires_subdivide_layer_surface("))
        self.assertLess(stage.index("multires_subdivide_source_storage_valid(staged_mmd, *work)"),
                        stage.index("before_layout_change()"))
        self.assertLess(stage.index("BLENDER_SCULPT_SUBDIVIDE_BASE_REJECT_STAGED"),
                        stage.index("CustomData_get_layer_for_write"))
        self.assertLess(stage.index("std::swap(destination[corner], new_base[corner])"),
                        stage.index("multires_set_tot_level"))
        self.assertIn("result_masks[corner].level < old_masks[corner].level",stage)
    def test_initial_subdivision_stages_explicit_target(self):
        src=read("intern/multires_reshape.cc")
        base=src.split("static void multiresModifier_subdivide_to_level_base(",1)[1].split(
            "/* Apply the same object-space subdivision",1)[0]
        self.assertIn("multires_subdivide_initial_staged(object, mmd, top_level, mode, staged_binding)",base)
        self.assertNotIn("CustomData_add_layer",base)
        self.assertNotIn("multires_flush_sculpt_updates",base)
        stage=src.split("/* A fresh Multires owns no displacement yet.",1)[1].split(
            "/* Stage every changed Face Set descriptor",1)[0]
        self.assertIn("old[corner].disps || old[corner].hidden",stage)
        self.assertIn("CustomData_free_layers(&work->corner_data, CD_GRID_PAINT_MASK)",stage)
        self.assertIn("multires_subdivide_initialize_linear_scratch(&work_object, &staged_mmd)",stage)
        self.assertIn("&work_object, staged_mmd, nullptr, top_level, mode",stage)
        self.assertLess(stage.index("multires_subdivide_source_storage_valid(staged_mmd, *work)"),
                        stage.index("before_layout_change()"))
        self.assertLess(stage.index("BLENDER_SCULPT_SUBDIVIDE_BASE_REJECT_STAGED"),
                        stage.index("prepare_l0_subdivision_corner_binding("))
        self.assertLess(stage.index("auto *destination ="),
                        stage.index("prepare_l0_subdivision_corner_binding("))
        self.assertLess(stage.index("prepare_l0_subdivision_corner_binding("),
                        stage.index("std::swap(destination[corner], new_base[corner])"))
        self.assertLess(stage.index("std::swap(destination[corner], new_base[corner])"),
                        stage.index("multires_set_tot_level"))
        self.assertIn("if (created_directory && !committed)",stage)
        self.assertIn("CustomData_free_layers(&mesh.corner_data, CD_MDISPS)",stage)
        linear=read("intern/multires_reshape_subdivide.cc").split(
            "bool multires_subdivide_initialize_linear_scratch(",1)[1].split(
            "void multires_subdivide_create_tangent_displacement_linear_grids(",1)[0]
        self.assertIn("multires_reshape_ensure_grids(mesh, 1, true)",linear)
        self.assertNotIn("multires_force_sculpt_rebuild",linear)
        self.assertIn("return false",linear)
    def test_l0_layer_directories_prepared_before_geometry(self):
        src=read("intern/multires_reshape.cc")
        stage=src.split("struct MultiresL0SubdivisionLayers {",1)[1].split(
            "void multiresModifier_subdivide_to_level(",1)[0]
        self.assertIn("MEM_new_array_zeroed<MDisps>",stage)
        self.assertNotIn("MEM_new_array_zeroed<float",stage)
        self.assertNotIn("base_deltas",stage)
        publication=stage.split("void publish()",1)[1]
        self.assertNotIn("MEM_new",publication)
        self.assertIn("std::swap(layer->disps, grids)",publication)
        self.assertIn("MEM_SAFE_DELETE(entry.second)",stage)
        body=src.split("if (mmd->totlvl == 0 && !mmd->sculpt_layers.is_empty())",1)[1].split(
            "if (mmd->sculpt_layers.is_empty())",1)[0]

        self.assertLess(body.index("staged_layers.prepare("),
                        body.index("multiresModifier_subdivide_to_level_base("))
        self.assertIn("staged_layers.publish()",body)
        self.assertNotIn("initialize_layer_grids(",body)
    def test_subdivision_finer_mask_uses_own_lattice(self):
        src=read("intern/multires_reshape.cc")
        body=src.split("static Mesh *multires_subdivide_layer_surface(",1)[1].split(
            "/* Convert the already-subdivided unit-layer surface",1)[0]
        self.assertIn("old_mask.level <= mmd.totlvl || old_mask.level > top_level",body)
        self.assertIn("refine_mask_from_own_lattice(",body)
        self.assertLess(body.index("multires_reshape_context_free(&context)"),
                        body.index("refine_mask_from_own_lattice("))
        self.assertIn("if (!work)",body)
        util=read("intern/multires_reshape_util.cc")
        factory=util.split("bool multires_reshape_context_create_from_modifier(",1)[1].split(
            "bool multires_reshape_context_create_from_subdiv(",1)[0]
        self.assertIn("std::unique_ptr<bke::subdiv::Subdiv",factory)
        self.assertLess(factory.index("subdiv.release()"),
                        factory.index("reshape_context->need_free_subdiv = true"))
    def test_layered_subdivision_acquires_targets_before_publication(self):
        src=read("intern/multires_reshape.cc")
        targets=src.split("struct MultiresSubdivisionWriteTargets {",1)[1].split(
            "static bool multires_subdivide_compact_layers(",1)[0]
        self.assertIn("bool(masks) == bool(new_masks)",targets)
        self.assertIn("before_layout_change()",targets)
        publication=targets.split("void publish(",1)[1]
        self.assertNotIn("CustomData_get_layer_for_write",publication)
        self.assertIn("std::swap(destination[corner], new_base[corner])",publication)
        compact=src.split("static bool multires_subdivide_compact_layers(",1)[1].split(
            "/* Validate actual allocated extents",1)[0]
        legacy=src.split("void multiresModifier_subdivide_to_level(",1)[1].split(
            "/** \\} */",1)[0]
        for body in (compact,legacy):
            commit=body.split("targets.prepare(*mesh, *base);",1)[1]
            self.assertNotIn("CustomData_get_layer_for_write",commit)
            self.assertIn("targets.publish(mesh->corners_num)",commit)
            self.assertLess(body.index("BLENDER_SCULPT_SUBDIVIDE_BASE_REJECT_STAGED"),
                            body.index("targets.prepare(*mesh, *base)"))
            self.assertLess(commit.index("multires_publish_empty_subdivided_layer"),
                            commit.index("targets.publish("))
            self.assertLess(commit.index("targets.publish("),
                            commit.index("multires_set_tot_level("))
        self.assertIn("ready_layers.emplace_back(layer, grids)",legacy)
    def test_compact_default_uses_legacy_numeric_route(self):
        src=read("intern/multires_reshape.cc")
        body=src.split("static bool multires_subdivide_compact_layers(",1)[1].split(
            "/* Validate actual allocated extents",1)[0]
        self.assertIn('multires_subdivide_flag_v01("BLENDER_SCULPT_SUBDIVIDE_COMPACT_EMPTY_EXPERIMENT")',body)
        self.assertIn("mode, &coarse, regional_grids, true",body)
        self.assertIn("staged.layers.emplace_back(&layer, owned)",body)
    def test_l0_remap_deferred_and_reversible(self):
        src=read("intern/multires_reshape.cc")
        body=src.split("if (mmd->totlvl == 0 && !mmd->sculpt_layers.is_empty())",1)[1].split(
            "if (mmd->sculpt_layers.is_empty())",1)[0]
        self.assertNotIn("base_remap_after_topology_edit(",body)
        initial=src.split("/* A fresh Multires owns no displacement yet.",1)[1].split(
            "/* Stage every changed Face Set descriptor",1)[0]
        self.assertLess(initial.index("BLENDER_SCULPT_SUBDIVIDE_BASE_REJECT_STAGED"),
                        initial.index("base_remap_for_l0_subdivision("))
        self.assertLess(initial.index("base_remap_for_l0_subdivision("),
                        initial.index("std::swap(destination[corner], new_base[corner])"))
        layer=read("intern/multires_sculpt_layers.cc")
        plan=layer.split("class BaseDeltaRemapPlan {",1)[1].split(
            "static bool prepare_base_topology_remap",1)[0]
        self.assertIn("std::swap(item.layer->base_deltas, item.deltas)",plan)
        self.assertIn("std::swap(item.layer->base_verts_num, item.count)",plan)
        tx=layer.split("bool base_remap_for_l0_subdivision(",1)[1].split(
            "bool base_deltas_ensure(",1)[0]
        self.assertEqual(tx.count("plan.exchange()"),2)
        self.assertLess(tx.index("if (!prepare_binding())"),tx.index("ids.span[v] = v + 1"))
        self.assertIn("remove(vertex_id_attribute)",tx)
    def test_preserve_other_layers_requires_complete_dense_offsets(self):
        from pathlib import Path
        root=Path("source/blender/editors/sculpt_paint/mesh")
        detail=(root/"sculpt_layer_detail_v01.hh").read_text()
        store=(root/"sculpt_layer_delta_smooth_v01.hh").read_text()
        adjust=detail.split("inline void adjust(",1)[1].split("inline void suspend",1)[0]
        self.assertIn("compact_offsets.complete_grid_data",adjust)
        self.assertIn("compact_offsets.lookup_ptr(index)",adjust)
        self.assertIn("s.offsets.lookup_ptr(index)",adjust)
        self.assertNotIn("compact_offsets.prepared_grid_data",adjust)
        self.assertIn("!bits::any_bit_unset(valid.slice",store)
        self.assertIn("return complete_grid_data(grid);",store)
        capture=detail.split("inline bool capture(",1)[1].split("inline bool prepare(",1)[0]
        self.assertIn("!grid.disps && grid.level == other.layer->level",capture)
        self.assertIn("sum += float3(0.0f);",capture)
        self.assertLess(capture.index("!grid.disps"),capture.index("raw_offset(other"))
        self.assertIn("if (other.layer->disps[grid].disps)",detail)

    def test_detail_serial_capture_promotes_halo_without_recomputing(self):
        from pathlib import Path
        root=Path("source/blender/editors/sculpt_paint/mesh")
        store=(root/"sculpt_layer_delta_smooth_v01.hh").read_text()
        detail=(root/"sculpt_layer_detail_v01.hh").read_text()
        promote=store.split("const float3 *lookup_or_promote(",1)[1].split(
            "/* A prepared directory",1)[0]
        self.assertIn("if (valid_[i])",promote)
        self.assertIn("sparse_.lookup_ptr(index)",promote)
        self.assertLess(promote.index("values_[i] = *value"),promote.index("valid_[i].set()"))
        self.assertLess(promote.index("valid_[i].set()"),promote.index("sparse_.remove_contained(index)"))
        capture=detail.split("inline bool capture(",1)[1].split("inline bool prepare(",1)[0]
        self.assertIn("compact_offsets.lookup_or_promote(index)",capture)
        self.assertLess(capture.index("lookup_or_promote(index)"),capture.index("Vector<int,16> aliases"))
        adjust=detail.split("inline void adjust(",1)[1].split("inline void suspend",1)[0]
        self.assertNotIn("lookup_or_promote",adjust)
        self.assertIn("complete_grid_data",adjust)

    def test_legacy_compaction_validates_allocated_extent(self):
        src=read("intern/multires_sculpt_layers.cc")
        for name,end in (("int64_t compact_legacy_zero_grid(", "int64_t compact_legacy_zero_payloads("),
                         ("int64_t compact_legacy_zero_payloads(", "bool payload_grids(")):
            section=src.split(name,1)[1].split(end,1)[0]
            self.assertIn("MEM_allocN_len(layer.disps)",section)
            self.assertIn("MEM_allocN_len(grid.disps)",section)
            self.assertLess(section.index("MEM_allocN_len(grid.disps)"),section.index("grid.disps[i]"))
    def test_multires_runtime_retired_before_layer_owners_and_compaction_cache(self):
        mod=Path("source/blender/modifiers/intern/MOD_multires.cc").read_text()
        free=mod.split("static void free_data(",1)[1].split("static bool depends_on_time(",1)[0]
        self.assertLess(free.index("mmd->modifier.runtime = nullptr"),free.index("free_runtime_data(runtime)"))
        self.assertLess(free.index("free_runtime_data(runtime)"),free.index("multires_layers::clear(*mmd)"))
        src=read("intern/multires_sculpt_layers.cc")
        compact=src.split("int64_t compact_legacy_zero_payloads(",1)[1].split("bool payload_grids(",1)[0]
        self.assertLess(compact.index("if (compacted_grids == 0)"),compact.index("weight_hot_delta_cache_invalidate()"))
        self.assertLess(compact.index("weight_hot_delta_cache_invalidate()"),compact.index("MEM_SAFE_DELETE(layer.disps[grid_index].disps)"))
        self.assertEqual(compact.count("weight_hot_delta_cache_invalidate()"),1)
    def test_native_bake_preparation_and_edit_transaction_admission(self):
        editor=Path("source/blender/editors/object/object_bake.cc").read_text()
        render=Path("source/blender/render/intern/multires_bake.cc").read_text()
        header=Path("source/blender/render/RE_multires_bake.h").read_text()
        preflight=editor.split("static bool multiresbake_flush_selected(",1)[1].split(
            "static wmOperatorStatus multiresbake_image_exec_locked(",1)[0]
        self.assertLess(preflight.index("ss->cache || ss->filter_cache || ss->expand_cache"),
                        preflight.index("multires_flush_sculpt_updates("))
        self.assertLess(preflight.index("if (busy)"),preflight.index("multires_flush_sculpt_updates("))
        creator=render.split("static subdiv::Subdiv *create_subdiv(",1)[1].split(
            "static std::unique_ptr<SubdivCCG> create_subdiv_ccg(",1)[0]
        self.assertLess(creator.index("if (!subdiv)"),creator.index("displacement_attach_from_multires("))
        bake=render.split("static bool raster_prepared_pass(",1)[1].split("static bool bake_prepared_pass(",1)[0]
        self.assertIn("bool RE_multires_bake_images",header)
        self.assertLess(bake.index("if (!bake_level_mesh || !reference.ready"),bake.index("bake_images(bake,"))
        self.assertLess(bake.index("!bake_level_mesh"),bake.index("initialize_images(bake)"))
        self.assertIn("if (!RE_multires_bake_images(bake))",editor)
        self.assertIn("RE_multires_bake_images(bake);",editor)
        self.assertIn("images may be partially updated",editor)

    def test_bake_reference_refiner_and_invocation_scoped_geometry(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        high=src.split("static Array<GridCoord> get_highres_mesh_loop_grid_coords(",1)[1].split(
            "static void bake_single_image_displacement(",1)[0]
        self.assertIn("base_subdiv, base_mesh, geometry.level",high)
        self.assertIn("&reference_subdiv, &foreach_context, &mesh_settings, &bake_level_mesh",high)
        self.assertNotIn("&base_subdiv, &foreach_context, &mesh_settings, &bake_level_mesh",high)
        self.assertLess(high.index("data.bake_level_corner_grid_coords.size() != bake_level_mesh.corners_num"),
                        high.index("foreach_context.loop"))
        self.assertIn("data.bake_level_corner_grid_coords[corner].grid_index != grid",high)
        self.assertIn("OffsetIndices<int> bake_level_faces",high)
        self.assertIn("data.bake_level_faces.index_range()",high)
        self.assertIn("data.bake_level_faces[face_index]",high)
        self.assertNotIn("MeshArrays(bake_level_mesh)",high)
        entry=src.split("static bool raster_prepared_pass(",1)[1].split("static bool bake_prepared_pass(",1)[0]
        prepare=src.split("static bool prepare_bake_reference(",1)[1].split("static bool raster_prepared_pass(",1)[0]
        self.assertLess(prepare.index("create_highres_mesh("),prepare.index("get_highres_mesh_loop_grid_coords("))
        self.assertLess(prepare.index("get_highres_mesh_loop_grid_coords("),prepare.index("reference_subdiv.reset();",prepare.index("get_highres_mesh_loop_grid_coords(")))
        self.assertIn("coord.grid_index < subdiv_ccg.grids_num",prepare)
        self.assertIn("prepare_bake_reference(",src.split("static bool bake_prepared_pass(",1)[1].split("static bool bake_passes_impl(",1)[0])
        self.assertLess(entry.index("bake_images(bake,"),entry.index("reference.clear_arrays();"))
        self.assertLess(entry.index("reference.clear_arrays();"),entry.index("finish_images(bake,"))
        raster=src.split("static void bake_single_image_displacement(",1)[1].split(
            "static bool bake_uses_highres_reference(",1)[0]
        self.assertNotIn("get_highres_mesh_loop_grid_coords(",raster)
        self.assertEqual(src.count("return std::move(data.corner_grid_coords);"),2)
        self.assertIn("return std::move(tangent_data[0]);",src)

    def test_draw_transport_sparse_preview_preflight(self):
        root=Path("source/blender/editors/sculpt_paint/mesh")
        src=(root/"sculpt_draw_transport_v01.hh").read_text()
        mesh=(root/"sculpt_draw_transport_mesh_v01.hh").read_text()
        binding=src.split("inline bool binding_valid(State &state",1)[1].split("inline bool move(State &state",1)[0]
        for guard in ("ob->id.session_uid != state.source_object_uid",
                      "ob->data->session_uid != state.source_data_uid",
                      "ob->runtime->sculpt_session != state.source_session",
                      "ob->runtime->sculpt_session->cache != state.source_cache"):
            self.assertIn(guard,binding)
        restore=src.split("inline int64_t restore_preview(",1)[1].split("inline void profile_frame(",1)[0]
        write=restore.index("state.ccg->positions[saved.index]=saved.position")
        self.assertLess(restore.index("!preview_node_indices_valid(state,pbvh)"),write)
        self.assertLess(restore.index("!finite(saved.position)"),write)
        self.assertLess(restore.index("const IndexMask nodes = index_mask("),write)
        self.assertIn("if (restored < 0) { return false; }",src)
        mesh_restore=mesh.split("if (!state.preview_before.empty())",1)[1].split("pbvh.update_bounds",1)[0]
        self.assertLess(mesh_restore.index("!preview_node_indices_valid"),mesh_restore.index("data.deform("))
        self.assertLess(mesh_restore.index("const IndexMask nodes"),mesh_restore.index("data.deform("))

    def test_bake_mesh_arrays_lifetime_and_conditional_tangent_caches(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        arrays=src.split("struct MeshArrays {",1)[1].split("static float2 face_center_tex_uv_calc",1)[0]
        self.assertIn("const bool need_tangent_data",arrays)
        for token in ("corner_tris = mesh.corner_tris()", "corner_normals = mesh.corner_normals()",
                      "tri_faces = mesh.corner_tri_faces()"):
            self.assertLess(arrays.index("if (need_tangent_data)"),arrays.index(token))
        entry=src.split("static bool raster_prepared_pass(",1)[1].split("static bool bake_prepared_pass(",1)[0]
        self.assertEqual(src.count("std::make_unique<MeshArrays>"),1)
        self.assertNotIn("MeshArrays mesh_arrays(",src)
        self.assertLess(entry.index("mesh_arrays->uv_map.size() != raster_mesh.corners_num"),
                        entry.index("bake_images(bake,"))
        self.assertLess(entry.index("bake_images(bake,"),entry.index("reference.clear_arrays();"))
        self.assertIn("calc_uv_tangents(*mesh_arrays)",entry)
        self.assertIn("bake, geometry, *bake_level_mesh, *mesh_arrays, samples",entry)

    def test_bake_multipass_mesh_arrays_private_compatible_lifetime(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        cache=src.split("struct BakeReferenceCache {",1)[1].split("}  // namespace",1)[0]
        self.assertIn("std::unique_ptr<MeshArrays> mesh_arrays;",cache)
        self.assertLess(cache.index("mesh_arrays.reset();"),cache.index("corner_grid_coords = {};"))
        self.assertLess(cache.index("clear_arrays();"),cache.index("BKE_id_free("))
        entry=src.split("static bool raster_prepared_pass(",1)[1].split("static bool bake_prepared_pass(",1)[0]
        for token in ("BLENDER_MULTIRES_BAKE_REUSE_MESH_ARRAYS_V01",
                      "geometry.level != 0 || reference.highres_bake_mesh != nullptr",
                      "reference.arrays_mesh == &raster_mesh",
                      "reference.arrays_need_tangents == tangent_data"):
            self.assertLess(entry.index(token),entry.index("mesh_arrays = std::move(reference.mesh_arrays)"))
        self.assertLess(entry.index("reference.mesh_arrays.reset();"),
                        entry.index("std::make_unique<MeshArrays>"))
        self.assertLess(entry.index("bake_images(bake,"),entry.index("reference.mesh_arrays = std::move(mesh_arrays)"))
        self.assertIn("raster_ok && reuse_arrays && keep_reference && !multiresbake_test_break(bake)",entry)
        self.assertLess(entry.index("reference.clear_arrays();"),entry.index("release_samples();"))
        self.assertLess(entry.index("finish_images(bake,"),entry.rindex("reference.clear();"))

    def test_bake_multipass_retires_normals_after_last_consumer(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        batch=src.split("static bool bake_passes_impl(",1)[1].split("bool RE_multires_bake_passes(",1)[0]
        self.assertIn("last_normal_pass = -1",batch)
        self.assertIn("if (passes[i].type == R_BAKE_NORMALS)",batch)
        self.assertLess(batch.index("last_normal_pass = i"),batch.index("if (!bake_prepared_pass("))
        self.assertLess(batch.index("if (!bake_prepared_pass("),batch.index("if (!last_pass && i == last_normal_pass && subdiv_ccg)"))
        self.assertIn('BakeStageTimer timer("ccg_retire_last_normal");',batch)

    def test_bake_multipass_editor_preflight_and_native_panel(self):
        editor=Path("source/blender/editors/object/object_bake.cc").read_text()
        batch=editor.split("static wmOperatorStatus multiresbake_multipass_exec(",1)[1].split("static wmOperatorStatus multiresbake_multipass_invoke(",1)[0]
        for marker in ("selected_count != 1", "object->mode != OB_MODE_OBJECT",
                       "multiresbake_check(C, op, false)", "all_images.contains(image)",
                       "multiresbake_batch_image_valid(*image)", "passes.size() < 2"):
            self.assertLess(batch.index(marker),batch.index("multiresbake_flush_selected(C, op)"))
        self.assertLess(batch.index("multiresbake_capture_source("),batch.index("RE_multires_bake_passes("))
        self.assertEqual(batch.count("RE_multires_bake_passes("),1)
        self.assertNotIn("RE_multires_bake_images(",batch)
        self.assertNotIn("scene->r.bake.type =",batch)
        named=editor.split("static Image *multiresbake_named_image(",1)[1].split("static bool multiresbake_batch_image_valid(",1)[0]
        self.assertIn("SH_NODE_TEX_IMAGE",named)
        self.assertNotIn("node_set_active",named)
        self.assertIn("WM_operatortype_append(OBJECT_OT_bake_multires_multipass);",
                      Path("source/blender/editors/object/object_ops.cc").read_text())
        panel=Path("intern/cycles/blender/addon/ui.py").read_text().split("class CYCLES_RENDER_PT_bake(",1)[1].split("class CYCLES_RENDER_PT_bake_influence(",1)[0]
        self.assertIn('layout.operator("object.bake_image"',panel)
        self.assertIn('layout.operator("object.bake_multires_multipass"',panel)
        kit=Path("doc/sculpt_extended/tests/full_bse_bake_multipass_ab.py")
        compile(kit.read_text(), str(kit), "exec")

    def test_cycles_bake_profile_separate_and_opt_in(self):
        import runpy
        src=Path("intern/cycles/blender/session.cpp").read_text()
        profile=src.split("class CyclesBakeProfile {",1)[1].split("void BlenderSession::bake(",1)[0]
        self.assertIn('std::getenv("BLENDER_CYCLES_BAKE_PROFILE_V01")',profile)
        self.assertIn("bool enabled_ = false",profile)
        bake=src.split("void BlenderSession::bake(",1)[1].split("void BlenderSession::synchronize(",1)[0]
        markers=('profile.stage("setup")', 'profile.stage("scene_sync")',
                 'profile.stage("pass_setup")', 'profile.stage("builtin_images", load_images)',
                 'profile.stage("target_lookup")', 'profile.stage("session_reset", reset_session)',
                 'profile.stage("session_run", run_bake)', 'profile.stage("restore")')
        indices=[bake.index(marker) for marker in markers]
        self.assertEqual(indices,sorted(indices))
        self.assertLess(bake.index("session->wait();"),bake.index('profile.stage("session_run", run_bake)'))
        self.assertLess(bake.index("if (profile.enabled())"),bake.index("profile.finish("))
        self.assertIn("session->stats.mem_used, session->stats.mem_peak",bake)
        self.assertNotIn("BLENDER_CYCLES_BAKE_PROFILE_V01",Path("source/blender/render/intern/multires_bake.cc").read_text())
        kit=runpy.run_path("doc/sculpt_extended/tests/cyc01_parse_bake_profile.py")
        kit["self_test"]()

    def test_cycles_cumulative_update_lifetime_and_dependencies(self):
        session=Path("intern/cycles/blender/session.cpp").read_text()
        bake=session.split("void BlenderSession::bake(",1)[1].split("void BlenderSession::synchronize(",1)[0]
        self.assertIn("!scene->update_stats",bake)
        self.assertLess(bake.index("scene->enable_update_stats();"),bake.index("session->start();"))
        self.assertLess(bake.index("session->wait();"),bake.index("scene->update_stats.reset();"))
        scene=Path("intern/cycles/scene/scene.cpp").read_text()
        update=scene.split("void Scene::device_update(",1)[1].split("Scene::MotionType Scene::need_motion(",1)[0]
        self.assertLess(update.index("if (detailed_bake)"),update.index("post_kernel_timer.emplace("))
        self.assertLess(update.index("geometry_manager->device_update("),update.index("bake_manager->device_update("))
        self.assertLess(update.index("bake_manager->device_update("),update.index("post_kernel_completed = !progress.get_cancel()"))
        sync=Path("intern/cycles/blender/sync.cpp").read_text().split("void BlenderSync::set_bake_target(",1)[1].split("/* Sync */",1)[0]
        self.assertLess(sync.index("b_bake_target == &b_object"),sync.index("tag_update();"))
        self.assertIn("scene->bake_manager->tag_update();",sync)
        manager=Path("intern/cycles/scene/bake.cpp").read_text()
        self.assertIn("if (!need_update() && !use_baking_)",manager)
        self.assertIn("kbake->tri_offset = geom->prim_offset;",manager)

    def test_cycles_pointiness_scratch_and_bvh_immutable_progress(self):
        mesh=Path("intern/cycles/blender/mesh.cpp").read_text()
        point=mesh.split("static void attr_create_pointiness(",1)[1].split("/* The Random Per Island attribute",1)[0]
        for name in ("vert_normal","edge_accum"):
            self.assertLess(point.rindex(name+"["),point.index(name+".free_memory();"))
            self.assertLess(point.index(name+".free_memory();"),point.index("attributes.add(ATTR_STD_POINTINESS)"))
        self.assertEqual(point.count("memset(counter.data()"),1)
        geometry=Path("intern/cycles/scene/geometry.cpp").read_text()
        bvh=geometry.split("size_t num_bvh = 0;",1)[1].split("bvh_task_pool_.wait_work",1)[0]
        self.assertEqual(bvh.count("num_bvh++"),1)
        self.assertLess(bvh.index("num_bvh++"),bvh.index("bvh_task_pool_.push("))
        self.assertIn("&progress, index, num_bvh]",bvh)
        self.assertNotIn("&num_bvh",bvh)
        self.assertLess(bvh.index("const size_t index = i;"),bvh.index("i++;"))

    def test_cycles_resident_image_task_admission_and_native_kit(self):
        image=Path("intern/cycles/scene/image.cpp").read_text()
        load=image.split("void ImageManager::device_load_images(",1)[1].split("void ImageManager::device_load_builtin(",1)[0]
        self.assertLess(load.index("img->users != 0 && !img->need_load"),load.index("pool.push("))
        self.assertIn("if (img->users == 0)",load)
        self.assertIn("else if (img->need_load)",load)
        self.assertLess(load.index("pool.wait_work();"),load.index("device_load_tiled_descriptors(scene);"))
        self.assertLess(load.index("device_load_tiled_descriptors(scene);"),load.index("device_copy_image_textures(device, scene);"))
        kit=Path("doc/sculpt_extended/tests/cyc02_native_bake_ab.py")
        compile(kit.read_text(), str(kit), "exec")

    def test_separate_native_rebase_survives_bmesh_flush(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        remaining=src.split("static void mesh_separate_rebase_remaining(",1)[1].split("static void edbm_report_delete_info(",1)[0]
        self.assertIn("if (in_edit_mode)",remaining)
        self.assertIn("EDBM_mesh_load_ex(bmain, &source, false);",remaining)
        self.assertIn("!in_edit_mode && bke::multires_layers::has_persistent_companions",remaining)
        self.assertLess(remaining.index("bke::multires_layers::compatible("),remaining.index("multiresModifier_rebaseAfterSeparate("))
        self.assertLess(remaining.index("multiresModifier_rebaseAfterSeparate("),remaining.index("std::copy_n(base[corner].disps[sample], 3, grid->disps[sample])"))
        self.assertIn("grid->totdisp == base_before[corner].totdisp",remaining)
        self.assertLess(remaining.index("if (!writeback_valid ||"),remaining.index("multiresModifier_rebaseAfterSeparate("))
        self.assertIn("std::find(live_grids.begin(), live_grids.end(), nullptr)",remaining)
        self.assertIn("MEM_allocN_len(grid->disps)",remaining)
        snapshot=src.split("static Mesh *mesh_separate_snapshot_source(",1)[1].split("static void mesh_separate_rebase_remaining(",1)[0]
        self.assertLess(snapshot.index("has_persistent_companions("),snapshot.index("BKE_mesh_copy_for_eval("))
        remap=src.split("static void mesh_separate_remap_multires(",1)[1].split("static Mesh *mesh_separate_snapshot_source(",1)[0]
        self.assertLess(remap.index("!bke::multires_layers::has_persistent_companions("),remap.index("multiresModifier_rebaseAfterSeparate("))
        self.assertEqual(src.count("mesh_separate_rebase_remaining(bmain, *obedit, source_mesh_before, bm_old);"),2)
        loose=src.split("static bool mesh_separate_loose(",1)[1].split("static bool mesh_separate_correction_preflight(",1)[0]
        self.assertLess(loose.index("clear_object_data = false;"),loose.index("ED_mesh_geometry_clear("))
        preflight=src.split("static bool mesh_separate_correction_preflight(",1)[1].split("static wmOperatorStatus edbm_separate_exec(",1)[0]
        self.assertIn("correction_stage_present(",preflight)
        self.assertIn("ID_REAL_USERS(&mesh->id) > 1",preflight)
        self.assertIn("multires_count != 1",preflight)
        self.assertIn("CustomData_external_test(",preflight)
        entry=src.split("static wmOperatorStatus edbm_separate_exec(",1)[1].split("void MESH_OT_separate(",1)[0]
        self.assertLess(entry.index("mesh_separate_correction_preflight("),entry.index("mesh_separate_selected("))
        edit_path, object_path = entry.split("/* Preflight all selected objects before separating any of them. */", 1)
        first = edit_path.index("mesh_separate_correction_preflight(")
        checkpoint = edit_path.index("ED_undo_layered_separate_begin(C)")
        second = edit_path.index("mesh_separate_correction_preflight(", first + 1)
        self.assertLess(first, checkpoint)
        self.assertLess(checkpoint, second)
        self.assertLess(second, edit_path.index("changed = mesh_separate_selected("))
        self.assertEqual(edit_path.count("mesh_separate_correction_preflight("), 2)
        self.assertEqual(object_path.count("mesh_separate_correction_preflight("), 1)
        self.assertLess(object_path.index("mesh_separate_correction_preflight("),
                        object_path.index("/* object mode separate */"))

    def test_separate_rebase_checks_layer_extents_and_dry_run(self):
        src=Path("source/blender/blenkernel/intern/multires_reshape.cc").read_text()
        entry=src.split("const char *multiresModifier_rebaseAfterSeparate(",1)[1].split("const char *multiresModifier_conform_layers(",1)[0]
        self.assertLess(entry.index("grid.totdisp != area"),entry.index("for (const bool publish : {false, true})"))
        self.assertIn("grid.level != destination_mmd->totlvl",entry)
        self.assertLess(entry.index("!preserves(before, after, native_sample"),entry.index("std::copy_n(rebased, 3, native_sample);"))
        self.assertLess(entry.index("!preserves(before, after, layer_sample"),entry.index("std::copy_n(rebased, 3, layer_sample);"))
        self.assertEqual(entry.count("if (publish)"),2)
        self.assertLess(entry.index("correction_stage_present(*source_mmd)"),entry.index("multires_reshape_context_create_from_modifier("))
        self.assertIn("Duplicate separated Multires corner identity",entry)
        self.assertLess(entry.index("MEM_allocN_len(grid.disps)"),entry.index("for (const bool publish : {false, true})"))
        self.assertLess(entry.index("MEM_allocN_len(destination_base)"),entry.index("destination_base[corner].level"))

    def test_separate_detached_pair_before_main_publication(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        probe=src.split("static const char *mesh_separate_prepare_selected_probe(",1)[1].split("static wmOperatorStatus edbm_separate_exec(",1)[0]
        self.assertIn('BLI_getenv("BLENDER_MULTIRES_SEPARATE_PREPARE_V01")',probe)
        self.assertLess(probe.index("inventory.binding != bke::multires_owner::Binding::Matched"),probe.index("BM_mesh_copy(&live_bm)"))
        self.assertLess(probe.index("seen_verts[id - 1]"),probe.index("BM_mesh_copy(&live_bm)"))
        self.assertLess(probe.index("mmd->sculpt_corner_ids[next_corner]"),probe.index("BM_mesh_copy(&live_bm)"))
        self.assertLess(probe.index("std::memcmp(live_grid->disps, stored_grid.disps, page_bytes)"),probe.index("BM_mesh_copy(&live_bm)"))
        self.assertIn("BMO_op_callf(remaining.get()",probe)
        self.assertNotIn("BMO_op_callf(&live_bm",probe)
        self.assertNotIn("ed::object::add_duplicate",probe)
        self.assertNotIn("EDBM_mesh_load_ex",probe)
        self.assertLess(probe.index("BM_mesh_bm_to_me(nullptr, separated.get()"),probe.index("separate_corner_partition_valid("))
        self.assertLess(probe.index("remaining.reset();"),probe.index("copy_separate_private_subset(candidate, *mmd,"))
        self.assertLess(probe.index("if (corrected) {"),probe.index("separate_correction_storage_plan("))
        self.assertLess(probe.index("return \"Separate corrected partition validated; numeric rebase is not yet available\";"),
                        probe.index("remap_after_topology_edit(candidate, *part, nullptr, {}, true, &candidate_ledger, &live_pages)"))
        self.assertIn("std::unique_ptr<MultiresModifierData",probe)
        entry=src.split("static wmOperatorStatus edbm_separate_exec(",1)[1].split("void MESH_OT_separate(",1)[0]
        self.assertLess(entry.index("mesh_separate_prepare_selected_probe("),entry.index("mesh_separate_selected("))

    def test_separate_correction_storage_bridge_is_read_only(self):
        src=Path("source/blender/blenkernel/intern/multires_sculpt_layers.cc").read_text()
        bridge=src.split("bool separate_correction_storage_plan(",1)[1].split("static bool remap_surviving_corners_preflight(",1)[0]
        for marker in ("Binding::Matched", "separate_corner_partition_valid(",
                       "inspect_ids(", "axis_stage_valid(layer)", "residual_stage_valid(layer)",
                       "axis_owners > 1 || low_count > 512",
                       "bits(grid.disps[record.sample]) == record.expected_high"):
            self.assertIn(marker,bridge)
        self.assertIn("resolve, [](bool, const auto &) { return false; }, entry.split",bridge)
        self.assertIn("out.swap(candidate);",bridge)
        self.assertNotIn("free_layer(",bridge)
        self.assertNotIn("remap_after_topology_edit(",bridge)

    def test_full_bse_frozen_native_campaign_contract(self):
        root=Path("doc/sculpt_extended/tests")
        campaign=root/"full_bse_native_sep_campaign.py"
        seed=root/"full_bse_separate_seed_native.py"
        for script in (campaign,seed):
            compile(script.read_text(),str(script),"exec")
        text=campaign.read_text()
        self.assertIn('FROZEN_SOURCE = "f2d9c5d69034a80b0d0ae7994f21ebf1c260dbcf"',text)
        self.assertIn("get_rna_type().identifier",text)
        self.assertIn("args.source.lower().startswith(actual)",text)
        self.assertIn("out.mkdir(parents=True, exist_ok=False)",text)
        self.assertIn('key.upper().startswith(("BLENDER_MULTIRES_", "BLENDER_SCULPT_",',text)
        self.assertIn('set(rows[0]["corner_ids"]).union(rows[1]["corner_ids"])',text)
        self.assertIn('set(seeded["corner_ids"])',text)
        self.assertIn("Q2SEP_object_material",text)
        self.assertIn("Q2SEP_object_loose",text)
        self.assertIn('"--disconnected"',text)
        self.assertIn('sha256(source) == seeded["sha256"]',text)
        for marker in ("Q2SEP_selected", "Q2SEP_material", "Q2SEP_loose",
                       "partition=1 corrected=0 native_rebase=1 channels_exact=1 publish=0",
                       "PASS_Q0_ONLY", "PASS_BOUNDED_Q0_Q2SEP"):
            self.assertIn(marker,text)
        self.assertIn("min(effect) > 1e-4",seed.read_text())
        self.assertIn("bpy.ops.sculpt.multires_shrinkwrap_bake",seed.read_text())

    def test_separate_bijective_oracle_rejects_missing_and_duplicated_vertices(self):
        # Exercise the actual fixture function without importing Blender.
        # A small deterministic KDTree substitute is enough for the
        # correspondence logic; this does not qualify Blender evaluation.
        import ast
        import math
        path=Path("doc/sculpt_extended/tests/full_bse_separate_layer_fixture.py")
        tree=ast.parse(path.read_text())
        wanted={"require","make_tree","verify_bijective_surface"}
        class Tree:
            def __init__(self,n):
                self.rows=[]
            def insert(self,point,index):
                self.rows.append((tuple(point),index))
            def balance(self):
                pass
            def find(self,point):
                p,i=min(self.rows,key=lambda row:math.dist(row[0],point))
                return p,i,math.dist(p,point)
        scope={"KDTree":Tree,"math":math}
        exec(compile(ast.Module(body=[node for node in tree.body
            if isinstance(node,ast.FunctionDef) and node.name in wanted],
            type_ignores=[]),str(path),"exec"),scope)
        verify=scope["verify_bijective_surface"]
        a=[0.,0.,0.]; b=[1.,0.,0.]; c=[3.,0.,0.]
        ref=a+b+c
        self.assertEqual(verify(ref,[c+a,b],1e-4),0)
        self.assertLess(verify(ref,[c+[1e-5,0.,0.],b],1e-4),1e-4)
        for bad in ([a+b,a],[a,b],[a+c,[2.,0.,0.]], [a+b,c+c]):
            with self.assertRaises(RuntimeError):
                verify(ref,bad,1e-4)

    def test_separate_oriented_face_and_memfile_undo_contract(self):
        root=Path("doc/sculpt_extended/tests")
        fixture=root/"full_bse_separate_layer_fixture.py"
        undo=root/"full_bse_separate_undo_native.py"
        seed=root/"full_bse_separate_seed_native.py"
        campaign=root/"full_bse_native_sep_campaign.py"
        for script in (fixture,undo,seed,campaign):
            compile(script.read_text(),str(script),"exec")
        f=fixture.read_text()
        self.assertLess(f.index("layer metadata changed on separation"),
                        f.index("strict = {}"))
        self.assertIn("af.union(bf) == source_faces",f)
        self.assertIn("verify_bijective_surface(reference_l0",f)
        self.assertIn("reopen oriented face identities changed",f)
        self.assertIn("vacuous fractional strength",f)
        self.assertIn("zero strength differs from muted state",f)
        u=undo.read_text()
        self.assertLess(u.index('undo_push(message="BSE SEP before")'),
                        u.index('mesh.separate("EXEC_DEFAULT", False'))
        self.assertLess(u.index('mesh.separate("EXEC_DEFAULT", False'),
                        u.index('undo_push(message="BSE SEP after")'))
        self.assertIn("del obj, m",u)
        self.assertIn("snapshot() == before",u)
        self.assertIn("snapshot() == after",u)
        self.assertIn("for index in range(3)",u)
        self.assertIn("PASS_EXPLICIT_MEMFILE",u)
        c=campaign.read_text()
        self.assertIn('sorted(tuple(c) for c in seeded["face_cycles"])',c)
        self.assertIn('for mode in ("MATERIAL", "LOOSE"):',c)
        self.assertIn('undo["cycles"] ==',c)
        self.assertIn("interactive Edit Mode Undo/Redo",c)

    def test_separate_retains_both_private_owners_without_live_exchange(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        probe=src.split("static const char *mesh_separate_prepare_selected_probe(",1)[1].split("static wmOperatorStatus edbm_separate_exec(",1)[0]
        for name in ("first","second"):
            self.assertLess(probe.index("forget_borrowed_separate_companions("+name+"_candidate)"),
                            probe.index("> "+name+"_owner("))
            self.assertLess(probe.index("> "+name+"_owner("),probe.index("copy_separate_private_subset(candidate, *mmd,"))
        self.assertEqual(probe.count("MultiresModifierData &candidate = child_index == 0 ? first_candidate : second_candidate;"),2)
        self.assertEqual(probe.count("copy_separate_private_subset(candidate, *mmd,"),2)
        self.assertNotIn("copy(candidate, *mmd);",probe)
        self.assertIn("child_index == 0 ? first_ids : second_ids, true, live_pages, candidate_ledger)",probe)
        self.assertIn("child_index == 0 ? first_ids : second_ids, false, live_pages, candidate_ledger)",probe)
        self.assertLess(probe.index("separate_source_ownership_valid(*mesh, *mmd, &live_pages)"),probe.index("BM_mesh_copy(&live_bm)"))
        self.assertLess(probe.index("live_pages.add(live_grid->disps)"),probe.index("separate_source_ownership_valid(*mesh, *mmd, &live_pages)"))
        self.assertLess(probe.index("live_pages.add(live_mask->data)"),probe.index("separate_source_ownership_valid(*mesh, *mmd, &live_pages)"))
        self.assertIn("std::equal(actual.begin(), actual.end(), candidate.sculpt_corner_ids)",probe)
        self.assertIn("return actual == planned;",probe)
        self.assertLess(probe.index('lookup<float>("crease_vert"'),probe.index("BM_mesh_copy(&live_bm)"))
        self.assertLess(probe.index('lookup<float>("crease_edge"'),probe.index("BM_mesh_copy(&live_bm)"))
        self.assertLess(probe.index("seen_edges[found->second] = true"),probe.index("BM_mesh_copy(&live_bm)"))
        self.assertIn("BM_EDGES_OF_MESH",probe)
        self.assertIn("a.first == b.first",probe)
        self.assertIn("std::isfinite(a) && std::isfinite(b)",probe)
        self.assertEqual(probe.count("child_binding_matches(*part, candidate, child_index == 0 ? first_ids : second_ids)"),4)
        kernel=Path("source/blender/blenkernel/intern/multires_sculpt_layers.cc").read_text()
        self.assertIn("additional ? *additional : pages",kernel)
        self.assertNotIn("try_exchange_separate_pair(",probe)
        self.assertNotIn("separate_pair_ownership_valid(",probe)
        self.assertNotIn("BKE_mesh_nomain_to_mesh(",probe)
        self.assertIn("publish=0",probe)
        kernel=Path("source/blender/blenkernel/intern/multires_sculpt_layers.cc").read_text()
        copy=kernel.split("static void copy_impl(",1)[1].split("void copy(MultiresModifierData",1)[0]
        self.assertNotIn("destination->grids[i] = source.grids[i];",copy)
        self.assertIn("destination->grids[i].level = source.grids[i].level",copy)
        self.assertEqual(copy.count("if (!retained_corners.is_empty() && !retained_corners[i])"),3)
        self.assertIn("dst.sculpt_face_set_grids[i].uniform_id = 1;",copy)
        self.assertIn("dst.sculpt_face_set_grids[i].storage_version = src.sculpt_face_set_grids[i].storage_version;",copy)
        subset=kernel.split("bool copy_separate_private_subset(",1)[1].split("void copy_rc2_private_without_high(",1)[0]
        self.assertLess(subset.index("!dst.sculpt_layers.is_empty()"),subset.index("copy_impl(dst,"))
        self.assertLess(subset.index("valid_directory(src.sculpt_color_grids"),subset.index("copy_impl(dst,"))
        self.assertLess(subset.index("faceset_remap_orientation_unproven(src)"),subset.index("copy_impl(dst,"))
        self.assertIn("layer.base_deltas || layer.base_verts_num",subset)

    def test_separate_detached_editmesh_sync_is_prevalidated_and_opt_in(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        sync=src.split("static bool mesh_separate_sync_detached_remaining(",1)[1].split("/* SEP10A:",1)[0]
        for marker in ("BM_elem_index_get(loop)", "ids[g] != candidate.sculpt_corner_ids[g]",
                       "previous[g] != ids[p]", "next[g] != ids[n]", "sizes[g] != face->len",
                       "!protected_pages.contains(address)", "scratch_pages.add(address)",
                       "private_page(grid->disps)", "private_page(stored.disps)",
                       "private_page(mask->data)", "std::memcmp(mask->data, stored_mask.data, mask_bytes)",
                       "std::memcmp(grid->hidden, stored.hidden, hidden_bytes)",
                       "std::memcmp(grids[g]->disps, base[g].disps, bytes)"):
            self.assertIn(marker,sync)
        write=sync.index("BM_ELEM_CD_SET_INT(vertices[v], vertex_offset, points[v])")
        self.assertLess(sync.index("if (!loops[g] || !grids[g])"),write)
        self.assertLess(sync.index("private_page(stored.disps)"),write)
        self.assertLess(write,sync.index("std::memcpy(grids[g]->disps, base[g].disps, bytes)"))
        self.assertNotIn("MEM_new_array",sync)
        self.assertNotIn("EDBM_mesh_load_ex(",sync)
        self.assertNotIn("BKE_libblock_management_main_add(",sync)
        probe=src.split("static const char *mesh_separate_prepare_selected_probe(",1)[1].split("static wmOperatorStatus edbm_separate_exec(",1)[0]
        self.assertIn('BLI_getenv("BLENDER_MULTIRES_SEPARATE_SYNC_V01")',probe)
        self.assertIn("if (!sync_remaining) {",probe)
        self.assertEqual(probe.count("mesh_separate_sync_detached_remaining(*remaining, *first, first_candidate, live_pages)"),2)
        self.assertIn('return "Separate detached Edit Mesh synchronized; publication is not yet available";',probe)
        self.assertIn("detached_editmesh_sync=1 publish=0",probe)
        kit=Path("doc/sculpt_extended/tests/full_bse_separate_corrected_probe.py")
        self.assertIn('--ordinary-sync',kit.read_text())
        self.assertIn('--sync',kit.read_text())
        compile(kit.read_text(),str(kit),"exec")
        header=Path("source/blender/blenkernel/BKE_multires_separate_correction_plan.hh").read_text()
        self.assertIn("class SeparateAllocationLedger",header)
        self.assertIn("!protected_pages.contains(address)",header)
        self.assertIn("entries_.erase(found);",header)

    def test_separate_copy_journal_partial_construction(self):
        src=Path("source/blender/blenkernel/intern/multires_sculpt_layers.cc").read_text()
        journal=src.split("struct SeparateCopyJournal {",1)[1].split("static void copy_layer(",1)[0]
        self.assertIn("protected_pages.contains(address) || ledger.contains(address)",journal)
        self.assertIn("ledger.track_fresh(address, release, protected_pages)",journal)
        self.assertIn("return record_copy_allocation(MEM_dupalloc(source), journal);",journal)
        layer=src.split("static void copy_layer(",1)[1].split("MultiresSculptLayer *clone_detached(",1)[0]
        clone=src.split("static void copy_impl(",1)[1].split("void copy(MultiresModifierData",1)[0]
        self.assertEqual(layer.count("record_copy_allocation(MEM_new"),1)
        self.assertEqual(clone.count("record_copy_allocation(MEM_new"),5)
        for text in (layer, clone):
            for line in text.splitlines():
                if "copy_measured_payload(" in line:
                    self.assertIn(", journal)",line)
                if "MEM_new" in line:
                    self.assertIn("record_copy_allocation(",line)
        subset=src.split("bool copy_separate_private_subset(",1)[1].split("void copy_rc2_private_without_high(",1)[0]
        self.assertLess(subset.index("SeparateCopyJournal journal"),subset.index("copy_impl(dst,"))
        self.assertLess(subset.index("catch (...)"),subset.index("forget_borrowed_separate_companions(dst)"))
        self.assertIn("SeparateCopyJournal journal{ledger, protected_pages, fail_after}",subset)
        self.assertNotIn("journal.ledger.release_all_to_owner()",subset)
        self.assertNotIn("clear(dst)",subset)

    def test_separate_remap_directory_staging_and_no_discard(self):
        src=Path("source/blender/blenkernel/intern/multires_sculpt_layers.cc").read_text()
        staged=src.split("static bool remap_surviving_corners_prevalidated(",1)[1].split("bool remap_surviving_corners(",1)[0]
        self.assertIn("std::vector<MDispsOwner>",staged)
        self.assertIn("std::vector<ColorOwner>",staged)
        self.assertLess(staged.index("catch (...)"),staged.index("dst = layer.disps[old_corner]"))
        for marker in ("staged_layers[layer_index++].release()", "staged_attributes[attribute_index++].release()",
                       "staged_color.release()", "staged_facesets.release()"):
            self.assertIn(marker,staged)
        remap=src.split("bool remap_after_topology_edit(",1)[1].split("/* Q07E1",1)[0]
        exact=remap.split("if (exact_detached_subset) {",1)[1].split("/* Without a persisted binding",1)[0]
        for marker in ("remap_surviving_corners_preflight", "old < 0 || storage_ids[old] != ids[corner]",
                       "layer.disps[old].disps || layer.disps[old].hidden", "grids[old].colors",
                       "mmd.sculpt_face_set_grids[old].ids", "layer.base_deltas || layer.base_verts_num"):
            self.assertIn(marker,exact)
        self.assertNotIn("MEM_delete",exact)
        editor=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        self.assertEqual(editor.count("remap_after_topology_edit(candidate, *part, nullptr, {}, true, &candidate_ledger, &live_pages)"),2)

    def test_separate_solver_lane_provenance(self):
        src=Path("source/blender/blenkernel/intern/multires_reshape.cc").read_text()
        guard=src.split("class SeparateSolverStageGuard {",1)[1].split("bool bke::multires_layers::separate_corrected_carry_probe(",1)[0]
        self.assertIn("separate_source_ownership_valid(source_mesh, source, &protected_pages_)",guard)
        self.assertIn("separate_source_ownership_valid(child_mesh, child_, &protected_pages_)",guard)
        self.assertLess(guard.index("ledger_.track_fresh(allocation,"),guard.index("slot = allocation;"))
        self.assertLess(guard.index("installed_ == fail_after_"),guard.index("slot = allocation;"))
        self.assertIn("!protected_pages_.contains(allocation) && !ledger_.contains(allocation)",guard)
        self.assertIn("committed_ = true;",guard)
        self.assertNotIn("ledger_.release_all_to_owner();",guard)
        self.assertIn("ledger_.dispose(lanes_[i]);",guard)
        self.assertIn("if (owns(layer.axis_stage))",guard)
        self.assertIn("if (owns(layer.residual_stage))",guard)
        self.assertIn("layer.axis_stage = nullptr;",guard)
        self.assertIn("layer.residual_stage = nullptr;",guard)
        for marker,end in (("separate_corrected_carry_probe(", "bool bke::multires_layers::separate_corrected_low_probe("),
                           ("separate_corrected_low_probe(", "const char *multiresModifier_conform_layers(")):
            probe=src.split("bool bke::multires_layers::"+marker,1)[1].split(end,1)[0]
            self.assertLess(probe.index("stage_guard.admit("),probe.index("stage_guard.install("))
            self.assertLess(probe.index("stage_guard.install("),probe.index("stage_guard.commit();"))
            self.assertIn("catch (...) {",probe)
        self.assertLess(src.index("stage_guard.commit();",src.index("for (const auto &w : witnesses)")),src.index("bool bke::multires_layers::separate_corrected_low_probe("))

    def test_separate_pair_continuous_companion_provenance(self):
        src=Path("source/blender/blenkernel/intern/multires_sculpt_layers.cc").read_text()
        graph=src.split("static bool separate_collect_modifier_ledger_graph(",1)[1].split("template<typename T>",1)[0]
        for marker in ("ledger.contains(p) && seen.add(p)", "MEM_allocN_len(p) / sizeof(*p)",
                       "layer->prev != previous", "attribute->prev != previous_color",
                       "add(g.disps) && add(g.hidden)", "add(g.colors)", "add(g.ids)",
                       "seen.size() == ledger.size()"):
            self.assertIn(marker,graph)
        tracked=src.split("static bool remap_separate_corners_tracked(",1)[1].split("bool remap_surviving_corners(",1)[0]
        self.assertLess(tracked.index("separate_collect_modifier_ledger_graph"),tracked.index("separate_track_new("))
        self.assertLess(tracked.index("auto *facesets = stage("),tracked.index("directory = next;"))
        self.assertIn("ledger.dispose(old)",tracked)
        self.assertIn("ledger.dispose(mmd.sculpt_corner_ids)",tracked)
        self.assertNotIn("free_layer(",tracked)
        self.assertNotIn("polypaint_clear(",tracked)
        self.assertNotIn("faceset_clear(",tracked)
        self.assertIn("staged_binding.journal_owned = true;",src)
        editor=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        probe=editor.split("static const char *mesh_separate_prepare_selected_probe(",1)[1].split("static wmOperatorStatus edbm_separate_exec(",1)[0]
        self.assertLess(probe.index("SeparateAllocationLedger candidate_ledger;"),probe.index("> first_owner("))
        self.assertIn("forget_borrowed_separate_companions(*value);",probe)
        self.assertNotIn("clear(*value)",probe)
        self.assertEqual(probe.count("separate_modifier_pair_provenance_valid(first_candidate, second_candidate, candidate_ledger)"),2)
        self.assertEqual(probe.count("companion_pair_provenance=1 publish=0"),2)
        self.assertNotIn("separate_pair_ownership_valid(",probe)

    def test_separate_direct_disconnected_subset_no_publication(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        helper=src.split("static bool mesh_separate_copy_disconnected_probe(",1)[1].split("/* SEP06:",1)[0]
        for marker in ("source.lnor_spacearr", "source.uv_select_sync_valid", "CD_PROP_INT16_2D",
                       "claim(vertex_part, loop->v, side)", "claim(edge_part, loop->e, side)",
                       "vertex_part.size() != size_t(source.totvert)",
                       "edge_part.size() != size_t(source.totedge)",
                       "parts[0].loops + parts[1].loops != source.totloop",
                       "restore.verts.emplace_back(vert, BM_elem_index_get(vert))",
                       "restore.edges.emplace_back(edge, BM_elem_index_get(edge))",
                       "bm.elem_index_dirty = dirty", "BM_elem_index_set(v, index)",
                       "BM_elem_index_set(e, index)", "BM_mesh_copy_arrays(&source, &dst,"):
            self.assertIn(marker,helper)
        self.assertLess(helper.index("restore.edges.emplace_back"),helper.index("BM_mesh_copy_arrays("))
        self.assertNotIn("BM_mesh_copy(&source)",helper)
        self.assertNotIn("BMO_op_callf",helper)
        probe=src.split("static const char *mesh_separate_prepare_selected_probe(",1)[1].split("static wmOperatorStatus edbm_separate_exec(",1)[0]
        self.assertIn('BLI_getenv("BLENDER_MULTIRES_SEPARATE_DIRECT_SUBSET_V01")',probe)
        self.assertIn("create_params.use_toolflags = !direct_subset;",probe)
        self.assertLess(probe.index("separate_source_ownership_valid(*mesh, *mmd, &live_pages)"),
                        probe.index("mesh_separate_copy_disconnected_probe(live_bm,"))
        self.assertIn("direct_subset=1 native_corner_copies=%d publish=0",probe)
        self.assertIn('return "Separate direct subset validated; publication is not yet available";',probe)
        kit=Path("doc/sculpt_extended/tests/full_bse_separate_corrected_probe.py")
        self.assertIn("--direct-subset",kit.read_text())
        self.assertIn("--direct-reject",kit.read_text())
        compile(kit.read_text(),str(kit),"exec")

    def test_separate_native_editmesh_flush_witness(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        flush=src.split("static bool mesh_separate_verify_detached_flush(",1)[1].split("/* SEP10D3B:",1)[0]
        for marker in ("std::make_shared<BMEditMesh>()",
                       "staged_editmesh->bm = &bm",
                       "staged_editmesh->selectmode = original_editmesh.selectmode",
                       "staged_editmesh->mat_nr = original_editmesh.mat_nr",
                       "BKE_editmesh_looptris_and_normals_calc(staged_editmesh.get())",
                       "triangles_per_face", "count != f->len - 2",
                       "BKE_mesh_copy_for_eval(part)",
                       "BM_mesh_bm_to_me(nullptr, staged_editmesh->bm, flushed.get(), &params)",
                       "same_array(part.face_offsets(), flushed->face_offsets())",
                       "same_array(part.corner_edges(), flushed->corner_edges())",
                       "same_int_attribute(vertex_id_attribute",
                       "corner_next_attribute, corner_face_size_attribute",
                       "inspect_storage(candidate, *flushed, true)",
                       "new_inventory.binding != bke::multires_owner::Binding::Matched",
                       "std::memcmp(a.disps, b.disps, area * sizeof(float[3]))",
                       "std::memcmp(a.hidden, b.hidden, hidden_bytes)",
                       "std::memcmp(ma.data, mb.data, mask_side * mask_side * sizeof(float))"):
            self.assertIn(marker,flush)
        self.assertNotIn("EDBM_mesh_load_ex(",flush)
        self.assertNotIn("remap_after_topology_edit(",flush)
        self.assertNotIn("BKE_libblock_management_main_add(",flush)
        self.assertNotIn("runtime->edit_mesh =",flush)
        probe=src.split("static const char *mesh_separate_prepare_selected_probe(",1)[1].split("static wmOperatorStatus edbm_separate_exec(",1)[0]
        self.assertIn("original_editmesh->bm != &live_bm",probe)
        self.assertIn('BLI_getenv("BLENDER_MULTIRES_SEPARATE_FLUSH_V01")',probe)
        self.assertIn("if (verify_flush && !sync_remaining)",probe)
        self.assertEqual(probe.count("mesh_separate_verify_detached_flush(*remaining, *first, first_candidate, *original_editmesh)"),2)
        self.assertEqual(probe.count("detached_native_flush=1 publish=0"),2)
        copy=probe.split("const auto copy_remaining =",1)[1].split("BMeshOwner remaining(",1)[0]
        self.assertIn("header->index = index",copy)
        self.assertIn("bm.elem_index_dirty = dirty",copy)
        for elem in ("vert", "edge", "face"):
            self.assertLess(copy.index("restore.values.emplace_back(&"+elem+"->head"),copy.index("return BM_mesh_copy(&live_bm)"))
        kit=Path("doc/sculpt_extended/tests/full_bse_separate_corrected_probe.py").read_text()
        for marker in ("--flush", "detached_native_flush=1", "bm.select_history",
                       "bm.faces.active", "o.users_collection", "m.users", "elem.index"):
            self.assertIn(marker,kit)
        compile(kit,"full_bse_separate_corrected_probe.py","exec")

    def test_corrected_identity_flush_admission_and_legacy_refusal(self):
        src=Path("source/blender/blenkernel/intern/multires_sculpt_layers.cc").read_text()
        storage=src.split("bool corrected_identity_storage_valid(",1)[1].split("void initialize_layer_grids(",1)[0]
        for marker in ("correction_stage_present(mmd)", "inspect_storage(mmd, mesh, true)",
                       "inventory.binding != multires_owner::Binding::Matched",
                       "base[g].totdisp != area", "grid_by_id.emplace(mmd.sculpt_corner_ids[g], g)",
                       "layer.base_deltas || layer.base_verts_num",
                       "axis_stage_valid(layer)", "residual_stage_valid(layer)",
                       "std::memcmp(grid.disps[record.sample], record.high, sizeof(float[3]))",
                       "record_matches(layer.axis_stage[i])", "record_matches(layer.residual_stage[i])",
                       "inspect_ids(uids, mmd.sculpt_layer_uid_high_water).valid"):
            self.assertIn(marker,storage)
        self.assertNotIn("MEM_new_array",storage)
        self.assertNotIn("MEM_delete",storage)
        generic=src.split("bool remap_after_topology_edit(",1)[1]
        self.assertIn("if (correction_stage_present(mmd)) return false;",generic)
        editor=Path("source/blender/editors/mesh/editmesh_utils.cc").read_text()
        pre=editor.split("static bool corrected_editmesh_identity_preflight(",1)[1].split("void EDBM_mesh_load_ex(",1)[0]
        for marker in ("ID_REAL_USERS(&mesh.id) != 1", "eMultiresModifierFlag_UseCustomNormals",
                       "corrected_identity_storage_valid(mmd, mesh)", "separate_source_ownership_valid(mesh, mmd, &pages)",
                       "exact_metadata(vertex_id_attribute", "unique_point_ids.insert", "CD_FLAG_NOCOPY",
                       "BM_ITER_MESH_INDEX (vert", "BM_ITER_MESH_INDEX (edge", "BM_ITER_MESH_INDEX (face",
                       "mesh_edges[i][0] != v1->second", "corner_verts[g] != v->second",
                       "corner_edges[g] != e->second", "previous.varray[g] != ids.varray[p]",
                       "next.varray[g] != ids.varray[n]", "same_float(BM_ELEM_CD_GET_FLOAT",
                       "sharp_edge.varray[i]", "sharp_face.varray[i]", "pages.add(grid->disps)",
                       "std::memcmp(grid->disps, stored.disps, bytes)", "std::memcmp(grid->hidden, stored.hidden, hidden_bytes)",
                       "std::memcmp(mask->data, stored_mask.data, mb)"):
            self.assertIn(marker,pre)
        for marker in ("BM_elem_index_set", "BM_ELEM_CD_SET_", "BM_mesh_bm_to_me(", "remap_after_topology_edit("):
            self.assertNotIn(marker,pre)
        load=editor.split("void EDBM_mesh_load_ex(",1)[1].split("void EDBM_mesh_load(",1)[0]
        self.assertIn('std::getenv("BLENDER_MULTIRES_EDIT_IDENTITY_FLUSH_V01")',load)
        self.assertLess(load.index("corrected_editmesh_identity_preflight(*mesh, *mmd, *bm)"),
                        load.index("BM_mesh_bm_to_me(bmain, bm, mesh, &params)"))
        self.assertEqual(load.count("corrected_editmesh_identity_preflight(*mesh, *mmd, *bm)"),2)
        self.assertLess(load.index("BM_mesh_bm_to_me(bmain, bm, mesh, &params)"),
                        load.index("if (mmd == identity_corrected &&"))
        self.assertLess(load.index("corrected_identity_flush=1"),load.index("continue;"))
        self.assertLess(load.index("continue;"),load.index("remap_after_topology_edit("))
        self.assertIn("corrected_identity_flush_refused=pre",load)
        self.assertIn("corrected_identity_flush_refused=post",load)
        self.assertIn("Sculpt layer topology remap failed; REC disabled",load)
        kit=Path("doc/sculpt_extended/tests/full_bse_corrected_identity_flush.py").read_text()
        for marker in ("geometry_digest", "evaluated.to_mesh_clear()", "save_as_mainfile", "open_mainfile",
                       'snapshot(obj) == before', "changed_position", "changed_crease", "forbidden_log",
                       'result["rollback_certified"] = False'):
            self.assertIn(marker,kit)
        compile(kit,"full_bse_corrected_identity_flush.py","exec")

    def test_separate_native_detached_transfer_and_inverse_exchange(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        transfer=src.split("static bool mesh_separate_native_transfer_probe(",1)[1].split("/* SEP09H1:",1)[0]
        for marker in ("ID_TAG_NO_MAIN", "ID_TAG_NO_USER_REFCOUNT", "!part.runtime->edit_mesh",
                       "!part.runtime->mesh_eval", "layer.sharing_info->is_mutable()",
                       "separate_source_ownership_valid(first, first_candidate, &census)",
                       "separate_source_ownership_valid(second, second_candidate, &census)",
                       "census.add(grid->disps)", "census.add(mask->data)",
                       "BKE_id_new_nomain<Mesh>", "part.attribute_storage.runtime",
                       "part.runtime->face_offsets_sharing_info", "part.id.system_properties",
                       "BKE_lib_id_swap(nullptr, &from_a.id, &to_a.id, false, 0)",
                       "BKE_lib_id_swap(nullptr, &from_b.id, &to_b.id, false, 0)",
                       "native_exchange_fault_after=1 rollback=1 publish=0",
                       "native_exchange_fault_after=2 rollback=1 publish=0",
                       "native_exchange_rollback=2 publish=0",
                       "separate_modifier_pair_provenance_valid(target_first_mmd, target_second_mmd, ledger)",
                       "ledger.release_all_to_owner()", "remaining_owner.release()",
                       "BKE_editmesh_free_data(wrapper.get())", "wrapper->bm = nullptr",
                       "native_exchange_handoff=1 editmesh_handoff=1 publish=0"):
            self.assertIn(marker,transfer)
        inverse=transfer.split("void rollback()",1)[1].split("~Exchange()",1)[0]
        self.assertLess(inverse.index("mod_b, to_mod_b"),inverse.index("mod_a, to_mod_a"))
        self.assertLess(transfer.index("inv_b.binding != bke::multires_owner::Binding::Matched"),
                        transfer.index("ledger.release_all_to_owner()"))
        self.assertLess(transfer.index("ledger.release_all_to_owner()"),transfer.index("clear(target_second_mmd)"))
        self.assertLess(transfer.index("remaining_owner.release()"),transfer.index("BKE_editmesh_free_data(wrapper.get())"))
        self.assertNotIn("BKE_libblock_management_main_add(",transfer)
        self.assertNotIn("BKE_libblock_management_main_remove(",transfer)
        probe=src.split("static const char *mesh_separate_prepare_selected_probe(",1)[1].split("static wmOperatorStatus edbm_separate_exec(",1)[0]
        self.assertIn("transfer_native && (!sync_remaining || !verify_flush)",probe)
        self.assertEqual(probe.count("mesh_separate_native_transfer_probe(*first, *second, first_candidate, second_candidate,"),2)
        kit=Path("doc/sculpt_extended/tests/full_bse_separate_corrected_probe.py").read_text()
        self.assertIn("--transfer-fail-after",kit)
        self.assertIn("required_transfer_logs",kit)
        compile(kit,"full_bse_separate_corrected_probe.py","exec")

    def test_separate_isolated_main_publication_rehearsal(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        main=src.split("static bool mesh_separate_isolated_main_probe(",1)[1].split("/* SEP10D4C",1)[0]
        for marker in ("ID_TAG_NO_MAIN", "ID_TAG_NO_USER_REFCOUNT", "mesh.id.override_library",
                       "BKE_library_foreach_ID_link(nullptr, &mesh.id", "IDWALK_READONLY",
                       "if (*data->id_pointer)", "BKE_main_new()", "BKE_collection_add(sandbox.get(), nullptr",
                       "BKE_id_new_nomain<Object>", "BKE_libblock_management_main_add(sandbox.get(), &first)",
                       "BKE_libblock_management_main_add(sandbox.get(), &second)",
                       "BKE_libblock_management_main_add(sandbox.get(), a.get())",
                       "BKE_libblock_management_main_add(sandbox.get(), b.get())",
                       "BKE_collection_object_add_notest(sandbox.get(), collection, a.get())",
                       "BKE_collection_object_add_notest(sandbox.get(), collection, b.get())",
                       "first.id.us != first_users + 1", "second.id.us != second_users + 1",
                       "a->id.us != a_users + 1", "b->id.us != b_users + 1",
                       "std::strcmp(a->id.name, b->id.name) == 0",
                       "sandbox->objects.is_empty()", "sandbox->meshes.is_empty()",
                       "isolated_main_fault_after=%d rollback=1 publish=0",
                       "isolated_main_link=2 isolated_main_rollback=1 publish=0"):
            self.assertIn(marker,main)
        for i in range(1,7):
            self.assertIn("fail_at("+str(i)+")",main)
        remove=main.split("void remove_object(",1)[1].split("void remove_mesh(",1)[0]
        self.assertLess(remove.index("BKE_collection_object_remove"),remove.index("BKE_libblock_management_main_remove"))
        self.assertLess(remove.index("BKE_libblock_management_main_remove"),remove.index("BKE_libblock_management_usercounts_clear"))
        rollback=main.split("void rollback()",1)[1].split("~MainRollback()",1)[0]
        self.assertLess(rollback.index("remove_object(b)"),rollback.index("remove_object(a)"))
        self.assertLess(rollback.index("remove_object(a)"),rollback.index("remove_mesh(second)"))
        self.assertLess(rollback.index("remove_mesh(second)"),rollback.index("remove_mesh(first)"))
        transfer=src.split("static bool mesh_separate_native_transfer_probe(",1)[1].split("/* SEP09H1:",1)[0]
        self.assertLess(transfer.index("mesh_separate_isolated_main_probe(*target_first, *target_second)"),
                        transfer.index("ledger.release_all_to_owner()"))
        kit=Path("doc/sculpt_extended/tests/full_bse_separate_corrected_probe.py").read_text()
        self.assertIn("--isolated-main",kit)
        self.assertIn("--main-fail-after",kit)
        self.assertIn("required_main_log",kit)
        compile(kit,"full_bse_separate_corrected_probe.py","exec")

    def test_separate_material_reference_rehearsal(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        probe=src.split("static bool mesh_separate_material_reference_probe(",1)[1].split("/* SEP10D3C:",1)[0]
        for marker in ("first.mat[i] != material", "main.materials", "ID_TAG_EXTRAUSER",
                       "ID_TAG_NO_USER_REFCOUNT", "IDWALK_READONLY", "w.part.mat[i]",
                       "walk.seen == expected", "w.users + factor * w.multiplicity",
                       "w.material->id.tag != w.tag",
                       "BKE_libblock_management_usercounts_set(&main, &first)",
                       "BKE_libblock_management_usercounts_set(&main, &second)",
                       "material_refs_fault_after=%d rollback=1 publish=0",
                       "material_refs=2 material_refs_rollback=1 publish=0"):
            self.assertIn(marker,probe)
        self.assertNotIn("BKE_libblock_management_main_add(",probe)
        self.assertLess(probe.index("usercounts_clear(&main, &second)"),probe.index("usercounts_clear(&main, &first)"))
        transfer=src.split("static bool mesh_separate_native_transfer_probe(",1)[1].split("/* SEP09H1:",1)[0]
        self.assertLess(transfer.index("mesh_separate_material_reference_probe(main, source,"),transfer.index("ledger.release_all_to_owner()"))
        kit=Path("doc/sculpt_extended/tests/full_bse_separate_corrected_probe.py").read_text()
        self.assertIn("--material-refs",kit)
        self.assertIn("--material-fail-after",kit)
        compile(kit,"full_bse_separate_corrected_probe.py","exec")

    def test_separate_object_material_and_face_identity_rehearsal(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        probe=src.split("static bool mesh_separate_object_material_probe(",1)[1].split("/* SEP10D4A:",1)[0]
        for marker in ("expected.emplace(id, mat).second", 'lookup<int>("material_index"',
                       "found->second != mat", "expected.erase(found)",
                       "check_mesh(first, true)", "check_mesh(second, false)",
                       "visit_bmesh(remaining", "retained.erase(found)",
                       "std::copy_n(source_object.mat, slots, child->mat)",
                       "std::copy_n(source_object.matbits, slots, child->matbits)",
                       "child->actcol = source_object.actcol",
                       "BKE_object_material_get(child.get(), i + 1)",
                       "w.material->id.us != w.users + factor * w.count",
                       "second.id.us != mesh_users + factor",
                       "BKE_libblock_management_usercounts_set(&main, child.get())",
                       "BKE_libblock_management_usercounts_clear(&main, &child)",
                       "object_material_fault=1 rollback=1 publish=0",
                       "face_materials=2 object_material_slots=1 rollback=1 publish=0"):
            self.assertIn(marker,probe)
        self.assertNotIn("BKE_libblock_management_main_add(",probe)
        transfer=src.split("static bool mesh_separate_native_transfer_probe(",1)[1].split("/* SEP09H1:",1)[0]
        self.assertLess(transfer.index("mesh_separate_object_material_probe(main, source_object,"),transfer.index("ledger.release_all_to_owner()"))
        kit=Path("doc/sculpt_extended/tests/full_bse_separate_corrected_probe.py").read_text()
        self.assertIn("--object-materials",kit)
        self.assertIn("--object-material-fault",kit)
        compile(kit,"full_bse_separate_corrected_probe.py","exec")

    def test_separate_stable_identity_geometry_owner_exchange(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        block=src.split("static void mesh_separate_exchange_geometry_owners(",1)[1].split("/* SEP10D2:",1)[0]
        swap=block.split("static bool mesh_separate_stable_identity_probe(",1)[0]
        for field in ("verts_num","edges_num","faces_num","corners_num","face_offset_indices",
                      "runtime->face_offsets_sharing_info","attribute_storage.runtime","vert_data",
                      "edge_data","face_data","corner_data","mselect","totselect","act_face",
                      "vertex_group_names","active_color_attribute","active_uv_map_attribute"):
            self.assertIn("swap(a."+field+", b."+field+")",swap)
        for field in ("id","runtime","mat","totcol","adt","key","texcomesh"):
            self.assertNotIn("swap(a."+field+",",swap)
        self.assertNotIn("BKE_lib_id_swap(",block)
        for marker in ("BKE_main_new()", "object->data = &original->id", "now.session_uid == old.session_uid",
                       "now.properties == old.properties", "original->runtime == original_runtime",
                       "candidate.runtime == candidate_runtime", "original->mat == material_slots",
                       "witness(*original) == incoming", "witness(candidate) == before",
                       "witness(*original) == before", "witness(candidate) == incoming",
                       "stable_identity_fault=1 rollback=1 publish=0",
                       "stable_identity=1 geometry_owner_exchange=1 rollback=1 publish=0"):
            self.assertIn(marker,block)
        transfer=src.split("static bool mesh_separate_native_transfer_probe(",1)[1].split("/* SEP09H1:",1)[0]
        self.assertLess(transfer.index("mesh_separate_stable_identity_probe(*target_first,"),transfer.index("ledger.release_all_to_owner()"))
        kit=Path("doc/sculpt_extended/tests/full_bse_separate_corrected_probe.py").read_text()
        self.assertIn("--stable-identity",kit)
        self.assertIn("--identity-fault",kit)
        compile(kit,"full_bse_separate_corrected_probe.py","exec")

    def test_separate_nonempty_identity_exchange_and_cache_rebuild(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        block=src.split("static bool mesh_separate_stable_identity_probe(",1)[1].split("/* SEP10D2:",1)[0]
        for marker in ("std::optional<Exchange> seed", "source_snapshot->corners_num <= candidate.corners_num",
                       "seed->apply()", "witness(*source_snapshot) == empty", "valid_triangle_cache",
                       "part.corner_tris()", "part.corner_tri_faces()", "face.contains(tri[0])",
                       "seed->rollback()", "witness(*source_snapshot) == full",
                       "nonempty_identity_exchange=1 isolated_triangulation_rebuild=3 rollback=1 publish=0"):
            self.assertIn(marker,block)
        self.assertEqual(block.count("valid_triangle_cache(*original)"),3)
        self.assertNotIn("candidate.tag_topology_changed()",block)
        self.assertNotIn("source_snapshot->tag_topology_changed()",block)
        self.assertLess(block.index("seed->apply()"),block.index("exchange.apply()"))
        self.assertLess(block.index("exchange.rollback()"),block.index("seed->rollback()"))
        self.assertIn("nonempty_identity ? &source_snapshot : nullptr",src)
        kit=Path("doc/sculpt_extended/tests/full_bse_separate_corrected_probe.py").read_text()
        self.assertIn("--nonempty-identity",kit)
        compile(kit,"full_bse_separate_corrected_probe.py","exec")

    def test_separate_cumulative_native_transaction_contract(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        block=src.split("static bool mesh_separate_cumulative_transaction_probe(",1)[1].split("/* SEP10C/D:",1)[0]
        for marker in ("BKE_main_new()", "BKE_modifier_new(eModifierType_Multires)",
                       "BLI_addtail(&ob.modifiers, md)", "mesh_separate_exchange_geometry_owners(*original, source_snapshot)",
                       "mesh_separate_exchange_geometry_owners(*original, first)",
                       "storage::exchange_separate_companion_payload(first_payload, *original_mod)",
                       "storage::exchange_separate_companion_payload(second_payload, *child_mod)",
                       "BKE_libblock_management_main_add(sandbox.get(), &second)",
                       "BKE_libblock_management_main_add(sandbox.get(), child.get())",
                       "original->runtime->edit_mesh = wrapper", "inspect_storage(*original_mod, *original, true)",
                       "inspect_storage(*child_mod, second, true)", "owners(first, first_payload) == first_before",
                       "owners(second, second_payload) == second_before", "cumulative_fault_after=%d rollback=1 publish=0",
                       "cumulative_transaction=7 stable_original=1 native_modifiers=2 editmesh_borrow=1 rollback=1 publish=0"):
            self.assertIn(marker,block)
        for i in range(1,8):
            self.assertIn("fail_at("+str(i)+")",block)
        self.assertIn("tx.park_edit(live_wrapper)", block)
        self.assertIn("parked_edit.swap(original.runtime->edit_mesh)", block)
        self.assertIn("live_mesh.runtime->edit_mesh == live_wrapper", block)
        self.assertIn("tx.old_edit_restored", block)
        self.assertLess(block.index("tx.park_edit(live_wrapper)"),
                        block.index("mesh_separate_exchange_geometry_owners(*original, first)"))
        rollback = block.split("void rollback(bool verify_cache = false)", 1)[1].split("~Transaction()", 1)[0]
        self.assertLess(rollback.index("mesh_separate_exchange_geometry_owners(original, first)"),
                        rollback.index("parked_edit.swap(original.runtime->edit_mesh)"))
        self.assertLess(rollback.index("parked_edit.swap(original.runtime->edit_mesh)"),
                        rollback.index("mesh_separate_exchange_geometry_owners(original, source)"))
        self.assertNotIn("BKE_editmesh_free_data(", block)
        self.assertLess(block.index("!old_graph_valid(first_payload) ||\n      fail_at(7)"),
                        block.index("if (!restored() || !tx.old_edit_restored || !tx.old_cache_restored"))
        self.assertLess(block.index("original.runtime->edit_mesh.reset()"),block.index("BKE_libblock_management_main_remove(&main, &child)"))
        self.assertLess(block.index("storage::exchange_separate_companion_payload(child_mod, second_payload)"),
                        block.index("mesh_separate_exchange_geometry_owners(original, first)"))
        self.assertNotIn("ledger.release_all_to_owner()",block)
        transfer=src.split("static bool mesh_separate_native_transfer_probe(",1)[1].split("/* SEP09H1:",1)[0]
        self.assertLess(transfer.index("mesh_separate_cumulative_transaction_probe(source_snapshot,"),transfer.index("ledger.release_all_to_owner()"))
        kit=Path("doc/sculpt_extended/tests/full_bse_separate_corrected_probe.py").read_text()
        self.assertIn("--cumulative",kit)
        self.assertIn("--cumulative-fail-after",kit)
        compile(kit,"full_bse_separate_corrected_probe.py","exec")

    def test_separate_cumulative_replaces_nonempty_modifier(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        block=src.split("static bool mesh_separate_cumulative_transaction_probe(",1)[1].split("/* SEP10C/D:",1)[0]
        for marker in ("storage::SeparateAllocationLedger old_ledger", "DisarmOld",
                       "copy_separate_private_full(*original_mod, live_payload, protected_pages, old_ledger)",
                       "BKE_modifiers_persistent_uid_init(ob, *md)",
                       "old_inventory.binding != bke::multires_owner::Binding::Matched",
                       "old_graph_valid(first_payload)", "owners(source_snapshot, *original_mod) == old_before",
                       "old_graph_valid(*original_mod)", "cumulative_old_payload=1 dual_ledger=1 rollback=1 publish=0"):
            self.assertIn(marker,block)
        self.assertLess(block.index("DisarmOld"),block.index("struct Transaction"))
        core=read("intern/multires_sculpt_layers.cc")
        clone=core.split("bool copy_separate_private_full(",1)[1].split("void copy_rc2_private_without_high(",1)[0]
        self.assertIn("SeparateCopyJournal journal{ledger, protected_pages, 0}",clone)
        self.assertIn("copy_impl(dst, src, false, false, false, {}, &journal)",clone)
        self.assertIn("separate_modifier_pair_provenance_valid(dst, empty, ledger)",clone)
        self.assertIn("forget_borrowed_separate_companions(dst)",clone)
        self.assertNotIn("release_all_to_owner()",clone)

    def test_separate_private_cache_retirement_and_material_invalidation(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        helper=src.split("struct SeparatePrivateCacheWitness",1)[1].split("static bool mesh_separate_cumulative_transaction_probe(",1)[0]
        for marker in ("!rt.mesh_eval", "!rt.subdiv_ccg", "!rt.batch_cache",
                       "!rt.corner_tris_cache.frozen", "mesh.corner_tris()", "mesh.corner_to_face_map()",
                       "mesh.vert_normals()", "mesh.face_normals()", "mesh.bounds_min_max()",
                       "mesh.material_indices_used()", "mesh.bvh_corner_tris()",
                       "BKE_mesh_runtime_clear_cache(&mesh)", "!rt.used_material_indices.is_cached()"):
            self.assertIn(marker,helper)
        block=src.split("static bool mesh_separate_cumulative_transaction_probe(",1)[1].split("/* SEP10C/D:",1)[0]
        self.assertIn("prepare_cache(source_snapshot, full_cache)",block)
        self.assertIn("prepare_cache(first, first_cache)",block)
        self.assertIn("prepare_cache(second, second_cache)",block)
        self.assertLess(block.index("mesh_separate_private_retire_cache(*original)"),
                        block.index("mesh_separate_exchange_geometry_owners(*original, first)"))
        self.assertIn("restored == expected_full",block)
        self.assertIn("observed_first == first_cache",block)
        self.assertIn("observed_second == second_cache",block)
        self.assertIn("live_wrapper.use_count() != live_wrapper_users",block)
        self.assertNotIn("mesh_separate_private_retire_cache(live_mesh)",block)
        runtime=read("intern/mesh_runtime.cc")
        clear=runtime.split("void BKE_mesh_runtime_clear_geometry(",1)[1].split("void Mesh::tag_edges_split()",1)[0]
        material=runtime.split("void Mesh::tag_material_index_changed()",1)[1].split("/*",1)[0]
        self.assertIn("used_material_indices.tag_dirty()",clear)
        self.assertIn("used_material_indices.tag_dirty()",material)

    def test_separate_integrated_campaign_and_memory_receipt(self):
        import runpy
        root = Path("doc/sculpt_extended/tests")
        kit = runpy.run_path(str(root / "run_full_bse_separate_native_campaign.py"))
        parse = kit["memory_receipt"]
        line = "[BSE_SEPARATE_MEMORY] baseline=100 peak=150 end=110"
        self.assertEqual(parse(line)["additional_peak_bytes"], 50)
        self.assertIsNone(parse(line + "\n" + line))
        self.assertIsNone(parse(line.replace("peak=150", "peak=99")))
        self.assertIsNone(parse(""))
        src = Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        block = src.split("static const char *mesh_separate_prepare_selected_probe(",1)[1]
        self.assertLess(block.index("BM_mesh_bm_to_me(nullptr, separated.get(), second.get(), &params)"),
                        block.index("separated.reset()"))
        self.assertLess(block.index("separated.reset()"),
                        block.index("MeshOwner first(BKE_mesh_copy_for_eval(*mesh)"))
        self.assertIn("MEM_reset_peak_memory()", block)
        for name in ("run_full_bse_separate_all.py", "full_bse_separate_sculpt_roundtrip.py",
                     "run_full_bse_separate_bootstrap.py", "full_bse_separate_seed_native.py"):
            script = root / name
            compile(script.read_text(), str(script), "exec")
        suite = (root / "run_full_bse_separate_all.py").read_text()
        self.assertIn('("ordinary", "numeric", "carry")', suite)
        self.assertIn('("edit-undo-retry", False)', suite)
        self.assertIn('("sculpt-roundtrip", False)', suite)
        self.assertIn('additional_peak_delta_bytes', suite)
        self.assertIn('args.ordinary_only', suite)
        bootstrap = (root / "run_full_bse_separate_bootstrap.py").read_text()
        self.assertIn('"--reference-free"', bootstrap)
        self.assertIn('"--ordinary-only"', bootstrap)
        self.assertIn('len(result.get("lanes", [])) == 5', bootstrap)
        seed = (root / "full_bse_separate_seed_native.py").read_text()
        self.assertIn("if not args.reference_free:", seed)
        self.assertIn('choices=range(2, 9), default=2', seed)
        self.assertIn("range(args.level)", seed)
        self.assertIn('receipt.get("level") == args.level', bootstrap)
        self.assertIn('receipt.get("ccg_samples") == 32 *', bootstrap)
        self.assertIn('"--level", str(args.level)', bootstrap)
        self.assertLessEqual(32 * ((1 << 7) + 1) ** 2, 1048576)

    def test_sep12g_native_api_compatibility(self):
        root = Path("source/blender/editors")
        bake = (root / "object/object_bake.cc").read_text()
        self.assertIn("MEM_new<MultiresBakeJob>(__func__)", bake)
        self.assertNotIn("MEM_new_zeroed<MultiresBakeJob>", bake)
        self.assertIn("ListBaseT<MultiresBakerJobData> data{};", bake)
        utils = (root / "mesh/editmesh_utils.cc").read_text()
        self.assertIn("ob->modifiers.is_single()", utils)
        self.assertNotIn("ob->modifiers.first->type", utils)
        self.assertIn("static_cast<const ModifierData *>(ob->modifiers.first)->type", utils)
        edit = (root / "mesh/editmesh_tools.cc").read_text()
        self.assertIn("const auto live_flush = live_wrapper->needs_flush_to_id;", edit)

    def test_separate_memory_benchmark_scope(self):
        import runpy
        path = Path("doc/sculpt_extended/tests/run_full_bse_separate_native_campaign.py")
        kit = runpy.run_path(str(path))
        marker = "Switching to fully guarded memory allocator."
        witness = kit["fully_guarded_memory_witness"]
        self.assertTrue(witness(marker + "\n"))
        self.assertFalse(witness(""))
        self.assertFalse(witness(marker + "\n" + marker))
        self.assertFalse(witness("prefix " + marker))
        source = path.read_text()
        self.assertIn('command.insert(1, "--debug-memory")', source)
        self.assertIn('steps = (None,) if args.memory_benchmark else (None, 1, 2, 3, 4, 5, 6, 7)', source)
        self.assertIn('not fully_guarded_memory_witness(log)', source)
        self.assertIn('scope="isolated_memory_success_only"', source)

    def test_sym01d_legacy_multires_mask_and_master_write_guards(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        validator=src.split("static bool symmetry_mask_storage_valid(",1)[1].split(
            "bool symmetrize_active_detail(",1)[0]
        self.assertIn("MEM_allocN_len(masks)",validator)
        self.assertIn("MEM_allocN_len(mask.data)",validator)
        self.assertIn("mask.level < 1 || mask.level > 13",validator)
        detail,base=src.split("bool symmetrize_active_detail(",1)[1].split(
            "bool symmetrize_multires_base(",1)
        for block in (detail,base):
            self.assertLess(block.index("compatible(*mmd, *mesh)"),
                            block.index("build_topological_mirror_map("))
            self.assertLess(block.index("symmetry_mask_storage_valid(masks, mesh->corners_num)"),
                            block.index("mask_at ="))
            self.assertLess(block.index("before_layer_payload_write()"),
                            block.index("std::swap(stage"))
        self.assertLess(base.index("before_displacement_write()"),
                        base.index("CustomData_get_layer_for_write("))
        self.assertIn("if(!cage_changed && respect_mask && masks",base)
        self.assertGreaterEqual(base.count("staged[k * size_t(grids) + size_t(g)]"), 3)
        ops=Path("source/blender/editors/sculpt_paint/mesh/sculpt_ops.cc").read_text()
        sym=ops.split("static bool sculpt_symmetrize_has_multires_payload(",1)[1].split(
            "static void SCULPT_OT_symmetrize(",1)[0]
        self.assertIn("mmd.totlvl > 0 || !mmd.sculpt_layers.is_empty()",sym)
        self.assertLess(sym.index("if (!ED_undo_stack_get())"),sym.index("undo::push_begin("))
        self.assertLess(sym.index("if (sculpt_symmetrize_has_multires_payload(ob))"),
                        sym.index("BKE_mesh_mirror_apply_mirror_on_axis("))

    def test_sym01_final_legacy_owner_and_numeric_admission(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        owner=src.split("static bool symmetry_legacy_ownership_valid(",1)[1].split(
            "static bool symmetry_legacy_mask_values_valid(",1)[0]
        self.assertIn("CustomData_external_test",owner)
        self.assertIn("separate_collect_owned_pages(mesh, mmd, census, true)",owner)
        self.assertIn("catch (...)",owner)
        mask=src.split("static bool symmetry_legacy_mask_values_valid(",1)[1].split(
            "static bool symmetry_tangent_frame_valid(",1)[0]
        self.assertIn("std::isfinite(mask.data[sample])",mask)
        detail,base=src.split("bool symmetrize_active_detail(",1)[1].split(
            "bool symmetrize_multires_base(",1)
        for block in (detail,base):
            self.assertLess(block.index("symmetry_legacy_ownership_valid(*mesh, *mmd)"),
                            block.index("build_topological_mirror_map("))
            self.assertLess(block.index("symmetry_mask_storage_valid(masks, mesh->corners_num)"),
                            block.index("symmetry_legacy_mask_values_valid(masks, mesh->corners_num)"))
            self.assertLess(block.index("symmetry_legacy_mask_values_valid(masks, mesh->corners_num)"),
                            block.index("mask_at ="))
        self.assertIn("(!masks && point_masks[i] > 0)",detail)
        layers=Path("source/blender/blenkernel/intern/multires_sculpt_layers.cc").read_text()
        census=layers.split("static bool separate_collect_owned_pages(",1)[1].split(
            "bool separate_source_ownership_valid(",1)[0]
        self.assertIn("const bool permit_legacy_absent = false",census)
        self.assertIn("Binding::LegacyAbsent",census)
        self.assertIn("inventory.rejected || !binding_ok",census)

    def test_sym01d7c_full_high_support_is_bounded_and_fail_closed(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        block=src.split('const char *support_probe=std::getenv("BLENDER_MULTIRES_SYMMETRY_CORRECTION_SUPPORT");',1)[1].split(
            "subdiv::Settings settings;",1)[0]
        self.assertIn("seeds(raw_keys.begin(),raw_keys.end())",block)
        self.assertIn("if (!page.disps) continue",block)
        self.assertIn("if (!finite(value))",block)
        self.assertIn("high_only+=seeds.insert(key).second",block)
        self.assertIn("plan_symmetry_support(source_keys,mmd.totlvl,512,mirror,support)",block)
        self.assertLess(block.index("if (support.boundary_keys)"),block.index("raw_keys.swap(support.keys)"))
        self.assertIn("master_stores=0 authority=0",block)

    def test_sym01d7c2_sparse_hypothetical_writer_and_null_restore(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        self.assertIn("sparse_trial && count==0 && !selected->disps[g].disps",src)
        self.assertIn("g,int(key.second),a,response,true",src)
        self.assertIn("else std::memset(page,0,page_bytes)",src)
        self.assertIn("bool(target.disps[page.grid].disps)!=bool(page.original)",src)
        self.assertIn("null_restored=1 master_stores=%d authority=0",src)
        evaluator=Path("source/blender/blenkernel/intern/subdiv_displacement_multires.cc").read_text()
        self.assertIn("!allow_implicit_interior || count!=1",evaluator)
        self.assertIn("x>=side-1 || y>=side-1",evaluator)

    def test_sym01d7d2_boundary_coupled_low_trial_is_detached(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        block=src.split("static bool symmetry_boundary_numeric_probe(",1)[1].split(
            "static bool symmetry_boundary_closure_probe(",1)[0]
        self.assertIn("response::native_marginal",block)
        self.assertIn("response::mirror_response_target",block)
        self.assertIn("w->second.protect",block)
        self.assertIn("for (int g : faces[face])",block)
        self.assertIn("it==rows.end() || matrix.size()>=384",block)
        self.assertIn("row.changed ? double(row.target[a])-baseline[a] : 0.0",block)
        self.assertIn("solve::propose_coupled_low(matrix,rhs,delta)",block)
        self.assertIn("covered_changed.size()!=changed",block)
        self.assertIn("response::exact(actual.final,row.target)",block)
        self.assertIn("for (Slot slot=0;slot<extent;++slot)",block)
        self.assertIn("result=LOW_TRIAL_EXACT",block)
        self.assertNotIn("exchange_unchecked",block)
        self.assertNotIn("before_layer_payload_write",block)

    def test_sym01d7d3b_seam_high_first_rebind_and_residual(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        block=src.split("static bool symmetry_boundary_numeric_probe(",1)[1].split(
            "static bool symmetry_boundary_closure_probe(",1)[0]
        self.assertIn("BLENDER_MULTIRES_SYMMETRY_BOUNDARY_HIGH",block)
        self.assertIn("systems.push_back({writers",block)
        self.assertIn("high.pages.push_back({g,mmd.sculpt_corner_ids[g],old.disps,page})",block)
        self.assertIn("std::memcmp(term.high,old.disps[term.sample]",block)
        self.assertIn("std::memcpy(term.high,next.disps[term.sample]",block)
        self.assertLess(block.index("use_high=true;"),block.index("read(*eval,slot,actual)",block.index("use_high=true;")))
        self.assertIn("original[k]-sum[k]",block)
        self.assertIn("max_low_delta>max_high_delta",block)
        self.assertIn("compare(nullptr)",block)
        self.assertIn("compare(&other)",block)
        self.assertIn("result=HIGH_FIRST_EXACT",block)
        self.assertNotIn("exchange_unchecked",block)

    def test_sym01d7d_boundary_closure_uses_native_stages_and_refuses_stores(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        block=src.split("static bool symmetry_boundary_closure_probe(",1)[1].split(
            "static bool symmetry_correction_prepare(",1)[0]
        self.assertIn("BKE_subdiv_ccg_canonical_seam_group_perf06",block)
        self.assertIn("Plan::forward_closure(extent,next,lookup)",block)
        self.assertIn("reverse.reverse_stage_local(stage,lookup)",block)
        self.assertIn("next==slots",block)
        self.assertIn("displacement_raw_read_slots_rc2",block)
        self.assertIn("!slots.count(readers[k])",block)
        self.assertIn("replay.replay(query",block)
        self.assertIn("std::memcmp(&p[a],&q[a],sizeof(float))",block)
        self.assertIn("master_stores=0 authority=0",block)
        self.assertNotIn("exchange_unchecked",block)
        self.assertIn('return fail("Correction symmetry support: shared boundary solver required")',src)

    def test_sym01_corrected_native_receipts_fail_closed(self):
        import sys
        sys.path.insert(0, str(Path("doc/sculpt_extended/tests").resolve()))
        try:
            from run_full_bse_sym01_corrected_native import validate, SEED, SPARSE_SEED, PLAN, ORIGINAL_PLAN, ORIGINAL_FORWARD
            private="[BSE_SYMMETRY_PRIVATE_EXCHANGE] result=RESTORED faults=3 pages=2 forward_exact=1 reverse_exact=1 normals_exact=1 master_stores=0 authority=0"
            original="[BSE_SYMMETRY_ORIGINAL_EXCHANGE] result=RESTORED faults=3 pages=2 forward_exact=1 reverse_exact=1 normals_exact=1 original_slots_restored=1 master_stores=1 live_commit=0 authority=0"
            reader="[BSE_SYMMETRY_LIVE_READER] result=UNCHANGED generation=7 bindings=1 overlap=0 retired=0 master_stores=0 authority=0"
            restored="[BSE_SYMMETRY_RESTORE_BYTES] result=EXACT bytes=640 pages=2 axis=1 low=1 original=0 authority=0"
            lifetime="[BSE_SYMMETRY_CAPTURE_LIFETIME] result=RETIRED captures=4 distinct=8 readers=4 ccg=4 authority=0"
            epochs="[BSE_SYMMETRY_CHANNEL_EPOCHS] result=UNCHANGED protected=7 layer_revoked=0 original=0 authority=0"
            original_epochs=epochs.replace("layer_revoked=0 original=0","layer_revoked=1 original=1")
            view="[BSE_SYMMETRY_VIEW_WITNESS] result=UNCHANGED ccg=11 partition=12 owner=13 view=14 pending=0 authority=0"
            master="[BSE_SYMMETRY_MASTER_BYTES] result=EXACT bytes=4096 original=0 authority=0"
            original_master=master.replace("original=0","original=1")
            pending="[BSE_SYMMETRY_PENDING_CONTROL] result=REFUSED synthetic=1 master_stores=0 authority=0"
            self.assertTrue(validate("pending",[SEED,pending,"Error: Symmetry exchange: synthetic pending control refused"])["synthetic_pending"])
            with self.assertRaises(RuntimeError):
                validate("pending",[SEED,pending,pending,"Error: Symmetry exchange: synthetic pending control refused"])
            with self.assertRaises(RuntimeError):
                validate("pending",[SEED,pending,view,"Error: Symmetry exchange: synthetic pending control refused"])
            self.assertEqual(validate("private",[SEED,private,reader,restored,lifetime,epochs,view,master,PLAN])["restore_bytes"],640)
            for bad in ([SEED,private,reader,restored,lifetime,epochs,view,master],
                        [SEED,private,reader,restored,lifetime,epochs,view,master,PLAN,PLAN],
                        [SEED,private,reader,restored,lifetime,epochs,view,master,PLAN.replace("exchanges=6","exchanges=5")]):
                with self.assertRaises(RuntimeError):
                    validate("private",bad)
            for unwanted in (PLAN,PLAN.replace("exchanges=6","exchanges=5")):
                with self.assertRaises(RuntimeError):
                    validate("refused",[SEED,unwanted,"Error: Symmetry exchange: native diagnostic gate required"])
            for bad in ([SEED,private,reader,restored,PLAN], [SEED,private,reader,restored,lifetime,lifetime,epochs,view,master,PLAN],
                        [SEED,private,reader,restored,lifetime.replace("distinct=8","distinct=7"),epochs,view,master,PLAN],
                        [SEED,private,reader,restored,lifetime.replace("ccg=4","ccg=3"),epochs,view,master,PLAN]):
                with self.assertRaises(RuntimeError):
                    validate("private",bad)
            with self.assertRaises(RuntimeError):
                validate("refused",[SEED,"Error: Symmetry exchange: native diagnostic gate required",lifetime])
            for bad in ([SEED,private,reader,lifetime,epochs,view,master,PLAN], [SEED,private,reader,restored,restored,lifetime,epochs,view,master,PLAN],
                        [SEED,private,reader,restored.replace("pages=2","pages=1"),lifetime,epochs,view,master,PLAN],
                        [SEED,private,reader,restored.replace("bytes=640","bytes=0"),lifetime,epochs,view,master,PLAN],
                        [SEED,private,reader,restored.replace("original=0","original=1"),lifetime,epochs,view,master,PLAN]):
                with self.assertRaises(RuntimeError):
                    validate("private",bad)
            for bad in ([SEED,private,reader,restored,lifetime,PLAN],
                        [SEED,private,reader,restored,lifetime,epochs,epochs,view,master,PLAN],
                        [SEED,private,reader,restored,lifetime,original_epochs,view,master,PLAN],
                        [SEED,private,reader,restored,lifetime,epochs.replace("protected=7","protected=6"),view,master,PLAN]):
                with self.assertRaises(RuntimeError):
                    validate("private",bad)
            with self.assertRaises(RuntimeError):
                validate("refused",[SEED,"Error: Symmetry exchange: native diagnostic gate required",epochs])
            for bad in ([SEED,private,reader,restored,lifetime,epochs,PLAN],
                        [SEED,private,reader,restored,lifetime,epochs,view,view,master,PLAN],
                        [SEED,private,reader,restored,lifetime,epochs,view.replace("partition=12","partition=0"),master,PLAN]):
                with self.assertRaises(RuntimeError):
                    validate("private",bad)
            for bad in ([SEED,private,reader,restored,lifetime,epochs,view,PLAN],
                        [SEED,private,reader,restored,lifetime,epochs,view,master,master,PLAN],
                        [SEED,private,reader,restored,lifetime,epochs,view,original_master,PLAN],
                        [SEED,private,reader,restored,lifetime,epochs,view,master.replace("bytes=4096","bytes=0"),PLAN]):
                with self.assertRaises(RuntimeError):
                    validate("private",bad)
            with self.assertRaises(RuntimeError):
                validate("refused",[SEED,"Error: Symmetry exchange: native diagnostic gate required",master])
            sparse="[BSE_SYMMETRY_SPARSE_EXCHANGE] result=RESTORED implicit=1 null_restored=1 master_stores=0 authority=0"
            self.assertEqual(validate("sparse",[SPARSE_SEED,private,reader,sparse,restored,lifetime,epochs,view,master,PLAN])["implicit_pages"],1)
            with self.assertRaises(RuntimeError):
                validate("sparse",[SPARSE_SEED,private,reader])
            original_evidence=[SEED,ORIGINAL_FORWARD,original,reader.replace("master_stores=0","master_stores=1"),restored.replace("original=0","original=1"),lifetime,original_epochs,view,original_master]
            self.assertEqual(validate("original",original_evidence+[ORIGINAL_PLAN])["master_stores"],1)
            for bad_forward in (
                [x for x in original_evidence if x != ORIGINAL_FORWARD] + [ORIGINAL_PLAN],
                original_evidence + [ORIGINAL_FORWARD, ORIGINAL_PLAN],
                [x for x in original_evidence if x != ORIGINAL_FORWARD] + [ORIGINAL_PLAN, ORIGINAL_FORWARD],
            ):
                with self.assertRaises(RuntimeError):
                    validate("original", bad_forward)
            with self.assertRaises(RuntimeError):
                validate("private",[SEED,private,reader,restored,lifetime,epochs,view,master,PLAN,ORIGINAL_FORWARD])
            for bad in (original_evidence,original_evidence+[PLAN],
                        original_evidence+[ORIGINAL_PLAN,ORIGINAL_PLAN],
                        original_evidence+[ORIGINAL_PLAN.replace("verify_false=1","verify_false=0")],
                        original_evidence+[ORIGINAL_PLAN.replace("alloc_exception=1","alloc_exception=0")],
                        original_evidence+[ORIGINAL_PLAN.replace("live_commit=0","live_commit=1")]):
                with self.assertRaises(RuntimeError):
                    validate("original",bad)
            with self.assertRaises(RuntimeError):
                validate("private",[SEED,private,reader,restored,lifetime,epochs,view,master,ORIGINAL_PLAN])
            for bad in ([SEED,private], [SEED,private,private,reader],
                        [SEED,private.replace("pages=2","pages=0"),reader],
                        [SEED,private,reader,original]):
                with self.assertRaises(RuntimeError):
                    validate("private",bad)
            self.assertTrue(validate("refused",[SEED,"Error: Symmetry exchange: native diagnostic gate required"])["expected_refusal"])
            with self.assertRaises(RuntimeError):
                validate("refused",[SEED,"Error: Symmetry exchange: native diagnostic gate required",restored])
            with self.assertRaises(RuntimeError):
                validate("refused",[SEED,private,reader])
            support="[BSE_SYMMETRY_SUPPORT] result=PLANNED materialized=40 nonzero_high=2 additional_high=1 keys=6 boundary=0 master_stores=0 authority=0"
            self.assertEqual(validate("support",[SEED,support,private,reader,restored,lifetime,epochs,view,master,PLAN])["keys"],6)
            boundary=support.replace("boundary=0","boundary=2")
            closure="[BSE_SYMMETRY_BOUNDARY_CLOSURE] result=BASELINE_EXACT seeds=2 closure=16 raw=16 visits=32 rounds=2 master_stores=0 authority=0"
            refusal="Error: Correction symmetry support: shared boundary solver required"
            self.assertEqual(validate("boundary",[SEED,boundary,closure,refusal])["closure"],16)
            numeric="[BSE_SYMMETRY_BOUNDARY_NUMERIC] result=LOW_TRIAL_EXACT changed_raw=2 changed_ccg=2 writers=2 equations=6 shared=2 protected=2 terms=3 master_stores=0 authority=0"
            high="[BSE_SYMMETRY_BOUNDARY_HIGH] result=HIGH_FIRST_EXACT writers=2 pages=1 axis=1 isolated=1 max_high_delta=0.01 max_low_delta=1e-8 master_stores=0 authority=0"
            evidence=[SEED,boundary,closure,numeric,refusal]
            self.assertEqual(validate("seam_low",evidence)["shared"],2)
            self.assertEqual(validate("seam_high",evidence+[high])["high_pages"],1)
            for bad in (evidence, evidence+[high,high], evidence+[high.replace("isolated=1","isolated=0")],
                        evidence+[high.replace("max_low_delta=1e-8","max_low_delta=0.02")],
                        evidence+[high.replace("max_high_delta=0.01","max_high_delta=nan")]):
                with self.assertRaises(RuntimeError):
                    validate("seam_high",bad)
            with self.assertRaises(RuntimeError):
                validate("boundary",evidence)
            for bad in ([SEED,boundary,refusal], [SEED,boundary,closure,private,refusal],
                        [SEED,boundary,closure.replace("seeds=2","seeds=1"),refusal]):
                with self.assertRaises(RuntimeError):
                    validate("boundary",bad)
        finally:
            sys.path.pop(0)

    def test_sym01d7b_original_rehearsal_is_disposable_and_reversible(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        block=src.split("static bool symmetry_private_exchange_rehearsal(",1)[1].split(
            "bool symmetry_correction_preflight(",1)[0]
        self.assertIn("MultiresSculptLayer &target=live ? *live : slots.layer",block)
        self.assertIn("!now.matching.empty()",block)
        self.assertIn("now.bindings!=1",block)
        self.assertIn("symmetry_exchange_ownership_valid(candidate,mesh,mmd)",block)
        self.assertIn("live_surface_unchanged()",block)
        self.assertIn("BSE_SYMMETRY_ORIGINAL_RESTORE_FATAL",block)
        self.assertIn("std::abort()",block)
        self.assertIn("target.disps[page.grid].disps!=page.original",block)
        self.assertIn("target.axis_stage!=original.axis_stage",block)
        self.assertIn("target.residual_stage!=original.residual_stage",block)
        self.assertIn("before_layer_payload_write()",block)
        self.assertIn("original_slots_restored=1 master_stores=1 live_commit=0 authority=0",block)
        core=Path("source/blender/blenkernel/intern/multires.cc").read_text()
        gate=core.split("bool multires_symmetry_private_exchange_probe(",1)[1].split(
            "static bool multires_flush_visibility_for_extract_impl(",1)[0]
        self.assertIn("!G.background",gate)
        self.assertIn("SYM01_CORRECTED_DISPOSABLE",gate)
        self.assertIn("!before.matching.empty()",gate)
        self.assertIn("symmetry_correction_original_rehearsal(",gate)
        self.assertNotIn("DEG_id_tag_update(",gate)

    def test_sym01_candidate_ownership_partition(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        block=src.split("static bool symmetry_exchange_ownership_valid(",1)[1].split(
            "static bool symmetry_private_exchange_rehearsal(",1)[0]
        for marker in ("corrected_identity_storage_valid(mmd,mesh)",
                       "separate_source_ownership_valid(mesh,mmd,&census)",
                       "census.add(candidate.high.directory)", "census.add(candidate.high.axis)",
                       "census.add(candidate.terms.data)", "census.add(page.replacement)",
                       "replacements.emplace(page.grid,&page).second",
                       "old.hidden!=next.hidden", "next.disps!=old.disps",
                       "next.disps!=it->second->replacement"):
            self.assertIn(marker,block)
        exchange=src.split("static bool symmetry_private_exchange_rehearsal(",1)[1].split(
            "bool symmetry_correction_preflight(",1)[0]
        self.assertLess(exchange.index("symmetry_exchange_ownership_valid(candidate,mesh,mmd)"),
                        exchange.index("capture(original,baseline)"))
        self.assertNotIn("MEM_SAFE_DELETE",block)

    def test_multires_callback_identity_comparison_has_explicit_type(self):
        src=read("intern/subdiv_displacement_multires.cc")
        import re
        self.assertNotRegex(src,r"->eval_displacement\s*(?:!=|==)\s*eval_displacement\b")
        self.assertIn("static_cast<decltype(binding->eval_displacement)>(eval_displacement)",src)

    def test_sym01_rebuild_receipts_fail_closed(self):
        import sys
        sys.path.insert(0,str(Path("doc/sculpt_extended/tests").resolve()))
        try:
            from run_full_bse_sym01_corrected_native import validate, SEED, PLAN
            def exchange(reader,ccg,partition):
                return [
                    "[BSE_SYMMETRY_PRIVATE_EXCHANGE] result=RESTORED faults=3 pages=2 forward_exact=1 reverse_exact=1 normals_exact=1 master_stores=0 authority=0",
                    f"[BSE_SYMMETRY_LIVE_READER] result=UNCHANGED generation={reader} bindings=1 overlap=0 retired=0 master_stores=0 authority=0",
                    "[BSE_SYMMETRY_RESTORE_BYTES] result=EXACT bytes=640 pages=2 axis=1 low=1 original=0 authority=0",
                    "[BSE_SYMMETRY_CAPTURE_LIFETIME] result=RETIRED captures=4 distinct=8 readers=4 ccg=4 authority=0",
                    "[BSE_SYMMETRY_CHANNEL_EPOCHS] result=UNCHANGED protected=7 layer_revoked=0 original=0 authority=0",
                    f"[BSE_SYMMETRY_VIEW_WITNESS] result=UNCHANGED ccg={ccg} partition={partition} owner=3 view=4 pending=0 authority=0",
                    "[BSE_SYMMETRY_MASTER_BYTES] result=EXACT bytes=4096 original=0 authority=0",PLAN]
            begin="[BSE_SYMMETRY_REBUILD] phase=BEGIN"
            enter="[BSE_SYMMETRY_REBUILD] phase=REENTERED"
            end="[BSE_SYMMETRY_REBUILD] phase=END"
            ccg_retire="[AUDIT12_CCG_LIFETIME] phase=RETIRE generation=11"
            reader_retire="[BSE_SYMMETRY_READER_RETIRE] generation=7 absent=1 complete=1 authority=0"
            surface="[BSE_SYMMETRY_REBUILD_SURFACE] samples=100 positions=0123456789abcdef normals=fedcba9876543210 original=0 authority=0"
            prefix=[SEED]+exchange(7,11,12)+[surface,begin]
            suffix=[enter]+exchange(17,21,22)+[surface,end]
            self.assertTrue(validate("rebuild",prefix+[ccg_retire,reader_retire]+suffix)["old_reader_retired"])
            for bad in (prefix+[reader_retire]+suffix, prefix+[ccg_retire]+suffix,
                        prefix+[reader_retire,ccg_retire]+suffix,
                        prefix+[ccg_retire,reader_retire.replace("complete=1","complete=0")]+suffix,
                        prefix+[ccg_retire,reader_retire,enter]+exchange(7,21,22)+[surface,end],
                        prefix+[ccg_retire,reader_retire,enter]+exchange(17,21,12)+[surface,end],
                        prefix+[ccg_retire,reader_retire]+[x.replace("samples=100","samples=101") for x in suffix],
                        prefix+[ccg_retire,reader_retire]+[x.replace("normals=fedcba9876543210","normals=0000000000000000") for x in suffix],
                        prefix+[ccg_retire,reader_retire]+[x.replace("positions=0123456789abcdef","positions=0000000000000000") for x in suffix],
                        prefix+[ccg_retire,reader_retire]+[x for x in suffix if x!=surface],
                        prefix+[ccg_retire,reader_retire,surface]+suffix,
                        prefix+[ccg_retire,reader_retire]+suffix+["[BSE_SYMMETRY_ORIGINAL_RESTORE_FATAL] authority=0"]):
                with self.assertRaises(RuntimeError):
                    validate("rebuild",bad)
            from run_full_bse_sym01_corrected_native import ORIGINAL_PLAN, ORIGINAL_FORWARD
            def original_line(line):
                if line == PLAN:
                    return ORIGINAL_PLAN
                if line.startswith("[BSE_SYMMETRY_PRIVATE_EXCHANGE]"):
                    return line.replace("PRIVATE_EXCHANGE","ORIGINAL_EXCHANGE").replace(
                        "master_stores=0","original_slots_restored=1 master_stores=1 live_commit=0")
                return line.replace("original=0","original=1").replace(
                    "master_stores=0","master_stores=1").replace("layer_revoked=0","layer_revoked=1")
            original=[]
            for x in prefix+[ccg_retire,reader_retire]+suffix:
                if x == PLAN:
                    original.append(ORIGINAL_FORWARD)
                original.append(original_line(x))
            result=validate("original_rebuild",original)
            self.assertEqual(result["route"],"original")
            self.assertTrue(result["ccg_surface_fingerprint_equal"])
            self.assertFalse(result["publication_certified"])
            for phase,bad in (("rebuild",original),("original_rebuild",prefix+[ccg_retire,reader_retire]+suffix),
                              ("original_rebuild",[x.replace("original=1","original=0")
                                  if x.startswith("[BSE_SYMMETRY_REBUILD_SURFACE]") else x for x in original]),
                              ("private",[SEED]+exchange(7,11,12)+[surface])):
                with self.assertRaises(RuntimeError):
                    validate(phase,bad)
        finally:
            sys.path.pop(0)
        src=read("intern/subdiv_displacement_multires.cc")
        free=src.split("static void free_displacement(",1)[1].split("static int count_num_ptex_faces(",1)[0]
        self.assertLess(free.index("MEM_delete(data)"),free.index("BSE_SYMMETRY_READER_RETIRE"))
        self.assertIn("receipt.valid && !receipt.self",free)
        core=read("intern/multires.cc")
        gate=core.split("bool multires_symmetry_private_exchange_probe(",1)[1].split(
            "static bool multires_flush_visibility_for_extract_impl(",1)[0]
        self.assertLess(gate.index("if (!restored_boundary())"),gate.index("fingerprint(ccg->positions"))
        self.assertIn("fingerprint(ccg->normals",gate)
        self.assertIn("std::isfinite(component)",gate)
        self.assertIn("BLENDER_MULTIRES_SYMMETRY_REBUILD_PROBE",gate)

    def test_sym01_detached_channel_plan_and_count_admission(self):
        src=read("intern/multires_detail_symmetry_preview.hh")
        block=src.split("static bool symmetry_private_exchange_rehearsal(",1)[1].split(
            "bool symmetry_correction_preflight(",1)[0]
        self.assertIn("exchange.ready_for(target, expected_axis_count, expected_low_count)",block)
        native = read("intern/multires_native_layer_exchange.hh")
        self.assertIn("layer.axis_stage_num == installed_axis",native)
        self.assertIn("layer.residual_stage_num == installed_low",native)
        self.assertIn("bool(layer.axis_stage) == bool(installed_axis)",native)
        self.assertIn("bool(layer.residual_stage) == bool(installed_low)",native)
        private=block.split("/* D7E preparation:",1)[1].split(
            'std::printf("[BSE_SYMMETRY_CHANNEL_EPOCHS]',1)[0]
        self.assertIn("if (live)",private)
        self.assertIn("stale.publish(local_epoch,wrong",private)
        self.assertIn("pair<3",private)
        paired_call = private.index("verify_and_restore(")
        self.assertLess(private.index("restored_revision.notify(writes)"), paired_call)
        self.assertLess(private.index("reverse_plan.seal("), paired_call)
        restored_check=private.index("if (!restore_verified())",paired_call)
        final_check=private.index("if (local_revisions.exhausted",restored_check)
        final_condition=private[final_check:private.index("return false;",final_check)]
        self.assertIn("local_revisions.channel!=restored_revision.channel",final_condition)
        self.assertIn("result != expected_result",final_condition)
        self.assertIn("fault_exercised != (pair != 0)",final_condition)
        self.assertIn("!disjoint()",final_condition)
        self.assertIn("observe_channels()!=admitted_channels",final_condition)
        self.assertIn("PairedExchangeResult::Unsafe) fatal_plan();",private)
        self.assertIn("throw std::bad_alloc()",private)
        pair = read("BKE_multires_transaction.hh").split("PairedExchangeResult verify_and_restore(",1)[1]
        self.assertLess(pair.index("reverse.prepare_next("),pair.index("forward.publish("))
        self.assertLess(pair.index("catch (...)"),pair.index("reverse.publish("))
        self.assertIn("revisions.channel != restored.channel",pair)
        self.assertIn("BSE_SYMMETRY_PRIVATE_PLAN",private)
        self.assertIn("BSE_SYMMETRY_ORIGINAL_PLAN",private)

    def test_stable01_rebuilt_exchange_resolves_sparse_corner_ids(self):
        core = read("intern/multires.cc")
        proposal = core.split("struct RC2OwnedCarryProposal {", 1)[1].split(
            "static const char *multires_rc2_second_stroke_trial_impl(", 1)[0]
        self.assertIn("std::adjacent_find(pages_by_corner", proposal)
        self.assertIn("std::lower_bound(pages_by_corner", proposal)
        self.assertIn("mmd.sculpt_corner_ids[page->grid] != page->corner", proposal)
        self.assertNotIn("Grid **>", proposal.split("bool prepare_page_index()", 1)[0])
        prepare = core.split("using PageSwap=RC2OriginalExchange::PageSwap;", 1)[1]
        self.assertLess(prepare.index("proposal.prepare_page_index()"),
                        prepare.index("pages.add("))
        self.assertIn("proposal->resolve_grid_slot(key, *next_mmd, *next_layer)", core)
        self.assertIn("proposal->resolve_grid_slot(key, *current_mmd, *current_layer)", core)

    def test_sym01_corrected_bake_refuses_unqualified_levels_and_binds_before_init(self):
        bake = Path("source/blender/render/intern/multires_bake.cc").read_text()
        gate = bake.split("bool RE_multires_bake_source_supported(", 1)[1].split(
            "namespace render {", 1)[0]
        self.assertIn("!bke::multires_layers::correction_stage_present(mmd)", gate)
        for token in ("G.background", "BLI_thread_is_main()", "mmd.lvl==0",
                      "BLENDER_MULTIRES_BAKE_CORRECTED_L0_R05",
                      "!mmd.sculpt_displacement_enabled", "!mmd.sculpt_shrinkwrap_enabled"):
            self.assertIn(token, gate)
        create = bake.split("static subdiv::Subdiv *create_subdiv(", 1)[1].split(
            "static std::unique_ptr<SubdivCCG> create_subdiv_ccg(", 1)[0]
        self.assertLess(create.index("displacement_attach_from_multires("),
                        create.index("displacement_bind_staged_corrections("))
        self.assertLess(create.index("displacement_bind_staged_corrections("),
                        create.index("if (defer_evaluation)"))
        self.assertLess(create.index("displacement_bind_staged_corrections("),
                        create.index("eval_begin_from_mesh("))
        passes = bake.split("static bool bake_passes_impl(", 1)[1]
        self.assertLess(passes.index("RE_multires_bake_source_supported("),
                        passes.index("create_subdiv_ccg("))
        self.assertIn("prepare_only && bke::multires_layers::correction_stage_present", passes)
        editor = Path("source/blender/editors/object/object_bake.cc").read_text()
        capture = editor.split("static bool multiresbake_capture_source(", 1)[1].split(
            "static wmOperatorStatus multiresbake_image_exec_locked(", 1)[0]
        self.assertIn("RE_multires_bake_source_supported(mmd)", capture)
        self.assertIn("RE_multires_bake_source_supported(r_frame ? r_frame->modifier : mmd)", capture)

    def test_sym01_gpu_queue_revokes_before_actual_retirement(self):
        census = read("BKE_multires_reader_census_stable01.hh")
        queued = census.split("bool defer_retirement(", 1)[1].split(
            "void retire(", 1)[0]
        self.assertIn("it->second.deferred=true", queued)
        self.assertIn("it->second.complete=false", queued)
        self.assertNotIn("readers_.erase", queued)
        self.assertIn("it->second.deferred || d.retiring", census)
        core = read("intern/subdiv.cc").split("void free(Subdiv *subdiv)", 1)[1]
        self.assertLess(core.index("displacement_defer_gpu_retirement(*subdiv)"),
                        core.index("BKE_subsurf_modifier_free_gpu_cache_cb(subdiv)"))
        disp = read("intern/subdiv_displacement_multires.cc")
        helper = disp.split("void displacement_defer_gpu_retirement(", 1)[1].split(
            "static void free_displacement(", 1)[0]
        self.assertIn("displacement_lock_multires_fixture_read()", helper)
        self.assertIn("defer_retirement(data.reader_generation)", helper)
        self.assertNotIn("MEM_delete", helper)
        draw = Path("source/blender/draw/intern/draw_cache_impl_subdivision.cc").read_text()
        drain = draw.split("void DRW_cache_free_old_subdiv()", 1)[1]
        self.assertLess(drain.index("OPENSUBDIV_EVALUATOR_CPU"),
                        drain.index("bke::subdiv::free(subdiv)"))

    def test_sym01_reader_retirement_blocks_publication_until_destruction(self):
        source=read("intern/subdiv_displacement_multires.cc")
        free=source.split("static void free_displacement(",1)[1].split(
            "static int count_num_ptex_faces(",1)[0]
        self.assertIn("retire(generation, [&]() noexcept { MEM_delete(data); })",free)
        self.assertNotIn(".remove(generation)",free)
        self.assertLess(free.index(".retire(generation"),free.index("BSE_SYMMETRY_READER_RETIRE"))
        census=read("BKE_multires_reader_census_stable01.hh")
        retire=census.split("void retire(",1)[1].split("void mark_incomplete(",1)[0]
        self.assertLess(retire.index("it->second.complete=false"),retire.index("destroy();",retire.index("marked=true")))
        self.assertLess(retire.index("destroy();",retire.index("marked=true")),retire.index("readers_.erase(it)"))
        lock="displacement_lock_multires_fixture_read()"
        for name, first_read in (
            ("displacement_swap_owned_corrected_rc2","std::getenv"),
            ("displacement_set_multires_axis_shadow","subdiv.displacement_evaluator"),
            ("displacement_observe_multires_readers_rc2","subdiv.displacement_evaluator"),
            ("displacement_observe_disjoint_fixture_stack","rc2_layer_dependencies(")):
            block=source.split("bool "+name+"(",1)[1]
            self.assertLess(block.index(lock),block.index(first_read))
        sample=source.split("static void eval_displacement(",1)[1].split(
            "bool displacement_raw_layer_response_stable01(",1)[0]
        self.assertNotIn(lock,sample)

    def test_sym01_publication_verifies_independent_proposed_payload(self):
        src = read("intern/multires_detail_symmetry_preview.hh")
        prepare = src.split("struct ProposedGridWitness", 1)[1].split(
            "/* Revoke observations", 1)[0]
        self.assertIn("for (int g=0;g<candidate.grids;++g)", prepare)
        self.assertIn("snapshot(grid.disps,grid.disps?page_bytes:0", prepare)
        self.assertIn("bytes_match(grid.disps,wanted.bytes)", prepare)
        self.assertIn("bytes_match(installed.axis_stage,proposed_axis)", prepare)
        self.assertIn("bytes_match(installed.residual_stage,proposed_low)", prepare)
        self.assertIn("!payload_matches(proposed) || payload_matches(*live)", prepare)
        self.assertLess(prepare.index("snapshot(proposed.axis_stage"),
                        prepare.index("(*publish)("))
        core = read("intern/multires.cc").split("const bool exact_payload = installed", 1)[1]
        self.assertLess(core.index("payload_witness(*active)"),
                        core.index("result=COMMITTED"))
        self.assertIn("validation_fault_reached = exact_payload && inject_validation", core)

    def test_sym01_writer_entry_and_publication_view_witness(self):
        core=read("intern/multires.cc")
        entry=core.split("bool multires_sculpt_writer_entry_admitted(",1)[1].split(
            "bool multires_publication_serialization_blocked(",1)[0]
        self.assertIn("multires_publication_recovery_required(object)",entry)
        self.assertIn("gate->idle()",entry)
        for file, functions in (
            ("sculpt_expand.cc", ("sculpt_expand_invoke",)),
            ("sculpt_filter_color.cc", ("sculpt_color_filter_init",)),
            ("sculpt_face_set.cc", ("create_op_exec","init_op_exec","hr_mask_exec",
                                    "change_visibility_exec","edit_op_exec","hr_boundary_drag_invoke")),
            ("sculpt_filter_mesh.cc", ("sculpt_mesh_filter_start",)),
            ("sculpt_cloth.cc", ("sculpt_cloth_filter_invoke",)),
        ):
            src=Path("source/blender/editors/sculpt_paint/mesh",file).read_text()
            for fn in functions:
                self.assertIn("multires_sculpt_writer_entry_admitted(",
                              src.split(fn+"(",1)[1][:1200], fn)
        publication=core.split("static bool multires_symmetry_publish_fixture(",2)[2].split(
            "static std::atomic<bool> rc2_live_target_active",1)[0]
        for marker in ("initial_view_current()", "rebuilt_view_current()",
                       "multires_pbvh_ccg_lifetime.same_instance(",
                       "ss->multires_owner.view()!=old_view",
                       "multires_symmetry_empty_footprint(*ss,*ccg)"):
            self.assertIn(marker,publication)
        self.assertLess(publication.index("if (!original_unchanged(prior_writes))"),
                        publication.index("writes.before_layer_payload_write()"))
        recovery=publication.split("const bool restored_exact=",1)[1]
        self.assertIn("multires_recovery_registry.require_recovery(mesh_uid)",recovery)
        self.assertIn("result=QUARANTINED storage_restored=1 readers_retired=1",recovery)
        self.assertIn("baseline_storage,true",publication)

    def test_sym01_legacy_preview_refuses_pending_before_undo_without_flush(self):
        ops=Path("source/blender/editors/sculpt_paint/mesh/sculpt_ops.cc").read_text()
        sym=ops.split("static wmOperatorStatus sculpt_multires_detail_symmetrize_exec(",1)[1].split(
            "static void SCULPT_OT_multires_detail_symmetrize_preview(",1)[0]
        self.assertLess(sym.index("multires_symmetry_legacy_ready("),
                        sym.index("BKE_undosys_sculpt_step_pair_memfile("))
        self.assertLess(sym.index("BKE_undosys_sculpt_step_pair_memfile("),
                        sym.index("multires_symmetry_legacy_transfer("))
        self.assertNotIn("sculpt_multires_layer_commit_if_pending(",sym)
        self.assertNotIn("multires_force_sculpt_rebuild(",sym)
        core=read("intern/multires.cc")
        ready=core.split("bool multires_symmetry_legacy_ready(",1)[1].split(
            "bool multires_symmetry_private_exchange_probe(",1)[0]
        for marker in ("ccg.dirty.coords", "ccg.dirty.masks", "ccg.dirty.hidden",
                       "multires_symmetry_empty_footprint(", "multires_publication_recovery_required(",
                       "ss->multires_ccg_view_valid()"):
            self.assertIn(marker,ready)
        transfer=core.split("bool multires_symmetry_legacy_transfer(",1)[1].split(
            "static bool multires_force_sculpt_rebuild_impl(",1)[0]
        self.assertLess(transfer.index("UnboundNativeBoundary boundary("),
                        transfer.index("multires_symmetry_legacy_ready("))
        self.assertLess(transfer.index("multires_symmetry_legacy_ready("),
                        transfer.index("if (!transfer("))
        self.assertLess(transfer.index("if (!transfer("),
                        transfer.index("multires_retire_sculpt_view_after_flush("))
        self.assertNotIn("multires_flush_sculpt_updates",transfer)

    def test_sym01_legacy_retired_pages_outlive_local_sculpt_view(self):
        header = read("BKE_multires_sculpt_layers.hh")
        self.assertIn("LegacySymmetryRetiredPages(const LegacySymmetryRetiredPages &) = delete", header)
        src = read("intern/multires_detail_symmetry_preview.hh")
        detail = src.split("bool symmetrize_active_detail(", 1)[1].split(
            "bool symmetrize_multires_base(", 1)[0]
        base = src.split("bool symmetrize_multires_base(", 1)[1]
        for body, writer, exchange, adopt in (
            (detail, "before_layer_payload_write()", "std::swap(staged[g].data",
             "retired.adopt(staged[g].data)"),
            (base, "before_displacement_write()", "std::swap(stage.data",
             "retired.adopt(stage.data)"),
        ):
            self.assertLess(body.index("retired.reserve(retired_count)"), body.index(writer))
            self.assertLess(body.index(writer), body.index(exchange))
            self.assertLess(body.index(exchange), body.index(adopt))
        core = read("intern/multires.cc")
        transfer = core.split("bool multires_symmetry_legacy_transfer(", 1)[1].split(
            "static bool multires_force_sculpt_rebuild_impl(", 1)[0]
        self.assertLess(transfer.index("LegacySymmetryRetiredPages retired;"),
                        transfer.index("if (!transfer("))
        self.assertLess(transfer.index("if (!transfer("),
                        transfer.index("multires_retire_sculpt_view_after_flush("))

    def test_sym01_base_staging_checks_dimensions_before_allocation(self):
        src = read("intern/multires_detail_symmetry_preview.hh")
        base = src.split("bool symmetrize_multires_base(", 1)[1]
        checks = ("numeric_limits<size_t>::max() / sizeof(Payload) / size_t(grids)",
                  "numeric_limits<int64_t>::max()",
                  "std::make_unique<Payload[]>(stage_count)",
                  "before_displacement_write()")
        self.assertEqual(sorted(base.index(check) for check in checks),
                         [base.index(check) for check in checks])
        self.assertIn("catch (const std::bad_alloc &)", base)
        self.assertNotIn("int(payloads.size())", base)

    def test_sym01_final_legacy_undo_owner_revalidation(self):
        ops=Path("source/blender/editors/sculpt_paint/mesh/sculpt_ops.cc").read_text()
        legacy=ops.split("const Mesh *original_mesh = id_cast<const Mesh *>(ob->data);",1)[1].split(
            "static bool sym01_dyntopo_snapshot_poll(",1)[0]
        self.assertIn("needs_pair && !BKE_undosys_sculpt_step_pair_memfile(stack, C)",legacy)
        pair=legacy.index("BKE_undosys_sculpt_step_pair_memfile(")
        tag=legacy.index("ED_undosys_stack_memfile_id_changed_tag(")
        for marker in ("live != ob", "live->id.session_uid != object_uid",
                       "live->data != original_mesh_id", "session_uid != mesh_uid",
                       "ED_undo_stack_get() != stack", "live_mmd != mmd",
                       "persistent_uid != modifier_uid",
                       "multires_symmetry_legacy_ready(*live, *live_mmd, base_surface, error)"):
            self.assertLess(pair,legacy.index(marker))
            self.assertLess(legacy.index(marker),tag)
        self.assertLess(tag,legacy.index("multires_symmetry_legacy_transfer("))
        self.assertIn("!multires_symmetry_legacy_ready(*ob, *mmd, base_surface, error)",ops)
        ordinary_ready=read("intern/multires.cc").split("bool multires_symmetry_legacy_ready(",1)[1]
        self.assertLess(ordinary_ready.index("symmetry_legacy_detail_available(*mesh, mmd)"),
                        ordinary_ready.index("const auto *ss="))
        ready=read("intern/multires.cc").split("bool multires_symmetry_legacy_ready(",1)[1].split(
            "bool multires_symmetry_private_exchange_probe(",1)[0]
        for marker in ("mesh->id.us > 1", "mesh->key", "mesh->id.override_library",
                       "CustomData_external_test", "multires_native_ccg_witness_valid(&object)",
                       "ccg.level != mmd.totlvl"):
            self.assertIn(marker,ready)

    def test_sym01_original_store_inherits_current_t1539_capability(self):
        gate = read("BKE_multires_mutation_batch.hh")
        self.assertIn("token.state_ != state_", gate.split("bool owns_unbound_exclusive(", 1)[1])
        self.assertIn("gate.owns_unbound_exclusive(exclusive_)", gate)
        src = read("intern/multires_detail_symmetry_preview.hh")
        helper = src.split("static bool symmetry_original_boundary_current(", 1)[1].split(
            "static bool symmetry_private_exchange_rehearsal(", 1)[0]
        self.assertIn("boundary->owns_unbound(ss->multires_mutation_probe)", helper)
        store = src.split("const auto under_store_boundary =", 1)[1].split(
            "using multires_transaction::RehearsalResult", 1)[0]
        self.assertEqual(store.count("symmetry_original_boundary_current(object,boundary)"), 2)
        self.assertIn("displacement_store_disjoint_fixture_stack(", store)
        self.assertNotIn("try_exclusive(", store)
        core = read("intern/multires.cc")
        publication = core.split("static bool multires_symmetry_publish_fixture(", 2)[2].split(
            "bool multires_rc2_live_target_active()", 1)[0]
        self.assertIn("boundary.owns_unbound(ss->multires_mutation_probe)", publication)
        self.assertIn("if (!owns_boundary() || object.id.session_uid", publication)
        self.assertIn("return owns_boundary() && store()", publication)
        rebuild = publication.split("const auto rebuild =", 1)[1].split(
            "const auto view =", 1)[0]
        # Revalidate once more after retirement, before injecting the pre-graph fault.
        self.assertEqual(rebuild.count("if (!owns_boundary())"), 4)
        self.assertLess(rebuild.index("multires_retire_sculpt_view_after_flush"),
                        rebuild.rindex("if (!owns_boundary())", 0, rebuild.index("if (fail_before_pbvh)")))
        self.assertNotIn("try_exclusive(", publication)

    def test_sym01_original_restore_uses_store_boundary(self):
        src = read("intern/multires_detail_symmetry_preview.hh")
        block = src.split("static bool symmetry_private_exchange_rehearsal(", 1)[1].split(
            "bool symmetry_correction_preflight(", 1)[0]
        self.assertIn("displacement_store_disjoint_fixture_stack(", block)
        self.assertEqual(block.count("under_store_boundary([&]() noexcept"), 3)
        self.assertIn("if (live) return capture_installed_descriptor()", block)
        self.assertIn("std::copy_n(target.disps,candidate.grids,installed_directory.get())", block)
        forward = block.split("const bool forward=result==RehearsalResult::Verified", 1)[1]
        self.assertIn("capture(installed_descriptor,actual)", forward)
        self.assertLess(forward.index("capture(installed_descriptor,actual)"),
                        forward.index("capture(target,reverse)"))
        self.assertIn("DETACHED_INSTALLED_DESCRIPTOR master_restored=1", forward)

    def test_sym01_outer_direct_reader_batches(self):
        token = "displacement_multires_fixture_batch_read()"
        core = read("intern/multires.cc")
        for entry, first in (
            ("static void multires_perf06_canonical_seam_probe(", "using namespace"),
            ("static void multires_perf06_canonical_interior_probe(", "const char *env"),
            ("static const char *multires_rc2_second_stroke_trial_impl(", "namespace storage"),
            ("static bool multires_rc2_owned_carry_verify(", "const auto *layer"),
            ("static bool multires_rc2_private_exchange_trial(", "using namespace"),
            ("static void multires_rc2_perf_shadow(", "using namespace"),
            ("static const char *multires_rc2_multilayer_trial(", "using namespace"),
        ):
            body = core.split(entry, 1)[1].split("\n{\n", 1)[1]
            self.assertLess(body.index(token), body.index(first), entry)
        solve = core.split("const double commit_solve_start =", 1)[1].split(
            "const double commit_solve_ms =", 1)[0]
        self.assertLess(solve.index(token), solve.index("threading::parallel_for"))
        texture = core.split("const auto live_delta =", 1)[1].split(
            'trace_phase("extract_active_layer")', 1)[0]
        self.assertEqual(texture.count(token), 2)
        self.assertLess(texture.index(token), texture.index("scratch_base[corner].disps[i][2] +="))
        self.assertLess(texture.rindex(token), texture.index("extract_range(IndexRange"))
        sym = read("intern/multires_detail_symmetry_preview.hh")
        prep = sym.split("static bool symmetry_correction_prepare(", 1)[1].split(
            "static bool symmetry_exchange_ownership_valid(", 1)[0]
        self.assertLess(prep.index(token), prep.index("inspect_storage("))
        rehearsal = sym.split("static bool symmetry_private_exchange_rehearsal(", 1)[1].split(
            "bool symmetry_correction_preflight(", 1)[0]
        capture = rehearsal.split("const auto capture=[&]", 1)[1].split("const auto exact=", 1)[0]
        self.assertLess(capture.index(token), capture.index("dna::shallow_copy"))
        self.assertEqual(rehearsal.count(token), 1)
        # No census mutex per raw sample, including the Low evaluator path.
        disp = read("intern/subdiv_displacement_multires.cc")
        hot = disp.split("bool displacement_raw_layer_response_stable01(", 1)[1].split(
            "static void free_displacement(", 1)[0]
        self.assertNotIn(token, hot)
        ev = read("intern/subdiv_eval.cc")
        self.assertNotIn(token, ev.split("static bool eval_bound_multires_residual_impl(", 1)[1])

    def test_sym01_numeric_batch_boundary(self):
        token = "displacement_multires_fixture_batch_read()"
        ccg = read("intern/subdiv_ccg.cc")
        for entry, first in (
            ("static bool subdiv_ccg_evaluate_existing_impl(", "xperf_normal_producer_observe"),
            ("bool BKE_subdiv_ccg_evaluate_faces_existing(", "SHAPEKEY_CCG_PROFILE_V22B"),
            ("std::unique_ptr<SubdivCCG> BKE_subdiv_to_ccg(", "checked_layout"),
            ("Mesh *BKE_subdiv_to_ccg_mesh(", "eval_begin_from_mesh"),
        ):
            body = ccg.split(entry, 1)[1]
            self.assertLess(body.index(token), body.index(first))
        mesh = read("intern/subdiv_mesh.cc").split("Mesh *subdiv_to_mesh(", 1)[1]
        self.assertLess(mesh.index(token), mesh.index("eval_begin_from_mesh"))
        census = read("BKE_multires_reader_census_stable01.hh")
        self.assertIn("active_batches_ != 0", census)
        self.assertIn("++active_batches_", census)
        self.assertIn("--census_->active_batches_", census)
        disp = read("intern/subdiv_displacement_multires.cc")
        self.assertIn("receipt.active_batches != 0", disp)
        sample = disp.split("static void eval_displacement(", 1)[1].split(
            "bool displacement_raw_layer_response_stable01(", 1)[0]
        self.assertNotIn(token, sample)

    def test_sym01_binding_slot_withdrawal_precedes_destruction(self):
        lock="displacement_lock_multires_fixture_read()"
        detach=read("intern/subdiv_displacement.cc").split("void displacement_detach(",1)[1]
        self.assertLess(detach.index(lock),detach.index("detached = subdiv->displacement_evaluator"))
        self.assertLess(detach.index("subdiv->displacement_evaluator = nullptr"),
                        detach.index("detached->free(detached)"))
        self.assertLess(detach.index("subdiv->rc2_bound_residuals = {}"),
                        detach.index("detached->free(detached)"))
        self.assertLess(detach.index("detached->free(detached)"),detach.index("MEM_delete(detached)"))
        self.assertNotIn("MEM_delete(subdiv->displacement_evaluator)",detach)
        init=read("intern/subdiv_eval.cc").split("void eval_init_displacement(",1)[1].split(
            "Single point queries",1)[0]
        self.assertLess(init.index(lock),init.index("subdiv->displacement_evaluator"))
        attach=read("intern/subdiv_displacement_multires.cc").split(
            "void displacement_attach_from_multires(",1)[1].split(
            "bool displacement_attach_owned_corrected_rc2(",1)[0]
        self.assertLess(attach.index("displacement_detach(subdiv)"),attach.index(lock))
        self.assertLess(attach.index(lock),attach.index("CustomData_has_layer("))
        self.assertLess(attach.index(lock),attach.index("displacement_build_multires_binding("))

    def test_sym01_fixture_dependency_boundary_covers_copy_and_save(self):
        lock = "displacement_lock_multires_fixture_read()"
        source = read("intern/subdiv_displacement_multires.cc")
        writer = source.split("bool displacement_store_disjoint_fixture_stack(", 1)[1]
        self.assertLess(writer.index(lock), writer.index("rc2_layer_dependencies("))
        self.assertLess(writer.index("rc2_layer_dependencies("), writer.index("store_if_disjoint("))
        modifiers = Path("source/blender/modifiers/intern/MOD_multires.cc").read_text()
        copymod = modifiers.split("static void copy_data(", 1)[1]
        self.assertLess(copymod.index(lock), copymod.index("BKE_modifier_copydata_generic("))
        file_writer = modifiers.split("static void blend_write(", 1)[1]
        self.assertLess(file_writer.index(lock), file_writer.index("writer->write_struct(mmd)"))
        copy_impl = read("intern/multires_sculpt_layers.cc").split("static void copy_impl(", 1)[1]
        self.assertLess(copy_impl.index(lock), copy_impl.index("src.sculpt_layers"))

    def test_sym01_terminal_undo_and_logical_payload(self):
        core=read("intern/multires.cc")
        publication=core.split("static bool multires_symmetry_publish_fixture(",2)[2].split(
            "static std::atomic<bool> rc2_live_target_active",1)[0]
        self.assertLess(publication.index("const bool exact_payload"),
                        publication.index("terminal_ok=(*terminal)()"))
        self.assertLess(publication.index("terminal_ok=(*terminal)()"),
                        publication.index("result=COMMITTED"))
        self.assertIn("session->needs_flush_to_id=false",publication)
        self.assertIn("session->needs_flush_to_id=old_flush",publication)
        witness=core.split("bool multires_symmetry_logical_snapshot_probe(",1)[1].split(
            "static void multires_retire_sculpt_view_after_flush(",1)[0]
        self.assertIn("false,false,true,false,true",witness)
        self.assertIn("allocations.duplicates",witness)
        memfile=Path("source/blender/editors/undo/memfile_undo.cc").read_text()
        undo=memfile.split("static bool memfile_symmetry_checkpoint(",1)[1].split(
            "eUndoPushReturn ED_memfile_separate_post_retry_probe(",1)[0]
        for marker in ("BKE_undosys_step_push_with_type(", "before.fields==after.fields",
                       "before.bytes==after.bytes", "BLO_memfile_late_failure_probe_begin",
                       "main->use_memfile_full_barrier=true"):
            self.assertIn(marker,undo)
        self.assertIn("decoded && memfile_symmetry_restore_sculpt(C,*us)",memfile)
        ops=Path("source/blender/editors/sculpt_paint/mesh/sculpt_ops.cc").read_text()
        self.assertIn("if (undo_fixture) op->flag |= OP_BSE_SYMMETRY_COMMITTED",ops)
        ed=Path("source/blender/editors/undo/ed_undo.cc").read_text()
        self.assertIn("duplicate_wm_push_skipped=1",ed.split("if (op->flag & OP_BSE_SYMMETRY_COMMITTED)",1)[1][:400])

    def test_sym01_disposable_publication_evidence(self):
        import sys
        path = str(Path("doc/sculpt_extended/tests").resolve())
        sys.path.insert(0, path)
        try:
            from run_full_bse_sym01_corrected_native import validate, ORIGINAL_PLAN, PUBLICATION_PREPARED, PUBLICATION_PAYLOAD, SEED
            prefix = "[BSE_SYMMETRY_PUBLICATION_FIXTURE] result="
            commit = prefix + "COMMITTED authority=0"
            rollback = prefix + "ROLLED_BACK validation_fault=1 install_fault=0 rebuild_fault=0 authority=0"
            refusal = prefix + "REFUSED_BEFORE_STORE authority=0"
            self.assertEqual(validate("publish_before_store", [SEED, PUBLICATION_PREPARED, refusal])["fixture_result"],
                             "REFUSED_BEFORE_STORE")
            reader = prefix + "READER_BATCH_REFUSED reopened=1 master_stores=0 authority=0"
            self.assertEqual(validate("publish_reader_batch", [SEED, PUBLICATION_PREPARED, reader])["fixture_result"],
                             "READER_BATCH_REFUSED reopened=1 master_stores=0")
            for bad in ([SEED, PUBLICATION_PREPARED, refusal],
                        [SEED, PUBLICATION_PREPARED, reader, reader]):
                with self.assertRaises(RuntimeError):
                    validate("publish_reader_batch", bad)
            self.assertEqual(validate("publish", [SEED, PUBLICATION_PREPARED, PUBLICATION_PAYLOAD, commit])["fixture_result"],
                             "COMMITTED")
            self.assertTrue(validate("publish", [SEED, PUBLICATION_PREPARED, PUBLICATION_PAYLOAD, commit])["active_payload_exact"])
            self.assertEqual(validate("publish_rollback", [SEED, PUBLICATION_PREPARED, PUBLICATION_PAYLOAD, rollback])["fixture_result"],
                             "ROLLED_BACK validation_fault=1 install_fault=0 rebuild_fault=0")
            anchor = "[BSE_SYMMETRY_UNDO_DECISION] anchor=1 committed=1 late_matches=0 history_exact=0"
            terminal = "[BSE_SYMMETRY_UNDO_DECISION] anchor=0 committed=1 late_matches=0 history_exact=0"
            failure = terminal.replace("committed=1 late_matches=0 history_exact=0",
                                       "committed=0 late_matches=1 history_exact=1")
            mode = "[BSE_SYMMETRY_UNDO_MODE] direction=-1 restored=1"
            skip = "[BSE_SYMMETRY_UNDO] duplicate_wm_push_skipped=1"
            undo_lines = [SEED, anchor, PUBLICATION_PREPARED, PUBLICATION_PAYLOAD,
                          terminal, commit, skip] + [mode]*4
            self.assertEqual(validate("publish_undo",undo_lines)["fixture_result"],"COMMITTED")
            late = prefix + "ROLLED_BACK validation_fault=0 install_fault=0 rebuild_fault=0 authority=0"
            late_lines = [SEED,anchor,anchor,mode,PUBLICATION_PREPARED,PUBLICATION_PAYLOAD,
                          failure,late,mode]
            self.assertTrue(validate("publish_undo_fault",late_lines)["active_payload_exact"])
            # The real native writer counts matching chunks, not fault events.
            self.assertTrue(validate("publish_undo_fault",
                [x.replace("late_matches=1 history_exact=1","late_matches=25 history_exact=1")
                 for x in late_lines])["active_payload_exact"])
            for invalid in ("0", "-1", "x"):
                with self.assertRaises(RuntimeError):
                    validate("publish_undo_fault",
                        [x.replace("late_matches=1 history_exact=1",
                                   "late_matches="+invalid+" history_exact=1") for x in late_lines])

            quarantine = prefix + "QUARANTINED storage_restored=1 readers_retired=1 synthetic=1 authority=0"
            self.assertTrue(validate("publish_recovery",[SEED,PUBLICATION_PREPARED,
                                                         PUBLICATION_PAYLOAD,quarantine])["active_payload_exact"])
            for bad in (undo_lines[:-1], [x for x in undo_lines if x!=skip],
                        [x for x in undo_lines if x!=terminal]):
                with self.assertRaises(RuntimeError):
                    validate("publish_undo",bad)
            with self.assertRaises(RuntimeError):
                validate("publish_undo_fault", [x.replace("history_exact=1","history_exact=0")
                                                for x in late_lines])
            for group, name in enumerate(("high", "axis", "low"), 1):
                phase = f"publish_{name}_fault"
                result = f"GROUP_RESTORED group={group}"
                receipt = prefix + result + " authority=0"
                self.assertEqual(validate(phase, [SEED, PUBLICATION_PREPARED, receipt])["fixture_result"],
                                 result)
                with self.assertRaises(RuntimeError):
                    validate(phase, [SEED, PUBLICATION_PREPARED,
                                     receipt.replace(f"group={group}", "group=0")])
            for phase, lines in (
                ("publish", [SEED, PUBLICATION_PREPARED, commit]),
                ("publish", [SEED, PUBLICATION_PREPARED, commit, PUBLICATION_PAYLOAD]),
                ("publish", [SEED, PUBLICATION_PREPARED, PUBLICATION_PAYLOAD, PUBLICATION_PAYLOAD, commit]),
                ("publish_before_store", [SEED, PUBLICATION_PREPARED, PUBLICATION_PAYLOAD, refusal]),
                ("publish", [SEED, PUBLICATION_PAYLOAD, commit, PUBLICATION_PREPARED]),
                ("publish", [SEED, PUBLICATION_PREPARED, PUBLICATION_PAYLOAD, commit, commit]),
                ("publish", [SEED, PUBLICATION_PREPARED, ORIGINAL_PLAN, PUBLICATION_PAYLOAD, commit]),
                ("publish_rollback", [SEED, PUBLICATION_PREPARED, rollback.replace("fault=1", "fault=0")]),
                ("publish_install_fault", [SEED, PUBLICATION_PREPARED, rollback]),
                ("publish_rebuild_fault", [SEED, PUBLICATION_PREPARED, rollback]),
                ("publish_before_store", [SEED, PUBLICATION_PREPARED, rollback]),
                ("publish", [SEED, PUBLICATION_PREPARED, refusal]),
                ("publish", [SEED, PUBLICATION_PREPARED, commit, "[BSE_SYMMETRY_ORIGINAL_RESTORE_FATAL]"]),
                ("original", [SEED, PUBLICATION_PREPARED, commit]),
            ):
                with self.assertRaises(RuntimeError):
                    validate(phase, lines)
        finally:
            sys.path.remove(path)

    def test_sym01_master_byte_oracle_independent_of_epoch(self):
        core=read("intern/multires.cc")
        gate=core.split("bool multires_symmetry_private_exchange_probe(",1)[1].split(
            "static bool multires_flush_visibility_for_extract_impl(",1)[0]
        self.assertLess(gate.index("master_bytes,false"),gate.index("symmetry_correction_original_rehearsal("))
        self.assertLess(gate.index("master_bytes,true"),gate.index("if (!admitted) return false"))
        self.assertIn("if (!restored_boundary())",gate)
        self.assertLess(gate.index("BSE_SYMMETRY_ORIGINAL_RESTORE_FATAL"),gate.index("if (!admitted) return false"))
        self.assertIn("mesh->id.lib || mesh->id.override_library || mesh->key",gate)
        self.assertIn("BSE_SYMMETRY_MASTER_BYTES",gate)
        self.assertIn("mesh,mmd,ccg,bytes,compare,nullptr,nullptr,false,false,true",core)
        self.assertIn("include_normals &&",core)

    def test_sym01_pending_and_live_view_boundary(self):
        core=read("intern/multires.cc")
        gate=core.split("bool multires_symmetry_private_exchange_probe(",1)[1].split(
            "static bool multires_flush_visibility_for_extract_impl(",1)[0]
        self.assertLess(gate.index("if (!empty_footprint(*ss,*ccg))"),gate.index("symmetry_correction_original_rehearsal("))
        footprint=core.split("static bool multires_symmetry_empty_footprint(",1)[1].split(
            "bool multires_symmetry_legacy_ready(",1)[0]
        self.assertIn("grid.sculpt_dirty_position_sample_flags",footprint)
        self.assertIn("cs.color_grids",footprint)
        self.assertIn("pbvh->partition_generation()==partition",gate)
        self.assertIn("now.channel==revisions.channel",gate)
        self.assertIn("ss->needs_flush_to_id==flush_pending",gate)
        self.assertIn("ss->multires_owner.view()!=view",gate)
        self.assertIn("if (!same_view() ||",gate)
        self.assertIn("BSE_SYMMETRY_PENDING_CONTROL",gate)
        self.assertNotIn("DEG_id_tag_update(",gate)

    def test_sym01_cache_and_multichannel_observation(self):
        src=read("intern/multires_sculpt_layers.cc")
        payload=src.split("bool payload_grids(",1)[1]
        self.assertIn("candidate.uid == layer.sculpt_uid",payload)
        self.assertIn("MEM_allocN_len(layer.disps) < size_t(expected_grids)",payload)
        self.assertIn("cache.grids[occupied] != grid",payload)
        detach=src.split("void detach(",1)[1].split("MultiresSculptLayer *duplicate(",1)[0]
        self.assertLess(detach.index("weight_hot_delta_cache_invalidate(&layer)"),detach.index("BLI_remlink"))
        self.assertIn("slot->values.shared_cpu_topology_s02 = ccg.subdiv->shared_cpu_topology_s02",src)
        sym=read("intern/multires_detail_symmetry_preview.hh")
        block=sym.split("static bool symmetry_private_exchange_rehearsal(",1)[1].split("bool symmetry_correction_preflight(",1)[0]
        self.assertLess(block.index("prior_channels=observe_channels()"),block.index("before_layer_payload_write()"))
        self.assertLess(block.index("admitted_channels=observe_channels()"),block.index("for (int stop=1"))
        self.assertIn("observe_channels()!=admitted_channels",block)
        self.assertIn("w.colors.snapshot()",block)
        self.assertIn("w.face_sets.snapshot()",block)

    def test_sym01_capture_lifetime_observed_before_exchange(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        block=src.split("static bool symmetry_private_exchange_rehearsal(",1)[1].split(
            "bool symmetry_correction_preflight(",1)[0]
        self.assertIn("full->sculpt_lifetime_witness.observe().lock()",block)
        self.assertIn("reader.self_matches",block)
        self.assertLess(block.index("full.reset();"),block.index("displacement_reader_generation_rc2(reader.generation"))
        self.assertLess(block.index("registered || !complete"),block.index("capture(original,baseline)"))
        self.assertIn("retired_captures!=4",block)
        self.assertIn("BSE_SYMMETRY_CAPTURE_LIFETIME",block)

    def test_sym01_original_restore_uses_independent_pre_store_bytes(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        block=src.split("static bool symmetry_private_exchange_rehearsal(",1)[1].split(
            "bool symmetry_correction_preflight(",1)[0]
        self.assertIn("snapshot_budget=32ULL*1024*1024",block)
        self.assertIn("std::memcpy(out.data(),ptr,bytes)",block)
        self.assertIn("snapshot(page.original,page.original?page_bytes:0",block)
        self.assertIn("bytes_match(target.disps[page.grid].disps,snapshots[j].bytes)",block)
        self.assertIn("bytes_match(page.original,snapshots[j].bytes)",block)
        self.assertIn("bytes_match(original.axis_stage,axis_bytes)",block)
        self.assertIn("bytes_match(original.residual_stage,low_bytes)",block)
        self.assertLess(block.index("snapshot(original.axis_stage"),block.index("PageSwap::Pointer next("))
        self.assertIn("BSE_SYMMETRY_RESTORE_BYTES",block)
        self.assertNotIn("std::memcmp(target.disps[page.grid].disps,page.original",block)

    def test_sym01_native_borrowed_descriptor_allocator_provenance(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        binder=Path("source/blender/blenkernel/intern/subdiv_displacement_multires.cc").read_text()
        layers=Path("source/blender/blenkernel/intern/multires_sculpt_layers.cc").read_text()
        self.assertIn("MEM_allocN_len(entry.disps)",binder)
        self.assertIn("MEM_allocN_len(layer.residual_stage)",layers)
        seam=src.split("static bool symmetry_boundary_numeric_probe(",1)[1].split(
            "static bool symmetry_boundary_closure_probe(",1)[0]
        self.assertIn("auto &rebound=staged.terms",seam)
        self.assertIn("rebound.data=MEM_new_array<MultiresLayerResidualStage>",seam)
        self.assertIn("lane(false,rebound.data,int(records.size())",seam)
        self.assertLess(seam.index("lane(false,rebound.data,int(records.size())"),
                        seam.index("MEM_SAFE_DELETE(rebound.data)"))
        self.assertNotIn("rebound.data()",seam)
        private=src.split("static bool symmetry_private_exchange_rehearsal(",1)[1].split(
            "bool symmetry_correction_preflight(",1)[0]
        self.assertIn("MDisps *directory=nullptr",private)
        self.assertIn("slots.directory=MEM_new_array<MDisps>",private)
        self.assertIn("slots.layer.disps=slots.directory;",private)
        self.assertIn("MEM_SAFE_DELETE(directory)",private)
        self.assertNotIn("slots.directory.data()",private)

    def test_sym01d6d7_private_exchange_and_reader_boundary(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        block=src.split("static bool symmetry_private_exchange_rehearsal(",1)[1].split(
            "bool symmetry_correction_preflight(",1)[0]
        self.assertIn("NativeLayerExchange exchange;",block)
        native = read("intern/multires_native_layer_exchange.hh")
        self.assertIn("SparseOwnedExchange<Grid, PageRelease>",native)
        self.assertIn("SparseOwnedExchange<MultiresLayerAxisStage, AxisRelease>",native)
        self.assertIn("SparseOwnedExchange<MultiresLayerResidualStage, LowRelease>",native)
        self.assertIn(
            "using RC2OriginalExchange = bke::multires_transaction::NativeLayerExchange;",
            read("intern/multires.cc"))
        self.assertIn("std::copy_n(original.disps,candidate.grids,slots.directory)",block)
        self.assertIn("MEM_new_array<Grid>(area",block)
        self.assertIn("slots.directory[page.grid].disps=copy",block)
        self.assertIn("page.replacement=nullptr",block)
        self.assertIn("full.reset();",block)
        self.assertIn("for (int stop=1;stop<=3;++stop)",block)
        self.assertIn("rehearse_steps(3,ready,step",block)
        self.assertIn("rehearse_steps(stop,ready,step",block)
        self.assertIn("RehearsalResult::Fatal",block)
        helper=read("BKE_multires_sparse_owned_exchange.hh")
        self.assertIn("for (int i=count;i>=1;--i)",helper)
        self.assertIn("catch (...)",helper)
        self.assertIn("equal_surface(actual,expected)",block)
        self.assertIn("equal_surface(reverse,baseline)",block)
        self.assertIn("exact(a.normals,b.normals)",block)
        self.assertIn("master_stores=0 authority=0",block)
        self.assertIn("if (live) {",block)
        core=Path("source/blender/blenkernel/intern/multires.cc").read_text()
        gate=core.split("bool multires_symmetry_private_exchange_probe(",1)[1].split(
            "static bool multires_flush_visibility_for_extract_impl(",1)[0]
        self.assertIn("UnboundNativeBoundary boundary(gate)",gate)
        self.assertIn("ccg->dirty.coords || ccg->dirty.masks || ccg->dirty.hidden",gate)
        self.assertIn("after.generation!=before.generation",gate)
        self.assertIn("retired=0 master_stores=%d authority=0",gate)
        self.assertNotIn("multires_force_sculpt_rebuild(",gate)
        self.assertNotIn("multires_flush_sculpt_updates(",gate)
        ops=Path("source/blender/editors/sculpt_paint/mesh/sculpt_ops.cc").read_text()
        sym=ops.split("static wmOperatorStatus sculpt_multires_detail_symmetrize_exec(",1)[1].split(
            "static void SCULPT_OT_multires_detail_symmetrize_preview(",1)[0]
        self.assertLess(sym.index("multires_symmetry_private_exchange_probe("),
                        sym.index("multires_symmetry_legacy_ready("))
        self.assertNotIn("sculpt_multires_layer_commit_if_pending(",sym)

    def test_sym01d3b_source_revocation_and_isolated_others(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        witness=src.split("struct SymmetrySourceWitness {",1)[1].split(
            "struct SymmetryPreparedCandidate {",1)[0]
        self.assertIn("correction_observations()",witness)
        self.assertIn("w.usable_private()",witness)
        self.assertIn("b.usable_private() && a==b",witness)
        self.assertIn("mesh.runtime!=runtime",witness)
        self.assertIn("!source_witness.matches(mesh)",src)
        self.assertLess(src.index("source_witness.capture(mesh)"),
                        src.index("std::vector<int> uids;"))
        self.assertIn("const MultiresSculptLayer *only_other=nullptr",src)
        self.assertIn("&entry!=only_other && &entry!=selected",src)
        self.assertIn("Correction symmetry whole trial: isolated other layer mismatch",src)
        self.assertLess(src.index("++staged->isolated_other_layers"),
                        src.index("staged->changed_samples=changed_whole"))
        self.assertIn("isolated_others=%llu master_stores=0 authority=0",src)

    def test_sym01d3_detached_candidate_handoff_is_not_publication(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        owner,rest=src.split("struct SymmetryPreparedCandidate {",1)[1].split(
            "static bool symmetry_correction_prepare(",1)
        prepare,wrapper=rest.split("bool symmetry_correction_preflight(",1)
        wrapper=wrapper.split("/* SYM01D:",1)[0]
        self.assertIn("SymmetryPreparedCandidate(const SymmetryPreparedCandidate &) = delete",owner)
        self.assertIn("MEM_SAFE_DELETE(page.replacement)",owner)
        self.assertNotIn("MEM_SAFE_DELETE(page.original)",owner)
        self.assertIn("source_corner_ids[page.grid]!=page.corner_id",owner)
        self.assertIn("source_directory[page.grid].disps!=page.original",owner)
        self.assertIn("high.pages.push_back({g,p.key.first,old.disps,page})",prepare)
        self.assertIn("symmetry_mask_storage_valid(masks, mesh.corners_num)",prepare)
        self.assertLess(prepare.index("if (changed_whole!=changed)"),
                        prepare.index("staged->changed_samples=changed_whole"))
        self.assertLess(prepare.index("staged->binding_matches(object,mesh,mmd)"),
                        prepare.index("prepared=std::move(staged)"))
        self.assertIn("out=std::move(prepared)",prepare)
        self.assertIn("candidate->binding_matches(object,mesh,mmd)",wrapper)
        self.assertIn("result=DETACHED_READY",wrapper)
        self.assertIn("master_stores=0 authority=0",wrapper)
        self.assertNotIn("before_layer_payload_write",wrapper)

    def test_sym01d2_legacy_symmetry_numeric_admission(self):
        src=Path("source/blender/blenkernel/intern/multires_detail_symmetry_preview.hh").read_text()
        frame,detail=src.split("static bool symmetry_tangent_frame_valid(",1)[1].split(
            "bool symmetrize_active_detail(",1)
        detail,base=detail.split("bool symmetrize_multires_base(",1)
        self.assertIn("std::isfinite(determinant)",frame)
        self.assertLess(src.index("Non-finite mirrored cage coordinate"),
                        src.index("kdtree_new<float3>"))
        self.assertIn("weight == 1.0f ? desired",detail)
        self.assertIn("!finite(old) || !finite(desired)",detail)
        self.assertIn("!symmetry_tangent_frame_valid(target_basis)",detail)
        self.assertIn("!symmetry_tangent_frame_valid(source_basis)",detail)
        self.assertIn("vertex_mask[i] < 1.0f",base)
        self.assertIn("!symmetry_tangent_frame_valid(old_t)",base)
        self.assertLess(base.index("if(destination && weight > 0.0f)"),
                        base.index("old_eval.eval(source_grid"))
        self.assertIn("weight == 1.0f ? mirrored",base)
        self.assertIn("!finite(old_surface)",base)
        self.assertIn("!finite(mirrored)",base)

    def test_sym01_multires_plane_defaults_lifetime_and_inventory(self):
        import sys
        path = Path("doc/sculpt_extended/tests")
        sys.path.insert(0,str(path.resolve()))
        try:
            from run_full_bse_sym01_native import check_multires_plane_defaults
            key="sculpt.multires_detail_symmetrize_preview"
            props=[{"id":"plane_origin","type":"FLOAT","default":[0.,0.,0.]},
                   {"id":"plane_normal","type":"FLOAT","default":[1.,0.,0.]}]
            rows={key:{"properties":props}}
            self.assertTrue(check_multires_plane_defaults(rows))
            for invalid in ([{"nonfinite_float":"nan"},0.,0.],[0.,0.,0.],[1.,0.,0.1]):
                props[1]["default"]=invalid
                with self.assertRaises(RuntimeError):
                    check_multires_plane_defaults(rows)
            with self.assertRaises(RuntimeError):
                check_multires_plane_defaults({})
        finally:
            sys.path.pop(0)
        source=Path("source/blender/editors/sculpt_paint/mesh/sculpt_ops.cc").read_text()
        block=source.split("static void SCULPT_OT_multires_detail_symmetrize_preview(",1)[1].split(
            "static wmOperatorStatus sculpt_multires_layer_duplicate_exec",1)[0]
        self.assertIn("static constexpr float origin[3] = {0, 0, 0}, normal[3] = {1, 0, 0};",block)
        self.assertIn('3, origin, -FLT_MAX',block)
        self.assertIn('3, normal, -1, 1',block)

    def test_sym01_json_nonfinite_rna_defaults(self):
        import sys, json
        path = Path("doc/sculpt_extended/tests")
        sys.path.insert(0,str(path.resolve()))
        try:
            from run_full_bse_sym01_native import json_value
            data=json_value([float("nan"),float("inf"),-float("inf"),1.0])
            self.assertEqual(data,[{"nonfinite_float":"nan"},
                                   {"nonfinite_float":"+inf"},
                                   {"nonfinite_float":"-inf"},1.0])
            json.dumps(data,allow_nan=False)
        finally:
            sys.path.pop(0)

    def test_sym01_final_combined_qualification_rejects_partial_or_wrong_build(self):
        import sys
        import copy
        path=Path("doc/sculpt_extended/tests")
        sys.path.insert(0,str(path.resolve()))
        try:
            from run_full_bse_sym01_native import build_hash_matches,operator_matrix_cases
            from run_full_bse_sym01_corrected_native import PHASES
            from verify_full_bse_sym01_qualification import validate
            source="1234567890abcdef"*2+"12345678"
            short=source[:12]
            binary="a"*64
            self.assertTrue(build_hash_matches(short,source))
            for bad in ("", "123", "Unknown", short+"-dirty", "f"*12, None):
                self.assertFalse(build_hash_matches(bad,source))
            shared=dict(result="PASS",expected_build_hash=source,binary_unchanged=True,
                        consistent_build_hash=True,source_revision_verified=True)
            from full_bse_sym01_extended_matrix_native import D_CASES, E_CASES, F_CASES
            membership={case:g for g,names in (("D",D_CASES),("E",E_CASES),("F",F_CASES))
                        for case in names}
            stages=[dict(id="_".join(c),result="PASS",exit_code=0,crash_files=[],build_hash=short,
                         fixture_unchanged=True,prepare_build_hash=short,
                         extension_group=membership.get(c[0]),
                         standard_history_exact=True,masked_undo_redo_exact=True,
                         retained_high_l0_hash_exact=True,original_grid_mask_hash_exact=True,
                         active_high_hash_changed=not c[0].endswith(("_full","_hidden","_zero")))
                    for c in operator_matrix_cases()]
            ordinary=dict(shared,binary_sha256=binary,scope="bse",opmatrix=True,
                          planned_cases=len(stages),stages=stages,native_undo_certified=True,
                          masked_operator_undo_certified=True,
                          extension_groups={g:dict(expected=n,observed=n,**{"pass":True})
                                            for g,n in (("D",23),("E",12),("F",20))})
            corrected=dict(shared,blender_sha256=binary,prepared_unchanged=True,
                           prepared_sha256="b"*64,bounded_corrected_undo_certified=True,
                           bounded_corrected_persistence_certified=True,
                           phases={p:dict(result="PASS",returncode=0,crash_files=[],input_unchanged=True,
                                          native=dict(result="PASS",phase=p,build_hash=short))
                                   for p in PHASES})
            self.assertEqual(validate(ordinary,corrected,source,binary)["result"],"PASS")
            a=copy.deepcopy(ordinary);a["stages"].pop()
            with self.assertRaises(ValueError):validate(a,corrected,source,binary)
            a=copy.deepcopy(ordinary);a["stages"][0]["crash_files"]=["crash.txt"]
            with self.assertRaises(ValueError):validate(a,corrected,source,binary)
            a=copy.deepcopy(ordinary);a["stages"][0]["build_hash"]="f"*12
            with self.assertRaises(ValueError):validate(a,corrected,source,binary)
            a=copy.deepcopy(ordinary)
            next(x for x in a["stages"] if x["id"].startswith("detail_high_native_hidden_"))[
                "active_high_hash_changed"]=True
            with self.assertRaises(ValueError):validate(a,corrected,source,binary)
            a=copy.deepcopy(ordinary)
            next(x for x in a["stages"] if x["extension_group"]=="E")["extension_group"]="F"
            with self.assertRaises(ValueError):validate(a,corrected,source,binary)
            b=copy.deepcopy(corrected);b["phases"]["publish_undo"]["returncode"]=7
            with self.assertRaises(ValueError):validate(ordinary,b,source,binary)
            b=copy.deepcopy(corrected);b["phases"]["publish_undo"]["input_unchanged"]=False
            with self.assertRaises(ValueError):validate(ordinary,b,source,binary)
            b=copy.deepcopy(corrected);b["blender_sha256"]="c"*64
            with self.assertRaises(ValueError):validate(ordinary,b,source,binary)
            b=copy.deepcopy(corrected);b["phases"]["publish_undo"]["native"]["build_hash"]=source[:10]
            with self.assertRaises(ValueError):validate(ordinary,b,source,binary)
            workflow=Path(".github/workflows/full-bse-sym01-native.yml").read_text()
            self.assertIn("--scope bse --opmatrix",workflow)
            self.assertIn("verify_full_bse_sym01_qualification.py",workflow)
            for name in ("run_full_bse_sym01_native.py","run_full_bse_sym01_corrected_native.py",
                         "full_bse_sym01_extended_matrix_native.py","verify_full_bse_sym01_qualification.py",
                         "full_bse_sym01_process.py"):
                compile((path/name).read_text(encoding="utf-8"),name,"exec")
        finally:
            sys.path.pop(0)

    def test_sym01_fixture_oracle_and_mask_matrix(self):
        import sys
        path = Path("doc/sculpt_extended/tests")
        sys.path.insert(0,str(path.resolve()))
        try:
            from run_full_bse_sym01_native import axis_fixture, oracle, DIRECTIONS, cycle, operator_matrix_cases
            from full_bse_sym01_mask_native import MASK_CASES, MASK_OPERATOR_CASES, MASK_UNDO_CASES, expected_positions
            self.assertEqual(len(DIRECTIONS),6)
            self.assertEqual(len(MASK_CASES),14)
            self.assertEqual(sum(2 if k in MASK_OPERATOR_CASES else 1
                                 for k in MASK_CASES),18)
            self.assertEqual(MASK_UNDO_CASES,{"shape_operator_undo","topology_operator_undo"})
            for axis in range(3):
                points, faces = axis_fixture(axis)
                for sign in (-1,1):
                    p, f = oracle(points,faces,axis,sign)
                    self.assertEqual(sum(p.values()),12)
                    self.assertEqual(sum(f.values()),10)
                    self.assertEqual(sum(x[axis] == 0 for x in p),4)
                    self.assertEqual(max(abs(x[axis]) for x in p),1.0 if sign<0 else 1.5)
                    self.assertNotEqual(cycle(list(next(iter(f)))),
                                        cycle(list(reversed(next(iter(f))))))
            matrix = operator_matrix_cases()
            self.assertEqual(len(matrix), 214)
            from full_bse_sym01_extended_matrix_native import (cases as extension_cases,
                D_CASES,E_CASES,F_CASES,transform,near)
            ext=extension_cases()
            self.assertEqual(len(ext),55)
            self.assertEqual([sum(k in group for k,_,_ in ext)
                              for group in (D_CASES,E_CASES,F_CASES)],[23,12,20])
            self.assertTrue(set(ext).issubset(set(matrix)))
            p=transform((1.,2.,3.),0.,(.25,-.375,.5))
            self.assertEqual(p,(1.25,1.625,3.5))
            self.assertTrue(near(transform((1.,0.,0.),1.5707963267948966,(0.,0.,0.)),(0.,1.,0.)))
            self.assertEqual({(c,d) for k,c,d in matrix if k == "standard_undo"},
                             {(c,d) for c in ("EDIT","SCULPT") for d in DIRECTIONS})
            from full_bse_sym01_multires_matrix_native import cases as multires_cases
            self.assertEqual(len(multires_cases()),16)
            self.assertEqual(sum(k.startswith("multires_") for k,_,_ in matrix),16)
            self.assertEqual(len(set(matrix)), len(matrix))
            self.assertEqual(sum(k.endswith("_operator_undo") for k,_,_ in matrix),24)
            self.assertEqual(sum(k.endswith("_operator_full") for k,_,_ in matrix),24)
            for d in DIRECTIONS:
                a = "XYZ".index(d[-1])
                sign = -1 if d.startswith("NEGATIVE") else 1
                pts,_ = axis_fixture(a)
                q = expected_positions(pts,.5,axis=a,sign=sign)
                self.assertEqual(sum(p!=v for p,v in zip(pts,q)),4)
                for p,v in zip(pts,q):
                    self.assertEqual(v[a], p[a] if p[a]*sign>=0 else (1.25 if sign<0 else -1.25))
                    self.assertTrue(all(p[j]==v[j] for j in range(3) if j!=a))
            points,_ = axis_fixture(0)
            q = expected_positions(points,.5)
            self.assertEqual(q[:8],tuple(points[:8]))
            self.assertTrue(all(x[0]==1.25 for x in q[8:]))
            q = expected_positions(points,1.,{8,9})
            self.assertEqual(q[8:10],tuple(points[8:10]))
            self.assertTrue(all(x[0]==1. for x in q[10:]))
        finally:
            sys.path.pop(0)

    def test_sep13e5f2b1_normal_stage_and_phase_parser(self):
        import sys
        path = Path("doc/sculpt_extended/tests")
        sys.path.insert(0, str(path.resolve()))
        try:
            from run_full_bse_separate_child_session import child_block, verify_stage_words
            text = "BSE_CHILD_BEGIN 1\na\nBSE_CHILD_END 1\nBSE_CHILD_BEGIN 17\nb\nBSE_CHILD_END 17"
            self.assertEqual(child_block(text, 1), "a")
            self.assertEqual(child_block(text, 17), "b")
            pre = "0"*19200
            post = pre[:9600] + "3f800000" + pre[9608:]
            block = "\n".join(f"[BSE_SEPARATE_SESSION_{k}] {v}" for k,v in
                              (("PRE_WORDS",pre),("POST_WORDS",post),("WORDS",post)))
            self.assertEqual(verify_stage_words(block, pre, 1), 1)
            with self.assertRaises(RuntimeError):
                verify_stage_words(block.replace("[BSE_SEPARATE_SESSION_WORDS] "+post,
                                                 "[BSE_SEPARATE_SESSION_WORDS] "+pre), pre, 1)
            with self.assertRaises(RuntimeError):
                verify_stage_words(block, post, 1)
        finally:
            sys.path.pop(0)
        src = Path("source/blender/modifiers/intern/MOD_multires.cc").read_text()
        self.assertIn("BKE_subdiv_ccg_update_normals(*full, full->faces.index_range(), nullptr, false)", src)

    def test_sep13e5f2b_child_session(self):
        src = Path("source/blender/modifiers/intern/MOD_multires.cc").read_text()
        block = src.split("static bool separate_session_ccg_oracle(", 1)[1].split(
            "static Mesh *multires_as_ccg(", 1)[0]
        for marker in ("BLENDER_MULTIRES_SEPARATE_CHILD_SESSION_V01", "child ? 16 : 32",
                       "child ? 1 : 2", "records * aliases", "samples = corners * 25",
                       "layer.residual_stage_num != records", "normal_mismatch == 0"):
            self.assertIn(marker, block)
        paint = Path("source/blender/blenkernel/intern/paint.cc").read_text()
        self.assertIn("BLENDER_MULTIRES_SEPARATE_CHILD_SESSION_V01", paint)
        self.assertIn("ccg->positions.size() == samples && ccg->normals.size() == samples", paint)
        for name in ("full_bse_separate_child_session_native.py",
                     "run_full_bse_separate_child_session.py",
                     "run_full_bse_separate_session_lifetime.py"):
            script = Path("doc/sculpt_extended/tests") / name
            compile(script.read_text(), str(script), "exec")

    def test_sep13e5f2a_child_object_eval(self):
        src = Path("source/blender/modifiers/intern/MOD_multires.cc").read_text()
        block = src.split("static Mesh *separate_corrected_mesh_eval_probe(", 1)[1].split(
            "static Mesh *modify_mesh(", 1)[0]
        for marker in ("child ? 4 : 8", "child ? 16 : 32", "child ? 9 : 18",
                       "child ? 1 : 2", "child ? 289 : 578", "child ? 256 : 512",
                       "layer.residual_stage_num != records", "BSE_SEPARATE_CHILD_MESH",
                       "mmd.sculpt_corner_ids_num != coarse_corners",
                       "grid_samples = coarse_corners * 25"):
            self.assertIn(marker, block)
        route = src.split("static Mesh *modify_mesh(", 1)[1]
        self.assertIn('std::getenv("BLENDER_MULTIRES_SEPARATE_CHILD_MESH_V01")', route)
        self.assertIn("mesh->faces_num == 4 && mesh->corners_num == 16", route)
        for name in ("full_bse_separate_child_object_native.py",
                     "run_full_bse_separate_child_object.py"):
            script = Path("doc/sculpt_extended/tests") / name
            compile(script.read_text(), str(script), "exec")

    def test_sep13c_corrected_object_mesh_eval_contract(self):
        src = Path("source/blender/modifiers/intern/MOD_multires.cc").read_text()
        block = src.split("static Mesh *separate_corrected_mesh_eval_probe(", 1)[1].split(
            "static Mesh *modify_mesh(", 1)[0]
        self.assertIn("ctx.object->mode != OB_MODE_OBJECT", block)
        self.assertIn("record.sample % side == 0", block)
        self.assertIn("displacement_bind_staged_corrections", block)
        self.assertIn("subdiv_to_mesh(descriptor.get()", block)
        self.assertIn("BKE_subdiv_to_ccg(*descriptor.release()", block)
        self.assertIn("equal_bits(high[i], a) && equal_bits(full[i], b)", block)
        self.assertIn("covered[i] != aliases", block)
        self.assertIn("region == 4 ? 4 : 2", block)
        self.assertIn("local.apply_bound_shared_residuals = corrected && shared", block)
        self.assertIn("ccg_settings.need_normal = shared", block)
        self.assertIn("const int coarse_corners = child ? 16 : 32", block)
        self.assertIn("const int grid_samples = coarse_corners * 25", block)
        self.assertIn("plain_ccg->positions.size() != grid_samples", block)
        self.assertIn("corrected_ccg->positions.size() != grid_samples", block)
        self.assertIn("shared && (plain_ccg->normals.size() != grid_samples", block)
        self.assertIn("corrected_ccg->normals.size() != grid_samples", block)
        self.assertIn("BSE_SEPARATE_SHARED_REFERENCE", block)
        self.assertIn("reason=surface_parity", block)
        self.assertIn("collect(layer.axis_stage[i], false)", block)
        self.assertIn("collect(layer.residual_stage[i], seam)", block)
        self.assertIn("!on_seam && !(equal_bits", block)
        self.assertIn("BSE_SEPARATE_AXIS_SEAM_REJECT", src)
        self.assertIn("BSE_SEPARATE_MESH_%s_EVAL", block)
        native = Path("source/blender/blenkernel/intern/subdiv_mesh.cc").read_text()
        self.assertIn("eval_bound_multires_residual_rc2(subdiv, ptex_face_index", native)
        self.assertIn("it->sum[a] / double(count)", native)
        self.assertIn("shared_residuals.reserve(subdiv->rc2_bound_residuals.size())", native)
        self.assertIn("if (!subdiv_context.shared_residual_valid)", native)
        self.assertIn("bool apply_bound_shared_residuals = false", Path(
            "source/blender/blenkernel/BKE_subdiv_mesh.hh").read_text())
        self.assertIn("changed_vertices[grid_to_vertex[slot]]", block)
        self.assertIn("equal_bits(high[i], full[i]) == expected", block)
        self.assertIn("foreach_subdiv_geometry(topology.get()", block)
        self.assertIn("map.high_corners[loop_i] != vertex_i", block)
        self.assertIn("map.full_corners[loop_i] != vertex_i", block)
        self.assertIn("distance_squared(full[i], corrected_ccg->positions[slot])", block)
        self.assertIn("std::find(covered.begin(), covered.end(), 0)", block)
        self.assertNotIn("surface_matches", block)
        self.assertIn("G.background && mesh_probe", src)
        self.assertIn("result=REFUSED publish=0", src)
        script = Path("doc/sculpt_extended/tests/full_bse_separate_corrected_mesh_eval.py")
        compile(script.read_text(), str(script), "exec")

    def test_sep13e5f1_persisted_read_only_oracle(self):
        src = Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        block = src.split("static bool mesh_separate_persisted_snapshot(", 1)[1].split(
            "static wmOperatorStatus edbm_separate_exec(", 1)[0]
        for marker in ("mesh_separate_checkpoint_words", "displacement_bind_staged_corrections",
                       "ccg_settings.need_normal = true", "ccg->positions", "ccg->normals",
                       "ids[i] != i + 1", "BSE_SEPARATE_RAW", "BSE_SEPARATE_HR"):
            self.assertIn(marker, block)
        self.assertNotIn("BKE_mesh_runtime_clear_cache", block)
        self.assertNotIn("DEG_id_tag_update", block)
        entry = src.split("static wmOperatorStatus edbm_separate_exec(", 1)[1]
        early = entry.split("bool changed_multi = false;", 1)[0]
        self.assertIn("type == MESH_SEPARATE_LOOSE", early)
        self.assertIn("return OPERATOR_CANCELLED", early)
        for name in ("full_bse_separate_persisted_native.py", "run_full_bse_separate_persisted.py"):
            script = Path("doc/sculpt_extended/tests") / name
            compile(script.read_text(), str(script), "exec")

    def test_sep13e5e_terminal_after_writer(self):
        src = Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        block = src.split("static bool mesh_separate_main_rehearsal(", 1)[1].split(
            "static wmOperatorStatus edbm_separate_exec(", 1)[0]
        self.assertLess(block.index("cow_mesh->runtime->edit_mesh.reset()"),
                        block.index("mesh->runtime->edit_mesh.reset();"))
        self.assertIn("old_edit.use_count() != 2", block)
        terminal = block.split("if (!terminal) return finish(0);", 1)[1]
        tokens = ("ED_undo_layered_separate_commit(C,", "finish(7)",
                  "tx.finished = true", "pair.remaining.release()",
                  "pair.second.release()", "child.release()",
                  "BKE_editmesh_free_data(old_edit.get())", "old_edit->bm = nullptr",
                  "*committed = true")
        self.assertEqual(sorted(terminal.index(x) for x in tokens),
                         [terminal.index(x) for x in tokens])
        editor = Path("source/blender/editors/undo/ed_undo.cc").read_text()
        push = editor.split("void ED_undo_push_op(", 1)[1].split("void ED_undo_grouped_push_op", 1)[0]
        self.assertLess(push.index("OP_BSE_SEPARATE_COMMITTED"),
                        push.index("OP_BSE_SEPARATE_MEMFILE"))
        mem = Path("source/blender/editors/undo/memfile_undo.cc").read_text()
        encode = mem.split("static bool memfile_undosys_step_encode(", 1)[1].split(
            "static int memfile_undosys_step_id_reused_cb", 1)[0]
        self.assertLess(encode.index("BKE_memfile_undo_encode"),
                        encode.index("us->separate_edit_object_uid = separate_pending_edit_mark.object_uid"))
        decision = mem.split("bool ED_memfile_separate_commit(", 1)[1].split(
            "eUndoPushReturn ED_memfile_separate_post_retry_probe", 1)[0]
        for marker in ("BLO_memfile_late_failure_probe_begin()", "before.capture(*stack)",
                       "BKE_undosys_step_push_with_type", "before.bytes == after.bytes",
                       "result & UNDO_PUSH_RET_SUCCESS"):
            self.assertIn(marker, decision)
        for name in ("full_bse_separate_commit_native.py", "run_full_bse_separate_commit.py"):
            script = Path("doc/sculpt_extended/tests") / name
            compile(script.read_text(), str(script), "exec")

    def test_sep13e5cd_real_main_rollback(self):
        src = Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        block = src.split("static bool mesh_separate_main_rehearsal(", 1)[1].split(
            "static wmOperatorStatus edbm_separate_exec(", 1)[0]
        self.assertIn("BKE_object_try_free_derived_caches(evaluated)", block)
        self.assertIn("~Transaction()", block)
        self.assertIn("eMesh_Flag old_flags", block)
        self.assertIn("child_owner.release()", block)
        self.assertIn("second_owner.release()", block)
        self.assertNotIn("BKE_main_new()", block)
        self.assertNotIn("BKE_object_free_derived_caches(", block)
        self.assertLess(block.index("BKE_object_try_free_derived_caches(evaluated)"),
                        block.index("mesh->runtime->edit_mesh.reset();"))
        self.assertLess(block.index("mesh_separate_exchange_geometry_owners(*mesh, *pair.first)"),
                        block.index("BKE_libblock_management_main_add(main, pair.second.get())"))
        self.assertLess(block.index("BKE_libblock_management_main_add(main, child.get())"),
                        block.index("BKE_collection_object_add_notest(main, collection, child.get())"))
        for marker in ("old_offsets", "old_attributes", "old_layers", "old_binding",
                       "equal(*mesh, *mmd, original_bytes)", "return finish(0)"):
            self.assertIn(marker, block)
        script = Path("doc/sculpt_extended/tests/run_full_bse_separate_main_rehearsal.py")
        compile(script.read_text(), str(script), "exec")

    def test_sep13e5b_checkpoint_before_preparation(self):
        src = Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        block = src.split("static bool mesh_separate_checkpoint_probe(", 1)[1].split(
            "static wmOperatorStatus edbm_separate_exec(", 1)[0]
        self.assertLess(block.index("mesh_separate_checkpoint_words(*mesh, *mmd, before)"),
                        block.index("ED_undo_layered_separate_begin(C)"))
        self.assertLess(block.index("ED_undo_layered_separate_begin(C)"),
                        block.index("BKE_view_layer_array_from_bases_in_edit_mode_unique_data("))
        self.assertIn("before != after", block)
        self.assertIn("mesh_separate_checkpoint_idle(C, current)", block)
        idle = src.split("static bool mesh_separate_checkpoint_idle(", 1)[1].split(
            "static bool mesh_separate_checkpoint_probe(", 1)[0]
        for marker in ("DEG_is_evaluating(graph)", "DEG_get_evaluated(graph, &object)",
                       "BKE_object_get_evaluated_mesh_no_subsurf_unchecked(evaluated)",
                       "evaluated->runtime->editmesh_eval_cage", "!ss->subdiv_ccg",
                       "!ss->multires_mutation_probe.batch_active()"):
            self.assertIn(marker, idle)
        self.assertNotIn("BKE_object_free_derived_caches", idle)
        entry = src.split("static wmOperatorStatus edbm_separate_exec(", 1)[1]
        self.assertLess(entry.index("mesh_separate_checkpoint_probe(C,"),
                        entry.index("mesh_separate_prepare_selected_probe("))
        for name in ("full_bse_separate_checkpoint_native.py", "run_full_bse_separate_checkpoint.py"):
            script = Path("doc/sculpt_extended/tests") / name
            compile(script.read_text(), str(script), "exec")

    def test_sep13e5a_prepared_pair_handoff(self):
        src = Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        owner = src.split("struct SeparatePreparedPair {", 1)[1].split(
            "static bool mesh_separate_prepared_pair_valid(", 1)[0]
        self.assertIn("SeparatePreparedPair(const SeparatePreparedPair &) = delete", owner)
        self.assertIn("clear(second_payload)", owner)
        self.assertIn("clear(first_payload)", owner)
        transfer = src.split("static bool mesh_separate_native_transfer_probe(", 1)[1].split(
            "/* SEP09H1:", 1)[0]
        for a, b in zip(("std::make_unique<SeparatePreparedPair>()",
                        "ledger.release_all_to_owner()", "exchange.stage = 0",
                        "storage::exchange_separate_companion_payload(target_first_mmd, handoff->first_payload)",
                        "handoff->remaining.reset(remaining_owner.release())"),
                       ("ledger.release_all_to_owner()", "exchange.stage = 0",
                        "storage::exchange_separate_companion_payload(target_first_mmd, handoff->first_payload)",
                        "handoff->remaining.reset(remaining_owner.release())",
                        "*prepared = std::move(handoff)")):
            self.assertLess(transfer.index(a), transfer.index(b))
        entry = src.split("static wmOperatorStatus edbm_separate_exec(", 1)[1]
        self.assertLess(entry.index("mesh_separate_prepare_selected_probe("),
                        entry.index("mesh_separate_prepared_pair_valid("))
        self.assertLess(entry.index("mesh_separate_prepared_pair_valid("),
                        entry.index("prepared.reset()"))
        consumer = src.split("static bool mesh_separate_prepared_pair_valid(", 1)[1].split(
            "/* SEP10C/D:", 1)[0]
        for marker in ("pair.source_words", "pair.first_words", "pair.second_words",
                       "separate_channel_subset_matches", "separate_source_ownership_valid",
                       "mesh_separate_verify_detached_flush"):
            self.assertIn(marker, consumer)

    def test_sep13e2_private_ccg_retirement_contract(self):
        src = Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        block = src.split("static bool mesh_separate_private_ccg_retire(", 1)[1].split(
            "static bool mesh_separate_correction_words(", 1)[0]
        self.assertIn("ccg_settings.need_normal = true", block)
        self.assertIn("displacement_bind_staged_corrections", block)
        self.assertIn("observed != *expected", block)
        self.assertIn("Tree::from_grids(mesh, *ccg)", block)
        self.assertIn("covered[grid]++", block)
        self.assertIn("point[axis] < bounds.min[axis]", block)
        self.assertIn("tree.reset()", block)
        self.assertLess(block.index("tree.reset()"), block.index("BKE_mesh_runtime_clear_cache(&mesh)"))
        self.assertIn("ccg_alive=1", block)
        self.assertIn("mesh.runtime->subdiv_ccg = std::move(ccg)", block)
        self.assertIn("BKE_mesh_runtime_clear_cache(&mesh)", block)
        self.assertIn("state->alive.load", block)
        self.assertIn('"restored", observed, &old_ccg_words', src)
        self.assertIn('"first", observed_first_ccg, &first_ccg_words', src)
        self.assertIn('"second", observed_second_ccg, &second_ccg_words', src)
        for name in ("run_full_bse_separate_native_campaign.py",
                     "run_full_bse_separate_boundary_transactions.py"):
            script = Path("doc/sculpt_extended/tests") / name
            compile(script.read_text(), str(script), "exec")

    def test_sep13b_sparse_correction_rollback_contract(self):
        src = Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        helper = src.split("static bool mesh_separate_correction_words(", 1)[1].split(
            "static bool mesh_separate_cumulative_transaction_probe(", 1)[0]
        self.assertIn("separate_source_ownership_valid(mesh, mmd)", helper)
        self.assertIn("std::memcmp(grid.disps[record.sample], record.high", helper)
        self.assertIn("records > 4096", helper)
        self.assertIn("real(record.tangent_z)", helper)
        self.assertIn("for (float value : record.low) real(value)", helper)
        block = src.split("static bool mesh_separate_cumulative_transaction_probe(", 1)[1].split(
            "/* SEP10C/D:", 1)[0]
        self.assertIn("observed == expected", block)
        self.assertIn("correction_matches(live_mesh, live_payload, source_words)", block)
        self.assertIn("correction_matches(source_snapshot, *original_mod, source_words)", block)
        self.assertIn("correction_matches(first, first_payload, first_words)", block)
        self.assertIn("correction_matches(second, second_payload, second_words)", block)
        self.assertIn("live_wrapper.use_count() == live_wrapper_users", block)
        self.assertIn("correction_rollback_step=%d", block)

    def test_sep13a_corrected_fixture_contract(self):
        root = Path("doc/sculpt_extended/tests")
        for name in ("full_bse_separate_corrected_fixture.py",
                     "run_full_bse_separate_corrected_bootstrap.py"):
            script = root / name
            compile(script.read_text(), str(script), "exec")
        src = Path("source/blender/modifiers/intern/MOD_multires.cc").read_text()
        block = src.split("static void separate_fixture_corrections(", 1)[1].split(
            "static void blend_write(", 1)[0]
        self.assertIn("!G.background", block)
        self.assertIn("BSE_SEPARATE_CORRECTED_FIXTURE", block)
        self.assertIn("residual_stage_set_detached", block)
        self.assertIn("axis_stage_set_detached", block)
        self.assertIn("std::memcmp(r.high", block)
        self.assertIn("std::memcmp(a.high", block)
        self.assertIn("publish=0", block)
        self.assertIn("if (!BLO_read_data_is_undo(reader)) {\n    separate_fixture_corrections(*mmd);", src)
        self.assertIn('if args.corrected_template:', (root / "full_bse_separate_seed_native.py").read_text())

    def test_separate_native_campaign_rejects_false_receipts(self):
        import runpy
        kit=runpy.run_path("doc/sculpt_extended/tests/run_full_bse_separate_native_campaign.py")
        validate=kit["validate_case"]
        def log(*markers):
            return "\n".join("[BSE_SEPARATE] "+m for m in markers)
        receipt=dict(visible_state_unchanged=True, cumulative_fail_after=None,
                     result=kit["EXPECTED_SUCCESS"], required_cumulative_log=kit["SUCCESS"],
                     required_old_payload_log=kit["OLD"], required_edit_journal_log=kit["EDIT_JOURNAL"],
                     required_cache_log=kit["CACHE"])
        markers=(kit["TRANSFER"],kit["FLUSH"],kit["SUCCESS"],kit["OLD"],kit["HANDOFF"],kit["EDIT_JOURNAL"],kit["CACHE"])
        self.assertEqual(validate(0,receipt,log(*markers),None),[])
        for mode, prefix in (("numeric", "low_solve"), ("carry", "carry")):
            corrected = dict(receipt, mode=mode)
            children = tuple(f"{prefix}_child={i} full_exact=1 muted_exact=1 channels_exact=1 publish=0"
                             for i in (0, 1))
            restored = "correction_rollback_step=0 source_exact=1 old_exact=1 children_exact=1 publish=0"
            self.assertEqual(validate(0, corrected, log(*children,restored,*markers), None, mode=mode), [])
            self.assertTrue(validate(0, corrected, log(*children,*markers), None, mode=mode))
            self.assertTrue(validate(0, corrected, log(restored,*markers), None, mode=mode))
            self.assertTrue(validate(0, corrected, log(*reversed(children),restored,*markers), None, mode=mode))
            self.assertTrue(validate(0, corrected, log(*children,*children,restored,*markers), None, mode=mode))
            self.assertTrue(validate(0, corrected, log(*children,restored.replace("old_exact=1","old_exact=0"),*markers), None, mode=mode))
        self.assertTrue(validate(0,receipt,log(*markers[:-1]),None))
        self.assertTrue(validate(1,receipt,log(*markers),None))
        self.assertTrue(validate(0,receipt,log(*markers,"publish=1"),None))
        for i in range(1,8):
            fault=f"cumulative_fault_after={i} rollback=1 publish=0"
            edit_fault=f"cumulative_edit_rollback_after={i} old_wrapper_restored=1 publish=0"
            refusal=dict(visible_state_unchanged=True,cumulative_fail_after=i,
                         result=kit["REFUSAL"],required_fault_log=fault,
                         required_edit_rollback_log=edit_fault if i >= 2 else None,
                         required_cache_rollback_log=f"cumulative_cache_rollback_after={i} full_cache_rebuilt=1 publish=0")
            valid=[kit["TRANSFER"],kit["FLUSH"],fault,refusal["required_cache_rollback_log"]]+([edit_fault] if i >= 2 else [])
            self.assertEqual(validate(0,refusal,log(*valid),i),[])
            self.assertTrue(validate(0,refusal,log(kit["TRANSFER"],kit["FLUSH"]),i))
            self.assertTrue(validate(0,refusal,log(*valid,kit["HANDOFF"]),i))
            if i >= 2:
                self.assertTrue(validate(0,refusal,log(*valid[:-1]),i))
            for mode, prefix in (("numeric", "low_solve"), ("carry", "carry")):
                corrected = dict(refusal, mode=mode)
                children = tuple(f"{prefix}_child={j} full_exact=1 muted_exact=1 channels_exact=1 publish=0"
                                 for j in (0, 1))
                restored = f"correction_rollback_step={i} source_exact=1 old_exact=1 children_exact=1 publish=0"
                self.assertEqual(validate(0, corrected, log(*children, restored, *valid), i, mode=mode), [])
                self.assertTrue(validate(0, corrected, log(*children, *valid), i, mode=mode))
                self.assertTrue(validate(0, corrected, log(*children, restored, restored, *valid), i, mode=mode))
                wrong_step = restored.replace(f"step={i} ", "step=0 ")
                self.assertTrue(validate(0, corrected, log(*children, wrong_step, *valid), i, mode=mode))
                for field in ("source_exact", "old_exact", "children_exact"):
                    wrong = restored.replace(field + "=1", field + "=0")
                    self.assertTrue(validate(0, corrected, log(*children, wrong, *valid), i, mode=mode))

    def test_separate_automatic_edit_undo_receipt_gate(self):
        import runpy
        kit = runpy.run_path("doc/sculpt_extended/tests/run_full_bse_separate_native_campaign.py")
        validate = kit["validate_edit_undo"]
        receipt = dict(result="PASS_AUTOMATIC_EDIT_MEMFILE", original_id_survived=True,
                       cycles=[dict(cycle=i, undo="PASS", redo="PASS") for i in (1, 2, 3)],
                       before={"objects": {"Original": {}}},
                       after={"objects": {"Original": {}, "Child": {}}})
        receipt["restorations"] = [
            dict(direction=direction, cycle=i, context_mode="EDIT_MESH", exact=True,
                 differences=[], observed=receipt[state])
            for i in (1, 2, 3) for direction, state in (("Undo", "before"), ("Redo", "after"))]
        markers = ["[BSE_SEPARATE_UNDO] pre_memfile=1 publish=0",
                   "[BSE_SEPARATE_UNDO] post_memfile=1",
                   "BSE_SEPARATE_AUTOMATIC_EDIT_UNDO PASS"]
        restore = [f"[BSE_SEPARATE_EDIT_RESTORE] direction={d} restored=1"
                   for _ in range(3) for d in (-1, 1)]
        def log(lines):
            result = list(lines)
            if markers[2] in result:
                index = result.index(markers[2])
                result[index:index] = restore
            return "\n".join(result)
        self.assertEqual(validate(0, receipt, log(markers)), [])
        self.assertTrue(validate(0, receipt, "\n".join(markers)))
        self.assertTrue(validate(0, dict(receipt, restorations=receipt["restorations"][:-1]), log(markers)))
        wrong = [dict(w) for w in receipt["restorations"]]
        wrong[0]["observed"] = receipt["after"]
        self.assertTrue(validate(0, dict(receipt, restorations=wrong), log(markers)))
        wrong = [dict(w) for w in receipt["restorations"]]
        wrong[0]["context_mode"] = "OBJECT"
        self.assertTrue(validate(0, dict(receipt, restorations=wrong), log(markers)))
        self.assertTrue(validate(0, receipt, log(markers).replace("restored=1", "restored=0", 1)))
        self.assertTrue(validate(0, receipt, log(markers[1:])))
        self.assertTrue(validate(0, receipt, log([markers[1], markers[0], markers[2]])))
        self.assertTrue(validate(0, receipt, log(markers + [markers[1]])))
        self.assertTrue(validate(0, receipt, log(markers + ["[BSE_SEPARATE_UNDO] post_memfile=0"])))
        self.assertTrue(validate(1, receipt, log(markers)))
        self.assertTrue(validate(0, dict(receipt, cycles=receipt["cycles"][:2]), log(markers)))
        self.assertTrue(validate(0, dict(receipt, original_id_survived=False), log(markers)))
        retry_receipt = dict(receipt, retry_requested=True)
        refusal = "[BSE_SEPARATE_UNDO_RETRY] late_matches=7 refused=1 history_exact=1 redo_retained=1"
        retry = "[BSE_SEPARATE_UNDO_RETRY] retry_committed=1 redo_retired=1"
        ordered = [markers[0], refusal, retry, markers[1], markers[2]]
        self.assertEqual(validate(0, retry_receipt, log(ordered), True), [])
        self.assertTrue(validate(0, retry_receipt, log(ordered), False))
        self.assertTrue(validate(0, retry_receipt, log(markers), True))
        self.assertTrue(validate(0, retry_receipt, log([markers[0], retry, refusal, markers[1], markers[2]]), True))
        self.assertTrue(validate(0, retry_receipt, log([markers[0], refusal.replace("history_exact=1", "history_exact=0"), retry, markers[1], markers[2]]), True))
        self.assertTrue(validate(0, retry_receipt, log([markers[0], refusal.replace("late_matches=7", "late_matches=0"), retry, markers[1], markers[2]]), True))
        probe = Path("doc/sculpt_extended/tests/full_bse_separate_edit_undo_native.py")
        src = probe.read_text()
        compile(src, str(probe), "exec")
        tail = src.split('done(bpy.ops.mesh.separate("EXEC_DEFAULT", True', 1)[1]
        self.assertNotIn("bpy.ops.ed.undo_push(", tail)
        self.assertNotIn("bpy.ops.object.mode_set(", tail)
        self.assertIn('compare_restored(report, before, "Undo", index)', tail)
        self.assertIn('compare_restored(report, after, "Redo", index)', tail)
        compare = src.split("def compare_restored(", 1)[1].split("def main(", 1)[0]
        self.assertIn('witness["exact"] = observed == expected', compare)
        self.assertIn('require(witness["exact"]', compare)
        self.assertIn('witness["observed"] = observed', compare)

    def test_separate_late_post_retry_requires_exact_history(self):
        src = Path("source/blender/editors/undo/memfile_undo.cc").read_text()
        witness = src.split("struct SeparatePostHistoryWitness {", 1)[1].split("eUndoPushReturn ED_memfile_separate_post_retry_probe(", 1)[0]
        self.assertLess(witness.index("step.type != BKE_UNDOSYS_TYPE_MEMFILE"), witness.index("reinterpret_cast<const MemFileUndoStep"))
        self.assertIn("chunk.is_identical_future", witness)
        self.assertIn("bytes.insert(bytes.end()", witness)
        retry = src.split("eUndoPushReturn ED_memfile_separate_post_retry_probe(", 1)[1].split("void ED_memfile_undosys_type(", 1)[0]
        self.assertLess(retry.index("before.capture(*stack)"), retry.index("BLO_memfile_late_failure_probe_begin()"))
        self.assertIn("before.fields == after.fields", retry)
        self.assertIn("before.bytes == after.bytes", retry)
        self.assertLess(retry.index("!refused || !matches || !exact"), retry.index("const eUndoPushReturn second"))
        self.assertIn("bmain->use_memfile_full_barrier = true", retry)
        self.assertNotIn("BKE_memfile_undo_decode(", retry)
        editor = Path("source/blender/editors/undo/ed_undo.cc").read_text()
        self.assertIn('BLENDER_MULTIRES_SEPARATE_POST_RETRY_V01', editor)
        self.assertIn("push_retval = ED_memfile_separate_post_retry_probe(C, str)", editor)

    def test_layered_separate_global_undo_checkpoint_contract(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        entry=src.split("static wmOperatorStatus edbm_separate_exec(",1)[1].split("void MESH_OT_separate",1)[0]
        self.assertIn("BLENDER_MULTIRES_SEPARATE_MEMFILE_V01",entry)
        self.assertLess(entry.index("mesh_separate_correction_preflight("),entry.index("ED_undo_layered_separate_begin(C)"))
        self.assertLess(entry.index("ED_undo_layered_separate_begin(C)"),entry.index("changed = mesh_separate_selected("))
        self.assertIn("bases.size() != 1",entry)
        self.assertIn("op->flag |= OP_BSE_SEPARATE_MEMFILE",entry)
        self.assertLess(entry.index("if (changed_multi)"),entry.index("op->flag |= OP_BSE_SEPARATE_MEMFILE"))
        undo=read("intern/undo_system.cc")
        pair=undo.split("static bool undosys_native_step_pair_memfile(",1)[1].split("const UndoType *BKE_undosys_step_push_type",1)[0]
        self.assertIn("ustack->step_active->type != native_type",pair)
        self.assertIn("BKE_UNDOSYS_TYPE_EDIT_MESH",pair)
        self.assertIn("BKE_UNDOSYS_TYPE_SCULPT",pair)
        self.assertIn("while (future.first)",pair)
        self.assertIn("native->skip = true",pair)
        editor=Path("source/blender/editors/undo/ed_undo.cc").read_text()
        self.assertIn("wm->op_undo_depth != 1",editor)
        self.assertIn("BKE_undosys_editmesh_step_pair_memfile(ustack, C)",editor)
        push=editor.split("void ED_undo_push_op(",1)[1].split("void ED_undo_grouped_push_op",1)[0]
        self.assertIn("op->flag &= ~OP_BSE_SEPARATE_MEMFILE",push)
        self.assertIn("bmain->use_memfile_full_barrier = true",push)
        self.assertIn("ed_undo_push_typed(C, op->type->name, BKE_UNDOSYS_TYPE_MEMFILE, op->reports)",push)
        self.assertIn("Separate changed the scene but its global Undo checkpoint failed",editor)
        typed = editor.split("static void ed_undo_push_typed(", 1)[1].split("void ED_undo_push(", 1)[0]
        self.assertLess(typed.index("stack->step_active->type != BKE_UNDOSYS_TYPE_MEMFILE"),
                        typed.index("BKE_undosys_step_push_with_type("))
        self.assertIn("stack->group_level != 0", typed)
        self.assertIn("separate_post_failure();", typed)

    def test_separate_main_native_usercount_transition_contract(self):
        src=Path("source/blender/blenkernel/intern/lib_id.cc").read_text()
        add=src.split("void BKE_libblock_management_main_add(",1)[1].split("void BKE_libblock_management_main_remove(",1)[0]
        enable=src.split("void BKE_libblock_management_usercounts_set(",1)[1].split("void BKE_libblock_management_usercounts_clear(",1)[0]
        disable=src.split("void BKE_libblock_management_usercounts_clear(",1)[1].split("void BKE_main_id_tag_listbase(",1)[0]
        self.assertIn("BKE_libblock_management_usercounts_set(bmain, id)",add)
        self.assertLess(enable.index("id->tag &= ~ID_TAG_NO_USER_REFCOUNT"),enable.index("libblock_management_us_plus"))
        self.assertIn("(id->tag & ID_TAG_NO_MAIN) == 0",disable)
        self.assertLess(disable.index("libblock_management_us_min"),disable.index("id->tag |= ID_TAG_NO_USER_REFCOUNT"))
        native=Path("source/blender/blenkernel/intern/lib_id_test.cc").read_text()
        self.assertIn("detached_usercounts_and_main_roundtrip",native)
        self.assertIn("material_users + 3",native)
        self.assertIn("first_users + 1",native)

    def test_separate_native_api_and_strict_extent_audit(self):
        src=Path("source/blender/blenkernel/intern/multires_sculpt_layers.cc").read_text()
        inv=src.split("multires_owner::Inventory inspect_storage(",1)[1].split("void initialize_layer_grids(",1)[0]
        for marker in ("MEM_allocN_len(grid.hidden) < bytes",
                       "MEM_allocN_len(layer.base_deltas)",
                       "MEM_allocN_len(grid.colors) < sites * sizeof(float[4])",
                       "MEM_allocN_len(grid.ids) < sites * sizeof(int)",
                       "!axis_stage_valid(layer) || !residual_stage_valid(layer)"):
            self.assertIn(marker,inv)
        self.assertIn("(sites+7)/8, true",inv) # Logical bitmap accounting.
        channels=src.split("bool separate_channel_subset_matches(",1)[1].split("bool separate_correction_storage_plan(",1)[0]
        self.assertIn("static_cast<const MultiresSculptLayer *>(source.sculpt_layers.first)",channels)
        self.assertIn("static_cast<const MultiresSculptLayer *>(child.sculpt_layers.first)",channels)
        self.assertIn("static_cast<const MultiresColorAttribute *>(source.sculpt_color_attributes.first)",channels)
        self.assertIn("static_cast<const MultiresColorAttribute *>(child.sculpt_color_attributes.first)",channels)
        reshape=Path("source/blender/blenkernel/intern/multires_reshape.cc").read_text()
        low=reshape.split("bool bke::multires_layers::separate_corrected_low_probe(",1)[1].split("const char *multiresModifier_conform_layers(",1)[0]
        self.assertIn("static_cast<const MultiresSculptLayer *>(source.sculpt_layers.first)",low)
        self.assertIn("static_cast<MultiresSculptLayer *>(child.sculpt_layers.first)",low)
        editor=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        probe=editor.split("static const char *mesh_separate_prepare_selected_probe(",1)[1].split("static wmOperatorStatus edbm_separate_exec(",1)[0]
        self.assertLess(probe.index("std::memcmp(stored.data, live_mask->data, mask_bytes)"),probe.index("BM_mesh_copy(&live_bm)"))

    def test_separate_native_low_response_probe(self):
        src=Path("source/blender/blenkernel/intern/multires_reshape.cc").read_text()
        probe=src.split("bool bke::multires_layers::separate_corrected_low_probe(",1)[1].split("const char *multiresModifier_conform_layers(",1)[0]
        for marker in ("!prior.axis.empty()", "source.sculpt_layers.count() != 1",
                       "storage::same_record(expected, prior.low[retained++])",
                       "displacement_raw_read_slots_rc2(", "solve::response_rhs(original_raw, baseline, rhs)",
                       "solve::propose_coupled_low(matrix, rhs_values, values)",
                       "displacement_raw_layer_response_stable01("):
            self.assertIn(marker,probe)
        self.assertLess(probe.index("before.reset();"),probe.index("stage_guard.install(layer.residual_stage"))
        self.assertLess(probe.index("after.reset();"),probe.index("stage_guard.install(layer.residual_stage"))
        self.assertLess(probe.index("solve::response_matches(w.expected_low, actual)"),
                        probe.index("BKE_subdiv_to_ccg("))
        self.assertIn("std::adjacent_find(new_sorted.begin()",probe)
        self.assertIn("std::find(visited.begin(), visited.end(), false)",probe)
        self.assertLess(probe.index("displacement_raw_read_slots_rc2(*before"),probe.index("solve::propose_coupled_low("))
        self.assertIn("for (bool muted : {false, true})",probe)
        self.assertIn("old_view.sculpt_layers = {};",probe)
        self.assertIn("new_view.sculpt_layers = {};",probe)
        self.assertIn("response::exact(f3(original->positions",probe)
        editor=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        corrected=editor.split("if (corrected) {",1)[1].split("Object source_before = dna::shallow_copy(object);",2)[1]
        self.assertIn("copy_separate_private_subset(candidate, *mmd,",corrected)
        self.assertIn("child_index == 0 ? first_ids : second_ids, true, live_pages, candidate_ledger)",corrected)
        self.assertNotIn("MEM_SAFE_DELETE(layer.residual_stage);",corrected)
        kernel=Path("source/blender/blenkernel/intern/multires_sculpt_layers.cc").read_text()
        layer_copy=kernel.split("static void copy_layer(",1)[1].split("MultiresSculptLayer *clone_detached(",1)[0]
        self.assertIn("const bool omit_corrections = false",layer_copy)
        self.assertLess(layer_copy.index("dst.residual_stage_num = 0;"),layer_copy.index("if (!omit_corrections)"))
        self.assertLess(layer_copy.index("dst.axis_stage_num = 0;"),layer_copy.index("if (!omit_corrections)"))
        self.assertIn("copy_impl(dst, src, false, false, omit_corrections, retained.as_span(), &journal);",kernel)
        self.assertIn("retained && !omit_high && src.disps[i].disps",layer_copy)
        self.assertIn("retained && src.disps[i].hidden",layer_copy)
        subset=kernel.split("bool copy_separate_private_subset(",1)[1].split("void copy_rc2_private_without_high(",1)[0]
        self.assertLess(subset.index("found != selected_ids.size()"),subset.index("copy_impl(dst,"))
        self.assertIn("std::binary_search(selected_ids.begin(), selected_ids.end(),",subset)
        self.assertIn("separate_corrected_low_probe(*source_mesh, *mmd",corrected)
        self.assertIn("return \"Separate Low solve probe validated both children; publication is not yet available\";",corrected)
        kit=Path("doc/sculpt_extended/tests/full_bse_separate_corrected_probe.py")
        compile(kit.read_text(),str(kit),"exec")

    def test_separate_axis_multilayer_carry_native_witnesses(self):
        src=Path("source/blender/blenkernel/intern/multires_reshape.cc").read_text()
        probe=src.split("bool bke::multires_layers::separate_corrected_carry_probe(",1)[1].split("bool bke::multires_layers::separate_corrected_low_probe(",1)[0]
        for marker in ("storage::same_axis_record(expected", "storage::same_record(expected",
                       "std::memcmp(b.disps[sample], high", "used_plans != plans.size()",
                       "stage_guard.install(next.axis_stage", "stage_guard.install(next.residual_stage",
                       "displacement_bind_staged_corrections(*eval, mesh, mmd)",
                       "std::vector<MultiresSculptLayer> ol(count), nl(count)",
                       "exact_low(al, bl)", "BKE_subdiv_to_ccg(",
                       "storage::separate_carry_witnesses(count, witnesses)",
                       "verify(w.isolated, w.omitted, w.strength, w.plain)"):
            self.assertIn(marker,probe)
        self.assertLess(probe.index("stage_guard.install(next.axis_stage"),probe.index("auto before = evaluator("))
        self.assertLess(probe.index("stage_guard.install(next.residual_stage"),probe.index("auto before = evaluator("))
        editor=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        corrected=editor.split("if (corrected) {",1)[1].split("Object source_before = dna::shallow_copy(object);",2)[1]
        self.assertNotIn("MEM_SAFE_DELETE(layer.axis_stage);",corrected)
        self.assertIn("copy_separate_private_subset(candidate, *mmd,",corrected)
        self.assertIn("child_index == 0 ? first_ids : second_ids, true, live_pages, candidate_ledger)",corrected)
        self.assertIn("separate_corrected_carry_probe(",corrected)
        self.assertIn('return "Separate carry probe validated both children; publication is not yet available";',corrected)
        kit=Path("doc/sculpt_extended/tests/full_bse_separate_corrected_probe.py")
        self.assertIn('mode.add_argument("--carry"',kit.read_text())
        compile(kit.read_text(),str(kit),"exec")

    def test_separate_hr_channels_and_independent_pages(self):
        src=Path("source/blender/blenkernel/intern/multires_sculpt_layers.cc").read_text()
        verify=src.split("bool separate_channel_subset_matches(",1)[1].split("bool separate_correction_storage_plan(",1)[0]
        for marker in ("Binding::Matched", "source.sculpt_corner_ids == child.sculpt_corner_ids",
                       "a != b && MEM_allocN_len(a)", "std::memcmp(a, b, bytes) == 0",
                       "CD_GRID_PAINT_MASK", "hidden_equal", "sculpt_color_attributes.first",
                       "sculpt_face_set_grids", "a.storage_version != b.storage_version",
                       "old_layer->sculpt_uid != new_layer->sculpt_uid"):
            self.assertIn(marker,verify)
        editor=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        probe=editor.split("static const char *mesh_separate_prepare_selected_probe(",1)[1].split("static wmOperatorStatus edbm_separate_exec(",1)[0]
        self.assertEqual(probe.count("separate_channel_subset_matches(*mesh, *mmd, *part, candidate)"),2)
        self.assertIn("channels_exact=1 publish=0",probe)

    def test_bake_partition_and_batched_reduce(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        grouping=src.split("static BakeImageFaces build_bake_image_faces(",1)[1].split(
            "template<typename RasterizeFace>",1)[0]
        self.assertIn("bake_face_image(bake, mesh_arrays, face)",grouping)
        self.assertIn("groups.lookup_or_add_default(image).append(face)",grouping)
        raster=src.split("static void rasterize_image_faces(",1)[1].split(
            "static void bake_single_image_to_base_mesh(",1)[0]
        self.assertIn("face_indices ? (*face_indices)[i] : i",raster)
        self.assertIn("!face_indices && bake_face_image",raster)
        self.assertIn("batch ? 32 : 1",raster)
        self.assertIn("publish(face_result, 1)",raster)
        self.assertIn("publish(range_result, range_count)",raster)
        self.assertIn("if (multiresbake_test_break(bake)) {\n        break;",raster)
        self.assertEqual(src.count("  rasterize_image_faces("),3)
        images=src.split("static bool bake_images(",1)[1].split("static void bake_ibuf_normalize",1)[0]
        self.assertLess(images.index("build_bake_image_faces"),images.index("for (Image *image : bake.images)"))
        self.assertIn("face_indices = &empty_faces",images)
        self.assertIn("BLENDER_MULTIRES_BAKE_IMAGE_INDEX_V01",images)

    def test_bake_multipass_shared_surface_and_output_isolation(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        batch=src.split("static bool bake_passes_impl(",1)[1].split("bool RE_multires_bake_images(",1)[0]
        self.assertLess(batch.index("pass.base_mesh != first.base_mesh"),batch.index("create_subdiv_ccg("))
        self.assertLess(batch.index("batch_images.contains(image)"),batch.index("create_subdiv_ccg("))
        self.assertEqual(batch.count("create_subdiv_ccg("),1)
        self.assertEqual(batch.count("create_bake_level_mesh("),1)
        self.assertIn("displacement_only &= pass.type != R_BAKE_NORMALS",batch)
        self.assertIn("owned_level_mesh",batch)
        self.assertIn("i + 1 == passes.size()",batch)
        self.assertIn("BakeReferenceCache reference;",batch)
        self.assertIn("BLENDER_MULTIRES_BAKE_REUSE_REFERENCE_V01",batch)
        self.assertIn("bake_uses_highres_reference(passes[i], geometry) ==",batch)
        per_pass=src.split("static bool raster_prepared_pass(",1)[1].split("static bool bake_prepared_pass(",1)[0]
        self.assertIn("MultiresBakeResult result;",per_pass)
        self.assertIn("if (last_pass && early_release)",per_pass)
        self.assertNotIn("create_subdiv_ccg(",per_pass)
        self.assertIn("return RE_multires_bake_passes(MutableSpan<MultiresBakeRender>(&bake, 1));",src)

    def test_bake_reference_cache_is_single_class_and_batch_local(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        cache=src.split("struct BakeReferenceCache {",1)[1].split("static bool bake_prepared_pass(",1)[0]
        self.assertIn("BakeReferenceCache(const BakeReferenceCache &) = delete",cache)
        self.assertIn("~BakeReferenceCache()",cache)
        self.assertIn("clear_arrays();",cache)
        self.assertIn("BKE_id_free(nullptr, const_cast<Mesh *>(highres_bake_mesh))",cache)
        entry=src.split("static bool raster_prepared_pass(",1)[1].split("static bool bake_prepared_pass(",1)[0]
        prepare=src.split("static bool prepare_bake_reference(",1)[1].split("static bool raster_prepared_pass(",1)[0]
        self.assertLess(prepare.index("reference.high_reference != high_reference"),prepare.index("if (!reference.ready)"))
        self.assertLess(prepare.index("mesh == &bake_level_mesh"),prepare.index("reference.highres_bake_mesh = mesh"))
        self.assertLess(prepare.index("reference_subdiv.reset();"),prepare.index("reference.ready = true"))
        self.assertIn("if (reference.uv_tangents.is_empty())",entry)
        self.assertIn("reference.uv_tangents.size() != raster_mesh.corners_num",entry)
        self.assertLess(entry.index("finish_images(bake,"),entry.rindex("reference.clear();"))

    def test_bake_composed_l0_cage_is_shared_without_original_write(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        batch=src.split("static bool bake_passes_impl(",1)[1].split("bool RE_multires_bake_images(",1)[0]
        self.assertIn("bke::multires_layers::is_effective(layer)",batch)
        self.assertLess(batch.index("BKE_mesh_copy_for_eval(*first.base_mesh)"),batch.index("base_deltas_apply("))
        self.assertLess(batch.index("base_deltas_apply("),batch.index("create_subdiv_ccg(*source_cage,"))
        self.assertIn("owned_cage->vert_positions_for_write()",batch)
        self.assertNotIn("first.base_mesh->vert_positions_for_write()",batch)
        self.assertIn("create_bake_level_mesh(*source_cage,",batch)
        self.assertIn("bake_level_mesh == source_cage ? nullptr : bake_level_mesh",batch)
        self.assertLess(batch.index("owned_cage(nullptr, free_mesh)"),batch.index("std::unique_ptr<SubdivCCG> subdiv_ccg"))
        self.assertIn("bake_prepared_pass(passes[i], geometry, subdiv_ccg, *source_cage",batch)

    def test_bake_frame_and_mapping_admission(self):
        editor=Path("source/blender/editors/object/object_bake.cc").read_text()
        render=Path("source/blender/render/intern/multires_bake.cc").read_text()
        source=editor.split("static bool multiresbake_capture_source(",1)[1].split(
            "static wmOperatorStatus multiresbake_image_exec_locked(",1)[0]
        self.assertIn("BKE_modifier_get_evaluated",source)
        self.assertIn("layer.sculpt_uid != evaluated_layer.sculpt_uid",source)
        self.assertIn("layer.strength != evaluated_layer.strength",source)
        self.assertIn("multires_texture_mapping_matrix(mmd_eval, *object_eval)",source)
        sync=editor.split("static wmOperatorStatus multiresbake_image_exec_locked(",1)[1].split(
            "static bool init_multiresbake_job(",1)[0]
        self.assertLess(sync.index("multiresbake_capture_source("),sync.index("bake.cleared_images ="))
        self.assertIn("bake.texture_mapping_matrix = data.texture_mapping_matrix",editor)
        batch=render.split("static bool bake_passes_impl(",1)[1]
        self.assertLess(batch.index("value != first.texture_mapping_matrix[col][row]"),
                        batch.index("create_subdiv_ccg("))
        self.assertIn("create_subdiv_ccg(*source_cage, *first.multires_modifier, first.texture_mapping_matrix,",batch)
        self.assertIn("create_bake_level_mesh(*source_cage, *first.multires_modifier, first.texture_mapping_matrix, first,",batch)

    def test_bake_leading_deform_cage_snapshot_lifetime(self):
        src=Path("source/blender/editors/object/object_bake.cc").read_text()
        capture=src.split("static bool multiresbake_capture_cage(",1)[1].split(
            "static bool multiresbake_capture_source(",1)[0]
        self.assertIn("ModifierTypeType::OnlyDeform",capture)
        self.assertIn("r_mesh->key != nullptr",capture)
        self.assertLess(capture.index("if (!needs_deform)"),capture.index("bke::mesh_get_eval_deform("))
        self.assertLess(capture.index("deformed->corner_verts()"),capture.index("BKE_mesh_copy_for_eval("))
        self.assertLess(capture.index("!std::isfinite(position.x)"),capture.index("BKE_mesh_copy_for_eval("))
        self.assertIn("r_owned->vert_positions_for_write().copy_from(positions)",capture)
        self.assertIn("OwnedBakeCage owned_cage;",src)
        self.assertIn("Vector<OwnedBakeCage> owned_cages;",src)
        self.assertIn("data->owned_cage, reports",src)
        sync=src.split("static wmOperatorStatus multiresbake_image_exec_locked(",1)[1].split(
            "static bool init_multiresbake_job(",1)[0]
        self.assertLess(sync.index("multiresbake_capture_cage("),sync.index("multiresbake_capture_source("))
        self.assertLess(sync.index("owned_cages.append"),sync.index("bake.cleared_images ="))

    def test_bake_shrinkwrap_synchronous_projection_contract(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        editor=Path("source/blender/editors/object/object_bake.cc").read_text()
        mod=Path("source/blender/modifiers/intern/MOD_multires.cc").read_text()
        batch=src.split("static bool bake_passes_impl(",1)[1]
        self.assertIn("live_shrinkwrap != (first.shrinkwrap_modifier != nullptr)",batch)
        self.assertLess(batch.index("bke::multires_layers::shrinkwrap_ccg("),batch.index("BKE_subdiv_ccg_recalc_normals"))
        self.assertLess(batch.index("BKE_subdiv_ccg_recalc_normals"),batch.index("subdiv_ccg->normals = {};"))
        self.assertIn("bke::multires_layers::shrinkwrap_mesh_masks(",src)
        self.assertIn("bke::multires_layers::shrinkwrap_mesh_masks(",mod)
        self.assertIn("shrinkwrap_l0_reference",batch)
        self.assertIn("Live Multires Shrinkwrap currently requires synchronous Bake",editor)
        self.assertIn("prepared_enabled ? &prepare : nullptr, reports))",editor)
        self.assertIn("&bake, op->reports))",editor)

    def test_bake_clear_deferred_and_shared_image_ledger(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        editor=Path("source/blender/editors/object/object_bake.cc").read_text()
        raster=src.split("static bool bake_images(",1)[1].split("static void bake_ibuf_normalize",1)[0]
        self.assertIn("!bake.cleared_images->contains(image)",raster)
        self.assertLess(raster.index("if (multiresbake_test_break(bake))"),raster.index("BKE_image_acquire_ibuf("))
        self.assertLess(raster.index("extra_buffers.mask_buffer.reinitialize"),raster.index("clear_bake_tile("))
        self.assertLess(raster.index("clear_bake_tile("),raster.index("bake_single_image("))
        self.assertLess(raster.index("bake_single_image("),raster.index("bake.cleared_images->add(image)"))
        self.assertIn("raster_ok = bake_images(",src)
        self.assertLess(src.index("raster_ok = bake_images("),src.index("finish_images(bake, *filter_mesh"))
        self.assertIn("return raster_ok;",src)
        # Each independent entry owns exactly one ledger, including the new batch.
        for start,end,assignment in (
                ("static wmOperatorStatus multiresbake_image_exec_locked(", "static bool multiresbake_prepared_job_enabled(", "bake.cleared_images ="),
                ("static void multiresbake_startjob(", "static void multiresbake_freejob(", "bake.cleared_images ="),
                ("static wmOperatorStatus multiresbake_multipass_exec(", "static wmOperatorStatus multiresbake_multipass_invoke(", "pass.cleared_images =")):
            entry=editor.split(start,1)[1].split(end,1)[0]
            self.assertEqual(entry.count("Set<Image *> cleared_images;"),1)
            self.assertLess(entry.index("Set<Image *> cleared_images;"),entry.index(assignment))
            self.assertIn("&cleared_images",entry)
        self.assertNotIn("clear_images_poly(",editor)
        self.assertNotIn("ID_TAG_DOIT",editor)

    def test_bake_reference_phase_and_displacement_retirement(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        prepare=src.split("static bool prepare_bake_reference(",1)[1].split("static bool raster_prepared_pass(",1)[0]
        raster=src.split("static bool raster_prepared_pass(",1)[1].split("static bool bake_prepared_pass(",1)[0]
        self.assertIn("if (!subdiv_ccg.subdiv)",prepare)
        self.assertNotIn("bake_images(",prepare)
        self.assertNotIn("get_highres_mesh_loop_grid_coords(",raster)
        self.assertNotIn("prepare_bake_reference(",raster)
        batch=src.split("static bool bake_passes_impl(",1)[1]
        self.assertLess(batch.index("create_bake_level_mesh("),batch.index("subdiv::displacement_detach("))
        self.assertLess(batch.index("subdiv::displacement_detach("),batch.index("bake_prepared_pass("))
        self.assertIn("BLENDER_MULTIRES_BAKE_DETACH_EVALUATOR_V01",batch)

    def test_bake_reference_and_raster_use_value_only_settings(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        settings=src.split("struct BakeGeometrySettings {",1)[1].split("};",1)[0]
        self.assertIn("int level;",settings)
        self.assertIn("int top_level;",settings)
        self.assertIn("subdiv::Settings subdivision;",settings)
        self.assertNotIn("*",settings)
        self.assertNotIn("bake.multires_modifier->",src)
        prepare=src.split("static bool prepare_bake_reference(",1)[1].split("static bool raster_prepared_pass(",1)[0]
        raster=src.split("static bool raster_prepared_pass(",1)[1].split("static bool bake_prepared_pass(",1)[0]
        self.assertNotIn("bake.multires_modifier",prepare)
        self.assertNotIn("bake.multires_modifier",raster)
        self.assertIn("geometry.subdivision",src)
        batch=src.split("static bool bake_passes_impl(",1)[1]
        self.assertLess(batch.index("BakeGeometrySettings geometry"),batch.index("create_subdiv_ccg("))
        self.assertIn("BKE_multires_subdiv_settings_init(&geometry.subdivision, first.multires_modifier)",batch)

    def test_bake_sampled_surface_has_no_evaluator_dependency(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        view=src.split("struct BakeSampledSurface {",1)[1].split("};",1)[0]
        self.assertIn("Span<float3> positions;",view)
        self.assertIn("Span<float3> normals;",view)
        self.assertNotIn("Subdiv",view)
        self.assertNotIn("*",view)
        raster=src.split("template<class T>\nGrid<T> get_subdiv_ccg_grid(",1)[1].split(
            "static std::unique_ptr<SubdivCCG> create_subdiv_ccg(",1)[0]
        self.assertNotIn("const SubdivCCG &",raster)
        self.assertIn("const BakeSampledSurface &",raster)
        entry=src.split("static bool raster_prepared_pass(",1)[1].split("static bool bake_prepared_pass(",1)[0]
        wrapper=src.split("static bool bake_prepared_pass(",1)[1].split("static bool bake_passes_impl(",1)[0]
        self.assertLess(wrapper.index("prepare_bake_reference("),wrapper.index("owned_samples.take("))
        self.assertLess(wrapper.index("owned_samples.take("),wrapper.index("subdiv_ccg.reset()"))
        self.assertLess(wrapper.index("subdiv_ccg.reset()"),wrapper.index("return raster_prepared_pass("))
        self.assertIn("last_pass &&\n      bake_vse_flag(\"BLENDER_MULTIRES_BAKE_RELEASE_SAMPLED_CCG_V01\")",wrapper)
        self.assertLess(entry.index("raster_ok = bake_images("),entry.index("release_samples();"))
        self.assertLess(entry.index("release_samples();"),entry.index("finish_images(bake,"))

    def test_bake_opaque_prepared_geometry_handoff(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        owner=src.split("struct MultiresBakePrepared {",1)[1].split("/* Pass-local",1)[0]
        self.assertNotIn("Depsgraph *",owner)
        self.assertNotIn("MultiresModifierData *",owner)
        self.assertIn("render::BakeOwnedSamples samples;",owner)
        self.assertIn("std::unique_ptr<Mesh, MeshRelease> level_mesh",owner)
        batch=src.split("static bool bake_passes_impl(",1)[1].split("bool RE_multires_bake_passes(",1)[0]
        prep=batch.split("if (prepare_only) {",1)[1].split("BakeReferenceCache reference;",1)[0]
        self.assertLess(prep.index("prepare_bake_reference("),prep.index("samples.take("))
        self.assertLess(prep.index("samples.take("),prep.index("subdiv_ccg.reset()"))
        self.assertLess(prep.index("subdiv_ccg.reset()"),prep.index("level_mesh.reset("))
        self.assertNotIn("bake_images(",prep)
        consume=src.split("bool RE_multires_bake_prepared(",1)[1].split("void RE_multires_bake_prepared_free(",1)[0]
        self.assertLess(consume.index("prepared.consumed = true"),consume.index("raster_prepared_pass("))
        self.assertIn("bake.multires_modifier ||",consume)
        self.assertIn("prepared.level_mesh.reset();",consume)

    def test_bake_prepared_live_job_admission_and_cleanup(self):
        src=Path("source/blender/editors/object/object_bake.cc").read_text()
        init=src.split("static bool init_multiresbake_job(",1)[1].split("static void multiresbake_startjob(",1)[0]
        self.assertIn("selected_count != 1",init)
        self.assertIn("WM_jobs_has_running",init)
        self.assertLess(init.index("RE_multires_bake_prepare(prepare)"),init.index("data->base_mesh = nullptr"))
        self.assertLess(init.index("data->multires_modifier = nullptr"),init.index("data->owned_cage.reset()"))
        self.assertIn("id_us_plus_no_lib(&image->id)",init)
        worker=src.split("static void multiresbake_startjob(",1)[1].split("static void multiresbake_freejob(",1)[0]
        self.assertIn("RE_multires_bake_prepared(bake, *data.prepared)",worker)
        self.assertNotIn("CTX_data_",worker)
        self.assertNotIn("RE_multires_bake_prepare(prepare)",worker)
        cleanup=src.split("static void multiresbake_freejob(",1)[1].split("static wmOperatorStatus multiresbake_image_exec(",1)[0]
        self.assertIn("id_us_min(&image->id)",cleanup)
        self.assertIn("WM_locked_interface_set(bkj->locked_wm, false)",cleanup)
        invoke=src.split("static wmOperatorStatus multiresbake_image_exec(",1)[1]
        self.assertLess(invoke.index("WM_locked_interface_set_with_flags("),invoke.index("WM_jobs_start("))
        self.assertIn("BLENDER_MULTIRES_BAKE_PREPARED_JOB_V01",src)

    def test_bake_frame_scalar_overlay_borrows_original_payload_only(self):
        src=Path("source/blender/editors/object/object_bake.cc").read_text()
        overlay=src.split("struct BakeLayerFrameView {",1)[1].split("using OwnedBakeLayerFrame",1)[0]
        self.assertIn("layers.append(layer)",overlay)
        self.assertIn("view.strength = (*eval_layer).strength",overlay)
        self.assertIn("((*eval_layer).flag & MULTIRES_SCULPT_LAYER_VISIBLE)",overlay)
        self.assertIn("modifier.sculpt_corner_ids = source.sculpt_corner_ids",overlay)
        self.assertLess(overlay.index("layers.reserve("),overlay.index("layers.append(layer)"))
        self.assertLess(overlay.index("layers.append(layer)"),overlay.index("BLI_addtail("))
        self.assertNotIn("BKE_modifier_free",overlay)
        capture=src.split("static bool multiresbake_capture_source(",1)[1].split("static wmOperatorStatus multiresbake_image_exec_locked(",1)[0]
        self.assertLess(capture.index("layer.sculpt_uid != evaluated_layer.sculpt_uid"),capture.index("std::make_unique<BakeLayerFrameView>"))
        self.assertIn("!std::isfinite(evaluated_layer.strength)",capture)
        self.assertIn("if (frame_differs)",capture)
        self.assertIn("Vector<OwnedBakeLayerFrame> owned_frames;",src)
        self.assertIn("owned_frames.append(std::move(owned_frame))",src)
        init=src.split("static bool init_multiresbake_job(",1)[1].split("static void multiresbake_startjob(",1)[0]
        self.assertIn("if (owned_frame && !prepared_enabled)",init)
        self.assertLess(init.index("prepare.multires_modifier = &owned_frame->modifier"),init.index("RE_multires_bake_prepare(prepare)"))
        self.assertLess(init.index("RE_multires_bake_prepare(prepare)"),init.index("data->multires_modifier = nullptr"))

    def test_bake_frame_displacement_controls_and_texture_authority(self):
        src=Path("source/blender/editors/object/object_bake.cc").read_text()
        overlay=src.split("struct BakeLayerFrameView {",1)[1].split("using OwnedBakeLayerFrame",1)[0]
        self.assertIn("modifier.sculpt_displacement_texture = source.sculpt_displacement_texture",overlay)
        for field in ("enabled","mapping","strength","midlevel"):
            self.assertIn(f"modifier.sculpt_displacement_{field} = evaluated.sculpt_displacement_{field}",overlay)
        self.assertIn("evaluated.sculpt_displacement_uv_layer",overlay)
        capture=src.split("static bool multiresbake_capture_source(",1)[1].split("static wmOperatorStatus multiresbake_image_exec_locked(",1)[0]
        self.assertLess(capture.index("DEG_get_original(mmd_eval.sculpt_displacement_texture)"),
                        capture.index("std::make_unique<BakeLayerFrameView>"))
        self.assertIn("evaluated_texture_source != mmd.sculpt_displacement_texture",capture)
        self.assertIn("!std::isfinite(mmd_eval.sculpt_displacement_strength)",capture)
        self.assertIn("!std::isfinite(mmd_eval.sculpt_displacement_midlevel)",capture)
        self.assertIn("mmd_eval.sculpt_displacement_mapping > 3",capture)
        self.assertIn("frame_differs |= mmd.sculpt_displacement_enabled",capture)
        self.assertIn("multires_texture_mapping_matrix(mmd_eval, *object_eval)",capture)

    def test_bake_bounded_private_output_staging(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        raster=src.split("static bool bake_images(",1)[1].split("static void bake_ibuf_normalize",1)[0]
        self.assertIn("return 128 * mib;",src)
        self.assertIn("stage_output_bytes(",raster)
        self.assertLess(raster.index("IMB_dupImBuf(ibuf)"),raster.index("clear_bake_tile(*ibuf"))
        self.assertLess(raster.index("stage->float_data_for_write()"),raster.index("\n          ibuf = stage;"))
        self.assertIn("result.staged_clear.add(image)",raster)
        finish=src.split("static bool finish_images(",1)[1].split("static subdiv::Subdiv *create_subdiv(",1)[0]
        self.assertLess(finish.index("bake_ibuf_filter("),finish.index("std::swap(dst.byte_buffer"))
        self.assertLess(finish.index("item.destination->channels != item.ibuf->channels"),finish.index("std::swap(dst.byte_buffer"))
        self.assertIn("std::swap(dst.float_buffer, stage.float_buffer)",finish)
        self.assertIn("item.destination = nullptr",finish)
        entry=src.split("static bool raster_prepared_pass(",1)[1].split("static bool bake_prepared_pass(",1)[0]
        self.assertLess(entry.index("if (result.staged && !raster_ok)"),entry.index("finish_images(bake,"))
        self.assertIn("BLENDER_MULTIRES_BAKE_STAGE_OUTPUT_V01",entry)
        self.assertIn("~MultiresBakeResult()",src)

    def test_bake_staged_clear_and_early_filter_lifetime(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        alloc=src.split("static bool allocate_cleared_stage(",1)[1].split("static bool bake_images(",1)[0]
        self.assertIn("IMB_alloc_byte_pixels(&stage, false)",alloc)
        self.assertIn("IMB_alloc_float_pixels(&stage, source.channels, false)",alloc)
        self.assertIn("stage.float_buffer.colorspace = source.float_buffer.colorspace",alloc)
        raster=src.split("static bool bake_images(",1)[1].split("static void bake_ibuf_normalize",1)[0]
        self.assertLess(raster.index("result.staged_destinations.contains(ibuf)"),raster.index("IMB_dupImBuf(ibuf)"))
        self.assertLess(raster.index("allocate_cleared_stage(*stage, *ibuf)"),raster.index("clear_bake_tile(*ibuf"))
        self.assertLess(raster.index("bake_single_image("),raster.index("if (result.staged && bake.type != R_BAKE_DISPLACEMENT)"))
        self.assertLess(raster.index("bake_ibuf_filter(*ibuf"),raster.index("baked_ibuf.filtered = true"))
        self.assertLess(raster.index("baked_ibuf.filtered = true"),raster.index("extra_buffers = {};"))
        finish=src.split("static bool finish_images(",1)[1].split("static subdiv::Subdiv *create_subdiv(",1)[0]
        self.assertIn("if (!baked_ibuf.filtered)",finish)
        self.assertLess(finish.index("item.destination->byte_data() != item.destination_byte"),finish.index("std::swap(dst.byte_buffer"))
        self.assertLess(finish.index("item.destination->float_data() != item.destination_float"),finish.index("std::swap(dst.float_buffer"))
        self.assertIn("BLENDER_MULTIRES_BAKE_STAGE_MIB",src)

    def test_bake_single_evaluator_init_admission(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        mesh=Path("source/blender/blenkernel/intern/subdiv_mesh.cc").read_text()
        ev=Path("source/blender/blenkernel/intern/subdiv_eval.cc").read_text()
        create=src.split("static subdiv::Subdiv *create_subdiv(",1)[1].split("static std::unique_ptr<SubdivCCG> create_subdiv_ccg(",1)[0]
        self.assertLess(create.index("displacement_attach_from_multires("),create.index("if (defer_evaluation)"))
        self.assertLess(create.index("if (defer_evaluation)"),create.index("if (!subdiv::eval_begin_from_mesh"))
        self.assertIn('if (!bake_vse_flag("BLENDER_MULTIRES_BAKE_SINGLE_INIT_V01"))',create)
        low=src.split("static Mesh *create_bake_level_mesh(",1)[1].split("}  // namespace render",1)[0]
        self.assertIn("ScopedBakeSubdiv owner(",low)
        self.assertIn("texture_mapping_matrix, single_init)",low)
        self.assertLess(low.index("if (!single_init && !reused)"),low.index("subdiv::displacement_attach_from_multires(",low.index("if (!single_init && !reused)")))
        self.assertLess(low.index("subdiv::displacement_attach_from_multires("),low.index("subdiv::subdiv_to_mesh("))
        self.assertNotIn("subdiv::free(subdiv);",low)
        converter=mesh.split("Mesh *subdiv_to_mesh(",1)[1]
        self.assertIn("eval_begin_from_mesh(subdiv, coarse_mesh, SUBDIV_EVALUATOR_TYPE_CPU)",converter)
        self.assertIn("eval_init_displacement(subdiv);",ev.split("bool eval_begin_from_mesh(",1)[0])

    def test_bake_cpu_asset_reuse_is_bounded_and_fallback_precedes_projection(self):
        src=Path("source/blender/render/intern/multires_bake.cc").read_text()
        low=src.split("static Mesh *create_bake_level_mesh(",1)[1].split("}  // namespace render",1)[0]
        self.assertIn("BLENDER_MULTIRES_BAKE_REUSE_CPU_ASSETS_V01",low)
        self.assertIn("retain_cpu_topology_s02(*high_subdiv)",low)
        self.assertIn("new_from_retained_cpu_topology_s02(*retained, settings, base_mesh)",low)
        self.assertIn("uses_retained_cpu_assets_perf06(*subdiv, *retained)",low)
        self.assertLess(low.index("subdiv::subdiv_to_mesh("),low.index("uses_retained_cpu_assets_perf06("))
        self.assertLess(low.index("owner.reset();"),low.index("retained.reset();"))
        self.assertLess(low.index("bake, nullptr);"),low.index("shrinkwrap_mesh_masks("))
        self.assertIn("if (!owner)",low)
        self.assertIn("if (!single_init && !reused)",low)
        self.assertNotIn("->evaluator =",low)


    def test_symfinal01_history_uses_top_level_python_undo(self):
        # The source of the compiled binary defaults the Python Undo argument
        # to false. WM adds suppression depth for that default, so an apparent
        # GUI timer callback is not enough. Keep the actual native call policy.
        import ast
        root = Path("doc/sculpt_extended/tests")

        def calls(filename, function, operator):
            tree = ast.parse((root / filename).read_text(encoding="utf-8"))
            fn = next(n for n in tree.body if isinstance(n, ast.FunctionDef) and n.name == function)
            return [n for n in ast.walk(fn) if isinstance(n, ast.Call) and
                    ast.unparse(n.func) == operator]

        def explicit(filename, function, operator, wanted):
            found = calls(filename, function, operator)
            self.assertTrue(found, (filename, function, operator))
            self.assertTrue(any(len(c.args) >= 2 and
                                ast.unparse(c.args[0]) in ("'EXEC_DEFAULT'", '"EXEC_DEFAULT"') and
                                ast.unparse(c.args[1]) == wanted for c in found),
                            (filename, function, operator, wanted))

        runner = "run_full_bse_sym01_native.py"
        for op in ("bpy.ops.mesh.symmetrize", "bpy.ops.sculpt.symmetrize",
                   "bpy.ops.ed.undo", "bpy.ops.ed.redo"):
            explicit(runner, "standard_undo_case", op, "True")
        explicit("full_bse_sym01_mask_native.py", "operator_case", "op", "undo")
        extended = "full_bse_sym01_extended_matrix_native.py"
        explicit(extended, "dyntopo_case", "bpy.ops.sculpt.symmetrize", "True")
        explicit(runner, "configure", "bpy.ops.sculpt.dynamic_topology_toggle", "history")
        corrected = "full_bse_sym01_corrected_native.py"
        explicit(corrected, "logical_snapshot", "bpy.ops.sculpt.multires_sym01_snapshot_probe", "anchor")
        explicit(corrected, "probe", "op", "undo_fixture")
        gui = "symfinal01_native02_gui.py"
        for op in ("bpy.ops.mesh.symmetrize", "bpy.ops.sculpt.symmetrize",
                   "bpy.ops.mesh.symmetrize_reference_shape_preview",
                   "bpy.ops.mesh.symmetrize_reference_preview"):
            explicit(gui, "main", op, "not args.suppress_undo")
        for filename in (runner, "run_full_bse_sym01_corrected_native.py"):
            src = (root / filename).read_text(encoding="utf-8")
            self.assertIn("DIAGNOSTIC_PASS", src)
            self.assertIn("--history-only", src)
        # Verify the original native depth contract, not a bypass.
        py = Path("source/blender/python/intern/bpy_operator_function.cc").read_text()
        wm = Path("source/blender/windowmanager/intern/wm_event_system.cc").read_text()
        mem = Path("source/blender/editors/undo/memfile_undo.cc").read_text()
        self.assertIn("bool C_undo = false;", py)
        self.assertIn("if (!is_undo && wm)", wm)
        self.assertIn("wm->op_undo_depth!=(anchor?0:1)", mem)


    def test_symfinal01_native02_diagnostic_helpers(self):
        import runpy
        root = Path("doc/sculpt_extended/tests")
        for filename, cls in (("symfinal01_native02_history_trace.py", "Contract"),
                              ("symfinal01_native02_offline.py", "TestDiff")):
            namespace = runpy.run_path(str(root / filename))
            suite = unittest.defaultTestLoader.loadTestsFromTestCase(namespace[cls])
            result = unittest.TestResult()
            suite.run(result)
            self.assertGreater(result.testsRun, 0)
            self.assertTrue(result.wasSuccessful(), repr(result.errors + result.failures))
        runner = (root / "run_full_bse_sym01_native.py").read_text(encoding="utf-8")
        mask = (root / "full_bse_sym01_mask_native.py").read_text(encoding="utf-8")
        self.assertIn('row.get("undo_cycles") == 2 and row.get("redo_cycles") == 2', runner)
        self.assertIn('for n in range(2):', mask)
        self.assertIn('require_equal(before, current_state()', mask)
        self.assertIn('require_equal(after, current_state()', mask)


    def test_symfinal01_n03_surface_stage_trial_remains_bounded(self):
        src = read("intern/multires_detail_symmetry_preview.hh")
        block = src.split("static bool symmetry_private_exchange_rehearsal(", 1)[1].split(
            "/* Revoke observations before any real writable acquisition.", 1)[0]
        self.assertIn('raw_control=live && stage_env && std::strcmp(stage_env,"TRACE")==0', block)
        self.assertIn("post_full=live && !raw_control", block)
        self.assertIn("trace=post_full || raw_control", block)
        self.assertEqual(block.count("BKE_subdiv_ccg_update_normals("), 1)
        self.assertIn("BKE_subdiv_ccg_update_normals(*full,full->faces.index_range(),nullptr,false)", block)
        self.assertIn('if (post_full && !positions_exact) return refuse("stage_changed_raw_positions")', block)
        self.assertIn("full->positions=std::move(raw.positions)", block)
        self.assertIn("full->normals=std::move(raw.normals)", block)
        self.assertIn("exact(live_ccg->positions,baseline.positions)", block)
        self.assertIn("exact(live_ccg->normals,baseline.normals)", block)
        self.assertLess(block.index('refuse("live_surface_exact")'), block.index("exchange.reserve("))
        self.assertIn("!payload_matches(proposed) || payload_matches(*live)", block)
        runner = (Path("doc/sculpt_extended/tests") /
                  "run_full_bse_sym01_corrected_native.py").read_text(encoding="utf-8")
        self.assertIn('if args.surface_stage and not (args.expected_binary and args.expected_build_hash)', runner)
        self.assertIn("missing, duplicate or wrong-scope surface stage admission witness", runner)
        self.assertIn('"RAW" if args.surface_stage == "TRACE" else "POST_FULL"', runner)
        self.assertIn('expected_admissions = 2 if phase == "original_rebuild"', runner)
        self.assertIn("admissions != [admission] * expected_admissions", runner)
        self.assertIn("if args.history_only or args.surface_stage:", runner)
        self.assertIn('report["result"] = "DIAGNOSTIC_PASS" if success else "DIAGNOSTIC_FAIL"', runner)


    def test_symfinal01_n04_publication_witness_and_rebuild_fault(self):
        worker = (Path("doc/sculpt_extended/tests") /
                  "full_bse_sym01_corrected_native.py").read_text(encoding="utf-8")
        runner = (Path("doc/sculpt_extended/tests") /
                  "run_full_bse_sym01_corrected_native.py").read_text(encoding="utf-8")
        self.assertIn('publication_base = logical_snapshot("publication_base")', worker)
        self.assertIn('observed = logical_snapshot("publication_result")', worker)
        self.assertIn('logical_snapshot("publication_reentered") == observed', worker)
        self.assertIn('logical_snapshot("publication_reopen") == observed', worker)
        self.assertIn('Q09_COARSE_FALLBACK_ONLY', worker)
        self.assertIn('native.get("publication_sculpt_persistence_exact") is not True', runner)
        self.assertIn('native.get("publication_sculpt_exact") is True', runner)
        native = read("intern/multires.cc")
        block = native.split("static bool multires_symmetry_publish_fixture(", 1)[1]
        rebuild = block.split("const auto rebuild =", 1)[1].split("const auto view =", 1)[0]
        self.assertLess(rebuild.index("multires_retire_sculpt_view_after_flush"),
                        rebuild.index("if (fail_before_pbvh)"))
        self.assertLess(rebuild.index("if (fail_before_pbvh)"),
                        rebuild.index("BKE_scene_graph_evaluated_ensure"))
        self.assertIn("!object.runtime->sculpt_session->pbvh", rebuild)
        self.assertIn("AFTER_RETIRE_BEFORE_GRAPH pbvh=0", rebuild)
        self.assertIn("missing exact pre-graph fault boundary receipt", runner)
        self.assertIn("displacement_observe_disjoint_fixture_stack", block)


    def test_symfinal02_d4_sidecar_is_complete_and_fail_closed(self):
        import sys
        import tempfile
        sys.path.insert(0, str(Path("doc/sculpt_extended/tests").resolve()))
        from run_full_bse_sym01_corrected_native import validate_batch_sidecar
        with tempfile.TemporaryDirectory() as root:
            path = Path(root) / "trace.csv"
            good = b"D4,1,FLUSH_BUSY,1,0\r\nD4,2,REFRESH,0,0\r\nEND,2\r\n"
            path.write_bytes(good)
            receipt = validate_batch_sidecar(path)
            self.assertEqual(receipt["records"], 2)
            self.assertEqual(receipt["refusals"], 1)
            self.assertEqual(receipt["phases"], {"FLUSH_BUSY": 1, "REFRESH": 1})
            self.assertFalse(receipt["writer_authority"])
            for bad in (b"", b"END,0\n", good[:-2], good.replace(b"END,2", b"END,1"),
                        good.replace(b"D4,2", b"D4,1"),
                        good.replace(b"REFRESH,0,0", b"REFRESH,0,1"),
                        good + b"END,2\n", good.replace(b"REFRESH", b"\xff")):
                path.write_bytes(bad)
                with self.assertRaises((RuntimeError, UnicodeDecodeError)):
                    validate_batch_sidecar(path)
            path.unlink()
            with self.assertRaises(RuntimeError):
                validate_batch_sidecar(path)
        runner = (Path("doc/sculpt_extended/tests") /
                  "run_full_bse_sym01_corrected_native.py").read_text(encoding="utf-8")
        self.assertIn('env["BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539"] = str(sidecar)', runner)
        self.assertIn('row["batch_sidecar"] = validate_batch_sidecar(sidecar)', runner)
        self.assertIn("T1539 D4 trace reported a write failure", runner)


    def test_symfinal02_object_oracle_never_publishes(self):
        src = Path("source/blender/modifiers/intern/MOD_multires.cc").read_text()
        block = src.split("static void sym02_corrected_object_oracle(", 1)[1].split(
            "static Mesh *modify_mesh(", 1)[0]
        for marker in ("!G.background", "!q09_corrected_fixture(mmd)",
                       "T1539_AUDIT11_FIXTURE", "SYM01_CORRECTED_DISPOSABLE",
                       "MOD_APPLY_ORCO | MOD_APPLY_TO_ORIGINAL",
                       "bool(ctx.flag & MOD_APPLY_RENDER)!=render",
                       "mesh.corners_num!=40", "displacement_multires_fixture_batch_read()",
                       "displacement_bind_staged_corrections", "apply_bound_shared_residuals",
                       "foreach_subdiv_geometry", "map.full_corners[loop_i]!=vertex_i",
                       "ccg_stage_coordinates", "uncovered_vertex", "uncovered_grid",
                       "changed_vertices+=!exact", "mismatched_slots", "shared_mismatches",
                       "publish=0 authority=0"):
            self.assertIn(marker, block)
        self.assertNotIn("return full.release()", block)
        self.assertNotIn("multires_bind_ccg_view", block)
        self.assertNotIn("exchange_unchecked", block)
        route = src.split("static Mesh *modify_mesh(", 1)[1]
        entry = route.index("sym02_corrected_object_oracle(*mmd,*ctx,*mesh,false)")
        self.assertIn("sym02_corrected_object_oracle(*mmd,*ctx,*mesh,true)", route)
        self.assertIn("for_render && !for_orco", route)
        self.assertIn("edge_topology", block)
        self.assertIn("face_topology", block)
        self.assertIn("corner_topology", block)
        self.assertIn("BSE_SYM02_EVAL_CONTEXT", block)
        fallback = route.index("Q09 corrected fixture supports exact Sculpt CCG only", entry)
        self.assertLess(entry, fallback)
        self.assertIn("return result;", route[fallback:fallback+160])
        editor = Path("source/blender/editors/sculpt_paint/mesh/sculpt_ops.cc").read_text()
        operator = editor.split("static wmOperatorStatus sculpt_multires_detail_symmetrize_exec(",1)[1]
        self.assertIn("publish_fixture=G.background", operator)
        self.assertIn("Symmetry cannot yet transfer corrected Axis/Low layers; no changes applied", operator)


    def test_symfinal02_recovery_handoff_has_no_live_slot_access(self):
        src = read("BKE_multires_sparse_owned_exchange.hh")
        transfer = src.split("bool can_transfer_unbound_to(",1)[1].split(
            "/* Resolve every stable key",1)[0]
        self.assertIn("if (entry.slot) return false", transfer)
        self.assertIn("entries_.swap(destination.entries_)", transfer)
        self.assertNotIn("*entry.slot", transfer)
        self.assertNotIn("exchange_unchecked", transfer)
        self.assertNotIn("reserve(", transfer)
        native = read("intern/multires_native_layer_exchange.hh")
        block = native.split("bool transfer_unbound_to(",1)[1].split("bool reserve(",1)[0]
        for group in ("pages","axis","low"):
            self.assertLess(block.index(group+".can_transfer_unbound_to"),
                            block.index("pages.transfer_unbound_to"))
            self.assertIn(group+".transfer_unbound_to", block)
        self.assertNotIn("exchange_unchecked", block)

    def test_symfinal02_object_oracle_receipts(self):
        import sys
        sys.path.insert(0,str(Path("doc/sculpt_extended/tests").resolve()))
        try:
            from symfinal02_object_oracle_native import parse_receipts
            exact = ("[BSE_SYM02_OBJECT_ORACLE] result=EXACT vertices=642 faces=640 "
                     "samples=1000 changed_vertices=2 mismatch_slots=0 shared_mismatch_slots=0 "
                     "first_slot=-1 max_abs=0 publish=0 authority=0")
            self.assertEqual(parse_receipts([exact])[0]["result"], "EXACT")
            mismatch = exact.replace("result=EXACT","result=MISMATCH").replace(
                "mismatch_slots=0 shared_mismatch_slots=0 first_slot=-1 max_abs=0",
                "mismatch_slots=3 shared_mismatch_slots=2 first_slot=4 max_abs=1e-7")
            self.assertEqual(parse_receipts([mismatch])[0]["mismatch_slots"],3)
            for bad in ([], [exact.replace("changed_vertices=2","changed_vertices=0")],
                        [exact.replace("publish=0","publish=1")],
                        [mismatch.replace("max_abs=1e-7","max_abs=nan")],
                        [exact.replace("samples=1000","samples=0")]):
                with self.assertRaises(ValueError):
                    parse_receipts(bad)
        finally:
            sys.path.pop(0)


    def test_symfinal02_native_render_and_bake_diagnostics_remain_bounded(self):
        tests = Path("doc/sculpt_extended/tests")
        render = (tests/"symfinal02_object_oracle_native.py").read_text(encoding="utf-8")
        bake = (tests/"symfinal02_bake_native.py").read_text(encoding="utf-8")
        compile(render, "symfinal02_object_oracle_native.py", "exec")
        compile(bake, "symfinal02_bake_native.py", "exec")
        self.assertIn('bpy.ops.render.render("EXEC_DEFAULT", write_still=False)',render)
        self.assertIn('render_flag={int(args.route',render)
        self.assertIn('not contexts or any(x != context',render)
        self.assertIn('bpy.ops.object.bake_image("EXEC_DEFAULT")',bake)
        self.assertIn('("visible",True),("hidden",False),("restored",True)',bake)
        self.assertIn('repeat_exact=before==after,visibility_response=before!=hidden',bake)
        self.assertIn('production_baking_certified":False',bake)
        self.assertIn('independent_pixel_oracle":False',bake)
        self.assertNotIn("save_as_mainfile",bake)
        native = Path("source/blender/render/intern/multires_bake.cc").read_text()
        gate = native.split("bool RE_multires_bake_source_supported(",1)[1].split(
            "namespace render {",1)[0]
        self.assertIn("G.background",gate)
        self.assertIn("mmd.lvl==0",gate)


    def test_symfinal02_unified_gate_and_scale_plan(self):
        import sys
        sys.path.insert(0,str(Path("doc/sculpt_extended/tests").resolve()))
        try:
            from run_symfinal02_native import GUI_CASES, bounded_gate, scale_plan
            self.assertEqual(len(GUI_CASES),36)
            self.assertEqual(len(set(GUI_CASES)),36)
            rows=scale_plan(24576)
            self.assertEqual(rows[0]["samples"],2457600)
            self.assertEqual(rows[3]["samples"],107053056)
            self.assertEqual(rows[3]["two_surface_bytes"],107053056*48)
            self.assertTrue(all(r["full_exchange_sample_cap_exceeded"] for r in rows))
            with self.assertRaises(ValueError):
                scale_plan(0)
            source,sha="a"*40,"b"*64
            ordinary=dict(result="PASS",opmatrix=True,history_only=False,stages=[{}]*214)
            phases={"prepare":{},"refused":{}}
            phases.update({str(i):{"batch_sidecar":{"records":1,"writer_authority":False}}
                           for i in range(22)})
            corrected=dict(result="PASS",history_only=False,surface_stage=None,phases=phases)
            gate=dict(result="PASS",source=source,binary_sha256=sha,
                      bounded_native_fixture_qualification=True,
                      interactive_corrected_publication_certified=False,
                      production_recovery_certified=False)
            self.assertTrue(bounded_gate(ordinary,corrected,gate,source,sha))
            phases["0"]["batch_sidecar"]["writer_authority"]=True
            self.assertFalse(bounded_gate(ordinary,corrected,gate,source,sha))
            phases["0"]["batch_sidecar"]["writer_authority"]=False
            corrected["surface_stage"]="POST_FULL"
            self.assertFalse(bounded_gate(ordinary,corrected,gate,source,sha))
        finally:
            sys.path.pop(0)

if __name__ == "__main__": unittest.main()
