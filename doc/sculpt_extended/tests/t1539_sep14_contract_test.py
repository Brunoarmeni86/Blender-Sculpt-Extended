# SPDX-License-Identifier: GPL-2.0-or-later
"""Fail-closed source and runner contracts; native tests are separate."""
from pathlib import Path
import unittest
from run_full_bse_sep14_qualification import validate, selection, SUCCESS, REFUSAL

class Contract(unittest.TestCase):
    def test_connected_partition(self):
        faces = [(1,2,5,4),(2,3,6,5),(11,12,15,14),(12,13,16,15)]
        self.assertEqual(selection(faces,"single"),({0},2,1))
        self.assertEqual(selection(faces,"island"),({0,1},0,0))
        self.assertEqual(selection(faces,"all"),({0,1,2,3},0,0))

    def test_marker_contract(self):
        receipt = dict(result="REFUSED_UNCHANGED", source_snapshot_exact=True,
            pattern="single", lane="topology", corrected=True, operator_seconds=0.1,
            operator_outcome=SUCCESS, shared_verts=2, shared_edges=1,
            corners=16, level=3, layers=1)
        guarded = "Switching to fully guarded memory allocator.\n"
        marker = "[BSE_SEP14_TOPOLOGY] shared_verts=2 shared_edges=1 corners=16 oriented_exact=1 cage_exact=1 publish=0\n"
        mem = "[BSE_SEP14_MEMORY] baseline=100 peak=200 end=100 level=3 layers=1 detached=1 result=MATCH publish=0\n"
        log = guarded + marker + mem
        self.assertEqual(validate(log,receipt,"single","topology")["result"],"PASS_TOPOLOGY")
        for bad in (log.replace("shared_edges=1","shared_edges=2"),
                    log.replace("oriented_exact=1","oriented_exact=0"),
                    log.replace("publish=0","publish=1"),
                    log.replace("peak=200","peak=99"),
                    log.replace("layers=1","layers=2"),
                    log+marker, marker+mem):
            with self.assertRaises(RuntimeError):
                validate(bad,receipt,"single","topology")
        denied = dict(receipt, pattern="wrong_type", operator_outcome=REFUSAL)
        self.assertEqual(validate(guarded,denied,"wrong_type","topology")["result"],"PASS_REFUSAL")
        with self.assertRaises(RuntimeError):
            validate(log,denied,"wrong_type","topology")

    def test_source_boundary(self):
        src=Path("source/blender/editors/mesh/editmesh_tools.cc").read_text()
        helper=src.split("static bool mesh_separate_copy_disconnected_probe(",1)[1].split("/* SEP06:",1)[0]
        self.assertIn("const bool allow_shared = false", helper)
        self.assertIn("!allow_shared", helper)
        self.assertIn("expected.erase(it)",helper)
        self.assertIn("std::memcmp(l->v->co, original->v->co, sizeof(float[3]))",helper)
        probe=src.split("static const char *mesh_separate_prepare_selected_probe(",1)[1].split("static wmOperatorStatus edbm_separate_exec(",1)[0]
        self.assertLess(probe.index("separate_source_ownership_valid(*mesh, *mmd, &live_pages)"),
                        probe.index("if (connected_topology)"))
        self.assertLess(probe.index("if (connected_topology)"),probe.index("MeshOwner source_mesh"))
        self.assertIn("SEP14 connected rebase excludes transfer and live publication",probe)
        route=src.split('const char *sep14 = BLI_getenv("BLENDER_MULTIRES_SEPARATE_CONNECTED_TOPOLOGY_V01");',1)[1].split("const char *snapshot",1)[0]
        self.assertIn("topology_only != rebase_only",route)
        self.assertIn("mesh_separate_checkpoint_idle",route)
        self.assertIn("nullptr, topology_only, rebase_only",route)
        self.assertIn("return OPERATOR_CANCELLED;",route)
        self.assertNotIn("ED_undo_layered_separate_begin",route)
        self.assertNotIn("mesh_separate_main_rehearsal",route)
        for file in ("run_full_bse_sep14_qualification.py","full_bse_sep14_multilayer_seed_native.py"):
            kit=Path("doc/sculpt_extended/tests")/file
            compile(kit.read_text(),str(kit),"exec")

if __name__ == "__main__":
    unittest.main()
