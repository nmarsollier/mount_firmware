"""Host tests — finite trajectory peak velocity (`curve_peak_velocity`).

The planner decides trapezoid vs triangle internally: a move much longer than the two
ramp legs reaches the cruise ceiling, a shorter move peaks below it (sqrt(D*a) for
symmetric accel/decel).  `curve_peak_velocity` is the shared helper that makes that
decision; it is retained for finite trajectory planning (MA09 CP6).  These tests check
the helper against independent analytic values.
"""
import unittest

from harness import Harness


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


if __name__ == "__main__":
    unittest.main()
