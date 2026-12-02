"""Host tests — MRES selection uses the effective peak velocity, not the cruise.

For a short triangular move the effective peak sits below the requested cruise, so
the selector may pick a finer resolution than a long trapezoidal move at the same
requested speed.  These tests check the shared peak-velocity helper and the
resulting resolution choice across profiles.
"""
import unittest

from harness import Harness, STATUS_READY, STATUS_SLEWING


class PeakVelocityTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def test_trapezoid_peaks_at_cruise(self):
        # A move much longer than the two ramp legs reaches the cruise ceiling.
        v_max = 100000.0
        a = 50000.0
        self.assertEqual(self.h.lib.host_curve_peak_velocity(1000000, v_max, a, a), v_max)

    def test_triangle_peaks_below_cruise(self):
        # A move shorter than the ramp legs peaks below the cruise (sqrt(D*a)).
        v_max = 100000.0
        a = 50000.0
        self.assertLess(self.h.lib.host_curve_peak_velocity(1000, v_max, a, a), v_max)

    def test_triangle_peak_matches_formula(self):
        # Symmetric accel/decel: peak == sqrt(D * a).
        import math
        a = 50000.0
        v_max = 100000.0
        for d in (1000, 5000, 50000):
            self.assertAlmostEqual(self.h.lib.host_curve_peak_velocity(d, v_max, a, a),
                                   math.sqrt(d * a), places=3)

    def test_asymmetric_accel_decel_peak(self):
        # Different accel/decel: peak == sqrt(2*D*a1*a2/(a1+a2)).
        import math
        a1, a2 = 60000.0, 30000.0
        v_max = 100000.0
        for d in (1000, 50000):
            self.assertAlmostEqual(
                self.h.lib.host_curve_peak_velocity(d, v_max, a1, a2),
                math.sqrt(2.0 * d * a1 * a2 / (a1 + a2)), places=3)

    def test_near_trapezoid_triangle_boundary(self):
        # Just below the boundary peaks below cruise; just above reaches cruise.
        a = 50000.0
        v_max = 100000.0
        d_boundary = v_max * v_max / a   # d_a + d_d (symmetric)
        self.assertLess(self.h.lib.host_curve_peak_velocity(int(d_boundary) - 1, v_max, a, a), v_max)
        self.assertEqual(self.h.lib.host_curve_peak_velocity(int(d_boundary) + 1, v_max, a, a), v_max)

    def test_zero_distance_has_no_peak(self):
        self.assertEqual(self.h.lib.host_curve_peak_velocity(0, 100000.0, 50000.0, 50000.0), 0.0)


class PeakSelectionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _slew_resolution(self, degrees, speed):
        h = self.h
        self.assertEqual(h.lib.host_enqueue_slew(degrees, 0.0, speed), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()
        return h.lib.host_microsteps_active()

    def test_short_triangular_slew_selects_finer_resolution(self):
        # A 20° move is trapezoidal (reaches the cruise); a 0.5° move is triangular
        # and peaks below it, so it must select a finer-or-equal resolution.
        m_long = self._slew_resolution(20.0, 4.0)
        m_short = self._slew_resolution(0.5, 4.0)
        self.assertGreaterEqual(
            m_short, m_long,
            f"short triangular slew ({m_short}) must use a finer-or-equal resolution "
            f"than a long trapezoid ({m_long})")


if __name__ == "__main__":
    unittest.main()
