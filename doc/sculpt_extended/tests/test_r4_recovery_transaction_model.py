# SPDX-License-Identifier: GPL-2.0-or-later

from dataclasses import replace
import unittest

from r4_recovery_transaction_model import Identity, Master, RecoverySimulation


class RecoverySimulationTests(unittest.TestCase):
    def setUp(self):
        self.identity = Identity("mesh", "multires", 1, 2, 3, 4, 5, 6)
        self.master = Master(
            self.identity, (("displacement", b"AAA"), ("mask", b"M")), (b"undo",), (b"redo",)
        )
        self.candidate = (("displacement", b"BBB"), ("mask", b"N"))
        self.simulation = RecoverySimulation(self.master)

    def recover(self, *, fault=""):
        return self.simulation.replace_in_fixture(
            self.identity, self.candidate, self.candidate, fault=fault
        )

    def test_exact_commit_preserves_history_and_invalidates_old_generations(self):
        self.assertEqual(self.recover(), "SIMULATED_COMMIT")
        observed = self.simulation.try_snapshot()
        self.assertEqual(
            observed, replace(self.master, identity=Identity("mesh", "multires", 1, 2, 4, 5, 6, 7),
                              channels=self.candidate)
        )
        self.assertEqual(self.recover(), "STALE_GENERATION")

    def test_rejects_changes_to_identity_even_when_snapshot_payload_matches(self):
        for field in ("owner", "modifier", "topology", "layout", "storage", "payload", "evaluator", "view"):
            with self.subTest(field=field):
                old = getattr(self.identity, field)
                invalid = replace(self.identity, **{field: old + 1 if isinstance(old, int) else old + "-other"})
                self.assertEqual(
                    self.simulation.replace_in_fixture(invalid, self.candidate, self.candidate),
                    "STALE_GENERATION",
                )
                self.assertEqual(self.simulation.try_snapshot(), self.master)

    def test_exact_reference_and_all_channel_layout_are_required(self):
        for candidate, reference in (
            (self.candidate, self.master.channels),
            (self.candidate[:1], self.candidate[:1]),
            ((("displacement", b"long"), ("mask", b"N")), (("displacement", b"long"), ("mask", b"N"))),
        ):
            with self.subTest(candidate=candidate, reference=reference):
                self.assertEqual(
                    self.simulation.replace_in_fixture(self.identity, candidate, reference),
                    "INVALID_CANDIDATE",
                )
                self.assertEqual(self.simulation.try_snapshot(), self.master)

    def test_shared_mesh_and_busy_reservation_refuse_without_mutation(self):
        shared = RecoverySimulation(self.master, mesh_users=2)
        self.assertEqual(
            shared.replace_in_fixture(self.identity, self.candidate, self.candidate), "SHARED_MESH"
        )
        self.assertEqual(shared.try_snapshot(), self.master)
        with self.simulation._reservation:
            self.assertEqual(self.recover(), "BUSY")
            self.assertIsNone(self.simulation.try_snapshot())
        self.assertEqual(self.simulation.try_snapshot(), self.master)

    def test_failures_preserve_snapshot_until_rollback_cannot_be_proven(self):
        self.assertEqual(self.recover(fault="staging"), "STAGING_FAILED")
        self.assertEqual(self.simulation.try_snapshot(), self.master)
        self.assertEqual(self.recover(fault="rebuild"), "ROLLED_BACK")
        self.assertEqual(self.simulation.try_snapshot(), self.master)
        self.assertEqual(self.recover(fault="rollback"), "QUARANTINED")
        self.assertIsNone(self.simulation.try_snapshot())
        self.assertEqual(self.recover(), "QUARANTINED")


if __name__ == "__main__":
    unittest.main()
