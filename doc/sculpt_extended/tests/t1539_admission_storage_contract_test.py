# SPDX-License-Identifier: GPL-2.0-or-later
"""AUDIT07E-G static contracts, not native execution or concurrency tests."""
from pathlib import Path
import unittest
from t1539_ccg_ownership_contract_test import require_order

ROOT = Path(__file__).resolve().parents[3] / "source/blender"

def check_remove(ed):
    guard = ed.split("static bool multires_modifier_removal_admitted(", 1)[1].split("bool modifier_remove(", 1)[0]
    require_order(guard, "multires_publication_recovery_required(*ob)", "bmain->objects.first",
                  "owner->data != ob->data", "object_has_modifier(owner",
                  "multires_publication_recovery_required(*owner)", "ss->subdiv_ccg",
                  "ss->cache", "ss->filter_cache",
                  "ss->expand_cache", "native_batch_probe_enabled()", "batch_active()")
    remove = ed.split("bool modifier_remove(ReportList", 1)[1].split("static bool modifiers_clear_impl", 1)[0]
    require_order(remove, "if (!multires_modifier_removal_admitted(bmain, ob))", "return false;", "object_modifier_remove(")
    clear = ed.split("static bool modifiers_clear_impl(", 1)[1].split("void modifiers_clear(", 1)[0]
    require_order(clear, "!multires_modifier_removal_admitted(bmain, ob)", "return false;", "while (md)", "object_modifier_remove(")

def check_cache(obj):
    copy = obj.split("static void copy_ccg_data(", 1)[1].split("static bool object_update_from_subsurf_ccg", 1)[0]
    require_order(copy, "if (mesh_dst == mesh_src)", "return;", "CustomData_free_layer(")
    flush = obj.split("static bool object_update_from_subsurf_ccg(", 1)[1].split("void BKE_object_eval_assign_data", 1)[0]
    layout = obj.split("static bool ccg_copy_layout_matches(",1)[1].split(
        "static bool ccg_cache_sync_probe_enabled",1)[0]
    for field in ("verts_num","edges_num","corners_num","faces_num","faces()",
                  "corner_verts()","corner_edges()","edges()"):
        assert field in layout, field
    require_order(flush, "md_eval.persistent_uid == md.persistent_uid",
                  "if (mmd_eval)", "mmd_eval = nullptr;",
                  "const bool mesh_admitted", "ccg_copy_layout_matches(*mesh_cow, *mesh_orig)",
                  "if (mmd_eval && mesh_admitted && multires_flush_sculpt_updates(object_orig))",
                  "bke::multires_layers::copy(*mmd_eval, mmd)")
    require_order(flush, "if (!mesh_orig || !data_orig", "return false;",
                  "if (!ccg_copy_layout_matches(*mesh_cow, *mesh_orig))",
                  "return false;", "multires_flush_mask_updates(", "if (!multiresModifier_reshapeFromCCG(",
                  'report_refusal("Multires cache reshape failed")', "return false;",
                  "copy_ccg_data(mesh_cow, mesh_orig, CD_MDISPS)", "subdiv_ccg->dirty.coords = false")

def check_optional_eviction(obj):
    checked = obj.split("bool BKE_object_try_free_derived_caches(", 1)[1].split(
        "void BKE_object_free_caches(", 1)[0]
    require_order(checked, "BLI_thread_is_main()", "ss->subdiv_ccg", "return false;",
                  "if (!object_update_from_subsurf_ccg(ob))", "return false;",
                  "object_discard_derived_caches(ob)", "return true;")
    purge = obj.split("void BKE_object_free_caches(", 1)[1]
    require_order(purge, "BKE_object_try_free_derived_caches(object)",
                  "update_flag |= ID_RECALC_GEOMETRY")

def check_external_path(multi, rna):
    reload = multi.split("bool multires_force_external_reload(", 1)[1].split(
        "/* reset the multires levels", 1)[0]
    require_order(reload, "BLI_thread_is_main()", "ID_REAL_USERS(&mesh->id) > 1",
                  "ss->subdiv_ccg", "UnboundNativeBoundary boundary", "sculpt_layers.is_empty()",
                  "multires_flush_sculpt_updates_impl(object, nullptr)",
                  "if (!CustomData_external_path_has_layers(", "return false;",
                  "multires_retire_sculpt_view_after_flush(object)",
                  "STRNCPY(mesh->corner_data.external->filepath, filepath)",
                  "CustomData_external_reload(", "return true;")
    setter = rna.split("static void rna_MultiresModifier_filepath_set(", 1)[1].split(
        "static int rna_MultiresModifier_filepath_length", 1)[0]
    require_order(setter, "if (!multires_force_external_reload(ob, value))", "return;",
                  "DEG_id_tag_update(")
    assert "STRNCPY" not in setter
    property_def = rna.split('"rna_MultiresModifier_filepath_set");', 1)[1].split(
        'prop = RNA_def_property(srna, "show_only_control_edges"', 1)[0]
    assert "RNA_def_property_update" not in property_def

