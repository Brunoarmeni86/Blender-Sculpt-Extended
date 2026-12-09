"""Q09 runner admission tests without a Blender executable."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from rc2_residual_io_runner import run_q09_pilot


MASTER = ("[RC2_Q09_MASTER] result=COMMITTED pages=1 axis=1 low=1 corner=11 "
          "uid=7 level=4 high_sample=10 low_sample=11 live_readers=0 scope=FILE_LOAD")
VIEW = ("[RC2_Q09_CCG] result=MATCH samples=93636 mismatch=0 axis_changed=1 "
        "low_changed=1 outside=0 hash=1234567890abcdef scope=MODIFIER_CCG")


PUBLISHED = "[RC2_Q09_VIEW] samples=93636 level=4 session_bound=1 scalar=1"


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
                    lines = [VIEW, PUBLISHED] + records("READ")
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


if __name__ == "__main__":
    unittest.main()
