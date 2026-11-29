"""Host tests — REF01.4: a coarse slew completes to its exact canonical target.

A coarse slew emits one STEP pulse per ``canonical / slew`` canonical steps and
stops short of the target by the residual (the remainder that does not divide
into a whole coarse pulse).  The planner then switches back to fine resolution and
emits that residual one canonical step at a time, so the final counter equals the
target exactly — never overshooting it.  These tests drive a slew to completion
(no STOP), which the rest of the host suite never does.
"""
import unittest

from harness import Harness, STATUS_READY, STATUS_SLEWING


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

    def test_slew_completes_to_exact_target_including_residual(self):
        h = self.h
        target_deg = 20.0   # above gentle_distance_deg (coarse), non-zero residual
        expected = self._canonical_target(0, target_deg)

        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, 4.0), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the completed slew must land exactly on the target")
        self.assertEqual(h.lib.host_dec_steps(), 0,
                         "a pure-RA slew must not move DEC")
        self.assertEqual(h.lib.host_position_uncertain(), 0,
                         "a clean completion must not flag uncertainty")

    def test_slew_completes_both_axes_of_different_length(self):
        h = self.h
        ra_deg, dec_deg = 20.0, 10.0   # different coarse lengths, both non-zero residual
        expected_ra = self._canonical_target(0, ra_deg)
        expected_dec = self._canonical_target(1, dec_deg)

        self.assertEqual(h.lib.host_enqueue_slew(ra_deg, dec_deg, 4.0), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected_ra,
                         "the longer RA axis must land exactly on its target")
        self.assertEqual(h.lib.host_dec_steps(), expected_dec,
                         "the shorter DEC axis must land exactly on its target")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_negative_slew_completes_to_exact_target(self):
        h = self.h
        target_deg = -20.0
        expected = self._canonical_target(0, target_deg)

        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, 4.0), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "a negative slew must land exactly on its target")
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_small_fine_slew_completes_exactly(self):
        h = self.h
        target_deg = 0.5   # below the gentle threshold: fine resolution, no residual
        expected = self._canonical_target(0, target_deg)

        self.assertEqual(h.lib.host_enqueue_slew(target_deg, 0.0, 4.0), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=15.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "a fine slew must land exactly on its target")
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_slew_with_stationary_axis_completes(self):
        h = self.h
        # RA has zero speed and zero displacement (the single-axis relative-slew
        # path); DEC moves.  The stationary axis must not hang the completion.
        expected_dec = self._canonical_target(1, 20.0)

        self.assertEqual(h.lib.host_enqueue_slew_rates(0.0, 20.0, 0.0, 4.0), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), 0,
                         "a zero-speed axis must not move")
        self.assertEqual(h.lib.host_dec_steps(), expected_dec,
                         "the moving axis must land exactly on its target")
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_slew_to_limit_completes_exactly(self):
        h = self.h
        # The target coincides with the RA max limit; the axis is truncated by the
        # limit clamp (at_limit) while the residual must still reach the limit
        # exactly, never integrating the previous coarse velocity at fine resolution.
        expected = self._canonical_target(0, 100.0)   # == ra_max
        h.lib.host_set_ra_deg(91.5)   # 8.5° coarse slew with a non-zero residual

        self.assertEqual(h.lib.host_enqueue_slew(100.0, 0.0, 4.0), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the slew to the limit must land exactly on it")
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_slew_truncated_by_limit_ends_at_limit(self):
        h = self.h
        # Shrink the RA max limit mid-slew so the axis truncates at 5° short of its
        # 20° target.  The slew must still end (READY) with exact counters at the
        # limit, never declaring the unreached destination.
        expected = self._canonical_target(0, 5.0)

        self.assertEqual(h.lib.host_enqueue_slew(20.0, 0.0, 4.0), 1)
        h.wait_status(STATUS_SLEWING)
        h.lib.host_set_ra_max_limit(5.0)

        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "the truncated slew must end exactly at the limit")
        self.assertEqual(h.lib.host_position_uncertain(), 0,
                         "a clean limit truncation must keep the counters exact")


if __name__ == "__main__":
    unittest.main()