def check_mode_exit(sculpt):
    exit_body = sculpt.split("bool object_sculpt_mode_exit(Main &bmain", 1)[1].split(
        "bool object_sculpt_mode_exit(bContext", 1)[0]
    require_order(exit_body, "ss->subdiv_ccg", "ss->cache", "ss->filter_cache",
                  "ss->expand_cache", "return false;", "multires_flush_sculpt_updates(&ob)",
                  "BKE_sculptsession_free(&ob)")

def check_extract_exit(extract):
    body = extract.split("static wmOperatorStatus geometry_extract_apply(", 1)[1]
    require_order(body, "if (!ed::sculpt_paint::object_sculpt_mode_exit(C, depsgraph))",
                  "return OPERATOR_CANCELLED;", "CTX_data_ensure_evaluated_depsgraph(C)",
                  "BKE_id_copy(")

def check_borrows(multi, disp):
    if "== &ss.multires_modifier->modifier" in multi or "== &ss->multires_modifier->modifier" in multi:
        raise AssertionError("Dereference of cached modifier before stack membership")
    init = disp.split("static void initialize(Displacement *displacement)", 1)[1].split("static void eval_displacement", 1)[0]
    require_order(init, "if (!data.borrowed_native_shadow)",
                  "multires_ensure_external_read(const_cast<Mesh *>(data.mesh), data.top_level)",
                  "data.mdisps = static_cast<const MDisps *>",
                  "data.masks = static_cast<const GridPaintMask *>", "data.is_initialized = true;")
    if "data.mmd" in init:
        raise AssertionError("External read must use the captured evaluation level, not a retained modifier")

def check_layer_weight_refusal(rna):
    setter = rna.split("static void rna_MultiresSculptLayer_strength_set(", 1)[1].split(
        "/* LAYER_VISIBLE_INCREMENTAL_V1", 1)[0]
    require_order(setter, "const bool prepared", "if (!prepared)",
                  "BKE_modifier_set_error(ob, &md", "return;", "layer->strength=value;")
    refusal = setter.split("if (!prepared)", 1)[1].split("layer->strength=value;", 1)[0]
    if "multires_force_sculpt_rebuild(" in refusal or "DEG_id_tag_update(" in refusal:
        raise AssertionError("A refused Layer Weight cannot schedule cache eviction")

    callback = rna.split("static void rna_MultiresSculptLayer_strength_animation_update(", 1)[1].split(
        "static void rna_MultiresSculptLayer_strength_update(", 1)[0]
    require_order(callback, "if (ob && (ob->mode & OB_MODE_SCULPT) == 0)",
                  "DEG_id_tag_update(", "WM_main_add_notifier(")
    property_def = rna.split('RNA_def_property_float_funcs(prop, nullptr, '
                             '"rna_MultiresSculptLayer_strength_set", nullptr);', 1)[1].split(
        'prop = RNA_def_property(srna, "visible"', 1)[0]
    require_order(property_def, "PROP_FORCE_GEOMETRY_EVAL | PROP_NO_DEG_UPDATE",
                  '"rna_MultiresSculptLayer_strength_animation_update"')

def check_visibility_and_level(rna, multi, layers, paint):
    visible = rna.split("static void rna_MultiresSculptLayer_visible_set(", 1)[1].split(
        "/* LAYER_SELECT_METADATA_V01", 1)[0]
    refusal = visible.split("if (!bke::multires_layers::commit(*ob))", 1)[1].split(
        "bke::multires_layers::set_visible", 1)[0]
    require_order(refusal, "BKE_modifier_set_error", "return;")
    assert "multires_force_sculpt_rebuild(" not in refusal
    assert "DEG_id_tag_update(" not in refusal
    vis_prop = rna.split('"rna_MultiresSculptLayer_visible_set");', 1)[1].split(
        'prop = RNA_def_property(srna, "group_id"', 1)[0]
    require_order(vis_prop, "PROP_NO_DEG_UPDATE", '"rna_MultiresSculptLayer_visible_update"')
    level = rna.split("static void rna_MultiresModifier_sculpt_levels_set(", 1)[1].split(
        "static void rna_MultiresModifier_level_range", 1)[0]
    require_order(level, "new_level == mmd->sculptlvl", "return;",
                  "if (!multires_try_set_sculpt_level(", "return;", "DEG_id_tag_update(")
    level_prop = rna.split('"rna_MultiresModifier_sculpt_levels_set",', 1)[1].split(
        'prop = RNA_def_property(srna, "render_levels"', 1)[0]
    require_order(level_prop, "PROP_NO_DEG_UPDATE", '"rna_MultiresModifier_recording_update"')
    assert '"rna_Modifier_update"' not in level_prop
    kernel = multi.split("bool multires_try_set_sculpt_level(", 1)[1].split(
        "bool multires_force_external_reload(", 1)[0]
    require_order(kernel, "BLI_thread_is_main()", "member = true", "multires_publication_recovery_admitted",
                  "ss->expand_cache", "ID_REAL_USERS", "UnboundNativeBoundary boundary",
                  "if (!multires_force_sculpt_rebuild_impl(", "return false;",
                  "multires_mask_sync_to_base", "multires_mask_sync_from_base",
                  "if (!mask_ok)", "return false;", "mmd.sculptlvl = level;")
    assert kernel.index("multires_mask_sync_to_base") > kernel.index("if (!multires_force_sculpt_rebuild_impl(")
    assert kernel.index("multires_mask_sync_from_base") > kernel.index("if (!multires_force_sculpt_rebuild_impl(")
    commit = layers.split("bool commit(Object &object", 1)[1].split("bool compatible(", 1)[0]
    require_order(commit, "ss->expand_cache", "return false;", "multires_flush_sculpt_updates(")
    mesh_fixture = paint.split("class MeshPaintBVHTest", 1)[1].split("class GridsBVHTest", 1)[0]
    grid_fixture = paint.split("class GridsBVHTest", 1)[1].split("class BMeshPaintBVHTest", 1)[0]
    assert "subdiv_ccg.reset()" not in mesh_fixture
    require_order(grid_fixture, "subdiv::Settings settings{}", "void TearDown()", "subdiv_ccg.reset()",
                  "BKE_id_free(nullptr, cube_mesh)")


