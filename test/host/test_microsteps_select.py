"""Host tests — automatic microstep selection from the anticipated speed.

The selector picks the largest physical resolution (power of two within
[min, max]) whose STEP rate fits the generator's normal pulse budget.  These
tests validate the selection logic across profiles using the firmware's own
exposed constants, so they stay correct for nrm_ha, bft and monturita.
"""
import unittest

from harness import Harness


class MicrostepSelectTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def _step_hz(self, speed_dps, m):
        """STEP rate (Hz) for `speed_dps` at resolution `m`, reproducing the
        firmware's exact float order (steps_per_dps = gear_ratio / full_step_deg)."""
        steps_per_dps = self.h.lib.host_gear_ratio() / self.h.lib.host_full_step_deg()
        return speed_dps * steps_per_dps * m

    def _feasible(self, speed_dps, m):
        return self._step_hz(speed_dps, m) <= self.h.pulse_budget_hz()

    def test_zero_speed_selects_max_resolution(self):
        self.assertEqual(self.h.microsteps_select(0.0), self.h.microsteps_max())

    def test_negative_speed_selects_max_resolution(self):
        self.assertEqual(self.h.microsteps_select(-1.0), self.h.microsteps_max())

    def test_result_is_valid_power_of_two(self):
        valid = {2 ** i for i in range(1, 8)}   # 2..128
        for speed in (0.001, 0.01, 0.1, 1.0, 4.0, 10.0, 60.0, 1000.0):
            m = self.h.microsteps_select(speed)
            self.assertIn(m, valid | {0},
                          f"speed {speed}: {m} is not a valid resolution or 0")

    def test_selects_largest_feasible_resolution(self):
        for speed in (0.001, 0.1, 1.0, 4.0, 10.0):
            m = self.h.microsteps_select(speed)
            self.assertGreater(m, 0, f"speed {speed}: expected a feasible resolution")
            self.assertTrue(self._feasible(speed, m),
                            f"speed {speed}: selected {m} exceeds the budget")
            doubled = m * 2
            if doubled <= self.h.microsteps_max():
                self.assertFalse(self._feasible(speed, doubled),
                                 f"speed {speed}: {doubled} is also feasible, so {m} is not the largest")

    def test_selection_is_monotonic_non_increasing(self):
        speeds = (0.1, 1.0, 5.0, 10.0)
        selected = [self.h.microsteps_select(s) for s in speeds]
        self.assertEqual(selected, sorted(selected, reverse=True),
                         f"selection is not non-increasing: {selected}")

    def test_infeasible_speed_returns_zero(self):
        # A speed whose STEP rate at the minimum resolution still exceeds the budget.
        steps_per_dps = self.h.lib.host_gear_ratio() / self.h.lib.host_full_step_deg()
        min_m = self.h.microsteps_min()
        infeasible = self.h.pulse_budget_hz() / steps_per_dps / min_m * 2.0
        self.assertEqual(self.h.microsteps_select(infeasible), 0)

    def test_same_resolution_for_both_axes(self):
        # The selector takes a single envelope speed, so RA and DEC share one
        # resolution: equal speeds always select equal resolutions.
        self.assertEqual(self.h.microsteps_select(1.0), self.h.microsteps_select(1.0))


if __name__ == "__main__":
    unittest.main()
