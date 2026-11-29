"""Host tests — MA03 defects: limits, slow motion, proportionality, axis
independence and public-speed publication in the continuous MoveAxis executor."""
import time
import unittest

from harness import (Harness, STATUS_READY, STATUS_SLEWING, STATUS_ERROR,
                     STATUS_TRACKING, TRACKING_SIDEREAL)


class MoveAxisContinuousTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    # ── E02: the executor must not program past the configured limit ────────

    def test_move_axis_stops_at_ra_limit(self):
        h = self.h
        h.lib.host_set_ra_deg(99.95)   # 0.05 deg from the RA max limit (100)
        self.assertEqual(h.lib.host_mount_move_axis_speed(1.0, 0.0), 1)
        h.wait_status(STATUS_SLEWING)
        time.sleep(0.3)

        ra_deg = h.lib.host_ra_steps() * h.deg_per_step()
        self.assertLessEqual(ra_deg, 100.0 + h.deg_per_step(),
                             "RA must not move past its configured limit")
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.0, 0.0), 1)
        h.wait_status(STATUS_READY)

    # ── E08: reaching the limit completes the motion and finalises cleanly ──

    def test_limit_completion_restores_tracking(self):
        h = self.h
        self.assertEqual(h.lib.host_mount_tracking(TRACKING_SIDEREAL), 1)
        h.wait_status(STATUS_TRACKING)
        h.lib.host_set_ra_deg(99.95)
        self.assertEqual(h.lib.host_mount_move_axis_speed(1.0, 0.0), 1)
        h.wait_status(STATUS_SLEWING)

        # The axis reaches the limit: the motion completes gracefully (READY),
        # publishing the manual-session completion.
        h.wait_status(STATUS_READY)

        # A subsequent zero finalises the session and restores the saved tracking.
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.0, 0.0), 1)
        h.wait_status(STATUS_TRACKING)
        self.assertEqual(h.lib.host_tracking(), TRACKING_SIDEREAL,
                         "the saved tracking must be restored after finalising")
        self.assertEqual(h.lib.host_mount_stop(), 1)
        h.wait_status(STATUS_READY)

    # ── E08: one axis at its limit must not stop the other ──────────────────

    def test_ra_at_limit_does_not_stop_dec(self):
        h = self.h
        h.lib.host_set_ra_deg(99.95)
        self.assertEqual(h.lib.host_mount_move_axis_speed(1.0, 0.3), 1)
        h.wait_status(STATUS_SLEWING)
        time.sleep(0.2)

        # RA reached its limit and stopped, but DEC keeps advancing.
        self.assertGreater(h.lib.host_dec_steps(), 0, "DEC must keep advancing")
        self.assertEqual(h.lib.host_status(), STATUS_SLEWING,
                         "the motion must not complete while DEC is still moving")
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.0, 0.0), 1)
        h.wait_status(STATUS_READY)

    # ── E10: a reverse setpoint re-starts the executor after the limit ──────

    def test_reactivate_after_limit_reverses_axis(self):
        h = self.h
        self.assertEqual(h.lib.host_mount_tracking(TRACKING_SIDEREAL), 1)
        h.wait_status(STATUS_TRACKING)
        h.lib.host_set_ra_deg(99.95)
        self.assertEqual(h.lib.host_mount_move_axis_speed(1.0, 0.0), 1)
        h.wait_status(STATUS_SLEWING)

        # Reach the limit: the motion completes gracefully (READY).
        h.wait_status(STATUS_READY)
        ra_at_limit = h.lib.host_ra_steps()

        # A reverse setpoint re-starts the executor without a zero first.
        self.assertEqual(h.lib.host_mount_move_axis_speed(-1.0, 0.0), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_until(lambda: h.lib.host_ra_steps() < ra_at_limit, 2.0,
                     "the axis must move away from the limit")

        # Finalize and restore the saved tracking.
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.0, 0.0), 1)
        h.wait_status(STATUS_TRACKING)
        self.assertEqual(h.lib.host_tracking(), TRACKING_SIDEREAL,
                         "the saved tracking must be restored after finalising")
        self.assertEqual(h.lib.host_mount_stop(), 1)
        h.wait_status(STATUS_READY)

    # ── E03: a very slow velocity emits single pulses, never a burst ────────

    def test_slow_velocity_does_not_burst(self):
        h = self.h
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.001, 0.0), 1)
        h.wait_status(STATUS_SLEWING)
        time.sleep(0.05)   # ~0.5 steps owed at this rate
        self.assertLessEqual(h.lib.host_step_count(), 1,
                             "a slow velocity must not burst consecutive pulses")
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.0, 0.0), 1)
        h.wait_status(STATUS_READY)

    # ── E03: displacement tracks velocity × time ────────────────────────────

    def test_displacement_tracks_velocity_and_time(self):
        h = self.h
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.5, 0.0), 1)
        h.wait_status(STATUS_SLEWING)
        time.sleep(0.4)
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.0, 0.0), 1)
        h.wait_status(STATUS_READY)

        actual_deg = h.lib.host_ra_steps() * h.deg_per_step()
        # 0.5 dps × 0.4 s = 0.2 deg, with a little look-ahead slack.
        self.assertGreater(actual_deg, 0.15,
                           "displacement must track the commanded velocity")
        self.assertLess(actual_deg, 0.3,
                        "displacement must not wildly overshoot the commanded velocity")

    # ── E04: reversing one axis does not block the other ─────────────────────

    def test_ra_reversal_does_not_block_dec(self):
        h = self.h
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.5, 0.5), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_until(lambda: h.lib.host_step_count() > 0, 2.0, "pulses emitted")
        dec_before = h.lib.host_dec_steps()

        # Reverse RA; DEC must keep advancing while RA drains and flips DIR.
        self.assertEqual(h.lib.host_mount_move_axis_speed(-0.5, 0.5), 1)
        time.sleep(0.1)
        self.assertGreater(h.lib.host_dec_steps(), dec_before,
                           "DEC must keep advancing while RA reverses")
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.0, 0.0), 1)
        h.wait_status(STATUS_READY)

    # ── E06: the public speed state keeps its magnitude contract ────────────

    def test_public_speed_reflects_magnitude(self):
        h = self.h
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.5, 0.0), 1)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(h.lib.host_mount_move_axis_speed(-0.8, 0.3), 1)
        time.sleep(0.05)
        self.assertAlmostEqual(h.lib.host_ra_speed(), 0.8, places=3,
                               msg="the public RA speed magnitude must update")
        self.assertAlmostEqual(h.lib.host_dec_speed(), 0.3, places=3,
                               msg="the public DEC speed magnitude must update")
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.0, 0.0), 1)
        h.wait_status(STATUS_READY)

    # ── Timeout: a committed transmission that never confirms latches a fault ─

    def test_stuck_transmission_latches_hardware_fault(self):
        h = self.h
        h.lib.host_rmt_set_absent(0)   # RA completions never arrive
        self.assertEqual(h.lib.host_mount_move_axis_speed(0.5, 0.0), 1)
        h.wait_status(STATUS_SLEWING)
        h.wait_until(lambda: h.lib.host_step_count() > 0, 2.0,
                     "first batch committed")

        # The batch never confirms; the executor must latch a fault rather than
        # hold the slot forever while the motion stays active.
        h.wait_status(STATUS_ERROR)
        self.assertEqual(h.lib.host_has_hardware_fault(), 1,
                         "a stuck transmission must latch a hardware fault")
        self.assertEqual(h.lib.host_position_uncertain(), 1,
                         "a stuck transmission must flag position uncertainty")
        self.assertEqual(h.lib.host_admission_closed(), 1,
                         "a stuck transmission must close admission")


if __name__ == "__main__":
    unittest.main()
