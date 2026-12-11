"""STABLE01-A3: lexical inventory, not runtime reachability or release approval."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
# Literal getenv calls; macro aliases, dynamic names and indirect readers are
# intentionally not claimed as covered. Record occurrences, not guessed defaults.
GET = re.compile(r'\b(?:BLI_getenv|(?:std::)?getenv)\s*\(\s*"([A-Z][A-Z0-9_]+)"')
PREFIXES = ("BLENDER_", "BSE_", "T153", "T13_", "T15_", "T12_", "T09_", "AUDIT17_")
SUFFIXES = {".cc", ".hh", ".h", ".c", ".cpp", ".cxx", ".hpp"}
M = "source/blender/blenkernel/intern/multires.cc"
C = "source/blender/blenkernel/intern/subdiv_ccg.cc"
S = "source/blender/editors/sculpt_paint/mesh/sculpt_ops.cc"
D = "source/blender/draw/intern/draw_pbvh.cc"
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
    "BLENDER_MULTIRES_CCG_TOPOLOGY_CACHE_S02": (C, "off", "candidate", "topology and evaluator binding"),
    "BLENDER_SUBDIV_LIMIT_CACHE_S08": (C, "off", "candidate", "batch path and additional cache eligibility"),
    "BLENDER_SUBDIV_NORMAL_ROWS_S06": (C, "off", "candidate", "grid size and native parity"),
    "BLENDER_SUBDIV_NORMAL_GRAIN_S08": (C, "off", "candidate", "scratch budget per worker"),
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
                method="literal single-line getenv census; manual baseline classifications, not proof of current semantics",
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
                     'auto c = getenv("PATH");\n', encoding="utf-8")
        r = scan(root)
        assert r["count"] == 2 and r["reviewed"] == 1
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
