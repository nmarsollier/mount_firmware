"""Host tests — finite-positioning transitions (checkpoint 3, MOUNT v4).

SLEW_TO and SLEW_AND_TRACK admit from REST and TRACKING (maintained tracking,
MoveAxis-initiated sessions, active manual and active guiding) and are rejected during
SLEWING, PARKED and ERROR.  The previous continuous session is terminated and the finite
trajectory is planned from the executed post-stop position.  SLEW_TO completes without
restoring tracking; SLEW_AND_TRACK establishes only the explicitly requested velocities.
"""
import time
import unittest

from harness import (Harness, STATUS_READY, STATUS_SLEWING, STATUS_TRACKING,
                     STATUS_PARKED, STATUS_ERROR)

MOTOR_OK = 0
MOTOR_ERR_OUT_OF_RANGE = 2
MOTOR_ERR_HARDWARE_ERROR = 4
MOTOR_ERR_PARKED = 5
MOTOR_ERR_BUSY = 6
MOTOR_ERR_INVALID_AUTHORIZATION = 7

TERM_NONE = 0
TERM_COMPLETED = 1
TERM_LIMIT = 3


class FinitePositioningTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()
        self.h.lib.host_set_dec_deg(90.0)

    def _slew_to(self, ra, dec, op_id=1):
        return self.h.lib.host_slew_to(ra, dec, op_id)

    def _sat(self, ra, dec, tra, tdec, op_id=1):
        return self.h.lib.host_slew_and_track(ra, dec, tra, tdec, op_id)

    def _tracking(self, ra_dps=0.5, dec_dps=0.0, op_id=7):
        return self.h.lib.host_tracking_start(ra_dps, dec_dps, op_id)

    # ── SLEW_TO admission matrix ────────────────────────────────────────────

    def test_slew_to_from_rest(self):
        h = self.h
        self.assertEqual(self._slew_to(5.0, 0.0), MOTOR_OK)
        h.wait_status(STATUS_READY, timeout=30.0)
        self.assertEqual(h.lib.host_positioning_completed(), 1)
        self.assertEqual(h.lib.host_termination_reason(), TERM_COMPLETED)

    def test_slew_to_from_slewing_rejected(self):
        h = self.h
        self.assertEqual(self._slew_to(20.0, 0.0), MOTOR_OK)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(self._slew_to(5.0, 0.0), MOTOR_ERR_BUSY)
        h.wait_status(STATUS_READY, timeout=30.0)

    def test_slew_to_from_parked_rejected(self):
        h = self.h
        h.lib.host_motors_park()
        self.assertEqual(self._slew_to(5.0, 0.0), MOTOR_ERR_PARKED)

    def test_slew_to_from_error_rejected(self):
        h = self.h
        h.lib.host_enter_hardware_fault()
        self.assertEqual(self._slew_to(5.0, 0.0), MOTOR_ERR_HARDWARE_ERROR)

    def test_slew_to_from_maintained_tracking_no_restore(self):
        # SLEW_TO from maintained tracking positions and completes WITHOUT restoring tracking.
        h = self.h
        self.assertEqual(self._tracking(0.5, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING)
        self.assertEqual(self._slew_to(5.0, 0.0, 8), MOTOR_OK)
        h.wait_status(STATUS_READY, timeout=30.0)
        self.assertEqual(h.lib.host_positioning_completed(), 1)
        self.assertEqual(h.lib.host_tracking_maintained(), 0, "no implicit tracking restore")
        self.assertEqual(h.lib.host_status(), STATUS_READY)

    # ── SLEW_AND_TRACK admission matrix ─────────────────────────────────────

    def test_sat_from_slewing_rejected(self):
        h = self.h
        self.assertEqual(self._sat(20.0, 0.0, 0.5, 0.0), MOTOR_OK)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(self._sat(5.0, 0.0, 0.5, 0.0), MOTOR_ERR_BUSY)
        h.wait_status(STATUS_TRACKING, timeout=30.0)

    def test_sat_from_parked_rejected(self):
        h = self.h
        h.lib.host_motors_park()
        self.assertEqual(self._sat(5.0, 0.0, 0.5, 0.0), MOTOR_ERR_PARKED)

    def test_sat_from_error_rejected(self):
        h = self.h
        h.lib.host_enter_hardware_fault()
        self.assertEqual(self._sat(5.0, 0.0, 0.5, 0.0), MOTOR_ERR_HARDWARE_ERROR)

    def test_sat_from_maintained_tracking(self):
        # SLEW_AND_TRACK from maintained tracking terminates it and establishes the
        # explicitly requested velocities after positioning.
        h = self.h
        self.assertEqual(self._tracking(0.5, 0.0), MOTOR_OK)
        self.assertEqual(self._sat(5.0, 0.0, 0.3, -0.2, 9), MOTOR_OK)
        h.wait_status(STATUS_TRACKING, timeout=30.0)
        self.assertEqual(h.lib.host_positioning_completed(), 1)
        self.assertEqual(h.lib.host_tracking_maintained(), 1)

    # ── finite positioning from continuous movement ─────────────────────────

    def test_slew_to_from_moveaxis_session(self):
        # A finite SLEW_TO from a MoveAxis-initiated session terminates the manual and its
        # authorization.
        h = self.h
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(self._slew_to(5.0, 0.0, 8), MOTOR_OK)
        h.wait_status(STATUS_READY, timeout=30.0)
        self.assertEqual(h.lib.host_positioning_completed(), 1)
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 0, "manual authorization invalidated")
        self.assertEqual(h.lib.host_move_axis_ra_active(), 0, "manual component cleared")

    def test_slew_to_from_manual_on_both_axes(self):
        # Independent manual on both axes is terminated by the finite SLEW_TO.
        h = self.h
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_move_axis_authorize(1, 0.3, 43), MOTOR_OK)
        self.assertEqual(self._slew_to(5.0, 0.0, 8), MOTOR_OK)
        h.wait_status(STATUS_READY, timeout=30.0)
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 0)
        self.assertEqual(h.lib.host_move_axis_auth_id(1), 0)

    def test_slew_to_during_guiding(self):
        # A finite SLEW_TO during active guiding cancels the guide and positions.
        h = self.h
        self.assertEqual(self._tracking(0.5, 0.0), MOTOR_OK)
        self.assertEqual(h.lib.host_motors_guide(0, 0.1, 2000), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(self._slew_to(5.0, 0.0, 8), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 0, "timed guide cancelled")
        h.wait_status(STATUS_READY, timeout=30.0)
        self.assertEqual(h.lib.host_positioning_completed(), 1)

    # ── rejected requests preserve continuous movement ──────────────────────

    def test_invalid_destination_preserves_tracking(self):
        h = self.h
        self.assertEqual(self._tracking(0.5, 0.0), MOTOR_OK)
        self.assertEqual(self._slew_to(200.0, 0.0, 8), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING, "tracking preserved")
        self.assertEqual(h.lib.host_tracking_maintained(), 1)

    def test_invalid_tracking_params_preserve_movement(self):
        # A non-finite tracking candidate is rejected (MA10: only non-finite is rejected here;
        # a finite above-ceiling candidate is saturated, never rejected), preserving the
        # existing tracking session.
        h = self.h
        self.assertEqual(self._tracking(0.5, 0.0), MOTOR_OK)
        self.assertEqual(self._sat(5.0, 0.0, float("nan"), 0.0, 9), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING, "tracking preserved")
        self.assertEqual(h.lib.host_tracking_maintained(), 1)

    def test_invalid_destination_preserves_manual(self):
        h = self.h
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(self._slew_to(200.0, 0.0, 8), MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 42, "manual authorization preserved")
        self.assertEqual(h.lib.host_move_axis_ra_active(), 1, "manual component preserved")

    def test_obsolete_renewal_rejected_after_slew(self):
        # A renewable authorization invalidated by the finite SLEW_TO cannot be renewed.
        h = self.h
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(self._slew_to(5.0, 0.0, 8), MOTOR_OK)
        h.wait_status(STATUS_READY, timeout=30.0)
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 0, "authorization invalidated")
        self.assertEqual(h.lib.host_move_axis_renew(0, 42), MOTOR_ERR_INVALID_AUTHORIZATION)

    def test_slew_to_from_tracking_reaches_destination(self):
        # The finite trajectory is planned from the executed post-stop position, so the
        # axis reaches the requested destination even from a moving continuous session.
        h = self.h
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)   # moving maintained tracking
        self.assertEqual(self._slew_to(5.0, 0.0, 8), MOTOR_OK)
        h.wait_status(STATUS_READY, timeout=30.0)
        self.assertEqual(h.lib.host_positioning_completed(), 1)
        ra_deg = h.lib.host_ra_steps() * h.deg_per_step()
        self.assertAlmostEqual(ra_deg, 5.0, delta=0.001,
                               msg="destination reached from a moving start")

    # ── pending-limit admission: defer to the coordinator, never erase ───────

    def test_slew_to_defers_pending_limit(self):
        # A finite positioning must not silently erase a pending limit termination: it is
        # rejected (BUSY) and the coordinator processes the limit (TERM_LIMIT).
        h = self.h
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        h.lib.host_gen_force_limit_finish(0)   # a limit is already pending
        self.assertEqual(self._slew_to(5.0, 0.0, 8), MOTOR_ERR_BUSY)
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_LIMIT)

    def test_sat_defers_pending_limit(self):
        h = self.h
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        h.lib.host_gen_force_limit_finish(0)
        self.assertEqual(self._sat(5.0, 0.0, 0.5, 0.0, 9), MOTOR_ERR_BUSY)
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_LIMIT)

    def test_positioning_after_limit_termination(self):
        # After the limit is processed (TERM_LIMIT, READY), a subsequent valid positioning
        # from REST is admitted — no latched error or mandatory reset/SET_HOME.
        h = self.h
        self.assertEqual(self._tracking(1.0, 0.0), MOTOR_OK)
        h.lib.host_gen_force_limit_finish(0)
        self.assertEqual(self._slew_to(5.0, 0.0, 8), MOTOR_ERR_BUSY)
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_LIMIT)
        self.assertEqual(self._slew_to(5.0, 0.0, 9), MOTOR_OK)
        h.wait_status(STATUS_READY, timeout=30.0)
        self.assertEqual(h.lib.host_positioning_completed(), 1)

    # ── D18: two-axis finite positioning with an unexpected limit ───────────

    def _assert_d18_global_stop(self, limited_axis):
        h = self.h
        if limited_axis == 1:
            h.lib.host_set_dec_deg(0.0)   # DEC starts at 0 so a max limit is ahead
        ra_start = h.lib.host_ra_steps()
        dec_start = h.lib.host_dec_steps()
        self.assertEqual(self._slew_to(20.0, 20.0, 8), MOTOR_OK)
        h.wait_status(STATUS_SLEWING)
        if limited_axis == 0:
            h.lib.host_gen_set_ra_max_limit(0.5)
        else:
            h.lib.host_gen_set_dec_max_limit(0.5)
        t0 = time.monotonic()
        h.wait_status(STATUS_READY, timeout=15.0)
        elapsed = time.monotonic() - t0
        self.assertEqual(h.lib.host_termination_reason(), TERM_LIMIT)
        self.assertEqual(h.lib.host_positioning_completed(), 0)
        # D18: the global stop is timely, not delayed until the full 20° trajectory expires.
        self.assertLess(elapsed, 3.0, "global stop must not wait for the full trajectory")
        # Bounded executed displacement on both axes: each axis stops shortly after the
        # 0.5° limit, not at the full 20° destination.
        deg_per_step = h.deg_per_step()
        ra_moved = abs(h.lib.host_ra_steps() - ra_start) * deg_per_step
        dec_moved = abs(h.lib.host_dec_steps() - dec_start) * deg_per_step
        self.assertLess(ra_moved, 5.0, "RA displacement must be bounded")
        self.assertLess(dec_moved, 5.0, "DEC displacement must be bounded")
        self.assertEqual(h.lib.host_position_uncertain(), 0, "reference stays valid")

    def test_d18_two_axis_ra_limit(self):
        self._assert_d18_global_stop(0)

    def test_d18_two_axis_dec_limit(self):
        self._assert_d18_global_stop(1)


if __name__ == "__main__":
    unittest.main()
