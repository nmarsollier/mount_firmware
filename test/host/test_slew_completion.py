"""Host tests — a finite slew reaches its exact (or closest-representable) destination.

A slew runs a primary displacement at the speed-policy resolution, then an internal
fine correction at the finest resolution (MRES 128, quantum 2) removes the residual
left by the primary's destination snapping.  The completed counter therefore lands on
the exact canonical target when it is even, or the closest even position when it is
odd — never beyond the axis limits.  These tests drive a slew to completion (no STOP),
which the rest of the host suite never does.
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
        """Non-mutating canonical step count for `deg` (the exact firmware
        conversion), so computing expected destinations never disturbs the mount."""
        return self.h.lib.host_deg_to_steps(deg)

    def _definitive(self, axis, target_deg, start_steps=0):
        """The definitive destination: the closest representable position to the
        target on the finest-resolution grid anchored at `start_steps`, clamped to
        the axis limits — single rounding on the finest grid, matching the
        production invariant (never primary-then-residual double rounding)."""
        lo = self._canonical(RA_LO_DEG if axis == 0 else DEC_LO_DEG)
        hi = self._canonical(RA_HI_DEG if axis == 0 else DEC_HI_DEG)
        target = self._canonical(target_deg)
        return start_steps + _reachable(target - start_steps, 2, lo, hi, start_steps)

    def _target_deg(self, predicate, base=20.0, max_k=128):
        """A degree near `base` whose canonical step count satisfies `predicate`,
        found by nudging the base degree by whole canonical steps.  Uses the exact
        firmware conversion so it is deterministic and never disturbs the mount."""
        step = self.h.deg_per_step()
        for k in range(0, max_k):
            for sign in (1.0, -1.0):
                deg = base + sign * k * step
                if predicate(self.h.lib.host_deg_to_steps(deg)):
                    return deg
        raise AssertionError(f"no degree near {base} satisfies the predicate")

    def test_slew_lands_on_grid_reachable_destination(self):
        h = self.h
        target_deg = 20.0
        speed = 4.0
        expected = self._definitive(0, target_deg)

        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, speed), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the completed slew must land exactly on its snapped destination")
        self.assertEqual(h.lib.host_ra_steps() % 2, 0,
                         "the destination must be even (finest representable position)")
        self.assertEqual(h.lib.host_dec_steps(), 0,
                         "a pure-RA slew must not move DEC")
        self.assertEqual(h.lib.host_position_uncertain(), 0,
                         "a clean completion must not flag uncertainty")

    def test_slew_lands_both_axes_of_different_length(self):
        h = self.h
        ra_deg, dec_deg = 20.0, 10.0
        speed = 4.0
        expected_ra = self._definitive(0, ra_deg)
        expected_dec = self._definitive(1, dec_deg)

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
        expected = self._definitive(0, target_deg)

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
        expected = self._definitive(0, target_deg)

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
        expected_dec = self._definitive(1, 20.0)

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
        # The target coincides with the RA max limit.  The reachable grid is
        # anchored at the actual executed start, so the definitive destination is
        # the closest representable position to the limit on that grid — not a
        # fixed "floor to even" of the limit itself.
        speed = 4.0
        ra_lo = self._canonical(RA_LO_DEG)
        ra_hi = self._canonical(RA_HI_DEG)
        h.lib.host_set_ra_deg(91.5)
        start = h.lib.host_ra_steps()
        expected = start + _reachable(ra_hi - start, 2, ra_lo, ra_hi, start)

        self.assertEqual(h.lib.host_enqueue_slew(RA_HI_DEG, 0.0, speed), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the slew to the limit must land on the start-anchored grid")
        self.assertLessEqual(h.lib.host_ra_steps(), ra_hi,
                             "the slew must never overshoot the limit")
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_slew_to_limit_from_odd_start_lands_on_odd_grid(self):
        # The reachable grid is anchored at the start: an odd start reaches the
        # odd limit exactly, rather than the even "floor to even" of the limit.
        h = self.h
        speed = 4.0
        ra_lo = self._canonical(RA_LO_DEG)
        ra_hi = self._canonical(RA_HI_DEG)
        h.lib.host_set_ra_steps(1)   # an odd executed starting position
        start = h.lib.host_ra_steps()
        self.assertEqual(start % 2, 1, "the fixture must start from an odd position")
        expected = start + _reachable(ra_hi - start, 2, ra_lo, ra_hi, start)

        self.assertEqual(h.lib.host_enqueue_slew(RA_HI_DEG, 0.0, speed), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "an odd start must land on the odd grid, not the even floor")
        self.assertLessEqual(h.lib.host_ra_steps(), ra_hi,
                             "the slew must never overshoot the limit")
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_definitive_uses_single_rounding_not_double(self):
        # The production definitive is single rounding on the finest grid anchored
        # at the start.  The obsolete oracle that quantized the primary then its
        # residual (double rounding) selects a different destination when the
        # canonical target sits in the upper half of the primary grid.  Not
        # applicable when the primary grid is already the finest (primary_q == 2).
        h = self.h
        speed = 4.0
        primary_q = self.h.canonical_microsteps() // self.h.microsteps_select(speed)
        if primary_q == 2:
            self.skipTest("double-rounding divergence requires a coarse primary grid "
                          "(primary_q > 2); this profile's primary is already finest")
        target_deg = self._target_deg(
            lambda t: t % 2 == 1 and (t % primary_q) * 2 > primary_q)
        target = self.h.lib.host_deg_to_steps(target_deg)
        lo = self._canonical(RA_LO_DEG)
        hi = self._canonical(RA_HI_DEG)

        single = _reachable(target, 2, lo, hi, 0)
        primary = _reachable(target, primary_q, lo, hi, 0)
        double = primary + _reachable(target - primary, 2, lo, hi, primary)
        self.assertNotEqual(single, double,
                            "the fixture must expose the double-rounding divergence")

        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, speed), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), single,
                         "the definitive destination is single rounding on the finest grid")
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
        expected = self._definitive(0, target_deg)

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
