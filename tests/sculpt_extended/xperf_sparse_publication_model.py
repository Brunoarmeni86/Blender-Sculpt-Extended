"""XP01-A: sparse publication contract model, not Blender native code.
Run with Python 3; no dependencies, no dense sample allocation.
"""
import unittest


class SparsePublication:
    def __init__(self, total_pages):
        self.total_pages = total_pages
        self.epoch = 0
        self.versions = {}
        self.values = {}

    def ticket(self, page):
        if not 0 <= page < self.total_pages:
            raise IndexError(page)
        return self.epoch, self.versions.get(page, 0)

    def commit(self, changes):
        # Validate all dependencies before any publication.
        for page, (expected, value) in changes.items():
            if self.ticket(page) != expected:
                return False
        for page, (expected, value) in changes.items():
            self.values[page] = value
            self.versions[page] = expected[1] + 1
        return True

    def completion_valid(self, page, ticket):
        return self.ticket(page) == ticket

    def invalidate_topology(self):
        self.epoch += 1
        self.values.clear()
        self.versions.clear()


class TestContract(unittest.TestCase):
    def test_sparse_scaling(self):
        for total in (25_000, 50_000, 100_000, 150_000, 300_000):
            store = SparsePublication(total)
            pages = (0, 7, total - 1)
            self.assertTrue(store.commit({p: (store.ticket(p), 42) for p in pages}))
            self.assertEqual(len(store.values), 3)
            self.assertEqual(len(store.versions), 3)

    def test_atomic_rejection(self):
        store = SparsePublication(100)
        stale = store.ticket(3)
        self.assertTrue(store.commit({3: (stale, 8)}))
        self.assertFalse(store.commit({4: (store.ticket(4), 9), 3: (stale, 7)}))
        self.assertNotIn(4, store.values)
        self.assertEqual(store.values[3], 8)

    def test_undo_as_new_revision(self):
        store = SparsePublication(100)
        self.assertTrue(store.commit({3: (store.ticket(3), 5)}))
        old = store.ticket(3)
        self.assertTrue(store.commit({3: (old, 8)}))
        self.assertTrue(store.commit({3: (store.ticket(3), 5)}))
        self.assertFalse(store.completion_valid(3, old))
        self.assertEqual(store.values[3], 5)

    def test_epoch_rejects_stale_completion(self):
        store = SparsePublication(100)
        old = store.ticket(3)
        store.invalidate_topology()
        self.assertFalse(store.completion_valid(3, old))
        self.assertFalse(store.commit({3: (old, 5)}))


if __name__ == "__main__":
    unittest.main()