def check_v04_color_publication(src):
    # Source contract only: no claims about native execution or lifetime.
    body = src.split("static void do_polypaint_all_v04(", 1)[1]
    hook = "mesh.runtime->multires_master_writes.before_color_write();"
    assert body.count(hook) == 2, "Expected exactly two mutually exclusive batch hooks"
    require_order(body, 'color_v04_abort("L0_undo_capture");return;',
                  hook, "auto attribute=active_color_attribute_for_write(mesh)",
                  "attribute.finish();", "const double publish_start=",
                  "if(!cage&&!staged.empty())" + hook,
                  "for(auto &entry:staged)", "MEM_SAFE_DELETE(live.colors)",
                  "std::memcpy(live.colors")
    assert body.index(hook) > body.index('color_v04_abort("grid_undo_capture");return;')


def check_retained_faceset_publication(src):
    hook = "mesh.runtime->multires_master_writes.before_face_set_write();"
    hr = src.split("static wmOperatorStatus hr_boundary_edit_v17(", 1)[1].split(
        "static wmOperatorStatus rc10_grow_shrink(", 1)[0]
    assert hr.count(hook) == 1
    require_order(hr, "undo::push_nodes(depsgraph, object, affected, undo::Type::FaceSet);",
                  hook, "for (auto &stage : staged)", "MEM_SAFE_DELETE(stored.ids)")
    rc10 = src.split("static wmOperatorStatus rc10_grow_shrink(", 1)[1].split(
        "static void edit_grow_shrink(", 1)[0]
    assert rc10.count(hook) == 2
    require_order(rc10, "undo::capture_facesets_l0_master(", "return OPERATOR_CANCELLED;",
                  "undo::push_nodes(depsgraph,object,nodes,undo::Type::FaceSet);",
                  hook, "auto base=ensure_face_sets_mesh(mesh);", "base.span[f]=after[f];",
                  "if (staged.empty()) { return OPERATOR_FINISHED; }",
                  "undo::push_nodes(depsgraph,object,nodes,undo::Type::FaceSet);",
                  hook, "for (auto &stage:staged)", "MEM_SAFE_DELETE(grid.ids)")
    l0 = src.split("static wmOperatorStatus l0_boundary_edit_v17(", 1)[1].split(
        "static wmOperatorStatus edit_op_exec(", 1)[0]
    assert l0.count(hook) == 1
    require_order(l0, "undo::capture_facesets_l0_master(", "return OPERATOR_CANCELLED;",
                  "undo::push_nodes(depsgraph, object, affected, undo::Type::FaceSet);",
                  hook, "auto base = ensure_face_sets_mesh(mesh);", "base.span[face] = current[face];")


def check_faceset_brush_publication(src):
    hook = "id_cast<Mesh *>(object.data)->runtime->multires_master_writes.before_face_set_write();"
    l0 = src.split("static void do_draw_face_sets_brush_mesh(", 1)[1].split(
        "static bool facesets_audit_enabled(", 1)[0]
    assert l0.count(hook) == 1
    require_order(l0, "undo::capture_facesets_l0_master(", "no L0 write",
                  "undo::push_nodes(depsgraph, object, node_mask, undo::Type::FaceSet);",
                  hook, "face_set::ensure_face_sets_mesh(", "threading::EnumerableThreadSpecific",
                  "calc_faces(")
    hr = src.split("static void do_draw_face_sets_brush_grids(", 1)[1].split(
        "struct BMeshLocalData", 1)[0]
    assert hr.count(hook) == 1
    require_order(hr, "lower-level protection unavailable; no write", "if (!retained_disps) { return; }",
                  "undo::push_nodes(depsgraph, object, node_mask, undo::Type::FaceSet);",
                  hook, "const auto paint_nodes", "calc_grids(",
                  "if (high_resolution) {", "paint_nodes(MutableSpan<int>());",
                  "face_set::ensure_face_sets_mesh(", "paint_nodes(face_sets.span);")


