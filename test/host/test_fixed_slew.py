"""Host tests — High bulk + Fine residual correction for finite positioning (MA10).

The bulk of a finite positioning move uses the profile High MRES with the hardware hybrid
chopper (StealthChop below TPWMTHRS, SpreadCycle above), independent of trajectory peak
velocity or distance.  A residual correction at the existing Fine configuration then lands the
executed counter on the Fine-representable destination.
"""
import unittest

from harness import Harness, STATUS_SLEWING, STATUS_READY, CHOP_HYBRID

MOTOR_OK = 0


def _round_to_multiple(v, m):
    mag = abs(v)
    q = mag // m
    if (mag % m) * 2 >= m:
        q += 1
    res = q * m
    return -res if v < 0 else res


class FixedSlewTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def test_slew_uses_high_mres_and_hybrid_chopper(self):
        h = self.h
        self.assertEqual(h.lib.host_slew_to(10.0, 0.0, 1), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_SLEWING)
        self.assertEqual(h.lib.host_microsteps_active(), self.h.high_mres())
        self.assertEqual(h.lib.host_chop_mode(), CHOP_HYBRID)
        self.assertGreater(h.lib.host_hybrid_threshold(), 0)
        h.lib.host_motors_stop()
        h.wait_status(STATUS_READY, timeout=30.0)

    def test_short_and_long_slew_both_use_high_mres(self):
        # A short triangular move and a long trapezoidal move both use the fixed High
        # MRES with the hybrid chopper: the trajectory peak velocity does not reselect
        # the resolution, and the chopper is independent of distance.
        for deg in (0.5, 20.0):
            self.h.reset()
            self.assertEqual(self.h.lib.host_slew_to(deg, 0.0, 1), MOTOR_OK)
            self.assertEqual(self.h.lib.host_microsteps_active(), self.h.high_mres(),
                             f"slew of {deg} deg must use the fixed High MRES")
            self.assertEqual(self.h.lib.host_chop_mode(), CHOP_HYBRID,
                             f"slew of {deg} deg must use the hybrid chopper")
            self.h.lib.host_motors_stop()
            self.h.wait_status(STATUS_READY, timeout=30.0)

    def test_negative_slew_uses_high_mres(self):
        self.assertEqual(self.h.lib.host_slew_to(-5.0, 0.0, 1), MOTOR_OK)
        self.assertEqual(self.h.lib.host_microsteps_active(), self.h.high_mres())
        self.assertEqual(self.h.lib.host_chop_mode(), CHOP_HYBRID)
        self.h.lib.host_motors_stop()
        self.h.wait_status(STATUS_READY, timeout=30.0)

    def test_both_axis_slew_uses_high_mres(self):
        self.assertEqual(self.h.lib.host_slew_to(5.0, 3.0, 1), MOTOR_OK)
        self.assertEqual(self.h.lib.host_microsteps_active(), self.h.high_mres())
        self.assertEqual(self.h.lib.host_chop_mode(), CHOP_HYBRID)
        self.h.lib.host_motors_stop()
        self.h.wait_status(STATUS_READY, timeout=30.0)

    def test_slew_lands_on_fine_destination(self):
        # After the High bulk move, a residual Fine correction lands the executed counter on the
        # Fine-representable destination (the requested target quantized onto the Fine grid).
        h = self.h
        fine_q = h.canonical_microsteps() // h.fine_mres()
        expected = _round_to_multiple(h.lib.host_deg_to_steps(1.0), fine_q)
        self.assertEqual(h.lib.host_slew_to(1.0, 0.0, 1), MOTOR_OK)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the finite move must land on its Fine-representable destination")
        self.assertEqual(h.lib.host_position_uncertain(), 0)


if __name__ == "__main__":
    unittest.main()
