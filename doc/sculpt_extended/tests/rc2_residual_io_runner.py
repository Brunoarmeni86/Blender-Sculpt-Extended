"""Q07E3d separate native persistence campaign on a pinned disposable copy."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import struct

def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()

def axis_evidence(path):
    records = {"READ": [], "WRITE": []}
    headers = {"READ": [], "WRITE": []}
    record_re = re.compile(r"^\[RC2_AXIS_IO_RECORD\] phase=(READ|WRITE) uid=(\d+) corner=(\d+) sample=(\d+) high=([0-9a-f]{8},[0-9a-f]{8},[0-9a-f]{8}) axis=([0-9a-f]{8})$")
    header_re = re.compile(r"^\[RC2_AXIS_IO\] phase=(READ|WRITE) uid=(\d+) level=(\d+) count=(-?\d+) valid=([01])$")
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith("[RC2_AXIS_IO_RECORD]"):
            match = record_re.fullmatch(line)
            if not match:
                raise RuntimeError("Malformed Axis record")
            records[match[1]].append(match.groups()[1:])
        elif line.startswith("[RC2_AXIS_IO]"):
            match = header_re.fullmatch(line)
            if not match:
                raise RuntimeError("Malformed Axis header")
            headers[match[1]].append(tuple(map(int, match.groups()[1:])))
    return records, headers


def validate_axis_phase(phase, uid, row, expected=None):
    records, headers = row["axis_records"], row["axis_headers"]
    read, write = records["READ"], records["WRITE"]
    if phase == "prepare":
        if read or write or not headers["WRITE"] or any(
                h[0] != uid or h[2:] != (0, 1) for h in headers["WRITE"]):
            raise RuntimeError("Prepared Axis staging is not empty")
        return None
    if phase == "seed":
        if row.get("axis_seed_count") != 1 or len(read) != 1 or len(write) < 2:
            raise RuntimeError("Missing Axis seed or copy evidence")
        expected = read[0]
        if (int(expected[0]) != uid or int(expected[1]) <= 0 or
                expected[4] != "b3800000"):
            raise RuntimeError("Unexpected Axis seed bits")
    elif phase == "reopen" and len(read) != 2:
        raise RuntimeError("Missing source/copy Axis read")
    elif phase == "undo" and len(read) < 3:
        raise RuntimeError("Missing memfile Axis reads")
    if expected is None or not read or not write or any(r != expected for r in read + write):
        raise RuntimeError("Axis staging bitwise mismatch: " + phase)
    for key in ("READ", "WRITE"):
        if len(headers[key]) != len(records[key]) or any(
                h[0] != uid or not 1 <= h[1] <= 13 or h[2:] != (1, 1) or
                int(expected[2]) != (1 << (h[1] - 1)) + 2
                for h in headers[key]):
            raise RuntimeError("Invalid Axis header or interior sample: " + phase)
    return expected


def validate_clean_rebuild_evidence(lines, uid, samples):
    """Clean native lifetime evidence only; never infer authority from retirement."""
    marker = re.compile(
        r"^\[STABLE01_RC2_CLEAN_REBUILD\] result=MATCH uid=(\d+) samples=(\d+) "
        r"old_after_pbvh=([01]) old_after_rebuild=([01]) generation_changed=1 "
        r"registry_complete=([01]) pbvh_rebuilt=1 positions_diff=0 normals_diff=0 "
        r"master_diff=0 mask_grids=(\d+) visibility_grids=(\d+) color_grids=(\d+) "
        r"faceset_grids=(\d+) master_stores=0 authority=0$")
    rows = [marker.fullmatch(s) for s in lines if s.startswith("[STABLE01_RC2_CLEAN_REBUILD]")]
    if any(s.startswith("[STABLE01_RC2_CLEAN_REBUILD_FAILURE]") for s in lines):
        raise ValueError("Native clean rebuild refusal")
    if len(rows) != 1 or not rows[0]:
        raise ValueError("Missing or repeated clean rebuild evidence")
    actual_uid,n,after_pbvh,after_rebuild,complete,mask,visibility,color,face=map(int,rows[0].groups())
    if actual_uid!=uid or n!=samples or not 0<n<=131072 or after_rebuild>after_pbvh:
        raise ValueError("Clean rebuild identity or generation inconsistency")
    return dict(result="MATCH",old_after_pbvh=bool(after_pbvh),old_after_rebuild=bool(after_rebuild),
                observed_complete=bool(complete),samples=n,authority=False,
                materialized=dict(mask=mask,visibility=visibility,color=color,face_sets=face),
                scope="CLEAN_REBUILD")


def run_q09_pilot(exe, script, prepared, root, clean):
    root.mkdir(exist_ok=False)
    report = {"result": "INCOMPLETE", "phases": {}}
    expected = None
    uid = None
    expected_axis = None
    expected_low = None
    master_re = re.compile(
        r"^\[RC2_Q09_MASTER\] result=COMMITTED pages=1 axis=1 low=1 corner=(\d+) "
        r"uid=(\d+) level=(\d+) high_sample=(\d+) low_sample=(\d+) live_readers=0 scope=FILE_LOAD$")
    ccg_re = re.compile(
        r"^\[RC2_Q09_CCG\] result=MATCH samples=(\d+) mismatch=0 axis_changed=1 "
        r"low_changed=1 outside=0 hash=([0-9a-f]{16}) scope=MODIFIER_CCG$")
    view_re = re.compile(
        r"^\[RC2_Q09_VIEW\] samples=(\d+) level=(\d+) session_bound=([01]) scalar=1$")
    low_re = re.compile(
        r"^\[RC2_RESIDUAL_IO_RECORD\] phase=(READ|WRITE) uid=(\d+) corner=(\d+) sample=(\d+) "
        r"high=([0-9a-f,]+) low=([0-9a-f,]+)$")
    phases = [
        ("q09_prepare", prepared),
        ("q09_seed", root/"q09_prepared.blend"),
        ("q09_reopen", root/"q09_published.blend"),
    ]
    try:
        for phase, input_path in phases:
            env = dict(clean, BSE_RC2_IO_ROOT=str(root), BSE_RC2_IO_PHASE=phase,
                       BSE_RC2_RESIDUAL_IO="TRACE", BSE_RC2_CORRECTED_EVAL="1",
                       BLENDER_MULTIRES_CCG_FULL_BATCH="1")
            if phase == "q09_reopen":
                env.update(BSE_RC2_CLEAN_REBUILD="1", BLENDER_MULTIRES_READER_CENSUS_RC2="1")
            original_sha = digest(input_path)
            stdout, stderr = root/(phase+".stdout.log"), root/(phase+".stderr.log")
            row = report["phases"][phase] = {}
            with stdout.open("wb") as out, stderr.open("wb") as err:
                row["exit"] = subprocess.run(
                    [str(exe), "--background", "--factory-startup", "--disable-autoexec",
                     str(input_path), "--python-exit-code", "1", "--python", str(script)],
                    env=env, stdout=out, stderr=err, timeout=600).returncode
            native = root/(phase+".json")
            if native.is_file():
                row["native"] = json.loads(native.read_bytes())
            if row["exit"] or row.get("native", {}).get("result") != "PASS":
                raise RuntimeError("Q09 native phase failed: " + phase)
            if digest(input_path) != original_sha:
                raise RuntimeError("Q09 input fixture modified")
            lines = stdout.read_text(encoding="utf-8", errors="replace").splitlines()
            masters = [master_re.fullmatch(s) for s in lines if s.startswith("[RC2_Q09_MASTER]")]
            views = [ccg_re.fullmatch(s) for s in lines if s.startswith("[RC2_Q09_CCG]")]
            if any(m is None for m in masters + views):
                raise RuntimeError("Q09 native refusal or malformed evidence: " + phase)
            published = [view_re.fullmatch(s) for s in lines if s.startswith("[RC2_Q09_VIEW]")]
            if any(m is None for m in published):
                raise RuntimeError("Q09 malformed published view")
            row["published"] = [m.groups() for m in published]
            row["masters"] = [m.groups() for m in masters]
            row["views"] = [m.groups() for m in views]
            axis_records, _ = axis_evidence(stdout)
            low_records = {"READ": [], "WRITE": []}
            for line in lines:
                match = low_re.fullmatch(line)
                if match:
                    low_records[match[1]].append(match.groups()[1:])
            row["axis_records"], row["low_records"] = axis_records, low_records
            if phase == "q09_prepare":
                uid = row["native"]["uid"]
                if uid <= 0 or masters or views or any(axis_records.values()) or any(low_records.values()):
                    raise RuntimeError("Q09 prepare must start empty")
                continue
            if row["native"]["uid"] != uid or not views or not published:
                raise RuntimeError("Q09 original UID or actual CCG evidence missing")
            if not any(m[3] == "1" for m in published):
                raise RuntimeError("Q09 actual SculptSession binding missing")
            if phase == "q09_seed":
                if len(masters) != 1:
                    raise RuntimeError("Q09 requires one original master transaction")
                corner, actual_uid, level, high_sample, low_sample = map(int, masters[0].groups())
                if (corner <= 0 or actual_uid != uid or not 3 <= level <= 9 or
                        high_sample != (1 << (level-1)) + 2 or low_sample != high_sample+1):
                    raise RuntimeError("Q09 wrong original master identity")
                expected_axis = (str(uid), str(corner), str(high_sample),
                                 "00000000,00000000,3d000000", "3c800000")
                expected_low = (str(uid), str(corner), str(low_sample),
                                "00000000,00000000,00000000", "00000000,00000000,3c000000")
                expected = views[0].groups()
                if not axis_records["WRITE"] or not low_records["WRITE"]:
                    raise RuntimeError("Q09 corrected save missing")
            elif masters:
                raise RuntimeError("Q09 reopen must not reseed")
            if (not axis_records["READ"] or not low_records["READ"] or
                    any(r != expected_axis for r in axis_records["READ"] + axis_records["WRITE"]) or
                    any(r != expected_low for r in low_records["READ"] + low_records["WRITE"])):
                raise RuntimeError("Q09 corrected record persistence mismatch")
            if any(int(m[1]) != int(expected[0]) or int(m[2]) != level for m in published):
                raise RuntimeError("Q09 published view layout mismatch")
            if int(expected[0]) <= 0 or any(m.groups() != expected for m in views):
                raise RuntimeError("Q09 real CCG reconstruction hash changed")
            if phase == "q09_reopen":
                row["clean_rebuild"] = validate_clean_rebuild_evidence(lines, uid, int(expected[0]))
        report["result"] = "PASS"
    except (RuntimeError, ValueError, OSError, KeyError, TypeError, subprocess.TimeoutExpired) as exc:
        report["error"] = str(exc)
    finally:
        (root/"q09_review.json").write_text(json.dumps(report, indent=2)+"\n", encoding="utf-8")
    return report["result"] == "PASS"



def validate_pending_evidence(lines, stderr, case, uid):
    """Strict private candidate and independently observed refusal evidence."""
    begin = re.compile(r"^\[RC2_Q09_PENDING_BEGIN\] case=(\d+) uid=(\d+) corner=(\d+) sample=(\d+) authority=0$")
    end = re.compile(r"^\[RC2_Q09_PENDING_END\] case=(\d+) result=OBSERVED flush_ok=0 pending=1 same_view=1 master_diff=0 live_diff=0 authority=0$")
    trial = re.compile(r"^\[STABLE01_RC2_SECOND_STROKE\] result=([A-Z_]+) changed=(\d+) pages=(\d+) revoked=(\d+) mismatch=(\d+) protected_mismatch=(\d+) pending=1 master_stores=0 authority=0$")
    prior = re.compile(r"^\[STABLE01_RC2_PRIOR_CARRY\] result=VERIFIED_BASELINE layers=(\d+) axis=(\d+) low=(\d+) pending=1 master_stores=0 authority=0$")
    starts = [i for i, line in enumerate(lines) if line.startswith("[RC2_Q09_PENDING_BEGIN]")]
    ends = [i for i, line in enumerate(lines) if line.startswith("[RC2_Q09_PENDING_END]")]
    if len(starts) != 1 or len(ends) != 1 or starts[0] >= ends[0]:
        raise ValueError("Missing or repeated pending probe boundary")
    a, b = starts[0], ends[0]
    m, done = begin.fullmatch(lines[a]), end.fullmatch(lines[b])
    if not m or not done or int(m[1]) != case or int(done[1]) != case or int(m[2]) != uid or int(m[3]) <= 0 or int(m[4]) <= 0:
        raise ValueError("Invalid pending fixture or master witness")
    inside = lines[a+1:b]
    mask_re = re.compile(r"^\[RC2_Q09_PENDING_MASK\] case=(\d+) origin=(ABSENT|EXISTING|SYNTHETIC_ZERO) samples=(\d+) target=([01]) authority=0$")
    mask_end_re = re.compile(r"^\[RC2_Q09_PENDING_MASK_END\] case=(\d+) same=1 authority=0$")
    masks = [mask_re.fullmatch(line) for line in inside if line.startswith("[RC2_Q09_PENDING_MASK]")]
    mask_ends = [mask_end_re.fullmatch(line) for line in inside if line.startswith("[RC2_Q09_PENDING_MASK_END]")]
    if len(masks) != 1 or len(mask_ends) != 1 or not masks[0] or not mask_ends[0]:
        raise ValueError("Missing or invalid temporary mask witness")
    mask_case, origin, samples, target = masks[0].groups()
    samples = int(samples)
    if int(mask_case) != case or int(mask_ends[0][1]) != case or not 0 <= samples <= 131072:
        raise ValueError("Invalid mask witness layout")
    protected_case = case in (2, 5)
    undo_re=re.compile(r"^\[STABLE01_RC2_UNDO_BEGIN_REFUSAL\] result=REFUSED stack=(ABSENT|UNCHANGED) entries=(\d+) pending=1 master_stores=0 authority=0$")
    undo_rows=[undo_re.fullmatch(s) for s in inside if s.startswith("[STABLE01_RC2_UNDO_BEGIN_REFUSAL]")]
    if case==2:
        if len(undo_rows)!=1 or not undo_rows[0] or (
                undo_rows[0][1]=="ABSENT" and int(undo_rows[0][2])!=0):
            raise ValueError("Missing or invalid real Sculpt geometry Undo refusal")
        undo_begin=dict(result="REFUSED",stack=undo_rows[0][1],entries=int(undo_rows[0][2]),authority=False)
    else:
        if undo_rows: raise ValueError("Unexpected Sculpt geometry Undo refusal probe")
        undo_begin=dict(result="NOT_EXERCISED",authority=False)
    if protected_case:
        if origin == "ABSENT" or samples == 0 or target != "1":
            raise ValueError("Protected target was not seeded")
    elif target != "0" or origin == "SYNTHETIC_ZERO" or (origin == "ABSENT") != (samples == 0):
        raise ValueError("Unexpected writable case mask seed")
    trials = [trial.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_SECOND_STROKE]")]
    priors = [prior.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_PRIOR_CARRY]")]
    if len(trials) != 1 or len(priors) != 1 or not trials[0] or not priors[0]:
        raise ValueError("Missing or malformed private trial or prior evidence")
    if any(line.startswith("[STABLE01_RC2_SECOND_STROKE_EXCEPTION]") for line in inside):
        raise ValueError("Private trial exception")
    state, changed, pages, revoked, mismatch, protected = trials[0].groups()
    layers, axis, low = map(int, priors[0].groups())
    if not layers or not axis or not low or "[RC2_CORRECTION_WRITE_GUARD] refused=1 pending=1 authority=0" not in stderr.splitlines():
        raise ValueError("Missing persisted corrections or real guard")
    seam_re = re.compile(r"^\[RC2_Q09_PENDING_SEAM\] case=(\d+) pair=(\d+) grid_a=(\d+) sample_a=(\d+) grid_b=(\d+) sample_b=(\d+) authority=0$")
    seam_rows = [seam_re.fullmatch(line) for line in inside if line.startswith("[RC2_Q09_PENDING_SEAM]")]
    expected_pairs = 2 if case == 4 else 1 if case in (3, 5) else 0
    if len(seam_rows) != expected_pairs or any(row is None for row in seam_rows):
        raise ValueError("Missing or malformed native seam pair census")
    grids = set()
    for i, row in enumerate(seam_rows):
        c, pair, ga, sa, gb, sb = map(int, row.groups())
        if c != case or pair != i or ga == gb or ga in grids or gb in grids or sa <= 0 or sb <= 0:
            raise ValueError("Invalid or overlapping seam group")
        grids.update((ga, gb))
    reader_re = re.compile(r"^\[STABLE01_RC2_SECOND_STROKE_LOW_READERS\] seam=([01]) equations=(\d+) visits=(\d+) unique=(\d+) shared=(\d+) master_stores=0 authority=0$")
    readers = [reader_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_SECOND_STROKE_LOW_READERS]")]
    if len(readers)>1 or any(row is None for row in readers):
        raise ValueError("Invalid reader census")
    reader = None
    if readers:
        seam, equations, visits, unique, shared = map(int, readers[0].groups())
        if not (0 <= equations <= 128 and 0 <= unique <= 128 and unique <= visits <= equations*4 and shared == visits-unique):
            raise ValueError("Invalid reader census totals")
        reader = dict(seam=seam, equations=equations, visits=visits, unique=unique, shared=shared)
    if protected_case:
        if state != "REFUSED_PROTECTED" or int(pages) or int(protected) or readers:
            raise ValueError("Protected negative control was not refused at input")
    elif state not in {"EXACT_PRIVATE", "EXACT_PRIVATE_LOW"} or int(changed) != (expected_pairs*2 or 1) or not 0 < int(pages) <= 128 or int(mismatch) or int(protected):
        raise ValueError("Private candidate not exact: " + state)
    if state == "EXACT_PRIVATE_LOW" and not reader:
        raise ValueError("Missing Low solver reader census")
    owned_re = re.compile(r"^\[STABLE01_RC2_OWNED_CARRY\] result=(MATCH|EMPTY) proposal=([01]) pages=(\d+) axis=(\d+) low=(\d+) master_stores=0 authority=0$")
    owned_rows = [owned_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_OWNED_CARRY]")]
    if len(owned_rows) != 1 or not owned_rows[0]:
        raise ValueError("Missing or invalid owned carry witness")
    owned_state, present, owned_pages, owned_axis, owned_low = owned_rows[0].groups()
    present, owned_pages, owned_axis, owned_low = map(int, (present, owned_pages, owned_axis, owned_low))
    if protected_case:
        if owned_state != "EMPTY" or present or owned_pages or owned_axis or owned_low:
            raise ValueError("Protected input produced owned data")
    elif owned_state != "MATCH" or present != 1 or owned_pages != int(pages):
        raise ValueError("Owned carry did not reconstruct or page count differs")
    owned = dict(result=owned_state, pages=owned_pages, axis=owned_axis, low=owned_low)
    generations_re = re.compile(r"^\[STABLE01_RC2_READER_GENERATIONS\] result=MATCH readers=2 raw_samples=(\d+) old_stable=1 next_after_retire=1 master_stores=0 authority=0$")
    generations = [generations_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_READER_GENERATIONS]")]
    if protected_case:
        if generations:
            raise ValueError("Protected input entered reader generation trial")
    elif (len(generations) != 1 or not generations[0]
          or not 0 < int(generations[0][1]) <= 128 or int(generations[0][1]) != int(changed)):
        raise ValueError("Missing or invalid independent reader generation evidence")
    owned["reader_generations"] = "NOT_ADMITTED" if protected_case else "MATCH"
    owned["reader_raw_samples"] = 0 if protected_case else int(generations[0][1])
    retarget_re = re.compile(r"^\[STABLE01_RC2_READER_RETARGET\] result=MATCH directories=(\d+) samples=(\d+) raw_samples=(\d+) recipe_refused=1 page_refused=1 term_refused=1 stale_refused=1 source_retired=1 master_stores=0 authority=0$")
    retargets = [retarget_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_READER_RETARGET]")]
    if protected_case:
        if retargets:
            raise ValueError("Protected input entered prepared retarget")
    elif (len(retargets)!=1 or not retargets[0] or
          not 0<int(retargets[0][1])<=16 or
          not 0<int(retargets[0][2])<=131072 or
          int(retargets[0][3])!=int(changed)):
        raise ValueError("Missing or invalid prepared retarget evidence")
    owned["reader_retarget"]="NOT_ADMITTED" if protected_case else "MATCH"
    owned["retarget_samples"]=0 if protected_case else int(retargets[0][2])
    if not protected_case and case in (6,7) and int(retargets[0][1])<2:
        raise ValueError("Detached multilayer retarget must exercise multiple directories")
    exchange_re = re.compile(r"^\[STABLE01_RC2_PRIVATE_EXCHANGE\] result=MATCH states=3 stale_refused=1 pages=(\d+) master_stores=0 authority=0$")
    exchanges = [exchange_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_PRIVATE_EXCHANGE]")]
    if protected_case:
        if exchanges:
            raise ValueError("Protected input entered private exchange")
    elif len(exchanges) != 1 or not exchanges[0] or int(exchanges[0][1]) != owned_pages:
        raise ValueError("Missing or invalid private exchange evidence")
    owned["private_exchange"] = "NOT_ADMITTED" if protected_case else "MATCH"
    rollback_line = ("[STABLE01_RC2_PRIVATE_ROLLBACK] result=MATCH wrong_surface_refused=1 "
                     "payload_states=3 retired_refusals=3 master_stores=0 authority=0")
    rollbacks = [line for line in inside if line.startswith("[STABLE01_RC2_PRIVATE_ROLLBACK]")]
    if protected_case:
        if rollbacks:
            raise ValueError("Protected input entered private rollback")
    elif rollbacks != [rollback_line]:
        raise ValueError("Missing or invalid private rollback evidence")
    owned["private_rollback"] = "NOT_ADMITTED" if protected_case else "MATCH"
    retained_re=re.compile(r"^\[STABLE01_RC2_RETAINED_READER\] result=MATCH pages=(\d+) raw_samples=(\d+) old_after_swap=1 reader_retired_before_reverse=1 census_retired=1 master_stores=0 authority=0$")
    retained=[retained_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_RETAINED_READER]")]
    if protected_case:
        if retained:
            raise ValueError("Protected input entered retained reader trial")
    elif (len(retained)!=1 or not retained[0] or int(retained[0][1])!=owned_pages or
          int(retained[0][2])!=int(changed)):
        raise ValueError("Missing or invalid retained reader evidence")
    owned["retained_reader"]="NOT_ADMITTED" if protected_case else "MATCH"
    boundary_re = re.compile(r"^\[STABLE01_RC2_CARRY_BOUNDARY\] result=MATCH exhausted=0 detached=([01]) master_stores=0 authority=0$")
    boundaries = [boundary_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_CARRY_BOUNDARY]")]
    if len(boundaries) != 1 or not boundaries[0] or int(boundaries[0][1]) != int(case in (6,7)):
        raise ValueError("Missing or stale original session boundary")
    boundary = dict(result="MATCH", detached=bool(int(boundaries[0][1])))
    census_re = re.compile(r"^\[STABLE01_RC2_LIVE_READER_CENSUS\] result=STABLE bindings=(\d+) matches=(\d+) self_matches=([01]) same_mesh=([01]) same_modifier=([01]) complete=([01]) master_stores=0 authority=0$")
    census = [census_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_LIVE_READER_CENSUS]")]
    if len(census)!=1 or not census[0]:
        raise ValueError("Missing or changed native reader census")
    readers,matches,self_matches,same_mesh,same_modifier,complete=map(int,census[0].groups())
    if not 0<readers<=256 or not self_matches<=matches<=readers:
        raise ValueError("Invalid native reader census counts")
    boundary["reader_census"]=dict(bindings=readers,matches=matches,self_matches=bool(self_matches),
                                  same_mesh=bool(same_mesh),same_modifier=bool(same_modifier),
                                  observed_complete=bool(complete),authority=False)
    stack_re = re.compile(r"^\[STABLE01_RC2_STACK_READER_CENSUS\] result=STABLE bindings=(\d+) matches=(\d+) self_matches=([01]) same_mesh=([01]) same_modifier=([01]) complete=([01]) master_stores=0 authority=0$")
    stack = [stack_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_STACK_READER_CENSUS]")]
    if len(stack)!=1 or not stack[0]:
        raise ValueError("Missing or changed full stack reader census")
    sr,sm,ss,smesh,smod,sc=map(int,stack[0].groups())
    if (sr!=readers or not matches<=sm<=sr or not self_matches<=ss<=sm or
        smesh!=same_mesh or smod!=same_modifier or sc>complete):
        raise ValueError("Inconsistent active/full stack census")
    boundary["stack_reader_census"]=dict(bindings=sr,matches=sm,self_matches=bool(ss),
                                        same_mesh=bool(smesh),same_modifier=bool(smod),
                                        observed_complete=bool(sc),authority=False)
    bytes_re = re.compile(r"^\[STABLE01_RC2_CARRY_BYTES\] result=MATCH bytes=(\d+) stale_refused=1 master_stores=0 authority=0$")
    byte_rows = [bytes_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_CARRY_BYTES]")]
    if len(byte_rows) != 1 or not byte_rows[0] or not 0 < int(byte_rows[0][1]) <= 32*1024*1024:
        raise ValueError("Missing or invalid exact geometry witness")
    alloc_re=re.compile(r"^\[STABLE01_RC2_MASTER_ALLOCATION_CENSUS\] result=STABLE occurrences=(\d+) duplicates=(\d+) complete=([01]) master_stores=0 authority=0$")
    alloc=[alloc_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_MASTER_ALLOCATION_CENSUS]")]
    if len(alloc)!=1 or not alloc[0]:
        raise ValueError("Missing or unstable master allocation census")
    occurrences,duplicates,allocation_complete=map(int,alloc[0].groups())
    if not 0<=duplicates<occurrences<=262144:
        raise ValueError("Invalid master allocation census counts")
    boundary["master_allocation_census"]=dict(occurrences=occurrences,duplicates=duplicates,
                                                observed_complete=bool(allocation_complete),
                                                authority=False)
    prepare_re=re.compile(r"^\[STABLE01_RC2_ORIGINAL_PREPARE\] result=(PREPARED|REFUSED_ALIAS) pages=(\d+) axis=(\d+) low=(\d+) stale_refused=([01]) released=([01]) copied_payloads=0 master_stores=0 authority=0$")
    prepare=[prepare_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_ORIGINAL_PREPARE]")]
    if case in (0,1,3,4):
        if len(prepare)!=1 or not prepare[0]:
            raise ValueError("Missing or invalid original slot preparation")
        prep_state=prepare[0][1]
        fields=tuple(map(int,prepare[0].groups()[1:]))
        if allocation_complete and duplicates==0:
            if prep_state!="PREPARED" or fields!=(owned_pages,owned_axis,owned_low,1,1):
                raise ValueError("Original slot preparation did not match owned proposal")
        elif prep_state!="REFUSED_ALIAS" or fields!=(0,0,0,0,0):
            raise ValueError("Aliased or incomplete master entered slot preparation")
    else:
        if prepare:
            raise ValueError("Protected or detached fixture entered original slot preparation")
        prep_state="NOT_ADMITTED"
    boundary["original_prepare"]=dict(result=prep_state,authority=False)
    boundary["geometry_bytes"] = int(byte_rows[0][1])
    boundary["stale_witness_refused"] = True
    multi_oracle_re = re.compile(r"^\[STABLE01_RC2_MULTILAYER_ORACLE\] result=MATCH weight=(-?0\.5) owners=2 samples=(\d+) mismatch=0 outside=0 active_effect=1 other_effect=1 master_stores=0 authority=0$")
    multi_carry_re = re.compile(r"^\[STABLE01_RC2_MULTILAYER_CARRY\] result=(EXACT_PRIVATE|EXACT_PRIVATE_LOW) other_unchanged=1 master_stores=0 authority=0$")
    oracles = [multi_oracle_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_MULTILAYER_ORACLE]")]
    carries = [multi_carry_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_MULTILAYER_CARRY]")]
    other_re = re.compile(r"^\[STABLE01_RC2_OTHER_SURFACE\] result=MATCH samples=(\d+) mismatch=0 master_stores=0 authority=0$")
    other = [other_re.fullmatch(line) for line in inside if line.startswith("[STABLE01_RC2_OTHER_SURFACE]")]
    multi = None
    if case in (6,7):
        if (len(oracles)!=1 or len(carries)!=1 or not oracles[0] or not carries[0]
                or float(oracles[0][1]) != (0.5 if case==6 else -0.5)
                or not 0 < int(oracles[0][2]) <= 131072 or carries[0][1]!=state
                or len(other)!=1 or not other[0] or other[0][1]!=oracles[0][2]):
            raise ValueError("Missing or invalid independent two-owner evidence")
        multi = dict(weight=float(oracles[0][1]), samples=int(oracles[0][2]),
                     other_unchanged=True, isolated_surface_match=True,
                     low_solver_exercised=state=="EXACT_PRIVATE_LOW")
    elif oracles or carries or other:
        raise ValueError("Unexpected multilayer evidence in single-owner case")
    return dict(result="REFUSED_PROTECTED" if protected_case else "MATCH_PRIVATE",
                solver=state, changed=int(changed), pages=int(pages), revoked=int(revoked),
                corner=int(m[3]), sample=int(m[4]), axis=axis, low=low,
                mask_origin=origin, mask_samples=samples, mask_preserved=True, undo_begin=undo_begin,
                seam_pairs=expected_pairs, reader_census=reader, multilayer=multi, owned_carry=owned, carry_boundary=boundary,
                coupled_low_exercised=bool(reader and reader["seam"] and reader["shared"] and state=="EXACT_PRIVATE_LOW"))


def validate_carry_export(path, lines, case, uid, evidence, fixture_sha):
    """Check independent wire extents and bind output to the pinned input.
    C++ decode/re-encode has already validated record semantics. This is
    an export receipt, not authorization to import into an arbitrary file."""
    markers = [line for line in lines if line.startswith("[STABLE01_RC2_CARRY_EXPORT]")]
    expected = case in (0, 1, 3, 4)
    if not expected:
        if markers or path.exists():
            raise ValueError("Protected or detached fixture exported a candidate")
        return {"result": "NOT_ADMITTED"}
    pattern = re.compile(r"^\[STABLE01_RC2_CARRY_EXPORT\] result=MATCH words=(\d+) master_stores=0 authority=0$")
    if len(markers) != 1 or not (m := pattern.fullmatch(markers[0])) or not path.is_file():
        raise ValueError("Missing or refused native carry export")
    length = path.stat().st_size
    if not 32 <= length <= 32*1024*1024 or length % 4 or int(m[1])*4 != length:
        raise ValueError("Invalid carry export length")
    data = path.read_bytes()
    if len(data) != length:
        raise ValueError("Carry export changed while reading")
    words = struct.unpack_from("<8I", data)
    magic, version, modifier, layer, level, strength, corners, pages = words
    if (magic != 0x52434334 or version != 1 or not 0 < modifier <= 0x7fffffff
            or layer != uid or not 2 <= level <= 9 or not corners
            or pages != evidence["pages"] or not 0 < pages <= min(corners,128)
            or (strength & 0x7f800000) == 0x7f800000
            or (strength & 0x7fffffff) < 0x358637bd):
        raise ValueError("Invalid carry export identity")
    area = ((1 << (level-1))+1)**2
    if corners*area > 131072:
        raise ValueError("Carry export sample budget exceeded")
    cursor = 32
    def take(count):
        nonlocal cursor
        if count < 0 or count > (length-cursor)//4:
            raise ValueError("Truncated carry export")
        offset = cursor
        cursor += count*4
        return offset
    def word():
        return struct.unpack_from("<I",data,take(1))[0]
    def triples(expected_count, optional=False):
        count = word()
        if count != expected_count and not (optional and count == 0):
            raise ValueError("Invalid carry export extent")
        take(count*3)
        return count
    ids = struct.unpack_from(f"<{corners}I",data,take(corners))
    if len(set(ids)) != corners or any(not 0 < i <= 0x7fffffff for i in ids):
        raise ValueError("Invalid ordered corner IDs")
    ids = set(ids)
    previous = 0
    for _ in range(pages):
        corner = word()
        if corner not in ids or corner <= previous:
            raise ValueError("Invalid carry page identity")
        previous = corner
        triples(area,optional=True)
        triples(area)
    counts=[]
    for _ in range(2):
        axes,lows=word(),word()
        if axes>128 or lows>128:
            raise ValueError("Carry record budget exceeded")
        counts.append(dict(axis=axes,low=lows))
        take(axes*6+lows*8)
    triples(corners*area)
    if cursor != length:
        raise ValueError("Trailing carry export data")
    return dict(result="MATCH",sha256=hashlib.sha256(data).hexdigest(),
                source_sha256=fixture_sha,modifier_uid=modifier,layer_uid=layer,
                level=level,corners=corners,pages=pages,bytes=length,
                before=counts[0],after=counts[1],samples=corners*area)


def validate_original_rehearsal(lines, case, evidence):
    # The first refusal trial must have completed before any original stores.
    ends=[i for i,s in enumerate(lines) if s.startswith("[RC2_Q09_PENDING_END]")]
    markers=[(i,s) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_ORIGINAL_REHEARSAL]")]
    final=[(i,s) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_ORIGINAL_REHEARSAL_END]")]
    if any(s.startswith(("[STABLE01_RC2_ORIGINAL_REHEARSAL_FATAL]",
                         "[STABLE01_RC2_ORIGINAL_REHEARSAL_REFUSED]",
                         "[STABLE01_RC2_ORIGINAL_REHEARSAL_OUTER_REFUSED]")) for s in lines):
        raise ValueError("Original exchange restoration fatal or refused")
    if case not in (0,1,3,4):
        if markers or final: raise ValueError("Protected/detached original exchange")
        return dict(result="NOT_ADMITTED",authority=False)
    capture=re.compile(r"^\[STABLE01_RC2_REHEARSAL_STAGE\] stage=RAW_CAPTURE samples=(\d+) reference_exact=1 authority=0$")
    captures=[(i,capture.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_REHEARSAL_STAGE] stage=RAW_CAPTURE")]
    owned=re.compile(r"^\[STABLE01_RC2_OWNED_EVALUATOR\] result=BOUND logical_bytes=(\d+) cage_owned=1 layers_owned=1 authority=0$")
    owners=[(i,owned.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_OWNED_EVALUATOR]")]
    if (len(captures)!=1 or not captures[0][1] or int(captures[0][1][1])!=evidence["changed"] or
        len(ends)!=1 or captures[0][0]<=ends[0] or
        not owners or any(not m or not 0<int(m[1])<=32*1024*1024 for _,m in owners) or
        not any(i<ends[0] for i,_ in owners)):
        raise ValueError("Missing owned reader and independent raw baseline")
    pat=re.compile(r"^\[STABLE01_RC2_ORIGINAL_REHEARSAL\] result=RESTORED pages=(\d+) raw_samples=(\d+) fault_after_high=1 target_exact=1 old_reader_stable=1 restored=1 master_stores=1 live_commit=0 authority=0$")
    expected=("[STABLE01_RC2_ORIGINAL_REHEARSAL_END] result=MATCH pending=1 "
              "master_diff=0 live_diff=0 pbvh_same=1 revisions_same=1 authority=0")
    if (len(ends)!=1 or len(markers)!=1 or len(final)!=1 or
        not ends[0]<captures[0][0]<markers[0][0]<final[0][0] or final[0][1]!=expected or
        not (m:=pat.fullmatch(markers[0][1])) or
        int(m[1])!=evidence["pages"] or int(m[2])!=evidence["changed"]):
        raise ValueError("Missing or invalid real original exchange restoration")
    return dict(result="RESTORED",pages=int(m[1]),samples=int(m[2]),authority=False,live_commit=False)


def run_q09_pending(exe, script, fixture, root, clean, uid):
    root.mkdir(exist_ok=False)
    report = {"result": "INCOMPLETE", "cases": {}, "brush_stroke": "NOT_EXERCISED"}
    fixture_sha = digest(fixture)
    try:
        for case in range(8):
            folder = root / str(case)
            folder.mkdir()
            env = dict(clean, BSE_RC2_IO_ROOT=str(folder), BSE_RC2_IO_PHASE="q09_pending",
                       BSE_RC2_PENDING_CASE=str(case), BSE_RC2_RESIDUAL_IO="TRACE",
                       BSE_RC2_CORRECTED_EVAL="1", BLENDER_MULTIRES_CCG_FULL_BATCH="1",
                       BLENDER_MULTIRES_LAYER_PRIOR_CARRY_RC2="1",
                       BLENDER_MULTIRES_LAYER_SECOND_STROKE_RC2="1",
                       BLENDER_MULTIRES_READER_CENSUS_RC2="1",
                       BSE_RC2_ORIGINAL_REHEARSAL="1")
            packet_path = folder/"carry.rc2"
            env["BSE_RC2_CARRY_EXPORT"] = str(packet_path.resolve())
            outpath, errpath = folder/"stdout.log", folder/"stderr.log"
            row = report["cases"][str(case)] = {}
            try:
                with outpath.open("wb") as out, errpath.open("wb") as err:
                    row["exit"] = subprocess.run(
                        [str(exe), "--background", "--factory-startup", "--disable-autoexec",
                         str(fixture), "--python-exit-code", "1", "--python", str(script)],
                        env=env, stdout=out, stderr=err, timeout=600).returncode
                native = folder/"q09_pending.json"
                if native.is_file():
                    row["native"] = json.loads(native.read_bytes())
                lines = outpath.read_text(encoding="utf-8", errors="replace").splitlines()
                row["rehearsal_trace"]=[s for s in lines if s.startswith((
                    "[STABLE01_RC2_REHEARSAL_", "[STABLE01_RC2_ORIGINAL_REHEARSAL_"))]
                # The ordinary pending guard completes before the separate
                # reversible writer. Preserve its independently validated
                # evidence even when a later native step refuses.
                row["evidence"] = validate_pending_evidence(
                    lines, errpath.read_text(encoding="utf-8", errors="replace"), case, uid)
                row["carry_export"] = validate_carry_export(
                    packet_path, lines, case, uid, row["evidence"], fixture_sha)
                if row["exit"] or row.get("native", {}).get("result") != "PASS" or row["native"].get("case") != case or row["native"].get("uid") != uid:
                    raise RuntimeError("Q09 pending native phase failed")
                row["original_rehearsal"]=validate_original_rehearsal(lines,case,row["evidence"])
            except (RuntimeError, ValueError, OSError, KeyError, TypeError, subprocess.TimeoutExpired) as exc:
                row["error"] = str(exc)
            if digest(fixture) != fixture_sha:
                raise RuntimeError("Corrected input fixture was modified")
        report["baseline"] = "FAIL" if any("error" in report["cases"][str(case)] for case in range(3)) else "MATCH_PRIVATE"
        report["seam"] = "FAIL" if any("error" in report["cases"][str(case)] for case in range(3,6)) else "MATCH_PRIVATE"
        report["coupled_low"] = ("MATCH_PRIVATE" if any(row.get("evidence", {}).get("coupled_low_exercised") for row in report["cases"].values()) else "NOT_EXERCISED")
        report["multilayer"] = "FAIL" if any("error" in report["cases"][str(case)] for case in (6,7)) else "MATCH_PRIVATE"
        report["preserve_other_payload_surface"] = report["multilayer"]
        report["preserve_other_layers_brush_policy"] = "NOT_EXERCISED"
        report["multilayer_low"] = ("MATCH_PRIVATE" if all(
            (report["cases"][str(case)].get("evidence", {}).get("multilayer") or {}).get("low_solver_exercised")
            for case in (6,7)) else "NOT_EXERCISED")
        report["result"] = "FAIL" if "FAIL" in (report["baseline"],report["seam"],report["multilayer"]) else "MATCH_PRIVATE"
    except (RuntimeError, ValueError, OSError, KeyError, TypeError) as exc:
        report["error"] = str(exc)
        report["result"] = "FAIL"
    finally:
        (root/"q09_pending_review.json").write_text(json.dumps(report,indent=2)+"\n",encoding="utf-8")
    return report["result"] == "MATCH_PRIVATE"


def validate_carry_import_evidence(lines, phase, receipt, baseline):
    result = {"q09_import_rollback": "ROLLED_BACK", "q09_import": "COMMITTED",
              "q09_import_reopen": "VERIFIED"}[phase]
    marker = (f"[RC2_Q09_CARRY_IMPORT] result={result} pages={receipt['pages']} "
              "scope=FILE_LOAD live_readers=0")
    imports = [s for s in lines if s.startswith("[RC2_Q09_CARRY_IMPORT]")]
    if imports != [marker]:
        raise ValueError("Missing or repeated carry file-load evidence: " + phase)
    ccgs = [s for s in lines if s.startswith("[RC2_Q09_CARRY_CCG]")]
    original = [s for s in lines if s.startswith("[RC2_Q09_CCG]")]
    if phase == "q09_import_rollback":
        expected = ("[RC2_Q09_CCG] result=MATCH samples=%s mismatch=0 axis_changed=1 "
                    "low_changed=1 outside=0 hash=%s scope=MODIFIER_CCG") % tuple(baseline)
        if ccgs or not original or any(s!=expected for s in original):
            raise ValueError("Rollback failed original surface witness")
    else:
        expected = (f"[RC2_Q09_CARRY_CCG] result=MATCH samples={receipt['samples']} "
                    "mismatch=0 scope=MODIFIER_CCG")
        if original or not ccgs or any(s!=expected for s in ccgs):
            raise ValueError("Carry reconstructed target mismatch")
    pattern = re.compile(r"^\[RC2_Q09_VIEW\] samples=(\d+) level=(\d+) session_bound=([01]) scalar=1$")
    views = [pattern.fullmatch(s) for s in lines if s.startswith("[RC2_Q09_VIEW]")]
    if (not views or any(not v or int(v[1])!=receipt["samples"] or int(v[2])!=receipt["level"] for v in views)
            or not any(v[3]=="1" for v in views)):
        raise ValueError("Carry native SculptSession view missing")
    if any(s.startswith("[RC2_Q09_MASTER]") for s in lines):
        raise ValueError("Unexpected legacy reseed")
    return dict(result=result,views=len(views),surface_checks=len(original)+len(ccgs))


def run_q09_carry_import(exe, script, fixture, pending_root, root, clean, pilot):
    root.mkdir(exist_ok=False)
    report = {"result":"INCOMPLETE","cases":{},"scope":"FILE_LOAD","live_writer":"NOT_EXERCISED"}
    try:
        pending=json.loads((pending_root/"q09_pending_review.json").read_bytes())
        baseline=pilot["phases"]["q09_seed"]["views"][0]
        source_sha=digest(fixture)
        for case in (0,1,3,4):
            receipt=pending["cases"][str(case)]["carry_export"]
            packet=pending_root/str(case)/"carry.rc2"
            folder=root/str(case)
            folder.mkdir()
            rows=report["cases"][str(case)]={}
            if receipt["result"]!="MATCH" or source_sha!=receipt["source_sha256"] or digest(packet)!=receipt["sha256"]:
                raise RuntimeError("Carry source or packet receipt mismatch")
            # A separate disposable process per phase; no reused evaluator.
            for phase in ("q09_import_rollback","q09_import","q09_import_reopen"):
                input_path=folder/"carry_published.blend" if phase=="q09_import_reopen" else fixture
                input_sha=digest(input_path)
                if phase=="q09_import_reopen" and input_sha!=rows["q09_import"]["output_sha256"]:
                    raise RuntimeError("Carry reopened output changed")
                if digest(packet)!=receipt["sha256"] or digest(fixture)!=source_sha:
                    raise RuntimeError("Carry input changed before launch")
                counts=receipt["before"] if phase=="q09_import_rollback" else receipt["after"]
                env=dict(clean,BSE_RC2_IO_ROOT=str(folder),BSE_RC2_IO_PHASE=phase,
                         BSE_RC2_CARRY_IMPORT=str(packet.resolve()),BSE_RC2_RESIDUAL_IO="TRACE",
                         BSE_RC2_CORRECTED_EVAL="1",BLENDER_MULTIRES_CCG_FULL_BATCH="1",
                         BSE_RC2_CARRY_UID=str(receipt["layer_uid"]),BSE_RC2_CARRY_LOW_COUNT=str(counts["low"]))
                if phase=="q09_import_reopen":
                    env.update(BSE_RC2_CLEAN_REBUILD="1", BLENDER_MULTIRES_READER_CENSUS_RC2="1")
                stdout,stderr=folder/(phase+".stdout.log"),folder/(phase+".stderr.log")
                row=rows[phase]={"input_sha256":input_sha,"packet_sha256":receipt["sha256"]}
                with stdout.open("wb") as out,stderr.open("wb") as err:
                    row["exit"]=subprocess.run(
                        [str(exe),"--background","--factory-startup","--disable-autoexec",
                         str(input_path),"--python-exit-code","1","--python",str(script)],
                        env=env,stdout=out,stderr=err,timeout=600).returncode
                native=folder/(phase+".json")
                if native.is_file():
                    row["native"]=json.loads(native.read_bytes())
                if (row["exit"] or row.get("native",{}).get("result")!="PASS" or
                        row["native"].get("uid")!=receipt["layer_uid"]):
                    raise RuntimeError("Native carry import phase failed: "+phase)
                lines=stdout.read_text(encoding="utf-8",errors="replace").splitlines()
                row["evidence"]=validate_carry_import_evidence(lines,phase,receipt,baseline)
                if phase=="q09_import_reopen":
                    row["clean_rebuild"]=validate_clean_rebuild_evidence(
                        lines,receipt["layer_uid"],receipt["samples"])
                if digest(input_path)!=input_sha or digest(packet)!=receipt["sha256"] or digest(fixture)!=source_sha:
                    raise RuntimeError("Carry input changed during phase")
                if phase=="q09_import":
                    row["output_sha256"]=digest(folder/"carry_published.blend")
                elif phase=="q09_import_rollback" and (folder/"carry_published.blend").exists():
                    raise RuntimeError("Rollback unexpectedly saved a candidate")
        report["result"]="PASS"
    except (RuntimeError,ValueError,OSError,KeyError,TypeError,subprocess.TimeoutExpired) as exc:
        report["error"]=str(exc)
        report["result"]="FAIL"
    finally:
        (root/"q09_carry_import_review.json").write_text(json.dumps(report,indent=2)+"\n",encoding="utf-8")
    return report["result"]=="PASS"


def validate_channel_snapshot(path, lines, expected=None):
    rows=[s for s in lines if s.startswith("[STABLE01_RC2_CHANNEL_SNAPSHOT]")]
    pattern=re.compile(r"^\[STABLE01_RC2_CHANNEL_SNAPSHOT\] result=MATCH bytes=(\d+) mask=(\d+) visibility=(\d+) colors=(\d+) faceset=(\d+) sentinels=1 authority=0$")
    if len(rows)!=1 or not (m:=pattern.fullmatch(rows[0])):
        raise ValueError("Missing or invalid materialized companion receipt")
    size,mask,visibility,colors,face=map(int,m.groups())
    if not 0<size<=32*1024*1024 or not mask or not visibility or colors<2 or not face:
        raise ValueError("Vacuous companion snapshot")
    if not path.is_file() or path.stat().st_size!=size:
        raise ValueError("Missing or wrong-sized companion bytes")
    data=path.read_bytes()
    if len(data)!=size or (expected is not None and data!=expected):
        raise ValueError("Persistent companion bytes diverged")
    return data,dict(bytes=size,sha256=digest(path),mask=mask,visibility=visibility,
                     colors=colors,face_sets=face,authority=False)


def validate_live_publication(lines, case, evidence, receipt, keep_reverse=False, shared_high=False, require_prepare=False, lean_reader=False, regional_interim=False):
    pat=re.compile(r"^\[STABLE01_RC2_LIVE_PUBLISH\] result=COMMITTED pages=(\d+) samples=(\d+) packet_exact=1 old_retired=1 pbvh_rebuilt=1 journal_cleared=1 positions_diff=0 normals_diff=0 master_diff=0 companions_diff=0 scope=DISPOSABLE_SYNTHETIC authority=0$")
    exchange=re.compile(r"^\[STABLE01_RC2_LIVE_EXCHANGE\] result=INSTALLED pages=(\d+) raw_samples=(\d+) target_exact=1 old_reader_stable=1 fault_after_high=1 authority=0$")
    end=[i for i,s in enumerate(lines) if s.startswith("[RC2_Q09_PENDING_END]")]
    installed=[(i,exchange.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_LIVE_EXCHANGE]")]
    committed=[(i,pat.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_LIVE_PUBLISH]")]
    capture=f"[STABLE01_RC2_REHEARSAL_STAGE] stage=RAW_CAPTURE samples={evidence['changed']} reference_exact=1 authority=0"
    captures=[i for i,s in enumerate(lines) if s==capture]
    view=f"[RC2_Q09_CARRY_CCG] result=MATCH samples={receipt['samples']} mismatch=0 scope=MODIFIER_CCG"
    if (case not in (0,1,3,4) or len(end)!=1 or len(captures)!=1 or len(installed)!=1 or len(committed)!=1
        or not installed[0][1] or not committed[0][1]
        or not end[0]<captures[0]<installed[0][0]<committed[0][0]
        or int(installed[0][1][1])!=evidence["pages"] or int(installed[0][1][2])!=evidence["changed"]
        or int(committed[0][1][1])!=receipt["pages"] or int(committed[0][1][2])!=receipt["samples"]
        or not any(s==view for s in lines[installed[0][0]:committed[0][0]])
        or any(s.startswith(("[STABLE01_RC2_LIVE_FATAL]", "[STABLE01_RC2_ORIGINAL_REHEARSAL_REFUSED]",
                            "[STABLE01_RC2_ORIGINAL_REHEARSAL_OUTER_REFUSED]","[STABLE01_RC2_ORIGINAL_REHEARSAL_FATAL]")) for s in lines)):
        raise ValueError("Missing or invalid native committed fixture receipt")
    escrow=re.compile(r"^\[STABLE01_RC2_LIVE_ESCROW\] result=REBOUND_NO_STORE pages=(\d+) stale_refused=1 released=1 master_diff=0 authority=0$")
    escrows=[(i,escrow.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_LIVE_ESCROW]")]
    if (len(escrows)!=1 or not escrows[0][1] or
        not installed[0][0]<escrows[0][0]<committed[0][0] or
        int(escrows[0][1][1])!=receipt["pages"] or
        not any(s==view for s in lines[installed[0][0]:escrows[0][0]])):
        raise ValueError("Missing or invalid post-rebuild escrow rebind")
    reversal=re.compile(r"^\[STABLE01_RC2_LIVE_REVERSAL\] result=(RESTORED|REINSTALLED) pages=(\d+) samples=(\d+) old_retired=1 pbvh_rebuilt=([01]) positions_diff=0 normals_diff=0 master_diff=0 companions_diff=0 journal_clean=1 authority=0$")
    reversals=[(i,reversal.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_LIVE_REVERSAL]")]
    if (len(reversals)!=2 or not all(m for _,m in reversals) or
        [m[1] for _,m in reversals]!=["RESTORED","REINSTALLED"] or
        any(int(m[2])!=receipt["pages"] or int(m[3])!=receipt["samples"] for _,m in reversals) or
        not escrows[0][0]<reversals[0][0]<reversals[1][0]<committed[0][0] or
        reversals[1][1][4]!="1" or (not keep_reverse and reversals[0][1][4]!="1") or
        not any(s==view for s in lines[reversals[0][0]:reversals[1][0]])):
        raise ValueError("Missing or invalid native clean reverse/reinstall")
    replay=f"[STABLE01_RC2_LIVE_PENDING_REPLAY] result=MATCH samples={receipt['samples']} changed={evidence['changed']} master_diff=0 pending=1 journal_empty=1 scope=SYNTHETIC_NO_BRUSH authority=0"
    replays=[(i,s) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_LIVE_PENDING_REPLAY]")]
    if (len(replays)!=1 or replays[0][1]!=replay or
        not reversals[0][0]<replays[0][0]<reversals[1][0] or
        not any(s==view for s in lines[replays[0][0]:reversals[1][0]])):
        raise ValueError("Missing or invalid synthetic pending replay")
    cycle=re.compile(r"^\[STABLE01_RC2_LIVE_REVERSAL_METRICS\] cycle_ms=(\d+\.\d+) scope=DIAGNOSTIC authority=0$")
    cycles=[(i,cycle.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_LIVE_REVERSAL_METRICS]")]
    if len(cycles)!=1 or not cycles[0][1] or not reversals[1][0]<cycles[0][0]<committed[0][0]:
        raise ValueError("Missing or invalid reversal metrics")
    cow=re.compile(r"^\[STABLE01_RC2_COW_SHADOW\] result=(MATCH|REFUSED) grids=(\d+) changed=(\d+) shared=(\d+) copied_bytes=(\d+) allocated_nodes=(\d+) shadow_ms=(\d+\.\d+) authority=0$")
    cows=[(i,cow.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_COW_SHADOW]")]
    perf=re.compile(r"^\[STABLE01_RC2_PERF_SHADOW\] d03=(EXACT|REFUSED) s08=(SCALAR_GUARD|NOT_ADMITTED) region=(EXACT|FALLBACK|NOT_ADMITTED) normals=(EXACT|FALLBACK|NOT_ADMITTED) pbvh=(MAPPED|FALLBACK|NOT_ADMITTED) targets=(\d+) raw=(\d+) normal_targets=(\d+) excluded_pos=(\d+) excluded_norm=(\d+) nodes=(\d+) elapsed_ms=(\d+\.\d+) authority=0$")
    perfs=[(i,perf.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_PERF_SHADOW]")]
    if (len(cows)!=1 or not cows[0][1] or len(perfs)!=1 or not perfs[0][1] or
        not escrows[0][0]<perfs[0][0]<reversals[0][0]<cycles[0][0]<cows[0][0]<committed[0][0]):
        raise ValueError("Missing or invalid detached performance receipts")
    detail=re.compile(r"^\[STABLE01_RC2_PERF_DETAIL\] prepared_flag=1 route=(RETAINED|FRESH|NONE) reason=([a-z_]+) stage=([a-z_]+) full_exact=([01]) seed_grids=(\d+) direct_pos_diff=(\d+) direct_norm_diff=(\d+) raw_hits=(\d+) raw_queries=(\d+) fresh_ms=(\d+\.\d+) prepare_ms=(\d+\.\d+) build_ms=(\d+\.\d+) regional_ms=(\d+\.\d+) authority=0$")
    details=[(i,detail.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_PERF_DETAIL]")]
    if len(details)!=1 or not details[0][1] or not escrows[0][0]<details[0][0]<perfs[0][0]:
        raise ValueError("Missing or invalid D03 detailed diagnostic")
    detail_row=details[0][1]
    cow_row=cows[0][1]
    perf_row=perfs[0][1]
    area=((1<<(receipt["level"]-1))+1)**2
    if cow_row[1]=="MATCH" and (int(cow_row[2])*area!=receipt["samples"] or
        int(cow_row[3])+int(cow_row[4])!=int(cow_row[2]) or
        int(cow_row[3])>receipt["pages"] or int(cow_row[5])!=int(cow_row[3])*area*12):
        raise ValueError("Invalid detached COW accounting")
    if ((perf_row[1]=="EXACT")!=(detail_row[1]=="RETAINED" and detail_row[2]=="asset_match" and detail_row[4]=="1") or
        detail_row[4]=="1" and detail_row[1]=="NONE" or
        detail_row[4]!="1" and any(perf_row[i]!="NOT_ADMITTED" for i in (3,4,5)) or
        perf_row[3]=="EXACT" and (not 0<int(perf_row[6])<=int(perf_row[7])<=receipt["samples"] or int(perf_row[9]) or int(detail_row[6]) or not int(detail_row[5]) or int(detail_row[9])<int(perf_row[7])) or
        perf_row[4]=="EXACT" and (perf_row[3]!="EXACT" or not 0<int(perf_row[8])<=receipt["samples"] or int(perf_row[10]) or int(detail_row[7])) or
        perf_row[5]=="MAPPED" and (perf_row[4]!="EXACT" or not int(perf_row[11]))):
        raise ValueError("Invalid detached regional accounting")
    apply=re.compile(r"^\[STABLE01_RC2_REGIONAL_APPLY\] phase=(REVERSE|REINSTALL) result=(EXACT|FALLBACK) positions=(\d+) normals=(\d+) nodes=(\d+) extra_pending=([01]) queue_union=(\d+) bounds_exact=([01]) gpu_upload=0 elapsed_ms=(\d+\.\d+) authority=0$")
    applies=[(i,apply.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_REGIONAL_APPLY]")]
    if (len(applies)!=2 or not all(m for _,m in applies) or
        [m[1] for _,m in applies]!=["REVERSE","REINSTALL"] or
        not perfs[0][0]<applies[0][0]<reversals[0][0]<replays[0][0]<applies[1][0]<reversals[1][0]):
        raise ValueError("Missing or invalid regional native store receipts")
    for _,m in applies:
        if m[2]=="EXACT":
            if (perf_row[3],perf_row[4],perf_row[5])!=("EXACT","EXACT","MAPPED") or int(m[3])!=int(perf_row[6]) or int(m[4])!=int(perf_row[8]) or not 0<int(m[5])<=int(m[7]) or m[8]!="1" or int(m[7])<int(m[5])+int(m[6]):
                raise ValueError("Invalid regional native store accounting")
        elif any(int(m[i]) for i in range(3,9)) or float(m[9])!=0:
            raise ValueError("Fallback cannot claim native stores")
    rebind=re.compile(r"^\[STABLE01_RC2_VIEW_REBIND\] phase=(REVERSE|REINSTALL) result=(EXACT|FALLBACK) reason=([a-z_]+) route=(RETAINED|FRESH|NONE) samples=(\d+) old_generation=(\d+) new_generation=(\d+) ccg_same=([01]) pbvh_same=([01]) numeric_same=([01]) old_retired=([01]) reverse_checked=([01]) elapsed_ms=(\d+\.\d+) authority=0$")
    rebinds=[(i,rebind.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_VIEW_REBIND]")]
    if len(rebinds)!=2 or not all(m for _,m in rebinds):
        raise ValueError("Missing or invalid view rebind receipts")
    seen_generations=set()
    for k,(i,m) in enumerate(rebinds):
        if m[1]!=applies[k][1][1] or not applies[k][0]<i<reversals[k][0]:
            raise ValueError("Out of order view rebind receipt")
        if m[2]=="EXACT":
            old,new=int(m[6]),int(m[7])
            if (applies[k][1][2]!="EXACT" or m[3]!="verified" or m[4]=="NONE" or
                int(m[5])!=receipt["samples"] or not 0<old<new or
                (old in seen_generations and not (k==1 and reversals[0][1][4]=="0" and
                     old==int(rebinds[0][1][7]))) or new in seen_generations or
                any(m[j]!="1" for j in range(8,13))):
                raise ValueError("Invalid owned reader generation exchange")
            seen_generations.update((old,new))
        elif m[4]!="NONE" or m[3]=="verified" or any(int(m[j]) for j in range(5,13)):
            raise ValueError("Refused view rebind cannot claim native exchange")
    transition=re.compile(r"^\[STABLE01_RC2_TRANSITION\] phase=(REVERSE|REINSTALL) requested_keep=([01]) route=(SAME_VIEW|FULL_REBUILD) reader_generation=(\d+) elapsed_ms=(\d+\.\d+) authority=0$")
    transitions=[(i,transition.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_TRANSITION]")]
    if len(transitions)!=2 or not all(m for _,m in transitions):
        raise ValueError("Missing or invalid transition timing receipt")
    for k,(i,m) in enumerate(transitions):
        retained=reversals[k][1][4]=="0"
        requested=keep_reverse and k==0
        rebound=rebinds[k][1][2]=="EXACT"
        if (m[1]!=applies[k][1][1] or bool(int(m[2]))!=requested or
            (m[3]=="SAME_VIEW")!=retained or retained!=(requested and rebound) or
            int(m[4])<=0 or not reversals[k][0]<i<(replays[0][0] if k==0 else cycles[0][0])):
            raise ValueError("Invalid intermediate retention route")
        if rebound:
            new=int(rebinds[k][1][7])
            if (retained and int(m[4])!=new) or (not retained and int(m[4])==new):
                raise ValueError("Wrong resulting reader generation")
    if reversals[0][1][4]=="0" and (rebinds[1][1][2]=="EXACT" and
            int(rebinds[1][1][6])!=int(transitions[0][1][4])):
        raise ValueError("Lost retained reader between transitions")
    prepare=re.compile(r"^\[STABLE01_RC2_BINDING_PREPARE\] phase=(REVERSE|REINSTALL) donor_ms=(\d+\.\d+) shared=([01]) post_retire_exact=1 authority=0$")
    prepared=[(i,prepare.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_BINDING_PREPARE]")]
    exact_rebinds=[(k,i,m) for k,(i,m) in enumerate(rebinds) if m[2]=="EXACT"]
    if require_prepare or prepared or shared_high:
        if len(prepared)!=len(exact_rebinds) or not all(m for _,m in prepared):
            raise ValueError("Missing or invalid binding prepare timing")
        for (i,m),(k,j,view_row) in zip(prepared,exact_rebinds):
            if (m[1]!=view_row[1] or bool(int(m[3]))!=shared_high or
                not applies[k][0]<i<j or float(m[2])>float(view_row[13])):
                raise ValueError("Invalid binding prepare receipt")
    lease=re.compile(r"^\[STABLE01_RC2_SHARED_HIGH\] phase=(REVERSE|REINSTALL) copied_pages=(\d+) shared_pages=(\d+) copied_bytes=(\d+) shared_bytes=(\d+) donor_ms=(\d+\.\d+) post_retire_exact=1 master_alias=0 authority=0$")
    leases=[(i,lease.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_SHARED_HIGH]")]
    if shared_high:
        if len(leases)!=len(exact_rebinds) or not all(m for _,m in leases):
            raise ValueError("Missing or invalid shared High lease receipt")
        for (i,m),(j,p),(k,_,v) in zip(leases,prepared,exact_rebinds):
            copied,shared,cb,sb=map(int,m.groups()[1:5])
            if (m[1]!=v[1] or not applies[k][0]<i<j or m[6]!=p[2] or
                not copied+shared or (cb==0)!=(copied==0) or (sb==0)!=(shared==0) or
                cb<copied*12 or sb<shared*12 or cb%12 or sb%12):
                raise ValueError("Invalid shared High accounting")
    elif leases:
        raise ValueError("Unexpected shared High lease in control")
    lean_pattern=re.compile(r"^\[STABLE01_RC2_LEAN_READER\] phase=(REVERSE|REINSTALL) legacy_pages=(\d+) legacy_bytes=(\d+) omitted_companion_bytes=(\d+) cage_shared=0 post_retire_exact=1 authority=0$")
    lean_rows=[(i,lean_pattern.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_LEAN_READER]")]
    if lean_reader:
        if not shared_high or len(lean_rows)!=len(leases) or not all(m for _,m in lean_rows):
            raise ValueError("Missing or invalid lean reader receipt")
        for (i,m),(j,p),(k,_,v) in zip(lean_rows,leases,exact_rebinds):
            pages,bytes_=int(m[2]),int(m[3])
            if (m[1]!=p[1] or not applies[k][0]<i<j or pages>int(p[3]) or
                bytes_>int(p[5]) or (pages==0)!=(bytes_==0) or bytes_<pages*12 or bytes_%12):
                raise ValueError("Invalid legacy content accounting")
    elif lean_rows:
        raise ValueError("Unexpected lean reader receipt in control")
    witness_pattern=re.compile(r"^\[STABLE01_RC2_WITNESS_COST\] phase=(REVERSE|REINSTALL) requested=([01]) route=(REGIONAL_INTERIM|FULL) capture=(\d+) interim=(\d+) retired=(\d+) capture_ms=(\d+\.\d+) interim_ms=(\d+\.\d+) retired_ms=(\d+\.\d+) exchange_ms=(\d+\.\d+) final_full_exact=1 authority=0$")
    witnesses=[(i,witness_pattern.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_WITNESS_COST]")]
    # Synthetic historical gate receipts may omit the new timing evidence;
    # every actual lane in this revision sets require_prepare.
    if require_prepare or witnesses or regional_interim:
        if len(witnesses)!=len(exact_rebinds) or not all(m for _,m in witnesses):
            raise ValueError("Missing or invalid raw witness cost")
        for (i,m),(k,j,v) in zip(witnesses,exact_rebinds):
            n=int(v[5])
            regional=m[3]=="REGIONAL_INTERIM"
            interim=int(m[5])
            if (m[1]!=v[1] or bool(int(m[2]))!=regional_interim or
                not applies[k][0]<i<j or int(m[4])!=n or int(m[6])!=n or
                (regional and (not regional_interim or not lean_reader or
                    not 0<interim<2*n or interim%2 or interim!=2*int(detail_row[9]))) or
                (not regional and interim!=2*n) or
                sum(float(m[a]) for a in range(7,11))>float(v[13])+0.00001):
                raise ValueError("Invalid raw witness coverage/cost")
    metric=re.compile(r"^\[STABLE01_RC2_LIVE_METRICS\] prepared_ms=(\d+\.\d+) rebuild_ms=(\d+\.\d+) changed_high_bytes=(\d+) layer_write_observed=1 scope=DIAGNOSTIC authority=0$")
    metrics=[(i,metric.fullmatch(s)) for i,s in enumerate(lines) if s.startswith("[STABLE01_RC2_LIVE_METRICS]")]
    expected_bytes=receipt["pages"]*((1<<(receipt["level"]-1))+1)**2*12
    if (len(metrics)!=1 or not metrics[0][1] or
        not cows[0][0]<metrics[0][0]<committed[0][0] or
        int(metrics[0][1][3])!=expected_bytes):
        raise ValueError("Missing or invalid diagnostic publication metrics")
    return dict(result="COMMITTED",scope="DISPOSABLE_SYNTHETIC",authority=False,
                pages=receipt["pages"],samples=receipt["samples"],
                prepared_ms=float(metrics[0][1][1]),rebuild_ms=float(metrics[0][1][2]),
                changed_high_bytes=expected_bytes,layer_write_observed=True,
                escrow_rebind="REBOUND_NO_STORE",clean_reverse="RESTORED",
                clean_reinstall="REINSTALLED",pending_replay="SYNTHETIC_NO_BRUSH",
                cycle_ms=float(cycles[0][1][1]),
                cow_shadow=dict(result=cow_row[1],grids=int(cow_row[2]),
                    changed=int(cow_row[3]),shared=int(cow_row[4]),copied_bytes=int(cow_row[5]),
                    allocated_nodes=int(cow_row[6]),shadow_ms=float(cow_row[7])),
                witness_cost=[dict(phase=m[1],requested=bool(int(m[2])),route=m[3],
                    captured=int(m[4]),interim_queries=int(m[5]),retired_queries=int(m[6]),
                    capture_ms=float(m[7]),interim_ms=float(m[8]),retired_ms=float(m[9]),
                    exchange_ms=float(m[10]),final_full_exact=True) for _,m in witnesses],
                binding_prepare=[dict(phase=m[1],donor_ms=float(m[2]),shared=bool(int(m[3])),
                    post_retire_exact=True) for _,m in prepared],
                lean_reader=[dict(phase=m[1],legacy_pages=int(m[2]),legacy_bytes=int(m[3]),
                    omitted_companion_bytes=int(m[4]),cage_shared=False,post_retire_exact=True)
                    for _,m in lean_rows],
                shared_high=[dict(phase=m[1],copied_pages=int(m[2]),shared_pages=int(m[3]),
                    copied_bytes=int(m[4]),shared_bytes=int(m[5]),donor_ms=float(m[6]),
                    post_retire_exact=True,master_alias=False) for _,m in leases],
                transitions=[dict(phase=m[1],requested_keep=bool(int(m[2])),route=m[3],
                    reader_generation=int(m[4]),elapsed_ms=float(m[5])) for _,m in transitions],
                view_rebind=[dict(phase=m[1],result=m[2],reason=m[3],route=m[4],
                    samples=int(m[5]),old_generation=int(m[6]),new_generation=int(m[7]),
                    ccg_same=m[8]=="1",pbvh_same=m[9]=="1",numeric_same=m[10]=="1",
                    old_retired=m[11]=="1",reverse_checked=m[12]=="1",
                    elapsed_ms=float(m[13])) for _,m in rebinds],
                regional_apply=[dict(phase=m[1],result=m[2],positions=int(m[3]),
                    normals=int(m[4]),nodes=int(m[5]),extra_pending=int(m[6]),
                    queue_union=int(m[7]),bounds_exact=m[8]=="1",gpu_upload=False,
                    elapsed_ms=float(m[9])) for _,m in applies],
                perf_detail=dict(route=detail_row[1],reason=detail_row[2],stage=detail_row[3],
                    full_exact=detail_row[4]=="1",seed_grids=int(detail_row[5]),
                    direct_pos_diff=int(detail_row[6]),direct_norm_diff=int(detail_row[7]),
                    raw_hits=int(detail_row[8]),raw_queries=int(detail_row[9]),
                    fresh_ms=float(detail_row[10]),prepare_ms=float(detail_row[11]),
                    build_ms=float(detail_row[12]),regional_ms=float(detail_row[13])),
                perf_shadow=dict(d03=perf_row[1],s08=perf_row[2],region=perf_row[3],
                    normals=perf_row[4],pbvh=perf_row[5],targets=int(perf_row[6]),
                    raw=int(perf_row[7]),normal_targets=int(perf_row[8]),
                    excluded_pos=int(perf_row[9]),excluded_norm=int(perf_row[10]),
                    nodes=int(perf_row[11]),elapsed_ms=float(perf_row[12])))


def validate_rebuild_cost(lines, transitions):
    pattern=re.compile(r"^\[STABLE01_RC2_REBUILD_COST\] phase=(REVERSE|REINSTALL) route=(SAME_VIEW|FULL_REBUILD) retire_ms=(\d+\.\d+) graph_ms=(\d+\.\d+) sculpt_ms=(\d+\.\d+) verify_ms=(\d+\.\d+) authority=0$")
    rows=[pattern.fullmatch(s) for s in lines if s.startswith("[STABLE01_RC2_REBUILD_COST]")]
    if len(rows)!=2 or len(transitions)!=2 or not all(rows):
        raise ValueError("Missing or malformed rebuild cost")
    result=[]
    for v,t in zip(rows,transitions):
        costs=dict(retire_ms=float(v[3]),graph_ms=float(v[4]),sculpt_ms=float(v[5]),verify_ms=float(v[6]))
        if (v[1]!=t["phase"] or v[2]!=t["route"] or
            (v[2]=="SAME_VIEW" and any(costs[k]!=0 for k in ("retire_ms","graph_ms","sculpt_ms"))) or
            sum(costs.values())>t["elapsed_ms"]+0.01):
            raise ValueError("Rebuild cost inconsistent with transition")
        result.append(dict(phase=v[1],route=v[2],**costs))
    return result


def validate_corrected_batch_shadow(lines, expected_samples, requested):
    pattern=re.compile(r"^\[STABLE01_RC2_CORRECTED_BATCH\] result=(SHADOW|REFUSED) points=(\d+) checked=(\d+) mismatched=(\d+) invalid=(\d+) candidate_worker_ms=(\d+\.\d+) scalar_worker_ms=(\d+\.\d+) native_map=([01]) written=(\d+) authority=0$")
    rows=[pattern.fullmatch(s) for s in lines if s.startswith("[STABLE01_RC2_CORRECTED_BATCH]")]
    if not requested:
        if rows:
            raise ValueError("Corrected batch leaked into scalar control")
        return []
    if not rows or not all(rows):
        raise ValueError("Missing or malformed corrected batch shadow")
    result=[dict(route=v[1],points=int(v[2]),checked=int(v[3]),
        mismatched=int(v[4]),invalid=int(v[5]),candidate_worker_ms=float(v[6]),
        scalar_worker_ms=float(v[7]),native_map=bool(int(v[8])),written=int(v[9])) for v in rows]
    if not all(v["route"]=="SHADOW" and 0<v["points"]==v["checked"]==v["written"]<=131072 and
               v["native_map"] and v["mismatched"]==v["invalid"]==0 for v in result):
        raise ValueError("Corrected batch shadow refused or divergent (scalar retained)")
    if not any(v["points"]==expected_samples for v in result):
        raise ValueError("Corrected batch did not cover pinned fixture extent")
    return result


def validate_s08_shadow(lines, expected_samples, requested):
    pattern=re.compile(r"^\[STABLE01_RC2_S08_SHADOW\] result=(EXACT|REFUSED) scope=SAME_EVALUATOR points=(\d+) captured=(\d+) hits=(\d+) checked=(\d+) mismatched=(\d+) raw_exact=([01]) normals_exact=([01]) capture_ms=(\d+\.\d+) replay_ms=(\d+\.\d+) verify_ms=(\d+\.\d+) authority=0$")
    rows=[pattern.fullmatch(s) for s in lines if s.startswith("[STABLE01_RC2_S08_SHADOW]")]
    if not requested:
        if rows:
            raise ValueError("S08 shadow leaked into control")
        return []
    if not rows or not all(rows):
        raise ValueError("Missing or malformed S08 shadow")
    result=[dict(route=v[1],points=int(v[2]),captured=int(v[3]),hits=int(v[4]),checked=int(v[5]),
        mismatched=int(v[6]),raw_exact=bool(int(v[7])),normals_exact=bool(int(v[8])),
        capture_ms=float(v[9]),replay_ms=float(v[10]),verify_ms=float(v[11])) for v in rows]
    if not all(v["route"]=="EXACT" and 0<v["captured"]==v["hits"]==v["checked"]<v["points"]<=131072
               and v["mismatched"]==0 and v["raw_exact"] and v["normals_exact"] for v in result):
        raise ValueError("S08 shadow refused or incomplete")
    if not any(v["points"]==expected_samples for v in result):
        raise ValueError("S08 shadow did not exercise pinned fixture extent")
    return result


def _high_require(ok, message):
    if not ok:
        raise RuntimeError(message)

_HIGH_RECEIPT_PAT = {
    "owner": re.compile(r"^\[HIGH_COW01_LAYER_OWNER\] layers=(\d+) pages=(\d+) authority=0$"),
    "installed": re.compile(r"^\[STABLE01_RC2_HIGH_INSTALLED\] copied=(\d+) shared=(\d+) authority=0$"),
    "intern": re.compile(r"^\[HIGH_COW01_PRIVATE_INTERN\] pages=(\d+) bytes=(\d+) newly_copied_bytes=(\d+) authority=0$"),
    "apply": re.compile(r"^\[STABLE01_RC2_REGIONAL_APPLY\] phase=(REVERSE|REINSTALL) .*authority=0$"),
    "lease": re.compile(r"^\[STABLE01_RC2_SHARED_HIGH\] phase=(REVERSE|REINSTALL) copied_pages=(\d+) shared_pages=(\d+) copied_bytes=(\d+) shared_bytes=(\d+) donor_ms=(\d+\.\d+) post_retire_exact=1 master_alias=0 authority=0$"),
}
_HIGH_RECEIPT_PREFIX = {
    "owner": "[HIGH_COW01_LAYER_OWNER]", "installed": "[STABLE01_RC2_HIGH_INSTALLED]",
    "intern": "[HIGH_COW01_PRIVATE_INTERN]", "apply": "[STABLE01_RC2_REGIONAL_APPLY]",
    "lease": "[STABLE01_RC2_SHARED_HIGH]",
}
def reconcile_high_receipts(log, publication):
    events = {key: [] for key in _HIGH_RECEIPT_PAT}
    for i, line in enumerate(log):
        for key, prefix in _HIGH_RECEIPT_PREFIX.items():
            if line.startswith(prefix):
                match = _HIGH_RECEIPT_PAT[key].fullmatch(line)
                _high_require(match is not None, f"Malformed {key} at line {i+1}")
                events[key].append((i, match.groups()))
    owners, installed, intern = (events[key] for key in ("owner", "installed", "intern"))
    _high_require(len(owners) == len(installed) == len(intern) and owners, "Incomplete attachment receipts")
    attachments = []
    for k, ((a, owner), (b, install), (c, data)) in enumerate(zip(owners, installed, intern)):
        layers, pages = map(int, owner)
        copied, shared = map(int, install)
        ip, ib, cb = map(int, data)
        _high_require(a < b < c and (k+1 == len(owners) or c < owners[k+1][0]), "Attachment receipts overlap")
        _high_require(layers > 0 and pages > 0 and pages == copied+shared, f"Attachment {k}: owner={pages}, installed={copied+shared}")
        _high_require(ip <= shared and (ip == 0) == (ib == 0) and ib >= ip*12 and ib%12 == 0 and
                (copied == 0) == (cb == 0) and cb >= copied*12 and cb%12 == 0, "Invalid attachment bytes")
        attachments.append(dict(index=k, owner_line=a+1, installed_line=b+1, intern_line=c+1,
                                layers=layers, pages=pages, copied_pages=copied, shared_pages=shared,
                                interned_pages=ip, interned_bytes=ib, copied_bytes=cb, phase=None))
    _high_require(len(events["apply"]) == len(events["lease"]) == len(publication["shared_high"]) == 2, "Two native rebind receipts required")
    matched = []
    for phase, (a, ap), (b, lease), saved in zip(("REVERSE", "REINSTALL"), events["apply"], events["lease"], publication["shared_high"]):
        copied, shared, cb, sb = map(int, lease[1:5])
        _high_require(ap[0] == lease[0] == saved["phase"] == phase and a < b, "Rebind phase ordering mismatch")
        _high_require((copied, shared, cb, sb) == tuple(saved[k] for k in ("copied_pages", "shared_pages", "copied_bytes", "shared_bytes")), "Saved publication differs from native receipt")
        candidates = [x for x in attachments if a < x["owner_line"]-1 and x["intern_line"]-1 < b]
        _high_require(candidates, f"{phase}: no installed donor")
        # retainer may refuse then initialize fresh donor. The final installed
        # donor in the validated apply -> retirement interval is authoritative.
        donor = candidates[-1]
        _high_require(donor["phase"] is None and (donor["copied_pages"], donor["shared_pages"], donor["copied_bytes"]) == (copied, shared, cb)
                and donor["interned_bytes"] <= sb, f"{phase}: final donor/retired reader differs")
        donor["phase"] = phase
        matched.append(donor["index"])
    return dict(attachments=attachments, matched_rebinds=matched, total_attachments=len(attachments),
                other_attachments=len(attachments)-len(matched),
                summed_interned_bytes=sum(x["interned_bytes"] for x in attachments))

def self_test_high_receipts():
    owner = "[HIGH_COW01_LAYER_OWNER] layers=2 pages=5 authority=0"
    install = "[STABLE01_RC2_HIGH_INSTALLED] copied=2 shared=3 authority=0"
    intern = "[HIGH_COW01_PRIVATE_INTERN] pages=1 bytes=12 newly_copied_bytes=24 authority=0"
    triple = [owner, install, intern]
    p = {"shared_high":[dict(phase=x,copied_pages=2,shared_pages=3,copied_bytes=24,shared_bytes=36) for x in ("REVERSE","REINSTALL")]}
    def phase(s):
        return [f"[STABLE01_RC2_REGIONAL_APPLY] phase={s} result=EXACT authority=0", *triple,
                f"[STABLE01_RC2_SHARED_HIGH] phase={s} copied_pages=2 shared_pages=3 copied_bytes=24 shared_bytes=36 donor_ms=1.000000 post_retire_exact=1 master_alias=0 authority=0"]
    log = triple + phase("REVERSE") + triple + phase("REINSTALL") + triple
    result = reconcile_high_receipts(log,p)
    _high_require(result["matched_rebinds"] == [1,3] and result["other_attachments"] == 3, "Synthetic correlation failed")
    bad = log.copy()
    bad[0] = owner.replace("pages=5","pages=6")
    try:
        reconcile_high_receipts(bad,p)
    except RuntimeError:
        pass
    else:
        raise RuntimeError("Bad logical inventory accepted")
    # Change exact donor receipt, not a non-published diagnostic.
    bad = log.copy()
    bad[6] = intern.replace("newly_copied_bytes=24","newly_copied_bytes=36")
    try:
        reconcile_high_receipts(bad,p)
    except RuntimeError:
        pass
    else:
        raise RuntimeError("Bad donor bytes accepted")
    print("PASS synthetic correlation and negative controls", flush=True)



def run_q09_live_publish_lane(exe, script, fixture, pending_root, root, clean, pilot, channel_bytes=None, keep_reverse=False, shared_high=False, lean_reader=False, regional_interim=False, corrected_batch=False, s08_shadow=False, high_intern=False):
    root.mkdir(exist_ok=False)
    report=dict(result="INCOMPLETE",scope="DISPOSABLE_SYNTHETIC",keep_reverse=keep_reverse,shared_high=shared_high,lean_reader=lean_reader,regional_interim=regional_interim,corrected_batch=corrected_batch,s08_shadow=s08_shadow,cases={})
    source_sha=digest(fixture)
    baseline=pilot["phases"]["q09_seed"]["views"][0]
    pending=json.loads((pending_root/"q09_pending_review.json").read_bytes())
    for case in (0,1,3,4):
        folder=root/str(case)
        folder.mkdir()
        row=report["cases"][str(case)]={}
        try:
            old=pending["cases"][str(case)]["carry_export"]
            baseline_packet=pending_root/str(case)/"carry.rc2"
            packet=folder/"carry.rc2"
            if old["source_sha256"]!=source_sha or digest(baseline_packet)!=old["sha256"]:
                raise ValueError("Unpinned baseline carry")
            env=dict(clean,BSE_RC2_IO_ROOT=str(folder),BSE_RC2_IO_PHASE="q09_pending",
                     BSE_RC2_PENDING_CASE=str(case),BSE_RC2_RESIDUAL_IO="TRACE",
                     BSE_RC2_CORRECTED_EVAL="1",BLENDER_MULTIRES_CCG_FULL_BATCH="1",
                     BLENDER_MULTIRES_LAYER_PRIOR_CARRY_RC2="1",BLENDER_MULTIRES_LAYER_SECOND_STROKE_RC2="1",
                     BLENDER_MULTIRES_READER_CENSUS_RC2="1",BSE_RC2_ORIGINAL_REHEARSAL="1",
                     BLENDER_MULTIRES_MASTER_GENERATIONS_T1539="1",
                     BLENDER_OPENSUBDIV_PREPARED_ASSETS_S02="1",
                     BSE_RC2_LIVE_PUBLISH="1",BSE_RC2_CARRY_EXPORT=str(packet.resolve()),
                     BSE_RC2_CARRY_IMPORT=str(packet.resolve()))
            if keep_reverse:
                env["BSE_RC2_KEEP_REVERSE_VIEW"]="1"
            if shared_high:
                env["BSE_RC2_SHARED_HIGH"]="1"
            if lean_reader:
                env["BSE_RC2_LEAN_READER"]="1"
            if high_intern:
                if not shared_high:
                    raise ValueError("High interning requires shared private reader")
                env["BSE_RC2_HIGH_INTERN"]="1"
                env["BSE_RC2_HIGH_LAYER_OWNER"]="1"
            if regional_interim:
                env["BSE_RC2_REGIONAL_INTERIM_WITNESS"]="1"
            if corrected_batch:
                env["BSE_RC2_CORRECTED_BATCH_SHADOW"]="1"
            if s08_shadow:
                env["BSE_RC2_S08_SHADOW"]="1"
            def launch(phase,source,environment):
                stdout=folder/(phase+".stdout.log")
                stderr=folder/(phase+".stderr.log")
                with stdout.open("wb") as out,stderr.open("wb") as err:
                    code=subprocess.run([str(exe),"--background","--factory-startup","--disable-autoexec",
                        str(source),"--python-exit-code","1","--python",str(script)],env=environment,
                        stdout=out,stderr=err,timeout=600).returncode
                native=folder/(phase+".json")
                result=json.loads(native.read_bytes()) if native.is_file() else {}
                if code or result.get("result")!="PASS" or result.get("uid")!=old["layer_uid"]:
                    raise RuntimeError("Live fixture phase failed: "+phase)
                return stdout.read_text(encoding="utf-8",errors="replace").splitlines(),stderr.read_text(encoding="utf-8",errors="replace")
            lines,err=launch("q09_pending",fixture,env)
            evidence=validate_pending_evidence(lines,err,case,old["layer_uid"])
            receipt=validate_carry_export(packet,lines,case,old["layer_uid"],evidence,source_sha)
            if packet.read_bytes()!=baseline_packet.read_bytes():
                raise ValueError("Live candidate differs from reversible baseline")
            row["publication"]=validate_live_publication(lines,case,evidence,receipt,keep_reverse,shared_high,True,lean_reader,regional_interim)
            row["rebuild_cost"]=validate_rebuild_cost(lines,row["publication"]["transitions"])
            if high_intern:
                correlation = reconcile_high_receipts(lines, row["publication"])
                row["high_correlation"] = correlation
                row["high_intern"] = [dict(pages=x["interned_pages"], bytes=x["interned_bytes"],
                                           newly_copied_bytes=x["copied_bytes"])
                                      for x in correlation["attachments"]]
                row["high_layer_owner"] = [dict(layers=x["layers"], pages=x["pages"],
                                                copied_pages=x["copied_pages"], shared_pages=x["shared_pages"])
                                           for x in correlation["attachments"]]
            batch_rows=validate_corrected_batch_shadow(lines,receipt["samples"],corrected_batch)
            if corrected_batch:
                row["corrected_batch"]=batch_rows
            cache_rows=validate_s08_shadow(lines,receipt["samples"],s08_shadow)
            if s08_shadow:
                if len(cache_rows)!=len(batch_rows) or any(x["points"]!=y["points"] for x,y in zip(cache_rows,batch_rows)):
                    raise ValueError("S08 shadow does not cover every batch observation")
                row["s08_shadow"]=cache_rows
            output=folder/"live_published.blend"
            row["output_sha256"]=digest(output)
            if channel_bytes is not None:
                _,row["channels"]=validate_channel_snapshot(folder/"q09_pending.channels.bin",lines,channel_bytes)
            reopen=dict(clean,BSE_RC2_IO_ROOT=str(folder),BSE_RC2_IO_PHASE="q09_import_reopen",
                        BSE_RC2_CARRY_IMPORT=str(packet.resolve()),BSE_RC2_RESIDUAL_IO="TRACE",
                        BSE_RC2_CORRECTED_EVAL="1",BLENDER_MULTIRES_CCG_FULL_BATCH="1",
                        BLENDER_MULTIRES_READER_CENSUS_RC2="1",BSE_RC2_CLEAN_REBUILD="1",
                        BSE_RC2_CARRY_UID=str(receipt["layer_uid"]),BSE_RC2_CARRY_LOW_COUNT=str(receipt["after"]["low"]))
            lines,_=launch("q09_import_reopen",output,reopen)
            validate_corrected_batch_shadow(lines,receipt["samples"],False)
            validate_s08_shadow(lines,receipt["samples"],False)
            row["reopen"]=validate_carry_import_evidence(lines,"q09_import_reopen",receipt,baseline)
            row["clean_rebuild"]=validate_clean_rebuild_evidence(lines,receipt["layer_uid"],receipt["samples"])
            if channel_bytes is not None:
                _,row["reopen_channels"]=validate_channel_snapshot(folder/"q09_import_reopen.channels.bin",lines,channel_bytes)
            if digest(output)!=row["output_sha256"] or digest(packet)!=old["sha256"] or digest(fixture)!=source_sha:
                raise ValueError("Live fixture input/output changed")
        except (RuntimeError,ValueError,OSError,KeyError,TypeError,subprocess.TimeoutExpired) as exc:
            row["error"]=str(exc)
    report["result"]="PASS" if all("error" not in row for row in report["cases"].values()) else "FAIL"
    (root/"live_review.json").write_text(json.dumps(report,indent=2)+"\n",encoding="utf-8")
    return report["result"]=="PASS"


def run_q09_live_publish(exe, script, fixture, pending_root, root, clean, pilot, channel_bytes=None):
    # Same pinned binary, same input and carry baseline, isolated processes.
    # Preserve the old directory/receipt layout for the full-rebuild lane.
    retained_root=root.with_name(root.name+"_retained")
    a=run_q09_live_publish_lane(exe,script,fixture,pending_root,root,clean,pilot,channel_bytes,False)
    b=run_q09_live_publish_lane(exe,script,fixture,pending_root,retained_root,clean,pilot,channel_bytes,True)
    result=dict(result="INCOMPLETE",full_ok=a,retained_ok=b,cases={},
                scope="PAIRED_DIAGNOSTIC",repetitions=1,order="FULL_THEN_RETAINED")
    if a and b:
        try:
            full=json.loads((root/"live_review.json").read_bytes())
            keep=json.loads((retained_root/"live_review.json").read_bytes())
            for case in ("0","1","3","4"):
                x,y=full["cases"][case],keep["cases"][case]
                p,q=x["publication"],y["publication"]
                if ((root/case/"carry.rc2").read_bytes()!=(retained_root/case/"carry.rc2").read_bytes() or
                    p["samples"]!=q["samples"] or p["pages"]!=q["pages"]):
                    raise ValueError("Paired carry/extent mismatch")
                if channel_bytes is not None:
                    for phase in ("q09_pending","q09_import_reopen"):
                        name=phase+".channels.bin"
                        if (root/case/name).read_bytes()!=(retained_root/case/name).read_bytes():
                            raise ValueError("Paired channel snapshot mismatch")
                u,v=p["transitions"][0],q["transitions"][0]
                skipped=v["route"]=="SAME_VIEW"
                result["cases"][case]=dict(avoided_intermediate_rebuild=skipped,
                    full_reverse_ms=u["elapsed_ms"],retained_reverse_ms=v["elapsed_ms"],
                    full_cycle_ms=p["cycle_ms"],retained_cycle_ms=q["cycle_ms"],
                    reverse_delta_ms=u["elapsed_ms"]-v["elapsed_ms"],
                    cycle_delta_ms=p["cycle_ms"]-q["cycle_ms"])
            result["result"]="PASS"
            result["retention_qualification"]="EXACT" if all(
                x["avoided_intermediate_rebuild"] for x in result["cases"].values()) else "FALLBACK_PRESENT"
        except (ValueError,OSError,KeyError,TypeError) as exc:
            result["error"]=str(exc)
    if result["result"]!="PASS": result["result"]="FAIL"
    (root/"paired_view_review.json").write_text(json.dumps(result,indent=2)+"\n",encoding="utf-8")
    shared_root=root.with_name(root.name+"_shared")
    shared_ok=run_q09_live_publish_lane(exe,script,fixture,pending_root,shared_root,
                                         clean,pilot,channel_bytes,True,True)
    review=dict(result="INCOMPLETE",scope="PRIVATE_READER_HIGH_LEASE",repetitions=1,
                order="FULL_THEN_RETAINED_THEN_SHARED",cases={})
    if b and shared_ok:
        try:
            control=json.loads((retained_root/"live_review.json").read_bytes())
            candidate=json.loads((shared_root/"live_review.json").read_bytes())
            for case in ("0","1","3","4"):
                p=control["cases"][case]["publication"]
                q=candidate["cases"][case]["publication"]
                if ((retained_root/case/"carry.rc2").read_bytes()!=(shared_root/case/"carry.rc2").read_bytes() or
                    p["samples"]!=q["samples"] or p["pages"]!=q["pages"]):
                    raise ValueError("Shared High carry/extent mismatch")
                if channel_bytes is not None:
                    for phase in ("q09_pending","q09_import_reopen"):
                        name=phase+".channels.bin"
                        if (retained_root/case/name).read_bytes()!=(shared_root/case/name).read_bytes():
                            raise ValueError("Shared High companion snapshot mismatch")
                matched=(len(q["shared_high"])==2 and all(x["shared_pages"]>0 for x in q["shared_high"]) and
                         len(p["binding_prepare"])==len(q["binding_prepare"])==2 and
                         p["transitions"][0]["route"]==q["transitions"][0]["route"]=="SAME_VIEW")
                review["cases"][case]=dict(qualified=matched,
                    leases=q["shared_high"],control_prepare_ms=sum(x["donor_ms"] for x in p["binding_prepare"]),
                    shared_prepare_ms=sum(x["donor_ms"] for x in q["binding_prepare"]),
                    control_cycle_ms=p["cycle_ms"],shared_cycle_ms=q["cycle_ms"])
            review["result"]="PASS"
            review["sharing_qualification"]="EXACT" if all(x["qualified"] for x in review["cases"].values()) else "FALLBACK_PRESENT"
        except (ValueError,OSError,KeyError,TypeError) as exc:
            review["error"]=str(exc)
    if review["result"]!="PASS": review["result"]="FAIL"
    (root/"shared_high_review.json").write_text(json.dumps(review,indent=2)+"\n",encoding="utf-8")
    lean_root=root.with_name(root.name+"_lean")
    lean_ok=run_q09_live_publish_lane(exe,script,fixture,pending_root,lean_root,
                                       clean,pilot,channel_bytes,True,True,True)
    lean_review=dict(result="INCOMPLETE",scope="PRIVATE_READER_CONTENT_AND_PROJECTION",
                     repetitions=1,order="FULL_RETAINED_SHARED_LEAN",cases={})
    if shared_ok and lean_ok:
        try:
            control=json.loads((shared_root/"live_review.json").read_bytes())
            candidate=json.loads((lean_root/"live_review.json").read_bytes())
            for case in ("0","1","3","4"):
                p=control["cases"][case]["publication"]
                q=candidate["cases"][case]["publication"]
                if ((shared_root/case/"carry.rc2").read_bytes()!=(lean_root/case/"carry.rc2").read_bytes() or
                    p["samples"]!=q["samples"] or p["pages"]!=q["pages"]):
                    raise ValueError("Lean reader carry/extent mismatch")
                if channel_bytes is not None:
                    for phase in ("q09_pending","q09_import_reopen"):
                        name=phase+".channels.bin"
                        if (shared_root/case/name).read_bytes()!=(lean_root/case/name).read_bytes():
                            raise ValueError("Lean reader companion snapshot mismatch")
                matched=(len(q["lean_reader"])==len(p["shared_high"])==len(q["shared_high"])==2 and
                         len(p["binding_prepare"])==len(q["binding_prepare"])==2 and
                         p["transitions"][0]["route"]==q["transitions"][0]["route"]=="SAME_VIEW")
                if matched:
                    for a_page,b_page,extra in zip(p["shared_high"],q["shared_high"],q["lean_reader"]):
                        if (a_page["copied_pages"]+a_page["shared_pages"]!=b_page["copied_pages"]+b_page["shared_pages"] or
                            a_page["copied_bytes"]+a_page["shared_bytes"]!=b_page["copied_bytes"]+b_page["shared_bytes"] or
                            a_page["copied_bytes"]-b_page["copied_bytes"]!=extra["legacy_bytes"] or
                            a_page["copied_pages"]-b_page["copied_pages"]!=extra["legacy_pages"]):
                            raise ValueError("Lean reader page accounting differs from shared control")
                    matched=all(x["legacy_pages"]>0 for x in q["lean_reader"])
                    if channel_bytes is not None:
                        matched=matched and all(x["omitted_companion_bytes"]>0 for x in q["lean_reader"])
                lean_review["cases"][case]=dict(qualified=matched,leases=q["shared_high"],
                    projection=q["lean_reader"],control_leases=p["shared_high"],
                    control_prepare_ms=sum(x["donor_ms"] for x in p["binding_prepare"]),
                    lean_prepare_ms=sum(x["donor_ms"] for x in q["binding_prepare"]),
                    control_cycle_ms=p["cycle_ms"],lean_cycle_ms=q["cycle_ms"])
            lean_review["result"]="PASS"
            lean_review["qualification"]="EXACT" if all(x["qualified"] for x in lean_review["cases"].values()) else "FALLBACK_PRESENT"
        except (ValueError,OSError,KeyError,TypeError) as exc:
            lean_review["error"]=str(exc)
    if lean_review["result"]!="PASS": lean_review["result"]="FAIL"
    (root/"lean_reader_review.json").write_text(json.dumps(lean_review,indent=2)+"\n",encoding="utf-8")
    # D/E/E/D: two independently started observations per case and lane.
    # D1 is the existing full-witness lean lane. Preserve all earlier
    # comparisons. Repeat E and D in inverse order, with pinned inputs.
    regional_root=root.with_name(root.name+"_regional_witness")
    regional_repeat=root.with_name(root.name+"_regional_witness_repeat")
    lean_repeat=root.with_name(root.name+"_lean_repeat")
    e1=run_q09_live_publish_lane(exe,script,fixture,pending_root,regional_root,
                                 clean,pilot,channel_bytes,True,True,True,True)
    e2=run_q09_live_publish_lane(exe,script,fixture,pending_root,regional_repeat,
                                 clean,pilot,channel_bytes,True,True,True,True)
    d2=run_q09_live_publish_lane(exe,script,fixture,pending_root,lean_repeat,
                                 clean,pilot,channel_bytes,True,True,True,False)
    cost=dict(result="INCOMPLETE",scope="DISPOSABLE_DIAGNOSTIC",repetitions=2,
              order="D1_E1_E2_D2",cases={})
    if lean_ok and e1 and e2 and d2:
        try:
            from statistics import median
            pairs=[(lean_root,regional_root),(lean_repeat,regional_repeat)]
            for case in ("0","1","3","4"):
                observations=[]
                for control_dir,candidate_dir in pairs:
                    x=json.loads((control_dir/"live_review.json").read_bytes())["cases"][case]["publication"]
                    y=json.loads((candidate_dir/"live_review.json").read_bytes())["cases"][case]["publication"]
                    if ((control_dir/case/"carry.rc2").read_bytes()!=(candidate_dir/case/"carry.rc2").read_bytes() or
                        x["samples"]!=y["samples"] or x["pages"]!=y["pages"]):
                        raise ValueError("Regional witness paired carry/extent mismatch")
                    if channel_bytes is not None:
                        for phase in ("q09_pending","q09_import_reopen"):
                            name=phase+".channels.bin"
                            if (control_dir/case/name).read_bytes()!=(candidate_dir/case/name).read_bytes():
                                raise ValueError("Regional witness paired channel mismatch")
                    a,b=x["witness_cost"],y["witness_cost"]
                    admitted=(len(a)==len(b)==2 and
                              all(v["route"]=="FULL" for v in a) and
                              all(v["route"]=="REGIONAL_INTERIM" for v in b) and
                              x["transitions"][0]["route"]==y["transitions"][0]["route"]=="SAME_VIEW")
                    if admitted:
                        for p,q in zip(a,b):
                            if (p["captured"]!=q["captured"] or p["retired_queries"]!=q["retired_queries"] or
                                p["phase"]!=q["phase"]):
                                raise ValueError("Regional witness weakened full boundary")
                    observations.append(dict(qualified=admitted,full_cycle_ms=x["cycle_ms"],
                        regional_cycle_ms=y["cycle_ms"],cycle_delta_ms=x["cycle_ms"]-y["cycle_ms"],
                        full_interim_queries=sum(v["interim_queries"] for v in a),
                        regional_interim_queries=sum(v["interim_queries"] for v in b),
                        full_interim_ms=sum(v["interim_ms"] for v in a),
                        regional_interim_ms=sum(v["interim_ms"] for v in b),
                        full_witness_cost=a,regional_witness_cost=b))
                cost["cases"][case]=dict(qualified=all(v["qualified"] for v in observations),
                    median_cycle_delta_ms=median(v["cycle_delta_ms"] for v in observations),
                    observations=observations)
            cost["result"]="PASS"
            cost["qualification"]="EXACT" if all(v["qualified"] for v in cost["cases"].values()) else "FALLBACK_PRESENT"
        except (ValueError,OSError,KeyError,TypeError) as exc:
            cost["error"]=str(exc)
    if cost["result"]!="PASS": cost["result"]="FAIL"
    (root/"regional_witness_review.json").write_text(json.dumps(cost,indent=2)+"\n",encoding="utf-8")
    # Separate lane after D/E; never alter paired timings or the independent reopen.
    batch_root=root.with_name(root.name+"_corrected_batch_shadow")
    batch_ok=run_q09_live_publish_lane(exe,script,fixture,pending_root,batch_root,
                                      clean,pilot,channel_bytes,True,True,True,True,True)
    cache_root=root.with_name(root.name+"_s08_shadow")
    cache_ok=run_q09_live_publish_lane(exe,script,fixture,pending_root,cache_root,
                                      clean,pilot,channel_bytes,True,True,True,True,True,True)
    return result["result"]=="PASS" and review["result"]=="PASS" and lean_review["result"]=="PASS" and cost["result"]=="PASS" and batch_ok and cache_ok


def run_q09_materialized(exe, script, prepared, root, clean):
    root.mkdir(exist_ok=False)
    report=dict(result="INCOMPLETE",scope="FILE_LOAD_AND_PRIVATE",live_writer="NOT_EXERCISED",snapshots={})
    try:
        env=dict(clean,BSE_RC2_CHANNELS="1")
        pilot_root=root/"q09"
        pending_root=root/"q09_pending"
        import_root=root/"q09_carry_import"
        if not run_q09_pilot(exe,script,prepared,pilot_root,env):
            raise RuntimeError("Materialized Q09 pilot failed")
        seed_lines=(pilot_root/"q09_prepare.stdout.log").read_text(encoding="utf-8",errors="replace").splitlines()
        if seed_lines.count("[STABLE01_RC2_CHANNEL_SEED] result=SEEDED mask=1 visibility=1 colors=2 faceset=1 authority=0")!=1:
            raise ValueError("Missing actual companion seed")
        pilot=json.loads((pilot_root/"q09_review.json").read_bytes())
        uid=pilot["phases"]["q09_seed"]["native"]["uid"]
        fixture=pilot_root/"q09_published.blend"
        if not run_q09_pending(exe,script,fixture,pending_root,env,uid):
            raise RuntimeError("Materialized private pending failed")
        if not run_q09_carry_import(exe,script,fixture,pending_root,import_root,env,pilot):
            raise RuntimeError("Materialized isolated carry failed")
        phases=[(pilot_root,"q09_seed","q09_seed.stdout.log"),
                (pilot_root,"q09_reopen","q09_reopen.stdout.log")]
        phases += [(pending_root/str(case),"q09_pending","stdout.log") for case in range(8)]
        phases += [(import_root/str(case),phase,phase+".stdout.log")
                   for case in (0,1,3,4)
                   for phase in ("q09_import_rollback","q09_import","q09_import_reopen")]
        expected=None
        for folder,phase,log in phases:
            data,receipt=validate_channel_snapshot(folder/(phase+".channels.bin"),
                (folder/log).read_text(encoding="utf-8",errors="replace").splitlines(),expected)
            if expected is None: expected=data
            report["snapshots"][str((folder/phase).relative_to(root))]=receipt
        report["live_fixture"]="PASS" if run_q09_live_publish(
            exe,script,fixture,pending_root,root/"q09_live",env,pilot,expected) else "FAIL"
        if report["live_fixture"]!="PASS":
            raise RuntimeError("Materialized live fixture failed")
        report["result"]="PASS"
    except (RuntimeError,ValueError,OSError,KeyError,TypeError,subprocess.TimeoutExpired) as exc:
        report["error"]=str(exc)
        report["result"]="FAIL"
    finally:
        (root/"materialized_review.json").write_text(json.dumps(report,indent=2)+"\n",encoding="utf-8")
    return report["result"]=="PASS"


def run_residual_io(exe, source, fixture, fixture_sha, root, high_intern_only=False):
    root.mkdir(exist_ok=False)
    report = {"result": "INCOMPLETE", "fixture_sha256": fixture_sha, "phases": {}}
    script = source / "doc/sculpt_extended/tests/rc2_residual_io_native.py"
    phases = [
        ("prepare", fixture, "TRACE", "prepared.blend"),
        ("seed", root/"prepared.blend", "SEED", "staged.blend"),
        ("reopen", root/"staged.blend", "TRACE", "copy_only.blend"),
        ("undo", root/"copy_only.blend", "TRACE", "redo.blend"),
    ]
    clean = {k:v for k,v in os.environ.items()
             if not k.upper().startswith(("BLENDER_", "BSE_", "T153", "T13_", "T15_", "T12_", "T09_", "AUDIT17_"))}
    def records(path):
        result = {"READ": [], "WRITE": []}
        pattern = re.compile(r"^\[RC2_RESIDUAL_IO_RECORD\] phase=(READ|WRITE) uid=(\d+) corner=(\d+) sample=(\d+) high=([0-9a-f,]+) low=([0-9a-f,]+)$")
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            match = pattern.fullmatch(line)
            if match:
                result[match[1]].append(match.groups()[1:])
        return result
    def headers(path):
        pattern = re.compile(r"^\[RC2_RESIDUAL_IO\] phase=(READ|WRITE) uid=(\d+) level=(\d+) count=(-?\d+) valid=([01])$")
        result = {"READ": [], "WRITE": []}
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            match = pattern.fullmatch(line)
            if match:
                result[match[1]].append(tuple(map(int, match.groups()[1:])))
        return result
    expected = None
    axis_expected = None
    try:
        if digest(fixture) != fixture_sha:
            raise RuntimeError("Input fixture hash changed")
        for phase, input_path, mode, output in phases:
            env = dict(clean, BSE_RC2_IO_ROOT=str(root), BSE_RC2_IO_PHASE=phase,
                       BSE_RC2_RESIDUAL_IO=mode)
            if high_intern_only and phase == "prepare":
                env["BSE_RC2_HIGH_INTERN_FIXTURE"] = "1"
            stdout, stderr = root/(phase+".stdout.log"), root/(phase+".stderr.log")
            row = report["phases"][phase] = {}
            with stdout.open("wb") as out, stderr.open("wb") as err:
                row["exit"] = subprocess.run(
                    [str(exe), "--background", "--factory-startup", "--disable-autoexec",
                     str(input_path), "--python-exit-code", "1", "--python", str(script)],
                    env=env, stdout=out, stderr=err, timeout=600).returncode
            result = root/(phase+".json")
            if result.is_file():
                row["native"] = json.loads(result.read_bytes())
            row["records"] = records(stdout)
            row["headers"] = headers(stdout)
            row["axis_records"], row["axis_headers"] = axis_evidence(stdout)
            row["axis_seed_count"] = stdout.read_text(
                encoding="utf-8", errors="replace").count(
                    "[RC2_AXIS_IO_SEED] rejected=4 attached=1 authority=0")
            row["background_no_stack_scopes"] = stdout.read_text(
                encoding="utf-8", errors="replace").count(
                    "[LAYER_METADATA_UNDO_SCOPE] mode=BACKGROUND_NO_STACK")
            if row["exit"] or row.get("native", {}).get("result") != "PASS":
                raise RuntimeError("Residual IO phase failed: " + phase)
            row["output_sha256"] = digest(root/output)
            if phase == "prepare":
                if any(row["records"].values()):
                    raise RuntimeError("Unexpected nonempty legacy staging")
                uid = row["native"]["uid"]
                if not row["headers"]["WRITE"] or any(
                        h[0] != uid or h[2:] != (0, 1)
                        for h in row["headers"]["WRITE"]):
                    raise RuntimeError("Prepared marker did not serialize as empty staging")
            else:
                if row["native"]["uid"] != uid:
                    raise RuntimeError("UID changed across file boundary")
                read, write = row["records"]["READ"], row["records"]["WRITE"]
                if phase == "seed":
                    if stdout.read_text(encoding="utf-8", errors="replace").count(
                            "[RC2_RESIDUAL_IO_SEED] rejected=4 attached=1 authority=0") != 1:
                        raise RuntimeError("Missing unique native seed and negative tests")
                    if len(read) != 1:
                        raise RuntimeError("Expected one seed record")
                    expected = read[0]
                    if (int(expected[0]) != uid or int(expected[1]) <= 0 or
                            expected[2] != "0" or expected[4] != "33000000,b2800000,00000000"):
                        raise RuntimeError("Unexpected seed bits")
                    if len(write) < 2:
                        raise RuntimeError("Copy did not serialize both owners")
                if phase == "reopen" and (len(read) != 2 or not write):
                    raise RuntimeError("Missing source/copy file records")
                if phase == "undo" and (len(read) < 3 or not write):
                    raise RuntimeError("Memfile read witnesses not exercised")
                if any(len(row["headers"][key]) != len(row["records"][key]) or
                       any(h[0] != uid or h[2:] != (1, 1) for h in row["headers"][key])
                       for key in ("READ", "WRITE")):
                    raise RuntimeError("Invalid or missing staged owner header: " + phase)
                if not read or not write or any(r != expected for r in read + write):
                    raise RuntimeError("Staging bitwise mismatch: " + phase)
            axis_expected = validate_axis_phase(phase, uid, row, axis_expected)
        if digest(fixture) != fixture_sha:
            raise RuntimeError("Input fixture was modified")
        report["q08_io"] = "PASS"
        report["q09_pilot"] = "PASS" if run_q09_pilot(
            exe, script, root/"prepared.blend", root/"q09", clean) else "FAIL"
        if report["q09_pilot"] != "PASS":
            raise RuntimeError("Q09 original-owner/CCG pilot failed")
        pilot = json.loads((root/"q09/q09_review.json").read_bytes())
        pending_uid = pilot["phases"]["q09_seed"]["native"]["uid"]
        report["q09_pending"] = "MATCH_PRIVATE" if run_q09_pending(
            exe, script, root/"q09/q09_published.blend", root/"q09_pending", clean, pending_uid) else "FAIL"
        report["q09_brush_stroke"] = "NOT_EXERCISED"
        if high_intern_only:
            self_test_high_receipts()
            if report["q09_pending"] != "MATCH_PRIVATE":
                raise RuntimeError("High interning pending baseline failed")
            off = root/"high_intern_off"
            on = root/"high_intern_on"
            shared_fixture = root/"q09/q09_published.blend"
            for target, enabled in ((off, False), (on, True)):
                if not run_q09_live_publish_lane(
                    exe, script, shared_fixture, root/"q09_pending", target,
                    clean, pilot, keep_reverse=True, shared_high=True,
                    lean_reader=True, high_intern=enabled):
                    raise RuntimeError("High interning lane failed: " + target.name)
            a = json.loads((off/"live_review.json").read_bytes())
            b = json.loads((on/"live_review.json").read_bytes())
            report["high_intern"] = {}
            total = 0
            for case in ("0","1","3","4"):
                x, y = a["cases"][case], b["cases"][case]
                p, q = x["publication"], y["publication"]
                if ((off/case/"carry.rc2").read_bytes() != (on/case/"carry.rc2").read_bytes() or
                    p["samples"] != q["samples"] or p["pages"] != q["pages"]):
                    raise RuntimeError("High interning cross-lane carry/extent mismatch")
                if len(p["shared_high"]) != 2 or len(q["shared_high"]) != 2:
                    raise RuntimeError("High interning requires two exact rebinds")
                for left, right in zip(p["shared_high"], q["shared_high"]):
                    for key in ("pages", "bytes"):
                        if left["copied_"+key]+left["shared_"+key] != right["copied_"+key]+right["shared_"+key]:
                            raise RuntimeError("High interning logical inventory mismatch")
                rows = y["high_intern"]
                correlation = y["high_correlation"]
                if len(correlation["matched_rebinds"]) != 2:
                    raise RuntimeError("Two phase-correlated High rebinds required")
                total += sum(row["bytes"] for row in rows)
                report["high_intern"][case] = dict(off=p["shared_high"], on=q["shared_high"], intern=rows,
                                                   layer_owner=y["high_layer_owner"], correlation=correlation)
            report["high_intern_summed_avoided_copy_bytes"] = total
            report["high_intern_scope"] = "BOUNDED_PRIVATE_READER_NOT_PROCESS_MEMORY"
            report["high_intern_benefit"] = "OBSERVED" if total else "NO_GAIN_OBSERVED"
            if digest(fixture) != fixture_sha:
                raise RuntimeError("Input fixture was modified")
            report["result"] = "PASS"
            return True
        if report["q09_pending"] == "MATCH_PRIVATE":
            report["q09_carry_import"] = "PASS" if run_q09_carry_import(
                exe,script,root/"q09/q09_published.blend",root/"q09_pending",
                root/"q09_carry_import",clean,pilot) else "FAIL"
        else:
            report["q09_carry_import"] = "NOT_ADMITTED"
        if report["q09_pending"]=="MATCH_PRIVATE":
            report["q09_live_fixture"]="PASS" if run_q09_live_publish(
                exe,script,root/"q09/q09_published.blend",root/"q09_pending",
                root/"q09_live",clean,pilot) else "FAIL"
        else:
            report["q09_live_fixture"]="NOT_ADMITTED"
        # Independent materialized branch: a failed ordinary rehearsal
        # must not suppress the companion fixture's native evidence.
        report["q09_materialized"] = "PASS" if run_q09_materialized(
            exe,script,root/"prepared.blend",root/"q09_materialized",clean) else "FAIL"
        if report["q09_pending"] != "MATCH_PRIVATE":
            raise RuntimeError("Q09 synthetic pending candidate/guard qualification failed")
        if report["q09_carry_import"] != "PASS":
            raise RuntimeError("Q09 isolated carry persistence qualification failed")
        if report["q09_materialized"] != "PASS":
            raise RuntimeError("Materialized companion campaign failed")
        if report["q09_live_fixture"]!="PASS":
            raise RuntimeError("Ordinary live fixture failed")
        report["q09_clean_rebuild"] = "MATCH"  # baseline + four imported reopens required by sub-runners
        report["q09_live_writer"] = "NOT_EXERCISED"
        report["q09_live_rollback"] = "NOT_EXERCISED"
        report["q09_sculpt_undo_begin"] = "REFUSED"  # protected case 2 in both campaigns
        report["q09_sculpt_undo"] = "NOT_EXERCISED"  # no successful stroke Undo/Redo
        report["result"] = "PASS"
    except (RuntimeError, ValueError, OSError, subprocess.TimeoutExpired) as exc:
        report["error"] = str(exc)
    finally:
        (root/"residual_io_review.json").write_text(json.dumps(report, indent=2)+"\n",
                                                     encoding="utf-8")
    return report["result"] == "PASS"
