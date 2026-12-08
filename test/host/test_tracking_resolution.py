"""Host tests — tracking/guiding resolution selection (REF02).

The tracking session selects one resolution for both axes from the tracking rate
plus the *configured* per-axis guide rates — not the guide-rate ceiling — so a
mount running slow guide rates gets the finest compatible resolution.  A
guide-rate change that would need a coarser resolution than the one already
selected for an active tracking session is rejected by the compatibility check
(motors_guide_rates_fit), never silently re-resolved mid-session.

These tests drive the production motors/mount code and assert the observable
resolution, so they stay correct for nrm_ha, bft and monturita.
"""
import unittest

from harness import (Harness, STATUS_TRACKING, STATUS_SLEWING,
                     TRACKING_SIDEREAL, TRACKING_LUNAR, TRACKING_SOLAR,
                     SIDEREAL_DPS, GUIDE_DPS, EAST)

# Apparent sky rates (deg/s), mirrors the firmware's TRACKING_SPEED_*_DPS.
TRACKING_RATE_DPS = {
    TRACKING_SIDEREAL: 0.004178074,
    TRACKING_LUNAR:    0.004025576,
    TRACKING_SOLAR:    0.004166667,
}


class TrackingResolutionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()
        self.h.lib.host_set_dec_deg(90.0)   # DEC clear of the pole and limits

    # ── helpers ────────────────────────────────────────────────────────
    def _set_guides(self, ra, dec):
        self.assertEqual(self.h.lib.host_set_guide_rate_ra(ra), 1)
        self.assertEqual(self.h.lib.host_set_guide_rate_dec(dec), 1)

    def _expected_mres(self, mode, ra_guide, dec_guide):
        """The resolution `tracking_begin` must select for these inputs."""
        need = max(TRACKING_RATE_DPS[mode] + ra_guide, dec_guide)
        return self.h.microsteps_select(need)

    def _start_tracking(self, mode=TRACKING_SIDEREAL):
        self.assertEqual(self.h.lib.host_mount_tracking(mode), 1)
        self.h.wait_status(STATUS_TRACKING)
        return self.h.lib.host_microsteps_active()

    def _incompatible_ra_rate(self, m):
        """A guide rate in 0..1 that needs a coarser resolution than `m`, or
        None when every admissible rate fits `m` (low-reduction mounts)."""
        for rate in (1.0, 0.5, 0.25, 0.125, 0.0625, 0.03125):
            need = TRACKING_RATE_DPS[TRACKING_SIDEREAL] + rate
            if self.h.microsteps_select(need) < m:
                return rate
        return None

    # ── resolution selection ───────────────────────────────────────────
    def test_default_guide_rates_select_finest_resolution(self):
        # Default guide rate is 0.5 x sidereal; combined with tracking it stays
        # far below the pulse budget, so every mount picks the finest resolution.
        self._start_tracking()
        self.assertEqual(self.h.lib.host_microsteps_active(),
                         self.h.microsteps_max())

    def test_high_guide_rate_selects_budget_resolution(self):
        self._set_guides(1.0, 1.0)
        self._start_tracking()
        self.assertEqual(self.h.lib.host_microsteps_active(),
                         self._expected_mres(TRACKING_SIDEREAL, 1.0, 1.0))

    def test_ra_guide_rate_bounds_resolution(self):
        # RA carries tracking plus its guide; a high RA guide rate dominates.
        self._set_guides(1.0, GUIDE_DPS)
        self._start_tracking()
        self.assertEqual(self.h.lib.host_microsteps_active(),
                         self._expected_mres(TRACKING_SIDEREAL, 1.0, GUIDE_DPS))

    def test_dec_guide_rate_bounds_resolution(self):
        # DEC has no tracking, so its guide rate alone bounds the shared
        # resolution when it is larger than RA's composed rate.
        self._set_guides(GUIDE_DPS, 1.0)
        self._start_tracking()
        self.assertEqual(self.h.lib.host_microsteps_active(),
                         self._expected_mres(TRACKING_SIDEREAL, GUIDE_DPS, 1.0))

    def test_tracking_mode_changes_reselect_resolution(self):
        # Lunar/solar tracking rates differ slightly from sidereal; the session
        # re-selects from each mode's rate (all three are far below budget).
        for mode in (TRACKING_SIDEREAL, TRACKING_LUNAR, TRACKING_SOLAR):
            self._start_tracking(mode)
            self.assertEqual(self.h.lib.host_microsteps_active(),
                             self._expected_mres(mode, GUIDE_DPS, GUIDE_DPS))

    def test_selected_resolution_preserves_pulse_budget(self):
        # The selected resolution keeps the worst per-axis STEP rate within the
        # generator's normal pulse budget.
        for ra, dec in ((GUIDE_DPS, GUIDE_DPS), (1.0, 1.0), (GUIDE_DPS, 1.0)):
            self.h.reset()
            self.h.lib.host_set_dec_deg(90.0)
            self._set_guides(ra, dec)
            self._start_tracking()
            m = self.h.lib.host_microsteps_active()
            steps_per_dps = (self.h.lib.host_gear_ratio()
                             / self.h.lib.host_full_step_deg())
            worst = max(TRACKING_RATE_DPS[TRACKING_SIDEREAL] + ra, dec)
            self.assertLessEqual(worst * steps_per_dps * m,
                                 self.h.pulse_budget_hz())

    # ── compatibility predicate ────────────────────────────────────────
    def test_guide_rates_fit_idle(self):
        # With no tracking the resolution is chosen per-guide, so every
        # admissible rate fits.
        self.assertEqual(self.h.lib.host_guide_rates_fit(1.0, 1.0), 1)

    def test_guide_rates_fit_matches_predicate(self):
        # The predicate is exactly "the selector would pick a resolution at
        # least as fine as the active one".
        self._start_tracking()
        for ra, dec in ((GUIDE_DPS, GUIDE_DPS), (1.0, 0.0), (0.0, 1.0),
                        (1.0, 1.0), (0.0, 0.0)):
            need = max(TRACKING_RATE_DPS[TRACKING_SIDEREAL] + ra, dec)
            expected = 1 if self.h.microsteps_select(need) >= self.h.lib.host_microsteps_active() else 0
            self.assertEqual(self.h.lib.host_guide_rates_fit(ra, dec), expected,
                             f"ra={ra} dec={dec}")

    # ── session stability ──────────────────────────────────────────────
    def test_guide_does_not_reconfigure_resolution(self):
        # A guide during tracking superimposes on the running axis: the
        # resolution selected at tracking start must survive the pulse.
        m = self._start_tracking()
        self.assertEqual(self.h.lib.host_mount_guide(EAST, 500), 1)
        self.h.wait_until(lambda: self.h.lib.host_guiding() == 1, 1.0, "guiding")
        self.assertEqual(self.h.lib.host_microsteps_active(), m)
        self.h.wait_not_guiding()
        self.assertEqual(self.h.lib.host_microsteps_active(), m)

    def test_tracking_restore_after_slew_keeps_resolution(self):
        # A goto pauses tracking and restores it inline; the restored session
        # re-selects the same resolution it had before the slew.
        self._set_guides(GUIDE_DPS, GUIDE_DPS)
        m = self._start_tracking()
        self.assertEqual(self.h.lib.host_slew_to_angle(10.0, 90.0, 4), 1)
        self.h.wait_status(STATUS_SLEWING)
        self.h.wait_status(STATUS_TRACKING)
        self.assertEqual(self.h.lib.host_tracking(), TRACKING_SIDEREAL)
        self.assertEqual(self.h.lib.host_microsteps_active(), m)

    # ── observable config behaviour ───────────────────────────────────
    def test_compatible_change_during_tracking_accepted(self):
        # A rate that still fits the active resolution is accepted and stored.
        self._start_tracking()                       # MRES 128
        self.assertEqual(self.h.lib.host_set_guide_rates(0.01, GUIDE_DPS), 1)
        self.assertAlmostEqual(self.h.lib.host_get_guide_rate_ra(), 0.01, places=6)
        self.assertAlmostEqual(self.h.lib.host_get_guide_rate_dec(), GUIDE_DPS, places=6)

    def test_incompatible_change_during_tracking_rejected(self):
        # A rate that would need a coarser resolution is rejected, and the
        # stored pair is left untouched.
        m = self._start_tracking()                   # active MRES
        rate = self._incompatible_ra_rate(m)
        if rate is None:
            self.skipTest("no admissible guide rate needs a coarser resolution")
        self.assertEqual(self.h.lib.host_set_guide_rates(rate, GUIDE_DPS), 0)
        self.assertAlmostEqual(self.h.lib.host_get_guide_rate_ra(), GUIDE_DPS, places=6)
        self.assertAlmostEqual(self.h.lib.host_get_guide_rate_dec(), GUIDE_DPS, places=6)

    def test_rejected_change_conserves_both_values(self):
        # Both axes are rejected atomically: a request that changes DEC to a
        # valid rate while RA is incompatible changes neither.
        m = self._start_tracking()                   # active MRES
        rate = self._incompatible_ra_rate(m)
        if rate is None:
            self.skipTest("no admissible guide rate needs a coarser resolution")
        self.assertEqual(self.h.lib.host_set_guide_rates(rate, 0.5), 0)
        self.assertAlmostEqual(self.h.lib.host_get_guide_rate_ra(), GUIDE_DPS, places=6)
        self.assertAlmostEqual(self.h.lib.host_get_guide_rate_dec(), GUIDE_DPS, places=6)

    def test_independent_ra_guide_then_incompatible_dec_change_rejected(self):
        # A slow RA correction commits the finest resolution; raising DEC's rate
        # to a value that needs a coarser resolution while RA is still correcting
        # must be rejected (the resolution cannot be reconfigured mid-correction).
        h = self.h
        self._set_guides(GUIDE_DPS, GUIDE_DPS)
        self._start_tracking()   # v3 PULSE_GUIDE requires an active TRACKING session
        self.assertEqual(h.lib.host_mount_guide(EAST, 500), 1)
        h.wait_until(lambda: h.lib.host_guiding() == 1, 1.0, "guiding")
        m = h.lib.host_microsteps_active()
        rate = self._incompatible_ra_rate(m)
        if rate is None:
            h.wait_not_guiding()
            self.skipTest("no admissible guide rate needs a coarser resolution")
        self.assertEqual(h.lib.host_set_guide_rates(GUIDE_DPS, rate), 0)
        self.assertAlmostEqual(h.lib.host_get_guide_rate_dec(), GUIDE_DPS, places=6)
        h.wait_not_guiding()

    def test_idle_guide_second_axis_keeps_resolution(self):
        # A DEC guide while a slow RA guide is still running reuses the active
        # resolution instead of reconfiguring it.
        h = self.h
        self._set_guides(GUIDE_DPS, GUIDE_DPS)
        self._start_tracking()   # v3 PULSE_GUIDE requires an active TRACKING session
        self.assertEqual(h.lib.host_mount_guide(EAST, 500), 1)   # RA correction
        h.wait_until(lambda: h.lib.host_guiding() == 1, 1.0, "guiding")
        m = h.lib.host_microsteps_active()
        self.assertEqual(h.lib.host_mount_guide(1, 500), 1)      # NORTH (DEC)
        self.assertEqual(h.lib.host_microsteps_active(), m)
        h.wait_not_guiding()

    def test_config_during_slew_then_tracking_restore(self):
        # A guide-rate change during a goto is accepted (the slew resolution is
        # independent), and the tracking restore re-selects from the new rate.
        h = self.h
        self._set_guides(GUIDE_DPS, GUIDE_DPS)
        self._start_tracking()                       # MRES 128
        self.assertEqual(h.lib.host_slew_to_angle(10.0, 90.0, 4), 1)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(h.lib.host_set_guide_rates(1.0, 1.0), 1)
        h.wait_status(STATUS_TRACKING)
        self.assertEqual(h.lib.host_tracking(), TRACKING_SIDEREAL)
        self.assertEqual(h.lib.host_microsteps_active(),
                         self._expected_mres(TRACKING_SIDEREAL, 1.0, 1.0))

    def test_rejected_guide_leaves_generator_unchanged(self):
        # A direct motors-layer guide whose offset would exceed the active
        # resolution's budget is rejected BEFORE any velocity is published: the
        # step counter and the active resolution stay untouched.
        h = self.h
        m = self._start_tracking()                   # active MRES
        rate = self._incompatible_ra_rate(m)
        if rate is None:
            self.skipTest("no admissible guide rate needs a coarser resolution")
        ra_before = h.lib.host_ra_steps()
        rc = h.lib.host_motors_guide(0, rate, 500)   # RA, incompatible offset
        self.assertEqual(rc, 2)                      # MOTOR_ERR_OUT_OF_RANGE
        self.assertEqual(h.lib.host_ra_steps(), ra_before)
        self.assertEqual(h.lib.host_microsteps_active(), m)
        self.assertEqual(h.lib.host_guiding(), 0)


if __name__ == "__main__":
    unittest.main()
