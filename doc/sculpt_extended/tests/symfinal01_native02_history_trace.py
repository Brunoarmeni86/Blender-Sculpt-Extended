# SPDX-License-Identifier: GPL-2.0-or-later
"""Pure diagnostic comparison: no relaxation of the native history oracle."""
import unittest


def describe(expected, actual, labels):
    if expected == actual:
        return None
    if len(expected) != len(actual) or len(expected) != len(labels):
        return {"extent": (len(expected), len(actual), len(labels))}
    differences = {}
    for label, a, b in zip(labels, expected, actual):
        if a == b:
            continue
        if not isinstance(a, (list, tuple)) or not isinstance(b, (list, tuple)):
            differences[label] = {"expected": repr(a)[:512], "actual": repr(b)[:512]}
            continue
        first = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
        differences[label] = {
            "expected_length": len(a), "actual_length": len(b),
            "different_aligned_items": sum(x != y for x, y in zip(a, b)),
            "first_index": first,
            "expected": repr(a[first])[:512] if first < len(a) else "<missing>",
            "actual": repr(b[first])[:512] if first < len(b) else "<missing>",
        }
    return differences


def require_equal(expected, actual, labels, stage):
    # The exact existing predicate is the only success criterion.
    if expected != actual:
        raise RuntimeError(stage + " persistent state mismatch: " + repr(describe(expected, actual, labels)))


class Contract(unittest.TestCase):
    def test_equal(self):
        require_equal(((1, 2),), ((1, 2),), ("points",), "undo")

    def test_values(self):
        result = describe(((1, 2), (3,)), ((1, 4), (5,)), ("points", "mask"))
        self.assertEqual(list(result), ["points", "mask"])
        self.assertEqual(result["points"]["first_index"], 1)
        self.assertEqual(result["mask"]["expected"], "3")
        with self.assertRaisesRegex(RuntimeError, "mask"):
            require_equal(((1,), (2,)), ((1,), (3,)), ("points", "mask"), "redo")

    def test_length(self):
        result = describe(((1,),), ((1, 2),), ("points",))
        self.assertEqual(result["points"]["expected"], "<missing>")
        self.assertEqual(result["points"]["actual"], "2")


if __name__ == "__main__":
    unittest.main()
