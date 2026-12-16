"""Host tests — initial Fine/High configuration selection (MA10).

TRACKING from REST selects Fine when the requested signed base velocities fit the Fine
configuration, else High.  Ordinary sidereal/lunar/solar base rates all fit Fine, so they select
the Fine resolution; a fast base selects High.  The selected configuration is fixed for the session:
a guide superimposes on the running axis without reconfiguring the resolution, and a guide whose
offset exceeds the active ceiling is rejected non-destructively.

These tests drive the production motors/mount code and assert the observable resolution, deriving
their inputs from the actual effective Fine/High capabilities so they stay correct for H300, bft
and monturita.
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

    def _above_fine_within_high(self):
        """A base velocity above the Fine ceiling but within the High ceiling."""
        return self.h.high_max_velocity_dps() * 0.5

    def _above_fine_guide(self):
        """A guide offset that composes over the Fine ceiling (still within High)."""
        return self.h.fine_max_velocity_dps() + 0.5

    # ── initial configuration selection ────────────────────────────────
    def test_tracking_selects_fine_for_ordinary_rate(self):
        # An ordinary sidereal base velocity fits the Fine configuration, so TRACKING
        # selects Fine (the finest fixed resolution).
        m = self._start_tracking()
        self.assertEqual(m, self.h.fine_mres())
        self.assertEqual(self.h.lib.host_continuous_config(), 0)  # CONTINUOUS_CONFIG_FINE

    def test_tracking_rate_does_not_change_resolution(self):
        # The base velocity (sidereal/lunar/solar rates) all fit Fine, so the selected
        # configuration (Fine) and resolution do not change with the admitted rate.
        for rate in TRACKING_RATES:
            self.h.reset()
            self.h.lib.host_set_dec_deg(90.0)
            m = self._start_tracking(rate)
            self.assertEqual(m, self.h.fine_mres())
            self.assertEqual(self.h.lib.host_continuous_config(), 0)

    def test_fast_tracking_selects_high(self):
        # A base velocity above the Fine ceiling selects High (MRES high_mres).
        m = self._start_tracking(self._above_fine_within_high())
        self.assertEqual(m, self.h.high_mres())
        self.assertEqual(self.h.lib.host_continuous_config(), 1)  # CONTINUOUS_CONFIG_HIGH

    def test_selected_resolution_preserves_pulse_budget(self):
        # The Fine configuration's maximum velocity fits the generator's normal pulse
        # budget at the Fine resolution (the CP1 fixed-config validation re-verified here).
        self._start_tracking()
        steps_per_dps = (self.h.lib.host_gear_ratio()
                         / self.h.lib.host_full_step_deg())
        self.assertLessEqual(self.h.fine_max_velocity_dps() * steps_per_dps * self.h.fine_mres(),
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
        # A direct motors-layer guide whose offset exceeds the active configuration's
        # ceiling is rejected BEFORE any velocity is published: the step counter and the
        # active resolution stay untouched.
        h = self.h
        m = self._start_tracking()                       # Fine MRES
        ra_before = h.lib.host_ra_steps()
        rc = h.lib.host_motors_guide(0, self._above_fine_guide(), 500)  # offset above Fine ceiling
        self.assertEqual(rc, 2)                          # MOTOR_ERR_OUT_OF_RANGE
        self.assertEqual(h.lib.host_ra_steps(), ra_before)
        self.assertEqual(h.lib.host_microsteps_active(), m)
        self.assertEqual(h.lib.host_guiding(), 0)


if __name__ == "__main__":
    unittest.main()
