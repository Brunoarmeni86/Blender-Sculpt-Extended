# SPDX-License-Identifier: GPL-2.0-or-later
"""Composition mask-channel contracts; actual byte parity is a native gate."""
import re
import unittest
from pathlib import Path

ROOT = Path("source/blender")


def body(source, name):
    match = re.search(r"^ *(?:static )?(?:void|bool) " + name + r"\([^;{}]*?\)\s*\{", source, re.M)
    assert match, name
    return source[match.end():source.index("\n}", match.end())]


def check(ccg, rna, layers):
    assert re.search(r"if \(update_masks\) \{\s*subdiv_ccg_eval_grid_element_mask\(", body(ccg, "subdiv_ccg_eval_grid_element"))
    batch = body(ccg, "subdiv_ccg_eval_prepared_batch")
    assert re.search(r"if \(update_masks\) \{\s*const double profile_mask_start", batch)
    assert batch.count("subdiv_ccg_eval_grid_element_mask(") == 1
    assert re.search(r"if \(update_masks\) \{\s*const double profile_mask_start[^;]*;\s*for \([^{}]*\) \{\s*const OpenSubdiv_PatchCoord &coord[^;]*;\s*subdiv_ccg_eval_grid_element_mask\(", batch)
    assert re.search(r"if \(update_masks && !subdiv_ccg.masks.is_empty\(\)\) \{\s*float mask =", body(ccg, "average_grid_element"))
    assert re.search(r"if \(update_masks && !subdiv_ccg.masks.is_empty\(\)\) \{\s*subdiv_ccg.masks\[destination\] =", body(ccg, "element_accumulator_copy"))
    edges = {"subdiv_ccg_recalc_inner_grid_normals": [["subdiv_ccg_average_inner_face_grids",1]],"BKE_subdiv_ccg_update_normals": [["subdiv_ccg_recalc_inner_grid_normals",1],["subdiv_ccg_average_faces_boundaries_and_corners",1]],"subdiv_ccg_average_inner_face_grids": [["average_grid_element",1],["element_accumulator_add",1],["element_accumulator_copy",1]],"subdiv_ccg_average_grids_boundary": [["element_accumulator_add",1],["element_accumulator_copy",1]],"subdiv_ccg_average_grids_corners": [["element_accumulator_add",1],["element_accumulator_copy",1]],"subdiv_ccg_average_boundaries": [["subdiv_ccg_average_grids_boundary",1]],"subdiv_ccg_average_corners": [["subdiv_ccg_average_grids_corners",1]],"subdiv_ccg_average_faces_boundaries_and_corners": [["subdiv_ccg_average_boundaries",1],["subdiv_ccg_average_corners",1]],"BKE_subdiv_ccg_average_stitch_faces": [["subdiv_ccg_average_inner_face_grids",1],["subdiv_ccg_average_faces_boundaries_and_corners",1]],"shape_key_ccg_stitch_update_normals": [["subdiv_ccg_average_inner_face_grids",1],["subdiv_ccg_average_boundaries",2],["subdiv_ccg_average_corners",2],["subdiv_ccg_recalc_inner_grid_normals",1]],"BKE_subdiv_ccg_stitch_update_normals_reuse": [["shape_key_ccg_stitch_update_normals",1]]}
    edges["BKE_subdiv_ccg_evaluate_faces_existing"] = [
        ["subdiv_ccg_eval_displaced_faces_batch", 1], ["subdiv_ccg_eval_tiled_batch_s04", 1],
        ["subdiv_ccg_eval_regular_grid", 1],
        ["subdiv_ccg_eval_special_grid", 1], ["shape_key_ccg_stitch_update_normals", 1],
        ["BKE_subdiv_ccg_average_stitch_faces", 1], ["BKE_subdiv_ccg_update_normals", 1]]
    edges["BKE_subdiv_ccg_evaluate_existing"] = [
        ["subdiv_ccg_evaluate_existing_impl", 1]]
    edges["subdiv_ccg_evaluate_existing_impl"] = [
        ["subdiv_ccg_eval_full_batch_v01", 1], ["subdiv_ccg_eval_regular_grid", 1],
        ["subdiv_ccg_eval_special_grid", 1], ["BKE_subdiv_ccg_recalc_normals", 1]]
    edges["subdiv_ccg_eval_full_batch_v01"] = [
        ["subdiv_ccg_eval_displaced_faces_batch", 1], ["subdiv_ccg_eval_tiled_batch_s04", 3]]
    edges["subdiv_ccg_eval_displaced_faces_batch"] = [
        ["subdiv_ccg_eval_prepared_batch", 1]]
    edges["subdiv_ccg_eval_tiled_batch_s04"] = [
        ["subdiv_ccg_eval_prepared_batch", 1]]
    edges["BKE_subdiv_ccg_recalc_normals"] = [
        ["subdiv_ccg_recalc_inner_grid_normals", 1], ["BKE_subdiv_ccg_average_grids", 1]]
    edges["BKE_subdiv_ccg_average_grids"] = [
        ["BKE_subdiv_ccg_average_stitch_faces", 1],
        ["subdiv_ccg_average_boundaries", 1], ["subdiv_ccg_average_corners", 1]]
    # S04/S08 share the prepared kernel and carry additional cache/index
    # arguments after update_masks. Check every call, not just good ones.
    tails = {
        ("BKE_subdiv_ccg_evaluate_existing", "subdiv_ccg_evaluate_existing_impl"): r"update_masks,\s*nullptr",
        ("subdiv_ccg_evaluate_existing_impl", "subdiv_ccg_eval_full_batch_v01"): r"update_masks,\s*limit_build",
        ("subdiv_ccg_eval_full_batch_v01", "subdiv_ccg_eval_displaced_faces_batch"): r"update_masks,\s*limit_build",
        ("subdiv_ccg_eval_full_batch_v01", "subdiv_ccg_eval_tiled_batch_s04"): r"update_masks,\s*limit_build",
        ("subdiv_ccg_eval_displaced_faces_batch", "subdiv_ccg_eval_prepared_batch"): r"update_masks,\s*-1,\s*limit_build,\s*derivative_repairs",
        ("subdiv_ccg_eval_tiled_batch_s04", "subdiv_ccg_eval_prepared_batch"): r"update_masks,\s*int\(start\),\s*limit_build,\s*derivative_repairs,\s*corrected_shadow",
        ("BKE_subdiv_ccg_evaluate_faces_existing", "subdiv_ccg_eval_tiled_batch_s04"): r"update_masks,\s*nullptr,\s*&face_mask,\s*native_derivatives,\s*repair_count",
        ("BKE_subdiv_ccg_evaluate_faces_existing", "subdiv_ccg_eval_displaced_faces_batch"): r"update_masks,\s*nullptr,\s*repair_count",
    }
    for caller, targets in edges.items():
        text = body(ccg, caller)
        for callee, count in targets:
            matches = re.findall(r"\b" + callee + r"\(([\s\S]*?)\);", text)
            assert len(matches) == count, (caller, callee)
            if (caller, callee) == ("subdiv_ccg_eval_full_batch_v01", "subdiv_ccg_eval_tiled_batch_s04"):
                # The added RC2 candidate is position-only; exactly one call
                # must have masks disabled and an isolated shadow destination.
                shadow_tail = r",\s*false,\s*nullptr,\s*nullptr,\s*true,\s*nullptr,\s*&shadow\s*$"
                shadow = [call for call in matches if re.search(shadow_tail, call)]
                assert len(shadow) == 1, (caller, callee, "shadow mask isolation")
                matches = [call for call in matches if call not in shadow]
                assert len(matches) == 2
            tail = tails.get((caller, callee), r"update_masks")
            assert all(re.search(r",\s*" + tail + r"\s*$", call) for call in matches), (caller, callee)
    assert "BKE_subdiv_ccg_update_normals(*ccg, face_mask, nullptr, false);" in rna
    assert "*ccg, face_mask, stitch_ms, normals_ms, false);" in rna
    assert "*ccg,*subdiv,face_mask,nullptr,false);" in rna
    assert "*ccg, *subdiv, face_mask, nullptr, false);" in layers


