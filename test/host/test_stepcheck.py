"""PCNT01 step-check — host integration tests.

Drives the production step generator against the PCNT mock (which counts the same STEP rising
edges the generator emits, simulating the external STEP -> GPIO41/42 feedback) and verifies the raw
counters reconcile during a constant-velocity Fine (sidereal) tracking session.  The mathematical
reference (counter A emitted vs reference C expected) works in every profile; the physical detection
(counter B detected) works only when the profile declares a feedback bridge (H300).
"""
import time
import unittest

from harness import Harness, STATUS_TRACKING, SIDEREAL_DPS

VALID_MEASURING = 1
VALID_INVALIDATED = 2


class StepCheckMathTests(unittest.TestCase):
    """The mathematical A−C reference works in every profile, with or without PCNT feedback."""

    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()
        self.h.lib.host_set_dec_deg(90.0)   # DEC clear of the pole and limits

    def test_mathematical_reconciles_all_profiles(self):
        h = self.h
        self.assertEqual(h.lib.host_tracking_start(SIDEREAL_DPS, 0.0, 1), 0)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING)
        ra0 = h.lib.host_ra_steps()
        h.wait_until(lambda: h.lib.host_ra_steps() != ra0, 1.0, "RA moves")

        h.stepcheck_tick()          # open tick: establishes the baseline, no accumulation
        time.sleep(0.5)
        h.stepcheck_tick()
        s = h.stepcheck_sample()

        self.assertEqual(s.ra_valid, VALID_MEASURING)
        # The mathematical reference is always present: expected tracks emitted.
        self.assertGreater(s.ra_emitted_valid, 0, "no pulses were emitted")
        self.assertLess(abs(s.ra_expected - s.ra_emitted_valid), 2.0,
                        "expected drifted from emitted")
        # detected is either the real PCNT count or the explicit "unavailable" sentinel.
        if s.available:
            self.assertEqual(s.ra_detected_valid, s.ra_emitted_valid)
            self.assertEqual(s.ra_detected_total, s.ra_emitted_total)
        else:
            self.assertEqual(s.ra_detected_valid, -1)
            self.assertEqual(s.ra_detected_total, -1)


class StepCheckIntegrationTests(unittest.TestCase):
    """Physical emission consistency (A == B) and window invalidation — requires PCNT (H300)."""

    @classmethod
    def setUpClass(cls):
        cls.h = Harness()
        cls.available = cls.h.stepcheck_available()

    def setUp(self):
        self.h.reset()
        self.h.lib.host_set_dec_deg(90.0)   # DEC clear of the pole and limits
        if not self.available:
            self.skipTest("PCNT detection disabled for this profile")

    def _tick_after_motion(self, seconds):
        time.sleep(seconds)
        self.h.stepcheck_tick()

    def _start_sidereal_tracking(self):
        h = self.h
        self.assertEqual(h.lib.host_tracking_start(SIDEREAL_DPS, 0.0, 1), 0)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING)
        ra0 = h.lib.host_ra_steps()
        h.wait_until(lambda: h.lib.host_ra_steps() != ra0, 1.0, "RA moves")

    def test_sidereal_counters_reconcile(self):
        h = self.h
        self._start_sidereal_tracking()

        h.stepcheck_tick()          # open tick: establishes the baseline, no accumulation
        self._tick_after_motion(0.5)
        s = h.stepcheck_sample()

        self.assertTrue(s.available)
        self.assertEqual(s.ra_valid, VALID_MEASURING)
        # A (emitted) and B (detected) count the same rising edges on the host: both the
        # valid-period accumulators and the absolute totals must match.
        self.assertEqual(s.ra_emitted_valid, s.ra_detected_valid,
                         "emitted != detected (valid period)")
        self.assertEqual(s.ra_emitted_total, s.ra_detected_total,
                         "emitted != detected (absolute)")
        # C (expected) tracks emitted within one pulse of quantization.
        self.assertGreater(s.ra_emitted_valid, 0, "no pulses were emitted")
        self.assertLess(abs(s.ra_expected - s.ra_emitted_valid), 2.0,
                        "expected drifted from emitted")

    def test_no_false_emission_detection(self):
        h = self.h
        self._start_sidereal_tracking()
        h.stepcheck_tick()
        self._tick_after_motion(0.3)
        s = h.stepcheck_sample()
        # No drift injected: the host-side relative error stays near zero (within one pulse
        # of quantization over the window), and the absolute emission delta stays zero.
        err_rel = (s.ra_detected_valid - s.ra_expected) / s.ra_expected
        self.assertAlmostEqual(err_rel, 0.0, delta=0.05)
        self.assertEqual(s.ra_detected_total - s.ra_emitted_total, 0)

    def test_invalidation_on_guide(self):
        h = self.h
        self._start_sidereal_tracking()
        h.stepcheck_tick()
        self._tick_after_motion(0.2)
        self.assertEqual(h.stepcheck_sample().ra_valid, VALID_MEASURING)

        # A PulseGuide changes the commanded velocity: the window must invalidate.
        self.assertEqual(h.lib.host_motors_guide(0, SIDEREAL_DPS * 0.5, 250), 0)
        self._tick_after_motion(0.05)
        self.assertEqual(h.stepcheck_sample().ra_valid, VALID_INVALIDATED)

    def test_transient_guide_invalidates_between_samples(self):
        # A guide shorter than the ~1 Hz sample interval starts and finishes between two
        # ticks; the motors measurement epoch must still invalidate the window so its extra
        # displacement is never counted as a valid constant-velocity measurement.
        h = self.h
        self._start_sidereal_tracking()
        h.stepcheck_tick()
        self._tick_after_motion(0.2)
        self.assertEqual(h.stepcheck_sample().ra_valid, VALID_MEASURING)

        self.assertEqual(h.lib.host_motors_guide(0, SIDEREAL_DPS * 0.5, 5), 0)  # 5 ms
        time.sleep(0.1)   # the guide expires before the next tick
        h.stepcheck_tick()
        self.assertEqual(h.stepcheck_sample().ra_valid, VALID_INVALIDATED)

    def test_invalidation_on_stop(self):
        h = self.h
        self._start_sidereal_tracking()
        h.stepcheck_tick()
        self._tick_after_motion(0.2)
        self.assertEqual(h.stepcheck_sample().ra_valid, VALID_MEASURING)

        h.lib.host_tracking_stop()
        h.stepcheck_tick()
        self.assertNotEqual(h.stepcheck_sample().ra_valid, VALID_MEASURING)


if __name__ == "__main__":
    unittest.main()
