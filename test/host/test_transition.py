"""MA10 CP3 — velocity-transition production integration.

Rapid motion — |velocity| above the nominal Fine ceiling (the curve threshold) — uses planned
velocity-transition curves; ordinary fine motion (within the threshold) uses direct velocity
updates.  Fixture velocities are derived from the selected profile's Fine/High capabilities, so
these tests run unchanged on every profile.
"""
import time
import unittest

from harness import Harness, STATUS_TRACKING, STATUS_READY, STATUS_SLEWING

HIGH = 1
FINE = 0


class TransitionIntegrationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    def threshold_dps(self):
        """Nominal fine/rapid boundary (deg/s): 6 · fine_max_rpm / gear_ratio."""
        return 6.0 * self.h.lib.host_fine_max_rpm() / self.h.lib.host_gear_ratio()

    def rapid_dps(self):
        """A rapid velocity strictly between the curve threshold and the High ceiling."""
        return (self.threshold_dps() + self.h.high_max_velocity_dps()) / 2.0

    def fine_dps(self):
        """A fine velocity strictly below the curve threshold (direct-update regime)."""
        return self.threshold_dps() * 0.5

    def stop_and_rest(self):
        self.h.lib.host_motors_stop()
        self.h.wait_status(STATUS_READY)

    def _drive_renewing(self, axis, auth_id, pred, timeout, desc):
        """Poll `pred`, renewing the MoveAxis authorization each poll so the manual survives its
        250 ms lease while the velocity ramps toward a rapid target."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if pred():
                return
            self.assertEqual(self.h.lib.host_move_axis_renew(axis, auth_id), 0,
                             f"MoveAxis renewal failed while waiting for {desc}")
            time.sleep(0.05)
        raise AssertionError(f"timeout waiting for {desc}")

    # ── rapid motion uses a transition (accel curve) ──

    def test_rapid_tracking_ramps_from_rest(self):
        h = self.h
        rapid = self.rapid_dps()
        self.assertGreater(rapid, self.threshold_dps(), "the fixture must be rapid")
        h.lib.host_continuous_set_policy(HIGH)
        self.assertEqual(h.lib.host_tracking_start(rapid, 0.0, 1), 0)
        h.wait_status(STATUS_TRACKING)
        # Immediately after admission the velocity is near zero (the accel curve starts there),
        # not the rapid target.
        v0 = h.lib.host_exec_velocity_dps(0)
        self.assertLess(v0, self.threshold_dps(),
                        f"rapid motion must ramp, not jump (v0={v0:.3f})")
        h.wait_until(lambda: h.lib.host_exec_velocity_dps(0) > self.threshold_dps(), 3.0,
                     "rapid velocity ramps up past the threshold")
        self.stop_and_rest()

    # ── fine motion uses a direct velocity update (no transition) ──

    def test_fine_moveaxis_sets_velocity_directly(self):
        h = self.h
        fine = self.fine_dps()
        self.assertLess(fine, self.threshold_dps(), "the fixture must be fine")
        h.lib.host_continuous_set_policy(FINE)
        self.assertEqual(h.lib.host_move_axis_authorize(0, fine, 1), 0)
        v0 = h.lib.host_exec_velocity_dps(0)
        self.assertAlmostEqual(v0, fine, delta=0.1,
                               msg=f"fine motion must set the velocity directly (v0={v0:.3f})")
        self.stop_and_rest()

    # ── rapid reversal uses a transition through zero ──

    def test_rapid_reversal_decelerates_through_zero(self):
        h = self.h
        rapid = self.rapid_dps()
        reach = rapid * 0.8
        h.lib.host_continuous_set_policy(HIGH)
        self.assertEqual(h.lib.host_tracking_start(rapid, 0.0, 1), 0)
        h.wait_status(STATUS_TRACKING)
        h.wait_until(lambda: h.lib.host_exec_velocity_dps(0) > reach, 3.0, "reach rapid velocity")
        self.assertEqual(h.lib.host_tracking_start(-rapid, 0.0, 1), 0)
        crossed = False
        prev = h.lib.host_exec_velocity_dps(0)
        for _ in range(50):
            time.sleep(0.04)
            v = h.lib.host_exec_velocity_dps(0)
            if prev > 0.0 and v <= 0.0:
                crossed = True
                break
            prev = v
        self.assertTrue(crossed, "a rapid reversal must decelerate through zero")
        self.stop_and_rest()

    def test_negative_to_positive_reversal_net_zero_displacement(self):
        # A symmetric -rapid → +rapid reversal must net ~zero displacement.
        h = self.h
        rapid = self.rapid_dps()
        reach = rapid * 0.8
        h.lib.host_continuous_set_policy(HIGH)
        self.assertEqual(h.lib.host_tracking_start(-rapid, 0.0, 1), 0)
        h.wait_until(lambda: h.lib.host_exec_velocity_dps(0) < -reach, 3.0, "reach -rapid")
        start = h.lib.host_ra_steps()
        self.assertEqual(h.lib.host_tracking_start(rapid, 0.0, 1), 0)
        h.wait_until(lambda: h.lib.host_exec_velocity_dps(0) > reach, 3.0, "reach +rapid")
        end = h.lib.host_ra_steps()
        delta_deg = (end - start) * h.lib.host_deg_per_step()
        self.assertAlmostEqual(delta_deg, 0.0, delta=1.0,
                               msg=f"negative-to-positive reversal must net ~zero (got {delta_deg:.3f}°)")
        self.stop_and_rest()

    # ── hot replacement during acceleration ──

    def test_hot_replacement_during_acceleration(self):
        h = self.h
        rapid1 = self.rapid_dps()
        rapid2 = (self.threshold_dps() + rapid1) / 2.0   # distinct, still above the threshold
        self.assertGreater(rapid2, self.threshold_dps(), "both targets must be rapid")
        h.lib.host_continuous_set_policy(HIGH)
        self.assertEqual(h.lib.host_move_axis_authorize(0, rapid1, 42), 0)

        # Confirm the motion is accelerating toward rapid1, renewing its 250 ms lease as it ramps.
        self._drive_renewing(0, 42,
                             lambda: h.lib.host_exec_velocity_dps(0) > rapid1 * 0.3, 3.0,
                             "initial motion accelerating")
        self.assertLess(h.lib.host_exec_velocity_dps(0), rapid1,
                        "the motion must still be accelerating toward the first target")

        # Replace the ramping curve with a second rapid target — a curve-for-curve replacement —
        # and verify velocity continuity (the axis keeps moving, no jump to zero).
        self.assertEqual(h.lib.host_move_axis_authorize(0, rapid2, 43), 0)
        self.assertTrue(h.lib.host_axis_running(0), "a hot replacement must not stop the axis")
        self.assertGreater(h.lib.host_exec_velocity_dps(0), 0.0,
                           "the replacement must preserve a nonzero velocity")

        # Drive to the replacement target, renewing its authorization across the lease.
        self._drive_renewing(0, 43,
                             lambda: abs(h.lib.host_exec_velocity_dps(0) - rapid2) < 0.1, 5.0,
                             "arrive at the replacement target")
        self.stop_and_rest()

    # ── controlled stop and replacement before rest ──

    def test_controlled_stop_replaced_before_rest(self):
        h = self.h
        rapid = self.rapid_dps()
        reach = rapid * 0.8
        h.lib.host_continuous_set_policy(HIGH)
        self.assertEqual(h.lib.host_tracking_start(rapid, 0.0, 1), 0)
        h.wait_status(STATUS_TRACKING)
        h.wait_until(lambda: h.lib.host_exec_velocity_dps(0) > reach, 3.0, "reach rapid velocity")
        # TRACKING_STOP installs a controlled deceleration curve, not a hard stop.
        self.assertEqual(h.lib.host_tracking_stop(), 0)
        v_stop = h.lib.host_exec_velocity_dps(0)
        self.assertGreater(v_stop, 0.0,
                           "a controlled stop must leave a nonzero velocity (a hard stop must not satisfy this)")
        self.assertLess(v_stop, rapid, "the stop must begin decelerating, not hold velocity")
        # A new rapid motion replaces the stopping curve in hot, before physical rest.
        self.assertEqual(h.lib.host_tracking_start(rapid, 0.0, 1), 0)
        self.assertTrue(h.lib.host_axis_running(0), "the replacement restarts motion without a stop")
        self.stop_and_rest()

    # ── general controlled STOP (the STOP command during rapid motion) ──

    def test_stop_command_during_rapid_tracking_decelerates(self):
        h = self.h
        rapid = self.rapid_dps()
        reach = rapid * 0.8
        h.lib.host_continuous_set_policy(HIGH)
        self.assertEqual(h.lib.host_tracking_start(rapid, 0.0, 1), 0)
        h.wait_status(STATUS_TRACKING)
        h.wait_until(lambda: h.lib.host_exec_velocity_dps(0) > reach, 3.0, "reach rapid velocity")
        # STOP installs a controlled deceleration curve: the axis is still moving immediately after
        # admission (an abrupt stop would already read ~0), then its velocity decays progressively.
        self.assertEqual(h.lib.host_motors_stop(), 0)
        v1 = h.lib.host_exec_velocity_dps(0)
        self.assertGreater(v1, self.threshold_dps(),
                           f"the axis must still be moving right after STOP (v1={v1:.3f})")
        time.sleep(0.1)
        v2 = h.lib.host_exec_velocity_dps(0)
        self.assertLess(v2, v1, "the velocity must decay progressively, not hold or jump")
        h.wait_status(STATUS_READY)

    def test_stop_command_during_slew_terminates(self):
        h = self.h
        self.assertEqual(h.lib.host_slew_to(20.0, 0.0, 5), 0)
        h.wait_status(STATUS_SLEWING)
        h.wait_until(lambda: h.lib.host_ra_steps() != 0, 1.0, "slew moves")
        self.assertEqual(h.lib.host_motors_stop(), 0)
        h.wait_status(STATUS_READY)
        self.assertEqual(h.lib.host_termination_reason(), 2)  # TERM_STOPPED
        self.assertEqual(h.lib.host_positioning_completed(), 0)

    # ── preventive braking throughout continuous rapid motion ──

    def test_preventive_braking_before_operational_limit(self):
        h = self.h
        rapid = self.rapid_dps()
        h.lib.host_continuous_set_policy(HIGH)
        self.assertEqual(h.lib.host_tracking_start(rapid, 0.0, 1), 0)
        h.wait_status(STATUS_TRACKING)
        # Reach the steady rapid velocity so the braking distance can be dimensioned against it.
        h.wait_until(lambda: h.lib.host_exec_velocity_dps(0) > rapid * 0.95, 3.0, "reach rapid velocity")

        # Dimension the motors-layer limit at the braking distance of the executed velocity, so the
        # preventive braking can physically complete (no artificial hard-stop margin).  The
        # generator's hard limit is untouched, so this is soft preventive braking — the session must
        # keep TRACKING and decelerate progressively, not be hard-limit-terminated.
        accel = h.accel_dps2()
        braking_distance = rapid * rapid / (2.0 * accel)
        current_deg = h.lib.host_deg_per_step() * h.lib.host_ra_steps()
        h.lib.host_set_ra_max_limit(current_deg + braking_distance)

        prev = h.lib.host_exec_velocity_dps(0)
        decay_samples = 0
        for _ in range(40):
            time.sleep(0.05)
            v = h.lib.host_exec_velocity_dps(0)
            if v < prev - 0.05:
                decay_samples += 1
            prev = v
            if v < self.threshold_dps():
                break
        self.assertGreaterEqual(decay_samples, 2,
                                "the axis must decelerate progressively, not stop abruptly")
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING,
                         "controlled braking must not hard-limit-terminate the session")
        self.stop_and_rest()

    # ── hard-limit interruption is distinct and authoritative ──

    def test_hard_limit_truncates_transition(self):
        h = self.h
        rapid = self.rapid_dps()
        h.lib.host_continuous_set_policy(HIGH)
        self.assertEqual(h.lib.host_tracking_start(rapid, 0.0, 1), 0)
        h.wait_status(STATUS_TRACKING)
        h.wait_until(lambda: h.lib.host_ra_steps() != 0, 2.0, "axis moves")
        # Shrink the generator's hard RA limit: this terminates the session (unlike the motors-layer
        # braking limit above), and the axis never exceeds the hard limit.
        h.lib.host_gen_set_ra_max_limit(0.05)
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertLessEqual(h.lib.host_ra_steps(), h.lib.host_deg_to_steps(0.05) + 64,
                             "the axis must not overshoot the operational limit")


if __name__ == "__main__":
    unittest.main()