def check_composition_fallback(rna, multi, ccg):
    strength = rna.split("static void rna_MultiresSculptLayer_strength_set(", 1)[1].split(
        "/* LAYER_VISIBLE_INCREMENTAL_V1", 1)[0]
    fallback = strength.split("if (local_ok)", 1)[1].split(
        'if (rna_multires_visible_trace_enabled())', 1)[0]
    require_order(fallback, "layer->strength = old_value;",
                  "if (!multires_force_sculpt_rebuild(ob))",
                  "rna_multires_layer_report_fallback_refusal(*ob, *layer);",
                  "return;", "layer->strength = value;",
                  "rna_multires_layer_recording_finish(*ob);", "ID_RECALC_GEOMETRY")
    refusal = fallback.split("if (!multires_force_sculpt_rebuild(ob))", 1)[1].split(
        "layer->strength = value;", 1)[0]
    assert "DEG_id_tag_update" not in refusal
    assert "rna_multires_layer_recording_finish" not in refusal
    visible = rna.split("static bool rna_MultiresSculptLayer_visible_refresh(", 1)[1].split(
        "/* Property updates also run", 1)[0]
    require_order(visible, "set_visible(*layer, old_value);",
                  "if (!multires_force_sculpt_rebuild(ob))",
                  "rna_multires_layer_report_fallback_refusal(*ob, *layer);",
                  "return false;", "set_visible(*layer, value);",
                  "rna_multires_layer_recording_finish(*ob);", "ID_RECALC_GEOMETRY")
    refused = visible.split("if (!multires_force_sculpt_rebuild(ob))", 1)[1].split(
        "set_visible(*layer, value);", 1)[0]
    assert "DEG_id_tag_update" not in refused
    assert "rna_multires_layer_recording_finish" not in refused
    refresh = rna.split("static bool rna_multires_visible_fast_refresh(Object &ob,", 2)[2].split(
        "static void rna_MultiresSculptLayer_strength_animation_update", 1)[0]
    require_order(refresh, "&validated_payload_grids,", "true /* no writable master acquisition",
                  "Displacement *previous = subdiv->displacement_evaluator;",
                  "subdiv->displacement_evaluator = nullptr;",
                  "displacement_attach_from_multires(",
                  "if (!subdiv->displacement_evaluator)",
                  "subdiv->displacement_evaluator = previous;", "return false;",
                  "BKE_subdiv_ccg_evaluate_faces_existing(",
                  "if (!evaluated)", "displacement_free_prepared(subdiv->displacement_evaluator);",
                  "subdiv->displacement_evaluator = previous;", "return false;",
                  "displacement_free_prepared(previous);", "pbvh->tag_positions_changed(")
    direct = multi.split("bool bke::multires_layers::weight_direct_delta(", 1)[1].split(
        "bool bke::multires_layers::visible_direct_delta(", 1)[0]
    require_order(direct, "const bool require_readonly_context", "readonly_weight = require_readonly_context ||",
                  "readonly_weight ?", "multires_reshape_context_create_from_ccg_evaluation(",
                  "multires_reshape_context_create_from_subdiv(")
    assert "return false;" not in direct.split("pos[i]+=", 1)[1]
    evaluate = ccg.split("bool BKE_subdiv_ccg_evaluate_faces_existing(", 1)[1].split(
        "\n}", 1)[0]
    published = evaluate.split("BKE_subdiv_ccg_invalidate_sculpt_publication(subdiv_ccg);", 1)[1].split(
        "#else", 1)[0]
    assert "return false;" not in published, "Local CCG refusal must precede publication"


def check_regional_publication_coverage(layers, rna):
    shape = layers.split("bool shape_key_fast_update(", 1)[1]
    require_order(shape, "const OffsetIndices publication_faces",
                  "face <= previous_face", "support.dirty_grids[grid_cursor] != grid",
                  "grid_cursor != support.dirty_grids.size()",
                  "BKE_subdiv_ccg_region_grid_footprint(",
                  "const IndexMask changed_nodes", "if (changed_nodes.is_empty())",
                  "BitVector<> covered_grids", "if (!valid_nodes)",
                  "if (!covered_grids[grid])", "const double cage_start",
                  "displacement_attach_from_multires(", "bke::subdiv::Subdiv candidate{};",
                  "BKE_subdiv_ccg_evaluate_faces_existing(", "if (!eval_ok)",
                  "return false;", "pbvh->tag_positions_changed(changed_nodes)")
    assert "return false;" not in shape.split("const double ccg_ms =", 1)[1].split(
        "return true;", 1)[0], "No recoverable refusal after regional coordinates publish"
    refresh = rna.split("static bool rna_multires_visible_fast_refresh(Object &ob,", 2)[2].split(
        "static void rna_MultiresSculptLayer_strength_animation_update", 1)[0]
    require_order(refresh, "const IndexMask face_mask", "BKE_subdiv_ccg_region_grid_footprint(",
                  "for (const int grid : payload_grids)", "if (!write_grids.contains(grid))",
                  "const IndexMask changed_nodes", "if (changed_nodes.is_empty())",
                  "const bool sparse_coverage", "Set<int> covered_sparse",
                  "BitVector<> covered_grids", "if (write_grids.contains(grid))",
                  "if (sparse_coverage)", "if (!covered_sparse.add(grid))",
                  "if (covered_grids[grid])", "if (!valid_nodes)",
                  "for (const int grid : write_grids)",
                  "if (sparse_coverage ? !covered_sparse.contains(grid) : !covered_grids[grid])",
                  "weight_direct_delta(", "BKE_subdiv_ccg_evaluate_faces_existing(")


