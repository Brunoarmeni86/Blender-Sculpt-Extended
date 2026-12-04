# SPDX-License-Identifier: GPL-2.0-or-later
"""Validate a separate D4 filter modal trace. No geometry/Undo authority."""
import argparse
from pathlib import Path
import unittest

BUSY = ("FLUSH_BUSY", 1)
ROUTES = {
    "mesh-confirm": ("FILTER", (BUSY, ("FILTER_CONFIRM_BEFORE", 1),
                                ("FILTER_CONFIRM_RETURN", 0))),
    "mesh-cancel": ("FILTER", (BUSY, ("FILTER_CANCEL_BEFORE", 1),
                               BUSY, ("FILTER_CANCEL_AFTER", 1),
                               ("FILTER_CANCEL_RETURN", 0))),
    "cloth-finish": ("CLOTH", (BUSY, ("CLOTH_FINISH_BEFORE", 1),
                               ("CLOTH_FINISH_RETURN", 0))),
}


def validate_trace(data, route):
    prefix, end = ROUTES[route]
    step = (BUSY, (prefix + "_STEP_BEFORE", 1),
            BUSY, (prefix + "_STEP_AFTER", 1))
    # Native emitter opens binary; exact LF and ASCII required.
    lines = data.decode("ascii").split("\n")
    n = len(lines) - 2
    if n < len(step) + len(end) or lines[-1] != "" or lines[-2] != f"END,{n}":
        raise ValueError("Missing complete steps or exact footer")
    remainder = n - len(end)
    if remainder % len(step):
        raise ValueError("Partial filter step")
    steps = remainder // len(step)
    for i, line in enumerate(lines[:n]):
        event, refused = step[i % len(step)] if i < remainder else end[i - remainder]
        if line != f"D4,{i+1},{event},{refused},0":
            raise ValueError(f"Unexpected record at line {i+1}")
    return {"route": route, "steps": steps, "events": n,
            "busy_refusals": steps * 2 + sum(e == BUSY for e in end),
            "production_authority": False}


def fixture(route, steps=2):
    prefix, end = ROUTES[route]
    events = (BUSY, (prefix + "_STEP_BEFORE", 1),
              BUSY, (prefix + "_STEP_AFTER", 1)) * steps + end
    return ("".join(f"D4,{i+1},{event},{refused},0\n"
                    for i, (event, refused) in enumerate(events))
            + f"END,{len(events)}\n").encode("ascii")


class Tests(unittest.TestCase):
    def test_routes(self):
        for route in ROUTES:
            with self.subTest(route=route):
                self.assertEqual(validate_trace(fixture(route), route)["steps"], 2)

    def test_no_step(self):
        for route in ROUTES:
            with self.assertRaises(ValueError):
                validate_trace(fixture(route, 0), route)

    def test_corruption(self):
        data = fixture("mesh-cancel")
        bad = [
            b"", data[:-1], data.replace(b"END,13", b"END,14"),
            data.replace(b"STEP_BEFORE,1,0", b"STEP_BEFORE,0,0", 1),
            data.replace(b"RETURN,0,0", b"RETURN,1,0"),
            data.replace(b"D4,2,", b"D4,1,", 1),
            data.replace(b"FILTER_STEP_AFTER", b"CLOTH_STEP_AFTER", 1),
            data.replace(b"FLUSH_BUSY", b"FILTER_BEGIN", 1),
            data.replace(b",1,0", b",1,1", 1),
            data.replace(b"FILTER_CANCEL_AFTER", b"FILTER_CANCEL_AFTE", 1),
            data.replace(b"\n", b"\r\n"),
            b"extra\n" + data,
        ]
        for candidate in bad:
            with self.subTest(candidate=candidate[:80]):
                with self.assertRaises(ValueError):
                    validate_trace(candidate, "mesh-cancel")

    def test_wrong_route(self):
        with self.assertRaises(ValueError):
            validate_trace(fixture("mesh-confirm"), "cloth-finish")

    def test_refusal_count(self):
        self.assertEqual(validate_trace(fixture("mesh-cancel"), "mesh-cancel")["busy_refusals"], 6)
        self.assertEqual(validate_trace(fixture("cloth-finish"), "cloth-finish")["busy_refusals"], 5)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--route", choices=ROUTES)
    parser.add_argument("--path", type=Path)
    args = parser.parse_args()
    if args.self_test:
        suite = unittest.defaultTestLoader.loadTestsFromTestCase(Tests)
        raise SystemExit(0 if unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful() else 1)
    if not args.route or not args.path:
        parser.error("--route and --path are required")
    print(validate_trace(args.path.read_bytes(), args.route))
