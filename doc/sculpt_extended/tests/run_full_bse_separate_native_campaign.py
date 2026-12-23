# SPDX-License-Identifier: GPL-2.0-or-later
"""Run the native SEP10 cumulative gate with an existing compiled Blender.

Run with ordinary Python 3, not inside Blender. The input must be a saved
reference-free, bounded, layered Multires fixture with canonical identities,
a proper face partition and no linked IDs or external displacement.
Use --mode carry or numeric for their respective corrected fixtures.
Each case uses a fresh Blender process and never saves the input.
The ordinary/numeric/carry lanes qualify isolated transactions, not live publication.
The edit-undo lane separately probes automatic WM checkpoints for ordinary layers.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

PREFIX = "BLENDER_MULTIRES_SEPARATE_"
SUCCESS = "cumulative_transaction=7 stable_original=1 native_modifiers=2 editmesh_borrow=1 rollback=1 publish=0"
OLD = "cumulative_old_payload=1 dual_ledger=1 rollback=1 publish=0"
EDIT_JOURNAL = "cumulative_edit_journal=1 old_wrapper_restored=1 terminal_decision=1 publish=0"
CACHE = "cumulative_private_cache_rebuild=3 full_cache_restored=1 live_reader_inventory_unchanged=1 publish=0"
TRANSFER = "native_exchange_rollback=2 publish=0"
HANDOFF = "native_exchange_handoff=1 editmesh_handoff=1 publish=0"
FLUSH = "detached_native_flush=1 publish=0"
REFUSAL = "Separate detached native transfer or rollback witness failed"
EXPECTED_SUCCESS = "Separate detached native transfer and rollback validated; publication is not yet available"


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def validate_case(code, receipt, log, step, direct=False, memory=False, mode="ordinary",
                  ccg_retirement=False, pbvh_retirement=False, prepared_handoff=False):
    """Do not trust a generic CANCELLED/refusal or a self-reported PASS."""
    errors = []
    if code != 0:
        errors.append("Blender exit code " + str(code))
    if not isinstance(receipt, dict):
        return errors + ["missing/invalid JSON receipt"]
    if receipt.get("visible_state_unchanged") is not True:
        errors.append("visible state not certified")
    if receipt.get("cumulative_fail_after") != step:
        errors.append("fault step mismatch")
    expected = EXPECTED_SUCCESS if step is None else REFUSAL
    if receipt.get("result") != expected:
        errors.append("wrong operator outcome")
    lines = set(line.strip() for line in log.splitlines())
    if direct:
        import re
        direct_lines = [line for line in log.splitlines()
                        if line.strip().startswith("[BSE_SEPARATE] direct_subset=")]
        if len(direct_lines) != 1 or not re.fullmatch(
                r"\[BSE_SEPARATE\] direct_subset=1 native_corner_copies=[1-9][0-9]* publish=0",
                direct_lines[0].strip()):
            errors.append("missing exact direct-subset native witness")
    if memory and memory_receipt(log) is None:
        errors.append("missing/invalid guarded allocator measurement")
    def has(marker):
        return "[BSE_SEPARATE] " + marker in lines
    expected_markers = [TRANSFER, FLUSH]
    if mode in ("numeric", "carry"):
        if receipt.get("mode") != mode:
            errors.append("wrong corrected fixture mode")
        prefix = "low_solve" if mode == "numeric" else "carry"
        wanted = [f"[BSE_SEPARATE] {prefix}_child={i} full_exact=1 muted_exact=1 channels_exact=1 publish=0"
                  for i in (0, 1)]
        actual = [line.strip() for line in log.splitlines()
                  if line.strip().startswith(("[BSE_SEPARATE] low_solve_child=",
                                               "[BSE_SEPARATE] carry_child="))]
        if actual != wanted:
            errors.append("missing, repeated or out-of-order corrected child witnesses")
        restored_step = 0 if step is None else step
        correction_witness = [line.strip() for line in log.splitlines()
                              if line.strip().startswith("[BSE_SEPARATE] correction_rollback_step=")]
        if correction_witness != [
            f"[BSE_SEPARATE] correction_rollback_step={restored_step} "
            "source_exact=1 old_exact=1 children_exact=1 publish=0"]:
            errors.append("missing exact sparse correction restoration witness")
    if step is None:
        expected_markers.extend([SUCCESS, OLD, HANDOFF, EDIT_JOURNAL, CACHE])
        if receipt.get("required_cache_log") != CACHE:
            errors.append("missing private cache rebuild receipt requirement")
        if receipt.get("required_edit_journal_log") != EDIT_JOURNAL:
            errors.append("missing edit journal receipt requirement")
        if receipt.get("required_cumulative_log") != SUCCESS or receipt.get("required_old_payload_log") != OLD:
            errors.append("incorrect success receipt requirements")
    else:
        fault = f"cumulative_fault_after={step} rollback=1 publish=0"
        expected_markers.append(fault)
        if receipt.get("required_fault_log") != fault:
            errors.append("incorrect fault receipt requirement")
        if step >= 2:
            edit_rollback = f"cumulative_edit_rollback_after={step} old_wrapper_restored=1 publish=0"
            expected_markers.append(edit_rollback)
            if receipt.get("required_edit_rollback_log") != edit_rollback:
                errors.append("missing old wrapper rollback receipt requirement")
        cache_fault = f"cumulative_cache_rollback_after={step} full_cache_rebuilt=1 publish=0"
        expected_markers.append(cache_fault)
        if receipt.get("required_cache_rollback_log") != cache_fault:
            errors.append("missing private cache rollback receipt requirement")
        for marker in (SUCCESS, OLD, HANDOFF, EDIT_JOURNAL, CACHE):
            if has(marker):
                errors.append("fault executed a success-only path: " + marker)
    for marker in expected_markers:
        if not has(marker):
            errors.append("missing native marker: " + marker)
    for line in lines:
        if line.startswith("[BSE_SEPARATE] ") and "publish=1" in line:
            errors.append("unexpected publication")
    if ccg_retirement:
        import re
        pattern = (r"\[BSE_SEPARATE_CCG_RETIRE\] phase=(\w+) generation=([1-9]\d*) "
                   r"samples=(\d+) words=(\d+) exact=([01]) retired=1 publish=0")
        rows = [line.strip() for line in log.splitlines()
                if line.strip().startswith("[BSE_SEPARATE_CCG_RETIRE]")]
        expected = [("baseline_first", 400, 0), ("baseline_second", 400, 0), ("old", 800, 0)]
        if step is None or step >= 6:
            expected += [("first", 400, 1), ("second", 400, 1)]
        expected.append(("restored", 800, 1))
        actual, generations = [], []
        for line in rows:
            match = re.fullmatch(pattern, line)
            if not match:
                errors.append("invalid native CCG retirement marker")
                continue
            phase, gen, samples, words, exact = match.groups()
            if int(words) != 6 * int(samples):
                errors.append("incomplete position/normal words")
            actual.append((phase, int(samples), int(exact)))
            generations.append(int(gen))
        if actual != expected or len(set(generations)) != len(generations):
            errors.append("wrong CCG retirement/rebuild order or repeated generation")
        if pbvh_retirement:
            pbvh_pattern = (r"\[BSE_SEPARATE_PBVH_RETIRE\] phase=(\w+) generation=([1-9]\d*) "
                            r"ccg_generation=([1-9]\d*) nodes=(\d+) leaves=(\d+) grids=(\d+) "
                            r"words=(\d+) exact=([01]) retired=1 ccg_alive=1 publish=0")
            pairs = []
            tree_ids = []
            for line in log.splitlines():
                if not line.startswith("[BSE_SEPARATE_PBVH_RETIRE]"):
                    continue
                m = re.fullmatch(pbvh_pattern, line)
                if not m:
                    errors.append("invalid native PBVH retirement marker")
                    continue
                phase, tree, ccg, nodes, leaves, grids, words, exact = m.groups()
                nodes, leaves, grids, words = map(int, (nodes, leaves, grids, words))
                if not (0 < leaves <= nodes <= 2 * (grids // 4) - 1 and
                        words == 1 + 9 * nodes + grids):
                    errors.append("incomplete PBVH partition/bounds witness")
                pairs.append((phase, int(ccg), grids * 25, int(exact)))
                tree_ids.append(int(tree))
            wanted = [(phase, gen, samples, exact)
                      for (phase, samples, exact), gen in zip(expected, generations)]
            if (pairs != wanted or len(set(tree_ids)) != len(tree_ids) or
                    set(tree_ids) & set(generations)):
                errors.append("wrong PBVH/CCG generation linkage or retirement order")
            ordered = [line for line in log.splitlines() if line.startswith(
                ("[BSE_SEPARATE_PBVH_RETIRE]", "[BSE_SEPARATE_CCG_RETIRE]"))]
            if len(ordered) != 2 * len(expected) or any(
                    not ordered[i].startswith("[BSE_SEPARATE_PBVH_RETIRE]") or
                    not ordered[i+1].startswith("[BSE_SEPARATE_CCG_RETIRE]")
                    for i in range(0, len(ordered) - 1, 2)):
                errors.append("PBVH must retire before its CCG")
    if prepared_handoff:
        marker = ("[BSE_SEPARATE_PREPARED] children=2 corners=16,16 source_exact=1 "
                  "channels_exact=1 bmesh_exact=1 owner_handoff=1 publish=0")
        rows = [line.strip() for line in log.splitlines()
                if line.strip().startswith("[BSE_SEPARATE_PREPARED]")]
        if rows != ([marker] if step is None else []):
            errors.append("prepared pair escaped incorrectly or failed post-return validation")
    return errors


def memory_receipt(log):
    import re
    rows = [line.strip() for line in log.splitlines()
            if line.strip().startswith("[BSE_SEPARATE_MEMORY]")]
    if len(rows) != 1:
        return None
    match = re.fullmatch(r"\[BSE_SEPARATE_MEMORY\] baseline=(\d+) peak=(\d+) end=(\d+)", rows[0])
    if not match:
        return None
    baseline, peak, end = map(int, match.groups())
    if baseline <= 0 or peak < max(baseline, end):
        return None
    return dict(baseline_bytes=baseline, peak_bytes=peak, end_bytes=end,
                additional_peak_bytes=peak-baseline)


def fully_guarded_memory_witness(log):
    """The creator switches allocator before startup allocations."""
    return log.splitlines().count("Switching to fully guarded memory allocator.") == 1


def validate_edit_undo(code, receipt, log, retry=False, high=False):
    """Require the actual automatic WM bridge, not explicit post snapshots."""
    errors = []
    if code != 0:
        errors.append("Blender exit code " + str(code))
    if not isinstance(receipt, dict):
        return errors + ["missing/invalid JSON receipt"]
    if receipt.get("result") != "PASS_AUTOMATIC_EDIT_MEMFILE":
        errors.append("wrong automatic Undo outcome")
    if receipt.get("original_id_survived") is not True:
        errors.append("original ID survival not witnessed")
    if receipt.get("cycles") != [dict(cycle=i, undo="PASS", redo="PASS") for i in (1, 2, 3)]:
        errors.append("three exact Undo/Redo cycles not witnessed")
    before, after = receipt.get("before"), receipt.get("after")
    if not isinstance(before, dict) or not isinstance(after, dict):
        errors.append("missing state snapshots")
    elif not isinstance(before.get("objects"), dict) or not isinstance(after.get("objects"), dict) or len(before["objects"]) != 1 or len(after["objects"]) != 2:
        errors.append("wrong object inventory")
    restorations = receipt.get("restorations")
    expected = [(direction, cycle, state)
                for cycle in (1, 2, 3)
                for direction, state in (("Undo", before), ("Redo", after))]
    if not isinstance(restorations, list) or len(restorations) != len(expected):
        errors.append("missing six actual restored snapshots")
    else:
        for witness, (direction, cycle, state) in zip(restorations, expected):
            if (not isinstance(witness, dict) or witness.get("direction") != direction or
                    witness.get("cycle") != cycle or witness.get("context_mode") != "EDIT_MESH" or
                    witness.get("exact") is not True or witness.get("differences") != [] or
                    witness.get("observed") != state):
                errors.append(f"{direction} {cycle}: restored snapshot not exact")
    lines = [line.strip() for line in log.splitlines()]
    markers = [line for line in lines if line.startswith("[BSE_SEPARATE_UNDO] ")]
    pre = "[BSE_SEPARATE_UNDO] pre_memfile=1 publish=0"
    if high:
        terminal = "[BSE_SEPARATE_TERMINAL] committed=1 old_edit_retired=1 owners_transferred=1 publish=1"
        skipped = "[BSE_SEPARATE_TERMINAL] duplicate_wm_push_skipped=1"
        terminal_rows = [line for line in lines if line.startswith("[BSE_SEPARATE_TERMINAL] ")]
        if (markers != [pre] or terminal_rows != [terminal, skipped] or
                not (lines.index(pre) < lines.index(terminal) < lines.index(skipped))):
            errors.append("invalid High terminal checkpoint sequence")
        else:
            markers = [pre, skipped]
    elif markers != [pre, "[BSE_SEPARATE_UNDO] post_memfile=1"]:
        errors.append("missing, repeated, failed or out-of-order automatic checkpoint markers")
    restore_lines = [line for line in lines if line.startswith("[BSE_SEPARATE_EDIT_RESTORE] ")]
    expected_restore_lines = [
        f"[BSE_SEPARATE_EDIT_RESTORE] direction={direction} restored=1"
        for _ in range(3) for direction in (-1, 1)]
    if restore_lines != expected_restore_lines:
        errors.append("native Edit Mode restoration markers missing or invalid")
    elif len(markers) == 2 and not (
            lines.index(markers[1]) < lines.index(restore_lines[0]) and
            len(lines) - 1 - lines[::-1].index(restore_lines[-1]) <
            (lines.index("BSE_SEPARATE_AUTOMATIC_EDIT_UNDO PASS")
             if "BSE_SEPARATE_AUTOMATIC_EDIT_UNDO PASS" in lines else -1)):
        errors.append("restoration outside post-checkpoint/completion boundary")
    retry_lines = [line for line in lines if line.startswith("[BSE_SEPARATE_UNDO_RETRY] ")]
    if retry:
        import re
        first = r"\[BSE_SEPARATE_UNDO_RETRY\] late_matches=[1-9][0-9]* refused=1 history_exact=1 redo_retained=1"
        second = "[BSE_SEPARATE_UNDO_RETRY] retry_committed=1 redo_retired=1"
        if (receipt.get("retry_requested") is not True or len(retry_lines) != 2 or
                not re.fullmatch(first, retry_lines[0]) or retry_lines[1] != second):
            errors.append("late refusal/retry not independently witnessed")
        elif len(markers) == 2 and not (lines.index(markers[0]) < lines.index(retry_lines[0]) <
                                        lines.index(retry_lines[1]) < lines.index(markers[1])):
            errors.append("retry outside automatic pre/post boundary")
    elif retry_lines or receipt.get("retry_requested") is True:
        errors.append("unexpected retry path")
    if lines.count("BSE_SEPARATE_AUTOMATIC_EDIT_UNDO PASS") != 1:
        errors.append("missing or repeated probe completion")
    return errors


def run_edit_undo(args, blender, fixture, output):
    probe = Path(__file__).with_name("full_bse_separate_edit_undo_native.py").resolve(strict=True)
    helper = probe.with_name("full_bse_separate_layer_fixture.py").resolve(strict=True)
    fixture_before = sha256(fixture)
    retry = args.mode == "edit-undo-retry"
    manifest = dict(mode=args.mode, blender_sha256=sha256(blender),
                    fixture_sha256=fixture_before, probe_sha256=sha256(probe),
                    helper_sha256=sha256(helper), object=args.object, faces=args.faces)
    env = {k: v for k, v in os.environ.items() if not k.startswith(PREFIX)}
    env[PREFIX + "MEMFILE_V01"] = "1"
    if args.high_c025:
        env["BLENDER_MULTIRES_HIGH_SEPARATE_ADOPT_C025"] = "1"
        env["BLENDER_MULTIRES_HIGH_SEPARATE_FINAL_C"] = "1"
        for flag in ("PREPARED_V01", "CHECKPOINT_V01", "LIVE_MAIN_V01", "TERMINAL_V01",
                     "PREPARE_V01", "LOW_SOLVE_V01", "SYNC_V01", "FLUSH_V01", "TRANSFER_V01",
                     "CUMULATIVE_V01", "CCG_RETIRE_V01", "PBVH_RETIRE_V01"):
            env[PREFIX + flag] = "1"
        env.pop(PREFIX + "MEMFILE_V01", None)


    # Existing native MemFile decoder trace, enabled only for the two
    # isolated Edit Undo lanes. Does not alter checkpoint semantics.
    env["BLENDER_LAYER_RESP_TRACE"] = "1"
    if retry:
        env[PREFIX + "POST_RETRY_V01"] = "1"
    config = output / "config_edit_undo"
    config.mkdir()
    env["BLENDER_USER_CONFIG"] = str(config)
    receipt_path = output / "edit_undo.json"
    log_path = output / "edit_undo.log"
    command = [str(blender), "--background", "--factory-startup", "--disable-autoexec",
               str(fixture), "--python-exit-code", "1", "--python", str(probe), "--",
               "--object", args.object, "--faces", args.faces, "--output", str(receipt_path)]
    code = -1
    launch_error = None
    start = time.monotonic()
    with log_path.open("wb") as stream:
        try:
            code = subprocess.run(command, env=env, stdout=stream, stderr=subprocess.STDOUT,
                                  timeout=args.timeout, check=False).returncode
        except (OSError, subprocess.TimeoutExpired) as exc:
            launch_error = str(exc)
    receipt = None
    try:
        receipt = json.loads(receipt_path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        pass
    errors = validate_edit_undo(code, receipt, log_path.read_text(encoding="utf-8", errors="replace"), retry, high=args.high_c025)
    if args.high_c025:
        from validate_high_c025_separate import validate
        try:
            manifest["high_masters"] = validate(log_path.read_text(encoding="utf-8", errors="replace"))
        except ValueError as exc:
            errors.append("High terminal qualification: " + str(exc))
    if launch_error:
        errors.append(launch_error)
    unchanged = sha256(fixture) == fixture_before
    if not unchanged:
        errors.append("input fixture changed")
    manifest.update(exit_code=code, seconds=time.monotonic() - start,
                    input_unchanged=unchanged, errors=errors,
                    result="PASS" if not errors else "FAIL")
    (output / "campaign.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    print("AUTOMATIC EDIT MEMFILE: " + manifest["result"], flush=True)
    return 0 if not errors else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blender", type=Path, required=True)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--object", required=True)
    parser.add_argument("--faces", required=True)
    parser.add_argument("--mode", choices=("ordinary", "numeric", "carry", "edit-undo", "edit-undo-retry"), default="ordinary")
    parser.add_argument("--output", type=Path, required=True, help="new directory, never overwrite evidence")
    parser.add_argument("--timeout", type=int, default=600, help="seconds per process")
    parser.add_argument("--prepared-handoff", action="store_true",
                        help="move verified private pair across preparation return")
    parser.add_argument("--pbvh-retirement", action="store_true",
                        help="also qualify private Grids PBVH partition and retirement")
    parser.add_argument("--ccg-retirement", action="store_true",
                        help="corrected L3 private CCG retirement/rebuild qualification")
    parser.add_argument("--direct-copy", action="store_true",
                        help="disconnected fixtures only; qualify direct BMesh partition")
    parser.add_argument("--memory", action="store_true",
                        help="collect guarded allocator peak; not RSS or VRAM")
    parser.add_argument("--memory-benchmark", action="store_true",
                        help="ordinary isolated success only; use fully guarded allocator")
    parser.add_argument("--high-c025", action="store_true",
                        help="require actual High master admission and terminal transfer")
    args = parser.parse_args()
    if args.high_c025 and args.mode != "edit-undo":
        parser.error("--high-c025 requires isolated edit-undo mode")

    if args.prepared_handoff and (not args.pbvh_retirement or args.mode not in ("numeric", "carry")):
        parser.error("--prepared-handoff requires corrected PBVH retirement lane")
    if args.pbvh_retirement and not args.ccg_retirement:
        parser.error("--pbvh-retirement requires --ccg-retirement")
    if args.ccg_retirement and args.mode not in ("numeric", "carry"):
        parser.error("--ccg-retirement requires corrected mode")
    if args.memory_benchmark and (args.mode != "ordinary" or not args.memory):
        parser.error("--memory-benchmark requires --mode ordinary --memory")
    blender = args.blender.resolve(strict=True)
    fixture = args.fixture.resolve(strict=True)
    if not blender.is_file() or not fixture.is_file() or args.timeout <= 0:
        parser.error("existing executable, fixture and positive timeout required")
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    if args.mode in ("edit-undo", "edit-undo-retry"):
        if args.direct_copy or args.memory:
            parser.error("direct-copy/memory apply only to isolated cumulative cases")
        return run_edit_undo(args, blender, fixture, output)
    probe = Path(__file__).with_name("full_bse_separate_corrected_probe.py").resolve(strict=True)
    fixture_before = sha256(fixture)
    manifest = dict(blender=str(blender), blender_sha256=sha256(blender),
                    fixture=str(fixture), fixture_sha256=fixture_before,
                    probe_sha256=sha256(probe), mode=args.mode, object=args.object,
                    faces=args.faces, direct_copy=args.direct_copy, memory=args.memory,
                    ccg_retirement=args.ccg_retirement,
                    pbvh_retirement=args.pbvh_retirement,
                    prepared_handoff=args.prepared_handoff,
                    scope="isolated_memory_success_only" if args.memory_benchmark else "full_isolated_campaign",
                    allocator="fully_guarded" if args.memory_benchmark else "default",
                    cases=[])
    # Do not let inherited diagnostic or failure flags change a case.
    env_base = {k: v for k, v in os.environ.items() if not k.startswith(PREFIX)}
    for flag in ("PREPARE_V01", "SYNC_V01", "FLUSH_V01", "TRANSFER_V01", "CUMULATIVE_V01"):
        env_base[PREFIX + flag] = "1"
    if args.ccg_retirement:
        env_base[PREFIX + "CCG_RETIRE_V01"] = "1"
    if args.pbvh_retirement:
        env_base[PREFIX + "PBVH_RETIRE_V01"] = "1"
    if args.prepared_handoff:
        env_base[PREFIX + "PREPARED_V01"] = "1"
    if args.direct_copy:
        env_base[PREFIX + "DIRECT_SUBSET_V01"] = "1"
    if args.memory:
        env_base[PREFIX + "MEMORY_V01"] = "1"
    mode_args = ["--ordinary-sync"] if args.mode == "ordinary" else ["--" + args.mode, "--sync"]
    if args.mode != "ordinary":
        env_base[PREFIX + ("LOW_SOLVE_V01" if args.mode == "numeric" else "CARRY_V01")] = "1"
    steps = (None,) if args.memory_benchmark else (None, 1, 2, 3, 4, 5, 6, 7)
    for step in steps:
        label = "success" if step is None else f"fault_{step}"
        receipt_path = output / (label + ".json")
        log_path = output / (label + ".log")
        env = env_base.copy()
        env["BLENDER_USER_CONFIG"] = str(output / ("config_" + label))
        Path(env["BLENDER_USER_CONFIG"]).mkdir()
        command = [str(blender), "--background", "--factory-startup", "--disable-autoexec",
                   str(fixture), "--python-exit-code", "1", "--python", str(probe), "--",
                   "--object", args.object, "--faces", args.faces, "--output", str(receipt_path),
                   *mode_args, "--flush", "--transfer", "--cumulative"]
        if args.memory_benchmark:
            command.insert(1, "--debug-memory")
        if step is not None:
            env[PREFIX + "CUMULATIVE_FAIL_AFTER"] = str(step)
            command += ["--cumulative-fail-after", str(step)]
        start = time.monotonic()
        code = -1
        launch_error = None
        with log_path.open("wb") as stream:
            try:
                result = subprocess.run(command, env=env, stdout=stream, stderr=subprocess.STDOUT,
                                        timeout=args.timeout, check=False)
                code = result.returncode
            except (OSError, subprocess.TimeoutExpired) as exc:
                launch_error = str(exc)
        receipt = None
        try:
            receipt = json.loads(receipt_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            pass
        log = log_path.read_text(encoding="utf-8", errors="replace")
        errors = validate_case(code, receipt, log, step, args.direct_copy, args.memory,
                               args.mode, args.ccg_retirement, args.pbvh_retirement,
                               args.prepared_handoff)
        if args.memory_benchmark and not fully_guarded_memory_witness(log):
            errors.append("fully guarded allocator startup witness missing or repeated")
        if launch_error:
            errors.append(launch_error)
        unchanged = sha256(fixture) == fixture_before
        if not unchanged:
            errors.append("input fixture changed; abort remaining cases")
        manifest["cases"].append(dict(case=label, exit_code=code, seconds=time.monotonic()-start,
                                      log=log_path.name, receipt=receipt_path.name,
                                      input_unchanged=unchanged, errors=errors,
                                      guarded_memory=memory_receipt(log) if args.memory else None,
                                      result="PASS" if not errors else "FAIL"))
        (output / "campaign.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        print(label + ": " + manifest["cases"][-1]["result"], flush=True)
        if not unchanged:
            break
    manifest["result"] = "PASS" if len(manifest["cases"]) == len(steps) and all(
        case["result"] == "PASS" for case in manifest["cases"]) else "FAIL"
    (output / "campaign.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    label = "ISOLATED MEMORY SUCCESS ONLY" if args.memory_benchmark else "CUMULATIVE NATIVE ISOLATED"
    print(label + ": " + manifest["result"])
    return 0 if manifest["result"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
