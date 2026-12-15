"""STABLE01-A3: lexical inventory, not runtime reachability or release approval."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
# Literal getenv calls and reviewed subdivision flag wrappers. Other macro
# aliases, dynamic names and indirect readers are not claimed as covered.
GET = re.compile(r'\b(?:BLI_getenv|(?:std::)?getenv|multires_subdivide_flag_v01|subdivide_flag_v03)\s*\(\s*"([A-Z][A-Z0-9_]+)"')
PREFIXES = ("BLENDER_", "BSE_", "T153", "T13_", "T15_", "T12_", "T09_", "AUDIT17_")
SUFFIXES = {".cc", ".hh", ".h", ".c", ".cpp", ".cxx", ".hpp"}
M = "source/blender/blenkernel/intern/multires.cc"
C = "source/blender/blenkernel/intern/subdiv_ccg.cc"
S = "source/blender/editors/sculpt_paint/mesh/sculpt_ops.cc"
D = "source/blender/draw/intern/draw_pbvh.cc"
R = "source/blender/blenkernel/intern/multires_reshape.cc"
H = "source/blender/blenkernel/intern/multires_reshape_smooth.cc"
L = "source/blender/blenkernel/intern/multires_sculpt_layers.cc"
P = "source/blender/blenkernel/intern/pbvh.cc"
MOD = "source/blender/modifiers/intern/MOD_multires.cc"
U = "source/blender/editors/sculpt_paint/mesh/sculpt_undo.cc"
# Explicitly reviewed policy at the A3 source baseline. Default describes the
# flag, not whether the path is eligible for a particular operation.
REVIEW = {
    "BLENDER_SCULPT_LOCAL_COMMIT": (M, "on", "guarded", "AUDIT04 still routes normal layer publication globally"),
    "BLENDER_SCULPT_EXACT_GRID_JOURNAL": (M, "on", "guarded", "exact journal availability and coverage"),
    "BLENDER_SCULPT_EXACT_SAMPLE_JOURNAL": (M, "on", "guarded", "exact sample journal availability and coverage"),
    "BLENDER_SCULPT_DENSE_SAMPLE_BYPASS": (M, "on", "guarded", "density threshold and protection"),
    "BLENDER_SCULPT_COMPACT_COMMIT_STAGING": (M, "on", "guarded", "locked exact sample journal; meaningful saving"),
    "BLENDER_SCULPT_PARALLEL_PUBLISH": (M, "on", "guarded", "publication eligibility; staging validated"),
    "BLENDER_SCULPT_COMMIT_KEEP_CCG": (S, "on", "guarded", "surface unchanged or certified local publication; modifier restrictions"),
    "BLENDER_SCULPT_COMMIT_DEFER_SYNC": (S, "on", "guarded", "no pending coordinates or admitted KEEP_CCG"),
    "BLENDER_SCULPT_FAST_TANGENT_SOLVE": (M, "off", "candidate", "numerical parity"),
    "BLENDER_SCULPT_COMMIT_FRAME_CACHE": (M, "off", "candidate", "frame binding and memory budget"),
    "BLENDER_SCULPT_COMMIT_BATCHED_FRAME_BUILD": (M, "conditional", "candidate", "requires frame cache"),
    "BLENDER_SCULPT_COMMIT_PROGRESSIVE_CACHE": (M, "off", "candidate", "requires frame cache"),
    "BLENDER_SCULPT_COMMIT_WORK_PARALLEL": (M, "off", "candidate", "work partition and arithmetic parity"),
    "BLENDER_MULTIRES_LAYER_STAGED_PUBLISH_PERF02": (M, "off", "blocked", "legacy control, original owner, equal level, coverage; no promotion yet"),
    "BLENDER_MULTIRES_LAYER_LEGACY_CONTROL_AUDIT04": (M, "off", "test_control", "explicit bypass for legacy A/B only"),
    "BLENDER_MULTIRES_LAYER_REJECT_STAGE_PERF02": (M, "off", "fault_injection", "never release configuration"),
    "BLENDER_MULTIRES_LAYER_KEEP_IMPLICIT_ZERO_PERF06": (M, "guarded", "candidate", "ordinary exact-level positive-strength implicit page retention; C02 native review"),
    "BLENDER_MULTIRES_CCG_FULL_BATCH": (C, "off", "candidate", "face route; not automatic"),
    "BLENDER_MULTIRES_CCG_TILED_BATCH_S04": (C, "off", "candidate", "tiled route; explicit selector"),
    "BLENDER_MULTIRES_CCG_AUTO_BATCH_S05": (C, "off", "candidate", "only if neither forced route selected"),
    "BLENDER_MULTIRES_CCG_TOPOLOGY_CACHE_S02": (MOD, "guarded", "operational_candidate", "unset pair enables ordinary CPU Sculpt descriptor only; explicit pair both 1; corrected/render excluded"),
    "BLENDER_OPENSUBDIV_PREPARED_ASSETS_S02": (MOD, "guarded", "operational_candidate", "paired topology control; separate numeric/displacement binding"),
    "BLENDER_SUBDIV_LIMIT_CACHE_S08": (C, "off", "candidate", "batch path and additional cache eligibility"),
    "BLENDER_SUBDIV_NORMAL_ROWS_S06": (C, "guarded", "operational_candidate", "ordinary Sculpt CCG and grid size"),
    "BLENDER_SUBDIV_NORMAL_GRAIN_S08": (C, "guarded", "operational_candidate", "ordinary Sculpt CCG, bounded scratch per worker"),
    "BLENDER_MULTIRES_XPERF_WORD_CLEAR": (M, "guarded", "operational_candidate", "successful publication, extent and dirty checks"),
    "BLENDER_MULTIRES_PBVH_REUSE_FACE_BOUNDS_S300": (P, "guarded", "operational_candidate", "16 MiB face metadata budget; fallback"),
    "BLENDER_SCULPT_LAYER_SUPPORT_CACHE": (L, "on", "guarded", "existing payload index admission"),
    "BLENDER_SHAPEKEY_REUSE_PREPARED": (L, "on", "guarded", "spare evaluator eligibility and identity"),
    "BLENDER_SCULPT_LAYER_UNDO_CCG": (U, "on", "guarded", "stroke authority policy; separate native lifecycle verification"),
    "BLENDER_SCULPT_COMMIT_SKIP_COMPOSE": (M, "guarded", "operational_candidate", "ordinary equal-level, no corrected storage or live displacement by default"),
    "BLENDER_SCULPT_COMMIT_SCRATCH_NO_SNAPSHOT": (R, "guarded", "operational_candidate", "same level, eligible scratch and fallback"),
    "BLENDER_SCULPT_COMMIT_DIRECT_ASSIGN": (R, "guarded", "operational_candidate", "disposable scratch, preserved mask, ready displacements"),
    "BLENDER_SCULPT_COMMIT_DIRECT_TANGENT": (R, "guarded", "operational_candidate", "same scratch prerequisites as direct assignment"),
    "BLENDER_SCULPT_COMMIT_RETAIN_EXACT_PAGES": (M, "guarded", "operational_candidate", "ordinary sparse scope and full exact comparison; not dirty-footprint inference"),
    "BLENDER_SCULPT_SUBDIVIDE_COMPACT": (R, "off", "candidate", "sequential staging; required for regional unit-layer route"),
    "BLENDER_SCULPT_SUBDIVIDE_PARALLEL_V01": (R, "off", "candidate", "independent grid work; no concurrent full-layer solve"),
    "BLENDER_SCULPT_SUBDIVIDE_WORKERS_V01": (R, "conditional", "candidate", "4 default when parallel enabled; 1..8; bounded scratch"),
    "BLENDER_SCULPT_SUBDIVIDE_COARSE_REUSE_V02": (R, "off", "candidate", "same transaction immutable coarse geometry"),
    "BLENDER_SCULPT_SUBDIVIDE_MOVE_SCRATCH_V02": (R, "off", "candidate", "detached original grid transfer"),
    "BLENDER_SCULPT_SUBDIVIDE_MASK_SCRATCH_V04": (R, "off", "candidate", "discard unit-layer mask copy only; preserve base mask"),
    "BLENDER_SCULPT_SUBDIVIDE_PREPARE_PARALLEL_V04": (R, "off", "candidate", "parallel grid preparation plus parallel selector"),
    "BLENDER_SCULPT_SUBDIVIDE_TOPOLOGY_V03": (H, "off", "candidate", "transaction-local topology and numeric evaluator reuse"),
    "BLENDER_SCULPT_SUBDIVIDE_BASE_PHASE_V03": (H, "off", "candidate", "no original snapshots; budget; excluded by COMBINED_V05"),
    "BLENDER_SCULPT_SUBDIVIDE_BASE_CACHE_MB_V03": (H, "conditional", "candidate", "256 MiB default; 0..4096; only eligible base phase"),
    "BLENDER_SCULPT_SUBDIVIDE_REGIONAL_V03": (R, "off", "candidate", "one-level adaptive Catmull-Clark; complete support; dense fallback above 60 percent"),
    "BLENDER_SCULPT_SUBDIVIDE_COMBINED_V05": (H, "off", "candidate", "topology reuse; excludes base detail cache; ZERO_V01 for combined inactive staging"),
    "BLENDER_SCULPT_SUBDIVIDE_ZERO_V01": (R, "off", "candidate", "prune exact zero only; signed-zero parity review"),
    "BLENDER_SCULPT_SUBDIVIDE_COMPACT_EMPTY_EXPERIMENT": (R, "off", "experimental", "separate empty-layer numeric parity gate"),
    "BLENDER_SCULPT_EMPTY_LAYER_SUBDIVIDE": (R, "off", "candidate", "legacy empty-layer skipping only; not Compact selector"),
    "BLENDER_SUBDIV_PROFILE_LOG": (R, "off", "diagnostic", "phase timing output, not optimization"),
    "BLENDER_SCULPT_SUBDIVIDE_PROFILE": (R, "off", "diagnostic", "detailed exercise receipts, not release profile"),
    "BLENDER_MULTIRES_LAYER_F18_COMPARE": (M, "off", "diagnostic", "CHECK-only detached verification"),
    "BLENDER_MULTIRES_LAYER_F22_GLOBAL_PROTECTION": (M, "off", "diagnostic", "bounded protected fallback evidence"),
    "BLENDER_MULTIRES_LAYER_F22_SHADOW_NORMALS": (M, "off", "diagnostic", "bounded CCG history, no consumer output"),
    "BLENDER_MULTIRES_XPERF_DRAW_BORROWED_VERIFY": (D, "off", "experimental", "full dense verification, not lifetime authority"),
    "BLENDER_MULTIRES_XPERF_DRAW_HYBRID_VERIFY": (D, "off", "experimental", "full dense verification"),
}
def scan(root):
    flags = {}
    for p in sorted((root / "source/blender").rglob("*")):
        if p.suffix not in SUFFIXES or not p.is_file():
            continue
        rel = p.relative_to(root).as_posix()
        for i, line in enumerate(p.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            for m in GET.finditer(line):
                name = m[1]
                if name.startswith(PREFIXES):
                    flags.setdefault(name, []).append(dict(path=rel, line=i, expression=line.strip()))
    result = {}
    missing = []
    for name in sorted(set(flags) | set(REVIEW)):
        occurrences = flags.get(name, [])
        row = dict(occurrences=occurrences, status="UNREVIEWED", default="UNKNOWN")
        if name in REVIEW:
            path, default, disposition, requirement = REVIEW[name]
            present = any(x["path"] == path for x in occurrences)
            row.update(status="REVIEWED_BASELINE" if present else "ANCHOR_MISSING",
                       default=default, disposition=disposition, requirement=requirement,
                       reviewed_path=path)
            if not present:
                missing.append(name)
        result[name] = row
    return dict(authority=0, production_authority=False,
                method="literal single-line getenv and reviewed subdivision wrappers; manual source classifications, not runtime proof",
                flags=result, count=len(flags), reviewed=len(REVIEW)-len(missing),
                unreviewed=sum(r["status"]=="UNREVIEWED" for r in result.values()),
                missing_review_anchors=missing)

def self_test():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        p = root / M
        p.parent.mkdir(parents=True)
        p.write_text('auto a = BLI_getenv("BLENDER_SCULPT_LOCAL_COMMIT");\n'
                     'auto b = std::getenv("BLENDER_UNKNOWN_TEST");\n'
                     'auto c = getenv("PATH");\n'
                     'auto d = multires_subdivide_flag_v01("BLENDER_SUBDIV_WRAPPER_TEST");\n', encoding="utf-8")
        r = scan(root)
        assert r["count"] == 3 and r["reviewed"] == 1
        assert r["flags"]["BLENDER_SUBDIV_WRAPPER_TEST"]["status"] == "UNREVIEWED"
        assert r["flags"]["BLENDER_UNKNOWN_TEST"]["default"] == "UNKNOWN"
        assert r["flags"]["BLENDER_SCULPT_LOCAL_COMMIT"]["default"] == "on"
        assert "BLENDER_SCULPT_COMMIT_KEEP_CCG" in r["missing_review_anchors"]
        assert not r["production_authority"]
    print("STABLE01 FLAG INVENTORY SELFTEST PASS")

if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--self-test", action="store_true")
    p.add_argument("--out", type=Path)
    args = p.parse_args()
    if args.self_test:
        self_test()
    if args.out:
        report = scan(ROOT)
        report["source_head"] = subprocess.check_output(
            ["git", "-C", str(ROOT), "rev-parse", "HEAD"], text=True).strip()
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps(report, indent=2)+"\n", encoding="utf-8")
        print("STABLE01 flags:", report["count"], "reviewed:", report["reviewed"],
              "unreviewed:", report["unreviewed"], "authority=0")
        if report["missing_review_anchors"]:
            raise SystemExit("Missing reviewed source anchors: " + str(report["missing_review_anchors"]))
    if not args.self_test and not args.out:
        p.error("--self-test or --out required")
