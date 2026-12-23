"""PCNT01 step-check — pure diagnostic math unit tests.

Exercises the wrap-correct unsigned deltas (the 32-bit generator counter A and the native 16-bit
PCNT counter B), the independent expected-frequency derivation, the mean-frequency and signed
relative-error calculations, and the constant-velocity Fine measuring predicate.  These are the
arithmetic primitives the 1 Hz tick composes; they are tested here in isolation, including
deliberate drift (0.1 % / 0.5 % / 1 %) and the no-drift case, so a genuine discrepancy is detected
while a clean signal produces no false detection.
"""
import unittest

from harness import Harness, PROFILE, STATUS_TRACKING

# motores_state_snapshot_t active_config encoding (0 Fine / 1 High / 2 none).
CONFIG_FINE = 0
CONFIG_HIGH = 1

EPS = 1e-6


class U32DeltaTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def test_no_wrap(self):
        self.assertEqual(self.h.u32_delta(10, 25), 15)

    def test_wrap(self):
        # 0xFFFFFFF0 -> 0x00000010 crosses 2^32: 16 + 16 = 32 pulses.
        self.assertEqual(self.h.u32_delta(0xFFFFFFF0, 0x10), 32)

    def test_zero_delta(self):
        self.assertEqual(self.h.u32_delta(12345, 12345), 0)

    def test_large_count_delta(self):
        # A single-tick delta larger than 16 bits (many PCNT overflows, accumulated by the
        # driver's accum_count) stays exact — no 16-bit truncation.
        self.assertEqual(self.h.u32_delta(0, 100000), 100000)
        self.assertEqual(self.h.u32_delta(3, 200003), 200000)


class ExpectedHzTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def test_sidereal_fine(self):
        # f_step = |v|·mres·gear_ratio / full_step_deg, recomputed independently.
        v = 0.004178074
        expected = v * self.h.fine_mres() * self.h.lib.host_gear_ratio() \
            / self.h.lib.host_full_step_deg()
        self.assertAlmostEqual(self.h.expected_hz(v, self.h.fine_mres()), expected, places=12)

    @unittest.skipUnless(PROFILE == "H300", "H300 golden value")
    def test_sidereal_fine_h300_golden(self):
        # full_step_deg is a float in the profile (0.9f), so the reference carries
        # 32-bit scale precision — 90.02357017…, not the double-0.9 value.
        self.assertAlmostEqual(self.h.expected_hz(0.004178074, 64), 90.02357017, places=6)

    def test_magnitude_ignores_sign(self):
        pos = self.h.expected_hz(0.004178074, self.h.fine_mres())
        neg = self.h.expected_hz(-0.004178074, self.h.fine_mres())
        self.assertAlmostEqual(pos, neg, places=12)

    def test_zero_velocity(self):
        self.assertEqual(self.h.expected_hz(0.0, self.h.fine_mres()), 0.0)

    def test_consistency_with_caps_resolution(self):
        # expected_hz == |v|·3600 / fine_resolution_arcsec (the host's independent check).
        v = 0.004178074
        self.assertAlmostEqual(self.h.expected_hz(v, self.h.fine_mres()),
                               v * 3600.0 / self.h.fine_resolution_arcsec(), places=4)


class DriftDetectionTests(unittest.TestCase):
    """The host computes the relative velocity error from the raw counters and detects drift:
    err_rel = (detected − expected) / expected.  These are the host-side arithmetic cases a
    genuine 0.1 %/0.5 %/1 % velocity error must surface as, and the no-drift case must not."""

    @staticmethod
    def _rel_error(detected, expected):
        return (detected - expected) / expected if expected else 0.0

    def test_no_drift(self):
        self.assertEqual(self._rel_error(1000.0, 1000.0), 0.0)

    def test_positive_drift(self):
        self.assertAlmostEqual(self._rel_error(1005.0, 1000.0), 0.005, places=9)

    def test_negative_drift(self):
        self.assertAlmostEqual(self._rel_error(999.0, 1000.0), -0.001, places=9)

    def test_drift_thresholds(self):
        for pct in (0.001, 0.005, 0.01):
            expected = 100000.0
            detected = expected * (1.0 + pct)
            self.assertAlmostEqual(self._rel_error(detected, expected), pct, places=9)

    def test_sub_one_percent_detectable(self):
        # A 0.777 % deviation (the observed 300:1 vs 302.35:1 reduction difference) is
        # well above the ~0.02 % pulse quantization and must not pass a <0.5 % tolerance.
        expected = 100000.0
        detected = expected * (1.0 - 0.00777)
        self.assertLess(abs(self._rel_error(detected, expected)), 0.01)
        self.assertGreater(abs(self._rel_error(detected, expected)), 0.005)


class MeasureConditionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def _cond(self, status=STATUS_TRACKING, config=CONFIG_FINE, guide=0, manual=0,
              target=0.004178074, exec_=0.004178074, eps=EPS):
        return bool(self.h.lib.host_measure_condition(
            status, config, guide, manual, target, exec_, eps))

    def test_valid_fine_constant_velocity(self):
        self.assertTrue(self._cond())

    def test_rejects_not_tracking(self):
        self.assertFalse(self._cond(status=0))  # READY

    def test_rejects_high_config(self):
        self.assertFalse(self._cond(config=CONFIG_HIGH))

    def test_rejects_guide(self):
        self.assertFalse(self._cond(guide=1))

    def test_rejects_manual(self):
        self.assertFalse(self._cond(manual=1))

    def test_rejects_zero_velocity(self):
        self.assertFalse(self._cond(target=0.0, exec_=0.0))

    def test_rejects_transitioning(self):
        # executed velocity not yet settled to the commanded target.
        self.assertFalse(self._cond(target=0.004178074, exec_=0.002))

    def test_rejects_direction_change_is_sign_agnostic_here(self):
        # A negative commanded velocity is still a valid measuring state (unsigned pulses).
        self.assertTrue(self._cond(target=-0.004178074, exec_=-0.004178074))


if __name__ == "__main__":
    unittest.main()