class Contract(unittest.TestCase):
    def setUp(self):
        self.ccg = (ROOT / "blenkernel/intern/subdiv_ccg.cc").read_text()
        self.rna = (ROOT / "makesrna/intern/rna_modifier.cc").read_text()
        self.layers = (ROOT / "blenkernel/intern/multires_sculpt_layers.cc").read_text()

    def test_isolation(self):
        check(self.ccg, self.rna, self.layers)

    def test_full_geometry_refresh_preserves_mask(self):
        multires=(ROOT / "blenkernel/intern/multires.cc").read_text()
        refresh=body(multires, "multires_refresh_sculpt_ccg")
        self.assertIn("BKE_subdiv_ccg_evaluate_existing(*ccg, *subdiv, nullptr, false)",refresh)
        self.assertNotIn("BKE_subdiv_ccg_evaluate_existing(*ccg, *subdiv, nullptr)",refresh)
        # A newly allocated CCG must still initialize masks, including the
        # uncached retry after a rejected S08 candidate. Geometry-only refresh
        # continues to pass false through the public wrapper.
        fresh = self.ccg.split("std::unique_ptr<SubdivCCG> BKE_subdiv_to_ccg(", 1)[1].split(
            "static bool subdiv_prepared_assets_probe_s02(", 1)[0]
        calls = re.findall(r"subdiv_ccg_evaluate_existing_impl\(([\s\S]*?)\)\)\s*\{", fresh)
        self.assertEqual(len(calls), 2)
        for call in calls:
            self.assertRegex(call, r"^\*subdiv_ccg,\s*subdiv,\s*mask_evaluator,\s*true,")
        self.assertIn("mask_owner.get(), true", self.ccg)

    def test_mask_evaluator_ownership_and_trace(self):
        evaluator=(ROOT / "blenkernel/intern/subdiv_ccg_mask.cc").read_text()
        self.assertIn("Array<PolyCornerIndex> ptex_face_corner;",evaluator)
        init=body(evaluator,"BKE_subdiv_ccg_mask_init_from_paint")
        self.assertLess(init.index("mask_init_data(*data, mesh)"),
                        init.index("mask_evaluator->user_data = data.release()"))
        self.assertIn("mask_owner.get()",self.ccg)
        self.assertIn("mask_owner.reset()",self.ccg)
        trace=body(evaluator,"mask_input_trace_audit17")
        self.assertIn('std::strcmp(fixture, "1")',trace)
        self.assertIn('std::strcmp(trace, "1")',trace)
        self.assertIn("area > limit - samples",trace)

    def test_subdiv_preparation_ownership(self):
        subdiv=(ROOT / "blenkernel/intern/subdiv.cc").read_text()
        self.assertLess(subdiv.index("Subdiv *replacement = new_from_converter(settings, converter)"),
                        subdiv.index("free(subdiv);",subdiv.index("Subdiv *replacement =")))
        self.assertIn("return update_from_converter(subdiv, settings, &converter);",subdiv)
        self.assertIn("BLI_SCOPED_DEFER(release_candidate_evaluator);",self.layers)
        self.assertLess(self.layers.index("delete candidate.evaluator;"),
                        self.layers.index("subdiv->evaluator = candidate.evaluator;"))
        reshape=(ROOT / "blenkernel/intern/multires_reshape.cc").read_text()
        trace=body(reshape,"multires_subdivide_trace_grids_audit17")
        self.assertIn("area * count > 1048576",trace)
        self.assertEqual(reshape.count('"delta", "layer", grids, mesh->corners_num, top_level'),2)

    def test_l0_reference_failed_refinement_invalidates_cache(self):
        ref=body(self.layers,"l0_reference_prepare")
        self.assertIn("entry.snapshot_valid &&",ref)
        self.assertLess(ref.index("entry.snapshot_valid = false;"),
                        ref.index("eval_begin_from_mesh("))
        self.assertLess(ref.index("BLI_SCOPED_DEFER(discard_failed_values);"),
                        ref.index("eval_begin_from_mesh("))
        self.assertLess(ref.index("eval_begin_from_mesh("),
                        ref.index("entry.snapshot_valid = true;"))
        self.assertIn("delete entry.values.evaluator;",ref)

    def test_audit17_generated_mask_probes_compile(self):
        from run_audit17_same_binary import mask_probe, mask_refusal_probe
        source=Path("doc/sculpt_extended/tests/t1539_audit11_native.py").read_text()
        compile(mask_probe(source),"mask_probe.py","exec")
        refusal=mask_refusal_probe(source)
        compile(refusal,"mask_refusal.py","exec")
        self.assertIn("for attempt in range(2):",refusal)
        self.assertIn('status=={"CANCELLED"}',refusal)
        self.assertIn('snap("ext_mask_refusal_"+str(attempt))==after',refusal)
        generated=mask_probe(source)
        self.assertIn('ob().update_tag(refresh={"DATA"})',generated)
        self.assertIn('out/"graph_pre_scalar.json"',generated)
        runner=Path("doc/sculpt_extended/tests/run_audit17_same_binary.py").read_text()
        compile(runner,"run_audit17_same_binary.py","exec")
        for marker in ("ALL_WITHOUT_REUSE","ALL_WITHOUT_NUMERIC","ALL_WITHOUT_BINDING",
                       "ALL_WITHOUT_INDEX","ALL_WITHOUT_INDEX_VERIFY","mask_input_timeline.txt"):
            self.assertIn(marker,runner)

    def test_a10_publication_tag_probe_is_scoped(self):
        undo=(ROOT / "editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        probe=undo.split("/* AUDIT17-A10:",1)[1].split(
            'if (const char *audit = std::getenv("BLENDER_SCULPT_POLYPAINT_V04_DIAGNOSTICS");',1)[0]
        self.assertIn('std::getenv("T1539_AUDIT11_FIXTURE")',probe)
        self.assertIn('fixture && STREQ(fixture, "1") && sync_probe',probe)
        self.assertIn('DEG_id_tag_update(&master.id, ID_RECALC_SYNC_TO_EVAL);',probe)
        self.assertIn('DEG_id_tag_update(&master.id, ID_RECALC_GEOMETRY);',probe)
        self.assertNotIn("DEG_evaluate",probe)
        self.assertNotIn("BKE_sculpt_update_object",probe)
        runner=Path("doc/sculpt_extended/tests/run_audit17_same_binary.py").read_text()
        self.assertIn('"ALL_WITHOUT_INDEX":(4,5)',runner)
        self.assertIn('routes=("GLOBAL","ALL_VERIFY_CONTROL",*publish_routes,*deferred_routes)',runner)
        self.assertIn("ALL_VERIFY_DEFERRED_SYNC",runner)
        self.assertIn("ALL_VERIFY_DEFERRED_GEOMETRY",runner)
        self.assertIn("ticket in seen and ticket not in queued",runner)
        key=(ROOT / "makesrna/intern/rna_key.cc").read_text()
        deferred=key.split("/* A10.5 native experiment:",1)[1].split(
            "WM_main_add_notifier(NC_OBJECT | ND_MODIFIER, sculpt_owner);",1)[0]
        self.assertIn("mask_publication_ticket_probe_enabled()",deferred)
        self.assertIn("note_queued(observed, ticket)",deferred)
        self.assertNotIn("DEG_evaluate",deferred)
        self.assertNotIn("CustomData_get_layer_for_write",deferred)
        self.assertIn('"mask_publish_sync_validation.json"',runner)
        self.assertIn('result="REVIEW_REQUIRED",routes=checks,production_authority=False',runner)

    def test_a10_storage_lineage_and_phase_summary(self):
        from run_audit17_same_binary import scalar_marker_probe, scalar_phase_summary
        source=Path("doc/sculpt_extended/tests/t1539_audit11_native.py").read_text()
        generated=scalar_marker_probe(source)
        compile(generated,"scalar_markers.py","exec")
        self.assertEqual(source.count("bpy.context.view_layer.update()"),
                         generated.count("bpy.context.view_layer.update()"))
        self.assertEqual(source.count("key().value=target"),generated.count("key().value=target"))
        self.assertNotIn("AUDIT17_GRAPH_MASK_PROBE",generated)
        summary=scalar_phase_summary([
            "AUDIT17_SCALAR_SET_BEGIN 0",
            "[AUDIT12_SHAPE_LIFETIME] phase=AFTER route=LOCAL generation=56",
            "AUDIT17_SCALAR_SET_END 0",
            "AUDIT17_SCALAR_UPDATE_BEGIN 0",
            "[AUDIT12_GRAPH_RETIRE] site=MESH_DATA_UPDATE authority=0",
            "[AUDIT17_MASK_COPY] src=0x1 dst=0x2 authority=0",
            "AUDIT17_SCALAR_UPDATE_END 0",
            "AUDIT17_SCALAR_SET_BEGIN 1"])
        self.assertFalse(summary["authority"])
        phases=summary["phases"]
        self.assertTrue(phases["0:SET"]["complete"])
        self.assertEqual(phases["0:UPDATE"]["events"]["AUDIT12_GRAPH_RETIRE"],1)
        self.assertEqual(phases["0:UPDATE"]["events"]["AUDIT17_MASK_COPY"],1)
        self.assertFalse(phases["1:SET"]["complete"])
        self.assertNotIn("1:UPDATE",phases)
        mesh=(ROOT / "blenkernel/intern/mesh.cc").read_text()
        self.assertIn("[AUDIT17_MASK_COPY]",mesh)
        multires=(ROOT / "blenkernel/intern/multires.cc").read_text()
        flush=body(multires,"multires_flush_mask_brush_updates")
        self.assertLess(flush.index("if (!ok) { return false; }"),
                        flush.index("[AUDIT17_MASK_MASTER]"))
        evaluator=(ROOT / "blenkernel/intern/subdiv_ccg_mask.cc").read_text()
        self.assertIn("storage=%p",body(evaluator,"mask_input_trace_audit17"))

    def test_a10_mixed_layer_publication_preflights_mask_before_swap(self):
        multires=(ROOT / "blenkernel/intern/multires.cc").read_text()
        commit=body(multires,"multires_flush_sculpt_updates_impl")
        staged=commit.split("int64_t skipped_reference_samples = 0;",1)[1]
        self.assertLess(staged.index("MEM_allocN_len(old)"),
                        staged.index("Mesh *scratch = BKE_mesh_copy_for_eval"))
        publish=staged.split("GridPaintMask *masks = ccg->dirty.masks",1)[1]
        self.assertIn("staged.level < previous.level",publish)
        self.assertIn("MEM_allocN_len(staged.data) < mask_area * sizeof(float)",publish)
        self.assertIn("if (!dst || MEM_allocN_len(dst) < directory_bytes)",publish)
        self.assertLess(publish.index("if (!dst || MEM_allocN_len(dst) < directory_bytes)"),
                        publish.index("std::swap(layer->disps[corner].disps, result[corner].disps)"))
        self.assertNotIn("BLI_assert(dst != nullptr)",publish)
        compatibility=body(self.layers,"compatible")
        self.assertIn("MEM_allocN_len(base) < directory_bytes",compatibility)
        self.assertIn("MEM_allocN_len(layer.disps) < directory_bytes",compatibility)
        self.assertIn("grid.disps && MEM_allocN_len(grid.disps) < payload_bytes",compatibility)
        self.assertNotIn("for (int i = 0; i < side * side",compatibility)

    def test_a10_cumulative_reopen_and_timing_contract(self):
        from run_audit17_same_binary import scalar_phase_summary
        summary=scalar_phase_summary(["AUDIT17_SCALAR_TIME 0 1.5 2.5",
            "AUDIT17_SCALAR_TIME 1 nan 4","AUDIT17_SCALAR_TIME 2 -1 3"])
        self.assertEqual(summary["timings"],{"0":{"setter_ms":1.5,"update_ms":2.5,"total_ms":4.0}})
        runner=Path("doc/sculpt_extended/tests/run_audit17_same_binary.py").read_text()
        compile(runner,"run_audit17_same_binary.py","exec")
        self.assertIn('choices=range(2,8)',runner)
        self.assertIn('gate="7188ca4e452b5bf912a0ce5a916580120a937f9b"',runner)
        self.assertIn('invoke(route+"_REOPEN",reopen_flags,"original.py",saved)',runner)
        self.assertIn('oracle["channels"]==live["channels"]',runner)
        self.assertIn('compared==baseline_extended',runner)
        self.assertIn('reopen_flags.pop("BLENDER_MULTIRES_MASK_DEFERRED_SYNC_AUDIT17",None)',runner)

    def test_a10_mixed_visibility_publication_is_independent(self):
        multires=(ROOT / "blenkernel/intern/multires.cc").read_text()
        commit=body(multires,"multires_flush_sculpt_updates_impl")
        split=commit.split("/* A10.10: publish supported Visibility independently",1)[1].split(
            "/* Masks are an independent persistent domain.",1)[0]
        self.assertIn("ccg->dirty.hidden && (rc2_visibility || legacy_exact)",split)
        self.assertIn("ccg->level != mmd->sculptlvl",split)
        self.assertLess(split.index("publication_input_valid"),
                        split.index("multires_flush_mask_updates_impl"))
        self.assertLess(split.index("ccg->dirty.masks = false;"),
                        split.index("import_legacy_exact"))
        self.assertLess(split.index("if (!imported)"),split.index("ccg->dirty.hidden = false;"))
        self.assertIn("changes.visibility_grids.fill(false);",split)
        self.assertNotIn("ccg->dirty.coords = false;",split)
        self.assertEqual(split.count("multires_sculpt_changes_clear(ss, *pbvh);"),1)
        self.assertLess(split.index("if (!coords_pending)"),
                        split.index("multires_sculpt_changes_clear(ss, *pbvh);"))
        self.assertIn("ccg->dirty.coords && !visibility_committed",commit)
        self.assertLess(commit.index("const bool t1532_geometry_only"),
                        commit.index("bool visibility_committed"))
        header=(ROOT / "blenkernel/BKE_sculpt_facesets_visibility_rc2.hh").read_text()
        layout=header.split("inline bool layout(",1)[1].split("/* L0 bridge",1)[0]
        self.assertIn("MEM_allocN_len(grids)<size_t(mesh.corners_num)*sizeof(MDisps)",layout)
        self.assertIn("MEM_allocN_len(grids[c].hidden)<bitmap_bytes",layout)
        native=header.split("inline bool import_native(",1)[1].split("struct Snapshot",1)[0]
        self.assertLess(native.index("publication_input_valid"),native.index("ensure(mesh,mmd)"))
        self.assertIn("if (!grids) { return false; }",native)

    def test_a10_cache_retirement_and_layer_copy_probe_contract(self):
        obj=(ROOT / "blenkernel/intern/object.cc").read_text()
        mandatory=body(obj,"BKE_object_free_derived_caches")
        self.assertIn("REFUSED_MANDATORY_DISCARD",mandatory)
        self.assertLess(mandatory.index("if (!object_update_from_subsurf_ccg(ob))"),
                        mandatory.index("object_discard_derived_caches(ob)"))
        optional=body(obj,"BKE_object_try_free_derived_caches")
        self.assertIn("!ob || !ob->runtime || !BLI_thread_is_main()",optional)
        self.assertLess(optional.index("if (!object_update_from_subsurf_ccg(ob))"),
                        optional.index("object_discard_derived_caches(ob)"))
        self.assertIn("return false;",optional.split("if (!object_update_from_subsurf_ccg(ob))",1)[1].split(
            "object_discard_derived_caches",1)[0])
        probe=body(obj,"ccg_cache_sync_probe_enabled")
        self.assertIn('std::getenv("T1539_AUDIT11_FIXTURE")',probe)
        self.assertIn("return disposable && probe",probe)
        layout=body(obj,"ccg_copy_layout_matches")
        for field in ("edges_num","corner_edges()","edges()","corner_verts()","faces()"):
            self.assertIn(field,layout)
        eviction=body(obj,"object_update_from_subsurf_ccg")
        layer=eviction.split("const bool sync_mesh =",1)[1].split("Sculpt Layer commit failed",1)[0]
        self.assertLess(layer.index("ccg_copy_layout_matches"),layer.index("multires_flush_sculpt_updates"))
        self.assertIn("if (sync_mesh)",layer)
        self.assertIn("if (coords_pending || hidden_pending)",layer)
        self.assertIn("if (mask_pending)",layer)
        self.assertNotIn("DEG_id_tag_update",layer)
        wrapper=body(self.layers,"copy")
        self.assertEqual(wrapper.strip(),"copy_impl(dst,src,false);")
        self.assertIn("const bool omit_high, const bool omit_color_faceset = false",self.layers)
        copied=self.layers.split("static void copy_impl(",1)[1].split("\nvoid copy(MultiresModifierData",1)[0]
        self.assertIn("BLENDER_MULTIRES_LAYER_COPY_TRACE_AUDIT17",copied)
        self.assertIn("copy_layer(*dst_layer, src_layer, trace ? &layer_bytes : nullptr, omit_high, omit_corrections, retained_corners, journal)",copied)
        self.assertIn("const bool omit_corrections = false",Path("source/blender/blenkernel/intern/multires_sculpt_layers.cc").read_text())
        self.assertIn("if (!omit_color_faceset)",copied)
        self.assertIn("AUDIT17_LAYER_COPY",copied)

    def test_a10_missing_dirty_mask_is_refused(self):
        multires=(ROOT / "blenkernel/intern/multires.cc").read_text()
        writer=body(multires,"multires_flush_mask_updates_impl")
        absent=writer.split("if (ccg.masks.is_empty())",1)[1].split("if (level <",1)[0]
        self.assertIn("return !ccg.dirty.masks;",absent)
        self.assertNotIn("return true;",absent)
        commit=body(multires,"multires_flush_sculpt_updates_impl")
        mask=commit.split("/* Masks are an independent persistent domain.",1)[1].split(
            "MultiresSculptLayer *layer",1)[0]
        self.assertLess(mask.index("if (!multires_flush_mask_updates_impl"),
                        mask.index("ccg->dirty.masks = false;"))
        self.assertIn("changes.mask_grids.fill(false);",mask)
        self.assertNotIn("changes.mask_grids.clear();",mask)

    def test_a1019_a1020_owner_sync_and_early_global_contract(self):
        multires=(ROOT / "blenkernel/intern/multires.cc").read_text()
        flush=body(multires,"multires_flush_mask_brush_updates")
        owner=flush.split("/* A10.19:",1)[1]
        self.assertLess(flush.index("if (!ok) { return false; }"),
                        flush.index("ccg.dirty.masks = false;"))
        self.assertLess(flush.index("ccg.dirty.masks = false;"),
                        flush.index("/* A10.19:"))
        for token in ('T1539_AUDIT11_FIXTURE','BLENDER_MULTIRES_MASK_OWNER_SYNC_AUDIT17',
                      'BLI_thread_is_main()', '!DEG_is_evaluated_id(&object.id)',
                      '!DEG_is_evaluated_id(&mesh.id)', 'ID_REAL_USERS(&mesh.id) == 1',
                      'ccg.level == original_mmd->totlvl', '!other_pending'):
            self.assertIn(token,owner)
        self.assertIn("DEG_id_tag_update(&mesh.id, ID_RECALC_SYNC_TO_EVAL)",owner)
        self.assertNotIn("DEG_id_tag_update",body(multires,"multires_flush_mask_updates_impl"))
        key=(ROOT / "makesrna/intern/rna_key.cc").read_text()
        control=body(key,"rna_shape_key_control_transaction")
        self.assertIn("allow_local && !early_global",control)
        self.assertIn('early_fixture && STREQ(early_fixture, "1")',control)
        self.assertIn('early_probe && STREQ(early_probe, "1")',control)
        self.assertIn("outcome == Outcome::Local || (early_global && outcome == Outcome::Global)",control)
        self.assertLess(control.index("note_queued(observed, ticket)"),
                        control.index("rna_Key_update_data(bmain, nullptr, ptr)"))
        self.assertIn("DEG_id_tag_update(&key->id, tag)",control)
        runner=Path("doc/sculpt_extended/tests/run_audit17_same_binary.py").read_text()
        compile(runner,"run_audit17_same_binary.py","exec")
        for token in ("--owner-sync-ab","ALL_VERIFY_OWNER_SYNC",
                      "ALL_VERIFY_EARLY_GLOBAL_DEFERRED_SYNC","ALL_VERIFY_EARLY_GLOBAL_OWNER_SYNC",
                      "owner_sync_ab_validation.json","not local_events and not prepared_builds"):
            self.assertIn(token,runner)
        for flag in ("BLENDER_MULTIRES_MASK_OWNER_SYNC_AUDIT17","BLENDER_SHAPEKEY_EARLY_GLOBAL_AUDIT17"):
            self.assertIn(f'reopen_flags.pop("{flag}",None)',runner)

    def test_a1019_finer_mask_undo_refuses_before_swap(self):
        undo=(ROOT / "editors/sculpt_paint/mesh/sculpt_undo.cc").read_text()
        prepare=body(undo,"prepare_mask_restore_view")
        self.assertIn("if (stored.level > node->mask_master_level)",prepare)
        self.assertLess(prepare.index("stored.level > node->mask_master_level"),
                        prepare.index("BLENDER_SCULPT_UNDO_REJECT_MASK_STAGE_AUDIT17"))
        self.assertNotIn("restore_mask_master(object",prepare)

    def test_idle_pbvh_and_shrinkwrap_preserve_clean_mask(self):
        pbvh=(ROOT / "blenkernel/intern/pbvh.cc").read_text()
        normal=pbvh.split("void Tree::update_normals(",1)[1].split(
            "void update_normals(",1)[0]
        self.assertIn("const bool update_masks = subdiv_ccg.dirty.masks || ss.cache != nullptr",normal)
        self.assertIn("BKE_subdiv_ccg_update_normals(subdiv_ccg, faces_to_update, &writes, update_masks)",normal)
        self.assertIn("BKE_subdiv_ccg_update_normals(subdiv_ccg, faces_to_update, nullptr, update_masks)",normal)
        modifier=(ROOT / "modifiers/intern/MOD_multires.cc").read_text()
        self.assertIn("BKE_subdiv_ccg_average_grids(ccg, false)",modifier)
        self.assertIn("BKE_subdiv_ccg_recalc_normals(ccg, false)",modifier)
        filters=(ROOT / "editors/sculpt_paint/mesh/sculpt_filter_mask.cc").read_text()
        self.assertIn("BKE_subdiv_ccg_average_grids(subdiv_ccg);",filters)

    def test_reject_mask_writes(self):
        for text in [
            self.ccg.replace("if (update_masks && !subdiv_ccg.masks.is_empty())", "if (!subdiv_ccg.masks.is_empty())"),
            self.ccg.replace("subdiv_ccg_average_grids_corners(subdiv_ccg, key, adjacent_vert, writes, update_masks);",
                             "subdiv_ccg_average_grids_corners(subdiv_ccg, key, adjacent_vert, writes, true);"),
            self.ccg.replace("if (update_masks) {", "if (true) {"),
            self.ccg.replace("update_masks,\n                                       int(start), limit_build, derivative_repairs",
                             "true,\n                                       int(start), limit_build, derivative_repairs"),
            self.ccg.replace("mask_evaluator, update_masks, nullptr,\n                                      &face_mask, native_derivatives, repair_count",
                             "mask_evaluator, true, nullptr,\n                                      &face_mask, native_derivatives, repair_count"),
            self.ccg.replace("native_derivatives, update_masks,\n                nullptr, repair_count",
                             "native_derivatives, true,\n                nullptr, repair_count"),
            self.ccg.replace("update_masks, nullptr);", "true, nullptr);"),
            self.ccg.replace("update_masks,\n                                 -1, limit_build", "true,\n                                 -1, limit_build"),
        ]:
            self.assertNotEqual(text, self.ccg, "Negative mutation must change the source")
            with self.assertRaises(AssertionError):
                check(text, self.rna, self.layers)


if __name__ == "__main__":
    unittest.main()
