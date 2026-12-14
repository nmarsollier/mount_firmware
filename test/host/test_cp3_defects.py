"""Focused CP3 regression — the three confirmed production defects.

- Standalone MoveAxis startup selection must use the complete initial candidate (base + manual).
- The legacy max_manual_dps ceiling must no longer reject valid High-capability velocities.
- PulseGuide must not change the active session's chopper configuration.
"""
import unittest

from harness import Harness, STATUS_TRACKING, CHOP_HYBRID

FINE = 0
HIGH = 1


class Cp3DefectTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    # ── Defect 1 + 2: standalone MoveAxis startup selection ──

    def test_fine_policy_slow_moveaxis_starts_fine(self):
        h = self.h
        h.lib.host_continuous_set_policy(FINE)
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 1), 0)
        self.assertEqual(h.lib.host_continuous_config(), FINE,
                         "a slow standalone MoveAxis must start in Fine")

    def test_fine_policy_fast_moveaxis_starts_high(self):
        h = self.h
        h.lib.host_continuous_set_policy(FINE)
        # 4.0 dps exceeds the Fine ceiling (0.96) but fits High: must select High, not reject.
        self.assertEqual(h.lib.host_move_axis_authorize(0, 4.0, 1), 0)
        self.assertEqual(h.lib.host_continuous_config(), HIGH,
                         "a fast standalone MoveAxis must start in High")

    def test_high_policy_slow_moveaxis_starts_high(self):
        h = self.h
        h.lib.host_continuous_set_policy(HIGH)
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.1, 1), 0)
        self.assertEqual(h.lib.host_continuous_config(), HIGH,
                         "the High policy always starts High, even at low velocity")

    # ── Defect 3: PulseGuide preserves the active chopper ──

    def test_guide_preserves_hybrid_chopper(self):
        h = self.h
        # Start a maintained High tracking session (2.0 dps base exceeds Fine 0.96).
        self.assertEqual(h.lib.host_tracking_start(2.0, 0.0, 1), 0)
        h.wait_status(STATUS_TRACKING)
        self.assertEqual(h.lib.host_continuous_config(), HIGH)
        self.assertEqual(h.lib.host_chop_mode(), CHOP_HYBRID, "High session must use the hybrid chopper")

        # A PulseGuide on the idle DEC axis must not change MRES or chopper.
        self.assertEqual(h.lib.host_motors_guide(1, 0.5, 100), 0)
        self.assertEqual(h.lib.host_chop_mode(), CHOP_HYBRID,
                         "a PulseGuide must not disable the hybrid chopper")


    # ── Acceleration limiter: motion ramps, not instantaneous ──

    def test_limiter_produces_ramped_motion(self):
        h = self.h
        h.lib.host_continuous_set_policy(HIGH)
        # Maintained High tracking at 4.0 dps (does not expire like MoveAxis).
        self.assertEqual(h.lib.host_tracking_start(4.0, 0.0, 1), 0)
        h.wait_status(STATUS_TRACKING)
        start = h.lib.host_ra_steps()
        # The executed velocity ramps from zero, so the axis moves progressively.
        h.wait_until(lambda: h.lib.host_ra_steps() != start, 2.0,
                     "RA must ramp up and move under the limiter")
        h.lib.host_motors_stop()
        h.wait_status(0)   # READY

    def test_tracking_stop_decelerates_gracefully(self):
        h = self.h
        h.lib.host_continuous_set_policy(HIGH)
        self.assertEqual(h.lib.host_tracking_start(4.0, 0.0, 1), 0)
        h.wait_status(STATUS_TRACKING)
        h.wait_until(lambda: h.lib.host_ra_steps() != 0, 2.0, "RA ramps up")
        # TRACKING_STOP installs a controlled stop (a deceleration curve) and returns
        # immediately; the coordinator finalizes to READY once the stop completes.
        self.assertEqual(h.lib.host_tracking_stop(), 0)
        h.wait_status(0, timeout=5.0)

    def test_moveaxis_release_ends_session_gracefully(self):
        h = self.h
        h.lib.host_continuous_set_policy(HIGH)
        self.assertEqual(h.lib.host_move_axis_authorize(0, 4.0, 1), 0)
        h.wait_until(lambda: h.lib.host_ra_steps() != 0, 2.0, "RA ramps up")
        # Releasing the manual correction (velocity 0) must decelerate and end the session.
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.0, 1), 0)
        h.wait_status(0, timeout=5.0)
        self.assertEqual(h.lib.host_continuous_config(), -1,
                         "the non-maintained session must finalize after the ramp")

    def test_executed_velocity_acceleration_bounded(self):
        import time
        h = self.h
        accel = h.lib.host_continuous_accel_dps2()
        h.lib.host_continuous_set_policy(HIGH)
        self.assertEqual(h.lib.host_tracking_start(4.0, 0.0, 1), 0)
        h.wait_status(STATUS_TRACKING)
        prev_v = h.lib.host_exec_velocity_dps(0)
        prev_t = time.monotonic()
        max_step = 0.0
        for _ in range(40):
            time.sleep(0.04)
            v = h.lib.host_exec_velocity_dps(0)
            t = time.monotonic()
            dt = t - prev_t
            step = abs(v - prev_v)
            max_step = max(max_step, step)
            # The velocity change per elapsed time must not exceed the profile acceleration,
            # with tolerance for discrete 50 ms updates and scheduling jitter.
            self.assertLessEqual(step, accel * dt + accel * 0.06 + 0.05,
                                 f"velocity step {step:.3f} exceeds accel {accel:.2f} * dt")
            prev_v = v
            prev_t = t
        self.assertGreater(max_step, 0.0, "the velocity must actually ramp, not jump")
        h.lib.host_motors_stop()
        h.wait_status(0)


    def test_velocity_transition_planner(self):
        import ctypes as C
        h = self.h
        nt = C.c_int64()
        disp = C.c_int64()
        # accel v0=100 -> v1=200 at d2=10: one segment, 10 ticks.
        self.assertEqual(h.lib.host_plan_transition(100, 200, 10, C.byref(nt), C.byref(disp)), 1)
        self.assertEqual(nt.value, 10)
        # decel v0=200 -> v1=100: one segment.
        self.assertEqual(h.lib.host_plan_transition(200, 100, 10, C.byref(nt), C.byref(disp)), 1)
        # reversal v0=100 -> v1=-100: two segments.
        self.assertEqual(h.lib.host_plan_transition(100, -100, 10, C.byref(nt), C.byref(disp)), 2)
        # zero delta: empty curve.
        self.assertEqual(h.lib.host_plan_transition(100, 100, 10, C.byref(nt), C.byref(disp)), 0)
        # invalid acceleration: failure.
        self.assertEqual(h.lib.host_plan_transition(100, 200, 0, C.byref(nt), C.byref(disp)), -1)

    def test_velocity_transition_reversal_signed_displacement(self):
        import ctypes as C
        h = self.h
        nt = C.c_int64()
        disp = C.c_int64()

        # Symmetric reversals integrate to ~zero in BOTH directions.  The negative-to-positive
        # direction is the confirmed sign defect: the first segment must decelerate toward zero
        # (positive second difference for a negative initial velocity), never accelerate further
        # negative.
        # v0=+100 -> v1=-100: 10 ticks decel (500) + 10 ticks accel (-500) = 0.
        self.assertEqual(h.lib.host_plan_transition(100, -100, 10, C.byref(nt), C.byref(disp)), 2)
        self.assertEqual(nt.value, 20)
        self.assertEqual(disp.value, 0)
        # v0=-100 -> v1=+100: the sign-defect direction.
        self.assertEqual(h.lib.host_plan_transition(-100, 100, 10, C.byref(nt), C.byref(disp)), 2)
        self.assertEqual(nt.value, 20)
        self.assertEqual(disp.value, 0)

        # Asymmetric reversals: the deceleration leg's signed area dominates, and the two
        # directions are exact opposites.
        # v0=+200 -> v1=-100: 2000 - 500 = 1500.
        self.assertEqual(h.lib.host_plan_transition(200, -100, 10, C.byref(nt), C.byref(disp)), 2)
        self.assertEqual(disp.value, 1500)
        # v0=-200 -> v1=+100: -1500.
        self.assertEqual(h.lib.host_plan_transition(-200, 100, 10, C.byref(nt), C.byref(disp)), 2)
        self.assertEqual(disp.value, -1500)


if __name__ == "__main__":
    unittest.main()
