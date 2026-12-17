"""Synthetic contract tests for the native fingerprint parser; not native validation."""
import unittest,json
from bc2_w03_geometry_oracle import snapshots,compare,CHANNELS
def fixture(label="BASE",payload="a"*16):
    layer={"index":0,"invalid":0,"payload_read":1,"grids_hash":payload,"l0_hash":"b"*16,"strength":1.0}
    base={"label":label,"invalid":0,"layers":1,"surface_read":1,"native_available":1,**{k:"1"*16 for k in CHANNELS}}
    return ["[MULTIRES_AUDIT_BEGIN] "+json.dumps(label),
            "[MULTIRES_LAYER_AUDIT] "+json.dumps(layer),
            "[MULTIRES_BASE_AUDIT] "+json.dumps(base)]
class OracleTests(unittest.TestCase):
    def test_equal(self):
        self.assertEqual(compare(fixture(),fixture(),["BASE"])["status"],"HASH_PARITY")
    def test_payload_change(self):
        self.assertEqual(compare(fixture(),fixture(payload="d"*16),["BASE"])["status"],"MISMATCH")
    def test_missing_end(self):
        self.assertEqual(compare(fixture(),fixture()[:-1],["BASE"])["status"],"INCOMPLETE")
    def test_duplicate(self):
        with self.assertRaises(ValueError): snapshots(fixture()+fixture())
    def test_unbound(self):
        with self.assertRaises(ValueError): snapshots(fixture()[1:])
    def test_wrong_order(self):
        a=fixture("A")+fixture("B")
        self.assertEqual(compare(a,fixture("B")+fixture("A"),["A","B"])["status"],"INCOMPLETE")
    def test_invalid_payload(self):
        a=fixture()
        a[1]=a[1].replace('"payload_read": 1','"payload_read": 0')
        self.assertEqual(compare(fixture(),a,["BASE"])["status"],"INCOMPLETE")
    def test_no_qualification(self):
        self.assertFalse(compare(fixture(),fixture(),["BASE"])["qualification"])
if __name__=="__main__": unittest.main()
