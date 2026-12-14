"""Host tests — finite positioning cancellation and safety (MA10 High + Fine correction).

The MA10 finite move runs the bulk at the High resolution, then a residual Fine correction lands
it on the Fine-representable destination.  These tests verify the cancellation (STOP),
no-stale-state and unexpected-limit (D18) behaviours that previously revolved around the removed
fine-correction phase.
"""
import unittest

from harness import Harness, STATUS_READY, STATUS_SLEWING, STATUS_TRACKING, SIDEREAL_DPS

RA_LO_DEG, RA_HI_DEG = -100.0, 100.0
DEC_LO_DEG, DEC_HI_DEG = -150.0, 150.0

STATUS_ERROR = 4
TERM_FAULT = 4


def _round_to_multiple(v, m):
    mag = abs(v)
    q = mag // m
    if (mag % m) * 2 >= m:
        q += 1
    res = q * m
    return -res if v < 0 else res


class FinePositioningTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def _canonical(self, deg):
        return self.h.lib.host_deg_to_steps(deg)

    def _definitive(self, axis, target_deg):
        """The Fine-representable destination: the requested target quantized onto the Fine grid,
        clamped to the axis limits."""
        fine_q = self.h.canonical_microsteps() // self.h.fine_mres()
        lo = self._canonical(RA_LO_DEG if axis == 0 else DEC_LO_DEG)
        hi = self._canonical(RA_HI_DEG if axis == 0 else DEC_HI_DEG)
        target = self._canonical(target_deg)
        return max(lo, min(hi, _round_to_multiple(target, fine_q)))

    def test_stop_cancels_slew_no_fault(self):
        # STOP during the High trajectory cancels the whole operation: no spurious
        # fault and the reference stays valid.  The cancelled destination is
        # legitimately not reached.
        h = self.h
        self.assertEqual(h.lib.host_slew_to(50.0, 0.0, 1), 0)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(h.lib.host_motors_stop(), 0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_has_hardware_fault(), 0,
                         "STOP must not manufacture a hardware fault")
        self.assertEqual(h.lib.host_position_uncertain(), 0,
                         "a graceful STOP must preserve the reference")
        self.assertNotEqual(h.lib.host_ra_steps(), self._definitive(0, 50.0),
                            "the cancelled slew must not reach its destination")

    def test_fresh_slew_after_cancellation_reaches_own_destination(self):
        # A cancelled slew must not leak its residual into a subsequent operation: the
        # fresh slew reaches its own exact destination, independent of the executed start
        # left by the STOP.
        h = self.h
        self.assertEqual(h.lib.host_slew_to(50.0, 0.0, 1), 0)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(h.lib.host_motors_stop(), 0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_status(), STATUS_READY)

        expected = self._definitive(0, 20.0)
        self.assertEqual(h.lib.host_slew_to(20.0, 0.0, 2), 0)
        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_ra_steps(), expected,
                         "a fresh slew must reach its own destination, no stale correction")
        self.assertEqual(h.lib.host_dec_steps(), 0)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    def test_failed_correction_faults(self):
        # A residual correction whose Fine microstep switch fails must latch a hardware fault and
        # never report positioning completion.  The failure is armed during the (long) principal
        # High trajectory so the correction's Fine switch is the next microstep switch and fails.
        h = self.h
        self.assertEqual(h.lib.host_slew_to(20.0, 0.0, 1), 0)
        h.wait_status(STATUS_SLEWING)
        h.lib.host_tmc_set_microsteps_fail(1)
        h.wait_status(STATUS_ERROR, timeout=30.0)
        h.lib.host_wait_idle()
        self.assertEqual(h.lib.host_has_hardware_fault(), 1,
                         "a failed correction must latch a hardware fault")
        self.assertEqual(h.lib.host_positioning_completed(), 0,
                         "a failed correction must not report positioning completion")
        self.assertEqual(h.lib.host_termination_reason(), TERM_FAULT,
                         "a failed correction must terminate as FAULT")

    def test_unexpected_limit_stops_both_axes(self):
        # RA has a short trajectory and DEC a long one.  An unexpected generator limit
        # injected onto RA makes it finish with LIMIT while DEC still has remaining
        # movement; the coordinator must stop DEC too (D18) and not restore tracking.
        h = self.h
        self.assertEqual(h.lib.host_tracking_start(SIDEREAL_DPS, 0.0, 1), 0)
        h.wait_status(STATUS_TRACKING)

        self.assertEqual(h.lib.host_slew_to(10.0, 50.0, 2), 0)
        h.wait_status(STATUS_SLEWING)
        h.lib.host_gen_set_ra_max_limit(5.0)   # inject RA generator limit below its target

        h.wait_status(STATUS_READY, timeout=30.0)
        h.lib.host_wait_idle()

        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_tracking_maintained(), 0,
                         "an unexpected limit must not restore tracking")
        self.assertEqual(h.lib.host_has_hardware_fault(), 0,
                         "an unexpected limit is not a hardware fault")
        self.assertLess(h.lib.host_ra_steps(), self._canonical(6.0),
                        "RA must stop at/below the injected limit")
        self.assertLess(h.lib.host_dec_steps(), self._canonical(50.0),
                        "DEC must be stopped before reaching its destination")
        self.assertEqual(h.lib.host_position_uncertain(), 0,
                         "executed positions remain authoritative")


if __name__ == "__main__":
    unittest.main()
