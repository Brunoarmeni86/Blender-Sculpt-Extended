import copy
import json
import unittest
from perf_ab02_native_layers import LABELS, BASE_HASHES, parse, bind, compare_bound
from perf_ab02_native_route import validate_route, publication_windows, validate_explicit_window
from perf_ab02_native_layers import G02_LABELS, compare_publication

def fixture():
    lines, snapshots = [], {}
    for i, label in enumerate(LABELS):
        h = "1" * 16 if i in (0, 2) else "2" * 16
        layers = [dict(index=j, name=str(j), level=2, visible=1, strength=1.0,
                       payload_read=1, invalid=0, grids_hash=h if j == 0 else "3"*16,
                       l0_hash="0"*16) for j in range(2)]
        base = dict(label=label, object="Object", modifier="Multires", sculpt=2, top=2,
                    verts=4, corners=4, native_words=12, native_available=1,
                    surface_read=1, recording=1, pending_coords=0, mask_dirty=0,
                    invalid=0, layers=2, active=0, visible=2, milliseconds=1.0)
        base.update({k: "0"*16 for k in BASE_HASHES})
        base["surface_hash"] = h
        lines.append("[MULTIRES_AUDIT_BEGIN] "+json.dumps(label))
        lines.extend("[MULTIRES_LAYER_AUDIT] "+json.dumps(x) for x in layers)
        lines.append("[MULTIRES_BASE_AUDIT] "+json.dumps(base))
        snapshots[label] = dict(object="Object", mesh="Mesh", modifier="Multires",
                                topology="fixture", identities={"fixture": 1}, corners=4,
                                total_levels=2, sculpt_levels=2, active_layer=0,
                                layers=[dict(uid=str(j+1), name=str(j), visible=True,
                                             strength=1.0, residual_stage_count=0)
                                        for j in range(2)])
    return lines, snapshots

