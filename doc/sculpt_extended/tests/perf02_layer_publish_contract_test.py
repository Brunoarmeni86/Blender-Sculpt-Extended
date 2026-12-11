"""PERF02-A1 source-order checks; not a native Blender correctness test."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "source/blender/blenkernel/intern/multires.cc"


class LayerPublishContract(unittest.TestCase):
    def setUp(self):
        self.source = SOURCE.read_text(encoding="utf-8")
        start = self.source.index("/* PERF02-A1: exact-level diagnostic only.")
        end = self.source.index("/* Historical diagnostic comparison only;", start)
        self.stage = self.source[start:end]

    def test_prepare_before_first_master_store(self):
        first = self.stage.index("layer.disps[g].disps = replacements[dirty_i]")
        for token in ("perf02_selected_alias", "perf02_base_alias", "perf02_layer_alias",
                      "exact_stage_slice_valid", "MEM_new_array_zeroed<Grid>",
                      "perf02_destination_changed", "perf02_injected_before_publish",
                      "perf02_plan.seal(true)", "before_layer_payload_write",
                      "weight_hot_delta_cache_invalidate(&layer)"):
            self.assertLess(self.stage.index(token), first, token)
        after = self.stage[first:]
        for token in ("MEM_new", "grid_ensure", "return failure", "parallel_for",
                      "multires_reshape_evaluate"):
            self.assertNotIn(token, after)
        self.assertIn("replacements[dirty_i] = nullptr", after)
        self.assertIn("perf02_plan.mark_published()", after)

    def test_independent_detached_preview_precedes_publication(self):
        block = self.stage.split("/* STABLE01-S02: validate a detached candidate", 1)[1]
        block = block.split("    int allocated = 0;", 1)[0]
        self.assertIn("multires_perf06_full_reference(mesh, mmd, ccg)", block)
        self.assertIn("multires_perf06_full_reference(mesh, candidate_mmd, ccg)", block)
        self.assertIn("directory[g].disps = page", block)
        self.assertIn("stack[k].disps = directory.data()", block)
        self.assertIn("master_stores=0 authority=0", block)
        self.assertNotIn("before_layer_payload_write", block)
        self.assertNotIn("layer.disps[g].disps =", block)
        # RC2 uses reversible descriptor exchange on a detached stack. Keep
        # the prohibition for every other swap, including live master slots.
        for token in ("Array<MDisps> replay_directory(layer.grids_num);",
                      "Array<MultiresSculptLayer> replay_stack(mmd.sculpt_layers.count());",
                      "replay_layer = &replay_stack[stack_i];",
                      "replay_layer->disps = replay_directory.data();",
                      "replay_mmd.sculpt_layers.first = &replay_stack.first();",
                      "replay_mmd.sculpt_layers.last = &replay_stack.last();",
                      "clone_detached(*replay_layer)",
                      "snapshot->disps == replay_layer->disps",
                      "replay_directory[g].disps == layer.disps[g].disps",
                      "pages_to_exchange.emplace_back(g, layer.disps[g].disps)",
                      "MEM_new<MultiresSculptLayer>(\"RC2 typed Axis owner\")"):
            self.assertIn(token, block)
        first_swap = block.index("std::swap(")
        self.assertLess(block.index("replay_layer = &replay_stack[stack_i];"), first_swap)
        allowed = {
            "std::swap(replay_layer->disps, other_directory);": 1,
            "std::swap(replay_layer->residual_stage, other_stage);": 1,
            "std::swap(replay_layer->residual_stage_num, other_count);": 1,
            "std::swap(replay_layer->disps, snapshot->disps);": 1,
            "std::swap(replay_layer->residual_stage, snapshot->residual_stage);": 1,
            "std::swap(replay_layer->residual_stage_num, snapshot->residual_stage_num);": 1,
            "std::swap(replay_directory[page.first].disps, page.second);": 1,
            "std::swap(replay_layer->residual_stage, other_low);": 1,
            "std::swap(replay_layer->residual_stage_num, other_low_num);": 1,
            "std::swap(replay_layer->axis_stage, axis_owner->axis_stage);": 2,
            "std::swap(replay_layer->axis_stage_num, axis_owner->axis_stage_num);": 2,
            "std::swap(replay_layer->axis_stage_num, axis_count);": 1,
            "std::swap(replay_layer->residual_stage_num, low_count);": 1,
        }
        remaining = block
        for statement, count in allowed.items():
            self.assertEqual(remaining.count(statement), count, statement)
            remaining = remaining.replace(statement, "")
        self.assertNotIn("std::swap(", remaining)
        self.assertLess(self.stage.index("STABLE01_S02_PREPUBLICATION"),
                        self.stage.index("before_layer_payload_write"))

    def test_file_load_preserves_layer_storage_by_default(self):
        src = (SOURCE.parents[2] / "modifiers/intern/MOD_multires.cc").read_text(encoding="utf-8")
        reader = src.split("static void blend_read(BlendDataReader", 1)[1]
        block = reader.split("const char *legacy_load =", 1)[1].split(
            "if (mmd->sculpt_color_grids_num", 1)[0]
        self.assertIn("BLENDER_SCULPT_LAYER_LEGACY_COMPACT_FILE_LOAD", block)
        self.assertIn("!BLO_read_data_is_undo(reader)", block)
        self.assertIn('std::strcmp(legacy_load, "1") == 0', block)
        self.assertIn("if (compact_load) {\n    bke::multires_layers::compact_legacy_zero_payloads(*mmd);\n  }", block)
        self.assertEqual(reader.count("compact_legacy_zero_payloads(*mmd)"), 1)

    def test_equal_level_compose_skip_preserves_global_publication(self):
        block = self.source.split('const char *compose_env =', 1)[1]
        block = block.split('trace_phase("native_reshape");', 1)[0]
        for token in ("!ccg->dirty.masks", "!ccg->dirty.hidden",
                      "!bke::multires_layers::correction_stage_present(*mmd)",
                      "!CustomData_external_test", "ccg->level == mmd->totlvl",
                      "!live_displacement_active", "ordinary_compose_skip",
                      "if (!skip_reference_compose)", "BKE_mesh_copy_for_eval(*mesh)",
                      "multiresModifier_reshapeFromCCG_disposable"):
            self.assertIn(token, block)
        self.assertIn("for (const MultiresSculptLayer *visible_layer : effective_layers)", block)

    def test_direct_assignment_stays_disposable(self):
        src = SOURCE.with_name("multires_reshape.cc").read_text(encoding="utf-8")
        helper = src.split("static bool multires_reshape_assign_disposable_equal_level(", 1)[1]
        helper = helper.split("static bool multires_reshape_from_ccg_impl(", 1)[0]
        for token in ("r.preserve_paint_mask", "r.reshape.level != r.top.level",
                      "MEM_allocN_len(grid.disps) < bytes",
                      "std::isfinite(p.x)", "std::isfinite(p.y)", "std::isfinite(p.z)",
                      "std::memcpy(r.mdisps[g].disps, src.data(), bytes)"):
            self.assertIn(token, helper)
        self.assertNotIn("grid_paint_masks", helper)
        self.assertIn("disposable_assignment && skip_originals && displacements_ready", src)
        self.assertEqual(src.count("multires_reshape_from_ccg_impl(tot_level, &scratch, &ccg, true, true)"), 1)
        self.assertIn("if (!assigned || multires_reshape_reject_after_assign())", src)

    def test_direct_tangent_keeps_scalar_frame_and_arithmetic(self):
        src = SOURCE.with_name("multires_reshape.cc").read_text(encoding="utf-8")
        util = SOURCE.with_name("multires_reshape_util.cc").read_text(encoding="utf-8")
        self.assertIn("direct_tangent = disposable_assignment && skip_originals && displacements_ready", src)
        self.assertEqual(src.count("multires_reshape_disposable_tangent(&reshape_context)"), 1)
        frame = util.split("static void reshape_evaluate_grid_frame(", 1)[1].split(
            "void multires_reshape_evaluate_base_mesh_limit_at_grid(", 1)[0]
        self.assertIn("eval_limit_point_and_derivatives(", frame)
        self.assertIn("BKE_multires_construct_tangent_matrix", frame)
        task = util.split("static void reshape_disposable_tangent_face(", 1)[1].split(
            "void multires_reshape_disposable_tangent(", 1)[0]
        for token in ("reshape_evaluate_grid_frame(&r, ptex, quad, corner, u, v",
                      "math::invert(tangent_matrix)", "math::transform_direction(inv_tangent_matrix, D)",
                      "grid.disps[y * side + x]"):
            self.assertIn(token, task)
        self.assertNotIn("grid_paint_masks", task)

    def test_sparse_default_only_preserves_preexisting_implicit_grids(self):
        block = self.source.split('const char *zero_env = BLI_getenv("BLENDER_MULTIRES_LAYER_KEEP_IMPLICIT_ZERO_PERF06")', 1)[1]
        block = block.split('trace_phase("extract_active_layer");', 1)[0]
        for token in ("!perf02_requested && !global_probe && !repair_requested",
                      "ccg->level == mmd->totlvl", "!ccg->dirty.masks", "!ccg->dirty.hidden",
                      "layer->strength > 0.0f", "!live_displacement_active",
                      "!bke::multires_layers::correction_stage_present(*mmd)",
                      "layer->disps[corner].disps == nullptr",
                      "std::signbit(delta[axis])", "implicit_zero_sample_equivalent(",
                      "implicit_zero && extract_ok[corner]"):
            self.assertIn(token, block)
        self.assertNotIn("MEM_SAFE_DELETE", block)

    def test_exact_page_retention_uses_bytes_not_dirty_footprint(self):
        block = self.source.split('const char *retain_env = BLI_getenv("BLENDER_SCULPT_COMMIT_RETAIN_EXACT_PAGES")', 1)[1]
        compare, publish = block.split("/* All participating storage was acquired and validated above. */", 1)
        for token in ("ordinary_sparse", "old.disps != next.disps",
                      "MEM_allocN_len(old.disps) == bytes", "MEM_allocN_len(next.disps) == bytes",
                      "std::memcmp(old.disps, next.disps, bytes) == 0", "keep_exact[corner] = uint8_t(1)"):
            self.assertIn(token, compare)
        publish = publish.split('trace_phase("publish");', 1)[0]
        self.assertLess(publish.index("before_layer_payload_write()"), publish.index("if (retain_exact_pages && keep_exact[corner])"))
        self.assertLess(publish.index("if (retain_exact_pages && keep_exact[corner])"), publish.index("std::swap(layer->disps[corner].disps"))
        self.assertNotIn("MEM_new", publish)
        self.assertNotIn("position_grids", compare.split("const auto extract_range", 1)[1].split('trace_phase("extract_active_layer")', 1)[0])

    def test_regional_domain_is_read_only_witness(self):
        block = self.source.split('const char *domain_env = BLI_getenv("BLENDER_SCULPT_COMMIT_REGIONAL_DOMAIN_SHADOW")', 1)[1]
        block = block.split("/* S03a: bounded exact protection repair", 1)[0]
        for token in ("ordinary_sparse", "changes.positions_full", "changes.topology_changed",
                      "scratch_budget", "multires_reshape_stage_native_grids(",
                      "selected_mismatch", "outside_payload_grids", "outside_alloc_grids",
                      "std::memcmp(prev, next, sizeof(float3))", "required_union=%d authority=0"):
            self.assertIn(token, block)
        self.assertNotIn("before_layer_payload_write", block)
        self.assertNotIn("std::swap(", block)
        self.assertNotIn("copy_v3_v3(", block)
        self.assertNotIn("MEM_SAFE_DELETE", block)
        self.assertIn("multires_sculpt_local_commit_enabled(), false", self.source)

    def test_detached_modifier_uses_explicit_dna_borrow(self):
        for expression in ("mmd", "*mmd"):
            self.assertIn("MultiresModifierData candidate_mmd = dna::shallow_copy(" +
                          expression + ");", self.source)
            self.assertNotIn("MultiresModifierData candidate_mmd = " + expression + ";",
                             self.source)
        self.assertEqual(self.source.count("candidate_mmd.sculpt_layers.first = &stack.first();"), 2)
        self.assertEqual(self.source.count("candidate_mmd.sculpt_layers.last = &stack.last();"), 2)
        self.assertNotIn("BKE_modifier_free(&candidate_mmd.modifier", self.source)

    def test_narrow_scope_and_no_production_admission(self):
        start = self.source.index("const bool perf02_scope =")
        end = self.source.index("if (layer_route ==", start)
        scope = self.source[start:end]
        for token in ("t1532_geometry_only", "BLI_thread_is_main()", "!ss.cache",
                      "!DEG_is_evaluated_id(&object->id)", "ID_REAL_USERS(&mesh->id) == 1",
                      "object->modifiers.is_single()", "ccg->level == mmd->totlvl",
                      "!CustomData_external_test", "multires_sculpt_local_commit_enabled(), false",
                      "perf02_scope && legacy_control"):
            self.assertIn(token, scope)
        self.assertIn("if (staged_publish && (ccg.level != mmd.totlvl", self.source)


    def test_stable_refresh_observation_does_not_authorize_retention(self):
        path = SOURCE.parents[2] / "editors/sculpt_paint/mesh/sculpt_ops.cc"
        src = path.read_text(encoding="utf-8")
        block = src.split("static wmOperatorStatus sculpt_multires_layer_commit_exec(", 1)[1]
        block = block.split("return OPERATOR_FINISHED;", 1)[0]
        commit = block.index("if (!sculpt_multires_layer_commit(")
        for token in ("had_pending_coords =", "had_pending_masks =", "had_pending_hidden ="):
            self.assertLess(block.index(token), commit)
        self.assertIn("(!had_pending_coords || keep_ccg)", block)
        trace = block.split('std::printf("[STABLE01_B5_REFRESH]', 1)[1]
        trace = trace.split("std::fflush(stdout);", 1)[0]
        self.assertIn("authority=0", trace)
        self.assertNotIn("DEG_id_tag_update(", trace)
        self.assertNotIn("keep_ccg =", trace)

    def test_untracked_restore_revokes_before_mutable_span(self):
        root = SOURCE.parents[2]
        header = (root / "blenkernel/BKE_subdiv_ccg.hh").read_text()
        start = header.index("MutableSpan<float3> positions_for_untracked_sculpt_write(")
        end = header.index("return positions.as_mutable_span();", start)
        accessor = header[start:end]
        for token in ("BLENDER_MULTIRES_LAYER_STAGED_PUBLISH_PERF02",
                      "sculpt_sparse_prewrite.unknown_before_write()",
                      "sculpt_seam_footprint_invalid = true",
                      "sculpt_region_covered_window = 0"):
            self.assertIn(token, accessor)
        sculpt = (root / "editors/sculpt_paint/mesh/sculpt.cc").read_text()
        undo = (root / "editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        self.assertIn("subdiv_ccg.positions_for_untracked_sculpt_write(", sculpt)
        self.assertEqual(undo.count("positions_for_untracked_sculpt_write("), 2)
        self.assertIn("*recorded_layer, storage, &grid, restore_positions, modified_grids", undo)
        self.assertIn("restore_positions, key, *step_data.position_step_storage", undo)


    def test_direct_smear_revokes_before_parallel_store(self):
        path = SOURCE.parents[2] / "editors/sculpt_paint/mesh/brushes/multires_displacement_smear.cc"
        src = path.read_text(encoding="utf-8")
        start = src.index("/* PERF02-B1: direct Smear")
        revoke = src.index("positions_for_untracked_sculpt_write(", start)
        dispatch = src.index("node_mask.foreach_index(", revoke)
        store = src.index("calc_node(depsgraph", dispatch)
        self.assertLess(revoke, dispatch)
        self.assertLess(dispatch, store)

    def test_independent_shadow_never_grants_publication_authority(self):
        start = self.source.index("static bool multires_perf02_independent_shadow_enabled()")
        end = self.source.index("/* PERF03 observation only:", start)
        shadow = self.source[start:end]
        for token in ("sparse_prewrite_independent_requested() && !baseline_enabled()",
                      "sculpt_sparse_prewrite.arm_clean(scope)",
                      "binding_observed", "sparse.compare_captured(",
                      "OBSERVED_UNVERIFIED", "dense_baseline=0 authority=0"):
            self.assertIn(token, shadow)
        for token in ("sculpt_journal_baseline.capture(", "layer_local_route(",
                      "sculpt_region_covered_window =", "t1534_publish("):
            self.assertNotIn(token, shadow)
        candidate = self.source.index("perf02_sparse_capture_candidate = multires_perf02_independent_shadow_enabled()")
        boundary = self.source.rindex("if (keep_view) {", 0, candidate)
        self.assertIn("ss.multires_owner.key()", self.source[candidate:candidate+400])
        self.assertLess(boundary, candidate)
        arm = self.source.index("multires_perf02_sparse_arm(ss, *ccg);", candidate)
        clear = self.source.rindex("multires_sculpt_changes_clear(ss, *pbvh);", candidate, arm)
        self.assertLess(clear, arm)
        self.assertIn("multires_sculpt_local_commit_enabled(), false,", self.source)
        self.assertIn("multires_perf02_sparse_observe(ss, ccg, owner_observed && topology_nodes.is_empty());",
                      self.source)


    def test_layer_observation_is_separate_from_base_permit(self):
        self.assertIn("ccg.dirty.coords && !ccg.sculpt_layer_observation.window", self.source)
        begin = self.source.index("/* PERF03-A: start a diagnostic layer observation window")
        end = self.source.index("/* COMMIT_KEEP_CCG_V1:", begin)
        arm = self.source[begin:end]
        for token in ("perf02_requested", "master_generation_probe_enabled()",
                      "ss.multires_owner.key()", "multires_journal_capture_baseline",
                      "multires_perf02_sparse_arm", "multires_perf03_bind_layer_observation"):
            self.assertIn(token, arm)
        self.assertNotIn("t1534_capture_publication", arm)
        self.assertIn("multires_sculpt_local_commit_enabled(), false,", self.source)
        validate = self.source.index("multires_perf03_validate_layer_observation(*object, ss, *ccg);")
        self.assertLess(validate, self.source.index("multires_sculpt_changes_sync(ss, *pbvh, *ccg);", validate))
        root = SOURCE.parents[2]
        ccg = (root / "blenkernel/intern/subdiv_ccg.cc").read_text(encoding="utf-8")
        self.assertIn("subdiv_ccg.sculpt_layer_observation = {};", ccg)

    def test_zero_delta_smooth_preserves_validation(self):
        path = SOURCE.parents[2] / "editors/sculpt_paint/mesh/sculpt_layer_delta_smooth_v01.hh"
        src = path.read_text(encoding="utf-8")
        start = src.index("inline bool raw_offset(State &s,")
        end = src.index("inline bool raw_offset(const int index", start)
        raw = src[start:end]
        fast = raw.index("if (delta == float3(0.0f) && !s.base_delta_reference)")
        self.assertLess(raw.index("validate_grid(s, coord.grid_index)"), fast)
        self.assertLess(raw.index("if (!finite(delta))"), fast)
        self.assertLess(fast, raw.index("BKE_subdiv_ccg_grid_to_face_index"))
        self.assertIn("s.raw_offsets.add(index, out)", raw[fast:])


if __name__ == "__main__":
    unittest.main()
