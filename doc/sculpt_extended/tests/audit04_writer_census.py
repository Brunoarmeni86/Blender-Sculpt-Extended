#!/usr/bin/env python3
"""AUDIT04D candidate inventory. Not an AST proof; no authority or auto approval.

Uses git-tracked sources at the checked-out revision. Candidate locations and
line-context hashes are deterministic. Includes declarations, read-only aliases,
and false positives on purpose. The report is a review queue, not a proof of
completeness. Unknown indirect writes and generated/GPU paths still need review.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import unittest

SOURCE_EXT={".c",".cc",".cpp",".cxx",".h",".hh",".hpp",".cu",".cuh",".glsl",".metal",".py"}
RULES={
    "publication_boundary": r"\b(?:multires_flush_sculpt_updates|multires_force_sculpt_rebuild|push_multires_mesh_begin|push_multires_mesh_end|displacement_attach_from_multires|BKE_subdiv_ccg_evaluate_existing)\s*\(",
    "storage_replacement_boundary":r"\b(?:BKE_mesh_assign_object|push_multires_mesh_begin|push_multires_mesh_end|multiresModifier_base_apply|multiresModifier_rebuild_subdiv|multires_subdivide_create_tangent_displacement_linear_grids)\s*\(",
    "editor_flush_caller":r"\bED_editors_flush_edits(?:_for_object)?(?:_ex|_checked)?\s*\(",
    "common_writer":r"\b(?:apply_translations|restore_position_grids|write_simulation_grids_positions|average_grid_element|element_accumulator_copy|sparse_capture_grid_locked)\s*\(",
    "persistent_storage":r"\b(?:CD_MDISPS|MDisps|multiresModifier_reshape\w*|weight_direct_delta|sculpt_region_publication)\b",
    "mutable_access":r"\b(?:MutableSpan\s*<\s*float3\s*>|positions_for_write|vert_positions_for_write|positions\.as_mutable_span|positions\.data\s*\(|positions\.copy_from|positions\.reinitialize|positions\.resize)(?!\w)",
    "direct_assignment":r"\b(?:positions|ccg_positions|grid_positions|current|pos)\s*\[[^\]\n]+\]\s*(?:\+=|-=|\*=|/=|=(?!=))",
    "transfer_candidate":r"\b(?:memcpy|memmove|copy_v3_v3|add_v3_v3|std::swap|copy_from|readback|download|GPU_storagebuf_read)\b",
    "retained_faceset_storage": r"\b(?:sculpt_face_set_grids(?:_num)?|sculpt_face_set_level|faceset_(?:ensure_from_mesh|resample_up|clear|grid_ensure_dense))\b",
    "retained_polypaint_storage": r"\b(?:sculpt_color_(?:grids|attributes?)|polypaint_(?:attribute_(?:activate|remove|rename)|attributes_clear|fill_grid_from_base))\b",
    "persistent_channel_attribute": r'"\.(?:sculpt_face_set|sculpt_mask|hide_poly|hide_vert)"|\b(?:CD_GRID_PAINT_MASK|CD_PAINT_MASK)\b',
    "customdata_lifetime_boundary": r"\b(?:CustomData_external_(?:read|reload|write|remove)|BKE_object_(?:try_)?free_derived_caches|BKE_sculptsession_free_pbvh)\s*\(",
    "undo_memfile_boundary": r"\b(?:BLO_read_from_memfile|BLO_write_file_mem|BKE_undosys_step_push_with_type|BKE_undosys_step_(?:undo|redo))\s*\(",
    "native_master_write_attempt": r"\bmultires_master_writes\.before_\w+_write\s*\(",
    "correction_payload_candidate": r"\b(?:axis_stage(?:_num)?|residual_stage(?:_num)?|axis_stage_valid|residual_stage_valid|axis_stage_clear|residual_stage_clear|SparseOwnedExchange|exchange_unchecked)\b",
    "native_page_slot_candidate": r"\b(?:disps|axis_stage|residual_stage|sculpt_corner_ids|base_deltas)\s*(?:\[[^\]\n]+\])?\s*(?:=(?!=)|\+=|-=)|\bMEM_(?:delete|dupallocN|freeN)\s*\([^;\n]*(?:disps|axis_stage|residual_stage|sculpt_corner_ids|base_deltas)",
    "immutable_lease_candidate": r"\b(?:ImmutablePageStore|SparseWriteCoordinator|BorrowedLifetime|displacement_reader_generation_rc2|displacement_observe_multires_readers_rc2)\b",
    "ccg_reference":r"\b(?:SubdivCCG|subdiv_ccg|sculpt_sparse_prewrite|sculpt_dirty_position_grids)\b",
    "shape_key_scalar_write":r"\b(?:curval|slidermin|slidermax|shapenr)\s*(?:\+=|-=|\*=|/=|=(?!=))",
    "shape_key_composition_writer":r"\b(?:BKE_keyblock_copy_settings|rna_ShapeKey_\w+_set|rna_shape_key_control_transaction|multires_try_set_shape_key_value|BKE_animsys_write_to_original_rna_path|BKE_object_shapekey_(?:insert|remove)\w*)\s*\(",
    "view_lifetime_writer":r"\b(?:multires_bind_ccg_view|multires_retire_sculpt_view_after_flush|multires_ccg_view_valid|BKE_sculptsession_free_pbvh|object_discard_derived_caches|pbvh_ensure|sculpt_lifetime_witness\.retire)\s*\(|\b(?:subdiv_ccg|pbvh|shape_key_spare_evaluator)\s*(?:\.reset\s*\(|=(?!=))",
    "evaluator_buffer_writer":r"\b(?:setCoarsePositions|setVertexData|setFaceVaryingData|updateVertexData|updateFaceVaryingData|BindCpuBuffer|getSrcBuffer|getFVarSrcBuffer|getSrcVertexDataBuffer|displacement_matches_shape_key_binding|displacement_free_prepared)\s*\(",
    "pbvh_partition_writer":r"\b(?:prim_indices_|nodes_|grid_to_node_)\s*(?:\.\w+\s*\(|=(?!=)|\[[^\]\n]+\]\s*=(?!=))",
}
PATTERNS={k:re.compile(v) for k,v in RULES.items()}
ALWAYS_INCLUDE={
    "publication_boundary", "persistent_storage", "editor_flush_caller",
    "storage_replacement_boundary", "retained_faceset_storage",
    "retained_polypaint_storage", "persistent_channel_attribute",
    "customdata_lifetime_boundary", "undo_memfile_boundary", "native_master_write_attempt",
    "correction_payload_candidate", "native_page_slot_candidate", "immutable_lease_candidate",
    "shape_key_scalar_write", "shape_key_composition_writer", "view_lifetime_writer",
    "evaluator_buffer_writer", "pbvh_partition_writer",
}
DIRECT_CALL=re.compile(r"^\s*(?:multires_flush_sculpt_updates|multires_force_sculpt_rebuild|push_multires_mesh_begin)\s*\(")

def git(root,*args):
    return subprocess.check_output(["git","-C",str(root),*args])

def candidates(path,source):
    lines=source.splitlines()
    result=[]
    file_ccg=bool(PATTERNS["ccg_reference"].search(source))
    scoped=("sculpt_paint/" in path or "multires" in path or "subdiv_ccg" in path)
    for i,line in enumerate(lines):
        tags=[k for k,p in PATTERNS.items() if p.search(line)]
        if not tags:
            continue
        # Always include boundary and persistent candidates even outside
        # sculpt/CCG directories. Keep broad write/alias candidates in CCG
        # and sculpt files; not every unrelated vertex writer in Blender.
        if not (file_ccg or scoped or ALWAYS_INCLUDE.intersection(tags)):
            continue
        if tags==["transfer_candidate"] and not (file_ccg or scoped):
            continue
        context="\n".join(lines[max(0,i-2):i+3])
        result.append(dict(path=path,line=i+1,categories=tags,
            context=context,context_sha256=hashlib.sha256(context.encode()).hexdigest(),
            review="UNREVIEWED",
            unchecked_boundary_candidate=bool(DIRECT_CALL.search(line))))
    return result

def scan(root):
    head=git(root,"rev-parse","HEAD").decode().strip()
    if git(root,"status","--porcelain","--untracked-files=no").strip():
        raise ValueError("Tracked source is dirty; census must identify a committed revision")
    paths=git(root,"ls-files","-z","source/blender","intern/opensubdiv").decode().split("\0")
    result=[]; scanned=0; errors=[]
    for path in sorted(filter(None,paths)):
        if Path(path).suffix not in SOURCE_EXT:
            continue
        try:
            source=(root/path).read_text(encoding="utf-8")
        except (OSError,UnicodeError) as exc:
            errors.append(dict(path=path,error=str(exc)))
            continue
        scanned+=1
        result.extend(candidates(path,source))
    counts={tag:sum(tag in row["categories"] for row in result) for tag in RULES}
    unchecked=[r for r in result if r["unchecked_boundary_candidate"]]
    return dict(schema=1,source_head=head,authority=False,
        result="REVIEW_REQUIRED" if not errors else "INCOMPLETE_READ",
        scanned_files=scanned,read_errors=errors,counts=counts,
        unchecked_boundary_candidates=unchecked,candidates=result,
        limitations=["Textual candidates only, not a call graph or alias analysis",
                     "No approval of unlisted or generated writers",
                     "Unchecked candidates may be void or already guarded by surrounding logic"])

class Tests(unittest.TestCase):
    def test_external_boundary(self):
        rows=candidates("source/blender/editors/object/object_modifier.cc",
            "if (!multires_force_sculpt_rebuild(ob)) {\n return false;\n}\nmultires_force_sculpt_rebuild(ob);")
        self.assertEqual(len(rows),2)
        self.assertFalse(rows[0]["unchecked_boundary_candidate"])
        self.assertTrue(rows[1]["unchecked_boundary_candidate"])
    def test_alias_and_assignment(self):
        rows=candidates("source/blender/blenkernel/intern/example.cc",
            "SubdivCCG &ccg = x;\nMutableSpan<float3> positions = ccg.positions;\npositions[i] += delta;")
        self.assertEqual(len(rows),3)
        self.assertIn("direct_assignment",rows[2]["categories"])
        self.assertIn("mutable_access",rows[1]["categories"])
        self.assertEqual(rows[1]["context_sha256"],candidates("source/blender/blenkernel/intern/example.cc",
            "SubdivCCG &ccg = x;\nMutableSpan<float3> positions = ccg.positions;\npositions[i] += delta;")[1]["context_sha256"])
    def test_audit10_master_routes_outside_sculpt(self):
        path = "source/blender/elsewhere.cc"
        examples = (
            ("faceset_grid_ensure_dense(mmd, corner);", "retained_faceset_storage"),
            ("polypaint_attribute_rename(mmd, a, b);", "retained_polypaint_storage"),
            ('attrs.remove(".sculpt_face_set");', "persistent_channel_attribute"),
            ("CustomData_external_reload(data, id, mask, n);", "customdata_lifetime_boundary"),
            ("BLO_read_from_memfile(context);", "undo_memfile_boundary"),
            ("mesh.runtime->multires_master_writes.before_color_write();",
             "native_master_write_attempt"),
        )
        for source, category in examples:
            with self.subTest(category=category):
                rows = candidates(path, source)
                self.assertEqual(len(rows), 1)
                self.assertIn(category, rows[0]["categories"])
                self.assertEqual(rows[0]["review"], "UNREVIEWED")

    def test_audit11_writer_candidates(self):
        for source, category in (
            ("key_block->curval = target;", "shape_key_scalar_write"),
            ("BKE_animsys_write_to_original_rna_path(path, value);", "shape_key_composition_writer"),
            ("ss->pbvh.reset();", "view_lifetime_writer"),
            ("buffer->BindCpuBuffer();", "evaluator_buffer_writer"),
            ("node.prim_indices_ = indices;", "pbvh_partition_writer"),
        ):
            with self.subTest(category=category):
                rows=candidates("intern/opensubdiv/fixture.cc", source)
                self.assertEqual(len(rows), 1)
                self.assertIn(category, rows[0]["categories"])
                self.assertEqual(rows[0]["review"], "UNREVIEWED")

    def test_d4d8_ownership_candidates(self):
        for source, category in (
            ("layer.axis_stage = nullptr;", "correction_payload_candidate"),
            ("MEM_delete(layer.disps);", "native_page_slot_candidate"),
            ("owner.residual_stage = replacement;", "native_page_slot_candidate"),
            ("SparseOwnedExchange<Grid,Release> exchange;", "correction_payload_candidate"),
            ("ImmutablePageStore store(scope);", "immutable_lease_candidate"),
        ):
            with self.subTest(category=category):
                rows=candidates("source/blender/elsewhere.cc",source)
                self.assertEqual(len(rows),1)
                self.assertIn(category,rows[0]["categories"])
                self.assertEqual(rows[0]["review"],"UNREVIEWED")

    def test_persistent_and_unrelated(self):
        self.assertTrue(candidates("source/blender/editors/other.cc","MDisps *data = ptr;"))
        self.assertFalse(candidates("source/blender/editors/other.cc","positions[i] += delta;"))

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root",type=Path,default=Path.cwd())
    p.add_argument("--output",type=Path)
    p.add_argument("--self-test",action="store_true")
    args=p.parse_args()
    if args.self_test:
        return 0 if unittest.TextTestRunner(verbosity=2).run(
            unittest.defaultTestLoader.loadTestsFromTestCase(Tests)).wasSuccessful() else 1
    if not args.output:
        p.error("--output required")
    result=scan(args.root.resolve())
    args.output.write_text(json.dumps(result,indent=2,ensure_ascii=False)+"\n",encoding="utf-8")
    print(json.dumps({k:v for k,v in result.items() if k not in
                     ("candidates","unchecked_boundary_candidates")},indent=2))
    print("UNCHECKED_BOUNDARY_CANDIDATES",len(result["unchecked_boundary_candidates"]))
    for row in result["unchecked_boundary_candidates"]:
        print("BOUNDARY_REVIEW",row["path"],row["line"],row["context_sha256"][:12])
    for row in result["candidates"]:
        if "editor_flush_caller" in row["categories"]:
            print("EDITOR_FLUSH_REVIEW",row["path"],row["line"],row["context_sha256"][:12])
        if "storage_replacement_boundary" in row["categories"]:
            print("STORAGE_REPLACEMENT_REVIEW",row["path"],row["line"],row["context_sha256"][:12])
    return 0 if not result["read_errors"] else 1

if __name__=="__main__":
    raise SystemExit(main())
