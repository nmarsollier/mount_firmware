"""Host tests — control operations (checkpoint 4, MOUNT v4).

TRACKING_STOP, STOP, PARK, UNPARK, SET_HOME and CONFIG_LIMITS across the five execution
states (REST, TRACKING, SLEWING, PARKED, ERROR) plus the conditional scenarios: pending
SlewAndTrack continuation, pending limit termination, manual/timed components, idempotent
no-ops and terminal-failure preservation.
"""
import unittest

from harness import (Harness, STATUS_READY, STATUS_SLEWING, STATUS_TRACKING,
                     STATUS_PARKED, STATUS_ERROR)

MOTOR_OK = 0
MOTOR_ERR_OUT_OF_RANGE = 2
MOTOR_ERR_NOT_READY = 3
MOTOR_ERR_HARDWARE_ERROR = 4
MOTOR_ERR_BUSY = 6
MOTOR_ERR_INVALID_AUTHORIZATION = 7

TERM_NONE = 0
TERM_COMPLETED = 1
TERM_STOPPED = 2
TERM_LIMIT = 3
TERM_FAULT = 4

# A four-limit candidate valid under every profile's mechanical envelope (the tightest is
# BFT RA [-100,100], DEC [-135,50]) and distinct from the harness reset defaults, so a
# successful CONFIG_LIMITS is observable.
VALID_RA = (-50.0, 50.0)
VALID_DEC = (-30.0, 30.0)


class ControlOperationsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.h = Harness()

    def setUp(self):
        self.h.reset()

    # ── state establishment helpers ──────────────────────────────────────────

    def _tracking(self, ra=0.5, dec=0.0, op_id=7):
        self.assertEqual(self.h.lib.host_tracking_start(ra, dec, op_id), MOTOR_OK)
        self.assertEqual(self.h.lib.host_status(), STATUS_TRACKING)

    def _start_slew(self, ra=20.0, dec=0.0, op_id=8):
        self.assertEqual(self.h.lib.host_slew_to(ra, dec, op_id), MOTOR_OK)
        self.h.wait_status(STATUS_SLEWING)

    def _park(self):
        self.assertEqual(self.h.lib.host_motors_park(), MOTOR_OK)
        self.assertEqual(self.h.lib.host_status(), STATUS_PARKED)

    def _fault(self):
        self.h.lib.host_enter_hardware_fault()
        self.assertEqual(self.h.lib.host_status(), STATUS_ERROR)

    def _teardown_slew(self):
        # Terminate any in-flight finite move so the next reset starts from rest.
        self.h.lib.host_motors_stop()
        self.h.wait_status(STATUS_READY, timeout=30.0)

    # ══════════════════════════════════════════════════════════════════════════
    # TRACKING_STOP — REST OK / TRACKING terminate / SLEWING reject / PARKED OK /
    #                ERROR reject
    # ══════════════════════════════════════════════════════════════════════════

    def test_tracking_stop_from_rest_noop(self):
        h = self.h
        self.assertEqual(h.lib.host_tracking_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_READY)

    def test_tracking_stop_from_tracking_terminates_session(self):
        h = self.h
        self._tracking(0.5, 0.0)
        self.assertEqual(h.lib.host_tracking_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_tracking_maintained(), 0, "session closed")
        self.assertEqual(h.lib.host_termination_reason(), TERM_STOPPED)

    def test_tracking_stop_from_slewing_rejected(self):
        h = self.h
        self._start_slew(20.0, 0.0)
        self.assertEqual(h.lib.host_tracking_stop(), MOTOR_ERR_BUSY)
        self.assertEqual(h.lib.host_status(), STATUS_SLEWING, "slew undisturbed")
        self._teardown_slew()

    def test_tracking_stop_from_parked_noop_preserves(self):
        h = self.h
        self._park()
        self.assertEqual(h.lib.host_tracking_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_PARKED, "PARKED preserved")

    def test_tracking_stop_from_error_rejected(self):
        h = self.h
        self._fault()
        self.assertEqual(h.lib.host_tracking_stop(), MOTOR_ERR_HARDWARE_ERROR)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR)

    # ── TRACKING_STOP conditional ────────────────────────────────────────────

    def test_tracking_stop_terminates_manual(self):
        h = self.h
        self._tracking(0.5, 0.0)
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 42)
        self.assertEqual(h.lib.host_tracking_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 0, "authorization invalidated")
        self.assertEqual(h.lib.host_move_axis_ra_active(), 0, "manual component cleared")
        self.assertEqual(h.lib.host_status(), STATUS_READY)

    def test_tracking_stop_terminates_manual_only_session(self):
        # A MoveAxis-initiated (non-maintained) continuous session is also a TRACKING
        # session: TRACKING_STOP terminates it entirely, not just the base component.
        h = self.h
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING)
        self.assertEqual(h.lib.host_tracking_maintained(), 0)
        self.assertEqual(h.lib.host_tracking_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 0)
        self.assertEqual(h.lib.host_move_axis_ra_active(), 0)

    def test_tracking_stop_terminates_timed_guide(self):
        h = self.h
        self._tracking(0.5, 0.0)
        self.assertEqual(h.lib.host_motors_guide(0, 0.1, 2000), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(h.lib.host_tracking_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 0, "timed guide cancelled")
        self.assertEqual(h.lib.host_status(), STATUS_READY)

    def test_tracking_stop_rejected_does_not_drop_pending_continuation(self):
        # During a SLEW_AND_TRACK positioning, TRACKING_STOP is rejected and the pending
        # tracking continuation is preserved — the composite still establishes tracking.
        h = self.h
        self.assertEqual(h.lib.host_slew_and_track(8.0, 0.0, 0.5, 0.0, 9), MOTOR_OK)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(h.lib.host_tracking_stop(), MOTOR_ERR_BUSY)
        h.wait_status(STATUS_TRACKING, timeout=30.0)
        self.assertEqual(h.lib.host_tracking_maintained(), 1,
                         "continuation must still establish tracking")
        self.assertEqual(h.lib.host_positioning_completed(), 1)

    def test_tracking_stop_pending_limit_stops_opposite_axis(self):
        # A limit termination already pending in a continuous session must not be erased by
        # TRACKING_STOP: it stops the still-moving opposite axis immediately and defers (BUSY)
        # to the coordinator (which publishes TERM_LIMIT).  Injected and run atomically under
        # the control mutex (deterministic).
        h = self.h
        self._tracking(1.0, 0.5)   # RA base 1.0, DEC base 0.5 (both moving)
        self.assertEqual(h.lib.host_axis_running(1), 1, "fixture: DEC moving")
        self.assertEqual(h.lib.host_force_limit_and_tracking_stop(0), MOTOR_ERR_BUSY)
        self.assertEqual(h.lib.host_axis_running(1), 0, "opposite axis stopped immediately")
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_LIMIT)

    # ══════════════════════════════════════════════════════════════════════════
    # STOP — admitted in all five states
    # ══════════════════════════════════════════════════════════════════════════

    def test_stop_from_rest_noop(self):
        h = self.h
        self.assertEqual(h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_READY)

    def test_stop_from_tracking_terminates(self):
        h = self.h
        self._tracking(0.5, 0.0)
        self.assertEqual(h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_tracking_maintained(), 0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_STOPPED)

    def test_stop_from_slewing_terminates(self):
        h = self.h
        self._start_slew(20.0, 0.0)
        self.assertEqual(h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_positioning_completed(), 0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_STOPPED)

    def test_stop_from_parked_preserves(self):
        h = self.h
        self._park()
        self.assertEqual(h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_PARKED, "STOP must not unpark")

    def test_stop_from_error_rejected_preserves(self):
        h = self.h
        self._fault()
        self.assertEqual(h.lib.host_motors_stop(), MOTOR_ERR_HARDWARE_ERROR)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR)
        self.assertEqual(h.lib.host_has_hardware_fault(), 1)

    # ── STOP conditional ──────────────────────────────────────────────────────

    def test_stop_invalidates_manual_and_renewable_authorization(self):
        h = self.h
        self._tracking(0.5, 0.0)
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 0, "authorization invalidated")
        self.assertEqual(h.lib.host_move_axis_ra_active(), 0, "manual cleared")
        # A stale renewal after global termination is refused.
        self.assertEqual(h.lib.host_move_axis_renew(0, 42), MOTOR_ERR_INVALID_AUTHORIZATION)

    def test_stop_cancels_timed_guide(self):
        h = self.h
        self._tracking(0.5, 0.0)
        self.assertEqual(h.lib.host_motors_guide(0, 0.1, 2000), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 1)
        self.assertEqual(h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 0, "guide cancelled")

    def test_stop_drops_pending_tracking_continuation(self):
        h = self.h
        self.assertEqual(h.lib.host_slew_and_track(8.0, 0.0, 0.5, 0.0, 10), MOTOR_OK)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_tracking(), 0, "no tracking restoration")
        self.assertEqual(h.lib.host_tracking_maintained(), 0)
        self.assertEqual(h.lib.host_positioning_completed(), 0)

    def test_idle_stop_does_not_overwrite_completed_outcome(self):
        h = self.h
        self.assertEqual(h.lib.host_slew_to(5.0, 0.0, 11), MOTOR_OK)
        h.wait_status(STATUS_READY, timeout=30.0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_COMPLETED)
        self.assertEqual(h.lib.host_positioning_completed(), 1)
        # An idle STOP must not rewrite the completed outcome.
        self.assertEqual(h.lib.host_motors_stop(), MOTOR_OK)
        self.assertEqual(h.lib.host_termination_reason(), TERM_COMPLETED)
        self.assertEqual(h.lib.host_positioning_completed(), 1)

    def test_stop_pending_limit_stops_opposite_axis(self):
        # An ordinary STOP must not erase a pending limit termination: it stops the still-moving
        # opposite axis immediately (global mechanical termination) and defers (BUSY) to the
        # coordinator, which publishes TERM_LIMIT — never STOPPED/FAULT (D18/K.3.137/K.3.138).
        # The limit is injected and the stop body run atomically under the control mutex, so the
        # coordinator cannot process the injected limit first (deterministic).
        h = self.h
        self._tracking(1.0, 0.5)   # RA base 1.0, DEC base 0.5 (both moving)
        self.assertEqual(h.lib.host_axis_running(1), 1, "fixture: DEC moving")
        self.assertEqual(h.lib.host_force_limit_and_stop_and_wait(0), MOTOR_ERR_BUSY)
        self.assertEqual(h.lib.host_axis_running(1), 0, "STOP must stop the opposite axis now")
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_LIMIT,
                         "LIMIT preserved, never downgraded to STOPPED/FAULT")
        self.assertEqual(h.lib.host_tracking_maintained(), 0, "no unintended continuation")
        self.assertEqual(h.lib.host_position_uncertain(), 0, "reference stays valid")

    # ══════════════════════════════════════════════════════════════════════════
    # PARK — REST/TRACKING/SLEWING admit, PARKED no-op, ERROR reject
    # ══════════════════════════════════════════════════════════════════════════

    def test_park_from_rest(self):
        h = self.h
        self.assertEqual(h.lib.host_motors_park(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_PARKED)

    def test_park_from_tracking_terminates(self):
        h = self.h
        self._tracking(0.5, 0.0)
        self.assertEqual(h.lib.host_motors_park(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_PARKED)
        self.assertEqual(h.lib.host_tracking_maintained(), 0)
        self.assertEqual(h.lib.host_tracking(), 0, "tracking disabled")

    def test_park_from_slewing_terminates(self):
        h = self.h
        self._start_slew(20.0, 0.0)
        self.assertEqual(h.lib.host_motors_park(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_PARKED)
        self.assertEqual(h.lib.host_positioning_completed(), 0)

    def test_park_from_parked_noop(self):
        h = self.h
        self._park()
        self.assertEqual(h.lib.host_motors_park(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_PARKED)

    def test_park_from_error_rejected_preserves(self):
        h = self.h
        self._fault()
        self.assertEqual(h.lib.host_motors_park(), MOTOR_ERR_HARDWARE_ERROR)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR)

    # ── PARK conditional ──────────────────────────────────────────────────────

    def test_park_invalidates_manual_and_authorization(self):
        h = self.h
        self._tracking(0.5, 0.0)
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_motors_park(), MOTOR_OK)
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 0)
        self.assertEqual(h.lib.host_move_axis_ra_active(), 0)
        self.assertEqual(h.lib.host_move_axis_renew(0, 42), MOTOR_ERR_INVALID_AUTHORIZATION)

    def test_park_cancels_timed_guide(self):
        h = self.h
        self._tracking(0.5, 0.0)
        self.assertEqual(h.lib.host_motors_guide(0, 0.1, 2000), MOTOR_OK)
        self.assertEqual(h.lib.host_motors_park(), MOTOR_OK)
        self.assertEqual(h.lib.host_guiding(), 0)
        self.assertEqual(h.lib.host_status(), STATUS_PARKED)

    def test_park_drops_pending_tracking_continuation(self):
        h = self.h
        self.assertEqual(h.lib.host_slew_and_track(8.0, 0.0, 0.5, 0.0, 12), MOTOR_OK)
        h.wait_status(STATUS_SLEWING)
        self.assertEqual(h.lib.host_motors_park(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_PARKED)
        self.assertEqual(h.lib.host_tracking(), 0, "no tracking established")

    def test_park_pending_limit_stops_opposite_axis(self):
        # PARK must not erase a pending limit termination: it stops the still-moving opposite
        # axis immediately and defers (BUSY) to the coordinator (TERM_LIMIT), invalidating the
        # renewable authorization.  Injected and run atomically under the control mutex
        # (deterministic).
        h = self.h
        self._tracking(0.5, 0.5)   # RA base 0.5, DEC base 0.5 (both moving)
        self.assertEqual(h.lib.host_move_axis_authorize(0, 0.5, 42), MOTOR_OK)
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 42)
        self.assertEqual(h.lib.host_axis_running(1), 1, "fixture: DEC moving")
        self.assertEqual(h.lib.host_force_limit_and_stop_and_wait(0), MOTOR_ERR_BUSY)
        self.assertEqual(h.lib.host_axis_running(1), 0, "opposite axis stopped immediately")
        h.wait_status(STATUS_READY, timeout=5.0)
        self.assertEqual(h.lib.host_termination_reason(), TERM_LIMIT)
        self.assertEqual(h.lib.host_move_axis_auth_id(0), 0, "authorization invalidated")
        self.assertEqual(h.lib.host_move_axis_ra_active(), 0, "manual cleared")

    # ══════════════════════════════════════════════════════════════════════════
    # UNPARK — only from PARKED
    # ══════════════════════════════════════════════════════════════════════════

    def test_unpark_from_rest_rejected(self):
        h = self.h
        self.assertEqual(h.lib.host_motors_unpark(), MOTOR_ERR_NOT_READY)
        self.assertEqual(h.lib.host_status(), STATUS_READY)

    def test_unpark_from_tracking_rejected(self):
        h = self.h
        self._tracking(0.5, 0.0)
        self.assertEqual(h.lib.host_motors_unpark(), MOTOR_ERR_NOT_READY)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING, "tracking preserved")

    def test_unpark_from_slewing_rejected(self):
        h = self.h
        self._start_slew(20.0, 0.0)
        self.assertEqual(h.lib.host_motors_unpark(), MOTOR_ERR_NOT_READY)
        self.assertEqual(h.lib.host_status(), STATUS_SLEWING, "slew preserved")
        self._teardown_slew()

    def test_unpark_from_parked_returns_ready(self):
        h = self.h
        self._park()
        h.lib.host_set_ra_steps(123)
        h.lib.host_set_dec_steps(-77)
        self.assertEqual(h.lib.host_motors_unpark(), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        # No movement, no tracking restore, no reference change, no authorization recreation.
        self.assertEqual(h.lib.host_tracking(), 0)
        self.assertEqual(h.lib.host_tracking_maintained(), 0)
        self.assertEqual(h.lib.host_ra_steps(), 123, "reference preserved")
        self.assertEqual(h.lib.host_dec_steps(), -77, "reference preserved")

    def test_unpark_from_error_rejected(self):
        h = self.h
        self._fault()
        self.assertEqual(h.lib.host_motors_unpark(), MOTOR_ERR_HARDWARE_ERROR)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR)

    # ══════════════════════════════════════════════════════════════════════════
    # SET_HOME — only from REST
    # ══════════════════════════════════════════════════════════════════════════

    def test_set_home_from_rest(self):
        h = self.h
        h.lib.host_set_ra_steps(100)
        h.lib.host_set_dec_steps(-50)
        self.assertEqual(h.lib.host_set_home(), MOTOR_OK)
        self.assertEqual(h.lib.host_ra_steps(), 0)
        self.assertEqual(h.lib.host_dec_steps(), 0)

    def test_set_home_from_tracking_rejected(self):
        h = self.h
        h.lib.host_set_ra_steps(40)
        self._tracking(0.0, 0.0, op_id=7)
        self.assertEqual(h.lib.host_set_home(), MOTOR_ERR_NOT_READY)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING, "tracking preserved")
        self.assertEqual(h.lib.host_ra_steps(), 40, "reference preserved")
        h.lib.host_motors_stop()

    def test_set_home_from_slewing_rejected(self):
        h = self.h
        self._start_slew(20.0, 0.0)
        self.assertEqual(h.lib.host_set_home(), MOTOR_ERR_NOT_READY)
        self.assertEqual(h.lib.host_status(), STATUS_SLEWING, "slew preserved")
        self._teardown_slew()

    def test_set_home_from_parked_rejected(self):
        h = self.h
        self._park()
        self.assertEqual(h.lib.host_set_home(), MOTOR_ERR_NOT_READY)
        self.assertEqual(h.lib.host_status(), STATUS_PARKED, "PARKED preserved")

    def test_set_home_from_error_rejected(self):
        h = self.h
        self._fault()
        self.assertEqual(h.lib.host_set_home(), MOTOR_ERR_HARDWARE_ERROR)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR)

    # ── SET_HOME conditional ──────────────────────────────────────────────────

    def test_set_home_recovery_from_position_uncertain(self):
        h = self.h
        h.lib.host_update_power(0)
        h.lib.host_update_power(1)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_position_uncertain(), 1)
        self.assertEqual(h.lib.host_set_home(), MOTOR_OK)
        self.assertEqual(h.lib.host_position_uncertain(), 0)

    # ══════════════════════════════════════════════════════════════════════════
    # CONFIG_LIMITS — REST and PARKED admit, SLEWING/TRACKING/ERROR reject
    # ══════════════════════════════════════════════════════════════════════════

    def test_config_limits_from_rest(self):
        h = self.h
        self.assertEqual(h.lib.host_set_limits(*VALID_RA, *VALID_DEC), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_READY)
        self.assertEqual(h.lib.host_limits_ra_min(), VALID_RA[0])
        self.assertEqual(h.lib.host_limits_ra_max(), VALID_RA[1])
        self.assertEqual(h.lib.host_limits_dec_min(), VALID_DEC[0])
        self.assertEqual(h.lib.host_limits_dec_max(), VALID_DEC[1])

    def test_config_limits_from_tracking_rejected(self):
        h = self.h
        self._tracking(0.5, 0.0)
        self.assertEqual(h.lib.host_set_limits(*VALID_RA, *VALID_DEC), MOTOR_ERR_NOT_READY)
        self.assertEqual(h.lib.host_status(), STATUS_TRACKING, "tracking preserved")

    def test_config_limits_from_slewing_rejected(self):
        h = self.h
        self._start_slew(20.0, 0.0)
        self.assertEqual(h.lib.host_set_limits(*VALID_RA, *VALID_DEC), MOTOR_ERR_NOT_READY)
        self.assertEqual(h.lib.host_status(), STATUS_SLEWING, "slew preserved")
        self._teardown_slew()

    def test_config_limits_from_parked_preserves(self):
        h = self.h
        self._park()
        self.assertEqual(h.lib.host_set_limits(*VALID_RA, *VALID_DEC), MOTOR_OK)
        self.assertEqual(h.lib.host_status(), STATUS_PARKED, "PARKED preserved")
        self.assertEqual(h.lib.host_limits_ra_min(), VALID_RA[0])

    def test_config_limits_from_error_rejected(self):
        h = self.h
        self._fault()
        self.assertEqual(h.lib.host_set_limits(*VALID_RA, *VALID_DEC),
                         MOTOR_ERR_HARDWARE_ERROR)
        self.assertEqual(h.lib.host_status(), STATUS_ERROR)

    # ── CONFIG_LIMITS conditional ─────────────────────────────────────────────

    def test_invalid_limits_preserve_previous(self):
        h = self.h
        self.assertEqual(h.lib.host_set_limits(*VALID_RA, *VALID_DEC), MOTOR_OK)
        # An invalid candidate (min >= max) is rejected and changes nothing.
        self.assertEqual(h.lib.host_set_limits(50.0, 50.0, *VALID_DEC),
                         MOTOR_ERR_OUT_OF_RANGE)
        self.assertEqual(h.lib.host_limits_ra_min(), VALID_RA[0], "previous RA min preserved")
        self.assertEqual(h.lib.host_limits_ra_max(), VALID_RA[1], "previous RA max preserved")
        self.assertEqual(h.lib.host_limits_dec_min(), VALID_DEC[0], "previous DEC min preserved")
        self.assertEqual(h.lib.host_limits_dec_max(), VALID_DEC[1], "previous DEC max preserved")

    def test_config_limits_no_movement_or_reference_side_effect(self):
        h = self.h
        h.lib.host_set_ra_steps(55)
        h.lib.host_set_dec_steps(-12)
        self.assertEqual(h.lib.host_set_limits(*VALID_RA, *VALID_DEC), MOTOR_OK)
        # Configuration does not move the mount or change the mechanical reference.
        self.assertEqual(h.lib.host_ra_steps(), 55, "RA reference preserved")
        self.assertEqual(h.lib.host_dec_steps(), -12, "DEC reference preserved")
        self.assertEqual(h.lib.host_status(), STATUS_READY)


if __name__ == "__main__":
    unittest.main()
