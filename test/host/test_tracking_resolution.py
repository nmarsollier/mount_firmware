"""Host tests — tracking/guiding resolution selection (REF02).

The tracking session selects the firmware-owned continuous resolution (sized from
mount_profile.continuous_mres_dps, so the pulse budget always has headroom above the
continuous ceiling) — it is independent of the base velocities admitted by the unified
TRACKING command.  A guide whose offset would need a coarser resolution than the one
already active is rejected before any velocity is published, never silently re-resolved
mid-session; with the fixed continuous resolution no admissible guide rate (0..1 deg/s)
needs a coarser resolution on every profile, so the incompatible-rate path is exercised
only where the profile's resolution allows it.

These tests drive the production motors/mount code and assert the observable resolution,
so they stay correct for nrm_ha, bft and monturita.
"""
import unittest

from harness import Harness, STATUS_TRACKING, SIDEREAL_DPS, GUIDE_DPS

# Apparent sky rates (deg/s) accepted by the unified TRACKING base velocities.
TRACKING_RATES = (0.004178074, 0.004025576, 0.004166667)


class TrackingResolutionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()
        self.h.lib.host_set_dec_deg(90.0)   # DEC clear of the pole and limits

    # ── helpers ────────────────────────────────────────────────────────
    def _start_tracking(self, rate=SIDEREAL_DPS):
        self.assertEqual(self.h.lib.host_tracking_start(rate, 0.0, 1), 0)
        self.h.wait_status(STATUS_TRACKING)
        return self.h.lib.host_microsteps_active()

    def _incompatible_ra_rate(self, m):
        """A guide rate in 0..1 that needs a coarser resolution than `m`, or
        None when every admissible rate fits `m` (low-reduction mounts)."""
        for rate in (1.0, 0.5, 0.25, 0.125, 0.0625, 0.03125):
            need = SIDEREAL_DPS + rate
            if self.h.microsteps_select(need) < m:
                return rate
        return None

    # ── resolution selection ───────────────────────────────────────────
    def test_tracking_selects_continuous_resolution(self):
        # The tracking session selects the firmware-owned continuous resolution
        # (continuous_mres_dps), independent of the default guide rates.
        self._start_tracking()
        self.assertEqual(self.h.lib.host_microsteps_active(),
                         self.h.continuous_mres())

    def test_tracking_rate_does_not_change_resolution(self):
        # The base velocity (sidereal/lunar/solar rates) does not change the
        # resolution: the firmware sizes the continuous session by its dimensioning
        # velocity, not by the admitted rate.
        for rate in TRACKING_RATES:
            self.h.reset()
            self.h.lib.host_set_dec_deg(90.0)
            self._start_tracking(rate)
            self.assertEqual(self.h.lib.host_microsteps_active(),
                             self.h.continuous_mres())

    def test_selected_resolution_preserves_pulse_budget(self):
        # The continuous resolution keeps the dimensioning speed (continuous_mres_dps)
        # within the generator's normal pulse budget, leaving headroom for the
        # continuous ceiling above it.
        self._start_tracking()
        m = self.h.lib.host_microsteps_active()
        steps_per_dps = (self.h.lib.host_gear_ratio()
                         / self.h.lib.host_full_step_deg())
        dim = self.h.continuous_mres_dps()
        self.assertLessEqual(dim * steps_per_dps * m,
                             self.h.pulse_budget_hz())

    # ── session stability ──────────────────────────────────────────────
    def test_guide_does_not_reconfigure_resolution(self):
        # A guide during tracking superimposes on the running axis: the
        # resolution selected at tracking start must survive the pulse.
        m = self._start_tracking()
        self.assertEqual(self.h.lib.host_motors_guide(0, -GUIDE_DPS, 500), 0)
        self.h.wait_until(lambda: self.h.lib.host_guiding() == 1, 1.0, "guiding")
        self.assertEqual(self.h.lib.host_microsteps_active(), m)
        self.h.wait_not_guiding()
        self.assertEqual(self.h.lib.host_microsteps_active(), m)

    def test_idle_guide_second_axis_keeps_resolution(self):
        # A DEC guide while a slow RA guide is still running reuses the active
        # resolution instead of reconfiguring it.
        h = self.h
        self._start_tracking()   # the guide requires an active TRACKING session
        self.assertEqual(h.lib.host_motors_guide(0, -GUIDE_DPS, 500), 0)   # RA correction
        h.wait_until(lambda: h.lib.host_guiding() == 1, 1.0, "guiding")
        m = h.lib.host_microsteps_active()
        self.assertEqual(h.lib.host_motors_guide(1, -GUIDE_DPS, 500), 0)      # DEC correction
        self.assertEqual(h.lib.host_microsteps_active(), m)
        h.wait_not_guiding()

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
