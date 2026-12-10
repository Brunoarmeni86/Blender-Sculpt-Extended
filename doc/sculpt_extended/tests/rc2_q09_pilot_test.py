"""Q09 runner admission tests without a Blender executable."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from rc2_residual_io_runner import run_q09_pilot, validate_pending_evidence, validate_carry_export, validate_carry_import_evidence, validate_clean_rebuild_evidence
import struct
from rc2_residual_io_runner import validate_channel_snapshot, validate_original_rehearsal


from rc2_residual_io_runner import validate_live_publication, validate_corrected_batch_shadow, validate_rebuild_cost, validate_s08_shadow


class CorrectedBatchGate(unittest.TestCase):
    def test_full_fixture_and_control(self):
        row="[STABLE01_RC2_CORRECTED_BATCH] result=SHADOW points=93636 checked=93636 mismatched=0 invalid=0 candidate_worker_ms=1.000000 scalar_worker_ms=2.000000 native_map=1 written=93636 authority=0"
        self.assertEqual(validate_corrected_batch_shadow([row],93636,True)[0]["checked"],93636)
        self.assertEqual(validate_corrected_batch_shadow([],93636,False),[])
        for bad in ([],[row.replace("93636","81")],
                    [row.replace("checked=93636","checked=1")],
                    [row.replace("mismatched=0","mismatched=1")],
                    [row.replace("invalid=0","invalid=1")],
                    [row.replace("result=SHADOW","result=REFUSED")],
                    [row.replace("native_map=1","native_map=0")],
                    [row.replace("written=93636","written=1")],
                    [row.replace("authority=0","authority=1")]):
            with self.assertRaises(ValueError):
                validate_corrected_batch_shadow(bad,93636,True)
        with self.assertRaises(ValueError):
            validate_corrected_batch_shadow([row],93636,False)


class S08ShadowGate(unittest.TestCase):
    def test_exact_complete_and_control(self):
        row="[STABLE01_RC2_S08_SHADOW] result=EXACT scope=SAME_EVALUATOR points=93636 captured=71524 hits=71524 checked=71524 mismatched=0 raw_exact=1 normals_exact=1 capture_ms=30.000000 replay_ms=15.000000 verify_ms=60.000000 authority=0"
        self.assertEqual(validate_s08_shadow([row],93636,True)[0]["hits"],71524)
        self.assertEqual(validate_s08_shadow([],93636,False),[])
        for bad in ([],[row.replace("points=93636","points=93637")],
                    [row.replace("hits=71524","hits=0")],
                    [row.replace("checked=71524","checked=1")],
                    [row.replace("mismatched=0","mismatched=1")],
                    [row.replace("raw_exact=1","raw_exact=0")],
                    [row.replace("normals_exact=1","normals_exact=0")],
                    [row.replace("result=EXACT","result=REFUSED")],
                    [row.replace("authority=0","authority=1")]):
            with self.assertRaises(ValueError):
                validate_s08_shadow(bad,93636,True)
        with self.assertRaises(ValueError):
            validate_s08_shadow([row],93636,False)


class RebuildCostGate(unittest.TestCase):
    def test_route_and_time_budget(self):
        same="[STABLE01_RC2_REBUILD_COST] phase=REVERSE route=SAME_VIEW retire_ms=0.000000 graph_ms=0.000000 sculpt_ms=0.000000 verify_ms=1.000000 authority=0"
        full="[STABLE01_RC2_REBUILD_COST] phase=REINSTALL route=FULL_REBUILD retire_ms=1.000000 graph_ms=2.000000 sculpt_ms=3.000000 verify_ms=4.000000 authority=0"
        transitions=[dict(phase="REVERSE",route="SAME_VIEW",elapsed_ms=2.0),
                     dict(phase="REINSTALL",route="FULL_REBUILD",elapsed_ms=12.0)]
        self.assertEqual(validate_rebuild_cost([same,full],transitions)[1]["graph_ms"],2.0)
        for bad in ([same],[full,same],[same.replace("graph_ms=0.000000","graph_ms=0.100000"),full],
                    [same,full.replace("graph_ms=2.000000","graph_ms=20.000000")]):
            with self.assertRaises(ValueError):
                validate_rebuild_cost(bad,transitions)


class LivePublicationGate(unittest.TestCase):
    def test_strict_committed_fixture(self):
        evidence=dict(pages=1,changed=1)
        receipt=dict(pages=1,samples=93636,level=4)
        rows=["[RC2_Q09_PENDING_END]",
              "[STABLE01_RC2_REHEARSAL_STAGE] stage=RAW_CAPTURE samples=1 reference_exact=1 authority=0",
              "[STABLE01_RC2_LIVE_EXCHANGE] result=INSTALLED pages=1 raw_samples=1 target_exact=1 old_reader_stable=1 fault_after_high=1 authority=0",
              "[RC2_Q09_CARRY_CCG] result=MATCH samples=93636 mismatch=0 scope=MODIFIER_CCG",
              "[STABLE01_RC2_LIVE_ESCROW] result=REBOUND_NO_STORE pages=1 stale_refused=1 released=1 master_diff=0 authority=0",
              "[STABLE01_RC2_LIVE_REVERSAL] result=RESTORED pages=1 samples=93636 old_retired=1 pbvh_rebuilt=1 positions_diff=0 normals_diff=0 master_diff=0 companions_diff=0 journal_clean=1 authority=0",
              "[STABLE01_RC2_LIVE_PENDING_REPLAY] result=MATCH samples=93636 changed=1 master_diff=0 pending=1 journal_empty=1 scope=SYNTHETIC_NO_BRUSH authority=0",
              "[RC2_Q09_CARRY_CCG] result=MATCH samples=93636 mismatch=0 scope=MODIFIER_CCG",
              "[STABLE01_RC2_LIVE_REVERSAL] result=REINSTALLED pages=1 samples=93636 old_retired=1 pbvh_rebuilt=1 positions_diff=0 normals_diff=0 master_diff=0 companions_diff=0 journal_clean=1 authority=0",
              "[STABLE01_RC2_LIVE_REVERSAL_METRICS] cycle_ms=40.000000 scope=DIAGNOSTIC authority=0",
              "[STABLE01_RC2_COW_SHADOW] result=MATCH grids=1156 changed=1 shared=1155 copied_bytes=972 allocated_nodes=12 shadow_ms=10.000000 authority=0",
              "[STABLE01_RC2_PERF_DETAIL] prepared_flag=1 route=RETAINED reason=asset_match stage=complete full_exact=1 seed_grids=4 direct_pos_diff=0 direct_norm_diff=0 raw_hits=50 raw_queries=500 fresh_ms=10.000000 prepare_ms=2.000000 build_ms=8.000000 regional_ms=4.000000 authority=0",
              "[STABLE01_RC2_PERF_SHADOW] d03=EXACT s08=SCALAR_GUARD region=EXACT normals=EXACT pbvh=MAPPED targets=324 raw=400 normal_targets=500 excluded_pos=0 excluded_norm=0 nodes=2 elapsed_ms=20.000000 authority=0",
              "[STABLE01_RC2_LIVE_METRICS] prepared_ms=12.000000 rebuild_ms=20.000000 changed_high_bytes=972 layer_write_observed=1 scope=DIAGNOSTIC authority=0",
              "[STABLE01_RC2_LIVE_PUBLISH] result=COMMITTED pages=1 samples=93636 packet_exact=1 old_retired=1 pbvh_rebuilt=1 journal_cleared=1 positions_diff=0 normals_diff=0 master_diff=0 companions_diff=0 scope=DISPOSABLE_SYNTHETIC authority=0"]
        # The candidate is now qualified before either native reversal.
        detail,perf=rows[11:13]
        apply_reverse="[STABLE01_RC2_REGIONAL_APPLY] phase=REVERSE result=EXACT positions=324 normals=500 nodes=2 extra_pending=1 queue_union=3 bounds_exact=1 gpu_upload=0 elapsed_ms=3.000000 authority=0"
        apply_redo=apply_reverse.replace("phase=REVERSE","phase=REINSTALL")
        rows=rows[:5]+[detail,perf,apply_reverse]+rows[5:7]+[apply_redo]+rows[7:11]+rows[13:]
        def with_rebinds(items):
            result=[]
            for row in items:
                result.append(row)
                if row.startswith("[STABLE01_RC2_REGIONAL_APPLY]"):
                    phase="REVERSE" if "phase=REVERSE" in row else "REINSTALL"
                    old,new=(1,2) if phase=="REVERSE" else (3,4)
                    if "result=EXACT" in row:
                        result.append(f"[STABLE01_RC2_VIEW_REBIND] phase={phase} result=EXACT reason=verified route=RETAINED samples=93636 old_generation={old} new_generation={new} ccg_same=1 pbvh_same=1 numeric_same=1 old_retired=1 reverse_checked=1 elapsed_ms=4.000000 authority=0")
                    else:
                        result.append(f"[STABLE01_RC2_VIEW_REBIND] phase={phase} result=FALLBACK reason=regional_not_applied route=NONE samples=0 old_generation=0 new_generation=0 ccg_same=0 pbvh_same=0 numeric_same=0 old_retired=0 reverse_checked=0 elapsed_ms=0.100000 authority=0")
                if row.startswith("[STABLE01_RC2_LIVE_REVERSAL]"):
                    phase="REVERSE" if "result=RESTORED" in row else "REINSTALL"
                    gen=3 if phase=="REVERSE" else 5
                    result.append(f"[STABLE01_RC2_TRANSITION] phase={phase} requested_keep=0 route=FULL_REBUILD reader_generation={gen} elapsed_ms=20.000000 authority=0")
            return result
        def validate(items,case,evidence,receipt):
            return validate_live_publication(with_rebinds(items),case,evidence,receipt)
        result=validate(rows,0,evidence,receipt)
        self.assertEqual([x["result"] for x in result["view_rebind"]],["EXACT","EXACT"])
        complete=with_rebinds(rows)
        retained=[]
        for row in complete:
            if row.startswith("[STABLE01_RC2_LIVE_REVERSAL] result=RESTORED"):
                row=row.replace("pbvh_rebuilt=1","pbvh_rebuilt=0")
            elif row.startswith("[STABLE01_RC2_TRANSITION] phase=REVERSE"):
                row=row.replace("requested_keep=0 route=FULL_REBUILD reader_generation=3",
                                "requested_keep=1 route=SAME_VIEW reader_generation=2")
            elif row.startswith("[STABLE01_RC2_VIEW_REBIND] phase=REINSTALL"):
                row=row.replace("old_generation=3","old_generation=2")
            retained.append(row)
        self.assertEqual(validate_live_publication(retained,0,evidence,receipt,True)["transitions"][0]["route"],"SAME_VIEW")
        shared=[]
        for row in retained:
            if row.startswith("[STABLE01_RC2_VIEW_REBIND]"):
                phase="REVERSE" if "phase=REVERSE" in row else "REINSTALL"
                shared.append(f"[STABLE01_RC2_SHARED_HIGH] phase={phase} copied_pages=1 shared_pages=3 copied_bytes=972 shared_bytes=2916 donor_ms=2.000000 post_retire_exact=1 master_alias=0 authority=0")
                shared.append(f"[STABLE01_RC2_BINDING_PREPARE] phase={phase} donor_ms=2.000000 shared=1 post_retire_exact=1 authority=0")
                shared.append(f"[STABLE01_RC2_WITNESS_COST] phase={phase} requested=0 route=FULL capture={receipt['samples']} interim={2*receipt['samples']} retired={receipt['samples']} capture_ms=0.010000 interim_ms=0.010000 retired_ms=0.010000 exchange_ms=0.010000 final_full_exact=1 authority=0")
            shared.append(row)
        self.assertEqual(len(validate_live_publication(shared,0,evidence,receipt,True,True,True)["shared_high"]),2)
        lean=[]
        for row in shared:
            if row.startswith("[STABLE01_RC2_SHARED_HIGH]"):
                phase="REVERSE" if "phase=REVERSE" in row else "REINSTALL"
                lean.append(f"[STABLE01_RC2_LEAN_READER] phase={phase} legacy_pages=2 legacy_bytes=1944 omitted_companion_bytes=640 cage_shared=0 post_retire_exact=1 authority=0")
            lean.append(row)
        self.assertEqual(len(validate_live_publication(lean,0,evidence,receipt,True,True,True,True)["lean_reader"]),2)
        raw_queries=int(next(row.split("raw_queries=")[1].split()[0] for row in lean if row.startswith("[STABLE01_RC2_PERF_DETAIL]")))
        regional=[row.replace("requested=0 route=FULL","requested=1 route=REGIONAL_INTERIM").replace(
                    f"interim={2*receipt['samples']} ",f"interim={2*raw_queries} ")
                  if row.startswith("[STABLE01_RC2_WITNESS_COST]") else row for row in lean]
        self.assertEqual(len(validate_live_publication(regional,0,evidence,receipt,True,True,True,True,True)["witness_cost"]),2)
        for bad in ([row.replace(f"retired={receipt['samples']} ", "retired=1 ") if row.startswith("[STABLE01_RC2_WITNESS_COST]") else row for row in regional],
                    [row.replace(f"interim={2*raw_queries} ", "interim=1 ") if row.startswith("[STABLE01_RC2_WITNESS_COST]") else row for row in regional],
                    [row.replace("final_full_exact=1","final_full_exact=0") if row.startswith("[STABLE01_RC2_WITNESS_COST]") else row for row in regional],
                    [row for row in regional if not row.startswith("[STABLE01_RC2_WITNESS_COST]")]):
            with self.assertRaises(ValueError):
                validate_live_publication(bad,0,evidence,receipt,True,True,True,True,True)
        for bad in ([row.replace("legacy_pages=2","legacy_pages=4") if row.startswith("[STABLE01_RC2_LEAN_READER]") else row for row in lean],
                    [row.replace("legacy_bytes=1944","legacy_bytes=0") if row.startswith("[STABLE01_RC2_LEAN_READER]") else row for row in lean],
                    [row.replace("cage_shared=0","cage_shared=1") if row.startswith("[STABLE01_RC2_LEAN_READER]") else row for row in lean],
                    [row for row in lean if not row.startswith("[STABLE01_RC2_LEAN_READER]")]):
            with self.assertRaises(ValueError):
                validate_live_publication(bad,0,evidence,receipt,True,True,True,True)
        with self.assertRaises(ValueError):
            validate_live_publication(lean,0,evidence,receipt,True,True,True)
        for bad in ([row.replace("master_alias=0","master_alias=1") if row.startswith("[STABLE01_RC2_SHARED_HIGH]") else row for row in shared],
                    [row.replace("shared_bytes=2916","shared_bytes=0") if row.startswith("[STABLE01_RC2_SHARED_HIGH]") else row for row in shared],
                    [row for row in shared if not row.startswith("[STABLE01_RC2_BINDING_PREPARE]")]):
            with self.assertRaises(ValueError):
                validate_live_publication(bad,0,evidence,receipt,True,True,True)
        with self.assertRaises(ValueError):
            validate_live_publication(retained,0,evidence,receipt)
        for bad in ([row.replace("reader_generation=2","reader_generation=3") if row.startswith("[STABLE01_RC2_TRANSITION] phase=REVERSE") else row for row in retained],
                    [row.replace("old_generation=2","old_generation=3") if row.startswith("[STABLE01_RC2_VIEW_REBIND] phase=REINSTALL") else row for row in retained],
                    [row.replace("pbvh_rebuilt=1","pbvh_rebuilt=0") if row.startswith("[STABLE01_RC2_LIVE_REVERSAL] result=REINSTALLED") else row for row in retained],
                    [row for row in retained if not row.startswith("[STABLE01_RC2_TRANSITION] phase=REVERSE")]):
            with self.assertRaises(ValueError):
                validate_live_publication(bad,0,evidence,receipt,True)
        k=next(i for i,row in enumerate(complete) if row.startswith("[STABLE01_RC2_VIEW_REBIND]"))
        for bad in (complete[:k]+complete[k+1:],complete+[complete[k]],
                    complete[:k]+[complete[k].replace("numeric_same=1","numeric_same=0")]+complete[k+1:],
                    complete[:k]+[complete[k].replace("new_generation=2","new_generation=1")]+complete[k+1:],
                    complete[:k]+[complete[k].replace("old_retired=1","old_retired=0")]+complete[k+1:],
                    complete[:k]+[complete[k].replace("reverse_checked=1","reverse_checked=0")]+complete[k+1:]):
            with self.assertRaises(ValueError):
                validate_live_publication(bad,0,evidence,receipt)
        self.assertEqual(result["result"],"COMMITTED")
        self.assertEqual([x["result"] for x in result["regional_apply"]],["EXACT","EXACT"])
        fallback=rows.copy()
        fallback[5]=fallback[5].replace("route=RETAINED reason=asset_match","route=FRESH reason=prepared_assets_absent")
        fallback[6]=fallback[6].replace("d03=EXACT","d03=REFUSED")
        self.assertEqual(validate(fallback,0,evidence,receipt)["perf_detail"]["route"],"FRESH")
        no_stores=rows.copy()
        for k,phase in ((7,"REVERSE"),(10,"REINSTALL")):
            no_stores[k]=f"[STABLE01_RC2_REGIONAL_APPLY] phase={phase} result=FALLBACK positions=0 normals=0 nodes=0 extra_pending=0 queue_union=0 bounds_exact=0 gpu_upload=0 elapsed_ms=0.000000 authority=0"
        self.assertEqual(validate(no_stores,0,evidence,receipt)["regional_apply"][0]["result"],"FALLBACK")
        # Every unique receipt must exist exactly once.
        for k in range(len(rows)):
            if rows[k].startswith("[RC2_Q09_CARRY_CCG]"):
                continue
            with self.assertRaises(ValueError):
                validate(rows[:k]+rows[k+1:],0,evidence,receipt)
            with self.assertRaises(ValueError):
                validate(rows+[rows[k]],0,evidence,receipt)
        for k,src,dst in (
            (4,"stale_refused=1","stale_refused=0"),
            (4,"pages=1","pages=2"),
            (5,"prepared_flag=1","prepared_flag=0"),
            (5,"full_exact=1","full_exact=0"),
            (5,"direct_pos_diff=0","direct_pos_diff=1"),
            (5,"route=RETAINED","route=FRESH"),
            (6,"excluded_pos=0","excluded_pos=1"),
            (7,"queue_union=3","queue_union=1"),
            (7,"bounds_exact=1","bounds_exact=0"),
            (7,"gpu_upload=0","gpu_upload=1"),
            (7,"positions=324","positions=325"),
            (8,"master_diff=0","master_diff=1"),
            (9,"journal_empty=1","journal_empty=0"),
            (9,"changed=1","changed=2"),
            (10,"phase=REINSTALL","phase=REVERSE"),
            (12,"REINSTALLED","RESTORED"),
            (14,"copied_bytes=972","copied_bytes=0"),
            (15,"changed_high_bytes=972","changed_high_bytes=0"),
            (16,"old_retired=1","old_retired=0"),
            (16,"journal_cleared=1","journal_cleared=0")):
            self.assertIn(src,rows[k])
            bad=rows.copy()
            bad[k]=bad[k].replace(src,dst)
            with self.assertRaises(ValueError):
                validate(bad,0,evidence,receipt)
        with self.assertRaises(ValueError):
            validate(rows[:7]+[rows[8],rows[7]]+rows[9:],0,evidence,receipt)
        with self.assertRaises(ValueError):
            validate(rows+["[STABLE01_RC2_LIVE_FATAL] reason=regional_apply authority=0"],0,evidence,receipt)
        with self.assertRaises(ValueError):
            validate(rows,2,evidence,receipt)


class OriginalRehearsalGate(unittest.TestCase):
    def test_actual_restore_required(self):
        end="[RC2_Q09_PENDING_END]"
        owner="[STABLE01_RC2_OWNED_EVALUATOR] result=BOUND logical_bytes=1024 cage_owned=1 layers_owned=1 authority=0"
        capture="[STABLE01_RC2_REHEARSAL_STAGE] stage=RAW_CAPTURE samples=1 reference_exact=1 authority=0"
        marker=("[STABLE01_RC2_ORIGINAL_REHEARSAL] result=RESTORED pages=1 raw_samples=1 "
                "fault_after_high=1 target_exact=1 old_reader_stable=1 restored=1 "
                "master_stores=1 live_commit=0 authority=0")
        final=("[STABLE01_RC2_ORIGINAL_REHEARSAL_END] result=MATCH pending=1 "
               "master_diff=0 live_diff=0 pbvh_same=1 revisions_same=1 authority=0")
        evidence=dict(pages=1,changed=1)
        self.assertEqual(validate_original_rehearsal([owner,end,capture,marker,final],0,evidence)["result"],"RESTORED")
        self.assertEqual(validate_original_rehearsal([end],2,evidence)["result"],"NOT_ADMITTED")
        for bad in ([end,marker],[marker,end,final],[end,marker,marker,final],
                    [end,marker.replace("restored=1","restored=0"),final],
                    [end,marker.replace("master_stores=1","master_stores=0"),final],
                    [end,marker.replace("live_commit=0","live_commit=1"),final],
                    [end,marker,final.replace("pending=1","pending=0")],
                    [end,marker,final,"[STABLE01_RC2_ORIGINAL_REHEARSAL_REFUSED] reason=forward_reference authority=0"],
                    [end,marker,final,"[STABLE01_RC2_ORIGINAL_REHEARSAL_OUTER_REFUSED] reason=exchange_refused authority=0"]):
            with self.assertRaises(ValueError):
                # Keep the new independent baseline for the old negative cases.
                validate_original_rehearsal([owner,capture,*bad],0,evidence)
        for bad in ([end,capture,marker,final], [owner,end,marker,final],
                    [owner,end,capture.replace("reference_exact=1","reference_exact=0"),marker,final],
                    [owner,end,capture,marker,final.replace("pending=1","pending=0")]):
            with self.assertRaises(ValueError):
                validate_original_rehearsal(bad,0,evidence)
        with self.assertRaises(ValueError):
            validate_original_rehearsal([end,marker,final],6,evidence)


class MaterializedChannelGate(unittest.TestCase):
    def test_exact_persistent_bytes(self):
        marker=("[STABLE01_RC2_CHANNEL_SNAPSHOT] result=MATCH bytes=4 mask=1 "
                "visibility=1 colors=2 faceset=1 sentinels=1 authority=0")
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/"snapshot.bin"
            path.write_bytes(b"abcd")
            data,receipt=validate_channel_snapshot(path,[marker])
            self.assertEqual(data,b"abcd")
            self.assertFalse(receipt["authority"])
            self.assertEqual(validate_channel_snapshot(path,[marker],data)[0],data)
            for bad in ([],[marker,marker],[marker.replace("mask=1","mask=0")],
                        [marker.replace("visibility=1","visibility=0")],
                        [marker.replace("colors=2","colors=1")],
                        [marker.replace("faceset=1","faceset=0")],
                        [marker.replace("authority=0","authority=1")]):
                with self.assertRaises(ValueError):
                    validate_channel_snapshot(path,bad,data)
            path.write_bytes(b"abce")
            with self.assertRaises(ValueError):
                validate_channel_snapshot(path,[marker],data)


MASTER = ("[RC2_Q09_MASTER] result=COMMITTED pages=1 axis=1 low=1 corner=11 "
          "uid=7 level=4 high_sample=10 low_sample=11 live_readers=0 scope=FILE_LOAD")
VIEW = ("[RC2_Q09_CCG] result=MATCH samples=93636 mismatch=0 axis_changed=1 "
        "low_changed=1 outside=0 hash=1234567890abcdef scope=MODIFIER_CCG")


PUBLISHED = "[RC2_Q09_VIEW] samples=93636 level=4 session_bound=1 scalar=1"
CLEAN_REBUILD = ("[STABLE01_RC2_CLEAN_REBUILD] result=MATCH uid=7 samples=93636 "
                 "old_after_pbvh=1 old_after_rebuild=0 generation_changed=1 "
                 "registry_complete=1 pbvh_rebuilt=1 positions_diff=0 normals_diff=0 "
                 "master_diff=0 mask_grids=0 visibility_grids=0 color_grids=0 "
                 "faceset_grids=0 master_stores=0 authority=0")


def records(phase):
    return [
        f"[RC2_AXIS_IO_RECORD] phase={phase} uid=7 corner=11 sample=10 "
        "high=00000000,00000000,3d000000 axis=3c800000",
        f"[RC2_RESIDUAL_IO_RECORD] phase={phase} uid=7 corner=11 sample=11 "
        "high=00000000,00000000,00000000 low=00000000,00000000,3c000000",
    ]


class PilotGate(unittest.TestCase):
    def run_case(self, mutate=lambda phase, lines: lines):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            prepared = root / "prepared.blend"
            prepared.write_bytes(b"fixture")
            pilot = root / "q09"

            def native(args, *, env, stdout, stderr, timeout):
                phase = env["BSE_RC2_IO_PHASE"]
                dest = Path(env["BSE_RC2_IO_ROOT"])
                (dest / (phase+".json")).write_text(
                    json.dumps({"result": "PASS", "uid": 7}), encoding="utf-8")
                if phase == "q09_prepare":
                    lines = []
                    (dest/"q09_prepared.blend").write_bytes(b"empty")
                elif phase == "q09_seed":
                    lines = [MASTER, VIEW, PUBLISHED] + records("READ") + records("WRITE")
                    (dest/"q09_published.blend").write_bytes(b"published")
                else:
                    lines = [VIEW, PUBLISHED, CLEAN_REBUILD] + records("READ")
                stdout.write(("\n".join(mutate(phase, lines))+"\n").encode())
                return type("Exit", (), {"returncode": 0})()

            with patch("rc2_residual_io_runner.subprocess.run", side_effect=native):
                result = run_q09_pilot(Path("blender"), Path("test.py"), prepared, pilot, {})
            report = json.loads((pilot/"q09_review.json").read_bytes())
            self.assertEqual(report["result"] == "PASS", result)
            return result

    def test_complete(self):
        self.assertTrue(self.run_case())

    def test_no_master(self):
        self.assertFalse(self.run_case(lambda p, s: [v for v in s if v != MASTER]))

    def test_reseed(self):
        self.assertFalse(self.run_case(lambda p, s: s+[MASTER] if p == "q09_reopen" else s))

    def test_no_low_effect(self):
        self.assertFalse(self.run_case(lambda p, s: [
            v.replace("low_changed=1", "low_changed=0") for v in s]))

    def test_wrong_hash(self):
        self.assertFalse(self.run_case(lambda p, s: [
            v.replace("1234567890abcdef", "0234567890abcdef") for v in s]
            if p == "q09_reopen" else s))

    def test_missing_persisted_axis(self):
        self.assertFalse(self.run_case(lambda p, s: [
            v for v in s if not v.startswith("[RC2_AXIS_IO_RECORD]")]
            if p == "q09_reopen" else s))

    def test_wrong_high_witness(self):
        self.assertFalse(self.run_case(lambda p, s: [
            v.replace("3d000000", "3d000001") for v in s]))

    def test_no_session_binding(self):
        self.assertFalse(self.run_case(lambda p, s: [
            v.replace("session_bound=1", "session_bound=0") for v in s]))

    def test_wrong_published_level(self):
        self.assertFalse(self.run_case(lambda p, s: [
            v.replace("level=4 session_bound", "level=3 session_bound") for v in s]))

    def test_no_actual_view(self):
        self.assertFalse(self.run_case(lambda p, s: [v for v in s if v != VIEW]))

    def test_missing_clean_rebuild(self):
        self.assertFalse(self.run_case(lambda p, s: [v for v in s if v != CLEAN_REBUILD]))

    def test_clean_rebuild_contract(self):
        row=validate_clean_rebuild_evidence([CLEAN_REBUILD],7,93636)
        self.assertFalse(row["authority"])
        self.assertTrue(row["old_after_pbvh"])
        self.assertFalse(row["old_after_rebuild"])
        # A retained old evaluator is a useful diagnostic, not authority.
        retained=CLEAN_REBUILD.replace("old_after_rebuild=0","old_after_rebuild=1")
        self.assertTrue(validate_clean_rebuild_evidence([retained],7,93636)["old_after_rebuild"])
        for bad in ([CLEAN_REBUILD,CLEAN_REBUILD],
                    [CLEAN_REBUILD.replace("uid=7","uid=8")],
                    [CLEAN_REBUILD.replace("generation_changed=1","generation_changed=0")],
                    [CLEAN_REBUILD.replace("old_after_pbvh=1 old_after_rebuild=0",
                                           "old_after_pbvh=0 old_after_rebuild=1")],
                    [CLEAN_REBUILD.replace("normals_diff=0","normals_diff=1")],
                    [CLEAN_REBUILD.replace("authority=0","authority=1")],
                    [CLEAN_REBUILD,"[STABLE01_RC2_CLEAN_REBUILD_FAILURE] reason=exception authority=0"]):
            with self.assertRaises(ValueError):
                validate_clean_rebuild_evidence(bad,7,93636)


class PendingGate(unittest.TestCase):
    def rows(self, case=0):
        protected = case in (2,5)
        state = "REFUSED_PROTECTED" if protected else "EXACT_PRIVATE_LOW"
        pairs = 2 if case == 4 else 1 if case in (3,5) else 0
        changed = 0 if protected else (pairs*2 or 1)
        return [
            f"[RC2_Q09_PENDING_BEGIN] case={case} uid=7 corner=11 sample=10 authority=0",
            (f"[RC2_Q09_PENDING_MASK] case={case} origin=SYNTHETIC_ZERO samples=93636 target=1 authority=0"
             if protected else f"[RC2_Q09_PENDING_MASK] case={case} origin=ABSENT samples=0 target=0 authority=0"),
            *[f"[RC2_Q09_PENDING_SEAM] case={case} pair={i} grid_a={2*i} sample_a=17 grid_b={2*i+1} sample_b=25 authority=0" for i in range(pairs)],
            *([] if protected else [f"[STABLE01_RC2_SECOND_STROKE_LOW_READERS] seam={int(bool(pairs))} equations={changed} visits={changed*2 if pairs else 1} unique={changed if pairs else 1} shared={changed if pairs else 0} master_stores=0 authority=0"]),
            *([f"[STABLE01_RC2_MULTILAYER_ORACLE] result=MATCH weight={'0.5' if case==6 else '-0.5'} owners=2 samples=93636 mismatch=0 outside=0 active_effect=1 other_effect=1 master_stores=0 authority=0",
               "[STABLE01_RC2_OTHER_SURFACE] result=MATCH samples=93636 mismatch=0 master_stores=0 authority=0",
               f"[STABLE01_RC2_MULTILAYER_CARRY] result={state} other_unchanged=1 master_stores=0 authority=0"] if case in (6,7) else []),
            *([] if protected else [f"[STABLE01_RC2_RETAINED_READER] result=MATCH pages={changed} raw_samples={changed} old_after_swap=1 reader_retired_before_reverse=1 census_retired=1 master_stores=0 authority=0"]),
            *([] if protected else ["[STABLE01_RC2_PRIVATE_ROLLBACK] result=MATCH wrong_surface_refused=1 payload_states=3 retired_refusals=3 master_stores=0 authority=0", f"[STABLE01_RC2_PRIVATE_EXCHANGE] result=MATCH states=3 stale_refused=1 pages={changed} master_stores=0 authority=0"]),
            *([] if protected else [f"[STABLE01_RC2_READER_GENERATIONS] result=MATCH readers=2 raw_samples={changed} old_stable=1 next_after_retire=1 master_stores=0 authority=0",
               f"[STABLE01_RC2_READER_RETARGET] result=MATCH directories={2 if case in (6,7) else 1} samples=93636 raw_samples={changed} recipe_refused=1 page_refused=1 term_refused=1 stale_refused=1 source_retired=1 master_stores=0 authority=0"]),
            "[STABLE01_RC2_LIVE_READER_CENSUS] result=STABLE bindings=1 matches=1 self_matches=1 same_mesh=1 same_modifier=1 complete=1 master_stores=0 authority=0",
            "[STABLE01_RC2_STACK_READER_CENSUS] result=STABLE bindings=1 matches=1 self_matches=1 same_mesh=1 same_modifier=1 complete=1 master_stores=0 authority=0",
            (f"[STABLE01_RC2_OWNED_CARRY] result=MATCH proposal=1 pages={changed} axis=1 low=1 master_stores=0 authority=0"
             if not protected else "[STABLE01_RC2_OWNED_CARRY] result=EMPTY proposal=0 pages=0 axis=0 low=0 master_stores=0 authority=0"),
            "[STABLE01_RC2_CARRY_BYTES] result=MATCH bytes=123456 stale_refused=1 master_stores=0 authority=0",
            "[STABLE01_RC2_MASTER_ALLOCATION_CENSUS] result=STABLE occurrences=100 duplicates=0 complete=1 master_stores=0 authority=0",
            *([f"[STABLE01_RC2_ORIGINAL_PREPARE] result=PREPARED pages={changed} axis=1 low=1 stale_refused=1 released=1 copied_payloads=0 master_stores=0 authority=0"] if case in (0,1,3,4) else []),
            f"[STABLE01_RC2_CARRY_BOUNDARY] result=MATCH exhausted=0 detached={int(case in (6,7))} master_stores=0 authority=0",
            f"[STABLE01_RC2_SECOND_STROKE] result={state} changed={changed} pages={changed} revoked=0 mismatch=0 protected_mismatch=0 pending=1 master_stores=0 authority=0",
            "[STABLE01_RC2_PRIOR_CARRY] result=VERIFIED_BASELINE layers=1 axis=1 low=1 pending=1 master_stores=0 authority=0",
            f"[RC2_Q09_PENDING_MASK_END] case={case} same=1 authority=0",
            *(["[STABLE01_RC2_UNDO_BEGIN_REFUSAL] result=REFUSED stack=ABSENT entries=0 pending=1 master_stores=0 authority=0"] if case==2 else []),
            f"[RC2_Q09_PENDING_END] case={case} result=OBSERVED flush_ok=0 pending=1 same_view=1 master_diff=0 live_diff=0 authority=0",
        ]

    guard = "[RC2_CORRECTION_WRITE_GUARD] refused=1 pending=1 authority=0\n"

    def test_exact(self):
        self.assertEqual(validate_pending_evidence(self.rows(),self.guard,0,7)["result"],"MATCH_PRIVATE")

    def test_protected(self):
        self.assertEqual(validate_pending_evidence(self.rows(2),self.guard,2,7)["result"],"REFUSED_PROTECTED")

    def test_missing_and_failed(self):
        for rows in (self.rows()[:1],self.rows()[:2]+self.rows()[3:],
                     [s.replace("EXACT_PRIVATE_LOW","LOW_REJECTED_ORACLE") for s in self.rows()],
                     [s.replace("master_diff=0","master_diff=1") for s in self.rows()],
                     [s.replace("changed=1","changed=0") for s in self.rows()],
                     self.rows()+self.rows()):
            with self.assertRaises(ValueError):
                validate_pending_evidence(rows,self.guard,0,7)

    def test_seam_census(self):
        for case in (3,4,5):
            result = validate_pending_evidence(self.rows(case), self.guard, case, 7)
            self.assertEqual(result["seam_pairs"], 2 if case == 4 else 1)
            self.assertEqual(result["coupled_low_exercised"], case != 5)
        with self.assertRaises(ValueError):
            validate_pending_evidence(
                [s for s in self.rows(4) if not s.startswith("[RC2_Q09_PENDING_SEAM]")],
                self.guard,4,7)
        with self.assertRaises(ValueError):
            validate_pending_evidence(
                [s.replace("grid_a=2","grid_a=0") for s in self.rows(4)],
                self.guard,4,7)
        with self.assertRaises(ValueError):
            validate_pending_evidence(
                [s for s in self.rows(3) if not s.startswith("[STABLE01_RC2_SECOND_STROKE_LOW_READERS]")],
                self.guard,3,7)

    def test_multilayer_witness(self):
        for case in (6,7):
            row = validate_pending_evidence(self.rows(case),self.guard,case,7)
            self.assertEqual(row["multilayer"]["weight"],0.5 if case==6 else -0.5)
            self.assertTrue(row["multilayer"]["low_solver_exercised"])
            self.assertTrue(row["multilayer"]["isolated_surface_match"])
        for bad in ([s for s in self.rows(6) if not s.startswith("[STABLE01_RC2_MULTILAYER_ORACLE]")],
                    [s.replace("other_effect=1","other_effect=0") for s in self.rows(6)],
                    [s.replace("other_unchanged=1","other_unchanged=0") for s in self.rows(6)],
                    [s.replace("weight=0.5","weight=-0.5") for s in self.rows(6)],
                    [s for s in self.rows(6) if not s.startswith("[STABLE01_RC2_OTHER_SURFACE]")],
                    [s.replace("result=MATCH samples=93636 mismatch=0","result=MISMATCH samples=93636 mismatch=1") for s in self.rows(6)]):
            with self.assertRaises(ValueError):
                validate_pending_evidence(bad,self.guard,6,7)

    def test_owned_carry_witness(self):
        for case in range(8):
            row = validate_pending_evidence(self.rows(case), self.guard, case, 7)
            self.assertEqual(row["owned_carry"]["result"], "EMPTY" if case in (2,5) else "MATCH")
        for bad in ([s for s in self.rows() if not s.startswith("[STABLE01_RC2_OWNED_CARRY]")],
                    [s.replace("result=MATCH proposal=1", "result=EMPTY proposal=1") for s in self.rows()],
                    [s.replace("proposal=1 pages=1", "proposal=1 pages=2") for s in self.rows()],
                    [s.replace("result=EMPTY proposal=0", "result=MATCH proposal=1") for s in self.rows(2)]):
            with self.assertRaises(ValueError):
                validate_pending_evidence(bad, self.guard, 2 if "case=2" in bad[0] else 0, 7)

    def test_original_boundary_witness(self):
        for case in range(8):
            row = validate_pending_evidence(self.rows(case), self.guard, case, 7)
            self.assertEqual(row["carry_boundary"]["detached"], case in (6,7))
        for bad in ([s for s in self.rows() if not s.startswith("[STABLE01_RC2_CARRY_BOUNDARY]")],
                    [s.replace("result=MATCH exhausted=0", "result=REFUSED exhausted=0") for s in self.rows()],
                    [s.replace("exhausted=0", "exhausted=1") for s in self.rows()],
                    [s.replace("detached=0", "detached=1") for s in self.rows()]):
            with self.assertRaises(ValueError):
                validate_pending_evidence(bad, self.guard, 0, 7)

    def test_exact_geometry_witness(self):
        for case in range(8):
            row = validate_pending_evidence(self.rows(case), self.guard, case, 7)
            self.assertTrue(row["carry_boundary"]["stale_witness_refused"])
        for bad in ([s for s in self.rows() if not s.startswith("[STABLE01_RC2_CARRY_BYTES]")],
                    [s.replace("stale_refused=1", "stale_refused=0") for s in self.rows()],
                    [s.replace("bytes=123456", "bytes=0") for s in self.rows()],
                    [s.replace("bytes=123456", "bytes=33554433") for s in self.rows()]):
            with self.assertRaises(ValueError):
                validate_pending_evidence(bad, self.guard, 0, 7)

    def test_private_exchange_witness(self):
        for case in range(8):
            row = validate_pending_evidence(self.rows(case), self.guard, case, 7)
            self.assertEqual(row["owned_carry"]["private_exchange"],
                             "NOT_ADMITTED" if case in (2,5) else "MATCH")
        for bad in ([s for s in self.rows() if not s.startswith("[STABLE01_RC2_PRIVATE_EXCHANGE]")],
                    [s.replace("states=3", "states=2") for s in self.rows()],
                    [s.replace("stale_refused=1 pages=1", "stale_refused=1 pages=2") for s in self.rows()],
                    [s.replace("states=3 stale_refused=1", "states=3 stale_refused=0") for s in self.rows()]):
            with self.assertRaises(ValueError):
                validate_pending_evidence(bad, self.guard, 0, 7)
        bad = self.rows(2)
        bad.insert(-1, "[STABLE01_RC2_PRIVATE_EXCHANGE] result=MATCH states=3 stale_refused=1 pages=1 master_stores=0 authority=0")
        with self.assertRaises(ValueError):
            validate_pending_evidence(bad, self.guard, 2, 7)

    def test_private_rollback_witness(self):
        for case in range(8):
            row = validate_pending_evidence(self.rows(case), self.guard, case, 7)
            self.assertEqual(row["owned_carry"]["private_rollback"],
                             "NOT_ADMITTED" if case in (2,5) else "MATCH")
        for bad in ([s for s in self.rows() if not s.startswith("[STABLE01_RC2_PRIVATE_ROLLBACK]")],
                    [s.replace("wrong_surface_refused=1", "wrong_surface_refused=0") for s in self.rows()],
                    [s.replace("payload_states=3", "payload_states=2") for s in self.rows()],
                    [s.replace("retired_refusals=3", "retired_refusals=2") for s in self.rows()]):
            with self.assertRaises(ValueError):
                validate_pending_evidence(bad, self.guard, 0, 7)
        bad = self.rows(2)
        bad.insert(-1, "[STABLE01_RC2_PRIVATE_ROLLBACK] result=MATCH wrong_surface_refused=1 payload_states=3 retired_refusals=3 master_stores=0 authority=0")
        with self.assertRaises(ValueError):
            validate_pending_evidence(bad, self.guard, 2, 7)

    def test_reader_generations_witness(self):
        for case in range(8):
            row = validate_pending_evidence(self.rows(case), self.guard, case, 7)
            self.assertEqual(row["owned_carry"]["reader_generations"],
                             "NOT_ADMITTED" if case in (2,5) else "MATCH")
            self.assertEqual(row["owned_carry"]["reader_raw_samples"],row["changed"])
        for bad in ([s for s in self.rows() if not s.startswith("[STABLE01_RC2_READER_GENERATIONS]")],
                    [s.replace("readers=2", "readers=1") for s in self.rows()],
                    [s.replace("raw_samples=1", "raw_samples=0") for s in self.rows()],
                    [s.replace("raw_samples=1", "raw_samples=2") for s in self.rows()],
                    [s.replace("old_stable=1", "old_stable=0") for s in self.rows()],
                    [s.replace("next_after_retire=1", "next_after_retire=0") for s in self.rows()]):
            with self.assertRaises(ValueError):
                validate_pending_evidence(bad, self.guard, 0, 7)
        bad = self.rows(2)
        bad.insert(-1, "[STABLE01_RC2_READER_GENERATIONS] result=MATCH readers=2 raw_samples=1 old_stable=1 next_after_retire=1 master_stores=0 authority=0")
        with self.assertRaises(ValueError):
            validate_pending_evidence(bad, self.guard, 2, 7)

    def test_reader_retarget_and_census(self):
        for case in range(8):
            row=validate_pending_evidence(self.rows(case),self.guard,case,7)
            self.assertEqual(row["owned_carry"]["reader_retarget"],
                             "NOT_ADMITTED" if case in (2,5) else "MATCH")
            self.assertFalse(row["carry_boundary"]["reader_census"]["authority"])
        for bad in ([s for s in self.rows() if not s.startswith("[STABLE01_RC2_READER_RETARGET]")],
                    [s for s in self.rows() if not s.startswith("[STABLE01_RC2_LIVE_READER_CENSUS]")],
                    [s.replace("recipe_refused=1", "recipe_refused=0") for s in self.rows()],
                    [s.replace("page_refused=1", "page_refused=0") for s in self.rows()],
                    [s.replace("term_refused=1", "term_refused=0") for s in self.rows()],
                    [s.replace("source_retired=1", "source_retired=0") for s in self.rows()],
                    [s.replace("result=STABLE", "result=REFUSED") for s in self.rows()],
                    [s.replace("bindings=1 matches=1", "bindings=1 matches=2") for s in self.rows()]):
            with self.assertRaises(ValueError):
                validate_pending_evidence(bad,self.guard,0,7)
        incomplete=[s.replace("complete=1 master_stores", "complete=0 master_stores")
                    if s.startswith(("[STABLE01_RC2_LIVE_READER_CENSUS]","[STABLE01_RC2_STACK_READER_CENSUS]"))
                    else s for s in self.rows()]
        row=validate_pending_evidence(incomplete,self.guard,0,7)
        self.assertFalse(row["carry_boundary"]["reader_census"]["observed_complete"])
        self.assertFalse(row["carry_boundary"]["reader_census"]["authority"])
        bad=[s.replace("directories=2","directories=1") for s in self.rows(6)]
        with self.assertRaises(ValueError):
            validate_pending_evidence(bad,self.guard,6,7)

    def test_full_stack_reader_census(self):
        for case in range(8):
            row=validate_pending_evidence(self.rows(case),self.guard,case,7)
            self.assertFalse(row["carry_boundary"]["stack_reader_census"]["authority"])
        for bad in (
            [s for s in self.rows() if not s.startswith("[STABLE01_RC2_STACK_READER_CENSUS]")],
            [s.replace("matches=1 self_matches=1", "matches=0 self_matches=0")
             if s.startswith("[STABLE01_RC2_STACK_READER_CENSUS]") else s for s in self.rows()],
            [s.replace("same_mesh=1", "same_mesh=0")
             if s.startswith("[STABLE01_RC2_STACK_READER_CENSUS]") else s for s in self.rows()],
            [s.replace("authority=0", "authority=1")
             if s.startswith("[STABLE01_RC2_STACK_READER_CENSUS]") else s for s in self.rows()],
        ):
            with self.assertRaises(ValueError):
                validate_pending_evidence(bad,self.guard,0,7)
        # Additional stack aliases are observations, not authority.
        extra=[s.replace("bindings=1", "bindings=2") if
               s.startswith(("[STABLE01_RC2_LIVE_READER_CENSUS]","[STABLE01_RC2_STACK_READER_CENSUS]"))
               else s for s in self.rows()]
        extra=[s.replace("matches=1 self_matches=1", "matches=2 self_matches=1")
               if s.startswith("[STABLE01_RC2_STACK_READER_CENSUS]") else s for s in extra]
        row=validate_pending_evidence(extra,self.guard,0,7)
        self.assertEqual(row["carry_boundary"]["stack_reader_census"]["matches"],2)
        self.assertFalse(row["carry_boundary"]["stack_reader_census"]["authority"])

    def test_master_allocation_census(self):
        for case in range(8):
            row=validate_pending_evidence(self.rows(case),self.guard,case,7)
            self.assertFalse(row["carry_boundary"]["master_allocation_census"]["authority"])
        for bad in (
            [s for s in self.rows() if not s.startswith("[STABLE01_RC2_MASTER_ALLOCATION_CENSUS]")],
            [s.replace("occurrences=100 duplicates=0", "occurrences=100 duplicates=100") for s in self.rows()],
            [s.replace("occurrences=100 duplicates=0", "occurrences=262145 duplicates=0") for s in self.rows()],
            [s.replace("authority=0", "authority=1") if
             s.startswith("[STABLE01_RC2_MASTER_ALLOCATION_CENSUS]") else s for s in self.rows()],
        ):
            with self.assertRaises(ValueError):
                validate_pending_evidence(bad,self.guard,0,7)
        aliased=[s.replace("occurrences=100 duplicates=0","occurrences=100 duplicates=1") for s in self.rows()]
        with self.assertRaises(ValueError):
            validate_pending_evidence(aliased,self.guard,0,7)
        refused="[STABLE01_RC2_ORIGINAL_PREPARE] result=REFUSED_ALIAS pages=0 axis=0 low=0 stale_refused=0 released=0 copied_payloads=0 master_stores=0 authority=0"
        aliased=[refused if s.startswith("[STABLE01_RC2_ORIGINAL_PREPARE]") else s for s in aliased]
        row=validate_pending_evidence(aliased,self.guard,0,7)
        self.assertEqual(row["carry_boundary"]["original_prepare"]["result"],"REFUSED_ALIAS")
        self.assertEqual(row["carry_boundary"]["master_allocation_census"]["duplicates"],1)
        self.assertFalse(row["carry_boundary"]["master_allocation_census"]["authority"])

    def test_original_prepare(self):
        for case in range(8):
            row=validate_pending_evidence(self.rows(case),self.guard,case,7)
            self.assertEqual(row["carry_boundary"]["original_prepare"]["result"],
                             "PREPARED" if case in (0,1,3,4) else "NOT_ADMITTED")
            self.assertFalse(row["carry_boundary"]["original_prepare"]["authority"])
        for bad in (
            [s for s in self.rows() if not s.startswith("[STABLE01_RC2_ORIGINAL_PREPARE]")],
            [s.replace("released=1","released=0") for s in self.rows()],
            [s.replace("copied_payloads=0","copied_payloads=1") for s in self.rows()],
            [s.replace("complete=1","complete=0") if s.startswith("[STABLE01_RC2_MASTER_ALLOCATION_CENSUS]") else s for s in self.rows()],
        ):
            with self.assertRaises(ValueError):
                validate_pending_evidence(bad,self.guard,0,7)
        marker=next(s for s in self.rows() if s.startswith("[STABLE01_RC2_ORIGINAL_PREPARE]"))
        bad=self.rows(6)
        bad.insert(-1,marker)
        with self.assertRaises(ValueError):
            validate_pending_evidence(bad,self.guard,6,7)

    def test_retained_reader(self):
        for case in range(8):
            row=validate_pending_evidence(self.rows(case),self.guard,case,7)
            self.assertEqual(row["owned_carry"]["retained_reader"],
                             "NOT_ADMITTED" if case in (2,5) else "MATCH")
        for bad in ([s for s in self.rows() if not s.startswith("[STABLE01_RC2_RETAINED_READER]")],
                    [s.replace("old_after_swap=1", "old_after_swap=0") for s in self.rows()],
                    [s.replace("reader_retired_before_reverse=1", "reader_retired_before_reverse=0") for s in self.rows()],
                    [s.replace("census_retired=1", "census_retired=0") for s in self.rows()],
                    [s.replace("pages=1 raw_samples=1", "pages=1 raw_samples=2") for s in self.rows()]):
            with self.assertRaises(ValueError):
                validate_pending_evidence(bad,self.guard,0,7)
        bad=self.rows(2)
        bad.insert(-1,"[STABLE01_RC2_RETAINED_READER] result=MATCH pages=1 raw_samples=1 old_after_swap=1 reader_retired_before_reverse=1 census_retired=1 master_stores=0 authority=0")
        with self.assertRaises(ValueError):
            validate_pending_evidence(bad,self.guard,2,7)

    def test_sculpt_undo_begin_refusal(self):
        rows=self.rows(2)
        row=validate_pending_evidence(rows,self.guard,2,7)
        self.assertEqual(row["undo_begin"]["result"],"REFUSED")
        self.assertFalse(row["undo_begin"]["authority"])
        for bad in ([s for s in rows if not s.startswith("[STABLE01_RC2_UNDO_BEGIN_REFUSAL]")],
                    [s.replace("stack=ABSENT entries=0","stack=ABSENT entries=1") for s in rows],
                    [s.replace("result=REFUSED stack=","result=FAIL stack=") for s in rows]):
            with self.assertRaises(ValueError):
                validate_pending_evidence(bad,self.guard,2,7)
        marker=next(s for s in rows if s.startswith("[STABLE01_RC2_UNDO_BEGIN_REFUSAL]"))
        other=self.rows(5)
        other.insert(-1,marker)
        with self.assertRaises(ValueError):
            validate_pending_evidence(other,self.guard,5,7)

    def test_mask_witness(self):
        rows = self.rows(2)
        for bad in ([s for s in rows if not s.startswith("[RC2_Q09_PENDING_MASK]")],
                    [s.replace("same=1 authority=0", "same=0 authority=0") for s in rows],
                    [s.replace("target=1", "target=0") for s in rows],
                    [s.replace("SYNTHETIC_ZERO", "ABSENT") for s in rows]):
            with self.assertRaises(ValueError):
                validate_pending_evidence(bad, self.guard, 2, 7)
        existing = [s.replace("SYNTHETIC_ZERO", "EXISTING") for s in rows]
        self.assertEqual(validate_pending_evidence(existing, self.guard, 2, 7)["mask_origin"], "EXISTING")

    def test_guard_and_protected(self):
        with self.assertRaises(ValueError):
            validate_pending_evidence(self.rows(),"",0,7)
        with self.assertRaises(ValueError):
            validate_pending_evidence(
                [s.replace("REFUSED_PROTECTED","EXACT_PRIVATE") for s in self.rows(2)],self.guard,2,7)


class CarryExportGate(unittest.TestCase):
    def test_wire_receipt(self):
        # L2 = 9 samples, one implicit old page, one new page.
        words = [0x52434334,1,3,7,2,0x3f800000,1,1,11,11,0,9]
        words += [0]*27 + [0,0,0,0,9] + [0]*27
        data = struct.pack("<%dI"%len(words),*words)
        line = f"[STABLE01_RC2_CARRY_EXPORT] result=MATCH words={len(words)} master_stores=0 authority=0"
        with tempfile.TemporaryDirectory() as tmp:
            path=Path(tmp)/"carry.rc2"
            path.write_bytes(data)
            row=validate_carry_export(path,[line],0,7,{"pages":1},"source")
            self.assertEqual(row["source_sha256"],"source")
            self.assertEqual(row["bytes"],len(data))
            for case in (2,5,6,7):
                with self.assertRaises(ValueError):
                    validate_carry_export(path,[line],case,7,{"pages":1},"source")
            with self.assertRaises(ValueError):
                validate_carry_export(path,[],0,7,{"pages":1},"source")
            with self.assertRaises(ValueError):
                validate_carry_export(path,[line],0,8,{"pages":1},"source")
            path.write_bytes(data[:-4])
            with self.assertRaises(ValueError):
                validate_carry_export(path,[line],0,7,{"pages":1},"source")
            path.unlink()
            self.assertEqual(validate_carry_export(path,[],2,7,{"pages":0},"source")["result"],
                             "NOT_ADMITTED")

class CarryImportGate(unittest.TestCase):
    def test_isolated_import_phases(self):
        receipt={"pages":1,"samples":93636,"level":4}
        baseline=["93636","1234567890abcdef"]
        view="[RC2_Q09_VIEW] samples=93636 level=4 session_bound=1 scalar=1"
        original=("[RC2_Q09_CCG] result=MATCH samples=93636 mismatch=0 axis_changed=1 "
                  "low_changed=1 outside=0 hash=1234567890abcdef scope=MODIFIER_CCG")
        target="[RC2_Q09_CARRY_CCG] result=MATCH samples=93636 mismatch=0 scope=MODIFIER_CCG"
        for phase,result,surface in (
                ("q09_import_rollback","ROLLED_BACK",original),
                ("q09_import","COMMITTED",target),
                ("q09_import_reopen","VERIFIED",target)):
            marker=f"[RC2_Q09_CARRY_IMPORT] result={result} pages=1 scope=FILE_LOAD live_readers=0"
            lines=[marker,surface,view]
            self.assertEqual(validate_carry_import_evidence(lines,phase,receipt,baseline)["result"],result)
            for bad in (lines[1:],lines+[marker],[marker,view],
                        [marker,surface,view.replace("session_bound=1","session_bound=0")],
                        [marker,surface.replace("mismatch=0","mismatch=1"),view],
                        [marker.replace("pages=1","pages=2"),surface,view],
                        [marker.replace("live_readers=0","live_readers=1"),surface,view],
                        [marker,original if surface==target else target,view],
                        lines+["[RC2_Q09_MASTER] result=COMMITTED"]):
                with self.assertRaises(ValueError):
                    validate_carry_import_evidence(bad,phase,receipt,baseline)
        with self.assertRaises(ValueError):
            validate_carry_import_evidence(
                ["[RC2_Q09_CARRY_IMPORT] result=COMMITTED pages=1 scope=FILE_LOAD live_readers=0",target,view],
                "q09_import_reopen",receipt,baseline)

if __name__ == "__main__":
    unittest.main()
