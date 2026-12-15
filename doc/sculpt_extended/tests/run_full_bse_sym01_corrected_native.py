# SPDX-License-Identifier: GPL-2.0-or-later
"""Run the bounded corrected symmetry rehearsal on a native installed Blender.

This campaign covers bounded corrected fixture publication, terminal MemFile Undo/Redo,
logical persistence, late history refusal and quarantine; no production certification.
All outputs are in a fresh directory, never overwrite the input installation.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import sys

from full_bse_sym01_process import run_native
from run_full_bse_sym01_native import build_hash_matches

SEED = "[BSE_SYM01_SEED] result=SEEDED active_pages=40 other_pages=1 axis=1 low=1 level=3 scope=FILE_LOAD"
SPARSE_SEED = SEED.replace("active_pages=40", "active_pages=1")
SPARSE = re.compile(r"\[BSE_SYMMETRY_SPARSE_EXCHANGE\] result=RESTORED implicit=(\d+) null_restored=1 master_stores=([01]) authority=0")
RESTORE_BYTES = re.compile(r"\[BSE_SYMMETRY_RESTORE_BYTES\] result=EXACT bytes=(\d+) pages=(\d+) axis=(\d+) low=(\d+) original=([01]) authority=0")
PLAN = "[BSE_SYMMETRY_PRIVATE_PLAN] result=RESTORED exchanges=6 position_revisions=6 protected=5 stale_refused=1 verify_false=1 alloc_exception=1 master_stores=0 authority=0"
ORIGINAL_PLAN = "[BSE_SYMMETRY_ORIGINAL_PLAN] result=RESTORED exchanges=6 position_revisions=6 protected=5 stale_refused=1 verify_false=1 alloc_exception=1 master_stores=1 live_commit=0 authority=0"
MASTER = re.compile(r"\[BSE_SYMMETRY_MASTER_BYTES\] result=EXACT bytes=(\d+) original=([01]) authority=0")
VIEW = re.compile(r"\[BSE_SYMMETRY_VIEW_WITNESS\] result=UNCHANGED ccg=(\d+) partition=(\d+) owner=(\d+) view=(\d+) pending=0 authority=0")
REBUILD_SURFACE = re.compile(r"\[BSE_SYMMETRY_REBUILD_SURFACE\] samples=(\d+) positions=([0-9a-f]{16}) normals=([0-9a-f]{16}) original=([01]) authority=0")
PUBLICATION_PREPARED = "[BSE_SYMMETRY_PUBLICATION_PREPARED] master_stores=0 authority=0"
ORIGINAL_FORWARD = "[BSE_SYMMETRY_ORIGINAL_FORWARD] result=DETACHED_INSTALLED_DESCRIPTOR master_restored=1 authority=0"
PUBLICATION_PAYLOAD = "[BSE_SYMMETRY_PUBLICATION_PAYLOAD] result=EXACT baseline_distinct=1 authority=0"
REBUILD_PHASES = {"rebuild": "private", "original_rebuild": "original"}
PUBLICATION_FAULTS = {
    "publish": None,
    "publish_rollback": "VALIDATION",
    "publish_install_fault": "INSTALLED",
    "publish_rebuild_fault": "REBUILD",
    "publish_before_store": "BEFORE_STORE",
    "publish_high_fault": "HIGH",
    "publish_axis_fault": "AXIS",
    "publish_low_fault": "LOW",
    "publish_recovery": "RECOVERY",
    "publish_undo": None,
    "publish_undo_fault": None,
    "publish_reader_batch": "READER_BATCH",
}
PHASES = ("prepare", "private", "original", "refused", "pending", "rebuild",
          "original_rebuild", "support", "boundary", "sparse", "seam_low", "seam_high",
          *PUBLICATION_FAULTS)
PENDING = "[BSE_SYMMETRY_PENDING_CONTROL] result=REFUSED synthetic=1 master_stores=0 authority=0"
EPOCHS = re.compile(r"\[BSE_SYMMETRY_CHANNEL_EPOCHS\] result=UNCHANGED protected=(\d+) layer_revoked=([01]) original=([01]) authority=0")
LIFETIME = re.compile(r"\[BSE_SYMMETRY_CAPTURE_LIFETIME\] result=RETIRED captures=(\d+) distinct=(\d+) readers=(\d+) ccg=(\d+) authority=0")
PRIVATE = re.compile(r"\[BSE_SYMMETRY_PRIVATE_EXCHANGE\] result=RESTORED faults=3 pages=(\d+) forward_exact=1 reverse_exact=1 normals_exact=1 master_stores=0 authority=0")
ORIGINAL = re.compile(r"\[BSE_SYMMETRY_ORIGINAL_EXCHANGE\] result=RESTORED faults=3 pages=(\d+) forward_exact=1 reverse_exact=1 normals_exact=1 original_slots_restored=1 master_stores=1 live_commit=0 authority=0")
READER = re.compile(r"\[BSE_SYMMETRY_LIVE_READER\] result=UNCHANGED generation=(\d+) bindings=(\d+) overlap=(\d+) retired=0 master_stores=([01]) authority=0")
SUPPORT = re.compile(r"\[BSE_SYMMETRY_SUPPORT\] result=PLANNED materialized=(\d+) nonzero_high=(\d+) additional_high=(\d+) keys=(\d+) boundary=(\d+) master_stores=0 authority=0")
BOUNDARY = re.compile(r"\[BSE_SYMMETRY_BOUNDARY_CLOSURE\] result=BASELINE_EXACT seeds=(\d+) closure=(\d+) raw=(\d+) visits=(\d+) rounds=(\d+) master_stores=0 authority=0")

NUMERIC = re.compile(r"\[BSE_SYMMETRY_BOUNDARY_NUMERIC\] result=LOW_TRIAL_EXACT changed_raw=(\d+) changed_ccg=(\d+) writers=(\d+) equations=(\d+) shared=(\d+) protected=(\d+) terms=(\d+) master_stores=0 authority=0")
HIGH = re.compile(r"\[BSE_SYMMETRY_BOUNDARY_HIGH\] result=HIGH_FIRST_EXACT writers=(\d+) pages=(\d+) axis=(\d+) isolated=(\d+) max_high_delta=(\S+) max_low_delta=(\S+) master_stores=0 authority=0")

def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()

def validate_batch_sidecar(path):
    """T1539 D4 trace is diagnostic evidence, never a writer capability."""
    path = Path(path)
    if not path.is_file() or not 0 < path.stat().st_size <= 4 * 1024 * 1024:
        raise RuntimeError("missing, empty or oversized T1539 D4 sidecar")
    data = path.read_bytes()
    # Windows CRT text writes may use CRLF. All other fields are ASCII.
    text = data.decode("ascii")
    if not text.endswith("\n"):
        raise RuntimeError("truncated T1539 D4 sidecar")
    rows = text.splitlines()
    if len(rows) < 2 or rows[-1] != f"END,{len(rows)-1}":
        raise RuntimeError("missing, duplicate or wrong T1539 D4 footer")
    counts = {}
    refusals = 0
    for ordinal, row in enumerate(rows[:-1], 1):
        m = re.fullmatch(r"D4,([1-9][0-9]*),([A-Za-z0-9_]+),([01]),0", row)
        if not m or int(m[1]) != ordinal:
            raise RuntimeError("invalid or out-of-order T1539 D4 record")
        counts[m[2]] = counts.get(m[2], 0) + 1
        refusals += int(m[3])
    return {"records": len(rows)-1, "refusals": refusals, "phases": counts,
            "sha256": hashlib.sha256(data).hexdigest(),
            "writer_authority": False}


def validate_rebuild(phase, lines):
    route = REBUILD_PHASES[phase]
    forward = [x for x in lines if x.startswith("[BSE_SYMMETRY_ORIGINAL_FORWARD]")]
    if forward != ([ORIGINAL_FORWARD] * 2 if route == "original" else []):
        raise RuntimeError("wrong number or scope of original forward witnesses during rebuild")
    if any("BSE_SYMMETRY_ORIGINAL_RESTORE_FATAL" in x for x in lines):
        raise RuntimeError("fatal restore during rebuild")
    marks = ["[BSE_SYMMETRY_REBUILD] phase=" + p for p in ("BEGIN", "REENTERED", "END")]
    if lines.count(SEED) != 1 or any(lines.count(m) != 1 for m in marks):
        raise RuntimeError("missing or duplicate rebuild markers")
    begin, reentered, end = [lines.index(m) for m in marks]
    if not begin < reentered < end or lines.index(SEED) >= begin:
        raise RuntimeError("rebuild ordering")
    surface_prefix = "[BSE_SYMMETRY_REBUILD_SURFACE]"
    if sum(x.startswith(surface_prefix) for x in lines) != 2:
        raise RuntimeError("missing, duplicate or out-of-scope rebuilt surface witness")

    def exchange(segment):
        hits = [x for x in segment if x.startswith(surface_prefix)]
        if len(hits) != 1 or not (m := REBUILD_SURFACE.fullmatch(hits[0])):
            raise RuntimeError("invalid rebuilt surface witness")
        count, positions, normals, original = m.groups()
        if not 0 < int(count) <= 131072 or int(original) != int(route == "original"):
            raise RuntimeError("vacuous or wrong-scope rebuilt surface witness")
        evidence = validate(route, [x for x in segment if not x.startswith(surface_prefix)])
        return evidence, (int(count), positions, normals)

    first, first_surface = exchange(lines[:begin])
    second, second_surface = exchange([SEED] + lines[reentered+1:end])
    if first_surface != second_surface:
        raise RuntimeError("rebuilt CCG position or normal fingerprint changed")
    for key in ("generation", "ccg_generation", "pbvh_partition"):
        if first[key] == second[key]:
            raise RuntimeError("old view identity reused: " + key)
    if any(first[key] != second[key] for key in ("pages", "master_bytes", "restore_bytes")):
        raise RuntimeError("rebuild witness extent changed")
    old_ccg = f"[AUDIT12_CCG_LIFETIME] phase=RETIRE generation={first['ccg_generation']}"
    old_reader = (f"[BSE_SYMMETRY_READER_RETIRE] generation={first['generation']}"
                  " absent=1 complete=1 authority=0")
    interval = lines[begin+1:reentered]
    if interval.count(old_ccg) != 1 or interval.count(old_reader) != 1:
        raise RuntimeError("missing or duplicate old CCG/evaluator retirement before reentry")
    if interval.index(old_ccg) >= interval.index(old_reader):
        raise RuntimeError("reader retired outside expected CCG destruction order")
    return {"before": first, "after": second, "old_ccg_retired": True,
            "old_reader_retired": True, "pbvh_partition_changed": True,
            "route": route, "ccg_surface_fingerprint_equal": True,
            "ccg_samples": first_surface[0], "position_fingerprint": first_surface[1],
            "normal_fingerprint": first_surface[2], "publication_certified": False}

def validate(phase, lines):
    if phase not in REBUILD_PHASES:
        forward = [x for x in lines if x.startswith("[BSE_SYMMETRY_ORIGINAL_FORWARD]")]
        if forward != ([ORIGINAL_FORWARD] if phase == "original" else []):
            raise RuntimeError("missing, duplicate or wrong-scope installed descriptor witness")
        if phase == "original" and ORIGINAL_PLAN in lines and lines.index(ORIGINAL_FORWARD) >= lines.index(ORIGINAL_PLAN):
            raise RuntimeError("original forward witness must precede the paired plan")
    publication = [line for line in lines if line.startswith("[BSE_SYMMETRY_PUBLICATION_FIXTURE]")]
    payload = [line for line in lines if line.startswith("[BSE_SYMMETRY_PUBLICATION_PAYLOAD]")]
    expected_payload = [PUBLICATION_PAYLOAD] if phase in (
        "publish", "publish_rollback", "publish_recovery", "publish_undo", "publish_undo_fault") else []
    if payload != expected_payload:
        raise RuntimeError("missing, duplicate or wrong-scope publication payload witness")
    if phase in PUBLICATION_FAULTS:
        result = {
            "publish": "COMMITTED",
            "publish_before_store": "REFUSED_BEFORE_STORE",
            "publish_reader_batch": "READER_BATCH_REFUSED reopened=1 master_stores=0",
            "publish_rollback": "ROLLED_BACK validation_fault=1 install_fault=0 rebuild_fault=0",
            "publish_install_fault": "ROLLED_BACK validation_fault=0 install_fault=1 rebuild_fault=0",
            "publish_rebuild_fault": "ROLLED_BACK validation_fault=0 install_fault=0 rebuild_fault=1",
            "publish_high_fault": "GROUP_RESTORED group=1",
            "publish_axis_fault": "GROUP_RESTORED group=2",
            "publish_low_fault": "GROUP_RESTORED group=3",
            "publish_recovery": "QUARANTINED storage_restored=1 readers_retired=1 synthetic=1",
            "publish_undo": "COMMITTED",
            "publish_undo_fault": "ROLLED_BACK validation_fault=0 install_fault=0 rebuild_fault=0",
        }[phase]
        expected = f"[BSE_SYMMETRY_PUBLICATION_FIXTURE] result={result} authority=0"
        if (lines.count(SEED) != 1 or lines.count(PUBLICATION_PREPARED) != 1 or
                PLAN in lines or ORIGINAL_PLAN in lines or publication != [expected] or
                not lines.index(SEED) < lines.index(PUBLICATION_PREPARED) < lines.index(expected) or
                any("BSE_SYMMETRY_ORIGINAL_RESTORE_FATAL" in line for line in lines)):
            raise RuntimeError("invalid disposable publication evidence")
        if expected_payload and not lines.index(PUBLICATION_PREPARED) < lines.index(PUBLICATION_PAYLOAD) < lines.index(expected):
            raise RuntimeError("publication payload witness out of order")
        decisions = [x for x in lines if x.startswith("[BSE_SYMMETRY_UNDO_DECISION]")]
        modes = [x for x in lines if x.startswith("[BSE_SYMMETRY_UNDO_MODE]")]
        skip = "[BSE_SYMMETRY_UNDO] duplicate_wm_push_skipped=1"
        anchor = "[BSE_SYMMETRY_UNDO_DECISION] anchor=1 committed=1 late_matches=0 history_exact=0"
        if phase in ("publish_undo", "publish_undo_fault"):
            success = phase == "publish_undo"
            prefix = "[BSE_SYMMETRY_UNDO_DECISION] anchor=0 committed="
            anchor_count = 1 if success else 2
            if len(decisions) != anchor_count + 1 or decisions[:-1] != [anchor] * anchor_count:
                raise RuntimeError("incorrect terminal MemFile decision or anchor count")
            terminal = decisions[-1]
            # writefile.cc records the actual future_stage.match_count(), not
            # the number of injected failures. A positive count is mandatory;
            # exact old history and actual Redo remain independent checks.
            if success:
                valid_terminal = terminal == prefix + "1 late_matches=0 history_exact=0"
            else:
                valid_terminal = re.fullmatch(re.escape(prefix) +
                    r"0 late_matches=[1-9][0-9]* history_exact=1", terminal) is not None
            if not valid_terminal:
                raise RuntimeError("incorrect terminal MemFile decision or anchor count")
            if not lines.index(PUBLICATION_PAYLOAD) < lines.index(terminal) < lines.index(expected):
                raise RuntimeError("terminal Undo not inside verified publication")
            if len(modes) != (4 if success else 2) or any(
                    not re.fullmatch(r"\[BSE_SYMMETRY_UNDO_MODE\] direction=-?1 restored=1", x)
                    for x in modes):
                raise RuntimeError("missing exact native mode restoration receipts")
            if lines.count(skip) != int(success):
                raise RuntimeError("incorrect duplicate WM Undo suppression")
        elif decisions or modes or skip in lines:
            raise RuntimeError("Undo receipt outside its native fixture route")
        return {"fixture_result": result, "active_payload_exact": bool(expected_payload),
                "production_publication_certified": False}
    if publication or PUBLICATION_PREPARED in lines:
        raise RuntimeError("publication receipt outside the disposable publication route")
    if phase in REBUILD_PHASES:
        return validate_rebuild(phase, lines)
    if any(x.startswith("[BSE_SYMMETRY_REBUILD_SURFACE]") for x in lines):
        raise RuntimeError("unexpected rebuilt surface witness")
    def one(pattern):
        found = [m for line in lines if (m := pattern.fullmatch(line))]
        if len(found) != 1:
            raise RuntimeError("missing or duplicate receipt: " + pattern.pattern)
        return tuple(int(v) for v in found[0].groups())
    if phase == "prepare":
        return {}
    # Original and detached plans are mutually exclusive. No local
    # exchange-plan receipt may be present on a refused route.
    plan_lines = [line for line in lines if line.startswith(
        ("[BSE_SYMMETRY_PRIVATE_PLAN]", "[BSE_SYMMETRY_ORIGINAL_PLAN]"))]
    expected_plan = ([ORIGINAL_PLAN] if phase == "original" else
                     [PLAN] if phase in ("private", "support", "sparse") else [])
    if plan_lines != expected_plan:
        raise RuntimeError("missing, duplicate or wrong-scope exchange plan receipt")
    expected_seed = SPARSE_SEED if phase == "sparse" else SEED
    if lines.count(expected_seed) != 1:
        raise RuntimeError("fixture seed missing or duplicate")
    if any("BSE_SYMMETRY_ORIGINAL_RESTORE_FATAL" in x for x in lines):
        raise RuntimeError("fatal restore")
    if phase == "pending":
        if lines.count(PENDING) != 1 or not any("synthetic pending control refused" in x for x in lines):
            raise RuntimeError("missing synthetic pending refusal")
        if any(p.fullmatch(x) for x in lines for p in (PRIVATE, ORIGINAL, READER, RESTORE_BYTES, LIFETIME, EPOCHS, VIEW, MASTER)):
            raise RuntimeError("unexpected admitted exchange on pending control")
        return {"expected_refusal": True, "synthetic_pending": True}
    if PENDING in lines:
        raise RuntimeError("unexpected pending control")
    if phase == "refused":
        if any(p.fullmatch(x) for x in lines for p in (PRIVATE, ORIGINAL, READER, RESTORE_BYTES, LIFETIME, EPOCHS, VIEW, MASTER)):
            raise RuntimeError("unexpected admitted exchange on refused control")
        if not any("native diagnostic gate required" in x for x in lines):
            raise RuntimeError("wrong refusal reason")
        return {"expected_refusal": True}
    support_receipt = {}
    if phase in ("support", "boundary", "seam_low", "seam_high"):
        materialized, nonzero, additional, keys, boundary = one(SUPPORT)
        if materialized != 40 or nonzero < 2 or additional < 1 or keys < 6:
            raise RuntimeError("vacuous expanded High footprint")
        support_receipt = {"nonzero_high": nonzero, "additional_high": additional,
                           "keys": keys, "boundary": boundary}
        if phase in ("boundary", "seam_low", "seam_high"):
            seeds, closure, raw, visits, rounds = one(BOUNDARY)
            if boundary < 1 or seeds != boundary or closure < seeds or raw < 1 or visits < 1 or not 1 <= rounds <= 8:
                raise RuntimeError("incomplete boundary closure")
            if any(p.fullmatch(x) for x in lines for p in (PRIVATE, ORIGINAL, READER, RESTORE_BYTES, LIFETIME, EPOCHS, VIEW, MASTER)):
                raise RuntimeError("boundary solver must remain refused")
            if not any("shared boundary solver required" in x for x in lines):
                raise RuntimeError("wrong boundary refusal reason")
            evidence = dict(support_receipt, closure=closure, raw=raw, visits=visits, rounds=rounds)
            if phase in ("seam_low", "seam_high"):
                changed_raw, changed_ccg, writers, equations, shared, protected, terms = one(NUMERIC)
                if not (1 <= changed_raw <= 128 and changed_ccg > 0 and
                        1 <= writers <= 128 and equations > 0 and shared > 0 and
                        protected > 0 and 0 <= terms <= 512):
                    raise RuntimeError("vacuous numeric seam witness")
                evidence.update(changed_raw=changed_raw, changed_ccg=changed_ccg,
                                writers=writers, equations=equations, shared=shared,
                                protected=protected, terms=terms)
            high = [m for line in lines if (m := HIGH.fullmatch(line))]
            if phase == "seam_high":
                if len(high) != 1:
                    raise RuntimeError("missing or duplicate High-first receipt")
                hw, hp, axis, isolated = map(int, high[0].groups()[:4])
                high_delta, low_delta = map(float, high[0].groups()[4:])
                if not (1 <= hp <= hw <= evidence["writers"] and axis == 1 and
                        isolated == 1 and math.isfinite(high_delta) and math.isfinite(low_delta) and
                        0 <= low_delta <= high_delta and high_delta > 0):
                    raise RuntimeError("invalid High-first receipt")
                evidence.update(high_writers=hw, high_pages=hp, axis=axis, isolated=isolated,
                                max_high_delta=high_delta, max_low_delta=low_delta)
            elif high:
                raise RuntimeError("unexpected High-first receipt")
            if phase == "boundary" and any(NUMERIC.fullmatch(line) for line in lines):
                raise RuntimeError("unexpected numeric receipt")
            return evidence
        if boundary:
            raise RuntimeError("unexpected boundary in interior support fixture")
    pattern = ORIGINAL if phase == "original" else PRIVATE
    (pages,) = one(pattern)
    generation, bindings, overlap, stores = one(READER)
    if pages < 1 or generation < 1 or bindings < 1 or stores != int(phase == "original"):
        raise RuntimeError("vacuous or wrong-scope receipt")
    if phase == "original" and (bindings != 1 or overlap):
        raise RuntimeError("original reader overlap")
    if any((PRIVATE if phase == "original" else ORIGINAL).fullmatch(x) for x in lines):
        raise RuntimeError("mixed exchange routes")
    byte_count, snapshot_pages, axis_count, low_count, original = one(RESTORE_BYTES)
    if not (0 < byte_count <= 32 * 1024 * 1024 and snapshot_pages == pages and
            axis_count == 1 and low_count == 1 and original == int(phase == "original")):
        raise RuntimeError("invalid independent rollback byte witness")
    captures, distinct, retired_readers, retired_ccg = one(LIFETIME)
    if (captures, distinct, retired_readers, retired_ccg) != (4, 8, 4, 4):
        raise RuntimeError("invalid private capture lifetime witness")
    protected, revoked, epoch_original = one(EPOCHS)
    if (protected, revoked, epoch_original) != (7, int(phase == "original"), int(phase == "original")):
        raise RuntimeError("invalid multichannel revocation witness")
    ccg, partition, owner, view = one(VIEW)
    if min(ccg, partition, owner, view) < 1:
        raise RuntimeError("invalid view identity witness")
    support_receipt.update(ccg_generation=ccg, pbvh_partition=partition,
                           owner_epoch=owner, owner_view=view)
    master_bytes, master_original = one(MASTER)
    if not (0 < master_bytes <= 32 * 1024 * 1024 and master_original == int(phase == "original")):
        raise RuntimeError("invalid original master byte witness")
    support_receipt["master_bytes"] = master_bytes
    support_receipt["protected_epochs"] = protected
    support_receipt["retired_captures"] = captures
    support_receipt["restore_bytes"] = byte_count
    if phase == "original":
        support_receipt["forward_oracle"] = "detached_installed_descriptor_after_restore"
    if phase == "sparse":
        implicit, sparse_stores = one(SPARSE)
        if implicit < 1 or implicit > pages or sparse_stores:
            raise RuntimeError("vacuous or wrong-scope sparse receipt")
        support_receipt["implicit_pages"] = implicit
    return dict(support_receipt, pages=pages, generation=generation, bindings=bindings,
                overlap=overlap, master_stores=stores)

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--blender", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--timeout", type=int, default=300)
    parser.add_argument("--expected-binary")
    parser.add_argument("--expected-build-hash", help="full source commit SHA")
    parser.add_argument("--history-only", action="store_true",
                        help="diagnostic prepare + two corrected Undo phases, no qualification")
    parser.add_argument("--surface-stage", choices=("TRACE","POST_FULL"),
                        help="NATIVE03 bounded A/B diagnostic; never full qualification")
    args = parser.parse_args()
    if args.surface_stage and not (args.expected_binary and args.expected_build_hash):
        parser.error("surface-stage requires both binary and source pins")
    if args.expected_build_hash and not build_hash_matches(args.expected_build_hash,args.expected_build_hash):
        parser.error("expected build hash must be a full lowercase Git SHA")
    blender = args.blender.resolve(strict=True)
    root = args.out.resolve()
    root.mkdir(parents=True, exist_ok=False)
    worker = Path(__file__).with_name("full_bse_sym01_corrected_native.py")
    removed = sorted(k for k in os.environ if k.upper().startswith(
        ("BLENDER_MULTIRES_", "BLENDER_SCULPT_", "T1539_", "BSE_", "BLENDER_LAYER_")))
    clean = {k:v for k,v in os.environ.items() if k not in removed}
    report = {"result": "INCOMPLETE", "scope": "BOUNDED_CORRECTED_REHEARSAL",
              "blender": str(blender), "blender_sha256": digest(blender), "phases": {},
              "expected_build_hash": args.expected_build_hash,
              "full_symmetry_certified": False, "publication_certified": False,
              "undo_certified": False, "removed_environment_keys": removed,
              "runner_sha256": digest(__file__), "worker_sha256": digest(worker)}
    (root / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    if args.expected_binary and report["blender_sha256"] != args.expected_binary.lower():
        raise RuntimeError("binary hash mismatch")
    prepared_hash = None
    selected_phases = ("prepare", "publish_undo", "publish_undo_fault") if args.history_only else PHASES
    report["history_only"] = args.history_only
    report["surface_stage"] = args.surface_stage
    report["planned_phases"] = list(selected_phases)
    for phase in selected_phases:
        env = dict(clean, BSE_SYM01_ROOT=str(root), BSE_SYM01_PHASE=phase,
                   BLENDER_SCULPT_SYMMETRY_REFERENCE_V01="1")
        cfg = root / ("config_" + phase)
        tmp = root / ("temp_" + phase)
        cfg.mkdir()
        tmp.mkdir()
        env.update(BLENDER_USER_CONFIG=str(cfg), TEMP=str(tmp), TMP=str(tmp), TMPDIR=str(tmp))
        command = [str(blender), "--background", "--factory-startup", "--disable-autoexec"]
        if args.history_only:
            command += ["--log", "undo,undo.*", "--log-level", "debug"]
        if args.surface_stage:
            env["BSE_SYM01_N03_SURFACE_STAGE"] = args.surface_stage
        sidecar = None
        if phase != "prepare":
            command.append(str(root / "prepared.blend"))
            env.update(BSE_SYM01_CORRECTED_SEED="1", T1539_AUDIT11_FIXTURE="1",
                       BSE_RC2_CORRECTED_EVAL="1", BLENDER_MULTIRES_READER_CENSUS_RC2="1",
                       BLENDER_MULTIRES_LIFETIME_PROBE_T1539="1",
                       BLENDER_MULTIRES_MASTER_GENERATIONS_T1539="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_PREFLIGHT="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_RESPONSE="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_ISOLATE="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_TARGET="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_SOLVE_LOW="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_SOLVE_HIGH="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_WHOLE="1",
                       BLENDER_MULTIRES_SYMMETRY_CORRECTION_EXCHANGE=(
                           "ORIGINAL_RESTORE" if phase in ("original", "original_rebuild") else "1"))
            if phase in PUBLICATION_FAULTS:
                env["BLENDER_MULTIRES_SYMMETRY_CORRECTION_EXCHANGE"] = "ORIGINAL_PUBLISH"
                fault = PUBLICATION_FAULTS[phase]
                if fault is not None:
                    env["BLENDER_MULTIRES_SYMMETRY_PUBLICATION_FAULT"] = fault
            if phase != "refused":
                env["BLENDER_MULTIRES_MUTATION_BATCH_PROBE_T1539"] = "1"
                sidecar = root / (phase + ".d4.csv")
                env["BLENDER_MULTIRES_MUTATION_BATCH_TRACE_T1539"] = str(sidecar)
            if phase in PUBLICATION_FAULTS and phase != "publish_recovery":
                env["BSE_SYM01_LOGICAL_SNAPSHOT"] = "1"
            if phase in ("publish_undo", "publish_undo_fault"):
                env["BSE_SYM01_UNDO_FIXTURE"] = "1"
                if phase == "publish_undo_fault":
                    env["BSE_SYM01_UNDO_LATE_FAULT"] = "1"
            if phase == "pending":
                env["BLENDER_MULTIRES_SYMMETRY_PENDING_PROBE"] = "1"
            if phase in REBUILD_PHASES:
                env["BLENDER_MULTIRES_SYMMETRY_REBUILD_PROBE"] = "1"
            if phase in ("support", "boundary", "seam_low", "seam_high"):
                env["BLENDER_MULTIRES_SYMMETRY_CORRECTION_SUPPORT"] = "1"
                env["BSE_SYM01_SUPPORT_EXTRA"] = "INTERIOR" if phase == "support" else "BOUNDARY"
                if phase in ("boundary", "seam_low", "seam_high"):
                    env["BLENDER_MULTIRES_SYMMETRY_BOUNDARY_CLOSURE"] = "1"
                if phase in ("seam_low", "seam_high"):
                    env["BLENDER_MULTIRES_SYMMETRY_BOUNDARY_NUMERIC"] = "1"
                if phase == "seam_high":
                    env["BLENDER_MULTIRES_SYMMETRY_BOUNDARY_HIGH"] = "1"
            if phase == "sparse":
                env["BSE_SYM01_SUPPORT_EXTRA"] = "SPARSE"
                env["BLENDER_MULTIRES_SYMMETRY_CORRECTION_SPARSE"] = "1"
        command += ["--python-exit-code", "1", "--python", str(worker)]
        row = report["phases"][phase] = {"result": "INCOMPLETE", "command": command}
        try:
            input_path = root / "prepared.blend"
            before = None
            before = digest(input_path) if phase != "prepare" else None
            if phase != "prepare" and before != prepared_hash:
                raise RuntimeError("prepared fixture differs from campaign anchor")
            with (root / (phase + ".log")).open("wb") as stream:
                exit_code = run_native(command, stream=stream, env=env, timeout=args.timeout,
                                       telemetry=row.setdefault("process", {}))
            row["returncode"] = exit_code
            native = json.loads((root / (phase + ".json")).read_text(encoding="utf-8"))
            row["native"] = native
            if native.get("phase") != phase or not native.get("build_hash"):
                raise RuntimeError("native receipt identity missing or mismatched")
            if args.expected_build_hash and not build_hash_matches(native["build_hash"],args.expected_build_hash):
                raise RuntimeError("native source revision mismatch")
            if exit_code or native["result"] != "PASS":
                raise RuntimeError("worker failed")
            lines = (root / (phase + ".log")).read_text(
                encoding="utf-8", errors="replace").splitlines()
            if any("T1539 D4 sidecar write failed" in line for line in lines):
                raise RuntimeError("T1539 D4 trace reported a write failure")
            if sidecar is not None:
                row["batch_sidecar"] = validate_batch_sidecar(sidecar)
            # Default qualification must demonstrate the same stage as the
            # verified POST_FULL experiment, not merely omit its environment.
            admission = "[BSE_SYM01_N03_ADMISSION] stage=" + (
                "RAW" if args.surface_stage == "TRACE" else "POST_FULL") + " surface_exact=1 authority=0"
            expected_admissions = 2 if phase == "original_rebuild" else int(
                phase in ("original", *PUBLICATION_FAULTS))
            admissions = [line for line in lines if line.startswith("[BSE_SYM01_N03_ADMISSION]")]
            if admissions != [admission] * expected_admissions:
                raise RuntimeError("missing, duplicate or wrong-scope surface stage admission witness")
            row["receipts"] = validate(phase, lines)
            fault_marker = "[BSE_SYM01_N04_REBUILD_FAULT] stage=AFTER_RETIRE_BEFORE_GRAPH pbvh=0 authority=0"
            faults = [line for line in lines if line.startswith("[BSE_SYM01_N04_REBUILD_FAULT]")]
            if phase == "publish_rebuild_fault":
                rolled_back = "[BSE_SYMMETRY_PUBLICATION_FIXTURE] result=ROLLED_BACK validation_fault=0 install_fault=0 rebuild_fault=1 authority=0"
                if faults != [fault_marker] or not lines.index(PUBLICATION_PREPARED) < lines.index(fault_marker) < lines.index(rolled_back):
                    raise RuntimeError("missing exact pre-graph fault boundary receipt")
            elif faults:
                raise RuntimeError("rebuild fault receipt outside its fixture phase")
            if phase in PUBLICATION_FAULTS and phase not in ("publish_undo", "publish_undo_fault", "publish_recovery"):
                if not (native.get("publication_sculpt_exact") is True and
                        native.get("object_evaluation_scope") == "Q09_COARSE_FALLBACK_ONLY"):
                    raise RuntimeError("missing exact Sculpt publication/rollback mode roundtrip witness")
                if phase == "publish" and native.get("publication_sculpt_persistence_exact") is not True:
                    raise RuntimeError("missing exact reopened Sculpt publication witness")
            if phase == "publish_undo" and not (
                    native.get("undo_native_exact") is True and native.get("persistence_exact") is True):
                raise RuntimeError("missing logical Undo/Redo or file-reopen comparison")
            if phase == "publish_undo_fault" and native.get("late_history_exact") is not True:
                raise RuntimeError("missing restored master and actual Redo tail")
            if phase == "publish_recovery" and native.get("recovery_save_refused") is not True:
                raise RuntimeError("missing recovery Save refusal")
            if before is not None and digest(input_path) != before:
                raise RuntimeError("fixture input changed")
            if phase == "prepare":
                prepared_hash = digest(input_path)
                report["prepared_sha256"] = prepared_hash
            row["result"] = "PASS"
        except Exception as exc:
            row["result"] = "FAIL"
            row["error"] = repr(exc)
        finally:
            row["crash_files"] = [str(q.relative_to(root)) for q in sorted(tmp.rglob("*"))
                                  if q.is_file() and "crash" in q.name.lower()]
            if row["crash_files"]:
                row["result"] = "FAIL"
                row["error"] = "crash evidence present"
            if phase != "prepare" and before is not None:
                row["input_unchanged"] = input_path.is_file() and digest(input_path) == before == prepared_hash
                if not row["input_unchanged"]:
                    row["result"] = "FAIL"
                    row["error"] = "fixture input changed"
        (root / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        if phase == "prepare" and row["result"] != "PASS":
            break
    report["binary_unchanged"] = digest(blender) == report["blender_sha256"]
    build_hashes = {row.get("native", {}).get("build_hash") for row in report["phases"].values()}
    report["consistent_build_hash"] = len(build_hashes) == 1 and None not in build_hashes
    report["source_revision_verified"] = bool(args.expected_build_hash and report["consistent_build_hash"] and
        all(build_hash_matches(b,args.expected_build_hash) for b in build_hashes))
    report["prepared_unchanged"] = bool(prepared_hash and (root/"prepared.blend").is_file() and
        digest(root/"prepared.blend")==prepared_hash)
    report["result"] = "PASS" if (report["binary_unchanged"] and report["consistent_build_hash"] and
        report["prepared_unchanged"] and (not args.expected_build_hash or report["source_revision_verified"]) and
        set(report["phases"]) == set(selected_phases) and all(
        row["result"] == "PASS" for row in report["phases"].values())) else "FAIL"
    success = report["result"] == "PASS"
    if args.history_only or args.surface_stage:
        report["result"] = "DIAGNOSTIC_PASS" if success else "DIAGNOSTIC_FAIL"
    (root / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    report["bounded_corrected_undo_certified"] = (
        report["result"] == "PASS" and
        report["phases"]["publish_undo"]["native"].get("undo_native_exact") is True and
        report["phases"]["publish_undo_fault"]["native"].get("late_history_exact") is True)
    report["bounded_corrected_persistence_certified"] = (
        report["result"] == "PASS" and
        report["phases"]["publish_undo"]["native"].get("persistence_exact") is True)
    (root / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))
    return int(not success)

if __name__ == "__main__":
    sys.exit(main())
