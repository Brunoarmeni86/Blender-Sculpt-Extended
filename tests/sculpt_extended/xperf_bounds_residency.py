"""XP05-A1 / XP02-A1: isolated exactness and residency contracts."""
import math
import random
import struct
import unittest
from collections import OrderedDict


def fold(points):
    lo = [3.4028234663852886e38] * 3
    hi = [-3.4028234663852886e38] * 3
    for p in points:
        for k, x in enumerate(p):
            lo[k] = lo[k] if lo[k] < x else x
            hi[k] = hi[k] if x < hi[k] else x
    return lo, hi


def cached_bounds(faces, order):
    cache = []
    for face in faces:
        if not face or any(not math.isfinite(x) for p in face for x in p):
            return None
        cache.append(fold(face))
    lo, hi = fold([])
    for i in order:
        a, b = cache[i]
        for k in range(3):
            lo[k] = lo[k] if lo[k] < a[k] else a[k]
            hi[k] = hi[k] if b[k] < hi[k] else b[k]
    return lo, hi


def bits(bounds):
    return struct.pack('6f', *(bounds[0] + bounds[1]))


class Cache:
    """Serialized model. Backing is authoritative; dirty bytes are retained until ack."""
    def __init__(self, total, cap, read, write):
        if total <= 0 or cap <= 0:
            raise ValueError('layout')
        self.total, self.cap = total, cap
        self.read, self.write = read, write
        self.pages = OrderedDict()
        self.epoch = 1

    def get(self, page):
        if not 0 <= page < self.total:
            raise IndexError(page)
        if page in self.pages:
            self.pages.move_to_end(page)
            return self.pages[page][0]
        victim = None
        if len(self.pages) == self.cap:
            victim = next((p for p, (_, dirty, pins) in self.pages.items()
                           if not dirty and not pins), None)
            if victim is None:
                return None
        payload = self.read(page)
        if payload is None:
            return None
        if victim is not None:
            del self.pages[victim]
        self.pages[page] = (bytes(payload), False, 0)
        return self.pages[page][0]

    def pin(self, page):
        if self.get(page) is None:
            return False
        value, dirty, pins = self.pages[page]
        self.pages[page] = value, dirty, pins + 1
        return True

    def unpin(self, page):
        value, dirty, pins = self.pages[page]
        if not pins:
            raise ValueError('unbalanced lease')
        self.pages[page] = value, dirty, pins - 1

    def edit(self, page, value):
        if page not in self.pages or not self.pages[page][2]:
            return False
        _, _, pins = self.pages[page]
        self.pages[page] = bytes(value), True, pins
        return True

    def flush(self, page, epoch):
        if epoch != self.epoch or page not in self.pages:
            return False
        value, dirty, pins = self.pages[page]
        if pins:
            return False
        if dirty and not self.write(page, value):
            return False
        self.pages[page] = value, False, 0
        return True

    def rebind(self):
        if any(dirty or pins for _, dirty, pins in self.pages.values()):
            return False
        self.pages.clear()
        self.epoch += 1
        return True


class Tests(unittest.TestCase):
    def test_bounds(self):
        rng = random.Random(427)
        values = [-9., -1., -0., 0., 1., 9.]
        for _ in range(5000):
            faces = [[tuple(rng.choice(values) for _ in range(3))
                      for _ in range(rng.randrange(1, 16))]
                     for _ in range(rng.randrange(1, 12))]
            order = list(range(len(faces)))
            rng.shuffle(order)
            self.assertEqual(bits(cached_bounds(faces, order)),
                             bits(fold(p for i in order for p in faces[i])))

    def test_nonfinite_and_empty(self):
        for x in (math.nan, math.inf, -math.inf):
            self.assertIsNone(cached_bounds([[(x, 0., 0.)]], [0]))
        self.assertIsNone(cached_bounds([[]], [0]))
        self.assertEqual(bits(cached_bounds([], [])), bits(fold([])))

    def test_dirty_and_pinned(self):
        backing = {0: b'a', 1: b'b', 2: b'c'}
        fail = [True]
        def write(p, v):
            if fail[0]:
                return False
            backing[p] = v
            return True
        c = Cache(3, 2, backing.get, write)
        self.assertTrue(c.pin(0))
        self.assertTrue(c.edit(0, b'A'))
        self.assertTrue(c.pin(1))
        self.assertIsNone(c.get(2))
        self.assertFalse(c.flush(0, c.epoch))
        c.unpin(0)
        self.assertFalse(c.flush(0, c.epoch))
        self.assertFalse(c.rebind())
        self.assertEqual(c.get(0), b'A')
        self.assertIsNone(c.get(2))
        fail[0] = False
        self.assertTrue(c.flush(0, c.epoch))
        self.assertEqual(c.get(2), b'c')
        self.assertEqual(backing[0], b'A')
        c.unpin(1)
        old = c.epoch
        self.assertTrue(c.rebind())
        self.assertEqual(c.get(0), b'A')
        self.assertFalse(c.flush(0, old))

    def test_failed_load(self):
        c = Cache(3, 1, lambda p: b'a' if p == 0 else None, lambda p,v: True)
        self.assertEqual(c.get(0), b'a')
        self.assertIsNone(c.get(1))
        self.assertEqual(list(c.pages), [0])
        self.assertFalse(c.edit(0, b'X'))

    def test_fixed_working_set(self):
        for total in (25000, 50000, 100000, 150000, 300000):
            c = Cache(total, 8, lambda p: bytes(64), lambda p,v: True)
            for i in range(1000):
                self.assertEqual(c.get((i * 71) % total), bytes(64))
                self.assertLessEqual(len(c.pages), 8)


if __name__ == '__main__':
    unittest.main()
