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
    "ccg_reference":r"\b(?:SubdivCCG|subdiv_ccg|sculpt_sparse_prewrite|sculpt_dirty_position_grids)\b",
}
PATTERNS={k:re.compile(v) for k,v in RULES.items()}
BOUNDARY=PATTERNS["publication_boundary"]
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
        if not (file_ccg or scoped or "publication_boundary" in tags or
                "persistent_storage" in tags or "editor_flush_caller" in tags or
                "storage_replacement_boundary" in tags):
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
    paths=git(root,"ls-files","-z","source/blender").decode().split("\0")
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
