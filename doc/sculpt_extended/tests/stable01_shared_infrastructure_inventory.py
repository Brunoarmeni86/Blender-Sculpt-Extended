"""STABLE01: reviewed source callsite census, not runtime authorization."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
K = "source/blender/blenkernel/intern/"
S = "source/blender/editors/sculpt_paint/mesh/"
D = "source/blender/draw/intern/"
# Explicitly reviewed anchors at S02l; distinguish call sites and includes.
# A missing anchor is a review blocker, not evidence that a feature vanished.
ANCHORS = {
    "owner_identity": (K+"multires.cc", "ss.multires_owner.observe(", "call"),
    "layer_write_observation": (K+"multires.cc", "multires_master_writes.before_layer_payload_write()", "call"),
    "mask_preflight": (K+"multires.cc", "multires_mask_preflight::validate(", "call"),
    "mask_fine_delta": (K+"multires.cc", "multires_journal::apply_fine_mask_delta(", "call"),
    "mask_undo": (S+"sculpt_undo.cc", "multires_journal::resample_mask_undo_original(", "call"),
    "color_write": (S+"sculpt_paint_color.cc", "multires_master_writes.before_color_write()", "call"),
    "color_prepared": (S+"sculpt_paint_color.cc", "multires_polypaint_cpu::PreparedPaintPlan prepared_plan", "declaration"),
    "face_set_write": (S+"sculpt_face_set.cc", "multires_master_writes.before_face_set_write()", "call"),
    "face_set_visibility": (S+"sculpt_face_set.cc", '#include "BKE_sculpt_facesets_visibility_rc2.hh"', "include"),
    "color_undo": (S+"sculpt_undo.cc", "multires_master_writes.before_color_write()", "call"),
    "face_set_undo": (S+"sculpt_undo.cc", "multires_master_writes.before_face_set_write()", "call"),
    "seam_shadow": (K+"subdiv_ccg.cc", "multires_journal::sparse_prewrite_shadow_enabled()", "call"),
    "frame_shared": (K+"multires.cc", "multires_layers::anchored_displacement_candidate_dual(", "call"),
    "shape_key_transaction": (K+"multires.cc", '#include "BKE_shape_key_value_transaction.hh"', "include"),
    "polypaint_l0_draw": (D+"draw_pbvh.cc", "multires_polypaint_l0_v04d::restrict_grid(", "call"),
    "xperf_draw_provider": (D+"draw_pbvh.cc", '#include "BKE_multires_xperf_normal_provider.hh"', "include"),
}
# Existing components that still need explicit lifecycle/caller review.
PENDING = (
    "BKE_multires_mutation_batch.hh",
    "BKE_multires_sparse_write_coordinator.hh",
    "BKE_multires_local_publication_receipt.hh",
    "BKE_multires_region_transaction.hh",
    "BKE_multires_multichannel_recovery_stage.hh",
    "BKE_multires_immutable_page_store.hh",
    "BKE_multires_categorical_recovery_image.hh",
    "BKE_multires_recovery_observation_bridge.hh",
    "BKE_multires_xperf_normal_cache.hh",
)

def scan(root, anchors=ANCHORS):
    files = {}
    rows = {}
    missing = []
    for name, (path, token, kind) in anchors.items():
        if path not in files:
            p = root / path
            files[path] = p.read_text(encoding="utf-8").splitlines() if p.is_file() else []
        hits = [i for i,line in enumerate(files[path],1)
                if token in line and not line.lstrip().startswith(("//","*","/*"))]
        rows[name] = dict(path=path, token=token, evidence_kind=kind, lines=hits,
                          status="SOURCE_ANCHOR_PRESENT" if hits else "REVIEW_REQUIRED",
                          runtime_certified=False)
        if not hits:
            missing.append(name)
    return dict(authority=0, production_authority=False, anchors=rows, missing=missing,
                pending_lifecycle_review=list(PENDING),
                method="reviewed literal source anchors only; no runtime reachability, lease, default or coverage proof")

def self_test():
    with tempfile.TemporaryDirectory() as tmp:
        root=Path(tmp)
        (root/"a.cc").write_text("f();\n// g();\n", encoding="utf-8")
        data=scan(root,{"a":("a.cc","f()","call"),"b":("a.cc","g()","call")})
        assert data["anchors"]["a"]["lines"] == [1]
        assert data["missing"] == ["b"] and not data["production_authority"]
    print("STABLE01 SHARED INFRASTRUCTURE SELFTEST PASS")

if __name__ == "__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--self-test", action="store_true")
    p.add_argument("--out", type=Path)
    args=p.parse_args()
    if args.self_test:
        self_test()
    if args.out:
        report=scan(ROOT)
        report["source_head"]=subprocess.check_output(
            ["git","-C",str(ROOT),"rev-parse","HEAD"],text=True).strip()
        args.out.parent.mkdir(parents=True,exist_ok=True)
        args.out.write_text(json.dumps(report,indent=2)+"\n",encoding="utf-8")
        if report["missing"]:
            raise SystemExit("Missing reviewed anchors: "+str(report["missing"]))
        print("STABLE01 shared anchors:",len(report["anchors"]),"authority=0")
    if not args.self_test and not args.out:
        p.error("--self-test or --out required")
