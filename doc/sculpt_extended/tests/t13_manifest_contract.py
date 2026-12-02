"""T13 offline campaign metadata contract.

No process launcher, environment mutation, execution commands or security
decisions. A valid plan is not permission to run a blocked script.
"""
from dataclasses import dataclass, replace
from enum import Enum
import json
from pathlib import Path
import re
import tempfile
import os
import unittest


SUITES = ("09", "10", "Persistence")
ROLES = frozenset(("binary", "fixture", "launcher", "dense_probe",
                   "persistence_probe", "campaign_runner", "vm_probe_source"))
SOURCE_HEAD = "130a1f6655fa68f753b19d283be44294147dd2df"
BINARY_SHA256 = "6f4bcfa2740d5fe9fa04f9ab3ef3d93816fdb7d2b9a51cdf18c8f391e9fa809e"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(value):
    return type(value) is str and re.fullmatch(r"[a-fA-F0-9]{64}", value) is not None


@dataclass(frozen=True)
class Plan:
    source_head: str
    review_commit: str
    suites: tuple
    # Tuple of (logical role, independently reviewed expected SHA256).
    expected: tuple

    def __post_init__(self):
        require(self.source_head == SOURCE_HEAD, "unexpected T12 source HEAD")
        require(type(self.review_commit) is str and
                re.fullmatch(r"[0-9a-f]{40}", self.review_commit) is not None,
                "review commit must be a full lowercase SHA")
        require(type(self.suites) is tuple and bool(self.suites) and
                all(type(s) is str and s in SUITES for s in self.suites) and
                len(set(self.suites)) == len(self.suites), "invalid suites")
        require(self.suites == tuple(s for s in SUITES if s in self.suites),
                "suites must follow canonical order")
        require(type(self.expected) is tuple and
                all(type(item) is tuple and len(item) == 2 and
                    type(item[0]) is str and item[0] in ROLES and digest(item[1])
                    for item in self.expected), "invalid expected hashes")
        hashes = dict(self.expected)
        require(len(self.expected) == len(hashes) and set(hashes) == ROLES,
                "missing or duplicate artifact role")
        require(hashes["binary"].lower() == BINARY_SHA256,
                "unexpected accepted binary")

    def compare_hashes(self, observed):
        require(type(observed) is dict and set(observed) == ROLES and
                all(digest(v) for v in observed.values()),
                "invalid observed hashes")
        return tuple(sorted(k for k, v in self.expected
                            if observed[k].lower() != v.lower()))


class State(Enum):
    NOT_RUN = "NOT_RUN"
    RUNNING = "RUNNING"
    PASS = "PASS"
    FAIL = "FAIL"
    BLOCKED = "BLOCKED"
    TIMEOUT = "TIMEOUT"
    INCOMPLETE = "INCOMPLETE"


TERMINAL = frozenset((State.PASS, State.FAIL, State.BLOCKED,
                      State.TIMEOUT, State.INCOMPLETE))
ALLOWED = {
    State.NOT_RUN: frozenset((State.RUNNING, State.BLOCKED, State.INCOMPLETE)),
    State.RUNNING: TERMINAL,
}


@dataclass(frozen=True)
class SuiteRecord:
    suite: str
    state: State = State.NOT_RUN
    detail: str = ""

    def __post_init__(self):
        require(self.suite in SUITES and isinstance(self.state, State),
                "invalid suite record")
        require(type(self.detail) is str, "detail must be text")
        if self.state in TERMINAL:
            require(bool(self.detail.strip()), "terminal outcome requires evidence detail")

    def transition(self, target, detail=""):
        require(isinstance(target, State) and
                target in ALLOWED.get(self.state, frozenset()),
                "invalid transition")
        return replace(self, state=target, detail=detail)


@dataclass(frozen=True)
class Manifest:
    run_id: str
    plan: Plan
    records: tuple
    closed: bool = False

    def __post_init__(self):
        require(type(self.run_id) is str and bool(self.run_id.strip()),
                "missing run identity")
        require(isinstance(self.plan, Plan) and type(self.records) is tuple and
                all(isinstance(r, SuiteRecord) for r in self.records) and
                tuple(r.suite for r in self.records) == self.plan.suites,
                "records must match the immutable selection")
        require(type(self.closed) is bool, "invalid closed flag")
        require(sum(r.state is State.RUNNING for r in self.records) <= 1,
                "sequential contract permits one running suite")
        if self.closed:
            require(all(r.state in TERMINAL for r in self.records),
                    "closed manifest has unfinished suites")

    @classmethod
    def initial(cls, run_id, plan):
        return cls(run_id, plan, tuple(SuiteRecord(s) for s in plan.suites))

    def observe(self, suite, target, detail=""):
        require(not self.closed, "closed run")
        require(suite in self.plan.suites, "suite not selected")
        # A security block is never interpreted as an authorization to continue.
        require(not any(r.state is State.BLOCKED for r in self.records) or
                target is State.INCOMPLETE, "blocked campaign cannot resume")
        if target is State.RUNNING:
            index = self.plan.suites.index(suite)
            require(all(r.state in TERMINAL for r in self.records[:index]),
                    "earlier selected suites must be terminal")
        return replace(self, records=tuple(r.transition(target, detail)
                                          if r.suite == suite else r
                                          for r in self.records))

    def close(self):
        return replace(self, closed=True)

    def report(self):
        return {
            "schema": 1, "run_id": self.run_id,
            "source_head": self.plan.source_head,
            "review_commit": self.plan.review_commit,
            "selection": list(self.plan.suites),
            "expected_hashes": dict(self.plan.expected),
            "records": [{"suite": r.suite, "state": r.state.value,
                         "detail": r.detail} for r in self.records],
            "closed": self.closed,
            "requested_suite_results_pass": self.closed and
                all(r.state is State.PASS for r in self.records),
            # Metadata alone cannot prove native correctness.
            "native_acceptance": False,
        }


