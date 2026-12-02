"""Host tests — a finite slew lands on the reachable grid position.

A slew runs at a single physical resolution selected from its speed; every STEP
pulse advances the canonical counter by ``quantum = canonical / microsteps``.
The destination is therefore quantized to the grid anchored at the start
position: the planner snaps the requested distance to the nearest grid multiple
(inside the axis limits), so the completed counter lands exactly on that snapped
destination — never overshooting it.  These tests drive a slew to completion (no
STOP), which the rest of the host suite never does.
"""
import math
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


def _peak_dps(distance_deg, speed_dps, accel, decel):
    """Replica of the firmware's curve_peak_velocity() in degrees/s."""
    if distance_deg <= 0.0 or speed_dps <= 0.0:
        return 0.0
    d_a = speed_dps * speed_dps / (2.0 * accel)
    d_d = speed_dps * speed_dps / (2.0 * decel)
    if distance_deg >= d_a + d_d:
        return speed_dps
    return math.sqrt(2.0 * distance_deg * accel * decel / (accel + decel))


class SlewCompletionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _canonical_target(self, axis, deg):
        """The exact canonical step count the firmware uses for `deg` on `axis`."""
        setter = (self.h.lib.host_set_ra_deg if axis == 0
                  else self.h.lib.host_set_dec_deg)
        getter = (self.h.lib.host_ra_steps if axis == 0
                  else self.h.lib.host_dec_steps)
        setter(deg)
        steps = getter()
        setter(0.0)
        return steps

    def _quantum(self, distance_deg, speed_dps):
        """Canonical steps per pulse at the resolution selected for the peak speed
        a move of `distance_deg` actually reaches."""
        peak = _peak_dps(abs(distance_deg), speed_dps,
                         self.h.lib.host_slew_accel_dps2(),
                         self.h.lib.host_slew_decel_dps2())
        m = self.h.microsteps_select(peak)
        return self.h.canonical_microsteps() // m

    def _expected_landing(self, axis, target_deg, speed_dps):
        """The snapped destination the firmware should land on from HOME=0."""
        quantum = self._quantum(target_deg, speed_dps)
        lo = self._canonical_target(axis, RA_LO_DEG if axis == 0 else DEC_LO_DEG)
        hi = self._canonical_target(axis, RA_HI_DEG if axis == 0 else DEC_HI_DEG)
        target = self._canonical_target(axis, target_deg)
        return _reachable(target, quantum, lo, hi, 0)

    def test_slew_lands_on_grid_reachable_destination(self):
        h = self.h
        target_deg = 20.0
        speed = 4.0
        expected = self._expected_landing(0, target_deg, speed)

        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, speed), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the completed slew must land exactly on its snapped destination")
        self.assertEqual(h.lib.host_ra_steps() % self._quantum(target_deg, speed), 0,
                         "the destination must be grid-aligned at the active resolution")
        self.assertEqual(h.lib.host_dec_steps(), 0,
                         "a pure-RA slew must not move DEC")
        self.assertEqual(h.lib.host_position_uncertain(), 0,
                         "a clean completion must not flag uncertainty")

    def test_slew_lands_both_axes_of_different_length(self):
        h = self.h
        ra_deg, dec_deg = 20.0, 10.0
        speed = 4.0
        expected_ra = self._expected_landing(0, ra_deg, speed)
        expected_dec = self._expected_landing(1, dec_deg, speed)

        self.assertEqual(h.lib.host_enqueue_slew(ra_deg, dec_deg, speed), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected_ra,
                         "the longer RA axis must land exactly on its snapped destination")
        self.assertEqual(h.lib.host_dec_steps(), expected_dec,
                         "the shorter DEC axis must land exactly on its snapped destination")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_negative_slew_lands_on_grid_reachable_destination(self):
        h = self.h
        target_deg = -20.0
        speed = 4.0
        expected = self._expected_landing(0, target_deg, speed)

        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, speed), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "a negative slew must land exactly on its snapped destination")
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_short_slew_lands_on_grid_reachable_destination(self):
        h = self.h
        target_deg = 0.5
        speed = 4.0
        expected = self._expected_landing(0, target_deg, speed)

        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, speed), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=15.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "a short slew must land exactly on its snapped destination")
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_slew_with_stationary_axis_completes(self):
        h = self.h
        # RA has zero speed and zero displacement; DEC moves.  The stationary
        # axis must not hang the completion.
        speed = 4.0
        expected_dec = self._expected_landing(1, 20.0, speed)

        self.assertEqual(h.lib.host_enqueue_slew_rates(0.0, 20.0, 0.0, speed), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), 0,
                         "a zero-speed axis must not move")
        self.assertEqual(h.lib.host_dec_steps(), expected_dec,
                         "the moving axis must land exactly on its snapped destination")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_slew_to_limit_lands_at_or_below_limit(self):
        h = self.h
        # The target coincides with the RA max limit; the distance to the limit is
        # snapped to the grid (floor at the limit), never past it.
        speed = 4.0
        quantum = self._quantum(RA_HI_DEG - 91.5, speed)
        ra_lo = self._canonical_target(0, RA_LO_DEG)
        ra_hi = self._canonical_target(0, RA_HI_DEG)
        start = self._canonical_target(0, 91.5)
        expected = start + _reachable(ra_hi - start, quantum, ra_lo, ra_hi, start)
        h.lib.host_set_ra_deg(91.5)

        self.assertEqual(h.lib.host_enqueue_slew(RA_HI_DEG, 0.0, speed), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the slew to the limit must land exactly on the snapped limit")
        self.assertLessEqual(h.lib.host_ra_steps(), ra_hi,
                             "the slew must never overshoot the limit")
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_slew_mid_flight_limit_change_does_not_replan(self):
        # The operational limits are applied to the generator when a motion is
        # published; a limit change mid-slew does not replan the running
        # trajectory (a preexisting limitation, tracked separately).  The slew
        # still completes on the grid it was planned against.
        h = self.h
        target_deg = 20.0
        speed = 4.0
        expected = self._expected_landing(0, target_deg, speed)

        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, speed), 1)
        h.wait_status(STATUS_SLEWING)
        h.lib.host_set_ra_max_limit(5.0)

        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the slew completes on the grid it was planned against")
        self.assertEqual(h.lib.host_position_uncertain(), 0,
                         "a clean completion must keep the counters exact")


if __name__ == "__main__":
    unittest.main()
