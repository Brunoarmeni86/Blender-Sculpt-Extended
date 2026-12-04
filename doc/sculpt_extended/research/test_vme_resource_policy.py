import unittest
from vme_resource_policy import (U64, Bytes, Telemetry, Mode, Candidate, State,
                                 decide, samples, color_level, mixed_sample_count,
                                 add, mul)


class Policy(unittest.TestCase):
    def setUp(self):
        self.native = Candidate("n", Mode.NATIVE, False, False, True, Bytes(80, 80, 80, 0))
        self.hybrid = Candidate("h", Mode.HYBRID, True, False, True, Bytes(40, 40, 40, 0))
        self.virtual = Candidate("v", Mode.VIRTUAL, True, False, True, Bytes(20, 20, 20, 0))
        self.candidates = [self.native, self.hybrid, self.virtual]

    def d(self, quads=100, pref="auto", state=State(), now=3000, busy=False,
          available=Bytes(100, 100, 100, 100), reserve=Bytes(),
          outstanding=Bytes(), stamp=None, valid=True, candidates=None):
        t = Telemetry(available, reserve, outstanding, now if stamp is None else stamp, valid)
        return decide(quads, pref, t, self.candidates if candidates is None else candidates,
                      state, now, busy)

    def test_density(self):
        for count, name in [(0, "n"), (9_999_999, "n"), (10_000_000, "h"),
                            (50_000_000, "h"), (50_000_001, "v")]:
            r = self.d(quads=count)
            self.assertEqual((r.action, r.candidate), ("PROPOSE", name))
            self.assertIsNone(r.state.current)

    def test_pressure_all_dimensions(self):
        for a in [Bytes(39, 100, 100, 100), Bytes(100, 39, 100, 100),
                  Bytes(100, 100, 39, 100)]:
            self.assertEqual(self.d(available=a).candidate, "v")
        p = Candidate("p", Mode.VIRTUAL, True, True, True, Bytes(20, 20, 20, 101))
        self.assertEqual(self.d(candidates=[p]).action, "REFUSE")
        self.assertEqual(self.d(reserve=Bytes(20, 20, 20),
                                outstanding=Bytes(41, 41, 41)).candidate, "v")

    def test_preference_and_unsupported(self):
        self.assertEqual(self.d(pref="off", available=Bytes(50, 50, 50)).action, "REFUSE")
        self.assertEqual(self.d(pref="force").candidate, "v")
        bad = Candidate("bad", Mode.VIRTUAL, True, False, False, Bytes())
        self.assertEqual(self.d(pref="force", candidates=[bad]).action, "REFUSE")

    def test_telemetry(self):
        for kwargs in [dict(stamp=1000), dict(stamp=3001), dict(valid=False)]:
            self.assertEqual(self.d(**kwargs).action, "REFUSE")
        self.assertEqual(self.d(available=Bytes(10, 10, 10), reserve=Bytes(20, 20, 20)).action,
                         "REFUSE")

    def test_busy_and_shrink(self):
        self.assertEqual(self.d(quads=100_000_000, state=State("n"), busy=True).candidate, "n")
        r = self.d(state=State("n"), busy=True, available=Bytes(30, 30, 30))
        self.assertEqual(r.action, "REFUSE")
        self.assertTrue(r.shed_preview)
        self.assertEqual(self.d(state=State("n"), available=Bytes(30, 30, 30)).candidate, "v")

    def test_hysteresis(self):
        r = self.d(state=State("v", 0), now=3000)
        self.assertEqual(r.action, "KEEP")
        duplicate = self.d(state=r.state, now=3000)
        self.assertEqual(duplicate.state.observations, 1)
        reused = self.d(state=r.state, now=3500, stamp=3000)
        self.assertEqual((reused.action, reused.state.observations), ("KEEP", 1))
        self.assertEqual(self.d(state=r.state, now=3500).action, "PROPOSE")
        self.assertEqual(self.d(state=r.state, now=4500).action, "KEEP")
        self.assertEqual(self.d(state=r.state, now=3500, available=Bytes(90, 90, 90)).reason,
                         "HEADROOM_HYSTERESIS")
        r = self.d(state=State("v", 2800), now=3000)
        self.assertEqual(self.d(state=r.state, now=3500).action, "KEEP")

    def test_paging_independent(self):
        p = Candidate("p", Mode.VIRTUAL, True, True, True, Bytes(15, 15, 15, 25))
        self.assertEqual(self.d(quads=201_000_000, candidates=[p, self.virtual]).candidate, "p")
        self.assertEqual(self.d(quads=201_000_000, candidates=[p, self.virtual],
                                available=Bytes(100, 100, 100, 10)).candidate, "v")

    def test_invalid_and_overflow(self):
        for fn, args in [(add, (U64, 1)), (mul, (U64, 2)), (samples, (U64, 13)),
                         (samples, (1, 0)), (add, (True,)), (add, (-1,))]:
            with self.assertRaises(ValueError):
                fn(*args)
        with self.assertRaises(ValueError):
            self.d(reserve=Bytes(U64), outstanding=Bytes(1))
        with self.assertRaises(ValueError):
            self.d(candidates=[self.native, self.native])


class Color(unittest.TestCase):
    def test_reference(self):
        self.assertEqual(samples(6144, 7), 25_958_400)
        self.assertEqual(samples(6144, 8), 102_242_304)
        self.assertEqual(samples(6144, 9), 405_805_056)
        self.assertEqual(color_level(6144, 9), (7, 25_958_400, "PRESERVE_OR_CAP"))
        self.assertEqual(color_level(6144, 7, 8), (8, 102_242_304, "GRANDFATHERED"))
        self.assertEqual(color_level(6144, 6, 7)[0], 7)
        self.assertEqual(color_level(6144, 8, 7)[0], 7)

    def test_exact_cap_and_no_layout(self):
        self.assertEqual(color_level(25_000_000, 1)[1], 100_000_000)
        self.assertEqual(color_level(25_000_001, 1), (None, 0, "NO_ADMISSIBLE_LAYOUT"))
        self.assertEqual(mixed_sample_count([(3000, 7), (3144, 8)]),
                         samples(3000, 7) + samples(3144, 8))
        with self.assertRaises(ValueError):
            mixed_sample_count([(U64, 1)])


if __name__ == "__main__":
    unittest.main()