def write_report_atomic(path, manifest):
    """Replace a local JSON report; single writer, same filesystem.

    Flush file bytes before replace. This is not a power-loss durability
    guarantee for the directory, nor a cross-process locking protocol.
    """
    require(isinstance(manifest, Manifest), "expected Manifest")
    path = Path(path)
    temp = None
    try:
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8",
                                         dir=path.parent, delete=False) as handle:
            temp = Path(handle.name)
            json.dump(manifest.report(), handle, indent=2, allow_nan=False)
            handle.write("\n")
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(temp, path)
    finally:
        if temp is not None and temp.exists():
            temp.unlink()


class ManifestTests(unittest.TestCase):
    def plan(self, suites=SUITES):
        hashes = dict.fromkeys(ROLES, "a" * 64)
        hashes["binary"] = BINARY_SHA256
        return Plan(SOURCE_HEAD, "b" * 40, suites, tuple(sorted(hashes.items())))

    def initial(self):
        return Manifest.initial("synthetic-test", self.plan())

    def test_hash_comparison(self):
        plan = self.plan()
        actual = dict(plan.expected)
        self.assertEqual(plan.compare_hashes(actual), ())
        actual["vm_probe_source"] = "c" * 64
        self.assertEqual(plan.compare_hashes(actual), ("vm_probe_source",))

    def test_missing_role(self):
        plan = self.plan()
        with self.assertRaises(ValueError):
            replace(plan, expected=plan.expected[:-1])

    def test_duplicate_role(self):
        plan = self.plan()
        with self.assertRaises(ValueError):
            replace(plan, expected=plan.expected + plan.expected[:1])

    def test_wrong_binary(self):
        plan = self.plan()
        hashes = dict(plan.expected, binary="a" * 64)
        with self.assertRaises(ValueError):
            replace(plan, expected=tuple(hashes.items()))

    def test_wrong_order(self):
        with self.assertRaises(ValueError):
            self.plan(("10", "09"))

    def test_no_pass_without_running(self):
        with self.assertRaises(ValueError):
            self.initial().observe("09", State.PASS, "claimed")

    def test_no_terminal_without_detail(self):
        with self.assertRaises(ValueError):
            self.initial().observe("09", State.BLOCKED)

    def test_block_stops_run(self):
        m = self.initial().observe("09", State.BLOCKED, "security control")
        with self.assertRaises(ValueError):
            m.observe("10", State.RUNNING)
        m = m.observe("10", State.INCOMPLETE, "not executed")
        m = m.observe("Persistence", State.INCOMPLETE, "not executed").close()
        self.assertFalse(m.report()["requested_suite_results_pass"])

    def test_no_reopen_terminal(self):
        m = self.initial().observe("09", State.RUNNING)
        m = m.observe("09", State.FAIL, "test failure")
        with self.assertRaises(ValueError):
            m.observe("09", State.RUNNING)

    def test_no_parallel_running(self):
        m = self.initial().observe("09", State.RUNNING)
        with self.assertRaises(ValueError):
            m.observe("10", State.RUNNING)

    def test_execution_order(self):
        with self.assertRaises(ValueError):
            self.initial().observe("10", State.RUNNING)

    def test_close_rejects_unfinished(self):
        with self.assertRaises(ValueError):
            self.initial().close()

    def test_pass_is_not_native_acceptance(self):
        m = self.initial()
        for suite in SUITES:
            m = m.observe(suite, State.RUNNING)
            m = m.observe(suite, State.PASS, "synthetic evidence")
        m = m.close()
        self.assertTrue(m.report()["requested_suite_results_pass"])
        self.assertFalse(m.report()["native_acceptance"])

    def test_atomic_report(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "manifest.json"
            m = self.initial()
            write_report_atomic(path, m)
            write_report_atomic(path, m.observe("09", State.RUNNING))
            self.assertEqual(json.loads(path.read_text())["records"][0]["state"],
                             "RUNNING")
            self.assertEqual(list(Path(tmp).iterdir()), [path])


if __name__ == "__main__":
    unittest.main()