def check_shape_evaluator_preparation(layers, ccg, rna_key):
    shape = layers.split("bool shape_key_fast_update(", 1)[1]
    require_order(shape, "multires_publication_recovery_required(object)",
                  "ss.expand_cache != nullptr", "ID_REAL_USERS(&mesh->id) != 1",
                  "ss.multires_modifier != mmd", "bke::subdiv::topology_matches_mesh(",
                  "std::isfinite(control[axis])", "BKE_subdiv_ccg_can_evaluate_faces_existing(",
                  "previous_displacement = subdiv->displacement_evaluator",
                  "previous_evaluator = subdiv->evaluator",
                  "subdiv->displacement_evaluator = nullptr;",
                  "displacement_attach_from_multires(", "eval_init_displacement(subdiv)",
                  "bke::subdiv::Subdiv candidate{};",
                  "candidate.topology_refiner = subdiv->topology_refiner;",
                  "eval_begin_from_mesh(", "&candidate, mesh,",
                  "subdiv->evaluator = candidate.evaluator;",
                  "BKE_subdiv_ccg_evaluate_faces_existing(", "if (!eval_ok)",
                  "return false;", "published = true;")
    assert "setCoarsePositions(" not in shape.split("[SHAPEKEY_LOCAL]", 1)[0]
    cleanup = shape.split("bool published = false;", 1)[1].split("const double attach_start", 1)[0]
    require_order(cleanup, "if (published)", "displacement_free_prepared(previous_displacement)",
                  "displacement_free_prepared(subdiv->displacement_evaluator)",
                  "subdiv->displacement_evaluator = previous_displacement;",
                  "if (published)", "subdiv->shape_key_spare_evaluator = previous_evaluator;",
                  "delete previous_evaluator;", "delete subdiv->evaluator;",
                  "subdiv->evaluator = previous_evaluator;")
    region = ccg.split("bool BKE_subdiv_ccg_evaluate_faces_existing(", 1)[1]
    require_order(region, "BKE_subdiv_ccg_can_evaluate_faces_existing(",
                  "BKE_subdiv_ccg_invalidate_sculpt_publication(")
    key_update = rna_key.split("bool rna_shape_key_control_transaction(", 1)[1].split(
        "static void rna_ShapeKey_value_update(", 1)[0]
    require_order(key_update, "Object *single_user = nullptr;", "single_user = &ob;",
                  "if (sculpt_owner != nullptr || !ob.runtime)", "return false;", "sculpt_owner = &ob;",
                  "const bool allow_local", "const bool early_global",
                  "multires_try_set_shape_key_value(", "*sculpt_owner, *key, *key_block, target, allow_local && !early_global",
                  "key_block->curval = target;",
                  "if (outcome == Outcome::Refused)", "return false;", "key_block->slidermin = minimum;",
                  "rna_Key_update_data(")


def check_layer_sampling_membership(rna):
    strength = rna.split("static void rna_MultiresSculptLayer_strength_set(", 1)[1].split(
        "/* LAYER_VISIBLE_INCREMENTAL_V1", 1)[0]
    require_order(strength, "std::abs(old_value) >= 1e-6f", "std::abs(value) >= 1e-6f",
                  "(new_sampled ? value : 0.0f)", "(old_sampled ? old_value : 0.0f)",
                  "effective_delta,old_sampled != new_sampled")
    refresh = rna.split("static bool rna_multires_visible_fast_refresh(Object &ob,", 2)[2].split(
        "static void rna_MultiresSculptLayer_strength_animation_update", 1)[0]
    require_order(refresh, "direct_weight_delta == 0.0f && !force_evaluator_rebind",
                  "return !force_evaluator_rebind;", "const bool direct_ok = !force_evaluator_rebind &&",
                  "weight_direct_delta(", "displacement_attach_from_multires(",
                  "eval_init_displacement(subdiv);", "BKE_subdiv_ccg_evaluate_faces_existing(")
    assert refresh.count("return !force_evaluator_rebind;") == 3
    visible = rna.split("static bool rna_MultiresSculptLayer_visible_refresh(", 1)[1].split(
        "/* Property updates also run", 1)[0]
    require_order(visible, "std::abs(layer->strength) >= 1e-6f",
                  "sampled ? (value ? layer->strength : -layer->strength) : 0.0f;",
                  "sampled && old_value != value")


