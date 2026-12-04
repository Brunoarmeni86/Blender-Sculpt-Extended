# SPDX-License-Identifier: GPL-2.0-or-later
"""Isolated R4 transaction simulation. No Blender imports or native writes."""

from dataclasses import dataclass, replace
from threading import Lock


@dataclass(frozen=True)
class Identity:
    owner: str
    modifier: str
    topology: int
    layout: int
    storage: int
    payload: int
    evaluator: int
    view: int


@dataclass(frozen=True)
class Master:
    identity: Identity
    channels: tuple[tuple[str, bytes], ...]
    undo: tuple[bytes, ...]
    redo: tuple[bytes, ...]


class RecoverySimulation:
    """Model the admission and commit sequence under one nonblocking owner lock."""

    def __init__(self, master: Master, *, mesh_users: int = 1):
        self._master = master
        self._mesh_users = mesh_users
        self._reservation = Lock()
        self._quarantined = False

    def try_snapshot(self) -> Master | None:
        if not self._reservation.acquire(blocking=False):
            return None
        try:
            return None if self._quarantined else self._master
        finally:
            self._reservation.release()

    def replace_in_fixture(
        self,
        expected: Identity,
        candidate: tuple[tuple[str, bytes], ...],
        independent_reference: tuple[tuple[str, bytes], ...],
        *,
        fault: str = "",
    ) -> str:
        if fault not in {"", "staging", "rebuild", "rollback"}:
            raise ValueError(f"Unknown fixture fault: {fault}")
        if not self._reservation.acquire(blocking=False):
            return "BUSY"
        try:
            if self._quarantined:
                return "QUARANTINED"
            original = self._master
            if self._mesh_users != 1:
                return "SHARED_MESH"
            if original.identity != expected:
                return "STALE_GENERATION"
            schema = tuple((name, len(data)) for name, data in original.channels)
            if (
                not schema
                or len({name for name, _ in schema}) != len(schema)
                or candidate != independent_reference
                or tuple((name, len(data)) for name, data in candidate) != schema
            ):
                return "INVALID_CANDIDATE"
            if fault == "staging":
                return "STAGING_FAILED"

            next_identity = replace(
                expected,
                storage=expected.storage + 1,
                payload=expected.payload + 1,
                evaluator=expected.evaluator + 1,
                view=expected.view + 1,
            )
            # Until views are rebuilt, no read or write can observe this assignment.
            self._master = replace(original, identity=next_identity, channels=candidate)
            if fault == "rollback":
                self._quarantined = True
                return "QUARANTINED"
            if fault == "rebuild":
                self._master = original
                return "ROLLED_BACK"
            return "SIMULATED_COMMIT"
        finally:
            self._reservation.release()
