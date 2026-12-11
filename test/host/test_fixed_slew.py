"""Host tests — fixed Slew configuration and Fine final correction (MA09 CP5).

The Slew phase uses the fixed profile Slew MRES with SpreadCycle, independent of the trajectory
peak velocity; the final correction uses the fixed Fine MRES with StealthChop.  These tests verify
the observable configuration during and after a finite positioning move.
"""
import unittest

from harness import Harness, STATUS_SLEWING, STATUS_READY

MOTOR_OK = 0


class FixedSlewTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def test_slew_uses_fixed_slew_mres_and_spreadcycle(self):
        # During the Slew phase the hardware is at the fixed Slew MRES with SpreadCycle,
        # independent of the trajectory peak velocity (no legacy peak-based reselection).
        h = self.h
        self.assertEqual(h.lib.host_slew_to(10.0, 0.0, 1), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_SLEWING)
        self.assertEqual(h.lib.host_microsteps_active(), self.h.slew_mres())
        self.assertEqual(h.lib.host_chop_mode(), 1, "SpreadCycle")
        h.lib.host_motors_stop()
        h.wait_status(STATUS_READY, timeout=30.0)

    def test_short_and_long_slew_both_use_fixed_slew_mres(self):
        # A short triangular move and a long trapezoidal move both use the fixed Slew MRES with
        # SpreadCycle: the trajectory peak velocity does not reselect the resolution, and the
        # chopper is independent of distance.
        for deg in (0.5, 20.0):
            self.h.reset()
            self.assertEqual(self.h.lib.host_slew_to(deg, 0.0, 1), MOTOR_OK)
            self.assertEqual(self.h.lib.host_microsteps_active(), self.h.slew_mres(),
                             f"slew of {deg} deg must use the fixed Slew MRES")
            self.assertEqual(self.h.lib.host_chop_mode(), 1,
                             f"slew of {deg} deg must use SpreadCycle")
            self.h.lib.host_motors_stop()
            self.h.wait_status(STATUS_READY, timeout=30.0)

    def test_negative_slew_uses_fixed_slew_mres(self):
        self.assertEqual(self.h.lib.host_slew_to(-5.0, 0.0, 1), MOTOR_OK)
        self.assertEqual(self.h.lib.host_microsteps_active(), self.h.slew_mres())
        self.assertEqual(self.h.lib.host_chop_mode(), 1, "SpreadCycle")
        self.h.lib.host_motors_stop()
        self.h.wait_status(STATUS_READY, timeout=30.0)

    def test_both_axis_slew_uses_fixed_slew_mres(self):
        self.assertEqual(self.h.lib.host_slew_to(5.0, 3.0, 1), MOTOR_OK)
        self.assertEqual(self.h.lib.host_microsteps_active(), self.h.slew_mres())
        self.assertEqual(self.h.lib.host_chop_mode(), 1, "SpreadCycle")
        self.h.lib.host_motors_stop()
        self.h.wait_status(STATUS_READY, timeout=30.0)

    def test_fine_correction_uses_fine_mres_and_stealthchop(self):
        # A target off the Slew grid requires a final Fine correction at the Fine MRES with
        # StealthChop.  Only applicable when the Slew resolution is coarser than Fine.
        if self.h.slew_mres() >= self.h.fine_mres():
            self.skipTest("no fine correction when Slew MRES equals Fine MRES")
        h = self.h
        h.lib.host_set_ra_steps(2)   # a residual below the Slew quantum
        self.assertEqual(h.lib.host_slew_to(0.0, 0.0, 1), MOTOR_OK)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), 0, "exact HOME")
        self.assertEqual(h.lib.host_microsteps_active(), self.h.fine_mres())
        self.assertEqual(h.lib.host_chop_mode(), 0, "StealthChop after fine correction")

    def test_fine_correction_negative_residual(self):
        if self.h.slew_mres() >= self.h.fine_mres():
            self.skipTest("no fine correction when Slew MRES equals Fine MRES")
        h = self.h
        h.lib.host_set_ra_steps(-2)   # a negative residual below the Slew quantum
        self.assertEqual(h.lib.host_slew_to(0.0, 0.0, 1), MOTOR_OK)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), 0, "exact HOME")
        self.assertEqual(h.lib.host_microsteps_active(), self.h.fine_mres())
        self.assertEqual(h.lib.host_chop_mode(), 0, "StealthChop after fine correction")

    def test_fine_correction_both_axes(self):
        if self.h.slew_mres() >= self.h.fine_mres():
            self.skipTest("no fine correction when Slew MRES equals Fine MRES")
        h = self.h
        h.lib.host_set_ra_steps(2)
        h.lib.host_set_dec_steps(-2)
        self.assertEqual(h.lib.host_slew_to(0.0, 0.0, 1), MOTOR_OK)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), 0, "exact RA HOME")
        self.assertEqual(h.lib.host_dec_steps(), 0, "exact DEC HOME")
        self.assertEqual(h.lib.host_microsteps_active(), self.h.fine_mres())
        self.assertEqual(h.lib.host_chop_mode(), 0, "StealthChop after fine correction")


if __name__ == "__main__":
    unittest.main()