class Contract(unittest.TestCase):
    def setUp(self):
        self.ed = (ROOT / "editors/object/object_modifier.cc").read_text()
        self.obj = (ROOT / "blenkernel/intern/object.cc").read_text()
        self.rna = (ROOT / "makesrna/intern/rna_modifier.cc").read_text()
        self.sculpt = (ROOT / "editors/sculpt_paint/mesh/sculpt_ops.cc").read_text()
        self.extract = (ROOT / "editors/sculpt_paint/mesh/sculpt_mask_extract.cc").read_text()
        self.multi = (ROOT / "blenkernel/intern/multires.cc").read_text()
        self.disp = (ROOT / "blenkernel/intern/subdiv_displacement_multires.cc").read_text()
        self.layers = (ROOT / "blenkernel/intern/multires_sculpt_layers.cc").read_text()
        self.paint = (ROOT / "editors/sculpt_paint/mesh/paint_test.cc").read_text()

    def test_v04_color_batch_epochs(self):
        src = (ROOT / "editors/sculpt_paint/mesh/sculpt_polypaint_v04.hh").read_text()
        check_v04_color_publication(src)

    def test_v04_color_rejects_missing_or_early_epoch(self):
        src = (ROOT / "editors/sculpt_paint/mesh/sculpt_polypaint_v04.hh").read_text()
        hook = "mesh.runtime->multires_master_writes.before_color_write();"
        cases = [
            src.replace(hook, "", 1),
            src.replace("if(!cage&&!staged.empty())" + hook, ""),
            src.replace("if(!cage&&!staged.empty())" + hook, hook),
            src.replace(hook, "", 1).replace("const double undo_start=", hook + "\n  const double undo_start=", 1),
            src.replace("for(auto &entry:staged){", "for(auto &entry:staged){" + hook, 1),
        ]
        for index, case in enumerate(cases):
            with self.subTest(case=index), self.assertRaises((AssertionError, ValueError)):
                check_v04_color_publication(case)

    def test_retained_faceset_batch_epochs(self):
        src = (ROOT / "editors/sculpt_paint/mesh/sculpt_face_set.cc").read_text()
        check_retained_faceset_publication(src)

    def test_retained_faceset_rejects_missing_epoch(self):
        src = (ROOT / "editors/sculpt_paint/mesh/sculpt_face_set.cc").read_text()
        hook = "mesh.runtime->multires_master_writes.before_face_set_write();"
        routes = (("hr_boundary_edit_v17(", "rc10_grow_shrink("),
                  ("rc10_grow_shrink(", "static void edit_grow_shrink("),
                  ("l0_boundary_edit_v17(", "static wmOperatorStatus edit_op_exec("))
        for begin, end in routes:
            start = src.index("static wmOperatorStatus " + begin)
            stop = src.index(end, start + len("static wmOperatorStatus " + begin))
            cursor = start
            while (index := src.find(hook, cursor, stop)) != -1:
                case = src[:index] + src[index + len(hook):]
                with self.subTest(route=begin, offset=index), self.assertRaises((AssertionError, ValueError)):
                    check_retained_faceset_publication(case)
                cursor = index + len(hook)

    def test_faceset_brush_batch_epochs(self):
        src = (ROOT / "editors/sculpt_paint/mesh/brushes/draw_face_sets.cc").read_text()
        check_faceset_brush_publication(src)

    def test_faceset_brush_rejects_missing_or_worker_epoch(self):
        src = (ROOT / "editors/sculpt_paint/mesh/brushes/draw_face_sets.cc").read_text()
        hook = "id_cast<Mesh *>(object.data)->runtime->multires_master_writes.before_face_set_write();"
        parts = src.split(hook)
        self.assertEqual(len(parts), 3)
        cases = [
            parts[0] + hook.join(parts[1:]),
            hook.join(parts[:2]) + parts[2],
            src.replace(hook, "", 1).replace("MeshLocalData &tls = all_tls.local();",
                                             hook + " MeshLocalData &tls = all_tls.local();", 1),
        ]
        for index, case in enumerate(cases):
            with self.subTest(case=index), self.assertRaises((AssertionError, ValueError)):
                check_faceset_brush_publication(case)

    def test_composition_fallback(self):
        ccg = (ROOT / "blenkernel/intern/subdiv_ccg.cc").read_text()
        check_composition_fallback(self.rna, self.multi, ccg)

    def test_composition_fallback_negative_cases(self):
        ccg = (ROOT / "blenkernel/intern/subdiv_ccg.cc").read_text()
        cases = [
            (self.rna.replace("layer->strength = old_value;", "", 1), self.multi, ccg),
            (self.rna.replace("if (!multires_force_sculpt_rebuild(ob)) {",
                              "if (multires_force_sculpt_rebuild(ob)) {", 1), self.multi, ccg),
            (self.rna.replace("bke::multires_layers::set_visible(*layer, old_value);", ""), self.multi, ccg),
            (self.rna.replace("displacement_free_prepared(subdiv->displacement_evaluator);", ""), self.multi, ccg),
            (self.rna, self.multi.replace("readonly_weight = require_readonly_context ||",
                                        "readonly_weight ="), ccg),
            (self.rna, self.multi, ccg.replace(
                "BKE_subdiv_ccg_invalidate_sculpt_publication(subdiv_ccg);",
                "BKE_subdiv_ccg_invalidate_sculpt_publication(subdiv_ccg); return false;")),
        ]
        for index, case in enumerate(cases):
            with self.subTest(case=index), self.assertRaises((AssertionError, IndexError)):
                check_composition_fallback(*case)

    def test_regional_publication_coverage(self):
        check_regional_publication_coverage(self.layers, self.rna)

    def test_regional_publication_rejects_missing_coverage(self):
        cases = [
            (self.layers.replace("support.dirty_grids[grid_cursor] != grid", "false"), self.rna),
            (self.layers.replace("if (!covered_grids[grid])", "if (false)"), self.rna),
            (self.layers.replace("const double ccg_ms =", "if (true) { return false; }\n  const double ccg_ms =").replace(
                "const double pbvh_start = BLI_time_now_seconds();",
                "const double pbvh_start = BLI_time_now_seconds();\n  return false;"), self.rna),
            (self.layers, self.rna.replace("BKE_subdiv_ccg_region_grid_footprint(", "unchecked(")),
            (self.layers, self.rna.replace("if (!write_grids.contains(grid))", "if (false)")),
            (self.layers, self.rna.replace("if (covered_grids[grid])", "if (false)")),
            (self.layers, self.rna.replace("for (const int grid : write_grids)", "for (const int grid : payload_grids)")),
        ]
        for index, case in enumerate(cases):
            with self.subTest(case=index), self.assertRaises((AssertionError, IndexError)):
                check_regional_publication_coverage(*case)

    def test_shape_evaluator_preparation(self):
        ccg = (ROOT / "blenkernel/intern/subdiv_ccg.cc").read_text()
        key = (ROOT / "makesrna/intern/rna_key.cc").read_text()
        check_shape_evaluator_preparation(self.layers, ccg, key)

    def test_shape_evaluator_preparation_negative_cases(self):
        ccg = (ROOT / "blenkernel/intern/subdiv_ccg.cc").read_text()
        key = (ROOT / "makesrna/intern/rna_key.cc").read_text()
        cases = [
            (self.layers.replace("BKE_subdiv_ccg_can_evaluate_faces_existing(", "unchecked("), ccg, key),
            (self.layers.replace("subdiv->evaluator = previous_evaluator;", ""), ccg, key),
            (self.layers.replace("&candidate, mesh,", "subdiv, mesh,"), ccg, key),
            (self.layers.replace("bke::subdiv::topology_matches_mesh(", "unchecked("), ccg, key),
            (self.layers.replace("bke::subdiv::Subdiv candidate{};",
                                 "setCoarsePositions(); bke::subdiv::Subdiv candidate{};"), ccg, key),
            (self.layers, ccg.replace("if (!BKE_subdiv_ccg_can_evaluate_faces_existing(", "if (!unchecked("), key),
            (self.layers, ccg, key.replace("if (sculpt_owner != nullptr || !ob.runtime)", "if (false)")),
        ]
        for index, case in enumerate(cases):
            with self.subTest(case=index), self.assertRaises((AssertionError, IndexError)):
                check_shape_evaluator_preparation(*case)

    def test_layer_sampling_membership(self):
        check_layer_sampling_membership(self.rna)

    def test_layer_sampling_membership_negative_cases(self):
        cases = [
            self.rna.replace("effective_delta,old_sampled != new_sampled", "value-old_value,false"),
            self.rna.replace("const bool direct_ok = !force_evaluator_rebind &&",
                             "const bool direct_ok ="),
            self.rna.replace("bke::subdiv::eval_init_displacement(subdiv);", ""),
            self.rna.replace("sampled && old_value != value", "false"),
            self.rna.replace("return !force_evaluator_rebind;", "return true;", 1),
        ]
        for index, case in enumerate(cases):
            with self.subTest(case=index), self.assertRaises((AssertionError, IndexError)):
                check_layer_sampling_membership(case)

    def test_source(self):
        check_remove(self.ed)
        check_cache(self.obj)
        check_optional_eviction(self.obj)
        check_borrows(self.multi, self.disp)

    def test_visibility_level_and_fixture(self):
        check_visibility_and_level(self.rna, self.multi, self.layers, self.paint)

    def test_visibility_refusal_cannot_tag(self):
        rna = self.rna.replace("/* Refusal leaves the old composition", 
                               "DEG_id_tag_update(ptr->owner_id, ID_RECALC_GEOMETRY); /* Refusal leaves the old composition")
        with self.assertRaises(AssertionError):
            check_visibility_and_level(rna, self.multi, self.layers, self.paint)

    def test_level_refuses_before_mask_write(self):
        multi = self.multi.replace("if (!multires_force_sculpt_rebuild_impl(&object))",
            "multires_mask_sync_to_base(*mesh); if (!multires_force_sculpt_rebuild_impl(&object))")
        # Reject an added early write even if the later ordered sequence remains.
        body = multi.split("bool multires_try_set_sculpt_level(", 1)[1].split(
            "bool multires_force_external_reload(", 1)[0]
        self.assertLess(body.index("multires_mask_sync_to_base"),
                        body.index("if (!multires_force_sculpt_rebuild_impl("))
        with self.assertRaises(AssertionError):
            check_visibility_and_level(self.rna, multi, self.layers, self.paint)

    def test_clean_layer_operations_require_admission(self):
        helper = self.sculpt.split("static bool sculpt_multires_layer_commit_if_pending(", 1)[1].split(
            "struct SculptLayerVisibilityState", 1)[0]
        require_order(helper, "return sculpt_multires_layer_commit(ob, op)")
        assert "return true;" not in helper and "ccg->dirty" not in helper
        setter = self.rna.split("static void rna_MultiresSculptLayer_strength_set(", 1)[1].split(
            "/* LAYER_VISIBLE_INCREMENTAL_V1", 1)[0]
        require_order(setter, "const bool prepared = bke::multires_layers::commit(*ob)",
                      "if (!prepared)", "layer->strength=value;")
        delete = self.sculpt.split("static wmOperatorStatus sculpt_multires_layer_delete_exec(", 1)[1].split(
            "static void SCULPT_OT_multires_layer_delete(", 1)[0]
        require_order(delete, "if (mode == DeleteMode::FullRebuild && !multires_force_sculpt_rebuild(ob))",
                      "return OPERATOR_CANCELLED;", "bke::multires_layers::remove(*mmd, *layer)")

    def test_master_mask_write_epoch(self):
        flush = self.multi.split("static bool multires_flush_mask_updates_impl(", 1)[1].split(
            "bool multires_flush_mask_updates(", 1)[0]
        require_order(flush, "if (reject_after_preflight)", "return false;", "if (writer && !writer->enter())",
                      "before_grid_mask_write()", "CustomData_get_layer_for_write(")
        sync = self.multi.split("bool multires_mask_sync_from_base(", 1)[1].split(
            "bool multires_mask_fill_base(", 1)[0]
        require_order(sync, "if (!changed) { return true; }", "before_grid_mask_write()",
                      "CustomData_get_layer_for_write(")

    def test_layer_weight_refusal(self):
        check_layer_weight_refusal(self.rna)

    def test_layer_weight_refuses_rebuild_after_commit_failure(self):
        with self.assertRaises(AssertionError):
            check_layer_weight_refusal(self.rna.replace(
                "if (!prepared) {", "if (!prepared) { multires_force_sculpt_rebuild(ob);", 1))

    def test_layer_weight_refuses_implicit_geometry_invalidation(self):
        with self.assertRaises(AssertionError):
            check_layer_weight_refusal(self.rna.replace(
                "PROP_FORCE_GEOMETRY_EVAL | PROP_NO_DEG_UPDATE", "PROP_FORCE_GEOMETRY_EVAL"))


    def test_external_path(self):
        check_external_path(self.multi, self.rna)

    def test_external_rejects_unconditional_eval_tag(self):
        with self.assertRaises(AssertionError):
            check_external_path(self.multi, self.rna.replace(
                "/* The setter tags geometry only after the external path change is admitted. */",
                'RNA_def_property_update(prop, 0, "rna_Modifier_update");'))

    def test_external_rejects_unchecked_replacement_file(self):
        with self.assertRaises(AssertionError):
            check_external_path(self.multi.replace(
                "if (!CustomData_external_path_has_layers(", "if (CustomData_external_path_has_layers("),
                self.rna)

    def test_external_rejects_early_path_mutation(self):
        write = "STRNCPY(mesh->corner_data.external->filepath, filepath);"
        with self.assertRaises(AssertionError):
            check_external_path(self.multi.replace(write, "").replace(
                "  if (!BLI_thread_is_main() || !object || !filepath",
                f"  {write}\n  if (!BLI_thread_is_main() || !object || !filepath"), self.rna)

    def test_mode_exit(self):
        check_mode_exit(self.sculpt)

    def test_extract_exit(self):
        check_extract_exit(self.extract)

    def test_extract_rejects_ignored_mode_exit(self):
        with self.assertRaises(AssertionError):
            check_extract_exit(self.extract.replace(
                "if (!ed::sculpt_paint::object_sculpt_mode_exit(C, depsgraph))",
                "ed::sculpt_paint::object_sculpt_mode_exit(C, depsgraph);"))

    def test_mode_exit_rejects_missing_filter_guard(self):
        with self.assertRaises(AssertionError):
            check_mode_exit(self.sculpt.replace(
                "ss->subdiv_ccg && (ss->cache || ss->filter_cache || ss->expand_cache)",
                "ss->subdiv_ccg && (ss->cache || ss->expand_cache)"))

    def test_layer_copy_rejects_name_only(self):
        with self.assertRaises(AssertionError):
            check_cache(self.obj.replace("md_eval.persistent_uid == md.persistent_uid",
                                         "STREQ(md_eval.name, md.name)"))

    def test_missing_shared_scan(self):
        with self.assertRaises(AssertionError):
            check_remove(self.ed.replace("owner->data != ob->data", "false"))

    def test_ignored_reshape(self):
        with self.assertRaises(AssertionError):
            check_cache(self.obj.replace("if (!multiresModifier_reshapeFromCCG(", "if (multiresModifier_reshapeFromCCG("))

    def test_unchecked_eviction(self):
        with self.assertRaises(AssertionError):
            check_optional_eviction(self.obj.replace(
                "if (!object_update_from_subsurf_ccg(ob))", "object_update_from_subsurf_ccg(ob);"))

    def test_bound_shared_owner(self):
        with self.assertRaises(AssertionError):
            check_remove(self.ed.replace("ss->subdiv_ccg ||", ""))

    def test_missing_external_rebind(self):
        with self.assertRaises(AssertionError):
            check_borrows(self.multi, self.disp.replace("data.mdisps = static_cast<const MDisps *>", "/* missing */"))

    def test_stale_modifier(self):
        with self.assertRaises(AssertionError):
            check_borrows(self.multi + " == &ss.multires_modifier->modifier", self.disp)

if __name__ == "__main__":
    unittest.main()
