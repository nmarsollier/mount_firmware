"""Host tests — a finite slew reaches its Fine-representable destination (MA10 + Fine correction).

A finite move runs a single principal trajectory at the High resolution; the displacement is
quantized onto the High grid (256 / high_mres).  A residual correction at the existing Fine
configuration then lands the executed counter exactly on the Fine-representable destination
(the requested target quantized onto the Fine grid, 256 / fine_mres, clamped to the axis limits).
These tests drive a slew to completion (no STOP), which the rest of the host suite never does.
"""
import unittest

from harness import Harness, STATUS_READY, STATUS_SLEWING

# Operational limits installed by the harness (host_main.c).
RA_LO_DEG, RA_HI_DEG = -100.0, 100.0
DEC_LO_DEG, DEC_HI_DEG = -150.0, 150.0


def _round_to_multiple(v, m):
    """Replica of the firmware's round-to-nearest-multiple (half up)."""
    mag = abs(v)
    q = mag // m
    if (mag % m) * 2 >= m:
        q += 1
    res = q * m
    return -res if v < 0 else res


def _reachable(distance, quantum, lo, hi, start):
    """Replica of the firmware's reachable_distance(): snap inside [lo, hi]."""
    snapped = _round_to_multiple(distance, quantum)
    dest = start + snapped
    if dest > hi:
        snapped = ((hi - start) // quantum) * quantum
    elif dest < lo:
        snapped = -(((start - lo) // quantum) * quantum)
    return snapped


class SlewCompletionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _canonical(self, deg):
        return self.h.lib.host_deg_to_steps(deg)

    def _fine_destination(self, axis, target_deg, start_steps=0):
        """The Fine-representable destination: the requested target quantized onto the Fine grid,
        clamped to the axis limits, from `start_steps`."""
        fine_q = self.h.canonical_microsteps() // self.h.fine_mres()
        lo = self._canonical(RA_LO_DEG if axis == 0 else DEC_LO_DEG)
        hi = self._canonical(RA_HI_DEG if axis == 0 else DEC_HI_DEG)
        target = self._canonical(target_deg)
        return start_steps + _reachable(target - start_steps, fine_q, lo, hi, start_steps)

    def test_slew_lands_on_destination(self):
        h = self.h
        expected = self._fine_destination(0, 20.0)

        self.assertEqual(h.lib.host_slew_to(20.0, 0.0, 1), 0)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the completed slew must land on its Fine-representable destination")
        self.assertEqual(h.lib.host_dec_steps(), 0, "a pure-RA slew must not move DEC")
        self.assertEqual(h.lib.host_position_uncertain(), 0,
                         "a clean completion must not flag uncertainty")

    def test_slew_lands_both_axes_of_different_length(self):
        h = self.h
        ra_deg, dec_deg = 20.0, 10.0
        expected_ra = self._fine_destination(0, ra_deg)
        expected_dec = self._fine_destination(1, dec_deg)

        self.assertEqual(h.lib.host_slew_to(ra_deg, dec_deg, 1), 0)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected_ra)
        self.assertEqual(h.lib.host_dec_steps(), expected_dec)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_negative_slew_lands_on_destination(self):
        h = self.h
        expected = self._fine_destination(0, -20.0)

        self.assertEqual(h.lib.host_slew_to(-20.0, 0.0, 1), 0)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected)
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_short_slew_lands_on_destination(self):
        h = self.h
        expected = self._fine_destination(0, 0.5)

        self.assertEqual(h.lib.host_slew_to(0.5, 0.0, 1), 0)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=15.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected)
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_slew_with_stationary_axis_completes(self):
        h = self.h
        expected_dec = self._fine_destination(1, 20.0)

        self.assertEqual(h.lib.host_slew_to(0.0, 20.0, 1), 0)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), 0, "a zero-speed axis must not move")
        self.assertEqual(h.lib.host_dec_steps(), expected_dec)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_slew_to_limit_lands_at_or_below_limit(self):
        h = self.h
        ra_hi = self._canonical(RA_HI_DEG)
        h.lib.host_set_ra_deg(91.5)
        start = h.lib.host_ra_steps()
        expected = self._fine_destination(0, RA_HI_DEG, start_steps=start)

        self.assertEqual(h.lib.host_slew_to(RA_HI_DEG, 0.0, 1), 0)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the slew to the limit must land on the Fine-representable limit")
        self.assertLessEqual(h.lib.host_ra_steps(), ra_hi)
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_slew_to_limit_from_off_grid_start(self):
        h = self.h
        ra_hi = self._canonical(RA_HI_DEG)
        h.lib.host_set_ra_steps(1)   # an off-grid executed starting position
        start = h.lib.host_ra_steps()
        expected = self._fine_destination(0, RA_HI_DEG, start_steps=start)

        self.assertEqual(h.lib.host_slew_to(RA_HI_DEG, 0.0, 1), 0)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the off-grid start is corrected to its Fine-representable destination")
        self.assertLessEqual(h.lib.host_ra_steps(), ra_hi)
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_slew_mid_flight_limit_change_does_not_replan(self):
        h = self.h
        expected = self._fine_destination(0, 20.0)

        self.assertEqual(h.lib.host_slew_to(20.0, 0.0, 1), 0)
        h.wait_status(STATUS_SLEWING)
        h.lib.host_set_ra_max_limit(5.0)

        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the slew completes on the destination it was planned against")
        self.assertEqual(h.lib.host_position_uncertain(), 0)


if __name__ == "__main__":
    unittest.main()
