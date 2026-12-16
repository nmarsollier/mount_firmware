"""Host tests — STOP is a barrier: it must not report READY before the motion
task has actually finished.

The production motion task runs in a real thread while motors_stop() runs in
the test thread.  Without a stop barrier, motors_stop() could return before the
motion task has left its loop and drained the step generator, so a caller could enqueue a new
move while the mount is still finishing.  PR5 makes STOP graceful: it drains the
in-flight batches (exact position, no uncertainty) and publishes READY only
after the motion task is idle.
"""
import unittest

from harness import Harness, STATUS_READY, STATUS_TRACKING, STATUS_ERROR

MOTOR_ERR_HARDWARE_ERROR = 4


class StopBarrierTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def test_stop_waits_for_motion_task_to_finish(self):
        h = self.h
        # A continuous manual move keeps the motion task in its continuous loop
        # until a stop arrives.  A MoveAxis-initiated session is non-maintained
        # tracking (STATUS_TRACKING).
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 42), 0)
        h.wait_status(STATUS_TRACKING)

        # STOP must not return until the motion task has exited its loop and
        # drained the in-flight batches.  The graceful drain preserves the exact
        # position, so no uncertainty is flagged.
        self.assertEqual(h.lib.host_motors_stop(), 0)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_position_uncertain(), 0)
        # The graceful drain accounts every emitted pulse exactly: each STEP
        # transmission advances `steps_per_pulse()` canonical steps at the active
        # (continuous) resolution.
        self.assertEqual(h.lib.host_ra_steps(),
                         len(h.ra_steps_recorded()) * h.steps_per_pulse(),
                         "RA counter != emitted RA pulses")

    def test_immediate_stop_rest_timeout_faults_and_blocks(self):
        # A stop whose immediate barrier cannot confirm generator rest is a hardware
        # fault (never a clean NOT_READY), and the resulting ERROR refuses new motion.
        h = self.h
        h.lib.host_gen_force_stuck_pulse(1)   # wedge the electrical pulse → rest never confirmed
        try:
            self.assertEqual(h.lib.host_motors_stop(), MOTOR_ERR_HARDWARE_ERROR)
            self.assertEqual(h.lib.host_status(), STATUS_ERROR)
            self.assertEqual(h.lib.host_has_hardware_fault(), 1)

            # New motion is refused while the ERROR is latched.
            self.assertEqual(h.lib.host_slew_to(5.0, 0.0, 1), MOTOR_ERR_HARDWARE_ERROR)
        finally:
            # Clear the wedge even on a failed assertion, so it never contaminates later tests.
            h.lib.host_gen_force_stuck_pulse(0)


if __name__ == "__main__":
    unittest.main()
