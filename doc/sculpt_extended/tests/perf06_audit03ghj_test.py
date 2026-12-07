"""Targeted source contracts and arithmetic examples; no native GPU execution."""
from pathlib import Path
import tempfile
import unittest
from perf06_memory_ledger import analyze

ROOT = Path(__file__).resolve().parents[3]
DRAW = ROOT / "source/blender/draw/intern/draw_pbvh.cc"
MULTIRES = ROOT / "source/blender/blenkernel/intern/multires.cc"


class Audit(unittest.TestCase):
    def test_detached_snapshot_transfer(self):
        src = MULTIRES.read_text()
        block = src.split("auto before = multires_perf06_full_reference(*mesh, *mmd, *ccg);", 1)[1]
        block = block.split("const MultiresLocalCommitResult local_result", 1)[0]
        self.assertIn("std::move(before->positions)", block)
        self.assertIn("std::move(before->normals)", block)
        self.assertNotIn("before->positions.as_span()", block)
        self.assertIn("PERF06_CANONICAL_SNAPSHOT_MOVE", block)
        ref = src.split("static std::unique_ptr<SubdivCCG> multires_perf06_full_reference(", 1)[1]
        ref = ref.split("using Perf06PositionPreview", 1)[0]
        self.assertIn("eval_begin_from_mesh", ref)
        self.assertNotIn("eval_init_displacement(", ref)

    def test_snapshot_retired_before_baseline_or_global_fallback(self):
        src = MULTIRES.read_text()
        block = src.split("const MultiresLocalCommitResult local_result =", 1)[1]
        block = block.split("const bool live_displacement_active", 1)[0]
        success, fallback = block.split("/* The independent precommit reference", 1)
        self.assertLess(success.index("multires_perf06_canonical_interior_probe("),
                        success.index("canonical_before = {};"))
        self.assertLess(success.index("canonical_before = {};"),
                        success.index("multires_journal_capture_baseline("))
        self.assertLess(fallback.index("canonical_before = {};"),
                        fallback.index("[LAYER_COMMIT_ROUTE] route=GLOBAL"))

    def test_global_protection_observation_is_bounded_and_non_authoritative(self):
        src = MULTIRES.read_text()
        block = src.split("/* The independent precommit reference", 1)[1]
        setup = block.split("const bool live_displacement_active", 1)[0]
        self.assertIn("global_count <= 1048576", setup)
        self.assertIn("ccg->level == mmd->totlvl", setup)
        self.assertIn("!ccg->dirty.masks && !ccg->dirty.hidden", setup)
        self.assertIn("canonical_before = {};", setup)
        publication = block.split('trace_phase("validate_masks");', 1)[1].split(
            "ccg->dirty.coords = false;", 1)[0]
        self.assertLess(publication.index("protected_payload_changed +="),
                        publication.index("before_layer_payload_write()"))
        after = publication.split('trace_phase("publish");', 1)[1]
        self.assertIn("multires_perf06_full_reference", after)
        self.assertIn("old_live.add", after)
        self.assertIn("old_new.add", after)
        self.assertIn("live_new.add", after)
        self.assertIn("catch (const std::bad_alloc &)", after)
        self.assertNotIn("return fail()", after)
        self.assertNotIn("return false;", after)

    def test_ledger_separates_transfer(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "cold.log"
            p.write_text("event=CCG_LIFECYCLE_T11 phase=ALLOCATED ccg=0x1 pos_bytes=120 normal_bytes=120 mask_bytes=0\n"
                         "event=PERF06_CANONICAL_SNAPSHOT_MOVE ccg=0x1 pos_bytes=120 normal_bytes=120 authority=0\n"
                         "event=CCG_LIFECYCLE_T11 phase=DESTROY_BEGIN ccg=0x1 pos_bytes=0 normal_bytes=0 mask_bytes=0\n")
            result = analyze(p)
            self.assertEqual(result["max_observed_ccg_payload_bytes"], 240)
            self.assertEqual(result["detached_snapshot_transferred_bytes"], 240)
            self.assertEqual(result["unretired_at_log_end"], 0)

    def test_restitch_reuses_only_retired_owned_snapshot(self):
        src = MULTIRES.read_text()
        block = src.split("static bool multires_perf06_preview_nodes(", 1)[1].split(
            "struct Perf06LiveEvaluatorAudit", 1)[0]
        self.assertIn("Perf06CanonicalBefore &retired_before", block)
        self.assertNotIn("Array<float3> before_pos(", block)
        self.assertNotIn("Array<float3> before_no(", block)
        tokens = ("retired_before.positions.size() != reference.positions.size()",
                  "std::copy(reference.positions.begin()", "std::copy(reference.normals.begin()",
                  "BKE_subdiv_ccg_update_normals(reference",
                  "pos.add(retired_before.positions[i], reference.positions[i])")
        offsets = [block.index(t) for t in tokens]
        self.assertEqual(offsets, sorted(offsets))
        self.assertIn("no.add(retired_before.normals[i], reference.normals[i])", block)
        self.assertIn("for (const int64_t i : retired_before.positions.index_range())", block)
        seam = src.split("static void multires_perf06_canonical_seam_probe(", 1)[1].split(
            "static void multires_perf06_canonical_interior_probe(", 1)[0]
        terminal = seam.index("multires_perf06_preview_nodes(pbvh, ccg, preview, normals, *reference, before)")
        for token in ("multires_perf06_review_preview(", "multires_perf06_review_protection(",
                      "excluded.add(before.normals[i], reference->normals[i])"):
            self.assertLess(seam.index(token), terminal)
        self.assertNotIn("before.positions", seam[terminal:])
        self.assertNotIn("before.normals", seam[terminal:])

    def test_ledger_separates_reused_scratch_from_ccg_payload(self):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "cold.log"
            p.write_text("event=PERF06_RESTITCH_SCRATCH_REUSE pos_bytes=120 normal_bytes=120 authority=0\n"
                         "event=PERF06_RESTITCH_SCRATCH_REUSE pos_bytes=120 normal_bytes=120 authority=0\n")
            row = analyze(p)
            self.assertEqual(row["restitch_scratch_reuse_events"], 2)
            self.assertEqual(row["restitch_scratch_reused_bytes_cumulative"], 480)
            self.assertEqual(row["max_observed_ccg_payload_bytes"], 0)
            p.write_text("event=PERF06_RESTITCH_SCRATCH_REUSE pos_bytes=120 normal_bytes=0 authority=0\n")
            with self.assertRaises(ValueError):
                analyze(p)

    def test_postmaster_controls_survive_environment_reads(self):
        src = MULTIRES.read_text()
        block = src.split("const char *legacy_control_env =", 1)[1].split(
            "const bool live_displacement_active", 1)[0]
        self.assertLess(block.index("const bool legacy_control ="),
                        block.index("const char *perf02_env"))
        self.assertIn("perf02_scope && legacy_control);", block)
        self.assertLess(block.index("const bool canonical_oracle_requested ="),
                        block.index("const MultiresLocalCommitResult local_result ="))
        after = block.split("const MultiresLocalCommitResult local_result =", 1)[1]
        self.assertNotIn("before_env", after)
        self.assertIn("if (canonical_oracle_requested)", after)

    def test_observation_failure_after_master_does_not_retry(self):
        src = MULTIRES.read_text()
        block = src.split("/* The persistent layer is already committed.", 1)[1].split(
            "/* The independent precommit reference", 1)[0]
        handler = block.split("catch (const std::bad_alloc &)", 1)[1]
        self.assertIn("sculpt_journal_baseline.retire()", handler)
        self.assertIn("sculpt_sparse_prewrite.unknown_before_write()", handler)
        self.assertIn("sculpt_layer_observation = {}", handler)
        self.assertIn("master_committed=1", handler)
        self.assertIn("return true;", handler)
        self.assertNotIn("return false;", handler)
        self.assertNotIn("return fail()", handler)

    def test_layer_pbvh_sparse_coverage_retains_oracle_and_guards(self):
        src = (ROOT / "source/blender/makesrna/intern/rna_modifier.cc").read_text()
        block = src.split("/* PERF06-F12:", 1)[1].split("r_changed_nodes = int(changed_nodes.size());", 1)[0]
        self.assertIn("sparse_coverage ? 0 : ccg->grids_num", block)
        self.assertIn("!covered_sparse.add(grid)", block)
        self.assertIn("!covered_sparse.contains(grid)", block)
        self.assertIn("grid < 0 || grid >= ccg->grids_num", block)
        self.assertIn("INVALID_PBVH_GRID", block)
        self.assertIn("INCOMPLETE_PBVH_COVERAGE", block)
        before = src.split("/* PERF06-F12:", 1)[0].rsplit("const Span<bke::pbvh::GridsNode> nodes", 1)[1]
        self.assertIn("nodes.index_range()", before)
        self.assertIn("write_grids.contains(grid)", before)

    def test_strength_profile_keeps_reconstruction_transaction_order(self):
        src = (ROOT / "source/blender/makesrna/intern/rna_modifier.cc").read_text()
        block = src.split("const bool profile_reconstruction =", 1)[1].split('r_reason="V1_FALLBACK";', 1)[0]
        tokens = ("subdiv->displacement_evaluator = nullptr;",
                  "displacement_attach_from_multires(",
                  "eval_init_displacement(subdiv)",
                  "BKE_subdiv_ccg_evaluate_faces_existing(",
                  "if (!evaluated)",
                  "displacement_free_prepared(previous)",
                  "PERF06_LAYER_RECONSTRUCT_PROFILE")
        positions = [block.index(t) for t in tokens]
        self.assertEqual(positions, sorted(positions))
        self.assertIn("subdiv->displacement_evaluator = previous;", block)
        self.assertIn("return false;", block)

    def test_pbvh_index_shadow_never_selects_native_nodes(self):
        src = (ROOT / "source/blender/makesrna/intern/rna_modifier.cc").read_text()
        block = src.split("/* F12-B:", 1)[1].split("const double eval_start", 1)[0]
        self.assertIn("inverse.size() == ccg->grids_num", block)
        self.assertIn("inverse_exact && inverse[grid] != node_i", block)
        self.assertIn("if (!valid_nodes)", block)
        self.assertIn("INCOMPLETE_PBVH_COVERAGE", block)
        self.assertIn("authority=0", block)
        self.assertNotIn("changed_nodes =", block.replace("r_changed_nodes =", ""))
        self.assertNotIn("return false;", block.split("if (index_shadow)", 1)[1])

    def test_binding_shadow_does_not_authorize_reuse(self):
        src = (ROOT / "source/blender/makesrna/intern/rna_modifier.cc").read_text()
        block = src.split("/* F13-B:", 1)[1].split("const bool profile_reconstruction", 1)[0]
        self.assertIn("topology_match && bke::subdiv::displacement_matches_shape_key_binding(", block)
        self.assertIn("authority=0", block)
        self.assertNotIn("subdiv->displacement_evaluator =", block)
        self.assertNotIn("return false;", block)
        rest = src.split("const bool profile_reconstruction =", 1)[1].split('r_reason="V1_FALLBACK";', 1)[0]
        self.assertIn("subdiv->displacement_evaluator = nullptr;", rest)
        self.assertIn("displacement_attach_from_multires(", rest)
        self.assertIn("BKE_subdiv_ccg_evaluate_faces_existing(", rest)

    def test_topology_notification_retires_inverse_before_consumers(self):
        src = (ROOT / "source/blender/blenkernel/intern/pbvh.cc").read_text()
        block = src.split("void Tree::tag_topology_changed(", 1)[1].split(
            "void Tree::tag_face_sets_changed(", 1)[0]
        self.assertIn("if (!node_mask.is_empty())", block)
        tokens = ("partition_generation_ =",
                  "grid_to_node_ = {};",
                  "Channel::Topology",
                  "draw_data->tag_topology_changed")
        offsets = [block.index(token) for token in tokens]
        self.assertEqual(offsets, sorted(offsets))

    def test_regional_batch_bound_fused_without_changing_policy(self):
        src = (ROOT / "source/blender/blenkernel/intern/subdiv_ccg.cc").read_text()
        block = src.split("bool BKE_subdiv_ccg_evaluate_faces_existing(", 1)[1].split(
            "static void subdiv_ccg_allocate_adjacent_edges", 1)[0]
        tokens = ("int max_grids_per_face = 1;",
                  "dirty_face_indices.append(face_index);",
                  "max_grids_per_face = std::max(",
                  "shape_key_batch_memory_cap(",
                  "shape_key_batch_tune_state(",
                  "threading::parallel_for(",
                  "subdiv_ccg_eval_displaced_faces_batch(")
        offsets = [block.index(token) for token in tokens]
        self.assertEqual(offsets, sorted(offsets))
        self.assertNotIn("shape_key_batch_max_grids_per_face(", src)
        self.assertIn("int(subdiv_ccg.faces[face_index].size())", block)

    def test_f14_single_bounds_flush_per_refresh(self):
        pbvh = (ROOT / "source/blender/blenkernel/intern/pbvh.cc").read_text()
        block = pbvh.split("void Tree::update_bounds_grids(", 1)[1].split(
            "void Tree::update_bounds_bmesh(", 1)[0]
        self.assertIn("this->flush_bounds_to_parents();", block)
        for path in ("source/blender/makesrna/intern/rna_modifier.cc",
                     "source/blender/blenkernel/intern/multires_sculpt_layers.cc",
                     "source/blender/blenkernel/intern/multires.cc"):
            src = (ROOT / path).read_text()
            self.assertNotIn("pbvh->update_bounds_grids(ccg->positions, ccg->grid_area);\n  pbvh->flush_bounds_to_parents();", src)
            self.assertNotIn("pbvh.update_bounds_grids(ccg->positions, ccg->grid_area);\n  pbvh.flush_bounds_to_parents();", src)

    def test_f14_optional_binding_allocation_refusal_is_nonfatal(self):
        src = (ROOT / "source/blender/makesrna/intern/rna_modifier.cc").read_text()
        block = src.split("/* F13-B:", 1)[1].split("const bool profile_reconstruction", 1)[0]
        self.assertIn("catch (const std::bad_alloc &)", block)
        self.assertIn("result=REFUSED reason=allocation authority=0", block)
        self.assertNotIn("return false;", block)

    def test_f14_forced_regional_batch_uses_shared_scratch_bound(self):
        src = (ROOT / "source/blender/blenkernel/intern/subdiv_ccg.cc").read_text()
        block = src.split("bool BKE_subdiv_ccg_evaluate_faces_existing(", 1)[1].split(
            "static void subdiv_ccg_allocate_adjacent_edges", 1)[0]
        self.assertIn("bke::subdiv_ccg_t11::forced_face_batch(", block)
        self.assertIn("bke::subdiv_ccg_t11::regional_batch_scratch_fit(", block)
        self.assertIn("std::min(forced_batch, std::max(1, scratch_fit))", block)
        self.assertIn("oversized_single_face", block)
        self.assertIn("dirty_face_indices, system_threads, scratch_fit", block)
        self.assertNotIn("std::atoi(batch_env)", block)

    def test_f15_regional_tiles_reuse_s04_before_writes_and_keep_numeric_control(self):
        src = (ROOT / "source/blender/blenkernel/intern/subdiv_ccg.cc").read_text()
        block = src.split("static bool subdiv_ccg_eval_tiled_batch_s04(", 1)[1].split(
            "static bool subdiv_ccg_eval_full_batch_v01(", 1)[0]
        tokens = ("region->foreach_index", "append_tile_span(", "scratch.reinitialize(lanes)",
                  "catch (const std::bad_alloc &)", "threading::parallel_for(",
                  "tile_span_at(", "subdiv_ccg_eval_prepared_batch(")
        offsets = [block.index(token) for token in tokens]
        self.assertEqual(offsets, sorted(offsets))
        self.assertNotIn("return reject(", block.split("threading::parallel_for(", 1)[1])
        self.assertIn("profile, preserve_native_derivatives, update_masks", block)
        local = src.split("bool BKE_subdiv_ccg_evaluate_faces_existing(", 1)[1].split(
            "static void subdiv_ccg_allocate_adjacent_edges", 1)[0]
        self.assertIn("&face_mask, native_derivatives", local)
        self.assertIn("!tiled_done && can_batch_displaced", local)
        self.assertIn("collect_batch_profile ? &batch_profile : nullptr, native_derivatives, update_masks", local)
        self.assertIn("BLENDER_MULTIRES_CCG_REGIONAL_NATIVE_DERIVATIVES_PERF06", local)
        self.assertIn("BLENDER_MULTIRES_CCG_REGIONAL_TILED_PERF06", local)

    def test_f16_displacement_construction_has_detached_owners(self):
        src = (ROOT / "source/blender/blenkernel/intern/subdiv_displacement_multires.cc").read_text()
        block = src.split("static Displacement *displacement_build_multires_binding(", 1)[1].split(
            "void displacement_attach_from_multires(", 1)[0]
        tokens = ("std::unique_ptr<Displacement", "std::unique_ptr<MultiresDisplacementData",
                  "binding->user_data = data.get()", "displacement_init_data(*binding",
                  "displacement_init_functions(binding.get())", "data.release()", "binding.release()")
        offsets = [block.index(token) for token in tokens]
        self.assertEqual(offsets, sorted(offsets))
        self.assertEqual(src.count("MEM_new_zeroed<Displacement>"), 1)
        self.assertEqual(src.count("MEM_new<MultiresDisplacementData>"), 1)
        self.assertEqual(src.count("displacement_build_multires_binding("), 4)
        self.assertIn("std::unique_ptr<Displacement, decltype(&displacement_free_prepared)> next", src)
        self.assertIn("return next.release();", src)

    def test_f16_rna_prepare_refusal_precedes_sample_evaluation(self):
        src = (ROOT / "source/blender/makesrna/intern/rna_modifier.cc").read_text()
        block = src.split("Displacement *previous = subdiv->displacement_evaluator;", 1)[1].split(
            "const bool evaluated=BKE_subdiv_ccg_evaluate_faces_existing(", 1)[0]
        tokens = ("try {", "displacement_attach_from_multires(", "eval_init_displacement(subdiv)",
                  "catch (const std::bad_alloc &)", "displacement_free_prepared(subdiv->displacement_evaluator);",
                  "subdiv->displacement_evaluator = previous;", "CCG_EVALUATOR_PREPARE_ALLOCATION",
                  "return false;", "const double reconstruct_start")
        cursor = 0
        for token in tokens:
            cursor = block.index(token, cursor) + len(token)

    def test_f16_tile_scratch_is_bounded_by_largest_actual_tile(self):
        src = (ROOT / "source/blender/blenkernel/intern/subdiv_ccg.cc").read_text()
        block = src.split("static bool subdiv_ccg_eval_tiled_batch_s04(", 1)[1].split(
            "static bool subdiv_ccg_eval_full_batch_v01(", 1)[0]
        self.assertIn("std::min<int64_t>(tile_points, largest_span)", block)
        self.assertIn("local.patch_coords.reinitialize(scratch_points)", block)
        self.assertIn("count > 0 && count <= scratch_points", block)
        self.assertIn("int64_t(lanes) * scratch_points * bytes_per_point", block)

    def test_f17_regional_preflight_validates_layout_before_sampling(self):
        src = (ROOT / "source/blender/blenkernel/intern/subdiv_ccg.cc").read_text()
        block = src.split("bool BKE_subdiv_ccg_can_evaluate_faces_existing(", 1)[1].split(
            "bool BKE_subdiv_ccg_evaluate_faces_existing(", 1)[0]
        for marker in ("int64_t(subdiv_ccg.grid_size) * subdiv_ccg.grid_size",
                       "int64_t(subdiv_ccg.grids_num) * subdiv_ccg.grid_area",
                       "std::numeric_limits<int>::max()", "subdiv_ccg.masks.size()",
                       "subdiv_ccg.normals.size()", "level.GetNumEdges()", "level.GetNumVertices()",
                       "grids.one_after_last() > subdiv_ccg.grids_num",
                       "grids.size() != level.GetFaceVertices(face_index).size()",
                       "ptex_count != (grids.size() == 4 ? 1 : grids.size())"):
            self.assertIn(marker, block)
        self.assertNotIn("subdiv.evaluator", block)
        evaluate = src.split("bool BKE_subdiv_ccg_evaluate_faces_existing(", 1)[1]
        tokens = ("BKE_subdiv_ccg_can_evaluate_faces_existing(",
                  "if (!subdiv.evaluator || !subdiv.evaluator->eval_output)",
                  "BKE_subdiv_ccg_invalidate_sculpt_publication(subdiv_ccg);")
        offsets = [evaluate.index(token) for token in tokens]
        self.assertEqual(offsets, sorted(offsets))

    def test_f17_optional_pbvh_index_failure_preserves_tree_construction(self):
        src = (ROOT / "source/blender/blenkernel/intern/pbvh.cc").read_text()
        block = src.split('std::getenv("BLENDER_SHAPEKEY_PBVH_INDEX")', 1)[1].split(
            "const BitGroupVector<> &grid_hidden", 1)[0]
        tokens = ("try {", "Array<int> inverse", "valid && seen == inverse.size()",
                  "pbvh.grid_to_node_ = std::move(inverse)", "catch (const std::bad_alloc &)",
                  "result=REFUSED reason=allocation authority=0")
        offsets = [block.index(token) for token in tokens]
        self.assertEqual(offsets, sorted(offsets))
        self.assertNotIn("return", block)

    def test_f18_tangent_and_history_are_diagnostic_only(self):
        src = (ROOT / "source/blender/blenkernel/intern/multires.cc").read_text()
        probe = src.split("/* F18-B2:", 1)[1].split("/* STABLE01-S02:", 1)[0]
        # S02 is a separate private-page preview; its store helper may write
        # detached pages only. Keep the original F18 no-store restriction.
        detached = src.split("/* STABLE01-S02:", 1)[1].split("    int allocated = 0;", 1)[0]
        self.assertIn("Grid *page = MEM_new_array_zeroed<Grid>", detached)
        self.assertIn("copy_v3_v3(page[i], staged[int64_t(src)])", detached)
        self.assertIn("directory[g].disps = page", detached)
        self.assertIn("stack[k].disps = directory.data()", detached)
        self.assertNotIn("layer.disps[g].disps =", detached)
        self.assertNotIn("before_layer_payload_write", detached)
        self.assertNotIn("staged[int64_t(source)] =", detached)
        self.assertIn("math::transform_direction(math::invert(tangent), D)", probe)
        self.assertIn("const float3 &candidate = staged[int64_t(source)]", probe)
        self.assertIn("compact_staging ? packed++ : offset(dirty_i) + i", probe)
        self.assertIn("if (!selected(g, i))", probe)
        self.assertIn("samples != uint64_t(solved_sample_count)", probe)
        self.assertIn("full_sample_count > sample_budget", probe)
        self.assertNotIn("exact_stage_slice_store", probe)
        self.assertNotIn("return failure", probe)
        self.assertNotIn("staged[int64_t(source)] =", probe)
        review = src.split("static void multires_perf06_review_preview(", 1)[1].split(
            "/* B02:", 1)[0]
        self.assertIn("std::min({x, y, side - 1 - x, side - 1 - y, 2})", review)
        for marker in ("live_positions[ring].add", "live_normals[ring].add",
                       "master_positions[ring].add", "master_normals[ring].add"):
            self.assertIn(marker, review)
        self.assertNotIn("update_normals(", review)
        pilot = Path(__file__).with_name("run_perf01_layer_pilot.py").read_text()
        self.assertIn('flags["BLENDER_MULTIRES_LAYER_F18_COMPARE"] = "0"', pilot)
        self.assertIn('if args.canonical_oracle_perf06 and phase == "CHECK" and route == "STAGED":\n            flags["BLENDER_MULTIRES_LAYER_F18_COMPARE"] = "1"', pilot)

    def test_f18_xperf_normal_shadow(self):
        src = MULTIRES.read_text()
        tile = src.split("/* F19-A1:", 1)[1].split("/* F18-D2:", 1)[0]
        self.assertIn("normal_tile<Position>", tile)
        self.assertIn("query_normal(base +", tile)
        self.assertIn("metrics.add(scalar, v)", tile)
        self.assertIn("stitched.add(post->second, v)", tile)
        self.assertIn("metrics.samples == expected", tile)
        self.assertIn("stitched.samples != expected", tile)
        self.assertIn("expected > 65536", tile)
        self.assertIn("std::adjacent_find", tile)
        self.assertNotIn("per_grid < 4", tile)
        self.assertIn("return complete;", tile)
        band = src.split("static void multires_perf06_review_normal_band(", 1)[1].split(
            "/* B02-C:", 1)[0]
        for marker in ("const SubdivCCG &ccg", "const SubdivCCG &reference",
                       "layout.payload_count", "copy.add(live, v)",
                       "retained.add(ref, v)", "patched.add(ref, v)",
                       "band_overlay + interior_overlay == uint64_t(normals.size())",
                       "live_stores=0 authority=0"):
            self.assertIn(marker, band)
        self.assertNotIn("ccg.normals[slot] =", band)
        self.assertNotIn("update_normals(", band)
        self.assertLess(src.index("multires_perf06_review_normal_band(ccg, *reference, normals);"),
                        src.index("multires_perf06_preview_nodes(pbvh, ccg, preview, normals"))

    def test_f19_draw_dense_read_adapter(self):
        src = DRAW.read_text()
        header = (ROOT / "source/blender/blenkernel/BKE_subdiv_ccg.hh").read_text()
        adapter = header.split("Span<float3> normal_grid_for_read(", 1)[1].split(
            "/** Optional mask", 1)[0]
        self.assertIn("normals.as_span().slice(int64_t(grid) * grid_area, grid_area)", adapter)
        self.assertNotIn("cache", adapter)
        self.assertEqual(src.count("normal_grid_for_read(grid)"), 1)
        self.assertEqual(src.count("xperf_normal_grid_for_draw("), 4)
        provider = src.split("static Span<float3> xperf_normal_grid_for_draw(", 1)[1].split(
            "inline short4 normal_float_to_short", 1)[0]
        self.assertIn("verified_normal_grid<float3>", provider)
        self.assertIn("if (!exact)", provider)
        self.assertIn("scratch.reset();", provider)
        self.assertIn("return dense;", provider)
        self.assertIn("return Span<float3>(scratch.get(), ccg.grid_area)", provider)
        self.assertIn("BLENDER_MULTIRES_XPERF_DRAW_NORMAL_VERIFY", src)
        self.assertIn("BLENDER_MULTIRES_XPERF_DRAW_HYBRID_VERIFY", src)
        self.assertIn("candidate.read(side,", provider)
        self.assertIn("std::lock_guard lock(snapshots.mutex)", provider)
        self.assertIn("xperf_normal_snapshots_.clear()", src)
        self.assertIn("XperfDrawNormalSnapshots xperf_normal_snapshots_", src)
        self.assertIn("BLENDER_MULTIRES_XPERF_DRAW_BORROWED_VERIFY", src)
        self.assertIn("entry.candidate.read(", provider)
        self.assertIn("position_copy_bytes=0", provider)
        self.assertIn("xperf_normal_snapshots_.clear(true)", src)
        self.assertNotIn("ccg.normals.as_span().slice", src)
        self.assertNotIn("const Span<float3> normals = subdiv_ccg.normals;", src)
        self.assertIn("normal_quad_v3(normal, positions[p3], positions[p2], positions[p1], positions[p0])", src)
        self.assertIn("Quad duplication is a storage layout, not a flat-shading request.", src)

    def test_f20_regional_sculpt_normal_facade(self):
        root = ROOT / "source/blender/editors/sculpt_paint/mesh"
        sculpt = (root / "sculpt.cc").read_text()
        undo = (root / "sculpt_undo.cc").read_text()
        automask = (root / "sculpt_automasking.cc").read_text()
        self.assertIn("subdiv_ccg.normal_grid_for_read(grids[i])", sculpt)
        self.assertIn("gather_grids_normals(subdiv_ccg, unode.grids, unode.normal.as_mutable_span());", undo)
        self.assertIn("subdiv_ccg.normal_grid_for_read(grids[i])[offset]", automask)

    def test_f20_anchor_cloth_and_producer_observation(self):
        root = ROOT / "source/blender/editors/sculpt_paint/mesh"
        sculpt = (root / "sculpt.cc").read_text()
        cloth = (root / "sculpt_cloth.cc").read_text()
        anchor = sculpt.split("static bool anchor_v5_build(", 1)[1].split(
            "static void do_brush_action(", 1)[0]
        self.assertNotIn("ccg.normals.as_span()", anchor)
        self.assertIn("ccg.normal_sample_for_read(", anchor)
        self.assertIn("ccg.normal_storage_identity_for_read()", anchor)
        self.assertIn("subdiv_ccg.normal_grid_for_read(grid)", cloth)
        self.assertNotIn("normals.copy_from(subdiv_ccg.normals)", cloth)
        source = (ROOT / "source/blender/blenkernel/intern/subdiv_ccg.cc").read_text()
        for route in ("FULL_EVAL", "REGIONAL_EVAL", "RAW_GRID_NORMALS", "FULL_STITCH",
                      "EDGE_CORNER_STITCH", "REGIONAL_STITCH", "REUSED_ADJACENCY_STITCH"):
            self.assertIn('xperf_normal_producer_observe(subdiv_ccg, "' + route + '"', source)
        self.assertIn("authority=0", source.split("static void xperf_normal_producer_observe(", 1)[1].split(
            "Various forward declarations", 1)[0])

    def test_f20_s300_and_shrinkwrap_producer(self):
        root = ROOT / "source/blender"
        draw = DRAW.read_text()
        borrowed = (root / "blenkernel/BKE_multires_xperf_normal_borrowed.hh").read_text()
        layers = (root / "blenkernel/intern/multires_sculpt_layers.cc").read_text()
        self.assertIn("borrowed_normal_sample_limit = UINT64_C(257) * 257", borrowed)
        self.assertIn("use_borrowed ? bke::xperf::borrowed_normal_sample_limit : 65536", draw)
        for tag in ("SHRINKWRAP_ANGLE_WEIGHTED", "SHRINKWRAP_DEFORM"):
            self.assertIn('BKE_subdiv_ccg_xperf_normal_producer_observe(ccg, "' + tag + '"', layers)
        for path in ("brushes/smooth.cc", "sculpt_draw_transport_v01.hh",
                     "sculpt_face_set.cc", "sculpt_polypaint_blur_v01.hh",
                     "sculpt_polypaint_v04.hh"):
            text = (root / "editors/sculpt_paint/mesh" / path).read_text()
            self.assertIn("normal_sample_for_read(", text)

    def test_f20_hybrid_release_is_terminal_and_detached(self):
        src = MULTIRES.read_text()
        block = src.split("static void multires_perf06_detached_hybrid_normals(", 1)[1].split(
            "/* PERF06-A02:", 1)[0]
        self.assertIn("SubdivCCG &reference", block)
        self.assertIn("exact.bit_changed", block)
        self.assertLess(block.index("exact.bit_changed"),
                        block.index("reference.normals = Array<float3>();"))
        self.assertIn("view.read_grid<Position>", block)
        self.assertIn("view.bind_adaptive<Position>", block)
        self.assertIn("repeat.explicit_samples", block)
        self.assertIn("first_hash == repeat_hash", block)
        pilot = (ROOT / "doc/sculpt_extended/tests/run_perf01_layer_pilot.py").read_text()
        self.assertIn('flags["BLENDER_MULTIRES_XPERF_ADAPTIVE_NORMALS"] = "0"', pilot)
        self.assertIn('flags["BLENDER_MULTIRES_XPERF_ADAPTIVE_NORMALS"] = "1"', pilot)
        self.assertIn('args.xperf_normal_mode == "adaptive"', pilot)
        self.assertIn("classify_ms", block)
        self.assertIn("verify_ms", block)
        self.assertIn("replay_ms", block)
        self.assertIn("initial, false", block)
        self.assertIn("repeat, false", block)
        self.assertIn("PERF06_F21_HOT_NORMALS", block)
        self.assertIn("BLENDER_SCULPT_COMMIT_KEEP_CCG=\"0\"", pilot)
        self.assertIn("BSE_PERF21_VERIFY_TIMING", pilot)
        self.assertNotIn("ccg.normals", block)
        tail = src.split("multires_perf06_canonical_seam_probe(\n      ccg,", 1)[1].split(
            "/* T15 shadow only.", 1)[0]
        self.assertIn("multires_perf06_detached_hybrid_normals(*reference, grids);", tail)
        self.assertLess(tail.index("live_audit.report();"),
                        tail.index("multires_perf06_detached_hybrid_normals(*reference, grids);"))

    def test_f18_binding_detail_is_read_only_and_preserves_all_refusals(self):
        src = (ROOT / "source/blender/blenkernel/intern/subdiv_displacement_multires.cc").read_text()
        block = src.split("bool displacement_matches_shape_key_binding(", 1)[1].split(
            "void displacement_free_prepared(", 1)[0]
        reasons = ("displacement_type", "level", "external_storage", "not_initialized",
                   "native_shadow", "subdiv_identity", "mesh_identity", "modifier_identity",
                   "grid_level", "texture_controls", "displacement_directory", "mask_directory",
                   "face_directory", "ptex_directory", "texture_matrix", "ptex_offset",
                   "ptex_corner", "ptex_extent", "layer_membership", "layer_count")
        for reason in reasons:
            self.assertIn('return reject("' + reason + '")', block)
        for marker in ("data.mesh != &mesh", "data.mmd != &mmd",
                       "data.sampled_layers[sampled] != &layer",
                       "sampled != data.sampled_layers.size()",
                       "data.faces.data().data() != faces.data().data()",
                       "data.face_ptex_offset.data() != offsets.data()"):
            self.assertIn(marker, block)
        self.assertNotIn("displacement_attach", block)
        self.assertNotIn("face_ptex_offset_get(", block)
        src = (ROOT / "source/blender/blenkernel/intern/multires.cc").read_text()
        self.assertIn("texture_matrix, &binding_detail", src)
        self.assertIn("PERF06_CANONICAL_LIVE_BINDING_DETAIL", src)

    def test_hidden_and_coarse_indices_not_bounded_by_primitive_count(self):
        # Four 129x129 smooth grids, only one quad visible in last grid.
        side = 129
        high = 3 * side * side + side + 1
        self.assertGreater(high, 6)
        # Last quad in the last grid crosses the U16 boundary.
        high = 4 * side * side - 1
        self.assertGreaterEqual(high, 65535)
        self.assertNotEqual(high & 65535, high)
        src = DRAW.read_text()
        self.assertEqual(src.count("r_max_index = std::max({r_max_index, v0, v1, v2, v3});"), 4)
        self.assertIn("builder.index_max = max_index;", src)
        self.assertNotIn("builder.index_max = 6 * visible_quad_len;", src)
        self.assertIn("GPU_indexbuf_build_ex(&builder, 0, max_index, false)", src)

    def test_visibility_reads_do_not_clone_full_bitmap(self):
        src = (ROOT / "source/blender/editors/sculpt_paint/mesh/sculpt.cc").read_text()
        self.assertNotIn("const BitGroupVector<> grid_hidden = subdiv_ccg.grid_hidden;", src)
        self.assertGreaterEqual(src.count(
            "const BitGroupVector<> &grid_hidden = subdiv_ccg.grid_hidden;"), 4)

    def test_layout_transition_retires_borrowers_first(self):
        src = DRAW.read_text()
        block = src.split("BitSpan DrawCacheImpl::ensure_use_flat_layout(", 1)[1]
        block = block.split("BLI_NOINLINE static void flush_vbo_data", 1)[0]
        self.assertIn("grid_layout_dirty_", block)
        self.assertIn("bool(use_flat_layout_[i]) != bool(next[i])", block)
        self.assertLess(block.index("free_batches("), block.index("free_ibos("))
        self.assertLess(block.index("free_batches("), block.index("free_vbos("))
        self.assertLess(block.index("free_vbos("), block.index("use_flat_layout_ = std::move(next)"))
        self.assertNotIn("shared_grid_tri_indices_.clear", block)
        topology = src.split("void DrawCacheImpl::free_nodes_with_changed_topology(", 1)[1]
        topology = topology.split("BLI_NOINLINE static void ensure_vbos_allocated_mesh", 1)[0]
        self.assertLess(topology.index("free_batches("), topology.index("free_ibos("))

    def test_rc4_refused_import_does_not_project(self):
        src = (ROOT / "source/blender/editors/sculpt_paint/mesh/paint_hide.cc").read_text()
        block = src.split("if (!bke::facesets_visibility_rc2::import_native(mesh,*mmd,ccg,mode))", 1)[1]
        self.assertLess(block.index("return;"), block.index("facesets_visibility_rc2::project(mesh"))

    def test_extract_committed_mask_not_replayed(self):
        block = MULTIRES.read_text().split(
            "static bool multires_flush_visibility_for_extract_impl(Object &object)\n{", 1)[1]
        block = block.split("bool multires_flush_visibility_for_extract(Object", 1)[0]
        tokens = ("multires_flush_mask_updates_impl(", "ccg.dirty.masks = false;",
                  "ss->change_set.mask_grids.fill(false);",
                  "ss->change_set.masks_full = false;", "const bool imported")
        positions = [block.index(t) for t in tokens]
        self.assertEqual(positions, sorted(positions))
        self.assertIn("if (!imported) { return false; }", block)


if __name__ == "__main__":
    unittest.main()