class NativeTests(unittest.TestCase):
    def setUp(self):
        self.lines, self.snapshots = fixture()

    def compare(self):
        return compare_bound(bind(parse(self.lines), self.snapshots))

    def test_valid(self):
        self.assertEqual(self.compare()["status"], "PASS_DIAGNOSTIC_HASHES")

    def test_legacy_rec_off(self):
        self.lines = [line.replace('"recording": 1', '"recording": 0') for line in self.lines]
        self.assertEqual(self.compare()["status"], "PASS_DIAGNOSTIC_HASHES")

    def test_pending_live(self):
        self.lines[7] = self.lines[7].replace('"pending_coords": 0', '"pending_coords": 1')
        self.lines[5] = self.lines[5].replace("2"*16, "1"*16)
        self.assertEqual(self.compare()["status"], "LIVE_REVIEW_PENDING_MASTER")

    def test_pending_baseline_rejected(self):
        self.lines[3] = self.lines[3].replace('"pending_coords": 0', '"pending_coords": 1')
        with self.assertRaises(ValueError):
            self.compare()

    def test_base_mutation_rejected(self):
        self.lines[7] = self.lines[7].replace('"native_hash": "'+"0"*16+'"', '"native_hash": "'+"9"*16+'"')
        with self.assertRaises(ValueError):
            self.compare()

    def publication(self, pending_after=0, mutate_other=False):
        lines = self.lines[:8] + [line.replace(LABELS[3], G02_LABELS[2]) for line in self.lines[12:16]]
        lines[7] = lines[7].replace('"pending_coords": 0', '"pending_coords": 1')
        lines[5] = lines[5].replace("2"*16, "1"*16)
        lines[11] = lines[11].replace('"pending_coords": 0', '"pending_coords": '+str(pending_after))
        if mutate_other:
            lines[10] = lines[10].replace("3"*16, "4"*16)
        snapshots = {G02_LABELS[0]:self.snapshots[LABELS[0]],
                     G02_LABELS[1]:self.snapshots[LABELS[1]],
                     G02_LABELS[2]:self.snapshots[LABELS[3]]}
        return compare_publication(bind(parse(lines,G02_LABELS),snapshots,G02_LABELS))

    def test_explicit_publication(self):
        self.assertEqual(self.publication()["status"], "PASS_DIAGNOSTIC_PUBLICATION")

    def test_explicit_pending_rejected(self):
        with self.assertRaises(ValueError):
            self.publication(pending_after=1)

    def test_explicit_nonactive_rejected(self):
        with self.assertRaises(ValueError):
            self.publication(mutate_other=True)

    def test_explicit_window(self):
        base = parse(self.lines)[LABELS[0]]["base"]
        events = ["[LAYER_COMMIT_ROUTE] route=GLOBAL reason=disabled local_result=NOT_APPLICABLE level=2 top=2 dirty_grids=1/4 full=0 mask_dirty=0 hidden_dirty=0 ccg_cpu_mib=1",
                  "[LAYER_COMMIT_PHASE] phase=publish level=2 top=2 dirty_grids=1 full=0 ms=1",
                  "[LAYER_COMMIT_GLOBAL_TOTAL] reason=disabled level=2 top=2 total_ms=2",
                  "[LAYER_COMMIT_REFRESH] request=GEOMETRY pending=1"]
        lines = self.lines[:8]+events+[line.replace(LABELS[3],G02_LABELS[2]) for line in self.lines[12:16]]
        windows = publication_windows(lines,G02_LABELS)
        self.assertEqual(validate_explicit_window(windows,base,1,"GLOBAL")["native_ms"],2)
        with self.assertRaises(ValueError):
            validate_explicit_window(windows,base,0,"GLOBAL")
        windows["S1_stroke_to_P2_committed"].append(events[0])
        with self.assertRaises(ValueError):
            validate_explicit_window(windows,base,1,"GLOBAL")

    def test_clean_explicit_window(self):
        base = parse(self.lines)[LABELS[0]]["base"]
        windows = {"S1_stroke_to_P2_committed":["[LAYER_COMMIT_REFRESH] request=NO_PENDING pending=0"]}
        self.assertEqual(validate_explicit_window(windows,base,0,"GLOBAL")["status"],"NO_PENDING_AT_EXPLICIT_COMMIT")
        with self.assertRaises(ValueError):
            validate_explicit_window(windows,base,1,"GLOBAL")

    def test_truncated(self):
        with self.assertRaises(ValueError):
            parse(self.lines[:-1])

    def test_duplicate(self):
        with self.assertRaises(ValueError):
            parse(self.lines[:2]+self.lines[1:])

    def test_nonfinite(self):
        self.lines[1] = self.lines[1].replace('"strength": 1.0', '"strength": NaN')
        with self.assertRaises(ValueError):
            self.compare()

    def test_identity(self):
        self.snapshots[LABELS[2]]["identities"] = {}
        with self.assertRaises(ValueError):
            self.compare()

    def test_corrected(self):
        for state in self.snapshots.values():
            state["layers"][0]["residual_stage_count"] = 1
        with self.assertRaises(ValueError):
            self.compare()

    def test_signed_zero(self):
        for state in self.snapshots.values():
            state["layers"][0]["strength"] = -0.0
        self.lines[1] = self.lines[1].replace('"strength": 1.0', '"strength": 0.0')
        with self.assertRaises(ValueError):
            self.compare()

    def test_nonactive(self):
        self.lines[6] = self.lines[6].replace("3"*16, "4"*16)
        with self.assertRaises(ValueError):
            self.compare()

    def test_undo(self):
        self.lines[9] = self.lines[9].replace("1"*16, "5"*16)
        with self.assertRaises(ValueError):
            self.compare()

    def test_global(self):
        base = parse(self.lines)[LABELS[0]]["base"]
        events = ["[LAYER_COMMIT_ROUTE] route=GLOBAL reason=disabled local_result=NOT_APPLICABLE level=2 top=2 dirty_grids=1/4 full=0 mask_dirty=0 hidden_dirty=0 ccg_cpu_mib=1",
                  "[LAYER_COMMIT_PHASE] phase=publish level=2 top=2 dirty_grids=1 full=0 ms=1",
                  "[LAYER_COMMIT_GLOBAL_TOTAL] reason=disabled level=2 top=2 total_ms=2"]
        lines = self.lines[:4]+events+self.lines[4:]
        self.assertEqual(validate_route(lines, "GLOBAL", base)["native_ms"], 2)
        with self.assertRaises(ValueError):
            validate_route(lines, "LOCAL", base)
        with self.assertRaises(ValueError):
            validate_route(self.lines[:4]+events+events+self.lines[4:], "GLOBAL", base)

    def test_local(self):
        base = parse(self.lines)[LABELS[0]]["base"]
        events = [
            "[LAYER_COMMIT_PROGRESSIVE_CACHE] build_limit=2048 cached=1/4 misses=1 assigned=1 bypass=0",
            "[LAYER_COMMIT_LOCAL] grids=1/4 samples=9/9 area=9 sample_mode=EXACT parallel=0 publish_parallel=0 context=1ms alloc=1ms solve=1ms publish=1ms total=4ms",
            "[LAYER_COMMIT_FRAME_CACHE] mode=ON hit=0 build=1",
            "[LAYER_COMMIT_TANGENT] mode=FAST_GRAM",
            "[LAYER_COMMIT_FRAME_BUILD] mode=GRID_BATCH_FAST",
            "[LAYER_COMMIT_ROUTE] route=LOCAL reason=local_success level=2 top=2 dirty_grids=1/4 ccg_cpu_mib=1 total_ms=5"]
        lines = self.lines[:4]+events+self.lines[4:]
        result = validate_route(lines, "LOCAL", base)
        self.assertEqual(result["admission"]["batch_frame"], "PATH_SELECTED")
        self.assertEqual(result["native_ms"], 5)
        for bad in (events[1].replace("9/9", "10/9"),
                    events[1].replace("solve=1ms", "solve=nanms")):
            with self.assertRaises(ValueError):
                validate_route(self.lines[:4]+[events[0], bad]+events[2:]+self.lines[4:], "LOCAL", base)
        with self.assertRaises(ValueError):
            validate_route(self.lines+events, "LOCAL", base)

if __name__ == "__main__":
    unittest.main()
