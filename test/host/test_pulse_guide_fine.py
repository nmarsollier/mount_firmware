"""Host tests — default PulseGuide (0.25 deg/s) compatibility within Fine (MA09 CP2-R R01/R02).

The approved Fine ceiling (0.26 deg/s) was selected so the gateway's default guide correction of
0.25 deg/s composes with ordinary sidereal tracking inside Fine.  These tests drive the production
guide-admission path (`motors_motion_guide`) inside a Fine session established through the unified
TRACKING command, and verify:

- a ±0.25 deg/s guide composes with a ±sidereal base on both axes and is admitted inside Fine
  (never saturated);
- the executed correction displacement matches `(base + guide) × duration` within a justified
  quantization/timing tolerance (which also proves the correction duration is preserved);
- the correction runs the full requested duration (independent wall-clock timing tolerance);
- a guide whose composed velocity exceeds the Fine ceiling is rejected non-destructively, leaving
  the admitted base velocity and the active configuration/MRES/StealthChop unchanged;
- a rejected replacement guide preserves a previously active valid correction;
- simultaneous admissible guide corrections on both axes compose independently.

The expected composed velocities are independent literals from the approved specification, not
derived from the production configuration.
"""
import unittest

from harness import Harness, STATUS_TRACKING, SIDEREAL_DPS

MOTOR_OK = 0
MOTOR_ERR_OUT_OF_RANGE = 2
CONFIG_FINE = 0

GUIDE_DEFAULT_DPS = 0.25
# A guide magnitude that composes over the Fine ceiling of every profile (Fine effective velocity
# is at most ~1.6 deg/s), so it is rejected without promotion or saturation.
OVER_FINE_GUIDE_DPS = 2.0


class PulseGuideFineTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _steps_per_deg(self):
        return (self.h.canonical_microsteps() * self.h.lib.host_gear_ratio()
                / self.h.lib.host_full_step_deg())

    def _begin_fine(self, base_ra=0.0, base_dec=0.0):
        self.assertEqual(self.h.lib.host_tracking_start(base_ra, base_dec, 1), MOTOR_OK)
        self.h.wait_status(STATUS_TRACKING)
        self.assertEqual(self.h.lib.host_continuous_config(), CONFIG_FINE)

    def _axis_steps(self, axis):
        return self.h.lib.host_ra_steps() if axis == 0 else self.h.lib.host_dec_steps()

    def _axis_velocity_dps(self, axis):
        return (self.h.lib.host_ra_velocity_dps() if axis == 0
                else self.h.lib.host_dec_velocity_dps())

    def _assert_admitted(self, axis, base_dps, guide_dps, duration_ms=500):
        h = self.h
        base_ra = base_dps if axis == 0 else 0.0
        base_dec = base_dps if axis == 1 else 0.0
        self._begin_fine(base_ra, base_dec)
        mres = h.lib.host_microsteps_active()
        chop = h.lib.host_chop_mode()
        before = self._axis_steps(axis)
        self.assertEqual(h.lib.host_motors_guide(axis, guide_dps, duration_ms), MOTOR_OK)
        self.assertEqual(h.lib.host_continuous_config(), CONFIG_FINE,
                         "Fine configuration preserved")
        self.assertEqual(h.lib.host_microsteps_active(), mres, "MRES unchanged")
        self.assertEqual(h.lib.host_chop_mode(), chop, "StealthChop unchanged")
        h.wait_not_guiding(timeout=5.0)
        after = self._axis_steps(axis)
        # The base also runs during the guide; the composed displacement is (base+guide)×T.
        # The equality (within quantization/timing tolerance) proves the correction was applied
        # at the full requested rate and for the full requested duration (never saturated/truncated).
        expected = (base_dps + guide_dps) * (duration_ms / 1000.0) * self._steps_per_deg()
        self.assertAlmostEqual(after - before, expected, delta=abs(expected) * 0.10)
        self.assertEqual(h.lib.host_tracking_maintained(), 1,
                         "base tracking remains admitted after the guide")

    def _assert_rejected(self, axis, base_dps, guide_dps):
        h = self.h
        base_ra = base_dps if axis == 0 else 0.0
        base_dec = base_dps if axis == 1 else 0.0
        self._begin_fine(base_ra, base_dec)
        mres = h.lib.host_microsteps_active()
        chop = h.lib.host_chop_mode()
        self.assertEqual(h.lib.host_motors_guide(axis, guide_dps, 500), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_continuous_config(), CONFIG_FINE,
                         "Fine configuration preserved on rejection")
        self.assertEqual(h.lib.host_microsteps_active(), mres, "MRES unchanged on rejection")
        self.assertEqual(h.lib.host_chop_mode(), chop, "StealthChop unchanged on rejection")
        self.assertEqual(h.lib.host_guiding(), 0, "no new guide correction published")
        self.assertEqual(h.lib.host_tracking_maintained(), 1,
                         "session preserved on rejection")
        self.assertAlmostEqual(self._axis_velocity_dps(axis), base_dps, places=6,
                               msg="admitted base velocity unchanged after rejection")

    # ── the four sign combinations of ±sidereal base × ±0.25 guide (RA) ────

    def test_positive_base_positive_guide_ra(self):
        self._assert_admitted(0, +SIDEREAL_DPS, +GUIDE_DEFAULT_DPS)

    def test_positive_base_negative_guide_ra(self):
        self._assert_admitted(0, +SIDEREAL_DPS, -GUIDE_DEFAULT_DPS)

    def test_negative_base_negative_guide_ra(self):
        self._assert_admitted(0, -SIDEREAL_DPS, -GUIDE_DEFAULT_DPS)

    def test_negative_base_positive_guide_ra(self):
        self._assert_admitted(0, -SIDEREAL_DPS, +GUIDE_DEFAULT_DPS)

    # ── the four sign combinations on DEC, including nonzero DEC base ──────

    def test_positive_base_positive_guide_dec(self):
        self._assert_admitted(1, +SIDEREAL_DPS, +GUIDE_DEFAULT_DPS)

    def test_positive_base_negative_guide_dec(self):
        self._assert_admitted(1, +SIDEREAL_DPS, -GUIDE_DEFAULT_DPS)

    def test_negative_base_negative_guide_dec(self):
        self._assert_admitted(1, -SIDEREAL_DPS, -GUIDE_DEFAULT_DPS)

    def test_negative_base_positive_guide_dec(self):
        self._assert_admitted(1, -SIDEREAL_DPS, +GUIDE_DEFAULT_DPS)

    # ── composed velocity over the Fine ceiling is rejected ────────────────

    def test_guide_over_fine_ceiling_rejected(self):
        # A 2.0 deg/s guide composes with +sidereal to ~2.0, above the Fine ceiling → rejected.
        self._assert_rejected(0, SIDEREAL_DPS, OVER_FINE_GUIDE_DPS)

    # ── rejected replacement preserves a previously active valid guide ─────

    def test_rejected_replacement_preserves_active_guide(self):
        h = self.h
        self._begin_fine(SIDEREAL_DPS, 0.0)
        self.assertEqual(h.lib.host_motors_guide(0, 0.1, 1000), MOTOR_OK)  # valid guide
        self.assertEqual(h.lib.host_guiding(), 1)
        ra0 = h.lib.host_ra_steps()
        above = self.h.fine_max_velocity_dps() + 0.5   # composes over the Fine ceiling
        self.assertEqual(h.lib.host_motors_guide(0, above, 500), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_guiding(), 1, "original guide preserved by rejected replacement")
        # The original correction still runs to its original expiry and displacement.
        h.wait_not_guiding(timeout=5.0)
        ra1 = h.lib.host_ra_steps()
        expected = (SIDEREAL_DPS + 0.1) * 1.0 * self._steps_per_deg()
        self.assertAlmostEqual(ra1 - ra0, expected, delta=abs(expected) * 0.10)

    # ── correction duration preservation ───────────────────────────────────

    def test_guide_duration_preserved(self):
        h = self.h
        self._begin_fine(SIDEREAL_DPS, 0.0)
        duration_ms = 500
        start_us = h.lib.host_time_now_us()
        self.assertEqual(h.lib.host_motors_guide(0, 0.2, duration_ms), MOTOR_OK)
        h.wait_not_guiding(timeout=5.0)
        # Measure on the host's virtual clock (the same source the generator's tick counter
        # is derived from), so the observed duration tracks the requested duration.
        elapsed_ms = (h.lib.host_time_now_us() - start_us) / 1000.0
        # The correction runs the full requested duration: it must not end materially early
        # (truncation) nor outlive the request beyond the coordinator/polling granularity.
        self.assertGreaterEqual(elapsed_ms, duration_ms * 0.95,
                                "guide ended materially early (truncated)")
        self.assertLess(elapsed_ms, duration_ms + 100.0,
                        "guide outlived the requested duration")

    # ── simultaneous admissible corrections on both axes ───────────────────

    def test_simultaneous_guides_both_axes(self):
        h = self.h
        self._begin_fine(SIDEREAL_DPS, 0.0)
        mres = h.lib.host_microsteps_active()
        ra0 = h.lib.host_ra_steps()
        dec0 = h.lib.host_dec_steps()
        self.assertEqual(h.lib.host_motors_guide(0, GUIDE_DEFAULT_DPS, 500), MOTOR_OK)
        self.assertEqual(h.lib.host_motors_guide(1, -GUIDE_DEFAULT_DPS, 500), MOTOR_OK)
        self.assertEqual(h.lib.host_microsteps_active(), mres)
        h.wait_not_guiding(timeout=5.0)
        spd = self._steps_per_deg()
        ra_expected = (SIDEREAL_DPS + GUIDE_DEFAULT_DPS) * 0.5 * spd
        dec_expected = (-GUIDE_DEFAULT_DPS) * 0.5 * spd
        self.assertAlmostEqual(h.lib.host_ra_steps() - ra0, ra_expected,
                               delta=abs(ra_expected) * 0.10)
        self.assertAlmostEqual(h.lib.host_dec_steps() - dec0, dec_expected,
                               delta=abs(dec_expected) * 0.10)
        self.assertEqual(h.lib.host_continuous_config(), CONFIG_FINE)
        self.assertEqual(h.lib.host_tracking_maintained(), 1)


if __name__ == "__main__":
    unittest.main()
